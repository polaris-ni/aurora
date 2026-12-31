// InspectorPanel widget demo (three sections):
//   1 Default    - empty InspectorPanel (no target tree) and constructed target tree.
//   2 Properties - constructor root_getter + tree_ratio 0.2/0.35/0.6, set_root, refresh,
//                  selected_widget/on_select_widget, current_props, export_code + on_export_code.
//   3 Linkages   - dynamic subtree switch, ratio comparison stages, modify target + refresh + export.
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto sample_tree() -> au::Node {
    return au::Column{
        au::Text{"Inspector target root"},
        au::Button{au::ButtonProps().set_label("Save")},
        au::Button{au::ButtonProps().set_label("Cancel")},
        au::Text{"Status: ready"},
    };
}

auto variant_tree_a() -> au::Node {
    return au::Column{au::Text{"Tree A root"}, au::Button{au::ButtonProps().set_label("Run")}, au::Text{"A body"}};
}

auto variant_tree_b() -> au::Node {
    return au::Column{au::Text{"Tree B root"}, au::Button{au::ButtonProps().set_label("Enable preview")},
                      au::Text{"B body"}};
}

auto inspector_box(std::shared_ptr<au::InspectorPanel> panel, float height = 230.0F) -> au::Node {
    auto host = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{std::move(panel)}});
    host->set_modifier(au::Modifier{}
                           .width(540.0F)
                           .height(height)
                           .background(au::Color{241, 245, 249})
                           .border(1.0F, au::Color{148, 163, 184}));
    return au::Node{host};
}

auto make_panel(float ratio = 0.35F) -> std::shared_ptr<au::InspectorPanel> {
    return std::make_shared<au::InspectorPanel>(std::function<au::Node()>([]() -> au::Node { return sample_tree(); }),
                                                ratio);
}

auto prop_summary(const au::InspectorPanel &panel) -> std::string {
    std::string summary = "selected_widget() = ";
    summary += panel.selected_widget() != nullptr ? panel.selected_widget()->type_name() : "nullptr";
    summary += ", current_props().size() = " + std::to_string(panel.current_props().size());
    return summary;
}

auto truncated(std::string text, std::size_t limit) -> std::string {
    if (text.size() > limit) {
        text.resize(limit);
        text += "...";
    }
    return text;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    auto empty_panel = std::make_shared<au::InspectorPanel>();
    const std::string empty_state =
        prop_summary(*empty_panel) + ", export_code().size() = " + std::to_string(empty_panel->export_code().size());
    au::Node default_body = au::Column{
        GradientTitle{"InspectorPanel widget"},
        gap(12),
        inspector_box(empty_panel, 160.0F),
        demo_prop_label("default InspectorPanel() has no target tree: " + empty_state),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;

    props.push_back(demo_prop_specimen("root_getter + default tree_ratio=0.35: left tree browser, right property panel",
                                       inspector_box(make_panel(0.35F), 220.0F)));

    props.push_back(demo_prop_specimen(
        "tree_ratio ctor arg: 0.2 (tall tree, wide props) | 0.6 (wide tree, narrow props)",
        au::Column{inspector_box(make_panel(0.2F), 180.0F), inspector_box(make_panel(0.6F), 180.0F)}));

    auto select_state = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"click a tree row to inspect selected_widget() and current_props()"});
    auto select_panel = make_panel(0.35F);
    const std::weak_ptr<au::InspectorPanel> select_weak = select_panel;
    select_panel->on_select_widget = [select_state, select_weak](au::Widget *) -> void {
        if (const auto panel = select_weak.lock()) {
            select_state->set(au::LocalizedString{prop_summary(*panel)});
        }
    };
    props.push_back(demo_prop_specimen(
        "selected_widget() / current_props() / on_select_widget: clicking a row updates the property side",
        au::Column{au::Text{au::TextProps().set_content(*select_state)}, inspector_box(select_panel, 200.0F)}));

    auto export_state =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"export_code() = (press Export) "});
    auto export_panel = make_panel(0.35F);
    auto export_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("Export Code"));
    export_btn->on_click = [export_panel, export_state]() -> void {
        export_state->set(au::LocalizedString{"export_code(): " + truncated(export_panel->export_code(), 360)});
    };
    export_panel->on_export_code = [export_state](const std::string &code) -> void {
        export_state->set(au::LocalizedString{"on_export_code callback: " + truncated(code, 360)});
    };
    props.push_back(demo_prop_specimen(
        "export_code() returns generated C++ text; on_export_code callback receives the same payload (panel button)",
        au::Column{au::Node{export_btn}, au::Text{au::TextProps().set_content(*export_state)},
                   inspector_box(export_panel, 200.0F)}));

    au::Node props_body = demo_group(std::move(props), 12.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: dynamic subtree switching via set_root / refresh.
    auto version = std::make_shared<int>(0);
    auto switch_state = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"tree version = A"});
    auto switch_panel = make_panel(0.35F);
    auto set_a = std::make_shared<au::Button>(au::ButtonProps().set_label("set_root Tree A"));
    set_a->on_click = [switch_panel, version, switch_state]() -> void {
        *version = 0;
        switch_panel->set_root([]() -> au::Node { return variant_tree_a(); });
        switch_state->set(au::LocalizedString{"tree version = A (set_root)"});
    };
    auto set_b = std::make_shared<au::Button>(au::ButtonProps().set_label("set_root Tree B"));
    set_b->on_click = [switch_panel, version, switch_state]() -> void {
        *version = 1;
        switch_panel->set_root([]() -> au::Node { return variant_tree_b(); });
        switch_state->set(au::LocalizedString{"tree version = B (set_root)"});
    };
    auto refresh_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("refresh()"));
    refresh_btn->on_click = [switch_panel, version, switch_state]() -> void {
        switch_panel->refresh();
        switch_state->set(
            au::LocalizedString{std::string{"refresh() rebuilt tree version = "} + (*version == 0 ? "A" : "B")});
    };
    linkages.push_back(demo_group(
        {demo_prop_label(
             "dynamic target tree: set_root() installs a fresh getter, refresh() re-runs the current getter"),
         au::Row{au::Node{set_a}, au::Node{set_b}, au::Node{refresh_btn}},
         au::Text{au::TextProps().set_content(*switch_state)}, inspector_box(switch_panel, 220.0F)},
        8.0F));

    // Linkage 2: tree_ratio 0.2 / 0.35 / 0.6 comparison together.
    linkages.push_back(
        demo_group({demo_prop_label("tree_ratio 0.2 | 0.35 | 0.6: split handle position changes property editor width"),
                    inspector_box(make_panel(0.2F), 150.0F), inspector_box(make_panel(0.35F), 150.0F),
                    inspector_box(make_panel(0.6F), 150.0F)},
                   8.0F));

    // Linkage 3: mutate target data, refresh(), then export updated code.
    auto counter = std::make_shared<int>(1);
    auto refresh_count = std::make_shared<au::State<int>>(0);
    auto export_text =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"export_code() = press export"});
    auto live_panel = std::make_shared<au::InspectorPanel>([counter]() -> au::Node {
        return au::Column{
            au::Text{au::TextProps().set_content(au::LocalizedString{"Counter = " + std::to_string(*counter)})},
            au::Button{au::ButtonProps().set_label(std::string{"Value "} + std::to_string(*counter))},
            au::Text{"live target tree"},
        };
    });
    auto inc_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("target value +1 and refresh()"));
    inc_btn->on_click = [counter, live_panel, refresh_count]() -> void {
        *counter = *counter + 1;
        live_panel->refresh();
        refresh_count->set(refresh_count->get() + 1);
    };
    auto export_live = std::make_shared<au::Button>(au::ButtonProps().set_label("export_code() after refresh"));
    export_live->on_click = [live_panel, export_text]() -> void {
        const std::string code = live_panel->export_code();
        const std::string which = code.find("Counter") != std::string::npos ? "refreshed Counter text" : "snapshot";
        export_text->set(
            au::LocalizedString{std::string{"exported code contains: "} + which + " | " + truncated(code, 220)});
    };
    const auto refresh_line = au::computed([refresh_count, counter]() -> au::LocalizedString {
        return au::LocalizedString{"target value = " + std::to_string(*counter) +
                                   ", refresh() calls = " + std::to_string(refresh_count->get())};
    });
    linkages.push_back(demo_group(
        {demo_prop_label(
             "modify target source -> refresh() rebuilds tree/props -> export_code() reflects the new snapshot"),
         au::Row{au::Node{inc_btn}, au::Node{export_live}}, au::Text{au::TextProps().set_content(refresh_line)},
         au::Text{au::TextProps().set_content(*export_text)}, inspector_box(live_panel, 220.0F)},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    empty_panel.reset();
    select_panel.reset();
    select_state.reset();
    export_panel.reset();
    export_btn.reset();
    export_state.reset();
    switch_panel.reset();
    set_a.reset();
    set_b.reset();
    refresh_btn.reset();
    switch_state.reset();
    live_panel.reset();
    inc_btn.reset();
    export_live.reset();
    export_text.reset();
    refresh_count.reset();
    counter.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "InspectorPanel · Aurora Demo", 660.0F, 540.0F, "inspector_panel");
}
