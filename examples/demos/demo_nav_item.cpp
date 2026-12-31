// NavItem widget demo (three sections):
//   1 Default    - default navigation item row.
//   2 Properties - title, subtitle, leading/trailing text, selected.
//   3 Linkages   - sidebar routing, external route jump + badge update, narrow/wide layout.
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"NavItem widget"},
        gap(12),
        au::NavItem{"Home"},
        demo_prop_label("inherits ListTile setters; type_name() == NavItem"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(demo_prop_specimen("title: Dashboard", au::NavItem{"Dashboard"}));
    props.push_back(
        demo_prop_specimen("subtitle: empty vs explicit",
                           au::Row{au::NavItem{"Dashboard"}, au::NavItem{"Dashboard", "Overview and metrics"}}));
    props.push_back(
        demo_prop_specimen("leading/trailing: text prefix and suffix",
                           au::Row{au::Node{std::move(au::NavItem{"Inbox"}.set_leading("IN").set_trailing("3"))},
                                   au::Node{std::move(au::NavItem{"Archive"}.set_leading("AR").set_trailing("99+"))}}));
    props.push_back(demo_prop_specimen(
        "selected: false | true",
        au::Row{au::NavItem{"Idle route"}, au::Node{std::move(au::NavItem{"Active route"}.set_selected(true))}}));
    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: 4 NavItems sidebar driven by one route index, detail content follows.
    auto route = std::make_shared<au::State<int>>(0);
    auto detail = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"Page: Home"});
    auto updating = std::make_shared<bool>(false);
    auto item0 = std::make_shared<au::NavItem>("Home", "Overview");
    auto item1 = std::make_shared<au::NavItem>("Inbox", "Messages");
    auto item2 = std::make_shared<au::NavItem>("Files", "Documents");
    auto item3 = std::make_shared<au::NavItem>("Settings", "Preferences");
    item0->set_leading("H");
    item1->set_leading("I");
    item2->set_leading("F");
    item3->set_leading("S");
    item0->set_trailing("0");
    item1->set_trailing("3");
    item2->set_trailing("12");
    item3->set_trailing("");
    item0->set_selected(true);
    const std::array<au::NavItem *, 4> items{item0.get(), item1.get(), item2.get(), item3.get()};
    static constexpr std::array<const char *, 4> AURORA_PAGES = {"Home", "Inbox", "Files", "Settings"};
    const auto select_route = [route, detail, updating, items](int index) -> void {
        if (*updating) {
            return;
        }
        *updating = true;
        for (int i = 0; i < 4; ++i) {
            items.at(static_cast<std::size_t>(i))->set_selected(i == index);
        }
        route->set(index);
        detail->set(au::LocalizedString{std::string{"Page: "} + AURORA_PAGES.at(static_cast<std::size_t>(index))});
        *updating = false;
    };
    item0->set_on_selected_change([select_route](bool on) -> void {
        if (on) {
            select_route(0);
        }
    });
    item1->set_on_selected_change([select_route](bool on) -> void {
        if (on) {
            select_route(1);
        }
    });
    item2->set_on_selected_change([select_route](bool on) -> void {
        if (on) {
            select_route(2);
        }
    });
    item3->set_on_selected_change([select_route](bool on) -> void {
        if (on) {
            select_route(3);
        }
    });
    au::Column sidebar{au::Node{item0}, au::Node{item1}, au::Node{item2}, au::Node{item3}};
    sidebar.set_modifier(au::Modifier{}.width(200.0F));
    au::Column page_card{
        au::Text{au::TextProps().set_content(*detail)},
        au::Text{"Right-hand detail card updates with the selected NavItem."},
    };
    linkages.push_back(
        demo_group({demo_prop_label("4 NavItems x shared route State<int> x detail card (single selection)"),
                    au::Row{std::move(sidebar), Card{std::move(page_card)}}},
                   8.0F));

    // Linkage 2: external route jump and trailing badge update.
    auto ext_item = std::make_shared<au::NavItem>("Inbox", "3 unread");
    ext_item->set_leading("I");
    ext_item->set_trailing("3");
    auto ext_readout =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"selected=false | badge=3"});
    auto jump = std::make_shared<au::Button>(au::ButtonProps().set_label("jump to Settings"));
    jump->on_click = [item = ext_item.get(), ext_readout]() -> void {
        item->set_title("Settings");
        item->set_selected(true);
        item->set_trailing("NEW");
        ext_readout->set(au::LocalizedString{"selected=true | badge=NEW | route jump = Settings"});
    };
    auto unread = std::make_shared<au::Button>(au::ButtonProps().set_label("unread--"));
    unread->on_click = [item = ext_item.get(), ext_readout]() -> void {
        item->set_trailing("2");
        ext_readout->set(
            au::LocalizedString{"selected=" + std::string{item->is_selected() ? "true" : "false"} + " | badge=2"});
    };
    linkages.push_back(
        demo_group({demo_prop_label("external route jump x set_selected + set_title/set_trailing badge update"),
                    au::Node{ext_item}, au::Row{au::Node{jump}, au::Node{unread}},
                    au::Text{au::TextProps().set_content(*ext_readout)}},
                   8.0F));

    // Linkage 3: narrow 80dp vs wide 220dp sidebar.
    au::Column narrow{au::Node{std::move(au::NavItem{"H"}.set_selected(true))}, au::NavItem{"I"}, au::NavItem{"F"}};
    narrow.set_modifier(au::Modifier{}.width(80.0F));
    au::Column wide{au::Node{std::move(au::NavItem{"Home", "Overview"}.set_leading("H").set_selected(true))},
                    au::Node{std::move(au::NavItem{"Inbox", "Messages"}.set_leading("I").set_trailing("3"))},
                    au::Node{std::move(au::NavItem{"Files", "Documents"}.set_leading("F"))}};
    wide.set_modifier(au::Modifier{}.width(220.0F));
    linkages.push_back(
        demo_group({demo_prop_label("narrow width=80 (title only) vs wide width=220 (subtitle + markers)"),
                    au::Row{demo_prop_specimen("narrow", au::Node{std::move(narrow)}),
                            demo_prop_specimen("wide", au::Node{std::move(wide)})}},
                   8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    item0.reset();
    item1.reset();
    item2.reset();
    item3.reset();
    ext_item.reset();
    jump.reset();
    unread.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "NavItem · Aurora Demo", 640.0F, 520.0F, "nav_item");
}
