// ToastHost demo (three sections):
//   1 Default    - original ToastHost with initial Welcome notification and host API preserved.
//   2 Properties - set_position ToastPosition::Bottom vs Top; show(text, duration_ms) short 1500ms vs long 10000ms;
//                  clear() drains queue; pending_count() queue readback.
//   3 Linkages   - show / burst queue / clear buttons updating pending_count; position toggle between Bottom and Top;
//                  duration comparison and clear-on-click interactive host.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto make_host(const std::string &label, au::ToastPosition pos, const std::string &initial, float duration, float w,
               float h) -> std::shared_ptr<au::ToastHost> {
    auto host = std::make_shared<au::ToastHost>(au::Node{au::Column{au::Text{au::LocalizedString{label}}}});
    host->set_position(pos);
    host->set_modifier(
        au::Modifier{}.width(w).height(h).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    host->show(initial, duration);
    return host;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original ToastHost preserved.
    au::Button notify_btn{au::ButtonProps().set_label("Show notification")};
    au::Button clear_btn{au::ButtonProps().set_label("Clear")};
    auto content = au::Column{
        GradientTitle{"Toast / SnackBar notification"},
        gap(12),
        au::Row{std::move(notify_btn), std::move(clear_btn)},
    };
    const auto host = std::make_shared<au::ToastHost>(au::Node{Card{std::move(content)}});
    host->show("Welcome to Aurora Toast!", 3000.0F);
    au::Node default_body{std::shared_ptr<au::Widget>(host)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("ToastPosition: Bottom (default, bottom-center) vs Top (top-center) via set_position; host "
                        "surfaces are fixed-size frames"));
    auto p_bottom = make_host("Host content: Bottom", au::ToastPosition::Bottom, "Bottom toast (3s default)", 3000.0F,
                              300.0F, 90.0F);
    auto p_top =
        make_host("Host content: Top", au::ToastPosition::Top, "Top toast (3s default)", 3000.0F, 300.0F, 90.0F);
    props.emplace_back(au::Row{demo_prop_specimen("set_position(Bottom)", au::Node{p_bottom}),
                               demo_prop_specimen("set_position(Top)", au::Node{p_top})});
    props.push_back(
        demo_prop_label("show(text, duration_ms): 1500ms short toast auto-expires sooner than 10000ms long toast; "
                        "same-position hosts compare lifetime (tick drives expiry in running app)"));
    auto p_short = make_host("Short 1500ms", au::ToastPosition::Bottom, "Short lived toast", 1500.0F, 300.0F, 90.0F);
    auto p_long = make_host("Long 10000ms", au::ToastPosition::Top, "Long lived toast", 10000.0F, 300.0F, 90.0F);
    props.emplace_back(au::Row{demo_prop_specimen("duration_ms=1500", au::Node{p_short}),
                               demo_prop_specimen("duration_ms=10000", au::Node{p_long})});
    props.push_back(
        demo_prop_label("pending_count(): queued (not-yet-visible) count; clear() empties the queue (currently visible "
                        "toasts still expire on their own)"));
    props.push_back(demo_prop_specimen("pending_count getter -> size_t; initial 0 after single show",
                                       au::Node{make_host("pending_count()", au::ToastPosition::Bottom,
                                                          "Queued samples below", 1500.0F, 300.0F, 70.0F)}));
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    auto btn_quick = std::make_shared<au::Button>(au::ButtonProps().set_label("show 1200ms"));
    auto btn_long = std::make_shared<au::Button>(au::ButtonProps().set_label("show 6000ms"));
    auto btn_burst = std::make_shared<au::Button>(au::ButtonProps().set_label("burst x5"));
    auto btn_clear = std::make_shared<au::Button>(au::ButtonProps().set_label("clear()"));
    auto btn_pos = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle position"));
    auto status =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"pending_count=0 | position=Bottom"});
    auto position = std::make_shared<au::State<au::ToastPosition>>(au::ToastPosition::Bottom);
    au::Column host_body{
        au::Text{au::LocalizedString{"ToastHost interactive area"}},
        au::Row{au::Node{btn_quick}, au::Node{btn_long}, au::Node{btn_burst}, au::Node{btn_clear}, au::Node{btn_pos}},
        au::Text{au::TextProps().set_content(*status)}};
    auto live_host = std::make_shared<au::ToastHost>(au::Node{std::move(host_body)});
    live_host->set_position(au::ToastPosition::Bottom);
    live_host->set_modifier(
        au::Modifier{}.width(460.0F).height(170.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
    auto refresh = [live_host, status, position]() -> void {
        status->set(au::LocalizedString{"pending_count=" + std::to_string(live_host->pending_count()) +
                                        " | position=" + std::string{au::to_string(position->get())}});
    };
    btn_quick->on_click = [live_host, refresh]() -> void {
        live_host->show("Quick toast: 1200ms", 1200.0F);
        refresh();
    };
    btn_long->on_click = [live_host, refresh]() -> void {
        live_host->show("Long toast: 6000ms", 6000.0F);
        refresh();
    };
    btn_burst->on_click = [live_host, refresh]() -> void {
        for (int i = 0; i < 5; ++i) {
            live_host->show("Queued notification #" + std::to_string(i), 3000.0F);
        }
        refresh();
    };
    btn_clear->on_click = [live_host, refresh]() -> void {
        live_host->clear();
        refresh();
    };
    btn_pos->on_click = [live_host, position, refresh]() -> void {
        const auto next =
            position->get() == au::ToastPosition::Bottom ? au::ToastPosition::Top : au::ToastPosition::Bottom;
        position->set(next);
        live_host->set_position(next);
        live_host->show(next == au::ToastPosition::Top ? "Now showing at top" : "Now showing at bottom", 2000.0F);
        refresh();
    };
    au::Node linkages_body = demo_group(
        {demo_prop_label(
             "ToastHost linkage: show appends to queue (pending_count counts queued items beyond visible cap), burst "
             "queues overflow, clear drains queue, position toggle moves host between bottom/top"),
         au::Node{live_host}},
        5.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Toast · Aurora Demo", 480.0F, 360.0F, "toast");
}
