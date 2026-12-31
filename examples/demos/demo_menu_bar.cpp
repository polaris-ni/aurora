// MenuBar widget demo (three sections):
//   1 Default    - original File / Edit / Help menus with separator and disabled item preserved.
//   2 Properties - bar_height, open_menu (open(int)/close(), is_open readout), text_color (theme.on_surface fallback
//                  vs explicit), menu_titles derived from Menu list (2 menus vs 5 menus); add_menu.
//   3 Linkages   - menu actions update shared editor status via MenuItem callbacks + external open/close buttons;
//                  add_menu long title + bar_height switch; text_color fallback vs explicit under ThemeProvider.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "demo_common.h"

namespace {

auto simple_menu(const std::string &title, const std::shared_ptr<au::State<au::LocalizedString>> &status,
                 const std::string &action) -> au::Menu {
    au::Menu m;
    m.title = title;
    m.items.emplace_back(
        // NOLINTNEXTLINE(bugprone-exception-escape)
        action, [status, action]() -> void { status->set(au::LocalizedString{"last menu action: " + action}); });
    return m;
}

auto make_bar(int count, float height, bool explicit_color,
              const std::shared_ptr<au::State<au::LocalizedString>> &status) -> std::shared_ptr<au::MenuBar> {
    std::vector<au::Menu> menus;
    menus.reserve(count);
    for (int i = 0; i < count; ++i) {
        menus.push_back(simple_menu("Menu " + std::to_string(i), status, "Action " + std::to_string(i)));
    }
    auto bar = std::make_shared<au::MenuBar>(std::move(menus));
    bar->set_bar_height(height);
    if (explicit_color) {
        bar->set_text_color(pal::AURORA_ACCENT);
    }
    bar->set_modifier(au::Modifier{}.width(460.0F));
    return bar;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original menus preserved.
    au::Menu file;
    file.title = "File";
    file.items.emplace_back("New", []() -> void { AURORA_LOG_INFO("demo", "New"); });
    file.items.emplace_back("Open...", []() -> void { AURORA_LOG_INFO("demo", "Open"); });
    file.items.push_back(au::MenuItem::separator_item());
    au::MenuItem locked{"Locked Action"};
    locked.enabled = false;
    file.items.push_back(locked);
    au::Menu edit;
    edit.title = "Edit";
    au::MenuItem copy{"Copy", []() -> void { AURORA_LOG_INFO("demo", "Copy"); }};
    copy.shortcut_text = "Ctrl+C";
    edit.items.push_back(copy);
    au::Menu help;
    help.title = "Help";
    help.items.emplace_back("About Aurora", []() -> void { AURORA_LOG_INFO("demo", "About"); });
    std::vector<au::Menu> menus;
    menus.push_back(std::move(file));
    menus.push_back(std::move(edit));
    menus.push_back(std::move(help));
    au::Column original{au::MenuBar{std::move(menus)}, gap(12), GradientTitle{"MenuBar"},
                        au::Text{"Click top menu to expand dropdown"}};
    au::Node default_body = std::move(original);

    // 2 Properties.
    auto dummy_status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"idle"});
    std::vector<au::Node> props;
    props.push_back(demo_prop_label(
        "menu_titles: derived from vector<Menu> titles (no setter); 2 menus vs 5 menus via ctor / add_menu"));
    props.emplace_back(au::Row{demo_prop_specimen("2 menus", au::Node{make_bar(2, 30.0F, false, dummy_status)}),
                               demo_prop_specimen("5 menus", au::Node{make_bar(5, 30.0F, false, dummy_status)})});
    props.push_back(demo_prop_label(
        "bar_height: set_bar_height 24 vs 44 dp; text_color inherited theme.on_surface vs explicit accent"));
    props.emplace_back(au::Row{
        demo_prop_specimen("bar_height=24 theme text", au::Node{make_bar(3, 24.0F, false, dummy_status)}),
        demo_prop_specimen("bar_height=44 explicit accent text", au::Node{make_bar(3, 44.0F, true, dummy_status)})});
    auto open_bar = make_bar(3, 32.0F, false, dummy_status);
    auto open_state = std::make_shared<au::State<au::LocalizedString>>(
        au::LocalizedString{"is_open = false (open via button below)"});
    auto open_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("open(0)"));
    open_btn->on_click = [open_bar, open_state]() -> void {
        open_bar->open(0);
        open_state->set(au::LocalizedString{std::string{"is_open = "} + (open_bar->is_open() ? "true" : "false") +
                                            " (opened index 0)"});
    };
    auto close_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("close()"));
    close_btn->on_click = [open_bar, open_state]() -> void {
        open_bar->close();
        open_state->set(
            au::LocalizedString{std::string{"is_open = "} + (open_bar->is_open() ? "true" : "false") + " (closed)"});
    };
    props.push_back(demo_prop_label("open_menu: no setter; open(int index) / close() and is_open() state readout"));
    props.push_back(demo_group({au::Node{open_bar}, au::Row{au::Node{open_btn}, au::Node{close_btn}},
                                au::Text{au::TextProps().set_content(*open_state)}},
                               5.0F));
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages 1: File/Edit/View actions drive editor status.
    auto status = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"editor status: idle"});
    au::Menu f;
    f.title = "File";
    f.items.emplace_back("Open",
                         [status]() -> void { status->set(au::LocalizedString{"editor status: Open requested"}); });
    f.items.emplace_back("Save",
                         [status]() -> void { status->set(au::LocalizedString{"editor status: Save requested"}); });
    au::Menu e;
    e.title = "Edit";
    au::MenuItem undo_item{"Undo", [status]() -> void { status->set(au::LocalizedString{"editor status: Undo"}); }};
    undo_item.shortcut_text = "Ctrl+Z";
    e.items.push_back(undo_item);
    au::MenuItem redo_item{"Redo", [status]() -> void { status->set(au::LocalizedString{"editor status: Redo"}); }};
    redo_item.enabled = false;
    redo_item.shortcut_text = "Ctrl+Y";
    e.items.push_back(redo_item);
    au::Menu v;
    v.title = "View";
    v.items.emplace_back("Zoom In", [status]() -> void { status->set(au::LocalizedString{"editor status: Zoom In"}); });
    std::vector<au::Menu> app_menus;
    app_menus.push_back(std::move(f));
    app_menus.push_back(std::move(e));
    app_menus.push_back(std::move(v));
    auto app_bar = std::make_shared<au::MenuBar>(std::move(app_menus));
    auto bar_open_label = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"is_open = false"});
    auto open0 = std::make_shared<au::Button>(au::ButtonProps().set_label("open(0)"));
    open0->on_click = [app_bar, bar_open_label]() -> void {
        app_bar->open(0);
        bar_open_label->set(au::LocalizedString{std::string{"is_open = "} + (app_bar->is_open() ? "true" : "false")});
    };
    auto close0 = std::make_shared<au::Button>(au::ButtonProps().set_label("close()"));
    close0->on_click = [app_bar, bar_open_label]() -> void {
        app_bar->close();
        bar_open_label->set(au::LocalizedString{std::string{"is_open = "} + (app_bar->is_open() ? "true" : "false")});
    };
    au::Node action_stage = demo_group(
        {demo_prop_label("menu item callbacks write shared State (disabled Redo item ignores clicks); external "
                         "open(0)/close() control dropdown programmatically"),
         au::Node{app_bar}, au::Row{au::Node{open0}, au::Node{close0}},
         au::Text{au::TextProps().set_content(*bar_open_label)}, au::Text{au::TextProps().set_content(*status)}},
        5.0F);

    // 3 Linkages 2: add_menu long title + bar_height switch.
    auto grow_bar = make_bar(2, 30.0F, false, status);
    auto add_long = std::make_shared<au::Button>(au::ButtonProps().set_label("add_menu long title"));
    add_long->on_click = [grow_bar, status]() -> void {
        grow_bar->add_menu(simple_menu("Very Long Dynamic Menu Title", status, "Long Action"));
    };
    auto collapse_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("bar_height 24"));
    collapse_btn->on_click = [grow_bar]() -> void { grow_bar->set_bar_height(24.0F); };
    auto expand_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("bar_height 46"));
    expand_btn->on_click = [grow_bar]() -> void { grow_bar->set_bar_height(46.0F); };
    au::Node growth_stage =
        demo_group({demo_prop_label("add_menu dynamically appends a long-title top menu; bar_height toggles 24/46 to "
                                    "watch title spacing and layout"),
                    au::Row{au::Node{add_long}, au::Node{collapse_btn}, au::Node{expand_btn}}, au::Node{grow_bar}},
                   5.0F);

    // 3 Linkages 3: text color under light/dark.
    au::Menu tm;
    tm.title = "Inherited";
    tm.items.emplace_back("Item");
    au::Menu tm2;
    tm2.title = "Explicit";
    tm2.items.emplace_back("Item");
    auto inherit_bar = std::make_shared<au::MenuBar>(std::vector<au::Menu>{tm});
    auto explicit_bar = std::make_shared<au::MenuBar>(std::vector<au::Menu>{tm2});
    explicit_bar->set_text_color(pal::AURORA_WARN);
    inherit_bar->set_modifier(au::Modifier{}.width(200.0F));
    explicit_bar->set_modifier(au::Modifier{}.width(200.0F));
    au::Node theme_stage = demo_group(
        {demo_prop_label("text_color: inherited bar follows ThemeProvider on_surface on dark background; explicit "
                         "amber bar stays fixed"),
         au::ThemeProvider{au::Theme::dark(), au::Node{au::Row{au::Node{inherit_bar}, au::Node{explicit_bar}}}}},
        5.0F);

    au::Node linkages_body =
        demo_group({std::move(action_stage), std::move(growth_stage), std::move(theme_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "MenuBar · Aurora Demo", 520.0F, 360.0F, "menu_bar");
}
