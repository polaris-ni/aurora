// Show widget demo (three sections):
//   1 Default    - original toggle banner demo preserved.
//   2 Properties - visible via set_condition(bool) / set_condition_source(ReadOnlyState<bool>):
//                  true mounts child, false unmounts it (not hidden-mounted).
//   3 Linkages   - Show unmount vs Widget::set_show hide, mutually exclusive A/B/C branches, layout space removal.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

auto badge_node(const std::string &text, au::Color color) -> au::Node {
    return au::Node{std::make_shared<BrandBadge>(text, color)};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original toggle banner preserved.
    au::State<bool> visible{true};
    au::Button toggle{au::ButtonProps().set_label(au::LocalizedString{"toggle banner"})};
    toggle.on_click = [visible]() -> void { visible.set(!visible.get()); };
    au::Column default_col{GradientTitle{"Show widget"},
                           gap(12.0F),
                           std::move(toggle),
                           gap(8.0F),
                           au::Show{visible, badge_node("promo banner", pal::AURORA_ACCENT)},
                           au::Text{au::LocalizedString{"Click button to show/hide badge above"}}};
    au::Node default_body{std::move(default_col)};

    auto source_state = std::make_shared<au::State<bool>>(true);
    auto source_btn =
        std::make_shared<au::Button>(au::ButtonProps().set_label("toggle set_condition_source State<bool>"));
    source_btn->on_click = [source_state]() -> void { source_state->set(!source_state->get()); };
    auto source_show = std::make_shared<au::Show>(true, badge_node("source-bound banner", pal::AURORA_PRIMARY));
    source_show->set_condition_source(au::ReadOnlyState<bool>{*source_state});

    auto static_show = std::make_shared<au::Show>(true, badge_node("set_condition(true)", pal::AURORA_OK));
    static_show->set_condition(true);

    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("visible: true mounts the child subtree; false unmounts it (not a hidden mounted widget)"));
    props.push_back(demo_prop_pair("set_condition(bool): true vs false",
                                   au::Show{true, badge_node("condition = true (mounted)", pal::AURORA_OK)},
                                   au::Show{false, badge_node("condition = false (unmounted)", pal::AURORA_DANGER)}));
    props.push_back(demo_prop_specimen(
        "set_condition_source(ReadOnlyState<bool>) bound to State<bool>; click toggle to unmount/remount",
        au::Row{au::Node{source_btn}, au::Node{source_show}}));
    props.push_back(demo_prop_specimen("set_condition(true) called on an existing Show keeps the child mounted",
                                       au::Node{static_show}));
    au::Node props_body = demo_group(std::move(props), 8.0F);

    // Linkage 1: Show vs Widget::set_show.
    auto show_on = std::make_shared<au::State<bool>>(true);
    auto hide_on = std::make_shared<au::State<bool>>(true);
    auto left_toggle = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle Show condition"));
    left_toggle->on_click = [show_on]() -> void { show_on->set(!show_on->get()); };
    auto right_badge = std::make_shared<BrandBadge>("set_show subtree", pal::AURORA_WARN);
    auto right_toggle = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle Widget::set_show"));
    right_toggle->on_click = [right_badge, hide_on]() -> void {
        hide_on->set(!hide_on->get());
        right_badge->set_show(hide_on->get());
    };
    // Keep a Show-conditioned copy and a set_show copy side by side.
    auto left_badge = badge_node("Show subtree", pal::AURORA_PRIMARY);
    au::Row compare_row{au::Node{std::move(left_toggle)}, au::Node{right_toggle}};
    au::Row badges_row{au::Show{*show_on, std::move(left_badge)}, au::Node{right_badge}};
    au::Node compare_stage = demo_group({demo_prop_label("left uses Show: false unmounts and remounts; right uses base "
                                                         "set_show: hidden with size 0x0 but still mounted"),
                                         au::Node{std::move(compare_row)}, au::Node{std::move(badges_row)}},
                                        6.0F);

    // Linkage 2: mutually exclusive A/B/C branches.
    auto a_on = std::make_shared<au::State<bool>>(true);
    auto b_on = std::make_shared<au::State<bool>>(false);
    auto c_on = std::make_shared<au::State<bool>>(false);
    auto active = std::make_shared<au::State<int>>(0);
    auto active_text = au::computed([active]() -> au::LocalizedString {
        const int v = active->get();
        return au::LocalizedString{std::string{"active branch = "} + (v == 0 ? "A" : (v == 1 ? "B" : "C"))};
    });
    const auto branch_btn = [a_on, b_on, c_on, active](const std::string &label,
                                                       int idx) -> std::shared_ptr<au::Button> {
        auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
        b->on_click = [a_on, b_on, c_on, active, idx]() -> void {
            a_on->set(idx == 0);
            b_on->set(idx == 1);
            c_on->set(idx == 2);
            active->set(idx);
        };
        return b;
    };
    auto btn_a = branch_btn("A", 0);
    auto btn_b = branch_btn("B", 1);
    auto btn_c = branch_btn("C", 2);
    au::Column branch_col{au::Row{au::Node{btn_a}, au::Node{btn_b}, au::Node{btn_c}},
                          au::Text{au::TextProps().set_content(active_text)},
                          au::Show{*a_on, badge_node("branch A content", pal::AURORA_PRIMARY)},
                          au::Show{*b_on, badge_node("branch B content", pal::AURORA_ACCENT)},
                          au::Show{*c_on, badge_node("branch C content", pal::AURORA_OK)}};
    branch_col.set_gap(6.0F);
    au::Node branch_stage = demo_group({demo_prop_label("mutually exclusive branches: three Show instances share "
                                                        "derived bool states; only the active branch mounts"),
                                        au::Node{std::move(branch_col)}},
                                       6.0F);

    // Linkage 3: layout space removal.
    auto show_tall_a =
        std::make_shared<au::Show>(true, demo_tile("Show(false) removed", pal::AURORA_DANGER, 200.0F, 48.0F));
    show_tall_a->set_condition(false);
    auto show_tall_b = std::make_shared<au::Show>(true, demo_tile("Show(true) mounted", pal::AURORA_OK, 200.0F, 48.0F));
    show_tall_b->set_condition(true);
    std::vector<au::Node> left_markers{au::Text{au::LocalizedString{"top marker"}}, au::Node{show_tall_a},
                                       au::Text{au::LocalizedString{"bottom marker (moves up)"}}};
    std::vector<au::Node> right_markers{au::Text{au::LocalizedString{"top marker"}}, au::Node{show_tall_b},
                                        au::Text{au::LocalizedString{"bottom marker"}}};
    au::Node left_col = demo_frame(au::Node{au::Column{std::move(left_markers)}}, 180.0F, 110.0F);
    au::Node right_col = demo_frame(au::Node{au::Column{std::move(right_markers)}}, 180.0F, 110.0F);
    au::Node layout_stage = demo_group(
        {demo_prop_label("layout space removal: false removes the block from flow so later siblings move up"),
         au::Row{demo_prop_specimen("Show(false)", std::move(left_col)),
                 demo_prop_specimen("Show(true)", std::move(right_col))}},
        6.0F);

    std::vector<au::Node> linkages{std::move(compare_stage), std::move(branch_stage), std::move(layout_stage)};
    au::Node linkages_body = demo_group(std::move(linkages), 14.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Show · Aurora Demo", 520.0F, 380.0F, "show");
}
