// PullToRefresh demo (three sections):
//   1 Default    - original Chinese instruction status, 30-row scroll and 900ms refresh flow preserved.
//   2 Properties - PullToRefreshProps threshold 24 vs 120; max_pull 60 vs 220; indicator_color / band_color /
//                  refreshing_text_color explicit vs theme fallback; construction props object vs chain setters.
//   3 Linkages   - threshold x max_pull x colors interactive pulls with on_refresh -> Scheduler 600ms ->
//   finish_refresh;
//                  shared status/count; manual finish_refresh() fallback.
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/application.h"
#include "aurora/app/scheduler.h"
#include "aurora/widget/pull_to_refresh.h"
#include "demo_common.h"

namespace {

auto short_scroll(const std::string &prefix) -> au::Node {
    std::vector<au::Node> rows;
    for (int i = 0; i < 8; ++i) {
        au::Text line{au::LocalizedString{prefix + " item " + std::to_string(i)}};
        line.set_modifier(
            au::Modifier{}.padding(5.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
        rows.emplace_back(std::move(line));
    }
    au::Scroll scroll{au::Node{au::Column(std::move(rows))}};
    scroll.set_modifier(au::Modifier{}.size(250.0F, 110.0F));
    return au::Node{std::move(scroll)};
}

auto make_pull(float threshold, float max_pull, bool colors) -> std::shared_ptr<au::PullToRefresh> {
    au::PullToRefreshProps props;
    props.set_threshold(threshold);
    props.set_max_pull(max_pull);
    if (colors) {
        props.set_indicator_color(pal::AURORA_ACCENT);
        props.set_band_color(pal::AURORA_PRIMARY_SOFT);
        props.set_refreshing_text_color(pal::AURORA_WARN);
    }
    auto pull = std::make_shared<au::PullToRefresh>(short_scroll("row"), std::move(props));
    pull->set_modifier(au::Modifier{}.size(270.0F, 130.0F).border(1.0F, pal::AURORA_BORDER));
    return pull;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original pull-to-refresh demo preserved.
    auto status = std::make_shared<au::State<au::LocalizedString>>(
        // CJK-LITERAL: on-screen-demo - painted window text, not console output
        au::LocalizedString{"拖拽或滚轮上滚到列表顶部继续下拉 → 松手刷新"});
    std::vector<au::Node> rows;
    for (int i = 0; i < 30; ++i) {
        au::Text line{au::LocalizedString{"item " + std::to_string(i)}};
        line.set_modifier(
            au::Modifier{}.padding(6.0F).background(pal::AURORA_SURFACE).border(1.0F, pal::AURORA_BORDER));
        rows.emplace_back(std::move(line));
    }
    au::Scroll scroll{au::Node{au::Column(std::move(rows))}};
    scroll.set_modifier(au::Modifier{}.size(340.0F, 240.0F));
    auto pull = std::make_shared<au::PullToRefresh>(au::Node{std::move(scroll)});
    pull->set_modifier(au::Modifier{}.border(1.0F, pal::AURORA_BORDER));
    std::weak_ptr<au::PullToRefresh> const weak_pull = pull;
    pull->on_refresh([status, weak_pull]() -> void {
        // CJK-LITERAL: on-screen-demo - painted window text, not console output
        status->set(au::LocalizedString{"刷新中…（异步取数）"});
        auto finish = [status, weak_pull]() -> void {
            if (const auto p = weak_pull.lock()) {
                p->finish_refresh();
            }
            // CJK-LITERAL: on-screen-demo - painted window text, not console output
            status->set(au::LocalizedString{"刷新完成，可再次下拉"});
        };
        if (auto *sch = au::Scheduler::current()) {
            (void)sch->set_timeout(std::chrono::milliseconds(900), finish);
        } else {
            finish();
        }
    });
    au::Text status_line{au::TextProps().set_content(*status)};
    au::Column original{
        GradientTitle{"PullToRefresh"}, gap(12), std::move(status_line), gap(8), Card{au::Node{pull}},
    };
    au::Node default_body = Card{std::move(original)};

    // 2 Properties.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("threshold (dp): 24 (triggers with short pull, easy) vs 120 (requires long pull past half "
                        "max_pull); both draggable in running app"));
    props.emplace_back(
        au::Row{demo_prop_specimen("threshold=24 max_pull=120", au::Node{make_pull(24.0F, 120.0F, false)}),
                demo_prop_specimen("threshold=120 max_pull=240", au::Node{make_pull(120.0F, 240.0F, false)})});
    props.push_back(
        demo_prop_label("max_pull (dp): rubber-band upper bound 60 (firm, small travel) vs 220 (deep stretch); set via "
                        "PullToRefreshProps or set_max_pull chain"));
    props.emplace_back(
        au::Row{demo_prop_specimen("max_pull=60 threshold=30", au::Node{make_pull(30.0F, 60.0F, false)}),
                demo_prop_specimen("max_pull=220 threshold=110", au::Node{make_pull(110.0F, 220.0F, false)})});
    props.push_back(demo_prop_label(
        "indicator_color / band_color / refreshing_text_color: theme fallback vs explicit accent/soft/amber; apply via "
        "set_indicator_color / set_band_color / set_refreshing_text_color"));
    props.emplace_back(au::Row{demo_prop_specimen("theme fallback colors", au::Node{make_pull(40.0F, 120.0F, false)}),
                               demo_prop_specimen("explicit indicator=accent band=primary_soft text=warn",
                                                  au::Node{make_pull(40.0F, 120.0F, true)})});
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages: custom props + shared status + async finish.
    auto link_status = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"pull down at top to refresh (threshold=32)"});
    auto refresh_count = std::make_shared<int>(0);
    au::PullToRefreshProps link_props;
    link_props.set_threshold(32.0F);
    link_props.set_max_pull(140.0F);
    link_props.set_indicator_color(pal::AURORA_ACCENT);
    link_props.set_band_color(pal::AURORA_PRIMARY_SOFT);
    link_props.set_refreshing_text_color(pal::AURORA_WARN);
    auto link_pull = std::make_shared<au::PullToRefresh>(short_scroll("refreshable"), std::move(link_props));
    link_pull->set_modifier(au::Modifier{}.size(300.0F, 150.0F).border(1.0F, pal::AURORA_BORDER));
    std::weak_ptr<au::PullToRefresh> weak_link = link_pull;
    link_pull->on_refresh([link_status, refresh_count, weak_link]() -> void {
        ++(*refresh_count);
        link_status->set(au::LocalizedString{"refreshing... count=" + std::to_string(*refresh_count)});
        auto finish = [link_status, refresh_count, weak_link]() -> void {
            if (const auto p = weak_link.lock()) {
                p->finish_refresh();
            }
            link_status->set(au::LocalizedString{"refresh finished; count=" + std::to_string(*refresh_count)});
        };
        if (auto *sch = au::Scheduler::current()) {
            (void)sch->set_timeout(std::chrono::milliseconds(600), finish);
        } else {
            finish();
        }
    });
    auto manual_finish = std::make_shared<au::Button>(au::ButtonProps().set_label("finish_refresh()"));
    manual_finish->on_click = [weak_link]() -> void {
        if (const auto p = weak_link.lock()) {
            p->finish_refresh();
        }
    };
    auto threshold_toggle = std::make_shared<au::Button>(au::ButtonProps().set_label("set_threshold 120"));
    threshold_toggle->on_click = [link_pull]() -> void { link_pull->set_threshold(120.0F); };
    auto threshold_reset = std::make_shared<au::Button>(au::ButtonProps().set_label("set_threshold 32"));
    threshold_reset->on_click = [link_pull]() -> void { link_pull->set_threshold(32.0F); };
    au::Node linkages_body = demo_group(
        {demo_prop_label(
             "PullToRefresh interactive linkage: on_refresh fires only when pull distance >= threshold; Scheduler "
             "600ms later finish_refresh collapses indicator; status + count update; threshold can change at runtime"),
         au::Text{au::TextProps().set_content(*link_status)},
         au::Row{au::Node{manual_finish}, au::Node{threshold_toggle}, au::Node{threshold_reset}},
         Card{au::Node{link_pull}}},
        8.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "PullToRefresh · Aurora Demo", 520.0F, 420.0F, "pull_to_refresh");
}
