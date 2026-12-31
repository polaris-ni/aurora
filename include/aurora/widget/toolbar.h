#pragma once

#include <algorithm>
#include <initializer_list>
#include <limits>
#include <utility>
#include <vector>

#include "aurora/environment/build_context.h"  // 带上下文的读件需完整类型以解主题作用域
#include "aurora/render/painter.h"
#include "aurora/theming/color_roles.h"  // 活令牌回落点：roles.surface / roles.outline_variant
#include "aurora/widget/descriptor.h"
#include "aurora/widget/props.h"
#include "aurora/widget/widget.h"

namespace aurora {

namespace detail {

/// @brief 单行栏位布局：按父宽有界测量子项，权重 > 0 的子项瓜分剩余宽度。
///
/// 与旧实现的差别：子项不再按无界宽测量——`Spacer`（expand 权重）在无界约束下会取到无穷宽，
/// 其后的子项被整段推出可视区。此处先按可用宽测量非弹性子项，再把剩余宽度按 flex 权重分给
/// 弹性子项，语义与 `Row` 的两阶段分配一致（specification/03-layout-render.md §2.3）。
/// @param children 栏位子节点（布局结果写入各自 bounds）。
/// @param width 栏宽（已按父约束解算）。
/// @param bar_height 栏高。
/// @param pad 四边内边距（left/right 定水平起点与右界，top/bottom 定垂直居中带）。
/// @param gap 子项间距。
/// @param ctx 构建上下文（子项测量需要）。
/// @param right_align_last 无弹性子项时是否把尾项右对齐（状态栏旧观感）。
inline auto layout_bar_row(std::vector<Node> &children, float width, float bar_height, const EdgeInsets &pad, float gap,
                           const BuildContext &ctx, bool right_align_last) -> void {
    const float avail = std::max(0.0F, width - (pad.left + pad.right));
    const float band = std::max(0.0F, bar_height - (pad.top + pad.bottom));
    const float total_gap = children.size() > 1 ? gap * static_cast<float>(children.size() - 1U) : 0.0F;
    std::vector<Size> sizes(children.size());
    float fixed_sum = 0.0F;
    float total_weight = 0.0F;
    for (std::size_t i = 0; i < children.size(); ++i) {
        const float weight = children[i].widget().modifier().flex_weight();
        if (weight > 0.0F) {
            total_weight += weight;
            continue;  // 弹性子项留到第二趟：此时才知道剩余宽度
        }
        Constraints inner;
        inner.min = Size{.width = 0.0F, .height = 0.0F};
        inner.max = Size{.width = avail, .height = band};
        sizes[i] = children[i].widget().layout(inner, ctx);
        fixed_sum += sizes[i].width;
    }
    const float remaining = std::max(0.0F, avail - total_gap - fixed_sum);
    if (total_weight > 0.0F) {
        for (std::size_t i = 0; i < children.size(); ++i) {
            const float weight = children[i].widget().modifier().flex_weight();
            if (weight <= 0.0F) {
                continue;
            }
            const float share = total_weight > 0.0F ? remaining * weight / total_weight : 0.0F;
            Constraints inner;
            inner.min = Size{.width = share, .height = 0.0F};
            inner.max = Size{.width = share, .height = band};
            sizes[i] = children[i].widget().layout(inner, ctx);
        }
    }
    float x = pad.left;
    float last_x = x;
    for (std::size_t i = 0; i < children.size(); ++i) {
        const float y = pad.top + ((band - sizes[i].height) * 0.5F);
        last_x = x;
        children[i].set_bounds(Rect{.origin = Point{.x = x, .y = y}, .size = sizes[i]});
        x += sizes[i].width + gap;
    }
    if (right_align_last && total_weight <= 0.0F && !children.empty() && children.size() > 1) {
        // 无弹性子项时保留状态栏的尾项右对齐（有 `Spacer` 时它已被推到右端，不重复处理）。
        const float right_x = std::max(last_x, width - pad.right - sizes.back().width);
        children.back().set_bounds(
            Rect{.origin = Point{.x = right_x, .y = children.back().bounds().origin.y}, .size = sizes.back()});
    }
}

}  // namespace detail

/// @brief 工具栏属性（权威表）：一行一字段，键名、私有字段、脏档位与回落点只在行里声明一次。
///
/// 六行里四行落常量档（栏高、子项间距、内边距、分隔线厚度），两行落活令牌档
/// （栏底色随 `roles.surface`、分隔线色随 `roles.outline_variant`，换肤即随动）。
/// 序列化只写必填行与已表态行，故未表态的键不落盘 —— 「跟随主题」的意图因此在往返中不丢失。
///
/// @note Thread: main-thread only
/// @note Side-effects: 写入经宿主链接位标脏；未挂载时是纯 DTO
class ToolBarProps : public AbstractProps<ToolBarProps> {
  public:
    // ---- 权威表：参数顺序即 schema 顺序 ----

    /// @brief 可空值件：栏高(dp)。既改自身几何又改栏底填充区 ⇒ 布局档 + 绘制档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto bar_height_row() {
        return prop_row<&ToolBarProps::bar_height_>("bar_height")
            .layout()
            .paint()
            .fallback(&ToolBarProps::bar_height_default)
            .bounds("0")
            .note("Toolbar height (dp)");
    }

    /// @brief 可空值件：子项间距(dp)。只进水平排布 ⇒ 布局档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto gap_row() {
        return prop_row<&ToolBarProps::gap_>("gap")
            .layout()
            .fallback(&ToolBarProps::gap_default)
            .bounds("0")
            .note("Child spacing (dp)");
    }

    /// @brief 可空值件：四边内边距(dp)。首子项起点与子项垂直带都读它 ⇒ 布局档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto padding_row() {
        return prop_row<&ToolBarProps::padding_>("padding")
            .layout()
            .fallback(&ToolBarProps::padding_default)
            .note("Padding (dp; design: 0 12px)");
    }

    /// @brief 可空值件：栏底色。未表态时取主题 `roles.surface`，换肤即随动。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto background_color_row() {
        return prop_row<&ToolBarProps::background_color_>("background_color")
            .paint()
            .fallback<&ColorRoles::surface>()
            .note("Bar background (follows theme surface when unset)");
    }

    /// @brief 可空值件：底边分隔线厚度(dp)。0 = 不画（设计稿口径），默认即 0。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto divider_thickness_row() {
        return prop_row<&ToolBarProps::divider_thickness_>("divider_thickness")
            .paint()
            .fallback(&ToolBarProps::divider_thickness_default)
            .bounds("0")
            .note("Bottom edge divider thickness (dp, 0 = none)");
    }

    /// @brief 可空值件：底边分隔线色。未表态时取主题 `roles.outline_variant`；仅厚度为正时上屏。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto divider_color_row() {
        return prop_row<&ToolBarProps::divider_color_>("divider_color")
            .paint()
            .fallback<&ColorRoles::outline_variant>()
            .requires_prop("divider_thickness")
            .note("Edge divider color (follows theme outline_variant when unset)");
    }

    /// @brief 权威表本体：本控件全部属性行的元组。
    /// @return 按声明顺序排列的行元组（发射面与序列化面都遍历它）。
    [[nodiscard]] static constexpr auto rows() {
        return make_prop_rows(bar_height_row(), gap_row(), padding_row(), background_color_row(),
                              divider_thickness_row(), divider_color_row());
    }

    // ---- 读面：每行恰一件，形态由该行回落点决定 ----

    /// @brief 当前生效栏高(dp)：常量档回落点不随作用域变 ⇒ 无参读件。
    /// @return 生效栏高。
    [[nodiscard]] auto bar_height() const -> float { return stated(bar_height_row()); }

    /// @brief 当前生效子项间距(dp)。
    /// @return 生效间距。
    [[nodiscard]] auto gap() const -> float { return stated(gap_row()); }

    /// @brief 当前生效四边内边距(dp)。
    /// @return 生效内边距。
    [[nodiscard]] auto padding() const -> EdgeInsets { return stated(padding_row()); }

    /// @brief 当前作用域下生效的栏底色。
    /// @param ctx 构建上下文：未表态时据此解主题 `roles.surface`。
    /// @return 生效背景色。
    [[nodiscard]] auto background_color(const BuildContext &ctx) const -> Color {
        return resolve(background_color_row(), ctx);
    }

    /// @brief 当前生效的底边分隔线厚度(dp)。
    /// @return 生效厚度（0 = 不画）。
    [[nodiscard]] auto divider_thickness() const -> float { return stated(divider_thickness_row()); }

    /// @brief 当前作用域下生效的底边分隔线色。
    /// @param ctx 构建上下文：未表态时据此解主题 `roles.outline_variant`。
    /// @return 生效分隔线色。
    [[nodiscard]] auto divider_color(const BuildContext &ctx) const -> Color {
        return resolve(divider_color_row(), ctx);
    }

    // ---- 写面：实参一律裸 T；一次写入即「表态」，未表态才轮到回落点 ----

    /// @brief 装入栏高。
    /// @param h 新栏高(dp)；非正值回落默认栏高（与迁移前 `set_bar_height` 的降级一致）。
    /// @return 引用本属性对象，便于链式续写。
    auto set_bar_height(float h) -> ToolBarProps & {
        return assign(bar_height_row(), h > 0.0F ? h : bar_height_default());
    }

    /// @brief 装入子项间距。
    /// @param g 新间距(dp)；负值钳 0。
    /// @return 引用本属性对象，便于链式续写。
    auto set_gap(float g) -> ToolBarProps & { return assign(gap_row(), g < 0.0F ? 0.0F : g); }

    /// @brief 装入四边内边距（四边各自负值钳 0；写入即生效，读件不回读越界值）。
    /// @param value 新内边距(dp)。
    /// @return 引用本属性对象，便于链式续写。
    auto set_padding(EdgeInsets value) -> ToolBarProps & {
        return assign(padding_row(), EdgeInsets{.left = std::max(0.0F, value.left),
                                                .top = std::max(0.0F, value.top),
                                                .right = std::max(0.0F, value.right),
                                                .bottom = std::max(0.0F, value.bottom)});
    }

    /// @brief 装入栏底色；表态即脱离主题 `roles.surface`。
    /// @param value 新背景色。
    /// @return 引用本属性对象，便于链式续写。
    auto set_background_color(Color value) -> ToolBarProps & { return assign(background_color_row(), value); }

    /// @brief 装入底边分隔线厚度。
    /// @param value 新厚度(dp)；负值钳 0，0 即不画。
    /// @return 引用本属性对象，便于链式续写。
    auto set_divider_thickness(float value) -> ToolBarProps & {
        return assign(divider_thickness_row(), value < 0.0F ? 0.0F : value);
    }

    /// @brief 装入底边分隔线色；表态即脱离主题 `roles.outline_variant`。
    /// @param value 新分隔线色。
    /// @return 引用本属性对象，便于链式续写。
    auto set_divider_color(Color value) -> ToolBarProps & { return assign(divider_color_row(), value); }

    // ---- 回落点提供者：常量档的唯一基线 ----

    /// @brief 栏高回落基线。
    /// @return 48.0F（dp，设计稿 `.toolbar` 的 `height: 48px`）。
    [[nodiscard]] static auto bar_height_default() -> float { return 48.0F; }

    /// @brief 子项间距回落基线。
    /// @return 8.0F（dp，设计稿 `.toolbar` 的 `gap: 8px`）。
    [[nodiscard]] static auto gap_default() -> float { return 8.0F; }

    /// @brief 内边距回落基线。
    /// @return `{left 12, top 0, right 12, bottom 0}`（dp，设计稿 `padding: 0 12px`）。
    [[nodiscard]] static auto padding_default() -> EdgeInsets {
        return EdgeInsets{.left = 12.0F, .top = 0.0F, .right = 12.0F, .bottom = 0.0F};
    }

    /// @brief 分隔线厚度回落基线。
    /// @return 0.0F（dp，即默认零描边）。
    [[nodiscard]] static auto divider_thickness_default() -> float { return 0.0F; }

  private:
    std::optional<float> bar_height_;  ///< 栏高表态位(dp)
    std::optional<float> gap_;  ///< 子项间距表态位(dp)
    std::optional<EdgeInsets> padding_;  ///< 四边内边距表态位(dp)
    std::optional<Color> background_color_;  ///< 栏底色表态位
    std::optional<float> divider_thickness_;  ///< 分隔线厚度表态位(dp)
    std::optional<Color> divider_color_;  ///< 分隔线色表态位

    friend class AbstractProps<ToolBarProps>;
};

/// @brief 水平工具栏：子控件水平排列 + 可表态的底色与底边分隔线。
/// 子控件从左到右排列；垂直方向在「栏高减去上下内边距」的内容带内居中；超出宽度的子项被裁剪
/// （溢出菜单为后续增强）。默认外观即设计稿口径：栏高 48dp、子项间距 8dp、内边距 0/12dp、
/// 底色跟随主题 `roles.surface`、零描边。
/// 对标 Qt `QToolBar`、WPF `ToolBar`。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
class ToolBar : public Container, public ToolBarProps {
  public:
    /// @brief 默认构造：六行皆未表态（生效值即各行回落点）；接线宿主。
    ToolBar() { bind(*this); }
    /// @brief 以子节点列表构造工具栏。
    /// @param children 初始子节点集合。
    explicit ToolBar(std::vector<Node> children) : ToolBar() { children_ = std::move(children); }
    /// @brief 以初始化列表构造工具栏。
    /// @param kids 初始子节点集合。
    ToolBar(std::initializer_list<Node> kids) : ToolBar() { set_children(kids); }

    /// @brief 控件类型名，供 Inspector 与序列化辨识。
    /// @return 字符串字面量 "ToolBar"。
    [[nodiscard]] auto type_name() const -> const char * override { return "ToolBar"; }

    /// @brief 静态自描述：属性键由权威表发射，本控件补子节点策略与示例。
    /// @return 本控件的 WidgetDescriptor 描述表。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        auto descriptor = props_descriptor("ToolBar");
        descriptor.children_policy = "multiple";
        descriptor.examples = {"au::ToolBar{ btn1, btn2 }"};
        return descriptor;
    }
    /// @brief 实例自描述：委托 describe_static()。
    /// @return 本控件的 WidgetDescriptor 描述表。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 采集来源型属性（本型六行皆为值件，故恒为空集）。
    /// @param out 信号采集出口。
    auto collect_signals(StateSink &out) -> void override { collect_prop_sources(out); }

    /// @brief 序列化自有属性：必填行恒写，其余行只在表态时写。
    /// @param props 输出 JSON 对象，先写入基类属性再由权威表逐行补充。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);
        props_serialize(props);
    }

    /// @brief 从 JSON 恢复自有属性；键缺失保留现值，非法值不写入。
    /// @param props 序列化时写入的属性对象。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        props_deserialize(props);
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        const float w = c.max.has_finite_width() ? c.max.width : 640.0F;
        const float bar_h = bar_height();
        // 有界测宽 + flex 分配：`Spacer` / expand 子项吃掉剩余宽度，右端分组不会被推出可视区。
        detail::layout_bar_row(children_, w, bar_h, padding(), gap(), ctx, false);
        return c.constrain(Size{.width = w, .height = bar_h});
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        // 底色跟随主题 surface；底边分隔线只在厚度为正时上屏（默认零描边）。
        p.fill_rect(bounds, background_color(ctx));
        const float thickness = std::clamp(divider_thickness(), 0.0F, bounds.size.height);
        if (thickness > 0.0F) {
            p.fill_rect(
                Rect{.origin = Point{.x = bounds.origin.x, .y = bounds.origin.y + bounds.size.height - thickness},
                     .size = Size{.width = bounds.size.width, .height = thickness}},
                divider_color(ctx));
        }
        Container::on_paint(p, bounds, ctx);
    }
};

/// @brief 状态栏属性（权威表）：与工具栏同形六行，默认值与设计稿的底部栏一致。
///
/// 四行落常量档（栏高、区域间距、内边距、分隔线厚度），两行落活令牌档
/// （底色随 `roles.surface`、分隔线色随 `roles.outline_variant`）。内边距保留设计稿的上下不对称
/// （`2px 16px 10px`），故垂直居中发生在「栏高减上下内边距」的内容带里，而不是整栏居中。
///
/// @note Thread: main-thread only
/// @note Side-effects: 写入经宿主链接位标脏；未挂载时是纯 DTO
class StatusBarProps : public AbstractProps<StatusBarProps> {
  public:
    // ---- 权威表：参数顺序即 schema 顺序 ----

    /// @brief 可空值件：栏高(dp)。既改自身几何又改栏底填充区 ⇒ 布局档 + 绘制档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto bar_height_row() {
        return prop_row<&StatusBarProps::bar_height_>("bar_height")
            .layout()
            .paint()
            .fallback(&StatusBarProps::bar_height_default)
            .bounds("0")
            .note("Status bar height (dp)");
    }

    /// @brief 可空值件：区域间距(dp)。只进水平排布 ⇒ 布局档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto gap_row() {
        return prop_row<&StatusBarProps::gap_>("gap")
            .layout()
            .fallback(&StatusBarProps::gap_default)
            .bounds("0")
            .note("Region spacing (dp)");
    }

    /// @brief 可空值件：四边内边距(dp)。首项起点、尾项右对齐与子项垂直带都读它 ⇒ 布局档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto padding_row() {
        return prop_row<&StatusBarProps::padding_>("padding")
            .layout()
            .fallback(&StatusBarProps::padding_default)
            .note("Padding (dp; design: 2px 16px 10px)");
    }

    /// @brief 可空值件：栏底色。未表态时取主题 `roles.surface`，换肤即随动。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto background_color_row() {
        return prop_row<&StatusBarProps::background_color_>("background_color")
            .paint()
            .fallback<&ColorRoles::surface>()
            .note("Bar background (follows theme surface when unset)");
    }

    /// @brief 可空值件：顶边分隔线厚度(dp)。0 = 不画（设计稿口径），默认即 0。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto divider_thickness_row() {
        return prop_row<&StatusBarProps::divider_thickness_>("divider_thickness")
            .paint()
            .fallback(&StatusBarProps::divider_thickness_default)
            .bounds("0")
            .note("Top edge divider thickness (dp, 0 = none)");
    }

    /// @brief 可空值件：顶边分隔线色。未表态时取主题 `roles.outline_variant`；仅厚度为正时上屏。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto divider_color_row() {
        return prop_row<&StatusBarProps::divider_color_>("divider_color")
            .paint()
            .fallback<&ColorRoles::outline_variant>()
            .requires_prop("divider_thickness")
            .note("Edge divider color (follows theme outline_variant when unset)");
    }

    /// @brief 权威表本体：本控件全部属性行的元组。
    /// @return 按声明顺序排列的行元组（发射面与序列化面都遍历它）。
    [[nodiscard]] static constexpr auto rows() {
        return make_prop_rows(bar_height_row(), gap_row(), padding_row(), background_color_row(),
                              divider_thickness_row(), divider_color_row());
    }

    // ---- 读面：每行恰一件，形态由该行回落点决定 ----

    /// @brief 当前生效栏高(dp)：常量档回落点不随作用域变 ⇒ 无参读件。
    /// @return 生效栏高。
    [[nodiscard]] auto bar_height() const -> float { return stated(bar_height_row()); }

    /// @brief 当前生效区域间距(dp)。
    /// @return 生效间距。
    [[nodiscard]] auto gap() const -> float { return stated(gap_row()); }

    /// @brief 当前生效四边内边距(dp)。
    /// @return 生效内边距。
    [[nodiscard]] auto padding() const -> EdgeInsets { return stated(padding_row()); }

    /// @brief 当前作用域下生效的栏底色。
    /// @param ctx 构建上下文：未表态时据此解主题 `roles.surface`。
    /// @return 生效背景色。
    [[nodiscard]] auto background_color(const BuildContext &ctx) const -> Color {
        return resolve(background_color_row(), ctx);
    }

    /// @brief 当前生效的顶边分隔线厚度(dp)。
    /// @return 生效厚度（0 = 不画）。
    [[nodiscard]] auto divider_thickness() const -> float { return stated(divider_thickness_row()); }

    /// @brief 当前作用域下生效的顶边分隔线色。
    /// @param ctx 构建上下文：未表态时据此解主题 `roles.outline_variant`。
    /// @return 生效分隔线色。
    [[nodiscard]] auto divider_color(const BuildContext &ctx) const -> Color {
        return resolve(divider_color_row(), ctx);
    }

    // ---- 写面：实参一律裸 T；一次写入即「表态」，未表态才轮到回落点 ----

    /// @brief 装入栏高。
    /// @param h 新栏高(dp)；非正值回落默认栏高（与迁移前 `set_bar_height` 的降级一致）。
    /// @return 引用本属性对象，便于链式续写。
    auto set_bar_height(float h) -> StatusBarProps & {
        return assign(bar_height_row(), h > 0.0F ? h : bar_height_default());
    }

    /// @brief 装入区域间距。
    /// @param g 新间距(dp)；负值钳 0。
    /// @return 引用本属性对象，便于链式续写。
    auto set_gap(float g) -> StatusBarProps & { return assign(gap_row(), g < 0.0F ? 0.0F : g); }

    /// @brief 装入四边内边距（四边各自负值钳 0；写入即生效，读件不回读越界值）。
    /// @param value 新内边距(dp)。
    /// @return 引用本属性对象，便于链式续写。
    auto set_padding(EdgeInsets value) -> StatusBarProps & {
        return assign(padding_row(), EdgeInsets{.left = std::max(0.0F, value.left),
                                                .top = std::max(0.0F, value.top),
                                                .right = std::max(0.0F, value.right),
                                                .bottom = std::max(0.0F, value.bottom)});
    }

    /// @brief 装入栏底色；表态即脱离主题 `roles.surface`。
    /// @param value 新背景色。
    /// @return 引用本属性对象，便于链式续写。
    auto set_background_color(Color value) -> StatusBarProps & { return assign(background_color_row(), value); }

    /// @brief 装入顶边分隔线厚度。
    /// @param value 新厚度(dp)；负值钳 0，0 即不画。
    /// @return 引用本属性对象，便于链式续写。
    auto set_divider_thickness(float value) -> StatusBarProps & {
        return assign(divider_thickness_row(), value < 0.0F ? 0.0F : value);
    }

    /// @brief 装入顶边分隔线色；表态即脱离主题 `roles.outline_variant`。
    /// @param value 新分隔线色。
    /// @return 引用本属性对象，便于链式续写。
    auto set_divider_color(Color value) -> StatusBarProps & { return assign(divider_color_row(), value); }

    // ---- 回落点提供者：常量档的唯一基线 ----

    /// @brief 栏高回落基线。
    /// @return 34.0F（dp，设计稿 `.statusbar` 的 `height: 34px`）。
    [[nodiscard]] static auto bar_height_default() -> float { return 34.0F; }

    /// @brief 区域间距回落基线。
    /// @return 16.0F（dp，设计稿 `.statusbar` 的 `gap: 16px`）。
    [[nodiscard]] static auto gap_default() -> float { return 16.0F; }

    /// @brief 内边距回落基线。
    /// @return `{left 16, top 2, right 16, bottom 10}`（dp，设计稿 `padding: 2px 16px 10px`）。
    [[nodiscard]] static auto padding_default() -> EdgeInsets {
        return EdgeInsets{.left = 16.0F, .top = 2.0F, .right = 16.0F, .bottom = 10.0F};
    }

    /// @brief 分隔线厚度回落基线。
    /// @return 0.0F（dp，即默认零描边）。
    [[nodiscard]] static auto divider_thickness_default() -> float { return 0.0F; }

  private:
    std::optional<float> bar_height_;  ///< 栏高表态位(dp)
    std::optional<float> gap_;  ///< 区域间距表态位(dp)
    std::optional<EdgeInsets> padding_;  ///< 四边内边距表态位(dp)
    std::optional<Color> background_color_;  ///< 栏底色表态位
    std::optional<float> divider_thickness_;  ///< 分隔线厚度表态位(dp)
    std::optional<Color> divider_color_;  ///< 分隔线色表态位

    friend class AbstractProps<StatusBarProps>;
};

/// @brief 底部状态栏：多区域水平排列（左对齐 + 尾项右对齐）。
/// 常规子项从左向右排列；最后一个子项右对齐（常放版本号/坐标等）。垂直方向在
/// 「栏高减去上下内边距」的内容带内居中——默认 2/10 的不对称内边距因此可表达。
/// 默认外观即设计稿口径：栏高 34dp、区域间距 16dp、内边距 2/16/10/16dp、
/// 底色跟随主题 `roles.surface`、零描边。
/// 对标 Qt `QStatusBar`、WPF `StatusBar`。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
class StatusBar : public Container, public StatusBarProps {
  public:
    /// @brief 默认构造：六行皆未表态（生效值即各行回落点）；接线宿主。
    StatusBar() { bind(*this); }
    /// @brief 以子节点列表构造状态栏。
    /// @param children 初始子节点集合。
    explicit StatusBar(std::vector<Node> children) : StatusBar() { children_ = std::move(children); }
    /// @brief 以初始化列表构造状态栏。
    /// @param kids 初始子节点集合。
    StatusBar(std::initializer_list<Node> kids) : StatusBar() { set_children(kids); }

    /// @brief 控件类型名，供 Inspector 与序列化辨识。
    /// @return 字符串字面量 "StatusBar"。
    [[nodiscard]] auto type_name() const -> const char * override { return "StatusBar"; }

    /// @brief 静态自描述：属性键由权威表发射，本控件补子节点策略与示例。
    /// @return 本控件的 WidgetDescriptor 描述表。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        auto descriptor = props_descriptor("StatusBar");
        descriptor.children_policy = "multiple";
        descriptor.examples = {R"(au::StatusBar{ au::Text("Ready"), au::Text("Ln 1, Col 1") })"};
        return descriptor;
    }
    /// @brief 实例自描述：委托 describe_static()。
    /// @return 本控件的 WidgetDescriptor 描述表。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 采集来源型属性（本型六行皆为值件，故恒为空集）。
    /// @param out 信号采集出口。
    auto collect_signals(StateSink &out) -> void override { collect_prop_sources(out); }

    /// @brief 序列化自有属性：必填行恒写，其余行只在表态时写。
    /// @param props 输出 JSON 对象，先写入基类属性再由权威表逐行补充。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);
        props_serialize(props);
    }

    /// @brief 从 JSON 恢复自有属性；键缺失保留现值，非法值不写入。
    /// @param props 序列化时写入的属性对象。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        props_deserialize(props);
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        const float w = c.max.has_finite_width() ? c.max.width : 640.0F;
        const float bar_h = bar_height();
        // 与工具栏同一条有界测宽 + flex 通道；无弹性子项时保留尾项右对齐。
        detail::layout_bar_row(children_, w, bar_h, padding(), gap(), ctx, true);
        return c.constrain(Size{.width = w, .height = bar_h});
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        // 底色跟随主题 surface；顶边分隔线只在厚度为正时上屏（默认零描边）。
        p.fill_rect(bounds, background_color(ctx));
        const float thickness = std::clamp(divider_thickness(), 0.0F, bounds.size.height);
        if (thickness > 0.0F) {
            p.fill_rect(Rect{.origin = bounds.origin, .size = Size{.width = bounds.size.width, .height = thickness}},
                        divider_color(ctx));
        }
        Container::on_paint(p, bounds, ctx);
    }
};

}  // namespace aurora
