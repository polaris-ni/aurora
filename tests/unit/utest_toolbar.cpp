/// 测试类型: unit
/// 目标单元: include/aurora/widget/toolbar.h
/// 测试说明: 覆盖 ToolBar/StatusBar 的类型契约与自描述（权威表六行）、构造（vector/初始化列表）、
/// 链式配置与非法值降级、水平排列/垂直居中/尾项右对齐布局行为、内边距四边生效、序列化
/// 「只写已表态」往返、外观表态（底色跟随主题 surface、分隔线默认不画 / 表态后上屏）与无头绘制冒烟

#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "aurora/environment/build_context.h"
#include "aurora/environment/environment.h"
#include "aurora/layout/layout_engine.h"
#include "aurora/render/painter.h"
#include "aurora/theming/theme.h"
#include "aurora/theming/theme_scope.h"
#include "aurora/widget/button.h"
#include "aurora/widget/spacer.h"
#include "aurora/widget/text.h"
#include "aurora/widget/toolbar.h"
#include "framework/aurora_test.h"
#include "framework/json_access.h"

namespace aurora::test_cases::utest_toolbar {
using aurora::testing::require_field;

namespace {

/// 挂载并按给定上限布局，返回测得尺寸（无头环境：BuildContext + 约束）。
auto laid_out(Widget &w, float max_w, float max_h) -> Size {
    BuildContext const ctx;
    w.mount(ctx);
    const Constraints c{.min = Size{.width = 0.0F, .height = 0.0F}, .max = Size{.width = max_w, .height = max_h}};
    return w.layout(c, ctx);
}

/// @brief 造一个注入指定主题的构建上下文（根级环境，无父指针）。
/// @param t 注入的主题取值。
/// @return holder + ctx；二者须在同一作用域内使用（BuildContext 只供当帧读取）。
auto themed_ctx(const Theme &t) -> std::pair<std::shared_ptr<Environment>, BuildContext> {
    auto env = std::make_shared<Environment>();
    env->set_local(t);
    BuildContext ctx;
    ctx.env = env.get();
    return {std::move(env), ctx};
}

auto bounded(float w, float h) -> Constraints {
    return Constraints{.min = Size{.width = 0.0F, .height = 0.0F}, .max = Size{.width = w, .height = h}};
}

/// 两枚小按钮组成的工具栏：右半区足够取到未被子项覆盖的底色取样点。
auto sample_toolbar() -> ToolBar {
    std::vector<Node> kids;
    kids.emplace_back(Button{"A"});
    kids.emplace_back(Button{"B"});
    return ToolBar{std::move(kids)};
}

auto sample_statusbar() -> StatusBar {
    std::vector<Node> kids;
    kids.emplace_back(Text{"OK"});
    kids.emplace_back(Text{"v1.0"});
    return StatusBar{std::move(kids)};
}

}  // namespace

AURORA_TEST_CASE(toolbar_type_contract) {
    // ToolBar/StatusBar 均为 Container 派生、不可复制。
    static_assert(std::is_base_of_v<aurora::Container, aurora::ToolBar>);
    static_assert(std::is_base_of_v<aurora::Container, aurora::StatusBar>);
    static_assert(!std::is_copy_constructible_v<aurora::ToolBar>);
    static_assert(!std::is_copy_constructible_v<aurora::StatusBar>);

    ToolBar const tb;
    StatusBar const sb;
    AURORA_TEST_CHECK_EQ(std::string{tb.type_name()}, "ToolBar");
    AURORA_TEST_CHECK_EQ(std::string{sb.type_name()}, "StatusBar");

    // 自描述：多子项策略 + 权威表六行按声明序发射。
    const auto td = ToolBar::describe_static();
    AURORA_TEST_CHECK_EQ(std::string{td.name}, "ToolBar");
    AURORA_TEST_CHECK_EQ(std::string{td.children_policy}, "multiple");
    AURORA_TEST_REQUIRE_EQ(td.properties.size(), 6U);
    AURORA_TEST_CHECK_EQ(std::string{td.properties[0].name}, "bar_height");
    AURORA_TEST_CHECK_EQ(std::string{td.properties[1].name}, "gap");
    AURORA_TEST_CHECK_EQ(std::string{td.properties[2].name}, "padding");
    AURORA_TEST_CHECK_EQ(std::string{td.properties[3].name}, "background_color");
    AURORA_TEST_CHECK_EQ(std::string{td.properties[4].name}, "divider_thickness");
    AURORA_TEST_CHECK_EQ(std::string{td.properties[5].name}, "divider_color");

    const auto sd = StatusBar::describe_static();
    AURORA_TEST_CHECK_EQ(std::string{sd.name}, "StatusBar");
    AURORA_TEST_CHECK_EQ(std::string{sd.children_policy}, "multiple");
    AURORA_TEST_REQUIRE_EQ(sd.properties.size(), 6U);
    AURORA_TEST_CHECK_EQ(std::string{sd.properties[0].name}, "bar_height");
    AURORA_TEST_CHECK_EQ(std::string{sd.properties[1].name}, "gap");
    AURORA_TEST_CHECK_EQ(std::string{sd.properties[2].name}, "padding");
    AURORA_TEST_CHECK_EQ(std::string{sd.properties[3].name}, "background_color");
    AURORA_TEST_CHECK_EQ(std::string{sd.properties[4].name}, "divider_thickness");
    AURORA_TEST_CHECK_EQ(std::string{sd.properties[5].name}, "divider_color");

    // 内边距行是四边对象（不是单个横向标量）；两枚色行落活令牌档，期望值由登记表反查得出。
    AURORA_TEST_CHECK_EQ(std::string{td.properties[2].type}, "EdgeInsets");
    AURORA_TEST_CHECK_EQ(std::string{td.properties[2].json_type}, "object");
    AURORA_TEST_CHECK_EQ(std::string{td.properties[3].default_value}, theme_token_expr<&ColorRoles::surface>());
    AURORA_TEST_CHECK_EQ(std::string{td.properties[5].default_value}, theme_token_expr<&ColorRoles::outline_variant>());
}

AURORA_TEST_CASE(toolbar_defaults_and_chained_setters) {
    // 默认值即设计稿口径：工具栏 48 / 8 / 0-12。
    ToolBar tb;
    AURORA_TEST_CHECK_NEAR(tb.bar_height(), 48.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tb.gap(), 8.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tb.padding().left, 12.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tb.padding().top, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tb.padding().right, 12.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tb.padding().bottom, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tb.divider_thickness(), 0.0F, 1e-4F);  // 默认零描边

    // 链式设置生效。
    tb.set_bar_height(56.0F).set_gap(10.0F).set_padding(EdgeInsets{.left = 20.0F, .right = 20.0F});
    AURORA_TEST_CHECK_NEAR(tb.bar_height(), 56.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(tb.padding().left, 20.0F, 1e-4F);
    Json props = Json::object();
    tb.serialize_props(props);
    AURORA_TEST_CHECK_NEAR(require_field<float>(props, "gap"), 10.0F, 1e-4F);
    AURORA_TEST_CHECK_TRUE(props.contains("padding"));

    // 非法值降级：bar_height 非正回到默认 48，gap / divider_thickness 负值钳 0，
    // 内边距四边各自负值钳 0（读件不回读越界值）。
    ToolBar bad;
    bad.set_bar_height(-1.0F).set_gap(-2.0F).set_divider_thickness(-1.0F).set_padding(
        EdgeInsets{.left = -3.0F, .top = -4.0F, .right = -5.0F, .bottom = -6.0F});
    AURORA_TEST_CHECK_NEAR(bad.bar_height(), 48.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(bad.gap(), 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(bad.divider_thickness(), 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(bad.padding().left, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(bad.padding().bottom, 0.0F, 1e-4F);

    // 状态栏默认 34 / 16 / 2-16-10（设计稿的上下不对称内边距）。
    StatusBar sb;
    AURORA_TEST_CHECK_NEAR(sb.bar_height(), 34.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(sb.gap(), 16.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(sb.padding().left, 16.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(sb.padding().top, 2.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(sb.padding().right, 16.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(sb.padding().bottom, 10.0F, 1e-4F);
    sb.set_bar_height(28.0F).set_padding(EdgeInsets{.left = 24.0F, .right = 24.0F});
    AURORA_TEST_CHECK_NEAR(sb.bar_height(), 28.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(sb.padding().left, 24.0F, 1e-4F);
    sb.set_bar_height(-5.0F);
    AURORA_TEST_CHECK_NEAR(sb.bar_height(), 34.0F, 1e-4F);
}

AURORA_TEST_CASE(toolbar_layout_orders_and_centers_children) {
    std::vector<Node> kids;
    kids.emplace_back(Button{"A"});
    kids.emplace_back(Button{"B"});
    ToolBar tb{std::move(kids)};

    const Size s = laid_out(tb, 640.0F, 480.0F);
    AURORA_TEST_CHECK_NEAR(s.width, 640.0F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(s.height, 48.0F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(s.height, tb.bar_height(), 1e-3F);

    const auto &nodes = tb.child_nodes();
    AURORA_TEST_REQUIRE_EQ(nodes.size(), 2U);
    const Rect b0 = nodes[0].bounds();
    const Rect b1 = nodes[1].bounds();

    // 第一项从 padding.left(12) 起；第二项 = 第一项宽 + gap(8)。
    AURORA_TEST_CHECK_NEAR(b0.origin.x, 12.0F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(b1.origin.x, 12.0F + b0.size.width + 8.0F, 1e-3F);

    // 默认上下内边距为 0 ⇒ 在整条 48 栏内垂直居中。
    AURORA_TEST_CHECK_NEAR(b0.origin.y, (48.0F - b0.size.height) * 0.5F, 1e-3F);
    AURORA_TEST_CHECK_TRUE(b0.origin.y > 0.0F);
}

AURORA_TEST_CASE(toolbar_spacer_keeps_tail_group_visible) {
    // 回归：旧实现按无界宽测量子项，`Spacer` 取到无穷宽，右端分组被整段推出可视区。
    std::vector<Node> kids;
    kids.emplace_back(Button{"L"});
    kids.emplace_back(Spacer{});
    kids.emplace_back(Button{"R"});
    ToolBar tb{std::move(kids)};

    laid_out(tb, 640.0F, 480.0F);
    const auto &nodes = tb.child_nodes();
    AURORA_TEST_REQUIRE_EQ(nodes.size(), 3U);
    const Rect left = nodes[0].bounds();
    const Rect right = nodes[2].bounds();
    AURORA_TEST_CHECK_NEAR(left.origin.x, 12.0F, 1e-3F);
    // 右项贴住右内边距（padding.right 默认 12），且确实落在栏内。
    AURORA_TEST_CHECK_NEAR(right.origin.x + right.size.width, 640.0F - 12.0F, 1e-3F);
    AURORA_TEST_CHECK_TRUE(right.origin.x > left.origin.x + left.size.width);
    AURORA_TEST_CHECK_TRUE(nodes[1].bounds().size.width > 0.0F);  // Spacer 分到了剩余宽度
}

AURORA_TEST_CASE(statusbar_spacer_pushes_tail_to_right_edge) {
    std::vector<Node> kids;
    kids.emplace_back(Text{"status"});
    kids.emplace_back(Spacer{});
    kids.emplace_back(Text{"summary"});
    kids.emplace_back(Text{"UTF-8"});
    StatusBar sb{std::move(kids)};

    laid_out(sb, 800.0F, 480.0F);
    const auto &nodes = sb.child_nodes();
    AURORA_TEST_REQUIRE_EQ(nodes.size(), 4U);
    const Rect tail = nodes.back().bounds();
    // 右项贴住右内边距（StatusBar 默认 padding.right = 16），且确实落在栏内。
    AURORA_TEST_CHECK_NEAR(tail.origin.x + tail.size.width, 800.0F - 16.0F, 1e-3F);
    AURORA_TEST_CHECK_TRUE(nodes[1].bounds().size.width > 0.0F);
}

AURORA_TEST_CASE(toolbar_padding_writer_moves_first_child) {
    std::vector<Node> kids;
    kids.emplace_back(Button{"A"});
    ToolBar tb{std::move(kids)};
    tb.set_padding(EdgeInsets{.left = 20.0F, .top = 4.0F, .right = 20.0F, .bottom = 4.0F});

    laid_out(tb, 640.0F, 480.0F);
    const auto &nodes = tb.child_nodes();
    AURORA_TEST_REQUIRE_EQ(nodes.size(), 1U);
    AURORA_TEST_CHECK_NEAR(nodes[0].bounds().origin.x, 20.0F, 1e-3F);
    // 上下各 4 ⇒ 内容带 40，子项在带内居中：y = 4 + (40 - h)/2。
    AURORA_TEST_CHECK_NEAR(nodes[0].bounds().origin.y, 4.0F + ((40.0F - nodes[0].bounds().size.height) * 0.5F), 1e-3F);
}

AURORA_TEST_CASE(toolbar_gap_zero_joins_children) {
    std::vector<Node> kids;
    kids.emplace_back(Button{"A"});
    kids.emplace_back(Button{"B"});
    ToolBar tb{std::move(kids)};
    tb.set_gap(0.0F);

    laid_out(tb, 640.0F, 480.0F);
    const auto &nodes = tb.child_nodes();
    AURORA_TEST_REQUIRE_EQ(nodes.size(), 2U);
    // gap=0 时第二项紧贴第一项（仅隔 padding 起点）。
    AURORA_TEST_CHECK_NEAR(nodes[1].bounds().origin.x, nodes[0].bounds().origin.x + nodes[0].bounds().size.width,
                           1e-3F);
}

AURORA_TEST_CASE(toolbar_constructors_and_empty_bar) {
    // 初始化列表构造。
    ToolBar const listed{Node{Button{"A"}}, Node{Button{"B"}}};
    AURORA_TEST_CHECK_EQ(listed.child_nodes().size(), 2U);

    // 默认构造无子项；空栏布局仍返回整栏尺寸。
    ToolBar empty;
    AURORA_TEST_CHECK_EQ(empty.child_nodes().size(), 0U);
    const Size s = laid_out(empty, 640.0F, 480.0F);
    AURORA_TEST_CHECK_NEAR(s.width, 640.0F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(s.height, 48.0F, 1e-3F);

    // StatusBar 同构：vector 构造 + 尾项语义由布局用例覆盖。
    std::vector<Node> texts;
    texts.emplace_back(Text{"Ready"});
    texts.emplace_back(Text{"Ln 1"});
    StatusBar const sb{std::move(texts)};
    AURORA_TEST_CHECK_EQ(sb.child_nodes().size(), 2U);
}

AURORA_TEST_CASE(toolbar_json_roundtrip) {
    // 默认态：六行皆未表态 ⇒ 不落任何本控件键（「跟随主题」的意图不外泄成具体值）。
    ToolBar fresh;
    Json fprops = Json::object();
    fresh.serialize_props(fprops);
    AURORA_TEST_CHECK_TRUE(!fprops.contains("bar_height"));
    AURORA_TEST_CHECK_TRUE(!fprops.contains("padding"));
    AURORA_TEST_CHECK_TRUE(!fprops.contains("background_color"));
    AURORA_TEST_CHECK_TRUE(!fprops.contains("divider_thickness"));
    AURORA_TEST_CHECK_TRUE(!fprops.contains("divider_color"));

    ToolBar src;
    src.set_bar_height(52.0F).set_gap(8.0F).set_padding(
        EdgeInsets{.left = 10.0F, .top = 2.0F, .right = 10.0F, .bottom = 2.0F});
    Json props = Json::object();
    src.serialize_props(props);
    AURORA_TEST_CHECK_NEAR(require_field<float>(props, "bar_height"), 52.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(require_field<float>(props, "gap"), 8.0F, 1e-4F);

    ToolBar dst;
    dst.deserialize_props(props);
    AURORA_TEST_CHECK_NEAR(dst.bar_height(), 52.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(dst.padding().left, 10.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(dst.padding().top, 2.0F, 1e-4F);

    // 撤表态：退回回落点，序列化不再写该键。
    dst.clear(ToolBarProps::padding_row());
    AURORA_TEST_CHECK_NEAR(dst.padding().left, 12.0F, 1e-4F);
    Json dprops = Json::object();
    dst.serialize_props(dprops);
    AURORA_TEST_CHECK_TRUE(!dprops.contains("padding"));

    StatusBar ssrc;
    ssrc.set_bar_height(30.0F).set_divider_thickness(1.0F);
    Json sprops = Json::object();
    ssrc.serialize_props(sprops);
    AURORA_TEST_CHECK_NEAR(require_field<float>(sprops, "bar_height"), 30.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(require_field<float>(sprops, "divider_thickness"), 1.0F, 1e-4F);
    AURORA_TEST_CHECK_TRUE(!sprops.contains("gap"));

    StatusBar sdst;
    sdst.deserialize_props(sprops);
    AURORA_TEST_CHECK_NEAR(sdst.bar_height(), 30.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(sdst.divider_thickness(), 1.0F, 1e-4F);
}

AURORA_TEST_CASE(statusbar_layout_tail_right_aligned) {
    std::vector<Node> kids;
    kids.emplace_back(Text{"Ready"});
    kids.emplace_back(Text{"UTF-8"});
    kids.emplace_back(Text{"Ln 1, Col 1"});
    StatusBar sb{std::move(kids)};

    const Size s = laid_out(sb, 640.0F, 480.0F);
    AURORA_TEST_CHECK_NEAR(s.width, 640.0F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(s.height, 34.0F, 1e-3F);

    const auto &nodes = sb.child_nodes();
    AURORA_TEST_REQUIRE_EQ(nodes.size(), 3U);
    const Rect b0 = nodes[0].bounds();
    const Rect b1 = nodes[1].bounds();
    const Rect b2 = nodes[2].bounds();
    const float band = 34.0F - (2.0F + 10.0F);  // 上下内边距各 2 / 10

    // 前两项自 padding.left(16) 起左排，尾项右对齐到 640-16。
    AURORA_TEST_CHECK_NEAR(b0.origin.x, 16.0F, 1e-3F);
    AURORA_TEST_CHECK_TRUE(b1.origin.x > b0.origin.x);
    const float tail_right = b2.origin.x + b2.size.width;
    AURORA_TEST_CHECK_NEAR(tail_right, 624.0F, 1e-3F);
    AURORA_TEST_CHECK_TRUE(b2.origin.x > b1.origin.x);

    // 垂直方向在内容带内居中：y = 2 + (22 - 子高)/2（不是整栏居中）。
    AURORA_TEST_CHECK_NEAR(b0.origin.y, 2.0F + ((band - b0.size.height) * 0.5F), 1e-3F);
}

AURORA_TEST_CASE(statusbar_single_child_left_aligned) {
    std::vector<Node> kids;
    kids.emplace_back(Text{"Only"});
    StatusBar sb{std::move(kids)};

    laid_out(sb, 640.0F, 480.0F);
    const auto &nodes = sb.child_nodes();
    AURORA_TEST_REQUIRE_EQ(nodes.size(), 1U);
    // 单子项不右对齐：从 padding 起左排。
    AURORA_TEST_CHECK_NEAR(nodes[0].bounds().origin.x, 16.0F, 1e-3F);
    AURORA_TEST_CHECK_TRUE(nodes[0].bounds().origin.x + nodes[0].bounds().size.width < 624.0F);
    // 内容带内居中（2 + (22 - h)/2），与不表态时同源。
    AURORA_TEST_CHECK_NEAR(nodes[0].bounds().origin.y, 2.0F + ((22.0F - nodes[0].bounds().size.height) * 0.5F), 1e-3F);
}

AURORA_TEST_CASE(statusbar_padding_writer_restores_symmetric_centering) {
    // 对称内边距是「可表达」的另一半判据：表态四边相等后，垂直居中回到整栏几何。
    std::vector<Node> kids;
    kids.emplace_back(Text{"Only"});
    StatusBar sb{std::move(kids)};
    sb.set_padding(EdgeInsets{});  // 四边全 0

    laid_out(sb, 640.0F, 480.0F);
    const auto &nodes = sb.child_nodes();
    AURORA_TEST_REQUIRE_EQ(nodes.size(), 1U);
    AURORA_TEST_CHECK_NEAR(nodes[0].bounds().origin.x, 0.0F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(nodes[0].bounds().origin.y, (34.0F - nodes[0].bounds().size.height) * 0.5F, 1e-3F);
}

AURORA_TEST_CASE(toolbar_statusbar_paint_smoke) {
    std::vector<Node> tkids;
    tkids.emplace_back(Button{"Run"});
    ToolBar tb{std::move(tkids)};

    std::vector<Node> skids;
    skids.emplace_back(Text{"OK"});
    skids.emplace_back(Text{"v1.0"});
    StatusBar sb{std::move(skids)};

    laid_out(tb, 320.0F, 240.0F);
    laid_out(sb, 320.0F, 240.0F);

    Painter p;
    p.begin(320, 240);
    BuildContext const ctx;
    tb.paint(p, Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 320.0F, .height = 48.0F}}, ctx);
    sb.paint(p, Rect{.origin = Point{.x = 0.0F, .y = 206.0F}, .size = Size{.width = 320.0F, .height = 34.0F}}, ctx);
    AURORA_TEST_CHECK_EQ(p.width(), 320);
    AURORA_TEST_CHECK_EQ(p.height(), 240);
}

AURORA_TEST_CASE(toolbar_appearance_follows_theme_and_dividers) {
    // 外观表态的判据：底色按当前作用域的 `roles.surface` 上屏（明暗两档互不相等，判的是「读了主题」
    // 而不是「恰好写白」），默认零描边（末 / 首行与底色同值）；显式厚度大于 0 时那条边线才上屏。
    // 每档各用一枚新控件：显示列表缓存只认盒与光栅世代，同一实例二绘会回放上一档的命令。
    const auto [env_l, light] = themed_ctx(Theme::light());
    const auto [env_d, dark] = themed_ctx(Theme::dark());

    constexpr Rect tbox{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 320.0F, .height = 48.0F}};
    constexpr Rect sbox{.origin = Point{.x = 0.0F, .y = 206.0F}, .size = Size{.width = 320.0F, .height = 34.0F}};

    // 工具栏：取右半区（两枚小按钮都排不满 320）避开子项落墨。
    ToolBar light_toolbar = sample_toolbar();
    light_toolbar.mount(light);
    LayoutEngine::layout(light_toolbar, bounded(320.0F, 240.0F), light);
    Painter lp;
    lp.begin(320, 240);
    light_toolbar.paint(lp, tbox, light);
    ToolBar dark_toolbar = sample_toolbar();
    dark_toolbar.mount(dark);
    LayoutEngine::layout(dark_toolbar, bounded(320.0F, 240.0F), dark);
    Painter dp;
    dp.begin(320, 240);
    dark_toolbar.paint(dp, tbox, dark);

    const Color light_bar = lp.get_pixel(300, 24);
    const Color dark_bar = dp.get_pixel(300, 24);
    AURORA_TEST_CHECK(light_bar == inherit_theme(light).roles.surface);
    AURORA_TEST_CHECK(dark_bar == inherit_theme(dark).roles.surface);
    AURORA_TEST_CHECK(light_bar != dark_bar);
    // 默认零描边：底边一行（48 高栏的第 47 行）与底色同值。
    AURORA_TEST_CHECK(lp.get_pixel(300, 47) == light_bar);

    // 表态厚度 1dp：底边一行改画 `roles.outline_variant`，内区底色不变。
    ToolBar lined_toolbar = sample_toolbar();
    lined_toolbar.set_divider_thickness(1.0F);
    lined_toolbar.mount(light);
    LayoutEngine::layout(lined_toolbar, bounded(320.0F, 240.0F), light);
    Painter lq;
    lq.begin(320, 240);
    lined_toolbar.paint(lq, tbox, light);
    AURORA_TEST_CHECK(lq.get_pixel(300, 47) == inherit_theme(light).roles.outline_variant);
    AURORA_TEST_CHECK(lq.get_pixel(300, 24) == light_bar);

    // 状态栏：顶边同理（默认与底色同值，表态后为分隔线色）。
    StatusBar light_status = sample_statusbar();
    light_status.mount(light);
    LayoutEngine::layout(light_status, bounded(320.0F, 240.0F), light);
    Painter lr;
    lr.begin(320, 240);
    light_status.paint(lr, sbox, light);
    AURORA_TEST_CHECK(lr.get_pixel(200, 206) == inherit_theme(light).roles.surface);

    StatusBar lined_status = sample_statusbar();
    lined_status.set_divider_thickness(1.0F);
    lined_status.mount(light);
    LayoutEngine::layout(lined_status, bounded(320.0F, 240.0F), light);
    Painter ls;
    ls.begin(320, 240);
    lined_status.paint(ls, sbox, light);
    AURORA_TEST_CHECK(ls.get_pixel(200, 206) == inherit_theme(light).roles.outline_variant);
    AURORA_TEST_CHECK(ls.get_pixel(200, 230) == inherit_theme(light).roles.surface);
}

}  // namespace aurora::test_cases::utest_toolbar
