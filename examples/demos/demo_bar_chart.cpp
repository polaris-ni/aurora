// BarChart demo (three sections):
//   1 Default    - original grouped + stacked bar charts and last_tap callback preserved.
//   2 Properties - all 10 BarChartProps: series (name/values/color default palette vs explicit; single vs multi),
//                  categories, stacked false/true, bar_width_ratio 0.4/0.85, bar_corner_radius 0/8, show_crosshair
//                  off/on, axis_x/axis_y (visible/label/tick_count/min/max/show_grid_lines/include_zero), legend
//                  (visible + Top/ Bottom/Right), padding EdgeInsets compact vs roomy.
//   3 Linkages   - on_point_tapped resolves series name/category/value from stored data; buttons toggle stacked,
//                  cycle legend position, add category, switch axis domain auto vs fixed 40..50 + include_zero,
//                  bar_width 0.4/0.85, corner radius 0/8, crosshair on/off.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto small_bar(au::BarChartProps props, float h = 140.0F) -> std::shared_ptr<au::BarChart> {
    auto chart = std::make_shared<au::BarChart>(std::move(props));
    chart->set_modifier(au::Modifier{}.width(290.0F).height(h));
    return chart;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original grouped + stacked bar charts preserved.
    const auto last_tap = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"(no tap yet)"});
    au::BarChart grouped{au::BarChartProps()
                             .set_series({
                                 au::ChartSeries{.name = "2024", .values = {12.0, 18.0, 9.0, 24.0, 15.0}},
                                 au::ChartSeries{.name = "2025", .values = {16.0, 14.0, 20.0, 18.0, 22.0}},
                             })
                             .set_categories({"Mon", "Tue", "Wed", "Thu", "Fri"})};
    grouped.set_axis_y(au::ChartAxisSpec{.label = "sales"});
    grouped.set_modifier(au::Modifier{}.height(200.0F));
    grouped.on_point_tapped = [last_tap](int series_idx, int point_idx) -> void {
        last_tap->set(au::LocalizedString{"tapped series " + std::to_string(series_idx) + " / category " +
                                          std::to_string(point_idx)});
    };
    au::BarChart stacked{au::BarChartProps()
                             .set_series({
                                 au::ChartSeries{.name = "mobile", .values = {30.0, 42.0, 28.0, 35.0}},
                                 au::ChartSeries{.name = "desktop", .values = {20.0, 16.0, 24.0, 30.0}},
                             })
                             .set_categories({"Q1", "Q2", "Q3", "Q4"})
                             .set_stacked(true)
                             .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Bottom})};
    stacked.set_modifier(au::Modifier{}.height(200.0F));
    au::Column original{
        GradientTitle{"BarChart widget"},
        gap(12),
        std::move(grouped),
        gap(8),
        au::Text{au::TextProps().set_content(*last_tap)},
        gap(16),
        std::move(stacked),
    };
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("series: single series (default color palette) vs two series with explicit optional color; "
                        "categories names sync with values length"));
    auto s_single = small_bar(au::BarChartProps()
                                  .set_series({au::ChartSeries{.name = "one", .values = {3.0, 7.0, 5.0}}})
                                  .set_categories({"A", "B", "C"}));
    auto s_multi = small_bar(
        au::BarChartProps()
            .set_series({au::ChartSeries{.name = "red", .values = {6.0, 2.0, 8.0}, .color = pal::AURORA_DANGER},
                         au::ChartSeries{.name = "blue", .values = {4.0, 9.0, 3.0}, .color = pal::AURORA_PRIMARY}})
            .set_categories({"A", "B", "C"})
            .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Top}));
    props.emplace_back(au::Row{demo_prop_specimen("single series, default palette", au::Node{s_single}),
                               demo_prop_specimen("two series, explicit colors, legend Top", au::Node{s_multi})});

    auto s_group = small_bar(au::BarChartProps()
                                 .set_series({au::ChartSeries{.name = "A", .values = {8.0, 14.0, 10.0}},
                                              au::ChartSeries{.name = "B", .values = {5.0, 9.0, 12.0}}})
                                 .set_categories({"x", "y", "z"})
                                 .set_stacked(false));
    auto s_stack = small_bar(au::BarChartProps()
                                 .set_series({au::ChartSeries{.name = "A", .values = {8.0, 14.0, 10.0}},
                                              au::ChartSeries{.name = "B", .values = {5.0, 9.0, 12.0}}})
                                 .set_categories({"x", "y", "z"})
                                 .set_stacked(true));
    props.push_back(demo_prop_label(
        "stacked=false (side-by-side groups) vs stacked=true (accumulated bars) with same data/categories"));
    props.emplace_back(au::Row{demo_prop_specimen("stacked=false", au::Node{s_group}),
                               demo_prop_specimen("stacked=true", au::Node{s_stack})});

    auto s_narrow = small_bar(au::BarChartProps()
                                  .set_series({au::ChartSeries{.name = "w", .values = {5.0, 9.0, 6.0, 11.0}}})
                                  .set_categories({"1", "2", "3", "4"})
                                  .set_bar_width_ratio(0.4F)
                                  .set_bar_corner_radius(0.0F));
    auto s_wide = small_bar(au::BarChartProps()
                                .set_series({au::ChartSeries{.name = "w", .values = {5.0, 9.0, 6.0, 11.0}}})
                                .set_categories({"1", "2", "3", "4"})
                                .set_bar_width_ratio(0.85F)
                                .set_bar_corner_radius(8.0F));
    props.push_back(demo_prop_label(
        "bar_width_ratio 0.4 vs 0.85 and bar_corner_radius 0 vs 8; show_crosshair default true vs false"));
    props.emplace_back(au::Row{demo_prop_specimen("ratio=0.4 radius=0", au::Node{s_narrow}),
                               demo_prop_specimen("ratio=0.85 radius=8", au::Node{s_wide})});

    auto s_ax1 = small_bar(au::BarChartProps()
                               .set_series({au::ChartSeries{.name = "v", .values = {2.0, 4.0, 6.0}}})
                               .set_categories({"a", "b", "c"})
                               .set_show_crosshair(false));
    auto s_ax2 = small_bar(au::BarChartProps()
                               .set_series({au::ChartSeries{.name = "v", .values = {2.0, 4.0, 6.0}}})
                               .set_categories({"a", "b", "c"})
                               .set_axis_x(au::ChartAxisSpec{.visible = false, .label = "", .show_grid_lines = false})
                               .set_axis_y(au::ChartAxisSpec{.visible = true,
                                                             .label = "fixed 0..100",
                                                             .tick_count = 3,
                                                             .min = 0.0,
                                                             .max = 100.0,
                                                             .show_grid_lines = true,
                                                             .include_zero = true})
                               .set_show_crosshair(true));
    props.push_back(
        demo_prop_label("axis_x/axis_y ChartAxisSpec: visible=false hides axis x; y label \"fixed 0..100\" min/max "
                        "explicit, tick_count=3, show_grid_lines=true, include_zero=true; show_crosshair off vs on"));
    props.emplace_back(
        au::Row{demo_prop_specimen("crosshair=false, auto y domain", au::Node{s_ax1}),
                demo_prop_specimen("crosshair=true, axis_x visible=false, y fixed 0..100", au::Node{s_ax2})});

    auto s_leg_top =
        small_bar(au::BarChartProps()
                      .set_series({au::ChartSeries{.name = "alpha", .values = {4.0, 7.0, 5.0}},
                                   au::ChartSeries{.name = "beta", .values = {3.0, 5.0, 9.0}}})
                      .set_categories({"p", "q", "r"})
                      .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Top}));
    auto s_leg_bottom =
        small_bar(au::BarChartProps()
                      .set_series({au::ChartSeries{.name = "alpha", .values = {4.0, 7.0, 5.0}},
                                   au::ChartSeries{.name = "beta", .values = {3.0, 5.0, 9.0}}})
                      .set_categories({"p", "q", "r"})
                      .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Bottom}));
    auto s_leg_right =
        small_bar(au::BarChartProps()
                      .set_series({au::ChartSeries{.name = "alpha", .values = {4.0, 7.0, 5.0}},
                                   au::ChartSeries{.name = "beta", .values = {3.0, 5.0, 9.0}}})
                      .set_categories({"p", "q", "r"})
                      .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Right}));
    auto s_leg_hidden =
        small_bar(au::BarChartProps()
                      .set_series({au::ChartSeries{.name = "alpha", .values = {4.0, 7.0, 5.0}},
                                   au::ChartSeries{.name = "beta", .values = {3.0, 5.0, 9.0}}})
                      .set_categories({"p", "q", "r"})
                      .set_legend(au::ChartLegendSpec{.visible = false})
                      .set_padding(au::EdgeInsets{.left = 24.0F, .top = 16.0F, .right = 24.0F, .bottom = 16.0F}));
    props.push_back(demo_prop_label(
        "legend.visible true with positions Top / Bottom / Right vs visible=false + padding EdgeInsets{24,16,24,16}"));
    props.emplace_back(au::Row{demo_prop_specimen("legend Top", au::Node{s_leg_top}),
                               demo_prop_specimen("legend Bottom", au::Node{s_leg_bottom})});
    props.emplace_back(au::Row{demo_prop_specimen("legend Right", au::Node{s_leg_right}),
                               demo_prop_specimen("legend hidden + padding 24/16", au::Node{s_leg_hidden})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    struct BarData {
        std::vector<au::ChartSeries> series;
        std::vector<std::string> categories;
        bool stacked = false;
        int legend_cycle = 0;
        bool fixed_axis = false;
        bool wide_bars = false;
        bool rounded = false;
        bool crosshair = true;
    };
    auto data = std::make_shared<BarData>();
    data->series = {au::ChartSeries{.name = "sales", .values = {12.0, 18.0, 9.0, 24.0}, .color = pal::AURORA_PRIMARY},
                    au::ChartSeries{.name = "refund", .values = {4.0, 7.0, 3.0, 8.0}, .color = pal::AURORA_WARN}};
    data->categories = {"Q1", "Q2", "Q3", "Q4"};
    auto live = small_bar(au::BarChartProps().set_series(data->series).set_categories(data->categories), 180.0F);
    live->set_modifier(au::Modifier{}.width(440.0F).height(180.0F));
    auto tap_info = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"tap a bar to inspect series / category / value"});
    live->on_point_tapped = [data, tap_info](int series_idx, int point_idx) -> void {
        if (series_idx >= 0 && static_cast<std::size_t>(series_idx) < data->series.size() && point_idx >= 0 &&
            static_cast<std::size_t>(point_idx) < data->categories.size()) {
            const auto &s = data->series[static_cast<std::size_t>(series_idx)];
            const double v = static_cast<std::size_t>(point_idx) < s.values.size()
                                 ? s.values[static_cast<std::size_t>(point_idx)]
                                 : 0.0;
            tap_info->set(au::LocalizedString{"tapped series[" + std::to_string(series_idx) + "]=" + s.name +
                                              " category[" + std::to_string(point_idx) +
                                              "]=" + data->categories[static_cast<std::size_t>(point_idx)] +
                                              " value=" + std::to_string(v)});
        } else {
            tap_info->set(au::LocalizedString{"tapped index out of current data range"});
        }
    };
    auto status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"stacked=false legend=Top axis=auto bars=narrow square crosshair=true"});
    auto refresh = [data, status]() -> void {
        static const char *names[] = {"Top", "Bottom", "Right"};
        status->set(au::LocalizedString{
            std::string{"stacked="} + (data->stacked ? "true" : "false") + " legend=" + names[data->legend_cycle % 3] +
            " axis=" + (data->fixed_axis ? "fixed40..50(include_zero=false)" : "auto") +
            " bars=" + (data->wide_bars ? "wide0.85" : "narrow0.4") + " corner=" + (data->rounded ? "8" : "0") +
            " crosshair=" + (data->crosshair ? "true" : "false")});
    };
    auto b_stack = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle stacked"));
    b_stack->on_click = [live, data, refresh]() -> void {
        data->stacked = !data->stacked;
        live->set_stacked(data->stacked);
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
    auto b_add_cat = std::make_shared<au::Button>(au::ButtonProps().set_label("add category Q5"));
    b_add_cat->on_click = [live, data, refresh, tap_info]() -> void {
        if (data->categories.size() >= 5) {
            tap_info->set(au::LocalizedString{"already 5 categories (max demo size)"});
            return;
        }
        data->categories.emplace_back("Q5");
        data->series[0].values.push_back(19.0);
        data->series[1].values.push_back(5.0);
        live->set_series(data->series);
        live->set_categories(data->categories);
        refresh();
    };
    auto b_axis = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle axis auto vs fixed 40..50"));
    b_axis->on_click = [live, data, refresh]() -> void {
        data->fixed_axis = !data->fixed_axis;
        if (data->fixed_axis) {
            live->set_axis_y(au::ChartAxisSpec{.label = "ratio", .min = 40.0, .max = 50.0, .include_zero = false});
        } else {
            live->set_axis_y(au::ChartAxisSpec{.label = "value"});
        }
        refresh();
    };
    auto b_bars = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle bar width 0.4/0.85 + radius 0/8"));
    b_bars->on_click = [live, data, refresh]() -> void {
        data->wide_bars = !data->wide_bars;
        data->rounded = data->wide_bars;
        live->set_bar_width_ratio(data->wide_bars ? 0.85F : 0.4F);
        live->set_bar_corner_radius(data->rounded ? 8.0F : 0.0F);
        refresh();
    };
    auto b_cross = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle crosshair"));
    b_cross->on_click = [live, data, refresh]() -> void {
        data->crosshair = !data->crosshair;
        live->set_show_crosshair(data->crosshair);
        refresh();
    };
    au::Node linkages_body = demo_group(
        {demo_prop_label("BarChart linkage: tap a bar -> on_point_tapped maps (series_idx, point_idx) to stored series "
                         "name/category/value; adding a category updates indices used by subsequent taps"),
         au::Row{au::Node{b_stack}, au::Node{b_legend}, au::Node{b_add_cat}},
         au::Row{au::Node{b_axis}, au::Node{b_bars}, au::Node{b_cross}}, au::Text{au::TextProps().set_content(*status)},
         au::Text{au::TextProps().set_content(*tap_info)}, au::Node{live}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "BarChart · Aurora Demo", 640.0F, 620.0F, "bar_chart");
}
