#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "aurora/event/event.h"
#include "aurora/event/keycode.h"

namespace aurora::window::detail {

/// @brief 终端字节流 → `aurora::Event` 的增量折算器（零平台头，可在无头 CI 逐字节喂入断言）。
///
/// 职责边界：只做「字节 → 语义事件」的纯解析；stdin 读取、终端模式与事件上抛由
/// `TuiSurface` 负责。残缺的转义序列/UTF-8 序列保留在内部缓冲区，等下一次 `feed()`
/// 补齐后再产出，不丢字节。支持：按键与修饰组合、CSI/SS3 功能键与方向键、SGR 1006
/// 鼠标（含滚轮）、UTF-8 文本输入与组合附加符。
/// @note Thread: main-thread only
/// @note Side-effects: none
class TuiInputTranslator {
  public:
    /// @brief 事件产出的同步回调（事件对象生命周期仅限回调期间）。
    using Emit = std::function<void(Event &)>;

    /// @brief 构造：格尺寸用于把终端列/行坐标折算成逻辑 dp。
    /// @param cell_width 单格宽（逻辑 dp）。
    /// @param cell_height 单格高（逻辑 dp）。
    explicit TuiInputTranslator(int cell_width = 8, int cell_height = 16);

    /// @brief 更新格尺寸（终端 resize 后坐标折算基准同步更新）。
    /// @param cell_width 单格宽（逻辑 dp）。
    /// @param cell_height 单格高（逻辑 dp）。
    auto set_cell_size(int cell_width, int cell_height) -> void;

    /// @brief 增量喂入字节：尽可能多地解析并同步产出事件。
    /// @param data 字节基址（可为空，仅用于冲刷已完整序列）。
    /// @param size 字节数。
    /// @param emit 事件产出回调。
    auto feed(const std::uint8_t *data, std::size_t size, const Emit &emit) -> void;

    /// @brief 当前尚待补齐的字节数（诊断 / 测试断言用）。
    /// @return 内部缓冲中的残留字节数。
    [[nodiscard]] auto pending_size() const -> std::size_t { return pending_.size(); }

  private:
    /// @brief 尝试从 `pos` 解析一个转义序列；不足一帧时返回 false 且不推进游标。
    /// @param pos 当前字节下标（输入输出）。
    /// @param emit 事件产出回调。
    /// @return 解析完成并推进游标为 true；需要更多字节为 false。
    auto parse_escape(std::size_t &pos, const Emit &emit) -> bool;
    /// @brief 解析 CSI 序列体（不含 `ESC [`）。
    /// @param payload 参数字节（可能含 `<` 鼠标前缀）。
    /// @param final_byte 终止字节（0x40~0x7E）。
    /// @param emit 事件产出回调。
    auto parse_csi(const std::string &payload, char final_byte, const Emit &emit) -> void;
    /// @brief 解析 SGR 1006 鼠标序列体（`<b;x;y`）。
    /// @param payload `<` 之后的参数串。
    /// @param final_byte `M`（按下/移动）或 `m`（抬起）。
    /// @param emit 事件产出回调。
    auto parse_mouse(const std::string &payload, char final_byte, const Emit &emit) const -> void;
    /// @brief 产出一个按键事件。
    /// @param key 逻辑键码。
    /// @param mods 修饰位。
    /// @param emit 事件产出回调。
    static auto emit_key(KeyCode key, ModifierKey mods, const Emit &emit) -> void;
    /// @brief 产出一个文本输入事件。
    /// @param text UTF-8 文本。
    /// @param emit 事件产出回调。
    static auto emit_text(std::string text, const Emit &emit) -> void;

    std::string pending_;  ///< 跨次喂入保留的残缺序列
    int cell_w_ = 8;  ///< 单格宽（逻辑 dp）
    int cell_h_ = 16;  ///< 单格高（逻辑 dp）
};

}  // namespace aurora::window::detail
