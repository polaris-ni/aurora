// 内部头（不属于公共 API 面）：材质效果的逐像素内核。
// 仅在库实现内使用；消费者不应包含本头。区域循环与帧缓冲读写在 `src/aurora/render/painter.cpp`
// ——效果原语须直接访问 `Painter` 的私有帧缓冲与裁剪栈，跨翻译单元提公开访问器会污染公共 API 面，
// 加 friend 又为纯内部切分扩信任面，故这里只放「输入决定输出」的纯函数（与 glyph_blit.h /
// painter_simd.h 的分工一致）。
#pragma once

#include <array>
#include <cmath>
#include <cstdint>

#include "aurora/core/color.h"
#include "aurora/core/math.h"
#include "aurora/render/blend.h"
#include "aurora/render/effects.h"

namespace aurora::detail {

/// @brief 单通道区域混合公式：把 tint 通道值与目标通道值按模式合成，返回 0..255。
///
/// 与 `Painter::blend_region` 的 256 项查表**共用同一算式**（查表即本函数按 tint 预展开），
/// 因此任何以本函数为口径的新效果（如噪声颗粒）与既有区域混合逐位可比。
/// 整数除法截断是既有 golden 的既定口径，不做四舍五入修正。
/// @param mode 混合模式。
/// @param tint 源通道值（0..255）。
/// @param dst 目标通道值（0..255）。
/// @return 混合后的通道值（0..255）。
inline auto blend_channel(BlendMode mode, int tint, int dst) -> int {
    switch (mode) {
        case BlendMode::Normal:
            return tint;
        case BlendMode::Multiply:
            return dst * tint / 255;
        case BlendMode::Screen:
            return 255 - ((255 - dst) * (255 - tint) / 255);
        case BlendMode::Overlay:
            return dst < 128 ? 2 * dst * tint / 255 : 255 - (2 * (255 - dst) * (255 - tint) / 255);
        case BlendMode::Darken:
            return std::min(dst, tint);
        case BlendMode::Lighten:
            return std::max(dst, tint);
        case BlendMode::Difference:
            return std::abs(dst - tint);
        case BlendMode::Exclusion:
            return dst + tint - (2 * dst * tint / 255);
        default:
            return dst;
    }
}

/// @brief 颜色矩阵的循环不变形态：20 个系数一次展开，供像素循环内直接取值。
///
/// 与 `ColorMatrix::m` 同序（行主序，每行前四列为输入 R/G/B/A 系数、第五列为偏移）。
/// 既有 `color_matrix_region` 用二十个局部变量做同一件事，本结构把它显式化，使多个效果
/// 路径（矩阵本身、背景滤镜的调整段）共用同一份算术而不必各写一遍局部量。
struct ColorMatrixRows {
    std::array<float, 20> v{};  ///< 行主序系数，`v[row * 5 + col]`。
};

/// @brief 把公共参数矩阵折算为循环不变形态。
/// @param m 源矩阵。
/// @return 系数逐项等值的展开形态。
inline auto make_color_matrix_rows(const ColorMatrix &m) -> ColorMatrixRows {
    ColorMatrixRows rows;
    rows.v = m.m;
    return rows;
}

// 【性能豁免说明】apply_color_matrix 与 `painter.cpp` 的像素循环同口径：按裸指针逐通道步进
// （pro-bounds）与 int→float / float→uint8 量化（narrowing）必须与 `color_matrix_region` /
// `blend_region` 逐字一致——改写成带界访问或显式取整会改变算术形态，golden 逐位判据即失。
// painter.cpp 侧由文件级区间豁免覆盖，头文件不在该区间内，故就地按同一理由开一段
// （名单同 painter.cpp 头部）。
// NOLINTBEGIN(*-pro-bounds-*, *-narrowing-*)

/// @brief 对单个 RGBA8 像素施加颜色矩阵，并按强度向原值插值。
///
/// 计算域与量化口径与 `Painter::color_matrix_region` 逐字相同：输入归一化到 [0,1] 的 sRGB
/// 通道值，乘加后 `std::clamp` 夹取，再以 `int(v × 255.0F + 0.5F)` 折回 8bit；`s >= 1` 直写，
/// 否则走 `p + int(s × (n − p))` 的向零截断插值。
/// @param px 像素首字节（四通道，原地写回）。
/// @param rows 展开后的矩阵系数。
/// @param s 生效强度 [0,1]（含形状与裁剪覆盖度的折算结果）。
inline auto apply_color_matrix(std::uint8_t *px, const ColorMatrixRows &rows, float s) -> void {
    const float fr = static_cast<float>(px[0]) / 255.0F;
    const float fg = static_cast<float>(px[1]) / 255.0F;
    const float fb = static_cast<float>(px[2]) / 255.0F;
    const float fa = static_cast<float>(px[3]) / 255.0F;
    const float out_r =
        std::clamp((rows.v[0] * fr) + (rows.v[1] * fg) + (rows.v[2] * fb) + (rows.v[3] * fa) + rows.v[4], 0.0F, 1.0F);
    const float out_g =
        std::clamp((rows.v[5] * fr) + (rows.v[6] * fg) + (rows.v[7] * fb) + (rows.v[8] * fa) + rows.v[9], 0.0F, 1.0F);
    const float out_b = std::clamp(
        (rows.v[10] * fr) + (rows.v[11] * fg) + (rows.v[12] * fb) + (rows.v[13] * fa) + rows.v[14], 0.0F, 1.0F);
    const float out_a = std::clamp(
        (rows.v[15] * fr) + (rows.v[16] * fg) + (rows.v[17] * fb) + (rows.v[18] * fa) + rows.v[19], 0.0F, 1.0F);
    // NOLINTNEXTLINE(bugprone-incorrect-roundings) x ∈ [0,1]，+0.5 精确，截断即四舍五入（同 gamma_lut 口径）
    const int nr = static_cast<int>((out_r * 255.0F) + 0.5F);
    // NOLINTNEXTLINE(bugprone-incorrect-roundings) 同上
    const int ng = static_cast<int>((out_g * 255.0F) + 0.5F);
    // NOLINTNEXTLINE(bugprone-incorrect-roundings) 同上
    const int nb = static_cast<int>((out_b * 255.0F) + 0.5F);
    // NOLINTNEXTLINE(bugprone-incorrect-roundings) 同上
    const int na = static_cast<int>((out_a * 255.0F) + 0.5F);
    if (s >= 1.0F) {
        px[0] = aurora::saturate_u8(nr);
        px[1] = aurora::saturate_u8(ng);
        px[2] = aurora::saturate_u8(nb);
        px[3] = aurora::saturate_u8(na);
        return;
    }
    px[0] = aurora::saturate_u8(px[0] + static_cast<int>(s * static_cast<float>(nr - px[0])));
    px[1] = aurora::saturate_u8(px[1] + static_cast<int>(s * static_cast<float>(ng - px[1])));
    px[2] = aurora::saturate_u8(px[2] + static_cast<int>(s * static_cast<float>(nb - px[2])));
    px[3] = aurora::saturate_u8(px[3] + static_cast<int>(s * static_cast<float>(na - px[3])));
}
// NOLINTEND(*-pro-bounds-*, *-narrowing-*)

/// @brief 32 位整数混淆（murmur3 finalizer 形态）：纯整型、跨平台逐位确定。
/// @param x 输入混合值。
/// @return 打散后的值。
inline auto mix_u32(std::uint32_t x) -> std::uint32_t {
    x += 0x9E3779B9U;
    x = (x ^ (x >> 16U)) * 0x21F0AAADU;
    x = (x ^ (x >> 15U)) * 0x735A2D97U;
    return x ^ (x >> 15U);
}

/// @brief 确定性噪声取值：同一 `(seed, cell)` 恒得同一字节。
///
/// 胞元坐标由调用方按**绝对物理像素 ÷ 胞元边长**求得，故同一区域内图案不随脏区收缩而位移。
/// 负胞元坐标经 `uint32_t` 转换按补码参与混淆（C++20 起实现定义行为已固定为补码），仍确定。
/// @param seed 调用方种子。
/// @param cell_x 胞元列号。
/// @param cell_y 胞元行号。
/// @return 灰度噪声值 0..255（取混淆结果最高字节，该字节 avalanche 最充分）。
inline auto noise_byte(std::uint32_t seed, std::int32_t cell_x, std::int32_t cell_y) -> std::uint8_t {
    const auto cx = static_cast<std::uint32_t>(cell_x);
    const auto cy = static_cast<std::uint32_t>(cell_y);
    const std::uint32_t h = mix_u32(seed ^ ((cx * 0x27D4EB2FU) + (cy * 0x165667B1U)));
    return static_cast<std::uint8_t>(h >> 24U);
}

/// @brief 椭圆近似符号距离：负值在内、正值在外，量纲为像素。
///
/// 归一化半径 `sqrt(nx² + ny²)` 与 1 的差乘以短半轴，作为到边界的近似距离。这是抗锯齿
/// 覆盖度用的近似核（与既有扇形 / 圆角盒 SDF 同属「逐像素求距离后 `saturate(0.5 − d)`」一族），
/// 在长宽比悬殊时低估距离、边缘羽化略宽，但填充集合与精确隐式方程一致（差半像素内）。
/// @param x 采样点 x（物理像素）。
/// @param y 采样点 y（物理像素）。
/// @param cx 中心 x。
/// @param cy 中心 y。
/// @param rx 水平半轴（像素，> 0）。
/// @param ry 垂直半轴（像素，> 0）。
/// @return 近似符号距离（像素）。
inline auto sd_ellipse(float x, float y, float cx, float cy, float rx, float ry) -> float {
    const float nx = (x - cx) / rx;
    const float ny = (y - cy) / ry;
    const float r = std::sqrt((nx * nx) + (ny * ny)) - 1.0F;
    return r * std::min(rx, ry);
}

}  // namespace aurora::detail
