/// 测试类型: unit
/// 目标单元: include/aurora/widget/list_tile.h / include/aurora/widget/nav_item.h
/// 测试说明: 覆盖列表行原语的角色、动作声明、选中态执行与序列化；附带 NavItem 的同构行为

#include <cstdint>
#include <string>

#include "aurora/widget/list_tile.h"
#include "aurora/widget/nav_item.h"
#include "framework/aurora_test.h"
#include "framework/json_access.h"

namespace aurora::test_cases::utest_list_tile {

namespace au = aurora;

AURORA_TEST_CASE(list_tile_role_actions_and_state) {
    au::ListTile tile{"Title", "Subtitle"};
    AURORA_TEST_CHECK(tile.accessibility_role() == au::AccessibilityRole::ListItem);
    const auto bits = static_cast<std::uint16_t>(tile.accessibility_actions());
    AURORA_TEST_CHECK((bits & static_cast<std::uint16_t>(au::AccessibilityAction::Focus)) != 0);
    AURORA_TEST_CHECK((bits & static_cast<std::uint16_t>(au::AccessibilityAction::Click)) != 0);
    AURORA_TEST_CHECK((bits & static_cast<std::uint16_t>(au::AccessibilityAction::Select)) != 0);
    AURORA_TEST_CHECK(!tile.accessibility_state().selected);
    AURORA_TEST_CHECK(tile.accessibility_label() == "Title");
}

AURORA_TEST_CASE(select_action_toggles_state) {
    au::ListTile tile{"Row"};
    au::AccessibilityActionRequest req;
    req.action = au::AccessibilityAction::Select;
    AURORA_TEST_CHECK(tile.perform_accessibility_action(req));
    AURORA_TEST_CHECK(tile.is_selected());
    AURORA_TEST_CHECK(tile.accessibility_state().selected);
    AURORA_TEST_CHECK(tile.perform_accessibility_action(req));
    AURORA_TEST_CHECK(!tile.is_selected());
}

AURORA_TEST_CASE(chain_setters_and_serialization) {
    au::ListTile tile{"A"};
    tile.set_leading(">").set_trailing("x").set_selected(true);
    AURORA_TEST_CHECK(tile.leading() == ">");
    AURORA_TEST_CHECK(tile.trailing() == "x");

    au::Json props = au::Json::object();
    tile.serialize_props(props);
    AURORA_TEST_CHECK(props.contains("title"));
    AURORA_TEST_CHECK(props.contains("selected"));

    au::ListTile rebuilt;
    rebuilt.deserialize_props(props);
    AURORA_TEST_CHECK(rebuilt.title() == "A");
    AURORA_TEST_CHECK(rebuilt.is_selected());
}

AURORA_TEST_CASE(click_wants_and_activate_toggles_selected) {
    au::ListTile tile{"Row"};
    AURORA_TEST_CHECK(tile.wants_click());
    int callbacks = 0;
    bool last = false;
    tile.set_on_selected_change([&callbacks, &last](bool selected) {
        ++callbacks;
        last = selected;
    });
    tile.activate();
    AURORA_TEST_CHECK(tile.is_selected());
    AURORA_TEST_CHECK(callbacks == 1);
    AURORA_TEST_CHECK(last);
    tile.activate();
    AURORA_TEST_CHECK(!tile.is_selected());
    AURORA_TEST_CHECK(callbacks == 2);
    AURORA_TEST_CHECK(!last);
}

AURORA_TEST_CASE(nav_item_shares_list_tile_semantics) {
    au::NavItem item{"Nav"};
    AURORA_TEST_CHECK(std::string{item.type_name()} == "NavItem");
    AURORA_TEST_CHECK(item.accessibility_role() == au::AccessibilityRole::ListItem);
    AURORA_TEST_CHECK(item.accessibility_label() == "Nav");

    const auto d = au::NavItem::describe_static();
    AURORA_TEST_CHECK(d.name == "NavItem");
    AURORA_TEST_CHECK(!d.properties.empty());
}

}  // namespace aurora::test_cases::utest_list_tile
