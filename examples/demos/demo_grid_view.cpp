// GridView widget demo (three sections):
//   1 Default    - 12-cell 2-column grid inside fixed viewport.
//   2 Properties - count/columns/cell_extent via ctor, scroll_offset, cache_extent,
//                  restore_key, set_snap(extent/paging/alignment).
//   3 Linkages   - scroll-to index with offset_signal, density matrix, snap configs.
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    const auto cell_builder = [](int index) -> au::Node {
        const bool accent = (index % 5) == 0;
        au::Column cell{au::Text{"#" + std::to_string(index)}};
        cell.set_modifier(
            au::Modifier{}.padding(6.0F).background(accent ? au::Color{224, 231, 250} : au::Color{241, 245, 249}));
        return au::Node{std::move(cell)};
    };
    const auto viewport = [](au::GridView grid, float w, float h) -> au::Node {
        au::Column box{std::move(grid)};
        box.set_modifier(au::Modifier{}.width(w).height(h));
        return au::Node{std::move(box)};
    };

    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"GridView widget"},
        gap(12),
        viewport(au::GridView{12, 2, cell_builder, 72.0F}, 320.0F, 180.0F),
        demo_prop_label("default sample: count=12, columns=2, cell_extent=72"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(demo_prop_specimen("count via ctor: 0 | 6 | 24 (getter count() read-only)",
                                       au::Row{viewport(au::GridView{0, 2, cell_builder, 64.0F}, 150.0F, 130.0F),
                                               viewport(au::GridView{6, 2, cell_builder, 64.0F}, 150.0F, 130.0F),
                                               viewport(au::GridView{24, 2, cell_builder, 64.0F}, 150.0F, 130.0F)}));

    props.push_back(demo_prop_specimen("columns via ctor: 2 | 3 | 4",
                                       au::Row{viewport(au::GridView{9, 2, cell_builder, 56.0F}, 170.0F, 140.0F),
                                               viewport(au::GridView{9, 3, cell_builder, 56.0F}, 170.0F, 140.0F),
                                               viewport(au::GridView{9, 4, cell_builder, 56.0F}, 170.0F, 140.0F)}));

    props.push_back(demo_prop_specimen("cell_extent via ctor: 80 | 120",
                                       au::Row{viewport(au::GridView{8, 2, cell_builder, 80.0F}, 200.0F, 170.0F),
                                               viewport(au::GridView{8, 2, cell_builder, 120.0F}, 200.0F, 170.0F)}));

    au::GridView scrolled{40, 2, cell_builder, 72.0F};
    scrolled.set_scroll_offset(180.0F);
    props.push_back(demo_prop_specimen("scroll_offset via set_scroll_offset(180): 0 | 180",
                                       au::Row{viewport(au::GridView{40, 2, cell_builder, 72.0F}, 200.0F, 160.0F),
                                               viewport(std::move(scrolled), 200.0F, 160.0F)}));

    au::GridView cached{40, 2, cell_builder, 72.0F};
    cached.set_cache_extent(0.0F);
    au::GridView cached_more{40, 2, cell_builder, 72.0F};
    cached_more.set_cache_extent(240.0F);
    props.push_back(demo_prop_specimen(
        "cache_extent via set_cache_extent: 0 | 240",
        au::Row{viewport(std::move(cached), 180.0F, 140.0F), viewport(std::move(cached_more), 180.0F, 140.0F)}));

    au::GridView keyed{20, 2, cell_builder, 64.0F};
    keyed.set_restore_key("grid_view_demo");
    props.push_back(demo_prop_specimen("restore_key via set_restore_key(\"grid_view_demo\")",
                                       viewport(std::move(keyed), 220.0F, 140.0F)));

    au::GridView snap_ext{30, 2, cell_builder, 72.0F};
    snap_ext.set_snap(au::ScrollSnap{.paging = false, .extent = 72.0F, .alignment = au::ScrollSnapAlignment::Start});
    au::GridView snap_paging{30, 2, cell_builder, 72.0F};
    snap_paging.set_snap(au::ScrollSnap::page(au::ScrollSnapAlignment::Start));
    props.push_back(demo_prop_specimen(
        "snap_extent=72 / snap_paging=true via set_snap(ScrollSnap)",
        au::Row{demo_prop_specimen("extent=72", viewport(std::move(snap_ext), 200.0F, 140.0F)),
                demo_prop_specimen("paging=true", viewport(std::move(snap_paging), 200.0F, 140.0F))}));

    const auto aligned_grid = [&cell_builder, &viewport](au::ScrollSnapAlignment alignment) -> au::Node {
        au::GridView g{30, 2, cell_builder, 72.0F};
        g.set_snap(au::ScrollSnap{.paging = false, .extent = 72.0F, .alignment = alignment});
        return viewport(std::move(g), 170.0F, 120.0F);
    };
    props.push_back(
        demo_prop_specimen("snap_alignment via set_snap: Start | Center | End",
                           au::Row{demo_prop_specimen("Start", aligned_grid(au::ScrollSnapAlignment::Start)),
                                   demo_prop_specimen("Center", aligned_grid(au::ScrollSnapAlignment::Center)),
                                   demo_prop_specimen("End", aligned_grid(au::ScrollSnapAlignment::End))}));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: 200 cells, jump near item 50, live offset_signal readout.
    auto grid = std::make_shared<au::GridView>(200, 2, cell_builder, 72.0F);
    auto offset_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"offset = 0.0"});
    au::Subscription offset_sub = grid->offset_signal().subscribe([offset_text](float offset) -> void {
        offset_text->set(au::LocalizedString{"offset = " + std::to_string(offset) + " | live offset_signal()"});
    });
    auto jump = std::make_shared<au::Button>(au::ButtonProps().set_label("scroll to row 25 (~item 50)"));
    jump->on_click = [widget = grid.get()]() -> void { widget->scroll_to(25.0F * 72.0F, false); };
    auto top_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("scroll to top"));
    top_btn->on_click = [widget = grid.get()]() -> void { widget->scroll_to(0.0F, false); };
    au::Column grid_box{au::Node{grid}};
    grid_box.set_modifier(au::Modifier{}.width(340.0F).height(220.0F));
    linkages.push_back(
        demo_group({demo_prop_label("200-cell album grid x scroll_to(row 25) x live offset_signal() readout"),
                    au::Node{std::move(grid_box)}, au::Row{au::Node{jump}, au::Node{top_btn}},
                    au::Text{au::TextProps().set_content(*offset_text)}},
                   8.0F));

    // Linkage 2: columns / cell_extent density matrix.
    linkages.push_back(demo_group(
        {demo_prop_label("density matrix: 2 columns @ cell_extent=88 vs 4 columns @ cell_extent=48"),
         au::Row{demo_prop_specimen("2x88", viewport(au::GridView{24, 2, cell_builder, 88.0F}, 220.0F, 200.0F)),
                 demo_prop_specimen("4x48", viewport(au::GridView{24, 4, cell_builder, 48.0F}, 220.0F, 200.0F))}},
        8.0F));

    // Linkage 3: snap variants with step buttons.
    auto snap_start = std::make_shared<au::GridView>(30, 2, cell_builder, 72.0F);
    snap_start->set_snap(au::ScrollSnap::page(au::ScrollSnapAlignment::Start));
    auto snap_center = std::make_shared<au::GridView>(30, 2, cell_builder, 72.0F);
    snap_center->set_snap(
        au::ScrollSnap{.paging = false, .extent = 72.0F, .alignment = au::ScrollSnapAlignment::Center});
    auto snap_end = std::make_shared<au::GridView>(30, 2, cell_builder, 72.0F);
    snap_end->set_snap(au::ScrollSnap{.paging = false, .extent = 72.0F, .alignment = au::ScrollSnapAlignment::End});
    auto step_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("scroll all +144"));
    step_btn->on_click = [a = snap_start.get(), b = snap_center.get(), c = snap_end.get()]() -> void {
        a->scroll_to(a->scroll_offset() + 144.0F, false);
        b->scroll_to(b->scroll_offset() + 144.0F, false);
        c->scroll_to(c->scroll_offset() + 144.0F, false);
    };
    au::Column start_box{au::Node{snap_start}};
    start_box.set_modifier(au::Modifier{}.width(160.0F).height(140.0F));
    au::Column center_box{au::Node{snap_center}};
    center_box.set_modifier(au::Modifier{}.width(160.0F).height(140.0F));
    au::Column end_box{au::Node{snap_end}};
    end_box.set_modifier(au::Modifier{}.width(160.0F).height(140.0F));
    linkages.push_back(demo_group({demo_prop_label("snap modes: page (Start) | extent=72 Center | extent=72 End"),
                                   au::Row{demo_prop_specimen("page", au::Node{std::move(start_box)}),
                                           demo_prop_specimen("Center", au::Node{std::move(center_box)}),
                                           demo_prop_specimen("End", au::Node{std::move(end_box)})},
                                   au::Node{step_btn}},
                                  8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);
    offset_sub.reset();
    grid.reset();
    jump.reset();
    top_btn.reset();
    snap_start.reset();
    snap_center.reset();
    snap_end.reset();
    step_btn.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "GridView · Aurora Demo", 660.0F, 520.0F, "grid_view");
}
