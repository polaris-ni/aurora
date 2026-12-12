#include "aurora/event/dispatcher.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <ranges>
#include <utility>

#include "aurora/event/keycode.h"

namespace aurora {

auto EventDispatcher::dispatch(Widget &root, MouseEvent &e, FocusManager *fm) -> bool {
    // 便捷封装：委托给「进程内持久」的实例，从而保留跨事件的指针捕获
    // （按下后即使光标移出窗口/落入重叠兄弟控件，Move/Release 仍持续派发给同一目标）。
    // 指针捕获表仍以「实例成员」形式存在（非全局静态），避免控件按值/栈管理时缓存悬空 Widget*；
    // 持久单例仅在进程内共享，单线程 UI 下安全。需要独立隔离的派发域时仍可用实体实例 dispatch_mouse。
    static EventDispatcher s_inst;
    return s_inst.dispatch_mouse(root, e, fm);
}

namespace {
// 沿命中链自最深（链尾）向根（链头）派发；全局坐标换算为各控件本地坐标。
// 只读命中链（仅写 e.local_position），故取 const 引用：调用方可直接复用捕获表中的链，
// 无需为每个 Move 事件整条深拷贝。
auto deliver_chain(const std::vector<HitNode> &chain, MouseEvent &e) -> void {
    const Point global = e.position;
    for (const auto &it : std::views::reverse(chain)) {
        // 控件可能已被虚拟列表回收（命中链持有生命周期守卫）：失效则安全跳过。
        // keepalive 必须活到 on_pointer_event 返回之后：用户 on_click 回调可能重建
        // 页面并丢掉该控件的最后一个强引用，而返回后控件还要写自己的 pressed_ 等成员。
        std::shared_ptr<Widget> keepalive;
        Widget *sp = it.lock(keepalive);
        if (sp == nullptr) {
            continue;
        }
        e.local_position = global - it.origin;
        sp->on_pointer_event(e);
        if (e.is_handled) {
            break;
        }
    }
}

// Press 时的焦点归属：自最深命中向根找第一个可获焦控件（点到不可获焦的装饰子控件
// 时归属其可获焦祖先，如按钮内的图标）；整条链都不可获焦返回 nullptr。
[[nodiscard]] auto focus_target_of(const std::vector<HitNode> &chain) -> Widget * {
    for (const auto &it : std::views::reverse(chain)) {
        // focusable() 是对控件的解引用调用，须在调用期间持住强引用（见 HitNode::lock）。
        std::shared_ptr<Widget> keepalive;
        Widget *sp = it.lock(keepalive);
        if (sp == nullptr) {
            continue;
        }
        if (sp->focusable()) {
            return sp;
        }
    }
    return nullptr;
}
}  // namespace

auto EventDispatcher::update_hover(const std::vector<HitNode> &chain) -> void {
    // 命中链 diff：旧链有、新链无 → 离开；新链有、旧链无 → 进入。链长度通常 ≤ 几十，
    // 线性查找足够；先发离开再发进入，与主流框架 enter/leave 顺序一致。
    // 控件以生命周期守卫持有：若某控件已在两次 hover 之间被虚拟列表回收（如 LazyList
    // 滚动复用子项），守卫失效，lock 返回空即跳过，绝不解引用悬垂指针（避免 use-after-free）。
    // 取到存活控件后仍须把强引用持到通知回调返回之后：回调可能丢掉该控件最后一个强引用，
    // 而返回后基类 on_hover_change 还要写自身状态位。
    auto contains = [](const std::vector<HitNode> &c, const Widget *w) -> bool {
        if (w == nullptr) {
            return false;
        }
        return std::ranges::any_of(c, [w](const HitNode &n) -> bool { return n.get() == w; });
    };
    for (const HitNode &old_n : hover_chain_) {
        std::shared_ptr<Widget> keepalive;  // 离开回调可能销毁该控件，须持强引用跨越调用
        Widget *sp = old_n.lock(keepalive);
        if (sp == nullptr) {
            continue;  // 已回收，跳过离开通知
        }
        if (!contains(chain, sp)) {
            sp->on_hover_change(false);
        }
    }
    for (const HitNode &new_n : chain) {
        std::shared_ptr<Widget> keepalive;  // 进入回调同理
        Widget *sp = new_n.lock(keepalive);
        if (sp == nullptr) {
            continue;
        }
        if (!contains(hover_chain_, sp)) {
            sp->on_hover_change(true);
        }
    }
    hover_chain_ = chain;

    // 悬停光标解析与下发：只在形状变化时回调 handler（避免每个 Move 事件都打平台光标 API）。
    const CursorShape want = resolve_cursor(chain);
    if (!cursor_emitted_ || want != current_cursor_) {
        current_cursor_ = want;
        cursor_emitted_ = true;
        if (cursor_handler_) {
            cursor_handler_(want);
        }
    }
}

auto EventDispatcher::resolve_cursor(const std::vector<HitNode> &chain) -> CursorShape {
    // 自最深（链尾）向根（链头）回溯：内层控件的光标声明覆盖外层容器。
    // 优先级：修饰链 CursorNode > Widget::cursor_shape() 虚钩子 > 含 Clickable → PointingHand。
    for (const auto &it : std::views::reverse(chain)) {
        // modifier() 返回控件成员的引用，须把强引用持住直到整段读取与虚钩子调用结束。
        std::shared_ptr<Widget> keepalive;
        const Widget *sp = it.lock(keepalive);
        if (sp == nullptr) {
            continue;  // 守卫已失效或控件已在跨事件间被回收，安全跳过
        }
        const Modifier &mod = sp->modifier();
        if (const auto declared = mod.cursor_shape()) {
            return *declared;
        }
        if (const auto hook = sp->cursor_shape()) {
            return *hook;
        }
        if (mod.has_clickable()) {
            return CursorShape::PointingHand;
        }
    }
    return CursorShape::Arrow;
}

auto ClickTracker::key_of(const MouseEvent &e) -> std::uint64_t {
    // 指针 id 可能为任意 int（含 -1 哨兵）：整体 +1 偏移后转无符号，避免负值与鼠标哨兵撞键。
    const int raw = e.pointer_id.has_value() ? e.pointer_id.value() : -1;
    const auto pointer = static_cast<std::uint32_t>(raw + 1);
    return (static_cast<std::uint64_t>(e.button) << 32U) | static_cast<std::uint64_t>(pointer);
}

auto ClickTracker::resolve(MouseEvent &e, std::uint32_t window_ms, float radius_dp) -> void {
    const auto key = key_of(e);

    // 只有 Press 参与连击计数；Release / Move 恒为 1（抬起只是把本次点击标记「已完成」）。
    if (e.action != MouseAction::Press) {
        e.click_count = 1;
        if (e.action == MouseAction::Release) {
            // 完成点：只推进时刻与坐标，**保留 Press 阶段累加出的序号**（不写 count）。
            // 若在此把 count 覆成 1，下一次 Press 便永远只能算出 2，连击序列到不了 3。
            // 坐标取窗口逻辑坐标 `position`，不用 `local_position`（后者随命中链逐控件改写）。
            auto &last = last_clicks_[key];
            last.at = std::chrono::steady_clock::now();
            last.position = e.position;
        }
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const auto it = last_clicks_.find(key);
    if (it == last_clicks_.end()) {
        last_clicks_.emplace(key, LastClick{.at = now, .position = e.position, .count = 1});
        e.click_count = 1;
        return;
    }

    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.at).count();
    const float dx = e.position.x - it->second.position.x;
    const float dy = e.position.y - it->second.position.y;
    // window_ms == 0 表示「关闭连击判定」：任何间隔都不累加。取严格大于 0 而非依赖
    // `elapsed_ms <= 0` 的边界——同一毫秒内的两次点击实测 elapsed 恰为 0，靠 <= 会误判为命中。
    const bool within_window =
        window_ms > 0U && elapsed_ms >= 0 && std::cmp_less_equal(static_cast<std::uint64_t>(elapsed_ms), window_ms);
    const bool within_radius = std::sqrt((dx * dx) + (dy * dy)) <= radius_dp;

    if (within_window && within_radius) {
        // 累加并封顶：更快的连续点击仍记 AURORA_MAX_CLICK_COUNT，供「三击选整段」使用。
        const auto next = static_cast<std::uint8_t>(std::min<int>(it->second.count + 1, AURORA_MAX_CLICK_COUNT));
        it->second.count = next;
        it->second.at = now;
        it->second.position = e.position;
        e.click_count = next;
        return;
    }

    // 超窗或位移过大：重置为一次全新点击序列的起点。
    it->second.at = now;
    it->second.position = e.position;
    it->second.count = 1;
    e.click_count = 1;
}

auto EventDispatcher::dispatch_mouse(Widget &root, MouseEvent &e, FocusManager *fm) -> bool {
    FocusManager *prev = current_focus_manager();
    set_current_focus_manager(fm);
    // 连击序号在派发前集中写入：后端不参与判定，五个后端与触控合成路径共用同一口径。
    click_tracker_.resolve(e, click_window_ms, click_radius_dp);
    const int key = e.pointer_id.has_value() ? e.pointer_id.value() : AURORA_MOUSE_CAPTURE_KEY;
    const Rect root_rect{.origin = Point(), .size = root.size()};

    // Press：命中后缓存命中链（指针捕获），后续 Move/Release 即使命中失败也复用。
    if (e.action == MouseAction::Press) {
        auto chain = root.hit_test_chain(e.position, root_rect, BuildContext{});
        if (chain.empty()) {
            // 点击空白：标准 UI 惯例为清除当前焦点（blur）——旧焦点控件收到
            // on_focus_change(false)，Text 据此清除选区高亮。
            if (fm != nullptr) {
                fm->clear();
            }
            set_current_focus_manager(prev);
            return false;
        }
        if (fm != nullptr) {
            // 最近可获焦目标获焦；整条链都不可获焦则清焦点（set_focus(nullptr)），
            // 与点击空白同义——否则点到纯展示容器时旧焦点/选区残留不消。
            // 到达方式记 Pointer：指针点击不出基类统一焦点环（此刻已有 pressed 反馈，再画一圈会被
            // 读成控件自带边框），见 Widget::focus_ring_shown 与 specification/05 §4.4。
            fm->set_focus(focus_target_of(chain), FocusDirection::Forward, FocusArrival::Pointer);
        }
        deliver_chain(chain, e);
        pointer_capture_[key] = std::move(chain);
        set_current_focus_manager(prev);
        return true;
    }

    // Move / Release：已对当前指针建立捕获则复用缓存命中链（无视实时命中测试），
    // 使光标移出根/窗口外、或落入重叠兄弟控件时仍连续派发给按下时的目标。
    const auto cit = pointer_capture_.find(key);
    if (cit != pointer_capture_.end()) {
        if (e.action == MouseAction::Release) {
            // Release 会解除捕获：先把链移出（不拷贝），再擦除表项，最后以引用派发。
            std::vector<HitNode> chain = std::move(cit->second);
            pointer_capture_.erase(cit);
            deliver_chain(chain, e);
        } else {
            // Move：捕获链原样复用，省掉每个移动事件的整链深拷贝（含 weak_ptr 守卫）。
            deliver_chain(cit->second, e);
        }
        set_current_focus_manager(prev);
        return true;
    }

    // 无捕获（悬停 Move、或窗口外 Release 而无前置 Press）：走常规命中测试。
    // 注意：鼠标 Release 不在此切换焦点（与原 EventDispatcher 行为一致，焦点仅在
    // Press 时转移），否则拖选结束落在邻行/窗口外时焦点被抢走、选区被清空。
    auto chain = root.hit_test_chain(e.position, root_rect, BuildContext{});
    if (e.action == MouseAction::Move) {
        update_hover(chain);  // 悬停追踪：空链也要 diff（光标移到空白/窗外 → 清除旧悬停）
    }
    if (chain.empty()) {
        set_current_focus_manager(prev);
        return false;
    }
    deliver_chain(chain, e);
    set_current_focus_manager(prev);
    return true;
}

// ---- 多点触控派发：拆为「① 命中链解析 / ② 原始流广播 / ③ 手势流冒泡」三步 ----
namespace {

/// @brief 单触点的路由结果：本帧命中链 + 合成手势动作。
///        命中链按共享只读视图持有：活跃期 Move 只增引用计数，不再整条深拷贝。
struct TouchRoute {
    std::shared_ptr<const std::vector<HitNode>> chain;
    MouseAction action = MouseAction::Move;
};

// ① 命中链解析 + 指针捕获维护：按下时命中并缓存整条链，活跃期复用，抬起即清除。
[[nodiscard]] auto route_touch_point(Widget &root, const Rect &root_rect,
                                     std::unordered_map<int, std::shared_ptr<const std::vector<HitNode>>> &capture,
                                     const TouchPoint &p) -> TouchRoute {
    TouchRoute r;
    const auto cit = capture.find(p.id);
    const bool was_down = (cit != capture.end());
    if (p.is_active) {
        if (was_down) {
            r.chain = cit->second;  // 活跃期复用缓存链（共享读，不复制命中链）
            r.action = MouseAction::Move;
            return r;
        }
        // 首次按下：命中测试并缓存整条命中链（指针捕获）。
        auto hit = root.hit_test_chain(p.position, root_rect, BuildContext{});
        r.action = MouseAction::Press;
        if (!hit.empty()) {
            r.chain = std::make_shared<const std::vector<HitNode>>(std::move(hit));
            capture[p.id] = r.chain;
        }
        return r;
    }
    // 已抬起：取出并清除捕获链（抬起即清，避免悬空）。
    if (was_down) {
        r.chain = std::move(cit->second);
        capture.erase(cit);
    }
    r.action = MouseAction::Release;
    return r;
}

// ② 原始多点流：把完整 TouchEvent 交给整条命中链（touch() 修饰器 / PinchRecognizer 消费），全链广播不截断。
auto broadcast_touch(const std::vector<HitNode> &chain, TouchEvent &e) -> void {
    for (const auto &it : std::views::reverse(chain)) {
        std::shared_ptr<Widget> keepalive;  // 回调可能销毁该控件，须持强引用跨越调用
        Widget *sp = it.lock(keepalive);
        if (sp == nullptr) {
            continue;  // 控件已被回收，安全跳过
        }
        sp->on_pointer_event(e);
    }
}

// ③ 手势流：按当前触点合成 MouseEvent（携带 pointer_id）驱动 Draggable/LongPress/Clickable，冒泡至被消费。
auto deliver_synthesized(const std::vector<HitNode> &chain, const TouchPoint &p, MouseAction action,
                         std::uint8_t click_count) -> void {
    MouseEvent me;
    me.action = action;
    me.position = p.position;
    me.button = MouseButton::Left;
    me.pointer_id = p.id;
    me.click_count = click_count;
    for (const auto &it : std::views::reverse(chain)) {
        std::shared_ptr<Widget> keepalive;  // 同 ②：回调可能销毁该控件，须持强引用跨越调用
        Widget *sp = it.lock(keepalive);
        if (sp == nullptr) {
            continue;  // 控件已被回收，安全跳过
        }
        me.local_position = p.position - it.origin;
        sp->on_pointer_event(me);
        if (me.is_handled) {
            break;  // 某级消费即停止冒泡
        }
    }
}

}  // namespace

auto TouchDispatcher::dispatch(Widget &root, TouchEvent &e, FocusManager *fm) -> bool {
    FocusManager *prev = current_focus_manager();
    set_current_focus_manager(fm);
    bool any = false;
    const Rect root_rect{.origin = Point(), .size = root.size()};

    for (const TouchPoint &p : e.points) {
        const TouchRoute route = route_touch_point(root, root_rect, pointer_capture_, p);
        if (!route.chain || route.chain->empty()) {
            continue;  // 抬起的悬空点 / 完全未命中
        }
        any = true;

        // Press 时把焦点交给命中链上最近的「可聚焦」控件（与 MouseEvent 路径一致）；
        // 整条链不可获焦则清焦点（点到纯展示区域时旧选区不残留）。
        if (route.action == MouseAction::Press && fm != nullptr) {
            fm->set_focus(focus_target_of(*route.chain), FocusDirection::Forward, FocusArrival::Pointer);
        }
        broadcast_touch(*route.chain, e);
        // 合成事件同样过一遍连击判定（双 tap 语义）：与鼠标路径共用同一状态机与阈值口径，
        // 触点 id 天然提供「同一指针」判据，多指并发时各自独立计数。
        MouseEvent synth;
        synth.action = route.action;
        synth.position = p.position;
        synth.button = MouseButton::Left;
        synth.pointer_id = p.id;
        click_tracker_.resolve(synth, click_window_ms, click_radius_dp);
        deliver_synthesized(*route.chain, p, route.action, synth.click_count);
    }

    set_current_focus_manager(prev);
    return any;
}

// ---- 键盘事件派发：拆为「按键分类 / 修饰键合并 / 快捷键匹配 / 焦点路由」四步 ----
namespace {

// ① 按键分类：把 aurora 逻辑键归入少数语义类别，供后续步骤分流。
enum class KeyCategory : std::uint8_t { Other, Tab, Arrow, Activate };

[[nodiscard]] auto classify_key(const KeyEvent &e) -> KeyCategory {
    switch (static_cast<KeyCode>(e.key)) {
        case KeyCode::Tab:
            return KeyCategory::Tab;
        case KeyCode::ArrowUp:
        case KeyCode::ArrowDown:
        case KeyCode::ArrowLeft:
        case KeyCode::ArrowRight:
            return KeyCategory::Arrow;
        case KeyCode::Enter:
        case KeyCode::Space:
            return KeyCategory::Activate;
        default:
            return KeyCategory::Other;
    }
}

// ② 修饰键合并：把位掩码修饰键归并为命名标志，供快捷键匹配派生导航意图（如 Shift+Tab 后退）。
struct MergedModifiers {
    bool shift = false;
    bool control = false;
    bool alt = false;
    bool meta = false;
};

[[nodiscard]] auto merge_modifiers(const KeyEvent &e) -> MergedModifiers {
    return MergedModifiers{
        .shift = (static_cast<unsigned>(e.modifiers & ModifierKey::Shift) != 0U),
        .control = (static_cast<unsigned>(e.modifiers & ModifierKey::Control) != 0U),
        .alt = (static_cast<unsigned>(e.modifiers & ModifierKey::Alt) != 0U),
        .meta = (static_cast<unsigned>(e.modifiers & ModifierKey::Meta) != 0U),
    };
}

// ③ 快捷键匹配：Tab / 方向键 / Enter·Space 的全局快捷键。命中并消费返回 is_handled_ 结果；
// 否则返回 nullopt，交由焦点路由把事件交给当前焦点控件（如文本框内部光标/选区）。
// Tab / 方向键 / 激活键各有一个「控件优先」钩子（`Widget::wants_tab_keys()` /
// `wants_navigation_keys()` / `wants_activation_keys()`）：覆写者先经 `on_key_event` 观察按键，
// 未消费才回落全局语义。
[[nodiscard]] auto match_shortcut(KeyEvent &e, FocusManager &fm, KeyCategory cat, const MergedModifiers &mods)
    -> std::optional<bool> {
    if (e.action != KeyAction::Down) {
        return std::nullopt;  // 仅按下阶段匹配快捷键；释放等交给焦点控件
    }
    switch (cat) {
        case KeyCategory::Tab: {  // Tab 序导航：Shift+Tab 后退，否则前进（specification/05-event-navigation.md §4）
            // 控件优先：声明 `wants_tab_keys()` 的复合控件（字段分组跳转 / 同级折叠切换等）先观察
            // Tab，消费即止；未消费再回落焦点序遍历（与 Arrow / Activate 分支的 opt-in 钩子同构）。
            if (Widget *focused = fm.focused(); focused != nullptr && focused->wants_tab_keys()) {
                focused->on_key_event(e);
                if (e.is_handled) {
                    return true;
                }
            }
            fm.move_focus(mods.shift ? FocusDirection::Backward : FocusDirection::Forward);
            e.is_handled = true;
            return true;
        }
        case KeyCategory::Arrow: {
            auto dir = FocusDirection::Forward;
            switch (static_cast<KeyCode>(e.key)) {
                case KeyCode::ArrowUp:
                    dir = FocusDirection::Up;
                    break;
                case KeyCode::ArrowDown:
                    dir = FocusDirection::Down;
                    break;
                case KeyCode::ArrowLeft:
                    dir = FocusDirection::Left;
                    break;
                case KeyCode::ArrowRight:
                    dir = FocusDirection::Right;
                    break;
                default:
                    return std::nullopt;
            }
            // 控件优先：声明 `wants_navigation_keys()` 的复合控件（列表光标 / 键盘重排等）先观察方向键，
            // 消费即止；未消费再回落几何焦点导航（与下方 Activate 分支的 wants_activation_keys 同构）。
            if (Widget *focused = fm.focused(); focused != nullptr && focused->wants_navigation_keys()) {
                focused->on_key_event(e);
                if (e.is_handled) {
                    return true;
                }
            }
            if (fm.move_focus(dir)) {
                e.is_handled = true;
                return true;
            }
            // 方向键但焦点未能移动：继续交给焦点控件（如文本框内部光标移动）
            return std::nullopt;
        }
        case KeyCategory::Activate: {  // Enter/Space 激活当前焦点控件（触发 click）
            Widget *focused = fm.focused();
            if (focused == nullptr) {
                return std::nullopt;  // 无焦点控件则不消费
            }
            // 自带激活键语义的控件（文本录入）：先经键盘入口观察 Enter，未消费再回落激活。
            if (focused->wants_activation_keys()) {
                focused->on_key_event(e);
                if (e.is_handled) {
                    return true;
                }
            }
            focused->activate();
            e.is_handled = true;
            return true;
        }
        default:
            return std::nullopt;
    }
}

// ④ 焦点路由：无匹配快捷键时把事件交给当前焦点控件处理（文本输入等）。
[[nodiscard]] auto route_to_focused(KeyEvent &e, Widget *focused) -> bool {
    if (focused == nullptr) {
        return false;
    }
    focused->on_key_event(e);
    return e.is_handled;
}

}  // namespace

auto EventDispatcher::dispatch(Widget & /*root*/, KeyEvent &e, FocusManager &fm) -> bool {
    FocusManager *prev = current_focus_manager();
    set_current_focus_manager(&fm);

    // ① 作用域根优先观察按键：模态层的 Esc / 默认动作在快捷键与焦点路由之前兑现。
    if (e.action == KeyAction::Down) {
        if (Widget *scope = fm.scope_subtree(); scope != nullptr) {
            scope->on_scope_key(e);
            if (e.is_handled) {
                set_current_focus_manager(prev);
                return true;
            }
        }
    }
    // ② 按键分类
    const KeyCategory cat = classify_key(e);
    // ③ 修饰键合并
    const MergedModifiers mods = merge_modifiers(e);
    // ④ 快捷键匹配：Tab/方向/激活；命中并消费则直接返回。
    if (const auto handled = match_shortcut(e, fm, cat, mods); handled.has_value()) {
        set_current_focus_manager(prev);
        return handled.value();
    }
    // ⑤ 焦点路由：无匹配快捷键则交给当前焦点控件。
    const bool result = route_to_focused(e, fm.focused());
    set_current_focus_manager(prev);
    return result;
}

auto EventDispatcher::dispatch(Widget &root, ScrollEvent &e) -> bool {
    // 滚轮沿命中链自最深（链尾）向根（链头）找可滚动者派发——与 CSS/Flutter 语义一致：
    // 滚轮归属「最近可滚动祖先」，可点击子控件（Button 等）不拦截滚轮；嵌套时最深滚动者优先。
    // 消费方经 ScrollEvent::remaining_y 回传未吃尽的余量（到顶/到底 clamp 后的剩余增量），
    // 派发器据此把余量作为新请求继续交给更浅一层可滚动祖先——嵌套滚动协调（内层滚到端点
    // 后外层接手）。不写 remaining_y 的 handler 视为全量消费（默认 0），与旧「一次性消费、
    // 不冒泡」约定逐位兼容。
    // 链路依赖：Overflow::Scroll 控件自身保证入链（Widget::hit_test_chain 的滚动区认领）。
    std::vector<HitNode> chain =
        root.hit_test_chain(e.position, Rect{.origin = Point{}, .size = root.size()}, BuildContext{});
    bool has_scrollable = false;
    for (const auto &it : std::views::reverse(chain)) {
        // 命中链节点可能已被虚拟列表回收：先按守卫判活，再在整跳派发期间持住强引用
        // （on_scroll 回调可能重建页面、丢掉本控件最后一个强引用）。
        std::shared_ptr<Widget> keepalive;
        Widget *w = it.lock(keepalive);
        if (w == nullptr || !w->wants_scroll()) {
            continue;
        }
        has_scrollable = true;
        e.remaining_y = 0.0F;  // 每跳重置：消费方不声明余量即视为全量吃掉
        w->on_scroll(e);
        if (e.remaining_y == 0.0F) {
            return true;
        }
        e.delta_y = e.remaining_y;  // 余量作为新请求上冒
    }
    if (has_scrollable) {
        return true;  // 链上可滚动者全部吃到端点仍有剩：无人接手，就此止步
    }
    // 兜底（兼容既有行为）：链上无可滚动者（如自定义 on_scroll 的非滚动控件、
    // 或命中点在滚动区之外）→ 回落点命中目标直接派发，不冒泡。
    Widget *target = hit_test(root, e.position);
    if (target == nullptr) {
        return false;
    }
    target->on_scroll(e);
    return true;
}

namespace {
/// @brief 把「源建议动作」与「目标接受动作」求交：两侧都是单动作枚举，交集要么是该动作、要么是 None。
/// @param proposed 源建议的动作（`None` = 源未表态，此时以目标为准）。
/// @param accepted 目标接受的动作（`None` = 不接受）。
/// @return 交集动作；任一侧不接受、或两侧表态冲突时为 `DragAction::None`。
[[nodiscard]] auto intersect_drag_action(DragAction proposed, DragAction accepted) -> DragAction {
    if (accepted == DragAction::None) {
        return DragAction::None;  // 目标不接受：无论源建议什么都无从执行
    }
    if (proposed == DragAction::None) {
        return accepted;  // 源未表态：目标的意愿即结果
    }
    return (proposed == accepted) ? accepted : DragAction::None;  // 两侧表态冲突：无共同动作
}
}  // namespace

auto EventDispatcher::dispatch(Widget &root, SystemDropEvent &e) -> bool {
    Widget *target = hit_test(root, e.position);
    if (target == nullptr) {
        return false;
    }
    // enter / over 是「询问」态：先问目标接不接受，把结果折进 allowed 供宿主决定 OS 光标反馈。
    // 该查询在 over 态按指针采样频率发生，故只做这一次调用、不触碰布局。
    if (e.phase == SystemDropPhase::Enter || e.phase == SystemDropPhase::Over) {
        e.allowed = intersect_drag_action(e.proposed, target->query_system_drag_accept(e.formats));
    }
    // 拖入自动滚边：Over 态把落点交给命中链上最近可滚动祖先（由后者按帧推进，见
    // Widget::on_system_drag_auto_scroll）；Leave / Drop 态收车。Leave 的落点可能在窗口外
    // 导致命中落空——此时收车由滚动祖先的新鲜度超时兜底（DragAutoScroll::advance）。
    if (e.phase == SystemDropPhase::Over) {
        target->on_system_drag_auto_scroll(e.position);
    } else if (e.phase == SystemDropPhase::Leave || e.phase == SystemDropPhase::Drop) {
        target->on_system_drag_auto_scroll(std::nullopt);
    }
    target->on_system_drop(e);
    return e.is_handled;
}

auto EventDispatcher::dispatch(Widget & /*root*/, TextInputEvent &e, FocusManager &fm) -> bool {
    FocusManager *prev = current_focus_manager();
    set_current_focus_manager(&fm);
    Widget *focused = fm.focused();
    if (focused == nullptr) {
        set_current_focus_manager(prev);  // 与其余出口一致：不得把 &fm 泄漏到调用者作用域之外
        return false;
    }
    focused->on_text_input(e);
    set_current_focus_manager(prev);
    return e.is_handled;
}

auto EventDispatcher::dispatch(Widget & /*root*/, TextCompositionEvent &e, FocusManager &fm) -> bool {
    FocusManager *prev = current_focus_manager();
    set_current_focus_manager(&fm);
    Widget *focused = fm.focused();
    if (focused == nullptr) {
        set_current_focus_manager(prev);
        return false;
    }
    focused->on_text_composition(e);
    set_current_focus_manager(prev);
    return e.is_handled;
}

}  // namespace aurora
