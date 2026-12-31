// PieChart demo (three sections):
//   1 Default    - original donut (4 sections, center ratio 0.45, start -90, percentage labels, legend Right) + solid
//   pie preserved. 2 Properties - all 7 PieChartProps: sections (3 vs 5 sections; default palette vs explicit color;
//   value=0 boundary),
//                  center_space_ratio 0.0 solid vs 0.55 full doughnut, start_angle -90 vs 0, show_percentage_labels
//                  false/true, section_gap 0 vs 6, legend visible + Top/Bottom/Right, padding.
//   3 Linkages   - on_section_tapped shows section name + percentage + callback index; toggle solid/doughnut,
//                  section_gap, start_angle, legend cycle; skew data (85%/small/zero) shows labels and count.
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto small_pie(au::PieChartProps props, float w = 290.0F, float h = 160.0F) -> std::shared_ptr<au::PieChart> {
    auto chart = std::make_shared<au::PieChart>(std::move(props));
    chart->set_modifier(au::Modifier{}.width(w).height(h));
    return chart;
}

auto base_sections(int count, bool explicit_color) -> std::vector<au::PieSection> {
    std::vector<au::PieSection> out;
    static const std::array<const char *, 5> NAMES = {"mobile", "desktop", "tablet", "other", "wearable"};
    for (int i = 0; i < count; ++i) {
        const auto idx = static_cast<std::size_t>(i % 5);
        au::PieSection s;
        s.name = NAMES.at(idx);
        s.value = static_cast<double>((i + 1) * 10);
        if (explicit_color) {
            static const std::array<au::Color, 5> COLS = {pal::AURORA_PRIMARY, pal::AURORA_ACCENT, pal::AURORA_OK,
                                                          pal::AURORA_WARN, pal::AURORA_DANGER};
            s.color = COLS.at(idx);
        }
        out.push_back(s);
    }
    return out;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original donut + pie preserved.
    const auto last_tap = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"(no tap yet)"});
    au::PieChart donut{au::PieChartProps()
                           .set_sections({
                               au::PieSection{.name = "mobile", .value = 45.0},
                               au::PieSection{.name = "desktop", .value = 30.0},
                               au::PieSection{.name = "tablet", .value = 15.0},
                               au::PieSection{.name = "other", .value = 10.0},
                           })
                           .set_center_space_ratio(0.45F)
                           .set_start_angle(-90.0F)
                           .set_show_percentage_labels(true)
                           .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Right})};
    donut.set_modifier(au::Modifier{}.height(260.0F));
    donut.on_section_tapped = [last_tap](int section_idx) -> void {
        last_tap->set(au::LocalizedString{"tapped section " + std::to_string(section_idx)});
    };
    au::PieChart pie{au::PieChartProps().set_sections({
        au::PieSection{.name = "A", .value = 3.0},
        au::PieSection{.name = "B", .value = 2.0},
        au::PieSection{.name = "C", .value = 1.0},
    })};
    pie.set_modifier(au::Modifier{}.height(220.0F));
    au::Column original{GradientTitle{"PieChart widget"},
                        gap(12),
                        std::move(donut),
                        gap(8),
                        au::Text{au::TextProps().set_content(*last_tap)},
                        gap(16),
                        std::move(pie)};
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("sections: 3 sections default palette vs 5 sections explicit colors; values are raw (only "
                        "finite > 0 contribute to ratio)"));
    auto p_three =
        small_pie(au::PieChartProps().set_sections(base_sections(3, false)).set_show_percentage_labels(true));
    auto p_five = small_pie(au::PieChartProps()
                                .set_sections(base_sections(5, true))
                                .set_show_percentage_labels(true)
                                .set_legend(au::ChartLegendSpec{.visible = false}));
    props.emplace_back(au::Row{demo_prop_specimen("3 sections, default palette", au::Node{p_three}),
                               demo_prop_specimen("5 sections, explicit colors", au::Node{p_five})});

    auto p_zero = small_pie(au::PieChartProps()
                                .set_sections({
                                    au::PieSection{.name = "solid", .value = 50.0},
                                    au::PieSection{.name = "zero", .value = 0.0},
                                    au::PieSection{.name = "partial", .value = 50.0},
                                })
                                .set_show_percentage_labels(true));
    auto p_hole = small_pie(au::PieChartProps()
                                .set_sections(base_sections(4, false))
                                .set_center_space_ratio(0.55F)
                                .set_show_percentage_labels(true));
    props.push_back(
        demo_prop_label("value=0 boundary section skipped from ratio; center_space_ratio 0.0 (solid, also default) vs "
                        "0.55 (doughnut)"));
    props.emplace_back(au::Row{demo_prop_specimen("solid + value=0 section (3 entries, 2 positive)", au::Node{p_zero}),
                               demo_prop_specimen("center_space_ratio=0.55", au::Node{p_hole})});

    auto p_angle0 = small_pie(au::PieChartProps()
                                  .set_sections(base_sections(4, false))
                                  .set_start_angle(0.0F)
                                  .set_show_percentage_labels(false));
    auto p_angle90 = small_pie(au::PieChartProps()
                                   .set_sections(base_sections(4, false))
                                   .set_start_angle(90.0F)
                                   .set_show_percentage_labels(true)
                                   .set_section_gap(6.0F));
    props.push_back(
        demo_prop_label("start_angle 0 vs 90 (degrees; first section edge rotates); show_percentage_labels false vs "
                        "true; section_gap 0 vs 6"));
    props.emplace_back(au::Row{demo_prop_specimen("start_angle=0 labels=false gap=0", au::Node{p_angle0}),
                               demo_prop_specimen("start_angle=90 labels=true gap=6", au::Node{p_angle90})});

    auto p_leg_top =
        small_pie(au::PieChartProps()
                      .set_sections(base_sections(3, false))
                      .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Top}));
    auto p_leg_bottom =
        small_pie(au::PieChartProps()
                      .set_sections(base_sections(3, false))
                      .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Bottom}));
    auto p_leg_right =
        small_pie(au::PieChartProps()
                      .set_sections(base_sections(3, false))
                      .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Right}));
    auto p_leg_hidden =
        small_pie(au::PieChartProps()
                      .set_sections(base_sections(3, false))
                      .set_legend(au::ChartLegendSpec{.visible = false})
                      .set_padding(au::EdgeInsets{.left = 24.0F, .top = 16.0F, .right = 24.0F, .bottom = 16.0F}));
    props.push_back(demo_prop_label("legend Top / Bottom / Right and visible=false; padding EdgeInsets{24,16,24,16}"));
    props.emplace_back(au::Row{demo_prop_specimen("legend Top", au::Node{p_leg_top}),
                               demo_prop_specimen("legend Bottom", au::Node{p_leg_bottom})});
    props.emplace_back(au::Row{demo_prop_specimen("legend Right", au::Node{p_leg_right}),
                               demo_prop_specimen("legend hidden + padding", au::Node{p_leg_hidden})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    struct PieData {
        std::vector<au::PieSection> sections;
        float center_ratio = 0.45F;
        float start_angle = -90.0F;
        float gap = 0.0F;
        int legend_cycle = 2;
        bool skewed = false;
    };
    auto data = std::make_shared<PieData>();
    data->sections = base_sections(4, false);
    auto live = small_pie(au::PieChartProps()
                              .set_sections(data->sections)
                              .set_center_space_ratio(data->center_ratio)
                              .set_start_angle(data->start_angle)
                              .set_section_gap(data->gap)
                              .set_show_percentage_labels(true)
                              .set_legend(au::ChartLegendSpec{.visible = true, .position = au::LegendPosition::Right}),
                          440.0F, 210.0F);
    auto tap_info = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"tap a section to inspect name, percentage and callback index"});
    auto status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"sections=4 positive=4 center=0.45 gap=0 angle=-90 legend=Right"});
    auto refresh = [data, status]() -> void {
        int positive = 0;
        for (const auto &s : data->sections) {
            if (s.value > 0.0) {
                ++positive;
            }
        }
        static const char *names[] = {"Top", "Bottom", "Right"};
        status->set(au::LocalizedString{
            "sections=" + std::to_string(data->sections.size()) + " positive=" + std::to_string(positive) +
            " center=" + (data->center_ratio > 0.0F ? "0.45" : "0.0(solid)") + " gap=" + std::to_string(data->gap) +
            " angle=" + std::to_string(data->start_angle) + " legend=" + names[data->legend_cycle % 3]});
    };
    live->on_section_tapped = [data, tap_info](int section_idx) -> void {
        if (section_idx >= 0 && static_cast<std::size_t>(section_idx) < data->sections.size()) {
            double total = 0.0;
            for (const auto &s : data->sections) {
                if (s.value > 0.0) {
                    total += s.value;
                }
            }
            const auto &s = data->sections[static_cast<std::size_t>(section_idx)];
            const double pct = total > 0.0 && s.value > 0.0 ? (s.value / total) * 100.0 : 0.0;
            tap_info->set(au::LocalizedString{"callback index=" + std::to_string(section_idx) + " name=" + s.name +
                                              " share=" + std::to_string(pct) + "%"});
        }
    };
    auto b_center = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle center ratio 0.45 / 0.0"));
    b_center->on_click = [live, data, refresh]() -> void {
        data->center_ratio = data->center_ratio > 0.0F ? 0.0F : 0.45F;
        live->set_center_space_ratio(data->center_ratio);
        refresh();
    };
    auto b_gap = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle section_gap 0 / 6"));
    b_gap->on_click = [live, data, refresh]() -> void {
        data->gap = data->gap > 0.0F ? 0.0F : 6.0F;
        live->set_section_gap(data->gap);
        refresh();
    };
    auto b_angle = std::make_shared<au::Button>(au::ButtonProps().set_label("cycle start_angle -90 / 0 / 90"));
    b_angle->on_click = [live, data, refresh]() -> void {
        data->start_angle = data->start_angle < -1.0F ? 0.0F : (data->start_angle < 1.0F ? 90.0F : -90.0F);
        live->set_start_angle(data->start_angle);
        refresh();
    };
    auto b_legend = std::make_shared<au::Button>(au::ButtonProps().set_label("cycle legend Right/Top/Bottom"));
    b_legend->on_click = [live, data, refresh]() -> void {
        data->legend_cycle = (data->legend_cycle + 1) % 3;
        const auto pos = data->legend_cycle == 0
                             ? au::LegendPosition::Top
                             : (data->legend_cycle == 1 ? au::LegendPosition::Bottom : au::LegendPosition::Right);
        live->set_legend(au::ChartLegendSpec{.visible = true, .position = pos});
        refresh();
    };
    auto b_skew = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle skew data (85% + small + zero)"));
    b_skew->on_click = [live, data, refresh]() -> void {
        data->skewed = !data->skewed;
        if (data->skewed) {
            data->sections = {
                au::PieSection{.name = "dominant", .value = 85.0}, au::PieSection{.name = "tiny-a", .value = 4.0},
                au::PieSection{.name = "tiny-b", .value = 2.0}, au::PieSection{.name = "empty", .value = 0.0}};
        } else {
            data->sections = base_sections(4, false);
        }
        live->set_sections(data->sections);
        refresh();
    };
    au::Node linkages_body = demo_group(
        {demo_prop_label(
             "PieChart linkage: on_section_tapped returns section index; detail computes share from current sections; "
             "skew data includes a value=0 section skipped from ratio; gap/center change keeps hit indices"),
         au::Row{au::Node{b_center}, au::Node{b_gap}, au::Node{b_angle}, au::Node{b_legend}, au::Node{b_skew}},
         au::Text{au::TextProps().set_content(*status)}, au::Text{au::TextProps().set_content(*tap_info)},
         au::Node{live}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "PieChart · Aurora Demo", 640.0F, 640.0F, "pie_chart");
}
