#pragma once

#include <cstdint>
#include <exception>
#include <functional>
#include <string_view>

#include "aurora/core/enum_traits.h"
#include "aurora/core/log.h"

namespace aurora {

/// @brief 严格模式（specification/01-core.md §4.3 / CI 用）。
///
/// `StrictMode::On` 时，`Diagnostics::degraded` 升级为 **error**（硬失败），
/// 用于 CI 把「降级渲染 / 深度超限」等本应容忍的问题变为构建阻断。
///
/// 已迁移到 Application 上下文：`au::App().strict_mode(On).run()` 会在运行期
/// 把线程级开关设为 On；`Application` 也提供 `set_strict_mode()` / `strict_mode()`。
/// 旧的全局 `aurora::set_strict_mode()` 仍保留，供无 App 上下文的场景（如单元测试）。
enum class StrictMode : std::uint8_t { Off = 0, On = 1 };
AURORA_ENUM_STRINGIFY(StrictMode, StrictMode::Off, StrictMode::On);

namespace detail {
/// @brief 线程局部（thread_local）当前严格模式取值；各线程独立读写、无数据竞争（detail 内部实现）。
inline thread_local auto tl_strict_mode =  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
    StrictMode::Off;

/// @brief 严格模式失败处理器（可注入，便于测试拦截真实致命失败）。
/// 生产默认（handler 为空）直接 `std::terminate()`；测试可注入抛异常或记录的处理器。
using StrictFailureHandler = std::function<void(std::string_view)>;

// 另豁免 dynamic-static：初值 `nullptr` 是常量置位，测试注入走下方 `set_strict_failure_handler`，
// 不存在依赖其它 TU 初始化完成的问题。仅浏览器口径命中——native 遍同一份代码不报（§5.2 口径差异）。
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
inline StrictFailureHandler g_strict_failure_handler = nullptr;  // NOLINT(bugprone-dynamic-static-initializers)
}  // namespace detail

/// @brief 读取当前线程的严格模式开关。
/// @return 线程局部严格模式取值（默认 `StrictMode::Off`）。
[[nodiscard]] inline auto strict_mode() -> StrictMode { return detail::tl_strict_mode; }

/// @brief 设置当前线程的严格模式开关。
/// @param m 目标严格模式（`On` 时降级诊断升级为 error）。
inline auto set_strict_mode(StrictMode m) -> void { detail::tl_strict_mode = m; }

/// @brief 注入严格模式失败处理器（通常为测试用）。传空恢复默认（std::terminate）。
/// @param h 失败处理器；为空则恢复默认 `std::terminate()` 行为。
inline auto set_strict_failure_handler(detail::StrictFailureHandler h) -> void {
    detail::g_strict_failure_handler = std::move(h);
}

/// @brief 严格模式硬失败：打印到 stderr 后触发致命失败。
///
/// 不依赖 `AURORA_ASSERT`（NDEBUG 下会被剥离），保证 Release/CI 构建也能被阻断。
/// 默认 `std::terminate()`；若注入了 handler，则调用 handler（预期其不返回，
/// 例如测试注入的 handler 抛出 `std::runtime_error` 以便断言捕获）。
/// @param message 致命失败描述，先经 `AURORA_LOG_FATAL` 写入 stderr。
[[noreturn]] inline auto on_strict_failure(std::string_view message) -> void {
    AURORA_LOG_FATAL("strict", message);
    if (detail::g_strict_failure_handler) {
        detail::g_strict_failure_handler(message);
        std::terminate();  // handler 未终止则兜底，确保不穿透
    }
    std::terminate();
}

/// @brief 契约违规硬失败（strict 无关）：FATAL 日志 + 失败处理器（缺省 `std::terminate`）。
///
/// 与 `on_strict_failure` 同一条抛出面（文档注释同款口径：收尾期无分配需求，实际不可抛）。
/// 用于「无条件显形」的进程级契约——主线程投递的发起相违规（state/async.h）即走此口：
/// 无值班的发起是编程错误，栈即元凶，不留静默回退；测试经 `set_strict_failure_handler`
/// 注入捕获器（与严格模式共用同一枚处理器，家族一致）。
/// @param message 违规描述，先经 `AURORA_LOG_FATAL` 写入 stderr。
/// NOLINTNEXTLINE(bugprone-exception-escape)
[[noreturn]] inline auto on_contract_violation(std::string_view message) -> void {
    AURORA_LOG_FATAL("contract", message);
    if (detail::g_strict_failure_handler) {
        detail::g_strict_failure_handler(message);
        std::terminate();  // handler 未终止则兜底，确保不穿透
    }
    std::terminate();
}

}  // namespace aurora
