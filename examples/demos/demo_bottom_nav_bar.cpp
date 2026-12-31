// BottomNavBar widget demo (three sections):
//   1 Default    - 4-item bottom navigation bar with self-painted geometric icons.
//   2 Properties - selected_index, bar_height, 5 theme-fallback colors (inherited vs explicit),
//                  set_items / BottomNavItem.icon(selected) callback.
//   3 Linkages   - 4-tab app shell, icon selected semantics, height/pill theming.
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto icon_fn(int shape, au::Color selected_color, au::Color idle_color)
    -> std::function<void(au::Painter &, const au::Rect &, bool)> {
    return [shape, selected_color, idle_color](au::Painter &p, const au::Rect &r, bool selected) -> void {
        const au::Color c = selected ? selected_color : idle_color;
        const float cx = r.origin.x + (r.size.width * 0.5F);
        const float cy = r.origin.y + (r.size.height * 0.5F);
        const float s = std::min(r.size.width, r.size.height) * 0.32F;
        switch (shape) {
            case 0: {  // home: circle (filled when selected, outline when idle)
                const au::Rect rr{.origin = {.x = cx - s, .y = cy - s},
                                  .size = {.width = 2.0F * s, .height = 2.0F * s}};
                if (selected) {
                    p.fill_ellipse(rr, c);
                } else {
                    p.draw_rect(rr, c);
                }
                break;
            }
            case 1: {  // search: square ring + handle bar
                const au::Rect rr{.origin = {.x = cx - s, .y = cy - s},
                                  .size = {.width = 1.5F * s, .height = 1.5F * s}};
                p.draw_rect(rr, c);
                const au::Rect handle{.origin = {.x = cx + (0.3F * s), .y = cy + (0.3F * s)},
                                      .size = {.width = s, .height = 3.0F}};
                p.fill_rect(handle, c);
                break;
            }
            default: {  // tabs 2/3: three horizontal bars, filled accent when selected
                for (int k = 0; k < 3; ++k) {
                    const float y = cy - s + (static_cast<float>(k) * (s * 0.8F));
                    const au::Rect bar{.origin = {.x = cx - s, .y = y}, .size = {.width = 2.0F * s, .height = 3.0F}};
                    if (selected) {
                        p.fill_rect(bar, c);
                    } else {
                        p.draw_rect(bar, c);
                    }
                }
                break;
            }
        }
    };
}

auto nav_items(au::Color selected_color = au::Color{37, 99, 235}, au::Color idle_color = au::Color{100, 116, 139})
    -> std::vector<au::BottomNavItem> {
    static constexpr std::array<const char *, 4> LABELS = {"Home", "Search", "Inbox", "Me"};
    static constexpr std::array<const char *, 4> KEYS = {"home", "search", "inbox", "me"};
    std::vector<au::BottomNavItem> items;
    items.reserve(4);
    for (int i = 0; i < 4; ++i) {
        items.push_back(au::BottomNavItem{.icon = icon_fn(i, selected_color, idle_color),
                                          .label = LABELS.at(static_cast<std::size_t>(i)),
                                          .key = KEYS.at(static_cast<std::size_t>(i))});
    }
    return items;
}

auto make_bar(std::vector<au::BottomNavItem> items, void (*configure)(au::BottomNavBarProps &)) -> au::Node {
    au::BottomNavBarProps props;
    configure(props);
    return au::Node{au::BottomNavBar{std::move(items), std::move(props)}};
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // =================== 1 Default ===================
    au::Node default_body = au::Column{
        GradientTitle{"BottomNavBar widget"},
        gap(12),
        make_bar(nav_items(), [](au::BottomNavBarProps &) {}),
        demo_prop_label("4 BottomNavItem with Painter-rendered icons; selected_index=0 by default"),
    };

    // =================== 2 Properties ===================
    std::vector<au::Node> props;
    props.push_back(demo_prop_specimen(
        "selected_index via props set_selected_index: 0 | 2",
        au::Column{make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_selected_index(0); }),
                   make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_selected_index(2); })}));

    props.push_back(demo_prop_specimen(
        "bar_height via set_bar_height: 56 | 84",
        au::Column{make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_bar_height(56.0F); }),
                   make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_bar_height(84.0F); })}));

    props.push_back(demo_prop_pair(
        "background_color: inherited (theme surface) / explicit pale blue",
        make_bar(nav_items(), [](au::BottomNavBarProps &) {}),
        make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_background_color(au::Color{219, 234, 254}); })));

    props.push_back(demo_prop_pair(
        "divider_color: inherited (theme outline_variant) / explicit amber (top divider always drawn)",
        make_bar(nav_items(), [](au::BottomNavBarProps &) {}),
        make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_divider_color(au::Color{217, 119, 6}); })));

    props.push_back(demo_prop_pair(
        "selected_color: inherited (theme primary) / explicit magenta",
        make_bar(nav_items(), [](au::BottomNavBarProps &) {}),
        make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_selected_color(au::Color{192, 38, 211}); })));

    props.push_back(demo_prop_pair(
        "unselected_color: inherited (theme on_surface_variant) / explicit green",
        make_bar(nav_items(), [](au::BottomNavBarProps &) {}),
        make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_unselected_color(au::Color{22, 163, 74}); })));

    props.push_back(demo_prop_pair(
        "pill_color: inherited (theme secondary_container) / explicit orange",
        make_bar(nav_items(), [](au::BottomNavBarProps &) {}),
        make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_pill_color(au::Color{255, 237, 213}); })));

    props.push_back(demo_prop_specimen(
        "set_items / BottomNavItem.icon(Painter&, Rect, bool selected): filled vs outlined geometric icons",
        make_bar(nav_items(au::Color{190, 24, 93}, au::Color{148, 163, 184}),
                 [](au::BottomNavBarProps &p) { p.set_selected_index(3); })));

    au::Node props_body = demo_group(std::move(props), 14.0F);

    // =================== 3 Linkages ===================
    std::vector<au::Node> linkages;

    // Linkage 1: 4-tab shell with page content and external buttons.
    static constexpr std::array<const char *, 4> PAGES = {"Home page", "Search page", "Inbox page", "Me page"};
    auto page = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"Home page"});
    auto nav = std::make_shared<au::BottomNavBar>(nav_items());
    const auto select_tab = [nav_ptr = nav.get(), page](int index) -> void {
        nav_ptr->set_selected_index(index);
        page->set(au::LocalizedString{std::string{PAGES.at(static_cast<std::size_t>(index))} +
                                      " | selected_index = " + std::to_string(index)});
    };
    nav->set_on_select([select_tab](int index) -> void { select_tab(index); });
    const auto jump_btn = [select_tab](const char *label, int index) -> std::shared_ptr<au::Button> {
        auto btn = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
        btn->on_click = [select_tab, index]() -> void { select_tab(index); };
        return btn;
    };
    auto jump0 = jump_btn("jump Home", 0);
    auto jump1 = jump_btn("jump Search", 1);
    auto jump2 = jump_btn("jump Inbox", 2);
    auto jump3 = jump_btn("jump Me", 3);
    auto nav_box = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{nav}});
    nav_box->set_modifier(au::Modifier{}.width(440.0F));
    au::Column page_card{au::Text{au::TextProps().set_content(*page)},
                         au::Text{"Tap the bar tabs or the buttons; selected_index follows."}};
    page_card.set_modifier(au::Modifier{}.width(440.0F).padding(12.0F).background(au::Color{241, 245, 249}));
    linkages.push_back(
        demo_group({demo_prop_label("4-tab mobile shell x on_select -> shared page State x external jump buttons"),
                    au::Row{au::Node{jump0}, au::Node{jump1}, au::Node{jump2}, au::Node{jump3}},
                    au::Node{std::move(page_card)}, au::Node{nav_box}},
                   8.0F));

    // Linkage 2: icon callback selected semantics (static pair selected=0 vs selected=1).
    linkages.push_back(
        demo_group({demo_prop_label("same icon callbacks at selected_index=0 vs 1: selected=true icons are filled"),
                    au::Column{make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_selected_index(0); }),
                               make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_selected_index(1); })}},
                   8.0F));

    // Linkage 3: bar_height live + pill/theme colors under ThemeProvider.
    auto theme_state = std::make_shared<au::State<au::Theme>>(au::Theme::light());
    auto theme_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle light / dark theme"));
    theme_btn->on_click = [theme_state]() -> void {
        theme_state->set(theme_state->get().scheme == au::ColorScheme::Light ? au::Theme::dark() : au::Theme::light());
    };
    auto tall = std::make_shared<bool>(false);
    auto height_nav = std::make_shared<au::BottomNavBar>(nav_items());
    height_nav->set_selected_index(2);
    auto height_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("toggle bar_height 56 / 84"));
    height_btn->on_click = [tall, widget = height_nav.get()]() -> void {
        *tall = !(*tall);
        widget->set_bar_height(*tall ? 84.0F : 56.0F);
    };
    au::Node themed = au::ThemeProvider{
        *theme_state,
        au::Column{
            au::Text{"inherited pill/colors:"},
            make_bar(nav_items(), [](au::BottomNavBarProps &p) { p.set_selected_index(1); }),
            au::Text{"explicit pill_color:"},
            make_bar(nav_items(),
                     [](au::BottomNavBarProps &p) {
                         p.set_selected_index(1);
                         p.set_pill_color(au::Color{255, 237, 213});
                         p.set_selected_color(au::Color{190, 24, 93});
                     }),
        },
    };
    auto height_box = std::make_shared<au::Column>(std::vector<au::Node>{au::Node{height_nav}});
    height_box->set_modifier(au::Modifier{}.width(440.0F));
    linkages.push_back(demo_group(
        {demo_prop_label("bar_height live 56/84 x ThemeProvider light/dark x inherited vs explicit pill_color"),
         au::Row{au::Node{theme_btn}, au::Node{height_btn}}, std::move(themed), au::Node{height_box}},
        8.0F));

    au::Node linkages_body = demo_group(std::move(linkages), 18.0F);
    nav.reset();
    nav_box.reset();
    jump0.reset();
    jump1.reset();
    jump2.reset();
    jump3.reset();
    theme_btn.reset();
    height_nav.reset();
    height_btn.reset();
    height_box.reset();

    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "BottomNavBar · Aurora Demo", 660.0F, 540.0F, "bottom_nav_bar");
}
