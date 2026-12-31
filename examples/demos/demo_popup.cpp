// Popup / OverlayHost demo (three sections):
//   1 Default    - original Popup + Open Popup button preserved.
//   2 Properties - Popup content via set_content; dismiss_on_outside_click true vs false (buttons open each);
//                  open_at global point vs is_open/close; status readback; OverlayHost
//                  overlay_count/add_overlay/remove_overlay basics.
//   3 Linkages   - open_at global point + open_anchored relative to button for all 4 PopupAnchor edges + offset;
//                  dismiss true/false behavior; on_close callback status; OverlayHost dynamic add/remove overlays.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto popup_body(const std::string &title) -> au::Node {
    return au::Node{au::Column{au::Text{au::LocalizedString{title}},
                               au::Text{au::LocalizedString{"Click outside / Esc to close"}}}};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original popup preserved.
    auto popup = std::make_shared<au::Popup>(au::Node{au::Column{
        au::Text{"Popup content"},
        au::Text{"Click outside to close"},
    }});
    au::Button open_btn{au::ButtonProps().set_label("Open Popup")};
    open_btn.on_click = [popup]() -> void { popup->open_at(au::Point{.x = 140.0F, .y = 120.0F}); };
    au::Column original{GradientTitle{"Popup / Overlay widget"}, gap(12), std::move(open_btn),
                        au::Node{std::shared_ptr<au::Widget>(popup)}};
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    auto p_dismiss = std::make_shared<au::Popup>(popup_body("dismiss_on_outside_click = true (default)"));
    auto p_sticky = std::make_shared<au::Popup>(popup_body("dismiss_on_outside_click = false"));
    p_sticky->set_dismiss_on_outside_click(false);
    auto p_content = std::make_shared<au::Popup>();
    p_content->set_content(popup_body("content set via set_content(Node)"));
    auto b_dismiss = std::make_shared<au::Button>(au::ButtonProps().set_label("open dismiss=true"));
    b_dismiss->on_click = [p_dismiss]() -> void { p_dismiss->open_at(au::Point{.x = 90.0F, .y = 100.0F}); };
    auto b_sticky = std::make_shared<au::Button>(au::ButtonProps().set_label("open dismiss=false"));
    b_sticky->on_click = [p_sticky]() -> void { p_sticky->open_at(au::Point{.x = 90.0F, .y = 130.0F}); };
    auto b_content = std::make_shared<au::Button>(au::ButtonProps().set_label("open via set_content"));
    b_content->on_click = [p_content]() -> void { p_content->open_at(au::Point{.x = 90.0F, .y = 160.0F}); };
    au::Node props_body = demo_group(
        {demo_prop_label("Popup has no visual body when closed; buttons open each sample at a global point via "
                         "open_at(Point). Popup itself is non-modal and occupies zero layout space."),
         demo_prop_label("dismiss_on_outside_click=true closes on outside click; =false stays open until close()/Esc"),
         au::Row{au::Node{b_dismiss}, au::Node{b_sticky}, au::Node{b_content}},
         au::Text{au::TextProps().set_content(
             au::LocalizedString{"dismiss_getter(true sample) = true; (false sample) = false"})},
         demo_prop_label(
             "is_open()/close(): default closed; button state readback lives in the interactive stage below"),
         au::Row{au::Node{p_dismiss}, au::Node{p_sticky}, au::Node{p_content}}},
        6.0F);

    // 3 Linkages: open_at / open_anchored edges / dismiss / on_close / OverlayHost.
    auto status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"status: closed | anchored=false edge=BelowStart"});
    auto fmt = [](const std::shared_ptr<au::Popup> &p, const std::string &prefix) -> std::string {
        return prefix + " open=" + (p->is_open() ? "true" : "false") +
               " anchored=" + (p->is_anchored() ? "true" : "false") +
               " edge=" + std::string{au::to_string(p->anchor_edge())} +
               " is_anchored_dismiss=" + (p->dismiss_on_outside_click() ? "true" : "false");
    };
    auto linked_popup = std::make_shared<au::Popup>(popup_body("Linked popup: callback + anchors"));
    linked_popup->set_on_close([status, linked_popup, fmt]() -> void {
        status->set(au::LocalizedString{fmt(linked_popup, "on_close fired |")});
    });
    auto global_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("open_at(140, 84)"));
    global_btn->on_click = [linked_popup, status, fmt]() -> void {
        linked_popup->open_at(au::Point{.x = 140.0F, .y = 84.0F});
        status->set(au::LocalizedString{fmt(linked_popup, "global open_at |")});
    };
    auto below_start = std::make_shared<au::Button>(au::ButtonProps().set_label("below-start"));
    below_start->on_click = [linked_popup, below_start, status, fmt]() -> void {
        linked_popup->open_anchored(*below_start, au::PopupAnchor::BelowStart, au::Point{.x = 4.0F, .y = 4.0F});
        status->set(au::LocalizedString{fmt(linked_popup, "anchored |")});
    };
    auto below_end = std::make_shared<au::Button>(au::ButtonProps().set_label("below-end"));
    below_end->on_click = [linked_popup, below_end, status, fmt]() -> void {
        linked_popup->open_anchored(*below_end, au::PopupAnchor::BelowEnd);
        status->set(au::LocalizedString{fmt(linked_popup, "anchored |")});
    };
    auto above_start = std::make_shared<au::Button>(au::ButtonProps().set_label("above-start"));
    above_start->on_click = [linked_popup, above_start, status, fmt]() -> void {
        linked_popup->open_anchored(*above_start, au::PopupAnchor::AboveStart);
        status->set(au::LocalizedString{fmt(linked_popup, "anchored |")});
    };
    auto above_end = std::make_shared<au::Button>(au::ButtonProps().set_label("above-end"));
    above_end->on_click = [linked_popup, above_end, status, fmt]() -> void {
        linked_popup->open_anchored(*above_end, au::PopupAnchor::AboveEnd);
        status->set(au::LocalizedString{fmt(linked_popup, "anchored |")});
    };
    auto dismiss_toggle = std::make_shared<au::Button>(au::ButtonProps().set_label("dismiss toggle"));
    dismiss_toggle->on_click = [linked_popup, status, fmt]() -> void {
        linked_popup->set_dismiss_on_outside_click(!linked_popup->dismiss_on_outside_click());
        status->set(au::LocalizedString{fmt(linked_popup, "dismiss toggled |")});
    };
    auto close_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("close()"));
    close_btn->on_click = [linked_popup]() -> void { linked_popup->close(); };

    // OverlayHost with dynamic overlays.
    auto overlay_popup = std::make_shared<au::Popup>(popup_body("OverlayHost child overlay"));
    auto overlay_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"overlay_count = 0"});
    au::Column host_content{au::Text{au::LocalizedString{"OverlayHost base content"}},
                            au::Text{au::LocalizedString{"overlays render above this content"}}};
    auto host = std::make_shared<au::OverlayHost>(au::Node{std::move(host_content)});
    host->set_modifier(au::Modifier{}
                           .width(440.0F)
                           .height(90.0F)
                           .padding(8.0F)
                           .background(pal::AURORA_SURFACE)
                           .border(1.0F, pal::AURORA_BORDER));
    auto refresh_overlay = [host, overlay_status]() -> void {
        overlay_status->set(au::LocalizedString{"overlay_count = " + std::to_string(host->overlay_count())});
    };
    auto add_ov = std::make_shared<au::Button>(au::ButtonProps().set_label("add_overlay"));
    add_ov->on_click = [host, overlay_popup, overlay_status, refresh_overlay]() -> void {
        if (host->overlay_count() == 0) {
            (void)host->add_overlay(au::Node{overlay_popup});
            overlay_popup->open_at(au::Point{.x = 20.0F, .y = 20.0F});
        }
        refresh_overlay();
    };
    auto rem_ov = std::make_shared<au::Button>(au::ButtonProps().set_label("remove_overlay(0)"));
    rem_ov->on_click = [host, overlay_popup, overlay_status, refresh_overlay]() -> void {
        if (host->overlay_count() > 0) {
            host->remove_overlay(0);
        }
        refresh_overlay();
    };

    au::Node linkage_stage =
        demo_group({demo_prop_label("Popup.open_at(Point) vs open_anchored(anchor, edge, offset): four edges "
                                    "BelowStart/BelowEnd/AboveStart/AboveEnd; offset shifts along edge"),
                    au::Row{au::Node{global_btn}, au::Node{below_start}, au::Node{below_end}, au::Node{above_start},
                            au::Node{above_end}},
                    au::Row{au::Node{dismiss_toggle}, au::Node{close_btn}},
                    au::Text{au::TextProps().set_content(*status)}, au::Node{linked_popup},
                    demo_prop_label("OverlayHost.add_overlay(Node) / remove_overlay(index) / overlay_count(); Popup "
                                    "placed inside overlay host opens above base content"),
                    au::Row{au::Node{add_ov}, au::Node{rem_ov}}, au::Text{au::TextProps().set_content(*overlay_status)},
                    au::Node{host}},
                   5.0F);

    au::Node linkages_body = std::move(linkage_stage);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Popup · Aurora Demo", 480.0F, 360.0F, "popup");
}
