// Native menu bar demo (non-control, three sections):
//   1 Default      - build Menu{File/Edit/Help} with MenuItem, convert via to_menu_models, install/uninstall
//   NativeMenuBar, show is_installed. 2 Options      - MenuItem fields:
//   label/localized/separator_item/children/enabled/checkable/checked/shortcut_text/icon/id; MenuModel projection &
//   from_menu_model round-trip. 3 Combinations - nested submenu + separators + disabled + checkable + shortcuts;
//   convert to models, inspect JSON-like fields, route install note (command registry auto-registered by Application).
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/app/menu.h"
#include "aurora/app/native_menu_bar.h"
#include "demo_common.h"

namespace {

auto mk_btn(const std::string &label, std::function<void()> fn) -> au::Node {
    auto b = std::make_shared<au::Button>(au::ButtonProps().set_label(label));
    b->on_click = std::move(fn);
    return au::Node{b};
}

auto count_items(const std::vector<au::MenuModel> &ms) -> int {
    int n = 0;
    for (const auto &m : ms) {
        ++n;
        n += count_items(m.children);
    }
    return n;
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default
    auto def_out = std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"native_menu: ready"});
    auto build_menus = []() -> std::vector<au::Menu> {
        au::MenuItem file("File", []() {});
        file.id = "file";
        au::MenuItem new_item("New", []() {});
        new_item.id = "file.new";
        new_item.shortcut_text = "Ctrl+N";
        au::MenuItem open("Open...", []() {});
        open.id = "file.open";
        open.shortcut_text = "Ctrl+O";
        au::MenuItem quit("Quit", []() {});
        quit.id = "file.quit";
        file.children = {new_item, open, au::MenuItem::separator_item(), quit};
        au::Menu file_menu{.title = "File", .items = {new_item, open, au::MenuItem::separator_item(), quit}};
        au::Menu edit_menu{.title = "Edit", .items = {au::MenuItem("Copy"), au::MenuItem("Paste")}};
        au::Menu help_menu{.title = "Help", .items = {au::MenuItem("About")}};
        (void)file;
        return {file_menu, edit_menu, help_menu};
    };
    au::Node default_body = au::Column{
        GradientTitle{"Native Menu Bar"},
        au::Text{
            "1 Default - Menu + MenuItem -> to_menu_models -> NativeMenuBar::instance().install(models) (Win32 HMENU / "
            "macOS NSMenu; Linux/Wasm/Headless returns native-menu-unsupported and in-app MenuBar still works)"},
        au::Row{
            mk_btn("to_menu_models + show summary",
                   [build_menus, def_out]() {
                       const auto models = au::to_menu_models(build_menus());
                       std::string text = "top menus=" + std::to_string(models.size());
                       for (const auto &m : models) {
                           text += " | " + m.label + " children=" + std::to_string(m.children.size());
                       }
                       def_out->set(au::LocalizedString{text});
                   }),
            mk_btn("install menu bar",
                   [build_menus, def_out]() {
                       const auto models = au::to_menu_models(build_menus());
                       const auto r = au::NativeMenuBar::instance().install(models);
                       def_out->set(au::LocalizedString{
                           r.ok() ? "install Ok is_installed=" +
                                        std::string{au::NativeMenuBar::instance().is_installed() ? "true" : "false"}
                                  : "install Err code=" + std::string{r.error().code()} +
                                        " (fallback to in-app MenuBar, not a crash)"});
                   }),
            mk_btn("uninstall",
                   [def_out]() {
                       au::NativeMenuBar::instance().uninstall();
                       def_out->set(au::LocalizedString{
                           "uninstall done is_installed=" +
                           std::string{au::NativeMenuBar::instance().is_installed() ? "true" : "false"}});
                   }),
        },
        au::Text{au::TextProps().set_content(*def_out)},
    };

    // 2 Options
    std::vector<au::Node> props;
    props.push_back(
        demo_prop_label("2 Options - MenuItem / MenuModel / NativeMenuBar (app/menu.h, app/native_menu_bar.h)"));
    props.emplace_back(
        au::Text{"MenuItem fields: label string; label_source LocalizedString + has_label_source bool "
                 "(MenuItem::localized(text, action) sets both; label initially resolved with default catalog); "
                 "on_click callback; children vector<MenuItem>; separator bool; checkable/checked bool; enabled bool; "
                 "shortcut_text display only; icon reserved; id stable routing key"});
    props.emplace_back(
        au::Text{"MenuItem::separator_item() returns separator=true with empty label/callback; MenuItem::is_submenu() "
                 "true when children non-empty"});
    props.emplace_back(
        au::Text{"Menu struct: {std::string title; std::vector<MenuItem> items;} (title is top-level menu heading, "
                 "items dropdown entries)"});
    props.emplace_back(
        au::Text{"MenuModel pure data: id, label, enabled, checkable, checked, shortcut_text, separator, children "
                 "(recursive); behavior on_click and icon do not enter model"});
    props.emplace_back(
        au::Text{"to_menu_model(MenuItem)->MenuModel recursive; to_menu_model(Menu)->MenuModel; "
                 "to_menu_models(vector<Menu>)->vector<MenuModel>; overloads with (MessageCatalog&, Locale) resolve "
                 "localized labels; from_menu_model(MenuModel)->MenuItem converts back (data only, no on_click)"});
    props.emplace_back(
        au::Text{"NativeMenuBar::instance() process-wide singleton, non-copyable/movable: "
                 "set_command_registry(CommandRegistry*) (Application registers its commands automatically), "
                 "install(vector<MenuModel>)->Result<void> replaces old tree (process-wide single menu bar), "
                 "uninstall() idempotent, is_installed()"});
    props.emplace_back(
        au::Text{"Click routing: menu item id looked up in CommandRegistry and invoked; empty/unknown id logs WARN "
                 "without crash. Capability: PlatformCapabilities::native_menu_bar (Win32 HMENU / macOS NSMenu true; "
                 "Linux/Wasm/Headless false -> install returns native-menu-unsupported). Install failure code "
                 "native-menu-install-failed."});
    {
        au::MenuItem item = au::MenuItem::localized(au::LocalizedString{"Save"}, []() {});
        item.id = "file.save";
        item.shortcut_text = "Ctrl+S";
        item.checkable = true;
        item.checked = true;
        item.enabled = false;
        const auto model = au::to_menu_model(item);
        const au::MenuItem back = au::from_menu_model(model);
        props.emplace_back(au::Text{
            "live localized: label=" + item.label + " has_source=" + (item.has_label_source ? "true" : "false") +
            " -> model id=" + model.id + " label=" + model.label + " enabled=" + (model.enabled ? "true" : "false") +
            " checkable=" + (model.checkable ? "true" : "false") + " checked=" + (model.checked ? "true" : "false") +
            " shortcut=" + model.shortcut_text + " -> from_menu_model label=" + back.label +
            " shortcut=" + back.shortcut_text + " has_source=" + (back.has_label_source ? "true" : "false")});
    }
    auto props_body = demo_group(std::move(props), 4.0F);

    // 3 Combinations
    std::vector<au::Node> comb;
    auto comb_out =
        std::make_shared<au::State<au::LocalizedString>>(au::LocalizedString{"menu combinations: press inspect"});
    comb.push_back(demo_prop_label(
        "3 Combinations - nested submenu + separator placement + disabled + checkable + shortcut metadata"));
    comb.emplace_back(au::Row{
        mk_btn("build complex menu & inspect models",
               [comb_out]() {
                   au::MenuItem view("View");
                   view.id = "view";
                   au::MenuItem zoom("Zoom");
                   zoom.id = "view.zoom";
                   au::MenuItem zin("Zoom In", []() {});
                   zin.id = "view.zoom.in";
                   zin.shortcut_text = "Ctrl+=";
                   au::MenuItem zout("Zoom Out", []() {});
                   zout.id = "view.zoom.out";
                   zout.shortcut_text = "Ctrl+-";
                   zoom.children = {zin, zout};
                   au::MenuItem theme("Dark Theme", []() {});
                   theme.id = "view.dark";
                   theme.checkable = true;
                   theme.checked = true;
                   theme.shortcut_text = "Ctrl+D";
                   au::MenuItem disabled("Experimental (disabled)", []() {});
                   disabled.enabled = false;
                   view.children = {zoom, au::MenuItem::separator_item(), theme, au::MenuItem::separator_item(),
                                    disabled};
                   au::Menu view_menu{.title = "View",
                                      .items = {zoom, au::MenuItem::separator_item(), theme,
                                                au::MenuItem::separator_item(), disabled}};
                   view_menu.title = "View";
                   const auto models = au::to_menu_models({view_menu});
                   const auto &top = models.front();
                   std::string text = "View children=" + std::to_string(top.children.size()) +
                                      " total=" + std::to_string(count_items(models)) +
                                      "; child0=" + top.children[0].label +
                                      "(submenu children=" + std::to_string(top.children[0].children.size()) + ")" +
                                      "; sep1=" + (top.children[1].separator ? "true" : "false") +
                                      "; child2 checkable=" + (top.children[2].checkable ? "true" : "false") +
                                      " checked=" + (top.children[2].checked ? "true" : "false") +
                                      "; child4 enabled=" + (top.children[4].enabled ? "true" : "false");
                   comb_out->set(au::LocalizedString{text});
               }),
        mk_btn("model -> MenuItem -> model roundtrip",
               [comb_out]() {
                   au::MenuModel m{};
                   m.id = "help.about";
                   m.label = "About Aurora";
                   m.shortcut_text = "F1";
                   const au::MenuItem item = au::from_menu_model(m);
                   const auto back = au::to_menu_model(item);
                   comb_out->set(au::LocalizedString{
                       "roundtrip: from_menu_model label=" + item.label + " shortcut=" + item.shortcut_text +
                       " -> to_menu_model id=" + back.id + " label=" + back.label + " shortcut=" + back.shortcut_text});
               }),
        mk_btn("install complex models",
               [comb_out]() {
                   au::MenuItem zoom("Zoom");
                   zoom.id = "view.zoom";
                   zoom.children = {au::MenuItem("Zoom In"), au::MenuItem("Zoom Out")};
                   au::MenuItem theme("Dark Theme");
                   theme.checkable = true;
                   theme.checked = true;
                   au::Menu view{.title = "View", .items = {zoom, au::MenuItem::separator_item(), theme}};
                   const auto models = au::to_menu_models({view});
                   const auto r = au::NativeMenuBar::instance().install(models);
                   comb_out->set(
                       au::LocalizedString{r.ok() ? "complex install Ok, is_installed=true (replaced previous tree)"
                                                  : "complex install Err " + std::string{r.error().code()} +
                                                        " (expected on unsupported platform/headless)"});
               }),
    });
    comb.emplace_back(au::Text{au::TextProps().set_content(*comb_out)});
    comb.emplace_back(
        au::Text{"NativeMenuBar is process-level single instance: repeated install replaces, empty vector clears (Ok), "
                 "uninstall is idempotent. Routing depends on id + CommandRegistry."});

    return run_sections_demo(std::move(default_body), std::move(props_body), demo_group(std::move(comb), 5.0F),
                             "Native Menu Bar · Aurora Demo", 1040.0F, 1080.0F, "native_menu_bar");
}
