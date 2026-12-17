#pragma once

/// @brief 存储静态加密的可插拔封存器（默认实现 = 平台密码学栈上的 AES-256-GCM）。
/// @file storage_crypto.h
///
/// 加密是**可选**（`StorageEncryptionOptions::enabled`，缺省关闭）、**可插拔**（`StorageSealer`）、
/// **可定制**（`custom_sealer` 完全接管算法与密钥管理）。见 ARCHITECTURE.md §4.8。

// ============================================================================
// storage_crypto.h — 载荷封存器接口 + 内置 AES-256-GCM 实现
// ----------------------------------------------------------------------------
// 门面在 `Storage::create` 时按选项装配一枚封存器，用 `SealedBackend` 装饰真实后端：
// 写路径把载荷封存成 `StorageBytes` 并把编码标为 `Sealed`，读路径解封并还原原始编码。
// 后端（文件 / SQLite / 自定义）只认字节，对密钥与算法零知识——这是「可插拔」的落点。
//
// 内置封存器的线格式（小端无关，全部显式字节序）：
// @code
//   offset  size  field
//   0       4     magic "AURS"
//   4       1     format version (= 1)
//   5       1     marker（调用方自定义字节，用于记录原始编码；参与认证）
//   6       12    nonce
//   18      n     ciphertext（与明文等长）
//   18+n    16    GCM tag
// @endcode
// AAD = `"AURS" || version || marker || context`，故 context（门面传记录 id）被绑定进认证标签：
// 把某条记录的密文挪到另一个 id 下会直接认证失败，而不是解出一份错乱数据。
// ============================================================================

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>

#include "aurora/core/result.h"
#include "aurora/storage/storage_types.h"

namespace aurora::storage {

/// @brief 内置封存器的密钥长度（AES-256）。
constexpr std::size_t AURORA_STORAGE_KEY_BYTES = 32;

/// @brief 静态加密能力快照：回答「这台机器上能不能加密、走的是哪套后端」。
///
/// 能力缺失时**不静默降级为明文**——`Storage::create` 会直接返回
/// `storage-crypto-unavailable`，由宿主决定改用宿主密钥还是放弃加密。
struct StorageCryptoCapabilities {
    bool cipher = false;  ///< 是否有可用的 AES-256-GCM 实现
    bool keystore = false;  ///< 是否有可用的平台密钥库（能安全保存主密钥）
    const char *cipher_backend = "none";  ///< 密码学后端名：`bcrypt` / `libcrypto` / `commoncrypto` / `none`
    const char *keystore_backend = "none";  ///< 密钥库后端名：`dpapi` / `secret-service` / `keychain` / `none`
};

/// @brief 查询本平台静态加密能力（纯查询，不触发密钥生成、不碰磁盘）。
/// @return 能力快照；后端名恒为静态字符串，无需释放。
[[nodiscard]] auto storage_crypto_capabilities() -> StorageCryptoCapabilities;

/// @brief 载荷封存器接口：把明文封装成自描述的字节串，并能反向还原。
///
/// 实现方只需保证 `seal` 的产物能被**同一实现**的 `unseal` 还原，且篡改 / 错 context 时返回错误。
/// 库不对密文格式做任何假设——认证、完整性、算法标识全部由实现自己负责。
/// @note Thread: `seal` / `unseal` 须可被多线程并发调用（存储门面在锁内调用，但异步 API 可能并发）。
class StorageSealer {
  public:
    StorageSealer() = default;
    virtual ~StorageSealer() = default;

    StorageSealer(const StorageSealer &) = delete;
    auto operator=(const StorageSealer &) -> StorageSealer & = delete;
    StorageSealer(StorageSealer &&) = delete;
    auto operator=(StorageSealer &&) -> StorageSealer & = delete;

    /// @brief 封存器名（诊断与错误信息用，如 `aes-256-gcm`）。
    /// @return 静态字符串视图；须在对象生命周期内有效。
    [[nodiscard]] virtual auto name() const -> std::string_view = 0;

    /// @brief 封存一段载荷。
    /// @param plaintext 明文（序列化后的载荷）。
    /// @param context 绑定上下文（门面传记录 id）：实现应把它并入认证，使密文不能跨记录挪用。
    /// @param marker 调用方自定义字节（门面传原始编码，供解封后还原），实现须原样保留且纳入认证。
    /// @return 成功携带密文（含实现自定义的头与认证标签）；失败携带错误。
    [[nodiscard]] virtual auto seal(std::span<const std::byte> plaintext, std::string_view context,
                                    std::uint8_t marker) const -> Result<StorageBytes> = 0;

    /// @brief 解封一段载荷。
    /// @param sealed `seal` 的产物（或磁盘上读回的等价字节）。
    /// @param context 与封存时相同的上下文；不一致须报错而不是返回垃圾数据。
    /// @param marker_out 非空时回传封存时的 marker 字节。
    /// @return 成功携带明文；认证失败 / 格式不识别返回错误。
    [[nodiscard]] virtual auto unseal(std::span<const std::byte> sealed, std::string_view context,
                                      std::uint8_t *marker_out) const -> Result<StorageBytes> = 0;
};

/// @brief 内置封存器：AES-256-GCM（96 位 nonce、128 位标签），经平台密码学栈实现。
///
/// 密钥来源两路：平台密钥库（Windows DPAPI 封装后落盘、Linux Secret Service 条目、macOS Keychain 条目）或宿主
/// 直接给定 32 字节。
/// 每次封存重新生成 nonce，故同一明文两次封存的密文不同。
class AesGcmSealer final : public StorageSealer {
  public:
    /// @brief 用宿主给定的 32 字节主密钥构造。
    /// @param key 主密钥（32 字节）；传入后由本对象持有，析构时清零。
    /// @return 成功携带封存器；本平台无 AES-256-GCM 实现时为 `storage-crypto-unavailable`。
    [[nodiscard]] static auto with_master_key(const std::array<std::uint8_t, AURORA_STORAGE_KEY_BYTES> &key)
        -> Result<std::shared_ptr<AesGcmSealer>>;

    /// @brief 从平台密钥库取回主密钥；条目不存在时生成一枚并写入密钥库。
    /// @param key_file 密钥标识：Windows 为密钥文件路径（内容为 DPAPI 封装后的不可读字节），
    ///        Linux 为 Secret Service 条目的 `id` 属性、macOS 为 Keychain generic password 的 account（均不落盘）。
    ///        不同标识对应不同主密钥。
    /// @return 成功携带封存器；密钥库不可用、条目损坏或认证失败返回错误。
    /// @note 首次调用会**写入**平台密钥库；Windows 多进程同时首用由「先写临时文件再 rename」保证
    ///       最终一致（后者胜出，先写者已读到的密钥会失效）——故推荐在应用启动期单点调用一次。
    [[nodiscard]] static auto from_keystore(const std::filesystem::path &key_file)
        -> Result<std::shared_ptr<AesGcmSealer>>;

    /// @brief 封存器名（恒为 `aes-256-gcm`）。
    /// @return 静态字符串视图。
    [[nodiscard]] auto name() const -> std::string_view override;

    /// @brief 封存一段载荷（每次重新取随机 nonce）。
    /// @param plaintext 明文。
    /// @param context 绑定上下文（门面传记录 id）。
    /// @param marker 原样保留并纳入认证的调用方字节。
    /// @return 成功携带 `AURS` 头 + 密文 + 标签；随机源或密码学后端失败返回错误。
    [[nodiscard]] auto seal(std::span<const std::byte> plaintext, std::string_view context, std::uint8_t marker) const
        -> Result<StorageBytes> override;

    /// @brief 解封并校验认证标签。
    /// @param sealed `seal` 的产物。
    /// @param context 须与封存时一致。
    /// @param marker_out 非空时回传 marker 字节。
    /// @return 成功携带明文；格式不识别或认证失败返回 `storage-decrypt-failed`。
    [[nodiscard]] auto unseal(std::span<const std::byte> sealed, std::string_view context,
                              std::uint8_t *marker_out) const -> Result<StorageBytes> override;

    /// @brief 析构：清零持有的主密钥。
    ~AesGcmSealer() override;

    AesGcmSealer(const AesGcmSealer &) = delete;
    auto operator=(const AesGcmSealer &) -> AesGcmSealer & = delete;
    AesGcmSealer(AesGcmSealer &&) = delete;
    auto operator=(AesGcmSealer &&) -> AesGcmSealer & = delete;

  private:
    explicit AesGcmSealer(std::array<std::uint8_t, AURORA_STORAGE_KEY_BYTES> key);

    std::array<std::uint8_t, AURORA_STORAGE_KEY_BYTES> key_{};
};

/// @brief 按选项装配封存器——`Storage::create` 用的就是这条路径，宿主亦可直接复用。
/// @param opts 加密选项。
/// @param key_file 内置封存器的密钥文件路径（`custom_sealer` 非空时忽略）。
/// @return 成功携带封存器；选项要求加密但本平台缺能力时返回 `storage-crypto-unavailable`。
[[nodiscard]] auto make_storage_sealer(const StorageEncryptionOptions &opts, const std::filesystem::path &key_file)
    -> Result<std::shared_ptr<StorageSealer>>;

}  // namespace aurora::storage
