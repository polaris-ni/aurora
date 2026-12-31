// State advanced mechanisms demo (non-control, three sections):
//   1 Default    - State<int> source + Slider + two computed derived labels refresh together.
//   2 Options    - effect(fn) with dependency tracking; Subscription RAII/reset(); ReadOnlyState encapsulation;
//                  vector<Subscription> subscription collection released together.
//   3 Combinations - effect lifetime trap (kept vector vs temporary), precise multi-source dependency tracking
//                  (a/b trigger, unrelated c does not), read-only exposure with parent-only writes.
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "aurora/state/effect.h"
#include "aurora/state/subscription.h"
#include "demo_common.h"

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto slider_value = std::make_shared<au::State<double>>(25.0);
    auto slider = std::make_shared<au::Slider>(*slider_value);
    slider->set_modifier(au::Modifier{}.width(300.0F));
    auto slider_text = au::computed([slider_value]() -> au::LocalizedString {
        return au::LocalizedString{"value = " + std::to_string(static_cast<int>(slider_value->get()))};
    });
    auto doubled_text = au::computed([slider_value]() -> au::LocalizedString {
        return au::LocalizedString{"computed doubled = " + std::to_string(static_cast<int>(slider_value->get() * 2.0))};
    });
    au::Node default_body = demo_group(
        {demo_prop_label("1 Default - State<double> source with Slider; two computed labels refresh together"),
         au::Node{slider}, au::Text{au::LocalizedString{"Drag the slider to update both derived labels"}},
         au::Text{au::TextProps().set_content(slider_text)}, au::Text{au::TextProps().set_content(doubled_text)}},
        8.0F);

    // 2 Options
    auto opt_source = std::make_shared<au::State<int>>(0);
    auto opt_effect_runs = std::make_shared<int>(0);
    auto opt_effect_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"effect count: 0"});
    std::vector<au::Subscription> kept_subscriptions;
    kept_subscriptions.reserve(4);
    kept_subscriptions.push_back(au::effect([opt_source, opt_effect_runs, opt_effect_text]() -> void {
        const int v = opt_source->get();
        ++(*opt_effect_runs);
        opt_effect_text->set(au::LocalizedString{"effect ran: " + std::to_string(*opt_effect_runs) +
                                                 " (source=" + std::to_string(v) + ")"});
    }));
    kept_subscriptions.push_back(opt_source->subscribe([opt_effect_text](const int &v) -> void {
        (void)v;
        (void)opt_effect_text;
    }));

    auto ro_backing = std::make_shared<au::State<std::string>>("Guest");
    au::ReadOnlyState<std::string> ro_view = *ro_backing;
    auto ro_text = au::computed([ro_view]() -> au::LocalizedString {
        return au::LocalizedString{"ReadOnlyState child sees: " + ro_view.get()};
    });

    auto b_opt_inc = std::make_shared<au::Button>(au::ButtonProps().set_label("set source +1"));
    b_opt_inc->on_click = [opt_source]() -> void { opt_source->set(opt_source->get() + 1); };
    auto b_ro = std::make_shared<au::Button>(au::ButtonProps().set_label("parent writes backing State"));
    b_ro->on_click = [ro_backing]() -> void {
        static int n = 0;
        ++n;
        ro_backing->set("User #" + std::to_string(n));
    };
    auto b_release = std::make_shared<au::Button>(au::ButtonProps().set_label("reset subscription collection"));
    b_release->on_click = [&kept_subscriptions]() -> void {
        for (auto &s : kept_subscriptions) {
            s.reset();
        }
    };
    au::Node props_body = demo_group(
        {demo_prop_label("2 Options - effect(fn), Subscription RAII/reset(), ReadOnlyState<T>, vector<Subscription>"),
         au::Text{"effect(fn) auto-collects State reads; returned Subscription is the only keep-alive handle"},
         au::Node{b_opt_inc}, au::Node{b_release}, au::Node{b_ro},
         au::Text{au::TextProps().set_content(*opt_effect_text)}, au::Text{au::TextProps().set_content(ro_text)}},
        6.0F);

    // 3 Combinations (1): effect lifetime trap.
    auto trap_source = std::make_shared<au::State<int>>(0);
    auto kept_runs = std::make_shared<au::State<int>>(0);
    auto kept_plain = std::make_shared<int>(0);
    auto temp_runs = std::make_shared<au::State<int>>(0);
    auto kept_runs_text = au::computed([kept_runs]() -> au::LocalizedString {
        return au::LocalizedString{"kept effect runs: " + std::to_string(kept_runs->get())};
    });
    auto temp_runs_text = au::computed([temp_runs]() -> au::LocalizedString {
        return au::LocalizedString{"temporary effect runs: " + std::to_string(temp_runs->get())};
    });
    auto b_trap_setup =
        std::make_shared<au::Button>(au::ButtonProps().set_label("create kept effect + scoped temporary effect"));
    b_trap_setup->on_click = [trap_source, kept_runs, kept_plain, temp_runs, &kept_subscriptions]() -> void {
        if (*kept_plain == 0) {
            kept_subscriptions.push_back(au::effect([trap_source, kept_plain, kept_runs]() -> void {
                const int v = trap_source->get();
                ++(*kept_plain);
                kept_runs->set(*kept_plain);
                (void)v;
            }));
        }
        {
            auto temporary = au::effect([trap_source, temp_runs]() -> void {
                const int v = trap_source->get();
                temp_runs->set(temp_runs->get() + 1);
                (void)v;
            });
            (void)temporary;
        }  // temporary destroyed here -> unsubscribed immediately
    };
    auto b_trap_tick = std::make_shared<au::Button>(au::ButtonProps().set_label("change trap source +1"));
    b_trap_tick->on_click = [trap_source]() -> void { trap_source->set(trap_source->get() + 1); };

    // (2) multi-source precise dependency tracking.
    auto a = std::make_shared<au::State<int>>(0);
    auto b = std::make_shared<au::State<int>>(0);
    auto c = std::make_shared<au::State<int>>(0);
    auto multi_runs = std::make_shared<int>(0);
    auto multi_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"a+b effect: runs=0"});
    auto multi_sub = au::effect([a, b, multi_runs, multi_text]() -> void {
        const int sum = a->get() + b->get();
        ++(*multi_runs);
        multi_text->set(
            au::LocalizedString{"a+b effect: runs=" + std::to_string(*multi_runs) + " sum=" + std::to_string(sum)});
    });
    (void)multi_sub;
    auto b_a = std::make_shared<au::Button>(au::ButtonProps().set_label("a +1"));
    b_a->on_click = [a]() -> void { a->set(a->get() + 1); };
    auto b_b = std::make_shared<au::Button>(au::ButtonProps().set_label("b +1"));
    b_b->on_click = [b]() -> void { b->set(b->get() + 1); };
    auto b_c = std::make_shared<au::Button>(au::ButtonProps().set_label("unrelated c +1 (effect must not rerun)"));
    b_c->on_click = [c]() -> void { c->set(c->get() + 1); };

    au::Node linkages_body = demo_group(
        {demo_prop_label("3 Combinations 1 - Subscription lifetime trap: temporary effect() value is destroyed at "
                         "scope end; only long-lived handles keep firing"),
         au::Node{b_trap_setup}, au::Node{b_trap_tick}, au::Text{au::TextProps().set_content(kept_runs_text)},
         au::Text{au::TextProps().set_content(temp_runs_text)},
         demo_prop_label("3 Combinations 2 - fine-grained dependency tracking: effect reads a and b only; unrelated c "
                         "changes are ignored"),
         au::Row{au::Node{b_a}, au::Node{b_b}, au::Node{b_c}}, au::Text{au::TextProps().set_content(*multi_text)},
         demo_prop_label("3 Combinations 3 - ReadOnlyState parent/child sync: only parent button writes backing State; "
                         "child displays via read-only view"),
         au::Text{au::TextProps().set_content(ro_text)}},
        6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "State advanced · Aurora Demo", 640.0F, 680.0F, "state_advanced");
}
