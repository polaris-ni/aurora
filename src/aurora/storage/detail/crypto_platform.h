#pragma once

// ============================================================================
// crypto_platform.h — 存储加密的平台密码学原语（内部头，不随伞头导出）
// ----------------------------------------------------------------------------
// 只做三件本平台才能做的事：随机字节、AES-256-GCM、密钥库封装。上层
// （`storage_crypto.cpp` / `AesGcmSealer`）不感知具体后端，平台缺失时以
// `false` / `Unavailable` 如实汇报，由上层转成结构化错误。密钥库在 Windows 走
// DPAPI、Linux 走 Secret Service（libsecret 运行期 dlopen）、macOS 走 Keychain
// （Security.framework），其余平台如实缺位。
// ============================================================================

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace aurora::storage::detail {

/// @brief AES-256-GCM 参数（与 NIST SP 800-38D 一致，非实现自选）。
constexpr std::size_t AURORA_GCM_KEY_BYTES = 32;
constexpr std::size_t AURORA_GCM_NONCE_BYTES = 12;
constexpr std::size_t AURORA_GCM_TAG_BYTES = 16;

/// @brief 密码学后端标识（诊断用，恒为静态字符串）。
/// @return `bcrypt`（Windows CNG）/ `libcrypto`（POSIX，dlopen）/ `commoncrypto`（macOS CommonCrypto）/ `none`。
[[nodiscard]] auto cipher_backend_name() -> const char *;

/// @brief 密钥库后端标识（诊断用，恒为静态字符串）。
/// @return `dpapi`（Windows）/ `secret-service`（Linux，libsecret 运行期可用）/ `keychain`（macOS，默认
///         Keychain 可用）/ `none`（其余或不可用）。
[[nodiscard]] auto keystore_backend_name() -> const char *;

/// @brief 本平台是否具备可用的 AES-256-GCM 实现（惰性探测并缓存）。
/// @return 可用为 true。
[[nodiscard]] auto cipher_available() -> bool;

/// @brief 本平台是否具备可用的密钥库（惰性探测并缓存）。
/// @return 可用为 true。
[[nodiscard]] auto keystore_available() -> bool;

/// @brief 密码学随机字节（BCryptGenRandom / getentropy / arc4random_buf 等价物）。
/// @param out 待填充缓冲。
/// @return 成功为 true；平台无安全随机源为 false。
[[nodiscard]] auto random_bytes(std::span<std::uint8_t> out) -> bool;

/// @brief 擦除一段敏感内存，且保证不被优化掉（Windows `SecureZeroMemory` / POSIX volatile 写）。
/// @param bytes 待擦除缓冲。
auto secure_zero(std::span<std::uint8_t> bytes) -> void;

/// @brief AES-256-GCM 加密（调用方保证 `ct` 与 `pt` 等长）。
/// @param key 32 字节密钥。
/// @param nonce 12 字节 nonce（**每次封存必须唯一**，由上层随机生成）。
/// @param aad 附加认证数据（不加密，但参与标签）。
/// @param pt 明文。
/// @param ct 密文输出（等长）。
/// @param tag 16 字节标签输出。
/// @return 成功为 true；后端不可用或参数非法为 false。
[[nodiscard]] auto gcm_seal(std::span<const std::uint8_t, AURORA_GCM_KEY_BYTES> key,
                            std::span<const std::uint8_t, AURORA_GCM_NONCE_BYTES> nonce,
                            std::span<const std::uint8_t> aad, std::span<const std::byte> pt, std::span<std::byte> ct,
                            std::span<std::uint8_t, AURORA_GCM_TAG_BYTES> tag) -> bool;

/// @brief AES-256-GCM 解密并校验标签（调用方保证 `pt` 与 `ct` 等长）。
/// @param key 32 字节密钥。
/// @param nonce 12 字节 nonce（须与封存时一致）。
/// @param aad 附加认证数据（须与封存时逐字节一致）。
/// @param ct 密文。
/// @param tag 16 字节标签（来自封存产物）。
/// @param pt 明文输出（等长；认证失败时不保证内容有意义）。
/// @return 认证通过为 true；标签不匹配 / 后端不可用为 false。
[[nodiscard]] auto gcm_open(std::span<const std::uint8_t, AURORA_GCM_KEY_BYTES> key,
                            std::span<const std::uint8_t, AURORA_GCM_NONCE_BYTES> nonce,
                            std::span<const std::uint8_t> aad, std::span<const std::byte> ct,
                            std::span<const std::uint8_t, AURORA_GCM_TAG_BYTES> tag, std::span<std::byte> pt) -> bool;

/// @brief 密钥库读取结果（区分「还没有密钥」与「有但读不出来」，前者触发生成）。
enum class KeyFileStatus : std::uint8_t {
    Ok,  ///< 成功取回主密钥
    Missing,  ///< 密钥文件不存在（首用）
    Unavailable,  ///< 本平台无密钥库
    Corrupt,  ///< 文件存在但解密/长度校验失败（跨用户、被改动或密钥库状态丢失）
};

/// @brief 从平台密钥库取回主密钥（Windows：DPAPI 解封装；Linux：Secret Service 条目；macOS：Keychain 条目）。
/// @param path 密钥标识：Windows 为密钥文件路径，Linux 为 Secret Service 条目的 `id` 属性，macOS 为
///        Keychain generic password 的 account。
/// @param key 输出：32 字节主密钥（仅 `Ok` 时有效）。
/// @return 读取状态。
[[nodiscard]] auto keystore_load(const std::string &path, std::span<std::uint8_t, AURORA_GCM_KEY_BYTES> key)
    -> KeyFileStatus;

/// @brief 生成一枚随机主密钥并写入平台密钥库（Windows：DPAPI 封装后落盘；Linux：Secret Service 条目；macOS：
///        Keychain 条目）。
/// @param path 密钥标识：Windows 为密钥文件路径，Linux 为 Secret Service 条目的 `id` 属性，macOS 为
///        Keychain generic password 的 account。
/// @param key 输出：32 字节主密钥（仅 `Ok` 时有效）。
/// @return 写入状态。
[[nodiscard]] auto keystore_create(const std::string &path, std::span<std::uint8_t, AURORA_GCM_KEY_BYTES> key)
    -> KeyFileStatus;

/// @brief 删除平台密钥库中的主密钥条目（测试清理用；文件型密钥库删除对应文件，未落盘的后端删除条目或留空操作）。
/// @param path 密钥标识（与 `keystore_load` / `keystore_create` 同口径）。
auto keystore_delete(const std::string &path) -> void;

}  // namespace aurora::storage::detail
