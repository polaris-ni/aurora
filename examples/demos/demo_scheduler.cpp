// Scheduler demo (non-control, three sections; Application frame loop drives Scheduler):
//   1 Default    - 1s periodic task increments State<int> displayed live; start/stop with TimerHandle.
//   2 Options    - set_timeout one-shot vs set_interval periodic; TimerHandle::cancel()/active(); Scheduler::current()
//                  availability check before registering (friendly message when absent).
//   3 Combinations - three independent periodic tasks 500ms/1s/2s with separate start/stop and counters;
//                  500ms debounce cancelling previous timeout on each simulated input (5 inputs -> 1 query);
//                  page-scope object destructor cancels all handles so no dangling callbacks increment counters.
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "aurora/app/scheduler.h"
#include "demo_common.h"

namespace {

struct PageTask {
    std::vector<au::TimerHandle> handles;
    std::shared_ptr<au::State<int>> count;
    explicit PageTask(std::shared_ptr<au::State<int>> shared_count) : count(std::move(shared_count)) {}
    ~PageTask() {
        for (auto &h : handles) {
            h.cancel();
        }
    }
    PageTask(const PageTask &) = delete;
    auto operator=(const PageTask &) -> PageTask & = delete;
    PageTask(PageTask &&) = delete;
    auto operator=(PageTask &&) -> PageTask & = delete;
    void start() {
        if (auto *sch = au::Scheduler::current()) {
            auto c = count;
            handles.push_back(
                sch->set_interval(std::chrono::milliseconds(500), [c]() -> void { c->set(c->get() + 1); }));
        }
    }
};

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_count = std::make_shared<au::State<int>>(0);
    auto def_running =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"1s periodic task: stopped"});
    auto def_handle = std::make_shared<au::TimerHandle>();
    auto b_def_toggle = std::make_shared<au::Button>(au::ButtonProps().set_label("start / stop 1s periodic task"));
    b_def_toggle->on_click = [def_count, def_running, def_handle]() -> void {
        if (def_handle->active()) {
            def_handle->cancel();
            def_running->set(au::LocalizedString{"1s periodic task: stopped"});
            return;
        }
        if (auto *sch = au::Scheduler::current()) {
            const auto &c = def_count;
            *def_handle = sch->set_interval(std::chrono::milliseconds(1000), [c]() -> void { c->set(c->get() + 1); });
            def_running->set(au::LocalizedString{"1s periodic task: running"});
        } else {
            def_running->set(au::LocalizedString{"Scheduler::current() is null (no running frame loop)"});
        }
    };
    auto def_count_text = au::computed([def_count]() -> au::LocalizedString {
        return au::LocalizedString{"ticks = " + std::to_string(def_count->get())};
    });
    au::Node default_body = demo_group(
        {demo_prop_label("1 Default - Application loop drives Scheduler; 1s set_interval increments State<int>"),
         au::Node{b_def_toggle}, au::Text{au::TextProps().set_content(*def_running)},
         au::Text{au::TextProps().set_content(def_count_text)}},
        8.0F);

    // 2 Options
    auto opt_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"options: idle"});
    auto opt_handle = std::make_shared<au::TimerHandle>();
    auto b_oneshot = std::make_shared<au::Button>(au::ButtonProps().set_label("set_timeout 600ms one-shot"));
    b_oneshot->on_click = [opt_status]() -> void {
        if (auto *sch = au::Scheduler::current()) {
            opt_status->set(au::LocalizedString{"one-shot armed for +600ms..."});
            (void)sch->set_timeout(std::chrono::milliseconds(600), [opt_status]() -> void {
                opt_status->set(au::LocalizedString{"one-shot fired once; no repeat"});
            });
        } else {
            opt_status->set(au::LocalizedString{"Scheduler::current() null: cannot register timeout"});
        }
    };
    auto b_interval = std::make_shared<au::Button>(au::ButtonProps().set_label("set_interval 400ms + keep handle"));
    b_interval->on_click = [opt_status, opt_handle]() -> void {
        if (auto *sch = au::Scheduler::current()) {
            if (opt_handle->active()) {
                opt_status->set(au::LocalizedString{"interval already active (active()=true)"});
                return;
            }
            auto ticks = std::make_shared<int>(0);
            *opt_handle = sch->set_interval(std::chrono::milliseconds(400), [opt_status, ticks]() -> void {
                ++(*ticks);
                opt_status->set(au::LocalizedString{"interval fired: " + std::to_string(*ticks) + " (active handle)"});
            });
            opt_status->set(au::LocalizedString{"interval registered; handle active()=true"});
        }
    };
    auto b_cancel = std::make_shared<au::Button>(au::ButtonProps().set_label("handle.cancel()"));
    b_cancel->on_click = [opt_status, opt_handle]() -> void {
        opt_handle->cancel();
        opt_status->set(au::LocalizedString{std::string{"handle.cancel() called; active()="} +
                                            (opt_handle->active() ? "true" : "false")});
    };
    auto b_probe = std::make_shared<au::Button>(au::ButtonProps().set_label("probe Scheduler::current()"));
    b_probe->on_click = [opt_status]() -> void {
        opt_status->set(au::LocalizedString{au::Scheduler::current() != nullptr
                                                ? "Scheduler::current() available (running loop)"
                                                : "Scheduler::current() null (safe to show prompt)"});
    };
    au::Node props_body =
        demo_group({demo_prop_label("2 Options - one-shot set_timeout, periodic set_interval, TimerHandle "
                                    "cancel/active, Scheduler::current guard"),
                    au::Row{au::Node{b_oneshot}, au::Node{b_interval}, au::Node{b_cancel}, au::Node{b_probe}},
                    au::Text{au::TextProps().set_content(*opt_status)}},
                   6.0F);

    // 3 Combinations
    // (1) Three independent tasks.
    auto c500 = std::make_shared<au::State<int>>(0);
    auto c1000 = std::make_shared<au::State<int>>(0);
    auto c2000 = std::make_shared<au::State<int>>(0);
    auto h500 = std::make_shared<au::TimerHandle>();
    auto h1000 = std::make_shared<au::TimerHandle>();
    auto h2000 = std::make_shared<au::TimerHandle>();
    auto make_toggle = [](const std::string &name, int ms, const std::shared_ptr<au::State<int>> &counter,
                          const std::shared_ptr<au::TimerHandle> &handle) -> std::shared_ptr<au::Button> {
        auto b = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle " + name));
        b->on_click = [ms, counter, handle]() -> void {
            if (handle->active()) {
                handle->cancel();
                return;
            }
            if (auto *sch = au::Scheduler::current()) {
                *handle = sch->set_interval(std::chrono::milliseconds(ms),
                                            [counter]() -> void { counter->set(counter->get() + 1); });
            }
        };
        return b;
    };
    auto b_t500 = make_toggle("500ms", 500, c500, h500);
    auto b_t1000 = make_toggle("1s", 1000, c1000, h1000);
    auto b_t2000 = make_toggle("2s", 2000, c2000, h2000);
    auto counters_text = au::computed([c500, c1000, c2000]() -> au::LocalizedString {
        return au::LocalizedString{"500ms=" + std::to_string(c500->get()) + " | 1s=" + std::to_string(c1000->get()) +
                                   " | 2s=" + std::to_string(c2000->get()) + " (independent handles)"};
    });

    // (2) Debounce 500ms.
    auto deb_input_changes = std::make_shared<int>(0);
    auto deb_query_runs = std::make_shared<int>(0);
    auto deb_pending = std::make_shared<au::TimerHandle>();
    auto deb_text =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"debounce: type simulation not started"});
    auto b_debounce =
        std::make_shared<au::Button>(au::ButtonProps().set_label("simulate typing 5 rapid inputs (500ms debounce)"));
    b_debounce->on_click = [deb_input_changes, deb_query_runs, deb_pending, deb_text]() -> void {
        *deb_input_changes = 0;
        *deb_query_runs = 0;
        deb_pending->cancel();
        deb_text->set(au::LocalizedString{"debounce: typing 5 chars rapidly..."});
        if (auto *sch = au::Scheduler::current()) {
            for (int i = 0; i < 5; ++i) {
                ++(*deb_input_changes);
                deb_pending->cancel();
                const auto &runs = deb_query_runs;
                const auto &inp = deb_input_changes;
                const auto &msg = deb_text;
                *deb_pending = sch->set_timeout(std::chrono::milliseconds(500), [runs, inp, msg]() -> void {
                    ++(*runs);
                    msg->set(au::LocalizedString{"debounce done: input_changes=" + std::to_string(*inp) +
                                                 " query_runs=" + std::to_string(*runs)});
                });
            }
            deb_text->set(au::LocalizedString{"debounce: input_changes=" + std::to_string(*deb_input_changes) +
                                              " query_runs=" + std::to_string(*deb_query_runs) +
                                              " (pending 500ms handle)"});
        } else {
            deb_text->set(au::LocalizedString{"Scheduler unavailable: debounce requires running loop"});
        }
    };

    // (3) Page scope destructor cancels tasks.
    auto page = std::make_shared<std::shared_ptr<PageTask>>(nullptr);
    auto page_count = std::make_shared<au::State<int>>(0);
    auto page_status =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"page scope: no page mounted"});
    auto b_page_open = std::make_shared<au::Button>(au::ButtonProps().set_label("open page (500ms counter task)"));
    auto page_count_text = au::computed([page_count]() -> au::LocalizedString {
        return au::LocalizedString{"page task ticks = " + std::to_string(page_count->get())};
    });
    b_page_open->on_click = [page, page_status, page_count]() -> void {
        auto p = std::make_shared<PageTask>(page_count);
        p->start();
        *page = p;
        page_status->set(au::LocalizedString{"page open: 500ms counter task active"});
    };
    auto b_page_close = std::make_shared<au::Button>(
        au::ButtonProps().set_label("leave page (destroy PageTask -> cancel all handles)"));
    b_page_close->on_click = [page, page_status]() -> void {
        if (*page) {
            *page = nullptr;  // destructor cancels handles
            page_status->set(au::LocalizedString{"page destroyed: all handles cancelled, counter frozen"});
        } else {
            page_status->set(au::LocalizedString{"no page open"});
        }
    };
    au::Node linkages_body = demo_group(
        {demo_prop_label(
             "3 Combinations 1 - independent periodic tasks; stopping middle 1s task leaves 500ms and 2s running"),
         au::Row{au::Node{b_t500}, au::Node{b_t1000}, au::Node{b_t2000}},
         au::Text{au::TextProps().set_content(counters_text)},
         demo_prop_label("3 Combinations 2 - debounce: each input cancels previous pending 500ms timeout and re-arms; "
                         "rapid 5 inputs trigger query once"),
         au::Node{b_debounce}, au::Text{au::TextProps().set_content(*deb_text)},
         demo_prop_label("3 Combinations 3 - page object destructor cancels all TimerHandles; counter stops advancing "
                         "after page destroy"),
         au::Row{au::Node{b_page_open}, au::Node{b_page_close}}, au::Text{au::TextProps().set_content(*page_status)},
         au::Text{au::TextProps().set_content(page_count_text)}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Scheduler · Aurora Demo", 760.0F, 680.0F, "scheduler");
}
