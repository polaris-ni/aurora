// PerfOverlay widget demo (three sections):
//   1 Default    - HUD overlay bound to the global FrameStats over app content.
//   2 Properties - visible, show_counters, bind_frame_stats(custom vs singleton), stats_line1..5,
//                  fps_color/counters_color helpers.
//   3 Linkages   - live visible/show_counters toggles, custom vs global stats binding, synthetic
//                  frame recording updating lines and color thresholds.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto overlay_content(const std::string &text) -> au::Node {
    au::Column content{au::Text{text}, au::Text{"content behind the HUD stays visible when HUD is hidden"}};
    content.set_gap(4.0F);
    content.set_modifier(au::Modifier{}.padding(12.0F).background(au::Color{219, 234, 254}));
    return au::Node{std::move(content)};
}

auto boxed_overlay(std::shared_ptr<au::PerfOverlay> overlay) -> au::Node {
    auto host = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{std::move(overlay)}});
    host->set_modifier(au::Modifier{}.width(500.0F).height(176.0F).background(au::Color{241, 245, 249}));
    return au::Node{host};
}

auto overlay_box(au::PerfOverlay overlay) -> au::Node {
    au::Column host{au::Node{std::move(overlay)}};
    host.set_modifier(au::Modifier{}.width(500.0F).height(176.0F).background(au::Color{241, 245, 249}));
    return au::Node{std::move(host)};
}

auto make_custom_stats() -> std::shared_ptr<au::FrameStats> {
    auto stats = std::make_shared<au::FrameStats>();
    for (int i = 0; i < 48; ++i) {
        stats->record(i % 12 == 0 ? 0.034 : 0.014);
    }
    stats->record(0.045);
    stats->record(0.009);
    stats->record_phases(1.2, 2.4, 0.8);
    stats->record_wait(14.0);
    return stats;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::PerfOverlay default_overlay{overlay_content("Default PerfOverlay wraps app content")};
    au::Node default_body = au::Column{
        GradientTitle{"PerfOverlay widget"},
        gap(12),
        overlay_box(std::move(default_overlay)),
        demo_prop_label("default visible=true, show_counters=true, data from FrameStats::instance()"),
    };

    // =================== 2 Properties ===================
    auto custom_stats = make_custom_stats();
    std::vector<au::Node> props;

    au::PerfOverlay hidden_overlay{overlay_content("HUD hidden: content only")};
    hidden_overlay.set_visible(false);
    props.push_back(demo_prop_pair("visible: default true (HUD painted over content) / explicit false (content only)",
                                   overlay_box(au::PerfOverlay{overlay_content("HUD visible (default)")}),
                                   overlay_box(std::move(hidden_overlay))));

    au::PerfOverlay compact_overlay{overlay_content("show_counters=false: 3 lines")};
    compact_overlay.set_show_counters(false);
    props.push_back(
        demo_prop_pair("show_counters: default true (5 text rows) / explicit false (3 base rows, shorter panel)",
                       overlay_box(au::PerfOverlay{overlay_content("show_counters=true (default)")}),
                       overlay_box(std::move(compact_overlay))));

    const auto readback_line = [](bool visible, bool counters) -> std::string {
        return std::string("visible() = ") + (visible ? "true" : "false") +
               ", show_counters() = " + (counters ? "true" : "false");
    };
    au::PerfOverlay bound_overlay{overlay_content("bound to a local FrameStats sample")};
    bound_overlay.bind_frame_stats(custom_stats.get());
    props.push_back(
        demo_prop_pair("bind_frame_stats(const FrameStats*): nullptr -> global singleton / local sample stats",
                       overlay_box(au::PerfOverlay{overlay_content("default global FrameStats")}),
                       overlay_box(std::move(bound_overlay))));

    props.push_back(demo_prop_specimen(
        "bound_frame_stats() / visible() / show_counters() read back installed state: " + readback_line(true, true),
        au::Column{
            au::Text{au::PerfOverlay::stats_line1(*custom_stats)},
            au::Text{au::PerfOverlay::stats_line2(*custom_stats)},
            au::Text{au::PerfOverlay::stats_line3(*custom_stats)},
            au::Text{au::PerfOverlay::stats_line4()},
            au::Text{au::PerfOverlay::stats_line5()},
        }));

    const auto color_sample = [](const std::string &label, au::Color color) -> au::Column {
        return au::Column{
            au::Text{au::TextProps().set_content(au::LocalizedString{label}).set_color(color)},
            au::Text{au::TextProps().set_content(au::LocalizedString{label}).set_color(au::Color{255, 255, 255})}};
    };
    auto swatch1 = color_sample("fps_color(60.0) green", au::PerfOverlay::fps_color(60.0));
    swatch1.set_modifier(au::Modifier{}.padding(6.0F).background(au::PerfOverlay::fps_color(60.0)));
    auto swatch2 = color_sample("fps_color(45.0) amber", au::PerfOverlay::fps_color(45.0));
    swatch2.set_modifier(au::Modifier{}.padding(6.0F).background(au::PerfOverlay::fps_color(45.0)));
    auto swatch3 = color_sample("fps_color(20.0) red", au::PerfOverlay::fps_color(20.0));
    swatch3.set_modifier(au::Modifier{}.padding(6.0F).background(au::PerfOverlay::fps_color(20.0)));
    auto counters_swatch = color_sample("counters_color()", au::PerfOverlay::counters_color());
    counters_swatch.set_modifier(au::Modifier{}.padding(6.0F).background(au::Color{45, 55, 72}));
    props.push_back(demo_prop_specimen("fps_color(>=55 green / >=30 amber / else red) and counters_color() swatches",
                                       au::Row{au::Node{std::move(swatch1)}, au::Node{std::move(swatch2)},
                                               au::Node{std::move(swatch3)}, au::Node{std::move(counters_swatch)}}));

    au::Node props_body = demo_group(std::move(props), 12.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: live visible / show_counters toggles on a shared overlay.
    auto toggle_overlay = std::make_shared<au::PerfOverlay>(overlay_content("Live PerfOverlay toggles"));
    auto toggle_state = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"visible() = true, show_counters() = true"});
    const auto refresh_toggle_text = [toggle_overlay, toggle_state]() -> void {
        toggle_state->set(
            au::LocalizedString{std::string{"visible() = "} + (toggle_overlay->visible() ? "true" : "false") +
                                ", show_counters() = " + (toggle_overlay->show_counters() ? "true" : "false")});
    };
    auto vis_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle visible"));
    vis_btn->on_click = [toggle_overlay, refresh_toggle_text]() -> void {
        toggle_overlay->set_visible(!toggle_overlay->visible());
        refresh_toggle_text();
    };
    auto counters_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle show_counters"));
    counters_btn->on_click = [toggle_overlay, refresh_toggle_text]() -> void {
        toggle_overlay->set_show_counters(!toggle_overlay->show_counters());
        refresh_toggle_text();
    };
    linkages.push_back(demo_group(
        {demo_prop_label("set_visible(false) keeps the content; set_show_counters(false) shrinks panel to 3 rows"),
         au::Row{au::Node{vis_btn}, au::Node{counters_btn}}, au::Text{au::TextProps().set_content(*toggle_state)},
         boxed_overlay(toggle_overlay)},
        8.0F));

    // Linkage 2: bind custom vs global stats and observe bound_frame_stats().
    auto bind_overlay = std::make_shared<au::PerfOverlay>(overlay_content("switchable stats source"));
    bind_overlay->bind_frame_stats(custom_stats.get());
    auto bind_state =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"bound_frame_stats() = custom sample"});
    auto bind_custom = std::make_shared<au::Button>(au::ButtonProps().set_label("bind custom FrameStats"));
    bind_custom->on_click = [bind_overlay, bind_state, custom_stats]() -> void {
        bind_overlay->bind_frame_stats(custom_stats.get());
        bind_state->set(au::LocalizedString{"bound_frame_stats() = custom sample"});
    };
    auto bind_global = std::make_shared<au::Button>(au::ButtonProps().set_label("bind nullptr (global)"));
    bind_global->on_click = [bind_overlay, bind_state]() -> void {
        bind_overlay->bind_frame_stats(nullptr);
        bind_state->set(au::LocalizedString{"bound_frame_stats() = nullptr -> FrameStats::instance()"});
    };
    auto spike = std::make_shared<au::Button>(au::ButtonProps().set_label("record slow frame 45ms to custom"));
    spike->on_click = [custom_stats, bind_overlay]() -> void {
        custom_stats->record(0.045);
        bind_overlay->set_show_counters(true);  // mark_needs_paint; bound custom stats refresh on next paint
    };
    linkages.push_back(demo_group(
        {demo_prop_label("multi-window binding: bind_frame_stats(&custom) vs nullptr; live record refreshes panel"),
         au::Row{au::Node{bind_custom}, au::Node{bind_global}, au::Node{spike}},
         au::Text{au::TextProps().set_content(*bind_state)}, boxed_overlay(bind_overlay)},
        8.0F));

    // Linkage 3: recording synthetic frames drives stats_line1..5 and fps color thresholds.
    auto sim_stats = std::make_shared<au::FrameStats>();
    for (int i = 0; i < 30; ++i) {
        sim_stats->record(0.016);
    }
    auto sim_overlay = std::make_shared<au::PerfOverlay>(overlay_content("synthetic FrameStats recording"));
    sim_overlay->bind_frame_stats(sim_stats.get());
    auto sim_line =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{au::PerfOverlay::stats_line1(*sim_stats)});
    auto sim_color = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"fps_color = green"});
    auto sim_fast = std::make_shared<au::Button>(au::ButtonProps().set_label("record 8ms frame"));
    auto sim_slow = std::make_shared<au::Button>(au::ButtonProps().set_label("record 50ms frame"));
    const auto refresh_sim = [sim_stats, sim_overlay, sim_line, sim_color]() -> void {
        sim_line->set(au::LocalizedString{au::PerfOverlay::stats_line1(*sim_stats)});
        const double fps = sim_stats->fps();
        const char *name = fps >= 55.0 ? "green" : fps >= 30.0 ? "amber" : "red";
        sim_color->set(au::LocalizedString{std::string{"fps = "} + std::to_string(static_cast<int>(fps)) +
                                           ", fps_color = " + name});
        sim_overlay->set_show_counters(sim_overlay->show_counters());
    };
    // Slow down many frames to cross the 30 FPS threshold.
    sim_slow->on_click = [sim_stats, refresh_sim]() -> void {
        for (int i = 0; i < 12; ++i) {
            sim_stats->record(0.050);
        }
        refresh_sim();
    };
    sim_fast->on_click = [sim_stats, refresh_sim]() -> void {
        for (int i = 0; i < 32; ++i) {
            sim_stats->record(0.008);
        }
        refresh_sim();
    };
    linkages.push_back(
        demo_group({demo_prop_label("FrameStats::record() feeds stats_line1..5 and fps_color() thresholds (55/30)"),
                    au::Row{au::Node{sim_fast}, au::Node{sim_slow}}, au::Text{au::TextProps().set_content(*sim_line)},
                    au::Text{au::TextProps().set_content(*sim_color)}, boxed_overlay(sim_overlay)},
                   8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    toggle_overlay.reset();
    toggle_state.reset();
    vis_btn.reset();
    counters_btn.reset();
    bind_overlay.reset();
    bind_state.reset();
    bind_custom.reset();
    bind_global.reset();
    spike.reset();
    sim_overlay.reset();
    sim_line.reset();
    sim_color.reset();
    sim_fast.reset();
    sim_slow.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "PerfOverlay · Aurora Demo", 660.0F, 540.0F, "perf_overlay");
}
