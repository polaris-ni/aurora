// Resource demo (non-control, three sections; requires active event-loop duty, all operations triggered from UI):
//   1 Default    - controllable fake loader (500ms) returning Result<vector<string>>; Loading/Ready/Failed three states
//                  displayed; failure shows slug/message and Retry button.
//   2 Options    - success/failure producer; reload(); stale-while-revalidate (Loading keeps previous value; Failed
//   clears);
//                  external parameter State drives reload (load mode & page count).
//   3 Combinations - success/500/slow + retry recovery; race protection (slow 2s then fast 0.2s reload; stale slow
//   cannot
//                  overwrite newer fast result); Resource drives list display with append page update.
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "aurora/state/async.h"
#include "aurora/state/resource.h"
#include "demo_common.h"

using StrList = std::vector<std::string>;

namespace {

auto make_loader(const std::shared_ptr<int> &mode, const std::shared_ptr<int> &pages)
    -> std::function<au::Task<StrList>()> {
    return [mode, pages]() -> au::Task<StrList> {
        const int m = *mode;
        const int count = *pages;
        return au::async([m, count]() -> au::Result<StrList> {
            if (m == 1) {  // slow success 2000ms
                std::this_thread::sleep_for(std::chrono::milliseconds(2000));
            } else if (m == 2) {  // 500 error 300ms
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
                return au::Result<StrList>{
                    au::make_error_raw(au::ErrorCode::GeneralUnknown, "simulated HTTP 500 error")};
            } else if (m == 3) {  // fast 200ms
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
            StrList rows;
            for (int i = 1; i <= count; ++i) {
                rows.push_back("Item " + std::to_string(i) + (m == 1 ? " (slow)" : (m == 3 ? " (fast)" : "")));
            }
            return au::Result<StrList>{rows};
        });
    };
}

auto snapshot_text(const au::ResourceSnapshot<StrList> &snap) -> std::string {
    std::string phase{au::to_string(snap.phase)};
    std::string out = "phase=" + phase;
    if (snap.value) {
        out += " items=" + std::to_string(snap.value->size()) + " [";
        for (std::size_t i = 0; i < snap.value->size(); ++i) {
            if (i != 0) {
                out += ", ";
            }
            out += snap.value->at(i);
        }
        out += "]";
    } else {
        out += " value=(none)";
    }
    if (snap.error) {
        out += " error slug=" + std::string{snap.error->code()} + " msg=" + snap.error->message;
    }
    return out;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_mode = std::make_shared<int>(0);
    auto def_pages = std::make_shared<int>(3);
    auto def_status =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"phase=Loading (not started)"});
    auto def_res = std::make_shared<std::optional<au::Resource<StrList>>>();
    auto def_started = std::make_shared<bool>(false);
    std::vector<au::Subscription> keep_alive;
    auto b_def_load = std::make_shared<au::Button>(au::ButtonProps().set_label("Load (500ms fake loader)"));
    b_def_load->on_click = [def_mode, def_pages, def_status, def_res, def_started, &keep_alive]() -> void {
        if (!*def_started) {
            *def_started = true;
            *def_res = au::Resource<StrList>::from(make_loader(def_mode, def_pages),
                                                   au::ResourceOptions{.timeout = std::chrono::milliseconds(5000)});
            keep_alive.push_back((*def_res)->subscribe([def_status](const au::ResourceSnapshot<StrList> &snap) -> void {
                def_status->set(au::LocalizedString{snapshot_text(snap)});
            }));
        } else {
            (*def_res)->reload();
        }
    };
    auto b_def_fail = std::make_shared<au::Button>(au::ButtonProps().set_label("Toggle next load: 500 error"));
    b_def_fail->on_click = [def_mode]() -> void { *def_mode = (*def_mode == 2) ? 0 : 2; };
    au::Node default_body = demo_group(
        {demo_prop_label("1 Default - Resource<StrList> three states (Loading spinner/skeleton prompt, Ready list, "
                         "Failed error + Retry)"),
         au::Row{au::Node{b_def_load}, au::Node{b_def_fail}}, au::Text{au::TextProps().set_content(*def_status)}},
        8.0F);

    // 2 Options
    auto opt_mode = std::make_shared<int>(0);
    auto opt_pages = std::make_shared<int>(2);
    auto opt_status =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"options: click create/reload"});
    auto opt_res = std::make_shared<std::optional<au::Resource<StrList>>>();
    auto opt_started = std::make_shared<bool>(false);
    auto ensure_opt = [opt_mode, opt_pages, opt_status, opt_res, opt_started, &keep_alive]() -> void {
        if (!*opt_started) {
            *opt_started = true;
            *opt_res = au::Resource<StrList>::from(make_loader(opt_mode, opt_pages),
                                                   au::ResourceOptions{.timeout = std::chrono::milliseconds(5000)});
            keep_alive.push_back((*opt_res)->subscribe([opt_status](const au::ResourceSnapshot<StrList> &snap) -> void {
                opt_status->set(au::LocalizedString{"OPTIONS | " + snapshot_text(snap)});
            }));
        }
    };
    auto b_opt_success = std::make_shared<au::Button>(au::ButtonProps().set_label("producer -> Result success"));
    b_opt_success->on_click = [opt_mode, opt_res, opt_started, ensure_opt]() -> void {
        *opt_mode = 0;
        if (*opt_started) {
            (*opt_res)->reload();
        } else {
            ensure_opt();
        }
    };
    // Separate controls with reload after ensure.
    auto b_opt_reload = std::make_shared<au::Button>(au::ButtonProps().set_label("reload()"));
    b_opt_reload->on_click = [opt_res, opt_started]() -> void {
        if (*opt_started) {
            (*opt_res)->reload();
        }
    };
    auto b_opt_fail = std::make_shared<au::Button>(au::ButtonProps().set_label("next load fails (300ms)"));
    b_opt_fail->on_click = [opt_mode, opt_res, opt_started]() -> void {
        *opt_mode = 2;
        if (*opt_started) {
            (*opt_res)->reload();
        }
    };
    auto b_opt_slow =
        std::make_shared<au::Button>(au::ButtonProps().set_label("reload slow 2s (observe stale value retained)"));
    b_opt_slow->on_click = [opt_mode, opt_res, opt_started]() -> void {
        *opt_mode = 1;
        if (*opt_started) {
            (*opt_res)->reload();
        }
    };
    auto b_opt_param =
        std::make_shared<au::Button>(au::ButtonProps().set_label("parameter change: pages 2 -> 4 + reload"));
    b_opt_param->on_click = [opt_mode, opt_pages, opt_res, opt_started, ensure_opt]() -> void {
        *opt_mode = 0;
        *opt_pages += 2;
        if (*opt_started) {
            (*opt_res)->reload();
        } else {
            ensure_opt();
        }
    };
    au::Node props_body = demo_group(
        {demo_prop_label(
             "2 Options - producer success/failure; reload() cancels previous; stale-while-revalidate retains old "
             "items during Loading and clears on Failed; external param pages changes trigger reload"),
         au::Row{au::Node{b_opt_success}, au::Node{b_opt_reload}, au::Node{b_opt_fail}},
         au::Row{au::Node{b_opt_slow}, au::Node{b_opt_param}}, au::Text{au::TextProps().set_content(*opt_status)}},
        6.0F);

    // 3 Combinations
    auto link_mode = std::make_shared<int>(2);
    auto link_pages = std::make_shared<int>(2);
    auto link_status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"race/recovery stage: pick a mode then Load"});
    auto link_res = std::make_shared<std::optional<au::Resource<StrList>>>();
    auto link_started = std::make_shared<bool>(false);
    auto ensure_link = [link_mode, link_pages, link_status, link_res, link_started, &keep_alive]() -> void {
        if (!*link_started) {
            *link_started = true;
            *link_res = au::Resource<StrList>::from(make_loader(link_mode, link_pages),
                                                    au::ResourceOptions{.timeout = std::chrono::milliseconds(6000)});
            keep_alive.push_back(
                (*link_res)->subscribe([link_status](const au::ResourceSnapshot<StrList> &snap) -> void {
                    link_status->set(au::LocalizedString{"RACE | " + snapshot_text(snap)});
                }));
        }
    };
    auto b_link_load = std::make_shared<au::Button>(au::ButtonProps().set_label("load / retry with selected mode"));
    b_link_load->on_click = [link_res, link_started, ensure_link]() -> void {
        if (*link_started) {
            (*link_res)->reload();
        } else {
            ensure_link();
        }
    };
    auto b_link_success = std::make_shared<au::Button>(au::ButtonProps().set_label("mode: success"));
    b_link_success->on_click = [link_mode]() -> void { *link_mode = 0; };
    auto b_link_500 = std::make_shared<au::Button>(au::ButtonProps().set_label("mode: 500 error"));
    b_link_500->on_click = [link_mode]() -> void { *link_mode = 2; };
    auto b_link_slow = std::make_shared<au::Button>(au::ButtonProps().set_label("mode: slow 2s"));
    b_link_slow->on_click = [link_mode]() -> void { *link_mode = 1; };
    auto b_link_fast = std::make_shared<au::Button>(au::ButtonProps().set_label("mode: fast 0.2s"));
    b_link_fast->on_click = [link_mode]() -> void { *link_mode = 3; };
    auto b_link_slow_req = std::make_shared<au::Button>(au::ButtonProps().set_label("slow request (2s)"));
    b_link_slow_req->on_click = [link_mode, link_res, link_started, ensure_link]() -> void {
        *link_mode = 1;
        if (*link_started) {
            (*link_res)->reload();
        } else {
            ensure_link();
        }
    };
    auto b_link_fast_req =
        std::make_shared<au::Button>(au::ButtonProps().set_label("fast request (0.2s) right after slow"));
    b_link_fast_req->on_click = [link_mode, link_res]() -> void {
        *link_mode = 3;
        if (link_res->has_value()) {
            (*link_res)->reload();
        }  // cancels slow + generation guard discards late slow result
    };
    auto b_link_page = std::make_shared<au::Button>(au::ButtonProps().set_label("append page (+2 items)"));
    b_link_page->on_click = [link_mode, link_pages, link_res, link_started, ensure_link]() -> void {
        *link_mode = 3;
        *link_pages += 2;
        if (*link_started) {
            (*link_res)->reload();
        } else {
            ensure_link();
        }
    };
    au::Node linkages_body = demo_group(
        {demo_prop_label("3 Combinations 1 - three-state stage + failure recovery: choose 500 error, Load, then choose "
                         "success and Retry/Load recovers Ready list"),
         au::Row{au::Node{b_link_success}, au::Node{b_link_500}, au::Node{b_link_slow}, au::Node{b_link_fast}},
         au::Node{b_link_load},
         demo_prop_label(
             "3 Combinations 2 - race protection: click slow request (2s), immediately click fast request (0.2s); slow "
             "result arrives later and is discarded by reload cancellation + generation guard"),
         au::Row{au::Node{b_link_slow_req}, au::Node{b_link_fast_req}},
         demo_prop_label("3 Combinations 3 - pagination: append page (+2 items) reloads producer and updates list row "
                         "count/values"),
         au::Node{b_link_page}, au::Text{au::TextProps().set_content(*link_status)}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Resource · Aurora Demo", 780.0F, 720.0F, "resource");
}
