#pragma once

#include <cstdint>

#include "aurora/core/enum_traits.h"
#include "aurora/core/types.h"

namespace aurora {

class Surface;  ///< 前向声明：from_surface 仅按 const 引用取尺寸/缩放因子。
class BuildContext;  ///< 前向声明：of(ctx) / media_query_of(ctx) 仅按 const 引用读取环境链。
enum class SurfaceKind : std::uint8_t;  ///< 前向声明：折算只按枚举值分派，不引入 window 头依赖。

/// @brief 屏幕方向（屏幕逻辑尺寸派生）。
///
/// 与 `divider.h` 的 `Orientation{Horizontal,Vertical}`（分隔线方向）语义不同，独立枚举避免误用。
enum class ScreenOrientation : std::uint8_t {
    Portrait,  ///< 竖屏：宽 < 高
    Landscape,  ///< 横屏：宽 ≥ 高，正方形归入 Landscape
};
AURORA_ENUM_STRINGIFY(ScreenOrientation, ScreenOrientation::Portrait, ScreenOrientation::Landscape);

/// @brief 运行平台（编译期常量为主）。
///
/// Win32 后端下为 `Windows`；Headless/GLFW 等返回 `Unknown`。本期不做运行时 OS 探测。
enum class PlatformKind : std::uint8_t {
    Unknown,  ///< 未知 / 非 Windows 后端（Headless/GLFW）
    Windows,  ///< Win32/GDI 后端
    MacOs,  ///< macOS 后端
    Linux,  ///< Linux 后端（X11 / Wayland）
    Web,  ///< Web（Wasm）后端
};
AURORA_ENUM_STRINGIFY(PlatformKind, PlatformKind::Unknown, PlatformKind::Windows, PlatformKind::MacOs,
                      PlatformKind::Linux, PlatformKind::Web);

/// @brief 设备形态（编译期常量为主）。
///
/// Win32 后端下为 `Desktop`；其余返回 `Unknown`。
enum class DeviceKind : std::uint8_t {
    Unknown,  ///< 未知 / 非桌面后端
    Desktop,  ///< 桌面（Win32）
    Mobile,  ///< 移动端设备
    Tablet,  ///< 平板设备
};
AURORA_ENUM_STRINGIFY(DeviceKind, DeviceKind::Unknown, DeviceKind::Desktop, DeviceKind::Mobile, DeviceKind::Tablet);

/// @brief 媒体查询：当前子树可见的响应式环境上下文（specification/07-environment-modifier.md §3.1 MediaQuery）。
///
/// 经 `Provider<MediaQuery>` 沿「Environment 注入链」向下传播，子树经
/// `media_query_of(ctx)` / `MediaQuery::of(ctx)` 读取「最近祖先 Provider」生效的值。
/// 新增字段均保留默认值（向后兼容）；未注入 Provider 时读回默认实例。
///
/// @note Thread: thread-safe (pure value type)
/// @note Side-effects: none
/// @note Rebuildable: no
struct MediaQuery {
    Size size{};  ///< 当前窗口/子树可用逻辑尺寸（dp）。
    float scale_factor = 1.0F;  ///< 设备像素比（dp → device px）。
    float text_scale_factor = 1.0F;  ///< 系统字体缩放（辅助功能）。
    ScreenOrientation orientation = ScreenOrientation::Portrait;  ///< 由 `screen_size` 派生。
    Size screen_size{};  ///< 物理屏幕的逻辑尺寸（dp）；无 Provider 时为 0。
    /// @brief 渲染后端折算出的家族位：由 `auto_detect_surface()` 的 `SurfaceKind` 折算（Win32/D3D11→
    /// `Windows`、X11/Wayland→`Linux`、MacOS→`MacOs`、Wasm→`Web`、GLFW→编译期 OS、Headless→
    /// `Unknown`）。与 `platform().kind` 的「编译期 OS 直接推断」来源不同，风格解算须用后者（见
    /// `Theme::default_style`），不得用本栏替 OS 家族判断。
    PlatformKind platform = PlatformKind::Unknown;
    /// @brief 设备形态：真实桌面窗口后端 + 编译期桌面 OS 得 `Desktop`，Web / Headless 为 `Unknown`。
    DeviceKind device = DeviceKind::Unknown;
    EdgeInsets padding{};  ///< 安全区（刘海/状态栏）内边距（dp）。
    /// @brief 减弱动效偏好：从进程级 `current_accessibility_settings()` 读取（由宿主通知链播种）。
    bool prefer_reduced_motion = false;

    /// @brief 便捷构造：仅给定缩放因子（保留其余默认），用于轻量注入。
    /// @param scale 设备像素比（dp → device px）。
    /// @return 仅 `scale_factor` 被置为 `scale`、其余字段为默认值的实例。
    [[nodiscard]] static auto of(float scale) -> MediaQuery {
        MediaQuery mq;
        mq.scale_factor = scale;
        return mq;
    }

    /// @brief 从 `Surface` 成型：读取尺寸与缩放因子；Win32 下经 `win32_media_query` 取真实屏幕尺寸。
    /// @param s 源 Surface（提供尺寸、缩放因子与 CSD 装饰内边距）。
    /// @return 据表面事实成型的 MediaQuery（platform/device 按渲染后端折算，减弱动效取进程级单例）。
    [[nodiscard]] static auto from_surface(const Surface &s) -> MediaQuery;

    /// @brief 读取最近祖先 Provider 注入的 `MediaQuery`；无注入来源时静默返回进程级默认实例。
    /// @param ctx 构建上下文（沿其环境注入链向上查找最近的 `MediaQuery` Provider）。
    /// @return 生效实例的引用；无 Provider 时为进程级默认实例（全默认值）。
    [[nodiscard]] static auto of(const BuildContext &ctx) -> const MediaQuery &;
};

/// @brief 读取最近祖先 Provider 注入的 `MediaQuery`；无 Provider 时返回 `nullptr`（调用方按需降级）。
/// @param ctx 构建上下文（沿其环境注入链向上查找）。
/// @return 生效实例指针；链上无 `MediaQuery` Provider 时为 nullptr。
[[nodiscard]] auto media_query_of(const BuildContext &ctx) -> const MediaQuery *;

namespace detail {

/// @brief 把渲染后端折算为平台家族位（供 `from_surface` 与映射完备性单测共用）。
/// @param kind 渲染后端标签（`auto_detect_surface()` 的返回值）。
/// @param compile_os_family 编译期 OS 家族（GLFW 跨平台时由它兜底）。
/// @return 后端对应的家族位；Headless 为 `Unknown`，GLFW 取 `compile_os_family`。
[[nodiscard]] auto platform_from_surface_kind(SurfaceKind kind, PlatformKind compile_os_family) noexcept
    -> PlatformKind;

/// @brief 把渲染后端折算为设备形态。
/// @param kind 渲染后端标签。
/// @param compile_os_device 编译期 OS 设备形态（GLFW 由它兜底）。
/// @return 真实桌面后端为 `Desktop`，Web / Headless 为 `Unknown`，GLFW 取 `compile_os_device`。
[[nodiscard]] auto device_from_surface_kind(SurfaceKind kind, DeviceKind compile_os_device) noexcept -> DeviceKind;

}  // namespace detail

}  // namespace aurora
