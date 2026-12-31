// Focus management demo (non-control, three sections):
//   1 Default    - 5 focusable buttons in a column; Forward/Backward moves focus and label highlights current item
//   (built-in focus ring). 2 Options    - request_focus(widget); clear(); move_focus all 6 FocusDirection values;
//   set_on_change(old,new); Widget::set_focusable(bool);
//                  Widget::set_tab_index(int); push_scope/pop_scope/scope_depth.
//   3 Combinations - 3x3 directional grid navigation (Up/Down/Left/Right) with focused name and row/col; custom
//   tab_index order
//                  4,2,3,1 with Input 2 focusable toggle skip + clear focus; modal scope stack isolation outer/inner
//                  buttons.
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/event/focus.h"
#include "demo_common.h"

namespace {

auto mk_button(const std::string &label) -> std::shared_ptr<au::Button> {
    return std::make_shared<au::Button>(au::ButtonProps().set_label(label));
}

auto mk_action(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = mk_button(label);
    b->on_click = std::move(fn);
    return au::Node{b};
}

auto idx_of(const std::vector<std::shared_ptr<au::Button>> &btns, const au::Widget *w) -> int {
    for (std::size_t i = 0; i < btns.size(); ++i) {
        if (w != nullptr && btns[i].get() == w) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    au::FocusManager fm_default;
    std::vector<std::shared_ptr<au::Button>> def_btns;
    for (int i = 1; i <= 5; ++i) {
        def_btns.push_back(mk_button("Focus item " + std::to_string(i)));
    }
    auto def_label =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"focus: none (use Next/Prev or Tab)"});
    fm_default.set_root(nullptr);
    fm_default.set_on_change([&def_btns, def_label](au::Widget *old_w, au::Widget *new_w) -> void {
        const int oi = idx_of(def_btns, old_w);
        const int ni = idx_of(def_btns, new_w);
        def_label->set(
            au::LocalizedString{"focus changed: old=" + (oi >= 0 ? "item " + std::to_string(oi + 1) : "none") +
                                " -> new=" + (ni >= 0 ? "item " + std::to_string(ni + 1) : "none")});
    });
    std::vector<au::Node> def_nodes;
    def_nodes.reserve(def_btns.size());
    for (auto &b : def_btns) {
        def_nodes.emplace_back(b);
    }
    auto def_root = std::make_shared<au::Column>(def_nodes);
    fm_default.set_root(def_root.get());
    fm_default.request_focus(def_btns[0].get());
    auto def_next = mk_action("move_focus(Forward)",
                              [&fm_default]() -> void { (void)fm_default.move_focus(au::FocusDirection::Forward); });
    auto def_prev = mk_action("move_focus(Backward)",
                              [&fm_default]() -> void { (void)fm_default.move_focus(au::FocusDirection::Backward); });
    au::Node default_body = au::Column{
        GradientTitle{"Focus management"},
        au::Text{"1 Default - five buttons in a column; focused item shows the built-in focus ring"},
        au::Node{def_root},
        au::Row{std::move(def_next), std::move(def_prev)},
        au::Text{au::TextProps().set_content(*def_label)},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label(
        "2 Options - FocusManager: request_focus(widget), clear(), move_focus(FocusDirection), set_on_change(cb)"));
    props.emplace_back(au::Text{"FocusDirection all 6 values: Forward | Backward | Up | Down | Left | Right"});
    props.emplace_back(
        au::Text{"Widget focus properties: set_focusable(bool) (default true for Button/TextInput); set_tab_index(int) "
                 "controls Tab order; focus ring arrives by Keyboard vs Programmatic/Pointer/ScopeEntry"});
    props.emplace_back(
        au::Text{"Focus scope stack: push_scope(Widget* subtree) | pop_scope() | scope_depth() | scope_subtree() "
                 "(focus trap primitive behind modal Dialog/Popup)"});
    props.emplace_back(
        au::Text{"on_change(old,new) callback reports both sides; clear() sends old -> nullptr; request_focus(w) sets "
                 "Programmatic arrival; move_focus uses Keyboard arrival"});
    props.push_back(demo_prop_label("Standalone FocusManager mini stage (B1..B3)"));
    au::FocusManager fm_props;
    auto p1 = mk_button("B1");
    auto p2 = mk_button("B2");
    auto p3 = mk_button("B3");
    auto props_root =
        std::make_shared<au::Column>(std::initializer_list<au::Node>{au::Node{p1}, au::Node{p2}, au::Node{p3}});
    auto props_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"props stage: focused=none scope_depth=0"});
    std::vector<std::shared_ptr<au::Button>> pbtns{p1, p2, p3};
    auto refresh_props = [&fm_props, &pbtns, props_label, &props_root]() -> void {
        const int i = idx_of(pbtns, fm_props.focused());
        props_label->set(
            au::LocalizedString{"props stage: focused=" + (i >= 0 ? "B" + std::to_string(i + 1) : "none") +
                                " scope_depth=" + std::to_string(fm_props.scope_depth()) + " subtree=" +
                                (fm_props.scope_subtree() == nullptr
                                     ? "null"
                                     : (fm_props.scope_subtree() == props_root.get() ? "B1..B3" : "other"))});
    };
    fm_props.set_root(props_root.get());
    fm_props.set_on_change([refresh_props](au::Widget *, au::Widget *) -> void { refresh_props(); });
    props.emplace_back(props_root);
    props.emplace_back(au::Row{
        mk_action("request_focus(B3)", [&fm_props, p3]() -> void { fm_props.request_focus(p3.get()); }),
        mk_action("clear()", [&fm_props]() -> void { fm_props.clear(); }),
        mk_action("Forward", [&fm_props]() -> void { (void)fm_props.move_focus(au::FocusDirection::Forward); }),
        mk_action("Backward", [&fm_props]() -> void { (void)fm_props.move_focus(au::FocusDirection::Backward); }),
        mk_action("Up", [&fm_props]() -> void { (void)fm_props.move_focus(au::FocusDirection::Up); }),
        mk_action("Down", [&fm_props]() -> void { (void)fm_props.move_focus(au::FocusDirection::Down); }),
        mk_action("Left", [&fm_props]() -> void { (void)fm_props.move_focus(au::FocusDirection::Left); }),
        mk_action("Right", [&fm_props]() -> void { (void)fm_props.move_focus(au::FocusDirection::Right); }),
    });
    props.emplace_back(au::Row{
        mk_action("push_scope(B1..B3)", [&fm_props, &props_root]() -> void { fm_props.push_scope(props_root.get()); }),
        mk_action("pop_scope()", [&fm_props]() -> void { fm_props.pop_scope(); }),
    });
    props.emplace_back(au::Text{au::TextProps().set_content(*props_label)});
    refresh_props();
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Combinations: 3x3 directional grid
    au::FocusManager fm_grid;
    std::vector<std::shared_ptr<au::Button>> grid_btns;
    std::vector<au::Node> grid_rows;
    for (int r = 0; r < 3; ++r) {
        std::vector<au::Node> row_nodes;
        for (int c = 0; c < 3; ++c) {
            auto b = mk_button("Cell " + std::to_string(r) + "," + std::to_string(c));
            grid_btns.push_back(b);
            row_nodes.emplace_back(b);
        }
        grid_rows.emplace_back(au::Row{std::move(row_nodes)});
    }
    auto grid_root = std::make_shared<au::Column>(grid_rows);
    auto grid_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"grid focus: Cell 1,1 (row 1 col 1); use direction buttons for Up/Down/Left/Right"});
    auto refresh_grid = [&fm_grid, &grid_btns, grid_label]() -> void {
        int found = -1;
        for (std::size_t i = 0; i < grid_btns.size(); ++i) {
            if (fm_grid.has_focus(grid_btns[i].get())) {
                found = static_cast<int>(i);
            }
        }
        if (found < 0) {
            grid_label->set(au::LocalizedString{"grid focus: none"});
        } else {
            grid_label->set(au::LocalizedString{"grid focus: Cell " + std::to_string(found / 3) + "," +
                                                std::to_string(found % 3) + " (row " + std::to_string(found / 3) +
                                                " col " + std::to_string(found % 3) + ")"});
        }
    };
    fm_grid.set_root(grid_root.get());
    fm_grid.set_on_change([refresh_grid](au::Widget *, au::Widget *) -> void { refresh_grid(); });
    fm_grid.request_focus(grid_btns[4].get());
    for (auto &grid_btn : grid_btns) {
        grid_btn->on_click = [&fm_grid, &grid_btns, &grid_btn]() -> void { fm_grid.request_focus(grid_btn.get()); };
    }
    auto mk_dir = [&fm_grid](const char *label, au::FocusDirection d) -> au::Node {
        return mk_action(label, [&fm_grid, d]() -> void { (void)fm_grid.move_focus(d); });
    };

    // custom tab order inputs
    au::FocusManager fm_inputs;
    auto i4 = std::make_shared<au::TextInput>(au::TextInputProps().set_value("Input 4 (tab_index 4)"));
    auto i2 = std::make_shared<au::TextInput>(au::TextInputProps().set_value("Input 2 (tab_index 2)"));
    auto i3 = std::make_shared<au::TextInput>(au::TextInputProps().set_value("Input 3 (tab_index 3)"));
    auto i1 = std::make_shared<au::TextInput>(au::TextInputProps().set_value("Input 1 (tab_index 1)"));
    i4->set_tab_index(4);
    i2->set_tab_index(2);
    i3->set_tab_index(3);
    i1->set_tab_index(1);
    for (const auto &inp : {i4, i2, i3, i1}) {
        inp->set_modifier(au::Modifier{}.width(260.0F));
    }
    auto inputs_root = std::make_shared<au::Column>(
        std::initializer_list<au::Node>{au::Node{i4}, au::Node{i2}, au::Node{i3}, au::Node{i1}});
    auto input_label = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"tab order: 1 -> 2 -> 3 -> 4 (Input 2 focusable=true); focused=none"});
    std::vector<std::shared_ptr<au::TextInput>> inputs{i4, i2, i3, i1};
    auto refresh_inputs = [&fm_inputs, &inputs, input_label, i2]() -> void {
        std::string name = "none";
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            if (fm_inputs.has_focus(inputs[i].get())) {
                static const char *names[] = {"Input 4", "Input 2", "Input 3", "Input 1"};
                name = names[i];
            }
        }
        input_label->set(au::LocalizedString{"tab order 1->2->3->4; Input 2 focusable=" +
                                             std::string{i2->focusable() ? "true" : "false"} + "; focused=" + name});
    };
    fm_inputs.set_root(inputs_root.get());
    fm_inputs.set_on_change([refresh_inputs](au::Widget *, au::Widget *) -> void { refresh_inputs(); });
    auto toggle_skip =
        mk_action("toggle Input 2 set_focusable(false/true)", [&fm_inputs, i2, refresh_inputs]() -> void {
            i2->set_focusable(!i2->focusable());
            if (!i2->focusable() && fm_inputs.has_focus(i2.get())) {
                (void)fm_inputs.move_focus(au::FocusDirection::Forward);
            }
            refresh_inputs();
        });
    auto clear_inputs = mk_action("clear() inputs focus", [&fm_inputs]() -> void { fm_inputs.clear(); });

    // scope stack
    au::FocusManager fm_scope;
    auto o1 = mk_button("Outer 1");
    auto o2 = mk_button("Outer 2");
    auto o3 = mk_button("Outer 3");
    auto n1 = mk_button("Dialog 1");
    auto n2 = mk_button("Dialog 2");
    auto n3 = mk_button("Dialog 3");
    auto dialog_root =
        std::make_shared<au::Column>(std::initializer_list<au::Node>{au::Node{n1}, au::Node{n2}, au::Node{n3}});
    auto scope_root = std::make_shared<au::Column>(
        std::initializer_list<au::Node>{au::Node{o1}, au::Node{o2}, au::Node{o3}, au::Node{dialog_root}});
    auto scope_label =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"scope: depth=0 focused=none"});
    std::vector<std::shared_ptr<au::Button>> scope_btns{o1, o2, o3, n1, n2, n3};
    auto refresh_scope = [&fm_scope, &scope_btns, scope_label]() -> void {
        std::string name = "none";
        for (std::size_t i = 0; i < scope_btns.size(); ++i) {
            if (fm_scope.has_focus(scope_btns[i].get())) {
                static const char *names[] = {"Outer 1", "Outer 2", "Outer 3", "Dialog 1", "Dialog 2", "Dialog 3"};
                name = names[i];
            }
        }
        scope_label->set(
            au::LocalizedString{"scope: depth=" + std::to_string(fm_scope.scope_depth()) + " focused=" + name});
    };
    fm_scope.set_root(scope_root.get());
    fm_scope.set_on_change([refresh_scope](au::Widget *, au::Widget *) -> void { refresh_scope(); });
    fm_scope.request_focus(o1.get());
    for (auto &scope_btn : scope_btns) {
        scope_btn->on_click = [&fm_scope, &scope_btns, &scope_btn]() -> void {
            fm_scope.request_focus(scope_btn.get());
        };
    }
    auto enter_scope = mk_action("enter dialog scope: push_scope(dialog)",
                                 [&fm_scope, &dialog_root]() -> void { fm_scope.push_scope(dialog_root.get()); });
    auto exit_scope = mk_action("leave dialog scope: pop_scope()", [&fm_scope]() -> void { fm_scope.pop_scope(); });
    auto scope_next = mk_action("move_focus(Forward) inside scope",
                                [&fm_scope]() -> void { (void)fm_scope.move_focus(au::FocusDirection::Forward); });

    au::Node linkages_body = au::Column{
        demo_prop_label("3 Combinations 1 - 3x3 directional focus navigation (Up/Down/Left/Right)"),
        au::Node{grid_root},
        au::Row{mk_dir("Up", au::FocusDirection::Up), mk_dir("Down", au::FocusDirection::Down),
                mk_dir("Left", au::FocusDirection::Left), mk_dir("Right", au::FocusDirection::Right)},
        au::Text{au::TextProps().set_content(*grid_label)},
        demo_prop_label("3 Combinations 2 - custom tab_index 4,2,3,1 + focusable(false) skip + clear()"),
        au::Node{inputs_root},
        au::Row{mk_action("move_focus(Forward)",
                          [&fm_inputs]() -> void { (void)fm_inputs.move_focus(au::FocusDirection::Forward); }),
                toggle_skip, clear_inputs},
        au::Text{au::TextProps().set_content(*input_label)},
        demo_prop_label(
            "3 Combinations 3 - focus scope stack isolation (outer 3 + dialog 3): push_scope traps Tab inside dialog"),
        au::Node{scope_root},
        au::Row{enter_scope, exit_scope, scope_next},
        au::Text{au::TextProps().set_content(*scope_label)},
    };
    au::Node linkages_wrapped = demo_group({std::move(linkages_body)}, 6.0F);
    refresh_scope();
    refresh_inputs();
    refresh_grid();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_wrapped),
                             "Focus management · Aurora Demo", 960.0F, 900.0F, "focus");
}
