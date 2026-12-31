/// 测试类型: unit
/// 目标单元: include/aurora/debug/debug_runtime.h
/// 测试说明: 覆盖运行时信息导出门面五项能力——widget_tree（委托 Inspector::tree_json_full 的
/// 等价性与结构）、perf_snapshot / frame_phase_timeline（关键键与 limit 语义）、diagnostics（快照形状
/// 与逐条 domain / kind 两轴键面）、why_trace 快照形状，以及关闭态（未开 AURORA_ENABLE_DEBUG）统一返回
/// {"available":false,"reason":...} 的 disabled 语义。测试 TU 不写宏门控：
/// 以 feature_flags().debug 运行时探测，探测失败即 SKIP/分支。

#include <string>

#include "aurora/core/diagnostics.h"
#include "aurora/debug/debug_runtime.h"
#include "aurora/debug/feature_flags.h"  // 运行时探测 AURORA_ENABLE_DEBUG 的归一化镜像
#include "aurora/inspector/inspector_api.h"
#include "aurora/widget/containers.h"
#include "aurora/widget/text.h"
#include "framework/aurora_test.h"
#include "framework/json_access.h"

namespace aurora::test_cases::utest_debug_runtime {

using aurora::debug::diagnostics;
using aurora::debug::feature_flags;
using aurora::debug::frame_phase_timeline;
using aurora::debug::perf_snapshot;
using aurora::debug::why_trace;
using aurora::debug::widget_tree;
using aurora::testing::require_child;
using aurora::testing::require_child_at;
using aurora::testing::require_field;

/// @brief 构造确定性测试树：Column 根 + 单个 Text 子节点（无需布局即可序列化）。
[[nodiscard]] auto make_tree() -> Node {
    auto col = std::make_shared<Column>();
    col->add(Node{std::make_shared<Text>("hi")});
    return Node{col};
}

/// @brief 运行时探测 AURORA_ENABLE_DEBUG 是否生效（feature_flags 为始终可用的编译期快照）。
[[nodiscard]] auto probe_debug_enabled() -> bool { return feature_flags().debug; }

AURORA_TEST_CASE(facade_functions_return_unavailable_when_debug_off) {
    if (probe_debug_enabled()) {
        AURORA_TEST_SKIP("AURORA_ENABLE_DEBUG is enabled: the disabled-state semantics do not apply");
    }
    // Release 契约：五项能力统一返回 {"available":false,"reason":...}，零调试代码可观测。
    const Json tree = widget_tree(make_tree());
    AURORA_TEST_CHECK_EQ(require_field<bool>(tree, "available"), false);
    AURORA_TEST_CHECK_TRUE(tree.contains("reason"));
    const Json snapshots[4] = {perf_snapshot(), frame_phase_timeline(), why_trace(), diagnostics()};
    for (const Json &j : snapshots) {
        AURORA_TEST_CHECK_EQ(require_field<bool>(j, "available"), false);
        AURORA_TEST_CHECK_TRUE(j.contains("reason"));
    }
}

AURORA_TEST_CASE(widget_tree_delegates_to_inspector_full_json) {
    if (!probe_debug_enabled()) {
        AURORA_TEST_SKIP("AURORA_ENABLE_DEBUG is not enabled: widget_tree is compiled out and returns unavailable");
    }
    // 门面收编原则：widget_tree 是 Inspector::tree_json_full 的薄封装，输出必须等价。
    Node const root = make_tree();
    const Json via_facade = widget_tree(root);
    const Json via_inspector = Inspector::tree_json_full(root);
    AURORA_TEST_CHECK_EQ(via_facade, via_inspector);
}

AURORA_TEST_CASE(widget_tree_json_structure) {
    if (!probe_debug_enabled()) {
        AURORA_TEST_SKIP("AURORA_ENABLE_DEBUG is not enabled: widget_tree is compiled out and returns unavailable");
    }
    const Json j = widget_tree(make_tree());
    AURORA_TEST_CHECK_EQ(require_field<std::string>(j, "type"), "Column");
    AURORA_TEST_CHECK_TRUE(require_child(j, "props")->is_object());
    AURORA_TEST_CHECK_EQ(require_child(j, "children")->size(), 1U);
    const auto *const child0 = require_child_at(*require_child(j, "children"), 0);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*child0, "type"), "Text");
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*require_child(*child0, "props"), "content"), "hi");
}

AURORA_TEST_CASE(perf_snapshot_exposes_frame_stats_keys) {
    if (!probe_debug_enabled()) {
        AURORA_TEST_SKIP("AURORA_ENABLE_DEBUG is not enabled: perf_snapshot is compiled out and returns unavailable");
    }
    const Json j = perf_snapshot();
    // 关键读数键齐全（聚合 FrameStats + PerfLog::snapshot_json）。
    AURORA_TEST_CHECK_TRUE(j.contains("fps"));
    AURORA_TEST_CHECK_TRUE(j.contains("avg_frame_ms"));
    AURORA_TEST_CHECK_TRUE(j.contains("worst_frame_ms"));
    AURORA_TEST_CHECK_TRUE(j.contains("total_frames"));
    AURORA_TEST_CHECK_TRUE(j.contains("frame_budget_ms"));
    // 停帧陈旧语义随 FrameStats 一同聚合：远程读取方须能判断 fps 是否已冻结（ARCHITECTURE.md §10.1）。
    AURORA_TEST_CHECK_TRUE(j.contains("stale"));
    AURORA_TEST_CHECK_TRUE(j.contains("stale_ms"));
    AURORA_TEST_CHECK_TRUE(j.contains("perf_log"));
    AURORA_TEST_CHECK_TRUE(require_child(j, "fps")->is_number());
    AURORA_TEST_CHECK_TRUE(require_child(j, "total_frames")->is_number());
    AURORA_TEST_CHECK_TRUE(require_child(j, "stale")->is_bool());
    AURORA_TEST_CHECK_TRUE(require_child(j, "stale_ms")->is_number());
}

AURORA_TEST_CASE(frame_phase_timeline_respects_limit) {
    if (!probe_debug_enabled()) {
        AURORA_TEST_SKIP("AURORA_ENABLE_DEBUG is not enabled: timeline is compiled out and returns unavailable");
    }
    const Json j = frame_phase_timeline(4);
    AURORA_TEST_CHECK_TRUE(j.contains("avg_layout_ms"));
    AURORA_TEST_CHECK_TRUE(j.contains("avg_paint_ms"));
    AURORA_TEST_CHECK_TRUE(j.contains("avg_present_ms"));
    // recent_frame_ms 为最近帧时间窗口（本用例未跑帧，空数组也须 ≤ limit）。
    const auto *const recent_frame_ms = require_child(j, "recent_frame_ms");
    AURORA_TEST_CHECK_TRUE(recent_frame_ms->is_array());
    AURORA_TEST_CHECK_LE(recent_frame_ms->size(), 4U);
    // ASCII flamegraph 为非空字符串。
    AURORA_TEST_CHECK_TRUE(require_child(j, "flamegraph")->is_string());
    AURORA_TEST_CHECK_GT(require_field<std::string>(j, "flamegraph").size(), 0U);
}

AURORA_TEST_CASE(diagnostics_snapshot_shape) {
    if (!probe_debug_enabled()) {
        AURORA_TEST_SKIP("AURORA_ENABLE_DEBUG is not enabled: diagnostics is compiled out and returns unavailable");
    }
    const Json j = diagnostics();
    AURORA_TEST_CHECK_TRUE(require_child(j, "count")->is_number());
    AURORA_TEST_CHECK_TRUE(require_child(j, "diagnostics")->is_array());
    AURORA_TEST_CHECK_EQ(require_child(j, "diagnostics")->size(),
                         static_cast<std::size_t>(require_field<int>(j, "count")));

    // 逐条键面与 Diagnostic::to_json() 同批改到两轴：domain / kind 恒在，旧单键类别与修复载荷键都不再出现。
    // 按 code 定位本例自己发出的那条，不依赖环缓次序，也不受同进程其它用例留下的条目影响。
    Diagnostics::warn("snapshot entry key surface", {.where = "utest_debug_runtime.cpp", .code = "nav-depth-exceeded"});
    const Json after = diagnostics();
    const auto *items = require_child(after, "diagnostics");
    AURORA_TEST_CHECK_GT(items->size(), 0U);
    const Json *entry = nullptr;
    for (std::size_t i = 0; i < items->size(); ++i) {
        const auto *item = require_child_at(*items, i);
        if (require_field<std::string>(*item, "code") == "nav-depth-exceeded") {
            entry = item;
            break;
        }
    }
    AURORA_TEST_REQUIRE(entry != nullptr);
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*entry, "severity"), "error");
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*entry, "domain"), "navigation");
    AURORA_TEST_CHECK_EQ(require_field<std::string>(*entry, "kind"), "exhausted");
    AURORA_TEST_CHECK_TRUE(!entry->contains("category"));
    AURORA_TEST_CHECK_TRUE(!entry->contains("fix"));
}

AURORA_TEST_CASE(why_trace_snapshot_shape) {
    if (!probe_debug_enabled()) {
        AURORA_TEST_SKIP("AURORA_ENABLE_DEBUG is not enabled: why_trace is compiled out and returns unavailable");
    }
    const Json j = why_trace();
    AURORA_TEST_CHECK_TRUE(j.contains("count"));
    AURORA_TEST_CHECK_TRUE(j.contains("total_recorded"));
    AURORA_TEST_CHECK_TRUE(require_child(j, "entries")->is_array());
}

AURORA_TEST_CASE(facade_functions_never_throw_with_live_tree) {
    // 双构建通用：开启态传真实树全链路安全；关闭态走 disabled 早退路径同样安全。
    Node root = make_tree();
    AURORA_TEST_CHECK_NO_THROW((void)widget_tree(root));
    AURORA_TEST_CHECK_NO_THROW((void)perf_snapshot());
    AURORA_TEST_CHECK_NO_THROW((void)frame_phase_timeline(8));
    AURORA_TEST_CHECK_NO_THROW((void)why_trace(8));
    AURORA_TEST_CHECK_NO_THROW((void)diagnostics());
}

}  // namespace aurora::test_cases::utest_debug_runtime
