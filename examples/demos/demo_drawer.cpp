// Drawer / ProgressDialog / PageView demo (three sections; each widget gets its own subsection):
//   1 Default    - original PageView + modal left Drawer + Open drawer button preserved.
//   2 Properties - Drawer: side (Left/Right ctor), panel_width (120/260 ctor), permanent (set_permanent true/false),
//                  open (open_state / is_open); ProgressDialog: message (set_message), progress (set_progress
//                  -1/0.35/1.0), open (show/close), cancellable (ctor true/false); PageView: current
//                  (current()/go_to/ctor initial), show_indicator true/false, page_count (2 vs 4 pages).
//   3 Linkages   - Drawer toggle/on_toggle + overlay close via button; ProgressDialog show/progress/cancel callback
//   chain;
//                  PageView next/prev/go_to + on_page_change + current State mirror.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto make_drawer(au::DrawerSide side, float width, bool permanent, bool open) -> std::shared_ptr<au::Drawer> {
    auto d = std::make_shared<au::Drawer>(
        au::Node{au::Column{au::Text{au::LocalizedString{"Main content"}},
                            au::Text{au::LocalizedString{"Drawer host area"}}}},
        au::Node{au::Column{au::Text{au::LocalizedString{"Sidebar"}}, au::Text{au::LocalizedString{"Menu items"}}}},
        side, width);
    d->set_permanent(permanent);
    d->set_open(open);
    d->set_modifier(
        au::Modifier{}.width(280.0F).height(120.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    return d;
}

auto make_pages(int count) -> std::vector<au::Node> {
    std::vector<au::Node> pages;
    pages.reserve(count);
    for (int i = 0; i < count; ++i) {
        pages.emplace_back(au::Column{au::Text{au::LocalizedString{"Page " + std::to_string(i + 1)}},
                                      au::Text{au::LocalizedString{"page body " + std::to_string(i + 1)}}});
    }
    return pages;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original PageView + left modal Drawer preserved.
    std::vector<au::Node> pages;
    pages.emplace_back(au::Column{au::Text{"Page 1"}, au::Text{"Swipe left to flip page"}});
    pages.emplace_back(au::Column{au::Text{"Page 2"}});
    pages.emplace_back(au::Column{au::Text{"Page 3"}});
    au::PageView page_view{std::move(pages)};
    auto drawer = std::make_shared<au::Drawer>(
        au::Node{au::Column{GradientTitle{"Drawer / PageView"}, gap(8), std::move(page_view)}},
        au::Node{au::Column{au::Text{"Sidebar menu"}, au::Text{"Click overlay to close"}}}, au::DrawerSide::Left,
        200.0F);
    au::Button open_btn{au::ButtonProps().set_label("Open drawer")};
    open_btn.on_click = [drawer]() -> void { drawer->set_open(true); };
    au::Column original{std::move(open_btn), gap(8), au::Node{std::shared_ptr<au::Widget>(drawer)}};
    au::Node default_body = std::move(original);

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("Drawer.side / panel_width: ctor only; Left 120dp vs Right 260dp; is_permanent false"));
    auto d_left = make_drawer(au::DrawerSide::Left, 120.0F, false, true);
    auto d_right = make_drawer(au::DrawerSide::Right, 260.0F, false, true);
    props.emplace_back(
        au::Row{demo_prop_specimen("side=Left panel_width=120 open=true modal overlay", au::Node{d_left}),
                demo_prop_specimen("side=Right panel_width=260 open=true", au::Node{d_right})});
    props.push_back(demo_prop_label(
        "Drawer.permanent (set_permanent true vs false) and open (set_open / is_open / open_state State<bool>)"));
    auto d_perm = make_drawer(au::DrawerSide::Left, 140.0F, true, true);
    auto d_closed = make_drawer(au::DrawerSide::Left, 140.0F, false, false);
    props.emplace_back(
        au::Row{demo_prop_specimen("permanent=true: panel always visible, content yields width", au::Node{d_perm}),
                demo_prop_specimen("open=false closed modal drawer (frame only)", au::Node{d_closed})});

    props.push_back(
        demo_prop_label("ProgressDialog.message (set_message) / progress (set_progress -1 indeterminate, 0.35, 1.0) / "
                        "open (show/close) / cancellable ctor"));
    auto pd_indet = std::make_shared<au::ProgressDialog>("Downloading...", true);
    pd_indet->set_progress(-1.0F);
    pd_indet->show();
    pd_indet->set_modifier(au::Modifier{}.width(240.0F).height(120.0F));
    auto pd_mid = std::make_shared<au::ProgressDialog>("Installing packages", true);
    pd_mid->set_message("Installing packages: 35%");
    pd_mid->set_progress(0.35F);
    pd_mid->show();
    pd_mid->set_modifier(au::Modifier{}.width(240.0F).height(120.0F));
    auto pd_done = std::make_shared<au::ProgressDialog>("Done", true);
    pd_done->set_progress(1.0F);
    pd_done->show();
    pd_done->set_modifier(au::Modifier{}.width(240.0F).height(120.0F));
    auto pd_closed = std::make_shared<au::ProgressDialog>("Closed dialog (is_open=false)", true);
    pd_closed->close();
    pd_closed->set_modifier(au::Modifier{}.width(240.0F).height(120.0F));
    props.emplace_back(au::Row{demo_prop_specimen("progress=-1 indeterminate; open=true", au::Node{pd_indet}),
                               demo_prop_specimen("message updated + progress=0.35", au::Node{pd_mid})});
    props.emplace_back(au::Row{demo_prop_specimen("progress=1.0 completed", au::Node{pd_done}),
                               demo_prop_specimen("open=false via close() (no overlay)", au::Node{pd_closed})});

    props.push_back(
        demo_prop_label("PageView.current (ctor initial / go_to / current() State<int>) / show_indicator true vs false "
                        "/ page_count 2 vs 4"));
    auto pv_init = std::make_shared<au::PageView>(make_pages(4), 2);
    pv_init->set_show_indicator(true);
    pv_init->set_modifier(
        au::Modifier{}.width(240.0F).height(90.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    auto pv_noind = std::make_shared<au::PageView>(make_pages(2), 0);
    pv_noind->set_show_indicator(false);
    pv_noind->set_modifier(
        au::Modifier{}.width(240.0F).height(90.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    props.emplace_back(au::Row{demo_prop_specimen("4 pages initial=2 show_indicator=true", au::Node{pv_init}),
                               demo_prop_specimen("2 pages initial=0 show_indicator=false", au::Node{pv_noind})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages: Drawer toggle + on_toggle.
    auto live_drawer = make_drawer(au::DrawerSide::Left, 180.0F, false, false);
    auto drawer_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"drawer open=false"});
    live_drawer->set_on_toggle([drawer_label](bool open) -> void {
        drawer_label->set(au::LocalizedString{std::string{"on_toggle open="} + (open ? "true" : "false")});
    });
    auto d_open = std::make_shared<au::Button>(au::ButtonProps().set_label("set_open(true)"));
    d_open->on_click = [live_drawer]() -> void { live_drawer->set_open(true); };
    auto d_close = std::make_shared<au::Button>(au::ButtonProps().set_label("set_open(false)"));
    d_close->on_click = [live_drawer]() -> void { live_drawer->set_open(false); };
    auto d_toggle = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle()"));
    d_toggle->on_click = [live_drawer]() -> void { live_drawer->toggle(); };
    au::Node drawer_stage =
        demo_group({demo_prop_label("Drawer: buttons drive set_open/toggle; on_toggle callback updates status; "
                                    "clicking outside panel also closes and fires on_toggle"),
                    au::Row{au::Node{d_open}, au::Node{d_close}, au::Node{d_toggle}},
                    au::Text{au::TextProps().set_content(*drawer_label)}, au::Node{live_drawer}},
                   5.0F);

    // ProgressDialog interactive progress + cancel chain.
    auto live_pd = std::make_shared<au::ProgressDialog>("Processing task", true);
    auto pd_label =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"open=false progress=-1 cancelled=0"});
    auto cancelled = std::make_shared<int>(0);
    auto refresh_pd = [live_pd, pd_label, cancelled]() -> void {
        pd_label->set(au::LocalizedString{"open=" + std::string{live_pd->is_open() ? "true" : "false"} +
                                          " progress=" + std::to_string(live_pd->progress()) +
                                          " cancelled=" + std::to_string(*cancelled)});
    };
    live_pd->set_on_cancel([refresh_pd, cancelled]() -> void {
        ++(*cancelled);
        refresh_pd();
    });
    live_pd->set_modifier(au::Modifier{}.width(280.0F).height(130.0F));
    auto pd_show = std::make_shared<au::Button>(au::ButtonProps().set_label("show()"));
    pd_show->on_click = [live_pd, refresh_pd]() -> void {
        live_pd->show();
        refresh_pd();
    };
    auto pd_step = std::make_shared<au::Button>(au::ButtonProps().set_label("set_progress(+0.25)"));
    pd_step->on_click = [live_pd, refresh_pd]() -> void {
        const float next =
            live_pd->progress() < 0.0F ? 0.25F : (live_pd->progress() >= 1.0F ? 0.0F : live_pd->progress() + 0.25F);
        live_pd->set_message("Processing task: " + std::to_string(static_cast<int>(next * 100.0F)) + "%");
        live_pd->set_progress(next);
        refresh_pd();
    };
    auto pd_cancel = std::make_shared<au::Button>(au::ButtonProps().set_label("cancel()"));
    pd_cancel->on_click = [live_pd, refresh_pd]() -> void {
        live_pd->cancel();
        refresh_pd();
    };
    auto pd_close = std::make_shared<au::Button>(au::ButtonProps().set_label("close()"));
    pd_close->on_click = [live_pd, refresh_pd]() -> void {
        live_pd->close();
        refresh_pd();
    };
    au::Node pd_stage =
        demo_group({demo_prop_label("ProgressDialog: show + set_progress updates message and bar; cancel() closes and "
                                    "runs on_cancel; close() closes without callback"),
                    au::Row{au::Node{pd_show}, au::Node{pd_step}, au::Node{pd_cancel}, au::Node{pd_close}},
                    au::Text{au::TextProps().set_content(*pd_label)}, au::Node{live_pd}},
                   5.0F);

    // PageView interactive next/prev/go_to + on_page_change.
    auto live_pv = std::make_shared<au::PageView>(make_pages(4), 0);
    auto pv_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"page=0 / 4"});
    live_pv->set_on_page_change([live_pv, pv_label](int page) -> void {
        pv_label->set(au::LocalizedString{"page=" + std::to_string(page) + " / " +
                                          std::to_string(live_pv->page_count()) + " (on_page_change)"});
    });
    live_pv->set_show_indicator(true);
    live_pv->set_modifier(
        au::Modifier{}.width(280.0F).height(110.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    auto pv_next = std::make_shared<au::Button>(au::ButtonProps().set_label("next()"));
    pv_next->on_click = [live_pv]() -> void { live_pv->next(); };
    auto pv_prev = std::make_shared<au::Button>(au::ButtonProps().set_label("prev()"));
    pv_prev->on_click = [live_pv]() -> void { live_pv->prev(); };
    auto pv_goto = std::make_shared<au::Button>(au::ButtonProps().set_label("go_to(3)"));
    pv_goto->on_click = [live_pv]() -> void { live_pv->go_to(3); };
    au::Node pv_stage =
        demo_group({demo_prop_label("PageView: next/prev/go_to update current and fire on_page_change; dragging "
                                    "horizontally past 1/4 width flips page; indicator dots follow"),
                    au::Row{au::Node{pv_next}, au::Node{pv_prev}, au::Node{pv_goto}},
                    au::Text{au::TextProps().set_content(*pv_label)}, au::Node{live_pv}},
                   5.0F);

    au::Node linkages_body = demo_group({std::move(drawer_stage), std::move(pd_stage), std::move(pv_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Drawer · Aurora Demo", 560.0F, 420.0F, "drawer");
}
