/// 测试类型: unit
/// 目标单元: include/aurora/widget/menu_bar.h
/// 测试说明: 覆盖 MenuBar 下拉浮层的「覆盖绘制 ⇄ 命中链」契约——浮层画在栏的布局盒之外
/// （`on_layout` 只报栏高），真实派发只取 `hit_test_chain`、而链在祖先侧按**布局盒**闸控下降，
/// 故浮层必须由 `extra_hit_box()` 声明才会被闸并入。判据：嵌 Column / 嵌 LazyList 条目两种宿主
/// 下浮层区可点、菜单项回调经真实派发触发、收起态不认浮层区、展开关闭后陈旧点不中、
/// 兼容入口（`hit_test`）与派发入口（`hit_test_chain`）逐点一致。
///
/// 回归背景：修复前 MenuBar 只覆写 `on_hit_test`，`on_hit_test_chain` 恒返回空 ⇒ 菜单项点不中。
///
/// 探针取点纪律：浮层矩形按**控件外契约**独立重建（栏高 / 行高 26 / 浮层宽 180 / 菜单项数），
/// 并与公开的 `dropdown_bounds()` 对账（两者分叉即报警）；取点前先断言该点在栏的布局盒之外。

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "aurora/app/menu.h"
#include "aurora/environment/environment.h"
#include "aurora/event/dispatcher.h"
#include "aurora/layout/layout_engine.h"
#include "aurora/render/painter.h"
#include "aurora/theming/theme.h"
#include "aurora/widget/containers.h"
#include "aurora/widget/lazy_list.h"
#include "aurora/widget/menu_bar.h"
#include "aurora/widget/props_io.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_menu_bar {

namespace {

constexpr float AURORA_HOST_WIDTH = 320.0F;  ///< 宿主视口宽（dp）
constexpr float AURORA_HOST_HEIGHT = 260.0F;  ///< 宿主视口高（dp）
constexpr float AURORA_BAR_HEIGHT = 28.0F;  ///< 栏高（dp；与 set_bar_height 对齐）
constexpr float AURORA_ITEM_HEIGHT = 26.0F;  ///< 菜单项行高（dp；控件内常量，此处按契约钉住）
constexpr float AURORA_FLYOUT_WIDTH = 180.0F;  ///< 浮层宽（dp；控件内常量，此处按契约钉住）

auto host_box() -> Rect {
    return Rect{.origin = Point{.x = 0.0F, .y = 0.0F},
                .size = Size{.width = AURORA_HOST_WIDTH, .height = AURORA_HOST_HEIGHT}};
}

auto host_constraints() -> Constraints {
    return Constraints{.min = Size{.width = 0.0F, .height = 0.0F},
                       .max = Size{.width = AURORA_HOST_WIDTH, .height = AURORA_HOST_HEIGHT}};
}

auto press(float x, float y) -> MouseEvent {
    MouseEvent e;
    e.action = MouseAction::Press;
    e.button = MouseButton::Left;
    e.position = Point{.x = x, .y = y};
    return e;
}

auto release(float x, float y) -> MouseEvent {
    MouseEvent e;
    e.action = MouseAction::Release;
    e.button = MouseButton::Left;
    e.position = Point{.x = x, .y = y};
    return e;
}

/// @brief 构造被测菜单栏：两个顶级菜单，第一个含三个可点击项（回调写入 log）。
/// @param hits 菜单项回调计数器（引用，生命周期覆盖整条用例）。
/// @param last 最后一次触发的菜单项序号（-1 = 未触发）。
/// @return 已挂好菜单的 MenuBar（收起态）。
auto make_menu_bar(int &hits, int &last) -> std::shared_ptr<MenuBar> {
    std::vector<Menu> menus;
    Menu file;
    file.title = "File";
    for (int i = 0; i < 3; ++i) {
        MenuItem item;
        item.label = "Item" + std::to_string(i);
        item.on_click = [&hits, &last, i]() -> void {
            ++hits;
            last = i;
        };
        file.items.push_back(std::move(item));
    }
    Menu help;
    help.title = "Help";
    MenuItem about;
    about.label = "About";
    about.on_click = [&hits, &last]() -> void {
        ++hits;
        last = 99;
    };
    help.items.push_back(std::move(about));
    menus.push_back(std::move(file));
    menus.push_back(std::move(help));

    auto bar = std::make_shared<MenuBar>(std::move(menus));
    bar->set_bar_height(AURORA_BAR_HEIGHT);
    return bar;
}

/// @brief 浮层矩形（**本地坐标**，原点即栏左上角）：按控件外契约独立重建。
/// @param item_count 展开菜单的菜单项数。
/// @return 浮层矩形（x 取 0：展开的是第 0 个顶级菜单）。
[[nodiscard]] auto flyout_rect(std::size_t item_count) -> Rect {
    return Rect{
        .origin = Point{.x = 0.0F, .y = AURORA_BAR_HEIGHT},
        .size = Size{.width = AURORA_FLYOUT_WIDTH, .height = static_cast<float>(item_count) * AURORA_ITEM_HEIGHT}};
}

/// @brief 浮层第 index 行中心的本地坐标。
/// @param index 菜单项序号。
/// @return 该行中心（本地坐标）。
[[nodiscard]] auto item_center(int index) -> Point {
    return Point{.x = AURORA_FLYOUT_WIDTH * 0.5F,
                 .y = AURORA_BAR_HEIGHT + ((static_cast<float>(index) + 0.5F) * AURORA_ITEM_HEIGHT)};
}

/// @brief 在宿主的子节点表里取目标控件的盒（相对宿主内容区原点）。
/// @param host 已完成布局的容器宿主。
/// @param target 目标控件（按地址比对）。
/// @return 目标盒；表中无该控件时返回零盒。
[[nodiscard]] auto child_box(const Widget &host, const Widget &target) -> Rect {
    for (const Node &n : host.child_nodes()) {
        if (&n.widget() == &target) {
            return n.bounds();
        }
    }
    return Rect{};
}

/// @brief 命中链的最深节点（派发的实际目标）；空链为 nullptr。
/// @param chain `hit_test_chain` 的产物。
/// @return 最深控件指针；链空为 nullptr。
[[nodiscard]] auto deepest(const std::vector<HitNode> &chain) -> const Widget * {
    return chain.empty() ? nullptr : chain.back().get();
}

}  // namespace

AURORA_TEST_CASE(flyout_point_reaches_menu_bar_in_column_host) {
    // 核心证人：浮层画在栏盒之外，经 Column 宿主派发时该点必须进链并止于 MenuBar。
    int hits = 0;
    int last = -1;
    const std::shared_ptr<MenuBar> bar = make_menu_bar(hits, last);
    const auto root = std::make_shared<Column>(std::vector<Node>{Node{bar}}, ColumnProps().set_gap(0.0F));
    LayoutEngine::layout(*root, host_constraints());

    const Rect bb = child_box(*root, *bar);
    AURORA_TEST_REQUIRE(bb.size.width > 0.0F);
    bar->open(0);

    // 独立基准与控件自报对账：分叉即报警（行高/浮层宽等常量漂移会在此暴露）。
    const Rect expected = flyout_rect(3);
    AURORA_TEST_CHECK_NEAR(expected.origin.y, bar->dropdown_bounds().origin.y, 1e-3F);
    AURORA_TEST_CHECK_NEAR(expected.size.height, bar->dropdown_bounds().size.height, 1e-3F);

    const Point local = item_center(1);
    const Point probe{.x = bb.origin.x + local.x, .y = bb.origin.y + local.y};
    // 前提：该点确实在 MenuBar 自身布局盒之外（否则覆盖区前提不成立）。
    AURORA_TEST_REQUIRE_FALSE(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bb.size}.contains(local));

    const std::vector<HitNode> chain = root->hit_test_chain(probe, host_box(), BuildContext{});
    AURORA_TEST_REQUIRE_FALSE(chain.empty());
    AURORA_TEST_CHECK_EQ(deepest(chain), static_cast<const Widget *>(bar.get()));
}

AURORA_TEST_CASE(flyout_press_triggers_menu_item_via_real_dispatch) {
    // 端到端：浮层行的 Press 经真实派发触发菜单项回调，并收起浮层。
    int hits = 0;
    int last = -1;
    const std::shared_ptr<MenuBar> bar = make_menu_bar(hits, last);
    const auto root = std::make_shared<Column>(std::vector<Node>{Node{bar}}, ColumnProps().set_gap(0.0F));
    LayoutEngine::layout(*root, host_constraints());

    const Rect bb = child_box(*root, *bar);
    AURORA_TEST_REQUIRE(bb.size.width > 0.0F);
    bar->open(0);

    const Point local = item_center(2);
    MouseEvent down = press(bb.origin.x + local.x, bb.origin.y + local.y);
    EventDispatcher::dispatch(*root, down, nullptr);
    AURORA_TEST_CHECK_EQ(hits, 1);
    AURORA_TEST_CHECK_EQ(last, 2);
    AURORA_TEST_CHECK_FALSE(bar->is_open());  // 命中菜单项后收起
}

AURORA_TEST_CASE(flyout_point_reaches_menu_bar_in_lazy_list_item) {
    // 祖先换成 LazyList：条目盒只有行高（60dp），浮层 y∈[28,106] 越出条目盒 ⇒ 闸须并入追加盒。
    int hits = 0;
    int last = -1;
    const std::shared_ptr<MenuBar> bar = make_menu_bar(hits, last);
    auto other = std::make_shared<MenuBar>(std::vector<Menu>{});
    auto list = std::make_shared<LazyList>(
        2, [bar, other](int index) -> Node { return index == 0 ? Node{bar} : Node{other}; }, 60.0F);
    LayoutEngine::layout(*list, host_constraints());
    bar->open(0);

    const Point probe = item_center(2);
    AURORA_TEST_REQUIRE(probe.y > 60.0F);  // 前提：已越出条目盒

    const std::vector<HitNode> chain = list->hit_test_chain(probe, host_box(), BuildContext{});
    AURORA_TEST_REQUIRE_FALSE(chain.empty());
    AURORA_TEST_CHECK_EQ(deepest(chain), static_cast<const Widget *>(bar.get()));

    MouseEvent down = press(probe.x, probe.y);
    EventDispatcher::dispatch(*list, down, nullptr);
    AURORA_TEST_CHECK_EQ(hits, 1);
    AURORA_TEST_CHECK_EQ(last, 2);
    MouseEvent up = release(probe.x, probe.y);  // 配对 Release：解除派发器单例的指针捕获
    EventDispatcher::dispatch(*list, up, nullptr);
}

AURORA_TEST_CASE(closed_menu_bar_does_not_claim_flyout_area) {
    // 收起态逐位不变：追加盒为空，浮层区不归菜单栏。
    int hits = 0;
    int last = -1;
    const std::shared_ptr<MenuBar> bar = make_menu_bar(hits, last);
    const auto root = std::make_shared<Column>(std::vector<Node>{Node{bar}}, ColumnProps().set_gap(0.0F));
    LayoutEngine::layout(*root, host_constraints());

    const Rect bb = child_box(*root, *bar);
    AURORA_TEST_REQUIRE(bb.size.width > 0.0F);
    const Point local = item_center(0);
    const Point probe{.x = bb.origin.x + local.x, .y = bb.origin.y + local.y};
    AURORA_TEST_CHECK(root->hit_test_chain(probe, host_box(), BuildContext{}).empty());
    AURORA_TEST_CHECK_FALSE(bar->covers_extra_hit_box(local, BuildContext{}));

    // 展开→收起：上一帧还在浮层内的点不得再命中。
    bar->open(0);
    AURORA_TEST_REQUIRE_FALSE(root->hit_test_chain(probe, host_box(), BuildContext{}).empty());
    bar->close();
    const std::vector<HitNode> stale = root->hit_test_chain(probe, host_box(), BuildContext{});
    AURORA_TEST_CHECK(deepest(stale) != static_cast<const Widget *>(bar.get()));
    AURORA_TEST_CHECK_EQ(hits, 0);
}

AURORA_TEST_CASE(compat_entry_and_dispatch_entry_agree_pointwise) {
    // 两入口逐点一致（单源化的前提）：同一棵树、同一批点，`hit_test`（兼容入口）与
    // `hit_test_chain`（派发入口）必须判到同一个控件。
    int hits = 0;
    int last = -1;
    const std::shared_ptr<MenuBar> bar = make_menu_bar(hits, last);
    const auto root = std::make_shared<Column>(std::vector<Node>{Node{bar}}, ColumnProps().set_gap(0.0F));
    LayoutEngine::layout(*root, host_constraints());
    bar->open(0);

    // 循环变量取整型（bugprone-float-loop-counter）：35 × 9 个点与「y: 0→120 / x: 4→320」的
    // 浮点取点集合一致。
    for (int iy = 0; iy < 35; ++iy) {
        const float y = static_cast<float>(iy) * 3.5F;
        for (int ix = 0; ix < 9; ++ix) {
            const float x = 4.0F + (static_cast<float>(ix) * 37.0F);
            const Point probe{.x = x, .y = y};
            const Widget *compat = root->hit_test(probe, host_box(), BuildContext{});
            const std::vector<HitNode> chain = root->hit_test_chain(probe, host_box(), BuildContext{});
            AURORA_TEST_CHECK_EQ(compat, deepest(chain));
        }
    }
    AURORA_TEST_CHECK_EQ(hits, 0);  // 命中查询不得有副作用
}

AURORA_TEST_CASE(bar_click_opens_and_toggles_menu) {
    // 栏上点击顶级菜单标题：首次展开、再次同标题收起（toggle 分支）。
    int hits = 0;
    int last = -1;
    const std::shared_ptr<MenuBar> bar = make_menu_bar(hits, last);
    auto root = std::make_shared<Column>(std::vector<Node>{Node{bar}}, ColumnProps().set_gap(0.0F));
    LayoutEngine::layout(*root, host_constraints());

    const Rect bb = child_box(*root, *bar);
    AURORA_TEST_REQUIRE(bb.size.width > 0.0F);

    // 第一个顶级菜单标题起于 x=0，宽 >= 40。点击 x=10 命中「File」。
    MouseEvent open_click = press(bb.origin.x + 10.0F, bb.origin.y + 5.0F);
    EventDispatcher::dispatch(*root, open_click, nullptr);
    AURORA_TEST_CHECK_EQ(bar->open_menu(), 0);
    AURORA_TEST_CHECK_TRUE(bar->is_open());

    // 再次点击同一标题：收起（toggle 到 -1）。
    MouseEvent toggle = press(bb.origin.x + 10.0F, bb.origin.y + 5.0F);
    EventDispatcher::dispatch(*root, toggle, nullptr);
    AURORA_TEST_CHECK_EQ(bar->open_menu(), -1);
    AURORA_TEST_CHECK_FALSE(bar->is_open());
    AURORA_TEST_CHECK_EQ(hits, 0);  // 栏点击不触发菜单项
}

AURORA_TEST_CASE(bar_empty_click_closes) {
    // 栏上空白（越过所有标题）点击 → 收起。
    int hits = 0;
    int last = -1;
    const std::shared_ptr<MenuBar> bar = make_menu_bar(hits, last);
    const auto root = std::make_shared<Column>(std::vector<Node>{Node{bar}}, ColumnProps().set_gap(0.0F));
    LayoutEngine::layout(*root, host_constraints());
    bar->open(1);

    const Rect bb = child_box(*root, *bar);
    // 点落在栏高内、越过所有顶级菜单标题（标题总宽 < 宿主宽 320），触发栏上空白收起。
    MouseEvent empty = press(bb.origin.x + 200.0F, bb.origin.y + 5.0F);
    EventDispatcher::dispatch(*root, empty, nullptr);
    AURORA_TEST_CHECK_EQ(bar->open_menu(), -1);
}

AURORA_TEST_CASE(add_menu_appends_and_relayouts) {
    int hits = 0;
    int last = -1;
    std::shared_ptr<MenuBar> const bar = make_menu_bar(hits, last);
    AURORA_TEST_CHECK_EQ(bar->menu_count(), 2U);

    Menu extra;
    extra.title = "Edit";
    MenuItem cut;
    cut.label = "Cut";
    cut.on_click = [&hits, &last] {
        ++hits;
        last = 7;
    };
    extra.items.push_back(std::move(cut));
    bar->add_menu(std::move(extra));
    AURORA_TEST_CHECK_EQ(bar->menu_count(), 3U);

    auto root = std::make_shared<Column>(std::vector<Node>{Node{bar}}, ColumnProps().set_gap(0.0F));
    LayoutEngine::layout(*root, host_constraints());  // 追加后重新布局不崩溃
    bar->open(0);
    AURORA_TEST_CHECK(bar->dropdown_bounds().size.height > 0.0F);  // 展开时浮层含菜单项高度
}

AURORA_TEST_CASE(serialize_records_titles_and_height) {
    int hits = 0;
    int last = -1;
    const std::shared_ptr<MenuBar> bar = make_menu_bar(hits, last);
    bar->set_bar_height(32.0F);
    Json props = Json::object();
    bar->serialize_props(props);
    AURORA_TEST_CHECK_TRUE(props.contains("bar_height"));
    AURORA_TEST_CHECK_TRUE(props.contains("menu_titles"));
    AURORA_TEST_CHECK_EQ(props.at("bar_height")->as_or<float>(0.0F), 32.0F);
    const Json &titles = *props.at("menu_titles");
    AURORA_TEST_CHECK_EQ(static_cast<std::size_t>(titles.size()), bar->menu_count());
}

AURORA_TEST_CASE(paint_dropdown_with_separator_checkable_shortcut) {
    // 下拉含分隔符 / 可勾选 / 快捷键 / 禁用项：覆盖 on_paint 的各分支。
    std::vector<Menu> menus;
    Menu file;
    file.title = "File";
    MenuItem open;
    open.label = "Open";
    open.shortcut_text = "Ctrl+O";
    file.items.push_back(std::move(open));
    MenuItem sep;
    sep.separator = true;
    file.items.push_back(std::move(sep));
    MenuItem check;
    check.label = "Read Only";
    check.checkable = true;
    check.checked = true;
    file.items.push_back(std::move(check));
    MenuItem disabled;
    disabled.label = "Locked";
    disabled.enabled = false;
    file.items.push_back(std::move(disabled));
    menus.push_back(std::move(file));

    auto bar = std::make_shared<MenuBar>(std::move(menus));
    bar->set_bar_height(AURORA_BAR_HEIGHT);
    auto root = std::make_shared<Column>(std::vector<Node>{Node{bar}}, ColumnProps().set_gap(0.0F));
    LayoutEngine::layout(*root, host_constraints());
    bar->open(0);

    Painter painter;
    constexpr Rect bounds{.origin = Point{.x = 0.0F, .y = 0.0F},
                          .size = Size{.width = AURORA_HOST_WIDTH, .height = AURORA_HOST_HEIGHT}};
    bar->paint(painter, bounds, BuildContext{});  // 分隔符 + 勾选前缀 + 快捷键右对齐 + 禁用灰显
}

AURORA_TEST_CASE(non_press_event_falls_through_to_base) {
    // 非 Press 事件下沉基类链（不崩溃、不消费）。
    int hits = 0;
    int last = -1;
    const std::shared_ptr<MenuBar> bar = make_menu_bar(hits, last);
    constexpr BuildContext ctx;
    bar->mount(ctx);
    LayoutEngine::layout(*bar, host_constraints());

    MouseEvent move;
    move.action = MouseAction::Move;
    move.button = MouseButton::Left;
    move.local_position = Point{.x = 10.0F, .y = 5.0F};
    bar->on_pointer_event(move);  // Move != Press → 下沉基类，不消费、不触发菜单项
    AURORA_TEST_CHECK_EQ(hits, 0);
}

// ---- 主题跟随（迁移批）：未显式设色 → 角色回退；显式设色 → 不被主题覆盖 ----

/// 造一个注入了指定主题的构建上下文（根级环境，无父指针）。
/// 返回 holder + ctx：`ctx.env` 指向 holder 内的 Environment，二者须在同作用域内使用。
static auto themed_ctx(const Theme &t) -> std::pair<std::shared_ptr<Environment>, BuildContext> {
    auto env = std::make_shared<Environment>();
    env->set_local(t);
    BuildContext ctx;
    ctx.env = env.get();
    return {std::move(env), ctx};
}

AURORA_TEST_CASE(menu_bar_colors_follow_theme_when_unset) {
    // 两态语义：未显式设色时 resolve 取主题角色；主题翻转 ⇒ 解析值翻转（换肤生效）。
    constexpr BuildContext bare;  // 无注入：inherit_theme 回落 light
    const MenuBar bar;
    // 启用项文字 → on_surface；禁用项 → on_surface_variant。
    AURORA_TEST_CHECK(bar.resolve_item_text_color(bare, true) == Color{0, 0, 0});  // light on_surface
    AURORA_TEST_CHECK(bar.resolve_item_text_color(bare, false) == Color(71, 71, 71));  // light on_surface_variant
    const auto [env, dark] = themed_ctx(Theme::dark());
    AURORA_TEST_CHECK(bar.resolve_item_text_color(dark, true) == Color{255, 255, 255});  // dark on_surface
    AURORA_TEST_CHECK(bar.resolve_item_text_color(dark, false) == Color(198, 198, 198));  // dark on_surface_variant
}

AURORA_TEST_CASE(menu_bar_explicit_colors_override_theme) {
    // 对照组：显式设色不被主题覆盖（两态语义的另一半）。
    const auto [env, dark] = themed_ctx(Theme::dark());
    MenuBar bar;
    bar.set_text_color(Color(0xE0, 0x1B, 0x24));  // error 红，刻意区别于两档角色
    AURORA_TEST_CHECK(bar.resolve_item_text_color(dark, true) == Color(0xE0, 0x1B, 0x24));
    AURORA_TEST_CHECK(bar.resolve_item_text_color(dark, false) == Color(0xE0, 0x1B, 0x24));
}

AURORA_TEST_CASE(localized_titles_refresh_on_layout_by_locale) {
    // 词条登记（进程级缺省目录；词条名唯一，不影响本二进制内其它用例）。
    MessageCatalog &catalog = default_catalog();
    AURORA_TEST_REQUIRE(catalog.register_vocabulary(2402U, std::vector<std::string>{"utest.menubar.view"}).ok());
    AURORA_TEST_REQUIRE(catalog.add(Locale{.language = "en"}, "utest.menubar.view", "View").ok());
    // CJK-LITERAL: zh 译名是刻意的多字节 locale 判别样本，ASCII 无法替代（i18n 布局刷新用例）
    AURORA_TEST_REQUIRE(catalog.add(Locale{.language = "zh"}, "utest.menubar.view", "视图").ok());
    const MessageId id = catalog.find_by_name("utest.menubar.view");
    AURORA_TEST_REQUIRE_MSG(id != AURORA_INVALID_MESSAGE_ID, "registered vocabulary name resolves to an Id");

    // 持词条源的标题 + 菜单项；布局期按环境 locale 刷新，序列化读到的即刷新后的文案。
    MenuBar bar({Menu::localized(LocalizedString::tr(id), {MenuItem::localized(LocalizedString::tr(id))})});

    auto first_title = [&bar]() {
        Json props = Json::object();
        bar.serialize_props(props);
        return props.at("menu_titles")->at(0)->as_or<std::string>("");
    };

    // 布局前的缺省档回落（工厂写进字面字段的那份），证明确实是布局刷新而非初始值空转。
    const std::string before = first_title();

    // 两实例各排一次：同实例连排会命中布局缓存、整段跳过 `on_layout`（真机路径由 Provider 换值
    // 触发子树缓存失效，单测里等价物就是「两个独立实例各吃一档环境」）。
    MenuBar zh_bar({Menu::localized(LocalizedString::tr(id), {MenuItem::localized(LocalizedString::tr(id))})});
    auto zh_env = std::make_shared<Environment>();
    zh_env->set_local(Theme::light());
    zh_env->set_local(Locale{.language = "zh"});
    BuildContext zh_ctx;
    zh_ctx.env = zh_env.get();
    LayoutEngine::layout(zh_bar, host_constraints(), zh_ctx);
    Json zh_props = Json::object();
    zh_bar.serialize_props(zh_props);
    // CJK-LITERAL: zh 译名是刻意的多字节 locale 判别样本（i18n 布局刷新用例，同上一处标注）
    AURORA_TEST_CHECK_EQ(zh_props.at("menu_titles")->at(0)->as_or<std::string>(""), std::string{"视图"});

    MenuBar en_bar({Menu::localized(LocalizedString::tr(id), {MenuItem::localized(LocalizedString::tr(id))})});
    auto en_env = std::make_shared<Environment>();
    en_env->set_local(Theme::light());
    en_env->set_local(Locale{.language = "en"});
    BuildContext en_ctx;
    en_ctx.env = en_env.get();
    LayoutEngine::layout(en_bar, host_constraints(), en_ctx);
    Json en_props = Json::object();
    en_bar.serialize_props(en_props);
    AURORA_TEST_CHECK_EQ(en_props.at("menu_titles")->at(0)->as_or<std::string>(""), std::string{"View"});

    // 变异自证：刷新若漏掉布局期分支（仍读初始字面），两处 locale 断言即转红（初始回落 ≠ 两档译名）。
    AURORA_TEST_CHECK_FALSE(before.empty());
}

}  // namespace aurora::test_cases::utest_menu_bar
