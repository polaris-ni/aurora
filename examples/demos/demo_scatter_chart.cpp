// ScatterChart demo (three sections):
//   1 Default    - original two-series scatter with numeric axes and last_tap callback preserved.
//   2 Properties - all 6 ScatterChartProps: series (name/points explicit x,y/color default palette vs explicit/
//                  dot_radius 4 vs 8), show_crosshair off/on, axis_x/axis_y (visible/label/tick_count/min/max/
//                  show_grid_lines/include_zero), legend visible + Top/Bottom/Right, padding compact/roomy.
//   3 Linkages   - on_point_tapped resolves series name and actual (x,y) from irregular points; grow dot_radius;
//                  toggle axis domain auto vs fixed 0..50 with include_zero; cycle legend; toggle crosshair.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto small_scatter(au::ScatterChartProps props, float w = 290.0F, float h = 150.0F)
    -> std::shared_ptr<au::ScatterChart> {
    auto chart = std::make_shared<au::ScatterChart>(std::move(props));
    chart->set_modifier(au::Modifier{}.width(w).height(h));
    return chart;
}

auto sample_series(char name, float radius, bool explicit_color) -> au::ScatterSeries {
    au::ScatterSeries s;
    s.name = std::string(1, name);
    s.points = {{.x = 1.0, .y = 2.0}, {.x = 2.5, .y = 4.0}, {.x = 4.0, .y = 3.0}, {.x = 6.5, .y = 6.0}};
    s.dot_radius = radius;
    if (explicit_color) {
        s.color = name == 'A' ? pal::AURORA_PRIMARY : pal::AURORA_OK;
    }
    return s;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original scatter chart preserved.
    const auto last_tap = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"(no tap yet)"});
    au::ScatterSeries a{};
    a.name = "A";
    a.points = {
        {.x = 1.0, .y = 2.0}, {.x = 2.5, .y = 4.0}, {.x = 4.0, .y = 3.0}, {.x = 5.5, .y = 6.0}, {.x = 7.0, .y = 5.0}};
    au::ScatterSeries b{};
    b.name = "B";
    b.points = {{.x = 1.5, .y = 1.0}, {.x = 3.0, .y = 2.5}, {.x = 5.0, .y = 4.5}, {.x = 6.5, .y = 3.5}};
    b.dot_radius = 5.0F;
    au::ScatterChart chart{au::ScatterChartProps().set_series({a, b})};
    chart.set_axis_x(au::ChartAxisSpec{.label = "x", .tick_count = 5});
    chart.set_axis_y(au::ChartAxisSpec{.label = "y", .tick_count = 5});
    chart.set_modifier(au::Modifier{}.height(240.0F));
    chart.on_point_tapped = [last_tap](int series_idx, int point_idx) -> void {
        last_tap->set(au::LocalizedString{"tapped series " + std::to_string(series_idx) + " / point " +
                                          std::to_string(point_idx)});
    };
    au::Column original{GradientTitle{"ScatterChart widget"}, gap(12), std::move(chart), gap(8),
                        au::Text{au::TextProps().set_content(*last_tap)}};
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("series: irregular explicit ChartPoint(x,y) lists; default color palette vs explicit series "
                        "color; ScatterSeries.dot_radius 3 vs 9"));
    auto p_one = small_scatter(au::ScatterChartProps().set_series({sample_series('A', 3.0F, false)}));
    auto p_multi =
        small_scatter(au::ScatterChartProps()
                          .set_series({sample_series('A', 8.0F, true), sample_series('B', 4.0F, false)})
                          .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Top}));
    props.emplace_back(
        au::Row{demo_prop_specimen("single series default palette radius=3", au::Node{p_one}),
                demo_prop_specimen("two series explicit A color, radius A=8 B=4, legend Top", au::Node{p_multi})});

    auto p_axis1 = small_scatter(
        au::ScatterChartProps()
            .set_series({sample_series('A', 4.0F, true)})
            .set_show_crosshair(false)
            .set_axis_x(
                au::ChartAxisSpec{.visible = true, .label = "auto x", .tick_count = 4, .show_grid_lines = false})
            .set_axis_y(au::ChartAxisSpec{.visible = true, .label = "auto y", .tick_count = 4, .include_zero = true}));
    auto p_axis2 = small_scatter(au::ScatterChartProps()
                                     .set_series({sample_series('A', 4.0F, true)})
                                     .set_show_crosshair(true)
                                     .set_axis_x(au::ChartAxisSpec{.visible = true,
                                                                   .label = "fixed 0..50",
                                                                   .tick_count = 3,
                                                                   .min = 0.0,
                                                                   .max = 50.0,
                                                                   .show_grid_lines = true,
                                                                   .include_zero = false})
                                     .set_axis_y(au::ChartAxisSpec{.visible = true,
                                                                   .label = "fixed 0..50",
                                                                   .tick_count = 3,
                                                                   .min = 0.0,
                                                                   .max = 50.0,
                                                                   .show_grid_lines = true,
                                                                   .include_zero = false}));
    props.push_back(
        demo_prop_label("show_crosshair false vs true; axis_x/axis_y ChartAxisSpec visible, label, tick_count, min/max "
                        "fixed 0..50 vs auto, show_grid_lines, include_zero"));
    props.emplace_back(
        au::Row{demo_prop_specimen("crosshair=false, auto domain include_zero=true", au::Node{p_axis1}),
                demo_prop_specimen("crosshair=true, fixed 0..50 include_zero=false", au::Node{p_axis2})});

    auto leg_specs =
        au::ScatterChartProps().set_series({sample_series('A', 5.0F, true), sample_series('B', 4.0F, false)});
    auto p_leg_top =
        small_scatter(leg_specs.set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Top}));
    auto p_leg_bottom = small_scatter(
        leg_specs.set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Bottom}));
    auto p_leg_right = small_scatter(
        leg_specs.set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Right}));
    auto p_leg_hidden =
        small_scatter(leg_specs.set_legend(au::ChartLegendSpec{.visible = false})
                          .set_padding(au::EdgeInsets{.left = 22.0F, .top = 16.0F, .right = 22.0F, .bottom = 16.0F}));
    props.push_back(
        demo_prop_label("legend positions Top / Bottom / Right, visible=false, padding EdgeInsets{22,16,22,16}"));
    props.emplace_back(au::Row{demo_prop_specimen("legend Top", au::Node{p_leg_top}),
                               demo_prop_specimen("legend Bottom", au::Node{p_leg_bottom})});
    props.emplace_back(au::Row{demo_prop_specimen("legend Right", au::Node{p_leg_right}),
                               demo_prop_specimen("legend hidden + padding", au::Node{p_leg_hidden})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    struct ScatterData {
        std::vector<au::ScatterSeries> series;
        bool big_dots = false;
        bool fixed_domain = false;
        int legend_cycle = 0;
        bool crosshair = true;
    };
    auto data = std::make_shared<ScatterData>();
    data->series = {sample_series('P', 4.0F, true), sample_series('N', 5.0F, false)};
    data->series[0].name = "positive";
    data->series[1].name = "negative";
    data->series[0].points = {{.x = 1.0, .y = 1.5}, {.x = 2.0, .y = 3.0}, {.x = 4.0, .y = 6.5}, {.x = 7.0, .y = 9.0}};
    data->series[1].points = {{.x = 1.0, .y = 9.0}, {.x = 3.0, .y = 7.0}, {.x = 5.0, .y = 4.0}, {.x = 8.0, .y = 2.0}};
    auto live = small_scatter(au::ScatterChartProps().set_series(data->series), 440.0F, 190.0F);
    auto tap_info = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"click near a point to inspect series name and actual (x, y)"});
    auto status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"dot_radius=4/5 axis=auto include_zero=true legend=Top crosshair=true"});
    auto refresh = [data, status]() -> void {
        static const char *names[] = {"Top", "Bottom", "Right"};
        status->set(au::LocalizedString{
            std::string{"dot_radius="} + (data->big_dots ? "9/10" : "4/5") +
            " axis=" + (data->fixed_domain ? "fixed0..50(include_zero=false)" : "auto(include_zero=true)") +
            " legend=" + names[data->legend_cycle % 3] + " crosshair=" + (data->crosshair ? "true" : "false")});
    };
    live->on_point_tapped = [data, tap_info](int series_idx, int point_idx) -> void {
        if (series_idx >= 0 && static_cast<std::size_t>(series_idx) < data->series.size()) {
            const auto &s = data->series[static_cast<std::size_t>(series_idx)];
            if (point_idx >= 0 && static_cast<std::size_t>(point_idx) < s.points.size()) {
                const auto &p = s.points[static_cast<std::size_t>(point_idx)];
                tap_info->set(au::LocalizedString{"series[" + std::to_string(series_idx) + "]=" + s.name + " point[" +
                                                  std::to_string(point_idx) + "]=(" + std::to_string(p.x) + ", " +
                                                  std::to_string(p.y) + ")"});
            }
        }
    };
    auto b_radius = std::make_shared<au::Button>(au::ButtonProps().set_label("enlarge dot_radius 9/10"));
    b_radius->on_click = [live, data, refresh]() -> void {
        data->big_dots = !data->big_dots;
        data->series[0].dot_radius = data->big_dots ? 9.0F : 4.0F;
        data->series[1].dot_radius = data->big_dots ? 10.0F : 5.0F;
        live->set_series(data->series);
        refresh();
    };
    auto b_domain =
        std::make_shared<au::Button>(au::ButtonProps().set_label("toggle auto vs fixed 0..50 + include_zero"));
    b_domain->on_click = [live, data, refresh]() -> void {
        data->fixed_domain = !data->fixed_domain;
        if (data->fixed_domain) {
            live->set_axis_x(au::ChartAxisSpec{.label = "x fixed", .min = 0.0, .max = 50.0, .include_zero = false});
            live->set_axis_y(au::ChartAxisSpec{.label = "y fixed", .min = 0.0, .max = 50.0, .include_zero = false});
        } else {
            live->set_axis_x(au::ChartAxisSpec{.label = "x"});
            live->set_axis_y(au::ChartAxisSpec{.label = "y"});
        }
        refresh();
    };
    auto b_legend = std::make_shared<au::Button>(au::ButtonProps().set_label("cycle legend Top/Bottom/Right"));
    b_legend->on_click = [live, data, refresh]() -> void {
        data->legend_cycle = (data->legend_cycle + 1) % 3;
        const auto pos = data->legend_cycle == 0
                             ? au::LegendPosition::Top
                             : (data->legend_cycle == 1 ? au::LegendPosition::Bottom : au::LegendPosition::Right);
        live->set_legend(au::ChartLegendSpec{.visible = true, .position = pos});
        refresh();
    };
    auto b_cross = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle crosshair"));
    b_cross->on_click = [live, data, refresh]() -> void {
        data->crosshair = !data->crosshair;
        live->set_show_crosshair(data->crosshair);
        refresh();
    };
    au::Node linkages_body = demo_group(
        {demo_prop_label(
             "ScatterChart linkage: two irregular point series (positive vs negative correlation) with default vs "
             "explicit color; tap detail resolves real coordinates; enlarging dot_radius keeps accurate hit indices"),
         au::Row{au::Node{b_radius}, au::Node{b_domain}, au::Node{b_legend}, au::Node{b_cross}},
         au::Text{au::TextProps().set_content(*status)}, au::Text{au::TextProps().set_content(*tap_info)},
         au::Node{live}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "ScatterChart · Aurora Demo", 640.0F, 420.0F, "scatter_chart");
}
