// ============================================================================
// storage_crypto.cpp — 封存器接口的内置实现与线格式
// ----------------------------------------------------------------------------
// 线格式与 AAD 组成见 storage_crypto.h 的头部注释。这里只有三件事：能力查询转发、
// AES-256-GCM 封存器的封/解、按选项装配封存器。
// ============================================================================

#include "aurora/storage/storage_crypto.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>

#include "aurora/core/error_codes.gen.h"
#include "aurora/storage/detail/crypto_platform.h"

namespace aurora::storage {

namespace {

constexpr std::uint8_t AURORA_SEAL_VERSION = 1U;
constexpr std::size_t AURORA_SEAL_HEADER = 18U;  // magic 4 + version 1 + marker 1 + nonce 12
constexpr std::size_t AURORA_SEAL_NONCE_OFFSET = 6U;  // magic 4 + version 1 + marker 1
// "AURS"：四字节魔数，用于在解封前识别「这是本实现的产物」。
constexpr std::array<std::byte, 4> AURORA_SEAL_MAGIC{std::byte{0x41}, std::byte{0x55}, std::byte{0x52},
                                                     std::byte{0x53}};

/// 构造参与认证的 AAD：魔数 + 版本 + marker + context。
/// 把 context 纳入认证，密文就无法被挪到另一个 id 下解出有意义的内容。
[[nodiscard]] auto build_aad(std::uint8_t marker, std::string_view context) -> std::vector<std::uint8_t> {
    std::vector<std::uint8_t> aad;
    aad.reserve(AURORA_SEAL_MAGIC.size() + 2U + context.size());
    for (const std::byte b : AURORA_SEAL_MAGIC) {
        aad.push_back(std::to_integer<std::uint8_t>(b));
    }
    aad.push_back(AURORA_SEAL_VERSION);
    aad.push_back(marker);
    aad.insert(aad.end(), context.begin(), context.end());
    return aad;
}

/// 擦除密钥（走平台层的 secure_zero，保证不被优化掉）。
void zeroize(std::array<std::uint8_t, AURORA_STORAGE_KEY_BYTES> &key) { detail::secure_zero(key); }

/// 密钥文件路径缺失时的统一报错（宿主忘了给路径比静默落明文安全）。
[[nodiscard]] auto missing_key_path_error() -> Error {
    return make_error_raw(ErrorCode::StorageCryptoUnavailable,
                          "Storage encryption needs a master key file path, but none was provided");
}

}  // namespace

auto storage_crypto_capabilities() -> StorageCryptoCapabilities {
    StorageCryptoCapabilities caps;
    caps.cipher_backend = detail::cipher_backend_name();
    caps.keystore_backend = detail::keystore_backend_name();
    caps.cipher = detail::cipher_available();
    caps.keystore = detail::keystore_available();
    return caps;
}

// ---------- AesGcmSealer ----------

AesGcmSealer::AesGcmSealer(std::array<std::uint8_t, AURORA_STORAGE_KEY_BYTES> key) : key_(key) {}

AesGcmSealer::~AesGcmSealer() { zeroize(key_); }

auto AesGcmSealer::with_master_key(const std::array<std::uint8_t, AURORA_STORAGE_KEY_BYTES> &key)
    -> Result<std::shared_ptr<AesGcmSealer>> {
    if (!detail::cipher_available()) {
        return Result<std::shared_ptr<AesGcmSealer>>{
            make_error_raw(ErrorCode::StorageCryptoUnavailable,
                           std::string{"No AES-256-GCM implementation on this platform (cipher backend: "} +
                               detail::cipher_backend_name() + ")")};
    }
    return Result{std::shared_ptr<AesGcmSealer>(new AesGcmSealer(key))};
}

auto AesGcmSealer::from_keystore(const std::filesystem::path &key_file) -> Result<std::shared_ptr<AesGcmSealer>> {
    if (key_file.empty()) {
        return Result<std::shared_ptr<AesGcmSealer>>{missing_key_path_error()};
    }
    std::array<std::uint8_t, AURORA_STORAGE_KEY_BYTES> key{};
    const std::string path = key_file.string();
    auto status = detail::keystore_load(path, key);
    if (status == detail::KeyFileStatus::Missing) {
        status = detail::keystore_create(path, key);
    }
    if (status != detail::KeyFileStatus::Ok) {
        zeroize(key);
        const char *why =
            status == detail::KeyFileStatus::Unavailable
                ? "no platform keystore available (on Linux the Secret Service session or libsecret is "
                  "unavailable; on macOS the default keychain is unavailable or locked)"
                : "the master key entry exists but cannot be unsealed (another user's entry, or the keystore "
                  "state was reset)";
        return Result<std::shared_ptr<AesGcmSealer>>{make_error_raw(
            ErrorCode::StorageCryptoUnavailable, std::string{"Cannot obtain the storage master key: "} + why)};
    }
    if (!detail::cipher_available()) {
        zeroize(key);
        return Result<std::shared_ptr<AesGcmSealer>>{
            make_error_raw(ErrorCode::StorageCryptoUnavailable,
                           std::string{"No AES-256-GCM implementation on this platform (cipher backend: "} +
                               detail::cipher_backend_name() + ")")};
    }
    return Result{std::shared_ptr<AesGcmSealer>(new AesGcmSealer(key))};
}

auto AesGcmSealer::name() const -> std::string_view { return "aes-256-gcm"; }

auto AesGcmSealer::seal(std::span<const std::byte> plaintext, std::string_view context, std::uint8_t marker) const
    -> Result<StorageBytes> {
    std::array<std::uint8_t, detail::AURORA_GCM_NONCE_BYTES> nonce{};
    if (!detail::random_bytes(nonce)) {
        return Result<StorageBytes>{
            make_error_raw(ErrorCode::StorageCryptoUnavailable, "No secure random source for the GCM nonce")};
    }
    const auto aad = build_aad(marker, context);

    // 头单独组装再整段拷贝：偏移经 span 的 subspan 表达，全程不碰裸指针算术。
    std::array<std::byte, AURORA_SEAL_HEADER> head{};
    std::copy(AURORA_SEAL_MAGIC.begin(), AURORA_SEAL_MAGIC.end(), head.begin());
    head[4] = static_cast<std::byte>(AURORA_SEAL_VERSION);
    head[5] = static_cast<std::byte>(marker);
    auto head_tail = std::span<std::byte>{head}.subspan(AURORA_SEAL_NONCE_OFFSET);
    std::transform(nonce.begin(), nonce.end(), head_tail.begin(),
                   [](std::uint8_t b) -> std::byte { return static_cast<std::byte>(b); });

    StorageBytes out(AURORA_SEAL_HEADER + plaintext.size() + detail::AURORA_GCM_TAG_BYTES, std::byte{0});
    std::memcpy(out.data(), head.data(), head.size());
    // 尾部三段用 subspan 切：头 / 密文 / 标签，全程不碰裸指针算术。
    auto body = std::span<std::byte>{out}.subspan(AURORA_SEAL_HEADER);
    const auto ct = body.first(plaintext.size());
    const auto tag_area = body.subspan(plaintext.size());
    // 标签先算在独立缓冲里再拷回：省掉一次针对定长 span 的强制转换。
    std::array<std::uint8_t, detail::AURORA_GCM_TAG_BYTES> tag{};
    if (!detail::gcm_seal(key_, nonce, aad, plaintext, ct, tag)) {
        return Result<StorageBytes>{
            make_error_raw(ErrorCode::StorageCryptoUnavailable, "AES-256-GCM sealing failed (cipher backend error)")};
    }
    std::transform(tag.begin(), tag.end(), tag_area.begin(),
                   [](std::uint8_t b) -> std::byte { return static_cast<std::byte>(b); });
    return Result<StorageBytes>{std::move(out)};
}

auto AesGcmSealer::unseal(std::span<const std::byte> sealed, std::string_view context, std::uint8_t *marker_out) const
    -> Result<StorageBytes> {
    if (sealed.size() < AURORA_SEAL_HEADER + detail::AURORA_GCM_TAG_BYTES) {
        return Result<StorageBytes>{make_error_raw(ErrorCode::StorageDecryptFailed,
                                                   "Sealed payload is shorter than the minimum sealed header")};
    }
    const auto head = sealed.first(AURORA_SEAL_HEADER);
    // 魔数不匹配说明这条记录不是本实现的产物（换了封存器，或文件根本不是密文）。
    if (!std::equal(AURORA_SEAL_MAGIC.begin(), AURORA_SEAL_MAGIC.end(), head.begin())) {
        return Result<StorageBytes>{make_error_raw(
            ErrorCode::StorageDecryptFailed,
            "Sealed payload is not in the aurora seal format (magic mismatch); a different sealer produced it")};
    }
    const auto version = std::to_integer<std::uint8_t>(head[4]);
    if (version != AURORA_SEAL_VERSION) {
        return Result<StorageBytes>{make_error_raw(
            ErrorCode::StorageDecryptFailed,
            "Sealed payload format version " + std::to_string(version) + " is not supported by this build")};
    }
    const auto marker = std::to_integer<std::uint8_t>(head[5]);
    std::array<std::uint8_t, detail::AURORA_GCM_NONCE_BYTES> nonce{};
    std::transform(head.begin() + 6, head.begin() + 6 + static_cast<std::ptrdiff_t>(nonce.size()), nonce.begin(),
                   [](std::byte b) -> std::uint8_t { return std::to_integer<std::uint8_t>(b); });

    const std::size_t ct_size = sealed.size() - AURORA_SEAL_HEADER - detail::AURORA_GCM_TAG_BYTES;
    auto body = sealed.subspan(AURORA_SEAL_HEADER);
    const auto ct = body.first(ct_size);
    const auto tag_area = body.subspan(ct_size);
    std::array<std::uint8_t, detail::AURORA_GCM_TAG_BYTES> tag{};
    std::transform(tag_area.begin(), tag_area.end(), tag.begin(),
                   [](std::byte b) -> std::uint8_t { return std::to_integer<std::uint8_t>(b); });

    const auto aad = build_aad(marker, context);
    StorageBytes out(ct_size);
    if (!detail::gcm_open(key_, nonce, aad, ct, tag, out)) {
        return Result<StorageBytes>{make_error_raw(
            ErrorCode::StorageDecryptFailed,
            "Sealed payload failed authentication: wrong master key, tampered ciphertext, or the record was moved "
            "to a different id")};
    }
    if (marker_out != nullptr) {
        *marker_out = marker;
    }
    return Result<StorageBytes>{std::move(out)};
}

// ---------- 装配 ----------

auto make_storage_sealer(const StorageEncryptionOptions &opts, const std::filesystem::path &key_file)
    -> Result<std::shared_ptr<StorageSealer>> {
    // 自定义封存器完全接管：不看 key_source / host_key（它们只服务于内置实现）。
    if (opts.custom_sealer != nullptr) {
        return Result{opts.custom_sealer};
    }
    if (!opts.enabled) {
        return Result{std::shared_ptr<StorageSealer>{}};  // 空封存器 = 不封存
    }
    if (opts.key_source == StorageKeySource::HostProvided) {
        auto sealer = AesGcmSealer::with_master_key(opts.host_key);
        if (!sealer) {
            return Result<std::shared_ptr<StorageSealer>>{sealer.error()};
        }
        return Result{std::shared_ptr<StorageSealer>{sealer.value()}};
    }
    auto sealer = AesGcmSealer::from_keystore(key_file);
    if (!sealer) {
        return Result<std::shared_ptr<StorageSealer>>{sealer.error()};
    }
    return Result{std::shared_ptr<StorageSealer>{sealer.value()}};
}

}  // namespace aurora::storage
