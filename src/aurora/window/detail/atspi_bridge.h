#pragma once

// AT-SPI2 平台桥（Linux）：**内部头**（与 `win32_ua.h` 同列于 src/，非公共 API）。
//
// 形态裁定（对齐 Win32/UIA 桥的既有先例，按 AT-SPI2 现实修订处如实申报）：
//  * **每窗口一条 a11y 总线连接**（区别于 GTK 的进程级单连接）：本进程多窗口共用一个
//    会话总线连接会让两条窗口树撞同一个规范 Cache 路径 `/org/a11y/atspi/cache`；
//    分连接则路径天然唯一，代价是桌面树里一号多窗呈现为多个 application 节点（申报）。
//  * **dlopen("libdbus-1.so.3") 运行时绑定**：零构建期依赖（无 dev 包也可编译），
//    与 ALSA 后端同款；libdbus 缺失 / 无会话总线 / a11y 总线不可达 ⇒ 工厂返回 nullptr，
//    宿主按「无桥」继续运行。环境变量 `NO_AT_BRIDGE=1` 显式免提（GNOME 惯例）。
//  * **激活时机**：AT-SPI 没有 `WM_GETOBJECT` 式的「查询即激活」信号（连接建立本身就是
//    被查询的前提），故首个语义树根注入时尝试建连 + Embed；但**语义树仍是拉取式惰性**：
//    无客户端方法调用到达前零建树成本（与惰性激活的初衷一致）。
//  * **事件信号已接线**（Object: 的 StateChanged/PropertyChange/ChildrenChanged/Focus/
//    Announcement + Cache: 的 AddAccessible/RemoveAccessible）：`sync_point()` 对两次快照
//    做 TreeDiff 并按 atk-adaptor 发送侧线格式广播；播报经 `on_announcement` 直译。
//    **余下空位（申报）**：window:* 窗口态事件、Text 细粒度事件
//    （text-changed/text-caret-moved）、Bounds/Range/Actions 变化（AT-SPI 无规范事件词汇，
//    客户端重读恒取新值）、键绑定 —— 均不影响「可见性 + 浏览 + 操作」主链路。
//    关系集口径：`GetRelationSet` 两向都投影（签名 `a(ua(so))`：关系类型 + 目标对象引用）。
//    **前向** `LABELLED_BY`（类型 2）取语义树解析出的 `labelled_by_id`；**反向** `LABEL_FOR`
//    （类型 1）由模型在每次快照同步时建的目标 → 引用方索引给出——反关系无法从单节点字段读出，
//    只能全树反查，故索引随存活表一起重建，查询侧仍是 O(1)。两侧共用同一条裁剪判据：涉及被
//    AT-SPI 树裁掉的装饰节点时，那一侧整条不投影。
//    `LABELLED_BY` 与 Name 跟随是两条独立通道：前者供客户端「由 X 标注」导航，后者是读屏念出
//    的文案，两者共用 `labelled_by_id` 这一判据，故不会出现「名字跟随了但关系说没有」的分叉。

#include "aurora/core/platform.h"

// 门控与 `win32_ua.h` 同款：平台宏 ∧ 后端宏析取，且在守卫之前引入平台宏。
#if defined(AURORA_PLATFORM_LINUX) && (defined(AURORA_BACKEND_X11) || defined(AURORA_BACKEND_WAYLAND))

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "aurora/core/a11y_provider.h"
#include "aurora/window/detail/atspi_protocol.h"

namespace aurora::detail {

/// @brief Linux AT-SPI2 桥：libdbus 连接 + Embed 握手 + 方法面应答（折算全走 AtspiModel）。
///
/// 所有权：由宿主 Surface（`X11Surface` / `WaylandSurface`）持有；`set_accessibility_root`
/// 注入语义树根。帧循环集成：`poll_watches()` 的 fd 并入 `wait_events` 的 poll 集，
/// 可届时调 `pump()` 派发入站消息（UI 线程单线程模型，与 UIA 桥一致）。
/// @note Thread: main-thread only
class AtspiBridge final : public a11y::Provider {
  public:
    /// @brief 建连 + Embed 握手（尽力而为，含短超时）；返回 nullptr = 本窗口无桥可用。
    ///
    /// 失败降级面：`NO_AT_BRIDGE=1`、libdbus 缺失、会话总线不可达、org.a11y.Bus 无应答、
    /// a11y 总线打不开、注册表 Embed 失败/超时。失败一次即不再重试（诊断 warn 一次）。
    [[nodiscard]] static auto create(AtspiEnv env) -> std::unique_ptr<AtspiBridge>;

    ~AtspiBridge() override;

    AtspiBridge(const AtspiBridge &) = delete;
    auto operator=(const AtspiBridge &) -> AtspiBridge & = delete;
    AtspiBridge(AtspiBridge &&) = delete;
    auto operator=(AtspiBridge &&) -> AtspiBridge & = delete;

    // ---- a11y::Provider ----
    auto activate() -> void override;
    auto deactivate() -> void override;
    auto sync_if_dirty() -> void override;
    auto mark_dirty() -> void override;
    [[nodiscard]] auto is_active() const -> bool override;
    [[nodiscard]] auto name() const -> std::string override;
    auto set_root(Widget *root) -> void override;
    auto on_announcement(const std::string &text, const Widget *target) -> void override;
    auto on_widget_destroying(const Widget *w) -> void override;
    auto set_rtl(bool rtl) -> void override { rtl_ = rtl; }

    // ---- 帧循环 fd 集成（宿主 wait_events 调用）----
    /// @brief poll fd 描述（与 `<poll.h>` 的 pollfd 前两个字段同语义：events 用 POLLIN/POLLOUT 位值）。
    struct WatchFd {
        int fd = -1;
        short events = 0;
    };
    /// @brief 当前需要监听的 D-Bus 传输 fd 集（连接存活期间基本恒定）。
    [[nodiscard]] auto poll_watches() const -> std::vector<WatchFd>;
    /// @brief 非阻塞收取传输字节并派发全部已入队消息（方法调用 → 本桥应答）。
    auto pump() -> void;

    /// @brief 窗口客户区原点的屏幕物理 px（`Component.GetExtents(SCREEN)` 平移量；宿主更新）。
    auto set_window_origin(std::int32_t x, std::int32_t y) -> void;
    /// @brief 标题（FRAME 节点 Name；宿主在窗口标题变化时更新并置脏）。
    auto set_window_title(std::string title) -> void;

  private:
    struct Impl;
    // 构造体外置到 cpp：inline 体会在含头文件的 TU 里实例化 unique_ptr<Impl> 的析构
    // （异常路径），而 Impl 对它们是残缺类型 ⇒ 必须只在 .cpp 里定义。
    explicit AtspiBridge(std::unique_ptr<Impl> d);

    std::unique_ptr<Impl> d_;
    bool rtl_ = false;
};

}  // namespace aurora::detail

#endif  // AURORA_PLATFORM_LINUX && (AURORA_BACKEND_X11 || AURORA_BACKEND_WAYLAND)
