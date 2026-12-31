// LazyList widget demo (three sections):
//   1 Default    - original 10000-row virtual list, title, instruction line and click log preserved
//                  (TC-WIDGET-001 / 007 / 008).
//   2 Properties - all 8 keys: count (set_count / ctor 20 vs 500), item_extent (ctor only 36 vs 72),
//                  scroll_offset (set_scroll_offset / scroll_to / scroll_to_item), cache_extent (set_cache_extent),
//                  restore_key (set_restore_key), snap_extent / snap_paging / snap_alignment via set_snap(ScrollSnap).
//   3 Linkages   - scroll_to_item index consistency + click readout, item_extent matching content height,
//                  dynamic count growth + invalidate_items + scroll_to_end.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto make_lazy(int count, float extent, float h, const std::string &prefix = "item #")
    -> std::shared_ptr<au::LazyList> {
    auto list = std::make_shared<au::LazyList>(
        count,
        // NOLINTNEXTLINE(bugprone-exception-escape)
        [prefix](int i) -> au::Node {
            au::Text item{prefix + std::to_string(i)};
            item.set_modifier(au::Modifier{}.padding(6.0F));
            return au::Node{std::move(item)};
        },
        extent);
    list->set_modifier(au::Modifier{}.size(220.0F, h).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return list;
}

auto as_node(const std::shared_ptr<au::LazyList> &l) -> au::Node { return au::Node{std::shared_ptr<au::Widget>{l}}; }

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original 10000-row LazyList preserved.
    auto list = au::LazyList{
        10000,
        [](int i) -> au::Node {
            au::Text item{"Row " + std::to_string(i) + " · virtualized list"};
            item.set_modifier(au::Modifier{}.padding(8.0F).clickable(
                [i]() -> void { AURORA_LOG_INFO("demo", "[lazy_list] clicked row " + std::to_string(i) + ""); }));
            return au::Node{std::move(item)};
        },
        32.0F,
    };
    au::Node default_body = au::Column{
        GradientTitle{"LazyList virtual scrolling (10000 rows)"},
        gap(8),
        au::Text{"Wheel scroll: only instantiate visible area + buffer; click item to log"},
        gap(8),
        std::move(list),
    };

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("count: ctor/list set_count(int): 20 rows vs 500 rows"));
    props.emplace_back(au::Row{demo_prop_specimen("count = 20", as_node(make_lazy(20, 32.0F, 84.0F))),
                               demo_prop_specimen("count = 500", as_node(make_lazy(500, 32.0F, 84.0F)))});
    props.push_back(
        demo_prop_label("item_extent: ctor third parameter only (no set_item_extent): compact 36dp vs loose 72dp"));
    props.emplace_back(au::Row{demo_prop_specimen("item_extent = 36 (ctor)", as_node(make_lazy(20, 36.0F, 84.0F))),
                               demo_prop_specimen("item_extent = 72 (ctor)", as_node(make_lazy(20, 72.0F, 84.0F)))});
    props.push_back(demo_prop_label(
        "scroll_offset: set_scroll_offset / scroll_to(offset, animate) / scroll_to_item(index, animate)"));
    auto off1 = make_lazy(100, 30.0F, 76.0F);
    off1->set_scroll_offset(120.0F);
    auto off2 = make_lazy(100, 30.0F, 76.0F);
    off2->scroll_to_item(12, false);
    props.emplace_back(au::Row{demo_prop_specimen("set_scroll_offset(120)", as_node(off1)),
                               demo_prop_specimen("scroll_to_item(12, false)", as_node(off2))});
    auto cache_list = make_lazy(100, 30.0F, 76.0F);
    cache_list->set_cache_extent(0.0F);
    auto cache_big = make_lazy(100, 30.0F, 76.0F);
    cache_big->set_cache_extent(200.0F);
    props.push_back(demo_prop_label("cache_extent: set_cache_extent(0) vs 200dp off-screen build buffer"));
    props.emplace_back(au::Row{demo_prop_specimen("cache_extent = 0", as_node(cache_list)),
                               demo_prop_specimen("cache_extent = 200", as_node(cache_big))});
    auto rk1 = make_lazy(40, 30.0F, 72.0F);
    rk1->set_restore_key("");
    auto rk2 = make_lazy(40, 30.0F, 72.0F);
    rk2->set_restore_key("lazy-main");
    props.push_back(demo_prop_label("restore_key: empty vs \"lazy-main\" (ScrollStorage position restore key)"));
    props.emplace_back(au::Row{demo_prop_specimen("restore_key empty", as_node(rk1)),
                               demo_prop_specimen("restore_key \"lazy-main\"", as_node(rk2))});
    auto snap_start = make_lazy(40, 40.0F, 76.0F);
    snap_start->set_snap(au::ScrollSnap{.paging = true, .extent = 0.0F, .alignment = au::ScrollSnapAlignment::Start});
    auto snap_center = make_lazy(40, 40.0F, 76.0F);
    snap_center->set_snap(au::ScrollSnap{.paging = true, .extent = 0.0F, .alignment = au::ScrollSnapAlignment::Center});
    auto snap_end = make_lazy(40, 40.0F, 76.0F);
    snap_end->set_snap(au::ScrollSnap{.paging = true, .extent = 0.0F, .alignment = au::ScrollSnapAlignment::End});
    auto snap_extent = make_lazy(40, 40.0F, 76.0F);
    snap_extent->set_snap(
        au::ScrollSnap{.paging = false, .extent = 80.0F, .alignment = au::ScrollSnapAlignment::Start});
    props.push_back(
        demo_prop_label("snap_extent / snap_paging / snap_alignment: all through set_snap(ScrollSnap{...})"));
    props.emplace_back(au::Row{demo_prop_specimen("paging=true Start", as_node(snap_start)),
                               demo_prop_specimen("paging=true Center", as_node(snap_center))});
    props.emplace_back(au::Row{demo_prop_specimen("paging=true End", as_node(snap_end)),
                               demo_prop_specimen("paging=false extent=80", as_node(snap_extent))});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    auto selected = std::make_shared<au::State<int>>(-1);
    auto status =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"clicked row: none | target index: 0"});
    auto target = std::make_shared<au::State<int>>(0);
    auto jump_list = std::make_shared<au::LazyList>(
        1000,
        [selected, status, target](int i) -> au::Node {
            au::Text item{"item #" + std::to_string(i)};
            item.set_modifier(au::Modifier{}.padding(6.0F).clickable([selected, status, target, i]() -> void {
                selected->set(i);
                status->set(au::LocalizedString{"clicked row: " + std::to_string(i) +
                                                " | last target index: " + std::to_string(target->get())});
            }));
            return au::Node{std::move(item)};
        },
        30.0F);
    jump_list->set_modifier(
        au::Modifier{}.size(260.0F, 110.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    auto go = [jump_list, target, status](int idx) -> void {
        target->set(idx);
        jump_list->scroll_to_item(idx, false);
        status->set(au::LocalizedString{"jumped via scroll_to_item(" + std::to_string(idx) +
                                        ", false); click a visible row to verify index"});
    };
    auto b1 = std::make_shared<au::Button>(au::ButtonProps().set_label("scroll_to_item(42)"));
    b1->on_click = [go]() -> void { go(42); };
    auto b2 = std::make_shared<au::Button>(au::ButtonProps().set_label("scroll_to_item(250)"));
    b2->on_click = [go]() -> void { go(250); };
    auto b3 = std::make_shared<au::Button>(au::ButtonProps().set_label("scroll_to(0, false)"));
    b3->on_click = [jump_list, target, status]() -> void {
        target->set(0);
        (void)jump_list->scroll_to(0.0F, false);
        status->set(au::LocalizedString{"scroll_to(0, false)"});
    };
    auto item_stage = demo_group({demo_prop_label("virtualized index consistency: scroll_to_item jumps, clicking a "
                                                  "recycled visible row reports the same data index"),
                                  au::Row{au::Node{b1}, au::Node{b2}, au::Node{b3}},
                                  au::Text{au::TextProps().set_content(*status)}, as_node(jump_list)},
                                 5.0F);

    // item_extent matching content height: 40 single-line vs 88 two-line card.
    auto single = std::make_shared<au::LazyList>(
        20,
        [](int i) -> au::Node {
            au::Text t{"single line item #" + std::to_string(i)};
            t.set_modifier(au::Modifier{}.padding(8.0F));
            return au::Node{std::move(t)};
        },
        40.0F);
    single->set_modifier(
        au::Modifier{}.size(220.0F, 94.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    auto double_row = std::make_shared<au::LazyList>(
        20,
        [](int i) -> au::Node {
            au::Column c{au::Text{au::TextProps()
                                      .set_content(au::LocalizedString{"title #" + std::to_string(i)})
                                      .set_font_weight(au::FontWeight::Bold)},
                         au::Text{au::TextProps()
                                      .set_content(au::LocalizedString{"subtitle detail line"})
                                      .set_color(pal::AURORA_MUTED)}};
            c.set_modifier(au::Modifier{}.padding(8.0F));
            return au::Node{std::move(c)};
        },
        88.0F);
    double_row->set_modifier(
        au::Modifier{}.size(220.0F, 94.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    au::Node extent_stage = demo_group(
        {demo_prop_label(
             "item_extent must match row content: 40dp single-line label vs 88dp two-line title + subtitle card"),
         au::Row{demo_prop_specimen("extent 40 single line", as_node(single)),
                 demo_prop_specimen("extent 88 two lines", as_node(double_row))}},
        5.0F);

    // dynamic count growth.
    auto grow_list = std::make_shared<au::LazyList>(
        50,
        [](int i) -> au::Node {
            au::Text t{"grow item #" + std::to_string(i)};
            t.set_modifier(au::Modifier{}.padding(5.0F));
            return au::Node{std::move(t)};
        },
        30.0F);
    grow_list->set_modifier(
        au::Modifier{}.size(240.0F, 90.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    auto count_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"count = 50 | offset = 0"});
    grow_list->set_on_scroll_changed([count_label, grow_list](float off) -> void {
        count_label->set(au::LocalizedString{"count = " + std::to_string(grow_list->count()) +
                                             " | offset = " + std::to_string(off)});
    });
    auto grow_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("set_count(200) + invalidate_items()"));
    grow_btn->on_click = [grow_list, count_label]() -> void {
        grow_list->set_count(200);
        grow_list->invalidate_items();
        count_label->set(au::LocalizedString{"count = " + std::to_string(grow_list->count()) + " | items invalidated"});
    };
    auto end_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("scroll_to_end(false)"));
    end_btn->on_click = [grow_list, count_label]() -> void {
        grow_list->scroll_to_end(false);
        count_label->set(au::LocalizedString{"count = " + std::to_string(grow_list->count()) + " | scrolled to end"});
    };
    au::Node growth_stage =
        demo_group({demo_prop_label("dynamic growth: set_count(int) grows 50 -> 200, invalidate_items() refreshes, "
                                    "scroll_to_end jumps to new tail"),
                    au::Row{au::Node{grow_btn}, au::Node{end_btn}}, au::Text{au::TextProps().set_content(*count_label)},
                    as_node(grow_list)},
                   5.0F);

    au::Node linkages_body =
        demo_group({std::move(item_stage), std::move(extent_stage), std::move(growth_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "LazyList · Aurora Demo", 480.0F, 480.0F, "lazy_list");
}
