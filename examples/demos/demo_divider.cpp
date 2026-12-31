// Divider widget demo (three sections):
//   1 Default    - original horizontal indented divider + vertical divider layout preserved.
//   2 Properties - orientation (Horizontal / Vertical with fixed 48dp height), thickness 1/2/4,
//                  color inherited vs explicit, indent, end_indent.
//   3 Linkages   - list indent alignment, horizontal + vertical mixed toolbar, inherited vs explicit color.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto hdiv(au::DividerProps props, float w = 220.0F) -> au::Node {
    return demo_frame(au::Node{au::Divider{std::move(props)}}, w, 26.0F);
}

auto vdiv(au::DividerProps props, float h = 48.0F) -> au::Node {
    return demo_frame(au::Node{au::Divider{std::move(props)}}, 32.0F, h);
}

auto list_item(const std::string &text) -> au::Node {
    auto t = std::make_shared<au::Text>(au::TextProps().set_content(au::LocalizedString{text}).set_font_size(13.0F));
    auto col = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{t}});
    col->set_modifier(
        au::Modifier{}.padding(au::EdgeInsets{.left = 16.0F, .top = 4.0F, .right = 16.0F, .bottom = 4.0F}));
    return au::Node{col};
}

auto list_group(float indent, float end_indent) -> au::Node {
    std::vector<au::Node> kids{list_item("Group title"), list_item("List item A"),
                               au::Node{au::Divider{au::DividerProps().set_indent(indent).set_end_indent(end_indent)}},
                               list_item("List item B"), list_item("List item C")};
    auto col = std::make_shared<au::Column>(std::move(kids));
    col->set_modifier(au::Modifier{}.width(280.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return au::Node{col};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original layout preserved.
    au::Column default_col{
        GradientTitle{"Divider widget"},
        gap(12.0F),
        au::Text{au::LocalizedString{"List item A"}},
        au::Divider{au::DividerProps().set_indent(16.0F).set_end_indent(16.0F)},
        au::Text{au::LocalizedString{"List item B (with left/right indent)"}},
        gap(12.0F),
        au::Text{au::LocalizedString{"Two columns with a vertical divider in the middle:"}},
        au::Row{au::Text{au::LocalizedString{"Left column content"}},
                au::Divider{au::DividerProps().set_orientation(au::Orientation::Vertical).set_thickness(2.0F)},
                au::Text{au::LocalizedString{"Right column content"}}}};
    au::Node default_body{std::move(default_col)};

    std::vector<au::Node> props;
    props.push_back(demo_prop_label("orientation: Horizontal (full width) / Vertical (with fixed parent height 48dp)"));
    props.emplace_back(
        au::Row{demo_prop_specimen("Horizontal", hdiv(au::DividerProps())),
                demo_prop_specimen("Vertical", vdiv(au::DividerProps().set_orientation(au::Orientation::Vertical)))});
    props.push_back(
        demo_group({demo_prop_label("thickness: 1 / 2 / 4 dp line weight"),
                    au::Row{demo_prop_specimen("thickness = 1", hdiv(au::DividerProps().set_thickness(1.0F))),
                            demo_prop_specimen("thickness = 2", hdiv(au::DividerProps().set_thickness(2.0F))),
                            demo_prop_specimen("thickness = 4", hdiv(au::DividerProps().set_thickness(4.0F)))}},
                   6.0F));
    props.push_back(demo_prop_pair("color: inherited (theme.outline_variant) vs explicit red", hdiv(au::DividerProps()),
                                   hdiv(au::DividerProps().set_color(pal::AURORA_DANGER))));
    props.push_back(demo_group(
        {demo_prop_label("indent / end_indent: start and end inset in dp"),
         au::Row{demo_prop_specimen("indent = 0, end_indent = 0", hdiv(au::DividerProps(), 180.0F)),
                 demo_prop_specimen("indent = 24, end_indent = 0", hdiv(au::DividerProps().set_indent(24.0F), 180.0F)),
                 demo_prop_specimen("indent = 8, end_indent = 40",
                                    hdiv(au::DividerProps().set_indent(8.0F).set_end_indent(40.0F), 180.0F))}},
        6.0F));
    au::Node props_body = demo_group(std::move(props), 8.0F);

    std::vector<au::Node> linkages;
    linkages.push_back(demo_group({demo_prop_label("indent alignment stage: no indent / left aligned to title text "
                                                   "(indent 16) / both sides (indent 16 + end 16)"),
                                   au::Row{demo_prop_specimen("no indent", list_group(0.0F, 0.0F)),
                                           demo_prop_specimen("indent 16", list_group(16.0F, 0.0F))},
                                   demo_prop_specimen("indent 16 + end_indent 16", list_group(16.0F, 16.0F))},
                                  8.0F));
    au::Row toolbar{au::Text{au::LocalizedString{"toolbar"}}, demo_tile("B", pal::AURORA_PRIMARY, 56.0F, 28.0F),
                    vdiv(au::DividerProps().set_orientation(au::Orientation::Vertical).set_thickness(2.0F), 28.0F),
                    demo_tile("I", pal::AURORA_ACCENT, 56.0F, 28.0F)};
    au::Column side_by_side{std::move(toolbar), hdiv(au::DividerProps().set_thickness(2.0F), 420.0F),
                            au::Text{au::LocalizedString{"content area below horizontal divider"}}};
    side_by_side.set_modifier(
        au::Modifier{}.padding(6.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    linkages.push_back(demo_group(
        {demo_prop_label(
             "horizontal and vertical dividers mixed: vertical separates tool buttons, horizontal separates content"),
         au::Node{std::move(side_by_side)}},
        8.0F));
    linkages.push_back(demo_group(
        {demo_prop_label(
             "theme outline_variant fallback: inherited divider follows theme while explicit color stays fixed"),
         au::Row{demo_prop_specimen("inherited (theme color)", hdiv(au::DividerProps(), 200.0F)),
                 demo_prop_specimen("explicit (fixed accent)",
                                    hdiv(au::DividerProps().set_color(pal::AURORA_ACCENT), 200.0F))}},
        8.0F));
    au::Node linkages_body = demo_group(std::move(linkages), 14.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Divider · Aurora Demo", 480.0F, 380.0F, "divider");
}
