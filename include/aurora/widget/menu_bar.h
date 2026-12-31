#pragma once

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/menu.h"
#include "aurora/core/color.h"
#include "aurora/core/font.h"
#include "aurora/i18n/locale.h"
#include "aurora/i18n/localized_string.h"
#include "aurora/i18n/message_catalog.h"  // default_catalog：词条工厂构造期的缺省档回落
#include "aurora/render/font_engine.h"
#include "aurora/render/painter.h"
#include "aurora/theming/theme.h"
#include "aurora/theming/theme_scope.h"  // inherit_theme：未显式设色时取主题角色
#include "aurora/widget/descriptor.h"
#include "aurora/widget/props_io.h"  // color_to_json / json_to_color
#include "aurora/widget/provider.h"  // resolve_display_text：布局期按作用域刷新标题
#include "aurora/widget/widget.h"

namespace aurora {

/// @brief 顶级菜单：菜单名 + 菜单项列表（复用 app/menu.h 的 MenuItem）。
struct Menu {
    std::string title;  ///< 顶级菜单名（如 "File"；`title_source` 有效时由自绘菜单栏按当前 locale 刷新）
    std::vector<MenuItem> items;  ///< 下拉菜单项
    std::string id;  ///< 稳定标识（可空；自绘路径忽略，供原生菜单桥按标识路由点击）
    /// @brief 标题词条源；字面构造时无效，自绘菜单栏布局期据此刷新 `title`。
    LocalizedString title_source;
    /// @brief 是否持有标题词条源（字面构造 / JSON 回填后清除）。
    bool has_title_source = false;

    /// @brief 以词条构造顶级菜单（持有标题词条源，自绘菜单栏布局期解析；投影口径按当前 locale 解析）。
    /// @param title_text 标题词条。
    /// @param menu_items 下拉菜单项。
    /// @param menu_id 稳定标识（可空）。
    /// @return 持有标题词条源的顶级菜单；title 先以缺省目录回落解析（真 locale 以布局期刷新为准）。
    static auto localized(LocalizedString title_text, std::vector<MenuItem> menu_items, const std::string &menu_id = "")
        -> Menu {
        Menu menu;
        menu.title = title_text.resolve(&default_catalog(), Locale{});  // 未布局时的缺省档回落。
        menu.title_source = std::move(title_text);
        menu.has_title_source = true;
        menu.items = std::move(menu_items);
        menu.id = menu_id;
        return menu;
    }
};

/// @brief 声明式菜单栏：自绘跨平台实现。
///
/// 顶部一行顶级菜单，点击展开下拉；点击菜单项触发回调并收起；
/// 点击其他区域收起。自绘实现对 Headless/GLFW/Win32 全部可用；
/// Win32 原生 HMENU 映射作为后续增强（当前统一自绘保证行为一致）。
///
/// 对标 Qt `QMenuBar`/`QMenu`、WPF `Menu`/`MenuItem`。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
///
class MenuBar : public Widget {
  public:
    MenuBar() = default;
    /// @brief 构造：以给定顶级菜单列表初始化菜单栏。
    /// @param menus 顶级菜单列表（标题 + 下拉菜单项），移动存入 menus_；列表顺序即菜单栏从左到右的排布序。
    explicit MenuBar(std::vector<Menu> menus) : menus_(std::move(menus)) {}

    /// @brief 控件类型名。
    /// @return 静态字符串 "MenuBar"。
    [[nodiscard]] auto type_name() const -> const char * override { return "MenuBar"; }

    /// @brief 菜单栏语义为列表容器。
    /// @return 恒为 `AccessibilityRole::List`。
    [[nodiscard]] auto accessibility_role() const -> AccessibilityRole override { return AccessibilityRole::List; }

    /// @brief 运行时自描述：声明 bar_height / open_menu 属性键与示例。
    /// @return 属性键、示例组成的静态描述符（子策略 none，下拉为覆盖绘制）。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        return WidgetDescriptor{
            .name = "MenuBar",
            .properties =
                {
                    {.name = "bar_height",
                     .type = "float",
                     .default_value = "28.0",
                     .required = false,
                     .note = "Menu bar height (dp)",
                     .json_type = "number",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "open_menu",
                     .type = "int",
                     .default_value = "-1",
                     .required = false,
                     .note = "Currently open menu index (-1 = none)",
                     .json_type = "integer"},
                    {.name = "text_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::on_surface>(),
                     .required = false,
                     .note = "Menu item text color (follows theme on_surface when enabled, "
                             "on_surface_variant when disabled; explicit value wins)",
                     .json_type = "array"},
                },
            .events = {},
            .children_policy = "none",
            .examples = {R"(au::MenuBar({ {"File", {au::MenuItem{"Open", fn}}} }))"},
        };
    }
    /// @brief 实例自描述：复用 describe_static（菜单内容为运行时状态，不入描述符）。
    /// @return 本控件的 WidgetDescriptor。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 菜单栏不持有细粒度信号：菜单表与展开序号经命令式接口改动并直接标记重绘/重排。
    auto collect_signals(StateSink & /*out*/) -> void override {}

    /// @brief 顶级菜单数量。
    /// @return 已注册菜单表的长度。
    [[nodiscard]] auto menu_count() const -> std::size_t { return menus_.size(); }
    /// @brief 当前展开的顶级菜单序号。
    /// @return 展开态为其下标，无展开时为 -1。
    [[nodiscard]] auto open_menu() const -> int { return open_; }
    /// @brief 是否存在展开的下拉。
    /// @return open_ >= 0 时为 true。
    [[nodiscard]] auto is_open() const -> bool { return open_ >= 0; }

    /// @brief 展开指定顶级菜单（越界忽略；-1 收起）。
    /// @param index [in] 顶级菜单序号；-1 收起；越界（< -1 或 >= menu_count()）时忽略不改状态。
    auto open(int index) -> void {
        if (index >= -1 && std::cmp_less(index, menus_.size())) {
            open_ = index;
            mark_needs_paint();
        }
    }

    /// @brief 收起下拉。
    auto close() -> void { open(-1); }

    /// @brief 追加顶级菜单。
    /// @param menu [in] 待追加的菜单（移动存入菜单表），追加后标记重排。
    auto add_menu(Menu menu) -> void {
        menus_.push_back(std::move(menu));
        mark_needs_layout();
    }

    /// @brief 设置菜单栏高度（链式）。
    /// @param h [in] 高度 dp；非正值回退默认 28.0。
    /// @return 引用自身，便于链式调用。
    auto set_bar_height(float h) -> MenuBar & {
        bar_height_ = h > 0.0F ? h : 28.0F;
        return *this;
    }
    /// @brief 当前菜单栏高度。
    /// @return 高度 dp（默认 28.0）。
    [[nodiscard]] auto bar_height() const -> float { return bar_height_; }

    /// @brief 设置菜单项文字色（链式）。
    /// @param c 菜单项文字色；写入 `text_color_`，覆盖主题回退（启用/禁用态统一取该值）。
    /// @return 引用自身，便于链式调用。
    auto set_text_color(Color c) -> MenuBar & {
        text_color_ = c;
        return *this;
    }

    /// @brief 解析下拉菜单项生效文字色：未显式设色时经 ctx 取主题角色
    ///        （启用 → `on_surface`，禁用 → `on_surface_variant`；ThemeScope 换肤即生效），
    ///        显式设色优先（且忽略启用/禁用分支）。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @param item_enabled 菜单项是否启用（禁用态取 `on_surface_variant`）。
    /// @return 生效文字色。
    [[nodiscard]] auto resolve_item_text_color(const BuildContext &ctx, bool item_enabled) const -> Color {
        if (text_color_.has_value()) {
            return *text_color_;
        }
        const auto &roles = inherit_theme(ctx).roles;
        return item_enabled ? roles.on_surface : roles.on_surface_variant;
    }

    /// @brief 点击交互：栏上点击展开/切换；下拉内点击触发菜单项；其他区域收起。
    /// @param e [in] 鼠标事件；仅消费 Press（命中后置 is_handled），非 Press 转交基类。
    auto on_pointer_event(MouseEvent &e) -> void override {
        if (e.action != MouseAction::Press) {
            Widget::on_pointer_event(e);
            return;
        }
        // 1) 点击菜单栏：展开/收起对应顶级菜单
        if (e.local_position.y < bar_height_) {
            float x = 0.0F;
            for (std::size_t i = 0; i < menus_.size(); ++i) {
                const float w = title_width(i);
                if (e.local_position.x >= x && e.local_position.x < x + w) {
                    open_ = std::cmp_equal(open_, i) ? -1 : static_cast<int>(i);
                    mark_needs_paint();
                    e.is_handled = true;
                    return;
                }
                x += w;
            }
            // 栏上空白：收起
            close();
            e.is_handled = true;
            return;
        }
        // 2) 下拉展开中：命中菜单项则触发
        if (is_open()) {
            const Rect drop = dropdown_bounds();
            if (drop.contains(e.local_position)) {
                const int item_idx = static_cast<int>((e.local_position.y - drop.origin.y) / AURORA_ITEM_HEIGHT);
                const auto &items = menus_[static_cast<std::size_t>(open_)].items;
                if (item_idx >= 0 && std::cmp_less(item_idx, items.size())) {
                    const MenuItem &item = items[static_cast<std::size_t>(item_idx)];
                    if (!item.separator && item.enabled && item.on_click) {
                        item.on_click();
                    }
                }
                close();
                e.is_handled = true;
                return;
            }
            // 下拉外点击：收起（消费本次点击）
            close();
            e.is_handled = true;
            return;
        }
        Widget::on_pointer_event(e);
    }

    /// @brief 菜单栏需要点击命中：展开/收起与菜单项触发均依赖鼠标 Press 链路。
    /// @return 恒为 true。
    [[nodiscard]] auto wants_click() const -> bool override { return true; }

    /// @brief 当前展开下拉的全局盒（局部坐标，相对本控件原点）。
    /// @return 未展开时为空 Rect；展开时 x 累加前序标题宽度、y 从栏底起，宽固定 180dp、
    ///         高 = 菜单项数 * 26dp（等分行命中即按此高度换算序号）。
    [[nodiscard]] auto dropdown_bounds() const -> Rect {
        if (!is_open()) {
            return Rect{};
        }
        float x = 0.0F;
        for (int i = 0; i < open_; ++i) {
            x += title_width(static_cast<std::size_t>(i));
        }
        const auto &items = menus_[static_cast<std::size_t>(open_)].items;
        const float h = static_cast<float>(items.size()) * AURORA_ITEM_HEIGHT;
        return Rect{.origin = Point{.x = x, .y = bar_height_},
                    .size = Size{.width = AURORA_DROPDOWN_WIDTH, .height = h}};
    }

    /// @brief 下拉浮层矩形（本地坐标）的唯一来源：未展开为 `std::nullopt`。
    ///
    /// `extra_hit_box()`（派发入口）与 `on_hit_test()`（兼容入口）共用它，杜绝两入口判定分叉。
    /// @return 展开态为 `dropdown_bounds()`；未展开为 `std::nullopt`。
    [[nodiscard]] auto flyout_box() const -> std::optional<Rect> {
        return is_open() ? std::optional<Rect>{dropdown_bounds()} : std::nullopt;
    }

    /// @brief 追加命中盒：展开态的下拉浮层（画在栏下方、自身布局盒之外）。
    ///
    /// 浮层是覆盖绘制：不占布局，祖先下降前的包含闸只看布局盒，故浮层区域必须在此声明
    /// 才会被闸并入命中链——判据只写在 `on_hit_test` 里对真实派发无效。
    /// @return 展开态为浮层矩形（本地坐标）；未展开为 `std::nullopt`。
    [[nodiscard]] auto extra_hit_box(const BuildContext & /*ctx*/, const Point & /*ancestor_offset*/) const
        -> std::optional<Rect> override {
        return flyout_box();
    }

    /// @brief 序列化栏高与顶级菜单标题列表（菜单项回调不可序列化，仅保留标题）。
    /// @param props [out] 写入的属性 JSON 对象（先叠加基类属性）。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);
        props.set("bar_height", bar_height_);
        Json titles = Json::array();
        for (const auto &m : menus_) {
            titles.push_back(m.title);
        }
        props.set("menu_titles", titles);
        // 菜单项文字色仅在显式设置时输出：保留「跟随主题角色」语义。
        if (text_color_.has_value()) {
            props.set("text_color", color_to_json(*text_color_));
        }
    }

    /// @brief 反序列化栏高与顶级菜单标题列表（菜单项回调不可序列化，仅保留标题）。
    /// @param props [in] 源属性 JSON 对象；缺键保留现值。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        if (props.contains("bar_height")) {
            bar_height_ = props.at("bar_height")->as_or<float>(28.0F);
        }
        if (props.contains("text_color")) {
            text_color_ = json_to_color(*props.at("text_color"));
        }
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        layout_font_family_ = inherit_font_family(ctx);
        // 持词条源的标题与菜单项按当前 locale 刷新（与 Chip 等展示属性同口径；飞出层与投影同源）。
        for (auto &m : menus_) {
            refresh_menu_texts(m, ctx);
        }
        // 菜单栏占满宽度、固定高度（下拉为覆盖绘制，不占布局）
        const float w = c.max.has_finite_width() ? c.max.width : 640.0F;
        return c.constrain(Size{.width = w, .height = bar_height_});
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        layout_font_family_ = inherit_font_family(ctx);
        const auto &roles = inherit_theme(ctx).roles;
        // 栏背景
        const Rect bar{.origin = bounds.origin, .size = Size{.width = bounds.size.width, .height = bar_height_}};
        p.fill_rect(bar, roles.surface_container_low);

        Font f;
        f.family = inherit_font_family(ctx);
        f.size_pt = 13.0F;

        // 顶级菜单标题
        float x = bounds.origin.x;
        for (std::size_t i = 0; i < menus_.size(); ++i) {
            const float w = title_width(i);
            const bool active = std::cmp_equal(i, open_);
            if (active) {
                p.fill_rect(Rect{.origin = Point{.x = x, .y = bounds.origin.y},
                                 .size = Size{.width = w, .height = bar_height_}},
                            roles.primary.with_alpha(40));
            }
            const Rect text_box{
                .origin = Point{.x = x + AURORA_TITLE_PADDING, .y = bounds.origin.y + 6.0F},
                .size = Size{.width = w - (AURORA_TITLE_PADDING * 2.0F), .height = bar_height_ - 12.0F}};
            // 顶级菜单标题恒为启用态：跟随主题文字角色（与下拉项同一套 resolver，
            // 未显式设色时取 on_surface，换肤即生效）。
            p.draw_text(text_box, menus_[i].title, f, resolve_item_text_color(ctx, true));
            x += w;
        }

        // 展开的下拉
        if (is_open()) {
            const Rect drop_local = dropdown_bounds();
            const Rect drop{
                .origin = Point{.x = bounds.origin.x + drop_local.origin.x, .y = bounds.origin.y + drop_local.origin.y},
                .size = drop_local.size};
            p.draw_shadow(drop, 0.0F, 2.0F, 8.0F, roles.shadow.with_alpha(48));
            p.fill_rect(drop, roles.surface_container_lowest);
            p.draw_rect(drop, roles.outline_variant);

            const auto &items = menus_[static_cast<std::size_t>(open_)].items;
            float y = drop.origin.y;
            for (const auto &item : items) {
                if (item.separator) {
                    const float mid = y + (AURORA_ITEM_HEIGHT * 0.5F);
                    p.fill_rect(Rect{.origin = Point{.x = drop.origin.x + 4.0F, .y = mid},
                                     .size = Size{.width = drop.size.width - 8.0F, .height = 1.0F}},
                                roles.outline_variant);
                } else {
                    const Color text_color = resolve_item_text_color(ctx, item.enabled);
                    const Rect text_box{
                        .origin = Point{.x = drop.origin.x + 10.0F, .y = y + 5.0F},
                        .size = Size{.width = drop.size.width - 20.0F, .height = AURORA_ITEM_HEIGHT - 10.0F}};
                    std::string label = item.label;
                    if (item.checkable && item.checked) {
                        label.insert(0, "v ");
                    }
                    p.draw_text(text_box, label, f, text_color);
                    // 快捷键提示右对齐（简化：绘制在右侧固定区）
                    if (!item.shortcut_text.empty()) {
                        const Rect sc_box{.origin = Point{.x = drop.origin.x + drop.size.width - 70.0F, .y = y + 5.0F},
                                          .size = Size{.width = 60.0F, .height = AURORA_ITEM_HEIGHT - 10.0F}};
                        p.draw_text(sc_box, item.shortcut_text, f, roles.on_surface_variant);
                    }
                }
                y += AURORA_ITEM_HEIGHT;
            }
        }
    }

    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext & /*ctx*/) -> Widget * override {
        // 栏区域 + 展开的下拉区域命中自身。
        // 「自身盒」分支与祖先下降闸同谓词：去掉原先额外的 `local.y < bar_height_` 严格比较，
        // 否则边界行（y == 栏高）上派发入口命中、兼容入口不命中（两入口分叉）。
        if (Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size}.contains(local)) {
            return this;
        }
        // 展开的下拉区：与追加命中盒同一份判据（浮层画在布局盒外，不要求点落在自身布局盒内）。
        if (const std::optional<Rect> drop = flyout_box(); drop.has_value() && drop->contains(local)) {
            return this;
        }
        return nullptr;
    }

    auto on_hit_test_chain(const Point & /*local*/, const Rect & /*bounds*/, const BuildContext & /*ctx*/)
        -> std::vector<HitNode> override {
        return {};  // 自身即最深命中（基类前置 this；覆盖区能否进链由祖先的闸决定）
    }

  private:
    static constexpr float AURORA_TITLE_PADDING = 10.0F;  ///< 顶级菜单标题左右内边距(dp)
    static constexpr float AURORA_ITEM_HEIGHT = 26.0F;  ///< 下拉菜单项行高(dp)
    static constexpr float AURORA_DROPDOWN_WIDTH = 180.0F;  ///< 下拉菜单宽度(dp)

    /// @brief 递归刷新持词条源的菜单项文案（当前 locale；语言热切换不重建控件即生效）。
    static auto refresh_item_texts(std::vector<MenuItem> &items, const BuildContext &ctx) -> void {
        for (auto &item : items) {
            if (item.has_label_source) {
                item.label = resolve_display_text(item.label_source, ctx);
            }
            refresh_item_texts(item.children, ctx);
        }
    }

    /// @brief 刷新一个顶级菜单的标题与各级菜单项文案（持词条源者按当前 locale 解析）。
    static auto refresh_menu_texts(Menu &menu, const BuildContext &ctx) -> void {
        if (menu.has_title_source) {
            menu.title = resolve_display_text(menu.title_source, ctx);
        }
        refresh_item_texts(menu.items, ctx);
    }

    /// @brief 顶级菜单标题宽度。
    [[nodiscard]] auto title_width(std::size_t i) const -> float {
        Font f;
        f.family = layout_font_family_;
        f.size_pt = 13.0F;
        return std::max(render::FontEngine::measure_width(menus_[i].title, f) + (AURORA_TITLE_PADDING * 2.0F), 40.0F);
    }

    std::string layout_font_family_;  ///< 布局/绘制期解出的族名：供无 ctx 的命中路径与字号同源
    std::vector<Menu> menus_;
    int open_ = -1;
    float bar_height_ = 28.0F;
    std::optional<Color> text_color_;  ///< 菜单项文字色；空 = 跟随主题（启用 on_surface / 禁用 on_surface_variant）
};

}  // namespace aurora
