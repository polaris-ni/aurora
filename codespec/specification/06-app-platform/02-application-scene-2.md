# 06-app-platform / Application 与 Scene（续1）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

### 2.4 多窗口
一个 `Application` 可同时驱动多个窗口。每个窗口是一个 **`WindowHost`**（`app/window_host.h`）：一个完整可运行单元。

| 归属 | 内容 |
|:---|:---|
| `WindowHost`（逐窗口） | `Window`（**可为 nullptr**）、`Scene`、`FocusManager`、`EventDispatcher`/`TouchDispatcher` 捕获表、帧统计 `FrameStats`、窗口角色 `WindowRole` |
| `Application`（应用级共享） | `Animator`、`Scheduler`、`ShortcutRegistry`、`CommandRegistry`、跨线程回投队列、**统一帧循环** |

- **隔离语义**：焦点与指针/触控捕获**不跨窗口**，事件只在其所属宿主的作用域内派发；脏区、HUD 叠加层、窗口状态快照（`WindowState`/`WindowMode`）均为逐窗口状态。
- **共享语义**：`Animator`/`Scheduler` 每帧只推进一次（`dt` 唯一）；快捷键与命令注册表跨窗口一致（经宿主键盘前置拦截器注入）。
- **无头宿主**：`Window` 可为 nullptr，把「有/无窗口」统一成一条代码路径（无头构造即登记无窗宿主）。
- **位置类事件的派发根与坐标口径**：鼠标/滚轮/触控/文件拖放/程序化指针以 `Window` 的整窗下沉壳（`Window::hit_root()`，`detail::ContentInsetRoot`）为命中与派发起点，事件坐标为**整幅表面逻辑坐标**（与 `content_inset()` 同域）；下沉平移与绘制共用壳的 `PaddingEdges` 修饰，命中/绘制零漂移（[`07-environment-modifier.md`](../07-environment-modifier.md) §3.1）。无头宿主或首个 `present_root` 之前（壳未收养应用根，`hit_root_ready()` 为 false）回退场景根——后者与历史「先派发后渲染」语义等价。键盘/文本/IME 组合事件不经命中链，恒走场景根。
- **兼容**：`window()` / `scene()` / `focus()` / `dispatch_*()` / `render_to_png` 作用于**主窗口**（首个登记的宿主），单窗口用法行为与历史完全一致。

**活动窗口查询（`Application::active_window()`）**

- **语义**：返回「最近一次用户输入派发的目的窗口」，**不等价于 OS 前台窗**——无头、失焦两档下二者可以不同。本 API 只答「最近派发落在哪一扇」，不承诺 OS 聚焦 / 前台态，也不预测「下一次事件会落到哪」。
- **记账范围**（口径定死）：只记「用户输入意图类」事件一次来源——`KeyEvent`(Down)、`MouseEvent`(`MouseAction::Press`)、`TouchEvent`(有活跃触点)、`ScrollEvent`、`TextInputEvent`、`SystemDropEvent`；**不记**指针 Move / Release（否则鼠标悬停即翻转活动窗）与窗口生命周期回调（可见性 / 几何态 / DPI / 脏区）。
- **记账入口**：① 宿主级键盘派发经 `Application` 在登记宿主时注入的键盘前置拦截器记账，位置**早于** `ShortcutRegistry::handle`——故快捷键闭包内读到的是本次派发来源；② 应用级六条程序化入口 `dispatch_click` / `dispatch_pointer` / `dispatch_key` / `dispatch_text` / `dispatch_touch` / `dispatch_system_drop` 按上条范围过滤后记账（恒记主宿主）。宿主级五条直调程序化入口（`WindowHost::dispatch_pointer` / `dispatch_key` / `dispatch_text` / `dispatch_touch` / `dispatch_system_drop`）**不记账**：宿主无 `Application` 反指，够不到记账点（本设计刻意不给 `WindowHost` 加反指，也不改该文件）。
- **模态期不记账**：模态选择器（POSIX 自绘腿）运行期间的派发不记账，避免选择器自身的输入把活动窗翻到选择器宿主。os_hotkey 命中同样**不**产生记账。
- **兜底口径**（无记账记录，或记账宿主已被回收时）：取**存活**宿主——`hosts_` 为空才返回 `AURORA_INVALID_WINDOW_ID`，否则 `main_host_` 优先、其次首个登记的宿主。帧末回收会清掉指向被回收宿主的记账，故返回值恒为存活号；「全关保留最后一个宿主」规则留下的主窗仍会被返回；窗口关闭回调（`set_on_window_closed`）窗口期内仍有存活宿主时不为无效号。
- **单窗恒等**：只有一扇窗时 `active_window()` 与 `main_window()` 恒等；`main_window()` 的兜底语义不受本查询影响。
- **复杂度**：记账 O(1)（一次指针赋值；成员声明 `mutable` 以适配 const 派发入口），查询 O(1)，帧循环零新增开销。

**登记与查询**

| 成员 | 说明 |
|:---|:---|
| `active_window() -> WindowId` | 最近一次用户输入派发的目的窗口（活动窗口查询；**不等价于 OS 前台窗**，详见上节） |
| `open_window(unique_ptr<Window>, Scene, WindowOptions) -> WindowId` | 追加窗口宿主；`Window` 为 nullptr 时退化为无头宿主 |
| `open_window(unique_ptr<Surface>, Scene, WindowOptions) -> Result<WindowId>` | 注入自定义 `Surface`，内部经 `create_window` 组装 |
| `close_window(WindowId)` | 程序化请求关闭（下一次帧末回收） |
| `window_host(WindowId)` / `windows()` / `window_count()` | 宿主检索与枚举 |
| `WindowHost`：id() / scene() / focus() / frame_stats() / dispatch_*() / render_frame() / tick() / should_close() / teardown() | 逐窗口运行期接口 |

**角色与退出策略**

| 角色 `WindowRole` | 语义 |
|:---|:---|
| `Main` | 主窗口（默认）：`scene()`/`focus()`/`window()` 的作用对象；`MainWindowClosed` 策略下其关闭连带关闭全部窗口 |
| `Auxiliary` | 独立辅助窗口：关闭只影响自己 |
| `Transient` | 从属窗口：`WindowOptions::owner` 指向所依附的宿主，**owner 关闭时连带关闭**（帧末回收阶段执行） |

| 退出策略 `ExitPolicy` | 行为 |
|:---|:---|
| `LastWindowClosed`（默认） | 最后一个**有 OS 窗口**的宿主关闭即退出；单窗口用法 ≡ 历史行为 |
| `MainWindowClosed` | 主窗口关闭 → 连带关闭全部窗口并退出（传统单主窗应用） |
| `ExplicitOnly` | 仅 `Application::quit()` 可退出：窗口全关也继续运行（常驻 / 托盘型应用） |
| 关闭闸门（与策略正交） | 三种策略下的关闭请求**都**先过 `set_on_close_requested` 询问步，被否则清位不进回收；只有 `quit()` 不走关闭旗标、天然不过闸（详见下节「窗口关闭请求闸门」） |

- `quit()` 在**任何**策略下都使 `run()` 退出；`set_main_window(WindowId)` 可改主窗口（默认首个登记的宿主）。
- `set_on_window_closed(cb)`：宿主被回收**之后**触发一次（参数为被关闭窗口 id），供释放外部资源。
- **回收规则**：`reap_closed()` 每帧末执行——先收集待回收 id 再统一销毁（杜绝迭代中销毁）；从属窗口的连带关闭只置位、由**下一次**回收执行；全部窗口都关闭时**保留主窗口宿主**，使 `scene()`/`window()` 等访问器在 `run()` 结束后仍可用。

**窗口关闭请求闸门（销毁前可否决）**

关闭原本是一条单向旗标链：后端置位 → 宿主聚合 → 帧末 `reap_closed` 无条件回收，应用侧没有任何拦截点（`set_on_window_closed` 排在回收**之后**，问什么都来不及）。闸门在「置位」与「回收」之间插入一枚可否决的询问步，使「关闭」成为可撤销的请求而非既成事实。

| 成员 | 说明 |
|:---|:---|
| `Application::set_on_close_requested(std::function<bool(WindowId, CloseRequestSource)>)` | 注册闸门回调；回 `false` 即**撤销**本次关闭（清旗标、不进回收），回 `true` 即放行（当帧帧末照常回收）；置空注销 |
| `CloseRequestSource`（落 `window.h`，紧邻 `ExitPolicy`） | 关闭来源三档枚举；枚举值序即 ABI 契约，不得重排 |
| `WindowHost::request_close(CloseRequestSource source = Programmatic)` | 带默认参的关闭请求入口，既有调用点源码兼容；`Application::close_window()` 走 `Programmatic` |
| `WindowHost::cancel_close()` | 清 `close_requested_` / `close_source_` / `close_asked_` 三枚记账位并转发 `Surface::cancel_close()`；二者均**公有** |
| `Surface::cancel_close()`（virtual，默认空实现） | 契约：把 `should_close()` 清回 `false`；自定义 `Surface` 不覆写即零清位，由 fail-open 兜底 |

**调用点时序**：询问步 `poll_close_requests()` 插在 `step_frame` 内 **`on_frame_()` 之后、`tick_all()` 之前**：

```
drain_posted → pump_all_once → on_frame_ → poll_close_requests → tick_all → anim/sched tick → render_all → reap_closed → pump_deferred_work → wait_once
```

三条相对次序的理由：晚于 `pump_all_once`（本帧的 OS 关闭消息已置位，当帧即可被问）、早于 `render_all`（被否窗口当帧照常出图，不闪）、早于 `reap_closed` 的收集步（收集以 `should_close()` 为判据，被否宿主天然跳过，**无需守卫**）。**决定性的一条是「晚于 `on_frame_`」**：应用最典型的写法就是在 `on_frame_` 里调 `close_window()`，若询问步排在其之前，该关闭当帧直接进 `reap_closed` 被回收、**永远不过闸**——「程序化关闭也过闸」会被架空。

策略连带（`MainWindowClosed` 的全窗预置位）整段上移到询问步首部、**在闸门判据之前**，故无闸门回调时净效果与历史行为逐位等价；连带循环**排除主窗自身**，否则会把主窗的来源覆写成 `PolicyCascade`。

**来源三档与判定式**

| 档位 | 语义 |
|:---|:---|
| `OperatingSystem` | OS 关闭钮 / 窗口管理器请求（Win32 `WM_CLOSE`、X11 `WM_DELETE_WINDOW`、Wayland `xdg_toplevel.close`） |
| `Programmatic` | 程序化关闭：`Application::close_window()` / `Window::close()` / `WindowHost::request_close()` |
| `PolicyCascade` | 策略连带：`MainWindowClosed` 的全窗连带与 Transient 从属连带 |

判定式为 `src = close_requested_ ? close_source_ : OperatingSystem`。**不能**反过来用「后端旗标 ⇒ OS、宿主旗标 ⇒ 程序化」推导：各后端的程序化 `Surface::close()` 语义并不一致（见下表），且 Win32/X11 经 OS 关闭消息异步置位，只有宿主层的记账位是可信来源。推论：Win32 外部 `PostQuitMessage` 投递的 `WM_QUIT` 折算出的关闭请求**落 `OperatingSystem`**——该路径不经过宿主记账位，要标 `Programmatic` 须新增 `Surface` 侧的原因通道（本批不做）。

**程序化 `Surface::close()` 后端覆写面**：

| 后端 | 实现语义 |
|:---|:---|
| Win32 / D3D11 / WgpuWin32 | `Win32Host::close()` → `PostMessage(hwnd, WM_CLOSE)`，经既有 `handle_close` 置 `should_close`（不 `DestroyWindow`，可被 `cancel_close()` 撤销） |
| X11 / WgpuX11 | 向本窗口发送 `WM_DELETE_WINDOW` ClientMessage（与 OS 关闭钮同路径，事件泵收到后置位 `close_requested`） |
| Wayland / WgpuWayland | 置 `close_requested`（`xdg_toplevel` 关闭语义，等效用户点 ×） |
| GLFW | `glfwSetWindowShouldClose(window, GLFW_TRUE)`（与 `cancel_close()` 对称） |
| macOS / WgpuMacOS | 置 `should_close`（不销毁窗口，由宿主回收时析构） |
| WASM | 置页面级 `close_requested`（与 `beforeunload` 同源；整页卸载即全部窗口关闭） |
| TUI | 置关闭请求（与 Ctrl+C 同源） |
| Headless | 保持空实现（无 OS 窗口语义；测试走 `set_should_close` / `WindowHost::request_close` 记账位） |

**边沿闩口径（一次一问）**

每宿主私有 `close_asked_` + `close_source_`（**不进公共 API**），询问步对宿主做**单遍索引遍历**：旗标为假则复位闩；已置位且未问过则置闩并询问；回 `false` 则 `cancel_close()`。策略连带已在询问之前置位，故单遍即覆盖连带扇，无需第二遍。遍历用索引且**每轮重取 `hosts_.size()`**——回调内可以 `open_window()` / `close_window()`。

| 场景 | 口径 |
|:---|:---|
| 同帧多次置位 | 旗标是 bool，置位幂等；一个抬沿只问一次 |
| 置位 → 否决 → 再置位 | 否决清闩；再置位即新抬沿，再问一次 |
| 后端帧间重复上报 | 每次上报前旗标已被清，各自成为新抬沿，各自问一次 |
| 应用长期不答 | 询问是同步调用，帧循环停在该点；**不**重试、**不**重复询问（故闸门回调只许快） |

**清位三层与 fail-open**

| 层次 | 落点 |
|:---|:---|
| `Surface::cancel_close()` | GLFW 用 `glfwSetWindowShouldClose(w, GLFW_FALSE)`；Win32 清 `should_close`（`handle_close` 只置位、不 `DestroyWindow`）；X11 / Wayland 清 `close_requested`；无头 `set_should_close(false)`；macOS 清 `Impl::should_close`（`windowShouldClose:` 委托只置位、不销毁窗口；窗口壳已不存在时拒绝清位）；同源面 `d3d11` / `wgpu_win32` / `wgpu_x11` / `wgpu_wayland` 逐面转发 |
| `WindowHost::cancel_close()` | 清三枚记账位 + 转发到 `Surface` |
| 后置复验 | 复验 `should_close()` 仍为真 ⇒ 记一次 `AURORA_LOG_WARN("app", …)` 并按**放行**处理 |

- **fail-open 教义**：宁可完成用户请求的关闭，也不留一扇永远关不掉的窗。严格模式下该 WARN **不会**升级为硬失败（只有 `Diagnostics::degraded` 会），故本路径**不上报 `degraded`**。
- **已销毁路径必须拒绝清位**：X11 `DestroyNotify`、Win32 `WM_DESTROY`、Wayland 连接错误三处的窗口业已不存在，清位会造出收不掉的僵尸宿主（X11 侧还会触发 BadWindow）。各后端私有一枚 `window_gone` 标志在这些路径置位，`cancel_close()` 遇之**拒绝清位**，由 fail-open 落到「WARN + 放行、当帧回收」。这让 fail-open 从「自定义 `Surface` 的兜底」升级为「已销毁窗口的必然出口」。
- 「否决后 `should_close()` 必为假」是成文的**后置条件**，由后置复验守住。

**否决语义定稿**

| 场景 | 定稿 |
|:---|:---|
| 普通 OS 请求被否 | 清旗标；当帧继续 `render_all`；不进回收、不写几何快照、`set_on_window_closed` 不触发 |
| `MainWindowClosed` 全否 | 主窗先被否 ⇒ 连带虽已预置但同步撤销 ⇒ 无一扇被收 ⇒ `should_exit()` 为假 ⇒ `run()` 继续 |
| `MainWindowClosed` 主放行、部分扇被否 | **主窗照收、`run()` 退出**；被否扇作为活宿主留存至 `~Application`——否决**不等于**不退出，此条必须明写 |
| `quit()` | 不走关闭旗标，**天然不过闸**；任何策略下都使 `run()` 退出 |
| `ExplicitOnly` | 关闭照问；退出与否与闸门无关 |
| Transient 从属连带 | 过闸，来源 `PolicyCascade`；owner 先收、从属次帧被问（现有时序不变） |
| 孤儿从属（owner 已被收、从属被否存活） | 连带被否时**一并解绑 owner**（`surface().set_owner(nullptr)`，Win32 侧 `GWLP_HWNDPARENT` 置 NULL 即合法解除），否则被否从属持悬垂 owner 指针，且 Transient 连带与模态输入恢复都失去载体 |
| 回调内再 `close_window()` / `open_window()` | 容许（索引遍历 + 每轮重取尺寸）；不承诺同帧必问 |
| 回调抛异常 | ERROR 日志 + **按放行处理** + **不复位闩**；绝不穿出 `step_frame`（按否决 + 复位闩会导致每帧一问、每帧一条 ERROR、窗口永久关不掉，直接违反 fail-open） |
| 回调内跑应用自有模态循环 | 允许；**禁止重入 `run()` / `step_frame()`**（库不设重入护栏，此为文档硬约束） |
| **已知边界**：关闭旗标在 `run()` 启动前已置位 | 闸门**只覆盖帧循环推进期间**的关闭请求。若旗标在 `run()` 启动前即为真（`MainWindowClosed` 下 `should_exit()` 立即为真），循环一帧都不推进，闸门不会被询问 |

**与 `set_on_window_closed` 的时点分工**

| 回调 | 时点 | 能做什么 |
|:---|:---|:---|
| `set_on_close_requested` | 帧内、销毁与回收**之前** | 可否决：回 `false` 撤销本次关闭，窗口仍存活、当帧仍渲染 |
| `set_on_window_closed` | 宿主被回收**之后** | 只能事后清理与该窗口绑定的外部资源；窗口已不存在，无法拦截 |

**正确用法模式**：闸门是**同步布尔判定**，不是「弹框等用户」的地方。正确模式是「回 `false` 撤销 → 应用自行挂确认浮层 → 用户确认后再调 `close_window()`（`Programmatic` 源直接放行）」。回调纪律同 `CODING_STANDARDS.md` §4.1 的宿主回调要求：**只许快、不许阻塞、不许抛**。

**WASM 后端（如实申报的降级）**：`WasmSurface::cancel_close()` 给的是真实实现（把页面级 static 标志写回 false），但该标志**为全部实例共享**——否决任一窗口即否决全部；且浏览器可在 beforeunload 后强制卸载，本后端**不保证**不退到 fail-open 的「满载档」。不实现（留空实现）的后果是每次卸载刷一条 fail-open WARN 且窗口必然被收，比真实实现更差。

**模态与父子窗口**

- `WindowOptions::owner` 声明所依附的宿主；`WindowOptions::modal = true` 时打开窗口会：① 对其 owner 调用 `Surface::set_owner()` 建立 OS 层从属（恒浮于 owner 之上、随其最小化、不产生独立任务栏条目）；② 对其 owner 调用 `Surface::set_enabled(false)` 屏蔽输入。窗口被回收时自动 `set_enabled(true)` 恢复（否则 owner 将永久停在禁用态）。
- **无需焦点陷阱**：`FocusManager` 逐窗口隔离，焦点本就不跨窗；模态只需阻断 owner 的 OS 输入。
- 后端映射：Win32 / D3D11 = `GWLP_HWNDPARENT` + `EnableWindow`；GLFW 无父子 API（`set_owner` 空实现，层级由 WM 决定）；Headless 记录调用供测试断言。

**z 序、显示器与 DPI**

| 能力 | 入口 | 后端映射 |
|:---|:---|:---|
| 提升 z 序 | `WindowHost::raise()` / `Surface::raise()` | Win32 `BringWindowToTop`；GLFW 以 `glfwShowWindow` 近似（无独立 API）；Wasm 见 §2.4「已落地（z 序与页面标题）」 |
| 激活窗口 | `WindowHost::focus_window()` / `Surface::focus_window()` | Win32 `SetForegroundWindow` + `SetFocus`；GLFW `glfwFocusWindow`；Wasm 只取键盘路由、**不置顶**（申报偏差，见 §2.4） |
| 所在显示器 | `Surface::display_id()` / `WindowHost::display_id()` | Win32 `MonitorFromWindow`（HMONITOR 句柄值，与 `app::Display::id` 同源）；未知 -1 |
| 迁移到显示器 | `WindowHost::move_to_display(id)` | 转发既有 `app::move_window_to_display`（居中到目标工作区） |
| DPI 变化 | `Surface::set_scale_change_handler()` → `WindowHost::on_scale_changed()` | Win32 `WM_DPICHANGED`（取 wParam 高位的建议 DPI）→ 更新 `scale` 并强制整帧重排重绘 |

**显示器与 DPI 的查询面（`app/display.h`）**

`primary_display()` 与 `list_displays()` 同源：Win32 下前者走 `MonitorFromPoint(MONITOR_DEFAULTTOPRIMARY)` + `GetMonitorInfoW` + `GetDpiForMonitor(MDT_EFFECTIVE_DPI)`，后者走 `EnumDisplayMonitors` + 同一套 `to_display()`；同一颗显示器因此 id（HMONITOR 句柄值）、name（`\\.\DISPLAYn`）、`bounds` / `work_area`（物理像素）与 `scale_factor` 逐字段一致。两条查询入口都在读取前先调幂等的 `enable_dpi_awareness()`（未感知进程的 `GetDpiForMonitor` / `GetMonitorInfoW` 被系统按 96 DPI 虚拟化，读到的 scale 恒 1.0，「建窗前的逻辑尺寸换算」会整体偏一个 scale 倍）。`scale_factor` = 有效 DPI / 96（96 = 1.0，144 = 1.5）；`bounds` / `work_area` 是物理像素，跨 DPI 稳定。仅当枚举不到显示器（无头/构造期）时 `primary_display()` 退回合成默认屏（`id < 0`、1920×1080、scale 1.0），调用方据 `id` 区分。`WindowOptions::size` 是**逻辑 dp**，各后端建窗时按落位显示器的 scale 换算成物理像素（Win32/D3D11 由 `Win32Host` 的 `to_physical`，GLFW 由 `glfw_px_from_dp`）。

**已知后端限制（多窗口）**

- **Wasm**：**已落地（多窗口事件路由）**——键盘/resize 走「document/window 级单一分发器」：键盘按当前焦点 Surface 路由（鼠标按下/`focus_window()`/新建窗口均接管路由，焦点窗口销毁回落到存活实例），resize 广播全部实例各自刷新 CSS 尺寸（经 `Window::size()` 帧环检测触发重排）。可打印字符键在 KeyDown 的 `KeyEvent` 之外**另发** `TextInputEvent`（`key` 名折算，与 X11 路同口径；`keyCode` 数字码与库 `KeyCode` 枚举错位，不得直填）。
  - **已落地（z 序与页面标题）**：
    - `raise()` = 把本 canvas `appendChild` 到其父节点末子位。浏览器没有 z 序 API，**DOM 顺序即层叠顺序**（同 `z-index` 下末位压前位），故移动节点就是置顶。同一元素 `appendChild` 是**移动**而非重建——节点身份保留，已注册的鼠标回调、Canvas 2D 上下文与按 canvas id 索引的 ARIA 镜像容器全部随迁不失效，无需重注册。不改变激活状态（与基类契约一致）。
    - `document.title` 是**页面单值**而每窗口各有一份标题，故按桌面口径折算为「焦点窗口的标题即页面标题」：`set_title` 先写本窗口缓存（`title()` 为多窗口只读观测口），仅当自己是焦点窗口时才落 DOM；非焦点窗口改名只进缓存。焦点**易主即重播**缓存，接管点共四处（构造即接管、`focus_window()`、鼠标按下、焦点窗口析构回落），共用 `take_focus()` 收口以防漏其一。从未声明过标题的窗口**不动** DOM（页面标题可能归宿主），`set_title("")` 属显式声明则如实写空。
    - ⚠️ **一处如实申报的契约偏差**：基类 `focus_window()` 的桌面语义是「置顶 + 取键盘焦点」，Wasm **只做后者**。「置顶」在此只能靠改写宿主 DOM 顺序实现，隐式重排别人家的节点属越权（正常流下画布会换位跳动），故层序变更只在宿主显式调 `raise()` 时发生。
  - 真机验收：`tools/verify/wasm_multiwin_live_probe.cpp` + 页面壳 `wasm_multiwin_shell.html` + CDP 驱动 `tools/verify/wasm_multiwin_cdp_drive.mjs`（从仓库根 `node tools/verify/wasm_multiwin_cdp_drive.mjs`，起本地 http 服务承载 wasm（`file://` 拒绝流式编译）并派发真实点击/按键/`Browser.setWindowBounds`，十项判据全绿即退出码 0）：初始路由 / 双向切换 / 字符落字 / Enter 提交 / 反向不污染 / resize 广播 / 还原，加 z 序两判据（`raise` 前后 **DOM 末位**与**交叠区 `elementFromPoint` 命中者**双证同步——只看字符串可被 z-index 作弊，故两路都要变）与标题四判据（非焦点改名不上页 / `focus_window()` 易主重播 / `raise` 不改标题 / 关窗后标题 = 新焦点窗口缓存即无幽灵标题）。探针的三个观测通道分工即契约：`window.__mwState` 由 Wasm 每帧发布状态，`window.__mwCmd` 由驱动 JS 注入命令（`raise*`/`focus*`/`titleX:<t>`/`closeB`），`document.title` **只测不发**——它正是被测对象，探针自发布会让标题判据自证。
- **X11 / Wayland**：无全局窗口枚举能力，`raise` / `focus_window` 为尽力而为；等待通道是 per-surface 的，帧循环对这类后端施加 8ms 等待上限（见「统一帧循环」）。

**跨窗通信**

- **共享状态** → 多窗口共用同一份 `State<S>` 句柄即可：句柄按值抄给各窗口的控件（展示属性经只读降级）或 `effect`，同一来源向所有订阅者逐处刷新，**无需新 API**。
- **一次性通知 / 命令** → `Application::bus()`（`WindowEventBus`）：`post<T>(payload, from)` 类型化发布，`on<T>(cb, filter_from)` 订阅（返回 RAII `Subscription`，析构自动取消；`filter_from` 用于点对点来源过滤）。
- 语义：主线程**同步扇出**（与 `Application` 的同步事件派发一致）；遍历前拷贝订阅列表，订阅者可在回调内安全新增 / 取消订阅；订阅句柄内部持有共享状态，**总线先析构、句柄后析构**也安全。

**窗口几何持久化**

> 本节续见：[02-application-scene-3.md](02-application-scene-3.md)
