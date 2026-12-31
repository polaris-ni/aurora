// Badge widget demo (three sections):
//   1 Default    - default Badge with count=5 on a text host.
//   2 Properties - count, badge_color, text_color (theme fallback pairs), host content.
//   3 Linkages   - slider-driven count, theme switch fallback vs explicit, host size overlay.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"Badge widget"},
        gap(12),
        au::Badge{5, au::Node{au::Text{"Inbox"}}},
        demo_prop_label("default Badge(count=5, Text host); count=0 hides the badge"),
    };

    // =================== 2 Properties ===================
    const auto host = [](const std::string &text) -> au::Node { return au::Node{au::Text{text}}; };
    const auto block_host = [](float w, float h, au::Color color) -> au::Node {
        au::Column col{au::Text{" "}};
        col.set_modifier(au::Modifier{}.width(w).height(h).background(color));
        return au::Node{std::move(col)};
    };
    const auto count_badge = [&host](int count) -> au::Node { return au::Node{au::Badge{count, host("Inbox")}}; };

    std::vector<au::Node> props;
    props.push_back(demo_prop_specimen("count: 0 (hidden) | 1 | 5 | 99",
                                       au::Row{count_badge(0), count_badge(1), count_badge(5), count_badge(99)}));

    props.push_back(
        demo_prop_pair("badge_color: inherited (theme error) / explicit teal", au::Badge{5, host("Inbox")},
                       au::Node{std::move(au::Badge{5, host("Inbox")}.set_badge_color(au::Color{13, 148, 136}))}));

    props.push_back(
        demo_prop_pair("text_color: inherited (theme on_error) / explicit yellow", au::Badge{5, host("Inbox")},
                       au::Node{std::move(au::Badge{5, host("Inbox")}.set_text_color(au::Color{254, 240, 138}))}));

    props.push_back(demo_prop_specimen("host content: Text | multi-line Column | fixed colored block",
                                       au::Row{
                                           au::Badge{3, host("Messages")},
                                           au::Badge{4, au::Node{au::Column{au::Text{"Alpha"}, au::Text{"Beta"}}}},
                                           au::Badge{7, block_host(48.0F, 32.0F, au::Color{219, 234, 254})},
                                       }));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: slider count -> Badge.set_count -> readout.
    auto live_badge = std::make_shared<au::Badge>(5, au::Node{au::Text{"Inbox"}});
    auto live_readout = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"count = 5"});
    auto live_slider = std::make_shared<au::Slider>();
    live_slider->set_range(0.0, 120.0);
    live_slider->set_value(5.0);
    live_slider->set_on_changed([live_badge, live_readout](double value) -> void {
        const int n = static_cast<int>(value);
        live_badge->set_count(n);
        live_readout->set(
            au::LocalizedString{"count = " + std::to_string(n) + (n == 0 ? " (hidden)" : " (badge visible)")});
    });
    linkages.push_back(demo_group(
        {demo_prop_label("count slider (0..120) x Badge.set_count x 0-hides-badge rule"),
         au::Row{au::Node{live_badge}, au::Node{live_slider}}, au::Text{au::TextProps().set_content(*live_readout)}},
        8.0F));

    // Linkage 2: ThemeProvider switch -> inherited follows while explicit stays fixed.
    auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
    auto theme_button = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle light / dark theme"));
    theme_button->on_click = [theme_state]() -> void {
        const bool is_light = theme_state->get().scheme == au::ColorScheme::Light;
        theme_state->set(is_light ? au::Theme::dark() : au::Theme::light());
    };
    au::Node themed_panel = au::ThemeProvider{
        *theme_state,
        au::Column{
            au::Row{
                demo_prop_specimen("inherited", au::Badge{9, host("Inbox")}),
                demo_prop_specimen("explicit", au::Node{std::move(au::Badge{9, host("Inbox")}
                                                                      .set_badge_color(au::Color{13, 148, 136})
                                                                      .set_text_color(au::Color{254, 240, 138}))}),
            },
            au::Text{au::TextProps().set_content(au::LocalizedString{"surface color follows ThemeProvider"})},
        },
    };
    linkages.push_back(
        demo_group({demo_prop_label("ThemeProvider light/dark switch x inherited vs explicit badge colors"),
                    au::Node{theme_button}, std::move(themed_panel)},
                   8.0F));

    // Linkage 3: host size variants with one shared count.
    auto host_badge_a = std::make_shared<au::Badge>(3, host("Inbox"));
    auto host_badge_b = std::make_shared<au::Badge>(3, au::Node{au::Text{"ICON"}});
    auto host_badge_c = std::make_shared<au::Badge>(3, block_host(28.0F, 28.0F, au::Color{224, 231, 250}));
    auto host_readout =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"host = text | count = 3"});
    auto count_a = std::make_shared<au::Button>(au::ButtonProps().set_label("count++ on all hosts"));
    count_a->on_click = [host_badge_a, host_badge_b, host_badge_c]() -> void {
        const int next = host_badge_a->count() + 1;
        host_badge_a->set_count(next);
        host_badge_b->set_count(next);
        host_badge_c->set_count(next);
    };
    auto host_swap = std::make_shared<au::Button>(au::ButtonProps().set_label("set host readout"));
    host_swap->on_click = [host_readout, host_badge_a]() -> void {
        host_readout->set(au::LocalizedString{"host = swapped | count = " + std::to_string(host_badge_a->count())});
    };
    linkages.push_back(demo_group(
        {demo_prop_label("host size variants (text / label / 28x28 block) x shared count overlay"),
         au::Row{au::Node{host_badge_a}, au::Node{host_badge_b}, au::Node{host_badge_c}},
         au::Row{au::Node{count_a}, au::Node{host_swap}}, au::Text{au::TextProps().set_content(*host_readout)}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    live_badge.reset();
    live_slider.reset();
    theme_button.reset();
    host_badge_a.reset();
    host_badge_b.reset();
    host_badge_c.reset();
    count_a.reset();
    host_swap.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Badge · Aurora Demo", 640.0F, 520.0F, "badge");
}
