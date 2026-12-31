// DatePicker / TimePicker / ColorPicker 选择器 demo（三段式；首屏原三件套排列原样保留为参考区）：
//   DatePicker  —— year/month/day（select(Date)）、四种主题色回落与三段联动；
//   TimePicker  —— hour/minute（select/add_minutes）、三种主题色回落与三段联动；
//   ColorPicker —— color（select）、accent_color、set_palette 与三段联动。
// manual-test anchors: TC-WIDGET-011 (original first-screen picker alignment and layout preserved)
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto make_row(std::vector<au::Node> children, float spacing) -> au::Node {
    au::Row row{std::move(children)};
    row.set_gap(spacing);
    return au::Node{std::move(row)};
}

auto format_date(const au::Date &d) -> std::string {
    return std::format("{:04d}-{:02d}-{:02d}", d.year, d.month, d.day);
}

auto format_two_digit(int value) -> std::string { return std::format("{:02d}", value); }

auto format_time(const au::TimeOfDay &t) -> std::string { return std::format("{:02d}:{:02d}", t.hour, t.minute); }

auto format_color(const au::Color &c) -> std::string { return std::format("RGBA({},{},{},{})", c.r, c.g, c.b, c.a); }

auto days_in_month(int year, int month) -> int {
    if (month == 2) {
        const bool leap = ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
        return leap ? 29 : 28;
    }
    switch (month) {
        case 1:
        case 3:
        case 5:
        case 7:
        case 8:
        case 10:
        case 12:
            return 31;
        default:
            return 30;
    }
}

auto shift_date(au::Date d, int delta) -> au::Date {
    while (delta < 0) {
        --d.day;
        if (d.day < 1) {
            --d.month;
            if (d.month < 1) {
                d.month = 12;
                --d.year;
            }
            d.day = days_in_month(d.year, d.month);
        }
        ++delta;
    }
    while (delta > 0) {
        ++d.day;
        if (d.day > days_in_month(d.year, d.month)) {
            d.day = 1;
            ++d.month;
            if (d.month > 12) {
                d.month = 1;
                ++d.year;
            }
        }
        --delta;
    }
    return d;
}

auto make_date_picker(const std::function<void(au::DatePicker &)> &configure = {}) -> au::Node {
    au::DatePicker picker;
    if (configure) {
        configure(picker);
    }
    return au::Node{std::move(picker)};
}

auto make_time_picker(const std::function<void(au::TimePicker &)> &configure = {}) -> au::Node {
    au::TimePicker picker;
    if (configure) {
        configure(picker);
    }
    return au::Node{std::move(picker)};
}

auto make_color_picker(const std::function<void(au::ColorPicker &)> &configure = {}) -> au::Node {
    au::ColorPicker picker;
    if (configure) {
        configure(picker);
    }
    return au::Node{std::move(picker)};
}

/// 外部选色预览：订阅 State<Color>，背景色随外部状态实时更新，并自动选择高对比文字色。
class ColorPreview : public au::LeafWidget {
  public:
    ColorPreview(std::shared_ptr<au::State<au::Color>> color, std::string caption)
        : color_(std::move(color)), caption_(std::move(caption)) {}

    void collect_signals(au::StateSink &out) override { out.push(*color_); }
    [[nodiscard]] auto type_name() const -> const char * override { return "ColorPreview"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "ColorPreview", .children_policy = "none"};
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 200.0F, .height = 84.0F});
    }

    void on_paint(au::Painter &p, const au::Rect &bounds, const au::BuildContext & /*ctx*/) override {
        const au::Color fill = color_->get();
        p.fill_rect(bounds, fill);
        const int luma =
            ((static_cast<int>(fill.r) * 299) + (static_cast<int>(fill.g) * 587) + (static_cast<int>(fill.b) * 114)) /
            1000;
        const au::Color text = luma > 150 ? au::Color{17, 24, 39} : au::Color{255, 255, 255};
        const float th = aurora::render::FontEngine::measure_height(au::Font{.size_pt = 16.0F});
        p.draw_text(au::Rect{.origin = au::Point{.x = bounds.origin.x + 12.0F,
                                                 .y = bounds.origin.y + ((bounds.size.height - th) * 0.5F)},
                             .size = au::Size{.width = bounds.size.width - 24.0F, .height = th}},
                    caption_, au::Font{.size_pt = 16.0F}, text);
    }

  private:
    std::shared_ptr<au::State<au::Color>> color_;
    std::string caption_;
};

}  // namespace

// 入口函数允许库异常逃逸到 main（terminate 即失败路径），示例/CLI 不做
// try/catch 包装
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== Legacy pickers trio ===================
    au::DatePicker date{au::Date{.year = 2026, .month = 7, .day = 25}};
    date.set_on_change([](au::Date d) -> void { AURORA_LOG_INFO("demo", "Date: ", d.to_string()); });

    au::TimePicker time{au::TimeOfDay{.hour = 14, .minute = 30}};
    time.set_on_change([](au::TimeOfDay t) -> void { AURORA_LOG_INFO("demo", "Time: ", t.to_string()); });

    au::ColorPicker color{au::Color(0, 122, 255, 255)};
    color.set_on_change(
        [](au::Color c) -> void { AURORA_LOG_INFO("demo", std::format("Color: #{:02X}{:02X}{:02X}", c.r, c.g, c.b)); });

    au::Node legacy_root = au::Column{
        GradientTitle{"Pickers trio"},
        gap(12),
        au::Row{std::move(date), au::Column{std::move(time), gap(8), std::move(color)}},
    };
    au::Node legacy_card = au::Node{Card{std::move(legacy_root)}};

    // =================== DatePicker ===================
    std::vector<au::Node> date_sections;

    // ---- DatePicker 1 Default ----
    {
        au::DatePicker picker;
        auto readout = std::make_shared<au::State<au::LocalizedString>>(
            au::LocalizedString{"default DatePicker(): selected = " + format_date(picker.selected_date())});
        picker.set_on_change([readout](au::Date d) -> void {
            readout->set(au::LocalizedString{"on_change(Date): selected = " + format_date(d)});
        });
        date_sections.push_back(demo_group(
            {demo_prop_label("default DatePicker() (2026-01-01); click a day to trigger on_change(Date)"),
             make_row({au::Node{std::move(picker)}, au::Text{au::TextProps().set_content(*readout)}}, 16.0F)},
            8.0F));
    }

    // ---- DatePicker 2 Properties ----
    {
        std::vector<au::Node> props;
        props.push_back(
            demo_group({demo_prop_label("year / month / day (no individual setters: via select(Date) or ctor)"),
                        demo_prop_specimen("ordinary 2026-07-25", make_date_picker([](au::DatePicker &p) {
                                               p.select(au::Date{.year = 2026, .month = 7, .day = 25});
                                           })),
                        demo_prop_specimen("leap 2024-02-29", make_date_picker([](au::DatePicker &p) {
                                               p.select(au::Date{.year = 2024, .month = 2, .day = 29});
                                           })),
                        demo_prop_specimen("year end 2026-12-31", make_date_picker([](au::DatePicker &p) {
                                               p.select(au::Date{.year = 2026, .month = 12, .day = 31});
                                           }))},
                       8.0F));

        const au::Date base{.year = 2026, .month = 7, .day = 25};
        props.push_back(demo_prop_pair("accent_color: inherited (theme.primary) / explicit pink",
                                       make_date_picker([base](au::DatePicker &p) { p.select(base); }),
                                       make_date_picker([base](au::DatePicker &p) {
                                           p.select(base);
                                           p.set_accent_color(au::Color{236, 72, 153});
                                       })));
        props.push_back(demo_prop_pair("text_color: inherited (theme.on_surface) / explicit brown",
                                       make_date_picker([base](au::DatePicker &p) { p.select(base); }),
                                       make_date_picker([base](au::DatePicker &p) {
                                           p.select(base);
                                           p.set_text_color(au::Color{120, 53, 15});
                                       })));
        props.push_back(demo_prop_pair("background_color: inherited (theme.surface) / explicit cream",
                                       make_date_picker([base](au::DatePicker &p) { p.select(base); }),
                                       make_date_picker([base](au::DatePicker &p) {
                                           p.select(base);
                                           p.set_background_color(au::Color{255, 247, 237});
                                       })));
        props.push_back(demo_prop_pair("border_color: inherited (theme.on_surface_variant) / explicit orange",
                                       make_date_picker([base](au::DatePicker &p) { p.select(base); }),
                                       make_date_picker([base](au::DatePicker &p) {
                                           p.select(base);
                                           p.set_border_color(au::Color{234, 88, 12});
                                       })));
        date_sections.push_back(demo_group(std::move(props), 12.0F));
    }

    // ---- DatePicker 3 Linkages ----
    {
        std::vector<au::Node> linkages;

        // 联动 1：外部按钮驱动 select / next_month / prev_month，实时拆解 selected 与 view 年月（跨年翻月）。
        {
            auto count = std::make_shared<au::State<int>>(0);
            auto readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
            auto picker = std::make_shared<au::DatePicker>(au::Date{.year = 2026, .month = 12, .day = 15});
            au::DatePicker *raw = picker.get();
            const auto refresh = [raw, count, readout]() -> void {
                const au::Date d = raw->selected_date();
                readout->set(au::LocalizedString{
                    "selected year=" + std::to_string(d.year) + " month=" + std::to_string(d.month) + " day=" +
                    std::to_string(d.day) + " (" + format_date(d) + ") | view=" + std::to_string(raw->view_year()) +
                    "-" + format_two_digit(raw->view_month()) + " | on_change count=" + std::to_string(count->get())});
            };
            picker->set_on_change([count, refresh](au::Date) -> void {
                count->set(count->get() + 1);
                refresh();
            });
            refresh();
            au::Button prev_day{au::ButtonProps().set_label("select yesterday")};
            prev_day.on_click = [raw, refresh]() -> void {
                raw->select(shift_date(raw->selected_date(), -1));
                refresh();
            };
            au::Button next_week{au::ButtonProps().set_label("select +7 days")};
            next_week.on_click = [raw, refresh]() -> void {
                raw->select(shift_date(raw->selected_date(), 7));
                refresh();
            };
            au::Button next_month{au::ButtonProps().set_label("next_month()")};
            next_month.on_click = [raw, refresh]() -> void {
                raw->next_month();
                refresh();
            };
            au::Button prev_month{au::ButtonProps().set_label("prev_month()")};
            prev_month.on_click = [raw, refresh]() -> void {
                raw->prev_month();
                refresh();
            };
            au::Node node{std::shared_ptr<au::Widget>(picker)};
            picker.reset();
            linkages.push_back(demo_group(
                {demo_prop_label(
                     "stage: select(Date) x next_month()/prev_month() x readout of year/month/day and view YYYY-MM"),
                 std::move(node), make_row({std::move(prev_day), std::move(next_week)}, 8.0F),
                 make_row({std::move(next_month), std::move(prev_month)}, 8.0F),
                 au::Text{au::TextProps().set_content(*readout)}},
                8.0F));
        }

        // 联动 2：选中日高亮 accent 回落 vs 显式 + ThemeProvider 明暗切换（background/text 跟随主题）。
        {
            auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
            auto dark_mode = std::make_shared<bool>(false);
            auto theme_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"theme = light"});
            const au::Date chosen{.year = 2026, .month = 7, .day = 25};
            au::Node inherited = make_date_picker([chosen](au::DatePicker &p) { p.select(chosen); });
            au::Node explicit_picker = make_date_picker([chosen](au::DatePicker &p) {
                p.select(chosen);
                p.set_accent_color(au::Color{236, 72, 153});
            });
            au::Node row =
                make_row({demo_prop_specimen("accent=inherited (follows theme.primary)", std::move(inherited)),
                          demo_prop_specimen("accent=explicit pink (fixed)", std::move(explicit_picker))},
                         16.0F);
            au::Node provider = au::Node{au::ThemeProvider{*theme_state, std::move(row)}};
            au::Button toggle{au::ButtonProps().set_label("toggle light / dark")};
            toggle.on_click = [theme_state, dark_mode, theme_readout]() -> void {
                *dark_mode = !*dark_mode;
                theme_state->set(*dark_mode ? au::Theme::dark() : au::Theme::light());
                theme_readout->set(au::LocalizedString{*dark_mode ? "theme = dark" : "theme = light"});
            };
            linkages.push_back(demo_group(
                {demo_prop_label(
                     "selected highlight accent inherited vs explicit x ThemeProvider light/dark (bg/text inherit)"),
                 std::move(provider), std::move(toggle), au::Text{au::TextProps().set_content(*theme_readout)}},
                10.0F));
        }

        // 联动 3：on_change 触发时机区分 —— select(Date) 触发，next_month() 翻页不触发。
        {
            auto count = std::make_shared<au::State<int>>(0);
            auto readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
            auto picker = std::make_shared<au::DatePicker>(au::Date{.year = 2026, .month = 8, .day = 10});
            au::DatePicker *raw = picker.get();
            const auto refresh = [raw, count, readout]() -> void {
                readout->set(au::LocalizedString{"on_change count = " + std::to_string(count->get()) +
                                                 " | selected = " + format_date(raw->selected_date()) +
                                                 " | view = " + std::to_string(raw->view_year()) + "-" +
                                                 format_two_digit(raw->view_month())});
            };
            picker->set_on_change([count, refresh](au::Date) -> void {
                count->set(count->get() + 1);
                refresh();
            });
            refresh();
            au::Button select_btn{au::ButtonProps().set_label("select(2026-08-20)")};
            select_btn.on_click = [raw, refresh]() -> void {
                raw->select(au::Date{.year = 2026, .month = 8, .day = 20});
                refresh();
            };
            au::Button month_btn{au::ButtonProps().set_label("next_month()")};
            month_btn.on_click = [raw, refresh]() -> void {
                raw->next_month();
                refresh();
            };
            au::Node node{std::shared_ptr<au::Widget>(picker)};
            picker.reset();
            linkages.push_back(demo_group(
                {demo_prop_label(
                     "on_change timing: select(Date) (or clicking a grid day) triggers; next_month() flips view only"),
                 std::move(node), make_row({std::move(select_btn), std::move(month_btn)}, 8.0F),
                 au::Text{au::TextProps().set_content(*readout)}},
                8.0F));
        }

        date_sections.push_back(demo_group(std::move(linkages), 14.0F));
    }

    // =================== TimePicker ===================
    std::vector<au::Node> time_sections;

    // ---- TimePicker 1 Default ----
    {
        au::TimePicker picker;
        auto readout = std::make_shared<au::State<au::LocalizedString>>(
            au::LocalizedString{"default TimePicker(): selected = " + format_time(picker.selected_time())});
        picker.set_on_change([readout](au::TimeOfDay t) -> void {
            readout->set(au::LocalizedString{"on_change(TimeOfDay): selected = " + format_time(t)});
        });
        time_sections.push_back(demo_group(
            {demo_prop_label("default TimePicker() (00:00); click top/bottom of hour or minute column to step"),
             make_row({au::Node{std::move(picker)}, au::Text{au::TextProps().set_content(*readout)}}, 16.0F)},
            8.0F));
    }

    // ---- TimePicker 2 Properties ----
    {
        std::vector<au::Node> props;
        props.push_back(demo_group(
            {demo_prop_label(
                 "hour / minute (no individual setters: via select(TimeOfDay) or ctor; add_minutes/add_hours)"),
             make_row({demo_prop_specimen("00:00", make_time_picker([](au::TimePicker &p) {
                                              p.select(au::TimeOfDay{.hour = 0, .minute = 0});
                                          })),
                       demo_prop_specimen("09:05", make_time_picker([](au::TimePicker &p) {
                                              p.select(au::TimeOfDay{.hour = 9, .minute = 5});
                                          })),
                       demo_prop_specimen("23:59", make_time_picker([](au::TimePicker &p) {
                                              p.select(au::TimeOfDay{.hour = 23, .minute = 59});
                                          }))},
                      16.0F)},
            6.0F));

        const au::TimeOfDay base{.hour = 14, .minute = 30};
        props.push_back(demo_prop_pair("background_color: inherited (theme.surface) / explicit warm",
                                       make_time_picker([base](au::TimePicker &p) { p.select(base); }),
                                       make_time_picker([base](au::TimePicker &p) {
                                           p.select(base);
                                           p.set_background_color(au::Color{255, 247, 237});
                                       })));
        props.push_back(demo_prop_pair("border_color: inherited (theme.on_surface_variant) / explicit orange",
                                       make_time_picker([base](au::TimePicker &p) { p.select(base); }),
                                       make_time_picker([base](au::TimePicker &p) {
                                           p.select(base);
                                           p.set_border_color(au::Color{234, 88, 12});
                                       })));
        props.push_back(demo_prop_pair("text_color: inherited (theme.on_surface) / explicit brown",
                                       make_time_picker([base](au::TimePicker &p) { p.select(base); }),
                                       make_time_picker([base](au::TimePicker &p) {
                                           p.select(base);
                                           p.set_text_color(au::Color{120, 53, 15});
                                       })));
        time_sections.push_back(demo_group(std::move(props), 12.0F));
    }

    // ---- TimePicker 3 Linkages ----
    {
        std::vector<au::Node> linkages;

        // 联动 1：时间步进回绕舞台（23:50 与 00:10 两个边界起始实例）。
        {
            auto readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{""});
            auto first = std::make_shared<au::TimePicker>(au::TimeOfDay{.hour = 23, .minute = 50});
            auto second = std::make_shared<au::TimePicker>(au::TimeOfDay{.hour = 0, .minute = 10});
            au::TimePicker *a = first.get();
            au::TimePicker *b = second.get();
            const auto refresh = [a, b, readout]() -> void {
                readout->set(au::LocalizedString{"A (from 23:50) = " + format_time(a->selected_time()) +
                                                 " | B (from 00:10) = " + format_time(b->selected_time())});
            };
            const auto step = [a, b, refresh](int hours, int minutes) -> void {
                if (hours != 0) {
                    a->add_hours(hours);
                    b->add_hours(hours);
                }
                if (minutes != 0) {
                    a->add_minutes(minutes);
                    b->add_minutes(minutes);
                }
                refresh();
            };
            refresh();
            au::Button plus_15{au::ButtonProps().set_label("+15 minutes")};
            plus_15.on_click = [step]() -> void { step(0, 15); };
            au::Button minus_15{au::ButtonProps().set_label("-15 minutes")};
            minus_15.on_click = [step]() -> void { step(0, -15); };
            au::Button plus_hour{au::ButtonProps().set_label("+1 hour")};
            plus_hour.on_click = [step]() -> void { step(1, 0); };
            au::Button minus_hour{au::ButtonProps().set_label("-1 hour")};
            minus_hour.on_click = [step]() -> void { step(-1, 0); };
            au::Button reset_btn{au::ButtonProps().set_label("reset (select initial)")};
            reset_btn.on_click = [a, b, refresh]() -> void {
                a->select(au::TimeOfDay{.hour = 23, .minute = 50});
                b->select(au::TimeOfDay{.hour = 0, .minute = 10});
                refresh();
            };
            au::Node first_node{std::shared_ptr<au::Widget>(first)};
            au::Node second_node{std::shared_ptr<au::Widget>(second)};
            first.reset();
            second.reset();
            linkages.push_back(demo_group(
                {demo_prop_label("wrap stage: add_minutes/add_hours on 23:50 and 00:10; reset via select(TimeOfDay)"),
                 make_row({demo_prop_specimen("A start 23:50", std::move(first_node)),
                           demo_prop_specimen("B start 00:10", std::move(second_node))},
                          16.0F),
                 make_row({std::move(plus_15), std::move(minus_15), std::move(plus_hour), std::move(minus_hour)}, 8.0F),
                 std::move(reset_btn), au::Text{au::TextProps().set_content(*readout)}},
                8.0F));
        }

        // 联动 2：hour/minute 选择（按钮 select 或直接点击控件）驱动模拟时钟预览与 on_change 计数。
        {
            auto count = std::make_shared<au::State<int>>(0);
            auto preview =
                std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"clock preview = 09:05"});
            auto count_text =
                std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"on_change count = 0"});
            auto picker = std::make_shared<au::TimePicker>(au::TimeOfDay{.hour = 9, .minute = 5});
            au::TimePicker *raw = picker.get();
            picker->set_on_change([count, preview, count_text](au::TimeOfDay t) -> void {
                count->set(count->get() + 1);
                preview->set(au::LocalizedString{"clock preview = " + format_time(t)});
                count_text->set(au::LocalizedString{"on_change count = " + std::to_string(count->get())});
            });
            au::Button select_0905{au::ButtonProps().set_label("select(09:05)")};
            select_0905.on_click = [raw]() -> void { raw->select(au::TimeOfDay{.hour = 9, .minute = 5}); };
            au::Button select_0307{au::ButtonProps().set_label("select(03:07)")};
            select_0307.on_click = [raw]() -> void { raw->select(au::TimeOfDay{.hour = 3, .minute = 7}); };
            au::Button plus_15{au::ButtonProps().set_label("+15 min")};
            plus_15.on_click = [raw]() -> void { raw->add_minutes(15); };
            au::Button minus_15{au::ButtonProps().set_label("-15 min")};
            minus_15.on_click = [raw]() -> void { raw->add_minutes(-15); };
            au::Node node{std::shared_ptr<au::Widget>(picker)};
            picker.reset();
            linkages.push_back(demo_group(
                {demo_prop_label(
                     "hour/minute selection (click control or buttons) x simulated clock preview x on_change count"),
                 make_row({std::move(node), au::Text{au::TextProps().set_content(*preview)},
                           au::Text{au::TextProps().set_content(*count_text)}},
                          16.0F),
                 make_row({std::move(select_0905), std::move(select_0307), std::move(plus_15), std::move(minus_15)},
                          8.0F)},
                8.0F));
        }

        // 联动 3：Theme surface 明暗切换下回落实例 vs 显式配色实例可读性对照。
        {
            auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
            auto dark_mode = std::make_shared<bool>(false);
            auto theme_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"theme = light"});
            const au::TimeOfDay chosen{.hour = 14, .minute = 30};
            au::Node inherited = make_time_picker([chosen](au::TimePicker &p) { p.select(chosen); });
            au::Node explicit_picker = make_time_picker([chosen](au::TimePicker &p) {
                p.select(chosen);
                p.set_background_color(au::Color{255, 247, 237});
                p.set_border_color(au::Color{234, 88, 12});
                p.set_text_color(au::Color{120, 53, 15});
            });
            au::Node row = make_row({demo_prop_specimen("inherited colors (follow theme)", std::move(inherited)),
                                     demo_prop_specimen("explicit bg/border/text (fixed)", std::move(explicit_picker))},
                                    16.0F);
            au::Node provider = au::Node{au::ThemeProvider{*theme_state, std::move(row)}};
            au::Button toggle{au::ButtonProps().set_label("toggle light / dark")};
            toggle.on_click = [theme_state, dark_mode, theme_readout]() -> void {
                *dark_mode = !*dark_mode;
                theme_state->set(*dark_mode ? au::Theme::dark() : au::Theme::light());
                theme_readout->set(au::LocalizedString{*dark_mode ? "theme = dark" : "theme = light"});
            };
            linkages.push_back(demo_group(
                {demo_prop_label(
                     "ThemeProvider light/dark: inherited surface/border/text vs explicit colors readability"),
                 std::move(provider), std::move(toggle), au::Text{au::TextProps().set_content(*theme_readout)}},
                10.0F));
        }

        time_sections.push_back(demo_group(std::move(linkages), 14.0F));
    }

    // =================== ColorPicker ===================
    std::vector<au::Node> color_sections;

    // ---- ColorPicker 1 Default ----
    {
        au::ColorPicker picker;
        auto readout = std::make_shared<au::State<au::LocalizedString>>(
            au::LocalizedString{"default ColorPicker(): selected = " + format_color(picker.selected_color())});
        picker.set_on_change([readout](au::Color c) -> void {
            readout->set(au::LocalizedString{"on_change(Color): selected = " + format_color(c)});
        });
        color_sections.push_back(demo_group(
            {demo_prop_label("default ColorPicker(): default 16-color palette, selected = black; click a swatch"),
             make_row({au::Node{std::move(picker)}, au::Text{au::TextProps().set_content(*readout)}}, 16.0F)},
            8.0F));
    }

    // ---- ColorPicker 2 Properties ----
    {
        std::vector<au::Node> props;
        props.push_back(demo_group(
            {demo_prop_label(
                 "color (no set_color: via select(Color) or ctor): default black / red / blue / translucent"),
             make_row({demo_prop_specimen("default black", make_color_picker()),
                       demo_prop_specimen("red RGBA(220,53,69,255)", make_color_picker([](au::ColorPicker &p) {
                                              p.select(au::Color{220, 53, 69, 255});
                                          }))},
                      16.0F),
             make_row({demo_prop_specimen("blue RGBA(0,122,255,255)", make_color_picker([](au::ColorPicker &p) {
                                              p.select(au::Color{0, 122, 255, 255});
                                          })),
                       demo_prop_specimen("translucent RGBA(0,122,255,128)", make_color_picker([](au::ColorPicker &p) {
                                              p.select(au::Color{0, 122, 255, 128});
                                          }))},
                      16.0F)},
            6.0F));
        const au::Color blue{0, 122, 255, 255};
        props.push_back(
            demo_prop_pair("accent_color: inherited (theme.primary) / explicit pink (selected swatch outline)",
                           make_color_picker([blue](au::ColorPicker &p) { p.select(blue); }),
                           make_color_picker([blue](au::ColorPicker &p) {
                               p.select(blue);
                               p.set_accent_color(au::Color{236, 72, 153});
                           })));
        props.push_back(demo_group(
            {demo_prop_label("set_palette(vector<Color>) (public supplement): 4-color palette vs 12-color palette"),
             make_row({demo_prop_specimen("palette 4 colors (1 row)", make_color_picker([](au::ColorPicker &p) {
                                              p.set_palette({au::Color{220, 53, 69}, au::Color{40, 167, 69},
                                                             au::Color{0, 122, 255}, au::Color{255, 200, 0}});
                                          })),
                       demo_prop_specimen("palette 12 colors (2 rows)", make_color_picker([](au::ColorPicker &p) {
                                              p.set_palette({au::Color{0, 0, 0}, au::Color{96, 96, 96},
                                                             au::Color{255, 255, 255}, au::Color{40, 167, 69},
                                                             au::Color{0, 190, 190}, au::Color{0, 122, 255},
                                                             au::Color{88, 86, 214}, au::Color{175, 82, 222},
                                                             au::Color{255, 128, 0}, au::Color{255, 200, 0},
                                                             au::Color{139, 87, 42}, au::Color{24, 40, 72}});
                                          }))},
                      16.0F)},
            6.0F));
        props.push_back(
            demo_prop_label("selected() returns State<Color>: live readout and preview are exercised in linkages"));
        color_sections.push_back(demo_group(std::move(props), 12.0F));
    }

    // ---- ColorPicker 3 Linkages ----
    {
        std::vector<au::Node> linkages;

        // 联动 1：选色即改外部组件（select 或点击色板 -> on_change -> State<Color> -> 预览背景 + 文字 + RGBA 读数）。
        {
            auto preview_color = std::make_shared<au::State<au::Color>>(au::Color{0, 122, 255, 255});
            auto readout = std::make_shared<au::State<au::LocalizedString>>(
                au::LocalizedString{"external State<Color> = " + format_color(preview_color->get())});
            auto picker = std::make_shared<au::ColorPicker>(au::Color{0, 122, 255, 255});
            au::ColorPicker *raw = picker.get();
            picker->set_on_change([preview_color, readout](au::Color c) -> void {
                preview_color->set(c);
                readout->set(au::LocalizedString{"on_change -> external State<Color> = " + format_color(c)});
            });
            au::Button red_btn{au::ButtonProps().set_label("select red")};
            red_btn.on_click = [raw]() -> void { raw->select(au::Color{220, 53, 69, 255}); };
            au::Button blue_btn{au::ButtonProps().set_label("select blue")};
            blue_btn.on_click = [raw]() -> void { raw->select(au::Color{0, 122, 255, 255}); };
            au::Button translucent_btn{au::ButtonProps().set_label("select translucent")};
            translucent_btn.on_click = [raw]() -> void { raw->select(au::Color{0, 122, 255, 128}); };
            au::Node node{std::shared_ptr<au::Widget>(picker)};
            picker.reset();
            auto preview = std::make_shared<ColorPreview>(preview_color, "ColorPreview");
            au::Node preview_node{std::shared_ptr<au::Widget>(preview)};
            preview.reset();
            linkages.push_back(
                demo_group({demo_prop_label("select(Color) or swatch click -> on_change -> external State<Color> -> "
                                            "preview background + RGBA readout"),
                            make_row({std::move(node), std::move(preview_node)}, 16.0F),
                            make_row({std::move(red_btn), std::move(blue_btn), std::move(translucent_btn)}, 8.0F),
                            au::Text{au::TextProps().set_content(*readout)}},
                           8.0F));
        }

        // 联动 2：set_palette 更换色板 × 当前已选色保留行为（换色板不改选中值；旧色不在新色板时无高亮）。
        {
            auto readout = std::make_shared<au::State<au::LocalizedString>>(
                au::LocalizedString{"palette size = 16 (default) | selected = RGBA(220,53,69,255) (retained)"});
            auto picker = std::make_shared<au::ColorPicker>(au::Color{220, 53, 69, 255});
            au::ColorPicker *raw = picker.get();
            auto refresh = [raw, readout]() -> void {
                readout->set(au::LocalizedString{"palette size = " + std::to_string(raw->palette().size()) +
                                                 " | selected = " + format_color(raw->selected_color()) +
                                                 " (set_palette does not change selected color)"});
            };
            refresh();
            au::Button pal4{au::ButtonProps().set_label("palette 4 (red inside)")};
            pal4.on_click = [raw, refresh]() -> void {
                raw->set_palette({au::Color{220, 53, 69, 255}, au::Color{40, 167, 69, 255}, au::Color{0, 122, 255, 255},
                                  au::Color{255, 200, 0, 255}});
                refresh();
            };
            au::Button pal12{au::ButtonProps().set_label("palette 12 (red absent)")};
            pal12.on_click = [raw, refresh]() -> void {
                raw->set_palette({au::Color{0, 0, 0}, au::Color{96, 96, 96}, au::Color{255, 255, 255},
                                  au::Color{40, 167, 69}, au::Color{0, 190, 190}, au::Color{0, 122, 255},
                                  au::Color{88, 86, 214}, au::Color{175, 82, 222}, au::Color{255, 128, 0},
                                  au::Color{255, 200, 0}, au::Color{139, 87, 42}, au::Color{24, 40, 72}});
                refresh();
            };
            au::Node node{std::shared_ptr<au::Widget>(picker)};
            picker.reset();
            linkages.push_back(demo_group(
                {demo_prop_label(
                     "set_palette(4) vs set_palette(12) x selected color retention and highlight behavior readout"),
                 std::move(node), make_row({std::move(pal4), std::move(pal12)}, 8.0F),
                 au::Text{au::TextProps().set_content(*readout)}},
                8.0F));
        }

        // 联动 3：accent_color 回落 vs 显式 × ThemeProvider 切换主题色。
        {
            auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
            auto dark_mode = std::make_shared<bool>(false);
            auto theme_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"theme = light"});
            const au::Color blue{0, 122, 255, 255};
            au::Node inherited = make_color_picker([blue](au::ColorPicker &p) { p.select(blue); });
            au::Node explicit_picker = make_color_picker([blue](au::ColorPicker &p) {
                p.select(blue);
                p.set_accent_color(au::Color{236, 72, 153});
            });
            au::Node row =
                make_row({demo_prop_specimen("accent=inherited (follows theme.primary)", std::move(inherited)),
                          demo_prop_specimen("accent=explicit pink (fixed)", std::move(explicit_picker))},
                         16.0F);
            au::Node provider = au::Node{au::ThemeProvider{*theme_state, std::move(row)}};
            au::Button toggle{au::ButtonProps().set_label("toggle light / dark")};
            toggle.on_click = [theme_state, dark_mode, theme_readout]() -> void {
                *dark_mode = !*dark_mode;
                theme_state->set(*dark_mode ? au::Theme::dark() : au::Theme::light());
                theme_readout->set(au::LocalizedString{*dark_mode ? "theme = dark" : "theme = light"});
            };
            linkages.push_back(demo_group(
                {demo_prop_label("accent_color inherited vs explicit x ThemeProvider light/dark theme color switch"),
                 std::move(provider), std::move(toggle), au::Text{au::TextProps().set_content(*theme_readout)}},
                10.0F));
        }

        color_sections.push_back(demo_group(std::move(linkages), 14.0F));
    }

    // =================== Assemble ===================
    au::Column page{
        std::move(legacy_card),
        gap(16.0F),
        demo_section_block("DatePicker - 1 Default", std::move(date_sections[0])),
        gap(16.0F),
        demo_section_block("DatePicker - 2 Properties", std::move(date_sections[1])),
        gap(16.0F),
        demo_section_block("DatePicker - 3 Linkages", std::move(date_sections[2])),
        gap(16.0F),
        demo_section_block("TimePicker - 1 Default", std::move(time_sections[0])),
        gap(16.0F),
        demo_section_block("TimePicker - 2 Properties", std::move(time_sections[1])),
        gap(16.0F),
        demo_section_block("TimePicker - 3 Linkages", std::move(time_sections[2])),
        gap(16.0F),
        demo_section_block("ColorPicker - 1 Default", std::move(color_sections[0])),
        gap(16.0F),
        demo_section_block("ColorPicker - 2 Properties", std::move(color_sections[1])),
        gap(16.0F),
        demo_section_block("ColorPicker - 3 Linkages", std::move(color_sections[2])),
    };
    page.set_cross_axis_alignment(au::CrossAxisAlignment::Stretch);

    return run_demo(au::Node{au::Scroll{std::move(page)}}, "Pickers · Aurora Demo", 560.0F, 420.0F);
}
