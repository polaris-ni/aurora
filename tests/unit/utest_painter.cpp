/// 测试类型: unit
/// 目标单元: include/aurora/render/painter.h
/// 测试说明: 覆盖 Painter 的画布分配与零基底、fill_rect 覆写与 alpha 混合、clear_rect 复位、draw_rect 描边、
/// 裁剪栈（矩形/圆角/边界查询）、`blend_region` / `mask_region` 的裁剪交集、global_alpha 乘入、
/// blend_pixel、draw_image 缩放、线性渐变方向、
/// draw_line 覆盖（含按行解析包络与逐像素基准的整幅逐字节一致）、shift_pixels 垂直搬移、to_image 导出与 get_pixel
/// 越界兜底、draw_text_runs 与逐个 draw_text 的逐位一致及空批无操作、带 opts/aa_mode 的批量入口与逐个 draw_text(...,
/// aa_mode, opts) 逐位一致、 录制态 draw_text_runs 与逐个 draw_text 的命令条数及回放像素一致、
/// 圆角填充的行级全覆写快路径与逐像素 coverage 在胶囊/普通圆角（含非整数锚点）上逐位一致、
/// 不透明整帧基底的清零跳过（与零基底逐字节一致，及半透明底色 / 未铺满 / 尺寸变化 / scale 变化 /
/// 录制态五类必清零反例）、离屏合成（可分离仿射的最近邻落点、缩放 + 平移、180° 旋转的一般路径）、
/// 子像素批量混合的零 / 满覆盖端点与逐像素 blend_subpixel 基准逐位一致（Gray / LCD × 全局透明度 1 / 0.5 ×
/// 无裁剪 / 矩形裁剪 / 圆角裁剪）、字形位图整块混合与逐行 span 调用逐字节一致、
/// 透明目标（清零基底）上的字形直 alpha 落墨：批量与逐像素同口径、RGB=源色 / A=量化覆盖度 / 零覆盖不落墨
/// （Gray / LCD × 裁剪）、彩色字形反预乘直 alpha 落墨、字形缓冲 composite 贴回透明画布与缓冲逐位一致且
/// 贴回不透明底与直绘逐位一致、
/// 半透明目标（0 < A < 255）上的直 alpha straight-over：set_pixel / fill_rect 快慢路径 / 字形批量与逐像素 /
/// 彩色字形 / composite 可分离与一般仿射各入口在透明底直写 (源色, 量化 alpha)、半透明底按
/// A=cov+da·(1−cov) 与线性光 RGB 合成、零覆盖与全透明源不落墨、不透明底维持既有混合基线逐位不变、
/// 圆角裁剪下线性 / 径向渐变的过渡带与逐像素 coverage 基准逐位一致、
/// 多色标径向的按段批处理与逐像素回退在无裁剪 / 圆角裁剪下逐字节一致、
/// 线性渐变在「全局透明度 1」与「量化后同值」两条 alpha 口径下逐字节一致、
/// 阴影边缘环的批量混合与逐像素 blend_pixel 基准逐字节一致（矩形裁剪 / 圆角裁剪 / 非 1 全局透明度 / 缩放）、
/// 一般仿射合成的落点与「逐像素映射 + set_pixel」基准逐字节一致

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <string>
#include <vector>

#include "aurora/core/diagnostics.h"
#include "aurora/core/image.h"
#include "aurora/render/detail/frame_base.h"
#include "aurora/render/detail/gamma_lut.h"
#include "aurora/render/detail/glyph_blit.h"
#include "aurora/render/detail/paint_timing.h"
#include "aurora/render/display_list.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/painter.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_painter {

namespace {
[[nodiscard]] auto rect_at(float x, float y, float w, float h) -> Rect {
    return Rect{.origin = Point{.x = x, .y = y}, .size = Size{.width = w, .height = h}};
}

/// @brief 统计画布中「红色像素」（R 通道显著高于 G/B）的数量。
[[nodiscard]] auto count_reddish(const Painter &p) -> int {
    int count = 0;
    for (int y = 0; y < p.height(); ++y) {
        for (int x = 0; x < p.width(); ++x) {
            const Color c = p.get_pixel(x, y);
            if (c.r > 128 && c.g < 64 && c.b < 64) {
                ++count;
            }
        }
    }
    return count;
}

/// @brief 某像素是否为红调（R 明显高于 G/B）。
[[nodiscard]] auto color_is_reddish(const Color &c) -> bool { return c.r > 128 && c.g < 64 && c.b < 64; }

/// @brief 某像素是否为蓝调（B 明显高于 R/G）。
[[nodiscard]] auto color_is_bluish(const Color &c) -> bool { return c.b > 128 && c.r < 64 && c.g < 64; }

/// @brief 画布缓冲是否仍为未经绘制的全零基底（跳过清零的失效判据）。
[[nodiscard]] auto is_all_zero(const Painter &p) -> bool {
    for (int y = 0; y < p.height(); ++y) {
        for (int x = 0; x < p.width(); ++x) {
            if (p.get_pixel(x, y) != Color{0, 0, 0, 0}) {
                return false;
            }
        }
    }
    return true;
}

/// @brief 两画布的 RGBA8 缓冲是否逐字节相同。
[[nodiscard]] auto buffers_equal(const Painter &a, const Painter &b) -> bool {
    if (a.width() != b.width() || a.height() != b.height()) {
        return false;
    }
    const std::uint8_t *pa = a.data();
    const std::uint8_t *pb = b.data();
    if (pa == nullptr || pb == nullptr) {
        return false;
    }
    const auto bytes = static_cast<std::size_t>(a.width()) * static_cast<std::size_t>(a.height()) * 4U;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): 整块像素缓冲按字节比较
    return std::equal(pa, pa + bytes, pb);
}

/// @brief 两画布逐像素不同的格数（文本批量入口用它自证与逐个绘制等价）。
[[nodiscard]] auto count_diff_pixels(const Painter &a, const Painter &b) -> int {
    AURORA_TEST_REQUIRE_EQ(a.width(), b.width());
    AURORA_TEST_REQUIRE_EQ(a.height(), b.height());
    int diff = 0;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            diff += a.get_pixel(x, y) != b.get_pixel(x, y) ? 1 : 0;
        }
    }
    return diff;
}

/// @brief 测试端独立的径向渐变采样：与库内 sample_gradient 同口径的线性插值，
///        作为分段单调推进路径的正交参考（不使用库的采样函数）。
[[nodiscard]] auto reference_gradient_sample(const std::vector<Color> &colors, const std::vector<float> &stops, float t)
    -> Color {
    if (colors.empty()) {
        return Color{};
    }
    if (colors.size() == 1 || t <= 0.0F) {
        return colors.front();
    }
    if (t >= 1.0F) {
        return colors.back();
    }
    const std::size_t n = std::min(colors.size(), stops.size());
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (t >= stops[i] && t <= stops[i + 1]) {
            const float range = stops[i + 1] - stops[i];
            const float frac = (range > 0.0F) ? (t - stops[i]) / range : 0.0F;
            const Color &a = colors[i];
            const Color &b = colors[i + 1];
            const auto ar = static_cast<float>(a.r);
            const auto ag = static_cast<float>(a.g);
            const auto ab = static_cast<float>(a.b);
            const auto aa = static_cast<float>(a.a);
            return Color{
                static_cast<std::uint8_t>(ar + ((static_cast<float>(b.r) - ar) * frac)),
                static_cast<std::uint8_t>(ag + ((static_cast<float>(b.g) - ag) * frac)),
                static_cast<std::uint8_t>(ab + ((static_cast<float>(b.b) - ab) * frac)),
                static_cast<std::uint8_t>(aa + ((static_cast<float>(b.a) - aa) * frac)),
            };
        }
    }
    return colors.back();
}
}  // namespace

AURORA_TEST_CASE(begin_allocates_zeroed_canvas) {
    Painter p;
    p.begin(8, 8);
    AURORA_TEST_CHECK_EQ(p.width(), 8);
    AURORA_TEST_CHECK_EQ(p.height(), 8);
    AURORA_TEST_REQUIRE_NOT_NULL(p.data());
    // 新帧基底为全零（含 alpha）：脏区重绘依赖该不变量。
    AURORA_TEST_CHECK_EQ(p.get_pixel(4, 4), Color{0, 0, 0, 0});
}

AURORA_TEST_CASE(scale_multiplies_logical_size_into_physical_buffer) {
    Painter p;
    p.set_scale(2.0F);
    p.begin(4, 4);
    AURORA_TEST_CHECK_NEAR(p.scale(), 2.0, 1e-6);
    AURORA_TEST_CHECK_EQ(p.width(), 8);
    AURORA_TEST_CHECK_EQ(p.height(), 8);
}

AURORA_TEST_CASE(fill_rect_overwrites_opaque) {
    Painter p;
    p.begin(4, 4);
    p.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F), Color::red());
    AURORA_TEST_CHECK_EQ(p.get_pixel(2, 2), Color::red());
}

AURORA_TEST_CASE(fill_rect_blends_by_source_alpha) {
    Painter p;
    p.begin(4, 4);
    p.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F), Color::red());

    // 全透明源：不产生任何改变。
    p.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F), Color{0, 0, 255, 0});
    AURORA_TEST_CHECK_EQ(p.get_pixel(2, 2), Color::red());

    // 半透明源：向源色靠拢但非完全替换。
    p.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F), Color{0, 0, 255, 128});
    const Color blended = p.get_pixel(2, 2);
    AURORA_TEST_CHECK_LT(blended.r, 255);
    AURORA_TEST_CHECK_GT(blended.b, 0);
}

AURORA_TEST_CASE(clear_rect_resets_to_zero_base) {
    Painter p;
    p.begin(4, 4);
    p.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F), Color::red());
    p.clear_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F));
    AURORA_TEST_CHECK_EQ(p.get_pixel(2, 2), Color{0, 0, 0, 0});
}

AURORA_TEST_CASE(draw_rect_strokes_border_only) {
    Painter p;
    p.begin(8, 8);
    p.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color::black());
    p.draw_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color::red());

    // 内部保持背景色，边框出现红色像素。
    AURORA_TEST_CHECK_EQ(p.get_pixel(4, 4), Color::black());
    AURORA_TEST_CHECK_GT(count_reddish(p), 0);
}

AURORA_TEST_CASE(global_alpha_multiplies_into_draws) {
    Painter p;
    p.begin(4, 4);
    p.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F), Color::red());

    p.set_alpha(0.0);
    AURORA_TEST_CHECK_NEAR(p.global_alpha(), 0.0, 1e-9);
    p.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F), Color::blue());
    AURORA_TEST_CHECK_EQ(p.get_pixel(2, 2), Color::red());  // alpha=0 → 无影响

    p.set_alpha(1.0);
    p.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F), Color::blue());
    AURORA_TEST_CHECK_EQ(p.get_pixel(2, 2), Color::blue());
}

AURORA_TEST_CASE(rect_clip_confines_drawing) {
    Painter p;
    p.begin(8, 8);
    p.push_clip(rect_at(0.0F, 0.0F, 2.0F, 8.0F));
    AURORA_TEST_CHECK_TRUE(p.has_clip());

    p.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color::red());
    AURORA_TEST_CHECK_EQ(p.get_pixel(0, 0).a, 255);
    AURORA_TEST_CHECK_EQ(p.get_pixel(6, 6).a, 0);  // 裁剪外不落笔

    p.pop_clip();
    AURORA_TEST_CHECK_FALSE(p.has_clip());
}

// 区域级效果（`blend_region` / `mask_region`）必须与逐像素原语同口径读裁剪栈：迭代域先与
// 裁剪矩形求交。反证方式是把求交退回「只按窗口与传入区域求界」——以下两条的「区外」断言即转红
// （区外像素被效果改写），这是裁剪交集在批量路径上生效的唯一可观测证据。
AURORA_TEST_CASE(blend_region_respects_rect_clip) {
    Painter p;
    p.begin(8, 8);
    p.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color::white());
    const Color outside = p.get_pixel(6, 6);

    p.push_clip(rect_at(0.0F, 0.0F, 4.0F, 4.0F));
    p.blend_region(rect_at(0.0F, 0.0F, 8.0F, 8.0F), BlendMode::Multiply, Color::black(), 1.0F);
    p.pop_clip();

    AURORA_TEST_CHECK_EQ(p.get_pixel(1, 1), Color::black());  // 区内生效
    AURORA_TEST_CHECK_EQ(p.get_pixel(6, 6), outside);  // 裁剪外逐位不变
}

AURORA_TEST_CASE(mask_region_respects_rect_clip) {
    Painter p;
    p.begin(8, 8);
    p.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color::white());
    const Color outside = p.get_pixel(6, 6);

    p.push_clip(rect_at(0.0F, 0.0F, 4.0F, 4.0F));
    p.mask_region(rect_at(0.0F, 0.0F, 8.0F, 8.0F), ShaderMaskKind::LinearFade, 1.0F);
    p.pop_clip();

    AURORA_TEST_CHECK_NE(p.get_pixel(1, 3), outside);  // 区内淡出生效
    AURORA_TEST_CHECK_EQ(p.get_pixel(6, 6), outside);  // 裁剪外逐位不变
}

AURORA_TEST_CASE(text_respects_rect_clip_in_y) {
    // 回归守门：`blend_subpixel_span` 曾只按 X 裁剪、漏裁 Y —— 部分脏区帧的裁剪矩形不含
    // 文本所在行时，背景 fill_rect 被正确裁掉而文字仍逐行写出，同一字形每帧往上一帧墨迹上
    // 再混合，墨量累积致文字逐帧变粗发糙（「过一会儿开始锯齿」，约 1~2s 饱和）。
    auto ink_in_rows = [](const Painter &p, int y0, int y1) -> int {
        int n = 0;
        for (int y = y0; y < y1; ++y) {
            for (int x = 0; x < p.width(); ++x) {
                if (p.get_pixel(x, y).a > 0) {
                    ++n;
                }
            }
        }
        return n;
    };

    // 基线：无裁剪时上半区与下半区都有墨。
    Painter base;
    base.begin(64, 24);
    base.draw_text(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 64.0F, .height = 24.0F}}, "Aurora",
                   Font{.size_pt = 16.0F}, Color::black());
    AURORA_TEST_CHECK_GT(ink_in_rows(base, 0, 10), 0);

    // 裁剪只覆盖下半区（y>=12）：上半区的文字行必须完全不落笔。
    Painter clipped;
    clipped.begin(64, 24);
    clipped.push_clip(Rect{.origin = Point{.x = 0.0F, .y = 12.0F}, .size = Size{.width = 64.0F, .height = 12.0F}});
    clipped.draw_text(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 64.0F, .height = 24.0F}},
                      "Aurora", Font{.size_pt = 16.0F}, Color::black());
    AURORA_TEST_CHECK_EQ(ink_in_rows(clipped, 0, 12), 0);  // 裁剪外（y<12）不得落笔
}

AURORA_TEST_CASE(clip_bounds_covers_canvas_without_clip) {
    Painter p;
    p.begin(8, 8);
    const Rect bounds = p.clip_bounds();
    AURORA_TEST_CHECK_NEAR(bounds.size.width, 8.0, 1e-6);
    AURORA_TEST_CHECK_NEAR(bounds.size.height, 8.0, 1e-6);
}

AURORA_TEST_CASE(clip_bounds_intersects_pushed_rect) {
    Painter p;
    p.begin(8, 8);
    p.push_clip(rect_at(2.0F, 2.0F, 4.0F, 4.0F));
    const Rect bounds = p.clip_bounds();
    AURORA_TEST_CHECK_NEAR(bounds.origin.x, 2.0, 1e-6);
    AURORA_TEST_CHECK_NEAR(bounds.origin.y, 2.0, 1e-6);
    AURORA_TEST_CHECK_NEAR(bounds.size.width, 4.0, 1e-6);
    AURORA_TEST_CHECK_NEAR(bounds.size.height, 4.0, 1e-6);
}

AURORA_TEST_CASE(rounded_fill_cuts_corners) {
    Painter p;
    p.begin(8, 8);
    p.fill_rounded_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), 4.0F, Color::red());

    AURORA_TEST_CHECK_EQ(p.get_pixel(4, 4), Color::red());  // 中心填满
    AURORA_TEST_CHECK_LT(p.get_pixel(0, 0).a, 255);  // 圆角外未填满
}

// 圆角填充的「行级全覆写快路径」必须与逐像素 coverage 逐位一致。胶囊形（radius 等于半高）
// 是行级快路径的边界形态：直边段高度为零，每一行都落在圆弧带里。旧实现把这一形态整行判成
// 「无全覆写区」而退回逐像素 sqrt（结果正确但慢一个数量级），本用例钉住「走出快路径后结果不变」。
AURORA_TEST_CASE(rounded_fill_row_fast_path_matches_per_pixel_coverage) {
    struct Shape {
        Rect rect{};
        float radius = 0.0F;
    };
    const Shape shapes[] = {
        {.rect = rect_at(7.0F, 7.0F, 40.0F, 40.0F), .radius = 20.0F},  // 正胶囊：radius == 半高
        {.rect = rect_at(6.5F, 9.25F, 37.0F, 21.0F), .radius = 10.5F},  // 胶囊 + 非整数锚点
        {.rect = rect_at(10.0F, 12.0F, 44.0F, 30.0F), .radius = 8.0F},  // 普通圆角：直边段非零
        {.rect = rect_at(8.5F, 8.5F, 51.0F, 47.0F), .radius = 6.0F},  // 普通圆角 + 非整数锚点
    };
    // 不透明源色：两路在「覆盖度恒为 1 的内部」必然写出逐值相同的 RGB，于是任何差异都只可能
    // 来自快路径把**覆盖度不足 1** 的像素误判进全覆写区（这正是本用例要钉的东西）。
    // 若改用半透明源色，内部快写走 sRGB 空间朴素 lerp、逐像素路径走线性光伽马混合，
    // 二者本就是两套口径（既有行为），会把覆盖度判据淹没在混色差里。
    const Color color{200, 90, 40, 255};
    const Rect canvas = rect_at(0.0F, 0.0F, 64.0F, 64.0F);
    for (const Shape &s : shapes) {
        // 不透明底：真实绘制总是叠在不透明背景上，边缘像素的 gamma 混合需要非零基底才可观测。
        Painter subject;
        subject.begin(64, 64);
        subject.fill_rect(canvas, Color::white());
        subject.fill_rounded_rect(s.rect, s.radius, color);

        // 独立基准：圆角裁剪下逐像素 blend_pixel（其实现即 set_pixel，走 coverage 的 SDF
        // 精确求解），不使用行级快路径，与 subject 的计算路径正交。
        Painter reference;
        reference.begin(64, 64);
        reference.fill_rect(canvas, Color::white());
        reference.push_clip_rounded(s.rect, s.radius);
        // 迭代域与 fill_rect 的取整口径一致：[floor(左), ceil(右)) × [floor(上), ceil(下))，
        // 否则会拿「边界列是否入选」这种 fill_rect 层面的口径差当覆盖度差。
        const int rx0 = static_cast<int>(std::floor(s.rect.origin.x));
        const int ry0 = static_cast<int>(std::floor(s.rect.origin.y));
        const int rx1 = static_cast<int>(std::ceil(s.rect.right()));
        const int ry1 = static_cast<int>(std::ceil(s.rect.bottom()));
        for (int y = ry0; y < ry1; ++y) {
            for (int x = rx0; x < rx1; ++x) {
                reference.blend_pixel(x, y, color);
            }
        }
        reference.pop_clip();

        AURORA_TEST_CHECK_EQ(count_diff_pixels(subject, reference), 0);
    }

    // 填充区大于圆角裁剪区：上下若干行整行落在形状之外（coverage 恒为 0），
    // 检查把逐像素回退域收缩到支持区间后既不漏写边缘、也不误写区外。
    {
        const Rect inner = rect_at(16.0F, 20.0F, 32.0F, 24.0F);
        const Rect outer = rect_at(4.0F, 4.0F, 56.0F, 56.0F);
        Painter subject;
        subject.begin(64, 64);
        subject.fill_rect(canvas, Color::white());
        subject.push_clip_rounded(inner, 12.0F);
        subject.fill_rect(outer, color);
        subject.pop_clip();

        Painter reference;
        reference.begin(64, 64);
        reference.fill_rect(canvas, Color::white());
        reference.push_clip_rounded(inner, 12.0F);
        for (int y = 4; y < 60; ++y) {
            for (int x = 4; x < 60; ++x) {
                reference.blend_pixel(x, y, color);
            }
        }
        reference.pop_clip();

        AURORA_TEST_CHECK_EQ(count_diff_pixels(subject, reference), 0);
    }
}

// 字形批量混合（blend_subpixel_span）的覆盖率端点必须与逐像素 blend_subpixel（单像素黄金）逐位一致。
// 内核把「覆盖率 0」退化为跳过 RGB、「覆盖率 255 且源不透明」退化为直接覆写；任何把中间覆盖度
// 误判进这两类端点、或漏写 A 通道的情形都会在此转红。覆盖 Gray / LCD 两种模式 × 「全局透明度 1 /
// 0.5」（后者走 cov != 1 的原混合分支）× 无裁剪 / 矩形裁剪 / 圆角裁剪，覆盖率表刻意混入 0、255
// 与多种中间值。源色一律不透明：`blend_subpixel` 按子像素文字的既有口径只乘全局透明度、不读源色
// alpha，故它只对不透明源构成合法基准；要覆盖半透明权重须改用 `set_alpha`。
AURORA_TEST_CASE(blend_subpixel_span_endpoints_match_per_pixel_reference) {
    const std::uint8_t gray_cov[] = {0, 1, 37, 128, 200, 254, 255, 0, 128, 255, 64, 0};
    const std::uint8_t lcd_cov[] = {0,   255, 90, 0, 255, 12, 200, 255, 0,   33, 255, 255, 64, 128, 192, 255, 0, 0,
                                    250, 255, 7,  0, 255, 90, 255, 0,   255, 0,  128, 255, 0,  255, 42,  255, 0, 255};
    constexpr int k_width = 12;
    constexpr int k_height = 4;
    struct Mode {
        const std::uint8_t *data;
        bool lcd;
    };
    const Mode modes[] = {{.data = gray_cov, .lcd = false}, {.data = lcd_cov, .lcd = true}};
    const Color colors[] = {Color{40, 200, 120, 255}, Color{200, 40, 160, 255}};
    const double global_alphas[] = {1.0, 0.5};
    for (const Mode &mode : modes) {
        for (const Color color : colors) {
            for (const double global_alpha : global_alphas) {
                for (int clip_kind = 0; clip_kind < 3; ++clip_kind) {
                    Painter subject;
                    Painter reference;
                    subject.begin(k_width, k_height);
                    reference.begin(k_width, k_height);
                    subject.set_alpha(global_alpha);
                    reference.set_alpha(global_alpha);
                    // 不透明左右双色底：目标色逐像素可变，混合结果才可观测（零覆盖像素的 A 也已为 255）。
                    for (Painter *canvas : {&subject, &reference}) {
                        canvas->fill_rect(rect_at(0.0F, 0.0F, 6.0F, static_cast<float>(k_height)),
                                          Color{20, 40, 60, 255});
                        canvas->fill_rect(rect_at(6.0F, 0.0F, 6.0F, static_cast<float>(k_height)),
                                          Color{230, 180, 90, 255});
                    }
                    const Rect clip_rect = rect_at(1.0F, 0.0F, 9.0F, static_cast<float>(k_height));
                    for (Painter *canvas : {&subject, &reference}) {
                        if (clip_kind == 1) {
                            canvas->push_clip(clip_rect);
                        } else if (clip_kind == 2) {
                            canvas->push_clip_rounded(clip_rect, 2.0F);
                        }
                    }
                    const std::span<const std::uint8_t> cov(mode.data,
                                                            static_cast<std::size_t>(mode.lcd ? k_width * 3 : k_width));
                    for (int y = 0; y < k_height; ++y) {
                        subject.blend_subpixel_span(0, y, color, cov.data(), k_width, mode.lcd, 1.0F);
                        for (int x = 0; x < k_width; ++x) {
                            const auto k = static_cast<std::size_t>(x);
                            const std::uint8_t cr = mode.lcd ? cov[(k * 3U) + 0U] : cov[k];
                            const std::uint8_t cg = mode.lcd ? cov[(k * 3U) + 1U] : cov[k];
                            const std::uint8_t cb = mode.lcd ? cov[(k * 3U) + 2U] : cov[k];
                            reference.blend_subpixel(x, y, color, cr, cg, cb);
                        }
                    }
                    for (Painter *canvas : {&subject, &reference}) {
                        if (clip_kind != 0) {
                            canvas->pop_clip();
                        }
                    }
                    AURORA_TEST_CHECK_EQ(count_diff_pixels(subject, reference), 0);
                }
            }
        }
    }
}

// 字形位图的整块混合（`detail::GlyphBlitAccess::blend_block`，文本发射端的软合成入口）必须与
// 「逐行调用 blend_subpixel_span」逐字节一致：块入口把行取舍、裁剪区间与源色查表提前算一次，
// 逐行只跑像素循环；任何提前量（y 边界、x 交集、cov 与 gamma 表）的口径偏差都会在此转红。
// 覆盖 Gray / LCD × 全局透明度 1 / 0.5 × 无裁剪 / 矩形裁剪 / 圆角裁剪 × 原地锚点 / 左上出界锚点。
AURORA_TEST_CASE(glyph_blit_block_matches_row_spans) {
    constexpr int k_width = 12;
    constexpr int k_rows = 6;
    constexpr int k_canvas_w = 16;
    constexpr int k_canvas_h = 10;
    // 覆盖率表逐行变化并混入 0 / 255 端点：多行共用同一指针时，行步长的错位会立刻显现。
    std::vector<std::uint8_t> gray;
    std::vector<std::uint8_t> lcd;
    for (int r = 0; r < k_rows; ++r) {
        for (int x = 0; x < k_width; ++x) {
            gray.push_back(static_cast<std::uint8_t>(((r * 47) + (x * 31)) & 0xFF));
        }
        for (int x = 0; x < k_width * 3; ++x) {
            lcd.push_back(static_cast<std::uint8_t>(((r * 29) + (x * 53)) & 0xFF));
        }
    }
    gray[0] = 0;
    gray[1] = 255;
    lcd[0] = 0;
    lcd[3] = 255;
    struct Mode {
        const std::vector<std::uint8_t> *data;
        bool lcd;
    };
    const Mode modes[] = {{.data = &gray, .lcd = false}, {.data = &lcd, .lcd = true}};
    const Color colors[] = {Color{40, 200, 120, 255}, Color{200, 40, 160, 255}};
    const double global_alphas[] = {1.0, 0.5};
    const float src_alphas[] = {1.0F, 0.6F};
    const Point anchors[] = {Point{.x = 2.0F, .y = 1.0F}, Point{.x = -3.0F, .y = -2.0F}};
    for (const Mode &mode : modes) {
        const int pitch = mode.lcd ? k_width * 3 : k_width;
        for (const Color color : colors) {
            for (const double global_alpha : global_alphas) {
                for (const float src_alpha : src_alphas) {
                    for (int clip_kind = 0; clip_kind < 3; ++clip_kind) {
                        for (const Point anchor : anchors) {
                            Painter subject;
                            Painter reference;
                            subject.begin(k_canvas_w, k_canvas_h);
                            reference.begin(k_canvas_w, k_canvas_h);
                            subject.set_alpha(global_alpha);
                            reference.set_alpha(global_alpha);
                            // 不透明左右双色底：目标色逐像素可变，混合结果才可观测。
                            for (Painter *canvas : {&subject, &reference}) {
                                canvas->fill_rect(rect_at(0.0F, 0.0F, 8.0F, static_cast<float>(k_canvas_h)),
                                                  Color{20, 40, 60, 255});
                                canvas->fill_rect(rect_at(8.0F, 0.0F, 8.0F, static_cast<float>(k_canvas_h)),
                                                  Color{230, 180, 90, 255});
                            }
                            const Rect clip_rect = rect_at(1.0F, 0.0F, 13.0F, static_cast<float>(k_canvas_h));
                            for (Painter *canvas : {&subject, &reference}) {
                                if (clip_kind == 1) {
                                    canvas->push_clip(clip_rect);
                                } else if (clip_kind == 2) {
                                    canvas->push_clip_rounded(clip_rect, 3.0F);
                                }
                            }
                            const int ax = static_cast<int>(anchor.x);
                            const int ay = static_cast<int>(anchor.y);
                            aurora::detail::GlyphBlitAccess::blend_block(subject, ax, ay, color, mode.data->data(),
                                                                         k_width, k_rows, pitch, mode.lcd, src_alpha);
                            const std::uint8_t *row = mode.data->data();
                            for (int r = 0; r < k_rows; ++r) {
                                reference.blend_subpixel_span(ax, ay + r, color, row, k_width, mode.lcd, src_alpha);
                                row = std::next(row, static_cast<std::ptrdiff_t>(pitch));
                            }
                            for (Painter *canvas : {&subject, &reference}) {
                                if (clip_kind != 0) {
                                    canvas->pop_clip();
                                }
                            }
                            AURORA_TEST_CHECK_EQ(count_diff_pixels(subject, reference), 0);
                        }
                    }
                }
            }
        }
    }
}

// 透明目标（清零基底）上的字形混合必须写「源色原值 + 覆盖度作 A」的直 alpha 结果：离屏缓冲
// （Scroll 内容滑动窗口等）经 composite_pixels 以 straight-over 贴底，透明像素若按「不透明底
// 混合 + 写 A=255」的旧口径落墨，字形边缘会与黑底相乘变暗并落成不透明像素（滚入视口的文字
// 带断续黑描边）；零覆盖像素不得落墨（会把清零黑底盖成不透明）。批量块入口与逐像素入口必须
// 同口径。LCD 三通道覆盖度在单 alpha 缓冲中取三通道均值（灰度等效）。
AURORA_TEST_CASE(blend_subpixel_on_transparent_target_writes_straight_alpha) {
    const Color color{100, 104, 118, 255};
    constexpr int k_width = 8;
    // 覆盖 0 / 255 端点与多种中间值；LCD 逐通道独立（触发均值路径）。
    const std::uint8_t gray_cov[] = {0, 1, 64, 128, 200, 255, 37, 90};
    const std::uint8_t lcd_cov[] = {255, 128, 0,   0,  0, 255, 200, 100, 50,  128, 128, 128,
                                    255, 0,   255, 12, 0, 0,   255, 255, 255, 90,  33,  66};
    const std::span<const std::uint8_t> gray_span(gray_cov, k_width);
    const std::span<const std::uint8_t> lcd_span(lcd_cov, static_cast<std::size_t>(k_width) * 3U);
    for (bool lcd : {false, true}) {
        for (int clip_kind = 0; clip_kind < 3; ++clip_kind) {
            Painter subject;
            Painter reference;
            subject.begin(k_width, 1);
            reference.begin(k_width, 1);
            const Rect clip_rect = rect_at(1.0F, 0.0F, 6.0F, 1.0F);
            for (Painter *canvas : {&subject, &reference}) {
                if (clip_kind == 1) {
                    canvas->push_clip(clip_rect);
                } else if (clip_kind == 2) {
                    canvas->push_clip_rounded(clip_rect, 2.0F);
                }
            }
            const std::span<const std::uint8_t> cov = lcd ? lcd_span : gray_span;
            for (int x = 0; x < k_width; ++x) {
                const auto k = static_cast<std::size_t>(x);
                reference.blend_subpixel(x, 0, color, lcd ? cov[(k * 3U) + 0U] : cov[k],
                                         lcd ? cov[(k * 3U) + 1U] : cov[k], lcd ? cov[(k * 3U) + 2U] : cov[k]);
            }
            subject.blend_subpixel_span(0, 0, color, cov.data(), k_width, lcd, 1.0F);
            for (Painter *canvas : {&subject, &reference}) {
                if (clip_kind != 0) {
                    canvas->pop_clip();
                }
            }
            AURORA_TEST_CHECK_EQ(count_diff_pixels(subject, reference), 0);
            // 语义断言只在无裁剪画布上成立（裁剪外像素保持原样，其「保持」行为已由逐位一致覆盖）。
            if (clip_kind != 0) {
                continue;
            }
            for (int x = 0; x < k_width; ++x) {
                const auto k = static_cast<std::size_t>(x);
                const Color px = subject.get_pixel(x, 0);
                float fr = 0.0F;
                if (!lcd) {
                    fr = static_cast<float>(cov[k]) / 255.0F;
                } else {
                    const float r = static_cast<float>(cov[(k * 3U) + 0U]) / 255.0F;
                    const float g = static_cast<float>(cov[(k * 3U) + 1U]) / 255.0F;
                    const float b = static_cast<float>(cov[(k * 3U) + 2U]) / 255.0F;
                    fr = (r == g && g == b) ? r : ((r + g) + b) / 3.0F;
                }
                if (fr <= 0.0F) {
                    AURORA_TEST_CHECK_MSG(px.r == 0 && px.g == 0 && px.b == 0 && px.a == 0,
                                          "zero coverage must keep the transparent pixel untouched");
                    continue;
                }
                AURORA_TEST_CHECK_EQ(px.r, color.r);
                AURORA_TEST_CHECK_EQ(px.g, color.g);
                AURORA_TEST_CHECK_EQ(px.b, color.b);
                AURORA_TEST_CHECK_EQ(px.a, static_cast<std::uint8_t>(aurora::detail::round_half_up(255.0F * fr)));
            }
        }
    }
}

// 彩色字形（FreeType 预乘 BGRA 位图）落到透明目标必须反预乘出直色落墨（A = 源 alpha × 覆盖度），
// 而非与黑底混黑后写 A=255；全透明源像素不得触碰目标。
AURORA_TEST_CASE(blend_color_block_on_transparent_target_writes_straight_alpha) {
    Painter p;
    p.begin(4, 1);
    // 每像素 4 字节预乘 BGRA。取 255/128 与 255/85 的整数倍做源值：反预乘除法精确无舍入。
    // (B,G,R,A)：像素 0 = (16,32,64,128) → 直色 (128,64,32)、A=128；
    //            像素 1 = (10,30,40,85)  → 直色 (120,90,30)、A=85；
    //            像素 2 = (255,255,255,255) → 直色原样、A=255（全覆盖落墨与旧基线同值）；
    //            像素 3 = (0,0,0,0) → 全透明源不写目标。
    const std::array<std::uint8_t, 16> bgra = {16, 32, 64, 128, 10, 30, 40, 85, 255, 255, 255, 255, 0, 0, 0, 0};
    aurora::detail::GlyphBlitAccess::blend_color_block(p, 0, 0, bgra.data(), 4, 1, 16);
    const Color px0 = p.get_pixel(0, 0);
    AURORA_TEST_CHECK(px0.r == 128 && px0.g == 64 && px0.b == 32 && px0.a == 128);
    const Color px1 = p.get_pixel(1, 0);
    AURORA_TEST_CHECK(px1.r == 120 && px1.g == 90 && px1.b == 30 && px1.a == 85);
    const Color px2 = p.get_pixel(2, 0);
    AURORA_TEST_CHECK(px2.r == 255 && px2.g == 255 && px2.b == 255 && px2.a == 255);
    AURORA_TEST_CHECK_MSG(p.get_pixel(3, 0) == Color::transparent(), "fully transparent source must not touch target");
}

// 直 alpha 语义端到端：字形写入透明缓冲 → composite 贴回。
//  - 贴回透明画布：像素与缓冲逐位一致（源 alpha 原样保留，不得与黑底二次混黑）；
//  - 贴回不透明底：与「直接在不透明底上绘同一字形」逐位一致（真实窗口路径的既有基线）。
AURORA_TEST_CASE(composite_glyph_buffer_matches_direct_draw) {
    constexpr int k_width = 8;
    constexpr int k_height = 2;
    const Color color{100, 104, 118, 255};
    const std::uint8_t cov_bytes[] = {0, 128, 255, 64, 1, 200, 37, 90, 16, 255, 0, 130, 77, 33, 255, 5};
    const std::span<const std::uint8_t> cov(cov_bytes, static_cast<std::size_t>(k_width * k_height));
    const auto cov_at = [cov](int x, int y) {
        return cov[(static_cast<std::size_t>(y) * static_cast<std::size_t>(k_width)) + static_cast<std::size_t>(x)];
    };
    Painter src;
    src.begin(k_width, k_height);
    for (int y = 0; y < k_height; ++y) {
        for (int x = 0; x < k_width; ++x) {
            src.blend_subpixel(x, y, color, cov_at(x, y), cov_at(x, y), cov_at(x, y));
        }
    }
    const Matrix2D identity = Matrix2D::from_translate(0.0F, 0.0F);

    Painter canvas;
    canvas.begin(k_width, k_height);
    canvas.composite(src, identity);
    AURORA_TEST_CHECK_EQ(count_diff_pixels(canvas, src), 0);

    const Rect full = rect_at(0.0F, 0.0F, static_cast<float>(k_width), static_cast<float>(k_height));
    Painter direct;
    direct.begin(k_width, k_height);
    direct.fill_rect(full, Color{245, 245, 247, 255});
    for (int y = 0; y < k_height; ++y) {
        for (int x = 0; x < k_width; ++x) {
            direct.blend_subpixel(x, y, color, cov_at(x, y), cov_at(x, y), cov_at(x, y));
        }
    }
    Painter via_buffer;
    via_buffer.begin(k_width, k_height);
    via_buffer.fill_rect(full, Color{245, 245, 247, 255});
    via_buffer.composite(src, identity);
    AURORA_TEST_CHECK_EQ(count_diff_pixels(via_buffer, direct), 0);
}

// 直 alpha 语义第二面：半透明源落「透明 / 半透明目标」。透明底落墨写 (源色, 量化 alpha)，
// 不得与黑底混黑后写 A=255；半透明底按 straight-over 合成（A = cov + da·(1−cov)、
// RGB = (src·cov + dst·da·(1−cov)) / A，线性光），既有半透明层不得被拍成不透明；
// 不透明目标维持既有混合基线逐位不变；全透明源（含圆角覆盖度量化为 0）整像素不落墨。
AURORA_TEST_CASE(set_pixel_translucent_targets_follow_straight_alpha) {
    const Color src{200, 120, 60, 128};
    // 透明底：直 alpha 落墨；全透明源不落墨。
    Painter p;
    p.begin(4, 1);
    p.blend_pixel(0, 0, src);
    const Color stamped = p.get_pixel(0, 0);
    AURORA_TEST_CHECK_MSG(stamped.r == src.r && stamped.g == src.g && stamped.b == src.b && stamped.a == src.a,
                          "semi-transparent source on transparent target must stamp straight alpha");
    p.blend_pixel(1, 0, Color{0, 0, 0, 0});
    AURORA_TEST_CHECK_MSG(p.get_pixel(1, 0) == Color::transparent(), "zero-alpha source must not touch target");

    // 半透明底：straight-over 公式逐通道核对。
    const Color base{40, 60, 80, 128};
    p.blend_pixel(2, 0, base);
    p.blend_pixel(2, 0, src);
    const Color blended = p.get_pixel(2, 0);
    const float sa = static_cast<float>(src.a) / 255.0F;
    const float da = static_cast<float>(base.a) / 255.0F;
    const float dst_w = da * (1.0F - sa);
    const float oa = sa + dst_w;
    const auto expect_channel = [&](std::uint8_t dst, std::uint8_t sc) {
        return aurora::detail::linear_to_srgb(
            ((aurora::detail::srgb_to_linear(sc) * sa) + (aurora::detail::srgb_to_linear(dst) * dst_w)) / oa);
    };
    AURORA_TEST_CHECK(blended.a < 255);
    AURORA_TEST_CHECK_EQ(blended.a, static_cast<std::uint8_t>(aurora::detail::round_half_up(255.0F * oa)));
    AURORA_TEST_CHECK_EQ(blended.r, expect_channel(base.r, src.r));
    AURORA_TEST_CHECK_EQ(blended.g, expect_channel(base.g, src.g));
    AURORA_TEST_CHECK_EQ(blended.b, expect_channel(base.b, src.b));

    // 不透明底 parity：既有线性光混合 + A=255 基线逐位不变。
    Painter q;
    q.begin(1, 1);
    q.fill_rect(rect_at(0.0F, 0.0F, 1.0F, 1.0F), Color{245, 245, 247, 255});
    q.blend_pixel(0, 0, src);
    const Color opaque_blended = q.get_pixel(0, 0);
    AURORA_TEST_CHECK_EQ(opaque_blended.a, 255);
    AURORA_TEST_CHECK_EQ(opaque_blended.r, aurora::detail::blend_srgb_over(245, src.r, sa));
    AURORA_TEST_CHECK_EQ(opaque_blended.g, aurora::detail::blend_srgb_over(245, src.g, sa));
    AURORA_TEST_CHECK_EQ(opaque_blended.b, aurora::detail::blend_srgb_over(247, src.b, sa));

    // 圆角裁剪慢路径（coverage 量化口径）同语义：透明底直写。
    Painter r;
    r.begin(6, 6);
    r.push_clip_rounded(rect_at(0.0F, 0.0F, 6.0F, 6.0F), 2.0F);
    r.blend_pixel(3, 3, src);
    r.pop_clip();
    const Color rounded_blended = r.get_pixel(3, 3);
    AURORA_TEST_CHECK_MSG(rounded_blended.r == src.r && rounded_blended.g == src.g && rounded_blended.b == src.b &&
                              rounded_blended.a == src.a,
                          "rounded-clip path must stamp straight alpha on transparent target");
}

// fill_rect 半透明分支同族修复：透明底整片直写 (源色, 量化 alpha)（16 像素模式复制热路径）；
// 半透明底按 straight-over 合成；不透明底沿用既有字节空间批量混合内核逐位不变；全透明色整片
// 不落墨；圆角裁剪慢路径内部同口径、AA 过渡带像素保留直色与部分覆盖 alpha。
AURORA_TEST_CASE(fill_rect_translucent_targets_follow_straight_alpha) {
    const Color fill{200, 120, 60, 128};
    const Rect full = rect_at(0.0F, 0.0F, 8.0F, 4.0F);
    // 快路径：透明底 → 整片 (源色, alpha)。
    Painter p;
    p.begin(8, 4);
    p.fill_rect(full, fill);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 8; ++x) {
            const Color px = p.get_pixel(x, y);
            AURORA_TEST_CHECK_MSG(px.r == fill.r && px.g == fill.g && px.b == fill.b && px.a == fill.a,
                                  "semi-transparent fill on transparent target must stamp straight alpha");
        }
    }
    // 半透明底：再叠一层 → straight-over 公式（源与底同为半透明，da==128 的中间档被覆盖）。
    p.fill_rect(full, fill);
    const float sa = static_cast<float>(fill.a) / 255.0F;
    const float da = static_cast<float>(fill.a) / 255.0F;
    const float dst_w = da * (1.0F - sa);
    const float oa = sa + dst_w;
    const auto expect_over = [&](std::uint8_t dst, std::uint8_t sc) {
        return aurora::detail::linear_to_srgb(
            ((aurora::detail::srgb_to_linear(sc) * sa) + (aurora::detail::srgb_to_linear(dst) * dst_w)) / oa);
    };
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 8; ++x) {
            const Color px = p.get_pixel(x, y);
            AURORA_TEST_CHECK(px.a < 255);
            AURORA_TEST_CHECK_EQ(px.a, static_cast<std::uint8_t>(aurora::detail::round_half_up(255.0F * oa)));
            AURORA_TEST_CHECK_EQ(px.r, expect_over(fill.r, fill.r));
            AURORA_TEST_CHECK_EQ(px.g, expect_over(fill.g, fill.g));
            AURORA_TEST_CHECK_EQ(px.b, expect_over(fill.b, fill.b));
        }
    }

    // 全透明色整片不落墨。
    Painter z;
    z.begin(4, 4);
    z.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F), Color{0, 0, 0, 0});
    AURORA_TEST_CHECK_MSG(is_all_zero(z), "fully transparent fill must not touch the buffer");

    // 不透明底 parity：字节空间批量混合（blend_linear_region 既有内核）逐位不变。
    Painter q;
    q.begin(4, 1);
    q.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 1.0F), Color{245, 245, 247, 255});
    q.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 1.0F), fill);
    const auto expect_linear = [&](std::uint8_t dst, std::uint8_t sc) {
        return static_cast<std::uint8_t>((static_cast<float>(dst) * (1.0F - sa)) + (static_cast<float>(sc) * sa));
    };
    for (int x = 0; x < 4; ++x) {
        const Color px = q.get_pixel(x, 0);
        AURORA_TEST_CHECK_EQ(px.a, 255);
        AURORA_TEST_CHECK_EQ(px.r, expect_linear(245, fill.r));
        AURORA_TEST_CHECK_EQ(px.g, expect_linear(245, fill.g));
        AURORA_TEST_CHECK_EQ(px.b, expect_linear(247, fill.b));
    }

    // 圆角裁剪慢路径：内部全覆写区直写同口径；AA 过渡带像素保留直色与部分覆盖 alpha。
    Painter r;
    r.begin(8, 8);
    r.push_clip_rounded(rect_at(0.0F, 0.0F, 8.0F, 8.0F), 2.0F);
    r.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), fill);
    r.pop_clip();
    const Color mid = r.get_pixel(4, 4);
    AURORA_TEST_CHECK_MSG(mid.r == fill.r && mid.g == fill.g && mid.b == fill.b && mid.a == fill.a,
                          "rounded-fill interior must stamp straight alpha on transparent target");
    const Color band = r.get_pixel(0, 1);
    AURORA_TEST_CHECK_MSG(band.r == fill.r && band.g == fill.g && band.b == fill.b,
                          "AA band must keep the straight source color");
    AURORA_TEST_CHECK(band.a > 0 && band.a < fill.a);
}

// 半透明底上的字形落墨：直 alpha straight-over（A 取覆盖度均值口径、RGB 分子按各通道覆盖度），
// 既有半透明层不被拍成不透明；批量 span 与逐像素同口径；不透明底 parity 逐位不变；零覆盖不落墨。
AURORA_TEST_CASE(glyph_blends_on_translucent_buffer_follow_straight_over) {
    const Color color{100, 104, 118, 255};
    const Color base{240, 235, 225, 153};  // 先落一层半透明底 → (240,235,225,153)
    constexpr int k_width = 6;
    const std::uint8_t gray_covs[] = {0, 1, 64, 128, 200, 255};
    const std::span<const std::uint8_t> gray_span(gray_covs, k_width);
    // LCD 逐通道独立：均值路径、零覆盖（三通道全 0）与端点都覆盖。
    const std::uint8_t lcd_covs[] = {255, 0, 128, 0, 0, 0, 200, 30, 90, 128, 128, 128, 255, 255, 0, 64, 12, 200};
    const std::span<const std::uint8_t> lcd_span(lcd_covs, static_cast<std::size_t>(k_width) * 3U);
    const auto mean_cov = [](float r, float g, float b) { return (r == g && g == b) ? r : ((r + g) + b) / 3.0F; };

    for (bool lcd : {false, true}) {
        const std::span<const std::uint8_t> cov = lcd ? lcd_span : gray_span;
        // 缓冲底：透明画布上 fill 半透明色（走 fill_rect 快路径直写）。
        Painter p;
        p.begin(k_width, 1);
        p.fill_rect(rect_at(0.0F, 0.0F, static_cast<float>(k_width), 1.0F), base);
        for (int x = 0; x < k_width; ++x) {
            const auto k = static_cast<std::size_t>(x);
            p.blend_subpixel(x, 0, color, lcd ? cov[(k * 3U) + 0U] : cov[k], lcd ? cov[(k * 3U) + 1U] : cov[k],
                             lcd ? cov[(k * 3U) + 2U] : cov[k]);
        }
        const float da = static_cast<float>(base.a) / 255.0F;
        for (int x = 0; x < k_width; ++x) {
            const auto k = static_cast<std::size_t>(x);
            const Color px = p.get_pixel(x, 0);
            const float fr = static_cast<float>(lcd ? cov[(k * 3U) + 0U] : cov[k]) / 255.0F;
            const float fg = static_cast<float>(lcd ? cov[(k * 3U) + 1U] : cov[k]) / 255.0F;
            const float fb = static_cast<float>(lcd ? cov[(k * 3U) + 2U] : cov[k]) / 255.0F;
            const float cov_m = mean_cov(fr, fg, fb);
            if (cov_m <= 0.0F) {
                AURORA_TEST_CHECK_MSG(px == base, "zero coverage must keep the translucent pixel untouched");
                continue;
            }
            const float dst_w = da * (1.0F - cov_m);
            const float oa = cov_m + dst_w;
            const auto expect_glyph = [&](std::uint8_t dst, std::uint8_t sc, float fc) {
                return aurora::detail::linear_to_srgb(
                    ((aurora::detail::srgb_to_linear(sc) * fc) + (aurora::detail::srgb_to_linear(dst) * dst_w)) / oa);
            };
            if (cov_m < 1.0F) {
                AURORA_TEST_CHECK(px.a < 255);  // 全覆盖落墨照旧写 A=255，其余档不得拍成不透明
            }
            AURORA_TEST_CHECK_EQ(px.a, static_cast<std::uint8_t>(aurora::detail::round_half_up(255.0F * oa)));
            AURORA_TEST_CHECK_EQ(px.r, expect_glyph(base.r, color.r, fr));
            AURORA_TEST_CHECK_EQ(px.g, expect_glyph(base.g, color.g, fg));
            AURORA_TEST_CHECK_EQ(px.b, expect_glyph(base.b, color.b, fb));
        }

        // 批量 span 与逐像素同口径：同一半透明底上两条入口逐位一致。
        Painter span_canvas;
        span_canvas.begin(k_width, 1);
        span_canvas.fill_rect(rect_at(0.0F, 0.0F, static_cast<float>(k_width), 1.0F), base);
        span_canvas.blend_subpixel_span(0, 0, color, cov.data(), k_width, lcd, 1.0F);
        AURORA_TEST_CHECK_EQ(count_diff_pixels(span_canvas, p), 0);
    }

    // 不透明底 parity：既有线性光混合 + A=255 逐位不变（零覆盖像素保持底色，不参与公式核对）。
    Painter q;
    q.begin(k_width, 1);
    q.fill_rect(rect_at(0.0F, 0.0F, static_cast<float>(k_width), 1.0F), Color{245, 245, 247, 255});
    for (int x = 0; x < k_width; ++x) {
        const auto k = static_cast<std::size_t>(x);
        q.blend_subpixel(x, 0, color, gray_span[k], gray_span[k], gray_span[k]);
    }
    for (int x = 0; x < k_width; ++x) {
        const auto k = static_cast<std::size_t>(x);
        const float fr = static_cast<float>(gray_span[k]) / 255.0F;
        if (fr <= 0.0F) {
            continue;
        }
        const Color px = q.get_pixel(x, 0);
        AURORA_TEST_CHECK_EQ(px.a, 255);
        AURORA_TEST_CHECK_EQ(px.r, aurora::detail::blend_srgb_over(245, color.r, fr));
        AURORA_TEST_CHECK_EQ(px.g, aurora::detail::blend_srgb_over(245, color.g, fr));
        AURORA_TEST_CHECK_EQ(px.b, aurora::detail::blend_srgb_over(247, color.b, fr));
    }
}

// 彩色字形（FreeType 预乘 BGRA 位图）落到半透明目标：反预乘出直色后按 straight-over 合成，
// 既有半透明层不被拍成不透明；全透明源像素不触碰目标；全覆盖源照旧覆写为不透明。
AURORA_TEST_CASE(blend_color_block_on_translucent_buffer_follows_straight_over) {
    Painter p;
    p.begin(3, 1);
    const Color base{96, 144, 192, 170};
    p.fill_rect(rect_at(0.0F, 0.0F, 3.0F, 1.0F), base);
    // 预乘 BGRA：像素 0 = (32,64,96,128) → 反预乘直色 (191,128,64)、有效 alpha 128/255；
    //            像素 1 = (0,0,0,0) → 全透明源不写；像素 2 = (255,255,255,255) → 全覆盖覆写。
    const std::array<std::uint8_t, 12> bgra = {32, 64, 96, 128, 0, 0, 0, 0, 255, 255, 255, 255};
    aurora::detail::GlyphBlitAccess::blend_color_block(p, 0, 0, bgra.data(), 3, 1, 12);

    const float cov = 128.0F / 255.0F;  // global_alpha == 1，有效 alpha 即源 alpha
    const float da = static_cast<float>(base.a) / 255.0F;
    const float dst_w = da * (1.0F - cov);
    const float oa = cov + dst_w;
    const auto expect = [&](std::uint8_t dst, std::uint8_t sc) {
        return aurora::detail::linear_to_srgb(
            ((aurora::detail::srgb_to_linear(sc) * cov) + (aurora::detail::srgb_to_linear(dst) * dst_w)) / oa);
    };
    const Color px0 = p.get_pixel(0, 0);
    AURORA_TEST_CHECK(px0.a < 255);
    AURORA_TEST_CHECK_EQ(px0.a, static_cast<std::uint8_t>(aurora::detail::round_half_up(255.0F * oa)));
    AURORA_TEST_CHECK_EQ(px0.r, expect(base.r, 191));
    AURORA_TEST_CHECK_EQ(px0.g, expect(base.g, 128));
    AURORA_TEST_CHECK_EQ(px0.b, expect(base.b, 64));
    AURORA_TEST_CHECK_MSG(p.get_pixel(1, 0) == base, "fully transparent source must not touch the translucent pixel");
    const Color px2 = p.get_pixel(2, 0);
    AURORA_TEST_CHECK_MSG(px2.r == 255 && px2.g == 255 && px2.b == 255 && px2.a == 255,
                          "fully covered source must overwrite as opaque");
}

// 半透明源缓冲贴到半透明画布：可分离平移快路径与一般仿射路径都按直 alpha straight-over 合成
// （既有半透明层不被拍成不透明），且与「逐像素 blend_pixel 直译基准」逐位一致；
// 不透明画布 parity 维持既有混合基线（线性光 + A=255）。
AURORA_TEST_CASE(composite_translucent_layers_follow_straight_over) {
    // 源缓冲：透明底 + 两种半透明色块（中间 alpha 与低 alpha）。
    Painter src;
    src.begin(4, 2);
    src.fill_rect(rect_at(0.0F, 0.0F, 2.0F, 2.0F), Color{200, 120, 60, 128});
    src.fill_rect(rect_at(2.0F, 0.0F, 2.0F, 2.0F), Color{40, 90, 160, 64});
    const Color base{96, 144, 192, 170};
    const float da = static_cast<float>(base.a) / 255.0F;
    // 画布：透明底 + 半透明底色 → (B, da)。
    Painter canvas;
    canvas.begin(4, 2);
    canvas.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 2.0F), base);
    canvas.composite(src, Matrix2D::from_translate(0.0F, 0.0F));
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) {
            const Color s = src.get_pixel(x, y);
            const float sa = static_cast<float>(s.a) / 255.0F;
            const float dst_w = da * (1.0F - sa);
            const float oa = sa + dst_w;
            const auto expect = [&](std::uint8_t dst, std::uint8_t sc) {
                return aurora::detail::linear_to_srgb(
                    ((aurora::detail::srgb_to_linear(sc) * sa) + (aurora::detail::srgb_to_linear(dst) * dst_w)) / oa);
            };
            const Color px = canvas.get_pixel(x, y);
            AURORA_TEST_CHECK(px.a < 255);
            AURORA_TEST_CHECK_EQ(px.a, static_cast<std::uint8_t>(aurora::detail::round_half_up(255.0F * oa)));
            AURORA_TEST_CHECK_EQ(px.r, expect(base.r, s.r));
            AURORA_TEST_CHECK_EQ(px.g, expect(base.g, s.g));
            AURORA_TEST_CHECK_EQ(px.b, expect(base.b, s.b));
        }
    }

    // 不透明画布 parity：既有线性光混合 + A=255 逐位不变（全透明源像素不触碰目标）。
    Painter opaque_canvas;
    opaque_canvas.begin(4, 2);
    opaque_canvas.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 2.0F), Color{96, 144, 192, 255});
    opaque_canvas.composite(src, Matrix2D::from_translate(0.0F, 0.0F));
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) {
            const Color s = src.get_pixel(x, y);
            if (s.a == 0) {
                AURORA_TEST_CHECK_EQ(opaque_canvas.get_pixel(x, y), Color{96, 144, 192, 255});
                continue;
            }
            const float sa = static_cast<float>(s.a) / 255.0F;
            const Color px = opaque_canvas.get_pixel(x, y);
            AURORA_TEST_CHECK_EQ(px.a, 255);
            AURORA_TEST_CHECK_EQ(px.r, aurora::detail::blend_srgb_over(96, s.r, sa));
            AURORA_TEST_CHECK_EQ(px.g, aurora::detail::blend_srgb_over(144, s.g, sa));
            AURORA_TEST_CHECK_EQ(px.b, aurora::detail::blend_srgb_over(192, s.b, sa));
        }
    }

    // 一般仿射路径（旋转）同口径：与「逐像素映射 + blend_pixel」基准逐位一致。
    constexpr int logical = 8;
    Painter src2;
    src2.begin(4, 4);
    src2.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 4.0F), Color{200, 120, 60, 128});
    const Matrix2D m = Matrix2D::from_rotate_about(45.0F, Point{.x = 2.0F, .y = 2.0F});
    Painter subject;
    subject.begin(logical, logical);
    subject.fill_rect(rect_at(0.0F, 0.0F, static_cast<float>(logical), static_cast<float>(logical)), base);
    subject.composite(src2, m);
    Painter reference;
    reference.begin(logical, logical);
    reference.fill_rect(rect_at(0.0F, 0.0F, static_cast<float>(logical), static_cast<float>(logical)), base);
    const auto inv_opt = m.inverse();
    if (!inv_opt.has_value()) {
        AURORA_TEST_CHECK_MSG(false, "expected invertible matrix");
        return;
    }
    const Matrix2D inv = *inv_opt;
    for (int y = 0; y < logical; ++y) {
        for (int x = 0; x < logical; ++x) {
            const Point lp =
                inv.apply_to_point(Point{.x = static_cast<float>(x) + 0.5F, .y = static_cast<float>(y) + 0.5F});
            if (lp.x >= 0.0F && lp.x < 4.0F && lp.y >= 0.0F && lp.y < 4.0F) {
                const Color c = src2.get_pixel(static_cast<int>(std::floor(lp.x)), static_cast<int>(std::floor(lp.y)));
                if (c.a != 0) {
                    reference.blend_pixel(x, y, c);
                }
            }
        }
    }
    AURORA_TEST_CHECK_EQ(count_diff_pixels(subject, reference), 0);
}

AURORA_TEST_CASE(composite_with_singular_matrix_keeps_destination_unchanged) {
    const Color base{10, 20, 30, 255};
    Painter src;
    src.begin(4, 4);
    const Rect src_rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 4.0F, .height = 4.0F}};
    src.fill_rect(src_rect, Color{200, 40, 50, 255});

    Painter dst;
    dst.begin(8, 8);
    const Rect dst_rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 8.0F, .height = 8.0F}};
    dst.fill_rect(dst_rect, base);

    (void)Diagnostics::take();
    dst.composite(src, Matrix2D::from_scale(0.0F, 0.0F));
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            AURORA_TEST_CHECK_EQ(dst.get_pixel(x, y), base);
        }
    }
    AURORA_TEST_CHECK_EQ(Diagnostics::count(), std::size_t{0});
}

AURORA_TEST_CASE(blend_pixel_writes_single_pixel) {
    Painter p;
    p.begin(4, 4);
    p.blend_pixel(1, 1, Color::red());
    AURORA_TEST_CHECK_EQ(p.get_pixel(1, 1), Color::red());
    AURORA_TEST_CHECK_EQ(p.get_pixel(0, 0).a, 0);
}

AURORA_TEST_CASE(draw_image_scales_to_destination) {
    Image img;
    img.width = 1;
    img.height = 1;
    img.pixels = {255, 0, 0, 255};

    Painter p;
    p.begin(4, 4);
    p.draw_image(img, rect_at(0.0F, 0.0F, 4.0F, 4.0F));
    AURORA_TEST_CHECK_EQ(p.get_pixel(0, 0), Color::red());
    AURORA_TEST_CHECK_EQ(p.get_pixel(3, 3), Color::red());
}

AURORA_TEST_CASE(draw_image_one_to_one_blits_exactly) {
    // 1:1 且整数锚点时走整行直拷快路径：每个像素与源逐字节一致（不经采样/混合改写）。
    Image img;
    img.width = 2;
    img.height = 2;
    img.pixels = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255};

    Painter p;
    p.begin(4, 4);
    p.draw_image(img, rect_at(1.0F, 1.0F, 2.0F, 2.0F));
    AURORA_TEST_CHECK_EQ(p.get_pixel(1, 1), Color(255, 0, 0));
    AURORA_TEST_CHECK_EQ(p.get_pixel(2, 1), Color(0, 255, 0));
    AURORA_TEST_CHECK_EQ(p.get_pixel(1, 2), Color(0, 0, 255));
    AURORA_TEST_CHECK_EQ(p.get_pixel(2, 2), Color(255, 255, 0));
    AURORA_TEST_CHECK_EQ(p.get_pixel(0, 0).a, 0);  // 目标矩形外不受影响
}

AURORA_TEST_CASE(draw_image_one_to_one_translucent_blends) {
    // 半透明 1:1 贴图不得走直拷（否则透明通道被硬写成不透明）：须与底色混合。
    Image img;
    img.width = 1;
    img.height = 1;
    img.pixels = {255, 0, 0, 128};

    Painter p;
    p.begin(1, 1);
    p.fill_rect(rect_at(0.0F, 0.0F, 1.0F, 1.0F), Color(0, 0, 255));
    p.draw_image(img, rect_at(0.0F, 0.0F, 1.0F, 1.0F));
    const Color c = p.get_pixel(0, 0);
    AURORA_TEST_CHECK_GT(static_cast<int>(c.r), 0);
    AURORA_TEST_CHECK_GT(static_cast<int>(c.b), 0);
}

AURORA_TEST_CASE(linear_gradient_interpolates_along_axis) {
    Painter p;
    p.begin(8, 1);
    p.draw_linear_gradient(rect_at(0.0F, 0.0F, 8.0F, 1.0F), Point{.x = 0.0F, .y = 0.0F}, Point{.x = 8.0F, .y = 0.0F},
                           {Color::black(), Color::white()}, {0.0F, 1.0F});

    // 沿轴单调变亮：起点暗于终点。
    AURORA_TEST_CHECK_LT(p.get_pixel(0, 0).r, p.get_pixel(7, 0).r);
}

// 全局透明度恰为 1 时，渐变内区的 alpha 量化走恒等快路径（跳过 std::lround）；与「全局透明度
// 略小于 1、量化后仍为 255」的通用路径必须逐字节一致。覆盖多色标单调分段、色标未覆盖 [0,1]
// 的 sample_gradient 回退，以及圆角裁剪下的全覆写区与过渡带。
AURORA_TEST_CASE(linear_gradient_unit_alpha_matches_quantized_path) {
    struct Scene {
        Point start;
        Point end;
        std::vector<Color> colors;
        std::vector<float> stops;
    };
    const Scene scenes[] = {
        {
            .start = Point{.x = -4.0F, .y = 6.0F},
            .end = Point{.x = 70.0F, .y = 58.0F},
            .colors = {Color{20, 40, 60, 255}, Color{90, 130, 170, 255}, Color{220, 200, 180, 255},
                       Color{240, 30, 20, 255}},
            .stops = {0.0F, 0.25F, 0.6F, 1.0F},
        },
        {
            .start = Point{.x = 6.0F, .y = -4.0F},
            .end = Point{.x = 58.0F, .y = 70.0F},
            .colors = {Color{10, 90, 30, 255}, Color{200, 60, 20, 255}, Color{30, 40, 210, 255},
                       Color{240, 230, 220, 255}},
            .stops = {0.0F, 0.3F, 0.7F, 1.0F},
        },
        {
            // 首标晚于 0：分段路径不成立，走逐像素 sample_gradient（t 对首标取尾色的既有回退）。
            .start = Point{.x = 0.0F, .y = 0.0F},
            .end = Point{.x = 48.0F, .y = 48.0F},
            .colors = {Color{40, 20, 10, 255}, Color{120, 180, 60, 255}, Color{250, 240, 200, 255}},
            .stops = {0.1F, 0.5F, 1.0F},
        },
    };
    const Rect canvas = rect_at(0.0F, 0.0F, 48.0F, 48.0F);
    const Rect clip_rect = rect_at(5.0F, 6.0F, 38.0F, 36.0F);
    for (const Scene &s : scenes) {
        for (int clip_kind = 0; clip_kind < 2; ++clip_kind) {
            Painter unit_alpha;
            unit_alpha.begin(48, 48);
            unit_alpha.set_alpha(1.0);
            Painter quantized;
            quantized.begin(48, 48);
            quantized.set_alpha(0.999999);  // 量化后 alpha 仍为原值，仅强制走 lround 路径
            for (Painter *canvas_painter : {&unit_alpha, &quantized}) {
                if (clip_kind == 1) {
                    canvas_painter->push_clip_rounded(clip_rect, 10.0F);
                }
            }
            unit_alpha.draw_linear_gradient(canvas, s.start, s.end, s.colors, s.stops);
            quantized.draw_linear_gradient(canvas, s.start, s.end, s.colors, s.stops);
            for (Painter *canvas_painter : {&unit_alpha, &quantized}) {
                if (clip_kind == 1) {
                    canvas_painter->pop_clip();
                }
            }

            AURORA_TEST_REQUIRE_TRUE(buffers_equal(unit_alpha, quantized));
        }
    }
}

// 多色标径向渐变的行内全覆写区改走单调分段推进后，必须与逐像素 sample_gradient 正交基准
// 逐位一致。半径跨多段色标、圆心非整数锚点（触发 V 形左右两段），分段索引双向推进都要覆盖。
AURORA_TEST_CASE(radial_gradient_segmented_matches_per_pixel_reference) {
    struct Scene {
        Point center;
        float radius;
        std::vector<Color> colors;
        std::vector<float> stops;
    };
    const Scene scenes[] = {
        {
            .center = Point{.x = 24.0F, .y = 23.0F},
            .radius = 30.0F,
            .colors = {Color{20, 40, 60, 255}, Color{90, 130, 170, 255}, Color{220, 200, 180, 255},
                       Color{240, 30, 20, 255}},
            .stops = {0.0F, 0.25F, 0.6F, 1.0F},
        },
        {
            .center = Point{.x = 12.5F, .y = 18.25F},
            .radius = 26.0F,
            .colors = {Color{10, 10, 10, 255}, Color{60, 90, 120, 255}, Color{200, 210, 220, 255}},
            .stops = {0.0F, 0.4F, 0.85F},  // 末标 < 1：触发补尾平台，仍是分段路径
        },
        {
            // 整数圆心：圆心所在行的 x == cx 像素 t 恰为 0（非内部点），段边界落在 0.5。
            .center = Point{.x = 24.0F, .y = 24.0F},
            .radius = 30.0F,
            .colors = {Color{40, 10, 60, 255}, Color{120, 60, 30, 255}, Color{10, 180, 90, 255},
                       Color{250, 240, 230, 255}},
            .stops = {0.0F, 0.5F, 0.75F, 1.0F},
        },
    };
    const Rect canvas = rect_at(0.0F, 0.0F, 48.0F, 48.0F);
    for (const Scene &s : scenes) {
        Painter subject;
        subject.begin(48, 48);
        subject.draw_radial_gradient(canvas, s.center, s.radius, s.colors, s.stops);

        // 正交基准：逐像素用测试端独立采样填充一张 Image，再经 1:1 直拷（全不透明、
        // 整数锚点、global_alpha=1、无圆角裁剪时逐字节写入）铺到参考画布。采样表达式与
        // 库内 sample_gradient 同口径，但不走单调推进，也不调用库的任何采样入口。
        Image ref_img;
        ref_img.width = 48;
        ref_img.height = 48;
        ref_img.pixels.resize(static_cast<std::size_t>(48) * 48U * 4U);
        const float inv_r = 1.0F / s.radius;
        for (int y = 0; y < 48; ++y) {
            for (int x = 0; x < 48; ++x) {
                const float px = static_cast<float>(x) - s.center.x;
                const float py = static_cast<float>(y) - s.center.y;
                const float dist = std::sqrt((px * px) + (py * py));
                const float t = std::max(0.0F, std::min(1.0F, dist * inv_r));
                const Color c = reference_gradient_sample(s.colors, s.stops, t);
                const std::size_t i = ((static_cast<std::size_t>(y) * 48U) + static_cast<std::size_t>(x)) * 4U;
                ref_img.pixels[i + 0U] = c.r;
                ref_img.pixels[i + 1U] = c.g;
                ref_img.pixels[i + 2U] = c.b;
                ref_img.pixels[i + 3U] = c.a;
            }
        }
        Painter reference;
        reference.begin(48, 48);
        reference.draw_image(ref_img, canvas);
        AURORA_TEST_CHECK_EQ(count_diff_pixels(subject, reference), 0);
    }
}

// 守卫成立时多色标径向的全覆写区按段复用扫描线内核；把 global_alpha 取略小于 1（量化后 alpha
// 仍为 255、守卫失败）即走逐像素回退。两条路径的写出口径相同，缓冲必须逐字节一致。
// 全覆写区在圆角裁剪下按定义 coverage 恒为 1，故守卫不再要求「无圆角裁剪」——同一组几何
// 在无裁剪与圆角裁剪下各比一次，后者同时覆盖行域收缩与圆弧过渡带。
AURORA_TEST_CASE(radial_gradient_span_batch_matches_per_pixel_fallback) {
    struct Scene {
        Point center;
        float radius;
        std::vector<Color> colors;
        std::vector<float> stops;
    };
    const Scene scenes[] = {
        {
            .center = Point{.x = 20.0F, .y = 21.0F},
            .radius = 34.0F,
            .colors = {Color{12, 32, 52, 255}, Color{80, 120, 160, 255}, Color{210, 190, 170, 255},
                       Color{250, 40, 30, 255}},
            .stops = {0.0F, 0.2F, 0.55F, 1.0F},
        },
        {
            .center = Point{.x = 11.5F, .y = 16.25F},
            .radius = 24.0F,
            .colors = {Color{5, 15, 25, 255}, Color{70, 100, 130, 255}, Color{230, 220, 210, 255}},
            .stops = {0.0F, 0.35F, 0.8F},  // 末标 < 1：触发补尾平台，仍是分段路径
        },
        {
            // 整数圆心 + 圆心所在行（t == 0 的非内部点）+ 段边界恰为 0.5。
            .center = Point{.x = 24.0F, .y = 24.0F},
            .radius = 30.0F,
            .colors = {Color{30, 90, 40, 255}, Color{190, 60, 20, 255}, Color{20, 60, 190, 255},
                       Color{240, 230, 220, 255}},
            .stops = {0.0F, 0.5F, 0.8F, 1.0F},
        },
        {
            // 圆心在画布外：多数行 t 饱和到 1，只有少数行跨越内部段。
            .center = Point{.x = -10.0F, .y = 26.0F},
            .radius = 48.0F,
            .colors = {Color{10, 20, 30, 255}, Color{90, 140, 60, 255}, Color{200, 120, 40, 255},
                       Color{220, 210, 200, 255}, Color{250, 250, 250, 255}},
            .stops = {0.0F, 0.15F, 0.4F, 0.7F, 1.0F},
        },
        {
            // 小半径 + 密集窄段：每行多个短 run，终点估计与步进必须逐段对齐。
            .center = Point{.x = 24.0F, .y = 24.0F},
            .radius = 7.5F,
            .colors = {Color{0, 0, 0, 255}, Color{60, 20, 80, 255}, Color{140, 40, 60, 255}, Color{200, 120, 40, 255},
                       Color{240, 220, 120, 255}, Color{255, 255, 255, 255}},
            .stops = {0.0F, 0.12F, 0.3F, 0.55F, 0.8F, 1.0F},
        },
        {
            // 整数半径 + 整数圆心：py 恰等于 r 的两行与圆相切（radicand == 0），饱和平台
            // 覆盖整行；相邻行则只饱和一半，解析边界必须与逐像素谓词逐列对齐。
            .center = Point{.x = 24.0F, .y = 24.0F},
            .radius = 7.0F,
            .colors = {Color{9, 19, 29, 255}, Color{90, 60, 150, 255}, Color{220, 130, 60, 255},
                       Color{250, 250, 240, 255}},
            .stops = {0.0F, 0.3F, 0.7F, 1.0F},
        },
    };
    const Rect canvas = rect_at(0.0F, 0.0F, 48.0F, 48.0F);
    const Rect clip_rect = rect_at(6.0F, 7.0F, 36.0F, 34.0F);
    for (const Scene &s : scenes) {
        for (int clip_kind = 0; clip_kind < 2; ++clip_kind) {
            Painter batched;
            batched.begin(48, 48);
            batched.set_alpha(1.0);
            Painter fallback;
            fallback.begin(48, 48);
            fallback.set_alpha(0.999999);
            for (Painter *canvas_painter : {&batched, &fallback}) {
                if (clip_kind == 1) {
                    canvas_painter->push_clip_rounded(clip_rect, 12.0F);
                }
            }
            batched.draw_radial_gradient(canvas, s.center, s.radius, s.colors, s.stops);
            fallback.draw_radial_gradient(canvas, s.center, s.radius, s.colors, s.stops);
            for (Painter *canvas_painter : {&batched, &fallback}) {
                if (clip_kind == 1) {
                    canvas_painter->pop_clip();
                }
            }

            AURORA_TEST_REQUIRE_TRUE(buffers_equal(batched, fallback));
        }
    }
}

// 圆角裁剪下的线性 / 径向渐变：过渡带收缩到 coverage > 0 的支持区间后，圆弧边缘的逐像素
// 落笔与内部全覆写都必须与「逐像素采样 + blend_pixel 精确 coverage」基准逐位一致。
// 覆盖区间收缩既不能把边缘列漏掉（转红），也不能把区外列写出（转红）。
AURORA_TEST_CASE(gradient_rounded_clip_matches_per_pixel_coverage) {
    struct Shape {
        Rect rect{};
        float radius = 0.0F;
    };
    const Shape shapes[] = {
        {.rect = rect_at(6.0F, 6.0F, 52.0F, 52.0F), .radius = 26.0F},  // 正胶囊：每行都落在圆弧带
        {.rect = rect_at(8.5F, 5.25F, 47.0F, 54.0F), .radius = 12.5F},  // 普通圆角 + 非整数锚点
    };
    // 全不透明色标：内部整段写入与逐像素 blend_pixel 在此基础上必须逐值相同，
    // 差异只可能来自覆盖度判定，而不会被两套混色口径淹没。
    const std::vector<Color> colors = {Color{20, 40, 60, 255}, Color{90, 130, 170, 255}, Color{220, 200, 180, 255},
                                       Color{240, 30, 20, 255}};
    const std::vector<float> stops = {0.0F, 0.25F, 0.6F, 1.0F};
    const Rect canvas = rect_at(0.0F, 0.0F, 64.0F, 64.0F);
    // 轴向渐变取长度 64（len² = 4096 = 2¹²，倒数与每像素 t 增量都是精确二进制小数）：
    // 线性渐变的全覆写区按 `t += t_step` 递推 t，本用例要钉的是裁剪带，故让递推与逐像素
    // 直接求值逐位相同，避免把插值的末位差当成覆盖度差。水平/竖直两个方向分别覆盖
    // 「左右过渡带」与「整行落在过渡带」的形态。
    const Point lin_h_start{.x = -4.0F, .y = 32.0F};
    const Point lin_h_end{.x = 60.0F, .y = 32.0F};
    const Point lin_v_start{.x = 32.0F, .y = -4.0F};
    const Point lin_v_end{.x = 32.0F, .y = 60.0F};
    constexpr float k_lin_inv_len_sq = 1.0F / 4096.0F;
    // 径向渐变几何：圆心非整数、半径跨全部色标。
    const Point rad_center{.x = 30.0F, .y = 31.0F};
    const float rad_radius = 40.0F;
    const float rad_inv_r = 1.0F / rad_radius;
    for (const Shape &s : shapes) {
        for (int kind = 0; kind < 3; ++kind) {
            Painter subject;
            subject.begin(64, 64);
            subject.fill_rect(canvas, Color::white());
            subject.push_clip_rounded(s.rect, s.radius);
            if (kind == 0) {
                subject.draw_linear_gradient(canvas, lin_h_start, lin_h_end, colors, stops);
            } else if (kind == 1) {
                subject.draw_linear_gradient(canvas, lin_v_start, lin_v_end, colors, stops);
            } else {
                subject.draw_radial_gradient(canvas, rad_center, rad_radius, colors, stops);
            }
            subject.pop_clip();

            // 正交基准：与 draw_*_gradient 同一 t 表达式（同乘倒数、同钳位），逐像素 blend_pixel
            // 走精确 coverage，不使用行级全覆写与过渡带收缩。
            Painter reference;
            reference.begin(64, 64);
            reference.fill_rect(canvas, Color::white());
            reference.push_clip_rounded(s.rect, s.radius);
            for (int y = 0; y < 64; ++y) {
                for (int x = 0; x < 64; ++x) {
                    float t = 0.0F;
                    if (kind == 0) {
                        t = ((static_cast<float>(x) - lin_h_start.x) * 64.0F) * k_lin_inv_len_sq;
                    } else if (kind == 1) {
                        t = ((static_cast<float>(y) - lin_v_start.y) * 64.0F) * k_lin_inv_len_sq;
                    } else {
                        const float px = static_cast<float>(x) - rad_center.x;
                        const float py = static_cast<float>(y) - rad_center.y;
                        const float dist = std::sqrt((px * px) + (py * py));
                        t = dist * rad_inv_r;
                    }
                    t = std::max(0.0F, std::min(1.0F, t));
                    reference.blend_pixel(x, y, reference_gradient_sample(colors, stops, t));
                }
            }
            reference.pop_clip();

            AURORA_TEST_CHECK_EQ(count_diff_pixels(subject, reference), 0);
        }
    }
}

AURORA_TEST_CASE(draw_line_covers_diagonal) {
    Painter p;
    p.begin(6, 6);
    p.draw_line(Point{.x = 0.0F, .y = 0.0F}, Point{.x = 5.0F, .y = 5.0F}, 1.0F, Color::red());
    AURORA_TEST_CHECK_GT(count_reddish(p), 0);
}

namespace {
/// @brief 逐像素基准：按 draw_line 的文档口径（像素中心采样、t 钳到 [0,1] 得圆帽、1px 羽化、
/// `lround` 量化）逐像素复算覆盖率并 `blend_pixel` 写入同一底色，用于整幅逐字节对照。
auto reference_draw_line(Painter &p, Point a, Point b, float width, Color c) -> void {
    const float s = p.scale();
    const float ax = a.x * s;
    const float ay = a.y * s;
    const float bx = b.x * s;
    const float by = b.y * s;
    const float hw = width * s * 0.5F;
    const float dx = bx - ax;
    const float dy = by - ay;
    const float len_sq = (dx * dx) + (dy * dy);
    for (int y = 0; y < p.height(); ++y) {
        for (int x = 0; x < p.width(); ++x) {
            const float px = static_cast<float>(x) + 0.5F - ax;
            const float py = static_cast<float>(y) + 0.5F - ay;
            const float t = len_sq > 0.0F ? std::clamp(((px * dx) + (py * dy)) / len_sq, 0.0F, 1.0F) : 0.0F;
            const float ex = px - (t * dx);
            const float ey = py - (t * dy);
            const float dist = std::sqrt((ex * ex) + (ey * ey));
            const float cov = std::clamp(hw + 0.5F - dist, 0.0F, 1.0F);
            if (cov <= 0.0F) {
                continue;
            }
            Color pc = c;
            pc.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(c.a) * cov));
            p.blend_pixel(x, y, pc);
        }
    }
}
}  // namespace

AURORA_TEST_CASE(draw_line_row_span_matches_per_pixel_reference) {
    // 按行包络只收窄迭代列：被跳过的列在基准里必然 cov == 0，故整幅输出必须逐字节一致。
    struct Scene {
        Point a;
        Point b;
        float width;
        Color color;
        Color base;  // 不透明底（走线性光混合）与全透明底（走 alpha 抬升）各取一例
        float scale;
    };
    const std::vector<Scene> scenes = {
        {.a = {.x = 5.0F, .y = 10.0F},
         .b = {.x = 90.0F, .y = 10.0F},
         .width = 3.0F,
         .color = Color::red(),
         .base = Color{0, 0, 0, 255},
         .scale = 1.0F},
        {.a = {.x = 10.0F, .y = 5.0F},
         .b = {.x = 10.0F, .y = 90.0F},
         .width = 3.0F,
         .color = Color::red(),
         .base = Color{0, 0, 0, 255},
         .scale = 1.0F},
        {.a = {.x = 0.0F, .y = 0.0F},
         .b = {.x = 95.0F, .y = 95.0F},
         .width = 7.5F,
         .color = Color{200, 40, 30, 255},
         .base = Color{0, 0, 0, 255},
         .scale = 1.0F},
        {.a = {.x = 2.0F, .y = 40.0F},
         .b = {.x = 94.0F, .y = 55.0F},
         .width = 5.25F,
         .color = Color::blue(),
         .base = Color{0, 0, 0, 255},
         .scale = 1.0F},
        {.a = {.x = 40.0F, .y = 2.0F},
         .b = {.x = 55.0F, .y = 94.0F},
         .width = 5.25F,
         .color = Color::blue(),
         .base = Color{0, 0, 0, 255},
         .scale = 1.0F},
        {.a = {.x = 48.0F, .y = 48.0F},
         .b = {.x = 48.0F, .y = 48.0F},
         .width = 4.0F,
         .color = Color::red(),
         .base = Color{0, 0, 0, 255},
         .scale = 1.0F},
        {.a = {.x = 10.0F, .y = 20.0F},
         .b = {.x = 80.0F, .y = 70.0F},
         .width = 0.6F,
         .color = Color::red(),
         .base = Color{0, 0, 0, 0},
         .scale = 1.0F},
        {.a = {.x = 5.0F, .y = 80.0F},
         .b = {.x = 90.0F, .y = 20.0F},
         .width = 9.0F,
         .color = Color{200, 40, 30, 128},
         .base = Color{0, 0, 0, 255},
         .scale = 1.0F},
        {.a = {.x = 3.0F, .y = 60.0F},
         .b = {.x = 60.0F, .y = 3.0F},
         .width = 6.0F,
         .color = Color::red(),
         .base = Color{0, 0, 0, 0},
         .scale = 1.5F},
    };
    for (const Scene &s : scenes) {
        const bool scaled = s.scale != 1.0F;
        const int logical = 96;
        Painter actual;
        if (scaled) {
            actual.set_scale(s.scale);
        }
        actual.begin(logical, logical);
        Painter expected;
        if (scaled) {
            expected.set_scale(s.scale);
        }
        expected.begin(logical, logical);

        const Rect full = rect_at(0.0F, 0.0F, static_cast<float>(logical), static_cast<float>(logical));
        actual.fill_rect(full, s.base);
        expected.fill_rect(full, s.base);

        actual.draw_line(s.a, s.b, s.width, s.color);
        reference_draw_line(expected, s.a, s.b, s.width, s.color);
        AURORA_TEST_REQUIRE_TRUE(buffers_equal(actual, expected));
    }
}

AURORA_TEST_CASE(shift_pixels_moves_content_down) {
    Painter p;
    p.begin(4, 4);
    p.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 1.0F), Color::red());
    p.shift_pixels(1.0F);

    AURORA_TEST_CHECK_EQ(p.get_pixel(2, 1), Color::red());  // 内容下移一行
    AURORA_TEST_CHECK_EQ(p.get_pixel(2, 0).a, 0);  // 让出的条带归零
}

AURORA_TEST_CASE(to_image_exports_canvas) {
    Painter p;
    p.begin(4, 3);
    p.fill_rect(rect_at(0.0F, 0.0F, 4.0F, 3.0F), Color::blue());

    const Image exported = p.to_image();
    AURORA_TEST_CHECK_EQ(exported.width, 4);
    AURORA_TEST_CHECK_EQ(exported.height, 3);
    AURORA_TEST_CHECK_EQ(exported.pixels.size(), 4U * 3U * 4U);
}

AURORA_TEST_CASE(get_pixel_out_of_range_returns_transparent) {
    Painter p;
    p.begin(4, 4);
    // 越界一律返回透明色（a=0），而非不透明黑：调用方可据此区分「未绘制」与「绘制为黑」。
    AURORA_TEST_CHECK_EQ(p.get_pixel(-1, 0), Color{0, 0, 0, 0});
    AURORA_TEST_CHECK_EQ(p.get_pixel(0, -1), Color{0, 0, 0, 0});
    AURORA_TEST_CHECK_EQ(p.get_pixel(4, 0), Color{0, 0, 0, 0});
    AURORA_TEST_CHECK_EQ(p.get_pixel(0, 4), Color{0, 0, 0, 0});
}

AURORA_TEST_CASE(draw_text_runs_matches_individual_draw_text_calls) {
    // 批量化只省每次调用的字体面解析与行高度量，不得改变任何落笔坐标：整屏逐位比对。
    // 第三段的字重与前后不同，覆盖「换 Font 即重建发射上下文」那条分支。
    const Font regular{.family = "sans-serif", .size_pt = 14.0F, .weight = FontWeight::Normal};
    const Font bold{.family = "sans-serif", .size_pt = 14.0F, .weight = FontWeight::Bold};
    const auto runs = {
        render::TextRun{
            .text = "alpha", .box = rect_at(4.0F, 6.0F, 60.0F, 20.0F), .font = regular, .color = Color::red()},
        render::TextRun{
            .text = "0-9 \xC3\xA9", .box = rect_at(70.0F, 6.0F, 60.0F, 20.0F), .font = regular, .color = Color::blue()},
        render::TextRun{
            .text = "beta", .box = rect_at(4.0F, 30.0F, 60.0F, 20.0F), .font = bold, .color = Color::green()}};

    Painter batch;
    batch.begin(140, 56);
    batch.draw_text_runs(std::span<const render::TextRun>{runs});

    Painter single;
    single.begin(140, 56);
    for (const auto &run : runs) {
        single.draw_text(run.box, std::string{run.text}, run.font, run.color);
    }
    AURORA_TEST_REQUIRE_EQ(count_diff_pixels(batch, single), 0);
}

AURORA_TEST_CASE(draw_text_runs_paints_each_run_with_its_own_color) {
    Painter p;
    p.begin(140, 24);
    const Font f{.family = "sans-serif", .size_pt = 14.0F, .weight = FontWeight::Normal};
    const auto runs = {
        render::TextRun{.text = "left", .box = rect_at(2.0F, 2.0F, 60.0F, 20.0F), .font = f, .color = Color::red()},
        render::TextRun{.text = "right", .box = rect_at(72.0F, 2.0F, 60.0F, 20.0F), .font = f, .color = Color::blue()}};
    p.draw_text_runs(std::span<const render::TextRun>{runs});

    // 两段各自着色：换色不要求重建绘制上下文，也不得让后一段覆盖前一段的色调。
    auto reddish = 0;
    auto bluish = 0;
    for (int y = 0; y < p.height(); ++y) {
        for (int x = 0; x < 64; ++x) {
            reddish += color_is_reddish(p.get_pixel(x, y)) ? 1 : 0;
        }
        for (int x = 68; x < p.width(); ++x) {
            bluish += color_is_bluish(p.get_pixel(x, y)) ? 1 : 0;
        }
    }
    AURORA_TEST_CHECK_GT(reddish, 0);
    AURORA_TEST_CHECK_GT(bluish, 0);
}

AURORA_TEST_CASE(empty_draw_text_runs_batch_is_a_no_op) {
    Painter p;
    p.begin(8, 8);
    p.draw_text_runs(std::span<const render::TextRun>{});
    AURORA_TEST_CHECK_EQ(p.get_pixel(4, 4), Color{0, 0, 0, 0});
}

AURORA_TEST_CASE(draw_text_runs_with_opts_matches_individual_draw_text_calls) {
    // 带 opts 的批量入口必须与逐个 `draw_text(..., opts)` 逐位一致：字距/词距/斜体整批同值。
    const Font f{.family = "sans-serif", .size_pt = 14.0F, .weight = FontWeight::Normal};
    const auto runs = {
        render::TextRun{.text = "spacing", .box = rect_at(4.0F, 6.0F, 130.0F, 20.0F), .font = f, .color = Color::red()},
        render::TextRun{
            .text = "wrap it", .box = rect_at(4.0F, 30.0F, 130.0F, 20.0F), .font = f, .color = Color::blue()}};
    const render::TextLayoutOpts opts{.letter_spacing = 1.5F, .word_spacing = 2.0F, .italic = true};

    Painter batch;
    batch.begin(160, 56);
    batch.draw_text_runs(std::span<const render::TextRun>{runs}, opts);

    Painter single;
    single.begin(160, 56);
    for (const auto &run : runs) {
        single.draw_text(run.box, std::string{run.text}, run.font, run.color, opts);
    }
    AURORA_TEST_REQUIRE_EQ(count_diff_pixels(batch, single), 0);
}

AURORA_TEST_CASE(draw_text_runs_with_aa_mode_and_opts_matches_individual_calls) {
    // 显式 aa_mode 的批量入口同样逐位等价于逐个 `draw_text(..., aa_mode, opts)`。
    const Font f{.family = "sans-serif", .size_pt = 14.0F, .weight = FontWeight::Normal};
    const auto runs = {
        render::TextRun{.text = "Aa", .box = rect_at(2.0F, 2.0F, 80.0F, 20.0F), .font = f, .color = Color::black()}};
    const render::TextLayoutOpts opts{.letter_spacing = 0.0F, .word_spacing = 0.0F, .italic = false};
    constexpr auto aa = render::TextAAMode::ClearType;

    Painter batch;
    batch.begin(96, 28);
    batch.draw_text_runs(std::span<const render::TextRun>{runs}, aa, opts);

    Painter single;
    single.begin(96, 28);
    for (const auto &run : runs) {
        single.draw_text(run.box, std::string{run.text}, run.font, run.color, aa, opts);
    }
    AURORA_TEST_REQUIRE_EQ(count_diff_pixels(batch, single), 0);
}

AURORA_TEST_CASE(draw_text_runs_recording_matches_individual_draw_text_commands) {
    // 录制态：批量入口逐片段落 DrawText，命令条数与回放像素都须与逐个 draw_text 一致
    // （片段文本经复用缓冲入池不得丢失或多出内容）。
    const Font f{.family = "sans-serif", .size_pt = 14.0F, .weight = FontWeight::Normal};
    const auto runs = {
        render::TextRun{.text = "first", .box = rect_at(4.0F, 4.0F, 90.0F, 20.0F), .font = f, .color = Color::red()},
        render::TextRun{
            .text = "second", .box = rect_at(4.0F, 28.0F, 90.0F, 20.0F), .font = f, .color = Color::blue()}};
    const render::TextLayoutOpts opts{};

    Painter batch_recorder;
    batch_recorder.begin(120, 56);
    DisplayList batch_list;
    batch_recorder.record(batch_list);
    batch_recorder.draw_text_runs(std::span<const render::TextRun>{runs}, render::TextAAMode::Supersample, opts);
    batch_recorder.stop();

    Painter single_recorder;
    single_recorder.begin(120, 56);
    DisplayList single_list;
    single_recorder.record(single_list);
    for (const auto &run : runs) {
        single_recorder.draw_text(run.box, std::string{run.text}, run.font, run.color, render::TextAAMode::Supersample,
                                  opts);
    }
    single_recorder.stop();

    AURORA_TEST_CHECK_EQ(batch_list.cmd_count(), single_list.cmd_count());
    AURORA_TEST_CHECK_EQ(batch_list.cmd_count(), runs.size());

    Painter batch_canvas;
    batch_canvas.begin(120, 56);
    batch_list.replay(batch_canvas);

    Painter single_canvas;
    single_canvas.begin(120, 56);
    single_list.replay(single_canvas);
    AURORA_TEST_REQUIRE_EQ(count_diff_pixels(batch_canvas, single_canvas), 0);
}

AURORA_TEST_CASE(draw_text_runs_italic_changes_pixels_but_keeps_layout) {
    // 斜体只改变字形倾角，不得改变排版盒/行高：非斜体批与斜体批在**整盒**上必有像素差，
    // 而段落盒高度（排版盒）由调用方给定、不受 italic 影响。
    const Font f{.family = "sans-serif", .size_pt = 16.0F, .weight = FontWeight::Normal};
    const auto runs = {render::TextRun{
        .text = "Italic", .box = rect_at(2.0F, 2.0F, 120.0F, 24.0F), .font = f, .color = Color::black()}};

    Painter upright;
    upright.begin(128, 32);
    upright.draw_text_runs(std::span<const render::TextRun>{runs}, render::TextLayoutOpts{});

    Painter slanted;
    slanted.begin(128, 32);
    slanted.draw_text_runs(std::span<const render::TextRun>{runs},
                           render::TextLayoutOpts{.letter_spacing = 0.0F, .word_spacing = 0.0F, .italic = true});

    AURORA_TEST_CHECK_GT(count_diff_pixels(upright, slanted), 0);
}

AURORA_TEST_CASE(draw_text_runs_letter_spacing_matches_single_fragment) {
    // 正/负字距的批量结果须分别等于同字距的逐个绘制：收紧不得被批量路径夹掉。
    const Font f{.family = "sans-serif", .size_pt = 14.0F, .weight = FontWeight::Normal};
    const auto runs = {render::TextRun{
        .text = "tracking", .box = rect_at(2.0F, 2.0F, 160.0F, 20.0F), .font = f, .color = Color::black()}};

    for (const float ls : {-1.0F, 2.5F}) {
        const render::TextLayoutOpts opts{.letter_spacing = ls};
        Painter batch;
        batch.begin(168, 28);
        batch.draw_text_runs(std::span<const render::TextRun>{runs}, opts);

        Painter single;
        single.begin(168, 28);
        single.draw_text(runs.begin()->box, std::string{runs.begin()->text}, f, Color::black(), opts);

        AURORA_TEST_REQUIRE_EQ(count_diff_pixels(batch, single), 0);
    }
}

AURORA_TEST_CASE(quantize_global_alpha_grid) {
    // 助手是全局透明度整数化的唯一口径：网格覆盖端点、半透明与非整数乘积边界。
    const double alphas[] = {0.0, 0.25, 0.5, 1.0 / 3.0, 1.0};
    const int inputs[] = {0, 1, 2, 127, 128, 254, 255};
    for (const int a : inputs) {
        for (const double ga : alphas) {
            const auto rounded = static_cast<int>(std::lround(static_cast<double>(a) * ga));
            const int expected = rounded < 0 ? 0 : (rounded > 255 ? 255 : rounded);
            AURORA_TEST_CHECK_EQ(
                static_cast<int>(aurora::detail::quantize_global_alpha(static_cast<std::uint8_t>(a), ga)), expected);
        }
    }
}

AURORA_TEST_CASE(frame_base_skip_clear_matches_zeroed_base_for_opaque_full_frame) {
    // 不透明底色铺满整块缓冲时，跳过 begin 的整缓冲清零必须与「清零后同样铺满」逐字节一致：
    // 上帧残留的像素全部被底色覆盖，不得有任何字节漏网。
    const Color base{245, 245, 247, 255};
    Painter skipped;
    skipped.begin(16, 16);
    skipped.fill_rect(rect_at(0.0F, 0.0F, 16.0F, 16.0F), Color::red());  // 制造上帧残留
    aurora::detail::begin_frame(skipped, 16, 16, aurora::detail::FrameBase{.color = base});
    skipped.fill_rect(rect_at(0.0F, 0.0F, 16.0F, 16.0F), base);

    Painter zeroed;
    zeroed.begin(16, 16);
    zeroed.fill_rect(rect_at(0.0F, 0.0F, 16.0F, 16.0F), base);

    AURORA_TEST_REQUIRE_TRUE(buffers_equal(skipped, zeroed));
}

AURORA_TEST_CASE(frame_base_skip_clear_refuses_translucent_base) {
    // 半透明底色不能保证覆盖残留像素：必须回到全零基底（放宽 alpha 判据则该例转红）。
    Painter p;
    p.begin(8, 8);
    p.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color::red());
    aurora::detail::begin_frame(p, 8, 8, aurora::detail::FrameBase{.color = Color{245, 245, 247, 128}});
    AURORA_TEST_CHECK_TRUE(is_all_zero(p));
}

AURORA_TEST_CASE(frame_base_skip_clear_refuses_partial_coverage) {
    // 底色不铺满整块缓冲（异形/半覆盖外形）时必须清零，否则边角会看到上帧残留。
    Painter p;
    p.begin(8, 8);
    p.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color::red());
    aurora::detail::begin_frame(
        p, 8, 8, aurora::detail::FrameBase{.color = Color{245, 245, 247, 255}, .covers_whole_buffer = false});
    AURORA_TEST_CHECK_TRUE(is_all_zero(p));
}

AURORA_TEST_CASE(frame_base_skip_clear_forces_clear_on_size_change) {
    // 尺寸变化后旧缓冲的像素布局不再对应：必须清零，断言无旧尺寸残留。
    Painter p;
    p.begin(16, 16);
    p.fill_rect(rect_at(0.0F, 0.0F, 16.0F, 16.0F), Color::red());
    aurora::detail::begin_frame(p, 8, 8, aurora::detail::FrameBase{.color = Color{245, 245, 247, 255}});
    AURORA_TEST_REQUIRE_EQ(p.width(), 8);
    AURORA_TEST_REQUIRE_EQ(p.height(), 8);
    AURORA_TEST_CHECK_TRUE(is_all_zero(p));
}

AURORA_TEST_CASE(frame_base_skip_clear_forces_clear_after_scale_change) {
    // scale 变化但物理尺寸恰好不变（8×8 @1 → 4×4 @2）：残留像素属于另一种像素密度，必须清零。
    Painter p;
    p.begin(8, 8);
    p.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color::red());
    p.set_scale(2.0F);
    aurora::detail::begin_frame(p, 4, 4, aurora::detail::FrameBase{.color = Color{245, 245, 247, 255}});
    AURORA_TEST_REQUIRE_EQ(p.width(), 8);
    AURORA_TEST_REQUIRE_EQ(p.height(), 8);
    AURORA_TEST_CHECK_TRUE(is_all_zero(p));
}

AURORA_TEST_CASE(frame_base_skip_clear_refuses_recording_state) {
    // 录制态下 fill_rect 只入命令流、不落像素：保留旧缓冲会让 data() 暴露上帧画面，必须清零。
    Painter p;
    p.begin(8, 8);
    p.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color::red());

    DisplayList dl;
    p.record(dl);
    aurora::detail::begin_frame(p, 8, 8, aurora::detail::FrameBase{.color = Color{245, 245, 247, 255}});
    p.stop();

    AURORA_TEST_CHECK_TRUE(is_all_zero(p));
}

AURORA_TEST_CASE(composite_separable_affine_samples_nearest_source_pixel) {
    // 可分离仿射（m12 == m21 == 0）：缩放 / 平移走一维映射表快路径，落点必须是最近邻源像素。
    Painter src;
    src.begin(2, 2);
    src.fill_rect(rect_at(0.0F, 0.0F, 1.0F, 1.0F), Color{255, 0, 0, 255});
    src.fill_rect(rect_at(1.0F, 0.0F, 1.0F, 1.0F), Color{0, 255, 0, 255});
    src.fill_rect(rect_at(0.0F, 1.0F, 1.0F, 1.0F), Color{0, 0, 255, 255});
    src.fill_rect(rect_at(1.0F, 1.0F, 1.0F, 1.0F), Color{255, 255, 255, 255});

    auto src_color = [](int sx, int sy) -> Color {
        if (sx == 0 && sy == 0) {
            return Color{255, 0, 0, 255};
        }
        if (sx == 1 && sy == 0) {
            return Color{0, 255, 0, 255};
        }
        if (sx == 0 && sy == 1) {
            return Color{0, 0, 255, 255};
        }
        return Color{255, 255, 255, 255};
    };
    auto check_block = [&](Painter &dst, int step_x, int step_y) -> void {
        for (int y = 0; y < dst.height(); ++y) {
            for (int x = 0; x < dst.width(); ++x) {
                const Color want = src_color(x / step_x, y / step_y);
                const Color got = dst.get_pixel(x, y);
                AURORA_TEST_CHECK_EQ(static_cast<int>(got.r), static_cast<int>(want.r));
                AURORA_TEST_CHECK_EQ(static_cast<int>(got.g), static_cast<int>(want.g));
                AURORA_TEST_CHECK_EQ(static_cast<int>(got.b), static_cast<int>(want.b));
            }
        }
    };

    Painter uniform;
    uniform.begin(4, 4);
    uniform.composite(src, Matrix2D::from_scale(2.0F, 2.0F));
    check_block(uniform, 2, 2);

    Painter nonuniform;
    nonuniform.begin(4, 2);
    nonuniform.composite(src, Matrix2D::from_scale(2.0F, 1.0F));
    check_block(nonuniform, 2, 1);
}

AURORA_TEST_CASE(composite_translated_scale_maps_through_inverse) {
    // 平移 ∘ 缩放仍可分离：p' = 2p + 1 ⇒ 逆映射 (p − 1) / 2，落点按最近邻取源像素。
    Painter src;
    src.begin(2, 2);
    src.fill_rect(rect_at(0.0F, 0.0F, 1.0F, 1.0F), Color{255, 0, 0, 255});
    src.fill_rect(rect_at(1.0F, 0.0F, 1.0F, 1.0F), Color{0, 255, 0, 255});
    src.fill_rect(rect_at(0.0F, 1.0F, 1.0F, 1.0F), Color{0, 0, 255, 255});
    src.fill_rect(rect_at(1.0F, 1.0F, 1.0F, 1.0F), Color{255, 255, 255, 255});

    Painter dst;
    dst.begin(6, 6);
    const Matrix2D matrix = Matrix2D::from_translate(1.0F, 1.0F).compose(Matrix2D::from_scale(2.0F, 2.0F));
    dst.composite(src, matrix);

    // 目标 (1..4, 1..4) 覆盖源 2×2；边界外保持零基底。
    AURORA_TEST_CHECK_TRUE(dst.get_pixel(0, 0).a == 0);
    for (int y = 0; y < 6; ++y) {
        for (int x = 0; x < 6; ++x) {
            const Color got = dst.get_pixel(x, y);
            if (x < 1 || x > 4 || y < 1 || y > 4) {
                AURORA_TEST_CHECK_EQ(static_cast<int>(got.a), 0);
            }
        }
    }
    const Color top_left = dst.get_pixel(1, 1);
    AURORA_TEST_CHECK_EQ(static_cast<int>(top_left.r), 255);
    AURORA_TEST_CHECK_EQ(static_cast<int>(top_left.g), 0);
    const Color bottom_right = dst.get_pixel(4, 4);
    AURORA_TEST_CHECK_EQ(static_cast<int>(bottom_right.r), 255);
    AURORA_TEST_CHECK_EQ(static_cast<int>(bottom_right.g), 255);
    AURORA_TEST_CHECK_EQ(static_cast<int>(bottom_right.b), 255);
}

AURORA_TEST_CASE(composite_rotation_180_maps_corners_to_opposite_corners) {
    // 非可分离矩阵走一般仿射路径；绕中心 180° 旋转时四角互换（最近邻），验证内联写入分支。
    Painter src;
    src.begin(2, 2);
    src.fill_rect(rect_at(0.0F, 0.0F, 1.0F, 1.0F), Color{255, 0, 0, 255});
    src.fill_rect(rect_at(1.0F, 0.0F, 1.0F, 1.0F), Color{0, 255, 0, 255});
    src.fill_rect(rect_at(0.0F, 1.0F, 1.0F, 1.0F), Color{0, 0, 255, 255});
    src.fill_rect(rect_at(1.0F, 1.0F, 1.0F, 1.0F), Color{255, 255, 255, 255});

    Painter dst;
    dst.begin(2, 2);
    dst.composite(src, Matrix2D::from_rotate_about(180.0F, Point{.x = 1.0F, .y = 1.0F}));

    const Color tl = dst.get_pixel(0, 0);  // 源 (1,1) 白
    AURORA_TEST_CHECK_EQ(static_cast<int>(tl.r), 255);
    AURORA_TEST_CHECK_EQ(static_cast<int>(tl.g), 255);
    AURORA_TEST_CHECK_EQ(static_cast<int>(tl.b), 255);
    const Color br = dst.get_pixel(1, 1);  // 源 (0,0) 红
    AURORA_TEST_CHECK_EQ(static_cast<int>(br.r), 255);
    AURORA_TEST_CHECK_EQ(static_cast<int>(br.g), 0);
    AURORA_TEST_CHECK_EQ(static_cast<int>(br.b), 0);
    const Color tr = dst.get_pixel(1, 0);  // 源 (0,1) 蓝
    AURORA_TEST_CHECK_EQ(static_cast<int>(tr.r), 0);
    AURORA_TEST_CHECK_EQ(static_cast<int>(tr.b), 255);
    const Color bl = dst.get_pixel(0, 1);  // 源 (1,0) 绿
    AURORA_TEST_CHECK_EQ(static_cast<int>(bl.g), 255);
    AURORA_TEST_CHECK_EQ(static_cast<int>(bl.r), 0);
}

AURORA_TEST_CASE(composite_general_affine_matches_per_pixel_mapping) {
    // 一般仿射（旋转）路径把列中心乘项提出循环、并用整数等价换算替代 std::floor 取整：
    // 落点必须与「逐像素 apply_to_point + floor + set_pixel」的直译基准逐字节一致。
    // 源色覆盖全透明 / 中间 alpha / 不透明三条落笔分支。
    Painter src;
    src.begin(16, 16);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            const std::uint8_t a =
                ((x * 37) + (y * 59)) % 4 == 0 ? 0 : static_cast<std::uint8_t>(((x + y) % 3 == 0) ? 128 : 255);
            src.fill_rect(rect_at(static_cast<float>(x), static_cast<float>(y), 1.0F, 1.0F),
                          Color{static_cast<std::uint8_t>(x * 16), static_cast<std::uint8_t>(y * 16), 90, a});
        }
    }
    constexpr int logical = 32;
    const Rect full = rect_at(0.0F, 0.0F, static_cast<float>(logical), static_cast<float>(logical));
    const Matrix2D m = Matrix2D::from_rotate_about(30.0F, Point{.x = 16.0F, .y = 16.0F});

    Painter subject;
    subject.begin(logical, logical);
    subject.fill_rect(full, Color::white());
    subject.composite(src, m);

    Painter reference;
    reference.begin(logical, logical);
    reference.fill_rect(full, Color::white());
    const auto inv_opt = m.inverse();
    if (!inv_opt.has_value()) {
        AURORA_TEST_CHECK_MSG(false, "expected invertible matrix");
        return;
    }
    const Matrix2D inv = *inv_opt;
    constexpr float k_src_side = 16.0F;
    for (int y = 0; y < logical; ++y) {
        for (int x = 0; x < logical; ++x) {
            const Point lp =
                inv.apply_to_point(Point{.x = (static_cast<float>(x) + 0.5F), .y = (static_cast<float>(y) + 0.5F)});
            if (lp.x >= 0.0F && lp.x < k_src_side && lp.y >= 0.0F && lp.y < k_src_side) {
                const Color c = src.get_pixel(static_cast<int>(std::floor(lp.x)), static_cast<int>(std::floor(lp.y)));
                if (c.a != 0) {
                    reference.blend_pixel(x, y, c);
                }
            }
        }
    }
    AURORA_TEST_CHECK_EQ(count_diff_pixels(subject, reference), 0);
}

AURORA_TEST_CASE(composite_row_run_blit_matches_per_pixel) {
    // 可分离快路径的连续源段按 8 像素一组判定 alpha 齐一（整组搬运 / 跳过 / 逐像素回落）：
    // 源同时含全不透明段、全透明段、半透明段与 AA 像素，且宽度不是 8 的整数倍以覆盖尾部。
    constexpr int k_src_w = 37;
    constexpr int k_src_h = 8;
    Painter src;
    src.begin(k_src_w, k_src_h);
    for (int y = 0; y < k_src_h; ++y) {
        for (int x = 0; x < k_src_w; ++x) {
            std::uint8_t a = 255;
            switch (y) {
                case 0:
                    a = 255;  // 整行不透明
                    break;
                case 1:
                    a = 0;  // 整行透明
                    break;
                case 2:
                    a = (x % 2 == 0) ? 255 : 0;  // 逐像素不透明 / 透明交替
                    break;
                case 3:
                    a = 128;  // 整行半透明
                    break;
                case 4:
                    a = (x % 8 < 5) ? 255 : ((x % 8 < 7) ? 0 : 96);  // 段内混合，跨 8 像素组
                    break;
                case 5:
                    a = static_cast<std::uint8_t>((x * 17) % 256);  // AA 型连续 alpha
                    break;
                case 6:
                    a = static_cast<std::uint8_t>(x < 4 ? 0 : (x > 32 ? 255 : 200));  // 首尾边界
                    break;
                default:
                    a = static_cast<std::uint8_t>((x + y) % 3 == 0 ? 0 : ((x + y) % 3 == 1 ? 255 : 64));
                    break;
            }
            src.fill_rect(rect_at(static_cast<float>(x), static_cast<float>(y), 1.0F, 1.0F),
                          Color{static_cast<std::uint8_t>(x * 6), static_cast<std::uint8_t>(y * 31), 90, a});
        }
    }

    constexpr int k_dst_w = 54;
    constexpr int k_dst_h = 22;
    constexpr int k_dx = 7;
    constexpr int k_dy = 5;
    const Rect full = rect_at(0.0F, 0.0F, static_cast<float>(k_dst_w), static_cast<float>(k_dst_h));

    Painter subject;
    subject.begin(k_dst_w, k_dst_h);
    subject.fill_rect(full, Color::white());
    subject.composite(src, Matrix2D::from_translate(static_cast<float>(k_dx), static_cast<float>(k_dy)));

    Painter reference;
    reference.begin(k_dst_w, k_dst_h);
    reference.fill_rect(full, Color::white());
    for (int y = 0; y < k_dst_h; ++y) {
        for (int x = 0; x < k_dst_w; ++x) {
            const int sx = x - k_dx;
            const int sy = y - k_dy;
            if (sx >= 0 && sx < k_src_w && sy >= 0 && sy < k_src_h) {
                const Color c = src.get_pixel(sx, sy);
                if (c.a != 0) {
                    reference.blend_pixel(x, y, c);
                }
            }
        }
    }
    AURORA_TEST_CHECK_EQ(count_diff_pixels(subject, reference), 0);
}

AURORA_TEST_CASE(shadow_ring_matches_per_pixel_reference) {
    // 边缘环的批量混合（源色的线性光值预提升 + alpha 归一表）必须与逐像素 blend_pixel
    // 口径逐字节一致；内区仍由 fill_rect 覆盖。圆角裁剪与非 1 全局透明度走回退路径，
    // 一并比对。基准按同一几何（偏移后的矩形、扩展区、逐行羽化）逐像素复算。
    struct Scene {
        Rect shape{};
        float ox = 0.0F;
        float oy = 0.0F;
        float blur = 0.0F;
        float alpha = 1.0F;  // 全局透明度
        float rounded = 0.0F;  // > 0 时叠加圆角裁剪
        Color color;
        float scale = 1.0F;
    };
    const Scene scenes[] = {
        {.shape = rect_at(8.0F, 8.0F, 30.0F, 24.0F), .ox = 3.0F, .oy = 4.0F, .blur = 8.0F, .color = Color{0, 0, 0, 96}},
        {.shape = rect_at(9.5F, 7.25F, 28.0F, 22.0F),
         .ox = -2.0F,
         .oy = 3.5F,
         .blur = 6.0F,
         .color = Color{40, 80, 160, 160}},
        {.shape = rect_at(10.0F, 10.0F, 30.0F, 26.0F),
         .ox = 2.0F,
         .oy = 2.0F,
         .blur = 7.0F,
         .alpha = 0.5F,
         .color = Color{0, 0, 0, 120}},
        {.shape = rect_at(8.0F, 8.0F, 32.0F, 26.0F),
         .ox = 2.0F,
         .oy = 3.0F,
         .blur = 9.0F,
         .rounded = 10.0F,
         .color = Color{0, 0, 0, 110}},
        {.shape = rect_at(8.0F, 8.0F, 26.0F, 20.0F),
         .ox = 2.0F,
         .oy = 2.0F,
         .blur = 5.0F,
         .color = Color{10, 20, 30, 200},
         .scale = 1.5F},
    };
    const auto scaled_rect = [](const Rect &r, float s) -> Rect {
        return Rect{.origin = Point{.x = r.origin.x * s, .y = r.origin.y * s},
                    .size = Size{.width = r.size.width * s, .height = r.size.height * s}};
    };
    const auto reference_shadow = [&](Painter &p, const Scene &s) -> void {
        const Rect shadow_rect{.origin = Point{.x = s.shape.origin.x + s.ox, .y = s.shape.origin.y + s.oy},
                               .size = s.shape.size};
        p.fill_rect(shadow_rect, s.color);
        if (s.blur <= 0.0F) {
            return;
        }
        const Rect spr = scaled_rect(shadow_rect, s.scale);
        const float blur_px = s.blur * s.scale;
        const float inv_blur = 1.0F / (blur_px > 0.0F ? blur_px : 1.0F);
        const float spr_l = spr.origin.x;
        const float spr_r = spr.origin.x + spr.size.width;
        const float spr_t = spr.origin.y;
        const float spr_b = spr.origin.y + spr.size.height;
        const float blur2 = blur_px * blur_px;
        const int l_end = static_cast<int>(std::floor(spr_l)) + 1;
        const int r_begin = static_cast<int>(std::floor(spr_r)) + 1;
        const int sj0 = static_cast<int>(std::ceil(spr_t));
        const int sj1 = static_cast<int>(std::floor(spr_b));
        for (int y = 0; y < p.height(); ++y) {
            const auto fy = static_cast<float>(y);
            float dy = 0.0F;
            if (fy < spr_t) {
                dy = spr_t - fy;
            } else if (fy > spr_b) {
                dy = fy - spr_b;
            }
            if ((blur2 - (dy * dy)) <= 0.0F) {
                continue;
            }
            for (int x = 0; x < p.width(); ++x) {
                // 内区已由 fill_rect 覆盖，基准只复算环带（与实现的左右分带同域）。
                if (y >= sj0 && y <= sj1 && x >= l_end && x < r_begin) {
                    continue;
                }
                const auto fx = static_cast<float>(x);
                const float dx = std::max({spr_l - fx, fx - spr_r, 0.0F});
                const float dist = std::sqrt((dx * dx) + (dy * dy));
                float factor = 1.0F;
                if (dist > 0.0F) {
                    factor = std::max(0.0F, 1.0F - (dist * inv_blur));
                }
                if (factor <= 0.0F) {
                    continue;
                }
                Color c = s.color;
                c.a = static_cast<std::uint8_t>(static_cast<float>(s.color.a) * factor);
                if (c.a > 0) {
                    p.blend_pixel(x, y, c);
                }
            }
        }
    };

    for (const Scene &s : scenes) {
        const int logical = 64;
        Painter subject;
        Painter reference;
        for (Painter *canvas : {&subject, &reference}) {
            if (s.scale != 1.0F) {
                canvas->set_scale(s.scale);
            }
            canvas->begin(logical, logical);
            if (s.alpha != 1.0F) {
                canvas->set_alpha(s.alpha);
            }
            canvas->fill_rect(rect_at(0.0F, 0.0F, static_cast<float>(logical), static_cast<float>(logical)),
                              Color::white());
            if (s.rounded > 0.0F) {
                canvas->push_clip_rounded(s.shape, s.rounded);
            }
        }
        subject.draw_shadow(s.shape, s.ox, s.oy, s.blur, s.color);
        reference_shadow(reference, s);
        AURORA_TEST_REQUIRE_EQ(count_diff_pixels(subject, reference), 0);
    }
}

AURORA_TEST_CASE(blend_rect_is_alias_of_fill_rect) {
    const Rect area = rect_at(1.0F, 1.0F, 6.0F, 4.0F);
    const Color base{230, 220, 210, 255};
    const Color paint{40, 120, 220, 128};

    Painter via_fill;
    via_fill.begin(8, 6);
    via_fill.fill_rect(area, base);
    via_fill.fill_rect(area, paint);

    Painter via_blend;
    via_blend.begin(8, 6);
    via_blend.fill_rect(area, base);
    via_blend.blend_rect(area, paint);

    AURORA_TEST_CHECK_EQ(count_diff_pixels(via_fill, via_blend), 0);
}

AURORA_TEST_CASE(paint_timing_last_snapshot_tracks_committed_frame) {
    aurora::detail::paint_timing() = aurora::detail::PaintTiming{};
    aurora::detail::paint_timing().scene = 12.5;
    aurora::detail::commit_paint_frame(true);
    aurora::detail::paint_timing().scene = 3.0;

    AURORA_TEST_CHECK_EQ(aurora::detail::paint_timing_scene_last(), 12.5);
    AURORA_TEST_CHECK_EQ(aurora::detail::paint_timing_last().scene, 12.5);

    // idle 帧不覆盖上一绘制帧快照。
    aurora::detail::commit_paint_frame(false);
    AURORA_TEST_CHECK_EQ(aurora::detail::paint_timing_scene_last(), 12.5);
    aurora::detail::paint_timing().scene = 9.0;

    const std::string last_json = aurora::detail::paint_primitive_timing_last_json();
    AURORA_TEST_CHECK(last_json.find("\"scene\":12.5") != std::string::npos);
    const std::string window_json = aurora::detail::paint_primitive_timing_json(1.0);
    AURORA_TEST_CHECK(window_json.find("\"scene\":9") != std::string::npos);
    AURORA_TEST_CHECK_EQ(aurora::detail::paint_timing_scene_last(), 12.5);
    aurora::detail::paint_timing() = aurora::detail::PaintTiming{};
}

}  // namespace aurora::test_cases::utest_painter
