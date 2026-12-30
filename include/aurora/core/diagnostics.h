#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "aurora/core/result.h"

namespace aurora {

/// @brief 诊断记录（需求 SPEC.QUALITY.CORE.GRACEFUL-DEGRADATION.001：错误恢复与降级渲染）。
///
/// 库在“输入非法 / 部分代码缺失”时**不崩溃、不中止**，而是降级到安全默认值，
/// 并产出一条结构化诊断，供运行时日志与工具消费（JSON 行）。
/// 诊断复用 `Error` 的完整载荷、派生访问器与 `to_json()` 序列化，不再单独声明字段：
/// - 默认构造为 `Warning` 级，其余元数据取零值哨兵 `GeneralUnknown` 行的中性值；
/// - 由 `Error` 构造时保留 message / code / where / hint / severity 与全部表驱动元数据；
/// - 修复指引只有一个来源：`hint`（表内默认值或 `Error` 携带的调用点覆写），
///   `explain_diagnostic()` 仍可直接按码查询表内解释。
/// @note Thread: main-thread only
/// @note Side-effects: none
struct Diagnostic final : Error {
    /// @brief 默认构造：严重级为 Warning，无码、空消息、中性元数据。
    Diagnostic() { severity = ErrorSeverity::Warning; }

    /// @brief 由结构化错误构造诊断（保留完整载荷与调用点）。
    /// @param error 被观测的错误。
    Diagnostic(const Error &error) : Error(error) {}

    /// @brief 由结构化错误移动构造诊断（保留完整载荷与调用点）。
    /// @param error 被观测的错误。
    Diagnostic(Error &&error) noexcept : Error(std::move(error)) {}
};

/// @brief Diagnostics 字符串上报的具名上下文（位置 + 冻结错误码 slug）。
/// 用聚合指定初始化（如 `{.where = "layout", .code = "render-degraded"}`）替代按位排列的字符串参数。
/// @note 视图不拥有：上报调用同步把内容复制进 `Error`/`Diagnostic` 字段，不跨调用持有视图。
/// @note Thread: main-thread only
/// @note Side-effects: none
struct DiagnosticContext {
    std::string_view where;  ///< 位置（file:line 或控件类型名；空为未指定）
    std::string_view code;  ///< 冻结 slug（驱动 severity/domain/kind 表注入；空或未知按无码兜底）
};

/// @brief 全局诊断收集器（单线程 UI，无需加锁）。
/// @note Thread: main-thread only
/// @note Side-effects: none
class Diagnostics {
  public:
    /// @brief 上报一条普通字符串诊断（桥接到全局 Logger，便于统一日志格式与重定向）。
    /// 元数据（severity/domain/kind）由 `context.code` 对应的 ErrorCode 表驱动注入；`code` 为空或未知时
    /// 退化为 Warning / General / Internal。本入口为普通告警路径（日志级别 Warn），降级路径请用 `degraded`。
    /// @param message 人类可读描述。
    /// @param context 具名上下文：位置与冻结 slug。
    /// @note 同时保留到内存收集器与最近诊断环形缓冲，供测试 / 工具消费。
    static auto report(std::string_view message, DiagnosticContext context = {}) -> void;

    /// @brief 上报一条结构化错误诊断（与字符串路径共用收尾路径）。
    /// 保留 `Error` 的 message / code / where / hint / severity 与派生元数据；
    /// 仅当 `error.code_enum == GeneralUnknown` 时按 `is_degraded` 退化 severity。
    /// @param error 待上报的结构化错误。
    /// @param is_degraded 是否为降级路径。
    static auto report(const Error &error, bool is_degraded = false) -> void;

    /// @brief 便捷：普通警告（桥接 Logger::Warn），等价于 `report(message, context)`。
    /// @param message 人类可读描述。
    /// @param context 具名上下文：位置与冻结 slug。
    static void warn(std::string_view message, DiagnosticContext context = {});

    /// @brief 便捷：普通警告（结构化错误重载，保留完整载荷与表驱动元数据）。
    /// @param error 待上报的结构化错误。
    static void warn(const Error &error);

    /// @brief 便捷：降级渲染（桥接 Logger::Error，非法输入被替换为安全默认值）。
    /// 严格模式下（`strict_mode() == On`）升级为硬失败（经 `on_strict_failure`，默认 `std::terminate`，
    /// Release 构建同样阻断，不依赖 `AURORA_ASSERT`）。
    /// @param message 人类可读描述。
    /// @param context 具名上下文：位置与冻结 slug（slug 用于严格模式判定与解释查询）。
    static void degraded(std::string_view message, DiagnosticContext context = {});

    /// @brief 便捷：降级渲染（结构化错误重载，保留完整载荷与表驱动元数据）。
    /// 严格模式下（`strict_mode() == On`）升级为硬失败（经 `on_strict_failure`，默认 `std::terminate`，
    /// Release 构建同样阻断，不依赖 `AURORA_ASSERT`）。
    /// @param error 待上报的结构化错误。
    /// @param context 具名上下文：非空 `where` 覆写位置；非空 `code` 命中 slug 表时改写 `code_enum`/`severity`，
    /// 未命中时记作 slug 覆写。
    static void degraded(const Error &error, DiagnosticContext context = {});

    /// @brief 取出并清空累计诊断（测试 / 工具用）。
    /// @return 本次累计的诊断列表（内存收集器随即清空）。
    static auto take() -> std::vector<Diagnostic>;

    /// @brief 当前累计诊断数（断言/测试用）。
    /// @return 内存收集器中尚未取走的诊断条数。
    [[nodiscard]] static auto count() -> std::size_t;

    /// @brief 最近诊断环形缓冲（最多保留 `AURORA_RECENT_CAP` 条），供 `explain` / 工具复查。
    /// @return 最近诊断的副本（不消费、不清空环形缓冲）。
    [[nodiscard]] static auto get_last_diagnostics() -> std::vector<Diagnostic>;

    /// @brief 机器码(slug) → 人类可读解释。未知码返回兜底说明。
    /// @param code 冻结 slug（查 ErrorMeta 表）。
    /// @return 该码对应的 hint 解释；未知码返回指向 codespec/ERROR_CATALOG.md 的兜底说明。
    [[nodiscard]] static auto explain_diagnostic(std::string_view code) -> std::string;

    /// @brief 错误码(枚举) → 人类可读解释（等价于 slug 重载）。
    /// @param code ErrorCode 枚举（内部转 slug 后走同一查询路径）。
    /// @return 同 slug 重载：命中返回 hint 解释，未知返回兜底说明。
    [[nodiscard]] static auto explain_diagnostic(ErrorCode code) -> std::string;

    static constexpr std::size_t AURORA_RECENT_CAP = 64;  ///< 最近诊断环形缓冲的容量（保留条数）。

  private:
    static auto instance() -> Diagnostics &;
    static auto report_string(std::string_view message, DiagnosticContext context, bool is_degraded) -> void;
    /// @brief 把具名上下文应用到错误对象（位置覆写与冻结 slug 映射），供字符串路径与结构化路径共用。
    /// @param error 待写入上下文覆写的错误对象。
    /// @param context 具名上下文：非空 `where` 写入位置覆写；非空 `code` 命中 slug 表时改写
    ///        `code_enum`/`severity`/`has_code_`，未命中时写入 slug 覆写。
    static void apply_context(Error &error, DiagnosticContext context);
    static void record(Diagnostic &&diagnostic, bool is_degraded);

    std::vector<Diagnostic> log_;  ///< 累计（take 时清空）
    std::vector<Diagnostic> recent_;  ///< 环形缓冲（保留最近 AURORA_RECENT_CAP 条）
};

}  // namespace aurora