#pragma once

#include <memory>

#include "aurora/core/result.h"
#include "aurora/window/surface.h"

namespace aurora {

/// @brief 终端（TUI）表面：把声明式组件树投影成字符界面（语义单元格渲染）。
///
/// 复用 `Surface::gpu_backend()` 的「帧级命令汇」挂点：`Window::present_root` 的 GPU 路径
/// 把整帧 `DisplayList` 回放给内部 `TuiRhi`，后者把命令栅格化为 `cols × rows` 单元格网格；
/// `present()` 再把网格与上一帧做差分，经 ANSI 转义序列写入终端（`AURORA_LOG_RAW` 通道）。
///
/// **不自动探测**：终端是否可用不能作为全局默认后端（否则从终端启动的桌面应用会被意外
/// 路由到 TUI），故 `create()` 只经显式注入路径使用（`Application(Scene, unique_ptr<Surface>)`）。
/// 单终端会话仅支持单窗口；第二个实例 `create()` 返回明确错误。
/// @note Thread: main-thread only
/// @note Side-effects: 切换/恢复终端模式、向 stdout 写 ANSI 序列
class TuiSurface final : public Surface {
  public:
    /// @brief 终端表面选项。
    struct Options {
        int cell_width = 8;  ///< 单格宽（设备像素；终端坐标折算基准）
        int cell_height = 16;  ///< 单格高（设备像素）
        bool alternate_screen = true;  ///< 启用备用屏幕（退出时恢复原终端内容）
        bool enable_mouse = true;  ///< 启用 SGR 1006 鼠标上报
    };

    /// @brief 以默认选项构造终端表面（等价于 `create(Options{})`）。
    /// @return 成功持有表面；失败原因见带参重载。
    [[nodiscard]] static auto create() -> Result<std::unique_ptr<TuiSurface>>;

    /// @brief 构造终端表面：完成终端探测、raw 模式切换与网格初始化。
    /// @param options 格尺寸与终端特性选项。
    /// @return 成功持有表面；stdin/stdout 非 TTY、控制台尺寸不可读、终端模式切换失败或
    ///         已有活动终端表面时为结构化 `Error`（`platform-unavailable`）。
    [[nodiscard]] static auto create(Options options) -> Result<std::unique_ptr<TuiSurface>>;

    /// @brief 析构：按逆序恢复终端原模式并退出备用屏幕。
    ~TuiSurface() override;

    /// @brief 禁止拷贝：终端会话与 stdout 一一对应，所有权唯一。
    TuiSurface(const TuiSurface &) = delete;
    /// @brief 禁止拷贝赋值（理由同拷贝构造）。
    /// @return 删除声明无运行期返回值。
    auto operator=(const TuiSurface &) -> TuiSurface & = delete;
    /// @brief 禁止移动：终端模式恢复绑定 this，移动会破坏析构语义。
    TuiSurface(TuiSurface &&) = delete;
    /// @brief 禁止移动赋值（理由同移动构造）。
    /// @return 删除声明无运行期返回值。
    auto operator=(TuiSurface &&) -> TuiSurface & = delete;

    /// @brief 分配/重置一帧：刷新终端尺寸探测（忽略传入宽高提示）。
    /// @param width 宽高提示（本实现忽略：终端尺寸才是几何基准）。
    /// @param height 宽高提示（本实现忽略）。
    /// @return 恒 true（尺寸探测失败保留上次值）。
    [[nodiscard]] auto begin_frame(int width, int height) -> Result<bool> override;

    /// @brief 取当前帧绘制器（占位：命令路径不消费像素缓冲）。
    /// @return 占位 `Painter` 引用（生命周期同本表面）。
    [[nodiscard]] auto painter() -> Painter & override;

    /// @brief 呈现当前帧：把单元格网格与上一帧差分写入终端。
    /// @return 恒 true（写入失败由 stdout 自身语义处理，不阻塞帧循环）。
    [[nodiscard]] auto present() -> Result<bool> override;

    /// @brief 当前表面尺寸（`cols * cell_width × rows * cell_height`，设备像素）。
    /// @return 表面尺寸。
    [[nodiscard]] auto size() const -> Size override;

    /// @brief 设备像素密度：终端以 cell 为几何基准，恒 1.0。
    /// @return 1.0F。
    [[nodiscard]] auto scale_factor() const -> float override;

    /// @brief 平台是否已请求关闭（Ctrl+C 或程序化 `close()`）。
    /// @return 收到关闭请求时 true。
    [[nodiscard]] auto should_close() const -> bool override;

    /// @brief 撤销关闭请求（把 `should_close()` 清回 false）。
    auto cancel_close() -> void override;

    /// @brief 程序化请求关闭（等效于 Ctrl+C）。
    auto close() -> void override;

    /// @brief 轮询 stdin：解析就绪字节为上抛事件，并检测终端 resize。
    auto poll_platform_events() -> void override;

    /// @brief 等待 stdin 就绪、自唤醒或超时。
    /// @param timeout_ms 等待上限毫秒；< 0 按 1000ms 分段兜底，== 0 立即返回。
    auto wait_events(double timeout_ms) -> void override;

    /// @brief 跨线程唤醒：写自唤醒管道，使阻塞在 `wait_events` 的帧循环立即返回。
    auto request_wake() -> void override;

    /// @brief 注册事件处理器（基类默认空实现，本后端必须覆写以承接事件）。
    /// @param h 事件接收器。
    auto set_event_handler(const EventHandler &h) -> void override;

    /// @brief 帧级命令汇：返回内部 `TuiRhi`（同时实现 `RhiFrameSink`）。
    /// @return 内部 sink 裸指针（所有权归本表面）。
    [[nodiscard]] auto gpu_backend() -> rhi::RhiFrameSink * override;

    /// @brief 本后端是否抽干线程级共享队列：终端会话仅服务单窗口，恒 false。
    /// @return false。
    [[nodiscard]] auto pumps_thread_queue() const -> bool override { return false; }

    /// @brief 本后端的等待是否覆盖任意窗口：终端会话仅服务单窗口，恒 false。
    /// @return false。
    [[nodiscard]] auto waits_thread_queue() const -> bool override { return false; }

  private:
    /// @brief 私有构造：终端资源的成败判定集中在 `create()`（`Surface` 构造无法返回错误）。
    /// @param options 终端表面选项。
    explicit TuiSurface(Options options);

    struct Impl;  ///< 实现体（终端句柄 / 网格 / 输入折算器；定义在 .cpp）
    std::unique_ptr<Impl> impl_;  ///< 实现体唯一所有权
};

}  // namespace aurora
