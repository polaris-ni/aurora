// 内部头（不属于公共 API 面）：字形位图整块混合通道。
// 仅在库实现内使用；消费者不应包含本头。
#pragma once

#include <cstdint>

#include "aurora/core/color.h"
#include "aurora/render/painter.h"

namespace aurora::detail {

/// @brief Painter 的字形混合内部通道：把一块覆盖率位图（多行）一次交给栅格内核。
///
/// 文本发射端逐字形调用一次即可，替代「逐行调用 `blend_subpixel_span`」——后者每行都要重走
/// 入口检查、裁剪判定与源色查表，而字形位图往往只有十几行、每行不足十字，固定开销压过像素本身。
/// 混合口径、裁剪语义与逐行调用 `blend_subpixel_span` 逐字节一致（本通道即其唯一实现）。
struct GlyphBlitAccess {
    /// @brief 把覆盖率位图整块混合到画布。
    /// @param painter 目标绘制器。
    /// @param x0 位图左上角 x（物理像素）。
    /// @param y0 位图左上角 y（物理像素）。
    /// @param c 文字颜色（alpha 参与混合）。
    /// @param src 位图首字节：Gray 模式每像素 1 字节，LCD 模式每像素 3 字节（RGB 子像素）。
    /// @param w 位图宽（逻辑像素列数）。
    /// @param h 位图行数。
    /// @param pitch 位图行步长（字节）：Gray = w，LCD = w × 3。
    /// @param lcd true = LCD 三通道子像素覆盖率。
    /// @param src_alpha 源 alpha 归一因子（矩形裁剪且等于 1 时才走批量混合）。
    static auto blend_block(Painter &painter, int x0, int y0, Color c, const std::uint8_t *src, int w, int h, int pitch,
                            bool lcd, float src_alpha) -> void;

    /// @brief 把一块**自带颜色**的预乘 BGRA 位图整块混合到画布（彩色字形）。
    /// @param painter 目标绘制器。
    /// @param x0 位图左上角 x（物理像素）。
    /// @param y0 位图左上角 y（物理像素）。
    /// @param src 位图首字节：每像素 4 字节，内存序 B,G,R,A，alpha 已预乘。
    /// @param w 位图宽（像素列数）。
    /// @param h 位图行数。
    /// @param pitch 位图行步长（字节）。
    static auto blend_color_block(Painter &painter, int x0, int y0, const std::uint8_t *src, int w, int h, int pitch)
        -> void;
};

}  // namespace aurora::detail
