/// 测试类型: unit
/// 目标单元: src/aurora/app/detail/clipboard_change_poll.h
/// 测试说明: 覆盖 changeCount 轮询状态机的时序不变量——武装基线不派发、增量须稳定一拍才派发
/// 一次（不重复派发）、连续变化的读数重新计时、节拍闸门限制重读频度、单调回退不派发、
/// deadline 收敛口径（已到期钳到当前时刻）；纯逻辑用例，全平台编译、无 feature 宏门槛

#include <cstdint>

#include "aurora/app/detail/clipboard_change_poll.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_clipboard_change_poll {
namespace {

using clipboard::detail::ClipboardChangePoll;

}  // namespace

AURORA_TEST_CASE(armed_baseline_does_not_fire) {
    ClipboardChangePoll poll;
    poll.arm(0, 5);

    // 基线快照本身不是变更：同读数按节拍喂入，任何时刻都不派发。
    AURORA_TEST_CHECK_FALSE(poll.due(50));
    AURORA_TEST_CHECK_FALSE(poll.tick(100, 5));
    AURORA_TEST_CHECK_FALSE(poll.tick(200, 5));
    AURORA_TEST_CHECK_FALSE(poll.tick(300, 5));
}

AURORA_TEST_CASE(single_bump_fires_once_after_stable_window) {
    ClipboardChangePoll poll;
    poll.arm(0, 5);

    // 首次检出增量（节拍到期才允许重读）：稳定窗未满不派发。
    AURORA_TEST_CHECK_TRUE(poll.due(100));
    AURORA_TEST_CHECK_FALSE(poll.tick(100, 6));
    // 稳定窗内（99ms < 100ms）仍不派发；恰好满窗的下一拍派发一次。
    AURORA_TEST_CHECK_FALSE(poll.tick(199, 6));
    AURORA_TEST_CHECK_TRUE(poll.tick(200, 6));
    // 已确认后的同读数不再派发（不重复）。
    AURORA_TEST_CHECK_FALSE(poll.tick(300, 6));
    AURORA_TEST_CHECK_FALSE(poll.tick(400, 6));
}

AURORA_TEST_CASE(changing_counts_restart_stability_window) {
    ClipboardChangePoll poll;
    poll.arm(0, 5);

    // 逐格式连续写入：每个新读数把稳定计时重置，只有真正安静下来的一拍才派发。
    AURORA_TEST_CHECK_FALSE(poll.tick(100, 6));
    AURORA_TEST_CHECK_FALSE(poll.tick(200, 7));  // 读数又变：自 200 重新计时
    AURORA_TEST_CHECK_FALSE(poll.tick(299, 7));  // 99ms < 100ms
    AURORA_TEST_CHECK_TRUE(poll.tick(300, 7));  // 100ms 稳定 → 只派发这一次
    AURORA_TEST_CHECK_FALSE(poll.tick(400, 7));
}

AURORA_TEST_CASE(beat_gate_limits_reads) {
    ClipboardChangePoll poll;
    poll.arm(0, 5);

    // 节拍闸门：未到期不应发起重读（调用方据此跳过系统读数），到期即放行。
    AURORA_TEST_CHECK_FALSE(poll.due(99));
    AURORA_TEST_CHECK_TRUE(poll.due(100));
    AURORA_TEST_CHECK_FALSE(poll.tick(100, 5));
    AURORA_TEST_CHECK_FALSE(poll.due(150));
    AURORA_TEST_CHECK_TRUE(poll.due(200));
}

AURORA_TEST_CASE(regressed_count_is_ignored) {
    ClipboardChangePoll poll;
    poll.arm(0, 5);

    // changeCount 单调递增；回退（理论外情形）不进入待确认、不派发，基线不动。
    AURORA_TEST_CHECK_FALSE(poll.tick(100, 3));
    AURORA_TEST_CHECK_FALSE(poll.tick(200, 3));
    AURORA_TEST_CHECK_FALSE(poll.tick(300, 3));
}

AURORA_TEST_CASE(deadline_converges_to_next_beat) {
    ClipboardChangePoll poll;
    poll.arm(0, 5);

    // wait_events 收敛口径：未到期返回下一拍时刻，已到期钳到当前时刻（立即唤醒）。
    AURORA_TEST_CHECK_EQ(poll.deadline(50), static_cast<std::uint64_t>(100));
    AURORA_TEST_CHECK_EQ(poll.deadline(150), static_cast<std::uint64_t>(150));
    poll.tick(150, 5);
    AURORA_TEST_CHECK_EQ(poll.deadline(150), static_cast<std::uint64_t>(250));
}

}  // namespace aurora::test_cases::utest_clipboard_change_poll
