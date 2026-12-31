// Placeholder widget demo (three sections):
//   1 Default    - default fallback placeholder.
//   2 Properties - message, background/border/text colors (inherited vs explicit).
//   3 Linkages   - empty/loading/error state switch, theme fallback, short/long message layout.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"Placeholder widget"}, gap(12), au::Placeholder{}, gap(8), au::Placeholder{"Content unavailable"},
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(demo_prop_specimen("message: default (empty -> '(placeholder)') | explicit",
                                       au::Row{au::Placeholder{}, au::Placeholder{"Failed to load preview"}}));

    props.push_back(demo_prop_pair(
        "background_color: inherited (theme surface) / explicit pale yellow", au::Placeholder{"inherited"},
        au::Node{std::move(au::Placeholder{"explicit"}.set_background_color(au::Color{254, 249, 195}))}));

    props.push_back(
        demo_prop_pair("border_color: inherited (theme error) / explicit blue", au::Placeholder{"inherited"},
                       au::Node{std::move(au::Placeholder{"explicit"}.set_border_color(au::Color{37, 99, 235}))}));

    props.push_back(demo_prop_pair(
        "text_color: inherited (theme on_surface_variant) / explicit purple", au::Placeholder{"inherited"},
        au::Node{std::move(au::Placeholder{"explicit"}.set_text_color(au::Color{126, 34, 206}))}));

    props.push_back(demo_prop_specimen("all colors explicit (combined)",
                                       au::Node{std::move(au::Placeholder{"Custom fallback box"}
                                                              .set_background_color(au::Color{240, 253, 244})
                                                              .set_border_color(au::Color{22, 163, 74})
                                                              .set_text_color(au::Color{21, 128, 61}))}));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: state machine loading/empty/error -> placeholder message + reload back to content.
    auto loading = std::make_shared<au::State<bool>>(false);
    auto empty = std::make_shared<au::State<bool>>(true);
    auto error = std::make_shared<au::State<bool>>(false);
    auto loaded = std::make_shared<au::State<bool>>(false);
    auto state_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"state = empty"});
    const auto set_state = [loading, empty, error, loaded, state_label](const char *name) -> void {
        loading->set(std::string{name} == "loading");
        empty->set(std::string{name} == "empty");
        error->set(std::string{name} == "error");
        loaded->set(false);
        state_label->set(au::LocalizedString{std::string{"state = "} + name});
    };
    auto btn_loading = std::make_shared<au::Button>(au::ButtonProps().set_label("loading"));
    btn_loading->on_click = [set_state]() -> void { set_state("loading"); };
    auto btn_empty = std::make_shared<au::Button>(au::ButtonProps().set_label("empty"));
    btn_empty->on_click = [set_state]() -> void { set_state("empty"); };
    auto btn_error = std::make_shared<au::Button>(au::ButtonProps().set_label("error"));
    btn_error->on_click = [set_state]() -> void { set_state("error"); };
    auto btn_reload = std::make_shared<au::Button>(au::ButtonProps().set_label("reload -> content"));
    btn_reload->on_click = [loading, empty, error, loaded, state_label]() -> void {
        loading->set(false);
        empty->set(false);
        error->set(false);
        loaded->set(true);
        state_label->set(au::LocalizedString{"state = loaded (3 items shown below)"});
    };
    au::Node state_stage = au::Column{
        au::Row{demo_prop_label("loading / empty / error / reload"), au::Node{btn_loading}, au::Node{btn_empty},
                au::Node{btn_error}, au::Node{btn_reload}},
        au::Show{*loading, au::Placeholder{"Loading items..."}},
        au::Show{*empty, au::Placeholder{"No items found"}},
        au::Show{*error,
                 au::Node{std::move(au::Placeholder{"Failed to load"}.set_border_color(au::Color{220, 38, 38}))}},
        au::Show{*loaded, au::Text{au::TextProps().set_content(au::LocalizedString{"Item A | Item B | Item C"})}},
        au::Text{au::TextProps().set_content(*state_label)},
    };
    linkages.push_back(
        demo_group({demo_prop_label("loading/empty/error state flags x Show x Placeholder message/color x reload"),
                    std::move(state_stage)},
                   8.0F));

    // Linkage 2: ThemeProvider switch and inherited vs explicit.
    auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
    auto theme_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle light / dark theme"));
    theme_btn->on_click = [theme_state]() -> void {
        theme_state->set(theme_state->get().scheme == au::ColorScheme::Light ? au::Theme::dark() : au::Theme::light());
    };
    au::Node themes = au::ThemeProvider{
        *theme_state,
        au::Column{
            au::Row{
                demo_prop_specimen("inherited", au::Placeholder{"theme fallback"}),
                demo_prop_specimen("explicit", au::Node{std::move(au::Placeholder{"fixed colors"}
                                                                      .set_background_color(au::Color{254, 249, 195})
                                                                      .set_border_color(au::Color{202, 138, 4})
                                                                      .set_text_color(au::Color{133, 77, 14}))})},
            au::Text{au::TextProps().set_content(au::LocalizedString{"inherited follows theme; explicit stays fixed"})},
        },
    };
    linkages.push_back(
        demo_group({demo_prop_label("ThemeProvider light/dark switch x inherited vs explicit placeholder colors"),
                    au::Node{theme_btn}, std::move(themes)},
                   8.0F));

    // Linkage 3: short vs long message in a constrained box.
    au::Column box{au::Placeholder{
        "This is a much longer fallback message that should wrap or clip inside a constrained placeholder box."}};
    box.set_modifier(au::Modifier{}.width(240.0F));
    linkages.push_back(demo_group({demo_prop_label("short message vs long message inside width=240 constrained box"),
                                   au::Row{demo_prop_specimen("short", au::Placeholder{"No data"}),
                                           demo_prop_specimen("long", au::Node{std::move(box)})}},
                                  8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    btn_loading.reset();
    btn_empty.reset();
    btn_error.reset();
    btn_reload.reset();
    theme_btn.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Placeholder · Aurora Demo", 640.0F, 520.0F, "placeholder");
}
