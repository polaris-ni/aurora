#include "aurora/app/application.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <utility>

#include "aurora/app/detail/file_picker.h"
#include "aurora/app/native_menu_bar.h"  // 把应用级命令注册表接到原生菜单栏门面（点击路由出口）
#include "aurora/app/window_geometry.h"
#include "aurora/core/log.h"
#include "aurora/media/audio.h"
#include "aurora/window/platform.h"  // os_color_scheme()：refresh_os_color_scheme 的显式查询腿

namespace aurora {

namespace {

/// @brief 抓取宿主当前几何（屏幕物理像素 + 几何态 + 所在显示器）。
///
/// 尺寸换算：`Window::size()` 是**逻辑 dp**，持久化须按当前 `scale_factor` 折算为物理像素
/// （与 `app::Display` 坐标系一致），否则换显示器/改缩放后位置会漂移。
auto capture_host_geometry(const WindowHost &host) -> WindowGeometry {
    WindowGeometry g;
    if (!host.has_window()) {
        return g;
    }
    const Window &w = *host.window();
    const float scale = w.surface().scale_factor() > 0.0F ? w.surface().scale_factor() : 1.0F;
    g.origin = w.surface().position();
    g.size = Size{.width = w.size().width * scale, .height = w.size().height * scale};
    g.mode = w.window_mode();
    g.display_id = w.surface().display_id();
    return g;
}

/// @brief 目标显示器是否仍在（几何态降级判定用）。
/// @param display_id 快照记录的显示器 id；负值 = 未声明（非 Win32 后端恒 -1），不参与判定。
/// @return 当前显示器列表里存在该 id 时 true。
auto display_still_present(int display_id) -> bool {
    if (display_id < 0) {
        return true;  // 未声明显示器：无可核验，按仍在处理
    }
    const auto &displays = app::list_displays();
    return std::ranges::any_of(displays, [display_id](const Display &d) { return d.id == display_id; });
}

/// @brief 把几何快照应用到宿主（物理像素 → 当前 DPI 的逻辑 dp 后下发）。
///
/// **写读对称**：除位置与尺寸外，落盘的几何态 `mode` 也在此消费——经幂等原语
/// `Surface::set_window_mode` 追回桌面（保存腿与序列化腿自引入起就写 `mode`，
/// 缺的只是这一条消费点）。三条口径：
/// - `Minimized` 恢复为 `Normal`（写死的政策）：启动即看不见；且 `Minimized` 与
///   `WindowState::Hidden` 耦合，而恢复腿没有设置 `WindowState` 的通道，硬恢复会制造
///   「快照说最小化、可见性说可见」的分裂。留一条 INFO（用户最小化是合法操作，不是异常）；
/// - 显示器不在 ⇒ 几何态归 `Normal` + WARN（尺寸位置照常恢复：物理坐标相交就摆得回）。
///   `is_window_geometry_usable` 不看 `display_id`（宽松口径），故此处补判；
/// - `Maximized` / `FullScreen` **只追几何态，位置与尺寸都不下发**：那两档的位置由
///   OS / compositor 摆放，下发既无意义也可能触发多余的 `SetWindowPos` / configure。
///
/// @param host 目标宿主。
/// @param g 几何快照（已过 `is_window_geometry_usable` 判定）。
/// @param key 持久化键（日志归因用）。
auto apply_host_geometry(WindowHost &host, const WindowGeometry &g, const std::string &key) -> void {
    if (!host.has_window()) {
        return;
    }
    Surface &sf = host.window()->surface();
    WindowMode mode = g.mode;
    if (mode == WindowMode::Minimized) {
        AURORA_LOG_INFO("app", "stored window mode is Minimized; restoring as Normal (key=" + key + ")");
        mode = WindowMode::Normal;
    }
    if (mode != WindowMode::Normal && !display_still_present(g.display_id)) {
        AURORA_LOG_WARN("app", "stored window display is gone; restoring as Normal (key=" + key + ")");
        mode = WindowMode::Normal;
    }
    sf.set_window_mode(mode);
    if (mode == WindowMode::Normal) {
        const float scale = sf.scale_factor() > 0.0F ? sf.scale_factor() : 1.0F;
        sf.set_size(Size{.width = g.size.width / scale, .height = g.size.height / scale});
        sf.set_position(g.origin);
    }
}

}  // namespace

// =============================================================================
// 宿主登记与查询（specification/06-app-platform/02-application-scene-2.md §2.4）
// =============================================================================

auto Application::register_host(Scene scene, std::unique_ptr<Window> window, const WindowOptions &opts) -> WindowId {
    // 把应用级命令注册表接到原生菜单栏门面：菜单项点击经此后按 id 反查命令（原生与自绘路径共用出口）。
    // 幂等：每登记一个宿主都重设同一指针（commands_ 是全应用唯一真源），开销仅一次赋值。
    NativeMenuBar::instance().set_command_registry(&commands_);
    const WindowId id = next_id_++;
    // 帧统计归属：登记第二个窗口起，全部宿主切到自有实例（含已登记的），避免多窗数据互相污染；
    // 单窗口用法刻意保留写入全局单例的历史语义（既有 PerfOverlay / bench / 性能集成测试直读之）。
    const bool isolate_stats = !hosts_.empty();
    if (isolate_stats) {
        for (const auto &h : hosts_) {
            h->own_frame_stats();
        }
    }
    auto host = std::make_unique<WindowHost>(id, std::move(scene), std::move(window), opts);
    WindowHost *const raw = host.get();  // 地址在 push_back(move) 后不变，lambda 可安全持有
    if (isolate_stats) {
        raw->own_frame_stats();  // 须先于 attach_surface：接线时把自有实例绑到 Window
    }
    raw->attach_surface();
    // 模态窗口：建立到 owner 的 OS 层从属关系（恒浮于其上、随其最小化）并屏蔽 owner 输入。
    // 焦点无需额外陷阱——FocusManager 逐窗口隔离，焦点本就不跨窗；关闭时由 reap_closed 恢复。
    if (opts.modal && opts.owner != AURORA_INVALID_WINDOW_ID) {
        if (auto *owner_host = window_host(opts.owner)) {
            if (owner_host->window() != nullptr && raw->window() != nullptr) {
                raw->window()->surface().set_owner(&owner_host->window()->surface());
                owner_host->window()->surface().set_enabled(false);
            }
        }
    }
    // 键盘前置拦截：快捷键是应用级共享的，但命中与否取决于**当前宿主**是否已有焦点控件。
    raw->set_key_pre_handler([this, raw](Event &e) -> bool {
        const auto *k = dynamic_cast<KeyEvent *>(&e);
        // 记账**早于**匹配：快捷键闭包内读 `active_window()` 拿到的是本次派发来源宿主。
        // 宿主级键盘派发（WindowHost::dispatch(Event&)）经本闭包入账，故无需改 window_host。
        if (k != nullptr && k->action == KeyAction::Down) {
            record_dispatch(raw);
        }
        return k != nullptr && shortcuts_.handle(*k, raw->focus().focused() != nullptr);
    });
    // 窗口级状态上报：沿用「主窗口状态 ≡ 应用窗口状态」的历史语义；非主窗口状态只落在自己的宿主上。
    raw->set_state_sink([this, raw](WindowState s) -> void {
        if (raw == main_host_) {
            on_window_state_changed(s);
        }
    });
    raw->set_mode_sink([this, raw](WindowMode m) -> void {
        if (raw == main_host_) {
            on_window_mode_changed(m);
        }
    });
    // OS 明暗偏好上报：**逐宿主全装**（与上面两枚只装主窗不同）。OS 档位是进程级事实，
    // N 扇窗各收一次同值切换应在应用级只算一次通知，去重由 `on_os_color_scheme_changed`
    // 的先比后设完成；主窗投影的旧口径在此不适用——非主窗收到切换同样要刷新应用级读点。
    raw->set_os_scheme_sink([this](ColorScheme s) -> void { on_os_color_scheme_changed(s); });
    if (main_host_ == nullptr) {
        main_host_ = raw;  // 首个登记的宿主即主窗口
    }
    hosts_.push_back(std::move(host));
    // 几何恢复：仅当指定了存储且该窗口声明了持久化键。非法/缺失几何由 load 内部兜底为 nullopt
    // （此时保持窗口的默认位置与尺寸，不回写，等关闭时以真实几何覆盖）。
    restore_geometry_for(*raw, opts.persist_id);
    return id;
}

auto Application::set_window_geometry_store(preferences::Preferences *prefs) -> void {
    geometry_store_ = prefs;
    if (geometry_store_ == nullptr) {
        return;  // 置空 = 停止持久化（已登记窗口保持当前几何）
    }
    // 构造期尚无存储：主窗口（及早期 open_window 出的窗口）只能在此刻补做恢复。
    for (auto &h : hosts_) {
        restore_geometry_for(*h, h->options().persist_id);
    }
}

auto Application::restore_geometry_for(WindowHost &host, const std::string &persist_id) const -> void {
    if (geometry_store_ == nullptr || persist_id.empty() || !host.has_window()) {
        return;
    }
    if (const auto g = load_window_geometry(*geometry_store_, persist_id)) {
        apply_host_geometry(host, *g, persist_id);
    }
}

auto Application::window_host(WindowId id) const -> WindowHost * {
    for (const auto &h : hosts_) {
        if (h->id() == id) {
            return h.get();
        }
    }
    return nullptr;
}

auto Application::windows() const -> std::vector<WindowHost *> {
    std::vector<WindowHost *> out;
    out.reserve(hosts_.size());
    for (const auto &h : hosts_) {
        out.push_back(h.get());
    }
    return out;
}

auto Application::close_window(WindowId id) const -> void {
    if (auto *h = window_host(id)) {
        h->request_close(CloseRequestSource::Programmatic);  // 下一次帧末由 reap_closed 回收
    }
}

auto Application::set_main_window(WindowId id) -> void {
    if (auto *h = window_host(id)) {
        main_host_ = h;  // 未知 id 为 no-op，保持当前主窗口
    }
}

auto Application::refresh_os_color_scheme() -> void {
    // 显式 seed：现读一次系统偏好，经与后端上报**同一条**聚合出口写入应用级 State。
    // 走同一条出口是为了两条口径自动成立——同值不通知（先比后设）与命令式回调同步触发；
    // 本函数因此幂等，重复调用只在档位真的变了时才发信号。
    on_os_color_scheme_changed(aurora::os_color_scheme());
}

auto Application::refresh_os_accessibility_settings() -> void {
    // 与 `refresh_os_color_scheme` 同一口径：现读一次系统真值、经唯一出口写入，幂等。
    // 出口换成进程级单例（`set_accessibility_settings`）而不是应用级 State——三档开关本就是
    // 进程级输入，窗口侧的跟随由每帧差量比对完成，不经应用级聚合。
    set_accessibility_settings(aurora::os_accessibility_settings());
}

// =============================================================================
// 应用级默认音频上下文（惰性创建；媒体/audio.h §9.4）
// =============================================================================

auto Application::audio() -> AudioContext & {
    if (!audio_ctx_) {
        // 内置后端未编译 / 设备启动失败时 AudioContext 构造内自动静默降级，无需分支。
        audio_ctx_ = std::make_shared<AudioContext>();
    }
    return *audio_ctx_;
}

auto Application::audio_shared() -> const std::shared_ptr<AudioContext> & {
    static_cast<void>(audio());  // 触发惰性创建
    return audio_ctx_;
}

// =============================================================================
// 帧循环步骤
// =============================================================================

auto Application::has_renderable_window() const -> bool {
    return std::ranges::any_of(hosts_, [](const auto &h) { return h->has_window() && !h->should_close(); });
}

auto Application::should_exit() const -> bool {
    if (quit_requested_) {
        return true;  // quit() 在任何策略下都生效
    }
    if (exit_policy_ == ExitPolicy::ExplicitOnly) {
        return false;  // 只有 quit() 能退出：窗口全关也继续跑（常驻型应用）
    }
    // 主窗口关闭即退出：主窗口必须是「有 OS 窗口」的宿主——无头宿主不产生关闭事件，
    // 若死等它关闭会永远不退出，故退化为「最后一个窗口关闭」判定。
    if (exit_policy_ == ExitPolicy::MainWindowClosed && main_host_ != nullptr && main_host_->has_window()) {
        return main_host_->should_close();
    }
    bool any_window = false;
    for (const auto &h : hosts_) {
        if (h->has_window()) {
            any_window = true;
            if (!h->should_close()) {
                return false;
            }
        }
    }
    return any_window;  // 全为无头宿主（纯无头 app）不驱动循环退出
}

auto Application::pump_all_once() const -> void {
    bool shared_pumped = false;
    // 索引遍历：事件回调内可能 re-entrant 地 open/close 窗口（改动 hosts_ 大小并触发 vector 重分配），
    // 每轮重新取 size() 并按下标取宿主，避免范围 for 的迭代器在 push_back 后失效。
    for (std::size_t i = 0; i < hosts_.size(); ++i) {  // NOLINT(*-loop-convert)
        WindowHost *const h = hosts_[i].get();
        if (!h->has_window()) {
            continue;  // 无头宿主无后端事件可抽
        }
        if (h->window()->surface().pumps_thread_queue()) {
            if (shared_pumped) {
                continue;  // 同一个线程/进程消息泵已被抽干，其余宿主为空转
            }
            shared_pumped = true;
        }
        h->pump_events();
    }
}

auto Application::tick_all() const -> void {
    // 索引遍历：tick 中动画完成等回调可能 re-entrant 地 open/close 窗口，按下标取宿主避免迭代器失效。
    for (std::size_t i = 0; i < hosts_.size(); ++i) {  // NOLINT(*-loop-convert)
        hosts_[i]->tick();
    }
}

auto Application::render_all(double dt) const -> void {
    // 索引遍历：render_frame 可能触发 re-entrant 的 open/close 窗口，按下标取宿主避免迭代器失效。
    for (std::size_t i = 0; i < hosts_.size(); ++i) {  // NOLINT(*-loop-convert)
        (void)hosts_[i]->render_frame(dt);
    }
}

auto Application::poll_close_requests() -> void {
    // ① 策略连带：`MainWindowClosed` 下主窗已请求关闭 ⇒ 对每个**非主**宿主置连带位。
    //    置于闸门判据之前：无回调时净效果与历史 `reap_closed` ① 逐位等价（现有用例的地基）。
    //    排除主窗自身：它此刻必然已 should_close()，连带到它只会把其来源覆写成 PolicyCascade。
    if (exit_policy_ == ExitPolicy::MainWindowClosed && main_host_ != nullptr && main_host_->should_close()) {
        for (std::size_t i = 0; i < hosts_.size(); ++i) {  // NOLINT(*-loop-convert)
            if (hosts_[i].get() != main_host_) {
                hosts_[i]->request_close(CloseRequestSource::PolicyCascade);
            }
        }
    }
    if (on_close_requested_ == nullptr) {
        return;  // 无闸门回调：零行为（仅保留上面的连带置位）
    }
    // ② 边沿询问。索引遍历 + 每轮重取 size()：回调内可重入 open/close 窗口（同 pump_all_once 纪律）。
    for (std::size_t i = 0; i < hosts_.size(); ++i) {  // NOLINT(*-loop-convert)
        WindowHost *const h = hosts_[i].get();
        if (!h->should_close()) {
            h->close_asked_ = false;  // 旗标回落 ⇒ 边沿记忆随之复位（下一个抬起即新的一次询问）
            continue;
        }
        if (h->close_asked_) {
            continue;  // 本条抬沿已问过：一次关闭请求只问一次
        }
        h->close_asked_ = true;
        if (ask_close_gate(*h)) {
            continue;  // 放行：留给本帧 reap_closed 回收
        }
        h->cancel_close();
        if (h->should_close()) {
            // fail-open 后置条件：后端不可否决（或窗口已被 OS 销毁）⇒ 宁可完成用户请求的关闭，
            // 也不留一扇永远关不掉的窗。
            AURORA_LOG_WARN("app",
                            "close request veto unsupported by backend; allowing close: id=" + std::to_string(h->id()));
            continue;
        }
        // 被否存活的从属窗：若其 owner 已被回收，解绑悬垂 owner 指针（Transient 连带与模态
        // 输入恢复都以 owner 为载体，owner 已死则两者都失去落点）。
        const WindowOptions &o = h->options();
        if (o.owner != AURORA_INVALID_WINDOW_ID && window_host(o.owner) == nullptr && h->window() != nullptr) {
            h->window()->surface().set_owner(nullptr);
        }
    }
}

auto Application::ask_close_gate(const WindowHost &h) const -> bool {
    // 来源判定式：`close_requested_` 只由 request_close(source) 写，故「未记账而旗标为真」必为 OS 路。
    // 反之不可用（各后端的程序化 Surface::close() 是否写后端旗标并不一致）。
    const CloseRequestSource src = h.close_requested_ ? h.close_source_ : CloseRequestSource::OperatingSystem;
    try {
        return on_close_requested_(h.id(), src);
    } catch (const std::exception &e) {
        // fail-open：异常绝不穿出 step_frame，且按放行处理（若按否决 + 复位闩，确定性抛异常的
        // 回调会导致每帧一问、每帧一条 ERROR、窗口永久关不掉）。
        AURORA_LOG_ERROR("app", std::string("on_close_requested threw; allowing close (fail-open): ") + e.what());
        return true;
    } catch (...) {
        AURORA_LOG_ERROR("app", "on_close_requested threw non-std exception; allowing close (fail-open)");
        return true;
    }
}

auto Application::reap_closed() -> void {
    // ① 策略连带已上移至本帧更早的 `poll_close_requests()`（step_frame 内 on_frame_ 之后）：
    //    连带置位必须在「询问闸门」之前发生，否则被否的主窗也会连带收掉其余窗口。此处不再置位。

    // ② 收集本轮待回收的宿主（先只收集 id，容器推迟到 ④ 才修改，避免迭代器/悬垂）。
    //    同时做几何持久化：必须在此刻（Surface 仍有效、宿主未被销毁），且对**所有**已请求关闭的
    //    宿主都做——包括因「保留最后一个」规则而不会真正回收的那个（单窗口关闭即属此列），
    //    否则最典型的「关掉唯一窗口后下次启动恢复几何」永远不生效。
    std::vector<WindowId> closing;
    for (auto &h : hosts_) {
        if (!h->should_close()) {
            continue;
        }
        closing.push_back(h->id());
        if (geometry_store_ != nullptr && !h->options().persist_id.empty() && h->has_window() && !h->geometry_saved()) {
            save_window_geometry(*geometry_store_, h->options().persist_id, capture_host_geometry(*h));
            h->mark_geometry_saved();
        }
    }
    if (closing.empty()) {
        return;
    }
    // 全关时**保留主窗口宿主**：`scene()`/`focus()`/`window()` 等访问器在 run() 结束后仍要可用。
    if (closing.size() == hosts_.size()) {
        const WindowId keep = main_host_ != nullptr ? main_host_->id() : closing.back();
        closing.erase(std::ranges::find(closing, keep));
    }

    // ④ 逐个回收：解绑后端回调 → 销毁宿主 → 通知上层 → 连带关闭其从属窗口。
    for (const WindowId id : closing) {
        const auto it = std::ranges::find_if(hosts_, [id](const auto &h) { return h->id() == id; });
        if (it == hosts_.end()) {
            continue;
        }
        AURORA_LOG_INFO("app", "window host closed and reaped: id=" + std::to_string(id));
        const WindowOptions &o = (*it)->options();
        // 模态窗口关闭 → 恢复被它屏蔽的 owner 输入。必须在宿主销毁**之前**做：
        // 销毁后 owner 将永远停在禁用态。（几何持久化已在 ② 阶段完成。）
        if (o.modal && o.owner != AURORA_INVALID_WINDOW_ID) {
            if (auto *owner_host = window_host(o.owner)) {
                if (owner_host != it->get() && owner_host->window() != nullptr) {
                    owner_host->window()->surface().set_enabled(true);
                }
            }
        }
        if (it->get() == main_host_) {
            main_host_ = nullptr;
        }
        if (it->get() == last_dispatch_) {
            last_dispatch_ = nullptr;  // 回收清号：查询不可能再选中已消散的宿主
        }
        (*it)->teardown();  // 先解绑后端回调（lambda 捕获 this），再释放宿主对象
        hosts_.erase(it);
        if (on_window_closed_ != nullptr) {
            on_window_closed_(id);
        }
        // 从属窗口连带关闭（Transient 依附于 owner）：置位后由**下一次** reap 回收，
        // 保持「每轮只销毁 ② 收集到的宿主」的不变式，杜绝迭代中销毁。
        for (const auto &h : hosts_) {
            if (h->options().owner == id) {
                h->request_close(CloseRequestSource::PolicyCascade);
            }
        }
    }
    if (main_host_ == nullptr && !hosts_.empty()) {
        main_host_ = hosts_.front().get();
    }
}

auto Application::wait_once(const std::chrono::steady_clock::time_point &frame_start) -> void {
    if (!opts_.power_saving) {
        return;  // 关闭省电：退回旧忙轮询行为
    }
    if (MainQueue::has_pending()) {
        return;  // 已有待排水的回投工作：不睡，立即进入下一帧
    }
    const double budget_ms = opts_.max_fps > 0 ? 1000.0 / opts_.max_fps : 0.0;
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frame_start).count();
    // 跨宿主聚合：任一宿主要求「不等待」→ 立即返回；否则取最小正值；全部为「无限」才无限等待。
    // 不能直接对所有返回值取 min：`<0`（无限）在数值上最小却语义最宽松，会被误选。
    // 解冻重挂与登记动画同等计入：`set_time_scale(0 → >0)` 只留下一位请求，控件自驱的在途标志
    // 是私有的、全局入口触达不到，就靠这一帧让各控件照常 `tick_gestures` 后自行续跑。
    const bool anim_active = anim_.has_active() || anim_.take_rearm_request();
    double wait_ms = -1.0;
    for (const auto &h : hosts_) {
        const double w = h->decide_wait(budget_ms, anim_active, sched_.next_deadline_ms(), elapsed_ms);
        if (w == 0.0) {
            wait_ms = 0.0;
            break;
        }
        if (w < 0.0) {
            continue;  // 该宿主允许无限等待，不参与最小值竞争
        }
        if (wait_ms < 0.0 || w < wait_ms) {
            wait_ms = w;
        }
    }
    // 超时看守并入唤醒决策：deferred 构建下 `with_timeout` 是登记式到期项（无后台线程可睡），
    // 到点只能由帧尾扫描触发——若不参与最小值，空闲深睡会睡过期限，超时形同虚设。
    const double guard_ms = detail::next_timeout_deadline_ms(std::chrono::steady_clock::now());
    if (guard_ms >= 0.0) {
        wait_ms = wait_ms < 0.0 ? guard_ms : std::min(wait_ms, guard_ms);
    }
    if (wait_ms == 0.0) {
        return;
    }
    // 执行等待的宿主：优先「线程/进程级等待通道」的后端（Win32/GLFW 一次覆盖全部窗口）；
    // 无此类后端时只能等某一个 Surface，多窗口下须压上限防止其余窗口饥饿。
    WindowHost *waiter = first_window_host();
    for (const auto &h : hosts_) {
        if (h->has_window() && h->window()->surface().waits_thread_queue()) {
            waiter = h.get();
            break;
        }
    }
    if (waiter == nullptr) {
        return;  // 全为无头宿主：无等待通道
    }
    if (!waiter->window()->surface().waits_thread_queue() && count_window_hosts() > 1) {
        wait_ms =
            wait_ms < 0.0 ? AURORA_MULTI_SURFACE_WAIT_CAP_MS : std::min(wait_ms, AURORA_MULTI_SURFACE_WAIT_CAP_MS);
    }
    const auto t0 = std::chrono::steady_clock::now();
    waiter->window()->surface().wait_events(wait_ms);
    const auto t1 = std::chrono::steady_clock::now();
    waiter->frame_stats().record_wait(std::chrono::duration<double, std::milli>(t1 - t0).count());
}

auto Application::first_window_host() const -> WindowHost * {
    for (const auto &h : hosts_) {
        if (h->has_window()) {
            return h.get();
        }
    }
    return nullptr;
}

auto Application::count_window_hosts() const -> std::size_t {
    std::size_t n = 0;
    for (const auto &h : hosts_) {
        if (h->has_window()) {
            ++n;
        }
    }
    return n;
}

auto Application::request_wake_all() const -> void {
    // 索引遍历：回调内可能 re-entrant 地修改 hosts_，按下标取宿主避免迭代器失效。
    for (std::size_t i = 0; i < hosts_.size(); ++i) {  // NOLINT(*-loop-convert)
        if (hosts_[i]->has_window()) {
            hosts_[i]->window()->surface().request_wake();
        }
    }
}

// =============================================================================
// 程序化派发（作用于主窗口；多窗口请用 `window_host(id)->dispatch_*`）
// =============================================================================

auto Application::record_dispatch(WindowHost *host) const -> void {
    if (host == nullptr || file_dialog::detail::modal_dispatch_suppressed()) {
        return;  // 无目的宿主，或模态选择器（POSIX 自绘腿）运行期：其输入不翻活动窗
    }
    last_dispatch_ = host;
}

auto Application::dispatch_click(float x, float y) const -> void {
    if (main_host_ != nullptr) {
        record_dispatch(main_host_);  // 恒为 Press，属记账范围
        main_host_->dispatch_pointer(x, y, MouseAction::Press);
    }
}

auto Application::dispatch_pointer(float x, float y, MouseAction action) const -> void {
    if (main_host_ != nullptr) {
        if (action == MouseAction::Press) {
            record_dispatch(main_host_);  // Move / Release 不记账：鼠标悬停不得翻转活动窗
        }
        main_host_->dispatch_pointer(x, y, action);
    }
}

auto Application::tick() const -> void {
    if (main_host_ != nullptr) {
        main_host_->tick();
    }
}

auto Application::dispatch_key(const KeyEvent &e) const -> bool {
    if (main_host_ == nullptr) {
        return false;
    }
    if (e.action == KeyAction::Down) {
        record_dispatch(main_host_);  // 仅 Down 记账（抬起不翻活动窗）
    }
    // 快捷键优先：命中即消费，不再向焦点控件派发（与后端事件路径语义一致）。
    if (shortcuts_.handle(e, main_host_->focus().focused() != nullptr)) {
        return true;
    }
    return main_host_->dispatch_key(e);
}

auto Application::dispatch_text(TextInputEvent e) const -> bool {
    if (main_host_ == nullptr) {
        return false;
    }
    record_dispatch(main_host_);  // TextInputEvent 属记账范围
    return main_host_->dispatch_text(std::move(e));
}

auto Application::dispatch_touch(const TouchEvent &e) const -> void {
    if (main_host_ != nullptr) {
        if (e.active_count() > 0) {
            record_dispatch(main_host_);  // 有活跃触点 = 按下态；全抬起不记账
        }
        main_host_->dispatch_touch(e);
    }
}

auto Application::set_loop_application(Application *app) -> void {
    // 帧循环所属登记（自绘选择器三入口的「有无上下文」判据；见 run_modal 与
    // specification/06-app-platform/08-platform-shell.md §8 文件 / 目录选择器）。槽位定义在内部头，
    // 公共头不依赖 src/ 路径。
    file_dialog::detail::current_application_slot() = app;
}

auto Application::run_modal(const std::function<bool()> &done) -> void {
    if (modal_depth_ >= 2) {
        // 恰好一枚选择器叠在另一枚内层（A 的确认回调内再开 B）：第三层即拒绝并回空
        // （调用方按取消语义处理），不死锁、不半身不遂。
        AURORA_LOG_WARN("app", "run_modal: modal loop nesting limit reached; refusing deeper nesting");
        return;
    }
    // 进程级单例入口快照：模态期安装本应用的上下文，退出原样归还——外层可能是另一个
    // Application、TestController 或「无」，置空式收尾会把外层打成半身不遂。
    Scheduler *const prev_sched = Scheduler::current();
    Animator *const prev_anim = Animator::current();
    FocusManager *const prev_focus = current_focus_manager();
    const StrictMode prev_strict = aurora::strict_mode();
    Application *const prev_app = file_dialog::detail::current_application_slot();
    // 值班复用 vs 自持：模态多在外层 `run()` 在岗时进入（租约已由 loop_begin 持有，直接复用同一
    // 全局队列，`step_frame` 每帧排水）；仅当无在岗（独立驱动/选择器测试）才为模态期领取一枚自有
    // 租约，退出按 `loop_end` 同口径收尾。跨线程回投的投递不再各循环自建队列，杜绝抢占歧义。
    std::optional<MainQueue::Lease> modal_duty;
    if (!MainQueue::has_on_duty()) {
        modal_duty = MainQueue::on_duty([this] { request_wake_all(); });
        if (!modal_duty.has_value()) {
            // 单主线程下 `has_on_duty` 到 `on_duty` 无竞态，取不到即逻辑不变量被破坏。
            on_strict_failure("Application::run_modal: main queue duty unexpectedly taken at modal entry");
        }
    }
    // RAII 还原：即使 step_frame 抛出（各步均有 fail-open 契约，理论不可达）也归还单例。
    struct SingletonRestore {  // NOLINT(cppcoreguidelines-special-member-functions): 局部 RAII
                               // 还原器，按引用捕获现场、不复制
        Scheduler *sched;
        Animator *anim;
        FocusManager *focus;
        StrictMode strict;
        Application *app;
        // 抛出面：其余四项为平凡指针 / 枚举赋值；模态收尾期无分配需求，实际不可抛
        // （同 ScrollStorage::Scope::~Scope 的处置口径）。
        // NOLINTNEXTLINE(bugprone-exception-escape)
        ~SingletonRestore() {
            Scheduler::set_current(sched);
            Animator::set_current(anim);
            set_current_focus_manager(focus);
            aurora::set_strict_mode(strict);
            file_dialog::detail::current_application_slot() = app;
            file_dialog::detail::modal_dispatch_suppressed() = false;
        }
    } restore{.sched = prev_sched, .anim = prev_anim, .focus = prev_focus, .strict = prev_strict, .app = prev_app};

    Scheduler::set_current(&sched_);
    Animator::set_current(&anim_);
    file_dialog::detail::current_application_slot() = this;
    file_dialog::detail::modal_dispatch_suppressed() = true;
    ++modal_depth_;

    while (!done() && !should_exit() && frame_budget_left()) {
        const auto frame_start = step_frame();
        if (!frame_budget_left()) {
            break;
        }
        wait_once(frame_start);
    }

    // 自持租约（无外层在岗的独立模态）：按 loop_end 同口径收尾——先还（epoch→0）、再打烊窗口内排尽；
    // 复用作废旧租约则把残留留给外层循环排空（与旧「模态不改投外层」一致）。
    if (modal_duty.has_value()) {
        modal_duty->release();
        const auto closing = MainQueue::closing_scope();
        drain_posted();
    }
    --modal_depth_;
    // 单例还原由 restore 析构完成（模态期安装的写口 + 入口快照逐项归还）。
}

}  // namespace aurora
