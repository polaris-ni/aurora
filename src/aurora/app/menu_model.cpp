#include "aurora/app/menu.h"
#include "aurora/widget/menu_bar.h"

namespace aurora {

namespace {

/// @brief 读取菜单项的展示文案：持词条源时按给定目录 / locale 解析，否则沿用已存文本。
auto resolved_label(const MenuItem &item, const MessageCatalog &catalog, const Locale &locale) -> std::string {
    return item.has_label_source ? item.label_source.resolve(&catalog, locale) : item.label;
}

/// @brief 读取顶级菜单的标题文案：持词条源时按给定目录 / locale 解析，否则沿用已存文本。
auto resolved_title(const Menu &menu, const MessageCatalog &catalog, const Locale &locale) -> std::string {
    return menu.has_title_source ? menu.title_source.resolve(&catalog, locale) : menu.title;
}

}  // namespace

auto to_menu_model(const MenuItem &item) -> MenuModel {
    MenuModel model;
    model.id = item.id;
    model.label = item.label;
    model.enabled = item.enabled;
    model.checkable = item.checkable;
    model.checked = item.checked;
    model.shortcut_text = item.shortcut_text;
    model.separator = item.separator;
    model.children.reserve(item.children.size());
    for (const auto &child : item.children) {
        model.children.push_back(to_menu_model(child));
    }
    return model;
}

auto to_menu_model(const MenuItem &item, const MessageCatalog &catalog, const Locale &locale) -> MenuModel {
    MenuModel model;
    model.id = item.id;
    model.label = resolved_label(item, catalog, locale);
    model.enabled = item.enabled;
    model.checkable = item.checkable;
    model.checked = item.checked;
    model.shortcut_text = item.shortcut_text;
    model.separator = item.separator;
    model.children.reserve(item.children.size());
    for (const auto &child : item.children) {
        model.children.push_back(to_menu_model(child, catalog, locale));
    }
    return model;
}

auto to_menu_model(const Menu &menu) -> MenuModel {
    MenuModel model;
    model.id = menu.id;
    model.label = menu.title;
    model.children.reserve(menu.items.size());
    for (const auto &item : menu.items) {
        model.children.push_back(to_menu_model(item));
    }
    return model;
}

auto to_menu_model(const Menu &menu, const MessageCatalog &catalog, const Locale &locale) -> MenuModel {
    MenuModel model;
    model.id = menu.id;
    model.label = resolved_title(menu, catalog, locale);
    model.children.reserve(menu.items.size());
    for (const auto &item : menu.items) {
        model.children.push_back(to_menu_model(item, catalog, locale));
    }
    return model;
}

auto to_menu_models(const std::vector<Menu> &menus) -> std::vector<MenuModel> {
    std::vector<MenuModel> models;
    models.reserve(menus.size());
    for (const auto &menu : menus) {
        models.push_back(to_menu_model(menu));
    }
    return models;
}

auto to_menu_models(const std::vector<Menu> &menus, const MessageCatalog &catalog, const Locale &locale)
    -> std::vector<MenuModel> {
    std::vector<MenuModel> models;
    models.reserve(menus.size());
    for (const auto &menu : menus) {
        models.push_back(to_menu_model(menu, catalog, locale));
    }
    return models;
}

auto from_menu_model(const MenuModel &model) -> MenuItem {
    MenuItem item;
    item.id = model.id;
    item.label = model.label;
    item.enabled = model.enabled;
    item.checkable = model.checkable;
    item.checked = model.checked;
    item.shortcut_text = model.shortcut_text;
    item.separator = model.separator;
    item.children.reserve(model.children.size());
    for (const auto &child : model.children) {
        item.children.push_back(from_menu_model(child));
    }
    return item;
}

}  // namespace aurora
