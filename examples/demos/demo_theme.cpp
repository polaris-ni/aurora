// ThemeProvider widget demo (three sections):
//   1 Default    - original light/dark ThemedBox pair preserved in place (TC-THEMING-001..004).
//   2 Properties - props [] base only; payload ReadOnlyState<Theme>, child subtree reads ctx.environment<Theme>();
//                  ThemeScope (subclass of Provider<Theme>, type_name "ThemeScope") comparison instance.
//   3 Linkages   - same business subtree under light & dark scopes, nested local theme island, dynamic roles
//   replacement via State<Theme>.
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {
class ThemedBox : public au::LeafWidget {
  public:
    explicit ThemedBox(std::string label) : label_(std::move(label)) {}

    void collect_signals(au::StateSink & /*out*/) override {}
    [[nodiscard]] auto type_name() const -> const char * override { return "ThemedBox"; }
    [[nodiscard]] auto describe() const -> au::WidgetDescriptor override {
        return au::WidgetDescriptor{.name = "ThemedBox", .children_policy = "none"};
    }

  protected:
    auto on_layout(const au::Constraints &c, const au::BuildContext & /*ctx*/) -> au::Size override {
        return c.constrain(au::Size{.width = 220.0F, .height = 80.0F});
    }

    void on_paint(au::Painter &p, const au::Rect &b, const au::BuildContext &ctx) override {
        const auto *t = ctx.environment<au::Theme>();
        const au::Color bg = (t != nullptr) ? t->roles.surface : au::Color{255, 255, 255};
        const au::Color fg = (t != nullptr) ? t->roles.on_surface : au::Color{17, 24, 39};
        const au::Color primary = (t != nullptr) ? t->roles.primary : au::Color{37, 99, 235};
        constexpr au::Color border = pal::AURORA_BORDER;
        p.fill_rect(b, bg);
        p.fill_rect(au::Rect{.origin = b.origin, .size = au::Size{.width = b.size.width, .height = 10.0F}}, primary);
        const float th = aurora::render::FontEngine::measure_height(au::Font{.size_pt = 16.0F});
        p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + 12.0F, .y = b.origin.y + 28.0F},
                             .size = au::Size{.width = b.size.width - 24.0F, .height = th}},
                    label_, au::Font{.size_pt = 16.0F}, fg);
        p.draw_rect(b, border);
    }

  private:
    std::string label_;
};

auto themed_business_card(const std::string &caption) -> au::Node {
    au::Button button{au::ButtonProps().set_label("Themed button")};
    au::Text text{au::LocalizedString{caption}};
    auto bar = std::make_shared<au::ProgressIndicator>(0.6);
    bar->set_modifier(au::Modifier{}.width(180.0F));
    au::Column c{au::Text{au::LocalizedString{caption}}, au::Node{std::move(button)}, au::Node{bar}};
    c.set_gap(6.0F);
    return au::Node{std::move(c)};
}
}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original light/dark ThemedBox pair preserved.
    const auto light = au::Theme::light();
    const auto dark = au::Theme::dark();
    au::Column original{
        GradientTitle{"Theme"},
        gap(12),
        au::Text{au::LocalizedString{"After ThemeProvider injection, widgets read ctx.environment<Theme>()"}},
        gap(8),
        au::ThemeProvider{light, au::Node{ThemedBox{"light theme"}}},
        gap(8),
        au::ThemeProvider{dark, au::Node{ThemedBox{"dark theme"}}},
    };
    au::Node default_body = Card{std::move(original)};

    // 2 Properties: payload + ThemeScope comparison.
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("props: base Widget props only; ThemeProvider is alias of Provider<Theme>, payload "
                        "ReadOnlyState<Theme>, child subtree reads ctx.environment<Theme>()"));
    au::ThemeProvider typed_provider{light, au::Node{ThemedBox{"ThemeProvider (type_name ThemeProvider)"}}};
    au::ThemeScope scope_light{light, au::Node{ThemedBox{"ThemeScope (type_name ThemeScope)"}}};
    props.push_back(au::Node{std::move(typed_provider)});
    props.push_back(au::Node{std::move(scope_light)});
    props.push_back(
        demo_prop_label("ThemeScope derives from Provider<Theme> and exposes the domain name/constructor; both inject "
                        "the same Theme environment slot"));
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages 1: same subtree under light and dark.
    au::Node light_business = au::ThemeProvider{light, themed_business_card("light business subtree")};
    au::Node dark_business = au::ThemeProvider{dark, themed_business_card("dark business subtree")};
    au::Node pair_stage = demo_group({demo_prop_label("one subtree builder rendered inside light and dark "
                                                      "ThemeProvider scopes: no widget sets theme colors explicitly"),
                                      au::Row{au::Node{std::move(light_business)}, au::Node{std::move(dark_business)}}},
                                     5.0F);

    // 3 Linkages 2: nested local island.
    au::Column island_col{au::Node{ThemedBox{"outer dark sibling"}},
                          au::ThemeProvider{light, au::Node{ThemedBox{"inner light island"}}},
                          au::Node{ThemedBox{"outer dark sibling 2"}}};
    au::Node island_stage = demo_group({demo_prop_label("nested local theme island: dark outer ThemeProvider contains "
                                                        "a light inner ThemeProvider; siblings stay dark"),
                                        au::ThemeProvider{dark, au::Node{std::move(island_col)}}},
                                       5.0F);

    // 3 Linkages 3: dynamic roles replacement.
    auto dyn_theme = std::make_shared<au::State<au::Theme>>(au::Theme::light());
    auto dyn_badge = std::make_shared<ThemedBox>("dynamic roles.primary");
    au::ThemeProvider dyn_provider{au::ReadOnlyState<au::Theme>{*dyn_theme}, au::Node{dyn_badge}};
    auto swap_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("replace roles.primary green/red"));
    swap_btn->on_click = [dyn_theme]() -> void {
        au::Theme next = dyn_theme->get();
        next.roles.primary = (next.roles.primary.r > 100 && next.roles.primary.g > 100) ? au::Color{22, 163, 74}
                                                                                        : au::Color{220, 38, 38};
        dyn_theme->set(next);
    };
    au::Node dynamic_stage =
        demo_group({demo_prop_label("dynamic partial replacement: copy theme, change roles.primary only, set "
                                    "State<Theme>; provider refreshes subtree while other tokens stay inherited"),
                    au::Node{swap_btn}, au::Node{std::move(dyn_provider)}},
                   5.0F);

    au::Node linkages_body =
        demo_group({std::move(pair_stage), std::move(island_stage), std::move(dynamic_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Theme · Aurora Demo", 540.0F, 480.0F, "theme");
}
