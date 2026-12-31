// Theme tokens / ThemeExtensions / LayoutConventions demo (non-control, three sections):
//   1 Default    - Theme::defaults() + ThemeProvider standard controls + key token readout.
//   2 Options    - ColorRoles swatches with field names/RGBA; type_scale samples + spacing/shapes numbers; all six
//                  LayoutConventions fields and all enum alternatives; ThemeExtensions set/get/remove/clear on custom
//                  struct.
//   3 Combinations - AccentTokens type-safe injection via outer/inner ThemeProvider with fallback card + reactive
//                  remove/clear; live dialog_button_order(3)/dialog_title_alignment(2) preview;
//                  scrollbar_mode/focus_ring_style preview; menu_bar_placement vs PlatformCapabilities::native_menu_bar
//                  final placement readout.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/color.h"
#include "aurora/theming/theme.h"
#include "aurora/theming/theme_extension.h"
#include "aurora/widget/provider.h"
#include "aurora/window/platform.h"
#include "demo_common.h"

namespace {

struct AccentTokens {
    au::Color border = pal::AURORA_PRIMARY;
    float radius = 14.0F;
};

auto color_text(const au::Color &c) -> std::string {
    return "rgba(" + std::to_string(c.r) + "," + std::to_string(c.g) + "," + std::to_string(c.b) + "," +
           std::to_string(c.a) + ")";
}

class ColorSwatch : public au::Widget {
  public:
    ColorSwatch(std::string name, au::Color color) : name_(std::move(name)), color_(color) {}
    [[nodiscard]] auto type_name() const -> const char * override { return "ColorSwatch"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 210.0F, .height = 30.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext & /*ctx*/) -> void override {
        const float sw = 36.0F;
        p.fill_rounded_rect(au::Rect{.origin = b.origin, .size = au::Size{.width = sw, .height = b.size.height - 4.0F}},
                            4.0F, color_);
        p.draw_rect(au::Rect{.origin = b.origin, .size = au::Size{.width = sw, .height = b.size.height - 4.0F}},
                    pal::AURORA_BORDER);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + sw + 6.0F, .y = b.origin.y + 3.0F},
                             .size = au::Size{.width = b.size.width - sw - 6.0F, .height = 18.0F}},
                    name_ + " " + color_text(color_), au::Font{.size_pt = 11.0F}, pal::AURORA_TEXT);
    }

  private:
    std::string name_;
    au::Color color_;
};

class ExtensionCard : public au::Widget {
  public:
    explicit ExtensionCard(std::string caption) : caption_(std::move(caption)) {}
    [[nodiscard]] auto type_name() const -> const char * override { return "ExtensionCard"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 190.0F, .height = 74.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) -> void override {
        const auto *t = ctx.environment<au::Theme>();
        au::Color bg = pal::AURORA_SURFACE;
        au::Color fg = pal::AURORA_TEXT;
        au::Color border = pal::AURORA_BORDER;
        float radius = 6.0F;
        std::string token_state = "fallback (get<AccentTokens>()=nullptr)";
        if (t != nullptr) {
            bg = t->roles.surface_container_low;
            fg = t->roles.on_surface;
            border = t->roles.outline;
            radius = t->shapes.small;
            if (const auto *tok = t->extensions.get<AccentTokens>(); tok != nullptr) {
                border = tok->border;
                radius = tok->radius;
                token_state = "AccentTokens border=" + color_text(tok->border) +
                              " radius=" + std::to_string(static_cast<int>(tok->radius));
            }
        }
        p.fill_rounded_rect(b, radius, bg);
        p.draw_rounded_border(b, radius, 2.0F, border);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 10.0F, .y = b.origin.y + 10.0F},
                             .size = au::Size{.width = b.size.width - 20.0F, .height = 20.0F}},
                    caption_, au::Font{.size_pt = 12.0F}, fg);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 10.0F, .y = b.origin.y + 36.0F},
                             .size = au::Size{.width = b.size.width - 20.0F, .height = 30.0F}},
                    token_state, au::Font{.size_pt = 9.0F}, fg);
    }

  private:
    std::string caption_;
};

class DialogPreview : public au::Widget {
  public:
    explicit DialogPreview(std::string caption) : caption_(std::move(caption)) {}
    [[nodiscard]] auto type_name() const -> const char * override { return "DialogPreview"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 250.0F, .height = 112.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) -> void override {
        const auto *t = ctx.environment<au::Theme>();
        const auto conv = t != nullptr ? t->conventions : au::LayoutConventions{};
        p.fill_rounded_rect(b, 8.0F, pal::AURORA_SURFACE);
        p.draw_rect(b, pal::AURORA_BORDER);
        const bool centered = conv.dialog_title_alignment == au::DialogTitleAlignment::Centered;
        const float tw = 120.0F;
        const float tx = centered ? b.origin.x + ((b.size.width - tw) / 2.0F) : b.origin.x + 12.0F;
        p.draw_text(au::Rect{.origin = au::Point{.x = tx, .y = b.origin.y + 8.0F},
                             .size = au::Size{.width = tw, .height = 18.0F}},
                    caption_, au::Font{.size_pt = 12.0F}, pal::AURORA_TEXT);
        const float by = b.origin.y + b.size.height - 36.0F;
        auto draw_btn = [&p](float x, float y, const char *label) -> void {
            p.fill_rounded_rect(
                au::Rect{.origin = au::Point{.x = x, .y = y}, .size = au::Size{.width = 64.0F, .height = 24.0F}}, 4.0F,
                pal::AURORA_PRIMARY_SOFT);
            p.draw_text(au::Rect{.origin = au::Point{.x = x + 14.0F, .y = y + 4.0F},
                                 .size = au::Size{.width = 48.0F, .height = 16.0F}},
                        label, au::Font{.size_pt = 10.0F}, pal::AURORA_TEXT);
        };
        if (conv.dialog_button_order == au::DialogButtonOrder::AcceptFirst) {
            draw_btn(b.origin.x + 12.0F, by, "OK");
            draw_btn(b.origin.x + 84.0F, by, "Cancel");
        } else if (conv.dialog_button_order == au::DialogButtonOrder::AcceptLast) {
            draw_btn(b.origin.x + 12.0F, by, "Cancel");
            draw_btn(b.origin.x + 84.0F, by, "OK");
        } else {
            draw_btn(b.origin.x + b.size.width - 76.0F, by - 26.0F, "OK");
            draw_btn(b.origin.x + b.size.width - 76.0F, by + 2.0F, "Cancel");
        }
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 12.0F, .y = b.origin.y + 34.0F},
                             .size = au::Size{.width = b.size.width - 24.0F, .height = 30.0F}},
                    std::string{au::to_string(conv.dialog_button_order)} + " / " +
                        std::string{au::to_string(conv.dialog_title_alignment)},
                    au::Font{.size_pt = 9.0F}, pal::AURORA_MUTED);
    }

  private:
    std::string caption_;
};

class ScrollFocusPreview : public au::Widget {
  public:
    [[nodiscard]] auto type_name() const -> const char * override { return "ScrollFocusPreview"; }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 250.0F, .height = 110.0F});
    }
    auto on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) -> void override {
        const auto *t = ctx.environment<au::Theme>();
        const auto conv = t != nullptr ? t->conventions : au::LayoutConventions{};
        p.fill_rect(b, pal::AURORA_SURFACE);
        p.draw_rect(b, pal::AURORA_BORDER);
        const au::Rect field{.origin = au::Point{.x = b.origin.x + 12.0F, .y = b.origin.y + 12.0F},
                             .size = au::Size{.width = 180.0F, .height = 28.0F}};
        p.fill_rounded_rect(field, 4.0F, pal::AURORA_BG);
        if (conv.focus_ring_style == au::FocusRingStyle::Outline) {
            p.draw_rounded_border(field, 4.0F, 2.0F, pal::AURORA_PRIMARY);
        } else if (conv.focus_ring_style == au::FocusRingStyle::OuterGlow) {
            p.draw_rounded_border(field, 4.0F, 5.0F, pal::AURORA_PRIMARY.with_alpha(90));
            p.draw_rounded_border(field, 4.0F, 1.0F, pal::AURORA_PRIMARY);
        }
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 20.0F, .y = b.origin.y + 18.0F},
                             .size = au::Size{.width = 160.0F, .height = 16.0F}},
                    std::string{"focus_ring_style="} + std::string{au::to_string(conv.focus_ring_style)},
                    au::Font{.size_pt = 10.0F}, pal::AURORA_TEXT);
        const bool overlay = conv.scrollbar_mode == au::ScrollbarMode::Overlay;
        const au::Rect track{
            .origin = au::Point{.x = b.origin.x + (overlay ? b.size.width - 14.0F : b.size.width - 24.0F),
                                .y = b.origin.y + 48.0F},
            .size = au::Size{.width = overlay ? 8.0F : 14.0F, .height = 52.0F}};
        p.fill_rect(track, pal::AURORA_BORDER);
        const au::Rect thumb{
            .origin = au::Point{.x = track.origin.x + (overlay ? 1.0F : 3.0F), .y = track.origin.y + 6.0F},
            .size = au::Size{.width = overlay ? 6.0F : 8.0F, .height = 22.0F}};
        p.fill_rounded_rect(thumb, 3.0F, pal::AURORA_MUTED);
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 12.0F, .y = b.origin.y + 72.0F},
                             .size = au::Size{.width = 190.0F, .height = 16.0F}},
                    std::string{"scrollbar_mode="} + std::string{au::to_string(conv.scrollbar_mode)},
                    au::Font{.size_pt = 10.0F}, pal::AURORA_TEXT);
    }
};

auto swatch_node(const std::string &name, au::Color c) -> au::Node {
    return au::Node{std::make_shared<ColorSwatch>(name, c)};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    const auto defaults = au::Theme::defaults();
    auto def_label = au::Text{
        au::TextProps().set_content("Theme::defaults(): style=" + std::string{au::to_string(defaults.style)} +
                                    " scheme=" + std::string{au::to_string(defaults.scheme)} +
                                    " spacing.medium=" + std::to_string(static_cast<int>(defaults.spacing.medium)) +
                                    " shapes.small=" + std::to_string(static_cast<int>(defaults.shapes.small)))};
    au::Node def_content = au::Column{
        GradientTitle{"Theme tokens"},
        au::Text{"1 Default - Theme::defaults() visual tokens applied through ThemeProvider"},
        std::move(def_label),
        au::Button{au::ButtonProps().set_label("Default token button")},
        au::Text{"standard surface/text/primary/outline tokens drive this subtree"},
    };
    au::Node default_body = au::ThemeProvider{defaults, std::move(def_content)};

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("2 Options - ColorRoles swatches (field name + RGBA) from Theme::defaults()"));
    props.push_back(swatch_node("primary", defaults.roles.primary));
    props.push_back(swatch_node("on_primary", defaults.roles.on_primary));
    props.push_back(swatch_node("primary_container", defaults.roles.primary_container));
    props.push_back(swatch_node("secondary", defaults.roles.secondary));
    props.push_back(swatch_node("tertiary", defaults.roles.tertiary));
    props.push_back(swatch_node("error", defaults.roles.error));
    props.push_back(swatch_node("surface", defaults.roles.surface));
    props.push_back(swatch_node("surface_container", defaults.roles.surface_container));
    props.push_back(swatch_node("on_surface", defaults.roles.on_surface));
    props.push_back(swatch_node("outline", defaults.roles.outline));
    props.push_back(demo_prop_label("type_scale samples (15 steps; sample values) + spacing 7 steps + shapes 6 steps"));
    props.emplace_back(au::Text{
        au::TextProps()
            .set_content(
                "display_large=" + std::to_string(static_cast<int>(defaults.type_scale.display_large.size_pt)) + "pt")
            .set_font_size(defaults.type_scale.display_large.size_pt)});
    props.emplace_back(
        au::Text{au::TextProps()
                     .set_content("headline_medium=" +
                                  std::to_string(static_cast<int>(defaults.type_scale.headline_medium.size_pt)) + "pt")
                     .set_font_size(defaults.type_scale.headline_medium.size_pt)});
    props.emplace_back(au::Text{
        au::TextProps()
            .set_content("title_large=" + std::to_string(static_cast<int>(defaults.type_scale.title_large.size_pt)) +
                         "pt")
            .set_font_size(defaults.type_scale.title_large.size_pt)});
    props.emplace_back(au::Text{
        au::TextProps()
            .set_content("body_medium=" + std::to_string(static_cast<int>(defaults.type_scale.body_medium.size_pt)) +
                         "pt")
            .set_font_size(defaults.type_scale.body_medium.size_pt)});
    props.emplace_back(au::Text{
        au::TextProps()
            .set_content("label_small=" + std::to_string(static_cast<int>(defaults.type_scale.label_small.size_pt)) +
                         "pt")
            .set_font_size(defaults.type_scale.label_small.size_pt)});
    props.emplace_back(au::Text{"spacing: none=" + std::to_string(static_cast<int>(defaults.spacing.none)) +
                                " extra_small=" + std::to_string(static_cast<int>(defaults.spacing.extra_small)) +
                                " small=" + std::to_string(static_cast<int>(defaults.spacing.small)) +
                                " medium=" + std::to_string(static_cast<int>(defaults.spacing.medium)) +
                                " large=" + std::to_string(static_cast<int>(defaults.spacing.large)) +
                                " extra_large=" + std::to_string(static_cast<int>(defaults.spacing.extra_large)) +
                                " huge=" + std::to_string(static_cast<int>(defaults.spacing.huge))});
    props.emplace_back(au::Text{"shapes: none=" + std::to_string(static_cast<int>(defaults.shapes.none)) +
                                " extra_small=" + std::to_string(static_cast<int>(defaults.shapes.extra_small)) +
                                " small=" + std::to_string(static_cast<int>(defaults.shapes.small)) +
                                " medium=" + std::to_string(static_cast<int>(defaults.shapes.medium)) +
                                " large=" + std::to_string(static_cast<int>(defaults.shapes.large)) +
                                " extra_large=" + std::to_string(static_cast<int>(defaults.shapes.extra_large))});
    props.push_back(demo_prop_label("LayoutConventions all six fields + all enum alternatives"));
    props.emplace_back(au::Text{"dialog_button_order: AcceptFirst | AcceptLast | VerticalRightAligned (default " +
                                std::string{au::to_string(defaults.conventions.dialog_button_order)} + ")"});
    props.emplace_back(au::Text{"dialog_title_alignment: Leading | Centered (default " +
                                std::string{au::to_string(defaults.conventions.dialog_title_alignment)} + ")"});
    props.emplace_back(au::Text{"menu_bar_placement: InWindow | NativePreferred (default " +
                                std::string{au::to_string(defaults.conventions.menu_bar_placement)} + ")"});
    props.emplace_back(au::Text{"scrollbar_mode: Classic | Overlay (default " +
                                std::string{au::to_string(defaults.conventions.scrollbar_mode)} + ")"});
    props.emplace_back(au::Text{"focus_ring_style: Outline | OuterGlow | None (default " +
                                std::string{au::to_string(defaults.conventions.focus_ring_style)} + ")"});
    props.emplace_back(au::Text{"motion_scale: default " + std::to_string(defaults.conventions.motion_scale)});
    props.push_back(demo_prop_label(
        "ThemeExtensions set<T>/get<T>/remove<T>/reset = ThemeExtensions{} (type-safe value registry)"));
    auto ext_probe_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"ext probe: idle"});
    auto b_ext_probe = std::make_shared<au::Button>(au::ButtonProps().set_label("probe get/set/remove/clear"));
    b_ext_probe->on_click = [ext_probe_text]() -> void {
        au::Theme t = au::Theme::defaults();
        const bool before = t.extensions.get<AccentTokens>() != nullptr;
        t.extensions.set(AccentTokens{.border = pal::AURORA_ACCENT, .radius = 18.0F});
        const auto *p = t.extensions.get<AccentTokens>();
        const bool after_set = p != nullptr;
        const float rad = p != nullptr ? p->radius : 0.0F;
        const bool removed = t.extensions.remove<AccentTokens>();
        const bool after_remove = t.extensions.get<AccentTokens>() != nullptr;
        t.extensions.set(AccentTokens{});
        t.extensions = au::ThemeExtensions{};
        const bool after_clear = t.extensions.get<AccentTokens>() != nullptr;
        ext_probe_text->set(au::LocalizedString{"before=" + std::string{before ? "hit" : "nullptr"} +
                                                " after_set=" + std::string{after_set ? "hit" : "nullptr"} +
                                                " radius=" + std::to_string(static_cast<int>(rad)) +
                                                " remove_ret=" + (removed ? "true" : "false") +
                                                " after_remove=" + std::string{after_remove ? "hit" : "nullptr"} +
                                                " after_clear=" + std::string{after_clear ? "hit" : "nullptr"}});
    };
    props.emplace_back(b_ext_probe);
    props.emplace_back(au::Text{au::TextProps().set_content(*ext_probe_text)});
    au::Node props_body = demo_group(std::move(props), 5.0F);

    // 3 Combinations
    auto live_theme = std::make_shared<au::State<au::Theme>>(au::Theme::defaults());
    {
        auto t = live_theme->get();
        t.extensions.set(AccentTokens{.border = pal::AURORA_PRIMARY, .radius = 16.0F});
        live_theme->set(t);
    }
    auto convention_text = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{
        "conventions: dialog order=AcceptFirst, title=Leading, menu=InWindow, scroll=Classic, focus=Outline"});
    auto sync_conv = [live_theme, convention_text]() -> void {
        const auto c = live_theme->get().conventions;
        const bool native_ok = au::platform().capabilities().native_menu_bar;
        const std::string placement = c.menu_bar_placement == au::MenuBarPlacement::NativePreferred
                                          ? (native_ok ? "NativePreferred -> native menu bar (capability=true)"
                                                       : "NativePreferred -> in-window fallback (capability=false)")
                                          : "InWindow -> always drawn in window";
        convention_text->set(au::LocalizedString{
            "conventions: order=" + std::string{au::to_string(c.dialog_button_order)} +
            " title=" + std::string{au::to_string(c.dialog_title_alignment)} + " | scroll=" +
            std::string{au::to_string(c.scrollbar_mode)} + " focus=" + std::string{au::to_string(c.focus_ring_style)} +
            " | menu=" + std::string{au::to_string(c.menu_bar_placement)} + " => " + placement});
    };
    auto b_order = std::make_shared<au::Button>(au::ButtonProps().set_label("cycle dialog_button_order (3)"));
    b_order->on_click = [live_theme, sync_conv]() -> void {
        live_theme->update([](au::Theme t) -> au::Theme {
            if (t.conventions.dialog_button_order == au::DialogButtonOrder::AcceptFirst) {
                t.conventions.dialog_button_order = au::DialogButtonOrder::AcceptLast;
            } else if (t.conventions.dialog_button_order == au::DialogButtonOrder::AcceptLast) {
                t.conventions.dialog_button_order = au::DialogButtonOrder::VerticalRightAligned;
            } else {
                t.conventions.dialog_button_order = au::DialogButtonOrder::AcceptFirst;
            }
            return t;
        });
        sync_conv();
    };
    auto b_title = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle dialog_title_alignment (2)"));
    b_title->on_click = [live_theme, sync_conv]() -> void {
        live_theme->update([](au::Theme t) -> au::Theme {
            t.conventions.dialog_title_alignment =
                t.conventions.dialog_title_alignment == au::DialogTitleAlignment::Leading
                    ? au::DialogTitleAlignment::Centered
                    : au::DialogTitleAlignment::Leading;
            return t;
        });
        sync_conv();
    };
    auto b_scroll = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle scrollbar_mode (2)"));
    b_scroll->on_click = [live_theme, sync_conv]() -> void {
        live_theme->update([](au::Theme t) -> au::Theme {
            t.conventions.scrollbar_mode = t.conventions.scrollbar_mode == au::ScrollbarMode::Classic
                                               ? au::ScrollbarMode::Overlay
                                               : au::ScrollbarMode::Classic;
            return t;
        });
        sync_conv();
    };
    auto b_focus = std::make_shared<au::Button>(au::ButtonProps().set_label("cycle focus_ring_style (3)"));
    b_focus->on_click = [live_theme, sync_conv]() -> void {
        live_theme->update([](au::Theme t) -> au::Theme {
            if (t.conventions.focus_ring_style == au::FocusRingStyle::Outline) {
                t.conventions.focus_ring_style = au::FocusRingStyle::OuterGlow;
            } else if (t.conventions.focus_ring_style == au::FocusRingStyle::OuterGlow) {
                t.conventions.focus_ring_style = au::FocusRingStyle::None;
            } else {
                t.conventions.focus_ring_style = au::FocusRingStyle::Outline;
            }
            return t;
        });
        sync_conv();
    };
    auto b_menu = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle menu_bar_placement (2)"));
    b_menu->on_click = [live_theme, sync_conv]() -> void {
        live_theme->update([](au::Theme t) -> au::Theme {
            t.conventions.menu_bar_placement = t.conventions.menu_bar_placement == au::MenuBarPlacement::InWindow
                                                   ? au::MenuBarPlacement::NativePreferred
                                                   : au::MenuBarPlacement::InWindow;
            return t;
        });
        sync_conv();
    };
    auto b_ext_set =
        std::make_shared<au::Button>(au::ButtonProps().set_label("extensions.set(AccentTokens accent, r=22)"));
    b_ext_set->on_click = [live_theme]() -> void {
        live_theme->update([](au::Theme t) -> au::Theme {
            t.extensions.set(AccentTokens{.border = pal::AURORA_ACCENT, .radius = 22.0F});
            return t;
        });
    };
    auto b_ext_remove = std::make_shared<au::Button>(au::ButtonProps().set_label("extensions.remove<AccentTokens>()"));
    b_ext_remove->on_click = [live_theme]() -> void {
        live_theme->update([](au::Theme t) -> au::Theme {
            (void)t.extensions.remove<AccentTokens>();
            return t;
        });
    };
    auto b_ext_clear = std::make_shared<au::Button>(au::ButtonProps().set_label("extensions = ThemeExtensions{}"));
    b_ext_clear->on_click = [live_theme]() -> void {
        live_theme->update([](au::Theme t) -> au::Theme {
            t.extensions = au::ThemeExtensions{};
            return t;
        });
    };
    auto inner_override = au::Theme::defaults();
    inner_override.extensions.set(AccentTokens{.border = pal::AURORA_DANGER, .radius = 4.0F});
    auto outer_theme = au::Theme::defaults();
    outer_theme.extensions.set(AccentTokens{.border = pal::AURORA_PRIMARY, .radius = 16.0F});

    au::Node live_tree = au::ThemeProvider{
        *live_theme,
        au::Node{au::Column{
            GradientTitle{"Theme extensions & conventions"},
            au::Text{"3 Combinations 1 - AccentTokens injected; remove/clear makes child card fall back to theme "
                     "outline + shapes.small"},
            au::Row{au::Node{std::make_shared<ExtensionCard>("live extension card")},
                    au::Node{std::make_shared<DialogPreview>("Dialog title")},
                    au::Node{std::make_shared<ScrollFocusPreview>()}},
            au::Row{au::Node{b_ext_set}, au::Node{b_ext_remove}, au::Node{b_ext_clear}},
            demo_prop_label("outer vs inner ThemeProvider override vs fallback card"),
            au::Row{
                au::ThemeProvider{outer_theme, au::Node{std::make_shared<ExtensionCard>("outer primary r16")}},
                au::ThemeProvider{outer_theme,
                                  au::ThemeProvider{inner_override, au::Node{std::make_shared<ExtensionCard>(
                                                                        "inner danger r4 overrides outer")}}},
                au::ThemeProvider{au::Theme::defaults(),
                                  au::Node{std::make_shared<ExtensionCard>("no extension fallback")}},
            },
            au::Row{au::Node{b_order}, au::Node{b_title}, au::Node{b_scroll}, au::Node{b_focus}, au::Node{b_menu}},
            au::Text{au::TextProps().set_content(*convention_text)},
        }}};
    au::Node linkages_body = demo_group({live_tree}, 6.0F);
    sync_conv();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Theme tokens · Aurora Demo", 860.0F, 760.0F, "theme_tokens");
}
