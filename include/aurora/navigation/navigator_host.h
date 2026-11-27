#pragma once

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <unordered_set>
#include <vector>

#include "aurora/animation/animator.h"
#include "aurora/animation/easing.h"
#include "aurora/animation/timeline.h"
#include "aurora/core/types.h"
#include "aurora/event/gesture.h"
#include "aurora/navigation/hero.h"
#include "aurora/navigation/navigator.h"
#include "aurora/navigation/route.h"
#include "aurora/navigation/transition_layer.h"
#include "aurora/render/painter.h"
#include "aurora/state/state.h"
#include "aurora/widget/provider.h"
#include "aurora/widget/widget.h"

namespace aurora {

/// @brief 内置左缘返回手势的缺省带宽（逻辑 dp）：自本宿主左缘起算、由手势接管的命中带。
inline constexpr double AURORA_EDGE_SWIPE_BAND_DP = 20.0;

/// @brief 内置左缘返回手势的甩动判据（逻辑 dp/s）：进度未到提交阈值但离手速度达到此值仍判为完成。
inline constexpr double AURORA_EDGE_SWIPE_FLING_DP_PER_S = 600.0;

/// @brief 导航宿主（specification/05-event-navigation.md §7.4）：包裹 `Navigator` 并在切换路由时驱动 `TransitionLayer`
/// 做淡入淡出/滑动转场。自身不拥有动画驱动，复用 `Application::animator()` 的帧循环。
///
/// 用法：把 `NavigatorHost` 作为渲染根（present_root 的目标），调用 `push/pop` 切换页面。
/// `push` 带 `RouteTransition{ .animated = true }` 时自动合成转场；`progress` 由绑定的
/// `AnimationController` 经 `Animator` 每帧推进，到 1 后丢弃旧页。
///
/// **交互式返回**（§7.5）：三段式入口 `begin_interactive_pop` / `set_interactive_progress` /
/// `finish_interactive_pop` 把手势进度接管到同一条 `progress` 上——`begin` 只装载新旧两页**不落栈**，
/// 跟手期间进度与手指 1:1（不经曲线），松手才裁决：提交即落栈并按声明曲线续播到 1，取消则反向回到 0
/// 后丢弃合成层。缺省关闭的内置左缘手势（`set_edge_swipe_back_enabled`）是这条链路的现成驱动。
///
/// deep linking：通过 `Navigator::path()` / `restore()` 导出与恢复栈名序列。
class NavigatorHost : public Widget {
  public:
    /// @brief 以外部动画驱动构造宿主（仅借引用，不拥有 `Animator`）。
    /// @param anim 帧循环来源：`begin_transition` 把控制器与进度信号绑定到它上（通常传 `Application::animator()`，
    ///             其寿命须覆盖本 host，否则析构时的摘除会悬空）。
    explicit NavigatorHost(Animator &anim) : anim_(anim) {}

    /// @brief 从 `Animator` 摘除本host注册的控制器与绑定。
    /// `begin_transition` 会把成员 `ctrl_` / `progress_` 注册进 `anim_`（通常是
    /// `Application` 的长生命周期 Animator）。本 host 是 shared_ptr 持有的 widget，
    /// 可能因 `present_root` 换根或父子树重建而先于 Animator 销毁；若不摘除，
    /// 下一帧 `Animator::tick` 就会 tick 已释放的 `ctrl_` 并写入已释放的 `progress_`。
    ~NavigatorHost() override {
        if (bound_) {
            anim_.remove(ctrl_);
        }
    }

    NavigatorHost(const NavigatorHost &) = delete;
    auto operator=(const NavigatorHost &) -> NavigatorHost & = delete;
    NavigatorHost(NavigatorHost &&) = delete;
    auto operator=(NavigatorHost &&) -> NavigatorHost & = delete;

    /// @brief 压入新页面（成为当前页）。animated 时启动转场。
    /// @param route 待压入的路由（转场形态、曲线与时长取自其 `transition()`）；栈空时同样入栈但无转场。
    auto push(Route route) -> void {
        abort_interactive();  // 跟手中的程序化压栈：先收掉交互层，避免两条转场争同一条 progress
        const RouteTransition &tr = route.transition();
        if (tr.animated && nav_.current_root()) {
            old_ = nav_.current_root();
            kind_ = tr.kind;
            reverse_ = false;
            begin_transition(tr);
        } else {
            old_ = Node{};
            transitioning_ = false;
        }
        nav_.push(std::move(route));
        rebuild_display();
    }

    /// @brief 替换栈顶（原地换页）。animated 时启动转场。
    /// @param route 替换后的路由（转场配置同 `push`）；栈空时等价于压入且不起转场。
    auto push_replacement(Route route) -> void {
        abort_interactive();
        const RouteTransition &tr = route.transition();
        if (tr.animated && nav_.current_root()) {
            old_ = nav_.current_root();
            kind_ = tr.kind;
            reverse_ = false;
            begin_transition(tr);
        } else {
            old_ = Node{};
            transitioning_ = false;
        }
        nav_.push_replacement(std::move(route));
        rebuild_display();
    }

    /// @brief 弹栈；仅剩根路由时拒绝（返回 false）。
    /// @return 弹出成功返回 true（此时按被弹出路由的转场配置切回上一层，见 `departing_transition`）；
    ///         栈深 ≤1 返回 false 且不改栈、不起转场。
    [[nodiscard]] auto pop() -> bool {
        abort_interactive();
        if (!nav_.can_pop()) {
            return false;
        }
        if (nav_.current_root()) {
            old_ = nav_.current_root();
            const RouteTransition tr = departing_transition();
            kind_ = tr.kind;
            reverse_ = true;
            begin_transition(tr);
        }
        const bool ok = nav_.pop();
        rebuild_display();
        return ok;
    }

    /// @brief 回到根路由（清空到仅剩首个）。转场配置取自栈顶（被丢弃的那一页）。
    auto pop_to_root() -> void {
        abort_interactive();
        if (nav_.current_root()) {
            old_ = nav_.current_root();
            const RouteTransition tr = departing_transition();
            kind_ = tr.kind;
            reverse_ = true;
            begin_transition(tr);
        }
        nav_.pop_to_root();
        rebuild_display();
    }

    /// @brief 按 URI 字符串重建路由栈（deep linking）：直接替换整栈，无转场动画。
    /// @param uri 以 '/' 分隔的路由名序列（空段丢弃），委托 `Navigator::open_uri` 解析。
    /// @param build 名称到 `Route` 的构造回调。
    auto open_uri(const std::string &uri, const std::function<Route(const std::string &)> &build) -> void {
        abort_interactive();
        nav_.open_uri(uri, build);
        transitioning_ = false;
        old_ = Node{};
        morphing_tags_.clear();
        rebuild_display();
    }

    /// @brief 按 URI 字符串 + 路由表重建路由栈；表中缺失的名称段被跳过。
    /// @param uri 以 '/' 分隔的路由名序列（空段丢弃）。
    /// @param registry 名称 → 路由构造器的查表（`RouteRegistry`），委托给 `Navigator::open_uri`。
    auto open_uri(const std::string &uri, const RouteRegistry &registry) -> void {
        abort_interactive();
        nav_.open_uri(uri, registry);
        transitioning_ = false;
        old_ = Node{};
        morphing_tags_.clear();
        rebuild_display();
    }

    /// @brief 取出内部导航器（调用方可直接读栈快照或调栈深上限）。
    /// @return 内部 `Navigator` 的可写引用（生命周期随本 host）。
    [[nodiscard]] auto navigator() -> Navigator & { return nav_; }

    /// @brief 取出内部导航器（只读重载，语义同可写版）。
    /// @return 内部 `Navigator` 的常量引用。
    [[nodiscard]] auto navigator() const -> const Navigator & { return nav_; }

    /// @brief 读取 Hero 注册表（测试 / 调试用；常态由内部持有）。
    /// @return 注入到页面环境的那份注册表 shared_ptr 的常量引用（恒非空）。
    [[nodiscard]] auto hero_registry() const -> const std::shared_ptr<HeroRegistry> & { return hero_reg_; }

    /// @brief 栈变化回调（请求下一帧重绘，ARCHITECTURE.md §5.2）。
    /// @param cb 每次栈内容变化后由 `Navigator` 同步调用的闭包；传空即解除挂接。
    auto set_on_route_changed(std::function<void()> cb) -> void { nav_.set_on_route_changed(std::move(cb)); }

    /// @brief 进入交互式返回的跟手阶段：装载「当前页 → 下层页」合成层并停在进度 0，**不立即退栈**。
    ///
    /// 转场形态 / 曲线 / 时长取离场页声明的 `RouteTransition`（未声明则按 `pop` 的同款缺省：
    /// `Fade` + `Curves::ease_in_out()` + 0.3 秒），方向恒为返回（`Slide` / `Cupertino` 下旧页右出）。
    /// 调用方拿到 true 后须以 `set_interactive_progress` 持续写进度，并在松手时调用
    /// `finish_interactive_pop` 收尾；中途程序化换页会中断本次会话（`push` / `pop` 等先自行收口）。
    /// @return 成功进入交互态返回 true；栈内不足两页、或已有转场在途（含交互态自身）返回 false。
    [[nodiscard]] auto begin_interactive_pop() -> bool {
        if (transitioning_ || !nav_.can_pop()) {
            return false;
        }
        // 下层页从栈内直接取（`stack()[depth-2].root()`），故无需先退栈再撤销——取消路径不产生
        // 「退了又推回来」的历史痕迹，离场页也保持原有实例不被重建。
        const std::vector<Route> &stk = nav_.stack();
        if (stk.size() < 2) {
            return false;
        }
        Node old_page = nav_.current_root();
        Node new_page = stk[stk.size() - 2].root();
        if (!old_page || !new_page) {
            return false;
        }
        old_ = std::move(old_page);
        interactive_new_ = std::move(new_page);
        interactive_tr_ = departing_transition();
        kind_ = interactive_tr_.kind;
        reverse_ = true;
        if (bound_) {
            anim_.remove(ctrl_);
            bound_ = false;
        }
        transitioning_ = true;
        interactive_ = true;
        settling_cancel_ = false;
        progress_.set(0.0);
        rebuild_display();
        return true;
    }

    /// @brief 手势跟手写进度：0 = 当前页完全可见，1 = 下层页完全可见。
    ///
    /// 直接写 `progress` 信号源、不经控制器与曲线——跟手必须 1:1，缓动只在松手收尾段生效。
    /// 仅在 `begin_interactive_pop` 成功且尚未 `finish` 时有效；其余时机为 no-op。
    /// @param t 目标进度；越界夹入 [0,1]。
    auto set_interactive_progress(double t) -> void {
        if (!interactive_) {
            return;
        }
        progress_.set(std::clamp(t, 0.0, 1.0));
    }

    /// @brief 松手裁决：提交则立即退栈并按声明曲线续播到 1，取消则反向回到 0 后丢弃合成层。
    ///
    /// 提交是**立即落栈**的（不依赖后续帧）：手势一旦判定完成，`navigator().depth()` 当场减一，
    /// 视觉上的剩余行程由收尾动画补完。
    /// @param commit true = 完成返回（退栈）；false = 取消（留在当前页，合成层回退到 0 后移除）。
    auto finish_interactive_pop(bool commit) -> void {
        if (!interactive_) {
            return;
        }
        if (commit) {
            // 提交即落栈：不依赖后续帧，帧循环停摆也不会留下「手势已完成却仍在栈上」。
            (void)nav_.pop();
        }
        settle_interactive(commit);
    }

    /// @brief 是否处于交互式返回的跟手阶段（已 begin、尚未 finish）。
    /// @return 跟手中为 true；收尾动画期间已为 false（此时 `pop` 语义已定）。
    [[nodiscard]] auto is_interactive_transition() const -> bool { return interactive_; }

    /// @brief 开关内置左缘右滑返回手势（缺省关闭）。
    ///
    /// 开启后，本宿主左缘 `band_dp` 带内的按下由自己接管命中链（不下降给页面），带内的水平右拖
    /// 驱动交互式返回：超 `DragRecognizer::slop` 且主轴为水平、位移向右才进入交互态，进度 = 位移 / 宿主宽度；
    /// 松手按「进度 ≥ 提交阈值」或「离手速度达甩动判据」二选一裁决。触摸经 `TouchDispatcher` 合成的
    /// 鼠标流同样生效，故无需另接触摸通道。
    ///
    /// 带内按下被接管后，**同一次手势内的纵向拖动不会转交页面**（指针捕获已落在本宿主），
    /// 这是接管式边缘手势的固有代价；不需要时保持关闭即可。
    /// @param on 是否启用。
    /// @param band_dp 左缘带宽度（逻辑 dp）；非正值夹取为 1。
    auto set_edge_swipe_back_enabled(bool on, double band_dp = AURORA_EDGE_SWIPE_BAND_DP) -> void {
        edge_swipe_enabled_ = on;
        edge_band_dp_ = band_dp > 0.0 ? band_dp : 1.0;
        edge_tracking_ = false;
        edge_drag_.reset();
    }

    /// @brief 内置左缘返回手势是否启用。
    /// @return 启用为 true（缺省 false）。
    [[nodiscard]] auto edge_swipe_back_enabled() const -> bool { return edge_swipe_enabled_; }

    /// @brief 松手裁决的进度阈值（缺省 0.5）：进度达到该值判为完成返回。
    /// @param t 阈值；越界夹入 [0,1]。
    auto set_edge_swipe_commit_threshold(double t) -> void { edge_commit_threshold_ = std::clamp(t, 0.0, 1.0); }

    /// @brief 控件类型名（结构快照 JSON 用）。
    /// @return 字面量 `"NavigatorHost"`。
    [[nodiscard]] auto type_name() const -> const char * override { return "NavigatorHost"; }

    /// @brief 转场宿主整体不可缓存 Display List。
    /// 每帧写入 morphing 标记并驱动 `TransitionLayer` 按 `progress` 合成，绘制含副作用且内容每帧
    /// 变化；嵌套时亦须阻止祖先缓存其易变输出。
    /// @return 恒为 false。
    [[nodiscard]] auto can_cache_display_list() const -> bool override { return false; }

    /// @brief 运行时自描述（规格附录 B）。
    /// @return 名为 "NavigatorHost"、子节点策略 "single" 的描述表（无自有属性）。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override {
        return WidgetDescriptor{.name = "NavigatorHost", .children_policy = "single"};
    }

    /// @brief 登记需订阅的信号视图：转场进度 `progress_`。
    /// @param out 输出向量：追加 `&progress_`（裸指针，非拥有），基类据此订阅转场进度变化并重绘。
    auto collect_signals(StateSink &out) -> void override { out.push(progress_); }

    /// @brief 遍历展示子树（换页/转场期间为 `TransitionLayer`，否则为当前页的 Provider 包装）。
    /// @param fn 对每个可见子控件调用一次；展示节点为空（未挂载或空栈）时不调用。
    auto for_each_child(const std::function<void(const Widget &)> &fn) const -> void override {
        if (display_) {
            fn(display_.widget());
        }
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        if (display_) {
            // 登记布局父节点：缓存失效沿布局父链向上传播依赖此链完整。
            // 此前遗漏 → Provider/AppShell 的 layout_parent_ 为 null → 后代 mark_needs_layout
            // 的失效传播到不了 NavigatorHost，其布局缓存永不失效 → 第二次整树重排命中缓存
            // 直接 return，AppShell/BodyView 等动态子控件永不重建（骨架→真实内容切换、banner
            // 出场等依赖重排的逻辑全部失效，表现为内容空白/淡灰）。
            display_.widget().set_layout_parent(this);
            display_.widget().layout(c, ctx);
        }
        return c.constrain(c.max);
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        // 收尾判定只在**非跟手**阶段做：跟手期进度可以被拖到任一端点而会话仍在继续，
        // 此时收层会连同会话一起打断（松手裁决才是唯一出口）。
        if (transitioning_ && !interactive_) {
            const double t = progress_.get();
            // 正向收尾到 1 = 完成（已落栈，rebuild 取到下层页）；反向回到 0 = 取消（栈未动，取到当前页）。
            const bool settled = settling_cancel_ ? t <= 0.0 : t >= 1.0;
            if (settled) {
                // 转场收束：丢弃旧页与合成层，Hero 恢复正常自绘。
                drop_transition_layer();
                rebuild_display();
            }
        }
        hero_reg_->morphing = morphing_tags_;  // 写入本帧 morphing 标记（上一帧计算）。
        if (display_) {
            display_.widget().paint(p, bounds, ctx);
        }
    }

    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext &ctx) -> Widget * override {
        if (edge_swipe_claims(local)) {
            return this;
        }
        if (display_) {
            return display_.widget().hit_test(local, bounds, ctx);
        }
        return nullptr;
    }

    /// @brief 命中链同样委派给展示子树（同 `SingleChild` 的写法）。
    /// 事件派发走的是**命中链**而非 `on_hit_test`：`EventDispatcher::dispatch_mouse`
    /// 取 `Widget::hit_test_chain`，而链的后代部分只经 `on_hit_test_chain` 收集，基类默认
    /// 返回空。若只覆写 `on_hit_test`（那不是这条路径的入口），链恒为空 ⇒ 每次按下都被判为
    /// 「点击空白」（清焦点并 return false），页面内的点击/悬停/拖拽/滚轮全部到不了，导航点击失效。
    /// @param local 命中点（宿主局部坐标）。
    /// @param bounds 本控件绘制区域。
    /// @param ctx 构建上下文。
    /// @return 命中链：带内且手势启用时为只含自身的单点链；否则为展示子树的链；无展示节点时为空。
    auto on_hit_test_chain(const Point &local, const Rect &bounds, const BuildContext &ctx)
        -> std::vector<HitNode> override {
        if (edge_swipe_claims(local)) {
            // 左缘带归本控件：返回自身即最深命中节点，页面不参与本次点击（边缘手势的接管语义）。
            // 与 `Splitter` 的分隔条同写法——基类只在「后代链非空 / 可点击 / 可滚动 / 带 Input 修饰」
            // 之一成立时把自身入链，此处四项皆非，返回空链会让 Press 被判为「点在空白」。
            return std::vector<HitNode>{HitNode{this, weak_from_this(), bounds.origin}};
        }
        return display_ ? display_.widget().hit_test_chain(local, bounds, ctx) : std::vector<HitNode>{};
    }

    /// @brief 指针事件：内置左缘返回手势的识别与跟手驱动。
    ///
    /// 只订阅带内按下之后的整段手势（Press 命中链已由 `on_hit_test_chain` 锁到本控件，派发器
    /// 在 Release 前复用该链）。轴向由 `DragRecognizer` 在超 slop 瞬间锁定：纵向就地放弃，
    /// 横向且位移向右才进入交互态。
    /// @param e 鼠标事件；触摸经 `TouchDispatcher` 合成的鼠标流走同一入口。
    auto on_pointer_event(MouseEvent &e) -> void override {
        if (!edge_swipe_enabled_) {
            Widget::on_pointer_event(e);
            return;
        }
        if (e.action == MouseAction::Press) {
            // `local_position` 由派发器按本控件的全局 origin 折算，即本控件局部坐标。
            edge_tracking_ = !transitioning_ && nav_.can_pop() && edge_swipe_claims(e.local_position);
            edge_velocity_ = 0.0;
            edge_prev_dx_ = 0.0F;
            edge_drag_.reset();
            if (edge_tracking_) {
                edge_drag_.on_mouse(e);
            }
            return;
        }
        if (e.action == MouseAction::Move) {
            if (!edge_tracking_) {
                Widget::on_pointer_event(e);
                return;
            }
            edge_drag_.on_mouse(e);
            const float dx = edge_drag_.delta().x;
            // 速度估计：本事件位移 / 固定 60Hz 采样假设（识别器不持时钟，口径同 `DragToDismiss`）。
            edge_velocity_ = static_cast<double>(dx - edge_prev_dx_) * 60.0;
            edge_prev_dx_ = dx;
            if (!interactive_) {
                if (edge_drag_.axis() == DragAxis::Vertical) {
                    edge_tracking_ = false;  // 纵向手势不劫持返回（本次手势内亦不再转交页面）
                    return;
                }
                if (edge_drag_.is_dragging() && dx > 0.0F) {
                    const double travel = static_cast<double>(size().width);
                    if (travel <= 0.0) {
                        edge_tracking_ = false;
                        return;
                    }
                    edge_travel_ = travel;
                    if (!begin_interactive_pop()) {
                        edge_tracking_ = false;
                        return;
                    }
                }
            }
            if (interactive_) {
                set_interactive_progress(static_cast<double>(dx) / edge_travel_);
            }
            return;
        }
        // Release：进度达阈值，或离手速度达甩动判据，二者取一即判完成。
        if (interactive_) {
            const bool commit =
                progress_.get() >= edge_commit_threshold_ || edge_velocity_ >= AURORA_EDGE_SWIPE_FLING_DP_PER_S;
            finish_interactive_pop(commit);
        }
        edge_tracking_ = false;
        edge_drag_.reset();
    }

    auto on_mount(const BuildContext &ctx) -> void override {
        host_ctx_ = ctx;
        host_mounted_ = true;
        rebuild_display();
    }

    /// @brief 卸载当前展示页（与 `on_mount` 对称）。
    ///
    /// 先落 `host_mounted_ = false`：它同时是「宿主已挂载」的判位与 `rebuild_display` 里「新页要不要补挂」
    /// 的闸，卸载后若还有换页发生，新页不得再挂到这份已失效的 `host_ctx_` 上。
    /// @param ctx 本控件挂载时记录的那份上下文。
    auto on_unmount(const BuildContext &ctx) -> void override {
        (void)ctx;
        host_mounted_ = false;
        host_ctx_ = BuildContext{};
        if (display_) {
            display_.widget().unmount();
        }
    }

    auto tick_gestures(std::chrono::steady_clock::time_point now) -> void override {
        Widget::tick_gestures(now);
        if (display_) {
            display_.widget().tick(now);
        }
    }

  private:
    /// @brief 离场路由的转场配置：声明了 `animated` 就用它自己的形态 / 曲线 / 时长，否则退回历史默认。
    ///
    /// 默认值是 `Fade` + `Curves::ease_in_out()` + 0.3 秒——本批之前 `pop` / `pop_to_root` 恒按此合成，
    /// 若改成「未声明即无转场」，所有既有应用的返回都会从淡出突变为瞬切。缺省只是缺省，声明了就以声明为准。
    /// @return 本轮离场使用的转场配置（`animated` 恒为真：离场必有合成层，只是时长可能极短）。
    [[nodiscard]] auto departing_transition() const -> RouteTransition {
        const RouteTransition &declared = nav_.current().transition();
        if (declared.animated) {
            return declared;
        }
        return RouteTransition{
            .animated = true, .kind = TransitionKind::Fade, .curve = Curves::ease_in_out(), .duration_seconds = 0.3};
    }

    /// @brief 松手收尾：从当前进度按声明曲线续播到目标端点；已在端点则直接收层。
    ///
    /// 收尾段按「当前进度 → 端点」重建补间（而非复用整段 0→1），曲线只作用在剩余行程上，
    /// 时长按剩余比例折算——拖到八成再松手不该再等一整个时长。
    /// @param commit true = 续播到 1（完成），false = 反向回到 0（取消）。
    auto settle_interactive(bool commit) -> void {
        const double from = progress_.get();
        const double end = commit ? 1.0 : 0.0;
        interactive_ = false;
        settling_cancel_ = !commit;
        if (bound_) {
            anim_.remove(ctrl_);
            bound_ = false;
        }
        const double remaining = end > from ? end - from : from - end;
        if (remaining <= 1e-9) {
            drop_transition_layer();
            rebuild_display();
            return;
        }
        ctrl_ = AnimationController{interactive_tr_.duration_seconds * remaining};
        anim_.bind(ctrl_, Tween<double>{from, end, interactive_tr_.curve}, progress_);
        bound_ = true;
        ctrl_.forward(0.0);
        mark_needs_paint();
    }

    /// @brief 中断在途交互态（程序化换页前调用）：丢弃合成层并清交互标记，**不落栈、不重建展示**。
    ///        调用方各自的换页逻辑随后会重建展示。
    auto abort_interactive() -> void {
        if (!interactive_) {
            return;
        }
        drop_transition_layer();
    }

    /// @brief 丢弃合成层与旧页，只清状态（是否重建展示由调用方决定）。
    auto drop_transition_layer() -> void {
        transitioning_ = false;
        interactive_ = false;
        settling_cancel_ = false;
        old_ = Node{};
        interactive_new_ = Node{};
        morphing_tags_.clear();
    }

    /// @brief 左缘带是否由本控件接管命中：开手势、栈可弹、无转场在途、点在带内。
    /// @param local 本控件局部坐标（派发器按本控件全局 origin 折算后的那份）。
    [[nodiscard]] auto edge_swipe_claims(const Point &local) const -> bool {
        if (!edge_swipe_enabled_ || transitioning_ || !nav_.can_pop() || !display_) {
            return false;
        }
        const Size s = size();
        return local.x >= 0.0F && local.x <= static_cast<float>(edge_band_dp_) && local.y >= 0.0F &&
               local.y <= s.height;
    }

    /// @brief 按本次转场配置起播：曲线与时长逐条生效，故控制器与补间随每次切换重建。
    ///
    /// `Animator::bind` 内部会 `drive(c)` 把控制器压进登记表，连续 `bind` 同一控制器会重复推进；
    /// 而 `Animator::remove(c)` 按控制器地址摘除其全部绑定。`ctrl_` 是成员、地址恒不变，
    /// 故「先 remove 再 bind」既能换掉旧曲线，也不会留下第二份推进。
    /// @param tr 本轮转场配置（形态另经 `kind_` 生效；此处消费曲线与时长）。
    auto begin_transition(const RouteTransition &tr) -> void {
        transitioning_ = true;
        interactive_ = false;
        settling_cancel_ = false;
        interactive_new_ = Node{};
        progress_.set(0.0);
        if (bound_) {
            anim_.remove(ctrl_);
            bound_ = false;
        }
        ctrl_ = AnimationController{tr.duration_seconds};
        anim_.bind(ctrl_, Tween<double>{0.0, 1.0, tr.curve}, progress_);
        bound_ = true;
        ctrl_.forward(0.0);
        mark_needs_layout();
    }

    auto rebuild_display() -> void {
        // 跟手期的「新页」是下层页，它尚未成为栈顶（提交才落栈），故取 begin 时缓存的那份；
        // 其余路径恒取当前栈顶。
        Node page = interactive_ ? interactive_new_ : nav_.current_root();
        // 注入 Hero 注册表：把每个页用 Provider 包裹（旧页在上一轮已是包裹页），
        // 页内 Hero 经 Provider 环境读取注册表，常态零开销。
        auto wrap = [&](Node n) -> Node {
            if (!n) {
                return n;
            }
            return Node{Provider<std::shared_ptr<HeroRegistry>>(hero_reg_, std::move(n))};
        };
        if (transitioning_ && old_) {
            auto tl = std::make_shared<TransitionLayer>(wrap(std::move(old_)), wrap(std::move(page)), &progress_, kind_,
                                                        reverse_);
            tl->set_hero_registry(hero_reg_, &morphing_tags_);
            display_ = Node{std::move(tl)};
        } else {
            display_ = wrap(std::move(page));
        }
        if (host_mounted_ && display_) {
            display_.widget().mount(host_ctx_);  // 幂等：已挂载的页不会重复订阅信号
        }
        // 换页自带布局级失效：动画路径由 begin_transition 标脏，而 open_uri 与未开转场的 push 只走到
        // 这里——不标脏则新页要等下一次无关失效（窗口 resize、别的控件标脏）才上屏，表现为「点了没反应」。
        mark_needs_layout();
    }

    Animator &anim_;
    Navigator nav_;
    AnimationController ctrl_{0.3};
    State<double> progress_{0.0};
    Node old_;
    Node display_;
    Node interactive_new_;  ///< 跟手期的下层页（提交前尚未成为栈顶，故单独缓存）
    RouteTransition interactive_tr_{};  ///< 本次交互式转场的形态 / 曲线 / 时长（收尾段重建补间用）
    bool transitioning_ = false;
    bool interactive_ = false;  ///< 跟手阶段（已 begin、尚未 finish 裁决）
    bool settling_cancel_ = false;  ///< 收尾方向为取消（进度回落到 0 时收层）
    TransitionKind kind_ = TransitionKind::Fade;
    bool reverse_ = false;  ///< 本轮滑动方向（压入正向 / 弹出反向；淡入淡出下不生效）。
    bool bound_ = false;
    bool host_mounted_ = false;
    BuildContext host_ctx_;
    // 内置左缘返回手势（缺省关闭）
    DragRecognizer edge_drag_;  ///< 左缘拖拽识别器（slop 与主轴锁定由它判定）
    bool edge_swipe_enabled_ = false;  ///< 是否由本控件接管左缘带
    double edge_band_dp_ = AURORA_EDGE_SWIPE_BAND_DP;  ///< 左缘带宽度（逻辑 dp）
    double edge_commit_threshold_ = 0.5;  ///< 松手裁决的进度阈值
    bool edge_tracking_ = false;  ///< 本次按下是否落在带内并由本控件跟踪
    double edge_travel_ = 1.0;  ///< 本次手势的行程（起手时的宿主宽度，逻辑 dp）
    double edge_velocity_ = 0.0;  ///< 离手速度（主轴，逻辑 dp/s；固定 60Hz 采样假设）
    float edge_prev_dx_ = 0.0F;  ///< 上一次 Move 的主轴位移（速度估计用）
    // Hero 注册表（注入子树环境）。
    std::shared_ptr<HeroRegistry> hero_reg_ = std::make_shared<HeroRegistry>();
    std::unordered_set<std::string> morphing_tags_;  ///< 上一帧计算出的 morphing tag 集合（覆盖层填充）。
};

}  // namespace aurora
