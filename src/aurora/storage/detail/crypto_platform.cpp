// ============================================================================
// crypto_platform.cpp — 存储加密的平台密码学原语实现
// ----------------------------------------------------------------------------
// 四分支：Windows（CNG + DPAPI）/ 非 macOS unix（dlopen libcrypto）/ macOS（如实
// 报告缺失）/ 其余（如实报告缺失）。POSIX 采用 dlopen 而非链接时依赖：libcrypto 在
// Linux 发行版里几乎恒在，但把它写进构建依赖会让「一个可选的存储加密」反向拖进一整
// 套密码学库；同时 macOS 上它并非系统库，且 macOS 26 的 dyld 对第三方签名的 libcrypto
// 强制 abort（见下方 AURORA_STORAGE_LIBCRYPTO 注释），故 macOS 不走该路径。
// EVP_* 全部以不透明句柄交互，故自声明原型不会与库内结构布局耦合。
// ============================================================================

#include "aurora/storage/detail/crypto_platform.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "aurora/core/log.h"
#include "aurora/core/platform.h"

// libcrypto dlopen 路径只启用非 macOS 的 unix：macOS 26 的 dyld 把第三方签名的
// libcrypto 判为「unsafe way」加载并强制 abort 整个进程（CI runner 实证，进程级
// 不可捕获，本地无此环境），故 macOS 对 cipher 如实报告缺失；真实现（CommonCrypto
// / Keychain）按 ARCHITECTURE.md §4.8 待另行落地。random_bytes / secure_zero /
// keystore 的 POSIX 实现不涉及 dlopen，macOS 照常使用。
#if defined(AURORA_PLATFORM_UNIX) && !defined(AURORA_PLATFORM_WASM) && !defined(AURORA_PLATFORM_MACOS)
#define AURORA_STORAGE_LIBCRYPTO 1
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
#elif defined(AURORA_STORAGE_LIBCRYPTO)
#include <dlfcn.h>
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

#else

// 其余平台（WASM 等）：无密码学栈，能力查询恒 false。

#endif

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

}  // namespace

auto cipher_backend_name() -> const char * {
#ifdef AURORA_PLATFORM_WINDOWS
    return "bcrypt";
#elif defined(AURORA_STORAGE_LIBCRYPTO)
    return "libcrypto";
#else
    return "none";
#endif
}

auto keystore_backend_name() -> const char * {
#ifdef AURORA_PLATFORM_WINDOWS
    return "dpapi";
#else
    return "none";
#endif
}

auto cipher_available() -> bool {
#ifdef AURORA_PLATFORM_WINDOWS
    return aes_gcm_algorithm() != nullptr;
#elif defined(AURORA_STORAGE_LIBCRYPTO)
    return lib_crypto() != nullptr;
#else
    return false;
#endif
}

auto keystore_available() -> bool {
#ifdef AURORA_PLATFORM_WINDOWS
    return true;  // DPAPI 自 Win2000 起恒在，不依赖用户配置以外的状态
#else
    return false;  // macOS Keychain / Linux Secret Service：待建（见 ARCHITECTURE.md §4.8）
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
#else
    (void)path;
    (void)key;
    return KeyFileStatus::Unavailable;
#endif
}

}  // namespace aurora::storage::detail
