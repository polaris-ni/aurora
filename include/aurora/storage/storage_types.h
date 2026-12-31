#pragma once

// ============================================================================
// storage_types.h — 存储抽象层核心类型（值模型 / 信封 / 变更事件）
// ----------------------------------------------------------------------------
// 这些是存储子系统对「不变量」的声明：后端只认 `StorageRecord` 信封，门面负责在
// 用户视角的 `id → value`（Json 或原生二进制）与内部信封之间转换，使后端零语义负担。
// 见 ARCHITECTURE.md §4.8。
// ============================================================================

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "aurora/core/enum_traits.h"
#include "aurora/core/json.h"

namespace aurora::storage {

class StorageSealer;

/// @brief 二进制载荷类型（对标 Room BLOB / Realm data / Hive 二进制）。
using StorageBytes = std::vector<std::byte>;

/// @brief 载荷线格式：决定后端如何落盘与反序列化路由。
///
/// `Sealed` 表示「载荷已被主密钥封存」：此时 `payload` 恒为 `StorageBytes`，内容是按
/// `storage_crypto.h` 所述格式封装的密文。原始编码记在密文头部的 marker 字节里，故解密后
/// 能还原为 `Json` 或 `Binary`。后端只把它当二进制落盘，不需理解密钥。
enum class StorageEncoding : std::uint8_t { Json = 0, Binary = 1, Sealed = 2 };

/// @brief 值模型放宽（对标 Room/Core Data/Realm/Hive 的一等公民二进制）：
///         要么 JSON 值（默认、人类可读、可迁移），要么原生二进制（零 base64 膨胀）。
using StorageValue = std::variant<json::Value, StorageBytes>;

/// @brief 持久化记录信封。后端只认信封，不认裸 value。
/// 字段按对齐重排并去 optional（mtime 缺失=epoch、blob_ref 空=无）：本机 sizeof 160B → 144B。
struct StorageRecord {
    std::string id;  ///< 记录主键
    std::string type;  ///< ""/"__raw__" = 无类型（裸 value）；否则为 StorageSerializable 的类型标签
    std::uint32_t version = 1;  ///< 落盘时的类型版本号；读取时小于 storage_version<T> 当前值则先经 migrate_storage 升版
    StorageEncoding encoding = StorageEncoding::Json;  ///< 载荷线格式
    std::chrono::system_clock::time_point mtime;  ///< 最后写入时间；缺失/未知 = epoch（非 optional，省 8B/记录）
    StorageValue payload;  ///< 用户实际 value（Json 或原生二进制）
    std::string blob_ref;  ///< 二进制 sidecar 相对路径（如 `<enc>.bin`）；空 = 无（非 optional，省 8B/记录）
};

/// @brief 变更通知事件（始终在主线程发射，便于 UI 订阅）。
struct StorageChange {
    /// @brief 变更事件类型（Batch = 事务提交后的汇总通知）。
    enum class Operation : std::uint8_t { Put, Remove, Clear, Batch };
    Operation op;  ///< 本次变更的类型
    std::string id;  ///< Put/Remove：受影响的 id；Clear/Batch：空
};

/// @brief 变更回调签名。
using StorageChangeCallback = std::function<void(const StorageChange &)>;

/// @brief 静态加密的主密钥来源。
enum class StorageKeySource : std::uint8_t {
    Keystore = 0,  ///< 平台密钥库（Windows DPAPI / Linux Secret Service；macOS 待建）：首次使用时自动生成并保存
    HostProvided = 1,  ///< 宿主给定 32 字节主密钥：无密钥库的平台或宿主自管口令派生时使用
};

/// @brief 静态加密选项（默认关闭；关闭时落盘形态与引入加密前逐字节一致）。
///
/// 三个层次，从「零代码」到「全自定义」：
/// - `enabled = false`（默认）：不封存，载荷明文落盘。
/// - `enabled` + `key_source`：用内置 AES-256-GCM 封存器，主密钥来自平台密钥库或宿主给定。
/// - `custom_sealer` 非空：**完全接管**，内置实现与 `key_source` / `host_key` 全部不参与。
struct StorageEncryptionOptions {
    bool enabled = false;  ///< 是否对载荷做静态加密封存
    StorageKeySource key_source = StorageKeySource::Keystore;  ///< 主密钥来源（仅内置封存器使用）
    std::array<std::uint8_t, 32> host_key{};  ///< `HostProvided` 时的 32 字节主密钥（其余来源忽略）
    /// @brief 自定义封存器（算法 / 密钥管理全由宿主决定，见 `storage_crypto.h`）。
    ///        非空即接管封存：`key_source` 与 `host_key` 被忽略，`enabled` 也按 true 处理。
    std::shared_ptr<StorageSealer> custom_sealer;
};

/// @brief `FilesystemBackend` 构造选项（默认文件系统后端）。
struct FilesystemOptions {
    std::filesystem::path root;  ///< 记录目录；空 → preferences::default_config_dir()/"aurora_storage"
    bool auto_create_dir = true;  ///< 父目录不存在时自动创建
    bool cross_process_lock = false;  ///< 跨进程 advisory 文件锁（LockFileEx / flock）
    StorageEncryptionOptions encryption;  ///< 静态加密（由 `Storage::create` 装配，后端本身不实现）
};

/// @brief `SqliteBackend` 构造选项（可选后端，需 `AURORA_ENABLE_STORAGE_SQLITE`）。
struct SqliteOptions {
    std::filesystem::path path;  ///< 数据库文件路径；空 → preferences::default_config_dir()/"aurora_storage.db"
    bool in_memory = false;  ///< 使用 `:memory:` 库（进程生命周期，不落盘）
    bool wal = true;  ///< 文件库启用 WAL 日志模式（in_memory 时忽略）
    StorageEncryptionOptions
        encryption;  ///< 静态加密（由 `Storage::create` 装配，后端本身不实现；密钥标识为 `<库路径>.key`）
};

}  // namespace aurora::storage

namespace aurora {
AURORA_ENUM_STRINGIFY(storage::StorageEncoding, storage::StorageEncoding::Json, storage::StorageEncoding::Binary,
                      storage::StorageEncoding::Sealed);
AURORA_ENUM_STRINGIFY(storage::StorageChange::Operation, storage::StorageChange::Operation::Put,
                      storage::StorageChange::Operation::Remove, storage::StorageChange::Operation::Clear,
                      storage::StorageChange::Operation::Batch);
AURORA_ENUM_STRINGIFY(storage::StorageKeySource, storage::StorageKeySource::Keystore,
                      storage::StorageKeySource::HostProvided);
}  // namespace aurora
