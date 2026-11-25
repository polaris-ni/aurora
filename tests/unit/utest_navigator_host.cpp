/// 测试类型: unit
/// 目标单元: include/aurora/navigation/navigator_host.h
/// 测试说明: 覆盖 NavigatorHost 与 Navigator 的挂接——页面栈透传、非动画 push 的直绘展示、
/// 动画 push/pop/replace 的 TransitionLayer 合成与 Animator tick 进度推进、绘制完成丢弃旧页、
/// 滑动方向随压入/弹出翻转、open_uri 无转场重建、非动画换页的布局级标脏、自描述/信号收集/Hero 注册表、
/// 命中代理与析构时从 Animator 摘除

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "aurora/environment/build_context.h"
#include "aurora/navigation/navigator_host.h"
#include "aurora/render/painter.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_navigator_host {

namespace {

/// 纯色填充探针叶控件：布局取满约束、绘制整块填充（像素断言无字体依赖）。
class SolidBox final : public LeafWidget {
  public:
    explicit SolidBox(Color fill = Color{255, 0, 0}) : fill_(fill) {}

    [[nodiscard]] auto type_name() const -> const char * override { return "SolidBox"; }

  protected:
    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override { return c.constrain(c.max); }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext & /*ctx*/) -> void override {
        p.fill_rect(bounds, fill_);
    }

  private:
    Color fill_;
};

auto solid_page(Color fill) -> Node { return Node{std::make_shared<SolidBox>(fill)}; }

auto bounded(float w, float h) -> Constraints {
    return Constraints{.min = Size{.width = 0.0F, .height = 0.0F}, .max = Size{.width = w, .height = h}};
}

auto full_rect(float w, float h) -> Rect {
    return Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = w, .height = h}};
}

auto animated_transition() -> RouteTransition {
    return RouteTransition{.animated = true, .kind = TransitionKind::Fade, .duration_seconds = 0.3};
}

/// 收集 host 当前展示子树的类型名序列。
auto display_types(const NavigatorHost &host) -> std::vector<std::string> {
    std::vector<std::string> names;
    host.for_each_child([&names](const Widget &w) -> void { names.emplace_back(w.type_name()); });
    return names;
}

/// 读回转场进度（宿主把 `progress_` 作为唯一信号源交给订阅方）。
auto progress_of(NavigatorHost &host) -> double {
    StateSink sigs;
    host.collect_signals(sigs);
    if (sigs.sources().empty()) {
        return -1.0;
    }
    const auto *src = dynamic_cast<const detail::SourceOf<double> *>(sigs.sources().front().get());
    return src != nullptr ? src->value() : -1.0;
}

}  // namespace

AURORA_TEST_CASE(host_push_builds_stack) {
    Animator anim;
    NavigatorHost host(anim);

    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    host.push(Route{solid_page(Color{0, 0, 255}), "detail"});

    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 2U);
    AURORA_TEST_CHECK_EQ(host.navigator().current().name(), std::string{"detail"});
    AURORA_TEST_CHECK_TRUE(host.navigator().can_pop());
}

AURORA_TEST_CASE(host_unanimated_push_keeps_page_display) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    host.push(Route{solid_page(Color{0, 160, 0}), "settings"});  // 未开转场

    // 无转场：展示层直接是 Provider 包裹的当前页，动画器保持空闲。
    const std::vector<std::string> types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"Provider"});
    AURORA_TEST_CHECK_FALSE(anim.has_active());
}

AURORA_TEST_CASE(host_animated_push_transition_lifecycle) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});

    BuildContext const ctx;
    host.mount(ctx);
    host.push(Route{solid_page(Color{0, 0, 255}), "detail", animated_transition()});

    // 转场开始：展示层切换为 TransitionLayer，控制器进入 Forward。
    std::vector<std::string> types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"TransitionLayer"});
    AURORA_TEST_CHECK_TRUE(anim.has_active());

    // 一帧推进跨过时长：进度到 1，动画器转闲置。
    anim.tick(0.4);
    StateSink sigs;
    host.collect_signals(sigs);
    AURORA_TEST_REQUIRE_EQ(sigs.sources().size(), 1U);
    const auto *progress = dynamic_cast<const detail::SourceOf<double> *>(sigs.sources()[0].get());
    AURORA_TEST_REQUIRE_NOT_NULL(progress);
    AURORA_TEST_CHECK_NEAR(progress->value(), 1.0, 1e-4F);
    AURORA_TEST_CHECK_FALSE(anim.has_active());

    // 完成后绘制一帧：on_paint 丢弃旧页，展示层回到 Provider 包裹的新页。
    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter p;
    p.begin(80, 60);
    host.paint(p, full_rect(80.0F, 60.0F), ctx);
    types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"Provider"});
    AURORA_TEST_CHECK_EQ(p.get_pixel(40, 30), Color{0, 0, 255});
}

AURORA_TEST_CASE(host_pop_refused_at_root) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});

    AURORA_TEST_CHECK_FALSE(host.pop());
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 1U);
    AURORA_TEST_CHECK_FALSE(anim.has_active());  // 拒绝时不启动转场
    const std::vector<std::string> types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"Provider"});
}

AURORA_TEST_CASE(host_pop_transitions_and_completes) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    host.push(Route{solid_page(Color{0, 0, 255}), "detail"});

    BuildContext const ctx;
    host.mount(ctx);
    AURORA_TEST_CHECK_TRUE(host.pop());  // pop 默认 Fade 转场

    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 1U);
    std::vector<std::string> types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"TransitionLayer"});
    AURORA_TEST_CHECK_TRUE(anim.has_active());

    anim.tick(0.4);
    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter p;
    p.begin(80, 60);
    host.paint(p, full_rect(80.0F, 60.0F), ctx);
    types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"Provider"});
    AURORA_TEST_CHECK_EQ(p.get_pixel(40, 30), Color{255, 0, 0});  // 应回到 home 页
}

AURORA_TEST_CASE(host_push_replacement_transitions_in_place) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    BuildContext const ctx;
    host.mount(ctx);

    host.push_replacement(Route{solid_page(Color{0, 160, 0}), "edited", animated_transition()});

    // 原地换页：深度不变，走转场合成。
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 1U);
    AURORA_TEST_CHECK_EQ(host.navigator().current().name(), std::string{"edited"});
    std::vector<std::string> types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"TransitionLayer"});
    AURORA_TEST_CHECK_TRUE(anim.has_active());

    anim.tick(0.4);
    Painter p;
    p.begin(60, 60);
    host.layout(bounded(60.0F, 60.0F), ctx);
    host.paint(p, full_rect(60.0F, 60.0F), ctx);
    types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"Provider"});
    AURORA_TEST_CHECK_EQ(p.get_pixel(30, 30), Color{0, 160, 0});
}

AURORA_TEST_CASE(host_open_uri_replaces_stack_without_transition) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    BuildContext const ctx;
    host.mount(ctx);
    host.push(Route{solid_page(Color{0, 0, 255}), "detail"});

    const std::function<Route(const std::string &)> build = [](const std::string &name) -> Route {
        return Route{solid_page(Color{0, 160, 0}), name};
    };
    host.open_uri("alpha/beta", build);

    // 直接替换整栈、无转场动画：展示层立即回到普通页面。
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 2U);
    const std::vector<std::string> path = host.navigator().path();
    AURORA_TEST_REQUIRE_EQ(path.size(), 2U);
    AURORA_TEST_CHECK_STREQ(path[0], "alpha");
    AURORA_TEST_CHECK_STREQ(path[1], "beta");
    const std::vector<std::string> types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"Provider"});
}

AURORA_TEST_CASE(host_unanimated_page_swap_marks_layout_dirty) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    BuildContext const ctx;
    host.mount(ctx);

    std::vector<bool> flags;
    host.on_dirty = [&flags](bool layout) -> void { flags.push_back(layout); };

    const std::function<Route(const std::string &)> build = [](const std::string &name) -> Route {
        return Route{solid_page(Color{0, 160, 0}), name};
    };
    host.open_uri("alpha", build);
    host.push(Route{solid_page(Color{0, 0, 255}), "beta"});  // 未开转场

    // 非动画换页须各自发出一次「含布局脏」的重绘请求：只标绘脏会命中布局缓存、留旧页几何。
    AURORA_TEST_REQUIRE_EQ(flags.size(), 2U);
    AURORA_TEST_CHECK_TRUE(flags[0]);
    AURORA_TEST_CHECK_TRUE(flags[1]);
}

AURORA_TEST_CASE(host_self_description_and_signals) {
    Animator anim;
    NavigatorHost host(anim);

    AURORA_TEST_CHECK_STREQ(host.type_name(), "NavigatorHost");
    AURORA_TEST_CHECK_FALSE(host.can_cache_display_list());  // 转场宿主不可缓存 Display List

    const auto desc = host.describe();
    AURORA_TEST_CHECK_EQ(desc.name, std::string{"NavigatorHost"});
    AURORA_TEST_CHECK_EQ(desc.children_policy, std::string{"single"});

    StateSink sigs;
    host.collect_signals(sigs);
    AURORA_TEST_REQUIRE_EQ(sigs.sources().size(), 1U);
    AURORA_TEST_CHECK_NOT_NULL(dynamic_cast<const detail::SourceOf<double> *>(sigs.sources()[0].get()));  // progress

    // Hero 注册表内部持有且实例稳定。
    AURORA_TEST_CHECK_NOT_NULL(host.hero_registry().get());
    AURORA_TEST_CHECK_EQ(host.hero_registry().get(), host.hero_registry().get());
}

AURORA_TEST_CASE(host_hit_test_delegates_to_current_page) {
    Animator anim;
    NavigatorHost host(anim);
    auto page = std::make_shared<SolidBox>(Color{255, 0, 0});
    host.push(Route{Node{page}, "home"});

    BuildContext const ctx;
    Widget *const hit = host.hit_test(Point{.x = 50.0F, .y = 25.0F}, full_rect(100.0F, 50.0F), ctx);
    AURORA_TEST_CHECK_EQ(hit, page.get());

    const Widget *miss = host.hit_test(Point{.x = 150.0F, .y = 25.0F}, full_rect(100.0F, 50.0F), ctx);
    AURORA_TEST_CHECK_NULL(miss);
}

AURORA_TEST_CASE(host_hit_test_chain_delegates_to_current_page) {
    Animator anim;
    NavigatorHost host(anim);
    auto page = std::make_shared<SolidBox>(Color{255, 0, 0});
    host.push(Route{Node{page}, "home"});

    BuildContext const ctx;
    const Rect box = full_rect(100.0F, 50.0F);

    // 事件派发走命中链（EventDispatcher::dispatch_mouse → Widget::hit_test_chain）：链须自宿主
    // 起、到页控件为止，否则按下会被判为「点击空白」，页面内交互全部失效。
    const auto chain = host.hit_test_chain(Point{.x = 50.0F, .y = 25.0F}, box, ctx);
    AURORA_TEST_CHECK_FALSE(chain.empty());
    AURORA_TEST_CHECK_EQ(chain.front().ptr, static_cast<Widget *>(&host));
    AURORA_TEST_CHECK_EQ(chain.back().ptr, page.get());

    // 页外坐标（叶控件判定越界）：链为空，派发器据此走「点击空白」分支。
    AURORA_TEST_CHECK_TRUE(host.hit_test_chain(Point{.x = 150.0F, .y = 25.0F}, box, ctx).empty());
}

AURORA_TEST_CASE(host_destructor_detaches_from_animator) {
    Animator anim;
    {
        NavigatorHost host(anim);
        host.push(Route{solid_page(Color{255, 0, 0}), "home"});
        host.push(Route{solid_page(Color{0, 0, 255}), "detail", animated_transition()});
        AURORA_TEST_CHECK_TRUE(anim.has_active());
    }

    // host 持有的控制器先于 Animator 析构：析构须摘除登记，帧推进不得触挂垂。
    AURORA_TEST_CHECK_FALSE(anim.has_active());
    anim.tick(1.0);
    AURORA_TEST_CHECK_FALSE(anim.has_active());
}

AURORA_TEST_CASE(host_transition_curve_is_taken_from_each_route) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    BuildContext const ctx;
    host.mount(ctx);

    // 缓入：0.5 处的进度是 0.5³ = 0.125，与线性的 0.5 区分得开。
    host.push(Route{
        solid_page(Color{0, 0, 255}), "a",
        RouteTransition{
            .animated = true, .kind = TransitionKind::Fade, .curve = Curves::ease_in(), .duration_seconds = 0.4}});
    anim.tick(0.2);
    AURORA_TEST_CHECK_NEAR(progress_of(host), 0.125, 1e-3F);

    // 紧接着换一条线性曲线：若绑定沿用首条曲线，这里仍会是 0.125。
    host.push(
        Route{solid_page(Color{0, 160, 0}), "b",
              RouteTransition{
                  .animated = true, .kind = TransitionKind::Fade, .curve = Curves::linear(), .duration_seconds = 0.4}});
    anim.tick(0.2);
    AURORA_TEST_CHECK_NEAR(progress_of(host), 0.5, 1e-3F);
}

AURORA_TEST_CASE(host_transition_duration_is_taken_from_each_route) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    BuildContext const ctx;
    host.mount(ctx);

    host.push(Route{solid_page(Color{0, 0, 255}), "short",
                    RouteTransition{.animated = true, .kind = TransitionKind::Fade, .duration_seconds = 0.1}});
    anim.tick(0.1);
    AURORA_TEST_CHECK_NEAR(progress_of(host), 1.0, 1e-3F);
    AURORA_TEST_CHECK_FALSE(anim.has_active());

    // 第二条 0.6 秒：若时长仍沿用首条的 0.1 秒，这里会已到 1 且动画器闲置。
    host.push(Route{solid_page(Color{0, 160, 0}), "long",
                    RouteTransition{.animated = true, .kind = TransitionKind::Fade, .duration_seconds = 0.6}});
    anim.tick(0.3);
    AURORA_TEST_CHECK_NEAR(progress_of(host), 0.5, 1e-3F);
    AURORA_TEST_CHECK_TRUE(anim.has_active());
}

AURORA_TEST_CASE(host_pop_uses_departing_route_kind) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    BuildContext const ctx;
    host.mount(ctx);
    host.push(Route{
        solid_page(Color{0, 0, 255}), "detail",
        RouteTransition{
            .animated = true, .kind = TransitionKind::Slide, .curve = Curves::linear(), .duration_seconds = 0.4}});
    anim.tick(0.4);  // 推入完成

    AURORA_TEST_REQUIRE_TRUE(host.pop());
    std::vector<std::string> types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"TransitionLayer"});

    // 滑动到一半：返回时方向翻转——新页（home，红）自左侧进入、旧页（detail，蓝）右移，
    // 两半区各自纯色。若方向未翻转，两半区颜色会对调。
    anim.tick(0.2);
    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter p;
    p.begin(80, 60);
    host.paint(p, full_rect(80.0F, 60.0F), ctx);
    AURORA_TEST_CHECK_EQ(p.get_pixel(20, 30), Color{255, 0, 0});
    AURORA_TEST_CHECK_EQ(p.get_pixel(60, 30), Color{0, 0, 255});
}

AURORA_TEST_CASE(host_pop_without_declaration_keeps_default_fade) {
    Animator anim;
    NavigatorHost host(anim);
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    BuildContext const ctx;
    host.mount(ctx);
    host.push(Route{solid_page(Color{0, 0, 255}), "detail"});  // 未声明 animated

    AURORA_TEST_REQUIRE_TRUE(host.pop());
    const std::vector<std::string> types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"TransitionLayer"});
    AURORA_TEST_CHECK_TRUE(anim.has_active());

    // 0.3 秒的一半：缺省淡出仍生效，中心像素既不是纯旧页也不是纯新页。
    anim.tick(0.15);
    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter p;
    p.begin(80, 60);
    host.paint(p, full_rect(80.0F, 60.0F), ctx);
    const Color mid = p.get_pixel(40, 30);
    AURORA_TEST_CHECK_TRUE(mid != Color{255, 0, 0});
    AURORA_TEST_CHECK_TRUE(mid != Color{0, 0, 255});
}

AURORA_TEST_CASE(host_slide_direction_follows_navigation_action) {
    Animator anim;
    NavigatorHost host(anim);
    BuildContext const ctx;
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    host.mount(ctx);

    // 压入：旧页左出、新页右入（正向），t=0.5 时左红右蓝。
    host.push(Route{
        solid_page(Color{0, 0, 255}), "detail",
        RouteTransition{
            .animated = true, .kind = TransitionKind::Slide, .curve = Curves::linear(), .duration_seconds = 0.4}});
    anim.tick(0.2);
    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter push_p;
    push_p.begin(80, 60);
    host.paint(push_p, full_rect(80.0F, 60.0F), ctx);
    AURORA_TEST_CHECK_EQ(push_p.get_pixel(20, 30), Color{255, 0, 0});
    AURORA_TEST_CHECK_EQ(push_p.get_pixel(60, 30), Color{0, 0, 255});

    anim.tick(0.2);  // 推入完成，准备返回

    // 弹出：old=detail（蓝）右出、new=home（红）左入，t=0.5 同样左红右蓝。
    // 与压入时像素分布相同，但新旧页身份对调——方向若未翻转，此处会是左蓝右红。
    AURORA_TEST_REQUIRE_TRUE(host.pop());
    anim.tick(0.2);
    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter pop_p;
    pop_p.begin(80, 60);
    host.paint(pop_p, full_rect(80.0F, 60.0F), ctx);
    AURORA_TEST_CHECK_EQ(pop_p.get_pixel(20, 30), Color{255, 0, 0});
    AURORA_TEST_CHECK_EQ(pop_p.get_pixel(60, 30), Color{0, 0, 255});
}

}  // namespace aurora::test_cases::utest_navigator_host
