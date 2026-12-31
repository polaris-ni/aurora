/// 测试类型: unit
/// 目标单元: include/aurora/widget/props_io.h
/// 测试说明: 覆盖属性值 <-> JSON 双向序列化自由函数：Length / Color / EdgeInsets，以及统一枚举契约下
/// 共享枚举的 PropCodec（EnumPropCodec）与 from_string/Result 行为（单值成员名往返、严格校验、
/// flags 数组形态、非法输入拒写诊断与 value_or 回落）。
/// 判据：合法输入往返还原；非法输入（旧线名/未知成员/非字符串/空 flags 数组）一律失败或拒写，不静默回落。

#include <string>

#include "aurora/widget/props_io.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_props_io {

namespace {
template <typename E>
auto raw_enum(int raw) -> E {
    return static_cast<E>(raw);  // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
}

}  // namespace

AURORA_TEST_CASE(length_roundtrip_and_fallback) {
    // 内容自适应 / 撑满 -> 字符串；固定 / 比例 -> ["px"|"percent", 数值]。
    AURORA_TEST_CHECK_EQ(length_to_json(Length::wrap()).as_or<std::string>(""), "auto");
    AURORA_TEST_CHECK_EQ(length_to_json(Length::expand()).as_or<std::string>(""), "fill");
    const Json fixed = length_to_json(Length::fixed(10.0F));
    AURORA_TEST_CHECK(fixed.is_array() && fixed.size() == 2);
    AURORA_TEST_CHECK_EQ(fixed.at(0)->as_or<std::string>(""), "px");
    AURORA_TEST_CHECK(std::abs(fixed.at(1)->as_or<float>(0.0F) - 10.0F) < 1e-3F);
    const Json ratio = length_to_json(Length::ratio(0.5F));
    AURORA_TEST_CHECK_EQ(ratio.at(0)->as_or<std::string>(""), "percent");
    AURORA_TEST_CHECK(std::abs(ratio.at(1)->as_or<float>(0.5F) - 0.5F) < 1e-3F);

    // 反向解析：已知串/数组还原；未知字符串与畸形数组回退 wrap。
    AURORA_TEST_CHECK_EQ(json_to_length(Json{"auto"}).kind, LengthKind::WrapContent);
    AURORA_TEST_CHECK_EQ(json_to_length(Json{"fill"}).kind, LengthKind::Expand);
    AURORA_TEST_CHECK_EQ(json_to_length(fixed).kind, LengthKind::Fixed);
    AURORA_TEST_CHECK(std::abs(json_to_length(fixed).value - 10.0F) < 1e-3F);
    AURORA_TEST_CHECK_EQ(json_to_length(ratio).kind, LengthKind::Fraction);
    AURORA_TEST_CHECK_EQ(json_to_length(Json{"bogus"}).kind, LengthKind::WrapContent);
    AURORA_TEST_CHECK_EQ(json_to_length(Json::object()).kind, LengthKind::WrapContent);
}

AURORA_TEST_CASE(color_roundtrip_and_fallback) {
    const Color c{10, 20, 30, 40};
    const Json j = color_to_json(c);
    AURORA_TEST_CHECK(j.is_array() && j.size() >= 4);
    AURORA_TEST_CHECK_EQ(j.at(0)->as_or<std::int32_t>(0), 10);
    AURORA_TEST_CHECK_EQ(j.at(1)->as_or<std::int32_t>(0), 20);
    AURORA_TEST_CHECK_EQ(j.at(2)->as_or<std::int32_t>(0), 30);
    AURORA_TEST_CHECK_EQ(j.at(3)->as_or<std::int32_t>(0), 40);
    const Color back = json_to_color(j);
    AURORA_TEST_CHECK_EQ(back.r, static_cast<std::uint8_t>(10));
    AURORA_TEST_CHECK_EQ(back.g, static_cast<std::uint8_t>(20));
    AURORA_TEST_CHECK_EQ(back.b, static_cast<std::uint8_t>(30));
    AURORA_TEST_CHECK_EQ(back.a, static_cast<std::uint8_t>(40));
    // 非数组输入回退黑色。
    AURORA_TEST_CHECK_EQ(json_to_color(Json{"red"}).r, static_cast<std::uint8_t>(0));
    AURORA_TEST_CHECK_EQ(json_to_color(Json{"red"}).a, static_cast<std::uint8_t>(255));
}

AURORA_TEST_CASE(edge_insets_roundtrip_and_partial) {
    const EdgeInsets e{.left = 1.0F, .top = 2.0F, .right = 3.0F, .bottom = 4.0F};
    const Json j = edge_insets_to_json(e);
    AURORA_TEST_CHECK_EQ(j.at("left")->as_or<float>(0.0F), 1.0F);
    AURORA_TEST_CHECK_EQ(j.at("top")->as_or<float>(0.0F), 2.0F);
    AURORA_TEST_CHECK_EQ(j.at("right")->as_or<float>(0.0F), 3.0F);
    AURORA_TEST_CHECK_EQ(j.at("bottom")->as_or<float>(0.0F), 4.0F);
    const EdgeInsets back = json_to_edge_insets(j);
    AURORA_TEST_CHECK_EQ(back.left, 1.0F);
    AURORA_TEST_CHECK_EQ(back.bottom, 4.0F);
    // 非对象输入整体视为缺省（全 0）。
    const EdgeInsets def = json_to_edge_insets(Json::array());
    AURORA_TEST_CHECK_EQ(def.left, 0.0F);
    AURORA_TEST_CHECK_EQ(def.right, 0.0F);
}

AURORA_TEST_CASE(enum_codec_to_json_uses_member_names) {
    const PropDescriptor desc{};
    AURORA_TEST_CHECK_EQ(PropCodec<TextAlign>::to_json(TextAlign::Center).as_or<std::string>(""), "Center");
    AURORA_TEST_CHECK_EQ(PropCodec<TextDirection>::to_json(TextDirection::RTL).as_or<std::string>(""), "RTL");
    AURORA_TEST_CHECK_EQ(PropCodec<TextOverflow>::to_json(TextOverflow::Ellipsis).as_or<std::string>(""), "Ellipsis");
    AURORA_TEST_CHECK_EQ(PropCodec<FontWeight>::to_json(FontWeight::Bold).as_or<std::string>(""), "Bold");
    AURORA_TEST_CHECK_EQ(PropCodec<FontStyle>::to_json(FontStyle::Italic).as_or<std::string>(""), "Italic");
    AURORA_TEST_CHECK_EQ(PropCodec<MainAxisSize>::to_json(MainAxisSize::Max).as_or<std::string>(""), "Max");
    AURORA_TEST_CHECK_EQ(PropCodec<ScrollSnapAlignment>::to_json(ScrollSnapAlignment::Center).as_or<std::string>(""),
                         "Center");
    AURORA_TEST_CHECK_EQ(PropCodec<MainAxisAlignment>::to_json(MainAxisAlignment::SpaceEvenly).as_or<std::string>(""),
                         "SpaceEvenly");
    AURORA_TEST_CHECK_EQ(PropCodec<CrossAxisAlignment>::to_json(CrossAxisAlignment::Baseline).as_or<std::string>(""),
                         "Baseline");
    AURORA_TEST_CHECK_EQ(PropCodec<StackFit>::to_json(StackFit::Passthrough).as_or<std::string>(""), "Passthrough");
    AURORA_TEST_CHECK_EQ(PropCodec<BoxFit>::to_json(BoxFit::Cover).as_or<std::string>(""), "Cover");
    AURORA_TEST_CHECK_EQ(PropCodec<OverflowStrategy>::to_json(OverflowStrategy::Scroll).as_or<std::string>(""),
                         "Scroll");
    // 越界值不编造成员名：to_json 输出空（Null）。
    AURORA_TEST_CHECK(PropCodec<TextAlign>::to_json(raw_enum<TextAlign>(99))
                          .is_null());  // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
    AURORA_TEST_CHECK_EQ(PropCodec<TextAlign>::json_text(), "string");
    (void)desc;
}

AURORA_TEST_CASE(enum_codec_validate_roundtrip_and_strict) {
    const PropDescriptor desc{};
    auto ok = [&](auto value) {
        using E = decltype(value);
        const Json encoded = PropCodec<E>::to_json(value);
        const auto decoded = PropCodec<E>::validate(encoded, desc);
        AURORA_TEST_CHECK(decoded.ok());
        if (decoded.ok()) {
            AURORA_TEST_CHECK(decoded.value() == value);
        }
    };
    ok(TextAlign::Center);
    ok(TextDirection::RTL);
    ok(TextOverflow::Fade);
    ok(FontWeight::Bold);
    ok(FontStyle::Italic);
    ok(MainAxisSize::Max);
    ok(ScrollSnapAlignment::End);
    ok(MainAxisAlignment::SpaceAround);
    ok(CrossAxisAlignment::Stretch);
    ok(StackFit::Expand);
    ok(BoxFit::ScaleDown);
    ok(OverflowStrategy::Hidden);

    // 严格校验：旧线名/大小写变体/数字串/非字符串一律拒写并带静态候选 hint 与错误码。
    for (const char *bad : {"center", "Nope", "700", "bold"}) {
        const auto r = PropCodec<TextAlign>::validate(Json{bad}, desc);
        AURORA_TEST_CHECK(!r.ok());
        if (!r.ok()) {
            AURORA_TEST_CHECK(r.error().code_enum == ErrorCode::GeneralInvalidEnumValue);
            AURORA_TEST_CHECK(!r.error().hint().empty());
        }
    }
    const auto bad_name = PropCodec<FontWeight>::validate(Json{"Bold"}, desc);
    AURORA_TEST_CHECK(bad_name.ok() && bad_name.value() == FontWeight::Bold);
    AURORA_TEST_CHECK(!PropCodec<FontWeight>::validate(Json{"700"}, desc).ok());
    AURORA_TEST_CHECK(!PropCodec<FontWeight>::validate(Json{700}, desc).ok());

    const Json not_a_string = Json::array();
    AURORA_TEST_CHECK(!PropCodec<TextAlign>::validate(not_a_string, desc).ok());
    AURORA_TEST_CHECK(!PropCodec<TextDirection>::validate(not_a_string, desc).ok());
    AURORA_TEST_CHECK(!PropCodec<TextOverflow>::validate(not_a_string, desc).ok());
    AURORA_TEST_CHECK(!PropCodec<FontStyle>::validate(not_a_string, desc).ok());
    AURORA_TEST_CHECK(!PropCodec<MainAxisSize>::validate(not_a_string, desc).ok());
    AURORA_TEST_CHECK(!PropCodec<StackFit>::validate(not_a_string, desc).ok());
    AURORA_TEST_CHECK(!PropCodec<BoxFit>::validate(not_a_string, desc).ok());
}

AURORA_TEST_CASE(flags_codec_json_array_contract) {
    const PropDescriptor desc{};
    const TextDecoration deco = TextDecoration::Underline | TextDecoration::Overline;
    const Json dj = PropCodec<TextDecoration>::to_json(deco);
    AURORA_TEST_CHECK(dj.is_array() && dj.size() == 2);
    AURORA_TEST_CHECK_EQ(dj.at(0)->as_or<std::string>(""), "Underline");
    AURORA_TEST_CHECK_EQ(dj.at(1)->as_or<std::string>(""), "Overline");
    const auto roundtrip = PropCodec<TextDecoration>::validate(dj, desc);
    AURORA_TEST_CHECK(roundtrip.ok() && roundtrip.value() == deco);

    // None 单值落 ["None"]；零值只在数组长度为 1 时合法。
    const Json none_json = PropCodec<TextDecoration>::to_json(TextDecoration::None);
    AURORA_TEST_CHECK(none_json.is_array() && none_json.size() == 1);
    AURORA_TEST_CHECK_EQ(none_json.at(0)->as_or<std::string>(""), "None");
    const auto none_val = PropCodec<TextDecoration>::validate(none_json, desc);
    AURORA_TEST_CHECK(none_val.ok() && none_val.value() == TextDecoration::None);

    AURORA_TEST_CHECK_EQ(PropCodec<TextDecoration>::json_text(), "array");
    AURORA_TEST_CHECK(PropCodec<TextDecoration>::is_flags());

    // 非法形态：字符串单值、空数组、None 与其它成员并置、未知成员、非字符串元素、组合串。
    AURORA_TEST_CHECK(!PropCodec<TextDecoration>::validate(Json{"None"}, desc).ok());
    AURORA_TEST_CHECK(!PropCodec<TextDecoration>::validate(Json{"Underline"}, desc).ok());
    AURORA_TEST_CHECK(!PropCodec<TextDecoration>::validate(Json::array(), desc).ok());
    Json none_plus = Json::array();
    none_plus.push_back("None");
    none_plus.push_back("Underline");
    AURORA_TEST_CHECK(!PropCodec<TextDecoration>::validate(none_plus, desc).ok());
    Json garbage = Json::array();
    garbage.push_back("garbage");
    AURORA_TEST_CHECK(!PropCodec<TextDecoration>::validate(garbage, desc).ok());
    Json combo = Json::array();
    combo.push_back("Underline | Overline");
    AURORA_TEST_CHECK(!PropCodec<TextDecoration>::validate(combo, desc).ok());
    Json non_string = Json::array();
    non_string.push_back(1);
    AURORA_TEST_CHECK(!PropCodec<TextDecoration>::validate(non_string, desc).ok());

    // 字符串双形态：from_string 走 " | "；零值置位不允许与其它成员组合。
    const auto parsed = aurora::from_string<TextDecoration>("Underline | Overline");
    AURORA_TEST_CHECK(parsed.ok() && parsed.value() == deco);
    AURORA_TEST_CHECK_EQ(aurora::to_string(deco), "Underline | Overline");
    AURORA_TEST_CHECK(!aurora::from_string<TextDecoration>("None | Underline").ok());
    AURORA_TEST_CHECK(!aurora::from_string<TextDecoration>("Underline|Garbage").ok());
    AURORA_TEST_CHECK_EQ(aurora::to_string(TextDecoration::None), "None");
}

AURORA_TEST_CASE(from_string_returns_result_with_fallback) {
    const auto good = aurora::from_string<TextAlign>("Center");
    AURORA_TEST_CHECK(good.ok());
    AURORA_TEST_CHECK_EQ(good.value(), TextAlign::Center);
    AURORA_TEST_CHECK_EQ(aurora::from_string<TextAlign>("center").value_or(TextAlign::Left), TextAlign::Left);
    const auto bad = aurora::from_string<TextAlign>("Nope");
    AURORA_TEST_CHECK(!bad.ok());
    if (!bad.ok()) {
        AURORA_TEST_CHECK(bad.error().code_enum == ErrorCode::GeneralInvalidEnumValue);
        AURORA_TEST_CHECK(!bad.error().hint().empty());
    }
    AURORA_TEST_CHECK_EQ(bad.value_or(TextAlign::Left), TextAlign::Left);
}

}  // namespace aurora::test_cases::utest_props_io
