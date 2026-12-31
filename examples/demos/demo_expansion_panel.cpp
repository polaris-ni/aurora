// ExpansionPanel demo (three sections):
//   1 Default    - original expanded Details + collapsed Advanced settings panels preserved.
//   2 Properties - expanded (ctor initial true/false + set_expanded / toggle, expanded() State<bool>),
//                  header text (ctor only), header_height (serialized prop 24 / 56 via deserialize_props).
//   3 Linkages   - set_expanded / toggle buttons with on_toggle status and disabled-same-value note;
//                  multiple panels sharing expanded states; header_height x header text.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto panel_with_height(const std::string &header, const std::string &body, bool expanded, float height)
    -> std::shared_ptr<au::ExpansionPanel> {
    auto p = std::make_shared<au::ExpansionPanel>(header, au::Node{au::Text{au::LocalizedString{body}}}, expanded);
    au::Json props = au::Json::object();
    props.set("header_height", height);
    p->deserialize_props(props);
    p->set_modifier(au::Modifier{}.width(440.0F));
    return p;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original details + advanced panels preserved.
    au::ExpansionPanel details{"Details",
                               au::Node{au::Column{
                                   au::Text{"Version: " AURORA_VERSION_STRING},
                                   au::Text{"Render: software Painter (no GPU)"},
                                   au::Text{"Backend: Headless / Win32 / GLFW"},
                               }},
                               true};
    details.set_on_toggle(
        [](bool open) -> void { AURORA_LOG_INFO("demo", "Details: ", open ? "Expand" : "Collapse"); });
    au::ExpansionPanel advanced{"Advanced settings", au::Node{au::Text{"Advanced settings content here"}}, false};
    au::Column original{GradientTitle{"ExpansionPanel collapsible panel"}, gap(12), std::move(details), gap(8),
                        std::move(advanced)};
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("expanded: ctor initially_expanded true (shows content) vs false (header only); expanded() "
                        "returns State<bool>&; set_expanded/toggle change it"));
    auto p_open = panel_with_height("Initially expanded", "Content visible when expanded=true", true, 36.0F);
    auto p_closed = panel_with_height("Initially collapsed", "Hidden content", false, 36.0F);
    props.emplace_back(au::Row{demo_prop_specimen("expanded=true", au::Node{p_open}),
                               demo_prop_specimen("expanded=false", au::Node{p_closed})});
    props.push_back(
        demo_prop_label("header_height: property-only (no set_header_height); 24dp compact vs 56dp tall via "
                        "deserialize_props JSON; header text set by ctor"));
    auto p_h24 = panel_with_height("Compact header 24", "Body under compact header", true, 24.0F);
    auto p_h56 = panel_with_height("Tall header 56 with longer title", "Body under tall header", true, 56.0F);
    props.emplace_back(au::Row{demo_prop_specimen("header_height=24", au::Node{p_h24}),
                               demo_prop_specimen("header_height=56", au::Node{p_h56})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages: interactive state/callback.
    auto live =
        panel_with_height("Interactive panel", "Expanded body: on_toggle fires only on real state change", true, 36.0F);
    auto status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"expanded=true toggles=0"});
    auto count = std::make_shared<int>(0);
    live->set_on_toggle([status, count](bool open) -> void {
        ++(*count);
        status->set(au::LocalizedString{std::string{"expanded="} + (open ? "true" : "false") +
                                        " toggles=" + std::to_string(*count)});
    });
    auto expand_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("set_expanded(true)"));
    expand_btn->on_click = [live]() -> void { live->set_expanded(true); };
    auto collapse_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("set_expanded(false)"));
    collapse_btn->on_click = [live]() -> void { live->set_expanded(false); };
    auto toggle_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle()"));
    toggle_btn->on_click = [live]() -> void { live->toggle(); };
    auto stage = demo_group(
        {demo_prop_label(
             "set_expanded(same value) is a no-op with no callback; toggle() flips; click header also toggles"),
         au::Row{au::Node{expand_btn}, au::Node{collapse_btn}, au::Node{toggle_btn}},
         au::Text{au::TextProps().set_content(*status)}, au::Node{live}},
        5.0F);

    // Accordion-style linkage: only one expanded at a time using observable states.
    auto a1 = panel_with_height("Section A", "A content", true, 36.0F);
    auto a2 = panel_with_height("Section B", "B content", false, 36.0F);
    auto a3 = panel_with_height("Section C", "C content", false, 36.0F);
    auto only = [](const std::vector<std::shared_ptr<au::ExpansionPanel>> &panels, std::size_t idx) -> void {
        for (std::size_t i = 0; i < panels.size(); ++i) {
            panels[i]->set_expanded(i == idx);
        }
    };
    auto ba = std::make_shared<au::Button>(au::ButtonProps().set_label("open A"));
    auto bb = std::make_shared<au::Button>(au::ButtonProps().set_label("open B"));
    auto bc = std::make_shared<au::Button>(au::ButtonProps().set_label("open C"));
    ba->on_click = [a1, a2, a3, only]() -> void { only({a1, a2, a3}, 0); };
    bb->on_click = [a1, a2, a3, only]() -> void { only({a1, a2, a3}, 1); };
    bc->on_click = [a1, a2, a3, only]() -> void { only({a1, a2, a3}, 2); };
    auto accordion =
        demo_group({demo_prop_label("accordion linkage: external buttons expand one panel and collapse the others "
                                    "through set_expanded; clicking headers directly can leave several open"),
                    au::Row{au::Node{ba}, au::Node{bb}, au::Node{bc}}, au::Node{a1}, au::Node{a2}, au::Node{a3}},
                   4.0F);

    au::Node linkages_body = demo_group({std::move(stage), std::move(accordion)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "ExpansionPanel · Aurora Demo", 480.0F, 400.0F, "expansion_panel");
}
