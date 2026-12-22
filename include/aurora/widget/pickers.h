#pragma once

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/color.h"
#include "aurora/core/font.h"
#include "aurora/core/string_util.h"
#include "aurora/state/state.h"
#include "aurora/theming/theme.h"
#include "aurora/theming/theme_scope.h"  // inherit_theme：未显式设色时取主题角色
#include "aurora/widget/descriptor.h"
#include "aurora/widget/widget.h"

/// @brief Aurora UI 库顶层命名空间（本头承载日期 / 时间 / 颜色选择器控件）。
namespace aurora {

/// @brief 简单日期值（无时区语义；合法性由 Date::is_valid 检查）。
struct Date {
    int year = 2026;  ///< 日历年（无上下界校验；默认 2026）
    int month = 1;  ///< 1..12
    int day = 1;  ///< 1..31

    /// @brief 该年该月的天数（2 月按闰年规则取 29/28）。
    /// @param y 年份（公历）。
    /// @param m 月份（1..12）。
    /// @return 天数；m 越界（<1 或 >12）时为 0。
    [[nodiscard]] static auto days_in_month(int y, int m) -> int {
        static constexpr int aurora_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};  // NOLINT
        if (m < 1 || m > 12) {
            return 0;
        }
        if (m == 2) {
            const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
            return leap ? 29 : 28;
        }
        return aurora_days[m - 1];  // NOLINT
    }

    /// @brief 日期是否合法：月份落在 1..12，且日落在 1..当月天数。
    /// @return 合法为 true；越界（含闰年判定失败）为 false。
    [[nodiscard]] auto is_valid() const -> bool {
        return month >= 1 && month <= 12 && day >= 1 && day <= days_in_month(year, month);
    }

    /// @brief 格式化为 ISO 风格日期文本。
    /// @return "YYYY-MM-DD" 形式的字符串（零填充）。
    [[nodiscard]] auto to_string() const -> std::string {
        return internal::string_format("%04d-%02d-%02d", year, month, day);
    }

    /// @brief 逐年/逐月/逐日比较两个日期是否相等。
    /// @param o 对照日期。
    /// @return 三字段全等时为 true。
    auto operator==(const Date &o) const -> bool = default;
};

/// @brief 简单时刻值（24 小时制）。
struct TimeOfDay {
    int hour = 0;  ///< 0..23
    int minute = 0;  ///< 0..59

    /// @brief 时刻是否合法：hour 落在 0..23 且 minute 落在 0..59。
    /// @return 合法为 true。
    [[nodiscard]] auto is_valid() const -> bool { return hour >= 0 && hour <= 23 && minute >= 0 && minute <= 59; }

    /// @brief 格式化为 "HH:MM" 文本（零填充）。
    /// @return 时:分字符串。
    [[nodiscard]] auto to_string() const -> std::string { return internal::string_format("%02d:%02d", hour, minute); }

    /// @brief 逐年/逐月/逐日比较两个时刻是否相等。
    /// @param o 对照时刻。
    /// @return 两字段全等时为 true。
    auto operator==(const TimeOfDay &o) const -> bool = default;
};

/// @brief 日期选择器：月历网格选择。
///
/// 顶部年月导航（< 年月 >），下方 7 列日历网格；点击日期选中。
/// 对标 Qt `QDateEdit`+日历、Flutter `showDatePicker`、SwiftUI `DatePicker`。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
/// @note 类声明行隐式生成的拷贝/移动构造逐成员复制 std::function 回调 on_change_，而其拷贝与 operator()
/// 皆无 noexcept 规格 —— 即 .clang-tidy 记录在案的系统性假告警面。该隐式特成员按 [except.spec]
/// 本就是 potentially-throwing，抛出（bad_alloc 或宿主回调自身异常）沿栈交给复制方，本库回调路径
/// 刻意不做异常捕获（CODING_STANDARDS.md §2 生命周期回调条目）。
/// NOLINTNEXTLINE(bugprone-exception-escape)
class DatePicker : public Widget {
  public:
    /// @brief 默认构造：选中日为 Date 默认值（2026-01-01），视图年月即其初值。
    DatePicker() = default;
    /// @brief 以初始日期构造：仅当 initial 合法时作为选中值，否则保留默认日期。
    /// @param initial 初始选中日期。
    explicit DatePicker(Date initial) {
        if (initial.is_valid()) {
            selected_.set(initial);
        }
        view_year_ = selected_.get().year;
        view_month_ = selected_.get().month;
    }

    /// @brief 控件类型名（Inspector / 序列化路由用）。
    /// @return 静态字符串字面量 "DatePicker"，生命周期同程序。
    [[nodiscard]] auto type_name() const -> const char * override { return "DatePicker"; }

    /// @brief 静态自描述表：Inspector 元数据（属性/事件/不变量/示例）。
    /// @return WidgetDescriptor 静态描述表。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        return WidgetDescriptor{
            .name = "DatePicker",
            .properties =
                {
                    {.name = "year",
                     .type = "int",
                     .default_value = "2026",
                     .required = false,
                     .note = "Selected year",
                     .json_type = "integer"},
                    {.name = "month",
                     .type = "int",
                     .default_value = "1",
                     .required = false,
                     .note = "Selected month (1..12)",
                     .json_type = "integer",
                     .enum_values = {},
                     .min_value = "1",
                     .max_value = "12"},
                    {.name = "day",
                     .type = "int",
                     .default_value = "1",
                     .required = false,
                     .note = "Selected day",
                     .json_type = "integer",
                     .enum_values = {},
                     .min_value = "1",
                     .max_value = "31"},
                    {.name = "accent_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::primary>(),
                     .required = false,
                     .note = "Accent color (selected highlight, nav arrows, selected day)",
                     .json_type = "array"},
                    {.name = "text_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::on_surface>(),
                     .required = false,
                     .note = "Text color (title, unselected days)",
                     .json_type = "array"},
                    {.name = "background_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::surface>(),
                     .required = false,
                     .note = "Control background",
                     .json_type = "array"},
                    {.name = "border_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::on_surface_variant>(),
                     .required = false,
                     .note = "Control border",
                     .json_type = "array"},
                },
            .events = {"on_change"},
            .children_policy = "none",
            .invariants = {"month >= 1 && month <= 12", "day >= 1 && day <= 31"},
            .examples = {"au::DatePicker(au::Date{2026, 7, 25})"},
        };
    }
    /// @brief 实例级自描述：转发静态描述表。
    /// @return 与 describe_static() 相同的 WidgetDescriptor（属性/事件/不变量/示例）。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 收集本控件的响应式信号到构建面。
    /// @param out 输出收集向量（追加 selected_ 的基类指针）。
    auto collect_signals(StateSink &out) -> void override { out.push(selected_); }

    /// @brief 选中日期信号（可订阅）。
    /// @return selected_ 的引用。
    [[nodiscard]] auto selected() -> State<Date> & { return selected_; }
    /// @brief 当前选中日期快照。
    /// @return selected_.get()（默认 2026-01-01）。
    [[nodiscard]] auto selected_date() const -> Date { return selected_.get(); }
    /// @brief 月历视图所在年份。
    /// @return view_year_（随翻月导航变化）。
    [[nodiscard]] auto view_year() const -> int { return view_year_; }
    /// @brief 月历视图所在月份。
    /// @return view_month_（1..12，随翻月导航变化）。
    [[nodiscard]] auto view_month() const -> int { return view_month_; }

    // ---- 主题着色（未显式设色时跟随注入主题角色）----

    /// @brief 设置强调色（链式）；用于选中高亮、翻月箭头与选中日数字。
    /// @param c 强调色；缺省跟随主题 `primary`。
    /// @return DatePicker 引用（链式调用）。
    auto set_accent_color(Color c) -> DatePicker & {
        accent_color_ = c;
        return *this;
    }
    /// @brief 设置文本色（链式）；用于标题与未选中日数字。
    /// @param c 文本色；缺省跟随主题 `on_surface`。
    /// @return DatePicker 引用（链式调用）。
    auto set_text_color(Color c) -> DatePicker & {
        text_color_ = c;
        return *this;
    }
    /// @brief 设置背景色（链式）；用于控件底。
    /// @param c 背景色；缺省跟随主题 `surface`。
    /// @return DatePicker 引用（链式调用）。
    auto set_background_color(Color c) -> DatePicker & {
        background_color_ = c;
        return *this;
    }
    /// @brief 设置边框色（链式）；用于控件外描边。
    /// @param c 边框色；缺省跟随主题 `on_surface_variant`。
    /// @return DatePicker 引用（链式调用）。
    auto set_border_color(Color c) -> DatePicker & {
        border_color_ = c;
        return *this;
    }

    /// @brief 解析生效强调色：未显式设色经 ctx 取主题 `primary`。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @return 生效强调色。
    [[nodiscard]] auto resolve_accent_color(const BuildContext &ctx) const -> Color {
        return accent_color_.value_or(inherit_theme(ctx).roles.primary);
    }
    /// @brief 解析生效文本色：未显式设色经 ctx 取主题 `on_surface`。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @return 生效文本色。
    [[nodiscard]] auto resolve_text_color(const BuildContext &ctx) const -> Color {
        return text_color_.value_or(inherit_theme(ctx).roles.on_surface);
    }
    /// @brief 解析生效背景色：未显式设色经 ctx 取主题 `surface`。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @return 生效背景色。
    [[nodiscard]] auto resolve_background_color(const BuildContext &ctx) const -> Color {
        return background_color_.value_or(inherit_theme(ctx).roles.surface);
    }
    /// @brief 解析生效边框色：未显式设色经 ctx 取主题 `on_surface_variant`。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @return 生效边框色。
    [[nodiscard]] auto resolve_border_color(const BuildContext &ctx) const -> Color {
        return border_color_.value_or(inherit_theme(ctx).roles.on_surface_variant);
    }

    /// @brief 选中日期（非法忽略；触发 on_change 并同步视图年月）。
    /// @param d 目标日期。
    auto select(Date d) -> void {
        if (!d.is_valid() || d == selected_.get()) {
            return;
        }
        selected_.set(d);  // 写入选中信号，驱动订阅方刷新
        view_year_ = d.year;
        view_month_ = d.month;
        mark_needs_paint();  // 标记月历网格待重绘
        if (on_change_) {
            on_change_(d);
        }
    }

    /// @brief 视图翻到下一月/上一月（不改变选中）。
    auto next_month() -> void {
        if (++view_month_ > 12) {
            view_month_ = 1;
            ++view_year_;
        }
        mark_needs_paint();
    }
    /// @brief 视图翻到上一月（跨年回卷到 12 月并递减年份；不改变选中）。
    auto prev_month() -> void {
        if (--view_month_ < 1) {
            view_month_ = 12;
            --view_year_;
        }
        mark_needs_paint();
    }

    /// @brief 注册选中变化回调（链式）。
    /// @param cb 选中日期变化时触发的回调；可为空。
    /// @return DatePicker 引用（链式调用）。
    auto set_on_change(std::function<void(Date)> cb) -> DatePicker & {
        on_change_ = std::move(cb);
        return *this;
    }

    /// @brief 点击交互：头部左右箭头翻月；网格点击选日。
    /// @param e 指针事件；Press 时按坐标分区处理并置 is_handled。
    auto on_pointer_event(MouseEvent &e) -> void override {
        if (e.action != MouseAction::Press) {
            Widget::on_pointer_event(e);
            return;
        }
        // 头部（高 AURORA_HEADER）
        if (e.local_position.y < AURORA_HEADER) {
            if (e.local_position.x < AURORA_NAV_ZONE) {
                prev_month();
            } else if (e.local_position.x > size_.width - AURORA_NAV_ZONE) {
                next_month();
            }
            e.is_handled = true;
            return;
        }
        // 日历网格
        const float cell_w = size_.width / 7.0F;
        const float cell_h = (size_.height - AURORA_HEADER) / 6.0F;
        const int col = static_cast<int>(e.local_position.x / cell_w);
        const int row = static_cast<int>((e.local_position.y - AURORA_HEADER) / cell_h);
        const int day = grid_day(row, col);
        if (day >= 1) {
            select(Date{.year = view_year_, .month = view_month_, .day = day});
        }
        e.is_handled = true;
    }

    /// @brief 声明接收点击事件（日历网格靠点击选中）。
    /// @return 恒为 true。
    [[nodiscard]] auto wants_click() const -> bool override { return true; }

    /// @brief 网格 (row, col) 对应的日号（<=0 = 空格）。周日为第 0 列。
    /// @param row 网格行（0..5）。
    /// @param col 网格列（0..6）。
    /// @return 该槽位的日号；空槽或越出当月天数时为 0。
    [[nodiscard]] auto grid_day(int row, int col) const -> int {
        const int first_wd = weekday_of_first(view_year_, view_month_);  // 视图年月的 1 号星期（定位首行空格）
        const int day = (row * 7) + col - first_wd + 1;  // 网格槽位换算出的日号（可能为负/越界，下方裁剪）
        return (day >= 1 && day <= Date::days_in_month(view_year_, view_month_)) ? day : 0;
    }

    /// @brief 序列化选中年/月/日到属性 JSON（先经基类写公共属性）。
    /// @param props 输出目标 JSON 对象。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);  // 先由基类写入公共属性
        const Date d = selected_.get();  // 当前选中日期快照（三字段写入 props）
        props.set("year", d.year);
        props.set("month", d.month);
        props.set("day", d.day);
        // 仅显式设置时输出主题着色色（保留「跟随主题」语义）。
        if (accent_color_.has_value()) {
            props.set("accent_color", color_to_json(*accent_color_));
        }
        if (text_color_.has_value()) {
            props.set("text_color", color_to_json(*text_color_));
        }
        if (background_color_.has_value()) {
            props.set("background_color", color_to_json(*background_color_));
        }
        if (border_color_.has_value()) {
            props.set("border_color", color_to_json(*border_color_));
        }
    }

    /// @brief 从属性 JSON 回填年/月/日（键均可选；合成日期合法才生效并同步视图年月）。
    /// @param props 输入 JSON 对象。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        Date d = selected_.get();
        if (props.contains("year")) {
            d.year = props.at("year")->as_or<std::int32_t>(0);
        }
        if (props.contains("month")) {
            d.month = props.at("month")->as_or<std::int32_t>(0);
        }
        if (props.contains("day")) {
            d.day = props.at("day")->as_or<std::int32_t>(0);
        }
        if (d.is_valid()) {
            selected_.set(d);
            view_year_ = d.year;
            view_month_ = d.month;
        }
        // 主题着色色反序列化（仅当显式提供）；缺省保留 nullopt → 跟随主题。
        if (props.contains("accent_color")) {
            accent_color_ = json_to_color(*props.at("accent_color"));
        }
        if (props.contains("text_color")) {
            text_color_ = json_to_color(*props.at("text_color"));
        }
        if (props.contains("background_color")) {
            background_color_ = json_to_color(*props.at("background_color"));
        }
        if (props.contains("border_color")) {
            border_color_ = json_to_color(*props.at("border_color"));
        }
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        return c.constrain(Size{.width = 224.0F, .height = AURORA_HEADER + (6.0F * 28.0F)});
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        const Color accent = resolve_accent_color(ctx);
        const Color text = resolve_text_color(ctx);
        const Color bg = resolve_background_color(ctx);
        const Color border = resolve_border_color(ctx);
        Font f;
        f.family = inherit_font_family(ctx);
        f.size_pt = 12.0F;
        p.fill_rect(bounds, bg);
        p.draw_rect(bounds, border);

        // 头部：< 年-月 >
        const std::string title = internal::string_format("%04d-%02d", view_year_, view_month_);
        p.draw_text(Rect{.origin = Point{.x = bounds.origin.x + 8.0F, .y = bounds.origin.y + 8.0F},
                         .size = Size{.width = AURORA_NAV_ZONE, .height = AURORA_HEADER - 16.0F}},
                    "<", f, accent);
        p.draw_text(Rect{.origin = Point{.x = bounds.origin.x + (bounds.size.width * 0.5F) - 30.0F,
                                         .y = bounds.origin.y + 8.0F},
                         .size = Size{.width = 80.0F, .height = AURORA_HEADER - 16.0F}},
                    title, f, text);
        p.draw_text(Rect{.origin = Point{.x = bounds.origin.x + bounds.size.width - 16.0F, .y = bounds.origin.y + 8.0F},
                         .size = Size{.width = 12.0F, .height = AURORA_HEADER - 16.0F}},
                    ">", f, accent);

        // 网格
        const float cell_w = bounds.size.width / 7.0F;
        const float cell_h = (bounds.size.height - AURORA_HEADER) / 6.0F;
        const Date sel = selected_.get();
        for (int row = 0; row < 6; ++row) {
            for (int col = 0; col < 7; ++col) {
                const int day = grid_day(row, col);
                if (day < 1) {
                    continue;
                }
                const Rect cell{
                    .origin = Point{.x = bounds.origin.x + (static_cast<float>(col) * cell_w),
                                    .y = bounds.origin.y + AURORA_HEADER + (static_cast<float>(row) * cell_h)},
                    .size = Size{.width = cell_w, .height = cell_h}};
                const bool is_sel = sel.year == view_year_ && sel.month == view_month_ && sel.day == day;
                if (is_sel) {
                    p.fill_rect(cell, accent.with_alpha(40));
                }
                p.draw_text(Rect{.origin = Point{.x = cell.origin.x + 6.0F, .y = cell.origin.y + 5.0F},
                                 .size = Size{.width = cell_w - 8.0F, .height = cell_h - 8.0F}},
                            std::to_string(day), f, is_sel ? accent : text);
            }
        }
    }

    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext & /*ctx*/) -> Widget * override {
        return Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size}.contains(local) ? this : nullptr;
    }

  private:
    static constexpr float AURORA_HEADER = 32.0F;  ///< 头部导航高度(dp)
    static constexpr float AURORA_NAV_ZONE = 28.0F;  ///< 左右翻月点击区(dp)

    /// @brief 该月 1 号的星期（0=周日；Zeller 公式）。
    [[nodiscard]] static auto weekday_of_first(int y, int m) -> int {
        int yy = y;
        int mm = m;
        if (mm < 3) {
            mm += 12;
            --yy;
        }
        const int k = yy % 100;
        const int j = yy / 100;
        const int h = (1 + (13 * (mm + 1) / 5) + k + (k / 4) + (j / 4) + (5 * j)) % 7;  // 0=周六
        return (h + 6) % 7;  // 转 0=周日
    }

    State<Date> selected_{Date{}};
    int view_year_ = 2026;
    int view_month_ = 1;
    std::function<void(Date)> on_change_;

    std::optional<Color> accent_color_;  ///< 强调色；空 = 跟随主题 primary
    std::optional<Color> text_color_;  ///< 文本色；空 = 跟随主题 on_surface
    std::optional<Color> background_color_;  ///< 背景色；空 = 跟随主题 surface
    std::optional<Color> border_color_;  ///< 边框色；空 = 跟随主题 on_surface_variant
};

/// @brief 时间选择器：时/分两列上下调节。
///
/// 对标 Qt `QTimeEdit`、Flutter `showTimePicker`。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
/// @note 类声明行隐式生成的拷贝/移动构造逐成员复制 std::function 回调 on_change_，而其拷贝与 operator()
/// 皆无 noexcept 规格 —— 即 .clang-tidy 记录在案的系统性假告警面。该隐式特成员按 [except.spec]
/// 本就是 potentially-throwing，抛出（bad_alloc 或宿主回调自身异常）沿栈交给复制方，本库回调路径
/// 刻意不做异常捕获（CODING_STANDARDS.md §2 生命周期回调条目）。
/// NOLINTNEXTLINE(bugprone-exception-escape)
class TimePicker : public Widget {
  public:
    /// @brief 默认构造：选中时刻为 TimeOfDay 默认值（00:00）。
    TimePicker() = default;
    /// @brief 以初始时刻构造：仅当 initial 合法时作为选中值，否则保留默认 00:00。
    /// @param initial 初始选中时刻。
    explicit TimePicker(TimeOfDay initial) {
        if (initial.is_valid()) {
            selected_.set(initial);
        }
    }

    /// @brief 控件类型名（Inspector / 序列化路由用）。
    /// @return 静态字符串字面量 "TimePicker"，生命周期同程序。
    [[nodiscard]] auto type_name() const -> const char * override { return "TimePicker"; }

    /// @brief 静态自描述表：Inspector 元数据（属性/事件/不变量/示例）。
    /// @return WidgetDescriptor 静态描述表。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        return WidgetDescriptor{
            .name = "TimePicker",
            .properties =
                {
                    {.name = "hour",
                     .type = "int",
                     .default_value = "0",
                     .required = false,
                     .note = "Hour (0..23)",
                     .json_type = "integer",
                     .enum_values = {},
                     .min_value = "0",
                     .max_value = "23"},
                    {.name = "minute",
                     .type = "int",
                     .default_value = "0",
                     .required = false,
                     .note = "Minute (0..59)",
                     .json_type = "integer",
                     .enum_values = {},
                     .min_value = "0",
                     .max_value = "59"},
                    {.name = "background_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::surface>(),
                     .required = false,
                     .note = "Control background",
                     .json_type = "array"},
                    {.name = "border_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::on_surface_variant>(),
                     .required = false,
                     .note = "Control border",
                     .json_type = "array"},
                    {.name = "text_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::on_surface>(),
                     .required = false,
                     .note = "Text color (time text)",
                     .json_type = "array"},
                },
            .events = {"on_change"},
            .children_policy = "none",
            .invariants = {"hour >= 0 && hour <= 23", "minute >= 0 && minute <= 59"},
            .examples = {"au::TimePicker(au::TimeOfDay{14, 30})"},
        };
    }
    /// @brief 实例级自描述：转发静态描述表。
    /// @return 与 describe_static() 相同的 WidgetDescriptor（属性/事件/不变量/示例）。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 收集本控件的响应式信号到构建面。
    /// @param out 输出收集向量（追加 selected_ 的基类指针）。
    auto collect_signals(StateSink &out) -> void override { out.push(selected_); }

    /// @brief 选中时刻信号（可订阅）。
    /// @return selected_ 的引用。
    [[nodiscard]] auto selected() -> State<TimeOfDay> & { return selected_; }
    /// @brief 当前选中时刻快照。
    /// @return selected_.get()（默认 00:00）。
    [[nodiscard]] auto selected_time() const -> TimeOfDay { return selected_.get(); }

    /// @brief 选中时刻（非法忽略；触发 on_change）。
    /// @param t 目标时刻。
    auto select(TimeOfDay t) -> void {
        if (!t.is_valid() || t == selected_.get()) {
            return;
        }
        selected_.set(t);  // 写入选中信号，驱动订阅方刷新
        mark_needs_paint();  // 标记时刻文本待重绘
        if (on_change_) {
            on_change_(t);
        }
    }

    /// @brief 时/分调节（自动回卷）。
    /// @param dh 增减的小时数（可为负；结果按 24 回卷）。
    auto add_hours(int dh) -> void {
        TimeOfDay t = selected_.get();  // 当前时刻副本，改小时后经 select 提交
        t.hour = (((t.hour + dh) % 24) + 24) % 24;
        select(t);
    }
    /// @brief 加减分钟，时刻按 1440 分钟（一天）回卷。
    /// @param dm 增减的分钟数（可为负）。
    auto add_minutes(int dm) -> void {
        TimeOfDay t = selected_.get();
        const int total = ((((t.hour * 60) + t.minute + dm) % 1440) + 1440) % 1440;
        t.hour = total / 60;
        t.minute = total % 60;
        select(t);
    }

    /// @brief 注册选中变化回调（链式）。
    /// @param cb 选中时刻变化时触发的回调；可为空。
    /// @return TimePicker 引用（链式调用）。
    auto set_on_change(std::function<void(TimeOfDay)> cb) -> TimePicker & {
        on_change_ = std::move(cb);
        return *this;
    }

    /// @brief 点击交互：左半列=时、右半列=分；上半=+1、下半=-1。
    /// @param e 指针事件；Press 时按象限调节时/分并置 is_handled。
    auto on_pointer_event(MouseEvent &e) -> void override {
        if (e.action == MouseAction::Press) {
            const bool is_hour = e.local_position.x < size_.width * 0.5F;
            const bool is_up = e.local_position.y < size_.height * 0.5F;
            if (is_hour) {
                add_hours(is_up ? 1 : -1);
            } else {
                add_minutes(is_up ? 1 : -1);
            }
            e.is_handled = true;
            return;
        }
        Widget::on_pointer_event(e);
    }

    /// @brief 声明接收点击事件（时/分两列靠点击调节）。
    /// @return 恒为 true。
    [[nodiscard]] auto wants_click() const -> bool override { return true; }

    // ---- 主题着色（未显式设色时跟随注入主题角色）----

    /// @brief 设置背景色（链式）；用于控件底。
    /// @param c 背景色；缺省跟随主题 `surface`。
    /// @return TimePicker 引用（链式调用）。
    auto set_background_color(Color c) -> TimePicker & {
        background_color_ = c;
        return *this;
    }
    /// @brief 设置边框色（链式）；用于控件外描边。
    /// @param c 边框色；缺省跟随主题 `on_surface_variant`。
    /// @return TimePicker 引用（链式调用）。
    auto set_border_color(Color c) -> TimePicker & {
        border_color_ = c;
        return *this;
    }
    /// @brief 设置文本色（链式）；用于时刻文本。
    /// @param c 文本色；缺省跟随主题 `on_surface`。
    /// @return TimePicker 引用（链式调用）。
    auto set_text_color(Color c) -> TimePicker & {
        text_color_ = c;
        return *this;
    }

    /// @brief 解析生效背景色：未显式设色经 ctx 取主题 `surface`。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @return 生效背景色。
    [[nodiscard]] auto resolve_background_color(const BuildContext &ctx) const -> Color {
        return background_color_.value_or(inherit_theme(ctx).roles.surface);
    }
    /// @brief 解析生效边框色：未显式设色经 ctx 取主题 `on_surface_variant`。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @return 生效边框色。
    [[nodiscard]] auto resolve_border_color(const BuildContext &ctx) const -> Color {
        return border_color_.value_or(inherit_theme(ctx).roles.on_surface_variant);
    }
    /// @brief 解析生效文本色：未显式设色经 ctx 取主题 `on_surface`。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @return 生效文本色。
    [[nodiscard]] auto resolve_text_color(const BuildContext &ctx) const -> Color {
        return text_color_.value_or(inherit_theme(ctx).roles.on_surface);
    }

    /// @brief 序列化选中时/分到属性 JSON（先经基类写公共属性）。
    /// @param props 输出目标 JSON 对象。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);  // 先由基类写入公共属性
        props.set("hour", selected_.get().hour);
        props.set("minute", selected_.get().minute);
        // 仅显式设置时输出主题着色色（保留「跟随主题」语义）。
        if (background_color_.has_value()) {
            props.set("background_color", color_to_json(*background_color_));
        }
        if (border_color_.has_value()) {
            props.set("border_color", color_to_json(*border_color_));
        }
        if (text_color_.has_value()) {
            props.set("text_color", color_to_json(*text_color_));
        }
    }

    /// @brief 从属性 JSON 回填时/分（键均可选；合成时刻合法才生效）。
    /// @param props 输入 JSON 对象。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        TimeOfDay t = selected_.get();
        if (props.contains("hour")) {
            t.hour = props.at("hour")->as_or<std::int32_t>(0);
        }
        if (props.contains("minute")) {
            t.minute = props.at("minute")->as_or<std::int32_t>(0);
        }
        if (t.is_valid()) {
            selected_.set(t);
        }
        // 主题着色色反序列化（仅当显式提供）；缺省保留 nullopt → 跟随主题。
        if (props.contains("background_color")) {
            background_color_ = json_to_color(*props.at("background_color"));
        }
        if (props.contains("border_color")) {
            border_color_ = json_to_color(*props.at("border_color"));
        }
        if (props.contains("text_color")) {
            text_color_ = json_to_color(*props.at("text_color"));
        }
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        return c.constrain(Size{.width = 120.0F, .height = 72.0F});
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        Font f;
        f.family = inherit_font_family(ctx);
        f.size_pt = 18.0F;
        const Color bg = resolve_background_color(ctx);
        const Color border = resolve_border_color(ctx);
        const Color text = resolve_text_color(ctx);
        p.fill_rect(bounds, bg);
        p.draw_rect(bounds, border);
        p.draw_text(Rect{.origin = Point{.x = bounds.origin.x + 16.0F, .y = bounds.origin.y + 24.0F},
                         .size = Size{.width = bounds.size.width - 32.0F, .height = 28.0F}},
                    selected_.get().to_string(), f, text);
    }

    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext & /*ctx*/) -> Widget * override {
        return Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size}.contains(local) ? this : nullptr;
    }

  private:
    State<TimeOfDay> selected_{TimeOfDay{}};
    std::function<void(TimeOfDay)> on_change_;

    std::optional<Color> background_color_;  ///< 背景色；空 = 跟随主题 surface
    std::optional<Color> border_color_;  ///< 边框色；空 = 跟随主题 on_surface_variant
    std::optional<Color> text_color_;  ///< 文本色；空 = 跟随主题 on_surface
};

/// @brief 颜色选择器：预设色板网格选择。
///
/// 对标 Qt `QColorDialog`（简化色板模式）、SwiftUI `ColorPicker`。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
/// @note 类声明行隐式生成的拷贝/移动构造逐成员复制 std::function 回调 on_change_，而其拷贝与 operator()
/// 皆无 noexcept 规格 —— 即 .clang-tidy 记录在案的系统性假告警面。该隐式特成员按 [except.spec]
/// 本就是 potentially-throwing，抛出（bad_alloc 或宿主回调自身异常）沿栈交给复制方，本库回调路径
/// 刻意不做异常捕获（CODING_STANDARDS.md §2 生命周期回调条目）。
/// NOLINTNEXTLINE(bugprone-exception-escape)
class ColorPicker : public Widget {
  public:
    /// @brief 默认构造：选中色取默认色板首色（黑）。
    ColorPicker() { selected_.set(default_palette()[0]); }
    /// @brief 以初始颜色构造：直接作为选中值。
    /// @param initial 初始选中颜色。
    explicit ColorPicker(Color initial) { selected_.set(initial); }

    /// @brief 控件类型名（Inspector / 序列化路由用）。
    /// @return 静态字符串字面量 "ColorPicker"，生命周期同程序。
    [[nodiscard]] auto type_name() const -> const char * override { return "ColorPicker"; }

    /// @brief 静态自描述表：Inspector 元数据（属性/事件/不变量/示例）。
    /// @return WidgetDescriptor 静态描述表。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        return WidgetDescriptor{
            .name = "ColorPicker",
            .properties =
                {
                    {.name = "color",
                     .type = "Color",
                     .default_value = "black",
                     .required = false,
                     .note = "Selection color",
                     .json_type = "array"},
                    {.name = "accent_color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::primary>(),
                     .required = false,
                     .note = "Accent color (selected swatch highlight)",
                     .json_type = "array"},
                },
            .events = {"on_change"},
            .children_policy = "none",
            .examples = {"au::ColorPicker(au::Color(255, 0, 0, 255))"},
        };
    }
    /// @brief 实例级自描述：转发静态描述表。
    /// @return 与 describe_static() 相同的 WidgetDescriptor（属性/事件/不变量/示例）。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 收集本控件的响应式信号到构建面。
    /// @param out 输出收集向量（追加 selected_ 的基类指针）。
    auto collect_signals(StateSink &out) -> void override { out.push(selected_); }

    /// @brief 选中颜色信号（可订阅）。
    /// @return selected_ 的引用。
    [[nodiscard]] auto selected() -> State<Color> & { return selected_; }
    /// @brief 当前选中颜色快照。
    /// @return selected_.get()（默认为传入 initial；缺省构造时为默认色板首色）。
    [[nodiscard]] auto selected_color() const -> Color { return selected_.get(); }

    /// @brief 选中颜色（与当前相同则忽略；触发 on_change）。
    /// @param c 目标颜色。
    auto select(Color c) -> void {
        const Color cur = selected_.get();
        if (c.r == cur.r && c.g == cur.g && c.b == cur.b && c.a == cur.a) {
            return;
        }
        selected_.set(c);  // 写入选中信号，驱动订阅方刷新
        mark_needs_paint();  // 标记色板网格待重绘
        if (on_change_) {
            on_change_(c);
        }
    }

    /// @brief 默认 16 色板。
    /// @return 指向函数内惰性构造的静态 Color 数组（生命周期同程序）。
    [[nodiscard]] static auto default_palette() -> const std::vector<Color> & {
        // 惰性构造的函数内 static 色板：16 个 `Color` 运行时构造，常量初始化不可能（Color 非
        // literal 聚合），而首建时刻与跨 TU 静态初始化顺序无关（本检查的担心面）。仅浏览器口径
        // 命中——native 遍同一份代码不报（CODING_STANDARDS.md §5.2 的口径差异）。
        // NOLINTNEXTLINE(bugprone-dynamic-static-initializers)
        static const std::vector AURORA_PALETTE = {
            Color(0, 0, 0, 255),     Color(96, 96, 96, 255),  Color(160, 160, 160, 255), Color(255, 255, 255, 255),
            Color(220, 53, 69, 255), Color(255, 128, 0, 255), Color(255, 200, 0, 255),   Color(40, 167, 69, 255),
            Color(0, 190, 190, 255), Color(0, 122, 255, 255), Color(88, 86, 214, 255),   Color(175, 82, 222, 255),
            Color(255, 45, 85, 255), Color(139, 87, 42, 255), Color(52, 78, 65, 255),    Color(24, 40, 72, 255),
        };
        return AURORA_PALETTE;
    }

    /// @brief 自定义色板（链式）；空列表忽略，保持原色板。
    /// @param palette 候选颜色列表（非空才生效）。
    /// @return ColorPicker 引用（链式调用）。
    auto set_palette(std::vector<Color> palette) -> ColorPicker & {
        if (!palette.empty()) {
            palette_ = std::move(palette);
        }
        mark_needs_layout();
        return *this;
    }
    /// @brief 当前生效色板。
    /// @return palette_ 非空时为自定义色板，否则回落默认 16 色板。
    [[nodiscard]] auto palette() const -> const std::vector<Color> & {
        return palette_.empty() ? default_palette() : palette_;
    }

    /// @brief 注册选中变化回调（链式）。
    /// @param cb 选中颜色变化时触发的回调；可为空。
    /// @return ColorPicker 引用（链式调用）。
    auto set_on_change(std::function<void(Color)> cb) -> ColorPicker & {
        on_change_ = std::move(cb);
        return *this;
    }

    /// @brief 点击色板格选色（8 列网格）。
    /// @param e 指针事件；Press 时按行列定位色板索引命中选色并置 is_handled。
    auto on_pointer_event(MouseEvent &e) -> void override {
        if (e.action == MouseAction::Press) {
            const auto &pal = palette();
            const float cell = size_.width / AURORA_COLS;
            const int col = static_cast<int>(e.local_position.x / cell);
            const int row = static_cast<int>(e.local_position.y / cell);
            const std::size_t idx =
                (static_cast<std::size_t>(row) * static_cast<std::size_t>(AURORA_COLS)) + static_cast<std::size_t>(col);
            if (col >= 0 && col < static_cast<int>(AURORA_COLS) && idx < pal.size()) {
                select(pal[idx]);
            }
            e.is_handled = true;
            return;
        }
        Widget::on_pointer_event(e);
    }

    /// @brief 声明接收点击事件（色板格靠点击选色）。
    /// @return 恒为 true。
    [[nodiscard]] auto wants_click() const -> bool override { return true; }

    // ---- 主题着色（未显式设色时跟随注入主题角色）----

    /// @brief 设置强调色（链式）；用于选中色板格的高亮描边。
    /// @param c 强调色；缺省跟随主题 `primary`。
    /// @return ColorPicker 引用（链式调用）。
    auto set_accent_color(Color c) -> ColorPicker & {
        accent_color_ = c;
        return *this;
    }

    /// @brief 解析生效强调色：未显式设色经 ctx 取主题 `primary`。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @return 生效强调色。
    [[nodiscard]] auto resolve_accent_color(const BuildContext &ctx) const -> Color {
        return accent_color_.value_or(inherit_theme(ctx).roles.primary);
    }

    /// @brief 序列化选中颜色到属性 JSON（先经基类写公共属性）。
    /// @param props 输出目标 JSON 对象。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);  // 先由基类写入公共属性
        props.set("color", color_to_json(selected_.get()));
        // 仅显式设置时输出强调色（保留「跟随主题」语义）。
        if (accent_color_.has_value()) {
            props.set("accent_color", color_to_json(*accent_color_));
        }
    }

    /// @brief 从属性 JSON 的 color 键回填选中色（键缺失则不动）。
    /// @param props 输入 JSON 对象。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        if (props.contains("color")) {
            selected_.set(json_to_color(*props.at("color")));
        }
        // 强调色反序列化（仅当显式提供）；缺省保留 nullopt → 跟随主题 primary。
        if (props.contains("accent_color")) {
            accent_color_ = json_to_color(*props.at("accent_color"));
        }
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        const auto &pal = palette();
        const int rows =
            (static_cast<int>(pal.size()) + static_cast<int>(AURORA_COLS) - 1) / static_cast<int>(AURORA_COLS);
        constexpr float cell = 28.0F;
        return c.constrain(Size{.width = cell * AURORA_COLS, .height = cell * static_cast<float>(rows)});
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        const auto &pal = palette();
        const float cell = bounds.size.width / AURORA_COLS;
        const Color accent = resolve_accent_color(ctx);
        const Color sel = selected_.get();
        for (std::size_t i = 0; i < pal.size(); ++i) {
            const int col = static_cast<int>(i) % static_cast<int>(AURORA_COLS);
            const int row = static_cast<int>(i) / static_cast<int>(AURORA_COLS);
            const Rect swatch{.origin = Point{.x = bounds.origin.x + (static_cast<float>(col) * cell) + 2.0F,
                                              .y = bounds.origin.y + (static_cast<float>(row) * cell) + 2.0F},
                              .size = Size{.width = cell - 4.0F, .height = cell - 4.0F}};
            p.fill_rect(swatch, pal[i]);
            const bool is_sel = pal[i].r == sel.r && pal[i].g == sel.g && pal[i].b == sel.b;
            p.draw_rect(swatch, is_sel ? accent : inherit_theme(ctx).roles.outline_variant);
        }
    }

    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext & /*ctx*/) -> Widget * override {
        return Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size}.contains(local) ? this : nullptr;
    }

  private:
    static constexpr float AURORA_COLS = 8.0F;  ///< 色板列数

    State<Color> selected_{Color::black()};
    std::vector<Color> palette_;
    std::function<void(Color)> on_change_;
    std::optional<Color> accent_color_;  ///< 强调色；空 = 跟随主题 primary
};

}  // namespace aurora
