#pragma once

/// @brief 发布语义标记：关闭来源的等值去重（specification/02-state.md §3.3）。
/// @file publish.h

/// @brief Aurora 根命名空间：库的公共 API 均声明在其下。
namespace aurora {

/// @brief 取消等值去重的具名标记：创建来源或派生时传入，表示每次提交都通知。
struct AlwaysPublish {};

/// @brief `AlwaysPublish` 的便捷常量（`au::always_publish`）。
/// 公共标记对象按「表达式中的谓词」用 snake_case，与 `std::nullopt` / `std::in_place`
/// 一类 sentinel 同一惯例；全大写会读成可配置常量。
/// NOLINTNEXTLINE(readability-identifier-naming)
inline constexpr AlwaysPublish always_publish{};

}  // namespace aurora
