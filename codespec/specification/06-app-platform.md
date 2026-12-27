# 应用、窗口与平台（app / window / platform / preferences / storage / perf）

> 覆盖 `include/aurora/app/`（20 个头）、`window/`（21 个头）、`preferences/`、`storage/`、`perf/`、`debug/` 与后端 `Surface`（后端清单见 [`03-layout-render.md`](03-layout-render.md) §8.5）。
> 本文件是应用驱动、帧循环、窗口生命周期、定时任务、平台 Shell、持久化与性能观测的**唯一权威**。

---

## 1 模块范围

| 关注点 | 头文件 |
|:---|:---|
| 应用驱动与场景 | `app/application.h`、`app/scene.h`、`app/display.h` |
| 定时 | `app/scheduler.h`、`widget/timer.h` |
| 校验 | `app/validate.h`、`app/validate_ui.h` |
| 平台 Shell | `app/clipboard.h`、`app/file_dialog.h`、`app/system_tray.h`、`app/menu.h`、`app/shortcuts.h` |
| 性能可视化 | `app/perf_overlay.h`、`perf/` |
| 工具链集成 | `app/generate_ui.h`、`app/hot_reload.h` |
| 窗口与后端 | `window/` |
| 偏好持久化 | `preferences/preferences.h` |
| 存储抽象 | `storage/`（8 个头） |
| 调试门面 | `debug/` |

---

## 2 Application 与 Scene

### 2.1 构造形态

`Application` 的构造形态**不随后端数量增长**：

| 构造 | 说明 |
|:---|:---|
| `Application(Scene, unique_ptr<Window>, WindowOptions)` | 接受 `create_window(XxxOptions)` 产出的已组装 `Window`；`max_frames` 等运行期参数由 `WindowOptions` 透传；内部把该 `Window` 登记为**主窗口宿主**（`WindowHost`） |
| `Application(Scene, unique_ptr<Surface>, WindowOptions)` | 注入自定义 `Surface`，内部同样经 `create_window` 组装 `Window` 后登记宿主 |
| `Application(Scene, w, h)` | 无头便捷构造，**登记一个没有 OS 窗口的宿主**，仅用于 `render_to_png` 与程序化派发 |

三个构造共用私有 `register_host` 接线：创建 `WindowHost`、绑定后端事件与窗口级可见性/几何态上报、安装应用级快捷键前置拦截，并把首个登记的宿主指定为主窗口（多窗口见 §2.4）。

### 2.2 主要接口

| 成员 | 说明 |
|:---|:---|
| `run()` | 启动帧循环：pump → 派发 → `tick`（动画 / 定时任务推进）→ `present_root` |
| `set_on_frame(cb)` | 注入每帧自定义逻辑，在 `present_root` 之前调用 |
| `set_overlay(shared_ptr<Widget>)` | 注入独立于控件树的 HUD 叠加层（典型 `PerfOverlay`），由 `Window::present_root` 在 tree paint 之后、present 之前合成。叠加层渲染到独立离屏缓冲、按 `Window::HUD_REFRESH_MS`（500ms）重绘自身，不触发整树重绘；**且叠加层可见时帧循环在空闲期也按时唤醒**（仅刷 HUD、不重排不重绘树），读数不会停在上一次活跃时的值上 |
| `dispatch_*` / `tick` / `render_to_png(path)` | 程序化派发与离屏渲染 |
| `window_state()` / `window_mode()` | 只读句柄 `ReadOnlyState<WindowState>` / `ReadOnlyState<WindowMode>`（在 `effect` / `computed` 内读取自动订阅刷新） |
| `set_on_window_state(cb)` / `set_on_window_mode(cb)` | 命令式回调 |
| `os_color_scheme_state()` | 只读句柄 `ReadOnlyState<ColorScheme>`：OS 明暗偏好的应用级当前档，**跨全部宿主聚合去重**（口径见 §6.2） |
| `set_on_os_color_scheme(cb)` / `refresh_os_color_scheme()` | OS 明暗偏好的命令式回调（同值不触发）/ 显式 seed（现读一次系统偏好写入 State，幂等） |
| `scheduler()` | 取应用级 `Scheduler` |
| `animator()` | 取应用级 `Animator &`，由 `run()` 每帧按 `dt` 驱动，供注册动画控制器 |
| `audio()` / `audio_shared()` | 应用级默认音频上下文（**惰性创建**，`media/audio.h` 图，[`03-layout-render.md`](03-layout-render.md) §9.4）：首次调用构造 `AudioContext` 并启动内置设备后端，未编译/启动失败自动静默模式；典型接线 `player.set_audio_context(app.audio_shared())` |
| `set_strict_mode(StrictMode)` / `strict_mode()` | 严格模式设置器与**无参**取值器（[`01-core.md`](01-core.md) §4.3）。Application **没有**带参的 `strict_mode(StrictMode)` 形式；带参链式方法属 `App` 构建器（§4），其 `run()` 内部经 `set_strict_mode` 套用到 `Application` |

### 2.3 Scene

`Scene`（`app/scene.h`）是场景快照。

- `Scene::serialize()`：**无参**，返回 `std::string`，把当前 UI 树序列化为 JSON 结构。
- `Scene::serialize_widget(const Widget&, std::string&)`：内部递归辅助。
- `Scene::render_to_png(path, width, height)`：无头离屏渲染（[`03-layout-render.md`](03-layout-render.md) §8.4）。

序列化输出的形态与补丁协议见 [`08-tooling.md`](08-tooling.md)。

### 2.4 多窗口

一个 `Application` 可同时驱动多个窗口。每个窗口是一个 **`WindowHost`**（`app/window_host.h`）：一个完整可运行单元。

| 归属 | 内容 |
|:---|:---|
| `WindowHost`（逐窗口） | `Window`（**可为 nullptr**）、`Scene`、`FocusManager`、`EventDispatcher`/`TouchDispatcher` 捕获表、帧统计 `FrameStats`、窗口角色 `WindowRole` |
| `Application`（应用级共享） | `Animator`、`Scheduler`、`ShortcutRegistry`、`CommandRegistry`、跨线程回投队列、**统一帧循环** |

- **隔离语义**：焦点与指针/触控捕获**不跨窗口**，事件只在其所属宿主的作用域内派发；脏区、HUD 叠加层、窗口状态快照（`WindowState`/`WindowMode`）均为逐窗口状态。
- **共享语义**：`Animator`/`Scheduler` 每帧只推进一次（`dt` 唯一）；快捷键与命令注册表跨窗口一致（经宿主键盘前置拦截器注入）。
- **无头宿主**：`Window` 可为 nullptr，把「有/无窗口」统一成一条代码路径（无头构造即登记无窗宿主）。
- **位置类事件的派发根与坐标口径**：鼠标/滚轮/触控/文件拖放/程序化指针以 `Window` 的整窗下沉壳（`Window::hit_root()`，`detail::ContentInsetRoot`）为命中与派发起点，事件坐标为**整幅表面逻辑坐标**（与 `content_inset()` 同域）；下沉平移与绘制共用壳的 `PaddingEdges` 修饰，命中/绘制零漂移（[`07-environment-modifier.md`](07-environment-modifier.md) §3.1）。无头宿主或首个 `present_root` 之前（壳未收养应用根，`hit_root_ready()` 为 false）回退场景根——后者与历史「先派发后渲染」语义等价。键盘/文本/IME 组合事件不经命中链，恒走场景根。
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

| 接口 | 说明 |
|:---|:---|
| `WindowOptions::persist_id` | 几何持久化键（空 = 不持久化），多个窗口用不同键区分 |
| `Application::set_window_geometry_store(prefs)` | 指定 `Preferences` 存储；会对**已登记**窗口补做恢复（主窗口在构造期即已登记） |
| `WindowGeometry{origin, size, mode, display_id}` | 坐标与尺寸为**屏幕物理像素**（与 `app::Display` 同源）——只有物理坐标跨 DPI 稳定；恢复时按当前 `scale_factor` 折回逻辑 dp。**该 `scale_factor` 与宿主内 dp ↔ 物理换算同源**（Win32 侧已收敛为 `Impl::scale` 单点真值，`scale_factor()` 读之；见 `03-layout-render.md` DPI 感知条）。**Linux 三后端的缩放变化上报均已接线**：GLFW 走 `glfwSetWindowContentScaleCallback`（`glfw_surface.cpp` 的 `on_content_scale`）、Wayland 在 `wl_surface.enter/leave` 后遍历 `entered` outputs 重算并上报（`wayland_surface.cpp` 的 `refresh_scale`）、X11 在根窗口 `RESOURCE_MANAGER`（`Xft.dpi` 所在）的 `PropertyNotify` 上重读并上报（`x11_surface.cpp`）。故改系统缩放后 `scale_factor` 会自动更新、持久化恢复按新值折算；跨屏切换能否自动跟随取决于桌面是否同步改写该资源（X11）或更新 output scale（Wayland） |
| `save_window_geometry` / `load_window_geometry` | 读写；另有 `Preferences::Group` 重载用于**窗口组**：`prefs.group("windows")` + 各窗口键 |
| `is_window_geometry_usable(g, displays)` | 判据：尺寸为正，且与某显示器工作区**有交集**（部分越界算可用，多屏拼接/任务栏遮挡下不应拒绝恢复） |

- **时机**：窗口**打开时自动恢复**（`register_host` 与 `set_window_geometry_store` 两处入口）、**关闭时自动保存**（帧末回收阶段的收集步骤——包含因「保留最后一个宿主」而未真正销毁的单窗口场景，否则「关掉唯一窗口后下次启动恢复」永不生效；`WindowHost::geometry_saved()` 保证只写一次）。
- **兜底**：键缺失 / JSON 格式错误 / 几何不可用（显示器被拔除、分辨率变小导致完全落在屏外）→ 一律回退默认布局。**格式错误与不可用分两类 WARN**，便于区分「存储被破坏」与「显示器变了」。
- 本类不做隐式 I/O：落盘由调用方 `Preferences::flush()` 决定。

**几何态恢复（写读对称的消费点）**

保存腿（`capture_host_geometry`）取 `Window::window_mode()` 入快照、序列化腿（`window_geometry_to_json`）把 `mode` 写成六键之一、反序列化腿（`window_geometry_from_json`）对越界 `mode` 判格式错误——唯独恢复腿（`apply_host_geometry`）只下发位置与尺寸，`g.mode` 自引入起无人消费。「写了不读」比「不写」更有害：最大化 / 全屏那一档重启回不到那一档，而落盘文件里那一格白纸黑字，读者会以为功能存在（误导面与不一致面同时成立）。恢复腿现补上这条消费点：按 `WindowGeometry::mode` 经幂等原语 `Surface::set_window_mode` 追回几何态。

| 成员 | 说明 |
|:---|:---|
| `Surface::set_window_mode(WindowMode)`（virtual，默认空实现） | **目标态语义**的幂等原语：直达 `m` 所指档位，不做切换翻转。与既有 `minimize` / `toggle_maximize` / `set_fullscreen` 三枚**切换语义**原语互补——恢复时窗口通常恰是 `Normal`，切换原语「读当前态再补一次翻转」的次序在异步 WM 下不可靠，且无法表达 `Maximized → FullScreen` 这类直设目标态 |
| 兼容性 | 新槽**追加在虚函数段表尾**（`set_fullscreen` 之后）：既有槽位序号不变；ABI 面仅新增一槽（**需全量重编**），默认空实现保证**源码兼容**（自定义 `Surface` 派生类零改即可编译） |
| 上报链 | 覆写方经既有 `notify_window_mode` 上报，使 `Window::window_mode()` 快照、`Application::window_mode()` State 与 `set_on_window_mode` 回调同链同步；异步后端（Wayland configure / Win32 `WM_SIZE` / GLFW 回调）可只发请求、随后定档上报 |

**三条口径**：

| 落盘 `mode` | 恢复行为 |
|:---|:---|
| `Normal` | `set_size` + `set_position`（现行为逐位保留；物理像素按当前 `scale_factor` 折回逻辑 dp）。X11 已真实下发（`XResizeWindow` / `XMoveWindow`）；Wayland 的尺寸经 xdg_toplevel 的 min/max 约束提议、由 configure 决定是否采纳，位置在协议层不可设；Win32 / GLFW 早已实现 |
| `Maximized` / `FullScreen` | **只追几何态，位置与尺寸都不下发**——那两档的位置由 OS / compositor 摆放，下发既无意义也可能触发多余的 `SetWindowPos` / configure |
| `Minimized` | **恢复为 `Normal`** 并留一条 INFO。理由有二：启动即看不见（应用看起来没启动）；且 `WindowMode::Minimized` 与 `WindowState::Hidden` 耦合，而恢复腿没有设置 `WindowState` 的通道（`Window::set_window_state` 同样只是快照），硬恢复会制造「快照说最小化、可见性说可见」的分裂。用 INFO 而非 WARN：用户最小化是合法操作，不是异常 |

**降级拆两件事**（几何不可用与显示器不在是两条独立路径）：

- **几何不可用**（屏外 / 尺寸非正）：既有宽松判定（`is_window_geometry_usable` 只看「尺寸为正 + 与某显示器工作区有交集」，**完全不看 `display_id`**）→ `load` 回 `nullopt` + WARN（`stored window geometry is off-screen; falling back to default (key=<k>)`）→ `apply` 不执行 → mode 天然保持默认 `Normal`，不留「默认尺寸 + 非默认几何态」的脏态。
- **`display_id` 指向的显示器已不在**：恢复腿补判（宽松判定不看该字段，故此处补）——**不拒绝恢复**（与「部分越界不拒」同精神：物理坐标相交就摆得回），但 mode 归 `Normal` + WARN（`stored window display is gone; restoring as Normal (key=<k>)`）。`display_id < 0`（未声明，非 Win32 后端恒 -1）不参与判定；该降级在 Linux 真机与无头面结构性不可触发，由单测直接构造 `WindowGeometry` 喂 `load` 路径覆盖。

**两条日志**（tag 均为 `"app"`，`<k>` 为持久化键）：`Minimized` → `Normal` 为 **INFO**（`stored window mode is Minimized; restoring as Normal (key=<k>)`）；显示器不在降级为 **WARN**（`stored window display is gone; restoring as Normal (key=<k>)`）。

**各后端分工**：

| 后端 | `set_window_mode` 实现 | 真机状态 |
|:---|:---|:---|
| Wayland | `xdg_toplevel` 的 set/unset_maximized 与 set/unset_fullscreen 按目标态组合（`Normal` 只拆当前已挂的态）；实现内立即 `notify_window_mode`，稍后到达的 configure 以相同值幂等收敛（本地态仍由 configure 单独驱动） | 真实现 |
| X11 | EWMH `_NET_WM_STATE` **ADD / REMOVE 目标态** ClientMessage——CSD 三钮原 `_NET_WM_STATE_TOGGLE` 切换语义已一并重构为按本地 mode 快照算目标态；`Minimized` 走 `XIconifyWindow`；属性通告到达后经既有路径更新并上报。三枚公共切换槽均已覆写：`minimize` 转发 `set_window_mode(Minimized)`、`toggle_maximize` 按本地 mode 快照算目标态、`set_fullscreen` 转发同源（能力位口径见 §5） | 真实现 |
| Win32 | `SC_RESTORE` / `SC_MAXIMIZE` / `SC_MINIMIZE` 经窗口过程（与用户走系统菜单同路径），`WM_SIZE` 回来定档上报。注意这是**宿主方法**：公共槽由 `Win32Surface` 覆写转发（`minimize` → `SC_MINIMIZE`；`toggle_maximize` 以 OS 实值 `IsZoomed` 判档；`set_window_mode` 原样转发；`set_fullscreen` 转发 `Win32Host::set_fullscreen` 做 borderless 全屏——monitor 枚举 + 还原几何 + `WM_SIZE` 定档上报） | 真实现 |
| D3D11 | 同一 `Win32Host` 宿主，`D3D11Surface` 四枚公共槽内联转发与 `Win32Surface` 逐字同口径（此前落基类 no-op，已补） | 真实现 |
| GLFW | `glfwRestoreWindow` / `glfwMaximizeWindow` / `glfwIconifyWindow`，回调回来定档上报。三枚公共切换槽均已覆写：`minimize` 转发 `glfwIconifyWindow`、`toggle_maximize` 按 `Impl::maximized` 走 `glfwMaximizeWindow` / `glfwRestoreWindow`（请求语义 + 回调定档）、`set_fullscreen` 走 borderless 铺满所在显示器（存/还原几何与装饰态、不改视频模式） | 真实现 |
| Headless | 记录目标态 + `notify_window_mode` 同步上报：无 OS 语义、零副作用、可断言（无头几何恢复用例的观测面） | 真实现（测试 seam） |
| macOS | `toggleFullScreen:` / `miniaturize:` / `deminiaturize:` / `zoom:` 按目标态组合（先读 `styleMask` 全屏位、`isMiniaturized`、`isZoomed` 再补差额）；立即按目标档 `notify_window_mode`，AppKit 的异步过渡完成后由窗口委托按真实态校正 | 真实现 |

- **转发装饰器**：`WgpuWaylandSurface` / `WgpuMacOSSurface` 逐方法转发 `host_`，本原语已补转发（不补则该后端静默失效）。
- **无头 seam 行为**：`mode != Normal` 时同样安全 no-op、不报错，也不会让宿主被判为几何不可用（否则既有无头几何用例会因几何「不可用」转红）。

**与关闭闸门的交互**：几何保存点在 `reap_closed` 收集步、只对 `should_close()==true` 的宿主执行并打 `geometry_saved_` 一次性闩 ⇒ 关闭被否决的宿主不进收集步、不写快照、不打闩，下次真关时以最新几何落盘——「否决不写、下次真关写最新」由现有结构天然满足，闩语义无需放宽。

**恢复时刻的可信性**：恢复发生在 `register_host` 尾部（首帧之前），该时刻 `scale_factor` 在各后端已可信（Win32 建窗期定稿、X11 构造期读 Xft.dpi、Wayland 两次 roundtrip 后 `wl_output` scale 已到、GLFW 即时查询、Headless 恒 1.0）。缩放上报本身也已全部接线（GLFW `on_content_scale` / Wayland `refresh_scale` / X11 根窗口 `RESOURCE_MANAGER` 的 `PropertyNotify`），故运行期改缩放后 `scale_factor` 会跟随更新。但「缩放上报」与「几何恢复」仍是**两个独立偏差**：前者证明 DPI 变化被感知，后者证明位置/尺寸真的下发到窗口，真机读数不得混为一个。

**Linux 几何 setter 现状**：X11 的 `set_size` / `set_position` / `position()` 已实现（尺寸按本后端 `scale` 真值点换算、位置为屏幕物理像素；真机验收见 `tools/verify/x11_geometry_live_probe.cpp`）。Wayland 的 `set_size` 已实现为**约束提议**（把 xdg_toplevel 的 min/max 同时收窄到目标内容尺寸，configure 到达后立即还原样式约束；入参为整窗尺寸，内部扣除 CSD 阴影边距；真机验收见 `tools/verify/wayland_geometry_live_probe.cpp`），最终尺寸由合成器决定；`set_position` 在协议层由 compositor 控制、client 不可设（显式 no-op，`position()` 保持 `(0,0)`）。几何恢复与 mode 恢复是两个独立偏差，真机读数须分开记。

**GPU 上屏面的窗口模式转发现状**：`WgpuWin32Surface` / `WgpuX11Surface` / `WgpuMacOSSurface` 的窗口模式四槽（`minimize` / `toggle_maximize` / `set_fullscreen` / `set_window_mode`）已逐槽转发内嵌宿主，与 `WgpuWaylandSurface` / `D3D11Surface` 同族对齐——本层只换上屏路径，不复制 OS 逻辑。X11 宿主已覆写拖拽两槽（`begin_window_move` / `begin_window_resize`，经 EWMH `_NET_WM_MOVERESIZE`），GPU 面经宿主自动继承该能力。能力位按宿主 `SurfaceKind` 置位（`SurfaceKind` 无独立 wgpu 项），Win32 / X11 / macOS 宿主的 `runtime_window_mode` / `runtime_fullscreen` 已为 true，调用方无需为新路径变更降级判断。真机几何往返仍须按各宿主探针验收，本条不声称已实测。

**已知缺口（均不在本批，不得暗示已修）**：

- Wayland 的 `set_position` 在协议层不可设（见上条「Linux 几何 setter 现状」）——Wayland 上位置恢复仍是 no-op；尺寸恢复是**提议**语义（合成器可拒绝），真机读数须区分「提议已送达」与「确实按目标尺寸落地」；
- 应用级 `window_mode()` State 只聚合主窗（`register_host` 的 mode sink 仅在宿主即主窗时转发）：既有口径、非本批引入，仅在 §6.2 补记，行为不改。副窗几何态并非不可观测——各窗自己的 `Window::window_mode()`（`window_host(id)->window()->window_mode()`）逐窗可读，命令式 `set_on_window_mode` 与应用级 State 则刻意只投影主窗（与 OS 明暗偏好「聚合全部宿主」的进程级事实口径不同，见 [`application.h`](../../include/aurora/app/application.h) 的 `os_color_scheme_state()` 契约）；若改成逐宿主覆盖，多窗不同档时应用级 State 会随后上报者抖动，属对外语义变更，需另立提案定口径。

**统一帧循环**（`Application::run`，不再委托 `Window::run`）：

```
drain_posted → pump_all_once → on_frame → 逐宿主 tick → 共享 anim/sched tick → 逐宿主 render_frame → reap_closed → pump_deferred_work → wait_once
```

- **pump 一次还是 N 次**：由 `Surface::pumps_thread_queue()` 决定。Win32（`PeekMessage(nullptr,…)`）与 GLFW（`glfwPollEvents()`）是线程/进程级共享队列，一次 pump 即抽干全部窗口消息并按 HWND 路由，故每帧只 pump 一次；X11/Wayland/Wasm 为 per-surface 队列，逐个 pump。
- **等待聚合**：每帧只等待一次，取各宿主 `decide_wait` 与最近超时看守期限的**最小正值**（任一为 `0` 则不等待；全为「无限」才无限等待）。优先交由 `waits_thread_queue()==true` 的后端（Win32/GLFW）执行；无此类后端时（X11/Wayland）封顶 8ms 轮询，避免其余窗口饥饿。
- **回收时机**：`reap_closed()` 在**帧末**执行（不在事件派发栈内销毁宿主），并保留最后一个宿主，使 `scene()`/`window()` 等访问器在 `run()` 结束后仍可用。
- **帧尾兜底推进 `pump_deferred_work()`**（`reap_closed` 之后、`wait_once` 之前）：排空 deferred `ThreadPool` 队列 + 扫描 `with_timeout` 到期看守。**两步同挂帧循环而非上屏路径**是刻意的——空闲帧被脏区决策整段跳过就没有 `present()`，挂那里等于把续体与超时一起饿死（同 WASM ARIA 桥自驱拍的教训）。有后台线程的构建下二者恒为空操作。
- **跨线程回投**：`Application::loop_begin` 领取进程级唯一队列的前台租约（`MainQueue::on_duty`，唤醒体 `request_wake_all` 唤醒**全部**窗口的等待通道，避免回投工作只唤醒其中一个窗口而延迟执行）；帧首 `drain_posted` 以 `take_batch` 排水。队列、值班与两相失败契约见 [`01-core.md`](01-core.md) §8.2。

**帧统计归属**：单窗口刻意保留写入进程级单例 `FrameStats::instance()`（既有 `PerfOverlay`、基准工具与性能集成测试直读之，行为零变化）；登记第二个窗口起，各宿主切到自有实例（`WindowHost::own_frame_stats()`）。`PerfOverlay` 经 `Application::set_overlay` 自动绑定到主窗口统计，其他窗口的叠加层请显式 `bind_frame_stats(&host->frame_stats())`。

---

## 3 Window 与帧循环

### 3.1 帧循环

帧循环由 **`Application::run()` 统一驱动**（多窗口语义见 §2.4）：每帧 pump 平台事件 → 集中排空异步结果（通知激活 / 热键命中 / 系统拖放终结与在途读取，见下）→ 集中派发 → `tick` → 逐窗口 `present_root`（脏区决策）→ `present()`。**`Window` 不再自带帧循环**：`Window::run`、其自带 `RunQueue`、`next_wait_ms_` / `set_next_wait(double)` 已随进程级唯一队列的引入而删除；单窗口低阶调用方（demo、集成与单测）同样迁移到 `Application` 驱动，不再存在两套帧序。所有构建、事件、重绘都在 UI 线程（单线程 UI，见 [`01-core.md`](01-core.md) §8.1）。

**实现落位**：`window.h` 仅保留 `Window` 声明与文档，帧管线非模板成员（`present_root` / `evaluate_dirty_plan` / `run_layout` / `run_paint` / HUD 合成 / GPU 帧路径）与私有 `detail::ContentInsetRoot` 定义落在 `src/aurora/window/window.cpp`；`surface.h` 的 `HeadlessSurface` 成员落在 `src/aurora/window/headless_surface.cpp`，`Surface::wait_events` / `save_snapshot` 默认实现落在 `src/aurora/window/surface_defaults.cpp`（公共头不引入 `<thread>` 与 `render/png.h`）。

> `Application` 的帧序是唯一驱动面：`Widget::tick`（长按阈值、甩动惯性、`VideoPlayer` 播放时钟等每帧计时）与 `system_drag::pump_reads()` 都在其中，迁移后的低阶调用方无需再自行补这两步。`examples/demos/demo_common.h` 的 `run_demo` 已按 `Application` 驱动接线。值班租约的领取 / 归还时序见 §3.3。

**控件的每帧计时去留**：`Widget::tick_gestures` 经 `needs_gesture_tick_` 向帧循环申领「下一帧仍唤醒」，三条独立驱动任一在途即持续申领——收位滑动（`ScrollGlide`）、拖入滚边（`DragAutoScroll`）、Overlay 滚动条保持窗口（滚轮 / 程序化滚动后 1 秒保持，`LazyRow` 本次补齐该入口以承载）；三者都空闲才摘帧计时、回到 §3.3 的零开销 idle 口径。内核不自读时钟、时间戳由帧首 `now` 注入，故宿主可冻结 / 快进验证（见 [`05-event-navigation.md`](05-event-navigation.md) §5.2）。

**异步结果排空点（帧内兑现通则）**：三类异步结果在同一时点集中排空——平台事件抽取之后、`on_frame` 回调之前：通知激活（`NotificationCenter::pump_events()`）、热键命中（`OsHotkeyRegistry::drain_pending()`）、系统拖放的终结回调与在途读取（`system_drag::pump_reads()`，契约见 §8.9）。通则：**异步结果在帧内排空兑现、不在平台消息泵内同步回调**——回调可能重建页面 / 触发重排，在消息泵内重入会把布局与绘制切到半途的状态（热键与通知激活两条既有路径同此，本批把系统拖放并入同一时点）。宿主不调用对应排空入口 ⇒ 回调不到，库**不谎报**成功（与 `NotificationCenter` 既有口径一致）。⚠ **自拼帧循环不含这一步**：不经 `Application::run` 而自行驱动的低阶循环若承载拖出会话或 `read_async` 在途读取，须每帧自行调用 `system_drag::pump_reads()`（无在途项时近零开销），否则终态与读取结果永远不到；`Application::run` 已含此步。

### 3.2 脏区追踪（默认开启）

`Window::present_root` 按「绘制脏 `DirtyRegionTracker` / 布局脏 `layout_dirty_` / 待重排边界 `dirty_boundaries_` / 尺寸变化 / 根变化」五要素决策本帧：

| 情况 | 行为 |
|:---|:---|
| 五者全否且 HUD 叠加层未到期 | **整帧跳过**（idle 零开销，上帧画面仍有效，返回 `true` 不重绘） |
| 五者全否但 HUD 叠加层到期（软件路径） | **HUD-only 帧**：不重排不重绘树，只把新 HUD 合成到保留的主缓冲再全量上屏；仍记 idle（见下） |
| 仅绘制脏（文本选区高亮、主题切换、局部 `State` 文本变更） | **跳过整树 `layout`**，复用已缓存 `Node` 几何直接 `paint` |
| 仅待重排边界（边界子树内的数据变更） | **只重排脏 boundary 子树**（`relayout_boundary_widget`，约束取 `cached_constraints()`；未脏后代靠布局缓存短路），随后整帧重绘 |
| 布局脏或尺寸变化 | `layout + paint` |
| 根变化（`Navigator` 切换页面、`run_demo` 换树） | 强制整体重绘，避免停留旧页面 |

- `mark_needs_layout()` 置「布局脏 + 绘制脏」，`mark_needs_paint()` 仅置「绘制脏」。根控件上安装的脏汇聚点按 `is_relayout_boundary()` 分流：**边界**登记到 `dirty_boundaries_`（只作局部重排，不置根脏），**非边界**置 `layout_dirty_`（整树重排）。
- **待重排边界必须与绘制脏分开记账**：边界重排请求的脏矩形来自 `Widget::dirty_bounds()`，而 `DirtyRegionTracker::mark()` 会忽略空盒（零尺寸、被裁到视口外的控件）。于是「有布局脏、无绘制脏」是合法状态，`has_pending_dirty()` 与 §3.3 的 idle 判定都必须把 `dirty_boundaries_` 计入——漏判即把这次重排当成空闲帧丢弃，控件内容要等下一次无关交互才刷新（表现为「状态栏计数已变、列表还是旧行」）。
- **HUD-only 帧是「整帧跳过」的唯一例外**：叠加层可见且到期时，帧循环唤醒一帧只刷 HUD，否则脏决策会在 HUD 合成段之前直接 `return`，屏幕上的读数永久停在最后一次活跃帧上（详见 [`../ARCHITECTURE.md`](../ARCHITECTURE.md) §10.2）。该帧**仍记 idle**（未渲染树 ⇒ 不进 FPS / 帧时间统计，避免 HUD 用自己的刷新抬高它自己显示的帧率），并由 `WindowHost::decide_wait` 把 `Window::hud_refresh_due_ms()` 并入唤醒截止时间，使其固定在约 2Hz 而非退化成忙轮询。GPU 帧路径的软件缓冲只有底色（控件像素在 GPU 侧），裸 `present()` 会上屏一屏空白，故该路径标全脏、退回完整重渲染。
- `Widget::on_dirty` 是控件**自身**挂载的 `std::function<void(bool)>` 回调（`true` = 含布局脏），用于直接持有某控件、单独观察其标脏的场景；它**不参与树级脏传播**。`install_dirty_sink` 仅在控件树**根节点**安装**单一** `on_subtree_dirty`（`void(Widget &, bool)`）汇聚点，而非逐节点整树接线。
- `enable_dirty_tracking(bool)` 可关闭，回到每帧全量重绘的历史行为；`force_full_redraw()` 供动画 / 视频 / 定时器持续重绘或外部环境突变时强制下一帧全绘。
- **首帧 `first_frame_ = true` 强制全绘**；重新挂载 / 根变化时自动 `mount` 接线响应式订阅，使 `State` 与修饰变更能标脏重绘。

**仅绘制脏帧的处理**：跳过 `begin_frame` 保留上帧帧缓冲（部分后端的 `begin_frame` 会清零整帧，直接 begin 会使裁剪外黑屏），先 `Painter::clear_rect(merged_bounds)` 把脏矩形并界重置为新帧零基底，再 `push_clip(merged_bounds)` 裁剪重绘。裁剪内从零基底按原序重新合成、裁剪外沿用上帧像素，两侧均与整帧重绘**逐位一致**。`install_dirty_sink` 回调标记控件本次标脏应覆盖的绝对几何（`Widget::dirty_bounds()` = 最近一次 `paint` 的自身盒 ∪ 画在盒外的装饰），使裁剪命中精确区域。

- **为何不是 `paint_bounds()`**：基类统一焦点环刻意画在控件盒**外** 2–4 dp（见 [`05-event-navigation.md`](05-event-navigation.md) §4.4）。只按自身盒标脏会让该环带落在裁剪之外，两个方向同时出错：获焦帧环画不上屏（偶发靠同帧其它控件的脏区扩张才出现），失焦、焦点到达方式变更（键盘有环 → 指针点击隐环）或尺寸变化帧上一帧的环无人重绘而残留成「盒外一圈环色」。外扩判据与绘制分支共用 `Widget::focus_ring_shown()`，另加「上一帧画过环」（`painted_focus_ring_`）保证消除方向也进裁剪。
- **第二条汇聚路径**：`Scroll::on_descendant_dirty` 把后代的 `dirty_bounds()`（内容坐标系）并入离屏缓冲脏带，同一契约；漏了会把残留固化在离屏缓冲里随视口反复上屏。

**系统重绘请求驱动的帧不得只跳过**：由 `set_present_request` 回调（Win32 `WM_PAINT` / `WM_SIZE`）驱动的 `present_root`，即便脏追踪判定跳帧，也必须 `set_present_dirty({})` 后 `present()` 全量 blit 重新上屏——帧缓冲内容仍有效但窗口表面已被 OS 置无效（典型：**最小化还原**后为类背景刷底色，若只跳过则白屏；遮挡揭开同理）。普通 idle 帧不受影响，仍零上屏。

**脏矩形数量上限**：`DirtyRegionTracker` 累积的矩形数超过上限时整帧标脏（`mark_all()`），避免矩形数无界增长导致裁剪与遍历成本反超收益。默认 `DirtyRegionTracker::AURORA_MAX_RECTS == 16`，可调接口 `max_rects()` / `set_max_rects(std::size_t)`。**改变该值只影响合并时机与性能，不影响像素结果。**

### 3.3 事件驱动帧节流

`Application::run` 采用「事件驱动 + 帧节流」：静态界面空闲时不忙轮询，CPU 占用趋近 0。

**决策纯函数**：

```cpp
compute_wait_timeout(has_dirty, anim_active, next_deadline_ms, frame_budget_ms, elapsed_ms, backend_paced) -> double
```

返回毫秒：`<0` 无限等待 / `0` 不等 / `>0` 等待时长。

**`Surface` 扩展**：

| 方法 | 说明 |
|:---|:---|
| `wait_events(double timeout_ms)` | 阻塞到事件或超时；默认限频 sleep，`Headless` 覆盖为 no-op，Win32 = `MsgWaitForMultipleObjectsEx`，GLFW = `glfwWaitEventsTimeout` |
| `request_wake()` | 线程安全唤醒；Win32 = `PostMessage(WM_NULL)`，GLFW = `glfwPostEmptyEvent` |
| `paces_frames()` | 后端自带帧节拍（如 D3D11 vsync） |

**终端表面 `TuiSurface` 的生命周期与事件泵**（`AURORA_BACKEND_TUI`，默认 OFF，仅显式注入）：

- **创建与所有权**：`TuiSurface::create(Options)` 在构造期完成 TTY 探测（stdin/stdout 非终端、尺寸不可读、模式切换失败均返回 `platform-unavailable`）与单实例判定；第二实例返回明确错误，不静默复用同一 stdout。`Window` / `Application` 与桌面后端完全同路径，像素缓冲不参与命令路径。
- **尺寸与布局**：`size()` 返回 `cols × rows` 单元格折算的设备像素；`begin_frame` **忽略**窗口传入的宽高提示，以终端尺寸为唯一几何基准（头注释已申报该契约例外）。
- **事件泵**：`wait_events` 把 stdin 与 `request_wake` 自唤醒管道并入等待集（POSIX `poll` / Win32 `WaitForMultipleObjects`），`timeout_ms < 0` 按基类口径 1000ms 分段兜底；`poll_platform_events` 读取就绪字节交输入折算层，经 `set_event_handler` 安装的处理器上抛。`request_wake` 写自唤醒管道/事件。`pumps_thread_queue()` / `waits_thread_queue()` 均 false（单终端会话仅支持单窗口）。
- **resize**：POSIX 安装 `SIGWINCH`，Win32 轮询控制台尺寸；变化时更新 `size()`、清差分基准并调用 `present_request_`，下一帧由 `Window` 重排重绘。
- **终端模式**：raw/非阻塞 stdin、关闭回显、alternate screen、隐藏光标、SGR 1006 鼠标；Win32 启用 `ENABLE_VIRTUAL_TERMINAL_PROCESSING` 与 UTF-8 代码页。析构按逆序恢复原模式并退出 alternate screen；每帧 ANSI 序列经 `AURORA_LOG_RAW` 输出后显式 `fflush(stdout)`。
- **关闭语义**：`should_close()` 仅由 Ctrl+C（0x03）或程序化 `close()` 置位；`cancel_close()` 清位。`q` 键退出属 demo 行为，不下沉到框架（否则文本输入无法输入 `q`）。

**`WindowOptions` 相关字段**：`int max_fps = 60`（活跃帧帧率上限，`0` = 不限）、`bool power_saving = true`（idle 阻塞等待；`false` = 忙轮询旧行为）、`RendererPreference renderer = Auto`。

**`Window` 保留** `has_pending_dirty()`；`set_next_wait(double)` 与 `next_wait_ms_` 随 `Window::run` 一并删除——帧末等待由 `Application` 的 `wait_once` 按宿主 `decide_wait` 与看守期限聚合决策。

**`Animator::has_active()`** 与 **`Scheduler::next_deadline_ms()`** 供决策判断活跃动画与最近定时任务到期。

**值班租约与帧循环时序**（`loop_begin` / `loop_end`，机制面见 [`01-core.md`](01-core.md) §8.2）：

- **领牌**：`loop_begin` 调 `MainQueue::on_duty([this]{ request_wake_all(); })` 领取前台租约；`nullopt` ⇒ 已有循环在岗 ⇒ **拒绝并发 run**（多实例允许、并发 run 不允许），经 `on_contract_violation` 硬失败并携带前值班者的世代号。
- **还牌与收尾**：`loop_end` 先 `Lease::release()`（世代归 0），再以 `MainQueue::closing_scope()` 守卫罩住 `drain_posted()` 收尾排空，守卫析构即关窗。收尾期无值班，一切投递拒绝（队列只减不增，一次捞即净）；收尾中的续体链式发起 `async()` 走「出生即取消」，守卫之后的无值班发起回到硬失败。
- **重领**：租约归还后槽位可再次领取（WASM 的 `run()` 移交 rAF、末帧 `raf_tick` 调 `loop_end`，JS 侧再次 `run()` 会重新 `loop_begin` 领到**更大的新世代**）；CAS 只拒并发、不拒复用。
- **模态共享同一队列**：`run_modal` 不再做 prev / restore 快照——外层 `run()` 在岗时复用其租约，外层无循环时自领一枚并在退出时按 `loop_end` 同口径收尾；`step_frame` 经 `take_batch` 排水照常。

**`FrameStats` 观测**：`record_wait(double)`、`wakeup_count()`、`wakeups_per_sec()`、`sleep_ratio()`。停帧状态：`record_idle(double dt)`（累加空闲时长）、`is_stale()` / `stale_duration_ms()`（详见 `ARCHITECTURE.md` §10.1 的停帧陈旧语义）。

### 3.4 Win32 上屏与系统重绘

**上屏性能契约**：`Win32Surface::present()` 经常驻 BGRA（GDI 原生序）DIB section + `BitBlt` 上屏（全量帧整幅 RGBA→BGRA swizzle，脏区帧仅 swizzle + blit 脏矩形），**禁止退回 RGBA 掩码（`BI_BITFIELDS`）直推**——非原生掩码会迫使 GDI 逐像素慢速转换。整幅转换走 `window/swizzle.h` 的分发入口：运行时探测到 AVX2 且本行像素数足够一组（8 像素）时走 `pshufb` 显式内核，否则回落编译器向量化的标量循环；两路逐字节相同（`utest_window_swizzle` 逐字比对），Wayland 的预乘变体同一分发口径。**单次调用像素数达 `AURORA_SWIZZLE_NT_MIN_PIXELS`（262144，1 MiB）时，内核主体改用非临时存储（`_mm256_stream_si256` + `_mm_sfence`）**：整幅帧的目的缓冲此后只由 GDI `BitBlt` / 合成器读取、不再由 CPU 回读，流写可省掉逐行冷写触发写分配（RFO）带来的额外一倍读流量——真实 DIB 缓冲实测 5760×3132 整幅 22.4 → 35.2 GB/s（-36%），与等量 `memcpy` 持平；阈值以下（逐行脏区转换）仍用缓存写，因为此时目的行仍在缓存里、上屏侧紧接着要读它，流写反而多走一趟内存并多付一次屏障（8k 像素 81.9 vs 109.2 GB/s）。`WM_SIZE` 同步重渲染后 `ValidateRect`，免去紧跟 `WM_PAINT` 的重复全量上屏。

**系统重绘处理**：窗口类背景刷 `wc.hbrBackground` 用浅灰实心刷 `RGB(245,245,247)`（而非默认黑色擦除）；`wnd_proc` 处理 `WM_PAINT`，在系统要求重绘时立即 `present()` 当前已就绪帧缓冲。

**最大化白闪处理**：`Surface` 提供 `set_present_request` 回调通道（默认空实现），`Window` 构造时把该回调接为「对当前缓存根再渲染一帧」；`Win32Surface` 的 `WM_SIZE` / `WM_PAINT` 在几何变化当下同步调用该回调，使离屏缓冲在 DWM 合成前已为新尺寸真实内容。浅灰刷保留作兜底。`present_count()` 观测器供测试验证「WM_SIZE 触发了同步重渲染」，**与 `Surface::frame_count()` 无关**：后者是「已呈现帧数」，`Win32Surface::present()` 每真正上屏一帧自增一次（帧循环出帧计入，几何未变也计入），由 `itest_win32_present` 锁死两个计数器的独立性（逐帧 `present()` 使 `frame_count()` +1 而 `present_count()` 不动）。此口径曾出错：`frame_count()` 一度直接转发宿主的同步重渲染计数，导致持续出帧的窗口恒报 0。

**系统重绘 × GPU 帧路径**（`Window::evaluate_dirty_plan` 的 `system_redraw_` 分支）：该请求落在「无脏、无布局脏、尺寸未变」的 idle 判定时，软件后端只需全量 blit 兜底（`set_present_dirty({})` → `present()`，GPU 无关）；但 **GPU 栅格生效期间** `present()` 上屏的是 `Painter` 软件缓冲，而该缓冲在 GPU 模式下只铺底色、从不含控件像素——裸 `present()` 等于闪一屏空白（白闪缺陷的真因）。故此时改为 `dirty_.mark_all()` 落回正常渲染决策，走完整的「重录帧 DL → `replay` → `sink.end_frame`」；`is_full` 已保证无裁剪、全量上屏。已永久回退（`gpu_fallback_`）的后端维持裸 `present()` 兜底。观测签名：各 wgpu 宿主的 `software_present_count()` 在 GPU 生效期间恒 0（`utest_window` 两例分别锁「GPU 生效时重渲染而非裸 present」与「回退后维持裸 blit」）。

**关窗语义（多窗口）**：`WM_DESTROY` 只置位**本窗口**的 `should_close`，**不再** `PostQuitMessage(0)`——`WM_QUIT` 是**线程级**的，任一窗口销毁都投递它，会让同线程内所有窗口（乃至之后新建的窗口）在首次 poll 时被误判为「已请求关闭」，这是「关一个窗口整个应用退出」与「顺序创建多窗口立即退出」的根因。是否退出帧循环改由 `Application` 的 `ExitPolicy` 决定（§2.4）；外部/宿主代码主动 `PostQuitMessage` 时，`poll_platform_events` 仍按历史行为把 `WM_QUIT` 折算为关闭请求。

### 3.5 硬件加速上屏偏好

强类型枚举 `RendererPreference{ Auto, Software, GpuD3D11 }` 统一控制**上屏后端**（仅影响「像素如何上屏」，绘制仍由软件 `Painter` 完成）：

| 取值 | 行为 |
|:---|:---|
| `Auto` | 编译了 `AURORA_BACKEND_D3D11` 且设备可用则走 D3D11 GPU 上屏，否则静默回退 Win32/GDI（`AURORA_LOG_INFO`） |
| `Software` | 强制 GDI |
| `GpuD3D11` | 强制 D3D11；未编译或设备创建失败返回 `make_error(ErrorCode::RendererUnavailable, ...)`（slug `renderer-unavailable`），**不静默降级** |

`D3D11Surface` 支持 device-lost 恢复（present 报 `DXGI_ERROR_DEVICE_REMOVED` / `RESET` → 下次 `poll_platform_events` 重建 device / swapchain + 全量重渲染）、`set_vsync(bool)` 与 `paces_frames()`（`D3D11Options.vsync` 默认 `true`）。

**窗口后端失败分层不变量**：全部内置真实窗口后端（`Win32Surface` / `D3D11Surface` / `GlfwSurface` / `X11Surface` / `WaylandSurface` / `MacOSSurface` / `WasmSurface` / Wgpu 四族）构造不抛异常——初始化或建窗失败置不可用态，经 `is_available()` 报告，由 `create_window(...)` 工厂转为 `PlatformUnavailable` 等 `Result` 错误返回，异常不跨公共 API 边界。`GlfwSurface` 的 GLFW 初始化 / `glfwCreateWindow` 失败亦按此口径处理（不再抛 `std::runtime_error`）。

### 3.6 窗口可见性策略

`WindowVisibility{ Normal, NoActivate, Hidden }` 是**生命周期选项**（非 `WindowStyleOptions`：样式描述
「窗口长什么样」，可见性描述「窗口是否进入用户视野」），经 `WindowOptions::visibility` 在建窗时下发，
默认 `Normal`（行为与既往完全一致）。

| 档位 | 语义 | 典型用途 |
|:---|:---|:---|
| `Normal` | 正常显示并激活 | 普通应用窗口（默认） |
| `NoActivate` | 显示但不激活：不抢焦点、不打断用户当前前台窗口 | 通知 / 悬浮提示 / 辅助面板 |
| `Hidden` | 不显示：窗口不进入用户视野，但渲染与像素读回照常工作 | 无人值守自动化（E2E）、预热与后台渲染 |

关键契约：**隐藏窗口仍可渲染、可读回像素、可接收框架合成输入**——`Hidden` 只切断「进入用户视野」
这一步，不切断绘制与上屏管线。枚举定义在 `include/aurora/window/surface.h`，枚举器显式赋值且无条件
出现（不随 `AURORA_BACKEND_*` 裁剪，稳定性契约同 `SurfaceKind`）；各宿主的具体映射（`SW_SHOWNA` /
`SW_HIDE` / `GLFW_VISIBLE` / X11 是否 `XMapWindow` / Wayland 是否 attach-commit）见
[`03-layout-render.md`](03-layout-render.md) §8.3。

参数在**建窗时**下发而非「先可见后隐藏」，避免一帧闪烁；`NoActivate` 在 X11 / Wayland 无对应请求
（聚焦由 WM / 合成器策略决定，Aurora 从不主动 `XSetInputFocus`），与 `Normal` 同路。

**建窗档只是初值，运行期另有开关。** `Surface::set_visible(bool)` / `is_visible()` 与
`Surface::set_always_on_top(bool)` / `is_always_on_top()` 是四枚追加在虚函数段表尾的槽（既有槽位序号
不变，ABI 面仅新增槽、需全量重编；默认实现为「空 setter + `is_visible()` 回 true /
`is_always_on_top()` 回 false」，自定义派生零改即编译）。`Window` 侧同名四枚 `const` 透传，无
`surface_` 时为 no-op。口径：

- **显示档不抢焦点**：Win32 落 `ShowWindow(SW_SHOWNA)`——与 `NoActivate` 档同一语义；下拉式终端「热键一按
  就打断用户当前输入」是错的，呼出后要焦点是应用侧另调 `focus_window()`。隐藏档落 `SW_HIDE`。macOS 落
  `orderFrontRegardless`（不激活应用与窗口，同 `NoActivate` 语义）/ `orderOut:`；且 `raise()` / `focus_window()`
  对已隐藏窗口直接短路，不让提层或聚焦把 `orderOut:` 之后的窗口重新唤回。
- **置顶切换零几何扰动**：`SetWindowPos(..., HWND_TOPMOST / HWND_NOTOPMOST, 0, 0, 0, 0,
  SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)`；构造期的那一次置顶同样补了 `SWP_NOACTIVATE`（建窗档不因置顶
  而激活）。macOS 无布尔置顶位，落 `setLevel:(NSFloatingWindowLevel / NSNormalWindowLevel)`，读回以
  `level > NSNormalWindowLevel` 为真（外部设得更高时同样如实为真）。
- **幂等**：两枚 setter 都以 OS 当前值先行判等，同值重复调用不重发 OS 调用（避免多余的 `WM_WINDOWPOSCHANGED`
  与 `Present`）。
- **读回答 OS 实值，不答应用意图**：`is_visible()` 走 `IsWindowVisible`（Win32）/ `[window isVisible]`（macOS）、
  `is_always_on_top()` 走 `GWL_EXSTYLE & WS_EX_TOPMOST`（Win32）/ `[window level] > NSNormalWindowLevel`（macOS）。
  最小化或被别的应用覆盖时「意图」与「实际」可以不同，框架不把二者混为一谈；读 OS 也免了新增第二份真值源。
- **不接线不等于静默**：已接 Win32 / D3D11（共用同一宿主故同翻）与 macOS；GLFW / X11 / Wayland / WASM 保持
  默认实现，可经 `platform().capabilities().runtime_visibility` / `runtime_always_on_top` **先查询**（§5）；
  Wayland 的置顶在协议层根本没有核心协议对应，属「可查询的不支持」。

---

## 4 App 流式构建器

`au::App()` 是薄封装，内部构造 `Application` 并进入帧循环，不破坏旧用法。

| 方法 | 说明 |
|:---|:---|
| `title(string)` / `size(w, h)` | 窗口标题与尺寸 |
| `surface(unique_ptr<Surface>)` | 注入自定义后端；`run()` 经 `create_window` 组装 `Window` |
| `window(unique_ptr<Window>)` | 接受 `create_window(XxxOptions)` 产出 |
| `view(Node)` | 根 UI |
| `on_frame(cb)` | 每帧回调 |
| `frames(int)` | 限制帧数，`-1` 跑到 `should_close` |
| `overlay(shared_ptr<Widget>)` | 链式注入 HUD 叠加层（等价于 `Application::set_overlay`） |
| `strict_mode(StrictMode)` | 严格模式 |
| `run()` | 进入帧循环 |

`run()` 的后端优先级：自定义 `Surface` > 预组装 `Window` > 自动检测（`auto_detect_surface()`）。

```cpp
au::App().title("Demo").size(640, 480).view(std::move(root)).run();

// 特化选项：先经工厂组装 Window，再交给 App
auto win = au::create_window(au::HeadlessOptions{ .png_path = "out.png" });
au::App().window(win ? std::move(win.value()) : nullptr)
         .view(build_ui()).frames(1).run();
```

> 指定初始化器不能指名基类成员。要设置通用 `WindowOptions` 字段，先构造基类选项再拷贝：
> ```cpp
> au::WindowOptions base{ .title = "Demo" };
> au::Win32Options opts;
> static_cast<au::WindowOptions &>(opts) = base;
> ```

---

## 5 运行时平台查询

`au::platform()` 是显式运行时平台查询，跳过后端探测。返回 `Platform{ PlatformKind kind, DeviceKind device, SurfaceKind surface }`，含 `is_mobile()` / `is_desktop()` / `capabilities()`。

`PlatformCapabilities` 字段：`multitouch`、`high_frequency_pointer`、`desktop`、`mobile`、`system_drag_in`、`system_drag_out`、`recent_documents_os_projection`、`native_menu_bar`、`runtime_visibility`、`runtime_always_on_top`、`runtime_window_mode`、`runtime_fullscreen`、`native_print_session`、`url_scheme_registration`、`file_association`、`run_at_login`。

拖放两位表「**机制是否存在**」：支持接收系统拖入 / 支持发起系统拖出，**按方向独立翻位**（不是成对翻位）。当前 `Win32`、`D3D11`、`X11`、`Wayland`、`MacOS` 与 `Wasm` 六类 `SurfaceKind` 两个方向均为 true（Win32 / D3D11 共用同一宿主与同一桥实例；X11 两个方向共用 `x11_drag.h` 的同一桥实例；Wayland 两个方向共用 `wayland_drag.h` 的同一桥实例；macOS 两个方向共用 `macos_drag.h` 的同一桥实例——内容视图登记 `NSDraggingDestination`，桥由 `MacOSSurface::Impl` 在窗口壳建好后 `install()`，运行期 install 失败如实记日志降级；能力位表机制归属，与 `multitouch` 等位的声明口径一致），其余方向与其余 `SurfaceKind` 为 false（方向级期望表由 `utest_drag_payload` 锚定，「未接线先声称」的变异对应用例转红）。能力位与运行期失败**不互相替代**：机制存在但会话建立失败、源中断等仍走 `Result` 错误（`system-drag-*` 码，`retryable = false`，机制缺失是稳态）。

`recent_documents_os_projection` 表「OS 是否提供可写入的最近文档机制、且本库把桥接好了」（§8.10）。当前 `Win32`、`D3D11` 与 `MacOS` 为 true（Win32 / D3D11 共用同一宿主与同一桥实例，故同翻；macOS 走 `NSDocumentController` 的 `noteNewRecentDocumentURL:`，属应用级集合）。`X11` / `Wayland` / `Glfw` / `Wasm` / `Headless` 恒 false：OS 侧无该机制（XDG `recently-used.xbel` 是 GTK 生态的共读文件，不是 OS 机制）。能力位为 false 时 `project_to_os()` / `clear_os_projection()` 返回 `recent-documents-projection-unsupported`，**应用内列表与持久化不受影响**（口径同上：能力位表机制归属，运行期失败另走 `Result`）。期望表由 `utest_recent_documents_translate` 锚定（逐 `SurfaceKind` 断言，含 macOS 为 true 这条）。

`runtime_visibility` 与 `runtime_always_on_top` 表「OS 提供运行期窗口显隐 / 置顶机制，且本库已把 §3.6 的四枚开关接到该机制」。当前 `Win32`、`D3D11`、`MacOS`、`X11` 与 `Glfw` 五家桌面后端为 true：Win32 / D3D11 共用同一宿主（`ShowWindow(SW_SHOWNA / SW_HIDE)` 与 `SetWindowPos(HWND_TOPMOST / HWND_NOTOPMOST)`，故同翻；wgpu 是渲染偏好而非独立 `SurfaceKind`，不另列）；macOS 落 `orderFrontRegardless` / `orderOut:` 与 `setLevel:(NSFloatingWindowLevel / NSNormalWindowLevel)`；X11 显隐走 `XMapWindow` / `XUnmapWindow`、读回 `XGetWindowAttributes.map_state`（未映射 / 被上级遮挡均如实为 false），置顶发 `_NET_WM_STATE_ABOVE` **客户机消息**而非建窗期那种属性直写、读回 `_NET_WM_STATE` 属性实值（WM 可不受理，故能力位只表入口接通，不承诺每次必生效）；Glfw 走 `glfwShowWindow` / `glfwHideWindow` 与 `glfwSetWindowAttrib(GLFW_FLOATING)`，两枚读回都取 `glfwGetWindowAttrib` 的原生实值。其余恒 false 且各有一句实情：`Wayland` 既没有「隐藏顶层窗口」也没有「置顶」的核心协议（只有 minimize），`Wasm` 的 canvas 无窗口显隐概念，`Headless` 是记录值 seam 而非 OS 机制——**未接线的方向不预先声称**。缺位时 `set_visible` / `set_always_on_top` 是**可观测的 no-op**（`is_visible()` 恒为基类默认 true、`is_always_on_top()` 恒为 false），应用据此先查询再降级，而不是「按了热键窗口没反应还以为是热键坏了」。逐 `SurfaceKind` 期望表由 `utest_window_runtime_control` 锚定（「未接线先翻位」的变异对应用例转红）。

`runtime_window_mode` 与 `runtime_fullscreen` 表「程序化窗控公共入口是否全部接通」——答的是**公共入口**（`Surface` 覆写），不是「OS 有没有这个机制」：`X11` 的 `_NET_WM_STATE_MAXIMIZED_*` / `_NET_WM_STATE_FULLSCREEN` 机制在；`runtime_window_mode` 因 `minimize` / `toggle_maximize` 两枚公共切换槽此前在 X11 / Glfw 未覆写曾如实 false，现已补齐覆写、与 `set_window_mode` 一并接通，翻为 true（与 Win32 / D3D11 / Wayland / MacOS 同列）；`runtime_fullscreen` 则因 `set_fullscreen` 覆写 + `set_window_mode(FullScreen)` 已在 X11（发 `_NET_WM_STATE_FULLSCREEN` 原子、WM 接管几何还原）/ Glfw（borderless 铺满所在显示器、存/还原几何与装饰态、不改视频模式）落地，翻为 true。逐位矩阵：

| `SurfaceKind` | `runtime_window_mode`（`minimize` / `toggle_maximize` / `set_window_mode`） | `runtime_fullscreen`（`set_fullscreen` / 直设 `FullScreen`） |
|:---|:---|:---|
| `Win32` / `D3D11` | true（同一 `Win32Host` 的 `SC_*` 目标态 + `WM_SIZE` 回报定档） | true（borderless 全屏：monitor 枚举 + 还原几何 + `WM_SIZE` 定档上报，由 `Win32Host::set_fullscreen` 统一处理） |
| `X11` / `Glfw` | true（X11 的 `minimize` 转发 `set_window_mode(Minimized)` 经 `XIconifyWindow` 收走窗口、`toggle_maximize` 按 `Impl::mode` 快照走 EWMH `_NET_WM_STATE_MAXIMIZED_*` 原子、与 CSD 钮同源；Glfw 的 `minimize` 转发 `glfwIconifyWindow`、`toggle_maximize` 按 `Impl::maximized` 走 `glfwMaximizeWindow` / `glfwRestoreWindow` 请求语义、回调定档上报；三枚公共切换槽全部接通） | true（X11 经 `set_window_mode(FullScreen)` 发 `_NET_WM_STATE_FULLSCREEN` 原子、WM 接管几何还原，`set_fullscreen` 覆写转发同源；Glfw 经 borderless 铺满所在显示器，存/还原几何 + 装饰态，不改视频模式） |
| `Wayland` / `MacOS` | true（两家四槽原已齐全） | true（同左） |
| `Wasm` / `Headless` | false（Headless 的 `set_window_mode` 是测试 seam，不代表 OS 能力） | false（同左） |

能力位为 false 时对应公共入口是**可观测的 no-op**（`minimize` / `toggle_maximize` / `set_fullscreen` 落基类空实现），应用据此先查询再决定画不画窗控钮 / 全屏钮；Win32 / D3D11 与 X11 / Glfw 的全屏档已是真实实现（Win32 / D3D11 为 borderless 全屏、X11 发 `_NET_WM_STATE_FULLSCREEN` 原子、Glfw 为 borderless 铺满，见上表矩阵），不靠 WARN 兜底。逐 `SurfaceKind` 期望表由 `utest_window_runtime_control` 锚定；Win32 家族四槽的真接线由 `tools/verify/win32_window_mode_live_probe.cpp` 以 OS 实值（`IsIconic` / `IsZoomed` / `GetWindowRect`）真机取证（无头 CI 建不了真窗口，探针不进 CTest）；X11 / Glfw 三腿（全屏 + 最大化 + 最小化）的真接线由 `tools/verify/x11_window_mode_live_probe.cpp` / `tools/verify/glfw_window_mode_live_probe.cpp` 以 OS 实值（`_NET_WM_STATE_*` 原子 / `IsUnmapped` / `IsZoomed` / `IsIconic`）真机取证，同不进 CTest。

**桌面外壳集成四枚位**（`native_print_session` / `url_scheme_registration` / `file_association` / `run_at_login`）表「OS 提供该机制、且本库已把桥接好了」。与上面各位的差别只有一处：这四个入口是**进程级自由函数**（`include/aurora/app/` 下五个新头），与 `SurfaceKind` 无关，故按编译期平台整体置位、不随 Surface 变化——Windows / Linux 上即便是 `Headless` Surface 也照常持有这些 OS 机制。逐平台取值：

| 位 | Win32 / D3D11 | Linux（X11 / Wayland / Glfw / Headless） | macOS | 取值理由 |
|:---|:---:|:---:|:---:|:---|
| `native_print_session` | true | **false** | true | Windows 走 GDI 打印会话、macOS 走 AppKit 打印操作；**Linux 不引入 libcups**（第三方形态全为 vendored 源码，系统动态库是新开的口子），替代路径是 `export_pdf()` 后交给默认处理程序（§8.12） |
| `url_scheme_registration` | true | true | true | Windows 写 `HKCU\Software\Classes`；Linux 写用户级桌面条目 + `mimeapps.list`；macOS 靠包内 `CFBundleURLTypes` + Launch Services（不在 `.app` 包内时调用失败并点名原因，位仍 true——机制在、桥已接）（§8.13） |
| `file_association` | true | true | true | 同上一行的翻位口径；声明**不抢默认处理程序**（§8.14） |
| `run_at_login` | true | true | true | Windows `HKCU` Run 值 / Linux 自动启动桌面条目 / macOS `SMAppService`（要求 bundle）；沙箱形态如实报 `Unsupported`（§8.15） |

`Wasm` 与其余未覆盖平台四枚位恒 false。位与运行期失败**不互相替代**（口径同上）：机制存在但这一回没做进去（注册表写入被拒、桌面条目目录不可写、不在 `.app` 包内）仍走 `Result` 的 `*-failed`（`kind = io`，`retryable = false`），机制缺失走 `*-unsupported`（`kind = unsupported`）。逐平台取值表由 `utest_document_output` 锚定（「未接线先翻位」的变异对应用例转红）。**文档输出（PDF）不设位**：它是纯库内能力，不依赖任何 OS 机制，设位会污染「能力位 = OS 机制存在性」这条既有口径。

```cpp
const au::Platform p = au::platform();
if (p.is_mobile() && p.capabilities().multitouch) { /* 启用多指手势 */ }
```

**OS 明暗偏好查询**：`Platform::color_scheme`（`ColorScheme{Unspecified, Light, Dark}`）承载 OS 档位快照，**须由调用方经 `os_color_scheme()`（`window/platform.h`）显式填充**——读偏好有文件 / 注册表访问副作用，`platform()` 不代做。各平台实现与局限见 `os_color_scheme()` 函数头：Linux 为 GTK 配置文件启发式（实现在 `src/aurora/window/linux_platform.cpp`，公共头 `platform.h` 只留声明、不引入 `<fstream>`）；Win32（`AppsUseLightTheme`）为契约注记（未在本仓库真机验证）；macOS（`NSAppearance`）已在本仓库真机 AppKit 构建内编译验证——`os_color_scheme()` 对 Aqua / DarkAqua 双向跟随由 `aurora_verify_macos_surface` 探针实测，运行期切换经 `viewDidChangeEffectiveAppearance` 上报 `notify_os_color_scheme_change`。档位用于明暗三级优先链的最低层（见 [`07-environment-modifier.md`](07-environment-modifier.md) §5.1）。

本自由函数是**无缓存的现读**（每次一记注册表 / 文件访问），供启动期解算与显式探测；运行期跟随不要以轮询它实现——`Application` 聚合后端上报（Win32 = `WM_SETTINGCHANGE`）成应用级读点 `os_color_scheme_state()` / `set_on_os_color_scheme()`，口径与聚合范围见 §6.2。

**OS 无障碍偏好查询**：`os_accessibility_settings()`（同为 `window/platform.h` 的自由函数）返回 `AccessibilitySettings` 的三枚可跟随位——`high_contrast` / `reduce_motion` / `font_scale`；`screen_reader_active` 不归它管（由无障碍桥在激活时回填，见 [`01-core.md`](01-core.md) §7.2）。与 `os_color_scheme()` 同款**无缓存现读**（Linux 分支实现同样落在 `src/aurora/window/linux_platform.cpp`），各平台读点与局限：

| 平台 | 高对比 | 减弱动效 | 字号缩放 |
|:--|:--|:--|:--|
| Win32 | `SystemParametersInfoW(SPI_GETHIGHCONTRAST)` 的 `HCF_HIGHCONTRASTON` | `SPI_GETCLIENTAREAANIMATION` 为 FALSE | `HKCU\Software\Microsoft\Accessibility\TextScaleFactor`（百分比，100 = 不缩放） |
| macOS | `NSWorkspace.accessibilityDisplayShouldIncreaseContrast` | `accessibilityDisplayShouldReduceMotion` | **无系统级读数**（Text Size 只作用于单个应用）⇒ 恒 1.0 |
| Linux | GTK `settings.ini` 的 `gtk-theme` 含 `HighContrast`（主题名约定，非专用键） | 同文件的 `gtk-enable-animations=false` | 真值在 dconf（库侧不引入 D-Bus）⇒ 恒 1.0 |
| 其余 | 恒关 | 恒关 | 恒 1.0 |

读到的新值写进**进程级单例** `current_accessibility_settings()`：本库窗口每帧按它做差量比对（`Window::sync_accessibility_fold()`，见 [`07-environment-modifier.md`](07-environment-modifier.md) §5.1），故「读到新值 → 写单例」即完成整棵树的跟随，不需要逐窗上报。**什么时候读**三档：① 首个真实窗口建立时 `create_window` 播种一次（进程内一次；**无头 Surface 不播**——那是应用与测试注入档位的接缝，见 `window_factory.cpp` 的 `seed_os_accessibility_once`）；② 运行期 Win32 在 `WM_SETTINGCHANGE`（区名 `ImmersiveColorSet` 或 `Accessibility`，其余区名早退）重读并写回，macOS 由内容视图收到的 `NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification` 触发；③ **Linux 没有对等广播**——系统开关变化后只能由应用显式调 `Application::refresh_os_accessibility_settings()`（幂等；应用侧也可用它做「重读一次」的按钮）。

**桌面外壳证据查询**：`desktop_environment()`（`window/platform.h`）返回 `DesktopEnvironment{Unknown, Gnome, Kde, Other}`，是主题风格轴的第二枚输入——`platform().kind` 表 OS 家族，分不出同一台 Linux 机器跑的是 GNOME 还是 KDE，而这两者的观感应当不同。它**不并进** `Platform` 快照：`platform()` 的口径是「编译期 OS + 自动探测 Surface」，且大量既有断言逐字段比较它的取值，扩字段会牵动它们。证据链为 `XDG_CURRENT_DESKTOP`（冒号分隔、逐段折小写做子串匹配，KDE 先于 GNOME）→ `DESKTOP_SESSION` → 两段都非空却一个也不认识记 `Other`、两段皆缺记 `Unknown`；**只有 Linux / BSD 分支读进程环境**，Windows / macOS / WASM / Android / 无头恒返回 `Unknown`——它们的外壳证据在 `kind` 那一轴，由环境变量表态反而制造假证据。`Unknown`（证据缺失）与 `Other`（环境说了但不认识）分列，探测**没有失败态**。读取口径与 `os_color_scheme()` 相反：本函数每次现读（供诊断与测试如实取数），风格解算侧的缓存落在 `Theme::default_style()`（进程级静态局部量），故换桌面外壳要重启应用；两轴差异的理由见 [`07-environment-modifier.md`](07-environment-modifier.md) §5.2。实现体全库唯一一份在 `src/aurora/theming/detail/theme_probe.cpp`，本函数只做转发——第二处 `getenv` 读取会让「主题按 KDE 解算、平台探测说没有外壳」这类矛盾各自漂移。判据表是纯函数，14 格逐格断言与环境变量四态域不变量由 `utest_theme_probe` 锚定。

---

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

**销毁顺序（两条硬不变量，均为实机崩溃的修复结论）。** 关闭窗口时 `Win32Host::Impl` 先 `disconnect_all()`（全量 `UiaDisconnectProvider`）再析构桥（`deactivate()` 与 `disconnect_all()` 等价且幂等，并在其中**从注册表注销**——否则进程级广播会在已析构的桥上调用 `is_active()`）。另有一条与窗口无关的路径：桥缓存的语义树根是裸指针，**根控件销毁**时经单源通道 `notify_accessibility_widget_destroying()`（出自 `Node::~Node()`）立即切断根与快照。两条路径的成因、机制与不变量见 [`../ARCHITECTURE.md`](../ARCHITECTURE.md) §8.5。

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

**拆除**：`on_widget_destroying` 对根置单向拆除门闩（pump 期查询只读旧快照），析构 = deactivate + 关连接，与 §6.3 两条硬不变量对齐。真实总线接线（含事件通道）由 `tools/verify/atspi_live_probe.cpp`（目标 `aurora_verify_atspi`）探针把关——外部 libatspi 客户端逐检查项比对（静态查询段 + 事件推送段），见 [`08-tooling.md`](08-tooling.md) §7.5；宿主生命周期面在 `utest_atspi_bridge` 的 `AURORA_LIVE_ATSPI=1` 选择加入用例中覆盖。

### 6.5 Wasm 无障碍桥（ARIA 镜像）

**形态：语义树 → 页面隐藏 DOM 镜像 → 浏览器原生 ARIA 支持消费。** 与前两桥「自研平台协议」不同，本桥不实现任何协议——把 `a11y::TreeSnapshot` 折算成 WAI-ARIA 1.2 镜像 DOM（role / `aria-*` / 文本内容），读屏经浏览器无障碍引擎（Chromium AX 树等）天然消费。分层与 §6.4 完全同构：中立折算层 `src/aurora/window/detail/aria_protocol.{h,cpp}`（零 Emscripten/平台头：role 映射、属性确定序、全量/ops/播报 JSON 全部在此，无头单测 `utest_aria_protocol` 全覆盖）+ 粘合桥 `include/aurora/window/wasm_aria.h` / `src/aurora/window/wasm_aria.cpp`（生命周期、镜像 DOM 应用与反向动作回灌，EM_JS/EM_ASM 独占此层）。编译门控 = `AURORA_PLATFORM_WASM ∧ AURORA_BACKEND_WASM`；桥类 `WasmAriaBridge` 实现 `a11y::Provider`，每窗口一实例，由 `WasmSurface::set_accessibility_root` 首帧构造。

**镜像容器。** 每窗口一个隐藏 div `#aurora-a11y-<canvas_id>`（`position:absolute` + `clip-path:inset(50%)` 视觉隐藏但**保留在可访问性树中**——`display:none` 会整树出局），容器 `role=group`；镜像元素 DOM id = `aurora-a11y-<runtime_id>`（`aria-activedescendant` 的 IDREF 目标），`data-aurora-id` 属性供寻址与观测。焦点 = 容器 `aria-activedescendant` + 元素 `data-aurora-focused="1"`；播报 = 容器内懒建的 `[data-aurora-live]` 子元素（`aria-live=polite` + `aria-atomic`，同文本重播先清空再经 `setTimeout(0)` 回写）。**无几何面**（如实申报）：镜像元素不带画布坐标，读屏按 DOM 顺序导航，不支持「点按位置探测」。

**激活（惰性激活的既定例外）。** 浏览器没有 `WM_GETOBJECT`/总线订阅那样的「读屏在线」探测信号（navigator 无读屏 API），故**首个 `set_root` 注入即激活**并置 `screen_reader_active = true`（启发式申报）；拉取式仍成立——只有 dirty（结构/字段事件、换根、动作回灌）才重投影并发载荷，静止页面零 DOM churn。多窗口下各桥独立镜像，`runtime_id` 进程内唯一 ⇒ 反向动作跨桥按 id 寻址。

**载荷协议。** 首发全量 `{"els":[...],"focus":N,"rtl":b}`（els 先序表），续发增量 `{"ops":[remove|add|move|update...],"focus":N}`——段序固定 remove → add（新快照先序）→ move → update（去重、add 者不重发），`focus` 为**绝对值**（新快照获焦者 id，0 = 无）。元素属性确定序与 role 映射表由 `utest_aria_protocol` 逐位钉死。

**自驱 rAF 拍与反向动作通道。** JS 侧在镜像元素挂 click/focus 监听，把 `(id, 动作位)` 写入页面级队列 `window.__auroraAriaQueue`；桥激活时自排一拍 `emscripten_request_animation_frame` 蹦床（`raf_tick`）：每拍 `sync_if_dirty → pump_actions → sync_if_dirty`（动作 `perform` 成功即补脏，回写的焦点/状态位**同拍收敛**）。**为何不挂 `present()` 帧尾**：静止页面没有脏帧就没有 present，反向通道会被饿死（CDP 真机验收实测坐实）；rAF 自驱保证任何帧序下动作延迟 ≤1 拍。蹦床先以 `live_bridges()` 成员性校验再解引用 userData（`Application::raf_owner_` 同语义的悬垂守卫），去激活/标签页隐藏时断链（隐藏页动作停摆与帧循环同语义，如实申报）。走**轮询队列**而非 `-sEXPORTED_FUNCTIONS` 导出，是为了零链接配置要求（消费者任何 Emscripten 设置下都成立；代价 = 动作下一拍生效 ≤16ms，读屏交互无感）。

**真机验收**：`tools/verify/wasm_aria_live_probe.cpp`（目标 `aurora_verify_wasm_aria`，浏览器产物不进聚合 `aurora_verify`）——无头 Edge + CDP 取证 20 项：`Accessibility.getFullAXTree` 证角色/名进真实无障碍树；JS 点击镜像元素证 Invoke/Toggle 闭环；`aria-live` 区文本证播报；`MutationObserver` 证首帧后仅子树级增量（零容器整铺重放）；`aria-activedescendant` 证焦点回写。

---

## 7 定时任务

### 7.1 Scheduler

`Scheduler`（`app/scheduler.h`）由 `Application::run()` 每帧 `tick(dt)` 推进（与 `Animator` 并列），并通过线程局部 `Scheduler::current()` 暴露给组件级 `Timer`（`run()` 起止自动 `set_current` / 重置）。单线程 UI 内无额外计时线程。

| 方法 | 说明 |
|:---|:---|
| `set_timeout(d, cb)` | 一次性延时任务，到期触发一次并自动移除，返回 `TimerHandle` |
| `set_interval(period, cb)` | 周期任务，每 `period` 触发，直至 `TimerHandle::cancel()`，返回 `TimerHandle` |
| `tick(double dt_seconds)` | 每帧推进并触发到期项（先收集到期项、再统一触发，避免回调内重注册导致迭代器失效） |
| `clear()` | 取消并清空全部任务 |
| `next_deadline_ms()` | 供帧节流决策读取最近到期时间 |

回调均在主线程执行。

### 7.2 TimerHandle

`set_timeout` / `set_interval` 的返回值：轻量、可拷贝、可值传递。

- `cancel()`：**幂等**，置取消标志——不访问 `Scheduler` 实例，句柄可安全跨作用域持有（含 `Scheduler` 已析构后取消）。
- `active()`：查询是否仍活跃。

内部经 `shared_ptr<TimerEntry>` 引用，触发前校验 `cancelled` 避免悬空。

### 7.3 组件级 Timer

`Timer`（`widget/timer.h`）是声明式、响应式为主的控件。

构造 `Timer(period, TickBuilder, on_tick = {})`，其中 `TickBuilder = std::function<Node(ReadOnlyState<int>)>`，在构造时调用**一次**构建子树，内部经响应式派生刷新（非每次 tick 重建）。

- 挂载（`on_mount`）向 `Scheduler::current()` 注册周期任务。
- 每次 tick 自增内部 `State<int>`（经 `ticks()` 暴露为 `ReadOnlyState<int>`，计数从 1 起）驱动子 UI 自动重绘，并可选调用 `on_tick(int)`。
- 卸载 / 析构自动 `cancel()` 句柄。
- 降级：无运行中 App（`Scheduler::current() == nullptr`，如纯 `render_to_png`）时记 `Diagnostics::warn` 并以 `ticks() == 0` 渲染子 UI，不崩溃。

```cpp
// 应用级命令式：每 1s 轮询，5s 后停止
auto &sched = app.scheduler();
au::TimerHandle h = sched.set_interval(1s, [&] { poll(); });
sched.set_timeout(5s, [&] { h.cancel(); });

// 组件级声明式：子 UI 经 ticks() 响应式刷新
au::Timer(1s, [](au::ReadOnlyState<int> tick) {
    auto label = au::computed([tick]() -> au::LocalizedString {
        return au::LocalizedString{ "tick: " + std::to_string(tick.get()) };
    });
    return au::Text(au::TextProps().set_content(label));
});
```

---

## 8 平台 Shell

### 8.1 文件对话框

`app/file_dialog.h` 提供 `file_dialog::open_file` / `save_file` / `open_folder` 三个入口，签名两腿共用：`Options{title, initial_dir, suggested_name, default_extension, filters}` + `interactive` 开关。`Options` 各键的语义在每条腿上都必须被真实消费，或把头注释与本节如实写成「不消费」（见下方「`Options` 消费口径」），不得像旧版非 Windows 分支那样 `(void)opts` 丢弃全部字段。

#### 8.1.1 两个真实实现腿

- **Win32 腿**（`src/aurora/app/file_dialog_win32.cpp`，`AURORA_PLATFORM_WINDOWS`）：经 COM 实现——`IFileOpenDialog` 多选 / `IFileSaveDialog` / `FOS_PICKFOLDERS` 文件夹选择器。钩子优先、`interactive == false` 回空、否则弹真框等用户。意图投递集中在 `file_dialog::detail::apply_initial_dir` / `apply_save_name`（声明见 `src/aurora/app/detail/file_dialog_win32_apply.h`，内部头以 `void *` 做类型擦除、不外泄 `<windows.h>`）：`SetFolder` 接初始目录、`SetFileName` 接建议名、`SetDefaultExtension` 接缺省扩展名。`initial_dir` 先 `utf8_to_wstr`（`CP_UTF8`）再 `GetFullPathNameW` 归一，然后交 `SHCreateItemFromParsingName`——该 API 拒正斜杠写法，且其声明由 `_WIN32_IE >= 0x0700` 门控；任一步失败一律 `AURORA_LOG_WARN`（tag `file_dialog`）降级停在 OS 默认位置，不返回 `Error`（解析不了目录是位置问题，不是选择失败）。
- **macOS 原生腿**（`src/aurora/app/file_dialog_macos.cpp`，`AURORA_PLATFORM_MACOS && AURORA_BACKEND_MACOS`）：`NSOpenPanel`（文件多选 / 目录模式）与 `NSSavePanel` 的同步 `runModal`。选择原生面板而不是自绘，是因为 macOS 用户对侧栏位置、iCloud / 网络卷可见性、沙盒授权（security-scoped URL）有明确预期，而自绘腿走 `std::filesystem` 在沙盒进程里触达不到这些系统位置。投递：`title` → `setMessage:`（面板提示行，不覆盖系统窗口标题）、`initial_dir` → 先 `std::filesystem::is_directory` 校验再 `setDirectoryURL:`（不可解析 / 不存在 ⇒ WARN 停在系统默认位置）、`filters` 的扩展名经 `file_dialog_plan::last_path_segment` + 去 `*` / 前导点折成 `UTType` 白名单（`Filter::name` 无从投递——原生面板没有命名筛选器）、`suggested_name` → `setNameFieldStringValue:`、`default_extension` 排进首选 `UTType` 并在确认后按 `with_default_extension` 兜底（与自绘腿逐字节同解）。无 `NSApplication` 上下文时 WARN 后回空（刻意不调 `sharedApplication` 创建 AppKit，避免无头进程悄悄拉起模态窗）。
- **折算层（跨腿共用、零平台依赖）**（`src/aurora/app/detail/file_dialog_plan.{h,cpp}`，namespace `aurora::file_dialog_plan`）：末段折算、前导点 / 首尾空白削法、确认名的补全规则只有这一份，每条 CI 腿都编译它并有逐值无头单测（`tests/unit/utest_file_dialog_plan.cpp`）；OS 桥只做投递与失败归因，不再各自写一遍规则。
- **桌面自绘腿**（Linux，以及「macOS 但未启用 AppKit 后端」的 GLFW / X11 / Headless 构建，`src/aurora/app/file_dialog_selfdrawn.cpp`；L0–L2 在 macOS 上也编译以便无头断言，L3 入口只在该腿真实生效的组合上定义）：框架自绘选择器，零第三方依赖（不引入 GTK / Qt 链接期桌面库、不引入 DBus 客户端、不把「装了外部二进制」变成运行期前提）。架构为四层：
  - L0 数据源 `DirectorySource` 概念（`list_dir` / `is_dir` / `to_absolute` / `root`），默认 `std::filesystem` 实现，测试可注入 mock 无头证；
  - L1 状态机 `FilePickerModel`：当前目录、条目、过滤匹配、选择、确认 / 取消，纯逻辑、完全无头；
  - L2 装配 `FilePickerView`：以 `Dialog`（居中内容 + 遮罩 + 焦点作用域）承载、`ListView` / `TextInput` / `Button` 装配的模态面板，**自带零帧循环**，不进 `WidgetRegistry`、不新增公共 widget；
  - L3 三入口路由：钩子优先 → `interactive == false` 回空 → 有 `Application` 上下文走 `Application::run_modal` 嵌套帧循环 → 无上下文 WARN 回空。
- **其余平台（WASM / Android / BSD 等）**：保留 `file_dialog.h` 内联回退（钩子语义 + 等价取消回空），`AURORA_PLATFORM_WASM` 不做真实选择器（主线程不可阻塞、文件系统是 MEMFS 而非用户真实磁盘），仅在注释与本节如实申报。

#### 8.1.2 钩子与 `interactive` 的优先级次序（各支共用）

1. 三个 headless 钩子（`headless_open_result` / `headless_save_result` / `headless_folder_result`）任意非空 → 直接返回该预设，**不构造选择器**（计数可证），不消费 `Options`；
2. `interactive == false` → 回空（等价取消），不弹 UI；
3. 否则进入真实 / 自绘路径。

观测面：三入口在**钩子判定之前**把收到的 `Options` 原样记进 `file_dialog::headless_last_options`（`std::optional<Options>`，NOLINT 进程级静态槽，测试用后须复位）。记的是原始入参（未折算），因此钩子命中、非交互、真弹三条路径都留下可断言的入参记账；折算结果另由 `file_dialog_plan` 单测逐值断。

#### 8.1.3 `Options` 消费口径

逐腿真值表（「消费」= 落到该腿的真实机制；「不消费」= 头注释如实申报，不做「尽力而为」）：

| 字段 | Win32 腿 | macOS 原生腿 | 桌面自绘腿 | 其余平台内联回退 |
|:---|:---|:---|:---|:---|
| `title` | `SetTitle`；空 = 形态默认标题 | `setMessage:`（提示行）；空 = 系统默认 | `Dialog` 标题；空 = 形态默认标题 | 不消费（无 UI） |
| `initial_dir` | `SetFolder`（三入口共用同一条投递）；解析不了 ⇒ WARN + 停在 OS 默认位置 | `setDirectoryURL:`（先校验是目录）；不存在 / 不可读 ⇒ WARN + 停在系统默认位置 | 初始目录；不存在 / 不可读 ⇒ 降级数据源根 + 一条可归因 WARN | 不消费 |
| `suggested_name` | **仅 `save_file`**：`SetFileName`（带目录分隔取末段并 WARN） | **仅 `save_file`**：`setNameFieldStringValue:`（同一末段折算） | **仅 `save_file`**：种进模型 `save_name_` 与名字输入框初值 | 不消费 |
| `default_extension` | **仅 `save_file`**：`SetDefaultExtension`（削掉前导点后交 OS 补全） | **仅 `save_file`**：首选 `UTType` + 确认后 `with_default_extension` 兜底 | **仅 `save_file`**：确认时按 `with_default_extension` 补在返回名末尾 | 不消费 |
| `filters` | `SetFileTypes`（`open_file` / `save_file`）；`open_folder` 不投 | 扩展名折成 `allowedContentTypes` 白名单；`Filter::name` 不消费（原生面板无命名筛选器）；`open_folder` 不投 | 过滤列表展示；`open_folder` 形态忽略——目录无类型语义 | 不消费 |

- `suggested_name` 与 `default_extension` 是**保存形态专属**意图：`open_file` / `open_folder` 不消费，头注释与本表同口径。
- 建议名的折算：空 = 不表达意图（不投、不留痕）；末段为空（尾随分隔符）= 指到目录而非文件名 ⇒ WARN 后按「不表达意图」处理；带目录分隔 ⇒ WARN 后取末段。
- 扩展名的折算：前导点与首尾空白一起反复削（`.txt` 与 `txt` 同解，Win32 侧必须是**不含点**那一份，否则 OS 补出 `name..txt`）；自绘腿 `with_default_extension` 只在名字末段**没有点**时补全，用户自己打过的扩展名不改写。

#### 8.1.4 取消与降级的错误语义

- **取消不是失败**：用户取消、目录不可选、无可用通道三路径一律返回 `Ok(空串 / 空列表)`（调用方不必分支），**仅系统级异常回 `Error`**。
- 错误面按腿分开：Win32 腿在 COM 初始化失败时回 `PlatformComInitFailed`、对话框创建失败时回 `platform-dialog-create-failed`（见 [`ERROR_CATALOG.md`](../../codespec/ERROR_CATALOG.md)，errors.toml 零新增）；macOS 原生腿与桌面自绘腿都不返回 `Error`——AppKit 面板与自绘浮层没有可失败的构造步骤，无 GUI / 无 `Application` 上下文如实 WARN 后按取消回空。
- 若某平台态确实拿不出选择器，须 `AURORA_LOG_WARN`（tag `file_dialog`）留痕后回空，不弹半残浮层、不回假路径。

#### 8.1.5 `run_modal` 执行模型与「无上下文即等价非交互」路由

macOS 原生腿以 `runModal` 在调用线程内阻塞到用户作答；桌面自绘腿同口径（与 `QFileDialog::exec()` 同一执行模型）。自绘腿的执行模型为「恰好一层嵌套模态」：

- 选择器由菜单 / 帧回调 / 脚本化直调打开时，调用点未必在派发栈内，故 `FilePickerView::show_modal` 自包装当前焦点管理器后再 `Dialog::show`，保证焦点作用域配对；
- **有 `Application` 上下文**（`loop_begin` 经 `Application::set_loop_application` 登记，自绘三入口据此判「有无上下文」）→ 把选择器挂上主窗口场景根、驱动 `Application::run_modal`（`run_modal` 入口保存进程级单例——`Scheduler` / `Animator` / 主回投器 / 焦点管理器 / 严格模式 / 帧循环所属应用登记——出口逐项还原，模态期新建的定时器 / 动画 / 回投归本应用，退出后外层口径与入口相等，不会半身不遂）；
- **无上下文**（无头 / 纯库调用 / 尚未 `run`）→ 不挂起、不新建 `Application`，WARN 后回空，直接对三个自由函数断言即可；
- **嵌套深度**：允许一枚选择器叠在另一枚的内层打开（A 的确认回调内再开 B，结果各走实例局部变量、不经全局钩子），第三层即 WARN 拒绝并回空——不死锁、不半身不遂；
- **模态期派发抑制**：`run_modal` 入口置 `detail::modal_dispatch_suppressed()`、出口还原，嵌套循环里的点击经 `WindowHost::dispatch` 派发时不得翻转活动窗口记账（与活动窗口查询的记账点协同）；
- 选择器运行期间宿主自己的关闭请求照常进入关闭闸门。

#### 8.1.6 性能口径

目录枚举是 UI 线程上的同步 I/O，按需创建、关闭即释（不常驻）。第一版不设上限、不后台化；超大目录的枚举存在帧卡顿风险，规格留记。

### 8.2 剪贴板

`Clipboard`（`app/clipboard.h`）是同址的一个类（文本 / 图像 / 富格式三族都在它上面，不另开门面类），全部静态接口**一律返回 `Result<...>`**，失败必机器可见（不再以空串 / 静默 no-op 冒充成功）：

| 接口 | 签名 | 说明 |
|:---|:---|:---|
| 写文本 | `set_text(const std::string &) -> Result<bool>` | Windows 经 `OpenClipboard` + `SetClipboardData(CF_UNICODETEXT)`；UTF-8 入参，平台按需转码 |
| 读文本 | `get_text() -> Result<std::string>` | 可读但无文本 → `Ok("")` |
| 写图像 | `set_image(const Image &) -> Result<bool>` | 仅 Windows 经 `CF_DIB`；其它平台 `GeneralNotSupported` |
| 读图像 | `get_image() -> Result<Image>` | 格式不存在 → `Ok(空 Image)`（`width == 0`） |

**失败口径**：

| 情形 | 错误码 | retryable |
|:---|:---|:---|
| 剪贴板打不开 / 被别的线程或进程占用 / 外壳工具（xclip、xsel、pbcopy）缺失 / 跨进程载荷非法 | `ClipboardAccessFailed` | ✅（占用是暂时态，可退避重试） |
| 已打开但载荷提交失败（`GlobalAlloc` / `GlobalLock` / `SetClipboardData`）/ 入参文本不是合法 UTF-8 | `ClipboardWriteFailed` | ❌ |
| 本平台无剪贴板实现 | `GeneralNotSupported` | ❌ |
| 图像尺寸超限或像素缓冲与维度不一致（调用方参数错） | `GeneralInvalidArgument` | ❌ |
| 本平台无该 MIME 的读写机制（富格式族） | `ClipboardFormatUnsupported` | ❌（机制缺失是稳态） |
| 变更订阅参数错：空回调 / 空 `kinds` / owner 非 `std::shared_ptr` 托管 | `GeneralInvalidArgument` | ❌ |
| 变更订阅：请求 `ContentChanged` 而本平台无监听机制（只请求 `OwnershipLost` 不校验） | `ClipboardListenUnsupported` | ❌（机制缺失是稳态） |

- **空内容不是失败**：「可访问但当前没有文本/图像」是正常态，返回 `Ok`，不得与「读不到」混为一谈。
- **空写入是契约内 no-op**：空文本 / 空图像不触碰剪贴板、**保留既有内容**，返回 `Ok`。
- **Windows 写文本先转码后开剪贴板**：`MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ...)` 在 `EmptyClipboard` **之前**校验，非法 UTF-8 那一笔被拒时不会把用户原本复制的内容清掉；同理 `SetClipboardData` 失败意味着所有权未转移，须 `GlobalFree` 归还，不泄漏句柄。
- 声明与迁移：四函数由「`void` / `std::string` 静默返回」改为 `Result`，属预览期破坏性收敛（semver 记录随版本收口批量落 `CHANGELOG.md`）；消费端把原 `std::string` 返回值改 `.value()` 即可保持旧行为，但**建议检查 `error()`**，否则又回到静默吞失败。

**富格式族（files / uri-list / HTML / 自定义 MIME）**：`available_formats()`、`set_payload(mime, bytes)` / `get_payload(mime)`、`set_files(paths)` / `get_files()`、`set_html(html)` / `get_html()`。要点：

- **MIME 词汇表单一真源**是 `app/mime_types.h` 的常量表（`AURORA_MIME_*`，命名空间作用域 `constexpr std::string_view`）：`text/plain`、`text/uri-list`、`image/png`、`text/html`、`aurora/widget`（应用内拖拽既有词汇），另附 `is_known_mime()`。剪贴板侧与**系统拖放**侧同引此表（拖放事件结构本身用裸 `std::string`，因为 `event/` 不依赖 `app/`；两侧取值一致由常量表保证），各处禁止就地硬编码 MIME 串。
- **`available_formats()` 如实反映此刻能读到什么**：平台路径上由已登记的后端按平台机制枚举（Win32 `EnumClipboardFormats`、macOS `NSPasteboard.types`，只列本库认识且确实持有的格式）；后端未登记时退回既有机制覆盖的档（`text/plain` 三平台、`image/png` 仅 Windows）；测试侧 memory 后端下反映实际写入的格式。**不因「API 已声明」就谎报可用**。
- **`text/uri-list` 编解码是纯逻辑**（`src/aurora/app/uri_list.h`，无平台依赖）：编码逐条路径产出 `file://` URI（空 authority 的第三个斜杠按需补出，空格等保留字符 `%XX` 大写十六进制），行以 CRLF 结尾；解码容错 CRLF / LF / CR 三种分隔符、忽略空行、`file://` 行百分号解码为本地路径并还原盘符形态（`file:///C:/x` → `C:/x`；POSIX 绝对路径的前导 `/` 保留）。**非 `file` scheme 的行（`http://` 等）不映射为路径、静默跳过**——`get_files()` 只返回可映射为本地路径的条目，完整原始行经 `get_payload(AURORA_MIME_URI_LIST)` 取得；全部条目被跳过时是 `Ok(空清单)`。解码出口另有结构性闸门：带内嵌 NUL / 控制字节（含百分号编码后现形的 CRLF）、独立 `..` 段、空条目或非空 authority 的条目按同一口径静默跳过；反斜杠、盘符与 UTF-8 多字节序列属合法路径字符，逐字节往返契约不变。**过滤不等于授权**——库不触碰文件系统，路径是否落在允许目录内、符号链接与权限由调用方负责。`set_files` **只接受本地路径**（URL 类内容走 `set_payload`），与解码侧口径对称。
- **空口径沿旧约**：格式不存在 = `Ok` 空值（空内容不是失败）；空串 / 空清单 / 空字节写入 = no-op，**保留既有内容**；`mime` 为空串是调用方参数错（`GeneralInvalidArgument`）。
- **平台实现现状**：Win32 与 macOS 两腿的富格式、惰性提供与所有权通知已接线（见下两条）；X11 / Wayland 的富格式仍按 `ClipboardFormatUnsupported` 报错，接线另行安排——selection 与 `wl_data_device` 的语义与 Win32 不同源（所有者协商走 `TARGETS`、惰性提供由 selection owner 应答），不共用同一座桥。测试侧 memory 后端已覆盖富格式往返。

**惰性提供、监听与清空（`ClipboardOffer` 同址扩充，不新开门面类）**：

- **`set_offer(ClipboardOffer)` 注册延迟渲染要约**：各格式的数据在真正被读取时才经 `provide` 回调生成（对标 Win32 `SetClipboardData(format, NULL)` 的 `WM_RENDERFORMAT`、macOS pasteboard promise、GTK4 `GdkContentProvider`）。注册后回调**一次都不被调用**；读取某格式时只对该格式回调一次。`formats` 为空或 `provide` 为空回调是调用方参数错，返回 `general-invalid-argument` 而非静默成功。
- **渲染结果只生成一次并缓存**（对标平台 `WM_RENDERFORMAT` 后由系统托管）；`provide` 返回 `Error` **不缓存**，每次读取各自重试提供。重复注册以新要约**整体替换**旧要约（含其已渲染缓存）。
- **与立即写混用合法且互不覆盖**：同一份内容上一格式走 `set_payload` 立即写、另一格式走要约惰性声明，两者都能被读到且结果各自正确；立即写的格式不触发惰性回调。同一 MIME 被随后的**非空**立即写通道写入时，该格式自要约改由立即写接管（与平台「后写者接管该格式」同款）。
- **提供失败口径**：`provide` 返回 `Error`（或为空而该格式被真正请求）时读取侧拿到 `clipboard-provider-failed`（`retryable = false`——同一笔数据是否重试由应用决定，库不代做重试），而非既有三枚之一。
- **`on_event(kinds, callback)`**：唯一订阅入口，`kinds` 是 `ClipboardEventKind` 位掩码（`ContentChanged` / `OwnershipLost`），**必填**且至少一类；返回既有 `Subscription` 作为注销凭证（析构或 `reset()` 即注销，注销不需要监听机制）。
  - **纯多播**：同一回调注册几次就收几次，互不替换；派发按注册先后（FIFO）取**注册快照**逐条调用——回调内新注册的条目**下一轮**才生效，回调内取消的条目**立即**停止接收（含本轮尚未轮到的后序条目）。
  - **owner 守卫形态** `on_event(Widget&, kinds, callback)`：owner 必须由 `std::shared_ptr` 托管（`weak_from_this()` 可用），否则注册失败 `general-invalid-argument`——弱守卫无从建立时静默退化为强引用会拖长控件生命周期。owner 销毁即停止投递；派发永远逐条判活。
  - **入口侧惰性清扫**：维护带守卫条目计数，计数为 0 时任何入口都不清扫（纯句柄形态零开销）；计数 > 0 时**全部公共入口**按 5 秒时间窗口节流整表回收（`core::current_timestamp()`），用于释放 owner 已销毁的条目内存。`clear()` 只清内容，不注销监听。
  - **失败口径**：空回调或空 `kinds` 为 `general-invalid-argument`；请求 `ContentChanged` 而本平台无监听机制时**注册即失败**，返回 `clipboard-listen-unsupported`（`retryable = false`，机制缺失是稳态）；只请求 `OwnershipLost` **恒成功**且不做能力校验（所有权丢失来自既有平台通知）。宁可如实报错，也不让调用方逻辑静默失效，与 `available_formats()` 「不因 API 已声明就谎报可用」同款定调。
  - 回调在派发线程上串行调用，实现须轻量、不得触发重布局或再次读写剪贴板。
- **所有权丢失语义**：别的进程清空 / 覆写剪贴板（Win32 `WM_DESTROYCLIPBOARD` 与 owner 窗口销毁、macOS `pasteboardFinishedWithDataProvider:` 配合 `changeCount` 区分「数据已供完」与「所有权易主」、X11 `SelectionClear`、Wayland `wl_data_source.cancelled`）触发 `OwnershipLost`，与 `set_offer` 成对，用于释放惰性提供所依赖的缓存与临时资源；未持有惰性要约时不触发（没有可失去的所有权的要约）。所有权丢失是**正常态不是故障**，走回调而不产出错误码。
- **`clear()` 与空写入语义相反**：`clear()` 是**主动清空**（清空后 `available_formats()` 返回 `Ok(空清单)`；错误口径 `ClipboardAccessFailed` / `ClipboardWriteFailed` / `GeneralNotSupported`）；而空文本 / 空图像 / 空字节 / 空清单的 `set_*` 是契约内 no-op、**保留既有内容**。二者并列写明以防误用。监听注册不是内容：`clear()` 清内容（要约即所有权声明，随内容一并清空），监听注册留存。
- **两条通道要约同构**：`ClipboardOffer` 与拖出侧 `DragOffer`（§8.9）字段形态一致（格式清单 + 同签名 `provide`），MIME 取值同出 `app/mime_types.h`——同一个 `provide` 回调可同时交给两条通道；两侧不合并（`event/` 不依赖 `app/` 的分层约束），取值一致由常量表保证。
- **平台接线现状（Win32）**：富格式（文件清单 / HTML / 自定义 MIME / uri-list）与惰性提供、所有权通知、变更监听、`clear()` 已接至 `src/aurora/window/detail/win32_clipboard.cpp`，经**进程级后端单槽**（`src/aurora/app/detail/clipboard_backend.h`）注入门面——单槽未登记即「本进程无富格式机制」，沿用 `ClipboardFormatUnsupported` / `ClipboardListenUnsupported`，不谎报。文件清单走 `CF_HDROP`（另在同一打开态内并存 `uri-list` 注册格式，两者是同一份语义的两种线上形态），HTML 按 `CF_HTML` 组帧，自定义 MIME 经 `RegisterClipboardFormat` 注册后按名读写；`CF_HDROP` 与 `CF_HTML` 的字节布局由零平台头折算层（`src/aurora/window/detail/clipboard_win32_translate.h`）承载，可在无头 CI 上逐字节断言。
- **平台接线现状（macOS）**：`src/aurora/app/detail/macos_clipboard.cpp` 把同一张函数表接到 `NSPasteboard` 的 general pasteboard——`text/plain` → `public.utf8-plain-text`、`image/png` → `public.png`、`text/html` → `public.html`、其余 MIME 以字面量作自定义 type；文件清单以 `NSURL` 数组写入（`public.file-url`）并在同一次写入中并存 `text/uri-list` 文本档，读取优先原生清单、缺失时回退文本档；惰性提供经 `NSPasteboardItem` + `NSPasteboardItemDataProvider`（`provide` 按请求的 MIME 逐条兑现），所有权丢失经 `pasteboardFinishedWithDataProvider:` 用写入后记录的 `changeCount` 区分「数据已全部提供」与「所有权易主」，只有后者触发 `OwnershipLost`。后端与窗口宿主无关（pasteboard 是应用级资源），门面首次查询后端时自举登记；**变更监听经 `changeCount` 轮询补齐**：`NSPasteboard` 没有系统变更通知，节拍状态机（`clipboard_change_poll.h`，节拍重读 + 稳定一拍派发一次，典型派发延迟不超过两个节拍）由 `MacOSSurface::poll_platform_events` 每帧驱动、`wait_events` 收敛到下一拍承担空闲期感知，无订阅者时零读取零唤醒；`set_change_listener` 槽位已填报（纯能力探针），`on_event` 请求 `ContentChanged` 在 macOS 上可用。
- **平台接线现状（X11）**：`src/aurora/window/detail/x11_clipboard.cpp` 把同一张函数表接到 X11 的 `CLIPBOARD` 选择（`Selection` 异步协议），桥由 `X11Surface::Impl` 持有，`install()` 失败即整条富格式通路降级并留 WARN（不谎报已有通路）。填的是**九枚**入口——`set_payload` / `get_payload` / `set_files` / `get_files` / `set_html` / `get_html` / `set_offer` / `available_formats` / `set_change_listener`；`set_text` / `get_text` / `set_image` / `get_image` / `clear` **刻意不填**，仍由门面走 `xsel` / `xclip` 外壳。两路落到同一枚 `CLIPBOARD` 选择，后写者接管（与 Win32「后写者接管该格式」同义）。**惰性提供天然成立**：`set_payload` / `set_offer` 只经 `XSetSelectionOwner` 声明所有权，数据在别的进程发 `SelectionRequest` 时才渲染送达；超过单属性直送上限的载荷双向走 **INCR** 分片（读入靠本窗口私有属性的 `PropertyNotify` 推进，写出发块靠请求方窗口的同名通知）。**变更监听**经 XFIXES 的 selection-owner 通知（含 client-close / window-destroy 两类），扩展不可用时 `set_change_listener` 如实返回 `clipboard-listen-unsupported`。**多窗口**：后端表是进程级单槽，由最近登记的存活桥接管，先关的窗口不拆仍在世窗口的通路；读本地内容必须落在当前 owner 桥——同步等待期间没人泵 owner 窗口的 `SelectionRequest`。
- **平台接线现状（Wayland）**：`src/aurora/window/detail/wayland_clipboard.cpp` 把同一张表接到 `wl_data_device` / `wl_data_source`。**不复刻 `wl_data_device`**——它每 seat 唯一、与拖放共用同一枚，故由拖放桥把 `selection` 的 `wl_data_offer` 与名称清单经 `set_clipboard_forwarder` 转交本桥，本桥只额外建 `wl_data_source` 并用那枚 device 的 `set_selection` 声明所有权。**写侧必须带真实输入 serial**：协议要求该 serial 来自本客户端某次真实输入，编造或复用陈旧值会被合成器静默拒绝，故无输入通路时如实报 `clipboard-write-failed` 而不声明。**读写节奏刻意不对称**：`get_payload` 在原地同步读完（管道读 + 墙钟超时），`wl_data_source.send` 则非阻塞、由帧循环的 `tick()` 逐帧推进（对端节奏不可控，同步写会钉死 UI 线程）。**变更监听恒支持**（`selection` 事件不需要额外扩展）；所有权丢失由 `wl_data_source.cancelled` 触发。`set_text` / `get_text` / `set_image` / `get_image` / `clear` 与 X11 同口径不填，仍走 `xsel` / `xclip`；多窗口同样是最近存活桥接管进程级单槽。
- **清空语义**：`clear()` 三腿均已接线（Win32 `EmptyClipboard`、Linux `xsel --clear`、macOS `pbcopy` 空输入重写 pasteboard）；macOS 上重写 pasteboard 会使既有惰性要约失效，provider 的 finished 回调按上述 `changeCount` 判定触发一次所有权丢失。
- **三件以 owner 窗口为投递目标**：`WM_RENDERFORMAT`（惰性提供）、`WM_DESTROYCLIPBOARD`（所有权丢失）、`AddClipboardFormatListener` / `WM_CLIPBOARDUPDATE`（变更监听）**都以剪贴板 owner 窗口为投递目标**——`OpenClipboard(nullptr)` 不建立 owner，延迟渲染因此没有投递目标。故它们随 `Win32Host` 存活而成立：owner 取**最近登记的存活窗口**（覆盖式登记），该窗口销毁即退位并触发一次 `OwnershipLost`；**无窗口时 `set_offer` 与 `on_event`（`ContentChanged`）如实报不支持**，这是平台事实而非降级。`WM_RENDERFORMAT` 处理期间剪贴板由请求方持有，本方不再 `OpenClipboard`，只提交数据。
- **接线后 `clipboard-format-unsupported` 的适用边界收窄**：只在「该平台确实没有对应格式」时成立；「本平台有但本库没实现」与「本平台没有」是两件事，混在一起就是谎报——与 `on_event`「无机制即如实报错」同款定调。
- **桌面四腿均已接线（Win32 / macOS / X11 / Wayland）**：X11 / Wayland 两桥落 `src/aurora/window/detail/x11_clipboard.{h,cpp}` 与 `wayland_clipboard.{h,cpp}`，与 Win32 / macOS 共用同一个进程级后端单槽与同一套门面语义，但各自按 selection 语义实现——X11 走 `TARGETS` 协商 + `SelectionRequest` 应答 + ICCCM `INCR` 双向分片，读入侧带墙钟超时（对端挂死不会永久阻塞帧循环）；变更监听靠 XFIXES 扩展，构建期要求 `libXfixes`（缺项 configure 期 FATAL），运行期扩展缺失则 `on_event` 请求 `ContentChanged` 时如实报 `ClipboardListenUnsupported`（XFIXES 事件在 `XEvent` 联合里没有成员，桥按结构体前导布局 `memcpy` 取一份，避免 union 类型双关）。Wayland 走 `wl_data_source` 写侧（非阻塞、逐帧 `tick()` 推进）与 selection 事件读侧；`wl_data_device` 每 seat 唯一，剪贴板桥复用拖放桥创建的那一枚，selection offer 的所有权转交剪贴板桥、MIME 名由拖放桥的转发器按增量送达；变更监听由 selection 事件恒支持。**Wayland 声明所有权需要真实输入事件 serial**（`set_selection` 的协议实参，libwayland 公开 API 不提供「当前 serial」查询）：表面在指针按键与键盘按键路径记录 `last_input_serial`，桥经 hooks 取用；无 serial 时 `set_payload` / `set_offer` 如实报 `ClipboardWriteFailed` 且不声明所有权——不伪造 serial 去赌协议合法性。文本 / 图像 / `clear()` 在 Linux 仍沿既有 `xsel` 路径（口径见上「清空语义」条），富格式与它们落到同一 CLIPBOARD 选择、后写者接管。
**仍缺位的方向**：wasm 与 Headless 无 OS 剪贴板机制，`Clipboard` 只走内建最小实现，富格式在其上如实报 `ClipboardFormatUnsupported`——「本平台有但本库没实现」与「本平台没有」仍不混谈。

**控件层（`TextInput` / `Text` / `RichTextEdit` 的主修饰键+C/X/V）**：这里的「主修饰键」指 Windows / Linux 的 Ctrl、macOS 的 ⌘，判定只经 `has_primary_modifier`（折算口径见 [`05-event-navigation.md`](05-event-navigation.md) §2.2）。这些快捷键路径无 `Result` 出口（`on_key_event` 返回 `void`），故失败经 `Diagnostics::warn(msg, where, code)` 上报——桥接 Logger 且进 `Diagnostics::report()` 收集，机器可读，与 `widget.cpp` / `timer.h` 既有口径一致。同时快捷键语义随失败收紧：

- **主修饰键+X 只在复制成功后才删选区**：剪贴板写入失败时保留选区与内容（剪切 = 复制 + 删除，复制没成就不该半程提交造成内容丢失）。
- **主修饰键+V 读失败视为空剪贴板**：不插入任何内容，同时上报 `Diagnostics::warn`。
- 只读态的降级路径（主修饰键+C / 主修饰键+X 仅复制、主修饰键+V 忽略）不变。

**测试侧 memory 后端（不在公共头）**：进程内 memory 后端整体位于 [`tests/framework/clipboard_memory_backend.h`](../../tests/framework/clipboard_memory_backend.h)，经内部接缝 [`clipboard_backend.h`](../../src/aurora/app/detail/clipboard_backend.h) 注册到与平台后端**同一张全通道函数表**——`set_text` / `get_text` / `set_image` / `get_image` / `clear` / `set_payload` / `get_payload` / `set_files` / `get_files` / `set_html` / `get_html` / `set_offer` / `available_formats` 全部由该表承载，不触碰系统剪贴板。公共头不再保留任何 test-only 成员，门面也不再有测试宏分支。

- 测试侧入口：`install()` 清空内容并安装（同时模拟「有变更监听机制」）、`reset()` 仅清内容、`remove()` 卸载并清空（返回此前是否安装）、`installed()` 查询安装态、`set_listen_supported(bool)` 模拟有无监听机制（不填 `set_change_listener` 字段即无机制）、`emit_change()` / `emit_ownership_lost()` 经 `clipboard::detail::fire_change()` / `fire_ownership_lost()` 与真实平台桥共用同一条派发路径。
- 被测的始终是产品代码本身：门面每个入口只做「表里有该字段则委托」的一次判断，不存在与平台路径并行的第二实现。
- 该后端随测试框架编译（`tests/framework/*.cpp` 由构建自动收集），不依赖 `AURORA_ENABLE_DEBUG`，Release 测试构建同样可用。

**Linux/macOS 实现（及为何测试不得断言系统剪贴板）**：非 Win32 平台经 `xsel`/`xclip`（macOS `pbcopy`/`pbpaste`）外壳进程中转（`popen`），并在作用域内把 `SIGPIPE` 置为忽略，避免工具缺失或无显示时子进程立即退出导致写已关闭管道把本进程杀掉。该路径的 selection 所有权是**异步**的（xsel 二次写入依赖既有守护进程交接、xclip 常驻等待读者），内容读回还受各工具的换行约定影响——因此**仓库测试禁止用系统剪贴板做内容断言**（既非确定，也不是 aurora 自身的契约）：`itest_text_selection` 的 Ctrl+C 复制用例改为先断言环境无关的选区范围，再经测试侧 memory 后端（`clipboard_memory::install()`）断言复制内容，用例末尾卸载；选区/焦点/按键消费断言不依赖该后端。

### 8.3 系统托盘

`SystemTray`（`app/system_tray.h`）的公共方法与状态（`last_balloon_message` / `context_menu_items`）全平台同一份（`src/aurora/app/system_tray.cpp`），平台壳按后端分派：

- **Win32**：经 `Shell_NotifyIcon` + 隐藏消息窗口实现，支持图标、气泡、激活回调 `on_activate` 与右键菜单。
- **macOS**：`NSStatusBar` 的 `NSStatusItem`（AppKit 细节在 `src/aurora/app/detail/macos_tray.cpp`）——`set_title` 映射状态按钮 tooltip；`set_icon` 映射状态栏图像（空路径回退应用图标、按 18×18 点归一）；`show` / `hide` 切换状态项可见性；`set_context_menu` 重建 `NSMenu`（子菜单、勾选、禁用、分隔符逐项映射，叶子点击按扁平索引路由回 `MenuItem::on_click`）；无菜单时状态按钮的 target-action 触发 `on_activate`。`NSMenu` 根与子菜单一律 `autoenablesItems = NO`，否则 AppKit 会按 responder chain 改写声明式的 `enabled`。
- **其余平台**：no-op（仅记录 `last_balloon_message`）。

**缺位平台必须可预判，不许只靠「建了看有没有出现」**：`SystemTray::is_supported()` 是静态能力查询
（Windows / macOS 为 `true`，其余含 Headless 为 `false`），宿主据此决定要不要建托盘 UI；缺位平台上
构造会打一条一次性 `AURORA_LOG_WARN`（说明是平台缺位、且应先用该位预判），避免「托盘没出现」被当成
应用代码 bug 静默排查。能力查询由组件自己给而不进 `PlatformCapabilities`——后者是全平台快照、
每加一位都要九家后端同步翻位，而「本构建有没有托盘」是编译期事实，与 `OsHotkeyRegistry::enabled()`
同款口径；两处各设一位会形成第二个真相源。

**气泡语义的平台折算**：macOS 没有「托盘气泡」概念，`show_balloon` 复用本库系统通知（标识 `aurora-tray-balloon`，见 §8.7）；该通路要求 `.app` 包，裸可执行文件下按结构化失败记 WARN，不谎报成功。

**回调 `lParam` 有两种编码，按注册版本解读**：图标以 `NIM_SETVERSION` 升到 `NOTIFYICON_VERSION_4` 后，回调消息的 `lParam` 是打包值——低 16 位才是事件（鼠标消息或 `NIN_*`），高 16 位是图标的 `uID`；未升级时 `lParam` 是整值事件。故 `on_activate` 与上下文菜单的触发判定必须先取版本再取位段（`src/aurora/app/detail/tray_events.h` 的 `classify_tray_callback`），按整值比较鼠标消息会让两条路径在真实 shell 下静默失效。一次真实左键对应 4 条回调（`NIN_POPUPOPEN`、`WM_LBUTTONDOWN`、`WM_LBUTTONUP`、`NIN_SELECT`），故版本 4 分支只认 `NIN_*` 三个事件、且须排除 `uID` 不匹配的回调，否则一次单击会重复触发。

### 8.4 菜单、快捷键、命令与显示

| 头文件 | 能力 |
|:---|:---|
| `app/menu.h` | 菜单（`MenuBar` 控件的数据层；`MenuModel` 单一真源） |
| `app/native_menu_bar.h` | **原生菜单栏门面**（进程级单槽，Win32 `HMENU` / macOS `NSMenu` 桥，见下文） |
| `app/shortcuts.h` | 快捷键注册 |
| `commands.h` | 命令模型与注册表（快捷键 / 菜单 / 命令面板的统一真源） |
| `widget/command_palette.h` | 命令面板（模态浮层，模糊检索并执行命令） |
| `app/os_hotkey.h` | **OS 级全局热键**（无焦点时也触发，见 §8.6） |
| `app/notification.h` | **跨平台系统通知**（Win32 气球 / XDG 桌面通知，见 §8.7） |
| `app/display.h` | 显示设备与 DPI 查询 |

**命令是唯一真源**：`CommandRegistry`（`commands.h`）持 `Command{ id, title, icon, category, action, default_binding, scope, enabled, when_label }`。`bind_shortcuts(ShortcutRegistry&)` 与 `to_menu_items()` 是它面向快捷键与菜单的两个**投影**，命令面板是第三个消费方；三者共用 `invoke(id)` 出口，故启用条件与空动作判定单点生效。启用条件为两段式：`enabled` 谓词承担运行期判定（空 = 恒启用），`when_label` 仅作展示 / 序列化标签（**不参与求值**，也不解析条件 DSL）。`to_json()` 产出 `{"commands":[…]}` 自描述信封供工具面枚举；`search()` 与工具面共用 `command_fuzzy_score()`，故 AI 检索与用户检索次序一致。

**菜单数据模型的单一真源（`MenuModel`）**：菜单数据此前与行为、渲染提示混装在同两个结构里——`MenuItem`（`app/menu.h`）装 `on_click` 行为 + 数据 + `shortcut_text` / `icon` 渲染提示，`Menu`（`widget/menu_bar.h`）装顶级菜单名与下拉项，二者被自绘 `MenuBar`、`Modifier` 层的 `ContextMenuNode` 与 `SystemTray` 三方共用。原生菜单桥（Win32 `HMENU` / macOS `NSMenu` / Linux appmenu）需要的不是「再抄一份菜单 API」，而是**同一个模型的多投影**（与 `CommandRegistry` 的「单一真源 + 快捷键 / 菜单 / 命令面板三投影」同款范式），因此提取纯数据模型：

- `MenuModel`（`app/menu.h`）只承载数据：`id`（稳定标识，可空）、`label`、`enabled`、`checkable`、`checked`、`shortcut_text`、`separator`、`children`。**不含** `on_click`（行为留在 `MenuItem`）与 `icon`（渲染提示留在 `MenuItem`）。顶级菜单与菜单项**共用一套模型**：顶级菜单标题落在 `label`、其下拉项落在 `children`。
- 投影函数（`app/menu.h` 声明）：`to_menu_model(const MenuItem &)`、`to_menu_model(const Menu &)`（`title` → `label`、`items` → `children` 递归）、`to_menu_models(const std::vector<Menu> &)`（菜单栏整体投影，顺序逐位保真）、`from_menu_model(const MenuModel &)`（回转，`on_click` / `icon` 为空——供原生桥按 `id` 反查命令后自行接线行为）。四者均为无副作用纯函数。
- **`id` 是原生桥的前置条件**：自绘路径靠指针身份路由点击即可，原生路径跨菜单重建只能靠稳定标识，故 `MenuItem` 与 `Menu` 各增一个 `id` 字段（默认空串，自绘路径忽略、零参与）。
- **文案词条在数据层持有、投影时解析（单一真源口径）**：`Menu::title_source` / `MenuItem::label_source`（各配 `has_*` 表态位与 `localized(...)` 工厂）持有 `LocalizedString` 词条源；投影函数提供带 `(const MessageCatalog &, const Locale &)` 形参的重载，解析结果落在 `MenuModel::label` ——原生菜单桥、`SystemTray::set_context_menu` 的解析重载与自绘 `MenuBar`（布局期按作用域 locale 刷新，与 Chip 等展示属性同口径）读**同一份源、同一份解析规则**，locale 变化后重新投影 / 重设即完成热切换。无词条源的项沿用已存字面文本；本口径遵守上文「不建平行菜单 API」约束（关联 `SPEC.FEAT.APP.NATIVE-MENU-BAR.001`）。
- 自绘路径**零改动**：`MenuBar` / `ContextMenuNode` / `SystemTray` 的既有字段、构造与绘制命中逻辑一行不动，`MenuModel` 投影是新增加的消费路径。自绘与原生「二显一存」——同一份模型，任一时刻只有一条渲染路径生效。

**原生菜单栏桥（`app/native_menu_bar.h`，Win32 / macOS 已落地）**：`MenuModel` 的第二条渲染路径。`NativeMenuBar::instance()` 是进程级单槽门面（懒构造单例，禁复制 / 移动）：`install(const std::vector<MenuModel> &)` 返回 `Result<void>`——**重复调用替换旧树**（先卸旧再装新，不叠加）、**空表等同清空**（成功而非错误）、平台无机制时返回结构化错误；`uninstall()` 幂等（销毁原生菜单对象、断开窗口关联）；`is_installed()` 报最近一次净结果。点击路由**只认 `MenuModel::id`**：门面持一个 `CommandRegistry *`（由 `Application` 构造期自动登记，应用无需手动接线），原生点击按 `id` 反查 `CommandRegistry::invoke`，与自绘投影共用同一个出口。分层与各层纪律：

- **能力位**：`PlatformCapabilities::native_menu_bar` 取机制存在性语义（与 `system_drag_in` / `system_drag_out` 同款，只答「机制在不在」）——`Win32` / `D3D11` 为 `true`（同一 `HMENU` 宿主），`MacOS` 为 `true`（应用级 `NSMenu` 桥已接线），`X11` / `Wayland` / `Glfw` / `Wasm` / `Headless` 一律 `false`：Linux 无 OS 级菜单栏机制（GNOME 已取消全局菜单、KDE DBusMenu 需本库没有的 DBus 客户端）不落桥。能力缺位的平台 `install()` 返回 `native-menu-unsupported`（机制在但装不上返回 `native-menu-install-failed`，均 `retryable = false`），应用回落自绘 `MenuBar`，不静默也不谎报。
- **折算层（零平台头）**：`src/aurora/window/detail/menu_bar_translate.{h,cpp}` 把 `MenuModel` 树摊成平台无关扁平项表 `FlatMenuItem{ depth, parent_index, separator, checkable, checked, enabled, label, shortcut_text, id }`——`flatten_menu_models()` 是**前序遍历纯函数**（子项紧跟父项、字段逐值透传、空 `id` 照常建出），两座平台桥共用同一份换算，不存在两套次序。该层只引 `core/result.h` 不引任何平台头，故在含无头 Linux 的全部 CI 作业上编译并被 `utest_menu_bar_translate` 逐值单测。
- **渲染通路单槽**：折算层持可注入的 `MenuBarBackend` 函数表（`install(items, on_click)` / `uninstall()` / `is_installed()`，进程级单槽）——真机上由平台桥登记，无头单测里由伪造后端登记，**两侧走同一条代码路径**：被测的是产品代码本身而非它的复刻，这是「无头 CI 证明不了的只剩平台接缝」纪律在菜单域的落点。
- **Win32 桥**：`src/aurora/window/detail/win32_menu_bar.{h,cpp}`——`CreateMenu` / `AppendMenu`（`MF_POPUP` 挂子菜单、`MF_STRING` 挂终端项）/ `SetMenu` 建树，`WM_COMMAND` 由 `Win32Host` 现有消息泵收下后按命令基址 `AURORA_WIN32_MENU_COMMAND_BASE` 反查 `id` 回投；桥实例由 `Win32Host::Impl` 唯一持有（与无障碍桥、输入法桥、系统拖放桥同款纪律，防多份窗口映射分裂），窗口销毁期先摘菜单再放窗口。
- **macOS 桥**：`src/aurora/window/detail/macos_menu_bar.{h,cpp}`——装到**应用级** `NSApp.mainMenu`（macOS 的菜单栏归应用而不归窗口，故无宿主引用计数、无窗口绑定，进程内单份即为平台事实）；终端项挂 `target/action`，`MenuModel::id` 经 `representedObject` 携带、点击时取回回投；`setAutoenablesItems:NO` 让 `enabled` / `checked` 严格跟随模型（AppKit 的自动启用会按 responder 链改写状态，与「模型单一真源」冲突）；`separator` 走 `+separatorItem`，`checkable + checked` 映射 `NSControlStateValueOn` 并在点击时就地把状态与模型一起翻转；`shortcut_text` 以 `"\t"` 拼在标题后仅供显示，**不合成 `keyEquivalent`**（快捷键的真源是 `ShortcutRegistry`，菜单键位若另建一套会立刻出现两个真源）。后端在首个窗口建出时静态登记一次（`MacOSSurface::Impl::create_window`），无窗口时 `install()` 因能力位与后端双闸返回 `native-menu-unsupported`。
- **`id` 是硬前提**：原生路径跨菜单重建只能靠稳定标识路由点击。空 `id` 的项**照常建出、照常显示，但点击不回投**，只留一条 WARN 诊断——不静默丢弃（菜单看着建好却点不动最难排查），也不伪造 id（重建后会错位）。无登记注册表（无头 / 未接线）同口径：菜单照建，点击不路由留 WARN。两座桥的 WARN 文案逐字一致（`menu item clicked but its id is empty; click ignored`）。
- **真机接缝**：`tools/verify/win32_menu_bar_live_probe.cpp`（`AURORA_BUILD_VERIFY_TOOLS` 口径、不进 CTest）真机核验能力位、`HMENU` 建树与层级保真、点击回投、空 `id` 不回投、非本桥命令 id 不消费、重复 `install` 替换与 `uninstall` 摘除；`tools/verify/macos_menu_bar_live_probe.mm` 在 macOS 真机核验同一组语义（`NSMenu` 建树与层级、`representedObject` 回投、勾选态翻转、空 `id` 不回投、重复 `install` 替换、`uninstall` 摘除，共 23 项断言）。

**接线**：`Application::commands()` 返回注册表；`app.commands().bind_shortcuts(app.shortcuts())` 一行把默认快捷键接入。绑定为**显式**而非 `run()` 内自动执行——否则 `run()` 之后注册的命令会静默失效。`Application` 在 `dispatch*` 入口统一暴露「当前焦点管理器」（`current_focus_manager()`），快捷键动作与控件回调内同样可取到，模态弹层据此完成焦点陷阱。原「命令式逃生舱」`aurora::imperative::run_raw`（`imperative.h`）与命令系统无关。

**派发来源与既有匹配语义的边界**：`ShortcutBinding::action` 保持无参闭包，命中判定（`ShortcutScope::Global` / `Focus` 作用域、`KeyCombo::matches` 修饰位口径、命中即消费的后果）**一律不变**——活动窗口查询只做「把派发链上已知的来源传到调用方」，不参与「算不算命中」的重算，也不给闭包加来源形参（那会牵动全部既有调用点改签名）。记账位置**早于** `ShortcutRegistry::handle`，故快捷键闭包内调 `Application::active_window()` 拿到的是本次派发的目的窗口；命令落点等消费侧据此把动作路由到来源窗，不必各自维护一份与 OS 活动态可能分叉的代偿状态。

**快捷键可重绑（宿主覆盖表的启动重放）**：框架侧为此提供两个入口，二者组合才闭合——`KeyCombo::from(text)` 把覆盖表里的组合键文本反解成 `KeyCombo`，`CommandRegistry::set_binding(id, combo)` 把反解结果回灌到该命令的 `default_binding`（`id` 未注册返回 `false`）。前者与 `to_string()` **逐字节往返**：可解析的形态就是 `to_string()` 输出的那批串（不额外支持别的写法，否则组合键的显示串规范就有两份），修饰次序**不敏感**（`"Shift+Ctrl+P"` 与 `"Ctrl+Shift+P"` 同解，产出仍走 `to_string()` 的规范序），畸形输入**一律**回 `std::nullopt` 而**不**回落成「修饰位 + 空主键」的假有效值——回落会把「这一条没配上」伪装成「配上了某个键」，宿主按覆盖表重放时该条目会静默消失且不留痕迹。后者**只改绑定**：除 `default_binding` 外不动任何字段（`title` / `icon` / `action` / `category` / `scope` / `enabled` 谓词 / `when_label`），也不改变注册次序——改绑定此前只有 `add(Command)` 一条路，而它是**整条覆盖**语义，宿主重述一遍就得把 `enabled` 谓词这类「取得到、复制不了语义」的字段抄全，漏抄即静默的能力丢失。已 `bind_shortcuts` 过时 `set_binding` 连带把该条在快捷键表里的绑定换成新组合键（先撤后建），使命令表与快捷键表两个投影不各持一份真值；尚未投影过则是纯数据变更，由下一次 `bind_shortcuts`（幂等重建）生效。宿主侧的处置口径是「逐条解析、该条失败只留痕并跳过、其余照旧」——一条畸形覆盖不得挡住启动。

**命令面板键位**：`CommandPalette` 打开时把自己的作用域压入 `FocusManager`（子树内**唯一**可聚焦控件是搜索框，故左右方向键仍落到搜索框做光标移动、上下方向键不引发焦点跳转）；Enter 经搜索框的提交回调执行选中项；Esc / ↑ / ↓ 经打开期临时注册的快捷键绑定接管（依赖注册表已 `bind_shortcuts`，未接线时这几键不可用，面板以 WARN 提示）。Space 只经文本输入落字，不触发执行。命令清单可经 `to_json()` 序列化并由 MCP 工具面枚举，见 [`08-tooling.md`](08-tooling.md) §7.1。

**`KeyCombo::matches` 的匹配语义：只比可按住的位**。`ModifierKey` 把「可按住的修饰位」（`Shift` / `Control` / `Alt` / `Meta`）与「键盘锁定态位」（`NumLock`）建模在**同一个字节**里，而四个后端都会在事件上盖章锁定位（Win32 读 `GetKeyState(VK_NUMLOCK)` 的 toggle 位、X11 折 `Mod2`、Wayland 查 `XKB_STATE_MODS_LOCKED`、GLFW 键盘路径查 `GLFW_KEY_NUM_LOCK`）。匹配前两侧都先与 `AURORA_MODIFIER_PRESSABLE_MASK` 取子集，锁定态位两侧一律屏蔽——否则 `NumLock` 开着时**任何**未登记该位的应用内快捷键恒不匹配，是整层静默失效（与焦点、作用域无关）。取完子集后、比较之前，两侧各再经一次 `fold_primary_modifier`（折算口径见 [`05-event-navigation.md`](05-event-navigation.md) §2.2），最后**仍按等式**比较：于是 macOS 上以 `Control` 申报的组合同时命中物理 Ctrl 与 ⌘，非 macOS 构建这一段为恒等、算式逐字节不变。四个配套常量（`event.h`）：

| 常量 | 含义 | 纪律 |
|:---|:---|:---|
| `AURORA_MODIFIER_PRESSABLE_MASK` | 可按住的位并集（四个） | 判定「某修饰键是否按下」用单个位即可，无需本掩码；本掩码专用于**位集的整体比较** |
| `AURORA_MODIFIER_LOCK_MASK` | 键盘锁定态位的并集（当前只有 `NumLock`） | **新增锁定类位（`CapsLock` / `ScrollLock` 等）时必须并入本掩码**，否则该位会落进两掩码之外的缝隙、在按位比较中继续污染结果 |

两者应恒为 `ModifierKey` 全部已定义位的一个**无余划分**（并集全覆盖、交集为 0），该恒等式由 `utest_shortcuts` 的位集自证用例钉住——新增锁定位时那条用例会要求同步。

其余四条口径均为刻意决定，不得顺手改：

- **仍是「相等」而非「包含」**：`Ctrl+O` 不匹配 `Ctrl+Shift+O`。这是 Qt `QKeySequence` / WPF `KeyGesture` / Flutter `SingleActivator` 的共同语义；改成包含会让所有「更具体组合优先」的注册表失去区分度。
- **注册侧的锁定位不可表达**：`KeyCombo{Control | NumLock, K}` 里的锁定位被忽略（等价于 `Control+K`）。`matches` **刻意不加断言、不加日志、不返回 `Result`**——它在每条按键消息上被调用，热路径里的噪声比它想防的错更贵，该口径由 `matches` 的文档注释承担。`to_string()` 不列锁定位，与此恰好一致。
- **不引入 per-combo 的「要求 NumLock 开 / 关」字段**：当前无任何消费者需要，属扩大 API 预算。若将来需要，应另立字段并走一次独立的公共 API 变更。相应地**不新增匹配档位 / 枚举参数**，保持单一算式，避免同一字段出现两个真值源。
- **macOS 上 `Control` 与 `Meta` 两种申报同解**：折叠把两枚物理位并成一枚主修饰键位，故 `{Control, X}` 与 `{Meta, X}` 无法区分（注册序先命中者胜），物理 Ctrl 也读作主修饰键。这是折叠口径的固有代价，与 Qt / GTK 同款；真要区分二者的场景是 OS 级全局热键，那张表按物理位申报、不经折叠（§8.6）。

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

事件侧契约（`TextCompositionEvent` 字段口径、preedit 不进 `value()`、候选窗定位盒）见 [`05-event-navigation.md`](05-event-navigation.md) §2.4；本节只记平台壳的接线。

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

**构建期门**：协议胶水由 `wayland-scanner` 从 `wayland-protocols` 的 `text-input-unstable-v3.xml` 生成，缺失即宏 `AURORA_HAVE_WL_TEXT_INPUT=0`、桥体整段裁切（软探测，不报配置期红灯，见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md) §3.2）。

**对象生命周期**：`zwp_text_input_manager_v3` 在 `on_global` 绑定；`zwp_text_input_v3` 对象在本 `seat` **首次 offer keyboard 能力**时创建（v3 按 seat 建模，一个表面一个输入对象）。合成器不发布 manager（**WSLg Weston 实测即如此**）→ 整桥缺席、零协议请求，连接健康，属合法降级形态。

**enable 判据**（`ti_refresh_enable()`，由 `present()` 与 `poll_platform_events()` 双路 `refresh_ime_input_state()` 驱动）：`want = 键盘焦点在本表面（enter/leave 维护）∧ provider 报非零插入点盒（焦点在文本控件）`；`want == 当前态` 即去重不发，故静态界面每帧零协议流量。enable 时随一次性 `set_content_type(NONE, NORMAL)`（密码框等专用 hint 留待控件自描述出现时映射）；provider 未接线视为不接管（保持 disable，与 Win32 未接 provider 时仅剩系统默认行为对齐）。

**插入点盒**：`ti_update_cursor_rect()` 逻辑 dp → 表面本地物理 px（x/y 向下取整、宽高向上取整，与 `set_cursor_rectangle` 的 buffer_scale 口径一致），与上一盒逐字段去重、仅 enabled 时发送——每帧 present 都走此路径，去重是硬要求。`enter` 事件清空全部去重缓存（v3 语义：enter 后服务端状态视图重建，enable/content_type/盒须随下次刷新重发）。

**事件折算**：`preedit_string` → `ime::make_preedit_state_utf8`（字节下标 → 码点契约，与 Win32 同一纯函数层）；`commit_string` → `TextCompositionEvent.committed`（空 commit 只清 preedit、不发事件）；`leave` 带残留组合串 → 全默认字段空事件 = 控件 `cancel_composition`（与 Win32 失焦取消同收敛路径）。`delete_surrounding_text`：本端从不 `set_surrounding_text`（空上下文），非零回删请求折算成 `ArrowLeft`×before + `Backspace`×after 的 `KeyEvent` 对交控件处理（与物理退格同一派发路径，不旁路选择/剪贴板逻辑），单侧上限 64 防恶意大值刷帧。

---

### 8.8 Socket 操作层（`aurora::net`）

`include/aurora/net/blocking.h` + `src/aurora/net/socket.cpp` 是全仓**唯一**的 Winsock2 / BSD socket 适配落点：公共头零平台 socket 头，`#include <winsock2.h>` / `<sys/socket.h>` 只允许出现在该 `.cpp`（验收 grep 判据见 ）。范围收敛为「Inspector 工具链 + 本机 AI 交互」所需：**地址族由 `Endpoint` 决定**（IPv4 / IPv6 同一条 `connect` / `bind` 通路，`*_loopback` 两枚工厂仍固定绑 `127.0.0.1`，都不经 DNS）、同步阻塞 + 显式超时、失败一律 `Result<T>` + 表驱动 `net-*` 错误码（`ERROR_CATALOG.md`，message 携带 OS 原生码）。

该同步面按提案  §4 归位为 `aurora::net::blocking` 子命名空间，**仅供非 UI 线程的工具与测试宿主**（`InspectorServer` 工作线程、`tools/` 服务器与探针、单测里的回环桩）——面向使用者的路径一律走 §8.8.11 起的异步传输族，阻塞语义不得再渗回 UI 侧。旧名 `aurora::net::{StreamSocket,Listener}` 已移除，迁移时直接改用 `aurora::net::blocking` 同名类型（成员逐名不变）。

两个类型（外加一枚库内细节）：

- `detail::Session`（`src/aurora/net/detail/runtime.h`，**非公共面**）：作用域式运行时 RAII。Windows 腿引用计数配对 `WSAStartup`/`WSACleanup`（首个构造初始化、末个析构清理，嵌套/并存安全）；POSIX 腿零成本占位、`ok()` 恒真。不可拷贝/移动（纯作用域 guard）。公共面不再要求使用方自备它：`aurora::net::blocking` 在创建任何句柄前先钉住一枚**进程级、只申请不归还**的运行时引用（`src/aurora/net/socket.cpp` 的 `runtime_pinned()`，理由见 §8.8.16），引擎与传输层则各持一成员随自身生命周期收敛。
- `blocking::Listener`：`listen_loopback(port, backlog)`（只绑 `127.0.0.1`；port=0 由系统分配、`port()` 回报实际值）、`bind(endpoint, backlog)`（地址族取自 `Endpoint`，绑非回环地址即接受跨机连接，**访问控制交回调用方**）、`wait_readable(timeout) -> Result<bool>`（select 可中断等待，`false` = 纯超时非错误，两平台 nfds 差异内部消化）、`accept() -> Result<StreamSocket>`、`native_handle()`（借出原生句柄、不转移所有权，交 `wait_ready`/事件源注册口并入等待集）、`close()` 先 `shutdown(both)` 再关（唤醒并终止另一线程阻塞中的等待，`InspectorServer` 停机场径）。**并发停机是有定义的契约**：句柄与端口按原子发布，`close()` 以一次原子交换兼做「判有效」与「发布无效」，任意数量的并发调用中恰有一个执行 shutdown / close；`wait_readable()` 与 `accept()` 各取一次句柄快照、整段系统调用不重读成员，读到无效快照即按既有失败口径回报。`native_handle()` 借出的仍是未 `close()` 期间的瞬时值，并发停机期间不保证后续系统调用仍落在该监听口上。
- `blocking::StreamSocket`：`connect_loopback(port)`、`connect(endpoint)`（地址族取自 `Endpoint`；端口 0、本机 IPC 形态、无地址占位都在发起系统调用前落 `net-endpoint-invalid`——**同步阻塞面按既有裁决只承载 TCP 流**，本机 IPC 归异步传输族（§8.8.15），把同一地址形态在两个面上做成两种结果比统一拒掉更难排查）、`set_io_timeout(milliseconds)`（**毫秒统一口径**：Winsock 收 DWORD 毫秒、POSIX 收 `timeval`，形态换算封闭在实现侧——按平台字节形态误传会把 5 秒执行成 5 毫秒，本层的存在理由）、`read_some(span) -> Result<size_t>`（**0 = 对端有序关闭**，与错误态严格区分；超时落独立码 `net-recv-timeout`）、`write_all(span)`（内部 ≤1MiB 分块写满，`send` 返回值窄化一次解决）、`is_loopback_peer()`（服务端访问控制判据：`127.0.0.0/8` 全段 + `::1` + IPv4 内嵌形态 `::ffff:127.x`）、`peer_endpoint() -> Result<Endpoint>`（`getpeername` 还原为值类型，地址族与端口都带回来）、`native_handle()`（借出原生句柄、不转移所有权，同 `Listener`）。

链接面：`ws2_32` 随核心 `aurora` 目标在 Windows 无条件 `PUBLIC` 传导（见 `BUILD_OPTIONS.md`），各消费者不再散挂。Emscripten 腿经其 BSD socket shim 编译，但浏览器运行时无真实监听语义，Inspector 相关用例在 wasm 构建下按 `AURORA_TEST_SKIP` 退避。回归：`utest_net_socket`（行为契约 + 迁移期别名同体）+ `utest_inspector_client`（超时平台形态）。

#### 8.8.1 底座值类型：端点与取消令牌（已落地部分）

`include/aurora/net/address.h` 与 `include/aurora/net/cancellation.h` 是通用网络栈的第一批落点。两者都不引入平台 socket 头，也**不改变**上一段所述同步传输面的当前范围（`*_loopback` 两枚工厂仍固定绑回环；地址族无关的 `connect` / `bind` 通路见 §8.8.6）。

- `Endpoint` / `AddressFamily`：一条字节流「去往或来自何处」的纯值类型。**解析与规范化由仓内手写、不经 `inet_pton`**——同一输入在 Win32 / POSIX / Emscripten 上必须给出同一结果与同一条诊断（§12.2 一致行为判据；交给 libc 等于把「哪些畸形串被谁容忍」交给各平台实现）。判据要点：IPv4 禁前导零（避开八进制歧义）；IPv6 支持 `::` 压缩与内嵌 IPv4 尾段，输出按 RFC 5952 规范化（小写、去前导零、最左最长零游程压缩，故 `0:0:0:0:0:0:0:1` 与 `::1` 判等）；方括号形态只服务 IPv6 且**不得内嵌端口**（`"[::1]:8080"` 直接拒）；zone id 仅在 link-local（`fe80::/10`）上合法；回环与通配判定**按解析后的地址族与二进制值**而非字符串（`"localhost"` 是名字、不是地址）；回环判据在 IPv6 上有**两条**：`::1`，以及按 RFC 4291 §2.5.5 **跟随内嵌 IPv4 段**的 `::ffff:127/8`——双栈监听口上的同机连接在内核里就登记成这个形态（WSL 腿实测 `getpeername` 回报 `::ffff:127.0.0.1`），只认 `::1` 会把本机连接误判成远端，`is_loopback_peer()` 一类判据随之全线失真，因此该规则唯一落点在 `Endpoint::is_loopback()`，同步面与异步面的对端判定都只做「取对端 → 问它」；本机 IPC 路径在值类型层就受 `AURORA_NET_MAX_LOCAL_PATH` 与 NUL 约束，但该上限取的是**最宽一条腿**的 `sun_path` 容量（108 与 104 两档），故它只是第一道闸：装配 `sockaddr_un` 时按本平台实际宽度再判一次，超出即在系统调用之前落 `net-endpoint-invalid` 并在 `detail` 里写明本腿上限（见 §8.8.15）。端口 `0` 在值类型里合法并表达「由系统分配」，语境合法性由 `bind()` / `connect()` 分别判——值类型不预判用途。默认构造的无效占位在 `is_loopback()` / `is_unspecified()` 上一律 false（全零字节不参与语义判定）。`is_multicast()` 与 `is_loopback()` 同源，也按解析后的地址族与二进制值判：IPv4 落 `224.0.0.0/4`（`RFC 5771` §2）、IPv6 首字节 `0xFF`（`RFC 4291` §2.7）；广播地址（`255.255.255.255`）**不是**组播，本机 IPC 路径与无效占位恒 false（判据供 §8.8.14 的组地址校验使用，不在值类型里做任何套接字动作）。
- `Cancellation`：异步网络操作的取消令牌，共享状态句柄（拷贝即共享同一状态，`shares_state_with()` 可断言）。三条契约：**取消不抛异常**，一律以 `Result<T>` 的 `net-cancelled` 抵达调用方；**钩子至多一次、且在调用线程同步执行**——引擎据此把「释放句柄」排在「投递取消结果」之前，顺序反了会让回调里就地重连撞上刚被占满的句柄表；**取消先于登记时钩子立即触发**，不留「登记即失效」的窄竞态（那类缺陷只在真实网络延迟下现形）。它与既有 `Task::cancel()` 的「回调不再触发」**刻意不同**：协程帧只能靠 `resume` 前进到 `co_return` 正常析构，「不恢复」等于泄漏帧。
- 错误码：`net-endpoint-invalid`（`message` 携 `detail=` 指明被拒原因）、`net-cancelled`（`retryable = true`，供重试与策略判定直接消费）。
- 回归：`utest_net_address`（解析、规范化、校验与判等黄金判据）、`utest_net_cancellation`（含跨线程钩子落点与钩子内重入不死锁）。

#### 8.8.2 事件源注册口（`aurora::app::EventSourceRegistry`，底座）

网络栈 L0 宿主集成层的通用就绪通知底座（`include/aurora/app/event_source_registry.h` + `src/aurora/app/event_source_registry.cpp`）：把「一个可等待句柄 + 就绪回调」汇成一张待等待表，供第三方非阻塞会话（libssh2、DBus 一类）与库自带的 poll 线程引擎共同复用。**缺省驱动方是 §8.8.4 的常驻引擎线程**（本库各平台腿的统一形态）；自带等待集的宿主调 `set_host_driven(true)` 接管，引擎随即只等自己的唤醒通道。提案  §2 的逐平台并入点与 §18 定案 1 的竞态契约仍然有效，但**仓内宿主不再各自并入**（理由见 §8.8.5 与提案 §16 第 12 项）。

- **平台无关且位于 `net/` 之下**：本 `.cpp` 不出现任何平台 socket/poll 头（`winsock2.h`/`poll.h` 唯一落点仍是 `src/aurora/net/socket.cpp`，不变量不破）。真正的「阻塞直到某些句柄就绪」经三枚可注入接缝表达——`set_poller(Poller)`（等待实现，由 net 引擎层或测试安装）、`set_dispatcher(Dispatcher)`（主线程投递实现，缺省为就地同步执行——这是本接缝的显式缺省，宿主要「回主线程」语义须装 `MainQueue::post` 形态；库内引擎即如此）、`set_change_notify(ChangeNotify)`（表变动与驱动方转变的通知，归常驻等待方独占，判据见 §8.8.4 投递纪律 ②）。自带等待集的宿主不装 `Poller`、改走 `sources()` 取快照 + `dispatch(ready)` 投递。无 fd 语义的腿（wasm）在**构造期**把 `event_source_supported()` 置假（编译期事实只落一处，公共头维持零 `#ifdef`），此后 `register_source` 一律回 `net-platform-unavailable`，`wait_and_dispatch` 在未装 Poller 时同码，均**不忙等、不假降级**。
- **句柄生命周期与三条竞态契约（§18-1，规范性）**：`register_source` 返回 move-only RAII 句柄 `EventSourceRegistration`，析构即注销且**幂等**、移动后源转空态、其析构不再触发二次注销。注销语义 = **停止产生新回调**：`dispatch` 在锁内只快照待投递闭包（`shared_ptr` 按值捕获令条目独立于注册表存活），**释放锁后**才逐个投递——因此已进入 `Dispatcher` 队列的一次尾批仍会抵达一次（回调载荷须由使用方以弱令牌保护宿主），但此后新的 `dispatch` 不再为该令牌产生回调。需连尾批一起作废另用 `cancel_pending()`（置条目的 `cancelled` 原子位），该调用与析构**互不隐含**：前者只作废尾批、不影响后续投递；后者只移除快照条目、不作废已入队尾批。回调内可安全再注册/注销（投递在锁外）。
- **令牌关联**：同 `handle` 可多次登记、各自持独立令牌与回调（`next_token()` 单调、从 1 起、0 留空态）；宿主等待回来后按令牌回填 `ReadySource`，注销后重登记取新令牌、旧令牌的迟到就绪不会误触发新条目回调。
- **进程级单例刻意不析构**：本表的存续期必须覆盖**整个静态析构阶段**。常驻引擎先构造完自己、再在 `ensure_started()` 里首次触到本表，按「构造完成逆序析构」的口径本表反而先死，而 `~PollEngine` 在退出路径上收敛线程时要经 `set_change_notify` 回收接缝——给一枚已析构的 `mutex` 加锁即未定义行为（MinGW 腿实测为退出时段错误）。表里只有 `std::function` 与计数，没有任何需要归还给操作系统的资源，故泄漏没有代价；把正确性寄托在「谁先被碰到」上才有代价。
- 错误码：复用 `net-platform-unavailable`（本次新增，`retryable = false`；`hint` 指向 `Engine::capabilities()` 查询与能力矩阵）。
- 回归：`utest_app_event_source_registry`（有效句柄与 `-1`/不支持腿的拒绝、就绪回调「抵达次数 == 就绪次数」、原生宿主无 Poller 走 `sources()`/`dispatch()` 的通路、`unregister` 与 `cancel_pending` 在排程 Dispatcher 下的尾批分岔、移动不双重注销、同句柄重登记取新令牌、`host_driven` 两次转变都通知常驻方）。引擎侧的互斥落地判据见 §8.8.4 的 `utest_net_engine`。

**逐平台等待集并入 = 宿主可选项，仓内宿主一律走引擎线程**（裁决与理由见 §8.8.5；提案 §16 第 12 项）：本注册口对外提供的就是这条可选项——自带循环的宿主（含嵌入本库的第三方事件循环）装 `set_host_driven(true)` 后自行 `sources()`/`dispatch()`，其余腿由常驻引擎驱动，回调一律经 `MainQueue` 回到值班循环。

#### 8.8.3 事件驱动就绪基元（`aurora::net::wait_ready`，底座）

`include/aurora/net/poll.h` + 实现在 `src/aurora/net/socket.cpp`：给一组 `{句柄, 关注方向}` 阻塞到部分就绪或超时的**多句柄、四向（读/写/错误/挂断）事件驱动等待基元**。它是 §8.8.2 注册口 `Poller` 接缝的具体实现来源（引擎与测试都把它包成 Poller 装入），也是未来 poll 线程引擎与第三方会话共用的一条底座——刻意与 `blocking::Listener::wait_readable`（单句柄、`select`、同步回环）分工：本基元**只做等待、不碰协议语义**，不知道句柄背后是 socket、管道还是 DBus 描述符。

- **平台 socket/poll 头唯一落点不破**：POSIX `poll` 走 `<poll.h>`、Winsock `WSAPoll`/`WSAPOLLFD` 走 `<winsock2.h>`，两者都只在 `src/aurora/net/socket.cpp` 出现（不变量继续成立；`<poll.h>` 本就在受限清单之外，但 `WSAPoll` 依赖 `winsock2.h` 故必须落在此 TU）。`net/poll.h` 零平台头。
- **就绪语义定见**：返回向量与入参 `PollDescriptor` **等长同序**（第 `i` 项描述第 `i` 句柄），第 `i` 项 `handle < 0` 时该槽恒全 false 且**不进系统调用**——一个坏句柄不毁整批等待（POSIX 负 fd、Windows 传 `INVALID_SOCKET` 会 `WSAENOTSOCK` 让全批失败，故排除而非透传）。`readable`/`writable` 仅在对应方向被 `want_*` 请求时才置位（`POLLIN`/`POLLOUT` 按请求上报），`error`（含 `POLLNVAL`）与 `hangup`（`POLLHUP`）无条件上报（内核这两态不受 `events` 请求约束）。**纯超时不是错误**：无句柄就绪时返回 OK + 全 false 向量，调用方据此轮询自有停止标志；仅系统调用真失败落 `net-wait-failed`（message 携 OS 原生码）。
- **「等某个方向」就只能请求那个方向**：一次等待里任一被请求的方向就绪即返回（这正是 poll 的语义），故同时请求读与写的等待在「对端尚未把字节送到位」时会立刻带着「可写、不可读」回来，超时窗口形同虚设。Linux 回环上这一点必然现形（数据落地可以晚于 `send()` 返回，而可写位当场就成立），Windows 的同步投递把它掩盖掉——`utest_net_poll` 的「写入后可读」在 WSL 腿据此改为只请求可读。调用方要等某方向，要么单独请求它，要么按电平触发自己重轮询（`net::Engine` 走的正是后者）。
- **超时口径**：`timeout` 是**单次系统调用**的上限，POSIX 被 `EINTR` 打断时以同一预算重新武装（不吞错误、不提前返回），Windows `WSAPoll` 无 `EINTR` 语义故单次调用；`timeout <= 0` 表示非阻塞立即回报当前就绪态。跨平台一致行为判据下不承诺单调时钟意义下的精确总时长。
- **`native_handle()`（同步面新增的借用出口）**：`blocking::StreamSocket`/`blocking::Listener` 各加 `native_handle() -> std::intptr_t`（`-1` 恒无效，与 `is_valid()` 同口径），把原生句柄借给 `wait_ready`、事件源注册口或第三方库（libssh2 一类）接管。约束：**非所有权转移**，仅在本对象存活且未 `close()` 期间有效，调用方不得自行关闭（双重关闭会误伤系统复用后的新句柄）。Windows 腿为 `SOCKET`、POSIX 腿为文件描述符。
- **Windows 前置条件**：`WSAPoll` 需活跃 Winsock 运行时；该前置由实现侧承担（句柄创建点先钉住进程级运行时，见 §8.8.16），调用方不再自备会话。运行时确实起不来时以 `WSAENETDOWN` 落 `net-wait-failed`。测试用 `WSAPoll` 历史不稳的两条路径（listener 待 `accept` 的 `POLLIN`、对端 `FD_CLOSE` 的 `POLLHUP`）不作断言判据，只锁「连接即可写 / 写入后可读 / 排空即纯超时」这三条两平台同色的语义。
- **Headless 基线（§2「先立无 GUI 行为基线」）**：把 `wait_ready` 包成 Poller 装入 `EventSourceRegistry`、登记真实回环句柄，即可在无 GUI 单测里逐值验证「注册 → 就绪回调抵达次数 == 就绪次数 → 析构注销后 `sources()` 清空、`wait_and_dispatch` 空转且回调不再抵达」——这是 §18-1 生命周期契约在真实 fd 上的落地证据。
- 错误码：复用既有 `net-wait-failed`，本切片无新增码。
- 回归：`utest_net_poll`（空集合 OK、无效槽不毁批、可写→可读→空闲三态、注册口经真实 fd 的端到端事件源循环）。

#### 8.8.4 引擎与常驻 poll 线程（`aurora::net::Engine` / `Capabilities`，底座）

`include/aurora/net/capabilities.h` + `include/aurora/net/engine.h`（实现 `src/aurora/net/engine.cpp`）：把 §8.8.3 的基元包成**常驻循环**并接上主线程完成投递，即提案 §2 的默认形态——「谁在什么线程、以什么节奏调用基元」就此定死。

- **`Capabilities` 是运行期唯一真值源**：9 枚具名 bool（`tcp` `udp` `local_ipc` `dns` `tls` `listens` `event_source` `streaming` `custom_headers`），缺省全 false。纪律：**能力位不得先于实现点亮**——`tcp` / `listens` / `event_source` / `streaming` / `custom_headers` / `udp` / `dns` 已随各自切片为真（后两枚表达的是平台限制而非实现进度，native 无 `ReadableStream` / CORS 约束）。`local_ipc` 是九枚里唯一**运行期探测**得来的位：本机 SDK 头是否提供 `AF_UNIX` 地址结构是编译期事实，而该地址族在运行时能否开出套接字是另一件事，两者在 Windows 腿上可以分开成立，故本位由 `src/aurora/net/detail/async_io.h` 的探测出口给出（进程内一次，结果缓存）。`tls` 由后端注册表是否非空回答（`detail::tls_backend_available()`，库内包装在 `src/aurora/net/tls_backend.cpp`），内置后端在注册表首次访问时就地安装、安装集合即被编译进来的那几枚后端 TU，故本位与「`handshake()` 真的能成功」同源；它同样不是硬编码的平台宏，因为同一平台上系统栈与 provider 两条腿可以**同时**在案，而装配结果与调用方注销/注入都会改变答案（见 §8.8.18）。`event_source` 的运行期落点就是 §8.8.2 的 `event_source_supported()`，两处真相不重复登记。
- **`Engine` 是引擎的公共面**：`instance()` / `name()` / `capabilities()` / `post()` / `post_after()` / `running()` / `shutdown()`。`name()` 回报实现名（自带引擎 `"poll"`、无 fd 语义腿 `"none"`），供 Inspector 与日志区分。查询能力**不**拉起线程；惰性启动的触发者是 `post` / `post_after`（§2「随首个需要它的对象惰性启动」）。
- **循环节奏**：「跑已到期任务 → 快照 `sources()` → `wait_ready` → 交回 `dispatch()`」，一条线程承载任务队列与到期定时器，不为定时器另起线程。等待窗口 = `min(最早到期定时, 空闲上限 200ms)` 且**下限 1ms**（不忙等；200ms 只是「唤醒通知丢失」的延迟上界，正常路径由唤醒通道即时打断）。
- **唤醒通道刻意不引入新平台代码**：它是一对**回环 TCP 流**（`blocking::Listener::listen_loopback` + `blocking::StreamSocket::connect_loopback` + `accept`），两平台的 poll 族都认得 socket 句柄，因此 `engine.cpp` 不出现 `poll.h` / `winsock2.h`——「平台 socket 头唯一落点是 `src/aurora/net/socket.cpp`」不变量继续成立。单轮只读一块（8 字节）且不计数：读只在 `POLLIN` 报可读后发生，故必不阻塞；残余字节让下一轮立刻返回可读。引擎另持一成员 `detail::Session`，随自身生命周期收敛运行时引用（§8.8.16 的归属 ②）。
- **投递纪律（三条，规范性）**：① `Dispatcher` 只在宿主未装时补 `aurora::detail::post_to_main` 形态（转发到进程级唯一队列 `MainQueue::post`，§1 不变量），宿主已装则不改；② `ChangeNotify` 归常驻等待方（即本引擎），登记与**注销**都要通知——注销后宿主随即关闭句柄，滞留快照会让下一次系统调用撞上无效句柄；③ **一条事件源只由一个驱动方等待**：常驻引擎循环与宿主自带等待集互斥，同时启用会让一次就绪投递两次。开关就是注册口的 `set_host_driven(bool)`（缺省假 = 引擎驱动），引擎每轮等待都读它，置真即让位、置回假即接管，两种转变都经 ② 的通知立刻生效，不必等一个等待窗口或先 `shutdown()`。本库各平台腿缺省全部走引擎驱动（宿主并改为可选项，理由见 §8.8.5）。
- **瞬态等待失败不终止循环**：注销与就绪同帧发生时本轮可能正持着含已关闭句柄的快照，`wait_ready` 落 `net-wait-failed` 属预期竞态；循环丢弃本轮结果并在下一轮重取快照（`utest_net_engine` 的 `unregister_during_wait_keeps_the_loop_alive` 即此判据）。
- **停机语义**：`shutdown()` 幂等，停止接收新任务、把**已入队任务与已到期定时跑完**再 join（不丢已承诺的工作），未到期的定时**丢弃且不执行**——静默跑一个过期续体会伪造出错误的完成时序；已投进主线程队列的完成事件由宿主退出路径排空（§2）。收敛后再次 `post` 会重新惰性启动。
- **退出收敛是显式的，进程级单例刻意不析构**：`shared_engine()` 以 `*new PollEngine()`（wasm 腿为 `NullEngine`）存储且不登记销毁函数，与 §8.8.9 里 `app::EventSourceRegistry` 的处置成对——常驻线程的收敛要加锁、`join`、关唤醒套接字、拆 `detail::Session`，而静态析构阶段这些原语已不可依赖：winpthread 的互斥体属于它自己的静态区，可能先于本单例拆除，MinGW 腿实测（进程只做一次 `post` 即返回）在 `PollEngine::shutdown()` → `detail::Session::~Session()` 的加锁处段错误。保留析构但不 `join` 更糟（`std::thread` 在 joinable 状态下析构即 `std::terminate`），改经 `std::atexit` 登记只是换到同一个拆除阶段的另一个登记处。代价是一枚不回收的进程内分配与一条随进程终止的线程；套接字与 Winsock 引用计数由操作系统在退出时收回。需要确定性收敛的调用方（宿主关闭流程、真机探针、集成用例的 `EngineGuard`）自己调 `shutdown()`，该路径不依赖拆除次序。
- **无 fd 语义腿**：wasm 装配 `NullEngine`（`name()=="none"`、能力全 false、`post`/`post_after` 一律 `net-platform-unavailable`），绝不假降级也不排队等位。
- 错误码：本切片**无新增码**，直接产出的只有 `net-platform-unavailable`（无 fd 语义腿、停机竞态拒收新任务）与 `net-runtime-failed`（平台网络运行时不可用）；唤醒通道构建腿的失败码由 §8.8 的同步回环原语**原样透传**（`net-socket-failed` / `net-bind-failed` / `net-listen-failed` / `net-connect-failed` / `net-accept-failed`），引擎不自造第二套口径。
- 回归：`utest_net_engine`（能力矩阵如实——`local_ipc` / `tls` 两枚与各自探测口同源而非硬编、查询不起线程、`post` 在非调用线程执行、空任务不占队列、`post_after` 不早于登记意图、常驻循环驱动真实事件源、注销同帧不毁循环、`shutdown` 幂等且可重启、`host_driven` 置真时引擎不再等待注册口条目而宿主自投一次、交回后引擎重新送达）。

#### 8.8.5 逐平台驱动形态（底座收口裁决）

底座四件均已交付：值类型（§8.8.1）、事件源注册口（§8.8.2）、就绪基元（§8.8.3）、常驻引擎与能力矩阵（§8.8.4）。原列在 §17 底座里的「把注册口**并入各平台宿主等待集**」不再作为仓内宿主的改造项，改为宿主可选项——`set_host_driven(true)` 之后自行 `sources()`/`dispatch()`。三条理由：

- **分层方向**：注册口属 L0 `app`，提案 §1 只许可 L1 `net` 消费它（「L0 投递口」）。X11/Wayland 的 `poll` 数组与 AT-SPI 桥都在 window 后端，让后端回头消费 `app` 会形成 app↔window 双向依赖；要保住方向就得在公共 `Surface` 面上加一枚由 app 注入的「额外待等待 fd + 就绪回填」钩子——换来的是省掉一次微秒级跨线程投递，代价是公共 API 面扩大。
- **Win32 形态冲突**：`MsgWaitForMultipleObjectsEx` 只等内核对象，socket 要进句柄数组须经 `WSAEventSelect`，而该调用把套接字置入**事件态**，与 既有的同步收发面（同一句柄上的阻塞 `recv`/`send`）互斥；64 句柄上限还会把宿主等待集的规模变成注册口的容量约束。引擎腿用 `WSAPoll`，两处耦合都不存在。
- **一致性本就是默认形态**：提案 §2 写明自带引擎的默认形态是「引擎自持工作线程……不依赖各平台主循环的等待形态差异」，逐平台并入只是同一能力的第二种实现，不是新增能力。

由此定下的运行期口径：**Win32 / X11 / Wayland / macOS / GLFW / Headless 一律缺省由常驻引擎线程驱动**（回调经主线程投递器回 UI 线程，唤醒走各腿既有 `request_wake`：Win32 `PostMessage`、X11/Wayland 唤醒管道、GLFW `glfwPostEmptyEvent`）；**wasm 无 fd 语义**，能力位假且注册即报 `net-platform-unavailable`。§18-1 的「64 句柄上限以运行期错误显式暴露」因此只约束**宿主驱动腿**（宿主自有等待集的规模由宿主负责），本库缺省腿不受该上限约束。AT-SPI 的 DBus watch fd 通道维持其在 window 后端的自有集成（它早于注册口，且是 main-thread-only 的无障碍关键路径），注册口的「首例消费者」改为 libssh2 一类第三方会话——那才是它的外部用途，且已用真实回环 fd 在 Headless 基线里逐值验证。

传输族的异步流核心、名字 / 隧道连接编排、分帧器与数据报已落地（§8.8.11—§8.8.14），本机 IPC 流形态与 `NativeOptions` 逃生舱随 §8.8.15 落地；`Resource` 绑定、`FakeEngine`、TLS、HTTP、SSE、WebSocket 依 §17 顺序已各自落地（SSE 见 §8.8.33，WebSocket 见 §8.8.34 与其声明式接线 §8.8.35），可观测性已随 §8.8.36—§8.8.39 落地（事件总线与进程级活动存储、请求时间线与活动条目、凭据分级脱敏与进程级 `ExportPolicy`、Inspector 路由注册表与两枚 network 端点）（`Url` 与 `Headers` 两枚基础件已落地，见 [`01-core.md`](01-core.md) §10、§11；地址族无关化见 §8.8.6，代理配置侧见 §8.8.7，握手字节层见 §8.8.8，主机名解析见 §8.8.9，系统代理读取见 §8.8.10）。

#### 8.8.6 地址族无关化（双栈与竞速切片首件）

`AF_INET` 的硬编码构造点（`socket()` 与两处地址组装）整体改为**地址族取自 `Endpoint`**，这是双栈与竞速的前置条件——`Resolver` 同查 A / AAAA 之后，连接侧必须能把 IPv6 端点变成 `sockaddr_in6`，否则解析结果无处可去。三条定见：

- **组装与还原只有一条通路**：`make_address(Endpoint) → sockaddr_storage`（按族清零后填族字段、端口、地址字节与作用域号）与 `endpoint_from_address(sockaddr_storage) → Result<Endpoint>` 互为逆映射。为此 `Endpoint` 增加 `from_bytes(family, bytes, port, zone)` 工厂——二进制地址的规范化渲染与 `from_ip()` 共用同一套实现，因此 `getaddrinfo` 的字节序结果不会另产生一种写法（`from_bytes(...) == from_ip(host(), port())` 对无 zone 地址成立）。平台 DNS 与 `getpeername` 的出参从此不经任何 libc 文本转换，跨平台一致行为判据不因 `inet_ntop` 的差异漂移。
- **IPv6 作用域号只认十进制**：`sin6_scope_id` 是数字，`Endpoint` 的 zone 却是文本，中间那步「接口名→索引」在 POSIX 是 `if_nametoindex`、在 Winsock 属 iphlpapi 的 `if_nameindex`，两条腿的可达性不同。与其让同一个 `[fe80::1%eth0]` 在一台机器上能连、另一台上报错，一律按**十进制作用域号**判：非数字 zone 在发起系统调用前落 `net-endpoint-invalid`（数字 zone 则照常装配，链路可达性交网络层回报）。
- **回环判定升级为三段**：`is_loopback_peer()` 不再只看 `127.0.0.0/8`，另认 `::1` 与 IPv4 内嵌形态 `::ffff:127.0.0.1`——后者是双栈机上「v4 客户端接入 `::` 监听口」时 `getpeername` 的常见回报，漏判会把本机连接误认成外部连接。`peer_endpoint()` 同时把对端地址族与端口作为值类型交回，服务端访问控制从此可按地址族分别决策。

访问控制口径不变：`listen_loopback` / `connect_loopback` 固定绑 `127.0.0.1`，Inspector 工具链的信任模型逐值不动；新增的 `bind(endpoint, backlog)` 与 `connect(endpoint)` 是通用入口，**绑到非回环地址即接受跨机连接，访问控制由调用方负责**（本层不做「只允许本机」的隐式拦截，否则第三方库接管句柄时会得到无法解释的拒绝）。Windows 的 IPv6 套接字缺省是 v6-only（`IPV6_V6ONLY` 由注册表决定），因此「`::` 监听口收 127.0.0.1 接入并回报内嵌形态」这条判据在 POSIX 腿兑现、Windows 腿按环境缺失 `AURORA_TEST_SKIP`；显式清 `IPV6_V6ONLY` 属原生选项逃生舱（§11），不在本件里预支。

- 错误码：本件无新增码，`net-endpoint-invalid`（端点不合用：端口 0、本机 IPC 形态、无地址占位、非数字 zone）与既有的 `net-socket-failed` / `net-bind-failed` / `net-listen-failed` / `net-connect-failed` 覆盖全部失败分支。
- 回归：`utest_net_socket` 新增四例（不合用端点在发起系统调用前即拒、数字与接口名两型 zone 的分岔、`[::1]` 往返与两侧回环判定及 `peer_endpoint()` 端口回报、双栈监听口上的内嵌形态识别）。

#### 8.8.7 代理配置侧：`ProxyConfig` / `NoProxy` / `ProxyEnvironment`

`include/aurora/net/proxy.h` + `src/aurora/net/proxy.cpp` 交付 §11 代理族的**配置与决策**部分：五个类型全是值语义，零 socket、零 DNS、零平台头，唯一职责是把「配置文本」变成「可判定的规则集合」。`CONNECT` 与 SOCKS5 的握手字节属传输侧，不在本件。六条定见：

- **畸形即失败，绝不静默直连**：`HTTP_PROXY=http//host` 若被当作「没配代理」，症状是「在办公网能通、在客户网络不通」，且日志里无痕。故 `parse()` / `from_environment()` 返回 `Result`，且失败 message 必带**是哪个变量**或**是第几条规则**（`detail=HTTPS_PROXY: ...`、`detail=exception entry #2 '...': ...`——条目语境不写死成变量名，因为同一套文法也服务于系统设置里的例外清单），运维定位不需要先复现。
- **scheme 决定怎么连代理，不决定目标是否 TLS**：`HTTPS_PROXY=http://proxy:3128` 是合法且最常见的形态（明文连代理、代理隧道到 https 目标）。代理自身走 TLS（`https://`）与 SOCKS4 属已知但不实现，报独立的 `net-proxy-unsupported` 而非 `net-proxy-config-invalid`——调用方要能区分「用户写错了」与「本库不支持」；两者都**不退化成明文跳**，否则代理链路上的凭据会被送到错误信道。
- **决策只有一处**：`ProxyEnvironment::for_target(host, port, secure)` 是唯一入口，次序为「例外优先 → 安全目标 `HTTPS_PROXY`→`ALL_PROXY`→直连 / 明文目标 `HTTP_PROXY`→`ALL_PROXY`→直连」。安全目标**绝不**回退到 `HTTP_PROXY`：两个变量之间的隔离是运维的契约，把它猜平等于让企业网按直觉分流。缺省端口沿用 curl / Go 口径（CONNECT 80、SOCKS5 1080），裸 `host[:port]` 按 CONNECT 处理。
- **主机文法只有一套**：代理主机与例外项的规范化一律借 `Url::from_parts` / `Endpoint::from_ip` 的既有出口（ASCII 小写、punycode、IPv6 去括号、去尾点），本层不新造第二套主机文法，否则同一台代理会有两种拼写却判不等。
- **`NO_PROXY` 是封闭文法**：只接受 `*`、域名（`example.com` / `.example.com` / `*.example.com` 三写法等价，匹配本体与任意深层子域）、数字字面量（**全等**匹配，不做后缀——否则 `.0.0.1` 会把无关主机卷进例外）、CIDR（`10.0.0.0/8` / `fd00::/8`，主机位非零即拒），以及上述形态后跟 `:端口` 的限定；分隔符 `,` `;` 与空白等价、空项忽略。IPv6 项必须带括号（不带括号时 `:` 无法与端口限定区分）。CIDR 只与**数字字面量**目标比较——名字型目标在本层不做解析，口径与 Go / curl 一致。另接受两枚**系统代理专属令牌**：`<local>` 折算成「无限定域主机名」规则（名字里既无 `.` 也不是数字字面量——`<local>` 的意图正是「本机所在的无边局域网」，带点的主机不属它），`<-loopback>` 折算成 `127.0.0.0/8` 与 `::1/128` 两条前缀。二者都不是主机名，直接丢进域名文法会得到 `Rule::Kind::Domain` 的空壳或畸形报错，故在文法层单独建枚举形态而非事后特判。
- **凭据只在内存里**：userinfo 解析时立即百分号解码（密码里的 `%3A` 与用户名里的 `%40` 都保持原义，拆分只认第一个 `:`），`to_string()` 恒把密码替换为 `***` 且 IPv6 代理重新补括号（渲染结果必须可回解析）；诊断字段 `source()` 不参与相等比较，故「环境变量来的配置」与「代码里同值配置」判等。

环境变量读取器 `ProxyEnvironment::Reader` 是本件的注入接缝：每个变量先大写后小写（`HTTP_PROXY` 然后 `http_proxy`），空串视为未设置（CI 与容器里的显式清空写法），单测因此无需真实环境变量即可覆盖全部次序与例外形态。系统代理读取（Win32 WinHTTP 查询、macOS 系统配置，且只取地址与例外、不执行 PAC）见 §8.8.10；代理自身的 TLS 属非目标。

- 错误码：新增 `net-proxy-config-invalid` 与 `net-proxy-unsupported`（`domain = net`，`kind` 分别 `invalid` / `unsupported`、`retryable=false`，数据源 `codespec/errors.toml`，`ERROR_CATALOG.md` 已随生成器刷新）。§10 预留的 `net-proxy-unreachable` / `net-proxy-auth-required` 待握手切片按真实失败分支启用，本件不预支。
- 回归：`utest_net_proxy` 十例——形态与缺省端口、七类畸形值与两码分岔、凭据解码与打印掩码、结构化工厂的入参校验、域名与端口限定匹配、字面量全等与 CIDR 前缀（含 `/0` 与 `fe80::/8` 越界样本）、封闭文法的十一类拒收与「第几条」定位、大小写优先级与变量名回报、`for_target` 的完整选择次序、`source()` 不参与判等。全用例纯逻辑，三平台一致，wasm 腿同样可跑，故无 `AURORA_TEST_SKIP`。

#### 8.8.8 代理握手字节层：CONNECT 与 SOCKS5 的编码、解析与落码

`src/aurora/net/detail/proxy_wire.h` + `src/aurora/net/detail/proxy_wire.cpp`（命名空间 `aurora::net::wire`，仅库实现可见，不属公共 API）把 §11 代理族的**握手字节**从传输里剥出来：零 socket、零平台头，产出待写的字节、消费已读的字节。「代理不可达绝不回退直连」这条禁令要能被逐值验证，前提就是它不依赖一个真实代理进程；反之把字节写进套接字、把结果翻成调用返回值属传输侧。六条定见：

- **解析是三态而非两态**（`Result<std::optional<T>>`）：有值 = 报文完整，成功且空 = 还没读够（调用方据此继续喂字节），失败 = 报文不合文法或超出头部上限。「没读到」不是错误——一次 `read()` 返回半个应答是常态，把它报成故障会让传输层写不出正确的重试循环。
- **状态字节到错误码的换算只有一处**（`connect_tunnel_error` / `socks5_error_for`）：CONNECT 的 `407`、SOCKS5 方法协商的 `0xFF`、用户名/密码子协商的非零状态 → `net-proxy-auth-required`；CONNECT 其余非 `2xx`、SOCKS5 的可达性类 `REP` → `net-proxy-unreachable`（同批把 §10 预留的这条码启用，**不回退直连**）；代理选用了本库不实现的形态（方法 `3` 的 TLS 协商、`REP` `X'07'` 命令不支持与 `X'08'` 地址类型不支持）→ `net-proxy-unsupported`；**这两值初稿记成 8/9**，那是把 `RFC 1928` §6 枚举表的下标当成了取值，落 §8.8.12 的逐阶段握手用例时按该节逐值核对纠正为 7/8。其余非零 `REP` 仍归可达性码：`X'01'` 服务器通用失败、`X'02'` 规则不允许、`X'03'` 网络不可达、`X'04'` 主机不可达、`X'05'` 连接被拒、`X'06'` TTL 超时，`X'09'`—`X'FF'` 该节明写「unassigned」，同样按可达性失败回报而不谎称本库不支持某个代理形态；报文不合文法或头部块越上限 → 本件新增的 `net-proxy-protocol`。「代理拒绝建隧道」与「代理不会说话」是两类故障：前者查代理配置与上游链路，后者多半是端口上坐着一个普通 HTTP 服务或强制门户（captive portal），混成一码会让排查方向错一半，故分码。同一个非零字节在不同阶段含义不同（`3` 在方法协商是「TLS 协商」，在子协商里是「失败」），所以 SOCKS5 侧的换算入口带阶段入参。
- **`ATYPE` 只由「解析权是否交给代理」决定**：`socks5h`（配置侧的 `resolves_via_proxy()`）走域名形态 `ATYPE=3`（长度 1..255）；未授权代理解析时本层不做 DNS，目标必须是数字字面量并按族走 `ATYPE=1` / `ATYPE=4`，给名字即 `net-endpoint-invalid`——把名字塞进一个未被授权解析的代理是不可见的行为差异，宁可当场报错。IPv6 作用域号在 SOCKS5 地址编码里没有字段可放，同样报错而不丢 zone（丢了就等于连到另一条链路上去）。
- **凭据只出现在写出的字节里**：CONNECT 的 `Proxy-Authorization: Basic` 就地按 `RFC 4648` §4 组装 base64，SOCKS5 子协商按 `RFC 1928` §3 的 `VER=1` 长度前缀形态；两型的诊断文本一律只带代理与目标的 `host:port`。用户名或密码超出单字节长度前缀（255）落 `net-proxy-config-invalid`——凭据没处安放是配置问题，不是网络故障。
- **头部块有上限**（`AURORA_PROXY_MAX_HEAD_BYTES = 16 KiB`）：不设上限时一个持续不发空行的对端会把读缓冲无界撑大，那是拒绝服务而不是兼容性。分行同时接受 CRLF 与裸 LF（本层只读不回写，为一条换行差异把可用代理判成畸形不值得）；原因短语可缺省。
- **字节读取一律经无符号八位组跳转**：`std::string_view` 的元素是带符号 `char`，`static_cast<std::uint8_t>` 会把 `0x90` 符号扩展成 `0xFF90`，而端口、长度前缀与方法号正是这类字节——这是 SOCKS5 绑定端口读回 `65424` 而非 `8080` 的根因，故本文件所有字节读取共用一枚 `octet()` 出口。应答解析只吃掉自己的长度（`header_bytes` / `consumed`），其后的字节属于隧道；误食首字节会表现成「隧道建立后第一条请求随机失败」，最难排查。

本层不证明「隧道真的通了」（那需要一个假代理进程与真实字节往返），该判据随传输切片兑现。

- 错误码：新增 `net-proxy-protocol`（`domain = net`、`kind = corrupt`、`retryable=false`），同批启用 §10 预留的 `net-proxy-unreachable`（`retryable=true`，代理侧瞬时故障值得重试）与 `net-proxy-auth-required`（`retryable=false`，凭据缺失盲目重试只会刷对端日志）；数据源 `codespec/errors.toml`，`ERROR_CATALOG.md` 与生成头随生成器刷新。
- 回归：`utest_net_proxy_wire` 七例——CONNECT 请求行的 authority-form 与 IPv6 补括号、Basic 凭据逐字节（含手算 base64 与「明文密码不出现在请求里」的反assertion）、应答头部块三态（未出现空行为缺失态、`header_bytes` 恰好停在隧道首字节、裸 LF 形态、缺原因短语）、九类畸形状态行与越上限（上限值进诊断文本）、SOCKS5 方法协商与子协商的逐字节形态（含版本字节与三例凭据长度越界）、`ATYPE` 由解析授权选路（域名 / IPv4 / IPv6 逐字节，名字未授权、256 字节域名、带作用域号三类拒收）、应答的可变地址长度（IPv4 尾随隧道字节仍只吃 10 字节并还原绑定端点、IPv6 22 字节、域名型不还原端点、未知 `ATYPE` 与错版本落 `net-proxy-protocol`、非零 `REP` 仍解析成功）、握手状态到三枚错误码的分岔（`REP` 按 `RFC 1928` §6 逐值断言，含上条纠正后归可达性码的 `X'09'`）。全用例零 socket、零平台头，三平台与 wasm 一致，故无 `AURORA_TEST_SKIP`。

#### 8.8.9 主机名解析：`aurora::net::Resolver`（双栈与竞速切片第二件）

`include/aurora/net/resolver.h` + `src/aurora/net/resolver.cpp` 把「一个主机名 + 一个端口」变成「一组可直接连接的 `Endpoint`」：`lookup()` 是同步形状（供引擎线程与测试逐值断言），`resolve(host, port, ResolveDone)` 是面向使用者的异步形状——阻塞式 `getaddrinfo` 发生在 §8.8.4 的常驻引擎线程上，完成经 `aurora::detail::post_to_main` 回到主线程。平台查表的唯一落点仍在 `src/aurora/net/socket.cpp`（`net::detail::platform_lookup`，的「平台 socket 头唯一落点」不变量继续成立；`<netdb.h>` 与 `getaddrinfo` 不新增受限头之外的落点）。六条定见：

- **数字字面量永不查 DNS，且短路点在注入接缝之前**：`Endpoint::from_ip()` 认得的形态（IPv4 点分、带括号 IPv6、含 zone id）直接产出单条答案，既不让一次网络往返去解析一个自足的字面量，也让测试能同时证明「字面量这条路没走 DNS」——接缝装在短路之后就证不出这一点。
- **异步形状用回调而不是 `Task<Result<…>>`**：解析器在 L1，`Task` / 协程在 L4（`state/async.h`），把 `Task` 写进 `net/` 公共头会让下层反向依赖上层。因此公共头只带 `ResolveDone`，`state/async.h` 的引用只出现在 `resolver.cpp`（实现侧消费 `post_to_main`，与 `Task<T>` 同一条主线程通道，不新增第三种排队形态）。协程包装随绑定层（`Resource`）在上层给出。
- **查表参数只认数字，且不做「本机才有」的过滤**：`AI_NUMERICSERV` 让服务名不参与解析（`/etc/services` 的名字表按机器而异，把它牵进来会让同一份代码给出不同端口）；**不启用 `AI_ADDRCONFIG`**——该标志按「本机当前是否有 IPv6 地址」过滤回报，于是同一份代码在纯 v4 与双栈机器上拿到不同次序与条数，与跨平台一致行为判据冲突；一族实际不可达由连接尝试本身暴露（竞速切片据此换族）。回报也不做排序：地址族偏好属连接策略（Happy Eyeballs 的 200 ms 交错随竞速切片落地），解析层排序会把那个策略拆成两处。缓存同样不在本层——一份带 TTL 的地址缓存是另一个子系统的职责，本层留 `lookup()` 这个无状态出口给它复用。
- **产出恒规范化且去重**：结果经 `endpoint_from_address()` → `Endpoint::from_bytes()`，与文本形态共用同一套 RFC 5952 规范化渲染（不经 `inet_ntop`）；「同族同地址同端口」只留首次出现的一条，且**保持首次出现次序**——列表规模恒为个位数，故用线性判重而非哈希，哈希会把这条唯一事实变成不确定项。
- **三枚码的分岔是排查方向的分岔**：空主机名落 `net-endpoint-invalid`（用法错误不得报成网络故障，否则 `net-dns-failed` 的 `hint` 会让调用方去重试一个永远不会成功的入参）；查表失败与「查成功但零条可用记录」都落 `net-dns-failed`（后者等同不可用，message 必带主机名）；异步排队失败（引擎起不来）把引擎的原因原样带进回调并冠以排队说明，**不静默悬挂**——一次永不触发的回调是本类最难定位的缺陷。
- **接缝只存在于库内**：`net::detail::lookup.h` 的 `set_lookup_hook()` 让全部次序与形态判据在无 DNS、无网络的环境下逐值可断言；它刻意不进公共 API，因为「一个会改变解析结果的公开开关」本身是安全隐患（`getaddrinfo` 结果被替换等于替换了目标主机）。真实平台腿仍有一例：`*.invalid` 是 RFC 6761 保留域，合规解析器必须回 NXDOMAIN，而完全离线的机器同样回失败，故该判据不依赖网络可达性，也不需要 `AURORA_TEST_SKIP`。

- 错误码：新增 `net-dns-failed`（`domain = net`、`kind = io`、`retryable = true`；`hint` 指明数字字面量永不到达本码，故 DNS 本身是被测对象时直接用字面量）。
- 回归：`utest_net_resolver` 七例——字面量在钩子之前短路（v4 / `[::1]` / 带 zone 的 `fe80::1%2`，钩子调用次数须保持 0）、空主机名判成用法错误、去重且保首次次序（同址不同端口算独立条目）、查表失败与空回报同为 `net-dns-failed`（后者诊断含主机名）、真实平台腿对保留域失败、异步完成恰一次且查表腿与回调都不在调用线程上、空回调连查表都不发起。异步用例以 RAII 收敛引擎（`Engine::shutdown()` 幂等），不把在跑的线程留给同 runner 的后续用例——常驻循环与用例自有的事件源驱动方同时等同一注册口会造成二次投递。

#### 8.8.10 系统代理读取：`ProxyEnvironment::from_system()`（代理族第三件）

§11 代理族的「操作系统里配了什么」这一支。纯换算与平台采集分成两半：`src/aurora/net/detail/system_proxy.{h,cpp}` 把 `SystemProxySnapshot`（五个字段：手工开关、服务器表、例外清单、PAC URL、WPAD 开关）压成 `ProxyEnvironment`，零平台头、可逐值断言；`src/aurora/net/system_proxy.cpp` 是**本仓唯一的系统代理 API 落点**（Win32 走 `WinHttpGetIEProxyConfigForCurrentUser`、macOS 走 `SCDynamicStoreCopyProxies`，其余腿回空值），出口类型只有那个快照。七条定见：

- **PAC / WPAD 一律报 `net-proxy-unsupported`，绝不回空集合**：这两类配置的意图就是「流量须经代理」，把它读成「没配」会让办公网流量直连出去且无痕——正是 §11 立「代理不可达不静默回退直连」时要防的那类故障。判定先于手工开关，PAC 与手工项并存时同样不能假装手工项是全部意图。执行脚本本身属非目标（要 JS 引擎），本件只把「这里有个脚本」如实报出来，诊断文本带上脚本 URL。
- **「读不到」与「没配」在类型上就是两件事**：本腿没有系统代理概念（Linux / wasm）→ 回空快照 → `from_system()` 报 `net-platform-unavailable`；通道存在而被拒（注册表访问失败、动态存储无回报）→ 新增的 `net-proxy-config-unreadable`（`retryable = true`）。两者都**不**折算成空集合，否则 `from_environment_or_system()` 会把「策略封锁」表现成「这台机器直连就行」。
- **`fAutoDetect` 的三态不能压成布尔**：WinINet 口径里 `TRUE` 才是「开了自动探测」，`FALSE` 是明确关闭，`-1` 是用户从未表达过偏好；按布尔读会让默认镜像上的每台机器都被判成 WPAD 配置而全线报错。
- **服务器表按 scheme 令牌分槽，槽位与变量集合一一对应**：`http=` → `HTTP_PROXY` 槽、`https=` → `HTTPS_PROXY` 槽、裸项与 `all=` / `other=` / `*` → `ALL_PROXY` 槽、`socks5=` → `ALL_PROXY` 槽并按 `socks5h`（代理解析目标名——系统设置里的 SOCKS 从来是服务端解析）。`ftp=` / `gopher=` 整项略过：本库不发起这两类连接，它们既不决定路由也不该造成故障。`socks=`（Windows 与 IE 口径里的 SOCKS4）报 `net-proxy-unsupported`——配置里没有版本字段，猜成 SOCKS5 会让同一份配置在不同机器上连到不同协议的端口。同槽重复项报 `net-proxy-config-invalid` 而不是后者覆盖前者。
- **主机与例外文法只有一套**：每个项经 `ProxyConfig::parse()`、例外清单经 `NoProxy::parse()`，本件不新造第二套；内层错误码原样透出（`http=https://proxy:8443` 是「代理自身走 TLS」，仍属 `net-proxy-unsupported`，折算成配置畸形会把排查方向带偏），只加「第几项 + 原文」的语境。系统专属令牌 `<local>` / `<-loopback>` 在 `NoProxy` 里建成独立规则形态（见 §8.8.7），不在本件做特判。
- **接缝只存在于库内**：`detail::set_system_proxy_hook()` 让全部判据在不碰真实注册表 / 动态存储的环境下逐值断言。公共 API 里放一枚「改变代理决策来源」的开关，等于让任何调用方能把企业网流量指到直连上去，与「绝不静默绕过代理」的纪律同源冲突——这与 §8.8.9 的解析钩子是同一条理由。
- **合并次序是运维契约**：`from_environment_or_system(reader)` 先读环境变量，任一代理变量存在即**接管**（系统腿不被询问），不做逐槽位合并；容器 / CI / 代理调试现场全靠这条覆盖机器级配置，合并会让「设了却没生效」变成新的排查黑洞。系统腿回 `net-platform-unavailable` 时结果等价于纯环境变量读取（Linux 上这就是一次正常读取），回其它码时原样上抛。

- 错误码：新增 `net-proxy-config-unreadable`（`domain = net`、`kind = io`、`retryable = true`）。链接依赖随之扩面：Windows 加 `winhttp`、Apple 加 `-framework SystemConfiguration -framework CoreFoundation`（均 `PUBLIC` 传导，见根 `CMakeLists.txt`；口径记于 `BUILD_OPTIONS.md`）。macOS 腿在本机不可运行验证，由 `macos (clang, unified)` 作业的 unified 构建阶段（默认装配 + 全部后端/能力/TLS provider 一次配置）做编译与运行验证。
- 回归：`utest_net_system_proxy` 八例——PAC/WPAD/两者并存三类都判成 `net-proxy-unsupported` 且诊断带脚本 URL、没配代理是成功的空集合（带例外清单时例外仍解析）、四类 scheme 令牌落四个槽（`source()` 为 `system:<令牌>`）、裸项归 `all` 且 `ftp=`/`gopher=` 略过（缺省端口沿用配置侧口径）、六类歧义与畸形条目分岔到两码（含 SOCKS4、TLS-to-proxy、同槽重复、`=` 位置颠倒）、`<local>` 与 `<-loopback>` 的匹配面（无限定域名命中、带点与数字字面量不命中、`127.9.9.9` 与 `::1` 命中）、采集钩子三条回报（快照 / 畸形 / 空快照判成 `net-platform-unavailable`）、合并次序四态（接管时系统腿调用次数为 0、无变量时采纳快照、无通道等价环境变量、读失败原样上抛）。全用例零平台 API、零真实环境变量，三平台与 wasm 一致，故无 `AURORA_TEST_SKIP`。

#### 8.8.11 异步流传输：`StreamTransport` / `StreamListener`（传输族首件）

`include/aurora/net/transport.h` + `src/aurora/net/transport.cpp` 把 §8.8.3 的就绪基元、§8.8.4 的常驻引擎与 §8.8.2 的事件源注册口编排成「面向字节的异步流」：公共面只有 `ShutdownMode`、`StreamOptions`、四枚完成别名（`ConnectDone` / `AcceptDone` / `ReadDone` / `WriteDone`）、`StreamTransport`（`connect` / `read` / `write` / `shutdown` / `close` / `pause_read` / `resume_read` / `set_high_water_mark` / `pending_write_bytes` / `native_handle` / `peer_endpoint` / `is_loopback_peer` / `cancellation` / `is_open`）与 `StreamListener`（`bind` / `accept` / `local_port` / `native_handle` / `is_valid` / `close`），**全部异步出口都是回调形态**（L1 不得反向依赖 L4 的 `Task` / 协程，同 §8.8.9 的分层方向裁决）。非阻塞系统调用的唯一平台腿是 `src/aurora/net/detail/async_io.h` 的七个出口（建套接字并置非阻塞、发起连接、取连接错误、读、写、接受、关停，加绑定端口与对端还原），实现仍落在 `src/aurora/net/socket.cpp`——的「平台 socket 头唯一落点」不变量继续成立，`transport.cpp` 里一枚平台头都没有。连接与监听的状态（`detail::StreamState` / `ListenerState`）字段全在实现侧，公共头只有前向声明与一枚实现侧工厂 `detail::TransportFactory`（两个公共句柄的私有构造只对它敞开，因此**外部代码造不出伪句柄**）。九条定见：

- **完成恒回到发起线程**：每连接一枚互斥量（引擎定时器与跨线程 `cancel()` 都是真实入口，无锁即无正确性）；锁内只收集待触发的回调、**一律在锁外触发**（回调里再调本层方法不得自锁）；求得的完成结果若不在发起线程就经 `aurora::detail::post_to_main` 投回，与 `Task<T>` 共用同一条主线程通道，不新增第三种排队形态。
- **「还没法做」不是错误**：内部腿返回三态（`IoAttempt{bytes,blocked,failure}` / `AcceptAttempt{peer,blocked,failure}`），`EWOULDBLOCK` 与 `EINTR` 一类的可重试态**不消耗错误码**——把 would-block 报成 `net-recv-failed` 会让上层在正常轮询路径上分支一个不存在的故障。
- **半关闭用 0 字节表达，不新增码**（§18 第 2 项）：读得 0 = 对端 FIN，此后每次读恒 0 且反向仍可继续写；`shutdown(ShutdownMode::Read)` 复用同一条 EOF 口——已排队的读恰一次得 0，本层此后不再注册可读关注。停写方向上「已排队的写」以 `net-cancelled` 收尾，其后 `write()` 落 `net-option-failed`。
- **一次在途连接必须有强所有权**：非阻塞 `connect()` 从登记事件源到结果落地之间，状态的唯一持有者若是事件源闭包里的 `shared_ptr`，就形成「状态 → 登记 → 闭包 → 状态」的环，移动赋值与析构都救不了它（实测表现是 fd 泄漏且回调永不抵达）。故本层设**在途连接表**：发起时入表、结果落地即出表，事件源闭包只持 `weak_ptr` 见证；注销与关句柄的次序恒为**先注销、后关句柄**（§18 第 1 项），否则同一句柄可能已被别的源复用。
- **连接期先发起、后登记（2026-10-19 裁决）**：`StreamTransport::connect` 的顺序恒为「建套接字 → `connect()` 系统调用 → 登记可写关注」。顺序反了（原形态「先登记、后发起」）会开出一扇跨线程竞态窗：未发起连接的 TCP 句柄「发送缓冲为空即 POLLOUT」，另一条驱动腿（宿主 `dispatch()` 或引擎等待集）能在登记与发起之间的间隙里取到可写就绪，而此刻 `take_connect_error` 取的 0 只说明「尚未记下错误」、不构成「已连接」——误判成功后第一笔写落在未连接句柄上即 `EPIPE`，发起线程回头 `connect()` 只剩已归还的句柄（`EBADF`）。电平等待（`poll`）保证登记晚于连接完成也不丢事件、至多慢一个轮次；在途连接则只在 ESTABLISHED 或失败时才报可写，窗口从源头不存在。上一条强所有权口径不受该顺序影响（入表仍在发起之前）。复现与判据：WSL 腿 `utest_net_http_client` 全套约每 35–60 轮转红一例（红点在套件内游走，strace 直证「`getsockopt(SO_ERROR)=0` 先于 `connect()` 发起、随后首笔 `sendto` 落 `EPIPE`」），CI 的 `asan` 与 `toggles (optimizations-off)` 两腿同日据此翻红。
- **关注方向按拉模型计算**：没有排队读请求就不注册可读，没有待发字节就不注册可写，没有待交付的 accept 回调就不注册监听口（连接留在内核 backlog 里，等宿主想收时再收）。任何关注变化都 `++generation` 并重新登记，旧登记的尾批据此作废——这既挡住「注销后仍有事件」的悬垂访问，也让「同一句柄反复改关注」不会攒出多份投递。
- **背压是显式契约而非节流暗示**：待发字节越过高水位后新的 `write()` 直接被拒（`net-buffer-limit`），回落到 `write_low_water_bytes` 以下才重新接受（成对阈值避免在临界点上抖动）；`set_high_water_mark()` 会按新高水位重算低水位。**单次写允许越界至多一枚请求**，否则正文大于高水位的写永远发不出去。读侧同样有上限（`max_pending_bytes` 约束排队读缓冲总量），`read_chunk_bytes` 决定一轮投递多少字节——内核里多于它就分轮投递，故调用方缓冲可以比它小。
- **驱动方可切换**：`connect()` / `bind()` 先经 `ensure_driver()` 叫醒驱动方——宿主已声明自带等待集（`host_driven()`）时**不投引擎**，否则同一句柄会被两边等待。本层不自己开线程。
- **空态是合法值**：默认构造或移动后的句柄调用成员不崩、不悬挂，以 `net-socket-failed` 形态送达；入参不合用（空缓冲、空回调、端口 0）同样走回调，**没有「既不成功也不失败」的第三种结局**。`connect_timeout` 由引擎定时器投递 `net-connect-timeout`，置 0 即不设时限。
- **取消即恰一次收尾**：`Cancellation` 钩子在锁外登记（「登记时已取消」会在调用线程就地执行钩子，锁内登记即自锁）；取消后未完成的读写各以 `net-cancelled` 抵达一次，句柄归还与注销同批完成。

- **完成回调可能在析构边界内派发，因此不得抛出**：`close()` 与 `~StreamListener` / `~StreamTransport` 会把排队中的 accept / 读 / 写各以一次失败收尾，这条派发路径落在析构函数之内（`noexcept` 边界）。回调里抛出（测试框架的致命断言即抛 `CaseAbort`）会直接 `std::terminate`，整条进程连带消失而不是一份失败报告——本层不吞异常（口径同「完成回调一律在锁外触发，抛出只可能来自调用方」），但**调用方在回调里不得依赖致命断言 / 抛出式前置检查**，`utest_net_transport` 与 `utest_net_remote_connect` 的完成回调一律用非致命断言记录失败，前提是否成立由等待方的断言负责转红。
- 错误码：`net-option-failed`（停写后再写、连接期参数不合用）与 `net-buffer-limit`（读写两侧缓冲越限）都在原规划清单内；**`net-connect-timeout` 是原规划未列、本切片补入的一枚**（`severity=warning`、`retryable=true`）——连接超时与「连不上」的排查方向不同（前者多半是黑洞路由或防火墙丢包，后者是端口上没有服务），与 `net-proxy-protocol` 同类的分岔理由。
- 工具链面：`ShutdownMode` 与同批补齐的 `AddressFamily` / `ProxyKind` 登记进 `tools/include/known_enums.h`（`aurora_api.json` 的 `enums` 段随之刷新），`itest_known_enums` 加编译期锚点，改名即编译失败。
- 回归：`utest_net_transport` 十例——连接与接受各恰一次送达且三条观测口（`is_open` / `native_handle` / `peer_endpoint` / `is_loopback_peer`）如实回报、半关闭后本端读得 0 而反向仍可收发、`shutdown(Read)` 以 0 字节收尾已排队的读、写背压拒收后回落重受（含「至多越界一枚」的上界断言）、`pause_read` 把字节留在内核直至 `resume_read`、取消在途读恰一次送达、参数与空态契约、取消在途连接后事件源登记数归零（不泄漏句柄也不泄漏登记）、关闭监听口后待交付 accept 恰一次失败、以及**引擎驱动**形态下不碰 `dispatch()` 也能收满（`host_driven()` 为假时由常驻线程投递）。宿主驱动用例以 RAII 守卫进出 `set_host_driven(true)`，用 `wait_ready` + `dispatch` 自建轮询循环，故等待时刻与线程归属都可同线程断言；wasm 腿无 fd 等待语义，用例体内 `AURORA_TEST_SKIP`。本机验证腿：Win32（Winsock `WSAPoll`）与 WSL（POSIX `poll`）同口径。

#### 8.8.12 名字连接与代理隧道：连接编排（双栈与竞速 + 代理族的传输侧收口）

`src/aurora/net/detail/remote_connect.h` + `src/aurora/net/detail/remote_connect.cpp`（命名空间 `aurora::net::detail`，仅库实现可见）把 §8.8.9 的解析产出、§8.8.11 的流连接出口与 §8.8.8 的握手字节编排成公共侧的两枚新入口：`StreamTransport::connect(std::string_view host, std::uint16_t port, …)` 与 `StreamTransport::connect_via(const ProxyConfig &, std::string_view host, std::uint16_t port, …)`，并给 `StreamOptions` 补上竞速窗口 `race_stagger`。本层**不新增任何系统调用、一枚平台头都没有**（不变量继续成立）：它只把已有三件按次序与判据编排，因此在零 DNS（钩子见 §8.8.9）、零真实代理进程（进程内假代理）的条件下可逐值断言。七条定见：

- **地址次序是连接策略而不是解析事实**：`race_preference()` 把偏好族（IPv6）首条提到居首，其后两族交替，一族耗尽即由另一族尾部自然补齐（`RFC 8305` §5.4 形态）；解析层因此保持不排序（§8.8.9），两处真相各归其位。本函数只改次序、不增不减，故调用方能拿同一份列表证明「一条都没丢」；**本机 IPC 形态在此被剔除**（不属于 TCP 竞速，随本机 IPC 切片另立发起口），非 IP 族因此天然不参与交错。
- **竞速是串行交错而不是并发齐发**：首条立即发起，其后每条在「上条发起后 `race_stagger`（缺省 200 ms，提案 §11 定案）」与「上条已出结果」两者**先到**时发起——失败即让位、不等满窗口，这是快败场景不慢于纯串行的保证；交错定时器只在还剩候选时装，落不到引擎就退化为「不交错」（后续候选仍由失败快跟发起），因为时限本就由每条自带的 `connect_timeout` 负责，不必为一条优化路径报错。窗口置 0 即只发偏好族首条。最先建成者独占那次交付（`claimed` 先到先得），落败者随局部对象析构关闭。
- **一次名字连接只交付一次结局**：成功取最先建成的流；全败携**最早那条失败原因**（`first_error`，保留现场的第一手信息，而不是「没有候选」这类无法排查的兜底码）；空主机名与端口 0 落 `net-endpoint-invalid` 且**不查解析器**，字面量同样不查（§8.8.9 的短路在接缝之前），解析本身失败的原因原样转达（`net-dns-failed`），本层不另造一套分岔；空回调直接不发起——事件源登记数保持不动。
- **代理隧道只在握手成功时成立，任何分支都不回退直连**：`ProxyKind::Direct` 转交直连入口（显式关代理就是直连，不是「还没决定」）；其余形态先连代理——代理常常是双栈的，故代理自身也走「解析 + 竞速」——再按 §8.8.8 的字节层握手，每个失败分支都经该层的换算口落成 `net-proxy-*` 原因。`connect_timeout` 在此覆盖「直到隧道可用」的整段：一枚时限同时盯着代理连接与握手应答，代理连上了却不应答也会有结局，否则静默悬挂。
- **多段握手必须带读偏移**：SOCKS5 的方法协商、用户名/密码子协商、CONNECT 子协商是三段独立报文，`Tunnel::offset` 在每段解析成功后前移该段长度，否则下一段会把上一段当成自己的开头重读（实测表现是「CONNECT 应答里读出未知 `ATYPE` 0」——那是方法协商回报的版本字节）。HTTP CONNECT 与 SOCKS5 共用同一个偏移口径：解析口只看得见 `[offset, filled)` 这段窗口。
- **隧道 leftover 接回读队列前端**：握手为读满不定长头部块而多读到的字节属于隧道，经实现侧接缝 `detail::seed_read()` 存入 `StreamState::read_ahead`，`drive_read` 先经 `satisfy_reads_from_ahead()` 交付这些字节再取内核字节。该接缝刻意不进公共 API：调用方没有理由手工伪造「内核之前的字节」，那会破坏「读到的字节恒等于线上字节」这条不变量。同时修正排队读的计数（`release_read_slot` 的额度按实际交付字节归还），否则 leftover 与内核字节混投时 `max_pending_bytes` 会虚高。
- **完成恒回到发起线程，且归队之后不设锁**：解析回调、交错定时器、隧道时限都可能在引擎线程落地，故每次进入编排状态前先 `run_on_origin()` 归队（与 `transport.cpp` 的 `deliver` 同一条通道、同一处局限：宿主从工作线程发起时以投递器的落点为准）。归队后状态转换全在同一条线程上串行，`Race` / `Tunnel` 两张表因此都没有互斥量——这不是省锁，而是「所有入口都在同一线程」的直接推论，去掉归队即失效。在途定时器与事件源回调以 `weak_ptr` 见证进入、编排状态由 `shared_ptr` 独占，用例结束时不会有迟到的回调落到已销毁的栈对象上。

- 错误码：本切片**不新增**，启用的是既有分岔——`net-endpoint-invalid`（空主机名 / 端口 0）、`net-dns-failed`（解析失败或零条可用）、`net-connect-failed` / `net-connect-timeout`（竞速全败携带的原因、隧道时限）、`net-proxy-auth-required` / `net-proxy-unreachable` / `net-proxy-unsupported` / `net-proxy-protocol`（§8.8.8 的换算口）。诊断文本一律只带代理与目标的 `host:port`，凭据不出现在任何 message 里。
- 回归：`utest_net_remote_connect` 十一例——`race_preference` 的两族交替与「不增不减 / 剔除本机 IPC 形态」、快败立即让位（交错窗口置 0 时第二条只可能由第一条的失败发出来，交付的是建成那条而非列表首条，且一次名字连接只查一次表）、首个成功独占交付而后来者**根本没开始**（窗口置 200 ms 后另起宽限窗，第二个监听口的 accept 计数保持 0，这条比「落败者已关闭」更强）、全败恰一次且携连接类原因、入参不合用与字面量都不查解析器且空回调不发起任何登记、HTTP CONNECT 隧道把 leftover 逐字节交回上层、CONNECT 拒绝按状态分码（`407` → 认证码，`403`/`502` → 不可达码）、SOCKS5 三阶段逐段走完并保留 leftover（含逐字节的方法协商问候与 CONNECT 请求形态）、SOCKS5 各阶段状态字节逐段分码（方法 `0xFF` 与子协商非零 → 认证码，`REP` 非零按 §8.8.8 分岔）、`Direct` 配置等价于直连且不开隧道、代理端口上没有服务时以失败收尾且 `watch` 侧 accept 计数为 0（**证明没有回退直连**）。除 `race_preference` 一例外全部在 wasm 腿 `AURORA_TEST_SKIP`（浏览器运行时既没有可失败又可恢复的套接字，也没有可竞速的套接字）。本机验证腿：Win32 与 WSL 同口径；「代理不在监听」一例在 Win32 上约 2 s（回环端口上的拒绝要等内核重试到点），非缺陷。WSL 腿补出一条时序裁决：`connect()` 成功只是把连接放进内核 backlog，监听口侧的 accept 交付**晚一轮泵**，故凡断言「对端已收到这条连接」的用例都必须同时等到 accept 计数就位（只等连接结果会把断言变成竞态，Linux 上稳定转红而 Windows 上掩盖着）；`utest_net_remote_connect` 的竞速两例与 `direct_proxy_config` 一例据此把等待谓词改成「连接出结果 **且** 监听口已交付」。


#### 8.8.13 分帧器：`net::Framer` 的三型形态与拉模型背压（传输族）

`include/aurora/net/framer.h` + `src/aurora/net/framer.cpp`：把 §8.8.11 交付的「这次读到了若干字节」切成「一条完整消息」，**只做这一件事**——没有 socket、没有平台头、没有线程，因此全部判据在零网络条件下逐值可断言（`StreamTransport` 只是它的字节来源之一）。公共面只有 `LengthByteOrder`、`Frame`、`FrameSink`、`FrameOptions`、`FeedReport`、`FinishReport` 与 `Framer`（三型工厂 `lines` / `until` / `length_prefixed` 加 `feed` / `finish` / `reset` / `buffered_bytes`），状态（`detail::FramerState`：型别、口径、一件缓冲、搜索起点、终态错误）全在实现侧，公共头只有前向声明。判据如下（提案 §11 把它拆成七条，本节的①同时给出「三型边界」与「空帧是语义而非噪声」两条口径、④同时给出「上限终态」与「工厂期校验」两条，内容不增不减）：

- **三型的边界判据各归其位**：行型只认 LF 与 CRLF（**裸 CR 是普通字节**，SSE 那类需要兼容裸 CR 的来源由上层先归一化，本层不猜——本库的事件流上层的处置不是归一化而是自带切行，见 §8.8.33），分隔符型认任意非空字节串，长度前缀型按 1..8 字节的定长字段解码（大端 / 小端由 `byte_order` 决定，`length_counts_prefix` 决定声明值含不含字段自身）。终止符、分隔符、长度字段本身**都不进帧体**；行型的空行与分隔符型的连续命中都是**空帧而不是噪声**——SSE 的事件边界正是空行，把它们当空白丢掉等于把所有事件粘成一条。
- **拉模型：每次 `feed()` 都吃掉全部输入**，交付多少条由回调返回值决定（`true` 继续、`false` 暂停）。被拒的那一帧本身已经交付，故 `FeedReport::delivered` 计的是「回调实际收到的帧数」，暂停之后的字节留在内部缓冲由下一次 `feed()`（可以是空 span，语义「只续投不新增」）续投，**既不丢也不重复投递**。调用方的正确背压动作是「暂停期间别再读那条流」，而不是把字节再喂一遍。空回调视为「一条都不投」：字节照吃、缓冲不动。
- **一件缓冲 + 回调期有效的视图**：`Frame::bytes` 指向本对象缓冲，前缀只在回调返回（或抛出）之后才被抹掉，所以「视图有效期 = 本次回调之内」是实现的直接结果而非额外纪律；抹除用一枚 RAII 完成，回调抛出时同样前移，否则异常展开后同一帧会被二次投递。搜索起点 `scan_from` 跨 `feed()` 保留，避免重扫已确认无边界的前缀；分隔符型只回退「长度减一」那段（尾部可能是分隔符前缀，跨边界的命中必须还能命中）。
- **两侧上限都是硬约束，且都是终态**：单条消息越过 `max_frame_bytes` 落 `net-framer-overflow`，缓冲（未交付的完整帧 + 凑不满一帧的残片）越过 `max_buffered_bytes` 落 `net-buffer-limit`；两者置位后所有操作原样回报同一条错误，直到 `reset()`（换一条连接复用本对象）。**超限处不重同步**——一条超长消息已足以说明字节流不可信，在残缺帧里找回边界会把错乱的偏移当成新消息的开头。口径校验在工厂期完成：上限为 0、缓冲小于一帧、空分隔符、分隔符超单帧上限、长度字段宽度不在 1..8 一律当场拒绝（`net-framer-config-invalid`），不留「静默接受无界帧或切错位置」的形态。
- **输入结束的语义随型别分岔**：行 / 分隔符型把没有自带终止符的尾巴补成最后一帧，并以 `Frame::unterminated == true` 标明来源，上层据此决定收下还是丢弃（SSE 按规范丢弃、行协议通常收下；**本库的事件流切片自带切行、不经本层**，前者说的是该形态下的规范处置，见 §8.8.33）；长度前缀型里「长度承诺未兑现」的字节不构成一条消息，直接丢弃并在 `FinishReport::dropped_bytes` 报出字节数。
- 错误码：本切片**新增两枚**——`net-framer-overflow`（`severity=error`、`retryable=false`）与 `net-framer-config-invalid`（`severity=error`、`retryable=false`），复用清单外的一枚 `net-buffer-limit`（§8.8.11 已有，语义扩展到「分帧缓冲越限」）。三枚的 `message` 都携 `detail=` 指明具体形态（超长的是无终止符残片还是声明值超限、越限的字节数与上限），排查时无需读码即可分支。
- 工具链面：`LengthByteOrder` 登记进 `tools/include/known_enums.h`，`itest_known_enums` 加编译期锚点；`aurora_api.json` 与 `codespec/ERROR_CATALOG.md` 由 `errors.toml` 一次生成刷新。伞头 `aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt` 同步收录 `net/framer.h`。
- 回归：`utest_net_framer` 十三例——LF/CRLF 双终止与跨 `feed()` 拼装、空行是空帧、裸 CR 归帧体、分隔符跨 feed 命中与空帧、暂停-续投不重复（含空回调惰性形态）、单帧超限到 `reset()` 复原的终态链、慢消费者越缓冲上限、长度前缀大小端与「字段拆成两次投递」、声明值含自身宽度与不足宽度的非法、声明超上限即拒、`finish()` 的型别分歧（补尾 vs 丢弃并报数）、五类工厂口径拒绝与 8 字节宽度上界合法、移动后落点惰性。分帧器无 fd 语义，故 wasm 腿无需跳过；本机验证腿：Win32 与 WSL 同口径（纯逻辑，两侧应逐值一致）。

#### 8.8.14 数据报传输：`DatagramTransport` 的消息边界、connect 过滤与组播 / 广播（传输族）

`include/aurora/net/datagram.h` + `src/aurora/net/datagram.cpp` 把 §8.8.3 的就绪基元、§8.8.4 的常驻引擎与 §8.8.2 的事件源注册口编排成「面向消息的异步数据报」，与 §8.8.11 的流传输**并列而非包含**：流面向字节、没有消息分界，数据报一条一条、每条自带边界与来源地址。公共面只有 `Datagram`、两枚完成别名（`DatagramSendDone` / `DatagramDone`）、`DatagramOptions` 与 `DatagramTransport`（工厂 `bind` / `connect`，操作 `send_to` / `send` / `receive` / `join_multicast_group` / `leave_multicast_group` / `set_multicast_loopback` / `set_broadcast_allowed` / `close`，观测 `is_open` / `native_handle` / `local_port` / `peer` / `pending_send_bytes` / `multicast_loopback()` / `broadcast_allowed()` / `cancellation`），**全部异步出口都是回调形态**（分层方向同 §8.8.11）。状态 `detail::DatagramState`（句柄、收发两条队列、事件源登记、代数、组播组记录、互斥量）字段全在实现侧，公共头只有前向声明与一枚实现侧工厂 `detail::DatagramFactory`。平台系统调用仍只有 `src/aurora/net/socket.cpp` 一处落点（不变量），`datagram.cpp` 经 §8.8.11 的 `src/aurora/net/detail/async_io.h` 接缝借出新增出口：建数据报套接字并绑定、固定对端、`sendto` / `send` / `recvfrom` 的三态形态、组播成员与回环、`SO_BROADCAST`。判据（前三条是**消息语义**，第四条起是**形态裁决**）：

- **一次 `receive()` 交付恰一条数据报**：绝不跨数据报拼装，也不把一条拆成两轮投递——接收槽与数据报一一对应，`FIFO` 且每枚槽只被满足一次。
- **零字节是一条消息**：`Datagram::bytes` 为空且 `truncated == false` 表示对端发了空报。数据报没有「对端已收摊」这个状态（UDP 无连接语义），故 0 字节不是 EOF 而是内容——把它做成终止信号会让上层永远读不到合法的空调用（与 §8.8.13「空帧是语义而非噪声」同源）。实现侧的同一条口径反过来约束入口：空 span 是**一条要发的空数据报**，不是「无事可做」，所以本层另设 `send` / `sendto` 出口而不复用把空 span 判为无进展的 `try_write`（那会让零长数据报永远悬挂）。
- **Win32 上零长数据报的来源可能缺失，这不算接收失败**：Windows 的 `recvfrom` 收到零长数据报时返回 0 却不回填来源 `sockaddr`（`addrlen` 保持调用前传入值、`ss_family` 仍为 `0`；本机实测 `n = 0` 而 `source_len = 128`、紧随其后的 5 字节数据报才是 `family = 2`）。因此「来源族认不出」不能一律折算成接收失败，否则对端合法发出的空数据报会作为 `net-socket-failed` 回给上层，与上一条「零字节是一条消息」直接相抵。判据分两档：`bytes == 0` 且来源解析不出时按成功交付、`Datagram::source` 为空（上层以未知来源落地）；`bytes > 0` 而来源仍解析失败则照旧判失败——真有字节却没有来源说明系统调用或地址布局出了问题，不能把消息当成功投递。契约见 [`src/aurora/net/detail/async_io.h`](../../src/aurora/net/detail/async_io.h) 的 `try_receive_datagram` 注释。
- **截断在库内判定，代价是一次复制**：Windows 的 `recvfrom` 在缓冲不足时失败并**整条丢弃**该数据报，POSIX 静默截断，同一份代码两条腿两种结局（`SPEC.PLATFORM.CONSISTENT-BEHAVIOR.001`）。故库内接收缓冲恒按内核上界 65535 字节配足、与合同口径无关，整条读进库内后再按「调用方缓冲长度与 `max_datagram_bytes` 取小者」裁剪并置 `Datagram::truncated`；被裁掉的尾部**不回头补投**——下一条槽交付的是下一条消息（用例以「预投两枚槽 + 发两条」的形状把这条钉死）。`max_datagram_bytes` 的语义因此是**发送侧拒收口径 + 单次交付上限**，而不是「递给内核的缓冲长度」；合法区间 `1..65535`，越界口径在 `bind()` 即拒。
- **收发失败不关闭套接字**：数据报没有连接状态可破坏，一条消息的失败（向广播地址发送却没置允许位、目标不可达引发的 `ECONNREFUSED`）不该让整枚套接字退役，故失败恰一次落到**该条请求**的回调上、队列继续推进。这与 §8.8.11「写失败即关流」是刻意的差别——那里失败意味着那条字节流已不可信。
- **connect 形态改的是两个入口而不只是过滤**：固定对端后内核只与该地址收发（接收侧过滤非对端数据报），发送侧必须走 `send(2)`：Linux 让带地址的 `sendto` 在已连接的数据报套接字上以 `EISCONN` 失败，Windows 却忽略该地址，同一调用不能有两种结局。于是 `send_to()` 在该形态上报 `net-option-conflict`（不是静默改道），未固定对端时调 `send()` 落 `net-endpoint-invalid`。
- **拉模型与内核丢弃**：没有待交付的接收槽就不注册可读关注，数据报留在内核接收队列；队列满时由内核丢弃。这是 UDP 的固有语义，本层不伪造排队、不为它编造错误码，也不设无界队列。关注方向、代数与尾批丢弃的机制与 §8.8.11 完全同源（重登记必 `++generation`），故取消 / 关闭后的登记数可同样以 `live_count()` 归零断言。
- **组播与 connect 互斥**（提案 §18-3）：内核在已 connect 的套接字上只收对端数据报，静默接受组播等于造出一个永远收不到包的配置，故该形态下 `join_multicast_group()` / `leave_multicast_group()` 一律报 `net-option-conflict`；需同时收单播与组播时用两枚 `DatagramTransport`。组地址须 `Endpoint::is_multicast()` 为真且族与套接字一致，否则在发起系统调用前落 `net-endpoint-invalid`；接收网卡由内核按路由选择（IPv4 取 `imr_interface = INADDR_ANY`，IPv6 的 `ipv6mr_interface` 填 zone id 的十进制值）；本层另记一份「已加入的组」，未加入过即离开时报 `net-option-failed` 而不是让内核去猜别的套接字加过什么。**不提供 `disconnect()`**：POSIX 无可靠取消连接语义、Windows 需换协议技巧，跨平台一致性不值得为此破例。
- **本机 IPC 形态一律拒绝**：`Endpoint::local()` 在 `bind()` / `connect()` / 发送目标三处都落 `net-endpoint-invalid`——本机 IPC 切片（§8.8.15）只落地**流式**形态，`AF_UNIX` `SOCK_DGRAM` 不进公共面；两平台都有 Unix 数据报，但它没有流式形态的那套半关闭与背压语义，做成「看起来一样、语义不同」的第三种流比不支持更难排查。
- **绑定与连接是同步 `Result` 工厂**：UDP 没有握手，`connect(2)` 在本地登记对端即完成，把它做成异步等于给一个不会失败的调用编造完成通道；端口 `0` 由系统分配并经 `local_port()` 回报。
- **背压是被发队列的总字节上限**：`max_pending_bytes`（缺省 1 MiB）约束 `sends` 里尚未整条进入内核的载荷副本，越限落 `net-buffer-limit`；单条越过 `max_datagram_bytes` 或 65535 内核上界同样在发起系统调用前即拒，`pending_send_bytes()` 是断言点。
- **空态与参数契约**：默认构造或移动后的句柄调用成员不崩、不悬挂，各以一次失败形态送达（`net-socket-failed`）；`receive()` 的空缓冲是**用法错误**（0 字节已被「空消息」占用，不能同时充当「没给缓冲」）落 `net-buffer-limit`；空回调不建副本、不登记事件源；`close()` 与 `cancel()` 让未完成的收发各以 `net-cancelled` 收尾一次，顺序恒为**先注销、后关句柄**（§18 第 1 项）。

- 错误码：本切片**新增一枚** `net-option-conflict`（`severity=error`、`retryable=false`）——两条设置在同一枚套接字上不能同时成立（connect 与组播、`send_to` 与固定对端），`message` 携 `detail=` 指明是哪一对，`hint` 直接给出「另开一枚套接字」的修法；复用 `net-endpoint-invalid` / `net-buffer-limit` / `net-cancelled` / `net-option-failed` / `net-socket-failed` / `net-recv-failed` / `net-send-failed` / `net-bind-failed` / `net-platform-unavailable`。数据报侧**没有**新增「超时」类码：UDP 无连接，本层也没有 per-datagram 定时器。
- 能力位：`Capabilities::udp` 随本切片点亮；同批补账把 `dns` 也点亮（§8.8.9 的 `net::Resolver` 早已落地，「能力位不得先于实现点亮」是双向约束）；`local_ipc` 随 §8.8.15 置真，且它是九枚里唯一由**运行期探测**得来的位；`tls` 仍恒假。wasm 腿的 `NullEngine` 一切为假、名为 `"none"`（§2「不提供假降级」）。
- 工具链面：`aurora_api.json` 与 `codespec/ERROR_CATALOG.md` 由 `errors.toml` 一次生成刷新；伞头 `aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt` 同步收录 `net/datagram.h`。
- 回归：`utest_net_datagram` 九例——回环数据报往返且 `source` 如实回报来源端口（双向各一次）、零长数据报是消息且其后一条照常送达、截断置位而下一槽拿的是下一条消息（含合同口径收紧的第二次裁剪）、connect 形态过滤第三方数据报且 `send_to` 报互斥 / `send` 走通、组播的互斥与校验分支及加入—离开—再离开的记录一致性（内核拒绝加入时整条用例判 `AURORA_TEST_SKIP`，因为那需要本机有可组播的路由，悄悄放行会让强断言永不执行）、广播允许位如实记录且**缺它时那条发送失败只作废那一条**（随后同一套接字的单播照常送达）、口径与高水位在发起系统调用前即拒（含 `bind()` 期的三类非法口径与本机 IPC 形态）、取消与关闭各恰一次收尾且登记数归零（含空态句柄与空回调）、引擎驱动形态不碰 `dispatch()` 也能收满。宿主驱动用例以 RAII 守卫进出 `set_host_driven(true)`，形态与纪律同 §8.8.11（完成回调里只用非致命断言）；wasm 腿无 fd 等待语义，用例体内 `AURORA_TEST_SKIP`。本机验证腿：Win32（Winsock）与 WSL（POSIX）同口径。

#### 8.8.15 本机 IPC 流与原生选项：`Endpoint::local` 上的同型传输（传输族）

`src/aurora/net/socket.cpp` 把 §8.8.11 的异步流打通到本机 IPC 地址族上，公共面只在 `include/aurora/net/transport.h` 补一枚 `StreamTransport::peer_credentials()` 与两枚值类型（`NativeOptions` / `PeerCredentials`）。四条定见：

- **本机 IPC 在每条腿上都落 `AF_UNIX`，不做 Windows 命名管道**：Windows 的 Winsock 自 Win10 起提供 `AF_UNIX` 流式套接字，而本层的全部就绪判据都建立在 poll 族对句柄的回答上——Winsock 的 `POLLIN` 位掩码（`0x300`）覆盖 `revents` 的 `0x100`，对端 `shutdown(SD_SEND)` 后本端报 `POLLHUP` 且 `recv` 回 0，即 §8.8.3 就绪基元与 §8.8.11 状态机**逐条原样可用**，因此两腿共用同一套流语义而不需要第二份实现。命名管道不是 socket 句柄：进不了事件源注册口，`native_handle()` 交出的东西在两条腿上含义不同，把它做成「本机 IPC 的第二种形态」等于让调用方按平台分支处理同一件事。落点仍只有 `src/aurora/net/socket.cpp` 一处（不变量继续成立）；Windows SDK 头不提供 `sockaddr_un`，故实现侧自带该结构声明，路径容量按本腿实际宽度在装配地址时二次校验（值类型那道闸取的是最宽一条腿，见 §8.8.1）。
- **同步阻塞面不接本机 IPC**：`blocking::StreamSocket::connect` / `blocking::Listener::bind` 对 `Endpoint::local()` 恒落 `net-endpoint-invalid`，路径形态只由异步传输族承载。同一份地址在两个面上给出两种结果，比统一拒掉更难排查；裁决随 §16 记录。
- **地址族专属的观测口各给确定答案，不伪造**：`peer_endpoint()` 在路径连接上落 `net-option-conflict`（提示改问 `peer_credentials()`），`local_port()` 恒 0，`is_loopback_peer()` 恒 false（回环判据只回答「IP 是否落在回环段」，本机 IPC 的连接本就只可能在同机发生）；`peer_credentials()` 反过来在 IP 连接上落 `net-option-conflict`——静默回一份全零身份会把「以为做了身份校验」的授权判断变成空转。身份取值只在 Linux / Android 腿用 `SO_PEERCRED` 登记（`src/aurora/net/socket.cpp` 内自带同布局的结构声明，不依赖 `_GNU_SOURCE` 才可见的 libc 类型名），其余腿以 `anonymous == true` 如实回报而不是伪造数值；macOS/BSD 的 `LOCAL_PEERCRED` 字段形态在本仓任何验证腿上都没有实测条件，因此不凭记忆实现（AGENTS 硬规则 4）。
- **`NativeOptions` 是逃生舱的一半，`native_handle()` 是另一半**：九项高频选项（`no_delay` `receive_buffer_bytes` `send_buffer_bytes` `reuse_address` `linger` `keep_alive_enabled` `keep_alive_idle` `keep_alive_interval` `keep_alive_probes` `source`）全部 `std::optional`，**未置值的字段一条 `setsockopt` 都不发起**，内核缺省原样保留；生效时机恒在 `connect()` / `bind()` 发起系统调用之前，因为 `SO_REUSEADDR` 与源地址在 bind 之后再设已无效，而本层不准备为「改了没反应」的第二入口编造语义。其余选项经 `native_handle()` 交出描述符自行接管。接受侧对每个新句柄**重放**监听口的选项集合——内核的选项继承表两腿不同（Linux 上 `TCP_NODELAY` 不随 `accept` 传下来，Winsock 传），同一份 `StreamOptions` 必须在两条腿上得到同一件事实。冲突一律落 `net-option-conflict` 而**不是静默忽略**：TCP 专属项（`no_delay`、keepalive 各档）出现在本机 IPC 流上、源地址出现在已绑定的句柄上、监听口句柄带源地址、`receive/send` 缓冲非正、`linger` 为负、显式关掉保活却仍设探活参数、源地址族与目标族不一致。平台不提供对应旋钮时同样不静默：Windows 的保活重试上限是系统级而非每连接（`net-option-failed` 写明），无每连接保活调档的腿整档报 `net-option-failed`。
- 错误码：本切片**无新增码**，产出的是既有码的新落点——`net-endpoint-invalid`（本机 IPC 路径超本腿容量、路径形态进同步面）、`net-option-conflict`（选项与地址族/句柄状态不匹配）、`net-option-failed`（平台无该旋钮、`SO_PEERCRED` 查询失败）、`net-bind-failed`（路径名字已被占用、源地址绑定失败）、`net-platform-unavailable`（本腿运行期开不出 `AF_UNIX`）。
- 能力位：`Capabilities::local_ipc` 随本切片置真，取值来自运行期探测而不是编译期声明（见 §8.8.4）。
- 工具链面：本切片**无新枚举**，故 `tools/include/known_enums.h` 与 `aurora_api.json` 的 `enums` 段零条目变化（`NativeOptions` / `PeerCredentials` 是值类型，schema 生成面只枚举控件、属性键与具名枚举，值类型不进该面），`check_api_budget` 与 `check_api_schema_sync` 同批复核为绿。公共头没有新增文件，伞头与 `tools/check/umbrella_manifest.txt` 因此无需收录动作。
- 回归：`utest_net_transport` 新增七例——路径端点上双向收发且三条观测口各给确定答案、对端身份只在登记过的腿给数值（IP 连接上问身份必冲突）、合法选项集合在系统调用前生效且接受侧重放后连接照常收发、TCP 专属项落在本机 IPC 上必冲突而缓冲窗口类两族通用、尺寸与方向矛盾的集合逐条在发起调用前被拒、路径长度的值类型那一档闸（空串 / 超最宽腿容量 / 恰等于容量的三态）、值类型放行但本腿装不下时在系统调用前落 `net-endpoint-invalid` 且「名字已被占用」的 bind 两腿同报 `net-bind-failed`。探测不过的腿整体 `AURORA_TEST_SKIP` 而非转红；wasm 无本机 IPC 语义，用例体内退避。本机验证腿：Win32（Winsock `AF_UNIX`）与 WSL（POSIX `AF_UNIX`）同口径，身份数值仅 Linux 腿强断言。

#### 8.8.16 同步阻塞面归位 `aurora::net::blocking` 与迁移期别名（传输族收口）

提案 §4 对旧三类型的处置在本切片落地，公共头换名而行为语义**逐值不动**：

- **落点**：类型声明搬进新公共头 `include/aurora/net/blocking.h`（命名空间 `aurora::net::blocking`），实现仍在 `src/aurora/net/socket.cpp`（该文件里 `blocking::StreamSocket` / `blocking::Listener` 的定义包在同一对命名空间括号内）——「平台 socket 头唯一落点」不变量不破，本切片不新增 `.cpp`，故 `CMakeLists.txt` 的源文件清单零变化。新头已入伞头 `include/aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt`（否则 `check_umbrella_header` 的「每个公共头都被分类」判据红）。
- **运行时归属（三段，规范性）**：① 本文件创建任何句柄前先过 `runtime_pinned()`，它取一枚**进程级、只申请不归还**的 Winsock 引用——「只申请不还」是刻意取舍而非疏漏，与 §8.8.2 注册口单例「刻意不析构」同一条裁决：`WSACleanup` 落在静态析构阶段后，任何退出路径上的 socket 调用都会撞 `WSANOTINITIALISED`，而本库不承诺退出期行为；取不到运行时以 `net-runtime-failed` 显式失败，不退化成 `net-socket-failed`（那会把「平台运行时没起来」误报成「这一次调用失败」，掩盖成因）。② 引擎、异步流传输与数据报各自持一成员 `detail::Session`，随自身生命周期申请与归还——这是 §4「引擎自身管理运行时生命周期」的落点。③ 使用方不再感知：`aurora::net::blocking` 的两类型没有任何需要先构造的运行时前置件，`Session` 降为库内细节（`src/aurora/net/detail/runtime.h`，非公共头）。名字解析（`getaddrinfo`）同样自带会话，其前置条件由实现侧承担。
- **旧名已移除**：`aurora::net::{StreamSocket,Listener}` 两枚旧名已在本版本从公共面删除，仅余 `aurora::net::blocking` 同名类型（成员逐名不变）；迁移即把名字前缀改为 `blocking::`、包含改 `#include "aurora/net/blocking.h"`，无需其它改动。**禁止改动 `blocking` 的行为语义**，否则既有调用点行为漂移无人可辨。
- **消费者同批迁移**：`InspectorServer` 删掉运行时会话成员、监听与客户端句柄改走 `net::blocking`，REST 协议语义逐值不变（4 MiB body 上限、`Connection: close`、非回环对端 403、异常兜底 500）；`tools/servers/inspector_client.h` 的 `http_request` 签名与响应语义不变，其契约错误串（`connect() failed on 127.0.0.1:<port>`、`empty response`、`refusing non-loopback host: …`、`io timeout setup failed`）全部保留，只有 `socket runtime initialization failed` 因无来源而删除（全仓断言已核）；五处测试（`utest_net_socket` `utest_net_poll` `utest_net_engine` `utest_inspector_client` `itest_inspector_robustness`）删除自备会话并把回环桩改指 `blocking`。`utest_net_socket` 沿用现文件名，仅把「目标单元」指向 `blocking.h`——历史 §8.8 回归条目仍以该文件名为可达引用。
- 错误码：本切片**无新增码**，`net-runtime-failed` 获得新落点（此前只在会话构造失败时产生，现在句柄创建点即可能产出）。
- 回归：Windows（MinGW）与 WSL（POSIX）两条验证腿上，上述六个套件全绿；Windows 腿的 IPv6 双栈用例因本机 v6-only 而 `AURORA_TEST_SKIP`（环境缺失，非行为差异）。1MiB+7 往返用例的读线程结构与「对端关闭 = `read_some` 返回 0」口径均未改动，是「别名只做转发、语义零漂移」的主要证据。

#### 8.8.17 测试替身与等待辅助：脚本化时钟、脚本化对端与共用泵（测试替身切片）

提案 §14 承诺的「离线可验证」在本切片落地：故障现场不再靠真实网络与真实时钟碰运气，等待口径不再逐文件复制。设施全在 `tests/framework/`（仓库私有，不进 `include/`、不进 `aurora_api.json`），公共 API 与库行为除下述一处缺陷修正外零改动。

- **落点四份头 + 一枚库内接缝**：`async_wait.h`（条件等待与超时自报）、`net_wait.h`（宿主驱动泵）、`fake_engine.h`（脚本化时钟的 `net::Engine` 替身与作用域守卫）、`scripted_peer.h`（按脚本应答的回环监听口，用于代理握手与隧道类故障）。替身时钟接进库的路径是 `src/aurora/net/detail/engine_override.h` 的进程级 `Engine*` 覆盖接缝（内部头，`Engine::instance()` 先查它再回落单例）——**公共面不提供「换掉引擎」的开关**，那等于把完成投递线程的所有权交给调用方。
- **三类职责互不重叠**：`FakeEngine` 只管**时间**（到期任务由用例显式推进），`ScriptedPeer` 只管**对端字节**，`net_wait.h` 只管**就绪泵**。缺任何一条都会红成别的故障：`Engine::post` 的立即任务（名字解析、竞速交错）在脚本化时钟下没人跑，用例就一直睡到预算耗尽，报「超时」而不是「忘了推时钟」——故 `FakeEngineScope` 安装替身时同步把 `run_pending` 挂进泵尾巴（`pump_tail_slot()`），拆除时先摘尾巴再交回引擎入口，次序与安装相反。
- **等待口径收拢**：`wait_ready` 窗口 20 ms、预算 3 s、`HostDriven` / `EngineGuard` / `pump_once` 此前在 `utest_net_transport` / `utest_net_remote_connect` / `utest_net_datagram` / `utest_net_engine` 四份文件里各写一遍（预算还 2 s / 3 s / 1 s 不一），现一律取自这两份框架头；文件内只留把共用形态接回既有调用点的薄转发。**转发返回静默 `bool`**：竞速用例把 `pump_until` 的结果当分支条件用，替身目录里「这段时间里不该发生」的判据用负向断言，转发若自带断言会把正常分支与负向判据反着报成红灯。口径正文见 [`CODING_STANDARDS.md`](../CODING_STANDARDS.md) §3.7。
- **故障目录覆盖度**：`utest_net_test_double` 14 例覆盖七类全部——超时、取消、半关闭、乱序（在流上表现为**分帧边界错位**而不是丢包）、超大帧、代理不可达、TLS 握手失败，另加慢连接（握手停在半路）；每类都断言「结局码 + 恰一次交付 + 事件源已释放」。第七类随 TLS 切片补进目录（`a_peer_fatal_alert_settles_the_handshake_exactly_once`：脚本化明文对端在收到 `ClientHello` 头之后回一条 `alert(21) / handshake_failure(40)`，判据为该次握手恰一次结局、通道不处于打开态、事件源已释放且**不悬挂**；结局码按 §8.8.18 的「告警与记录层失败同码」口径为 `net-tls-handshake-failed`）。此前记下的「TLS 尚未落地，先以连上了但握手永不完成的超时形态兑现」一并作废——那一枚超时形态（`a_silent_proxy_times_out_exactly_once_without_wall_clock`）保留，因为它测的是时限裁决而不是告警处置。裁决与理由见提案 §16 第 17、22 项。
- **零出站是构造性成立而非环境假设**：用例只连回环；「端口上没有服务」经「绑定即关闭」取得而不写死端口号；每条连接都断言 `is_loopback_peer()`，故禁网 CI 上不存在可达的外呼路径，判据 12 的「CI 无出站」前提由此可证伪而不是靠约定。
- **库内缺陷修正（一处）**：`connect_via_proxy` 的时限回调改为**先落超时结局、再关在途的那条腿**。原先次序相反，`close()` 让未完成的握手读以「已取消」再回一次并先占住结局，调用方看到的失败原因就是 `net-cancelled` 而不是 `net-connect-timeout`——同一件事实的两种说法必须留下成因那一种。判据为替身目录的「静默代理」用例（红时正是报成取消）。
- 错误码：本切片**无新增码**，也未启用新落点。
- 回归：net 与基础件相关共 **15 个套件 147 例**两腿同口径复跑。Windows（MinGW）腿 146 通过 + 1 跳过（`utest_net_socket` 的 IPv6 双栈用例因本机 v6-only，属环境缺失非行为差异），其中 `utest_net_test_double` 13 / `utest_net_transport` 17 / `utest_net_remote_connect` 11 / `utest_net_datagram` 9 / `utest_net_engine` 9 / `utest_framework_async_wait` 8；WSL（POSIX）腿同 15 套 **147 例全通过**（`utest_net_socket` 13 例含 IPv6 两例，逐值与 Windows 腿一致）。`utest_net_remote_connect` 在两腿同为 11 例，WSL 腿实测合计 2593 ms（最慢一条是竞速窗口本身，非等待预算撑大）。

#### 8.8.18 TLS 通道：`TlsTransport` 会话状态机与可插拔后端注册表（TLS 切片）

公共头 `include/aurora/net/tls.h`（`TlsContext` / `TlsVersion` / `PeerCertificate` / `TlsTransport` / `TlsHandshakeDone`）+ 公共后端契约 `include/aurora/net/tls_backend.h`（`TlsBackend` 抽象基类 / `TlsDataState` / `TlsBackendRegistration` 与注册五口）+ 平台无关实现 `src/aurora/net/tls.cpp` + 注册表与解析 `src/aurora/net/tls_backend.cpp` + 库内声明头 `src/aurora/net/detail/tls_backend.h`（四枚内置工厂的唯一入口名与注册表内部钩子）+ 后端 TU（四枚文件恒在源列表里、每枚整体自罩在自己的引擎宏下，**被编进来的枚数由装配面决定且可以多枚**：Windows `tls_schannel.cpp`、macOS `tls_securetransport.cpp`、OpenSSL provider 腿 `tls_openssl.cpp`、仓库内置源码 mbedTLS 腿 `tls_mbedtls.cpp`）+ 装配唯一决策点 `cmake/AuroraNetTls.cmake`。**只有客户端**：没有 `TlsListener`，本库的监听腿是本机 IPC 与 Inspector 回路，不构成公网服务端场景。握手成功之后与 §8.8.11 的流**逐字同构**（读队列按登记次序满足、0 字节 = 对端关闭写向、写高水位背压、暂停读、取消、半关闭），故 L3 协议引擎不需要知道底下是否加密。公共头**零平台宏**（`SPEC.PLATFORM.ZERO-IFDEF.001`），也没有第二个「TLS 是否可用」的查询入口。

- **后端是注册表里的候选，不是编译期的唯一选择**：`register_tls_backend` / `unregister_tls_backend` / `available_tls_backends` / `set_default_tls_backends` / `default_tls_backends` 五口构成公共契约，内置四腿以同一形态注册（id 依次 `schannel` / `securetransport` / `openssl` / `mbedtls`，优先级 100 / 100 / 60 / 40），第三方后端与测试替身因此与内置腿走同一条入口。注册项只有 `id` / `priority` / `create` 三枚字段：**不设第二份名字**（诊断点名的必须就是可以填回 `TlsContext::backend` 的那个串）、**不设 `supports()` 谓词**（工厂本来就会在「这一枚表达不了该口径」时落 `net-platform-unavailable`，再加谓词只会造出「谓词说行、工厂说不行」的第二真相源）。规则：`id` 空或 `create` 空 → `general-invalid-argument`；`id` 已在案 → `net-option-conflict` 且**不覆盖**（静默替换别人注册的后端比失败更难排查，想换先注销）。注销内置 id 是调用方的合法决定，注销后起手的候选链里就没有它；注销不影响**已在途**的会话（它们持有自己的 `unique_ptr`），这是本类型生命周期唯一的硬承诺。
- **缺省是有序候选链，覆盖是单值**：`set_default_tls_backends(chain)` 建立全局次序（去重后逐项要求非空，空串 → `general-invalid-argument`；重复项 → 同码，因为次序本身有语义、重复没有），**只校验形态不校验存在性**——第三方后端的注册次序与配置次序没有先后保证，置入即拒会把「先配链、后加载插件」这一常见启动顺序变成不可用形态；空链是合法值，语义为「起手不选任何后端，除非每次握手显式指定」。未置链时缺省序为 `priority` 降序、同值按注册次序。`TlsContext::backend` 置值即**只用那一枚、绝不回落**：显式指定就是决定，悄悄换成别的后端等于推翻它（决定里常含合规口径）。
- **回落只发生在握手开始前，且只有两种确定形态可以跳**：解析发生在起手、一次成型，产出的后端实例与 id 一并固化进会话。可跳过的下一步只有「候选未注册」与工厂落 `net-tls-engine-unavailable` / `net-platform-unavailable`（后者说的就是这一枚表达不了这份口径），跳过时留 `warning` 点名 id 与原因；链里其余任何失败（口令错、PEM 读不开、版本界不合法）**终止整条链**并以该原因收尾——一次配置错误被另一条腿「凑成功」接走，比失败更难排查。后端一旦造出并开始握手**永不换后端**：信任根在各腿各自实现里，换腿即换一次校验的口径，那等于把证书拒绝的处置权交给调度器。整链解析不出可用后端时落 `net-tls-engine-unavailable`，detail 点名链里的项与实际在案的 id。
- **接缝是进程内的源码级 C++ 契约，不是 C ABI**：`TlsBackend` 基类构造 `protected`、禁拷贝禁移动、析构虚，七个纯虚函数与「后端持有密文缓冲」的分工边界全部不变。插件的编译与链接由调用方在同一工具链、同一 CRT 下保证，本库不承诺跨编译器 / 跨 CRT 的二进制兼容——这条如实写进公共头注释而不是含糊过去。注册表内部以一枚互斥量串行化状态、读取即拷出快照，且**绝不持锁调用工厂**（工厂是调用方代码，它在回调里注册或注销后端是一处自死锁）。
- **`TlsTransport::backend()` 回报实际生效的后端 id**：握手成功后与 `context.backend` 的指定值逐字相同；Auto 形态下回报链里第一个**能**表达该口径的 id。空态或已关闭落 `net-socket-failed`，与 `peer_certificate()` 同口径——关掉通道后再报「当前后端」会诱导复用。

- **分工边界是规范性的一条：后端持有密文缓冲**。握手的分帧、记录边界与 leftover 的归位只有后端自己清楚（Schannel 按 `SECBUFFER_STREAM` 就地消费并回写剩余长度，OpenSSL/mbedTLS 按 memory BIO 推拉），把它抬到公共侧就得再表达一次「一条记录」的概念。上层只做三件事：`push_incoming()` 投字节、催后端推进、把 `outgoing` 交付底层流。接缝不承诺 thread-safe——会话状态机以每连接一枚互斥量串行化全部调用，后端因此可以用裸成员。
- **`next_records(plaintext, outgoing)` 的第二枚出参是例外通路**：数据阶段也可能产出手握字节（服务端发起的重协商、TLS 1.3 的后握手 NewSessionTicket）。实测形态是 `DecryptMessage` 回 `SEC_I_RENEGOTIATE`（票据以 255 字节记录抵达）——**跳过这一轮次不可行**：一次往返只消费一条外层记录，不补一次无输入的 `InitializeSecurityContext` 的话，同一上下文里的下一条记录一律以 `SEC_E_DECODE_BITS` 失败。把「数据阶段只产明文」当简化写进接缝，等于把系统的合法状态机切成两半。
- **能力位与「调用真的能成功」严格同源**：`Engine::capabilities().tls` 由 `detail::tls_backend_available()` 回答，而它读的是**注册表是否非空**——内置后端在首次访问时就地安装，安装集合由被编进来的 TU 决定，调用方注销全部内置后端或注入一枚自研后端同样改变答案。装配模块因此只保证「宏与被编进来的 TU 逐一对应」，不在这里放运行期真值；能力位先于实现点亮会诱导调用方去分支一条今天不存在的路径。
- **口径不合在零后端处即判**（`invalid_inputs_are_decided_before_any_backend` 用例覆盖）：空 `server_name` 与 IP 字面量落 `net-endpoint-invalid`（IP 目标按证书校验语义没有可核对的名字，本层不跳过校验）、`max_version` 低于 `min_version` 落 `net-tls-version-mismatch`（允许集为空是配置矛盾，不该由协商现场去发现）、空回调不发起任何登记。危险开关 `allow_insecure_certificate` 置真时在发起处留一条 `warning` 诊断（正文点名「local testing only」），它跳过的是链与主机名判定，**不影响 SPKI pin**——「不设防」与「防错对象」是两条必须能分别表达的决策。
- **信任判定由本层产出，系统不给「半个结论」**（Windows 腿的落码形态）：凭据恒带 `SCH_CRED_MANUAL_CRED_VALIDATION`，信任结论一律由 `verify_chain()` 经 CryptoAPI 链引擎产出。理由是追加信任根这件事在 Schannel 的自动校验通路里做不到：`trusted_certificates` 与系统 ROOT 库**合并**成内存存储后交 `CERT_CHAIN_ENGINE_CONFIG.hExclusiveRoot`（未给追加根时传空引擎 = 完全走系统缺省策略，两条通路互不遮蔽）；做成替换会让所有对接公网的用例突然不认合法证书。链的中间证书不需要本层搬运——Schannel 把对端送来的整条链挂在叶子所属的内存存储上，实测 `entries` 随对端发送的张数增长，故把它作为 `hAdditionalStore` 交出即可；`SECPKG_ATTR_REMOTE_CERT_CHAIN` **本机实测不可用**（返回结构 `cbSize=1`，按链上下文解引用即访问违例）。只认叶子会建成部分链（`CERT_TRUST_IS_PARTIAL_CHAIN`）而被读成「证书不可信」，现场指向完全错误的方向。**吊销检查不在本腿**：`CertGetCertificateChain` 的 `dwFlags` 为 0，即不拉 CRL 也不走 OCSP——离线可验证的判据集合里没有它，接进去等于给每条握手加一次外呼，记为已知边界而非疏漏。
- **主机名核对按 SAN 优先、CN 只在 SAN 扩展完全不存在时兜底**：SAN 里存在 dNSName 却没有一条命中，说明证书已明确表达「可核对的名字不在这张证书里」，再拿 CN 兜底等于把现代证书规则退回 2000 年代。**「扩展存在」与「其中有 dNSName」是两件事**：SAN 扩展存在但只装了 IP / URI 等条目、一个 dNSName 都没有时同样不回看 CN，扩展存在却解码失败也按「存在」计（宁可拒绝，不静默放宽）；只有整张证书里根本没有 SAN 扩展，手写侧才按传统形态回落到 CN，并在诊断里点名目标主机。通配符只允许最左标签（`name_matches`），且大小写不敏感。这里是**唯一**一处权威表述：其余三套后端把名字判定交给各自的库内 / 平台 RFC 6125 通路，在「只有 CN、没有 SAN 扩展」的证书上按自己的现行策略裁决，与手写侧的 CN 回落可以不同——这一处平台策略分叉不强行统一为一份匹配规则，而是由 `utest_net_tls` 的跨后端对账用例按「四类证书 × 每一套注册后端」逐格记录结论、写进用例输出，每格只接受「放行」或 `net-tls-cert-rejected`，不出现无结论的空档。
- **SPKI pin 的形态是跨后端逐值判据**：`PeerCertificate::public_key_sha256` = base64(SHA-256(DER(`SubjectPublicKeyInfo`)))，不是整证摘要也不是十六进制指纹——按整证 pin 会在证书续签（公钥不变）时无预警失配，而那是运维最常见的「换证不换钥匙」。判定在 `net/tls.cpp` 完成（与后端无关），不命中落 `net-tls-pin-mismatch` 并把命中的摘要带进 `message`。摘要计算侧有一条硬约束：`BCrypt*Hash` 的哈希长度**现问不假设**、失败一律回空串——把失败读成「一枚全零摘要」会让「pin 不命中」被静默吞掉（本函数第一版正是这样）。
- **客户端 ALPN 宣告的通路只有一条，且不在凭据层**：`TLS_PARAMETERS` 的 `rgstrAlpnIds` 按文档是给「该组参数所适用的 ALPN 标识」划定范围，本机实测无论宽窄字符编码都协商不出结果（`SECPKG_ATTR_APPLICATION_PROTOCOL` 恒回 status=None）。可用形态是**首枚** `InitializeSecurityContextW` 随附的 `SECBUFFER_APPLICATION_PROTOCOLS` 输入缓冲，载荷布局为 `u32 长度 | u32 ext=ALPN | u16 表字节数 | (u8 单条长度 + ASCII 标识)*`（`ISC_REQ_ALPN` 请求位实测非必要，故不带）；系统只在生成 ClientHello 那一次读它，之后的调用给了也不生效。空集合必须**不产缓冲**：带着 12 字节的空表调用会回 `SEC_E_ILLEGAL_MESSAGE` 且连 ClientHello 都发不出去（本层由 5 通过/13 失败的整片回归实测出这条）。协商结果经 `SECPKG_ATTR_APPLICATION_PROTOCOL` 回读，未宣告与未选中都回 `net-option-conflict` 而**不是空串**——把「没有 ALPN」报成空串会让调用方把「未协商」误读成「协商出一个空协议」，后者的正确处置是关掉连接。
- **mTLS 客户端身份只认带私钥登记的那一张证书**：`TlsContext::client_identity` 是 PKCS#12 的**字节内容**（口令 `client_identity_passphrase`），导入个人存储后必须逐张查 `CERT_KEY_PROV_INFO_PROP_ID`；把没有私钥的证书交给 Schannel，只会在需要客户端认证时才失败，而那次失败看起来像「对端拒了我」，现场不留任何配置信息。没有可用私钥即在工厂里落 `general-invalid-argument`。
- **客户端身份的 PEM 形态走 OpenSSL / mbedTLS / Apple SecureTransport 三条引擎腿，且配对判据走在装进会话之前**：`TlsContext::client_certificate_pem` / `client_private_key_pem`（各为 `std::optional<std::string>`）与 PKCS#12 那枚 `client_identity` **互斥**，同置即 `net-option-conflict`；只置证书不置私钥同样落这一枚——「带了身份却没私钥」的连接必然在需要客户端认证时被拒，而那次拒绝看起来像对端的问题。SecureTransport 腿在内存里解析未加密私钥（PKCS#8 的 `rsaEncryption` / `id-ecPublicKey`、传统 `RSA PRIVATE KEY` PKCS#1、`EC PRIVATE KEY` SEC1，椭圆曲线只接 NIST P-256 / P-384 / P-521），经 `SecKeyCreateWithData` 造私钥、`SecCertificateCreateWithData` 造叶证书、`SecIdentityCreate`（macOS 10.12+）装配 `SecIdentityRef` 后交 `SSLSetCertificate`（数组 `[identity, 中间证书...]`，不落钥匙串）；加密的 `ENCRYPTED PRIVATE KEY` 块与不支持的算法/曲线显式拒绝，不静默丢掉身份。Windows Schannel 仍无「从内存里的 PEM 造一枚可导出的身份」的公开通路，置值即在起手显式落 `net-platform-unavailable`，**不回落成不带证书的连接**；该码在候选链里属于「可跳过」那一类——Auto 形态下这一枚被跳过、链继续下一枚，显式指定该后端时原样交出（两条都不等于「悄悄不带证书」）。这一条把 §16 第 20 项记下的 mbedTLS 腿 PKCS#12 缺口补成了正向能力（该腿今天装得了 PEM 身份，PKCS#12 仍缺，那枚用例据此报成缺项）。证书侧「链里到底有没有一张可用证书」是**一条事实、两型证据合一判**：`mbedtls_x509_crt_parse` 的负返回码与 `raw.p == nullptr` 交出同一句诊断，拆成两支时摘掉任一半天平线上另一半仍会说同一句话、用例照绿——**实测正是如此**（变异 M1 存活），合起来才是「摘掉就没得说」的那一处，判据由 `a_pem_client_identity_without_a_certificate_is_refused` 盯住。判空口径取 `raw.p` 而非 `next`：对刚 `init` 的空结构，第一张证书是**就地填进结构体本身**的，`next` 从第二张起才挂，按 `next` 判空会把一份合法身份读成空的。配对判据在三条腿上都走在**装入之前**（OpenSSL `X509_check_private_key`、mbedTLS `mbedtls_pk_check_pair`、SecureTransport `SecCertificateCopyKey` 与 `SecKeyCopyPublicKey` 的 `SecKeyCopyExternalRepresentation` 逐字节比对），失败时 ctx 上还没落下半份凭据，三腿对同一件事因此都含「the client private key does not match the client certificate」这句诊断——OpenSSL 3 本来会在 `SSL_CTX_use_PrivateKey` 里顺手比对并回一句引擎自己的步骤名（`key values mismatch`），那是实现细节而不是调用方要听的诊断；`SSL_CTX_check_private_key` 留作装完之后的最后一道复核，使「本层返回成功」恒等于「ctx 自己确认过这条链配这把私钥」。加密私钥本层不解（口令形态请调用方先行解密后传入）；链里个别条目不合口味也不放行（`parse` 的回正数即「有 N 段不是证书」），调用方自己给的材料没有「半条链送出去」这一说，那只会换来对端一次无法解释的拒绝。这些诊断一律走 `make_error_raw(code, message)` 的**自定义消息**形态而不是 `make_error(code, ErrorParams)` 的模板参数形态：`general-invalid-argument` 在码表里的模板没有 `{detail}` 槽位，传 `detail` 会被静默丢掉——**这是既有的系统性账，本切片只在自己这几处绕开，没有改码表**。
- **结局纪律：每个请求恰一次，且所有分支共用同一条收尾**——登记动作在锁内、交付在锁外，分支里就地 `return` 会跳过 `fire(tasks)`，被丢弃的正是「读必须有结局」那批回调（现场表现为挂起的读永远不落地，`peer_process_disappearance_settles_a_pending_read` 抓到的就是这条）。同批修正两处：`resume_read()` **必须先解底层流的暂停**再推进会话（顺序反了就是死锁形态：本层催出的读投递被仍在生效的暂停挡回，而挡回来的请求只有恢复后才可能被满足）；`peer_certificate()` 在通道已关闭后按公共头口径回 `net-socket-failed`，而不是继续交出固化的摘要。关闭幂等、`close()` 后一切读写都有确定结局、不悬挂。
- **三枚引擎各有唯一装配入口（Linux 系统栈缺位即无后端）**：`AURORA_ENABLE_NET_TLS_SYSTEM`（系统栈 Schannel / SecureTransport，Win32 / APPLE 缺省 `ON`，在不具备可驱动系统栈的平台置 `ON` 即 configure 期硬失败）、`AURORA_NET_TLS_PROVIDERS`（OpenSSL provider 列表，现**只承载 OpenSSL**）与 `AURORA_ENABLE_NET_TLS_MBEDTLS`（内置源码 mbedTLS，缺省 `OFF`）互相独立，任意并开即多条腿同时在案——这正是「Windows 给了 OpenSSL 安装根也保住 Schannel」的构建面。
    - **OpenSSL provider 逐项规则**：值形如 `<static|shared>:<prefix>`，分隔符接受 `;` 与 `,`；`prefix` **只接受安装根**（不做向上猜测或递归搜索，写错路径时诊断打印实际检查过的 `include/` 与 `lib/` 组合）。种类判定只看头：`<prefix>/include/openssl/ssl.h` 命中即 OpenSSL；该根只探到 `<prefix>/include/mbedtls/ssl.h` 而无 OpenSSL 头 → configure 期硬失败并指向 `AURORA_ENABLE_NET_TLS_MBEDTLS`（mbedTLS 已不再是 provider）；两者皆无同样硬失败而不是静默降级成「无 TLS」。`AURORA_ENABLE_NET_TLS_OPENSSL` 由探测推导、**不接受手工设置**。库定位只查 OpenSSL 自己的库名 `ssl` / `crypto`（不再取 ssl/mbedtls 并集——并集会让「头推导出 mbedTLS、却链上 OpenSSL 的库」在混挂两套库的安装根里成立），除 `lib/` 外还查 `lib/<三元组>`（Debian multiarch 的实际位置，属「安装根」口径之内）。**至多一枚 OpenSSL provider**（两个 OpenSSL 根没有可区分的语义，重复命中即硬失败）；探测通过后建 `aurora::net::tls.openssl`，`shared` 的运行期寻址交宿主部署、不写 RPATH。
    - **mbedTLS 由仓库内置源码构建**：`AURORA_ENABLE_NET_TLS_MBEDTLS=ON` 即 `add_subdirectory(third_party/mbedtls … EXCLUDE_FROM_ALL)` 编出 `mbedtls` / `mbedx509` / `mbedcrypto`，按 GNU ld 左到右序聚合成 `aurora::net::tls.mbedtls`（x509 排在 crypto 之前，否则静态链会把 `mbedtls_pk_parse_subpubkey` 报成未定义）；缺省 `OFF`，子项目自带的 `install()` 由 `SKIP_INSTALL_RULES` 抑制以免污染本库手写的 AuroraConfig 导出包，`CMAKE_POLICY_VERSION_MINIMUM` 抬到 3.10 以免上游 `cmake_minimum_required(3.5.1)` 在 CMake 4.x 下升级成硬错误。旧「provider 安装根挂 mbedTLS」的写法废弃。
    - 探测 / 内置通过后各引擎按种类目标聚合进 `aurora::net::tls`（本体 / 测试 / 工具 / 安装侧引用点名字不随枚数变化），`target_link_libraries(aurora PRIVATE …)` 传导；引擎宏一律 `PRIVATE` 作用域（公共头零 `#ifdef`，消费者编译不需要它）。系统栈腿的链接面（`secur32 crypt32 bcrypt` / `-framework Security -framework CoreFoundation`）只由 `AURORA_ENABLE_NET_TLS_SYSTEM` 决定、PUBLIC 传导，与其余两枚是否存在无关。仓库**自带 mbedTLS 源码、不自带 OpenSSL**（许可证随各自上游 LICENSE 登记进 `THIRD_PARTY_LICENSES.md`）。
- 错误码：本切片启用 §10 已规划的 `net-tls-handshake-failed` / `net-tls-cert-rejected` / `net-tls-version-mismatch` / `net-tls-engine-unavailable` / `net-tls-pin-mismatch` 五枚，**无新增码**；失败 `message` 一律携带后端原生状态码的十六进制形态（`status=0x80090326` 一类），因为「谁拒了我」只有原生码能区分。
- **对端 fatal alert 与记录层失败同码**：三腿都没有可依赖的 alert 描述符出口（Schannel 只回 `SEC_E_*`、OpenSSL 回 `SSL_get_error` + reason 文本、mbedTLS 回握手返回码与 `mbedtls_ssl_get_verify_result`），故不补「收到致命告警」的第六枚码——那会让调用方以为能按告警类型分支，而今天只能读文本。告警一律落 `net-tls-handshake-failed` 并把平台成因写进 `detail`；离线判据（「对端在 `ClientHello` 之后回 fatal alert」）在 §8.8.17 的故障目录里以 `net-tls-handshake-failed` + 不悬挂 + 事件源已释放三条收口。裁决理由与顺延见提案 §16 第 22 项。
- **「服务端要求客户端证书」的拒绝时机随协议版本分岔，公共侧只承诺「匿名会话拿不到回显」**：TLS 1.2 及以下是握手内事件（服务端在 `CertificateRequest` 后直接告警终止），TLS 1.3 是**握手后**事件——客户端的 `SSL_connect` / `SSLHandshake` 已经成功，致命告警在第一次记录交换时才抵达（`RFC 8446` §4.3.2 / §4.4.2 的时序）。故「握手返回成功」不蕴含「服务端已接受客户端证书」，判据也不能写成「匿名握手必须失败」。实测：OpenSSL / mbedTLS 两条腿先成功后落败、Windows（Schannel）在握手内即拒，用例按腿无关形态收口（匿名半只断言「不得取得回显且必须有结局」）。见提案 §16 第 19 项。
- **OpenSSL / mbedTLS 两条引擎腿的字节推拉各自贴合自家形态**：OpenSSL 用两枚 memory BIO（收发各一，所有权随 `SSL_set_bio` 移交，此后由 `SSL_free` 释放），mbedTLS 用 `mbedtls_ssl_set_bio()` 挂本层的 `bio_send` / `bio_recv` 回调、取不到字节时回 `MBEDTLS_ERR_SSL_WANT_READ`。两者与 Schannel 的 `SECBUFFER_STREAM` 就地消费、SecureTransport 的 `SSLSetIOFuncs` + `errSSLWouldBlock` 一起，构成同一接缝（后端持密文缓冲）的四种实现——接缝只承诺「上层交付底层流」，不承诺后端内部形态一致。mbedTLS 侧另两条口径如实记账：熵源走 PSA（`psa_generate_random()`，无返回码故失败不可见）、**不装** `mbedtls_threading_set_alt()`（那是全进程的一次性决定），串行化完全依赖本接缝的每连接互斥量。
- **macOS 系统栈腿的四处形态与一处已知不重合**：信任判定经 `kSSLSessionOptionBreakOnServerAuth` 交回本层（该开关一设即关闭系统栈的自动校验，文档写明），追加根经 `SecTrustSetAnchorCertificates` + `SecTrustSetAnchorCertificatesOnly(false)` **合并**进系统根、判定用 `SecTrustEvaluateWithError`，校验完再调一次 `SSLHandshake` 续跑；主机名判定交 `SecPolicyCreateSSL(true, hostname)`（与 OpenSSL 腿交 `SSL_set1_host` 同口径），因此本腿**不做** CN 回落，而 Schannel 腿的手工校验通路必须自己实现、对「只有 CN 没有 SAN」的证书回落到 CN——这一处跨腿差异属平台现行策略，唯一权威表述见本节「主机名核对按 SAN 优先」条，逐格结论见跨后端对账用例；`PeerCertificate::public_key_sha256` 在本腿由证书 DER 内切 SPKI 段再取 SHA-256（`SecKeyCopyExternalRepresentation` 对 RSA 回 PKCS#1、对 EC 回 X9.63，都不是 SPKI，取它算 pin 会与其他腿永久失配）；危险开关 `allow_insecure_certificate` 跳过的是**结论**不是**动作**（仍评估一次，因为 `SecTrustGetCertificate*` 要求先评估，否则「设了开关反而读不到对端证书」）。该腿本机只有编译级证据（无 Apple SDK；clang-format + 对手写声明头的语法检查通过），运行裁决方是 `macos (clang, unified)` 作业的 unified 构建阶段（SecureTransport 系统栈与 Homebrew OpenSSL provider 共存，两套件随全量 ctest 运行）。见提案 §16 第 21 项。
- 测试设施：`tests/framework/tls_peer.h` 用宿主现成的 `openssl` 命令行拉起真实 TLS 服务端（`s_server`，只绑 `127.0.0.1`，`-rev` 回显形态）并按用例现签自签资产（缺省 SAN=`DNS:localhost` 且 CN 同名；名字形态参数另可造「只有 CN、没有 SAN 扩展」与「SAN 扩展存在但只有一条 IP、没有 dNSName」两张，缺省形态令既有全部用例零改动），私钥存活期不长于用例、随 `isolation::end_case()` 删除；命令行缺失时走 `AURORA_TEST_SKIP` 报成环境缺项而不是逻辑失败。参数一律 argv 直送不经 shell（MSYS 会把 `/CN=localhost` 当路径改写）。与 `scripted_peer.h` 的分工：那一份接管**明文**对端字节，这一份接管 TLS 层对端（加密、证书、记录），「取消落在未完成的握手」这类用例仍用 `scripts::silent()`。
- 回归：`utest_net_tls_backend` **20 例**（注册拒空 id 与空工厂 / 重复 id 不覆盖原实现 / 注销报命中与落空 / 注销内置 id 后表面不再列它 / 缺省链按优先级再按注册次序 / 显式置链原样取用不再排序 / 置链只校验形态 / 不可用候选被跳过而下一枚接手 / 链内未知 id 跳过 / `net-tls-engine-unavailable` 同样继续下一枚 / 配置错误终止整条链 / 指名后端绝不回落 / 指名的未知 id 不查链 / 空链在任何工厂跑之前判定 / 指名覆盖空链 / 全链不可用报最后一枚跳过原因 / 能力位随注册表空与非空翻转 / 工厂逐字收到握手入参 / 表面每枚 id 都可指名且可构造 / 表面与缺省链在配置前同源）。本套件只测注册表与解析、不触网，且注册表是进程级状态——用例内以库内的快照 / 还原钩子（`detail::snapshot_tls_backend_registry()` 与 `restore_tls_backend_registry()`，同一枚互斥量守护）收口，`--shuffle 7 --repeat 3` 与真实握手套件同进程复跑均一例不红。`utest_net_tls` **28 例**（原 26 例 = 23 例 + 指名的未知后端恰一次结局且不回落 + 通道回报实际生效的后端 + **逐枚在案后端各完成一次真握手**；本批再补「SAN 无 dNSName 恒拒 + 同名 SAN 对照组」与「四类证书 × 每套注册后端逐格对账」两例，后者的逐格结论写进用例输出、CN-only 一格只记录不强制同色）。各腿口径：**Windows（MinGW，Schannel 系统栈）22 通过 + 4 跳过**、**WSL 共存腿（`-DAURORA_ENABLE_NET_TLS_MBEDTLS=ON -DAURORA_NET_TLS_PROVIDERS=shared:/usr`，内置 mbedTLS 与 OpenSSL provider 同时在案）25 通过 + 1 跳过**（本批实测，注册表表面为 `openssl, mbedtls`）——跳过的第一枚是 `absent_backend_reports_engine_unavailable`（有后端的构建里按环境缺失跳过，各腿同因），Windows 腿另三枚是**全部 PEM 判据**（系统证书腿不能从内存 PEM 造身份，起手落 `net-platform-unavailable`，用例把它报成缺项而不是伪造一次成功——这正是「显式拒绝而不是回落成不带证书的连接」的可执行形态）。此前单枚 provider 装配下的两腿口径（WSL OpenSSL 22 + 1、WSL mbedTLS 21 + 2）在共存形态下合并：mbedTLS 那条 PKCS#12 缺口不再出现，因为候选链先取 OpenSSL 那一枚接手，同一判据在共存腿上仍逐枚走一遍 mbedTLS 的真握手（`every_registered_backend_completes_a_real_handshake` 逐 id 指名各成功一次）——「共存 + 回落只发生在握手前」把单腿能力缺口变成整链能力，这就是它的可执行形态。另有一枚**无 OpenSSL provider、内置 mbedTLS 未开、系统栈也关**的 Linux 构建（configure 成功，日志里除 `TLS backend: system stack disabled (AURORA_ENABLE_NET_TLS_SYSTEM=OFF)` 外没有任何 `TLS backend:` 行）：同套件 `utest_net_tls` **5 通过 + 21 跳过**、`utest_net_tls_backend` **18 通过 + 2 跳过**（后一枚跳过的两例逐字报 `this build carries no builtin tls backend, the case inspects the builtin surface only`——它们只看内置集合，无内置腿时无从判定），且 `absent_backend_reports_engine_unavailable` 在该腿转为实跑通过——「未给 provider 时 configure 成功但能力位为假、TLS 构造报 `net-tls-engine-unavailable`」的可执行形态。同批 `utest_net_test_double` **14 例全通过**（含随本切片补进目录的第七类故障），离线套件在各腿**失败数为 0**。「系统栈引擎与 provider 引擎各跑通一次」就此闭合，且共存腿上两枚 provider 引擎各跑通一次（provider 两枚都跑过；离线组里的过期证书判据由 `tests/framework/tls_peer.h` 的 `Lifetime::Expired` 现签一张有效期整体落在过去的自签证书来造，宿主 `openssl` 无回填日期的旋钮时该例报成环境缺项而不是伪造一次拒绝；macOS 系统栈腿只有编译级证据，见提案 §16 第 21 项）。真机探针 `aurora_verify_tls_live` 在各腿同口径 PASS，且**同一张真实证书的两类摘要逐字相同**（`CN=example.com` 的叶子与签发者）：SPKI 摘要各腿都是 `toyMGpiThuoVaTygu6QeCcnum2PKJknnGOsHalH7BzU=`（pin 计算跨腿可移植的唯一证据），可分辨名文本各腿都是 `C=US, O=SSL Corporation, CN=Cloudflare TLS Issuing ECC CA 3`。后者是本轮由实测纠正的形态：OpenSSL 腿原先用 `XN_FLAG_RFC2253`，而它按 RFC 2253 **逆序**展开且分隔不带空格，与 Schannel（CryptoAPI）/ mbedTLS（`mbedtls_x509_dn_gets`）两腿的 DER 正序形态不一致——`TC-NET-006` 的跨腿逐值判据据此不成立，故该腿改为自己按 DER 条目次序渲染（短名 + `, ` 连接），macOS 腿的实现本来就按 DER 走一遍故同形（其一致性属代码形态层面，运行判据由 `macos (clang, unified)` 作业的 unified 构建阶段（SecureTransport 系统栈与 Homebrew OpenSSL provider 共存，两套件随全量 ctest 运行）补）。本批为可插拔装配新增的三处探针判据同口径实测：`backends on this leg:` 行在 WSL 共存腿打印 `openssl, mbedtls`（内置 mbedTLS 与 OpenSSL provider 同时在案的唯一直接证据），`--backend mbedtls` 与 `--backend openssl` 各以指名那一枚完成一次真握手、`backend :` 注记与指定值逐字相同（Windows 腿 `--backend schannel` 同形），不带 `--backend` 时判据换成「回报的 id 确在注册表表面」、缺省链取走排在前的 `openssl`；指名一枚本腿未编入的 id 时明确落 `net-tls-engine-unavailable` 并在 detail 里点出在案的那几枚（`tls backend 'no-such' is not registered (in the registry: openssl, mbedtls)`），**一次都不尝试别的后端**。

---

#### 8.8.19 HTTP 发起侧值类型：`Method` / `Request` / `Response`（HTTP 切片·值层）

新增公共头 `include/aurora/net/http.h`（命名空间 `aurora::net::http`）与实现 `src/aurora/net/http.cpp`（实现离头）。本小节只落 §6 草图的**值层**——一次 HTTP 交换的输入（方法、目标、字段、消息体、发起侧选项）与输出（状态行、字段、已物化消息体）——它是发起侧 `Client` 组装的对象，也是把字节层 `net/detail/http_wire.h` 接给调用方的最后一层纯逻辑。零 socket、零 DNS、零平台头，故三平台逐值一致、wasm 腿同样可跑。

四条落码口径：

- **字符串只能经显式解析进入**：`Request` 的六枚同名工厂（`get` / `head` / `post` / `put` / `patch` / `delete_`）在构造时即 `Url::parse` 目标文本；工厂返回 `Request` 而非 `Result`，解析失败被暂存进对象、到 `render_head()` 才以 `net-url-invalid` 原样交出。这一条把 §12「手拼 URL 是 AI 生成代码的头号错误源」的判据落到最早可确定的位置。`delete_` 的尾下划线是 `delete` 为关键字下的既定拼写（clang-tidy 明示不可自动修复，逐名豁免）。
- **方法令牌与线上文本一一对应且大小写敏感**：`method_text()` 给出 `RFC 9110 §9` 的大写规范拼写，`method_from_text()` 是其逆、只认这六枚（往返一致），小写与自定义方法（`PROPFIND` 一类）一律 `http-request-invalid`——自定义方法本批次不提供，静默接受会让 `Content-Length` 的取舍失据。换算表是文件内唯一真值源（`AURORA_HTTP_METHOD_TABLE`）。
- **`Content-Length` 只在有体且未自声明时补齐**：`render_head()` 复制字段表，体非空且既无 `Content-Length` 又无 `Transfer-Encoding` 时按体长度补一枚，其余（含 `Content-Length: 42` 显式声明）不改写；`Host` 的补齐仍由字节层按目标 URL 执行（含非缺省端口）。`HEAD` 请求丢弃消息体（`body()` 对 `Head` 无效），应答无体的判定经 `is_head()` 交给 `wire::framing_of`。
- **链式字段的两种语义**：`header()` 追加保序、同名可多条（对齐 `Headers` 不折叠口径），`set_header()` 清同名后追加到末尾；`timeout()` / `max_redirects()` 是发起侧选项，前者缺省 `nullopt`、后者缺省 `10`。`Response` 交出已物化（解压完毕）的消息体：`status` / `reason` / 大小写不敏感 `header()` / `body()`（未解码原始字节）/ `text()`（按 `Content-Type` 的 `charset` 现场解码为 UTF-8，返回 `Result<std::string>`）。透明解压（`Content-Encoding`）属物化之前的阶段、由发起侧管线执行，值层不碰；charset 解码属 `text()` 本身——首批 UTF-8（剥前导 BOM）与 Latin-1，缺 `Content-Type` 或缺 `charset` 按 UTF-8 缺省（RFC 9231），其余 charset 报 `http-charset-unsupported`，非法 UTF-8 序列原样直传、绝不静默替换。解码落在 `text()` 而非物化阶段，是「解码失败可被调用方显式看到」与「原始字节恒可取」两条同时成立的最小形态。

工具链面：伞头 `aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt` 收录 `net/http.h`；`Method` 登记 `tools/include/known_enums.h` 并在 `itest_known_enums` 加编译期锚点、刷新 `aurora_api.json` 的 `enums` 段；**初件无新增错误码**（复用切片首件已落的 `http-request-invalid` 与既有 `net-url-invalid`），§12 charset 解码补齐时**新增 `http-charset-unsupported`**（`text()` 启用；其定义随之下沉 `http.cpp` 并 include 库内 `core/utf8.h`，公共面无新头 / 新枚举），`http-content-encoding-unsupported` 已随 §8.8.20 的透明解压接入启用。配套 `utest_net_http`（6 例：方法换算往返、目标解析失败延后到 `render_head`、`Host` / `Content-Length` 补齐、`HEAD` 弃体与链式字段 / 选项、应答取值口径、`text()` 按 charset 解码的六型分岔）。

**本切片其余部分已全部落地（无预留项）**：交换钩子（`Client::use()` 与 `net/http_hook.h` 的四枚类型）已随 §8.8.40 落地。`open_sse` 已随 §8.8.33 落地（事件流订阅面与自带三型行终止的解析器）。`Session` 的 Cookie Jar 与连接池已随 §8.8.31 落地（`Client::pool()` 挂池、`Session` 身份层，见该节）。§12 的其余语义补齐件已各自收口：进度节流与分段超时随 `Client::send` 落地（见 §8.8.20）；流式接收随 `Client::open_stream` 落地（见 §8.8.21）；失败分型随 `HttpErrorClass` 落地（见 §8.8.22）；重试策略随 `RetryPolicy` 落地（见 §8.8.23）；条件请求与 `RFC 9111` 最小集缓存校验随 `Client::cache()` 落地（见 §8.8.24）；发起侧的代理接入随 `Client::proxy()` 落地（见 §8.8.25）；§12 / §13 的声明式安全策略随 `NetPolicy` 落地（见 §8.8.26，同批把「`Url::is_secure()` 供 `NetPolicy` 拒明文」那条预留口径兑现）；链路标识随 `Client::request_id()` 落地（见 §8.8.27）；上传便捷面（`BodySource` 流式请求体、`MultipartWriter`、字节范围、`Expect: 100-continue`）随 §8.8.28 落地；认证便捷件（`Bearer` / `Basic` 与 `Authenticator`，含 401 / 407 的凭据重放）随 §8.8.29 落地；WebSocket 客户端（`Client::connect_websocket`、库内分帧与握手、会话句柄与心跳关闭）随 §8.8.34 落地，其声明式接线 `deliver_ws` 随 §8.8.35 落地，共用的进程级熵源随 §8.8.27 的公共面升级落地。可观测性已随 §8.8.36—§8.8.39 收口（事件总线与进程级活动存储、请求时间线与活动条目、凭据分级脱敏与进程级 `ExportPolicy`、Inspector 路由注册表化与 `network` 端点 + MCP 工具）。交换钩子随 §8.8.40 收口，§12 与 §17 至此无剩余项。链路态监听（`net/connectivity.h`，见 §8.8.41）是本句收口之后新增的能力，不改该句对 §12 / §17 既有范围的判定。charset 解码已随 `Response::text()` 落地并启用 `http-charset-unsupported`；内容编码已升级为 core 级通用能力 `aurora::compression` 落地，见 [`01-core.md`](01-core.md) §12，并由 HTTP 物化管线接入、`http-content-encoding-unsupported` 随之启用，见 §8.8.20。契约引用提案  §6 / §10 / §12 / §17。

#### 8.8.20 HTTP 发起侧客户端：`Client::send`（§6 / §12 发起侧·核心闭环）

新增公共头 `include/aurora/net/http_client.h`（命名空间 `aurora::net::http`）与实现 `src/aurora/net/http_client.cpp`，回调→协程桥接落库内 `src/aurora/net/detail/http_await.h`（不占公共 API、不进伞头）。`Client` 把一份 `Request` 送出去、拿回物化的 `Response`：`http://` 直连 `StreamTransport`、`https://` 先在流上 `TlsTransport::handshake()` 再套读写（L3 对底下是否加密无感），写出 `render_head()` + 体、逐段喂 §8.8.19 的接收侧 `wire::ResponseAssembler` 按分帧物化，物化完毕再按 `Content-Encoding` 透明解压，按 `Location` 跟随重定向，三档超时（`Timeouts{connect, read_idle, total}`）任一到点落 `http-timeout`。落码口径：

- **协程出口 `CoroTask<Result<Response>>`、参数按值**：L1 传输刻意只给回调出口（把 `Task` 写进 L1 公共头会让下层反向依赖 L4，见 `net/transport.h`），协程形态归上层给出——本发起侧即那「上层」。§6 草图写 `send(const Request &) -> Task<Result<Response>>`，落地改两处并记此：返回 `CoroTask`（仓内既有协程任务型；线程池的 `Task<T>` 只能由 `async(fn)` 在池上 resolve，无法被事件驱动回调填充），参数改**按值**（协程引用参数不安全——帧不延长引用生命期，`cppcoreguidelines-avoid-reference-coroutine-parameters`）。成败一律以 `Result` 表达，绝不抛异常穿越协程帧（§18-4）。
- **桥接在库内、续体恒回主线程**：`net/detail/http_await.h` 的 `CallbackAwaiter` 把 connect / handshake / read / write 的完成回调经 `post_to_main` 恢复续体，与 `state::co_async` 同一条回投通道，故调用方在 `co_await` 之后可安全触碰响应式状态。awaiter 不外露。**完成决议跨线程串行**：`post_after` 的到期任务在引擎线程执行，故完成回调可能在引擎线程写结果、读「发起器已返回」的闸；结果落地与闸发布收在一枚共享决议态、由一把互斥量串行化，「写结果 + 读闸」与「写闸 + 读结果」各自成临界区，两次裁决成全序、恰好一次恢复，不出现双重 resume。这与 §8.8 编排纪律「每连接一枚互斥量、回调一律在锁外触发」同形；`post_to_main` 恒在锁外调用，同步完成仍就地前进、不得投递。决议态以共享所有权承载而非把互斥量直接作成员，是为保住等待体的默认移动。
- **连接生命周期由池口径裁决**：每（重定向）跳新建连接、应答物化后关闭是 `PoolOptions{}` 缺省关时的口径；连接池与 keep-alive 复用已随 §8.8.31 落地（`Client::pool()` 挂池、复用资格五判据、排队计入 `connect` 档），`Session` 的 Cookie Jar 同批落地（见该节），本件绝不为「复用」预先牺牲正确性。重定向按 `Location` 相对当前目标解析：`303` 把非 `HEAD` 改判 `GET`、`301` / `302` 对 `POST` 转 `GET`、`307` / `308` 严格保留方法与体，次数超 `Request::max_redirects()` 落 `http-redirect-limit`；`UntilClose` 形态经对端 FIN 判全，其余形态提前收摊落 `http-protocol-error`。
- **三档超时各自独立**：`connect` 覆盖建连（含 TLS 握手）、`read_idle` 是相邻两次读交付之间的滑动空闲上限、`total` 覆盖整请求全程；步骤 2 的单一 `Request::timeout()` 现等价 `total` 档（向后兼容保留）。各以一枚 `StageTimer`（引擎 `post_after` + 共享 `Cancellation`）实现，阶段结束即停表——`post_after` 不可撤销，故把共享 `live` 标志置假令尚未到期的闭包 no-op、不误伤后续；任一档先触发即记档号并取消令牌，收尾统一改道 `http-timeout` 并在 `detail` 标明是哪一档。新增公共类型 `Timeouts`（三枚 `optional<std::chrono::milliseconds>`）落 `net/http.h`，经 `Request::timeouts()` 存取。

- **内容编码在物化之后、值层之前**：应答体按分帧物化完毕，才依 `Content-Encoding` 逐级还原，因此 `Response::body()` 恒交未解码的（已解压）原始字节、`text()` 只管 charset。宣告与支持集同源——`AURORA_HTTP_ACCEPT_ENCODING` 就是解码器认得的那两枚（`gzip, deflate`），core 注册表的 gzip / zlib / deflate 三槽均已注册且调用方未自设 `Accept-Encoding` 时由 `send` 注入，已设则不覆盖；三槽未全部注册（内置解码器随库恒编入，应用可自注册补位或替换）时既不宣告、应答又带编码即落 `http-content-encoding-unsupported`，绝不把压缩字节当明文交出。编码链**书写次序是应用次序、解压走反序**（`RFC 9110 §8.4`：`gzip, deflate` 表示载荷先经 gzip 再经 deflate 加工，还原从右往左逐层剥），链上出现支持集之外的名字即整链拒绝并报出该名字；`deflate` 名义是 zlib（RFC 1950）但存在历史服务器发裸流（RFC 1951）的歧义，先试 `Zlib`、仅在其报「字节损坏」时回落 `Deflate`，两试皆坏才把 zlib 那条判定原样上报——这一消歧属 HTTP 层编排，不进 core 通用 API。`Content-Encoding` 落在无体应答（`framing == None`，含 `HEAD` / 1xx / 204 / 304）上不参与校验，那字段描述的是不存在的载荷。core 侧三枚 `compression-*` 在 HTTP 出口**全部有映射**：`compression-unavailable` → `http-content-encoding-unsupported`、`compression-output-too-large` → `http-body-too-large`（`detail` 写明越的是 `max_decompressed_bytes` 而非 `max_body_bytes`，两道闸各管一段：前者管解压产物、后者管线上传来字节）、`compression-data-corrupt` 及其余一律 → 新增 `http-body-corrupt`。解压产物另有独立上限 `Client::max_decompressed_bytes()`：在物化路径未设则跟随 `max_body_bytes`——这是该路径上解压炸弹的唯一显式闸；流式路径不跟随该旋钮，见 §8.8.21。文法解析、链序、逐层解码与错误映射全落库内 `src/aurora/net/detail/http_encoding.{h,cpp}`（不占公共 API、不进伞头），故零 socket 即可逐值断言。

- **两腿逐值回归实测到一处悬空视图（已修）**：同一份 `scan_transfer_encoding`（`net/detail/http_wire.cpp`）在 Win32（MinGW）腿把 `Transfer-Encoding: chunked` 判成 chunked、在 WSL（GCC 15 / POSIX）腿判成「本构建不解的传输编码」，四条走 chunked 的用例随之整片转红。根因不在逻辑而在**生命周期**：那里迭代的是 `std::vector<std::string>`，`raw.substr()` 产出的是临时 `std::string`，而 `trim_ows` 返回 `string_view`——视图指向已析构的临时量。短值走 SSO、字节就躺在临时对象的栈槽里，是否仍可读到原文取决于优化级别与栈复用次序，一腿侥幸、一腿翻车，正是「推断代替实测」会漏掉的那类跨腿差异。现切段一律从 `std::string_view{text}` 上做，`text` 指向的字节活在入参容器里、有效期覆盖整个循环。判据不新造用例：原有的 chunked 分帧用例就是这条缺陷的回归口径。

- **进度节流：合流闸在库内，发射机会由宿主提供**：挂了 `Request::on_progress()` 才观测，未挂时整枚闸零作为（不写入、不推进闸号、不发一次），无需求的调用方零行为改动。字节到达只更新「最新值」槽（上传 / 下载各一枚，同一机会内互不覆盖），发射发生在每一次可发射机会上且**每方向至多一笔**——缺省以「一次 `flush` = 一回合」为闸，装了 `Client::progress_frame_source()`（返回帧号的 `std::function`）时改以帧号为闸，严格「每帧至多一次」；闸分双相而不硬绑帧循环，是因为 L3 不得反向依赖 widget/app 的帧计数器，而频次判据又必须能在无 GUI 的测试里写成可证伪的断言。两相共有同一个例外：**每方向末值恒发一次**且不看闸号，`finished` 只宣告「这一趟收摊」，成败仍由 `Result<Response>` 表达。上传侧要节拍就得把请求体分块写出（64 KiB 一块），故同批定死两条：L1 的写契约是「全部字节进入内核或明确失败才算完成」，计数按块长推进而不回读交付数；分块只改库内完成次数，**线上字节序列与一次写完逐字节相同**，判据落在对端收到的请求全文上。下载侧计的是**分帧解出的线上字节**而非透明解压后的字节（物化路径的还原发生在收完之后，中途给不出还原量），总量只有 `Content-Length` 形态给得出，`chunked` / `UntilClose` 一律 `total_known = false` 而不是拿已到达数冒充。闸的槽位与闸号判定落库内 `src/aurora/net/detail/http_progress.{h,cpp}`，零 socket、零时钟、零线程，故发射频次可逐名对齐回合数。裁决见提案 §16 第 25 项。

工具链面：伞头与 `tools/check/umbrella_manifest.txt` 收录 `net/http_client.h`，`aurora_api.json` 随生成器刷新；`ProgressPhase` 登记 `tools/include/known_enums.h` 并在 `itest_known_enums` 加编译期锚点（`enums` 段 +1），进度闸本体落库内不进伞头；本切片**新增两枚错误码**（`http-content-encoding-unsupported`、`http-body-corrupt`，均 `retryable = false`），其余复用 `http-timeout` / `http-redirect-limit` / `http-body-too-large` / `http-protocol-error` 与既有 `net-*` / `net-url-invalid`。配套 `utest_net_http_client`（22 例：Content-Length 与 Chunked 两形态物化、跨对端 `302` 跟随、超限落 `http-redirect-limit`、`FakeEngine` 脚本化时钟分验 `total` / `read_idle` / `connect` 三档 `http-timeout`、gzip 体透明解压、`deflate` 裸流回落、多段链反序还原、`max_decompressed_bytes` 越限、缺省注入与不覆盖调用方 `Accept-Encoding`、`br` 落不支持、声明编码却解不开落 `http-body-corrupt`、`HEAD` 无体应答跳过编码校验、200 KB PUT 的上传按 64 KiB 节拍多笔推进且末值恰一次、注入恒定帧号后每方向收敛到「首发 + 末值」两笔、未挂回调与挂了回调两条对端收到的请求全文逐字节相同、无请求体不发上传、chunked 下载把总量如实报成未知；另 `build_advertises_and_decodes_the_supported_codings` 与 `send_refuses_a_body_that_fails_its_declared_coding` 两例（后者断言流损坏，同一份「绝不回吐压缩字节」的拒绝姿态），全用例走 `ScriptedPeer` 只绑 `127.0.0.1`、零出站，宿主驱动 pump 推进协程；编码层另配套 `utest_net_http_encoding`（15 例，纯内存零网络：宣告集与支持集同源、链文法的大小写 / OWS / `identity` / 空成员 / `;q=`、应用次序保序、不支持编码点名、无环节直传、gzip 单层、`deflate` 两试、反序多段、空载荷非损坏、上限口径点名新旋钮、core 三码到 `http-*` 的逐条映射）；进度闸本体另配套 `utest_net_http_progress`（9 例，纯内存零 socket 零时钟零线程：只写入不发射、同一回合每方向至多一笔且必为最新值、干净槽不被下一次机会重复发射、帧号源在场时以帧号为闸且同帧多次机会只发首发、回合闸每 `flush` 推进一号、`finish` 无视闸号发末值、机会从未到来也要结末值、两方向槽位互不覆盖、空回调时闸零作为连闸号都不推进）。构建同口径回归（本机 Win32 / MinGW 与 WSL / GCC 15 各一腿）：`utest_net_http_encoding` 15 例 + `utest_net_http_client` 22 例 + `utest_net_http_wire` 12 例 + `utest_net_http_progress` 9 例 + `utest_net_http` 7 例 + `itest_known_enums` 4 例逐腿全绿。**待建（随后续切片）**：无——`open_sse` 已随 §8.8.33 落地；`Session` 与连接池已随 §8.8.31 落地。契约引用提案  §6 / §12 / §17。

#### 8.8.21 HTTP 发起侧流式接收：`Client::open_stream` 与 `DataSink`（§6 / §12 发起侧·流式形态）

新增公共头 `include/aurora/net/http_stream.h`（`SinkFlow` / `DataSink` / `StreamOutcome`，命名空间 `aurora::net::http`）与 `Client::open_stream(Request, DataSink &) -> CoroTask<Result<StreamOutcome>>`；同一批把 §8.8.20 那条「流式路径仍待建」的口径落地：库内 `src/aurora/net/detail/http_encoding.{h,cpp}` 新增 `StreamingDecoder`，把 core 的 `aurora::Decompressor` 按 `Content-Encoding` 链**反序逐环串联**，末环经 `StreamingEmit` 直交宿主。与物化路径共用的协议语义不再重述（宣告同源、链反序、`Location` 跟随、三档超时、进度合流同判据），此节只记四条只有逐段交付才成立的口径与两条实现裁决：

- **完成事实是 `StreamOutcome` 而非 `Response`**：`response` 携最终一跳的头部块且 `body()` 恒空，另交两枚**不同口径**的计数——`wire_bytes` 是分帧解出后线上真到达的字节（跨全部重定向跳、透明解压前），`delivered_bytes` 是实际交给 `on_data` 的明文（只算终跳、解压后）。两枚并存而不是合成一枚，是因为进度回调只能报线上口径（还原发生在逐段之后，中途给不出「总共多少明文」），而调用方判断「收了多少」要的是交付口径；`stream_abandons_the_body_of_a_redirect_hop` 把两枚分别钉成 `4` 与 `1`，正是为了证明它们不是同一个数换了名字。
- **接收侧是抽象基类而不是三枚 `std::function`**：`on_head` / `on_data` / `on_end` 共享的是同一个宿主对象的状态（打开的文件句柄、已累计的偏移、要不要中途收摊），拆成三个回调就得让调用方自己把那份状态缝三次；生命周期同样由对象表达——协程帧按引用持有 Sink（`cppcoreguidelines-avoid-reference-coroutine-parameters` 就地豁免，理由写明「由调用方持有、帧只借用」），故契约要求 Sink 存活到 `is_done()` 之后。调用次序恒为 `on_head`（一次）→ `on_data`（零或多次、恒非空段）→ `on_end`（恰一次），**失败结局不调 `on_end`**：那时字节流断在半途，收尾该由调用方按 `Result` 分流，而不是库替它假装「收完了」。段的切分由分帧边界、读缓冲与解码器内部窗口共同决定，不是一段的应用语义单元，故头文件明确要求宿主自行缓冲行 / 记录边界——本库不猜载荷的分隔形态。
- **线上字节不设限，解压产物照 `max_decompressed_bytes()` 限**：`max_body_bytes()` 是物化路径的内存闸，流式路径不物化、没有内存可闸；更要紧的是它**不再被当作解压上限的缺省**——`send` 那边「未显式收紧即跟随 `max_body_bytes`」的最小口径搬到流式路径，会让「流式下载一个大压缩包」必须去调大一枚与内存无关的旋钮，等于把不设限 promise 又收回去。故 `open_stream` 只取 `max_decompressed_bytes()`，未设即逐层不限（公共头按路径分别申报此口径，调用方不得据 setter 的通用措辞推断流式路径有解压闸；处理不可信对端或压缩应答时须显式设限）；越限仍落 `http-body-too-large` 且 `detail` 点名这一枚旋钮（`stream_ignores_the_materialized_body_ceiling` 与 `stream_enforces_the_decompressed_ceiling` 一侧证「物化闸无效」、一侧证「解压闸有效」）。
- **`deflate` 的两型按包装头判定，不按「先试再回落」**：物化路径手里有全部字节，解不开可以换一种格式重播；流式路径的字节一旦交给宿主就收不回来，重播等于让宿主重写已写下那段。故 `Deflate` 环节只看**本环节最前两枚输入字节**是否构成合法 zlib 头（`RFC 1950 §2.2` 的三条硬约束：CM 低四位为 8、CINFO ≤ 7、`(CMF<<8|FLG) % 31 == 0`），据此把格式锁死到整条流；不足两枚时按住该段不交，判定完成再把前缀补喂进解码器。代价是一条「头恰好通过 zlib 校验、体却按裸流编」的病态载荷会被判损坏而不是被回落救回——两型的首两字节由编码器写出，现实中不会同时满足另一型的校验，而被省下的正是「把整条流留在内存里再试一次」这笔开销。
- **重定向跳的消息体不读**：头部一判定为重定向即弃该跳载荷、发起下一跳（一条连接一个跳，收摊由连接对象的作用域完成）。`send` 逐跳物化，本入口不为注定被丢弃的体继续读字节；宿主因而**只见最终一跳**的头部与体（`on_head` 恰一次，中间跳不进 `on_head`）。上限判据同 `send`：超 `max_redirects()` 落 `http-redirect-limit` 且失败结局不宣告收摊。
- **宿主回 `Stop` 是正常结局**：`open_stream` 交**成功**的 `Result<StreamOutcome>` 并把事实写进 `stopped_by_sink`，剩余字节不再读取也不再交付，绝不落成取消类错误码——「够了 / 用户取消了 / 校验和不符」是调用方的判定，不是本库做不到。停读之后有两条连带纪律：链内**不得再调 `finish()`**（那是在宣告一条被自己掐断的流「应当完整」，只会凭空造出一枚损坏错误），以及链的 abort 态里 `Stop` 优先于错误（同一轮 `push` 里先交出的段先被宿主拒掉，故 Stop 在字节次序上总是更早的那个事实）。`on_end` 在停读路径上仍恰一次，它是「把缓冲刷下去、把句柄关掉」的时机。
- **本腿无流式能力时直接失败，不悄悄退化成物化**：`Engine::capabilities().streaming` 为假（wasm 无 `ReadableStream`）即落 `net-platform-unavailable`，且一个回调都不发。退化成交换一份 `Response` 会把调用方的内存预算和它的预期一起毁掉——它与 §8.8.4 那条「不提供假降级」是同一条纪律。

实现裁决：两条交付路（`send` / `open_stream`）共用同一套编排骨架（建连、类型擦除读写口、`StageTimer` 三档、`render_head` + 写出、`ResponseAssembler` 逐段装配、超时改道、进度收尾），代码结构相似而**刻意不做抽象**——协程体里的 `co_await` 无法从普通函数里发出，把「建连 + 写出」抽成辅助协程要么按值搬动那些类型擦除闭包、要么让每一跳多背一帧，两种都比这几十行的重复更容易出错；四条真差异全部落在各自看得见的地方，读一条即能对照另一条。逐段交付用一块每轮清空的 scratch 缓冲（`drain_body` 只追加不清空，故清空归调用方），峰值内存等于一次读的长度而非载荷总长。

工具链面：伞头与 `tools/check/umbrella_manifest.txt` 收录 `net/http_stream.h`；`SinkFlow` 登记 `tools/include/known_enums.h` 并在 `itest_known_enums` 加编译期锚点（`enums` 段 +1，`aurora_api.json` 的 `enums` 随生成器新增 `SinkFlow{Continue, Stop}`）；`DataSink` / `StreamOutcome` 与 `Client` 同为类与结构体，不进 `enums` 段；本切片**不新增错误码**，复用 `http-body-too-large` / `http-body-corrupt` / `http-content-encoding-unsupported` / `http-timeout` / `http-redirect-limit` / `http-protocol-error` / `general-invalid-argument` 与 `net-platform-unavailable`。配套 `utest_net_http_stream`（15 例，走 `ScriptedPeer` 只绑 `127.0.0.1`、零出站：40 KB 体按 16 KiB 读块逐段交付且段数大于 1、chunked 交付、`HEAD` 无体应答零段并跳过编码校验、体第二段收摊后段数停在 2 而 `on_end` 仍一次、头部即收摊时零段交付、跨对端 `302` 弃中间跳的体并把两枚计数钉成 4 与 1、超上限落 `http-redirect-limit` 且不宣告收摊、`max_body_bytes` 对入口零约束、`br` 在建链处拒且一段不交、`read_idle` 到点改道 `http-timeout`、下载进度以线上字节计且末值恰一次、`streaming` 位为假落 `net-platform-unavailable`；另 gzip 双计数、`deflate` 两型各锁一次、解压越限三条）。流式链本体另在 `utest_net_http_encoding` 补 10 例（三条：空链直通、缺产出出口落 `general-invalid-argument`、宿主 `Stop` 后链停住且不再打扰宿主；另七条：一枚字节一枚字节喂完 gzip、`deflate` 按头锁定两型、判定前按住首字节且锁定后补交、多段链反序、上限点名 `max_decompressed_bytes`、损坏与截断分别显形于 `push` / `finish`、停读发生在链中段时后续段不交）。判据非空转已变异自证：把出口构造里的 `wire_bytes` / `stopped_by_sink` 换成 `delivered_bytes` / `false` 后，`utest_net_http_stream` 四条同时转红（两条停读、跨跳计数、gzip 双计数），还原后即恢复全绿。构建同口径回归见 §8.8.20 末段口径（本机 Win32 / MinGW 与 WSL / POSIX）。裁决与形态来源见提案 §16 第 26 项。

#### 8.8.22 HTTP 失败分型：`HttpErrorClass` 与两枚归因函数（§12 错误分型切片）

新增公共面全部落在 §8.8.19 的值层头 `include/aurora/net/http.h`（映射表在 `src/aurora/net/http.cpp`）：`enum class HttpErrorClass : std::uint8_t`（九档，`Invalid = 0`）、`error_class_of(ErrorCode) -> HttpErrorClass`、`error_class_of_status(std::uint16_t) -> HttpErrorClass`、`error_class_text(HttpErrorClass) -> std::string_view`。它回答的是「这次失败该往哪儿排查」，与「能不能重试」分属两枚事实。

- **档位与 `retryable` 正交，不新造重试口径**：重试与否仍逐码读 `Error::retryable`（与 `codespec/errors.toml` 同源，`aurora::retryable(ErrorCode)` 亦已存在）。同一档里两种取值并存是刻意的——`Unreachable` 档内 `net-connect-failed` 可重试、`net-send-failed` 不可重试；把动作折进档位就得为每枚码另立一档，档数会被重试口径牵着走，而这条的存在理由恰是让界面能问「这是网络的事还是我的代码的事」。业务域已是一等元数据：界面问那一句时直接读 `Error::domain`（`ErrorDomain::Net` / `Http` / `Ws` 精确聚合，不再需要靠归因档反推），`HttpErrorClass` 因此不再兼做域归类。之所以仍要它而不是改用生成表的 `ErrorKind`：性质轴答「什么坏了」（12 档，本族 47 枚铺开在 `io` / `invalid` / `denied` / `timeout` / `corrupt` 等多档上），却不答「失败落在网络栈的哪一跳」——同一枚 `corrupt` 既可能是对端把 HTTP 报文写坏，也可能是代理握手不成帧；同一枚 `denied` 既可能是代理拒了凭据，也可能是 TLS 链拒了证书，而排查方向恰由这一跳决定。两轴各司其职：`domain` 管归属，`error_class` 管跳位。
- **九档而非八档**：§6 草图的八档装不下本族里 19 枚「动作在代码或配置里而不在网络上」的码（`net-url-invalid` / `http-request-invalid` / `net-endpoint-invalid` / `net-platform-unavailable` / `net-tls-engine-unavailable` / `net-option-failed` / `net-option-conflict` / `net-timeout-option-failed` / `net-proxy-config-invalid` / `net-proxy-unsupported` / `net-framer-config-invalid` / `net-buffer-limit` / `net-framer-overflow` / `net-policy-violated` / `http-body-too-large` / `http-charset-unsupported` / `http-content-encoding-unsupported` / `http-body-not-replayable` / `ws-send-queue-full`），故补第 9 枚 `Invalid` 作兜底并取零值，使默认构造与「未归类」同一口径。归类的判据是**失败发生的跳**：`Dns` → `Unreachable` → `Proxy` → `Tls` → `Timeout` → `Protocol` → `Cancelled` 先具体后兜底，同一枚码恒只进一档。
- **两处边界归类值得点名**：`net-proxy-config-unreadable` 归 `Proxy` 而同族的 `net-proxy-config-invalid` 归 `Invalid`——「读不到系统代理」的动作在环境，「代理配置写错了」的动作在调用点，压成一档会让排查方向反掉；`http-redirect-limit` 归 `Protocol`（对端把重定向写成了环）而 `http-body-too-large` 归 `Invalid`（越的是本库上限旋钮）。
- **`ws-*` 四枚按同一条「失败发生的跳」折算进来**（随 §8.8.34 的 WebSocket 切片同批复核本表，本节 43 枚的计数与那份逐码清单当时都只覆盖 HTTP 两族，本批四枚到位后是 **43 → 47 枚**（`Protocol` 档 +2、`Unreachable` 档 +1、`Invalid` 档 +1），`utest_net_http` 的期望表同批 43 → **47 行**、完整性闸同步收紧，按此纠回、旧数字留此可追）：`ws-handshake-rejected` 与 `ws-protocol-error` 归 `Protocol`——前者是**对端**对「要不要升级」给的答案（说的还是这条对话，不是链路通不通），后者是帧流被对端写坏，与 `http-protocol-error` 同档同判据；`ws-closed` 归 `Unreachable`——三种产出（对端 close、`pong_timeout` 到点、本侧掐句柄）都只陈述「这条连接不在了」，它 `retryable = true` 而 `net-send-failed` 标假，两枚同档不同动作，正是本节「档位与动作正交」那条的运行样本；`ws-send-queue-full` 归 `Invalid`——拒的是「这一条先别发」，动作在调用方的生产节奏与 `WebSocketOptions` 的额度上；它 `retryable = true`，与同档的 `net-buffer-limit`（越的也是本库上限）一样属于「稍后再试同一件事」而非「改代码」，故 `Invalid` 档的名字说的是**排查方向**（往代码与配置里找）而不是「别重试」，重试与否仍归 `Error::retryable` 那半。
- **`Status` 档由 `error_class_of_status` 产出，不在码表里**：发起侧对非 2xx 交出的仍是**成功** `Result`（一份 404 的应答同样是完整的事实，折算成错误就丢掉状态码本身），故状态码类失败没有对应的 `ErrorCode`。该函数把边界钉在 `>= 400` 恒回 `Status`，`< 400` 回 `Invalid` 且此处语义退化为「无可归因的状态码类失败」，不代表这次交换出错；有了这枚函数，`Status` 才有唯一产出点而不是枚举里的死项。
- **分型是观测口而非校验口**：`error_class_of` 是全函数，非 `net-*` / `http-*` / `ws-*` 族的码照样回 `Invalid`，不报错、不返回 `optional`——调用方不必先判「这枚码该不该问」。逐码归档以 `error_class_of` 的分支与 `utest_net_http` 的期望表为两处同批真值源，新增网络码若忘了归档，完整性断言直接拦下而不是让它静默落兜底档。
- **`error_class_text` 给跨进程的稳定令牌**：九档对应 `"invalid"` / `"dns"` / `"unreachable"` / `"proxy"` / `"tls"` / `"timeout"` / `"protocol"` / `"status"` / `"cancelled"`，恒小写、两两不同；取名 `error_class_text()` 而非 `to_string()` 与本头既有的 `method_text()` 同族，避免与 `std::to_string` 的重载集混。

工具链面：`HttpErrorClass` 登记 `tools/include/known_enums.h` 并在 `itest_known_enums` 加编译期锚点，`aurora_api.json` 的 `enums` 段随生成器新增该枚；本切片**不新增错误码**、不改任何既有签名（纯增量）。配套 `utest_net_http` 由 7 例增至 12 例（逐码归档 + 完整性断言、非网络族码落兜底、档位与 `retryable` 的正交、`error_class_of_status` 的 399/400 边界、九枚令牌的唯一小写），全用例零 socket、零 DNS，两腿同名可跑。判据非空转已变异自证：把 `http-redirect-limit` 改归 `Invalid` 后完整性用例即转红，还原即恢复全绿。裁决与形态来源见提案 §16 第 27 项。§8.8.34 的 WebSocket 切片同批把 `ws-*` 四枚接进这两处真值源（完整性用例随之更名 `error_class_maps_every_network_stack_code`、期望表 43 → 47 行），归类依据见上面那条「`ws-*` 四枚按同一条跳次折算」的纠回。

#### 8.8.23 HTTP 重试策略：`RetryPolicy` 与 `Retry-After` 尊重（§12 重试策略切片）

公共面新增三处、全部为增量：值类型 `RetryPolicy{attempts, base, max_backoff, jitter, budget}` 落 §8.8.19 的值层头 `include/aurora/net/http.h`（缺省 `1 / 200ms / 30s / 0.2 / 不设`，即**缺省不重试**）、`Client::retry_policy([RetryPolicy])` 作客户端缺省、`Request::retry_policy([RetryPolicy])` 作逐请求覆盖（槽位是 `std::optional`：`nullopt` = 跟随 Client，设 `RetryPolicy{}` = 本条关掉，两种意思必须可区分）。判定与算式全部落库内 `src/aurora/net/detail/http_retry.{h,cpp}`（`aurora::net::detail`，零 socket、零时钟、日期基准由参数注入），发起侧只在三处各问一声：起手校验形态、拿到结局问该不该重放、决定重放前问该等多久。两条款式与四处定案记此（§16 第 28 项）：

- **重放资格是两份既有事实的交集**：`Error::retryable`（`codespec/errors.toml` 表驱动）∧ §8.8.22 的归因档 ∈ {`Dns`, `Unreachable`, `Timeout`}。只读前者会把 `net-cancelled` 重放出去（它确实标着可重试），而重放用户主动取消的请求等于违抗那次取消；只读档位会把 `Unreachable` 档里 `net-send-failed` / `net-recv-failed` 这类「连接还活着、动作坏了」的码也重放。`Protocol` 与 `Invalid` 重放一万次是同一个错，`Tls` / `Proxy` 再撞一次同一道墙，`Status` 档根本没有码可映射（走状态码那条独立分岔）。方法侧另加一道闸：白名单按 `RFC 9110` 的幂等定义取死集合 `GET` / `HEAD` / `PUT` / `DELETE`，不做成可调集合——重放非幂等请求的代价（把一次提交变成两次）在「响应没收到」这个失败现场无从判定，而那恰是失败本身。
- **两枚时间旋钮分家**：`Timeouts::total` 逐尝试重新计时（看门狗在重试环内构造），`RetryPolicy::budget` 是跨全部尝试与全部退避等待的一堵墙。裁决理由写进头注释：合成一枚会让 `attempts × base` 的乘积隐式决定总时长。墙到点掐掉在途尝试时，那次尝试以 `net-cancelled` 形态抵达——既不是对端说的也不是本库造的码，故收尾改报 `http-timeout` 并在 detail 点名 `retry budget exhausted`，使「超时」在两枚旋钮之间仍可分辨。环关着（`attempts <= 1` 或非幂等方法）时 `budget` 一并摘掉：没有第二次尝试的「跨尝试墙」会退化成一枚单段超时，那是凭空多出的落点。
- **五枚字段而非草图的三枚**：§6 草图写 `RetryPolicy{attempts, base, jitter}`，落地补 `max_backoff` 与 `budget`。`max_backoff` **同时**充当指数退避的封顶与 `Retry-After` 的封顶——两条路回答的是同一个问题（「这次最多愿意等多久」），分成两枚会让「对端要我等 10 分钟」与「我方上限 3 秒」互相矛盾却无人裁决；越上限即按上限等，随后照常发起下一次尝试。`budget` 见上条。形态越界（`base` 为负、`max_backoff < base`、`jitter` 不在 `[0,1]`、NaN）在起手即落 `http-request-invalid` 并点名是哪一枚，一条连接都不发起——「以为开了抖动其实没开」要等到线上重试风暴才现形，那时现场已经没有配置信息；`attempts` 的 `0` 与 `1` 同义，`budget` 非正值与不设等价（与 `Timeouts` 各档同口径）。
- **`Retry-After` 优先于算式、不加抖动、仍受封顶，且原应答一律保留**：延迟秒数与 IMF-fixdate 两形态都解（`RFC 9110 §10.2.3`），日期走仓内纯日历算术（不碰 `<ctime>` 的平台分支与本地化月份表，故三腿同值），过期日期折成零等待而不是负数；已弃用的 RFC 850 / asctime 两型不解，按「没给」走指数退避——比猜时区数学更诚实。非 2xx 是**成功**的 `Result`，故耗尽尝试后交出的仍是最后那份应答（503 连同它自己的头和体），绝不折成新错误码；传输类失败同理交出最后那枚底层错误。本切片**不新增错误码**、**不给 `Response` / `StreamOutcome` 加尝试计数或「已重试」字段**（跨尝试墙借用 `Cancellation` 的既有取消通道而不新增公共字段），只在退避前 `AURORA_LOG_INFO` 一行。抖动取系统熵（**本句在此纠回**旧口径「抖动取库内置的非密码学序列（进程内播种、逐次推进）……密码学熵在这里没有消费者」，旧文字在此保留出处）：那枚非密码学序列已随 §8.8.27 的随机源收拢退役，`detail::wait_delay` 经 `detail::random_unit()` 取一个 `[0, 1)` 的熵值乘上幅度。旧句里「区间断言」的顾虑如实成立——抖动的判据只能断区间，`jitter = 0` 那三条精确等式靠的是 `policy.jitter <= 0.0 || raw == 0` 的起手短路（这一趟压根不碰熵），而不是「序列可复现」；`utest_net_noncrypto_random` 那套逐值断言随源一起退场，改由 `utest_net_random_draw` 的映射层纯函数判据顶替（见 §8.8.27 工具链面）。取不到熵时这里**降级而不硬失败**：抖动折成 `0.0`、退避照算、进程内只记一行 WARN——一次本可重放的失败不该因为打散器没了就变成「重试判定本身出错」；两档口径的分工见 §8.8.27。
- **流式路径的资格比物化窄：`on_head` 交出即耗尽**：`open_stream` 同样跑重试环，但壳层 `HeadGuardSink` 一旦向宿主转发过头部（或任何体字节），本次交换就不再可重放——已交给宿主的段收不回来，重播等于让宿主把已写下那段再写一遍；宿主自己回 `Stop` 的收摊同样不重放（再打一次是替它改变决定）。环关着时不套壳，`on_head` / `on_data` / `on_end` 的调用对象与装环前同一个，少一层「壳改变了宿主身份」的疑义。每一次尝试都是从原始请求重新发起（重新建连、重跑整条重定向链），不是「接着上次断的地方再读」。

工具链面：`RetryPolicy` 与 `Timeouts` 同为结构体，不进 `tools/include/known_enums.h` 也不进 `aurora_api.json`（该文件本切片零变化，`check_api_schema_sync` 复核为绿）；新增实现 TU `http_retry.cpp` 由 `CONFIGURE_DEPENDS` 源列表自动纳入，伞头无需改（`net/http.h` 已在列）。配套四套同源判据：新增 `utest_net_http_retry`（11 例，纯算式——越界点名、白名单、交集准入、瞬时状态族、逐次翻倍与封顶、`jitter=0` 恒等算得值 / `jitter=1` 落在 `[raw, 2*raw]`、`Retry-After` 两形态与封顶）；`utest_net_http_client` 由 22 例增至 33 例（退避真的等满才回头、`Retry-After` 的秒数压过算式并被 `max_backoff` 夹住、耗尽交出的是最后那份 503、非幂等方法与表上 `retryable=false` 的失败一律不重放、协议档不重放、`total` 逐尝试重计时而 `budget` 到点收摊、越界策略零连接）；`utest_net_http_stream` 由 15 例增至 18 例；`utest_net_http` 由 12 例增至 13 例（`RetryPolicy` 槽位的两级语义与整份替换）。**三条测试设施侧的事实同批记此**，它们是判据形态的约束来源：① `ScriptedPeer::serve()` 串行服务连接，而占住时限的那条连接必须由脚本自己放手才有第二次连接可连，放手又会在客户仍持有的 socket 上产生 hangup——真实睡眠与虚拟时限赛跑的输赢随机器负载而变，故流式重放不钉 `accepts()` 数值，改钉**虚拟时钟跑满几扇窗口**（三扇 ≥150 ms 对比一扇 ≤90 ms），两侧用例互为一组正反对偶；② 被拒的回环 connect 在 `FakeEngine` + `HostDriven` 下 40 轮泵内从不落地（既有设施限制，非产品缺陷），故端到端腿只覆盖 `Timeout` 档，`Dns` / `Unreachable` 两档的准入由 `utest_net_http_retry` 的表侧断言承担；③ 对端「写完就 `close()`」交给读侧的结局**不由剧本决定**——接收缓冲里压着没被读走的请求字节时，Winsock 可把这次关闭改成异常断开，同一份用例在高负载机器上时而落 `net-recv-failed`、时而落 `http-protocol-error`（实测翻脸），后者同样是不可重试码，用例看着像过却换了判据来源。要钉住 `Unreachable` 档就必须把关闭形态钉死，故 `ScriptedPeer` 新增 `write_then_reset()`（`SO_LINGER` 时限 0 后再关，两腿同形地发 RST），`send_refuses_to_replay_a_failure_the_table_marks_non_retryable` 按它改写，并把断言从「具体哪一枚码」收稳到「档位 + 标志 + 不重放」三件恒同时。判据非空转已五处变异自证：把瞬时状态族去掉 503、把准入改成只读 `retryable`、把 `Retry-After` 的封顶去掉，三处各自只让对应用例转红（`status_admits_only_the_transient_family` / `retry_admission_is_the_intersection_of_flag_and_class` / `retry_after_beats_the_backoff_and_skips_the_jitter`，第三处另让发起侧的 `send_clamps_a_retry_after_to_the_backoff_ceiling` 同因转红，即封顶在算式侧与协程侧各有一道口径）；另在发起侧摘掉 `!guard.handed_off()` 一条后 `stream_does_not_replay_after_the_head_is_handed` 转红，把流式用例的 `attempts` 改成 1 后 `stream_replays_a_timeout_raised_before_any_head_is_handed` 转红；第五处把准入改成**只读档位**（摘掉 `retryable` 那半），端到端的 `send_refuses_to_replay_a_failure_the_table_marks_non_retryable` 以 `accepts()` 3 比 1 转红——这条与第二处一正一反，恰好把「交集」的两半边各自钉在一条会转红的用例上，只写表侧断言时端到端腿是不可证的。两腿回归与门禁口径同 §8.8.20 末段（本机 Win32 / MinGW + WSL / POSIX 同口径逐名比对）。本切片改动的 13 枚 TU 以 `clang-tidy` 逐点收口至零 findings，其中两处值得记名：`jitter` 的越界判定写作 `!(jitter >= 0 && jitter <= 1)` 并带**点名理由的豁免**——DeMorgan 改写后对 NaN 判假，会把「NaN 也是越界」这条定案漏掉；`RetryExpectation` 表与两处可选值读取按仓内既有口径改为具名字段初始化与 `require_value()`，避免用豁免掩盖形态问题。裁决与形态来源见提案 §16 第 28 项。

#### 8.8.24 HTTP 条件请求与内存缓存：`CacheOptions` / `no_cache` / `from_cache`（§12 缓存校验切片）

公共面新增四处、全部为增量：值类型 `CacheOptions{enabled, max_entries}` 落 §8.8.19 的值层头 `include/aurora/net/http.h`（缺省 `false / 64`，即**缺省关**）、`Client::cache([CacheOptions])` 作客户端开关与只读口、`Request::no_cache([bool])` 作逐请求绕过、`Response::from_cache()` 作载荷出处（其构造尾随一枚带缺省值的 `bool` 形参，既有构造点零改动）。判定与表全部落库内 `src/aurora/net/detail/http_cache.{h,cpp}`（命名空间 `aurora::net::detail`，**零新增公共头、不进伞头、不占公共 API 预算**，零 socket、零 DNS、零平台分支，新鲜度基准时刻由参数注入），因此「能不能存、存多久、什么时候必须问对端、304 到手怎么并」这套 `RFC 9111` 算式在零网络下可逐值断言且三腿同值；发起侧只在三处各问一声：起手查表（`open_from_cache`）、拿到结局问进不进表（`settle_cache`）、304 到手要一份合并后的应答。九条定案记此（§16 第 29 项）：

- **开关挂 `Client`、缺省关、拷贝共用同一张表**：本切片落地时 `Session` 尚未存在（其后随连接池切片补上），而本件的归属只需一枚「活着的、能持有共享状态的对象」，`Client` 恰是那一个；`Client` 的拷贝语义是「同一份配置的另一只手」，所以表以 `std::shared_ptr` 持有而不是各拿一份空表——各拿一份等于把已付的往返代价在每次按值传递时扔掉。缺省关是**行为可见性**的判定而不是「功能未完成」的标记：缓存改变的唯一事实是「这次没触网、上一字节可能来自更早」，而响应式界面里数据陈旧是用户可见缺陷，库不得在没有显式请求时把一次交换变成零次交换。关掉时整段判据零作为（连一次内存查找都不做），形态与缓存从未存在时逐字节相同。
- **`from_cache()` 只回答「载荷从哪儿来」，不回答「那条老不老」**：两种形态都算真——新鲜副本被直接交付（本次交换根本没连出去），以及条件请求拿到 304 后把已存副本合并交出（线上只走了头部）。走到调用方手里的一律是可交付的，新鲜度判定已在发起侧完成，所以这枚布尔不需要第二枚「陈旧度」字段配合。它与 §8.8.23 刻意**不给**出口值类型加「已重试」计数并不矛盾：重试次数没有消费者（重放对调用方的影响已经被交出最后那份事实消化），而「这份数据来自本地表」是界面要显示、要决定是否再校验的事实，没有出口就是把它藏起来。缓存未开启时恒假。
- **从不交付陈旧副本，因此 `must-revalidate` 在本库不需要分支**：过期条目必须先向对端验证，验证失败就把那次失败原样交出，绝不拿旧数据兜场——这正是 `must-revalidate` 的禁令，所以对本库它就是缺省行为。响应侧的 `no-cache` 指令折算为「抵达即过期」（存进表，但每次交付前都要问对端）。同时**不做启发式新鲜度**（`RFC 9111 §4.2.2` 那套拿 `Last-Modified` 与 `Date` 的比例猜寿命的算法）：同一个应答在不同抵达时刻会得到不同寿命，判据写不成定值，而本库的测试设施也无法用一台机器的时钟为另一台机器的结论背书。于是两条推论定死：无显式有效期又无任何校验子的应答**不进表**；有校验子而无有效期的照进表但即刻过期——省的是体字节，不省那一次往返。
- **表按 (方法, 目标 URL, `Vary` 点名的请求头取值) 建键**：`Vary` 存的是应答侧点名的头名**与当时请求里那些头的取值**，后续请求只有同名同值才命中；`Vary: *` 意为「这份应答随任何请求特征而变」，既不进表也永不命中（`§4.4`）。键取 `Url::parse` 成功后的规范化渲染，解析失败时缓存**不猜键**直接跳过——那是 `render_head()` 要报的 `net-url-invalid`，把用法错误记成一次缓存未命中会把它彻底藏掉。`Vary` 与 `Cache-Control` 都允许同名分行给，判定前一律先并成一串逗号分隔文本再解析；只取第一行会把「`no-store` 写在第二行」的请求读成普通请求，读侧与写侧就此分岔。
- **进表五道闸**：请求侧 `no-store` 或 `Request::no_cache()`、应答侧 `no-store`、`Vary: *`、方法不在 `GET` / `HEAD`、状态码不在可缓存死集合（200 / 203 / 300 / 301 / 404 / 405 / 410 / 414 / 501）、无有效期又无校验子。方法只收这两枚而不用 §8.8.23 的重试白名单——`PUT` / `DELETE` 按方法律是幂等的，但它们的应答描述的是「这次改动的结果」，把那份结果留在表里等于缓存一次写操作的后效。状态码里 `5xx` 除 501 外都不进：服务器此刻不行了，不代表这个资源长这样；`304` 永不进表，它是更新已有条目的输入而不是新条目。`s-maxage` 一律忽略——那是给共享缓存的，本库的表是用户代理私有的（`§5.2.2.9`）。其余不认得的指令（`public` / `private` / `immutable`）忽略而不报错：`Cache-Control` 是可扩展字段，未来的指令由未来的版本决定含义。
- **新鲜度算式的三处收口**：有效期取 `max-age` > `Expires − Date` > 0（`§4.2.1` 的次序，两枚都在时听 `Cache-Control`）；抵达时刻的初始年龄按 `§4.2.3` 收拢成 `max(抵达 − Date, Age + 请求滞留)`，本库不测请求滞留故取 0 并就地写明（那条要的是发起前的排队时长，它属于连接池切片）；「在本表里住了多久」在**判定时现算**而不是存入时算死，条目因此可以长期躺在表里。两处数值姿态是防御性的：`parse_seconds` 对越界数字串饱和而不报错（对端多打一位数不该让一条本来能缓存的应答解不开），`is_fresh` 的年龄加法夹到 `INT64_MAX`（一张 `Date` 倒退到 1970 年前的应答因此不会凭空变成新鲜条目，而 `Expires` 早于 `Date` 折算成 0）。
- **条件头由本库挂载、但不覆盖调用方的表达**：命中陈旧条目且它带着校验子时，起手往请求上挂 `If-None-Match`（有 `ETag`）与 `If-Modified-Since`（有 `Last-Modified`），调用方已自设那两枚时一律不动——与 §8.8.20 的 `Accept-Encoding` 同一条纪律：协商是调用方的表达。请求侧的 `Cache-Control: no-cache` 与 `Request::no_cache()` **刻意差一档**：前者按 `§5.2.1.5` 的字面语义只禁止「不经核对就交付」，条目带校验子时照样挂头去验证；后者取 `no-cache` ∧ `no-store` 那一面（既不读也不写），因为调用方显式按这个名字用它时说的是「这次要此刻的真相」，而弱形态留下的那次写入照样会让下一个请求看见本次的副本，那不算把缓存「越」过去。
- **304 只并字段、且四枚描述载荷的一律跳过**：同名字段以 304 交来的为准，未出现的原样留着（`§4.3.4`）——载荷本体来自已存那份，让一次没有消息体的应答去覆盖「这条消息有多长」是把长度交给不存在的体，故 `Content-Length` / `Content-Range` / `Trailer` / `Transfer-Encoding` 四枚排除在外；多值字段整体重挂而不是逐值合并。一处可见的连带后果记此：`Headers::set` 的仓内口径是「清同名后追加到末尾」（§8.8.19），所以被 304 更新过的那一枚在合并结果里落到尾部，字段的**取值**以新为准、**书写次序**不保留原位，`Headers` 的相等判定本就与次序无关故不影响任何判据。合并不了（条目已在本跳往返期间被逐出）时把对端交回的 304 原样交出而不是编造一份体——编造比交出真相更糟；调用方自己声明的条件请求所拿到的 304 同样原样流过，本件不知道它对应表里哪一条，无权替它合并。
- **`open_stream` 对表只读不写**：流式路径手里从来没有完整体（`StreamOutcome::response` 的 `body()` 恒空），写表等于用一份无体头部覆盖一条有体条目。于是三条形态：**命中新鲜副本**时把已存体按读块大小分段喂给同一个 `DataSink`，交付次序与真从对端取回时一致（`on_head` → `on_data`* → `on_end`），宿主除了 `from_cache()` 与 `wire_bytes` 看不出差别；**重验证拿到 304** 时（仅当条件头由本库注入）合并后交付已存体，304 本体绝不示人；**条目已被逐出**时把裸 304 交给宿主而不是伪造体字节。`wire_bytes` 在缓存命中与 304 那一跳上如实报 0——它是「线上真到达的字节」，缓存命中根本没有线上交换，把已存体的长度冒充成它既与 §8.8.21 的定义冲突，也会让「这次省了多少流量」变成猜不出来的一枚数。省下的字节由 `delivered_bytes` 表达，两枚计数各说一件事的口径在此原样适用。
- **容量按条数、逐出按最近使用，且缩小上限立刻生效**：`CacheOptions::max_entries` 管条数，字段的闸另有 `max_body_bytes()` / `max_decompressed_bytes()` 两枚旋钮，两件事不共用一枚口径（一条 8 MiB 的应答与八条 1 MiB 的应答对内存的意味不同，而「记住多少个回答」才是这份表要表达的意图）。`set_options()` 改小上限时当场逐出到新的上限，而不是等下一次写入才收缩——「调小上限」是一次要求交还资源的动作，把它推迟到不确定的未来等于没做。表本身按 `Client` 共享（见第一条），故它自带一枚互斥量只护表体，判定与折算全在锁外由自由函数完成；查找是线性扫描，上限只有几十条，不为这个量级上索引。

工具链面：伞头、`tools/check/umbrella_manifest.txt` 与本切片无关（`net/http.h` 与 `net/http_client.h` 早已在列，缓存表在 `src/.../detail/` 不进公共面）；`CacheOptions` 与 `RetryPolicy` / `Timeouts` 同为结构体，不进 `tools/include/known_enums.h` 也不进 `aurora_api.json` 的 `enums` 段，本切片 `aurora_api.json` **零变化**（生成器不收成员函数与构造体默认参数，`check_api_schema_sync` 复核为绿）；**无新增错误码**——缓存是「少打一次网络」而不是「打出一种新失败」，命中路径上的任何错误都还是发起侧原有那几枚。配套三套同源判据：新增 `utest_net_http_cache`（16 例，纯内存、基准时刻参数注入——`Cache-Control` 文法只读认得的那几枚、幂等方法闸、可缓存状态码死集合、`Vary: *` 与「没有 `Vary`」不同义、同名多行先并再解、`max-age` 压过 `Expires − Date` 再压过 0、初始年龄取 `Date` 差与 `Age` 的大者、`no-cache` 应答存而不送、居住时长aging 且倒退时钟不造新鲜条目、新鲜副本命中并自报出处、`Vary` 取值决定是否命中、五道写闸逐条拒存、LRU 逐出、缩小上限立刻逐出、304 保留体并采纳新头、合并跳过四枚描述载荷的字段）；`utest_net_http_client` 由 33 例增至 40 例（新鲜命中一条连接都不发起、陈旧条目先问再送、`no-store` 由对端否决整张表、逐请求绕过与随后的普通请求照常命中、开关未开时整片零作为、写方法的应答永不进表、`Vary` 让第二次请求成为另一个请求）；`utest_net_http_stream` 由 18 例增至 21 例（命中时把已存体分段交给同一个宿主且 `wire_bytes` 恒 0、流式交换不写表、陈旧条目重验证后交付已存体且第三次流式不再触网）。**缓存判定的基准时刻走 `std::chrono::system_clock`（`Date` / `Expires` 本来就是墙上时钟），而 `FakeEngine` 的脚本化时钟推不动它**，故上述 10 条端到端判据一律走真实时钟并钉在可直接观测的事实上——`ScriptedPeer::accepts()`（触网次数）、`Response::from_cache()`、体字节，而不是「新鲜度还剩几秒」；需要精确时刻的判据由 `utest_net_http_cache` 的自由函数注入时刻完成。**判据非空转已八处变异自证**（每次改一处、跑三套、还原后基线回到 16 / 40 / 21 全绿且零告警）：① `is_fresh` 的 `<` 改 `<=` → 5 条缓存用例 + 1 条发起侧 + 1 条流式转红（边界那一秒即过期与仍可交付的分界）；② 摘掉读侧的表查询 → `a_request_may_bypass_the_table` 以 `accepts()` 1 比 2、体 `"one"` 比 `"two"` 转红；③ 单独摘掉写侧的请求 `no_cache()` 闸**不转红**——它与写入前端的 `key.empty()` 判据冗余（绕过时既不查也不写，第二条闸独立成立），须与 ② 同摘才现形（`"two"` 比 `"one"`），故两条都保留、显式判据优先于隐式后果；④ 让流式路径也写表 → 2 条流式用例转红，其一以 `""` 比 `"stored"` 现形，正是「逐段交付手里没有完整体，写表等于用无体头部覆盖有体条目」；⑤ 让 304 直接交给宿主 → 6 处断言转红；⑥ 合并时不再排除四枚描述载荷的字段 → 2 条缓存用例转红；⑦ 把 `Vary: *` 当没给 → 4 条缓存用例 + 1 条发起侧转红；⑧ 忽略 `CacheOptions::enabled` → 2 条发起侧转红（开关的存在理由就是「关掉时整片零作为」）。两腿回归与门禁口径同 §8.8.20 末段（本机 Win32 / MinGW + WSL / POSIX 同口径逐名比对）。裁决与形态来源见提案 §16 第 29 项。

#### 8.8.25 HTTP 发起侧的代理接入：`Client::proxy` 与两种交付形态（§11 代理族的发起侧收口）

§8.8.7 定出「目标 → 代理」的唯一决策入口，§8.8.8 定出握手字节，§8.8.12 把它们编排成 `StreamTransport::connect_via` 一条建连路——三件都在，缺的是最后一段：HTTP 发起侧一直只调直连入口，调用方装配好的代理集合到了 `Client` 手里不生效。本节补上这一段，公共面新增两处、全部为增量：`Client::proxy(ProxyEnvironment)` 装集合与同名只读口（缺省 `ProxyEnvironment{}` = `disabled()`，即一切目标直连），以及 §8.8.19 值层 `Request::render_head()` 尾随一枚带缺省值的 `bool absolute_form` 形参（既有调用点逐名不变）。库内同批把协程桥接层的 `detail::await_connect` 更名为 `detail::await_connect_via(ProxyConfig, host, port, options, cancellation)` 并收成发起侧**唯一**的建连出口；路由折算落 `src/aurora/net/http_client.cpp` 实现内的 `HopRoute` 一枚小结构与 `plan_route()` 一个函数（文件内私有、不占公共 API 预算）。七条口径：

- **一条建连路、两种交付**：每一跳先由 `ProxyEnvironment::for_target(host, port, secure)` 定出 `ProxyConfig`，建连一律经 `await_connect_via` 发出（`ProxyKind::Direct` 按 `net/transport.h` 的契约本就等价于直连入口，故无代理的缺省路径与接入前逐字节同型）；库里不留第二条建连入口，「这次到底有没有经代理」因此只有一个答案可问。经代理之后分两种交付形态：**隧道**（`https://` 经 HTTP 代理、以及一切 SOCKS5）里对端仍是目标、请求行照写 origin-form；**转发**（`http://` 经 HTTP 代理）里对端换成代理本身、`connect_with` 降为 `Direct`（代理已站在门口，不必再「经代理」找它），请求行改写成绝对形态。
- **明文不为代理发 `CONNECT`**：`CONNECT` 到 80 端口常被拒止，那会把「这种用法代理不支持」伪装成连通性故障、把排查方向引向网络；转发本就是转发代理的本职。两条路因此按 scheme 分岔而不是按代理心情试探——试探等于用一次失败换一次成功，而失败的代价由调用方付。
- **绝对形态只有一处可谈**：请求行按 `RFC 9112 §3.2.2` 写成 `scheme://authority/path?query`，恒不含片段与 userinfo；缺省端口不写（80）、非缺省端口保留（`:8080`），写出来的是代理据以转交的权威文本。`Host` 仍按目标 URL 补齐，代理不改写这条。origin-form 与 absolute-form 的分岔就是字节层那枚布尔参数，不新增枚举、不进 `tools/include/known_enums.h`。
- **缺省绝不读环境变量**：集合只能由调用方显式装配（`ProxyEnvironment::from_environment()` / `from_system()` / `from_environment_or_system()` 都是调用方的动作）。同一段代码在不同机器上因环境而异，正是本提案要消灭的那类无痕故障，也让「连不上」的现场无法在别处复现。
- **隧道不成即失败，绝不回退直连**（§8.8.12 的传输侧禁令自此在 HTTP 腿同样成立）：代理不可达、拒绝建隧道、不会说话一律以对应 `net-proxy-*` / 连接类码收尾，`connect_timeout` 覆盖直到隧道可用的整段；绕过代理往往正是策略禁止的那条路（见 §8.8.26 的 `require_proxy`）。凭据只出现在写出的字节里，诊断文本一律只带 `host:port`（§8.8.8 的纪律在此原样适用）。
- **`https://` 在隧道之上再握手**：SNI、证书校验与 `TlsContext` 口径的目标始终是原主机，代理只见 CONNECT 与密文流——这是两种交付形态安全含义一致的原因：明文那条不加密，正因为要加密的目标绝不让代理看见载荷。
- **逐跳重算**：重定向把目标换成另一主机乃至另一方案时，本跳的决策按新目标重新 `for_target`，沿用的是同一份环境集合而不是上一跳的结论（`NO_PROXY` 例外与 scheme 槽位都因此逐跳现算）。

工具链面：伞头与 `tools/check/umbrella_manifest.txt` 在本节目无变化（`net/http_client.h` 早已在列）；本节目**无新增错误码**——代理的失败形态在 §8.8.8 / §8.8.12 就分完码了，HTTP 腿只是走到那些码之前多了一道决策。配套判据在 `utest_net_http_proxy`（新增 11 例，本节目占前 6 例：转发形态的绝对请求行与 `Host`、缺省端口省略与非缺省端口保留、直连一跳仍写 origin-form、`https://` 一跳发出 `CONNECT` 而不发请求行、代理不可达时源站 accept 计数恒 0、`NO_PROXY` 例外命中时回到 origin-form 且代理侧 accept 恒 0），全用例走 `ScriptedPeer` 只绑 `127.0.0.1`、零出站，且**全程零 DNS**：隧道那例用 `https://127.0.0.1:<port>` 造——TLS 输入校验拒绝 IP 字面量（`validate_handshake_inputs` → `net-endpoint-invalid`），于是「`CONNECT` 已按线上形态写出」可证而交换在握手前就干净收尾，不必把 `localhost` 的解析结果当成判据的一部分。判据非空转已三处变异自证：只把 `absolute_form` 置假（对端仍是代理）→ 绝对形态那两例转红；只把隧道分支的 `connect_with` 降为 `Direct` → `a_secure_hop_asks_for_a_tunnel_and_sends_no_request_line` 转红；把明文分支整条换回直连源站 → 上述两例加 `an_unreachable_proxy_never_falls_back_to_direct` 共三例转红。第三处同时给出一条分布事实：**既有 `utest_net_http_client` 40 例在该变异下全绿**——它们不配代理，故代理这条腿在本次之前没有任何判据消费者，这也是本节目必须自带一套用例的理由（而非「发起侧已有覆盖」）。回归与门禁口径同 §8.8.20 末段（本机 Win32 / MinGW + WSL / POSIX 同口径逐名比对），本切片四套套件（policy 11、proxy 11、client 40、stream 21）逐名通过。**收尾门禁的口径同批收严**：本节目起改跑**全量 ctest**（`ctest --preset ninja-test`）而不是只按 `-R "^check_"` 收口——`registry_integrity` 不在 `check_` 前缀内，而它恰恰是「测试源文件里的每一枚用例名都必须出现在 `--list` 输出中」的执行者；本次全量跑出的唯一红项是 §8.8.21 的一枚既登记用例（已按该节纠回口径处置），复现于本切片之前的源树，与本节目无关。裁决与形态来源见提案 §16 第 30 项。

#### 8.8.26 声明式安全策略：`NetPolicy` 的三维判定、进程级默认与发起侧闸门（§13 的策略件）

新增公共头 `include/aurora/net/policy.h` + 实现 `src/aurora/net/policy.cpp`（命名空间 `aurora::net`，与 `net/proxy.h` / `net/tls.h` 同层——HTTP 只是它的消费者之一，策略不认识方法与路径），伞头与 `tools/check/umbrella_manifest.txt` 同批收录。类型只回答一个问题：**这次交换允不允许发生**。它是纯判定的值类型，不碰套接字、不记状态，形态对齐 iOS `NSAppTransportSecurity` 与 Android `network_security_config`（声明一次、由框架逐请求执行），而不是「调用方自己记得别发 http」那种约定。九条定案：

- **三维与保守缺省**：`allow_cleartext_hosts` 缺省空 = 一切明文都拒；`min_tls_version` 缺省 `Tls12`；`require_proxy` 缺省假。缺省拒明文不是「功能没做完」的保守开关，而是本库对「凭据与用户数据会不会顺手中转」的默认回答，与 iOS ATS 同一条取舍。
- **只判不改**：策略从不改写 `TlsContext`。它检查那份上下文**允许的版本集合**是否整个落在下限之上——`min_version` 低于下限、或 `max_version` 落在下限之下，都算冲突并直接拒，detail 同时点名两枚配置。静默把下限抬到策略值是假安全：调用方以为自己的 `TlsContext` 说了算，实际有一处看不见的改写。
- **主机清单只有两种写法**：不带前导点 = 注册名全等（比较前 ASCII 小写、剥一枚根区尾点）；带**一枚**前导点 = 该域本体及其任意深层子域。`*` 是唯一通配项（这一维不设限，是显式写下的放弃而不是漏配）；空条目永不匹配（漏配一行不该变成放行一切）。不做 CIDR、不带端口限定、不认 `<local>` 那类平台令牌；数字字面量按文本全等比较，IPv6 取 `Url` 规范化后的无括号形态。
- **与 `NoProxy` 的域名规则刻意分岔**：那里 `.internal` 与 `internal` 同义，因为那是「少打几个字」的运维便利；而一份安全白名单里 `example.com` 静默放行 `evil.example.com` 是这一类配置最常见的失误形态，后缀在这里必须是显式选择的动作。两族规则不同不是历史包袱，是两种用途的必然差别，写进头注释以免后来者「顺手统一」。
- **没有隐含的回环例外**：`127.0.0.1` / `::1` / `localhost` 与任何其它主机一样受明文维度约束。本机服务同样是明文信道，把例外藏在库里等于让「策略放行了一切」与「实际放行了一切加本机」两种配置在调用方眼里长得一样——而测试环境正是这类「没人审查的隐含例外」最容易长出来的地方。
- **`require_proxy` 取字面含义**：为真时任何判定为直连的跳都被拒，`NO_PROXY` 例外命中的目标因此同样被拒（那是该条声明的字面意思，不是它的例外）。这条与 §8.8.25 的「不回退直连」是一对：库里没有一条路径能在策略要求经代理时绕过代理。
- **三级取定与快照时刻**：`Client::policy()` 设过用它，否则取 `default_policy()`，两者都没设即 `NetPolicy{}`。生效时刻是「交换发起那一刻」——`send` / `open_stream` 起手读定一份，之后整条链（含逐跳重定向与重试的每一次尝试）共用那一份，中途改旋钮或改进程级默认都不影响在途交换。进程级默认是本仓第一枚公共可变全局：安全策略天然属「宿主启动时声明一次、之后各处新建的客户端都该服从」的配置，逐客户端设置会让「忘记设」成为默认放行路径；它用互斥量护住一份**按值**往返的 `std::optional<NetPolicy>`，锁外拿不到引用，因此调用方手里的策略不会被后续 `set` 半途改写。
- **闸门的位置：起手先于缓存，其后逐跳，且一律在发出之前**：判定在任何 `co_await` 之前完成，被拒的那一跳一条连接都不发起、一个字节都不写出，`net-policy-violated` 的 message 里 `before any byte went out` 就是这件事的字面承诺。起手那次问在查缓存**之前**——策略先于「少打一次网络」这条优化，命中缓存照样是一次交付，不能因为它就没被问过。`plan_route()` 把代理决策与策略判定放在同一处（`require_proxy` 那一维读的就是本跳的实际决策，先有答案再问，库里因此没有第二个「有没有经代理」的答案）；URL 解析不出或端口不可得时起手闸放行，那是 `render_head()` / 发起处原有判据要报的错，策略不抢它们的活、更不替畸形目标编一条。三条维度按「明文 → 版本下限 → 是否必须经代理」的次序问，第一个不合的交出错误；判定不看方法、不看路径、不看端口（策略管的是信道，不是请求内容）。
- **证书固定不在本类型里**：SPKI pin 随 TLS 切片落在 `TlsContext::pinned_public_keys`（§8.8.18），与信任根、校验开关同属一次握手的口径；提案 §13 曾写「经 `NetPolicy{ pin_spki }` 开启」，落地按本条纠回（原文就地改写、编号不动，见 §16 第 31 项）。策略层管「能不能谈、谈的话版本下限多少」，不管谈成之后认哪张证书；把它挪进 `NetPolicy` 会让同一份握手口径存在两处真值。

工具链面：**新增错误码 `net-policy-violated`**（`domain = net`、`kind = denied`、`severity = error`、`retryable = false`,插在 `net-proxy-config-unreadable` 之后，全表 124 → **125** 枚，经 `codespec/errors.toml` → `error_codes.gen.h` + `codespec/ERROR_CATALOG.md` + `aurora_api.json` 生成器刷新）；`aurora_api.json` 本切片的变化就是 error_codes 段那一条——`NetPolicy` 是结构体、`net::` 的类型本就不进 `enums` 段，`check_api_schema_sync` 复核为绿。§8.8.22 的失败分型同批改口径：本族 42 枚全在 `io` 下、`net-*` / `http-*` 两族 42 枚逐码有档，`net-policy-violated` 归 `Invalid` 兜底档（**策略闸掐在发起之前：拒的是这份声明与这个目标的组合，不是链路**，动作在代码与配置里而不在网络上），`utest_net_http` 的期望表加一行、完整性闸从 41 收到 42。配套两套同源判据：新增 `utest_net_policy`（11 例，纯判定、零 socket 零时钟零线程——缺省构造就是那组保守口径、裸条目只匹配该注册名（大写写法与带尾点写法各命中一次、子域不命中）、前导点条目打开该域与任意深层子域（`xample.com` / `notexample.com` 这类半截后缀不命中）、`*` 打开这一维而空条目什么都不打开、无隐含回环例外、版本下限拒「能谈到下限以下」的上下文（含 `max_version` 落在下限之下那型）且只判不改（判定后重读上下文两枚仍为原值）、明文目标不参与版本维度、`require_proxy` 拒一切直连跳、三维按定案次序发问、不看方法 / 路径 / 端口、进程级默认往返与清除），`utest_net_http_proxy` 的后 5 例管发起侧接入口径（起手闸在一条连接都不发起的前提下同时拒住 `send` 与 `open_stream`、闸先于缓存、逐跳重问、三级取定、在途快照）。**一处连带后果记此**：缺省拒明文让仓内每一条约回环 `http://` 的既有用例都变红（`utest_net_http_client` 39 例、`utest_net_http_stream` 20 例起手即落 `net-policy-violated`），处置不是给回环开后门而是**逐文件显式点名**——两套件各写一枚 `allow_test_cleartext(Client &)` 助手（清单里就是 `127.0.0.1`），触网用例逐条调用（client 42 处、stream 20 处，含两条有名客户端各一处）。删掉助手的调用会让该套件全部触网用例转红，这同时是「闸门确实在建连之前起作用」的自证；策略不给测试环境留隐含例外，正是上一条定案的第一次兑现。判据非空转已五处变异自证：把裸条目也按后缀匹配 → `a_bare_list_entry_matches_only_that_exact_name` 转红；版本维度只查 `max_version`（等于放过「能把版本谈到下限以下」的上下文）→ 下限那例与三维次序那例两例转红；在 `allows_cleartext_host` 开头补一条回环放行 → `no_implicit_loopback_exception` 转红；把 `require_proxy` 提到判定次序最前 → `the_three_dimensions_are_asked_in_order` 转红；摘掉起手闸两处调用（`send` 与 `open_stream` 各一）→ **只有** `the_gate_runs_before_the_cache` 转红，`the_policy_gate_refuses_before_any_connection` 照常绿——逐跳判定独立兜住「拒绝」这条事实，故起手闸的**唯一**独立职责是「先于缓存」那条次序。起手闸与逐跳闸因此不是重复设闸而是各管一件事；这与 §8.8.24 那处「只有合并摘除才现形」的冗余闸是相反的形态——那条不可由单点变异证明，这条不可由拒绝类用例证明。两腿回归与门禁口径同 §8.8.20 末段。裁决与形态来源见提案 §16 第 31 项。

#### 8.8.27 链路标识：`X-Request-Id` 的三级取定、一次交换一枚与共用的系统熵源

类型面只多出 `Request::request_id(std::string)` / `Request::request_id()`（值层头 `net/http.h`）与 `Client::request_id(bool)` / `Client::request_id()`（发起侧头 `net/http_client.h`）两对链式旋钮；头名常量与 UUIDv4 组装落库内 `src/aurora/net/detail/http_request_id.{h,cpp}`（命名空间 `aurora::net::detail`，不进伞头、不占 API 预算）。**本句在此纠回**：本节最初写的是「不新增公共头……随机源全落库内」，那时随机源确实只是 `src/aurora/net/detail/noncrypto_random.{h,cpp}` 一枚库内件；随机面后来升为公共头 `include/aurora/net/random.h`（进伞头、进 `tools/check/umbrella_manifest.txt`），旧文字保留在此以记下这一处口径变化，理由见下面那条随机源定案。这一件回答的是一个纯排查问题：**这次界面异常对应哪一次网络交换**——日志里的一行、时间线上的一条、对端服务器 access log 里的一个字段，三者能凭同一枚字符串对上。七条定案：

- **三级取定，调用方手写的头永远优先**：请求里已存在 `X-Request-Id`（同名不论原始大小写拼写，`Headers` 本就 ASCII 大小写不敏感）→ 原样发出，库不改写、不追加第二枚；否则看 `Request::request_id()`；两者都没表态才看 `Client::request_id()`（缺省**开**）。缺省开是本件与 §8.8.26 唯一方向相反的取舍，理由也相反：策略缺省拒是「不安全不该是默认」，标识缺省开是「不可追溯不该是默认」，而后可关的方向由调用方显式声明。
- **`nullopt` 与空串是两件事**：未设 = 跟随客户端缺省；显式设成空串 = 「这一条就是不带标识」的逐请求关闭，不是漏配。把空串折回 `nullopt` 会让「这条别带」这种意图只能靠 `Client` 级开关表达，而关掉整只客户端是比需要的粗得多的一刀。
- **一次交换一枚，落在原始请求那份副本上**：`send` / `open_stream` 起手把标识写到 `origin` 副本（在策略闸与查缓存之前），此后重定向的每一跳与重试的每一次尝试都从这份副本复制请求，因此整条交换在网络上只出现一枚标识。这与 §8.8.23 的「每一次尝试都从原始请求重新发起」和 §8.8.25 的「逐跳重算」是同一条纪律的另一面：**逐跳重算的是决策，不是身份**——身份若逐跳重生成，一次用户可见的失败就在三方日志里是三件事，本件要消灭的正是它。
- **补齐位置在查缓存之前且不打乱表**：§8.8.24 的键是 (方法, URL, `Vary` 点名的请求头取值)，`X-Request-Id` 不在其中，故自动补齐既不制造永不命中的条目、也不让同一 URL 的缓存副本随标识而变；`Vary` 真点名了它的部署是自愿放弃缓存，而不是库的副作用。缓存这条判据有专例钉住（补齐后第二次同名请求仍命中、对端 accept 次数恒 1）。
- **形态是 RFC 9562 的 UUIDv4 小写文本**：36 字符、四枚连字符在固定偏移、版本位 `4`、变体位取 `8` / `9` / `a` / `b` 之一。选它不是因为版本管理需要 UUID，而是因为它是**跨工具通用的关联标识事实标准**：网关、代理、日志采集与各家 APM 默认识别并索引这个形态，自定义格式在那些系统里只是一段不可检索的字符串。字段名 `X-Request-Id` 是事实标准的另一半（Envoy / nginx / 各大云平台同名），它不是 `IETF` 注册的规范头（`RFC 9513` 的 `Traceparent` 才是分布式追踪那一层），本件只做请求级关联，不做跨进程追踪上下文传播。
- **随机源是进程级系统熵，公共面在 `net/random.h`**（本条纠回旧口径「随机源是库内一枚非密码学序列，明确不是安全边界」，旧文字在此保留出处）：`detail::random_draw.{h,cpp}` 把 `aurora::net::default_random_source()`（Windows `BCryptGenRandom`、POSIX 与 macOS `/dev/urandom`、wasm WebCrypto `crypto.getRandomValues`，形态约束与选型理由见 `include/aurora/net/random.h`）的字节折成库内要的三种形状——定长整数、`[0, 1)` 乘子、原始字节段。旧的那枚 Knuth MMIX 线性同余序列（`noncrypto_random.{h,cpp}`，函数内静态原子量、时钟播种、比较交换推进）随本次升级整批退场，它当初的理由「打散重试节奏、给交换编个可对上的号都不需要不可预测性」在 WebSocket 之后不再成立：`RFC 6455` §5.3 要求每帧掩码密钥不可预测、`MultipartWriter` 的边界可猜等于给内容注入开门，四条需求（掩码、边界、标识、抖动）里已经有两条是安全属性，再补一枚「专用密码学序列」只会让库里同时存在两枚随机源。**用途边界照旧写死**：这枚标识是关联键而不是凭据，换了熵源不代表调用方可以拿它当防重放令牌；要真正的令牌请自带。**取不到熵时的处置分两档**，分界是「失败会不会让对端把一条本该拒绝的东西当成合法」：协议要求的取值点（掩码、缺省边界）交出既有 `net-platform-unavailable`、那一次动作不做，观测性取值点（抖动、本件的标识）降级——抖动退回纯指数退避、这一条请求就是不带标识，各记**一行** WARN。降级不等于静默：交出的是「没有这个值」而不是「一个看着像随机的值」，这与 `Capabilities::event_source` 那位「不提供假降级」是同一条纪律。
- **一行 DEBUG 日志，只带可公开的部分**：每次交换起手经 `AURORA_LOG_DEBUG("net", ...)` 写出标识 + 方法 + 目标主机各一段（AGENTS.md 规则 8 的通道，Release 构建按日志级别裁掉）。 userinfo / 路径 / 查询串 / 任何头值都不进这行——路径与查询串是凭据与用户数据最常藏身的地方，而排查需要的关联键已经在标识里了。

工具链面（随机面升为公共件之后的现状，纠回上一段里今日不再成立的「无新增公共头 / 伞头无变化 / `utest_net_noncrypto_random`」三处）：**新增一枚公共头 `include/aurora/net/random.h`**（抽象类 `RandomSource` 与 `default_random_source()`），已进伞头 `include/aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt`；库内取值口 `src/aurora/net/detail/random_draw.{h,cpp}` 与旧序列一样属实现面、不进伞头。链接面：`bcrypt` 从可选 TLS provider 的链接块升入顶层 Windows 基础链接库（`CMakeLists.txt` 里 `ws2_32 / advapi32 / bcrypt / winhttp` 那一行，MSVC 侧另有 `#pragma comment`），理由是随机面与 TLS 无关却和 WebSocket 掩码、multipart 边界、链路标识、重试抖动四处都有关。判据面：`utest_net_noncrypto_random`（3 例）随那枚序列一并退场，取而代之的是 `utest_net_random`（5 例：零长请求成功且一个字节都不动、四 KiB 请求逐字节写到、跨过两枚单调用上限的长度照样填满、同一长度逐次取值互不相同、缺省源恒为同一枚进程级对象）与 `utest_net_random_draw`（5 例：`unit_from_u64` 逐值钉住「取高 53 位除以 `2^53`」——`0x7FF` 折成 `0.0`、`0x800` 折成最小步长、`1 << 63` 恰为 `0.5`、全 1 取不到 `1.0`、阶梯单调非降；抽样侧仍是十等分桶覆盖上下端、一千枚 64 位互不相同、高低两半都出现过 1——上一段那句「`utest_net_noncrypto_random` 的第一例才是」的回归口径今日由这套的第一、二例承接）；`utest_net_http_request_id` 由 4 例增至 **5** 例（新增那条把标识拆成首段 / 中段 / 末段各数互异度，并逐枚判第二段与末段中间那四位不等——两枚 64 位取值被拼成同一枚时只有这条现形）。**判据非空转已十三处变异自证**：移位宽度 `>> 11` 改成 `>> 12` → 逐值例转红；基数改成 `2^52` → 逐值与「取不到 `1.0`」两例转红；乘子再乘 `0.5` → 十等分桶例转红；Windows 腿游标步长写成 `chunk * 2` → 「跨过两枚上限」那例转红；段长写成半段 → 四 KiB 与两上限两例同转红；零长请求改成失败 → 「空请求不动字节」转红；UUID 版本位不再强制覆盖 → 形态例转红；末段复用首段那枚取值 → 拆段那条新例转红；边界写成常数 → `utest_net_http_multipart` 的逐写手互异例转红；抖动恒交 `0.0` → `jitter_is_a_spread_not_a_random_number` 转红；取值口不填缓冲直接报成功、以及取值口恒交 `0` → 64 位两半那例转红。**两处测试侧缺陷在这轮里现形并如实记此**：游标步长那一型变异首轮判不出（请求只比一枚上限多一个字节，被跳过的恰是末字节，与随机流本就该出现的哨兵无从分辨），改成「两整段加一枚」才现形；末段复用首段那一型变异首轮为 **NO-OP**，根因是测试里段界下标写错（第二段在 `9..12` 而非 `13..16`），修好后转红。**未测项标注**：取不到熵时的两档处置不在变异面内——本机三条腿都有熵源，降级分支要的是没有 WebCrypto 的环境，而仓内没有可断言那一行 WARN 的日志捕获面。本轮实测通过的门禁：`check_api_schema_sync`、`check_api_budget`、`check_naming_conventions`、`check_doc_comments`、`check_umbrella_header`、`check_platform_macros`、`check_no_hardcoded_paths`。两腿回归与其余门禁口径同 §8.8.20 末段。**以下一段是随机面升为公共件之前的原貌**——那套 `utest_net_noncrypto_random` 已随序列退场、`noncrypto_u64()` / `noncrypto_unit()` 已由系统熵取值口顶替，现况一律以上一段为准；整段文字照旧留在此处，是为了保住「当时为什么一枚非密码学序列就够」的判断依据（以及那两处随它一起判出的口径修正）：配套两套新判据 + 两套既加例：`utest_net_noncrypto_random`（3 例：`[0, 1)` 覆盖上下端且 200 次里出现大于 `0.95` 的取值——这条同时是下面那处修正的回归口径、`noncrypto_u64()` 一千次取值互不相同、63 位与 0 位都出现过 1 即两半拼接未退化成一枚 31 位有效段）、`utest_net_http_request_id`（4 例：头名拼写、UUIDv4 形态含版本位与变体位、500 枚互不相同、形态校验拒绝大写 / 长度不足 / 版本位 1 / 变体位 `c` / 自由文本值）；`utest_net_http_client` 由 40 例增至 **48** 例（缺省补齐、关掉不补、逐请求声明原样带上、空串声明不发、绝不覆盖调用方手写的、重试环的两次尝试同一枚、重定向链的两跳同一枚、补齐后缓存表仍命中）、`utest_net_http_stream` 由 21 例增至 **23** 例（流式两例：每跳同一枚 + 逐请求声明与客户端开关）。**一处既有用例的口径澄清**：§8.8.20 那三条「分块写出的线上字节与一次写完逐字节相同」的字节比对用例（位于 `utest_net_http_client`）此前不含自动头以外的固定偏移，补齐标识会让线上字节多出 52 字节；处置是在这三例显式 `client.request_id(false)` 并注明「本判据比的是写出次序而非头部内容」，而不是把断言从「逐字节相同」放宽成「长度差恒定」——后者恰好放过了本件最想排除的那类缺陷（同一份头被写两遍）。判据非空转已四处变异自证：去掉「已含同名头则原样发出」的分支 → **只有** `send_never_overwrites_an_identifier_the_caller_wrote` 转红；把客户端开关当恒真（缺省开的补齐无条件执行）→ `send_sends_no_identifier_when_the_default_is_off` 与流式那侧同名口径一例转红，**连带那三条字节比对用例同时转红**——这正是「开关确实在改变线上字节」的第二重证据；把补齐从 `origin` 副本挪进逐尝试循环 → `every_attempt_of_a_retry_sequence_carries_one_identifier` 转红，流式两例同因转红（逐尝试那一处拿不到「这次交换的声明」，只能无条件补），关掉缺省那例与三条字节比对用例也一并转红——一处落点之所以要紧，正在于它同时是开关与声明的唯一读取处；改在 `follow()` 里逐跳重生成（复制字段时跳过标识、下一跳另取一枚）→ **只有** `every_hop_of_a_redirect_chain_carries_one_identifier` 转红。后两处是分开的变异，各自只命中自己要钉的那条事实（重试环与重定向链复制请求的入口不同），合起来才说明「一次交换一枚」不是靠某一处侥幸成立。**一处连带修正记此**：随机源收拢时实测出 `RetryPolicy` 的抖动幅度此前被腰斩——旧的 `jitter_unit()` 取高 31 位却除以 `2^32`，值域因此是 `[0, 0.5)` 而头注释承诺的幅度是 `[0, 1]`；`noncrypto_unit()` 改为除以 `2^31` 兑现契约，而 `utest_net_http_retry` 那条宽松断言（抖动后落在 `[原值, 2×原值]`）在两种实现下都成立，故它不是这处缺陷的回归口径、`utest_net_noncrypto_random` 的第一例才是。两腿回归与门禁口径同 §8.8.20 末段。

#### 8.8.28 上传 / 下载便捷面：`BodySource` 流式请求体、`MultipartWriter`、字节范围与 `Expect: 100-continue`（§12 的上传便捷面）

公共面新增：抽象类 `BodySource` 与值类型 `ByteRange` / `ContentRange`、`Request` 的五枚新旋钮（`body(BodySource &)` / `range()` / `if_range()` / `expect_continue()` 及各自只读口）、`Response::content_range()` 与 `is_partial()`（全部落既有值层头 `include/aurora/net/http.h`），加一枚新头 `include/aurora/net/http_multipart.h`（`MultipartWriter`，伞头与 `tools/check/umbrella_manifest.txt` 同批收录）。库内新增 `src/aurora/net/detail/http_body.{h,cpp}`（形态计划 + 写出泵）、`src/aurora/net/http_multipart.cpp`，并把 `net/detail/http_await.h` 扩出一枚「带窗口的读」、把 `net/detail/http_wire.{h,cpp}` 补上请求侧分块编码与 1xx 前置。落码口径：

- **体的线上形态只有一个决策点**：`detail::plan_request_body()` 判一次，`Request::render_head()`（声明侧）与 `detail::RequestBodyPump`（字节侧）各问一次拿同一份计划。之所以收成一处：头部里那句 `Content-Length` 与实际流出去的字节必须说同一件事，两处各自判一遍时任何一次改动（新增体形态、允许自报长度、源改判总长）都会让「声明五个字节却发出分块」成为可能，而那种错位对端无从报错、只能等超时或错读下一段。四条裁决：**调用方写过的字段永远优先**（`Content-Length` / `Transfer-Encoding` 只要出现就照它定，与 `Accept-Encoding`、`X-Request-Id`、条件头是同一条纪律的第五个落点）；**两枚并存即拒**（`RFC 9110 §8.6` 让转发方删长度替别人收拾报文，发起侧自己声明两枚是调用点写错，当场 `http-request-invalid` 比替它猜哪枚算数更有价值）；**零长内存体不补 `Content-Length: 0`**（「没有体」与「体长为零」在线上等价，前者不必让一条 `POST` 多出一种对端可能另有解读的写法）；**分块只由「总长未知的源」触发**（本库绝不把一条有确切长度的请求主动改写成 `chunked`——那会改变中间层的转发行为，而它不是调用方要求的事）。
- **`BodySource` 三方法，`restart()` 是重放资格的唯一判据**：`next_chunk()` 交出成功且为空即「体已发完」（不用 `optional`——「本段为空但后面还有段」在线上根本没有对应形态，留着只多一条测不到的分支）；`total_size()` 交出确切长度或 `nullopt`（后者走分块）；`restart()` 能否回到原点决定本次交换进不进重试环、重定向带不带体重发。不可回退的体被自动挡在重放之外：重放半截体等于交付一份数据损坏的请求，且这个代价在失败现场无从判定，故不为此再开一枚旋钮。接口同步、被逐段问、一次调用不得等待外部事件（它跑在续体恢复所在的那条线程，缺省即主线程），拷贝与移动一律删除——`Request` 只持引用，搬动一枚已挂上的源会让那次搬运无人知晓。
- **重放闸有三处，各自问同一句 `restart()`**：起手资格判定（`send` 与 `open_stream` 各一处：挂了不可回退的源就不进重试环）、每一次尝试真正开始之前（`attempts > 1` 时复核一遍，防「源在起手说能回退、之后改了主意」）、`follow()` 里 `307` / `308` 带体重发之前。前两处各管一件事：起手那一处是「要不要套重试环」的准入，尝试之前那一处只有在源答真后又答假时才看得见。第三处失败时新增错误码 **`http-body-not-replayable`** 交出（`domain = http`、`kind = unsupported`、`retryable = false`），而前两处不报错只是不重放——不可回退的体退出重试是资格，不是故障。
- **写出泵一段一问**：每次 `next_segment()` 至多问源要一段，内存体按 `detail::AURORA_HTTP_WRITE_CHUNK`（64 KiB，与传输层写块粒度同值）切片，源交出超上限的段则泵替它切开——分块形态切开只多几个长度行，定长形态切开不改变字节序列；不切会撞上 `StreamOptions::max_pending_bytes` 当场失败，「体不必整份进内存」这条承诺只在分段成立时兑现。分块终止块 `0\r\n\r\n` 由泵在源说结束之后补，绝不留给对端猜一条流什么时候算完。`payload_bytes()` 只数正文不含框架：上传进度回答的是「我的数据送到哪儿了」，不是「线上跑了多少字节」。
- **`Expect: 100-continue` 的等待窗口是库内置常量，不占 `Timeouts` 任何一档**（缺省关，窗口 300 ms）。开着且确有待发体时，头部写完后先等一小段：回 `1xx` 就立刻发体，到点没人应就**盲发**——后者是 `RFC 9110 §10.1.1` 明确允许的形态，且是现实里的常见路径（多数中间层压根不回 `100`）。这段等待刻意不借用本次交换的取消令牌与 `StageTimer`：令牌是连接级的，`cancel()` 会顺带掐掉这条连接，而「对端没回 100」是一条可以继续往下走的事实，不是一次取消。故 `detail::await_read_within()` 让读与窗口两路各跑各的、由一枚原子闸裁决，先到者承接结局、失者只把字节交给暂存队列绝不触碰可能已销毁的 awaiter；被放弃那次读的字节按传输层 FIFO 必然早于后续读的回调落地，故发起侧每轮先喂暂存队列再判结局，线上次序不乱。关掉时逐字节与「本功能从未存在」同型；无体的请求设了也不写 `Expect` 字段（问了也没有待发的体，只会让对端多等一个判定）。
- **装配器读的是「一条最终应答，加上它之前的信息应答」**：`100` / `102` / `103` 恒无体，收进待取队列并回到头部阶段继续读，`head()` 与 `complete()` 说的始终是最终那一条；`101 Switching Protocols` 是唯一被拒的 1xx——升级之后这条连接归谁不属 HTTP 客户端的判定，当场落 `http-protocol-error` 留给 WebSocket 切片。**该切片（§8.8.34）按原样保留了这一句判定**：握手那条腿不共用这枚装配器，而是逐段读后经 `wire::parse_response_head` 只吃头部块自身占用的字节、只认 101；「升级之后归谁」由会话句柄回答，不由 HTTP 客户端回答，装配器若改成认识 101，它的契约就得裂成两段。流水线不在本库面内（提案 §15），故一条最终应答装配完整后再收到字节即判畸形，与 `ChunkedDecoder`「终止块之后不收字节」是同一条纪律。
- **三枚协议旋钮不进 `headers()` 字段表**：`Range` / `If-Range` / `Expect` 由专用旋钮表达，只在 `render_head()` 现地补进线上字段。留在字段表之外的理由与 §8.8.19 那条同源：发起侧要据此判定线上形态、重放资格与是否先等一个 `1xx`，把这些判定的输入放进字段表就多出「读 `headers()` 以为这次没分段」的第二份真值源。`ByteRange` 三型（`between` / `from` / `suffix`，后缀型里 `last` 装的是长度而非偏移，故换算交给工厂与 `to_header_value()`）只表达一个区间——多区间的应答是 `multipart/byteranges`，本库不装配那种形态，故也不给「静默丢掉第二个区间」的口子；越界一律不裁剪（`Range: bytes=900-999` 打一条 500 字节的资源拿到 416 是协议的正确说法），形态非法（两端皆空、后缀长度为零、`last < first`）在 `render_head()` 落 `http-request-invalid`，因为那是一句要上线的话，不是一次查询。`If-Range` 只在同时设有 `range()` 时才上线。应答侧 `content_range()` 每次现解、不给 `Response` 加字段（它是纯值类型，绝大多数应答永远问不到这枚）；只认 `bytes` 单位的三种形态，字段缺失、文法不合、数字越界一律回 `nullopt` 而不报错——一条坏 `Content-Range` 附着的仍是一份要交出的应答，本层不替对端编造事实。`is_partial()` 只看状态码 `206` 而不看字段是否可解：带着坏字段的 206 仍然是「对端说了部分」这一事实，把解析失败折成「完整应答」会把它抹掉；续传落盘的调用方两枚都该问一遍。
- **带范围的请求与内存缓存之间有两道闸**：起手 `open_from_cache()` 认出 `range()` 就把键留空（`settle_cache()` 见键空即整段不收），收尾再由 `detail::is_cacheable_status()` 把 `206` 挡在可缓存死集合之外。同一 URL 的整份副本绝不能被拿来充当一个分段应答（那会把资源的前半截当成 `bytes=500-999` 的答案交出去），反向也一样。代价如实记此：范围请求一律不享缓存；且若调用方以裸 `Range` 头上行（本件认不出），前一半闸失效、后一半仍在——用 `range()` 而不是裸头是这层的约定。
- **`MultipartWriter` 是一枚 `BodySource` 实现，不是另一套体机制**：线上字节只从 `next_chunk()` 一处产出，故头部的 `Content-Type` 与实际流出去的体不可能各说一套。四条形态：文件部件只登记路径、读出发生在 `next_chunk()` 里一次至多一节写块上限（这是 `BodySource` 存在的头号理由，也是不给「先整份读进内存再交出」那条路的原因）；失败一律推迟到取字节时（追加方法返回自身引用以支撑链式写法，故不报错；部件名含 CR / LF、非法边界、边界撞进部件头或内存正文、文件打不开都在 `next_chunk()` 如实交出，`validate()` 是同一份判据的发起前检查口而非另建一套校验）；边界由库生成（旧文字此处写「取自 §8.8.27 的 `detail::noncrypto_u64()`」，**本句在此纠回**：那枚非密码学序列已退役，现在构造时经 `aurora::net::default_random_source()` 取系统熵，与重试抖动、`X-Request-Id` 同一枚进程级熵源）且可覆写，覆写值按 `RFC 2046 §5.1` 的字符集与 70 字符上限当场校验；取不到熵在这里**硬失败而非降级**（区别于抖动的「折成 0.0」）——构造时那次生成不过就把失败存进一份留待交出的错误，`validate()` 首先原样转报 `net-platform-unavailable`，覆写边界即撤销那份留档；理由是随机在这里担的是**内容正确性**：边界若与部件正文或部件头相撞，对端会把一段正文读成边界行，那是把损坏伪装成成功，比一次上传没发生更坏（§8.8.27 的「协议必需即硬失败」那一档）；`total_size()` 交出的是含每段边界行与部件头的完整线上长度，恒等于 `next_chunk()` 逐段交出之字节数之和，任一文件长度取不到就回 `nullopt` 改走分块——宁可少一句声明，也不报一个与实际写出对不上的长度。`restart()` 恒真：状态是一列可重放的部件描述加一个游标，故挂 multipart 的请求始终留在带体重放的白名单里（文件在两次尝试之间被换掉表现为下一次读取失败，而非不可重放）。文件部件不逐字节查边界相撞（那要先读完整份，与惰性读的承诺正相反），内存部件查。

工具链面：**新增错误码 `http-body-not-replayable`**（插在 `http-body-too-large` 之后，全表 132 → **133** 枚，经 `codespec/errors.toml` → `error_codes.gen.h` + `codespec/ERROR_CATALOG.md` + `aurora_api.json` 生成器刷新）；§8.8.22 的失败分型同批改口径，`net-*` / `http-*` 两族 42 → **43** 枚，新码归 `Invalid` 兜底档（**它拒的是这份体与这次重放的组合，动作在调用点的体形态里而不在网络上**），`utest_net_http` 的逐码期望表加一行、完整性闸从 42 收到 43。`BodySource` 是抽象类、`ByteRange` / `ContentRange` / `RequestBodyPlan` 是结构体或库内类型，均不进 `tools/include/known_enums.h`、不进 `enums` 段；`RequestBodyFraming` 是库内枚举同样不登记。伞头与 `tools/check/umbrella_manifest.txt` 各多一行（`net/http_multipart.h`）。配套判据：新增 `utest_net_http_body`（10 例：形态计划的四条裁决 + 泵的分段、终止块、超大段切分、`payload_bytes()` 口径）、`utest_net_http_multipart`（11 例：部件头文法、惰性文件读、边界生成与覆写、`validate()` 拒的六种形态、`apply_to()` 只动两枚、`total_size()` 与线上长度逐值相符）、`utest_net_http_await`（13 例：带窗口的读三型——字节先到 / 窗口先到 / 失败，失者字节不丢、对端提前关写向归 `WaitElapsed`）；既加例——`utest_net_http_wire` 由 12 例增至 **16** 例（请求侧分块编码的三种形态与终止块、1xx 前置与 `101` 拒），`utest_net_http` 由 13 例增至 **21** 例（三枚旋钮的线上补写、`ByteRange` 三型与非法形态、`ContentRange` 解析的六型分岔、逐码分型表），`utest_net_http_client` 由 48 例增至 **60** 例（三种体形态上线、expect 窗口三条腿、重放闸三处、`Range` 与缓存的两道闸、流式体未知总长走分块帧），`utest_net_http_stream` 由 23 例增至 **28** 例（同口径的流式腿 + 整份答案落在窗口里时宿主照收）。判据非空转已七处变异自证：① 摘掉起手闸的 `range()` 判据 → `a_range_request_neither_reads_nor_writes_the_table` 转红；② 把 `206` 放进 `is_cacheable_status()` 的可缓存集合 → `a_partial_answer_never_enters_the_table`（裸 `Range` 头写法，专为此半闸而设）转红——这两条合起来记明「206 不进表」是两道闸共同挡住的，摘任一半另一半仍成立，故单点变异各自只证明自己那一半；③ 摘掉 `open_stream` 交付循环的 `|| carried`（探测段已把装配器置 `complete` 的那条路）→ `stream_delivers_an_answer_that_arrived_inside_the_expect_window` 转红，宿主连 `on_head` 都收不到；④ 摘掉「尝试 > 1 之前复核 `restart()`」→ `a_source_that_changes_its_mind_about_rewinding_stops_the_retry_loop` 转红（该用例的源起手答真、第二次答假，故只有这一处看得见，起手闸无法替代）；⑤ 把「总长未知的源」改判定长 → 横跨计划、泵、渲染与两条发起路共 7 例转红（`utest_net_http_body` 3 例 + `utest_net_http` / `utest_net_http_multipart` / `utest_net_http_client` / `utest_net_http_stream` 各 1 例）；⑥ 摘掉 `MultipartWriter` 的「内存部件正文含边界即拒」→ `bad_forms_are_refused_before_a_single_byte_leaves` 与 `a_rewritten_boundary_revalidates_the_form` 转红；⑦ 把 `Expect` 的等待窗口由 300 ms 改 0 ms（等价于「不等闸门、写完头部就盲发」）→ 两腿各自**只**让 `expect_continue_holds_the_body_back_when_the_peer_answers_with_a_final_status` 与 `stream_holds_the_body_back_when_the_expectation_gets_a_final_answer` 转红（体在脚本答后继续观察的那段窗口里到达并进入留档），其余 expect 用例照绿。两处 `stream_delivers_an_answer_that_arrived_inside_the_expect_window` 一类正向断言不受影响——它们断言的是「体该上线」，盲发下同样成立，故这一处证明的是负向断言真的在看着闸门。**一处测试设施侧的结论记此**：带体的对端剧本必须把整条请求读完——只读头部就回身写应答，会在仍在写体的客户端 socket 上撞出 Winsock `os_error=10054` 的间歇红灯；处置是给 `ScriptedPeer` 加 `answer_then_watch()`（一次写完整条应答后继续读到超时或 EOF），于是「体已写出」与「体仍扣着」两种事实都能在捕获到的请求全文上直接读出。**第二处设施侧结论由两腿回归实测得出（已修）**：`answer_then_watch` 原先把留档写成「脚本收摊时一次性落档」，而用例在客户端收尾之后立刻取档。Windows 腿把这件事掩盖掉（客户端收尾晚于脚本那 150 ms 读超时），Linux 回环上客户端 2 ms 就收尾、脚本还停在读超时里，取到的是**空档案**——「`Expect` 字段该上线」因此假红，更要紧的是「体不该上线」那条**恒真**：空档案里当然找不到 `abcde`，于是它测的是脚本的时序而不是实现。处置是给两套件各加一枚 `await_recorded()`（有界等到档案就位，未就位即由 `AURORA_TEST_REQUIRE` 致命暴露），三条走 `answer_then_watch` 的用例先等再取；上面第 ⑦ 处变异同时是这条「空档案恒真」缺陷的反证——修好之后负向断言读的是一份确已收摊的档案。四组构建同口径回归（本机 Win32 / MinGW 与 WSL / GCC 15 各一对，失败数四组均为 0）：`utest_net_http_await` 13 + `utest_net_http_body` 10 + `utest_net_http_multipart` 11 + `utest_net_http_wire` 16 + `utest_net_http` 21 + `utest_net_http_retry` 11 + `utest_net_http_client` 60 + `utest_net_http_stream` 28 + `utest_net_http_encoding` 逐值同过，四组构建各自复跑 `registry_integrity` 为绿。门禁口径同 §8.8.20 末段。裁决与形态来源见提案 §16 第 33 项。

#### 8.8.29 HTTP 认证：`Authenticator` 协程抽象类与 401 / 407 挑战驱动的补凭据重发（§12 的认证切片）

公共面新增：一枚新头 `include/aurora/net/http_auth.h`（伞头与 `tools/check/umbrella_manifest.txt` 同批各收录一行），落 `AuthScheme` 枚举、`AuthMechanism` / `AuthChallenge` / `AuthDecision` 三枚值类型、`Authenticator` 抽象类与两枚内置件 `BasicAuthenticator` / `BearerAuthenticator`、自由函数 `basic_credentials()`；既有类上多两枚方法（`Client::authenticator(std::shared_ptr<Authenticator>)` 与其只读口）。库内新增 `src/aurora/net/http_auth.cpp`（内置件与组串）与 `src/aurora/net/detail/http_auth_wire.{h,cpp}`（挑战文法 + 共用的 `base64_encode`），`http_client.cpp` 加 `AuthRing` / `AuthReply` / `place_auth_decision` 与三处环，`http_await.h` 的 `await_connect_via` 多一枚 `ProxyNegotiation *` 出参，`remote_connect.{h,cpp}` 把 `CONNECT` 被拒时的挑战原文与状态码带出隧道腿，`proxy_wire.cpp` 的 `make_connect_request` 接受一枚覆写凭据，`http_cache.cpp` 把凭据字段恒收进建键。落码口径：

- **形态是可继承抽象类 + 协程出口，不是凭据池**：取凭据这件事十有八九要去另一台机器换（OAuth2 的 token 端点、STS、单点登录），一次换取本身就是一次 `send`。出口若是同步返回值，就得逼调用方在回调里手搓状态机；故 `authenticate()` 返回 `CoroTask<Result<AuthDecision>>`，派生类的协程体里可以直接 `co_await` 一次换取。答复的落地形态是「一组要补进请求的字段」而不是「一枚凭据字符串」——字段名由实现方决定，本库只按挑战类型校验落位，空集合即「放弃」，不另设布尔旋钮。
- **挂载只有一级：`Client::authenticator()`**，与 `retry_policy()` 的「请求覆盖 → 客户端缺省」两级格局刻意不同。一次换取的凭据天然跨请求共享（一份 token 服务整段时间内的所有交换），而单条请求的一次性凭据早已由 `Request` 上直填 `Authorization` 覆盖；再加一枚逐请求旋钮只会多出「两处都能设、以谁为准」这类无从检查的冲突。提供方以 `shared_ptr` 持有，`Client` 的拷贝共享同一实例，故并发交换共用一个提供方——实现须自身线程安全。
- **三环次序：策略环 → 认证环 → 重试环之内层**，且**一次交换至多注入一次**。拿到 401 / 407 先问一次提供方，问到凭据就把这次尝试**原地重跑**，不消耗 `RetryPolicy::attempts` 名额（那枚旋钮管的是「服务暂时不行，再打几次」，把「没带凭据」算成一次失败会让开了重试的调用方在四次尝试里永远学不会怎么带凭据）；`++attempt` 的动作刻意放在环尾。`AuthRing::asked` 一经置真就不再问第二遍：带着新凭据重跑后又吃一次 401，说明这份凭据不对，交出的就是那一份 401——挑战-重发的死循环是这一类实现最典型的故障形态。提供方自身失败（token 没换成）即把那份错误**原样上抛**，本库不拿一份注定被拒的凭据去重发。
- **只内置 `Basic` 与 `Bearer`，但扩展口完整**：`Digest` 与 `NTLM` 维持非目标（要引入哈希链与会话状态机，其正确性无法在零真实域控的条件下证明）。挑战的**原文完整交给实现方**——方案名保留对端拼写、`realm` 单列成字段（它是「这份凭据管不管用」的唯一线索）、其余参数按线上次序全带、连被拒的方法与目标 URL 一并给出，故一枚自定义 `Authenticator` 可以自己实现任何一种方案。本库放弃的是内置实现，不是扩展能力。只给 `Digest` 挑战时内置件仍被问一次，答空即原样交出那份 401。
- **代理挑战与源站挑战同一条路、以 `AuthChallenge::proxy` 区分**，答复落位由库内一枚 `AuthReply` 四态表达（`Declined` / `Origin` / `Proxy` / `Malformed`）。HTTP 代理的两条腿都进本环：`CONNECT` 被 407 拒（隧道未成，此时还没有头部可问，故该块与 `send` 里那一块地位等同）与被转发的明文请求拿回 407 都算。源站答复并回**原始请求**那份副本而不是当前那一跳——重跑与后续每一跳都从 `origin` 重新起副本，只改副本的话第二次尝试又变成裸打、缓存键也看不见这份凭据；代理答复只留在环上、**只写面向代理那一侧**，隧道里的请求绝不带它，否则代理的凭据会被送到源站。SOCKS5 不在本环内：它的子协商没有「挑战-答复」这套报文形态（只有用户名 / 密码与一枚状态字节），凭据只能预防性地给出，被拒仍落 `net-proxy-auth-required`。
- **流式路径的环只能问在交付之前**：重播资格在 `on_head` 那一次转发时就耗尽，首段字节交出去收不回来，故 `open_stream` 的两处环（源站挑战、隧道 407）都展开在协程体内、位于交付之前。三种结局各有落点：拿到凭据即掐掉本跳整次重跑；提供方拒答就往下走，那枚 401 / 407 是对端给的答案、照原版交给宿主；其余（超时 / 提供方失败 / 答复含 CR 或 LF）按错误收摊，绝不交付半份头。
- **凭据纪律三条，全部钉成用例而不是注释**：明文（`http://`）目标带 `Authorization` / `Cookie` 时，除非该主机已在 `NetPolicy::allow_cleartext_hosts` 的例外清单里，起手即落 `net-policy-violated`、一个字节都不写出（那一维的判据属 §8.8.26，本切片把它补成可执行形态）；重定向换了 origin（方案 / 主机 / 有效端口任一不同）时这两枚字段**剥掉不带**（`RFC 9110 §15.4.4`）；缓存条目**恒把凭据收进建键**（`AURORA_CREDENTIAL_VARY_FIELDS`，与应答有没有写 `Vary` 无关，且对端已点名同一枚时不重复收），缺省也算一种值（空串）——于是「带凭据取回的副本」与「裸打取回的副本」互不可见，同一份凭据则恒读到自己的副本。
- **文法层三条口径 + 一枚长度上限**：解析失败即**丢弃那一条方案而不报错**（畸形挑战的正确处置是「内置件没得选、答空、把对端说的那份 401 原样交出」，不是把一次本可如实交付的交换折成错误，调用方永远拿到一份结构合法的列表）；同名头**不折叠**，`values()` 保序逐条各成一枚方案（多方案协商时线上次序是唯一的偏好信号）；参数键归 ASCII 小写（`qop` 与 `QOP` 是同一枚参数），值一律不动——`realm` 是给人看的字符串，改一个字节就换了一个域。字段值读取上限 `AURORA_FIELD_MAX_BYTES = 8 KiB`，超出按不可解析处置：一条挑战只需方案名加几枚参数，8 KiB 已容下现实里最啰嗦的域控，不设上限则让一个持续发字节的对端把解析产物撑大，那是拒绝服务而非兼容性。`base64` 也住这一层：本库只有两处用户（`CONNECT` 的预防性 `Proxy-Authorization` 与 `Authorization: Basic`），而 `RFC 7617 §2.1` 的 UTF-8 组串纪律必须由同一处执行，否则两条腿上的 Basic 会编出不一致的字节。
- **答复里的 CR / LF 在字节上线之前拒**：字段名或值带 CR / LF 即 `AuthReply::Malformed`，三处环各自当场落 `http-request-invalid` 而不交给 `render_head()`——带着换行写出去的就是两条字段乃至一条请求行，那是把「对端要凭据」变成「对端可以借这只手往这条连接里塞话」。
- **协程出口的推进节奏与内置件的零开销**：`CoroTask` 不是 awaitable（`state/coroutine.h`：promise 永不首挂也不终挂，结果只经 `is_done()` / `result()` 轮询），故发起侧以宿主对外层任务同一套轮询节奏推进这一环——`AURORA_AUTH_POLL_INTERVAL` 5 ms、上限 `AURORA_AUTH_POLL_CEILING` 5000 次，两次轮询之间让出协程，`Timeouts` 各档与取消令牌照常生效；内置件从不挂起，调用点当场即已完成，一次轮询都不多花。**引用的存活期契约**（规范性，公共头写明）：挑战存在**交换作用域**上而不是问答那一块的临时量里，兜的是「提供方在挂起中被本环放弃、它那帧仍引用着这份事实」；实现方若要在 `co_await` 之后继续读挑战，必须先把所需字段复制进自己的局部量。

工具链面：**无新增错误码**（全表仍 133 枚，`codespec/errors.toml` 零改动），复用既有 `http-request-invalid` / `net-policy-violated` / `net-proxy-auth-required`。新增公共枚举 `AuthScheme` 登记进 `tools/include/known_enums.h` 的网络段，`tests/integration/itest_known_enums.cpp` 的编译期锚点同步引用 `AuthScheme::Unsupported`，`aurora_api.json` 随之多 8 行（`enums` 段那一块）；`AuthMechanism` / `AuthChallenge` / `AuthDecision` 是结构体、`Authenticator` 是抽象类，按既有口径不进登记表。`AuthReply` 与文法层常量都是库内形态，同样不登记。判据：新增 `utest_net_http_auth_wire`（10 例：方案名折叠与原文并存、`realm` 提出而其余参数保原文、quoted-string 里的逗号不是分隔符与反转义、参数表断裂只损失尾段、引号未闭合使整条不可解析、没有方案令牌即不可解析、8 KiB 上限恰在越界处生效、多条字段值按线上次序成多枚方案、`RFC 4648` 向量逐长度对齐、UTF-8 高位字节与内嵌 `NUL` 逐字节相同）、`utest_net_http_auth`（10 例：`mechanism()` 只命中点名档位、`parameter()` 两侧折叠且不含 `realm`、空集合是唯一放弃方式、`basic_credentials()` 先连串后编码且走 UTF-8、内置件只答被点名的方案、凭据字段跟随提问者、`Bearer` 令牌原样上线、内置件从不挂起、派生件可在协程体里 `co_await` 一次换取、换取失败时提供方错误原样上抛）。既加例——`utest_net_http_client` 由 60 例增至 **69** 例（补问与重跑、至多一次、拒答交出对端原话、提供方失败即结局、`Digest` 挑战仍被问一次、CRLF 答复在线下拒、跨 origin 剥离、带凭据与裸打的缓存互不可见、`attempts` 名额不被认证消耗）、`utest_net_http_stream` 由 28 例增至 **30** 例（流式在交付前答源站挑战、拒答时那枚 401 照原版交给宿主）、`utest_net_http_proxy` 由 11 例增至 **14** 例（被转发的 407 答在 `Proxy-Authorization`、经代理的源站挑战答在 `Authorization`、`CONNECT` 被 407 拒后带凭据重发）。判据非空转已十二处变异自证：A 摘掉物化路径的整环 → send 答复 / 至多一次 / 拒答 / 提供方失败 / CRLF 共 5 例转红；B 摘掉「问过即不再问」闸门 → runner 以 `0xC0000005` 中止而非一条干净的红，成因是无界的挑战-重发循环，**如实记为变异体自身产物**（先确认还原后的实现 68 例全绿，再判定这一处不是被测对象的缺陷——它反而是那条死循环禁令的反证）；C 把拒答改成报错 → **只有** `a_declined_challenge_delivers_the_peers_own_401` 转红；D 把提供方的错误换成库自己编的那份 → 只有 `a_provider_failure_ends_the_exchange` 转红；E 把 CRLF 判据降级成拒答 → 只有 `a_credential_with_a_control_byte_is_refused_before_the_wire` 转红；F 把 `++attempt` 挪到认证环之前（即让补凭据吃掉一次名额）→ 目标用例转红，且连带两枚既有重试口径用例转红；G 摘掉跨 origin 剥离 → 只有 `a_cross_origin_redirect_strips_the_credential_fields` 转红；H 缓存建键「永不收凭据」→ 只有 `two_credentials_never_read_each_others_cache_entry` 转红，而「凭据缺省就不收」这一半**起初存活**——它暴露出「缺省也算一种值」这条承诺没有判据，补 `a_bare_copy_is_not_readable_by_a_credentialed_request` 之后同一处变异才被这一例杀掉；I 把 `auth_credential_field` 塌成恒 `Authorization` → `a_forwarded_407_is_answered_on_proxy_authorization` 与 `a_tunnel_refused_with_407_reissues_connect_with_the_credential` 转红；J 摘掉流式环 → 只有 `stream_answers_a_source_challenge_before_the_head_is_handed` 转红；K 把流式拒答改成报错 → 只有 `a_declined_challenge_streams_the_peers_own_401` 转红；L 摘掉隧道 407 那一支 → 只有那一枚隧道用例转红。两处「只有」值得记下：环的三处落点各自只证明自己那一条，合起来才说明「一次交换至多注入一次」不是靠某一处侥幸成立。本机 Windows（MinGW，Schannel 系统栈）腿五套件 10 + 10 + 69 + 30 + 14 **一例不跳、全通过**，`itest_known_enums` 4 例全通过；四组构建（本机 Win32 / MinGW 与 WSL / GCC 15 各一对）与 TLS 那条腿的三腿复跑见下段。裁决与形态来源见提案 §16 第 34 项。

回归：四组构建同口径复跑，**失败数四组均为 0**。`utest_net_http_auth` 10 + `utest_net_http_auth_wire` 10 + `utest_net_http_client` 69 + `utest_net_http_stream` 30 + `utest_net_http_proxy` 14 逐值同过且一例不跳。TLS 那条腿四棵树复跑见 §8.8.18 末段（Windows 19 + 4 跳 / OpenSSL 22 + 1 跳 / mbedTLS 21 + 2 跳 / 无 provider 4 + 19 跳）。工具链门禁本机逐项为绿：`check_api_schema_sync`（先跑 `--target aurora_api_json`，产物只多出 `AuthScheme` 那 8 行）、`check_naming_conventions`、`check_api_budget`、`check_doc_comments`、`check_codespec_xref`、`check_code_doc_sync`、`check_change_proposals`、`check_umbrella_header`、`check_core_layer_boundary`、`check_arch_module_map`、`check_platform_macros`、`check_no_cjk_literals`、`check_no_hardcoded_paths`、`check_test_temp_hygiene`、`check_manual_test_format`、`check_version_consistency`、`check_agents_size`、`check_nolint_layout`；`itest_known_enums` 4 例全通过。两处格式侧的结论记此，因为它们改写了本仓「注释形态」的一条口径：`check_doc_comments` 的 DOC-R3 / DOC-R5 **不认多行续写的 `///<` 尾注**（第二行起被判成孤立 `///` 块），故公共头与库内文件里凡成员注释需要超过约一行，一律改用「上方 `///` 块 + `@brief` 起头」的形态——全仓既有公共头本来就没有一处用续写 `///<`，本切片的 `AuthMechanism::realm` / `parameters` 与 `AuthDecision::headers` 是第一个试图这么写的地方，改形后门禁为绿。

lint 侧另有两条。其一，`format-check` 逐文件本机合格（只对本次改动的行做 hunk 级格式化，13 枚上游既存漂移文件不并入本切片）；clang-tidy 按改动面 scoped 取 66 枚 TU 跑，**本轮引入的 22 条逐条清掉**——协程引用参数 6 条按既有豁免口径就地 `NOLINTNEXTLINE`（`http_client.{h,cpp}` 的 `DataSink &` 那处是本仓先例）、库内枚举 `AuthReply` 补 `std::uint8_t` 底层、`AuthRing` 两处聚合初始化改指名字段、三处 `const auto` 承接 `Result::value()` 改 `const auto &`、测试里一处 `optional::value()` 改走 `require_value`、一处 `substr` 前缀比较改 `starts_with`、一处对 `const` 变量 `std::move` 去掉、一处按值 `std::string` 形参改 `std::string_view`、一枚局部常量改 snake_case、三处无形参名的形态补名或列进豁免名单；**余下 6 条全部是既有欠账**：4 条落在本切片从未触碰的公共头（`app/os_hotkey.h` 两枚 `modernize-use-nodiscard`、`window/surface.h` 两枚 `performance-unnecessary-value-param`，经 `itest_known_enums` 包含伞头而上报），2 条是 `src/aurora/net/detail/remote_connect.cpp` 的 `bugprone-exception-escape`——把隧道那四枚文件（`remote_connect.{h,cpp}` 与 `proxy_wire.{h,cpp}`）暂存回 HEAD 再跑同一 TU，报出逐字相同的两条（行号 473 / 475，与本树的 488 / 490 恰差 15 行，正落在本轮未触碰的 `connect_by_name` 两枚回调上），据此判定非本切片引入，按「既有欠账默认不承接」处理。其二，`check_nolint_layout` 规则 1 要求指令与代码之间不得插入任何行，而 `ColumnLimit: 120` 下的 `ReflowComments` 会把超长的整行注释在 `):` 之后折行——折完那一行成了被折下来的理由文字，指令罩住的是注释而非代码，豁免**静默失效**（实测一条列出两枚 check 的指令加短理由即 122 列，被折）。故形态分两形：单枚 check 的理由留在同一行内，同列两枚 check 时理由挪到指令**上一行**做散文，且那句散文不得再抄 `NOLINT` 令牌（否则成规则 2 的意外豁免）。本切片六处豁免即按此写成两形。

#### 8.8.30 声明式交付面：一次 HTTP 交换接成 `Task` / `Resource` / `StreamResource`，取消落到套接口上（§12 的接线件）

公共面新增：一枚新头 `include/aurora/net/http_binding.h`（伞头与 `tools/check/umbrella_manifest.txt` 同批各收录一行，插在 `net/http_auth.h` 与 `net/http_client.h` 之间），落 `net::http` 命名空间下的 `Projection<T>` 别名、`StreamChunk` 值类型、`deliver<T>`（带投影）与 `deliver`（恒等）两枚重载、`bind_resource<T>` 与 `bind_resource` 两枚重载、`deliver_stream`、`image_fetcher`；实现落新增的 `src/aurora/net/http_binding.cpp`（`detail::exchange_material` 与 `deliver_stream` 的非模板部分），模板外壳与 `detail::settle_job<T>` 留在头内。既有类上多两枚带缺省值的形参（`Client::send` / `Client::open_stream` 各收一枚 `Cancellation`，旧调用点零改动）。状态层同批多出两枚订阅口：`Task<T>::on_cancel(hook)`（`state/async.h`）与 `CoroTask<T>::on_done(hook)`（`state/coroutine.h`，`void` 特化刻意不提供）。落码口径：

- **桥在 net 侧，状态层一行不动**：`state/resource.h` 的既有纪律是「不认识网络」，它只依赖 `Task<T>` 这一抽象。接线件因此住在网络侧，把交换**折算成 `Task<T>`** 交给既有的 `Resource<T>::from(producer)` 口——文件读取、进程间调用走同一扇门，这条通道没有被网络独占。`deliver<T>` 自己起一枚 `AsyncState<T>` 并复刻 `async()` 的收尾三步（写结果 → `take_for_delivery` 单点裁决 → 经投递器回投），差异只在「谁触发写入」：`async()` 由 worker 触发，这里由 `CoroTask::on_done()` 触发。这也是 `on_done` 存在的理由——`CoroTask` 的 promise 永不首挂也不终挂，帧只靠 `resume` 前进，收尾历来只有 `is_done()` 一条轮询问法，适配层没有它就得自带一枚节拍去睡每一轮。
- **取消是真的取消，且两枚 `Task` 各接一次**：`Resource::reload()` 与宿主卸载走 `Task::cancel()`，本面让那次取消经 `on_cancel` 接回 `Cancellation`，于是「不再关心结果」同时是「掐掉在途那条连接」。钩子必须挂在**两处**：`detail::exchange_material` 内层那一枚罩住恒等出口（它把交换的 `Task` 原样交给调用方），`deliver<T>` 外层那一枚罩住投影出口（取消发生在投影后的第二枚 `Task` 上，内层根本不知道它存在）。摘掉任一处都只掐一半——判据 MUT-1 同时摘两处，转红的恰是那两条「取消能到达套接口」的用例，而第三条走令牌直传的用例不受影响（它不经过 `Task::cancel()`，那条路径由 §8.8.19 的发起侧用例把关）。反过来说清本件的必要性：**没有本面时，`Resource` 装 HTTP 只是把结果丢掉，连接照跑完**。
- **会话由这次交付自持**：`Client::send` 的协程帧持有 `this`，故适配器必须把 `Client` 拷一份交给帧的收尾口持有，而不能借用调用方那一份——调用方的 `Client` 早于交换收尾就销毁是常态（临时对象、栈上客户端）。这份拷贝连同 Sink 只活到帧收尾那一刻：`on_done` 摘出即清空，于是「会话持有共享状态、共享状态又持有会话」的自持环不成立（形态判据是 `utest_coroutine.on_done_releases_its_own_capture_once_it_has_fired` 的 `use_count` 断言，本面「调用方 Client 先亡仍完成交换」一条验的是它的后果）。
- **令牌是一次交换的共享状态，故每次发送各拿一枚新的**：`bind_resource` 绑的是**作业来源**形态（`reload()` 真重发），producer 每次现造一枚 `Cancellation`；复用一枚已取消的令牌会让下一次发送起手就落 `net-cancelled`——发起侧的取消先于一切判定（策略闸、缓存表、连接一概不问），那条纪律在这里成了反向的陷阱。
- **非 2xx 不是失败，取图口是唯一例外**：物化出口把 4xx / 5xx 作为成功的 `Response` 交出，状态码归调用方在 `Projection` 里判；本面不新造「HTTP 状态错误」这件事，只有传输与协议层失败才走 `Result` 的错误侧。`image_fetcher` 反过来——**只有 2xx 给字节**，其余落 `render-image-load-failed` 且 detail 点名状态码：取图没有「非 2xx 也算成功」这条中间态，图片解码器拿到 404 的 HTML 只会报一句「不是图片」，把成因留在那儿就丢了；失败一律走错误侧而不交空字节，因为空 `vector` 与「取到一张 0 字节的图」在本口无从区分。
- **流式条目把状态码随每一条带上**：`StreamChunk{status, offset, bytes, last}` 一段一条、`offset` 单调递增（乱序或重放一眼可见），收尾恒出一条 `last` 标记且只有成功结局才有它（其 `offset` 取 `StreamOutcome::delivered_bytes`，与交付段累计一致，多一段少一段当场可见），失败只有 `StreamResource::fail()`——未提交批次丢弃、已提交数据保留，是 `state/resource.h` 的既有纪律。状态码不住在条目里的话，`Replace` 策略的流只留最新一条，读数时就问不出「这批字节来自哪一次应答」。`push` 的第二参数（`batch_bytes()` 的累计量）这里传**明文段长**、收尾标记传 0：本壳交得出的是已按 `Content-Encoding` 还原的段，线上口径留在 `StreamOutcome::wire_bytes` 不进条目，故进度读数回答的是「到手多少数据」而不是「线上跑了多少字节」（与 `payload_bytes()` 只数正文同一条纪律）。SSE 的**按记录解码**已随 §8.8.33 落到本面另一条目形态（`SseRecord` 与 `deliver_sse`，一条事件一条记录），当时不归本面的那句只余下 WebSocket 的按帧解码（仍是后续切片，见提案 §17 次序）——那半句今日兑现且**按此纠回**：落地的不是按帧而是按成形消息（`WsRecord` 与 `deliver_ws`，见 §8.8.35），且 `WsRecord` 刻意不带 `status`，与上面这两族的「状态码随每一条在场」分岔的理由也记在那一节。本面自始至终保证的是「字节到手一段就交一段」与「取消即掐」。
- **取图口的形态是结构相同的 `std::function`，不引用 widget 侧别名**：`image_fetcher()` 返回 `std::function<Task<vector<uint8_t>>(string_view)>`，与 `aurora::ImageFetcher`（声明于 `widget/image_widget.h`）逐字同型而互不 include——网络层不依赖 widget 层，接线由装配根完成（`aurora::set_default_image_fetcher(net::http::image_fetcher())`）。这条边界不是注释里的承诺，由一枚 `static_assert` 在单测里把关（`the_fetcher_shape_matches_the_widget_slot_without_depending_on_it`），别名一旦改写即编译失败。

判据：新增 `utest_net_http_binding`（11 例：投影把物化应答折成值类型、非 2xx 是 `Ready` 的值而非失败、传输失败落错误侧、`reload()` 掐掉前一条请求的套接口、宿主析构即释放在途套接口、调用方 `Client` 先亡仍完成交换、流式逐段提交后恰一条收尾标记、被取消的流以失败收摊且无收尾标记、取图器在 2xx 交出字节、404 折成 `render-image-load-failed` 且 detail 带状态码、取图器形态与 widget 取图口同型）。既加例——`utest_async` 由 12 例增至 17 例（取消观察者恰触发一次、取消先于登记立即触发、观察者在锁外跑、只保留最后登记的一枚、完成与超时路径不触发它）、`utest_coroutine` 由 8 例增至 13 例（`on_done` 交出帧收尾时的值、登记时帧已收尾即触发、异常收尾交出那份错误、只保留最后登记的一枚、观察者触发后释放自己的捕获）、`utest_net_http_client` 由 69 例增至 73 例（已取消的令牌一个连接都不发起、交换中途取消以 `net-cancelled` 收尾、已取消的令牌让流式一次都不触宿主、已取消先于新鲜缓存命中）。判据非空转已六处变异自证：MUT-1 同时摘掉两枚 `on_cancel` 链接 → 恰两条「取消到达套接口」用例转红；MUT-2 流式不提交收尾标记 → 恰 `deliver_stream_commits_segments_then_one_final_marker` 转红；MUT-3 失败分支改推一条 `last` 而不 `fail()` → 恰 `a_cancelled_stream_fails_without_a_final_marker` 转红；MUT-4 摘掉取图器的状态闸 → 恰 404 那例转红；MUT-5 在恒等投影里注入「≥400 折成错误」→ 恰「非 2xx 是 Ready」那例转红；**MUT-6 是一处如实记录的空转**——把会话自持改成「函数返回即放手」（`session.reset()`），11 例全绿：那是悬垂访问（未定义行为），本机这次恰好读到还没被复用的内存，故这一例**不是**自持形态的判据，它的价值只在崩溃回归；ownership 的承重证据是 `utest_coroutine` 那枚 `use_count` 断言。另记一条方法论：MUT-6 的第一次改写编译失败（`'session' is not captured`），ninja 链接失败**不删除旧产物**，紧随其后的那次运行跑的是上一轮 MUT-5 的二进制——红的是 MUT-5 那条用例，靠红的身份才认出用了陈旧构建；变异自证每次都要先确认编译成功再判读结果。

真机侧：新增 `examples/demos/demo_net_http.cpp`（本面第一枚 demo，进程内回环桩、全程不出站），三态逐支与「`reload()` 的掐连接」由 `codespec/manual-test/23-net.md` TC-NET-007 承载；本切片把该文档 §1.1 的覆盖口径从「只收必须出站的判据」扩为两类（出站类 + 必须有宿主帧循环参与类），取舍理由与裁决文字写在该节。demo 实测另暴露一条**不属本面的时序事实**：对端应答到调用方读数落地间隔数秒，成因是 `Application` 帧循环对回投任务的唤醒与排水节奏（`app` 层既有行为），非网络侧判据，已在 TC-NET-007 记为「本用例只核对形态，不比对时刻」并给出真正的失锁判据（间隔变成「直到下一次输入才落地」才算缺陷）。

工具链面：**无新增错误码**（全表仍 133 枚，复用 `net-cancelled` / `async-timeout` / `runtime-async-exception` / `render-image-load-failed`）、**无新增公共枚举**（`StreamChunk` 是结构体、`Projection` 是别名、`image_fetcher` 返回 `std::function`，都不进 `tools/include/known_enums.h`），`aurora_api.json` 零差异（`check_api_schema_sync` 与 `check_api_budget` 复核为绿）。两枚新订阅口是 `state/` 的方法增量，`check_naming_conventions` / `check_doc_comments` 同批为绿。裁决与形态来源见提案 §16 第 35 项，状态层侧的取消口径补充见 [`02-state.md`](02-state.md) §5.1 / §5.4。

#### 8.8.31 会话治理：连接池挂 `Client`、`Session` 身份层与 Cookie Jar（§12「分段超时与连接池治理」「Cookie」条）

公共面新增：值层 `net/http.h` 多出 `PoolOptions{enabled, max_connections_per_host, idle_timeout, max_age}`（缺省 `false / 6 / 30s / 5min`，结构体不进 `known_enums.h` 也不进 `enums` 段）与 `Client::pool([PoolOptions])` 两枚方法；新公共头 `include/aurora/net/http_session.h` 的 `Session`（伞头与 `tools/check/umbrella_manifest.txt` 同批收录一行），实现落 `src/aurora/net/http_session.cpp`。池与 Jar 的内核全落 `src/aurora/net/detail/http_pool.{h,cpp}` 与 `http_cookie_jar.{h,cpp}`（命名空间 `aurora::net::detail`，不进伞头、不占公共 API 预算）。落码口径（裁决全文见提案 §16 第 36 项）：

- **池住 `Client`、缺省关，`Session` 只做身份层**：池以 `shared_ptr` 挂 `Client`（与缓存表 `cache_` 同格局），`PoolOptions{}` 缺省不启用 ⇒ 裸 `Client` 的「一次 `send` = 一条连接」逐字不变。`Session` 持一枚 Cookie Jar 并经 friend 接缝装进自持的 `Client`——公共面没有第二个装 Jar 的口，裸 `Client` 不收不发 Cookie（拷贝共享池但不共享身份，避免「两个调用方隐式共用一个登录态」）。
- **复用资格五判据、缺一即当场关闭**：上一条消息完整读完、无 leftover 未归属、对端未发 `Connection: close`、分帧非 `UntilClose`、HTTP/1.1（版本取自状态行，`ResponseHead` 随本切片多出 `version_minor`）。前两判据由装配器回答——**装配器加一枚缺省关闭的 leftover 容忍模式**（`ResponseAssembler` / `ChunkedDecoder` 的构造参数），开启时「完整之后又到的字节」不再判畸形而是存进 leftover 交调用方裁决；池开启才开容忍模式，裸 `Client` 的线上行为与池从未存在时逐字节相同。「读过头把上一条的尾巴喂给下一条」在复用层不可能发生：富余非空即放弃复用、当场关连接，本交换照常成功。
- **池键带配置代次**：键为 `(scheme, 对端主机, 端口, absolute_form, tunneled_via_proxy)` 加一枚 TLS 配置代次——`Client::tls_context()` 每次改写推进一枚拷贝共享的计数器，池条目记下入池代次、不匹配即不复用（改了信任根还坐旧连接 = 新配置静默不生效）。归还以 RAII 占用卫（`detail::HttpPoolLease`）承载：五判据在锁外判完、全过才「武装」，武装的析构回空闲表、未武装的析构关闭并让出名额，任何失败出口都恰好归还一次。
- **治理口径**：每键并发上限（在途 + 空闲合计）满时排队，等空闲连接的时间计入 `Timeouts::connect` 档，到点落 `http-timeout` 且 detail 点名「排队等不到」而非「连不上」；空闲超时与最长寿命（`born` 随连接在池循环里传递，复用不重置寿命钟）在每次取用/归还时顺手淘汰，代次不匹配的空闲条目同批让出名额；关掉开关即清空空闲表。**陈旧连接（对端在空闲期关掉）**：坐上去的失败若发生在「头部未至」且方法幂等（与重试环同一白名单），同一跳换新连接重跑一次（一尝试至多一次）——非幂等不重试，重放安全与重试环同一条纪律。
- **Cookie Jar 按 `RFC 6265` 最小集**：name / value / domain / path / `Secure` / `HttpOnly` 加过期（`Expires` 与 `Max-Age` 并给时 `Max-Age` 优先）；内存、不落盘、不做 `SameSite`；`Set-Cookie` 恒不折叠；畸形整条丢弃、不给调用方造一次失败（与畸形挑战同一条处置哲学）。**`Secure` cookie 遇明文目标不发送也不存储**——存侧看交换是否走了 TLS、取侧看目标 scheme，两半各自独立于 `NetPolicy` 的明文闸（策略管「这次交换允不允许发生」，Jar 管「这份凭据上不上这条信道」）。附着点在发起侧：起手把按 `§5.4` 选择算法算出的 `Cookie` 头附到原始请求副本上（缓存键因此自动看见 Cookie——凭据字段恒参与建键，调用方自写的 `Cookie` 永远优先），`follow()` 的跨 origin 剥离照旧，**下一跳重建副本时按新目标的域重新从 Jar 取**（域匹配按主机不按端口，IP 形态主机只认全等）；应答侧逐跳把 `Set-Cookie` 存回 Jar，`open_stream` 侧对称接入。**无新增错误码**：排队超时落既有 `http-timeout`（成因进 detail），Jar 不引入新失败面。

判据：新增 `utest_net_http_session`（10 例：干净连接两条请求一条连接、开关缺省关、`Connection: close` 不回池——对端在 close 应答之后继续服务第二周期，判错时第二枚请求会坐上第一条连接、`accepts()` 停在 1、第二份剧本收不到那枚请求，`UntilClose` 不回池、leftover 富余字节不回池且本交换照常成功——同型锐化、陈旧连接被幂等方法的换新重跑救回、空闲超时淘汰、TLS 配置换代不复用、每键上限满时排队且到点落 `http-timeout` 并点名「排队」、流式路径对称复用）与 `utest_net_http_cookie`（15 例：文法侧零网络逐值——name/value 与缺省、`Max-Age` 优先序、远期 `Expires` 与已过期丢弃、非正值 `Max-Age` 丢弃、`Domain` 失配整条丢弃与父域放行、IP 形态主机只认全等、`Path` 给定与 default-path、畸形丢弃；Jar 侧——存取选择按域/路径/`Secure`、同键去重替换且保留创建时刻、过期条目写入时清除；端到端——会话两枚请求往返一枚 cookie（对端请求全文可证）、裸 `Client` 不收不发、换端口重定向按新目标域重取（cookie 的域不含端口）、缓存键看见 Jar 附着的 Cookie——附上 cookie 后同一 URL 不再命中，附上后第二次同键才命中）。判据非空转已五处变异自证：摘掉 `Connection: close` 判据 → `connection_close` 用例转红（该用例的对端在 close 应答之后**继续服务**第二周期，锐化前这条判据曾被陈旧重跑掩蔽成空转，故把对端剧本改成保活第二周期后才可杀）；摘掉 leftover 判据的 `empty` 半边 → `leftover` 用例转红（同型锐化：对端继续服务第二周期）；摘掉陈旧连接的换新重跑 → `stale` 用例转红；摘掉 Jar 取侧的 `Secure` 明文过滤 → `jar_holds` 用例转红；摘掉解析侧的 `Max-Age` 优先序 → `parse_max_age` 用例转红。

工具链面：**无新增错误码**（全表仍 133 枚）、**无新增公共枚举**（`PoolOptions` / `Session` 不进 `known_enums.h`，`HttpPoolKey` 等皆 detail），伞头与 `tools/check/umbrella_manifest.txt` 收录 `net/http_session.h`；`aurora_api.json` 零差异（生成器只管 widgets / enums 两段，`Client` 的方法增量与 `Session` 不进该文件，`check_api_schema_sync` / `check_api_budget` 复核为绿）。两条实现侧的真缺陷随判据现形并同批修掉，记此：其一，占用卫的析构归还一度无视「武装」标志，未判干净的连接（`Connection: close`、`UntilClose`、leftover 富余）也被交回空闲表，下一次取用坐上一条对端已关的连接——交换以「写被取消 / 连接被中止」失败；处置是卫把武装翻译成两种归还（武装交连接、未武装交空）。其二，收尾的「超时改道」按档号无条件覆写错误 detail，排队等不到的「排队」成因被改写成通用「connect timeout」——两条成因的排查方向不同（前者调大上限或查泄漏、后者查网络），处置是改道之后恢复排队的 detail。契约见提案  §16 第 36 项。

#### 8.8.32 wasm `fetch` 引擎：HTTP 腿经浏览器交付（§16 第 37 项、§18-6 CORS 边界）

wasm 腿没有 fd 语义，`Engine` 维持 `NullEngine`（传输能力全 false，§8.8.4 不动）；HTTP 腿是唯一例外，经浏览器 `fetch` 交付。库内新增 `src/aurora/net/detail/http_fetch.{h,cpp}`（命名空间 `aurora::net::detail`，**零新增公共头、不进伞头、不占公共 API 预算**；native 腿保留可编译的存根落点，让 fetch 腿代码在 native 构建里也参与编译防锈）。落码口径（裁决全文见提案 §16 第 37 项）：

- **接入点只有一处，协议语义零重复**：`Client::send` 的「建连并统一读写口」分支按 `detail::fetch_leg_active()` 换挂一枚 `FetchExchangeAdapter`——写（记账即成功）、带窗口读（恒交「窗口内无应答」，发起侧据此照常发体，浏览器不等 100-continue）、读（首读把整单交给浏览器 `fetch`，结局合成线上字节流逐段交出、排空交 0）三个闭包与原生传输同构；写出环 / 读环 / 装配器 / 物化 / 重定向链 / 重试环 / 认证环 / 进度闸 / Cookie 附着与收取全部与原生腿共用同一份代码。`open_stream` 零改动：`Capabilities::streaming` 恒 false，既有闸直接落 `net-platform-unavailable`（**不做悄悄一次性物化**）。流式请求体同判：整单语义没有 `BodySource` 的分段与回放落点，发起侧前置拒并点名「先物化体」。
- **重定向永不自动跟随**：fetch 以 `redirect: 'manual'` 发出，3xx 交回既有重定向链（凭据剥离、Cookie 按域重取、`max_redirects` 全部沿用原生判据）。node 腿的 3xx 头可读、链照走；**浏览器**的 manual 重定向是不透明应答（状态 0、头体皆空），桥如实落 `net-platform-unavailable` 并点名限制，绝不编造一条重定向。
- **Cookie 只经库内 Jar**：fetch init 以 `credentials: 'omit'` 发出，浏览器自带 cookie 存储不参与（身份的单一入口，与 §8.8.31 的 Jar 纪律一致）；`Set-Cookie` 经 `Headers.getSetCookie()` 尽收（平台不给就收不到）。
- **能力位按实测改判**：wasm 腿 `NullEngine::capabilities()` 改判 `custom_headers = true`（自定义请求头可经 fetch 传入，CORS 预检失败以 `net-connect-failed` 抵达——浏览器不披露成因，detail 写明「网络错误 / 预检拒绝 / DNS 失败三者不可分辨」）；`streaming` 保持 false；其余传输形态恒 false。请求头侧：连接管理与编码管理字段（`Host` / `Content-Length` / `Transfer-Encoding` / `Connection` / `Accept-Encoding`）不进 fetch init（浏览器按目标自算，forbidden header 的静默丢弃与按己值重发都不如实）；应答侧同族（含 `Content-Encoding`——浏览器已透明解码）在合成时剥除，`Content-Length` 以合成时刻的体长为准。
- **超时以浏览器侧闸承担，不伪装已设限**：`Timeouts::connect` 档折算成 `AbortController` 的截止时刻（打断即 `http-timeout`，取消经令牌钩子接同一枚闸、落 `net-cancelled`）；`total` / `read_idle` 依赖引擎 `post_after`、本腿不可用故不计时，如实记此。代理为空操作：逐跳路由以空代理环境跑同一条 `plan_route()`，策略闸（含明文闸）照常在 fetch 之前起作用。
- **无新增错误码**（全表仍 133 枚）、**无新增公共枚举**、`aurora_api.json` 零差异；原规划宏 `AURORA_NET_HTTP_FETCH` 不启用（网络栈无构建开关、公共 API 恒在，wasm 腿随平台直接启用，见 `BUILD_OPTIONS.md` §1.2）。

判据：node ≥ 18 真跑探针 `tools/verify/wasm_fetch_live_probe.cpp`（`cmake --preset wasm` 后随默认构建交付；node 编排脚本 `wasm_fetch_node_drive.mjs` 经 POST_BUILD 复制到产物旁，`node build-wasm/wasm_fetch_node_drive.mjs` 运行，退出码 0 = 全过）——相一以**真实 fetch**打编排脚本起的本地 http 服务端（只绑 `127.0.0.1`、零出站）五项：GET 往返（状态 + 体）、POST 体 echo（请求体整单抵达）、自定义头抵达服务端、manual 重定向链跟随（302 → 200 landed）、`Set-Cookie` 收进 Jar 且下一跳按目标域重附（同 Session 两跳）；相二以脚本化替身覆盖受限形态七项：能力位改判、fetch 拒绝 → `net-connect-failed`、截止打断 → `http-timeout`、不透明重定向 → `net-platform-unavailable`、流式请求体前置拒、`open_stream` 拒且宿主零调用、明文闸照常生效。十二项判据全过（退出码 0）。配套 `utest_net_http_fetch`（3 例，双腿名册对称：native 钉「腿不激活 + 存根同步结算不可用」、wasm 钉「腿激活 + 能力位」；交换行为判据在事件循环形态下无法等待 promise 结算，由 node 探针承担、不在此谎报运行判据）。判据非空转已两处变异自证：摘掉 wasm 能力位改判 → `capabilities_bits_measured` 转红；请求头剥除改为全剥 → `real_custom_header_reaches_server` 转红（其余相一判据连带红），各自还原回绿。一处宿主侧事实记此：node/undici 对「同一 tick 内嵌套发起的请求」在退出收尾上有一枚 uv_async 断言（进程级噪声，与判据无关），探针经装主线程投递器把续体推迟到新鲜宏任务避开——与真实宿主姿态同构（宿主装 poster，续体回主线程队列）。契约见提案  §16 第 37 项。

#### 8.8.33 事件流订阅：`Client::open_sse`、自带三型行终止的解析器与 `deliver_sse`（§12「SSE 续传」条、§16 第 38 项）

公共面新增：新公共头 `include/aurora/net/http_sse.h`（伞头与 `tools/check/umbrella_manifest.txt` 同批各收录一行，插在 `net/http_stream.h` 之后）落 `net::http` 命名空间的 `SseEvent`（一条事件的三枚视图）、`SseSink`（`on_open` / `on_event` / `on_comment` / `on_end` 四口抽象基类）与 `SseOutcome`（一次订阅的完成事实）三型；`Client` 多出 `open_sse(Request, SseSink&, Cancellation = {}) const -> CoroTask<Result<SseOutcome>>` 与 `sse([SseOptions])` 一对读写口；值层 `net/http.h` 多出 `SseOptions{reconnect, max_reconnects, retry_default}`（缺省 `true / 8 / 3s`）与 `Request::sse([SseOptions])` 逐请求覆盖；声明式侧 `net/http_binding.h` 多出条目类型 `SseRecord` 与入口 `deliver_sse(const Client &, Request, Cancellation = {}, StreamOptions = {}) -> StreamResource<SseRecord>`。实现落 `src/aurora/net/http_sse.cpp`（订阅环 + `ExchangeSink`）与库内 `src/aurora/net/detail/http_sse.{h,cpp}`（解析器，命名空间 `aurora::net::detail`，不进伞头、不占公共 API 预算）；回调→协程桥随批在库内 `net/detail/http_await.h` 多出 `await_coro`——`CoroTask` 本身不是 awaitable，订阅环要在一枚协程帧里 `co_await` 一次 `open_stream` 就必经这座桥。落码口径（裁决全文见提案 §16 第 38 项）：

- **订阅住在 `open_stream` 之上，不在旁边**：分帧、透明解压、重定向链、三档超时、连接池、Cookie 与策略闸全都由那条腿原样兑现，本面只加两件事——字节到行与字段的语义（库内解析器）与「重连之后还是同一次订阅」这层会话状态（续传标识、重连窗口、跨流累计量）。协议语义零重复是这一条的存在理由：事件流的线上形态就是一条永远读不完的分块应答，另起一套读环只会做出第二份分帧。
- **一次调用 = 一个订阅，不是一条交换**：`SseOutcome::exchanges` 随重连增长，`SseSink::on_open` 每条流各叫一次（那是宿主唯一能知道「流断过」的出口，状态重置与「重连中」提示只能落在这里），续传标识由库带着、调用方不接力。这是 `EventSource` 的既有语义，也是本入口相对 `open_stream` 唯一多出来的东西。
- **行终止三型自带、不复用 `net::Framer`**（这是对提案 §11「SSE 行解析与 `Framer` 共用同一实现」那句的**纠回**，旧文字保留不伪删）：`Framer` 的头注释与 §8.8.13 明写「行型只认 LF 与 CRLF，裸 CR 是普通字节，需要兼容裸 CR 的来源由上层先归一化，本层不猜」，而 SSE 的字段文法建立在「CR / CRLF / LF 三型都算」之上——共用要么让 `Framer` 接管它刻意不接的形态，要么在两层各留一份行状态。本解析器自带切行，并跨段挂住一枚尾随 CR（下一段首字节是 LF 时不另起一行，一枚终止符的两半横跨两段是常态而非边角）。
- **字段语义按规范本体逐条落地**：一条事件由空行收尾；`data` 的连接形态是「值 + 一枚 LF」且每行都加，派发时**先判缓冲是否为空、再剥末枚 LF**（次序反过来会让裸一行 `data` 不派发，宿主收不到服务端明明写过的事件）；数据缓冲为空时遇空行**不派发**、只把事件类型缓冲清回去；未以空行收尾的残留随连接收摊一起**丢弃，绝不补发**（补发等于让宿主收到一条服务端从未说完的事件）；冒号后只剥**一枚**前导空格；未知字段一律**忽略而非报错**（那是 `text/event-stream` 的向后兼容机制，本层不得替服务端作废）；含 NUL 的 `id` 整条忽略；`retry` 只认纯 ASCII 数字；流首 BOM 剥掉（含 BOM 横跨两段那种）；非法 UTF-8 序列**不改写也不报错**，按原始字节留在字段值里——事件流的字节属于载荷，charset 解码是物化路径 `Response::text()` 的事。
- **上限是本层的不变量，不开旋钮**：单行 1 MiB 越限落 `net-framer-overflow`（与分帧器同一枚码、同一句「这条流上的某帧太长」），单条事件的缓冲 4 MiB 越限落 `net-buffer-limit`。开旋钮等于把「不发疯」这件事变成调用方的责任；两枚超限都是**终止失败**，终态重复交出同一枚错误。
- **自动重连缺省开**，与 `PoolOptions` / `CacheOptions` 的「缺省关」相反且刻意：那两件改变的是**已存在**的交换何时不再发生，调用方不知道也拿得到正确结果；事件流是一条**没有结束**的流，关掉重连等于把「对端重启、网络抖一下」这一类最常见的现实变成宿主自己接的活，而 `Last-Event-ID` 恰恰只有库知道该在什么时刻带上。
- **重连窗口只有一个来源**：服务端写的 `retry:` 字段**原样采用，不封顶、不指数退避、不加抖动**——「这条流多久之后该重连」是服务端的事，它是唯一知道自己为什么断了的一方；「本库最多替宿主试几次」是本地决定，由 `max_reconnects` 收敛，不用时间旋钮拐弯表达。服务端从未写 `retry:` 才取 `retry_default` 作初值；一旦某条流写过，此后各条流都用那个值（DOM 的 `EventSource` 同口径）。`Timeouts` 三档在这里管的是**单条流**（每（重）建一条流各拿一份），不是整个订阅——一个永不结束的订阅需要的是能被取消的句柄，而不是一堵迟早会误伤长连接的总时长墙。
- **重连判据是「这条流断了」，不看 `Error::retryable`**：那枚旗位说的是「同一条请求原样重发有没有意义」（`net-recv-failed` 因此标假——读了一半的字节流不能续），而订阅问的是另一件事；按旗位筛会把「对端砸断连接」这种最常见的断流形态判成「别再试了」，自动重连就在最该生效的地方不生效。落码形态是一枚本地拒绝清单（`HttpRequestInvalid` / `NetPolicyViolated` / `NetPlatformUnavailable` / `HttpRedirectLimit` / `NetCancelled` 五枚——再来一条流拿到的还是同一个答案），余下一律按额度重连。
- **闸门当场定局的三类不符走成功侧交回、且不重连**：非 2xx、`Content-Type` 不是 `text/event-stream`（允许带参数）、两枚内置上限，都由交换宿主记成终止失败并经 `take_terminal()` 在成功结局分支里交回——`open_stream` 那一侧它们确实是「这条流交出了一个成功结局」。由此立住一条实现内不变量：`SseOutcome` 的构造点只在过闸之后可达，故 `SseOutcome::response` 恒是**最后一条建立成功的流**的头部块且不留兜底分支去编造一份头部。
- **额度用尽不新造码**：交出的还是最后一次交换那枚真实失败，只在 detail 补一句额度已尽；「对端 502」与「对端 502 且本库不再试了」的修复动作完全相同，拆开只会多一枚无人读的码。最后一次交换本身是干净收摊的那种（服务端每次都把流写完然后关掉）仍算**成功结局**，由 `SseOutcome::reconnect_exhausted` 表达「我停了，不是因为服务端说完了」。
- **起手四闸与请求侧三条口径**：取消先于一切判定（不问方法、不看能力、不调宿主任何一口，与 `send` / `open_stream` 同位置）；**方法只认 GET**，其余起手即落 `http-request-invalid` 且对端一条连接都不连——既不静默改成 GET（那会让调用方以为发出去了体），也不照发（那会打出一个本库不认识的协议）；本腿无流式能力（`Capabilities::streaming` 为假，如 wasm）直接落 `net-platform-unavailable`，**绝不退化成「物化一份应答再慢慢切行」**（那等于把一条不会结束的流等成一次也不会结束的挂死）；订阅自持的请求副本 `no_cache(true)`——`open_stream` 那侧「只读不写」的理由在这里更进一步，一次订阅要的是**此刻之后**的事件，一份新鲜的历史副本照着交付只会让宿主以为收到了新事件。请求侧另两条：`Accept` 缺省宣告 `text/event-stream` 而调用方自己写过就不动（内容协商是调用方的表达，与 `Accept-Encoding` 同纪律）；`Last-Event-ID` 只在非空时带（从未有过 `id:` 就没必要发一枚空值的头，服务端用空值 id 表达「清空续传标识」时其线上形态同样是不带）。
- **宿主契约与 `DataSink` 同判据**：`SinkFlow::Stop` 是**成功结局**而非失败（停读事实由 `SseOutcome::stopped_by_sink` 表达），且**失败结局不调 `on_end`**——流断在半途时收尾该由调用方按 `Result` 分流，库不替它假装「收完了」；`on_comment` 是心跳的观测口，缺省实现吞掉（注释行确实是「对端还活着」的硬证据，宿主想区分「没消息」与「没连接」时覆写这一口）；`SseEvent` 的三枚视图只在回调期间有效，要留用自行拷贝。
- **`deliver_sse` 的条目纪律与 `deliver_stream` 同源，条目从「一段字节」换成「一条事件」**：`SseRecord{status, index, event, data, id, last}` 一条事件一条记录、三枚文本都是自有拷贝（视图会随回调失效，落成条目必须物化，这是它与 `SseEvent` 分开的理由）、`index` 跨全部流单调递增、**状态码随每一条在场**（重连之后是另一条流、另一个状态码，而条目序列仍一条接一条；`Replace` 策略只留最新一条时不问就答不出「这条事件来自哪一次应答」）、收尾恒恰出一条 `last` 标记（其 `index` 取事件总条数、`id` 取收摊时的续传标识）且只有成功结局才有它，失败只走 `StreamResource::fail()`——未提交批次丢弃、已提交数据保留。重连不额外产生条目边界：断线前后是同一个 `index` 序列。本壳没有「够了」的判定（它只把事件落成条目），故收摊只有取消令牌一条路。

判据：新增 `utest_net_http_sse`（30 例，两层）。**解析器层 15 例**纯内存、零 socket、零时钟，逐值钉九条只有增量解析才成立的口径（三型行终止、一枚终止符横跨两段、流首 BOM 含横跨两段、多行 `data` 以 LF 连接、冒号后只剥一枚空格、未知字段忽略、空缓冲不派发且事件类型清回去、含 NUL 的 `id` 整条忽略、`retry` 只认纯 ASCII 数字、未收尾那条随收摊丢弃）加两枚内置上限与终态重复交出同一枚错误；**订阅层 15 例**走 `ScriptedPeer` 在回环上按脚本应答真实字节（全用例零真实远端、零 DNS，目标恒为数字字面量，故禁网 CI 无需豁免），验完成事实四枚数、宿主收摊是成功且恰一次 `on_end`、非 2xx 与内容类型不合格是终止失败且不重连（`accepts()` 恒 1）、干净收摊后带 `Last-Event-ID` 再接一条而第一条不带、额度用尽交出最后一次交换的真实失败并在文本里点名额度、重连窗口取服务端写过的 `retry:`（对照组：没写时用本地初值，那条窗口在预算内不到期）、取消掐在途那条流且已交付的事件不回滚也不再重连、本腿无流式能力落 `net-platform-unavailable`、缓存既不查也不写、`Accept` 的缺省宣告与「写过就不动」。其中 14 例在 wasm 腿按 `AURORA_TEST_SKIP` 登记同名分岔，`refuses_a_leg_without_streaming_semantics` 一例经 `FakeEngine` 把 `streaming` 置假、三腿同名同判据。既加例——`utest_net_http_binding` 由 11 例增至 14 例（逐条提交后恰一条收尾标记且序号与续传标识对齐、被取消的订阅以失败收摊而已提交记录保留且无收尾标记、被拒的流报失败且一条记录都没有）。本机实测：30 例全绿，三次重复 90 例全绿；接线件 14 例全绿。

判据非空转已十六处变异自证（各轮均先确认编译成功再判读，只改库内实现、不动测试）。订阅与解析层十三处：摘掉内容类型闸 → 恰 `refuses_a_plain_text_response_and_does_not_reconnect` 转红；忽略 `retry:` 字段 → `adopts_the_retry_window_the_peer_wrote`；不带 `Last-Event-ID` → `reconnects_with_the_last_event_id` 与 `clears_the_resume_token_when_the_peer_writes_an_empty_id` 两条；额度耗尽不点名 → `surfaces_the_last_failure_when_the_budget_runs_out`；绕过成功侧的终止闸 → 两条定局用例**以访问违例中止而非一条干净的红**（退出码 139，运行器日志可见「stream 1 / 2 / 3 ended, waiting 0ms before reconnecting」，证明确实按「断了」重连了，违例是本变异摧毁「`summary()` 只在过闸后可达」这条实现自述不变量的自身产物，与 §16 第 34 项那条无界循环变异同类）；无视宿主 `Stop` → 连带六条；`no_cache(true)` 改成 `false` → `neither_reads_nor_writes_the_cache`；摘掉起手方法闸 → `refuses_a_non_get_request_without_touching_the_peer`；跨段 CR 配对失效 → `accepts_all_three_line_terminators` 与 `pairs_a_crlf_split_across_two_segments_into_one_terminator`；收摊时补发半条事件 → `discards_an_event_the_peer_never_finished`；多行 `data` 不以 LF 连接 → 四条（含 `strips_one_leading_space_after_the_colon` 连带）；取消单条记录上限 → `reports_the_builtin_record_limit`；含 NUL 的 `id` 照收 → `drops_an_id_field_containing_a_nul`。接线件三处：收尾不推 `last` 标记 → `deliver_sse_commits_records_then_one_final_marker`；失败分支改推 `last` 而不 `fail()` → 该例与 `a_cancelled_subscription_fails_but_keeps_committed_records` 两条；序号不递增 → 同第一条。**两处方法论欠账随本切片补齐并记此**：其一，`no_cache` 那处第一轮**存活**，根因不在实现而在用例——表里当时没有一条能命中的副本（表空时「查」与「不查」逐字节相同），补上「先走一次普通交换把带 `max-age` 的副本存进表、再订阅同一目标」的种子腿后才单点可杀；其二，运行器崩溃一度被计数脚本读成「全绿」，判据脚本此后把非零退出码同样计为命中。另有一处**如实记录的空转**：把重连判据整行改成恒真（等于摘掉那枚本地拒绝清单）后 30 例全绿——清单里五枚码各自在更靠前的闸上就收了摊（起手方法闸、起手能力闸、循环头部与交换后的取消兜底），可达路径上没有一条用例能走到这一行，它是纵深防御而不是判据；其承重证据是上面那两条各自转红的起手闸与取消用例，本行不冒充它们。

工具链面：**无新增错误码**（全表仍 136 枚，复用 `http-protocol-error` / `net-framer-overflow` / `net-buffer-limit` / `net-cancelled` / `http-request-invalid` / `net-platform-unavailable`）、**无新增公共枚举**（`SseEvent` / `SseSink` / `SseOutcome` / `SseOptions` / `SseRecord` 是结构体与抽象类，`SinkFlow` 是 §8.8.21 既有枚举，皆不进 `tools/include/known_enums.h`），`aurora_api.json` 零差异（生成器只管 widgets / enums 两段，`Client` 与 `Request` 的方法增量不进该文件）；解析器两枚上限是库内 `inline constexpr`，公共面只经 `SseOptions` 暴露重连口径而不暴露字节上限。lint 侧按改动面 scoped 取 6 枚 TU（`src/aurora/net/http_sse.cpp`、`src/aurora/net/detail/http_sse.cpp`、`src/aurora/net/http_binding.cpp`、`src/aurora/net/http.cpp` 与 `tests/unit/utest_net_http_sse.cpp`、`tests/unit/utest_net_http_binding.cpp`），本轮引入的 21 条逐条清掉后复跑为 `blocking(>=warning): 0`：两枚文件级常量改仓内 `AURORA_` 全大写形态；四处聚合初始化（解析器出口束 ×2、事件视图、会话束）改指名字段；`SseSession` 的三枚引用成员按仓内既有形态写 `NOLINTBEGIN/NOLINTEND` 区间豁免并就地写明「会话事实即协程帧上局部量的本体」；`await_coro` 发起器的形参由依赖嵌套名 `CallbackAwaiter<T>::Sink` 改写成同一个类型的明文 `std::function<void(Result<T>)>`——那枚 `typename` 被本仓 tidy 判成冗余，换明文比留一枚假豁免诚实；`retry` 算式补 `(acc * 10) + …` 括号；测试侧按既有口径处置（形参改常量引用并去掉随之空转的 `std::move`、两枚函数内静态常量改 UPPER_CASE、可选值读取由 `value()` 改 `value_or(-1)` 让「没值」落成一眼可见的红而不是抛出、循环前 `reserve` 且 `push_back` 改 `emplace_back`、临时串相加拆成逐段 `+=`、十六进制表由 C 数组改 `string_view` 以同时消掉非常量下标告警）。本切片不落手工用例：全部判据在零出站、零真远端的 `ScriptedPeer` 与纯内存解析层成立，符合 [`manual-test/23-net.md`](../manual-test/23-net.md) §1.1 现行两类准入口径之外的形态（既不需出站也不需宿主帧循环）。契约见提案 §12「SSE 续传」条与 §16 第 38 项，§11 的「三处共用同一实现」那句按本节第三项纠回。

`format-check` 侧另记一条**门禁覆盖口径**（对本仓后续切片有效）：`tools/check/run_clang_format.py` 以 `git ls-files` 枚举待检文件，**未 `git add` 的新文件不进那一轮**——本切片首轮回写时看到的「全树 0 非合规」正是这么来的（那棵树里根本没有这五枚新文件）。提交后复跑为 1146 枚里 5 枚非合规，且 5 枚全在本切片新增面：手工对齐的 `///<` 尾注撞上 `AlignTrailingComments: false`、`BinPackParameters: true` 与 `PackConstructorInitializers: BinPack` 把参数列表和构造初始化表重折。按仓内脚本 `--fix` 收口后复跑 1146/1146、diff 0 行；同轮修掉测试侧一条 `-Wsign-compare`（记录器那枚 1 基「第几条起收摊」计数原以 `!= 0` 判、与无符号下标比较，改成与判据同源的 `> 0` 加无符号化）。结论：**格式门禁要在 `git add` 之后跑**，否则新增文件天然豁免。同轮复验的变异自证未受影响：主 12 轮 + 补充 4 轮逐条 `RED`、无 `NO-OP` / 无 `BUILD-FAIL`，还原后两套件 30 + 14 全绿。

#### 8.8.34 WebSocket 客户端：`Client::connect_websocket`、库内分帧与握手、会话句柄（§12「WebSocket 细则」条、§16 第 39 项）

公共面新增两枚头与一枚方法。其一 `include/aurora/net/random.h`：抽象类 `net::RandomSource`（唯一一口 `fill(std::span<std::byte>) -> Result<void>`，应用可自实现）与 `default_random_source()`（交出进程级系统熵源的引用）——随机面从库内升为公共件的选型、失败的两档处置与 `getentropy` 的纠回全部记在 §8.8.27，本节只记它作为 WebSocket 掩码密钥的供给方那一面。其二 `include/aurora/net/websocket.h`（命名空间 `aurora::net` 而不是 `net::http`：它说的是升级之后的字节流，不是一次 HTTP 交换）落 `WsMessageKind`（本切片唯一新增公共枚举）、`WsCloseInfo`、`WebSocketSink`（`on_message` / `on_ping` / `on_pong` / `on_closed` 四口抽象基类：前三口可任意交错、零次或多次，`on_closed` **恒恰一次**且是这条会话唯一的终态出口）、`WebSocketOptions`（子协议两枚 + 上限四枚 + 心跳两档共八枚字段）、`WsSent` 别名与 `WebSocket` 句柄（move-only，`is_open` / `subprotocol` / `send` / `send_binary` / `close` / `queued_bytes` 六口；私有构造 + 单点友元 `http::Client`，公开的装配口会让任何人递进一枚 `shared_ptr`，而那一处类型在公共头里连完整声明都没有）。`http::Client` 多出 `connect_websocket(Request, WebSocketSink&, WebSocketOptions = {}, Cancellation = {}) const -> CoroTask<Result<WebSocket>>`。两枚头同批进伞头 `include/aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt`（各插在 `net/random.h` 与 `net/transport.h` 之后）。新增错误码恰四枚（`ws-closed` / `ws-handshake-rejected` / `ws-protocol-error` / `ws-send-queue-full`，全表 136 → **140**）。库内四处：`src/aurora/net/detail/ws_frame.{h,cpp}`（分帧与编帧，纯内存）、`src/aurora/net/detail/ws_handshake.{h,cpp}`（握手头部块装配与应答判定）、`src/aurora/net/detail/ws_session.h`（会话状态与三条环体的声明，环体在 `src/aurora/net/websocket.cpp`）、发起侧那条腿在 `src/aurora/net/http_client.cpp`。落码口径（裁决全文见提案 §16 第 39 项）：

- **入口挂 `Client`、收 `Request`，与 `send` / `open_stream` / `open_sse` 同族**：按值入参加协程出口，`Url` 从 `Request` 取（`ws` / `wss` 两型 scheme 早已在 `Url::effective_port()` 与 `is_secure()` 里备好，本件一行不动 `core/`）。握手之前的全部事情——解析与竞速、代理隧道或转发、TLS 信任根、策略闸（含明文闸）、三档超时、取消令牌、链路标识、Cookie 附着与收取、连接池——由既有那条腿原样兑现，本件多出来的只有「101 之后这条连接归谁」。闲置旋钮如实点名：重定向、请求体与 `Content-Encoding` 在握手这条腿上**恒不生效**（101 不是一条会被重定向的应答，握手无体），三档超时与策略闸照常生效。
- **四枚协议字段由库写定，调用方写的同名值被覆写**：`Upgrade: websocket`、`Connection: Upgrade`（单 token）、`Sec-WebSocket-Version: 13`、`Sec-WebSocket-Key`；其余握手头（`Origin`、`Authorization`、自定义）照走 `Request::header()`，请求体与 `Content-Length` / `Transfer-Encoding` / `Content-Encoding` 三枚在渲染之前就被剥掉（小节初稿只列前两枚，落码时按 `tests/unit/utest_net_ws_handshake.cpp` 的断言补上第三枚——握手无体，声明体的编码方式同样是「对端会当成这条交换有话没说完」的噪声；旧文字留此可追）。头部块经 `wire::render_request_head` 装配，因此头部注入的两处校验（字段名非 token、值含 CR/LF）与字段次序、`Host` 补齐全部沿用 HTTP 那一条路，本层不另开一套序列化。
- **发起侧不上 `wire::ResponseAssembler`**（这是 §8.8.28 那句「`101` 是唯一被拒的 1xx」的**承接**，装配器的判定原样不改）：装配器把 101 当场判成协议违例，对一条普通交换是**正确**的，而握手要的恰恰就是那一句应答。本腿改为逐段读、经 `wire::parse_response_head` 只吃头部块自身占用的字节；头部块之后已经到手的字节属于帧流，原样交给会话先喂分帧器——一次读不会刚好停在那道边界上，丢掉那半条消息等于凭空少一条事件，把它当成「上一条消息的余货」判成畸形则是把两套协议的边界认错。装配器不改的理由写在此处免得后人「顺手统一」：让 HTTP 客户端回答「升级之后这条连接归谁」，就得把它自己的契约改成两段。
- **分帧层自建、不复用 `net::Framer`**（与 §8.8.33 对 §11 那句「三处共用同一实现」的纠回同族，旧文字保留不伪删）：`Framer` 的三型罩不住四件事叠加后的形态——长度前缀随载荷在 7 / 16 / 64 位之间变宽、掩码与解掩、FIN 与 opcode 的分片状态机、控制帧不跨分片且载荷 ≤125 字节。硬套等于把一条协议的特例写进通用件的例外分支。
- **对端帧一律不许带掩码，本端每帧现取一枚掩码密钥**：客户端发的每一帧必掩、服务端发的每一帧必不掩，收到带掩码的即 `ws-protocol-error`（`RFC 6455 §5.1` 的单向性不是「两种都行」）。掩码不是加密，它的唯一作用是让中间设备看不懂内容；密钥必须**不可预测**，故取自进程级系统熵、取不到就硬失败（回落伪随机等于「看着掩了、其实可猜」），且每帧一枚、绝不复用到下一帧。长度前缀取最小档，非最小档形态（`<126` 却写 16 位那类）判违例——那是对端在试探解析器的分歧。
- **三枚上限与提案 §18 的 `StreamOptions` 同源、队满只拒当次发送**：单帧 1 MiB、重组后整消息 4 MiB、发送队列 1 MiB 且 256 条深，四枚都可显式覆盖。越单帧与越总帧落 `ws-protocol-error`（越总帧那次的 detail 点名是重组量），队满落 `ws-send-queue-full` 且**只拒这一次发送、不断连接**——那是 §12「由调用方决定是否关闭」的字面兑现。写出侧超过单帧上限的消息由库**自动分片**（首片带真实类型、续片按序），所以单帧那枚管的是线上帧而不是消息。队列闸在**编帧之前**问「这条消息会占掉多少线上字节」（前缀档位与写帧函数取最小档的规则逐字对应，两处若分岔，闸就会放行一帧写不出去或拒掉一帧写得出去的字节数），不为判一次越限而先分配出 4 MiB。控制帧绕开队列闸：它们由协议自己触发、载荷上限 125 字节，挤进业务队列等于让一次洪泛的 ping 饿死宿主的消息。
- **心跳被动为主，且判定时一律不读时钟**：缺省**不发**主动 ping（`heartbeat_interval` 为空时一个定时器都不挂）；有值才由 `Engine::post_after` 驱动发 ping，`pong_timeout` 的到点判定折进「发出 ping → 睡窗口 → 问 pong 计数」这三步里，到点即 `ws-closed`。收到 ping **恒自动回同载荷 pong**、不给宿主否决权（不回 ping 是协议违例，把这种违例交给 UI 层决定，等于让一次界面卡顿掐断一条连接）。不读时钟是刻意的：整条心跳环只依赖引擎定时器与一枚计数，故 `FakeEngine` 的脚本化时钟能直接断言它，不需要真等。
- **句柄自持读环、move-only、析构尽力投递**：一次成功握手的产物是一条没有结束时刻的连接，协程在握手结算时就返回，此后驱动读环的是句柄内部那份会话状态——「句柄被移走」不能中断读环（移动只换持有者、不换状态对象），「句柄被拷贝」在语义上不存在（一条连接两个持有者就意味着两次关闭）。析构只向在途队列**投递**一枚 `close(1000)` 再掐断传输：不等对端回帧、不阻塞调用线程；只掐不告会让对端把这次断开记成异常断连（它的 `on_closed` 拿不到状态码），而阻塞等待回帧等于把一条网络时延挂进宿主对象的销毁路径。要拿到确定的收尾结局就显式调 `close()`。默认构造的句柄是**空的**，对空句柄调成员函数一律交出 `ws-closed` 而不是崩溃——「连接还没建成」与「连接已经没了」在同一段代码里是同一个问题。
- **一处终态出口与两条时序细节**：`settle()` 是会话唯一的收尾出口（定局、掐连接、报 `on_closed`），`on_closed` 因此恒恰一次；`detached_`（句柄已销毁）之后不再触碰那个 sink，后续帧仍被解析与判定、只是不再派发——宿主因此可以在收到最后一条消息时**就地**收摊，不必先把句柄搬到别处再等一轮。对端先说 close 时定局押到**回声写完**那一刻（现在就 `settle()` 会连带把这枚 close 与内核缓冲一起丢掉，对端只能把这次收摊记成异常断连、拿不到任何状态码），本端先说时对端那枚是回帧、收下事实即定局且 `by_peer` 交假（这次收摊是本端开启的，写成真会让宿主把自己发起的收摊读成对端踢的）。
- **令牌的分工是「管到握手结算为止」**：`connect_websocket` 那条腿在交出句柄的一刻经 `cancellation.on_cancel({})` 撤销登记。令牌说的是「这次交换别做了」，而握手成功之后这条连接已经交付给宿主，它的终止由 `close()` 与句柄析构表达；让一枚宿主可能早已丢弃的令牌去掐一条宿主正在用的会话，等于给同一份资源两个互不知情的所有者。声明式侧要收摊就把取消自己接成 `close()`（见 §8.8.35）。起手顺序与另两腿同判据：取消先于一切判定，方法只认 `GET`（不静默改成 GET，也不照发别的动词），本腿无流式能力（`Capabilities::streaming` 为假，如 wasm）起手即落 `net-platform-unavailable`，绝不拿一次物化交换冒充一条不会结束的会话。
- **`send` 与 `send_binary` 拆成两个动词**：两枚入口若同名，`send("文本")` 选中的一定是二进制那枚——数组到 `std::span<const char>` 的绑定是同一转换，比到 `std::string_view` 的用户定义转换更优，于是最自然的写法会静默发出一条**带尾零字节的二进制帧**。本库的调用方大量由 AI 生成，这类静默分岔是它们最难自证的缺陷，故把两条路拆成两个动词，让写错的人拿到一次编译错误而不是一帧线上怪字节。
- **应答侧判定只做本层那四条，且每次拒绝点名成因**：状态码非 101（带着读到的那个数）、`Upgrade` 缺失或名字不对、`Connection` 的 token 清单里没有 `upgrade`（按 token 列表读，不当子串、也不跨空白）、`Sec-WebSocket-Accept` 缺失或不等于本次 key 应得的值（比对前剥 ASCII 空白，取值本身不剥——空白是比对那一侧的事，这里剥了就会用两套口径处理同一件事）。`Sec-WebSocket-Extensions` 在场即拒并点名那枚扩展：在它之下读出的帧字节会看起来像坏帧，而不像「少了一个解码器」。子协议两型结局：未要求必选而服务端没回即无子协议继续、`subprotocol()` 回报空；要求必选而没回、或回了不在请求清单里的取值，落 `ws-handshake-rejected`，不静默降级。
- **`ws-*` 四枚的归因档同批接进三处真值源**：见 §8.8.22 的纠回条目（`Protocol` 两枚、`Unreachable` 一枚、`Invalid` 一枚），`error_class_of` 的分支、`utest_net_http` 的期望表与该节的逐码清单一起改。
- **本库唯一一枚 SHA-1 与 base64 落在这里**：`RFC 6455 §1.3` 的算例（`dGhlIHNhbXBsZSBub25jZQ==` → `s3pPLMBiTxaQ9kYGzzhZRbK+xOo=`）把两者钉成可逐字符断言的纯函数。仓内此前没有 SHA-1 的先例（TLS 腿的摘要都来自 provider），故不为此引第三方依赖：握手用的摘要不是安全原语，它只是「证明对端读到了这一枚 key」的算法。
- **熵不可得时的落点与四处取值点收拢**：`default_random_source()` 的失败原样交出 `net-platform-unavailable`、这一次动作不做（掩码与 `MultipartWriter` 的缺省边界属协议必需档；重试抖动与 `X-Request-Id` 属观测性档，降级并各记一行 WARN——分界与理由见 §8.8.27）。`src/aurora/net/detail/noncrypto_random.{h,cpp}` 那枚 Knuth MMIX 序列与其单测随本切片退场。平台腿：Windows `BCryptGenRandom`（故 `bcrypt` 从可选 TLS provider 的链接面升入 Windows 基础链接库）、POSIX 与 macOS 一律读 `/dev/urandom`（不挂 `Security` 框架——那框架今天只在 SecureTransport provider 开着时才链上，随机面不该依赖一条可选的 TLS 配置；也不用 `getentropy`，判它可得要加一枚构建探测与 `BUILD_OPTIONS.md` 登记项，换回的只是几行 `open` / `read`，这是落码时对提案那条初稿的纠回）、wasm 经 WebCrypto `crypto.getRandomValues`（单次调用超 64 KiB 会抛，故各腿内部按上限切段，「填多大都行」不押在未验证的平台上限上）。wasm 的 WebSocket 本身仍按提案 §16 第 3 项首批不做——那条腿缺的是传输，不是熵。

判据：新增五套 + 两处既加例，全部在**回环桩服务器 + 自研客户端**的闭环上成立（零出站、零真远端，目标恒为数字字面量，故禁网 CI 无需豁免）。`utest_net_random`（5 例：空请求成功且一个字节都不动、四 KiB 请求逐字节写到、跨过两枚单调用上限的长度照样填满、同一长度逐次取值互不相同、缺省源恒为同一枚进程级对象）与 `utest_net_random_draw`（5 例：`[0, 1)` 折算逐值钉住「取高 53 位除以 `2^53`」与阶梯单调、抽样覆盖十等分上下端、一千枚 64 位互不相同、高低两半都出现过 1）纯内存、三腿同名。`utest_net_ws_frame`（31 例）纯内存逐值钉分帧层：单帧即一条消息、三片按序合成一条、类型由首片决定、一字节一片仍能成形、尾随半帧等待其余、控制帧插在两片之间不断消息、无头的续片与开着消息时另起数据帧都拒、对端带掩码拒、保留位与保留 opcode 拒、分片或超 125 字节的控制帧拒、非最小长度形态拒、越单帧上限**在字节到达之前**拒、越整消息上限点名重组量、收紧单帧上限点名帧长、单帧大于消息上限时两处都点名、文本在**整条消息**上判 UTF-8、close 帧报码与原因或报「二者皆无」、坏形态的 close 帧拒、第一处违例之后的唯一结局、宿主 `Stop` 只静音消息而不静音判定、收摊时丢弃对端没说完的那条、写出的文本帧与线上字节逐字节相同、长度形式随载荷变宽、空载荷仍带四字节密钥、每帧自取一枚密钥且仍能往返、写侧拒一枚它发出去就不合法的 125 字节以上控制帧、close 载荷大端且保住原因文本、上线可取码表逐段接受、连接侧上限同样罩住控制帧、UTF-8 校验接受合法形态并指向首字节。`utest_net_ws_handshake`（18 例）零 socket 零平台头，逐值钉算例、跨块边界的 base64 填充、确定性与 key 敏感、四枚字段各写一次、体形态全剥、调用方其余字段保留、请求目标随代理形态分绝对/origin 两型、key 是十六枚取值再 base64、`http-request-invalid` 原样交出、子协议按序单列、非 101 按状态码拒、`Upgrade` 必填且大小写不敏感、`Connection` 按 token 列表读、`Accept` 必须匹配本次 key、未请求的扩展按名字拒、回选必须是提出过的、没回子协议只在「不必选」时算成功，以及每一枚拒绝点名自己的成因。`utest_net_websocket`（39 例）走 `tests/framework/ws_peer.h` 的桩服务器跑整条腿：握手面九例（四枚字段与剥体、每连接一枚新 key、非 GET 且不触对端、明文 `ws://` 未解闸即拒且不连、对端不答就关、拒绝成因点名那枚字段、`Accept` 不可证或越界、子协议两型结局、既不跟重定向也不重放、总超时、交换途中取消、本腿无流式能力）、会话面三十例（粘在升级头之后的字节交付、分片按序重组且不逐片派发、文本与二进制各归其类、发送两拍「先接受后落地」、超单帧上限自动分片成有序片段、写出之前拒非法 UTF-8、越整消息上限拒、单帧上限设零时任何载荷都拒、条数与字节两枚队列闸各一、以同载荷回答 ping 并上报、只在给了间隔时按引擎时钟发 ping、等不到 pong 的 ping、镜像对端发起的 close 并报码、本端开启收摊后不再接受发送、拒一枚上不了线的 close 帧、析构投递 close 却不报收摊、句柄在交付回调里销毁即停止派发、`Stop` 只关派发、对端不说话就走、对端不说话时点名那条半消息、读侧在字节到达前拒越限帧、读侧拒越限的重组消息、空句柄的每个成员都交 `ws-closed`、移动后源句柄为空且链路照跑、迟到的取消不掐会话）。既加例——`utest_net_http_binding` 由 14 例增至 21 例（见 §8.8.35）、`utest_coroutine` 由 13 例增至 14 例（`on_done_hands_over_a_move_only_payload`：单所有权载荷经结果槽搬走、搬后同槽再读已是空）。依赖真实套接字的用例在 wasm 腿按 `AURORA_PLATFORM_WASM` 登记 `AURORA_TEST_SKIP`（`utest_net_websocket` 37 枚、接线件那 7 枚同名分岔），纯内存的分帧、握手与随机三套照旧在 wasm 腿运行。

判据非空转已五十七轮变异自证（只改库内实现与发起侧那条腿、不动测试；每轮先确认编译成功再判读，逐轮按字节还原源文件）。**分帧层三十三轮**（`src/aurora/net/detail/ws_frame.cpp`）：保留位与保留 opcode 不再判 → `reserved_bits_and_reserved_opcodes_are_refused`；对端带掩码的帧照收 → `a_masked_frame_from_the_peer_is_refused`；分片控制帧放行 → `a_fragmented_or_oversized_control_frame_is_refused`；非最小长度形态三型各摘一枚（16 位档不审、64 位档不审、64 位高 bit 不审）→ 同一条 `non_minimal_length_forms_are_refused`；控制帧 125 字节闸摘掉 → `a_fragmented_or_oversized_control_frame_is_refused`；单帧上限不审 → `a_frame_over_the_tightened_frame_limit_names_the_frame_size`、`an_oversized_frame_is_refused_before_its_bytes_arrive`、`the_connection_frame_limit_binds_control_frames_too` 三条；重组上限在续片侧与头片侧各摘一枚 → `an_oversized_message_names_the_reassembled_amount` 与 `a_single_frame_bigger_than_the_message_limit_names_the_message_too`（两枚闸分处两条分支，各自只证明自己那条，合起来才说明「越限」在两种到达形态下都成立）；无头续片放行 → `a_continuation_without_a_head_frame_is_refused`；开着消息时另起数据帧放行 → `a_new_data_frame_while_a_message_is_open_is_refused`；文本不判 UTF-8 与逐片而非整条判 → 同为 `text_is_checked_for_utf_8_on_the_whole_message`（一枚证明「判」，一枚证明「在整条上判」）；close 载荷一枚字节、码不在上线表、原因非 UTF-8 三型放行 → 同一条 `a_malformed_close_frame_is_refused`；缺码折成 1000 → `a_close_frame_reports_code_and_reason_or_the_absence_of_one`；终态不 sticky → `the_first_protocol_violation_is_the_only_verdict_afterwards`；尾随半帧被丢 → `a_frame_delivered_one_byte_at_a_time_still_forms_one_message` 与 `a_partial_trailing_frame_waits_for_its_rest`；空载荷跳过密钥 → `an_empty_payload_still_carries_four_key_bytes`；写出侧五轮（线上掩码位不置、载荷不掩、密钥循环退化成一字节、密钥整进程只取一枚、注入的密钥被无视）→ `a_written_text_frame_matches_the_wire_byte_for_byte`、`the_length_form_grows_with_the_payload`、`each_frame_draws_its_own_key_and_still_round_trips`、`an_empty_payload_still_carries_four_key_bytes` 按各轮摘掉的那一枚择其子集转红；长度档位边界写成差一格、写侧把合法的 125 字节控制帧也拒了、写侧发出分片控制帧 → `the_writer_refuses_a_control_frame_it_would_send_illegally`（同一条例罩住写侧那三型相反的改动：太松、太紧、形态非法）；close 码改小端 → `close_frame_payload_is_big_endian_and_keeps_the_reason` 连带 `a_malformed_close_frame_is_refused`；码表剥掉私用段 → `the_close_code_table_accepts_exactly_the_published_ranges`；宿主食欲闸住 UTF-8 判定与 `Stop` 不再静音消息 → `host_stop_silences_messages_but_not_the_checks`（两枚相反的改动命中同一条例，那条例的两半各管一半）。**握手层十二轮**（`src/aurora/net/detail/ws_handshake.cpp`）：版本号不写 13 → 两例；key 字段改名 → **三十六例同转**（握手是每条会话的唯一入口，那一轮的转红面正是这件事的证据）；状态码闸摘掉 → 四例；`Upgrade` 缺失照收 → 两例；`Connection` 按子串读 → `connection_is_read_as_a_token_list_not_a_substring_or_a_gap`；扩展闸摘掉 → 三例；`Accept` 不比对与缺失照收 → 各两例；回了没提出的子协议照收 → 两例；必选子协议缺席当成成功 → 三例；体字段不剥 → 两例；key 写成常数（不取自熵源）→ `the_handshake_key_is_sixteen_drawn_bytes_in_base64` 与 `websocket_handshake_draws_a_fresh_key_for_every_connection`。**会话面八轮**（`src/aurora/net/websocket.cpp`）：写出侧 UTF-8 闸摘掉 → `websocket_refuses_non_utf8_text_before_writing_a_single_frame`；两枚队列闸各摘 → 各只让对应那一例转红；pong 不带同载荷 → `websocket_answers_a_ping_with_the_same_payload_and_reports_it`；pong 到点不判 → `websocket_reports_a_ping_that_never_got_an_pong`；句柄已销毁仍派发 → `websocket_stops_dispatching_when_the_handle_dies_inside_a_delivery` 连带析构那例；`by_peer` 恒交假 → `websocket_mirrors_a_peer_initiated_close_and_reports_the_code` 与接线件那条收尾标记例；对端先说 close 时不等回声写完即定局 → 镜像那例。**发起侧那条腿四轮**（`src/aurora/net/http_client.cpp`）：升级头之后已到手的字节丢掉 → **十一例转红**（粘在头后的那条消息与其后一切都不成立）；交权时不撤销取消钩子 → `websocket_a_late_cancellation_does_not_close_the_session`；方法闸摘掉 → 含接线件那条非 GET 起手不触对端共两例；无流式能力闸摘掉 → `websocket_handshake_refuses_a_leg_without_streaming_semantics`。随机面那十三处变异另记在 §8.8.27 的工具链面段。**首轮未转红、按同一编号第二轮转红的七轮如实记此**：分帧层首轮 33 轮里 29 轮转红，另四轮一枚记 `BUILD-FAIL`（w17）、三枚记全绿（w19 / w20 / w32），第二轮逐轮干净转红并点名用例（w17 → `a_malformed_close_frame_is_refused`、w19 → 终态 sticky 那例、w20 → 逐字节喂帧与半帧等待那两条、w32 → 宿主食欲不闸判定那例）；首轮那三枚全绿与判读口径同期才具备的「崩溃独立成档」有关（§8.8.33 记过同一枚缺陷：运行器崩溃一度被读成全绿），**本轮日志只记到「首轮未转红、次轮干净转红」这一层，不再往里追因**。发起腿 `c04` 与会话 `s07` 首轮判为 `MISS`——锚点命中数不为 1：前者的那行判定在 `open_sse` 与 `connect_websocket` 两条腿里逐字相同，后者把聚合初始化的收尾花括号算进了锚点；补上下文与换成唯一片段后各自单点转红。**`MISS` 是变异脚本的失败而不是判据的失败**：锚点命中两处意味着那次改动会同时摘掉另一条腿的闸，那种轮次不出结论，也不许靠缩小锚点蒙一次绿。**判读脚本的一处口径随本轮记此**：脚本按轮还原源文件但不在收尾时重建，于是末轮之后的二进制仍是那一轮的变异体——本轮据此在还原后重建复跑，`utest_net_websocket` 39 例逐名全绿（还原前那枚「无流式能力」用例转红正是末轮 `c04` 的变异体残留，不是实现的红灯）。

#### 8.8.35 `deliver_ws`：一条成形消息一条记录的声明式收摊（§16 第 39 项末段、§8.8.30 的按帧解码纠回）

公共面新增两处：`net/http_binding.h` 多出条目类型 `WsRecord{index, kind, payload, close_code, close_reason, by_peer, last}` 与入口 `deliver_ws(const Client &, Request, WebSocketOptions = {}, Cancellation = {}, StreamOptions = {}) -> StreamResource<WsRecord>`；`state/coroutine.h` 的 `CoroTask<T>::on_done` 观察者形参由 `const Result<T> &` 改写为 `Result<T> &`。实现落 `src/aurora/net/http_binding.cpp` 的 `detail::WsBinder`（既继承 `WebSocketSink` 又持有一枚 `StreamResource<WsRecord>`）。落码口径：

- **条目从「一段字节 / 一条事件」换成「一条成形消息」**（这是对提案 §16 第 39 项初稿那句「一条帧一条记录」的**纠回**，旧文字保留不伪删，理由在此）：分片消息在最后一片到齐之前不派发生物，所以宿主看到的条目边界**就是**协议的消息边界。按帧交付会把「一条消息的中间片」呈现成一条条独立记录，而宿主对分片没有任何可执行的语义——它要的是那句话，不是那句话的第七个字节。§8.8.30 里「当时不归本面的那句只余下 WebSocket 的按帧解码」按此兑现并纠回：落地的不是按帧，而是按消息。
- **`WsRecord` 不带 `status`**（与 `StreamChunk` / `SseRecord` 的「状态码随每一条在场」刻意分岔，不是漏了）：一次会话只有一次握手，状态码属于「这条会话建没建成」而不属于「这一条来自哪一次应答」；握手未成时**一条记录都不出**、失败只走 `StreamResource::fail()`，于是在场的那几条必然出自一条已建成的会话，`status` 只会把同一个答案重复 N 遍。`Replace` 策略只留最新一条时问得出「第几号、什么类型、载荷是什么」，问不出也不需要问状态码。
- **心跳不进记录流**：`on_ping` / `on_pong` 是观测口而不是数据口（`WebSocketSink` 把它们与 `on_message` 分开正是为此），把控制帧折成条目等于替宿主写一遍它不需要的分岔。
- **只收不发的形态**：`StreamResource` 没有出口，声明式侧不替宿主决定「要不要发东西」。要发就用 `connect_websocket()` 那条入口——这不是省事，是两种用途的形状：订阅的宿主只想把消息画到界面上，让它顺手能发东西会把「谁在控制这条会话」这件事变模糊。
- **三条收摊路、各有一种结局**：宿主取消那枚令牌（本端发起 `close(1000)`，走到对端回声或链路收尾后出 `last` 标记）、对端收摊且 close 交换干净（出 `last` 标记）、协议违例 / 传输失败 / 对端没说 close 就 EOF（落 `fail()`，不出标记）。收尾标记那条的 `index` 取「消息总条数」（与下一条本该用的序号同一枚数，多一条少一条当场可见），`close_code` / `close_reason` / `by_peer` 三枚分量只在它身上有意义。
- **本壳自己持有自己**：`deliver_stream` 与 `deliver_sse` 那两枚壳由协程帧的收尾口（`on_done`）持有，因为它们的帧活到交付结束；WebSocket 的帧在握手结算时就返回了，此后 sink 还要被会话调用很久——那份持有只能来自 sink 自身。于是 `WsBinder` 在握手成功时 `self_ = shared_from_this()`，并在会话对该 sink 的**最后一次**调用（`on_closed` 恒恰一次，见 §8.8.34）里松手；取消钩子经 `weak_from_this()` 登记，故它不成为第二个持有者。这条所有权链不是洁癖：少一次自持，宿主对象就会在会话还在跑的时候被回收，sink 成为悬空引用。**落地纠回（asan 腿实测）**：上面那句「最后一次调用」与句柄交回本壳的**先后不由本层决定**——握手那次读不必停在头部块边界上，帧流里已经抵达的字节（对端的消息连同它的 close）可以在 `start()` 那一趟里就地跑完，于是 `on_closed` 早在 `submit()` 之前就把终态落进资源；那之后再开始自持就是一笔没有终点的持有，本壳连同句柄、会话与它的传输状态成为一座环内互指的孤岛（LeakSanitizer 对这种形态只报间接泄漏、不报直接泄漏）。故自持加一枚闸：**见过终态即不再开始**，句柄随那次交接就地销毁——`detach()` 对已定局的会话只补一次幂等的 `abort_link()`，终态已经报过，不再碰 sink。
- **`on_done` 的形参改成可变引用**：观察者拿到的是**结果槽本身**，与 `~promise_type` 触发时交出的那一份同源。可拷贝载荷不受影响（照旧按 `const Result<T> &` 接就行，引用能绑上非常量），而单所有权载荷（`net::WebSocket` 句柄）只有从这里才**搬得走**——`const` 那一版下 `std::move(o.value())` 退化成调用不存在的拷贝构造，整条订阅路对这类载荷直接闭死。搬走后同槽再读即读到已搬空的值，与 `result()` 那条口径逐字同型（两处都是「一次交付只有一位持有者」）。这是 §8.8.30 那批登记的 `on_done` 形态的一处纠回，旧编号与旧文字保留。
- **令牌的接线由交付面自己完成**：`connect_websocket()` 那条腿把令牌管到握手结算为止并在交权时撤钩（§8.8.34），本壳于是在握手成功之后另接一次 `on_cancel` → `close()`。声明式侧的「不再关心」必须落到会话上，否则一条没人收摊的连接会活到宿主对象析构——那正是 §8.8.30 立这条接线件时要消灭的东西。

判据：`utest_net_http_binding` 由 14 例增至 **21** 例（逐条提交后恰一条收尾标记且序号与线上类型对齐、分片消息合成一条且保留线上类型、心跳帧不进记录流、对端拒绝升级时失败且一条记录都没有、非 GET 起手且不触对端、被取消的会话由本端收摊并落下标记、对端没说 close 就 EOF 时失败而已提交记录保留），`utest_coroutine` 由 13 例增至 **14** 例。桩服务器同 §8.8.34（回环、零出站），依赖真实套接字的七例在 wasm 腿同名 `AURORA_TEST_SKIP`。

判据非空转已四轮变异自证（只改 `src/aurora/net/http_binding.cpp` 的 `detail::WsBinder`、不动测试，逐轮按字节还原）：序号不递增 → `deliver_ws_commits_each_message_then_one_final_marker` 连带分片合并与心跳不入流那两条（序号是记录流唯一的次序证据，冻住它之后「第几条」与线上条数当场对不上）；收尾不推 `last` 标记 → 上述两条加取消那例共四条（`last` 是宿主判定「流收摊了」的唯一信号，摘掉它等于四条用例各自的收尾断言同时失去答复）；干净收摊谓词摊平成恒真 → **只让** `deliver_ws_fails_on_an_eof_without_a_close_and_keeps_records` 转红（那一例的对端不说 close 就 EOF，恒真会把这条失败结局伪装成成功并补出一条不该存在的收尾标记）；取消钩子不落到 `close()` → **只让** `a_cancelled_session_closes_from_our_side_and_lands_the_marker` 转红。两处「只让」与 §8.8.34 那批同口径：四个落点各自只证明自己那一条。**自持那一条不在变异面内、也未被断言钉住，如实记此**：把 `WsBinder` 的 `self_ = shared_from_this()` 摘掉是悬垂访问而不是一条可判定的红——未定义行为能否现形取决于分配器此刻有没有复用那块内存，与 §8.8.30 那处记为「如实的空转」的同族；本面又不同于 §8.8.30（那处另有 `utest_coroutine` 的 `use_count` 断言承担 ownership 的承重证据），这里没有等价断言，宿主对象与会话 sink 的存活关系只由代码走查与上面那段注释里的所有权链说明。故这条所有权链**标为未自证**，不冒充上面四轮变异覆盖了它；`utest_coroutine` 的 `on_done_hands_over_a_move_only_payload` 证的是「单所有权载荷只能经结果槽搬走一次」，与本条相邻而不是同一条。**那条「未自证」自本批起只余一半**：松开得太早（摘掉 `self_`）仍是悬垂访问、依旧没有可判定的红，而抱得太久（终态已报却仍自持）从此由 CI 的 asan 腿钉住——`-DAURORA_ENABLE_ASAN=ON` 下全量 ctest 见泄漏即非零退出。这枚闸的判据非空转按「先有红灯、后有修复」的顺序自证：未加闸的同一份实现在 Linux gcc ASan 树里漏 22 042 字节 / 101 枚分配、`utest_net_http_binding` 21 例里四条「对端先说 close」的用例各留一座孤岛，gdb 逐例追到 `start → settle → on_closed → submit` 的次序且 `~WsBinder` / `~WsSession` 零次命中；补上闸后同一条命令 21 例全绿、零泄漏。

工具链面：本批两切片**新增两枚公共头**（`net/random.h`、`net/websocket.h`，已进伞头与 `tools/check/umbrella_manifest.txt`）、**新增一枚公共枚举** `WsMessageKind`（登记 `tools/include/known_enums.h` 并在 `itest_known_enums` 的编译期锚点里加一行，`aurora_api.json` 的 `enums` 段随之 +1）、**新增四枚错误码**（`codespec/errors.toml` → `ERROR_CATALOG.md` 与 `error_codes.gen.h` 由生成器刷新，全表 140 枚）；`WebSocketOptions` / `WsCloseInfo` / `WsRecord` 是结构体、`WebSocketSink` / `RandomSource` 是抽象类，都不进 `known_enums.h`。`error_class_of` 的三族扩展与 `utest_net_http` 期望表 43 → 47 行见 §8.8.22。

#### 8.8.36 网络事件总线与进程级活动存储（`NetEventSink` / `ActivityOptions` / 七枚配置与查询口）

公共面新增 `include/aurora/net/http_observability.h`（命名空间 `aurora::net::http`，包含 `net/http.h`）与实现 `src/aurora/net/http_observability.cpp`；同一枚头承载本节的总线与存储面、§8.8.37 的时间线与条目值层。发起侧的记账句柄落库内 `src/aurora/net/detail/observability_trace.h`（不占公共 API、不进伞头），`include/aurora/net/observability.h` 的脱敏面见 §8.8.38。公共面新增一枚抽象消费者 `NetEventSink`（三枚虚回调皆带缺省空实现）与七枚自由函数（`subscribe_events` / `activity_options` / `set_activity_options` / `clear_network_activity` / `activity_snapshot` / `timeline_of` / `timelines_of`），加 §8.8.37 的 `http_stage_text` 与 §8.8.38 的四枚脱敏函数，共十二枚自由函数。`Client` / `Response` 零数据成员改动，公共头零 `#ifdef`。落码口径：

- **推模型的一次记账、两路消费**：边界上只有三处 emit——起手、阶段到达、收摊，三者全落在一枚协程帧内的 RAII 守卫 `ExchangeTrace` 上。守卫自己持有这次交换的原始事实，存储与总线都只是它的消费者：存储留存未呈现的原始目标，供取快照时按 `Timeline` / `InspectorJson` 两个面分别折叠；总线推的是**已按 `Timeline` 面呈现**的条目。两者共享同一次记账，故存储的容量淘汰、`clear` 与 `record=false` 都不会让总线的 begin / end 失去配对。
- **一枚进程级存储，不是每个 `Client` 一张表**：`timeline_of()` 与 Inspector 要问的是「这个进程里的这一次交换」，按 `Client` 存会让同一枚 `X-Request-Id` 在拷贝、池共享与多窗口之间出现多个答案；进程级存储又与进程级 `ExportPolicy`、进程级 Inspector 生命周期一致，不需要靠弱名册去枚举「还活着的 `Client`」。代价写在明处：进程级配置意味着一个宿主的 `record=false` 会影响同进程的其他发起方——这是「一个进程一份答案」的代价，不是缺陷。
- **`record` 缺省开，且与 `PoolOptions` / `CacheOptions` 的缺省关刻意相反**：那两件改变的是「已存在的交换何时不再发生」，本件是唯一一件「出问题当场问不出来就永久问不出来」的观测面，缺省关掉等于让「AI 可观测运行时」必须先配置才成立。`capacity` 缺省 64、钳到 `[1, 1024]`；`max_value_chars` 缺省 256、钳到 `[32, 4096]`。`record=false` **只停新记录**：已在途的条目继续走到收摊，避免配对断裂；配置切换本身不清旧记录。
- **容量淘汰一律从最旧开始，在途条目不豁免**：真实形态是「对端不收摊 + 应用持续发起」，若豁免在途，环形表会被全部换成 in-flight，随后新事实再也记不进去——观测恰好在最被需要的那一刻哑掉。被淘汰的记录只累加 `dropped`，**不伪造 end**；存储此后忽略它的真实 end，而总线仍把这枚真实 end 交给订阅者（收摊事实不因存储的取舍而消失）。缩容立即从最旧开始淘汰并累加 `dropped`；`clear_network_activity()` 丢弃全部记录（含在途）并归零 `dropped`，`truncated` 是快照期计得的数，清空后自然为 0；迟到 end 一律忽略，不复活、不补造。
- **订阅口收 `weak_ptr`，宿主放手即自动退订**：不必另设注销 API，也不会出现「总线里挂着一枚已析构消费者」这种要靠开发伦理避免的形态。每次发射先在锁内清掉全部失效弱引用、再取一份强引用名单，回调一律在锁外调用；空名单时发射只是一次名单快照后返回。`subscribe_events` 收到已失效的弱引用不登记、不崩。
- **线程口径**：`Client` 可拷贝、可并发发起，`send` 的续体恒回主线程，但协程体的前半段可能在发起线程上就地执行，故 `NetEventSink` 的三枚回调**可能来自发起线程，也可能来自主线程调度器，且不同交换之间可以并发**。总线只在订阅 / 发射 / 记录更新时持锁，**持锁只做名单与记录的存取，回调与呈现一律在锁外**；`NetEventSink` 与 `ExportPolicy` 的实现必须自己线程安全。回调收到的 `entry` 指向一枚仅在本次调用期间有效的副本，需要留存请复制；回调必须快、不得抛、不得做 I/O、不得重入 net——`noexcept` 是契约，抛异常即终止进程。
- **三枚回调都是缺省空实现**：照 OkHttp `EventListener` 的形态，宿主只覆盖关心的那一枚；「没人听」不是一个什么都不做的 `std::function`，而是总线名单为空。
- **守卫的收摊恰一次**：构造即发布 begin；`mark()` 发布阶段并就地更新存储；`finish()` 发布 end 且重复调用无副作用；未收摊即析构的守卫发布**一枚** `abandoned=true` 的 end，且析构体内吞掉呈现与回调的异常，绝不把异常带出发起侧。正常完成、失败、取消三条路径都走 `finish()`（取消的结局是 `net-cancelled` 且 `abandoned=false`），只有「协程帧在收摊前被销毁」才落 `abandoned=true`，且**不伪造错误码**。
- **打标前后的拒绝与交付分三档**：取消与非法重试策略发生在起手之前，不建记录、不发射；策略闸 / 能力闸 / 不可重放判定发生在起手之后，有记录、零 mark、`failed_stage=nullopt`；交换钩子面上的本地收场（链拒绝、钩子后取消、闸 #2 拒绝、短路携错）与第二档同形态，钩子改写也不改变「起手已打标」这一时点。新鲜缓存命中记 `from_cache=true`、零 mark、`sent=0`、`received` 为交付体字节；钩子短路成功是第三档的交付侧（见 §8.8.40 的 `record_hook_delivery`）——零 mark、`from_cache=false`、有状态码、无错误码；陈旧副本的 304 重验证是一次真实线上交换，`from_cache=false`。
- **Release 裁切的是机制，不是契约**：`AURORA_ENABLE_DEBUG` 关时总线、存储与三处 emit 点一并从编译面消失，`activity_snapshot()` 回 `{available:false, reason}`（`reason` 逐字为 `network activity is unavailable: AURORA_ENABLE_DEBUG is off (store, bus and emit points are not compiled in)`）、`timeline_of()` 回 `nullopt`、`timelines_of()` 回空数组、`subscribe_events()` 为 no-op、`activity_options()` 回缺省值、`set_activity_options()` / `clear_network_activity()` 为 no-op；公共类型布局不随宏变化。脱敏 helper 与策略**不**随宏裁切（§8.8.38），Release 的 Inspector 树导出仍受保护。

判据：新增 `utest_net_observability`（13 例，每例前后把进程级存储与策略清回缺省）。存储与总线面：`lifecycle_pairs_begin_marks_and_end`（一次完整交换的条目与时间线逐值、两枚订阅者收到的 begin / stage / end 计数相等、已收摊句柄析构不补发）、`abandoned_trace_ends_once_without_fake_error`、`bus_notifies_every_subscriber_and_detaches_on_death`（两枚订阅者同收、其一析构后另一照收、空弱引用不崩不登记）、`capacity_evicts_oldest_including_in_flight`（最旧的在途被淘汰、`dropped=1`、新条目仍能进表、被淘汰者真实收摊时存储不复活而总线仍收到、`clear` 归零后迟到 end 被忽略）、`shrink_and_record_switch_follow_the_table`（缩容立即淘汰并累加 `dropped`、`record=false` 后新交换零记录、恢复后重新记）、`bounded_budget_replaces_targets_and_caps_presentation`（超限原始目标存占位符且原值前若干字节不出现、呈现值超限按上限截断、`truncated` 计一次）、`snapshot_surface_changes_presentation`（同一条记录在 `Timeline` 与 `InspectorJson` 两面呈不同折叠）。`activity_surface_follows_build_flavour` 以 `#ifndef AURORA_ENABLE_DEBUG` 断言 Release 的确定形态（unavailable + 非空 reason + 空表 + `nullopt` + 空数组 + 缺省配置），`#else` 断言可用；两种构建同名用例。

判据非空转已两轮变异自证（只改实现、不动测试，逐轮按字节还原源文件并确认编译成功）：把 `publish_begin` 的 `if (store.options.record)` 改成恒真 → **只让** `shrink_and_record_switch_follow_the_table` 转红（12/13）；把容量淘汰的在途豁免加回去（`!front().in_flight` 才淘汰）→ **只让** `capacity_evicts_oldest_including_in_flight` 转红（12/13）。两处「只让」各自证明自己那一条，不互相冒充。

#### 8.8.37 请求时间线与活动条目（`HttpStage` / `StageMark` / `HttpRequestTimeline`）

本节记 §8.8.36 那枚头里的值层：公共枚举 `HttpStage` 与 `http_stage_text()`，结构体 `StageMark` / `HttpRequestTimeline` / `HttpActivityEntry` / `ActivitySnapshot`。阶段划分**不新造**——埋点只加在既有三档与建连出口上，「到点记一笔」；语义按真实控制流定死：

| 阶段 | 到达点 | 缺席 / 边界 |
|:---|:---|:---|
| `Connect` | TCP（或代理隧道）建立 | 含 DNS 解析与双栈竞速；DNS 失败记本阶段，`error_class = Dns` |
| `TlsHandshake` | TLS 握手完成 | 明文目标与复用连接不出现 |
| `ConnectionAcquired` | 传输就绪 | 新连接在 Connect / TLS 之后；复用连接的首枚 mark（offset 从 0 起） |
| `RequestSent` | 头与体全部交给传输层 | 流式体以最后一笔写入为界 |
| `FirstByte` | 读到应答头首字节 | 重定向跳也标；握手失败则无 |
| `BodyDone` | 最终一跳的线上体读完 | 中间重定向跳、`sink` 主动停读、WebSocket 握手不标 |

落码口径：

- **不设 `Dns` 阶段**：DNS 解析发生在全库唯一建连出口 `detail::await_connect_via` 内部（解析器 → 双栈竞速 → 建连，代理隧道也在同一出口内），HTTP 层拿不到独立的 DNS 边界。把「解析完成」硬铸成一枚阶段等于让阶段表记录一件观测点看不见的事；DNS 失败仍是可区分的——`error_class` 落 `Dns`、`failed_stage` 落 `Connect`。这条与网络栈提案 §13 的「DNS / connect」措辞冲突，按 §16 追加裁决记此。
- **`StageMark` 只留 `{stage, offset}`，不带字节数**：把「截至本阶段累计」与「本阶段增量」混进一枚字段，消费者无法判断该做差还是直接读；字节事实在条目的 `sent` / `received` 上已有唯一位置。偏移一律取自 `std::chrono::steady_clock`、单位微秒——墙钟会被 NTP 校时推着走，拿它做差值会得出负数或突跳；毫秒会把池化复用与本地回环那类亚毫秒交换整片量化成 0，而它们恰是性能排障最常问的那一段。`http_stage_text()` 交出稳定小写令牌（`connect` / `tls_handshake` / `connection_acquired` / `request_sent` / `first_byte` / `body_done`），跨进程只认这枚文本。
- **序标三枚**：`exchange_id` 进程内唯一、递增，是配对与排序的主键（从 1 起，进程生命周期内不回收）；`hop` 是重定向跳序号（0 起）；`pass` 是物理尝试序号（0 起，重试与凭据重放都递增）。凭据重放复用重试环的 `attempt` 配额，**不能**拿配额当尝试序号，否则「第几次物理往来」在认证重放里会重复；`pass` 独立计数，`hop` 只在一次尝试内部随 3xx 递增。
- **`timeline_of()` 取同一 `request_id` 下 `exchange_id` 最大的一跳（含在途）**：同一条逻辑请求的每一跳都记，最新一跳是「此刻它在哪」的答案；`timelines_of()` 按 `exchange_id` 升序交全部。空 `request_id` 或未知 id 分别回 `nullopt` / 空数组。`X-Request-Id` 被调用方显式关掉或熵不可得时，条目仍在、`request_id` 为空，只能从 `/api/network` 看见、不能被 `/api/network/request` 寻址——库不替调用方伪造标识。
- **失败归因复用既有纯函数 `error_class_of()`**：`error_class` 用 `std::optional`——成功 2xx 为空，≥400 为 `Status`（`error_class_of_status()`），传输失败为对应档。`failed_stage` 是**失败时正在进行的阶段**：守卫在进入每个阶段时记下当前阶段、失败收摊时读取；建连之外的本地拒绝（策略闸、能力闸、不可重放判定）在阶段开始前就失败，故为 `nullopt`。`status` 是「已收到应答头则为其状态码」——200 的体在中途断了仍是 200 + `net-recv-failed`，不是 0；只有根本没收到应答头才是 0。
- **覆盖面由不变量决定**：一次会完成的交换 = 一条条目。`send` 与 `open_stream` 都有体完成终点，全量收；`open_sse` 的每条流（含每一次重连）本身就是一次有始有终的 `open_stream`，按每条流一条收；`connect_websocket` 只收**握手**那一条，升级后的会话不进请求活动表（会话的收摊事实在 `WsCloseInfo` 里，属会话观测而非请求观测）。新鲜缓存命中记 `from_cache=true`、零 mark、`sent=0`、`received` 为交付体字节；陈旧副本的 304 重验证是一次真实线上交换，记 `from_cache=false`，最终体来自缓存这一层不另分叉；钩子短路交付同为零 mark、`sent=0`、`received` 为交出的体字节，但 `from_cache=false` 且带状态码（它与上面两类的辨认形态见 §8.8.40）。
- **两枚耗时的口径**：条目上的 `elapsed` 与时间线上的 `total` 都是微秒，在途时取「取快照那一刻的已耗时」，收摊后取守卫记下的定值。条目另带 `in_flight` / `abandoned` / `reused_connection` / `from_cache` / `truncated` 五枚事实位；`ActivitySnapshot.entries` 最新在前，`limit` 只影响返回条数、不影响 `dropped` / `truncated` 两枚计数器。
- **`host` 是呈现后的 authority**：含非缺省端口，IPv6 加方括号，**永不含用户信息段**；`path` 是呈现后的 origin-form（含查询串）。时间线只含 `request_id` / 序标 / 耗时 / 事实位 / marks，都是 `Public` 事实，故不过脱敏闸；条目里的文本字段逐个经 `present_field`（§8.8.38）。

判据：`utest_net_observability` 的 `stage_tokens_are_stable_lower_case`（六枚令牌逐字）、`lifecycle_pairs_begin_marks_and_end`（marks 单调不减且不超过 `total`、`request_id` / `method` / `path` / `host` / 状态 / 字节逐值、空 `request_id` 与未知 id 回 `nullopt` / 空数组）、`timeline_of_returns_newest_hop_including_in_flight`（同一 `request_id` 两跳：`timeline_of` 取较新那跳、在途时 `in_flight=true` 且 `total>0`、`timelines_of` 按 `exchange_id` 升序；较新者收摊后 `in_flight` 转假）、`error_classification_keeps_status_and_failed_stage`（404 无错误码、DNS 失败落 `error_class=Dns` / `error_code=net-dns-failed` / `failed_stage=Connect`、`pass` 随物理尝试递增）。发起侧阶段语义另有 `utest_net_http_client`（84 例）内的既有用例承担：`a_reused_connection_starts_at_connection_acquired`（复用连接无 `Connect` / `TlsHandshake`、首枚是 offset 0 的 `ConnectionAcquired`、`reused_connection=true`）、`a_mid_body_failure_keeps_the_answered_status`（200 的体中途失败仍是 200 + `failed_stage=BodyDone`，且时间线里没有 `BodyDone`）、重定向 / 重试 / 凭据重放的 `hop` / `pass` 展开例。`ActivitySnapshot` 的 `limit` 与计数器口径由 §8.8.36 那批用例与 §8.8.39 的端点例共同覆盖。

判据非空转已两轮变异自证：把 `timeline_of` 的「取最大 `exchange_id`」比较符反过来 → **只让** `timeline_of_returns_newest_hop_including_in_flight` 转红（12/13）；把复用连接首枚 mark 的 `reused_origin` 判据改成恒假 → 首枚 `ConnectionAcquired` 的偏移不再为 0，**只让** `utest_net_http_client.a_reused_connection_starts_at_connection_acquired` 转红（83/84）。后者证明「offset 从 0 起」是断言而非注释，前者证明「最新一跳」不是碰巧。

#### 8.8.38 凭据分级脱敏与进程级 `ExportPolicy`（`ExportSurface` / `FieldClass` / 两段式呈现）

公共面新增 `include/aurora/net/observability.h`（命名空间 `aurora::net`；只做脱敏，不依赖 HTTP）与实现 `src/aurora/net/observability.cpp`：两枚枚举 `ExportSurface` / `FieldClass`、抽象类 `ExportPolicy`（两枚纯虚 / 虚口 `allows` / `present`）、四枚自由函数 `install_export_policy` / `export_policy` / `present_field` / `present_url`。落码口径：

- **四枚导出面、没有 `McpJson`**：`Log`、`Timeline`、`InspectorJson`、`ErrorDetail`。MCP 的两枚工具经 Inspector 取 JSON，若另开一面，同一份数据可能在 MCP 面被放行而在 Inspector 面被折叠，等于给「换个端口看」留后门。
- **分级由库裁定，宿主只能收窄、不能放大**：`FieldClass{Public, Sensitive, Secret}`。键名字里能认出凭据的，无论调用方声明哪一档都上调为 `Secret`（`effective_class`）——固定名 `Authorization` / `Proxy-Authorization` / `Cookie` / `Set-Cookie`，或名字含 `token` / `secret` / `password` / `api-key` / `api_key` 的头部；查询参数名在百分号解码、ASCII 小写、`-` 归一为 `_` 之后命中令牌名单（`token` / `access_token` / `refresh_token` / `id_token` / `api_key` / `key` / `secret` / `signature` / `sig` / `session` / `password` / `code`）。`access%5Ftoken` 这类编码绕过因此不成立。其余头部与非令牌查询值为 `Sensitive`；方法、主机、状态码、字节数、时刻、`exchange_id` / `request_id`、以及 `path` 为 `Public`。
- **两段式：`allows()` 先答「能不能给」，`present()` 再答「给成什么样」**：`allows(surface, key, field_class)` 只对 `Sensitive` 询问，缺省 `false`；`Secret` 恒不问（宿主无权放行），`Public` 恒不问（本就可给）。`present()` 对每个导出字段调用一次，拿到的是库**已决定愿意给出**的值：`Secret` 恒为折叠形态，`Sensitive` 未放行时为 `"***"`、放行时为原值，`Public` 为原值。宿主返回什么就是最终文本，库不再展开——但它拿不到 `Secret` 原值，故「原样返回」的调试桩也放大不了。`allows()` 与 `present()` 各自的异常都被就地捕获并回退：`Sensitive` / `Secret` 回退到折叠形态，`Public` 回退到原值；异常不穿越 net，也不中断交换。无策略时 `Public` 原样、`Sensitive` / `Secret` 折叠。
- **折叠形态按类别分化**：认证类头部保留方案与长度（如 `Bearer len=40`），`Cookie` / `Set-Cookie` 与一般 `Sensitive` 为 `"***"`，查询令牌保留 `name=***`，用户信息段 `"***"`，消息体**恒不导出**（不是折叠，是不出现）。折叠函数是库内唯一实现（`fold_secret`），呈现面与 Inspector 树共用同一份。
- **`present_url()` 接受绝对或 origin-form**：解析失败只回 `"<unparsable-url>"`，绝不回显输入；绝对形态去掉 userinfo、按上述键规则折叠查询；origin-form 只处理路径与查询。`path` 定为 `Public` 是刻意的取舍——把整条路径默认折叠会废掉 Inspector 的首要功能，而路径段里的令牌没有名字可供库侧推断；库侧能可靠覆盖的是 userinfo 与令牌查询参数，宿主若把令牌放进路径段，应在 `present(InspectorJson, "path", …)` 里收窄，`Public` 允许收窄正是为此留的。
- **两枚 helper 都按调用时刻取进程级策略**，不构成跨整份导出的事务；需要整份一致时先安装好策略再导出。策略以 `shared_ptr<const ExportPolicy>` 安装，调用期间持一枚临时强引用，故策略不会在调用中途析构；`install_export_policy(nullptr)` 清回「未设」。
- **Inspector 这一轨**覆盖 `/api/tree`（含 `?window=`）、`/api/debug/tree`、`/api/yaml`、`/api/widget/{path}` 的 GET：`props` / `values` 的字符串叶子按 `tree.<属性键>` 走 `Sensitive`，递归折叠嵌套对象 / 数组里的字符串叶子；`type`、`descriptor.name`、属性名等结构键**不参与**折叠（否则类型名会被打成 `***`，Inspector 直接失去可读性）。走法是「每个 handler 入口取一份策略快照；未安装策略时整条 walk 不执行、输出逐字节不变」。`/api/to_code` 不在此列（它把调用方自己送进来的树转成代码，是纯输入变换而非状态导出）；`/api/find` 与 `/api/debug/pick` 只回路径、类型、id、边界，不回属性值；`/api/patch` 只回状态。MCP 的 `live_tree` / `live_widget_get` 经同一端点，自动继承。
- **`Log` 与 `ErrorDetail` 是守门出口，不冒充活出口**：今天 `log_exchange_identity` 只写标识 / 方法 / 主机，错误 message 也不含 URL 或头部（建连类 detail 只有 `host:port`，属 `Public`），这两条路上没有凭据可折；本件不为了「看起来有活」去改日志格式，而是把「未来任何 detail 必须走 `present_field` 此闸」写进 `CODING_STANDARDS.md` §4.1，§15 加一条反例。判据形态是四出口同一断言集，但如实区分活出口（`Timeline` / `InspectorJson`）与守门出口。
- **脱敏归属 `aurora::net` 而非 `aurora::core`，且不经 `AURORA_ENABLE_DEBUG` 裁切**：Inspector 已依赖 net，依赖方向成立；挂进 core 会让 L0 长出「导出面」这一非 core 概念，挂进 `aurora::debug` 则违反分层方向（net 不得反向依赖到依赖 widget 的门面层）。Release 裁掉的只有总线、存储与 emit（§8.8.36），树导出保护照常。

判据：`utest_net_observability` 的四例——`redaction_folds_by_class_and_never_amplifies_secret`（无策略时三档各按缺省、`Secret` 在「全放行、原样返回」的身份策略下仍折叠、`Sensitive` 按 `(导出面 + 键)` 放行、`Public` 可由 `present` 再收窄、`present` 抛出时回退折叠且不抛出、凭据类键名在声明为 `Sensitive` 或 `Public` 时上调为 `Secret`）、`present_url_folds_userinfo_query_and_never_echoes_bad_input`（userinfo 摘除、令牌查询折成 `name=***`、非令牌查询按面放行、同一 URL 在 `Timeline` 与 `InspectorJson` 两面给出不同呈现、解析失败只回占位符且输入不出现在结果里）、`snapshot_surface_changes_presentation`（条目文本按面呈现）、`bounded_budget…` 的呈现值截断断言。Inspector 侧两例——`tree_export_folds_property_strings_only_under_a_policy`（未装策略时输出与改造前逐字节相同；装策略后 `props` / `values` 的字符串折叠而结构与类型名不动）与 `tree_export_policy_gates_each_property_key`（键传播到 `allows` / `present`、按 `(面 + 键)` 分别放行）。`Log` / `ErrorDetail` 两枚守门出口由 helper 单测与「当前日志行、错误 message 不含原值」的既有断言共同覆盖，不另称活出口。

判据非空转已两轮变异自证：把 `effective_class` 的上调摘掉（`resolved = field_class`）→ **只让** `redaction_folds_by_class_and_never_amplifies_secret` 转红（12/13），证明「凭据类键名强制 `Secret`」不是一条无人走的旁路；把树导出的 `allows` 结果压成恒假 → **只让** `tree_export_policy_gates_each_property_key` 转红（33/34），证明那条用例的放行腿真的经过策略，而不是只看折叠形态。

#### 8.8.39 Inspector 路由注册表与 network 端点

`route_request` 的 if 链改为文件内静态表，匹配逻辑抽到内部头 `src/aurora/inspector/route_match.h` 的模板 `match_route(std::span<const Entry>, std::string_view)`；新增两枚端点、MCP 22 → 24。落码口径：

- **条目五字段、handler 取成员函数指针**：`pattern` / `kind(Exact|Prefix)` / `methods` 位掩码 / `label` / handler。handler 是**指向 `InspectorServer::Impl` 成员函数的指针**而非 `std::function`——仓内 `.clang-tidy` 已记录「任何转入 `std::function` 的可调用对象一律判为不应抛出」这条系统性假告警面，不值得为一张表去招它。`RouteCall{method, path, route, body}` 把四枚事实交入 handler，`path` 仍为 `const std::string &`（`query_param` 签名如此）。
- **匹配器两趟：先全体精确项、再前缀族按登记次序**：前缀项之间**不做最长匹配**——先登记者先命中，故「更具体的前缀族排在更宽的前缀族之前」是登记次序的责任。前缀项要求整段前缀相等，`/api/widgetX` 不命中 `/api/widget/`。匹配器只要求条目暴露 `pattern` 与 `kind`，测试用合成条目即可覆盖；生产表与测试共用同一份匹配代码，不存在两套次序。
- **方法闸统一收在派发处**：先匹配路由，再判该方法是否在条目的位掩码里；不在即 `405`，`label` 由条目在登记时说出（精确项就是 pattern，前缀项**不带尾斜杠**）。通过方法闸后才进 handler，handler 里的「路径退化」检查（如 `/api/widget/` 的空余段）继续回 `400`。行为差异面只有「动词本就不被支持 **且** 路径恰好退化」这一个交集（`DELETE /api/widget/`、`/api/widget//` 一类）由 400 变 405——405 说的是「这个端点不接受这个动词」，路径形状对错改变不了动词不被支持这一更基本的事实。404 兜底仍用含查询串的原样 path；405 文案仍为 `Method not allowed for <label>`；匹配前剥 query（`/api/tree?x=1` 不再误 404）。其余状态码与响应体逐值不变。
- **`GET /api/network`**：按 `InspectorJson` 面取全量快照后再过滤、再截断——`limit` 是调用方视野的上限，不是过滤前的窗口取舍。`limit` 0 = 全部、非负整数；`host` 精确、ASCII 大小写不敏感、空串回 400；`status` 整数 0..65535，越界或非整数回 400。响应 `{available, count, dropped, truncated, entries}`，`entries` 最新在前；`limit` 只影响返回条数、不影响 `dropped` / `truncated`。先过滤再 `limit` 是有意的：按一枚罕见状态码找一条记录，若先截断再过滤，答案会随表里更新的无关流量消失。
- **`GET /api/network/request?id=<X-Request-Id>`**：缺 `id` 或空串回 400；未知 id 回 404，**不把调用方给的 id 回显进文案**（任意输入都不进响应体）；命中时回 `{available, request_id, entry, timelines}`——`entry` 是该 id 最新一条活动条目（含 path / host / status / 失败归因），`timelines` 按 `exchange_id` 升序展开全部跳。`id` 来自 `X-Request-Id` 的原文；被显式关闭或熵不可得的交换没有可寻址标识，只能从 `/api/network` 看见（§8.8.37）。
- **`connectivity` 对象是 `/api/network` 顶层的新增字段**（§8.8.41 落地）：六枚 `state` / `source` / `generation` / `stale` / `since_ms` / `last_failure`，令牌一律经 `network_state_text()` 与 `connectivity_source_text()` 换算，`last_failure` 缺席写 `null`（不是空串），`since_ms` 是距当前 `state` 起始时刻的毫秒数（同一次应答内的读数，不做跨请求比较）。**正常形状与 Release 早退形状由同一枚构造器产出**，故 `{available:false, reason}` 那一支也带这枚对象——链路态公共面按 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md) §1.2 不随 `AURORA_ENABLE_DEBUG` 裁切，AI 排障的第一问在 Release 构建下同样能读到。既有字段逐值不变、MCP 工具数 24 不变（两枚网络工具交回的就是同一份 Inspector 文档）。
- **Release 两枚端点都回 `{available:false, reason:"AURORA_ENABLE_DEBUG not enabled"}`**：与既有调试门面的 unavailable JSON 形状一致，状态码 200（端点存在，只是观测面在该构建下不存在）。
- **不新增 `aurora::debug` 门面函数**：两枚查询自身在 Release 已有确定形态，Inspector 直接调 `aurora::net::http` 即可；加门面只会多一条同义的 Release 分支，还要改 `debug_api.toml` 与生成器。Inspector 已依赖 net，分层方向不变。MCP 侧 `tools/servers/aurora_mcp.cpp` 有两处登记点——`tool_definitions()` 的声明表与 `execute_tool()` 的派发链，两枚新工具同改两处：`list_network_activity{limit?, host?, status?}` 与 `describe_network_request{request_id}`，22 → **24**；工具把 Inspector 的 JSON 原文交回，不另开一面。两枚工具沿用既有 `session` 形参（`"6280"` 或 `"127.0.0.1:6280"`，缺省读 `AURORA_INSPECTOR_PORT`，再缺省 6280）。

判据：`utest_route_match`（5 例：精确项整体优先于前缀项、精确不命中回落前缀、前缀按登记次序且要求整段相等、无命中回 `nullptr`、空表平静回 `nullptr`）；`utest_inspector_server`（34 例）的 `route_registry_matches_every_registered_endpoint`（全部现存端点走同一组请求 / 响应逐值对照）、`route_registry_gates_method_before_path_shape`（405 文案整段比对：前缀 label 若误带尾斜杠即转红；方法闸先于路径退化检查）、`route_registry_strips_query_before_matching`、`network_snapshot_filters_before_limit`（先过滤再截断、`limit` 不动计数器、非法参数 400、`InspectorJson` 面呈现、Release unavailable）、`network_request_expands_hops_and_validates_id`（缺 / 空 id 400、未知 id 404 且不回显、多跳按 `exchange_id` 升序、最新一跳为 `entry`）。既有脱敏与树导出用例同批复跑。`itest_mcp`（17 例）断言 `tool_definitions()` 报 24 枚、两枚新工具各一条 stdio 往返（含缺省 limit 与按 host / status 过滤），并核对两处登记点一致。

判据非空转已四轮变异自证：把匹配器的两趟拆成一趟（按登记次序单扫）→ **只让** `route_match_prefers_exact_over_prefix` 转红（4/5）；把前缀 label 改成带尾斜杠 → **只让** `route_registry_gates_method_before_path_shape` 转红（33/34）；把 `/api/widget/` 的前缀项误登记成精确项 → 该族 14 条用例转红（20/34）；把端点改成「先截断再过滤」→ **只让** `network_snapshot_filters_before_limit` 转红（33/34）。第二轮之前先把 405 断言从子串包含改成整段 JSON 错误串比对——子串判据下 `/api/widget` 仍是 `/api/widget/` 的前缀，那条文案漂移会被放过去；这次加固本身就是「判据非空转」的一部分，故连同变异结果一起记此。生产表的等价性由全量端点对照承担，不另称一条无法暴露私有表的不变量用例。

工具链面：两枚公共头 `net/observability.h` / `net/http_observability.h` 已进伞头 `include/aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt`；三枚公共枚举 `HttpStage` / `ExportSurface` / `FieldClass` 登记 `tools/include/known_enums.h` 并在 `itest_known_enums` 的编译期锚点里各加一行，`aurora_api.json` 的 `enums` 段随之 +3；`NetEventSink` / `ExportPolicy` 是抽象类、`StageMark` / `HttpRequestTimeline` / `HttpActivityEntry` / `ActivityOptions` / `ActivitySnapshot` 是结构体，都不进 `known_enums.h`。**无新增错误码**（全表仍 146 枚，复用 `net-cancelled` 与既有归因码；端点侧 400 / 404 / 405 是 HTTP 状态而非库错误码），`debug_api.toml` 与生成器不动。契约与裁决见网络栈提案 §16 追加条；本件两枚头已由伞头门禁与 API 预算门禁覆盖。

#### 8.8.40 交换钩子：客户端级登记链与 `send` 上的短路交付（`ExchangeHook` / `ExchangeRequestView` / `ExchangeLeg` / `ExchangeHookRegistration`）

公共面新增 `include/aurora/net/http_hook.h`（命名空间 `aurora::net::http`，包含 `net/http.h`），链内核落库内 `src/aurora/net/detail/http_hook_chain.{h,cpp}`（不占公共 API、不进伞头）；`http::Client` 多出 `use()` 与一枚私有 `shared_ptr<detail::ExchangeHookChain>`（构造即建，移动后的壳上也留着一枚空链——const 的 `use()` 因此不需要 mutable 成员），`Request` / `Response` 零改动、四条腿的公共签名零改动（只多一枚私有 `open_stream_impl` 承载 `Stream` 与 `ServerSentEvents` 两条腿的共同实现）。四枚公共类型：枚举 `ExchangeLeg`、只读视图 `ExchangeRequestView`、抽象类 `ExchangeHook`、move-only 句柄 `ExchangeHookRegistration`。**本件不受 `AURORA_ENABLE_DEBUG` 裁切，也不新造构建宏**——静态凭据注入与生产遥测是它的本职，那类用途与「调试构建」无关。落码口径：

- **形态是「只读视图 + 独立头写通道」，不是可替换整条链的 Interceptor**：`before_request(request, headers)` 只拿得到一枚视图（`method()` / `url()` / `headers()` / `leg()`）与一枚只改请求头的 `Headers &` 写通道；方法、目标、消息体、`BodySource`、`range` / `if_range` / `expect_continue` / `timeout` 与 TLS / 代理口径都不在它够得着的地方，协议正确性因此不交给第三方。这一收窄**由类型兑现而不是由注释兑现**：判据是用 `std::void_t` 检测视图上 `body()` / `body_source()` / `range()` / `if_range()` / `expect_continue()` / `timeout()` / `url(...)` / `method(...)` 八处**不存在**，并钉住 `headers()` 回 `const Headers &`、`after_response` 的第二形参是 `const Response &` 且返回 `void`。
- **视图是本枚钩子入口时刻的快照**：本枚钩子经写通道落下的字段不出现在它自己的视图里，但出现在后续钩子的视图里（每一枚各取一份）；视图只在回调期间有效，不得留存、不得跨线程传递——它删去拷贝与移动正是为了让这条约束在类型上成立。视图的字段表含调用方自写、链路标识与已附着的 Cookie，不含库内稍后补的条件头（`If-None-Match` / `If-Modified-Since`）、`Accept-Encoding`、`Host` 与分帧字段：它们要么在链之后才补上，要么由 `render_head()` 现地写定。
- **四个用途与分工写在案上**，避免同一件事长出两扇门：每请求补同一组静态字段（API key、租户头）是本件本职；挑战-答复型凭据（401 / 407）归 `Authenticator`（§8.8.29），钩子写下的 `Authorization` 会被认证环的答复覆盖；「能不能谈」（明文白名单、TLS 下限、必须经代理）归 `NetPolicy`（§8.8.26），闸在钩子之前判且钩子改不动它读的任何事实；逐跳耗时与失败归因归可观测性切片（§8.8.36—§8.8.39），那面是只读推模型，本件是链上的拉模型——能改写、能决定这次不触网。
- **四条腿的落点次序定死**，钩子问在「事实已齐、尚未触网」的那一刻：

| 腿 | 钩子之前 | 钩子之后 |
|:---|:---|:---|
| `send` | 取消 → 重试形态校验 → 打标 → 身份日志 → Jar 附着 → 策略读定 → 闸 #1 | 取消复检 → 闸 #2 → 短路交付 → fetch 腿体形态闸 → 缓存查表 → 重试环 |
| `open_stream` | 取消 → 重试形态校验 → 打标 → 身份日志 → 能力闸 → Jar 附着 → 策略读定 → 闸 #1 | 取消复检 → 闸 #2 →（交出短路值即整次拒） → 缓存查表 → 重试环 |
| `open_sse` | 与 `open_stream` 同一条实现体，**每次（重）连各问一次**（`src/aurora/net/http_sse.cpp` 的订阅环每轮重新进入发起侧） | 同上；一次短路值只问一次，订阅以 `http-request-invalid` 收摊且不重连 |
| `connect_websocket` | 取消 → 方法闸 → 打标 → 身份日志 → Jar 附着 → 能力闸 → 策略读定 → 闸 #1 → 目标 / scheme / 端口判定 | 取消复检 → 闸 #2 →（交出短路值即整次拒） → `plan_route` → 握手 |

- **双闸夹一问，且诚实记下第二问不可独立观测**：闸 #1 排在链之前——被策略拒绝的目标一次都不会问到钩子；链跑完先复检取消（取消先于短路：钩子在回调里取消令牌时短路值作废、`after_response` 一概不问），再按最终请求重跑一次 `gate_origin`。闸 #2 在今天的入参面下**不可能**与闸 #1 得出不同结论（目标、端口、代理与 `TlsContext` 对钩子都不可达），链末的保留头终检同理是逐钩子检查之后的冗余防线；两者按结构不变量保留，**不为其伪造用例、也不进变异矩阵**——把「终检被摘掉」当成一条会转红的判据就是让它冒充自己证明不了的东西。保留头的行为由逐钩子检查的用例覆盖。
- **保留头是一张表、不是两处抄写**：所有腿共用 13 枚（`Host` / `X-Request-Id` / `Content-Length` / `Transfer-Encoding` / `Content-Encoding` / `Connection` / `TE` / `Trailer` / `Upgrade` / `Range` / `If-Range` / `Expect` / `Proxy-Authorization`），WebSocket 腿再加握手四字段（`Sec-WebSocket-Key` / `-Version` / `-Protocol` / `-Extensions`，子协议与扩展走 `WebSocketOptions`）；同一枚字段在 `send` 腿上不是保留头，那条腿不写握手，它就是普通字段——集合按腿取，不是一张表打天下。差分判据是「ASCII 小写名 → 值序列」的逐名比较：新增、删除、改值、改大小写拼写、同名多行的次序或条数变化都算一处改动，命中保留名即整次落 `http-request-invalid`，detail 点名钩子序号、腿与那枚头的规范拼写，不含头值；调用方自带的同名值只要钩子没碰就照常上线。
- **触点差异跨 origin 剥离**：钩子经手过的字段名（触点集，链上各枚的并集、不回退）在换 origin 的那一跳与 `Authorization` / `Cookie` 一并剥掉——库不知道哪一枚自定义头是凭据，而钩子经手过的那一组是库唯一能知道的「这可能是注入的身份」，误伤一枚无害自定义头的代价比把租户标识 / API key / 签名带到陌生对端小得多。**调用方自写且钩子没碰过的自定义头维持今天的行为原样带走**，这条不对称是刻意的；同 origin 的重定向不剥。
- **触点差异进缓存键**：触点集作为额外 `Vary` 名参与 `lookup` / `store` / 304 重验证三处（库内 `detail::http_cache` 的三枚同名参数），与应答 `Vary` 及凭据名去重后存入；条目缺当前任何一枚追加名即不命中——一枚钩子这次多带了 `X-Tenant`，就不能读到上一次没带它的那份副本。诚实代价同时记为判据：每次写唯一值的钩子让缓存逐请求不命中，那是变体名进键的必然结果，不是缺陷。
- **短路是终点，且是唯一承认短路的腿**：`ExchangeLeg::Send` 之外交出有值即整次落 `http-request-invalid`——静默忽略会让宿主的替身「以为 mock 了，实际打到了真网」。一经承认，本次交换立即收摊：不查缓存、不进缓存、不更新 Cookie Jar、不跟随 `Location`、不进重试环、不发进度、不再解压；短路成功应答的 `from_cache()` 必须为假（钩子不能伪造一枚缓存命中），违者整次拒。
- **短路交付的记账形态**：库内新增 `record_hook_delivery(const Request &, const Response &)`（与 `record_local_outcome` / `record_cache_hit` 同层，不占公共 API）——建一枚 `ExchangeTrace`（`hop=0`、`pass=0`、`reused_connection=false`、`from_cache=false`），记状态码与交付体字节，**一枚 mark 都不记**、`sent=0`；失败侧（短路携错、保留头拒绝、`from_cache` 拒收、`before_request` 异常、钩子后取消）一律走既有 `record_local_outcome`。于是四条路互不混淆：真实交换有 mark，新鲜缓存命中 `from_cache=true`，本地拒绝有错误码且无状态码，钩子交付零 mark + 有状态码 + 无错误码 + `from_cache=false`。`record_hook_delivery` 先于 `after_response` 发布，故收摊回调里查活动表已能看到这次交付（三条交付路同序）。公共结构体零字段改动，Release 下 `ExchangeTrace` 是零成本空壳、helper 随之无声（那是 §8.8.36 既有的裁切口径，不是本件特例）。
- **收摊问只问成功**：`after_response` 对「实际跑过 `before_request` 的那段前缀」各问一次（线上应答 / 新鲜缓存副本 / 本链短路成功三条路），短路点之后的钩子零次；失败、取消、策略拒绝与三条流式腿一概不问——流式腿的收摊值是 `StreamOutcome` / `WebSocket` 而非 `Response`，为钩子另造一份「头部已定、体未读完」的应答快照等于在库里长出第二份应答真值。收摊视图取链末的**逻辑原始请求**（钩子改写后的字段表，不含库内补的条件头 / `Accept-Encoding` / `Host` / 分帧字段；跨 origin 重定向后仍是原始目标而非最后一跳）。
- **递归闸是线程局部的栈，两条边界各一枚用例**：`before_request` 与 `after_response` 的入口各压栈、出口（含异常展开）弹栈；同一线程上正在回调中的那枚钩子再发起一次经过同一条链的交换时，**跳过这一枚、链上其余各枚照常跑**，并在本次交换里记一行 WARN（只带序号 / 腿 / 交换标识，不带 URL、头值与异常原文）。钩子要发起交换，正解是用另一枚不挂同一组钩子的 `Client`。
- **异常与取消的归属分两问**：`before_request` 抛异常即整次落 `http-request-invalid`、一条连接都不发起、链上其余钩子的两问一概不问（半截改写不发给对端）；`after_response` 抛出的异常就地捕获并记一行 WARN，应答照常交付、其余钩子照常问（收摊是观测面，不得反向失败一次已成功的交换）。detail 与 WARN 都不带 `what()`。起手已取消的令牌两问各零次。
- **链是共享状态，快照是本次交换的**：`Client` 的拷贝共用同一条链（与缓存表、连接池同一格局），故在拷贝上登记的钩子会被原对象的下一次交换问到；起手取一份强引用快照，此后注销不影响本次交换，也不会把实现对象在本次交换中途析构。登记次序即跑次，同一枚 `shared_ptr` 登记两次就跑两次（入口不去重）；`use(nullptr)` 是一次空登记、返回空句柄；句柄 move-only，`clear()` 幂等、移动后源对象析构不摘除、链上其余各枚不受影响；句柄不延长链的生命期，所有 `Client` 先亡时句柄析构为空操作。
- **空链恒等与快路径**：未登记任何钩子时四条腿的线上字节与全部既有用例逐值不变，挂一枚恒答 `nullopt` 的钩子与不挂的线上字节逐字节相同。链为空时 `engage_exchange_hooks` 直接返回，`run_before` 以一枚原子计数走「不加锁、不分配、不构造视图」的快路径——那是实现事实而不是判据（本件不为它伪造断言，链内没有可数的锁计数）。
- **三条硬约束由实现方兑现**：两问都同步跑在推进本次交换的协程所在线程上——不得阻塞、不得做 I/O、不得在非主线程直接触碰 UI，也不得持有 `Client`（链 → 钩子 → `Client` → 链是引用环）；不同交换可能并发问同一枚钩子，实现须自行保证线程安全。登记的增删可在任意线程调用（链内一把互斥锁只管名单与快照）。
- **无新增错误码**：沿用 `http-request-invalid`（钩子改写越界、非 `Send` 腿短路、伪造缓存命中、`before_request` 异常）/ `net-cancelled`（钩子后取消）/ `net-policy-violated`（闸拒绝），`codespec/errors.toml` 与生成的 `ERROR_CATALOG.md` 不动。

判据：新增 `utest_net_http_hook`（39 例，全部走 `ScriptedPeer` 回环桩、零出站）。编译期边界与形态：`the_exchange_view_exposes_only_the_header_write_channel`（八处 `void_t` 检测 + 两枚签名钉死）。次序与闸：`a_policy_refused_target_is_never_offered_to_the_hooks`（被拒目标零调用、零出站，钩子挪到闸 #1 之前即转红）、`an_already_cancelled_token_never_reaches_the_hooks`、`cancelling_from_a_request_hook_beats_the_short_circuit`、`hooks_run_in_registration_order_and_later_writes_win`、`a_copied_client_shares_the_registered_hook`。保留头：`a_hook_cannot_touch_a_reserved_header_on_the_send_leg`（13 枚 × 新增 / 改值 / 删除 / 改大小写四种形态逐枚驱动，另含 bystander 段证明调用方自带的保留头在钩子不碰时照常上线）、`the_upgrade_leg_reserves_the_four_handshake_fields`、`a_hook_cannot_replace_the_chain_identifier`、`the_identifier_is_one_value_across_both_views_the_record_and_the_wire`。只改头与线上字节：`an_added_header_is_the_only_difference_on_the_wire`、`a_no_op_hook_leaves_the_wire_bytes_untouched`。触点差异：`a_hook_touched_header_does_not_cross_the_origin_boundary`、`a_same_origin_redirect_keeps_the_hook_touched_header`、`a_hook_touched_header_is_part_of_the_cache_key`（含旧条目不命中与凭据名恒在 `Vary`）。短路：`a_short_circuit_response_is_delivered_without_touching_the_wire`（accept 恒 0、不进缓存、不更新 Jar、不跟随 `Location`、`RetryPolicy` 开着也不重试）、`a_short_circuit_skips_cache_redirect_and_decompression`、`a_short_circuit_can_carry_a_failure`、`a_hook_may_not_forge_a_cache_hit`、`a_short_circuit_on_the_stream_leg_is_refused_not_ignored`、`a_short_circuit_on_the_subscription_leg_ends_the_subscription`、`a_short_circuit_on_the_upgrade_leg_ends_the_handshake`。腿与两问配对：`a_subscription_asks_the_request_hook_once_per_connection`、`the_streaming_legs_never_ask_for_a_response`、`the_response_hook_is_asked_once_per_delivered_response`、`the_settled_view_is_the_logical_request_the_hooks_wrote`。异常与递归：`a_hook_that_throws_before_the_request_refuses_the_exchange`、`a_hook_that_throws_after_the_response_does_not_undo_the_delivery`、`a_nested_exchange_from_a_request_hook_does_not_reask_that_hook`、`a_nested_exchange_from_a_response_hook_does_not_reask_that_hook`。快照与句柄：`deregistering_another_hook_mid_exchange_does_not_cut_it_out`、`a_hook_registered_during_an_exchange_is_not_applied_to_it`、`the_same_hook_instance_registered_twice_is_asked_twice`、`a_null_hook_is_an_empty_registration`、`a_registration_outlives_the_client_that_issued_it`、`moving_a_handle_transfers_the_deregistration`、`clearing_a_handle_inside_its_own_callback_only_affects_the_next_exchange`。观测与凭据覆盖：`a_short_circuit_delivery_is_distinguishable_in_the_activity_record`（四条路同一断言集互不混淆）、`the_authenticator_answers_override_a_hook_written_credential`。空链恒等由既有 `utest_net_http_client`（84 例）/ `utest_net_http_stream` / `utest_net_http_sse` / `utest_net_websocket` 全量复跑承担，`a_no_op_hook_leaves_the_wire_bytes_untouched` 另钉「挂一枚空钩子与不挂逐字节相同」。

判据非空转已十一轮变异自证（每轮只改实现、不动测试，逐轮按字节还原源文件并确认编译通过；全部还原后基线 39/39 复跑绿）：① 把钩子挪到闸 #1 之前 → **只让** `a_policy_refused_target_is_never_offered_to_the_hooks` 转红（38/39）；② 摘掉逐钩子保留头检查 → **只让** `a_hook_cannot_touch_a_reserved_header_on_the_send_leg` 转红；③ 让流式腿静默忽略短路值 → `a_short_circuit_on_the_stream_leg_is_refused_not_ignored` 与 `a_short_circuit_on_the_subscription_leg_ends_the_subscription` 各转红，`a_short_circuit_on_the_upgrade_leg_ends_the_handshake` 在整批跑法里排在崩溃点之后、逐例单跑同样转红；订阅那条**判红之后**进程崩在它自己留下的重连环里（本不该触网的一次订阅真的反复重连上线），如实记为变异产物而不是判据缺陷；④ `follow()` 不再剥触点 → **只让** `a_hook_touched_header_does_not_cross_the_origin_boundary` 转红；⑤ 缓存三处（查 / 存 / 304 重验证）不传触点集 → **只让** `a_hook_touched_header_is_part_of_the_cache_key` 转红；⑥ 摘掉递归闸 → 两枚嵌套用例都不是「一条干净的红」而是整批与逐例两种跑法一律以 `STATUS_STACK_OVERFLOW`（`0xC00000FD`）中止、无任何结果落盘，同一次构建里的邻例（`a_short_circuit_can_carry_a_failure`、`the_response_hook_is_asked_once_per_delivered_response`）照常绿——这恰是本条要求的样子：摘闸必须表现为看得见的深递归，静默通过才是问题；⑦ 让短路赢过钩子后取消复检 → **只让** `cancelling_from_a_request_hook_beats_the_short_circuit` 转红；⑧ 失败侧也问收摊 → **只让** `the_response_hook_is_asked_once_per_delivered_response` 转红；⑨ 去掉 `from_cache=true` 拒收 → **只让** `a_hook_may_not_forge_a_cache_hit` 转红；⑩ 快照改成每次现读链 → **只让** `deregistering_another_hook_mid_exchange_does_not_cut_it_out` 转红；⑪ 认证环不再覆盖钩子写入的凭据 → **只让** `the_authenticator_answers_override_a_hook_written_credential` 转红。另记两处**刻意不进矩阵**：把闸 #2 的 `gate_origin` 重跑或链末保留头终检改成 no-op，**不要求**任何用例转红——逐钩子差分已在每一枚入口收住，那两遍是结构不变量与未来扩展的防线，为它们伪造用例等于让冗余防线冒充自己证明不了的判据。

工具链面：新公共头 `net/http_hook.h` 已进伞头 `include/aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt`；公共枚举 `ExchangeLeg` 登记 `tools/include/known_enums.h` 并在 `itest_known_enums` 的编译期锚点里加一行，`aurora_api.json` 的 `enums` 段随之 +1；`ExchangeHook` / `ExchangeHookRegistration` / `ExchangeRequestView` 分别是抽象类 / move-only 句柄 / 只读视图类，都不进 `known_enums.h`。**无新增错误码**、**无新增构建宏与缓存变量**（`BUILD_OPTIONS.md` 不动），`debug_api.toml` 与生成器不动；本件不落手工用例——四腿落点、双闸、保留头与触点差异在零出站的回环夹具上全覆盖，没有「必须出站」或「必须有宿主帧循环」的现场（`codespec/manual-test/23-net.md` §1.1 的现行两类准入都不收它）。契约与裁决见网络栈提案 §16 追加条。 已进伞头 `include/aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt`；公共枚举 `ExchangeLeg` 登记 `tools/include/known_enums.h` 并在 `itest_known_enums` 的编译期锚点里加一行，`aurora_api.json` 的 `enums` 段随之 +1；`ExchangeHook` / `ExchangeHookRegistration` 与 `ExchangeRequestView` 分别是抽象类 / move-only 句柄 / 只读视图类，都不进 `known_enums.h`。**无新增错误码**、**无新增构建宏与缓存变量**（`BUILD_OPTIONS.md` 不动），`debug_api.toml` 与生成器不动；本件不落手工用例——四腿落点、双闸、保留头与触点差异在零出站的回环夹具上全覆盖，没有「必须出站」或「必须有宿主帧循环」的现场（`codespec/manual-test/23-net.md` §1.1 的现行两类准入都不收它）。契约与裁决见网络栈提案 §16 追加条。

#### 8.8.41 链路态监听：同步采集腿、不对称状态机与变更订阅（`NetworkState` / `ConnectivitySource` / `ConnectivityChangeCause` / `ConnectivityFact` / `ConnectivityChange` / `ConnectivityOptions` / `ConnectivityMonitor` / `ConnectivityRegistration`）

公共面新增 `include/aurora/net/connectivity.h`（命名空间 `aurora::net`，只含标准头与 `core/result.h`：**零平台头、零 `#ifdef`、不依赖 `Task` / 协程 / `state/`**），实现分三枚 TU：`src/aurora/net/connectivity.cpp`（公共面、投递与令牌换算）、`src/aurora/net/connectivity_probe.cpp`（三平台采集腿与 `compiled_source()`）、`src/aurora/net/detail/connectivity_state.cpp`（判据层状态机与进程级运行时）；库内头 `net/detail/connectivity_probe.h` / `net/detail/connectivity_state.h` 不进伞头、不占公共 API。八个公共类型：枚举 `NetworkState` / `ConnectivitySource` / `ConnectivityChangeCause`，结构体 `ConnectivityFact` / `ConnectivityChange` / `ConnectivityOptions`，类 `ConnectivityMonitor` 与 move-only 句柄 `ConnectivityRegistration`；三枚自由函数 `network_state_text()` / `connectivity_source_text()` / `connectivity_change_cause_text()` 是 REST 与 MCP 侧拼令牌的唯一出处（理由同 `http_stage_text()`）。落码口径：

- **`Online` 只表示「存在可用的缺省链路」，不承诺互联网可达**，故三档而非四档。「有链路、无外网」这一档三平台语义各不相同（macOS 的全局 IPv4/IPv6 键只说明缺省服务、Windows 的连通性提示与 wininet 连接态分处两枚 API、Linux 只能靠旁证推断），开一档等于承诺一份只有个别平台说得清的语义；captive portal、VPN 策略路由与 DNS 可用性都不在三态语义内，需要细节的场合读 `source` / `cause` / `generation` / `since` / `stale` / `last_failure`。
- **采集原语统一为一句话：是否存在一条经非回环、operational 接口的缺省路由。** Windows 腿落在 `socket.cpp` 的 `probe_default_route_win32()`（`GetIfTable2` + `GetIpForwardTable2`：目的前缀长 0、接口非回环、`IfOperStatusUp`；任一调用失败回 `nullopt`）——**平台 socket 头唯一落点不因本件放宽**，`<winsock2.h>` 与 `iphlpapi` 链接面仍只在既有落点；Linux 腿读 `/proc/net/route`（Destination 全零、标志含 `RTF_UP` 且不含 `RTF_REJECT`）与 `/proc/net/ipv6_route`（目的前缀长 0、标志含 `RTF_UP`），再按接口名读 `/sys/class/net/<if>/operstate` 与 `flags`（`flags` 以 `0x` 前缀的十六进制文本给出，须含 `IFF_UP`），`operstate` 的聚合规则写死——`up` 与 `unknown` 视为 operational，`down` / `dormant` / `lowerlayerdown` / `notpresent` / `testing` 不视为，**任一文件读不到 ⇒ 该腿回「读不到」（`nullopt`），绝不折算成离线**，`lo` 排除；macOS 腿读 `SystemConfiguration` 动态存储的两张全局键 `State:/Network/Global/IPv4` 与 `.../IPv6`——键存在即「有该族缺省路由」（configd 在主服务拿到地址并装好路由时发布，含 VPN 的 utun 主接口），store 建不出来 ⇒ 读不到，store 可建而两键都不在 ⇒ 明确离线（不把「没有缺省路由」折算成「读不到」）。
- **`ConnectivitySource` 是编译期令牌**：构造后不随读数成败变化，它表的是「本构建有没有这条腿」而不是「上次读成功没有」；**不设 `Injected`**——替身只经库内钩子 `detail::set_connectivity_probe_hook()` 安装，公共面不出现实现态。
- **阈值不对称，且只有探测腿能判离线**：转入 `Offline` 需 `offline_evidence` 枚合格的**探测**读数（缺省 1），`Unknown→Online` 一枚正证即可，`Offline→Online` 需 `online_evidence` 枚一致正证（缺省 2）。等价的三条合法组合各成立：连续两次采样在线、一次采样在线加一次成功建连、两次成功建连。代价论证写在案上：误判离线只是界面多一枚不准的提示，宿主请求照发、失败照旧按九档归因，事实不丢；误判在线会让宿主**停止退避并立刻重试**，在真断链窗口里把一次故障放大成一片刷屏失败——两侧代价不等，故阈值不等。计数规则四条规定死、实现不得自由解释：反向证据清零对方计数、状态转换清零两侧、`stale` 翻转清零两侧、读失败（`nullopt`）**不计数也不清零**。
- **`Unknown` 是一条独立的态**，既不向 `Online` 也不向 `Offline` 折算（同「PAC / WPAD 一律回 `net-proxy-unsupported`、绝不回空集合」那条既有纪律）。无源腿分两类写死：**wasm 无腿且无证据通路**（fetch 腿不经过建连出口），`subscribe()` 与 `refresh()` 都回 `net-platform-unavailable`，绝不回 OK 后永不通知；**BSD / Android 一类无腿但有旁证**，`subscribe()` 可成功、状态可经非回环成功建连 `Unknown→Online`，但**永不可能转 `Offline`**，`refresh()` 仍回 `net-platform-unavailable`。两类下 `snapshot()` 都恒可读——错误只发生在要求动作的口上。
- **旁证四行证据表，不走事件总线**：库内单点入口 `detail::note_connection_outcome(connected, loopback_peer, code)` 由全库唯一建连出口 `detail::await_connect_via` 的结局处调用一处（四条腿都从这一个函数经过）。四行是：成功且非回环计一枚正证；成功但回环**不计正证也不采样**（本机自连不证明外链）；任何非 `Cancelled` / `Invalid` 失败**只触发合并采样并写 `last_failure`**，不计负证；`Cancelled` / `Invalid` 无动作。分类复用 `error_class_of`（只用来筛触发与排除取消），不新造第二套归因。失败不作负证的理由：`Dns` 同时覆盖 NXDOMAIN 与解析器故障、`Unreachable` 的 `NetConnectFailed` 同时覆盖 ECONNREFUSED 与 ENETUNREACH、`Proxy` 覆盖 407 / 协议错误 / 配置读不到，任一类当负证都会造出假离线。**旁证不走事件总线**是因为总线在 `AURORA_ENABLE_DEBUG=OFF` 下整类裁为空壳，而本件公共面按 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md) §1.2 恒在——共用一条通道会让 Release 下的链路态变钝，且判据要写两遍。
- **定时复用引擎自己的 `post_after`，无撤销口下用 epoch + pending 合并**：`post_after` 不支持取消，故每登记一拍 `epoch` +1，旧闭包到期时见 epoch 不符或共享 live 标志已假即整拍 no-op；单一 `sample_pending` 标记让插队合并、**首因保留**——断链瞬间几十次失败只采一次、最多两枚存活登记（一枚作废的周期拍加一枚证据拍），采样结束后只登记下一枚周期拍。周期拍**只在至少一枚订阅存在时**登记；末枚订阅注销后不再有周期拍；证据拍可在无订阅者时跑一次（那正是「有交换」的场合）。**登记失败必须清 pending**：`post_after` 回 `net-platform-unavailable` 时按 epoch 守卫把标记清零，否则此后每一拍都合并进一枚不存在的定时器，链路永久停在首态。`set_options()` 与 `refresh()` 同样只「请求一次采样」，返回值只表请求已受理，结果经 `snapshot()` 或订阅回调抵达。
- **探测 I/O 在运行时互斥量之外**：采样体先在锁内校验 epoch / live，**锁外**读 OS 表与伪文件，再回锁内复核一遍后落状态机；`snapshot()` 的加锁拷贝因此不会排在一次 I/O 后面。发布变更与调用订阅者一律在锁外。本件只有一把互斥量，**持锁期间不调 `post_to_main`、不调探针、不调用户回调**。
- **线程与投递纪律**：采样体只在引擎线程执行；订阅回调经 `aurora::detail::post_to_main` 回投进程级唯一队列（`MainQueue`），**只在值班循环排水时于主线程执行**（无值班则投递被打烊取消：丢弃并计数，绝不就地执行），**不新增第三种排队**；抛出型订阅者被摘除并记恰好一条 WARN，不中断采样循环、不改变任何在途交换；`subscribe()` **返回前绝不回调**（live 标志在返回前一瞬才置真，故并发发布抢不了跑）。响应式一侧到此为止：不提供 `Resource` / 流式信号形态（持续态没有「一次落定」可折算，且引擎线程直接写响应式状态会撞「引擎线程绝不触碰 widget / `State`」那条不变量）。
- **`stale` 是派生读数、`generation` 只标已发布序列**：`stale` = 距上次成功采样或合格正证超过 3× `sample_interval`（阈值写死、**不设旋钮**，否则两枚旋钮能配出自相矛盾的组合），`snapshot()` 按同一公式重算，读取不触发 I/O、不发布通知；`StalenessMarked` 只在采样循环观察到 false→true 时发布一次。`generation` 只在对外发布的变更上 +1（状态转换或 `stale` 翻转）；`last_failure` 是冻结错误码 slug（**不含主机名与 URL**），静默更新、不推进代际、不单独通知，转入 `Online` 时清空。`since` 只在 `state` 变化时更新，初值取 monitor 建立时刻、**不是** epoch 零点。
- **句柄三条契约逐字沿用 `EventSourceRegistration`**：析构即注销且幂等（双析构不双重摘除）、移动后源句柄转为空态（`is_registered()` 假且 `token()` 归 0，故 `= default` 的移动不够用）、已入队的一次尾批仍抵达且 `cancel_pending()` 与析构互不隐含。首条变更的 `previous` 等于订阅时刻的 `snapshot()`；合并待投递变更时以最后一次为准、`previous` 仍锚在**该订阅者**已见值上。
- **明确不做**：不做发起侧闸门（闸仍在 `NetPolicy` 与能力闸两处，本件只交事实与通知——拿探测当闸等于把可交付请求变成库侧自己发起的失败，那类失败对端不留痕、时间线看不出根因）、不做链路级重连编排、不做第四档、不给 `Resource` / 流式信号形态、不加 `Capabilities` 字段、**不新增错误码**（不可得与无源一律复用 `net-platform-unavailable`）、**不新增 feature 宏且不随 `AURORA_ENABLE_DEBUG` 裁切**、不引 netlink / COM / 任何 vendored 依赖、不起新线程、探测**不主动打一个包**（零出站是本件的硬判据）、不把任何连接失败当链路负证、不导出任何拓扑事实（接口名 / 网关 / SSID / 链路本地地址连内部快照都不留，`ProbeReading` 只含 `optional<bool>`）。

判据：新增 `utest_net_connectivity_state`（17 例，纯内存逐值钉判据层：首态 `Unknown` + `stale`、一枚合格离线读数即转 `Offline`、`Unknown→Online` 一枚正证、`Offline→Online` 的三种组合各一例、回环成功不计正证也不采样、已在线时正证不再采样、读失败不计数不转换、反向证据清零对方计数、`Timeout` 只触发采样并写 `last_failure`、`Cancelled` 无动作、连接失败永不产生离线、`stale` 越过 3× 周期只翻转一次且清零两侧、选项两端钳位、`set_options()` 不重置在途计数也不立即转换）与 `utest_net_connectivity`（7 例，公共面与投递：首快照形态、订阅后一个周期交付 `Online` 且只探测一次、50 次失败合并为 1 次探测 0 条通知、登记失败清 pending 后可重新登记、句柄三条契约含空态令牌归 0、停机后快照仍可读、旋钮往返）。`utest_inspector_server` 补两种形状的 `connectivity` 断言（正常形状与 Release 早退形状同源、字段集合固定、令牌经三枚换算函数）。真机探针 `tools/verify/net_connectivity_live_probe.cpp`（`--expect auto|offline|online`、`--timeout` 1..300 s）登记于 `cmake/AuroraVerify.cmake`，人工用例见 [`manual-test/23-net.md`](../manual-test/23-net.md) 的 TC-NET-009。2026-10-28 实测：Windows 腿 `--expect auto` 21 条判据全 `[PASS]`（`source=ip_helper`、首条变更 `cause=subscription_start state=online`、`generation=1`、`stale` 转假，`since_ms` 约 5.0 s）。WSL Ubuntu 腿首轮 `--expect auto` 在读得到缺省路由时误报 `offline`，暴露并同批修复两处缺陷：`sysfs` 的 `flags` 带 `0x` 前缀而解析器只认纯十六进制字符（接口被误判「读不到」）、以及「接口状态读不到」先于「两族文件可读 ⇒ 离线」返回（把「读不到」折算成了离线，违反本节「绝不把读不到当成 down」的约定）。修复后四跑全 `PASS`：`--expect auto`（`source=link_files`、`state=online`）、`--expect online`、删掉 v4+v6 缺省路由后的 `--expect offline`（`landed ... state=offline ... generation=1`，无任何出站交换）、按原值加回路由后的 `--expect online`；真实接口为 `eth3`。macOS 腿的 `SCDynamicStore` 读数由本机 AppKit 构建真跑 `--expect auto` 取证（`source=dynamic_store`）。

变异自证四处（摘掉即红）：把 `Offline→Online` 的阈值改成对称（一枚即可）→ `offline_to_online_needs_online_evidence_positives` 转红；把回环成功计成正证 → `loopback_success_does_not_count` 转红；把连接失败计为负证 → `connect_failure_never_counts_negative` 转红；摘掉 `post_after` 失败时的 pending 清零 → `failed_registration_clears_pending` 转红。

工具链面：新公共头 `net/connectivity.h` 已进伞头 `include/aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt`；三枚公共枚举登记 `tools/include/known_enums.h` 并在 `itest_known_enums` 的编译期锚点各加一行，`aurora_api.json` 的 `enums` 段随之 +3；三枚结构体、两枚类与三枚自由函数都不进 `known_enums.h`。**无新增错误码**（`codespec/errors.toml` 与生成的 `ERROR_CATALOG.md` 不动）、**无新增构建宏与缓存变量**（`BUILD_OPTIONS.md` 只在 §1.2 追加覆盖面）；Windows 顶层链接面补 `iphlpapi`。契约与裁决见网络栈提案 §16 第 48 项。

---

### 8.9 系统拖放（跨进程）

事件族与控件契约见 [`05-event-navigation.md`](05-event-navigation.md) §5.2；本节只记**平台 Shell 侧**的入口、注入点与错误口径。

- **程序化派发入口**：`Application::dispatch_system_drop(SystemDropEvent &)` / `WindowHost::dispatch_system_drop(SystemDropEvent &)`，四态共用，阶段由调用方给定。位置类事件同款：派发根为整窗下沉壳，坐标为整幅表面逻辑坐标。无头环境与单测经它完整走通四态派发，**不依赖任何真实窗口**。
- **平台后端接入点（Win32 / X11 / Wayland / macOS / Wasm 双向已接线）**：后端把 OS 会话翻译成事件后交 `WindowHost` 的事件处理器。三层结构与输入法桥 / 无障碍桥同构（[`../ARCHITECTURE.md`](../ARCHITECTURE.md) §8.5、§8.6）：① **零平台头折算层** `src/aurora/window/detail/system_drag_translate.h`——剪贴板格式 ↔ MIME、`MK_*` → `ModifierKey`、客户区像素 → 逻辑 dp、`DragAction` ↔ `DROPEFFECT`、`DoDragDrop` 退出码 → `SystemDragOutcome`、同步载荷阈值（四平台共用的单一真源）；② **平台桥**——Win32：`src/aurora/window/detail/win32_drag.h`（拖入：`RegisterDragDrop` + `IDropTarget` 四态 + 同步载荷；拖出：`IDropSource` + 数据对象 + 库自管拖拽线程上的 `DoDragDrop` + 取消检测 + 拖拽影像），由 `Win32Host::Impl` **唯一持有**（Win32 / D3D11 两类 Surface 共用同一宿主与同一实例）；X11：`src/aurora/window/detail/x11_drag.h`（拖入：`XdndAware` 广告 + `XdndEnter` / `XdndPosition` / `XdndLeave` / `XdndDrop` 四消息 + `XdndStatus` 回写 + selection round-trip + ICCCM `INCR` 分块；拖出：`XdndSelection` 属主 + 指针 grab + 目标探测 + `XdndAction*` 光标更新 + Esc 取消），由 `X11Surface::Impl` 唯一持有、析构时先于 X 资源销毁；Wayland：`src/aurora/window/detail/wayland_drag.h`（拖入：registry 绑定 `wl_data_device_manager`（**核心协议，已在 `<wayland-client-protocol.h>`，无需 XML 代码生成）拿 data device，接 `data_offer` + `offer`（线上名清单经折算层换 MIME，顺序即优先级不重排）→ `enter`（表面本地坐标，`× scale` 归一量纲后进同一折算点）→ `motion` → `leave` / `drop`，`accept(serial, mime)` + `set_actions(dest_actions, preferred)` 回写动作协商，载荷经 `wl_data_offer.receive` 给的管道由本端非阻塞逐帧读入、收口 `finish`；拖出：`wl_data_source` offer + `set_actions` + `start_drag(source, origin, null, serial)`，`send` 到达时调 `DragOffer::provide` 并把字节写回管道，终态按 `dnd_finished` / `cancelled` 折算），由 `WaylandSurface::Impl` 唯一持有、构造末尾 install；macOS：`src/aurora/window/detail/macos_drag.h`（拖入：内容视图 `registerForDraggedTypes:` 登记 + `NSDraggingDestination` 五方法，`prepareForDragOperation` 的返回值即 accept 闸门，取数在 `performDragOperation` 内**同步**完成——AppKit 读取 API 自身阻塞到数据就绪，故本平台没有另两桥那种 tick 级读取泵；拖出：`NSDraggingSource` 委托 + `beginDraggingSessionWithItems:event:source:`，event 取宿主指针按下路径经 `note_press_event` 暂存的 `NSEvent`，终态按 `draggingSession:endedAtPoint:operation:` 折算；`ignoreModifierKeysForDraggingSession:` 返回 YES——修饰键 → 动作的翻译全库只有 `system_drag::proposed_action_for` 一处），由 `MacOSSurface::Impl` 唯一持有、构造末尾 install、`destroy_window` 内先收桥再放视图；③ **拖入入口** `src/aurora/event/detail/system_drag_ingress.h`——宿主投事件的唯一入口，返回派发器写定的 `allowed` 供回写 OS 光标；④ **拖出注册接缝** `src/aurora/event/detail/system_drag_backend.h`（内部头）——桥与事件层之间的两条通道（终态登记 + 跨线程要约索取），平台桥在窗口宿主持有期注册、销毁期注销，事件层按「先到者优先」去重（进程级单槽）。
  - **已接线范围**：`Win32`、`D3D11`、`X11`、`Wayland`、`MacOS` 与 `Wasm` 六类 `SurfaceKind` 的**双向**（`system_drag_in` 与 `system_drag_out` 均翻 true；Win32 拖出会话跑在库自管拖拽线程上，UI 线程帧循环在会话期间照常推进；X11 两个方向共用同一桥实例，拖出走 Xdnd 源侧消息序列，全程在 UI 线程帧循环内；Wayland 两个方向共用同一桥实例，拖出走 `wl_data_source` + `start_drag`，同样全程在 UI 线程帧循环内——Wayland 没有「库自管拖拽线程」的对应物，落点由合成器按指针下的表面决定，客户端只应答协议请求）。macOS 两个方向共用同一桥实例（拖出走 `NSDraggingSource` + `beginDraggingSessionWithItems:event:source:`，全程在 UI 线程帧循环内；AppKit 没有公开的程序化中止 API，取消意图由 `system_drag::cancel()` 就地登记）；Wasm 两个方向共用同一桥（`src/aurora/window/wasm_drag.cpp`，拖入四态经 `DataTransfer` 原生监听器，拖出经 `dragstart` / `dragend`，会话全程在浏览器主线程）。`Glfw` 与 `Headless` 恒 false（GLFW 自持 drop 不承载四态协商）。
  - **能力位只表机制存在**：`OleInitialize` 或 `RegisterDragDrop` 的运行期失败不翻转能力位（机制确实存在），按「会话建立失败」落 `system-drag-session-failed` 并如实日志——不谎报有通路、也不备一条语义更弱的备胎。X11 侧同口径：桥 `install` 失败（`XInternAtom` 不达 / 取不到属主）只 `reset()` 并如实日志，不翻能力位也不留半装状态。
  - **旧窄路径已移除**：原 `WM_DROPFILES`（`DragAcceptFiles` + HDROP 解析）是 OLE 的真子集（无四态 / 无格式清单 / 无动作协商），OLE 桥落地后一并移除、不留 fallback（git 历史即归档）。
  - **载荷（跨进程一律延迟取数）**：跨进程拖入（资源管理器 / 其它进程拖来）走**延迟取数通道**——`Drop` 回调只登记「有哪些格式」（`supported_formats_of` 的 `QueryGetData` 结果），字节在 `system_drag::pump_reads()` 的排空阶段才经 `fetch` 从 `IDataObject` 产出；载荷句柄经 `DragPayload::from_lazy(formats, fetch)` 构造。数据对象由桥自持一份 COM 引用（RAII）：延迟取数跨帧，而 OLE 在 `Drop` 返回后即收回它给出的指针，不持引用就是排空期的 use-after-free。**为什么不分叉阈值**：折算层那枚 `AURORA_DRAG_SYNC_PAYLOAD_LIMIT`（64 KiB）的语义是「≤ 阈值走同步、> 阈值走异步」，而 Win32 上**无法在取数前预判载荷大小**——`QueryGetData` 只答「给不给得出」，`GlobalSize` 只能在 `GetData` 之后问（那时阻塞已经发生），故阈值在跨进程路径上不参与分叉，与其留一个永不生效的分支，不如让「一律延迟」成为唯一形态。本进程自拖放（落点即源、在途要约就是数据本身）仍走内存直取（`DragPayload::from_bytes`）——那份数据本来就在本进程，且经 `IDataObject::GetData` 取它会与拖拽线程互等。首批可兑现 `CF_HDROP`（uri-list）、`CF_UNICODETEXT`（文本）与 `CF_DIBV5`（经折算层 `png_bytes_from_dibv5` 转码为 `image/png`；DIBV5 → RGBA8 解码见 `detail::load_dibv5`，PNG 编码走图像编解码注册表）三档——`formats` 声明即能兑现。取不到一律按空口径交出（与同步路径既有的「跳过该格式」同口径，位图转码失败亦然）；把「广告了却取不出」升级为 `system-drag-read-failed` 是判据变更，另行安排。
  - **X11 侧的大载荷与格式名**：超过阈值（同一枚 `AURORA_DRAG_SYNC_PAYLOAD_LIMIT`，四平台共用单一真源）的载荷走 ICCCM `INCR`——拖入侧由请求方删属性启动、属主逐块替换、零长收尾，桥在 `PropertyNotify` 里逐块收齐后一次性兑现；拖出侧对称地在 `SelectionRequest` 里逐块发（块大小 16KB）。**阈值分叉对上层不可见**：两条路径收齐后都是同一个 `DragPayload`。目标名 ↔ MIME 的映射由折算层登记（`text/plain;charset=utf-8` / `UTF8_STRING` / `text/plain` → `text/plain`，`text/uri-list`，`image/png`；`STRING` / `TEXT` 不登记——它们是 latin1 的历史名，收进来无法无损解释）；拖入时只索取自己登记的那一个目标名，不对源侧清单逐项试取。
  - **Wayland 侧的载荷与修饰态**：Wayland 没有 X11 selection 那样的「超限走 `INCR` 分块」分叉——`receive` 给的是管道写端，桥在本端以非阻塞读 + 逐帧 tick 收齐，大小载荷走同一条路径，`AURORA_DRAG_SYNC_PAYLOAD_LIMIT` 在 Wayland 侧只作同步便利读取的判据，不产生第二种传输形态。修饰态的真值源与另两平台都不同：协议**不随指针事件送修饰态**，故桥经 hooks 从 seat 的 xkb 缓存（`on_modifiers` 维护的 depressed / latched / locked / group → `ModifierKey`）取，与键盘 / 鼠标事件同一份缓存、同一折算入口——控件侧仍只读 `proposed`（`system_drag::proposed_action_for` 是唯一翻译点）。macOS 同款：`NSDraggingInfo` 不携带修饰态，桥经 hooks 从宿主键盘路径缓存取（`MacOSSurface::Impl` 已把键盘事件的修饰位缓存经 hooks 传入）；`NSDraggingSource` 侧另以 `ignoreModifierKeysForDraggingSession:` 返回 YES 把修饰键让渡回库内唯一的翻译点，AppKit 不自行改写 operation。
  - **Wasm 侧的数据口径与接线**：Emscripten 的 `html5.h` 没有 DnD 事件回调，桥用 EM_JS 在 canvas 上挂 `dragenter` / `dragover` / `dragleave` / `drop` / `dragstart` / `dragend` 原生监听器（装配口声明与调用在 `src/aurora/window/wasm_surface.cpp`，实现与 JS 片段全在 `src/aurora/window/wasm_drag.cpp`，不进安装头）。拖入侧 `DataTransfer.types` 经折算层归一成规范 MIME（含 `text` / `url` 两条遗留别名），文本条目在 `drop` 同步取 `getData`；文件条目是浏览器 **内存 `File`**，先 `arrayBuffer()` 异步读齐再提交一次 `Drop`，按 `File.type`（空则 `application/octet-stream`）作 MIME 暴露原始字节——`SystemDropEvent::files()` 在 Wasm 恒空，绝不合成 `file://` 伪路径（浏览器无宿主磁盘，合成即谎报）。载荷走 `DragPayload::from_bytes` 内存通道，不经 `pump_reads()` 的跨进程延迟取数。坐标取 canvas 客户区 CSS 像素，与鼠标路径的 `targetX` / `targetY` 同域；修饰态取 DOM 事件四枚 bool（无锁定态），`proposed` 仍由 `system_drag::proposed_action_for` 单点翻译，`dropEffect` 回写目标写定的 `allowed`。拖出侧要约在 `dragstart` 同步调 `provide()`（浏览器要求 `setData` 只在 `dragstart` 有效），文本格式走 `setData`、其余格式走 `items.add(File)` 保留原始字节；`dragend` 按 `dropEffect` 登记 `Succeeded` 或 `Cancelled`，经帧循环投递 `on_system_drag_end`。局限如实记：会话要求应用先经 `begin_system_drag()` 登记要约；未登记时 `dragstart` 被 `preventDefault()` 拒绝。
- **拖出（事件驱动执行模型）**：`system_drag::begin(DragOffer, on_end)` 是会话入口——**发起即返回**，不阻塞到会话结束。理由：本库是单线程 UI + 帧循环，阻塞期间不泵帧循环则终结回调无从派发、泵则引入嵌套循环的重入面；**UI 线程上的嵌套模态循环不取**（原「接线期设计项」就此收敛为「不引入」）——Win32 的 `DoDragDrop` 模态循环改跑在**库自管拖拽线程**（自持 `OleInitialize` 的自有 STA，与 UI 线程拖入桥的单元互不相干）上，UI 线程帧循环在会话期间照常泵平台消息，终态由拖拽线程经注册接缝登记、帧循环投递。返回值语义收窄为「会话是否发起成功」（`Ok` **不等于**落放成功）；最终结局与动作经 `on_end(SystemDragOutcome, DragAction)` 投递，由帧循环 `system_drag::pump_reads()` 兑现（插入位置与排空通则见 §3.1；宿主不排空 ⇒ 回调不到，不谎报）。`SystemDragOutcome{Succeeded, Cancelled, Rejected, Failed}` 与 `DragAction`「谈成了什么」分工：把三种非成功结局折叠成同一个 `DragAction::None` 时，控件层三条路径的回调序列逐字相同（都是 begin → end(None)），等于没补。控件侧入口 `Widget::begin_system_drag()`（取 `on_provide_drag()` 的要约）；`on_provide_drag()` 返回 `std::nullopt`（控件自称无要约）时不发起、也不派发终态；发起失败（无后端 / 能力位 false / 要约不合法 / 在途会话未结束）则直接派发 `on_system_drag_end(Failed, None)` 或在途拒绝报 `system-drag-session-failed`——「失败同样要收尾」：会话结束是控件清理拖出态的唯一时机。源侧回调族与四条结局序列的完整契约见 [`05-event-navigation.md`](05-event-navigation.md) §5.2。
- **拖出后端判优与在途闸**：`begin` 的判优序为「inert 测试后端（安装期间）→ 真实后端 → `system-drag-not-supported`」——inert 安装期间由 inert 接管（只记录要约、不触达真实后端），未安装才落真实后端分支。进程级在途闸：会话登记即置位、终态投递即清除；闸内在途时第二次 `begin` 被拒（`system-drag-session-failed`，引擎侧在途标志为第二道闸，发起失败即回滚会话态、不悬挂后续 begin）。取消路径就地收口在途读取后**先**登记 `Cancelled`，拖拽线程迟到的终态登记被「首登记者赢」规则作废。
- **会话取消**：`system_drag::cancel()` 调用时机不受限——事件驱动下任意时刻可调：会话外为 no-op、不影响后续会话；会话内取消，终态 `Cancelled` 仍经帧循环投递。同时**就地收口全部在途读取**（有数据即兑现数据，否则按 `system-drag-read-failed` 兑现），不悬挂。程序化取消与 Esc 语义共用同一条路径。
- **非阻塞读取契约**：`DragPayload` 双通道——`bytes()` 一族同步读取（小载荷、无头测试、同步后端），`read_async(mime, callback)` 与 `SystemDropEvent::{text,image,bytes,files}_async` 非阻塞：登记在途项后立即返回，结果经 `pump_reads()` 帧内排空兑现、**不在平台消息泵内同步回调**（回调可能重建页面 / 触发重排，重入会把布局与绘制切到半途状态）。同一 const 句柄可被并发读取——每次调用各自独立登记、各自兑现一次，不共享结果、不互相取消；回调只被调用一次。源侧迟迟不给数据时按墙钟超时（生产路径固定时长，测试可调）兑现 `system-drag-read-failed`；会话收口时就地兑现，不悬挂。事件层便利读取与 `DragPayload` 直连两条路结果一致。
- **错误口径**（`ERROR_CATALOG.md`，全表 140 → **146** 枚）：既有两枚——`system-drag-not-supported`（无机制 / 能力位为 false；`retryable = false`，机制缺失是稳态，重试无意义）与 `system-drag-session-failed`（协商破裂 / 源数据中断；稳态定稿，瞬态重试由调用方按 hint 自行决策）；新增四枚——`system-drag-read-failed`（读取失败 / 墙钟超时；`retryable = true`，瞬态——同一格式二次尝试可能成功）、`system-drag-decode-failed`（字节到达但按该 MIME 解码失败；`retryable = false`，源侧数据缺陷）、`system-drag-cancelled`（用户取消；`severity = info`——用户意图不是故障，不进错误分支）、`system-drag-move-rollback`（Move 落放后源侧删除失败；`retryable = true`——目标侧数据保持权威，稍后重试删除而非重新复制）。剪贴板侧同批新增 `clipboard-provider-failed` 与 `clipboard-listen-unsupported` 两枚（§8.2）。要约不合法（空 `formats` / 空 `provide`）是调用方参数问题，走 `general-invalid-argument`，与「平台没机制」分开报。**反馈要求**：读取失败、取消与被拒绝在 UI 上须给出非光标的可见反馈（颜色 / 高亮 / 文案），放置反馈不得只靠光标形态表达。
- **虚拟文件（延迟渲染，仅 Win32 兑现）**：`DragOffer::files` 非空时，Win32 数据对象在 `formats` 之外额外广告 `CFSTR_FILEDESCRIPTORW`（`FILEGROUPDESCRIPTORW`，每项带 `FD_FILESIZE`/`FD_ATTRIBUTES`）、`CFSTR_FILECONTENTS`（按 `FORMATETC::lindex` 逐文件索取，介质为 `TYMED_ISTREAM`）与 `CFSTR_PREFERREDDROPEFFECT`（`DROPEFFECT_COPY`）；目标（资源管理器）落放时直接写目标目录，源侧无需先把载荷物化到临时目录。逐文件取数仍走「拖拽线程登记 → UI 线程在 `pump_reads` 内调 `DragOfferFile::contents` → 应答」的既有跨线程通道（墙钟超时同 `provide`），`contents` 为空或返回 `Error` 时该次 `GetData` 失败、会话不因此终结；X11 / Wayland / macOS / Wasm 后端忽略本字段（不改变会话语义）。
- **测试注入**：`system_drag::install_test_backend()` / `reset_test_backend()` / `remove_test_backend()` 三件套（经内部接缝注入的范式，`AURORA_ENABLE_DEBUG` 单宏裁切，Release 下零副作用）。安装后 `begin` 不触碰平台、登记在途会话（终态由 `emit_session_end(outcome, action)` 驱动，经下一拍 `pump_reads()` 投递；`Move` 时先调 `DragOffer::on_move_confirmed` 确认，失败则终态改写为 `Failed` 并上报 `system-drag-move-rollback`），使拖出分支在无头环境可测。载荷侧由 `DragPayload::from_bytes` 直接构造内存载荷，drop 态的往返不依赖平台。测试专用接缝另四件：`test_withhold_format(mime)`（扣留某格式的读取以覆盖墙钟超时）、`test_set_read_timeout(ms)`（生产路径固定、测试可调）、`test_in_drain_phase()`（断言回调在帧内排空兑现而非消息泵内同步回调）、`test_last_session_error()` / `test_last_offer()`（终态错误与要约字段往返断言）。
- **拖入注入面（与上一条对称）**：`system_drag::ingress::dispatch(event, sink)`（`src/aurora/event/detail/system_drag_ingress.h`，**内部头**、不进 `include/`）是宿主投拖入事件的唯一入口——生产路径也走它，返回派发器写定的 `allowed`；槽由调用方持有而非全局登记（多窗口下进程级单槽会让后登记者覆盖先登记者）。配套的 inert 拖入后端 `install_test_drag_in()` / `reset_test_drag_in()` / `remove_test_drag_in()` / `test_drag_in_active()` 同受 `AURORA_ENABLE_DEBUG` 单宏裁切：接管期间 `dispatch` **抑制真实派发**（返回 `None`、槽不被调用），于是测试能完整接管拖入链而不被真机后端叠加干扰；卸载即恢复。该面不新增公共 API 符号（`aurora_api.json` 零差异），使用方只有平台桥与 `tests/`（二者都能 include src 内部头，同 `utest_ime_composition` 覆盖 `ime_composition` 的先例）。
- **热路径与无障碍**：`Over` 态按指针采样频率到达，accept 查询须常量级、禁在拖放路径触发重布局；拖放不是唯一路径，粘贴 / 文件对话框等非拖拽入口在 UI 上须可达，放置反馈不得只靠光标形态。可接收拖放的控件须同时提供 `system_drag_alternative_path()`（可达性契约见 [`05-event-navigation.md`](05-event-navigation.md) §5.2）。

回归：`utest_drag_payload`（载荷往返、空口径、inert 后端、能力位**方向级分叉**锚定（含 X11 与 Wayland 两个方向同为 true）、异步读取全族：不卡帧 / 并发独立 / 排空阶段 / 不排空不到 / 就地收口 / 墙钟超时 / 五路径回调序列 / 影像往返）+ `utest_system_drag_translate`（折算层：坐标与 DPI、格式映射双向、修饰位（含 X11 `state` 位 → `ModifierKey`）、动作与 `DROPEFFECT` 双向、**X11 目标名 ↔ MIME 双向与登记表单一真源、`XdndAction*` ↔ `DragAction` 双向、Wayland 线上名 ↔ MIME 双向（含 `text/plain` 参数剥离）与 `WaylandDndAction` ↔ `DragAction` 双向、macOS 粘贴板类型 ↔ MIME 双向（含 `NSFilenamesPboardType` 与 `public.tiff` 不登记）与 `NSDragOperation` ↔ `DragAction` 双向**、拖入侧 `proposed` 来源与锁定态不污染、阈值常量锚定）+ `utest_system_drag_ingress`（拖入入口：槽写定的 `allowed` 原样回传、无槽与接管期返回 `None`、inert 三件套的抑制与恢复、与真派发器串联）+ `utest_dispatcher`（四态派发与 accept 查询、修饰键翻译单点、自动滚边意图派发）+ `utest_scroll_viewport` / `utest_scroll` / `utest_reorderable_list`（`DragAutoScroll` 内核与共享常量）+ `utest_accessibility`（替代路径与「仅拖拽可达」投影）+ `utest_application`（帧循环排空端到端）+ `utest_event`（默认构造与程序化入口）。

---

### 8.10 最近文档（`app/recent_documents.h`）

`RecentDocuments` 是应用级「新 → 旧」有序集合，供「文件 → 最近打开」类菜单消费；形态与 `ScrollStorage`（§9.3）同构——进程级单例 + `Preferences` attach / detach + 内存优先懒回读，**但不引入 `Scope`**：最近文档是应用级全局语义（多窗口共享同一列表），不是窗口作用域状态。

- `instance()`（进程级单例，懒构造）、`AURORA_MAX_ENTRIES = 16`（容量上限，声明处可见；**无运行期 setter**，避免「设置与容量不一致」的第二真源）、`AURORA_GROUP_NAME = "recent_documents"`（持久化分组名）。
- 会话内读写：`add(path)`（同路径去重并置顶、超容量淘汰最旧；空路径 no-op）、`list()`（新 → 旧序值拷贝）、`clear()`（清内存并打墓碑）、`size()`、`clear_all()`（测试与重置用）。
- OS 投影读写：`project_to_os()`（把当前列表折成投影计划后整体投递给 OS；空计划是成功的 no-op，幂等由平台侧记录去重）、`clear_os_projection()`（撤销本进程投影记录内的条目）。两者都**只**动 OS 侧，不改内存列表、不写 `Preferences`。
- **路径口径：只做字符串级存取**——不校验文件是否存在、不做路径规范化（`..` / 相对路径 / 大小写差异一律按原样字符串比较）。理由：本类在主线程且不触碰文件系统，读存在性会引入不可测的 IO 副作用与竞态；「最近文档里留着已删文件要不要显示」是应用侧决策。
- **持久化信封**：分组下单键 JSON 数组 `{"documents":[...]}`。与 `ScrollStorage` 的「每键一条目」是**有意分歧**：最近文档是有序集合、顺序即语义，用索引当键会把顺序编码进键名，墓碑与重排逻辑都不必要地复杂。`sync()` 只写 `Preferences` 内存并通知订阅者，**落盘由 `App` 的 `flush()` 决定**（与 `ScrollStorage` 同口径）；读取懒回读，不做全量预热。
- **宽容降级**：读缺失或信封损坏（值非数组、元素非字符串）得到空列表，不抛错、不清除用户数据。
- **无内置变更通知**：本类只管存取，菜单刷新由调用方在 `add` / `clear` 后自行驱动（同 `ScrollStorage` 口径，避免引入第二套通知机制）。
- **OS 投影是显式动作**：`add` / `clear` **不**触碰 OS 侧，推送只由 `project_to_os()` 发起、撤销只由 `clear_os_projection()` 发起（两者均返回 `Result<void>`）。理由：投影改的是 OS 状态（可能被系统审计或同步），而撤销一条已推给 OS 的记录比不推麻烦得多——文档「打开成功」才该进最近列表，而打开失败也常常已经走过 `add` 的调用点。时机归应用。
- **投影计划（`src/aurora/window/detail/recent_documents_translate.h`，零平台头）**：`build_projection_plan(list, max_entries)` 把内存列表折成平台无关的投递清单——去空串、按 `max_entries` **从尾部（最旧）截断**（新→旧序下保住最近的那几条）、按首次出现去重、空列表得空计划；**不做路径规范化**（与上方路径口径同源：相对路径与不存在的路径原样进计划，由应用在 `add` 前自行决定）。折算层另持进程级**后端单槽**（`ProjectionBackend{max_entries, project, clear}` + `register` / `unregister` / `projection_backend()`），槽的登记与注销由平台桥负责，折算层不含任何 OS 调用，因此计划规则可无头单测。
- **Win32 桥（`src/aurora/window/detail/win32_recent_documents.h`，内部头）**：`SHAddToRecentDocs(SHARD_PATHW, path)` 逐条投递，资源管理器「快速访问 → 最近使用」与任务栏跳转列表同源。三条如实申报的平台事实：① 该 API 返回 `void`、无回执（`GetLastError` 也不是它的约定失败通道），故「成功」的确切含义是**已投递给 OS**，不等于 OS 已落记录；② 快捷方式的实际写出**晚于**返回（实测毫秒级迟到），所以任何「调用后立即读 OS」的判据都要有界轮询，撤销侧也据此**只销「确认删掉了」的账**、其余留账待下次撤销认领；③ 用户在系统设置里关掉「在跳转列表中显示最近打开的项目」（`HKCU\...\Explorer\Advanced\Start_TrackDocs=0`）时该 API **静默无操作**，桥读这条注册表作为可证旁证、如实返回 `platform-unavailable`，不谎报成功。可证的失败只有三处：UTF-8→UTF-16 转换失败、用户 Recent 目录取不到 / 枚举失败、上述追踪开关关闭。
- **撤销没有 OS API**：OS 侧最近文档是**用户级全局集合**，既无「清空」也无逐条撤销标志。落地形态是桥维护一份**本进程投影记录**，撤销时枚举 `%APPDATA%` 下的 `Microsoft\Windows\Recent\*.lnk`、经 `IShellLinkW` 解析每条的真实目标、只删目标命中记录的条目（按大小写不敏感比较，Windows 路径本不敏感），并 `SHChangeNotify` 通知壳刷新。两条边界：同一文件若也被别的应用打开过，那条快捷方式属**共享记录**，撤销对它同样生效；注册表侧按扩展名的 MRU（`HKCU\...\Explorer\RecentDocs`）是用户全局的二进制 MRU，改写需自备 `MRUListEx` 重排、写坏会污染别的应用的记录，**本库不碰**。
- **macOS 桥（`src/aurora/window/detail/macos_recent_documents.h`，内部头）**：`NSDocumentController` 的 `noteNewRecentDocumentURL:` 逐条投递——macOS 上「最近打开」的一等入口，Dock 的「最近使用的文稿」与应用内系统菜单同源。四条如实申报的平台事实：① 投递**没有回执**（返回 void），成功的含义是「已交给 NSDocumentController」，不是「OS 已落盘」；② `clearRecentDocuments:` 清的是**整个应用**的最近文档集合（AppKit 无逐条移除 API），作用域比 Win32 桥「只删本进程记账的 .lnk」更宽；③ 条目上限取 `NSRecentDocumentsLimit` 的系统默认 10，小于本库 store 的 16，由折算层按新 → 旧截断；④ `NSDocumentController` 只对**已签名的 `.app` 包**真正记录，裸可执行文件调用成功但集合恒空——真机探针因此封装为 ad-hoc 签名的 `.app`，裸形态按环境不可用申报。可证的失败只有 UTF-8 → `NSString`/`NSURL` 形态转换失败与 controller 不可用。
- **失败隔离**：投影 / 撤销的失败**不回滚、不改动应用内列表**，也不触发 `Preferences` 写入——`list()` 在投影前后同源同值（判据见 `utest_recent_documents_translate` 与真机探针）。能力位缺位的平台返回 `recent-documents-projection-unsupported`（`retryable = false`），应用内一致列表照常可用；Linux 三形态因此保持「应用内一致、OS 侧缺位」形态（macOS 桥已落地，不在此列）。
- **宿主持有**：桥以引用计数守卫（`Win32RecentDocumentsBridge`）由 `Win32Host::Impl` 持有，销毁期先散守卫再放窗口（与输入法桥 / 拖放桥同款纪律）；通路本身与 `HWND` 无关，故无宿主进程（纯命令行 / 无窗应用）由 `project_to_os()` 侧的按需自举取得同一条通路——「先记文档、后建窗口」同样能投影。macOS 同款：`MacOSRecentDocumentsBridge` 由 `MacOSSurface::Impl` 持有，无窗口宿主由 `macos_recent_documents_ensure_registered()` 自举。

回归：`utest_recent_documents`（去重置顶 / 容量淘汰 / 顺序 / 持久化往返 / 空口径 / 损坏信封降级）+ `utest_recent_documents_translate`（投影计划四规则、能力位矩阵（含 macOS 为 true）、显式性、后端失败隔离、无后端时报 `projection-unsupported`）。真机：`aurora_verify_win32_recent_documents`（独立取证「投影后 OS 出现条目 / 重复投影幂等 / 撤销后消失 / 撤销不碰 store」，见 [`../BUILD_OPTIONS.md`](../BUILD_OPTIONS.md) §2.4）与 `aurora_verify_macos_recent_documents`（同一组判据的 macOS 形态，封装为 ad-hoc 签名 `.app`，经 `recentDocumentURLs` 独立取证）。

---

### 8.11 文档输出（`app/document_output.h`）

`PageMargins` / `PageSpec` / `page_content_raster()` / `export_pdf()` 是跨平台、无 OS 依赖的文档合成层：**每页先按纸张几何用软件 `Painter` 光栅化，再作为图像嵌入 PDF**。它与 §8.12 的打印会话共用同一份页面描述，但不依赖任何平台桥——任何能把文件写出去的环境都能导出（含无头 CI）。

五条约束是硬条款，任一条含糊都会产出「看起来对、形体错位」的 PDF：

- **页边长用物理单位，不用 dp**：`width_mm` / `height_mm` / `PageMargins.*_mm` 一律毫米，`dpi` 只决定栅格密度。A4 210×297mm 折到 96 dpi 是 793.7 dp，**整数 dp 表达不了**；写成 `size_dp` 等于先在纸张几何上损失约 0.4% 再一路传到每页像素。内容侧仍走 dp 绘制路径，由本层把 dp 映射到页内容区的物理像素。
- **物理像素数以 Painter 的读回值为唯一真源**：`page_content_raster()` 走 `set_scale(dpi / 96.0F)` → `begin(内容区 dp)` → 读 `width()` / `height()`（`Painter` 按 dp × scale 四舍五入）。本层不另算一套 `ceil` / `round`——两套规则会差一个像素，而这种差错在肉眼走查里看不出来。
- **先合成到不透明底色再嵌入**：`Painter` 帧缓冲是 RGBA8 直色，未绘制区域是透明黑，而 `DeviceRGB` 图像 XObject 不带 alpha 通道；直接嵌等于丢掉 alpha，未覆盖区域会印成黑块。`export_pdf()` 在回调之前先铺 `PageSpec::background`（默认纸白），回调之后再合成一次——**进入写出器的位图 alpha 恒为 255**，这一条由单测逐像素断言，不是纸面承诺。
- **多页落在签名上**：`export_pdf(path, spec, page_count, draw)` 收「页数 + 逐页绘制回调」；回调每收到一枚已 `begin()` 的内容区 `Painter` 就画一页，页边界由调用方决定。只收一棵树的 `export_pdf(scene, spec)` 形态与「多页边界由调用方决定」自相矛盾，故不提供。
- **不复用既有离屏通道**：`render::offscreen` 的 `render_to_image` 明写「逻辑像素 = 设备像素」、无 device pixel ratio 形参、缩放恒为 1，出不了 600 dpi 的页；`Application::render_to_png` / `Scene::render_to_png` 是**屏幕密度快照**，不是文档路径。两条通道不混为一谈。

PDF 写出器（`src/aurora/render/detail/pdf_writer.h`，内部头）产 PDF 1.4：Catalog / Pages / Page / 内容流 / 图像 XObject（`/DeviceRGB`、8 bpc、`/Filter /FlateDecode`）+ xref 表与 trailer，输出**确定性**（同输入逐字节一致）。内容流只做一次 `cm` + `/Im0 Do`（垂直翻转放在矩阵里），**没有文本操作符**——这是栅格入 PDF 的机械证据，单测遍历内容流断言无 `BT` / `ET` / `Tj` / `TJ` / `Tf`，后续提案不得把它顺手宣称成矢量能力。`FlateDecode` 按 ISO 32000 是 **zlib 包装**（RFC 1950 两字节头 + Adler-32 尾），由写出器自带的 stored DEFLATE 块（RFC 1951 BTYPE=00）编码器产出，不链 zlib；压缩率不是本通道的目标（真源是帧缓冲）。

三条局限如实申报：**文本不可选择、不可搜索**（页面里只有图像 XObject，没有字形与 ToUnicode 映射）；**放大会失真**（位图按页 DPI 采样，超出即插值放大）；**文件体积随页数线性膨胀**（每页一幅独立图像）。要做矢量文本须给 `Painter` 增加记录式后端，并把 DisplayList 语义映射到 PDF 操作集（渐变、bidi 重排后的字形 advance、`.notdef` 回退、CIDFontToWidth 与 ToUnicode CMap），代价远超「打印出来是对的」这个主诉求，本批如实申报局限，不暗示超越实际的能力。

**为什么不设能力位**：文档输出是纯库内能力，不依赖任何 OS 机制；设位会污染「能力位 = OS 机制存在性」这条既有口径。它缺依赖时走既有的 `io-image-encode-failed`，目标文件写不出去走 `io-file-not-found`，参数非法（页尺寸 / 边距 / DPI / 页数 / 页尺寸漂移）走 `general-invalid-argument`，不新开错误域。

回归：`utest_document_output`（页面折算三组：96 dpi / 600 dpi / A4 内容区在 96 dpi 下非整数；PDF 头标识与版本、对象与 xref 偏移、`FlateDecode` 流解压回读等于输入 RGBA8、无文本操作符、逐页 alpha 恒 255、逐页回调升序）。

### 8.12 打印会话（`app/document_output.h`）

`print_targets()` 返回 `Result<std::vector<PrintTarget>>`（`id` / `name` / `is_default`）；`PrintSession` 是移动语义的 RAII 会话：`open(target_id, spec)` → 逐页 `submit_page(const Image &)` → `finish()` / `abort()`，`is_open()` 可查。

- **空集合不是错误**：机器上没有任何打印机时 `print_targets()` 返回**空列表配 `Ok`**——上层据此弹「没有可用打印机」；`print-session-unsupported` 只在机制缺位时出现，两者不互相顶替。
- **页尺寸与不透明度**：`submit_page` 要求位图尺寸等于 `page_content_raster(spec)` 的读回值、像素为 RGBA8；提交前自动合成到 `PageSpec::background`，后端只会收到不透明位图。`finish()` 幂等（已结束 / 空会话为空操作），`abort()` 与析构都会收口未完成会话；提交失败不改会话状态，调用方可继续提交或中止。
- **打印面板一律自绘**：本库是 UI 库，目标选择与页面预览由应用用 `Painter` 自绘（`print_targets()` 提供候选、`export_pdf` 同款页面描述提供预览），**不弹系统打印对话框**。理由有二：避免为 Linux 引入 GTK 依赖（本库迄今零 GTK 依赖），且保证三平台观感一致。macOS 侧显式 `setShowsPrintPanel:NO` / `setShowsProgressPanel:NO`，不是漏了系统面板。
- **三平台落法不对称，并如实说出来**：Windows 用打印后台处理程序（`EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS)` 枚举、`GetDefaultPrinterW` 标默认、`CreateDCW("WINSPOOL", ...)` + `StartDocW` / `StartPage` / 位图传输 / `EndPage` / `EndDocW` 提交页）；macOS 用 AppKit（`NSPrinter.printerNames`、`NSPrinter` 按名取目标、`NSPrintInfo` + 自绘 `NSView` 的 `NSPrintOperation`）；**Linux 不声称原生打印会话**——本库不引入 libcups（第三方形态全是 vendored 源码，系统动态库是第一次开的口子，为此换来一段打印会话这笔账本批不认），能力位如实为 `false`，替代路径是 `export_pdf()` 后交给默认处理程序。**未决项已收口**：本批不引 CUPS；若日后引入，须先在本文与 [`../BUILD_OPTIONS.md`](../BUILD_OPTIONS.md) 登记 CMake 变量与能力位翻位口径，不得先翻位再找补。
- **错误口径**：机制缺位 `print-session-unsupported`（`kind = unsupported`，`retryable = false`）；机制在但这一回没成 `print-session-failed`（`kind = io`，`retryable = false`，detail 点名打印机 / 后台处理程序 / 页面被拒）。枚举失败与「没有打印机」分开报。

回归：`utest_document_output`（空系统为 `Ok(空)`、目标清单透传、无后端报 `unsupported`、页尺寸不符与参数非法被拒、提交前合成不透明）。真机：`aurora_verify_document_output`（导出 PDF 并复核结构、枚举目标、打开会话提交页；见 [`../BUILD_OPTIONS.md`](../BUILD_OPTIONS.md) §2.4）。

### 8.13 URL 方案注册与单实例转交（`app/url_scheme.h`、`app/single_instance.h`）

`register_url_scheme(scheme, display_name, identity)` / `unregister_url_scheme(scheme, identity)` / `is_url_scheme_registered(scheme)` / `registered_url_scheme_owner(scheme)`。折算层（`src/aurora/app/detail/shell_integration_translate.h`，零平台头）负责 RFC 3986 方案文法（`ALPHA *( ALPHA / DIGIT / "+" / "-" / "." )`）与保留方案拒收（`http` / `https` / `file` / `mailto` / `ftp` / `ftps` / `tel` / `sms` / `data` / `javascript` / `about` / `ws` / `wss` / `ssh` / `urn` / `ldap` / `gopher` / `news`），三平台桥共用同一份判定；文法非法与保留方案都落 `general-invalid-argument`，但 message 分别点名「不符文法」与「属保留方案」，而不是同一句笼统失败。

- **注册落点全为用户级**：Windows 写 `HKCU\Software\Classes\<scheme>`（`URL Protocol` 标记 + `DefaultIcon` + `shell\open\command` 的 `"<exe>" "%1"`），不碰需要提权的 `HKLM`；Linux 写 `$XDG_DATA_HOME/applications/aurora-url-<scheme>.desktop`（`MimeType=x-scheme-handler/<scheme>`）并在 `$XDG_CONFIG_HOME/mimeapps.list` 的 `[Default Applications]` 登记 `x-scheme-handler/<scheme>=<desktop id>`——方案处理器按定义就是「该方案唯一的处理器」，这条与 §8.14 文件关联的「不抢默认」边界不冲突；macOS 的 `CFBundleURLTypes` 是**包内静态声明**，运行期只在已声明时刷新 Launch Services 登记，不在 `.app` 包内或未声明时返回 `url-scheme-failed` 并点名 `CFBundleURLTypes`（能力位仍 true——机制在、桥已接）。
- **撤销先验归属**：`unregister_url_scheme` 先查当前归属——归属为空视为**幂等成功**；归属是别的应用则**一个字节都不改**并返回 `url-scheme-failed`、message 带上对方的命令模板 / desktop id。「撤销」不得越过别人的登记。macOS 没有按方案撤销的公开 API，故撤销在验明归属后如实返回 `url-scheme-unsupported` 并提示从 `CFBundleURLTypes` 删条目重建包。
- **单实例是深链的另一半**：只补注册不补转交，用户点链接的观感就是「闪一个新的空窗口」。`SingleInstance::instance().acquire(identity)` 返回 `Primary` / `Forwarded` / `FallbackNewInstance`；`set_on_uri_received(cb)` 供首实例在存续期内接收后续唤起（重复登记替换旧回调），`poll()` 排空平台通道（**Linux 必须由应用每帧调用**；Windows / macOS 由消息泵推进、此函数为空操作），`release()` 幂等，`is_primary()` / `instance_key()` 可查。未登记回调时收到的 URI 留在队列里、不丢。
- **交付必须有人负责后果**：`Forwarded` 的语义是「已送达并确认」。Windows 用 `Local\AuroraInstance_<key>` 有名互斥量判首实例、隐藏消息窗上的 `WM_COPYDATA` 送 URI 并等 `Local\AuroraInstanceAck_<key>` 事件（3 秒超时）；Linux 把 URI 写进首实例的用户私有 Unix 套接字（4 字节长度前缀 + URI）并逐条等 `'A'` 确认。确认超时 / 对端已退出 / 找不到首实例窗口时**回落为 `FallbackNewInstance`**，「第二实例默默退出」这条路径被禁——它表现为「点了链接什么都没发生」。macOS 由 Launch Services 保证同一 `.app` 只有一个运行实例、唤起经 `kAEGetURL` 直接投递到本进程，故此平台 `acquire` 恒报 `Primary`（没有第二个进程可转交，「已转发」在这一平台不存在）。
- **本机通道要挡住同机其他用户**：Linux 的目录取 `$XDG_RUNTIME_DIR`（缺失时退回 `$HOME/.cache/aurora/runtime`），以 `0700` 创建；锁文件 `flock`、套接字 `chmod 0600`，服务端还会用 `SO_PEERCRED` 复核对端 uid——**不得用 `/tmp` 下的可预测名字**（否则同机其他用户可以预先占住该名字做拒绝服务，或抢先监听那个套接字接收本应用的 URI）。Windows 有名互斥量落在 `Local\` 命名空间、macOS 唤起通道由 OS 兜底，无需额外处理；这一不对称在头注释里写明。
- **转交来的 URI 是不可信输入**：本层只从命令行参数（不含 argv[0]）里提取第一条合法 URI（方案文法合法、长度 ≥ 2 以避开 Windows 盘符 `C:`、`:` 后不是反斜杠），**只交给既有的 `Navigator::open_uri` 走路由注册表**；命中不到路由的行为沿用导航层现状（本层不替它兜底），也**不把 URI 拼进任何待执行的命令行**。
- **实例键必须稳定**：`derive_instance_key(executable_path)` 规范化分隔符、词法消解 `.` / `..`、Windows / macOS 大小写折叠、存在时解析符号链接，然后取 FNV-1a 64 的 16 位十六进制；**不混入版本号、mtime 或命令行内容**——键一变，互斥量与锁文件就认不出自己，表现为「每次都当成首个实例」。`AppIdentity.instance_key` 显式给出时以调用方值为准（可用于同一可执行文件按配置区分实例）。

回归：`utest_url_scheme`（文法通过 / 数字开头 / 下划线 / 冒号被拒；保留方案点名拒因；注册 / 归属 / 幂等撤销；异主撤销零改动且报出对方；无后端 `unsupported`）+ `utest_single_instance`（三种结局互不顶替、首实例命令行 URI 入队、回调替换、`poll` 按到达序交付、实例键稳定性与规范化、通道故障不改状态、`release` / `clear_all` 幂等）+ `utest_shell_integration_translate`（方案文法与保留名单、命令行 URI 提取、`Exec=` 引用、桌面条目与 INI 解析）。真机：`aurora_verify_url_scheme`（注册后系统查询承认归属、异主撤销被拒且原登记不变、撤下后归属回空、二次撤销幂等）。

### 8.14 文件关联（`app/file_association.h`）

`associated_application(extension)`（当前实际生效的归属：`application` + `source`）、`register_file_association(declaration, identity)`（声明本应用可处理某扩展名与 MIME 类型）、`unregister_file_association(extension, identity)`（撤销本应用的声明）。

- **立场是「查询 + 声明候选」，不是「抢占默认」**。默认处理程序属用户偏好且抢占不可逆，是越界动作；这也与本仓库既有的同源判例一致（`tools/servers/aurora_mcp.cpp` 明确拒绝写入自启动目录以防 confused deputy——「写到 OS 会自动生效的位置」是需要显式授权的事，不是库该代劳的事）。具体到各平台：
  - **Windows**：只写**用户级** `HKCU`——ProgID（`HKCU\Software\Classes\Aurora.<stem>.<ext>`，含 `shell\open\command` 与 `DefaultIcon`）、应用级 `HKCU\Software\AuroraApplications\<stem>\Capabilities\FileAssociations` 与 `HKCU\Software\RegisteredApplications` 的登记值，写完调 `SHChangeNotify(SHCNE_ASSOCCHANGED)` 刷新壳缓存。**只写 ProgID 不行**：Windows 自 Win8 起不允许以编程方式设置默认处理程序，且不登记 Capabilities 时本应用根本不会出现在「打开方式」列表里——只写 ProgID 的实施会得到「注册成功但列表里没有我」的假阴性。
  - **macOS**：由 UTI + Launch Services 查询（`LSCopyDefaultApplicationURLForContentType`，`source = "launch-services"`）；声明侧要求 `CFBundleDocumentTypes` 已有静态条目，运行期只能刷新 Launch Services 登记（`LSRegisterURL`），不在 `.app` 包内或未声明时返回 `file-association-failed` 并点名 `CFBundleDocumentTypes`；撤销同理如实报「从包内删条目重建」（没有运行期撤销 API）。
  - **Linux**：归属取决于桌面条目数据库——查询读 `$XDG_CONFIG_HOME/mimeapps.list` 的 `[Default Applications]`（`source = "mimeapps.list"`）；声明写 `$XDG_DATA_HOME/applications/aurora-file-<stem>.desktop`（`MimeType=` 合入）并在 `mimeapps.list` 的 **`[Added Associations]`（候选）**登记，**绝不写 `[Default Applications]`**（默认归用户）；撤销只从 `[Added Associations]` 摘掉本应用并把本应用桌面条目的 `MimeType` 减掉该项，别人的条目零改动。
- **查询只答「当前实际生效的归属」，并在 `source` 里点明来源**（`windows-assocquery` / `launch-services` / `mimeapps.list`）。系统默认与用户另层偏好（Windows 的用户选择、macOS 的历史关联列表）不混成一次查询——混了就必须回答「谁覆盖谁」，而那在不同 Windows 版本上还不是同一个答案。**空集合不是错误**：没有关联时返回空 `AssociationInfo` 配 `Ok`。
- **词汇表不另起炉灶**：`include/aurora/app/mime_types.h` 是剪贴板与系统拖放共用的 MIME 唯一真源；本层只补「扩展名 → MIME」这一方向（`mime_type_for_extension`，`constexpr`），未登记扩展名可让调用方在声明里自带 MIME。两张表若各自演化，同一扩展名迟早查出两个 MIME。
- **扩展名规范化**（折算层）：去掉一个前导点、ASCII 小写；空串、孤立点、含路径分隔符或内嵌点一律拒收（`general-invalid-argument` 并点名原值）。`.PNG` / `png` / `PNG` 折叠为同一键。
- **撤销先验归属**：本应用没声明过该扩展名 → 幂等成功；别的应用声明过 → 本函数只摘本应用的登记，不动别人的。缺失可执行路径时无法拼出命令模板 / 无法验归属，直接 `general-invalid-argument`。

错误：能力缺位 `file-association-unsupported`；机制在但没落地 `file-association-failed`（detail 点名注册表 / Launch Services / 目录不可写）。两者都 `retryable = false`。

回归：`utest_file_association`（规范化折叠与非法拒收、MIME 方向映射与显式覆盖、缺身份拒收、桥原样透传、无后端 `unsupported`、撤销验归属）+ `utest_shell_integration_translate`。真机：`aurora_verify_file_association`（声明后可查、撤销后回基线、`[Default Applications]` / 系统默认处理程序逐字节不变、探针自建的应用级登记收尾删除）。

### 8.15 登录项（`app/run_at_login.h`）

`RunAtLoginStatus{Enabled, Disabled, Unsupported}`、`RunAtLoginState{status, detail}`、`run_at_login(identity)` 与 `set_run_at_login(bool, identity)`。

- **三态不能压成布尔**：「OS 侧此刻没让我自启」至少有四种成因——从未设置、用户手动禁用、该平台无此机制、查询本身失败。布尔会把后三种并成同一个 `false`，应用就分不清「我调一下就能开」和「这台机器不可能」。
- **`Disabled` 是「机制在、条目在 / 未设，但此刻不生效」**，与 `Unsupported` 互不顶替：用户手工禁用时条目**仍然存在且带禁用标记**，查询应报 `Disabled`（Windows 的 `StartupApproved\Run` 首字节 bit0 为 0 即属此形态，detail 点明「在 Windows 启动设置里被禁用」），写入也不该把它当成「没设置过」而抹掉。`Unsupported` 必带 detail 点名成因；`Enabled` 的 detail 为空；`Disabled` 可按平台附一句成因。
- **平台落法**：Windows 写 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`（值名为可执行文件 stem，命令模板是「exe + 逐参数安全引用的命令行快照」）——**不用 `HKLM`**（需要提权，属动用户机器的越界动作）；显式开启会清掉 `StartupApproved\Run` 里的禁用记录（否则 Run 值写了也不生效），关闭只删 Run 值、**保留** StartupApproved 记录。Linux 写 `$XDG_CONFIG_HOME/autostart/aurora-autostart-<stem>.desktop`，启用与禁用**表达在同一个文件里的开关键**（`Hidden=`，若原文件带 `X-GNOME-Autostart-enabled` 则同向同步），**不做「删文件当禁用」**——删掉会同时抹掉用户手工禁用留下的那条记录；两态的差异只在开关键，其余行原样保留。macOS 经 `SMAppService`（macOS 13+，要求 bundle）；沙箱形态如实报 `Unsupported` 并点名原因；`RequiresApproval`（已登记但用户尚未在系统设置里放行）按 `Disabled` 报——OS 此刻确实不会启动本应用。
- **身份前提**：`set_run_at_login` 要求 `AppIdentity` 至少有可执行路径或 bundle identifier；都缺时 `general-invalid-argument`（不能盲写一个没有命令的条目）。机制缺位 `run-at-login-unsupported`，机制在但这一回没写进去 `run-at-login-failed`（detail 点名注册表被拒 / 登录项服务拒绝 / 自动启动目录不可写）。

回归：`utest_run_at_login`（三态互不顶替、`Unsupported` 必带 detail、查询与写入原样走桥、空身份拒写、平台失败透传、无桥如实 `Unsupported`）+ `utest_shell_integration_translate`（桌面条目开关键翻转只改键、不删文件）。真机：`aurora_verify_run_at_login`（启用后 OS 侧出现、用户禁用形态报 `Disabled` 且条目仍在、关闭后删除且不碰其它条目、逐值还原基线——Windows 侧另核对命令行快照里带空格的参数仍被正确引用）。

---

## 9 偏好与存储

### 9.1 Preferences

`Preferences`（`preferences/preferences.h`）是键值持久化门面：类型化读写，`watch<T>` 返回只读句柄 `ReadOnlyState<T>`。

| 成员 | 说明 |
|:---|:---|
| `Preferences(file)` / `Preferences()` | 绑定配置文件路径即获得持久化；无路径时为内存模式 |
| `at(file, opts)` / `with_location(name, dir = default_config_dir(), opts)` | 文件模式便捷静态构造：指定完整路径 / 在 `dir` 下按 `name`（自动补 `.json`）落位（`:85` / `:91`） |
| `instance(name = "app")` / `instance(name, dir)` / `instance_at(name, file)` | 按名注册表的进程级单例（懒构造、线程安全；同名重复调用返回同一实例，`:102`–`:108`） |
| `default_config_dir()` | 解析平台默认配置目录：XDG_CONFIG_HOME → LOCALAPPDATA(Windows) → HOME/.config → 当前工作目录（`:112`） |
| `is_persistent()` / `file_path()` | 持久化状态与路径查询（`:115` / `:118`） |
| `last_load_error()` | 上次加载错误（`:121`） |
| `group(name) -> Group` | 命名空间分组（`:181`） |
| `flush()` / `reload()` | 写盘 / 重载，返回 `Result<void>`（`:210` / `:213`） |
| `keys()` / `contains(key)` / `remove(key)` / `clear()` | 键集合操作（`:218`–`:227`） |
| `get<T>(key, fallback)` / `set(key, value)` | 类型化读写；`get` 在键缺失或类型不符时回退 `fallback`，`set` 只更新内存并推送订阅者 |
| `watch<T>(key, fallback)` | 惰性创建并缓存该键的只读句柄 `ReadOnlyState<T>`；初始值为当前存储值或 `fallback`，此后 `set` / `reload` 自动推送 |

未绑定文件时为**内存模式**，写盘返回 `prefs-not-persistent` 错误（slug 见 [`ERROR_CATALOG.md`](../ERROR_CATALOG.md)）。

**`watch` 是只读通道，不是双向绑定。** 同键同类型重复调用返回**同一来源**（多处 watch 共享推送）；同键换类型（`watch<int>` → `watch<std::string>`）则重建来源，旧句柄停在旧类型、不再收到推送。推送方向只有一个：`set` / `remove` / `clear` / `reload` 改存储后写回句柄，句柄本身没有写入口——修改配置只走这些命令，落盘仍须 `flush()`。表单草稿由应用自己的 `State` 保存，提交时显式 `set(key, value)` 再 `flush()`；本类不提供读写双向绑定。

两条交付口径：① 推送在**写入调用方线程**上、`Preferences` 互斥锁**外**同步发生——订阅回调里可以安全地再调 `get` / `set`，不会自锁；② 推送值按该句柄注册时的 `T` 宽容读——存储侧换成不兼容类型或键被删除时，句柄收到的是注册时的 `fallback`（不抛错、不清存储），故「删除 + 旧句柄」表现为回退默认值而非句柄失效。

`flush()` 把内存快照写盘（写临时文件 + 原子 `rename`，期间持 `<file>.lock` 跨进程文件锁）；`reload()` 从文件重读、按「版本化 LWW + 墓碑 + 全局清空纪元」合并后推送到全部已订阅句柄。两者都返回 `Result<void>`，内存模式下返回错误；`set` 从不隐式写穿文件。

### 9.2 Storage

`Storage`（`storage/storage.h`，命名空间 `aurora::storage`）是记录级存储抽象，支持 JSON 与二进制载荷、异步卸载与变更通知。

**构造与默认实例**

| 方法 | 说明 |
|:---|:---|
| `create(FilesystemOptions = {}) -> Result<Storage>` | 打开缺省文件系统后端（零额外依赖，始终可构造）；打开失败返回 `storage-backend-unavailable` 错误（`:28`） |
| `create(SqliteOptions) -> Result<Storage>` | SQLite 后端（**需 `AURORA_ENABLE_STORAGE_SQLITE=ON`**，默认 OFF 时该重载不声明）：单文件库或 `:memory:`（`in_memory`），文件库默认 WAL（`wal`）；路径空 → `default_config_dir()/"aurora_storage.db"`；打开失败返回 `storage-backend-unavailable` |
| `create(unique_ptr<StorageBackend>) -> Storage` | 注入任意后端（自定义 / SQLite / 测试 Memory），对标 `Application(Scene, unique_ptr<Surface>)`（`:31`） |
| `create(unique_ptr<StorageBackend>, StorageEncryptionOptions, key_file) -> Result<Storage>` | 注入任意后端并施加静态加密（自定义后端同样获得封存能力）；封存器装配失败返回 `storage-crypto-unavailable` |
| `set_default(Storage)` / `default_instance()` | 可选的进程级默认实例（对标 `Preferences::instance`，`:156`–`:157`） |

**同步 API**

| 方法 | 说明 |
|:---|:---|
| `put(id, const Json&)` / `get(id)` / `remove(id)` / `list()` / `contains(id)` / `clear()` | JSON 记录 CRUD（`:34`–`:39`） |
| `put(id, const StorageBytes&)` / `get_bytes(id)` | 二进制载荷（`:43`–`:44`） |
| `get_value(id)` | 返回原始 variant `StorageValue`（Json 或 bytes，`:45`） |
| `put_record(id, const StorageRecord&)` / `get_record(id)` | 信封级记录读写（`:48`–`:49`） |
| `put<T>(id, const T&)` / `get<T>(id)` | 类型化便捷层（`StorageStorable<T>` 约束，`:64`–`:125`）：自动信封化类型名 / 版本 / 编码（JSON 或二进制，按 `StorageBinarySerializable<T>` 分派）；`get<T>` 返回 `Result<T>`，类型不匹配报 `storage-type-mismatch`、编码不支持报 `storage-encoding-mismatch`；存储版本**低于** `storage_version(const T*)` 时自动经 `migrate_storage(old_version, const T*, payload)` 升版迁移，**高于**时经 `downgrade_storage(new_version, const T*, payload)` 降版（无钩子报 `storage-version-unsupported`） |

三个定制点（`serializable.h`）均以 `const T*` 指针实参触发 ADL，用户在 T 所在命名空间定义非模板同名函数即可覆盖（零参模板调用依赖「显式模板实参参与 ADL」，GCC/MSVC 未实现，故不用）：

- `storage_version(const T*) -> std::uint32_t`：默认恒 1。
- `storage_type_name(const T*) -> const std::string&`：默认 typeid 短名（static 缓存零分配）。
- `migrate_storage(std::uint32_t old_version, const T*, Json|StorageBytes) -> Result<Json|StorageBytes>`：升版钩子，默认恒等返回。
- `downgrade_storage(std::uint32_t new_version, const T*, Json|StorageBytes) -> Result<Json|StorageBytes>`：降版钩子，**默认返回 `storage-version-unsupported` 而不是恒等透传**。

**双向版本的纪律（为什么降版默认是错误）**：只有升版时，旧版客户端读到新版写的数据会走到「没有迁移钩子」的分支，按老结构去解析新载荷——解析很可能「成功」并得到错数据，这比读不出来更糟（错数据会被当真值继续写回）。故 `get<T>` 在记录版本高于当前版本时显式走降版钩子，而默认实现直接报 `storage-version-unsupported`（detail 点名记录版本），把选择权交回宿主：要么提供 `downgrade_storage` 把新结构折回当前版本，要么升级读取端；记录本身不被改写。二进制线同口径（两条 `get<T>` 分支各接一次）。断言在 `utest_storage`：`newer_version_record_needs_a_downgrade_hook`（无钩子 → 该错误码；有钩子 → 折回后正常读出）与 `binary_record_newer_version_needs_a_downgrade_hook`（二进制线同判）。

**异步 API**（返回 `aurora::Task<...>`，见 [`02-state.md`](02-state.md) §5）

`async_put` / `async_get` / `async_get_value` / `async_remove` / `async_list`（`:53`–`:58`）。

**事务与变更通知**

- `transaction(std::function<Result<void>(Storage&)>) -> Result<void>`（`:61`）：跨记录事务。
- `on_change(StorageChangeCallback) -> aurora::Subscription`（`:153`）：变更订阅，返回 RAII 句柄。

**后端抽象**：`storage/storage_backend.h` 定义后端接口，`fs_backend.h`（文件系统）与 `memory_backend.h`（内存）是两个恒编译实现，`sqlite_backend.h`（`SqliteBackend`，opt-in：`AURORA_ENABLE_STORAGE_SQLITE`）是第三后端——真事务（`BEGIN IMMEDIATE`/`COMMIT`/`ROLLBACK`，嵌套加入同一事务）、二进制载荷 BLOB 内联（`blob_ref` 恒空，无 sidecar）、`contains` 走 SELECT EXISTS、`clear` 单语句 DELETE、`flush` 做 WAL checkpoint；`serializable.h` 定义可序列化概念，`storage_types.h` 定义 `StorageRecord` / `StorageValue` / `StorageBytes` / `FilesystemOptions` / `SqliteOptions`。

存储相关错误码：`storage-backend-unavailable`、`storage-record-not-found`、`storage-record-corrupt`、`storage-type-mismatch`、`storage-encoding-mismatch`、`storage-io-error`、`storage-crypto-unavailable`、`storage-decrypt-failed`（见 [`ERROR_CATALOG.md`](../ERROR_CATALOG.md)）。

**静态加密**（`storage/storage_crypto.h`）

三个层次，从「零代码」到「全自定义」：**可选**（`StorageEncryptionOptions::enabled`，缺省关闭）、**可插拔**（`StorageSealer` 抽象接口）、**可定制**（`custom_sealer` 非空即完全接管算法与线格式）。加密在门面层装配，后端完全不知道密钥与算法存在——`SealedBackend` 装饰真实后端，写路径把载荷封成 `StorageBytes` 并标编码 `Sealed`，读路径解封后还原原始编码。因此换后端（文件 / SQLite / 自定义）与换算法互不牵连，事务内的写也不会绕过封存（事务体拿到的是装饰器而非内层后端）。

| 装配路径 | 主密钥来源 | 说明 |
|:---|:---|:---|
| `FilesystemOptions::encryption` | `key_source = Keystore` | 密钥标识 `<resolve_root(opts)>/.aurora_master.key`：Windows 为落盘密钥文件，Linux 为 Secret Service 条目 `id`，macOS 为登录钥匙串 `kSecClassGenericPassword` 条目 `org.aurora.StorageMasterKey`（account = 该路径）；首次使用自动生成 |
| `SqliteOptions::encryption` | `key_source = Keystore` | 密钥标识 `<库路径>.key`（Windows 落盘 / Linux Secret Service 条目 / macOS Keychain 条目），首次使用自动生成 |
| 任意后端 | `key_source = HostProvided` | 宿主给定 32 字节主密钥：无密钥库平台的唯一出路 |
| 任意后端 | `custom_sealer` | 宿主实现 `StorageSealer`，算法、密钥管理、线格式全部自负 |

- **能力查询而不猜测**：`storage_crypto_capabilities()` 返回 `{cipher, keystore, cipher_backend, keystore_backend}`，后端名恒为静态字符串。缺能力时 `Storage::create` **直接失败**并报 `storage-crypto-unavailable`，绝不静默降级为明文落盘。
- **内置算法** = AES-256-GCM（96 位 nonce / 128 位标签），经平台密码学栈实现：Windows 走 CNG（`BCRYPT_AES_ALGORITHM` + GCM 链模式，不引入任何第三方库），非 macOS 的 unix 走运行期 `dlopen` 的 libcrypto（**不进构建依赖**：一个可选的存储加密不该反向拖进整套密码学库，且它在 macOS 上并非系统库），macOS 走内置 `CommonCrypto` / `libSystem`（**不引入第三方依赖、也不走 dlopen**：macOS 26 的 dyld 对第三方签名的 libcrypto 判「unsafe way」加载并强制 abort 整个进程，故 macOS 不碰 libcrypto；`cipher_backend = "commoncrypto"`）。CommonCrypto 没有公开的 GCM 模式 API，本仓用 `CCCryptorCreateWithMode(kCCModeECB)` 做单块 AES 变换、仓内按 NIST SP 800-38D 实现 GHASH（位反射乘 + `nonce||0x00000002` 起始计数器）拼出 AES-GCM，NIST 已知答案向量（空明文 / 16 字节块 / 60 字节明文 + 20 字节 AAD，及篡改标签/AAD 被拒）由 `utest_storage_crypto` 钉住。三次封存三次随机 nonce，同一明文不会产生相同密文。
- **密钥库**：Windows 用 DPAPI（`CryptProtectData`，用户作用域）把主密钥封装后落盘，故密钥文件本身跨用户不可读。Linux 用 Secret Service：运行期 `dlopen` `libsecret-1.so.0`（不引构建依赖），按固定 schema `org.aurora.StorageMasterKey` 的字符串属性 `id`（即密钥标识）以 `application/octet-stream` 二进制条目存取 32 字节主密钥；库与 GLib/`SecretSchema` 的 ABI 在 TU 内按公开布局自声明，缺失 libsecret 或会话总线不可用时 `keystore_available()` 为假、`keystore_backend = "none"`。macOS 用 Keychain（`Security.framework`，链接 `-framework Security`）：`kSecClassGenericPassword` 条目 service 固定 `org.aurora.StorageMasterKey`、account 为密钥标识（路径串），32 字节主密钥以 `kSecValueData` 存取，`SecItemCopyMatching` / `SecItemAdd` / `SecItemUpdate` / `SecItemDelete` 都在进程内直调（不落盘、不走 dlopen），create 侧以互斥量串行且遇 `errSecDuplicateItem` 回读既有密钥；缺省钥匙串不可用（无登录会话 / 钥匙串锁定）时 `keystore_available()` 为假、`keystore_backend = "none"`，缺位形态下 `HostProvided` 都是可用替代路径。
- **认证绑位置**：AAD = 魔数 `AURS` + 格式版本 + marker（原始编码）+ 记录 id。把某条记录的密文挪到另一个 id 下直接认证失败（`storage-decrypt-failed`），而不是解出错乱数据。错主密钥、篡改密文、换封存器同样走这一条。
- **与历史数据的相容**：编码不是 `Sealed` 的记录（启用加密之前写入的）原样透传可读，下次写入时才被封存——给已有存储打开加密不会废掉存量数据。反之用「不加密」打开一份含封存记录的存储，读该记录报 `storage-crypto-unavailable`（点名「缺封存器」），而不是含糊的编码不匹配。
- **不加密是硬默认**：`enabled = false` 且无 `custom_sealer` 时落盘形态与引入加密前逐字节同构（`utest_storage_crypto` 的 `store_without_encryption_stays_plaintext` 按「盘上能找到明文」钉死这一点）。

**待建**：Preferences 的静态加密不在本轮范围内——`Preferences::instance()` 返回引用、没有错误通道，密钥不可用时无法向宿主汇报；且「解不开就重建」会静默销毁用户设置。需要先补错误通道与恢复策略，再谈加密该档。

### 9.3 ScrollStorage

`ScrollStorage`（`app/scroll_storage.h`）是滚动位置注册表：`restore_key → offset`，让滚动容器在重建 / 重启后回到原位置（对标 Flutter `PageStorage` + Android `rememberSaveable`）。

| 成员 | 说明 |
|:---|:---|
| `instance()` | 进程级单例（main-thread only；单线程 UI 故不加锁） |
| `write(key, offset)` / `read(key)` | 会话内读写。`write` 只动内存 map（滚动热路径零 JSON / 零磁盘）；`read` 内存优先，缺失且已 `attach` 时**懒回读** `Preferences` 并缓存 |
| `clear(key)` / `clear_all()` / `size()` | 清除单个键（对持久化侧打墓碑，随下次 `sync` 删除）/ 全量重置（测试用） |
| `attach(prefs)` / `detach()` / `attached()` | 绑定/解绑持久化后端（非拥有）。`attach` 不做全量预热枚举——读取走懒回读，避免大配置文件在注入时被整体搬运 |
| `sync()` / `pending_writes()` | 把待落盘改动（值 + 墓碑）**批量**写穿 `Preferences` 内存；文件落盘仍由 `Preferences::flush()` 决定。未 `attach` 时为空操作且不丢内存值。同键反复写只占 1 条待落盘（按**键数**而非滚动次数付费） |
| `Scope`（RAII） / `current_scope()` | 多窗口作用域：内部键为 `scope + 0x1f + key`；同值重复构造走零分配快路径 |
| `claim(key, owner)` / `release` / `owner_count` | 键认领：同一键被**不同持有者**认领时提示一次（`Diagnostics::warn`），运行语义为「后写覆盖、最后活跃者为准」 |

**数据落点**：`Preferences::group("scroll_positions")` 下，键为作用域化后的完整键。

**多窗口隔离**：`BuildContext` 不携带窗口标识，故由 `WindowHost::render_frame` 在渲染入口构造 `ScrollStorage::Scope`（作用域 = 本窗口 id 的字符串形式）；无头 / 无 `WindowHost` 的路径（`TestController`、golden、单窗口用法）作用域为空，退化为全局单桶，行为与不隔离时一致。

**恢复时机**：控件在**首次可滚动布局**恢复（`Scroll` 判 `content_h_ > viewport_h_`，虚拟化控件判 `max_scroll_offset() > 0`）——不可滚动时保持等待，避免先夹到 0 后真正可滚动时再也恢复不了；恢复只生效一次，用户主动滚动后不再被回拉。控件侧契约见 [`04-widget.md`](04-widget.md) §3.3。

**示例与验收**：`examples/demos/demo_scroll_restore.cpp`、`tests/integration/itest_scroll_restore.cpp`。

---

## 10 性能观测

| 头文件 | 能力 |
|:---|:---|
| `perf/counters.h` | 渲染计数器（`RenderCounters`，PROFILING 门控） |
| `perf/perf_log.h` | 性能日志与 `snapshot_json()` |
| `perf/perf_session.h` | 性能采集会话 |
| `perf/profiler.h` | 插桩 profiler |
| `perf/scroll_bench.h` | 滚动基准 |
| `perf/stopwatch.h` | 计时器 |
| `perf/trace_writer.h` | 轨迹写出 |
| `app/perf_overlay.h` | 屏幕性能叠加层（`PerfOverlay`，经 `Application::set_overlay` 注入） |

`FrameStats`（`app/perf_overlay.h`）的读数为**方法**：`fps()` / `avg_frame_ms()` / `worst_frame_ms()` / `jitter_ms()` / `percentile_ms(p)`（`p ∈ [0,1]`，任意百分位帧时间）/ `dropped_frame_count()` / `dropped_frame_ratio()` / `hitch_count()` / `idle_frame_count()` / `total_frames()` / `frame_budget_ms()` / `is_stale()` / `stale_duration_ms()`（后两者为停帧陈旧语义，见 `ARCHITECTURE.md` §10.1），以及 `layout` / `paint` / `present` 三相位环形缓冲（`avg_layout_ms()` / `avg_paint_ms()` / `avg_present_ms()`）。

`aurora::debug::perf_snapshot()`（§11.2）把上述方法映射为 **JSON 键**输出——键名与方法名不同：`p50_ms` = `percentile_ms(0.5)`、`p99_ms` = `percentile_ms(0.99)`、`dropped_frames` = `dropped_frame_count()`、`dropped_ratio` = `dropped_frame_ratio()`、`hitches` = `hitch_count()`、`idle_frames` = `idle_frame_count()`，另含 `fps` / `avg_frame_ms` / `worst_frame_ms` / `jitter_ms` / `total_frames` / `frame_budget_ms` 同名键与 `perf_log` 子对象。引用读数时勿把 JSON 键当成 C++ 成员。

`PerfOverlay` 以 `stats_line3()` 展示 `wakeups_per_sec()` / `sleep_ratio()` 等帧节流读数。

---

## 11 调试门面（`aurora::debug`）

`aurora::debug`（头 `include/aurora/debug/debug_backend.h`，经 `aurora.h` 单一入口暴露）为真实后端调试能力提供统一薄封装入口，不搬迁任何生产子系统引擎（Inspector / Diagnostics / perf 留原地）。其中**调试能力函数**门控 `AURORA_ENABLE_DEBUG`：Release 下不产出调试代码——`capture` 返回 disabled 错误、`surface_state` 返回 unavailable JSON；**输出目录 API**（`set_output_directory` / `output_directory` / `resolve_output_path`）与 **feature 宏运行时查询**（`feature_flags` / `feature_flags_json`，声明于独立头 `include/aurora/debug/feature_flags.h`，见下表）无调试内部依赖，不受该门控、始终可用（见下表与「门控与 ODR 安全」段）。

| 能力 | 说明 |
|:---|:---|
| `CaptureSource{ Framebuffer, OnScreenWindow }` | 截图源。`Framebuffer` = 软件帧缓冲（全后端通用、确定性）；`OnScreenWindow` = 真实屏幕窗口（含 OS 装饰，尽力；macOS 原生后端取内容视图、不含标题栏；Wayland / Headless 不支持） |
| `capture(Surface&, path, src = Framebuffer) -> Result<bool>` | 自动建父目录后转发 `Surface::save_snapshot` 或 `Surface::capture_window` |
| `set_output_directory(dir)` / `output_directory()` / `resolve_output_path(path)` | 输出目录 API（无调试内部依赖，始终可用）；默认 `current_path()/aurora_debug` |
| `feature_flags() -> FeatureFlags` / `feature_flags_json() -> Json` | 编译期 feature 宏开关运行时查询（始终可用，编译期常量快照）。强类型结构体字段 + JSON 导出（键 = 完整宏名）。C++ 侧宏镜像单点收口于 `src/aurora/debug/feature_flags.cpp`，应用代码零 `#ifdef`（需求 SPEC.PLATFORM.ZERO-IFDEF.001） |
| `surface_state(const Surface&) -> Json` | `width` / `height` / `scale_factor` / `frame_count` / `clear_color` / `should_close` / `has_native_window`。`frame_count` = 该 Surface 的已上屏帧数，各后端在自身 `present()` 内自增：Headless / Win32 / Glfw / D3D11 / X11 / Wayland / macOS / WASM 与三个 wgpu 型均有值，跨后端比对读数前须先确认该后端是否计数 |

**门控与 ODR 安全**：API 头**始终声明**，调试能力函数的 `.cpp` 体按 `AURORA_ENABLE_DEBUG` 裁切（例外：输出目录三函数的定义不裁切、无条件编译，与「始终可用」一致）；`Surface::save_snapshot` / `capture_window` 默认实现按运行时 `data()` 判空（宏无关），后端专属截图体门控。两函数在 `Surface` 上**始终声明**（vtable 槽稳定，属 `Surface` 契约）。Win32 家族两路（`Win32Surface` GDI 上屏 / `D3D11Surface` GPU 上屏，共用 `Win32Host` 宿主，经共享 `detail::capture_window_by_hwnd` 走 PrintWindow 路径）、X11、GLFW 在 `AURORA_ENABLE_DEBUG` + 对应后端下覆写 `capture_window`（GLFW：Windows 经原生 HWND 走 PrintWindow 含非客户区；X11/Wayland/Mac 走 GL 帧缓冲读回——软件路径先重放上一帧再 `glReadPixels`，GPU 路径经 `GpuGlRhi::read_pixels`，得客户区 framebuffer 尺寸画面，须在某次 present 之后调用）；macOS 原生 `MacOSSurface` 走内容视图缓存位图（`bitmapImageRepForCachingDisplayInRect:` + `cacheDisplayInRect:toBitmapImageRep:` → PNG，客户区、不含标题栏；不经 WindowServer 抓屏，故背景图形会话可用且无需屏幕录制授权）；Headless/Wayland 保持 unsupported（Wayland 客户端无法截图，属安全限制）。

`Surface` 另新增虚函数 `framebuffer_size()`（默认返回逻辑 `size()`）：`save_snapshot` 以它作 PNG 宽高；按 DPI 物理分辨率分配缓冲的后端须覆写返回物理像素，避免缩放比 ≠ 1 时 PNG 尺寸与像素数据错位。`native_handle()` 为 `const`（只读查询），**基类默认返回 `nullptr`**；真实窗口后端必须覆写为宿主原生句柄——Win32 家族两路（`Win32Surface` GDI 上屏 / `D3D11Surface` GPU 上屏，共用同一 `Win32Host` 宿主）**均**覆写为 `hwnd()`。上表 `surface_state()` 的 `has_native_window` 即由它非空判定，漏覆写会让真实窗口后端**恒报 false**，故由 `utest_native_surfaces` 的 `windows_family_native_handle_contract` 类型级守门。

### 11.1 可视化调试叠层

`include/aurora/debug/debug_paint.h`（经 `aurora.h` 暴露），全部门控 `AURORA_ENABLE_DEBUG`，Release 下体为零开销 no-op。

| 成员 | 说明 |
|:---|:---|
| `DebugPaintFlags{ layout_guides, relayout_boundaries, layer_borders, repaint_highlight, overdraw }` | 运行时叠层开关（bool，默认全 false） |
| `set_flags(...)` / `flags()` / `any_flag_enabled()` | 全局开关读写 |
| `current_debug_frame()` / `bump_debug_frame()` | 调试帧计数（`repaint_highlight` 时序判定用） |
| `paint_debug_overlays(Painter&, const Widget& root, const Rect& root_bounds, const BuildContext&)` | 在 `Window::present_root` 全树绘制后调用，按开启的 flag 统一绘制 5 个叠层。**部分裁剪帧（`plan.clip_logical` 非空）时调用点位于 `push_clip` / `pop_clip` 裁剪域之内**，叠层与脏区同域——半透明引导框若在 `pop_clip` 后整窗叠加，会在脏区外对上帧已叠加过的像素二次混色，破坏「脏区外零改写」不变量 |
| `DebugOverlayStats` / `overlay_stats()` / `reset_overlay_stats()` | 叠层绘制计数（测试断言用） |
| `widget_picker(root, root_bounds, ctx, screen) -> DebugPickResult` | 复用 `Widget::hit_test_chain` 解析命中链；`DebugPickResult{ chain（root→最深，元素 `DebugPickNode{type_name, bounds}`）, hit }` |

叠层配色：`layout_guides` 青色盒、`relayout_boundaries` 品红盒、`layer_borders` 橙盒、`repaint_highlight` 循环色填充、`overdraw` 控件粒度暖色热力。

### 11.2 运行时信息导出

`include/aurora/debug/debug_runtime.h`，5 个薄封装 / 聚合门面，全部双门控 `AURORA_ENABLE_DEBUG`；Release 下统一返回 `{"available":false,"reason":"AURORA_ENABLE_DEBUG not enabled"}`。

| 函数 | 说明 |
|:---|:---|
| `widget_tree(const Node&) -> Json` | 薄封装控件树导出（引擎留 `inspector/`） |
| `perf_snapshot() -> Json` | 聚合 `FrameStats` 读数 + `PerfLog::snapshot_json()`（包为 `perf_log` 子对象） |
| `frame_phase_timeline(limit = 64) -> Json` | 复用 `FrameStats` 的 `layout` / `paint` / `present` 三相位环形缓冲；输出均值 + 最近 `limit` 帧 `recent_frame_ms`（最新在前）+ ASCII `flamegraph`（48 宽，`L` / `P` / `R`） |
| `why_trace(limit = 64) -> Json` | 输出 `mark_needs_layout` / `mark_needs_paint` 触发因果链。每条 `entry{ kind("layout"\|"paint"), type, frame, propagated }`；`propagated=false` 表示业务根因，`true` 表示引擎沿父链自动冒泡（在 relayout boundary 处截断） |
| `diagnostics() -> Json` | 只读封装 `Diagnostics::get_last_diagnostics()` |

`why_trace` 在 DEBUG 下经 `detail::record_dirty` 写入全局 ring buffer（cap 256，超界 `pop_front`）。`mark_needs_*` 的公开签名不变（委托私有 `*_impl(bool propagated)`），Release 热路径零开销。

> `aurora::debug` 命名空间下的全部公共自由函数由 `cmake/aurora_gen_debug_api.cmake` 从声明源 [`debug_api.toml`](../debug_api.toml) 自动生成到 `aurora_api.json` 的 `"debug"` 段（CMake configure 阶段）。新增或改名调试函数时，只改 `debug_api.toml` 再重跑 configure，无需在本文手列。

---

## 12 需求规格

### 12.1 SPEC.PLATFORM.ZERO-IFDEF.001 零 \#ifdef 跨平台 + 插件式平台扩展

**核心目标：** AI 无需处理平台分支。

```cpp
// 应用代码 100% 跨平台，零 #ifdef
au::App().title("My App").size(640, 480).view(std::move(root)).run();

// 平台差异封装在内部，提供显式运行时查询
if (au::platform().is_mobile()) { /* 移动端适配 */ }
```

**关键约束：**

- 应用层代码**绝不出现** `#ifdef _WIN32`。
- 平台差异通过**运行时查询**而非编译期宏。
- 所有平台差异封装在平台抽象层，对外暴露统一接口。
- 平台特定能力通过可选 trait / 插件显式启用。

**库内部无法回避的编译期剪裁**：平台 / 架构 / 位宽 / 编译器 / 能力分支一律使用 `core/platform.h` 的规范化目标宏（`AURORA_PLATFORM_*` / `AURORA_ARCH_*` / `AURORA_BIT_*` / `AURORA_COMPILER_*` / `AURORA_CAP_*`），**禁止直接书写 `_WIN32` / `__linux__` 等原生平台宏**。例外：该头自身、`third_party/`、CMake 脚本、`_WIN32_WINNT` 等 SDK 版本旋钮。

**自动化守护**：`tools/check/check_platform_macros.py`（CTest 用例 `check_platform_macros`）扫描 `include/` 与 `src/` 全部预处理条件（含续行），命中原生平台/架构/位宽宏即红灯；`core/platform.h` 自身按例外豁免，`_WIN32_WINNT` / `_WIN32_IE` 等 SDK 旋钮不在禁用集合。规范化宏（`AURORA_PLATFORM_*` / `AURORA_ARCH_*` / `AURORA_BIT_*` / `AURORA_BACKEND_*` / `AURORA_COMPILER_*` / `AURORA_CAP_*`）的分支密度仅打印报告、不设门槛，供平台抽象层演进时追踪趋势。编译器特性宏已收敛：`core/platform.h` 现提供 `AURORA_COMPILER_*`（GCC / CLANG / MSVC 三个 base 加 APPLE_CLANG / CLANG_CL / MINGW / EMSCRIPTEN 精化），库内原生 `__GNUC__` / `__clang__` / `_MSC_VER` / `__MINGW*` / `__apple_build_version__` 一律映射为后者，分支统一经 `AURORA_COMPILER_*`；原生编译器宏仅允许出现在 `core/platform.h` 自身（检查豁免）。**编译期能力宏已独立成族**：`core/platform.h` 提供**恒定义**的 `AURORA_CAP_*`（取值 0/1，回答「本 TU 可用什么能力」而非「目标是什么平台」），现仅 `AURORA_CAP_THREADS`——Emscripten 未开 `-pthread` 时为 0、其余目标为 1；原先散落的 `__EMSCRIPTEN_PTHREADS__` 直用一并归入该宏。

**版本常量**（`core/version.h`）：`AURORA_VERSION_MAJOR` / `MINOR` / `PATCH`（数字分量，CMake `project(VERSION)` 注入）、`AURORA_VERSION_SUFFIX_STR` + `AURORA_HAS_VERSION_SUFFIX`（semver 预发布后缀，来自 CMake 缓存变量 `AURORA_VERSION_SUFFIX`）、合成宏 `AURORA_VERSION_STRING`（完整 semver 串）。**库发布版本的单一事实来源是根 `CHANGELOG.md` 的 `currentVersion`**；`currentVersion`、`core/version.h` 兜底后缀与 `CMakeLists.txt` 的 `AURORA_VERSION_SUFFIX` 三处必须一致，由 `check_version_consistency` 门禁同时校验。

**平台扩展点（第二类：宿主管理的原生子视图）：** 除 `Surface`（图形后端）外，本层新增**第二类平台扩展点** `NativeViewHost`，用于嵌入**系统原生视图**——首例为 `WebView` 控件：把系统 WebView 引擎的窗口作为**原生子视图**挂进 aurora 窗口，其像素**不经 `Painter` 合成**。契约：

- 应用代码零 `#ifdef`：控件与宿主均无平台宏；平台差异全在 `src/aurora/webview/` 下的引擎实现源文件中：Windows / Linux 腿经运行期 `LoadLibrary` / `dlopen` 绑定（缺引擎只降级、不改链接面），macOS WKWebView 腿直链系统 WebKit 框架（Apple 无「构建机缺 dev 包」问题，取 CoreAudio 直链先例；运行期仍判类一次，缺类报 `MissingRuntime`）。能力经 `WebViewCapabilities` 与 `feature_flags().webview` / `.webview_webview2` / `.webview_webkitgtk` / `.webview_wkwebview` **运行期查询**（相关 `AURORA_ENABLE_WEBVIEW*` 宏 `SCOPE PRIVATE`，公共头零宏引用）。
- 几何：宿主在**非 idle 帧**按「控件窗口逻辑盒 × scale + CSD 内缩」换算后下发原生矩形（换算唯一落点 `to_native_rect`，先加内缩再乘 scale）。原生子视图**不参与** `Painter` 帧流，也不受 aurora 裁剪 / 重叠影响（由窗口系统叠加）。
- 可见性：交互模式经宿主授予原生可见（映射上屏并接收输入）；快照模式**恒不映射**，仅作像素来源。
- Linux 事件泵：引擎（GLib 主上下文）的 fd 经 `Surface::set_extra_event_source` 并入 `X11Surface` / `WaylandSurface` 的 `wait_events` poll 集合；未装原生视图时为空操作。宿主访问口是**线程局部**的（形态仿 `current_focus_manager()`），由 `WindowHost` 在渲染入口 `set_current`、帧尾置空。

**WebView 可用性矩阵（运行期归因）：** `UnsupportedPlatform`（如 Linux **Wayland**：不能把另一客户端的 GTK surface 作定位子 surface 附到宿主 `wl_surface`）→ 诊断 slug `webview-unsupported-mode`；`Disabled`（宏关闭）与 `MissingRuntime`（无 WebView2 运行时 / 无 WebKitGTK / WKWebView 类缺席）→ `webview-runtime-missing`。两者修复动作相反，**不得混报**。macOS 腿的几何下发以 `backingScaleFactor` 把宿主物理像素除回 point（内容视图 flipped，左上原点直用）；`pageZoom` / `allowsContentJavaScript` 的功能下限为 macOS 11（`@available` 守卫，11 以下如实空操作），js 开关作用于后续导航。

**Web / WASM 平台适配：**

| 方面 | 做法 |
|:---|:---|
| 事件循环 | **已落地（rAF 驱动）**：浏览器主线程不可阻塞，`Application::run()` 在 WASM 构建下不进入同步 while——经 `emscripten_request_animation_frame_loop` 把统一帧循环挂到 rAF/vsync（蹦床 `Application::raf_tick` 每拍执行帧序步骤 1–7，不调 `wait_once`，帧节拍由浏览器承担），`run()` 注册完即返回。生命周期三件套：① `App::run()` 的 `launch` 助手在 WASM 下把 `Application` 交函数级 `static unique_ptr` **堆持至页面生命周期**（main 返回后栈对象必悬空）；② `inline static raf_owner_` 守卫——蹦床先比对 owner 再触碰 `user_data`，实例析构（`~Application` 摘除 owner）即令旧回调下一拍自停；③ 宿主无 `requestAnimationFrame`（如裸 Node）时探测回退同步阻塞循环并 ERROR 申报。`WasmSurface::wait_events` 保持空体（rAF 模式帧循环不调它）。真机验收：`tools/verify/wasm_raf_live_probe.cpp`（渲染/点击/async 续体三项，页面壳 `wasm_raf_shell.html` 提供 `<canvas id="aurora-canvas">`）。**注意**：rAF 模式下 main 立即返回，帧回调引用到的应用侧状态必须活在堆上（`shared_ptr`/`static`），引用捕获 main 局部变量即悬空栈写。 |
| 线程模型 | **已落地（deferred 排空 + 可选真并行）**：Emscripten 无 `-pthread` 构建（未定义 `__EMSCRIPTEN_PTHREADS__`，即 `AURORA_CAP_THREADS == 0`）下 `ThreadPool` 自动进入延迟排空模式（`core/thread_pool.h`，见 [`01-core.md`](01-core.md) §6.1）——不创建任何 `std::thread`，`au::async` / 协程任务只入队，由 `Application::step_frame()` **帧尾**（步骤 7，见 §2.4）调用 `pump()` 在主线程排空，随帧回写不丢任务；排空点不在 `present()`，故空闲跳帧帧也照排。真并行口径经构建开关 `AURORA_ENABLE_WASM_PTHREADS`（默认 OFF）：开 `-pthread` 后 `__EMSCRIPTEN_PTHREADS__` 与 `AURORA_CAP_THREADS` 同翻，回到普通 worker 池语义——代价是产物要求 SharedArrayBuffer，**宿主页面必须跨源隔离**（COOP `same-origin` + COEP `require-corp`），否则 wasm 实例化即失败（裸 Node 无此约束），故默认关闭。Web Worker + `postMessage` 的无共享内存并行执行仍为需求愿景、无接线。deferred 下 `future.get()` 与 `pump()` 同线程互等会自锁 |
| 渲染 | 渲染目标为 `<canvas>` 元素，内部自动选择。canvas 定位入参统一按 DOM id 理解（`"x"` 与 `"#x"` 等价）：上屏 `getElementById` 用裸 id，事件注册/尺寸查询用 CSS 选择器形态——Emscripten HTML5 事件目标经 `querySelector` 解析，裸 id 不带 `#` 会**静默注册失败** |
| 音频设备后端 | **已落地（Web Audio 推式环）**：浏览器对位后端经 `AURORA_ENABLE_AUDIO_WEBAUDIO` 编入。与桌面的根本差异是**无设备线程**——JS 调不进 wasm，故 C++ 在主线程每 20ms 把图渲染成帧推入线性内存定长环、JS 按头尾地址消费（零链接标志、零导出符号）；协商采样率取 `ctx.sampleRate`，声道契约恒 stereo 由浏览器上混。**自动播放闸门**：`start()` 返回 true 只表示设备在收样，**不等于出声**——未手势时上下文 `suspended`、图时钟如实冻结，有用户交互后由排空拍限速 `resume()` 开闸（真机四判据由 `tools/verify/wasm_audio_cdp_drive.mjs` 派发）。采集已接线（`getUserMedia` 异步授权折中口径：`start()` 发起即返回，`failed()` 观察拒绝/失败、拒绝时不投递样本）——细节见 [`03-layout-render.md`](03-layout-render.md) §9.4 的 Web Audio 后端段。契约与延迟/欠载口径全文见同节 |
| 限制 | 不支持高频指针直通路；`capabilities()` 声明此限制 |

应用代码使用相同的 `au::async` / `co_await` API，无需 `#ifdef`。

### 12.2 SPEC.PLATFORM.CONSISTENT-BEHAVIOR.001 跨平台一致行为 + 黄金文件验证

**核心目标：** AI 无需考虑平台差异。

- 布局引擎**自研**（不依赖平台布局），保证像素级一致。
- 字体渲染统一（自带文本整形引擎，见 [`03-layout-render.md`](03-layout-render.md) §8.2）。
- 事件模型统一（触摸 / 鼠标 / 键盘统一抽象）。
- 配套**跨平台布局测试套件**与**黄金文件验证**，确保同布局在各平台结果一致。
- AI 生成的代码无需为不同平台微调。
- **能力缺位以显式令牌表达，不以静默分岔表达**：某条腿未落地或被裁掉时，公共面回能力位 `false` 或状态令牌而不是让形状随平台变化——形状跨平台一致、只有取值不同。链路态监听即此读法的一例（§8.8.41：无腿构建 `source=None`、`state=Unknown`，而 `snapshot()` 的字段集合与调用方式三平台逐字相同）。

**验收标准：** 同一棵树在各后端下产出相同的逻辑快照（Level 1 / Level 2）；黄金文件比对零差异。逻辑快照黄金文件由 `utest_offscreen` 承担（11 个固定尺寸布局场景对 `tests/golden/logical_snapshots.json` 逐字段比对，见 [`03-layout-render.md`](03-layout-render.md) §10.1）；像素级 golden 由 `itest_image_view` / `utest_offscreen` 对 `tests/golden/*.png` 比对。
