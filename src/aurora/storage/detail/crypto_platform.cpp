// ============================================================================
// crypto_platform.cpp — 存储加密的平台密码学原语实现
// ----------------------------------------------------------------------------
// 四分支：Windows（CNG + DPAPI）/ 非 macOS unix（dlopen libcrypto）/ macOS（CommonCrypto
// AES-256-ECB 单块原语 + 仓内 GHASH 组合的 AES-256-GCM，密钥库走 Keychain）/ 其余（如实
// 报告缺失）。POSIX 采用 dlopen 而非链接时依赖：libcrypto 在 Linux 发行版里几乎恒在，但把
// 它写进构建依赖会让「一个可选的存储加密」反向拖进一整套密码学库；同时 macOS 上它并非系统
// 库，且 macOS 26 的 dyld 对第三方签名的 libcrypto 强制 abort（见下方 AURORA_STORAGE_LIBCRYPTO
// 注释），故 macOS 不走该路径。EVP_* 全部以不透明句柄交互，故自声明原型不会与库内结构布局耦合。
// ============================================================================

#include "aurora/storage/detail/crypto_platform.h"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "aurora/core/log.h"
#include "aurora/core/platform.h"

// libcrypto dlopen 路径只启用非 macOS 的 unix：macOS 26 的 dyld 把第三方签名的
// libcrypto 判为「unsafe way」加载并强制 abort 整个进程（CI runner 实证，进程级
// 不可捕获，本地无此环境），故 macOS 密码学原语改走系统 CommonCrypto（见下方 macOS
// 分支），密钥库走 Keychain（Security.framework）。random_bytes / secure_zero 的 POSIX
// 实现不涉及 dlopen，macOS 照常使用；Linux 密钥库另行 dlopen libsecret（见下方
// AURORA_STORAGE_LIBSECRET）。
#if defined(AURORA_PLATFORM_UNIX) && !defined(AURORA_PLATFORM_WASM) && !defined(AURORA_PLATFORM_MACOS)
#define AURORA_STORAGE_LIBCRYPTO
#endif

// Linux 密钥库走 Secret Service：同样只在运行期 dlopen libsecret，不做构建依赖。
// schema 属性只用来标识「哪一份存储的主密钥」，与线格式无关。
#if defined(AURORA_PLATFORM_LINUX) && !defined(AURORA_PLATFORM_WASM)
#define AURORA_STORAGE_LIBSECRET
#endif

#ifdef AURORA_PLATFORM_WINDOWS
#define WIN32_LEAN_AND_MEAN  // NOLINT(*-identifier-naming)
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
// windows.h 必须排在 bcrypt.h / dpapi.h 之前：后两者用的是裸 LONG / ULONG / PUCHAR，
// 只有在 windows.h 之后才有定义。默认的 include 排序会把它们按字母序提到前面。
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
// clang-format on
#elif defined(AURORA_STORAGE_LIBCRYPTO) || defined(AURORA_STORAGE_LIBSECRET)
#include <dlfcn.h>
#endif

#ifdef AURORA_PLATFORM_MACOS
#include <CommonCrypto/CommonCryptor.h>
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

namespace aurora::storage::detail {

namespace {

#ifdef AURORA_PLATFORM_WINDOWS

// 打开一次 AES-GCM 算法句柄并缓存：每次封存只新建密钥句柄，不重复打开 provider。
[[nodiscard]] auto aes_gcm_algorithm() -> BCRYPT_ALG_HANDLE {
    static BCRYPT_ALG_HANDLE cached = []() -> BCRYPT_ALG_HANDLE {
        BCRYPT_ALG_HANDLE alg = nullptr;
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0) {
            return nullptr;
        }
        // BCRYPT_CHAINING_MODE_GCM 是宽字符串字面量，而 BCryptSetProperty 收 PUCHAR（按字节 + 长度）。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-type-const-cast)
        auto *mode = reinterpret_cast<PUCHAR>(const_cast<wchar_t *>(BCRYPT_CHAIN_MODE_GCM));
        if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, mode, sizeof(BCRYPT_CHAIN_MODE_GCM), 0) < 0) {
            BCryptCloseAlgorithmProvider(alg, 0);
            return nullptr;
        }
        return alg;
    }();
    return cached;
}

// 一次封存/解封期间的密钥句柄（RAII）。
class KeyHandle {
  public:
    KeyHandle() = default;
    ~KeyHandle() {
        if (handle_ != nullptr) {
            BCryptDestroyKey(handle_);
        }
    }
    KeyHandle(const KeyHandle &) = delete;
    auto operator=(const KeyHandle &) -> KeyHandle & = delete;
    KeyHandle(KeyHandle &&) = delete;
    auto operator=(KeyHandle &&) -> KeyHandle & = delete;

    [[nodiscard]] auto open(std::span<const std::uint8_t, AURORA_GCM_KEY_BYTES> key) -> bool {
        const BCRYPT_ALG_HANDLE alg = aes_gcm_algorithm();
        if (alg == nullptr) {
            return false;
        }
        // BCrypt 的入参是非 const 缓冲，但该调用只读密钥（签名沿袭旧 C 风格）。
        // BCryptGenerateSymmetricKey 的密钥入参是非 const 缓冲（C API 形态），实际只读。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        auto *bytes = const_cast<PUCHAR>(key.data());
        return BCryptGenerateSymmetricKey(alg, &handle_, nullptr, 0, bytes, static_cast<ULONG>(key.size()), 0) >= 0;
    }

    [[nodiscard]] auto get() const -> BCRYPT_KEY_HANDLE { return handle_; }

  private:
    BCRYPT_KEY_HANDLE handle_ = nullptr;
};

// 把认证参数（nonce / AAD / 标签）装进 CNG 的 GCM 模式描述块。
void init_gcm_info(BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO &info,
                   std::span<const std::uint8_t, AURORA_GCM_NONCE_BYTES> nonce, std::span<const std::uint8_t> aad,
                   PUCHAR tag, ULONG tag_size) {
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    // CNG 的字段类型是 `PUCHAR`（非 const），而我们持有只读视图；该 API 只读这些字节。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    info.pbNonce = const_cast<PUCHAR>(nonce.data());
    info.cbNonce = static_cast<ULONG>(nonce.size());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    info.pbAuthData = const_cast<PUCHAR>(aad.data());
    info.cbAuthData = static_cast<ULONG>(aad.size());
    info.pbTag = tag;
    info.cbTag = tag_size;
}

#elif defined(AURORA_STORAGE_LIBCRYPTO)

// OpenSSL EVP 的 GCM 控制码（自 1.1 起未变）。
constexpr int AURORA_EVP_CTRL_GCM_SET_IVLEN = 0x9;
constexpr int AURORA_EVP_CTRL_GCM_GET_TAG = 0x10;
constexpr int AURORA_EVP_CTRL_GCM_SET_TAG = 0x11;

/// 运行期解析出的 libcrypto 入口集合（缺任一符号即整体不可用）。
struct LibCrypto {
    void *handle = nullptr;
    void *(*ctx_new)() = nullptr;
    void (*ctx_free)(void *) = nullptr;
    const void *(*aes_256_gcm)() = nullptr;
    int (*encrypt_init)(void *, const void *, void *, const unsigned char *, const unsigned char *) = nullptr;
    int (*decrypt_init)(void *, const void *, void *, const unsigned char *, const unsigned char *) = nullptr;
    int (*ctx_ctrl)(void *, int, int, void *) = nullptr;
    int (*encrypt_update)(void *, unsigned char *, int *, const unsigned char *, int) = nullptr;
    int (*decrypt_update)(void *, unsigned char *, int *, const unsigned char *, int) = nullptr;
    int (*encrypt_final)(void *, unsigned char *, int *) = nullptr;
    int (*decrypt_final)(void *, unsigned char *, int *) = nullptr;
};

template <typename Fn>
void bind_symbol(LibCrypto &lib, const char *name, Fn &slot) {
    slot = reinterpret_cast<Fn>(dlsym(lib.handle, name));  // NOLINT(*-reinterpret-cast)
}

/// 解析并缓存 libcrypto（返回 nullptr 表示本机没有可用实现）。
[[nodiscard]] auto lib_crypto() -> const LibCrypto * {
    static const LibCrypto RESOLVED = []() -> LibCrypto {
        // 版本化名优先：无版本号的那条通常是开发包装的同名软链，反而更少见于运行环境。
        constexpr const char *libcrypto_names[] = {"libcrypto.so.3",    "libcrypto.so.1.1", "libcrypto.so",
                                                   "libcrypto.3.dylib", "libcrypto.dylib",  "libcrypto.48.dylib"};
        LibCrypto out;
        for (const char *name : libcrypto_names) {
            // macOS runner 曾在本静态初始化内无消息中止（REQUIRE 走异常不会 aborted，故为真崩溃）：
            // 逐语句落 ERROR 级日志（stderr 无缓冲，崩溃幸存）定位到具体 dlopen/dlsym 步骤。
            AURORA_LOG_ERROR("storage", std::string{"lib_crypto: dlopen probe -> "} + name);
            void *h = dlopen(name, RTLD_NOW | RTLD_LOCAL);
            if (h != nullptr) {
                out.handle = h;
                break;
            }
        }
        if (out.handle == nullptr) {
            AURORA_LOG_ERROR("storage", "lib_crypto: no libcrypto found on this machine");
            return out;
        }
        AURORA_LOG_ERROR("storage", "lib_crypto: handle resolved, binding symbols");
        bind_symbol(out, "EVP_CIPHER_CTX_new", out.ctx_new);
        bind_symbol(out, "EVP_CIPHER_CTX_free", out.ctx_free);
        bind_symbol(out, "EVP_aes_256_gcm", out.aes_256_gcm);
        bind_symbol(out, "EVP_EncryptInit_ex", out.encrypt_init);
        bind_symbol(out, "EVP_DecryptInit_ex", out.decrypt_init);
        bind_symbol(out, "EVP_CIPHER_CTX_ctrl", out.ctx_ctrl);
        bind_symbol(out, "EVP_EncryptUpdate", out.encrypt_update);
        bind_symbol(out, "EVP_DecryptUpdate", out.decrypt_update);
        bind_symbol(out, "EVP_EncryptFinal_ex", out.encrypt_final);
        bind_symbol(out, "EVP_DecryptFinal_ex", out.decrypt_final);
        AURORA_LOG_ERROR("storage", "lib_crypto: symbols bound, checking completeness");
        const bool complete = out.ctx_new != nullptr && out.ctx_free != nullptr && out.aes_256_gcm != nullptr &&
                              out.encrypt_init != nullptr && out.decrypt_init != nullptr && out.ctx_ctrl != nullptr &&
                              out.encrypt_update != nullptr && out.decrypt_update != nullptr &&
                              out.encrypt_final != nullptr && out.decrypt_final != nullptr;
        return complete ? out : LibCrypto{};
    }();
    return RESOLVED.handle != nullptr ? &RESOLVED : nullptr;
}

/// EVP 上下文租约（RAII）。
class EvpCtx {
  public:
    explicit EvpCtx(const LibCrypto &lib) : lib_(&lib), ctx_(lib.ctx_new()) {}
    ~EvpCtx() {
        if (ctx_ != nullptr) {
            lib_->ctx_free(ctx_);
        }
    }
    EvpCtx(const EvpCtx &) = delete;
    auto operator=(const EvpCtx &) -> EvpCtx & = delete;
    EvpCtx(EvpCtx &&) = delete;
    auto operator=(EvpCtx &&) -> EvpCtx & = delete;

    [[nodiscard]] auto get() const -> void * { return ctx_; }
    [[nodiscard]] auto lib() const -> const LibCrypto & { return *lib_; }

  private:
    const LibCrypto *lib_ = nullptr;
    void *ctx_ = nullptr;
};

#elif defined(AURORA_PLATFORM_MACOS)

// CommonCrypto 的公开头只有 ECB/CBC/CTR 等分组模式，没有 GCM 模式（`CCCryptorGCM*` 不在公开
// SDK 头里）。这里用 AES-256-ECB 单块原语构造 GCTR 计数器流，并按 NIST SP 800-38D 的位反射
// 乘法实现 GHASH，二者组合成标准 AES-256-GCM（96 位 nonce / 128 位标签 / AAD 参与认证），
// 产物与 Windows CNG / OpenSSL 腿逐字节一致。
constexpr std::size_t AURORA_AES_BLOCK_BYTES = 16;
// GHASH 约简常量 R = 11100001 || 0^120 在位反射表示下的高 64 位。
constexpr std::uint64_t AURORA_GHASH_R_HI = 0xE100000000000000ULL;

/// @brief CommonCrypto AES-ECB 单块加密上下文（RAII，可复用同一上下文逐块加密）。
class AesEcbCipher {
  public:
    explicit AesEcbCipher(std::span<const std::uint8_t, AURORA_GCM_KEY_BYTES> key) {
        const CCCryptorStatus status =
            CCCryptorCreateWithMode(kCCEncrypt, kCCModeECB, kCCAlgorithmAES, ccNoPadding, nullptr, key.data(),
                                    key.size(), nullptr, 0, 0, 0, &cryptor_);
        ok_ = status == kCCSuccess && cryptor_ != nullptr;
    }
    ~AesEcbCipher() {
        if (cryptor_ != nullptr) {
            CCCryptorRelease(cryptor_);
        }
    }
    AesEcbCipher(const AesEcbCipher &) = delete;
    auto operator=(const AesEcbCipher &) -> AesEcbCipher & = delete;
    AesEcbCipher(AesEcbCipher &&) = delete;
    auto operator=(AesEcbCipher &&) -> AesEcbCipher & = delete;

    [[nodiscard]] auto ok() const -> bool { return ok_; }

    /// @brief 加密一个 16 字节块（ECB 单块原语）。
    [[nodiscard]] auto encrypt_block(const std::uint8_t *in, std::uint8_t *out) const -> bool {
        if (!ok_) {
            return false;
        }
        std::size_t moved = 0;
        const CCCryptorStatus status =
            CCCryptorUpdate(cryptor_, in, AURORA_AES_BLOCK_BYTES, out, AURORA_AES_BLOCK_BYTES, &moved);
        return status == kCCSuccess && moved == AURORA_AES_BLOCK_BYTES;
    }

  private:
    mutable CCCryptorRef cryptor_ = nullptr;
    bool ok_ = false;
};

/// @brief 读大端 64 位整数。
[[nodiscard]] auto read_be64(std::span<const std::uint8_t> bytes) -> std::uint64_t {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8U; ++i) {
        value = (value << 8U) | static_cast<std::uint64_t>(bytes[i]);
    }
    return value;
}

/// @brief 写大端 64 位整数。
void write_be64(std::span<std::uint8_t> bytes, std::uint64_t value) {
    for (std::size_t i = 8U; i-- > 0U;) {
        bytes[i] = static_cast<std::uint8_t>(value & 0xFFU);
        value >>= 8U;
    }
}

/// @brief GF(2^128) 乘法（NIST SP 800-38D Algorithm 1，位反射表示）：`x <- x * y`。
void ghash_multiply(std::uint64_t &x_hi, std::uint64_t &x_lo, std::uint64_t y_hi, std::uint64_t y_lo) {
    std::uint64_t z_hi = 0;
    std::uint64_t z_lo = 0;
    std::uint64_t v_hi = y_hi;
    std::uint64_t v_lo = y_lo;
    for (std::size_t bit_index = 0; bit_index < 128U; ++bit_index) {
        const std::uint64_t word = bit_index < 64U ? x_hi : x_lo;
        const auto shift = static_cast<unsigned>(63U - (bit_index < 64U ? bit_index : bit_index - 64U));
        const std::uint64_t bit_mask = 0ULL - ((word >> shift) & 1ULL);
        z_hi ^= v_hi & bit_mask;
        z_lo ^= v_lo & bit_mask;
        const std::uint64_t lsb_mask = 0ULL - (v_lo & 1ULL);
        const std::uint64_t next_lo = (v_lo >> 1U) | (v_hi << 63U);
        v_hi = (v_hi >> 1U) ^ (AURORA_GHASH_R_HI & lsb_mask);
        v_lo = next_lo;
    }
    x_hi = z_hi;
    x_lo = z_lo;
}

/// @brief GHASH 累加器：吸收 AAD / 密文块并产出 16 字节认证摘要。
class Ghash {
  public:
    explicit Ghash(std::span<const std::uint8_t, AURORA_AES_BLOCK_BYTES> h)
        : h_hi_(read_be64(h.first<8>())), h_lo_(read_be64(h.subspan<8, 8>())) {}

    void update_block(std::span<const std::uint8_t, AURORA_AES_BLOCK_BYTES> block) {
        hi_ ^= read_be64(block.first<8>());
        lo_ ^= read_be64(block.subspan<8, 8>());
        ghash_multiply(hi_, lo_, h_hi_, h_lo_);
    }

    void update_bytes(std::span<const std::uint8_t> bytes) {
        while (bytes.size() >= AURORA_AES_BLOCK_BYTES) {
            update_block(bytes.first<AURORA_AES_BLOCK_BYTES>());
            bytes = bytes.subspan(AURORA_AES_BLOCK_BYTES);
        }
        if (!bytes.empty()) {
            std::array<std::uint8_t, AURORA_AES_BLOCK_BYTES> tail{};
            std::memcpy(tail.data(), bytes.data(), bytes.size());
            update_block(tail);
        }
    }

    void update_lengths(std::size_t aad_bytes, std::size_t cipher_bytes) {
        std::array<std::uint8_t, AURORA_AES_BLOCK_BYTES> lengths{};
        std::span<std::uint8_t, AURORA_AES_BLOCK_BYTES> length_bytes{lengths};
        write_be64(length_bytes.first<8>(), static_cast<std::uint64_t>(aad_bytes) * 8U);
        write_be64(length_bytes.subspan<8, 8>(), static_cast<std::uint64_t>(cipher_bytes) * 8U);
        update_block(lengths);
    }

    [[nodiscard]] auto finish() const -> std::array<std::uint8_t, AURORA_AES_BLOCK_BYTES> {
        std::array<std::uint8_t, AURORA_AES_BLOCK_BYTES> out{};
        std::span<std::uint8_t, AURORA_AES_BLOCK_BYTES> out_bytes{out};
        write_be64(out_bytes.first<8>(), hi_);
        write_be64(out_bytes.subspan<8, 8>(), lo_);
        return out;
    }

  private:
    std::uint64_t hi_ = 0;
    std::uint64_t lo_ = 0;
    std::uint64_t h_hi_ = 0;
    std::uint64_t h_lo_ = 0;
};

/// @brief 只读字节视图转换（`std::byte` → `uint8_t`，两者布局同构）。
[[nodiscard]] auto as_u8(std::span<const std::byte> bytes) -> std::span<const std::uint8_t> {
    return {reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()};  // NOLINT(*-reinterpret-cast)
}

/// @brief 计算 GCM 标签：GHASH_H(AAD || C || len) XOR E_K(J0)。
[[nodiscard]] auto gcm_tag(const AesEcbCipher &aes, std::span<const std::uint8_t, AURORA_GCM_NONCE_BYTES> nonce,
                           std::span<const std::uint8_t> aad, std::span<const std::byte> cipher,
                           std::array<std::uint8_t, AURORA_GCM_TAG_BYTES> &tag) -> bool {
    std::array<std::uint8_t, AURORA_AES_BLOCK_BYTES> zero{};
    std::array<std::uint8_t, AURORA_AES_BLOCK_BYTES> h{};
    if (!aes.encrypt_block(zero.data(), h.data())) {
        return false;
    }
    Ghash ghash(h);
    ghash.update_bytes(aad);
    ghash.update_bytes(as_u8(cipher));
    ghash.update_lengths(aad.size(), cipher.size());
    const auto digest = ghash.finish();

    std::array<std::uint8_t, AURORA_AES_BLOCK_BYTES> j0{};
    std::memcpy(j0.data(), nonce.data(), nonce.size());
    j0[AURORA_AES_BLOCK_BYTES - 1] = 1U;  // 96 位 nonce：J0 = nonce || 0^31 || 1
    std::array<std::uint8_t, AURORA_AES_BLOCK_BYTES> mask{};
    if (!aes.encrypt_block(j0.data(), mask.data())) {
        return false;
    }
    std::transform(digest.begin(), digest.end(), mask.begin(), tag.begin(),
                   [](std::uint8_t left, std::uint8_t right) { return static_cast<std::uint8_t>(left ^ right); });
    return true;
}

/// @brief GCTR：以 inc32(J0)=2 为起始计数器做 AES-CTR 加解密（异或同一密钥流）。
[[nodiscard]] auto gcm_ctr_xor(const AesEcbCipher &aes, std::span<const std::uint8_t, AURORA_GCM_NONCE_BYTES> nonce,
                               std::span<const std::byte> in, std::span<std::byte> out) -> bool {
    if (out.size() != in.size()) {
        return false;
    }
    // 32 位计数器回绕上限（约 64 GiB 量级），存储载荷远达不到，超过即如实失败。
    constexpr std::size_t max_gctr_bytes = (0xFFFFFFFFULL - 1ULL) * AURORA_AES_BLOCK_BYTES;
    if (in.size() > max_gctr_bytes) {
        return false;
    }
    std::array<std::uint8_t, AURORA_AES_BLOCK_BYTES> counter{};
    std::span<std::uint8_t, AURORA_AES_BLOCK_BYTES> counter_bytes{counter};
    std::memcpy(counter.data(), nonce.data(), nonce.size());
    counter_bytes[AURORA_AES_BLOCK_BYTES - 1] = 2U;  // nonce || 00000002
    std::size_t offset = 0;
    while (offset < in.size()) {
        std::array<std::uint8_t, AURORA_AES_BLOCK_BYTES> stream{};
        std::span<const std::uint8_t, AURORA_AES_BLOCK_BYTES> stream_bytes{stream};
        if (!aes.encrypt_block(counter.data(), stream.data())) {
            return false;
        }
        const std::size_t chunk = std::min(in.size() - offset, AURORA_AES_BLOCK_BYTES);
        for (std::size_t i = 0; i < chunk; ++i) {
            out[offset + i] = in[offset + i] ^ std::byte{stream_bytes[i]};
        }
        offset += chunk;
        for (std::size_t i = AURORA_AES_BLOCK_BYTES; i-- > AURORA_GCM_NONCE_BYTES;) {
            counter_bytes[i] = static_cast<std::uint8_t>(counter_bytes[i] + 1U);
            if (counter_bytes[i] != 0U) {
                break;
            }
        }
    }
    return true;
}

#else

// 其余平台（WASM 等）：无密码学栈，能力查询恒 false。

#endif

#ifdef AURORA_STORAGE_LIBSECRET

// libsecret / GLib 的 ABI（取自 secret-schema.h / gerror.h，自 0.18 起稳定）。
// `SecretSchema` 与 `GError` 是**按值**传给库的公开结构，但本仓不引其头，故按布局自声明；
// 只作栈上/静态暂存区经 API 往返，不解引用库内字段。`SecretValue` 不透明，按指针传递。
constexpr std::size_t AURORA_SECRET_SCHEMA_ATTRIBUTES = 32;

struct SecretSchemaAttribute {
    const char *name;
    int type;
};

struct SecretSchema {
    const char *name;
    int flags;
    SecretSchemaAttribute attributes[AURORA_SECRET_SCHEMA_ATTRIBUTES];
    int reserved;
    void *reserved1;
    void *reserved2;
    void *reserved3;
    void *reserved4;
    void *reserved5;
    void *reserved6;
    void *reserved7;
};

struct GError {
    std::uint32_t domain;
    std::int32_t code;
    char *message;
};

using FnSecretStoreBinarySync = int (*)(const SecretSchema *, const char *, const char *, void *, void *, GError **,
                                        ...);
using FnSecretLookupBinarySync = void *(*)(const SecretSchema *, void *, GError **, ...);
using FnSecretValueNew = void *(*)(const char *, std::intptr_t, const char *);
using FnSecretValueGet = const char *(*)(void *, std::size_t *);
using FnSecretValueUnref = void (*)(void *);
using FnGErrorFree = void (*)(GError *);

/// 运行期解析出的 libsecret 入口集合（缺任一符号即整体不可用）。
struct SecretServiceApi {
    void *secret_handle = nullptr;
    void *glib_handle = nullptr;
    FnSecretStoreBinarySync store_binary = nullptr;
    FnSecretLookupBinarySync lookup_binary = nullptr;
    FnSecretValueNew value_new = nullptr;
    FnSecretValueGet value_get = nullptr;
    FnSecretValueUnref value_unref = nullptr;
    FnGErrorFree error_free = nullptr;
};

template <typename Fn>
void bind_secret_symbol(void *handle, const char *name, Fn &slot) {
    slot = reinterpret_cast<Fn>(dlsym(handle, name));  // NOLINT(*-reinterpret-cast)
}

/// 解析并缓存 libsecret（返回 nullptr 表示本机没有可用实现）。
[[nodiscard]] auto secret_service_api() -> const SecretServiceApi * {
    static const SecretServiceApi RESOLVED = []() -> SecretServiceApi {
        SecretServiceApi out;
        out.secret_handle = dlopen("libsecret-1.so.0", RTLD_LAZY | RTLD_LOCAL);
        if (out.secret_handle == nullptr) {
            return out;
        }
        // GError 由 GLib 分配，必须用同一套 ABI 释放；libsecret 本身即依赖它。
        out.glib_handle = dlopen("libglib-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
        if (out.glib_handle == nullptr) {
            return out;
        }
        bind_secret_symbol(out.secret_handle, "secret_password_store_binary_sync", out.store_binary);
        bind_secret_symbol(out.secret_handle, "secret_password_lookup_binary_sync", out.lookup_binary);
        bind_secret_symbol(out.secret_handle, "secret_value_new", out.value_new);
        bind_secret_symbol(out.secret_handle, "secret_value_get", out.value_get);
        bind_secret_symbol(out.secret_handle, "secret_value_unref", out.value_unref);
        bind_secret_symbol(out.glib_handle, "g_error_free", out.error_free);
        const bool complete = out.store_binary != nullptr && out.lookup_binary != nullptr && out.value_new != nullptr &&
                              out.value_get != nullptr && out.value_unref != nullptr && out.error_free != nullptr;
        return complete ? out : SecretServiceApi{};
    }();
    return RESOLVED.store_binary != nullptr ? &RESOLVED : nullptr;
}

/// 会话总线是否可预期：环境变量优先，其次看 systemd 用户总线套接字。
[[nodiscard]] auto secret_service_environment_ready() -> bool {
    const char *address = std::getenv("DBUS_SESSION_BUS_ADDRESS");  // NOLINT(*-mt-unsafe)
    if (address != nullptr && *address != '\0') {
        return true;
    }
    const char *runtime = std::getenv("XDG_RUNTIME_DIR");  // NOLINT(*-mt-unsafe)
    if (runtime == nullptr || *runtime == '\0') {
        return false;
    }
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::path{runtime} / "bus", ec);
}

/// Secret Service 条目使用的 schema：唯一属性 `id` 承载门面传入的密钥路径。
[[nodiscard]] auto secret_schema() -> const SecretSchema & {
    static const SecretSchema SCHEMA = []() -> SecretSchema {
        SecretSchema schema{};
        schema.name = "org.aurora.StorageMasterKey";
        schema.flags = 0;  // schema 名参与匹配，避免与其它应用的 id 属性串味
        schema.attributes[0].name = "id";
        schema.attributes[0].type = 0;  // SECRET_SCHEMA_ATTRIBUTE_STRING
        return schema;
    }();
    return SCHEMA;
}

/// 串行化 libsecret 的同步调用：多线程同时首用时避免并发建条目。
[[nodiscard]] auto secret_service_mutex() -> std::mutex & {
    static std::mutex mutex;
    return mutex;
}

/// 释放 libsecret 返回的 GError（未置位时什么都不做）。
void release_gerror(const SecretServiceApi &api, GError **error) {
    if (*error != nullptr) {
        api.error_free(*error);
        *error = nullptr;
    }
}

/// 按 `id` 从 Secret Service 取回主密钥。
[[nodiscard]] auto secret_keystore_load(const std::string &path, std::span<std::uint8_t, AURORA_GCM_KEY_BYTES> key)
    -> KeyFileStatus {
    const SecretServiceApi *api = secret_service_api();
    if (api == nullptr || !secret_service_environment_ready()) {
        return KeyFileStatus::Unavailable;
    }
    const std::scoped_lock lock(secret_service_mutex());
    GError *error = nullptr;
    void *value =
        api->lookup_binary(&secret_schema(), nullptr, &error, "id", path.c_str(), static_cast<const char *>(nullptr));
    if (error != nullptr) {
        release_gerror(*api, &error);
        return KeyFileStatus::Corrupt;
    }
    if (value == nullptr) {
        return KeyFileStatus::Missing;
    }
    std::size_t length = 0;
    const char *bytes = api->value_get(value, &length);
    const bool ok = bytes != nullptr && length == key.size();
    if (ok) {
        std::memcpy(key.data(), bytes, key.size());
    }
    api->value_unref(value);
    return ok ? KeyFileStatus::Ok : KeyFileStatus::Corrupt;
}

/// 生成主密钥并以同一 `id` 写入 Secret Service（store 按属性匹配替换同名条目）。
[[nodiscard]] auto secret_keystore_create(const std::string &path, std::span<std::uint8_t, AURORA_GCM_KEY_BYTES> key)
    -> KeyFileStatus {
    const SecretServiceApi *api = secret_service_api();
    if (api == nullptr || !secret_service_environment_ready()) {
        return KeyFileStatus::Unavailable;
    }
    if (!random_bytes(key)) {
        return KeyFileStatus::Corrupt;
    }
    void *value = api->value_new(reinterpret_cast<const char *>(key.data()),  // NOLINT(*-reinterpret-cast)
                                 static_cast<std::intptr_t>(key.size()), "application/octet-stream");
    if (value == nullptr) {
        return KeyFileStatus::Corrupt;
    }
    const std::scoped_lock lock(secret_service_mutex());
    GError *error = nullptr;
    const int stored = api->store_binary(&secret_schema(), nullptr, "Aurora storage master key", value, nullptr, &error,
                                         "id", path.c_str(), static_cast<const char *>(nullptr));
    api->value_unref(value);
    if (error != nullptr) {
        release_gerror(*api, &error);
        return KeyFileStatus::Corrupt;
    }
    return stored != 0 ? KeyFileStatus::Ok : KeyFileStatus::Corrupt;
}

#endif

#ifdef AURORA_PLATFORM_MACOS

constexpr const char *AURORA_KEYCHAIN_SERVICE = "org.aurora.StorageMasterKey";
constexpr const char *AURORA_KEYCHAIN_PROBE_ACCOUNT = "org.aurora.StorageMasterKey.probe";

/// @brief CoreFoundation 对象所有权包装（move-only，析构 CFRelease）。
template <typename T>
class CfOwned {
  public:
    explicit CfOwned(T ref = nullptr) : ref_(ref) {}
    ~CfOwned() {
        if (ref_ != nullptr) {
            CFRelease(ref_);
        }
    }
    CfOwned(const CfOwned &) = delete;
    auto operator=(const CfOwned &) -> CfOwned & = delete;
    CfOwned(CfOwned &&other) noexcept : ref_(other.ref_) { other.ref_ = nullptr; }
    auto operator=(CfOwned &&other) noexcept -> CfOwned & {
        if (this != &other) {
            if (ref_ != nullptr) {
                CFRelease(ref_);
            }
            ref_ = other.ref_;
            other.ref_ = nullptr;
        }
        return *this;
    }

    [[nodiscard]] auto get() const -> T { return ref_; }

  private:
    T ref_ = nullptr;
};

/// @brief UTF-8 字符串 → CFStringRef（失败回空引用）。
[[nodiscard]] auto make_cf_string(const std::string &text) -> CfOwned<CFStringRef> {
    const auto *bytes = reinterpret_cast<const UInt8 *>(text.data());  // NOLINT(*-reinterpret-cast)
    CFStringRef ref = CFStringCreateWithBytes(kCFAllocatorDefault, bytes, static_cast<CFIndex>(text.size()),
                                              kCFStringEncodingUTF8, static_cast<Boolean>(0));
    return CfOwned<CFStringRef>{ref};
}

/// @brief 构造 Keychain generic password 查询字典（class + service + account）。
[[nodiscard]] auto make_keychain_query(const std::string &account) -> CfOwned<CFMutableDictionaryRef> {
    CFMutableDictionaryRef dict = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                                            &kCFTypeDictionaryValueCallBacks);
    if (dict == nullptr) {
        return CfOwned<CFMutableDictionaryRef>{nullptr};
    }
    CfOwned<CFMutableDictionaryRef> query{dict};
    auto service = make_cf_string(AURORA_KEYCHAIN_SERVICE);
    auto account_ref = make_cf_string(account);
    if (service.get() == nullptr || account_ref.get() == nullptr) {
        return CfOwned<CFMutableDictionaryRef>{nullptr};
    }
    CFDictionarySetValue(query.get(), kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(query.get(), kSecAttrService, service.get());
    CFDictionarySetValue(query.get(), kSecAttrAccount, account_ref.get());
    return query;
}

/// @brief 串行化 Keychain 的「首用创建」路径，避免同进程多线程同时写条目。
[[nodiscard]] auto macos_keychain_mutex() -> std::mutex & {
    static std::mutex mutex;
    return mutex;
}

/// @brief 默认 Keychain 当前是否可用（查询一条探针账号：不存在也算可用，锁死 / 无默认 Keychain / 交互被拒
///        则如实不可用）。
[[nodiscard]] auto keychain_available() -> bool {
    static const bool AVAILABLE = []() -> bool {
        auto query = make_keychain_query(AURORA_KEYCHAIN_PROBE_ACCOUNT);
        if (query.get() == nullptr) {
            return false;
        }
        CFDictionarySetValue(query.get(), kSecReturnData, kCFBooleanTrue);
        CFDictionarySetValue(query.get(), kSecMatchLimit, kSecMatchLimitOne);
        CFTypeRef result = nullptr;
        const OSStatus status = SecItemCopyMatching(query.get(), &result);
        CfOwned<CFTypeRef> owned{result};
        return status == errSecSuccess || status == errSecItemNotFound;
    }();
    return AVAILABLE;
}

/// @brief 按 account 从默认 Keychain 取回主密钥。
[[nodiscard]] auto macos_keystore_load(const std::string &path, std::span<std::uint8_t, AURORA_GCM_KEY_BYTES> key)
    -> KeyFileStatus {
    auto query = make_keychain_query(path);
    if (query.get() == nullptr) {
        return KeyFileStatus::Corrupt;
    }
    CFDictionarySetValue(query.get(), kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(query.get(), kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef raw = nullptr;
    const OSStatus status = SecItemCopyMatching(query.get(), &raw);
    CfOwned<CFTypeRef> result{raw};
    if (status == errSecItemNotFound) {
        return KeyFileStatus::Missing;
    }
    if (status != errSecSuccess || raw == nullptr || CFGetTypeID(raw) != CFDataGetTypeID()) {
        return KeyFileStatus::Corrupt;
    }
    const auto *const data = static_cast<CFDataRef>(raw);
    const CFIndex length = CFDataGetLength(data);
    if (length < 0 || static_cast<std::size_t>(length) != key.size()) {
        return KeyFileStatus::Corrupt;
    }
    CFDataGetBytes(data, CFRangeMake(0, length), key.data());
    return KeyFileStatus::Ok;
}

/// @brief 生成主密钥并写入默认 Keychain；并发首用撞上重名条目时取回既有密钥而不是覆盖。
[[nodiscard]] auto macos_keystore_create(const std::string &path, std::span<std::uint8_t, AURORA_GCM_KEY_BYTES> key)
    -> KeyFileStatus {
    std::array<std::uint8_t, AURORA_GCM_KEY_BYTES> fresh{};
    if (!random_bytes(fresh)) {
        return KeyFileStatus::Corrupt;
    }
    auto attributes = make_keychain_query(path);
    CfOwned<CFDataRef> value{CFDataCreate(kCFAllocatorDefault, fresh.data(), static_cast<CFIndex>(fresh.size()))};
    if (attributes.get() == nullptr || value.get() == nullptr) {
        secure_zero(fresh);
        return KeyFileStatus::Corrupt;
    }
    CFDictionarySetValue(attributes.get(), kSecValueData, value.get());
    CFDictionarySetValue(attributes.get(), kSecAttrLabel, CFSTR("Aurora storage master key"));

    const std::scoped_lock lock(macos_keychain_mutex());
    const OSStatus status = SecItemAdd(attributes.get(), nullptr);
    if (status == errSecDuplicateItem) {
        secure_zero(fresh);
        const KeyFileStatus existing = macos_keystore_load(path, key);
        return existing == KeyFileStatus::Ok ? KeyFileStatus::Ok : KeyFileStatus::Corrupt;
    }
    if (status != errSecSuccess) {
        secure_zero(fresh);
        return KeyFileStatus::Corrupt;
    }
    std::memcpy(key.data(), fresh.data(), fresh.size());
    secure_zero(fresh);
    return KeyFileStatus::Ok;
}

/// @brief 删除指定 account 的 Keychain 条目。
void macos_keystore_delete(const std::string &path) {
    auto query = make_keychain_query(path);
    if (query.get() == nullptr) {
        return;
    }
    (void)SecItemDelete(query.get());
}

#endif  // AURORA_PLATFORM_MACOS

// DPAPI 的密钥封装产物仍落盘，文件读写只在 Windows 分支使用；其它平台由 Secret Service
// 或「缺位」承担，故这里按平台剔除，避免未使用函数告警。
#ifdef AURORA_PLATFORM_WINDOWS

/// 读整个文件为字节；不存在时返回 nullopt。
[[nodiscard]] auto read_file(const std::string &path) -> std::optional<std::vector<std::uint8_t>> {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        return std::nullopt;
    }
    const auto size = f.tellg();
    if (size < 0) {
        return std::nullopt;
    }
    f.seekg(0);
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(size));
    if (!buf.empty()) {
        f.read(reinterpret_cast<char *>(buf.data()), size);  // NOLINT(*-reinterpret-cast)
        if (!f) {
            return std::nullopt;
        }
    }
    return buf;
}

/// 原子写文件（临时文件 + rename）；失败不留半成品。
[[nodiscard]] auto write_file_atomic(const std::string &path, std::span<const std::uint8_t> bytes) -> bool {
    std::error_code ec;
    const std::filesystem::path final_path(path);
    std::filesystem::path tmp = final_path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            return false;
        }
        if (!bytes.empty()) {
            f.write(reinterpret_cast<const char *>(bytes.data()),  // NOLINT(*-reinterpret-cast)
                    static_cast<std::streamsize>(bytes.size()));
        }
        f.close();
        if (!f) {
            return false;
        }
    }
    std::filesystem::rename(tmp, final_path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

#endif  // AURORA_PLATFORM_WINDOWS

}  // namespace

auto cipher_backend_name() -> const char * {
#ifdef AURORA_PLATFORM_WINDOWS
    return "bcrypt";
#elif defined(AURORA_STORAGE_LIBCRYPTO)
    return "libcrypto";
#elif defined(AURORA_PLATFORM_MACOS)
    return "commoncrypto";
#else
    return "none";
#endif
}

auto keystore_backend_name() -> const char * {
#ifdef AURORA_PLATFORM_WINDOWS
    return "dpapi";
#elif defined(AURORA_STORAGE_LIBSECRET)
    // 名字与可用位保持一致：libsecret 未装载或会话总线缺失时如实回 `none`。
    return keystore_available() ? "secret-service" : "none";
#elif defined(AURORA_PLATFORM_MACOS)
    // 名字与可用位保持一致：默认 Keychain 不可达（无默认 Keychain / 锁死 / 交互被拒）时如实回 `none`。
    return keystore_available() ? "keychain" : "none";
#else
    return "none";
#endif
}

auto cipher_available() -> bool {
#ifdef AURORA_PLATFORM_WINDOWS
    return aes_gcm_algorithm() != nullptr;
#elif defined(AURORA_STORAGE_LIBCRYPTO)
    return lib_crypto() != nullptr;
#elif defined(AURORA_PLATFORM_MACOS)
    static const bool AVAILABLE = []() -> bool {
        constexpr std::array<std::uint8_t, AURORA_GCM_KEY_BYTES> probe_key{};
        AesEcbCipher probe(probe_key);
        return probe.ok();
    }();
    return AVAILABLE;
#else
    return false;
#endif
}

auto keystore_available() -> bool {
#ifdef AURORA_PLATFORM_WINDOWS
    return true;  // DPAPI 自 Win2000 起恒在，不依赖用户配置以外的状态
#elif defined(AURORA_STORAGE_LIBSECRET)
    // 只看「能不能预期找到 Secret Service」：libsecret 可解析且会话总线在。
    return secret_service_api() != nullptr && secret_service_environment_ready();
#elif defined(AURORA_PLATFORM_MACOS)
    return keychain_available();
#else
    return false;
#endif
}

auto random_bytes(std::span<std::uint8_t> out) -> bool {
    if (out.empty()) {
        return true;
    }
#ifdef AURORA_PLATFORM_WINDOWS
    return BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0;
#else
    // POSIX：/dev/urandom 是唯一无版本差异的稳定入口（getentropy 有长度上限，arc4random 无 BSD 之外的保证）。
    std::ifstream f("/dev/urandom", std::ios::binary);
    if (!f) {
        return false;
    }
    auto *const bytes = reinterpret_cast<char *>(out.data());  // NOLINT(*-reinterpret-cast)
    f.read(bytes, static_cast<std::streamsize>(out.size()));
    return static_cast<std::size_t>(f.gcount()) == out.size();
#endif
}

auto secure_zero(std::span<std::uint8_t> bytes) -> void {
    if (bytes.empty()) {
        return;
    }
#ifdef AURORA_PLATFORM_WINDOWS
    SecureZeroMemory(bytes.data(), bytes.size());  // 文档保证不被优化掉
#else
    // POSIX 无跨平台等价物（explicit_bzero 不在所有目标 libc 里）：volatile 写达到同一效果。
    volatile std::uint8_t *p = bytes.data();
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        p[i] = 0;
    }
#endif
}

auto gcm_seal(std::span<const std::uint8_t, AURORA_GCM_KEY_BYTES> key,
              std::span<const std::uint8_t, AURORA_GCM_NONCE_BYTES> nonce, std::span<const std::uint8_t> aad,
              std::span<const std::byte> pt, std::span<std::byte> ct, std::span<std::uint8_t, AURORA_GCM_TAG_BYTES> tag)
    -> bool {
    if (ct.size() != pt.size()) {
        return false;
    }
#ifdef AURORA_PLATFORM_WINDOWS
    KeyHandle kh;
    if (!kh.open(key)) {
        return false;
    }
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    init_gcm_info(info, nonce, aad, tag.data(), static_cast<ULONG>(tag.size()));
    ULONG written = 0;
    // BCryptEncrypt 的缓冲是 `PUCHAR`（非 const）：明文只读、密文可写，转换由 API 形态要求。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-type-const-cast)
    auto *in = reinterpret_cast<PUCHAR>(const_cast<std::byte *>(pt.data()));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto *out = reinterpret_cast<PUCHAR>(ct.data());
    const NTSTATUS st = BCryptEncrypt(kh.get(), in, static_cast<ULONG>(pt.size()), &info, nullptr, 0, out,
                                      static_cast<ULONG>(ct.size()), &written, 0);
    return st >= 0 && written == static_cast<ULONG>(ct.size());
#elif defined(AURORA_STORAGE_LIBCRYPTO)
    const LibCrypto *lib = lib_crypto();
    if (lib == nullptr || pt.size() > static_cast<std::size_t>(INT_MAX)) {
        return false;
    }
    EvpCtx ctx(*lib);
    if (ctx.get() == nullptr) {
        return false;
    }
    if (lib->encrypt_init(ctx.get(), lib->aes_256_gcm(), nullptr, nullptr, nullptr) != 1) {
        return false;
    }
    if (lib->ctx_ctrl(ctx.get(), AURORA_EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(nonce.size()), nullptr) != 1) {
        return false;
    }
    if (lib->encrypt_init(ctx.get(), nullptr, nullptr, key.data(), nonce.data()) != 1) {
        return false;
    }
    int len = 0;
    if (!aad.empty() && lib->encrypt_update(ctx.get(), nullptr, &len, aad.data(), static_cast<int>(aad.size())) != 1) {
        return false;
    }
    auto *out = reinterpret_cast<unsigned char *>(ct.data());  // NOLINT(*-reinterpret-cast)
    const auto *in = reinterpret_cast<const unsigned char *>(pt.data());  // NOLINT(*-reinterpret-cast)
    if (!pt.empty() && lib->encrypt_update(ctx.get(), out, &len, in, static_cast<int>(pt.size())) != 1) {
        return false;
    }
    if (lib->encrypt_final(ctx.get(), nullptr, &len) != 1) {
        return false;
    }
    return lib->ctx_ctrl(ctx.get(), AURORA_EVP_CTRL_GCM_GET_TAG, static_cast<int>(tag.size()), tag.data()) == 1;
#elif defined(AURORA_PLATFORM_MACOS)
    AesEcbCipher aes(key);
    if (!aes.ok()) {
        return false;
    }
    if (!gcm_ctr_xor(aes, nonce, pt, ct)) {
        return false;
    }
    std::array<std::uint8_t, AURORA_GCM_TAG_BYTES> computed{};
    if (!gcm_tag(aes, nonce, aad, ct, computed)) {
        return false;
    }
    std::copy(computed.begin(), computed.end(), tag.begin());
    return true;
#else
    (void)key;
    (void)nonce;
    (void)aad;
    (void)pt;
    (void)ct;
    (void)tag;
    return false;
#endif
}

auto gcm_open(std::span<const std::uint8_t, AURORA_GCM_KEY_BYTES> key,
              std::span<const std::uint8_t, AURORA_GCM_NONCE_BYTES> nonce, std::span<const std::uint8_t> aad,
              std::span<const std::byte> ct, std::span<const std::uint8_t, AURORA_GCM_TAG_BYTES> tag,
              std::span<std::byte> pt) -> bool {
    if (pt.size() != ct.size()) {
        return false;
    }
#ifdef AURORA_PLATFORM_WINDOWS
    KeyHandle kh;
    if (!kh.open(key)) {
        return false;
    }
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    // 标签缓冲在 `gcm_open` 里是只读视图，CNG 只写回认证结构、不回写标签。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    init_gcm_info(info, nonce, aad, const_cast<PUCHAR>(tag.data()), static_cast<ULONG>(tag.size()));
    ULONG written = 0;
    // 同 BCryptEncrypt：密文只读、明文可写，API 只收非 const 的 `PUCHAR`。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-type-const-cast)
    auto *in = reinterpret_cast<PUCHAR>(const_cast<std::byte *>(ct.data()));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto *out = reinterpret_cast<PUCHAR>(pt.data());
    const NTSTATUS st = BCryptDecrypt(kh.get(), in, static_cast<ULONG>(ct.size()), &info, nullptr, 0, out,
                                      static_cast<ULONG>(pt.size()), &written, 0);
    // 标签不匹配时 CNG 返回 0xC000A002，且输出缓冲内容不保证——故这里只认「成功且长度对齐」。
    return st >= 0 && written == static_cast<ULONG>(pt.size());
#elif defined(AURORA_STORAGE_LIBCRYPTO)
    const LibCrypto *lib = lib_crypto();
    if (lib == nullptr || ct.size() > static_cast<std::size_t>(INT_MAX)) {
        return false;
    }
    EvpCtx ctx(*lib);
    if (ctx.get() == nullptr) {
        return false;
    }
    if (lib->decrypt_init(ctx.get(), lib->aes_256_gcm(), nullptr, nullptr, nullptr) != 1) {
        return false;
    }
    if (lib->ctx_ctrl(ctx.get(), AURORA_EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(nonce.size()), nullptr) != 1) {
        return false;
    }
    if (lib->decrypt_init(ctx.get(), nullptr, nullptr, key.data(), nonce.data()) != 1) {
        return false;
    }
    int len = 0;
    if (!aad.empty() && lib->decrypt_update(ctx.get(), nullptr, &len, aad.data(), static_cast<int>(aad.size())) != 1) {
        return false;
    }
    auto *out = reinterpret_cast<unsigned char *>(pt.data());  // NOLINT(*-reinterpret-cast)
    const auto *in = reinterpret_cast<const unsigned char *>(ct.data());  // NOLINT(*-reinterpret-cast)
    if (!ct.empty() && lib->decrypt_update(ctx.get(), out, &len, in, static_cast<int>(ct.size())) != 1) {
        return false;
    }
    // EVP_CTRL_GCM_SET_TAG 的 ptr 形参是 `void *`，但它只读取标签（须摘 const 才能过签名）。
    if (lib->ctx_ctrl(ctx.get(), AURORA_EVP_CTRL_GCM_SET_TAG, static_cast<int>(tag.size()),
                      const_cast<std::uint8_t *>(tag.data())) != 1) {  // NOLINT(*-const-cast)
        return false;
    }
    // GCM 的认证在 final 里做：只有它返回 1 才说明标签匹配。
    return lib->decrypt_final(ctx.get(), nullptr, &len) == 1;
#elif defined(AURORA_PLATFORM_MACOS)
    AesEcbCipher aes(key);
    if (!aes.ok()) {
        return false;
    }
    std::array<std::uint8_t, AURORA_GCM_TAG_BYTES> expected{};
    if (!gcm_tag(aes, nonce, aad, ct, expected)) {
        return false;
    }
    // 先验标签再解密：标签不匹配时不向输出缓冲写入任何明文。
    std::uint8_t diff = 0;
    std::span<const std::uint8_t> expected_bytes{expected};
    std::span<const std::uint8_t> tag_bytes{tag};
    for (std::size_t i = 0; i < tag_bytes.size(); ++i) {
        diff = static_cast<std::uint8_t>(static_cast<unsigned>(diff) | (static_cast<unsigned>(expected_bytes[i]) ^
                                                                        static_cast<unsigned>(tag_bytes[i])));
    }
    if (diff != 0) {
        return false;
    }
    return gcm_ctr_xor(aes, nonce, ct, pt);
#else
    (void)key;
    (void)nonce;
    (void)aad;
    (void)ct;
    (void)tag;
    (void)pt;
    return false;
#endif
}

auto keystore_load(const std::string &path, std::span<std::uint8_t, AURORA_GCM_KEY_BYTES> key) -> KeyFileStatus {
#ifdef AURORA_PLATFORM_WINDOWS
    auto blob = read_file(path);
    if (!blob.has_value()) {
        std::error_code ec;
        return std::filesystem::exists(path, ec) ? KeyFileStatus::Corrupt : KeyFileStatus::Missing;
    }
    DATA_BLOB in{};
    in.pbData = blob->data();
    in.cbData = static_cast<DWORD>(blob->size());
    DATA_BLOB out{};
    if (CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) == FALSE) {
        // 跨用户读取、DPAPI 主密钥重置（改密后未迁移）都落在这里：是「有但读不出来」，不是「没有」。
        return KeyFileStatus::Corrupt;
    }
    const bool ok = out.cbData == static_cast<DWORD>(key.size());
    if (ok) {
        std::memcpy(key.data(), out.pbData, key.size());
    }
    LocalFree(out.pbData);
    return ok ? KeyFileStatus::Ok : KeyFileStatus::Corrupt;
#elif defined(AURORA_STORAGE_LIBSECRET)
    return secret_keystore_load(path, key);
#elif defined(AURORA_PLATFORM_MACOS)
    if (!keychain_available()) {
        return KeyFileStatus::Unavailable;
    }
    return macos_keystore_load(path, key);
#else
    (void)path;
    (void)key;
    return KeyFileStatus::Unavailable;
#endif
}

auto keystore_create(const std::string &path, std::span<std::uint8_t, AURORA_GCM_KEY_BYTES> key) -> KeyFileStatus {
#ifdef AURORA_PLATFORM_WINDOWS
    if (!random_bytes(key)) {
        return KeyFileStatus::Corrupt;
    }
    DATA_BLOB in{};
    in.pbData = key.data();
    in.cbData = static_cast<DWORD>(key.size());
    DATA_BLOB out{};
    if (CryptProtectData(&in, L"aurora storage master key", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                         &out) == FALSE) {
        return KeyFileStatus::Corrupt;
    }
    const bool written = write_file_atomic(path, std::span<const std::uint8_t>(out.pbData, out.cbData));
    LocalFree(out.pbData);
    return written ? KeyFileStatus::Ok : KeyFileStatus::Corrupt;
#elif defined(AURORA_STORAGE_LIBSECRET)
    return secret_keystore_create(path, key);
#elif defined(AURORA_PLATFORM_MACOS)
    if (!keychain_available()) {
        return KeyFileStatus::Unavailable;
    }
    return macos_keystore_create(path, key);
#else
    (void)path;
    (void)key;
    return KeyFileStatus::Unavailable;
#endif
}

auto keystore_delete(const std::string &path) -> void {
#ifdef AURORA_PLATFORM_WINDOWS
    std::error_code ec;
    std::filesystem::remove(path, ec);
#elif defined(AURORA_PLATFORM_MACOS)
    macos_keystore_delete(path);
#else
    // Linux Secret Service 条目由会话密钥环生命周期管理；其余平台无密钥库，无需处理。
    (void)path;
#endif
}

}  // namespace aurora::storage::detail
