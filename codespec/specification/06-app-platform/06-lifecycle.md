# 06-app-platform / 生命周期

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

## 6 生命周期

Aurora **不移植**安卓 `Activity` 的 `onCreate/onStart/onResume/onPause/onStop/onDestroy` 命令式生命周期——它面向 OS 窗口可见性，与声明式树模型冲突，且 per-widget 的 resume/pause 无实际意义。改为两级正交机制。

### 6.1 控件子树级 Lifecycle

`au::Lifecycle`（`widget/lifecycle.h`）是控制流控件，对应 Android `View.onAttachedToWindow` / `onDetachedToWindow` 而非 `Activity`。

构造 `Lifecycle(Node child, MountCb on_mount, UnmountCb on_unmount = {})`：

- `on_mount(const BuildContext&)` 在子树挂载完成后**恰好触发一次**，可注册外部源、启动定时器、读环境注入。
- `on_unmount()` 在控件被销毁（RAII 析构，如 `Repeater` 缩容 / `Navigator` pop / 持有 `Node` 释放）时触发清理。
- 卸载依赖 **RAII 析构**而非新增虚函数：派生类析构无法正确派发到 `~Widget()`，故用 `std::function` 回调 + 析构触发。
- `Show` 隐藏子树时保留 `Node` 存活（不析构、不卸载），故 `on_unmount` 不被触发——对齐 Flutter `Visibility`。

```cpp
au::Lifecycle(
    au::Text("子树"),
    [](const au::BuildContext &ctx) { subscribe(); },   // on_mount：恰好一次
    []() { unsubscribe(); }                              // on_unmount：销毁时清理
);
```

### 6.2 窗口级 WindowState 与 WindowMode

两个正交枚举，仅窗口层报告。

`WindowState`（`window/window_state.h`）：

| 取值 | 语义 |
|:---|:---|
| `Visible` | 前台激活 |
| `Occluded` | 可见但失焦（近似为「被其它窗口遮挡」） |
| `Hidden` | 最小化 / 不可见 |

由后端 `(minimized, active, on_screen)` 经纯函数 `compute_window_state` 映射；第三形参默认 `true`，故不接线「屏上可见性」概念的后端（X11 / GLFW 的两形参调用点）行为逐位不变。精确像素级遮挡检测昂贵且普遍不被框架支持，故以「失焦 = 被遮挡」近似。

`on_screen` 是**推导输入而不是事后补丁**：`Hidden` 的定义本就含「不可见」，而运行期显隐开关（§3.6 的 `Surface::set_visible(false)`）在 Win32 落 `SW_HIDE` 时**还会同步带进一条失焦激活消息**——只按 `minimized` / `active` 推导会把「隐藏」报成「被遮挡」，比不报更糟。把在屏与否并入同一函数，两条通道天然归一。

`WindowMode`（`window/window_state.h`）：`Normal` / `Maximized` / `Minimized` / `FullScreen`，与 `WindowState` **正交**——最大化只改变几何态，`WindowState` 仍为 `Visible`；最小化同时满足二者。纯函数 `compute_window_mode(minimized, maximized, fullscreen)` 提供映射。

**后端上报**：`Win32Surface` 处理 `WM_SIZE`（MINIMIZED / MAXIMIZED / RESTORED → 几何态；最小化同时置 `WindowState::Hidden`）与 `WM_ACTIVATE`（非 `WA_INACTIVE` → `Visible`，否则 `Occluded`），两者的状态聚合点 `update_window_state()` 把 `IsWindowVisible(hwnd)` 作为 `on_screen` 传入 `compute_window_state`，故运行期 `set_visible(false)` 报 `Hidden`、`set_visible(true)` 按当时的 `minimized` / `active` 重算；`Win32Host` 构造尾部还会按建窗可见性档**播种**内部快照（`Hidden` 档 ⇒ `Hidden`、`NoActivate` ⇒ `Occluded`、`Normal` ⇒ `Visible`）——只写成员值不触发任何 handler（该时刻 handler 尚未安装），故上报序列与既往逐位相同，而「新建 `Hidden` 档窗口」与「运行期 `set_visible(false)`」读回同一个值（不播种则宿主以 `Visible` 起步、第一次真实变化被「与上次相同」的去重吞掉）。macOS 同口径：`MacOSSurface::Impl::sync_state()` 把 `[window isVisible]` 作为 `on_screen` 传入，构造尾部按建窗可见性档播种 `last_state`（只写成员值、不触发 handler），故 `orderOut:` 之后的失焦通知不再被改写成 `Occluded`。`GlfwSurface` 注册 `glfwSetWindowIconifyCallback` / `glfwSetWindowFocusCallback` / `glfwSetWindowMaximizeCallback`；`HeadlessSurface` 提供 `simulate_window_state` / `simulate_window_mode` 测试 seam，其 `set_visible` 记录显隐值并**同时经 `notify_window_state` 上报**（`false ⇒ Hidden`、`true ⇒ Visible`，同值重复调用不产生第二次上报），使「显隐 → `WindowState` → 应用级投影」这条链在无头 CI 可断言，不依赖真机会话。后端各自仅「**状态变化时**」经 `Surface::WindowStateHandler` / `WindowModeHandler` 上报。

**上层聚合**：`Application` 暴露只读句柄 `ReadOnlyState<WindowState> window_state()` / `ReadOnlyState<WindowMode> window_mode()` 与命令式回调 `set_on_window_state` / `set_on_window_mode`；每帧经 `Window::present_root` 将当前快照注入根 `Environment`，子树可 `ctx.environment<WindowState>()` / `ctx.environment<WindowMode>()` 读取。句柄只开放读取——应用不能把窗口状态写回去，快照的唯一写入者是后端上报。

**聚合范围（既有口径）**：上述两枚 State 与两枚回调**只聚合主窗口**——`register_host` 安装的 state / mode sink 仅在宿主即主窗口时转发；非主窗口的可见性 / 几何态变化只落在自己的宿主快照（`Window::window_state()` / `Window::window_mode()`）上。与 §2.4 的逐窗几何持久化不冲突：几何快照逐窗独立读写（非主窗重启后同样回到自己的几何态），应用级 State 只是主窗的投影。

**OS 明暗偏好是第三枚状态，聚合范围与上面两枚相反。** `ReadOnlyState<ColorScheme> os_color_scheme_state()`（命令式回调 `set_on_os_color_scheme`，显式 seed `refresh_os_color_scheme()`）走同一套「宿主上报表 → 应用级聚合」形态，但 `register_host` 对**每个**宿主都装 sink：OS 档位是**进程级事实**，N 扇窗各自收到同一次系统切换（Win32 逐窗各收一次 `WM_SETTINGCHANGE`）应当在应用级只算一次通知，而「谁是主窗」与系统深浅色无关。去重不靠跨窗记账位，靠聚合出口 `on_os_color_scheme_changed` 的**先比后设**——`State::set` 对相等值照样发信号，故比较必须在转发处（与 `on_window_state_changed` 同款）。第二扇窗收到同值时数值已相等 ⇒ 静默。

三条口径：其一，**初值恒为 `Unspecified`**，构造与宿主登记不为应用级 State 隐式读注册表（与 §5 `platform()` 的「显式查询，跳过探测」同口径；宿主登记时框架自己那一读只推 `Window` 快照，不进应用级 State），启动期解算由应用显式调 `refresh_os_color_scheme()`。其二，**原样透传 OS 原值**（含 `Unspecified`），框架不替应用回落明 / 暗——「系统不表态回哪一档」是应用策略。其三，**转发排在框架那一半之后**（`WindowHost::on_os_color_scheme` 先推 `Window::set_os_color_scheme` + `force_full_redraw`，再报 sink），保证应用看到变化时本窗根主题已同值；`Surface::set_os_color_scheme_handler` 的独占单槽语义不变，应用侧旁听走 sink，不去抢那一枚槽（抢了会顶掉框架的根主题跟随）。`WindowHost::teardown()` 同步置空本表，与另两枚同款。

```cpp
app.set_on_window_state([](au::WindowState s) {
    if (s != au::WindowState::Visible) pause_animation();
    else resume_animation();
});

// OS 深浅色跟随：seed 一次拿启动档，运行期由后端上报驱动（无需轮询注册表）。
app.refresh_os_color_scheme();
const au::ColorScheme active = app.os_color_scheme_state().get();  // Unspecified 时应用自行回落
app.set_on_os_color_scheme([](au::ColorScheme s) { apply_chrome_scheme(s); });
```

### 6.3 无障碍桥的激活与销毁

**惰性激活。** 桥不是窗口创建时构建的，而是**首个平台查询到达**时才构造（Win32 = 首个 `WM_GETOBJECT(lParam == UiaRootObjectId)`），并在此时把 `AccessibilitySettings::screen_reader_active` 回填为 `true`（进程级设置，其余字段保留）。未激活 = 语义树零构建、零事件，即无读屏在线时无障碍路径完全不进热路径。桥的构造点即挂接点：语义树根由宿主 `Win32Host::Impl` 承接（`set_accessibility_root`，每帧在 `paint` 之后由 `Window::present_root` 注入），桥构造后由宿主补喂已记录的根。

**事件路由（保持单槽契约）。** `accessibility.h` 的事件处理器仍是**进程级单槽**（宿主用），桥不占用它：桥经进程级 `a11y::ProviderRegistry` 注册，事件到达时广播给全部**已激活**桥，桥内按 `id → Widget*` 映射判定归属、无关即忽略（多窗口规模下广播成本可忽略；不为桥把单槽改多播）。故「宿主处理器 + 桥」二者同时在场、安装顺序无关。

**销毁顺序（两条硬不变量，均为实机崩溃的修复结论）。** 关闭窗口时 `Win32Host::Impl` 先 `disconnect_all()`（全量 `UiaDisconnectProvider`）再析构桥（`deactivate()` 与 `disconnect_all()` 等价且幂等，并在其中**从注册表注销**——否则进程级广播会在已析构的桥上调用 `is_active()`）。另有一条与窗口无关的路径：桥缓存的语义树根是裸指针，**根控件销毁**时经单源通道 `notify_accessibility_widget_destroying()`（出自 `Node::~Node()`）立即切断根与快照。两条路径的成因、机制与不变量见 [`../../ARCHITECTURE.md`](../../ARCHITECTURE.md) §8.5。

**多窗口。** 桥与窗口一一对应（`Win32Host::Impl` 唯一持有），多窗口即多个桥同时注册；`screen_reader_active` 是**进程级**设置，任一桥激活即置 `true`、任一桥去激活即试置 `false`（多窗口下复位语义为 best-effort，见 §6.2 同类启发式约定）。

**macOS 桥（NSAccessibility）。** 实现为 `src/aurora/window/detail/macos_ax_bridge.{h,cpp}` 的 `MacOSAxBridge : a11y::Provider`，由 `MacOSSurface::Impl` 唯一持有。平台查询入口不是窗口消息 / D-Bus，而是内容视图的无障碍协议：视图 `isAccessibilityElement` 回 NO、`accessibilityRole` 为 group，`accessibilityChildren` / `accessibilityHitTest:` / `accessibilityFocusedUIElement` 转发给桥（首个查询到达时才构造桥并 `activate()`，同时补喂宿主早已记下的根——与 Win32 的惰性口径同形）。查询即 `sync_if_dirty()`：语义树 → 快照 → `NSAccessibilityElement` 元素树，元素按 `runtime_id` 复用、字段按值持副本（根销毁经 `on_widget_destroying` 立即切断，控件树不在时不会留下悬垂指针），帧经内容视图 `convertRect:toView:` + `convertRectToScreen:` 换成屏幕点。反向动作按节点 id 回控件：`accessibilityPerformPress` 取 Invoke → Click → Toggle 首个可用者、`accessibilityPerformIncrement/Decrement` 以 `range.step` 步进并夹在 `[min,max]` 后走 `Value`、`setAccessibilityFocused:` 走 `Focus`。推送面 = 快照 diff 的另一种消费：焦点 → `FocusedUIElementChanged`、Name → `TitleChanged`、Value/Range → `ValueChanged`、结构 / 几何 / 状态 / 动作变化合并一条视图级 `LayoutChanged`，播报 → `AnnouncementRequested`（带 `NSAccessibilityAnnouncementKey` 与 medium 优先级）。拆除：`destroy_window` 先 `deactivate()`（注销注册表、清元素与快照）再放视图；`set_root` 恒置脏（帧是元素属性，布局每帧可动，这一点与 UIA 的「仅换根置脏」不同）。AppKit 无障碍查询本就只在主线程，故无 Win32 那套跨线程回投面。

**线程模型（provider 回调一律回投主人线程）。** UIA 把 in-proc provider 的**每一次**回调投递在 `UIAutomationCore.dll` 的 COM/RPC 线程上（激活时初始化 STA 套间只保证公寓模型，并不保证那就是 UI 线程），而 widget 树、`snap_`、`id_by_widget_`、`providers_` 只属于**主人线程**（= 持有 `MainQueue` 值班租约的帧循环那条）。故 `Win32UiaBridge` 把访问面劈成两半：

- **回投 + 按值副本**（provider 侧唯可用形）：`eval_on_main` / `eval_widget_on_main` 派生出的 `snapshot_copy`（属性与几何读的都是副本）、`navigate_target`、`has_scrollable_ancestor`、`hit_test_id`、`focused_id`、`visible_box`、`provider_for`、`root_provider`，以及全部动作（`Invoke` / `Toggle` / `SetValue` / `Scroll` / `ScrollIntoView` / `SetFocus`）与文本面（`ITextRangeProvider` / `ITextProvider` 的每次 `accessibility_text` / `accessibility_char_bounds` / 选区读写）。跨线程只传值，悬垂读由构造排除。
- **主人线程裸口**（provider 侧禁用）：`sync_if_dirty` / `rebuild` / `find_node` / `snapshot()` / `id_of` / `mark_dirty` / `queue_*`。拉取式重建会整体换掉 `snap_`，任何指向它的指针出不了主人线程。
- **就地执行的唯一合法路径**：调用线程本就是主人线程（`WM_GETOBJECT`、帧循环、`UiaDisconnectProvider` 的同步重入），不入队、不等待。非主人线程一律走 `MainQueue::try_post`——无值班（无头 / 已打烊）即返回 false、以零值 `R{}` 收场并映射 `UIA_E_ELEMENTNOTAVAILABLE`，**不再有「槽为空就地执行」的第二条回退**。
- **限时等待 + 降级**：读路径预算 `AURORA_UI_READ_TIMEOUT_MS`（250ms）、动作路径 `AURORA_UI_ACTION_TIMEOUT_MS`（500ms），显著小于读屏客户端自身的秒级超时。超时即返回零值，provider 侧映射为 `UIA_E_ELEMENTNOTAVAILABLE`；「控件没有这项语义」仍回 `UIA_E_NOTSUPPORTED`，两者是不同判据，故回投结果用三态承载而非单一 `optional`。超时路径**刻意不打诊断**（`Diagnostics` 的收集器是主人线程专属），可观测性由客户端看到的错误码承担。
- **两道闸**（队列项真正执行前逐条过）：`abandoned` —— 调用方已超时返回，则晚到的项绝不补做用户动作（Invoke/SetValue 不能事后发生）；`alive_` —— 桥已析构，则闭包绝不解引用本桥。`wait_on_main` 入队后只碰局部的 promise/future，不再访问 `this`，故桥与等待方是两条独立时间线。`rtl_` 与 `listener_count_` 因 RPC 线程也会读/写而改为原子量。

回归面见 `tests/unit/utest_win32_ua_marshal`（换线程执行 / 主人线程就地路径 / 无值班 `try_post` 返回零值并映射 `UIA_E_ELEMENTNOTAVAILABLE` / 超时零值且丢弃晚到项 / 桥析构丢弃在途项 / provider 读经回投）。

**滚动量 → UIA `IScrollProvider` 映射（公式单一真源）。** `get_VerticalViewSize` 的 UIA 语义是「可见内容占全部内容的百分比」，唯一真源是平台中立纯函数 `core::compute_vertical_view_size(range)`（`range.viewport / range.content × 100`，夹到 `[0,100]`）；`content <= 0` 或 `viewport <= 0` 即「无内容/无视口」报 100；无任何滚动语义的控件由桥侧直接报 100（恒「全部可见」，不反推 span）。两量 `viewport`/`content` 由 `Widget::accessibility_scroll()` 的覆写方填：纵向语义下 `viewport` = 视口高、`content` = 内容总高。`LazyRow` 等横轴专用控件纵轴不可滚，报 `viewport = content` ⇒ 纵轴 100% 可见。`min`/`max`/`position` 仅用于滚动位置（`get_VerticalScrollPercent`），与 `VerticalViewSize` 的「占比」语义相互独立——`content - viewport != max - min` 时仍按 `viewport/content` 算得有几何意义的百分比。此前的反向缺陷（`max/(max+1)×100` 把「可滚跨度」误当「可见占比」，内容越大反而越接近 100%）已修复，验证见 `utest_accessibility` 的 `vertical_view_size_*` 三例 + `utest_scroll` / `utest_lazy_list` 各一例（三平台全绿，变异自证：仅把公式换回 `max/(max+1)` ⇒ 占比判据转红）。

`UIAutomationCore.dll` 运行时动态加载，缺库或必要导出缺失即整桥降级 no-op + 一次 `Diagnostics::warn`（无链接期依赖、无编译期裁剪开关）。

### 6.4 Linux 无障碍桥（AT-SPI2）

**分层与 Win32 UIA 同构**，翻译目标换成 AT-SPI2 D-Bus 协议：语义树快照（平台中立）→ 中立折算层（`src/aurora/window/detail/atspi_protocol.{h,cpp}`：`AtspiModel` 把 `a11y::TreeSnapshot` 投影为 id 寻址的 AT-SPI 对象表，角色/状态/接口/几何/文本偏移全部在此折算，**零 D-Bus 依赖**，无头单测 `utest_atspi_protocol` 全覆盖）→ 传输桥（`src/aurora/window/detail/atspi_bridge.{h,cpp}`：运行时 `dlopen("libdbus-1.so.3")` + 对象注册表 + `Socket.Embed` 握手，实现 `a11y::Provider`）。编译门控 = `AURORA_PLATFORM_LINUX ∧ (AURORA_BACKEND_X11 ∨ AURORA_BACKEND_WAYLAND)`；libdbus 缺失、无会话总线、`org.a11y.Bus` 不可达或 **`NO_AT_BRIDGE=1`**（GNOME 惯例显式免提）⇒ `create()` 恒返回 `nullptr`，整桥降级。**降级必须留痕**：libdbus 不可加载（`dlopen` 两条候选名都失败）与握手任一环节失败都经 `Diagnostics::warn`（tag `aurora.atspi`）报一次成因——「缺运行库」与「有总线但哪步断了」必须可区分，否则宿主只看得到 `accessibility_provider()` 恒 `nullptr` 而无法归因。宿主侧判据：**首个 `set_accessibility_root` 之后** `accessibility_provider()` 仍为 `nullptr` 即桥不可用（构造在首个根注入时一次性尝试，故该判据不受「尚未建桥」干扰）。总线地址可经 **`AT_SPI_BUS_ADDRESS`** 直给（跳过 `org.a11y.Bus.GetAddress` 查询）。

**激活模型与 Win32 不同：宿主侧一次性尝试，而非平台查询驱动。** X11/Wayland 后端没有 `WM_GETOBJECT` 这类「读屏在线才出现」的查询信号（总线订阅对 app 不可见），故桥在**首个 `set_accessibility_root` 注入**时构造（`atspi_attempted` 一次性置位，失败 = 永久降级不再重试）；构造即向注册表 `Embed` 请求挂接。无读屏桌面下代价为一次总线握手 + 惰性方法派发；建树同步点 `sync_point()` 由「方法派发」与「帧循环 dirty」双侧驱动（见下文事件通道），首帧之前仍不构建语义树。

**帧循环集成。** 桥暴露 `poll_watches()`（libdbus 传输 unix socket fd + 读/写_interest），X11 `wait_events` / Wayland 事件等待把这些 fd 一并 `poll`，fd 就绪即 `pump()` 读入并派发 AT-SPI 方法调用（应答经同一 fd 写出）。单线程 UI 内无额外线程；`pump` 只消化已排队消息（`dispatch` 返回 `DATA_REMAINS` 才继续）。

**线格式契约（libatspi 2.60 客户端实测锁定，WSLg 真机验收）**：状态集 = 恰两枚 uint32 位掩码的 `"au"`（`states[1]<<32|states[0]` 拼合；计数 + 枚举列表会被整集丢弃）；`Component.GetExtents` 应答为结构体 `(iiii)`（`GetPosition`/`GetSize` 平铺）；Action 计数走 `Properties.Get("Action","NActions")`（`"i"`），逐动作 `GetName/GetLocalizedName/GetDescription/GetKeyBinding`（`"i=>s"`）与 `DoAction`（`"i=>b"`）；`Cache.GetItems` 行签名 `a((so)(so)(so)iiassusau)`，数组元素签名须带外层括号；`Component.GrabFocus` 回包 = **boolean**（回空签被客户端判失败），语义为**尽力而为的受理**：真值表示目标活控件存在、动作通道已装配且 `Focus` 动作已派发，**不承诺焦点已落地**（折算单点在 `AtspiModel::grab_focus`，走 `env_.perform` 动作通道并刻意丢弃其返回值；`id → 可写控件` 的解引用与去 const 也只发生在 `AtspiModel::widget_of` 一处，桥侧不得自行 `const_cast`——快照指针的常量性仅来自 `flatten_snapshot` 的只读遍历签名，控件对象本身由树持有且非 const）。`Accessible.GetRelationSet` 应答为 `a(ua(so))`（元素 struct = 关系类型 `u` + 目标引用数组 `a(so)`），两向都投影：`LABELLED_BY`（类型 2）取 `set_labelled_by` 解析出的目标，`LABEL_FOR`（类型 1）由快照同步时建的反向索引给出引用方；同一关系按类型聚成一行、类型升序，多个引用方聚成一行多目标。叠层（`GetLayer` 恒 0）与键绑定仍为**如实申报的空位**。

**推送式事件通道（与拉取式方法面相对）。** `pump()` 帧循环开头 `if (dirty) sync_point()`——事件不依赖有入站查询，批处理粒度 = 帧（dirty 仅由 `ProviderRegistry` 广播置位）。`sync_point()` 对前后两快照做 `a11y::diff_snapshots`，按上游 `atk-adaptor/event.c` 的形发放信号：interface = 事件类（`org.a11y.atspi.Event.Object` / `.Focus`）、member = major 名 D-Bus 化（`StateChanged`/`PropertyChange`/`ChildrenChanged`/`Announcement`/`Focus`）、path = 源对象自身路径、**无 destination**（总线广播，应用侧无监听簿记——`RegisterEvent` 由 registryd 记账，客户端本地过滤）。对象事件体固定 `s i i v a{sv}` =（minor, detail1, detail2, variant, properties），libatspi 对非 `siiv(so)`/`siiva{sv}` 签名整条丢弃，故 properties 恒发空字典。映射表：`diff.added` → `Cache.AddAccessible`（完整行结构）先于 `children-changed:add`（源不可解析即丢事件，顺序是硬要求）；`diff.removed` 逆序（先子后父）→ `children-changed:remove` + `Cache.RemoveAccessible`（`(so)` 引用在 `model.sync` **之前**定格）；`FieldChange::Name/Value/Hint` → `property-change:accessible-{name,value,description}`（variant int32 0，新值靠客户端重读）；`FieldChange::State` → 逐位 `state-changed:<规范名>`（44 表 `atspi_state_name`，与 GLib 枚举 nick 同源，`utest_atspi_protocol.state_name_table_pins_event_minors` 钉死）；`focused_id` → `Event.Focus`；FRAME 是合成节点不入根树 diff ⇒ `set_window_title` 直发 `property-change:accessible-name`。播报 `on_announcement` 不经 diff 直发 `Announcement`（minor ""、detail1 = **POLITE(1)**、variant "s" 文本）；客户端类型串中 announcement **无尾冒号**（上游 `handle_event` 对空 minor 不追加）。申报空位续：`window:*` 事件、`text-changed`/`text-caret-moved`、Bounds/Range/Actions 类变化（无规范事件词汇，客户端靠重读）。

**拆除**：`on_widget_destroying` 对根置单向拆除门闩（pump 期查询只读旧快照），析构 = deactivate + 关连接，与 §6.3 两条硬不变量对齐。真实总线接线（含事件通道）由 `tools/verify/atspi_live_probe.cpp`（目标 `aurora_verify_atspi`）探针把关——外部 libatspi 客户端逐检查项比对（静态查询段 + 事件推送段），见 [`08-tooling.md`](../08-tooling.md) §7.5；宿主生命周期面在 `utest_atspi_bridge` 的 `AURORA_LIVE_ATSPI=1` 选择加入用例中覆盖。

> 本节续见：[06-lifecycle-2.md](06-lifecycle-2.md)
