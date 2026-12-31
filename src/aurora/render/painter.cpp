#include "aurora/render/painter.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <utility>

#include "aurora/core/math.h"
#include "aurora/perf/counters.h"
#include "aurora/render/detail/effect_kernel.h"
#include "aurora/render/detail/frame_base.h"
#include "aurora/render/detail/gamma_lut.h"
#include "aurora/render/detail/glyph_blit.h"
#include "aurora/render/detail/paint_timing.h"
#include "aurora/render/detail/painter_simd.h"
#include "aurora/render/detail/painter_simd.inl"
#include "aurora/render/detail/scroll_shift.h"
#include "aurora/render/display_list.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/glyph_emit.h"

// 【性能豁免说明】本 TU 自下一行起按区间豁免 `*-pro-bounds-*`（像素缓冲按裸指针逐通道步进与
// 变址）、`*-narrowing-*`（float→uint8 装配须与 SIMD 路径逐位一致，golden 测试逐位比对）、
// `*-use-auto`（热点里显式写出类型是自文档，改 auto 反而丢信息），理由与 painter_simd.inl 头部
// 一致。逐像素越界由裁剪交集（shrink_to_clips 与 set_pixel 矩形裁剪逐字一致）在区域边界保证。
// 名单是「删掉本区间后 clang-tidy 实测报出的检查集」，不是随手写的大桶 —— 区间曾以跨行列表书写，
// 被 clang-tidy 22 解析成空列表而豁免一切，盲点与修法见 codespec/CODING_STANDARDS.md §5.2。
// NOLINTBEGIN(*-pro-bounds-*, *-narrowing-*, *-use-auto)

namespace aurora {
namespace {
// 把逻辑 dp 矩形按 device pixel ratio 放大为物理像素矩形（几何绘制用）。
auto scale_rect(const Rect &r, float s) -> Rect {
    return Rect{.origin = Point{.x = r.origin.x * s, .y = r.origin.y * s},
                .size = Size{.width = r.size.width * s, .height = r.size.height * s}};
}

// 像素边界取整：与 std::ceil / std::floor 对 float 逐位等价（|x| < 2^23 内精确）。
// 直接转 int 是向零截断，按差值补一即得；圆角填充每行每裁剪都要算一次边界，
// 而基线构建（SSE2，无 roundsd）下 std::ceil / std::floor 会落到 libm 调用。
auto ceil_to_int(float x) -> int {
    const int t = static_cast<int>(x);
    return (static_cast<float>(t) < x) ? t + 1 : t;
}

auto floor_to_int(float x) -> int {
    const int t = static_cast<int>(x);
    return (static_cast<float>(t) > x) ? t - 1 : t;
}
}  // namespace

// SIMD 双实现：标量参考与 SIMD 路径逐位一致。
// gamma LUT / 标量 golden 混合实现见 aurora/render/detail/gamma_lut.{h,cpp} 与 painter_simd.inl。
using aurora::detail::blend_linear_region;
using aurora::detail::blend_srgb_over;
using aurora::detail::blend_srgb_over_region;
using aurora::detail::blur_region;
using aurora::detail::g_gamma_tables;
using aurora::detail::gradient_linear_fill;
using aurora::detail::gradient_radial_fill;
using aurora::detail::image_bilinear_row;
using aurora::detail::ImageSample;
using aurora::detail::init_gamma_tables;
using aurora::detail::linear_to_srgb;

namespace {
// [性能排查] 各光栅热点耗时累加器（结构/计时器/访问器见 detail/paint_timing.h）。
// 性能排查累加器为跨函数共享的可变模块状态，设计为有意的命名空间级全局；见 paint_timing()/paint_timing_last()。
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
detail::PaintTiming g_pt;  // 当前帧累加器（aurora::g_pt）
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
detail::PaintTiming g_pt_last;  // 上一完成绘制帧快照

/// @brief 不透明整段写入的源模式像素数（16 像素 = 64 字节，编译为定长 SSE 存储）。
constexpr int AURORA_OPAQUE_PATTERN_PIXELS = 16;
/// @brief 不透明整段写入的源模式字节数。
constexpr int AURORA_OPAQUE_PATTERN_BYTES = AURORA_OPAQUE_PATTERN_PIXELS * 4;

/// @brief 透明目标（dst A=0）上的字形落墨：直 alpha 语义——写源色原值、覆盖度写 A。
/// @param p 目标像素首字节（RGBA8 直 alpha，4 字节一组）。
/// @param sr 字形源色 sRGB 红分量。
/// @param sg 字形源色 sRGB 绿分量。
/// @param sb 字形源色 sRGB 蓝分量。
/// @param fr 红通道合成覆盖度（0..1，已乘全局透明度与源 alpha）。
/// @param fg 绿通道合成覆盖度。
/// @param fb 蓝通道合成覆盖度。
/// @note 离屏透明缓冲（Scroll 内容滑动窗口等）经 composite_pixels 以 straight-over 贴底：
///       透明像素若按「不透明底混合 + 写 A=255」的旧口径落墨，字形边缘会与清零黑底相乘变暗、
///       且整像素落成不透明（表现为滚入视口的文字带断续黑描边）。直 alpha 写入后，合成期得到
///       `bg·(1-a) + c·a`（线性光），与不透明底上的字形混合同式。LCD 三通道覆盖度无法用单一
///       alpha 表达，取三通道均值（灰度等效）最小化合成误差。不透明目标（主画布 begin_frame
///       恒铺不透明底色）不走本路径，既有像素基线逐位不动。
inline auto blend_glyph_on_transparent(std::uint8_t *p, std::uint8_t sr, std::uint8_t sg, std::uint8_t sb, float fr,
                                       float fg, float fb) -> void {
    const float cov = (fr == fg && fg == fb) ? fr : ((fr + fg) + fb) / 3.0F;
    if (cov <= 0.0F) {
        return;  // 零覆盖：保持透明像素原样（落 A 会把清零黑底盖成不透明）
    }
    const int a8 = detail::round_half_up(255.0F * cov);
    if (a8 <= 0) {
        return;  // 覆盖度极小量化后仍为 0：整像素跳过（A==0 ⇔ RGB==0 不变量，不得写 RGB）
    }
    p[0] = sr;
    p[1] = sg;
    p[2] = sb;
    p[3] = static_cast<std::uint8_t>(a8);
}

/// @brief 半透明目标（0 < dst A < 255）上的直 alpha source-over 单像素落墨。
/// @param p 目标像素首字节（RGBA8 直 alpha，4 字节一组）。
/// @param sr 源色 sRGB 红分量。
/// @param sg 源色 sRGB 绿分量。
/// @param sb 源色 sRGB 蓝分量。
/// @param fr 红通道有效覆盖度（[0,1]，已乘全局透明度与源 alpha）。
/// @param fg 绿通道有效覆盖度。
/// @param fb 蓝通道有效覆盖度。
/// @note 离屏缓冲可能已有半透明内容（先落过半透明填充或前批字形），此时按直 alpha 语义做
///       straight-over：`A_out = cov + da·(1−cov)`、`RGB_out = (src·cov + dst·da·(1−cov)) / A_out`
///       （线性光）。缓冲再经 composite_pixels 以 straight-over 贴底时，与「先贴第一层再贴第二层」
///       的分层合成同式同值——旧口径按不透明底混合并写 A=255，会把既有半透明层拍成不透明并引入
///       黑底误差。A 取三通道覆盖度均值（与 blend_glyph_on_transparent 同一口径；RGB 分子仍按各
///       通道覆盖度计，底层贡献逐通道精确，仅背景权重用均值近似）。零覆盖不改既有像素（含 A）。
///       不透明目标（dst A==255）不走本函数，既有混合基线逐位不动。
inline auto blend_straight_over_pixel(std::uint8_t *p, std::uint8_t sr, std::uint8_t sg, std::uint8_t sb, float fr,
                                      float fg, float fb) -> void {
    const float cov = (fr == fg && fg == fb) ? fr : ((fr + fg) + fb) / 3.0F;
    if (cov <= 0.0F) {
        return;
    }
    const float da = static_cast<float>(p[3]) / 255.0F;
    const float dst_w = da * (1.0F - cov);  // 既有层的保留权重 da·(1−cov)
    const float oa = cov + dst_w;
    if (detail::round_half_up(255.0F * oa) <= 0) {
        return;  // 合成不透明度量化后仍为 0：整像素跳过（A==0 ⇔ RGB==0 不变量）
    }
    p[0] = linear_to_srgb(((detail::srgb_to_linear(sr) * fr) + (detail::srgb_to_linear(p[0]) * dst_w)) / oa);
    p[1] = linear_to_srgb(((detail::srgb_to_linear(sg) * fg) + (detail::srgb_to_linear(p[1]) * dst_w)) / oa);
    p[2] = linear_to_srgb(((detail::srgb_to_linear(sb) * fb) + (detail::srgb_to_linear(p[2]) * dst_w)) / oa);
    p[3] = static_cast<std::uint8_t>(detail::round_half_up(255.0F * oa));
}

/// @brief 直 alpha 整段覆写（透明底段落墨）：与 fill_opaque_span 同构的 16 像素模式复制。
/// @param row 目标段首像素（count 个连续像素，每像素 4 字节）。
/// @param count 段内像素数（> 0）。
/// @param sr 源色 sRGB 红分量。
/// @param sg 源色 sRGB 绿分量。
/// @param sb 源色 sRGB 蓝分量。
/// @param a8 量化后的 8 位源 alpha（quantize_global_alpha 唯一口径；调用方保证 > 0）。
auto fill_straight_span(std::uint8_t *row, int count, std::uint8_t sr, std::uint8_t sg, std::uint8_t sb,
                        std::uint8_t a8) -> void {
    std::uint8_t pattern[AURORA_OPAQUE_PATTERN_BYTES];
    for (int i = 0; i < AURORA_OPAQUE_PATTERN_PIXELS; ++i) {
        std::uint8_t *p = pattern + (static_cast<std::size_t>(i) * 4U);
        p[0] = sr;
        p[1] = sg;
        p[2] = sb;
        p[3] = a8;
    }
    int written = 0;
    for (; written + AURORA_OPAQUE_PATTERN_PIXELS <= count; written += AURORA_OPAQUE_PATTERN_PIXELS) {
        std::memcpy(row + (static_cast<std::size_t>(written) * 4U), pattern, AURORA_OPAQUE_PATTERN_BYTES);
    }
    std::memcpy(row + (static_cast<std::size_t>(written) * 4U), pattern,
                static_cast<std::size_t>(count - written) * 4U);
}

/// @brief 半透明源整段填充按目标 alpha 分档：255 段沿用调用点既有批量混合内核（位级不变），
///        0 段直 alpha 覆写落墨，过渡段（0 < A < 255）逐像素 straight-over。
/// @param row 目标行区间首像素（n 个连续像素，每像素 4 字节）。
/// @param sr 源色 sRGB 红分量。
/// @param sg 源色 sRGB 绿分量。
/// @param sb 源色 sRGB 蓝分量。
/// @param fa 源有效 alpha（[0,1]，与 255 段既有混合权重同一浮点值；调用方保证量化后 a8 > 0）。
/// @param a8 量化后的 8 位源 alpha（quantize_global_alpha 唯一口径，透明底落墨写此值）。
/// @param n 段内像素数（> 0）。
/// @note KGamma 为 true 时 255 段走 blend_srgb_over_region（线性光，set_pixel / 圆角过渡带口径）；
///       false 时走 blend_linear_region（字节空间，fill_rect 快/慢路径全覆写分支既有内核）。
///       两内核对同一像素各自与不分档时逐位一致——分档只按「目标 alpha 是否满足既有混合的
///       不透明前提」分流，不透明目标（全 255 段）的输出逐位不变。
template <bool KGamma>
auto blend_span_by_dst_alpha(std::uint8_t *row, std::uint8_t sr, std::uint8_t sg, std::uint8_t sb, float fa,
                             std::uint8_t a8, int n) -> void {
    int i = 0;
    while (i < n) {
        const std::uint8_t da = row[(static_cast<std::size_t>(i) * 4U) + 3U];
        int j = i + 1;
        if (da == 255) {
            while (j < n && row[(static_cast<std::size_t>(j) * 4U) + 3U] == 255) {
                ++j;
            }
            if constexpr (KGamma) {
                blend_srgb_over_region(row + (static_cast<std::size_t>(i) * 4U), sr, sg, sb, fa, fa, fa, j - i);
            } else {
                blend_linear_region(row + (static_cast<std::size_t>(i) * 4U), sr, sg, sb, fa, 1.0F - fa, j - i);
            }
        } else if (da == 0) {
            while (j < n && row[(static_cast<std::size_t>(j) * 4U) + 3U] == 0) {
                ++j;
            }
            fill_straight_span(row + (static_cast<std::size_t>(i) * 4U), j - i, sr, sg, sb, a8);
        } else {
            while (j < n) {
                const std::uint8_t dj = row[(static_cast<std::size_t>(j) * 4U) + 3U];
                if (dj == 0 || dj == 255) {
                    break;
                }
                ++j;
            }
            for (int k = i; k < j; ++k) {
                blend_straight_over_pixel(row + (static_cast<std::size_t>(k) * 4U), sr, sg, sb, fa, fa, fa);
            }
        }
        i = j;
    }
}

// 覆盖率恒为 1 的行区间整段写入（draw_line / stroke_polyline / fill_sector / stroke_arc 的核心段
// 与圆角填充的全覆写区共用）：不透明直写；半透明按目标 alpha 分档——255 段沿用既有线性光混合
// （位级不变），0 段直 alpha 覆写，过渡段逐像素 straight-over，与羽化带 set_pixel 路径同口径，
// 同一笔画内核心段与边缘不再出现「压暗不透明 / 直色半透明」两种语义。row 指向该行区间首像素。
auto fill_opaque_span(std::uint8_t *row, int count, Color c) -> void {
    if (c.a == 255) {
        // 逐字节写是每像素 4 次存储；圆角填充的整行区间窄（数十到数百像素）且行行不同，
        // 拼不出跨行复用，于是每行都付满这份存储成本。改为先拼 16 像素（64 字节）的源模式，
        // 再按 64 字节整块复制（编译为定长 SSE 存储），尾部复制剩余像素。
        std::uint8_t pattern[AURORA_OPAQUE_PATTERN_BYTES];
        for (int i = 0; i < AURORA_OPAQUE_PATTERN_PIXELS; ++i) {
            std::uint8_t *p = pattern + (static_cast<std::size_t>(i) * 4U);
            p[0] = c.r;
            p[1] = c.g;
            p[2] = c.b;
            p[3] = 255;
        }
        int written = 0;
        for (; written + AURORA_OPAQUE_PATTERN_PIXELS <= count; written += AURORA_OPAQUE_PATTERN_PIXELS) {
            std::memcpy(row + (static_cast<std::size_t>(written) * 4U), pattern, AURORA_OPAQUE_PATTERN_BYTES);
        }
        std::memcpy(row + (static_cast<std::size_t>(written) * 4U), pattern,
                    static_cast<std::size_t>(count - written) * 4U);
        return;
    }
    if (c.a == 0) {
        return;  // 全透明源不落墨（旧口径恒等混合 + 写 A=255）
    }
    const float a = static_cast<float>(c.a) / 255.0F;
    blend_span_by_dst_alpha<true>(row, c.r, c.g, c.b, a, c.a, count);
}

// 覆盖率恒为 1 的横向区间整段写入：frame 为帧缓冲首像素，width 为缓冲宽（像素）。
auto fill_opaque_row(std::uint8_t *frame, int width, int y, int xa, int xb, Color c) -> void {
    if (xa >= xb) {
        return;
    }
    fill_opaque_span(
        frame + (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width)) + static_cast<std::size_t>(xa)) * 4U),
        xb - xa, c);
}

// 8 位 alpha → [0,1] 浮点查表：与逐像素 `v / 255.0F` 逐位相同（同一除法的常量折叠），
// 供 draw_image 缩放路径省掉每像素 4 次除法。
struct AlphaNormLut {
    std::array<float, 256> v{};

    constexpr AlphaNormLut() {
        for (std::size_t i = 0; i < v.size(); ++i) {
            v[i] = static_cast<float>(i) / 255.0F;
        }
    }
};

constexpr AlphaNormLut AURORA_ALPHA_NORM{};

/// @brief 缩放图像 SIMD 采样分块列数：把采样缓冲固定在栈上（每列 8 字节），整行按块连续处理。
constexpr int AURORA_IMAGE_ROW_CHUNK = 256;

/// @brief 扫描线与胶囊体（线段 ⊕ 半径 r 圆盘）交叠的 x 包络：lo/hi 为采样点相对线段起点的
/// x 闭区间（可能比真实交集略宽，多出的列仍由调用方既有平方判据复核），valid 为 false 表示该行无交。
struct CapsuleRowSpan {
    float lo;
    float hi;
    bool valid;
};

/// @brief 求扫描线与胶囊体交叠的 x 包络（线段坐标以 a 为原点、b − a 为方向）。
/// 胶囊体是「t 钳到 [0,1] 的到线段距离 ≤ r」的点集，为凸集，故与扫描线的交集是连续区间；
/// 这里按「斜带段（两个关于 wx 的线性不等式求交）+ 两个圆帽」三段求并再取 min/max。
/// 只用于收窄逐列求距离的范围：被排除的列在调用方必然 `dist² > r²`，输出逐位不变。
/// @param ay 线段起点 y（物理像素）。
/// @param dx 线段方向 x 分量。
/// @param dy 线段方向 y 分量。
/// @param len_sq 线段长度平方。
/// @param r 包络半径（羽化带外沿）。
/// @param py 扫描线中心的 y 坐标。
/// @return 该行的 x 包络；无交时 valid 为 false。
auto capsule_row_span(float ay, float dx, float dy, float len_sq, float r, float py) -> CapsuleRowSpan {
    constexpr float k_inf = std::numeric_limits<float>::infinity();
    const float wy = py - ay;
    float lo = k_inf;
    float hi = -k_inf;
    // 两个圆帽：|wx| ≤ h_a 与 |wx − dx| ≤ h_b；纵向偏移各自相对 a / b 取，无实根时该帽不贡献。
    const float disc_a = (r * r) - (wy * wy);
    if (disc_a >= 0.0F) {
        const float h = std::sqrt(disc_a);
        lo = std::min(lo, -h);
        hi = std::max(hi, h);
    }
    const float wy_b = wy - dy;
    const float disc_b = (r * r) - (wy_b * wy_b);
    if (disc_b >= 0.0F) {
        const float h = std::sqrt(disc_b);
        lo = std::min(lo, dx - h);
        hi = std::max(hi, dx + h);
    }
    // 斜带段：垂直距约束 |wx·dy − wy·dx| ≤ r·len 与投影约束 0 ≤ wx·dx + wy·dy ≤ len²。
    if (len_sq > 0.0F) {
        const float len = std::sqrt(len_sq);
        const float lim = r * len;
        float band_lo = -k_inf;
        float band_hi = k_inf;
        if (dy != 0.0F) {
            // |wx·dy − wy·dx| ≤ lim  ⇔  wx ∈ [(−lim + dx·wy) / dy, (lim + dx·wy) / dy]（端点按 dy 符号排序取
            // min/max）。
            const float v0 = ((-lim) + (dx * wy)) / dy;
            const float v1 = (lim + (dx * wy)) / dy;
            band_lo = std::max(band_lo, std::min(v0, v1));
            band_hi = std::min(band_hi, std::max(v0, v1));
        } else if (std::fabs(dx * wy) > lim) {
            band_lo = k_inf;  // 整行均不满足垂直距约束
            band_hi = -k_inf;
        }
        if (dx != 0.0F) {
            const float v0 = ((-wy) * dy) / dx;
            const float v1 = (len_sq - (wy * dy)) / dx;
            band_lo = std::max(band_lo, std::min(v0, v1));
            band_hi = std::min(band_hi, std::max(v0, v1));
        } else if ((wy * dy) < 0.0F || (wy * dy) > len_sq) {
            band_lo = k_inf;  // 整行均不满足投影约束
            band_hi = -k_inf;
        }
        if (band_lo <= band_hi) {
            lo = std::min(lo, band_lo);
            hi = std::max(hi, band_hi);
        }
    }
    if (lo > hi) {
        return CapsuleRowSpan{.lo = 0.0F, .hi = 0.0F, .valid = false};
    }
    return CapsuleRowSpan{.lo = lo, .hi = hi, .valid = true};
}
}  // namespace

auto detail::paint_timing() -> detail::PaintTiming & { return g_pt; }
auto detail::paint_timing_last() -> const detail::PaintTiming & { return g_pt_last; }

auto detail::commit_paint_frame(bool drew) -> void {
    // 仅绘制帧覆盖快照；idle 帧（未进 paint 域）保留上一绘制帧快照，避免清零成零值污染。
    if (drew) {
        g_pt_last = g_pt;
    }
    // 保留滚动缓冲重录/合成累积计数（不随帧清零，用于归因占比）。
    const std::uint64_t r0 = g_pt.scroll_r_whole;
    const std::uint64_t r1 = g_pt.scroll_r_band;
    const std::uint64_t r2 = g_pt.scroll_r_reanchor;
    const std::uint64_t r3 = g_pt.scroll_r_blit;
    g_pt = detail::PaintTiming{};  // 当前帧清零，下帧从零计
    g_pt.scroll_r_whole = r0;
    g_pt.scroll_r_band = r1;
    g_pt.scroll_r_reanchor = r2;
    g_pt.scroll_r_blit = r3;
}

// [性能排查] 构建 JSON：把给定 PaintTiming 按 divisor 折算为每帧均值（divisor=1 即原始值）。
// scene 是「整段 widget 绘制」超集，故 total 仅累加非 scene 原子类别，避免重复计数。
static auto paint_timing_to_json(const detail::PaintTiming &t, double divisor) -> std::string {
    const double d = divisor > 0.0 ? divisor : 1.0;
    const double total = t.fill + t.text + t.shadow + t.gradient + t.image + t.blur + t.border + t.line + t.composite +
                         t.clear + t.shift + t.region + t.other;
    // glue = scene 内「非栅格」胶水耗时（树遍历 / DL 回放调度 / 修饰遍历 / 命令分发等）。
    // 各栅格原语已被逐位计入 total，故 glue = scene - total 即未归类的残留；夹紧到 ≥0
    // （HUD composite 在 scene 计时域外但已计入 composite，可能略减 residue，不影响归因）。
    const double glue = t.scene > total ? (t.scene - total) : 0.0;
    const auto f = [d](double v) -> std::string { return std::to_string(v / d); };
    std::string s = "{";
    s += "\"fill\":" + f(t.fill);
    s += ",\"text\":" + f(t.text);
    s += ",\"shadow\":" + f(t.shadow);
    s += ",\"gradient\":" + f(t.gradient);
    s += ",\"image\":" + f(t.image);
    s += ",\"blur\":" + f(t.blur);
    s += ",\"border\":" + f(t.border);
    s += ",\"line\":" + f(t.line);
    s += ",\"composite\":" + f(t.composite);
    s += ",\"clear\":" + f(t.clear);
    s += ",\"shift\":" + f(t.shift);
    s += ",\"region\":" + f(t.region);
    s += ",\"scene\":" + f(t.scene);
    s += ",\"glue\":" + f(glue);
    s += ",\"other\":" + f(t.other);
    s += ",\"total\":" + f(total);
    s += ",\"paint_nodes\":" + std::to_string(t.paint_nodes);
    s += ",\"dl_replays\":" + std::to_string(t.dl_replays);
    s += ",\"dl_records\":" + std::to_string(t.dl_records);
    s += ",\"scroll_r_whole\":" + std::to_string(t.scroll_r_whole);
    s += ",\"scroll_r_band\":" + std::to_string(t.scroll_r_band);
    s += ",\"scroll_r_reanchor\":" + std::to_string(t.scroll_r_reanchor);
    s += ",\"scroll_r_blit\":" + std::to_string(t.scroll_r_blit);
    s += '}';
    return s;
}

// [性能排查] 整个累计窗口的逐原语耗时（按 per_frame_divisor 折算每帧均值），读取后清零。
// 仅供 DEBUG 排查，不用于生产。
auto detail::paint_primitive_timing_json(double per_frame_divisor) -> std::string {
    const std::string s = paint_timing_to_json(g_pt, per_frame_divisor);
    g_pt = detail::PaintTiming{};  // 读取后清零
    return s;
}

// [性能排查] 上一完成绘制帧的逐原语耗时（divisor=1，即该帧真实耗时），不重置。
// 用于每秒打印「代表性绘制帧」分解，避免 idle 帧零值污染与整秒/FPS 折算误差。
auto detail::paint_primitive_timing_last_json() -> std::string { return paint_timing_to_json(g_pt_last, 1.0); }

auto detail::paint_timing_scene_last() -> double { return g_pt_last.scene; }

// 给定扫描线 y，计算圆角矩形 SDF ≤ t 的 x 范围（半开区间 [x0, x1)）。
// 在此范围内 coverage 恒为 1.0（全覆写），可走快速路径跳过逐像素 sqrt。
// t = -0.5（anti_alias）或 0（硬边）对应 coverage == 1.0 的精确边界。
auto Painter::rounded_full_x_range(const ClipRegion &cr, int y, float t) -> std::pair<int, int> {
    const Rect &r = cr.rect;
    const float rad = std::min(cr.radius, std::min(r.size.width, r.size.height) * 0.5F);
    const float left = r.origin.x;
    const float right = r.right();
    const float top = r.origin.y;
    const float bottom = r.bottom();
    const float cx = (left + right) * 0.5F;
    const float cy = (top + bottom) * 0.5F;
    const float hw = (right - left) * 0.5F;
    const float hh = (bottom - top) * 0.5F;
    const float py = std::fabs(static_cast<float>(y) - cy) - hh + rad;
    const float rr = rad + t;  // 有效半径：AA 阈值把全覆写边界外扩 |t|
    if (py > rr) {
        return {0, 0};
    }
    float half_range = NAN;
    if (py <= 0.0F) {
        // 直边段：coverage==1 的精确边界是 |px| ≤ hw + t（t=-0.5 时收进半像素），
        // 用 hw 会把「覆盖率恰为 0.5」的边界列当成全覆写（整数锚点的圆角矩形左沿
        // 因此硬化一像素）。加 t 后与逐像素 SDF 逐位一致。
        half_range = hw + t;
    } else {
        const float disc = (rr * rr) - (py * py);
        if (disc < 0.0F) {
            return {0, 0};
        }
        half_range = hw - rad + std::sqrt(disc);
    }
    // 采样点是整数像素坐标：全覆写区为 |x−cx| ≤ half_range，故左界取 ceil
    // （首个落入区间的像素）、右界取 floor+1（末个落入者再加一，构成半开区间）。
    // 旧式右界用 ceil(cx+half_range)+1，当锚点非整数时会多含一个采样点——该点覆盖率
    // 恒小于 1，被误当全覆写会硬化边缘；此处按 floor 精确收口。
    int x0 = ceil_to_int(cx - half_range);
    int x1 = floor_to_int(cx + half_range) + 1;
    x0 = std::max(x0, ceil_to_int(left));
    x1 = std::min(x1, floor_to_int(right) + 1);
    return {x0, x1};
}

// 逐像素原语的迭代范围收缩：与裁剪栈各矩形求交（物理像素，取整与 fill_rect 快路径/
// coverage 的 contains 含右/下边界语义像素级等价）。coverage 对任何裁剪区（含圆角）
// 先做 rect.contains 硬门槛，裁剪矩形外的像素必然写不进去——收缩只剔除必被丢弃的
// 迭代，结果逐位不变；部分脏区重绘（push_clip 脏矩形）下避免全屏逐像素白扫
// （全屏圆角背景/渐变/阴影在拖选帧扫全窗，大窗口下数十 ms/帧）。
auto Painter::shrink_to_clips(int &x0, int &y0, int &x1, int &y1) const -> bool {
    for (const ClipRegion &cr : clip_stack_) {
        x0 = std::max(x0, static_cast<int>(std::ceil(cr.rect.origin.x)));
        y0 = std::max(y0, static_cast<int>(std::ceil(cr.rect.origin.y)));
        x1 = std::min(x1, static_cast<int>(std::floor(cr.rect.right())) + 1);
        y1 = std::min(y1, static_cast<int>(std::floor(cr.rect.bottom())) + 1);
    }
    return x0 < x1 && y0 < y1;
}

auto Painter::rebuild_clip_bounds() -> void {
    // 与 coverage 的 `rect.contains` 门槛像素级等价：左/上取 ceil、右/下取 floor（含边界），
    // 各层取交即可把「每像素遍历裁剪栈」降为一次整数比较。
    clip_x0_ = 0;
    clip_y0_ = 0;
    clip_x1_ = width_ - 1;
    clip_y1_ = height_ - 1;
    for (const ClipRegion &cr : clip_stack_) {
        clip_x0_ = std::max(clip_x0_, static_cast<int>(std::ceil(cr.rect.origin.x)));
        clip_y0_ = std::max(clip_y0_, static_cast<int>(std::ceil(cr.rect.origin.y)));
        clip_x1_ = std::min(clip_x1_, static_cast<int>(std::floor(cr.rect.right())));
        clip_y1_ = std::min(clip_y1_, static_cast<int>(std::floor(cr.rect.bottom())));
    }
}

auto Painter::begin(int width, int height) -> void { begin_with_base(width, height, false); }

auto Painter::begin_with_base(int width, int height, bool skip_clear) -> void {
    // 逻辑 dp 尺寸 → 物理像素缓冲（高 DPI 清晰、1:1 贴窗口）。
    const int new_width = std::max(1, static_cast<int>(std::lround(width * scale_)));
    const int new_height = std::max(1, static_cast<int>(std::lround(height * scale_)));
    const std::size_t bytes = static_cast<size_t>(new_width) * static_cast<size_t>(new_height) * 4U;
    // 跳过清零的充分条件：缓冲尺寸与 scale 均未变（旧像素就是上帧同尺寸同 scale 的画面）、
    // 且容量吻合。调用方须保证紧接着以不透明底色铺满整块缓冲，否则会看到上帧残留。
    // 尺寸变化 / 首次分配（begin_scale_ == 0）/ set_scale 之后的首帧一律回到全零基底。
    const bool reusable =
        skip_clear && new_width == width_ && new_height == height_ && begin_scale_ == scale_ && pixels_.size() == bytes;
    width_ = new_width;
    height_ = new_height;
    begin_scale_ = scale_;
    if (!reusable) {
        pixels_.assign(bytes, 0);
    }
    // 新帧裁剪栈归零兜底：push/pop 由调用方配对，但若某处失衡（历史上曾因
    // push_clip_rounded 双压泄漏造成整窗白屏），不得跨帧扩散。
    clip_stack_.clear();
    has_rounded_clip_ = false;
    rebuild_clip_bounds();  // 裁剪交集缓存回到画布范围
    // gamma 表在帧起点统一就绪：逐像素原语（set_pixel / blend_subpixel）不再各自
    // 查 ready 标志，省掉每像素一次 acquire 语义的原子读 + 分支。
    init_gamma_tables();
}

namespace detail {
auto FrameBaseAccess::begin(Painter &painter, int width, int height, bool skip_clear) -> void {
    painter.begin_with_base(width, height, skip_clear);
}
}  // namespace detail

auto Painter::width() const -> int { return width_; }

auto Painter::height() const -> int { return height_; }

auto Painter::data() const -> const std::uint8_t * { return pixels_.data(); }

auto Painter::fill_rect(const Rect &r, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::FillRect;
        cmd.bounds = r;
        cmd.color = c;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    const Rect pr = scale_rect(r, scale_);
    int x0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.x)));
    int y0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.y)));
    int x1 = static_cast<int>(std::ceil(std::min(static_cast<float>(width_), pr.origin.x + pr.size.width)));
    int y1 = static_cast<int>(std::ceil(std::min(static_cast<float>(height_), pr.origin.y + pr.size.height)));
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(fill_rects, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    detail::PaintTimer guard{&g_pt.fill};
    // 快速路径命中即绘制并返回；否则 x0..y1 保持未裁剪交集，交由慢路径处理。
    if (fill_rect_fast_path(x0, y0, x1, y1, c)) {
        return;
    }
    fill_rect_slow_path(x0, y0, x1, y1, c);
}

auto Painter::fill_rect_fast_path(int &x0, int &y0, int &x1, int &y1, Color c) -> bool {
    // 行级快速路径：全局透明度为 1 且裁剪栈全为非圆角矩形时，把裁剪收缩进边界后
    // 整行写入，避免逐像素的裁剪栈遍历与浮点混合——全屏背景/容器底色/选区高亮
    // 都走此路径；最大化窗口（如 2560×1440 物理）下逐像素路径单次全屏填充 >10ms，
    // 每帧两次全屏填充（清屏 + 容器背景）即是拖选时选区高亮卡顿的主因。
    bool rect_clips_only = (global_alpha_ == 1.0);
    if (rect_clips_only) {
        for (const ClipRegion &cr : clip_stack_) {
            if (cr.rounded && cr.radius > 0.0F) {
                rect_clips_only = false;
                break;
            }
        }
    }
    if (!rect_clips_only) {
        return false;
    }

    // 与 coverage 的 contains 语义像素级等价：保留 x ∈ [ceil(origin.x), floor(right())]
    // （contains 含右/下边界），故上界为 floor(...)+1（半开）。
    for (const ClipRegion &cr : clip_stack_) {
        x0 = std::max(x0, static_cast<int>(std::ceil(cr.rect.origin.x)));
        y0 = std::max(y0, static_cast<int>(std::ceil(cr.rect.origin.y)));
        x1 = std::min(x1, static_cast<int>(std::floor(cr.rect.right())) + 1);
        y1 = std::min(y1, static_cast<int>(std::floor(cr.rect.bottom())) + 1);
    }
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, width_);
    y1 = std::min(y1, height_);
    if (x0 >= x1 || y0 >= y1) {
        return true;
    }
    const std::size_t row_bytes = static_cast<std::size_t>(x1 - x0) * 4U;
    std::uint8_t *first =
        pixels_.data() +
        (((static_cast<std::size_t>(y0) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) * 4U);
    if (c.a == 255) {
        // 不透明覆写：构造首行后其余行整行 memcpy（与 set_pixel 在 a=255 时结果一致）。
        for (int x = 0; x < x1 - x0; ++x) {
            first[(static_cast<std::size_t>(x) * 4U) + 0U] = c.r;
            first[(static_cast<std::size_t>(x) * 4U) + 1U] = c.g;
            first[(static_cast<std::size_t>(x) * 4U) + 2U] = c.b;
            first[(static_cast<std::size_t>(x) * 4U) + 3U] = 255;
        }
        for (int y = y0 + 1; y < y1; ++y) {
            std::memcpy(pixels_.data() + (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) +
                                           static_cast<std::size_t>(x0)) *
                                          4U),
                        first, row_bytes);
        }
    } else {
        // 半透明：按目标 alpha 分档整行落墨——255 段沿用 blend_linear_region 既有内核（位级不变），
        // 0 段直 alpha 覆写，过渡段逐像素 straight-over；仍省去逐像素的越界/裁剪/全局透明度开销。
        // 注意：rect_clips_only 前提下全局透明度恒为 1，a8 与 set_pixel 的 quantize_global_alpha
        // 唯一口径一致（恒等）；a==0 时整片不落墨（旧口径近恒等混合 + 写 A=255）。
        if (c.a == 0) {
            return true;
        }
        const float a = (static_cast<float>(c.a) * static_cast<float>(global_alpha_)) / 255.0F;
        const std::uint8_t a8 = detail::quantize_global_alpha(c.a, global_alpha_);
        const int count = x1 - x0;
        for (int y = y0; y < y1; ++y) {
            std::uint8_t *row =
                pixels_.data() +
                (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) *
                 4U);
            blend_span_by_dst_alpha<false>(row, c.r, c.g, c.b, a, a8, count);
        }
    }
    return true;
}

auto Painter::fill_rect_slow_path(int x0, int y0, int x1, int y1, Color c) -> void {
    init_gamma_tables();
    // 慢路径：圆角裁剪（SDF 覆盖度）/ 全局透明度 <1 时逐像素处理；
    // 迭代范围仍收缩进裁剪交集（裁剪外像素 coverage 恒为 0，扫到也是白扫）。
    // 行级优化：每行计算圆角全覆写 x 范围（rounded_full_x_range），范围内直接
    // source-over 混合（与 set_pixel coverage=1 时位级一致），仅圆弧过渡行走
    // 逐像素 coverage（含 sqrt）。大窗口 Button 场景下 >95% 像素走快速路径。
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    // 与快速路径一致：圆角裁剪交集可能越过缓冲边界（如卡片贴边时 clip 右沿 == 宽），
    // 必须夹回缓冲，否则下方逐像素内联快写会越界写（0xC0000005）。
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, width_);
    y1 = std::min(y1, height_);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    // 预计算各圆角裁剪的 coverage=1 阈值：anti_alias 时 SDF≤-0.5 → cov=1，
    // 硬边时 SDF≤0 → cov=1。
    // 圆角裁剪的 y 无关几何：逐行求区间时只有 py 随 y 变，其余常量在进入行循环前算一次。
    struct RoundedGeom {
        float cx;
        float cy;
        float hw;
        float hh;
        float rad;
        int clamp_x0;
        int clamp_x1;
    };
    struct RoundedInfo {
        float threshold;
        RoundedGeom geom;
        // 直边段（SDF 的 py ≤ 0）行窗口：窗口内全覆写区间与 y 无关，预计算一次复用，
        // 省掉每行两次解析求根（小圆角矩形几乎全部行都落在窗口内）。
        int straight_y0;
        int straight_y1;
        std::pair<int, int> straight_full;
        std::pair<int, int> straight_aa;
    };
    // 单行单阈值的 x 区间：算式与 Painter::rounded_full_x_range 逐位同式同序，几何取自预计算值。
    const auto row_range = [](const RoundedGeom &g, int y, float t) -> std::pair<int, int> {
        const float py = std::fabs(static_cast<float>(y) - g.cy) - g.hh + g.rad;
        const float rr = g.rad + t;  // 有效半径：AA 阈值把全覆写边界外扩 |t|
        if (py > rr) {
            return {0, 0};
        }
        float half_range = NAN;
        if (py <= 0.0F) {
            half_range = g.hw + t;
        } else {
            const float disc = (rr * rr) - (py * py);
            if (disc < 0.0F) {
                return {0, 0};
            }
            half_range = g.hw - g.rad + std::sqrt(disc);
        }
        int x0 = ceil_to_int(g.cx - half_range);
        int x1 = floor_to_int(g.cx + half_range) + 1;
        x0 = std::max(x0, g.clamp_x0);
        x1 = std::min(x1, g.clamp_x1);
        return {x0, x1};
    };
    // 常规裁剪栈（≤8 层圆角）完全走栈上定长缓冲，省掉每次填充的一次 new/delete；
    // 仅在异常深的裁剪栈下才回落 vector，行为与原来一致。
    constexpr int rounded_stack_cap = 8;
    std::array<RoundedInfo, static_cast<std::size_t>(rounded_stack_cap)> rounded_buf{};
    std::vector<RoundedInfo> rounded_heap;
    int rounded_n = 0;
    const ClipRegion *rounded_clip = nullptr;  // 唯一带半径的圆角裁剪（rounded_count == 1 时有效）
    for (const ClipRegion &cr : clip_stack_) {
        if (cr.rounded && cr.radius > 0.0F) {
            if (rounded_clip == nullptr) {
                rounded_clip = &cr;
            }
            const Rect &rr = cr.rect;
            const float left = rr.origin.x;
            const float right = rr.right();
            const float top = rr.origin.y;
            const float bottom = rr.bottom();
            const RoundedGeom geom{.cx = (left + right) * 0.5F,
                                   .cy = (top + bottom) * 0.5F,
                                   .hw = (right - left) * 0.5F,
                                   .hh = (bottom - top) * 0.5F,
                                   .rad = std::min(cr.radius, std::min(rr.size.width, rr.size.height) * 0.5F),
                                   .clamp_x0 = ceil_to_int(left),
                                   .clamp_x1 = floor_to_int(right) + 1};
            const RoundedInfo info{.threshold = cr.anti_alias ? -0.5F : 0.0F,
                                   .geom = geom,
                                   .straight_y0 = 0,
                                   .straight_y1 = -1,
                                   .straight_full = {0, 0},
                                   .straight_aa = {0, 0}};
            // 直边段窗口保守收缩两行：窗口内 py 严格 ≤ 0（区间与 y 无关），边界行仍逐行走公式。
            RoundedInfo built = info;
            const int y_lo = ceil_to_int(geom.cy - (geom.hh - geom.rad)) + 2;
            const int y_hi = floor_to_int(geom.cy + (geom.hh - geom.rad)) - 2;
            if (y_lo <= y_hi) {
                const int yc = std::clamp(static_cast<int>(geom.cy), y_lo, y_hi);
                built.straight_y0 = y_lo;
                built.straight_y1 = y_hi;
                built.straight_full = row_range(geom, yc, built.threshold);
                built.straight_aa = row_range(geom, yc, 0.5F);
            }
            if (rounded_n < rounded_stack_cap) {
                rounded_buf[static_cast<std::size_t>(rounded_n)] = built;
            } else {
                if (rounded_heap.empty()) {
                    rounded_heap.assign(rounded_buf.begin(), rounded_buf.end());
                }
                rounded_heap.push_back(built);
            }
            ++rounded_n;
        }
    }
    const RoundedInfo *rounded_infos = rounded_heap.empty() ? rounded_buf.data() : rounded_heap.data();
    const int rounded_count = rounded_heap.empty() ? rounded_n : static_cast<int>(rounded_heap.size());
    // 慢路径逐像素 source-over 仍须乘以全局透明度 global_alpha_（与 set_pixel 一致），
    // 否则 set_alpha(<1) 淡入淡出对矩形填充无效（转场/全局淡变）。
    const float fa = (static_cast<float>(c.a) * static_cast<float>(global_alpha_)) / 255.0F;
    // 量化 alpha 唯一口径（与 set_pixel 一致）：透明底段落墨写此值；量化为 0 即整片不落墨
    // （旧口径近恒等混合 + 写 A=255；主画布 A 恒为 255，逐位不变）。
    const std::uint8_t fill_a8 = detail::quantize_global_alpha(c.a, global_alpha_);
    if (fill_a8 == 0) {
        return;
    }
    // 行内全覆写的跨行复用：圆角矩形绝大多数行的全覆写区间相同，且区间内像素与源色逐字节相同，
    // 故与快速路径同法——先写一行，后续同起点同长度的行直接整段 memcpy（省掉逐像素字节写）。
    // 过渡带只改各自行的两端，区间内不被动到，故任一已写行都可作为复制源。
    std::uint8_t *opaque_row_src = nullptr;
    int opaque_row_count = 0;
    // 唯一圆角裁剪（chip / 卡片背景的最常见形态）的过渡带像素：覆盖度乘积只有一项，
    // 全局透明度量化与像素下标都可与 set_pixel 分离——量化结果提到循环外，按下标直写，
    // 省掉 set_pixel 的判界、裁剪栈遍历与圆角分支。取整、gamma 混合与 A 通道写法与
    // set_pixel 的圆角裁剪分支逐字相同。其余裁剪层都是矩形裁剪，而 x0..y1 已被
    // shrink_to_clips 收缩进它们的包围矩形（含边界），故其 coverage 恒为 1、无需再查。
    const bool single_rounded_clip = rounded_count == 1;
    const ClipRegion *band_cr = single_rounded_clip ? rounded_clip : nullptr;
    const std::uint8_t band_base_a = single_rounded_clip ? detail::quantize_global_alpha(c.a, global_alpha_) : 0;
    // 覆盖度 → 生效 alpha：逐像素与外层循环的常覆盖度整段混合共用同一量化式，保证两条路径
    // 对同一点给出逐位相同的 a8（set_pixel 的圆角分支也是这一式，只是多乘了一层 cov）。
    const auto band_alpha8 = [&](float cov) -> std::uint8_t {
        return static_cast<std::uint8_t>(
            std::max(0.0, std::min(255.0, static_cast<double>(band_base_a) * static_cast<double>(cov))));
    };
    // 圆弧过渡带每像素的混合：源色三通道的线性光值与 `1 − a` 都是循环不变量，但写入 `pixels_`
    // 与 `g_gamma_tables` 在编译器眼里可能别名，逐像素重算会反复回读三张表。这里一次算好源色
    // 线性值，逐像素只算 `1 − a` 与目标通道查表——与 blend_srgb_over 同式同序，逐位不变。
    const float band_lin_r = detail::srgb_to_linear(c.r);
    const float band_lin_g = detail::srgb_to_linear(c.g);
    const float band_lin_b = detail::srgb_to_linear(c.b);
    const auto put_band_pixel = [&](int x, int y) {
        if (band_cr == nullptr) {
            set_pixel(x, y, c);
            return;
        }
        const float cov = band_cr->coverage(static_cast<float>(x), static_cast<float>(y));
        if (cov <= 0.0F) {
            return;
        }
        const std::uint8_t a8 = band_alpha8(cov);
        if (a8 == 0) {
            return;  // 覆盖度极小量化为 0：整像素跳过（A==0 ⇔ RGB==0 不变量，不得写 RGB）
        }
        const float a = static_cast<float>(a8) / 255.0F;
        const float inv = 1.0F - a;
        std::uint8_t *px =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)) * 4U);
        if (px[3] == 0) {
            // 透明目标：直 alpha 落墨（源色原值 + 量化 alpha），同 set_pixel 口径。
            px[0] = c.r;
            px[1] = c.g;
            px[2] = c.b;
            px[3] = a8;
            return;
        }
        if (px[3] != 255) {
            // 半透明目标：直 alpha straight-over（既有半透明层不被拍成不透明）。
            blend_straight_over_pixel(px, c.r, c.g, c.b, a, a, a);
            return;
        }
        px[0] = detail::linear_to_srgb((band_lin_r * a) + (detail::srgb_to_linear(px[0]) * inv));
        px[1] = detail::linear_to_srgb((band_lin_g * a) + (detail::srgb_to_linear(px[1]) * inv));
        px[2] = detail::linear_to_srgb((band_lin_b * a) + (detail::srgb_to_linear(px[2]) * inv));
        px[3] = 255;
    };
    for (int y = y0; y < y1; ++y) {
        // 全覆写 x 范围 = 所有圆角裁剪各行全覆写范围的交集；AA 支持区间（coverage > 0 的列，
        // 外扩 1 像素兜住解析界与逐像素 SDF 的最后一位取整差）在同一次遍历里求——两者共用
        // 预计算的 y 无关几何与同一 py。区间外任一裁剪 coverage 已为 0、乘积必为 0，
        // set_pixel 也必然早退不写任何字节，故只扫支持区间逐位不变。大半径圆角（胶囊按钮 /
        // 大卡片）每行有上百列落在区间外，全被扫空，这是圆角背景的主要耗时。**支持区间不得
        // 改由全覆写界外扩推得**：SDF 只是对 x 1-Lipschitz，圆弧顶部 1 个阈值单位对应最多
        // √(2r) 列（r=24 时 7 列），固定外扩会漏掉部分覆盖像素。
        int safe_x0 = x0;
        int safe_x1 = x1;
        int aa_x0 = x0;
        int aa_x1 = x1;
        for (int ci = 0; ci < rounded_count; ++ci) {
            const RoundedInfo &ri = rounded_infos[ci];
            const bool straight = y >= ri.straight_y0 && y <= ri.straight_y1;
            const auto [fx0, fx1] = straight ? ri.straight_full : row_range(ri.geom, y, ri.threshold);
            safe_x0 = std::max(safe_x0, fx0);
            safe_x1 = std::min(safe_x1, fx1);
            const auto [bx0, bx1] = straight ? ri.straight_aa : row_range(ri.geom, y, 0.5F);
            aa_x0 = std::max(aa_x0, bx0 - 1);
            aa_x1 = std::min(aa_x1, bx1 + 1);
        }
        // 半开区间 [safe_x0, safe_x1) 为空即本行没有 coverage == 1 的列（圆弧顶 / 底行的长弦）。
        if (safe_x0 >= safe_x1) {
            // 退化行（圆弧顶 / 底行的长弦）：本行没有任何 coverage == 1 的列，整条 AA 支持区间若
            // 逐像素求 coverage（含 sqrt），宽度越大越贵——宽胶囊 / 整行条带的整帧开销几乎全在这里。
            // 唯一圆角裁剪下弦中段 |x − cx| ≤ hw − rad 内 qx ≤ 0，SDF 只剩 qy 一项、与 x 无关，
            // coverage 是常量：整段按同一 a8 批量混合，仅两端圆弧逐像素。两端各收 2 列使 qx 严格
            // 为负，吸收「hw − rad」与坐标相减的浮点舍入。
            const int sx0 = std::max(x0, aa_x0);
            const int sx1 = std::min(x1, aa_x1);
            int bx0 = 0;
            int bx1 = 0;
            float band_cov = 0.0F;
            if (band_cr != nullptr && sx0 < sx1) {
                const RoundedGeom &g = rounded_infos[0].geom;
                const float inner = g.hw - g.rad;
                bx0 = std::max(sx0, ceil_to_int(g.cx - inner) + 2);
                bx1 = std::min(sx1, floor_to_int(g.cx + inner) - 1);
                if (bx0 < bx1) {
                    band_cov = band_cr->coverage(static_cast<float>(bx0), static_cast<float>(y));
                }
            }
            // 覆盖度为 0、弦中段为空（细长条）或量化 alpha 为 0：原逐像素路径会逐点早退，
            // 行为与耗时都保持原样（put_band_pixel 对量化为 0 的像素整点跳过）。
            if (bx0 >= bx1 || band_cov <= 0.0F || band_alpha8(band_cov) == 0) {
                for (int x = sx0; x < sx1; ++x) {
                    put_band_pixel(x, y);
                }
                continue;
            }
            for (int x = sx0; x < bx0; ++x) {
                put_band_pixel(x, y);
            }
            std::uint8_t *band_row =
                pixels_.data() +
                (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(bx0)) *
                 4U);
            const std::uint8_t band_a8 = band_alpha8(band_cov);
            blend_span_by_dst_alpha<true>(band_row, c.r, c.g, c.b, static_cast<float>(band_a8) / 255.0F, band_a8,
                                          bx1 - bx0);
            for (int x = bx1; x < sx1; ++x) {
                put_band_pixel(x, y);
            }
            continue;
        }
        // 左过渡区（圆弧）：只扫 [x0, safe_x0) 与支持区间的交集
        for (int x = std::max(x0, aa_x0); x < std::min(safe_x0, aa_x1); ++x) {
            put_band_pixel(x, y);
        }
        // 行内快速路径：coverage 恒为 1。
        // 不透明源（fa == 1、finv == 0）下 blend_linear_region 每像素做的是
        // linear_to_srgb(srgb_to_linear(src) × 1 + dst × 0)，即一次无意义的伽马往返；
        // 该往返对 8 位分量穷举恒等，故与 set_pixel 的 a == 255 分支同为覆写，直接整段写入即可
        // （全屏圆角卡片背景的主要耗时就在这里）。
        if (safe_x0 < safe_x1) {
            if (fa == 1.0F) {
                const int count = safe_x1 - safe_x0;
                std::uint8_t *row =
                    pixels_.data() + (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) +
                                       static_cast<std::size_t>(safe_x0)) *
                                      4U);
                if (opaque_row_src != nullptr && count == opaque_row_count) {
                    std::memcpy(row, opaque_row_src, static_cast<std::size_t>(count) * 4U);
                } else {
                    fill_opaque_span(row, count, c);
                }
                opaque_row_src = row;
                opaque_row_count = count;
            } else {
                std::uint8_t *row =
                    pixels_.data() + (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) +
                                       static_cast<std::size_t>(safe_x0)) *
                                      4U);
                const int count = safe_x1 - safe_x0;
                // 半透明：按目标 alpha 分档；255 段沿用 blend_linear_region（字节空间既有内核）。
                blend_span_by_dst_alpha<false>(row, c.r, c.g, c.b, fa, fill_a8, count);
            }
        }
        // 右过渡区（圆弧）：只扫 [safe_x1, x1) 与支持区间的交集
        for (int x = std::max(safe_x1, aa_x0); x < std::min(x1, aa_x1); ++x) {
            put_band_pixel(x, y);
        }
    }
}

auto Painter::draw_rect(const Rect &r, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::DrawRect;
        cmd.bounds = r;
        cmd.color = c;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    const float x0 = r.origin.x;
    const float y0 = r.origin.y;
    const float w = r.size.width;
    const float h = r.size.height;
    fill_rect(Rect{.origin = Point{.x = x0, .y = y0}, .size = Size{.width = w, .height = 1.0F}}, c);
    fill_rect(
        Rect{.origin = Point{.x = x0, .y = y0 + std::max(0.0F, h - 1.0F)}, .size = Size{.width = w, .height = 1.0F}},
        c);
    fill_rect(Rect{.origin = Point{.x = x0, .y = y0}, .size = Size{.width = 1.0F, .height = h}}, c);
    fill_rect(
        Rect{.origin = Point{.x = x0 + std::max(0.0F, w - 1.0F), .y = y0}, .size = Size{.width = 1.0F, .height = h}},
        c);
}

auto Painter::draw_line(Point a, Point b, float width, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::DrawLine;
        cmd.pt0 = a;
        cmd.pt1 = b;
        cmd.f0 = width;
        cmd.color = c;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (width <= 0.0F || c.a == 0) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    detail::PaintTimer guard{&g_pt.line};
    // 逻辑 dp → 物理像素；半宽 + 1px 羽化带决定包围盒。
    const float ax = a.x * scale_;
    const float ay = a.y * scale_;
    const float bx = b.x * scale_;
    const float by = b.y * scale_;
    const float hw = width * scale_ * 0.5F;
    const float pad = hw + 1.0F;
    int x0 = static_cast<int>(std::floor(std::min(ax, bx) - pad));
    int y0 = static_cast<int>(std::floor(std::min(ay, by) - pad));
    int x1 = static_cast<int>(std::ceil(std::max(ax, bx) + pad)) + 1;
    int y1 = static_cast<int>(std::ceil(std::max(ay, by) + pad)) + 1;
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, width_);
    y1 = std::min(y1, height_);
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    const float dx = bx - ax;
    const float dy = by - ay;
    const float len_sq = (dx * dx) + (dy * dy);
    // 内部覆写带：dist ≤ 半宽 − 0.5 时 cov 恒为 1，可整段写入。判据留 1% 余量并以平方比较，
    // 既避免逐像素 sqrt 又不触碰羽化带；圆角裁剪或全局透明度 ≠ 1 时仍逐像素走 set_pixel。
    const float r_core = hw - 0.5F;
    const bool batch_ok = !has_rounded_clip_ && global_alpha_ == 1.0 && r_core >= 0.05F;
    const float r_core_sq = batch_ok ? (r_core * 0.99F) * (r_core * 0.99F) : -1.0F;
    // 羽化带外沿的平方上界：dist > hw+0.5 时 cov 必为 0。先以平方比较剔除这些像素，
    // 仅真正跨界的像素才求 sqrt；平方判据用 (hw+0.5)² 的 1% 余量，与 saturate 口径不交叉。
    const float feather_outer_sq = (hw + 0.5F) * (hw + 0.5F) * 1.01F;
    // 羽化带外沿半径：与上面的平方判据同一常量，故包络外被跳过的列必然 dist² > feather_outer_sq。
    const float feather_outer_r = std::sqrt(feather_outer_sq);
    // 集合判定用的近似投影：内区 / 羽化外沿都留 1% 半径余量，而乘倒数的相对误差比它小三个数量级，
    // 故近似投影给出的分类与精确除法完全一致；真正写覆盖率的带内像素仍逐字用精确除法，
    // cov 与 lround 口径不变（每像素一次除法只留给带宽内的少数像素）。
    const float inv_len_sq = len_sq > 0.0F ? 1.0F / len_sq : 0.0F;
    // 宽线的内区在每行上是一个连续区间：用同一胶囊包络解析求出端点，整段一次写入，
    // 逐像素算术只留给两侧羽化带（各约 1~2 列）。包络半径取 0.98×内区半径、两端再各收 1 列，
    // 保证写入区间严格是 coverage 恒为 1 的像素子集；带内仍走精确除法 + lround，口径不变。
    const bool core_span_ok = batch_ok && r_core >= 3.0F;
    const float r_core_span = r_core * 0.98F;
    for (int y = y0; y < y1; ++y) {
        const float cy = static_cast<float>(y) + 0.5F;
        // 斜线的包围盒等于整幅画布：先解析求出该行与胶囊体的 x 包络，把内层从整行收窄到带内。
        // 包络外 ±1 列为浮点余量，越界列仍由下面的平方判据剔除，语义与整行扫描逐位一致。
        const CapsuleRowSpan span = capsule_row_span(ay, dx, dy, len_sq, feather_outer_r, cy);
        if (!span.valid) {
            continue;
        }
        // 包络换算成像素列：留 1 列余量并先钳进包围盒（顺带避免 ±inf 转 int）。
        const float lo_x = ax + span.lo - 0.5F;
        const float hi_x = ax + span.hi - 0.5F;
        const int xs =
            std::max(x0, floor_to_int(std::clamp(lo_x, static_cast<float>(x0) - 2.0F, static_cast<float>(x1))) - 1);
        const int xe =
            std::min(x1, ceil_to_int(std::clamp(hi_x, static_cast<float>(x0), static_cast<float>(x1) + 1.0F)) + 2);
        // 带内单像素：精确除法求投影与距离，覆盖率口径与逐像素原路径逐字一致。
        const auto paint_band = [&](int x) {
            const float px = static_cast<float>(x) + 0.5F - ax;
            const float py = cy - ay;
            const float proj = (px * dx) + (py * dy);
            const float t = len_sq > 0.0F ? aurora::saturate(proj / len_sq) : 0.0F;
            const float ex = px - (t * dx);
            const float ey = py - (t * dy);
            const float dist = std::sqrt((ex * ex) + (ey * ey));
            const float cov = aurora::saturate(hw + 0.5F - dist);  // 1px 羽化
            if (cov <= 0.0F) {
                return;
            }
            Color pc = c;
            // `c.a * cov ∈ [0, 255]`，`+ 0.5` 在该量级精确可表示，截断即 lround（非负域同值）。
            pc.a = static_cast<std::uint8_t>(detail::round_half_up(static_cast<float>(c.a) * cov));
            set_pixel(x, y, pc);  // set_pixel 另行应用裁剪 coverage 与全局透明度
        };
        if (core_span_ok) {
            // run_lo == run_hi == xe 表示本行无内区（或内区不足 1 列）：两侧带合并为整行。
            int run_lo = xe;
            int run_hi = xe;
            const CapsuleRowSpan core = capsule_row_span(ay, dx, dy, len_sq, r_core_span, cy);
            if (core.valid) {
                const int ilo = ceil_to_int(ax + core.lo - 0.5F) + 1;
                const int ihi = floor_to_int(ax + core.hi - 0.5F) - 1;
                if (ihi >= ilo) {
                    const int lo = std::max(xs, ilo);
                    const int hi = std::min(xe, ihi + 1);
                    if (lo < hi) {
                        fill_opaque_row(pixels_.data(), width_, y, lo, hi, c);
                        run_lo = lo;
                        run_hi = hi;
                    }
                }
            }
            for (int x = xs; x < run_lo; ++x) {
                paint_band(x);
            }
            for (int x = run_hi; x < xe; ++x) {
                paint_band(x);
            }
            continue;
        }
        int run_start = -1;
        for (int x = xs; x < xe; ++x) {
            // 点到线段距离（像素中心采样）：投影参数先钳到 [0,1] 得圆帽。
            const float px = static_cast<float>(x) + 0.5F - ax;
            const float py = cy - ay;
            const float proj = (px * dx) + (py * dy);
            const float t_apx = aurora::saturate(proj * inv_len_sq);
            const float aex = px - (t_apx * dx);
            const float aey = py - (t_apx * dy);
            const float adist_sq = (aex * aex) + (aey * aey);
            if (batch_ok && adist_sq <= r_core_sq) {
                if (run_start < 0) {
                    run_start = x;
                }
                continue;
            }
            if (run_start >= 0) {
                fill_opaque_row(pixels_.data(), width_, y, run_start, x, c);
                run_start = -1;
            }
            // 羽化外沿：dist > hw+0.5 时 cov 必为 0，原路径也要 sqrt 后才 continue。
            // 这里的阈值略大于真正的 (hw+0.5)²（1% 余量），只会把「本就写不进」的像素
            // 提前剔除，不会越过 cov>0 的边界；带内仍逐字走原 sqrt / lround。
            if (adist_sq <= feather_outer_sq) {
                paint_band(x);
            }
        }
        if (run_start >= 0) {
            fill_opaque_row(pixels_.data(), width_, y, run_start, xe, c);
        }
    }
}

auto Painter::fill_rounded_rect(const Rect &r, float radius, Color c) -> void {
    // 组合实现：录制模式下三条子命令均可录制，无需新增命令类型。
    if (radius <= 0.0F) {
        fill_rect(r, c);
        return;
    }
    push_clip_rounded(r, radius);
    fill_rect(r, c);
    pop_clip();
}

auto Painter::stroke_polyline(const std::vector<Point> &pts, float width, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Polyline;
        cmd.f0 = width;
        cmd.color = c;
        cmd.pt_idx = recording_stack_.back()->add_points(pts);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (pts.size() < 2 || width <= 0.0F || c.a == 0) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    detail::PaintTimer guard{&g_pt.line};
    // 逻辑 dp → 物理像素；半宽 + 1px 羽化带决定包围盒（与 draw_line 同口径）。
    const float hw = width * scale_ * 0.5F;
    const float pad = hw + 1.0F;
    struct Segment {
        float ax, ay, dx, dy, len_sq, min_y, max_y;
    };
    std::vector<Segment> segs;
    segs.reserve(pts.size() - 1);
    float bb_x0 = pts[0].x * scale_;
    float bb_y0 = pts[0].y * scale_;
    float bb_x1 = bb_x0;
    float bb_y1 = bb_y0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        const float ax = pts[i].x * scale_;
        const float ay = pts[i].y * scale_;
        const float bx = pts[i + 1].x * scale_;
        const float by = pts[i + 1].y * scale_;
        bb_x0 = std::min(bb_x0, bx);
        bb_y0 = std::min(bb_y0, by);
        bb_x1 = std::max(bb_x1, bx);
        bb_y1 = std::max(bb_y1, by);
        const float dx = bx - ax;
        const float dy = by - ay;
        segs.push_back(Segment{.ax = ax,
                               .ay = ay,
                               .dx = dx,
                               .dy = dy,
                               .len_sq = (dx * dx) + (dy * dy),
                               .min_y = std::min(ay, by),
                               .max_y = std::max(ay, by)});
    }
    int x0 = std::max(0, static_cast<int>(std::floor(bb_x0 - pad)));
    int y0 = std::max(0, static_cast<int>(std::floor(bb_y0 - pad)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(bb_x1 + pad)) + 1);
    int y1 = std::min(height_, static_cast<int>(std::ceil(bb_y1 + pad)) + 1);
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    // 内部覆写带（到折线距离 ≤ 半宽 − 0.5 ⇒ cov 恒为 1）整段写入；距离以平方累计，
    // 带内像素连 sqrt 都省掉，带外仍按原公式逐像素（含圆角裁剪/全局透明度）。
    const float r_core = hw - 0.5F;
    const bool batch_ok = !has_rounded_clip_ && global_alpha_ == 1.0 && r_core >= 0.05F;
    const float r_core_sq = batch_ok ? (r_core * 0.99F) * (r_core * 0.99F) : -1.0F;
    // 与 draw_line 同口径：折线包围盒的空像素先以平方判据剔除，仅跨界像素求 sqrt。
    const float feather_outer_sq = (hw + 0.5F) * (hw + 0.5F) * 1.01F;
    for (int y = y0; y < y1; ++y) {
        const float py = static_cast<float>(y) + 0.5F;
        int run_start = -1;
        for (int x = x0; x < x1; ++x) {
            const float px = static_cast<float>(x) + 0.5F;
            // 到折线的最小距离：join / cap 由 min 天然融合为圆角 / 圆帽（半透明下也不会二次合成）。
            float min_dist_sq = pad * pad;  // 初值即羽化带外边界：更近者才可能产生覆盖
            for (const Segment &s : segs) {
                if ((py < s.min_y - pad) || (py > s.max_y + pad)) {
                    continue;  // 扫描线早退：y 区间外线段不可能贡献覆盖
                }
                const float wx = px - s.ax;
                const float wy = py - s.ay;
                const float t = s.len_sq > 0.0F ? aurora::saturate(((wx * s.dx) + (wy * s.dy)) / s.len_sq) : 0.0F;
                const float ex = wx - (t * s.dx);
                const float ey = wy - (t * s.dy);
                min_dist_sq = std::min(min_dist_sq, (ex * ex) + (ey * ey));  // 与手写分支同码（minss）
            }
            if (batch_ok && min_dist_sq <= r_core_sq) {
                if (run_start < 0) {
                    run_start = x;
                }
                continue;
            }
            if (run_start >= 0) {
                fill_opaque_row(pixels_.data(), width_, y, run_start, x, c);
                run_start = -1;
            }
            // 羽化外沿的平方判据：min_dist_sq 超过 (hw+0.5)² 后 cov 必为 0，
            // 原路径也要 sqrt 后才 continue；提前剔除，带内仍走原 sqrt / lround。
            if (min_dist_sq > feather_outer_sq) {
                continue;
            }
            const float cov = aurora::saturate(hw + 0.5F - std::sqrt(min_dist_sq));  // 1px 羽化
            if (cov <= 0.0F) {
                continue;
            }
            Color pc = c;
            // `c.a * cov ∈ [0, 255]`，`+ 0.5` 在该量级精确可表示，截断即 lround（非负域同值）。
            pc.a = static_cast<std::uint8_t>(detail::round_half_up(static_cast<float>(c.a) * cov));
            set_pixel(x, y, pc);  // set_pixel 另行应用裁剪 coverage 与全局透明度
        }
        if (run_start >= 0) {
            fill_opaque_row(pixels_.data(), width_, y, run_start, x1, c);
        }
    }
}

auto Painter::fill_sector(Point center, float outer_r, float inner_r, float a0, float a1, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Sector;
        cmd.pt0 = center;
        cmd.f0 = outer_r;
        cmd.f1 = inner_r;
        cmd.f2 = a0;
        cmd.f3 = a1;
        cmd.color = c;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    constexpr float two_pi = 6.28318530717958647692F;
    const float sweep = a1 - a0;
    if (outer_r <= 0.0F || sweep <= 0.0F || c.a == 0) {
        return;
    }
    const float inner = std::max(0.0F, inner_r);
    if (inner >= outer_r) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    detail::PaintTimer guard{&g_pt.fill};
    const float cx = center.x * scale_;
    const float cy = center.y * scale_;
    const float outer = outer_r * scale_;
    const float inner_px = inner * scale_;
    const bool full = sweep >= two_pi - 1.0e-4F;  // 角差 ≥ 2π 视为整圆 / 整环
    int x0 = std::max(0, static_cast<int>(std::floor(cx - outer - 1.0F)));
    int y0 = std::max(0, static_cast<int>(std::floor(cy - outer - 1.0F)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(cx + outer + 1.0F)) + 1);
    int y1 = std::min(height_, static_cast<int>(std::ceil(cy + outer + 1.0F)) + 1);
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    // 覆盖率恒为 1 的区间整段写入：只在没有圆角裁剪且全局透明度为 1 时成立
    // （其余情形由 set_pixel 逐像素叠乘裁剪覆盖度与全局透明度）。
    const bool batch_ok = !has_rounded_clip_ && global_alpha_ == 1.0;
    // 角向核心判定用两条径向边的单位方向向量：像素中心到边所在直线的垂距即 |u × p|，
    // 垂距 ≥ 0.5px 时角向覆盖度恒为 1，免掉逐像素 atan2 / fmod。
    const float e0x = std::cos(a0);
    const float e0y = std::sin(a0);
    const float e1x = std::cos(a1);
    const float e1y = std::sin(a1);
    // 径向核心的精确判据（与下方逐像素路径同一浮点表达式）：min(radial, angular) ≥ 0.5 时
    // cov 恰为 1，set_pixel 只做 cov==1 的 source-over。
    auto radial_core = [&](float px, float py) -> bool {
        const float r = std::sqrt((px * px) + (py * py));
        float radial = outer - r;
        if (inner_px > 0.0F) {
            radial = std::min(radial, r - inner_px);
        }
        return radial >= 0.5F;
    };
    auto write_span = [&](int xa, int xb, int y) -> void {
        if (xa >= xb) {
            return;
        }
        std::uint8_t *row =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(xa)) * 4U);
        fill_opaque_span(row, xb - xa, c);
    };
    for (int y = y0; y < y1; ++y) {
        const float py = static_cast<float>(y) + 0.5F - cy;
        // 该行「径向核心」的 x 区间（内半径 > 0 时环带被中心挖空，故至多两段）。
        // 候选区间按几何解析求出并各向外放宽 2px，端点再用精确判据收缩——只会向内剔除，
        // 不会漏判；r 关于 |px| 单调，段内不会断开。
        int spans[2][2] = {{0, 0}, {0, 0}};
        int span_n = 0;
        if (batch_ok) {
            const float r_hi = outer - 0.5F;
            const float r_lo = inner_px > 0.0F ? inner_px + 0.5F : 0.0F;
            const float py2 = py * py;
            if (r_hi > 0.0F) {
                const float hi = std::sqrt(std::max(0.0F, (r_hi * r_hi) - py2)) + 2.0F;
                int xa = std::max(x0, static_cast<int>(std::ceil(cx - hi - 0.5F)));
                int xb = std::min(x1, static_cast<int>(std::floor(cx + hi - 0.5F)) + 1);
                if (r_lo > 0.0F) {
                    // 环带中心挖空：孔洞取「超集」（解析半宽再放宽 2px），只会少批量、
                    // 不会把羽化区误当全覆写；孔洞边缘由下方逐像素路径精确计算。
                    const float hole = std::sqrt(std::max(0.0F, (r_lo * r_lo) - py2)) + 2.0F;
                    const int ha = static_cast<int>(std::ceil(cx - hole - 0.5F));
                    const int hb = static_cast<int>(std::floor(cx + hole - 0.5F)) + 1;
                    if (ha > xa) {
                        spans[span_n][0] = xa;
                        spans[span_n][1] = std::min(xb, ha);
                        if (spans[span_n][1] > spans[span_n][0]) {
                            ++span_n;
                        }
                    }
                    xa = std::max(xa, hb);
                }
                if (xb > xa) {
                    spans[span_n][0] = xa;
                    spans[span_n][1] = xb;
                    ++span_n;
                }
                for (int si = 0; si < span_n; ++si) {
                    int a = spans[si][0];
                    int b = spans[si][1];
                    while (a < b && !radial_core(static_cast<float>(a) + 0.5F - cx, py)) {
                        ++a;
                    }
                    while (b > a && !radial_core(static_cast<float>(b - 1) + 0.5F - cx, py)) {
                        --b;
                    }
                    spans[si][0] = a;
                    spans[si][1] = b;
                }
            }
        }
        int run_start = -1;
        for (int x = x0; x < x1; ++x) {
            const float px = static_cast<float>(x) + 0.5F - cx;
            bool core = false;
            for (int si = 0; si < span_n; ++si) {
                if (x < spans[si][0]) {
                    break;  // 两段按 x 递增排列，后续段不会命中
                }
                if (x < spans[si][1]) {
                    core = true;
                    break;
                }
            }
            if (core && !full) {
                // 两条径向边的垂距都 ≥ 0.5px ⇒ 角向覆盖度恒为 1（整圆/整环无角向约束）。
                core = ((e0x * py) - (e0y * px) >= 0.5F) && ((e1y * px) - (e1x * py) >= 0.5F);
            }
            if (core) {
                if (run_start < 0) {
                    run_start = x;
                }
                continue;
            }
            if (run_start >= 0) {
                write_span(run_start, x, y);
                run_start = -1;
            }
            const float r = std::sqrt((px * px) + (py * py));
            // 径向带符号距离（正 = 带内）：外弧与内弧取近者。
            float radial = outer - r;
            if (inner_px > 0.0F) {
                radial = std::min(radial, r - inner_px);
            }
            if (radial <= -1.0F) {
                continue;
            }
            // 角向带符号距离（正 = 区间内）：弧长 = 半径 × 角差，与径向同为 px 单位。
            float angular = radial;  // 整圆 / 整环：无角向约束
            if (!full) {
                float t = std::atan2(py, px) - a0;
                t = std::fmod(t, two_pi);
                if (t < 0.0F) {
                    t += two_pi;
                }
                angular = (t <= sweep) ? std::min(t, sweep - t) * r : -std::min(t - sweep, two_pi - t) * r;
            }
            const float cov = aurora::saturate(std::min(radial, angular) + 0.5F);
            if (cov <= 0.0F) {
                continue;
            }
            Color pc = c;
            // `c.a * cov ∈ [0, 255]`，`+ 0.5` 在该量级精确可表示，截断即 lround（非负域同值）。
            pc.a = static_cast<std::uint8_t>(detail::round_half_up(static_cast<float>(c.a) * cov));
            set_pixel(x, y, pc);
        }
        if (run_start >= 0) {
            write_span(run_start, x1, y);
        }
    }
}

auto Painter::stroke_arc(Point center, float radius, float thickness, float a0, float a1, Color c) -> void {
    if (radius <= 0.0F || thickness <= 0.0F) {
        return;
    }
    const float half = thickness * 0.5F;
    fill_sector(center, radius + half, std::max(0.0F, radius - half), a0, a1, c);
}

auto Painter::draw_rounded_border(const Rect &r, float radius, float thickness, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::RoundedBorder;
        cmd.bounds = r;
        cmd.f0 = radius;
        cmd.f1 = thickness;
        cmd.color = c;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (thickness <= 0.0F || c.a == 0 || r.size.width <= 0.0F || r.size.height <= 0.0F) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    detail::PaintTimer guard{&g_pt.border};
    // 圆角矩形 SDF 带状覆盖度：外缘 d=0、内缘 d=-t（向内描边），两侧各 0.5px 羽化。
    const Rect pr = scale_rect(r, scale_);
    const float t = thickness * scale_;
    const float rad = std::min(radius * scale_, std::min(pr.size.width, pr.size.height) * 0.5F);
    const float cx = pr.origin.x + (pr.size.width * 0.5F);
    const float cy = pr.origin.y + (pr.size.height * 0.5F);
    const float hw = pr.size.width * 0.5F;
    const float hh = pr.size.height * 0.5F;
    int x0 = static_cast<int>(std::floor(pr.origin.x - 1.0F));
    int y0 = static_cast<int>(std::floor(pr.origin.y - 1.0F));
    int x1 = static_cast<int>(std::ceil(pr.right() + 1.0F)) + 1;
    int y1 = static_cast<int>(std::ceil(pr.bottom() + 1.0F)) + 1;
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, width_);
    y1 = std::min(y1, height_);
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    // 内部安全区（距边框带 > 1px 的矩形）整行跳过，避免大矩形内部白扫。
    const float inset = t + rad + 1.0F;
    const int sx0 = static_cast<int>(std::ceil(pr.origin.x + inset));
    const int sx1 = static_cast<int>(std::floor(pr.right() - inset));
    const int sy0 = static_cast<int>(std::ceil(pr.origin.y + inset));
    const int sy1 = static_cast<int>(std::floor(pr.bottom() - inset));
    // 直边段（SDF 退化为单轴线性）在带状核心内 cov 恒为 1，可按行整段写入；
    // 圆角象限与羽化边仍逐像素走原公式。
    const float band_core = (t * 0.5F) - 0.5F;
    const bool batch_ok = !has_rounded_clip_ && global_alpha_ == 1.0 && band_core >= 0.0F;
    for (int y = y0; y < y1; ++y) {
        const float qy = std::fabs(static_cast<float>(y) + 0.5F - cy) - (hh - rad);  // 行内不变量
        int run_start = -1;
        for (int x = x0; x < x1; ++x) {
            if (y >= sy0 && y <= sy1 && x >= sx0 && x <= sx1) {
                if (run_start >= 0) {
                    fill_opaque_row(pixels_.data(), width_, y, run_start, x, c);
                    run_start = -1;
                }
                x = sx1;  // 内部安全区：跳到右缘（循环自增后继续扫右侧边框）
                continue;
            }
            // 圆角矩形 SDF（像素中心采样）。
            const float qx = std::fabs(static_cast<float>(x) + 0.5F - cx) - (hw - rad);
            const bool straight_edge = qx > 0.0F ? (qy <= 0.0F) : (qy > 0.0F);
            if (batch_ok && straight_edge) {
                // 恰一轴为正：SDF = 该轴分量 − rad（无 sqrt），带内覆盖度恒为 1。
                const float d_lin = (qx > 0.0F ? qx : qy) - rad;
                if (std::fabs(d_lin + (t * 0.5F)) <= band_core) {
                    if (run_start < 0) {
                        run_start = x;
                    }
                    continue;
                }
            }
            if (run_start >= 0) {
                fill_opaque_row(pixels_.data(), width_, y, run_start, x, c);
                run_start = -1;
            }
            const float ox = std::max(qx, 0.0F);
            const float oy = std::max(qy, 0.0F);
            const float d = std::sqrt((ox * ox) + (oy * oy)) + std::min(std::max(qx, qy), 0.0F) - rad;
            // 带状覆盖：|d + t/2| <= t/2 为实体，两侧 0.5px 羽化。
            const float band = std::fabs(d + (t * 0.5F));
            const float cov = aurora::saturate((t * 0.5F) + 0.5F - band);
            if (cov <= 0.0F) {
                continue;
            }
            Color pc = c;
            // `c.a * cov ∈ [0, 255]`，`+ 0.5` 在该量级精确可表示，截断即 lround（非负域同值）。
            pc.a = static_cast<std::uint8_t>(detail::round_half_up(static_cast<float>(c.a) * cov));
            set_pixel(x, y, pc);
        }
        if (run_start >= 0) {
            fill_opaque_row(pixels_.data(), width_, y, run_start, x1, c);
        }
    }
}

auto Painter::clear_rect(const Rect &r) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::ClearRect;
        cmd.bounds = r;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    // 新帧零基底重置：直接写零，不走混合/裁剪/全局透明度。取整与 fill_rect 快路径的
    // 裁剪收缩语义一致（保留 x ∈ [ceil(l), floor(r)]，含右/下边界），保证被后续裁剪绘制
    // 触及的每个像素都先回到与 begin 后一致的零基底。
    detail::PaintTimer guard{&g_pt.clear};
    const Rect pr = scale_rect(r, scale_);
    const int x0 = std::max(0, static_cast<int>(std::ceil(pr.origin.x)));
    const int y0 = std::max(0, static_cast<int>(std::ceil(pr.origin.y)));
    const int x1 = std::min(width_, static_cast<int>(std::floor(pr.right())) + 1);
    const int y1 = std::min(height_, static_cast<int>(std::floor(pr.bottom())) + 1);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    const std::size_t row_bytes = static_cast<std::size_t>(x1 - x0) * 4U;
    for (int y = y0; y < y1; ++y) {
        std::memset(pixels_.data() + (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) +
                                       static_cast<std::size_t>(x0)) *
                                      4U),
                    0, row_bytes);
    }
}

auto Painter::shift_pixels(float dy) -> void {
    if (is_recording()) {
        // Display List 无「像素搬移」命令：本原语只服务直绘的离屏缓冲（滚动 reanchor），
        // 录制态静默忽略，避免录出与回放不一致的半成品。
        return;
    }
    detail::PaintTimer guard{&g_pt.shift};
    if (pixels_.empty() || width_ <= 0 || height_ <= 0) {
        return;
    }
    // 逻辑 dp → 物理行数（与 begin 的 lround 取整一致）。
    const int shift = static_cast<int>(std::lround(dy * scale_));
    if (shift == 0) {
        return;
    }
    const int abs_shift = shift > 0 ? shift : -shift;
    const std::size_t row_bytes = static_cast<std::size_t>(width_) * 4U;
    std::uint8_t *base = pixels_.data();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    if (abs_shift >= height_) {
        // 位移超过缓冲高度：无像素可复用，整块回到零基底。
        AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(width_) * static_cast<std::uint64_t>(height_));
        std::memset(base, 0, pixels_.size());
        return;
    }
    const auto keep_rows = static_cast<std::size_t>(height_ - abs_shift);
    const std::size_t keep_bytes = keep_rows * row_bytes;
    const std::size_t gap_bytes = static_cast<std::size_t>(abs_shift) * row_bytes;
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(width_) * static_cast<std::uint64_t>(height_));
    if (shift > 0) {
        // 内容下移：行 [0, keep_rows) → [abs_shift, height_)，顶部 abs_shift 行让出。
        std::memmove(base + gap_bytes, base, keep_bytes);
        std::memset(base, 0, gap_bytes);
    } else {
        // 内容上移：行 [abs_shift, height_) → [0, keep_rows)，底部 abs_shift 行让出。
        std::memmove(base, base + gap_bytes, keep_bytes);
        std::memset(base + keep_bytes, 0, gap_bytes);
    }
}

namespace detail {
auto ScrollShiftAccess::shift_rows(Painter &paint, float dy, int dst_y0, int dst_y1) -> std::pair<int, int> {
    if (paint.is_recording()) {
        // 与 shift_pixels 同口径：录制态没有「像素搬移」命令，静默忽略。
        return {0, 0};
    }
    detail::PaintTimer guard{&g_pt.shift};
    if (paint.pixels_.empty() || paint.width_ <= 0 || paint.height_ <= 0) {
        return {0, 0};
    }
    const int shift = static_cast<int>(std::lround(dy * paint.scale_));
    if (shift == 0) {
        return {0, 0};
    }
    const int abs_shift = shift > 0 ? shift : -shift;
    const int height = paint.height_;
    if (abs_shift >= height) {
        return {0, 0};
    }
    // 目标行区间：调用方给出的可见行段 ∩ 源行合法范围，避免读写越出缓冲。
    int lo = std::max(dst_y0, 0);
    int hi = std::min(dst_y1, height);
    if (shift > 0) {
        lo = std::max(lo, shift);  // 源行 = 目标行 - shift，须 >= 0
    } else {
        hi = std::min(hi, height - abs_shift);  // 源行 = 目标行 + |shift|，须 <= height - 1
    }
    if (hi <= lo) {
        return {lo, lo};
    }
    const std::size_t row_bytes = static_cast<std::size_t>(paint.width_) * 4U;
    std::uint8_t *base = paint.pixels_.data();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(paint.width_) * static_cast<std::uint64_t>(hi - lo));
    const std::size_t moved_bytes = static_cast<std::size_t>(hi - lo) * row_bytes;
    if (shift > 0) {
        std::memmove(base + (static_cast<std::size_t>(lo) * row_bytes),
                     base + (static_cast<std::size_t>(lo - shift) * row_bytes), moved_bytes);
    } else {
        std::memmove(base + (static_cast<std::size_t>(lo) * row_bytes),
                     base + (static_cast<std::size_t>(lo + abs_shift) * row_bytes), moved_bytes);
    }
    return {lo, hi};
}
}  // namespace detail

auto Painter::draw_text(const Rect &r, const std::string &s, const Font &f, Color c) -> void {
    if (is_recording()) {
        record_text_cmd(r, s, f, c, render::FontEngine::text_aa_mode(), render::TextLayoutOpts{});
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(draw_texts, 1);
    // 委托给 FontEngine：唯一字体内核为 FreeType（HarfBuzz 做 shaping），无 GDI 文本路径。
    // 原点换算为物理像素（FontEngine 以物理分辨率光栅字形并逐物理像素写入，不再乘 scale）。
    {
        const float sc = scale_;
        const Rect pr{.origin = Point{.x = r.origin.x * sc, .y = r.origin.y * sc}, .size = r.size};
        detail::PaintTimer guard{&g_pt.text};
        render::FontEngine::draw_text(*this, pr, s, f, c);
    }
}

auto Painter::draw_text(const Rect &r, const std::string &s, const Font &f, Color c, const render::TextLayoutOpts &opts)
    -> void {
    if (is_recording()) {
        record_text_cmd(r, s, f, c, render::FontEngine::text_aa_mode(), opts);
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(draw_texts, 1);
    {
        const float sc = scale_;
        const Rect pr{.origin = Point{.x = r.origin.x * sc, .y = r.origin.y * sc}, .size = r.size};
        detail::PaintTimer guard{&g_pt.text};
        render::FontEngine::draw_text(*this, pr, s, f, c, opts);
    }
}

auto Painter::draw_text(const Rect &r, const std::string &s, const Font &f, Color c, render::TextAAMode aa_mode,
                        const render::TextLayoutOpts &opts) -> void {
    if (is_recording()) {
        record_text_cmd(r, s, f, c, aa_mode, opts);
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(draw_texts, 1);
    {
        const float sc = scale_;
        const Rect pr{.origin = Point{.x = r.origin.x * sc, .y = r.origin.y * sc}, .size = r.size};
        detail::PaintTimer guard{&g_pt.text};
        render::FontEngine::draw_text(*this, pr, s, f, c, aa_mode, opts);
    }
}

auto Painter::draw_text_runs(std::span<const render::TextRun> runs) -> void {
    // 单参重载委托到显式重载：抗锯齿取进程级默认、排版取默认 opts，行为与历史版本逐位一致。
    draw_text_runs(runs, render::FontEngine::text_aa_mode(), render::TextLayoutOpts{});
}

auto Painter::draw_text_runs(std::span<const render::TextRun> runs, const render::TextLayoutOpts &opts) -> void {
    draw_text_runs(runs, render::FontEngine::text_aa_mode(), opts);
}

auto Painter::draw_text_runs(std::span<const render::TextRun> runs, render::TextAAMode aa_mode,
                             const render::TextLayoutOpts &opts) -> void {
    if (runs.empty()) {
        return;
    }
    if (is_recording()) {
        // 录制态逐片段各落一条 DrawText：回放后端（software / gpu_gl / wgpu）因此无需认识新的
        // 命令类型，批量化的收益只落在直绘路径——那正是终端/表格每帧重画整屏的走法。
        // 整批共用 opts / aa_mode：回放端据 DrawCmd 的 aa_mode / text_ls / text_ws / text_italic 重建，
        // 因此与逐个 draw_text(..., aa_mode, opts) 录出的命令序列逐位一致。
        //
        // 片段文本先落到一份线程局部的临时串再入池：池化本身就复制一次，若用
        // `std::string{run.text}` 构造临时串，每片段会多付一次堆分配（整屏数百段即数百次）。
        // 复用缓冲把额外分配降为摊销零，池内内容与逐段构造完全一致。
        thread_local std::string run_text;
        for (const auto &run : runs) {
            run_text.assign(run.text);
            record_text_cmd(run.box, run_text, run.font, run.color, aa_mode, opts);
        }
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(draw_texts, 1);
    {
        detail::PaintTimer guard{&g_pt.text};
        render::FontEngine::draw_text_runs(*this, runs, aa_mode, opts);
    }
}

auto Painter::blend_pixel(int x, int y, Color c) -> void { set_pixel(x, y, c); }

auto Painter::blend_rect(const Rect &r, Color c) -> void { fill_rect(r, c); }

auto Painter::draw_image(const Image &img, const Rect &dest) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::DrawImage;
        cmd.bounds = dest;
        cmd.image_idx = recording_stack_.back()->add_image(img);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.image};
    init_gamma_tables();
    if (img.pixels.empty() || img.width <= 0 || img.height <= 0) {
        return;
    }
    // 校验 Image 的核心不变量：pixels 至少覆盖 width*height*4（RGBA8）。
    // 该不变量此前无人强制：Image 的字段是公开可写的，且解码器/用户代码可能构造出
    // 「声明尺寸大于实际缓冲」的图（如解码中途失败仍保留了 width/height），
    // 此时下方只按 width/height 钳制源下标，会越界读堆内存并把它画到屏幕上。
    if (static_cast<std::uint64_t>(img.pixels.size()) <
        static_cast<std::uint64_t>(img.width) * static_cast<std::uint64_t>(img.height) * 4U) {
        return;
    }
    const Rect pd = scale_rect(dest, scale_);
    int dx0 = static_cast<int>(std::floor(std::max(0.0F, pd.origin.x)));
    int dy0 = static_cast<int>(std::floor(std::max(0.0F, pd.origin.y)));
    int dx1 = static_cast<int>(std::ceil(std::min(static_cast<float>(width_), pd.origin.x + pd.size.width)));
    int dy1 = static_cast<int>(std::ceil(std::min(static_cast<float>(height_), pd.origin.y + pd.size.height)));
    if (!shrink_to_clips(dx0, dy0, dx1, dy1)) {
        return;  // 裁剪外纯白扫（set_pixel 恒丢弃），直接早退
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(std::max(0, dx1 - dx0)) *
                                            static_cast<std::uint64_t>(std::max(0, dy1 - dy0)));
    const float sx = pd.size.width > 0.0F ? img.width / pd.size.width : 1.0F;
    const float sy = pd.size.height > 0.0F ? img.height / pd.size.height : 1.0F;
    const auto img_w = static_cast<std::size_t>(img.width);
    const std::size_t row4 = img_w * 4U;
    // 1:1 直拷快路径：目标物理尺寸与源尺寸相同、锚点为整数、全局透明度为 1 且无圆角裁剪时，
    // 双线性采样退化为恒等映射（x0 = x − origin、tx = ty = 0）。图标/像素图/离屏层贴回等
    // 最常见形态因此省掉每像素 4 次取样与约 20 次浮点运算。整段覆盖写入要求源全不透明，
    // 故先校验一遍 alpha 再逐行 memcpy；半透明图回落下方通用路径（多出的一遍扫描远小于
    // 双线性逐像素的代价）。
    if (sx == 1.0F && sy == 1.0F && pd.origin.x == std::floor(pd.origin.x) && pd.origin.y == std::floor(pd.origin.y) &&
        global_alpha_ == 1.0F && !has_rounded_clip_) {
        const int src_x0 = dx0 - static_cast<int>(pd.origin.x);
        const int src_y0 = dy0 - static_cast<int>(pd.origin.y);
        const auto copy_w = static_cast<std::size_t>(dx1 - dx0);
        bool all_opaque = true;
        for (int y = dy0; y < dy1 && all_opaque; ++y) {
            const std::uint8_t *src_row = &img.pixels[(static_cast<std::size_t>(src_y0 + (y - dy0)) * row4) +
                                                      (static_cast<std::size_t>(src_x0) * 4U)];
            for (std::size_t i = 0; i < copy_w; ++i) {
                if (src_row[(i * 4U) + 3U] != 0xFFU) {
                    all_opaque = false;
                    break;
                }
            }
        }
        if (all_opaque) {
            for (int y = dy0; y < dy1; ++y) {
                const std::uint8_t *src_row = &img.pixels[(static_cast<std::size_t>(src_y0 + (y - dy0)) * row4) +
                                                          (static_cast<std::size_t>(src_x0) * 4U)];
                std::uint8_t *dst_row = &pixels_[((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) +
                                                  static_cast<std::size_t>(dx0)) *
                                                 4U];
                std::memcpy(dst_row, src_row, copy_w * 4U);
            }
            return;
        }
    }
    // 缩放路径：x 方向的「源列下标 + 插值权重」只与列有关，逐列预计算一次供所有行复用，
    // 省掉每行的 floor/乘法/除法；源行指针按行取一次（原实现每像素做 4 次 y 方向钳制）。
    // 列映射按列分解为三张并列表，SIMD 内核可连续读取，无需按列做结构体拆包。
    const int cols = dx1 - dx0;
    const int img_w_max = img.width - 1;
    const int img_h_max = img.height - 1;
    image_i0_.resize(static_cast<std::size_t>(cols));
    image_i1_.resize(static_cast<std::size_t>(cols));
    image_tx_.resize(static_cast<std::size_t>(cols));
    for (int k = 0; k < cols; ++k) {
        const float fx = ((static_cast<float>(dx0 + k) + 0.5F - pd.origin.x) * sx) - 0.5F;
        const int ix = static_cast<int>(std::floor(fx));
        const std::size_t col = static_cast<std::size_t>(k);
        image_tx_[col] = fx - static_cast<float>(ix);
        image_i0_[col] = std::clamp(ix, 0, img_w_max);
        image_i1_[col] = std::clamp(ix + 1, 0, img_w_max);
    }
    // 无圆角裁剪时，dx0..dx1 已收缩进矩形裁剪交集，set_pixel 的裁剪判定恒成立。
    const bool flat_clip = !has_rounded_clip_;
    // 采样（双线性插值 + alpha 归一）走 SIMD 内核批量计算，合成仍逐像素调 set_pixel：
    // 后者携带裁剪/全局透明度/gamma 混合语义，且逐像素只读写自身目标像素，故批量前后结果逐字节不变。
    const float *alpha_norm = AURORA_ALPHA_NORM.v.data();
    alignas(16) ImageSample samples[AURORA_IMAGE_ROW_CHUNK];
    for (int y = dy0; y < dy1; ++y) {
        const float fy = ((static_cast<float>(y) + 0.5F - pd.origin.y) * sy) - 0.5F;
        const int iy = static_cast<int>(std::floor(fy));
        const float ty = fy - static_cast<float>(iy);
        const float ity = 1.0F - ty;
        const std::uint8_t *row0 = &img.pixels[static_cast<std::size_t>(std::clamp(iy, 0, img_h_max)) * row4];
        const std::uint8_t *row1 = &img.pixels[static_cast<std::size_t>(std::clamp(iy + 1, 0, img_h_max)) * row4];
        std::uint8_t *dst_row =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(dx0)) * 4U);
        for (int k = 0; k < cols;) {
            const int chunk = std::min(AURORA_IMAGE_ROW_CHUNK, cols - k);
            image_bilinear_row(samples, row0, row1, image_i0_.data() + k, image_i1_.data() + k, image_tx_.data() + k,
                               chunk, ity, ty, alpha_norm);
            for (int j = 0; j < chunk; ++j) {
                const ImageSample &s = samples[j];
                const int px = k + j;
                if (!(s.pa > 1e-6F)) {
                    // 全透明：set_pixel 对 a==0 只把目标 alpha 抬到 255（RGB 经 gamma 往返恒等）。
                    if (flat_clip) {
                        dst_row[(static_cast<std::size_t>(px) * 4U) + 3U] = 255;
                    } else {
                        set_pixel(dx0 + px, y, Color{0, 0, 0, 0});
                    }
                    continue;
                }
                set_pixel(dx0 + px, y, Color{s.rgba[0], s.rgba[1], s.rgba[2], s.rgba[3]});
            }
            k += chunk;
        }
    }
}

auto Painter::push_clip(const Rect &r) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::PushClip;
        cmd.bounds = r;
        recording_stack_.back()->push_cmd(cmd);
        // 录制模式下同步维护裁剪栈，使 clip_bounds() 在录制期间返回正确区域
    }
    if (clip_stack_.empty()) {
        clip_stack_.push_back(
            ClipRegion{.rect = scale_rect(r, scale_), .rounded = false, .radius = 0.0F, .anti_alias = false});
        rebuild_clip_bounds();
        return;
    }
    const Rect &top = clip_stack_.back().rect;
    const Rect pr = scale_rect(r, scale_);
    const float x = std::max(top.origin.x, pr.origin.x);
    const float y = std::max(top.origin.y, pr.origin.y);
    const float right = std::min(top.right(), pr.right());
    const float bottom = std::min(top.bottom(), pr.bottom());
    clip_stack_.push_back(
        ClipRegion{.rect = Rect{.origin = Point{.x = x, .y = y},
                                .size = Size{.width = std::max(0.0F, right - x), .height = std::max(0.0F, bottom - y)}},
                   .rounded = false,
                   .radius = 0.0F});
    // push_clip 只压矩形，has_rounded_clip_ 不变
    rebuild_clip_bounds();
}

auto Painter::push_clip_rounded(const Rect &r, float radius, bool anti_alias) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::PushClipRounded;
        cmd.bounds = r;
        cmd.f0 = radius;
        cmd.rounded_aa = anti_alias;
        recording_stack_.back()->push_cmd(cmd);
        // 录制模式下同步维护裁剪栈，使 clip_bounds() 在录制期间返回正确区域
    }
    // 每次调用只压入一个 ClipRegion（与 pop_clip 一对一）：旧版误压两个（先压自身再压
    // 「与自身的交集」）导致裁剪栈泄漏——后续所有绘制被永久裁剪到首个圆角控件区域
    // （整窗白屏只剩最后一个圆角控件）。保留原始圆角矩形几何（SDF 形状正确）；
    // 与既有裁剪的交集由 coverage/快路径遍历所有栈层天然实现（AND 语义），无需显式求交。
    // anti_alias 始终透传，首个圆角裁剪也不退化。
    clip_stack_.push_back(
        ClipRegion{.rect = scale_rect(r, scale_), .rounded = true, .radius = radius, .anti_alias = anti_alias});
    has_rounded_clip_ = true;
    rebuild_clip_bounds();
}

auto Painter::pop_clip() -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::PopClip;
        recording_stack_.back()->push_cmd(cmd);
        // 录制模式下同步维护裁剪栈
    }
    if (!clip_stack_.empty()) {
        clip_stack_.pop_back();
        // 弹出后重新计算圆角标志（可能弹出了唯一的圆角裁剪）
        has_rounded_clip_ = false;
        for (const ClipRegion &cr : clip_stack_) {
            if (cr.rounded && cr.radius > 0.0F) {
                has_rounded_clip_ = true;
                break;
            }
        }
        rebuild_clip_bounds();
    }
}

auto Painter::has_clip() const -> bool { return !clip_stack_.empty(); }

auto Painter::clip_bounds() const -> Rect {
    if (clip_stack_.empty()) {
        // 无裁剪：返回整块画布（逻辑 dp）
        return Rect{.origin = Point{.x = 0.0F, .y = 0.0F},
                    .size = Size{.width = static_cast<float>(width_), .height = static_cast<float>(height_)}};
    }
    // clip_stack_.back().rect 已是各层矩形裁剪的交集（物理像素，pushClip 时与上一层取交），
    // 圆角裁剪退化为其外接矩形（保守，保证不误剔除）。转回逻辑 dp 以匹配控件全局坐标。
    const Rect &pr = clip_stack_.back().rect;
    const float inv = scale_ > 0.0F ? 1.0F / scale_ : 1.0F;
    return Rect{.origin = Point{.x = pr.origin.x * inv, .y = pr.origin.y * inv},
                .size = Size{.width = pr.size.width * inv, .height = pr.size.height * inv}};
}

auto Painter::record(DisplayList &dl) -> void {
    dl.clear();
    recording_stack_.push_back(&dl);
    rec_dynamic_.push_back(0);
}

auto Painter::stop() -> void {
    if (!recording_stack_.empty()) {
        recording_stack_.pop_back();
        rec_dynamic_.pop_back();
    }
}

auto Painter::mark_recording_dynamic() -> void {
    // 置全部层级：任何录制了动态内容的祖先都不应缓存其 Display List。
    for (auto &d : rec_dynamic_) {
        d = 1;
    }
}

auto Painter::record_text_cmd(const Rect &r, const std::string &s, const Font &f, Color c, render::TextAAMode aa,
                              const render::TextLayoutOpts &opts) const -> void {
    DrawCmd cmd;
    cmd.kind = CmdKind::DrawText;
    cmd.bounds = r;
    cmd.color = c;
    cmd.font_idx = recording_stack_.back()->add_font(f);
    cmd.aa_mode = aa;
    render::encode_text_layout(cmd, opts);
    // 回退链按值序列化进字符串池（定长数组不跨录制边界传递）：族名以 U+001F 连接。
    // 空链不入池，避免每帧为「无链」白占一个池位。
    if (opts.font_fallback_chain_size > 0) {
        std::string serialized;
        for (std::size_t i = 0; i < opts.font_fallback_chain_size; ++i) {
            if (!serialized.empty()) {
                serialized += '\x1F';
            }
            serialized += opts.font_fallback_chain.at(i);
        }
        cmd.text_chain_idx = recording_stack_.back()->add_string(serialized);
    }
    cmd.str_idx = recording_stack_.back()->add_string(s);
    recording_stack_.back()->push_cmd(cmd);
}

namespace {
// 圆角矩形有符号距离场（iq 圆角盒 SDF）：负值在内部，正值在外部。
auto sd_round_rect(float x, float y, const Rect &r, float rad) -> float {
    const float left = r.origin.x;
    const float top = r.origin.y;
    const float right = r.right();
    const float bottom = r.bottom();
    const float half_w = (right - left) * 0.5F;
    const float half_h = (bottom - top) * 0.5F;
    rad = std::min({rad, half_w, half_h});
    const float px = x - ((left + right) * 0.5F);
    const float py = y - ((top + bottom) * 0.5F);
    const float qx = std::fabs(px) - half_w + rad;
    const float qy = std::fabs(py) - half_h + rad;
    const float outside =
        std::sqrt((std::max(qx, 0.0F) * std::max(qx, 0.0F)) + (std::max(qy, 0.0F) * std::max(qy, 0.0F)));
    return std::min(std::max(qx, qy), 0.0F) + outside - rad;
}
}  // namespace

auto Painter::ClipRegion::coverage(float x, float y) const -> float {
    if (!rect.contains(Point{.x = x, .y = y})) {
        return 0.0F;
    }
    if (!rounded || radius <= 0.0F) {
        return 1.0F;
    }
    const float d = sd_round_rect(x, y, rect, radius);
    if (!anti_alias) {
        return d <= 0.0F ? 1.0F : 0.0F;  // 硬遮罩（无羽化）
    }
    return std::max(0.0F, std::min(1.0F, 0.5F - d));  // 1px 抗锯齿羽化
}

auto Painter::get_pixel(int x, int y) const -> Color {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) {
        return Color{0, 0, 0, 0};  // 越界返回透明色（而非默认 a=255 的不透明黑）
    }
    const std::size_t i =
        ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)) * 4U;
    return Color{
        pixels_[i + 0],
        pixels_[i + 1],
        pixels_[i + 2],
        pixels_[i + 3],
    };
}

auto Painter::set_pixel(int x, int y, Color c) -> void {
    // 裁剪交集缓存一次判界：同时覆盖「画布越界」与「矩形裁剪外」两种丢弃，
    // 替代逐像素遍历 clip_stack_（文本与抗锯齿路径每像素都会走这里）。
    if (x < clip_x0_ || y < clip_y0_ || x > clip_x1_ || y > clip_y1_) {
        return;
    }
    // 应用全局透明度（转场淡入淡出）：与梯度批量路径共用 quantize_global_alpha 唯一口径。
    c.a = detail::quantize_global_alpha(c.a, global_alpha_);
    const std::size_t i =
        ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)) * 4U;
    // 快速路径：无圆角裁剪时 coverage 恒为 1（交集缓存已保证在全部矩形裁剪内），
    // 不再逐层做浮点 coverage 遍历。
    if (!has_rounded_clip_) {
        // 不透明快路径：当 global_alpha×c.a 仍为全不透明（a==1）时，
        // sRGB↔线性往返是恒等映射（g_gamma_tables.srgb_to_linear / g_gamma_tables.linear_to_srgb
        // 逐值互逆，已验证 0..255 全位级一致），故结果数学上等价于直接写入 sRGB 颜色 c，
        // 跳过 9 次 gamma LUT 往返。
        // 与旧实现位级一致，且对渐变/不透明填充/文字等 opaque 绘制普遍提速。
        if (c.a == 255) {
            pixels_[i + 0] = c.r;
            pixels_[i + 1] = c.g;
            pixels_[i + 2] = c.b;
            pixels_[i + 3] = 255;
            return;
        }
        if (c.a == 0) {
            // 全透明源不落墨：旧口径做一次恒等混合并写 A=255，会把离屏缓冲里的半透明像素拍成
            // 不透明（主画布 A 恒为 255、RGB 恒等往返，此分支逐位不变）。
            return;
        }
        const float a = c.a / 255.0F;
        std::uint8_t *p = &pixels_[i];
        if (p[3] == 0) {
            // 透明目标：直 alpha 落墨（源色原值 + 量化 alpha），与 blend_glyph_on_transparent
            // 同口径——半透明源落透明底不得与黑底混黑后写 A=255。
            p[0] = c.r;
            p[1] = c.g;
            p[2] = c.b;
            p[3] = c.a;
            return;
        }
        if (p[3] != 255) {
            // 半透明目标：直 alpha straight-over（既有半透明层不被拍成不透明）。
            blend_straight_over_pixel(p, c.r, c.g, c.b, a, a, a);
            return;
        }
        // coverage == 1.0，直接 source-over 混合（在线性光空间进行，避免 sRGB 空间
        // 线性 alpha 造成的半透明边缘发暗/文字发虚）。
        blend_srgb_over_region(p, c.r, c.g, c.b, a, a, a, 1);
        return;
    }
    // 慢路径：圆角裁剪（SDF 覆盖度 0..1 抗锯齿）
    float cov = 1.0F;
    for (const ClipRegion &cr : clip_stack_) {
        cov *= cr.coverage(static_cast<float>(x), static_cast<float>(y));
    }
    if (cov <= 0.0F) {
        return;  // 被裁剪区域外（含圆角硬边）
    }
    c.a = static_cast<std::uint8_t>(std::max(0.0, std::min(255.0, static_cast<double>(c.a) * cov)));
    if (c.a == 0) {
        return;  // 覆盖度极小量化为 0：不落墨（旧口径近恒等混合 + 写 A=255；主画布逐位不变）
    }
    const float a = c.a / 255.0F;
    if (pixels_[i + 3] == 0) {
        // 透明目标：直 alpha 落墨（源色原值 + 量化 alpha），同 fast path 口径。
        pixels_[i + 0] = c.r;
        pixels_[i + 1] = c.g;
        pixels_[i + 2] = c.b;
        pixels_[i + 3] = c.a;
        return;
    }
    if (pixels_[i + 3] != 255) {
        // 半透明目标：直 alpha straight-over。
        blend_straight_over_pixel(&pixels_[i], c.r, c.g, c.b, a, a, a);
        return;
    }
    pixels_[i + 0] = blend_srgb_over(pixels_[i + 0], c.r, a);
    pixels_[i + 1] = blend_srgb_over(pixels_[i + 1], c.g, a);
    pixels_[i + 2] = blend_srgb_over(pixels_[i + 2], c.b, a);
    pixels_[i + 3] = 255;
}

auto Painter::blend_subpixel(int x, int y, Color c, std::uint8_t cr, std::uint8_t cg, std::uint8_t cb) -> void {
    // 同 set_pixel：裁剪交集缓存一次判界（含画布范围与全部矩形裁剪）。
    if (x < clip_x0_ || y < clip_y0_ || x > clip_x1_ || y > clip_y1_) {
        return;
    }
    float cov = 1.0F;
    if (has_rounded_clip_) {
        // 慢路径：圆角裁剪 SDF 覆盖度
        for (const ClipRegion &cr2 : clip_stack_) {
            cov *= cr2.coverage(static_cast<float>(x), static_cast<float>(y));
        }
        if (cov <= 0.0F) {
            return;
        }
    }
    cov *= global_alpha_;
    const float fr = (cr / 255.0F) * cov;
    const float fg = (cg / 255.0F) * cov;
    const float fb = (cb / 255.0F) * cov;
    const std::size_t i =
        ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)) * 4U;
    std::uint8_t *p = &pixels_[i];
    // 透明目标（离屏缓冲清零基底）走直 alpha 落墨：见 blend_glyph_on_transparent。
    if (p[3] == 0) {
        blend_glyph_on_transparent(p, c.r, c.g, c.b, fr, fg, fb);
        return;
    }
    if (p[3] != 255) {
        // 半透明目标：直 alpha straight-over（既有半透明层不被拍成不透明）。
        blend_straight_over_pixel(p, c.r, c.g, c.b, fr, fg, fb);
        return;
    }
    blend_srgb_over_region(p, c.r, c.g, c.b, fr, fg, fb, 1);
}

auto Painter::blend_subpixel_span(int x0, int y, Color c, const std::uint8_t *src, int n, bool lcd, float src_alpha)
    -> void {
    // 单行是整块的特例（行步长 = 本行字节数）；两条入口共用同一实现，口径由构造保证。
    blend_subpixel_block(x0, y, c, src, n, 1, lcd ? n * 3 : n, lcd, src_alpha);
}

auto Painter::blend_subpixel_block(int x0, int y0, Color c, const std::uint8_t *src, int w, int h, int pitch, bool lcd,
                                   float src_alpha) -> void {
    if (w <= 0 || h <= 0) {
        return;
    }
    init_gamma_tables();  // 整块入口一次（逐像素回退亦复用同一份表）
    const auto blend_pixel_at = [&](int row, int x) {
        const int py = y0 + row;
        const std::uint8_t *prow = src + (static_cast<std::size_t>(row) * static_cast<std::size_t>(pitch));
        const int k = x - x0;
        if (lcd) {
            blend_subpixel(x, py, c, prow[(k * 3) + 0], prow[(k * 3) + 1], prow[(k * 3) + 2]);
        } else {
            blend_subpixel(x, py, c, prow[k], prow[k], prow[k]);
        }
    };
    // 逐像素回退：录制态语义不同不能批量；圆角裁剪下若源 alpha 归一因子不为 1，
    // 批量公式（global_alpha_ × src_alpha）与 blend_subpixel（只乘 global_alpha_）不等价。
    if (is_recording() || (has_rounded_clip_ && src_alpha != 1.0F)) {
        for (int row = 0; row < h; ++row) {
            for (int x = 0; x < w; ++x) {
                blend_pixel_at(row, x0 + x);
            }
        }
        return;
    }
    // 行的取舍（画布边界与矩形裁剪）与逐行调用时每行的提前返回等价，先一次算完。
    // 必须先按 y 判否：整行落在任一裁剪矩形之外时直接跳过。
    // 【修复】此前只裁剪 X、漏裁 Y —— 部分脏区帧的裁剪矩形不含本行 y 时，背景 fill_rect
    // 被正确裁掉（不重绘背景）而文字仍逐行写出，导致同一字形每帧往上一帧的墨迹上再混合，
    // 墨量累积 → 文字逐帧变粗、边缘发糙（表现为「过一会儿开始锯齿/发虚」），约 1~2s 饱和。
    // 取整约定与 blend_subpixel 慢路径一致：下边界 ceil、上边界 floor。
    int row_lo = std::max(0, -y0);
    int row_hi = std::min(h - 1, height_ - 1 - y0);
    for (const ClipRegion &cr2 : clip_stack_) {
        const int cy0 = static_cast<int>(std::ceil(cr2.rect.origin.y));
        const int cy1 = static_cast<int>(std::floor(cr2.rect.bottom()));
        row_lo = std::max(row_lo, cy0 - y0);
        row_hi = std::min(row_hi, cy1 - y0);
    }
    if (row_lo > row_hi) {
        return;
    }
    // 纯矩形裁剪栈：求 x 区间与全部裁剪矩形 + 屏幕边界的交集（只算一次，不必逐像素遍历）。
    int x_lo = x0;
    int x_hi = x0 + w - 1;
    for (const ClipRegion &cr2 : clip_stack_) {
        const int cx0 = static_cast<int>(std::ceil(cr2.rect.origin.x));
        const int cx1 = static_cast<int>(std::floor(cr2.rect.right()));
        x_lo = std::max(cx0, x_lo);
        x_hi = std::min(cx1, x_hi);
    }
    x_lo = std::max(x_lo, 0);
    x_hi = std::min(x_hi, width_ - 1);
    if (x_lo > x_hi) {
        return;
    }
    // 源色线性光（整段恒定，逐像素仅查一次，省去每像素 3 次 srgb_to_linear 查表）。
    const float sr_lin[3] = {g_gamma_tables.srgb_to_linear[c.r], g_gamma_tables.srgb_to_linear[c.g],
                             g_gamma_tables.srgb_to_linear[c.b]};
    const float cov = static_cast<float>(global_alpha_) * src_alpha;
    // 当前行的位图指针与目标行基址逐行推进：块入口只算一次，逐行复用同一份常量。
    const std::uint8_t *row_src = src;
    std::size_t row_base = static_cast<std::size_t>(y0) * static_cast<std::size_t>(width_);
    // 行内区间批量混合：coverage 恒为 1 时与逐像素 blend_subpixel 逐位一致
    // （同一 gamma-correct source-over 公式，A 通道同样写 255）。
    // skip_zero 仅用于纯矩形裁剪路径，保持其原有的「零覆盖不写」行为。
    const auto blend_range = [&](int lo, int hi, bool skip_zero) {
        // 源不透明（cov == 1）时，覆盖率字节的两个端点可退化，且与逐像素 blend_subpixel 逐位等价：
        //  - 0 覆盖：混合结果恒等于目标像素本身（linear_to_srgb ∘ srgb_to_linear 对 8 位分量恒等，
        //    0..255 穷举 0 失配），RGB 写入恒等，只有 A 通道的 255 写入可观测；
        //  - 255 覆盖：即同一伽马往返后的源色本身，可直接覆写。
        // 文字光栅里零覆盖像素常占字形包围盒一半以上，省掉它们每像素的 6 次查表与 6 次浮点运算；
        // 满覆盖的笔画芯部同样省掉往返。像素输出不变。
        if (cov == 1.0F) {
            for (int x = lo; x <= hi; ++x) {
                const int k = x - x0;
                const std::uint8_t cr = lcd ? row_src[(k * 3) + 0] : row_src[k];
                const std::uint8_t cg = lcd ? row_src[(k * 3) + 1] : row_src[k];
                const std::uint8_t cb = lcd ? row_src[(k * 3) + 2] : row_src[k];
                std::uint8_t *p = &pixels_[(row_base + static_cast<std::size_t>(x)) * 4U];
                if (cr == 0 && cg == 0 && cb == 0) {
                    // 零覆盖不落墨：透明/半透明目标保持原样；不透明目标维持旧口径「零覆盖只可能
                    // 改写 A」——而 A 本就是 255，跳过即逐位等价。
                    if (p[3] == 255 && !skip_zero) {
                        p[3] = 255;
                    }
                    continue;
                }
                if (cr == 255 && cg == 255 && cb == 255) {
                    p[0] = c.r;
                    p[1] = c.g;
                    p[2] = c.b;
                    p[3] = 255;
                    continue;
                }
                if (p[3] == 0) {
                    // 透明目标：直 alpha 落墨（写源色 + 覆盖度），见 blend_glyph_on_transparent。
                    blend_glyph_on_transparent(p, c.r, c.g, c.b, cr / 255.0F, cg / 255.0F, cb / 255.0F);
                    continue;
                }
                if (p[3] != 255) {
                    // 半透明目标：直 alpha straight-over，见 blend_straight_over_pixel。
                    blend_straight_over_pixel(p, c.r, c.g, c.b, cr / 255.0F, cg / 255.0F, cb / 255.0F);
                    continue;
                }
                const float fr = cr / 255.0F;
                const float fg = cg / 255.0F;
                const float fb = cb / 255.0F;
                p[0] = linear_to_srgb((sr_lin[0] * fr) + (g_gamma_tables.srgb_to_linear[p[0]] * (1.0F - fr)));
                p[1] = linear_to_srgb((sr_lin[1] * fg) + (g_gamma_tables.srgb_to_linear[p[1]] * (1.0F - fg)));
                p[2] = linear_to_srgb((sr_lin[2] * fb) + (g_gamma_tables.srgb_to_linear[p[2]] * (1.0F - fb)));
                p[3] = 255;
            }
            return;
        }
        for (int x = lo; x <= hi; ++x) {
            const int k = x - x0;
            const std::uint8_t cr = lcd ? row_src[(k * 3) + 0] : row_src[k];
            const std::uint8_t cg = lcd ? row_src[(k * 3) + 1] : row_src[k];
            const std::uint8_t cb = lcd ? row_src[(k * 3) + 2] : row_src[k];
            const float fr = (cr / 255.0F) * cov;
            const float fg = (cg / 255.0F) * cov;
            const float fb = (cb / 255.0F) * cov;
            if (skip_zero && fr <= 0.0F && fg <= 0.0F && fb <= 0.0F) {
                continue;  // 零覆盖像素跳过（等同原 blend_subpixel 的 continue）
            }
            const std::size_t i = (row_base + static_cast<std::size_t>(x)) * 4U;
            std::uint8_t *p = &pixels_[i];
            if (p[3] == 0) {
                // 透明目标：直 alpha 落墨（写源色 + 覆盖度），见 blend_glyph_on_transparent。
                blend_glyph_on_transparent(p, c.r, c.g, c.b, fr, fg, fb);
                continue;
            }
            if (p[3] != 255) {
                // 半透明目标：直 alpha straight-over，见 blend_straight_over_pixel。
                blend_straight_over_pixel(p, c.r, c.g, c.b, fr, fg, fb);
                continue;
            }
            // gamma-correct source-over（逐位等价于 blend_srgb_over），已验证与旧实现位级一致。
            p[0] = linear_to_srgb((sr_lin[0] * fr) + (g_gamma_tables.srgb_to_linear[p[0]] * (1.0F - fr)));
            p[1] = linear_to_srgb((sr_lin[1] * fg) + (g_gamma_tables.srgb_to_linear[p[1]] * (1.0F - fg)));
            p[2] = linear_to_srgb((sr_lin[2] * fb) + (g_gamma_tables.srgb_to_linear[p[2]] * (1.0F - fb)));
            p[3] = 255;
        }
    };
    if (!has_rounded_clip_) {
        for (int row = row_lo; row <= row_hi; ++row) {
            row_src = src + (static_cast<std::size_t>(row) * static_cast<std::size_t>(pitch));
            row_base = static_cast<std::size_t>(y0 + row) * static_cast<std::size_t>(width_);
            blend_range(x_lo, x_hi, true);
        }
        return;
    }
    // 圆角裁剪：逐行求 coverage 恒为 1 的列区间（多个圆角裁剪取交集），区间内走同一批量混合，
    // 只有圆弧过渡列继续逐像素 SDF 回退。端点再用与逐像素回退完全相同的 coverage() 复核，
    // 确保区间内每个裁剪的覆盖度恰为 1，批量结果与逐像素结果逐位一致。
    for (int row = row_lo; row <= row_hi; ++row) {
        const int y = y0 + row;
        row_src = src + (static_cast<std::size_t>(row) * static_cast<std::size_t>(pitch));
        row_base = static_cast<std::size_t>(y) * static_cast<std::size_t>(width_);
        int safe_lo = x_lo;
        int safe_hi = x_hi;
        for (const ClipRegion &cr2 : clip_stack_) {
            if (cr2.rounded && cr2.radius > 0.0F) {
                const auto [fx0, fx1] = rounded_full_x_range(cr2, y, cr2.anti_alias ? -0.5F : 0.0F);
                safe_lo = std::max(safe_lo, fx0);
                safe_hi = std::min(safe_hi, fx1 - 1);
            }
        }
        const auto covers_fully = [&](int x) {
            float v = 1.0F;
            for (const ClipRegion &cr2 : clip_stack_) {
                v *= cr2.coverage(static_cast<float>(x), static_cast<float>(y));
            }
            return v == 1.0F;
        };
        while (safe_lo <= safe_hi && !covers_fully(safe_lo)) {
            ++safe_lo;
        }
        while (safe_lo <= safe_hi && !covers_fully(safe_hi)) {
            --safe_hi;
        }
        if (safe_lo <= safe_hi) {
            blend_range(safe_lo, safe_hi, false);
            for (int x = x_lo; x < safe_lo; ++x) {
                blend_pixel_at(row, x);
            }
            for (int x = safe_hi + 1; x <= x_hi; ++x) {
                blend_pixel_at(row, x);
            }
            continue;
        }
        for (int x = x_lo; x <= x_hi; ++x) {
            blend_pixel_at(row, x);
        }
    }
}

auto Painter::blend_color_block(int x0, int y0, const std::uint8_t *src, int w, int h, int pitch) -> void {
    if (w <= 0 || h <= 0 || src == nullptr) {
        return;
    }
    init_gamma_tables();  // 与覆盖度路径共用同一份表：混合统一在 sRGB 解码后的线性空间进行
    for (int row = 0; row < h; ++row) {
        const int y = y0 + row;
        if (y < clip_y0_ || y > clip_y1_) {
            continue;
        }
        const std::uint8_t *prow = src + (static_cast<std::size_t>(row) * static_cast<std::size_t>(pitch));
        for (int col = 0; col < w; ++col) {
            const int x = x0 + col;
            if (x < clip_x0_ || x > clip_x1_) {
                continue;
            }
            const std::uint8_t *px = prow + (static_cast<std::size_t>(col) * 4U);
            const std::uint8_t sa = px[3];
            if (sa == 0) {
                continue;  // 预乘源：alpha 为 0 即完全透明（加速度上「整像素全零」占多数）
            }
            float cov = 1.0F;
            if (has_rounded_clip_) {
                for (const ClipRegion &cr2 : clip_stack_) {
                    cov *= cr2.coverage(static_cast<float>(x), static_cast<float>(y));
                }
                if (cov <= 0.0F) {
                    continue;
                }
            }
            cov *= global_alpha_;
            // FreeType 的彩色位图是**预乘** BGRA（实测所有通道恒 <= alpha）。反预乘出源色，
            // 再交给与文本同一个 sRGB 内核：`lerp(dst, src, a)` 在线性空间里正是预乘源的
            // `dst·(1-a) + src_premult`。逐像素调用（n=1）是因为每个像素的源色都不同，
            // 覆盖度路径那套「整块同色 + 批量混合」在这里不成立。
            const float inv = 255.0F / static_cast<float>(sa);
            const auto unpremultiply = [inv](std::uint8_t v) -> std::uint8_t {
                const float t = static_cast<float>(v) * inv;
                return static_cast<std::uint8_t>(t > 255.0F ? 255.0F : (t + 0.5F));
            };
            const std::uint8_t sr = unpremultiply(px[2]);
            const std::uint8_t sg = unpremultiply(px[1]);
            const std::uint8_t sb = unpremultiply(px[0]);
            const float a = (static_cast<float>(sa) / 255.0F) * cov;
            const std::size_t i =
                ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)) * 4U;
            std::uint8_t *p = &pixels_[i];
            if (p[3] == 0) {
                // 透明目标：直 alpha 落墨（写源色 + 覆盖度），见 blend_glyph_on_transparent。
                blend_glyph_on_transparent(p, sr, sg, sb, a, a, a);
                continue;
            }
            if (p[3] != 255) {
                // 半透明目标：直 alpha straight-over，见 blend_straight_over_pixel。
                blend_straight_over_pixel(p, sr, sg, sb, a, a, a);
                continue;
            }
            blend_srgb_over_region(p, sr, sg, sb, a, a, a, 1);
        }
    }
}

namespace detail {
auto GlyphBlitAccess::blend_block(Painter &painter, int x0, int y0, Color c, const std::uint8_t *src, int w, int h,
                                  int pitch, bool lcd, float src_alpha) -> void {
    painter.blend_subpixel_block(x0, y0, c, src, w, h, pitch, lcd, src_alpha);
}

auto GlyphBlitAccess::blend_color_block(Painter &painter, int x0, int y0, const std::uint8_t *src, int w, int h,
                                        int pitch) -> void {
    painter.blend_color_block(x0, y0, src, w, h, pitch);
}
}  // namespace detail

auto Painter::set_alpha(double a) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::SetAlpha;
        cmd.alpha = (a < 0.0) ? 0.0 : (a > 1.0 ? 1.0 : a);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    global_alpha_ = (a < 0.0) ? 0.0 : (a > 1.0 ? 1.0 : a);
}

// ---- GPU 层缓存命令（仅录制模式；Direct 模式 no-op——软件直绘走 paint_cache_ 位图路径）----

auto Painter::begin_layer(std::uint64_t key, const Size &size) const -> void {
    if (!is_recording()) {
        return;
    }
    DrawCmd cmd;
    cmd.kind = CmdKind::BeginLayer;
    cmd.bounds = Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = size};
    cmd.aux_key = key;
    recording_stack_.back()->push_cmd(cmd);
}

auto Painter::end_layer() const -> void {
    if (!is_recording()) {
        return;
    }
    DrawCmd cmd;
    cmd.kind = CmdKind::EndLayer;
    recording_stack_.back()->push_cmd(cmd);
}

auto Painter::draw_layer(std::uint64_t key, const Matrix2D &matrix, float src_scale) const -> void {
    if (!is_recording()) {
        return;
    }
    DrawCmd cmd;
    cmd.kind = CmdKind::DrawLayer;
    cmd.aux_key = key;
    cmd.matrix_idx = recording_stack_.back()->add_matrix(matrix);
    cmd.composite_scale = src_scale;
    recording_stack_.back()->push_cmd(cmd);
}

auto Painter::composite(const Painter &src, const Matrix2D &matrix) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Composite;
        cmd.matrix_idx = recording_stack_.back()->add_matrix(matrix);
        cmd.composite_scale = src.scale_;
        // to_image() 是本次调用的临时产物：走移动版入池，省掉整帧缓冲的第二份拷贝。
        cmd.image_idx = recording_stack_.back()->add_image(src.to_image());
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (width_ <= 0 || height_ <= 0 || src.width() <= 0 || src.height() <= 0) {
        return;
    }
    composite_pixels(src.pixels_.data(), src.width(), src.height(), src.scale_, matrix);
}

// NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): 只接管成员 pixels_
auto Painter::composite(Painter &&src, const Matrix2D &matrix) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Composite;
        cmd.matrix_idx = recording_stack_.back()->add_matrix(matrix);
        cmd.composite_scale = src.scale_;
        // 先按源尺寸/缩放构造快照，再把像素缓冲整体移动入池：与 to_image() 的临时产物
        // 同语义，但省掉一次整帧拷贝。src 在合成后不再使用，掏空其缓冲是安全的。
        Image img;
        img.width = src.width_;
        img.height = src.height_;
        // 只接管像素缓冲（整对象 move 会连矩阵/裁剪栈一起搬，既无必要也会提前掏空 src）。
        img.pixels = std::move(src.pixels_);
        cmd.image_idx = recording_stack_.back()->add_image(std::move(img));
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (width_ <= 0 || height_ <= 0 || src.width() <= 0 || src.height() <= 0) {
        return;
    }
    composite_pixels(src.pixels_.data(), src.width(), src.height(), src.scale_, matrix);
}

auto Painter::composite(const Image &src, const Matrix2D &matrix, float src_scale) -> void {
    // 录制态：缓存 DL（含 cache_layer 位图 / 像素缓存）回放进祖先录制时，必须把该合成
    // 重新录为 Composite 命令而非就地执行——否则祖先 DL 不含本合成，回放时子树像素缺失
    // （GridView 的 AppCell 像素缓存表现为单元格整体透明）。
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Composite;
        cmd.matrix_idx = recording_stack_.back()->add_matrix(matrix);
        cmd.composite_scale = src_scale;
        cmd.image_idx = recording_stack_.back()->add_image(src);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (width_ <= 0 || height_ <= 0 || src.width <= 0 || src.height <= 0) {
        return;
    }
    // 同 draw_image：composite_pixels 按 width/height 索引裸指针，
    // 故须先确认缓冲确实覆盖 width*height*4，否则声明尺寸虚高的 Image 会导致越界读。
    if (static_cast<std::uint64_t>(src.pixels.size()) <
        static_cast<std::uint64_t>(src.width) * static_cast<std::uint64_t>(src.height) * 4U) {
        return;
    }
    composite_pixels(src.pixels.data(), src.width, src.height, src_scale, matrix);
}

auto Painter::to_image() const -> Image {
    Image img;
    img.width = width_;
    img.height = height_;
    img.pixels = pixels_;  // 拷贝设备像素缓冲
    return img;
}

namespace {
/// @brief 单像素合成：判定次序与写出口径同 `composite_pixels` 可分离快路径内联分支逐字相同。
/// @param dp 目标像素首字节。
/// @param sp 源像素首字节。
auto composite_one_pixel(std::uint8_t *dp, const std::uint8_t *sp) -> void {
    const std::uint8_t sa = sp[3];
    if (sa == 0) {
        return;  // 与慢路径的 c.a > 0 判据一致（全透明源不写目标）
    }
    if (sa == 255) {
        // 与 set_pixel 的不透明快路径一致：sRGB↔线性往返恒等，直接覆写。
        dp[0] = sp[0];
        dp[1] = sp[1];
        dp[2] = sp[2];
        dp[3] = 255;
        return;
    }
    if (dp[3] == 0) {
        // 透明目标：直 alpha 落墨（源色与源 alpha 原样写入），与 blend_glyph_on_transparent
        // 同口径——否则缓冲半透明像素会与清零黑底二次混黑、并落成不透明（Scroll 缓冲内
        // 文字滚入透明视口时表现为断续黑描边）。不透明目标维持既有混合基线。
        dp[0] = sp[0];
        dp[1] = sp[1];
        dp[2] = sp[2];
        dp[3] = sa;
        return;
    }
    const float a = static_cast<float>(sa) / 255.0F;
    if (dp[3] != 255) {
        // 半透明目标：直 alpha straight-over（既有半透明层不被拍成不透明）。
        blend_straight_over_pixel(dp, sp[0], sp[1], sp[2], a, a, a);
        return;
    }
    blend_srgb_over_region(dp, sp[0], sp[1], sp[2], a, a, a, 1);
}

/// @brief 连续源行整段合成：按 8 像素一组判 alpha 齐一，齐一即整组搬运 / 跳过，混合组回落逐像素。
/// @param drow 目标行首像素字节指针。
/// @param srow 源行首像素字节指针（与目标逐像素对齐的连续源段）。
/// @param n    段内像素数。
/// @note 目标与源不得重叠（与 composite_pixels 既有前提一致）。
auto composite_row_run(std::uint8_t *drow, const std::uint8_t *srow, int n) -> void {
    // 每组 8 像素 = 32 字节 = 4 个字（每字 2 像素）。alpha 槽位掩码由字节序列按本机字节序
    // 合成，不做字节序假设；整组判定只需 4 次整字载入 + 掩码与 / 或，取代 8 次逐字节取 alpha。
    static constexpr std::array<std::uint8_t, 8> AURORA_ALPHA_SLOTS{0U, 0U, 0U, 0xFFU, 0U, 0U, 0U, 0xFFU};
    constexpr std::uint64_t alpha_mask = std::bit_cast<std::uint64_t>(AURORA_ALPHA_SLOTS);
    int i = 0;
    for (; i + 8 <= n; i += 8) {
        const std::uint8_t *sp = srow + (static_cast<std::size_t>(i) * 4U);
        std::uint64_t w0 = 0;
        std::uint64_t w1 = 0;
        std::uint64_t w2 = 0;
        std::uint64_t w3 = 0;
        std::memcpy(&w0, sp, 8U);
        std::memcpy(&w1, sp + 8, 8U);
        std::memcpy(&w2, sp + 16, 8U);
        std::memcpy(&w3, sp + 24, 8U);
        const std::uint64_t a0 = w0 & alpha_mask;
        const std::uint64_t a1 = w1 & alpha_mask;
        const std::uint64_t a2 = w2 & alpha_mask;
        const std::uint64_t a3 = w3 & alpha_mask;
        if ((a0 & a1 & a2 & a3) == alpha_mask) {
            std::memcpy(drow + (static_cast<std::size_t>(i) * 4U), sp, 32U);
            continue;
        }
        if ((a0 | a1 | a2 | a3) == 0U) {
            continue;
        }
        std::uint8_t *dp = drow + (static_cast<std::size_t>(i) * 4U);
        for (int k = 0; k < 8; ++k) {
            composite_one_pixel(dp + (static_cast<std::size_t>(k) * 4U), sp + (static_cast<std::size_t>(k) * 4U));
        }
    }
    for (; i < n; ++i) {
        composite_one_pixel(drow + (static_cast<std::size_t>(i) * 4U), srow + (static_cast<std::size_t>(i) * 4U));
    }
}
}  // namespace

auto Painter::composite_pixels(const std::uint8_t *spix, int sw, int sh, float sscale, const Matrix2D &matrix) -> void {
    detail::PaintTimer guard{&g_pt.composite};
    init_gamma_tables();
    const float lw = static_cast<float>(sw) / sscale;
    const float lh = static_cast<float>(sh) / sscale;

    // 源内容四角在逻辑空间的包围盒（物理像素），用于限定遍历范围。
    const Point corners[4] = {Point{.x = 0, .y = 0}, Point{.x = lw, .y = 0}, Point{.x = 0, .y = lh},
                              Point{.x = lw, .y = lh}};
    int minx = width_;
    int miny = height_;
    int maxx = 0;
    int maxy = 0;
    for (const auto corner : corners) {
        Point p = matrix.apply_to_point(corner);
        p.x *= scale_;
        p.y *= scale_;
        minx = std::min(minx, static_cast<int>(std::floor(p.x)));
        miny = std::min(miny, static_cast<int>(std::floor(p.y)));
        maxx = std::max(maxx, static_cast<int>(std::ceil(p.x)));
        maxy = std::max(maxy, static_cast<int>(std::ceil(p.y)));
    }
    minx = std::max(0, minx);
    miny = std::max(0, miny);
    maxx = std::min(width_ - 1, maxx);
    maxy = std::min(height_ - 1, maxy);
    {
        // 收缩进裁剪交集（半开→闭区间适配）：裁剪外像素 set_pixel 恒丢弃。
        int cx1 = maxx + 1;
        int cy1 = maxy + 1;
        if (!shrink_to_clips(minx, miny, cx1, cy1)) {
            return;
        }
        maxx = cx1 - 1;
        maxy = cy1 - 1;
    }
    if (maxx < minx || maxy < miny) {
        return;
    }

    const std::optional<Matrix2D> inv = matrix.inverse();
    if (!inv.has_value()) {
        return;  // 奇异矩阵把源图压成零面积：不绘制，也不用单位矩阵替代
    }

    // ---- 可分离仿射 + 同 scale 快路径（纯平移 / 非均匀缩放 / 翻转及其复合）----
    // 输入矩阵的 m12、m21 恰为 0 时逆变换同样可分离（逆矩阵同名分量为 0），故 lp.x 只依赖
    // x、lp.y 只依赖 y：把慢路径的逐像素映射预计算为两张一维映射表——表项用与慢路径**逐字相同**
    // 的浮点表达式求得，故结果逐位一致（无需假设 (x+0.5)/s*s 往返无舍入）。
    // 内层随之退化为「查表 + 连续内存扫描」：滚动容器每帧离屏 blit 走纯平移分支，缩放 / 翻转
    // 动画走对角分量非 1 的分支（此前一律落慢路径，实测单像素成本差一个数量级）。
    // 前置条件：范围已收缩进裁剪交集（shrink_to_clips 与 set_pixel 的矩形裁剪判据逐字一致，
    // 故区间内像素必然通过裁剪）；圆角裁剪按 SDF 覆盖度加权、global_alpha<1 需按像素乘 alpha，
    // 二者 set_pixel 另有语义，保守回退慢路径。
    if (matrix.m12 == 0.0F && matrix.m21 == 0.0F && sscale == scale_ && !has_rounded_clip_ && global_alpha_ == 1.0) {
        // 单线程 UI 每帧复用，避免逐帧分配（表长 = 目标遍历宽/高，量级为视口尺寸）。
        thread_local std::vector<int> sx_map;
        thread_local std::vector<int> sy_map;
        sx_map.resize(static_cast<std::size_t>(maxx) - static_cast<std::size_t>(minx) + 1U);
        sy_map.resize(static_cast<std::size_t>(maxy) - static_cast<std::size_t>(miny) + 1U);
        for (int x = minx; x <= maxx; ++x) {
            const Point lp = inv->apply_to_point(Point{.x = (x + 0.5F) / scale_, .y = 0.0F});
            sx_map[static_cast<std::size_t>(x - minx)] =
                (lp.x >= 0.0F && lp.x < lw) ? static_cast<int>(std::floor(lp.x * sscale)) : -1;
        }
        for (int y = miny; y <= maxy; ++y) {
            const Point lp = inv->apply_to_point(Point{.x = 0.0F, .y = (y + 0.5F) / scale_});
            sy_map[static_cast<std::size_t>(y - miny)] =
                (lp.y >= 0.0F && lp.y < lh) ? static_cast<int>(std::floor(lp.y * sscale)) : -1;
        }
        // 有效列为连续区间：先收缩掉两端越界列，省去内层的逐像素判断。
        int vx0 = minx;
        int vx1 = maxx;
        while (vx0 <= vx1 && sx_map[static_cast<std::size_t>(vx0 - minx)] < 0) {
            ++vx0;
        }
        while (vx1 >= vx0 && sx_map[static_cast<std::size_t>(vx1 - minx)] < 0) {
            --vx1;
        }
        // 有效列区间内映射是否为步长 +1 的连续源段（纯平移恒真）：是则整行按段处理，
        // 源行与目标行都连续，可整块搬运 alpha 齐一的 8 像素组。
        bool row_contiguous = vx1 >= vx0;
        for (int x = vx0; row_contiguous && x < vx1; ++x) {
            row_contiguous =
                sx_map[static_cast<std::size_t>(x - minx) + 1U] == sx_map[static_cast<std::size_t>(x - minx)] + 1;
        }
        const int run_sx0 = row_contiguous ? sx_map[static_cast<std::size_t>(vx0 - minx)] : 0;
        const int run_n = row_contiguous ? (vx1 - vx0 + 1) : 0;
        const std::size_t dst_stride = static_cast<std::size_t>(width_) * 4U;
        const std::size_t src_stride = static_cast<std::size_t>(sw) * 4U;
        for (int y = miny; y <= maxy; ++y) {
            const int sy = sy_map[static_cast<std::size_t>(y - miny)];
            if (sy < 0) {
                continue;
            }
            const std::uint8_t *srow = spix + (static_cast<std::size_t>(sy) * src_stride);
            std::uint8_t *drow = pixels_.data() + (static_cast<std::size_t>(y) * dst_stride);
            if (row_contiguous) {
                composite_row_run(drow + (static_cast<std::size_t>(vx0) * 4U),
                                  srow + (static_cast<std::size_t>(run_sx0) * 4U), run_n);
                continue;
            }
            for (int x = vx0; x <= vx1; ++x) {
                const int sx = sx_map[static_cast<std::size_t>(x - minx)];
                if (sx < 0) {
                    continue;
                }
                composite_one_pixel(drow + (static_cast<std::size_t>(x) * 4U),
                                    srow + (static_cast<std::size_t>(sx) * 4U));
            }
        }
        return;
    }

    // ---- 一般仿射（旋转 / 斜切）：逐像素映射 ----
    // 与旧实现逐位一致：坐标表达式与 `apply_to_point` / `set_pixel` 的分支次序逐字相同，
    // 只把可安全提升的量提出循环——列中心 x 及其两个线性乘项每次调用算一遍（旧实现每行每像素
    // 一次除法 + 两次乘法），行中心 y 与它的两个乘项每行一遍。不改成增量累加：浮点结合律差异会
    // 让边缘像素跳 1 格。暂存布局：[0, cols) 为 `inv->m11 * xc`，[cols, 2·cols) 为 `inv->m21 * xc`。
    const std::size_t cols = static_cast<std::size_t>(maxx) - static_cast<std::size_t>(minx) + 1U;
    composite_x_.resize(cols * 2U);
    float *const prod_x = composite_x_.data();
    float *const prod_y = composite_x_.data() + cols;
    for (int x = minx; x <= maxx; ++x) {
        const float xc = (x + 0.5F) / scale_;
        const std::size_t i = static_cast<std::size_t>(x - minx);
        prod_x[i] = inv->m11 * xc;
        prod_y[i] = inv->m21 * xc;
    }
    const bool inline_write = !has_rounded_clip_;  // 有圆角裁剪时仍由 set_pixel 施加 SDF 覆盖度
    // `global_alpha == 1` 时 `quantize_global_alpha` 是恒等（lround(a) 夹取后仍是 a），
    // 直接取源 alpha，省掉逐像素的 float→double 提升与 lround。谓词不变量，分支可预测。
    const bool ga_one = inline_write && global_alpha_ == 1.0;
    const std::size_t dst_stride = static_cast<std::size_t>(width_) * 4U;
    for (int y = miny; y <= maxy; ++y) {
        const float yc = (y + 0.5F) / scale_;
        const float row_x = inv->m12 * yc;
        const float row_y = inv->m22 * yc;
        std::uint8_t *drow = pixels_.data() + (static_cast<std::size_t>(y) * dst_stride);
        for (int x = minx; x <= maxx; ++x) {
            const std::size_t i = static_cast<std::size_t>(x - minx);
            const float lpx = prod_x[i] + row_x + inv->tx;
            const float lpy = prod_y[i] + row_y + inv->ty;
            // 与旧实现同序：先判界（NaN 落到「不写」一侧）再取样。
            if (lpx >= 0.0F && lpx < lw && lpy >= 0.0F && lpy < lh) {
                const int sx = floor_to_int(lpx * sscale);
                const int sy = floor_to_int(lpy * sscale);
                const std::size_t si =
                    ((static_cast<std::size_t>(sy) * static_cast<std::size_t>(sw)) + static_cast<std::size_t>(sx)) * 4U;
                const std::uint8_t *sp = spix + si;
                if (sp[3] != 0) {
                    // 与 set_pixel 的 c.a > 0 判据一致（全透明源不写目标）
                    if (!inline_write) {
                        set_pixel(x, y, Color{sp[0], sp[1], sp[2], sp[3]});
                    } else {
                        // 内联 set_pixel 的无圆角分支：clips 已由 shrink_to_clips 收缩、coverage 恒 1，
                        // 先按唯一口径量化全局透明度，再走「a == 255 直写 / 否则线性光混合」。
                        std::uint8_t *dp = drow + (static_cast<std::size_t>(x) * 4U);
                        const std::uint8_t a = ga_one ? sp[3] : detail::quantize_global_alpha(sp[3], global_alpha_);
                        if (a == 0) {
                            continue;  // 量化后全透明（global_alpha<1）不落墨：旧口径恒等混合 + 写 A=255
                        }
                        if (a == 255) {
                            dp[0] = sp[0];
                            dp[1] = sp[1];
                            dp[2] = sp[2];
                            dp[3] = 255;
                        } else if (dp[3] == 0) {
                            // 透明目标：直 alpha 落墨，与 composite_one_pixel 同口径（否则缓冲半透明
                            // 像素与清零黑底二次混黑并落成不透明）。不透明目标维持既有混合基线。
                            dp[0] = sp[0];
                            dp[1] = sp[1];
                            dp[2] = sp[2];
                            dp[3] = a;
                        } else if (dp[3] != 255) {
                            // 半透明目标：直 alpha straight-over，与 composite_one_pixel 同口径。
                            const float af = static_cast<float>(a) / 255.0F;
                            blend_straight_over_pixel(dp, sp[0], sp[1], sp[2], af, af, af);
                        } else {
                            const float af = static_cast<float>(a) / 255.0F;
                            blend_srgb_over_region(dp, sp[0], sp[1], sp[2], af, af, af, 1);
                        }
                    }
                }
            }
        }
    }
}

// ---------- 渐变绘制 ----------

namespace {
/// 在色标数组中按 t∈[0,1] 线性插值 RGBA。
auto sample_gradient(const std::vector<Color> &colors, const std::vector<float> &stops, float t) -> Color {
    if (colors.empty()) {
        return Color{};
    }
    if (colors.size() == 1 || t <= 0.0F) {
        return colors.front();
    }
    if (t >= 1.0F) {
        return colors.back();
    }
    // 找到 t 所在的区间。colors/stops 由调用方传入，长度可能不一致（如反序列化的
    // DisplayList 或用户直接调用），故索引上界取两者较小值，避免 colors[i+1] 越界读。
    const std::size_t n = std::min(colors.size(), stops.size());
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (t >= stops[i] && t <= stops[i + 1]) {
            const float range = stops[i + 1] - stops[i];
            const float frac = (range > 0.0F) ? (t - stops[i]) / range : 0.0F;
            const Color &a = colors[i];
            const Color &b = colors[i + 1];
            return Color{
                static_cast<std::uint8_t>(a.r + ((b.r - a.r) * frac)),
                static_cast<std::uint8_t>(a.g + ((b.g - a.g) * frac)),
                static_cast<std::uint8_t>(a.b + ((b.b - a.b) * frac)),
                static_cast<std::uint8_t>(a.a + ((b.a - a.a) * frac)),
            };
        }
    }
    return colors.back();
}

/// 单调区间的分段采样：t 沿 x 单向推进时，色标区间索引只前进不回退，省去逐像素
/// sample_gradient 的线性搜索。与 sample_gradient 共用同一插值表达式与量化口径；
/// 仅当 stops 已规范化（非降、覆盖 [0,1]、colors/stops 等长）时调用，其余形态走回退。
struct GradientSpan {
    const std::vector<Color> *colors;
    const std::vector<float> *stops;
    std::size_t seg;
    bool increasing;

    /// @brief 从给定起始段号按 sample 的同一条件推进到 t 所属段（不改成员；供二分探针复用同一推进条件）。
    /// @param t 归一化位置（仅应在 0 < t < 1 时调用）。
    /// @param start 起始段号。
    /// @return t 所属段号。
    [[nodiscard]] auto locate_from(float t, std::size_t start) const -> std::size_t {
        const std::size_t n = stops->size();
        if (increasing) {
            while (start + 2U < n && t > (*stops)[start + 1U]) {
                ++start;
            }
        } else {
            while (start > 0U && t <= (*stops)[start]) {
                --start;
            }
        }
        return start;
    }

    /// @brief 按 sample 的同一条件推进色标段号并返回；仅在 0 < t < 1 时调用（饱和端点不推进）。
    auto locate(float t) -> std::size_t {
        seg = locate_from(t, seg);
        return seg;
    }

    auto sample(float t) -> Color {
        if (colors->size() == 1 || t <= 0.0F) {
            return colors->front();
        }
        if (t >= 1.0F) {
            return colors->back();
        }
        const std::size_t n = stops->size();
        if (increasing) {
            while (seg + 2U < n && t > (*stops)[seg + 1U]) {
                ++seg;
            }
        } else {
            while (seg > 0U && t <= (*stops)[seg]) {
                --seg;
            }
        }
        const float range = (*stops)[seg + 1U] - (*stops)[seg];
        const float frac = (range > 0.0F) ? (t - (*stops)[seg]) / range : 0.0F;
        const Color &a = (*colors)[seg];
        const Color &b = (*colors)[seg + 1U];
        return Color{
            static_cast<std::uint8_t>(a.r + ((b.r - a.r) * frac)),
            static_cast<std::uint8_t>(a.g + ((b.g - a.g) * frac)),
            static_cast<std::uint8_t>(a.b + ((b.b - a.b) * frac)),
            static_cast<std::uint8_t>(a.a + ((b.a - a.a) * frac)),
        };
    }
};
}  // namespace

auto Painter::draw_linear_gradient(const Rect &area, Point start, Point end, const std::vector<Color> &colors,
                                   const std::vector<float> &stops) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::LinearGradient;
        cmd.bounds = area;
        cmd.pt0 = start;
        cmd.pt1 = end;
        cmd.col_idx = recording_stack_.back()->add_colors(colors);
        cmd.flt_idx = recording_stack_.back()->add_floats(stops);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.gradient};
    init_gamma_tables();
    if (colors.empty() || stops.empty()) {
        return;
    }
    const Rect pr = scale_rect(area, scale_);
    int x0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.x)));
    int y0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.y)));
    int x1 = static_cast<int>(std::ceil(std::min(static_cast<float>(width_), pr.origin.x + pr.size.width)));
    int y1 = static_cast<int>(std::ceil(std::min(static_cast<float>(height_), pr.origin.y + pr.size.height)));
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;  // 裁剪外纯白扫
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(std::max(0, x1 - x0)) *
                                            static_cast<std::uint64_t>(std::max(0, y1 - y0)));

    // 渐变方向向量（物理像素空间）
    const float sx = start.x * scale_;
    const float sy = start.y * scale_;
    const float ex = end.x * scale_;
    const float ey = end.y * scale_;
    float dx = ex - sx;
    float dy = ey - sy;
    const float len_sq = (dx * dx) + (dy * dy);
    if (len_sq < 0.001F) {
        // 退化：方向为零，用首色填充
        fill_rect(area, colors.front());
        return;
    }
    const float inv_len_sq = 1.0F / len_sq;

    const bool fast = !has_rounded_clip_ && clip_stack_.empty();
    // SIMD 扫描线快路径：仅双色标 + 全不透明（a=255）且无任何裁剪时启用，与标量黄金逐位一致；
    // 其余回落「圆角/矩形裁剪感知」优化路径（见下），再不行才逐像素 set_pixel。
    const bool simd_grad = fast && colors.size() == 2 && stops.size() == 2 && colors[0].a == 255 && colors[1].a == 255;
    if (simd_grad) {
        for (int y = y0; y < y1; ++y) {
            std::uint8_t *row =
                pixels_.data() +
                (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) *
                 4U);
            const int w = x1 - x0;
            const std::uint8_t g0[4] = {colors[0].r, colors[0].g, colors[0].b, 255};
            const std::uint8_t g1[4] = {colors[1].r, colors[1].g, colors[1].b, 255};
            const float py = (static_cast<float>(y) - sy) * dy;
            gradient_linear_fill(row, x0, w, sx, py, dx, dy, inv_len_sq, g0, g1, stops[0], stops[1] - stops[0]);
        }
        return;
    }

    // 圆角/矩形裁剪感知优化路径（仿 fill_rect_slow_path）：预收集全部圆角裁剪的 coverage=1 阈值；
    // 逐行用 rounded_full_x_range 求全覆写 x 区间（多圆角裁剪取交集），区间内 coverage 恒为 1，
    // 直接 source-over（与 set_pixel 位级一致，跳过逐像素裁剪栈遍历 + SDF）；仅四角圆弧过渡带
    // 走 set_pixel 逐像素 coverage。banner 卡片渐变（圆角裁剪 + 每帧重绘）此前全走慢路径，此优化为主因。
    struct GradRoundedInfo {
        const ClipRegion *cr;
        float threshold;
    };
    // 常规裁剪栈（≤8 层圆角）走栈上定长缓冲，省掉每次渐变的一次 new/delete；
    // 仅在异常深的裁剪栈下才回落 vector。
    constexpr int grad_rounded_stack_cap = 8;
    std::array<GradRoundedInfo, static_cast<std::size_t>(grad_rounded_stack_cap)> grad_rounded_buf{};
    std::vector<GradRoundedInfo> grad_rounded_heap;
    int grad_rounded_n = 0;
    for (const ClipRegion &cr : clip_stack_) {
        if (cr.rounded && cr.radius > 0.0F) {
            const GradRoundedInfo info{.cr = &cr, .threshold = cr.anti_alias ? -0.5F : 0.0F};
            if (grad_rounded_n < grad_rounded_stack_cap) {
                grad_rounded_buf[static_cast<std::size_t>(grad_rounded_n)] = info;
            } else {
                if (grad_rounded_heap.empty()) {
                    grad_rounded_heap.assign(grad_rounded_buf.begin(), grad_rounded_buf.end());
                }
                grad_rounded_heap.push_back(info);
            }
            ++grad_rounded_n;
        }
    }
    const GradRoundedInfo *grad_rounded_infos =
        grad_rounded_heap.empty() ? grad_rounded_buf.data() : grad_rounded_heap.data();
    const int grad_rounded_count =
        grad_rounded_heap.empty() ? grad_rounded_n : static_cast<int>(grad_rounded_heap.size());
    // 过渡带写入：裁剪栈只有一项且就是圆角裁剪时（卡片 / 胶囊渐变的最常见形态），覆盖度乘积
    // 只有一项、像素下标与量化都不必再经 set_pixel 的判界与裁剪栈遍历。取整表达式、混合算式与
    // A 通道写 255 与 set_pixel 的圆角分支逐字相同（含 cov 截断后仍写 A = 255 的行为）。
    // 区间已由 shrink_to_clips 与画布范围收拢，行内像素必在裁剪矩形内，故判界可省。
    const ClipRegion *band_cr = (grad_rounded_count == 1 && clip_stack_.size() == 1) ? &clip_stack_.front() : nullptr;
    const auto put_band_pixel = [&](int x, int y, const Color &col) -> void {
        if (band_cr == nullptr) {
            set_pixel(x, y, col);
            return;
        }
        const float cov = band_cr->coverage(static_cast<float>(x), static_cast<float>(y));
        if (cov <= 0.0F) {
            return;
        }
        const auto base_a = detail::quantize_global_alpha(col.a, global_alpha_);
        const auto a8 = static_cast<std::uint8_t>(
            std::max(0.0, std::min(255.0, static_cast<double>(base_a) * static_cast<double>(cov))));
        const float a = static_cast<float>(a8) / 255.0F;
        std::uint8_t *px =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)) * 4U);
        px[0] = blend_srgb_over(px[0], col.r, a);
        px[1] = blend_srgb_over(px[1], col.g, a);
        px[2] = blend_srgb_over(px[2], col.b, a);
        px[3] = 255;
    };
    // 停止点规范化：仅当「本可走分段路径、唯独末个色标早于 1」时补一个终点色标（取尾色），
    // 让尾部平台区也走分段批量写入。补出的段两端同色，插值结果与 sample_gradient 的尾色
    // 回退逐位一致；首标晚于 0、乱序、色标与颜色长度不符等形态保持原逐像素采样，不改像素。
    std::vector<Color> normalized_colors;
    std::vector<float> normalized_stops;
    if (colors.size() == stops.size() && stops.size() >= 2 && stops.front() <= 0.0F && stops.back() < 1.0F &&
        std::ranges::is_sorted(stops)) {
        normalized_colors = colors;
        normalized_stops = stops;
        normalized_colors.push_back(colors.back());
        normalized_stops.push_back(1.0F);
    }
    const std::vector<Color> &gcolors = normalized_colors.empty() ? colors : normalized_colors;
    const std::vector<float> &gstops = normalized_stops.empty() ? stops : normalized_stops;
    // 多色标：stops 覆盖 [0,1] 且非降序时，t 在行内单调，当前色标区间可随 x 单向推进，
    // 免去逐像素 sample_gradient 的区间线性搜索；其余形态保持原逐像素采样。
    const std::size_t n_seg = std::min(gcolors.size(), gstops.size());
    bool segmented = gcolors.size() == gstops.size() && n_seg >= 2 && gstops.front() <= 0.0F && gstops.back() >= 1.0F;
    if (segmented) {
        for (std::size_t si = 1; si < n_seg; ++si) {
            if (gstops[si] < gstops[si - 1]) {
                segmented = false;
                break;
            }
        }
    }
    const auto ga = static_cast<float>(global_alpha_);  // 与 set_pixel 一致的全局透明度
    // 全局透明度恰为 1 时 quantize_global_alpha(a, 1.0) 恒等于 a（lround 对整数恒等且不越界），
    // 可省掉每像素一次 std::lround；其余取值仍走唯一口径函数，逐位不变。
    const bool ga_is_one = (global_alpha_ == 1.0);
    const auto quantize_or_identity = [ga_is_one, ga](std::uint8_t a) -> int {
        return ga_is_one ? static_cast<int>(a)
                         : static_cast<int>(detail::quantize_global_alpha(a, static_cast<double>(ga)));
    };
    // 分段批量写入的字节口径与「源不透明 + 全局透明度 1」完全一致（写 RGB + A=255），
    // 只有这时才能把本段内的连续像素交给 SIMD 批量落笔；否则保持逐像素混合。
    const bool opaque_store = ga_is_one && std::ranges::all_of(gcolors, [](const Color &c) { return c.a == 255; });
    // 分段批量宽度（运行时分发级别在进程内恒定，循环外取一次；×4 让一次调用处理四组向量，
    // 摊薄分发与首尾边界校验开销）。标量构建（宽度 1）不启用批量。
    const int grad_lane_w = detail::gradient_linear_lanes_width();
    const int batch_lanes = (opaque_store && grad_lane_w >= 4) ? (grad_lane_w * 4) : 0;
    for (int y = y0; y < y1; ++y) {
        std::uint8_t *row =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) * 4U);
        // 本行全覆写 x 区间 = 所有圆角裁剪各行全覆写范围的交集（无圆角裁剪时即 [x0,x1)）。
        int safe_x0 = x0;
        int safe_x1 = x1;
        for (int ci = 0; ci < grad_rounded_count; ++ci) {
            const GradRoundedInfo &ri = grad_rounded_infos[ci];
            const auto [fx0, fx1] = rounded_full_x_range(*ri.cr, y, ri.threshold);
            safe_x0 = std::max(safe_x0, fx0);
            safe_x1 = std::min(safe_x1, fx1);
        }
        if (safe_x0 >= safe_x1) {
            safe_x0 = safe_x1 = x0;  // 退化：整行走逐像素 set_pixel
        }
        // AA 支持区间（同 fill_rect_slow_path）：过渡带只扫 coverage > 0 的列，
        // 区外 set_pixel 的 coverage 乘积必为 0 且不写任何字节。
        int aa_x0 = x0;
        int aa_x1 = x1;
        for (int ci = 0; ci < grad_rounded_count; ++ci) {
            const auto [bx0, bx1] = rounded_full_x_range(*grad_rounded_infos[ci].cr, y, 0.5F);
            aa_x0 = std::max(aa_x0, bx0 - 1);
            aa_x1 = std::min(aa_x1, bx1 + 1);
        }
        // 左过渡区（圆弧）：逐像素 coverage（set_pixel 含裁剪 + gamma）
        for (int x = std::max(x0, aa_x0); x < std::min(safe_x0, aa_x1); ++x) {
            float t = (((static_cast<float>(x) - sx) * dx) + ((static_cast<float>(y) - sy) * dy)) * inv_len_sq;
            t = std::max(0.0F, std::min(1.0F, t));
            put_band_pixel(x, y, sample_gradient(colors, stops, t));
        }
        // 行内全覆写区：coverage 恒为 1，直接 source-over（与 set_pixel 位级一致）
        if (safe_x0 < safe_x1) {
            float t = (((static_cast<float>(safe_x0) - sx) * dx) + ((static_cast<float>(y) - sy) * dy)) * inv_len_sq;
            const float t_step = dx * inv_len_sq;  // 沿 +x 每像素 t 增量（t 沿 x 线性）
            // 恒等色整段批量写入：alpha 判定与下方逐像素分支逐字一致。
            const auto fill_constant = [&](int xa, int xb, const Color &col) {
                if (xb <= xa) {
                    return;
                }
                const int ca = quantize_or_identity(col.a);
                const int ca_c = ca;
                const int cnt = xb - xa;
                std::uint8_t *p = row + (static_cast<std::size_t>(xa - x0) * 4U);
                if (ca_c >= 255) {
                    for (int k = 0; k < cnt; ++k) {
                        std::uint8_t *px = p + (static_cast<std::size_t>(k) * 4U);
                        px[0] = col.r;
                        px[1] = col.g;
                        px[2] = col.b;
                        px[3] = 255;
                    }
                } else if (ca_c > 0) {
                    const float a = static_cast<float>(ca_c) / 255.0F;
                    blend_srgb_over_region(p, col.r, col.g, col.b, a, a, a, cnt);
                }
            };
            if (!segmented) {
                for (int x = safe_x0; x < safe_x1; ++x) {
                    t = std::max(0.0F, std::min(1.0F, t));
                    const Color c = sample_gradient(colors, stops, t);
                    std::uint8_t *p = row + (static_cast<std::size_t>(x - x0) * 4U);
                    // 与 set_pixel 一致：同一助手折算 alpha，再判不透明快路径 / gamma 混合。
                    const int ca = quantize_or_identity(c.a);
                    const int ca_c = ca;
                    if (ca_c >= 255) {
                        p[0] = c.r;
                        p[1] = c.g;
                        p[2] = c.b;
                        p[3] = 255;
                    } else if (ca_c <= 0) {
                    } else {
                        const float a = static_cast<float>(ca_c) / 255.0F;
                        blend_srgb_over_region(p, c.r, c.g, c.b, a, a, a, 1);
                    }
                    t += t_step;
                }
            } else {
                // t 单调：色标区间随 x 单向推进；落在 t 钳位平台（0 或 1）的尾部是常数色，整段批量。
                std::size_t seg = (t_step >= 0.0F) ? 0U : (n_seg - 2U);
                int x = safe_x0;
                // 本段内一旦凑不出一组可写像素，剩余像素不再重试建组（每像素重试一次 32 项递推
                // 会白白多付建组开销）；段推进时复位。
                bool batch_blocked = false;
                while (x < safe_x1) {
                    t = std::max(0.0F, std::min(1.0F, t));
                    Color c;
                    bool saturated = false;
                    if (t <= 0.0F) {
                        c = gcolors.front();
                        saturated = (t_step <= 0.0F);
                    } else if (t >= 1.0F) {
                        c = gcolors.back();
                        saturated = (t_step >= 0.0F);
                    } else {
                        if (t_step >= 0.0F) {
                            while (seg + 2U < n_seg && t > gstops[seg + 1U]) {
                                ++seg;
                                batch_blocked = false;
                            }
                        } else {
                            while (seg > 0U && t <= gstops[seg]) {
                                --seg;
                                batch_blocked = false;
                            }
                        }
                        const float range = gstops[seg + 1U] - gstops[seg];
                        const Color &ca = gcolors[seg];
                        const Color &cb = gcolors[seg + 1U];
                        // 分段批量：同一段内 t 由 `t += t_step` 顺序递推（与下方逐像素完全一致）。
                        // 先按批次上限（或本行剩余）一次递推建组，再判定组内有多少项仍在本段 (0,1) 内：
                        // 整组在位时首尾两端即可判定（t 单调），否则逐项回退；
                        // 最后把能整除向量宽度的前缀交给批量内核。这样行长短于一个批次、或段长短于
                        // 批次的形态（小尺寸控件）也能按组写入，不再是整行退回逐像素。
                        if (batch_lanes > 0 && !batch_blocked && range > 0.0F && safe_x1 - x >= grad_lane_w) {
                            const int limit = std::min({batch_lanes, safe_x1 - x, 32});
                            float lanes[32];
                            float tt = t;
                            for (int k = 0; k < limit; ++k) {
                                lanes[k] = tt;
                                tt += t_step;
                            }
                            int lane_n = 0;
                            if (t_step >= 0.0F) {
                                if (lanes[0] > 0.0F && lanes[limit - 1] < 1.0F &&
                                    lanes[limit - 1] <= gstops[seg + 1U]) {
                                    lane_n = limit;
                                } else {
                                    while (lane_n < limit && lanes[lane_n] > 0.0F && lanes[lane_n] < 1.0F &&
                                           lanes[lane_n] <= gstops[seg + 1U]) {
                                        ++lane_n;
                                    }
                                }
                            } else {
                                if (lanes[limit - 1] > 0.0F && lanes[0] < 1.0F && lanes[limit - 1] > gstops[seg]) {
                                    lane_n = limit;
                                } else {
                                    while (lane_n < limit && lanes[lane_n] > 0.0F && lanes[lane_n] < 1.0F &&
                                           lanes[lane_n] > gstops[seg]) {
                                        ++lane_n;
                                    }
                                }
                            }
                            const int use = (lane_n / grad_lane_w) * grad_lane_w;
                            if (use > 0) {
                                const std::uint8_t seg0[3] = {ca.r, ca.g, ca.b};
                                const std::uint8_t seg1[3] = {cb.r, cb.g, cb.b};
                                detail::gradient_linear_lanes_fill(row + (static_cast<std::size_t>(x - x0) * 4U), lanes,
                                                                   use, seg0, seg1, gstops[seg], range);
                                t = (use < limit) ? lanes[use] : tt;
                                x += use;
                                continue;
                            }
                            batch_blocked = true;
                        }
                        const float frac = (range > 0.0F) ? (t - gstops[seg]) / range : 0.0F;
                        c = Color{
                            static_cast<std::uint8_t>(ca.r + ((cb.r - ca.r) * frac)),
                            static_cast<std::uint8_t>(ca.g + ((cb.g - ca.g) * frac)),
                            static_cast<std::uint8_t>(ca.b + ((cb.b - ca.b) * frac)),
                            static_cast<std::uint8_t>(ca.a + ((cb.a - ca.a) * frac)),
                        };
                    }
                    if (saturated) {
                        fill_constant(x, safe_x1, c);
                        break;
                    }
                    std::uint8_t *p = row + (static_cast<std::size_t>(x - x0) * 4U);
                    const int ca_c = quantize_or_identity(c.a);
                    if (ca_c >= 255) {
                        p[0] = c.r;
                        p[1] = c.g;
                        p[2] = c.b;
                        p[3] = 255;
                    } else if (ca_c > 0) {
                        const float a = static_cast<float>(ca_c) / 255.0F;
                        blend_srgb_over_region(p, c.r, c.g, c.b, a, a, a, 1);
                    }
                    t += t_step;
                    ++x;
                }
            }
        }
        // 右过渡区（圆弧）：逐像素 coverage
        for (int x = std::max(safe_x1, aa_x0); x < std::min(x1, aa_x1); ++x) {
            float t = (((static_cast<float>(x) - sx) * dx) + ((static_cast<float>(y) - sy) * dy)) * inv_len_sq;
            t = std::max(0.0F, std::min(1.0F, t));
            put_band_pixel(x, y, sample_gradient(colors, stops, t));
        }
    }
}

auto Painter::draw_radial_gradient(const Rect &area, Point center, float radius, const std::vector<Color> &colors,
                                   const std::vector<float> &stops) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::RadialGradient;
        cmd.bounds = area;
        cmd.pt0 = center;
        cmd.f0 = radius;
        cmd.col_idx = recording_stack_.back()->add_colors(colors);
        cmd.flt_idx = recording_stack_.back()->add_floats(stops);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.gradient};
    init_gamma_tables();
    if (colors.empty() || stops.empty() || radius <= 0.0F) {
        return;
    }
    const Rect pr = scale_rect(area, scale_);
    int x0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.x)));
    int y0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.y)));
    int x1 = static_cast<int>(std::ceil(std::min(static_cast<float>(width_), pr.origin.x + pr.size.width)));
    int y1 = static_cast<int>(std::ceil(std::min(static_cast<float>(height_), pr.origin.y + pr.size.height)));
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;  // 裁剪外纯白扫
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(std::max(0, x1 - x0)) *
                                            static_cast<std::uint64_t>(std::max(0, y1 - y0)));

    const float cx = center.x * scale_;
    const float cy = center.y * scale_;
    const float r = radius * scale_;
    const float inv_r = 1.0F / r;

    const bool fast = !has_rounded_clip_ && clip_stack_.empty();
    // SIMD 扫描线快路径：仅双色标 + 全不透明（a=255）且无任何裁剪时启用，与标量黄金逐位一致。
    const bool simd_grad = fast && colors.size() == 2 && stops.size() == 2 && colors[0].a == 255 && colors[1].a == 255;
    if (simd_grad) {
        for (int y = y0; y < y1; ++y) {
            std::uint8_t *row =
                pixels_.data() +
                (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) *
                 4U);
            const int w = x1 - x0;
            const std::uint8_t g0[4] = {colors[0].r, colors[0].g, colors[0].b, 255};
            const std::uint8_t g1[4] = {colors[1].r, colors[1].g, colors[1].b, 255};
            const float py = (static_cast<float>(y) - cy) * (static_cast<float>(y) - cy);  // (y - cy)^2
            gradient_radial_fill(row, x0, w, cx, py, inv_r, g0, g1, stops[0], stops[1] - stops[0]);
        }
        return;
    }

    // 圆角/矩形裁剪感知优化路径（同 draw_linear_gradient）：逐行求全覆写 x 区间，区间内直接
    // source-over，仅四角圆弧过渡带走 set_pixel。圆角裁剪下的径向渐变（如圆形光晕）同样受益。
    struct GradRoundedInfo {
        const ClipRegion *cr;
        float threshold;
    };
    // 常规裁剪栈（≤8 层圆角）走栈上定长缓冲，省掉每次渐变的一次 new/delete；
    // 仅在异常深的裁剪栈下才回落 vector。
    constexpr int radial_rounded_stack_cap = 8;
    std::array<GradRoundedInfo, static_cast<std::size_t>(radial_rounded_stack_cap)> grad_rounded_buf{};
    std::vector<GradRoundedInfo> grad_rounded_heap;
    int grad_rounded_n = 0;
    for (const ClipRegion &cr : clip_stack_) {
        if (cr.rounded && cr.radius > 0.0F) {
            const GradRoundedInfo info{.cr = &cr, .threshold = cr.anti_alias ? -0.5F : 0.0F};
            if (grad_rounded_n < radial_rounded_stack_cap) {
                grad_rounded_buf[static_cast<std::size_t>(grad_rounded_n)] = info;
            } else {
                if (grad_rounded_heap.empty()) {
                    grad_rounded_heap.assign(grad_rounded_buf.begin(), grad_rounded_buf.end());
                }
                grad_rounded_heap.push_back(info);
            }
            ++grad_rounded_n;
        }
    }
    const GradRoundedInfo *grad_rounded_infos =
        grad_rounded_heap.empty() ? grad_rounded_buf.data() : grad_rounded_heap.data();
    const int grad_rounded_count =
        grad_rounded_heap.empty() ? grad_rounded_n : static_cast<int>(grad_rounded_heap.size());
    // 过渡带写入：同 draw_linear_gradient——裁剪栈只有一项圆角裁剪时内联覆盖度、跳过 set_pixel
    // 的判界与裁剪栈遍历；取整与混合算式与 set_pixel 的圆角分支逐字相同。
    const ClipRegion *band_cr = (grad_rounded_count == 1 && clip_stack_.size() == 1) ? &clip_stack_.front() : nullptr;
    const auto put_band_pixel = [&](int x, int y, const Color &col) -> void {
        if (band_cr == nullptr) {
            set_pixel(x, y, col);
            return;
        }
        const float cov = band_cr->coverage(static_cast<float>(x), static_cast<float>(y));
        if (cov <= 0.0F) {
            return;
        }
        const auto base_a = detail::quantize_global_alpha(col.a, global_alpha_);
        const auto a8 = static_cast<std::uint8_t>(
            std::max(0.0, std::min(255.0, static_cast<double>(base_a) * static_cast<double>(cov))));
        const float a = static_cast<float>(a8) / 255.0F;
        std::uint8_t *px =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)) * 4U);
        px[0] = blend_srgb_over(px[0], col.r, a);
        px[1] = blend_srgb_over(px[1], col.g, a);
        px[2] = blend_srgb_over(px[2], col.b, a);
        px[3] = 255;
    };
    const auto ga = static_cast<float>(global_alpha_);  // 与 set_pixel 一致的全局透明度

    // 多色标分段：仅当色标已规范化（等长、非降、首标 ≤0、末标 <1 时补尾平台）时，
    // 行内全覆写区按 t 的单调段推进色标索引，省去逐像素 sample_gradient 的线性搜索。
    // 补出的尾段两端同色，插值结果与 sample_gradient 的 t>末标回退 colors.back() 逐位一致。
    // 其余形态（乱序、长度不符等）保持原逐像素采样，不改像素。
    std::vector<Color> normalized_colors;
    std::vector<float> normalized_stops;
    if (colors.size() == stops.size() && stops.size() >= 2 && stops.front() <= 0.0F && std::ranges::is_sorted(stops)) {
        normalized_colors = colors;
        normalized_stops = stops;
        if (normalized_stops.back() < 1.0F) {
            normalized_colors.push_back(colors.back());
            normalized_stops.push_back(1.0F);
        }
    }
    const bool radial_segmented =
        !normalized_stops.empty() && normalized_stops.front() <= 0.0F && normalized_stops.back() >= 1.0F;
    // 按段复用扫描线内核的守卫：全不透明色 + 全局透明度为 1。成立时同段连续 run 交给
    // gradient_radial_fill；否则逐像素采样，写出口径不变。
    // 全覆写区按定义是「各圆角裁剪全覆写范围的交集」，其上 coverage 恒为 1，故圆角裁剪
    // 不改变这段的写出口径——守卫只由写出口径（源不透明 + 全局透明度 1）决定，不以
    // 「无圆角裁剪」代替「coverage 恒为 1」。
    const bool span_batch = radial_segmented && global_alpha_ == 1.0 &&
                            std::ranges::all_of(normalized_colors, [](const Color &c) { return c.a == 255; });

    // 行内全覆写区的像素写入：分段与回退两路共用，量化与混合口径逐字一致。
    // 全局透明度恰为 1 时 quantize_global_alpha(a, 1.0) 恒等于 a，跳过每像素一次 std::lround。
    const bool ga_is_one = (global_alpha_ == 1.0);
    const auto write_opaque_pixel = [&](std::uint8_t *row_ptr, int x_base, int x, const Color &c) -> void {
        std::uint8_t *p = row_ptr + (static_cast<std::size_t>(x - x_base) * 4U);
        const int ca_c = ga_is_one ? static_cast<int>(c.a)
                                   : static_cast<int>(detail::quantize_global_alpha(c.a, static_cast<double>(ga)));
        if (ca_c >= 255) {
            p[0] = c.r;
            p[1] = c.g;
            p[2] = c.b;
            p[3] = 255;
        } else if (ca_c <= 0) {
        } else {
            const float a = static_cast<float>(ca_c) / 255.0F;
            blend_srgb_over_region(p, c.r, c.g, c.b, a, a, a, 1);
        }
    };
    for (int y = y0; y < y1; ++y) {
        std::uint8_t *row =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) * 4U);
        int safe_x0 = x0;
        int safe_x1 = x1;
        for (int ci = 0; ci < grad_rounded_count; ++ci) {
            const GradRoundedInfo &ri = grad_rounded_infos[ci];
            const auto [fx0, fx1] = rounded_full_x_range(*ri.cr, y, ri.threshold);
            safe_x0 = std::max(safe_x0, fx0);
            safe_x1 = std::min(safe_x1, fx1);
        }
        if (safe_x0 >= safe_x1) {
            safe_x0 = safe_x1 = x0;
        }
        // AA 支持区间（同 draw_linear_gradient）：过渡带只扫 coverage > 0 的列，
        // 区外 set_pixel 的 coverage 乘积必为 0 且不写任何字节。
        int aa_x0 = x0;
        int aa_x1 = x1;
        for (int ci = 0; ci < grad_rounded_count; ++ci) {
            const auto [bx0, bx1] = rounded_full_x_range(*grad_rounded_infos[ci].cr, y, 0.5F);
            aa_x0 = std::max(aa_x0, bx0 - 1);
            aa_x1 = std::min(aa_x1, bx1 + 1);
        }
        // 左过渡区（圆弧）
        for (int x = std::max(x0, aa_x0); x < std::min(safe_x0, aa_x1); ++x) {
            const float px = static_cast<float>(x) - cx;
            const float py = static_cast<float>(y) - cy;
            const float dist = std::sqrt((px * px) + (py * py));
            float t = std::max(0.0F, std::min(1.0F, dist * inv_r));
            put_band_pixel(x, y, sample_gradient(colors, stops, t));
        }
        // 行内全覆写区
        if (safe_x0 < safe_x1) {
            const float py = static_cast<float>(y) - cy;
            if (radial_segmented) {
                // t = dist/r 在 x 方向呈 V 形：cx 左侧随 x 递减、右侧递增。按 cx 拆两段，
                // 各自单向推进色标索引；sqrt 几何与量化口径与回退路径逐字一致。
                // 守卫成立时，把同段且 t 严格在 (0,1) 内的连续 run 交给扫描线内核（RGB+A=255），
                // t 饱和端点仍走逐像素采样以保留 front()/back() 早退与段号不推进的语义。
                const std::size_t n = normalized_stops.size();
                const int left_end = std::min(safe_x1, std::max(safe_x0, static_cast<int>(std::floor(cx))));
                const float py2 = py * py;
                const float r2 = r * r;
                // 该半边某列是否落在 t >= 1 的钳位平台（与主循环同一求值序列）。
                const auto t_high_at = [&](int xx) -> bool {
                    const float rpx = static_cast<float>(xx) - cx;
                    const float rdist = std::sqrt((rpx * rpx) + py2);
                    return std::max(0.0F, std::min(1.0F, rdist * inv_r)) >= 1.0F;
                };
                const auto fill_half = [&](int xa, int xb, bool increasing) {
                    if (xa >= xb) {
                        return;
                    }
                    GradientSpan span{.colors = &normalized_colors,
                                      .stops = &normalized_stops,
                                      .seg = increasing ? 0U : n - 2U,
                                      .increasing = increasing};
                    int x = xa;
                    while (x < xb) {
                        const float px = static_cast<float>(x) - cx;
                        const float dist = std::sqrt((px * px) + py2);
                        const float t = std::max(0.0F, std::min(1.0F, dist * inv_r));
                        const bool interior = t > 0.0F && t < 1.0F;
                        if (!interior) {
                            // t >= 1 的钳位平台：颜色恒为尾色（span.sample 的早退），源不透明且
                            // 全局透明度为 1 时写出口径与 write_opaque_pixel 的 a == 255 分支相同。
                            // t 在该半边关于 x 单调，故平台只能延伸到本半边右端（增序）或是从
                            // xa 起的一段前缀（降序），整段常色写即可，不必逐像素采样。
                            if (span_batch && t >= 1.0F) {
                                const Color &cc = normalized_colors.back();
                                int x_end = xb;
                                if (!increasing) {
                                    // 降序：首个 t < 1 的列。解析估计 |x − cx| = sqrt(r² − py²)
                                    // 只用于定位（误差 ≤1 像素），再用同一谓词收敛到确切边界。
                                    const float radicand = r2 - py2;
                                    if (radicand > 0.0F) {
                                        const int guess = static_cast<int>(cx - std::sqrt(radicand)) + 1;
                                        x_end = std::min(std::max(guess, x + 1), xb);
                                        while (x_end < xb && t_high_at(x_end)) {
                                            ++x_end;
                                        }
                                        while (x_end > x + 1 && !t_high_at(x_end - 1)) {
                                            --x_end;
                                        }
                                    }
                                }
                                std::uint8_t *p = row + (static_cast<std::size_t>(x - x0) * 4U);
                                for (int k = x; k < x_end; ++k) {
                                    p[0] = cc.r;
                                    p[1] = cc.g;
                                    p[2] = cc.b;
                                    p[3] = 255;
                                    p += 4;
                                }
                                x = x_end;
                                continue;
                            }
                            write_opaque_pixel(row, x0, x, span.sample(t));
                            ++x;
                            continue;
                        }
                        if (!span_batch) {
                            write_opaque_pixel(row, x0, x, span.sample(t));
                            ++x;
                            continue;
                        }
                        const std::size_t seg = span.locate(t);
                        // run 终点：t 在该半边关于 x 单调（右半非降、左半非增），段号与「t 仍在 (0,1)」
                        // 两谓词一次翻假后不再变真，故首个不满足处即原线性扫描的终点。
                        // 这样每个像素只在内核里取样一次，不再「发现 run 时算一遍、批处理时再算一遍」。
                        const auto same_run = [&](int xx) -> bool {
                            const float rpx = static_cast<float>(xx) - cx;
                            const float rdist = std::sqrt((rpx * rpx) + py2);
                            const float rt = std::max(0.0F, std::min(1.0F, rdist * inv_r));
                            const bool rinterior = rt > 0.0F && rt < 1.0F;
                            if (!rinterior) {
                                return false;
                            }
                            return span.locate_from(rt, seg) == seg;
                        };
                        // 终点解析估计：段边界 t = s 对应 px = sqrt((s / inv_r)² − py²)，右半取
                        // cx + px 的下一个整数、左半取 cx − px 的上取整。估计误差在 1 像素量级，
                        // 从估计处按同一谓词走 1–2 步即得确切终点（每行每半边的求值从约十次 sqrt
                        // 降到两三次）；偏离超过 16 步（浮点极端，如边界几乎与扫描线相切）则回退
                        // 原二分。谓词与判据逐字相同，故终点与纯二分逐位一致。
                        const float stop_target = increasing ? std::min(normalized_stops[seg + 1U], 1.0F)
                                                             : std::max(normalized_stops[seg], 0.0F);
                        const float tgt = stop_target / inv_r;
                        const float radicand = (tgt * tgt) - py2;
                        int guess = xb;
                        if (radicand > 0.0F) {
                            const float pxs = std::sqrt(radicand);
                            // 截断取整即可：估计只用来给下面的步进搜索定位起点，误差由谓词纠正。
                            guess = increasing ? (static_cast<int>(cx + pxs) + 1) : static_cast<int>(cx - pxs);
                        }
                        guess = std::min(std::max(guess, x + 1), xb);
                        int run_end = -1;
                        if (!same_run(guess)) {
                            int b = guess;
                            while (b > x + 1 && !same_run(b - 1)) {
                                --b;
                            }
                            if (guess - b <= 16) {
                                run_end = b;
                            }
                        } else {
                            int b = guess;
                            while (b < xb && same_run(b)) {
                                ++b;
                            }
                            if (b - guess <= 16) {
                                run_end = b;
                            }
                        }
                        if (run_end < 0) {
                            int lo = x + 1;
                            int hi = xb;
                            while (lo < hi) {
                                const int mid = lo + ((hi - lo) / 2);
                                if (same_run(mid)) {
                                    lo = mid + 1;
                                } else {
                                    hi = mid;
                                }
                            }
                            run_end = lo;
                        }
                        const Color &ca = normalized_colors[seg];
                        const Color &cb = normalized_colors[seg + 1U];
                        const std::uint8_t g0[4] = {ca.r, ca.g, ca.b, 255};
                        const std::uint8_t g1[4] = {cb.r, cb.g, cb.b, 255};
                        const float stop0 = normalized_stops[seg];
                        gradient_radial_fill(row + (static_cast<std::size_t>(x - x0) * 4U), x, run_end - x, cx, py2,
                                             inv_r, g0, g1, stop0, normalized_stops[seg + 1U] - stop0);
                        x = run_end;
                    }
                };
                fill_half(safe_x0, left_end, false);
                fill_half(left_end, safe_x1, true);
            } else {
                for (int x = safe_x0; x < safe_x1; ++x) {
                    const float px = static_cast<float>(x) - cx;
                    const float dist = std::sqrt((px * px) + (py * py));
                    const float t = std::max(0.0F, std::min(1.0F, dist * inv_r));
                    write_opaque_pixel(row, x0, x, sample_gradient(colors, stops, t));
                }
            }
        }
        // 右过渡区（圆弧）
        for (int x = std::max(safe_x1, aa_x0); x < std::min(x1, aa_x1); ++x) {
            const float px = static_cast<float>(x) - cx;
            const float py = static_cast<float>(y) - cy;
            const float dist = std::sqrt((px * px) + (py * py));
            float t = std::max(0.0F, std::min(1.0F, dist * inv_r));
            put_band_pixel(x, y, sample_gradient(colors, stops, t));
        }
    }
}

auto Painter::draw_shadow(const Rect &shape, float offset_x, float offset_y, float blur_radius, Color color) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Shadow;
        cmd.bounds = shape;
        cmd.f0 = offset_x;
        cmd.f1 = offset_y;
        cmd.f2 = blur_radius;
        cmd.color = color;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    // 阴影矩形（偏移后）
    const Rect shadow_rect{.origin = Point{.x = shape.origin.x + offset_x, .y = shape.origin.y + offset_y},
                           .size = shape.size};

    if (blur_radius <= 0.0F) {
        // 硬边阴影
        fill_rect(shadow_rect, color);
        return;
    }

    // 模糊阴影：扩展区域并逐像素计算覆盖度（简化高斯：距离衰减）
    const float expand = blur_radius * 2.0F;
    const Rect expanded{.origin = Point{.x = shadow_rect.origin.x - expand, .y = shadow_rect.origin.y - expand},
                        .size = Size{.width = shadow_rect.size.width + (expand * 2.0F),
                                     .height = shadow_rect.size.height + (expand * 2.0F)}};

    const Rect pr = scale_rect(expanded, scale_);
    int x0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.x)));
    int y0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.y)));
    int x1 = static_cast<int>(std::ceil(std::min(static_cast<float>(width_), pr.origin.x + pr.size.width)));
    int y1 = static_cast<int>(std::ceil(std::min(static_cast<float>(height_), pr.origin.y + pr.size.height)));
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;  // 裁剪外纯白扫（blend_pixel 经 set_pixel 恒丢弃）
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);

    // 阴影矩形（物理像素）
    const Rect spr = scale_rect(shadow_rect, scale_);
    const float blur_px = blur_radius * scale_;
    const float inv_blur = 1.0F / (blur_px > 0.0F ? blur_px : 1.0F);

    // 性能优化：阴影内部（矩形内）衰减因子恒为 1，等效于整块 fill_rect——直接走半透明
    // source-over 快路径（无逐像素 sqrt / 裁剪栈遍历），大幅降低大面积阴影（GridView
    // 多单元格 / banner 卡片）的重栅开销。仅对「扩展区 − 内部矩形」的边缘环做距离衰减羽化。
    fill_rect(shadow_rect, color);

    detail::PaintTimer guard{&g_pt.shadow};
    // 内部矩形的物理像素边界取与 fill_rect 一致的 ceil/floor（含右/下边界），
    // 使边缘环恰好从 fill 之外开始，不重不漏。横向边界以 floor(L)+1 / floor(R)+1 表示，
    // 与旧实现的 `fx < L` / `fx > R` 严格对应（内部段即两者之间的整数列）。
    const int sj0 = static_cast<int>(std::ceil(spr.origin.y));
    const int sj1 = static_cast<int>(std::floor(spr.origin.y + spr.size.height));

    // 边缘环按行解析羽化带：衰减因子只在 dist < blur_px 时非零，而扩展区比羽化带宽一倍，
    // 旧实现对整片逐像素 sqrt，其中一半输入的 alpha 截断为 0、不写入任何像素。这里先按行
    // 求出半宽 w = sqrt(blur² − dy²)，把横向迭代收进 [L−w, R+w]；带内逐像素算术（dx / dy /
    // sqrt / 截断 / blend_pixel）与原实现逐字相同，仅去掉恒零像素的迭代。
    // 左带取 x ≤ floor(L)、右带取 x ≥ floor(R)+1，与旧实现的 `fx < L` / `fx > R` 严格对应；
    // 矩形上下的行没有内部段（dx 恒为 0），左右带与其间的中段连成一段处理。
    const float spr_l = spr.origin.x;
    const float spr_r = spr.origin.x + spr.size.width;
    const float spr_t = spr.origin.y;
    const float spr_b = spr.origin.y + spr.size.height;
    const float blur2 = blur_px * blur_px;
    const int l_end = static_cast<int>(std::floor(spr_l)) + 1;  // 左带右界（不含）
    const int r_begin = static_cast<int>(std::floor(spr_r)) + 1;  // 右带左界（含）

    const auto paint_column = [&](int x, int y, float dx, float dy) -> void {
        const float dist = std::sqrt((dx * dx) + (dy * dy));
        float alpha_factor = 1.0F;
        if (dist > 0.0F) {
            alpha_factor = std::max(0.0F, 1.0F - (dist * inv_blur));
        }
        if (alpha_factor > 0.0F) {
            Color c = color;
            c.a = static_cast<std::uint8_t>(color.a * alpha_factor);
            if (c.a > 0) {
                blend_pixel(x, y, c);
            }
        }
    };

    // 边缘环批量混合：环内像素共享同一 RGB，故把源色的线性光值提到循环外，逐像素只做
    // 「目标线性化 + 乘加 + 量化」。仅在矩形裁剪（coverage 恒 1）且全局透明度为 1
    // （quantize_global_alpha 对 8 位 alpha 恒等）时启用；圆角裁剪或非 1 全局透明度仍走
    // 逐像素 set_pixel 口径。写出口径与 set_pixel 的 `c.a != 255` 分支逐字同式。
    const bool ring_batch = !has_rounded_clip_ && global_alpha_ == 1.0F;
    const float src_lin_r = ring_batch ? detail::srgb_to_linear(color.r) : 0.0F;
    const float src_lin_g = ring_batch ? detail::srgb_to_linear(color.g) : 0.0F;
    const float src_lin_b = ring_batch ? detail::srgb_to_linear(color.b) : 0.0F;
    // 环内 x 到矩形横向边界的距离：左带在左、右带在右，矩形上下的整行在两侧各取一段，
    // 三种形态统一为 max(左距, 右距, 0)，与逐带分支逐值相同。
    const auto paint_span = [&](int xa, int xb, int y, float dy) -> void {
        if (!ring_batch) {
            for (int x = xa; x < xb; ++x) {
                const auto fx = static_cast<float>(x);
                paint_column(x, y, std::max({spr_l - fx, fx - spr_r, 0.0F}), dy);
            }
            return;
        }
        // xa/xb 已由 shrink_to_clips 与画布范围收拢，行内每个像素都在全部矩形裁剪内。
        std::uint8_t *row = pixels_.data() + ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) * 4U);
        for (int x = xa; x < xb; ++x) {
            const auto fx = static_cast<float>(x);
            const float dx = std::max({spr_l - fx, fx - spr_r, 0.0F});
            const float dist = std::sqrt((dx * dx) + (dy * dy));
            float alpha_factor = 1.0F;
            if (dist > 0.0F) {
                alpha_factor = std::max(0.0F, 1.0F - (dist * inv_blur));
            }
            if (alpha_factor <= 0.0F) {
                continue;
            }
            const auto alpha_byte = static_cast<std::uint8_t>(color.a * alpha_factor);
            if (alpha_byte == 0) {
                continue;
            }
            const float a = AURORA_ALPHA_NORM.v[alpha_byte];
            const float inv = 1.0F - a;
            std::uint8_t *px = row + (static_cast<std::size_t>(x) * 4U);
            px[0] = linear_to_srgb((src_lin_r * a) + (detail::srgb_to_linear(px[0]) * inv));
            px[1] = linear_to_srgb((src_lin_g * a) + (detail::srgb_to_linear(px[1]) * inv));
            px[2] = linear_to_srgb((src_lin_b * a) + (detail::srgb_to_linear(px[2]) * inv));
            px[3] = 255;
        }
    };

    for (int y = y0; y < y1; ++y) {
        const auto fy = static_cast<float>(y);
        const bool y_in = (y >= sj0 && y <= sj1);
        float dy = 0.0F;
        if (fy < spr_t) {
            dy = spr_t - fy;
        } else if (fy > spr_b) {
            dy = fy - spr_b;
        }
        // dy 恒定：dy ≥ blur 时本行 alpha 恒为 0（c.a 截断为 0），整行跳过。
        const float rem = blur2 - (dy * dy);
        if (rem <= 0.0F) {
            continue;
        }
        const float half = std::sqrt(rem) + 1.0F;  // +1 像素余量，边界像素不被误跳
        if (y_in) {
            // 内部段已由 fill_rect 覆盖，只扫左右两带（两带天然不重叠：l_end ≤ r_begin）。
            paint_span(std::max(x0, static_cast<int>(std::ceil(spr_l - half))), std::min(x1, l_end), y, dy);
            paint_span(std::max(x0, r_begin), std::min(x1, static_cast<int>(std::floor(spr_r + half)) + 1), y, dy);
        } else {
            // 矩形上下的行：左带、中段（dx=0）、右带连成一段。
            paint_span(std::max(x0, static_cast<int>(std::ceil(spr_l - half))),
                       std::min(x1, static_cast<int>(std::floor(spr_r + half)) + 1), y, dy);
        }
    }
}

auto Painter::blur_region(const Rect &region, float radius) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::BlurRegion;
        cmd.bounds = region;
        cmd.f0 = radius;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.blur};
    if (radius <= 0.0F || width_ <= 0 || height_ <= 0) {
        return;
    }
    // 物理像素区域与模糊半径
    const Rect pr = scale_rect(region, scale_);
    const int x0 = std::max(0, static_cast<int>(std::floor(pr.origin.x)));
    const int y0 = std::max(0, static_cast<int>(std::floor(pr.origin.y)));
    const int x1 = std::min(width_, static_cast<int>(std::ceil(pr.origin.x + pr.size.width)));
    const int y1 = std::min(height_, static_cast<int>(std::ceil(pr.origin.y + pr.size.height)));
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    const int r = std::max(1, static_cast<int>(radius * scale_));
    const int rw = x1 - x0;
    const int rh = y1 - y0;

    // 分离式两遍 box blur（水平 → 垂直），边缘采样钳制到区域内（不漏采区外像素，
    // 毛玻璃语义下区域外背景不参与）。中间缓冲按容量复用（水平遍整块覆写，无需清零），
    // 避免每帧分配与零初始化。
    // SIMD 双实现：标量黄金 / SSE2 / AVX2 逐位一致，分发由 g_simd_level 决定。
    const std::size_t scratch_bytes = static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh) * 4U;
    if (blur_scratch_.size() < scratch_bytes) {
        blur_scratch_.resize(scratch_bytes);
    }
    aurora::detail::blur_region(pixels_.data(), width_, x0, y0, rw, rh, r, blur_scratch_.data());
}

auto Painter::blend_region(const Rect &region, BlendMode mode, Color tint, float strength) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::BlendRegion;
        cmd.bounds = region;
        cmd.blend_mode = mode;
        cmd.color = tint;
        cmd.f0 = strength;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.region};
    if (width_ <= 0 || height_ <= 0) {
        return;
    }
    strength = aurora::saturate(strength);
    if (strength <= 0.0F) {
        return;
    }
    const Rect pr = scale_rect(region, scale_);
    int x0 = std::max(0, static_cast<int>(std::floor(pr.origin.x)));
    int y0 = std::max(0, static_cast<int>(std::floor(pr.origin.y)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(pr.origin.x + pr.size.width)));
    int y1 = std::min(height_, static_cast<int>(std::ceil(pr.origin.y + pr.size.height)));
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    // 与逐像素原语同口径：矩形裁剪并入迭代域，圆角裁剪在像素循环内按 SDF 覆盖度衰减效果。
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    // 每通道的混合结果只取决于「目标通道值 + 该通道 tint」，故把当前模式折算成三张 256 项
    // 查表：像素循环里只剩查表与强度 lerp（原实现每像素一次 switch 与最多 6 次整除）。
    // 查表即 `detail::blend_channel` 按 tint 预展开，与噪声颗粒等新效果路径同一算式，
    // 两条路径不可能口径漂移。
    std::array<int, 256> lut_r{};
    std::array<int, 256> lut_g{};
    std::array<int, 256> lut_b{};
    for (int v = 0; v < 256; ++v) {
        const std::size_t idx = static_cast<std::size_t>(v);
        lut_r[idx] = detail::blend_channel(mode, tint.r, v);
        lut_g[idx] = detail::blend_channel(mode, tint.g, v);
        lut_b[idx] = detail::blend_channel(mode, tint.b, v);
    }
    const bool rounded_clip = has_rounded_clip_;
    for (int y = y0; y < y1; ++y) {
        std::uint8_t *row = pixels_.data() + ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) * 4U) +
                            (static_cast<std::size_t>(x0) * 4U);
        for (int x = x0; x < x1; ++x) {
            float cov = 1.0F;
            if (rounded_clip) {
                for (const ClipRegion &cr : clip_stack_) {
                    cov *= cr.coverage(static_cast<float>(x), static_cast<float>(y));
                }
                if (cov <= 0.0F) {
                    continue;
                }
            }
            std::uint8_t *p = row + (static_cast<std::size_t>(x - x0) * 4U);
            const int sr = p[0];
            const int sg = p[1];
            const int sb = p[2];
            const int br = lut_r[static_cast<std::size_t>(sr)];
            const int bg = lut_g[static_cast<std::size_t>(sg)];
            const int bb = lut_b[static_cast<std::size_t>(sb)];
            const float s = rounded_clip ? strength * cov : strength;
            if (s >= 1.0F) {
                p[0] = aurora::saturate_u8(br);
                p[1] = aurora::saturate_u8(bg);
                p[2] = aurora::saturate_u8(bb);
                continue;
            }
            p[0] = aurora::saturate_u8(sr + static_cast<int>(s * static_cast<float>(br - sr)));
            p[1] = aurora::saturate_u8(sg + static_cast<int>(s * static_cast<float>(bg - sg)));
            p[2] = aurora::saturate_u8(sb + static_cast<int>(s * static_cast<float>(bb - sb)));
        }
    }
}

auto Painter::mask_region(const Rect &region, ShaderMaskKind kind, float strength) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::MaskRegion;
        cmd.bounds = region;
        cmd.mask_kind = kind;
        cmd.f0 = strength;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.region};
    if (width_ <= 0 || height_ <= 0) {
        return;
    }
    strength = aurora::saturate(strength);
    if (strength <= 0.0F) {
        return;
    }
    const Rect pr = scale_rect(region, scale_);
    int x0 = std::max(0, static_cast<int>(std::floor(pr.origin.x)));
    int y0 = std::max(0, static_cast<int>(std::floor(pr.origin.y)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(pr.origin.x + pr.size.width)));
    int y1 = std::min(height_, static_cast<int>(std::ceil(pr.origin.y + pr.size.height)));
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    // 与逐像素原语同口径：矩形裁剪并入迭代域，圆角裁剪在像素循环内按 SDF 覆盖度衰减效果。
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    const int rw = x1 - x0;
    const int rh = y1 - y0;
    const float cx = rw * 0.5F;
    const float cy = rh * 0.5F;
    const float max_r = std::sqrt((cx * cx) + (cy * cy)) + 1e-3F;
    const bool rounded_clip = has_rounded_clip_;
    // 线性类遮罩的因子只随行变化（行内常量）：按行预算 factor，行内只剩乘法，省掉每像素的
    // switch 与除法。其余类型中只有 RadialFade 逐像素变化；未识别的类型因子恒为 1（不改像素）。
    if (kind == ShaderMaskKind::LinearFade || kind == ShaderMaskKind::LinearRise) {
        const bool fade = kind == ShaderMaskKind::LinearFade;
        for (int y = y0; y < y1; ++y) {
            const float fy = static_cast<float>(y - y0);
            float base = fade ? 1.0F - (fy / rh) : fy / rh;
            base = aurora::saturate(base);
            const float row_factor = 1.0F - (strength * (1.0F - base));
            std::uint8_t *row =
                pixels_.data() +
                (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) *
                 4U);
            for (int k = 0; k < rw; ++k) {
                float factor = row_factor;
                if (rounded_clip) {
                    float cov = 1.0F;
                    for (const ClipRegion &cr : clip_stack_) {
                        cov *= cr.coverage(static_cast<float>(x0 + k), static_cast<float>(y));
                    }
                    if (cov <= 0.0F) {
                        continue;
                    }
                    factor = 1.0F - (strength * cov * (1.0F - base));
                }
                std::uint8_t *p = row + (static_cast<std::size_t>(k) * 4U);
                p[0] = aurora::saturate_u8(static_cast<int>(p[0] * factor));
                p[1] = aurora::saturate_u8(static_cast<int>(p[1] * factor));
                p[2] = aurora::saturate_u8(static_cast<int>(p[2] * factor));
            }
        }
        return;
    }
    if (kind != ShaderMaskKind::RadialFade) {
        return;
    }
    for (int y = y0; y < y1; ++y) {
        const float fy = static_cast<float>(y - y0);
        const float dy = fy - cy;
        const float dy2 = dy * dy;  // 行内不变量
        std::uint8_t *row =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) * 4U);
        for (int k = 0; k < rw; ++k) {
            const float dx = static_cast<float>(k) - cx;
            float base = 1.0F - (std::sqrt((dx * dx) + dy2) / max_r);
            base = aurora::saturate(base);
            float factor = 1.0F - (strength * (1.0F - base));
            if (rounded_clip) {
                float cov = 1.0F;
                for (const ClipRegion &cr : clip_stack_) {
                    cov *= cr.coverage(static_cast<float>(x0 + k), static_cast<float>(y));
                }
                if (cov <= 0.0F) {
                    continue;
                }
                factor = 1.0F - (strength * cov * (1.0F - base));
            }
            std::uint8_t *p = row + (static_cast<std::size_t>(k) * 4U);
            p[0] = aurora::saturate_u8(static_cast<int>(p[0] * factor));
            p[1] = aurora::saturate_u8(static_cast<int>(p[1] * factor));
            p[2] = aurora::saturate_u8(static_cast<int>(p[2] * factor));
        }
    }
}

// ---- 材质效果原语（契约见 effects.h / painter.h）----
// 效果命令是区域级操作：只改写指定矩形内的已绘像素，不把效果后的像素读回参与后续几何。
// 像素算术的可复用部分（通道混合、颜色矩阵、噪声哈希、椭圆距离场）在 detail/effect_kernel.h。

namespace {
/// @brief 效果原语的区域迭代范围：逻辑 dp 矩形按 DPR 放大后与画布求交（物理像素）。
///
/// 取整口径与 `blur_region` / `blend_region` / `color_matrix_region` 完全一致（左/上 floor、
/// 右/下 ceil 后夹到画布）。裁剪栈的收缩仍须由调用方走成员函数 `shrink_to_clips`。
/// @param region 效果区域（逻辑 dp）。
/// @param scale 设备像素比。
/// @param width 画布宽（物理像素）。
/// @param height 画布高（物理像素）。
/// @param x0 迭代左界（物理像素，原地输出）。
/// @param y0 迭代上界（物理像素，原地输出）。
/// @param x1 迭代右界（物理像素，半开，原地输出）。
/// @param y1 迭代下界（物理像素，半开，原地输出）。
/// @return 交集非空返回 true；为空返回 false（调用方应早退）。
auto effect_px_bounds(const Rect &region, float scale, int width, int height, int &x0, int &y0, int &x1, int &y1)
    -> bool {
    const Rect pr = scale_rect(region, scale);
    x0 = std::max(0, static_cast<int>(std::floor(pr.origin.x)));
    y0 = std::max(0, static_cast<int>(std::floor(pr.origin.y)));
    x1 = std::min(width, static_cast<int>(std::ceil(pr.origin.x + pr.size.width)));
    y1 = std::min(height, static_cast<int>(std::ceil(pr.origin.y + pr.size.height)));
    return x1 > x0 && y1 > y0;
}

/// @brief 圆角盒形状的抗锯齿覆盖度：形状内 1、边界 1 像素羽化、形状外 0。
///
/// 与 `ClipRegion::coverage` 的圆角分支同式（`saturate(0.5 − sd)`），采样点同为整数像素坐标，
/// 故「效果形状」与「裁剪形状」在同参数下边缘逐位一致。
/// @param x 物理像素列。
/// @param y 物理像素行。
/// @param shape 形状盒（物理像素，可含小数边）。
/// @param radius 圆角半径（物理像素）。
/// @return 覆盖度 [0,1]。
auto shape_coverage(float x, float y, const Rect &shape, float radius) -> float {
    return aurora::saturate(0.5F - sd_round_rect(x, y, shape, radius));
}

/// @brief 逐行快照区域像素到调用方缓冲（缓冲紧凑：行跨距 = 区域宽 × 4）。
/// @param src 帧缓冲首像素。
/// @param stride_px 帧缓冲行跨距（像素）。
/// @param x0 区域左界（物理像素，含）。
/// @param y0 区域上界（物理像素，含）。
/// @param x1 区域右界（物理像素，半开）。
/// @param y1 区域下界（物理像素，半开）。
/// @param dst 快照首字节（容量 ≥ 区域宽×高×4）。
auto snapshot_region(const std::uint8_t *src, int stride_px, int x0, int y0, int x1, int y1, std::uint8_t *dst)
    -> void {
    const std::size_t row_bytes = static_cast<std::size_t>(x1 - x0) * 4U;
    for (int y = y0; y < y1; ++y) {
        const std::uint8_t *s =
            src +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(stride_px)) + static_cast<std::size_t>(x0)) * 4U);
        std::memcpy(dst + (static_cast<std::size_t>(y - y0) * row_bytes), s, row_bytes);
    }
}

/// @brief 紧凑快照上的双线性取样，坐标以区域左上为原点、钳制到区域内。
///
/// 采样点按「像素 i 覆盖 [i, i+1)」的左上锚定解释（与 `blend_pixel` 的整数坐标口径一致），
/// 四邻权重由小数部分直接给出，故同一输入恒得同一输出。
/// @param buf 快照首字节（紧凑行跨距 = 区域宽 × 4）。
/// @param w 区域宽（像素）。
/// @param h 区域高（像素）。
/// @param sx 采样 x（区域局部坐标，可含小数、可越界）。
/// @param sy 采样 y（区域局部坐标）。
/// @param out 输出结果
/// @return 插值后的四通道值（0..255）。
auto sample_bilinear(const std::uint8_t *buf, int w, int h, float sx, float sy, std::uint8_t out[4]) -> void {
    const float max_x = static_cast<float>(w - 1);
    const float max_y = static_cast<float>(h - 1);
    const float cx = std::clamp(sx, 0.0F, max_x);
    const float cy = std::clamp(sy, 0.0F, max_y);
    const int x0 = static_cast<int>(std::floor(cx));
    const int y0 = static_cast<int>(std::floor(cy));
    const int x1 = std::min(x0 + 1, w - 1);
    const int y1 = std::min(y0 + 1, h - 1);
    const float tx = cx - static_cast<float>(x0);
    const float ty = cy - static_cast<float>(y0);
    const std::size_t stride = static_cast<std::size_t>(w) * 4U;
    const std::uint8_t *top_left = buf + (static_cast<std::size_t>(y0) * stride) + (static_cast<std::size_t>(x0) * 4U);
    const std::uint8_t *top_right = buf + (static_cast<std::size_t>(y0) * stride) + (static_cast<std::size_t>(x1) * 4U);
    const std::uint8_t *low_left = buf + (static_cast<std::size_t>(y1) * stride) + (static_cast<std::size_t>(x0) * 4U);
    const std::uint8_t *low_right = buf + (static_cast<std::size_t>(y1) * stride) + (static_cast<std::size_t>(x1) * 4U);
    for (int k = 0; k < 4; ++k) {
        const float top = static_cast<float>(top_left[k]) +
                          (tx * (static_cast<float>(top_right[k]) - static_cast<float>(top_left[k])));
        const float bottom = static_cast<float>(low_left[k]) +
                             (tx * (static_cast<float>(low_right[k]) - static_cast<float>(low_left[k])));
        // 量化口径与颜色矩阵一致：v ∈ [0,255]，+0.5 后截断即四舍五入。
        // NOLINTNEXTLINE(bugprone-incorrect-roundings) 非负域内 +0.5 截断等价 lround
        out[k] = aurora::saturate_u8(static_cast<int>((top + (ty * (bottom - top))) + 0.5F));
    }
}
}  // namespace

auto Painter::color_matrix_region(const Rect &region, const ColorMatrix &matrix, float strength) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::ColorMatrix;
        cmd.bounds = region;
        cmd.f0 = strength;
        cmd.flt_idx = recording_stack_.back()->add_floats(std::vector<float>(matrix.m.begin(), matrix.m.end()));
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.region};
    if (width_ <= 0 || height_ <= 0) {
        return;
    }
    strength = aurora::saturate(strength);
    if (strength <= 0.0F) {
        return;
    }
    // 单位阵快速路径：矩阵恒等（含 ColorAdjust{} 组合出的精确单位阵）时像素逐位不变。
    // strength < 1 时 lerp(p, p, s) 亦为 p，故恒等阵在任何强度下都无操作。
    static constexpr std::array<float, 20> AURORA_COLOR_IDENTITY = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F,
                                                                    0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F,
                                                                    0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
    if (matrix.m == AURORA_COLOR_IDENTITY) {
        return;
    }
    const Rect pr = scale_rect(region, scale_);
    int x0 = std::max(0, static_cast<int>(std::floor(pr.origin.x)));
    int y0 = std::max(0, static_cast<int>(std::floor(pr.origin.y)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(pr.origin.x + pr.size.width)));
    int y1 = std::min(height_, static_cast<int>(std::ceil(pr.origin.y + pr.size.height)));
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    // 与 blend_region / mask_region 同口径：矩形裁剪并入迭代域，圆角裁剪按 SDF 覆盖度衰减强度。
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    // 矩阵行预展开为循环不变形态（逐像素算术见 detail::apply_color_matrix，与背景滤镜的调整段共用）。
    const detail::ColorMatrixRows rows = detail::make_color_matrix_rows(matrix);
    const bool rounded_clip = has_rounded_clip_;
    for (int y = y0; y < y1; ++y) {
        std::uint8_t *row = pixels_.data() + ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) * 4U) +
                            (static_cast<std::size_t>(x0) * 4U);
        for (int x = x0; x < x1; ++x) {
            float s = strength;
            if (rounded_clip) {
                float cov = 1.0F;
                for (const ClipRegion &cr : clip_stack_) {
                    cov *= cr.coverage(static_cast<float>(x), static_cast<float>(y));
                }
                if (cov <= 0.0F) {
                    continue;
                }
                s = strength * cov;
            }
            // sRGB 空间逐像素乘加：输入归一化 [0,1]，输出夹取后四舍五入回 8bit（确定性口径）。
            detail::apply_color_matrix(row + (static_cast<std::size_t>(x - x0) * 4U), rows, s);
        }
    }
}

auto Painter::backdrop_filter_region(const Rect &region, const BackdropFilterSpec &spec) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::BackdropFilter;
        cmd.bounds = region;
        cmd.color = spec.tint;
        cmd.blend_mode = spec.tint_mode;
        cmd.flt_idx = recording_stack_.back()->add_floats(
            std::vector<float>{spec.blur_radius, spec.adjust.saturation, spec.adjust.brightness, spec.adjust.contrast,
                               spec.tint_strength, spec.corner_radius, spec.respect_shape ? 1.0F : 0.0F});
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.region};
    if (width_ <= 0 || height_ <= 0) {
        return;
    }
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    if (!effect_px_bounds(region, scale_, width_, height_, x0, y0, x1, y1)) {
        return;
    }
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));

    const Rect pr = scale_rect(region, scale_);
    const float rad = spec.corner_radius * scale_;
    const bool shaped = spec.respect_shape && rad > 0.0F;
    // 三段合成的开关：颜色调整恒等（含 ColorAdjust{} 默认值）与染色强度为 0 时各自整段跳过。
    const ColorMatrix adjust = spec.adjust.matrix();
    const bool adjust_on = adjust.m != ColorMatrix::identity().m;
    const detail::ColorMatrixRows rows = detail::make_color_matrix_rows(adjust);
    const float tint_strength = aurora::saturate(spec.tint_strength);
    const bool tint_on = tint_strength > 0.0F;
    // 染色查表与 `blend_region` 同一算式（detail::blend_channel 按 tint 预展开）；
    // 与区域混合族一致，tint 的 alpha 不参与强度（强度只由 tint_strength 决定）。
    std::array<int, 256> lut_r{};
    std::array<int, 256> lut_g{};
    std::array<int, 256> lut_b{};
    if (tint_on) {
        for (int v = 0; v < 256; ++v) {
            const std::size_t idx = static_cast<std::size_t>(v);
            lut_r[idx] = detail::blend_channel(spec.tint_mode, spec.tint.r, v);
            lut_g[idx] = detail::blend_channel(spec.tint_mode, spec.tint.g, v);
            lut_b[idx] = detail::blend_channel(spec.tint_mode, spec.tint.b, v);
        }
    }
    // 形状档的模糊要「形状外不写、不多采」：先快照，再把形状外（覆盖度为 0）清成透明供模糊核采样，
    // 模糊后逐像素按覆盖度从快照还原/插值。边界半像素保留原色参与采样，避免向内拖出一圈暗边。
    const bool snapshot = shaped && spec.blur_radius > 0.0F;
    if (spec.blur_radius > 0.0F) {
        const int rw = x1 - x0;
        const int rh = y1 - y0;
        const std::size_t bytes = static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh) * 4U;
        if (snapshot) {
            if (effect_scratch_.size() < bytes) {
                effect_scratch_.resize(bytes);
            }
            snapshot_region(pixels_.data(), width_, x0, y0, x1, y1, effect_scratch_.data());
            for (int y = y0; y < y1; ++y) {
                std::uint8_t *row =
                    pixels_.data() + ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) * 4U);
                for (int x = x0; x < x1; ++x) {
                    if (shape_coverage(static_cast<float>(x), static_cast<float>(y), pr, rad) > 0.0F) {
                        continue;
                    }
                    std::uint8_t *p = row + (static_cast<std::size_t>(x) * 4U);
                    p[0] = 0;
                    p[1] = 0;
                    p[2] = 0;
                    p[3] = 0;
                }
            }
        }
        if (blur_scratch_.size() < bytes) {
            blur_scratch_.resize(bytes);
        }
        const int r = std::max(1, static_cast<int>(spec.blur_radius * scale_));
        aurora::detail::blur_region(pixels_.data(), width_, x0, y0, rw, rh, r, blur_scratch_.data());
    }
    if (!snapshot && !adjust_on && !tint_on) {
        return;  // 矩形模糊（或空参数）：模糊内核已就地完成，无需第二遍
    }
    const std::size_t snap_stride = static_cast<std::size_t>(x1 - x0) * 4U;
    const bool rounded_clip = has_rounded_clip_;
    for (int y = y0; y < y1; ++y) {
        std::uint8_t *row = pixels_.data() + ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) * 4U) +
                            (static_cast<std::size_t>(x0) * 4U);
        const std::uint8_t *snap_row =
            snapshot ? effect_scratch_.data() + (static_cast<std::size_t>(y - y0) * snap_stride) : nullptr;
        for (int x = x0; x < x1; ++x) {
            std::uint8_t *p = row + (static_cast<std::size_t>(x - x0) * 4U);
            float cov = 1.0F;
            if (shaped) {
                const float scov = shape_coverage(static_cast<float>(x), static_cast<float>(y), pr, rad);
                if (scov <= 0.0F) {
                    // 形状外：有快照说明模糊动过这里，逐通道退回效果前像素；没动过则原样跳过。
                    if (snapshot) {
                        const std::uint8_t *s = snap_row + (static_cast<std::size_t>(x - x0) * 4U);
                        p[0] = s[0];
                        p[1] = s[1];
                        p[2] = s[2];
                        p[3] = s[3];
                    }
                    continue;
                }
                if (snapshot && scov < 1.0F) {
                    const std::uint8_t *s = snap_row + (static_cast<std::size_t>(x - x0) * 4U);
                    for (int k = 0; k < 4; ++k) {
                        p[k] = aurora::saturate_u8(s[k] + static_cast<int>(scov * static_cast<float>(p[k] - s[k])));
                    }
                }
                cov = scov;
            }
            if (rounded_clip) {
                for (const ClipRegion &cr : clip_stack_) {
                    cov *= cr.coverage(static_cast<float>(x), static_cast<float>(y));
                }
                if (cov <= 0.0F) {
                    continue;
                }
            }
            if (adjust_on) {
                detail::apply_color_matrix(p, rows, cov);
            }
            if (tint_on) {
                const float s = tint_strength * cov;
                const int sr = p[0];
                const int sg = p[1];
                const int sb = p[2];
                const int br = lut_r[static_cast<std::size_t>(sr)];
                const int bg = lut_g[static_cast<std::size_t>(sg)];
                const int bb = lut_b[static_cast<std::size_t>(sb)];
                if (s >= 1.0F) {
                    p[0] = aurora::saturate_u8(br);
                    p[1] = aurora::saturate_u8(bg);
                    p[2] = aurora::saturate_u8(bb);
                    continue;
                }
                p[0] = aurora::saturate_u8(sr + static_cast<int>(s * static_cast<float>(br - sr)));
                p[1] = aurora::saturate_u8(sg + static_cast<int>(s * static_cast<float>(bg - sg)));
                p[2] = aurora::saturate_u8(sb + static_cast<int>(s * static_cast<float>(bb - sb)));
            }
        }
    }
}

auto Painter::refract_region(const Rect &region, const RefractionSpec &spec) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Refraction;
        cmd.bounds = region;
        cmd.flt_idx = recording_stack_.back()->add_floats(std::vector<float>{spec.corner_radius, spec.edge_width,
                                                                             spec.strength, spec.chromatic_shift,
                                                                             spec.respect_shape ? 1.0F : 0.0F});
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.region};
    if (width_ <= 0 || height_ <= 0) {
        return;
    }
    // 位移为 0 或带宽非法：逐位不变（折射是重采样，无源即无差）。
    if (spec.strength <= 0.0F || spec.edge_width <= 0.0F) {
        return;
    }
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    if (!effect_px_bounds(region, scale_, width_, height_, x0, y0, x1, y1)) {
        return;
    }
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    const int rw = x1 - x0;
    const int rh = y1 - y0;
    const std::size_t bytes = static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh) * 4U;
    if (effect_scratch_.size() < bytes) {
        effect_scratch_.resize(bytes);
    }
    // 位移读取的是「效果前」的像素，故整块快照后再写回，避免同帧内被自身污染。
    snapshot_region(pixels_.data(), width_, x0, y0, x1, y1, effect_scratch_.data());

    const Rect pr = scale_rect(region, scale_);
    const float rad = spec.respect_shape ? (spec.corner_radius * scale_) : 0.0F;
    const float cx = pr.origin.x + (pr.size.width * 0.5F);
    const float cy = pr.origin.y + (pr.size.height * 0.5F);
    const float strength_px = spec.strength * scale_;
    const float edge_px = spec.edge_width * scale_;
    const float chroma_px = spec.chromatic_shift * scale_;
    std::uint8_t channels[4];
    const bool rounded_clip = has_rounded_clip_;
    for (int y = y0; y < y1; ++y) {
        std::uint8_t *row = pixels_.data() + ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) * 4U) +
                            (static_cast<std::size_t>(x0) * 4U);
        for (int x = x0; x < x1; ++x) {
            const auto fx = static_cast<float>(x);
            const auto fy = static_cast<float>(y);
            float cov = 1.0F;
            if (spec.respect_shape) {
                cov = shape_coverage(fx, fy, pr, rad);
                if (cov <= 0.0F) {
                    continue;  // 形状外像素不位移、不重采
                }
            }
            if (rounded_clip) {
                for (const ClipRegion &cr : clip_stack_) {
                    cov *= cr.coverage(fx, fy);
                }
                if (cov <= 0.0F) {
                    continue;
                }
            }
            const float dx = cx - fx;
            const float dy = cy - fy;
            const float len = std::sqrt((dx * dx) + (dy * dy));
            if (len <= 0.0F) {
                continue;  // 盒心：方向无定义，位移为 0
            }
            const float ux = dx / len;
            const float uy = dy / len;
            // 位移强度沿「到形状边界的内侧深度」线性衰减：边界处最大、向内越过带宽归零。
            const float depth = std::max(0.0F, -sd_round_rect(fx, fy, pr, rad));
            const float mag = strength_px * (1.0F - (std::min(depth, edge_px) / edge_px));
            if (mag <= 0.0F) {
                continue;
            }
            std::uint8_t *p = row + (static_cast<std::size_t>(x - x0) * 4U);
            const float sx = static_cast<float>(x - x0) + (ux * mag);
            const float sy = static_cast<float>(y - y0) + (uy * mag);
            if (chroma_px == 0.0F) {
                sample_bilinear(effect_scratch_.data(), rw, rh, sx, sy, channels);
                for (int k = 0; k < 4; ++k) {
                    p[k] = aurora::saturate_u8(p[k] + static_cast<int>(cov * static_cast<float>(channels[k] - p[k])));
                }
                continue;
            }
            // 色散：R 沿位移方向多走一档、B 少走一档（G 保持主位移），模拟厚玻璃的棱镜边缘。
            sample_bilinear(effect_scratch_.data(), rw, rh, sx + (ux * chroma_px), sy + (uy * chroma_px), channels);
            p[0] = aurora::saturate_u8(p[0] + static_cast<int>(cov * static_cast<float>(channels[0] - p[0])));
            sample_bilinear(effect_scratch_.data(), rw, rh, sx, sy, channels);
            p[1] = aurora::saturate_u8(p[1] + static_cast<int>(cov * static_cast<float>(channels[1] - p[1])));
            sample_bilinear(effect_scratch_.data(), rw, rh, sx - (ux * chroma_px), sy - (uy * chroma_px), channels);
            p[2] = aurora::saturate_u8(p[2] + static_cast<int>(cov * static_cast<float>(channels[2] - p[2])));
            sample_bilinear(effect_scratch_.data(), rw, rh, sx, sy, channels);
            p[3] = aurora::saturate_u8(p[3] + static_cast<int>(cov * static_cast<float>(channels[3] - p[3])));
        }
    }
}

auto Painter::draw_shadow(const Rect &shape, const ShadowSpec &spec) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::ShadowSDF;
        cmd.bounds = shape;
        cmd.color = spec.color;
        cmd.flt_idx = recording_stack_.back()->add_floats(std::vector<float>{
            spec.offset_x, spec.offset_y, spec.blur, spec.spread, spec.corner_radius, spec.inner ? 1.0F : 0.0F});
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    // 退化档（直角、无外扩、外阴影）与既有矩形阴影逐位一致，直接委托，保证零行为变更。
    if (spec.corner_radius <= 0.0F && spec.spread == 0.0F && !spec.inner) {
        draw_shadow(shape, spec.offset_x, spec.offset_y, spec.blur, spec.color);
        return;
    }
    detail::PaintTimer guard{&g_pt.shadow};
    if (width_ <= 0 || height_ <= 0 || spec.color.a == 0) {
        return;
    }
    // 投影域 = 形状按 spread 四边外扩（负值内收）后整体偏移。
    const Rect grown{.origin = Point{.x = shape.origin.x + spec.offset_x - spec.spread,
                                     .y = shape.origin.y + spec.offset_y - spec.spread},
                     .size = Size{.width = shape.size.width + (spec.spread * 2.0F),
                                  .height = shape.size.height + (spec.spread * 2.0F)}};
    const Rect spr = scale_rect(grown, scale_);
    if (spr.size.width <= 0.0F || spr.size.height <= 0.0F) {
        return;
    }
    const float rad = spec.corner_radius * scale_;
    const float blur_px = spec.blur * scale_;
    if (blur_px <= 0.0F) {
        fill_rounded_rect(grown, spec.corner_radius, spec.color);  // 硬边：无羽化带，投影即形状
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    // 外阴影的扫描域向外扩 2× 模糊半径（与矩形阴影同比例）；内阴影只需形状本身。
    const float pad = spec.inner ? 0.0F : (blur_px * 2.0F);
    int x0 = std::max(0, static_cast<int>(std::floor(spr.origin.x - pad)));
    int y0 = std::max(0, static_cast<int>(std::floor(spr.origin.y - pad)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(spr.right() + pad)));
    int y1 = std::min(height_, static_cast<int>(std::ceil(spr.bottom() + pad)));
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    if (!spec.inner) {
        // 形状内部投影恒为满值，先整块填（含圆角自身 AA），循环只处理外侧羽化环。
        fill_rounded_rect(grown, spec.corner_radius, spec.color);
    }
    const float inv_blur = 1.0F / blur_px;
    for (int y = y0; y < y1; ++y) {
        const auto fy = static_cast<float>(y);
        for (int x = x0; x < x1; ++x) {
            const float d = sd_round_rect(static_cast<float>(x), fy, spr, rad);
            float factor = 0.0F;
            if (spec.inner) {
                if (d >= 0.0F) {
                    continue;  // 内阴影只画形状边界内侧
                }
                factor = saturate(1.0F + (d * inv_blur));  // d 为负：越深入越淡
            } else {
                if (d <= 0.0F) {
                    continue;  // 已由整块填充覆盖，避免二次混合
                }
                factor = saturate(1.0F - (d * inv_blur));
            }
            if (factor <= 0.0F) {
                continue;
            }
            Color c = spec.color;
            c.a = static_cast<std::uint8_t>(detail::round_half_up(static_cast<float>(spec.color.a) * factor));
            if (c.a == 0) {
                continue;
            }
            set_pixel(x, y, c);
        }
    }
}

auto Painter::draw_rounded_border(const Rect &shape, const BorderSpec &spec) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::BorderGradient;
        cmd.bounds = shape;
        cmd.color = spec.color;
        // 渐变档：色标走 color 池；标量与停靠合并走 float 池（前 3 个为标量，其余为停靠）。
        if (!spec.colors.empty()) {
            cmd.col_idx = recording_stack_.back()->add_colors(spec.colors);
        }
        std::vector<float> params{spec.width, spec.radius, spec.angle_deg};
        params.insert(params.end(), spec.stops.begin(), spec.stops.end());
        cmd.flt_idx = recording_stack_.back()->add_floats(params);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    // 纯色档（含色标 / 停靠长度不等、色标不足两枚等非法渐变形态）委托既有单色描边，逐位一致。
    const bool gradient = spec.colors.size() >= 2 && spec.stops.size() == spec.colors.size();
    if (!gradient) {
        draw_rounded_border(shape, spec.radius, spec.width, spec.color);
        return;
    }
    detail::PaintTimer guard{&g_pt.border};
    if (spec.width <= 0.0F || shape.size.width <= 0.0F || shape.size.height <= 0.0F) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    // 带状扫描与单色版同一口径（像素中心采样、向内描边、两侧 0.5px 羽化），差别只在源色。
    const Rect pr = scale_rect(shape, scale_);
    const float t = spec.width * scale_;
    const float rad = std::min(spec.radius * scale_, std::min(pr.size.width, pr.size.height) * 0.5F);
    const float cx = pr.origin.x + (pr.size.width * 0.5F);
    const float cy = pr.origin.y + (pr.size.height * 0.5F);
    const float hw = pr.size.width * 0.5F;
    const float hh = pr.size.height * 0.5F;
    // 渐变轴：angle_deg 0 = 左→右、90 = 上→下（屏幕 y 轴向下），投影超出盒对角线时按端色夹取。
    const float rad_axis = spec.angle_deg * std::numbers::pi_v<float> / 180.0F;
    const float ax = std::cos(rad_axis);
    const float ay = std::sin(rad_axis);
    const float extent = std::fabs(hw * ax) + std::fabs(hh * ay);
    const float inv_extent = extent > 0.0F ? (0.5F / extent) : 0.0F;
    int x0 = std::max(0, static_cast<int>(std::floor(pr.origin.x - 1.0F)));
    int y0 = std::max(0, static_cast<int>(std::floor(pr.origin.y - 1.0F)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(pr.right() + 1.0F)) + 1);
    int y1 = std::min(height_, static_cast<int>(std::ceil(pr.bottom() + 1.0F)) + 1);
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    // 内部安全区（距边框带 > 1px）整段跳过，避免大矩形内部白扫（无批式快路径：逐像素源色不同）。
    const float inset = t + rad + 1.0F;
    const int sx0 = static_cast<int>(std::ceil(pr.origin.x + inset));
    const int sx1 = static_cast<int>(std::floor(pr.right() - inset));
    const int sy0 = static_cast<int>(std::ceil(pr.origin.y + inset));
    const int sy1 = static_cast<int>(std::floor(pr.bottom() - inset));
    for (int y = y0; y < y1; ++y) {
        const float qy = std::fabs(static_cast<float>(y) + 0.5F - cy) - (hh - rad);
        for (int x = x0; x < x1; ++x) {
            if (y >= sy0 && y <= sy1 && x >= sx0 && x <= sx1) {
                continue;
            }
            const float qx = std::fabs(static_cast<float>(x) + 0.5F - cx) - (hw - rad);
            const float ox = std::max(qx, 0.0F);
            const float oy = std::max(qy, 0.0F);
            const float d = std::sqrt((ox * ox) + (oy * oy)) + std::min(std::max(qx, qy), 0.0F) - rad;
            const float band = std::fabs(d + (t * 0.5F));
            const float cov = aurora::saturate((t * 0.5F) + 0.5F - band);
            if (cov <= 0.0F) {
                continue;
            }
            const float proj =
                (((static_cast<float>(x) + 0.5F) - cx) * ax) + (((static_cast<float>(y) + 0.5F) - cy) * ay);
            const float g = 0.5F + (proj * inv_extent);
            Color pc = sample_gradient(spec.colors, spec.stops, g);
            pc.a = static_cast<std::uint8_t>(detail::round_half_up(static_cast<float>(pc.a) * cov));
            if (pc.a == 0) {
                continue;
            }
            set_pixel(x, y, pc);
        }
    }
}

auto Painter::noise_region(const Rect &region, const NoiseSpec &spec) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Noise;
        cmd.bounds = region;
        cmd.blend_mode = spec.mode;
        // seed 以 float 承载：尾数 24 位，seed ≤ 16777215 时录制/回放无损（更大值会被截断，
        // 该约束由 NoiseSpec 文档声明；确定性要求同 seed 同输出，截断后仍满足）。
        cmd.flt_idx = recording_stack_.back()->add_floats(
            std::vector<float>{spec.intensity, spec.cell_size, static_cast<float>(spec.seed)});
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.region};
    if (width_ <= 0 || height_ <= 0) {
        return;
    }
    const float intensity = aurora::saturate(spec.intensity);
    if (intensity <= 0.0F) {
        return;  // 强度 0：逐位不变（确定性契约的另一半是同 seed 同输出）
    }
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    if (!effect_px_bounds(region, scale_, width_, height_, x0, y0, x1, y1)) {
        return;
    }
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    // 胞元按**绝对物理像素**切分（非区域相对），脏区收缩或控件位移都不会让图案游走。
    const float cell_px = std::max(1.0F, (spec.cell_size > 0.0F ? spec.cell_size : 1.0F) * scale_);
    const float inv_cell = 1.0F / cell_px;
    const bool rounded_clip = has_rounded_clip_;
    for (int y = y0; y < y1; ++y) {
        const auto cy = static_cast<std::int32_t>(static_cast<float>(y) * inv_cell);
        std::uint8_t *row = pixels_.data() + ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) * 4U) +
                            (static_cast<std::size_t>(x0) * 4U);
        for (int x = x0; x < x1; ++x) {
            std::uint8_t *p = row + (static_cast<std::size_t>(x - x0) * 4U);
            float s = intensity;
            if (rounded_clip) {
                float cov = 1.0F;
                for (const ClipRegion &cr : clip_stack_) {
                    cov *= cr.coverage(static_cast<float>(x), static_cast<float>(y));
                }
                if (cov <= 0.0F) {
                    continue;
                }
                s = intensity * cov;
            }
            const auto cx = static_cast<std::int32_t>(static_cast<float>(x) * inv_cell);
            const int grain = detail::noise_byte(spec.seed, cx, cy);
            const int nr = detail::blend_channel(spec.mode, grain, p[0]);
            const int ng = detail::blend_channel(spec.mode, grain, p[1]);
            const int nb = detail::blend_channel(spec.mode, grain, p[2]);
            // 强度混合与 blend_region / color_matrix_region 同式；alpha 不参与（区域混合族一致口径）。
            if (s >= 1.0F) {
                p[0] = aurora::saturate_u8(nr);
                p[1] = aurora::saturate_u8(ng);
                p[2] = aurora::saturate_u8(nb);
                continue;
            }
            p[0] = aurora::saturate_u8(p[0] + static_cast<int>(s * static_cast<float>(nr - p[0])));
            p[1] = aurora::saturate_u8(p[1] + static_cast<int>(s * static_cast<float>(ng - p[1])));
            p[2] = aurora::saturate_u8(p[2] + static_cast<int>(s * static_cast<float>(nb - p[2])));
        }
    }
}

auto Painter::fill_ellipse(const Rect &bounds, Color color) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Ellipse;
        cmd.bounds = bounds;
        cmd.color = color;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.fill};
    if (width_ <= 0 || height_ <= 0 || color.a == 0) {
        return;
    }
    const Rect pr = scale_rect(bounds, scale_);
    const float rx = pr.size.width * 0.5F;
    const float ry = pr.size.height * 0.5F;
    if (rx <= 0.0F || ry <= 0.0F) {
        return;
    }
    const float cx = pr.origin.x + rx;
    const float cy = pr.origin.y + ry;
    int x0 = std::max(0, static_cast<int>(std::floor(pr.origin.x - 1.0F)));
    int y0 = std::max(0, static_cast<int>(std::floor(pr.origin.y - 1.0F)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(pr.right() + 1.0F)));
    int y1 = std::min(height_, static_cast<int>(std::ceil(pr.bottom() + 1.0F)));
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    for (int y = y0; y < y1; ++y) {
        const float py = static_cast<float>(y) + 0.5F;
        const float dy = py - cy;
        // 行与椭圆无交（含 1px 羽化带）时整行跳过；带内列范围同理由圆方程解析（逐轴归一）。
        const float ny = dy / ry;
        if (std::fabs(ny) >= 1.0F) {
            continue;
        }
        const float half = rx * std::sqrt(1.0F - (ny * ny));
        const int xa = std::max(x0, static_cast<int>(std::floor(cx - half - 1.0F)));
        const int xb = std::min(x1, static_cast<int>(std::ceil(cx + half + 1.0F)));
        for (int x = xa; x < xb; ++x) {
            const float d = detail::sd_ellipse(static_cast<float>(x) + 0.5F, py, cx, cy, rx, ry);
            const float cov = aurora::saturate(0.5F - d);
            if (cov <= 0.0F) {
                continue;
            }
            Color c = color;
            c.a = static_cast<std::uint8_t>(detail::round_half_up(static_cast<float>(color.a) * cov));
            if (c.a == 0) {
                continue;
            }
            set_pixel(x, y, c);
        }
    }
}

auto Painter::stroke_ellipse(const Rect &bounds, float thickness, Color color) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::EllipseStroke;
        cmd.bounds = bounds;
        cmd.f0 = thickness;
        cmd.color = color;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.border};
    if (width_ <= 0 || height_ <= 0 || color.a == 0 || thickness <= 0.0F) {
        return;
    }
    const Rect pr = scale_rect(bounds, scale_);
    const float rx = pr.size.width * 0.5F;
    const float ry = pr.size.height * 0.5F;
    if (rx <= 0.0F || ry <= 0.0F) {
        return;
    }
    const float cx = pr.origin.x + rx;
    const float cy = pr.origin.y + ry;
    const float t = thickness * scale_;
    const float reach = std::max(rx, ry) + (t * 0.5F) + 1.0F;  // 环带外缘（含羽化）
    int x0 = std::max(0, static_cast<int>(std::floor(cx - reach)));
    int y0 = std::max(0, static_cast<int>(std::floor(cy - reach)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(cx + reach)));
    int y1 = std::min(height_, static_cast<int>(std::ceil(cy + reach)));
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    for (int y = y0; y < y1; ++y) {
        const float py = static_cast<float>(y) + 0.5F;
        const float ny = (py - cy) / ry;
        if (std::fabs(ny) >= 1.0F) {
            continue;  // 与圆方程无交（含 1px 羽化）的行整行跳过
        }
        const float half = (rx * std::sqrt(1.0F - (ny * ny))) + (t * 0.5F) + 1.0F;
        const int xa = std::max(x0, static_cast<int>(std::floor(cx - half)));
        const int xb = std::min(x1, static_cast<int>(std::ceil(cx + half)));
        for (int x = xa; x < xb; ++x) {
            const float d = detail::sd_ellipse(static_cast<float>(x) + 0.5F, py, cx, cy, rx, ry);
            // 环带覆盖：以椭圆周线为中心线、向两侧各 t/2，边缘 1px 羽化（与圆角描边同式）。
            const float cov = aurora::saturate((t * 0.5F) + 0.5F - std::fabs(d));
            if (cov <= 0.0F) {
                continue;
            }
            Color c = color;
            c.a = static_cast<std::uint8_t>(detail::round_half_up(static_cast<float>(color.a) * cov));
            if (c.a == 0) {
                continue;
            }
            set_pixel(x, y, c);
        }
    }
}

auto Painter::fill_polygon(const std::vector<Point> &pts, Color color) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::PolygonFill;
        cmd.color = color;
        cmd.pt_idx = recording_stack_.back()->add_points(pts);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.fill};
    if (width_ <= 0 || height_ <= 0 || color.a == 0 || pts.size() < 3) {
        return;
    }
    // 逻辑 dp → 物理像素；先取包围盒再收缩进裁剪交集（与 fill_ellipse 同口径）。
    float min_x = pts[0].x * scale_;
    float min_y = pts[0].y * scale_;
    float max_x = min_x;
    float max_y = min_y;
    for (const Point &pt : pts) {
        const float px = pt.x * scale_;
        const float py = pt.y * scale_;
        min_x = std::min(min_x, px);
        min_y = std::min(min_y, py);
        max_x = std::max(max_x, px);
        max_y = std::max(max_y, py);
    }
    int x0 = std::max(0, static_cast<int>(std::floor(min_x)));
    int y0 = std::max(0, static_cast<int>(std::floor(min_y)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(max_x)));
    int y1 = std::min(height_, static_cast<int>(std::ceil(max_y)));
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    // 垂直方向 8 子扫描线、水平方向解析覆盖：每像素覆盖 = 8 条子扫描线水平重叠均值。
    // 水平边缘由分数区间端点解析（连续覆盖），垂直边缘由子扫描线均值（8 级）——
    // 与光栅化路径的 8×8 子采样同密度，但行内只付解析成本。
    constexpr int sub_rows = 8;
    const int cols = x1 - x0;
    std::vector<float> row_cov(static_cast<std::size_t>(cols), 0.0F);
    std::vector<float> xs;
    xs.reserve(pts.size());
    for (int y = y0; y < y1; ++y) {
        std::ranges::fill(row_cov, 0.0F);
        bool any = false;
        for (int k = 0; k < sub_rows; ++k) {
            const float sy = static_cast<float>(y) + ((static_cast<float>(k) + 0.5F) / sub_rows);
            xs.clear();
            // 偶奇规则：半开区间 [min(ay,by), max(ay,by)) 计交，水平边自然不计，
            // 顶点落在扫描线上时恰好计入一侧，与经典活动边表口径一致。
            for (std::size_t i = 0; i < pts.size(); ++i) {
                const Point &a = pts[i];
                const Point &b = pts[(i + 1U) % pts.size()];
                const float ay = a.y * scale_;
                const float by = b.y * scale_;
                const bool cross = (ay <= sy && sy < by) || (by <= sy && sy < ay);
                if (!cross) {
                    continue;
                }
                const float ax = a.x * scale_;
                const float bx = b.x * scale_;
                xs.push_back(ax + (((sy - ay) / (by - ay)) * (bx - ax)));
            }
            if (xs.size() < 2 || xs.size() % 2 != 0) {
                continue;  // 退化子扫描线（数值噪声致奇数交点）：跳过该线不贡献覆盖
            }
            std::ranges::sort(xs);
            for (std::size_t xi = 0; xi + 1 < xs.size(); xi += 2) {
                const float xa = std::max(xs[xi], static_cast<float>(x0));
                const float xb = std::min(xs[xi + 1], static_cast<float>(x1));
                if (xb <= xa) {
                    continue;
                }
                any = true;
                const int px_a = std::max(x0, static_cast<int>(std::floor(xa)));
                const int px_b = std::min(x1 - 1, static_cast<int>(std::ceil(xb)) - 1);
                for (int x = px_a; x <= px_b; ++x) {
                    const float cov = std::min(xb, static_cast<float>(x) + 1.0F) - std::max(xa, static_cast<float>(x));
                    if (cov > 0.0F) {
                        row_cov[static_cast<std::size_t>(x - x0)] += cov / sub_rows;
                    }
                }
            }
        }
        if (!any) {
            continue;
        }
        for (int x = x0; x < x1; ++x) {
            const float cov = row_cov[static_cast<std::size_t>(x - x0)];
            if (cov <= 0.0F) {
                continue;
            }
            Color c = color;
            c.a = static_cast<std::uint8_t>(detail::round_half_up(static_cast<float>(color.a) * std::min(cov, 1.0F)));
            if (c.a == 0) {
                continue;
            }
            set_pixel(x, y, c);
        }
    }
}
}  // namespace aurora
// NOLINTEND(*-pro-bounds-*, *-narrowing-*, *-use-auto)