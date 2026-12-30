# 06-app-platform / Application 与 Scene（续2）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

### 2.4 多窗口（续）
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
- 应用级 `window_mode()` State 只聚合主窗（`register_host` 的 mode sink 仅在宿主即主窗时转发）：既有口径、非本批引入，仅在 §6.2 补记，行为不改。副窗几何态并非不可观测——各窗自己的 `Window::window_mode()`（`window_host(id)->window()->window_mode()`）逐窗可读，命令式 `set_on_window_mode` 与应用级 State 则刻意只投影主窗（与 OS 明暗偏好「聚合全部宿主」的进程级事实口径不同，见 [`application.h`](../../../include/aurora/app/application.h) 的 `os_color_scheme_state()` 契约）；若改成逐宿主覆盖，多窗不同档时应用级 State 会随后上报者抖动，属对外语义变更，需另立提案定口径。

**统一帧循环**（`Application::run`，不再委托 `Window::run`）：

```
drain_posted → pump_all_once → on_frame → 逐宿主 tick → 共享 anim/sched tick → 逐宿主 render_frame → reap_closed → pump_deferred_work → wait_once
```

- **pump 一次还是 N 次**：由 `Surface::pumps_thread_queue()` 决定。Win32（`PeekMessage(nullptr,…)`）与 GLFW（`glfwPollEvents()`）是线程/进程级共享队列，一次 pump 即抽干全部窗口消息并按 HWND 路由，故每帧只 pump 一次；X11/Wayland/Wasm 为 per-surface 队列，逐个 pump。
- **等待聚合**：每帧只等待一次，取各宿主 `decide_wait` 与最近超时看守期限的**最小正值**（任一为 `0` 则不等待；全为「无限」才无限等待）。优先交由 `waits_thread_queue()==true` 的后端（Win32/GLFW）执行；无此类后端时（X11/Wayland）封顶 8ms 轮询，避免其余窗口饥饿。
- **回收时机**：`reap_closed()` 在**帧末**执行（不在事件派发栈内销毁宿主），并保留最后一个宿主，使 `scene()`/`window()` 等访问器在 `run()` 结束后仍可用。
- **帧尾兜底推进 `pump_deferred_work()`**（`reap_closed` 之后、`wait_once` 之前）：排空 deferred `ThreadPool` 队列 + 扫描 `with_timeout` 到期看守。**两步同挂帧循环而非上屏路径**是刻意的——空闲帧被脏区决策整段跳过就没有 `present()`，挂那里等于把续体与超时一起饿死（同 WASM ARIA 桥自驱拍的教训）。有后台线程的构建下二者恒为空操作。
- **跨线程回投**：`Application::loop_begin` 领取进程级唯一队列的前台租约（`MainQueue::on_duty`，唤醒体 `request_wake_all` 唤醒**全部**窗口的等待通道，避免回投工作只唤醒其中一个窗口而延迟执行）；帧首 `drain_posted` 以 `take_batch` 排水。队列、值班与两相失败契约见 [`01-core.md`](../01-core.md) §8.2。

**帧统计归属**：单窗口刻意保留写入进程级单例 `FrameStats::instance()`（既有 `PerfOverlay`、基准工具与性能集成测试直读之，行为零变化）；登记第二个窗口起，各宿主切到自有实例（`WindowHost::own_frame_stats()`）。`PerfOverlay` 经 `Application::set_overlay` 自动绑定到主窗口统计，其他窗口的叠加层请显式 `bind_frame_stats(&host->frame_stats())`。

---
