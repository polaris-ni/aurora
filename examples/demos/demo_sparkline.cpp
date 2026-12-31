// Sparkline demo (three sections):
//   1 Default    - original up / down (no end dot) / flat sparklines preserved.
//   2 Properties - all 6 SparklineProps: values up / periodic / random walk; color default palette fallback vs
//   explicit;
//                  line_width 1 vs 3; show_end_dot false/true; dot_radius 2 vs 6 (with show_end_dot=true);
//                  padding compact vs roomy top/bottom.
//   3 Linkages   - 3 dashboard metric cards (CPU, Memory, Latency) with values appended by button; numeric titles
//                  refresh; show_end_dot marks newest sample; flat / single spike / monotonic increasing auto-scale;
//                  color/length/width/end-dot/radius/padding toggles show style differences.
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto small_spark(const std::vector<double> &values, float w = 220.0F, float h = 40.0F)
    -> std::shared_ptr<au::Sparkline> {
    auto s = std::make_shared<au::Sparkline>(au::SparklineProps().set_values(values));
    s->set_modifier(au::Modifier{}.width(w).height(h));
    return s;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original three sparklines preserved.
    au::Sparkline up{au::SparklineProps().set_values({4.0, 6.0, 3.0, 8.0, 5.0, 9.0, 7.0, 11.0}).set_line_width(2.0F)};
    up.set_color(pal::AURORA_OK);
    up.set_modifier(au::Modifier{}.width(220.0F).height(40.0F));
    au::Sparkline down{au::SparklineProps().set_values({9.0, 8.0, 7.5, 5.0, 6.0, 3.0, 4.0, 1.5})};
    down.set_color(pal::AURORA_DANGER);
    down.set_show_end_dot(false);
    down.set_modifier(au::Modifier{}.width(220.0F).height(40.0F));
    au::Sparkline flat{au::SparklineProps().set_values({5.0, 5.0, 5.0, 5.0})};
    flat.set_color(pal::AURORA_MUTED);
    flat.set_modifier(au::Modifier{}.width(220.0F).height(40.0F));
    au::Column original{GradientTitle{"Sparkline widget"},
                        gap(12),
                        au::Text{"trending up"},
                        gap(6),
                        std::move(up),
                        gap(12),
                        au::Text{"trending down (no end dot)"},
                        gap(6),
                        std::move(down),
                        gap(12),
                        au::Text{"flat (degenerate domain)"},
                        gap(6),
                        std::move(flat)};
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("values: ascending, periodic wave and random-walk-ish data all auto-scale to widget bounds"));
    auto p_up = small_spark({1.0, 2.0, 3.0, 4.0, 5.0});
    auto p_wave = small_spark({1.0, 4.0, 2.0, 5.0, 1.0, 4.0, 2.0, 5.0});
    auto p_walk = small_spark({5.0, 6.0, 4.0, 7.0, 6.5, 8.0, 5.0, 9.0});
    props.emplace_back(au::Row{demo_prop_specimen("ascending", au::Node{p_up}),
                               demo_prop_specimen("periodic wave", au::Node{p_wave}),
                               demo_prop_specimen("random walk", au::Node{p_walk})});
    props.push_back(
        demo_prop_label("color: default palette[0] fallback (no set_color) vs explicit theme colors green/red/muted"));
    auto p_default_color = small_spark({2.0, 5.0, 3.0, 7.0, 6.0});
    auto p_green = small_spark({2.0, 5.0, 3.0, 7.0, 6.0});
    p_green->set_color(pal::AURORA_OK);
    auto p_red = small_spark({7.0, 5.0, 6.0, 3.0, 2.0});
    p_red->set_color(pal::AURORA_DANGER);
    props.emplace_back(au::Row{demo_prop_specimen("default palette[0]", au::Node{p_default_color}),
                               demo_prop_specimen("explicit green", au::Node{p_green}),
                               demo_prop_specimen("explicit red", au::Node{p_red})});
    props.push_back(
        demo_prop_label("line_width 1 vs 3; show_end_dot=false vs true; dot_radius 2 vs 6 (with show_end_dot=true)"));
    auto p_thin = small_spark({3.0, 6.0, 4.0, 8.0, 5.0});
    p_thin->set_line_width(1.0F);
    auto p_thick = small_spark({3.0, 6.0, 4.0, 8.0, 5.0});
    p_thick->set_line_width(3.0F);
    p_thick->set_show_end_dot(true);
    p_thick->set_dot_radius(6.0F);
    auto p_nodot = small_spark({3.0, 6.0, 4.0, 8.0, 5.0});
    p_nodot->set_show_end_dot(false);
    auto p_bigdot = small_spark({3.0, 6.0, 4.0, 8.0, 5.0});
    p_bigdot->set_show_end_dot(true);
    p_bigdot->set_dot_radius(2.0F);
    props.emplace_back(au::Row{demo_prop_specimen("width=1 end_dot default", au::Node{p_thin}),
                               demo_prop_specimen("width=3 show_end_dot=true dot_radius=6", au::Node{p_thick})});
    props.emplace_back(au::Row{demo_prop_specimen("show_end_dot=false", au::Node{p_nodot}),
                               demo_prop_specimen("show_end_dot=true dot_radius=2", au::Node{p_bigdot})});
    auto p_pad_default = small_spark({1.0, 5.0, 2.0, 8.0, 3.0, 9.0});
    p_pad_default->set_show_end_dot(true);
    auto p_pad_roomy = small_spark({1.0, 5.0, 2.0, 8.0, 3.0, 9.0});
    p_pad_roomy->set_show_end_dot(true);
    p_pad_roomy->set_padding(au::EdgeInsets{.left = 8.0F, .top = 12.0F, .right = 8.0F, .bottom = 12.0F});
    props.push_back(
        demo_prop_label("padding: compact default vs EdgeInsets{8,12,8,12} keeps peaks and end dot away from edges"));
    props.emplace_back(au::Row{demo_prop_specimen("compact padding", au::Node{p_pad_default}),
                               demo_prop_specimen("padding top/bottom=12", au::Node{p_pad_roomy})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages: dashboard cards.
    struct Metric {
        std::string name;
        std::string unit;
        std::vector<double> history;
        std::shared_ptr<au::Sparkline> spark;
        std::shared_ptr<au::Text> title;
    };
    std::vector<Metric> metrics;
    metrics.push_back(Metric{.name = "CPU", .unit = "%", .history = {20.0, 26.0, 24.0, 31.0, 29.0}});
    metrics.push_back(Metric{.name = "Memory", .unit = "MB", .history = {120.0, 124.0, 128.0, 132.0, 136.0}});
    metrics.push_back(Metric{.name = "Latency", .unit = "ms", .history = {18.0, 22.0, 16.0, 25.0, 21.0}});
    auto fmt_metric = [](const Metric &m) -> std::string {
        return m.name + " " + std::to_string(static_cast<int>(m.history.back())) + " " + m.unit +
               " (samples=" + std::to_string(m.history.size()) + ")";
    };
    auto cards = std::make_shared<au::Row>();
    for (std::size_t i = 0; i < metrics.size(); ++i) {
        auto &m = metrics[i];
        m.spark = std::make_shared<au::Sparkline>(au::SparklineProps().set_values(m.history));
        m.spark->set_show_end_dot(true);
        m.spark->set_modifier(au::Modifier{}.width(190.0F).height(40.0F));
        if (i == 0) {
            m.spark->set_color(pal::AURORA_OK);
        }
        m.title = std::make_shared<au::Text>(au::LocalizedString{fmt_metric(m)});
        auto card = std::make_shared<au::Column>();
        card->set_modifier(
            au::Modifier{}.padding(8.0F).background(pal::AURORA_SURFACE, 6.0F).border(1.0F, pal::AURORA_BORDER));
        card->add(au::Node{m.title});
        card->add(au::Node{m.spark});
        cards->add(au::Node{std::shared_ptr<au::Widget>(card)});
    }
    cards->set_gap(8.0F);
    auto append_sample = std::make_shared<au::Button>(au::ButtonProps().set_label("append one sample to all cards"));
    append_sample->on_click = [metrics]() mutable -> void {
        static int tick = 0;
        ++tick;
        for (std::size_t i = 0; i < metrics.size(); ++i) {
            auto &m = metrics[i];
            const double delta = i == 0 ? (((tick % 4) * 3.0) - 2.0) : (i == 1 ? 4.0 : (((tick % 3) * 5.0) - 4.0));
            m.history.push_back(std::max(1.0, m.history.back() + delta));
            if (m.history.size() > 12) {
                m.history.erase(m.history.begin());
            }
            m.spark->set_values(m.history);
            m.title->set_content(m.name + " " + std::to_string(static_cast<int>(m.history.back())) + " " + m.unit +
                                 " (samples=" + std::to_string(m.history.size()) + ")");
        }
    };
    auto status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"CPU color=green width=2 end_dot=true dot_radius default padding=default"});
    auto live_cpu = metrics[0].spark;
    auto b_color = std::make_shared<au::Button>(au::ButtonProps().set_label("cycle CPU color green/red/default"));
    b_color->on_click = [live_cpu, status]() -> void {
        static int c = 0;
        ++c;
        if (c % 3 == 0) {
            live_cpu->set_color(pal::AURORA_OK);
        } else if (c % 3 == 1) {
            live_cpu->set_color(pal::AURORA_DANGER);
        } else {
            live_cpu->set_color(pal::AURORA_PRIMARY);
        }
        status->set(au::LocalizedString{"CPU color cycled green -> red -> primary (status coloring driven by trend)"});
    };
    auto b_width = std::make_shared<au::Button>(au::ButtonProps().set_label("CPU line_width 1/3"));
    b_width->on_click = [live_cpu, status]() -> void {
        static bool thick = false;
        thick = !thick;
        live_cpu->set_line_width(thick ? 3.0F : 1.0F);
        status->set(au::LocalizedString{std::string{"CPU line_width="} + (thick ? "3" : "1")});
    };
    auto b_dot = std::make_shared<au::Button>(au::ButtonProps().set_label("CPU toggle show_end_dot"));
    b_dot->on_click = [live_cpu, status]() -> void {
        static bool on = true;
        on = !on;
        live_cpu->set_show_end_dot(on);
        status->set(au::LocalizedString{std::string{"CPU show_end_dot="} + (on ? "true" : "false")});
    };
    auto b_radius = std::make_shared<au::Button>(au::ButtonProps().set_label("CPU dot_radius 2/6"));
    b_radius->on_click = [live_cpu, status]() -> void {
        static bool big = false;
        big = !big;
        live_cpu->set_dot_radius(big ? 6.0F : 2.0F);
        status->set(au::LocalizedString{std::string{"CPU dot_radius="} + (big ? "6" : "2")});
    };
    auto b_pad = std::make_shared<au::Button>(au::ButtonProps().set_label("CPU padding toggle top/bottom 12"));
    b_pad->on_click = [live_cpu, status]() -> void {
        static bool roomy = false;
        roomy = !roomy;
        live_cpu->set_padding(roomy ? au::EdgeInsets{.left = 8.0F, .top = 12.0F, .right = 8.0F, .bottom = 12.0F}
                                    : au::EdgeInsets{});
        status->set(au::LocalizedString{std::string{"CPU padding top/bottom="} + (roomy ? "12" : "0")});
    };

    // Flat / single spike / monotonic comparison.
    auto flat_card = small_spark({5.0, 5.0, 5.0, 5.0, 5.0}, 180.0F, 36.0F);
    auto spike_card = small_spark({3.0, 3.0, 3.0, 14.0, 3.0, 3.0}, 180.0F, 36.0F);
    spike_card->set_color(pal::AURORA_DANGER);
    auto mono_card = small_spark({1.0, 2.0, 3.0, 4.0, 5.0, 6.0}, 180.0F, 36.0F);
    mono_card->set_color(pal::AURORA_OK);
    au::Node linkages_body =
        demo_group({demo_prop_label("Dashboard cards: append sample pushes each metric value and updates its Sparkline "
                                    "plus title number; show_end_dot marks newest sample"),
                    au::Node{append_sample}, au::Node{cards},
                    demo_prop_label("Style toggles operate on CPU card's Sparkline; watch color fallback, width, end "
                                    "dot, dot radius and padding"),
                    au::Row{au::Node{b_color}, au::Node{b_width}, au::Node{b_dot}, au::Node{b_radius}, au::Node{b_pad}},
                    au::Text{au::TextProps().set_content(*status)},
                    demo_prop_label("Auto-scale edge cases: flat horizontal, single spike, monotonic increasing"),
                    au::Row{demo_prop_specimen("flat", au::Node{flat_card}),
                            demo_prop_specimen("single spike", au::Node{spike_card}),
                            demo_prop_specimen("monotonic increasing", au::Node{mono_card})}},
                   6.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Sparkline · Aurora Demo", 420.0F, 360.0F, "sparkline");
}
