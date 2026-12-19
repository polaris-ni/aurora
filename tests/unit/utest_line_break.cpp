/// 测试类型: unit
/// 目标单元: include/aurora/render/line_break.h
/// 测试说明: 覆盖 UAX #14 务实子集的断行判定与切行——
///   - 断行类：空白 / 全角空格、双向黏附（NBSP/ZWJ）、向后黏附（组合符/变体选择符）、
///     CJK、开合括号与句读、连字符、普通字母。
///   - 断点判定：词内不断、CJK 边界可断、句读后接字母可断、开括号后不可断、空白前不可断、
///     NBSP 前后都不可断、连字符前不可断。
///   - 行尾禁则：断点落在「开括号 + 空白」之后时，裁掉空白后行末只剩开括号 ⇒ 不可断。
///   - 切行：CJK 无空格文本按字断、句读不落行首、NBSP 不成断点、行内容为原文精确子串、
///     行首码点下标可还原、纯空白与超窄宽度不死循环。

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "aurora/core/utf8.h"
#include "aurora/render/line_break.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_line_break {

namespace {

using aurora::render::detail::can_break_at;
using aurora::render::detail::can_break_between;
using aurora::render::detail::line_break_class;
using aurora::render::detail::LineBreakClass;
using aurora::render::detail::wrap_utf8;

/// @brief 桩度量：每码点 10 单位，与真实字体无关，只用来定行宽。
/// @param line 待度量的行内容。
/// @return 码点数 × 10。
[[nodiscard]] auto stub_measure(std::string_view line) -> float {
    std::size_t cps = 0;
    for (std::size_t i = 0; i < line.size();) {
        const auto b = static_cast<unsigned char>(line[i]);
        std::size_t step = 1;
        if ((b & 0xE0U) == 0xC0U) {
            step = 2;
        } else if ((b & 0xF0U) == 0xE0U) {
            step = 3;
        } else if ((b & 0xF8U) == 0xF0U) {
            step = 4;
        }
        i += step;
        ++cps;
    }
    return static_cast<float>(cps) * 10.0F;
}

/// @brief 切行并把每行还原成字符串，便于断言行内容。
[[nodiscard]] auto wrap_text(const std::string &text, float max_w) -> std::vector<std::string> {
    const auto lines = wrap_utf8(text, max_w, stub_measure);
    std::vector<std::string> out;
    out.reserve(lines.size());
    for (const auto &l : lines) {
        out.push_back(text.substr(l.byte_begin, l.byte_end - l.byte_begin));
    }
    return out;
}

}  // namespace

// ---- 断行类 ----

AURORA_TEST_CASE(line_break_class_whitespace) {
    AURORA_TEST_CHECK_EQ(line_break_class(U' '), LineBreakClass::SP);
    AURORA_TEST_CHECK_EQ(line_break_class(U'\t'), LineBreakClass::SP);
    AURORA_TEST_CHECK_EQ(line_break_class(U'\u3000'), LineBreakClass::SP);  // 全角空格必须可断
}

AURORA_TEST_CASE(line_break_class_glue_splits_into_two_kinds) {
    // NBSP / ZWJ：前后都不可断（双向黏附）。
    AURORA_TEST_CHECK_EQ(line_break_class(U'\u00A0'), LineBreakClass::NB);
    AURORA_TEST_CHECK_EQ(line_break_class(U'\u200D'), LineBreakClass::NB);
    // 组合符 / 变体选择符：只保证其前不可断（向后黏附到基字）。
    AURORA_TEST_CHECK_EQ(line_break_class(U'\u0301'), LineBreakClass::GL);
    AURORA_TEST_CHECK_EQ(line_break_class(U'\uFE0F'), LineBreakClass::GL);
}

AURORA_TEST_CASE(line_break_class_cjk_and_punctuation) {
    AURORA_TEST_CHECK_EQ(line_break_class(U'中'), LineBreakClass::ID);
    AURORA_TEST_CHECK_EQ(line_break_class(U'あ'), LineBreakClass::ID);
    AURORA_TEST_CHECK_EQ(line_break_class(U'한'), LineBreakClass::ID);
    // 句读是行首禁则，全角也必须先被摘走而不是落进 CJK 区间。
    AURORA_TEST_CHECK_EQ(line_break_class(U'\u3002'), LineBreakClass::CL);  // 。
    AURORA_TEST_CHECK_EQ(line_break_class(U'\uFF0C'), LineBreakClass::CL);  // ，
    AURORA_TEST_CHECK_EQ(line_break_class(U'\u3001'), LineBreakClass::CL);  // 、
    AURORA_TEST_CHECK_EQ(line_break_class(U'\uFF08'), LineBreakClass::OP);  // （
    AURORA_TEST_CHECK_EQ(line_break_class(U'\u300C'), LineBreakClass::OP);  // 「
}

AURORA_TEST_CASE(line_break_class_latin_and_hyphen) {
    AURORA_TEST_CHECK_EQ(line_break_class(U'a'), LineBreakClass::AL);
    AURORA_TEST_CHECK_EQ(line_break_class(U'5'), LineBreakClass::AL);
    AURORA_TEST_CHECK_EQ(line_break_class(U'-'), LineBreakClass::HY);
    AURORA_TEST_CHECK_EQ(line_break_class(U'\u2014'), LineBreakClass::HY);  // 破折号
}

// ---- 断点判定 ----

AURORA_TEST_CASE(can_break_between_word_internal_is_false) {
    AURORA_TEST_CHECK_FALSE(can_break_between(LineBreakClass::AL, LineBreakClass::AL));
}

AURORA_TEST_CASE(can_break_between_cjk_boundary_is_true) {
    AURORA_TEST_CHECK_TRUE(can_break_between(LineBreakClass::ID, LineBreakClass::ID));
    AURORA_TEST_CHECK_TRUE(can_break_between(LineBreakClass::ID, LineBreakClass::AL));
    AURORA_TEST_CHECK_TRUE(can_break_between(LineBreakClass::AL, LineBreakClass::ID));
}

AURORA_TEST_CASE(can_break_between_punctuation_rules) {
    // 句读之后接字母可断（中文句号后接英文是常见混排，断在句读后是对的）。
    AURORA_TEST_CHECK_TRUE(can_break_between(LineBreakClass::CL, LineBreakClass::AL));
    // 开括号之后不可断（行尾禁则）；句读之前不可断（行首禁则）。
    AURORA_TEST_CHECK_FALSE(can_break_between(LineBreakClass::OP, LineBreakClass::AL));
    AURORA_TEST_CHECK_FALSE(can_break_between(LineBreakClass::AL, LineBreakClass::CL));
    // 空白前不断，空白后可断。
    AURORA_TEST_CHECK_FALSE(can_break_between(LineBreakClass::AL, LineBreakClass::SP));
    AURORA_TEST_CHECK_TRUE(can_break_between(LineBreakClass::SP, LineBreakClass::AL));
    // 连字符后断、之前不断。
    AURORA_TEST_CHECK_TRUE(can_break_between(LineBreakClass::HY, LineBreakClass::AL));
    AURORA_TEST_CHECK_FALSE(can_break_between(LineBreakClass::AL, LineBreakClass::HY));
}

AURORA_TEST_CASE(can_break_between_nbsp_blocks_both_sides) {
    // NBSP 前不可断、后也不可断（UAX #14 LB12 `GL ×`）——只挡一侧会让 NBSP 的「不换行」失效。
    AURORA_TEST_CHECK_FALSE(can_break_between(LineBreakClass::AL, LineBreakClass::NB));
    AURORA_TEST_CHECK_FALSE(can_break_between(LineBreakClass::NB, LineBreakClass::AL));
    // 组合符：其前不可断，其后可断。
    AURORA_TEST_CHECK_FALSE(can_break_between(LineBreakClass::AL, LineBreakClass::GL));
    AURORA_TEST_CHECK_TRUE(can_break_between(LineBreakClass::GL, LineBreakClass::AL));
}

AURORA_TEST_CASE(can_break_at_rejects_line_ending_with_open_paren) {
    // 「（ 」后断点：裁掉尾随空白后行末是开括号 ⇒ 行尾禁则命中，不可断。
    const std::vector<char32_t> cps{U'\uFF08', U' '};
    AURORA_TEST_CHECK_FALSE(can_break_at(cps, 2U));
    // 对照：「（A」之后行末是字母 ⇒ 可断（b 必须落在文本内部，故补一个尾字符）。
    const std::vector<char32_t> cps2{U'\uFF08', U'A', U'\u4E2D'};
    AURORA_TEST_CHECK_TRUE(can_break_at(cps2, 2U));
}

// ---- 切行 ----

// CJK-LITERAL: cjk-fixture - line-break fixture must be Han to exercise ideographic break opportunities
AURORA_TEST_CASE(wrap_cjk_breaks_between_ideographs) {
    // 中文无空格：既有实现把整段当一个超长词逐字硬折；这里应在任意字间正常断行。
    const std::string han = "你好世界";
    const auto lines = wrap_text(han, 30.0F);  // 每行 3 字
    AURORA_TEST_REQUIRE_EQ(lines.size(), static_cast<std::size_t>(2));
    // 期望值由同一夹具切片派生，避免第二份中文字面量。
    AURORA_TEST_CHECK_EQ(lines[0], utf8_cp_slice(han, 0, 3));
    AURORA_TEST_CHECK_EQ(lines[1], utf8_cp_slice(han, 3, 1));
}

// CJK-LITERAL: cjk-fixture - ideographic full stop is the line-start prohibition this case pins
AURORA_TEST_CASE(wrap_keeps_closing_punctuation_off_line_start) {
    // 「你好。世界」宽 3 字：行首禁则使句号不能落到第二行行首 ⇒ 第一行多带一个句号。
    const std::string han = "你好。世界";
    const auto lines = wrap_text(han, 30.0F);
    AURORA_TEST_REQUIRE_EQ(lines.size(), static_cast<std::size_t>(2));
    AURORA_TEST_CHECK_EQ(lines[0], utf8_cp_slice(han, 0, 3));  // 你好。
    AURORA_TEST_CHECK_EQ(lines[1], utf8_cp_slice(han, 3, 2));  // 世界
}

// CJK-LITERAL: cjk-fixture - fullwidth parentheses are the line-end prohibition this case pins
AURORA_TEST_CASE(wrap_keeps_opening_punctuation_off_line_end) {
    // 「（测试）」宽 2 字：行尾禁则使开括号不能留在行末（它会跟着下一行）。
    const std::string paren = "（测试）";
    const auto lines = wrap_text(paren, 20.0F);
    AURORA_TEST_REQUIRE_EQ(lines.size(), static_cast<std::size_t>(2));
    AURORA_TEST_CHECK_EQ(lines[0], utf8_cp_slice(paren, 0, 2));  // （测
    AURORA_TEST_CHECK_EQ(lines[1], utf8_cp_slice(paren, 2, 2));  // 试）
}

AURORA_TEST_CASE(wrap_latin_breaks_at_spaces_and_drops_them) {
    const auto lines = wrap_text("hello world", 50.0F);
    AURORA_TEST_REQUIRE_EQ(lines.size(), static_cast<std::size_t>(2));
    AURORA_TEST_CHECK_EQ(lines[0], std::string{"hello"});
    AURORA_TEST_CHECK_EQ(lines[1], std::string{"world"});
}

AURORA_TEST_CASE(wrap_nbsp_is_not_a_break_opportunity) {
    // 宽度刚好放得下整段 ⇒ 一行；把 NBSP 换成空格则同一宽度下会断成两行。
    const auto kept = wrap_text("aa\u00A0bb", 60.0F);
    AURORA_TEST_REQUIRE_EQ(kept.size(), static_cast<std::size_t>(1));
    const auto split = wrap_text("aa bb", 30.0F);
    AURORA_TEST_REQUIRE_EQ(split.size(), static_cast<std::size_t>(2));
}

AURORA_TEST_CASE(wrap_line_content_is_exact_substring) {
    // 连续空格不再被折叠：行内容必须是原文的精确子串（折叠会让行首码点下标换算失真）。
    const auto lines = wrap_text("a  b", 90.0F);
    AURORA_TEST_REQUIRE_EQ(lines.size(), static_cast<std::size_t>(1));
    AURORA_TEST_CHECK_EQ(lines[0], std::string{"a  b"});
}

AURORA_TEST_CASE(wrap_reports_first_cp_of_each_line) {
    const std::string text = "ab cd ef";
    const auto lines = wrap_utf8(text, 50.0F, stub_measure);
    AURORA_TEST_REQUIRE_EQ(lines.size(), static_cast<std::size_t>(2));
    AURORA_TEST_CHECK_EQ(lines[0].first_cp, static_cast<std::size_t>(0));
    // 第一行是 "ab cd"（5 码点），断点处的空格不入行，第二行从下标 6 的 'e' 起。
    AURORA_TEST_CHECK_EQ(lines[1].first_cp, static_cast<std::size_t>(6));
}

AURORA_TEST_CASE(wrap_all_whitespace_yields_single_empty_line) {
    const auto lines = wrap_utf8("   ", 10.0F, stub_measure);
    AURORA_TEST_REQUIRE_EQ(lines.size(), static_cast<std::size_t>(1));
    AURORA_TEST_CHECK_EQ(lines[0].byte_begin, static_cast<std::size_t>(0));
    AURORA_TEST_CHECK_EQ(lines[0].byte_end, static_cast<std::size_t>(0));
}

AURORA_TEST_CASE(wrap_empty_text_yields_single_empty_line) {
    const auto lines = wrap_utf8("", 10.0F, stub_measure);
    AURORA_TEST_REQUIRE_EQ(lines.size(), static_cast<std::size_t>(1));
    AURORA_TEST_CHECK_EQ(lines[0].byte_begin, static_cast<std::size_t>(0));
    AURORA_TEST_CHECK_EQ(lines[0].byte_end, static_cast<std::size_t>(0));
}

AURORA_TEST_CASE(wrap_narrow_width_always_advances) {
    // 极窄宽度：每码点一行，且不得死循环（本用例能返回即说明前进性成立）。
    const auto lines = wrap_text("abcdefghij", 1.0F);
    AURORA_TEST_REQUIRE_EQ(lines.size(), static_cast<std::size_t>(10));
    AURORA_TEST_CHECK_EQ(lines.front(), std::string{"a"});
    AURORA_TEST_CHECK_EQ(lines.back(), std::string{"j"});
}

AURORA_TEST_CASE(wrap_nbsp_cluster_is_not_split_by_emergency_break) {
    // 整段没有一个合法断点且宽度不够：应急硬折也不得断在 NBSP 之前——那等于让「不换行」失效，
    // 也会把「基字 + NBSP」拆到两行。宁可让本行略微超宽。
    const std::string nbsp = "\u00A0";
    const auto lines = wrap_text("aaaa\u00A0bbbb", 60.0F);
    AURORA_TEST_REQUIRE_TRUE(lines.size() >= static_cast<std::size_t>(2));
    for (const auto &l : lines) {
        AURORA_TEST_CHECK_FALSE(l.starts_with(nbsp));
    }
}

}  // namespace aurora::test_cases::utest_line_break
