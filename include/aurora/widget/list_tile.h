#pragma once

#include <functional>
#include <optional>
#include <string>
#include <utility>

#include "aurora/core/color.h"
#include "aurora/core/types.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/painter.h"
#include "aurora/theming/theme.h"
#include "aurora/theming/theme_scope.h"
#include "aurora/theming/type_scale.h"
#include "aurora/widget/widget.h"

namespace aurora {

/// @brief 列表行原语：图标 + 主文 + 次文 + 尾部文本 + 选中态。
///
/// 只负责布局、绘制与无障碍语义，不做数据源与选择算法；角色为 `ListItem`，
/// 声明 `Select` 动作并由 `perform_accessibility_action` 切换选中态。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
class ListTile : public LeafWidget {
  public:
    ListTile() = default;

    /// @brief 构造列表行。
    /// @param title 主文（无障碍默认名）。
    /// @param subtitle 次文（可空）。
    explicit ListTile(std::string title, std::string subtitle = {})
        : title_(std::move(title)), subtitle_(std::move(subtitle)) {}

    /// @brief 类型名。
    /// @return 静态字符串 "ListTile"。
    [[nodiscard]] auto type_name() const -> const char * override { return "ListTile"; }

    /// @brief 列表行语义角色。
    /// @return 恒为 `AccessibilityRole::ListItem`。
    [[nodiscard]] auto accessibility_role() const -> AccessibilityRole override { return AccessibilityRole::ListItem; }

    /// @brief 列表行可聚焦、可点击激活、可选中。
    /// @return `Focus | Click | Select`。
    [[nodiscard]] auto accessibility_actions() const -> AccessibilityAction override {
        return AccessibilityAction::Focus | AccessibilityAction::Click | AccessibilityAction::Select;
    }

    /// @brief 列表行作为点击目标消费指针点击。
    /// @return 恒为 true。
    [[nodiscard]] auto wants_click() const -> bool override { return true; }

    /// @brief 激活列表行：切换选中态并触发回调。
    auto activate() -> void override { set_selected(!selected_); }

    /// @brief 无障碍状态：填充选中位。
    /// @return `selected` 与当前选中态一致的状态集。
    [[nodiscard]] auto accessibility_state() const -> AccessibilityState override {
        return AccessibilityState{.selected = selected_};
    }

    /// @brief 无障碍名：默认取主文。
    /// @return 主文文本。
    [[nodiscard]] auto accessibility_label() const -> std::string override { return title_; }

    /// @brief 执行无障碍动作：选中态经 `Select` 切换并回调。
    /// @param req 动作请求。
    /// @return 命中 `Select` 时 true，否则交基类。
    auto perform_accessibility_action(const AccessibilityActionRequest &req) -> bool override {
        if (req.action == AccessibilityAction::Select) {
            set_selected(!selected_);
            return true;
        }
        return LeafWidget::perform_accessibility_action(req);
    }

    /// @brief 读取主文。
    /// @return 主文常引用。
    [[nodiscard]] auto title() const -> const std::string & { return title_; }
    /// @brief 读取次文。
    /// @return 次文常引用。
    [[nodiscard]] auto subtitle() const -> const std::string & { return subtitle_; }
    /// @brief 读取尾部文本。
    /// @return 尾部文本常引用。
    [[nodiscard]] auto trailing() const -> const std::string & { return trailing_; }
    /// @brief 读取前置图标字形。
    /// @return 前置字形常引用。
    [[nodiscard]] auto leading() const -> const std::string & { return leading_; }
    /// @brief 读取选中态。
    /// @return 选中为 true。
    [[nodiscard]] auto is_selected() const -> bool { return selected_; }

    /// @brief 设置主文（链式）。
    /// @param v 新主文。
    /// @return 自身引用。
    auto set_title(std::string v) -> ListTile & {
        title_ = std::move(v);
        mark_needs_layout();
        mark_needs_paint();
        return *this;
    }
    /// @brief 设置次文（链式）。
    /// @param v 新次文。
    /// @return 自身引用。
    auto set_subtitle(std::string v) -> ListTile & {
        subtitle_ = std::move(v);
        mark_needs_layout();
        mark_needs_paint();
        return *this;
    }
    /// @brief 设置前置图标字形（链式）。
    /// @param v 新字形。
    /// @return 自身引用。
    auto set_leading(std::string v) -> ListTile & {
        leading_ = std::move(v);
        mark_needs_layout();
        mark_needs_paint();
        return *this;
    }
    /// @brief 设置尾部文本（链式）。
    /// @param v 新尾部文本。
    /// @return 自身引用。
    auto set_trailing(std::string v) -> ListTile & {
        trailing_ = std::move(v);
        mark_needs_layout();
        mark_needs_paint();
        return *this;
    }
    /// @brief 设置选中态（链式）；变化时触发回调。
    /// @param v 目标选中态。
    /// @return 自身引用。
    auto set_selected(bool v) -> ListTile & {
        if (selected_ != v) {
            selected_ = v;
            mark_needs_paint();
            if (on_selected_change_) {
                on_selected_change_(selected_);
            }
        }
        return *this;
    }
    /// @brief 设置选中态变化回调（链式）。
    /// @param cb 新回调：入参为新选中态。
    /// @return 自身引用。
    auto set_on_selected_change(std::function<void(bool)> cb) -> ListTile & {
        on_selected_change_ = std::move(cb);
        return *this;
    }

    /// @brief 静态描述符（运行时自描述）。
    /// @return `ListTile` 的属性、事件与子策略描述表。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        return WidgetDescriptor{
            .name = "ListTile",
            .properties =
                {
                    {.name = "title",
                     .type = "string",
                     .default_value = "\"\"",
                     .required = false,
                     .note = "Primary text and default accessible name",
                     .json_type = "string"},
                    {.name = "subtitle",
                     .type = "string",
                     .default_value = "\"\"",
                     .required = false,
                     .note = "Secondary text",
                     .json_type = "string"},
                    {.name = "leading",
                     .type = "string",
                     .default_value = "\"\"",
                     .required = false,
                     .note = "Leading icon glyph",
                     .json_type = "string"},
                    {.name = "trailing",
                     .type = "string",
                     .default_value = "\"\"",
                     .required = false,
                     .note = "Trailing text or glyph",
                     .json_type = "string"},
                    {.name = "selected",
                     .type = "bool",
                     .default_value = "false",
                     .required = false,
                     .note = "Selected state",
                     .json_type = "boolean"},
                },
            .events = {"on_selected_change"},
            .children_policy = "none",
        };
    }

    /// @brief 实例侧描述入口。
    /// @return 与 `describe_static()` 相同的描述符。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 序列化自有属性。
    /// @param props 输出属性对象。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);
        props.set("title", title_);
        props.set("subtitle", subtitle_);
        props.set("leading", leading_);
        props.set("trailing", trailing_);
        props.set("selected", Json{selected_});
    }

    /// @brief 从属性对象回填自有属性。
    /// @param props 序列化属性对象；缺失键保留现值。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        if (props.contains("title")) {
            title_ = props.at("title")->as_or<std::string>("");
        }
        if (props.contains("subtitle")) {
            subtitle_ = props.at("subtitle")->as_or<std::string>("");
        }
        if (props.contains("leading")) {
            leading_ = props.at("leading")->as_or<std::string>("");
        }
        if (props.contains("trailing")) {
            trailing_ = props.at("trailing")->as_or<std::string>("");
        }
        if (props.contains("selected")) {
            selected_ = props.at("selected")->as_or<bool>(false);
        }
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        const Font f{.family = inherit_font_family(ctx), .size_pt = inherit_theme(ctx).type_scale.body_medium.size_pt};
        const Font small{.family = inherit_font_family(ctx),
                         .size_pt = inherit_theme(ctx).type_scale.body_small.size_pt};
        float w = padding_ * 2.0F;
        if (!leading_.empty()) {
            w += f.size_pt + gap_;
        }
        w += render::FontEngine::measure_width(title_, f);
        if (!subtitle_.empty()) {
            w = std::max(w, (padding_ * 2.0F) + render::FontEngine::measure_width(subtitle_, small));
        }
        if (!trailing_.empty()) {
            w += gap_ + render::FontEngine::measure_width(trailing_, small);
        }
        const float h =
            render::FontEngine::measure_height(f) + render::FontEngine::measure_height(small) + (padding_ * 2.0F);
        return c.constrain(Size{.width = w, .height = h});
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        const auto &roles = inherit_theme(ctx).roles;
        if (selected_) {
            p.draw_rect(bounds, roles.primary.with_alpha(24));
        }
        const Font f{.family = inherit_font_family(ctx), .size_pt = inherit_theme(ctx).type_scale.body_medium.size_pt};
        const Font small{.family = inherit_font_family(ctx),
                         .size_pt = inherit_theme(ctx).type_scale.body_small.size_pt};
        float x = bounds.origin.x + padding_;
        const float title_h = render::FontEngine::measure_height(f);
        if (!leading_.empty()) {
            p.draw_text(Rect{.origin = Point{.x = x, .y = bounds.origin.y + padding_},
                             .size = Size{.width = f.size_pt, .height = title_h}},
                        leading_, f, roles.on_surface_variant);
            x += f.size_pt + gap_;
        }
        const float tw = render::FontEngine::measure_width(title_, f);
        p.draw_text(Rect{.origin = Point{.x = x, .y = bounds.origin.y + padding_},
                         .size = Size{.width = tw, .height = title_h}},
                    title_, f, roles.on_surface);
        if (!subtitle_.empty()) {
            p.draw_text(Rect{.origin = Point{.x = x, .y = bounds.origin.y + padding_ + title_h},
                             .size = Size{.width = render::FontEngine::measure_width(subtitle_, small),
                                          .height = render::FontEngine::measure_height(small)}},
                        subtitle_, small, roles.on_surface_variant);
        }
        if (!trailing_.empty()) {
            const float w = render::FontEngine::measure_width(trailing_, small);
            p.draw_text(Rect{.origin = Point{.x = bounds.origin.x + bounds.size.width - padding_ - w,
                                             .y = bounds.origin.y + padding_},
                             .size = Size{.width = w, .height = render::FontEngine::measure_height(small)}},
                        trailing_, small, roles.on_surface_variant);
        }
    }

  private:
    std::string title_;
    std::string subtitle_;
    std::string leading_;
    std::string trailing_;
    bool selected_ = false;
    std::function<void(bool)> on_selected_change_;
    float padding_ = 8.0F;
    float gap_ = 8.0F;
};

}  // namespace aurora
