// Column widget demo (three sections):
//   1 Default    - protected E2E scene aurora::demo_scenes::build_column() wrapped unchanged (560x560).
//   2 Properties - all 4 ColumnProps keys: main_axis_alignment (6), cross_axis_alignment (5),
//                  main_axis_size (2 with fixed parent height), gap (0/8/24).
//   3 Linkages   - alignment x gap distribution, stretch width, main_axis_size x parent frame height.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"
#include "scenes/scene_column.h"

namespace {

auto axis_column(au::MainAxisAlignment a) -> au::Node {
    au::Column col(std::vector<au::Node>{demo_tile("A", pal::AURORA_PRIMARY, 26.0F, 12.0F),
                                         demo_tile("B", pal::AURORA_ACCENT, 34.0F, 12.0F),
                                         demo_tile("C", pal::AURORA_OK, 22.0F, 12.0F)},
                   au::ColumnProps().set_main_axis_alignment(a).set_main_axis_size(au::MainAxisSize::Max));
    return demo_frame(au::Node{std::move(col)}, 92.0F, 108.0F);
}

auto cross_column(au::CrossAxisAlignment a) -> au::Node {
    au::Column col(std::vector<au::Node>{au::Text{au::TextProps().set_content("Small").set_font_size(11.0F)},
                                         au::Text{au::TextProps().set_content("Large").set_font_size(20.0F)},
                                         au::Text{au::TextProps().set_content("Mid").set_font_size(14.0F)}},
                   au::ColumnProps().set_cross_axis_alignment(a));
    return demo_frame(au::Node{std::move(col)}, 92.0F, 86.0F);
}

auto gap_column(float g) -> au::Node {
    au::Column col(std::vector<au::Node>{demo_tile("1", pal::AURORA_PRIMARY, 34.0F, 14.0F),
                                         demo_tile("2", pal::AURORA_ACCENT, 34.0F, 14.0F),
                                         demo_tile("3", pal::AURORA_OK, 34.0F, 14.0F)},
                   au::ColumnProps().set_gap(g).set_main_axis_size(au::MainAxisSize::Max));
    return demo_frame(au::Node{std::move(col)}, 80.0F, 108.0F);
}

auto size_column(au::MainAxisSize s) -> au::Node {
    au::Column inner(std::vector<au::Node>{demo_tile("1", pal::AURORA_PRIMARY, 40.0F, 16.0F),
                                           demo_tile("2", pal::AURORA_ACCENT, 40.0F, 16.0F)},
                     au::ColumnProps().set_main_axis_size(s).set_gap(4.0F));
    inner.set_modifier(au::Modifier{}.background(au::Color{191, 219, 254}));
    return demo_frame(au::Node{std::move(inner)}, 92.0F, 84.0F);
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::Node default_body = aurora::demo_scenes::build_column();

    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("main_axis_alignment: fixed height 108dp frame with all six MainAxisAlignment values"));
    props.emplace_back(au::Row{demo_prop_specimen("Start", axis_column(au::MainAxisAlignment::Start)),
                               demo_prop_specimen("Center", axis_column(au::MainAxisAlignment::Center)),
                               demo_prop_specimen("End", axis_column(au::MainAxisAlignment::End))});
    props.emplace_back(au::Row{demo_prop_specimen("SpaceBetween", axis_column(au::MainAxisAlignment::SpaceBetween)),
                               demo_prop_specimen("SpaceAround", axis_column(au::MainAxisAlignment::SpaceAround)),
                               demo_prop_specimen("SpaceEvenly", axis_column(au::MainAxisAlignment::SpaceEvenly))});
    props.push_back(
        demo_prop_label("cross_axis_alignment: fixed width 92dp frame with all five CrossAxisAlignment values"));
    props.emplace_back(au::Row{demo_prop_specimen("Start", cross_column(au::CrossAxisAlignment::Start)),
                               demo_prop_specimen("Center", cross_column(au::CrossAxisAlignment::Center)),
                               demo_prop_specimen("End", cross_column(au::CrossAxisAlignment::End))});
    props.emplace_back(
        au::Row{demo_prop_specimen("Stretch", cross_column(au::CrossAxisAlignment::Stretch)),
                demo_prop_specimen("Baseline (mixed sizes)", cross_column(au::CrossAxisAlignment::Baseline))});
    props.push_back(demo_prop_pair("main_axis_size with fixed parent height 84dp: Min wraps content vs Max fills",
                                   size_column(au::MainAxisSize::Min), size_column(au::MainAxisSize::Max)));
    props.push_back(demo_group(
        {demo_prop_label("gap: 0 / 8 / 24 spacing between three colored children"),
         au::Row{demo_prop_specimen("gap = 0", gap_column(0.0F)), demo_prop_specimen("gap = 8", gap_column(8.0F)),
                 demo_prop_specimen("gap = 24", gap_column(24.0F))}},
        6.0F));
    au::Node props_body = demo_group(std::move(props), 10.0F);

    auto mode = std::make_shared<au::State<int>>(0);
    auto mode_text = au::computed([mode]() -> au::LocalizedString {
        return au::LocalizedString{mode->get() == 0 ? "main_axis_size: Min (wraps content height)"
                                                    : "main_axis_size: Max (fills parent height)"};
    });
    auto toggle = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle main_axis_size Min / Max"));
    toggle->on_click = [mode]() -> void { mode->set(mode->get() == 0 ? 1 : 0); };

    std::vector<au::Node> linkages;
    linkages.push_back(
        demo_group({demo_prop_label("main_axis_alignment x gap: SpaceBetween uses gap as minimum spacing near edges"),
                    au::Row{axis_column(au::MainAxisAlignment::SpaceBetween), gap_column(8.0F), gap_column(24.0F)}},
                   8.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("cross_axis_alignment x intrinsic width: Stretch fills width, Start keeps content width"),
         au::Row{cross_column(au::CrossAxisAlignment::Start), cross_column(au::CrossAxisAlignment::Stretch)}},
        8.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("main_axis_size x parent height: Min shrinks around children, Max fills the 84dp frame"),
         au::Row{au::Node{toggle}, au::Text{au::TextProps().set_content(mode_text)}},
         au::Row{size_column(au::MainAxisSize::Min), size_column(au::MainAxisSize::Max)}},
        8.0F));
    au::Node linkages_body = demo_group(std::move(linkages), 16.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Column · Aurora Demo", 560.0F, 560.0F, "column");
}
