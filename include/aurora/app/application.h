#pragma once

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "aurora/animation/animator.h"
#include "aurora/app/notification.h"
#include "aurora/app/os_hotkey.h"
#include "aurora/app/perf_overlay.h"
#include "aurora/app/scene.h"
#include "aurora/app/scheduler.h"
#include "aurora/app/shortcuts.h"
#include "aurora/app/window_bus.h"
#include "aurora/app/window_host.h"
#include "aurora/commands.h"
#include "aurora/core/log.h"
#include "aurora/core/main_queue.h"
#include "aurora/core/platform.h"  // NOLINT
#include "aurora/core/strict_mode.h"
#include "aurora/core/thread.h"
#include "aurora/core/types.h"
#include "aurora/event/event.h"
#include "aurora/event/focus.h"
#include "aurora/state/async.h"
#include "aurora/state/state.h"
#include "aurora/widget/widget.h"
#include "aurora/window/window.h"
#include "aurora/window/window_state.h"

#ifdef AURORA_PLATFORM_WASM
// 浏览器 rAF 帧循环接线（specification/06-app-platform/10-perf-observation.md §10 Web/WASM「事件循环」行）：
// 主线程不可阻塞，帧体经 emscripten_request_animation_frame_loop 回调按 vsync 驱动。
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#endif

namespace aurora {

namespace preferences {
class Preferences;  // 前置声明：几何持久化存储（仅作指针成员，避免拉入 preferences.h 重型头）
}  // namespace preferences

class AudioContext;  // 前置声明：应用级默认音频上下文（仅作 shared_ptr 成员，避免拉入 audio.h）

/// @brief 应用组合根：持有**一组窗口宿主**（`WindowHost`），以单一帧循环统一驱动它们。
///
/// 对应 ARCHITECTURE.md §4.6 / §3.1：单线程 UI；事件同步派发，经 `EventDispatcher` + `FocusManager`
/// 统一处理指针/键盘/滚轮/文本输入，并维护焦点序（Tab 导航）。
///
/// **多窗口模型（specification/06-app-platform/02-application-scene-2.md §2.4）**：
/// - 每个窗口是一个 `WindowHost`：拥有自己的 `Scene`（UI 树）、`FocusManager`、指针/触控捕获表与
/// 帧统计。事件只在目标宿主的作用域内派发——**焦点与捕获不跨窗口**。
/// - `Application` 不拥有上述状态，只负责：统一 pump 事件 → 推进**共享**的 `Animator`/`Scheduler`
/// → 逐宿主渲染 → 聚合等待时长后一次性阻塞等待 → 帧末回收已关闭窗口。
/// - `Animator` / `Scheduler` / `ShortcutRegistry` / `CommandRegistry` 是应用级共享的（`dt` 只推进
/// 一次、快捷键与命令语义跨窗口一致），不入宿主。
/// - `scene()` / `focus()` / `dispatch_*` / `window()` 等既有访问器作用于**主窗口**（默认首个登记的
/// 窗口）；单窗口用法的行为与历史完全一致。
///
/// 后端组合（ARCHITECTURE.md §8.4 / specification/03-layout-render.md §8.5）：
/// - `Application(Scene, unique_ptr<Window>)` 接受由 `create_window(XxxOptions)` 工厂产出的预组装 `Window`；
/// 并以宿主为单位把原生事件经 `EventDispatcher` 集中派发；随后可 `run()` 进入帧循环。
/// - `Application(Scene, unique_ptr<Surface>)` 注入任意自定义 `Surface`（自定义后端稳定入口）。
/// - `Application(Scene, int, int)` 为无头便捷构造（登记一个「无 Window 的宿主」），仅用于
/// `render_to_png` 与程序化派发（`dispatch_*`），向后兼容既有无头测试。
/// - 需要更多窗口时经 `open_window()` 追加宿主，返回 `WindowId`。
///
/// @note Thread: main-thread only
/// @note Side-effects: paints (run loop renders frames)
/// @note Rebuildable: no
/// 成员按**生命周期分组**排布（信号 → 宿主与派发 → 总线/上下文 → 循环与状态），重排虽可收回
/// 填充字节，但会改动构造/析构顺序；本类为进程级单实例，填充不构成内存压力，故不作优化目标
/// （同一处置见 include/aurora/window/window.h 与 src/aurora/window/wayland_surface.cpp 的
/// Padding 豁免）。
/// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
class Application {
  public:
    /// @brief 无头便捷构造：登记一个**无 OS 窗口的宿主**，仅用于 render_to_png / 程序化派发。
    /// @param scene 初始 UI 树（作为主宿主的 Scene 登记）。
    /// @param width 无头画布逻辑宽（`render_to_png` 的尺寸来源）。
    /// @param height 无头画布逻辑高（同上）。
    Application(Scene scene, int width, int height) : width_(width), height_(height) {
        (void)register_host(std::move(scene), nullptr, {});
    }

    /// @brief 自定义后端（稳定入口，不随 backend 数量增长）：注入已构造的 `unique_ptr<Surface>`。
    /// 经 `create_window(move(surface), opts)` 组装 `Window` 并登记宿主。组装失败仅 WARN 降级
    /// （错误归属调用方，其持有 `create_window` 的 `Result`）；该路径在「仅自定义 backend」构建下
    /// 始终可用，不依赖任何内置后端是否编译进构建。
    /// @param scene 初始 UI 树。
    /// @param surface 已构造的自定义后端 `Surface`（所有权转移给内部 `Window`）。
    /// @param opts 组装选项（size/title/max_frames 等）；缺省 `WindowOptions{}`。
    Application(Scene scene, std::unique_ptr<Surface> surface, const WindowOptions &opts = {})
        : width_(static_cast<int>(opts.size.width)), height_(static_cast<int>(opts.size.height)), opts_(opts) {
        std::unique_ptr<Window> window;  // 组装出的后端 Window（组装失败保持空，宿主退化为无头形态）。
        // 经稳定入口把自定义 Surface 组装为 Window：后端所有权转移，失败只降级为 WARN 并把错误交调用方处理。
        auto res = create_window(std::move(surface), opts);
        if (res) {
            window = std::move(res.value());
        } else {
            AURORA_LOG_WARN("app", std::string("custom surface create_window failed: ") + res.error().message);
        }
        // 以组装出的 Window 实值回填画布尺寸与标题：窗口为空则保持 opts 期望值，效果直接改写 width_/height_/opts_。
        adopt_window_metrics(window);
        (void)register_host(std::move(scene), std::move(window), opts);
    }

    /// @brief 接受已组装的 `Window`（由 `create_window(XxxOptions)` 工厂产出，类型安全在工厂处保证）。
    /// `opts` 透传运行期参数（尤其 `max_frames`，控制 `run()` 帧数）；其 `size`/`title` 以 `Window` 实值为准。
    /// 空 `Window` 仅 WARN 降级（错误归属调用方，其持有工厂的 `Result`）；`Application`/`App` 只认
    /// `unique_ptr<Window>`，不随 backend 增加而增加构造函数。
    /// @param scene 初始 UI 树。
    /// @param window 预组装的后端 `Window`（由 `create_window(XxxOptions)` 产出；可空则退化为无头宿主）。
    /// @param opts 运行期参数透传（尤其 `max_frames`）；缺省 `WindowOptions{}`。
    Application(Scene scene, std::unique_ptr<Window> window, const WindowOptions &opts = {}) : opts_(opts) {
        adopt_window_metrics(window);
        (void)register_host(std::move(scene), std::move(window), opts);
    }

    /// @brief 析构：WASM 构建下摘除 rAF 循环所有权——蹦床检出 `raf_owner_` 不匹配即自行终止，
    ///        不会解引用已析构实例（浏览器单线程，检查与使用之间无窗口期）。其他平台为保持
    ///        原隐式析构行为；本析构仅为 rAF 守卫存在（`raf_tick` 是类析构后仍会被调度的唯一回调）。
    ~Application() {
#ifdef AURORA_PLATFORM_WASM
        if (raf_owner_ == this) {
            raf_owner_ = nullptr;
        }
#endif
    }

    /// @brief 禁复制/移动**早已是既成事实**（成员含 `std::vector<std::unique_ptr<WindowHost>>` 故不可复制，
    ///        且用户声明析构会抑制隐式移动），本处只是把隐式结果写成显式契约，不改变任何可编译性。
    ///        实例持有原生窗口与 rAF 所有权，语义上也不该被搬走——「一个应用一个实例」。
    Application(const Application &) = delete;

    /// @brief 禁移动构造（显式契约，理由同拷贝构造注释）。
    Application(Application &&) = delete;

    /// @brief 禁复制赋值（显式契约，理由同拷贝构造注释）。
    /// @return 恒不返回（已 delete）。
    auto operator=(const Application &) -> Application & = delete;

    /// @brief 禁移动赋值（显式契约，理由同拷贝构造注释）。
    /// @return 恒不返回（已 delete）。
    auto operator=(Application &&) -> Application & = delete;

    // ---- 多窗口（specification/06-app-platform/02-application-scene-2.md §2.4）----

    /// @brief 追加一个窗口宿主并接管预组装 `Window`（由 `create_window(XxxOptions)` 产出）。
    /// @param window 可为 nullptr —— 退化为无 OS 窗口的宿主（渲染静默跳过，等同无头构造）。
    /// @param scene 该窗口的 UI 树（`Scene` 持有根 `Node`）。
    /// @param opts 窗口选项；`role`/`owner`/`modal`/`persist_id` 不随 `Window` 反推，须显式传入。
    /// @return 新登记的窗口 id。宿主立即接线，`run()` 的下一帧起即参与渲染。
    /// @note Thread: main-thread only
    auto open_window(std::unique_ptr<Window> window, Scene scene, const WindowOptions &opts = {}) -> WindowId {
        adopt_window_metrics(window);
        return register_host(std::move(scene), std::move(window), opts);
    }

    /// @brief 追加一个窗口宿主并注入自定义 `Surface`（内部经 `create_window` 组装 `Window`）。
    /// 组装失败返回 Error（不吞错、不登记任何宿主），错误归属调用方。
    /// @return 成功携带新登记的窗口 id；组装失败返回 `PlatformUnavailable` 错误且未登记任何宿主。
    /// @param surface 已构造的自定义后端 `Surface`（所有权转移给内部 `Window`）。
    /// @param scene 该窗口的 UI 树（`Scene` 持有根 `Node`）。
    /// @param opts 窗口选项；`role`/`owner`/`modal`/`persist_id` 不随 `Window` 反推，须显式传入。
    [[nodiscard]] auto open_window(std::unique_ptr<Surface> surface, Scene scene, const WindowOptions &opts = {})
        -> Result<WindowId> {
        // 经稳定入口把自定义 Surface 组装为 Window：失败即返回错误、不吞错，成功值供下方接管。
        auto res = create_window(std::move(surface), opts);
        if (!res) {
            return make_error_raw(ErrorCode::PlatformUnavailable,
                                  std::string("open_window(Surface): ") + res.error().message,
                                  {.hint = "Pass a valid Surface, or use the Window-based open_window overload."});
        }
        // 以组装结果里的 Window 实值回填画布尺寸与标题（void，直接改写成员）。
        adopt_window_metrics(res.value());
        return Result<WindowId>{register_host(std::move(scene), std::move(res.value()), opts)};
    }

    /// @brief 请求关闭指定窗口：立即 `Window::close()`，`run()` 在下一次帧末回收宿主。
    /// @param id 目标窗口 id（未知 id 为 no-op）。
    auto close_window(WindowId id) const -> void;

    // ---- 退出策略与生命周期（specification/06-app-platform/02-application-scene-2.md §2.4）----

    /// @brief 设置退出策略（默认 `ExitPolicy::LastWindowClosed`：关掉最后一个窗口即退出）。
    /// 单窗口用法下三种策略行为一致（关掉唯一的窗口即退出），多窗口下才显现差异。
    /// @param p 新退出策略。
    auto set_exit_policy(ExitPolicy p) -> void { exit_policy_ = p; }
    /// @brief 当前退出策略。
    /// @return exit_policy_ 值。
    [[nodiscard]] auto exit_policy() const -> ExitPolicy { return exit_policy_; }

    /// @brief 主动退出帧循环（下一次循环判定生效；**任何**策略下均有效）。
    /// 与「关闭窗口」解耦：`ExplicitOnly` 策略下这是唯一的退出方式；
    /// 其他策略下用于在窗口仍开着时提前结束 `run()`。
    auto quit() -> void { quit_requested_ = true; }

    /// @brief 指定主窗口（默认：首个登记的宿主）。
    /// 主窗口决定 `scene()`/`focus()`/`window()` 的作用对象，并参与 `MainWindowClosed`
    /// 退出策略。指定不存在的 id 为 no-op（保持当前主窗口）。
    /// @param id 新主窗口 id。
    auto set_main_window(WindowId id) -> void;

    /// @brief 当前主窗口 id（无宿主时为 `AURORA_INVALID_WINDOW_ID`）。
    /// @return 主宿主的 id；main_host_ 为空时返回 `AURORA_INVALID_WINDOW_ID`。
    [[nodiscard]] auto main_window() const -> WindowId {
        return main_host_ != nullptr ? main_host_->id() : AURORA_INVALID_WINDOW_ID;
    }

    /// @brief 最近一次用户输入派发的目的窗口 id（活动窗口查询）。
    /// @details 语义是「最近一次用户输入派发的目的窗口」，**不等价于 OS 前台窗**——无头、
    ///         失焦两档下二者可以不同；本 API 只答「最近派发落在哪一扇」，不承诺 OS 聚焦
    ///         或前台态，也不预测「下一次事件会落到哪」。
    /// @return 最近记账的宿主 id；无记账记录时回落**存活**宿主（`main_host_` 优先，其次首个
    ///         登记的宿主）；只有 `hosts_` 为空才返回 `AURORA_INVALID_WINDOW_ID`。
    /// @note 记账范围为「用户输入意图类」事件：`KeyEvent`(Down)、`MouseEvent`(Press)、
    ///       `TouchEvent`(有活跃触点)、`ScrollEvent`、`TextInputEvent`、`SystemDropEvent`；
    ///       指针 Move / Release 与窗口生命周期回调不记账——否则鼠标悬停即翻转活动窗。
    /// @note 单窗口下本值与 `main_window()` 恒等；被回收的宿主不会被返回（`reap_closed`
    ///       清掉指向它的记账），窗口关闭回调窗口期内仍有存活宿主时不为无效 id。
    [[nodiscard]] auto active_window() const -> WindowId {
        if (last_dispatch_ != nullptr) {
            return last_dispatch_->id();
        }
        if (hosts_.empty()) {
            return AURORA_INVALID_WINDOW_ID;
        }
        return (main_host_ != nullptr ? main_host_ : hosts_.front().get())->id();
    }

    /// @brief 注册窗口关闭回调：宿主被帧末回收**之后**触发一次，参数为被关闭窗口 id。
    /// 供上层释放与该窗口绑定的外部资源（不要在此回调内再关闭其他窗口）。
    /// 与 `set_on_close_requested` 的分工：本回调在回收**之后**，只能事后清理；可否决的
    /// 拦截点在 `set_on_close_requested`。
    /// @param cb 关闭回调（参数为被关闭窗口 id）；置空可注销。
    auto set_on_window_closed(std::function<void(WindowId)> cb) -> void { on_window_closed_ = std::move(cb); }

    /// @brief 注册窗口关闭闸门（可否决）：每扇窗口每次关闭请求的**抬沿**询问一次。
    ///
    /// 调用点：`step_frame` 内 `on_frame_()` 之后、`tick_all()` 之前（晚于 `pump_all_once`
    /// 保证本帧后端置位已可见；早于 `render_all` 保证应用在回调里开的确认浮层当帧上屏；
    /// 早于 `reap_closed` 保证被否宿主不进回收步、不写几何快照）。
    /// 返回 `false` 即撤销本次关闭：清记账位与后端旗标，窗口当帧继续渲染。
    ///
    /// 闸门是**同步布尔判定**，不是「弹框等用户」的地方——回调只许快、不许阻塞、不许抛
    /// （CODING_STANDARDS §4.1）。正确模式：回调返回 `false` 撤销 → 应用自挂确认浮层 →
    /// 用户确认后调 `close_window()`（`Programmatic` 源直接放行）。
    /// 回调抛异常按**放行**处理并记 ERROR（fail-open，绝不穿出 `step_frame`）。
    /// @param cb 闸门回调：`true` = 放行（当帧帧末回收），`false` = 撤销本次关闭；置空注销。
    /// @note Thread: main-thread only
    auto set_on_close_requested(std::function<bool(WindowId, CloseRequestSource)> cb) -> void {
        on_close_requested_ = std::move(cb);
    }

    // ---- 跨窗通信与几何持久化（specification/06-app-platform/02-application-scene-2.md §2.4）----

    /// @brief 跨窗口事件总线：类型化广播 / 点对点通知，主线程同步扇出。
    /// 共享状态可把同一 `State<S>` 句柄按值传给多个窗口；本总线只承载「一次性通知 / 命令」。
    /// @return 总线引用（生命周期同 Application）。
    [[nodiscard]] auto bus() -> WindowEventBus & { return bus_; }

    /// @brief 指定窗口几何持久化存储（`Preferences`）。
    /// 指定后，带 `WindowOptions::persist_id` 的窗口在**关闭时自动保存**几何、**打开时自动恢复**；
    /// 存储的几何不可用（显示器被拔除 / 完全落在屏幕外 / 尺寸非正）时回退默认布局并 WARN。
    ///
    /// 由于主窗口在 `Application` 构造期即已登记（彼时无法先设置存储），本方法会对**调用前
    /// 已登记**的窗口补做一次几何恢复——因此 `Application app{...}; app.set_window_geometry_store(&prefs);`
    /// 这种常见写法同样能恢复主窗口几何。
    ///
    /// 落盘时机由调用方决定（`Preferences::flush()`），本类不做隐式 I/O。
    /// @param prefs 偏好存储裸指针（nullptr = 取消持久化）；生命周期由调用方保证长于本应用。
    auto set_window_geometry_store(preferences::Preferences *prefs) -> void;
    /// @brief 当前几何持久化存储（未指定时为 nullptr）。
    /// @return geometry_store_ 裸指针。
    [[nodiscard]] auto window_geometry_store() const -> preferences::Preferences * { return geometry_store_; }

    /// @brief 按 id 取窗口宿主（未找到返回 nullptr）。
    /// @param id 目标窗口 id。
    /// @return 对应宿主指针（生命周期随 Application）；未找到为 nullptr。
    [[nodiscard]] auto window_host(WindowId id) const -> WindowHost *;
    /// @brief 全部窗口宿主（按登记顺序，含主窗口）。
    /// @return 宿主指针列表（顺序同登记序）。
    [[nodiscard]] auto windows() const -> std::vector<WindowHost *>;
    /// @brief 当前登记的窗口数。
    /// @return 宿主数量（hosts_.size()）。
    [[nodiscard]] auto window_count() const -> std::size_t { return hosts_.size(); }

    /// @brief 主窗口的 UI 场景（既有单窗口访问器语义的作用端）。
    /// @return 主宿主的 Scene 引用；帧末回收恒保留最后一个宿主，主宿主不会失效。
    [[nodiscard]] auto scene() const -> Scene & { return main_host_->scene(); }

    /// @brief 焦点管理器（键盘导航 / 焦点派发）——**主窗口**的焦点序。
    /// 多窗口下焦点不跨窗口：其他窗口请用 `window_host(id)->focus()`。
    /// @return 主宿主的 FocusManager 引用。
    [[nodiscard]] auto focus() const -> FocusManager & { return main_host_->focus(); }

    /// @brief 主窗口的后端 `Window`（可能为 nullptr，如后端创建失败或无头构造）。
    /// @return 后端 Window 裸指针（可空）。
    [[nodiscard]] auto window() const -> Window * { return main_host_->window(); }

    /// @brief 帧动画管理器：每帧由 run() 按 dt 驱动，供上层注册 AnimationController。
    /// @return 应用级共享 Animator 引用。
    [[nodiscard]] auto animator() -> Animator & { return anim_; }

    /// @brief 定时任务调度器：每帧由 run() 按 dt 驱动，供 `set_timeout`/`set_interval` 与组件级 `Timer` 使用。
    /// @return 应用级共享 Scheduler 引用。
    [[nodiscard]] auto scheduler() -> Scheduler & { return sched_; }

    /// @brief 应用级默认音频上下文（**惰性创建**，首次调用时构造并启动内置设备后端）。
    /// 内置后端未编译（`AURORA_ENABLE_AUDIO=OFF`）或设备启动失败时自动进入静默模式：
    /// 图照常运转、样本消费后丢弃（`AudioContext::device_state()==Silent`），调用方无需分支。
    /// 典型接线：`player.set_audio_context(app.audio_shared());`（见 `VideoPlayer`）。
    /// @note Thread: main-thread only（图变更走命令环，渲染在设备线程或 render_block）
    /// @return 默认音频上下文引用（首次调用时惰性创建并持有）。
    auto audio() -> AudioContext &;
    /// @brief 默认音频上下文的 shared_ptr 形态（同源惰性创建；传给 `VideoPlayer::set_audio_context`）。
    /// @return 与 `audio()` 同源的 shared_ptr 引用（调用时已确保非空）。
    auto audio_shared() -> const std::shared_ptr<AudioContext> &;

    /// @brief 快捷键注册表：在键盘事件派发到焦点控件前优先匹配（specification/06-app-platform/08-platform-shell-3.md
    /// §8.4）。 用法：`app.shortcuts().add(KeyCombo{ModifierKey::Control, KeyCode::O}, []{ open(); })`。 申报的
    /// `Control` 位按**平台主修饰键**读：Windows / Linux 上就是 Ctrl，macOS 上 ⌘ 与 Ctrl 同解 （折算见 `event/event.h`
    /// 的 `fold_primary_modifier`）；OS 级热键不走这层折算，见 `os_hotkeys()`。
    /// @return 应用级快捷键注册表引用。
    [[nodiscard]] auto shortcuts() -> ShortcutRegistry & { return shortcuts_; }

    /// @brief 命令注册表：快捷键、菜单与命令面板的统一真源（specification/06-app-platform/08-platform-shell-3.md
    /// §8.4）。 用法：注册命令后经 `app.commands().bind_shortcuts(app.shortcuts())` 接入默认快捷键；
    /// 菜单与命令面板分别经 `to_menu_items()` / `CommandPalette` 消费同一份命令。
    /// @return 应用级命令注册表引用。
    [[nodiscard]] auto commands() -> CommandRegistry & { return commands_; }

    /// @brief OS 级全局热键注册表：**应用无焦点时也触发**（specification/06-app-platform/08-platform-shell-4.md
    /// §8.6）。 用法：`app.os_hotkeys().add(KeyCombo{ModifierKey::Control | ModifierKey::Alt, KeyCode::O}, []{ ... });`
    /// 与 `shortcuts()` 的分工：后者是应用内快捷键（需窗口有焦点、经键盘派发命中），本注册表走
    /// OS 接口，焦点在别的进程里同样生效。平台无后端（Wayland / GLFW / macOS）时 `enabled()` 为 false。
    /// 命中不在消息泵内同步回调，而是排队到帧循环排空（`drain_pending()`，`step_frame()` 每帧调用）。
    /// @return 应用级全局热键注册表引用。
    [[nodiscard]] auto os_hotkeys() -> OsHotkeyRegistry & { return os_hotkeys_; }

    /// @brief 发送一条系统通知（Win32 托盘气球 / Linux XDG 桌面通知 / Headless 记录）。
    /// @param notification 通知内容（`title` / `body` / `tag` / `urgency` / `timeout_ms`）。
    /// @return 成功为 `Ok`；本平台无可用后端或投递失败为 `NotificationPostFailed`。
    static auto notify(const Notification &notification) -> Result<void> {
        return NotificationCenter::notify(notification);
    }

    /// @brief 注册通知被用户点击（激活）时的回调。
    /// @param callback 回调；形参是被点击通知的 `tag`。传空回调即注销。
    static auto set_on_notification_activated(std::function<void(std::string tag)> callback) -> void {
        NotificationCenter::set_on_notification_activated(std::move(callback));
    }

    /// @brief 设置每帧回调（在 present_root 之前调用），用于注入自定义每帧逻辑
    ///        （如把共享状态写入状态驱动的标签）。默认为空。
    /// @param cb 每帧回调；置空恢复默认（每帧不执行回调）。
    auto set_on_frame(std::function<void()> cb) -> void { on_frame_ = std::move(cb); }

    /// @brief 设置 HUD 叠加层（分层 HUD），作用于**主窗口**。
    /// 转发给组合的后端 `Window`；叠加层独立于 widget 树渲染，详见 `Window::set_overlay`。
    /// `PerfOverlay` 会被自动绑定到主窗口的帧统计实例（多窗口下不读混合数据）。
    /// 其他窗口请显式绑定：`app.window_host(id)->window()->set_overlay(std::make_shared<au::PerfOverlay>()->bind_frame_stats(&app.window_host(id)->frame_stats()))`。
    /// @param overlay 叠加层控件（所有权交予主窗口 `Window` 的 HUD 层；无主窗口时为 no-op）。
    auto set_overlay(std::shared_ptr<Widget> overlay) const -> void {
        if (main_host_ == nullptr || main_host_->window() == nullptr) {
            return;  // 无头构造：无窗口可挂叠加层
        }
        // 叠加层的数据源跟随其所在窗口：分层 HUD 由该窗口离屏缓冲 2Hz 重绘并合成。
        if (auto *po = dynamic_cast<PerfOverlay *>(overlay.get())) {
            po->bind_frame_stats(&main_host_->frame_stats());
        }
        main_host_->window()->set_overlay(std::move(overlay));
    }

    /// @brief 当前窗口可见性状态（响应式：在 `effect` 回调内读取可自动订阅刷新）。
    /// 取值见 `WindowState`：Visible（前台激活）/ Occluded（失焦被遮挡）/ Hidden（最小化）。
    /// @return 只读值句柄（读取当前可见性；effect 内读自动订阅）。
    [[nodiscard]] auto window_state() const -> ReadOnlyState<WindowState> { return window_state_; }
    /// @brief 当前窗口几何态（响应式：在 `effect` 回调内读取可自动订阅刷新）。
    /// 取值见 `WindowMode`：Normal / Maximized / Minimized / FullScreen。
    /// @return 只读值句柄（读取当前几何态）。
    [[nodiscard]] auto window_mode() const -> ReadOnlyState<WindowMode> { return window_mode_; }

    /// @brief 注册窗口可见性状态命令式回调（与 `window_state()` 响应式订阅并存）。
    /// @param cb 可见性变化回调（仅在状态实际转移时触发）。
    auto set_on_window_state(std::function<void(WindowState)> cb) -> void { on_window_state_ = std::move(cb); }
    /// @brief 注册窗口几何态命令式回调（与 `window_mode()` 响应式订阅并存）。
    /// @param cb 几何态变化回调（仅在状态实际转移时触发）。
    auto set_on_window_mode(std::function<void(WindowMode)> cb) -> void { on_window_mode_ = std::move(cb); }

    /// @brief OS 明暗偏好的应用级当前档（响应式：在 `effect` 回调内读取可自动订阅刷新）。
    ///
    /// 与 `window_state()` / `window_mode()` 的**关键差别是聚合范围**：那两枚只投影主窗口，
    /// 本 State 聚合**全部宿主**上报的同一次系统切换（进程级事实只有一个真值源），同值不重复通知。
    /// 取值为 OS **原值**（含 `Unspecified`）——框架不替应用回落明/暗，「系统不表态回哪一档」是应用策略。
    ///
    /// 未调用 `refresh_os_color_scheme()` 且系统尚未上报过变化时读 `Unspecified`：构造期不隐式读
    /// 注册表（与 `platform()` 的「显式查询、跳过探测」同口径）。运行期跟随无需轮询——Win32 后端
    /// 在 `WM_SETTINGCHANGE` 里重读偏好并逐宿主上报，应用级在此去重成一次通知。
    /// @return 只读值句柄（读取当前 OS 档；effect 内读自动订阅）。
    [[nodiscard]] auto os_color_scheme_state() const -> ReadOnlyState<ColorScheme> { return os_scheme_state_; }

    /// @brief 注册 OS 明暗偏好变化的命令式回调（与 `os_color_scheme_state()` 响应式订阅并存）。
    /// 只在**值实际变化**时触发（跨宿主、同值重复上报均去重），参数为 OS 原值。
    /// @param cb OS 档变化回调；置空注销。
    /// @note Thread: 回调在主线程（平台消息泵线程）被调，不在后端工作线程上触发。
    auto set_on_os_color_scheme(std::function<void(ColorScheme)> cb) -> void { on_os_color_scheme_ = std::move(cb); }

    /// @brief 显式 seed：现读一次系统明暗偏好并写入应用级 State。
    ///
    /// 幂等——与当前值相等时不产生通知；仅在值变化时更新 State 并触发 `set_on_os_color_scheme`
    /// 的回调。供启动期解算当前档（消费者不必等第一扇窗上报），运行期跟随仍由后端上报驱动。
    /// @note Side-effects: 读注册表 / 配置文件（与自由函数 `aurora::os_color_scheme()` 同款副作用）。
    /// @note Thread: main-thread only
    /// @note 平台无探测能力或探测失败时返回 `Unspecified`（不回落明/暗，与 State 口径一致）。
    auto refresh_os_color_scheme() -> void;

    /// @brief 显式重读 OS 无障碍偏好（高对比 / 减弱动效 / 字号缩放）并写进进程级单例。
    ///
    /// 正常路径不需要调用：首个真实窗口建立时 `create_window` 已播种一次，之后 Win32
    /// （`WM_SETTINGCHANGE`）与 macOS（`NSWorkspace` 通知）各自推送。**Linux 是个例外**——那里没有
    /// 与 `WM_SETTINGCHANGE` 对等的广播，`refresh_os_accessibility_settings()` 是系统开关变化后
    /// 让界面跟上的唯一手段（可由应用在自己的设置页收尾、或定时器里调）。
    ///
    /// 幂等：与当前单例逐位相同即不写（也不触发任何标脏——各窗的差量比对见
    /// `Window::sync_accessibility_fold()`）。与 `refresh_os_color_scheme()` 的差别是它写的是
    /// **进程级单例**而不是应用级 State：无障碍三档本来就是进程级输入，没有 per-app 聚合口径。
    /// @note Side-effects: 读系统设置（Win32 三次系统调用 / macOS 两次 ObjC 消息 / Linux 一次
    ///       配置文件读）。
    /// @note Thread: main-thread only
    auto refresh_os_accessibility_settings() -> void;

    /// @brief 设置运行时严格模式（specification/01-core.md §4.3 / CI 门禁）。
    /// `run()` 期间套用到线程级开关；默认 Off。
    /// @param m 严格模式值（run() / render_to_png() 期间生效）。
    auto set_strict_mode(StrictMode m) -> void { strict_ = m; }

    /// @brief 当前严格模式（App 上下文）。
    /// @return strict_ 值。
    [[nodiscard]] auto strict_mode() const -> StrictMode { return strict_; }

    /// @brief 运行**统一帧循环**：每帧 pump 事件（→ 各宿主派发）→ 渲染全部窗口 → tick，
    /// 直到所有窗口请求关闭或达到 `max_frames`（<0 表示无限）。
    /// 多窗口下的每帧顺序（specification/06-app-platform/02-application-scene-2.md §2.4）：
    ///   1. `drain_posted()` —— 先执行后台回投的主线程工作（可能标脏，当帧即可刷新）；
    ///   2. `pump_all_once()` —— 抽干平台事件（共享队列后端只 pump 一次，见 `Surface::pumps_thread_queue`）；
    ///   3. `on_frame_()` 回调 + 关闭闸门询问步（`poll_close_requests()`，可否决）
    ///      + 各宿主手势 `tick()`；
    ///   4. `anim_.tick(dt)` / `sched_.tick(dt)` —— **应用级共享**，每帧只推进一次；
    ///   5. 逐宿主 `render_frame(dt)` —— 各窗口独立脏区决策与上屏；
    ///   6. `reap_closed()` —— 帧末统一回收已关闭窗口（不在迭代中销毁宿主）；
    ///   7. `pump_deferred_work()` —— 帧尾兜底推进「无后台线程」的工作：排空 deferred 线程池队列、
    ///      扫描 `with_timeout` 到期看守。**必须挂在这里而非上屏路径**：空闲帧被脏区决策整段跳过
    ///      就没有 `present()`，挂上去等于饿死（同 `wasm_aria` 自驱拍的教训）；
    ///   8. `wait_once()` —— 取各宿主等待时长与最近看守期限的**最小值**后只等待一次。
    ///
    /// 事件驱动帧节流：命令行末经 `compute_wait_timeout` 决策下次唤醒——有脏区/动画时按帧预算
    /// （`WindowOptions::max_fps`）节流；完全空闲时阻塞等待事件或最近定时任务到期（静态界面 CPU
    /// 趋近 0）；`power_saving=false` 退回旧忙轮询。同时安装主线程投递器：`au::async` 的 then
    /// 回调经队列回投主线程，并 `request_wake` 唤醒睡眠中的帧循环（无运行循环时行为不变）。
    ///
    /// **WASM（浏览器）构建**：主线程不可阻塞，`run()` 仅注册 rAF 回调即返回——步骤 1–8 由
    /// `raf_tick` 每个 vsync 帧执行一次（帧节拍由浏览器承担，不调 `wait_once`），退出条件
    /// （`should_exit` / `max_frames` 预算）满足时执行收尾原语并停止循环；rAF 不可用时
    /// （非浏览器宿主）回退同步循环并 ERROR 日志申报。`Application` 实体须活过所有 rAF 回调
    /// （`au::App().run()` 路径已按页面生命周期堆持；手工栈对象须自行保证，见 `raf_owner_` 守卫）。
    AURORA_MAIN_THREAD auto run() -> void {
        if (!has_renderable_window()) {
            AURORA_LOG_WARN(
                "app",
                "run() has no available Window backend; use Application(Scene, unique_ptr<Window>) (Window provided by "
                "produced by au::create_window(XxxOptions)) or Application(Scene, unique_ptr<Surface>).");
            return;
        }
        loop_begin();
#ifdef AURORA_PLATFORM_WASM
        // 宿主有 requestAnimationFrame 才移交帧环（裸 Node 等无 DOM 宿主没有——loop 变体在本
        // Emscripten 版本返回 void 且无失败码，可用性只能前置探测，不能事后判）。
        // EM_JS/EM_ASM 体是 JavaScript：clang-format 按 C++ 解析会拆坏 === / => / 实参括号，故整块不排版。
        // clang-format off
        if (MAIN_THREAD_EM_ASM_INT(({ return typeof requestAnimationFrame === "function" ? 1 : 0; })) != 0) {
            emscripten_request_animation_frame_loop(&Application::raf_tick, this);
            return;  // 帧循环移交浏览器事件环；收尾在末帧 raf_tick 内完成
        }
        // clang-format on
        AURORA_LOG_ERROR("app", "run(): requestAnimationFrame unavailable; falling back to blocking loop");
#endif
        while (!should_exit()) {
            const auto frame_start = step_frame();
            if (!frame_budget_left()) {
                break;
            }
            wait_once(frame_start);
        }
        loop_end();
    }

    /// @brief 嵌套模态帧循环（自绘文件 / 目录选择器的执行模型，specification/06-app-platform.md
    ///        §8 文件 / 目录选择器）：入口保存进程级单例（`Scheduler::current` /
    ///        `Animator::current` / `Task<bool>` 主回投器 / `current_focus_manager` / 线程级严格模式
    ///        / 帧循环所属应用登记）并安装本应用的上下文，出口原样还原——模态期新建的定时器 /
    ///        动画 / 回投归本应用，退出后外层（另一个 Application、TestController 或无）看到的口径
    ///        与入口逐项相等，不会把外层 FrameStats / Scheduler 置空成「半身不遂」。
    ///
    /// 循环每帧推进 `step_frame()`（完整帧序：pump → on_frame_ → 关闭闸门 → tick → render →
    /// reap → deferred → 等待），直到 `done()` 为真、宿主全部请求关闭或帧预算耗尽。模态期间
    /// 宿主自己的关闭请求照常进入关闭闸门；派发不记账（`detail::modal_dispatch_suppressed()`
    /// 为真，供活动窗口记账点跳过嵌套循环里的点击）。
    ///
    /// 执行模型：同步阻塞到用户作答（Qt `QFileDialog::exec()` 同口径）；**允许一枚选择器叠在
    /// 另一枚的内层打开**（选择器 A 的确认回调内再开 B，结果各走实例局部变量、不经全局钩子），
    /// 第三层即 WARN 拒绝并回空——不死锁、不半身不遂。
    /// @param done 每帧末轮询的完成判据：返回 true 即退出模态（由选择器的确认 / Cancel 置位）。
    /// @note Thread: main-thread only
    /// @note Side-effects: drives frames (nested loop), installs process-level singletons
    /// @note Rebuildable: no
    auto run_modal(const std::function<bool()> &done) -> void;

    /// @brief 渲染当前场景到 PNG。运行期同样套用严格模式（specification/01-core.md §4.3 / CI 门禁），
    ///        使无窗口后端（HeadlessSurface）的离屏渲染也能触发严格失败。
    /// @param path 输出 PNG 文件路径（C 字符串）。
    /// @return 透传 Scene::render_to_png 的结果（尺寸取回填后的 width_/height_）。
    [[nodiscard]] auto render_to_png(const char *path) const -> Result<bool> {
        const StrictMode prev_strict = aurora::strict_mode();
        aurora::set_strict_mode(strict_);
        Result<bool> r = scene().render_to_png(path, width_, height_);
        aurora::set_strict_mode(prev_strict);
        return r;
    }

    /// @brief 在坐标 (x,y) 处命中测试并派发指针按下事件（同步回调，ARCHITECTURE.md §3.1）。
    /// 经 `EventDispatcher` 路径触发 `on_pointer_event`（Button::on_click 与 Clickable 回调）。
    /// @param x 命中点的窗口逻辑坐标 X。
    /// @param y 命中点的窗口逻辑坐标 Y。
    auto dispatch_click(float x, float y) const -> void;

    /// @brief 派发任意指针动作（Press/Release/Move），用于拖拽与长按手势。
    /// 例：拖拽 = 依次 `dispatchPointer(x,y,Press)` → 多次 `Move` → `Release`。
    /// @param x 窗口逻辑坐标 X。
    /// @param y 窗口逻辑坐标 Y。
    /// @param action 指针动作（Press/Release/Move）。
    auto dispatch_pointer(float x, float y, MouseAction action) const -> void;

    /// @brief 驱动手势计时（长按阈值检测）；应在每帧或每次派发后调用一次。
    auto tick() const -> void;

    /// @brief 同步派发键盘事件（Tab/Shift+Tab 触发焦点移动，否则派发到焦点 widget）。
    /// @param e 键盘事件。
    /// @return 是否被消费：应用级快捷键命中即为 true，否则取焦点树派发结果；无主宿主时 false。
    auto dispatch_key(const KeyEvent &e) const -> bool;

    /// @brief 同步派发文本输入事件到焦点 widget。
    /// @param e 文本输入事件。
    /// @return 是否被焦点控件消费（无主宿主时 false）。
    auto dispatch_text(TextInputEvent e) const -> bool;

    /// @brief 同步派发多点触控事件（按 pointer id 做指针捕获与并发路由，ARCHITECTURE.md §3.1）。
    /// 派发器对每个触点：① 把完整 `TouchEvent` 交给命中链（`touch()` 原始流 / `PinchRecognizer`）；
    /// ② 合成对应 `MouseEvent`（携带 `pointer_id`）驱动 `Draggable`/`LongPress`/`Clickable`。
    /// @param e 触控事件（含全部触点）。
    auto dispatch_touch(const TouchEvent &e) const -> void;

    /// @brief 同步派发系统拖放事件到命中控件（四态统一程序化入口）。
    /// 经 `EventDispatcher` 路径触发 `on_system_drop`（specification/06-app-platform/08-platform-shell.md §8 平台
    /// Shell）。
    /// @param e 待派发的系统拖放事件（阶段由调用方给定；坐标为整幅表面逻辑坐标）。
    auto dispatch_system_drop(SystemDropEvent &e) const -> void {
        if (main_host_ == nullptr) {
            return;
        }
        record_dispatch(main_host_);  // SystemDropEvent 属记账范围（见 `active_window()`）
        main_host_->dispatch_system_drop(e);
    }

  private:
    /// @brief 记录一次派发的来源窗口（`active_window()` 的记账入口，O(1) 指针赋值）。
    /// @details 调用方负责先按记账范围（用户输入意图类事件）过滤；本函数只处理两件事：
    ///         空宿主不记账、模态选择器运行期内的派发不记账（否则选择器自身的输入会把
    ///         活动窗翻到选择器宿主）。
    /// @param host 本次派发的目的宿主（空指针 = 无目的窗口，不记账）。
    auto record_dispatch(WindowHost *host) const -> void;
    // ---- 宿主登记 ----

    /// @brief 以 `Window` 实值为准回填画布尺寸/标题（`Window` 为空则保持传入值）。
    /// 与既有语义一致：调用方给的 `opts` 只是期望值，真实后端会按 DPI/窗口装饰调整实际尺寸，
    /// 故以 `Window::size()` 为准（无头宿主无 Window，保留调用方给定值）。
    /// @param window 后端 Window 引用（可空）。
    auto adopt_window_metrics(const std::unique_ptr<Window> &window) -> void {
        if (!window) {
            return;
        }
        width_ = static_cast<int>(window->size().width);
        height_ = static_cast<int>(window->size().height);
        opts_.size = window->size();
        opts_.title = window->title();
    }

    /// @brief 登记窗口宿主：创建 `WindowHost`、接线后端通道、安装应用级快捷键前置、指定主窗口。
    /// 所有构造与 `open_window` 共用，避免重复接线。
    /// @param scene 该窗口的 UI 树（所有权移入宿主）。
    /// @param window 预组装的后端 Window（可空 = 无头宿主）。
    /// @param opts 窗口选项（role/persist_id/帧预算等）。
    /// @return 新分配并登记的窗口 id。
    [[nodiscard]] auto register_host(Scene scene, std::unique_ptr<Window> window, const WindowOptions &opts)
        -> WindowId;

    // ---- 帧循环步骤 ----

    /// @brief 是否至少存在一个「有 Window 且未请求关闭」的宿主（`run()` 的启动判据）。
    /// @return 有可渲染宿主为 true。
    [[nodiscard]] auto has_renderable_window() const -> bool;

    /// @brief 退出判据：所有有 Window 的宿主均已请求关闭（单窗口 ≡ 历史 `should_close` 语义）。
    /// @return 满足退出条件为 true。
    [[nodiscard]] auto should_exit() const -> bool;

    /// @brief pump 全部窗口的原生事件；**共享队列后端只 pump 一次**（见 `Surface::pumps_thread_queue`）。
    auto pump_all_once() const -> void;

    /// @brief 逐宿主推进手势计时（长按等阈值检测）。
    auto tick_all() const -> void;

    /// @brief 逐宿主渲染一帧（`Window::present_root` + 本窗口帧统计）。
    /// @param dt 帧间隔（秒），供各宿主 `render_frame` 记录 FPS。
    auto render_all(double dt) const -> void;

    /// @brief 帧末回收已关闭窗口：**保留最后一个宿主**，使 `scene()`/`window()` 访问器始终有效。
    /// 回收必须在帧末而非事件派发栈内：宿主析构会连带销毁 UI 树，而此时回调栈上可能仍持有控件引用。
    auto reap_closed() -> void;

    /// @brief 帧内关闭闸门询问步（见 `set_on_close_requested`）：先做策略连带置位，
    ///        再对本帧新抬起的关闭请求逐宿询问闸门（边沿闩，一次一问），被否则撤销。
    ///
    /// 无闸门回调时本步的净效果与历史行为逐位等价：连带置位不受回调判据控制，仅「询问」受控。
    auto poll_close_requests() -> void;
    /// @brief 询问闸门并处理异常（fail-open：抛异常按放行处理，绝不穿出 `step_frame`）。
    /// @param h 目标宿主（提供窗口 id 与关闭来源）。
    /// @return true = 放行；false = 撤销本次关闭。
    [[nodiscard]] auto ask_close_gate(const WindowHost &h) const -> bool;

    /// @brief 帧末统一阻塞等待一次（取各宿主等待时长的最小值）。
    /// @param frame_start 本帧起始时刻（`step_frame` 返回值），用于帧预算扣除。
    auto wait_once(const std::chrono::steady_clock::time_point &frame_start) -> void;

    /// @brief 首个持有 Window 的宿主（无则 nullptr）。
    /// @return 宿主指针或 nullptr。
    [[nodiscard]] auto first_window_host() const -> WindowHost *;

    /// @brief 持有 Window 的宿主数。
    /// @return 有后端窗口的宿主数量（无头宿主不计）。
    [[nodiscard]] auto count_window_hosts() const -> std::size_t;

    /// @brief 跨线程唤醒：对每个持有 Window 的宿主请求唤醒（无论它是否是当前等待方）。
    auto request_wake_all() const -> void;

    /// @brief 对单个宿主尝试几何恢复（无存储/无持久化键/无窗口/几何不可用时为 no-op）。
    /// @param host 目标宿主引用。
    /// @param persist_id 该宿主的几何持久化键（`WindowOptions::persist_id`）。
    auto restore_geometry_for(WindowHost &host, const std::string &persist_id) const -> void;

    // ---- 窗口级状态聚合 ----

    /// @brief 窗口可见性状态变化时聚合为响应式 State 并触发回调。
    /// 仅在实际状态发生转移（与已知态不同）时更新，避免重复事件刷屏；宿主已同步其 `Window` 快照。
    /// @param s 后端上报的新可见性状态。
    auto on_window_state_changed(WindowState s) -> void {
        if (s == window_state_.get()) {
            return;
        }
        window_state_.set(s);
        if (on_window_state_) {
            on_window_state_(s);
        }
    }

    /// @brief 窗口几何态变化时聚合为响应式 State 并触发回调（语义同 `on_window_state_changed`）。
    /// @param m 后端上报的新几何态。
    auto on_window_mode_changed(WindowMode m) -> void {
        if (m == window_mode_.get()) {
            return;
        }
        window_mode_.set(m);
        if (on_window_mode_) {
            on_window_mode_(m);
        }
    }

    /// @brief OS 明暗偏好变化时聚合为应用级响应式 State 并触发命令式回调。
    ///
    /// 与 `on_window_state_changed` 同款的**先比后设**：`State::set` 对相等值照样发信号，去重只能
    /// 在转发处做。本函数由**每个宿主**的上报表调用（非只主窗），故 N 扇窗各收一次同值切换时，
    /// 第一次数值不等 ⇒ 更新 + 通知，其余次数值已相等 ⇒ 静默——跨宿主聚合的去重由此而来，
    /// 无需额外记账。
    /// @param s 后端上报的 OS 档位原值（含 `Unspecified`，不回落）。
    auto on_os_color_scheme_changed(ColorScheme s) -> void {
        if (s == os_scheme_state_.get()) {
            return;
        }
        os_scheme_state_.set(s);
        if (on_os_color_scheme_) {
            on_os_color_scheme_(s);
        }
    }

    /// @brief 排水进程级唯一队列（主线程，每帧开头/收尾调用）。
    auto drain_posted() -> void {
        for (auto &fn : MainQueue::take_batch()) {
            if (fn) {
                fn();
            }
        }
    }

    // ---- 帧循环驱动原语（同步 while 与 WASM rAF 回调共用；`run()` 文档注释为帧序契约）----

    /// @brief 帧循环所属应用登记口（`loop_begin` / `loop_end` 配对调用）。
    /// 定义在 application.cpp：内部头 `aurora/app/detail/file_picker.h` 的
    /// `current_application_slot()` 写入口——公共头不依赖 src/ 内部路径。
    /// @param app 本次帧循环所属的应用（nullptr = 摘除登记）。
    static auto set_loop_application(Application *app) -> void;

    /// @brief 循环起手：严格模式、Scheduler 当前指针、主线程回投值班租约、时间基准与帧计数复位。
    auto loop_begin() -> void {
        prev_strict_ = aurora::strict_mode();
        aurora::set_strict_mode(strict_);
        loop_last_ = std::chrono::steady_clock::now();
        loop_frames_ = 0;
        Scheduler::set_current(&sched_);
        // 帧循环所属应用登记：自绘选择器三入口据此判「有无 Application 上下文」
        // （无上下文即等价非交互：WARN 回空，不挂入）。配对摘除见 loop_end。
        set_loop_application(this);
        // 跨线程回投：领取进程级唯一队列的值班租约——后台线程的 then 回调入队 + 唤醒睡眠中的
        // 主循环，下一帧开头在主线程排水执行（兼具线程安全与不丢唤醒）。多窗口下须唤醒**全部**
        // 窗口的等待通道——任一窗口睡在自己的 Surface 上都可能延迟回投的执行。
        // 租约领取失败 = 并发 run（进程已允许多实例、只允一个 run）：硬失败，杜绝两个循环抢同一队列。
        duty_ = MainQueue::on_duty([this] { request_wake_all(); });
        if (!duty_.has_value()) {
            on_strict_failure("Application::loop_begin: another main loop is already on duty (concurrent run)");
        }
#ifdef AURORA_PLATFORM_WASM
        raf_owner_ = this;  // rAF 蹦床守卫：只有持有循环的应用实例可被推进
#endif
    }

    /// @brief 推进恰好一帧（步骤 1–8），返回「帧起始时刻」供 `wait_once` 做帧预算核算。
    /// @return 本帧起始时刻（steady_clock::now() 在帧首的取值）。
    auto step_frame() -> std::chrono::steady_clock::time_point {
        const auto now = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(now - loop_last_).count();
        loop_last_ = now;
        drain_posted();
        pump_all_once();
        // 热键命中与通知激活都在帧内排空，不在平台消息泵里同步回调：回调可能重建页面 /
        // 触发重排，在消息泵内重入会把布局与绘制切到半途的状态。抽完平台事件后排空，
        // 保证本帧命中的热键当帧就生效（与 on_frame_ 同一时点语义）。
        static_cast<void>(os_hotkeys_.drain_pending());
        NotificationCenter::pump_events();
        // 系统拖放的异步结果（终结回调 / 在途读取）同在此排空：不在平台消息泵内同步回调，
        // 宿主不排空 ⇒ 回调不到（不谎报）。与通知激活、热键命中同一时点语义。
        system_drag::pump_reads();
        if (on_frame_) {
            on_frame_();
        }
        // 关闭闸门询问步：**必须**排在 on_frame_ 之后——应用最典型的写法是在 on_frame_ 里
        // 调 close_window()，排在之前会让该关闭当帧直接进 reap_closed、永远不过闸。
        poll_close_requests();
        tick_all();
        anim_.tick(dt);
        sched_.tick(dt);  // 定时任务随帧推进（在 present 前触发，当帧 UI 即可刷新）
        render_all(dt);
        reap_closed();  // 帧末收割：不在事件派发栈内销毁宿主，避免回调打到半死对象
        pump_deferred_work();
        ++loop_frames_;
        return now;
    }

    /// @brief 步骤 7：帧尾推进「无后台线程」的 deferred 工作——线程池排空 + 超时看守扫描。
    /// 两步同处一个安全点，因为二者是同一约束的两半：deferred 池（无 pthreads 构建，或宿主显式
    /// `force_deferred`）下任务只在被泵时才跑，`with_timeout` 也因此不能是睡在任务里的看守。
    /// 排空在前、扫描在后：本帧来得及跑完的任务先出结果，看守只对确实没跑完的改道。
    /// 非 deferred 构建下 `pump()` 立即返回 0、看守表恒空，本步等价 no-op（不为浏览器单开分支）。
    static auto pump_deferred_work() -> void {
        static_cast<void>(ThreadPool::default_pool().pump());  // 预算 = 进入时已入队任务，续命任务留下帧
        static_cast<void>(detail::sweep_due_timeouts(std::chrono::steady_clock::now()));
    }

    /// @brief `max_frames` 帧预算是否仍有剩余（`<= 0` = 不限帧）。
    /// @return 可继续跑帧为 true。
    [[nodiscard]] auto frame_budget_left() const -> bool {
        return opts_.max_frames <= 0 || loop_frames_ < opts_.max_frames;
    }

    /// @brief 循环收尾：还值班租约 → 开打烊窗口把残留回投排尽（仍在主线程）→ 关窗 → 清当前指针 → 还原严格模式。
    ///        rAF 末帧同样走此处，退出后回到「无值班的发起即硬失败」的默认行为。
    auto loop_end() -> void {
#ifdef AURORA_PLATFORM_WASM
        if (raf_owner_ == this) {
            raf_owner_ = nullptr;
        }
#endif
        // 时序纪律（见 core/main_queue.h）：先还租约（epoch→0），此后一切投递只会被打烊取消；
        // 再在打烊窗口内排水——窗口内 `post` 因 epoch==0 恒拒，队列只减不增，一次捞即净。
        if (duty_.has_value()) {
            duty_->release();
        }
        {
            const auto closing = MainQueue::closing_scope();  // 析构即关窗：此后无值班发起回到硬失败
            drain_posted();
        }
        Scheduler::set_current(nullptr);
        Animator::set_current(nullptr);
        set_loop_application(nullptr);  // 摘除帧循环所属登记（与 loop_begin 配对）
        aurora::set_strict_mode(prev_strict_);
    }

#ifdef AURORA_PLATFORM_WASM
    /// @brief rAF 蹦床（`emscripten_request_animation_frame_loop` 回调）：每个 vsync 推进
    ///        一帧；返回 `true` = 继续（loop 变体内部自动续排下一拍），退出条件满足时走
    ///        `loop_end` 收尾并返回 `false` 终止循环。
    /// 先比对 `raf_owner_` 再解引用 `user_data`：对象析构（见 `~Application`）或循环已收尾时
    /// owner 即空，蹦床不再触碰可能已释放的实例——浏览器单线程，check-then-use 天然无竞态。
    /// @param user_data 注册循环时传入的 `Application` 实例指针（经 raf_owner_ 校验后才解引用）。
    /// @return true = 继续排下一拍；false = 终止 rAF 循环（退出条件已满足或实例已析构）。
    static auto raf_tick(double /*time*/, void *user_data) -> bool {
        auto *self = static_cast<Application *>(user_data);  // 校验通过后的安全实例指针（本轮蹦床的操作对象）。
        if (raf_owner_ != self) {
            return false;  // 实例已析构/循环已收尾：不触碰 user_data，本拍即终止
        }
        self->step_frame();
        if (!self->should_exit() && self->frame_budget_left()) {
            return true;  // 续订下一拍（随 vsync 回调）
        }
        self->loop_end();
        return false;
    }

    /// @brief 当前持有 rAF 循环的实例（无 = nullptr）。仅 WASM 构建存在，析构守卫与蹦床共用。
    inline static Application *raf_owner_ = nullptr;
#endif

    StrictMode prev_strict_ = StrictMode::Off;  ///< 循环期保存的线程级严格模式（收尾还原）。
    std::chrono::steady_clock::time_point loop_last_;  ///< 上一帧起始时刻（帧 dt 基准；默认即 epoch 零点）。
    int loop_frames_ = 0;  ///< 本轮循环已推进帧数（`max_frames` 预算计数）。
    int modal_depth_ = 0;  ///< 嵌套模态循环深度（`run_modal`：允许一枚叠一枚，第三层即 WARN 拒绝）。

    StrictMode strict_ = StrictMode::Off;  ///< 严格模式（run() 期间套用到线程级开关）
    int width_ = 0;  ///< 主窗口逻辑宽（无 Window 时取构造参数，供 render_to_png）。
    int height_ = 0;  ///< 主窗口逻辑高（同上）。
    WindowOptions opts_;  ///< 保留用于 run() 的 max_frames / max_fps / power_saving 等。
    std::vector<std::unique_ptr<WindowHost>> hosts_;  ///< 全部窗口宿主（按登记顺序）。
    WindowHost *main_host_ = nullptr;  ///< 主窗口宿主：`scene()`/`focus()`/`window()` 的作用对象。
    /// @brief 最近一次「用户输入意图类」派发的目的宿主（`active_window()` 的记账位）。
    /// mutable：六个应用级派发入口与 `register_host` 注入的键盘前置拦截闭包全是 const
    /// 语境，记账只是一次指针赋值，不改对象的逻辑常量性。`reap_closed` 回收宿主时若指向
    /// 它则置空，故本指针恒指向存活宿主（或为空）。
    mutable WindowHost *last_dispatch_ = nullptr;
    WindowId next_id_ = AURORA_INVALID_WINDOW_ID + 1U;  ///< 下一个待分配窗口 id（1 起；0 保留为无效 id）。
    WindowEventBus bus_;  ///< 跨窗口事件总线（类型化广播 / 点对点）。
    preferences::Preferences *geometry_store_ = nullptr;  ///< 几何持久化存储（可空 = 不持久化）。
    ExitPolicy exit_policy_ = ExitPolicy::LastWindowClosed;  ///< 退出策略（见 `set_exit_policy`）。
    bool quit_requested_ = false;  ///< `quit()` 请求：任何策略下都使 `run()` 退出。
    std::function<void(WindowId)> on_window_closed_;  ///< 窗口关闭回调（宿主回收后触发）。
    std::function<bool(WindowId, CloseRequestSource)>
        on_close_requested_;  ///< 关闭闸门（可否决；见 `set_on_close_requested`）。
    /// @brief 多窗口下「无线程级等待通道」后端（X11/Wayland/Wasm）的等待上限（毫秒）。
    /// 这些后端的 `wait_events` 只覆盖**自身**连接 fd 或事件目标，帧循环每帧只能等其中一个
    /// Surface；若按单窗口语义无限等待，其余窗口的输入会被饿到才有事件。封顶为轮询式短等，
    /// 牺牲至多该毫秒级的唤醒延迟换取多窗口响应性（`waits_thread_queue()==true` 的后端不受此限）。
    static constexpr double AURORA_MULTI_SURFACE_WAIT_CAP_MS = 8.0;
    std::function<void()> on_frame_;  ///< 每帧回调（在 present_root 前调用）。
    Animator anim_;  ///< 帧动画管理器（run() 每帧按 dt 推进）。
    Scheduler sched_;  ///< 定时任务调度器（run() 每帧按 dt 推进）。

    std::shared_ptr<AudioContext> audio_ctx_{nullptr};  ///< 应用级默认音频上下文（惰性创建，见 audio()）。
    CommandRegistry commands_;  ///< 命令注册表（快捷键/菜单/面板的统一真源）。
    ShortcutRegistry shortcuts_;  ///< 快捷键注册表（键盘事件派发前优先匹配）。
    OsHotkeyRegistry os_hotkeys_;  ///< OS 级全局热键注册表（无焦点时也触发；平台无后端时 enabled()==false）。
    State<WindowState> window_state_{WindowState::Visible};  ///< 窗口可见性状态（响应式）。
    State<WindowMode> window_mode_{WindowMode::Normal};  ///< 窗口几何态（响应式）。
    /// @brief OS 明暗偏好的应用级档位（响应式，跨宿主聚合去重；初值 `Unspecified`，见
    ///        `os_color_scheme_state()`）。声明在 `window_mode_` 之后：同属「窗口级状态聚合」组。
    State<ColorScheme> os_scheme_state_{ColorScheme::Unspecified};
    std::function<void(WindowState)> on_window_state_;  ///< 可见性状态命令式回调。
    std::function<void(WindowMode)> on_window_mode_;  ///< 几何态命令式回调。
    std::function<void(ColorScheme)> on_os_color_scheme_;  ///< OS 明暗偏好命令式回调（同值不触发）。
    /// @brief 进程级唯一队列的值班租约（`loop_begin` 领取、`loop_end` 归还）；有值即在岗。
    /// 并发 run 由 `MainQueue::on_duty` 的 CAS 结构性拒绝（见 loop_begin）。
    std::optional<MainQueue::Lease> duty_;
};

/// @brief 流式应用构建器（specification/06-app-platform.md
/// §4）：`au::App().title("X").size(800,600).view(root).run()`。
/// 与既有 `Application` 构造语义一致：`run()` 内部构造 `Application` 并进入帧循环，不破坏旧用法。
/// 后端可由 `.window()`（预组装 Window）/ `.surface()`（自定义 Surface）指定，
/// 优先级依次递增；不指定时 `run()` 经 `auto_detect_surface()` 自动选择可用后端。需要自定义每帧逻辑（如驱动外部
/// Animator）可用 `on_frame`。
///
/// @note Thread: main-thread only
/// @note Side-effects: paints
/// @note Rebuildable: no
class App {
  public:
    /// @brief 默认构造：各字段取声明处默认值（标题 Aurora、800x600、帧数不限、严格模式 Off）。
    App() = default;
    /// @brief 以根节点快捷构造（等价 `.view(root)` 起步）。
    /// @param view 根 widget 树。
    explicit App(Node view) : view_(std::move(view)) {}

    /// @brief 默认构造（供自由函数 `au::App()` 使用）。
    /// @return 全新构建器实例（默认配置）。
    static auto make() -> App { return App{}; }

    /// @brief 设置窗口标题。
    /// @param t 标题字符串（移动存储）。
    /// @return 自身引用（链式调用）。
    auto title(std::string t) -> App & {
        title_ = std::move(t);
        return *this;
    }
    /// @brief 自定义后端（稳定入口）：注入已构造 `Surface`，`run()` 时经 `create_window` 组装 `Window`。
    /// 与 `window()` 互斥；`run()` 优先级：自定义 Surface > 预组装 Window。
    /// @param surface 自定义后端 `Surface`（所有权转移）。
    /// @return 自身引用（链式调用）。
    auto surface(std::unique_ptr<Surface> surface) -> App & {
        custom_surface_ = std::move(surface);
        return *this;
    }
    /// @brief 接受已组装 `Window`（由 `create_window(XxxOptions)` 工厂产出）。
    /// @param win 预组装的后端 Window（所有权转移）。
    /// @return 自身引用（链式调用）。
    auto window(std::unique_ptr<Window> win) -> App & {
        custom_window_ = std::move(win);
        return *this;
    }
    /// @brief 设置逻辑尺寸（设备无关像素）。
    /// @param w 逻辑宽。
    /// @param h 逻辑高。
    /// @return 自身引用（链式调用）。
    auto size(int w, int h) -> App & {
        size_ = Size{.width = static_cast<float>(w), .height = static_cast<float>(h)};
        return *this;
    }
    /// @brief 设置根 widget 树。
    /// @param v 根节点（移动存储）。
    /// @return 自身引用（链式调用）。
    auto view(Node v) -> App & {
        view_ = std::move(v);
        return *this;
    }
    /// @brief 设置每帧回调（在 present_root 之前调用）。
    /// @param cb 每帧回调。
    /// @return 自身引用（链式调用）。
    auto on_frame(std::function<void()> cb) -> App & {
        on_frame_ = std::move(cb);
        return *this;
    }
    /// @brief 设置 HUD 叠加层（分层 HUD）。
    /// 转发给组合的后端 `Window`；叠加层独立于 widget 树渲染（如 `PerfOverlay`）。
    /// @param w 叠加层控件（所有权共享）。
    /// @return 自身引用（链式调用）。
    auto overlay(std::shared_ptr<Widget> w) -> App & {
        overlay_ = std::move(w);
        return *this;
    }
    /// @brief 限制帧数（默认 -1 跑到 should_close）；测试/一次性运行可用。
    /// @param n 帧数上限（<=0 = 不限）。
    /// @return 自身引用（链式调用）。
    auto frames(int n) -> App & {
        max_frames_ = n;
        return *this;
    }
    /// @brief 设置运行时严格模式（specification/01-core.md §4.3 / CI 门禁）。
    /// `run()` 期间套用到 Application 上下文（严格模式下降级即致命失败）。
    /// @param m 严格模式值。
    /// @return 自身引用（链式调用）。
    auto strict_mode(StrictMode m) -> App & {
        strict_ = m;
        return *this;
    }

    /// @brief 构建 `Application` 并进入帧循环。后端选择优先级：
    ///        自定义 Surface（`surface()`）> 预组装 Window（`window()`）> 自动检测（默认）。
    auto run() -> void {
        Scene scene{std::move(view_)};
        WindowOptions opts;
        opts.title = title_;
        opts.size = size_;
        opts.max_frames = max_frames_;
        if (custom_surface_) {
            launch(std::move(scene), std::move(custom_surface_), opts);
        } else if (custom_window_) {
            launch(std::move(scene), std::move(custom_window_), opts);
        } else {
            auto kind = auto_detect_surface();
            std::unique_ptr<Window> window;
            switch (kind) {
                case SurfaceKind::Headless:
                    if (auto res = create_window(HeadlessOptions{opts})) {
                        window = std::move(res.value());
                    }
                    break;
#ifdef AURORA_BACKEND_WIN32
                case SurfaceKind::Win32:
                    if (auto res = create_window(Win32Options{opts})) {
                        window = std::move(res.value());
                    }
                    break;
#endif
#ifdef AURORA_BACKEND_GLFW
                case SurfaceKind::Glfw:
                    if (auto res = create_window(GlfwOptions{opts})) {
                        window = std::move(res.value());
                    }
                    break;
#endif
#ifdef AURORA_BACKEND_X11
                case SurfaceKind::X11:
                    if (auto res = create_window(X11Options{opts})) {
                        window = std::move(res.value());
                    }
                    break;
#endif
#ifdef AURORA_BACKEND_WAYLAND
                case SurfaceKind::Wayland:
                    if (auto res = create_window(WaylandOptions{opts})) {
                        window = std::move(res.value());
                    }
                    break;
#endif
#ifdef AURORA_BACKEND_MACOS
                case SurfaceKind::MacOS:
                    if (auto res = create_window(MacOSOptions{opts})) {
                        window = std::move(res.value());
                    }
                    break;
#endif
#ifdef AURORA_BACKEND_WASM
                case SurfaceKind::Wasm:
                    if (auto res = create_window(WasmOptions{opts})) {
                        window = std::move(res.value());
                    }
                    break;
#endif
                default:
                    break;
            }
            launch(std::move(scene), std::move(window), opts);
        }
    }

  private:
    /// @brief 统一的「构造 → 接线 → 跑帧循环」出口（三个后端分支共用）。
    ///
    /// 浏览器（WASM）下 `Application::run()` 注册 rAF 回调后即返回：若 `Application` 是栈对象，
    /// `launch` 返回即析构，rAF 回调捕获的 `this` 随之悬空。故该路径把实例交给函数级
    /// `static std::unique_ptr` 持有**至页面生命周期结束**（Emscripten 程序的常规语义：
    /// main 返回后堆对象继续服务帧回调，进程即浏览器标签页，关闭即整体回收），不做释放。
    /// 非浏览器路径保持栈对象语义，零变化。
    /// @tparam Args 转发给 `Application` 构造函数的参数包（Scene / Window 或 Surface / opts）。
    template <typename... Args>
    auto launch(Args &&...args) -> void {
#ifdef AURORA_PLATFORM_WASM
        static std::unique_ptr<Application> keep_alive;
        // 重复 run() 时旧实例析构：~Application 清空 raf_owner_ 守卫 → 旧 rAF 回调下一拍自停，无悬空。
        keep_alive = std::make_unique<Application>(std::forward<Args>(args)...);
        Application &app = *keep_alive;
#else
        Application app{std::forward<Args>(args)...};
#endif
        if (on_frame_) {
            app.set_on_frame(on_frame_);
        }
        app.set_strict_mode(strict_);
        if (overlay_) {
            app.set_overlay(std::move(overlay_));
        }
        app.run();
    }

    Node view_;
    std::string title_{"Aurora"};
    Size size_{.width = 800.0F, .height = 600.0F};
    int max_frames_ = -1;
    StrictMode strict_ = StrictMode::Off;
    std::function<void()> on_frame_;
    std::unique_ptr<Surface> custom_surface_;  ///< 自定义后端（`surface()`）：注入后 `run()` 组装 Window。
    std::unique_ptr<Window> custom_window_;  ///< 预组装 Window（`window()`）：由 `create_window(XxxOptions)` 产出。
    std::shared_ptr<Widget> overlay_;  ///< HUD 叠加层（`overlay()`）：独立于 widget 树渲染。
};

/// @brief 便捷构造：返回流式构建器（specification/06-app-platform/04-app-builder.md §4）。
/// @return 全新的 `App` 构建器（默认配置：标题 Aurora、800x600、帧数不限、严格模式 Off）。
/// NOLINTNEXTLINE(readability-identifier-naming): 工厂名 `App` 与类型同名，保持 CamelCase 以匹配流式 DSL
[[nodiscard]] inline auto App() -> App { return App::make(); }

}  // namespace aurora
