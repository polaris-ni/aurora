#include "aurora/event/focus.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace aurora {

namespace {
/// @brief 派发期间当前焦点管理器的线程本地槽位（嵌套派发由调用方配对复原）。
///
/// 以「函数内 `thread_local` + 访问器」提供，而非命名空间级可变全局变量：该状态是
/// **派发上下文**（进入派发时设置、退出时复原），且指向的 `FocusManager` 必须可写
/// （`set_focus` / `move_focus` 会改焦点），因此既无法改为 const，也不该暴露为全局。
[[nodiscard]] auto focus_manager_slot() noexcept -> FocusManager *& {
    thread_local FocusManager *slot = nullptr;
    return slot;
}

/// @brief 兜底焦点管理器注册表（供派发栈外的动作通道取用，见 `resolve_focus_manager`）。
///
/// 按**控件根**缓存一份 `FocusManager`：根通常由 `Node` 以 `shared_ptr` 持有，故以
/// `weak_ptr` 为键并在每次解析时清理已失效条目（避免根销毁后残留悬垂键与泄漏）。
/// 未由 `shared_ptr` 持有的根（栈/成员对象，`weak_from_this()` 恒空）无法安全键控，
/// 退化为共享单实例——单线程 UI 模型下该形态只见于测试，行为仍正确。
struct FallbackRegistry {
    std::vector<std::pair<std::weak_ptr<Widget>, std::unique_ptr<FocusManager>>> by_root;
    FocusManager unowned_root;

    [[nodiscard]] auto resolve(Widget &root) -> FocusManager * {
        std::weak_ptr<Widget> const guard = root.weak_from_this();
        if (guard.lock() == nullptr) {
            unowned_root.set_root(&root);
            return &unowned_root;
        }
        std::erase_if(by_root, [](const auto &entry) -> bool { return entry.first.expired(); });
        for (auto &entry : by_root) {
            if (entry.first.lock().get() == &root) {
                entry.second->set_root(&root);
                return entry.second.get();
            }
        }
        auto fm = std::make_unique<FocusManager>();
        fm->set_root(&root);
        FocusManager *raw = fm.get();
        by_root.emplace_back(guard, std::move(fm));
        return raw;
    }
};

[[nodiscard]] auto fallback_registry() -> FallbackRegistry & {
    static FallbackRegistry registry;  // NOLINT
    return registry;
}

/// @brief 宿主权威焦点管理器的按根绑定表（见 `resolve_focus_manager`）。
///
/// 与兜底注册表分家：兜底实例按根缓存但**不与宿主共用**作用域栈（压栈压到它，派发器遍历的仍是
/// 宿主那份 ⇒ 模态层打开后 Tab 仍逃逸）；本表登记的是宿主持有的那一份，只做「根 → 实例」的弱引用
/// 映射，不拥有实例。宿主（`WindowHost`）建树时登记、拆树时注销。
struct RootFocusBinding {
    std::weak_ptr<Widget> owner;  ///< `shared_ptr` 持有的根：随根回收自动失效（`owned == true` 时作判据）
    Widget *raw = nullptr;  ///< 根控件裸指针：`owned == false`（栈/成员根）时的比对键
    FocusManager *fm = nullptr;  ///< 宿主权威实例（非拥有）
    bool owned = false;  ///< 根是否由 `shared_ptr` 持有（决定清理判据走 `owner.expired()` 还是 `raw` 比对）
};

[[nodiscard]] auto root_focus_bindings() -> std::vector<RootFocusBinding> & {
    static std::vector<RootFocusBinding> bindings;  // NOLINT
    return bindings;
}

/// @brief 某控件根的布局父链上是否含有 `key`（含自身）。
/// @param w 起点控件。
/// @param key 待匹配的根控件。
/// @return `key` 在 `w` 自身的布局父链上为 true。
/// @note 判据是「链上含该根」而非「链顶等于该根」：宿主登记的根（`Scene` 应用根）与实际链顶
///       （`Window` 的安全区下沉壳）可以差一层，按链顶精确比对会漏匹配。
auto on_layout_chain(const Widget &w, const Widget *key) -> bool {
    for (const Widget *p = &w; p != nullptr; p = p->layout_parent()) {
        if (p == key) {
            return true;
        }
    }
    return false;
}
}  // namespace

auto current_focus_manager() noexcept -> FocusManager * { return focus_manager_slot(); }

auto set_current_focus_manager(FocusManager *fm) noexcept -> void { focus_manager_slot() = fm; }

auto resolve_focus_manager(Widget &w) -> FocusManager * {
    if (FocusManager *active = current_focus_manager(); active != nullptr) {
        return active;
    }
    // 宿主权威实例优先于兜底实例：栈外动作必须压/弹宿主那一份作用域栈，否则焦点陷阱对被派发器
    // 无效（症状见 `detail::bind_root_focus_manager` 的注释）。先清理已回收的根再匹配。
    auto &bindings = root_focus_bindings();
    std::erase_if(bindings, [](const RootFocusBinding &b) -> bool { return b.owned && b.owner.expired(); });
    for (const RootFocusBinding &binding : bindings) {
        if (binding.fm != nullptr && on_layout_chain(w, binding.raw)) {
            return binding.fm;
        }
    }
    Widget *root = &w;
    for (Widget *p = root->layout_parent(); p != nullptr; p = root->layout_parent()) {
        root = p;
    }
    return fallback_registry().resolve(*root);
}

namespace detail {

auto bind_root_focus_manager(Widget &root, FocusManager *fm) -> void {
    if (fm == nullptr) {
        unbind_root_focus_manager(root);
        return;
    }
    auto &bindings = root_focus_bindings();
    std::erase_if(bindings, [](const RootFocusBinding &b) -> bool { return b.owned && b.owner.expired(); });
    for (RootFocusBinding &binding : bindings) {
        if (binding.raw == &root) {
            binding.fm = fm;  // 同根重登：后写者生效（换宿主重挂同一根树的形态）
            return;
        }
    }
    const std::shared_ptr<Widget> guard = root.weak_from_this().lock();
    bindings.push_back(RootFocusBinding{.owner = guard, .raw = &root, .fm = fm, .owned = guard != nullptr});
}

auto unbind_root_focus_manager(Widget &root) -> void {
    auto &bindings = root_focus_bindings();
    std::erase_if(bindings, [&root](const RootFocusBinding &b) -> bool {
        return b.raw == &root || (b.owned && b.owner.expired());
    });
}

}  // namespace detail

auto FocusManager::set_root(Widget *root) -> void { root_ = root; }

auto FocusManager::live_focused() const -> Widget * {
    if (focused_guarded_) {
        return focused_guard_.lock().get();  // 由 shared_ptr 持有：回收后为 nullptr
    }
    return focused_;  // 栈/成员对象：生命周期由持有者保证
}

auto FocusManager::focused() const -> Widget * { return live_focused(); }

auto FocusManager::has_focus(const Widget *w) const -> bool { return w != nullptr && w == live_focused(); }

auto FocusManager::request_focus(Widget *w) -> void {
    // 控件自主请求焦点**不改变**本次焦点的到达方式：指针按下的派发里，派发器已先把 Pointer 记到被点
    // 控件（EventDispatcher::dispatch_mouse），控件随后在自己的 on_pointer_event 里再调本入口
    // （TextInput / Spin 值区 / Text 选区等自带焦点语义的控件都这么做）。若此处恒按 Programmatic
    // 覆盖，同一次点击就会因「谁先改焦点」给出不同观感——点按钮无环、点 Spin 值区有环。
    // 已是当前焦点即沿用其到达方式；首次获焦仍按保守可见处理。
    const FocusArrival keep = (w != nullptr && w == live_focused()) ? w->focus_arrival() : FocusArrival::Programmatic;
    set_focus(w, FocusDirection::Forward, keep);
}

auto FocusManager::set_focus(Widget *w, FocusDirection /*reason*/, FocusArrival arrival) -> void {
    // 与已回收的旧焦点比较须用存活视图，否则「新焦点恰好复用了同一地址」会被误判为无变化。
    Widget *old = live_focused();
    if (w == old) {
        // 同一控件再次获焦：不重发 on_focus_change，但**到达方式仍须更新**并按需标脏。
        // 键盘到达（有环）后紧接着鼠标点同一控件，若在此处直接 return 就会留下「点了却还有环」
        // 的残影；反向（指针到达后按方向键移开再回来）同理，环的显隐必须跟最后一次到达方式一致。
        if (w != nullptr && w->focus_arrival() != arrival) {
            w->set_focus_arrival(arrival);
            w->mark_needs_paint();  // 环显隐变化须进下一帧重绘（含把上一帧环像素擦净）
        }
        return;
    }
    focused_ = w;
    // 记录生命周期守卫：能 lock 成功即说明该控件由 shared_ptr 持有（此刻它必然存活）。
    focused_guard_ = (w != nullptr) ? w->weak_from_this() : std::weak_ptr<Widget>{};
    focused_guarded_ = (w != nullptr) && (focused_guard_.lock() != nullptr);
    if (old != nullptr) {
        old->on_focus_change(false);
    }
    if (w != nullptr) {
        // 先写到达方式再回调：控件的 on_focus_change 覆写里若读 focus_arrival()，须看到本次的值。
        w->set_focus_arrival(arrival);
        w->on_focus_change(true);
    }
    if (on_change_) {
        on_change_(old, w);
    }
}

auto FocusManager::clear() -> void { set_focus(nullptr); }

auto FocusManager::set_on_change(std::function<void(Widget *, Widget *)> cb) -> void { on_change_ = std::move(cb); }

auto FocusManager::push_scope(Widget *subtree) -> void {
    ScopeEntry entry;
    entry.subtree = subtree;
    entry.saved_focus = live_focused();
    entry.saved_guard = focused_guard_;
    entry.saved_guarded = focused_guarded_;
    entry.saved_arrival =
        (entry.saved_focus != nullptr) ? entry.saved_focus->focus_arrival() : FocusArrival::Programmatic;
    scopes_.push_back(entry);

    // 焦点移入子树内首个可聚焦控件（模态弹层打开的惯例；无候选则保持原焦点不动）。
    // 入口落点以 ScopeEntry 送达：默认落点不是用户导航到达，不画焦点环（避免鼠标打开弹层时
    // 首个控件——常为关闭钮——立刻套环）；首次 Tab / 方向键导航转 Keyboard 后才画环。
    if (subtree != nullptr) {
        const std::vector<Widget *> cands = collect_focusable(*subtree);
        if (!cands.empty()) {
            set_focus(cands.front(), FocusDirection::Forward, FocusArrival::ScopeEntry);
        }
    }
}

auto FocusManager::scope_subtree() const -> Widget * { return scopes_.empty() ? nullptr : scopes_.back().subtree; }

auto FocusManager::pop_scope() -> void {
    if (scopes_.empty()) {
        return;
    }
    const ScopeEntry entry = scopes_.back();
    scopes_.pop_back();
    // 恢复压入前焦点：快照控件可能已被回收（页面切换等），经守卫判活后安全恢复/清除。
    // 到达方式沿用压入前快照：指针开 / 关弹层的链路不在触发控件上凭空留环，键盘链路的环保持。
    Widget *restore = entry.saved_guarded ? entry.saved_guard.lock().get() : entry.saved_focus;
    set_focus(restore, FocusDirection::Forward, entry.saved_arrival);
}

auto FocusManager::move_focus(FocusDirection dir) -> bool {
    if (root_ == nullptr) {
        return false;
    }
    // 焦点作用域：栈顶非空子树把 Tab 序候选限定在其内部（模态弹层焦点不外泄，
    // scope 内回卷由下方取模循环自然完成）；空栈遍历整棵根树。
    Widget *scope_root = scopes_.empty() ? root_ : scopes_.back().subtree;
    if (scope_root == nullptr) {
        scope_root = root_;
    }
    std::vector<Widget *> candidates = collect_focusable(*scope_root);
    if (candidates.empty()) {
        return false;
    }

    // 焦点控件可能已被回收：一律经存活视图取用，避免下方 focus_bounds() 打到已释放内存。
    Widget *const cur_focus = live_focused();

    // Tab 序导航（Forward/Backward）
    if (dir == FocusDirection::Forward || dir == FocusDirection::Backward) {
        const bool backward = (dir == FocusDirection::Backward);
        if (cur_focus == nullptr) {
            set_focus(candidates.front(), dir, FocusArrival::Keyboard);
            return true;
        }
        const auto it = std::ranges::find(candidates, cur_focus);
        const size_t idx = it == candidates.end() ? 0 : static_cast<size_t>(it - candidates.begin());
        const size_t n = candidates.size();
        const size_t next = backward ? (idx + n - 1) % n : (idx + 1) % n;
        // move_focus 只由键盘（Tab / Shift+Tab / 方向键）驱动，故到达方式恒记 Keyboard——基类据此
        // 画出可见焦点环（见 Widget::focus_ring_shown）。
        // NOLINTNEXTLINE(*-pro-bounds-avoid-unchecked-container-access) 下标经上方取模必在界内
        set_focus(candidates[next], dir, FocusArrival::Keyboard);
        return true;
    }

    // 方向键导航（Up/Down/Left/Right）：按几何位置找最近候选
    if (cur_focus == nullptr) {
        set_focus(candidates.front(), dir, FocusArrival::Keyboard);
        return true;
    }

    const auto [origin, size] = cur_focus->focus_bounds();
    const float cx = origin.x + (size.width * 0.5F);
    const float cy = origin.y + (size.height * 0.5F);

    Widget *best = nullptr;
    float best_score = std::numeric_limits<float>::max();

    for (Widget *w : candidates) {
        if (w == cur_focus) {
            continue;
        }
        const auto [r_origin, r_size] = w->focus_bounds();
        const float wx = r_origin.x + (r_size.width * 0.5F);
        const float wy = r_origin.y + (r_size.height * 0.5F);

        // 检查候选是否在指定方向上
        bool in_direction = false;
        float primary_dist = 0.0F;
        float secondary_dist = 0.0F;

        switch (dir) {
            case FocusDirection::Up:
                in_direction = (wy < cy);
                primary_dist = cy - wy;
                secondary_dist = std::abs(wx - cx);
                break;
            case FocusDirection::Down:
                in_direction = (wy > cy);
                primary_dist = wy - cy;
                secondary_dist = std::abs(wx - cx);
                break;
            case FocusDirection::Left:
                in_direction = (wx < cx);
                primary_dist = cx - wx;
                secondary_dist = std::abs(wy - cy);
                break;
            case FocusDirection::Right:
                in_direction = (wx > cx);
                primary_dist = wx - cx;
                secondary_dist = std::abs(wy - cy);
                break;
            default:
                break;
        }

        if (!in_direction) {
            continue;
        }

        // 评分：主方向距离 + 垂直偏移惩罚（2x）
        const float score = primary_dist + (secondary_dist * 2.0F);
        if (score < best_score) {
            best_score = score;
            best = w;
        }
    }

    if (best != nullptr) {
        set_focus(best, dir, FocusArrival::Keyboard);
        return true;
    }
    return false;
}

auto FocusManager::collect_focusable(const Widget &root) -> std::vector<Widget *> {
    std::vector<Widget *> out;
    collect_focusable_impl(root, out);
    std::ranges::stable_sort(out,
                             [](const Widget *a, const Widget *b) -> bool { return a->tab_index() < b->tab_index(); });
    return out;
}

auto FocusManager::collect_focusable_impl(const Widget &w, std::vector<Widget *> &out) -> void {
    if (!w.show()) {
        return;  // 不可见控件不参与焦点序
    }
    if (w.focusable() && w.wants_focus()) {
        // 停点谓词 = 宿主未否决（`focusable()`）且控件自身愿意入序（`wants_focus()`，基类默认
        // true，仅纯布局容器与纯展示件覆写为「有输入语义才入序」）：宿主因此无需逐个关闭
        // （见 §4.2）。
        // 子控件遍历（`for_each_child` / `child_nodes`）只暴露 const 视图，但焦点候选必须存为
        // 可写 `Widget*`（`move_focus` 后续的 `set_focus` 要调用 `on_focus_change` 改控件焦点态）。
        // 控件本身并非 const 对象（根来自 `FocusManager::set_root(Widget*)`），此处去 const 不改变
        // 任何对象，是遍历 API 受限下唯一且必要的转换点；遍历全程只读，不修改子控件。
        out.push_back(const_cast<Widget *>(&w));  // NOLINT(cppcoreguidelines-pro-type-const-cast)
    }
    w.for_each_child([&](const Widget &child) -> void { collect_focusable_impl(child, out); });
}

}  // namespace aurora
