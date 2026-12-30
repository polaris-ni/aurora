# 事件、手势、动画与导航（event / animation / navigation）

> 覆盖 `include/aurora/event/`（6 个头）、`animation/`（4 个头）、`navigation/`（6 个头）。
> 本文件是事件模型、命中测试、焦点、手势、动画与页面栈的**唯一权威**。
> 命中链节点的生命周期契约见 [`04-widget.md`](04-widget.md#61-specfeatwidgetflat-components001-扁平组合模型--共享所有权组件) §6.1；帧循环与指针捕获见 [`06-app-platform.md`](06-app-platform.md)。

---

## 1 模块范围

| 关注点 | 头文件 |
|:---|:---|
| 事件定义 | `event/event.h`、`event/keycode.h` |
| 派发器 | `event/dispatcher.h` |
| 焦点 | `event/focus.h` |
| 手势 | `event/gesture.h` |
| 拖拽 | `event/drag_drop.h` |
| 动画 | `animation/animator.h`、`animation/easing.h`、`animation/spring.h`、`animation/timeline.h` |
| 导航 | `navigation/navigator.h`、`navigation/route.h`、`navigation/router.h`、`navigation/hero.h`、`navigation/transition_layer.h`、`navigation/navigator_host.h` |

---

## 2 事件模型

### 2.1 基类

```cpp
struct Event {
    bool is_handled = false;   // 是否已被消费（停止冒泡）
};
```

所有事件携带 `is_handled` 标志。组件处理方法接收**非 const** 事件引用，可写 `e.is_handled = true` 消费事件，阻止继续向上冒泡。

### 2.2 具体事件

| 事件 | 字段 | 位置 |
|:---|:---|:---|
| `MouseEvent` | `position`（全局窗口逻辑坐标，由 Surface 后端写入）、`local_position`（相对当前控件的本地坐标，由 `EventDispatcher` 写入）、`action`、`button`、`pointer_id`、`click_count`（连击序号，见下）、`modifiers`（修饰键位组合，后端在产生处写入，见 §2.2.2） | `event.h` |
| `KeyEvent` | `key`、`action`（`KeyAction::Down` / `Up`）、`modifiers`（位掩码，含 `Shift`/`Control`/`Alt`/`Meta` 与 **`NumLock`**；该字节**混合两类语义**（按住态 / 锁定态），比较时须按 `AURORA_MODIFIER_PRESSABLE_MASK` 取子集，见 §2.2.2；指针与滚轮事件同用此枚举） | `event.h` |
| `ScrollEvent` | `position`、`delta_x`（右为正）、`delta_y`（**上为正**）、`remaining_y`（消费后未用尽的垂直余量，与 `delta_y` 同单位同号，默认 0）、`modifiers`（修饰键位组合，后端在产生处写入，见 §2.2.2） | `event.h` |
| `TextInputEvent` | `text`（UTF-8 文本片段） | `event.h` |
| `TextCompositionEvent` | `preedit`（UTF-8 预编辑串，空 = 组合结束/取消）、`cursor_index`（组合光标，**preedit 内码点下标**）、`sel_start` / `sel_end`（待转换选区，含尾；无选区时 `sel_end == AURORA_NO_SELECTION`）、`committed`（本次上屏文本，UTF-8） | `event.h` |
| `SystemDropEvent` | 跨进程系统拖放四态：`phase`（`SystemDropPhase::Enter` / `Over` / `Leave` / `Drop`）、`position`（整幅表面逻辑坐标，见 §2.3）、`formats`（可用格式的 MIME 清单）、`proposed`（源建议动作）、`allowed`（目标允许动作，派发器在 enter / over 态按 accept 查询与 `proposed` 求交后写定）、`payload`（`std::shared_ptr<const DragPayload>`，仅 drop 态保证非空）；便利读取 `files()` / `text()` / `image()` / `bytes(mime)` 一律返回 `Result`，**格式不存在 = `Ok` 空值** | `event.h` |
| `TouchEvent` | `TouchPoint{id, position, prev_position, is_active}` 集合 | `event.h` |

枚举：`MouseButton{Left, Right, Middle}`、`MouseAction`（`event.h`）、`KeyAction{Down, Up}`、`ModifierKey`（`event.h）、`KeyCode`（`keycode.h`）。

**键名反查 `key_code_from_name(name) -> std::optional<KeyCode>`** 是 `key_name` 的逆（组合键文本反解等路径消费它，见 [`08-platform-shell-3.md`](06-app-platform/08-platform-shell-3.md#84-菜单快捷键命令与显示) §8.4）。它**不另列键名表**：遍历 `KeyCode` 的取值空间、逐项取 `key_name()` 的输出与入参比对，故键名字面量的唯一来源仍是 `key_name` 那一处——新增键位只改那一处，不存在第二张表可与之漂移（「另抄一份反查表」正是本函数刻意规避的形态：同源却分叉，且框架侧无任何门禁能发现）。区分大小写，非 ASCII 恒不命中；占位名 `"Unknown"` **不予接受**——它是「后端映射表未收录」的占位值而非可绑定的键位，认下它等于把「解析不出来」假报成「绑定到了某个键」。

**数字小键盘（Keypad）口径**：`KeyCode` 的 `KP_*` 段（`KeypadInsert` / `KeypadDelete` / `KeypadBegin` / `KeypadEnd` / `KeypadHome` / `KeypadPrior` / `KeypadNext` / `KeypadAdd` / `KeypadSubtract` / `KeypadMultiply` / `KeypadDivide` / `KeypadDecimal` / `KeypadSeparator` / `Keypad0`–`Keypad9`）建模全部小键盘键位，追加在枚举末尾并**写死显式数值**（`KeypadInsert = 100` 起）——消费方普遍持有「键码 → 平台原生值」的逐值对齐映射表，中间插入新项会让那些表**静默错位**。`KeypadEnter` 按既有决定并入 `KeyCode::Enter`，不单列。`NumLock` 建模为**修饰位**（`ModifierKey::NumLock = 1 << 4`）而非键码：它是切换键、对终端无发送意义，而消费方需要的是「本条按键发生时 NumLock 是开还是关」这一位。

**框架不做二次翻译**：`KeypadPrior` 恒为 `KeypadPrior`，**不会**因 NumLock 关闭就降级成 `PageUp`。宿主的职责只到这里——「平台原始键 → 语义键码 + 修饰态」的一一映射；「NumLock 关闭时 `KeypadPrior` 语义 = PageUp」这类降级由消费方按 `modifiers & ModifierKey::NumLock` 自行决定。后端取不到 NumLock 状态时按「关」处理，不静默假报「开」。

**主键盘 `Insert`（`KeyCode::Insert = 123`）**：导航区此前只有小键盘档 `KeypadInsert`，主键盘 Insert 在四个后端上全部落 `Unknown`（Win32 侧的 `case VK_INSERT` 是刻意留白、注释自陈「本轮不顺手补」）。现补上主档，取值为 `Keypad9`（122）之后的下一个显式初值位——它语义上属「编辑 / 导航」段却**不**插回该段，因为既有段（0..94）靠隐式连号，插一项会让其后全部取值整体位移，而消费方的逐值对齐表会**静默错位**。**两档并存是刻意的**：X11 / Wayland 能区分来处（主键 keysym `0xFF63` 与 `KeypadInsert` 的 `0xFF9E` 各占独立码点）就区分；Win32 / GLFW 区分不了就**恒给主档**——Win32 两区共用 `VK_INSERT`（NumLock 关闭时小键盘 0 也发该 VK），区分依据只在 lParam 的扫描码与 extended 位，而那套判据在导航区其余键上已被实测证伪；GLFW 键码表没有 `GLFW_KEY_KP_INSERT` 常量。**「恒给主档」不是 bug**：两区的终端语义本就等价（同为 CSI 2~），而按扫描码二次判定会把 Win32 拖进一条与其他后端不可对齐的私有口径。不要把它「修」成按来处分派。

**跨后端产出不一致（平台事实，非疏漏）**：`Keypad0`–`Keypad9` 与运算键（`KeypadAdd` / `KeypadSubtract` / `KeypadMultiply` / `KeypadDivide` / `KeypadDecimal` / `KeypadSeparator`）三后端齐备；`KeypadInsert` / `KeypadDelete` / `KeypadBegin` / `KeypadEnd` / `KeypadHome` / `KeypadPrior` / `KeypadNext` **只有 X11 / Wayland 后端产出**（X11 的 KP_* keysym 与主键各占独立码点，天然可分）。Win32 在导航区把两边**共用同一组虚拟键码**，实测六个键里只有 `Home` 真的可分（主键盘扫描码 `0x47` / 小键盘 `E0 4E`）——`End` / `PgUp` / `PgDn` 两边的 (VK, scan, extended) 完全相同或仅 extended 位不同（主键盘 PgUp / PgDn 本身就带 E0 前缀），把「带 E0」当成「来自小键盘」会**误判主键盘那两个键**，误判比不判更糟，故判据保守到只认 Home。GLFW 的键码表本身没有 `GLFW_KEY_KP_INSERT` / `_HOME` 之类的常量，同样无法区分。**故消费方在 Win32 与 GLFW 上不能假定这几项一定命中**，需要时应按平台兜底。判据本体在 `src/aurora/window/detail/win32_keymap.h` 的 `is_numpad_nav_scan`（含完整实测对照表）与 `src/aurora/window/keysym_map.h`，均有单测逐值锁定。GLFW 侧的键码表自 `glfw_surface.cpp` 的 `static` 函数抽到可单测内部头 `src/aurora/window/detail/glfw_keymap.h`（与 `win32_keymap.h` 对称）：此前「四后端键码一致」这条契约在 Win32 与 X11 / Wayland 两配置都有 CTest 断言，唯独 GLFW 配置没有，错位只能等真机才显形。

**长按自动重复（`KeyEvent` 的 `Down` 序列）**：Win32 由 `WM_KEYDOWN` 的自动重复位天然合成、X11 经 `XkbSetDetectableAutoRepeat` 由服务端合成；Wayland 协议**没有**服务端重复（`wl_keyboard.repeat_info` 只广播 rate / delay），由客户端合成——后端按该广播值驱动 `detail::KeyRepeatState`（纯时序状态机，`utest_key_repeat` 无头全证）：按住 `delay` 毫秒后按 `1000/rate` 毫秒的节奏合成重复 `Down`（走与真实按下同一条 `on_key` 路径，`KeyEvent` 与 `TextInputEvent` 都按当前修饰位产出），抬起 / 键盘焦点离开即停表；合成挂在帧循环上（`poll_platform_events` 每帧驱动、`wait_events` 按最近截止收敛 poll 超时），帧循环停摆后单轮至多补 16 条、其余由后续帧继续，`rate <= 0`（合成器未报或非法）如实不合成、不猜默认值。与 Win32 的自动重复位同语义（纯 `Down` 序列、无交替 `Up`），消费方按「连续 Down」消费，三平台口径一致。

**修饰键语义（`KeyEvent::modifiers`）= 队列相对，而非派发时刻的物理读数**：宿主按键盘消息流推进一份修饰位状态（Win32 侧为 `src/aurora/window/detail/win32_modifiers.h` 的 `ModifierKeyTracker`），`KeyEvent` 携带的是「该键在队列里被处理的那一刻」的修饰态。取此口径的理由：在派发时刻异步采样（`GetAsyncKeyState`）会让热键命中与否取决于「消息被泵到之前修饰键是否仍按着」，于是 UI 卡顿或人手 chord 短于一帧（约 21–30 ms）时按键**静默**丢失（同载体同形态实测 0/10；该观测出自已退役调试载体的人工用例 TC-DEBUG-004，实测结论保留为设计依据）。三条配套边界：

- **左右归并**：`VK_LSHIFT` / `VK_RSHIFT` / `VK_SHIFT` 折到同一位，使不配对的变体（注入或布局按下给 L 变体、抬起给通用码）不残留幻影；代价是同位上任一变体抬起即清位。
- **失焦清空、激活播种**：`WM_ACTIVATE` 转非激活与 `WM_KILLFOCUS` 整体清零（未送达的抬起消息不可追），重新取得激活时用一次异步读数播种基线（覆盖「Alt+Tab 切进来时 Alt 已按下」）。因此修饰键**只在持有键盘焦点的那个窗口内计数**——非前台窗口上的物理 Ctrl 不再被别的窗口借读，这恰是 Windows 自身的键盘语义。
- **`WM_SYSKEY*` 与常规键同路进派发链**：按住 Alt 期间的按键（`WM_SYSKEYDOWN` / `WM_SYSKEYUP`）与 `WM_KEY*` 走**同一个** `on_key` 通道产出 `KeyEvent`，消费（`is_handled`）即 `return 0`；未消费则原样回落 `DefWindowProcA`——系统菜单、菜单助记键、`Alt+F4` 关闭等原生行为**只在 Aurora 侧不认领时**发生，不会被无条件掐死。修饰态推进**早于**派发（与 `WM_KEY*` 同口径），故「按下 Alt 的那条 `KeyEvent` 自身就带 Alt 位」。**例外（只推进态、不派发）**：`VK_MENU`（Alt 自身，左右都算）与 `VK_F10`（系统菜单键）——它们是修饰/系统语义，发出无意义键码会污染快捷键匹配；判据是纯函数 `detail::syskey_dispatches(int vk)`（`win32_modifiers.h`），可单测直接吃表。**本轮仅 Win32 收敛**：X11 / Wayland / GLFW 侧 Alt 组合是否已作为常规 key press 派发需各自复核，未在本轮统一。文本通道不受影响：Alt 系本就不产 `TextInputEvent`（Windows 不为 Alt 组合发 `WM_CHAR`），故消费方的口径是「无 Alt/Meta 的可打印键走文本通道，带 Alt 的走键码通道」，两边不会重复发送同一字符。

**平台主修饰键 vs 物理位（应用内组合键的唯一折算点）**：`ModifierKey` 建的是**物理按住位**（macOS 的 Command 由采集层折成 `Meta`，见 `src/aurora/window/detail/macos_keymap.h`），而应用内快捷键与文本编辑申报的是**平台主修饰键**——Windows / Linux 上是 Ctrl，macOS 上是 ⌘。这层语义只由 `event.h` 的两枚纯函数承载：`fold_primary_modifier(mods)` 把主修饰位折到 `Control` 位（macOS 上把 `Meta` 并入并清除、其余位逐位透传；非 macOS 构建恒等返回），`has_primary_modifier(mods)` 即「折算后 `Control` 位是否置位」的唯一判定入口——控件与宿主侧不再手写 `& ModifierKey::Control`。折叠**只发生在比较之前与判定之内，不改写 `KeyEvent::modifiers` 的物理位**；代价是 macOS 上物理 Ctrl 与 ⌘ 在应用内组合键中不可区分（`{Control, X}` 与 `{Meta, X}` 同解，注册序先命中者胜，与 Qt / GTK 同款取舍）。OS 级全局热键交付给系统的是物理键表条目，按物理位申报、**不经**本折算（见 [`08-platform-shell-4.md`](06-app-platform/08-platform-shell-4.md#86-os-级全局热键无焦点时也触发) §8.6）。

指针类事件（`MouseEvent` / `ScrollEvent`）的修饰键位见 §2.2.2。

### 2.2.1 连击序号（`MouseEvent::click_count`）

`MouseEvent::click_count`（`std::uint8_t`，默认 1）表示本次 Press 是同一指针、同一按键上的第几次连续点击：1 = 单击，2 = 双击，3 = 三击。

**判定集中在派发层，平台后端不参与**：五个后端只负责把原始输入翻译成 `MouseEvent`，不读也不写 `click_count`。实现为 `ClickTracker`（`event/dispatcher.h`），被 `EventDispatcher`（鼠标）与 `TouchDispatcher`（触控合成流）共用，两条路径口径一致——触摸因此也支持双 tap。

判定规则（以 **Release 为「一次点击完成」的标记点**）：

1. **只有 Press 参与计数**；Release / Move 恒写 1（抬起只是把本次点击标记「已完成」）。因此「按住不放」不产生连击——与浏览器 `detail`、Win32 `WM_LBUTTONDBLCLK` 同口径。
2. 本次 Press 与**上次已完成点击（Release）**比对，同时满足才累加 `count = 上次 + 1`：
   - 同一 `button`；
   - 同一指针（`pointer_id`，鼠标与触控、左键与右键各自独立计数）；
   - 时间差 `dt <= click_window_ms`；
   - 位移 `<= click_radius_dp`。
3. 任一不满足即**重置为 1**，成为新点击序列的起点。
4. 累加**封顶 `AURORA_MAX_CLICK_COUNT`（3）**：更快的连续点击仍记 3，供「三击选整段」这类语义使用。

**判据坐标取 `position`（窗口逻辑坐标），不取 `local_position`**：后者由派发器沿命中链逐控件改写，跨事件比较无意义。

**可调阈值**（`EventDispatcher` / `TouchDispatcher` 上的公开成员，初值取自 `event.h` 的库级常量）：

| 成员 | 初值 | 常量 | 语义 |
|:---|:---|:---|:---|
| `click_window_ms` | `os_double_click_ms()` | `AURORA_DEFAULT_CLICK_WINDOW_MS`（系统不可读时回退） | 连击时间窗（毫秒）；**默认跟随系统双击速度**（Windows `GetDoubleClickTime()`、macOS `+[NSEvent doubleClickInterval]`、Linux 经 GLib GSettings 读取、其余（Wasm / Headless / Android 与 macOS 后端关闭）回退库级常量）；**置 0 即关闭连击判定**（任何间隔都不累加），置极大值使窗口恒开——供测试注入极端阈值，无需全局时钟钩子 |
| `click_radius_dp` | 4 | `AURORA_DEFAULT_CLICK_RADIUS_DP` | 连击位移半径（逻辑 dp） |

阈值默认**跟随系统双击速度设置**（`os_double_click_ms()`）：三桌面平台都读真实系统值——Windows `GetDoubleClickTime()`（已是毫秒）、macOS `+[NSEvent doubleClickInterval]`（**秒**，按四舍五入折算成毫秒；亚毫秒夹为 1、非正 / 非有限回退常量，折算落在可单测的纯函数 `src/aurora/event/detail/macos_click_config.h`，AppKit 调用在同名 `.cpp` 的 ObjC++ TU）、Linux 经 GLib GSettings（`org.gnome.desktop.peripherals.mouse` → `double-click`）；Wasm / Headless / Android 与「macOS 后端关闭」的形态回退库级常量 `AURORA_DEFAULT_CLICK_WINDOW_MS`。应用可显式写 `click_window_ms` 覆盖，再读 `os_double_click_ms()` 回填即恢复跟随系统。真机取证见 `aurora_verify_macos_double_click` / `aurora_verify_linux_double_click` / `aurora_verify_windows_double_click`（[`08-tooling.md` §7.5](08-tooling.md#75-真机验收探针toolsverify)）：macOS 一支以独立 AppKit 读回作交叉见证，并如实申报本机出厂值 0.5s 与回退常量同为 500ms、该等值判据在此刻不具区分力（`--interactive` 段现场挪滑杆才算跟）。

**窗口装饰层（Wayland CSD 标题栏双击最大化）直接引用同一对常量**（`AURORA_DEFAULT_CLICK_WINDOW_MS` / `AURORA_DEFAULT_CLICK_RADIUS_DP`），不另写一套，避免「库内两套阈值」漂移。两者语义正交：CSD 标题栏属窗口装饰层、不进 widget 树、不经 `EventDispatcher`，因此它读不到（也无需读）派发器实例上的可调成员，只能引常量。历史值为 300ms / 5px，统一后与其它平台一致为 500ms / 4dp。

**滚动方向约定**：`ScrollEvent::delta_y` 正方向为「向上滚动」（应露出上方内容、offset 减小）。所有滚动控件统一用 `offset_ - e.delta_y * step`；误用 `+` 会导致方向相反。

**滚动增量单位**：`delta_y` 是**设备无关增量**（滚轮格数口径），不是 dp；控件按自己的 `step`（dp/增量单位）换算位移。回传余量 `remaining_y` **与 `delta_y` 同单位同号**（未吃尽的增量数），派发器把它原样作为下一跳的 `delta_y`，故跨控件嵌套时各层按自己的 `step` 折算——内层 `step=16`、外层 `step=1` 也不会串味。

### 2.2.2 指针与滚轮事件的修饰键位

`MouseEvent::modifiers` 与 `ScrollEvent::modifiers`（`ModifierKey`，默认 `ModifierKey::None`）携带**事件产生那一刻**的修饰键位组合，与 `KeyEvent::modifiers` **同一个位掩码枚举、同一份真值源、同一套判读方式**（`e.modifiers & ModifierKey::Shift` 非 0 即该修饰键在事件发生时有效）。此前只有 `KeyEvent` 携带修饰位，控件拿到指针事件时无法判断 Shift / Ctrl / Alt / Meta 是否按下，「Alt+拖拽选区」「Ctrl+滚轮缩放」「Ctrl+点击打开链接」这类组合在框架事件模型上结构上不可能实现。

**核心原则：后端在事件产生处盖章，派发器只透传、绝不推断**。`EventDispatcher::dispatch_mouse` 只写 `local_position` 与 `click_count` 两个字段，对 `modifiers` 只透传不改写；`EventDispatcher::dispatch(Widget&, ScrollEvent&)` 的余量上冒循环只重置 `remaining_y`、改写 `delta_y`，`position` 与 `modifiers` 均不被动——故嵌套滚动的两级派发中 `modifiers` 两次都可见且相同。

**两种被明确否决的做法**（不要实现，后果都是「看起来能跑、实则静默错」）：

- ❌ **在派发器里用「最后一次 `KeyEvent` 的 `modifiers` 快照」兜底**。修饰键的按下事件可能根本不属于本窗口：`Alt+Tab` 切进来时按住的 Alt，其按下消息投给了别的窗口，本窗口的快照必然错。快照兜底在单窗口快速操作下看起来是对的，只在跨窗口切换时失效——正是最难复现的一类。
- ❌ **在派发时刻现场轮询物理按键态**（Win32 的 `GetAsyncKeyState` 一类）。指针事件同属消息驱动，从消息进队列到派发可能已晚于一帧；UI 卡顿或人手 chord 短于一帧（约 21–30 ms）时修饰键早已抬起，热键/手势**静默**丢失（同载体同形态实测 0/10；该观测出自已退役调试载体的人工用例 TC-DEBUG-004，实测结论保留为设计依据）。

**逐后端真值源**（每条路径只允许一个来源；同一字段两个真值源会在两个来源分歧时静默错位）：

| 后端 | 真值源 | 落点与要点 |
|:---|:---|:---|
| Win32 | `src/aurora/window/detail/win32_modifiers.h` 的 `ModifierKeyTracker`（随键盘消息流推进，与 `KeyEvent` 同一份 `get()`） | `on_mouse` / `on_wheel` 内 `e.modifiers = mods.get();`。**不改 `handle_mouse(HWND, UINT, LPARAM)` 签名、不读 `wParam` 的 `MK_LBUTTON` 一类位**：按 Win32 约定那几位不携带 Alt，走它就得为 Alt 另接第二个来源。tracker 的既有策略原样保留——失激活 `clear()`、重激活 `seed(async_modifiers())` 播种一次、**指针捕获变化不清空**（键盘焦点未动、抬起消息仍进本窗口，清空反而会让 Shift+拖选跨出窗口时丢掉 Shift） |
| X11 | 事件自带的 `state` 掩码（`XButtonEvent` / `XMotionEvent` 与 `XKeyEvent` 共用同一字段布局，X 核心协议保证语义一致） | `send_mouse` 增一参 `state` 并透传，滚轮按钮 4..7 分支同源；折算走 `src/aurora/window/detail/x11_modifiers.h` 的 `mods_from_x11_state`（**Mod1=Alt、Mod4=Meta** 的 X PC 惯例），与键盘路径同一实现，不为指针另写一份掩码映射。`XLeaveWindowEvent`（`XCrossingEvent`）**没有 `state` 字段**，该条合成 Move 传 0 → `None`（不可知即无修饰），它只用于清悬停、不承载手势语义 |
| Wayland | `on_modifiers` 经 xkbcommon 维护的 `mods` 缓存 | `send_mouse` 与 `ptr_axis`（滚轮）均填该缓存，与键盘路径（`on_key`）读的同一个字段。**Wayland 协议不随指针事件送修饰态**（`wl_pointer` 的 enter/motion/button 回调都没有 mods 参数），故该缓存是本后端指针路径唯一可得来源，不新增机制 |
| GLFW | ① `on_mouse_button` 的**回调形参 `mods`**（GLFW 在按钮回调上确实发掩码）；② `on_cursor_pos` / `on_scroll` 读 `glfwGetKey` 的**缓存事件态** | 两条入口都收敛到 `src/aurora/window/detail/glfw_modifiers.h`，避免同一后端内两种 Shift 语义。入口 ② 的合法性依据：GLFW 只给 button / key / char 回调发掩码，这两个回调的签名不给；`glfwGetKey` 读的是 GLFW 自己随 key 事件推进的缓存、**不是对系统的物理轮询**（`third_party/glfw/docs/input.md`：「This function only returns cached key event state. It does not poll the system for the current state of the key.」）。左右两侧任一按下即置位，与 Win32 侧同归并口径。**仓库固定 GLFW 3.5.1，没有「读当前修饰态」的窗口属性**（`GLFW_MODIFIERS` 在 3.6 开发分支与 master 上均尚未存在，3.6 也未发布），故不升级依赖 |
| WASM | `EmscriptenMouseEvent` 的 `ctrlKey` / `shiftKey` / `altKey` / `metaKey` 四个 `bool`（字段名以本机 emsdk 的 `html5.h` 实测为准，与键盘路径读的 `EmscriptenKeyboardEvent` 同名同型） | `wasm_surface.h` 的 `on_mouse` 内折算；DOM 事件自带该快照，读取即「那一刻」的状态。**本后端不注册滚轮回调**（不产 `ScrollEvent`），不属漏实现而是另一条独立能力 |
| macOS | `NSEvent.modifierFlags`（AppKit 在每个鼠标 / 滚轮事件上携带完整修饰快照） | 折算走 `src/aurora/window/detail/macos_keymap.h` 的 `macos_modifiers_from_flags`（**零 AppKit 头的纯函数**：Shift `1<<17`、Control `1<<18`、Option→Alt `1<<19`、Command→Meta `1<<20`），与键盘 / 拖放路径同一实现。`mouseDown` / `mouseUp` / `mouseDragged` / 右键与中键族、`scrollWheel` 均从事件自带 flags 取值并回填 `Impl::modifiers` 缓存；缓存另供系统拖放桥读取（拖放回调不带修饰位）。失焦时缓存清 `None`——此后修饰键事件不再送达，留着旧值就是谎报 |

**合成事件一律 `None`**：由触控合成的 `MouseEvent`、以及 `Widget::scroll_by` / `Scroll::scroll_by` 这类程序化滚动合成的 `ScrollEvent` 恒为 `ModifierKey::None`——它们不对应任何物理修饰态，凭空补一个「当前修饰态」会让消费方把程序化滚动误判成用户手势。**本仓当前的合成点清单**（逐条对应单测）：

| 合成路径 | 位置 | 事件 |
|:---|:---|:---|
| 触控合成（`TouchDispatcher` 按 `pointer_id` 造事件） | `event/dispatcher.cpp` 的 `deliver_synthesized` | `MouseEvent` |
| 程序化滚动（`scroll_by` 内部**确实构造**一条 `ScrollEvent`，只填 `delta_y` 后交 `on_scroll`） | `widget.h` / `scroll.h` 的 `scroll_by` | `ScrollEvent` |
| 可达性动作合成（Click 造 press+release、ScrollUp/Down/Left/Right） | `widget/widget.cpp` 的 `perform_action` | `MouseEvent` / `ScrollEvent` |
| 诊断注入（`simulate_click` / `_scroll` / `_drag` / `_pointer`） | `inspector_api.cpp` | `MouseEvent` / `ScrollEvent` |
| perf 基准造的事件 | `perf/scroll_bench.cpp` | `ScrollEvent` |

诊断注入面**刻意不加修饰参数**：测试请直接构造事件字面量经 `EventDispatcher::dispatch` 派发；给注入面加修饰键位属另一项独立决策。**需要区分事件来源的调用方用既有的 `pointer_id`**（触控合成有值、真实鼠标为 `nullopt`），不要靠 `modifiers` 推断——它在两种情形下都是 `None`。`ScrollEvent` 无 `pointer_id` 字段，消费方按「`None` 即无修饰」使用即可。

**`NumLock` 位在指针事件上的宽度差异（已知、不对齐）**：`MouseEvent` / `ScrollEvent` 与 `KeyEvent` 复用同一枚举，故 Win32 / X11 / Wayland 侧的真值源会把 `NumLock` 锁定位**一并带上**（它们的折算入口是键盘与指针共用的同一份函数）；GLFW 指针路径只取四个可按住的位（锁定位与指针手势无语义关系，无小键盘参与）。消费方**只看四个可按住位时无需掩码**（判定 `& ModifierKey::Shift` 等不受高位影响），也不应从指针事件取 `NumLock`。这条差异是刻意保留的：指针路径另开一份裁剪逻辑会在同一后端内制造第二个真值源。

**该字节混合两类语义，比较时须按掩码取子集**：`modifiers` 里 `Shift` / `Control` / `Alt` / `Meta` 是「此刻被按住」，`NumLock` 是「键盘锁定灯态」——切换键按下的瞬间翻转、抬起不恢复，与按住态不可混用。四个后端都会在事件上盖章锁定位，故**做两处位集的整体比较时必须先摘掉锁定位**，否则键盘锁定态会污染结果（快捷键层即因此踩过一次：`KeyCombo::matches` 曾按整字节相等比较，`NumLock` 开着时全部应用级快捷键恒不匹配）。掩码常量 `AURORA_MODIFIER_PRESSABLE_MASK` / `AURORA_MODIFIER_LOCK_MASK` 的分工与「新增锁定位归后者」的纪律见 [`08-platform-shell-3.md`](06-app-platform/08-platform-shell-3.md#84-菜单快捷键命令与显示) §8.4。

**Win32 侧该位现随消息流推进**：Win32 的 `ModifierKeyTracker` 把两类位分成两份内部状态——`bit_for` 只管按住态（置位 / 清位），锁定态由独立的 `lock_bit_for` 承载并按 **toggle** 处理（`WM_KEYDOWN` / `WM_SYSKEYUP` 的 `VK_NUMLOCK` 翻转该位，抬起消息不翻：一次 Down + 一次 Up 是一次物理动作）。此前该位只在 `handle_activate` 时经 `async_modifiers()` 播种一次、此后在派发期是陈旧值，且失激活 / `WM_KILLFOCUS` 的 `clear()` 会把它抹成「关」——现 `clear()` 只清按住态，锁定态保留（锁定态没有抬起消息可言，抹成「关」是假报）。`get()` 回两者的并集，故 `KeyEvent` / `MouseEvent` / `ScrollEvent` 三个落笔点的对外形状逐位不变，指针事件也因此带上新鲜的锁定位（与 X11 / Wayland 现行行为一致）。GLFW 的不对称照旧：其指针路径刻意不读该位，仍属上段登记的「已知、不对齐」。

### 2.3 坐标契约

`on_pointer_event(MouseEvent&)` 的入参 `e.local_position` 已是相对当前控件左上角的**本地坐标**——由 `EventDispatcher` 在命中链冒泡时，按 `hit_test_chain` 携带的控件 `origin`（相对根）换算 `local_position = position - origin` 后写入。控件**无需、也无法**再查询自身在树中的绝对位置（`Widget` 已无几何缓存）。`e.position` 仍保留为全局窗口坐标供需要时读取。

```cpp
void MyWidget::on_pointer_event(MouseEvent &e) {
    if (e.action == MouseAction::Press) {
        do_press();
        e.is_handled = true;     // 命中即消费
    }
}
```

### 2.4 输入法组合（IME）契约

`TextCompositionEvent` 是 **CJK 输入的唯一入口**：后端桥把平台输入法状态**同步折算**成契约口径后投出，控件据此渲染 preedit（预编辑串）。「上屏」与「组合中」严格分离：

| 约定 | 内容 |
|:---|:---|
| 下标口径 | `preedit` 为 UTF-8；`cursor_index` / `sel_start` / `sel_end` 一律是 **preedit 内码点下标**（非字节、非 UTF-16 单元）。代理对由折算层夹紧，绝不切半字符 |
| 选区 | `sel_end` **含尾**；无待转换选区时 `sel_end == AURORA_NO_SELECTION`（`sel_end < sel_start` 时控件退化为单点选区，不报错） |
| 结束/取消 | `preedit` 为空即组合结束或取消；`committed` 只在本次确有文本上屏时非空 |
| 数据模型纯净 | **preedit 不进 `value()`**。`TextInput` / `RichTextEdit` 只在绘制与测量期把 preedit 插到光标处（`composed_text()`），故 `value()`、序列化与 golden 始终不含半截拼音 |
| 路由 | 只派发给**当前焦点控件**，不冒泡、不经命中链（§3.1）；控件覆写 `on_text_composition`（`widget/widget.h`），默认实现直接消费 |
| 失焦 | 失焦即取消未上屏的组合（平台惯例，避免 preedit 残留在旧控件里） |

典型序列（微软拼音输入「你好」）：`preedit="nihao",cursor=5` → `preedit="你好",cursor=2,sel=[0,2)` → `preedit="",committed="你好"`。

**候选窗定位**：输入法候选列表必须落在插入点旁，而非屏幕左上角。控件侧钩子为 `Widget::composition_caret_bounds()`（`widget/widget.h`，默认返回 `focus_bounds_`，即自身焦点框；文本控件覆写为 **preedit 光标处的零宽竖盒**），宿主经 `Surface::set_composition_caret_provider()`（`window/surface.h`）把它交给后端，桥内按 DPI 缩放换算成像素并映射到平台坐标系（Win32：`ClientToScreen`；X11：客户窗物理 px 写 `XNSpotLocation`；Wayland：表面本地物理 px 经 `set_cursor_rectangle`）。该盒坐标为**窗口逻辑 dp**。

> ⚠️ `composition_caret_bounds()` 的返回值在**首帧绘制之后**才有效——`focus_bounds_` 由 `Widget::paint` 写入（控件无几何缓存，见 §2.3）。空树/未绘制时返回退化矩形，后端据此退化为「不移动候选窗」。

**平台接线状态**：

| 后端 | 状态 |
|:---|:---|
| `Win32Surface`（GDI）/ `D3D11Surface` | ✅ **IMM32 桥已接**（`src/aurora/window/detail/win32_ime.h`）。二者共用同一 `Win32Host` 宿主与同一份桥，故一条路径覆盖两路 |
| `X11Surface` | ✅ **XIM 桥已接**（`src/aurora/window/x11_surface.cpp` 内联）：`XIMPreeditCallbacks` 风格协商 + draw/caret 回调回推，PreeditNothing 逐级降级 |
| `WaylandSurface` | ✅ **text-input-unstable-v3 桥已接**（`src/aurora/window/wayland_surface.cpp` 内联，门 `AURORA_HAVE_WL_TEXT_INPUT`）：enable 判据 = 焦点 ∧ provider 非零盒；组合内容/上屏/回删全部折算成契约事件 |
| `HeadlessSurface` | 无输入法概念；组合事件由测试直接构造并派发（`tests/unit/utest_ime_composition.cpp`） |
| `MacOSSurface` | ✅ **`NSTextInputClient` 桥已接**（`src/aurora/window/macos_surface.cpp` 内联）：内容视图实现该协议，`insertText:replacementRange:` / `setMarkedText:selectedRange:replacementRange:` / `unmarkText` / `doCommandBySelector:` 折算成契约事件，`firstRectForCharacterRange:` 以 provider 的 caret 盒回推候选窗位置（屏幕坐标由 `convertRectToScreen:` 换算）；marked text 以 UTF-16 长度记 `markedRange`，上屏即清 `marked` 标志。真机输入法联调待有桌面会话的 macOS 环境 |
| GLFW / Wasm | ⬜ **契约级**：事件与控件侧行为已完备，缺平台桥（Wasm DOM `composition*`）。须有真实浏览器输入法环境后补，无头 CI 无法完成 |

各平台的取舍与实现细节（IMM32 而非 TSF、`WM_IME_CHAR` 吞字纪律、XIM 风格协商与溢出取字、v3 enable 判据与去重）见 [`08-platform-shell-4.md`](06-app-platform/08-platform-shell-4.md#85-输入法桥win32-imm32--x11-xim--wayland-text-input-v3) §8.5；真机验收见 `tools/verify/win32_ime_live_probe.cpp` / `x11_ime_live_probe.cpp` / `wayland_ime_live_probe.cpp`。

---

## 3 派发与命中测试

### 3.1 EventDispatcher

`EventDispatcher`（`event/dispatcher.h`）提供 **6 个静态 `dispatch(Widget &root, …)` 重载** + **1 个实例级鼠标入口**；所有派发入口首参均为派发起点根 widget `root`，命中测试与命中链局限于该子树：

| 入口 | 说明 |
|:---|:---|
| `static dispatch(Widget& root, MouseEvent&, FocusManager* = nullptr) -> bool` | 指针事件；委托进程内持久 `EventDispatcher` 单例，故同样保留跨事件指针捕获；`FocusManager*` 可选，非空时派发期暴露为「当前焦点管理器」 |
| `dispatch_mouse(Widget& root, MouseEvent&, FocusManager* = nullptr) -> bool`（实体方法） | 带指针捕获的鼠标派发：Press 命中后缓存命中链，后续 Move/Release 即使命中失败也持续派发给按下时目标，直到 Release 解除捕获（`Application` 走此路径）；**派发前覆写 `e.click_count`**（连击序号，§2.2.1） |
| `static dispatch(Widget& root, KeyEvent&, FocusManager&) -> bool` | 键盘事件；识别 Tab / Shift+Tab 并转为 `move_focus`，Tab、方向键与激活键各有一个控件级 opt-in 前置投递（`wants_tab_keys()` / `wants_navigation_keys()` / `wants_activation_keys()`，见 §4.2）；`root` 为统一重载签名而保留，键盘不经命中链 |
| `static dispatch(Widget& root, ScrollEvent&) -> bool` | 滚动事件：沿命中链**自最深向根**找 `wants_scroll()` 者逐个派发，余量经 `remaining_y` 上冒（§3.3） |
| `static dispatch(Widget& root, SystemDropEvent&) -> bool` | 系统拖放四态（不冒泡，仅交给命中目标；`Enter` / `Over` 两态额外调用命中目标的 `query_system_drag_accept`，与 `proposed` 求交后写定 `e.allowed`，见 §5.2） |
| `static dispatch(Widget& root, TextInputEvent&, FocusManager&) -> bool` | 文本输入（只路由到焦点控件；无焦点返回 `false`） |
| `static dispatch(Widget& root, TextCompositionEvent&, FocusManager&) -> bool` | IME 组合态同步推送（`event/dispatcher.h`）：与文本输入同径——**只路由到当前焦点控件**的 `on_text_composition`，不经命中链、不冒泡（组合串属于正在输入的编辑器，上冒只会让容器误吞）；无焦点返回 `false` |

派发流程：先经 `Widget::hit_test` 找到最深命中的目标组件，再沿父链向上调用处理方法，直到 `handled` 为真或到达根。

`TouchDispatcher`（`dispatcher.h`）处理触控路径：实体方法 `dispatch(Widget& root, TouchEvent&, FocusManager* = nullptr) -> bool`，按 `TouchPoint::id` 做指针捕获，原始多点流全链广播 + 合成 `MouseEvent` 手势流冒泡，焦点行为与鼠标路径一致。合成事件同样过 `ClickTracker`，因此**触摸支持双 tap**（`click_count` 达 2），与鼠标双击同口径；`click_window_ms` / `click_radius_dp` 在 `TouchDispatcher` 上有同名的公开可调成员。

**滚动条拖拽是 `dispatch_mouse` 指针捕获的又一消费者**：四容器（`Scroll` / `LazyList` / `GridView` / `LazyRow`）在条带内的 Press 走同一条捕获机制——Press 命中条带即缓存命中链、后续 Move / Release 持续派发给按下时目标直到 Release 解除，与 `Splitter` 拖拽、`ReorderableList` 抓取同径，**不新增第二套拖拽通道**；条带外的 Press 仍按常规命中链下降给内容子树。拖拽映射的几何换算（`Δoffset = Δpointer × max_offset/(track − thumb)`）在控件内完成，派发层无新增代码。

### 3.2 命中测试

`Widget::hit_test(local, bounds, ctx)` 返回命中的子节点：`local` 相对本组件原点，`bounds` 为绝对矩形，`ctx` 为构建上下文。

**z 序语义（与绘制一致）**：有重叠子节点的容器（如 `Stack`）的命中测试**反向**遍历子节点——最后绘制（视觉最上层）的子节点优先命中。即重叠区域中「视觉在上层」的控件优先接收事件，底层控件不会在重叠区抢走本应属于顶层控件的命中。非重叠布局（`Row` / `Column`）各子节点区域互斥，遍历方向不影响结果。

**可滚动容器自动进入命中链**：`Widget::hit_test_chain` 在「无命中的后代、自身不可点击」时仍会把 `wants_scroll()` 为真且命中点落在内容盒内的控件自身纳入链尾——内容全非可点击时滚动容器也必须在链内，否则滚轮落空。容器**无需**再覆写 `on_hit_test` 返回 `this`。

**自带拖拽区的容器必须把自身显式入链**：基类 `Widget::hit_test_chain`（`src/aurora/widget/widget.cpp`）只在「后代链非空 / `wants_click()` / `wants_scroll()` / 带 Input 修饰」之一成立时才把控件自身追加进链尾。因此靠 `on_pointer_event` 自绘拖拽带、又不 `wants_click()` 的容器（典型为 `Splitter` 的分隔条）若在其拖拽带上返回**空**后代链，就会整条链为空，被派发器判为「点在空白处」而根本不投递 Press——拖拽在任何后端都失效，且与 `on_hit_test`（点命中）口径不一致而难以察觉。此类控件须在拖拽带内返回 `std::vector{HitNode{this, weak_from_this(), bounds.origin}}`，并在带内无交互后代的空白点同样自入链，否则拖拽过程中指针一旦越出拖拽带，后续 Move 会因链空被丢弃。契约由 `utest_splitter` 的 `hit_chain_at_divider_includes_splitter` 与 `divider_drag_via_dispatcher_updates_ratio_and_clamps` 守护。

**边缘带只交自身、不下降**：`WindowResizeGrip` 的边缘带压在内容之上，带内必须返回空后代链（由基类按 `wants_click()` 补入自身），带外才返回子件链。带内若继续下降，拖动窗口边缘会先落到内容里的按钮上；而带内返回空链又不声明 `wants_click()`，则整条链为空、被派发器判为「点在空白」——两种写法都错，契约只有一种。

**按位置变化的光标档**：`Widget::cursor_shape()` 没有位置参数，故需要「同一控件内按指针位置给不同形状」的控件（`WindowResizeGrip` 的八档边档 → 四种缩放光标）必须在**命中测试阶段**把档位写进成员，再由 `cursor_shape()` 读出。命中测试先于悬停光标解析发生（`EventDispatcher` 先 `hit_test_chain` 再 `update_hover`/`resolve_cursor`），因此指针沿边框移动时形状即刻跟随；若改在 `Move` 事件里手工推光标，派发器只在链上形状变化时下发，离开边缘后会上一个缩放光标粘住不走。

**滚动条带自交自身、不下降**：带滚动条的容器在条带（轨道 / 滑块）内必须把自身纳入命中链（否则 Press 落空、拖拽失效），且 `on_pointer_event` 在条带内**不下降**给内容子树——拖拽与轨道翻页只在条带内消费，条带外才照常命中内容。这与「自带拖拽区的容器必须把自身显式入链」同构（拖动带 = 滚动条带），由 `utest_scrollbar_containers` 的 `drag_within_band_does_not_descend_to_content` 守护。

### 3.2.1 覆盖绘制与命中链（追加命中盒）

**问题形态**：部分控件把面板画在自身布局盒**之外**（下拉面板、菜单浮层、标题栏 Snap 弹窗），即「覆盖绘制」——面板不占布局，`on_layout` 只报主框 / 栏条自身的尺寸。真实派发只经 `Widget::hit_test_chain`（`EventDispatcher::dispatch_mouse` 取它），而命中链的下降由**祖先**侧的包含闸决定：`Container::on_hit_test_chain` 等容器下降前判 `child.bounds().contains(local)`，只认**布局盒**。于是覆盖区连「进链」的机会都没有——把判据写进控件自己的 `on_hit_test`（兼容入口）对派发无效，在 `on_hit_test_chain` 里补判据同样无效（祖先根本不下降到本控件）。

**修法：闸在祖先侧，就在闸这一侧修。** 由控件把覆盖区**声明**给祖先，闸把这段区域并入判定：

| 角色 | 契约 |
|:---|:---|
| `Widget::extra_hit_box(ctx) -> std::optional<Rect>`（public virtual） | 控件声明「画在布局盒之外、仍归自己接管」的区域，**本地坐标**（原点即自身左上角，与 `on_hit_test` 的 `local` 同坐标系）。缺省返回 `std::nullopt` ⇒ 可命中区 == 自身布局盒，与未覆写时逐位等价 |
| `Widget::covers_extra_hit_box(local, ctx) -> bool`（public，非虚） | 判定入口唯一化：祖先的下降闸与自身入链判定共用它，杜绝「闸认、自身不认」或反之的分叉；无追加盒时恒 `false` |
| 祖先下降闸 | `cb.contains(local) \|\| child.covers_extra_hit_box(local - cb.origin, ctx)`——在原有判定后**追加**一项，故缺省情形与原判定逐位等价 |
| `Widget::hit_test_chain` 的自身入链 | 命中点落在追加盒内时自身同样入链；有 `Align` 收缩命中盒（`hit_size`）时，覆盖区正是靠这一项进链 |

已把闸并入追加盒的祖先：`Container`（兼容入口 `on_hit_test` 与派发入口 `on_hit_test_chain` 同口径）、`LazyList`、`GridView`、`ReorderableList`、`Scroll`、`TabBar`、`Splitter`、`ExpansionPanel`、`Dialog`。`OverlayHost::on_hit_test_chain` 刻意不加闸——浮层按绘制次序自顶向下逐个询问，由浮层自身决定收不收。

**控件侧判据单源化**：覆盖区的判据只写一份（私有 helper），`extra_hit_box()` 与 `on_hit_test()` 共用。兼容入口里不得再要求「点落在自身布局盒内」——面板本就画在盒外，该前提使分支恒不成立，与派发入口分叉（`TitleBar` 的 Snap 弹窗即曾如此）。

**「自身盒」分支须与闸同谓词**：`on_hit_test` 里判定自身盒的那一支必须写成 `Rect{0,0,bounds.size}.contains(local)`——与祖先下降闸逐字相同。此前三个控件各自额外加了 `local.y < 条/框高` 之类的**严格**比较，而 `Rect::contains` 是闭区间判定，于是边界行（y == 条高）上「派发入口命中、兼容入口不命中」。本次一并收敛；`Dropdown` / `MenuBar` / `TitleBar` 的逐点一致用例即钉住这条。

**z 序不受影响**：闸并入追加盒只放宽「能否下降」，不改变兄弟间的优先次序（仍按绘制逆序、视觉最上层优先）。故覆盖控件的面板若被**更晚绘制**的兄弟压住，重叠处点击归兄弟——与视觉一致；要让面板完整可点，须把它挂到真正的浮层宿主（`OverlayHost` / `Popup`）上。

**正面范式**：`Popup::on_hit_test_chain`（`popup.h`）在**自己的入口**里按 `anchor_` 把局部点重映射到内容盒后下降。另两种已收敛的形态见 `04-widget.md`：`Dialog`（内容盒外即遮罩区、自身入链吸收点击而不穿透）与 `Scroll`（视口 → 内容坐标换算后再下降，见「滚动的两套坐标系」）。

⚠️ **「不申报追加命中盒」≠「祖先不必开闸」**：`Popup` 覆写 `covers_descendant_extra_hit_box` 为恒 `false`（不把内容当追加盒折算），但它在常规流中占**零尺寸**盒，而 `Container` 的三道闸都按「盒与区域有交集」判定——绘制侧的遮挡剔除闸 `!global.intersects(clip)`（`Rect::intersects` 是**严格**比较，零尺寸盒恒假）、两道命中闸的 `cb.contains(local)`（闭区间但零尺寸亦恒假）⇒ 挂在普通容器下**整棵被跳过：画不出也点不到，且不抛错不告警**。`OverlayHost` 之所以可用，是因为它自己覆写了 `on_paint` 与 `on_hit_test_chain`、下降时**无条件**问每个子节点（连闸都不设），恰好绕过基类这两道闸。

修法是让这类宿主自己向三道闸申报可达区，两个入口**必须同改**（一个管绘制侧、一个管命中侧，只改其一造成「画得出点不到」或反向分叉）：

| 角色 | 契约 |
|:---|:---|
| `Widget::covers_remapped_descendant(local, ctx, self_origin)`（**public 非虚**）→ protected virtual `covers_remapped_descendant_at`（缺省恒 `false`） | 命中侧放行：把 `local` 换算到内容坐标系后判是否落在内容盒内。⚠️ `self_origin` 是本控件的**完整全局原点（x 与 y）**，与 `covers_extra_hit_box` 家族的 `ancestor_offset`（只累加、供翻转判据判「离视口多远」）语义**不同** |
| `Widget::paints_outside_layout_box()`（**public 非虚**）→ protected virtual `paints_outside_layout_box_at`（缺省恒 `false`） | 绘制侧放行：本控件是否在自身布局盒之外绘制内容 |

做成 public 转发入口 + protected virtual 的分层是**访问权限所迫**（`Container` 要对 `child.widget()` 提问，protected 成员在派生类里不可达），与既有 `covers_extra_hit_box` / `covers_own_extra_hit_box` 家族同构。缺省恒 `false` ⇒ 17 处现有 `covers_extra_hit_box` 调用点与所有既有容器行为**逐位不变**；「零尺寸一律放行」这条全局语义**不得**引入（负守卫见下）。

⚠️ **已知代价**：绘制侧放行意味着 `Popup` 内容不再被父容器的 clip 裁剪（可能被裁到视口外仍照画）。这是「`anchor_` 是全局坐标」这一既有语义的必然推论——内容本就不属于父容器的裁剪坐标系。

**验收**：`utest_overlay_host` 三条——`Column` + 打开的 `Popup` 像素级判据（有落墨）**与**命中链判据（盒内非空、盒外为空）**同时**成立；零尺寸兄弟控件（未覆写新钩子）仍被剔除，且两个放行钩子的**缺省值都是 `false`**（两段缺一不可——只钉外部行为会漏过「只改一侧缺省」的变异，因为另一侧仍绿）；盒内一点**既被绘制又被命中**、盒外一点两者都不（钉住三道闸同改）。变异自证：只改绘制闸 ⇒ 命中判据红（「点得到但看不见」）；只改命中闸 ⇒ 像素判据红（「看得见但点不到」）；缺省改 `true` ⇒ 负守卫的缺省值断言红。

**验收**：`utest_dropdown` / `utest_menu_bar` / `utest_title_bar` 三个套件守护——嵌 `Column` 与嵌 `LazyList` 条目两种宿主下覆盖区可点、覆盖区外不抢（面板底边以下的点仍归下方兄弟控件）、收起态逐位不变、展开结束后陈旧点不中、兼容入口与派发入口逐点一致；`utest_containers` 的 `default_extra_hit_box_equals_own_layout_box` 钉住缺省等价（密集取点上，命中链最深节点与「只按子布局盒判定」的参考实现逐点相同）。变异自证：只回退闸（保留控件侧追加盒）或只回退控件侧 `extra_hit_box()`（保留闸）都必须让上述用例转红——两者分别是必要条件。

#### 3.2.2 追加命中盒的聚合深度（子树上报）

**上一节的缺口是查询深度**：闸问的是「**直接子节点自己**申报了没」，不是「这棵子树里有没有人申报」。孙辈覆写了 `extra_hit_box()` 而中间的容器（`Row` / `Column` 等不申报的中间层）不申报时，门就在中间层判假——控件说「我这里可达」、祖先说「不可达」。真实形态是三层嵌套：设置面板的每行是 `LazyList → Row → Dropdown`，面板自下拉局部 `y = box_height_` 起，探点越过行盒下沿即落入这个洞。

**聚合语义（递归，与下降式同构）**：`covers_extra_hit_box(local, ctx)` 升级为「以本控件为根的**子树**是否覆盖此局部点」。两段判定——① 节点自身由 `extra_hit_box(ctx)` 申报的追加盒；② 逐个直接子节点，按其 `bounds().origin` 把点折算到子节点本地坐标，递归问该子节点的同一入口。折算方式与 `Container::on_hit_test_chain` 的下降式**逐字同构**，故聚合结果等价于「从该控件出发走一次命中链」。缺省路径（无覆写、无溢出）仍恒为假，与改动前逐位等价。

| 角色 | 契约 |
|:---|:---|
| `Widget::covers_extra_hit_box(local, ctx)`（public，非虚） | 聚合入口：自身申报 ∪ 子树申报。祖先下降闸只调这一个 |
| `Widget::covers_own_extra_hit_box(local, ctx)`（public，非虚） | 只问自身申报，恒 O(1)。`Widget::hit_test_chain` 判定「自身是否入链」用**它**而非聚合入口——自身入链意为「本控件接管这一个点」，把中间容器一并拽进链会改变链的组成 |
| `Widget::covers_descendant_extra_hit_box(local, ctx)`（**protected virtual**） | 聚合的递归下降段，只管后代。缺省遍历 `child_nodes()` 折算下探 |
| `Widget::may_declare_extra_hit_box()`（public 非虚）→ protected virtual `may_declare_extra_hit_box_at`（缺省 `true`） | 子树申报位：为假时聚合入口整段返回 `false`。`LeafWidget` 恒 `false`，`Container` / `SingleChild` 按任一直接子节点聚合，**不缓存** |

**申报位是保守下界，且必须可证**：缺省 `true` 保证任何不覆写者的聚合结果逐位不变；`false` 是「本子树永远不会有追加盒」的断言，判错会让覆盖区**静默**不可点。故凡覆写 `extra_hit_box` 的类（含 `LeafWidget` 派生）**必须**把 `may_declare_extra_hit_box_at` 覆写为 `true`。聚合值每次查询现算而不缓存：`children_` 是 protected 成员，派生容器有若干直接增删点（构造、整体换子、虚拟化回收），缓存失效点收不全——漏失效只会在**新增**申报型子节点后留下陈旧的 `false`，正是最坏的一类静默失败。收益口径：普通卡片表（`Column → Row → Leaf`）每次命中对每个不含该点的兄弟行省下一次全子树递归（`hit_test_x1000` 1920×1080@1.0 0.562 → 0.332 ms），详见 [`03-layout-render.md` §8.1](03-layout-render.md#81-painter)。


**覆写场景仅两类**（新增控件时按此二选一，不必逐处重写闸）：

1. **子节点来源或坐标系与布局盒不一致**——`LazyList` / `GridView` 的子项在 `live_` 表里（虚拟化，不在 `children_` / `child_nodes()` 中），须自行遍历；`Popup` 按 `anchor_`（**全局**坐标）绘制内容，基类折算算不出正确结果，覆写为恒 `false`（它是上一节的「正面范式」，在自己的 `on_hit_test_chain` 里重映射下降，**不把内容当追加盒折算**）。⚠️ 但它仍须经上一节那两个「重映射可达区」入口向三道闸申报可达区——覆写本钩子为 `false` 只是不申报追加盒，不等于祖先不必放行。
2. **带视口裁剪的容器必须覆写并加视口钳位**——`Scroll` / `LazyList` / `GridView`。虚拟化与滚动使子树里存在被裁出视口的节点；不钳位则它们照样申报追加盒，**一个肉眼不可见的区域变得可点**，比不做修复更糟。覆写时钳位与坐标换算必须与本控件 `on_hit_test_chain` 的下降口径**逐字同构**，否则出现「闸认、自身不认」。

**z 序与覆盖绘制并用的限制（形态约束，非缺陷）**：`on_paint` 按子节点**前向**绘制、`on_hit_test_chain` **逆序**下降。覆盖绘制不占布局，故其面板会被**更晚绘制**的兄弟行盖住——追加盒聚合修好的是「派发可达」，视觉残段仍在，且重叠处点击归视觉更上层的兄弟（与视觉一致）。**因此列表行内不得使用覆盖绘制不占布局的控件**；推荐替代是把面板挂到真正的浮层宿主（`OverlayHost` / `Popup`），它们按自身次序自顶向下询问。本仓不为此改绘制顺序：那样会在每帧绘制路径上引入「读一个在绘制期语义未定义的查询」，并改变全部容器的层叠语义。

**全局偏移的传递（翻转判据需要「离视口多远」）**：追加盒的坐标是**本地**的，但部分覆盖绘制控件要按「自己离视口多远」决定几何（`Dropdown` 贴视口下沿时向上翻）。这需要**全局**位置，故 `covers_extra_hit_box` / `covers_own_extra_hit_box` / `extra_hit_box` 均带一个 `ancestor_offset` 形参（**带默认值，缺省 `{0,0}`**，既有调用方零改动）：祖先下降时把自己累加的偏移传下去（`bounds.origin + cb.origin`），与 `hit_test_chain` 把 `bounds.origin` 逐层下传**同源**。默认值表示「调用方不知全局位置」，覆写方此时只能按纯本地几何判定，不得凭空假设自己在视口中的位置。

**两类几何读数各走各的通道，都不依赖绘制期缓存**（`Dropdown::PanelGeometry` 是完整样本）：

| 读数 | 通道 | 为何不能用别的 |
|:---|:---|:---|
| 视口逻辑高 | 查 `env_` 环境链上最近祖先注入的 `MediaQuery`（存的是 `root_env_` 地址，窗口期恒定、每帧原地更新） | 事件回调（`on_pointer_event` / `on_scroll`）签名**不带 `BuildContext`**，只有布局 / 绘制两条路拿得到环境 |
| 本控件全局顶边 y | 命中链下降时由祖先累加传入（`ancestor_offset`）；事件路径另有一路——`MouseEvent::position`（全局）减 `local_position`（本地） | 绘制期写回的 `focus_bounds_` **有缓存缺口**：`Widget::paint` 在显示列表缓存命中时提前 `return`，跳过 `focus_bounds_` 写入（`src/aurora/widget/widget.cpp`），故它不是可靠的真值源 |

⚠️ **写 `env_` 不可只写在 `on_layout`**：`Widget::layout` 在**布局缓存命中时直接 `return`、完全跳过 `on_layout`**（布局缓存恒开），故靠 `on_layout` 单点写入不可靠。本仓既有 `TitleBar` 正是把 `env_` 只写在 `on_layout`（`title_bar.h`）——同款隐患，仅因 `WindowChrome` 缺失时有 null 兜底而未暴露。正确做法：**`on_paint` 为主写入点**（每帧必过）+ `on_layout` / `on_mount` 为兜底。

**「视口」的两种语义（注入那份为准）**：① **第一真值源** = `Window::prepare_context` 注入 `root_env_` 的那份（`MediaQuery::from_surface`，等价于 `Window::size()` ← `Surface::size()`），多窗口下各窗口互不串；② **可选覆写** = 应用经 `Provider<MediaQuery>` 显式注入的子树视口，适用于把子树布局在嵌入区、面板应贴合该区而非整窗的场景。`PanelGeometry` 读的是「最近祖先 Provider 值」，无 Provider 时即落到 ①。`Provider<T>` 是本仓既有的按子树覆盖机制（`widget/provider.h`），`MediaQuery` 是其已支持的类型。

**验收**：`utest_dropdown` 新增五条——三层嵌套孙辈申报可达（`LazyList → Row → Dropdown`，正对照）、被裁剪的申报不可达（条目可见但面板整段在视口外）、`Scroll` 与 `LazyList` 两入口同形（派发链与 `covers_extra_hit_box` 同判）、面板翻转（贴视口下沿时向上）、面板限高 + 内部滚动（长列表尾部滚入后才可点）。变异自证：只回退 `covers_extra_hit_box` 的聚合段（保留控件侧 `extra_hit_box`）⇒ 三层嵌套用例转红；只回退 `LazyList` 的视口钳位 ⇒ 两条裁剪用例转红。两者分别证明「聚合」与「裁剪」各自是必要条件。 另有一条专钉「翻转不依赖绘制期缓存」：`panel_flips_up_at_viewport_bottom` 构造一个**从未 paint** 的 `Dropdown`（`focus_bounds_` 为零盒），经 `ancestor_offset` 传入全局顶边后仍须判为上翻。变异自证：把 `extra_hit_box` 里的 `ancestor_offset.y`换回 `focus_bounds_.origin.y` ⇒ 该断言转红（未翻转）。

#### 3.2.3 命中链的坐标模型：origin 与绘制仿射同源

**不变量**：命中链里逐节点记录的 `HitNode.origin`，必须与该控件在 `render_into` 里被绘制的**内容盒原点**逐位相等。二者是同一份读数，不得各算一份。

**为什么是硬要求**：`EventDispatcher` 按 `e.local_position = global − it.origin` 本地化坐标，消费方再拿它做本地几何判定（`Dropdown` 按 `local.y` 反算选项序号、`TitleBar` 按 `local.y` 定吸附边）。origin 少减一份平移，误差就整体落在「点得准不准」上——**可达但点不准**：覆盖绘制区照旧能进链（那是上一节的聚合判据），但交回的坐标偏了。

**同源的唯一真值源**：`Modifier::TransformInfo::translation`。`Modifier::transform` 把 `Padding` / `PaddingEdges` / `Align` / `Offset` 四类平移**一律**折进 `tf.translation`，绘制侧 `render_into` 据此算内容盒原点（`src/aurora/widget/widget.cpp`），命中侧必须复用同一份产物。**禁止**在命中侧另写一份「加不加 padding」的算式：只补 `Padding` 等于把病灶换个名字留下（`Align` 尤其要算，它已经通过 `hit_size` 收缩改变了命中盒，却不改记录的 origin）。

实现上由 `content_origin()` 一处产出（与 `render_into` 共用），`hit_test_chain` 的 `self_box.origin`、入链时记入的 `HitNode.origin`、以及 `covers_own_extra_hit_box` 的 `ancestor_offset` 三者同取该值——**三处必须一起改**，只改其一会让「派发入口」与「兼容入口」分叉。

**两处不必同源**：① `self_local`（原点归零）用于本控件自身的命中盒判定，其坐标系是内容局部，与 origin 无关；② 各容器覆写里由 `bounds.origin + cb.origin` 累加出的**子**盒——它接收的 `bounds` 已经是内容原点，故累加结果自动同源，不得再加一次 `translation`（会双重平移）。

**非恒等 matrix 分支**：`tf.matrix` 非恒等时绘制走离屏合成（内容盒先落在离屏缓冲、再经 `translate(local.origin) ∘ mtx` 贴回），此时内容盒**不存在单一「原点」概念**（旋转会让不同子节点的偏移方向不同）。本仓的处理是记 `tf.translation` 作代表点：与恒等支口径一致，且与 `adjust_for_transform` 保持互逆（实测往返误差 ~1e-5）。`adjust_for_transform` 的次序（`mtx⁻¹ · local − t`）经独立复算验证**与绘制正向映射互逆**，勿改。

**验收**：`utest_dropdown` 三条。① `padded_row_child_dispatches_the_option_actually_under_the_probe`：Column 内一行带 `padding(top: 8)`，行内放展开的 Dropdown，按第 1 行的**绘制位置**真点，`on_change` 收到的序号必须等于该序号——端到端，且判据对 origin 偏移敏感（同时断言「朴素布局原点」与「复算绘制原点」相差恰为 pad）。② `hit_node_origin_equals_the_independently_recomputed_paint_origin`：链上该节点的 `HitNode.origin` 逐位等于**独立复算**的绘制原点。③ `no_modifier_row_keeps_hit_node_origin_bit_identical`：无 modifier 时**容差 0** 的逐位相等，守住「缺省路径零变化」。

**预期值必须独立复算**：三条判据的期望原点都由测试自己按 `render_into` 的算式重算（`row_origin + (pad, pad) + dd_origin_in_row`），**不得取实现自己的输出当基准**——否则判据会跟着实现一起漂，变异打不红。变异自证：只在祖先闸那里把内边距减掉、而 origin 不同源 ⇒ 形态①②转红；把 `content_origin()` 退回 `widget_origin`（丢弃 translation）⇒ ①②③ 全部转红。

**与窗口盒查询的关系（`window_bounds()`，非本节不变量）**：上面的同源不变量是**帧内**的对齐（绘制与命中在同一帧用同一份 `tf.translation`），它**不覆盖事后查询**。公共面为此另有一条入口 `Widget::window_bounds()`，语义是「控件自身盒的**窗口逻辑 dp 绝对盒**」，算法见 [`04-widget.md`](04-widget.md#63-三条几何读数绘制盒--窗口盒--命中链-origin) §6.3。

它与 `HitNode.origin` 的关系必须讲清，否则会把两条读数当同一条用。下表为**修复前**的实测（视口原点 60、`offset_y_` = 200、内容 y = 200）：

| 读数 | 修复前取值 | 修复后取值 | 坐标系 |
|:---|:---|:---|:---|
| 真窗口 y（视口原点 + 内容 y − `offset_y_`） | 60 | 60 | 窗口逻辑 dp |
| `window_bounds().origin.y` | 60 | 60 | 窗口逻辑 dp |
| `HitNode.origin.y` | **260**（漏扣 `offset_y_`） | **60** | 窗口逻辑 dp（已修） |
| `paint_bounds().origin.y` | 200 | 200 | 内容 / 缓冲坐标（**不变**，见上） |

**坐标系重映射宿主下三读数的关系（`Popup`）**：上表的两条「已同源」结论只在**布局坐标系与窗口坐标系一致**的容器里成立。覆盖绘制型宿主会**另立一套基准**，此时三条读数各自的口径是：

| 读数 | `Popup` 内容控件的取值 | 坐标系 |
|:---|:---|:---|
| 真窗口位（派发链实际使用的） | `anchor_` + 内容盒内偏移 | 窗口逻辑 dp |
| `window_bounds().origin` | 同上（经 `Widget::child_content_origin` 替换基准后） | 窗口逻辑 dp |
| `HitNode.origin` | 同上 | 窗口逻辑 dp |
| `paint_bounds().origin` | 同上（`Popup` 不录离屏缓冲） | 窗口逻辑 dp |

**`Popup` 是三条读数唯一全部同源的形态**，因为它的绘制与命中都直接用 `anchor_` 这个全局基准、不录离屏缓冲。修复前 `window_bounds()` 沿 `layout_parent_` 递推看不到 `anchor_`（`Popup::on_layout` 把内容子盒 origin 钉在 `{0,0}`），读数少一个锚点 ⇒ 消费侧按该读数取点落不到控件，`type()` 的字符被基类 `Widget::on_text_input` 缺省 `is_handled = true` 静默吞掉。修法是**替换基准并终止上溯**而非叠加（叠加会读成「`Popup` 的树上位置 + `anchor_`」），详见 [`04-widget.md`](04-widget.md#63-三条几何读数绘制盒--窗口盒--命中链-origin) §6.3 的「坐标系重映射」。

⚠️ 因此**判据不得拿 `HitNode.origin` 当窗口坐标基准**去校验其它形态：它在滚动容器内不是窗口坐标（上表「修复前」列）。要独立校验某控件的可达框，只能用**真实命中链密集探针**实测「命中该控件」的点集外接框——那条通路与坐标系解耦。

**`HitNode.origin` 已修为真窗口坐标**（`Scroll::on_hit_test_chain` 下传时 y 扣 `offset_y_`）：修复前它给的是「视口原点 + 内容盒原点」，漏扣滚动量，使滚动容器内控件收到的 `local_position` 整体错位一个 `offset_y_`（实测点行视觉中心收到 −180，正确值 20）。修复后它与 `window_bounds()` 对同一控件、同一帧给出**同一个窗口位置**，消费侧无需自算折算。

**两条通路的坐标系是刻意不同的，不是漏改的同一处**：

| 通路 | 传递的量 | 坐标系 | 用途 |
|:---|:---|:---|:---|
| 事件本地化 | `HitNode::origin` | **窗口**坐标 | 派发器算 `local_position = position − origin` |
| 追加命中盒 | `ancestor_offset` | **视口**坐标 | 判「离视口多远」（`Dropdown` 据此决定面板翻上/翻下） |

`ancestor_offset` **刻意不扣** `offset_y_`：`widget.h` 声明其语义是「本控件原点在**视口坐标系**中的 y」，而翻转判据要的正是「离视口多远」——面板贴视口下沿时无论滚到哪都应翻上，该距离本就不含滚动量。改成窗口坐标会改掉这个翻转阈值（嵌套滚动场景下行为变化）。改动其一必须重新审视另一。

两者「同源」的准确含义是：共用同一份 Modifier 内容平移产物（`tf.translation`）、同一套坐标空间定义、同一帧的布局与偏移状态；**不是**逐位相等。判据相应地写成「窗口盒逐位等于**独立复算**的真窗口位」，而不是「等于 `HitNode.origin`」——后者会把上表的差额固化成期望值。

修复 `HitNode.origin` 使其成为真窗口坐标会改变滚动容器内所有控件的 `local_position`，属派发链语义变更，须另开提案，不在本条范围内。


### 3.3 嵌套滚动协调（滚轮余量上冒）

`dispatch(Widget&, ScrollEvent&)`（`event/dispatcher.cpp`）把滚轮判给**最近可滚动祖先**，并在内层吃到端点后把余量交给外层：

1. 取命中链，自**最深**（链尾）向根遍历；每个节点先按 `HitNode` 守卫经 `lock()` 判活并在整跳派发期间持住强引用，已回收节点整跳跳过（不得读裸 `ptr`），再跳过 `wants_scroll()` 为假的控件——可点击子控件（`Button` 等）不拦截滚轮，嵌套时最深滚动者优先。
2. 每一跳先把 `e.remaining_y` 归零再调 `on_scroll`：**不写余量的 handler 视为全量消费**（默认 0），与旧「一次性消费、不冒泡」约定逐位兼容，既有自定义 `on_scroll` 无需改动。
3. 该跳回传非零余量（clamp 后没吃尽的增量，与 `delta_y` 同单位同号）⇒ 令 `e.delta_y = e.remaining_y`，继续交给更浅一层可滚动祖先。
4. 链上存在可滚动者但全部吃完仍有剩 ⇒ 止步（返回 `true`）；链上**无可滚动者** ⇒ 兜底回落点命中目标直接派发一次、不再冒泡（保持历史行为）。

典型接线：`PullToRefresh` 包住 `Scroll`（外层，`wants_scroll()` 恒真且仅当子树在顶部时吃余量下拉）、`Scroll` 内嵌 `LazyList`（内层先滚，到顶/到底才把余量让给外层）。内层到端点、外层接手的端到端行为由 `utest_dispatcher` 的 `wheel_margin_bubbles_from_inner_scroll_to_pull_to_refresh` 钉住（全量冒 / 零冒 / 部分冒 / 反方向门控四种组合）。

### 3.4 悬停链与触控捕获链的持有形态

两条跨事件的链都只保存**自己的副本或快照**，不引用调用方的临时链：

- **悬停链**（`EventDispatcher::hover_chain_`）：`update_hover` 把新链写入成员缓冲，容量足够时复用同一块存储（稳态下每次 Move 不再新分配）。成本只剩「逐元素 `weak_ptr` 计数 +1」——这是必须复制的部分：调用方的链由本拍命中测试就地持有，`update_hover` 返回后仍要用于本拍派发，生命周期不覆盖下一次事件。
- **鼠标指针捕获链**（`pointer_capture_`）：按下时把命中链整体移入表项（不拷贝），Move 期间以引用复用；Release 先把链移出表项再擦除，以引用派发后释放。
- **触控捕获链**（`TouchDispatcher` 的 `capture`）：以共享只读快照（`std::shared_ptr<const std::vector<HitNode>>`）持有，活跃期多个触点共享同一份、不再逐拍复制整链。快照发布后**不得原地修改**——任何「清空再填充」都会让仍持有该快照的读者看到半新半旧的链。
- **失效与判活**：链每次由新的命中测试产出才整体替换；控件析构不改写既有快照，链内 `weak_ptr` 失效即视为该节点已回收，通知前 `lock()` 判活并跳过（口径同 §3.3），绝不解引用裸指针。

### 3.5 指针移动的帧内合并

操作系统按输入设备采样率投递移动事件（可达每秒数百次），渲染却每帧一次；同一帧内的中间位置在下一帧前就会被覆盖。`WindowHost` 因此在事件泵入口把 `MouseAction::Move` 收进单一待投递项：

1. **只留最新样本**：一帧内收到多次移动只保留最后一次的位置，其余直接丢弃；不插值、不补发中间点。
2. **冲刷时机**：帧尾（`pump_events` 收束时）派发一次；遇到任何非移动事件（按下 / 抬起 / 滚轮 / 离开 / 焦点 / 字符输入 / 触控 / 拖放 / 窗口事件）先冲刷待投递项再处理该事件，保证「先移动、后按下」的先后不被合并改变。程序化 `dispatch(Event&)` 入口同样先冲刷，调用方看到的仍是「本次移动已生效」。
3. **一致性**：合并只减少移动的派发次数，最终指针位置、按下 / 抬起的目标、悬停进出的先后顺序与点击路由与逐事件处理逐项一致；控件数到的移动次数据此由「每次采样」变为「每帧至多一次」，属可观察行为变化。
4. **不得越权复用命中结果**：合并后的每次派发仍完整走一遍命中测试。命中测试带副作用（例如 `WindowResizeGrip` 在 `on_hit_test_chain` 内定边档并据此给出悬停光标），跳过它会让悬停光标停留在上一个形状，因此不存在「同控件内跳过重新命中」的旁路。

端到端行为由 `utest_dispatcher` 的帧内合并用例钉住（一帧多次移动只派发一次、终态与逐事件处理相同）。

---

## 4 焦点管理

### 4.1 FocusManager

`FocusManager`（`event/focus.h`）持 `root_` 与 `focused_`，接口：`set_root(Widget*)`、`set_focus(Widget*, FocusDirection, FocusArrival)`、`request_focus(Widget*)`、`has_focus(const Widget*)`、`clear()`、`move_focus(FocusDirection)`、`focused()`、`set_on_change(cb)`、`push_scope(Widget*)`、`pop_scope()`、`scope_depth()`。`set_focus` 的到达方式参数默认 `FocusArrival::Programmatic`（环可见），故显式聚焦的全部既有调用点行为不变；`move_focus` 恒以 `Keyboard` 送达，`push_scope` 的入口落点以 `ScopeEntry` 送达（见 §4.4）。

`FocusDirection`（`focus.h`）取值 `Forward` `Backward` `Up` `Down` `Left` `Right`。

**焦点作用域栈（模态焦点陷阱）**：`push_scope(subtree)` 把 `move_focus` 的候选集限定在 `subtree` 子树内（Tab 循环不逃出，scope 内自然回卷），并自动把焦点移入子树内首个可聚焦控件（无候选则保持原焦点），同时快照压栈前的焦点及其到达方式供 `pop_scope` 恢复；入口落点以 `FocusArrival::ScopeEntry` 送达（默认不画环，见 §4.4）。`pop_scope()` 弹出栈顶作用域并恢复压入前焦点（已回收则清除焦点），到达方式沿用快照值（指针链路恢复 `Pointer`、键盘链路恢复 `Keyboard`），空栈为 no-op。供模态弹层（Dialog / Popup / Drawer）打开时配对调用；可嵌套（多层弹层各自 push / pop，恢复顺序与压栈相反）。`scope_depth()` 返回当前作用域深度（0 = 无作用域，Tab 遍历整棵根树）。

**焦点控件的生命周期契约**：`FocusManager` 以裸指针记录焦点控件，**不拥有**它；焦点控件常在自身被重建 / 回收后仍留在记录里（如输入框所在页面被 `push_replacement` 换掉）。故内部与 `HitNode` 同构地附带弱引用守卫（构造时探测是否由 `shared_ptr` 持有，栈 / 成员控件回退为裸指针）。`focused()` / `has_focus()` / `set_focus()` / `move_focus()` 一律经存活视图取用：焦点控件已被回收时 `focused()` 返回 `nullptr`，键盘与文本派发据此安全返回 `false`，**绝不对已释放内存做虚调用**。

### 4.2 组件焦点接口

`Widget` 提供：`focusable()`、`set_focusable(bool)`、`wants_focus()`（虚钩子，Tab 停点意愿，见下）、`tab_index()`、`set_tab_index(int)`、`is_focused()`、`request_focus()`、`on_focus_change(bool)`（虚钩子，基类维护 `is_focused_` 并标脏重绘）、`focus_arrival()` / `set_focus_arrival()`（最近一次获焦的到达方式，由 `FocusManager::set_focus` 写入）、`wants_focus_ring()`（虚钩子，基类统一焦点环开关）与 `focus_ring_shown()`（本帧是否画环，见 §4.4）。

**焦点管理器「随派发可得」**：`EventDispatcher::dispatch(Widget&, MouseEvent&, FocusManager*)` 在派发期经线程局部暴露「当前焦点管理器」（`current_focus_manager()`），`request_focus()` 读之，无需在每控件上递归注入。无焦点管理器（`nullptr`）时 `request_focus` 静默 no-op。

**派发栈外的焦点管理器解析**：线程局部槽位只在派发栈内有效，而模态层的开关常发生在栈外（主队列回投、异步结果回投、定时器）。这类调用点一律经 `resolve_focus_manager(Widget&)`（`event/focus.h`）而不是直读 `current_focus_manager()`，解析序为：① 派发期实例；② **按根登记的宿主权威实例**；③ 沿 `layout_parent()` 上溯到控件根后取/建按根缓存的兜底实例。第②项由 `WindowHost` 在构造期以 `detail::bind_root_focus_manager(scene.root(), &focus_)` 登记、`teardown()` 用 `detail::unbind_root_focus_manager` 注销；匹配判据是「控件布局父链上含该根」而非链顶相等（宿主登记的 `Scene` 根与实际链顶的安全区下沉壳差一层）。这条登记不能省：兜底实例虽按根缓存却**不与宿主共享**作用域栈，`push_scope` 压到它上面后派发器遍历的仍是宿主那份栈 ⇒ 模态层打开而 Tab 照常跑进遮罩后的控件（键盘门禁看着「压过栈」，实际一帧都没生效）。

`move_focus` 按 `tab_index` 稳定排序后循环取前 / 后一个；Tab / Shift+Tab 由 `dispatch(Widget&, KeyEvent&, FocusManager&)` 识别并转 `move_focus`。

**三个「控件优先、宿主兜底」钩子**：激活键、方向键、Tab 三类键各自有一个 opt-in 虚钩子，共用同一约定——**默认 false，宿主语义逐字节不变；覆写为 true 后派发器先投递 `on_key_event`，其消费（`is_handled`）即止；未消费才回落宿主的全局语义**。因此控件只需处理自己认识的按键，其余按键行为保持不变，无需为不关心的组合键写空实现。三个钩子都只在**焦点控件**上探测，不经冒泡（键盘路由本就不冒泡），且都只在 `KeyAction::Down` 阶段生效。

| 键类 | 宿主默认语义 | 控件级 opt-in 钩子 | 未消费时回落 |
|:---|:---|:---|:---|
| 激活键（Enter / Space） | `focused->activate()` | `wants_activation_keys()` | `activate()` |
| 方向键（↑ / ↓ / ← / →） | `move_focus(dir)` 几何焦点导航 | `wants_navigation_keys()` | 几何焦点导航 |
| Tab / Shift+Tab | `move_focus(Forward/Backward)` 焦点序遍历 | `wants_tab_keys()` | 焦点序遍历 |

`wants_tab_keys()` 取复数形式：Tab 与 Shift+Tab 一对都算，前进 / 后退方向由事件自身的 Shift 修饰位给出，钩子不区分二者。

**激活键（Enter / Space）路由**：`Enter` 与 `Space` 归为「激活键」，默认由派发器直接调用焦点控件的 `activate()`（按钮等「按下即激活」语义），控件本身观察不到这两个按键。需要观察 Enter 的文本录入类控件（`TextInput` / `RichTextEdit`）覆写 `Widget::wants_activation_keys()` 返回 true：派发器先投递 `on_key_event`，其消费（`is_handled`）即止；未消费才回落 `activate()`。`TextInput::on_submit`（Enter 提交）即由此路径可达——若只依赖激活语义，Enter 会被在焦点路由前消费掉而永远到不了控件。

**方向键（↑ / ↓ / ← / →）路由**：与激活键同构的「控件优先、宿主兜底」约定。方向键默认归 `FocusManager::move_focus(dir)` 做几何焦点导航，控件观察不到；覆写 `Widget::wants_navigation_keys()` 返回 true 的控件先收到 `on_key_event`，消费即止、焦点不动，未消费才回落几何焦点导航。认领方向键的两类控件：文本录入类（`TextInput` 与 `RichTextEdit` 的 ←/→ 移光标与 Shift 扩选）与键盘重排类（`ReorderableList`）。**文本录入控件必须在此认领**：单行输入框左右键若落到几何焦点导航，`move_focus(Left/Right)` 一旦命中候选就把焦点移走，此后所有按键（含退格）都发给新焦点控件，输入框当场失焦且再也无法用键盘编辑——这正是无人认领时的错误形态。未被认领的方向（如单行框的 ↑/↓）仍走焦点导航，默认 `false` 对既有非文本控件逐字节不变。

**Tab 键路由**：`Tab` 与 `Shift+Tab` 默认归 `move_focus(Forward / Backward)` 做焦点序遍历，焦点控件观察不到这两个按键。带自有 Tab 语义的复合控件（字段分组的「跳到下一组」、树件的同级折叠切换、分区跳转等）覆写 `Widget::wants_tab_keys()` 返回 true：派发器先投递 `on_key_event`，消费即止、焦点不动；未消费才回落到焦点序遍历，故控件只需处理自己认识的组合键。框架**不内置**任何此类终端控件，钩子给出即可，由消费者自行覆写。

**端点键（Home / End）语义**：`Home` / `End` 不属派发器的 Tab / 方向键 / 激活键任一类别，因此**无需认领**——未匹配全局快捷键时天然经焦点路由直达焦点控件，控件消费即止。两个文本录入控件都把它实现为「文本 / 文档两端」：单行框本无行首行尾之别，`Home` / `End` 即文档首尾；`RichTextEdit` 取**行内**语义——裸 `Home` / `End` 跳到光标所在行的行首 / 行尾（`line_bounds_for()` 给出该行的 `[begin, end)` 文档下标区间，`end` 不含行尾换行符；光标越界或空文档时该区间退化为整篇），主修饰键 + `Home` / `End` 才跳整篇文档首尾。两者且与 ←/→ 共用各自的选区模型：非 Shift 时跳光标并清选区，Shift 时从光标扩到对应端点。`TextInput` 额外约束：光标本已在端点且原无选区时，Shift+`Home`/`End` 的扩选结果为空，不得伪造一个单字符选区（否则一次退格会删掉无辜字符）。

**Tab 停点的分级默认**：一个控件进入 Tab 序的条件是 `focusable() && wants_focus()`，两个谓词分工不同，不可混用：

- `focusable()` 是**宿主侧的显式开关**（默认 `true`）：`false` 一票否决，`true` 只代表「宿主没否决」，不代表该停点存在。
- `wants_focus()` 是**控件类型侧的意愿**（`Widget` 基类默认 `true`）：由类型自己声明「我是不是一个交互停点」，宿主无需逐个关闭。

覆写为「有输入语义才入序」的只有两类：**纯布局容器**（`Container` / `SingleChild` 基类——`Column`/`Row`/`Stack`/`Grid`/`Wrap` 与 `Show`/`Provider`/`Lifecycle`/`Badge` 等，它们本身不接受输入）与**纯展示件**（`Text`/`Divider`/`Spacer`/`Placeholder`/`RichText`/`Progress`/`Skeleton`/`ImageView`/`Canvas`/`BreakpointBuilder`/`LayoutBuilder`）。判定统一走 `Widget::has_input_semantics()`（protected）：`wants_click() || modifier.has_gesture() || modifier.has_context_menu() || wants_scroll() || wants_navigation_keys() || wants_activation_keys() || wants_tab_keys()`——任一成立即认为该控件确实需要键盘到达，于是同一个 `Text` 挂上 `.clickable(...)` 后自动回到 Tab 序，宿主不必再改焦点属性。因此该覆写是**减法而非一刀切**：自带滚动语义的容器（`Scroll`/`LazyList`/`LazyRow`/`GridView`/`ReorderableList`/`PullToRefresh`）与自带点击的 `ExpansionPanel` 仍是停点。**交互控件无需任何声明**（基类默认 `true` 已覆盖）。三个 opt-in 钩子都计入本谓词：认领 Tab 的控件若被漏并，会因不在焦点序里而永远拿不到焦点——它能收到 `on_key_event`，却收不到那一次能让自己进入序的 Tab。

分级只作用于 `move_focus` 的候选集，**不影响**指针 Press 的焦点归属（§4.3）与 `set_focus` / `request_focus` 的显式聚焦——二者仍只看 `focusable()`，因此点击一个纯展示容器依然不会误清焦点，而业务代码强制聚焦任何未被否决的控件都仍然成功。

### 4.3 Press 焦点归属与点击失焦契约

鼠标 / 触控 `Press` 时，焦点归属为**命中链上自最深命中向根找到的第一个可获焦控件**（点到不可获焦的装饰子控件时归属其可获焦祖先，如按钮内的图标）。

**整条链都不可获焦**（点到纯展示容器）或**命中链为空**（点到根外空白）均视为点击空白——`FocusManager` 清焦点（`set_focus(nullptr)`），旧焦点控件收到 `on_focus_change(false)`（`Text` 据此清除选区高亮，`TextInput` 据此隐藏光标）。

鼠标与触控路径行为一致，且两条 Press 分支都以 `FocusArrival::Pointer` 送达焦点——焦点照给，但不画基类统一焦点环（见 §4.4）。`Release` **不**切换焦点，避免拖选结束落在别处时选区被清。

`TextInput` 点击时 `request_focus`，`is_focused()` 控制光标显示；该自主请求**保留**派发器已记下的到达方式，不把指针送达改写成程序化送达。

### 4.4 焦点可视化：基类统一焦点环

焦点态必须在像素上可判定，否则人工侧只能靠猜（`Button` 这类控件自身不画任何聚焦外观）。为此 `Widget::paint_content` 末尾由**基类统一绘制焦点环**：判据集中在 `Widget::focus_ring_shown()`——控件持有焦点（`is_focused()`）、`wants_focus_ring()` 为 `true`、且**焦点既非指针按下送达也非作用域入口落点**（`focus_arrival() != FocusArrival::Pointer && focus_arrival() != FocusArrival::ScopeEntry`）时，在其视觉盒外画一圈圆角边框，环色取主题命名令牌 `focus.ring`（未登记时回退 `primary`，见 [`07-environment-modifier.md`](07-environment-modifier.md#51-主题值对象与角色集) §5.1）。绘制分支与 `dirty_bounds()` 的外扩判据**共用这同一个谓词**，不得各写一份条件：画了却不标脏 = 环被裁剪吃掉，标脏却不画 = 白擦一圈。

- 几何：环带严格落在盒外 **2–4 dp** 的带宽内（间距 2 dp + 环宽 2 dp，圆角 4 dp 小于常见控件圆角故不与边框弧线相交）。**不得压在控件自身边缘像素上**——否则会把 `RichTextEdit` 之类贴着边缘绘制的-caret / 边框像素覆盖掉。这三项常量是 `Widget` 的 `AURORA_FOCUS_RING_GAP` / `AURORA_FOCUS_RING_THICKNESS` / `AURORA_FOCUS_RING_RADIUS`，绘制与标脏共用同一份（不得各写一份，否则脏区与像素会漂移）。
- **环色（裁决）**：默认主题的环色是**极性色**（浅色主题纯黑、深色主题纯白），由 `Theme::light()` / `Theme::dark()` 登记 `focus.ring` 令牌提供，**不再直接取 `primary`**。理由：环与它所标注的控件同色时，会被知觉归组成「控件自带的一圈边框」，用户读作「控件变小了」——`primary` 恰是 `Button` 的默认底色，故原口径下这条误读必然发生。判据不是「环与页面底色的 WCAG 对比度」（纯蓝环对白页面有 8.59:1，指标合格却仍然误读），而是**环须与控件自身底色拉开**；实测该拉开幅度：极性色 2.44:1（浅）/ 3.90:1（深），蓝相强调色 1.90:1，中性灰浅底 1.02:1。
- 回退：主题未登记 `focus.ring` 时环色回退 `primary`，即改动前的行为逐位不变。因此既有自定义主题不会因本条被单方面改色；要拿到新的默认观感，须显式改用 `Theme::light()` / `Theme::dark()` 或自行登记该令牌。
- 开关：`wants_focus_ring()`（`Widget` 基类默认 `true`，虚钩子）已自带聚焦态外观的控件覆写为 `false`，以免双环。当前唯一覆写者是 `TextInput` 与 `RichTextEdit`（它们画 Fluent 式主题色加粗聚焦边框，`paint_frame`）。它是画环的**必要非充分**条件，最终显隐看 `focus_ring_shown()`。`IconButton` 旧版自绘环且未覆写本谓词，键盘到达时双环；现删除自绘环、**不**新增覆写者，统一走基类环——副作用是指针到达获焦时按 `focus_arrival != Pointer` 抑制环，不再画环（此前自绘环不区分到达方式）。该行为变更由 `utest_focus_ring` 与图标按钮用例钉住。
- 重绘：`on_focus_change(bool)` 基实现在维护 `is_focused_` 后调用 `mark_needs_paint()`，故焦点变化必然进下一帧，环不会「逻辑上聚焦、像素上无环」。**到达方式变更同样要进下一帧**：`FocusManager::set_focus` 命中「新焦点即当前焦点」分支时不重发 `on_focus_change`，但到达方式一旦改变就必须 `mark_needs_paint()`，否则「按 Tab 出了环、又用鼠标点它」会把环留在帧上。
- **到达方式（裁决）**：焦点环按焦点**如何到达**分级显隐，来源由 `FocusArrival` 表达、`FocusManager::set_focus` 随焦点一并写入控件（`Widget::focus_arrival()` / `set_focus_arrival()`）：
  - `Pointer`——指针 / 触摸按下送达（`EventDispatcher::dispatch_mouse`、`TouchDispatcher::dispatch` 的 Press 分支）。**不画环**：控件此刻已有 pressed / hover 反馈，再补一圈会被知觉归组成「控件自带的一圈边框」，读作「控件变小了、外侧多一圈边」。
  - `Keyboard`——`move_focus`（Tab / Shift+Tab / 方向键）送达。该入口只由键盘驱动，故恒记 `Keyboard`，**必画环**。
  - `Programmatic`——显式聚焦（`set_focus` / `request_focus`）、无障碍 `SetFocus` 动作、Inspector 直改焦点。无从判断用户所处模态，**保守按可见处理**，因此改动前那些调用点的观感逐位不变。
  - `ScopeEntry`——焦点作用域入口（`FocusManager::push_scope` 把焦点自动移入弹层子树首个可聚焦控件）。该落点是打开弹层的默认落点、不是用户导航到达，**不画环**：鼠标打开模态弹层时首个控件（常为关闭钮）不会立刻套环，首次 Tab / 方向键导航转 `Keyboard` 后才画环。作用域退出恢复（`pop_scope`）不重新写成 `Programmatic`，而按压入前快照的到达方式恢复：指针打开 / 关闭弹层的链路恢复 `Pointer`（不在触发控件上凭空留环），键盘链路恢复 `Keyboard`（环保持）。
  - 控件在自有 `on_pointer_event` 里自主 `request_focus()`（`TextInput` / Spin 值区 / `Text` 选区等）时**保留该控件已有的到达方式**，不改写成 `Programmatic`：派发器已先记下 `Pointer`，若覆盖就成了「点按钮无环、点 Spin 值区有环」这种取决于谁先改焦点的观感。
  - 对齐：浏览器 `:focus-visible`、WinUI 的 `FocusVisual`、Qt 的 `TabFocusReason` vs `MouseFocusReason` 都以「指针送达不画环、键盘送达必画环」为共识，本条采其**保守子集**——只关指针与作用域入口这两条非导航路径，显式程序化聚焦一律显环，键盘首导航后必显环。
  - **未采用**浏览器 / Chrome 的「全局交互模态」规则（脚本 `element.focus()` 沿用最后一次用户手势的模态、按任意键即恢复可见环）。那条规则把可见性挂在派发器的全局状态上，会让「焦点在第几个停点」这类像素验收随历史操作漂移；本库改为把到达方式记在每个控件上，判定局部、可重放。代价：指针点击后再用脚本/无障碍聚焦同一控件时仍无环，须按 Tab 或点击其它键盘停点才恢复可见——与浏览器观感一致，故不视为缺陷。
- 可观测性：环是键盘与程序化停点的像素证据，配合树快照里持有焦点节点的 `focused: true`（见 [`08-tooling.md`](08-tooling.md)），Inspector 与人工验收都能在不依赖控件自觉的前提下确认焦点落点。**指针送达的焦点没有环**，因此「有无环」不再等价于「有无焦点」：验收指针路径须以 `focused` 标记为准，环只用于确认键盘/程序化停点。
- **脏区（关键契约）**：环画在控件自身盒**外**，而 `paint_bounds()` 只含自身盒，因此标脏**不得**直接用 `paint_bounds()`——必须用 `Widget::dirty_bounds()`（= 自身绘制盒 ∪ 盒外装饰）。该契约有两个方向，缺一即错：
  - 获焦帧：脏区不含环带 → 环落在 `push_clip` 之外被裁掉，「逻辑上聚焦、像素上无环」（要靠别的控件恰好同帧标脏扩大合并框才偶发出现）。
  - 失焦帧（或尺寸变化后）：脏区不含环带 → 上一帧的环像素无人重绘，残留成「盒外一圈主题色，看起来比控件自身盒大」。
  汇聚点共两处，都要走 `dirty_bounds()`：`Window::install_dirty_sink`（普通窗口坐标）与 `Scroll::on_descendant_dirty`（离屏内容缓冲的内容坐标系，脏带若漏环则残留固化在缓冲里随视口反复上屏）。回归见 `tests/integration/itest_dirty_clip_paint.cpp` 的 `focus_ring_band_repainted_when_focus_changes` / `focus_ring_band_inside_scroll_repainted` / `pointer_arrival_hides_the_ring_with_no_band_residual`（不变量：部分脏区重绘与整帧重绘逐位一致），显隐分级见 `tests/unit/utest_focus_ring.cpp` 与 `tests/unit/utest_dispatcher.cpp` 的到达方式用例。
- 口径变更：本节曾裁决「不采用 `:focus-visible`（仅键盘触发环）」，理由是它需要给 `FocusDirection` 增「非导航来源」并让派发器透传，且会使指针点击后的焦点在像素上不可判定。两条理由现已不成立：来源有独立载体（`FocusArrival`，不扩 `FocusDirection` 的导航语义），不可判定性由树快照 `focused: true` 兜住；而「点后外侧多一圈边、控件像变小了」的误读恰是无条件的环造成的。故以上一条取代旧裁决，旧口径不再适用。

---

## 5 手势与拖拽

### 5.1 手势识别器

`event/gesture.h` 提供识别器：

| 识别器 | 说明 |
|:---|:---|
| `PinchRecognizer` | 双指捏合缩放；锁定两个 pointer id，跟踪 `initial_distance_` / `current_distance_` |
| `RotationRecognizer` | 双指旋转；锁定两个 pointer id，跟踪 `initial_angle_` / `current_angle_` |
| `DragRecognizer` | 单指拖动（pointer-agnostic）：超 `slop`（默认 8 逻辑 dp）起拖，按 pointer_id 锁定首按点（中途其他指插入不换锁），起拖瞬间按 \|dx\|\>\|dy\| 锁主轴（`DragAxis`）；`delta()` 起拖后仅输出锁定主轴分量（未起拖或未锁轴时为原始位移）。`on_mouse` / `on_touch` 双入口（触摸取首个活跃点，单指语义）；纯识别器，不接触动画、不持有 State |

`DragRecognizer` 的动画消费方 `DragToDismiss`（跟手 + spring 接管）见 §6.7。

`Modifier` 层提供 `.draggable(...)` 与 `.long_press(...)` 两个手势修饰节点（单指），由 `Draggable` / `LongPress` 驱动（见 [`07-environment-modifier.md`](07-environment-modifier.md)）。

### 5.2 拖拽

| 类型 | 说明 | 位置 |
|:---|:---|:---|
| `DragData` | 拖拽载荷，含 `mime_type`（`"text/plain"`、`"aurora/widget"` 或自定义） | `drag_drop.h` |
| `DragSession` | 一次拖拽会话，跟踪 `origin_` 与 `active_` | `drag_drop.h` |
| `DropTargetCallbacks` | 放置目标回调集 | `drag_drop.h` |

上表是**应用内**拖拽（进程内控件重排 / 手势，不经 OS 拖放协议）。与之并列的另一条路径是**跨进程系统拖放**（资源管理器 ↔ 应用），由 `SystemDropEvent` 事件族表达，二者不共用类型也不共用回调：

- **四态共用一个结构**：`SystemDropEvent` 以 `phase` 字段区分 `Enter` / `Over` / `Leave` / `Drop`（与 `MouseEvent` + `MouseAction` 同款惯例，不造四个事件类型）。四态**一律不冒泡**、只交给命中目标——沿用文件拖放的既有派发规则；`Enter` / `Over` 是「询问」态，读取载荷按空口径返回，**只有 `Drop` 态保证带载荷**。
- **坐标口径**：`position` 与其余位置类事件一致，取「整幅表面逻辑坐标」（§2.3）；后端只做「屏幕 → 客户区 → 逻辑」一次换算，命中侧以整窗下沉壳为派发根，与绘制共用同一条平移。
- **accept 查询是单一真值源**：`Widget::query_system_drag_accept(formats) -> DragAction` 返回「本控件会执行什么动作」，基类默认 `DragAction::None`（不接受）。派发器在 `Enter` / `Over` 两态命中后调用它，与源建议动作 `proposed` 求交写入 `allowed`（两侧表态冲突即 `None`），宿主据此决定 OS 光标反馈。该查询在 `Over` 态按指针采样频率发生，**实现须常量级、禁止触发重布局**。
- **载荷读取**：`DragPayload` 是 pimpl 的只读句柄（`std::shared_ptr<const DragPayload>`），按 MIME 取原始字节；`files()` / `text()` / `image()` / `bytes(mime)` 为便利读取，一律返回 `Result`，**格式不存在 = `Ok` 空值**（空内容不是失败，与 `Clipboard` 同口径）。`files()` 解码 `text/uri-list`，只返回结构性合法的本地路径条目：非 `file` scheme 的行静默跳过，解码出口另已过滤内嵌 NUL / 控制字节、独立 `..` 段、空条目与非空 authority（口径同 [`08-platform-shell-2.md` §8.2](06-app-platform/08-platform-shell-2.md#82-剪贴板)）。**过滤不等于授权**，路径是否落在允许目录内、符号链接与权限由调用方负责。
- **动作口径**：`DragAction{None, Copy, Move, Link}`，`None` 表示不接受 / 无动作（也是取消与失败的返回值，**不是成功**）。
- **拖出（事件驱动执行模型）**：控件经 `on_provide_drag()` 声明 `DragOffer`（格式清单 + 按 MIME 提供字节的回调，另含虚拟文件清单、可选影像与热点偏移、源侧缺省动作、Move 确认回调五组可选字段），`begin_system_drag()` 经 `system_drag::begin` 发起会话——**发起即返回**，不阻塞到会话结束（单线程 UI + 帧循环下，阻塞即要么饿死回调、要么引入嵌套消息泵的重入面；平台壳侧契约见 [`08-platform-shell-5.md`](06-app-platform/08-platform-shell-5.md#89-系统拖放跨进程) §8.9）。`system_drag::cancel()` 调用时机不受限（会话外 no-op、会话内取消并就地收口在途读取）。终态经帧循环 `system_drag::pump_reads()` 投递。结束回调族与应用内拖拽的 `on_drag_end` **刻意分名**（同一控件上两套拖拽语义不共名）。
- **源侧回调族四条序列**（`on_system_drag_begin` / `on_system_drag_cancel` / `on_system_drag_end(outcome, action)`，五种路径缺一即契约不全）：

  | 路径 | 回调序列 |
  |:---|:---|
  | 成功落放 | `begin` → `end(Succeeded, 协商出的动作)` |
  | 被取消（Esc / 系统取消） | `begin` → `cancel` → `end(Cancelled, None)` |
  | 被拒绝（目标不接受） | `begin` → `end(Rejected, None)` |
  | 会话中途异常终止 | `begin` → `end(Failed, None)` |
  | 发起失败（无后端 / 能力位 false / 要约不合法） | `end(Failed, None)`（**无 `begin`**） |

  `on_system_drag_cancel` **只**出现在被取消路径且严格早于 `end`；「被拒绝」与「中途异常」序列逐字相同，靠 `SystemDragOutcome` 区分——**正因如此 outcome 必须进签名**。「无要约控件」（`on_provide_drag()` 返回 `std::nullopt`）连 `end` 都不派发：从未发起过会话、无可收尾的拖出态。控件销毁即取消在途会话，终结回调不落到已回收对象上（双轨判活：shared_ptr 轨 `weak_from_this()`、栈 / 成员对象轨销毁令牌）。
- **Move 确认与回滚**：目标接收成功后源删除回调（`DragOffer::on_move_confirmed`）被调用一次，且**严格早于** `on_system_drag_end(Succeeded, Move)` 投递（事件驱动下该顺序从外部可断言；源不得在收到确认前删除数据）。删除回调返回 `Error` ⇒ 会话终态改写为 `Failed` + `Move` 并上报 `system-drag-move-rollback`，目标侧数据保持不动。
- **修饰键翻译归属（唯一翻译点）**：`proposed` 由宿主 / 后端在派发前经 `system_drag::proposed_action_for(modifiers, default_action)` 一次写定；控件只读 `proposed` 与 `allowed`、不做翻译（控件侧不存在第二处翻译）。Ctrl → Copy、Shift → Move、Ctrl+Shift → Link（Windows 惯例）；无有效修饰键 ⇒ 取源侧缺省动作（`DragOffer::default_action`，缺省 `Copy`）——`ModifierKey::None` 两义（没按 / 程序化合成），不可靠修饰键缺席推定。比对前按 `AURORA_MODIFIER_PRESSABLE_MASK` 摘除锁定态位（NumLock 常开的实现上 Win32 `GetKeyState` 一类返回含锁定态位，不摘会让 Ctrl 组合静默失配且本地难复现）。
- **非阻塞读取契约**：`DragPayload::read_async` 与 `SystemDropEvent` 的 `*_async` 便利读取登记在途项，结果经帧循环排空兑现（宿主不排空 ⇒ 回调不到，不谎报）；同一 const 句柄可并发读取、各自独立兑现一次、不互相取消；墙钟超时兑现 `system-drag-read-failed`；会话收口就地兑现，不悬挂。同步 `bytes()` 一族保留供小载荷与同步后端；事件层便利读取与 `DragPayload` 直连两条路结果一致。
- **自动滚边协议**：拖放悬停近边缘的滚动由 `DragAutoScroll` 内核驱动（`scroll_viewport.h`）——时间戳全部由调用方帧计时供给（内核不自读时钟，宿主可冻结 / 快进）；按侵入深度比例给速，带宽 clamp 到视口半高；共享常量 `AURORA_AUTO_SCROLL_THRESHOLD_DP = 48.0`（与 `ReorderableList` 同名缺省值相等——进程内拖拽与跨进程拖放两条路径手感一致的锚点）与 `AURORA_AUTO_SCROLL_MAX_SPEED = 600.0`；带外 / 视口未定尺 / 新鲜度超时（`AURORA_DRAG_AUTO_SCROLL_STALE_S = 1.0`，意图沉默即收车）就地收车。派发落点 `Widget::on_system_drag_auto_scroll(position)`：基类沿祖先链上溯至**最近可滚动祖先**（覆写并返回 true 者即可滚动），`Over` 态给落点、`Leave` / `Drop` 给 `nullopt`；本契约不新增滚动实现，只补「拖入时谁驱动滚动」。滚边态与收位滑动态是**两个互不抢占的独立状态**：宿主帧计时里先推进滚边、再推进滑动，且**没有滑动在途时不得进入滑动块**（`Scroll` 与 `LazyList` 两宿主同形）——未激活的 `ScrollGlide::tick` 返回的是上一目标，若滚边在途时仍走那条块，刚由滚边推进的偏移会被拽回那个旧值（从未滑过即为 0，表现为「拖文件到列表边缘，列表反而跳回开头」）。帧计时的去留按「两者都空闲」判，写段只归激活的那条驱动。**Overlay 滚动条保持窗口是第三条驱动**：滚轮 / 程序化滚动后容器进入 1 秒保持窗口、`needs_gesture_tick_` 持续置位直到到期摘除；三者（收位滑动 / 拖入滚边 / Overlay 保持窗口）都空闲才摘帧计时——`LazyRow` 此前无帧计时入口、本次补齐以承载这条驱动。
- **无障碍替代路径**：可接收拖放的控件（`accepts_system_drag()` 为 true）须同时提供 `system_drag_alternative_path()`（人类可读描述，如「上下文菜单的『移动到』项」）；缺省为空 = 该控件只有拖拽一条路，无障碍树构建时把节点标记为「仅拖拽可达」（`AccessibilityNode::is_drag_only_reachable()` = `drag_reachable && 替代路径为空`），桥与工具链据此告警。粘贴、文件对话框等非拖拽入口在 UI 上须可达；放置反馈不得只靠光标形态表达（颜色 / 高亮 / 文案同时给）。
- **平台后端映射（四后端事件翻译）**：后端只做五件事——坐标、formats、proposed、allowed、载荷，其余全在本节已冻结的契约里。平台无关的那一层是**零平台头折算层** `src/aurora/window/detail/system_drag_translate.h`（可无头单测），平台桥只把 OS 原生值搬进 `DragInFrame`、再把写定的 `allowed` 搬回 OS 光标反馈：

  | 后端 | Enter | Over | Leave | Drop | 光标反馈回写 | 状态 |
  |:---|:---|:---|:---|:---|:---|:---|
  | Win32 OLE | `IDropTarget::DragEnter` | `DragOver` | `DragLeave` | `Drop` | `DragOver` / `DragEnter` 的 `pdwEffect`（`DROPEFFECT_*`） | **拖入 / 拖出均已接线**（拖出走库自管拖拽线程，见下） |
  | X11 Xdnd | `XdndEnter`（类型经折算层换 MIME，空则不建会话） | `XdndPosition` | `XdndLeave` | `XdndDrop` | `XdndStatus`（接受位 + 动作 + 空矩形） | **拖入 / 拖出均已接线**（二者共用 `x11_drag.h` 的同一桥实例，见下） |
  | Wayland | `data_offer` + `offer`（线上名清单）先行，`enter` 建会话 | `motion` | `leave` | `drop`（之后 `receive` 经管道取数、`finish` 收口） | `wl_data_offer.accept(serial, mime)` + `set_actions(dest_actions, preferred)` | **拖入 / 拖出均已接线**（二者共用 `wayland_drag.h` 的同一桥实例，见下） |
  | macOS | `draggingEntered` | `draggingUpdated` | `draggingExited` | `performDragOperation`（取数**同步**完成：AppKit 读取 API 自身阻塞到数据就绪） | `draggingEntered` / `draggingUpdated` 返回的 `NSDragOperation`（**accept 闸门是 `prepareForDragOperation` 的返回值**，闸门为 NO 时 AppKit 不调 perform） | **拖入 / 拖出均已接线**（二者共用 `macos_drag.h` 的同一桥实例，见下；桥在 `create_window` 末尾装到真实 `NSWindow` 的内容视图上） |

  - **坐标**：OS 会话坐标 → 客户区像素 → **整幅表面逻辑坐标**（§2.3）；除数取宿主的 `scale`（宿主内 DPI 的唯一真值源），折算层不另读 DPI。
  - **formats**：OS 格式 → MIME 清单，取值一律出自 `app/mime_types.h`（单一真源），未登记格式丢弃；顺序即源侧优先级，折算不得重排。
  - **proposed**：拖出侧取 `DragOffer::default_action`；**拖入侧源是外部进程、没有 `DragOffer`**，故取 OS 报告的源侧建议动作（Win32 `pdwEffect` / X11 `XdndEnter` 的 action 位 / Wayland `wl_data_device` 的 `action` 事件 / macOS `draggingSourceOperationMask`），OS 未报告时按 `Copy` 兜底。
  - **allowed**：命中目标的 `query_system_drag_accept` 与 `proposed` 求交后写定，宿主按上表逐后端回写——这是「询问 → 反馈」闭环的唯一出口。
  - **载荷**：小载荷走同步（`DragPayload::from_bytes`），大载荷 / 远程载荷走 `read_async` + `pump_reads()`（阈值 `AURORA_DRAG_SYNC_PAYLOAD_LIMIT` 是四后端共用的单一真源）。
  - **拖出侧终态折算（逐平台来源）**：拖出会话跑在平台自管的执行体上（Win32 为库自管拖拽线程），终态经 `complete_drag_out_session` 登记、帧循环投递。取消与结局的判定按平台各有唯一来源，折算后统一落 §5.2 已冻结的四结局：

    | 后端 | 发起入口 | 取消检测 | 成功依据 | 失败依据 |
    |:---|:---|:---|:---|:---|
    | Win32 OLE | `DoDragDrop`（库自管拖拽线程，自持 `OleInitialize`） | `IDropSource::QueryContinueDrag` 返回 `DRAGDROP_S_CANCEL`（Esc / 程序化取消标志 / 右键） | `DRAGDROP_S_DROP` + 效果位非零 | 异常 HRESULT、线程侧 `OleInitialize` 失败、要约提供失败或介质构造失败 |
    | X11 Xdnd | `XSetSelectionOwner(XdndSelection)` + 指针 grab（全程在 UI 线程帧循环内） | 拖出会话中按 Esc（`on_key_press` 判取消） | 目标回 `XdndStatus` 受理 + 收到 `XdndFinished` 受理位 | grab 失败 / 取不到属主 / 要约 `provide` 失败 / 释放时无目标（按 `Cancelled`）或目标未受理（按 `Rejected`） |
    | Wayland `wl_data_device` | `wl_data_device.start_drag(source, origin, null, serial)`（serial 取本次按下序，宿主指针按下路径经 `note_press_serial` 刷新；全程在 UI 线程帧循环内） | `system_drag::cancel()` 程序化取消（Esc 语义与之共用同一条路径） | `dnd_drop_performed` + `dnd_finished`，动作取 `action` 事件报值（未报则要约缺省动作） | 源侧收到 `cancelled` 且已 `dnd_drop_performed`（目标未回 `finish` = 拒绝）；要约 `provide` 失败或管道写失败（按 `Failed`） |
    | macOS AppKit | `beginDraggingSessionWithItems:event:source:`（event 取宿主指针按下路径经 `note_press_event` 暂存的 `NSEvent`；全程在 UI 线程帧循环内） | `system_drag::cancel()` 就地登记（AppKit 无程序化中止 API，会话自然结束时不再改写终态） | `draggingSession:endedAtPoint:operation:` 的 operation 非零，动作按 `NSDragOperation` 折算 | operation 为 none 即 `Cancelled`；要约 `provide` 失败或粘贴板条目给不出数据（按 `Failed`）；无窗口 / 无按下事件时**不发起**（`begin` 如实失败，不谎报会话已建立） |

    X11 侧按同一体例：源侧会话期间指针下的目标由 `XQueryPointer` + `XQueryTree` 上溯得到（带缓存）；落放时先发 `XdndDrop`，目标回 `XdndStatus` 未受理即 `Rejected`，受理则等 `XdndFinished` 落 `Succeeded` + 商定动作；`provide` 抛错或超时按 `system-drag-read-failed` 兑现后落 `Failed`。

    Win32 侧退出码 → 终态折算（SDK 宏 → 本地枚举的唯一映射点，`exit_of_drag_out` + `result_from_win32_drag_out`，零平台头层可无头单测）：`DROPPED` + 效果位非零 → `Succeeded` + 动作（`action_from_win32_drop_effect` 按 Copy → Move → Link 取一）；`DROPPED` + `DROPEFFECT_NONE` → `Rejected` + `None`；`CANCELED` / `USEDEFAULTCURSORS` → `Cancelled` + `None`；异常 HRESULT → `Failed` + `None`。

    Wayland 侧按同一体例：源侧会话期**不探「指针下的目标」**——Wayland 没有客户端可用的指针 / 窗口栈查询 API（这正是 Wayland 探针要把合成器搬进进程的原因），落点由合成器按指针下的表面决定，客户端只从 `enter` / `motion` / `drop` 得知本表面是否是落点；`drop` 到达后目标侧经 `receive` 向源侧索取数据（源侧 `send` 到达时桥把 `provide` 的字节写回管道）。v3 下 `dnd_finished` 落 `Succeeded` + 商定动作；`cancelled` 一词一义 = 用户取消，但**落放已发生却没等来 `dnd_finished` 时按 `Rejected` 折算**（目标没有 `finish` 即拒绝，不是取消）；v1/v2 下该事件一词二义（取消 / 会话结束），按「是否应答过 send」分叉——应答过按成功、未应答按拒绝。

    macOS 侧按同一体例：源侧会话期**不探「指针下的目标」**——AppKit 的会话由窗口服务器派发，客户端只从五个 `NSDraggingDestination` 方法得知本视图是否是落点，也无从问出「指针下是哪个窗口」；终态只有一个来源：`draggingSession:endedAtPoint:operation:`（operation 为 none ⇒ `Cancelled` + `None`，非零 ⇒ `Succeeded` + 按 `NSDragOperation` 折算的动作；Move 的确认与回滚仍在事件层 `deliver_session_end` 内完成，桥只登记终态）。AppKit 没有公开的程序化中止 API，`system_drag::cancel()` 的取消意图由事件层**就地登记**（首登记者赢），会话自然结束时 `on_session_ended` 的补登撞上已排定终态即自然作废——不强收仍在用的会话对象。
  - **自拖放取数**：同进程跨窗口拖放（本库拖出源即本进程落点）时，拖入侧经在途要约直取（UI 线程直接调 `DragOffer::provide`，不经数据对象）。Win32 上同进程**跨单元**形态下数据对象指针被 COM 编组为代理，经数据对象取数会让 UI 线程与拖拽线程互等到墙钟超时；同单元到达的 `GetData` 由数据对象按同单元分支直答。X11 上同进程形态不需要特殊分支：`XdndSelection` 的属主就是本进程，`SelectionRequest` 到达后桥在同一条事件泵里直接调 `DragOffer::provide` 应答，不经任何跨线程编组——故「自拖放」与「跨进程拖入」在 X11 侧走的是同一条 selection round-trip。Wayland 上同进程形态同样不需要特殊分支：`receive` 给的管道由内核承载，源侧 `send` 写入的字节经管道直达目标侧（哪怕两端在同一进程），不经任何跨线程编组——故「自拖放」与「跨进程拖入」在 Wayland 侧走的是同一条管道往返。 macOS 上同进程形态同样不需要特殊分支：`performDragOperation` 里的读取是同步的（AppKit 读取 API 自阻塞到数据就绪），桥在同一条派发栈里直接调 `DragOffer::provide` 应答，不经任何跨线程编组——故「自拖放」与「跨进程拖入」在 macOS 侧走的是同一次同步读取。
  - **能力位与方向**：`system_drag_in` / `system_drag_out` **按方向独立翻位**（不是成对翻位），当前 `Win32`、`D3D11`、`X11`、`Wayland` 与 `MacOS` 两个方向均为 true、其余方向与其余 `SurfaceKind` 为 false（方向级期望表由 `utest_drag_payload` 锚定）；`Glfw` 与 `Headless` 恒 false。

---

## 6 动画

### 6.1 核心类型

| 类型 | 说明 | 头文件 |
|:---|:---|:---|
| `AnimationController` | 驱动一条归一化进度（0→1）。`forward(from = -1)` 正向、`reverse()` 反向、`reset(t = 0)` 复位、`stop()` 静止、`value()` 取进度、`set_progress(t)` 外部定位（不改状态语义，见 §6.2）、`repeat(count = -1, alternate = false)` 进入循环模式（只登记模式、不起播）、`mode()` / `is_repeating()` 读端点行为。时长在构造 `AnimationController(duration_seconds, value)` 时确定，**无 `set_duration`** | `animator.h` |
| `AnimationStatus` | 动画状态枚举 `Dismissed`（进度 0）/ `Forward`（正向播放中）/ `Reverse`（反向播放中）/ `Completed`（进度 1）。`AnimationController::status()` 与 `AnimatedValue::status()` 均提供状态查询；其中 `is_completed()` 两者都有，而 `is_dismissed()` / `is_animating()` 仅属 `AnimationController`（`AnimatedValue` 只暴露 `status()` 与 `is_completed()`） | `animator.h` |
| `PlaybackMode` | 端点行为枚举 `Once`（到端点即钳制并置对应终态，缺省）/ `Repeat`（到端点按 `repeat` 的次数与方向规则续播）。与 `AnimationStatus` 是两个正交轴：前者说「到端点怎么办」，后者说「现在往哪走 / 停在哪」 | `animator.h` |
| `Tween<T>` | 补间函数。`Tween<T>(a, b, curve)`，`value(t)` 按曲线在 a→b 间插值；支持 `int` / `float` / `Size` / `Point` / `Color` 等 | `timeline.h` |
| `Keyframes<T>` | 关键帧序列。`Keyframes<T>(stops)`，每帧 `Stop{time, value, curve}`；**第 *i* 个 `Stop` 的 `curve` 整形它向后的那一段**（`[stop_i, stop_{i+1}]`），缺省线性 ⇒ 既有 `Stop{time, value}` 写法逐位不变。末个 `Stop` 的曲线不参与求值。`value(t)` 按段插值，零宽段取该段起点值 | `timeline.h` |
| `Curve` / `Curves` | 缓动曲线。`Curves::linear()` / `ease_in()` / `ease_out()` / `ease_in_out()` / `ease_in_out_cubic()` 等（无 `steps` 工厂） | `easing.h` |
| `SpringDescription` | 弹簧物理参数（`stiffness` / `damping` / `mass`），配合 `SpringSimulation` 用于物理感动画 | `spring.h` |
| `Animator` | 帧循环驱动器：`drive` / `bind` 登记控制器，`tick(dt)` 每帧推进并按绑定写回 `State`，`add_binding(fn)` 追加无归属帧回调，`add_frame_binding(fn, owner)` 追加**带帧步长且按控制器归属可注销**的帧回调，`remove(c)` 注销控制器及其绑定，`has_active()` 供帧调度决策，`set_time_scale` / `time_scale()` 是应用内全局时间缩放入口（见 §6.2） | `animator.h` |
| `AnimatedValue<T>` | 「`State<T>` + `Tween` + 控制器」三合一句柄 | `animator.h` |
| `SpringAnimation` | 弹簧到 `State<double>` 的即插**驱动**封装：自持模拟时间轴、逐帧写目标、`is_settled` 后定格并停帧。`animate_to(target, spring, initial_velocity = 0.0, tolerance = 0.01)` 起播、`tick(raw_dt)` 自驱、`attach(Animator&)` 接入帧循环、`on_settled(cb)`、`set_range(lo, hi)`、`is_running()` / `target()` / `clock()`。`SpringSimulation` 仍是纯求解器，本类型只补驱动层 | `spring.h` |
| `TweenAnimation<T>` | 自包含动画值：拥有自己的 `State<T>`，可独立推进。`animate_to(target, duration_s[, curve])` 起步、`tick(dt)` 每帧推进、`get()` 取当前值、`is_animating()`、`as_signal()` 交出内部 `State<T>` 供响应式绑定 | `animator.h` |
| `TimelineInterval` | 归一化子区间 [begin, end]（对应 Flutter `Interval`）；`contains(t)` 判归属，`local(t)` 把总进度映射为区间局部进度（区间外夹取端点：t ≤ begin → 0，t ≥ end → 1） | `timeline.h` |
| `TimelineSpec` / `TimelineResolved` | 时间轴构建器与求值结果（纯值）：`sequence()` / `parallel()` / `staggered(item, gap, count)` 组合子方法链声明子段，`add(时长秒)` / `add(子组)` 追加；`build()` 展开为槽位区间表 + 总时长。见 §6.6 | `timeline.h` |
| `TimelinePlayer` | 时间轴播放器：单主控制器驱动全部轨道（槽位 + `Tween<T>` + 目标 `State<T>`）；`forward` / `reverse` / `stop` 中断续播，`track<T>` 类型安全绑轨，`attach(Animator)` 接入帧循环。见 §6.6 | `animator.h` |

`timeline.h` 实际只提供 `lerp` 重载族（算术 / `Point` / `Size` / `Color` / `EdgeInsets` / `Rect`）、`Tween<T>`、`Keyframes<T>` 与时间轴编排（`TimelineSpec` / `TimelineResolved`，见 §6.6）。多段编排优先用 `TimelineSpec` + `TimelinePlayer`；单条多关键帧曲线仍可用 `Keyframes<T>` 的 `Stop{time, value, curve}` 序列表达（每段曲线取该段起点 `Stop`，见上表），或经 `Animator::add_binding` 追加帧回调按 `AnimationController::status()` / `value()` 分段驱动。`spring.h` 提供 `SpringDescription` / `SpringSimulation`（纯求解器）与 `SpringAnimation`（驱动封装），动画域公共头共四个：`animator.h` / `timeline.h` / `easing.h` / `spring.h`。

### 6.2 Animator 与生命周期

`Animator::bind(controller, tween, state)` 把控制器的进度写入目标 `State<T>`；每帧 `tick(dt)` 推进并触发刷新；`add_binding(fn)` 追加任意帧回调（在控制器推进后、清除脏标记前执行）。

**`drive()` / `bind()` 登记的是非拥有裸指针**，`Animator` 不延长控制器与目标 `State` 的生命周期。因此：

> 凡「控制器是某控件的成员、却注册进 `Application` 全局 `Animator`」的场景（典型如 `NavigatorHost`），**必须**在析构函数中调用 `remove(const AnimationController&)` 注销该控制器及其全部绑定，否则控件析构后下一帧 `tick` 就会写入已释放内存（use-after-free）。对未登记过的控制器调用是无操作，可重复调用。

**帧回调的两种形态**：`add_binding(fn)` 收 `void()`，不归属任何控制器，故 `remove(c)` **摘不掉**它（用于与树同寿命的观察者）；`add_frame_binding(fn, owner)` 收 `void(double dt)` 并绑定一个归属控制器，`remove(owner)` 会连同该绑定一并摘除。带 `dt` 是给「自持时间轴的驱动件」用的（`SpringAnimation::attach` 即走这条），回调收到的 `dt` **已由 `Animator` 折算**，绑定体内不得再过一次漏斗。

**端点行为与进度定位**：`repeat(count, alternate)` 只登记 `PlaybackMode::Repeat`，起播仍需 `forward()` / `reverse()`；它与方向正交（先 `forward` 再 `repeat` 不覆盖方向、先 `repeat` 再 `forward` 不清模式），`reset()` / `stop()` 把模式清回 `Once`。`count <= 0`（含缺省 `-1` 与 `0`）是无限循环，`0` 不表示「播 0 次」；`count > 0` 每次到达端点递减，归零后在最后到达的端点置终态。有限计数耗尽才产生 `Completed`，所以 `on_completed` 这类一次性回调在循环全程不触发、只在置终态那一帧触发一次。`alternate = false` 为同向重启（到 1 回 0 续跑），为真则每次到达端点翻转方向。无限循环在途期间 `Animator::has_active()` 恒真——应用不再进入空闲深睡，这是能力本身的代价，退出方式是 `stop()` / `reset()`。

`set_progress(t)` 供手势跟手在帧边界前外部定位：越界夹入 `[0,1]`，**不改写 `status_`、不清 `PlaybackMode`**（播放中调用 = 重定位后续跑，静止态调用 = 只定位且不使 `has_active()` 变真），因此「拖拽跟手 → 松手由 `forward` / `reverse` 接管收尾」无需借道 `reset` 的状态副作用。写回经**外部脏位**送达：`dirty()` 取「推进脏 ∨ 外部脏」，`tick()` 入口只清推进脏，外部脏活到 `Animator` 帧末统一 `clear_dirty()`，故同一帧的绑定阶段即可把新进度插值写回目标 `State`。时间缩放为 `0.0` 时 `set_progress` **仍然生效**（缩放冻结的是推进步长，不是定位语义）。

**应用内全局时间缩放**：`set_time_scale(scale)` 是调试 / 演示 / 降速入口，**非业务动画契约**（不改 `duration`、不改目标 `State` 终值、不改曲线，也不缩放事件、布局、输入与 `Scheduler` 定时任务）；`1.0` 正常、`2.0` 两倍速、`0.5` 慢放、`0.0` 冻结，负值与非有限值夹取为 `0.0`。与 Flutter `timeDilation` 互为倒数。

缩放只有一个入口：自由函数 `scaled_frame_dt(raw_seconds)`（`Animator::scale_frame_dt` 的当前实例侧薄封装），它把裸帧步长**只做乘法**折算成动画时间轴步长；`Animator::current()` 为空（无头 / golden 场景）时**恒等返回**，故既有确定性基线逐字节不变；倍率 `1.0` 时逐比特恒等。**不夹取**是就地取舍：入参既可能是调用方声明的步长（`Animator::tick(1.0)` 做「一步到位」是既有契约），也可能是控件自驱路径的墙钟差（既有 `Skeleton` 用例以 3 秒差推进相位），在此夹取会同时改掉两者语义。

同一条帧步长从取值到消费**至多经过漏斗一次**：`Animator::tick` 折算后推进控制器并把已折算的 `dt` 交给 `add_frame_binding` 回调；各控件自驱路径（`Scroll` / `LazyList` / `GridView` / `PullToRefresh` 的收位滑动、`ReorderableList` 落位弹簧（经 `SpringAnimation` 自驱）、`Skeleton` 的相位累加、`DragToDismiss` 经 `SpringAnimation` 的弹簧段）在**自己的 `tick_gestures` / `tick` 入口**取一次裸墙钟差并折算，下游求解器（`ScrollGlide::tick`、`SpringSimulation::value`）保持纯时序数学、不感知缩放。两层都乘会让倍率变成平方。

**明确不缩放的例外**：近边缘自动滚边（`DragAutoScroll::advance` / `ReorderableList::tick_auto_scroll`）是速度型手感而非一段有始有终的时序；媒体播放钟（`VideoPlayer`）是内容时钟，缩放它等于改播放速度。`reduce_motion` **优先于**缩放——短路落端点的路径不乘倍率，否则「一步到位」的无障碍语义会变成「慢速播放」。

**冻结（`0.0`）不得产生常驻帧**，两条停手机制各自可证：`Animator` 侧登记控制器本帧不推进即不置脏、绑定不写回，`has_active()` 同时转假；控件自驱侧拿到 `0` 步长后不推进、不写回、不标脏、不请求帧，其逐控件在途标志（`needs_gesture_tick_`）**保留**——解冻不能指望控件自己醒（全局入口触达不到私有标志），故 `0 → >0` 置一位重挂请求，由 `Application::wait_once` 消费出「下一帧不深睡」，那一帧里各控件照常 `tick_gestures` 并自行续帧；无在途动画时那是一帧空转，代价与「解冻」这一动作同频。就地取舍：冻结期间若帧循环已深睡，控件侧墙钟锚点停在那一帧，解冻首帧的 `now - last` 含整段停摆时长、在途滑动会一次跳进相应进度；冻结帧照常刷新锚点，故只要帧循环还产出别的脏帧就看不出该折算。

**弹簧的生命周期告诫同样适用**：`SpringAnimation::attach(anim)` 内部 `drive` 一个自持的登记时钟并经 `add_frame_binding` 绑定，故控件把弹簧注册进 `Application` 全局 `Animator` 时，仍须在析构前 `remove(spring.clock())`（该时钟同时作注销键）。弹簧收敛定格后自己 `stop()` 该时钟，`has_active()` 随之转假——漏掉收敛判定会表现为「定格前多写几帧」或「永不停帧的空转」，所以收敛判定收在原语一处，调用方不再重复实现。

### 6.3 AnimatedValue

`AnimatedValue<T>` 把 `State<T>`、一条 `Tween` 与控制器收拢一处，**内部以 `shared_ptr` 持有驱动载荷（pimpl）**，因此句柄可按值返回、自由拷贝，且 `attach(animator)` 后即使原句柄离开作用域，帧循环仍安全持有驱动载荷（不悬垂）。

接口：`forward(from)`、`tick(dt)`（自驱动一帧）、`progress()`、`current()`（目标 `State` 当前值）、`is_completed()`、`on_completed(cb)`（到达终点的一次性回调）、`attach(Animator&)`（接入帧循环）、`controller()`（交出内部控制器）。

`AnimatedValue<T>` **不转发** `repeat` / `set_progress`——播放模式与外部定位是控制器轴上的能力，句柄只再暴露它已有的三合一面；需要循环或跟手定位时经 `controller()` 设置（`handle.controller().repeat(...)` / `handle.controller().set_progress(t)`）。句柄不自持时间缩放：`tick(dt)` 内部经 `scaled_frame_dt` 折算（受当前 `Animator` 的倍率约束），`attach` 路径收到的 `dt` 已由 `Animator` 折算、不再二次缩放。

### 6.4 统一入口 animate

自由函数 `animate(target, tween, duration_s[, animator])` 返回**已起步**（`forward(0)`）的 `AnimatedValue<T>` 句柄，两个重载：

1. 不接 `Animator`——调用方自行每帧 `handle.tick(dt)`；
2. 额外传入 `Animator&`——自动 `attach` 接入其帧循环。

既有 `AnimationController` / `AnimatedValue` 的直接构造方式保留。

```cpp
au::State<float> opacity{0.0F};

// 形态一：统一入口 + 自动接入帧循环
au::Animator anim;
auto handle = au::animate(opacity, au::Tween<float>(0.0F, 1.0F, au::Curves::ease_in_out()), 0.3, anim);
handle.on_completed([](){ /* 动画结束 */ });
// 每帧：anim.tick(dt);  →  opacity 从 0 渐变到 1，组件自动重绘

// 形态二：无 Animator 时手动自驱动
auto h2 = au::animate(opacity, au::Tween<float>(1.0F, 0.0F, au::Curves::linear()), 0.3);
// 每帧：h2.tick(dt);
```

其余自驱动形态同一条漏斗：`TweenAnimation<T>::tick(dt)`、`TimelinePlayer::tick(dt)`、`AnimatedValue<T>::tick(dt)`、`SpringAnimation::tick(dt)` 都在入口调 `scaled_frame_dt`，故应用内缩放与冻结对「不接 `Animator` 的手动推进」同样生效（`Animator::current()` 为空时恒等，单测手喂 `dt` 不受影响）。弹簧没有 `animate(...)` 式的自由函数入口，其即插形态就是 `SpringAnimation` 本身（见 §6.1 与 §6.7）。

### 6.5 设计约束

动画只改变 `State<T>`（视觉属性如 opacity / transform），**不改变布局盒模型**；布局快照在动画前后一致（与 [`03-layout-render.md`](03-layout-render.md#102-specqualitylayoutalgebra001-布局系统的代数一致性) §10.2 规则 7 同源）。

**自驱动动画**：在 `on_paint` 末尾 `mark_needs_paint()` 自调度下一帧、并用 `std::chrono::steady_clock` 算 `dt` 手动缓动的控件，必须覆写 `can_cache_display_list()` 返回 `false`（[`04-widget.md`](04-widget.md#24-脏标记与缓存) §2.4）。

**缩放边界**：`Animator::set_time_scale` 只作用于**动画时间轴**——不缩放事件、布局、输入与 `Scheduler` 定时任务，也不改 `duration`、曲线与目标 `State` 终值。它是调试 / 演示 / 降速入口，**不进入业务动画契约**（业务侧要快慢就调 `duration` 或换曲线）。取值域与例外清单见 §6.2。

**无障碍优先**：`reduce_motion` 优先于缩放与循环——短路路径单帧落本次目标端点、置终态，不产生中间帧，也不因 `repeat` 而往复；倍率不参与该短路的换算。

### 6.6 Timeline 编排（TimelineSpec / TimelinePlayer）

声明式时间轴编排原语：构建器自动计算各子段归一化区间，消除 Flutter staggered 模式「手算 `Interval` 端点」的痛点。

**区间树（纯值层，`timeline.h`）**——三种组合子覆盖编排形态，可嵌套（子组随父组规则展开）：

- `sequence()`：子段首尾相接（游标推进）；
- `parallel()`：子段同起点，组长 = max(子时长)，组尾允许间隙（同 Flutter `Interval` 语义）；
- `staggered(item_duration, gap, count)`：交错糖，第 i 叶子区间 `[i×(item+gap), i×(item+gap)+item]`。

区间计算在 `build()` 一次完成：叶子段按深度优先序获得槽位 0..n-1（与 `add` 调用序一致）；叶子时长非正值夹取 1e-6。`TimelineResolved` 保存槽位区间表 + 总时长（拷贝廉价），`interval(slot)` 越界防御返回全区间。

**播放器（`animator.h`）**——单主 `AnimationController`（时长 = spec 总时长）驱动全部轨道，每轨道 = (槽位区间, `Tween<T>`, 目标 `State<T>`)：

```cpp
au::State<double> slide{0.0}, fade{0.0};
auto tl = au::TimelineSpec::sequence()
              .add(0.3)                                    // 槽位 0
              .add(au::TimelineSpec::staggered(0.2, 0.05, 3))  // 槽位 1..3
              .build();
au::TimelinePlayer player{tl};
player.track<double>(0, au::Tween<double>{0.0, 1.0}, slide);
player.track<double>(1, au::Tween<double>{0.0, 1.0, au::Curves::ease_out()}, fade);
player.forward();
player.attach(app.animator());
```

关键语义：

- **反向镜像**：`reverse()` 沿同一归一化进度倒放（主进度标量倒退），区间映射天然对称——交错序列严格逆序呈现，零额外实现；
- **中断续播**：`stop()` / `reverse()` / `forward(-1)` 都不动主进度，任何方向切换从当前进度续（跟手接管的基础，见 §6.7）；
- **区间外保值**：未开始的子段保持 Tween begin 值、已完成的保持 end 值；起播瞬间（`forward(0)`）统一把全部轨道初始化到 begin 值，消除「未播轨道保持旧值」的不确定；
- **reduce_motion**：主控制器短路直接落端点 → 全轨道一步到位，继承 `AnimationController` 的无障碍语义，编排层零特判；
- **生命周期**：沿用 `AnimatedValue` 模式——载荷 `shared_ptr` 自持，`attach` 后句柄可离开作用域不悬垂；轨道目标 `State<T>` 为非拥有引用，必须比播放器存活更久；
- **类型擦除边界**：轨道存储在播放器内部以 `shared_ptr<void>` + apply 函数擦除；公共 API（`track<T>`）全程类型安全，擦除不经接口泄漏；
- **写序**：同帧多轨道按绑定序写入，无相互依赖的 State 间无顺序假设。
- **分段曲线的两条路径**：跨槽位的「每段不同缓动」用 `TimelinePlayer`——每轨道一条 `Tween<T>`、各自带 `curve`，槽位区间天然就是分段边界；单条动画内的多段缓动（同值同时间轴、逐停靠点换曲线）用 `Keyframes<T>` 的 `Stop{time, value, curve}`，段取**该段起点** `Stop` 的曲线（见 §6.1）。两者不互相代偿：`TimelinePlayer` 不为单轨道开分段接口，`Keyframes<T>` 不感知槽位与总时长。

### 6.7 手势驱动动画（DragToDismiss / Dismissible）

单指拖动跟手 + 松手 spring 裁决的 drag-to-dismiss 语义（pointer-agnostic，鼠标 / 触摸统一走 `pointer_id` 抽象流）。

**`DragToDismiss`（`event/gesture.h`）**：拖动消除驱动器，内部持有 `DragRecognizer` 与一个 **`SpringAnimation`**（写回目标即它的进度 `State<double>`，值域经 `set_range(0, 1)` 夹取）。弹簧段复用公共封装，本类不再自持「累积模拟时间 + `is_settled` 定格 + 写 `State`」的私有实现——收敛与 `reduce_motion` 短路都只有原语一处；对外的帧入口也只有 `tick(raw_dt)` 一个（`Dismissible` 传裸墙钟差，折算发生在 `SpringAnimation::tick` 内，本类不预缩放）。

- **跟手 = 直接操作而非动画**：drag 期间 `progress` 逐事件写为「主轴位移 / `travel`（消除行程，逻辑 dp）」，1:1 映射；`reduce_motion` 不干预跟手（无障碍语义：直接操作保持 1:1 响应）。负方向夹取 0，超行程夹取 1。
- **松手裁决**：`on_release()` 按 `progress ≥ threshold`（默认 0.5）判落点——≥ 阈值 spring 到 1，收敛后触发 `on_dismissed`；否则 spring 回 0（静默，不触发回调）。拖动速度（最近事件位移 / 固定 60Hz 采样假设，主轴分量）作 spring 初速度：方向与裁决一致保留、相反丢弃。
- **reduce_motion**：spring 阶段单帧直接落端点（与 `AnimationController::tick` 的短路语义同源）。
- **帧推进**：spring 阶段由使用方每帧 `tick(dt)` 推进（`attach` 之外的独立路径）；跟手阶段 `tick` 为 no-op。

**`Dismissible`（`widget/dismissible.h`）**：拖动消除任意子树的容器控件（对标 Flutter `Dismissible`），内部持有 `DragToDismiss`。

- 位移映射：`offset = progress × travel`（首次布局后按主轴向尺寸校准行程）；透明度联动 `1 − 0.5 × progress`（飞出途中渐隐）。位移与渐隐在 `paint` 期平移实现，**不动布局盒**（§6.5 约束）。
- 事件消费：拖动 / spring 进行中消费指针事件（父级不响应点击）；spring 阶段经控件 `tick_gestures` 帧驱动（需挂入 `Application` 的 gesture tick）。
- 摘除策略：spring 飞出完成后**默认从最近 `Container` 祖先摘除自身**（触发重排）；`on_dismissed(cb)` 注册自定义回调后覆盖默认摘除（如列表数据删除后由数据层重建子树）。
- 序列化：手势进度与回调为运行时态，工厂注册仅收录自描述元数据（`Rebuildable: no`）。

**与 TimelinePlayer 的配合**（编排侧接管）：drag 中 `player.stop()`；松手回位走 `player.reverse()` 从中断处续播——即 §6.6 中断续播语义的消费示例。`DragToDismiss` 自带 spring，不依赖 Timeline。

---

## 7 导航

### 7.1 Route

`Route`（`navigation/route.h`）是一条路由。构造 `Route(Node root, std::string name = "", RouteTransition transition = {})`；`root()` 返回该页 UI 子树，`name()` 返回路由名。

`RouteTransition` 是转场描述值：`animated`（是否用转场动画）/ `kind`（`TransitionKind`）/ `curve`（缺省 `Curves::linear()`）/ `duration_seconds`（缺省 `0.3`）。

**转场配置逐条生效**：`NavigatorHost` 每切换一次都按该次的 `RouteTransition` 重建控制器与补间（先 `Animator::remove` 再 `bind`，控制器地址恒不变故旧绑定必被摘净），`curve` / `duration_seconds` / `kind` 三项都按声明值生效，不存在「所有路由共用首条曲线与时长」。

- `push` / `push_replacement`：取**被推入**那条路由的配置。
- `pop` / `pop_to_root`：取**正在离场**那条路由（即栈顶）的配置。声明了 `animated` 就按其形态 / 曲线 / 时长合成；未声明则退回缺省 `Fade` + `Curves::ease_in_out()` + 0.3 秒——缺省只是缺省，不代表配置被忽略。
- 方向随导航动作翻转：`TransitionLayer` 构造带方向位（缺省正向），`push` / `push_replacement` 走正向——旧页左出、新页右入；`pop` / `pop_to_root` 置反向——旧页右出、新页左入。方向由动作决定而非路由声明，`RouteTransition` 不增字段；淡入淡出不读该位，像素与改动前逐位相同。
- `TransitionKind` 五态：`Fade`（交叉淡变，无方向）、`Slide`（整幅平移：旧页左出、新页右入）、`Cupertino`（视差推入：新页整幅右入，旧页只左移三成并随进度压暗；返回时反向、离场页在上并逐帧提起压暗）、`Zoom`（缩放穿越：旧页 1 → 1.12 放大淡出，新页 0.88 → 1 放大淡入）、`ContainersTransform`（容器变换：旧页 1 → 0.92 缩回淡出，新页 0.92 → 1 放大淡入并自下抬升 2% 层高）。`Cupertino` 的两页在转场中段存在重叠区，故其层序按方向翻转——压入时新页在上，返回时离场页在上；其余四种恒为新页在上。`Slide` / `Cupertino` 读方向位，`Fade` / `Zoom` / `ContainersTransform` 不读。`RouteTransition` 的字段与缺省值不因本批改变。
- **缩放类走离屏合成**：`Painter` 没有「按矩形缩放绘制子树」的原语，故 `Zoom` / `ContainersTransform` 把每页先渲进一张与层同尺寸的离屏缓冲，再按「绕几何中心缩放 + 竖直偏移」的仿射矩阵 `composite` 回层（与 `Modifier` 的 Transform 同一手法）。代价是转场期间每帧两张全幅缓冲；收益是把「缩放」从「只能整幅平移」里解放出来，且**端点精确**——进度 0 与 1 处倍率恰为 1、偏移恰为 0，矩阵退化为平移，合成结果与直接绘制逐像素一致（`utest_navigator_host` 的收敛用例按端点像素钉死）。`Fade` / `Slide` / `Cupertino` 仍是直接绘制，路径与引入缩放前逐位不变。

**声明式入口**：`PageRouteBuilder(Node root, std::string name = "")` 把「页面 + 转场」一次写成，链式 `set_animated(bool = true)` / `set_kind(TransitionKind)` / `set_curve(Curve)` / `set_duration(double)`，`transition()` 读回配置、`build()` 交出 `Route`。未调用 `set_animated` 时与 `RouteTransition{}` 的缺省一致（不动画、Fade、线性、0.3 秒）。

```cpp
au::nav.push(au::PageRouteBuilder{detail_page(), "detail"}
                 .set_animated()
                 .set_kind(au::TransitionKind::Slide)
                 .set_curve(au::Curves::ease_out())
                 .set_duration(0.4)
                 .build());
```

交互式转场（手势跟手 + 松手裁决）已在导航层接线，契约见 §7.5。动画层只提供两块原语：`AnimationController::set_progress` 的外部定位（定位不改状态语义）与 `stop` / `reverse` / `forward(-1)` 的中断续播；**进度由谁驱动、何时交还控制权**属导航层语义，动画层不做第二个真值源。

### 7.2 Navigator

`Navigator`（`navigation/navigator.h`）是页面栈控制器。构造 `Navigator(Route)` 指定初始路由。

| 方法 | 说明 |
|:---|:---|
| `push(Route)` | 入栈 |
| `pop()` | 出栈；仅剩根路由时拒绝并返回 `false` |
| `push_replacement(Route)` | 替换当前页（原地换栈顶，深度不变） |
| `pop_to_root()` | 回到根页 |
| `current()` | 当前路由引用（const / 非 const 重载） |
| `current_root()` | 当前页子树（无路由返回空 `Node`） |
| `depth()` | 当前栈深 |
| `can_pop()` | 是否可出栈（等价「栈深 > 1」） |
| `stack()` | 整个路由栈的只读视图（`const std::vector<Route>&`） |
| `path()` | 导出当前路由栈名序列（deep linking 用） |
| `max_depth()` / `set_max_depth(d)` | 读 / 写最大栈深上限（默认 `AURORA_DEFAULT_MAX_NAV_DEPTH`） |
| `set_on_route_changed(cb)` | 路由变化回调 |
| `open_uri(uri, build)` | 深层链接：按 `/` 切分名称序列（丢弃空段）后委托 `restore(names, build)` 重建路由栈 |
| `restore(names, build)` | 按名称序列重建整栈 |
| `open_uri(uri, registry)` | 经 `RouteRegistry` 查表构建（表中缺失的名称段被跳过） |

`RouteRegistry` 是轻量注册表：`std::map<std::string, std::function<Route(const std::string&)>>`。

**栈深上限守卫**：默认上限 `AURORA_DEFAULT_MAX_NAV_DEPTH = 32`（`navigator.h`，`inline constexpr std::size_t`），可经 `set_max_depth` 调整；`push` / `restore` 超过上限时经 `Diagnostics` 降级拒绝，避免无限深栈导致栈溢出 / 渲染雪崩。

**深层链接无 query 参数语义**：不引入 route-args 机制，名称段即全部信息。

### 7.3 Router

`Router`（`navigation/router.h`）是路由注册辅助类，支持三种等价建表写法：

| 方法 | 说明 |
|:---|:---|
| `register_route(name, builder)` | 登记命名路由：`name` → 构建 `Route` 的工厂（`RouteBuilder`）；同名覆盖 |
| `with(name, builder) const` | 便捷工厂：返回**新表** = 本表 + 这一条（本表不变，对标 `Environment::with`），供链式建表 |
| `with({{name, builder}, ...}) const` | 便捷工厂：一次并入一批 `Entry`（`{name, builder}`），表形态写法 |
| `has(name)` | 是否已登记该名称 |
| `build(name)` | 按名称构建 `Route`；未登记返回 `nullopt` |
| `build_root(name)` | 便捷：构建并取根节点 `Node`；未登记返回空 `Node` |

`with` 每次调用复制整张表（`unordered_map` 浅拷贝，成本与路由条数成正比），适合「建一次、到处读」的 `const` 路由表；高频增量登记仍用 `register_route`。

### 7.4 Hero 共享元素转场

`Hero`（`navigation/hero.h`）构造 `Hero(std::string tag, Node child)`。

同 `tag` 的源 / 目标 `Hero` 在 `Navigator` 转场期间被 `NavigatorHost` 配对，于 `TransitionLayer` 覆盖层上按转场进度 `lerp` 矩形 + 交叉淡变，形成「形变飞入」效果。

- **形状插值**（`radius` 属性，dp，缺省 0 = 直角）：两端半径随进度线性插值，覆盖层按插值半径 `push_clip_rounded` 裁剪——「方角卡片 ↔ 胶囊」这类形状差因此逐帧过渡，而不是到终点突然换形。半径只在表态（>0）时落序列化键，负值入口即夹为 0；两端都为 0 时不进裁剪路径（零开销，与引入形状插值前逐位一致）。矩形仍是唯一的几何来源：形状插值只改裁剪轮廓，不参与布局。

- **常态零开销**：仅当 `tag` 处于 morphing 时跳过自绘，由 `NavigatorHost` 经 `Provider<HeroRegistry>` 注入的注册表驱动。
- `NavigatorHost` 持有注册表并在转场期注入子树环境。
- **换页自带布局级标脏**：`NavigatorHost` 每次重建展示层（`push` / `pop` / `pop_to_root` / `push_replacement` / `open_uri`）都发一次含布局脏的重绘请求，非动画路径（未带 `RouteTransition` 的 `push`、`open_uri` 深链）同样自标脏；消费者无需再经 `set_on_route_changed` 手工请求重绘。
- **配对缺失**（仅旧页或仅新页有该 tag）时退化为普通淡入淡出。
- **方向**：压入时 `Slide` 为「旧页左出、新页右入」，弹出时翻转为「旧页右出、新页左入」（见 §7.1）；Hero 共享元素的矩形插值不随该方向翻转——它按进度在源 / 目标矩形之间插值，与页面滑动方向正交，跟着翻转反而会让共享元素与页面运动脱节。

```cpp
au::Navigator nav{ au::Route{ build_home(), "home" } };
nav.push(au::Route{ build_detail(id), "detail" });   // 跳转
nav.pop();                                           // 返回

// 深层链接：URI 字符串重建整栈（无 query 参数语义）
nav.open_uri("home/detail/42", [](const std::string& name) { return build_route(name); });

// 共享元素转场：两页各放同 tag 的 Hero，转场自动「形变飞入」
au::Hero("logo", au::Text("Aurora"));   // Hero(tag, Node)；Text 直接作为子节点，无需 Container 包裹
```

### 7.5 交互式返回与边缘手势

`NavigatorHost`（`navigation/navigator_host.h`）的交互式返回是**三段式**：`begin_interactive_pop()` → `set_interactive_progress(t)` × N → `finish_interactive_pop(commit)`。它复用的仍是 §7.1 里那个 `TransitionLayer` 与同一条 `progress`，不新增第二套转场通道。

- **装载不落栈**：`begin` 取栈顶为「离场页」、取 `stack()[depth-2]` 为「下层页」（两页都是既有实例，不重建），装好合成层并停在进度 0。栈没动，故取消路径不产生「退了又推回来」的历史痕迹，去重/埋点一类以栈变化为信号的消费者也不会看到假事件。
- **跟手 1:1、不经曲线**：`set_interactive_progress` 直接写 `progress` 信号源，不经 `AnimationController` 也不套曲线——拖到哪就是哪。此时控制器没有被 `drive` 成播放态，`Animator::has_active()` 为假，帧由指针事件驱动（直接操作不额外起帧循环）。
- **松手裁决二选一**：进度 ≥ 提交阈值（缺省 0.5）**或**离手速度达甩动判据（缺省 600 逻辑 dp/s）即判完成。速度按「本事件位移 / 固定 60Hz 采样假设」估计，与 `DragToDismiss` 同一口径（识别器不持时钟）。
- **提交即落栈**：`commit = true` 当场 `Navigator::pop()`，`navigator().depth()` 立刻减一；视觉剩余行程由收尾段补完，不依赖后续帧——帧循环停摆也不会留下「手势已完成却仍在栈上」的中间态。
- **收尾段按剩余行程建模**：补间重建为「当前进度 → 端点」，曲线只作用在剩余行程上，时长按剩余比例折算（拖到八成再松手不该再等一整个时长）。取消方向同理回到 0，收层后展示当前页。
- **中途换页先中断**：`push` / `push_replacement` / `pop` / `pop_to_root` / `open_uri` 在入口先丢弃交互层并清交互标记，避免两条转场争同一条 `progress`。
- **在途拒绝再入**：`begin` 在已有转场（含交互态自身）或栈内不足两页时返回 false。

**内置左缘手势**（`set_edge_swipe_back_enabled`，缺省**关闭**）：

- 开启后宿主左缘 `band_dp`（缺省 `AURORA_EDGE_SWIPE_BAND_DP` = 20 逻辑 dp）带内的按下由宿主接管命中链（不下降给页面）；带外照常下降。
- 轴向在超 `DragRecognizer::slop`（8 逻辑 dp）瞬间锁定：纵向就地放弃，横向且向右位移才进入交互态，进度 = 位移 / 宿主宽度。
- 触摸经 `TouchDispatcher` 合成的鼠标流走同一入口，不另开触摸通道。
- **已知取舍**：带内按下被接管后，同一次手势内的纵向拖动不会转交页面（指针捕获已落在宿主）——这是接管式边缘手势的固有代价，不需要时保持关闭。
- `reduce_motion`：跟手是直接操作，不干预；收尾段由 `AnimationController::tick` 的无障碍短路统一落到端点，导航层零特判。

```cpp
// 一行开启：左缘右滑返回（缺省关闭，不影响既有命中行为）
host.set_edge_swipe_back_enabled(true);

// 或自行驱动：任何手势源都可以喂这三段
if (host.begin_interactive_pop()) {
    host.set_interactive_progress(dx / width);   // 跟手
    host.finish_interactive_pop(dx / width >= 0.5);  // 松手裁决
}
```

---

## 8 需求规格

### 8.1 SPEC.API.EXPLICIT-FIRST.001 显式优于隐式（含样式继承）

**核心目标：** AI 无理解盲区。

```cpp
// ❌ 隐式 —— AI 不知道这里发生了什么
window.show();  // 内部自动创建渲染上下文、事件循环、平台窗口

// ✅ 显式 —— AI 能完整理解控制流
// 无头便捷构造 Application(Scene, width, height)：不持有 Window，供程序化派发与 render_to_png
auto app = au::Application{ au::Scene{ build_ui() }, 800, 600 };
app.dispatch_click(x, y);                    // 显式注入输入
app.tick();                                  // 显式推进一帧（内部驱动布局/绘制/上屏）
```

**关键约束：**

- 没有「魔法」全局状态。
- 没有隐藏的初始化顺序依赖。
- 生命周期显式管理（RAII + 明确的 create / destroy）。
- **主题、字体、颜色的继承链必须是显式参数或显式 scope 传递**，不能依赖上下文隐式获取。

```cpp
// ❌ 隐式样式继承
// 父组件设了 font_size=20，子组件「自动继承」

// ✅ 显式样式传递
au::ThemeProvider{ my_theme, au::Column({
    // 此子树内所有组件可经 ctx.environment<Theme>() 读取 my_theme
}) };

// 或显式参数（不经隐式继承）
au::Text("Hello").font_size(20);
```

**验收标准：** 主题、字体、颜色的来源在代码中可见；不存在「父级设值、子级自动生效」的隐式继承路径。环境注入的显式 scope 机制见 [`07-environment-modifier.md`](07-environment-modifier.md)。
