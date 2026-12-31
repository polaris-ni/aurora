// StickyHeader widget demo (three sections):
//   1 Default    - original 4-group sticky list preserved.
//   2 Properties - no business props (base Widget props only): single-child slot StickyHeader(Node child);
//                  pinned offset is driven by parent Scroll viewport, so fixed-height bordered Scroll hosts are shown.
//   3 Linkages   - multi-group continuous stick/顶出, StickyHeader vs plain first Text scroll comparison,
//                  dynamic header title/height refresh with content.
#include <array>
#include <memory>
#include <string>
#include <vector>

#include "aurora/widget/sticky_header.h"
#include "demo_common.h"

namespace {

auto header_node(const std::string &title, float extra_h = 0.0F, au::Color bg = pal::AURORA_PRIMARY_SOFT) -> au::Node {
    au::Text label{au::LocalizedString{title}};
    label.bold().color(pal::AURORA_TEXT);
    label.set_modifier(au::Modifier{}.padding(8.0F).height(28.0F + extra_h).background(bg));
    return au::StickyHeader{au::Node{std::move(label)}};
}

auto row_node(const std::string &text) -> au::Node {
    au::Text item{au::LocalizedString{text}};
    item.set_modifier(au::Modifier{}.padding(6.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return item;
}

auto group_list(int groups, int rows_per, float extra_h, float h) -> au::Scroll {
    std::vector<au::Node> kids;
    const std::array<au::Color, 3> tints = {pal::AURORA_PRIMARY_SOFT, pal::AURORA_OK, pal::AURORA_WARN};
    for (int g = 0; g < groups; ++g) {
        kids.push_back(header_node("Group " + std::to_string(g), extra_h, tints.at(static_cast<std::size_t>(g % 3))));
        for (int i = 0; i < rows_per; ++i) {
            kids.push_back(row_node("entry " + std::to_string(g) + "." + std::to_string(i)));
        }
    }
    au::Scroll scroll{au::Node{au::Column(std::move(kids))}};
    scroll.set_modifier(
        au::Modifier{}.size(300.0F, h).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return scroll;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original sticky list preserved.
    auto header = [](const std::string &title) -> au::Node {
        au::Text label{au::LocalizedString{title}};
        label.bold().color(pal::AURORA_TEXT);
        label.set_modifier(au::Modifier{}.padding(8.0F).background(pal::AURORA_PRIMARY_SOFT));
        return au::StickyHeader{au::Node{std::move(label)}};
    };
    auto row = [](const std::string &text) -> au::Node {
        au::Text item{au::LocalizedString{text}};
        item.set_modifier(
            au::Modifier{}.padding(6.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
        return item;
    };
    std::vector<au::Node> kids;
    for (int group = 0; group < 4; ++group) {
        kids.emplace_back(header("Group " + std::to_string(group)));
        for (int i = 0; i < 6; ++i) {
            kids.emplace_back(row("  entry " + std::to_string(i)));
        }
    }
    au::Scroll scroll{au::Node{au::Column(std::move(kids))}};
    scroll.set_modifier(au::Modifier{}.size(340.0F, 260.0F).border(1.0F, pal::AURORA_BORDER));
    au::Column original{
        GradientTitle{"StickyHeader"}, gap(12),
        au::Text{au::LocalizedString{
            "Scrollable list: group headers stick to the top; the next header pushes the previous one out"}},
        gap(8), Card{std::move(scroll)}};
    au::Node default_body = Card{std::move(original)};

    // 2 Properties: constructor slot + host Scroll requirement.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("props: base Widget props only (no business keys). StickyHeader(Node child) single-child slot; "
                        "offset is governed by parent Scroll"));
    auto s1 = group_list(1, 8, 0.0F, 120.0F);
    auto s2 = group_list(1, 8, 16.0F, 120.0F);
    props.emplace_back(au::Row{demo_prop_specimen("single group header 28dp + 8 rows in fixed 300x120 Scroll",
                                                  au::Node{std::make_shared<au::Scroll>(std::move(s1))}),
                               demo_prop_specimen("same with taller 44dp header (extra padding height)",
                                                  au::Node{std::make_shared<au::Scroll>(std::move(s2))})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    auto multi = std::make_shared<au::Scroll>(group_list(3, 8, 0.0F, 200.0F));
    au::Node multi_stage = demo_group({demo_prop_label("multi-group continuous stick: 3 groups x 8 rows in 260dp fixed "
                                                       "Scroll; opaque headers overlap and push previous header out"),
                                       au::Node{multi}},
                                      5.0F);

    // Sticky vs plain header side by side.
    std::vector<au::Node> sticky_kids;
    std::vector<au::Node> plain_kids;
    sticky_kids.push_back(header_node("Sticky title (stays)", 0.0F, pal::AURORA_ACCENT));
    plain_kids.push_back(row_node("Plain title (scrolls away)"));
    for (int i = 0; i < 12; ++i) {
        sticky_kids.push_back(row_node("sticky row " + std::to_string(i)));
        plain_kids.push_back(row_node("plain row " + std::to_string(i)));
    }
    au::Scroll sticky_scroll{au::Node{au::Column(std::move(sticky_kids))}};
    sticky_scroll.set_modifier(
        au::Modifier{}.size(230.0F, 160.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    au::Scroll plain_scroll{au::Node{au::Column(std::move(plain_kids))}};
    plain_scroll.set_modifier(
        au::Modifier{}.size(230.0F, 160.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    auto sticky_ptr = std::make_shared<au::Scroll>(std::move(sticky_scroll));
    au::Node compare_stage =
        demo_group({demo_prop_label("compare scroll both columns: left StickyHeader stays pinned at top, right plain "
                                    "Text title scrolls out of viewport"),
                    au::Row{demo_prop_specimen("StickyHeader", au::Node{sticky_ptr}),
                            demo_prop_specimen("plain Column top Text",
                                               au::Node{std::make_shared<au::Scroll>(std::move(plain_scroll))})}},
                   5.0F);

    // Dynamic title + height update.
    auto title_b = std::make_shared<au::State<bool>>(false);
    auto dyn_text = au::computed([title_b]() -> au::LocalizedString {
        return au::LocalizedString{title_b->get() ? "Dynamic group B (updated)" : "Dynamic group A"};
    });
    au::Text dyn_label{au::TextProps().set_content(dyn_text)};
    dyn_label.bold().color(pal::AURORA_TEXT);
    auto dyn_header = au::Node{au::StickyHeader{au::Node{std::move(dyn_label)}}};
    auto toggle_title = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle header title"));
    toggle_title->on_click = [title_b]() -> void { title_b->set(!title_b->get()); };
    std::vector<au::Node> dyn_kids;
    dyn_kids.push_back(std::move(dyn_header));
    for (int i = 0; i < 8; ++i) {
        dyn_kids.push_back(row_node("dyn row " + std::to_string(i)));
    }
    au::Scroll dyn_scroll{au::Node{au::Column(std::move(dyn_kids))}};
    dyn_scroll.set_modifier(
        au::Modifier{}.size(300.0F, 130.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    au::Node dynamic_stage =
        demo_group({demo_prop_label("content update: State-backed title text toggles live; sticky header refreshes and "
                                    "following rows stay aligned"),
                    au::Node{toggle_title}, au::Node{std::make_shared<au::Scroll>(std::move(dyn_scroll))}},
                   5.0F);

    au::Node linkages_body =
        demo_group({std::move(multi_stage), std::move(compare_stage), std::move(dynamic_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "StickyHeader · Aurora Demo", 520.0F, 460.0F, "sticky_header");
}
