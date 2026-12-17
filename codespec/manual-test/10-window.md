# window 模块人工测试用例

> **文档状态：临时**
> 本文件按固定格式编写，供程序解析：字段顺序、字段名、值域与分隔符均为约定的一部分，见 §1.5。
> 格式规范与首份示例见 `codespec/manual-test/01-core.md`。

## 1 适用范围与约定

### 1.1 被测模块

`window/` —— 窗口与后端层（24 个公共头），在实测依赖分层中位于 L4。

| 分组 | 头 |
|:---|:---|
| 窗口抽象 | `window.h` `window_state.h` `window_chrome.h` `window_host.h` `window_bus.h` |
| 表面抽象 | `surface.h` `native_surfaces.h` `platform.h` |
| 后端实现 | `win32_host.h` `win32_surface.h` `glfw_surface.h` `d3d11_surface.h` `x11_surface.h` `wayland_surface.h` `macos_surface.h` `wasm_surface.h` `wgpu_win32_surface.h` `wgpu_x11_surface.h` `wgpu_wayland_surface.h` |
| 辅助 | `frame_pacing.h` `cursor_map.h` `title_bar_geometry.h` `title_bar_style.h` `wasm_aria.h` |

本模块的人工增益集中在**只有真实窗口环境才能验证**的行为：多窗口生命周期、窗口角色与模态拦截、跨显示器移动、真实退出路径。

### 1.2 执行载体

复用既有示例程序与真机探针，不新增载体：

| 载体 | 构建目标 | 用途 |
|:---|:---|:---|
| `examples/demos/demo_multi_window.cpp` | `demo_multi_window` | 多窗口创建与关闭、窗口角色与模态、跨显示器移动、跨窗广播、退出路径 |
| `examples/demos/demo_custom_surface.cpp` | `demo_custom_surface` | 自定义 `Surface` 注入、无窗口（Headless）路径与产物 |
| `examples/demos/demo_csd_gallery.cpp` | `demo_csd_gallery` | CSD（客户端自绘装饰）全景：五档策略预览窗；`ClientSide` host 自绘交互与 `Borderless`/`Frameless` 控件级 TitleBar 的真机点击走查（TC-WINDOW-016） |
| `tools/verify/glfw_dpi_live_probe.cpp` | `aurora_verify_glfw_dpi` | **GLFW 后端**的 DPI 缩放换算自洽与缩放变化上报（探针，非 demo） |
| `tools/verify/x11_csd_live_probe.cpp` | `aurora_verify_x11_csd` | **X11 后端**的客户端自绘装饰（CSD）离屏像素级判据：`ClientSide` 撤 WM 口沿后标题栏带真绘出、`content_inset` 上报栏高、`Auto`/`Frameless` 零入侵口径（探针，非 demo） |
| `tools/verify/win32_csd_live_probe.cpp` | `aurora_verify_win32_csd` | **Win32 后端**的客户端自绘装饰（CSD）离屏像素级判据：`WM_NCCALCSIZE` 吞框（最大化拉回工作区）、五档策略的 `content_inset` / 像素 / `WM_NCHITTEST` 热区回归、按钮释放触发与拖离取消、降级归零、热更（探针，非 demo） |
| `tools/verify/win32_window_mode_live_probe.cpp` | `aurora_verify_win32_window_mode` | **Win32 / D3D11 家族**程序化窗控四槽公共入口（minimize / toggle_maximize / set_window_mode / set_fullscreen）的 OS 实值判据：`IsIconic` / `IsZoomed` / `GetWindowRect` 独立取证、上报链同链、目标态幂等、全屏档覆盖所在显示器整屏且退出还原、无 WARN，三档装饰（default / borderless / frameless）逐条重跑（探针，非 demo） |
| `tools/verify/x11_window_mode_live_probe.cpp` | `aurora_verify_x11_window_mode` | **X11 后端**程序化窗控三腿真机验收：`set_fullscreen` 经 EWMH `_NET_WM_STATE_FULLSCREEN` 原子独立取证（WM 已受理）+ 应用快照 `FullScreen` + 零 WARN + 几何覆盖（单显示器硬断言、多显示器降级 NOTE）；`toggle_maximize()` 经 `_NET_WM_STATE_MAXIMIZED_*` 原子取证（Normal <-> Maximized，与 CSD 钮 `csd_toggle_maximize` 同源）；`minimize()` 转 `set_window_mode(Minimized)` 经 `XIconifyWindow` 收走窗口（`map_state == IsUnmapped` 独立取证）；能力位 `runtime_fullscreen` 与 `runtime_window_mode` 翻 true 的自证（探针，非 demo） |
| `tools/verify/glfw_window_mode_live_probe.cpp` | `aurora_verify_glfw_window_mode` | **GLFW 后端**程序化窗控三腿真机验收：原生几何观测（Linux Xlib / Windows HWND）比对 GLFW 显示器视口覆盖整屏（±2px）+ 应用快照 `FullScreen` + 零 WARN + 退出还原；`toggle_maximize()` 经 `glfwMaximizeWindow` / `glfwRestoreWindow` 请求语义取证（Normal <-> Maximized，Linux `MAXIMIZED` 原子 / Windows `IsZoomed`，回调 `update_window_mode()` 定档上报）；`minimize()` 经 `glfwIconifyWindow` 取证（Linux `IsUnmapped` / Windows `IsIconic`）；能力位 `runtime_fullscreen` 与 `runtime_window_mode` 翻 true 的自证（探针，非 demo） |
| `tools/verify/macos_surface_live_probe.mm` | `aurora_verify_macos_surface` | **macOS AppKit** Surface 真机判据：软件上屏与帧缓冲、逻辑/物理尺寸、几何与显示器 id、OS 明暗跟随、运行期显隐与置顶、`capture_window` 内容视图缓存截图，以及**装饰档位映射**（`Borderless` 保住原生边缘缩放、`Frameless` 无缩放）——本模块只在 TC-WINDOW-025 就装饰档位段立判据，其余段由 `specification/08-tooling.md` §7.5 登记（探针，非 demo） |
| `tools/verify/macos_ax_live_probe.mm` | `aurora_verify_macos_ax` | **macOS AppKit** 的无障碍桥投影读回（协议面 `accessibilityChildren` / `accessibilityHitTest:` / `accessibilityPerformPress` + 已授权 `AXUIElement` 客户端加强腿），见 TC-WINDOW-023（探针，非 demo） |
| `tools/verify/macos_os_input_live_probe.mm` | `aurora_verify_macos_os_input` | **macOS** 的 OS 级输入注入判据：同进程 AppKit 事件队列（`[NSApp postEvent:]`）驱动指针点击与键盘字符两条通道，判据取控件语义状态 + 语义盒区域像素；已授予辅助功能授权时追加 `CGEvent` 全局注入加强腿，未授权时如实申报不可用并复核「静默无效」形态（探针，非 demo），见 TC-WINDOW-024 |
| `tools/verify/macos_wgpu_live_probe.mm` | `aurora_verify_macos_wgpu` | **macOS AppKit + Metal** 的 wgpu 宿主接线判据：`create_window(MacOSOptions{renderer=GpuWgpu})` 后动态类型为 `WgpuMacOSSurface`、`gpu_backend()` 名称与能力位契约、离屏 `WgpuRhi` 流式纹理逐版本与层缓存冷 / 暖帧 `read_pixels` 像素核对、真窗口多帧 `present_root` 后 `frame_count()` 递增且 `gpu_active()` 保持、`software_present_count()==0`、`data()==nullptr`、`set_size(640×480)` 后继续上屏（GPU 模式无 CPU 帧读回为 wgpu 家族共性边界，`capture_window` 只验调用可返回）；`--interactive` 人工目视旋转色块（探针，非 demo） |

**第三个载体的构建口径与前两个不同，须单独构建目录**（探针受两个开关门控，二者在本模块的默认
`build/` 里都不满足，故前两个载体的构建步骤不能覆盖它）：

```
cmake -S . -B build-verify-glfw -G Ninja -DAURORA_BACKEND_GLFW=ON -DAURORA_BUILD_VERIFY_TOOLS=ON
cmake --build build-verify-glfw --target aurora_verify_glfw_dpi
```

**X11 CSD 探针的构建口径更苛刻**：像素判据直读帧缓冲（`data()`），须 `AURORA_ENABLE_DEBUG=ON`
（Release 构建下该口被裁掉、恒返空指针），另需 `AURORA_BACKEND_X11=ON` 与
`AURORA_BUILD_VERIFY_TOOLS=ON`，三个开关在 GLFW 载体的构建目录里同样不满足，故独立成目录：

```
cmake -S . -B build-verify-x11 -G Ninja -DAURORA_BACKEND_X11=ON -DAURORA_ENABLE_DEBUG=ON -DAURORA_BUILD_VERIFY_TOOLS=ON
cmake --build build-verify-x11 --target aurora_verify_x11_csd
```

**Win32 CSD 探针的构建口径同 X11**（像素判据直读帧缓冲，须 `AURORA_ENABLE_DEBUG=ON`，另需
`AURORA_BACKEND_WIN32=ON` 与 `AURORA_BUILD_VERIFY_TOOLS=ON`；本机默认 `build/` 的前两个开关
已满足，仅须追加 `-DAURORA_BUILD_VERIFY_TOOLS=ON` 重 configure）：

```
cmake -S . -B build-verify-win32 -G Ninja -DAURORA_BACKEND_WIN32=ON -DAURORA_ENABLE_DEBUG=ON -DAURORA_BUILD_VERIFY_TOOLS=ON
cmake --build build-verify-win32 --target aurora_verify_win32_csd
```

**X11 窗控全屏探针**：仅须 `AURORA_BACKEND_X11=ON` 与 `AURORA_BUILD_VERIFY_TOOLS=ON`（不读像素，无需
`AURORA_ENABLE_DEBUG`），在真实 X 会话（含运行中的 WM）下运行：

```
cmake -S . -B build-verify-x11 -G Ninja -DAURORA_BACKEND_X11=ON -DAURORA_BUILD_VERIFY_TOOLS=ON
cmake --build build-verify-x11 --target aurora_verify_x11_window_mode
```

**GLFW 窗控全屏探针**：仅须 `AURORA_BACKEND_GLFW=ON` 与 `AURORA_BUILD_VERIFY_TOOLS=ON`（不读像素，无需
`AURORA_ENABLE_DEBUG`），在真实桌面会话（Linux / Windows）下运行：

```
cmake -S . -B build-verify-glfw -G Ninja -DAURORA_BACKEND_GLFW=ON -DAURORA_BUILD_VERIFY_TOOLS=ON
cmake --build build-verify-glfw --target aurora_verify_glfw_window_mode
```

**macOS 两探针（AX / OS 输入）的构建口径同 X11 的三开关**（像素判据直读帧缓冲，须
`AURORA_ENABLE_DEBUG=ON`，另需 `AURORA_BACKEND_MACOS=ON` 与 `AURORA_BUILD_VERIFY_TOOLS=ON`；
二者须在 macOS 真机上执行，且须**已登录的图形会话**——无 WindowServer 时探针以退出码 2 报环境
不可用，不冒充判据）：

```
cmake -S . -B build-verify-macos -G Ninja -DAURORA_BACKEND_MACOS=ON -DAURORA_ENABLE_DEBUG=ON -DAURORA_BUILD_VERIFY_TOOLS=ON
cmake --build build-verify-macos --target aurora_verify_macos_ax aurora_verify_macos_os_input
```

OS 输入探针另含一条 **opt-in 加强腿**：已授予辅助功能（Accessibility）授权时才真投递 `CGEvent`
全局输入；未授权时该腿如实记 `SKIP` 并复核「静默无效」形态（口径见
`specification/08-tooling.md` §8.2）。同一构建目录下跑 etest 腿须置环境变量
`AURORA_E2E_OS_INPUT=1`（OS 级注入无法虚拟化，须独占执行）。

探针的判据段（`content_inset` / 标题栏带像素 / 零入侵）为**自动段**，退出码语义同上；悬停 / 按压 /
拖拽 / 双击的**人工目视段**由用例步骤承载（见 TC-WINDOW-014），不受探针退出码覆盖。

探针**全部输出走 stdout**（经 `AURORA_LOG_RAW`），**stderr 恒为空**——判定读 stdout，勿按
「stderr 应有 N 行」立判据。退出码：`0` 全过；`1` 有断言失败；`2` 环境不可用；`3` 人工段待执行
（自动段已过但真跨屏未做，**此时是「待验收」不是「通过」**）。

**关于 `demo_custom_surface` 的已知现象（判定时不得记为缺陷）**：该载体含两条路径。

- 方案 A（自定义 `Surface` 经 `Application` 接入后调用 `render_to_png`）：因自定义 `Surface` 的尺寸在无头路径下未被设定，PNG 写出以 `writePNG: invalid dimensions` 结束。该结果以 `INF` 级日志输出，进程不失败。
- 方案 B（`HeadlessOptions` 经工厂组装 `Headless` 窗口后交给流式 `App`）：正常产出 PNG。

方案 A 的失败**属于载体的构造局限，不是 `Surface` 契约的缺陷**——它恰好可用来核对「错误路径的日志级别与不中止语义」。

### 1.3 执行环境

| 项目 | 要求 |
|:---|:---|
| 平台 | Windows 本机（实测环境为 MinGW/GCC + Ninja） |
| 构建 | 库已构建；两个载体为按需目标，不在默认构建内 |
| 终端 | 支持 UTF-8 输出 |
| 分离输出 | 诊断日志写 stderr；判定前须重定向 |
| 指针与键盘 | 真实鼠标与键盘 |
| 显示器 | **TC-WINDOW-008 / 009 / 013 需要 ≥2 台且缩放不同**；单显示器环境下该三条记 `SKIP` |

**本机实际启用的后端（实测自本机构建目录的 CMakeCache 缓存值，构建产物不入库）**：

| 后端开关 | 取值 |
|:---|:---|
| `AURORA_BACKEND_WIN32` | ON |
| 无头后端 | 恒编入（无开关，宏已删） |
| `AURORA_BACKEND_GLFW` / `D3D11` / `GPU_GL` / `GPU_WGPU` | OFF |
| `AURORA_BACKEND_X11` / `WAYLAND` / `MACOS` / `WASM` | OFF |

因此 **D3D11、wgpu、Wayland、WASM 四个后端的人工验证在本机不可执行**，本模块不为它们
编写用例（其窗口表现差异属跨平台真机验收的范畴）。TC-WINDOW-001 的方案 B 覆盖 Headless 路径，
其余用例覆盖 Win32 路径。

**X11 后端的例外**（口径同 GLFW）：本机有可达的 X server（`DISPLAY=:0`，XWayland 会话），只需另建
一个开启 `AURORA_BACKEND_X11` **且 `AURORA_ENABLE_DEBUG=ON`** 的构建目录（口径见 §1.2 的
X11 CSD 探针段），故 TC-WINDOW-014 覆盖 X11 的自绘装饰自动判据。

**Win32 后端的例外**：它是本机原生后端（`AURORA_BACKEND_WIN32=ON`），自绘装饰已落地（见
`07-environment-modifier.md` §4.1 三后端映射表）；探针只须 `AURORA_BUILD_VERIFY_TOOLS=ON`
（口径见 §1.2 的 Win32 CSD 探针段），故 TC-WINDOW-015 覆盖 Win32 的自绘装饰自动判据。

**GLFW 后端的例外**：它是**本机可执行**的——只需另建一个开启 `AURORA_BACKEND_GLFW` 的构建目录
（口径见 §1.2），不依赖本节表格所列的 `build/` 配置。故 TC-WINDOW-013 覆盖 GLFW 的 DPI 换算与
缩放上报；其跨屏段与其他后端一样受单显示器限制（见该用例前置条件）。

**macOS 后端的例外**：上一段表格描述的是 Windows 载体的 `build/`，macOS 的两个探针（无障碍投影、
OS 输入注入）**不在该 Windows 本机执行，而在 macOS 真机执行**——构建口径见 §1.2 的 macOS 探针段，
须已登录的图形会话（无 WindowServer 时以退出码 2 报环境不可用）。故 TC-WINDOW-023 与
TC-WINDOW-024 覆盖 macOS 的投影读回与输入注入自动判据；二者各自的授权加强腿受 TCC「辅助功能」
授权约束（本机 SIP 开启，无法脚本授予），未授权时按 §1.7 记 `SKIP` 而非 `FAIL`。

### 1.4 用例编号规则

格式 `TC-<模块段>-<三位序号>`，自 001 起连续编号。
模块段为**模块目录名的大写形式**（`core` → `CORE`、`i18n` → `I18N`；取 `include/aurora/` 下的模块目录名，本目录文件名前缀 `NN-` 是文档序号、不计入模块段，如 `01-core.md` → `CORE`），**不得自创缩写**——目录名含数字时数字原样保留，故正则为 `^TC-[A-Z0-9]+-\d{3}$`。
本模块目录名 `window`，即 `TC-WINDOW-001` 起。序号在本模块内唯一且**不复用**；用例被删除后其编号作废，新用例取下一个可用序号。
用例在文档中**按编号升序声明**——该顺序即默认执行顺序，也是依赖列表排序的依据（见 §1.5）。

### 1.5 用例字段清单与格式规范

每条用例由**六个固定字段**组成，排布于同一张 Markdown 表格内。**字段顺序固定、字段名一字不差、每字段独占一行、单元格内不换行**（需要多条内容时用 `<br>` 分隔）：

| 序号 | 字段 | 格式 | 正则约束 | 说明 |
|:--:|:---|:---|:---|:---|
| 1 | 用例编号 | 单行 | `^TC-[A-Z0-9]+-\d{3}$` | 模块内唯一且不复用 |
| 2 | 测试目的 | 单行 | 自由文本 | 一句话，指向**单一**验证目标 |
| 3 | 前置条件 | 单行 | 自由文本 | 只描述**环境状态**；「必须先执行某用例」属依赖用例字段，不在此重复 |
| 4 | 依赖用例 | 单行 | `^无$` 或 `^TC-[A-Z0-9]+-\d{3}(, TC-[A-Z0-9]+-\d{3})*$` | 见下方规范 |
| 5 | 操作步骤 | 条目列表 | 每条目以 `^\d+\. ` 开头，条目间以 `<br>` 分隔 | 自 1 起连续编号 |
| 6 | 预期结果 | 条目列表 | 同操作步骤；编号是步骤号的**子集** | 见 §1.6 |

**依赖用例字段规范（四条硬性要求）：**

1. 无依赖时**必须**写 `无`，不得留空、不得写 `-`、`N/A`、`none` 等变体。
2. 有依赖时写**用例编号全称**（含模块段），不写省略形式；跨模块依赖同样写全称。
3. 多项依赖以**半角逗号加一个空格**（`, `）分隔；逗号前后不得出现空格以外的字符。
4. 多项依赖的**排列顺序即依赖先后**——先决者在前。因用例按编号升序声明，等价于按被依赖用例的**编号升序**排列。

**模块级约定**：本模块两个载体的构建步骤统一置于 `TC-WINDOW-001` 的步骤 1（该步骤一次构建两个目标）；其余用例不在步骤中重复构建，而是通过依赖用例字段间接依赖其产出的已构建载体。

**为什么必须统一格式**：本文件由 `tools/check/check_manual_test_format.py` 解析守护（CTest 用例 `check_manual_test_format`，校验字段名与顺序、取值域、依赖拓扑、步骤-预期同号映射与执行记录表格式）。上述约定使每个字段可用**单条正则**校验，无需自然语言推断。

### 1.6 操作步骤与预期结果编号规则

**预期结果与操作步骤同号一一对应**：`预期结果 N` 即「步骤 N 的对应结果」。

1. 预期结果的序号**等于**其对应步骤的序号，两者严格相等——不得因省略而重排、压缩或重新连续编号。
2. 纯执行步骤**不产生预期结果**，其序号在预期结果列表中直接跳过。
3. 故预期结果的序号**不要求连续**，条数也无需等于步骤数。
4. 步骤列表中，纯执行步骤在文本末尾标注「（纯执行，无预期结果）」，供与预期结果列表逐号对照。

示例：某用例有步骤 1、2、3、4，其中步骤 3 为纯执行步骤，则该用例的预期结果共 3 条，编号为 1、2、4。

**该规则解决的问题**：执行者按步骤顺序推进时，编号本身即是映射关系，无需自行推断「这条预期结果对应哪一步」；执行记录可借步骤号精确落到失败点。

### 1.7 判定与记录

| 结果 | 含义 |
|:---|:---|
| PASS | 全部非空预期结果均满足 |
| FAIL | 任一非空预期结果不满足；须在记录表登记该预期结果对应的**步骤号**、实际现象与缺陷编号 |
| BLOCKED | 前置条件无法满足（如载体构建失败），未开始执行 |
| SKIP | 主动判定不适用于本环境（如被测平台与用例限定平台不符） |

输出中含**时间戳、线程 id、行号**的字段属可变部分，判定时只核对格式与是否出现，不比对具体值。

**执行记录表格式**（列顺序固定）：

| 列 | 格式 | 允许值 / 正则 |
|:---|:---|:---|
| 用例编号 | 单行 | 与 §2 用例编号一致 |
| 执行日期 | 单行 | `^\d{4}-\d{2}-\d{2}$` |
| 执行人 | 单行 | 自由文本 |
| 结果 | 单行 | `PASS` / `FAIL` / `BLOCKED` / `SKIP` |
| 失败步骤号 | 单行 | 留空（未失败或未执行），或 `^\d+(, \d+)*$`（多个以半角逗号加一个空格分隔） |
| 实际现象 | 单行 | 自由文本 |
| 缺陷编号 | 单行 | 留空或缺陷单号 |
| 备注 | 单行 | 自由文本 |

未执行的取值一律**留空单元格**，不写 `-`、`TBD`、`N/A` 等占位符。

### 1.8 覆盖取舍

本模块按「人工判定是否优于程序判定」取舍，不追求对 24 个头的全覆盖。

**纳入人工测试的子域**：

| 子域 | 人工判定优于程序判定的原因 |
|:---|:---|
| 多窗口生命周期 | 新建、关闭、计数同步涉及跨窗口的可见状态，需真实窗口 |
| 窗口角色与模态 | 「模态期间主窗输入被屏蔽、关闭后自动恢复」是端到端输入链路不变量，需真实输入设备 |
| 跨窗通知 | 一条广播是否送达**所有**窗口，需多窗口同时可见 |
| 跨显示器移动 | 窗口出现在另一台显示器上，无头环境无法验证 |
| 表面契约与无头产物 | `Surface` 抽象能否被外部实现、无头路径能否产出 PNG，需真实文件产物 |
| 退出路径 | 「主动退出」与「关闭主窗」两条结束路径是否都能干净退出 |
| 关闭请求闸门（真机） | 「OS 关闭钮的请求何时置位」「否决后窗口是否真的不销毁」「窗口管理器是否重发关闭请求」三项只有真实窗口管理器参与才有答案；无头底座的程序化置位（`set_should_close`）代替不了消息路径，逐后端的清位落点也只有真机能验 |
| 窗口几何态恢复（真机） | 「落盘的几何态重启后是否回到那一档」「`Minimized` 是否如政策变 `Normal`」「各后端 `set_window_mode` 的真实落点与 WRN 留痕」只有真实 OS 窗口环境才有答案；无头 seam 只记录目标态并同步上报（`utest_window_geometry` 已覆盖快照 / State 两层与降级口径），代替不了 WM 与 compositor 的实际定档 |

**不纳入人工测试的头及其理由**：

| 头 | 理由 | 已有覆盖 |
|:---|:---|:---|
| `window.h` `window_state.h` | 选项结构、角色枚举与状态转换为纯数据与确定性逻辑 | `utest_window` `utest_window_state` |
| `window_chrome.h` `title_bar_geometry.h` `title_bar_style.h` | 装饰元素的几何与样式为数值计算，像素级正确性由 golden 比对 | `utest_window_chrome` `utest_title_bar_geometry` `utest_title_bar_style` `utest_title_bar_painter` |
| `window_host.h` | 宿主状态机为确定性逻辑；其**多实例可见行为**由 TC-WINDOW-003 至 TC-WINDOW-006 覆盖 | `utest_window_shell` `utest_window_lifecycle` `utest_window_geometry` |
| `win32_host.h` `win32_surface.h` | Win32 后端实现的内部逻辑；**接线正确性**由全部多窗口用例覆盖 | `utest_win32_host` `utest_win32_surface` |
| `frame_pacing.h` | 帧节奏为数值策略 | `utest_frame_pacing` |
| `cursor_map.h` | 映射表为静态查表 | `utest_cursor_map` |
| `window_bus.h` | 消息总线传递为确定性逻辑；其**跨窗送达**由 TC-WINDOW-007 覆盖 | `utest_window_bus` |
| `native_surfaces.h` `platform.h` | 平台判定与工厂分派 | `utest_native_surfaces` |
| `glfw_surface.h` `d3d11_surface.h` `x11_surface.h` `wayland_surface.h` `macos_surface.h` `wasm_surface.h` `wgpu_win32_surface.h` `wgpu_x11_surface.h` `wgpu_wayland_surface.h` | 本机构建中对应后端开关均为 OFF，**不可执行**；其真机验证属跨平台验收范畴 | `utest_glfw_surface` `utest_d3d11_surface` `utest_x11_surface` `utest_wayland_surface` `utest_macos_surface` `utest_wasm_surface` |
| `surface.h` | 抽象契约本身无运行时行为；其**外部实现可行性**由 TC-WINDOW-001 覆盖 | — |
| `wasm_aria.h` | 仅 WASM 后端使用，本机构建不可用 | — |

## 2 用例清单

### 2.1 载体基线

#### TC-WINDOW-001 无窗口载体的构建与运行基线

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-001 |
| 测试目的 | 确认载体可构建、不挂起事件循环地运行完毕，且无头路径能产出真实 PNG 产物 |
| 前置条件 | 位于仓库根目录；`build/` 已完成 CMake 配置；本机工具链可用 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 构建载体：`cmake --build build --target demo_multi_window demo_custom_surface`（纯执行，无预期结果）<br>2. 删除既有产物：`rm -f build/demo_custom_surface_*.png`（纯执行，无预期结果）<br>3. 运行 `./build/demo_custom_surface.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>4. 记录进程退出码<br>5. 检查 `build/` 下产出的 PNG 文件<br>6. 查看 `err.txt` 的内容、行数与级别 |
| 预期结果 | 4. 退出码为 0（该载体不进入事件循环，运行后自行结束；与多窗口载体不同，不会挂起等待关窗）<br>5. `build/demo_custom_surface_headless.png` 存在且体积非零（实测约 1.9 MB）<br>6. 恰 1 行，级别为 `INF`，消息为 `[demo_custom_surface] custom Surface PNG: writePNG: invalid dimensions`。<br>**判定要点**：该行是方案 A（自定义 `Surface` + `render_to_png`）的已知局限——自定义 `Surface` 在无头路径下未设定尺寸，故 PNG 写出失败；它被记录为 `INF` 而非 `ERR`，进程也未中止，这正是「降级不中止」在窗口层的体现（对照 `core` 模块的 TC-CORE-007）。方案 B 的产物即步骤 5 的文件 |

#### TC-WINDOW-002 多窗口载体启动基线

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-002 |
| 测试目的 | 确认多窗口载体启动后主窗正确显示，且初始窗口计数为 1 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；当前目录可写 |
| 依赖用例 | TC-WINDOW-001 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 查看窗口标题与客户区尺寸<br>3. 查看 `err.txt` 的内容与行数<br>4. 读取窗口内计数文本 |
| 预期结果 | 2. 标题为 `Aurora multi-window (main)`，客户区约为 520×380<br>3. 恰 1 行，级别为 `INF`，消息含 `[multi_window] main window shown (close it to exit)`<br>4. 显示 `windows = 1` |

### 2.2 多窗口生命周期

#### TC-WINDOW-003 新建辅助窗口并同步窗口计数

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-003 |
| 测试目的 | 验证新建窗口会产出独立窗口实体，且主窗的窗口计数随之增长 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；鼠标可用；当前目录可写 |
| 依赖用例 | TC-WINDOW-002 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 在主窗点击 `New auxiliary window` 按钮一次（纯执行，无预期结果）<br>3. 查看 `err.txt` 新增行的消息与新增窗口的标题，并读取主窗计数文本<br>4. 再次点击该按钮（纯执行，无预期结果）<br>5. 再次查看 `err.txt` 新增行、窗口标题与主窗计数 |
| 预期结果 | 3. 新增 1 行，级别 `INF`，消息形如 `[multi_window] opened window id= <N> total= 2`（`<N>` 为窗口 id，非零）；出现标题为 `Auxiliary #1` 的新窗口；主窗计数更新为 `windows = 2`<br>5. 新增行形如 `total= 3`（`id` 与上一次不同）；出现标题为 `Auxiliary #2` 的第二扇窗口；主窗计数更新为 `windows = 3`。**计数同步发生在帧末**，若读取过早可能仍显示旧值，等待约一帧后重读即可 |

#### TC-WINDOW-004 关闭单个辅助窗口不影响其他窗口

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-004 |
| 测试目的 | 验证每扇辅助窗口拥有独立生命周期：关闭其一不影响主窗与其余窗口继续渲染 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；鼠标可用 |
| 依赖用例 | TC-WINDOW-002, TC-WINDOW-003 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe`，并新建两扇辅助窗口（纯执行，无预期结果）<br>2. 在 `Auxiliary #1` 窗口内点击 `Close this window`（纯执行，无预期结果）<br>3. 观察主窗与 `Auxiliary #2` 窗口的存活与响应情况<br>4. 读取主窗计数文本 |
| 预期结果 | 3. `Auxiliary #1` 窗口消失；主窗与 `Auxiliary #2` 仍正常显示，且 `Auxiliary #2` 内的按钮仍可点击（未被连带冻结或关闭）<br>4. 约一帧后更新为 `windows = 2` |

#### TC-WINDOW-005 主窗按钮关闭最近打开的辅助窗口

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-005 |
| 测试目的 | 验证按窗口 id 程序化关闭的是最近打开的那一扇，而非任意一扇 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；鼠标可用 |
| 依赖用例 | TC-WINDOW-002, TC-WINDOW-003 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe`，依次新建两扇辅助窗口（`Auxiliary #1`、`Auxiliary #2`）（纯执行，无预期结果）<br>2. 在主窗点击 `Close last auxiliary window` 按钮（纯执行，无预期结果）<br>3. 观察哪一扇辅助窗口消失<br>4. 读取主窗计数文本 |
| 预期结果 | 3. 消失的是 `Auxiliary #2`（最近打开者），`Auxiliary #1` 保留并仍可交互<br>4. 约一帧后更新为 `windows = 2` |

### 2.3 窗口角色与模态

#### TC-WINDOW-006 模态对话框屏蔽拥有者输入并在关闭后恢复

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-006 |
| 测试目的 | 验证模态窗口打开期间拥有者窗口的输入被屏蔽，且关闭模态后无需额外操作即自动恢复 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；鼠标可用 |
| 依赖用例 | TC-WINDOW-002 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 在主窗点击 `Open modal dialog (blocks main window)` 按钮（纯执行，无预期结果）<br>3. 查看新窗口的标题与尺寸，并读取 `err.txt` 的行数<br>4. 在主窗内点击 `New auxiliary window` 按钮（纯执行，无预期结果）<br>5. 检查主窗计数文本与 `err.txt` 是否变化，并观察两窗的激活外观<br>6. 在模态窗口内点击 `Close modal` 按钮（纯执行，无预期结果）<br>7. 再次在主窗内点击 `New auxiliary window` 按钮（纯执行，无预期结果）<br>8. 检查主窗计数文本与 `err.txt` |
| 预期结果 | 3. 出现标题为 `Modal dialog`、客户区约 360×200 的窗口；`err.txt` 行数**不因打开模态而增加**（打开模态不产生日志）<br>5. 主窗计数文本**不因该点击而增加**：打开模态后计数即已变为 `windows = 2`（模态窗自身计入 `window_count()`），点击后仍为 `windows = 2`；`err.txt` **无新增行**（主窗输入确被屏蔽，按钮回调未执行）；模态窗口为激活外观、主窗为非激活外观<br>8. 主窗计数文本较关闭模态后增加 1（实测 `windows = 2`，即主窗加新建的辅助窗口，比打开模态前的 1 多 1）、`err.txt` 新增 1 行 `[multi_window] opened window id=`（输入已自动恢复，无需点击主窗激活） |

### 2.4 跨窗通知

#### TC-WINDOW-007 跨窗广播送达所有窗口

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-007 |
| 测试目的 | 验证经窗口总线发布的一次通知能被**所有**存活窗口收到，而非仅发送者或单扇窗口 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；鼠标可用 |
| 依赖用例 | TC-WINDOW-002, TC-WINDOW-003 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe`，并新建两扇辅助窗口（纯执行，无预期结果）<br>2. 在主窗点击 `Broadcast to all windows (bus)` 按钮一次（纯执行，无预期结果）<br>3. 同时查看两扇辅助窗口的回显区文本<br>4. 再点击该按钮两次（纯执行，无预期结果）<br>5. 再次查看两扇辅助窗口的回显区文本 |
| 预期结果 | 3. **两扇**辅助窗口的回显区**同时**更新为 `broadcast #1`（不止一扇）<br>5. 两扇窗口均更新为 `broadcast #3`（序号递增，与点击次数一致） |

### 2.5 显示器

#### TC-WINDOW-008 主窗移动到下一台显示器

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-008 |
| 测试目的 | 验证窗口可在显示器之间迁移，且迁移后尺寸与内容保持不变 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；**本机连接 ≥2 台显示器**；鼠标可用 |
| 依赖用例 | TC-WINDOW-002 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe 1> out.txt 2> err.txt`，记录主窗所在显示器（纯执行，无预期结果）<br>2. 在主窗点击 `Move main window to next display` 按钮（纯执行，无预期结果）<br>3. 查看 `err.txt` 新增行的消息<br>4. 观察主窗当前的显示器位置、尺寸与内容完整度 |
| 预期结果 | 3. 新增 1 行，级别 `INF`，消息形如 `[multi_window] moved main window to display <显示器名称>`（若本机实际只有一台显示器则输出 `single display; nothing to move to`——此时本用例应为 `SKIP` 而非 `FAIL`）<br>4. 主窗出现在下一台显示器上；客户区尺寸与内容与迁移前一致，无缩放错乱、无内容丢失 |

#### TC-WINDOW-009 跨不同 DPI 显示器后内容缩放正确

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-009 |
| 测试目的 | 验证窗口迁移到 DPI 不同的显示器后，内容按新显示器的缩放比例重排，不出现模糊或错位 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；**本机连接 ≥2 台显示器且两者 DPI 缩放比例不同**；鼠标可用 |
| 依赖用例 | TC-WINDOW-002, TC-WINDOW-008 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe`，记录主窗在原始显示器上的文字清晰度与按钮尺寸（纯执行，无预期结果）<br>2. 点击 `Move main window to next display` 迁移到 DPI 不同的显示器（纯执行，无预期结果）<br>3. 对比迁移前后的文字清晰度与控件尺寸<br>4. 在迁移后的窗口内点击 `New auxiliary window`，观察新建窗口的尺寸与内容 |
| 预期结果 | 3. 文字在新显示器上清晰可辨（不出现位图放大导致的模糊）；按钮与文字的相对尺寸比例与迁移前一致<br>4. 新建的辅助窗口尺寸与内容正常，未沿用旧显示器的缩放参数 |

### 2.6 退出路径

#### TC-WINDOW-010 主动退出结束帧循环

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-010 |
| 测试目的 | 验证程序化退出路径能结束应用的帧循环并干净收尾 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；鼠标可用 |
| 依赖用例 | TC-WINDOW-002 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe 1> out.txt 2> err.txt`，并新建一扇辅助窗口（纯执行，无预期结果）<br>2. 在主窗点击 `Quit app (Application::quit)` 按钮（纯执行，无预期结果）<br>3. 记录进程退出码<br>4. 查看 `err.txt` 全文 |
| 预期结果 | 3. 退出码为 0；**所有窗口（含仍打开的辅助窗口）随之关闭**，进程不残留<br>4. 无 `ERR` 或 `FTL` 级日志 |

#### TC-WINDOW-011 关闭主窗结束进程

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-011 |
| 测试目的 | 验证关闭主窗这一默认退出路径能结束帧循环并干净收尾 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；鼠标可用 |
| 依赖用例 | TC-WINDOW-002 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 点击主窗标题栏的关闭按钮（纯执行，无预期结果）<br>3. 记录进程退出码并确认窗口全部消失<br>4. 查看 `err.txt` 全文 |
| 预期结果 | 3. 退出码为 0；进程列表中不再存在该进程，无窗口残留<br>4. 无 `ERR` 或 `FTL` 级日志 |

#### TC-WINDOW-012 主窗关闭后辅助窗口存活（LastWindowClosed 语义）

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-012 |
| 测试目的 | 验证默认退出策略下关闭主窗**不**连带关闭其他窗口，进程存活到最后一扇窗口关闭为止 |
| 前置条件 | 载体 `demo_multi_window` 已构建成功；鼠标可用 |
| 依赖用例 | TC-WINDOW-002, TC-WINDOW-003 |
| 操作步骤 | 1. 启动 `./build/demo_multi_window.exe 1> out.txt 2> err.txt`，并新建一扇辅助窗口（纯执行，无预期结果）<br>2. 关闭主窗的标题栏关闭按钮（纯执行，无预期结果）<br>3. 记录进程存活状态与存活窗口清单，并查看 `err.txt` 新增行<br>4. 关闭剩余的辅助窗口（纯执行，无预期结果）<br>5. 记录进程退出码与窗口清单<br>6. 查看 `err.txt` 全文 |
| 预期结果 | 3. 进程**仍存活**，只剩标题为 `Auxiliary #1` 的窗口；`err.txt` 新增 1 行 `INF`，消息形如 `[app] window host closed and reaped: id= <N>`（`<N>` 为主窗 id）<br>5. 退出码为 0，无窗口残留<br>6. 无 `ERR` 或 `FTL` 级日志 |

**关于 TC-WINDOW-011 与 TC-WINDOW-012 的分工**：`ExitPolicy::LastWindowClosed`（`window.h` 的默认策略，语义见 `specification/06-app-platform.md` §2.4）下，「关闭主窗即退出」只在主窗是**最后一扇**窗口时成立；仍有辅助窗口时进程必须存活。两例合起来覆盖该边界，任何单独一例都不足。

### 2.7 GLFW 后端 DPI 换算与缩放上报

#### TC-WINDOW-013 GLFW 后端缩放换算自洽且跨屏后上报新缩放

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-013 |
| 测试目的 | 验证 GLFW 后端把窗口尺寸与帧缓冲的物理像素 / 逻辑 dp 两套口径保持自洽，且跨不同 DPI 显示器后把新缩放如实上报给上层 |
| 前置条件 | 已按 §1.2 建好 `build-verify-glfw` 并构建出 `aurora_verify_glfw_dpi`；**跨屏段另需本机连接 ≥2 台缩放不同的显示器**（单显示器时该段记 `SKIP`，自动段仍须执行）；本机需有活动桌面会话（锁屏时窗口无法接收注入消息） |
| 依赖用例 | 无 |
| 操作步骤 | 1. 运行 `./build-verify-glfw/aurora_verify_glfw_dpi.exe 1> out.txt 2> err.txt`，记录退出码与 `out.txt` 中的 `scale_factor()` 读数（纯执行，无预期结果）<br>2. 查看 `out.txt` 中标记 `(b1)` 至 `(b4)` 的四行断言结果<br>3. 查看 `out.txt` 中标记 `(c1)`、`(e1)` 至 `(e3)`、`(e5)`、`(e6)` 的六行断言结果<br>4. 查看 `err.txt` 的行数<br>5. 加上 `--interactive` 重跑，在探针窗口出现后将其**拖到缩放比不同的显示器**，待控制台提示后按回车（纯执行，无预期结果）<br>6. 查看退出码与 `out.txt` 中标记 `(d1)` 至 `(d4)` 的断言结果 |
| 预期结果 | 2. 四行均为 `PASS`：`size()` 等于请求的 480x320 逻辑 dp、`framebuffer_size()` 等于 480x320 乘 `scale_factor()`、且 `逻辑尺寸 x scale` 与帧缓冲逐位相符（`(b4)` 证明帧缓冲未退化为逻辑尺寸）<br>3. 六行均为 `PASS`：`scale_factor()` 未因构造期校正而误报（`count=0`）；注入 `WM_DPICHANGED` 后 handler 被调用且收到的值等于注入 DPI/96 并与 `scale_factor()` 一致；**再注入同一 DPI 时 handler 不再被调用**（`(e5)` 的计数与前一步相同）且已采纳的缩放保持不变（`(e6)`）<br>4. `err.txt` 为 0 字节（探针输出全走 stdout）<br>6. `(d1)` 至 `(d4)` 均为 `PASS`（handler 收到新缩放、该值与 `scale_factor()` 一致、跨屏后一帧的帧缓冲按新缩放重算），退出码为 0 |

**本例与 TC-WINDOW-008 / 009 的分工**：那两条走 `demo_multi_window` 的 Win32 宿主路径、以**人眼**判定内容清晰度；本条走 GLFW 后端的探针、以**断言**判定数值自洽与上报时序。两者不可互相替代——Win32 路径正确不代表 GLFW 正确：GLFW 3.3 起窗口尺寸用的是屏幕坐标（物理像素），而 aurora 的窗口模型是逻辑 dp，此前该后端正是漏了这层换算（把 `glfwGetWindowSize` 当 dp 用），100% DPI 下两种单位解读重合故在 CI 上完全不显形。

**为什么 `(e5)` 这条不能省**：GLFW 自身**不做**「值未变则跳过」的去重（`win32_window.c` 收 `WM_DPICHANGED` 时
无条件调 `_glfwInputWindowContentScale`，后者只要注册了回调就无条件派发），所以「再注入一次相同 DPI」是
驱动 Aurora 侧去重分支（`on_content_scale` 的 `if (next == self->scale) return;`）的**唯一**手段。少了它，
该分支在自动段永远走不到——删掉去重后探针仍全绿，这类假绿已在本仓发生过一次（判据空转由变异注入暴露，
非由代码走查发现）。

**单显示器环境下本例的记法**：自动段（步骤 1-4）照常执行并记其结果；步骤 5-6 因前置不满足记 `SKIP`，
此时探针自身报 `PENDING MANUAL` 且退出码为 3。⚠️ **退出码 3 是「待验收」不是「通过」**，不得记 `PASS`。
本机当前即此状态（仅一块物理显示器），故下方记录表中本例的人工段记 `SKIP`。

### 2.8 客户端自绘装饰（CSD）

#### TC-WINDOW-014 X11 后端自绘装饰策略映射与像素判据

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-014 |
| 测试目的 | 验证 `X11Surface` 对 `WindowStyleOptions::decoration` 的三路映射：`ClientSide` 撤 WM 口沿后自绘标题栏带真绘出且安全区上报栏高；`Auto`（SSD）与 `Frameless` 装饰零入侵应用内容 |
| 前置条件 | 仓库根目录；`build-verify-x11` 已按 §1.2 的 X11 探针口径构建（三开关：`AURORA_BACKEND_X11` / `AURORA_ENABLE_DEBUG` / `AURORA_BUILD_VERIFY_TOOLS`）；`DISPLAY` 指向可达的 X server |
| 依赖用例 | 无 |
| 操作步骤 | 1. 运行 `DISPLAY=:0 ./build-verify-x11/aurora_verify_x11_csd 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 记录退出码<br>3. 查看 `out.txt` 的 PASS/FAIL 行、`band=`/`below=` 像素行与 `content_inset` 行<br>4. 查看 `err.txt` 应为空<br>5. （人工目视段）改用可见性 Normal 的最小示例或探针加 `--interactive` 观察：悬停三按钮的底色反馈、按压深于悬停、按住标题空白拖动窗口、标题双击切换最大化 |
| 预期结果 | 2. 退出码 0<br>3. `content_inset` 行 `top=36.0` 且 `left/right/bottom` 为 0；`band=303030`、`below=FFFFFF`；恰 7 行 `[PASS]`、0 行 `[FAIL]`（client-side 三条 + auto 两条 + frameless 两条）<br>4. 恒空（探针输出全走 stdout）<br>5. 悬停底色即时出现且随指针离开消失；按压底色深于悬停且松手才触发动作（拖开即取消）；拖动平滑跟手；双击在最大化与还原间切换 |

#### TC-WINDOW-015 Win32 后端自绘装饰策略映射、热区与释放触发判据

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-015 |
| 测试目的 | 验证 `Win32Host` 对 `WindowStyleOptions::decoration` 的五档映射：`WM_NCCALCSIZE` 吞非客户区使客户区 = 整窗（最大化拉回显示器工作区）；`ClientSide` 标题栏带真绘出（AdwaitaDark `#303030`）且安全区上报栏高；五档的 `WM_NCHITTEST` 热区逐点与共享层口径重合；按钮**释放触发**与「按下拖离松手不动作」取消语义；降级（`shadow_margin_dp` 显式关闭）热区归零；`set_title_bar_style` 热更生效 |
| 前置条件 | 仓库根目录；`build-verify-win32`（或追加了 `-DAURORA_BUILD_VERIFY_TOOLS=ON` 的默认 `build/`）已按 §1.2 的 Win32 探针口径构建（三开关：`AURORA_BACKEND_WIN32` / `AURORA_ENABLE_DEBUG` / `AURORA_BUILD_VERIFY_TOOLS`）；DWM 桌面合成开启（关闭时降级判据自适应，探针自行探测） |
| 依赖用例 | 无 |
| 操作步骤 | 1. 运行 `./build-verify-win32/aurora_verify_win32_csd.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 记录退出码<br>3. 查看 `out.txt` 的 PASS/FAIL 行、`#RRGGBB` 像素行、`HT*` 命中行与 `checks=` 汇总行<br>4. 查看 `err.txt` 应为空<br>5. （人工目视段）拖动 ClientSide 窗口标题带空白移动窗口、标题带双击切换最大化、Win+方向键 Aero Snap、确认 Alt+Space 系统菜单在**系统档**可用（自绘档不提供，属平台边界见 `BUILD_OPTIONS.md` 平台差异注记） |
| 预期结果 | 2. 退出码 0<br>3. `checks=47 pass=47`；`ClientSide` 段标题带 `#303030`、内容区 `#FFFFFF` 零入侵、`content_inset` `top=36`；热更后带 `#202020`（WindowsDark）且按压 `#991D11` 优先于悬停 `#C42B1C`；Auto 段带像素 `#FFFFFF` 且窗口顶部仍回报系统 caption；降级段左/底缘 `HTCLIENT` 化、角点回退标题带 `HTCAPTION`、带像素与栏高不变；最大化段客户区 = 工作区、左缘 `HTCLIENT`、释放最大化钮还原<br>4. 恒空（探针输出全走 stdout）<br>5. 拖动/双击/Aero Snap 由系统 `HTCAPTION` 白给、平滑跟手；系统档 Alt+Space 弹出系统菜单 |

#### TC-WINDOW-016 CSD 预览窗按可见位置点击零漂移（Win32 真机走查）

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-016 |
| 测试目的 | 验证 `demo_csd_gallery` 预览窗在真实窗口环境下「按控件可见位置点击即命中」——`ClientSide` host 自绘路径四按钮逐一生效，`Borderless`/`Frameless` 控件级 TitleBar 的点击命中链建立在绘制位置（绘制与命中零漂移，验收判据 3） |
| 前置条件 | 仓库根目录；`build/` 已构建载体 `demo_csd_gallery`（`cmake --build build --target demo_csd_gallery`）；DWM 桌面合成开启；活动桌面会话（锁屏时窗口无法接收注入输入）；真实鼠标或等效指针注入通道 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 启动载体：`./build/demo_csd_gallery.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 在主控制窗点击 `ClientSide preview` 按钮，等预览窗出现（纯执行，无预期结果）<br>3. 按预览窗内 `Cycle title-bar theme (host self-draw)` 按钮的可见位置点击一次（纯执行，无预期结果）<br>4. 读取预览窗状态行文本与顶部自绘标题带的整带配色<br>5. 按 `Toggle window frame shadow` 按钮的可见位置点击一次（纯执行，无预期结果）<br>6. 读取状态行文本<br>7. 按 `Toggle title-bar icon` 按钮的可见位置点击一次（纯执行，无预期结果）<br>8. 读取状态行文本与标题带左端图标槽<br>9. 把该预览窗先缩矮到 `Close this preview` 按钮完全不可见，再向下拉长使该按钮重新可见（纯执行，无预期结果）<br>10. 按拉长后 `Close this preview` 按钮的可见位置点击一次（纯执行，无预期结果）<br>11. 查看预览窗存活状态与 `err.txt` 的新增行<br>12. 点击主控制窗 `Borderless preview` 按钮，在出现的预览窗内依次点击控件级 TitleBar 上的 `Info`、`−`、`□`、`×`（纯执行，无预期结果）<br>13. 查看预览窗存活状态与 `err.txt` 的新增行<br>14. 在该预览窗内按可见位置点击 `Close this preview`（纯执行，无预期结果）<br>15. 查看窗口状态与 `err.txt` 的新增行<br>16. 点击主控制窗 `Frameless preview` 按钮，重复步骤 12 与 14 的点击序列（纯执行，无预期结果）<br>17. 查看窗口状态与 `err.txt` 的新增行<br>18. 查看 `err.txt` 全文 |
| 预期结果 | 4. 状态行由 `host title-bar theme → <主题名>` 更新为循环序（AdwaitaDark → AdwaitaLight → WindowsDark → WindowsLight）的下一档；顶部自绘标题带整带配色随主题即时重绘<br>6. 状态行更新为 `window frame shadow → off`（若点击前已为 `off` 则更新为 `on`，即与点击前状态翻转）<br>8. 状态行更新为 `title-bar icon → set`（若点击前已为 `set` 则 `cleared`）；`set` 后标题带左端出现 24×24 双色演示图标，`cleared` 后图标消失<br>11. 预览窗关闭消失；`err.txt` 新增 1 行，级别 `INF`，消息形如 `[app] window host closed and reaped: id= <N>`（`<N>` 为该预览窗 id）。**判据要点**：点击发生在拉长后按钮的可见位置——修复前该点击落空（须上移约一个标题栏高度才生效），此步骤即原始缺陷场景<br>13. 窗口保持存活不关闭；`err.txt` 恰新增 1 行，级别 `INF`，消息含 `csdg: info clicked`（控件在其绘制位置被命中）；`−` / `□` / `×` 三钮不产生新增行（其表现为 Win32 平台范围空动作，见下方注记）<br>15. 预览窗关闭消失；`err.txt` 新增 1 行回收行（与步骤 11 同格式）<br>17. 与步骤 13 / 15 同口径：`Info` 命中日志新增 1 行、`−` / `□` / `×` 无新增行且窗口存活、`Close this preview` 后窗口消失并新增 1 行回收行<br>18. 除上述 `INF` 行外无 `ERR` / `FTL` 级日志；可出现既有观察性 `WRN`（预览窗关闭时布局父链解除提示，详见执行记录备注） |

**本例与 、及控件级 TitleBar 三钮的平台范围**：步骤 9–11 复原 `demo_csd_gallery` 的原始缺陷场景（的动因）——向下拉长窗口露出 `Close this preview` 后，修复前按按钮可见位置点击无效、须点击其上方约一个标题栏高度才生效；修复后同一可见位置点击即命中。步骤 12–17 的控件级 TitleBar 走查中，`−` / `□` / `×` 经 `WindowChrome` 转发的 `Surface::close()` / `minimize()` / `toggle_maximize()` / `set_fullscreen()` ：minimize / toggle_maximize / set_fullscreen 在 Win32 / D3D11 经共享宿主已接 OS（与用户走系统菜单同路径），仅 close() 仍默认空实现、仅 Wayland（`xdg_toplevel`）额外覆盖（见 `specification/07-environment-modifier.md` 的「程序化窗口控制」段）——本次 2026-10-12 走查时 Win32 尚未接线，故录为无害空动作，属当时平台范围、非缺陷，更非本次命中修复的回归；命中是否对齐以 `Info` 动作日志与 `Close this preview` 的可见位置点击判定，不得把三钮的空动作记为失败。

### 2.9 关闭请求闸门（跨后端真机走查）

#### TC-WINDOW-019 关闭请求闸门的置位时机、否决保活与逐后端清位走查

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-019 |
| 测试目的 | 验证关闭请求闸门在真实窗口环境下的三项表现：OS 关闭钮的置位时点、否决后窗口不销毁且窗口管理器是否重发请求、各后端清位落点的实测差异 |
| 前置条件 | 仓库根目录；关闭闸门真机探针已按被测后端的口径构建（Win32 腿用本机默认 `build/` 追加 `AURORA_BUILD_VERIFY_TOOLS=ON` 重 configure，X11 / GLFW 腿按 §1.2 的独立构建目录，Wayland / macOS / WASM 三腿需对应平台真机）；活动桌面会话（锁屏时窗口收不到 OS 关闭消息）；真实指针或等效注入通道 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 启动装载了「首问否决、再问放行」闸门回调的关闭闸门真机探针，取 Win32 腿，确认主窗已显示（纯执行，无预期结果）<br>2. 点击探针主窗标题栏的关闭按钮一次（纯执行，无预期结果）<br>3. 读取探针输出的关闭请求置位时点记录（相对 `pump_all_once` 与 `on_frame_` 的先后）与窗口存活状态<br>4. 等待约两帧后再次点击同一关闭钮一次（纯执行，无预期结果）<br>5. 读取闸门询问计数与窗口存活状态<br>6. 判定本后端在否决后**是否重发**关闭请求（以询问计数是否自增为据）<br>7. 切到放行档，再次点击关闭钮（纯执行，无预期结果）<br>8. 读取窗口存活状态与 `err.txt` 的回收行<br>9. 在 X11 会话（`DISPLAY` 指向可达 X server）下按同口径重跑步骤 1 至 8（纯执行，无预期结果）<br>10. 记录 X11 腿的三项实测（置位时点 / 是否重发 / 否决后是否存活）<br>11. 在 Wayland 会话下按同口径重跑步骤 1 至 8（纯执行，无预期结果）<br>12. 记录 Wayland 腿的三项实测<br>13. 在 GLFW 构建目录下按同口径重跑步骤 1 至 8（纯执行，无预期结果）<br>14. 记录 GLFW 腿的三项实测（含 `glfwSetWindowShouldClose` 清位后 `glfwWindowShouldClose` 是否回到假）<br>15. 在 macOS 真机上按同口径重跑步骤 1 至 8（纯执行，无预期结果）<br>16. 记录 macOS 腿的三项实测（AppKit 腿：`windowShouldClose:` 的置位时点、`cancel_close()` 清位是否生效、是否出现 fail-open `WRN`）<br>17. 在 WASM 页面壳下按同口径重跑步骤 1 至 8（纯执行，无预期结果）<br>18. 记录 WASM 腿的三项实测（含「否决任一窗口即否决全部」的共享标志降级是否如申报发生）<br>19. 汇总六腿记录，与 `specification/06-app-platform.md` §2.4 的申报逐条核对 |
| 预期结果 | 3. 置位时点落在帧内的 `pump_all_once` 之后、`on_frame_` 之前（即 OS 关闭消息由本帧 pump 带进来的当帧旗标）；窗口仍存活且当帧继续出图<br>5. 询问计数为 2（第一次置位与再置位各一次抬沿，同帧多次置位不重复问）；窗口**仍存活**，`err.txt` 无回收行<br>6. 计数自增即证明本后端的窗口管理器在否决后**不再重发**关闭请求；若计数持续自增则记为「重发」，须在记录表备注中写明重发频率（二者都属可接受实测，但必须与规格申报一致）<br>8. 窗口消失；`err.txt` 恰新增 1 行 `INF`，消息形如 `[app] window host closed and reaped: id= <N>`<br>10. 三项齐全且与 Win32 腿的口径逐项可比：置位时点同样落在 pump 之后，否决后窗口存活<br>12. 三项齐全；Wayland 的程序化 `Surface::close()` 写的是同一个后端位，故「程序化 / OS」两路在宿主记账位上须可分（来源判为 `Programmatic` 而非 `OperatingSystem`）<br>14. 三项齐全，且清位后 `glfwWindowShouldClose` 读回假<br>16. 三项齐全；macOS 腿如实记录清位是否生效与是否出现 fail-open `WRN`（`windowShouldClose:` 返回 NO 保住窗口、`cancel_close()` 清位为已接线实现）<br>18. 三项齐全；页面级单标志共享导致的「否决任一窗口即否决全部」须如实记录是否与规格申报一致<br>19. 六腿记录与规格申报逐条一致；凡申报为降级的项（WASM 共享标志）在实测中确有对应表现，未申报的项不得出现降级 |

**本例编号的取定**：现最高为 016；017 / 018 为同批预留后未落用的断档序号，按 §1.4「序号不复用」不作回填，本例取下一个可用序号 019。

**本例与 TC-WINDOW-011 / 012 的分工**：那两条走 `demo_multi_window` 的默认路径（不装闸门回调），只验「关闭能干净退出」与退出策略下的存活边界；本例装载闸门回调，验的是「关闭可被撤销」与逐后端的清位落点。既有 demo 载体不装闸门、无法承载，故本例载体为**探针（非 demo）**，构建口径同 §1.2 的各后端探针段（三开关：后端开关 / `AURORA_ENABLE_DEBUG` / `AURORA_BUILD_VERIFY_TOOLS`）。

**六腿不可互相替代的原因**：OS 关闭请求的置位发生在后端消息路径里，清位是各后端私有标志的回写，二者都是后端私事；无头底座的 `set_should_close(false)` 能证明闸门逻辑正确，不能证明「点了关闭钮窗口真的还在」——后者才是本例的判据，也是「否决后窗口管理器是否重发」这一问只有真机能回答的原因。

### 2.10 窗口几何态恢复（真机走查）

#### TC-WINDOW-020 三档几何态重启恢复与 Minimized 归 Normal 策略走查

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-020 |
| 测试目的 | 验证落盘的窗口几何态（Normal / Maximized / FullScreen）重启后能否回到那一档，以及 Minimized 按政策恢复为 Normal 并留 INFO——真实 OS 窗口环境下的端到端走查 |
| 前置条件 | 仓库根目录；几何态恢复真机探针已按被测后端的口径构建（Win32 腿用本机默认 `build/` 追加 `AURORA_BUILD_VERIFY_TOOLS=ON` 重 configure，X11 / GLFW 腿按 §1.2 的独立构建目录，Wayland / macOS / WASM 腿需对应平台真机）；探针宿主声明持久化键并挂接可落盘的 `Preferences`；活动桌面会话（锁屏时窗口收不到 OS 消息）；真实指针或等效注入通道 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 启动几何态恢复真机探针，取 Win32 腿，指定目标档 `Normal`：把主窗拖到非默认位置并缩放到非默认尺寸，正常关闭探针使几何落盘，再启动第二趟（纯执行，无预期结果）<br>2. 读取第二趟启动时的 mode 读数、主窗位置与尺寸，并查看 `err.txt` 新增行<br>3. 按同口径把目标档切为 `Maximized`：首趟切档后正常关闭落盘，启动次趟读取 mode 读数与窗口外观，并查看 `err.txt` 新增行<br>4. 按同口径把目标档切为 `FullScreen`：首趟切档后正常关闭落盘，启动次趟读取 mode 读数、窗口外观与 `err.txt` 新增行<br>5. 把主窗最小化后正常关闭落盘，启动次趟读取 mode 读数、窗口是否可见与 `err.txt` 新增行<br>6. 在 X11 会话（`DISPLAY` 指向可达 X server）下按同口径重跑 `Normal` / `Maximized` / `FullScreen` / `Minimized` 四组（纯执行，无预期结果）<br>7. 记录 X11 腿四组实测：mode 是否回到那一档、`Minimized` 是否如政策变 `Normal`、位置与尺寸是否恢复<br>8. 在 Wayland 会话下按同口径重跑四组（纯执行，无预期结果）<br>9. 记录 Wayland 腿四组实测<br>10. 在 GLFW 构建目录下按同口径重跑四组（纯执行，无预期结果）<br>11. 记录 GLFW 腿四组实测（含 `FullScreen` 一档的 WRN 留痕是否出现）<br>12. 在 macOS 真机上按同口径重跑四组（纯执行，无预期结果）<br>13. 记录 macOS 腿四组实测（`set_window_mode` 走 `miniaturize:` / `zoom:` / `toggleFullScreen:`，逐档读回 mode 与外观）<br>14. 在 WASM 页面壳下按同口径重跑四组（纯执行，无预期结果）<br>15. 记录 WASM 腿四组实测（无 OS 窗口语义，mode 是否停在 `Normal`、位置尺寸是否未动）<br>16. 汇总各腿记录，与 `specification/06-app-platform.md` §2.4「几何态恢复」的申报逐条核对，并将 mode 读数与「缩放上报」「几何恢复」两条独立偏差分开记录（Linux 位置恢复在 Wayland 上仍不可设，见第 9 条） |
| 预期结果 | 2. Win32 腿 `Normal`：mode 读数为 `Normal`；主窗位置与尺寸回到首趟落盘值（物理像素口径，Win32 的 `set_size` / `set_position` 为真实现，该档应逐位恢复）；`err.txt` 无新增 `ERR` / `FTL`（Normal 档恢复不产生日志）<br>3. Win32 腿 `Maximized`：mode 读数回到 `Maximized`，窗口以最大化外观呈现；`err.txt` 无新增行（该档只追几何态，不产生日志）<br>4. Win32 腿 `FullScreen`：经 `Win32Host::set_fullscreen` 真实 borderless 全屏落地（monitor 枚举 + 还原几何 + `WM_SIZE` 定档上报），mode 读数回到 `FullScreen`、无 WARN；此为真实实现，不再记「未实现」式降级（对照 2026-11-01 全屏落地）<br>5. Win32 腿 `Minimized`：mode 读数为 `Normal` 且窗口可见（非最小化外观）；`err.txt` 恰新增 1 行 `INF`（tag `"app"`），消息形如 `stored window mode is Minimized; restoring as Normal (key=<k>)`<br>7. X11 腿四组齐全：`Normal` 档的位置与尺寸应为**真实现**（`XResizeWindow` / `XMoveWindow` + `position()` 读回），位置与尺寸回到首趟落盘值（WM 装饰/重力可能带来固定像素偏移，按容差判读，不得因偏移记缺陷）；`Maximized` / `FullScreen` 两档 mode 读数应各自回到那一档；`Minimized` 一档同 Win32 口径（变 `Normal` + INFO）。mode 读数与位置尺寸读数**不得混为一谈**<br>9. Wayland 腿四组齐全：`Normal` 档的尺寸恢复经 `xdg_toplevel` 的 min/max 约束**提议**，最终由合成器 configure 决定——应记录尺寸是否按目标值落地（合成器可拒绝，属协议语义，不得记缺陷）；位置在协议层不可设，`set_position` 为显式 no-op，位置读数保持 `(0,0)` 属申报内降级；`Maximized` / `FullScreen` 应经 `xdg_toplevel` 最大化 / 全屏态真实生效<br>11. GLFW 腿四组齐全；`FullScreen` 一档同 Win32 口径（WRN 留痕 + mode 不声称到位）；其余三档 mode 读数各自回到那一档<br>13. macOS 腿四组齐全：`Normal` 档的位置与尺寸按落盘值恢复（`set_frame` 为真实现，Retina 下按 `backingScaleFactor` 折算，容差判读）；`Maximized` / `FullScreen` / `Minimized` 三档 mode 读数各自回到那一档并以原生外观佐证（zoom / 系统全屏 / 迷你化按钮）；`Minimized` 一档按政策恢复 `Normal` + INFO（口径同 Win32）<br>15. WASM 腿四组齐全；浏览器无 OS 窗口几何语义 ⇒ mode 停在 `Normal`、位置尺寸不动，属申报内平台范围，不得记为缺陷<br>16. 各腿记录与规格申报逐条一致；凡申报为降级的项（Win32 / GLFW 的 FullScreen、WASM 无 OS 语义、Wayland 位置不可设）在实测中确有对应表现；mode 读数与「缩放上报」「几何恢复」是两个独立偏差，须分开记录，不得互相解释 |

**本例编号的取定**：现最高为 019（关闭请求闸门用例）；017 / 018 为早期预留后未落用的断档序号——按 §1.4「序号不复用、新用例取下一个可用序号」不作断档回填，本例取 020。

**本例与既有读数的分工**：mode 恢复腿的消费点与另外两条偏差互相独立——①「缩放上报」（Linux 三后端均已接线；改系统缩放或跨屏后 `scale_factor` 是否跟随，影响的是 `Normal` 档的物理 ↔ 逻辑折算，见 §2.7 与 TC-WINDOW-013）；②「几何恢复」（X11 的位置/尺寸已真实下发；Wayland 尺寸为合成器可拒绝的提议、位置协议层不可设）。三者不得混为一个读数：mode 不对就说 mode，尺寸不对先分辨是哪条偏差。

**本例载体为真机探针（非 demo）**：既有 demo 不声明 `persist_id`、不挂几何存储，承载不了恢复腿；构建口径同 §1.2 的各后端探针段（后端开关 + `AURORA_BUILD_VERIFY_TOOLS`），每腿以「首趟落盘、次趟恢复」两趟运行。落盘只走正常关闭路径（`reap_closed` 收集步对 `should_close()==true` 的宿主执行并打一次性闩），故步骤里的关闭一律要求放行关闭，不用 `quit()` 代替。

### 2.11 活动窗口查询（真机走查）

#### TC-WINDOW-021 框架判定的活动窗与 OS 活动态一致性走查

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-021 |
| 测试目的 | 验证 `Application::active_window()` 的读数与 OS 前台 / 聚焦态在真实窗口环境下的关系：正常激活档二者应一致，失焦 / 切后台档可分叉——该分叉是申报内语义（本 API 只答「最近派发落在哪一扇」，**不等价于 OS 前台窗**），须真机读数一次确认 |
| 前置条件 | 仓库根目录；活动窗口真机探针已按被测后端口径构建（Win32 腿用本机默认 `build/` 追加 `AURORA_BUILD_VERIFY_TOOLS=ON` 重 configure，X11 / GLFW 腿按 §1.2 的独立构建目录）；活动桌面会话（锁屏时窗口收不到输入）；至少两扇可并排显示的窗口；真实指针与键盘输入通道 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 启动活动窗口真机探针，确认主窗与辅助窗均已显示（纯执行，无预期结果）<br>2. 读取初始的 `active_window()` 读数<br>3. 用鼠标点击辅助窗客户区一次（纯执行，无预期结果）<br>4. 读取 `active_window()` 读数，并以窗口管理器高亮的标题栏为准记下 OS 前台窗<br>5. 用鼠标点击主窗客户区一次（纯执行，无预期结果）<br>6. 读取 `active_window()` 读数与 OS 前台窗<br>7. 两窗不动，仅在主窗内移动鼠标（不按键）若干次（纯执行，无预期结果）<br>8. 读取 `active_window()` 读数<br>9. 把辅助窗切到后台（点桌面或其他应用）再切回辅助窗（纯执行，无预期结果）<br>10. 读取 `active_window()` 读数与 OS 前台窗<br>11. 关闭辅助窗并等待回收（纯执行，无预期结果）<br>12. 读取 `active_window()` 读数与 `err.txt` 的新增行 |
| 预期结果 | 2. 无记账记录 → 回落主窗 id（存活兜底），且非无效号<br>4. 读数为辅助窗 id，且与 OS 前台窗一致（该档二者应相同）<br>6. 读数为主窗 id，且与 OS 前台窗一致<br>8. 读数**不变**（仍为主窗 id）——指针 Move 不记账，悬停不得翻转活动窗<br>10. 切回辅助窗后读数为辅助窗 id；若 OS 因切后台暂未把该窗判为前台，二者可分叉，此分叉须如实记录且**不得记为缺陷**（本 API 不等价于 OS 前台态）<br>12. 读数为存活兜底（主窗 id），绝不为已回收的辅助窗 id；`err.txt` 恰新增 1 行 `INF`，消息形如 `[app] window host closed and reaped: id= <N>`（`<N>` 为该辅助窗 id） |

**本例编号的取定**：现最高为 020（几何态恢复用例）；017 / 018 为早期预留后未落用的断档序号——按 §1.4「序号不复用、新用例取下一个可用序号」不作断档回填，本例取 021。

**本例为何须真机**：无头底座读不到 OS 前台态，无法回答「框架判定与 OS 判定是否一致」。记账范围、兜底口径与回收清号本身由单测覆盖（`tests/unit/utest_application.cpp` 与 `tests/integration/itest_active_window.cpp`），本例只验二者在真实窗口环境下的关系——这是唯一一项无头面读不到、须真机读数一次的判据。

### 2.12 程序化窗控四槽（Win32 / D3D11 真机走查）

#### TC-WINDOW-022 Win32 / D3D11 程序化窗控四槽真机走查

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-022 |
| 测试目的 | 验证 Win32 / D3D11 家族的四枚程序化窗控公共入口（minimize / toggle_maximize / set_window_mode / set_fullscreen）在真实窗口上落到 OS（探针自动段以 `IsIconic` / `IsZoomed` / `GetWindowRect` 独立取证），并以人工目视核对任务栏最小化/还原动画与 Borderless 自绘标题栏场景的按钮行为 |
| 前置条件 | 仓库根目录；窗控真机探针已构建（本机默认 `build/` 追加 `-DAURORA_BUILD_VERIFY_TOOLS=ON` 重 configure 后 `cmake --build build --target aurora_verify_win32_window_mode`，后端开关 `AURORA_BACKEND_WIN32` 或 `AURORA_BACKEND_D3D11` 须有一者已开）；活动桌面会话（锁屏时窗口收不到 OS 消息）；真实指针输入通道（人工段） |
| 依赖用例 | 无 |
| 操作步骤 | 1. 运行 `aurora_verify_win32_window_mode` 探针，等待自动段跑完三档装饰（default / borderless / frameless），收集逐条 PASS / FAIL 行与退出码（纯执行，无预期结果）<br>2. 核对退出码与逐条判据行<br>3. 启动任一 Win32 家族 demo（如 `demo_multi_window`），点击自绘标题栏的最小化钮或调用 `Window::minimize()`，观察任务栏与还原动画（人工段）<br>4. 在 `demo_csd_gallery` 的 `Borderless` / `Frameless` 档预览窗上点击自绘标题栏的最小化 / 最大化钮（人工段）<br>5. 汇总自动段三档结果与人工段观感，与 `specification/06-app-platform.md` §5 能力位置位矩阵核对 |
| 预期结果 | 2. 退出码为 0；三档装饰下判据行全 PASS——`minimize()` 后 `IsIconic` 为真且应用级快照/回调恰一次报 `Minimized`；`toggle_maximize()` 在 `Normal` 上转 `IsZoomed`、再调矩形逐值回位（±1px）且报 `Normal`；`set_window_mode(Maximized)` 连调两次不翻转；`set_fullscreen(true)` 覆盖所在显示器整屏（±1px）、无 WARN，`set_fullscreen(false)` 还原进入前矩形、无 WARN<br>3. 最小化后任务栏留痕、还原动画正常（公共入口与用户点系统钮同走 `SC_*` 一条路径）<br>4. `Borderless` / `Frameless` 自绘标题栏钮驱动的窗控行为与系统钮一致（此前该场景四槽静默 no-op，已由 Win32 窗控四槽接线与全屏落地修复）<br>5. 自动段三档结果与矩阵一致（`runtime_window_mode` 为 true、`runtime_fullscreen` 为 true）；人工段观感如实记录，动画瑕疵属 OS 合成器范畴不得记为接线缺陷 |

**本例编号的取定**：现最高为 021（活动窗口查询用例），本例取 022。

**本例为何须真机**：无头 CI 建不了真实 HWND 与消息泵，`SC_*` → `WM_SIZE` → 上报链的整条接线只有真机上可证——单测（`tests/unit/utest_window_runtime_control.cpp`）只覆盖能力位申报与 `Window` / `WindowChrome` 两条透传链，探针自动段是唯一接线证据。人工段补两项机器判不了的事实：任务栏动画观感、自绘标题栏场景的按钮触达。

**X11 / Glfw 程序化窗控三腿的文档状态**：X11 与 Glfw 的 `set_fullscreen` / `set_window_mode(FullScreen)` 已接线（X11 发 `_NET_WM_STATE_FULLSCREEN` 原子、WM 接管几何还原；Glfw 经 borderless 铺满所在显示器、存/还原几何与装饰态、不改视频模式）；本批再补 `minimize()`（`X11` 转 `set_window_mode(Minimized)` → `XIconifyWindow` 收走窗口；`Glfw` 转发 `glfwIconifyWindow`）与 `toggle_maximize()`（`X11` 按 `Impl::mode` 快照走 EWMH `_NET_WM_STATE_MAXIMIZED_*` 原子、与 CSD 钮同源；`Glfw` 按 `Impl::maximized` 走 `glfwMaximizeWindow` / `glfwRestoreWindow` 请求语义、回调定档上报）——至此三枚公共切换腿全部接通，能力位 `runtime_fullscreen` 与 `runtime_window_mode` 均由 false 翻 true（见 `specification/06-app-platform.md` §5 矩阵，与 Win32 / D3D11 / Wayland / MacOS 同列；Wasm / Headless 仍 false）。独立真机探针 `aurora_verify_x11_window_mode` / `aurora_verify_glfw_window_mode` 已在全屏判据外追加 `toggle_maximize()`（`_NET_WM_STATE_MAXIMIZED_*` / `IsZoomed` 取证）与 `minimize()`（`IsUnmapped` / `IsIconic` 取证）两条判据，口径同本例 Win32 探针（OS 实值取证 + 能力矩阵核对）。


### 2.13 macOS 无障碍投影（协议面读回 + 已授权客户端 + 真人读屏）

#### TC-WINDOW-023 AppKit 无障碍投影的三级读回

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-023 |
| 测试目的 | 验证 `MacOSAxBridge` 的语义投影在真实 macOS 上被三级读者各按自己的路径读到：AppKit 协议面（与 VoiceOver 同径）、已授权的 `AXUIElement` 客户端、真人使用的读屏 |
| 前置条件 | 仓库根目录；macOS 真机（本项目实测环境为 macOS 26.7.2、SIP 开启）；AX 探针已按 §1.2 口径构建（须 `AURORA_BACKEND_MACOS=ON` + `AURORA_ENABLE_DEBUG=ON` + `AURORA_BUILD_VERIFY_TOOLS=ON`）；活动窗口会话（无窗口会话时探针以退出码 2 报环境不可用）；步骤 7 至 10 另需系统设置 → 隐私与安全性 → 辅助功能 中对本二进制（或承载终端）的授权与可用的读屏音频输出 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 以 §1.2 口径 configure 并构建 `aurora_verify_macos_ax`（纯执行，无预期结果）<br>2. 不带参数运行该探针一次，读取退出码、逐条判定行与投影树清单<br>3. 核对五类控件的投影是否逐类命中（按钮 / 勾选框 / 滑杆 / 静态文本 / 文本输入）及其名称<br>4. 核对每个投影元素的屏幕矩形，并在按钮中心做 `accessibilityHitTest:`<br>5. 对勾选框调用 `accessibilityPerformPress`，再重新投影读值<br>6. 读取 AX 客户端加强腿那一行的结局（`PASS` 或 `SKIP` 及其原因）<br>7. 在辅助功能中为本二进制授权后重跑步骤 2 至 6（纯执行，无预期结果）<br>8. 在同一构建目录跑 `./build/aurora_test_runner --run=etest_a11y_semantics --verbose`<br>9. 开启 VoiceOver（Cmd+F5），在探针窗口内逐元素浏览并记录读出的角色与名称<br>10. 用 VoiceOver 在按钮与勾选框上执行动作，记录界面状态是否随之改变<br>11. 核对探针输出全走 stdout，并检查 `err.txt`（stderr）的新增行 |
| 预期结果 | 2. 退出码 0，末行为 `summary: <pass>/<checks> checks passed` 且两数相等，判定行无 `FAIL`；投影树在首次查询前为空、查询后成树（桥的惰性激活）<br>3. 五类控件逐一命中且角色归并正确；勾选框的名称取自兄弟标签（名称回退链）<br>4. 屏幕矩形逐元素非空；`accessibilityHitTest:` 返回的元素即该按钮（角色与名称一致）<br>5. `accessibilityPerformPress` 被接受，重新投影后该勾选框的值翻转（动作真的回灌到框架）<br>6. 未授权时该行为 `SKIP` 且原因点名「客户端未获辅助功能授权」——未授权**不得**冒充通过，协议面判据即本例默认证据<br>8. `semantic_snapshot_matches_widgets` 在 `macos` 后端通过；`platform_bridge_projects_semantics` 未授权时按策略 skip 且 skip 原因点名 `aurora_verify_macos_ax`，授权后走通道断言并通过<br>9. VoiceOver 能逐元素读出角色与非空名称，五类控件可区分<br>10. 动作触发后界面状态改变（勾选翻转、按钮回调生效）——真人读屏读得出且动得了<br>11. stdout 含全部判定行与 `summary` 末行；stderr 至多 1 行既有的应用根解挂提示（`layout parent detached while the child widget is still alive`，同 TC-WINDOW-016 备注，属申报内现象不记缺陷），**不得**出现 `ERR` / `FTL` |

**本例编号的取定**：现最高为 022（Win32 / D3D11 程序化窗控四槽用例）；017 / 018 为早期预留后未落用的断档序号——按 §1.4「序号不复用、新用例取下一个可用序号」不作断档回填，本例取 023。

**本例为何分三级**：单测与内核快照只能证「桥算得出正确语义」，「系统读得到」须真机。三级可信强度递增但可得性递减：协议面（步骤 2 至 6）在任何有窗口的 macOS 会话可自动执行，故是默认证据；`AXUIElement` 客户端（步骤 7 至 8）与真人读屏（步骤 9 至 10）都受 TCC 授权约束——本机实测未授权时跨进程查询恒返 `-25211`、同进程查询虽成功但属性退化（逐元素角色均为 `AXApplication`、名称为进程名），故二者只能在授权后执行并按 SKIP 记账，不得降级为「查询成功即通过」。口径见 `specification/08-tooling.md` §8.2。

### 2.14 macOS OS 输入注入（同进程队列注入 + 已授权 CGEvent）

#### TC-WINDOW-024 AppKit 事件队列注入的整链读回与 CGEvent 加强腿

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-024 |
| 测试目的 | 验证 macOS 的 OS 级输入注入通道能把事件送达框架派发链并让控件真的改状态：默认证据取**同进程 AppKit 事件队列**注入（`[NSApp postEvent:]` → `nextEventMatchingMask:` → `sendEvent:` → 内容视图 `mouseDown:` / `keyDown:` → `MacOSSurface` 翻译 → 命中测试与手势 → 控件状态 + 帧像素），加强腿取**已授权的 `CGEvent` 全局注入**（真实 OS 输入流） |
| 前置条件 | 仓库根目录；macOS 真机（本项目实测环境为 macOS 26.7.2、SIP 开启）；OS 输入探针已按 §1.2 的 macOS 探针口径构建（须 `AURORA_BACKEND_MACOS=ON` + `AURORA_ENABLE_DEBUG=ON` + `AURORA_BUILD_VERIFY_TOOLS=ON`）；已登录的图形会话（无 WindowServer 时探针以退出码 2 报环境不可用）；步骤 9 至 10 另需系统设置 → 隐私与安全性 → 辅助功能 中对本二进制（或承载终端）的授权，且 etest 腿须置环境变量 `AURORA_E2E_OS_INPUT=1` |
| 依赖用例 | 无 |
| 操作步骤 | 1. 以 §1.2 口径 configure 并构建 `aurora_verify_macos_os_input`（纯执行，无预期结果）<br>2. 不带参数运行该探针一次，读取退出码、逐条判定行与末行 `summary`<br>3. 读取两条目标矩形判定行，确认勾选框与文本框的屏幕矩形取自 AppKit 协议面且非空<br>4. 读取 priming 点击那一行：探针在向无 widget 的角落投一次点击后，该 Checkbox 是否仍未选中<br>5. 读取指针段三行：首次点击前该 Checkbox 的语义状态、点击后其状态、以及该控件语义盒内的像素是否相对点击前变化<br>6. 读取第二次点击后的状态行（同点往返）<br>7. 读取键盘段两行：点击文本框取焦后投递合成 `keyDown`，再读 `on_changed` 捕获到的实值<br>8. 读取 `CGEvent` 加强腿那一行的结局（真前台化时 `PASS` 两行；已授权但未前台化时一条带原因的 `SKIP`；未授权时自我申报 + 静默复核两行加一条 `SKIP`），并记下 priming 前与 `raise/focus` 后两处 `state app_active=… window_key=… visible=…` 行<br>9. 在辅助功能中为本二进制授权后重跑步骤 2 至 8，读取加强腿是否转为真注入（纯执行，无预期结果）<br>10. 在同一构建目录跑 `AURORA_E2E_OS_INPUT=1 ./build/aurora_test_runner --run=etest_os_input --verbose`，读取四个用例各自的结局与 skip 原因<br>11. 核对探针输出全走 stdout，并检查 `err.txt`（stderr）的新增行 |
| 预期结果 | 2. 退出码 0，末行为 `summary: <pass>/<checks> checks passed` 且两数相等，判定行无 `FAIL`；fixture 建窗用 `WindowVisibility::Normal`——OS 输入不投递给隐藏窗口，该档是本层硬前提<br>3. 两条矩形行给出非空 `{{x, y}, {w, h}}`（几何取自协议面 `accessibilityFrame`，与读屏同一份；框架侧 `Surface::position()` 给的是**含标题带的窗口框**原点，无头面读不到客户区屏幕原点，故坐标只能由此取得）<br>4. `focus primer leaves the checkbox untouched` 通过。该铺垫是**硬前提而非优化**：`NSView` 默认 `acceptsFirstMouse:` 为 NO，窗口未取得激活态时 AppKit 把落在本进程的第一次 `mouseDown:` 用作「点击获焦」而不转发给视图——实测无铺垫时同一份判据十轮里两三次首点丢失（失败集合恒为「首点未翻 + 次点翻到了 + 终态非未选中」＝少一次转发，不是管线断裂），加铺垫后连跑十轮同数全绿；若该行读不到「未选中」即说明铺垫点落在了 widget 上，须查 fixture 而非改判据<br>5. 点击前未选中 → 点击后 `click toggles checkbox on` 与 `pixels change inside the checkbox box` 双双通过：状态与像素两个面同时改，缺一即说明派发落空或坐标错<br>6. `second click toggles checkbox back off` 通过——同一点往返两次，排除单向巧合<br>7. `character reaches the text input` 通过且明细为 `typed="a"`（判据取控件实值而非日志行数）<br>8. 未授权时须同时出现三件事：`cg channel self-reports unavailable without the grant`（拒绝码为 `GeneralNotSupported`）、`untrusted CGEventPostToPid delivers nothing at all`（裸投递不报错但状态纹丝不动）、末条 `SKIP` 点名未获辅助功能授权——「静默无效」的形态被固定为判据，未授权**不得**冒充通过；已授权**且 `raise/focus` 后 `[NSApp isActive]` 与 `isKeyWindow` 皆真**时该三条转为 `cg_click accepted` + `cg_click toggles checkbox through the real input stream` 且无 `SKIP` 行；已授权但两态任一为假（CI 无人值守会话的常见形态）时加强腿记一条带原因的 `SKIP`（明细点名 `global events would be silently dropped`），并打印 `state after raise/focus app_active=… window_key=… visible=…`——全局注入无前台接收方属环境性静默丢弃，不得判 `FAIL`，真前台化后仍不翻转则照常判红。priming 前那行 `state` 本机实测恒为 `app_active=0 window_key=0 visible=1`（经命令行启动的二进制不是前台应用），两条队列腿照常判绿——**key 态与前台态都不是队列腿的前提**（队列路径按事件自带的 `windowNumber:` 派发），故那行只供判读、不立判据<br>10. `sendinput_click_toggles_checkbox` 与 `postmessage_reaches_window_procedure` 与 `xtest_server_input_reaches_window` 三条按平台缺通道 skip 且原因点名 macOS 对应腿；`cgevent_input_reaches_window` 未授权时带原因 skip 且点名默认证据探针 `aurora_verify_macos_os_input`，授权后走通道断言并通过（macOS 腿只跑键盘通道：客户区屏幕原点不可得，指针全局坐标无法折算）<br>11. stdout 含全部判定行与 `summary` 末行；stderr 至多 1 行既有的应用根解挂提示（`layout parent detached while the child widget is still alive`，同 TC-WINDOW-016 备注，属申报内现象不记缺陷），**不得**出现 `ERR` / `FTL` |

**本例编号的取定**：现最高为 023（macOS 无障碍投影用例）；017 / 018 为早期预留后未落用的断档序号——按 §1.4「序号不复用、新用例取下一个可用序号」不作断档回填，本例取 024。

### 2.15 macOS 装饰档位映射（`Borderless` 与 `Frameless` 拆档真机判据）

#### TC-WINDOW-025 macOS 装饰档位映射：`Borderless` 保住原生边缘缩放、`Frameless` 不保住

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-WINDOW-025 |
| 测试目的 | 验证 macOS 把 `DecorationPolicy` 五档真正按契约落到 AppKit 掩码上：`Borderless` 的契约是「无标题栏但**保留**可拖拽缩放边框」，故该档建出的窗口必须同时满足「看不到标题栏与原生窗钮」与「边缘拖拽确实改尺、且新尺寸经框架读回」；`Frameless` 的契约是「完全无装饰」，故同一拖拽必须**不改尺**——两档不得再塌成同一份实现，也不得把 `Frameless` 顺手放宽成可缩放 |
| 前置条件 | 仓库根目录；macOS 真机（本项目实测环境为 macOS 26.7.2、SIP 开启、单块 1920x1080 显示器）；已按 §1.2 的 macOS 探针口径 configure 并构建 `aurora_verify_macos_surface`（须 `AURORA_BACKEND_MACOS=ON` + `AURORA_ENABLE_DEBUG=ON` + `AURORA_BUILD_VERIFY_TOOLS=ON`）；已登录的图形会话（无 WindowServer 时探针以退出码 2 报环境不可用）；步骤 9 需真人操作鼠标 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 以 §1.2 口径 configure 并构建 `aurora_verify_macos_surface`（纯执行，无预期结果）<br>2. 不带参数运行该探针一次，读取退出码、逐条判定行与末行 `summary`<br>3. 读取 `Borderless` 段的三条能力行：是否保留原生缩放能力、内容矩形是否铺满窗口框（附两侧的 `宽x高` 明细）、三枚标准窗钮是否已隐藏<br>4. 读取随行的 `drag geometry:` 观测行，记下窗口框尺寸与原点、起笔的屏幕坐标、换算到窗口自身坐标系的落点，以及 `visible=` / `key=` / `primed=` 三枚状态位<br>5. 读取 `Borderless` 段的两条拖拽行：右下角拖拽是否真的改了窗口尺寸（附改尺前后的明细）、`Surface::size()` 是否跟着改<br>6. 读取固定尺寸那一条：`resizable = false` 的 `Borderless` 窗口是否仍无缩放能力<br>7. 读取 `Frameless` 段三行：是否创建成功、是否**无**缩放能力、同一拖拽后尺寸是否保持不变<br>8. 在同一构建目录连跑该探针多轮（本例取证取六轮），比对各轮的 `summary` 是否同数<br>9. 由真人用鼠标在该 `Borderless` 窗口的右下边缘拖一次，读取窗口是否改尺、内容是否随动<br>10. 核对探针输出全走 stdout，并检查 `err.txt`（stderr）的新增行 |
| 预期结果 | 2. 退出码 0，末行为 `summary: <pass>/<checks> checks passed` 且两数相等，判定行无 `FAIL`<br>3. 三条全过：`borderless keeps the native resize capability`（`isResizable` 为真）；`borderless content rect fills the frame` 明细两侧同数（实测 `300x200 vs 300x200`，顶边内缩 0——`FullSizeContentView` 下内容区与窗口框重合，自绘装饰不再叠加一份原生标题带偏移）；`borderless hides the close / miniaturize / zoom button` 三行——`titleVisibility` 与标题带透明只藏「栏」，窗钮必须逐枚隐藏，否则「无标题栏」档同时出现原生红黄绿与自绘装饰<br>4. 观测行的 `local=` 落点须落在该窗口自身坐标系的下缘右角（实测 `298,3`，即宽 −2、下缘上方 3pt），`visible=1`、`primed=1`；**`key=` 与 `primed=` 都不构成判据**——本腿的稳定前提是「窗口在序 + 事件队列已泵空 + 起笔前先向窗框几何中心补投一次按下—抬起作 priming」（载体在投递前先 `makeKeyAndOrderFront:` 并泵 60 轮，再做单轮 priming）。后台图形会话里 `isKeyWindow` 恒为 0（改尺照常发生），而同一台机器上改尺成功的行既读到过 `key=0` 也读到过 `key=1`，两读皆绿，故不得把焦点读数写进判据<br>5. 两条同过：`borderless corner drag really resizes the window` 明细须显示**双轴**都按拖拽位移改尺（实测 `300x200 -> 396x296`，12 段 ×8pt 即在两轴上各 +96），`Surface::size() follows the native resize` 明细与其同数——证到框架的尺寸读回跟着原生改尺走，而不是只改了原生一侧<br>6. `borderless with resizable=false stays non-resizable` 通过：缩放能力的唯一来源是 `WindowStyleOptions::resizable`，`Borderless` 档不得绕过它<br>7. `frameless keeps no resize capability` 与 `frameless corner drag changes nothing` 双双通过（明细两侧同数）——契约要求的「完全无装饰、无缩放边框」必须实测成立，否则本例的拆档就是把 `Frameless` 放宽了<br>8. 各轮 `summary` 同数（实测单轮 priming 后连跑六轮、格式化后复跑一轮同为 `82/82`），无某轮才出现的偶发 `FAIL`——本腿确有偶发形态（见执行记录：未加 priming 时三连跑两轮 `300x200 -> 300x200`），故只跑一轮不足以下结论。**总数会随该探针新增判据而变，本例只要求「同一构建口径下各轮同数」**：装饰档位段之外又补进四条 MediaQuery 腿（屏幕尺寸 / 非窗口尺寸 / 朝向 / `size` 跟随表面，口径见 `specification/08-tooling.md` §7.5）后，`AURORA_ENABLE_DEBUG=ON` 口径的总数实测为 `86/86`；`AURORA_ENABLE_DEBUG=AUTO` 口径因截图段被跳过而少 6 条，实测 `80/80`——两口径各自的判据内容不同，不得跨口径比数<br>9. 真人拖拽时该窗随鼠标改尺、内容区同步重绘且无黑边或撕裂；若自动腿全绿而真人拖不动，说明改尺只来自投递侧，须回查掩码映射而不是改判据<br>10. stdout 含全部判定行、观测行与 `summary` 末行；stderr **不得**出现 `ERR` / `FTL` |

**本例编号的取定**：现最高为 024（macOS OS 级输入注入用例），本例取 025；序号不复用、不回填断档（§1.4）。

**本例为何不给 `begin_window_resize` 立判据**：macOS 不设该覆写。Win32 的 `WM_NCLBUTTONDOWN + HT*` 与 Wayland 的 `xdg_toplevel.resize` 是「自绘边框的按下必须由 App 转交 OS 接管整段拖拽」的桥；AppKit 的 `NSWindow` 窗框视图本来就在做同一件事——本例步骤 5 证的正是这条原生通道被打开。补一层覆写等于给同一次拖拽写两份实现、两个结局。另需记下：`WindowChrome::begin_resize` / `Surface::begin_window_resize` 在**控件层无任何调用方**（`TitleBar` 只消费 `begin_move`，控件层无边缘命中测试），X11 连 `begin_window_move` 也未覆写——那是跨后端的 CSD 缩放整链缺口，与 macOS 无关，本例不代为判定。口径见 `specification/07-environment-modifier.md` §4.1。

## 3 执行记录表

| 用例编号 | 执行日期 | 执行人 | 结果 | 失败步骤号 | 实际现象 | 缺陷编号 | 备注 |
|:---|:---|:---|:---|:---|:---|:---|:---|
| TC-WINDOW-001 | 2026-09-26 | Qoder Agent | PASS | | 步骤 4：退出码 0。步骤 5：`build/demo_custom_surface_headless.png` 存在且为 1920813 字节（约 1.9 MB）。步骤 6：`err.txt` 恰 1 行，级别 `INF`，消息为 `[demo_custom_surface] custom Surface PNG: writePNG: invalid dimensions`，`out.txt` 为 0 字节 | | 步骤 1 的两个目标在既有 `build/` 目录构建成功。该行属 §1.2 已登记的方案 A 构造局限，按 §1.2 不记缺陷，且其 `INF` 级别与「不中止」语义正是本例的判定要点 |
| TC-WINDOW-002 | 2026-09-26 | Qoder Agent | PASS | | 步骤 2：标题 `Aurora multi-window (main)`，窗口 802x626 物理像素、客户区 780x570 物理像素，本机 DPI 缩放 150% 即 520x380 逻辑。步骤 3：`err.txt` 恰 1 行 `INF`，消息含 `[multi_window] main window shown (close it to exit)`。步骤 4：计数文本为 `windows = 1` | | 计数文本以窗口自身像素读数为准（经 `PrintWindow` 抓取），无障碍树同值。主窗 6 个按钮的无障碍名与 §2 用例引用的标签逐一对应 |
| TC-WINDOW-003 | 2026-09-26 | Qoder Agent | PASS | | 步骤 3：新增 1 行 `INF` 且消息为 `[multi_window] opened window id=2 total=2`，出现标题 `Auxiliary #1`（客户区 660x450 物理像素即 440x300 逻辑），主窗计数像素读数 `windows = 2`。步骤 5：新增行 `opened window id=3 total=3`（id 与上次不同），出现 `Auxiliary #2`，主窗计数像素读数 `windows = 3` | | 回调线程 id 与启动行一致，即点击在 UI 线程派发。顺带观察：此刻无障碍树仍回读 `windows = 2`（快照滞后于帧末更新），故窗口内文本一律以像素读数判定 |
| TC-WINDOW-004 | 2026-09-26 | Qoder Agent | PASS | | 步骤 3：点击 `Auxiliary #1` 内的 `Close this window` 后该窗消失并新增 `INF` 行 `[app] window host closed and reaped: id=2`，主窗与 `Auxiliary #2` 均存活可交互（主窗随后仍可新建窗口并记 `opened window id=4 total=3`，`Auxiliary #2` 的关闭按钮点击后同样正常关闭）。步骤 4：主窗计数像素读数 `windows = 2` | | 「#2 按钮仍可点击」以点击其自身关闭按钮并观察窗口消失来证明，而非仅看外观 |
| TC-WINDOW-005 | 2026-09-26 | Qoder Agent | PASS | | 步骤 3：消失的是 `Auxiliary #2`（`err.txt` 记 `[app] window host closed and reaped: id=3`，id=3 即第二次新建者），`Auxiliary #1` 保留。步骤 4：主窗计数像素读数 `windows = 2` | | 「最近打开者」以 `err.txt` 的 id 对照确认：第二次新建记 `opened window id=3`，被回收的正是 id=3 |
| TC-WINDOW-006 | 2026-09-28 | Qoder Agent | PASS | | 步骤 3：出现标题 `Modal dialog`、客户区 540x300 物理像素（即 360x200 逻辑）的窗口，`err.txt` 行数保持 1，未因打开模态而增加。步骤 4/5：真实指针点击（`SetCursorPos` + `mouse_event`）取两组坐标各做「模态前→模态中→关模态后」三轮同点对照——新建按钮带中心 (191,234) 上业务行 `opened window id=` 依次 0→1、1→1（不变）、1→2；广播按钮带中心 (385,616) 位于模态窗矩形 (253,253,628,490) **之外**且 `WindowFromPoint` 复核命中窗即主窗 hwnd，其回显文本依次 `broadcast #1`、仍 `broadcast #1`（`err.txt` 无新增行）、`broadcast #2`。`IsWindowEnabled(主窗)` 由 True 翻 False 再自动回 True（模态窗恒 True），主窗计数像素读数全程 `windows = 2`（即主窗加模态窗）未虚增。步骤 5 外观：同一时刻标题栏色带比对，主窗开模态前均色 (229,239,242)、模态中 (239,239,239)（灰化，主色 (236,246,249)→(243,243,243)），模态窗自身 (229,239,242) 与主窗激活态一致，即模态窗为激活外观、主窗为非激活外观。步骤 6/8：真点模态窗自己的按钮带中心 (328,437) 后该窗消失，`IsWindowEnabled(主窗)` 自动恢复 True 且前窗即主窗，随即同坐标一次真点新建成功新增 1 行 `INF` 且消息为 `[multi_window] opened window id=`，主窗计数像素读数 `windows = 2`（模态窗已注销、辅助窗新增） | | 模态拦截在 OS 层实现（`EnableWindow(owner, FALSE)`，见 `src/aurora/window/win32_host.cpp`）。判据取「真实点击的同点三轮」而非 `IsWindowEnabled` 单点：合成点击经 `PostMessage` 直达窗口过程、绕过 OS 对禁用窗口的输入丢弃（本轮复现：主窗禁用态下经 `/api/input/click` 仍触发回调并多出一扇辅助窗口），故该通道不得用作本步判据。「模态窗激活、主窗非激活」的外观项在 26 轮记为无法判定，原因是当时本机锁屏、前台窗恒为锁屏 CoreWindow；解锁会话下前窗可为应用窗口，本轮按标题栏色带的像素差实测判定。坐标换算与蓝带定位口径同 `19-app.md` 的 TC-APP-005（两例共用同一载体与同一轮取证，脚本 `a005c_run.py`、`a005d_run.py`，均位于 build 工作区的 manual-lib 目录、属一次性取证产物未入库）。另按实测把预期 5/8 的计数口径回写为「模态窗自身计入 `window_count()`」 |
| TC-WINDOW-007 | 2026-09-26 | Qoder Agent | PASS | | 步骤 3：两扇辅助窗口的回显区在同一时刻的像素截图均为 `broadcast #1`（主窗回显同为 `broadcast #1`）。步骤 5：再点击两次后两窗回显区均为 `broadcast #3`，序号与点击次数一致 | | 广播不写日志，`err.txt` 行数不变。无障碍树在第三次广播后仍回读 `broadcast #1`（快照滞后），判定同样以像素截图为准 |
| TC-WINDOW-008 | 2026-09-26 | Qoder Agent | SKIP | | `EnumDisplayDevicesW` 仅枚举到 1 台活动显示器（`\\.\DISPLAY1`，AMD Radeon RX 7800 XT，主屏），§1.3 的「≥2 台显示器」前置不满足。作为旁证仍执行了步骤 2：`err.txt` 新增 1 行 `INF` 且消息为 `[multi_window] single display; nothing to move to`，主窗位置未变 | | 按 §1.7 记 SKIP 而非 FAIL，载体自身的单显示器分支日志与预期一致 |
| TC-WINDOW-009 | 2026-09-26 | Qoder Agent | SKIP | | 同 TC-WINDOW-008：本机仅 1 台显示器，无从取得第二台不同 DPI 缩放的显示器，前置条件无法满足 | | 依赖用例 TC-WINDOW-008 亦为 SKIP |
| TC-WINDOW-010 | 2026-09-26 | Qoder Agent | PASS | | 步骤 3：退出码 0，`EnumWindows` 已枚举不到该进程的任何窗口（含仍打开的 `Auxiliary #1`），进程不残留。步骤 4：`err.txt` 全文 2 行均为 `INF`（`main window shown`、`opened window id=2 total=2`），无 `ERR`/`FTL` | | 辅助窗口未各自关闭即随进程结束，符合 `Application::quit()` 在任何退出策略下都生效的语义（对照 TC-WINDOW-012） |
| TC-WINDOW-011 | 2026-09-26 | Qoder Agent | PASS | | 步骤 3：退出码 0，进程不再存在且无窗口残留。步骤 4：`err.txt` 仅启动的 1 行 `INF`，无 `ERR`/`FTL` | | 本机会话锁屏，标题栏属非客户区、合成点击落不到，故步骤 2 以发送 `WM_SYSCOMMAND`/`SC_CLOSE` 等价代替——这正是点击标题栏关闭按钮时系统投递给窗口的消息。本用例文本于本轮修订（原步骤含「新建一扇辅助窗口」，与 `ExitPolicy::LastWindowClosed` 语义冲突，见 §2.6 分工说明） |
| TC-WINDOW-012 | 2026-09-26 | Qoder Agent | PASS | | 步骤 3：关闭主窗后进程仍存活，存活窗口只剩标题 `Auxiliary #1` 的一扇，`err.txt` 新增 1 行 `INF` 且消息为 `[app] window host closed and reaped: id=1`（id=1 即主窗）。步骤 5：关闭该辅助窗口后退出码 0，无窗口残留。步骤 6：`err.txt` 全文 3 行均为 `INF`，无 `ERR`/`FTL` | | 关闭最后一扇窗口时进程先行退出，故不再有该窗口的回收日志行，属预期时序。本例为新增，用以固定「主窗关闭不连带关闭其他窗口」这一默认策略边界 |
| TC-WINDOW-013 | 2026-10-03 | WorkBuddy | SKIP | | 自动段（步骤 1-4）全部通过：`scale_factor()` = 1.5（本机 150%）；`(b1)` 480x320 逻辑 dp、`(b2)` 帧缓冲 720x480、`(b3)` 480x320x1.5=720x480 三者逐位相符、`(b4)` 未退化为逻辑尺寸；`(c1)` 构造期无误报 count=0；`(e1)` 注入后 handler 被调用 count=1、`(e2)` 上报值 1.0 == 注入 96/96、`(e3)` 与 `scale_factor()` 一致、`(e5)` 同值再注入计数保持 1（去重生效）、`(e6)` 已采纳缩放保持 1.0；`err.txt` 为 0 字节。人工段（步骤 5-6）未执行：探针报 `PENDING MANUAL`、退出码 3 | | 记 `SKIP` 的原因是前置不满足而非判据失败：本机仅一块物理显示器（`\\.\DISPLAY1` 3840x2160 @150%，`DISPLAY2-5` 的 `stateFlags=0` 即未挂载），无第二个不同缩放的输出可拖，与 TC-WINDOW-008/009 同因。步骤 4 顺带核实了探针的通道分离：输出全走 stdout，stderr 恒空。本例为新增载体（探针而非 demo），故本模块 §1.2/§1.3 已同步登记该载体的独立构建口径与后端例外。⚠️ 取证过程中曾出现一次「自动段 (e5) 转红」的假故障，根因是恢复变异源码后未重编、跑的是变异前的旧 `aurora.lib`（产物 mtime 早于源码 mtime），重建后即恢复全绿——与本仓既有教训一致（记忆恢复后必须重跑验证） |
| TC-WINDOW-014 | 2026-10-12 | WorkBuddy | PASS | | 步骤 2：退出码 0。步骤 3：`content_inset: top=36.0 left=0.0 right=0.0 bottom=0.0`；`band=303030 below=FFFFFF (expect 303030 / FFFFFF)`；恰 7 行 `[PASS]`（client-side 的 inset/带像素/内容零入侵三条 + auto 的 inset/零入侵两条 + frameless 的 inset/零入侵两条），0 行 `[FAIL]`，末行 `checks=7 pass=7`。步骤 4：`err.txt` 为空 | | 自动段三策略映射逐条过；步骤 5 人工目视段待真机会话补记（本会话无指针注入通道）。构建口径为 §1.2 的 `build-verify-x11`（`AURORA_BACKEND_X11=ON -DAURORA_ENABLE_DEBUG=ON -DAURORA_BUILD_VERIFY_TOOLS=ON`） |
| TC-WINDOW-015 | 2026-10-12 | WorkBuddy | PASS | | 步骤 2：退出码 0。步骤 3：末行 `checks=47 pass=47`；ClientSide 段客户区 = 窗口矩形（`WM_NCCALCSIZE` 吞框）、`content_inset` `top=36`、带像素 `#303030` 且内容区 `#FFFFFF` 零入侵、逐点热区回归过（八向 / 标题带 / 按钮→HTCLIENT）、悬停关钮 `#E01B24`、同钮释放触发关窗；热更段带 `#202020`、按压 `#991D11` 覆悬停 `#C42B1C`、拖离松手不关窗且无残留高亮；Auto 段带像素 `#FFFFFF`、窗口顶带仍报 `HTCAPTION`（系统 caption 完好）；降级段左/底缘与角点 `HTCLIENT` 化、角点落入标题带报 `HTCAPTION`、带像素与栏高不变；最大化段客户区 = 显示器工作区、左缘 `HTCLIENT`、带空白 `HTCAPTION`、释放最大化钮完成最大化→还原往返。步骤 4：`err.txt` 为 0 字节 | | 自动段五档映射逐条过；DWM 合成开启；降级判据经 `frame.shadow_margin_dp = 0` 显式注入实测；判据经三次变异（热区门收窄到 csd_border、最大化标题带门加 sizable、win32_surface 删除 `paint_decoration` 调用）逐一转红后恢复复绿，非结构性假绿。步骤 5 人工目视段（拖动/双击/Aero Snap/系统菜单）待真机会话补记。构建口径为本机默认 `build/` 追加 `-DAURORA_BUILD_VERIFY_TOOLS=ON` 重 configure（WIN32/DEBUG 两开关已满足） |
| TC-WINDOW-016 | 2026-10-12 | WorkBuddy | PASS | | 步骤 4：`Cycle title-bar theme` 按钮可见位置点击逐档循环，状态行依次为 `host title-bar theme → AdwaitaLight`、`→ WindowsDark`、`→ WindowsLight`，顶部自绘标题带整带配色随主题逐档重绘。步骤 6：状态行 `window frame shadow → off`。步骤 8：状态行 `title-bar icon → set`，标题带左端出现 24×24 双色图标。步骤 9–11：物理 840×640 缩矮后 `Close this preview` 带从像素扫描中消失，物理 840×940 拉长后于原相对位置重现（bitmap 纵带 y=[698,754]），按该可见位置（屏幕物理 (291,878)）真实点击后窗口立即消失，`err.txt` 新增 `INF` 行 `[app] window host closed and reaped: id=4`。步骤 13：Borderless 预览在绘制位置点击 `Info` 后新增 `INF` 行 `csdg: info clicked`；`−` / `□` / `×` 点击后窗口存活、无新增行。步骤 15：`Close this preview` 后窗口消失并新增回收行 `id=5`。步骤 17：Frameless 同口径复验，`csdg: info clicked` 再新增 1 行、`×` 无动作且窗口存活、`Close this preview` 后新增回收行 `id=6`。步骤 18：全文无 `ERR` / `FTL` | | 取证口径：真机点击经 `SetCursorPos` + `mouse_event` 注入屏幕物理坐标（非 `PostMessage` 直投），落点取 DPI 感知 `PrintWindow` 像素扫描出的按钮带中轴（窗口物理 rect (152,152) 840×780 @ DPI 144 即 150% 缩放）；运行二进制为含 修复的构建（可执行文件 mtime 晚于修复源文件、工作树对该源文件无未提交改动）。平台范围观察：控件级 TitleBar 的 `−` / `□` / `×` 为 Win32 无害空动作（`Surface` 四操作默认空实现、仅 Wayland 生效，见 `specification/07-environment-modifier.md`），命中链本身无恙（同条 `Info` 动作在绘制位置逐次触发日志）。观察性现象：每扇预览窗关闭时稳定新增 1 行 `WRN`（`layout parent detached while the child widget is still alive: Column`，应用根子树解挂序提示），不影响关闭与回收，不记缺陷 |
| TC-WINDOW-019 | | | | | | | |
| TC-WINDOW-020 | | | | | | | |
| TC-WINDOW-021 | | | | | | | |
| TC-WINDOW-022 | 2026-10-31 | WorkBuddy | PASS | | 步骤 2：退出码 0，三档装饰（default / borderless / frameless）各 17 条判据全 PASS（共 51 行 `[PASS]`、0 行 `[FAIL]`）——`minimize()` 后 `IsIconic` 为真、应用级快照与回调恰一次报 `Minimized`；`toggle_maximize()` 转 `IsZoomed`、再调矩形逐值回位（±1px）且报 `Normal`；`set_window_mode(Maximized)` 连调两次不翻转（期间上报恒 `Maximized`）；`set_fullscreen(true)` 矩形逐值不动且恰 1 条 `WRN`，`set_fullscreen(false)` 无 `WRN`。步骤 5：能力位 `runtime_window_mode=true` / `runtime_fullscreen=false` 与 `specification/06-app-platform.md` §5 置位矩阵逐位相符；stderr 恒 0 字节（输出全走 stdout） | | Borderless / Frameless 缺口暴露档的窗控接线已由自动段同档判据覆盖（探针按三档装饰逐档建窗重跑）。取证中两处转红后修复复绿：①初版判据把 WARN 计数片段写成 `WARN`，本库日志级别前缀实为 `WRN`（与 `win32_file_dialog_live_probe` 同款）；②能力位判据缺 `aurora/window/platform.h` 包含致编译错。构建口径为独立目录 `build-verify-win32`（§1.2 Win32 CSD 探针段口径，本机 WIN32/DEBUG 两开关已满足）。判据经四处变异逐一转红后恢复复绿（删 `minimize` / `set_window_mode` / `set_fullscreen` 覆写分别打红判据 1/3/4 项、对 X11 误翻 `runtime_window_mode` 打红能力矩阵单测，对照项 `toggle_maximize` 保持绿），非结构性假绿。步骤 3-4 人工目视段（任务栏动画观感、CSD 画廊按钮触达）待真机会话补记 |
| TC-WINDOW-023 | 2026-11-01 | Qoder Agent | SKIP | | 步骤 2 至 6 与 11 全部满足（探针 `summary: 18/18 checks passed`、退出码 0：首次查询前 `bridge absent`、查询后投影 12 元素、五类控件逐类命中且勾选框与滑杆取兄弟标签名、逐元素屏幕矩形非空、按钮中心 `accessibilityHitTest:` 回指 `Confirm order`、`accessibilityPerformPress` 接受后值重投影翻为 `0`、AX 客户端腿记 `SKIP` 并点名未授权、stderr 仅 1 行既有解挂提示）。步骤 8 同口径实测：`--run=etest_a11y_semantics` 的 `semantic_snapshot_matches_widgets/macos` 通过，`platform_bridge_projects_semantics/macos` 按策略 skip 且原因点名 `aurora_verify_macos_ax`。步骤 7 与 9 至 10 未执行 | | 按 §1.7 记 `SKIP` 而非 `PASS`：真人读屏段的前置无法满足——本机 SIP 开启，辅助功能授权只能在系统设置里由人点选授予、无法脚本授予，且实测无音频输出设备（`aurora_verify_coreaudio_audio` 在本机以退出码 2 报 `no CoreAudio output device`），无法确认朗读结果。协议面判据（步骤 2 至 6）已构成该投影的默认证据并随 `e2e-probe.yml` 的 `probe-macos` 作业进 CI，授权后须在本机补做步骤 7 至 10 再改判 |
| TC-WINDOW-024 | 2026-11-02 | Qoder Agent | PASS | | 步骤 2 至 8 与 11 全部满足（探针 `summary: 20/20 checks passed`、退出码 0，且**连跑十轮同为 20/20**）：步骤 3 两条矩形行 `{{800, 765}, {20, 20}}`（勾选框）与 `{{800, 785}, {320, 50}}`（文本框）均非空；步骤 4 `focus primer leaves the checkbox untouched` 通过；步骤 5 由 `checkbox starts unchecked` → `click toggles checkbox on`，投递点为窗口基坐标 `{10, 140}`（协议面屏幕矩形经 `convertRectFromScreen:` 折算中心），`pixels change inside the checkbox box` 同过；步骤 6 `second click toggles checkbox back off`（往返）；步骤 7 `character reaches the text input` 明细 `typed="a"`；步骤 8 未授权三件事齐备——`cg channel self-reports unavailable without the grant`（拒绝码 `GeneralNotSupported`）、`untrusted CGEventPostToPid delivers nothing at all`（裸投递不报错但状态不变）、`SKIP` 行点名未获辅助功能授权，且 `state app_active=0 window_key=0 visible=1` 随行打印；步骤 11 stdout 含全部判定行与 `summary` 末行，stderr 恰 1 行既有解挂提示（`layout parent detached while the child widget is still alive: Column`），无 `ERR` / `FTL`。步骤 10 同构建目录实测：置 `AURORA_E2E_OS_INPUT=1` 后四条结局为前三条按平台缺通道 skip 且原因点名 macOS 对应腿，`cgevent_input_reaches_window` 带原因 skip 且点名默认证据探针，退出码 0、stderr 空。步骤 9 未执行 | | 记 `PASS` 的依据是全部非空预期结果均满足（预期 8 按未授权分支逐条核过）；**已授权的 `CGEvent` 全局注入分支迄今在任何机器上都未执行过**——本机 SIP 开启，辅助功能授权只能在系统设置里由人点选授予、无法脚本授予（`tccutil` 只能重置），故该分支与真实 HID 流（真人的手）仍属未取证面，授权后须补做步骤 9 与步骤 10 的通道断言。取证过程中把一处**判据缺陷**修在了载体里：无 priming 点击时同一份判据十轮里两三次首点丢失（`NSView` 默认 `acceptsFirstMouse:` 为 NO，未激活窗口的首个 `mouseDown:` 被 AppKit 用作「点击获焦」不转发给视图），补铺垫并把它自身列为判据后才稳定；曾据此怀疑「窗口须为 key」是前提，实测该前提不成立（十轮全绿期间 `window_key` 恒为 0），已把两条口径一并回写 `specification/08-tooling.md` §8.2。同进程队列注入这一默认证据已随 `e2e-probe.yml` 的 `probe-macos` 作业进 CI |
| TC-WINDOW-025 | 2026-11-05 | Qoder Agent | PASS | | 步骤 2 至 8 与 10 全部满足（探针 `summary: 82/82 checks passed`、退出码 0，单轮 priming 后**连跑六轮同为 82/82**，格式化后复跑一轮同数）：步骤 3 三条为 `borderless keeps the native resize capability`、`borderless content rect fills the frame` 明细 `300x200 vs 300x200`、`borderless hides the close / miniaturize / zoom button` 三行全过；步骤 4 观测行 `drag geometry: frame=300x200@810,659 screen_corner=(1107,661) local=(298,3) visible=1 key=0 primed=1 mouse_loc=41.8503,1039.54`（`mouse_loc` 是真实指针的停放位，本探针未移动它，证 priming 只投事件不改硬件光标）；步骤 5 两行为 `borderless corner drag really resizes the window` 明细 `300x200 -> 396x296`（双轴各 +96，与 12 段 ×8pt 的位移逐字一致）与 `Surface::size() follows the native resize` 明细同数；步骤 6 `borderless with resizable=false stays non-resizable` 通过；步骤 7 `frameless keeps no resize capability` 与 `frameless corner drag changes nothing`（明细 `300x200 -> 300x200`，其观测行 `key=0 primed=1`）双双通过；步骤 10 stdout 含全部判定行与观测行，stderr 空。步骤 9（真人鼠标）未执行 | | 记 `PASS` 的依据是全部非空预期结果均满足；**真人鼠标流未取证**（自动腿证的是投递事件驱动的改尺），须在可人工操作的时段补做步骤 9。本例的取证经历两次口径纠正，如实留下：其一，首版（2026-11-03）把「改尺成功那一次 `isKeyWindow` 仍为 0」写成观测结论，后续轮次同一条行读到过 `key=1` 且同样改尺，焦点读数与成败无稳定相关，故预期 4 改为「两枚状态位都只作观测」；其二，2026-11-05 在合并上游后的复跑中出现**偶发转红**（同一份二进制三连跑两轮 `300x200 -> 300x200`），首版「连跑五轮同为 82/82」的稳定性记录是在该偶发形态上取到的、不具代表性，已按实测改写；加单轮中性点 priming 后连跑六轮 + 复跑一轮无转红，机制仍标「未取证」（见预期 4）。另记一条同批实测：裸 `NSWindow`（无框架内容视图）在同一队列腿上可被同样拖拽改尺，本例的阳性结果不依赖框架侧任何额外接线，证的是掩码映射本身。同日本批复跑（`AURORA_ENABLE_DEBUG=ON` 口径、同份产物连跑四轮）末行为 `summary: 86/86 checks passed`、各轮同数、退出码 0、stderr 0 字节；总数由 82 增至 86 来自该探针新补进的四条 MediaQuery 腿，逐字实测：`MediaQuery screen_size == display bounds / scale` 明细 `1920x1080 vs 1920x1080`、`MediaQuery screen_size is not the window size` 明细 `1920x1080 vs window 420x300`、`MediaQuery orientation follows the screen` 明细 `Landscape vs Landscape`、`MediaQuery size follows the surface` 明细 `420x300`；装饰档位段八条判据与首轮逐字一致。另以 `AURORA_ENABLE_DEBUG=AUTO` 口径（截图段跳过、少 6 条）实测 `80/80`，`NOTE` 行 `MediaQuery platform/device not wired on macOS: device=0 platform=0 reduced_motion=false` 只作观测、不立判据——`platform` / `device` / `prefer_reduced_motion` 三栏涉跨后端一致性与后端矩阵口径，按 `AGENTS.md` 规则 14 先立变更提案再落码（口径见 `specification/07-environment-modifier.md` §3.1）。补记本轮要把两件事分开：本例的稳定性判据是**同口径各轮同数**，不是某个固定总数，总数会随该探针新增判据而变（首轮 82、本轮 86） |
