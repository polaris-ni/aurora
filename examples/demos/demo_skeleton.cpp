// Skeleton widget demo (three sections):
//   1 Default    - default skeleton strip (width fills, height 16).
//   2 Properties - size pairs via set_size, color/highlight theme fallback, duration 0.8/2.5.
//   3 Linkages   - loading-to-content replacement, speed/contrast pairs, theme fallback.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Column default_box{au::Skeleton{}};
    default_box.set_modifier(au::Modifier{}.width(300.0F));
    au::Node default_body = au::Column{
        GradientTitle{"Skeleton widget"},
        gap(12),
        au::Column{au::Text{"default Skeleton() (width fills container, height 16)"}, au::Node{std::move(default_box)}},
    };

    // =================== 2 Properties ===================
    const auto skeleton = [](float w, float h, auto &&configure) -> au::Node {
        au::Skeleton s;
        s.set_size(au::Size{.width = w, .height = h});
        configure(s);
        return au::Node{std::move(s)};
    };
    const auto plain = [](au::Skeleton &) -> void {};

    std::vector<au::Node> props;
    props.push_back(demo_prop_specimen(
        "width/height via set_size(Size): title 160x20 | body 260x14 | avatar 48x48 | default",
        au::Column{
            au::Row{skeleton(160.0F, 20.0F, plain), skeleton(260.0F, 14.0F, plain), skeleton(48.0F, 48.0F, plain)},
            au::Node{au::Skeleton{}}}));

    props.push_back(
        demo_prop_pair("color: inherited (theme surface_variant) / explicit slate", skeleton(180.0F, 18.0F, plain),
                       skeleton(180.0F, 18.0F, [](au::Skeleton &s) { s.set_color(au::Color{148, 163, 184}); })));

    props.push_back(demo_prop_pair(
        "highlight: inherited (theme surface_container_lowest) / explicit white", skeleton(180.0F, 18.0F, plain),
        skeleton(180.0F, 18.0F, [](au::Skeleton &s) { s.set_highlight(au::Color{255, 255, 255}); })));

    props.push_back(
        demo_prop_specimen("duration: 0.8s (fast) | 2.5s (slow); per-frame shimmer visible in interactive window",
                           au::Row{skeleton(140.0F, 18.0F, [](au::Skeleton &s) { s.set_duration(0.8); }),
                                   skeleton(140.0F, 18.0F, [](au::Skeleton &s) { s.set_duration(2.5); })}));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: loading skeleton group vs real content swap in place.
    auto loading = std::make_shared<au::State<bool>>(true);
    auto loaded = std::make_shared<au::State<bool>>(false);
    auto swap_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle loading / loaded"));
    swap_btn->on_click = [loading, loaded]() -> void {
        const bool next = !loading->get();
        loading->set(next);
        loaded->set(!next);
    };
    auto article_skeleton = [](float h) -> au::Node {
        au::Skeleton s;
        s.set_size(au::Size{.width = 0.0F, .height = h});
        return au::Node{std::move(s)};
    };
    au::Column skeleton_group{
        au::Row{au::Node{au::Skeleton{au::Size{.width = 48.0F, .height = 48.0F}}},
                au::Column{article_skeleton(18.0F), article_skeleton(14.0F)}},
        article_skeleton(14.0F),
        article_skeleton(14.0F),
    };
    skeleton_group.set_modifier(au::Modifier{}.width(280.0F));
    au::Column real_group{
        au::Row{au::Text{"[AVATAR]"}, au::Column{au::Text{"Article title"}, au::Text{"Author / 2026-12-31"}}},
        au::Text{"First line of the loaded article body."},
        au::Text{"Second line keeps similar width to the skeleton."},
    };
    real_group.set_modifier(au::Modifier{}.width(280.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("loading skeleton group x State<bool> swap x loaded article content"), au::Node{swap_btn},
         au::Show{*loading, au::Node{std::move(skeleton_group)}}, au::Show{*loaded, au::Node{std::move(real_group)}}},
        8.0F));

    // Linkage 2: speed and contrast pairs.
    au::Node soft = skeleton(160.0F, 20.0F, [](au::Skeleton &s) {
        s.set_duration(2.5).set_color(au::Color{226, 232, 240}).set_highlight(au::Color{248, 250, 252});
    });
    au::Node strong = skeleton(160.0F, 20.0F, [](au::Skeleton &s) {
        s.set_duration(0.8).set_color(au::Color{30, 41, 59}).set_highlight(au::Color{250, 204, 21});
    });
    linkages.push_back(demo_group(
        {demo_prop_label("duration x color/highlight contrast pairs: soft slow (2.5s) vs strong fast (0.8s)"),
         au::Row{demo_prop_specimen("soft / slow", std::move(soft)),
                 demo_prop_specimen("strong / fast", std::move(strong))}},
        8.0F));

    // Linkage 3: theme fallback follows ThemeProvider.
    auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
    auto theme_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle light / dark theme"));
    theme_btn->on_click = [theme_state]() -> void {
        theme_state->set(theme_state->get().scheme == au::ColorScheme::Light ? au::Theme::dark() : au::Theme::light());
    };
    au::Node panel = au::ThemeProvider{
        *theme_state,
        au::Column{
            au::Row{demo_prop_specimen("inherited", skeleton(140.0F, 18.0F, plain)),
                    demo_prop_specimen("explicit", skeleton(140.0F, 18.0F,
                                                            [](au::Skeleton &s) {
                                                                s.set_color(au::Color{30, 41, 59})
                                                                    .set_highlight(au::Color{250, 204, 21});
                                                            }))},
            au::Text{au::TextProps().set_content(au::LocalizedString{"inherited follows theme base/highlight"})}}};
    linkages.push_back(
        demo_group({demo_prop_label("ThemeProvider switch x inherited skeleton colors vs explicit fixed colors"),
                    au::Node{theme_btn}, std::move(panel)},
                   8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);
    swap_btn.reset();
    theme_btn.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Skeleton · Aurora Demo", 640.0F, 520.0F, "skeleton");
}
