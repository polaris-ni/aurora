/// 测试类型: unit
/// 目标单元: include/aurora/navigation/navigator_host.h
/// 测试说明: 覆盖 NavigatorHost 与 Navigator 的挂接——页面栈透传、非动画 push 的直绘展示、
/// 动画 push/pop/replace 的 TransitionLayer 合成与 Animator tick 进度推进、绘制完成丢弃旧页、
/// 滑动方向随压入/弹出翻转、open_uri 无转场重建、非动画换页的布局级标脏、自描述/信号收集/Hero 注册表、
/// 命中代理与析构时从 Animator 摘除；另含交互式返回的三段式链路（跟手 1:1 写进度不落栈、
/// 提交即落栈并续播到端点、取消回退到 0 后恢复当前页、在途拒绝再入、程序化压栈中断会话）
/// 与内置左缘手势（带内接管命中、带外照常下降、水平右拖触发提交、纵向拖动不劫持）

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "aurora/environment/build_context.h"
#include "aurora/event/dispatcher.h"
#include "aurora/navigation/hero.h"
#include "aurora/navigation/navigator_host.h"
#include "aurora/navigation/transition_layer.h"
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

// ---- 交互式返回：三段式链路 ----

AURORA_TEST_CASE(interactive_pop_tracks_finger_and_commits) {
    Animator anim;
    NavigatorHost host(anim);
    BuildContext const ctx;
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    host.mount(ctx);
    host.push(Route{
        solid_page(Color{0, 0, 255}), "detail",
        RouteTransition{
            .animated = true, .kind = TransitionKind::Slide, .curve = Curves::linear(), .duration_seconds = 0.4}});
    anim.tick(0.4);  // 推入到端点
    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter settled_push;
    settled_push.begin(80, 60);
    host.paint(settled_push, full_rect(80.0F, 60.0F), ctx);  // 绘制收层，回到单页
    AURORA_TEST_REQUIRE_EQ(display_types(host).size(), 1U);

    AURORA_TEST_REQUIRE_TRUE(host.begin_interactive_pop());
    AURORA_TEST_CHECK_TRUE(host.is_interactive_transition());
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 2U);  // 跟手不落栈
    AURORA_TEST_CHECK_NEAR(progress_of(host), 0.0, 1e-9F);
    const std::vector<std::string> types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"TransitionLayer"});

    host.set_interactive_progress(0.5);  // 跟手：直接写进度，不经控制器
    AURORA_TEST_CHECK_NEAR(progress_of(host), 0.5, 1e-9F);
    AURORA_TEST_CHECK_FALSE(anim.has_active());  // 跟手阶段不自启帧循环

    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter drag;
    drag.begin(80, 60);
    host.paint(drag, full_rect(80.0F, 60.0F), ctx);
    // 返回方向：离场页（蓝）右移、下层页（红）自左侧进入 → 左红右蓝。
    AURORA_TEST_CHECK_EQ(drag.get_pixel(20, 30), Color{255, 0, 0});
    AURORA_TEST_CHECK_EQ(drag.get_pixel(60, 30), Color{0, 0, 255});
    AURORA_TEST_CHECK_TRUE(host.is_interactive_transition());  // 中段绘制不自行收层

    host.finish_interactive_pop(true);
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 1U);  // 提交即落栈
    AURORA_TEST_CHECK_FALSE(host.is_interactive_transition());
    AURORA_TEST_CHECK_TRUE(anim.has_active());  // 剩余行程由收尾段补完

    anim.tick(0.4);
    AURORA_TEST_CHECK_NEAR(progress_of(host), 1.0, 1e-4F);
    Painter done;
    done.begin(80, 60);
    host.paint(done, full_rect(80.0F, 60.0F), ctx);
    AURORA_TEST_CHECK_EQ(done.get_pixel(40, 30), Color{255, 0, 0});  // 已回到 home
    AURORA_TEST_CHECK_EQ(display_types(host)[0], std::string{"Provider"});
}

AURORA_TEST_CASE(interactive_pop_cancel_restores_current_page) {
    Animator anim;
    NavigatorHost host(anim);
    BuildContext const ctx;
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    host.mount(ctx);
    host.push(Route{
        solid_page(Color{0, 0, 255}), "detail",
        RouteTransition{
            .animated = true, .kind = TransitionKind::Slide, .curve = Curves::linear(), .duration_seconds = 0.4}});
    anim.tick(0.4);
    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter settled_push;
    settled_push.begin(80, 60);
    host.paint(settled_push, full_rect(80.0F, 60.0F), ctx);

    AURORA_TEST_REQUIRE_TRUE(host.begin_interactive_pop());
    host.set_interactive_progress(0.3);
    host.finish_interactive_pop(false);

    // 取消不落栈：depth 仍为 2，栈顶仍是离场页。
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 2U);
    AURORA_TEST_CHECK_EQ(host.navigator().current().name(), std::string{"detail"});
    AURORA_TEST_CHECK_FALSE(host.is_interactive_transition());
    AURORA_TEST_CHECK_TRUE(anim.has_active());

    anim.tick(0.5);  // 反向回到 0
    AURORA_TEST_CHECK_NEAR(progress_of(host), 0.0, 1e-4F);
    AURORA_TEST_CHECK_FALSE(anim.has_active());

    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter back;
    back.begin(80, 60);
    host.paint(back, full_rect(80.0F, 60.0F), ctx);
    AURORA_TEST_CHECK_EQ(display_types(host)[0], std::string{"Provider"});  // 合成层已丢弃
    AURORA_TEST_CHECK_EQ(back.get_pixel(40, 30), Color{0, 0, 255});  // 仍是 detail
}

AURORA_TEST_CASE(interactive_pop_refuses_without_available_target) {
    Animator anim;
    NavigatorHost host(anim);
    BuildContext const ctx;
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    host.mount(ctx);

    // 仅根页：无可弹目标。
    AURORA_TEST_CHECK_FALSE(host.begin_interactive_pop());

    host.push(Route{solid_page(Color{0, 0, 255}), "detail", animated_transition()});
    AURORA_TEST_CHECK_FALSE(host.begin_interactive_pop());  // 自动转场在途
    anim.tick(0.4);
    AURORA_TEST_CHECK_FALSE(host.begin_interactive_pop());  // 已到端点但尚未绘制收层，仍在途
    host.layout(bounded(80.0F, 60.0F), ctx);
    Painter p;
    p.begin(80, 60);
    host.paint(p, full_rect(80.0F, 60.0F), ctx);

    AURORA_TEST_REQUIRE_TRUE(host.begin_interactive_pop());
    AURORA_TEST_CHECK_FALSE(host.begin_interactive_pop());  // 交互态自身再入被拒
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 2U);
}

AURORA_TEST_CASE(interactive_pop_aborted_by_programmatic_push) {
    Animator anim;
    NavigatorHost host(anim);
    BuildContext const ctx;
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    host.mount(ctx);
    host.push(Route{solid_page(Color{0, 0, 255}), "detail"});
    host.layout(bounded(80.0F, 60.0F), ctx);

    AURORA_TEST_REQUIRE_TRUE(host.begin_interactive_pop());
    host.set_interactive_progress(0.4);
    host.push(Route{solid_page(Color{0, 160, 0}), "modal"});  // 未开转场

    // 程序化压栈先中断交互态：不留合成层、不留交互标记，栈按压栈语义前进。
    AURORA_TEST_CHECK_FALSE(host.is_interactive_transition());
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 3U);
    AURORA_TEST_CHECK_EQ(host.navigator().current().name(), std::string{"modal"});
    const std::vector<std::string> types = display_types(host);
    AURORA_TEST_REQUIRE_EQ(types.size(), 1U);
    AURORA_TEST_CHECK_EQ(types[0], std::string{"Provider"});
}

// ---- 内置左缘返回手势 ----

namespace {

/// 装配一个「home → detail（Slide 转场）」并推到端点的宿主，返回 detail 页控件指针。
/// @param host 待装配的宿主。
/// @param anim 驱动该宿主的动画器（用于把推入推到端点）。
/// @param ctx 构建上下文。
auto settle_push(NavigatorHost &host, Animator &anim, const BuildContext &ctx) -> void {
    host.push(Route{
        solid_page(Color{0, 0, 255}), "detail",
        RouteTransition{
            .animated = true, .kind = TransitionKind::Slide, .curve = Curves::linear(), .duration_seconds = 0.4}});
    anim.tick(0.4);
    host.layout(bounded(100.0F, 80.0F), ctx);
    Painter p;
    p.begin(100, 80);
    host.paint(p, full_rect(100.0F, 80.0F), ctx);
}

auto mouse(MouseAction action, float x, float y) -> MouseEvent {
    MouseEvent e;
    e.action = action;
    e.position = Point{.x = x, .y = y};
    return e;
}

}  // namespace

AURORA_TEST_CASE(edge_swipe_claims_band_only_when_enabled) {
    Animator anim;
    NavigatorHost host(anim);
    BuildContext const ctx;
    auto page = std::make_shared<SolidBox>(Color{255, 0, 0});
    host.push(Route{Node{page}, "home"});
    host.mount(ctx);
    host.push(Route{solid_page(Color{0, 0, 255}), "detail"});
    host.layout(bounded(100.0F, 80.0F), ctx);

    const Rect box = full_rect(100.0F, 80.0F);
    const Point edge{.x = 2.0F, .y = 40.0F};

    // 缺省关闭：左缘照常下降给页面（链尾是页控件）。
    std::vector<HitNode> chain = host.hit_test_chain(edge, box, ctx);
    AURORA_TEST_REQUIRE_TRUE(chain.size() >= 2U);
    AURORA_TEST_CHECK_EQ(chain.front().ptr, static_cast<Widget *>(&host));
    AURORA_TEST_CHECK_TRUE(chain.back().ptr != static_cast<Widget *>(&host));

    host.set_edge_swipe_back_enabled(true);
    chain = host.hit_test_chain(edge, box, ctx);
    AURORA_TEST_REQUIRE_EQ(chain.size(), 1U);  // 带内由宿主独占
    AURORA_TEST_CHECK_EQ(chain[0].ptr, static_cast<Widget *>(&host));

    // 带外仍走页面：`AURORA_EDGE_SWIPE_BAND_DP` = 20 逻辑 dp。
    chain = host.hit_test_chain(Point{.x = 40.0F, .y = 40.0F}, box, ctx);
    AURORA_TEST_REQUIRE_TRUE(chain.size() >= 2U);
    AURORA_TEST_CHECK_TRUE(chain.back().ptr != static_cast<Widget *>(&host));
}

AURORA_TEST_CASE(edge_swipe_drag_commits_and_pops) {
    Animator anim;
    NavigatorHost host(anim);
    BuildContext const ctx;
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    host.mount(ctx);
    settle_push(host, anim, ctx);
    host.set_edge_swipe_back_enabled(true);

    EventDispatcher disp;
    MouseEvent press = mouse(MouseAction::Press, 6.0F, 40.0F);
    AURORA_TEST_CHECK_TRUE(disp.dispatch_mouse(host, press));
    AURORA_TEST_CHECK_FALSE(host.is_interactive_transition());  // 未超 slop，尚未进入交互态

    MouseEvent move = mouse(MouseAction::Move, 76.0F, 42.0F);
    disp.dispatch_mouse(host, move);
    AURORA_TEST_CHECK_TRUE(host.is_interactive_transition());
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 2U);  // 跟手未落栈
    AURORA_TEST_CHECK_NEAR(progress_of(host), 0.7, 1e-4F);  // (76 - 6) / 100

    MouseEvent release = mouse(MouseAction::Release, 76.0F, 42.0F);
    disp.dispatch_mouse(host, release);
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 1U);  // 过 0.5 阈值 → 提交
    AURORA_TEST_CHECK_FALSE(host.is_interactive_transition());

    anim.tick(0.4);
    Painter done;
    done.begin(100, 80);
    host.paint(done, full_rect(100.0F, 80.0F), ctx);
    AURORA_TEST_CHECK_EQ(done.get_pixel(50, 40), Color{255, 0, 0});
}

AURORA_TEST_CASE(edge_swipe_ignores_vertical_drag) {
    Animator anim;
    NavigatorHost host(anim);
    BuildContext const ctx;
    host.push(Route{solid_page(Color{255, 0, 0}), "home"});
    host.mount(ctx);
    settle_push(host, anim, ctx);
    host.set_edge_swipe_back_enabled(true);

    EventDispatcher disp;
    MouseEvent press = mouse(MouseAction::Press, 6.0F, 10.0F);
    disp.dispatch_mouse(host, press);
    const double before = progress_of(host);  // 上一次转场结束停在 1，本用例只关心「未被改写」

    // 主轴锁为纵向：不劫持返回，也不进入交互态。
    MouseEvent move = mouse(MouseAction::Move, 8.0F, 70.0F);
    disp.dispatch_mouse(host, move);
    AURORA_TEST_CHECK_FALSE(host.is_interactive_transition());
    AURORA_TEST_CHECK_NEAR(progress_of(host), before, 1e-9F);

    MouseEvent release = mouse(MouseAction::Release, 8.0F, 70.0F);
    disp.dispatch_mouse(host, release);
    AURORA_TEST_CHECK_EQ(host.navigator().depth(), 2U);
    AURORA_TEST_CHECK_EQ(display_types(host)[0], std::string{"Provider"});
}

AURORA_TEST_CASE(zoom_and_containers_transitions_converge_to_their_endpoints) {
    // 缩放类转场走离屏合成（子树先渲一张缓冲、再按绕中心的缩放矩阵贴回）。这条钉的是矩阵的
    // 收敛性：进度 0 只能看到旧页、进度 1 只能看到新页，且倍率在端点回到 1——矩阵把中心或偏移
    // 算错时，端点画面会出现错位或空隙，下面两条像素断言立刻转红。
    for (const TransitionKind kind : {TransitionKind::Zoom, TransitionKind::ContainersTransform}) {
        State<double> progress{0.0};
        TransitionLayer layer(solid_page(Color{255, 0, 0}), solid_page(Color{0, 0, 255}), &progress, kind);
        BuildContext const ctx;
        layer.mount(ctx);
        (void)layer.layout(bounded(80.0F, 60.0F), ctx);

        Painter start;
        start.begin(80, 60);
        layer.paint(start, full_rect(80.0F, 60.0F), ctx);
        AURORA_TEST_CHECK_EQ(start.get_pixel(40, 30), Color{255, 0, 0});  // 起点只有旧页

        progress.set(1.0);
        Painter end;
        end.begin(80, 60);
        layer.paint(end, full_rect(80.0F, 60.0F), ctx);
        AURORA_TEST_CHECK_EQ(end.get_pixel(40, 30), Color{0, 0, 255});  // 终点只有新页且已复位
        layer.unmount();
    }
}

AURORA_TEST_CASE(hero_radius_survives_serialize_roundtrip) {
    // 形状插值的半径是 Hero 的属性：序列化只在 >0 时落键（直角是默认、不占盘），反序列化夹掉负值。
    Hero hero("card", solid_page(Color{0, 0, 0}));
    AURORA_TEST_CHECK_NEAR(hero.radius(), 0.0F, 1e-6F);

    Json plain = Json::object();
    hero.serialize_props(plain);
    AURORA_TEST_CHECK_FALSE(plain.contains("radius"));

    hero.set_radius(24.0F);
    AURORA_TEST_CHECK_NEAR(hero.radius(), 24.0F, 1e-6F);
    Json with_radius = Json::object();
    hero.serialize_props(with_radius);
    AURORA_TEST_REQUIRE_TRUE(with_radius.contains("radius"));

    Hero restored("card", solid_page(Color{0, 0, 0}));
    restored.deserialize_props(with_radius);
    AURORA_TEST_CHECK_NEAR(restored.radius(), 24.0F, 1e-6F);

    // 负值夹为 0（直角），不让负半径进裁剪路径。
    hero.set_radius(-5.0F);
    AURORA_TEST_CHECK_NEAR(hero.radius(), 0.0F, 1e-6F);
}

}  // namespace aurora::test_cases::utest_navigator_host
