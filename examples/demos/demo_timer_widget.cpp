// Timer widget demo (three sections):
//   1 Default    - 500ms Timer with a TickBuilder child derived from ticks().
//   2 Properties - period, TickBuilder vs on_tick callback, ticks() read-only count, default empty Timer.
//   3 Linkages   - Show-driven mount/unmount auto-cancel, concurrent fast/slow timers, switched period.
#include <chrono>
#include <memory>
#include <string>
#include <utility>

#include "demo_common.h"

namespace {

auto tick_line(const au::ReadOnlyState<int> &tick, const std::string &prefix) -> au::Node {
    const auto line = au::computed(
        // NOLINTNEXTLINE(bugprone-exception-escape)
        [tick, prefix]() -> au::LocalizedString { return au::LocalizedString{prefix + std::to_string(tick.get())}; });
    return au::Text{au::TextProps().set_content(line)};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"Timer widget"},
        gap(12),
        au::Text{"Default Timer(500ms) updates its TickBuilder child through ReadOnlyState<int>."},
        au::Node{au::Timer{std::chrono::milliseconds(500),
                           [](const au::ReadOnlyState<int> &tick) -> au::Node { return tick_line(tick, "ticks = "); }}},
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(demo_group(
        {demo_prop_label("period (steady_clock duration): 200ms vs 1200ms tick cadence"),
         au::Row{demo_prop_specimen("200ms", au::Node{au::Timer{std::chrono::milliseconds(200),
                                                                [](const au::ReadOnlyState<int> &tick) -> au::Node {
                                                                    return tick_line(tick, "200ms ticks = ");
                                                                }}}),
                 demo_prop_specimen("1200ms", au::Node{au::Timer{std::chrono::milliseconds(1200),
                                                                 [](const au::ReadOnlyState<int> &tick) -> au::Node {
                                                                     return tick_line(tick, "1200ms ticks = ");
                                                                 }}})}},
        4.0F));

    auto callback_count = std::make_shared<au::State<int>>(0);
    const auto callback_line = au::computed([callback_count]() -> au::LocalizedString {
        return au::LocalizedString{"on_tick reported count = " + std::to_string(callback_count->get())};
    });
    props.push_back(demo_prop_specimen(
        "on_tick(int): imperative callback receives the same count (starting at 1)",
        au::Column{
            au::Node{au::Timer{
                std::chrono::milliseconds(700),
                [](const au::ReadOnlyState<int> &tick) -> au::Node { return tick_line(tick, "child ticks = "); },
                [callback_count](int n) -> void { callback_count->set(n); }}},
            au::Text{au::TextProps().set_content(callback_line)},
        }));

    props.push_back(demo_prop_specimen(
        "default-constructed Timer(): no period, no child, ticks stay 0",
        au::Column{
            au::Text{"empty Timer() occupies 0x0; ticking requires a positive period and a running Scheduler"},
            au::Node{au::Timer{}},
        }));

    props.push_back(demo_prop_label("ticks(): ReadOnlyState<int> starts at 0 before the first tick"));
    props.push_back(demo_prop_specimen(
        "TickBuilder called once with ticks(); child re-derives through computed(...)",
        au::Node{au::Timer{std::chrono::milliseconds(400), [](const au::ReadOnlyState<int> &tick) -> au::Node {
                               return tick_line(tick, "derived ticks = ");
                           }}}));

    au::Node props_body = demo_group(std::move(props), 12.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: mount/unmount via Show cancels the timer; last callback count freezes.
    auto running = std::make_shared<au::State<bool>>(true);
    auto last_tick = std::make_shared<au::State<int>>(0);
    const auto last_line = au::computed([last_tick]() -> au::LocalizedString {
        return au::LocalizedString{"last on_tick = " + std::to_string(last_tick->get()) + " (frozen while unmounted)"};
    });
    auto toggle_running = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle running (mount / unmount)"));
    toggle_running->on_click = [running]() -> void { running->set(!running->get()); };
    linkages.push_back(
        demo_group({demo_prop_label("Show mounts/unmounts Timer: on_unmount cancels the scheduler handle"),
                    au::Row{au::Node{toggle_running},
                            au::Text{au::TextProps().set_content(au::computed([running]() -> au::LocalizedString {
                                return au::LocalizedString{running->get() ? "state: running" : "state: unmounted"};
                            }))}},
                    au::Text{au::TextProps().set_content(last_line)},
                    au::Show{*running, au::Node{au::Timer{std::chrono::milliseconds(500),
                                                          [](const au::ReadOnlyState<int> &tick) -> au::Node {
                                                              return tick_line(tick, "live ticks = ");
                                                          },
                                                          [last_tick](int n) -> void { last_tick->set(n); }}}}},
                   8.0F));

    // Linkage 2: two concurrent timers with independent periods and independent tick counts.
    linkages.push_back(demo_group(
        {demo_prop_label("two mounted Timers (200ms / 700ms) run concurrently with independent ticks()"),
         au::Row{au::Node{au::Timer{
                     std::chrono::milliseconds(200),
                     [](const au::ReadOnlyState<int> &tick) -> au::Node { return tick_line(tick, "fast 200ms: "); }}},
                 au::Node{au::Timer{
                     std::chrono::milliseconds(700),
                     [](const au::ReadOnlyState<int> &tick) -> au::Node { return tick_line(tick, "slow 700ms: "); }}}}},
        8.0F));

    // Linkage 3: switch the active period by replacing the mounted Timer branch.
    auto fast_on = std::make_shared<au::State<bool>>(true);
    auto slow_on = std::make_shared<au::State<bool>>(false);
    auto switched_last = std::make_shared<au::State<int>>(0);
    const auto switched_line = au::computed([switched_last]() -> au::LocalizedString {
        return au::LocalizedString{"selected timer on_tick = " + std::to_string(switched_last->get())};
    });
    auto choose_fast = std::make_shared<au::Button>(au::ButtonProps().set_label("period 150ms"));
    choose_fast->on_click = [fast_on, slow_on, switched_last]() -> void {
        switched_last->set(0);
        fast_on->set(true);
        slow_on->set(false);
    };
    auto choose_slow = std::make_shared<au::Button>(au::ButtonProps().set_label("period 1000ms"));
    choose_slow->on_click = [fast_on, slow_on, switched_last]() -> void {
        switched_last->set(0);
        fast_on->set(false);
        slow_on->set(true);
    };
    const auto callback = [switched_last](int n) -> void { switched_last->set(n); };
    linkages.push_back(demo_group(
        {demo_prop_label("branch switch changes period (ctor-only): 150ms vs 1000ms with reset count"),
         au::Row{au::Node{choose_fast}, au::Node{choose_slow}}, au::Text{au::TextProps().set_content(switched_line)},
         au::Show{*fast_on, au::Node{au::Timer{std::chrono::milliseconds(150),
                                               [](const au::ReadOnlyState<int> &tick) -> au::Node {
                                                   return tick_line(tick, "150ms branch ticks = ");
                                               },
                                               callback}}},
         au::Show{*slow_on, au::Node{au::Timer{std::chrono::milliseconds(1000),
                                               [](const au::ReadOnlyState<int> &tick) -> au::Node {
                                                   return tick_line(tick, "1000ms branch ticks = ");
                                               },
                                               callback}}}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    running.reset();
    toggle_running.reset();
    last_tick.reset();
    fast_on.reset();
    slow_on.reset();
    switched_last.reset();
    choose_fast.reset();
    choose_slow.reset();
    callback_count.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Timer · Aurora Demo", 660.0F, 540.0F, "timer_widget");
}
