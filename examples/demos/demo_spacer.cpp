// Spacer widget demo (three sections):
//   1 Default    - protected layout: 320x200 Column Top/Bottom and 320x48 Row Left/Right unchanged (520x480).
//   2 Properties - expand ctor only: Spacer(true) elastic vs Spacer(false) static placeholder.
//   3 Linkages   - single vs double springs, expand=false compactness, horizontal and vertical absorption.
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto spacer_row(bool first_expand, bool single, float width = 320.0F) -> au::Node {
    std::vector<au::Node> kids;
    kids.push_back(au::Text{au::LocalizedString{"Left"}});
    kids.push_back(au::Node{au::Spacer{first_expand}});
    if (!single) {
        kids.push_back(au::Text{au::LocalizedString{"Mid"}});
        kids.push_back(au::Node{au::Spacer{true}});
    }
    kids.push_back(au::Text{au::LocalizedString{"Right"}});
    au::Row row(std::move(kids));
    row.set_modifier(
        au::Modifier{}.size(width, 44.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return row;
}

auto spacer_col(bool expand) -> au::Node {
    au::Column col(std::vector<au::Node>{au::Text{au::LocalizedString{"Top"}}, au::Node{au::Spacer{expand}},
                                         au::Text{au::LocalizedString{"Bottom"}}});
    col.set_modifier(
        au::Modifier{}.size(180.0F, 120.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return col;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: protected original sizes/copy unchanged.
    au::Column top{au::Text{au::LocalizedString{"Top"}}, au::Spacer{},
                   au::Text{au::LocalizedString{"Bottom (Spacer absorbs middle space)"}}};
    top.set_modifier(
        au::Modifier{}.size(320.0F, 200.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    au::Row row{au::Text{au::LocalizedString{"Left"}}, au::Spacer{}, au::Text{au::LocalizedString{"Right"}}};
    row.set_modifier(
        au::Modifier{}.size(320.0F, 48.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    au::Column default_col{GradientTitle{"Spacer widget"}, gap(12.0F), std::move(top), gap(12.0F), std::move(row)};
    au::Node default_body{std::move(default_col)};

    std::vector<au::Node> props;
    props.push_back({demo_prop_label("expand (ctor only): Spacer(bool expand = true); no setter")});
    props.push_back(demo_prop_pair("expand = true (elastic) vs expand = false (non-expanding) inside a 230dp Row",
                                   spacer_row(true, true, 230.0F), spacer_row(false, true, 230.0F)));
    props.push_back(
        demo_prop_specimen("expand = false with fixed size constraint keeps static placeholder width around siblings",
                           spacer_row(false, true, 230.0F)));
    au::Node props_body = demo_group(std::move(props), 8.0F);

    std::vector<au::Node> linkages;
    linkages.push_back(demo_group(
        {demo_prop_label(
             "spring distribution in 420dp Row: one Spacer pushes Right to edge; two Spacers split blank space"),
         au::Row{spacer_row(true, true), spacer_row(true, false)}},
        8.0F));
    linkages.push_back(demo_group(
        {demo_prop_label(
             "expand=false static placeholder: Right stays next to Left instead of being pushed to the edge"),
         au::Row{spacer_row(true, true), spacer_row(false, true)}},
        8.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("direction adaptive: Spacer absorbs remaining height in Column and remaining width in Row"),
         au::Row{spacer_col(true),
                 au::Column{au::Text{au::LocalizedString{"Row in 320x44 absorbs width:"}}, spacer_row(true, true)}}},
        8.0F));
    au::Node linkages_body = demo_group(std::move(linkages), 14.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Spacer · Aurora Demo", 520.0F, 480.0F, "spacer");
}
