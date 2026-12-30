/// 测试类型: integration
/// 目标单元: include/aurora/widget/serialization.h
/// 测试说明: 读仓库根 aurora_api.json 验证段完整性与标量值，并把 widgets/enums 两段
///           与运行时 WidgetRegistry、tools/include/known_enums.h 双向比对，锁死生成物漂移
/// 覆盖说明: 对应 CTest 门禁 check_api_schema_sync 的 C++ 层对照；漂移时修复动作
///           为 cmake --build build --target aurora_api_json

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "aurora/aurora.h"
#include "framework/aurora_test.h"
#include "framework/json_access.h"
#include "known_enums.h"
#include "paths.h"

namespace aurora::test_cases::itest_api_json_integrity {

using au::serialization::register_core_widgets;
using au::serialization::WidgetRegistry;

namespace {

// ---- 辅助：加载仓库根 aurora_api.json（缺失/坏 JSON 时致命终止当前用例）----
auto load_api_json() -> au::Json {
    const std::string path = au::testing::paths::under_repo("aurora_api.json");
    std::ifstream in(path, std::ios::binary);
    AURORA_TEST_REQUIRE_MSG(in.good(), "aurora_api.json must exist at repository root: " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    const auto parsed = au::json::parse(ss.str());
    AURORA_TEST_REQUIRE_MSG(parsed.ok(), "aurora_api.json must parse into a JSON object: " + path);
    return parsed.value();
}

// 把 JSON 段整理为 {widget类型集合} / {枚举名 -> 取值集合}。
auto widget_types_in_json(const au::Json &api) -> std::set<std::string> {
    std::set<std::string> out;
    const auto *widgets = api.find("widgets");
    if (widgets == nullptr || !widgets->is_array()) {
        return out;
    }
    for (const auto &widget : *widgets) {
        if (widget.contains("type") && widget.at("type")->is_string()) {
            out.insert(std::string{widget.at("type")->as_string().value_or(std::string_view{})});
        }
    }
    return out;
}

auto enums_in_json(const au::Json &api) -> std::map<std::string, std::set<std::string>> {
    std::map<std::string, std::set<std::string>> out;
    const auto *enums = api.find("enums");
    if (enums == nullptr || !enums->is_array()) {
        return out;
    }
    for (const auto &e : *enums) {
        const auto *name = e.find("name");
        const auto *values = e.find("values");
        if (name == nullptr || !name->is_string() || values == nullptr || !values->is_array()) {
            continue;
        }
        std::set<std::string> vals;
        for (const auto &value : *values) {
            if (value.is_string()) {
                vals.insert(std::string{value.as_string().value_or(std::string_view{})});
            }
        }
        out[std::string{name->as_string().value_or(std::string_view{})}] = std::move(vals);
    }
    return out;
}

}  // namespace

AURORA_TEST_CASE(api_json_contains_all_toolchain_sections) {
    const au::Json api = load_api_json();
    // gen_api_tools 产出 9 段 + cmake/aurora_gen_error_codes.cmake 产出 error_codes 段。
    const char *required[] = {"library", "language",     "include",        "alias", "widgets",
                              "enums",   "layout_rules", "state_patterns", "debug", "error_codes"};
    for (const char *key : required) {
        const bool present = api.contains(key);
        AURORA_TEST_CHECK_MSG(present, std::string("aurora_api.json contains top-level section: ") + key);
        if (!present) {
            continue;
        }
        const auto *v = api.find(key);
        // 标量段非空字符串；容器段非空。
        if (v != nullptr && v->is_string()) {
            AURORA_TEST_CHECK_MSG(!v->as_string().value_or("").empty(), std::string("section non-empty: ") + key);
        } else {
            AURORA_TEST_CHECK_MSG(!v->empty(), std::string("section non-empty: ") + key);
        }
    }
}

AURORA_TEST_CASE(api_json_scalar_sections_hold_expected_values) {
    const au::Json api = load_api_json();
    constexpr std::pair<const char *, const char *> pairs[] = {
        {"library", "aurora"},
        {"language", "c++20"},
        {"include", "aurora/aurora.h"},
        {"alias", "au"},
    };
    for (const auto &p : pairs) {
        const auto *v = api.find(p.first);
        if (v == nullptr || !v->is_string()) {
            AURORA_TEST_CHECK_MSG(false, std::string("scalar section readable: ") + p.first);
            continue;
        }
        const auto got = std::string{v->as_string().value_or(std::string_view{})};
        AURORA_TEST_CHECK_MSG(got == p.second,
                              std::string("scalar section value ") + p.first + " == " + p.second + ", got " + got);
    }
}

AURORA_TEST_CASE(api_json_widget_set_matches_widget_registry) {
    const au::Json api = load_api_json();

    const std::set<std::string> in_json = widget_types_in_json(api);
    AURORA_TEST_REQUIRE_MSG(!in_json.empty(), "widgets section contains at least one entry with a type");

    register_core_widgets();
    const std::vector<std::string> types = WidgetRegistry::instance().list_types();
    const std::set<std::string> in_registry(types.begin(), types.end());
    AURORA_TEST_REQUIRE_MSG(!in_registry.empty(), "WidgetRegistry registers at least one widget type");

    // 差集报告：registry 有、JSON 无 → 新增 widget 后忘了重生成；反之 → 删除后忘了重生成。
    std::vector<std::string> missing_in_json;
    std::vector<std::string> stale_in_json;
    std::ranges::set_difference(in_registry, in_json, std::back_inserter(missing_in_json));
    std::ranges::set_difference(in_json, in_registry, std::back_inserter(stale_in_json));
    for (const auto &t : missing_in_json) {
        AURORA_TEST_TRACE("widget present in registry but missing from aurora_api.json: " + t);
    }
    for (const auto &t : stale_in_json) {
        AURORA_TEST_TRACE("widget stale in aurora_api.json but absent from registry: " + t);
    }
    AURORA_TEST_CHECK_MSG(missing_in_json.empty() && stale_in_json.empty(),
                          "widgets set matches WidgetRegistry (if mismatch run: cmake --build build --target "
                          "aurora_api_json)");
}

AURORA_TEST_CASE(api_json_enums_match_known_enums_registry) {
    const au::Json api = load_api_json();

    const std::map<std::string, std::set<std::string>> actual = enums_in_json(api);
    AURORA_TEST_REQUIRE_MSG(!actual.empty(), "enums section contains at least one record");

    // 期望集合（SSOT）：tools/include/known_enums.h
    const auto expected = aurora::tools::known_enums();

    // 类型名双向漂移。
    int drift = 0;
    for (const auto &name : expected | std::views::keys) {
        if (!actual.contains(name)) {
            AURORA_TEST_TRACE("enum present in known_enums but missing from aurora_api.json: " + name);
            ++drift;
        }
    }
    for (const auto &name : actual | std::views::keys) {
        if (!expected.contains(name)) {
            AURORA_TEST_TRACE("enum stale in aurora_api.json but absent from known_enums: " + name);
            ++drift;
        }
    }
    AURORA_TEST_CHECK_MSG(drift == 0,
                          "enum type names match known_enums() (if mismatch run: cmake --build build --target "
                          "aurora_api_json)");

    // 取值双向漂移（仅对共同类型名）。
    int value_drift = 0;
    for (const auto &[name, vals] : expected) {
        const auto it = actual.find(name);
        if (it == actual.end()) {
            continue;
        }
        for (const auto &v : vals) {
            if (!it->second.contains(v)) {
                std::string msg;
                msg += "enum ";
                msg += name;
                msg += " missing value: ";
                msg += v;
                AURORA_TEST_TRACE(msg);
                ++value_drift;
            }
        }
        for (const auto &v : it->second) {
            if (std::ranges::find(vals, v) == vals.end()) {
                std::string msg;
                msg += "enum ";
                msg += name;
                msg += " stale value: ";
                msg += v;
                AURORA_TEST_TRACE(msg);
                ++value_drift;
            }
        }
    }
    AURORA_TEST_CHECK_MSG(value_drift == 0,
                          "enum values match known_enums() bidirectionally (if mismatch run: cmake --build build "
                          "--target aurora_api_json)");
}

namespace {

auto widget_in_json(const au::Json &api, std::string_view type) -> const au::Json * {
    const auto *widgets = api.find("widgets");
    if (widgets == nullptr || !widgets->is_array()) {
        return nullptr;
    }
    for (const auto &widget : *widgets) {
        if (widget.as_or<std::string_view>("type", std::string_view{}) == type) {
            return &widget;
        }
    }
    return nullptr;
}

auto prop_row_in_schema(const au::Json &schema, std::string_view name) -> const au::Json * {
    const auto *props = schema.find("props");
    if (props == nullptr || !props->is_array()) {
        return nullptr;
    }
    for (const auto &row : *props) {
        if (row.as_or<std::string_view>("name", std::string_view{}) == name) {
            return &row;
        }
    }
    return nullptr;
}

auto json_string_vector(const au::Json &arr) -> std::vector<std::string> {
    std::vector<std::string> out;
    if (!arr.is_array()) {
        return out;
    }
    for (const auto &v : arr) {
        if (v.is_string()) {
            out.emplace_back(v.as_string().value_or(std::string_view{}));
        }
    }
    return out;
}

}  // namespace

AURORA_TEST_CASE(api_json_enum_props_match_known_enums_and_traits) {
    const au::Json api = load_api_json();
    const auto expected = aurora::tools::known_enums();
    const auto cpp_names = aurora::tools::known_enum_cpp_names();
    AURORA_TEST_REQUIRE_EQ(expected.size(), 52U);
    AURORA_TEST_REQUIRE_EQ(cpp_names.size(), 52U);
    std::set<std::string> seen_cpp;
    int diff_names = 0;
    for (const auto &[name, vals] : expected) {
        const auto it = cpp_names.find(name);
        AURORA_TEST_REQUIRE_MSG(it != cpp_names.end(), "known_enum_cpp_names must cover known_enums key " + name);
        AURORA_TEST_CHECK_MSG(seen_cpp.insert(it->second).second, "cpp_qualifier must be unique: " + it->second);
        if (it->second != name) {
            ++diff_names;
        }
    }
    // 19 个子命名空间枚举的限定名不同于扁平策展键（webview:: 1 + net:: 11 + net::http:: 7）。
    AURORA_TEST_CHECK_EQ(diff_names, 19);

    const auto *widgets = api.find("widgets");
    AURORA_TEST_REQUIRE(widgets != nullptr && widgets->is_array());
    int enum_props = 0;
    for (const auto &widget : *widgets) {
        const auto *props = widget.find("props");
        if (props == nullptr || !props->is_array()) {
            continue;
        }
        for (const auto &prop : *props) {
            const std::string name = std::string{prop.as_or<std::string_view>("name", std::string_view{})};
            const std::string type = std::string{prop.as_or<std::string_view>("type", std::string_view{})};
            const auto *enum_cpp = prop.find("enum_cpp");
            const auto *enum_list = prop.find("enum");
            const auto *flags = prop.find("flags");
            const auto with_prop = [&](std::string_view prefix) {
                std::string out{prefix};
                out += type;
                out += '.';
                out += name;
                return out;
            };
            const bool is_enum_prop = enum_cpp != nullptr || enum_list != nullptr || expected.contains(type);
            if (!is_enum_prop) {
                AURORA_TEST_CHECK_MSG(flags == nullptr || !flags->as_or<bool>(false),
                                      with_prop("non-enum prop must not set flags: "));
                continue;
            }
            ++enum_props;
            AURORA_TEST_REQUIRE_MSG(enum_cpp != nullptr && enum_cpp->is_string(),
                                    with_prop("enum prop must carry enum_cpp: "));
            const std::string cpp = std::string{enum_cpp->as_string().value_or(std::string_view{})};
            AURORA_TEST_CHECK_MSG(expected.contains(type),
                                  with_prop("enum prop type must resolve through known_enums: "));
            const auto name_it = cpp_names.find(type);
            AURORA_TEST_CHECK_MSG(name_it != cpp_names.end() && name_it->second == cpp,
                                  with_prop("enum_cpp must equal cpp_qualifier for "));
            AURORA_TEST_REQUIRE_MSG(enum_list != nullptr && enum_list->is_array(),
                                    with_prop("enum prop must carry enum list: "));
            const auto got_values = json_string_vector(*enum_list);
            const auto exp_it = expected.find(type);
            AURORA_TEST_REQUIRE(exp_it != expected.end());
            const std::vector<std::string> exp_values(exp_it->second.begin(), exp_it->second.end());
            AURORA_TEST_CHECK_MSG(got_values == exp_values,
                                  with_prop("enum list must match EnumTraits declaration order: "));
            if (flags != nullptr && flags->as_or<bool>(false)) {
                AURORA_TEST_CHECK_MSG(cpp == "TextDecoration", "flags=true only for TextDecoration props");
            }
        }
    }
    AURORA_TEST_CHECK_MSG(enum_props > 0, "api json must contain enum-typed props");
}

AURORA_TEST_CASE(api_json_widget_enum_schema_rows_are_consistent) {
    const au::Json api = load_api_json();

    const auto check_row = [&](std::string_view widget, std::string_view prop, std::string_view expected_type,
                               const au::Json *expected_default, std::string_view expected_cpp,
                               const std::vector<std::string> *expected_values) {
        const auto *w = widget_in_json(api, widget);
        AURORA_TEST_REQUIRE_MSG(w != nullptr, "widget exists: " + std::string{widget});
        const auto *row = prop_row_in_schema(*w, prop);
        AURORA_TEST_REQUIRE_MSG(row != nullptr, std::string{widget} + " schema has prop " + std::string{prop});
        AURORA_TEST_CHECK_MSG(row->as_or<std::string_view>("type", std::string_view{}) == expected_type,
                              std::string{widget} + "." + std::string{prop} + " type");
        AURORA_TEST_CHECK_MSG(row->as_or<std::string_view>("enum_cpp", std::string_view{}) == expected_cpp,
                              std::string{widget} + "." + std::string{prop} + " enum_cpp");
        const auto *ev = row->find("enum");
        AURORA_TEST_REQUIRE_MSG(ev != nullptr && ev->is_array(),
                                std::string{widget} + "." + std::string{prop} + " enum");
        if (expected_values != nullptr) {
            AURORA_TEST_CHECK_MSG(json_string_vector(*ev) == *expected_values,
                                  std::string{widget} + "." + std::string{prop} + " enum values");
        }
        if (expected_default != nullptr) {
            const auto *dv = row->find("default");
            AURORA_TEST_REQUIRE_MSG(dv != nullptr, std::string{widget} + "." + std::string{prop} + " default");
            AURORA_TEST_CHECK_MSG(*dv == *expected_default,
                                  std::string{widget} + "." + std::string{prop} + " default value");
        }
    };

    const au::Json visible = "Visible";
    const au::Json left = "Left";
    const au::Json horizontal = "Horizontal";
    const au::Json bottom = "Bottom";
    const au::Json top_left = "TopLeft";
    const au::Json passthrough = "Passthrough";
    const au::Json clip = "Clip";
    const std::vector<std::string> overflow_values = {"Visible", "Hidden", "Clip", "Scroll"};
    check_row("Text", "overflow", "OverflowStrategy", &visible, "OverflowStrategy", &overflow_values);
    check_row("Text", "text_overflow", "TextOverflow", &clip, "TextOverflow", nullptr);
    check_row("Drawer", "side", "DrawerSide", &left, "DrawerSide", nullptr);
    check_row("Splitter", "orientation", "SplitterOrientation", &horizontal, "SplitterOrientation", nullptr);
    check_row("ToastHost", "position", "ToastPosition", &bottom, "ToastPosition", nullptr);
    check_row("Stack", "alignment", "Alignment", &top_left, "Alignment", nullptr);
    check_row("Stack", "fit", "StackFit", &passthrough, "StackFit", nullptr);

    const auto *text = widget_in_json(api, "Text");
    AURORA_TEST_REQUIRE(text != nullptr);
    const auto *text_overflow_row = prop_row_in_schema(*text, "text_overflow");
    AURORA_TEST_REQUIRE(text_overflow_row != nullptr);
    AURORA_TEST_CHECK_MSG(text_overflow_row->find("default_expr") == nullptr,
                          "Text.text_overflow must use constant default, not default_expr");
    const auto *text_overflow_legacy = prop_row_in_schema(*text, "overflow");
    AURORA_TEST_REQUIRE(text_overflow_legacy != nullptr);
    AURORA_TEST_CHECK_MSG(
        text_overflow_legacy->as_or<std::string_view>("type", std::string_view{}) == "OverflowStrategy",
        "Text.overflow row must be OverflowStrategy, not TextOverflow");

    const auto *dismissible = widget_in_json(api, "Dismissible");
    AURORA_TEST_REQUIRE(dismissible != nullptr);
    const auto *axis = prop_row_in_schema(*dismissible, "axis");
    AURORA_TEST_REQUIRE(axis != nullptr);
    AURORA_TEST_CHECK(axis->as_or<std::string_view>("type", std::string_view{}) == "DragAxis");
    AURORA_TEST_CHECK(axis->as_or<std::string_view>("default_expr", std::string_view{}) == "Horizontal");
    AURORA_TEST_CHECK_MSG(axis->find("default") == nullptr, "Dismissible.axis uses default_expr only");
    AURORA_TEST_CHECK(axis->as_or<std::string_view>("enum_cpp", std::string_view{}) == "DragAxis");
    AURORA_TEST_CHECK(axis->find("enum") != nullptr && axis->find("enum")->is_array());
}

}  // namespace aurora::test_cases::itest_api_json_integrity
