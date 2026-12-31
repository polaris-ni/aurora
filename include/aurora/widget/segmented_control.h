#pragma once

#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/color.h"
#include "aurora/core/font.h"
#include "aurora/core/types.h"
#include "aurora/i18n/localized_string.h"
#include "aurora/i18n/message_catalog.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/painter.h"
#include "aurora/theming/theme.h"
#include "aurora/theming/theme_scope.h"
#include "aurora/theming/type_scale.h"  // 未显式设字号时取字阶正文档；非正字号的兜底也来自它的声明默认值
#include "aurora/widget/provider.h"  // resolve_display_text / stable_key_of
#include "aurora/widget/widget.h"

namespace aurora {

/// @brief 分段控件。
///
/// `SegmentedControl<T>{segments, selected, on_change}` — 互斥分段选择。
///
/// 可定制性（对标 SwiftUI `Picker(.segmented)`、Flutter `SegmentedButton`）：
/// - `active_color`（选中段填充）未显式设置时跟随主题 `Theme::primary`；
/// - 文本色 / 选中文本色 / 边框色 / 字号 / 圆角均可配；
/// - 悬停段淡色反馈；禁用（`set_enabled(false)`）灰化并忽略点击。
///
/// 继承扩展点（protected 虚函数）：`paint_segment`（单个分段）。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
///
class SegmentedControl : public LeafWidget {
  public:
    SegmentedControl() = default;
    /// @brief 以分段文本列表与初始选中序号构造。
    /// @param segments 各分段显示文本。
    /// @param selected 初始选中序号（0 起，默认 0）。
    explicit SegmentedControl(std::vector<std::string> segments, int selected = 0)
        : segments_(std::move(segments)), selected_(selected) {}

    /// @brief 以字面分段列表构造（`const char *` 精确匹配，避免花括号初始化歧义）。
    /// @param segments 各分段字面文本。
    /// @param selected 初始选中序号（0 起，默认 0）。
    SegmentedControl(std::initializer_list<const char *> segments, int selected = 0)
        : SegmentedControl(std::vector<std::string>(segments.begin(), segments.end()), selected) {}

    /// @brief 以词条分段列表构造（持有词条源，布局 / 绘制期解析）。
    /// @param segments 各分段词条。
    /// @param selected 初始选中序号（0 起，默认 0）。
    /// @note 显示文本随当前 locale 热切换；选项 key 取词条 Id，不随语言变化。
    explicit SegmentedControl(const std::vector<LocalizedString> &segments, int selected = 0)
        : segments_(resolve_segments(segments)), segment_sources_(segments), selected_(selected) {}

    /// @brief 类型标识。
    /// @return 类型名字符串 "SegmentedControl"。
    [[nodiscard]] auto type_name() const -> const char * override { return "SegmentedControl"; }

    /// @brief 分段控件语义为列表容器。
    /// @return 恒为 `AccessibilityRole::List`。
    [[nodiscard]] auto accessibility_role() const -> AccessibilityRole override { return AccessibilityRole::List; }
    /// @brief 分段文本列表。
    /// @return 只读引用，构造后经 JSON 反序列化可能已更新。
    [[nodiscard]] auto segments() const -> const std::vector<std::string> & { return segments_; }
    /// @brief 当前选中序号。
    /// @return 选中的分段下标（0 起）。
    [[nodiscard]] auto selected() const -> int { return selected_; }
    /// @brief 设置选中段（链式）。
    /// @param i 目标分段序号（0 起）。
    /// @return *this（链式调用）。
    auto set_selected(int i) -> SegmentedControl & {
        selected_ = i;
        mark_needs_paint();
        return *this;
    }
    /// @brief 设置选择变化回调（链式）。
    /// @param cb 新选中序号的回调。
    /// @return *this（链式调用）。
    auto set_on_change(std::function<void(int)> cb) -> SegmentedControl & {
        on_change_ = std::move(cb);
        return *this;
    }

    /// @brief 设置与分段一一对应的稳定 key（链式）；短表按缺省 key 规则补齐。
    /// @param keys 稳定键列表；空表表示完全走缺省 key。
    /// @return *this（链式调用）。
    auto set_option_keys(std::vector<std::string> keys) -> SegmentedControl & {
        option_keys_ = std::move(keys);
        return *this;
    }

    /// @brief 设置携带稳定 key 的选择回调（链式）；与 `on_change(int)` 并列触发。
    /// @param cb 新选中项的 key 与序号；置空则停止 key 回调。
    /// @return *this（链式调用）。
    auto set_on_change_key(std::function<void(const std::string &, int)> cb) -> SegmentedControl & {
        on_change_key_ = std::move(cb);
        return *this;
    }

    /// @brief 查询某序号的稳定 key。
    /// @param index 分段序号。
    /// @return 显式键表优先；否则取词条 Id，词条源为空时取当前显示文本。
    [[nodiscard]] auto option_key(int index) const -> std::string {
        if (index < 0 || std::cmp_greater_equal(index, segments_.size())) {
            return {};
        }
        const auto i = static_cast<std::size_t>(index);
        if (i < option_keys_.size()) {
            return option_keys_[i];
        }
        if (i < segment_sources_.size()) {
            const std::string key = stable_key_of(segment_sources_[i]);
            if (!key.empty()) {
                return key;
            }
        }
        return segments_[i];
    }

    /// @brief 设置选中段填充色（链式）。不调用则跟随主题 `Theme::primary`。
    /// @param c 填充颜色。
    /// @return *this（链式调用）。
    auto set_active_color(Color c) -> SegmentedControl & {
        active_color_ = c;
        mark_needs_paint();
        return *this;
    }
    /// @brief 设置未选中段文本色（链式）。不调用则跟随主题 `Theme::on_surface`。
    /// @param c 文本颜色。
    /// @return *this（链式调用）。
    auto set_text_color(Color c) -> SegmentedControl & {
        text_color_ = c;
        mark_needs_paint();
        return *this;
    }
    /// @brief 设置选中段文本色（链式）。不调用则跟随主题 `Theme::on_primary`。
    /// @param c 选中文本颜色。
    /// @return *this（链式调用）。
    auto set_selected_text_color(Color c) -> SegmentedControl & {
        selected_text_color_ = c;
        mark_needs_paint();
        return *this;
    }
    /// @brief 设置外框边框色（链式）。不调用则跟随主题 `Theme::outline_variant`。
    /// @param c 边框颜色。
    /// @return *this（链式调用）。
    auto set_border_color(Color c) -> SegmentedControl & {
        border_color_ = c;
        mark_needs_paint();
        return *this;
    }
    /// @brief 设置字号 pt（链式）。
    /// @param s 字号（pt）；> 0 才记为显式表态，<= 0 视作清除表态、回落主题字阶（不另立常量）。
    /// @return *this（链式调用）。
    auto set_font_size(float s) -> SegmentedControl & {
        font_size_ = s > 0.0F ? std::optional<float>{s} : std::nullopt;
        mark_needs_layout();
        return *this;
    }

    /// @brief 解析生效字号：未显式设字号时经 ctx 取主题字阶**正文档**（风格档基准与无障碍字号缩放
    ///        都只在这一处生效，控件侧不再乘第二次）。
    /// @param ctx 构建上下文：供主题取字阶；无注入时 `inherit_theme` 回落 light。
    /// @return 生效字号（pt）。主题正文档被写成非正数时兜底取 `TypeScale{}` 的声明默认值。
    [[nodiscard]] auto effective_font_size(const BuildContext &ctx) const -> float {
        const float pt = font_size_.value_or(inherit_theme(ctx).type_scale.body_medium.size_pt);
        return pt > 0.0F ? pt : TypeScale{}.body_medium.size_pt;
    }
    /// @brief 设置外框圆角半径 dp（链式；0 = 直角）。
    /// @param r 圆角半径（dp）；负数取 0。
    /// @return *this（链式调用）。
    auto set_corner_radius(float r) -> SegmentedControl & {
        corner_radius_ = r >= 0.0F ? r : 0.0F;
        mark_needs_paint();
        return *this;
    }
    /// @brief 设置分段条主框高度 dp（链式）。
    /// @param h 主框高度（dp）；> 0 才记为显式表态，<= 0 视作清除表态、回落主题 `controls.control_height`。
    /// @return *this（链式调用）。
    auto set_box_height(float h) -> SegmentedControl & {
        box_height_ = h > 0.0F ? std::optional<float>{h} : std::nullopt;
        mark_needs_layout();
        return *this;
    }
    /// @brief 设置是否启用（链式）；禁用态灰化绘制并忽略点击。
    /// @param v 启用为 true。
    /// @return *this（链式调用）。
    auto set_enabled(bool v) -> SegmentedControl & {
        enabled_ = v;
        mark_needs_paint();
        return *this;
    }
    /// @brief 是否启用交互。
    /// @return 启用为 true（默认）。
    [[nodiscard]] auto enabled() const -> bool { return enabled_; }

    /// @brief 静态描述符：选中序号与各可配颜色/字号/圆角/启用属性，事件 on_change。
    /// @return SegmentedControl 的组件描述符。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        return WidgetDescriptor{
            .name = "SegmentedControl",
            .properties =
                {
                    {.name = "selected",
                     .type = "int",
                     .default_value = "0",
                     .required = false,
                     .note = "Selected index",
                     .json_type = "integer",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "active_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::primary>(),
                     .required = false,
                     .note = "Selected segment fill color (defaults to theme primary)",
                     .json_type = "array"},
                    {.name = "text_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::on_surface>(),
                     .required = false,
                     .note = "Unselected segment text color (defaults to theme on_surface)",
                     .json_type = "array"},
                    {.name = "selected_text_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::on_primary>(),
                     .required = false,
                     .note = "Selected segment text color (defaults to theme on_primary)",
                     .json_type = "array"},
                    {.name = "border_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::outline_variant>(),
                     .required = false,
                     .note = "Outer frame border color (defaults to theme outline_variant)",
                     .json_type = "array"},
                    {.name = "font_size",
                     .type = "float",
                     .default_value = "type_scale.body_medium",
                     .required = false,
                     .note = "Font size (pt; follows the theme body type scale when unset)",
                     .json_type = "number",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "box_height",
                     .type = "float",
                     .default_value = theme_token_expr<&ControlMetrics::control_height>(),
                     .required = false,
                     .note = "Box height (dp; follows theme control_height when unset)",
                     .json_type = "number",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "corner_radius",
                     .type = "float",
                     .default_value = "6.0",
                     .required = false,
                     .note = "Outer frame corner radius (dp)",
                     .json_type = "number",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "enabled",
                     .type = "bool",
                     .default_value = "true",
                     .required = false,
                     .note = "Interactive (greyed out when disabled)",
                     .json_type = "boolean"},
                    {.name = "width",
                     .type = "Length",
                     .default_value = "auto",
                     .required = false,
                     .note = "",
                     .json_type = "array"},
                    {.name = "height",
                     .type = "Length",
                     .default_value = "auto",
                     .required = false,
                     .note = "",
                     .json_type = "array"},
                    {.name = "show",
                     .type = "bool",
                     .default_value = "true",
                     .required = false,
                     .note = "",
                     .json_type = "boolean"},
                },
            .events = {"on_change"},
            .children_policy = "none",
            .examples = {R"(au::SegmentedControl({"Day", "Week", "Month"}, 0))"},
        };
    }
    /// @brief 实例描述符。
    /// @return 转发 describe_static()。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 收集信号视图；本控件无外露信号（on_change 为回调）。
    /// @param out 输出容器（未使用）。
    auto collect_signals([[maybe_unused]] StateSink &out) -> void override {}

    /// @brief 左键按下时按各段实测宽度定位命中段：切换选中并触发 on_change；禁用态吞掉事件不切换。
    /// @param e 鼠标事件（读取局部坐标与动作，回写 is_handled）。
    auto on_pointer_event(MouseEvent &e) -> void override {
        if (!enabled_) {
            e.is_handled = true;  // 禁用态吞掉点击（不冒泡），不切换
            return;
        }
        if (e.action == MouseAction::Press && e.button == MouseButton::Left) {
            const Font f{
                .family = layout_font_family_,
                .size_pt = layout_font_size_};  // 本路径没有 BuildContext：用布局/绘制期解好的字号与族名，与量宽同源
            float x = 0.0F;
            for (size_t i = 0; i < segments_.size(); ++i) {
                const float sw = render::FontEngine::measure_width(segments_[i], f) + 24.0F;
                if (e.local_position.x >= x && e.local_position.x < x + sw) {
                    if (std::cmp_not_equal(selected_, i)) {
                        selected_ = static_cast<int>(i);
                        if (on_change_) {
                            on_change_(selected_);
                        }
                        if (on_change_key_) {
                            on_change_key_(option_key(selected_), selected_);
                        }
                        mark_needs_paint();
                    }
                    break;
                }
                x += sw;
            }
            e.is_handled = true;
        }
    }

    /// @brief 序列化选中序号、分段列表与各可配样式属性；先链入基类通用属性。
    /// @param props 输出 JSON 对象。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);
        props.set("selected", selected_);
        Json segs = Json::array();
        for (const auto &s : segments_) {
            segs.push_back(s);
        }
        props.set("segments", segs);
        if (active_color_.has_value()) {
            props.set("active_color", color_to_json(*active_color_));  // 未设置不输出：保留「跟随主题」语义
        }
        if (text_color_.has_value()) {
            props.set("text_color", color_to_json(*text_color_));  // 未设置不输出：保留「跟随主题」语义
        }
        if (selected_text_color_.has_value()) {
            props.set("selected_text_color",
                      color_to_json(*selected_text_color_));  // 未设置不输出：保留「跟随主题」语义
        }
        if (border_color_.has_value()) {
            props.set("border_color", color_to_json(*border_color_));  // 未设置不输出：保留「跟随主题」语义
        }
        // 字号「只写意图」：缺键 ≡ 未表态 ≡ 取主题字阶正文档（旧 JSON 里显式的 14.0 仍逐字复原）
        if (font_size_.has_value()) {
            props.set("font_size", *font_size_);
        }
        // 盒高「只写意图」：缺键 ≡ 未表态 ≡ 取主题 controls.control_height
        if (box_height_.has_value()) {
            props.set("box_height", *box_height_);
        }
        props.set("corner_radius", corner_radius_);
        props.set("enabled", Json{enabled_});
    }

    /// @brief 从 JSON 恢复选中序号、分段列表与各样式属性；缺失键保持当前值，先链入基类。
    /// @param props 输入 JSON 对象。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        if (props.contains("selected")) {
            selected_ = props.at("selected")->as_or<std::int32_t>(0);
        }
        if (props.contains("segments")) {
            const auto *arr = props.at("segments");
            if (arr != nullptr && arr->is_array()) {
                segments_.clear();
                segment_sources_.clear();  // JSON 只承载字面文本：回填后不再按旧词条源刷新
                for (const auto &s : *arr) {
                    segments_.push_back(s.as_or<std::string>(""));
                }
            }
        }
        if (props.contains("active_color")) {
            active_color_ = json_to_color(*props.at("active_color"));
        }
        if (props.contains("text_color")) {
            text_color_ = json_to_color(*props.at("text_color"));
        }
        if (props.contains("selected_text_color")) {
            selected_text_color_ = json_to_color(*props.at("selected_text_color"));
        }
        if (props.contains("border_color")) {
            border_color_ = json_to_color(*props.at("border_color"));
        }
        if (props.contains("font_size")) {
            const auto s = props.at("font_size")->as_or<float>(0.0F);
            font_size_ = s > 0.0F ? std::optional<float>{s} : std::nullopt;  // 非法值 ⇒ 退出表态，回落主题字阶
        }
        if (props.contains("box_height")) {
            const auto h = props.at("box_height")->as_or<float>(0.0F);
            box_height_ = h > 0.0F ? std::optional<float>{h} : std::nullopt;  // 非法值 ⇒ 退出表态，回落主题令牌
        }
        if (props.contains("corner_radius")) {
            corner_radius_ = props.at("corner_radius")->as_or<float>(0.0F);
        }
        if (props.contains("enabled")) {
            enabled_ = props.at("enabled")->as_or<bool>(false);
        }
    }

  private:
    /// @brief 把词条列表解析为当前区域文本列表。
    /// @param segments 词条分段列表。
    /// @return 等长字面文本列表。
    static auto resolve_segments(const std::vector<LocalizedString> &segments) -> std::vector<std::string> {
        std::vector<std::string> out;
        out.reserve(segments.size());
        for (const auto &s : segments) {
            out.push_back(s.resolve(&default_catalog(), Locale{}));
        }
        return out;
    }

  protected:
    /// @brief 按当前作用域刷新显示文本（持有词条源时）。
    /// @param ctx 构建上下文：提供 locale 与词表作用域。
    auto sync_display_segments(const BuildContext &ctx) -> void {
        if (segment_sources_.size() != segments_.size()) {
            return;
        }
        for (std::size_t i = 0; i < segments_.size(); ++i) {
            segments_[i] = resolve_display_text(segment_sources_[i], ctx);
        }
    }

    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        sync_display_segments(ctx);
        layout_font_size_ =
            effective_font_size(ctx);  // 命中路径没有 BuildContext，按这份缓存取值（见 layout_font_size_）
        layout_font_family_ = inherit_font_family(ctx);
        const Font f{.family = inherit_font_family(ctx), .size_pt = layout_font_size_};
        // 分段条主框高：显式表态优先，未表态跟随主题 control_height（与 TextInput / Dropdown 同一令牌档）。
        const float seg_h = box_height_.value_or(inherit_theme(ctx).controls.control_height);
        float total_w = 0.0F;
        for (const auto &s : segments_) {
            total_w += render::FontEngine::measure_width(s, f) + 24.0F;
        }
        return c.constrain(Size{.width = total_w, .height = seg_h});
    }

    /// @brief 绘制分段条：显式色优先、否则跟随主题 primary，禁用态灰化；圆角裁剪内逐段绘制并补外框。
    /// @param p 绘制器。
    /// @param bounds 本控件的全局矩形。
    /// @param ctx 构建上下文（用于解析主题色）。
    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        // 每帧必过的主写入点：`on_layout` 在布局缓存命中时整段被跳过，不可作为唯一写入点。
        sync_display_segments(ctx);
        layout_font_size_ = effective_font_size(ctx);
        layout_font_family_ = inherit_font_family(ctx);
        const Font f{.family = inherit_font_family(ctx), .size_pt = layout_font_size_};
        // 状态色解析：显式设置优先，否则跟随主题角色；禁用态统一灰化。
        Color accent = active_color_.value_or(inherit_theme(ctx).roles.primary);
        Color text = text_color_.value_or(inherit_theme(ctx).roles.on_surface);
        Color sel_text = selected_text_color_.value_or(inherit_theme(ctx).roles.on_primary);
        Color border = border_color_.value_or(inherit_theme(ctx).roles.outline_variant);
        if (!enabled_) {
            const auto &roles = inherit_theme(ctx).roles;
            accent = roles.outline;
            text = roles.outline;
            sel_text = roles.surface_container_lowest;
            border = roles.outline_variant;
        }
        // 外框（圆角裁剪保证选中段填充不溢出圆角）
        if (corner_radius_ > 0.0F) {
            p.push_clip_rounded(bounds, corner_radius_);
        }
        float x = bounds.origin.x;
        for (size_t i = 0; i < segments_.size(); ++i) {
            const float sw = render::FontEngine::measure_width(segments_[i], f) + 24.0F;
            const Rect seg{.origin = Point{.x = x, .y = bounds.origin.y},
                           .size = Size{.width = sw, .height = bounds.size.height}};
            paint_segment(p, i, seg, std::cmp_equal(i, selected_), f, accent, text, sel_text);
            x += sw;
        }
        if (corner_radius_ > 0.0F) {
            p.pop_clip();
        }
        if (corner_radius_ > 0.0F) {
            p.draw_rounded_border(bounds, corner_radius_, 1.0F, border);
        } else {
            p.draw_rect(bounds, border);
        }
    }

    /// @brief 继承扩展点：绘制单个分段（选中填充强调色，未选中透明）。
    /// @param p 绘制器。
    /// @param index 分段下标。
    /// @param seg 分段矩形（全局坐标）。
    /// @param selected 该段是否选中。
    /// @param f 文本字体。
    /// @param accent 选中段的填充色。
    /// @param text 未选中段文本色。
    /// @param sel_text 选中段文本色。
    virtual auto paint_segment(Painter &p, size_t index, const Rect &seg, bool selected, const Font &f, Color accent,
                               Color text, Color sel_text) -> void {
        if (selected) {
            p.fill_rect(seg, accent);
        }
        // 绘制分段文本：左右各 12dp、上方 6dp 内缩，颜色按选中态取 sel_text / text。
        p.draw_text(Rect{.origin = Point{.x = seg.origin.x + 12.0F, .y = seg.origin.y + 6.0F},
                         .size = Size{.width = seg.size.width - 24.0F, .height = seg.size.height}},
                    segments_[index], f, selected ? sel_text : text);
    }

    /// @brief 分段绘制数据成员区起点；紧邻下方为区间式豁免起点，抑制成员可见性命名告警。
    /// NOLINTBEGIN(*-non-private-member-variables-in-classes)
    std::vector<std::string> segments_;
    std::vector<LocalizedString> segment_sources_;  ///< 词条源；空 = 字面分段，非空时与 segments_ 等长
    std::vector<std::string> option_keys_;  ///< 显式稳定键；短表按缺省规则补齐
    /// @brief 当前选中段序号（0 起）。
    int selected_ = 0;
    /// @brief 选中变化回调（可空；调用时传入新序号）。
    std::function<void(int)> on_change_;
    std::function<void(const std::string &, int)> on_change_key_;  ///< 携带稳定键的选中回调
    std::optional<Color> active_color_;  ///< 选中段填充色；空 = 跟随主题 primary
    std::optional<Color> text_color_;  ///< 未选中段文本色；空 = 跟随主题 on_surface
    std::optional<Color> selected_text_color_;  ///< 选中段文本色；空 = 跟随主题 on_primary
    std::optional<Color> border_color_;  ///< 外框边框色；空 = 跟随主题 outline_variant
    std::optional<float> font_size_;  ///< 字号 pt；空 = 跟随主题字阶正文档 `type_scale.body_medium`
    std::optional<float> box_height_;  ///< 主框高度表态位（dp）；空 = 跟随主题 `controls.control_height`
    float corner_radius_ = 6.0F;  ///< 外框圆角半径 dp；0 = 直角
    bool enabled_ = true;  ///< 禁用态灰化并忽略点击
    float layout_font_size_ =
        TypeScale{}.body_medium.size_pt;  ///< 布局/绘制期解出的字号（pt）：供无 ctx 的命中路径复用
    std::string layout_font_family_;  ///< 布局/绘制期解出的族名：供无 ctx 的命中路径与字号同源
    // NOLINTEND(*-non-private-member-variables-in-classes)
};

}  // namespace aurora
