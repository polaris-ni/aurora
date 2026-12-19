#pragma once

// 剪贴板 changeCount 轮询状态机：**内部头**（与 `clipboard_backend.h` 同列于 detail/）。
//
// macOS 的 `NSPasteboard` 没有系统变更通知，只有单调递增的 `changeCount` 读数（廉价 XPC 往返）。
// 本头把「按节拍重读读数 → 检测增量 → 稳定一拍才派发一次」的时序裁决收成**纯状态机**：不含任何
// AppKit 对象与系统调用，输入是时间戳与读数、输出是「此刻是否派发」，供单测直接钉时序不变量；
// NSPasteboard 读取与派发壳保留在 `macos_clipboard.cpp`。
//
// 口径（CHG-105 契约面）：
// - 节拍：相邻两次重读的最小间隔 `AURORA_BEAT_INTERVAL_MS`；调用方可以每帧都调 `tick`，状态机自行按
//   节拍闸门跳过未到期读数（空闲期由 `wait_events` 收敛到 `deadline` 承担）。
// - 稳定确认：检测到读数变化后不立即派发，须读数在 `AURORA_STABLE_WINDOW_MS` 内不再变化才派发一次——
//   合并复制工具逐格式多次 bump 造成的事件风暴。
// - 单调性：`changeCount` 单调递增，回退（理论上不该发生）视同「回到已确认值」不派发。
//
// 门控：无。本头在所有平台编译（含 wasm），不引任何平台头；单线程 UI 契约（无锁）。

#include <cstdint>

namespace aurora::clipboard::detail {

/// @brief changeCount 轮询状态机（纯时序裁决，无副作用；`tick` 的 true 返回即「派发一次」）。
struct ClipboardChangePoll {
    /// @brief 相邻两次重读的最小间隔（毫秒）。
    ///
    /// 取值理由：`changeCount` 读取是跨进程 XPC 往返，单次微秒级；100ms 在「外部复制后 UI 感知」
    /// 与「空闲期唤醒频度」之间取衡——派发延迟上界为节拍 + 稳定窗 ≈ 两个节拍。
    static constexpr std::uint64_t AURORA_BEAT_INTERVAL_MS = 100;
    /// @brief 稳定确认窗（毫秒）：读数停止变化的持续时长，达到即派发一次。
    static constexpr std::uint64_t AURORA_STABLE_WINDOW_MS = 100;

    std::uint64_t last_seen = 0;  ///< 最近一次确认过的 changeCount（基线）
    bool pending = false;  ///< 已检测到增量、等待稳定确认
    std::uint64_t pending_count = 0;  ///< 待确认的读数
    std::uint64_t pending_since = 0;  ///< 该读数首次被观测到的时间（稳定计时起点）
    std::uint64_t next_due = 0;  ///< 下一次允许重读的时间（节拍闸门）

    /// @brief 以当前读数为基线武装状态机（登记监听后的首个快照；基线变化不派发）。
    /// @param now 当前时间戳（毫秒）
    /// @param count 当前 changeCount
    auto arm(std::uint64_t now, std::uint64_t count) -> void {
        last_seen = count;
        pending = false;
        pending_count = count;
        pending_since = now;
        next_due = now + AURORA_BEAT_INTERVAL_MS;
    }

    /// @brief 是否已到下一次重读时刻（节拍闸门；调用方据此决定是否真的去读系统读数）。
    /// @param now 当前时间戳（毫秒）
    /// @return 到期（应重读）为 true
    [[nodiscard]] auto due(std::uint64_t now) const -> bool { return now >= next_due; }

    /// @brief 喂入一次重读结果，裁决是否派发。
    ///
    /// 每次调用推进节拍闸门（无论读数是否变化）。读数有增量则进入 / 刷新待确认态；待确认读数
    /// 持续 `AURORA_STABLE_WINDOW_MS` 不再变化时派发一次并把基线推进到该读数。
    /// @param now 当前时间戳（毫秒）
    /// @param count 本次读到的 changeCount
    /// @return 本调用应派发一次 `ContentChanged` 时为 true（其余情况恒 false）
    auto tick(std::uint64_t now, std::uint64_t count) -> bool {
        next_due = now + AURORA_BEAT_INTERVAL_MS;
        if (count > last_seen) {
            if (!pending || pending_count != count) {
                pending = true;
                pending_count = count;
                pending_since = now;  // 新读数重新计时：稳定窗自该值首次出现起算
            }
        }
        // 读数回退（理论上不该发生）视同「回到已确认值之下」，不进入待确认、不派发。
        if (pending && count == pending_count && now - pending_since >= AURORA_STABLE_WINDOW_MS) {
            last_seen = count;
            pending = false;
            return true;
        }
        return false;
    }

    /// @brief 下一次重读时刻（供 `wait_events` 把分段超时收敛到节拍；空闲期感知的落点）。
    /// @param now 当前时间戳（毫秒），仅用于把已到期时刻钳到「立即」
    /// @return 下次重读的时间戳；已到期时为 `now`
    [[nodiscard]] auto deadline(std::uint64_t now) const -> std::uint64_t { return now >= next_due ? now : next_due; }
};

}  // namespace aurora::clipboard::detail
