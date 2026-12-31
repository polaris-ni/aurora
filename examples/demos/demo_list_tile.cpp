// ListTile widget demo (three sections):
//   1 Default    - default list tile with title and subtitle.
//   2 Properties - title, subtitle, leading/trailing text markers, selected state.
//   3 Linkages   - radio-style selection, text length layout, external vs click selection.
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
        GradientTitle{"ListTile widget"},
        gap(12),
        au::ListTile{"Default row", "Secondary text"},
        demo_prop_label("selected=false, leading/trailing empty"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(demo_prop_specimen("title: explicit", au::ListTile{"Network settings"}));
    props.push_back(demo_prop_specimen(
        "subtitle: empty vs explicit",
        au::Row{au::ListTile{"Title only"}, au::ListTile{"Title with subtitle", "Wi-Fi and cellular options"}}));

    props.push_back(demo_prop_specimen(
        "leading/trailing: text prefix and suffix (NOT icon slots)",
        au::Row{au::Node{std::move(au::ListTile{"Wi-Fi", "Connected"}.set_leading("W").set_trailing("OK"))},
                au::Node{std::move(au::ListTile{"Downloads", "3 pending"}.set_leading("#").set_trailing("99+"))}}));

    props.push_back(demo_prop_specimen(
        "selected: false | true",
        au::Row{au::ListTile{"Normal row"}, au::Node{std::move(au::ListTile{"Selected row"}.set_selected(true))}}));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: three rows with single-selection driven by shared index.
    auto sel_index = std::make_shared<au::State<int>>(0);
    auto sel_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"selected index = 0"});
    auto updating = std::make_shared<bool>(false);
    auto row0 = std::make_shared<au::ListTile>("General", "Language, updates");
    auto row1 = std::make_shared<au::ListTile>("Appearance", "Theme, density");
    auto row2 = std::make_shared<au::ListTile>("Privacy", "Permissions");
    row0->set_leading("1");
    row1->set_leading("2");
    row2->set_leading("3");
    row0->set_selected(true);
    const std::array<au::ListTile *, 3> rows{row0.get(), row1.get(), row2.get()};
    const auto select_row = [sel_index, sel_readout, updating, rows](int index) -> void {
        if (*updating) {
            return;
        }
        *updating = true;
        for (int i = 0; i < 3; ++i) {
            rows.at(static_cast<std::size_t>(i))->set_selected(i == index);
        }
        sel_index->set(index);
        sel_readout->set(au::LocalizedString{"selected index = " + std::to_string(index) +
                                             " | callback toggles row selected state"});
        *updating = false;
    };
    row0->set_on_selected_change([select_row](bool on) -> void {
        if (on) {
            select_row(0);
        }
    });
    row1->set_on_selected_change([select_row](bool on) -> void {
        if (on) {
            select_row(1);
        }
    });
    row2->set_on_selected_change([select_row](bool on) -> void {
        if (on) {
            select_row(2);
        }
    });
    linkages.push_back(demo_group(
        {demo_prop_label("3 ListTiles x shared selected index x on_selected_change radio behavior"), au::Node{row0},
         au::Node{row1}, au::Node{row2}, au::Text{au::TextProps().set_content(*sel_readout)}},
        6.0F));

    // Linkage 2: leading/trailing length and long title inside width=240.
    au::Column narrow{au::Node{std::move(au::ListTile{"A very long settings row title that exceeds the narrow width"}
                                             .set_subtitle("subtitle also long")
                                             .set_leading("LEAD")
                                             .set_trailing("TRAILING"))}};
    narrow.set_modifier(au::Modifier{}.width(240.0F));
    linkages.push_back(
        demo_group({demo_prop_label("leading/trailing short text markers + long title in fixed width=240"),
                    au::Node{std::move(narrow)}},
                   8.0F));

    // Linkage 3: external set_selected vs clicking, observable callback count.
    auto gate_tile = std::make_shared<au::ListTile>("Controlled row", "click or use buttons");
    auto gate_count = std::make_shared<int>(0);
    auto gate_state = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"selected = false"});
    gate_tile->set_on_selected_change([gate_count, gate_state](bool v) -> void {
        ++(*gate_count);
        gate_state->set(au::LocalizedString{"selected = " + std::string{v ? "true" : "false"} +
                                            " | callback count = " + std::to_string(*gate_count)});
    });
    auto btn_on = std::make_shared<au::Button>(au::ButtonProps().set_label("set_selected(true)"));
    btn_on->on_click = [tile = gate_tile.get()]() -> void { tile->set_selected(true); };
    auto btn_off = std::make_shared<au::Button>(au::ButtonProps().set_label("set_selected(false)"));
    btn_off->on_click = [tile = gate_tile.get()]() -> void { tile->set_selected(false); };
    linkages.push_back(
        demo_group({demo_prop_label("external set_selected x pointer click (activate) x on_selected_change count"),
                    au::Node{gate_tile}, au::Row{au::Node{btn_on}, au::Node{btn_off}},
                    au::Text{au::TextProps().set_content(*gate_state)}},
                   8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    row0.reset();
    row1.reset();
    row2.reset();
    gate_tile.reset();
    btn_on.reset();
    btn_off.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "ListTile · Aurora Demo", 620.0F, 520.0F, "list_tile");
}
