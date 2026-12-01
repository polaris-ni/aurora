#pragma once

/// @brief 材质效果参数类型：区域级背景滤镜 / 折射 / 颜色矩阵 / 形状阴影 / 渐变描边 / 噪声。
///
/// 本头只承载**纯数据参数**（spec），不包含绘制逻辑；绘制入口见 `Painter` 的
/// `*_region` / `draw_*` 原语，声明式入口见 `Modifier` 的同名工厂。参数经
/// `DisplayList` 数据池录制回放，软件路径为唯一像素基准（规格 §8 渲染）。
/// 所有长度类字段单位为逻辑 dp；所有效果默认值与对应旧原语的旧行为等价。

#include <array>
#include <cstdint>
#include <vector>

#include "aurora/core/color.h"
#include "aurora/render/blend.h"

namespace aurora {

/// @brief sRGB 空间 4x5 颜色矩阵（行主序，第 5 列为偏移）。
///
/// 输入为归一化 [0,1] 的 sRGB 通道值（像素值 / 255），输出同域，写回时夹取 [0,1]
/// 并四舍五入到 8bit。四行分别作用于 R / G / B / A 输出通道；每行前四列为输入
/// R / G / B / A 的系数，第 5 列为加性偏移。矩阵为跨通道运算，不能退化为逐通道
/// 查表，故实现为逐像素浮点乘加（确定性口径见 `Painter::color_matrix_region`）。
struct ColorMatrix {
    /// @brief 行主序元素，共 4 行 x 5 列 = 20 个标量；`m[row * 5 + col]`。
    std::array<float, 20> m{};

    /// @brief 构造单位矩阵：输出逐位等于输入（实现走快速路径，像素不动）。
    /// @return 4x5 单位矩阵。
    [[nodiscard]] static auto identity() -> ColorMatrix {
        ColorMatrix out;
        out.m = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F,
                 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F};
        return out;
    }

    /// @brief 构造饱和度矩阵（Rec.709 亮度权重）。
    /// @param s 饱和度倍率；1 = 不变（单位阵），0 = 灰度（三通道相等），>1 过饱和。
    /// @return 对应的 4x5 矩阵；alpha 行保持单位。
    [[nodiscard]] static auto saturation(float s) -> ColorMatrix {
        // Rec.709 亮度权重；s=0 时三行退化为同一行（灰度），s=1 时为单位阵。
        constexpr float lum_r = 0.213F;
        constexpr float lum_g = 0.715F;
        constexpr float lum_b = 0.072F;
        const float lr = (1.0F - s) * lum_r;
        const float lg = (1.0F - s) * lum_g;
        const float lb = (1.0F - s) * lum_b;
        ColorMatrix out;
        out.m = {lr + s, lg,      lb,      0.0F, 0.0F,
                 lr,      lg + s,  lb,      0.0F, 0.0F,
                 lr,      lg,      lb + s,  0.0F, 0.0F,
                 0.0F,    0.0F,    0.0F,    1.0F, 0.0F};
        return out;
    }

    /// @brief 构造亮度矩阵（加性偏移）。
    /// @param b 亮度偏移 [-1,1]；作用在归一化通道值上（0.5 即整体提半档）。
    /// @return 对应的 4x5 矩阵；对角保持 1，第 5 列为 b。
    [[nodiscard]] static auto brightness(float b) -> ColorMatrix {
        ColorMatrix out = identity();
        out.m[4] = b;
        out.m[9] = b;
        out.m[14] = b;
        return out;
    }

    /// @brief 构造对比度矩阵（围绕 0.5 灰点缩放）。
    /// @param c 对比度倍率；1 = 不变（单位阵），0 = 全灰（0.5 灰点），>1 拉开对比。
    /// @return 对应的 4x5 矩阵；对角为 c，第 5 列为 0.5 - c * 0.5。
    [[nodiscard]] static auto contrast(float c) -> ColorMatrix {
        ColorMatrix out = identity();
        out.m[0] = c;
        out.m[6] = c;
        out.m[12] = c;
        const float offset = 0.5F - (c * 0.5F);
        out.m[4] = offset;
        out.m[9] = offset;
        out.m[14] = offset;
        return out;
    }
};

namespace detail {
/// @brief 4x5 仿射行向量颜色矩阵右乘：`out = a * b`（先作用 b，再作用 a）。
/// @param a 外层矩阵（后作用）。
/// @param b 内层矩阵（先作用）。
/// @return 乘积矩阵；第 5 列按仿射偏移合成（`a` 的偏移列直加）。
[[nodiscard]] inline auto color_matrix_mul(const ColorMatrix &a, const ColorMatrix &b) -> ColorMatrix {
    ColorMatrix out;
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t col = 0; col < 5; ++col) {
            float acc = 0.0F;
            for (std::size_t k = 0; k < 4; ++k) {
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index) 4x5 平铺矩阵按运行时行列下标访问
                const float av = a.m[(row * 5U) + k];
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index) 同上
                const float bv = b.m[(k * 5U) + col];
                acc += av * bv;
            }
            if (col == 4U) {
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index) 同上
                acc += a.m[(row * 5U) + 4U];
            }
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index) 同上
            out.m[(row * 5U) + col] = acc;
        }
    }
    return out;
}
}  // namespace detail

/// @brief 颜色调整参数（饱和度 / 亮度 / 对比度的便捷组合）。
///
/// 组合顺序定稿为**先饱和、再亮度、后对比**（矩阵右乘：`M = M_contrast * M_brightness *
/// M_saturation`），与 CSS `filter` 中三个函数按声明序叠加的最常见写法（先 saturate）一致。
struct ColorAdjust {
    float saturation = 1.0F;  ///< 饱和度倍率（1 = 不变；0 = 灰度）。
    float brightness = 0.0F;  ///< 亮度偏移 [-1,1]（0 = 不变）。
    float contrast = 1.0F;  ///< 对比度倍率（1 = 不变）。

    /// @brief 组合为单一 4x5 颜色矩阵。
    /// @return 按定稿顺序右乘后的矩阵；全默认值时等于 `ColorMatrix::identity()`。
    [[nodiscard]] auto matrix() const -> ColorMatrix {
        const ColorMatrix sat = ColorMatrix::saturation(saturation);
        const ColorMatrix bright = ColorMatrix::brightness(brightness);
        const ColorMatrix contr = ColorMatrix::contrast(contrast);
        return detail::color_matrix_mul(contr, detail::color_matrix_mul(bright, sat));
    }
};

/// @brief 背景滤镜参数（毛玻璃 + 颜色调整 + 染色）。
///
/// 作用区域由调用点给定；`corner_radius > 0` 时按圆角矩形形状生效（形状外像素不写、
/// 不参与采样），`respect_shape = false` 时退化为矩形行为（与旧 `blur_region` 同口径）。
struct BackdropFilterSpec {
    float blur_radius = 0.0F;  ///< 背景模糊半径 dp（0 = 不模糊）。
    ColorAdjust adjust{};  ///< 对采样结果做颜色调整（sRGB 8bit 空间）。
    Color tint;  ///< 染色（与模糊结果按 tint_mode 混合；默认 = Color 的 NSDMI 不透明黑）。
    float tint_strength = 0.0F;  ///< 染色强度 [0,1]（0 = 不染色）。
    BlendMode tint_mode = BlendMode::Overlay;  ///< 染色混合模式（见 `BlendMode`）。
    float corner_radius = 0.0F;  ///< 形状圆角半径 dp（0 = 矩形）。
    bool respect_shape = true;  ///< true = 形状外不写、不多采；false = 退化为矩形。
};

/// @brief 背景折射参数：把形状内像素按「朝中心的方向 + 边缘带位移」重采样，模拟厚玻璃透镜。
struct RefractionSpec {
    float corner_radius = 0.0F;  ///< 形状圆角半径 dp（0 = 矩形）。
    float edge_width = 14.0F;  ///< 透镜带宽度 dp（从边界向内的位移作用带）。
    float strength = 10.0F;  ///< 边界处最大位移 dp（向内渐减到 0）。
    float chromatic_shift = 0.0F;  ///< R/B 通道附加位移 dp（色散）；0 = 关闭。
    bool respect_shape = true;  ///< true = 形状外像素不位移、不重采。
};

/// @brief 形状阴影参数（外阴影 / 内阴影共用）。
///
/// 默认值与旧 `Modifier::shadow(offset_x, offset_y, blur, color)` 的默认参数一致。
struct ShadowSpec {
    float offset_x = 0.0F;  ///< 投影水平偏移 dp（正 = 向右）。
    float offset_y = 2.0F;  ///< 投影垂直偏移 dp（正 = 向下）。
    float blur = 4.0F;  ///< 模糊半径 dp（高斯近似，复用 box blur 内核；0 = 硬边）。
    float spread = 0.0F;  ///< 形状外扩 dp（负值内收）。
    float corner_radius = 0.0F;  ///< 形状圆角半径 dp（0 = 矩形，与旧行为一致）。
    bool inner = false;  ///< true = 内阴影（只画形状边界内侧）。
    Color color{0, 0, 0, 64};  ///< 阴影颜色（含 alpha）。
};

/// @brief 描边参数（纯色档 / 渐变档）。
///
/// `colors` 非空时走渐变档（沿 `angle_deg` 方向在描边环内插值），否则用 `color` 纯色档。
struct BorderSpec {
    float width = 1.0F;  ///< 描边线宽 dp（向内描边，与旧 `draw_rounded_border` 同语义）。
    float radius = 0.0F;  ///< 圆角半径 dp（0 = 直角）。
    Color color;  ///< 纯色档颜色（`colors` 为空时生效；默认 = Color 的 NSDMI 不透明黑）。
    std::vector<Color> colors;  ///< 渐变档色标颜色（非空时优先于 `color`）。
    std::vector<float> stops;  ///< 渐变档归一化停靠 [0,1]（与 `colors` 等长）。
    float angle_deg = 0.0F;  ///< 线性渐变方向角度（度；0 = 左到右，90 = 上到下）。
};

/// @brief 噪声颗粒参数（确定性：同 seed 同参数同输出）。
struct NoiseSpec {
    float intensity = 0.0F;  ///< 噪声强度 [0,1]（0 = 无效果，输出与原图逐位一致）。
    float cell_size = 1.0F;  ///< 噪声胞元尺寸 dp（1 = 逐像素；>1 时胞元内同值）。
    std::uint32_t seed = 0;  ///< 确定性种子（同 seed 同输出；不同 seed 输出不同；≤ 16777215 时经 DisplayList 录制/回放无损）。
    BlendMode mode = BlendMode::Overlay;  ///< 噪声与底图的混合模式（见 `BlendMode`）。
};

}  // namespace aurora
