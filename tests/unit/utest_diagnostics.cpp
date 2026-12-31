/// 测试类型: unit
/// 目标单元: include/aurora/core/diagnostics.h
/// 测试说明: 诊断收集器的累计/取清/计数、slug→表驱动元数据映射（domain/kind/severity 三轴）、无码退化与降级
/// Error 严重级、strict_mode 关闭下的 degraded 记录、explain 兜底与修复指引单一来源（hint）、
/// Diagnostic 继承 Error 的载荷/序列化与 Error 直传重载、未知 slug 保留、recent 环形缓冲

#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "aurora/core/diagnostics.h"
#include "aurora/core/log.h"
#include "aurora/core/strict_mode.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_diagnostics {

namespace m = aurora::testing::matchers;

template <typename... Args>
concept CanReport = requires(Args... args) { aurora::Diagnostics::report(args...); };
template <typename... Args>
concept CanWarn = requires(Args... args) { aurora::Diagnostics::warn(args...); };
template <typename... Args>
concept CanDegraded = requires(Args... args) { aurora::Diagnostics::degraded(args...); };

static_assert(std::is_aggregate_v<aurora::DiagnosticContext>);
static_assert(CanReport<std::string_view, aurora::DiagnosticContext>);
static_assert(!CanReport<std::string_view, std::string_view, std::string_view, bool>);
static_assert(!CanReport<std::string_view, std::string_view, std::string_view>);
static_assert(CanWarn<std::string_view, aurora::DiagnosticContext>);
static_assert(!CanWarn<std::string_view, std::string_view>);
static_assert(!CanWarn<std::string_view, std::string_view, std::string_view>);
static_assert(CanDegraded<std::string_view, aurora::DiagnosticContext>);
static_assert(!CanDegraded<std::string_view, std::string_view>);
static_assert(!CanDegraded<std::string_view, std::string_view, std::string_view>);

namespace {
/// @brief RAII：用例期间吞掉 Diagnostics 桥接的 Logger 输出，析构时恢复级别/开关/默认 sink，
/// 避免诊断测试向 stderr 泄漏日志或把 Logger 全局状态泄漏给其他用例。
class QuietLogger {
  public:
    QuietLogger() : level_{aurora::Logger::instance().level()}, enabled_{aurora::Logger::instance().is_enabled()} {
        aurora::Logger::instance().set_sink([](std::string_view) -> void { /* 丢弃诊断桥接日志 */ });
    }
    ~QuietLogger() {
        aurora::Logger::instance().set_level(level_);
        aurora::Logger::instance().set_enabled(enabled_);
        aurora::Logger::instance().set_sink(nullptr);  // 恢复默认 stderr
    }
    QuietLogger(const QuietLogger &) = delete;
    auto operator=(const QuietLogger &) -> QuietLogger & = delete;
    QuietLogger(QuietLogger &&) = delete;
    auto operator=(QuietLogger &&) -> QuietLogger & = delete;

  private:
    aurora::LogLevel level_;
    bool enabled_;
};
}  // namespace

AURORA_TEST_CASE(diagnostic_reuses_error_payload_and_stays_compact) {
    static_assert(sizeof(Error) - sizeof(std::string) <= 40,
                  "Error fixed payload should stay <= 40 bytes beyond message");
    static_assert(sizeof(Diagnostic) == sizeof(Error), "Diagnostic must not add storage over Error");

    Diagnostic d;
    AURORA_TEST_CHECK(d.severity == ErrorSeverity::Warning);
    AURORA_TEST_CHECK(d.code().empty());
    AURORA_TEST_CHECK(d.hint().empty());
    AURORA_TEST_CHECK(d.where().empty());
    AURORA_TEST_CHECK(d.domain() == ErrorDomain::General);
    AURORA_TEST_CHECK(d.kind() == ErrorKind::Internal);
    AURORA_TEST_CHECK_FALSE(d.retryable());
    AURORA_TEST_CHECK(d.code_enum == ErrorCode::GeneralUnknown);

    const auto json = d.to_json();
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("code":"")"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("code_enum":"GeneralUnknown")"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("severity":"warning")"));
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("retryable":false)"));
}

AURORA_TEST_CASE(report_accumulates_take_clears_and_counts) {
    const QuietLogger quiet;
    (void)Diagnostics::take();  // 清场基线：清空累计诊断
    AURORA_TEST_REQUIRE_EQ(Diagnostics::count(), std::size_t{0});

    Diagnostics::warn("first warning");
    Diagnostics::warn("second warning", {.where = "where-x"});
    AURORA_TEST_CHECK_EQ(Diagnostics::count(), std::size_t{2});

    const auto taken = Diagnostics::take();
    AURORA_TEST_CHECK_EQ(taken.size(), std::size_t{2});
    AURORA_TEST_CHECK_EQ(Diagnostics::count(), std::size_t{0});  // take 后清空
    AURORA_TEST_CHECK_STREQ(taken[0].message, "first warning");
    AURORA_TEST_CHECK_STREQ(taken[1].where(), "where-x");
}

AURORA_TEST_CASE(report_maps_frozen_slug_to_table_metadata) {
    const QuietLogger quiet;
    (void)Diagnostics::take();

    // code 为冻结 slug 时：severity/domain/kind/code_enum 由 errors.toml 表驱动注入。
    Diagnostics::warn("depth problem", {.where = "widget-x", .code = "nav-depth-exceeded"});
    const auto taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{1});
    const auto &d = taken[0];
    AURORA_TEST_CHECK_STREQ(d.code(), "nav-depth-exceeded");
    AURORA_TEST_CHECK(d.code_enum == ErrorCode::NavDepthExceeded);
    AURORA_TEST_CHECK(d.severity == ErrorSeverity::Error);
    AURORA_TEST_CHECK(d.domain() == ErrorDomain::Navigation);
    AURORA_TEST_CHECK(d.kind() == ErrorKind::Exhausted);
    AURORA_TEST_CHECK_STREQ(severity_slug(d.severity), "error");
    AURORA_TEST_CHECK_STREQ(domain_slug(d.domain()), "navigation");
    AURORA_TEST_CHECK_STREQ(kind_slug(d.kind()), "exhausted");
    AURORA_TEST_CHECK_STREQ(to_string(d.severity), "Error");
    AURORA_TEST_CHECK_STREQ(to_string(d.domain()), "Navigation");
    AURORA_TEST_CHECK_STREQ(to_string(d.kind()), "Exhausted");
    AURORA_TEST_CHECK_STREQ(d.hint(), aurora::hint_of(ErrorCode::NavDepthExceeded));
}

AURORA_TEST_CASE(report_without_code_falls_back_to_general_severity) {
    const QuietLogger quiet;
    (void)Diagnostics::take();

    // 无 code：退化为 Warning / General / Internal / GeneralUnknown。
    Diagnostics::warn("no code attached");
    auto taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{1});
    AURORA_TEST_CHECK(taken[0].code().empty());
    AURORA_TEST_CHECK(taken[0].code_enum == ErrorCode::GeneralUnknown);
    AURORA_TEST_CHECK(taken[0].severity == ErrorSeverity::Warning);
    AURORA_TEST_CHECK(taken[0].domain() == ErrorDomain::General);
    AURORA_TEST_CHECK(taken[0].kind() == ErrorKind::Internal);
    AURORA_TEST_CHECK(taken[0].hint().empty());

    // report(is_degraded=true) 且无 slug：降级路径升为 Error。
    Diagnostics::degraded("silent degrade");
    taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{1});
    AURORA_TEST_CHECK(taken[0].severity == ErrorSeverity::Error);
}

AURORA_TEST_CASE(report_unknown_slug_preserves_code_and_degrades) {
    const QuietLogger quiet;
    (void)Diagnostics::take();

    Diagnostics::warn("custom warning", {.where = "custom.cpp:1", .code = "custom-unknown-slug"});
    const auto taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{1});
    AURORA_TEST_CHECK_STREQ(taken[0].code(), "custom-unknown-slug");
    AURORA_TEST_CHECK_STREQ(taken[0].where(), "custom.cpp:1");
    AURORA_TEST_CHECK(taken[0].code_enum == ErrorCode::GeneralUnknown);
    AURORA_TEST_CHECK(taken[0].severity == ErrorSeverity::Warning);
    AURORA_TEST_CHECK(taken[0].domain() == ErrorDomain::General);
    AURORA_TEST_CHECK(taken[0].kind() == ErrorKind::Internal);
    AURORA_TEST_CHECK(taken[0].hint().empty());
    AURORA_TEST_CHECK_THAT(taken[0].to_json(), m::has_substr(R"("code":"custom-unknown-slug")"));
}

AURORA_TEST_CASE(degraded_string_and_error_intercept_strict_mode) {
    const QuietLogger quiet;
    const auto original_strict = strict_mode();
    set_strict_mode(StrictMode::On);
    set_strict_failure_handler([](std::string_view) -> void { throw std::runtime_error("strict-failure"); });
    (void)Diagnostics::take();

    AURORA_TEST_CHECK_THROW(
        Diagnostics::degraded("string degrade", {.where = "strict-probe", .code = "render-degraded"}),
        std::runtime_error);
    Error error;
    error.message = "error degrade";
    AURORA_TEST_CHECK_THROW(Diagnostics::degraded(error), std::runtime_error);

    set_strict_failure_handler(nullptr);
    set_strict_mode(original_strict);
    const auto taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{2});
    AURORA_TEST_CHECK_STREQ(taken[0].where(), "strict-probe");
    AURORA_TEST_CHECK_STREQ(taken[1].message, "error degrade");
}

AURORA_TEST_CASE(degraded_respects_table_slug_and_strict_mode_off) {
    const QuietLogger quiet;
    // strict_mode 为线程级全局态：先读原值，Off 下验证记录行为，用后恢复（On 时 degraded 会硬失败）。
    const auto original_strict = strict_mode();
    set_strict_mode(StrictMode::Off);
    (void)Diagnostics::take();

    // 表内 slug 元数据优先于 is_degraded：render-degraded 的表严重级为 Warning。
    Diagnostics::degraded("font fallback", {.where = "text-widget", .code = "render-degraded"});
    auto taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{1});
    AURORA_TEST_CHECK(taken[0].severity == ErrorSeverity::Warning);
    AURORA_TEST_CHECK(taken[0].code_enum == ErrorCode::RenderDegraded);
    // 降级这件事由 kind 而不是 severity 说明：域=渲染子系统，性质=依赖在但此刻不可用。
    AURORA_TEST_CHECK(taken[0].domain() == ErrorDomain::Render);
    AURORA_TEST_CHECK(taken[0].kind() == ErrorKind::Unavailable);

    // 无 slug 的 degraded：is_degraded=true → Error。
    Diagnostics::degraded("unknown degrade");
    taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{1});
    AURORA_TEST_CHECK(taken[0].severity == ErrorSeverity::Error);

    set_strict_mode(original_strict);
}

AURORA_TEST_CASE(diagnostics_error_overload_preserves_payload_and_serialization) {
    const QuietLogger quiet;
    (void)Diagnostics::take();

    const auto error = make_error(ErrorCode::NavDepthExceeded, ErrorParams{{"max", "42"}}, "flatten the tree");
    Diagnostics::warn(error);
    const auto taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{1});
    const Diagnostic &d = taken[0];
    AURORA_TEST_CHECK_STREQ(d.message, error.message);
    AURORA_TEST_CHECK_STREQ(d.code(), error.code());
    AURORA_TEST_CHECK_STREQ(d.hint(), "flatten the tree");
    AURORA_TEST_CHECK_STREQ(d.where(), error.where());
    AURORA_TEST_CHECK(d.code_enum == error.code_enum);
    AURORA_TEST_CHECK(d.severity == error.severity);
    AURORA_TEST_CHECK(d.domain() == error.domain());
    AURORA_TEST_CHECK(d.kind() == error.kind());
    AURORA_TEST_CHECK_EQ(d.retryable(), error.retryable());
    AURORA_TEST_CHECK_EQ(d.to_json(), error.to_json());
}

AURORA_TEST_CASE(diagnostics_error_overloads_respect_table_and_neutral_severity) {
    const QuietLogger quiet;
    const auto original_strict = strict_mode();
    set_strict_mode(StrictMode::Off);
    (void)Diagnostics::take();

    // Error 直传 degraded：表内码保留表严重级（render-degraded 为 Warning），不被 is_degraded 覆盖。
    const auto rendered = make_error(ErrorCode::RenderDegraded);
    Diagnostics::degraded(rendered);
    auto taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{1});
    AURORA_TEST_CHECK(taken[0].severity == ErrorSeverity::Warning);
    AURORA_TEST_CHECK(taken[0].domain() == ErrorDomain::Render);
    AURORA_TEST_CHECK(taken[0].kind() == ErrorKind::Unavailable);

    // 无码 Error 直传：warn 退化为 Warning，degraded 退化为 Error。
    const Error neutral;
    Diagnostics::warn(neutral);
    Diagnostics::degraded(neutral);
    taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{2});
    AURORA_TEST_CHECK(taken[0].code().empty());
    AURORA_TEST_CHECK(taken[0].severity == ErrorSeverity::Warning);
    AURORA_TEST_CHECK(taken[1].code().empty());
    AURORA_TEST_CHECK(taken[1].severity == ErrorSeverity::Error);

    set_strict_mode(original_strict);
}

AURORA_TEST_CASE(explain_diagnostic_slug_enum_and_unknown_fallback) {
    // slug 重载：解释文本取自表内 hint（单一声明源）。
    const auto by_slug = Diagnostics::explain_diagnostic("nav-depth-exceeded");
    AURORA_TEST_CHECK_EQ(by_slug, std::string{aurora::hint_of(ErrorCode::NavDepthExceeded)});
    AURORA_TEST_CHECK_EQ(Diagnostics::explain_diagnostic(ErrorCode::NavDepthExceeded), by_slug);

    // 未知码：返回兜底说明。
    const auto unknown = Diagnostics::explain_diagnostic("no-such-slug");
    AURORA_TEST_CHECK_THAT(unknown, m::has_substr("Unknown diagnostic code"));
}

AURORA_TEST_CASE(remediation_advice_has_a_single_source) {
    const QuietLogger quiet;
    (void)Diagnostics::take();

    // 修复指引只有 errors.toml 的 hint 一处：诊断经同一 Error 访问器派生，不携带独立建议载荷。
    Diagnostics::report("tree too deep", {.where = "root", .code = "nav-depth-exceeded"});
    const auto taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{1});
    AURORA_TEST_CHECK_STREQ(taken[0].hint(), aurora::hint_of(ErrorCode::NavDepthExceeded));
    const auto json = taken[0].to_json();
    AURORA_TEST_CHECK_THAT(json, m::has_substr(R"("hint":")"));
    AURORA_TEST_CHECK_THAT(json, m::negated(m::has_substr(R"("suggestion")")));
    AURORA_TEST_CHECK_THAT(json, m::negated(m::has_substr(R"("docs")")));
    AURORA_TEST_CHECK_THAT(json, m::negated(m::has_substr("\"fix")));
    // 同一码的人类可读解释经 explain_diagnostic 出码，文本恒等于表内 hint（不多出第二处文案）。
    const auto advice = Diagnostics::explain_diagnostic("nav-depth-exceeded");
    AURORA_TEST_CHECK_EQ(advice, std::string{aurora::hint_of(ErrorCode::NavDepthExceeded)});
}

AURORA_TEST_CASE(diagnostic_json_shape_matches_error_schema) {
    const auto error = make_error_raw(ErrorCode::WidgetUnknownType, "unknown type",
                                      {.hint = "check widget name", .where = "widget-y"});
    Diagnostic d(error);
    d.severity = ErrorSeverity::Warning;
    const auto line = d.to_json();
    AURORA_TEST_CHECK_THAT(line, m::has_substr(R"("code":"widget-unknown-type")"));
    AURORA_TEST_CHECK_THAT(line, m::has_substr(R"("code_enum":"WidgetUnknownType")"));
    AURORA_TEST_CHECK_THAT(line, m::has_substr(R"("severity":"warning")"));
    AURORA_TEST_CHECK_THAT(line, m::has_substr(R"("domain":"widget")"));
    AURORA_TEST_CHECK_THAT(line, m::has_substr(R"("kind":"not-found")"));
    AURORA_TEST_CHECK_THAT(line, m::has_substr(R"("message":"unknown type")"));
    AURORA_TEST_CHECK_THAT(line, m::has_substr(R"("where":"widget-y")"));
    AURORA_TEST_CHECK_THAT(line, m::has_substr(R"("hint":"check widget name")"));
    AURORA_TEST_CHECK_THAT(line, m::has_substr(R"("retryable":false)"));
    // 旧形态一律不再输出：类别单键与已删除的修复载荷键都不再出现，只剩 domain / kind 两轴。
    AURORA_TEST_CHECK_THAT(line, m::negated(m::has_substr(R"("category")")));
    AURORA_TEST_CHECK_THAT(line, m::negated(m::has_substr(R"("suggestion")")));
    AURORA_TEST_CHECK_THAT(line, m::negated(m::has_substr(R"("docs")")));
}

AURORA_TEST_CASE(diagnostic_context_is_aggregate_and_copies_views) {
    const aurora::DiagnosticContext empty{};
    AURORA_TEST_CHECK_TRUE(empty.where.empty());
    AURORA_TEST_CHECK_TRUE(empty.code.empty());
    const aurora::DiagnosticContext partial{.where = "layout"};
    AURORA_TEST_CHECK_STREQ(partial.where, "layout");
    AURORA_TEST_CHECK_TRUE(partial.code.empty());
    const aurora::DiagnosticContext full{.where = "widget", .code = "render-degraded"};
    AURORA_TEST_CHECK_STREQ(full.where, "widget");
    AURORA_TEST_CHECK_STREQ(full.code, "render-degraded");

    const QuietLogger quiet;
    const auto original_strict = strict_mode();
    set_strict_mode(StrictMode::Off);
    (void)Diagnostics::take();

    std::string temp_where = "temp-where";
    std::string temp_code = "nav-depth-exceeded";
    Diagnostics::degraded("temporary views", {.where = temp_where, .code = temp_code});
    temp_where.assign("mutated");
    temp_code.assign("mutated");
    const auto taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(taken.size(), std::size_t{1});
    AURORA_TEST_CHECK_STREQ(taken[0].message, "temporary views");
    AURORA_TEST_CHECK_STREQ(taken[0].where(), "temp-where");
    AURORA_TEST_CHECK_STREQ(taken[0].code(), "nav-depth-exceeded");
    AURORA_TEST_CHECK(taken[0].severity == ErrorSeverity::Error);

    Diagnostics::report("plain report", {.where = "plain"});
    const auto plain_taken = Diagnostics::take();
    AURORA_TEST_REQUIRE_EQ(plain_taken.size(), std::size_t{1});
    AURORA_TEST_CHECK_STREQ(plain_taken[0].where(), "plain");
    AURORA_TEST_CHECK(plain_taken[0].severity == ErrorSeverity::Warning);

    set_strict_mode(original_strict);
}

AURORA_TEST_CASE(get_last_diagnostics_ring_buffer_keeps_recent) {
    const QuietLogger quiet;
    (void)Diagnostics::take();
    for (std::size_t i = 0; i < Diagnostics::AURORA_RECENT_CAP + 2; ++i) {
        Diagnostics::warn("ring-" + std::to_string(i));
    }
    // 环形缓冲只保留最近 AURORA_RECENT_CAP 条，最末为最新一条。
    const auto recent = Diagnostics::get_last_diagnostics();
    AURORA_TEST_CHECK_EQ(recent.size(), Diagnostics::AURORA_RECENT_CAP);
    AURORA_TEST_CHECK_STREQ(recent.back().message, "ring-" + std::to_string(Diagnostics::AURORA_RECENT_CAP + 1));
    // take 只清空累计队列（未封顶），不影响 recent 环形缓冲。
    AURORA_TEST_CHECK_EQ(Diagnostics::take().size(), Diagnostics::AURORA_RECENT_CAP + 2);
}

}  // namespace aurora::test_cases::utest_diagnostics