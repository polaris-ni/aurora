/// 测试类型: unit
/// 目标单元: src/aurora/render/font_engine.cpp（彩色字形发射）、src/aurora/render/painter.cpp（彩色块混合）
/// 测试说明: 覆盖彩色字形（COLR / CBDT）的端到端行为——
///   - 彩色字形用**自身颜色**绘制，不随文字色变化（emoji 语义；这是与灰度覆盖度路径的分水岭）。
///   - 普通字形仍走覆盖度路径，确实随文字色变化（确保彩色分支没有误吞普通字形）。
///   - 彩色条目与同字号的灰度条目分键缓存：同一段文本换颜色不改变 emoji 像素。
///   - ClearType 子像素模式下彩色字形不变（彩色不进 LCD 通道）。
///   可用性判定分两层（本机没有 emoji 字体时相关用例 SKIP——「这台机器没装 emoji 字体」
///   不是库的缺陷；装了 emoji 字体却只渲染出单色外轮廓则是缺陷面，用例必须跑、必须红）：
///   - **族级**：`list_font_families()` 里存在 emoji 族（Segoe UI Emoji / Apple Color Emoji /
///     Noto Color Emoji）才继续，族不在安装清单里不进断言。
///   - **尺寸级**：CBDT 位图字形按 FreeType 的 `FT_Match_Size` **精确 ppem 匹配 strike、
///     无缩放回退**——Noto Color Emoji 只有 128px 一档 strike，24pt 请求必然回落到单色
///     外轮廓（Linux CI 实锤），与 PNG 解码是否就绪无关。故探针按 24 / 96 / 128 / 160
///     pt 逐档尝试，命中「真的带色相」的档位再跑断言；全档位单色仍转红如实暴露。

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

constexpr Color AURORA_PROBE_BG{255, 255, 255, 255};

/// @brief U+1F600（ grinning face ），几乎所有 emoji 字体都有。
[[nodiscard]] auto emoji_text() -> std::string { return "\xF0\x9F\x98\x80"; }

/// @brief 在纯白画布上绘制一段文本；画布边长随字号伸缩（128pt 的 CBDT strike 远超 64px）。
/// @param family 字体族名。
/// @param text UTF-8 文本。
/// @param c 文字颜色。
/// @param aa 抗锯齿策略。
/// @param size_pt 字号（pt，本库默认 72dpi 下 1pt = 1px）。
/// @return 已绘制完成的画布（按值返回：Painter 可移动，画布像素随之外带）。
[[nodiscard]] auto render_text(
    const std::string &family, const std::string &text, Color c, render::TextAAMode aa, float size_pt)
    -> Painter {
    const int side = static_cast<int>(size_pt) + 64;
    Painter p;
    p.begin(side, side);
    // 不透明白底：彩色字形的预乘 alpha 混合需要不透明背景才能得到可比较的像素。
    p.fill_rect(Rect{.origin = Point{.x = 0.0F, .y = 0.0F},
                     .size = Size{.width = static_cast<float>(side), .height = static_cast<float>(side)}},
                AURORA_PROBE_BG);
    Font f;
    f.family = family;
    f.size_pt = size_pt;
    p.draw_text(Rect{.origin = Point{.x = 4.0F, .y = 4.0F},
                     .size = Size{.width = static_cast<float>(side) - 8.0F,
                                  .height = static_cast<float>(side) - 8.0F}},
                text, f, c, aa, render::TextLayoutOpts{});
    return p;
}

/// @brief 画布上偏离背景最远的像素坐标；全背景时返回 {-1,-1}。
[[nodiscard]] auto strongest_pixel(const Painter &p, int side) -> std::pair<int, int> {
    int best_x = -1;
    int best_y = -1;
    int best = 0;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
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
[[nodiscard]] auto has_chromatic_ink(const Painter &p, int side) -> bool {
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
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

/// @brief 彩色字形探针的结论。
struct ColorFontProbe {
    std::string family;   ///< 选中的 emoji 族名；空 = 本机没装任何 emoji 字体（用例 SKIP）
    float size_pt = 0.0F; ///< 断言用的字号；CBDT 字体须精确命中 strike 档位（见文件头说明）
};

/// @brief 从安装清单里找 emoji 族，并逐档字号探测「真能画出彩色」的那一档。
///
/// 族级判据走 `list_font_families()` 的安装清单而不是 `resolve_faces`：后者缺字回退默认族、
/// 恒非空，会把「没装 emoji 字体」误判成可用。尺寸级判据是「渲染结果真的带色相」——
/// 族在清单里却全档位单色时照样返回该族（size 取首档），让断言跑起来如实转红，
/// 不把「装了字体但彩色链路坏了」藏成 SKIP。
[[nodiscard]] auto find_color_font() -> ColorFontProbe {
    const std::vector<render::FontFamilyInfo> families = render::list_font_families();
    const auto installed = [&families](const std::string &name) {
        return std::any_of(families.begin(), families.end(),
                           [&](const render::FontFamilyInfo &info) { return info.family == name; });
    };
    for (const char *candidate : {"Segoe UI Emoji", "Apple Color Emoji", "Noto Color Emoji"}) {
        const std::string family{candidate};
        if (!installed(family)) {
            continue;
        }
        for (const float size_pt : {24.0F, 96.0F, 128.0F, 160.0F}) {
            // 探针用 Supersample（灰度 AA）：LCD 子像素模式自身就会引入通道差，会污染色相判据。
            const Painter probe =
                render_text(family, emoji_text(), Color{0, 0, 0, 255}, render::TextAAMode::Supersample, size_pt);
            if (has_chromatic_ink(probe, static_cast<int>(size_pt) + 64)) {
                return {.family = family, .size_pt = size_pt};
            }
        }
        // 族确实装了、但任何档位都画不出彩色：交给断言如实转红（缺陷信号），不 SKIP。
        return {.family = family, .size_pt = 24.0F};
    }
    return {};
}

/// @brief 两幅同参数画布逐像素比较的差异数。
[[nodiscard]] auto pixel_diff(const Painter &a, const Painter &b, int side) -> int {
    int diff = 0;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            if (a.get_pixel(x, y) != b.get_pixel(x, y)) {
                ++diff;
            }
        }
    }
    return diff;
}

}  // namespace

AURORA_TEST_CASE(color_glyph_keeps_its_own_colors) {
    const ColorFontProbe probe = find_color_font();
    if (probe.family.empty()) {
        AURORA_TEST_SKIP("no emoji font family installed on this machine");
    }
    // 同一 emoji 用红、蓝两种文字色各画一次。彩色字形的语义是「用自身颜色」，
    // 故两幅图逐像素相同；覆盖度路径（普通字形）则会明显不同。
    const Painter red = render_text(probe.family, emoji_text(), Color{255, 0, 0, 255},
                                    render::TextAAMode::Supersample, probe.size_pt);
    const Painter blue = render_text(probe.family, emoji_text(), Color{0, 0, 255, 255},
                                     render::TextAAMode::Supersample, probe.size_pt);
    const int side = static_cast<int>(probe.size_pt) + 64;
    const auto [x, y] = strongest_pixel(red, side);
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
    constexpr float k_plain_size = 24.0F;
    const Painter red = render_text("", "A", Color{255, 0, 0, 255}, render::TextAAMode::Supersample, k_plain_size);
    const Painter blue = render_text("", "A", Color{0, 0, 255, 255}, render::TextAAMode::Supersample, k_plain_size);
    const auto [x, y] = strongest_pixel(red, static_cast<int>(k_plain_size) + 64);
    AURORA_TEST_REQUIRE_TRUE(x >= 0);
    const Color cr = red.get_pixel(x, y);
    const Color cb = blue.get_pixel(x, y);
    AURORA_TEST_CHECK_TRUE(cr.r > cb.r);
    AURORA_TEST_CHECK_TRUE(cb.b > cr.b);
}

AURORA_TEST_CASE(color_glyph_is_identical_under_clear_type) {
    const ColorFontProbe probe = find_color_font();
    if (probe.family.empty()) {
        AURORA_TEST_SKIP("no emoji font family installed on this machine");
    }
    // 彩色字形不进 LCD 子像素通道：切到 ClearType 后结果必须与灰度 AA 逐像素一致。
    const Painter gray = render_text(probe.family, emoji_text(), Color{0, 0, 0, 255},
                                     render::TextAAMode::Supersample, probe.size_pt);
    const Painter lcd = render_text(probe.family, emoji_text(), Color{0, 0, 0, 255},
                                    render::TextAAMode::ClearType, probe.size_pt);
    const int side = static_cast<int>(probe.size_pt) + 64;
    AURORA_TEST_CHECK_EQ(pixel_diff(gray, lcd, side), 0);
}

}  // namespace aurora::test_cases::utest_color_glyph
