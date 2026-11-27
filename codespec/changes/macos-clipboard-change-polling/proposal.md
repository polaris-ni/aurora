# CHG-099 macOS 剪贴板变更监听：changeCount 轮询节拍补齐 ContentChanged

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-099 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/app/detail/macos_clipboard.{h,cpp}` 新增轮询组件并填报 `set_change_listener` 槽位；`src/aurora/window/macos_surface.cpp` 的 `poll_platform_events` 挂节拍与 `wait_events` 超时收敛；`include/aurora/app/clipboard.h` 的「不谎报」注释口径；`codespec/errors.toml` 的 `clipboard-listen-unsupported` hint 与生成物重生成；`codespec/ERROR_CATALOG.md` 对应行；`codespec/specification/06-app-platform.md` §8.2 监听陈述；`tools/verify/macos_clipboard_live_probe.mm` 断言反转；`tests/unit` 与 `tests/framework` 相应增改；根目录 `CHANGELOG.md` Unreleased 条目。不新增公共类型 / 错误码；不改 Win32 / X11 / Wayland 监听通路与所有权丢失语义。 |

## 动机

1. **macOS 监听缺位是机制性自缚而非平台不可行。** `NSPasteboard` 确无变更通知，但 `changeCount` 单调递增且读取为廉价 XPC 往返——「无通知」只排除推送型监听，不排除轮询型感知。现状 `macos_clipboard.cpp:388-399` 刻意不填 `set_change_listener`，`ContentChanged` 如实报 `clipboard-listen-unsupported`（`errors.toml:916-924` hint 明言「库刻意不把它变成监听器」），导致 macOS 上 `Clipboard::on_event(ContentChanged)` 的消费链（如拖出文件后的感知、外部复制联动）整体缺位，与 Win32（`AddClipboardFormatListener`）、X11（XFIXES）、Wayland（selection 事件）三腿能力不对齐。

2. **macOS 已有帧循环节拍挂点与「系统事件→进程态→帧循环消费」范式。** `MacOSSurface::poll_platform_events`（`macos_surface.cpp:1268-1288`）每帧泵事件且已有逐帧 tick 先例（`drag->tick()`）；`wait_events`（:1290-1305）有 1000ms 分段兜底，与 X11 / Wayland 的 deadline 收敛不同源——收敛到轮询节拍即得空闲期感知，不引入线程、不引入新事件源。既有 `changeCount` 用法（写要约记录、`pasteboardFinishedWithDataProvider:` 区分「供完」与「易主」）证明该读数在所有权语义中已可信。

3. **语义反转必须全链同步，不留「半谎报」。** 轮询落地后 macOS 不再报 `clipboard-listen-unsupported`，契约层「不谎报」条款（`clipboard.h:233-241`、规格 §8.2 :833-843）、错误码 hint、ERROR_CATALOG、真机探针断言（`macos_clipboard_live_probe.mm:180-183` 钉「macOS 报 unsupported」）六处口径必须同批改写，否则文档与实现分叉——这正是本变更属契约级、须先立提案的原因。

## 变更内容

### 1 轮询节拍组件（纯状态机，可注入测试）

`macos_clipboard` 内新增轮询状态机：登记监听时快照当前 `changeCount`；`tick(now)` 按固定节拍（100ms 量级常量，就地注释申报取值理由）重读 `changeCount`；检测到增量后不立即派发——须连续一个节拍读数稳定才 `fire_change()` 一次（合并在同一节拍内的多次外部写入，避免复制工具逐格式多次 bump 造成事件风暴）。状态机收敛为纯函数/纯结构（输入 `now` / 上次读数 / 待定时间戳，输出是否派发），不依赖 AppKit 对象，供单测直接钉时序不变量；NSPasteboard 读取与派发壳保留在 `.cpp` 内。

### 2 槽位填报与节拍挂点

`install_platform_backend()` 填报 `set_change_listener`（macOS 上 `NSPasteboard.general` 恒在，`probe` 恒支持）；注销时退位并停拍。节拍驱动挂 `MacOSSurface::poll_platform_events` 每帧调用（与 `drag->tick()` 同段）；进程级单拍——多窗口共享同一轮询状态，重复挂接幂等。无窗口期感知由 §3 的超时收敛承担，不引入独立线程。

### 3 wait_events 超时收敛到轮询节拍

`wait_events` 分段兜底从恒 1000ms 改为：监听激活时以「下一节拍到期时刻」封顶分段超时（与 X11 / Wayland 的 poll deadline 收敛同构），监听未激活保持现口径。空闲应用因此仍按节拍醒来泵剪贴板变化，帧循环与空闲节拍双路驱动，不改变事件分派语义。

### 4 契约口径反转与生成物同步

- `clipboard.h` 注释：`set_change_listener` 槽位说明从「macOS 报 unsupported」改为「macOS 经 changeCount 轮询感知，典型派发延迟不超过两个节拍」，`on_event` 的「不谎报」段同步。
- `errors.toml` 的 `clipboard-listen-unsupported` hint 改写为「无监听机制的后端如实申报（macOS 已由 changeCount 轮询覆盖）」，重生成 `error_codes.gen.h`；`ERROR_CATALOG.md` 对应行同步。
- 规格 §8.2：失败口径表、`on_event` 陈述、macOS 接线现状行三处改写，新增节拍与去抖口径的跨后端契约陈述（节拍数值、稳定确认、空闲期收敛均属契约面）。
- 真机探针 `macos_clipboard_live_probe.mm` 的「macOS 报 unsupported」断言反转为「受支持且注册退位幂等」。

### 5 不变面

不新增公共类型 / 错误码；不改 `ClipboardEventKind` 与事件多播语义（CHG-clipboard-event-multicast 口径）；不改所有权丢失语义（`OwnershipLost` 仍由 `pasteboardFinishedWithDataProvider:` + `changeCount` 判定，与本轮询互不重入——写要约场景由既有记录位先行分流）；不改 Win32 / X11 / Wayland 监听通路；不改 `wait_events` 无监听时的行为。

### 6 测试与验证策略

- **纯状态机单测**：新 `utest_macos_clipboard_poll.cpp`（套件名=文件 stem；非 macOS 构建整文件 `AURORA_TEST_SKIP`，对齐既有平台测试范式）钉：检测增量后须稳定一节拍才派发一次、无增量不派发、注销停拍、节拍常量口径。
- **契约层回归**：`utest_clipboard.cpp` 既有 ContentChanged / 多播用例全绿；memory 后端「有机制/无机制」两态口径不动。
- **真机段**：`macos_clipboard_live_probe.mm` 更新后随既有真机验证流程执行（外部 `pbcopy` 写入 → 探针窗口空闲等待 → 断言收到 `ContentChanged`），本机 macOS 可真跑。
- **门禁**：`check_api_schema_sync`（errors.toml 改动触发生成物同步）、文档三项门禁、改动 TU 增量 lint、format-check。

## 验收判据

1. macOS 构建下 `set_change_listener` 填报成立：`Clipboard::on_event(ContentChanged)` 不再报 `clipboard-listen-unsupported`；退位幂等、重复注册不叠加。
2. 纯状态机单测全绿且覆盖上述时序不变量；`utest_clipboard` 既有用例回归全绿。
3. 真机探针按 §6 真跑通过（外部进程写入在空闲期被感知），派发延迟实测不超过两个节拍量级。
4. 生成物与错误目录同步：`error_codes.gen.h` 重生成后与 `errors.toml` 一致，`ERROR_CATALOG.md` hint 与之一句不差。
5. 契约文档四处口径（clipboard.h 注释、errors hint、规格 §8.2、探针断言）同批改写，文档三项门禁全绿。
6. Win32 / X11 / Wayland 三腿监听行为零改动（既有用例不触碰即证）。

## 回写落点

- `codespec/specification/06-app-platform.md` §8.2：监听机制矩阵补 macOS 轮询行；`clipboard-listen-unsupported` 失败口径改写；空闲期收敛口径入契约段。
- `codespec/errors.toml` + `codespec/ERROR_CATALOG.md` 对应行。
- 公共头注释（clipboard.h）、错误码生成头（error_codes.gen.h，随 errors.toml 重生成）与根目录变更记录（CHANGELOG.md，Unreleased Added 记「macOS 剪贴板 changeCount 轮询监听」）不属 codespec 树，按 AGENTS.md 硬规则 5 不列为回写落点，实际已同步。
- 本提案在判据齐备后流转至已归档；落码开始时置为实施中。

## 实施记录

- 落码：`src/aurora/app/detail/clipboard_change_poll.h`（纯状态机 `ClipboardChangePoll`，**跨平台头**、无任何平台 SKIP）、`macos_clipboard.{h,cpp}`（轮询壳 + `set_change_listener` 槽填报 + `macos_clipboard_poll_tick` / `poll_deadline`）、`macos_surface.cpp` 的 `poll_platform_events` 挂每帧节拍与 `wait_events` 超时收敛、`clipboard.h` 注释口径反转、`codespec/errors.toml` hint 改写并同步重生成 `error_codes.gen.h` / `ERROR_CATALOG.md` / `aurora_api.json`、规格 §8.2 改写、真机探针 `macos_clipboard_live_probe.mm` 断言反转、新增 `tests/unit/utest_clipboard_change_poll.cpp`、CHANGELOG。**判据 1-6 兑现**：`build-wgpu-macos` 全量 ctest 489/489 全绿；真机探针 26/26 过（外部 `pbcopy` 写入在空闲期被感知，派发延迟 ≤ 两节拍量级）；`utest_clipboard_change_poll` 6/6、`utest_clipboard` 51 过 2 skip；生成物与 `errors.toml` 三处 hint 一句不差；文档三项门禁全绿；Win32 / X11 / Wayland 三腿既有用例不触碰即证零改动。
- 如实申报（与提案口径的落地差异）：
  - 提案 §2 的「注销停拍」实际落成**「无订阅者退位停拍」**——判据取门面 `has_content_changed_listeners()`，为假即 `ps.armed = false` 退位、下次注册重新取基线（`src/aurora/app/detail/macos_clipboard.cpp`）。退位动作与订阅计数对齐，天然覆盖「全部监听者退位」情形，较「显式注销回调」更收敛；单测 `utest_clipboard` 钉注册翻转与退位后计数归零。
  - 纯状态机收在**跨平台头 `clipboard_change_poll.h`**（非 macOS 专属文件），故单测落在 `utest_clipboard_change_poll.cpp`、**无提案 §6 预想的非 macOS 构建整文件 SKIP**；状态机时序不变量全平台真跑，仅 AppKit 相关计数留 macOS。
  - **实施中修复缺陷**：`macos_clipboard_ensure_registered` 原带进程级一次性 bool（登记过一次即返回），致测试后端 `remove_backend` 卸下后平台后端补不回；现去除该粘滞——每次调用即一次安装尝试，调用方 `active_backend` 以 slot 未填充为闸门，重复安装不可能发生（`src/aurora/app/detail/macos_clipboard.cpp:419`）。
- 门禁申报：本机无 clang-tidy，改动 TU 的增量 `lint` 交 CI 裁决；`generate_error_codes` 的生成 + 折行管线已用 clang-format 22.1.0 闭环——`error_codes.gen.h` / `ERROR_CATALOG.md` / `aurora_api.json` 相对 HEAD 收敛到仅剩 `ClipboardListenUnsupported` 一处 hint 实质变更，折行与 HEAD 逐字节同口径，交接担心的「PyPI 22.1.0 与 apt.llvm.org llvm-22 快照折叠漂移」在本生成物上**未出现**，无需申报大面积版本差。
