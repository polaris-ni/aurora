# 06-app-platform / 平台 Shell（续3）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

### 8.6 OS 级全局热键（无焦点时也触发）

`OsHotkeyRegistry`（`app/os_hotkey.h`）把键组合注册到**操作系统**，焦点在别的进程里同样生效。经 `Application::os_hotkeys()` 取用。

**与 `ShortcutRegistry` 的分工**（两者不重叠、也不互相接管）：

| | `ShortcutRegistry`（`app/shortcuts.h`） | `OsHotkeyRegistry` |
|:---|:---|:---|
| 作用域 | 应用内：需窗口有焦点、经键盘事件派发命中 | OS 级：系统范围内，应用无焦点也触发 |
| 键组合类型 | `KeyCombo`（复用同一类型） | `KeyCombo`（复用同一类型） |
| 键组合申报口径 | 按**平台主修饰键**申报：`Control` 在 macOS 上读作 ⌘（比较前经 `fold_primary_modifier` 折算，物理 Ctrl 与 ⌘ 同解，见 §8.4） | 按**物理位**申报：`Control` 即 Ctrl、`Meta` 即 ⌘，**不经**折叠（要 ⌘ 就写 `Meta`） |
| 失败语义 | 无冲突概念 | 被别的进程抢占 / 平台无后端 → `OsHotkeyRegisterFailed` |

**OS 级热键不折叠的理由**：`OsHotkeyRegistry` 交付给 OS 的是系统全局键表里的一条登记——折叠会把今天确实能用的物理 Ctrl 组合静默改写成 ⌘ 组合，还会把跨进程抢占冲突的判定对象从物理键换成另一枚，两者都是可观察的行为变更而非缺陷修复。故本表按物理位申报；应用内组合键的折叠口径见 §8.4。

`ShortcutScope::Global` 的语义**不变**：它仍是「应用内跨焦点作用域」的标记，不因本节新增而改写为 OS 级。

**触发时机 —— 排队到帧循环排空，不在消息泵内同步回调**：`WM_HOTKEY`（macOS 为 Carbon `kEventHotKeyPressed`）到达时只把命中的 ID 推进内部队列，由 `Application::step_frame()` 每帧调 `os_hotkeys().drain_pending()` 在主线程排空并调用动作。理由：动作可能重建页面 / 触发重排，在窗口过程帧内重入会把布局与绘制切到半途的状态。代价是最坏延迟一帧（约 16ms），对热键这类低频触发无感。X11 没有「系统替你把事件送进来」的回调入口，故 `drain_pending()` 在那一路会先从自有连接取走已到达的 `KeyPress` 再排空——**对调用方仍是每帧一次**，不新增泵接口（`XPending` 只冲刷输出不阻塞，无往返代价）。

**平台矩阵**：

| 平台 | 实现 | 状态 |
|:---|:---|:---|
| Windows | `RegisterHotKey` + `WM_HOTKEY`，经共享的内部隐藏消息窗口 `src/aurora/app/detail/platform_shell_win32.{h,cpp}` 收消息 | 支持 |
| macOS | Carbon `RegisterEventHotKey` + 应用事件目标上的 `kEventHotKeyPressed` 处理器（签名 `'AURA'` + 进程内 ID 路由回注册表队列）；无需辅助功能授权 | 支持 |
| X11 | 自开一条 X 连接，`XGrabKey` 在根窗口上抓组合（不另选输入掩码——被动抓取激活后事件按主动抓取语义直接报给发起抓取的客户端）；每次抓取覆盖四个锁定态变体（无 / CapsLock / NumLock / 两者），否则锁定位开着时组合静默失效；命中由 `drain_pending()` 在自己的连接上轮询 `KeyPress` 后入队 | 支持（`AURORA_BACKEND_X11=ON` 且会话连得上 X server；`enabled()` 在进程内首次调用时探测一次） |
| Wayland | 无全局热键协议 | 运行时降级：`enabled()==false`，`add()` 返回错误 |
| GLFW | 无对应能力 | 不支持 |

**X11 两支边界（如实申报）**：① **Wayland 会话下的 XWayland**——抓取登记在 X server 一侧，只有 X11 窗口持焦点（或焦点为 `PointerRoot`）时才收得到键，纯 Wayland 前台窗口期间的按键不会触发；需要真正跨会话生效的全局热键在 Wayland 上没有公开协议（同表的 Wayland 行）。② **组合被别的客户端占住**时 `XGrabKey` 回 `BadAccess`，本库经临时错误处理器捕获后按 `OsHotkeyRegisterFailed` 上报并撤掉本次已抓的变体——不静默当作注册成功（Xlib 默认处理器对协议错误直接终止进程，故该处理器是必需的，不是可选优化）。③ 抓取按 keysym 换算 keycode，当前键盘映射里没有该 keysym 时注册失败（与 Win32 的虚拟键映射失败同口径）。

**失败口径一律机器可见，不做静默 no-op**：主键无法映射到原生虚拟键、组合未指定主键、注册表内重复注册、OS 侧被抢占，统一为 `ErrorCode::OsHotkeyRegisterFailed`，`detail` 给出具体成因。`remove()` 对无效 / 非本表的句柄返回 `false`（不抛、不报错）。

**句柄**：`OsHotkeyHandle{std::uint32_t id}`，值语义，`id == 0` 恒为无效句柄，有效 ID 自 1 起。强类型而非裸整数，避免与 `ShortcutRegistry::add()` 返回的 `int` ID 混淆（传错类型编译期即报错）。

**测试注入**：`OsHotkeyRegistry::install_test_backend(bool)` 安装进程内 inert 后端，此后 `add`/`remove` 只走内存、不触碰 OS 热键接口。单测不得真的抢占系统热键（CI 机器上会干扰系统与别的用例），但又必须覆盖「平台不支持」的降级路径——那在受支持的平台上没有别的办法复现。该注入面受 `AURORA_ENABLE_DEBUG` 单宏裁切，Release 下自动失效。

### 8.7 跨平台系统通知

`NotificationCenter`（`app/notification.h`）发系统通知，`Application::notify()` / `Application::set_on_notification_activated()` 是其转发入口。

```cpp
app.notify(Notification{.title = "Build finished", .body = "42 targets", .tag = "build",
                        .urgency = NotificationUrgency::Normal, .timeout_ms = 5000});
app.set_on_notification_activated([](std::string tag) { focus_pane(tag); });
```

`Notification{title, body, tag, urgency, timeout_ms}`：`tag` 既是**去重 / 替换标识**（同一 tag 的后续通知在支持去重的服务器上替换前一条），也是**激活回调回传的键**——点击通知时回调收到的就是这个 tag。`timeout_ms == 0` 表示交给平台默认策略。

**平台矩阵**：

| 平台 | 实现 | 激活回调 |
|:---|:---|:---|
| Windows | `Shell_NotifyIconW` 按需添加隐藏托盘图标 + `NIF_INFO` 气球；超时 / 关闭 / 点击后 `NIM_DELETE` 撤掉图标 | 支持（`NIN_BALLOONUSERCLICK`） |
| Linux | 三层运行时降级链，见下 | 前两层支持（需宿主排空 `pump_events()`） |
| macOS | `NSUserNotificationCenter`（legacy API，弃用但可用；`tag` → `identifier` 原位替换） | 支持（delegate `didActivateNotification:` 回传 tag） |
| Headless | 仅记录 `last_notification()`，`notify()` 返回成功 | 不支持 |
| 其它 | 本轮不支持 | 不支持 |

**Win32 的托盘副作用**：应用本身没有托盘图标时，发通知会在任务栏**短暂出现一个图标**（`Shell_NotifyIcon` 气球必须依附图标）。气球消失后实现会 `NIM_DELETE` 撤掉，不长期占位。这是「零接线即可发通知」换来的可见副作用；调用方若已有 `SystemTray`，实现复用其图标、不额外增删。

**macOS 的实现与边界**（`src/aurora/app/detail/macos_notification.cpp`）：经 `NSUserNotificationCenter` 投递。本机实测 `UNUserNotificationCenter` 对 ad-hoc 签名 / 无签名身份拒绝授权，而 legacy API 无需用户授权即可在 bundle 内工作；`tag` 写入 `userInfo` 并映射为 `identifier`（同 tag 原位替换）。点击由进程级 delegate 的 `userNotificationCenter:didActivateNotification:` 回传 tag。三条如实申报的限制：① 只对 **`.app` 包**可得，裸可执行文件下通知中心取不到，返回 `NotificationPostFailed` 而非静默成功；② `timeout_ms` 不受支持（系统决定驻留时长）；③ `urgency` 折算为提示音（Low 静音，Normal / Critical 默认提示音），不做横幅样式区分。delegate 消息由主运行循环递送，`Application::step_frame()` 的 `poll_platform_events()` 已覆盖，宿主无须额外排空。

**Linux 三层降级链**（全部 `dlopen` / `popen`，**无构建期依赖**，也不新增 `AURORA_ENABLE_*` 开关）：

| 优先级 | 后端 | 能力 |
|:---|:---|:---|
| 1 | `dlopen("libnotify.so.4")` | 高层 API；激活回调可接 |
| 2 | `dlopen("libdbus-1.so.3")` 手写 `org.freedesktop.Notifications.Notify` | 原生协议；经 `ActionInvoked` 信号接激活回调 |
| 3 | `popen("notify-send")` | 兜底，即发即忘，无激活回调 |
| 4 | 全部缺失 | `NotificationPostFailed` |

因为全部走 `dlopen`，实现**不** `#include <dbus/dbus.h>` / `<libnotify/notify.h>`，改为自行声明函数指针类型与 `dlsym` 符号名。

**失败口径**：一切失败统一为 `ErrorCode::NotificationPostFailed`（`detail` 指出缺失哪个库 / 哪个系统调用失败），调用方可据此退化为自己 UI 内的提示条；不抛异常、不静默 no-op。

**`last_notification()` 在所有平台上维护**（含投递失败的调用），让无桌面环境也能断言「请求了什么」——这是 Headless 与自动化测试的主观测面。`install_recording_backend()` 可强制只记录、不触达系统通知服务，供开发机上的字段往返测试。

**宿主排空义务**：Windows 下依附宿主消息泵（`PeekMessage` 天然覆盖）；Linux 下必须靠 `pump_events()` 驱动 GLib 主循环迭代 / libdbus 套接字读取，`Application::step_frame()` 已每帧调用一次；macOS 的 delegate 消息由主运行循环递送，同样已覆盖。**宿主不排空 ⇒ 通知照常显示、回调不到**（不会虚假成功）。

### 8.5 输入法桥（Win32 IMM32 / X11 XIM / Wayland text-input-v3）

事件侧契约（`TextCompositionEvent` 字段口径、preedit 不进 `value()`、候选窗定位盒）见 [`05-event-navigation.md`](../05-event-navigation.md) §2.4；本节只记平台壳的接线。

**桥的位置与生命周期**：`src/aurora/window/detail/win32_ime.h`（`detail::Win32ImeBridge`），由 `Win32Host::Impl` **随窗口构造**、与窗口一一对应（不像 §6.3 的无障碍桥那样惰性激活——IMM32 无查询代价，无输入法时 `WM_IME_*` 一条也不会投递）。`Win32Surface`（GDI）与 `D3D11Surface` 共用同一 `Win32Host` 宿主与同一份桥，故接一次覆盖两路后端。

**两条通道**：桥经 `Hooks{emit, caret_bounds, scale_factor}` 三个回调与宿主对话——`emit` 复用窗口既有的事件单槽（`Impl::handler`，与鼠标/键盘同径，最终落到 `WindowHost::dispatch` → `EventDispatcher`），`caret_bounds` 由 `Surface::set_composition_caret_provider()` 注入（宿主侧查询当前焦点控件的 `composition_caret_bounds()`），`scale_factor` 供 dp→像素换算。`WndProc` 侧把 IME 单独分族：`handle_ime(msg, wp, lp)`（`win32_host.cpp`）认领 `WM_IME_STARTCOMPOSITION` / `WM_IME_COMPOSITION` / `WM_IME_ENDCOMPOSITION` / `WM_IME_CHAR` 与 `WM_KILLFOCUS`（失焦取消侧路径），桥返回 `std::nullopt` 表示不处理、回落 `DefWindowProc`。

**三条实机才暴露的纪律**（无头 CI 无法验证，由 `tools/verify/win32_ime_live_probe.cpp` 自动段守住）：

1. `WM_IME_CHAR` **必须吞掉**（返回 0 不放行）。否则 `DefWindowProc` 会把它转成逐字 `WM_CHAR`，与 `GCS_RESULTSTR` 通道叠加 ⇒ 同一汉字上屏两次；DBCS ACP 下还会把宽字符拆成前导/尾随字节产出乱码。
2. 组合期间的 `WM_CHAR` **整条丢弃**（`handle_char` 查 `ime->is_composing()`）。输入法回发的逐字符 `WM_CHAR` 与 preedit 是同一份内容，上屏只认 `GCS_RESULTSTR`。
3. `WM_IME_COMPOSITION` 的 `lParam` 是**标志位集合**（`GCS_COMPSTR` / `GCS_CURSORPOS` / `GCS_COMPATTR` / `GCS_RESULTSTR`），只在命中相应位时刷新对应缓存；组合串每次都要重读（`ImmGetCompositionStringW` 无「未变」通知），光标位缺失时按「串尾」解释（`< 0` 一律夹紧）。

**IMM32 而非 TSF**：TSF 要求实现 `ITextStoreACPServices` 全套文本存储代理（约 1.5k 行 COM，且与 aurora「控件自持状态、无 Windows 文本对象」的模型正交），而 Win10/11 的 CTF 加载器对**非 TSF-store 窗口**会提供 IMM32 兼容读通道——`GCS_COMPSTR` / `GCS_RESULTSTR` / `GCS_CURSORPOS` / `GCS_COMPATTR` 全部可读，候选窗定位 `ImmSetCandidateWindow` 亦生效。故选 IMM32 首桥，覆盖中文/日文/韩文输入法的主流程；代价是**外部写组合串被拒**（见下）。将来若接 TSF，桥的对外形状（`Hooks` + `handle()`）无需变化。

**⚠️ 自动化局限**：`ImmSetCompositionStringW(SCS_SETSTR)` 在 TSF 型输入法（微软拼音、五笔等）下**被拒**（返回 FALSE、`GetLastError()` 为 0）——TSF 不允许外部往 IME32 兼容上下文写组合串。因此探针**不能**靠注入组合串来验收 preedit 渲染与上屏：该段按 SKIP 处理，改由 `--interactive` 人工段用真实输入法逐项目视（preedit 下划线更新、候选窗落在插入点旁、选字只上一次屏、Esc 取消无残留、切走焦点无半截拼音）。折算层本身（UTF-16 单元 → 码点、`GCS_COMPATTR` → 待转换选区、代理对夹紧）由无头单测 `tests/unit/utest_ime_composition.cpp` 全覆盖。

**依赖**：`imm32` 随 `aurora` PUBLIC 链接（`cmake/AuroraBackends.cmake` 的 Win32 分支：`user32 gdi32 shell32 ole32 uuid imm32`），属系统库，无三方依赖、无编译期裁剪开关。

**⚠️ 只有 `Application` 下才有效**：`set_event_handler` / `set_composition_caret_provider` 由 `WindowHost::attach_surface()` 接线，而焦点（组合事件的路由前提）也归 `WindowHost::focus_` 管。以 `create_native_window` 得到**裸 `Window`** 并直接 `present_root` 时，窗口没有任何事件处理器——鼠标、键盘、Tab 焦点与 IME 一律不通。真机探针与自建消息泵都必须经 `Application`（本文 §2.1）驱动。

#### 8.5.1 X11 桥（XIM，`src/aurora/window/x11_surface.cpp` 内联）

Xlib 桥没有独立的 detail 类（与 Win32 的 `Win32ImeBridge` 不同）：XIM 只有五个入口点（`XOpenIM`/`XCreateIC`/`XSetICFocus`/`Xutf8LookupString`/`XSetICValues`），直接挂在 `X11Surface::Impl` 上并与既有事件派发栈同构，拆文件只会把一条调用链劈成两半。

**协商与逐级降级**（`ime_setup()`，构造期与首次 `FocusIn` 各调一次、幂等——`XMODIFIERS`/IM 服务器晚就绪是 Linux 桌面常态）：`XOpenIM` 失败（无 IM）→ 整桥静默缺席，keysym 取字路径不受影响；成功则经 `XNQueryInputStyle` 查询 IM 广告的风格（`XGetIMValues` 契约：**成功返回 NULL**，输出参数有效），只有精确命中 `XIMPreeditCallbacks | XIMStatusNothing` 才走全事件路（preedit draw/caret 回调回推），否则回退 `XIMPreeditNothing`（commit 仍可经 `Xutf8LookupString` 到达，仅无组合期内容）。

**回调注册**：draw/caret 经 `XVaCreateNestedList` + `XSetICValues(XNPreeditAttributes)` 挂到 IC（Xlib R6 固定形态）；两者均按 `XICProc`（int 返回）形态注册——Xlib 把一切 IC 回调统一擦成该联合式签名、派发时按注册名还原（Qt/GTK 同款契约），`client_data` 直指 `Impl`（回调全在事件派发栈内同步触发，生命周期无忧）。

**焦点宣告**：`FocusIn` → `XSetICFocus`、`FocusOut` → `XUnsetICFocus`——不宣告则 IM 永不把组合事件路由进本 IC。XIC 建于映射之后时 WM 的 `FocusIn` 已错过，故构造期若窗口已 `active` 立即补一次 `XSetICFocus`（XIM 惯例兜底）。

**取字与通道收敛**：`KeyPress` 在 IC 在场时走 `Xutf8LookupString(ic)`；**溢出纪律**——`st == XBufferOverflow` 时 Xlib 不写缓冲而是返回所需字节数（一句中文即可超过 63 字节栈缓冲），此时改堆缓冲重查一次并一律 `clamp`，杜绝把未初始化栈内存当文本上屏。可打印文本：cb 风格且组合串非空 → `TextCompositionEvent.committed`（与 Win32/Wayland 同一条落字路径，preedit 随之清空）；其余（PreeditNothing 风格或组合未开始）→ `TextInputEvent`——**普通字符不得被 IM 接线吞掉**（防「接了 IM 反而吃掉键盘」回归，由探针 XTEST 段守住）。

**候选窗锚点**：`ime_update_spot()` 把 provider 盒（窗口逻辑 dp）按 `× scale` 取**底边中点 y**（候选窗落在组合串下方）写入 `XNSpotLocation`（同样经嵌套列表），盒未变则去重；只在组合态变化时刷新（`ime_emit_preedit` 出口处，`!utf8.empty() || was_composing`）——空串 = 取消，无须再摆候选窗。另有一条全局前置：`XOpenIM` 前须 `setlocale(LC_CTYPE, "")` + `XSetLocaleModifiers("")`（构造期一次性），否则 `Xutf8LookupString` 退化为 latin1，CJK 全灭。

**观测面**（供探针/单测）：`ImeState{im_open, ic_created, preedit_callbacks, focused, preedit, draw_callbacks, spot_updates}`。**降级面**：无 XIM 服务器机器上整桥缺席属合法形态（`XFilterEvent`/派发栈照常），探针该段 SKIP 不判负。**本机实测（WSLg/Xwayland）**：`XMODIFIERS` 未设时 `XOpenIM` 仍成功（Xlib 内建本地 XIM）且风格协商落到 PreeditNothing；`XSetInputFocus` 焦点往返与 XTEST 假键 `'a'` → `TextInputEvent("a")` 全绿——组合期 preedit 需真实 XIM 进程驱动，交 `--interactive`（`tools/verify/x11_ime_live_probe.cpp`）。

#### 8.5.2 Wayland 桥（text-input-unstable-v3，`src/aurora/window/wayland_surface.cpp` 内联）

**构建期门**：协议胶水由 `wayland-scanner` 从 `wayland-protocols` 的 `text-input-unstable-v3.xml` 生成，缺失即宏 `AURORA_HAVE_WL_TEXT_INPUT=0`、桥体整段裁切（软探测，不报配置期红灯，见 [`BUILD_OPTIONS.md`](../../BUILD_OPTIONS.md) §3.2）。

**对象生命周期**：`zwp_text_input_manager_v3` 在 `on_global` 绑定；`zwp_text_input_v3` 对象在本 `seat` **首次 offer keyboard 能力**时创建（v3 按 seat 建模，一个表面一个输入对象）。合成器不发布 manager（**WSLg Weston 实测即如此**）→ 整桥缺席、零协议请求，连接健康，属合法降级形态。

**enable 判据**（`ti_refresh_enable()`，由 `present()` 与 `poll_platform_events()` 双路 `refresh_ime_input_state()` 驱动）：`want = 键盘焦点在本表面（enter/leave 维护）∧ provider 报非零插入点盒（焦点在文本控件）`；`want == 当前态` 即去重不发，故静态界面每帧零协议流量。enable 时随一次性 `set_content_type(NONE, NORMAL)`（密码框等专用 hint 留待控件自描述出现时映射）；provider 未接线视为不接管（保持 disable，与 Win32 未接 provider 时仅剩系统默认行为对齐）。

**插入点盒**：`ti_update_cursor_rect()` 逻辑 dp → 表面本地物理 px（x/y 向下取整、宽高向上取整，与 `set_cursor_rectangle` 的 buffer_scale 口径一致），与上一盒逐字段去重、仅 enabled 时发送——每帧 present 都走此路径，去重是硬要求。`enter` 事件清空全部去重缓存（v3 语义：enter 后服务端状态视图重建，enable/content_type/盒须随下次刷新重发）。

**事件折算**：`preedit_string` → `ime::make_preedit_state_utf8`（字节下标 → 码点契约，与 Win32 同一纯函数层）；`commit_string` → `TextCompositionEvent.committed`（空 commit 只清 preedit、不发事件）；`leave` 带残留组合串 → 全默认字段空事件 = 控件 `cancel_composition`（与 Win32 失焦取消同收敛路径）。`delete_surrounding_text`：本端从不 `set_surrounding_text`（空上下文），非零回删请求折算成 `ArrowLeft`×before + `Backspace`×after 的 `KeyEvent` 对交控件处理（与物理退格同一派发路径，不旁路选择/剪贴板逻辑），单侧上限 64 防恶意大值刷帧。

---

### 8.8 Socket 操作层（`aurora::net`）

> 本节已拆分为多卷（保留原 §8.8.1–§8.8.41 编号），入口见 [06-app-platform.md](../06-app-platform.md) 章节目录。

> 本节续见：[08-platform-shell-5.md](08-platform-shell-5.md)
