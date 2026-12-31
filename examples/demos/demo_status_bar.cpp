// StatusBar widget demo (three sections):
//   1 Default    - status bar with trailing right-aligned item and default height/padding.
//   2 Properties - bar_height, gap, padding, background_color, divider_thickness, divider_color fallback.
//   3 Linkages   - editor shell live cursor readout, live height/padding + theme swap, divider thickness/color.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto divider_thickness_at(int index) -> float {
    switch (index) {
        case 0:
            return 0.0F;
        case 1:
            return 2.0F;
        default:
            return 6.0F;
    }
}

auto status_text(const std::string &text) -> au::Node {
    return au::Text{au::TextProps().set_content(au::LocalizedString{text}).set_font_size(12.0F)};
}

template <typename Configure>
auto make_status(Configure configure) -> au::Node {
    au::StatusBar bar{status_text("Ready"), status_text("Ln 1, Col 1"), status_text("UTF-8")};
    configure(bar);
    au::Column box{au::Node{std::move(bar)}};
    box.set_modifier(au::Modifier{}.width(440.0F));
    return au::Node{std::move(box)};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"StatusBar widget"},
        gap(12),
        make_status([](au::StatusBar &) {}),
        demo_prop_label("default bar_height=28, gap=16, padding={16,2,16,10}, divider_thickness=0 (no line)"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(demo_prop_pair("bar_height: inherited (28) / explicit 48", make_status([](au::StatusBar &) {}),
                                   make_status([](au::StatusBar &bar) { bar.set_bar_height(48.0F); })));
    props.push_back(demo_prop_pair("gap between children: default 16 / explicit 40",
                                   make_status([](au::StatusBar &) {}),
                                   make_status([](au::StatusBar &bar) { bar.set_gap(40.0F); })));
    props.push_back(demo_prop_pair("padding EdgeInsets: default {16,2,16,10} / explicit {24,12,24,12}",
                                   make_status([](au::StatusBar &) {}), make_status([](au::StatusBar &bar) {
                                       bar.set_padding(au::EdgeInsets{
                                           .left = 24.0F, .top = 12.0F, .right = 24.0F, .bottom = 12.0F});
                                   })));
    props.push_back(demo_prop_pair(
        "background_color: inherited (theme surface) / explicit pale blue", make_status([](au::StatusBar &) {}),
        make_status([](au::StatusBar &bar) { bar.set_background_color(au::Color{219, 234, 254}); })));
    props.push_back(demo_prop_pair("divider_thickness: default 0 (no line) / explicit 4 (top edge)",
                                   make_status([](au::StatusBar &) {}),
                                   make_status([](au::StatusBar &bar) { bar.set_divider_thickness(4.0F); })));
    props.push_back(demo_prop_pair(
        "divider_color with divider_thickness=2: inherited (theme outline_variant) / explicit amber",
        make_status([](au::StatusBar &bar) { bar.set_divider_thickness(2.0F); }), make_status([](au::StatusBar &bar) {
            bar.set_divider_thickness(2.0F);
            bar.set_divider_color(au::Color{217, 119, 6});
        })));
    props.push_back(demo_prop_specimen("multiple children: left group flows with gap, trailing item right-aligned",
                                       make_status([](au::StatusBar &bar) {
                                           bar.set_gap(8.0F);
                                           bar.set_divider_thickness(1.0F);
                                       })));

    au::Node props_body = demo_group(std::move(props), 12.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: editor shell with reactive cursor position and live message.
    auto line = std::make_shared<au::State<int>>(1);
    auto message = std::make_shared<au::State<int>>(0);
    static constexpr const char *MESSAGES[] = {"Ready", "Saved", "Modified", "Running tests"};
    const auto cursor_label = au::computed([line]() -> au::LocalizedString {
        return au::LocalizedString{"Ln " + std::to_string(line->get()) + ", Col 7"};
    });
    const auto message_label = au::computed([message]() -> au::LocalizedString {
        return au::LocalizedString{MESSAGES[static_cast<std::size_t>(message->get() % 4)]};
    });
    auto next_line = std::make_shared<au::Button>(au::ButtonProps().set_label("next line"));
    next_line->on_click = [line]() -> void { line->set(line->get() + 1); };
    auto next_message = std::make_shared<au::Button>(au::ButtonProps().set_label("cycle message"));
    next_message->on_click = [message]() -> void { message->set(message->get() + 1); };
    au::StatusBar editor_bar{
        au::Text{au::TextProps().set_content(cursor_label).set_font_size(12.0F)},
        au::Text{au::TextProps().set_content(au::LocalizedString{"Spaces: 4"})},
        au::Text{au::TextProps().set_content(message_label).set_font_size(12.0F)},
    };
    editor_bar.set_divider_thickness(1.0F);
    editor_bar.set_gap(24.0F);
    auto editor_box = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{std::move(editor_bar)}});
    editor_box->set_modifier(au::Modifier{}.width(440.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("editor shell: computed State lines feed StatusBar children; tail stays right aligned"),
         au::Row{au::Node{next_line}, au::Node{next_message}}, au::Node{editor_box}},
        8.0F));
    next_line.reset();
    next_message.reset();

    // Linkage 2: live bar_height + padding, plus inherited Surface swapping with ThemeProvider.
    auto live_bar = std::make_shared<au::StatusBar>();
    live_bar->set_children({status_text("live StatusBar"), status_text("surface follows theme")});
    live_bar->set_bar_height(32.0F);
    live_bar->set_padding(au::EdgeInsets{.left = 16.0F, .top = 4.0F, .right = 16.0F, .bottom = 4.0F});
    auto compact = std::make_shared<bool>(false);
    auto height_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle compact 32 / 52"));
    height_btn->on_click = [compact, bar = live_bar.get()]() -> void {
        *compact = !(*compact);
        bar->set_bar_height(*compact ? 52.0F : 32.0F);
        bar->set_padding(*compact ? au::EdgeInsets{.left = 24.0F, .top = 14.0F, .right = 24.0F, .bottom = 12.0F}
                                  : au::EdgeInsets{.left = 16.0F, .top = 4.0F, .right = 16.0F, .bottom = 4.0F});
    };
    auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
    auto theme_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle light / dark theme"));
    theme_btn->on_click = [theme_state]() -> void {
        theme_state->set(theme_state->get().scheme == au::ColorScheme::Light ? au::Theme::dark() : au::Theme::light());
    };
    auto live_box = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{live_bar}});
    live_box->set_modifier(au::Modifier{}.width(440.0F));
    au::Node live_themed = au::ThemeProvider{*theme_state, au::Node{live_box}};
    linkages.push_back(
        demo_group({demo_prop_label("live set_bar_height + set_padding; inherited background follows ThemeProvider"),
                    au::Row{au::Node{height_btn}, au::Node{theme_btn}}, std::move(live_themed)},
                   8.0F));
    live_bar.reset();
    height_btn.reset();
    theme_btn.reset();
    live_box.reset();

    // Linkage 3: divider thickness 0/2/6 and explicit vs inherited divider color.
    auto div_bar = std::make_shared<au::StatusBar>();
    div_bar->set_children({status_text("divider_thickness"), status_text("0 / 2 / 6")});
    div_bar->set_padding(au::EdgeInsets{.left = 16.0F, .top = 8.0F, .right = 16.0F, .bottom = 8.0F});
    auto thickness_idx = std::make_shared<au::State<int>>(1);
    auto explicit_color = std::make_shared<au::State<bool>>(false);
    const auto thick_label = au::computed([thickness_idx, explicit_color]() -> au::LocalizedString {
        return au::LocalizedString{
            "divider_thickness = " + std::to_string(static_cast<int>(divider_thickness_at(thickness_idx->get()))) +
            ", divider_color = " + (explicit_color->get() ? "explicit amber" : "inherited")};
    });
    auto cycle_thickness = std::make_shared<au::Button>(au::ButtonProps().set_label("cycle divider_thickness"));
    cycle_thickness->on_click = [thickness_idx, bar = div_bar.get()]() -> void {
        const int next = (thickness_idx->get() + 1) % 3;
        thickness_idx->set(next);
        bar->set_divider_thickness(divider_thickness_at(next));
    };
    auto toggle_color = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle explicit divider_color"));
    toggle_color->on_click = [explicit_color, bar = div_bar.get()]() -> void {
        const bool next = !explicit_color->get();
        explicit_color->set(next);
        bar->set_divider_color(next ? au::Color{217, 119, 6} : au::Color{100, 116, 139});
    };
    div_bar->set_divider_thickness(divider_thickness_at(thickness_idx->get()));
    auto div_box = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{div_bar}});
    div_box->set_modifier(au::Modifier{}.width(440.0F));
    linkages.push_back(
        demo_group({demo_prop_label("divider_thickness=0 draws nothing; positive thickness reveals divider_color"),
                    au::Row{au::Node{cycle_thickness}, au::Node{toggle_color}},
                    au::Text{au::TextProps().set_content(thick_label)}, au::Node{div_box}},
                   8.0F));
    div_bar.reset();
    cycle_thickness.reset();
    toggle_color.reset();
    div_box.reset();
    thickness_idx.reset();
    explicit_color.reset();
    line.reset();
    message.reset();

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "StatusBar · Aurora Demo", 660.0F, 540.0F, "status_bar");
}
