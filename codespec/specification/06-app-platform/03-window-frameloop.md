# 06-app-platform / Window 与帧循环

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

## 3 Window 与帧循环

### 3.1 帧循环

帧循环由 **`Application::run()` 统一驱动**（多窗口语义见 §2.4）：每帧 pump 平台事件 → 集中排空异步结果（通知激活 / 热键命中 / 系统拖放终结与在途读取，见下）→ 集中派发 → `tick` → 逐窗口 `present_root`（脏区决策）→ `present()`。**`Window` 不再自带帧循环**：`Window::run`、其自带 `RunQueue`、`next_wait_ms_` / `set_next_wait(double)` 已随进程级唯一队列的引入而删除；单窗口低阶调用方（demo、集成与单测）同样迁移到 `Application` 驱动，不再存在两套帧序。所有构建、事件、重绘都在 UI 线程（单线程 UI，见 [`01-core.md`](../01-core.md) §8.1）。

**实现落位**：`window.h` 仅保留 `Window` 声明与文档，帧管线非模板成员（`present_root` / `evaluate_dirty_plan` / `run_layout` / `run_paint` / HUD 合成 / GPU 帧路径）与私有 `detail::ContentInsetRoot` 定义落在 `src/aurora/window/window.cpp`；`surface.h` 的 `HeadlessSurface` 成员落在 `src/aurora/window/headless_surface.cpp`，`Surface::wait_events` / `save_snapshot` 默认实现落在 `src/aurora/window/surface_defaults.cpp`（公共头不引入 `<thread>` 与 `render/png.h`）。

> `Application` 的帧序是唯一驱动面：`Widget::tick`（长按阈值、甩动惯性、`VideoPlayer` 播放时钟等每帧计时）与 `system_drag::pump_reads()` 都在其中，迁移后的低阶调用方无需再自行补这两步。`examples/demos/demo_common.h` 的 `run_demo` 已按 `Application` 驱动接线。值班租约的领取 / 归还时序见 §3.3。

**控件的每帧计时去留**：`Widget::tick_gestures` 经 `needs_gesture_tick_` 向帧循环申领「下一帧仍唤醒」，三条独立驱动任一在途即持续申领——收位滑动（`ScrollGlide`）、拖入滚边（`DragAutoScroll`）、Overlay 滚动条保持窗口（滚轮 / 程序化滚动后 1 秒保持，`LazyRow` 本次补齐该入口以承载）；三者都空闲才摘帧计时、回到 §3.3 的零开销 idle 口径。内核不自读时钟、时间戳由帧首 `now` 注入，故宿主可冻结 / 快进验证（见 [`05-event-navigation.md`](../05-event-navigation.md) §5.2）。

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
- **HUD-only 帧是「整帧跳过」的唯一例外**：叠加层可见且到期时，帧循环唤醒一帧只刷 HUD，否则脏决策会在 HUD 合成段之前直接 `return`，屏幕上的读数永久停在最后一次活跃帧上（详见 [`../../ARCHITECTURE.md`](../../ARCHITECTURE.md) §10.2）。该帧**仍记 idle**（未渲染树 ⇒ 不进 FPS / 帧时间统计，避免 HUD 用自己的刷新抬高它自己显示的帧率），并由 `WindowHost::decide_wait` 把 `Window::hud_refresh_due_ms()` 并入唤醒截止时间，使其固定在约 2Hz 而非退化成忙轮询。GPU 帧路径的软件缓冲只有底色（控件像素在 GPU 侧），裸 `present()` 会上屏一屏空白，故该路径标全脏、退回完整重渲染。
- `Widget::on_dirty` 是控件**自身**挂载的 `std::function<void(bool)>` 回调（`true` = 含布局脏），用于直接持有某控件、单独观察其标脏的场景；它**不参与树级脏传播**。`install_dirty_sink` 仅在控件树**根节点**安装**单一** `on_subtree_dirty`（`void(Widget &, bool)`）汇聚点，而非逐节点整树接线。
- `enable_dirty_tracking(bool)` 可关闭，回到每帧全量重绘的历史行为；`force_full_redraw()` 供动画 / 视频 / 定时器持续重绘或外部环境突变时强制下一帧全绘。
- **首帧 `first_frame_ = true` 强制全绘**；重新挂载 / 根变化时自动 `mount` 接线响应式订阅，使 `State` 与修饰变更能标脏重绘。

**仅绘制脏帧的处理**：跳过 `begin_frame` 保留上帧帧缓冲（部分后端的 `begin_frame` 会清零整帧，直接 begin 会使裁剪外黑屏），先 `Painter::clear_rect(merged_bounds)` 把脏矩形并界重置为新帧零基底，再 `push_clip(merged_bounds)` 裁剪重绘。裁剪内从零基底按原序重新合成、裁剪外沿用上帧像素，两侧均与整帧重绘**逐位一致**。`install_dirty_sink` 回调标记控件本次标脏应覆盖的绝对几何（`Widget::dirty_bounds()` = 最近一次 `paint` 的自身盒 ∪ 画在盒外的装饰），使裁剪命中精确区域。

- **为何不是 `paint_bounds()`**：基类统一焦点环刻意画在控件盒**外** 2–4 dp（见 [`05-event-navigation.md`](../05-event-navigation.md) §4.4）。只按自身盒标脏会让该环带落在裁剪之外，两个方向同时出错：获焦帧环画不上屏（偶发靠同帧其它控件的脏区扩张才出现），失焦、焦点到达方式变更（键盘有环 → 指针点击隐环）或尺寸变化帧上一帧的环无人重绘而残留成「盒外一圈环色」。外扩判据与绘制分支共用 `Widget::focus_ring_shown()`，另加「上一帧画过环」（`painted_focus_ring_`）保证消除方向也进裁剪。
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

**值班租约与帧循环时序**（`loop_begin` / `loop_end`，机制面见 [`01-core.md`](../01-core.md) §8.2）：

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
[`03-layout-render.md`](../03-layout-render.md) §8.3。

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
