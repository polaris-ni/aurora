// Row widget demo (three sections):
//   1 Default    - original "Main axis Start" / "Main axis SpaceBetween" annotated rows kept intact (560x460).
//   2 Properties - all 4 RowProps keys: main_axis_alignment (6), cross_axis_alignment (5),
//                  main_axis_size (2 with finite 420dp width), gap (0/12/32).
//   3 Linkages   - alignment x gap distribution, mixed-size baseline alignment, min/max outer box width.
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto row_main(au::MainAxisAlignment a) -> au::Node {
    au::Row row(std::vector<au::Node>{demo_tile("A", pal::AURORA_PRIMARY, 42.0F, 20.0F),
                                      demo_tile("B", pal::AURORA_ACCENT, 56.0F, 20.0F),
                                      demo_tile("C", pal::AURORA_OK, 34.0F, 20.0F)},
                au::RowProps()
                    .set_main_axis_alignment(a)
                    .set_cross_axis_alignment(au::CrossAxisAlignment::Center)
                    .set_main_axis_size(au::MainAxisSize::Max));
    return demo_frame(au::Node{std::move(row)}, 420.0F, 44.0F);
}

auto row_cross(au::CrossAxisAlignment a) -> au::Node {
    au::Row row(std::vector<au::Node>{au::Text{au::TextProps().set_content("12pt").set_font_size(12.0F)},
                                      au::Text{au::TextProps().set_content("Top").set_font_size(24.0F)},
                                      au::Text{au::TextProps().set_content("Eighteen").set_font_size(18.0F)}},
                au::RowProps().set_cross_axis_alignment(a).set_main_axis_size(au::MainAxisSize::Max));
    return demo_frame(au::Node{std::move(row)}, 240.0F, 54.0F);
}

auto row_size(au::MainAxisSize s) -> au::Node {
    au::Row row(std::vector<au::Node>{demo_tile("A", pal::AURORA_PRIMARY, 42.0F, 18.0F),
                                      demo_tile("B", pal::AURORA_ACCENT, 42.0F, 18.0F)},
                au::RowProps().set_main_axis_size(s).set_gap(6.0F));
    row.set_modifier(au::Modifier{}.background(au::Color{191, 219, 254}));
    return demo_frame(au::Node{std::move(row)}, 260.0F, 36.0F);
}

auto row_gap(float g, au::MainAxisAlignment a = au::MainAxisAlignment::Start) -> au::Node {
    au::Row row(std::vector<au::Node>{demo_tile("A", pal::AURORA_PRIMARY, 36.0F, 18.0F),
                                      demo_tile("B", pal::AURORA_ACCENT, 36.0F, 18.0F),
                                      demo_tile("C", pal::AURORA_OK, 36.0F, 18.0F)},
                au::RowProps().set_gap(g).set_main_axis_alignment(a).set_main_axis_size(au::MainAxisSize::Max));
    return demo_frame(au::Node{std::move(row)}, 240.0F, 40.0F);
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original annotated rows preserved verbatim.
    au::Row start({au::Text{au::LocalizedString{"A"}}, au::Text{au::LocalizedString{"B"}}},
                  au::RowProps()
                      .set_main_axis_alignment(au::MainAxisAlignment::Start)
                      .set_cross_axis_alignment(au::CrossAxisAlignment::Center));
    start.set_modifier(
        au::Modifier{}.size(280.0F, 80.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    au::Row space_between({au::Text{au::LocalizedString{"Left"}}, au::Text{au::LocalizedString{"Middle"}},
                           au::Text{au::LocalizedString{"Right"}}},
                          au::RowProps()
                              .set_main_axis_alignment(au::MainAxisAlignment::SpaceBetween)
                              .set_cross_axis_alignment(au::CrossAxisAlignment::Center));
    space_between.set_modifier(
        au::Modifier{}.size(280.0F, 80.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    au::Column default_col{GradientTitle{"Row widget"},
                           gap(12.0F),
                           au::Text{au::LocalizedString{"Main axis Start"}},
                           std::move(start),
                           gap(12.0F),
                           au::Text{au::LocalizedString{"Main axis SpaceBetween"}},
                           std::move(space_between)};
    au::Node default_body{std::move(default_col)};

    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("main_axis_alignment: fixed 420dp wide outer frame, all six MainAxisAlignment values"));
    props.push_back(demo_prop_specimen("Start", row_main(au::MainAxisAlignment::Start)));
    props.push_back(demo_prop_specimen("Center", row_main(au::MainAxisAlignment::Center)));
    props.push_back(demo_prop_specimen("End", row_main(au::MainAxisAlignment::End)));
    props.push_back(demo_prop_specimen("SpaceBetween", row_main(au::MainAxisAlignment::SpaceBetween)));
    props.push_back(demo_prop_specimen("SpaceAround", row_main(au::MainAxisAlignment::SpaceAround)));
    props.push_back(demo_prop_specimen("SpaceEvenly", row_main(au::MainAxisAlignment::SpaceEvenly)));
    props.push_back(demo_prop_label(
        "cross_axis_alignment: all five values with mixed font sizes (Stretch uses fixed height frame)"));
    props.emplace_back(au::Row{demo_prop_specimen("Start", row_cross(au::CrossAxisAlignment::Start)),
                               demo_prop_specimen("Center", row_cross(au::CrossAxisAlignment::Center)),
                               demo_prop_specimen("End", row_cross(au::CrossAxisAlignment::End))});
    props.emplace_back(au::Row{demo_prop_specimen("Stretch", row_cross(au::CrossAxisAlignment::Stretch)),
                               demo_prop_specimen("Baseline", row_cross(au::CrossAxisAlignment::Baseline))});
    props.push_back(demo_prop_pair("main_axis_size with finite 260dp parent width: Min shrinks vs Max fills",
                                   row_size(au::MainAxisSize::Min), row_size(au::MainAxisSize::Max)));
    props.push_back(demo_group(
        {demo_prop_label("gap: horizontal spacing 0 / 12 / 32"),
         au::Row{demo_prop_specimen("gap = 0", row_gap(0.0F)), demo_prop_specimen("gap = 12", row_gap(12.0F)),
                 demo_prop_specimen("gap = 32", row_gap(32.0F))}},
        6.0F));
    au::Node props_body = demo_group(std::move(props), 8.0F);

    std::vector<au::Node> linkages;
    linkages.push_back(demo_group(
        {demo_prop_label("main_axis_alignment x gap: SpaceBetween / SpaceEvenly with gap 0 vs 20"),
         au::Row{demo_prop_specimen("SpaceBetween gap 0", row_gap(0.0F, au::MainAxisAlignment::SpaceBetween)),
                 demo_prop_specimen("SpaceBetween gap 20", row_gap(20.0F, au::MainAxisAlignment::SpaceBetween))},
         demo_prop_specimen("SpaceEvenly gap 20", row_gap(20.0F, au::MainAxisAlignment::SpaceEvenly))},
        8.0F));
    linkages.push_back(
        demo_group({demo_prop_label("text baseline alignment: 12pt / 24pt / 18pt texts under Baseline vs Center"),
                    au::Row{demo_prop_specimen("Baseline", row_cross(au::CrossAxisAlignment::Baseline)),
                            demo_prop_specimen("Center", row_cross(au::CrossAxisAlignment::Center))}},
                   8.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("main_axis_size x outer finite width: Min occupies content width, Max stretches to 260dp"),
         au::Row{demo_prop_specimen("Min", row_size(au::MainAxisSize::Min)),
                 demo_prop_specimen("Max", row_size(au::MainAxisSize::Max))}},
        8.0F));
    au::Node linkages_body = demo_group(std::move(linkages), 14.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Row · Aurora Demo", 560.0F, 460.0F, "row");
}
