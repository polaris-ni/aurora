// 内部头（不属于公共 API 面）：滚动离屏缓冲的可见行段搬移通道。
// 仅供 `Scroll` 的增量重锚使用；消费者不应包含本头。
#pragma once

#include <utility>

namespace aurora {

class Painter;

namespace detail {

/// @brief Painter 的离屏缓冲行搬移内部通道：把「只搬可见行段」转给私有实现。
///
/// `Painter::shift_pixels` 搬整块缓冲；滚动重锚只需搬新视口内仍可由旧视口像素覆盖的行，
/// 视口之外的缓冲行从不参与合成，搬移它们纯属带宽浪费（3 屏缓冲时占总搬移量的 2/3）。
struct ScrollShiftAccess {
    /// @brief 平移缓冲中目标行区间 `[dst_y0, dst_y1)`（物理行）的像素。
    ///        源行 = 目标行 − `lround(dy * scale)`，与 `Painter::shift_pixels` 同一取整口径。
    /// @param paint 目标绘制器（必须是直绘态；录制态静默忽略）。
    /// @param dy 逻辑 dp 位移（>0 = 内容下移）。
    /// @param dst_y0 目标行区间起点（物理行，含）。
    /// @param dst_y1 目标行区间终点（物理行，不含）。
    /// @return 实际搬移的物理行区间 `[lo, hi)`；无搬移（位移取整为 0 / 区间为空）时 `lo == hi`。
    static auto shift_rows(Painter &paint, float dy, int dst_y0, int dst_y1) -> std::pair<int, int>;
};

}  // namespace detail
}  // namespace aurora
