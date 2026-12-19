#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

#include "aurora/app/perf_overlay.h"
#include "aurora/core/accessibility.h"
#include "aurora/core/aurora_assert.h"
#include "aurora/core/directionality.h"
#include "aurora/core/log.h"
#include "aurora/core/result.h"
#include "aurora/core/strict_mode.h"
#include "aurora/core/thread.h"
#include "aurora/core/transform.h"
#include "aurora/core/types.h"
#include "aurora/debug/debug_paint.h"
#include "aurora/environment/build_context.h"
#include "aurora/environment/media_query.h"
#include "aurora/i18n/locale.h"
#include "aurora/i18n/message_catalog.h"
#include "aurora/perf/profiler.h"
#include "aurora/render/detail/paint_timing.h"
#include "aurora/render/dirty_region.h"
#include "aurora/render/display_list.h"
#include "aurora/render/painter.h"
#include "aurora/render/rhi/rhi_frame_sink.h"
#include "aurora/state/async.h"
#include "aurora/theming/theme.h"
#include "aurora/widget/widget.h"
#include "aurora/window/surface.h"
#include "aurora/window/window_chrome.h"
#include "aurora/window/window_state.h"

namespace aurora {

// =============================================================================
// 窗口标识与角色（多窗口：specification/06-app-platform.md §2.4）
// -----------------------------------------------------------------------------
// `WindowId` 是进程内唯一的逻辑句柄，`Window` 与 `WindowHost` 一一对应；它不是 OS 句柄
// （OS 句柄经 `Surface::native_handle()` 取 native focus use）。
// =============================================================================

/// @brief 窗口标识：进程内唯一、单调递增的逻辑句柄（非 OS 窗口句柄）。
///
/// 由 `Application` 在登记窗口宿主（`WindowHost`）时分配，`AURORA_INVALID_WINDOW_ID` 为哨兵
/// （表示「无窗口」/「无 owner」）。跨后端稳定：Headless 与真实后端同一套取值。
using WindowId = std::uint32_t;

/// @brief 无效窗口 id：未找到宿主、无 owner 或尚未分配时的取值（0 保留不用）。
inline constexpr WindowId AURORA_INVALID_WINDOW_ID = 0U;

/// @brief 窗口角色：决定窗口的生命周期归属与退出连带行为（多窗口退出策略的输入）。
///
/// - `Main`：应用主窗口，进程默认要求唯一（首个登记的 Main 即主窗口）。
/// - `Auxiliary`：独立辅助窗口，关闭不影响其他窗口。
/// - `Transient`：临时窗口（工具面板/对话框等），通常依附某个 owner（owner 关闭时连带关闭）。
///
/// 具体连带行为由 `Application` 的退出策略消费，本枚举只承载「身份」语义。
enum class WindowRole : std::uint8_t {
    Main,  ///< 主窗口：默认角色，保证既有单窗口用法行为不变
    Auxiliary,  ///< 辅助窗口：与主窗口平级的独立顶层窗口
    Transient,  ///< 临时窗口：依附 owner 显示，随 owner 生命周期收敛
};

/// @brief 应用退出策略：决定「窗口关闭」如何收敛到「帧循环退出」。
///
/// 单窗口用法下三种策略行为一致（关掉唯一的窗口即退出），多窗口下才显现差异。
enum class ExitPolicy : std::uint8_t {
    LastWindowClosed,  ///< 默认：最后一个**有 OS 窗口**的宿主关闭即退出（≡ 历史单窗口行为）
    MainWindowClosed,  ///< 主窗口关闭即连带关闭**全部**窗口并退出（传统单主窗应用）
    ExplicitOnly,  ///< 仅 `Application::quit()` 可退出：窗口全关也不退出（常驻型/托盘型应用）
};

/// @brief 窗口关闭请求的来源：区分「谁发起的关闭」，供 `Application::set_on_close_requested` 判定。
///
/// 判定口径：`WindowHost::request_close(source)` 显式记账；未经记账而关闭旗标为真者一律判为
/// `OperatingSystem`。不能反过来用「后端旗标 ⇒ OS、宿主旗标 ⇒ 程序化」推导——各后端的程序化
/// `Surface::close()` 是否写后端旗标并不一致，只有宿主层的记账位是可信来源。
///
/// 关闭闸门的完整语义见 specification/06-app-platform.md §2.4。
/// @note 枚举值序即 ABI 契约，不得重排。
enum class CloseRequestSource : std::uint8_t {
    OperatingSystem,  ///< OS 关闭钮 / 窗口管理器请求（WM_CLOSE、WM_DELETE_WINDOW、xdg_toplevel.close）
    Programmatic,  ///< 程序化关闭：`Application::close_window()` / `Window::close()` / `WindowHost::request_close()`
    PolicyCascade,  ///< 策略连带：`ExitPolicy::MainWindowClosed` 与 Transient 从属连带
};

// =============================================================================
// 窗口构建：选项 / 类型安全工厂 / Surface 种类（原 window/backend.h，已并入本模块）
// -----------------------------------------------------------------------------
class Window;  // 前向声明：下方 create_window 工厂返回 unique_ptr<Window>，Window 实体定义见下方
// 无头内存/PNG 后端随库恒编入（无开关）；其余内置 Surface 后端各由一对 CMake 开关 +
// feature 宏控制，可在构建时整体剔除：关闭后对应 Surface 子类、工厂重载与重型平台头
// （<windows.h> / GLFW / OpenGL）被预处理器剔除，链接产物不再含该后端。宏由 `aurora`
// 目标以 PUBLIC 编译定义传播。
//   AURORA_BACKEND_WIN32    — Win32/GDI 后端（Windows 默认 ON，否则 OFF）
//   AURORA_BACKEND_GLFW     — GLFW/OpenGL 后端（由 AURORA_BACKEND_GLFW 开关控制）
//   AURORA_BACKEND_X11      — X11/Xlib 后端（Linux 桌面，需 libX11；见 AURORA_BACKEND_X11）
//   AURORA_BACKEND_WAYLAND  — 原生 Wayland 后端（Linux 桌面，需 wayland-client/xkbcommon）
//   AURORA_BACKEND_MACOS    — macOS/Cocoa 后端（Apple 平台，需 Cocoa/AppKit 框架）
//   AURORA_BACKEND_WASM      — WebAssembly/Emscripten 后端（需 Emscripten 工具链）
// 自定义 Surface 注入路径（Application(Scene,unique_ptr<Surface>) / App().surface(...) 等）
// 始终可用，故「只用自定义 Surface」可不编译任何内置后端。
// =============================================================================

/// @brief Surface 种类标签：与具体 `Surface` 子类一一对应，仅作类型标签使用。
/// 用于运行期统一检测（`auto_detect_surface()` 返回类型）与平台能力探测
/// （`Platform::surface` 字段）。**不再用于构造选择**——选择 Surface 请走类型安全的
/// `create_window(const XxxOptions&)` 重载或自定义 `Surface` 注入。
///
/// **枚举值稳定性契约**：所有枚举器无条件出现，且显式赋值、不随 `AURORA_BACKEND_*`
/// 宏开关增减。原因：该枚举可能被序列化（日志/持久化/进程间传递）或用于 ABI 边界，
/// 若按后端宏裁剪枚举器，不同构建配置下同一标签的数值会漂移，破坏兼容性与反序列化。
/// 未编译的后端其标签仍然存在（只是运行期不会被 `auto_detect_surface()` 产出、
/// `create_window` 对应重载不可用），调用方应据此走自定义 `Surface` 注入路径。
enum class SurfaceKind : std::uint8_t {
    Headless = 0,  ///< 内存帧缓冲 + 可选 PNG（零依赖、跨平台，用于无头测试/校验）
    Win32 = 1,  ///< Win32/GDI 原生窗口（仅 Windows，零三方依赖）
    Glfw = 2,  ///< GLFW + OpenGL（需系统 OpenGL + glfw3，见 AURORA_BACKEND_GLFW）
    D3D11 = 3,  ///< D3D11 增量上屏（仅 Windows，需 d3d11/dxgi；见 AURORA_BACKEND_D3D11）
    X11 = 4,  ///< X11/Xlib 原生窗口（Linux 桌面，需 libX11；见 AURORA_BACKEND_X11）
    Wayland = 5,  ///< 原生 Wayland 窗口（Linux 桌面，需 wayland-client/xkbcommon；见 AURORA_BACKEND_WAYLAND）
    MacOS = 6,  ///< macOS/Cocoa 原生窗口（Apple 平台，需 Cocoa/AppKit；见 AURORA_BACKEND_MACOS）
    Wasm = 7,  ///< WebAssembly/Canvas 原生窗口（Emscripten 工具链；见 AURORA_BACKEND_WASM）
    Tui = 8,  ///< 终端语义单元格界面（显式注入；见 AURORA_BACKEND_TUI）
};

/// @brief 渲染后端偏好：统一的硬件加速可选开关。
/// 由 `WindowOptions::renderer` 携带，`create_window(Win32Options)` 工厂据此选择上屏后端：
/// - `Auto`：编译了 `AURORA_BACKEND_D3D11` 且设备创建成功 → D3D11 GPU 上屏；
///   否则回退软件 GDI（回退时 `AURORA_LOG_INFO` 说明原因）。
/// - `Software`：强制软件 GDI 上屏。
/// - `GpuD3D11`：强制 D3D11；未编译/设备创建失败时返回 `Result` 错误（不静默降级，
///   错误归属调用方）。
/// - `GpuWgpu`：强制 wgpu GPU 栅格路径（帧级 DisplayList 在 GPU 端光栅化，非 CPU 像素
///   上传；需 `AURORA_BACKEND_GPU_WGPU` + 宿主后端：Win32 或 X11）。不可用时返回
///   `Result` 错误，不降级（与 `GpuD3D11` 同口径）。
/// 仅影响「像素如何上屏」：绘制仍由软件 `Painter` 完成，widget 层不感知
/// （`GpuWgpu` 例外：整帧 DisplayList 交由 GPU 光栅，Painter 不再接收命令）。
enum class RendererPreference : std::uint8_t {
    Auto,  ///< 自动：优先 GPU 上屏（如可用），否则软件（默认）
    Software,  ///< 强制软件上屏（Win32/GDI）
    GpuD3D11,  ///< 强制 D3D11 GPU 上屏（不可用时报错，不降级）
    GpuWgpu,  ///< 强制 wgpu GPU 栅格上屏（不可用时报错，不降级）
};

/// @brief 跨所有后端共享的窗口选项。
struct WindowOptions {
    Size size{.width = 800.0F, .height = 600.0F};  ///< 逻辑尺寸（设备无关像素）。
    std::string title{"Aurora"};  ///< 窗口标题（经 Surface::set_title 下发后端）。
    int max_frames = -1;  ///< Application::run 上限；-1 表示跑到 `should_close`。
    WindowStyleOptions style{};  ///< 高级样式（置顶/无边框/尺寸限制，见 surface.h）。
    /// @brief 帧调度配置：活跃帧（有脏区/动画）帧率上限；0 = 不限帧率（旧行为）。
    int max_fps = 60;
    /// @brief 省电模式：idle 时阻塞等待事件（默认开）；false = 忙轮询旧行为，
    /// 供持续重绘场景 opt-out（与 `enable_dirty_tracking(false)` 语义配套）。
    bool power_saving = true;
    RendererPreference renderer = RendererPreference::Auto;  ///< 上屏后端偏好。

    /// @brief 窗口可见性策略（默认 `Normal` = 行为不变）。
    ///
    /// 本档只是**初值**：它定的是「窗口第一次上屏时怎样」，运行期的显隐走
    /// `Window::set_visible()` / `Surface::set_visible()`（读回 `is_visible()`），
    /// 二者是同一份 OS 状态的两侧，不存在「建窗档改不了」的限制。
    WindowVisibility visibility = WindowVisibility::Normal;

    /// @brief 窗口角色（多窗口生命周期语义，见 `WindowRole`；默认 `Main` 保证单窗口用法行为不变）。
    WindowRole role = WindowRole::Main;

    /// @brief 依附的父窗口 id（`AURORA_INVALID_WINDOW_ID` = 顶层窗口，无 owner）。
    ///
    /// 语义：`Transient`（及模态窗口）依附于 owner —— **owner 关闭时其从属窗口连带关闭**
    /// （由 `Application` 在帧末回收阶段执行）。
    WindowId owner = AURORA_INVALID_WINDOW_ID;

    /// @brief 是否模态窗口：打开时建立到 `owner` 的 OS 层从属关系并**屏蔽 owner 的输入**，
    /// 关闭后自动恢复。
    ///
    /// 无需额外的焦点陷阱：Aurora 的 `FocusManager` 是**逐窗口**的（焦点本就不跨窗），
    /// 模态只需阻断 owner 的 OS 输入即可。
    bool modal = false;

    /// @brief 几何持久化键（空 = 不持久化）。
    ///
    /// 非空且 `Application::set_window_geometry_store()` 已指定存储时：窗口关闭自动保存几何，
    /// 打开自动恢复（含显示器被拔除 / 几何完全落在屏幕外时的兜底回退）。
    /// 多个窗口共用一个 `Preferences` 时用不同键区分（窗口组即一组键）。
    std::string persist_id;
};

/// @brief Headless 后端专属选项（其余通用字段见 `WindowOptions`）。
struct HeadlessOptions : WindowOptions {
    std::string png_path;  ///< 非空则每帧 `present()` 写出 PNG（覆盖同名）。
};

/// @brief Win32 后端专属选项（当前无专属字段，保留以对齐类型安全工厂）。
/// 仅当 `AURORA_BACKEND_WIN32` 定义（Win32 后端编译进构建）时可用。
#ifdef AURORA_BACKEND_WIN32
struct Win32Options : WindowOptions {};
#endif

/// @brief D3D11 后端专属选项。
/// 仅当 `AURORA_BACKEND_D3D11` 定义（由 CMake `AURORA_BACKEND_D3D11=ON` 开启）时可用。
#ifdef AURORA_BACKEND_D3D11
struct D3D11Options : WindowOptions {
    /// @brief 垂直同步：true = `Present(1,0)` 阻塞到 vblank（后端自带帧节拍）；
    /// false = `Present(0,0)` 不等 vblank，交还 CPU 端帧预算节流。
    bool vsync = true;
};
#endif

#if defined(AURORA_BACKEND_GPU_WGPU) && (defined(AURORA_BACKEND_WIN32) || defined(AURORA_BACKEND_X11) || \
                                         defined(AURORA_BACKEND_WAYLAND) || defined(AURORA_BACKEND_MACOS))
/// @brief wgpu GPU 栅格后端专属选项（宿主：Win32 / X11 / Wayland / macOS）。
/// 仅当 `AURORA_BACKEND_GPU_WGPU` 且任一宿主宏（`AURORA_BACKEND_WIN32`/`AURORA_BACKEND_X11`/
/// `AURORA_BACKEND_WAYLAND`/`AURORA_BACKEND_MACOS`）定义时可用。Linux 上 X11/Wayland 宏可并开：
/// 本选项的专属工厂按 Win32 → X11 → macOS → Wayland 编译期择一（X11 与 Wayland 并开时取 X11，
/// 经 XWayland 亦可跑）；要直达 Wayland 宿主请用 `create_window(WaylandOptions)` +
/// `RendererPreference::GpuWgpu`，或 `create_native_window` 的 `GpuWgpu` 运行期会话选择。
struct WgpuOptions : WindowOptions {
    /// @brief 垂直同步（wgpu FIFO）：true = present 阻塞到 vblank（后端自带帧节拍）；
    /// false = immediate 提交，交还 CPU 端帧预算节流。
    bool vsync = true;
};
#endif

/// @brief Glfw 后端专属选项（其余通用字段见 `WindowOptions`）。
/// 仅当 `AURORA_BACKEND_GLFW` 定义（GLFW 后端编译进构建）时可用。
#ifdef AURORA_BACKEND_GLFW
struct GlfwOptions : WindowOptions {
    int gl_major = 3;  ///< OpenGL 主版本。
    int gl_minor = 3;  ///< OpenGL 次版本。
    bool resizable = true;  ///< 窗口是否可缩放。
    /// @brief GPU 栅格模式：帧级 DisplayList 经 OpenGL 3.3 core 批渲染，消除每帧全屏像素上传
    /// （GLFW 构建即含 GPU 通道；窗口创建或后端初始化失败自动回退软件纹理路径，诊断日志说明原因）。
    bool gpu = false;
};
#endif

/// @brief X11 后端专属选项（当前无专属字段，保留以对齐类型安全工厂）。
/// 仅当 `AURORA_BACKEND_X11` 定义（由 CMake `AURORA_BACKEND_X11=ON` 开启，Linux 桌面）时可用。
#ifdef AURORA_BACKEND_X11
struct X11Options : WindowOptions {};
#endif

/// @brief Wayland 后端专属选项（当前无专属字段，保留以对齐类型安全工厂）。
/// 仅当 `AURORA_BACKEND_WAYLAND` 定义（由 CMake `AURORA_BACKEND_WAYLAND=ON` 开启，Linux 桌面）时可用。
#ifdef AURORA_BACKEND_WAYLAND
struct WaylandOptions : WindowOptions {};
#endif

/// @brief macOS 后端专属选项（当前无专属字段，保留以对齐类型安全工厂）。
/// 仅当 `AURORA_BACKEND_MACOS` 定义（Apple 平台，`-framework Cocoa/AppKit`）时可用。
#ifdef AURORA_BACKEND_MACOS
struct MacOSOptions : WindowOptions {};
#endif

/// @brief WASM 后端专属选项（其余通用字段见 `WindowOptions`）。
/// 仅当 `AURORA_BACKEND_WASM` 定义（Emscripten 工具链）时可用。
#ifdef AURORA_BACKEND_WASM
struct WasmOptions : WindowOptions {
    std::string canvas_id{"aurora-canvas"};  ///< 目标 `<canvas>` 元素 id（默认 "aurora-canvas"）。
};
#endif

/// @brief Headless 专属工厂（接受 `HeadlessOptions`，含 PNG 路径）。
/// @param opts Headless 选项（通用字段 + png_path）。
/// @return 成功返回窗口所有权；后端不可用时返回 Error。
[[nodiscard]] auto create_window(const HeadlessOptions &opts) -> Result<std::unique_ptr<Window>>;

#ifdef AURORA_BACKEND_WIN32
/// @brief Win32 专属工厂（接受 `Win32Options`）。仅 `AURORA_BACKEND_WIN32` 构建可用。
/// @param opts Win32 选项（通用窗口字段）。
/// @return 成功返回窗口所有权；窗口创建失败返回 Error。
[[nodiscard]] auto create_window(const Win32Options &opts) -> Result<std::unique_ptr<Window>>;
#endif

#ifdef AURORA_BACKEND_D3D11
/// @brief D3D11 专属工厂（接受 `D3D11Options`）。仅 `AURORA_BACKEND_D3D11` 构建可用。
/// @param opts D3D11 选项（通用字段 + vsync）。
/// @return 成功返回窗口所有权；设备/交换链创建失败返回 Error（不静默降级）。
[[nodiscard]] auto create_window(const D3D11Options &opts) -> Result<std::unique_ptr<Window>>;
#endif

#if defined(AURORA_BACKEND_GPU_WGPU) && (defined(AURORA_BACKEND_WIN32) || defined(AURORA_BACKEND_X11) || \
                                         defined(AURORA_BACKEND_WAYLAND) || defined(AURORA_BACKEND_MACOS))
/// @brief wgpu GPU 栅格专属工厂（接受 `WgpuOptions`；Win32/X11/Wayland/macOS 宿主编译期择一，
/// 口径见 `WgpuOptions` 注）。仅 `AURORA_BACKEND_GPU_WGPU` + 对应宿主宏开启时可用。
/// @param opts wgpu 选项（通用字段 + vsync）。
/// @return 成功返回窗口所有权；GPU 宿主不可用时返回 Error（不降级）。
[[nodiscard]] auto create_window(const WgpuOptions &opts) -> Result<std::unique_ptr<Window>>;
#endif

#ifdef AURORA_BACKEND_GLFW
/// @brief Glfw 专属工厂（接受 `GlfwOptions`，含 OpenGL 版本/可缩放）。仅 `AURORA_BACKEND_GLFW` 构建可用。
/// @param opts Glfw 选项（通用字段 + OpenGL 版本/可缩放/GPU 栅格开关）。
/// @return 成功返回窗口所有权；GLFW 初始化或窗口创建失败返回 Error。
[[nodiscard]] auto create_window(const GlfwOptions &opts) -> Result<std::unique_ptr<Window>>;
#endif

#ifdef AURORA_BACKEND_X11
/// @brief X11 专属工厂（接受 `X11Options`）。仅 `AURORA_BACKEND_X11` 构建（Linux 桌面）可用。
/// @param opts X11 选项（通用窗口字段）。
/// @return 成功返回窗口所有权；X11 显示连接失败返回 Error。
[[nodiscard]] auto create_window(const X11Options &opts) -> Result<std::unique_ptr<Window>>;
#endif

#ifdef AURORA_BACKEND_WAYLAND
/// @brief Wayland 专属工厂（接受 `WaylandOptions`）。仅 `AURORA_BACKEND_WAYLAND` 构建（Linux 桌面）可用。
/// @param opts Wayland 选项（通用窗口字段）。
/// @return 成功返回窗口所有权；无 WAYLAND_DISPLAY/连接失败返回 Error（不崩溃，见 `WaylandSurface::is_available`）。
[[nodiscard]] auto create_window(const WaylandOptions &opts) -> Result<std::unique_ptr<Window>>;
#endif

#ifdef AURORA_BACKEND_MACOS
/// @brief macOS 专属工厂（接受 `MacOSOptions`）。仅 `AURORA_BACKEND_MACOS` 构建（Apple）可用。
/// @param opts macOS 选项（通用窗口字段）。
/// @return 成功返回窗口所有权；Cocoa 窗口创建失败返回 Error。
[[nodiscard]] auto create_window(const MacOSOptions &opts) -> Result<std::unique_ptr<Window>>;
#endif

#ifdef AURORA_BACKEND_WASM
/// @brief WASM 专属工厂（接受 `WasmOptions`，含 canvas id）。仅 `AURORA_BACKEND_WASM` 构建（Emscripten）可用。
/// @param opts WASM 选项（通用字段 + canvas_id）。
/// @return 成功返回窗口所有权；canvas 绑定失败返回 Error。
[[nodiscard]] auto create_window(const WasmOptions &opts) -> Result<std::unique_ptr<Window>>;
#endif

/// @brief 自定义 Surface 注入（稳定入口，不随 backend 数量增长）：注入已构造的 `unique_ptr<Surface>`。
/// 空 surface 返回 Error（不崩溃）。这是「扩展点收口于 `Surface` 子类 + `create_window` 工厂」的唯一入口，
/// `Application`/`App` 只认 `unique_ptr<Window>` 或 `unique_ptr<Surface>`，不随 backend 增加构造函数。
/// @param surface 已构造的后端（转移所有权；nullptr 返回 Error）。
/// @param opts 通用窗口选项（尺寸/标题/样式等）。
/// @return 成功返回窗口所有权；surface 为空时返回 Error。
[[nodiscard]] auto create_window(std::unique_ptr<Surface> surface, const WindowOptions &opts = {})
    -> Result<std::unique_ptr<Window>>;

/// @brief 跨平台便捷工厂：按 `auto_detect_surface()` 选择当前构建内最佳真实显示后端
/// （Windows → Win32，Linux → X11，macOS → Cocoa，否则 GLFW）；无任何真实显示后端时回退
/// Headless（内存帧缓冲）。供 demo/工具等「开窗即可、不关心平台」的消费者使用；
/// 需要后端专属选项（如 `D3D11Options.vsync`）时仍应走类型安全的 `create_window(XxxOptions)`。
/// @param opts 通用窗口选项。
/// @return 成功返回窗口所有权；所选后端创建失败返回 Error。
[[nodiscard]] auto create_native_window(const WindowOptions &opts = {}) -> Result<std::unique_ptr<Window>>;

/// @brief 在创建任何窗口前启用进程级高 DPI 感知（规范入口）。
/// Windows 经 `SetProcessDpiAwarenessContext` 一次性启用；非 Windows 为空操作。
/// 必须在 `init_console()` 与 `create_window()` 之前调用。
auto enable_dpi_awareness() -> void;

/// @brief 运行期统一检测当前平台可用 Surface 种类（与 CMake 编译期宏一致）。
/// 策略：按编译期后端可用性优先原生 Wayland/X11（Linux 双后端构建时按会话类型选择），
/// 其次 MacOS/Wasm/Win32/Glfw，最后 Headless 兜底（与 window_factory.cpp 同序）。
/// @return 当前构建内最佳可用后端的 `SurfaceKind` 标签。
[[nodiscard]] auto auto_detect_surface() -> SurfaceKind;

namespace detail {

/// @brief 宿主身份自增源：每个 `Window` 构造期取一个唯一值，写入 `BuildContext::host_id`。
///
/// 控件的挂载幂等判据（`Widget::mount`）据此区分「同宿主重复挂载」与「换宿主重挂」。取进程级自增序号
/// 而非 `this` 指针：地址会在窗口销毁后被复用，届时新窗口会被误判成同一宿主。0 保留为「未声明宿主」
/// （无头渲染 / 单元测试的裸 `BuildContext`）。
/// @return 本窗口的宿主身份（恒 ≥ 1，单调递增，进程内不重复）。
inline auto next_host_id() -> std::uint64_t {
    static std::atomic<std::uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

}  // namespace detail

namespace detail {

/// @brief CSD 安全区自动下沉根壳（框架私有，`Window::present_root` 专用）。
///
/// 应用根统一挂到本壳下：壳的修饰链挂 `PaddingEdges(surface.content_inset())`（Wayland CSD
/// 自绘标题栏/边框的预留区），测量期由修饰把约束按内缩量收紧、绘制/命中期由修饰把内容盒
/// 平移 (left, top)——几何全部复用 `Modifier` 既有机制，命中链 `HitNode.origin` 与绘制
/// 原点天然同源。inset 为零（Win32/X11 原生非客户区）时修饰链为空，行为与历史上逐位一致。
/// @note Thread: main-thread only
class ContentInsetRoot final : public SingleChild {
  public:
    ContentInsetRoot() = default;

    /// @brief 运行时替换壳下应用根（转调 protected `SingleChild::set_child`，内部已标脏）。
    /// @param child 新的应用根（移入壳）。
    auto adopt(Node child) -> void { set_child(std::move(child)); }

    /// @brief 类型名（诊断/命中链用；框架私有壳不进 CodeSpec 序列化）。
    /// @return 恒为 "ContentInsetRoot"。
    [[nodiscard]] auto type_name() const -> const char * override { return "ContentInsetRoot"; }

  protected:
    /// @brief 内容区布局：c 已被 PaddingEdges 收紧，直接测子并把子 bounds 写回内容区原点。
    /// @param c 修饰收紧后的内容区约束。
    /// @param ctx 构建上下文。
    /// @return 子节点测得尺寸（基类测量链加回内缩后即壳自身尺寸 = 窗口尺寸）。
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        // 此处收到的 c 已被 PaddingEdges 修饰收紧为内容区约束（见 Widget::layout 的修饰测量链）；
        // 子 bounds 存「相对壳内容区」的局部坐标（原点 0），下沉平移由修饰链在绘制/命中期统一施加。
        if (!child_) {
            return c.max;  // 壳先于应用根存在（present_root 每帧先接线再渲染），理论上不可达
        }
        const Size child_size = child_.widget().layout(c, ctx);
        child_.set_bounds(Rect{.origin = Point{}, .size = child_size});
        return child_size;
    }
};

}  // namespace detail

/// @brief 窗口：组合一个 `Surface` 后端（Headless/Glfw/Win32），提供 pumps 事件、
/// present 根 widget、尺寸/标题管理与帧循环（ARCHITECTURE.md §8.4 后端家族）。
///
/// 设计要点（AI-first / 概念可枚举）：
/// - 后端不可知：构造时注入 `Surface`（由 `create_window` 工厂决定具体实现），
/// `Window` 不关心绘制/事件如何落地（headless 内存 PNG / Glfw OpenGL / Win32 GDI）。
/// - 单一职责：`Window` 只负责「事件上抛 + 像素 present」；根 widget 的布局/绘制
/// 由 `present_root` 调用方（如 `Application::run`）驱动，不在此处耦合渲染循环。
/// - 无头友好：`HeadlessSurface` 下 `run()` 退化为单次 present，便于测试/截屏。
/// @note Thread: main-thread only
/// @note Side-effects: none
/// 成员按生命周期/语义分组排布（Surface 注入 → 帧统计/HUD painter → 脏区标志），重排虽可消除
/// 填充字节，但会改动构造/析构顺序且收益仅 32 字节填充，不作优化目标（见 ARCHITECTURE.md §8.4）。
/// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
class Window {
  public:
    /// @brief 组合注入的 Surface 后端构造窗口（所有权转移给本窗口）。
    /// @param surface 已构造的后端 Surface（移动入 `surface_`）。
    explicit Window(std::unique_ptr<Surface> surface) : surface_(std::move(surface)) {}

    /// @brief 组合的后端 Surface（可变引用）。
    /// @return `*surface_`。
    [[nodiscard]] auto surface() -> Surface & { return *surface_; }
    /// @brief 组合的后端 Surface（只读引用）。
    /// @return `*surface_` 的 const 引用。
    [[nodiscard]] auto surface() const -> const Surface & { return *surface_; }

    /// @brief 设置 RTL 标志（#5：应用侧按自身方向决策推送；默认转发到 Surface）。
    /// @param rtl true 右到左排版，false 左到右。
    auto set_accessibility_rtl(bool rtl) const -> void {
        if (surface_) {
            surface_->set_accessibility_rtl(rtl);
        }
    }

    /// @brief 窗口逻辑尺寸（透传 `Surface::size`）。
    /// @return 当前后端表面尺寸。
    [[nodiscard]] auto size() const -> Size { return surface_->size(); }
    /// @brief 当前窗口标题缓存。
    /// @return 标题字符串引用（与最近一次 set_title 一致）。
    [[nodiscard]] auto title() const -> const std::string & { return title_; }
    /// @brief 设置窗口标题（缓存并下发后端；Win32 经 SetWindowText 生效）。
    /// @param t 新标题（移动入缓存）。
    auto set_title(std::string t) -> void {
        title_ = std::move(t);
        if (surface_) {
            surface_->set_title(title_);  // 下发到后端；Headless/GLFW 为空实现，Win32 经 SetWindowText 生效
        }
    }
    /// @brief 运行期更新 CSD 自绘标题栏样式（透传后端；不支持的后端为空实现）。
    /// @param style 新标题栏样式。
    auto set_title_bar_style(const TitleBarStyle &style) const -> void {
        if (surface_) {
            surface_->set_title_bar_style(style);
        }
    }
    /// @brief 运行期更新 CSD 自绘窗框样式（透传后端；不支持的后端为空实现）。
    ///
    /// 投影厚度会影响窗口安全区（`content_inset`），故后端可能据此重排一帧布局。
    /// @param style 新窗框样式。
    auto set_window_frame_style(const WindowFrameStyle &style) const -> void {
        if (surface_) {
            surface_->set_window_frame_style(style);
        }
    }
    /// @brief 运行期更新 CSD 标题栏图标（shared_ptr 共享像素避免深拷贝；透传后端）。
    /// @param icon 图标图像（共享所有权；nullptr 清除）。
    auto set_title_bar_icon(const std::shared_ptr<Image> &icon) const -> void {
        if (surface_) {
            surface_->set_title_bar_icon(icon);
        }
    }

    /// @brief 平台是否已请求关闭窗口（透传 `Surface::should_close`）。
    /// @return 收到关闭请求时 true。
    [[nodiscard]] auto should_close() const -> bool { return surface_->should_close(); }

    /// @brief 装饰预留给应用内容的安全区内边距（逻辑 dp），等价于 `surface().content_inset()`。
    /// @note 该占用区已由框架在 `present_root` 自动下沉（应用内容整体避开 CSD 标题栏/边框），
    /// 应用一般**无需**读取本值；仅「自绘进安全区」（如接管标题栏）等特殊场景才需要，
    /// 此时建议用空 `MediaQueryProvider` 覆盖根注入的内容区口径（`MediaQuery::padding` 已归零）。
    /// @return 各边内缩距离（透传 `Surface::content_inset`）。
    [[nodiscard]] auto content_inset() const -> EdgeInsets { return surface_->content_inset(); }

    /// @brief 命中/派发根：框架私有 `detail::ContentInsetRoot` 壳节点（应用根恒挂其下）。
    /// @note 位置类事件坐标口径 = **整幅表面逻辑坐标**（与 `content_inset()` 同域）；对壳做
    /// 命中测试时，下沉平移由壳的 PaddingEdges 修饰给出——与绘制期同一条修饰链、零漂移
    /// 。`hit_root_ready()` 为 false（首个 `present_root` 之前壳未收养应用根）时
    /// 调用方应回落场景根。inset 恒零后端行为与直接命中应用根逐位一致。
    /// @return 壳节点引用（生命周期与本窗口一致）。
    [[nodiscard]] auto hit_root() -> Node & { return inset_root_; }

    /// @brief 命中根（壳）是否已接线应用根：首个 `present_root` 之前为 false。
    /// @return 壳已收养应用根时为 true。
    [[nodiscard]] auto hit_root_ready() const -> bool { return inset_root_ready_; }
    /// @brief 程序化关闭窗口（等效于用户点 ×）。
    auto close() const -> void {
        if (surface_) {
            surface_->close();
        }
    }
    /// @brief 程序化最小化。
    auto minimize() const -> void {
        if (surface_) {
            surface_->minimize();
        }
    }
    /// @brief 程序化切换最大化。
    auto toggle_maximize() const -> void {
        if (surface_) {
            surface_->toggle_maximize();
        }
    }
    /// @brief 程序化设置全屏。
    /// @param on true 进入全屏，false 退出全屏。
    auto set_fullscreen(bool on) const -> void {
        if (surface_) {
            surface_->set_fullscreen(on);
        }
    }
    /// @brief 运行期显隐：让窗口进入 / 退出用户视野（透传 `Surface::set_visible`）。
    ///
    /// 与 `minimize()` 的分工见 `Surface::set_visible`：隐藏不留任务栏痕迹。
    /// `WindowOptions::visibility` 是本开关的**初值**，运行期改它走这里。
    /// 后端是否接线该机制可先查询：`platform().capabilities().runtime_visibility`。
    /// @param on true 显示（接线后端不抢焦点）、false 隐藏。
    auto set_visible(bool on) const -> void {
        if (surface_) {
            surface_->set_visible(on);
        }
    }
    /// @brief 当前是否在用户视野内（透传 `Surface::is_visible`；无 Surface 时按可见处理）。
    /// @return 在屏上为 true。
    [[nodiscard]] auto is_visible() const -> bool { return !surface_ || surface_->is_visible(); }
    /// @brief 运行期置顶开关（透传 `Surface::set_always_on_top`）。
    /// `WindowStyleOptions::always_on_top` 是本开关的**初值**；切换不产生移动、尺寸变化或激活。
    /// @param on true 置顶、false 取消置顶。
    auto set_always_on_top(bool on) const -> void {
        if (surface_) {
            surface_->set_always_on_top(on);
        }
    }
    /// @brief 当前是否置顶（透传 `Surface::is_always_on_top`；无 Surface 时为 false）。
    /// @return 置顶为 true。
    [[nodiscard]] auto is_always_on_top() const -> bool { return surface_ && surface_->is_always_on_top(); }
    /// @brief 控件发起窗口拖拽移动（如自绘标题栏空白区按下）。
    auto begin_window_move() const -> void {
        if (surface_) {
            surface_->begin_window_move();
        }
    }
    /// @brief 控件发起窗口边缘缩放。
    /// @param edge 被拖拽的窗口边/角。
    auto begin_window_resize(WindowResizeEdge edge) const -> void {
        if (surface_) {
            surface_->begin_window_resize(edge);
        }
    }

    /// @brief 设置当前窗口可见性状态快照（由 `Application` 在状态变化时调用）。
    /// 该快照每帧经 `present_root` 注入根 `BuildContext`，子树可 `ctx.env->get<WindowState>()` 读取。
    /// @param s 新的可见性状态快照。
    auto set_window_state(WindowState s) -> void { window_state_ = s; }
    /// @brief 当前窗口可见性状态快照。
    /// @return 最近一次 set_window_state 的取值。
    [[nodiscard]] auto window_state() const -> WindowState { return window_state_; }
    /// @brief 当前窗口几何态快照（供几何持久化读取）。
    /// @return 最近一次 set_window_mode 的取值。
    [[nodiscard]] auto window_mode() const -> WindowMode { return window_mode_; }
    /// @brief 设置当前窗口几何态快照（由 `Application` 在状态变化时调用）。
    /// @param m 新的几何态快照。
    /// @note 本方法是**快照写入口**（上报链的 sink），不是下发动作入口：应用侧主动设目标档
    /// 应走 `surface().set_window_mode(m)`（可变引用已在）。若把它「顺手」改成向 Surface
    /// 转发，会构成「宿主上报 → 写快照 → 下发 → 再上报」回环——上报链的写入点必须与
    /// 动作入口分开，勿按直觉合并。
    auto set_window_mode(WindowMode m) -> void { window_mode_ = m; }

    /// @brief 显式设定本窗根主题（应用换肤/固定主题，最高优先）。
    ///
    /// 未调用时窗口按三级优先链 `os_color_scheme`（由 `Application` 经 `set_os_color_scheme` 推入）
    /// → 明色 解析默认主题；本 setter 一旦设定即覆盖该默认，`prepare_context` 每帧注入之。
    /// 换档自带两件事，缺一即「逻辑对了、屏幕没变」：① 生效那一帧做一次整子树缓存失效——主题在
    /// 布局期与 Display List 里都被后代消费，脏标记只向上溯达，后代不失效就停在旧档解算结果；
    /// ② 整窗标脏（`force_full_redraw`）——换肤改变的是每一像素的配色，增量脏区无从推断。
    /// （与 `set_locale` 同口径，低频调用时代价可接受。）
    /// @param t 生效主题（其 `scheme` 即最终档）。
    auto set_theme(Theme t) -> void {
        theme_ = std::move(t);
        theme_pending_ = true;
        force_full_redraw();
    }
    /// @brief 当前显式设定的根主题（未设定为空）。
    /// @return 最近一次 `set_theme` 的值；从未显式设定时为 `std::nullopt`。
    [[nodiscard]] auto theme() const -> const std::optional<Theme> & { return theme_; }

    /// @brief 只定**风格轴**，明暗继续跟随 OS（两轴正交模型在应用侧的表达）。
    ///
    /// `set_theme` 只能整份覆盖，表达不了「就要 Windows 那套观感，深浅随系统」这种诉求；本 setter
    /// 只钉风格档，明暗仍走 `set_os_color_scheme` 推入的 OS 档。两者同时给出时 `set_theme` 优先
    /// （它携带完整的两轴取值，见 `resolved_root_theme()` 的短路）。
    ///
    /// 未调用时风格档由 `Theme::default_style()` 探测（每进程读一次，换桌面外壳需重启应用；
    /// 与明暗轴「运行期跟随 OS」的差异口径见 specification/07-environment-modifier.md §5.2）。
    /// 与 `set_theme` / `set_locale` 同构：本 setter 只存值，`prepare_context` 于**下一帧**起生效，
    /// 生效那一帧连带整子树缓存失效 + 整窗标脏（同值重推两者都不做，避免无谓重排重绘）。
    /// @param s 生效风格档（`Material` 可用来锁回与本窗探测结果无关的基线观感）。
    auto set_theme_style(ThemeStyle s) -> void {
        if (style_.has_value() && *style_ == s) {
            return;  // 同值重推：解算结果不变，不值得清一次子树缓存、更不值得整帧重绘
        }
        style_ = s;
        theme_pending_ = true;
        force_full_redraw();
    }
    /// @brief 当前显式设定的风格档（未设定为空）。
    /// @return 最近一次 `set_theme_style` 的值；为空表示风格轴交由 `Theme::default_style()` 探测。
    [[nodiscard]] auto theme_style() const -> const std::optional<ThemeStyle> & { return style_; }
    /// @brief 推入 OS 明暗偏好快照（由 `Application` 在窗口创建、以及收到系统外观变更
    ///        通知——如 Win32 `WM_SETTINGCHANGE`——时调用；`Window` 自身不直读系统以免
    ///        公共头反向依赖平台层）。仅当应用未 `set_theme` 时参与默认主题解析。
    ///        换档连带整子树缓存失效 + 整窗标脏（与 `set_theme` 同口径），故宿主侧不必再
    ///        额外 `force_full_redraw`；同档重推（宿主 attach 时常见）两者都不做。
    /// @param s OS 档位（`Unspecified` 表示未表态，按明色回落）。
    auto set_os_color_scheme(ColorScheme s) -> void {
        if (os_scheme_ == s) {
            return;  // 同档重推（宿主 attach 时常见）：解算结果不变，不置挂起位、不整帧重绘
        }
        os_scheme_ = s;
        theme_pending_ = true;
        force_full_redraw();
    }

    /// @brief 显式设定本窗的窗口级 locale（帧级根注入）。
    ///
    /// 与 `set_theme` 同构：本 setter 只存值，`prepare_context` 于**下一帧**起每帧注入该值，
    /// 故一帧之内所有词条按同一 locale 解析（设定当帧的离屏快照仍是旧档）。子树自建
    /// `LocaleProvider` 仍按「最近祖先优先」覆盖此窗口级默认；从未设定时不注入，控件
    /// 回落缺省档（`Locale{}`）的口径不变。
    /// 换档自带一次整子树缓存失效：文本在布局期按环境解析，后代不失效即停在旧档（低频调用，代价可接受）。
    /// 同时驱动根级书写方向：`Locale::text_direction()` 推导出的方向自下一帧起注入 `Directionality`，
    /// 故 RTL 语言（ar/he/fa/ur…）开箱即 RTL；宿主显式 `set_directionality` 仍优先（口径见
    /// `specification/07-environment-modifier.md` §6）。
    /// @param loc 生效 locale（language / script / region 共同参与词条选择与数字日期格式化）。
    auto set_locale(Locale loc) -> void {
        locale_ = std::move(loc);
        locale_pending_ = true;
    }
    /// @brief 当前显式设定的窗口级 locale（未设定为空）。
    /// @return 最近一次 `set_locale` 的值；从未显式设定时为 `std::nullopt`。
    [[nodiscard]] auto locale() const -> const std::optional<Locale> & { return locale_; }

    /// @brief 显式设定本窗的词表作用域（帧级根注入，与 `set_locale` 同构）。
    ///
    /// 子树内所有经 `catalog_of(ctx)` 解析文本的控件改用本目录；未设定的子树仍回落
    /// `default_catalog()`。`nullptr` 是有效入参：注入空指针后 `catalog_of` 回落缺省目录，
    /// 据此可撤销此前设定的作用域（环境没有撤销接口，靠每帧覆盖实现）。
    ///
    /// 换表自带一次整子树缓存失效：文本在布局期按环境解析，后代不失效即停在旧词表
    /// （低频调用，代价可接受）。
    ///
    /// @param catalog 生效的消息目录；须在窗口生命周期内保持有效（本窗只存指针，不做所有权转移）。
    auto set_catalog(MessageCatalog *catalog) -> void {
        if (catalog_.has_value() && *catalog_ == catalog) {
            return;  // 同档重推：解算结果不变，不置挂起位
        }
        catalog_ = catalog;
        catalog_pending_ = true;
    }
    /// @brief 当前显式设定的窗口级词表（未设定为空）。
    /// @return 最近一次 `set_catalog` 的指针；从未显式设定时为 `nullptr`。
    [[nodiscard]] auto catalog() const -> MessageCatalog * { return catalog_.value_or(nullptr); }

    /// @brief pump 平台事件（→ 经 Surface::set_event_handler 上抛给 Application
    /// 集中派发，specification/06-app-platform.md §3.1）。
    auto pump_events() const -> void { surface_->poll_platform_events(); }

    /// @brief 渲染单帧到后端缓冲（不 swap；present() 才提交）。
    /// ⚠️ 使用 `present_root` 驱动帧循环时**不得**再手调本函数：present_root 内部按需 begin，
    /// 部分脏区帧会刻意跳过 begin 以保留上帧像素；外层多调会把缓冲刷成底色，
    /// 导致脏区外全白。本函数仅供自行拼装 begin→paint→present 的低阶调用方使用。
    /// @return 后端 begin_frame 的分配结果。
    [[nodiscard]] auto begin_frame() const -> Result<bool> {
        return surface_->begin_frame(static_cast<int>(size().width), static_cast<int>(size().height));
    }

    /// @brief 提交当前帧（swap / 保存 PNG）。
    /// @return 后端 present 结果。
    [[nodiscard]] auto present() const -> Result<bool> { return surface_->present(); }

    /// @brief 渲染并 present 整个 widget 树（供 `Application::run` 每帧调用）。
    /// 等价于 begin_frame → paint(root) → present；headless 下即输出 PNG。
    /// 每帧以 `MediaQuery::from_surface(*surface)`
    /// 注入根 `BuildContext`（存入地址恒定的 `root_env_`，避免子树 Provider 持悬空父指针），
    /// 整棵树含根 widget 自身无需手动包 `MediaQueryProvider` 即可读取设备上下文；
    /// 手动 `MediaQueryProvider` 仍按「最近祖先优先」覆盖此默认值。
    ///
    /// **CSD 安全区自动下沉**：应用根统一挂到框架私有壳 `detail::ContentInsetRoot` 下，
    /// `Surface::content_inset()`（Wayland CSD 自绘标题栏/边框预留）经壳的 PaddingEdges
    /// 修饰在布局期收紧约束、绘制/命中期平移内容盒——应用树无感知，无需手动消费安全区。
    /// 根注入的 `MediaQuery` 相应调整为内容区口径：`padding` 归零、`size` 扣除内缩
    /// （原始占用区仍可经 `Window::content_inset()` 读取）。inset 为零的后端（Win32/X11
    /// 原生非客户区）壳的修饰链为空，与历史行为逐位一致；inset 变化（如进出全屏）整帧重排重绘。
    ///
    /// 脏区域优化（specification/06-app-platform.md §3.2，默认开启）：脏追踪开启时按「绘制脏 / 布局脏 / 尺寸变化 /
    /// 根控件变化」 四要素决策本帧——无任一脏、尺寸未变且根未变 → 整帧跳过（idle 零开销，上帧画面仍有效）；
    /// 仅绘制脏（如文本选区高亮、主题切换）→ 跳过整树 layout，复用已缓存 Node 几何直接 paint；
    /// 布局脏或尺寸变化 → layout + paint。脏来源：任一控件 `mark_needs_layout` → 布局脏 + 绘制脏；
    /// `mark_needs_paint`（含 `State` 变更）→ 仅绘制脏。二者经 `Widget::request_frame` 沿布局父链
    /// 上溯到根，由本窗口安装在根上的唯一汇聚点接收（见 `install_dirty_sink`）。
    ///
    /// **跳过的唯一例外是 HUD 叠加层到期**（`hud_refresh_pending()`）：整树无脏时若叠加层到期，
    /// 软件路径下走「HUD-only 帧」——不重排不重绘树，只把新 HUD 合成到保留的主缓冲再全量上屏，
    /// 且该帧仍记 idle（不污染 FPS 统计）；GPU 路径因软件缓冲只有底色而退回完整重渲染。
    /// 没有这条例外，帧循环会在脏决策处直接 return，叠加层永远得不到重绘。
    /// @param root 要渲染的 widget 树根。
    /// @return 整帧渲染并上屏成功 true；begin/present 失败时 false 及错误信息。
    [[nodiscard]] auto present_root(Node &root) -> Result<bool> {
        // ---- CSD 安全区自动下沉（specification/07-environment-modifier.md §3.1）----
        // 应用根统一挂到框架私有壳 `detail::ContentInsetRoot` 下：`Surface::content_inset()`
        // （Wayland CSD 自绘装饰预留）经壳的 PaddingEdges 修饰自动下沉应用内容，应用无需
        // （也不应再）手动消费 `MediaQuery::padding`——根注入的 padding 已归零，见 prepare_context。
        // inset 为零时修饰链为空，与历史行为逐位一致；inset 变化（如进出全屏归零）整帧重排重绘。
        const EdgeInsets inset = surface_->content_inset();
        // 内部重入识别：同步重渲染回调（WM_PAINT 等）把 `cached_root_`（即壳）喂回本入口，
        // 此时应用根未变，绝不可把壳 adopt 进壳自己（自引用环 ⇒ 段错误）。
        const bool reentered_with_shell = root.operator->() == inset_root_.operator->();
        bool app_root_changed = false;
        if (!inset_root_ready_ || (!reentered_with_shell && root.operator->() != app_root_.operator->())) {
            app_root_ = root;
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): inset_root_ 构造即 ContentInsetRoot
            static_cast<detail::ContentInsetRoot &>(inset_root_.widget()).adopt(root);
            inset_root_ready_ = true;
            app_root_changed = true;
        }
        if (applied_inset_.left != inset.left || applied_inset_.top != inset.top ||
            applied_inset_.right != inset.right || applied_inset_.bottom != inset.bottom) {
            applied_inset_ = inset;
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): inset_root_ 构造即 ContentInsetRoot
            static_cast<detail::ContentInsetRoot &>(inset_root_.widget())
                .set_modifier((inset.left == 0.0F && inset.top == 0.0F && inset.right == 0.0F && inset.bottom == 0.0F)
                                  ? Modifier{}
                                  : Modifier{}.padding(inset));
            force_full_redraw();  // 内缩量变化 ⇒ 子树约束与绘制位置同时变化：整帧重排重绘
        }
        Node &presented = inset_root_;  // 后续帧管线统一以壳为根

        cached_root_ = presented;  // 缓存当前根，供 resize/WM_PAINT 同步重渲染回调使用
        wire_present_request_once();
        if (presenting_) {
            return true;  // 防重入兜底（理论上不可达，回调已拦截）
        }
        presenting_ = true;
        struct PresentGuard {
            bool *flag = nullptr;
            explicit PresentGuard(bool &f) : flag(&f) {}
            ~PresentGuard() {
                if (flag != nullptr) {
                    *flag = false;
                }
            }
            PresentGuard(const PresentGuard &) = delete;
            auto operator=(const PresentGuard &) -> PresentGuard & = delete;
            PresentGuard(PresentGuard &&) = delete;
            auto operator=(PresentGuard &&) -> PresentGuard & = delete;
        } guard{presenting_};
        // 渲染插桩帧作用域：开帧清零 RenderCounters 并重置 Profiler 当帧 zone；
        // 离开 present_root 时闭帧。数据在闭帧后仍可读，供基准采集器快照。
        // AURORA_ENABLE_PROFILING 关闭时本行完全消失（零开销）。
        AURORA_PROFILE_FRAME();
        idle_frame_ = false;  // 进入 present_root 即视为非 idle；idle 跳过分支会重新置 true
        // 无障碍开关换档同步：必须排在脏区计划**之前**——计划一旦判定「无脏无布局变化」就整帧跳过，
        // 在那之后标脏的换档信号会随本帧一起丢掉，「开关置位 → 生效值变」退化成「等到下次交互」。
        sync_accessibility_fold();

        FramePlan plan;
        if (dirty_tracking_) {
            if (auto skip = evaluate_dirty_plan(presented, app_root_changed, plan)) {
                return *skip;
            }
        }

        Painter &p = surface_->painter();
        // GPU 帧路径：Surface 提供 RhiFrameSink 时整帧录制为 DisplayList，随后批量回放栅格。
        // 软件路径逐行不动；两路径不做逐命令混合（同帧软硬混渲引入合成次序歧义）。
        rhi::RhiFrameSink *gpu_sink = gpu_fallback_ ? nullptr : surface_->gpu_backend();
        DisplayList frame_dl;
        if (gpu_sink != nullptr) {
            // GPU 恒全量重绘：partial clip 依赖「上帧软件像素保留」，GPU 每帧整帧重建，禁用之。
            plan.clip_logical = Rect{};
            p.record(frame_dl);
        }
        auto bf = begin_frame_for_plan(plan);
        if (!bf) {
            if (gpu_sink != nullptr) {
                p.stop();
            }
            return bf;
        }

        BuildContext const ctx = prepare_context(presented, app_root_changed);
        const double layout_ms = run_layout(presented, plan, ctx);
        const double paint_ms = run_paint(p, presented, ctx, plan);
        // 无障碍根注入：布局与绘制都完成后语义树几何才有效，故放在 paint 之后。
        // 走宿主级通道而非 `accessibility_provider()`：桥惰性构造，首个平台查询到达
        // 时它才存在，此时若无注入记录就无根可投影。无桥后端为 no-op。
        surface_->set_accessibility_root(&presented.widget());
        const bool hud_refreshed = compose_hud_maybe(p, ctx);
        if (gpu_sink != nullptr) {
            p.stop();  // HUD 合成命令亦入帧级 DL，录制到此收口
            return present_gpu_frame(*gpu_sink, frame_dl, plan, hud_refreshed, layout_ms, paint_ms);
        }
        return finish_present(plan, hud_refreshed, layout_ms, paint_ms);
    }

    // ---- 脏区域追踪（默认开启）----

    /// @brief 启用/关闭脏区域追踪（默认开启：idle 跳帧 + layout/paint 分离；
    /// 关闭时每帧全量重绘，与历史行为一致，供需要持续重绘的场景 opt-out）。
    /// @param on true 启用脏追踪，false 关闭（每帧全量重绘）。
    auto enable_dirty_tracking(bool on) -> void {
        dirty_tracking_ = on;
        first_frame_ = true;  // 重新启用后首帧强制全绘
        layout_dirty_ = true;  // 重新启用后首帧强制重排
        dirty_.clear();
    }
    /// @brief 脏区域追踪开关当前值。
    /// @return 启用中为 true。
    [[nodiscard]] auto dirty_tracking_enabled() const -> bool { return dirty_tracking_; }

    /// @brief 本次 present_root 是否为 idle 跳过帧（无脏区、未渲染）。
    /// @return 最近一次帧循环被整帧跳过时 true。
    [[nodiscard]] auto is_idle_frame() const -> bool { return idle_frame_; }

    /// @brief 手动标记脏矩形（窗口逻辑坐标）。
    /// @param r 脏矩形（逻辑 dp，经追踪器并入既有脏集合）。
    auto mark_dirty(const Rect &r) -> void { dirty_.mark(r); }

    /// @brief 强制下一帧全量重排重绘（测试 seam / 外部环境变化、动画/视频持续重绘时调用）。
    auto force_full_redraw() -> void {
        layout_dirty_ = true;
        dirty_.mark_all();  // 全窗标脏：下一帧无视增量矩形，整个视口从零基底重合成。
    }

    /// @brief 设置 HUD 叠加层（分层 HUDA）。
    ///
    /// 叠加层（典型为 `PerfOverlay`）独立于 widget 树渲染到离屏缓冲，仅按 `AURORA_HUD_REFRESH_MS`
    /// 重绘自身，不再触发整树重绘；每帧在 tree paint 之后、present 之前合成到主缓冲。app 树仅在
    /// 其自身脏时重绘，叠加层的刷新开销被隔离在离屏缓冲内（~1–2ms）。传入 `nullptr` 关闭叠加层。
    ///
    /// **空闲期语义**：叠加层可见时帧循环不会深睡——到期即唤醒一帧只刷 HUD（见 `present_root`
    /// 的 HUD-only 例外与 `hud_refresh_due_ms()`），故读数不会停在上一次活跃时的值上；
    /// 卸下叠加层后本窗口恢复正常的事件驱动深睡。
    ///
    /// 与「把 PerfOverlay 作为根控件包裹内容」的旧用法互斥：二者取其一。启用叠加层后，
    /// 根 widget 树即 `Scene` 的真实内容，`PerfOverlay` 等不应再出现在树内。
    ///
    /// @note Thread: main-thread only
    /// @param overlay 叠加层 widget（典型 `PerfOverlay`）；nullptr 卸下叠加层。
    auto set_overlay(std::shared_ptr<Widget> overlay) -> void {
        overlay_ = std::move(overlay);
        hud_rendered_ = false;  // 强制下一帧重绘 HUD 缓冲（含开关/首次设置）
    }
    /// @brief 当前 HUD 叠加层。
    /// @return 叠加层 shared_ptr 引用（空 = 无叠加层）。
    [[nodiscard]] auto overlay() const -> const std::shared_ptr<Widget> & { return overlay_; }

    /// @brief HUD 叠加层刷新周期（毫秒）：叠加层内容（FPS 等实时读数）按该周期重绘离屏缓冲。
    ///
    /// 该周期同时决定**空闲期的唤醒节奏**：整树无脏时帧循环只为此周期醒来一次，
    /// 见 `hud_refresh_due_ms()`。
    static constexpr double AURORA_HUD_REFRESH_MS = 500.0;

    /// @brief 叠加层是否已到期需重绘（无叠加层恒 false）。
    /// @return 到期需要离屏重绘时 true。
    [[nodiscard]] auto hud_refresh_pending() const -> bool {
        return overlay_ && (!hud_rendered_ || elapsed_since_hud_refresh_ms() >= AURORA_HUD_REFRESH_MS);
    }

    /// @brief 距下一次 HUD 刷新到期的毫秒数：`0` = 已到期；`<0` = 无叠加层（本帧无须为它唤醒）。
    ///
    /// 供帧调度并入「非渲染唤醒」截止时间。**不并入的后果**：整树无脏时帧循环会睡到下一个
    /// 定时器到期（无定时器即无限等待），叠加层再也得不到重绘，HUD 永久停在最后一帧的读数上。
    /// @return `0` 已到期；`-1` 无叠加层；其余为距到期毫秒数。
    [[nodiscard]] auto hud_refresh_due_ms() const -> double {
        if (!overlay_) {
            return -1.0;
        }
        if (!hud_rendered_) {
            return 0.0;  // 尚未渲染过（首帧 / 刚 set_overlay）→ 立即到期
        }
        const double since_ms = elapsed_since_hud_refresh_ms();
        return since_ms >= AURORA_HUD_REFRESH_MS ? 0.0 : AURORA_HUD_REFRESH_MS - since_ms;
    }

    /// @brief 脏区域追踪器（供性能覆盖层/测试观测）。
    /// @return 追踪器可变引用（观测/手动标脏入口）。
    [[nodiscard]] auto dirty_tracker() -> DirtyRegionTracker & { return dirty_; }

    /// @brief 下一帧是否有待处理的脏（绘制脏/布局脏/待重排边界/首帧未绘），供帧调度决策取值
    /// 脏追踪关闭时视为永远有脏（每帧全绘，仅受帧预算节流）
    /// @return 存在待处理脏（或关闭脏追踪）时 true。
    [[nodiscard]] auto has_pending_dirty() const -> bool {
        if (!dirty_tracking_) {
            return true;
        }
        return first_frame_ || layout_dirty_ || !dirty_.is_empty() || has_live_dirty_boundary();
    }

    /// @brief 是否存在尚未重排的边界（`dirty_boundaries_` 里至少一枚控件仍存活）。
    ///
    /// 单独于 `dirty_` 记账：边界重排请求走 `register_dirty_boundary`，其脏矩形另经 `dirty_.mark`
    /// 进入绘制脏。两者可分离——零尺寸 / 已被裁到盒外的控件 `dirty_bounds()` 为空，`mark` 直接忽略，
    /// 于是「有布局脏、无绘制脏」成为合法状态，帧调度与跳帧判据都必须认这一格（否则这次重排会被
    /// 当成空闲帧丢弃，列表等内容要等到下一次无关的交互才刷新）。
    /// @return 至少一枚登记的边界控件仍存活时为 true（全数已析构时 false，避免弱指针残留把帧循环钉忙）。
    [[nodiscard]] auto has_live_dirty_boundary() const -> bool {
        return std::ranges::any_of(dirty_boundaries_, [](const std::weak_ptr<Widget> &wp) { return !wp.expired(); });
    }

    /// @brief 绑定本窗口的帧统计实例（多窗口：每窗口独立统计，`FrameStats::instance()`
    /// 在多窗口下会混入其他窗口数据）。
    ///
    /// 默认绑定进程级单例 `FrameStats::instance()`——未显式绑定时行为与历史完全一致，
    /// 故既有的 `PerfOverlay` / 基准工具 / 性能集成测试零改动仍可工作。
    /// @note Thread: main-thread only
    /// @param s 本窗口专属的帧统计实例（非持有，生命周期须覆盖本窗口）。
    auto set_frame_stats(FrameStats &s) -> void { stats_ = &s; }

    /// @brief 本窗口当前绑定的帧统计实例（默认 `FrameStats::instance()`）。
    /// @return 已绑定的统计实例引用。
    [[nodiscard]] auto frame_stats() const -> FrameStats & { return *stats_; }

  private:
    /// @brief 在**根控件**安装子树脏汇聚点（全树仅此一处回调）。
    ///
    /// 取代旧的 `wire_dirty`（每帧递归接线整棵树的 `on_dirty`）。接线式方案有两个结构缺陷：
    ///  ① 接线是树结构的**快照**：`AppShell` 等在 `on_layout` 中动态新建的子控件（骨架→真实
    ///     内容切换后的 banner / 卡片等自驱动动画）不在快照内，其 `mark_needs_paint` 无人接收
    ///     → 动画冻结在首帧、内容永不出现（白屏类 bug）；为此不得不「每帧 layout 后重接」。
    ///  ② 每帧重接又让链式包装（`prev` 嵌套）随帧数**无界增长**（60Fps 下每控件每秒 +60 层）。
    /// 改为 `Widget::request_frame` 沿布局父链上溯到根、在此单点汇聚：无快照、无重接，
    /// 动态新建的子树天然被覆盖。
    auto install_dirty_sink(Widget &root_widget) -> void {
        root_widget.on_subtree_dirty = [this](Widget &w, bool layout) -> void {
            if (layout) {
                // boundary 自身 layout 脏：登记到脏集合，由 present_root 局部重排，
                // 不置根脏（避免整树重排）。以 weak_ptr 持有，跨帧销毁安全。
                // weak_from_this 为空表示该控件不由 shared_ptr 持有（无法登记），回落整树重排。
                const std::shared_ptr<Widget> sp = w.is_relayout_boundary() ? w.weak_from_this().lock() : nullptr;
                if (sp) {
                    register_dirty_boundary(sp);
                } else {
                    layout_dirty_ = true;  // 非 boundary（或无法登记）：下一帧整树重排
                }
            }
            // 标记控件本次标脏应覆盖的绝对（窗口逻辑 dp）几何，使脏区裁剪命中精确区域；
            // 空盒（未绘制过/尺寸为 0）被 mark 忽略。布局脏仍走 mark_all → 整帧重绘。
            // 用 dirty_bounds() 而非 paint_bounds()：统一焦点环画在自身盒外（见 Widget::paint_content），
            // 只按自身盒标脏会让环带落在裁剪之外——获焦那帧环画不上屏，失焦那帧上一帧的环残留成
            // 「盒外一圈环色」。
            dirty_.mark(w.dirty_bounds());
        };
    }

    std::unique_ptr<Surface> surface_;  ///< 组合的后端（不可知）
    std::string title_{"Aurora"};
    /// @brief 本窗口的宿主身份（见 `detail::next_host_id`），每帧随 `prepare_context` 写入
    ///        `BuildContext::host_id`；控件的挂载幂等判据据此区分同宿主重复挂载与换宿主重挂。
    ///        唯一性由 `next_host_id` 的进程级自增保证，成员本身不必是 `const`（const 成员会触发
    ///        `cppcoreguidelines-avoid-const-or-ref-data-members`，且与 `Window` 的可移动语义无益）。
    std::uint64_t host_id_ = detail::next_host_id();
    Environment
        root_env_;  ///< 每帧原地更新注入值（对象本身不重建）的根 MediaQuery 注入环境（地址恒定）；present_root 注入。
    WindowState window_state_ = WindowState::Visible;  ///< 当前窗口可见性快照（由 Application 设置）。
    WindowMode window_mode_ = WindowMode::Normal;  ///< 当前窗口几何态快照（由 Application 设置）。
    std::optional<Theme> theme_;  ///< 应用显式设定的根主题；空表示交由默认解析链。
    std::optional<ThemeStyle> style_;  ///< 应用显式设定的风格档；空表示按 `Theme::default_style()` 探测。
    std::optional<Locale> locale_;  ///< 应用显式设定的窗口级 locale；空表示不注入（控件回落缺省档）。
    /// @brief 换档挂起标志：`set_locale` 置位，`prepare_context` 注入该档的那一帧消费并清零
    ///        （消费时顺带做一次整子树缓存失效，见 `Widget::invalidate_subtree_caches`）。
    bool locale_pending_ = false;
    /// @brief 应用显式设定的窗口级词表；空表示不注入（控件回落进程级 `default_catalog()`）。
    std::optional<MessageCatalog *> catalog_;
    /// @brief 词表换档挂起标志：`set_catalog` 置位，注入那一帧消费并清零（同 `locale_pending_` 口径）。
    bool catalog_pending_ = false;
    /// @brief 上一帧注入的书写方向（nullopt = 未注入）。用于检出方向换档：
    ///        与 locale / theme 不同，方向没有 setter 置挂起位（它由 locale 或进程级方向派生），
    ///        故判据取「与上一帧注入值不同」——同在 `prepare_context` 里做整子树缓存失效。
    std::optional<TextDirection> injected_direction_;
    ColorScheme os_scheme_ = ColorScheme::Unspecified;  ///< OS 明暗偏好快照（由 Application 推入）。
    /// @brief 主题换档挂起标志：`set_theme` / `set_theme_style` / `set_os_color_scheme` 在**解算输入
    ///        实际变化**时置位，`prepare_context` 注入新档的那一帧消费并清零（同 `locale_pending_` 口径）。
    ///
    /// 主题与 locale 同属「后代不自身变脏、却按环境取值」的输入：控件在布局期与 Display List 里
    /// 消费 `inherit_theme(ctx)`，只靠脏标记不会向下传播，后代即停在旧观感（真机复现：切换风格档后
    /// 常驻树里的按钮/滑杆仍按旧 primary 绘制）。本标志负责**向下失效**那一半；像素那一半由 setter
    /// 同批的 `force_full_redraw` 负责（两者缺一：只失效则增量脏区不重绘，只标脏则重排仍读旧缓存）。
    ///
    /// 三枚无障碍开关是同一组解算输入（进 `RootThemeCache` 的键），但翻位发生在进程级单例里、
    /// 本窗没有 setter 可挂标志，因此置位点换成本帧入口的差量比对（见 `sync_accessibility_fold()`），
    /// 像素与缓存两半的分工不变。
    bool theme_pending_ = false;
    /// @brief 根主题解算缓存的键值对：风格档 + 明暗档 + 三枚参与物化的无障碍输入 + 该组合的解算结果。
    ///
    /// 键取**解算后的档位**而非 setter 的可选值：`style_` 为空时结果取决于进程级探测档，
    /// 后者每进程只读一次（见 `Theme::default_style()`），因此键一旦成立即稳定。
    struct RootThemeCache {
        ThemeStyle style = ThemeStyle::Material;  ///< 解算用的风格档（探测档已并入）。
        ColorScheme scheme = ColorScheme::Light;  ///< 解算用的明暗档（`Unspecified` ≡ 明色）。
        bool high_contrast = false;  ///< 解算用的高对比开关位（无障碍开关进键，见 `resolved_root_theme()`）。
        float font_scale = 1.0F;  ///< 解算用的字号倍率（取 `resolved_font_scale()` 的归一化值，非裸字段）。
        bool reduce_motion = false;  ///< 解算用的减动效位（置位时 `MotionScale` 整族取零档）。
        Theme value;  ///< 该档位组合的解算结果。
    };
    mutable std::optional<RootThemeCache> root_theme_cache_;  ///< 见 `resolved_root_theme()` 的缓存注记。
    /// @brief 上一次本窗物化时读到的无障碍输入快照：换档检测的比较基准，见 `sync_accessibility_fold()`。
    ///
    /// 差异判定走 `resolved_font_scale()` 而非裸字段，故宿主反复写入同一非法值（0 / NaN）
    /// 归一化后恒等于 1.0，不会被误判为换档。
    AccessibilitySettings last_accessibility_fold_{};
    DirtyRegionTracker dirty_;  ///< 绘制脏追踪器（specification/06-app-platform.md §3.2）。
    bool dirty_tracking_ = true;  ///< 脏追踪开关（默认开启：idle 跳帧 + layout/paint 分离）。
    bool layout_dirty_ = true;  ///< 布局脏：尺寸/结构/约束变化或 mark_needs_layout 触发，下一帧需重排。
    std::vector<std::weak_ptr<Widget>> dirty_boundaries_;  ///< 脏 relayout boundary 集合（局部重排用，避免整树重排）。
    // 以 weak_ptr 持有：boundary widget 可能在两次帧之间被销毁
    // （如滚动列表回收 lazy row），裸指针会悬垂导致 use-after-free。

    /// @brief 已安装脏汇聚点的根控件（见 install_dirty_sink）。以 weak_ptr 持有并按被控对象
    /// 指针比对：根控件被销毁后新根即使复用同一地址也会因 lock() 失败而正确重装。
    std::weak_ptr<Widget> sink_root_;

    /// @brief 去重登记脏 relayout boundary（子树脏汇聚回调中调用）。
    /// 以 weak_ptr 持有，避免 boundary 在帧间被销毁后留下悬垂指针；解引用时 lock() 失败即跳过
    /// （已销毁的 boundary 子树已不存在，无需重排，跳过即为正确行为）。
    auto register_dirty_boundary(std::weak_ptr<Widget> b) -> void {
        const auto sp = b.lock();
        if (!sp) {
            return;  // 已销毁，无需登记
        }
        const Widget *const raw = sp.get();
        for (const auto &e : dirty_boundaries_) {
            if (e.lock().get() == raw) {
                return;  // 去重（按被控对象指针）
            }
        }
        dirty_boundaries_.push_back(std::move(b));
    }
    bool first_frame_ = true;  ///< 首帧强制全绘。
    Size last_size_{.width = 0.0F, .height = 0.0F};  ///< 上帧窗口尺寸（resize 检测）。
    bool root_mounted_ = false;  ///< 当前根是否已挂载（接线响应式订阅）。
    Node cached_root_;  ///< 最近一次 present_root 的根，供 resize 同步重渲染。
    // ---- CSD 安全区自动下沉（specification/07-environment-modifier.md §3.1）----
    /// @brief 框架私有下沉壳：应用根恒挂其下，content_inset 经其 PaddingEdges 修饰下沉（见 present_root）。
    Node inset_root_{std::make_shared<detail::ContentInsetRoot>()};
    bool inset_root_ready_ = false;  ///< 壳是否已接线应用根（首个 present_root 前为 false）。
    Node app_root_;  ///< 最近一次 present 的应用根（换根检测；壳本身恒定不参与比较）。
    EdgeInsets applied_inset_{};  ///< 已应用到壳修饰链的安全区（避免每帧重写修饰链）。
    bool present_wired_ = false;  ///< present-request 回调是否已接线到 Surface。
    bool presenting_ = false;  ///< present_root 重入护栏（同步重渲染回调用）。
    bool system_redraw_ = false;  ///< 本次 present_root 由系统重绘请求驱动（WM_PAINT 等）：跳帧时仍须重新上屏。
    bool gpu_fallback_ = false;  ///< GPU 后端首帧失败后的永久软件路径标记（本 Window 生命周期内不再尝试 GPU）。
    bool idle_frame_ = false;  ///< 最近一次 present_root 是否为 idle 跳过（无脏区、未渲染）。
    FrameStats *stats_ = &FrameStats::instance();  ///< 帧统计实例（默认进程级单例；多窗口各窗绑定自己的实例）。

    // ---- 分层 HUD 叠加层 ----
    std::shared_ptr<Widget> overlay_;  ///< 叠加层 widget（典型 PerfOverlay）；空 = 无叠加层。
    std::unique_ptr<Painter> hud_painter_;  ///< 叠加层离屏缓冲（逻辑窗口尺寸 × 窗口 scale）。
    float hud_scale_ = 0.0F;  ///< 离屏缓冲的 scale（与窗口不一致时重建）。
    bool hud_rendered_ = false;  ///< 离屏缓冲是否已渲染过（首帧/开关变更须重建）。
    std::chrono::steady_clock::time_point
        hud_last_refresh_;  ///< 上次 HUD 离屏重绘时刻（按 AURORA_HUD_REFRESH_MS 节流）。

    /// @brief 距上次 HUD 离屏重绘的毫秒数（`hud_rendered_` 为 false 时该值无意义，勿单独使用）。
    [[nodiscard]] auto elapsed_since_hud_refresh_ms() const -> double {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - hud_last_refresh_).count();
    }

    /// @brief 重绘 HUD 离屏缓冲（仅按 AURORA_HUD_REFRESH_MS 调用，隔离叠加层刷新开销于树重绘之外）。
    /// 缓冲尺寸 = 逻辑窗口尺寸（scale 同窗口）；每帧 composite 前若已到期才调用。
    auto render_hud(const BuildContext &ctx) -> void {
        const Size sz = size();
        const float s = surface_->scale_factor();
        const int w = static_cast<int>(std::lround(sz.width));
        const int h = static_cast<int>(std::lround(sz.height));
        if (!hud_painter_) {
            hud_painter_ = std::make_unique<Painter>();
        }
        if (hud_painter_->width() != w || hud_painter_->height() != h || hud_scale_ != s) {
            hud_painter_->set_scale(s);
            hud_painter_->begin(w, h);  // 逻辑 dp → 内部按 scale 放大为物理缓冲
            hud_scale_ = s;
        } else {
            hud_painter_->clear_rect(
                Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = sz});  // 清回透明零基底，避免与上帧叠加
        }
        // 叠加层控件在 on_paint 内以逻辑坐标绘制；bounding 用整窗逻辑尺寸（与 composite 1:1 对齐）。
        overlay_->paint(*hud_painter_, Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = sz}, ctx);
        hud_last_refresh_ = std::chrono::steady_clock::now();
        hud_rendered_ = true;
    }

    // ---- present_root 拆分出的私有辅助 ----

    /// @brief 帧渲染计划：由脏追踪阶段产出，供后续 begin/layout/paint/present 使用。
    struct FramePlan {
        bool do_layout = true;  ///< 本帧是否需要 layout。
        bool whole_tree_relayout = true;  ///< 是否整树重排（否则仅 dirty boundary 局部）。
        std::vector<Rect> dirty_dev;  ///< 设备坐标脏矩形。
        Rect clip_logical{};  ///< 逻辑坐标裁剪区。
    };

    /// @brief 把「立即重绘请求」接线到 Surface（首次 present_root 时执行一次）。
    auto wire_present_request_once() -> void {
        if (present_wired_) {
            return;
        }
        // 性能：把「立即重绘请求」接为对缓存根再渲染一帧——后端在几何变化
        // （Win32 WM_SIZE 最大化/缩放）或系统要求重绘（WM_PAINT）时调用，使帧缓冲在
        // DWM 合成前已为新尺寸内容，从根源消除最大化白闪/黑屏。
        // 尺寸未变且无脏时本调用被脏追踪跳过（上帧缓冲仍有效，由后端兜底 blit）。
        surface_->set_present_request([this]() -> void {
            if (presenting_ || !cached_root_) {
                return;  // 防重入：渲染期间抓到的系统消息不得递归重渲染
            }
            // 系统要求的重绘（WM_PAINT/WM_SIZE）：窗口表面可能已失效（最小化还原、
            // 遮挡揭开），即便脏追踪判定整帧跳过，也必须重新上屏兜底（见下方跳帧分支）。
            system_redraw_ = true;
            (void)present_root(cached_root_);
            system_redraw_ = false;
        });
        present_wired_ = true;
    }

    /// @brief 脏追踪决策：计算 FramePlan；若本帧可跳过则返回跳过结果。
    /// @param root 当前帧根节点（idle HUD-only 路径构建上下文用）。
    /// @param root_changed 根指针是否较上帧变化（导航切换需整体重绘）。
    /// @param plan 出参：本帧渲染计划（不跳过时填充）。
    /// @return 可跳帧时返回该帧结果（含 HUD-only/系统兜底上屏）；否则 nullopt 继续完整渲染。
    [[nodiscard]] auto evaluate_dirty_plan(Node &root, bool root_changed, FramePlan &plan)
        -> std::optional<Result<bool>> {
        const bool size_changed = size().width != last_size_.width || size().height != last_size_.height;
        if (root_changed) {
            // 根节点变化（如导航切换页面）：必须整体重绘，避免停留旧页面。
            dirty_.mark_all();
            layout_dirty_ = true;
        }
        // 无绘制脏、无布局脏、无待重排边界、尺寸未变、根未变 → 整帧跳过（上帧画面仍有效）
        // 待重排边界必须计入：边界请求的布局脏其脏矩形可能为空（零尺寸 / 被裁到视口外），
        // `dirty_.mark` 忽略空盒后只剩 `dirty_boundaries_` 一处记账，漏判即把这次重排静默丢弃。
        if (!first_frame_ && dirty_.is_empty() && !layout_dirty_ && !size_changed && !has_live_dirty_boundary()) {
            // 软件路径下帧缓冲保留上一帧像素（本帧不重跑 `begin_frame`），故「只刷 HUD」可行：
            // 把到期的叠加层重新合成到既有画面再全量上屏即可，不重排、不重绘整树。
            // GPU 路径的软件缓冲只有底色（控件像素在 GPU 侧），裸 present 会计上屏一屏空白，
            // 故该路径只能标全脏、退回下方完整渲染决策（含帧级 DL 录制与回放）。
            const bool software_buffer_valid = surface_->gpu_backend() == nullptr || gpu_fallback_;
            const bool hud_due = hud_refresh_pending();
            if (software_buffer_valid && hud_due) {
                // 注意仍算 idle 帧：本帧没有渲染树，不能计入 FPS / 帧时间（否则 HUD 会用自己的
                // 刷新去抬高它自己显示的帧率）。`decide_wait` 侧另由 `hud_refresh_due_ms()` 保证
                // 这个「空闲」不会退化成无限深睡。
                idle_frame_ = true;
                return present_hud_only(root);
            }
            // 既无系统重绘请求、叠加层也没到期 → 真的无事可做，整帧跳过。
            if (!system_redraw_ && !hud_due) {
                idle_frame_ = true;  // 标记 idle 帧：无脏区、未做任何渲染
                return Result<bool>{true};
            }
            // 走到这里：系统要求重绘，或叠加层到期但软件缓冲不可复用。二者都需重新上屏。
            if (!software_buffer_valid) {
                // GPU 帧路径下 `present()` 上屏的是软件缓冲——而 GPU 模式 Painter 帧缓冲只铺
                // 底色、从无控件像素，直接 present 等于闪一屏空白。故标全脏落回下方正常渲染
                // 决策（本帧不再 idle），走完整的「重录帧 DL → replay → sink.end_frame」；
                // is_full 已保证无裁剪、全量上屏。
                dirty_.mark_all();
            } else {
                surface_->set_present_dirty({});  // 空向量 = 全量 blit（不残留旧增量脏区）
                return present();
            }
        }
        // 布局决策：首帧、布局脏或尺寸变化时必须重排；否则复用上帧 Node 几何仅重绘。
        plan.do_layout = first_frame_ || layout_dirty_ || size_changed || !dirty_boundaries_.empty();
        // 捕获整树重排决策快照：layout_dirty_ / first_frame_ 在下方即刻清 0，布局块须用本快照
        // 判定「整树重排」还是「仅脏 boundary 子树局部重排」；否则首帧/根脏帧会误走局部分支
        // （layout_dirty_ 已被清 0）→ 整树不重排（Root.on_layout 调用次数归零，边界尺寸未初始化）。
        plan.whole_tree_relayout = layout_dirty_ || first_frame_ || size_changed;
        // 捕获脏矩形（逻辑→设备坐标）供增量上屏；布局/尺寸变化整帧重绘则全量上传。
        if (!plan.do_layout) {
            const float s = surface_->scale_factor();
            for (const Rect &r : dirty_.rects()) {
                plan.dirty_dev.push_back(Rect{.origin = Point{.x = r.origin.x * s, .y = r.origin.y * s},
                                              .size = Size{.width = r.size.width * s, .height = r.size.height * s}});
            }
            // 脏区裁剪绘制：把脏矩形并界作为裁剪矩形（逻辑 dp，与 Painter push_clip 同坐标系）。
            // 逐像素裁剪保证脏区重绘与整帧绘制逐位一致——即便脏区边界外控件有文本/AA 溢出，
            // 其溢出像素也会被裁剪到与整帧等价的结果，不引入绘制残留。
            if (!dirty_.is_full() && !dirty_.is_empty()) {
                plan.clip_logical = dirty_.merged_bounds();
            }
        }
        // 脏区规模计数：必须在下方 dirty_.clear() 之前快照。
        // dirty_area_ratio 取「合并包围盒 / 视口」——它才是实际被裁剪重绘的面积，
        // 逐矩形面积和会因重叠而失真（且可能 > 1）。
        AURORA_PROFILE_SET(dirty_rect_count, static_cast<std::uint32_t>(dirty_.rects().size()));
        AURORA_PROFILE_SET(dirty_area_ratio, [this]() -> double {
            const Size vp = size();
            if (vp.width <= 0.0F || vp.height <= 0.0F || dirty_.is_empty()) {
                return 0.0;
            }
            if (dirty_.is_full()) {
                return 1.0;
            }
            const Rect mb = dirty_.merged_bounds();
            return static_cast<double>(mb.size.width) * static_cast<double>(mb.size.height) /
                   (static_cast<double>(vp.width) * static_cast<double>(vp.height));
        }());
        // 渲染前清脏：渲染期间产生的新脏标记（如动画驱动的 State 变更）保留到下一帧。
        dirty_.clear();
        layout_dirty_ = false;
        first_frame_ = false;
        last_size_ = size();
        return std::nullopt;
    }

    /// @brief 按帧计划启动新帧：仅非裁剪帧才调用 begin_frame（裁剪帧保留上帧像素）。
    /// @param plan 帧计划（clip_logical 非空 = 裁剪帧）。
    /// @return 全量帧返回后端 begin_frame 结果；裁剪帧直接成功（不清缓冲）。
    [[nodiscard]] auto begin_frame_for_plan(const FramePlan &plan) const -> Result<bool> {
        const bool partial_clip = plan.clip_logical.size.width > 0.0F && plan.clip_logical.size.height > 0.0F;
        // 全量重绘标记：无裁剪帧 = 整个视口从零基底重新合成。
        AURORA_PROFILE_SET(full_redraw, !partial_clip);
        if (!partial_clip) {
            return begin_frame();
        }
        return Result<bool>{true};
    }

    /// @brief 帧入口同步无障碍输入：与本窗上次物化读到的快照比对三枚会改变主题取值的开关位，
    ///        换档则按「主题换档」的同构口径标脏并挂起向下失效。
    ///
    /// 判据为何是差量比对而非挂起标志：这三枚位住在进程级单例（宿主 / OS 桥翻位，
    /// `set_accessibility_settings`），本窗没有 setter 可挂标志；代价是每帧三次内存读，而漏判的代价
    /// 是「开关置位不生效」——后者是可达性缺陷，不是观感问题。像素一半由 `force_full_redraw` 负责，
    /// 缓存一半复用 `theme_pending_`（那三枚位是解算输入，翻位与 `set_theme_style` 换档等价）。
    ///
    /// 显式 `set_theme` 时开关不参与物化（那套值是作者写死的，口径见 `resolved_root_theme()` 的返回值
    /// 说明），翻位因此不构成重绘理由；基准值仍照常跟进，免得撤销显式主题后拿旧快照白判一次换档。
    /// `screen_reader_active` 不参与比对，与它不入缓存键同口径。
    auto sync_accessibility_fold() -> void {
        const AccessibilitySettings fold = current_accessibility_settings();
        const bool differs = fold.high_contrast != last_accessibility_fold_.high_contrast ||
                             fold.resolved_font_scale() != last_accessibility_fold_.resolved_font_scale() ||
                             fold.reduce_motion != last_accessibility_fold_.reduce_motion;
        last_accessibility_fold_ = fold;
        if (!differs || theme_.has_value()) {
            return;
        }
        theme_pending_ = true;
        force_full_redraw();
    }

    /// @brief 解析本窗当前应注入根 BuildContext 的主题（三级优先链，两轴解算）。
    /// @return 显式 `theme_`（若有，原样，其 `scheme` 即最终档，风格与明暗一并由它携带；无障碍开关
    ///         **不折**进用户配色——那套值是应用作者写死的，需要高对比请自行转调
    ///         `Theme::with_accessibility`）；
    ///         否则 `Theme::from_style(风格档, 明暗档, 无障碍开关)`——风格轴取 `style_`，未钉时取
    ///         `Theme::default_style()` 的探测档；明暗轴取 `os_scheme_`，其中 `Unspecified` ≡ 明色
    ///         （与 CSD 桥、`inherit_theme` 兜底同口径），故注入主题的 `scheme` 恒为 `Light` / `Dark`
    ///         具体档、不为 `Unspecified`。
    /// @note 零回归：Material 档下 `from_style(Material, Light)` ≡ `Theme::light()`、
    ///       `from_style(Material, Dark)` ≡ `Theme::dark()`（除扩展注册表外的九个值面逐字段全等，
    ///       断言在 `utest_theme_presets`），故「探测不到原生风格」的环境（无头构建、WASM）
    ///       解算结果与改动前逐值相同。
    /// @note 解算结果按**输入档位对**缓存，帧路径因此不调 `Theme::from_style`：本函数每帧经
    ///       `prepare_context` 调用，而 `Theme` 是 936 字节的聚合（含 `TypeScale` 的 15 枚字体族
    ///       名串），逐帧重建会把堆分配留在稳态帧里。缓存不靠 setter 失效——键就是
    ///       `(风格档, 明暗档, 三枚会改变快照的无障碍输入)`，任一 setter 换档或宿主翻开关后下一帧
    ///       自然重建，无遗漏路径可言；显式 `theme_` 走短路分支，不读写该缓存。
    ///       开关位取自进程级 `current_accessibility_settings()`（纯内存读，不碰注册表 / 配置文件，
    ///       与动画侧 `reduce_motion` 的现行读法同源），因此「开关置位 → 生效值变」在根主题上成立。
    ///       `screen_reader_active` **不入键**：读屏在线不改任何主题取值，把它算进键会让每次桥激活
    ///       都白白重建一份 936 字节快照。
    [[nodiscard]] auto resolved_root_theme() const -> const Theme & {
        if (theme_.has_value()) {
            return *theme_;
        }
        const ThemeStyle style = style_.value_or(Theme::default_style());
        const ColorScheme scheme = (os_scheme_ == ColorScheme::Dark) ? ColorScheme::Dark : ColorScheme::Light;
        const AccessibilitySettings accessibility = current_accessibility_settings();
        if (!root_theme_cache_ || root_theme_cache_->style != style || root_theme_cache_->scheme != scheme ||
            root_theme_cache_->high_contrast != accessibility.high_contrast ||
            root_theme_cache_->font_scale != accessibility.resolved_font_scale() ||
            root_theme_cache_->reduce_motion != accessibility.reduce_motion) {
            root_theme_cache_ = RootThemeCache{
                .style = style,
                .scheme = scheme,
                .high_contrast = accessibility.high_contrast,
                .font_scale = accessibility.resolved_font_scale(),
                .reduce_motion = accessibility.reduce_motion,
                .value = Theme::from_style(style, scheme, accessibility),
            };
        }
        return root_theme_cache_->value;
    }

    /// @brief 构建根 BuildContext 并挂载/安装脏汇聚点（如需要）。
    /// @param root 当前根节点（挂载与脏汇聚安装对象）。
    /// @param root_changed 根是否变化（变化则重新 mount 接线订阅）。
    /// @return 根 BuildContext（env 指向地址恒定的 `root_env_`）。
    [[nodiscard]] auto prepare_context(Node &root, bool root_changed) -> BuildContext {
        MediaQuery mq = MediaQuery::from_surface(*surface_);
        {
            // 安全区已由框架自动下沉消费（present_root 的 detail::ContentInsetRoot 壳）：
            // 根注入的 padding 归零、size 折算为内容区——应用无需也不应再手动消费
            // MediaQuery::padding（再消费即双重内缩）。原始占用区仍可经 Window::content_inset()
            // 或自建 MediaQueryProvider 获取。
            const EdgeInsets inset = surface_->content_inset();
            if (inset.left != 0.0F || inset.top != 0.0F || inset.right != 0.0F || inset.bottom != 0.0F) {
                mq.padding = EdgeInsets{};
                mq.size = Size{.width = std::max(0.0F, mq.size.width - inset.horizontal()),
                               .height = std::max(0.0F, mq.size.height - inset.vertical())};
            }
        }
        root_env_.set<MediaQuery>(mq);
        // 注入窗口级生命周期快照：子树可 ctx.env->get<WindowState>() / ctx.env->get<WindowMode>() 读取。
        root_env_.set<WindowState>(window_state_);
        root_env_.set<WindowMode>(window_mode_);
        // 注入根主题（默认根注入）：子树无 `ThemeScope` 时经 `inherit_theme(ctx)` 读到此值；
        // 三级优先链 = 显式 set_theme > set_os_color_scheme 推入的 OS 档 > 明色，其中风格轴由
        // set_theme_style / `Theme::default_style()` 定档（两轴解算见 resolved_root_theme）。子树自建
        // `ThemeScope` 仍按「最近祖先优先」覆盖此默认。
        root_env_.set<Theme>(resolved_root_theme());
        // 注入窗口 chrome 服务（与状态快照同源，同一 Surface；此处 surface_ 已解引用必非空）：
        // 子树控件经 ctx.env->get<WindowChrome>() 驱动移动/缩放/最小化/最大化/全屏/关闭。
        root_env_.set<WindowChrome>(WindowChrome{&*surface_});
        // 注入窗口级 locale（`set_locale` 一旦设定即自下一帧起每帧生效）：子树无 `LocaleProvider`
        // 时控件经 `ctx.environment<Locale>()` 读到此值。未设定则**不注入**——`Environment` 没有
        // 撤销接口，注入与否只取决于本 setter 是否被调用过，「未注入回落缺省档」口径因此保持稳定。
        if (locale_.has_value()) {
            root_env_.set<Locale>(*locale_);
        }
        // 注入窗口级词表作用域（`set_catalog` 一旦设定即自下一帧起每帧生效）：子树无
        // `MessageCatalogProvider` 时控件经 `catalog_of(ctx)` 读到此值；`nullptr` 是有效入参，
        // 表示回落进程级 `default_catalog()`（环境没有撤销接口，据此覆盖实现「撤销」）。
        if (catalog_.has_value()) {
            root_env_.set<MessageCatalog *>(*catalog_);
        }
        // 书写方向随 locale 走（`set_locale` 一设定即每帧参与）：RTL 语言（ar/he/fa/ur…）开箱即
        // RTL，不必宿主再手工接线 `set_directionality`。三处细节：
        //  - **宿主显式方向优先**：`set_directionality` 置了 `host_set` 就写宿主的档，locale 只
        //    在「宿主从未表态」时决定方向。两路都每帧写同一槽位，故宿主中途改口也能立刻生效
        //    （`Environment` 没有撤销接口，靠「每帧覆盖」而不是「注入/撤注」保持一致）。
        //  - **未设 locale 且宿主未表态时不注入**：`explicit_text_direction` 返回 nullopt，shaping
        //    保持按内容 guess——这是默认行为逐位不变的前提。
        //  - **换档要向下失效**：文本的层序与对齐都按方向解算，只改环境不失效会让后代停在旧方向
        //    （与 locale / theme 换档同口径，判据取「与上一帧注入值不同」而非每帧清）。
        std::optional<TextDirection> next_direction;
        if (const Directionality &host_dir = current_directionality(); host_dir.host_set) {
            next_direction = host_dir.direction;
        } else if (locale_.has_value()) {
            next_direction = locale_->text_direction();
        }
        if (next_direction != injected_direction_) {
            injected_direction_ = next_direction;
            root.widget().invalidate_subtree_caches();
        }
        if (next_direction.has_value()) {
            root_env_.set<Directionality>(
                Directionality{.direction = *next_direction, .host_set = current_directionality().host_set});
        }
        // 换档那一帧：整子树布局 / Display List 缓存清零。脏标记只向上溯达祖先，后代若不被失效
        // 就会沿用旧 locale 在布局期解析出的文本（见 `Widget::invalidate_subtree_caches`）。
        // 判据取 setter 置位的挂起标志而非比对新旧值：`Locale` 无等价性要求，且本 setter 由应用
        // 显式调用（低频），多清一次只等于一次重排，不影响稳态帧。
        if (locale_pending_) {
            locale_pending_ = false;
            root.widget().invalidate_subtree_caches();
        }
        // 词表换档同理：后代在布局期按环境目录解析文本，不向下失效就停在旧词表那帧的解析结果。
        if (catalog_pending_) {
            catalog_pending_ = false;
            root.widget().invalidate_subtree_caches();
        }
        // 主题换档同理：上面 `root_env_.set<Theme>` 已注入新档，但后代的布局 / Display List 缓存
        // 仍是旧档解算结果——脏标记只向上溯达祖先，后代不主动失效就停在旧观感（常驻树上换肤必现）。
        // 判据同样取挂起标志而非比对新旧主题：`Theme` 无等价性要求，且本组 setter 由应用显式调用
        // （低频），多清一次只等于一次重排，不影响稳态帧的缓存收益。
        if (theme_pending_) {
            theme_pending_ = false;
            root.widget().invalidate_subtree_caches();
        }
        BuildContext ctx;
        ctx.env = &root_env_;
        ctx.host_id = host_id_;  // 宿主身份：控件据此判「是否同一宿主」（见 BuildContext::host_id）
        ctx.scale_factor = surface_->scale_factor();
        ctx.size = size();
        // 首次（或根变化后的新树）自动挂载：接线响应式订阅，使 State/修饰变更能标脏重绘。
        if (!root_mounted_ || root_changed) {
            root.widget().mount(ctx);
            root_mounted_ = true;
        }
        // 安装子树脏汇聚点（见 install_dirty_sink）：仅在根控件实例变化时安装一次——
        // 后代脏经布局父链上溯至根，动态新建的子控件天然被覆盖，无需每帧重接。
        // 必须在 layout / paint 之前完成：这两个阶段内产生的脏（延期布局、自驱动动画在
        // on_paint 中 mark_needs_paint）需被本帧捕获，才能驱动下一帧。
        if (sink_root_.lock().get() != root.operator->()) {
            install_dirty_sink(root.widget());
            sink_root_ = root.widget().weak_from_this();
        }
        return ctx;
    }

    /// @brief 对单个脏 relayout boundary 执行局部重排（含 StrictMode 校验）。
    /// @param w boundary 控件本体。
    /// @param ctx 布局上下文（约束传递与子树可见性）。
    static auto relayout_boundary_widget(Widget &w, const BuildContext &ctx) -> void {
        const Size before = w.size();
        w.layout(w.cached_constraints(), ctx);
        if (strict_mode() == StrictMode::On) {
            // StrictMode 影子校验：合法 boundary 的尺寸只由约束决定，滚动（约束不变）
            // 不应改变其尺寸；若变化说明它实际依赖子节点，误判为 boundary。
            const Size after = w.size();
            // NDEBUG 下 AURORA_ASSERT 整体裁切，本行变量不再被读取——标注避免 -Wunused-variable。
            [[maybe_unused]] const bool size_unchanged =
                std::fabs(before.width - after.width) < 1e-3F && std::fabs(before.height - after.height) < 1e-3F;
            AURORA_ASSERT(
                size_unchanged,
                "relayout boundary misjudged: the boundary size changes across relayouts, so it depends on its "
                "children and cannot serve as a relayout boundary");
        }
    }

    /// @brief 布局整棵子树或仅脏 boundary 子树；返回 layout 耗时（ms）。
    /// @param root 根节点（整树重排入口）。
    /// @param plan 帧计划（do_layout / whole_tree_relayout 决策）。
    /// @param ctx 布局上下文。
    /// @return 本帧 layout 阶段耗时（毫秒）。
    [[nodiscard]] auto run_layout(Node &root, const FramePlan &plan, const BuildContext &ctx) -> double {
        // 布局整棵子树：LayoutBuilder 等依赖 layout 阶段构建子节点（约束不变则复用缓存），
        // 也是根 MediaQuery 注入对子树可见的前提。
        Constraints c;
        c.max = size();
        const auto t_layout_start = std::chrono::steady_clock::now();
        {
            AURORA_PROFILE_SCOPE("Window::layout");
            if (plan.do_layout) {
                if (plan.whole_tree_relayout) {
                    // 根级脏（首帧/尺寸变化/非 boundary 子节点脏）：整树重排，沿途刷新所有布局缓存。
                    root.widget().layout(c, ctx);
                    dirty_boundaries_.clear();
                } else {
                    // 仅脏 relayout boundary 子树局部重排；子树内未脏节点靠布局缓存短路跳过，
                    // 复杂度从「全树节点数」降至「可见/脏 boundary 子树节点数」。
                    for (const auto &wp : dirty_boundaries_) {
                        auto sp = wp.lock();
                        if (!sp) {
                            // boundary 已在帧间被销毁（如滚动中被回收的 lazy row）
                            // 跳过：其子树已不存在，无需重排，且避免悬垂指针 use-after-free。
                            continue;
                        }
                        relayout_boundary_widget(*sp, ctx);
                    }
                    dirty_boundaries_.clear();
                }
            }
        }
        const auto t_layout_end = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(t_layout_end - t_layout_start).count();
    }

    /// @brief 绘制 widget 树（全量或脏区裁剪）；返回 paint 耗时（ms）。
    /// @param p 主缓冲 Painter。
    /// @param root 根节点。
    /// @param ctx 绘制上下文。
    /// @param plan 帧计划（clip_logical 决定裁剪重绘路径）。
    /// @return 本帧 paint 阶段耗时（毫秒）。
    [[nodiscard]] auto run_paint(Painter &p, Node &root, const BuildContext &ctx, const FramePlan &plan) const
        -> double {
        const auto t_paint_start = std::chrono::steady_clock::now();
        {
            AURORA_PROFILE_SCOPE("Window::paint");
            detail::PaintTimer const scene_guard{&detail::paint_timing().scene};  // [性能排查] 整段 widget 绘制耗时
#ifdef AURORA_ENABLE_DEBUG
            // 调试帧计数器前移：使本帧 render_into 打的重绘标记与当前帧一致（repaint_highlight 时序）。
            if (debug::any_flag_enabled()) {
                debug::bump_debug_frame();
            }
#endif
            const Rect full_bounds{.origin = Point{.x = 0, .y = 0}, .size = size()};
            // 部分裁剪帧：跳过 begin_frame 保留上帧缓冲（Headless/D3D11 的 begin 会清零整帧，
            // Win32 尺寸不变时保留），再把裁剪区重置为零基底后裁剪重绘——裁剪内从零基底
            // 重新合成（与整帧重绘同序同基底），裁剪外沿用上帧像素，两侧均与整帧重绘
            // 逐位一致；若直接 begin_frame 则裁剪外被清零，产生黑屏/残留。
            if (plan.clip_logical.size.width > 0.0F && plan.clip_logical.size.height > 0.0F) {
                p.set_skip_dl_record(true);  // 抑制 DL 录制/回放：partial clip 下录制会丢失 clip 外子节点命令
                p.clear_rect(plan.clip_logical);  // 裁剪区先回到新帧零基底，避免与上帧像素双重混合
                p.push_clip(plan.clip_logical);
                // 以后端 begin_frame 的底色重铺脏区：跳过 begin_frame 保留了上帧缓冲，但脏区已被
                // clear_rect 归零；若不重铺底色，脏区内无不透明背景的控件（裸 Text / 无背景 LazyList
                // 子项）会露出零基底（黑）。铺不透明底色（a>0）覆盖零基底后再绘制内容，与整帧
                // begin_frame「铺底色 + 绘树」逐位一致（透明底色的后端如 Headless/D3D11 跳过重铺，
                // 零基底本就与其 begin_frame 一致）。
                if (const Color cc = surface_->clear_color(); cc.a > 0) {
                    p.fill_rect(plan.clip_logical, cc);
                }
                root.widget().paint(p, full_bounds, ctx);
#ifdef AURORA_ENABLE_DEBUG
                // 可视化调试叠加层必须在**同一裁剪域内**叠加：若在 pop_clip 后整窗叠加，
                // 半透明引导框会在脏区外对上帧已叠加过的像素**二次混色**，破坏「脏区重绘 ==
                // 整帧重绘逐位一致」不变量（itest_dirty_clip_paint 全家踩坑）。
                if (debug::any_flag_enabled()) {
                    debug::paint_debug_overlays(p, root.widget(),
                                                Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = size()}, ctx);
                }
#endif
                p.pop_clip();
                p.set_skip_dl_record(false);
            } else {
                root.widget().paint(p, full_bounds, ctx);
#ifdef AURORA_ENABLE_DEBUG
                // 全树绘制后统一叠加可视化调试层（layout_guides / relayout_boundaries /
                // layer_borders / repaint_highlight / overdraw），画在 app 树之上。
                if (debug::any_flag_enabled()) {
                    debug::paint_debug_overlays(p, root.widget(),
                                                Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = size()}, ctx);
                }
#endif
            }
        }
        // [性能排查] 提交本绘制帧的光栅计时快照（idle 帧不进此域，不会用零值覆盖上一绘制帧）。
        detail::commit_paint_frame(true);
        const auto t_paint_end = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(t_paint_end - t_paint_start).count();
    }

    /// @brief 若启用 HUD 叠加层，按需重绘并合成到主缓冲；返回是否发生了 HUD 刷新。
    /// @param p 主缓冲 Painter（合成目标）。
    /// @param ctx 叠加层绘制所需上下文。
    /// @return 本帧发生 HUD 离屏重绘时 true。
    [[nodiscard]] auto compose_hud_maybe(Painter &p, const BuildContext &ctx) -> bool {
        // ---- 分层 HUD 叠加层 ----
        // 叠加层独立于 widget 树，仅按 AURORA_HUD_REFRESH_MS 重绘离屏缓冲；每帧（full / partial 均）
        // 合成到主缓冲。面板为不透明，故叠在「保留自上一帧」的主缓冲之上不会产生重影；app 树仅在
        // 自身脏时重绘，叠加层刷新开销被隔离在离屏缓冲内（~1–2ms），不触发整树重绘。
        bool hud_refreshed = false;
        if (overlay_) {
            if (hud_refresh_pending()) {
                render_hud(ctx);
                hud_refreshed = true;
            }
            p.composite(*hud_painter_, Matrix2D::from_translate(0.0F, 0.0F));
        }
        return hud_refreshed;
    }

    /// @brief HUD-only 帧上屏：整树无脏但叠加层已到期。不重排、不重绘树，只把新 HUD 合成到
    /// 「保留自上一帧」的软件缓冲并全量上屏。
    ///
    /// 前置条件（由 `evaluate_dirty_plan` 的调用点保证）：叠加层存在且到期、软件缓冲有效
    /// （`Surface::gpu_backend() == nullptr || gpu_fallback_`）；调用方负责把 `idle_frame_` 置 true。
    ///
    /// 刻意不走 `finish_present`：那条路径无条件 `record_phases`，而本帧没有 layout/paint，
    /// 记零会把相位均值拖向 0（相位环形缓冲的样本域是「绘制帧」，idle 帧不进这个域）。
    /// @param root 当前根（仅用于构建上下文，不重排/重绘树）。
    /// @return 全量上屏结果。
    [[nodiscard]] auto present_hud_only(Node &root) -> Result<bool> {
        const BuildContext ctx = prepare_context(root, false);
        Painter &p = surface_->painter();
        (void)compose_hud_maybe(p, ctx);  // 调用点已保证处于到期态，此处必然发生离屏重绘
        // 空脏向量 = 全量上传：HUD 像素可能落在 app 脏区之外，仅增量上传会让新 HUD 滞留在主缓冲。
        surface_->set_present_dirty({});
        return present();
    }

    /// @brief 上屏并记录阶段耗时；返回 present 结果。
    /// @param plan 帧计划（dirty_dev 提供增量上传脏矩形）。
    /// @param hud_refreshed 本帧叠加层是否刷新（刷新时强制全量上传）。
    /// @param layout_ms layout 阶段耗时（毫秒，记入统计）。
    /// @param paint_ms paint 阶段耗时（毫秒，记入统计）。
    /// @return present 结果（相位耗时已写入 `stats_`）。
    [[nodiscard]] auto finish_present(const FramePlan &plan, bool hud_refreshed, double layout_ms,
                                      double paint_ms) const -> Result<bool> {
        const auto t_present_start = std::chrono::steady_clock::now();
        Result<bool> result{true};  // 本帧结果初值：块内由 present() 覆写为真实上屏结果。
        {
            AURORA_PROFILE_SCOPE("Window::present");
            // 把本帧脏矩形交给后端（空向量 = 全量上传）；增量上屏后端据此仅更新变化区。
            // 叠加层内容本帧发生变化（2Hz 重绘）时强制全量上传：HUD 像素可能落在 app 脏区之外，
            // 仅增量上传会让新 HUD 滞留在主缓冲、未上屏（最多 1 帧滞后）。未变化则复用增量脏区。
            surface_->set_present_dirty((overlay_ && hud_refreshed) ? std::vector<Rect>{} : plan.dirty_dev);
            result = present();
        }
        const auto t_present_end = std::chrono::steady_clock::now();
        const double present_ms = std::chrono::duration<double, std::milli>(t_present_end - t_present_start).count();
        // 记录阶段计时（写入本窗口绑定的统计实例，多窗口互不干扰）
        stats_->record_phases(layout_ms, paint_ms, present_ms);
        return result;
    }

    /// @brief GPU 帧上屏：帧级 DL 回放至 RhiFrameSink 并驱动帧生命周期（begin → replay → end），
    /// 随后走与软件路径相同的 finish_present（GLFW GPU 模式下 present 即 swapBuffers）。
    /// `begin_frame` 失败（初始化失败/上下文丢失）：本帧已录命令回退软件栅格化（底色 FillRect
    /// 已在 DL 内，replay 即完整帧），此后本 Window 生命周期永久走软件路径，不做逐帧软硬混合。
    /// @param sink GPU 帧接收器（begin/end 生命周期驱动者）。
    /// @param frame_dl 本帧录制的帧级 DisplayList。
    /// @param plan 帧计划（GPU 帧恒全量，clip 已清空）。
    /// @param hud_refreshed 叠加层是否刷新（透传 finish_present 决定上传策略）。
    /// @param layout_ms layout 阶段耗时（毫秒）。
    /// @param paint_ms paint 阶段耗时（毫秒）。
    /// @return GPU 帧上屏结果；begin_frame 失败时已回退软件栅格并正常上屏。
    [[nodiscard]] auto present_gpu_frame(rhi::RhiFrameSink &sink, const DisplayList &frame_dl, const FramePlan &plan,
                                         bool hud_refreshed, double layout_ms, double paint_ms) -> Result<bool> {
        const Size sz = size();
        if (!sink.begin_frame(static_cast<int>(sz.width), static_cast<int>(sz.height), surface_->scale_factor())) {
            gpu_fallback_ = true;
            AURORA_LOG_INFO("gpu-gl", "GPU backend begin_frame failed; permanently falling back to software raster");
            frame_dl.replay(surface_->painter());
            return finish_present(plan, hud_refreshed, layout_ms, paint_ms);
        }
        frame_dl.replay(sink.backend());  // 帧命令回放进 GPU 后端栅格化。
        sink.end_frame();  // 收口 GPU 帧：提交并驱动上屏。
        return finish_present(plan, hud_refreshed, layout_ms, paint_ms);
    }
};

}  // namespace aurora
