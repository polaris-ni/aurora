/// 测试类型: unit
/// 目标单元: include/aurora/layout/flex_layouter.h
/// 测试说明: 覆盖 Flex 布局算法的 Flutter 语义——Row/Column 主轴排布、RowReverse 镜像、
/// flex 权重瓜分剩余空间、gap 插入与分配扣除、MainAxisSize::Max 下的主轴对齐
/// （Center/End/SpaceBetween/SpaceAround/SpaceEvenly）、交叉轴对齐（Start/Center/End/Stretch/Baseline
/// 含无基线子项的合成基线、全无基线退化为 End、Column 回退 Start、RTL 正交性、父约束夹取）
/// 与子项约束的供给性质打标（非加权子项主轴 loose、flex 槽位不 loose、嵌套容器交叉轴继承）、
/// 中间量缓冲复用的等价性与收益（重复布局逐位稳定、测量内嵌套布局不污染外层缓冲、
/// 层容量跨调用保留），以及反向与 RTL 叠加、主轴无限时 flex 子项回退测量、负 gap 钳 0、
/// 畸形约束（min > max）稳定夹取

#include <optional>
#include <vector>

#include "aurora/layout/detail/flex_scratch_probe.h"  // 内部头：测试 TU 以 src/ 为附加包含根
#include "aurora/layout/flex_layouter.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_flex_layouter {

namespace {

/// 测量上下文：返回期望尺寸并夹入约束（模拟真实 widget 的 constrain 行为）。
struct FixedCtx : aurora::LayoutCtxBase {
    float w = 0.0F;
    float h = 0.0F;
};

auto fixed_measure(void *ctx, const Constraints &c) -> Size {
    const auto *self = static_cast<FixedCtx *>(ctx);
    return c.constrain(Size{.width = self->w, .height = self->h});
}

/// 独立上下文的固定项（同用例多个子项时每项一个 ctx）。
auto fixed_item2(float w, float h, FixedCtx &ctx) -> FlexItem {
    ctx.w = w;
    ctx.h = h;
    return FlexItem::make(0.0F, &ctx, &fixed_measure);
}

auto flex_item(float weight, float w, float h, FixedCtx &ctx) -> FlexItem {
    ctx.w = w;
    ctx.h = h;
    return FlexItem::make(weight, &ctx, &fixed_measure);
}

auto parent_constraints(float max_w = 300.0F, float max_h = 100.0F) -> Constraints {
    return Constraints{.min = Size{.width = 0.0F, .height = 0.0F}, .max = Size{.width = max_w, .height = max_h}};
}

/// 带基线通道的测量上下文：`baseline` 为「布局盒顶 → 首行基线」距离；< 0 表示无基线（nullopt）。
struct BaselineCtx : aurora::LayoutCtxBase {
    float w = 0.0F;
    float h = 0.0F;
    float baseline = -1.0F;
};

auto baseline_measure(void *ctx, const Constraints &c) -> Size {
    const auto *self = static_cast<BaselineCtx *>(ctx);
    return c.constrain(Size{.width = self->w, .height = self->h});
}

auto baseline_of(void *ctx, Size /*measured*/) -> std::optional<float> {
    const auto *self = static_cast<BaselineCtx *>(ctx);
    if (self->baseline < 0.0F) {
        return std::nullopt;
    }
    return self->baseline;
}

/// 带基线通道的子项（baseline < 0 = 无基线，走 CSS 式合成基线 = 交叉轴底边）。
auto baseline_item(float w, float h, float baseline, BaselineCtx &ctx) -> FlexItem {
    ctx.w = w;
    ctx.h = h;
    ctx.baseline = baseline;
    return FlexItem::make(0.0F, &ctx, &baseline_measure, &baseline_of, &ctx);
}

}  // namespace

AURORA_TEST_CASE(row_start_places_fixed_children_left_to_right) {
    FixedCtx a;
    FixedCtx b;
    const auto layout = FlexLayouter::layout(Flex{}, parent_constraints(),
                                             {fixed_item2(30.0F, 10.0F, a), fixed_item2(30.0F, 10.0F, b)});

    AURORA_TEST_CHECK_NEAR(layout.size.width, 60.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.size.height, 10.0F, 1e-4F);
    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.y, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 30.0F, 1e-4F);
}

AURORA_TEST_CASE(column_uses_vertical_main_axis) {
    FixedCtx a;
    FixedCtx b;
    Flex cfg;
    cfg.direction = FlexDirection::Column;
    const auto layout =
        FlexLayouter::layout(cfg, parent_constraints(), {fixed_item2(30.0F, 10.0F, a), fixed_item2(30.0F, 10.0F, b)});

    AURORA_TEST_CHECK_NEAR(layout.size.width, 30.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.size.height, 20.0F, 1e-4F);
    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.y, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.y, 10.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 0.0F, 1e-4F);
}

AURORA_TEST_CASE(row_reverse_mirrors_positions_within_content_width) {
    FixedCtx a;
    FixedCtx b;
    Flex cfg;
    cfg.direction = FlexDirection::RowReverse;
    const auto layout =
        FlexLayouter::layout(cfg, parent_constraints(), {fixed_item2(30.0F, 10.0F, a), fixed_item2(30.0F, 10.0F, b)});

    // MainAxisSize::Min：容器主轴=内容 60，镜像发生在 60 宽内 → 首项贴右端。
    AURORA_TEST_CHECK_NEAR(layout.size.width, 60.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.x, 30.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 0.0F, 1e-4F);
}

AURORA_TEST_CASE(flex_weights_split_free_space_proportionally) {
    FixedCtx fix;
    FixedCtx w1;
    FixedCtx w3;
    // 剩余 300-30=270 按权重 1:3 瓜分 → 67.5 / 202.5；容器主轴撑满分配后的 300。
    // flex 项期望宽给大值，被 max=分配额 的约束夹到 67.5/202.5。
    const auto layout = FlexLayouter::layout(
        Flex{}, parent_constraints(),
        {flex_item(1.0F, 1e9F, 10.0F, w1), fixed_item2(30.0F, 10.0F, fix), flex_item(3.0F, 1e9F, 10.0F, w3)});
    AURORA_TEST_CHECK_NEAR(layout.size.width, 300.0F, 1e-4F);
    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 3U);
    AURORA_TEST_CHECK_NEAR(layout.children[0].size.width, 67.5F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].size.width, 30.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 67.5F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(layout.children[2].size.width, 202.5F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(layout.children[2].origin.x, 97.5F, 1e-3F);
}

AURORA_TEST_CASE(gap_inserts_between_children_and_counts_into_size) {
    FixedCtx a;
    FixedCtx b;
    Flex cfg;
    cfg.gap = 10.0F;
    const auto layout =
        FlexLayouter::layout(cfg, parent_constraints(), {fixed_item2(30.0F, 10.0F, a), fixed_item2(30.0F, 10.0F, b)});

    // 相邻间距 10 计入容器主轴：60+10=70；首个子项前不加 gap。
    AURORA_TEST_CHECK_NEAR(layout.size.width, 70.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 40.0F, 1e-4F);
}

AURORA_TEST_CASE(flex_split_deducts_gap_before_allocating) {
    FixedCtx fix;
    FixedCtx w1;
    Flex cfg;
    cfg.gap = 10.0F;
    // 剩余 300-30-10=260 全归 flex 项（期望宽大值被夹到分配额）；固定项在前，flex 项 x = 30+10=40。
    const auto layout = FlexLayouter::layout(cfg, parent_constraints(),
                                             {fixed_item2(30.0F, 10.0F, fix), flex_item(1.0F, 1e9F, 10.0F, w1)});
    AURORA_TEST_CHECK_NEAR(layout.children[0].size.width, 30.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].size.width, 260.0F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 40.0F, 1e-4F);
}

AURORA_TEST_CASE(main_axis_max_enables_alignment_free_space) {
    FixedCtx a;
    Flex cfg;
    cfg.main_axis_size = MainAxisSize::Max;
    cfg.main_axis = MainAxisAlignment::Center;
    const auto layout = FlexLayouter::layout(cfg, parent_constraints(), {fixed_item2(30.0F, 10.0F, a)});

    // 容器撑满 300，Center：x = (300-30)/2 = 135。
    AURORA_TEST_CHECK_NEAR(layout.size.width, 300.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.x, 135.0F, 1e-4F);
}

AURORA_TEST_CASE(space_between_pins_first_and_last) {
    FixedCtx a;
    FixedCtx b;
    Flex cfg;
    cfg.main_axis_size = MainAxisSize::Max;
    cfg.main_axis = MainAxisAlignment::SpaceBetween;
    const auto layout =
        FlexLayouter::layout(cfg, parent_constraints(), {fixed_item2(30.0F, 10.0F, a), fixed_item2(30.0F, 10.0F, b)});

    // free=240 全给间隔：x=0 与 x=30+240=270。
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 270.0F, 1e-4F);
}

AURORA_TEST_CASE(space_around_and_evenly_distribute_free_space) {
    FixedCtx a;
    FixedCtx b;
    Flex cfg_around;
    cfg_around.main_axis_size = MainAxisSize::Max;
    cfg_around.main_axis = MainAxisAlignment::SpaceAround;
    const auto around = FlexLayouter::layout(cfg_around, parent_constraints(),
                                             {fixed_item2(30.0F, 10.0F, a), fixed_item2(30.0F, 10.0F, b)});

    // SpaceAround（free=240，n=2）：leading=free/(2n)=60、between=free/n=120 → x=60 / 210。
    AURORA_TEST_CHECK_NEAR(around.children[0].origin.x, 60.0F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(around.children[1].origin.x, 210.0F, 1e-3F);

    Flex cfg_evenly;
    cfg_evenly.main_axis_size = MainAxisSize::Max;
    cfg_evenly.main_axis = MainAxisAlignment::SpaceEvenly;
    const auto evenly = FlexLayouter::layout(cfg_evenly, parent_constraints(),
                                             {fixed_item2(30.0F, 10.0F, a), fixed_item2(30.0F, 10.0F, b)});

    // SpaceEvenly：n+1=3 段均分 240/3=80 → x=80 / 190。
    AURORA_TEST_CHECK_NEAR(evenly.children[0].origin.x, 80.0F, 1e-3F);
    AURORA_TEST_CHECK_NEAR(evenly.children[1].origin.x, 190.0F, 1e-3F);
}

AURORA_TEST_CASE(cross_axis_center_end_stretch_align_within_container_cross) {
    FixedCtx small;
    FixedCtx tall;
    Flex center_cfg;
    center_cfg.cross_axis = CrossAxisAlignment::Center;
    const auto centered = FlexLayouter::layout(center_cfg, parent_constraints(),
                                               {fixed_item2(10.0F, 5.0F, small), fixed_item2(30.0F, 10.0F, tall)});

    // 容器交叉轴 = max(5,10)=10；Center：y=(10-5)/2=2.5 与 0。
    AURORA_TEST_CHECK_NEAR(centered.size.height, 10.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(centered.children[0].origin.y, 2.5F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(centered.children[1].origin.y, 0.0F, 1e-4F);

    Flex end_cfg;
    end_cfg.cross_axis = CrossAxisAlignment::End;
    const auto ended = FlexLayouter::layout(end_cfg, parent_constraints(),
                                            {fixed_item2(10.0F, 5.0F, small), fixed_item2(30.0F, 10.0F, tall)});
    AURORA_TEST_CHECK_NEAR(ended.children[0].origin.y, 5.0F, 1e-4F);

    Flex stretch_cfg;
    stretch_cfg.cross_axis = CrossAxisAlignment::Stretch;
    const auto stretched = FlexLayouter::layout(stretch_cfg, parent_constraints(),
                                                {fixed_item2(10.0F, 5.0F, small), fixed_item2(30.0F, 10.0F, tall)});
    // Stretch：短项高度拉伸到容器交叉轴 10，宽度不变。
    AURORA_TEST_CHECK_NEAR(stretched.children[0].size.height, 10.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(stretched.children[0].size.width, 10.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(stretched.children[0].origin.y, 0.0F, 1e-4F);
}

AURORA_TEST_CASE(empty_items_yield_zero_size_and_no_children) {
    const auto layout = FlexLayouter::layout(Flex{}, parent_constraints(), {});

    AURORA_TEST_CHECK_TRUE(layout.children.empty());
    AURORA_TEST_CHECK_NEAR(layout.size.width, 0.0F, 0.0F);
    AURORA_TEST_CHECK_NEAR(layout.size.height, 0.0F, 0.0F);
}

AURORA_TEST_CASE(container_size_clamps_into_parent_min) {
    FixedCtx a;
    // 内容 30x10，但父 min 100x50：Min 语义下容器主轴/交叉轴都夹入父 min。
    const auto layout = FlexLayouter::layout(
        Flex{},
        Constraints{.min = Size{.width = 100.0F, .height = 50.0F}, .max = Size{.width = 300.0F, .height = 100.0F}},
        {fixed_item2(30.0F, 10.0F, a)});

    AURORA_TEST_CHECK_NEAR(layout.size.width, 100.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.size.height, 50.0F, 1e-4F);
}

AURORA_TEST_CASE(row_rtl_mirrors_child_order_and_start_end) {
    // 布局镜像：Row(rtl) 的 Start 排布镜像后首项贴右缘（视觉顺序翻转）。
    // LTR：a@0, b@30（容器 60）；RTL：a@30, b@0。
    FixedCtx a;
    FixedCtx b;
    Flex cfg;
    cfg.rtl = true;
    const auto layout =
        FlexLayouter::layout(cfg, parent_constraints(), {fixed_item2(30.0F, 10.0F, a), fixed_item2(30.0F, 10.0F, b)});
    AURORA_TEST_CHECK_NEAR(layout.size.width, 60.0F, 1e-4F);
    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.x, 30.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 0.0F, 1e-4F);
    // 子项尺寸不受镜像影响。
    AURORA_TEST_CHECK_NEAR(layout.children[0].size.width, 30.0F, 1e-4F);

    // Max 容器 + End 对齐：LTR 末项贴右缘（x=270），RTL 镜像后贴左缘（x=0）——End 语义对调。
    FixedCtx c;
    Flex cfg2;
    cfg2.main_axis_size = MainAxisSize::Max;
    cfg2.main_axis = MainAxisAlignment::End;
    cfg2.rtl = true;
    const auto layout2 = FlexLayouter::layout(cfg2, parent_constraints(), {fixed_item2(30.0F, 10.0F, c)});
    AURORA_TEST_CHECK_NEAR(layout2.size.width, 300.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout2.children[0].origin.x, 0.0F, 1e-4F);
}

AURORA_TEST_CASE(column_rtl_mirrors_cross_axis_start_end) {
    // 布局镜像：Column(rtl) 交叉轴（水平）Start 对齐镜像为视觉上的右缘对齐。
    // 窄项(30) + 宽项(100)：容器交叉宽 100；LTR Start 窄项 x=0，RTL 镜像后 x=70。
    FixedCtx a;
    FixedCtx b;
    Flex cfg;
    cfg.direction = FlexDirection::Column;
    cfg.rtl = true;
    const auto layout =
        FlexLayouter::layout(cfg, parent_constraints(), {fixed_item2(30.0F, 10.0F, a), fixed_item2(100.0F, 10.0F, b)});
    AURORA_TEST_CHECK_NEAR(layout.size.width, 100.0F, 1e-4F);
    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.x, 70.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 0.0F, 1e-4F);
    // 纵向排布顺序不变（主轴不受镜像影响）。
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.y, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.y, 10.0F, 1e-4F);
}

AURORA_TEST_CASE(baseline_aligns_mixed_sizes_on_common_line) {
    // 大字号（h=30, b=24）与小字号（h=20, b=15）：容器交叉轴 = max_above(24) + max_below(max(6,5)=6) = 30；
    // 小字号整体下移 24-15=9，两者首行基线同处 y=24。
    BaselineCtx small;
    BaselineCtx large;
    Flex cfg;
    cfg.cross_axis = CrossAxisAlignment::Baseline;
    const auto layout =
        FlexLayouter::layout(cfg, parent_constraints(),
                             {baseline_item(30.0F, 20.0F, 15.0F, small), baseline_item(30.0F, 30.0F, 24.0F, large)});

    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(layout.size.height, 30.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.y, 9.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.y, 0.0F, 1e-4F);
    // 基线共线：各自 y + 自身 baseline 相等（基线对齐的定义式断言）。
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.y + 15.0F, layout.children[1].origin.y + 24.0F, 1e-4F);
    // 主轴排布不受交叉轴对齐影响。
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 30.0F, 1e-4F);
    // 子项尺寸不被拉伸（Baseline 不是 Stretch）。
    AURORA_TEST_CHECK_NEAR(layout.children[0].size.height, 20.0F, 1e-4F);
}

AURORA_TEST_CASE(baseline_synthesizes_bottom_edge_for_items_without_baseline) {
    // 无基线子项（图标类）按 CSS 式合成基线 = 自身交叉轴底边：h=40 的项 b=40；
    // max_above = max(15, 40) = 40、max_below = max(5, 0) = 5 ⇒ 容器交叉轴 45。
    BaselineCtx text;
    BaselineCtx icon;
    Flex cfg;
    cfg.cross_axis = CrossAxisAlignment::Baseline;
    const auto layout =
        FlexLayouter::layout(cfg, parent_constraints(),
                             {baseline_item(30.0F, 20.0F, 15.0F, text), baseline_item(20.0F, 40.0F, -1.0F, icon)});

    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(layout.size.height, 45.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.y, 25.0F, 1e-4F);  // 40 - 15
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.y, 0.0F, 1e-4F);  // 40 - 40：合成基线贴容器底
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.y + 40.0F, 40.0F, 1e-4F);
}

AURORA_TEST_CASE(all_items_without_baseline_degrade_to_end_alignment) {
    // 全部子项无基线 ⇒ max_above = max(cross_size)、max_below = 0 ⇒ cross_pos = 容器交叉轴 - 自身交叉尺寸，
    // 与 End 语义逐位一致（宽容降级，不报错、不崩溃）。
    BaselineCtx a;
    BaselineCtx b;
    Flex baseline_cfg;
    baseline_cfg.cross_axis = CrossAxisAlignment::Baseline;
    const auto degraded =
        FlexLayouter::layout(baseline_cfg, parent_constraints(),
                             {baseline_item(10.0F, 5.0F, -1.0F, a), baseline_item(30.0F, 10.0F, -1.0F, b)});

    FixedCtx ca;
    FixedCtx cb;
    Flex end_cfg;
    end_cfg.cross_axis = CrossAxisAlignment::End;
    const auto ended = FlexLayouter::layout(end_cfg, parent_constraints(),
                                            {fixed_item2(10.0F, 5.0F, ca), fixed_item2(30.0F, 10.0F, cb)});

    AURORA_TEST_REQUIRE_EQ(degraded.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(degraded.size.height, ended.size.height, 1e-4F);
    AURORA_TEST_CHECK_NEAR(degraded.children[0].origin.y, ended.children[0].origin.y, 1e-4F);
    AURORA_TEST_CHECK_NEAR(degraded.children[1].origin.y, ended.children[1].origin.y, 1e-4F);
}

AURORA_TEST_CASE(baseline_on_column_falls_back_to_start) {
    // Column 的交叉轴是水平的：基线无意义 ⇒ 按 Start（x=0），且容器交叉轴仍取最大宽。
    BaselineCtx a;
    BaselineCtx b;
    Flex cfg;
    cfg.direction = FlexDirection::Column;
    cfg.cross_axis = CrossAxisAlignment::Baseline;
    const auto layout = FlexLayouter::layout(
        cfg, parent_constraints(), {baseline_item(30.0F, 10.0F, 8.0F, a), baseline_item(60.0F, 10.0F, 8.0F, b)});

    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(layout.size.width, 60.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.y, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.y, 10.0F, 1e-4F);
}

AURORA_TEST_CASE(baseline_ignores_rtl_mirror_on_vertical_axis) {
    // 基线与 RTL 正交：镜像只改主轴 x，交叉轴基线定位逐位不变。
    BaselineCtx small;
    BaselineCtx large;
    Flex cfg;
    cfg.cross_axis = CrossAxisAlignment::Baseline;
    cfg.rtl = true;
    const auto layout =
        FlexLayouter::layout(cfg, parent_constraints(),
                             {baseline_item(30.0F, 20.0F, 15.0F, small), baseline_item(30.0F, 30.0F, 24.0F, large)});

    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(layout.size.height, 30.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.y, 9.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.y, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.x, 30.0F, 1e-4F);  // 已镜像
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.x, 0.0F, 1e-4F);
}

AURORA_TEST_CASE(baseline_clamps_out_of_range_baseline_into_item_box) {
    // 越界基线（远大于盒高）夹取到 [0, cross_size]：999 → 60 ⇒ 等价于「底边合成基线」，
    // cross_pos = 60 - 60 = 0（若不夹取将得到负位移，把子项顶出容器上沿）。
    BaselineCtx odd;
    Flex cfg;
    cfg.cross_axis = CrossAxisAlignment::Baseline;
    const auto layout =
        FlexLayouter::layout(cfg, parent_constraints(300.0F, 100.0F), {baseline_item(30.0F, 60.0F, 999.0F, odd)});

    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 1U);
    AURORA_TEST_CHECK_NEAR(layout.size.height, 60.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.y, 0.0F, 1e-4F);
}

AURORA_TEST_CASE(baseline_container_cross_clamps_into_parent_constraint) {
    // 基线在盒底（above=70/below=0）与基线在盒顶（above=0/below=70）混排时，
    // max_above + max_below = 140，可超过父交叉轴约束 70 ⇒ 容器夹到父 max；
    // 子项位移仍非负（此项越界属父约束给定的退化空间，不做额外裁剪）。
    BaselineCtx bottom_heavy;
    BaselineCtx top_heavy;
    Flex cfg;
    cfg.cross_axis = CrossAxisAlignment::Baseline;
    const auto layout = FlexLayouter::layout(
        cfg, parent_constraints(300.0F, 70.0F),
        {baseline_item(30.0F, 70.0F, 70.0F, bottom_heavy), baseline_item(30.0F, 70.0F, 0.0F, top_heavy)});

    AURORA_TEST_REQUIRE_EQ(layout.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(layout.size.height, 70.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(layout.children[0].origin.y, 0.0F, 1e-4F);  // 70 - 70
    AURORA_TEST_CHECK_NEAR(layout.children[1].origin.y, 70.0F, 1e-4F);  // 70 - 0
    AURORA_TEST_CHECK_GE(layout.children[1].origin.y, 0.0F);
}

namespace {

/// 记录子项收到的约束，用于验证「供给性质」打标（loose = 按需剩余空间，非既定槽位）。
struct RecordCtx : aurora::LayoutCtxBase {
    float w = 0.0F;
    float h = 0.0F;
    Constraints seen{};
};

auto record_measure(void *ctx, const Constraints &c) -> Size {
    auto *self = static_cast<RecordCtx *>(ctx);
    self->seen = c;
    return c.constrain(Size{.width = self->w, .height = self->h});
}

auto record_item(float w, float h, float weight, RecordCtx &ctx) -> FlexItem {
    ctx.w = w;
    ctx.h = h;
    return FlexItem::make(weight, &ctx, &record_measure);
}

/// 测量上下文：测量时自身再跑一次嵌套 flex 布局（模拟容器 widget 测量其子容器）。
struct NestedCtx : aurora::LayoutCtxBase {
    float w = 0.0F;
    float h = 0.0F;
    FixedCtx inner0{};
    FixedCtx inner1{};
    FixedCtx inner2{};
};

auto nested_measure(void *ctx, const Constraints &c) -> Size {
    auto *self = static_cast<NestedCtx *>(ctx);
    // 内层布局的子项数与外层不同，足以暴露「共享同一份中间量缓冲」时的越界写与残留值。
    (void)FlexLayouter::layout(Flex{}, c,
                               {fixed_item2(11.0F, 7.0F, self->inner0), fixed_item2(13.0F, 9.0F, self->inner1),
                                fixed_item2(17.0F, 5.0F, self->inner2)});
    return c.constrain(Size{.width = self->w, .height = self->h});
}

}  // namespace

AURORA_TEST_CASE(non_flex_children_get_loose_main_axis_supply) {
    RecordCtx plain;
    RecordCtx weighted;
    Flex cfg;
    cfg.direction = FlexDirection::Column;
    (void)FlexLayouter::layout(cfg, parent_constraints(),
                               {record_item(30.0F, 10.0F, 0.0F, plain), record_item(30.0F, 10.0F, 1.0F, weighted)});

    // Column 的非加权子项：主轴（高）上限只是剩余空间 ⇒ 标 loose；交叉轴（宽）是既定槽位 ⇒ 不标。
    AURORA_TEST_CHECK_TRUE(plain.seen.loose_height);
    AURORA_TEST_CHECK_FALSE(plain.seen.loose_width);
    // flex 权重子项的主轴上限是按权重分配到的既定槽位 ⇒ 两轴都不 loose。
    AURORA_TEST_CHECK_FALSE(weighted.seen.loose_height);
    AURORA_TEST_CHECK_FALSE(weighted.seen.loose_width);
}

AURORA_TEST_CASE(loose_supply_propagates_across_nested_flex_axes) {
    RecordCtx kid;
    // Row 嵌在 Column 内：Row 收到的交叉轴（高）约束本就 loose，须原样传给它的子项。
    const Constraints row_cc{.min = Size{.width = 0.0F, .height = 0.0F},
                             .max = Size{.width = 300.0F, .height = 100.0F},
                             .loose_height = true};
    (void)FlexLayouter::layout(Flex{}, row_cc, {record_item(30.0F, 10.0F, 0.0F, kid)});

    AURORA_TEST_CHECK_TRUE(kid.seen.loose_width);  // Row 自己的主轴（宽）= 剩余空间
    AURORA_TEST_CHECK_TRUE(kid.seen.loose_height);  // 交叉轴继承父级 loose
}

AURORA_TEST_CASE(repeated_layout_is_bitwise_stable_across_interleaved_calls) {
    // 中间量缓冲跨调用复用：同一配置连排两次，结果须逐位相同；中间插入一次规模不同的布局，
    // 验证上一轮残留的 sizes / baselines 不会漏进下一轮（复用缓冲必须先整体重置）。
    FixedCtx a;
    FixedCtx b;
    FixedCtx c;
    Flex cfg;
    cfg.gap = 4.0F;
    const auto run = [&] {
        return FlexLayouter::layout(
            cfg, parent_constraints(),
            {fixed_item2(30.0F, 10.0F, a), fixed_item2(50.0F, 12.0F, b), fixed_item2(20.0F, 8.0F, c)});
    };

    const auto first = run();
    FixedCtx other;
    Flex column;
    column.direction = FlexDirection::Column;
    column.gap = 9.0F;
    (void)FlexLayouter::layout(column, parent_constraints(), {fixed_item2(9.0F, 9.0F, other)});
    const auto second = run();

    AURORA_TEST_REQUIRE_EQ(second.children.size(), first.children.size());
    AURORA_TEST_CHECK_EQ(second.size.width, first.size.width);
    AURORA_TEST_CHECK_EQ(second.size.height, first.size.height);
    for (std::size_t i = 0; i < first.children.size(); ++i) {
        AURORA_TEST_CHECK_EQ(second.children[i].origin.x, first.children[i].origin.x);
        AURORA_TEST_CHECK_EQ(second.children[i].origin.y, first.children[i].origin.y);
        AURORA_TEST_CHECK_EQ(second.children[i].size.width, first.children[i].size.width);
        AURORA_TEST_CHECK_EQ(second.children[i].size.height, first.children[i].size.height);
    }
}

AURORA_TEST_CASE(scratch_layer_capacity_is_reused_across_layout_calls) {
    // 「分层复用」的成立判据是容量跨调用保留，而不是块内存复用：层对象必须常驻（析构只回退游标），
    // 同规模再排一次时层数与两项容量都不变；规模变小也只是改 size，不缩容。
    FixedCtx a;
    FixedCtx b;
    FixedCtx c;
    const Flex cfg;
    const auto run_three = [&] {
        return FlexLayouter::layout(
            cfg, parent_constraints(),
            {fixed_item2(30.0F, 10.0F, a), fixed_item2(50.0F, 12.0F, b), fixed_item2(20.0F, 8.0F, c)});
    };

    (void)run_three();
    const auto warm = aurora::detail::flex_scratch_stats(0);
    AURORA_TEST_CHECK_TRUE(warm.layers >= 1U);
    AURORA_TEST_CHECK_TRUE(warm.sizes_capacity >= 3U);
    AURORA_TEST_CHECK_TRUE(warm.baselines_capacity >= 3U);

    (void)run_three();
    const auto again = aurora::detail::flex_scratch_stats(0);
    AURORA_TEST_CHECK_EQ(again.layers, warm.layers);
    AURORA_TEST_CHECK_EQ(again.sizes_capacity, warm.sizes_capacity);
    AURORA_TEST_CHECK_EQ(again.baselines_capacity, warm.baselines_capacity);

    FixedCtx tiny;
    (void)FlexLayouter::layout(cfg, parent_constraints(), {fixed_item2(10.0F, 10.0F, tiny)});
    const auto smaller = aurora::detail::flex_scratch_stats(0);
    AURORA_TEST_CHECK_EQ(smaller.sizes_capacity, warm.sizes_capacity);
    AURORA_TEST_CHECK_EQ(smaller.baselines_capacity, warm.baselines_capacity);
}

AURORA_TEST_CASE(nested_layout_inside_measure_does_not_corrupt_outer_scratch) {
    // 子项测量会递归进入嵌套容器的布局：内层布局若与外层共用同一份中间量缓冲，
    // 外层的 sizes / baselines 会被内层覆写。此处以外层结果与「不触发内层布局的固定尺寸
    // 等价输入」逐位比对来钉住该不变量。
    NestedCtx n0;
    NestedCtx n1;
    n0.w = 30.0F;
    n0.h = 10.0F;
    n1.w = 20.0F;
    n1.h = 14.0F;
    const auto outer_items = [&] {
        std::vector<FlexItem> items;
        items.push_back(FlexItem::make(0.0F, &n0, &nested_measure));
        items.push_back(FlexItem::make(0.0F, &n1, &nested_measure));
        return items;
    }();

    FixedCtx tail;
    FixedCtx ref0;
    FixedCtx ref1;
    FixedCtx ref_tail;
    Flex cfg;
    cfg.gap = 2.0F;
    const auto nested = FlexLayouter::layout(cfg, parent_constraints(),
                                             {outer_items[0], outer_items[1], fixed_item2(40.0F, 10.0F, tail)});
    const auto reference = FlexLayouter::layout(
        cfg, parent_constraints(),
        {fixed_item2(30.0F, 10.0F, ref0), fixed_item2(20.0F, 14.0F, ref1), fixed_item2(40.0F, 10.0F, ref_tail)});

    AURORA_TEST_REQUIRE_EQ(nested.children.size(), reference.children.size());
    for (std::size_t i = 0; i < reference.children.size(); ++i) {
        AURORA_TEST_CHECK_EQ(nested.children[i].origin.x, reference.children[i].origin.x);
        AURORA_TEST_CHECK_EQ(nested.children[i].origin.y, reference.children[i].origin.y);
        AURORA_TEST_CHECK_EQ(nested.children[i].size.width, reference.children[i].size.width);
        AURORA_TEST_CHECK_EQ(nested.children[i].size.height, reference.children[i].size.height);
    }
    AURORA_TEST_CHECK_EQ(nested.size.width, reference.size.width);
    AURORA_TEST_CHECK_EQ(nested.size.height, reference.size.height);
}

AURORA_TEST_CASE(flex_slot_is_tight_so_fixed_siblings_keep_their_place) {
    // Row 300：固定 60 + flex(1) 但内容只有 10 + 固定 80。
    // 槽位是**既定宽度**（160）而非「最多 160」：若只钉 max，子项返回内容宽 10，右邻会被前移到
    // x=70 与左侧固定块重叠，而条目的实际占位又把详情面板挤到容器外（详情面板「整块消失」的成因）。
    FixedCtx left;
    FixedCtx mid;
    FixedCtx right;
    Flex cfg;
    const auto res = FlexLayouter::layout(
        cfg, parent_constraints(300.0F, 100.0F),
        {fixed_item2(60.0F, 100.0F, left), flex_item(1.0F, 10.0F, 100.0F, mid), fixed_item2(80.0F, 100.0F, right)});
    AURORA_TEST_REQUIRE_EQ(res.children.size(), 3U);
    AURORA_TEST_CHECK_EQ(res.children[1].size.width, 160.0F);  // 300 - 60 - 80
    AURORA_TEST_CHECK_EQ(res.children[2].origin.x, 220.0F);
    AURORA_TEST_CHECK_EQ(res.children[2].size.width, 80.0F);
    AURORA_TEST_CHECK_EQ(res.size.width, 300.0F);
}

AURORA_TEST_CASE(column_flex_slot_fills_so_tail_sits_at_bottom) {
    // Column 100：固定 20 + flex(1) 内容仅 10 + 固定 10。槽位取 70 后尾项才落在 y=90；
    // 只钉 max 时中间项只有 10 高，底栏会停在内容末尾（窗口下方留白、状态栏落在中部）。
    FixedCtx head;
    FixedCtx body;
    FixedCtx tail;
    Flex cfg;
    cfg.direction = FlexDirection::Column;
    const auto res = FlexLayouter::layout(
        cfg, parent_constraints(300.0F, 100.0F),
        {fixed_item2(300.0F, 20.0F, head), flex_item(1.0F, 300.0F, 10.0F, body), fixed_item2(300.0F, 10.0F, tail)});
    AURORA_TEST_REQUIRE_EQ(res.children.size(), 3U);
    AURORA_TEST_CHECK_EQ(res.children[1].size.height, 70.0F);  // 100 - 20 - 10
    AURORA_TEST_CHECK_EQ(res.children[2].origin.y, 90.0F);
    AURORA_TEST_CHECK_EQ(res.size.height, 100.0F);
}

AURORA_TEST_CASE(reverse_composed_with_rtl_mirrors_on_orthogonal_axes) {
    // RowReverse 主轴镜像 + RTL 整体水平镜像：水平轴上两镜像复合为恒等（子项回到 LTR 原序）。
    FixedCtx ra;
    FixedCtx rb;
    Flex row_cfg;
    row_cfg.direction = FlexDirection::RowReverse;
    row_cfg.rtl = true;
    const auto row = FlexLayouter::layout(row_cfg, parent_constraints(),
                                          {fixed_item2(30.0F, 10.0F, ra), fixed_item2(20.0F, 10.0F, rb)});
    AURORA_TEST_REQUIRE_EQ(row.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(row.size.width, 50.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(row.children[0].origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(row.children[1].origin.x, 30.0F, 1e-4F);

    // ColumnReverse 镜像主轴 y（两个子项纵向位置对调）；RTL 只镜像交叉轴 x，两者正交叠加。
    FixedCtx ca;
    FixedCtx cb;
    Flex col_cfg;
    col_cfg.direction = FlexDirection::ColumnReverse;
    col_cfg.rtl = true;
    const auto col = FlexLayouter::layout(col_cfg, parent_constraints(),
                                          {fixed_item2(30.0F, 10.0F, ca), fixed_item2(20.0F, 15.0F, cb)});
    AURORA_TEST_REQUIRE_EQ(col.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(col.size.width, 30.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(col.size.height, 25.0F, 1e-4F);
    // 子项 0 高 10：反转后 y = 25 - (0 + 10) = 15；子项 1 高 15：y = 25 - (10 + 15) = 0。
    AURORA_TEST_CHECK_NEAR(col.children[0].origin.y, 15.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(col.children[1].origin.y, 0.0F, 1e-4F);
    // 交叉轴（宽）：容器 30；子项 0 宽 30 → x=0；子项 1 宽 20 → RTL 镜像到 x = 30 - 0 - 20 = 10。
    AURORA_TEST_CHECK_NEAR(col.children[0].origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(col.children[1].origin.x, 10.0F, 1e-4F);
}

AURORA_TEST_CASE(flex_item_falls_back_to_content_measure_when_main_axis_is_infinite) {
    // 主轴无限（如 Scroll 内容轴）：阶段一 B 不执行，flex 子项按普通子项测量（取内容尺寸），
    // 不会因「算不出剩余空间」被丢掉或返回 0。
    FixedCtx w1;
    Flex cfg;
    const Constraints unbounded{.min = Size{.width = 0.0F, .height = 0.0F},
                                .max = Size{.width = Size::infinity().width, .height = 100.0F}};
    const auto res = FlexLayouter::layout(cfg, unbounded, {flex_item(1.0F, 40.0F, 10.0F, w1)});

    AURORA_TEST_REQUIRE_EQ(res.children.size(), 1U);
    AURORA_TEST_CHECK_NEAR(res.size.width, 40.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(res.size.height, 10.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(res.children[0].size.width, 40.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(res.children[0].origin.x, 0.0F, 1e-4F);
}

AURORA_TEST_CASE(negative_gap_is_clamped_to_zero) {
    // gap 负值静默钳 0：不产生重叠（相邻间距不为负），容器尺寸不含负 gap。
    FixedCtx a;
    FixedCtx b;
    Flex cfg;
    cfg.gap = -10.0F;
    const auto res =
        FlexLayouter::layout(cfg, parent_constraints(), {fixed_item2(30.0F, 10.0F, a), fixed_item2(30.0F, 10.0F, b)});

    AURORA_TEST_REQUIRE_EQ(res.children.size(), 2U);
    AURORA_TEST_CHECK_NEAR(res.size.width, 60.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(res.children[0].origin.x, 0.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(res.children[1].origin.x, 30.0F, 1e-4F);
}

AURORA_TEST_CASE(malformed_constraints_clamp_into_min_stably) {
    // 畸形约束（min > max，反序列化 / 派生构造可能产生）：与 Constraints::constrain 同口径，
    // 有效上界抬到 min，容器两轴稳定取 min（避免 std::clamp 前置条件违例 UB）。
    FixedCtx a;
    const Constraints malformed{.min = Size{.width = 100.0F, .height = 50.0F},
                                .max = Size{.width = 30.0F, .height = 20.0F}};
    const auto res = FlexLayouter::layout(Flex{}, malformed, {fixed_item2(30.0F, 10.0F, a)});

    AURORA_TEST_REQUIRE_EQ(res.children.size(), 1U);
    AURORA_TEST_CHECK_NEAR(res.size.width, 100.0F, 1e-4F);
    AURORA_TEST_CHECK_NEAR(res.size.height, 50.0F, 1e-4F);
}

}  // namespace aurora::test_cases::utest_flex_layouter
