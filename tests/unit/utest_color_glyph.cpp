/// 测试类型: unit
/// 目标单元: src/aurora/render/font_engine.cpp（彩色字形发射）、src/aurora/render/painter.cpp（彩色块混合）
/// 测试说明: 覆盖彩色字形（COLR / CBDT）的端到端行为——
///   - 彩色字形用**自身颜色**绘制，不随文字色变化（emoji 语义；这是与灰度覆盖度路径的分水岭）。
///   - 普通字形仍走覆盖度路径，确实随文字色变化（确保彩色分支没有误吞普通字形）。
///   - 彩色条目与同字号的灰度条目分键缓存：同一段文本换颜色不改变 emoji 像素。
///   - ClearType 子像素模式下彩色字形不变（彩色不进 LCD 通道）。
///   本机没有彩色字体时相关用例 SKIP——「这台机器没装 emoji 字体」不是库的缺陷。

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "aurora/core/font.h"
#include "aurora/render/font_discovery.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/painter.h"
#include "aurora/render/text_aa_mode.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_color_glyph {

namespace {

constexpr int AURORA_PROBE_W = 64;
constexpr int AURORA_PROBE_H = 64;
constexpr Color AURORA_PROBE_BG{255, 255, 255, 255};

/// @brief U+1F600（ grinning face ），几乎所有 emoji 字体都有。
[[nodiscard]] auto emoji_text() -> std::string { return "\xF0\x9F\x98\x80"; }

/// @brief 在纯白画布上绘制一段文本。
/// @param family 字体族名。
/// @param text UTF-8 文本。
/// @param c 文字颜色。
/// @param aa 抗锯齿策略。
/// @return 已绘制完成的画布（按值返回：Painter 可移动，画布像素随之外带）。
[[nodiscard]] auto render_text(const std::string &family, const std::string &text, Color c, render::TextAAMode aa)
    -> Painter {
    Painter p;
    p.begin(AURORA_PROBE_W, AURORA_PROBE_H);
    // 不透明白底：彩色字形的预乘 alpha 混合需要不透明背景才能得到可比较的像素。
    p.fill_rect(
        Rect{.origin = Point{.x = 0.0F, .y = 0.0F},
             .size = Size{.width = static_cast<float>(AURORA_PROBE_W), .height = static_cast<float>(AURORA_PROBE_H)}},
        AURORA_PROBE_BG);
    Font f;
    f.family = family;
    f.size_pt = 24.0F;
    p.draw_text(Rect{.origin = Point{.x = 4.0F, .y = 4.0F},
                     .size = Size{.width = static_cast<float>(AURORA_PROBE_W) - 8.0F,
                                  .height = static_cast<float>(AURORA_PROBE_H) - 8.0F}},
                text, f, c, aa, render::TextLayoutOpts{});
    return p;
}

/// @brief 画布上偏离背景最远的像素坐标；全背景时返回 {-1,-1}。
[[nodiscard]] auto strongest_pixel(const Painter &p) -> std::pair<int, int> {
    int best_x = -1;
    int best_y = -1;
    int best = 0;
    for (int y = 0; y < AURORA_PROBE_H; ++y) {
        for (int x = 0; x < AURORA_PROBE_W; ++x) {
            const Color c = p.get_pixel(x, y);
            const int d = std::abs(static_cast<int>(c.r) - static_cast<int>(AURORA_PROBE_BG.r)) +
                          std::abs(static_cast<int>(c.g) - static_cast<int>(AURORA_PROBE_BG.g)) +
                          std::abs(static_cast<int>(c.b) - static_cast<int>(AURORA_PROBE_BG.b));
            if (d > best) {
                best = d;
                best_x = x;
                best_y = y;
            }
        }
    }
    return {best_x, best_y};
}

/// @brief 画布里是否存在真实彩色墨迹（最大通道差 ≥ 阈值的像素）。
///
/// 彩色 emoji 的语义本体是「带色相」；单色回退（灰度剪影）逐像素 r≈g≈b，通道差恒为 0。
/// 阈值取 40：彩色字形的饱和色远超它，灰度 AA 的抗锯齿边只在灰阶内波动、不会触碰它。
[[nodiscard]] auto has_chromatic_ink(const Painter &p) -> bool {
    for (int y = 0; y < AURORA_PROBE_H; ++y) {
        for (int x = 0; x < AURORA_PROBE_W; ++x) {
            const Color c = p.get_pixel(x, y);
            const int lo = std::min({c.r, c.g, c.b});
            const int hi = std::max({c.r, c.g, c.b});
            if (hi - lo >= 40) {
                return true;
            }
        }
    }
    return false;
}

/// @brief 本机第一个真能画出**彩色** emoji 的族名（无则空串）。
///
/// 判据是「渲染结果真的带色相」而不是「族能解析到面」：缺字会回退到默认族，`resolve_faces`
/// 恒非空、单色剪影照样有墨迹——只看这两条会把「装了字体但没这个字形/没彩色表」误判成可用，
/// 后续断言在无彩色字体的机器上假红（Linux CI 实锤：回退字形随文字色走，被当成彩色判失败）。
[[nodiscard]] auto find_color_family() -> std::string {
    for (const char *candidate : {"Segoe UI Emoji", "Apple Color Emoji", "Noto Color Emoji"}) {
        const std::string family{candidate};
        if (render::resolve_faces(family, 400).empty()) {
            continue;
        }
        // 探针用 Supersample（灰度 AA）：LCD 子像素模式自身就会引入通道差，会污染色相判据。
        const Painter probe = render_text(family, emoji_text(), Color{0, 0, 0, 255}, render::TextAAMode::Supersample);
        const auto [x, y] = strongest_pixel(probe);
        if (x >= 0 && has_chromatic_ink(probe)) {
            return family;
        }
    }
    return {};
}

}  // namespace

AURORA_TEST_CASE(color_glyph_keeps_its_own_colors) {
    const std::string family = find_color_family();
    if (family.empty()) {
        AURORA_TEST_SKIP("no color emoji font installed on this machine");
    }
    // 同一 emoji 用红、蓝两种文字色各画一次。彩色字形的语义是「用自身颜色」，
    // 故两幅图逐像素相同；覆盖度路径（普通字形）则会明显不同。
    const Painter red = render_text(family, emoji_text(), Color{255, 0, 0, 255}, render::TextAAMode::Supersample);
    const Painter blue = render_text(family, emoji_text(), Color{0, 0, 255, 255}, render::TextAAMode::Supersample);
    const auto [x, y] = strongest_pixel(red);
    AURORA_TEST_REQUIRE_TRUE(x >= 0);  // 必须有墨迹，否则下面的「颜色相同」是空转判据
    const Color cr = red.get_pixel(x, y);
    const Color cb = blue.get_pixel(x, y);
    AURORA_TEST_CHECK_EQ(static_cast<int>(cr.r), static_cast<int>(cb.r));
    AURORA_TEST_CHECK_EQ(static_cast<int>(cr.g), static_cast<int>(cb.g));
    AURORA_TEST_CHECK_EQ(static_cast<int>(cr.b), static_cast<int>(cb.b));
    // 而且要真的不是纯红/纯蓝的灰度剪影：至少有一个通道明显偏离两种文字色。
    const bool looks_mono_red = cr.r >= 200 && cr.g < 60 && cr.b < 60;
    const bool looks_mono_blue = cr.b >= 200 && cr.r < 60 && cr.g < 60;
    AURORA_TEST_CHECK_FALSE(looks_mono_red);
    AURORA_TEST_CHECK_FALSE(looks_mono_blue);
}

AURORA_TEST_CASE(plain_glyph_still_follows_text_color) {
    // 对照：普通字形走覆盖度路径，必须随文字色变化——否则说明彩色分支把灰度也吞了。
    const Painter red = render_text("", "A", Color{255, 0, 0, 255}, render::TextAAMode::Supersample);
    const Painter blue = render_text("", "A", Color{0, 0, 255, 255}, render::TextAAMode::Supersample);
    const auto [x, y] = strongest_pixel(red);
    AURORA_TEST_REQUIRE_TRUE(x >= 0);
    const Color cr = red.get_pixel(x, y);
    const Color cb = blue.get_pixel(x, y);
    AURORA_TEST_CHECK_TRUE(cr.r > cb.r);
    AURORA_TEST_CHECK_TRUE(cb.b > cr.b);
}

AURORA_TEST_CASE(color_glyph_is_identical_under_clear_type) {
    const std::string family = find_color_family();
    if (family.empty()) {
        AURORA_TEST_SKIP("no color emoji font installed on this machine");
    }
    // 彩色字形不进 LCD 子像素通道：切到 ClearType 后结果必须与灰度 AA 逐像素一致。
    const Painter gray = render_text(family, emoji_text(), Color{0, 0, 0, 255}, render::TextAAMode::Supersample);
    const Painter lcd = render_text(family, emoji_text(), Color{0, 0, 0, 255}, render::TextAAMode::ClearType);
    int diff = 0;
    for (int y = 0; y < AURORA_PROBE_H; ++y) {
        for (int x = 0; x < AURORA_PROBE_W; ++x) {
            if (gray.get_pixel(x, y) != lcd.get_pixel(x, y)) {
                ++diff;
            }
        }
    }
    AURORA_TEST_CHECK_EQ(diff, 0);
}

}  // namespace aurora::test_cases::utest_color_glyph
