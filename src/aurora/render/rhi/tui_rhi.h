#pragma once

#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "aurora/core/color.h"
#include "aurora/render/display_list.h"
#include "aurora/render/rhi/rhi_backend.h"
#include "aurora/render/rhi/rhi_frame_sink.h"

namespace aurora::rhi {

/// @brief 终端单元格：一个语义字符 + 前景色 + 背景色（TUI 渲染的纯值产物）。
///
/// `text` 存 UTF-8 字形（通常 1 个码点，可能 1~4 字节）；宽字符（CJK / 全角）在占位格的
/// 右侧邻格留下 `continuation = true` 的延续格，其 `text` 为空串。背景 `a == 0` 表示
/// 「沿用终端默认背景」，前景同口径。纯值结构使「给定命令流 → 逐格断言」成为确定性快照。
struct TuiCell {
    std::string text = " ";  ///< 单元格字形（UTF-8）；延续格为空串
    Color fg{229, 229, 229, 255};  ///< 前景色（a == 0 表示终端默认前景）
    Color bg{0, 0, 0, 0};  ///< 背景色（a == 0 表示终端默认背景）
    bool continuation = false;  ///< 是否为宽字符右侧延续格（不独立输出字形）

    /// @brief 逐字段相等比较（确定性快照断言用）。
    /// @param o 比较对象。
    /// @return 字形、前背景色与延续标志全等时为 true。
    [[nodiscard]] auto operator==(const TuiCell &o) const -> bool {
        return text == o.text && fg == o.fg && bg == o.bg && continuation == o.continuation;
    }
};

/// @brief 终端 RHI：把 `DisplayList` 命令栅格化为 `cols × rows` 语义单元格网格。
///
/// 同时实现 `rhi::RhiFrameSink`（帧生命周期）与 `rhi::RhiBackend`（命令消费），
/// 复用 `Surface::gpu_backend()` 这一「帧级命令汇」挂点：`Window::present_root` 的
/// GPU 路径零改动即可把整帧 DisplayList 回放到本对象，`TuiSurface::present()`
/// 再把网格差分刷新到终端。网格是纯值数据，可在无头 CI 逐格断言。
/// @note Thread: main-thread only
/// @note Side-effects: none（不触碰终端；输出由 TuiSurface::present 负责）
class TuiRhi final : public RhiFrameSink, public RhiBackend {
  public:
    /// @brief 以「1 cell = cell_width × cell_height 设备像素」建立网格换算基准。
    /// @param cell_width 单格宽（设备像素，> 0）。
    /// @param cell_height 单格高（设备像素，> 0）。
    explicit TuiRhi(int cell_width = 8, int cell_height = 16);

    /// @brief 后端标识：诊断与自检用。
    /// @return 静态字符串视图 `"tui"`。
    [[nodiscard]] auto name() const -> std::string_view override { return "tui"; }

    /// @brief 命令消费面：本对象自身即命令汇。
    /// @return 指向本对象的 `RhiBackend` 引用。
    [[nodiscard]] auto backend() -> RhiBackend & override { return *this; }

    /// @brief 开始一帧：按设备尺寸与格尺寸重建并清空网格，复位裁剪栈。
    /// @param device_width 呈现目标设备像素宽度。
    /// @param device_height 呈现目标设备像素高度。
    /// @param scale 设备像素 / 逻辑 dp 比例（命令坐标按此折算到格位）。
    /// @return 恒 true（终端网格无初始化失败路径）。
    [[nodiscard]] auto begin_frame(int device_width, int device_height, float scale) -> bool override;

    /// @brief 结束一帧：网格已处于可呈现态（本实现无需额外收口）。
    auto end_frame() -> void override {}

    /// @brief 提交一条命令：按 `CmdKind` 写入网格；未支持的命令跳过并恰记一次 WARN。
    /// @param cmd 命令（几何 / 颜色 / 标量）。
    /// @param data 该命令引用的变长数据（文本 / 渐变色标等）。
    auto submit(const DrawCmd &cmd, const CmdData &data) -> void override;

    /// @brief 能力位：终端后端不兑现任何 GPU / 效果能力，全部置 false。
    /// @return 全 false 的能力位。
    [[nodiscard]] auto capabilities() const -> RhiCapabilities override { return {}; }

    /// @brief 当前网格列数。
    /// @return 列数（恒 ≥ 1）。
    [[nodiscard]] auto cols() const -> int { return cols_; }

    /// @brief 当前网格行数。
    /// @return 行数（恒 ≥ 1）。
    [[nodiscard]] auto rows() const -> int { return rows_; }

    /// @brief 取指定格的只读引用（越界返回哨兵空格的静态引用）。
    /// @param col 列下标（0 起）。
    /// @param row 行下标（0 起）。
    /// @return 单元格引用；越界时为常量哨兵。
    [[nodiscard]] auto cell(int col, int row) const -> const TuiCell &;

    /// @brief 整个网格的只读视图（TuiSurface 差分刷新用）。
    /// @return 以行主序存放的 `cols × rows` 单元格数组。
    [[nodiscard]] auto cells() const -> const std::vector<TuiCell> & { return cells_; }

    /// @brief 指定命令类型是否已记录过「不支持」告警（每类恰一次）。
    /// @param kind 命令类型。
    /// @return 已告警为 true；否则 false。
    [[nodiscard]] auto warn_count(CmdKind kind) const -> std::size_t;

    /// @brief 网格矩形（半开区间 `[x0, x1) × [y0, y1)`）。
    struct CellRect {
        int x0 = 0;  ///< 左边界（含）
        int y0 = 0;  ///< 上边界（含）
        int x1 = 0;  ///< 右边界（不含）
        int y1 = 0;  ///< 下边界（不含）
    };

  private:
    /// @brief 逻辑矩形 → 格位矩形（向外取整并夹到网格范围）。
    /// @param r 逻辑 dp 矩形。
    /// @return 夹取后的格位矩形（可能为空）。
    [[nodiscard]] auto to_cell_rect(const Rect &r) const -> CellRect;
    /// @brief 当前裁剪区（裁剪栈顶；栈空视为整幅网格）。
    /// @return 当前裁剪格位矩形。
    [[nodiscard]] auto current_clip() const -> const CellRect &;
    /// @brief 格位是否落在当前裁剪区内。
    /// @param col 列下标。
    /// @param row 行下标。
    /// @return 在裁剪区内为 true。
    [[nodiscard]] auto visible(int col, int row) const -> bool;
    /// @brief 取可写格引用（调用方须先确认在网格范围内）。
    /// @param col 列下标。
    /// @param row 行下标。
    /// @return 单元格可变引用。
    [[nodiscard]] auto mutable_cell(int col, int row) -> TuiCell &;
    /// @brief 清掉覆盖指定格位的宽字符跨度（含向左的延续格与向右的延续格）。
    /// @param col 列下标。
    /// @param row 行下标。
    auto clear_wide_span(int col, int row) -> void;
    /// @brief 写入一个字形（按显示宽度占 1 或 2 格）。
    /// @param col 起始列。
    /// @param row 行。
    /// @param glyph UTF-8 字形。
    /// @param cells 占用格数（1 或 2）。
    /// @param fg 前景色。
    /// @param bg 背景色（透传当前格背景：文字不应抹掉已铺底色）。
    auto write_glyph(int col, int row, std::string_view glyph, int cells, const Color &fg, const Color &bg) -> void;
    /// @brief 用纯色填充格位矩形。
    /// @param r 格位矩形。
    /// @param color 填充色。
    auto fill_cells(const CellRect &r, const Color &color) -> void;
    /// @brief 用框线字符描边格位矩形。
    /// @param r 格位矩形。
    /// @param color 线色。
    auto stroke_border(const CellRect &r, const Color &color) -> void;
    /// @brief 记录一次「不支持命令」告警（同类仅首次真正写日志）。
    /// @param kind 命令类型。
    /// @param label 诊断标签。
    auto warn_unsupported(CmdKind kind, std::string_view label) -> void;

    int cell_w_ = 8;  ///< 单格宽（设备像素）
    int cell_h_ = 16;  ///< 单格高（设备像素）
    float scale_ = 1.0F;  ///< 设备像素 / 逻辑 dp
    int cols_ = 1;  ///< 网格列数
    int rows_ = 1;  ///< 网格行数
    std::vector<TuiCell> cells_;  ///< 行主序网格
    std::vector<CellRect> clips_;  ///< 裁剪栈（恒非空；栈顶为当前区）
    std::unordered_set<int> warned_;  ///< 已告警的命令类型（按 int 存，避免额外哈希依赖）
};

}  // namespace aurora::rhi
