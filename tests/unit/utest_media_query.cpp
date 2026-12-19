/// 测试类型: unit
/// 目标单元: include/aurora/environment/media_query.h
/// 测试说明: MediaQuery 纯逻辑部分——默认值、of(scale) 便捷构造、经 BuildContext 环境链的读取与无 Provider 降级

#include <utility>

#include "aurora/core/accessibility.h"
#include "aurora/environment/build_context.h"
#include "aurora/environment/environment.h"
#include "aurora/environment/media_query.h"
#include "aurora/layout/layout_engine.h"
#include "aurora/widget/breakpoint_builder.h"
#include "aurora/widget/text.h"
#include "aurora/window/platform.h"
#include "aurora/window/surface.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_media_query {

namespace {

/// 进程级无障碍设置的 RAII 复原守卫：同一进程串跑多个用例，改动必须还原。
class ScopedSettings final {
  public:
    ScopedSettings() : saved_{aurora::current_accessibility_settings()} {}
    ~ScopedSettings() { aurora::set_accessibility_settings(saved_); }

    ScopedSettings(const ScopedSettings &) = delete;
    auto operator=(const ScopedSettings &) -> ScopedSettings & = delete;
    ScopedSettings(ScopedSettings &&) = delete;
    auto operator=(ScopedSettings &&) -> ScopedSettings & = delete;

  private:
    aurora::AccessibilitySettings saved_;
};

/// 独立的期望表：按 SurfaceKind 给出家族位与设备形态（GLFW 以编译期 OS 兜底）。
/// 与 detail 折算函数分列，任何一侧单方面改动都会被完备性用例钉住。
auto expected_folding(aurora::SurfaceKind kind, aurora::PlatformKind os_family, aurora::DeviceKind os_device)
    -> std::pair<aurora::PlatformKind, aurora::DeviceKind> {
    using aurora::DeviceKind;
    using aurora::PlatformKind;
    switch (kind) {
        case aurora::SurfaceKind::Win32:
        case aurora::SurfaceKind::D3D11:
            return {PlatformKind::Windows, DeviceKind::Desktop};
        case aurora::SurfaceKind::X11:
        case aurora::SurfaceKind::Wayland:
            return {PlatformKind::Linux, DeviceKind::Desktop};
        case aurora::SurfaceKind::MacOS:
            return {PlatformKind::MacOs, DeviceKind::Desktop};
        case aurora::SurfaceKind::Wasm:
            return {PlatformKind::Web, DeviceKind::Unknown};
        case aurora::SurfaceKind::Glfw:
        case aurora::SurfaceKind::Tui:
            return {os_family, os_device};
        case aurora::SurfaceKind::Headless:
            return {PlatformKind::Unknown, DeviceKind::Unknown};
    }
    return {PlatformKind::Unknown, DeviceKind::Unknown};
}

}  // namespace

AURORA_TEST_CASE(default_instance_uses_conservative_defaults) {
    // 默认实例：缩放 1.0、竖屏、平台/设备 Unknown、无安全区、不减弱动效。
    constexpr aurora::MediaQuery mq;
    AURORA_TEST_CHECK_NEAR(mq.scale_factor, 1.0F, 1e-6F);
    AURORA_TEST_CHECK_NEAR(mq.text_scale_factor, 1.0F, 1e-6F);
    AURORA_TEST_CHECK(mq.orientation == aurora::ScreenOrientation::Portrait);
    AURORA_TEST_CHECK(mq.platform == aurora::PlatformKind::Unknown);
    AURORA_TEST_CHECK(mq.device == aurora::DeviceKind::Unknown);
    AURORA_TEST_CHECK_FALSE(mq.prefer_reduced_motion);
    AURORA_TEST_CHECK_EQ(mq.size.width, 0.0F);
    AURORA_TEST_CHECK_EQ(mq.size.height, 0.0F);
    AURORA_TEST_CHECK_EQ(mq.screen_size.width, 0.0F);
    AURORA_TEST_CHECK_EQ(mq.padding.left, 0.0F);
    AURORA_TEST_CHECK_EQ(mq.padding.top, 0.0F);
}

AURORA_TEST_CASE(of_scale_only_overrides_scale_factor) {
    // of(scale)：轻量注入——仅缩放因子变化，其余字段保持默认。
    const aurora::MediaQuery mq = aurora::MediaQuery::of(2.625F);
    AURORA_TEST_CHECK_NEAR(mq.scale_factor, 2.625F, 1e-6F);
    AURORA_TEST_CHECK_NEAR(mq.text_scale_factor, 1.0F, 1e-6F);
    AURORA_TEST_CHECK(mq.orientation == aurora::ScreenOrientation::Portrait);
    AURORA_TEST_CHECK(mq.platform == aurora::PlatformKind::Unknown);
    AURORA_TEST_CHECK(mq.device == aurora::DeviceKind::Unknown);
}

AURORA_TEST_CASE(of_ctx_reads_nearest_provider_value) {
    // 经 Environment 注入链读取「最近祖先 Provider」生效的 MediaQuery。
    aurora::Environment root;
    root.set_local<aurora::MediaQuery>(aurora::MediaQuery::of(1.0F));
    const aurora::Environment child = root.with<aurora::MediaQuery>(aurora::MediaQuery::of(3.0F));
    aurora::BuildContext ctx;
    ctx.env = &child;
    const aurora::MediaQuery *nearest = aurora::media_query_of(ctx);
    AURORA_TEST_REQUIRE(nearest != nullptr);
    AURORA_TEST_CHECK_NEAR(nearest->scale_factor, 3.0F, 1e-6F);  // 最近祖先（child）胜出
    AURORA_TEST_CHECK_NEAR(aurora::MediaQuery::of(ctx).scale_factor, 3.0F, 1e-6F);
}

AURORA_TEST_CASE(of_ctx_penetrates_to_ancestor_for_uncovered_type) {
    // 子环境只覆盖其他类型时，MediaQuery 沿父链取祖先 Provider 的值。
    aurora::Environment root;
    root.set_local<aurora::MediaQuery>(aurora::MediaQuery::of(2.0F));
    const aurora::Environment child = root.with<int>(1);  // 只覆盖 int
    aurora::BuildContext ctx;
    ctx.env = &child;
    AURORA_TEST_CHECK_NEAR(aurora::MediaQuery::of(ctx).scale_factor, 2.0F, 1e-6F);
}

AURORA_TEST_CASE(of_ctx_falls_back_to_default_without_provider) {
    // 无 Provider 注入：media_query_of 返回 nullptr；of(ctx) 返回进程级默认实例（保守降级）。
    constexpr aurora::BuildContext ctx;  // env == nullptr
    AURORA_TEST_CHECK(aurora::media_query_of(ctx) == nullptr);
    const aurora::MediaQuery &fallback = aurora::MediaQuery::of(ctx);
    AURORA_TEST_CHECK_NEAR(fallback.scale_factor, 1.0F, 1e-6F);
    AURORA_TEST_CHECK(fallback.platform == aurora::PlatformKind::Unknown);
    AURORA_TEST_CHECK(fallback.orientation == aurora::ScreenOrientation::Portrait);
}

AURORA_TEST_CASE(folding_covers_every_surface_kind) {
    // 映射完备性：每个 SurfaceKind 都有确定落点；GLFW 由编译期 OS 兜底。
    const aurora::Platform host = aurora::platform();
    constexpr aurora::SurfaceKind kinds[] = {
        aurora::SurfaceKind::Headless, aurora::SurfaceKind::Win32, aurora::SurfaceKind::Glfw,
        aurora::SurfaceKind::D3D11,    aurora::SurfaceKind::X11,   aurora::SurfaceKind::Wayland,
        aurora::SurfaceKind::MacOS,    aurora::SurfaceKind::Wasm,  aurora::SurfaceKind::Tui,
    };
    for (const aurora::SurfaceKind kind : kinds) {
        const auto want = expected_folding(kind, host.kind, host.device);
        AURORA_TEST_CHECK(aurora::detail::platform_from_surface_kind(kind, host.kind) == want.first);
        AURORA_TEST_CHECK(aurora::detail::device_from_surface_kind(kind, host.device) == want.second);
    }
}

AURORA_TEST_CASE(from_surface_fills_folded_family_fields) {
    // HeadlessSurface 零依赖可构造：from_surface 的三栏按「构建内探测后端」折算落值。
    const aurora::HeadlessSurface surface("", aurora::Size{.width = 800.0F, .height = 600.0F});
    const aurora::MediaQuery mq = aurora::MediaQuery::from_surface(surface);
    const aurora::Platform host = aurora::platform();
    const auto want = expected_folding(host.surface, host.kind, host.device);
    AURORA_TEST_CHECK(mq.platform == want.first);
    AURORA_TEST_CHECK(mq.device == want.second);
    AURORA_TEST_CHECK_EQ(mq.size.width, 800.0F);
    AURORA_TEST_CHECK_EQ(mq.size.height, 600.0F);
}

AURORA_TEST_CASE(from_surface_motion_follows_process_settings) {
    // 减弱动效从进程级单例读取（Win32 与非 Win32 两支同源），可注入、可复原。
    ScopedSettings guard;
    const aurora::HeadlessSurface surface("", aurora::Size{.width = 800.0F, .height = 600.0F});

    aurora::set_accessibility_settings(aurora::AccessibilitySettings{.reduce_motion = true});
    AURORA_TEST_CHECK(aurora::MediaQuery::from_surface(surface).prefer_reduced_motion);

    aurora::set_accessibility_settings(aurora::AccessibilitySettings{});
    AURORA_TEST_CHECK_FALSE(aurora::MediaQuery::from_surface(surface).prefer_reduced_motion);
}

AURORA_TEST_CASE(resolve_breakpoint_boundaries_and_custom_thresholds) {
    // 默认阈值 600/840：边界值归属高档（左闭右开）。
    AURORA_TEST_CHECK(aurora::resolve_breakpoint(0.0F, 600.0F, 840.0F) == aurora::Breakpoint::Compact);
    AURORA_TEST_CHECK(aurora::resolve_breakpoint(599.9F, 600.0F, 840.0F) == aurora::Breakpoint::Compact);
    AURORA_TEST_CHECK(aurora::resolve_breakpoint(600.0F, 600.0F, 840.0F) == aurora::Breakpoint::Medium);
    AURORA_TEST_CHECK(aurora::resolve_breakpoint(839.9F, 600.0F, 840.0F) == aurora::Breakpoint::Medium);
    AURORA_TEST_CHECK(aurora::resolve_breakpoint(840.0F, 600.0F, 840.0F) == aurora::Breakpoint::Expanded);

    // 自定义阈值生效
    AURORA_TEST_CHECK(aurora::resolve_breakpoint(500.0F, 400.0F, 700.0F) == aurora::Breakpoint::Medium);
    AURORA_TEST_CHECK(aurora::resolve_breakpoint(750.0F, 400.0F, 700.0F) == aurora::Breakpoint::Expanded);
}

AURORA_TEST_CASE(breakpoint_builder_follows_media_query_width) {
    int builds = 0;
    auto last = Breakpoint::Compact;
    BreakpointBuilder bb([&](Breakpoint bp) -> Node {
        ++builds;
        last = bp;
        return Node{std::make_shared<Text>("bp")};
    });

    auto layout_with_width = [&](float w) {
        Environment env;
        MediaQuery mq;
        mq.size = Size{.width = w, .height = 800.0F};
        env.set_local<MediaQuery>(mq);
        BuildContext ctx;
        ctx.env = &env;
        LayoutEngine::layout(bb, Constraints{}, ctx);
    };

    // 500 → Compact（首次构建）
    layout_with_width(500.0F);
    AURORA_TEST_CHECK(bb.current_breakpoint() == Breakpoint::Compact);
    AURORA_TEST_CHECK(last == Breakpoint::Compact);
    AURORA_TEST_CHECK_EQ(builds, 1);

    // 700 → Medium（档位变化触发重建）
    layout_with_width(700.0F);
    AURORA_TEST_CHECK(bb.current_breakpoint() == Breakpoint::Medium);
    AURORA_TEST_CHECK_EQ(builds, 2);

    // 900 → Expanded
    layout_with_width(900.0F);
    AURORA_TEST_CHECK(bb.current_breakpoint() == Breakpoint::Expanded);
    AURORA_TEST_CHECK_EQ(builds, 3);

    // 同档位内变化（950）：只重新布局，不重建子树
    layout_with_width(950.0F);
    AURORA_TEST_CHECK(bb.current_breakpoint() == Breakpoint::Expanded);
    AURORA_TEST_CHECK_EQ(builds, 3);
}

AURORA_TEST_CASE(breakpoint_builder_falls_back_to_constraint_width) {
    // 无 MediaQuery 注入：退化为父约束最大宽度（无限约束视 0 → Compact）。
    int builds = 0;
    auto last = Breakpoint::Compact;
    BreakpointBuilder bb([&](Breakpoint bp) -> Node {
        ++builds;
        last = bp;
        return Node{std::make_shared<Text>("bp")};
    });

    constexpr BuildContext ctx;  // env == nullptr
    LayoutEngine::layout(bb, Constraints{}, ctx);  // max 无限 → 0 → Compact
    AURORA_TEST_CHECK(bb.current_breakpoint() == Breakpoint::Compact);
    AURORA_TEST_CHECK_EQ(builds, 1);

    constexpr Constraints bounded{.min = Size{.width = 0.0F, .height = 0.0F},
                                  .max = Size{.width = 700.0F, .height = 800.0F}};
    LayoutEngine::layout(bb, bounded, ctx);
    AURORA_TEST_CHECK(bb.current_breakpoint() == Breakpoint::Medium);
    AURORA_TEST_CHECK_EQ(builds, 2);
}

}  // namespace aurora::test_cases::utest_media_query
