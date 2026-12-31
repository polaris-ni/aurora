// Scroll widget demo (three sections):
//   1 Default    - protected E2E scene aurora::demo_scenes::build_scroll() wrapped unchanged (520x420).
//   2 Properties - all 7 ScrollProps keys: step, overscan, restore_key, snap_extent, snap_paging,
//                  snap_alignment (3), offset (set_offset / scroll_to / offset_y / offset_signal).
//   3 Linkages   - programmatic offset readout with clamping, snap paging x alignment, restore_key remount.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"
#include "scenes/scene_scroll.h"

namespace {

auto build_scroll(au::ScrollProps props, float w, float h, int lines_n = 20) -> std::shared_ptr<au::Scroll> {
    std::vector<au::Node> lines;
    lines.reserve(lines_n);
    for (int i = 0; i < lines_n; ++i) {
        lines.emplace_back(au::Text{au::LocalizedString{"row " + std::to_string(i)}});
    }
    auto s = std::make_shared<au::Scroll>(au::Node{au::Column{std::move(lines)}}, std::move(props));
    s->set_modifier(au::Modifier{}.size(w, h).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return s;
}

auto as_node(const std::shared_ptr<au::Scroll> &s) -> au::Node { return au::Node{std::shared_ptr<au::Widget>{s}}; }

auto scroll_specimen(const std::string &label, au::ScrollProps props, float h = 88.0F) -> au::Node {
    return demo_prop_specimen(label, as_node(build_scroll(std::move(props), 220.0F, h)));
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    au::Node default_body = aurora::demo_scenes::build_scroll();

    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("Scroll(Node, ScrollProps): all viewports below have fixed height and visible border"));
    props.emplace_back(au::Row{scroll_specimen("step = 20", au::ScrollProps().set_step(20.0F)),
                               scroll_specimen("step = 120", au::ScrollProps().set_step(120.0F))});
    props.emplace_back(au::Row{scroll_specimen("overscan = 0", au::ScrollProps().set_overscan(0.0F)),
                               scroll_specimen("overscan = 200", au::ScrollProps().set_overscan(200.0F))});
    props.emplace_back(
        au::Row{scroll_specimen("restore_key = empty", au::ScrollProps().set_restore_key("")),
                scroll_specimen("restore_key = \"main-scroll\"", au::ScrollProps().set_restore_key("main-scroll"))});
    props.push_back(demo_group(
        {demo_prop_label("snap_extent / snap_paging / snap_alignment (Start, Center, End)"),
         au::Row{scroll_specimen("snap_extent = 80, paging = false",
                                 au::ScrollProps().set_snap_extent(80.0F).set_snap_paging(false)),
                 scroll_specimen(
                     "snap_paging = true, Start",
                     au::ScrollProps().set_snap_paging(true).set_snap_alignment(au::ScrollSnapAlignment::Start))},
         au::Row{scroll_specimen("snap_alignment = Center", au::ScrollProps().set_snap_paging(true).set_snap_alignment(
                                                                au::ScrollSnapAlignment::Center)),
                 scroll_specimen("snap_alignment = End", au::ScrollProps().set_snap_paging(true).set_snap_alignment(
                                                             au::ScrollSnapAlignment::End))}},
        8.0F));
    auto offset_scroll = build_scroll(au::ScrollProps(), 220.0F, 96.0F, 24);
    (void)offset_scroll->set_offset(80.0F);
    props.push_back(
        demo_prop_specimen("offset: set_offset(80.0F) initial scroll offset; scroll_to(offset, animate); offset_y() / "
                           "offset_signal() read back",
                           as_node(offset_scroll)));
    au::Node props_body = demo_group(std::move(props), 8.0F);

    // Linkage 1: programmatic offset readout with clamping.
    auto live = build_scroll(au::ScrollProps(), 240.0F, 120.0F, 30);
    auto readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"offset_y() = 0.0"});
    auto refresh = [live, readout]() -> void {
        readout->set(au::LocalizedString{"offset_y() = " + std::to_string(live->offset_y()) +
                                         " (clamped to [0, content height - viewport height])"});
    };
    auto jump_mid = std::make_shared<au::Button>(au::ButtonProps().set_label("set_offset(160)"));
    jump_mid->on_click = [live, refresh]() -> void {
        (void)live->set_offset(160.0F);
        refresh();
    };
    auto jump_big = std::make_shared<au::Button>(au::ButtonProps().set_label("set_offset(5000) clamped"));
    jump_big->on_click = [live, refresh]() -> void {
        (void)live->set_offset(5000.0F);
        refresh();
    };
    auto back_top = std::make_shared<au::Button>(au::ButtonProps().set_label("scroll_to(0, animate=false)"));
    back_top->on_click = [live, refresh]() -> void {
        (void)live->scroll_to(0.0F, false);
        refresh();
    };

    std::vector<au::Node> linkages;
    linkages.push_back(demo_group({demo_prop_label("controlled offset: 30 rows in 120dp viewport; external buttons "
                                                   "call set_offset / scroll_to, offset_y() readout"),
                                   au::Row{au::Node{jump_mid}, au::Node{jump_big}, au::Node{back_top}},
                                   au::Text{au::TextProps().set_content(*readout)}, as_node(live)},
                                  8.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("snap paging x snap_alignment: paging true with Start / Center / End references; paging false "
                         "with extent 80"),
         au::Row{demo_prop_specimen("paging true Start",
                                    au::Node{build_scroll(au::ScrollProps().set_snap_paging(true).set_snap_alignment(
                                                              au::ScrollSnapAlignment::Start),
                                                          190.0F, 96.0F)}),
                 demo_prop_specimen("paging true Center",
                                    au::Node{build_scroll(au::ScrollProps().set_snap_paging(true).set_snap_alignment(
                                                              au::ScrollSnapAlignment::Center),
                                                          190.0F, 96.0F)})},
         au::Row{
             demo_prop_specimen("paging true End",
                                au::Node{build_scroll(au::ScrollProps().set_snap_paging(true).set_snap_alignment(
                                                          au::ScrollSnapAlignment::End),
                                                      190.0F, 96.0F)}),
             demo_prop_specimen("paging false extent 80",
                                au::Node{build_scroll(au::ScrollProps().set_snap_paging(false).set_snap_extent(80.0F),
                                                      190.0F, 96.0F)})}},
        8.0F));

    auto remount_on = std::make_shared<au::State<bool>>(true);
    auto remount_btn =
        std::make_shared<au::Button>(au::ButtonProps().set_label("destroy and remount Scroll(restore_key)"));
    remount_btn->on_click = [remount_on]() -> void { remount_on->set(!remount_on->get()); };
    auto restored = build_scroll(au::ScrollProps().set_restore_key("main-scroll"), 220.0F, 96.0F, 24);
    linkages.push_back(demo_group(
        {demo_prop_label(
             "restore_key session restore: scroll, toggle remount, same key restores offset via ScrollStorage"),
         au::Node{remount_btn}, au::Show{*remount_on, as_node(restored)},
         demo_prop_label("See demo_scroll_storage.cpp for explicit write/read/clear and Preferences persistence")},
        8.0F));
    au::Node linkages_body = demo_group(std::move(linkages), 14.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Scroll · Aurora Demo", 520.0F, 420.0F, "scroll");
}
