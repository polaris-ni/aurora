// ProgressIndicator widget demo (three sections):
//   1 Default    - original Progress 40% state-driven bar + second 0.72 bar preserved.
//   2 Properties - all 5 keys: value (set_value void / ctor ReadOnlyState / set_value_source; 0, 0.25, 0.6, 1.0),
//                  color (theme.primary fallback vs explicit), track_color (theme.surface_variant fallback vs
//                  explicit), thickness 2/6/16, corner_radius 0 vs 8.
//   3 Linkages   - shared State across two thicknesses + value label + set_value_source switch, semantic colors vs
//   theme fallback,
//                  boundary values (-0.5 / 1.5) and corner_radius at small 0.2 progress.
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto make_bar(double v, float w = 300.0F) -> std::shared_ptr<au::ProgressIndicator> {
    auto p = std::make_shared<au::ProgressIndicator>(v);
    p->set_modifier(au::Modifier{}.width(w));
    return p;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original preserved.
    const auto prog = std::make_shared<au::State<double>>(0.4);
    const auto label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"Progress 40%"});
    au::ProgressIndicator pi{*prog};
    pi.set_color(pal::AURORA_PRIMARY);
    pi.set_track_color(pal::AURORA_BORDER);
    au::ProgressIndicator pi2{0.72};
    pi2.set_color(pal::AURORA_OK);
    au::Column original{GradientTitle{"Progress widget"},
                        gap(12),
                        std::move(pi),
                        au::Text{au::TextProps().set_content(*label)},
                        gap(12),
                        std::move(pi2)};
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(demo_prop_label(
        "value: set_value(double) returns void; ctor ProgressIndicator(ReadOnlyState<double>); default 0.0"));
    std::vector<au::Node> values;
    for (double v : {0.0, 0.25, 0.6, 1.0}) {
        auto bar = make_bar(v, 280.0F);
        values.emplace_back(au::Text{au::LocalizedString{"set_value(" + std::to_string(v).substr(0, 4) + ")"}});
        values.emplace_back(bar);
    }
    props.push_back(demo_group(std::move(values), 2.0F));
    auto color_inherit = make_bar(0.55, 260.0F);
    auto color_explicit = make_bar(0.55, 260.0F);
    color_explicit->set_color(pal::AURORA_OK);
    props.emplace_back(au::Row{demo_prop_specimen("color inherited theme.primary", au::Node{color_inherit}),
                               demo_prop_specimen("color explicit green", au::Node{color_explicit})});
    auto track_inherit = make_bar(0.55, 260.0F);
    track_inherit->set_color(pal::AURORA_PRIMARY);
    auto track_explicit = make_bar(0.55, 260.0F);
    track_explicit->set_color(pal::AURORA_PRIMARY);
    track_explicit->set_track_color(pal::AURORA_PRIMARY_SOFT);
    props.emplace_back(
        au::Row{demo_prop_specimen("track_color inherited theme.surface_variant", au::Node{track_inherit}),
                demo_prop_specimen("track_color explicit soft blue", au::Node{track_explicit})});
    std::vector<au::Node> thick;
    for (float t : {2.0F, 6.0F, 16.0F}) {
        auto bar = make_bar(0.6, 200.0F);
        bar->set_thickness(t);
        thick.emplace_back(bar);
    }
    props.push_back(demo_prop_label("thickness: set_thickness 2 / 6 / 16 dp"));
    props.emplace_back(au::Row{demo_group({au::Text{"2dp"}, thick[0]}, 2.0F),
                               demo_group({au::Text{"6dp"}, thick[1]}, 2.0F),
                               demo_group({au::Text{"16dp"}, thick[2]}, 2.0F)});
    auto r0 = make_bar(0.45, 200.0F);
    r0->set_corner_radius(0.0F);
    r0->set_thickness(12.0F);
    auto r8 = make_bar(0.45, 200.0F);
    r8->set_corner_radius(8.0F);
    r8->set_thickness(12.0F);
    props.emplace_back(au::Row{demo_prop_specimen("corner_radius=0 square ends", au::Node{r0}),
                               demo_prop_specimen("corner_radius=8 rounded ends", au::Node{r8})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    auto shared = std::make_shared<au::State<double>>(0.3);
    auto slow = std::make_shared<au::State<double>>(0.85);
    auto thin = std::make_shared<au::ProgressIndicator>(au::ReadOnlyState<double>{*shared});
    thin->set_thickness(4.0F);
    thin->set_modifier(au::Modifier{}.width(300.0F));
    auto thick_bar = std::make_shared<au::ProgressIndicator>(au::ReadOnlyState<double>{*shared});
    thick_bar->set_thickness(14.0F);
    thick_bar->set_modifier(au::Modifier{}.width(300.0F));
    auto pct = au::computed([shared]() -> au::LocalizedString {
        const int p = static_cast<int>(std::lround(shared->get() * 100.0));
        return au::LocalizedString{"shared source = " + std::to_string(p) + "%"};
    });
    auto plus = std::make_shared<au::Button>(au::ButtonProps().set_label("advance +0.2"));
    plus->on_click = [shared]() -> void {
        const double next = shared->get() + 0.2;
        shared->set(next > 1.0 ? 1.0 : next);
    };
    auto reset = std::make_shared<au::Button>(au::ButtonProps().set_label("reset 0.0"));
    reset->on_click = [shared]() -> void { shared->set(0.0); };
    auto rebind = std::make_shared<au::Button>(au::ButtonProps().set_label("thin.set_value_source(slow 0.85)"));
    rebind->on_click = [thin, slow]() -> void { thin->set_value_source(au::ReadOnlyState<double>{*slow}); };
    auto rebind2 = std::make_shared<au::Button>(au::ButtonProps().set_label("thick.set_value_source(slow 0.85)"));
    rebind2->on_click = [thick_bar, slow]() -> void { thick_bar->set_value_source(au::ReadOnlyState<double>{*slow}); };
    au::Node shared_stage =
        demo_group({demo_prop_label("shared State<double>: thin 4dp and thick 14dp bars + computed percentage label "
                                    "update together; set_value_source switches a bar to independent State source"),
                    au::Row{au::Node{plus}, au::Node{reset}, au::Node{rebind}, au::Node{rebind2}},
                    au::Text{au::TextProps().set_content(pct)}, au::Node{thin}, au::Node{thick_bar}},
                   4.0F);

    auto fallback = make_bar(0.62, 200.0F);
    auto success = make_bar(0.62, 200.0F);
    success->set_color(pal::AURORA_OK);
    success->set_track_color(au::Color{220, 252, 231});
    auto warning = make_bar(0.45, 200.0F);
    warning->set_color(pal::AURORA_WARN);
    warning->set_track_color(au::Color{254, 243, 199});
    auto error = make_bar(0.3, 200.0F);
    error->set_color(pal::AURORA_DANGER);
    error->set_track_color(au::Color{254, 226, 226});
    au::Node semantic_stage = demo_group(
        {demo_prop_label(
             "theme fallback vs semantic colors: default bar follows "
             "the active theme primary and surface variants; explicit green/amber/red bars stay status colors"),
         au::Row{demo_prop_specimen("default theme fallback", au::Node{fallback}),
                 demo_prop_specimen("success green", au::Node{success})},
         au::Row{demo_prop_specimen("warning amber", au::Node{warning}),
                 demo_prop_specimen("error red", au::Node{error})}},
        4.0F);

    auto low = make_bar(0.2, 160.0F);
    low->set_corner_radius(0.0F);
    auto round = make_bar(0.2, 160.0F);
    round->set_corner_radius(8.0F);
    auto over = make_bar(0.5, 160.0F);
    over->set_value(-0.5);
    auto high = make_bar(0.5, 160.0F);
    high->set_value(1.5);
    au::Node boundary_stage = demo_group({demo_prop_label("boundary and corner detail: value=-0.5 and 1.5 demonstrate "
                                                          "internal clamp; corner_radius 0 vs 8 at value=0.2"),
                                          au::Row{demo_prop_specimen("value=0.2 corner_radius=0", au::Node{low}),
                                                  demo_prop_specimen("value=0.2 corner_radius=8", au::Node{round})},
                                          au::Row{demo_prop_specimen("set_value(-0.5) clamps low edge", au::Node{over}),
                                                  demo_prop_specimen("set_value(1.5) clamps to full", au::Node{high})}},
                                         4.0F);

    au::Node linkages_body =
        demo_group({std::move(shared_stage), std::move(semantic_stage), std::move(boundary_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Progress · Aurora Demo", 480.0F, 360.0F, "progress");
}
