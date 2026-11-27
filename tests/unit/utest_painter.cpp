/// 测试类型: unit
/// 目标单元: include/aurora/render/painter.h
/// 测试说明: 覆盖 Painter 的画布分配与零基底、fill_rect 覆写与 alpha 混合、clear_rect 复位、draw_rect 描边、
/// 裁剪栈（矩形/圆角/边界查询）、`blend_region` / `mask_region` 的裁剪交集、global_alpha 乘入、
/// blend_pixel、draw_image 缩放、线性渐变方向、
/// draw_line 覆盖、shift_pixels 垂直搬移、to_image 导出与 get_pixel 越界兜底、draw_text_runs 与逐个
/// draw_text 的逐位一致及空批无操作、带 opts/aa_mode 的批量入口与逐个 draw_text(..., aa_mode, opts) 逐位一致、
/// 录制态 draw_text_runs 与逐个 draw_text 的命令条数及回放像素一致、
/// 圆角填充的行级全覆写快路径与逐像素 coverage 在胶囊/普通圆角（含非整数锚点）上逐位一致、
/// 不透明整帧基底的清零跳过（与零基底逐字节一致，及半透明底色 / 未铺满 / 尺寸变化 / scale 变化 /
/// 录制态五类必清零反例）、离屏合成（可分离仿射的最近邻落点、缩放 + 平移、180° 旋转的一般路径）

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "aurora/core/image.h"
#include "aurora/render/detail/frame_base.h"
#include "aurora/render/detail/gamma_lut.h"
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
    };
    const Rect canvas = rect_at(0.0F, 0.0F, 48.0F, 48.0F);
    for (const Scene &s : scenes) {
        Painter batched;
        batched.begin(48, 48);
        batched.set_alpha(1.0);
        batched.draw_radial_gradient(canvas, s.center, s.radius, s.colors, s.stops);

        Painter fallback;
        fallback.begin(48, 48);
        fallback.set_alpha(0.999999);
        fallback.draw_radial_gradient(canvas, s.center, s.radius, s.colors, s.stops);

        AURORA_TEST_REQUIRE_TRUE(buffers_equal(batched, fallback));
    }
}

AURORA_TEST_CASE(draw_line_covers_diagonal) {
    Painter p;
    p.begin(6, 6);
    p.draw_line(Point{.x = 0.0F, .y = 0.0F}, Point{.x = 5.0F, .y = 5.0F}, 1.0F, Color::red());
    AURORA_TEST_CHECK_GT(count_reddish(p), 0);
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
    const Font regular{.family = "sans-serif", .size_pt = 14.0F, .weight = 400};
    const Font bold{.family = "sans-serif", .size_pt = 14.0F, .weight = 700};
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
    const Font f{.family = "sans-serif", .size_pt = 14.0F, .weight = 400};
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
    const Font f{.family = "sans-serif", .size_pt = 14.0F, .weight = 400};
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
    const Font f{.family = "sans-serif", .size_pt = 14.0F, .weight = 400};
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
    const Font f{.family = "sans-serif", .size_pt = 14.0F, .weight = 400};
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
    const Font f{.family = "sans-serif", .size_pt = 16.0F, .weight = 400};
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
    const Font f{.family = "sans-serif", .size_pt = 14.0F, .weight = 400};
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

}  // namespace aurora::test_cases::utest_painter
