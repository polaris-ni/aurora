/// 测试类型: unit
/// 目标单元: include/aurora/core/font.h、include/aurora/render/font_discovery.h
/// 测试说明: 可变字体设计轴的查询与按坐标派生字面——
///   - 静态字体（内置默认族）没有轴：查询返回空，请求变轴原样直通（同指针同序、不派生面）。
///   - 可变字体：轴范围自洽（min ≤ default ≤ max）、必有 wght 轴；派生面 id 与基础面不同，
///     记录的字重取轴值（避免叠合成粗体）。
///   - 派生按坐标缓存：同坐标命中同一条目（同指针同 id），不同坐标是不同字面。
///   - Font 的相等比较含变轴（否则两段不同字重的文本会共用 shaping 结果）。

#include <string>
#include <vector>

#include "aurora/core/font.h"
#include "aurora/render/font_discovery.h"
#include "aurora/render/font_engine.h"
#include "framework/aurora_test.h"
#include "framework/test_fonts.h"

namespace aurora::test_cases::utest_font_variations {

using aurora::render::font_variation_axes;
using aurora::render::FontEngine;
using aurora::render::resolve_faces;
using aurora::render::resolve_family_faces;
using aurora::render::resolve_variable_faces;

namespace {

/// @brief 本机真实可用的可变字体族（找不到返回空串）。
///
/// 不硬依赖某个平台的具体字体：Windows 10+ 的 Bahnschrift、Windows 11 的 Segoe UI Variable
/// 都是可变字体，任一命中即可跑真实变轴用例；都没有时相关用例走 SKIP 而不是失败——「这台
/// 机器没装可变字体」不是库的缺陷。
[[nodiscard]] auto find_variable_family() -> std::string {
    for (const char *candidate : {"Bahnschrift", "Segoe UI Variable", "SF Pro", "Noto Sans Variable"}) {
        if (!font_variation_axes(candidate).empty()) {
            return candidate;
        }
    }
    return {};
}

}  // namespace

AURORA_TEST_CASE(static_font_reports_no_design_axes) {
    // 显式注册的静态字体（Noto Sans 测试资产）没有 fvar 表：查询结果是空列表而不是错误。
    // 默认链不再承诺「链首是静态字体」（平台偏好族可含 Segoe UI Variable 这类可变字体），
    // 故静态语义的守门改在私有注册族上钉住。
    render::register_font_memory("utest-var-static", aurora::testing::test_font_bytes("NotoSans-Regular.ttf"));
    const auto axes = FontEngine::variation_axes("utest-var-static");
    AURORA_TEST_CHECK_TRUE(axes.empty());
}

AURORA_TEST_CASE(variation_request_on_static_font_is_a_passthrough) {
    // 静态字体上请求变轴：不派生新面，返回的仍上游列表本身（同指针同序）。
    // 这条钉的是「同一份 UI 代码要能同时跑在可变与静态字体上」——请求落空是静默的。
    // 基准取**族自身面**（resolve_family_faces）：完整链解析的兜底尾段含平台可变字体
    // （如 Segoe UI Variable），会让「静态族直通」的前提失效。
    // 族名用具名 string：传字面量会让 GCC 的 -Wdangling-reference 误判返回引用指向参数。
    render::register_font_memory("utest-var-static-pass", aurora::testing::test_font_bytes("NotoSans-Regular.ttf"));
    const std::string static_family{"utest-var-static-pass"};
    const auto &base = resolve_family_faces(static_family, FontWeight::Normal);
    AURORA_TEST_REQUIRE_TRUE(!base.empty());
    const std::vector<FontVariation> wanted{{.tag = "wght", .value = 700.0F}};
    const auto &resolved = resolve_variable_faces(base, wanted);
    AURORA_TEST_REQUIRE_EQ(resolved.size(), base.size());
    for (std::size_t i = 0; i < base.size(); ++i) {
        AURORA_TEST_CHECK_TRUE(resolved[i] == base[i]);
    }
}

AURORA_TEST_CASE(variable_font_axes_report_sane_ranges) {
    const std::string family = find_variable_family();
    if (family.empty()) {
        AURORA_TEST_SKIP("no variable font installed on this machine");
    }
    const auto axes = font_variation_axes(family);
    AURORA_TEST_REQUIRE_TRUE(!axes.empty());
    bool saw_weight = false;
    for (const auto &axis : axes) {
        AURORA_TEST_CHECK_EQ(axis.tag.size(), static_cast<std::size_t>(4));
        AURORA_TEST_CHECK_TRUE(axis.min_value <= axis.default_value);
        AURORA_TEST_CHECK_TRUE(axis.default_value <= axis.max_value);
        if (axis.tag == "wght") {
            saw_weight = true;
        }
    }
    // 变轴字体的字重轴是行业惯例（Bahnschrift / SF Pro / Segoe UI Variable 都有）。
    AURORA_TEST_CHECK_TRUE(saw_weight);
}

AURORA_TEST_CASE(variable_face_derivation_creates_distinct_faces) {
    const std::string family = find_variable_family();
    if (family.empty()) {
        AURORA_TEST_SKIP("no variable font installed on this machine");
    }
    const auto &base = resolve_faces(family, FontWeight::Normal);
    AURORA_TEST_REQUIRE_TRUE(!base.empty());
    const std::vector<FontVariation> wanted{{.tag = "wght", .value = 700.0F}};
    const auto &light = resolve_variable_faces(base, wanted);
    AURORA_TEST_REQUIRE_EQ(light.size(), base.size());
    AURORA_TEST_CHECK_TRUE(light[0] != base[0]);  // 主面必须是派生面
    AURORA_TEST_CHECK_TRUE(light[0]->id != base[0]->id);
    // 派生面记录的是轴提供的字重：上层据此判断「已有粗体面」，不再叠合成加粗。
    AURORA_TEST_CHECK_EQ(light[0]->weight, 700);
}

AURORA_TEST_CASE(variable_face_derivation_is_cached_per_coordinates) {
    const std::string family = find_variable_family();
    if (family.empty()) {
        AURORA_TEST_SKIP("no variable font installed on this machine");
    }
    const auto &base = resolve_faces(family, FontWeight::Normal);
    AURORA_TEST_REQUIRE_TRUE(!base.empty());
    const std::vector<FontVariation> bold{{.tag = "wght", .value = 700.0F}};
    const std::vector<FontVariation> light{{.tag = "wght", .value = 300.0F}};
    const auto &a = resolve_variable_faces(base, bold);
    const auto &b = resolve_variable_faces(base, bold);
    const auto &c = resolve_variable_faces(base, light);
    // 同坐标重复请求命中同一条缓存：同一批指针、同一个 id（不重复开 face）。
    AURORA_TEST_CHECK_TRUE(&a == &b);
    AURORA_TEST_CHECK_EQ(a[0]->id, b[0]->id);
    // 不同坐标是不同字面：id 必须不同，否则图集与 shaping 缓存会串成同一份字形。
    AURORA_TEST_CHECK_TRUE(c[0]->id != a[0]->id);
}

AURORA_TEST_CASE(font_weight_queries_accept_enum_and_match_numeric_equivalents) {
    static_assert(static_cast<int>(FontWeight::Normal) == 400);
    static_assert(static_cast<int>(FontWeight::Bold) == 700);
    const std::string family{"sans-serif"};
    const auto &normal_a = resolve_faces(family, FontWeight::Normal);
    const auto &normal_b = resolve_faces(family, static_cast<FontWeight>(400));
    AURORA_TEST_REQUIRE_EQ(normal_a.size(), normal_b.size());
    AURORA_TEST_REQUIRE_TRUE(!normal_a.empty());
    for (std::size_t i = 0; i < normal_a.size(); ++i) {
        AURORA_TEST_CHECK_EQ(normal_a[i], normal_b[i]);
    }
    const auto &bold_a = resolve_family_faces(family, FontWeight::Bold);
    const auto &bold_b = resolve_family_faces(family, static_cast<FontWeight>(700));
    AURORA_TEST_REQUIRE_EQ(bold_a.size(), bold_b.size());
    for (std::size_t i = 0; i < bold_a.size(); ++i) {
        AURORA_TEST_CHECK_EQ(bold_a[i], bold_b[i]);
    }
    const auto axes_a = font_variation_axes(family, FontWeight::Bold);
    const auto axes_b = font_variation_axes(family, static_cast<FontWeight>(700));
    AURORA_TEST_REQUIRE_EQ(axes_a.size(), axes_b.size());
    for (std::size_t i = 0; i < axes_a.size(); ++i) {
        AURORA_TEST_CHECK_EQ(axes_a[i].tag, axes_b[i].tag);
        AURORA_TEST_CHECK_EQ(axes_a[i].min_value, axes_b[i].min_value);
        AURORA_TEST_CHECK_EQ(axes_a[i].max_value, axes_b[i].max_value);
    }
    const auto engine_axes_a = FontEngine::variation_axes(family, FontWeight::Normal);
    const auto engine_axes_b = FontEngine::variation_axes(family, static_cast<FontWeight>(400));
    AURORA_TEST_REQUIRE_EQ(engine_axes_a.size(), engine_axes_b.size());
    for (std::size_t i = 0; i < engine_axes_a.size(); ++i) {
        AURORA_TEST_CHECK_EQ(engine_axes_a[i].tag, engine_axes_b[i].tag);
        AURORA_TEST_CHECK_EQ(engine_axes_a[i].min_value, engine_axes_b[i].min_value);
        AURORA_TEST_CHECK_EQ(engine_axes_a[i].max_value, engine_axes_b[i].max_value);
    }
}

AURORA_TEST_CASE(font_with_variations_resolves_derived_weight) {
    const std::string family = find_variable_family();
    if (family.empty()) {
        AURORA_TEST_SKIP("no variable font installed on this machine");
    }
    const Font weighted{.family = family,
                        .size_pt = 24.0F,
                        .weight = FontWeight::Normal,
                        .variations = {{.tag = "wght", .value = 700.0F}}};
    const auto &base = resolve_faces(weighted.family, weighted.weight);
    AURORA_TEST_REQUIRE_TRUE(!base.empty());
    const auto &derived = resolve_variable_faces(base, weighted.variations);
    AURORA_TEST_REQUIRE_TRUE(!derived.empty());
    AURORA_TEST_CHECK_EQ(derived[0]->weight, 700);
    AURORA_TEST_CHECK_TRUE(derived[0]->id != base[0]->id);
    const Font plain{.family = family, .size_pt = 24.0F, .weight = FontWeight::Normal};
    AURORA_TEST_CHECK_TRUE(weighted != plain);
}

AURORA_TEST_CASE(font_equality_includes_variations) {
    // 变轴是字体描述的一部分：忽略它的比较会让两段不同字重的文本共用同一份 shaping 缓存。
    Font base;
    Font bold = base;
    bold.variations.push_back(FontVariation{.tag = "wght", .value = 700.0F});
    AURORA_TEST_CHECK_TRUE(base == base);
    AURORA_TEST_CHECK_FALSE(base == bold);
    bold.variations[0].value = 400.0F;
    AURORA_TEST_CHECK_FALSE(base == bold);  // 取值不同也不等
}

}  // namespace aurora::test_cases::utest_font_variations
