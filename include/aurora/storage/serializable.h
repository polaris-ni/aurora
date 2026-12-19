#pragma once

// ============================================================================
// serializable.h — 类型化持久化定制点（非侵入式 ADL）
// ----------------------------------------------------------------------------
// 存储层只认信封；「具体类型 ⇄ 信封」由调用方经 ADL 自由函数定制（与 `serialization`
// 的 `to_json(const Widget&)` 风格一致，不强制成员函数、不改既有类型可见性）。
// 提供两条线格式：JSON（默认、可读、可迁移）与原生二进制（对标 Hive TypeAdapter /
// Realm data，零 JSON 开销）。见 ARCHITECTURE.md §4.8。
// ============================================================================

#include <concepts>
#include <string>

#include "aurora/core/result.h"  // Result 返回类型（勿依赖调用方传递包含）
#include "aurora/storage/storage_types.h"

namespace aurora::storage {

// 定制点 ADL 约定：三个定制点均以 `const T*` 指针作**首/实参**触发 ADL——
// 零参模板（`storage_version<T>()`）依赖「显式模板实参参与 ADL」这条 GCC/MSVC
// 均未实现的标准冷门规则，会静默回退默认实现。指针实参 + 用户命名空间内的
// 非模板同名函数是全编译器一致的可靠姿势。
// 覆写示例（置于 T 所在命名空间）：
// `inline auto storage_version(const MyType*) -> std::uint32_t { return 2; }`

/// @brief 类型 T 的持久化版本号默认实现：恒为 1。门面 put\<T\>/get\<T\> 据它与记录版本差触发迁移钩子。
/// @tparam T 待持久化类型（ADL 标签指针的指向类型）。
/// @return 版本号 1（用户命名空间可覆写为当前版本）。
template <typename T>
constexpr auto storage_version(const T * /*tag*/) -> std::uint32_t {
    return 1;
}

/// @brief 默认类型标签（默认 typeid 短名；可覆盖以得到稳定、可读的 type 字符串）。
/// 返回函数内 static 缓存的 const 引用：`get<T>` 的类型比较零分配（此前每次调用都重建
/// 字符串，长命名空间名会堆分配）。覆写者仍可按值返回 `std::string`；推荐返回短标签
/// （≤15 字符，如 "ws"）——走 SSO 零堆分配，且跨版本/重构稳定（typeid mangled 名在移动
/// 命名空间后会变，反会破坏持久化类型检查）。
/// @tparam T 待持久化类型（typeid 的指向类型）。
/// @return T 的类型标签字符串常量引用（进程内缓存，地址稳定）。
template <typename T>
auto storage_type_name(const T * /*tag*/) -> const std::string & {
    // 惰性构造的函数内 static（typeid 名要运行期才拿得到，无法常量初始化）：模板每个实例各建一份、
    // 首建时刻与跨 TU 静态初始化顺序无关（本检查的担心面）。仅浏览器口径命中——native 遍同一份
    // 代码不报（CODING_STANDARDS.md §5.2 的口径差异）。
    // NOLINTNEXTLINE(bugprone-dynamic-static-initializers)
    static const std::string NAME = typeid(T).name();  // 线程安全静态初始化，跨 TU 唯一
    return NAME;
}

/// @brief 默认迁移钩子（JSON 线）：不迁移（原样返回）。旧版本记录反序列化前会经此钩子升级。
/// @tparam T 待持久化类型（ADL 标签指针的指向类型）。
/// @param j 按旧版本反序列化的 JSON（old_version 未命名，默认实现忽略）。
/// @return 升格后的 JSON（默认实现原样透传）。
template <typename T>
auto migrate_storage(std::uint32_t /*old_version*/, const T * /*tag*/, json::Value j) -> Result<json::Value> {
    return Result{std::move(j)};
}

/// @brief 默认迁移钩子（二进制线）：不迁移（原样返回）。与 JSON 重载同语义。
/// @tparam T 待持久化类型（ADL 标签指针的指向类型）。
/// @param b 按旧版本读出的原始字节（old_version 未命名，默认实现忽略）。
/// @return 升格后的字节（默认实现原样透传）。
template <typename T>
auto migrate_storage(std::uint32_t /*old_version*/, const T * /*tag*/, StorageBytes b) -> Result<StorageBytes> {
    return Result<StorageBytes>{std::move(b)};
}

/// @brief 默认降版钩子（JSON 线）：**不降版**，直接报 `storage-version-unsupported`。
///
/// 记录版本高于当前 `storage_version<T>()` 时（新版写、旧版读）走这里。默认实现刻意返回错误而不是
/// 原样透传——透传会让旧版按自己的老结构去解析新字段，解析「成功」得到的是错数据，比读不出来更糟。
/// 需要跨版本回读的类型在自身命名空间里覆写本函数，把新结构折回当前版本：
/// `inline auto downgrade_storage(std::uint32_t v, const MyType*, aurora::json::Value j) ->
/// aurora::Result<aurora::json::Value>`
/// @tparam T 待持久化类型（ADL 标签指针的指向类型）。
/// @param new_version 记录的落盘版本号（高于当前版本，进错误 detail）。
/// @return 折回当前版本后的 JSON；默认返回 `storage-version-unsupported`。
/// @note 载荷参数刻意不命名、且按常引用收——默认实现既不检视也不接管它（检视了就等于按某个假设
///       去解析新结构）。宿主的覆写照常按值收并 `std::move` 返回：调用点传右值，非模板版本优先于
///       本模板，故两种形态都接得上。
template <typename T>
auto downgrade_storage(std::uint32_t new_version, const T * /*tag*/, const json::Value & /*j*/) -> Result<json::Value> {
    return Result<json::Value>{make_error_raw(
        ErrorCode::StorageVersionUnsupported,
        "record version " + std::to_string(new_version) + " is newer than this build supports; no downgrade hook")};
}

/// @brief 默认降版钩子（二进制线）：同 JSON 重载，默认报 `storage-version-unsupported`。
/// @tparam T 待持久化类型（ADL 标签指针的指向类型）。
/// @param new_version 记录的落盘版本号（高于当前版本，进错误 detail）。
/// @return 折回当前版本后的字节；默认返回 `storage-version-unsupported`。
/// @note 载荷参数刻意不命名——同 JSON 重载：默认实现既不检视也不接管它。
template <typename T>
auto downgrade_storage(std::uint32_t new_version, const T * /*tag*/, const StorageBytes & /*b*/)
    -> Result<StorageBytes> {
    return Result<StorageBytes>{make_error_raw(
        ErrorCode::StorageVersionUnsupported,
        "record version " + std::to_string(new_version) + " is newer than this build supports; no downgrade hook")};
}

/// @brief 类型 T 可经 JSON 持久化的充要条件（默认线格式）。
/// @tparam T 待判定类型。
template <typename T>
concept StorageSerializable = requires(const T &t, T &out, const json::Value &j) {
    { to_storage_json(t) } -> std::convertible_to<json::Value>;
    { from_storage_json(out, j) } -> std::convertible_to<Result<void>>;
};

/// @brief 类型 T 可经原生二进制持久化的充要条件（绕过 JSON，对标 Hive/Realm）。
/// @tparam T 待判定类型。
template <typename T>
concept StorageBinarySerializable = requires(const T &t, T &out, const StorageBytes &b) {
    { to_storage_bytes(t) } -> std::convertible_to<StorageBytes>;
    { from_storage_bytes(out, b) } -> std::convertible_to<Result<void>>;
};

/// @brief 门面 put\<T\>/get\<T\> 接受的充要条件：满足 JSON 或二进制任一 + 可默认构造。
/// @tparam T 待判定类型。
template <typename T>
concept StorageStorable = (StorageSerializable<T> || StorageBinarySerializable<T>) && std::default_initializable<T>;

}  // namespace aurora::storage
