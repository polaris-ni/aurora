# 06-app-platform / 运行时平台查询

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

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

**OS 明暗偏好查询**：`Platform::color_scheme`（`ColorScheme{Unspecified, Light, Dark}`）承载 OS 档位快照，**须由调用方经 `os_color_scheme()`（`window/platform.h`）显式填充**——读偏好有文件 / 注册表访问副作用，`platform()` 不代做。各平台实现与局限见 `os_color_scheme()` 函数头：Linux 为 GTK 配置文件启发式（实现在 `src/aurora/window/linux_platform.cpp`，公共头 `platform.h` 只留声明、不引入 `<fstream>`）；Win32（`AppsUseLightTheme`）为契约注记（未在本仓库真机验证）；macOS（`NSAppearance`）已在本仓库真机 AppKit 构建内编译验证——`os_color_scheme()` 对 Aqua / DarkAqua 双向跟随由 `aurora_verify_macos_surface` 探针实测，运行期切换经 `viewDidChangeEffectiveAppearance` 上报 `notify_os_color_scheme_change`。档位用于明暗三级优先链的最低层（见 [`07-environment-modifier.md`](../07-environment-modifier.md) §5.1）。

本自由函数是**无缓存的现读**（每次一记注册表 / 文件访问），供启动期解算与显式探测；运行期跟随不要以轮询它实现——`Application` 聚合后端上报（Win32 = `WM_SETTINGCHANGE`）成应用级读点 `os_color_scheme_state()` / `set_on_os_color_scheme()`，口径与聚合范围见 §6.2。

**OS 无障碍偏好查询**：`os_accessibility_settings()`（同为 `window/platform.h` 的自由函数）返回 `AccessibilitySettings` 的三枚可跟随位——`high_contrast` / `reduce_motion` / `font_scale`；`screen_reader_active` 不归它管（由无障碍桥在激活时回填，见 [`01-core.md`](../01-core.md) §7.2）。与 `os_color_scheme()` 同款**无缓存现读**（Linux 分支实现同样落在 `src/aurora/window/linux_platform.cpp`），各平台读点与局限：

| 平台 | 高对比 | 减弱动效 | 字号缩放 |
|:--|:--|:--|:--|
| Win32 | `SystemParametersInfoW(SPI_GETHIGHCONTRAST)` 的 `HCF_HIGHCONTRASTON` | `SPI_GETCLIENTAREAANIMATION` 为 FALSE | `HKCU\Software\Microsoft\Accessibility\TextScaleFactor`（百分比，100 = 不缩放） |
| macOS | `NSWorkspace.accessibilityDisplayShouldIncreaseContrast` | `accessibilityDisplayShouldReduceMotion` | **无系统级读数**（Text Size 只作用于单个应用）⇒ 恒 1.0 |
| Linux | GTK `settings.ini` 的 `gtk-theme` 含 `HighContrast`（主题名约定，非专用键） | 同文件的 `gtk-enable-animations=false` | 真值在 dconf（库侧不引入 D-Bus）⇒ 恒 1.0 |
| 其余 | 恒关 | 恒关 | 恒 1.0 |

读到的新值写进**进程级单例** `current_accessibility_settings()`：本库窗口每帧按它做差量比对（`Window::sync_accessibility_fold()`，见 [`07-environment-modifier.md`](../07-environment-modifier.md) §5.1），故「读到新值 → 写单例」即完成整棵树的跟随，不需要逐窗上报。**什么时候读**三档：① 首个真实窗口建立时 `create_window` 播种一次（进程内一次；**无头 Surface 不播**——那是应用与测试注入档位的接缝，见 `window_factory.cpp` 的 `seed_os_accessibility_once`）；② 运行期 Win32 在 `WM_SETTINGCHANGE`（区名 `ImmersiveColorSet` 或 `Accessibility`，其余区名早退）重读并写回，macOS 由内容视图收到的 `NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification` 触发；③ **Linux 没有对等广播**——系统开关变化后只能由应用显式调 `Application::refresh_os_accessibility_settings()`（幂等；应用侧也可用它做「重读一次」的按钮）。

**桌面外壳证据查询**：`desktop_environment()`（`window/platform.h`）返回 `DesktopEnvironment{Unknown, Gnome, Kde, Other}`，是主题风格轴的第二枚输入——`platform().kind` 表 OS 家族，分不出同一台 Linux 机器跑的是 GNOME 还是 KDE，而这两者的观感应当不同。它**不并进** `Platform` 快照：`platform()` 的口径是「编译期 OS + 自动探测 Surface」，且大量既有断言逐字段比较它的取值，扩字段会牵动它们。证据链为 `XDG_CURRENT_DESKTOP`（冒号分隔、逐段折小写做子串匹配，KDE 先于 GNOME）→ `DESKTOP_SESSION` → 两段都非空却一个也不认识记 `Other`、两段皆缺记 `Unknown`；**只有 Linux / BSD 分支读进程环境**，Windows / macOS / WASM / Android / 无头恒返回 `Unknown`——它们的外壳证据在 `kind` 那一轴，由环境变量表态反而制造假证据。`Unknown`（证据缺失）与 `Other`（环境说了但不认识）分列，探测**没有失败态**。读取口径与 `os_color_scheme()` 相反：本函数每次现读（供诊断与测试如实取数），风格解算侧的缓存落在 `Theme::default_style()`（进程级静态局部量），故换桌面外壳要重启应用；两轴差异的理由见 [`07-environment-modifier.md`](../07-environment-modifier.md) §5.2。实现体全库唯一一份在 `src/aurora/theming/detail/theme_probe.cpp`，本函数只做转发——第二处 `getenv` 读取会让「主题按 KDE 解算、平台探测说没有外壳」这类矛盾各自漂移。判据表是纯函数，14 格逐格断言与环境变量四态域不变量由 `utest_theme_probe` 锚定。

---
