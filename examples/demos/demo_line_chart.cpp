// LineChart demo (three sections):
//   1 Default    - original cpu/mem LineChart, last_tap callback and Sparkline block preserved.
//   2 Properties - all 10 LineChartProps: series (single vs three, default palette vs explicit color), categories,
//                  show_dots false/true, line_width 1.5/3.0, dot_radius 2/6 (with show_dots=true), show_crosshair
//                  off/on, axis_x/axis_y specs (visible/label/tick_count/min/max/show_grid_lines/include_zero), legend
//                  visible + Top/Bottom/Right, padding compact/roomy.
//   3 Linkages   - live monitoring: append samples button shrinks window to latest 10 points; toggle show_dots,
//                  line_width 1.5/3.0, dot_radius 2/6, show_crosshair, axis_y auto vs fixed [0,100]; on_point_tapped
//                  resolves series name, category label and value from stored windows.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto small_line(au::LineChartProps props, float w = 290.0F, float h = 150.0F) -> std::shared_ptr<au::LineChart> {
    auto chart = std::make_shared<au::LineChart>(std::move(props));
    chart->set_modifier(au::Modifier{}.width(w).height(h));
    return chart;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original LineChart + Sparkline preserved.
    const auto last_tap = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"(no tap yet)"});
    au::LineChart chart{au::LineChartProps()
                            .set_series({
                                au::ChartSeries{.name = "cpu", .values = {12.0, 18.0, 9.0, 24.0, 15.0, 20.0}},
                                au::ChartSeries{.name = "mem", .values = {8.0, 10.0, 14.0, 12.0, 18.0, 16.0}},
                            })
                            .set_categories({"Mon", "Tue", "Wed", "Thu", "Fri", "Sat"})};
    chart.set_axis_y(au::ChartAxisSpec{.label = "usage (%)", .tick_count = 5});
    chart.set_modifier(au::Modifier{}.height(220.0F));
    chart.on_point_tapped = [last_tap](int series_idx, int point_idx) -> void {
        last_tap->set(au::LocalizedString{"tapped series " + std::to_string(series_idx) + " / point " +
                                          std::to_string(point_idx)});
    };
    au::Sparkline spark{
        au::SparklineProps().set_values({4.0, 6.0, 3.0, 8.0, 5.0, 9.0, 7.0, 11.0}).set_line_width(2.0F)};
    spark.set_color(pal::AURORA_PRIMARY);
    spark.set_modifier(au::Modifier{}.width(200.0F).height(40.0F));
    au::Column original{
        GradientTitle{"LineChart widget"},
        gap(12),
        std::move(chart),
        gap(8),
        au::Text{au::TextProps().set_content(*last_tap)},
        gap(16),
        au::Text{"Sparkline (no axes / no legend)"},
        gap(8),
        std::move(spark),
    };
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("series: single series (default palette) vs three series with explicit optional color; "
                        "categories supply x labels"));
    auto p_single = small_line(au::LineChartProps()
                                   .set_series({au::ChartSeries{.name = "only", .values = {3.0, 8.0, 5.0, 9.0}}})
                                   .set_categories({"a", "b", "c", "d"}));
    auto p_three = small_line(
        au::LineChartProps()
            .set_series({au::ChartSeries{.name = "r", .values = {2.0, 6.0, 4.0, 8.0}, .color = pal::AURORA_DANGER},
                         au::ChartSeries{.name = "g", .values = {5.0, 4.0, 7.0, 6.0}, .color = pal::AURORA_OK},
                         au::ChartSeries{.name = "b", .values = {7.0, 8.0, 6.0, 9.0}, .color = pal::AURORA_PRIMARY}})
            .set_categories({"Mon", "Tue", "Wed", "Thu"}));
    props.emplace_back(au::Row{demo_prop_specimen("single series default color", au::Node{p_single}),
                               demo_prop_specimen("three series explicit colors", au::Node{p_three})});

    auto p_nodots = small_line(au::LineChartProps()
                                   .set_series({au::ChartSeries{.name = "w", .values = {2.0, 5.0, 3.0, 8.0, 6.0}}})
                                   .set_categories({"1", "2", "3", "4", "5"})
                                   .set_show_dots(false)
                                   .set_line_width(1.5F));
    auto p_dots = small_line(au::LineChartProps()
                                 .set_series({au::ChartSeries{.name = "w", .values = {2.0, 5.0, 3.0, 8.0, 6.0}}})
                                 .set_categories({"1", "2", "3", "4", "5"})
                                 .set_show_dots(true)
                                 .set_line_width(3.0F)
                                 .set_dot_radius(6.0F));
    props.push_back(demo_prop_label(
        "show_dots false vs true; line_width 1.5 vs 3.0; dot_radius default-ish 2? explicit 6 (with show_dots=true)"));
    props.emplace_back(au::Row{demo_prop_specimen("dots off, width=1.5", au::Node{p_nodots}),
                               demo_prop_specimen("dots on, width=3.0, dot_radius=6", au::Node{p_dots})});

    auto p_cross_off = small_line(au::LineChartProps()
                                      .set_series({au::ChartSeries{.name = "v", .values = {4.0, 9.0, 5.0, 7.0}}})
                                      .set_categories({"a", "b", "c", "d"})
                                      .set_show_crosshair(false)
                                      .set_show_dots(true)
                                      .set_dot_radius(2.0F));
    auto p_cross_on =
        small_line(au::LineChartProps()
                       .set_series({au::ChartSeries{.name = "v", .values = {4.0, 9.0, 5.0, 7.0}}})
                       .set_categories({"a", "b", "c", "d"})
                       .set_show_crosshair(true)
                       .set_axis_x(au::ChartAxisSpec{
                           .visible = true, .label = "category", .tick_count = 4, .show_grid_lines = false})
                       .set_axis_y(au::ChartAxisSpec{.visible = true,
                                                     .label = "fixed 0..100",
                                                     .tick_count = 3,
                                                     .min = 0.0,
                                                     .max = 100.0,
                                                     .show_grid_lines = true,
                                                     .include_zero = true}));
    props.push_back(
        demo_prop_label("show_crosshair false vs true; axis_x visible/label/tick_count=4/show_grid_lines=false; axis_y "
                        "fixed min=0 max=100 include_zero=true; dot_radius=2"));
    props.emplace_back(
        au::Row{demo_prop_specimen("crosshair=false dots radius=2", au::Node{p_cross_off}),
                demo_prop_specimen("crosshair=true, axis labels + fixed y 0..100", au::Node{p_cross_on})});

    auto leg_data = []() -> au::LineChartProps {
        return au::LineChartProps()
            .set_series({au::ChartSeries{.name = "s1", .values = {3.0, 5.0, 7.0}},
                         au::ChartSeries{.name = "s2", .values = {6.0, 4.0, 8.0}}})
            .set_categories({"x", "y", "z"});
    };
    auto p_leg_top =
        small_line(leg_data().set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Top}));
    auto p_leg_bottom =
        small_line(leg_data().set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Bottom}));
    auto p_leg_right =
        small_line(leg_data().set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Right}));
    auto p_leg_hidden =
        small_line(leg_data()
                       .set_legend(au::ChartLegendSpec{.visible = false})
                       .set_padding(au::EdgeInsets{.left = 24.0F, .top = 18.0F, .right = 24.0F, .bottom = 18.0F}));
    props.push_back(demo_prop_label(
        "legend positions Top / Bottom / Right and visible=false with padding EdgeInsets{24,18,24,18}"));
    props.emplace_back(au::Row{demo_prop_specimen("legend Top", au::Node{p_leg_top}),
                               demo_prop_specimen("legend Bottom", au::Node{p_leg_bottom})});
    props.emplace_back(au::Row{demo_prop_specimen("legend Right", au::Node{p_leg_right}),
                               demo_prop_specimen("legend hidden + padding", au::Node{p_leg_hidden})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    struct LineData {
        std::vector<au::ChartSeries> series;
        std::vector<std::string> categories;
        bool dots = true;
        bool thick = false;
        bool big_dots = false;
        bool crosshair = true;
        bool fixed_axis = false;
    };
    auto data = std::make_shared<LineData>();
    data->series = {
        au::ChartSeries{.name = "cpu", .values = {12.0, 18.0, 9.0, 24.0, 15.0, 20.0}, .color = pal::AURORA_PRIMARY},
        au::ChartSeries{.name = "mem", .values = {8.0, 10.0, 14.0, 12.0, 18.0, 16.0}, .color = pal::AURORA_ACCENT}};
    data->categories = {"t0", "t1", "t2", "t3", "t4", "t5"};
    auto live =
        small_line(au::LineChartProps().set_series(data->series).set_categories(data->categories).set_show_dots(true),
                   440.0F, 180.0F);
    auto tap_info = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"click a data point to inspect series / category / value"});
    auto status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"samples=6 dots=true width=1.5 dot_radius=2 crosshair=true axis=auto"});
    auto refresh = [data, status]() -> void {
        status->set(au::LocalizedString{
            "samples=" + std::to_string(data->categories.size()) + " dots=" + (data->dots ? "true" : "false") +
            " width=" + (data->thick ? "3.0" : "1.5") + " dot_radius=" + (data->big_dots ? "6" : "2") + " crosshair=" +
            (data->crosshair ? "true" : "false") + " axis=" + (data->fixed_axis ? "fixed0..100" : "auto")});
    };
    live->on_point_tapped = [data, tap_info](int series_idx, int point_idx) -> void {
        if (series_idx >= 0 && static_cast<std::size_t>(series_idx) < data->series.size() && point_idx >= 0 &&
            static_cast<std::size_t>(point_idx) < data->categories.size()) {
            const auto &s = data->series[static_cast<std::size_t>(series_idx)];
            const double v = static_cast<std::size_t>(point_idx) < s.values.size()
                                 ? s.values[static_cast<std::size_t>(point_idx)]
                                 : 0.0;
            tap_info->set(au::LocalizedString{"series[" + std::to_string(series_idx) + "]=" + s.name +
                                              " category=" + data->categories[static_cast<std::size_t>(point_idx)] +
                                              " value=" + std::to_string(v)});
        }
    };
    auto b_append = std::make_shared<au::Button>(au::ButtonProps().set_label("append sample (keep last 10)"));
    b_append->on_click = [live, data, refresh]() -> void {
        static int tick = 6;
        for (std::size_t s = 0; s < data->series.size(); ++s) {
            const double last = data->series[s].values.back();
            const double delta = ((tick + static_cast<int>(s)) % 3 == 0) ? 4.0 : -2.0;
            data->series[s].values.push_back(last + delta + static_cast<double>(s));
            if (data->series[s].values.size() > 10) {
                data->series[s].values.erase(data->series[s].values.begin());
            }
        }
        data->categories.push_back("t" + std::to_string(tick));
        if (data->categories.size() > 10) {
            data->categories.erase(data->categories.begin());
        }
        ++tick;
        live->set_series(data->series);
        live->set_categories(data->categories);
        refresh();
    };
    auto b_dots = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle show_dots"));
    b_dots->on_click = [live, data, refresh]() -> void {
        data->dots = !data->dots;
        live->set_show_dots(data->dots);
        refresh();
    };
    auto b_width = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle line_width 1.5/3.0"));
    b_width->on_click = [live, data, refresh]() -> void {
        data->thick = !data->thick;
        live->set_line_width(data->thick ? 3.0F : 1.5F);
        refresh();
    };
    auto b_radius = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle dot_radius 2/6"));
    b_radius->on_click = [live, data, refresh]() -> void {
        data->big_dots = !data->big_dots;
        live->set_dot_radius(data->big_dots ? 6.0F : 2.0F);
        refresh();
    };
    auto b_cross = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle show_crosshair"));
    b_cross->on_click = [live, data, refresh]() -> void {
        data->crosshair = !data->crosshair;
        live->set_show_crosshair(data->crosshair);
        refresh();
    };
    auto b_axis = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle axis_y auto / fixed [0,100]"));
    b_axis->on_click = [live, data, refresh]() -> void {
        data->fixed_axis = !data->fixed_axis;
        if (data->fixed_axis) {
            live->set_axis_y(
                au::ChartAxisSpec{.label = "percent", .tick_count = 5, .min = 0.0, .max = 100.0, .include_zero = true});
        } else {
            live->set_axis_y(au::ChartAxisSpec{.label = "usage"});
        }
        refresh();
    };
    au::Node linkages_body = demo_group(
        {demo_prop_label("LineChart live monitoring: append sample keeps a sliding window of 10 points; dense data is "
                         "more readable with dots off, sparse with dots on; crosshair shows value box on hover"),
         au::Row{au::Node{b_append}, au::Node{b_dots}, au::Node{b_width}, au::Node{b_radius}, au::Node{b_cross},
                 au::Node{b_axis}},
         au::Text{au::TextProps().set_content(*status)}, au::Text{au::TextProps().set_content(*tap_info)},
         au::Node{live}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "LineChart · Aurora Demo", 640.0F, 560.0F, "line_chart");
}
