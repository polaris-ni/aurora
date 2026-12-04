// Aurora — 内部断行（UAX #14 务实子集）实现，见 line_break.h。
// 纯函数，不依赖 FreeType/HarfBuzz，可独立单测。
#include "aurora/render/line_break.h"

#include <algorithm>

#include "aurora/core/utf8.h"

namespace aurora::render::detail {

namespace {

/// @brief 已解码的一个码点及其在源串中的字节区间。
struct Decoded {
    char32_t cp;
    std::size_t begin;
    std::size_t end;
};

/// @brief 解码 `s[i]` 起始的码点。
/// @param s 源字节串。
/// @param i 起始字节下标。
/// @param len 该码点的字节数（由 `utf8_cp_len` 取得）。
/// @return 解出的码点；非法/截断序列按单字节回退。
[[nodiscard]] auto decode_at(const std::string &s, std::size_t i, std::size_t len) -> char32_t {
    const auto b0 = static_cast<unsigned char>(s[i]);
    if (len <= 1U || i + len > s.size()) {
        return b0;
    }
    const auto cont = [&](std::size_t k) -> unsigned { return static_cast<unsigned char>(s[i + k]) & 0x3FU; };
    if (len == 2U) {
        return static_cast<char32_t>(((b0 & 0x1FU) << 6U) | cont(1U));
    }
    if (len == 3U) {
        return static_cast<char32_t>(((b0 & 0x0FU) << 12U) | (cont(1U) << 6U) | cont(2U));
    }
    return static_cast<char32_t>(((b0 & 0x07U) << 18U) | (cont(1U) << 12U) | (cont(2U) << 6U) | cont(3U));
}

/// @brief 把区间 `[from, to)` 尾部的可断空白裁掉。
/// @param cps 码点序列。
/// @param from 区间起（含）。
/// @param to 区间止（不含）。
/// @return 裁掉尾部空白后的区间止下标。
[[nodiscard]] auto trim_trailing_space(std::span<const char32_t> cps, std::size_t from, std::size_t to) -> std::size_t {
    std::size_t e = to;
    while (e > from && line_break_class(cps[e - 1U]) == LineBreakClass::SP) {
        --e;
    }
    return e;
}

}  // namespace

auto line_break_class(char32_t cp) -> LineBreakClass {
    // 双向黏附：不换行空格、词连接符、窄不换行空格、零宽连接符（ZWJ）、零宽不换行空格。
    // UAX #14 LB12 `GL ×`：这类字符前后都不许断。
    if (cp == 0x00A0U || cp == 0x2007U || cp == 0x202FU || cp == 0x2060U || cp == 0x200DU || cp == 0xFEFFU) {
        return LineBreakClass::NB;
    }
    // 向后黏附：组合附加符、变体选择符、emoji 肤色修饰符——必须跟在其基字之后，
    // 但**断在其后是合法的**（基字 + 组合符构成完整字形簇）。
    if ((cp >= 0x0300U && cp <= 0x036FU) || (cp >= 0xFE00U && cp <= 0xFE0FU) || (cp >= 0x1F3FBU && cp <= 0x1F3FFU)) {
        return LineBreakClass::GL;
    }
    // 可断空白：空格、Tab、全角空格与各类排版空格（U+2000–U+200A / U+205F / U+1680）。
    if (cp == 0x0020U || cp == 0x0009U || cp == 0x3000U || cp == 0x1680U || (cp >= 0x2000U && cp <= 0x200AU) ||
        cp == 0x205FU) {
        return LineBreakClass::SP;
    }
    // 行尾禁则：开括号与起始引号（半角 + 全角 + CJK 括号族）。
    if (cp == 0x0028U || cp == 0x005BU || cp == 0x007BU || cp == 0x00ABU || cp == 0x2018U || cp == 0x201CU ||
        cp == 0x3008U || cp == 0x300AU || cp == 0x300CU || cp == 0x300EU || cp == 0x3010U || cp == 0x3014U ||
        cp == 0x3016U || cp == 0x3018U || cp == 0x301AU || cp == 0xFF08U || cp == 0xFF3BU || cp == 0xFF5BU ||
        cp == 0xFF5FU || cp == 0xFF62U) {
        return LineBreakClass::OP;
    }
    // 行首禁则：闭括号、句读、长音符、省略号、波浪与后置符号。
    if (cp == 0x0029U || cp == 0x005DU || cp == 0x007DU || cp == 0x00BBU || cp == 0x2019U || cp == 0x201DU ||
        cp == 0x2026U || cp == 0x2025U || cp == 0x3001U || cp == 0x3002U || cp == 0x3009U || cp == 0x300BU ||
        cp == 0x300DU || cp == 0x300FU || cp == 0x3011U || cp == 0x3015U || cp == 0x3017U || cp == 0x3019U ||
        cp == 0x301BU || cp == 0x30FBU || cp == 0x30FCU || cp == 0x3005U || cp == 0x309DU || cp == 0x309EU ||
        cp == 0xFF01U || cp == 0xFF09U || cp == 0xFF0CU || cp == 0xFF0EU || cp == 0xFF1AU || cp == 0xFF1BU ||
        cp == 0xFF1FU || cp == 0xFF3DU || cp == 0xFF5DU || cp == 0xFF60U || cp == 0xFF61U || cp == 0xFF63U ||
        cp == 0xFF64U || cp == 0xFF65U || cp == 0xFF67U || cp == 0xFF69U || cp == 0xFF6AU || cp == 0xFF6BU ||
        cp == 0xFF6CU || cp == 0xFF6DU || cp == 0xFF6EU || cp == 0xFF6FU || cp == 0xFF70U || cp == 0xFF9EU ||
        cp == 0xFF9FU) {
        return LineBreakClass::CL;
    }
    // 连字符与破折号：其后可断（UAX #14 允许 HY 之后断行）。
    if (cp == 0x002DU || cp == 0x2010U || cp == 0x2013U || cp == 0x2014U || cp == 0xFF0DU) {
        return LineBreakClass::HY;
    }
    // CJK：谚文字母、康熙/部首、CJK 符号与标点、假名、汉字（含扩展 A/B+）、全角字母数字、emoji 主体。
    if ((cp >= 0x1100U && cp <= 0x11FFU) || (cp >= 0x2E80U && cp <= 0x303EU) || (cp >= 0x3041U && cp <= 0x33FFU) ||
        (cp >= 0x3400U && cp <= 0x4DBFU) || (cp >= 0x4E00U && cp <= 0x9FFFU) || (cp >= 0xA000U && cp <= 0xA4CFU) ||
        (cp >= 0xAC00U && cp <= 0xD7A3U) || (cp >= 0xF900U && cp <= 0xFAFFU) || (cp >= 0xFE30U && cp <= 0xFE4FU) ||
        (cp >= 0xFF00U && cp <= 0xFF60U) || (cp >= 0xFFE0U && cp <= 0xFFE6U) || (cp >= 0x1F300U && cp <= 0x1FAFFU) ||
        (cp >= 0x20000U && cp <= 0x2FFFDU)) {
        return LineBreakClass::ID;
    }
    return LineBreakClass::AL;
}

auto can_break_between(LineBreakClass prev, LineBreakClass next) -> bool {
    if (next == LineBreakClass::GL || next == LineBreakClass::NB) {
        return false;  // 组合符 / 变体选择符 / NBSP / ZWJ：断在其前会拆开字形簇
    }
    if (prev == LineBreakClass::NB) {
        return false;  // UAX #14 LB12 `GL ×`：NBSP / ZWJ 之后同样不可断
    }
    if (next == LineBreakClass::SP) {
        return false;  // UAX #14 LB7：空白前不断（行首不会出现空白）
    }
    if (prev == LineBreakClass::OP) {
        return false;  // 行尾禁则：开括号后不断
    }
    if (next == LineBreakClass::CL) {
        return false;  // 行首禁则：句读与闭括号前不断
    }
    if (next == LineBreakClass::HY) {
        return false;  // 连字符留在行尾，不许它单独跑到行首
    }
    if (prev == LineBreakClass::SP || prev == LineBreakClass::HY) {
        return true;
    }
    // 词内（字母数字相邻）不可断；其余边界——含「句读之后接拉丁字母」「CJK 与拉丁交界」——可断。
    return !(prev == LineBreakClass::AL && next == LineBreakClass::AL);
}

auto can_break_at(std::span<const char32_t> cps, std::size_t b) -> bool {
    if (b == 0U || b >= cps.size()) {
        return false;
    }
    if (!can_break_between(line_break_class(cps[b - 1U]), line_break_class(cps[b]))) {
        return false;
    }
    // 行尾禁则必须判在**裁掉尾随空白之后**的末字符上：断点落在「开括号 + 空白」之后时，
    // 空白不入行，行末就只剩那个开括号——只看相邻两码点会漏掉这一类。
    const std::size_t e = trim_trailing_space(cps, 0U, b);
    return e == 0U || line_break_class(cps[e - 1U]) != LineBreakClass::OP;
}

auto wrap_utf8(const std::string &text, float max_w, const std::function<float(std::string_view)> &measure)
    -> std::vector<WrappedLine> {
    // 1) 解码成码点序列，保留每码点的字节区间。
    std::vector<Decoded> cps;
    cps.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t cl = static_cast<std::size_t>(utf8_cp_len(static_cast<unsigned char>(text[i])));
        const std::size_t e = std::min(text.size(), i + cl);
        cps.push_back(Decoded{.cp = decode_at(text, i, cl), .begin = i, .end = e});
        i = e;
    }
    const std::size_t n = cps.size();
    if (n == 0U) {
        return {WrappedLine{.byte_begin = 0U, .byte_end = 0U, .first_cp = 0U}};
    }

    std::vector<char32_t> flat;
    flat.reserve(n);
    for (const Decoded &c : cps) {
        flat.push_back(c.cp);
    }
    const std::span<const char32_t> view{flat};

    if (max_w <= 0.0F) {
        return {WrappedLine{.byte_begin = 0U, .byte_end = text.size(), .first_cp = 0U}};
    }

    // 2) 候选断点（码点下标，含义为「可在此码点之前断行」），升序。
    std::vector<std::size_t> cands;
    cands.reserve(n);
    for (std::size_t b = 1; b < n; ++b) {
        if (can_break_at(view, b)) {
            cands.push_back(b);
        }
    }

    // 3) [from, to) 的行内容宽度：尾随可断空白不计入（断点处的空白不入行）。
    const auto width = [&](std::size_t from, std::size_t to) -> float {
        const std::size_t e = trim_trailing_space(view, from, to);
        if (e == from) {
            return 0.0F;
        }
        return measure(std::string_view{text}.substr(cps[from].begin, cps[e - 1U].end - cps[from].begin));
    };

    std::vector<WrappedLine> out;
    std::size_t s = 0;
    while (true) {
        // 行首空白不入行（与既有行为一致：空白不占行首）。
        while (s < n && line_break_class(cps[s].cp) == LineBreakClass::SP) {
            ++s;
        }
        if (s >= n) {
            break;
        }
        std::size_t best = 0;
        if (width(s, n) <= max_w) {
            best = n;  // 剩余文本整段放得下
        } else {
            // 前缀宽度随长度单调不减 ⇒ 可在候选断点上二分，取「放得下的最远断点」。
            const auto first = std::lower_bound(cands.begin(), cands.end(), s + 1U);
            const std::size_t first_idx = static_cast<std::size_t>(first - cands.begin());
            std::size_t lo = first_idx;
            std::size_t hi = cands.size();
            while (lo < hi) {
                const std::size_t mid = lo + ((hi - lo) / 2U);
                if (width(s, cands[mid]) <= max_w) {
                    lo = mid + 1U;
                } else {
                    hi = mid;
                }
            }
            if (lo > first_idx) {
                best = cands[lo - 1U];
            } else {
                // 没有任何候选断点放得下 ⇒ 应急硬折：逐码点推进，至少收一个码点以保证前进。
                std::size_t b = s + 1U;
                while (b < n && width(s, b + 1U) <= max_w) {
                    ++b;
                }
                // 黏附类宁可让本行略微超宽，也不得断在其前：拆开字形簇（组合符 / 变体选择符）
                // 或让 NBSP 失效，比超宽几个像素难接受得多——这一步按字符类推进，不按宽度。
                while (b < n && (line_break_class(cps[b].cp) == LineBreakClass::GL ||
                                 line_break_class(cps[b].cp) == LineBreakClass::NB)) {
                    ++b;
                }
                // 禁则补救（有界窗口）：应急位置若违反禁则，就近回退到最近的合法断点（禁则优先）；
                // 窗口内没有合法断点时**保持当前位置**——此时禁则只能让步，硬回退只会把行越切越碎
                // （一个码点一行的退化正是这么来的）。窗口取 8 足够覆盖单字符禁则 + 若干尾随空白。
                constexpr std::size_t kinsoku_backoff = 8U;
                if (!can_break_at(view, b)) {
                    for (std::size_t back = b; back > s + 1U && b - back < kinsoku_backoff;) {
                        --back;
                        if (can_break_at(view, back)) {
                            b = back;
                            break;
                        }
                    }
                }
                best = b;
            }
        }
        const std::size_t end = trim_trailing_space(view, s, best);
        out.push_back(WrappedLine{
            .byte_begin = cps[s].begin,
            .byte_end = cps[end - 1U].end,
            .first_cp = s,
        });
        s = best;
    }
    if (out.empty()) {
        out.push_back(WrappedLine{.byte_begin = 0U, .byte_end = 0U, .first_cp = 0U});
    }
    return out;
}

}  // namespace aurora::render::detail
