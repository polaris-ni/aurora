// Async tasks demo (non-control, three sections; no coro-category logging):
//   1 Default    - au::async() 800ms background compute + .then callback writes Result to UI State.
//   2 Options    - sequential workload passing Result value into next async step; cancel()/is_cancelled();
//                  with_timeout() producing async-timeout error; coroutine co_await co_async() via launch().
//   3 Combinations - fast/slow timeout race display; stale-result guard toggle comparing auto-cancel previous task vs
//                  unprotected late overwrite; background work keeps UI responsive and posts back via MainQueue/then.
#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "aurora/state/async.h"
#include "aurora/state/coroutine.h"
#include "demo_common.h"

namespace {

auto coro_compute(std::shared_ptr<au::State<au::LocalizedString>> status) -> au::CoroTask<void> {
    au::Result<int> r = co_await au::co_async([]() -> int {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return 42;
    });
    if (r) {
        status->set(
            au::LocalizedString{"coroutine result = " + std::to_string(r.value()) + " (continuation on main thread)"});
    } else {
        status->set(au::LocalizedString{"coroutine error: " + r.error().message});
    }
    co_return;
}

auto describe_result(const au::Result<int> &r) -> std::string {
    if (r) {
        return "ok value=" + std::to_string(r.value());
    }
    return "error slug=" + std::string{r.error().code()} + " msg=" + r.error().message;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_status =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"idle - click start async task"});
    auto b_def = std::make_shared<au::Button>(au::ButtonProps().set_label("start async (800ms) -> then"));
    b_def->on_click = [def_status]() -> void {
        def_status->set(au::LocalizedString{"running 800ms background compute..."});
        au::async([]() -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            return 21 * 2;
        }).then([def_status](const au::Result<int> &r) -> void {
            def_status->set(au::LocalizedString{r ? "done: result = " + std::to_string(r.value())
                                                  : "failed: " + r.error().message});
        });
    };
    au::Node default_body =
        demo_group({demo_prop_label("1 Default - au::async(fn).then(cb) posts result back to main thread State"),
                    au::Node{b_def}, au::Text{au::TextProps().set_content(*def_status)}},
                   8.0F);

    // 2 Options
    auto opt_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"options: idle"});
    auto b_steps = std::make_shared<au::Button>(au::ButtonProps().set_label("multi-step Result pass"));
    b_steps->on_click = [opt_status]() -> void {
        opt_status->set(au::LocalizedString{"step 1 running..."});
        au::async([]() -> au::Result<int> {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            return au::Result<int>{au::make_error_raw(au::ErrorCode::GeneralUnknown, "fake step1 failure")};
        }).then([opt_status](const au::Result<int> &r1) -> void {
            if (!r1) {
                opt_status->set(au::LocalizedString{"step 1 failed: " + r1.error().message + " (step 2 skipped)"});
                return;
            }
        });
        // Successful multi-step chain: step 1 returns 10, step 2 adds 5, UI receives 15.
        au::async([]() -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            return 10;
        }).then([opt_status](const au::Result<int> &r1) -> void {
            if (!r1) {
                opt_status->set(au::LocalizedString{"step 1 failed: " + r1.error().message});
                return;
            }
            opt_status->set(au::LocalizedString{"step 1 ok=" + std::to_string(r1.value()) + "; step 2 running..."});
            au::async([v = r1.value()]() -> int {
                return v + 5;
            }).then([opt_status](const au::Result<int> &r2) -> void {
                opt_status->set(
                    au::LocalizedString{"step 2 done: " + describe_result(r2) + " (previous output fed next input)"});
            });
        });
    };
    auto cancel_task = std::make_shared<std::shared_ptr<au::Task<int>>>(nullptr);
    auto b_cancel = std::make_shared<au::Button>(au::ButtonProps().set_label("start task + call cancel()"));
    b_cancel->on_click = [opt_status, cancel_task]() -> void {
        auto task = std::make_shared<au::Task<int>>(au::async([]() -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(900));
            return 99;
        }));
        task->then([opt_status](const au::Result<int> &r) -> void {
            opt_status->set(au::LocalizedString{"cancel test callback unexpectedly fired: " + describe_result(r)});
        });
        task->cancel();
        *cancel_task = task;
        opt_status->set(au::LocalizedString{std::string{"cancel() called; is_cancelled="} +
                                            (task->is_cancelled() ? "true" : "false") + " (then callback suppressed)"});
    };
    auto b_timeout = std::make_shared<au::Button>(au::ButtonProps().set_label("with_timeout(50ms) on 200ms task"));
    b_timeout->on_click = [opt_status]() -> void {
        opt_status->set(au::LocalizedString{"timeout task running..."});
        au::async([]() -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            return 7;
        })
            .with_timeout(std::chrono::milliseconds(50))
            .then([opt_status](const au::Result<int> &r) -> void {
                opt_status->set(au::LocalizedString{"with_timeout outcome: " + describe_result(r)});
            });
    };
    auto coro_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"coroutine idle"});
    auto b_coro = std::make_shared<au::Button>(au::ButtonProps().set_label("launch co_await co_async"));
    b_coro->on_click = [coro_status]() -> void {
        coro_status->set(au::LocalizedString{"coroutine running..."});
        au::launch(coro_compute(coro_status));
    };
    au::Node props_body = demo_group(
        {demo_prop_label("2 Options - then chain across sequential async steps; cancel()/is_cancelled(); "
                         "with_timeout(); coroutine"),
         au::Row{au::Node{b_steps}, au::Node{b_cancel}}, au::Row{au::Node{b_timeout}, au::Node{b_coro}},
         au::Text{au::TextProps().set_content(*opt_status)}, au::Text{au::TextProps().set_content(*coro_status)}},
        6.0F);

    // 3 Combinations
    auto link_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"race stage idle"});
    auto b_fast = std::make_shared<au::Button>(au::ButtonProps().set_label("20ms task timeout 80ms (finishes)"));
    b_fast->on_click = [link_status]() -> void {
        au::async([]() -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            return 1;
        })
            .with_timeout(std::chrono::milliseconds(80))
            .then([link_status](const au::Result<int> &r) -> void {
                link_status->set(au::LocalizedString{r ? "on-time branch: finished (value=1)"
                                                       : "timeout branch: " + r.error().message});
            });
    };
    auto b_slow = std::make_shared<au::Button>(au::ButtonProps().set_label("200ms task timeout 50ms (times out)"));
    b_slow->on_click = [link_status]() -> void {
        au::async([]() -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            return 2;
        })
            .with_timeout(std::chrono::milliseconds(50))
            .then([link_status](const au::Result<int> &r) -> void {
                link_status->set(au::LocalizedString{r ? "on-time branch: finished (value=2)"
                                                       : "timeout branch: " + r.error().message});
            });
    };
    auto protect = std::make_shared<bool>(true);
    auto race_seq = std::make_shared<int>(0);
    auto prev_task = std::make_shared<std::shared_ptr<au::Task<int>>>(nullptr);
    auto race_status =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"stale guard: protect=true"});
    auto b_protect = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle cancel-previous protection"));
    b_protect->on_click = [protect, race_status]() -> void {
        *protect = !*protect;
        race_status->set(
            au::LocalizedString{std::string{"stale guard: protect="} +
                                (*protect ? "true (cancel previous + seq guard)" : "false (late A overwrites B)")});
    };
    auto b_race = std::make_shared<au::Button>(au::ButtonProps().set_label("fire slow A(1500ms) then fast B(300ms)"));
    b_race->on_click = [protect, race_seq, prev_task, race_status]() -> void {
        const int seq_a = ++(*race_seq);
        if (*protect && *prev_task) {
            (*prev_task)->cancel();
        }
        auto task_a = std::make_shared<au::Task<int>>(au::async([]() -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            return 1;
        }));
        task_a->then([protect, race_seq, race_status, seq_a](const au::Result<int> &r) -> void {
            if (*protect && seq_a != *race_seq) {
                race_status->set(au::LocalizedString{"late A discarded by sequence guard (newer result kept)"});
            } else {
                race_status->set(au::LocalizedString{"accepted A: " + describe_result(r) +
                                                     (*protect ? "" : " (unprotected overwrite!)")});
            }
        });
        *prev_task = task_a;
        const int seq_b = ++(*race_seq);
        auto task_b = std::make_shared<au::Task<int>>(au::async([]() -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            return 2;
        }));
        task_b->then([protect, race_seq, race_status, seq_b](const au::Result<int> &r) -> void {
            if (*protect && seq_b != *race_seq) {
                race_status->set(au::LocalizedString{"B discarded by sequence guard"});
            } else {
                race_status->set(au::LocalizedString{"accepted B: " + describe_result(r) + " (latest sequence)"});
            }
        });
        *prev_task = task_b;
        race_status->set(au::LocalizedString{
            std::string{"fired A then B; protect="} +
            (*protect ? "true: previous task cancelled" : "false: both complete in order B then late A")});
    };
    auto b_main =
        std::make_shared<au::Button>(au::ButtonProps().set_label("background CPU work -> MainQueue-safe UI update"));
    b_main->on_click = [race_status]() -> void {
        race_status->set(au::LocalizedString{"background task started; UI stays responsive..."});
        au::async([]() -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(600));
            return 123;
        }).then([race_status](const au::Result<int> &r) -> void {
            race_status->set(au::LocalizedString{"background done via main-thread delivery: " + describe_result(r)});
        });
    };
    au::Node linkages_body = demo_group(
        {demo_prop_label("3 Combinations 1 - timeout race: 20ms/80ms finishes in on-time branch; 200ms/50ms enters "
                         "async-timeout error branch"),
         au::Row{au::Node{b_fast}, au::Node{b_slow}},
         demo_prop_label("3 Combinations 2 - out-of-order completion: fire slow A then fast B; protection cancels "
                         "previous + sequence guard discards stale A; disabling shows late A overwrite"),
         au::Row{au::Node{b_protect}, au::Node{b_race}},
         demo_prop_label("3 Combinations 3 - background thread computes while UI frame loop keeps running; result "
                         "returns safely through MainQueue/then"),
         au::Node{b_main}, au::Text{au::TextProps().set_content(*link_status)},
         au::Text{au::TextProps().set_content(*race_status)}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Async Task · Aurora Demo", 720.0F, 720.0F, "async_tasks");
}
