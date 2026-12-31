#include "aurora/widget/widget.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <ranges>

#include "aurora/core/accessibility.h"
#include "aurora/core/debug.h"
#include "aurora/core/diagnostics.h"
#include "aurora/core/error_codes.h"
#include "aurora/core/log.h"
#include "aurora/core/result.h"
#include "aurora/event/dispatcher.h"
#include "aurora/event/focus.h"
#include "aurora/modifier/modifier.h"
#include "aurora/perf/counters.h"
#include "aurora/render/detail/gpu_layer.h"
#include "aurora/render/detail/paint_timing.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/painter.h"
#include "aurora/theming/theme_scope.h"
#include "aurora/widget/props.h"

namespace aurora {

// ---- 无障碍事件上抛（`widget.h` 中声明，定义点收在此 TU）----
auto notify_accessibility_focus_changed(const Widget *target) -> void {
    notify_accessibility_event(AccessibilityEvent{.kind = AccessibilityEventKind::FocusChanged, .target = target});
}

auto notify_accessibility_structure_changed(const Widget *host) -> void {
    notify_accessibility_event(AccessibilityEvent{.kind = AccessibilityEventKind::StructureChanged, .target = host});
}

auto notify_accessibility_announcement(const std::string &text, const Widget *target) -> void {
    announce_accessibility(text, target);
}

// ---- 无障碍语义钩子：默认实现（需完整 AccessibilityRole / AccessibilityActionRequest，故在此定义）----

auto Widget::accessibility_role() const -> AccessibilityRole { return AccessibilityRole::Generic; }

auto Widget::announce(const std::string &text) const -> void { notify_accessibility_announcement(text, this); }

auto Widget::perform_accessibility_action(const AccessibilityActionRequest &req) -> bool {
    switch (req.action) {
        case AccessibilityAction::Focus: {
            // 不得走 `request_focus()`：后者读派发期线程局部，在 UIA/AT-SPI2 回调栈里恒为空。
            FocusManager *fm = resolve_focus_manager(*this);
            if (fm == nullptr) {
                Diagnostics::warn("perform_accessibility_action(Focus): no focus manager available",
                                  {.where = "Widget::perform_accessibility_action", .code = "a11y-no-focus-manager"});
                return false;
            }
            fm->set_focus(this);
            return true;
        }
        case AccessibilityAction::Click:
        case AccessibilityAction::Invoke: {
            // 与 `Inspector::simulate_click` 同口径：以本控件为派发根、中心点为指针位置，
            // 先做同口径命中测试（未命中即失败，不改变任何状态），再 press+release 两段派发。
            FocusManager *fm = resolve_focus_manager(*this);
            if (fm == nullptr) {
                Diagnostics::warn("perform_accessibility_action(Click): no focus manager available",
                                  {.where = "Widget::perform_accessibility_action", .code = "a11y-no-focus-manager"});
                return false;
            }
            // 零尺寸（未布局 / 已折叠 / 完全被裁）不可命中：零盒的 contains(0,0) 恒真，
            // 若不显式拒收，读屏会对不可见元素「成功点击」却毫无效果。与滚动分支同口径。
            if (size_.width <= 0.0F || size_.height <= 0.0F) {
                return false;
            }
            const Point center{.x = size_.width * 0.5F, .y = size_.height * 0.5F};
            const Rect root_rect{.origin = Point{}, .size = size_};
            if (hit_test_chain(center, root_rect, BuildContext{}).empty()) {
                return false;  // 不可命中：动作不支持，桥转平台侧「不支持」应答
            }
            MouseEvent press;
            press.action = MouseAction::Press;
            press.button = MouseButton::Left;
            press.position = center;
            EventDispatcher::dispatch(*this, press, fm);
            MouseEvent release = press;
            release.action = MouseAction::Release;
            EventDispatcher::dispatch(*this, release, fm);
            return true;
        }
        case AccessibilityAction::ScrollUp:
        case AccessibilityAction::ScrollDown:
        case AccessibilityAction::ScrollLeft:
        case AccessibilityAction::ScrollRight: {
            // 滚动语义：把读屏的「上下左右滚一屏」翻译为滚轮同款增量派发。
            // 步长取视口尺寸的 80%（与常见读屏滚动手感一致），方向沿用 ScrollEvent 约定。
            const bool vertical =
                (req.action == AccessibilityAction::ScrollUp || req.action == AccessibilityAction::ScrollDown);
            const float extent = vertical ? size_.height : size_.width;
            if (extent <= 0.0F) {
                return false;
            }
            // 增量以「滚轮单位」计（全库约定：`offset -= delta * step`，即 delta 正 = 向上滚），
            // 故一屏 = 视口尺寸 / 每单位像素，而非直接用像素值（否则会滚过头数十倍）。
            const float unit = scroll_viewport_.step > 0.0F ? scroll_viewport_.step : 16.0F;
            const float delta = extent / unit;
            ScrollEvent e;
            if (vertical) {
                e.delta_y = (req.action == AccessibilityAction::ScrollDown) ? -delta : delta;
            } else {
                e.delta_x = (req.action == AccessibilityAction::ScrollRight) ? -delta : delta;
            }
            e.position = Point{.x = size_.width * 0.5F, .y = size_.height * 0.5F};
            EventDispatcher::dispatch(*this, e);
            return true;
        }
        case AccessibilityAction::ScrollIntoView:
        case AccessibilityAction::Toggle:
        case AccessibilityAction::Value:
        case AccessibilityAction::Select:
        case AccessibilityAction::None:
        default:
            // ScrollIntoView：无布局期几何写入能力（滚动由最近可滚动祖先承载），基类不支持。
            // Toggle / Value / Select：语义强相关，必须控件显式覆写（Checkbox/Switch → Toggle、Slider → Value …）。
            return false;
    }
}

// Node 析构：子节点销毁时清空其缓存的布局父指针，避免向上失效传播解引用悬垂指针
// （见 node.h 中 Node 类注释）。需完整 Widget，故定义于此而非头文件。
// 抛出面在销毁上报链：`notify_accessibility_*` 最终经 `std::function` 回调进宿主注册的桥，
// 无法证明不抛。析构抛出即 terminate，但在这一层 try/catch 只会把宿主钩子自身的失败静默吞
// 掉（销毁路径已无调用方可报告），故按现状豁免。两条口径的不对称来自标准库实现差异：同一个
// TU，native（libstdc++）遍不报、浏览器（libc++）遍报。
// NOLINTNEXTLINE(bugprone-exception-escape)
Node::~Node() {
    if (widget_ == nullptr) {
        return;
    }
    // 结构事件的**唯一**上报点：所有摘除路径（`Container::remove_child`、`children_`
    // 重排、容器析构）最终都走到本析构，若再在摘除处各报一次会双发 StructureChanged。
    //
    // 只在**真正销毁控件实例**时上报：`Node` 是可共享句柄（`shared_ptr` 语义），拷贝/临时
    // （如 `SingleChild::child_view_` 缓存、`set_children` 的初始化列表）析构时控件仍在世，
    // 此时上报会把「换了个容器持有同一控件」误报成结构变化。
    const bool destroying_widget = widget_.use_count() == 1;
    if (destroying_widget) {
        // 先告知桥「这个控件要没了」：若它正是桥缓存的语义根，桥必须立刻切断投影，
        // 否则宿主「先拆 UI 树、后拆窗口」的常规顺序下，窗口存活期间的平台查询会拿
        // 悬垂根重建语义树。此处 `widget_` 仍由 shared_ptr 持有，指针有效。
        notify_accessibility_widget_destroying(widget_.get());
        // 目标取**宿主容器**而非正在析构的控件自身：后者的 `Widget*` 返回后即失效（悬垂）。
        // 宿主未知（控件尚未接入树）时传 nullptr —— UIA ChildrenInvalidated 不要求具体节点。
        Widget *const host = widget_->layout_parent();
        notify_accessibility_structure_changed(host);
    }
    // **不再**在此清 `layout_parent_`。
    //
    // `Node` 是可共享句柄：本析构在「临时句柄 / 拷贝 / `std::move` 后的旧对象」情形下
    // 也照样执行，而此时控件仍在世、仍挂在那一只父下面。无条件清会把活控件的布局父链
    // 抹断，而 `mark_needs_layout_impl` / `request_frame` / `invalidate_display_list_up`
    // 全靠它上溯（见 `t_layout_parent` 处的不变量说明）——脏标记被静默丢弃，无日志无断言
    // （StrictMode 在本构建档关闭），表现为「改 show 后屏幕不动」。
    //
    // 「该控件确实脱离那一只父」与「那一只父先亡」两种情形改由**父侧**统一处理：父容器
    // 析构与换子路径（`Container::remove_child` / `set_children` / `adopt_children` /
    // `SingleChild::set_child`）主动下行清零（见 `Widget::detach_child_layout_parent`）。
    // 父容器明确知道「这些子节点要脱离我了」，而子控件析构时无从判断自己是临时句柄还是
    // 唯一持有者——`use_count()` 对「临时副本」与「父先亡」取值相同，分不开。
}

void Widget::detach_child_layout_parent(Widget *child) const {
    if (child == nullptr) {
        return;
    }
    if (child->layout_parent() != this) {
        // 不是本容器的直接子节点（或已被摘除）：不动。避免误清别人的父链。
        return;
    }
    child->set_layout_parent(nullptr);
    // 断链可见：被清的是**仍存活**控件的父指针，消费方据此把「控件已脱离树却仍被标脏」与
    // 「忘记标脏」区分开。诊断文案按本仓口径用 ASCII；消息正文经 `log_concat` 折叠拼接，
    // 故类型名以独立参数给出（**不可**写成 printf 占位符——该宏不是 printf，`%s` 会原样输出）。
    AURORA_LOG_WARN("widget", "layout parent detached while the child widget is still alive: ", child->type_name(),
                    "; dirty marks on it will no longer reach the render root");
}

void Widget::detach_all_children_layout_parent() {
    // 遍历 `child_nodes_mut()`（可写视图）而非 `child_nodes()` / `for_each_child`：后两者都是
    // const 通道，拿不到可写的 `Widget*` 去清 `layout_parent_`（`set_layout_parent` 非 const）。
    //
    // 调用时机约束：本函数虚分派 `child_nodes_mut()`，故**必须**由容器在自身析构体首行调用
    // （此时动态类型仍是该容器）；放进 `~Widget` 基类会因派生部分已析构而分派到基类空实现，
    // 静默漏清。
    //
    // 告警抑制：容器持最后一份时子节点随本容器即刻销毁，那是**正常**路径——每一次
    // 正常的树销毁都会走到这里，逐子发 WARN 会把一次真断链埋进噪声。故这一档静默清指针
    // （该清的照旧清，只是不再当成异常）；仅当子节点在容器之外仍被持有（它脱离本容器后还要
    // 继续活）时才告警。
    //
    // 判别式不能直接写 `use_count()==1`：`child_nodes_mut()` 对 `SingleChild` 返回的是
    // `child_view_mut_`（`child_` 的**拷贝副本**，另可能有 `child_view_` 惰性缓存），故其子节点
    // 的基线是 2/3 而非 1；实测「无外部持有」时 Column 报 1、SingleChild 报 2。故改为
    // 「自身持有份数」口径：虚函数 `child_owned_ref_count()` 由各容器报出**自己**持有了几份
    // （`Container` 的 `children_` 每子一份 ⇒ 1；`SingleChild` 还要算上两个视图副本），
    // `use_count()` 恰等于它即无外部持有者。该读数是**父侧在析构时刻**即可得的，不依赖
    // 「延迟到子控件析构再判」。
    for (Node &n : child_nodes_mut()) {
        if (!n) {
            continue;
        }
        if (n.use_count() <= child_owned_ref_count()) {
            // 容器是唯一持有者：子节点随本容器死，走静默清理（不视为异常）。
            n.widget().set_layout_parent(nullptr);
            continue;
        }
        detach_child_layout_parent(&n.widget());
    }
}

long Widget::child_owned_ref_count() const {
    // 基类默认：`child_nodes_mut()` 就是真实存储（`Container::children_` 本体），每个子节点
    // 恰好一份 ⇒ 自身持有 1 份。持视图缓存副本的容器（`SingleChild`）须覆写。
    return 1L;
}

// 抛出面与 `Node::~Node` 同口径：detach_all_children_layout_parent 只做指针判空 / 赋值与
// 一条日志，不分配、不回调宿主代码，故不会抛。
// NOLINTNEXTLINE(bugprone-exception-escape)
Container::~Container() { detach_all_children_layout_parent(); }

// 抛出面理由同 `~Container`。
// NOLINTNEXTLINE(bugprone-exception-escape)
SingleChild::~SingleChild() { detach_all_children_layout_parent(); }

/// @brief 把 widget 局部坐标 `local` 经修饰链的平移与仿射矩阵映射回「内容局部」坐标。
/// 恒等矩阵时退化为 `local - translation`；否则用绕内容中心的逆矩阵映射，使
/// 旋转/缩放内容的命中测试与绘制（离屏合成）一致。
namespace {
/// @brief 当前正在 `layout()` 中的控件——布局调用天然嵌套（父在栈上、子在其内），
/// 故它恰是下一层子节点的**布局父**。由 `Widget::layout` 以 RAII 维护。
///
/// 意义：布局父链由**构造**保证完整，不再依赖各容器手工 `set_layout_parent`（历史上
/// `NavigatorHost` 就漏过一次，导致其子树的脏标记无法上溯）。父链完整是脏标记上溯
/// （`Widget::request_frame`）与布局/DL 缓存向上失效的共同前提。
/// @note Thread: main-thread only（`thread_local` 仅为多渲染线程隔离，不做跨线程同步）
thread_local Widget *t_layout_parent = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// @brief 本控件**内容盒**相对 widget 盒原点的偏移 = `render_into` 喂给 `paint_content`
/// 的那份 `content_box.origin`（`local.origin + tf.translation`）。
///
/// 与 `render_into` 共用同一份 `Modifier::TransformInfo::translation` 产物：命中链逐节点
/// 记录的 `HitNode.origin` 必须与绘制原点逐位相等，否则派发器按 `global - it.origin` 算出的
/// `local_position` 会整体少减沿途累计的平移（表现为「可达但点不准」）。**不得在命中侧另写
/// 一份「加不加 padding」的算式**——四类平移（Padding / PaddingEdges / Align / Offset）都折进
/// `tf.translation`，只补 Padding 等于把病灶换个名字留下。
///
/// 非恒等矩阵支：绘制走离屏合成（内容盒先落在 sub 缓冲的 `t` 处，再经 `translate(local.origin) ∘ mtx`
/// 贴回），此时内容盒不存在单一「原点」概念，旋转会让不同子节点的偏移方向不同；本函数返回
/// `t` 作为代表点，与绘制在**恒等**支的口径一致，且与 `adjust_for_transform` 保持互逆
/// （二者共用同一 `translation`，实测往返误差 ~1e-5）。
/// @param widget_origin 本控件布局盒的全局原点。
/// @param tf 修饰链合成结果（`mod.transform(size)`）。
/// @return 内容盒全局原点。
[[nodiscard]] auto content_origin(const Point &widget_origin, const Modifier::TransformInfo &tf) -> Point {
    return widget_origin + tf.translation;
}
}  // namespace

static auto adjust_for_transform(const Modifier::TransformInfo &tf, Point local) -> std::optional<Point> {
    // tf.matrix 已绕「内容盒中心」构造（TransformNode::matrix），只需再平移到 widget
    // 局部原点（content 位于 tf.translation）。注意：不可再次叠加内容中心，否则双重居中。
    const Point t = tf.translation;
    const Matrix2D local_mat =
        Matrix2D::from_translate(t.x, t.y).compose(tf.matrix).compose(Matrix2D::from_translate(-t.x, -t.y));
    const auto inv = local_mat.inverse();
    if (!inv.has_value()) {
        return std::nullopt;  // 变换奇异（如缩放到 0）：零面积内容不可见也不命中
    }
    return inv->apply_to_point(local) - tf.translation;
}

auto Widget::layout(const Constraints &c, const BuildContext &ctx) -> Size {
    // 布局父链自动登记（见 t_layout_parent）：必须在任何提前返回之前完成，使 show=false
    // 与命中布局缓存的节点也持有正确父指针（其后代仍可能标脏并需要上溯）。链顶（根控件由
    // 渲染器直接 layout）时 t_layout_parent 为空，不覆写既有父指针。
    if (t_layout_parent != nullptr) {
        layout_parent_ = t_layout_parent;
    }
    struct LayoutParentScope {
        Widget *saved;
        explicit LayoutParentScope(Widget *self) : saved(t_layout_parent) { t_layout_parent = self; }
        LayoutParentScope(const LayoutParentScope &) = delete;
        auto operator=(const LayoutParentScope &) -> LayoutParentScope & = delete;
        LayoutParentScope(LayoutParentScope &&) = delete;
        auto operator=(LayoutParentScope &&) -> LayoutParentScope & = delete;
        ~LayoutParentScope() { t_layout_parent = saved; }
    } parent_scope{this};

    // 运行期追加子树的补挂：与 LayoutBuilder / LazyList 同一条时机——父侧在此持有本帧的 ctx，
    // 新增子树即时挂载。放在 show 判定与布局缓存判定**之前**：补挂是生命周期动作，不该被「当前不可见」
    // 或「本帧无需重排」跳过（否则子树要等到下一次无关失效才挂上，表现为浮层不跟主题）。
    if (pending_mount_flush_) {
        flush_pending_mounts(ctx);
    }

    if (!show()) {
        size_ = Size{.width = 0.0F, .height = 0.0F};
        return size_;
    }

    // 缓存命中：约束未变、缓存有效、且本控件允许布局缓存（上层已保证“缓存有效 ⇒ 无脏后代”）。
    // 直接复用缓存尺寸，完全跳过修饰链构建 + on_layout + 子树递归。
    // `can_cache_layout()` 为 false 的控件（on_layout 含时间/状态依赖副作用，如骨架→内容切换）
    // 永不命中缓存，保证其 on_layout 在每个布局 pass 被真正执行，杜绝“约束不变 ⇒ 内容冻结”类白屏。
    if (layout_cache_valid_ && cached_constraints_ == c && can_cache_layout()) {
        size_ = cached_size_;
        return size_;  // 缓存命中即「已测量过」：缓存的存在本身以测量过一次为前提
    }
    // 缓存未命中：本节点将真正重新测量（含修饰链构建 + on_layout + 子树递归）。
    // 计数只统计「真实布局工作量」，缓存命中不计——复杂度门槛即基于此语义。
    AURORA_PROFILE_COUNT(layout_nodes, 1);

    // 显式尺寸意图（specification/01-core.md §2.2 / 需求
    // SPEC.QUALITY.LAYOUT.ALGEBRA.001）：固定宽度/高度构成"显式盒"，把对应轴约束 夹成 [v,
    // v]，使子节点在固定盒内布局；其余意图（auto/fill）保持内容/弹性。
    Constraints cc = c;
    if (width_.kind == LengthKind::Fixed) {
        cc.min.width = width_.value;
        cc.max.width = width_.value;
    } else if (width_.kind == LengthKind::Fraction) {
        // 百分比：占父约束 max 的比例
        const float w = c.max.width * width_.value;
        cc.min.width = w;
        cc.max.width = w;
    } else if (width_.kind == LengthKind::Expand) {
        // 填充：撑满父约束
        cc.min.width = c.max.width;
        cc.max.width = c.max.width;
    }
    if (height_.kind == LengthKind::Fixed) {
        cc.min.height = height_.value;
        cc.max.height = height_.value;
    } else if (height_.kind == LengthKind::Fraction) {
        const float h = c.max.height * height_.value;
        cc.min.height = h;
        cc.max.height = h;
    } else if (height_.kind == LengthKind::Expand) {
        cc.min.height = c.max.height;
        cc.max.height = c.max.height;
    }

    // 修饰链测量：逐层只捕获「外层闭包引用 + 层号」两个机器字，构成传给 `layout` 的
    // `std::function` 时落在小对象缓冲内；旧写法逐层按值捕获上一层 `std::function`
    // （32 字节，超出缓冲），每个修饰节点一次堆分配，随控件数量与图层深度放大。
    const std::vector<std::shared_ptr<ModifierNode>> &nodes = modifier().nodes();
    auto measure_at = [&](auto &&self, std::size_t index, const Constraints &inner) -> Size {
        if (index >= nodes.size()) {
            Size s = on_layout(inner, ctx);
            // 内容轴的**下限收口**（specification/03-layout-render.md §2「约束传递不变量」：子节点
            // 返回的尺寸必须落在 [min, max] 内）。缺了这一步，紧约束（flex 槽位 min == max == 分配量）
            // 对「不读 min、只按内容测量」的叶子（Text 等）不生效：槽位 668 的条目区仍返回内容宽 40，
            // 父级按 40 记账，后继固定宽兄弟被前移并与之重叠（侧栏/详情面板消失的直接成因）。
            // 只抬 `min` 地板、不压 `max` 上限：内容大于约束是既有的溢出语义（OverflowStrategy::Scroll
            // / Clip 依赖它拿到真实内容尺寸），回压会把滚动范围算成 0。
            // 判定点放在修饰链**内侧**（`inner`）：`Modifier::size` 等显式盒已经把自己的
            // min/max 写进 `inner`，显式值仍优先；只有未声明显式尺寸的轴才吃这条地板。
            if (width_.kind == LengthKind::WrapContent) {
                s.width = std::max(s.width, inner.min.width);
            }
            if (height_.kind == LengthKind::WrapContent) {
                s.height = std::max(s.height, inner.min.height);
            }
            return s;
        }
        return nodes[index]->layout(
            inner, [&self, index](const Constraints &child_c) -> Size { return self(self, index + 1, child_c); });
    };
    size_ = measure_at(measure_at, 0, cc);
    // 首次成功测量：`window_bounds()` 据此区分「从未布局过」（返回空值）与「布局过但零尺寸」
    // （是有效答案——零尺寸控件同样有确定位置）。上方两条早返回路径不置位：`show == false` 本次
    // 未参与测量；布局缓存命中则由「缓存存在本身以测量过一次为前提」隐含已测量。
    has_measured_ = true;
    // 显式盒最终尺寸严格等于设定值（内容溢出不撑大盒子，符合 CSS box 语义）。
    if (width_.kind == LengthKind::Fixed) {
        size_.width = width_.value;
    } else if (width_.kind == LengthKind::Fraction) {
        size_.width = c.max.width * width_.value;
    } else if (width_.kind == LengthKind::Expand) {
        size_.width = c.max.width;
    }
    if (height_.kind == LengthKind::Fixed) {
        size_.height = height_.value;
    } else if (height_.kind == LengthKind::Fraction) {
        size_.height = c.max.height * height_.value;
    } else if (height_.kind == LengthKind::Expand) {
        size_.height = c.max.height;
    }
    // 几何权威完全收敛到 Node::bounds_：布局只确定自身尺寸，位置由父节点经
    // Node::set_bounds 写入（含真实 origin）。Widget 不再持有任何几何缓存。
    cached_constraints_ = c;
    cached_size_ = size_;
    // 布局缓存决策：仅基于本控件自身的 can_cache_layout()。
    // 含时间/状态依赖副作用的控件（骨架→内容切换、入场动画等）覆写 can_cache_layout()=false，
    // 使其自身永不命中缓存——on_layout 在每个布局 pass 被真正执行，杜绝内容冻结/白屏。
    //
    // 注意：不向上传播「子树含不可缓存后代」到祖先。传播会导致 grid_rows 等测试回归
    // （祖先 on_layout 含副作用，额外执行会推进动画状态）。
    //
    // 对于「父控件缓存会跳过调用子控件 layout()」的场景（如 Scroll），由该父控件自行在
    // 其 can_cache_layout() 覆写中检查直接子控件（见 Scroll::can_cache_layout）。
    layout_cache_valid_ = can_cache_layout();
    return size_;
}

auto Widget::paint_content(Painter &p, const Rect &visual_box, const Rect &content_box, const BuildContext &ctx)
    -> void {
    const Modifier &mod = modifier();
    // Paint 类修饰的作用盒按链上位置分段（见 Modifier::paint_boxes）：外侧 Align 展开出的
    // 空间不属于本控件自身，其内侧的 Paint 节点只取对齐后的子盒；Padding 不参与分段（规格 §7.4）。
    // 例 `.align(Center).size(120,40).background(c)` → 背景画在居中的 120×40 而非展开后的整行。
    // 空数组 = 链上无盒改变节点（Align/Offset），一律沿用控件自身视觉盒（与历史行为逐位一致）。
    const std::vector<Rect> paint_boxes = mod.paint_boxes(visual_box);
    const auto &nodes = mod.nodes();
    auto box_of = [&visual_box, &paint_boxes](std::size_t i) -> Rect {
        return paint_boxes.empty() ? visual_box : paint_boxes.at(i);
    };
    // 内容前修饰（Paint 切片）分三遍，关键顺序：
    //   第 1 遍：阴影 / 背景毛玻璃(backdrop)——必须在圆角裁剪【之前】绘制，
    //            否则阴影的外扩羽化、毛玻璃采样会被圆角裁剪切掉。
    //   第 2 遍：压裁剪（Clip / ClipRounded），与既有裁剪栈取交集。
    //   第 3 遍：背景填充 / 渐变背景——此时圆角裁剪已生效，背景随圆角裁剪呈圆角。
    // 注意：Paint 类修饰作用于「该节点所在链位的盒子」；子节点绘制与内容后效则限定在
    // content_box（已扣除 Padding/Align 等布局内边距）。
    // Pass 1：阴影 + 背景毛玻璃（无裁剪，外扩可见）。
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        ModifierNode *mn = nodes[i].get();
        const Rect node_box = box_of(i);
        switch (mn->paint_kind()) {
            case ModifierNode::PaintKind::Blur: {
                const auto *bl = dynamic_cast<BlurNode *>(mn);
                if (bl->is_backdrop()) {
                    // 毛玻璃：绘内容前先模糊该盒背后的已绘像素。
                    p.blur_region(node_box, bl->radius());
                }
                break;
            }
            case ModifierNode::PaintKind::Shadow: {
                const auto *sh = dynamic_cast<ShadowNode *>(mn);
                p.draw_shadow(node_box, sh->offset_x(), sh->offset_y(), sh->blur(), sh->color());
                break;
            }
            case ModifierNode::PaintKind::BackdropFilter: {
                const auto *bf = dynamic_cast<BackdropFilterNode *>(mn);
                // 形状背景滤镜（spec 档）：与旧毛玻璃同段——绘内容前作用于背后已绘像素。
                p.backdrop_filter_region(node_box, bf->spec());
                break;
            }
            case ModifierNode::PaintKind::Refraction: {
                const auto *rf = dynamic_cast<RefractionNode *>(mn);
                // 背景折射：与毛玻璃同段——绘内容前重采样背后像素（外扩可见，不压裁剪）。
                p.refract_region(node_box, rf->spec());
                break;
            }
            case ModifierNode::PaintKind::ShadowSDF: {
                const auto *ss = dynamic_cast<ShadowSpecNode *>(mn);
                if (!ss->spec().inner) {
                    // 形状外阴影（spec 档）：与旧阴影同段——内容前、无裁剪（外扩羽化不被切）。
                    p.draw_shadow(node_box, ss->spec());
                }
                break;
            }
            default:
                break;
        }
    }
    // Pass 2：压裁剪（与既有裁剪栈取交集）。
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        ModifierNode *mn = nodes[i].get();
        const Rect node_box = box_of(i);
        switch (mn->paint_kind()) {
            case ModifierNode::PaintKind::ClipRounded: {
                const auto *cr = dynamic_cast<ClipRounded *>(mn);
                p.push_clip_rounded(node_box, cr->radius());
                break;
            }
            case ModifierNode::PaintKind::Clip:
                p.push_clip(node_box);
                break;
            default:
                break;
        }
    }
    // Pass 3：背景填充 / 渐变背景（圆角裁剪已生效）。
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        ModifierNode *mn = nodes[i].get();
        const Rect node_box = box_of(i);
        switch (mn->paint_kind()) {
            case ModifierNode::PaintKind::Background: {
                const auto *bg = dynamic_cast<Background *>(mn);
                if (bg->corner_radius() > 0.0F) {
                    p.push_clip_rounded(node_box, bg->corner_radius());
                    p.fill_rect(node_box, bg->color());
                    p.pop_clip();
                } else {
                    p.fill_rect(node_box, bg->color());
                }
                break;
            }
            case ModifierNode::PaintKind::GradientBackground: {
                const auto *grad = dynamic_cast<GradientBackground *>(mn);
                const auto &colors = grad->colors();
                const auto &stops = grad->stops();
                if (grad->type() == GradientBackground::Type::Linear) {
                    // 按角度计算 start/end（角度 0=左→右，90=上→下）
                    const float rad = grad->angle() * std::numbers::pi_v<float> / 180.0F;
                    const float cx = node_box.origin.x + (node_box.size.width * 0.5F);
                    const float cy = node_box.origin.y + (node_box.size.height * 0.5F);
                    const float half_diag = (node_box.size.width + node_box.size.height) * 0.5F;
                    const float dx = std::cos(rad) * half_diag;
                    const float dy = std::sin(rad) * half_diag;
                    p.draw_linear_gradient(node_box, Point{.x = cx - dx, .y = cy - dy},
                                           Point{.x = cx + dx, .y = cy + dy}, colors, stops);
                } else {
                    // 径向：center 为盒中心，radius 为半对角线
                    const float cx = node_box.origin.x + (node_box.size.width * 0.5F);
                    const float cy = node_box.origin.y + (node_box.size.height * 0.5F);
                    const float r = std::sqrt((node_box.size.width * node_box.size.width) +
                                              (node_box.size.height * node_box.size.height)) *
                                    0.5F;
                    p.draw_radial_gradient(node_box, Point{.x = cx, .y = cy}, r, colors, stops);
                }
                break;
            }
            default:
                break;
        }
    }

    // 溢出策略裁剪：Hidden/Clip/Scroll 时把内容裁剪到本控件视觉盒子内（与 Clip 修饰语义一致）。
    // Clip 与 Hidden 当前行为相同（均裁剪视觉）。
    // Scroll：裁剪之外再按滚动偏移把内容**上移平移**绘制——把平移量计入传给 on_paint 的
    // 内容盒原点（与 Scroll 组件「偏移不烘焙进子控件 bounds」同一机制：子容器经 bounds.origin
    // 叠加定位子节点，原点上移即内容上移），视觉盒裁剪保证只有视口内可见。
    // 注意与 Scroll 组件同源的已知限制：命中链用布局期 bounds（未含滚动偏移），滚动后
    // 可点击子控件的点击定位不随内容平移——需要精确点击定位的重内容场景用 Scroll。
    const bool overflow_scroll = overflow_ == OverflowStrategy::Scroll;
    const bool overflow_clip = overflow_ != OverflowStrategy::Visible;
    if (overflow_clip) {
        p.push_clip(visual_box);
    }

    Rect content_paint_box = content_box;
    if (overflow_scroll) {
        content_paint_box.origin.y -= scroll_viewport_.offset_y;
    }
    on_paint(p, content_paint_box, ctx);

    // 内容后修饰（Paint 切片）：边框绘制于内容之上 + 内容后效 + 弹出裁剪。
    for (std::size_t k = 0; k < nodes.size(); ++k) {
        ModifierNode *mn = nodes[k].get();
        const Rect node_box = box_of(k);
        switch (mn->paint_kind()) {
            case ModifierNode::PaintKind::Blur: {
                const auto *bl = dynamic_cast<BlurNode *>(mn);
                if (!bl->is_backdrop()) {
                    // 内容模糊：内容（含背景/边框）绘制完成后模糊该盒像素。
                    p.blur_region(node_box, bl->radius());
                }
                break;
            }
            case ModifierNode::PaintKind::Border: {
                const auto *br = dynamic_cast<Border *>(mn);
                const float bw = br->border_width();
                const Color bc = br->border_color();
                for (int i = 0; i < static_cast<int>(bw); ++i) {
                    const auto inset = static_cast<float>(i);
                    const float x0 = node_box.origin.x + inset;
                    const float y0 = node_box.origin.y + inset;
                    const float x1 = node_box.right() - inset;
                    const float y1 = node_box.bottom() - inset;
                    if (x1 <= x0 || y1 <= y0) {
                        break;
                    }
                    const float w = x1 - x0;
                    const float h = y1 - y0;
                    p.fill_rect(Rect{.origin = Point{.x = x0, .y = y0}, .size = Size{.width = w, .height = 1.0F}},
                                bc);  // 上边
                    p.fill_rect(
                        Rect{.origin = Point{.x = x0, .y = y1 - 1.0F}, .size = Size{.width = w, .height = 1.0F}},
                        bc);  // 下边
                    p.fill_rect(Rect{.origin = Point{.x = x0, .y = y0}, .size = Size{.width = 1.0F, .height = h}},
                                bc);  // 左边
                    p.fill_rect(
                        Rect{.origin = Point{.x = x1 - 1.0F, .y = y0}, .size = Size{.width = 1.0F, .height = h}},
                        bc);  // 右边
                }
                break;
            }
            case ModifierNode::PaintKind::ClipRounded:
            case ModifierNode::PaintKind::Clip:
                p.pop_clip();
                break;
            case ModifierNode::PaintKind::Blend: {
                const auto *bn = dynamic_cast<BlendNode *>(mn);
                // 内容混合：内容绘制完成后把该盒像素与 tint 按模式混合。
                p.blend_region(node_box, bn->mode(), bn->tint(), bn->strength());
                break;
            }
            case ModifierNode::PaintKind::ShaderMask: {
                const auto *sm = dynamic_cast<ShaderMaskNode *>(mn);
                // 着色器遮罩：内容绘制完成后按渐变淡出该盒像素。
                p.mask_region(node_box, sm->mask_kind(), sm->strength());
                break;
            }
            case ModifierNode::PaintKind::ShadowSDF: {
                const auto *ss = dynamic_cast<ShadowSpecNode *>(mn);
                if (ss->spec().inner) {
                    // 内阴影（spec 档）：只画形状边界内侧，内容后段执行（受裁剪约束）。
                    p.draw_shadow(node_box, ss->spec());
                }
                break;
            }
            case ModifierNode::PaintKind::ColorMatrix: {
                const auto *cm = dynamic_cast<ColorMatrixNode *>(mn);
                // 颜色矩阵：内容绘制完成后对整盒像素施加（与 Blend/Mask 同段同序）。
                p.color_matrix_region(node_box, cm->matrix(), cm->strength());
                break;
            }
            case ModifierNode::PaintKind::Noise: {
                const auto *ns = dynamic_cast<NoiseNode *>(mn);
                // 噪声颗粒：内容绘制完成后按确定性种子叠加。
                p.noise_region(node_box, ns->spec());
                break;
            }
            case ModifierNode::PaintKind::BorderGradient: {
                const auto *bg = dynamic_cast<BorderGradientNode *>(mn);
                // 渐变描边（spec 档）：与旧 Border 同段——绘制于内容之上。
                p.draw_rounded_border(node_box, bg->spec());
                break;
            }
            default:
                break;
        }
    }

    // 弹出溢出策略裁剪（与上方 push_clip 配对）。
    if (overflow_clip) {
        p.pop_clip();
    }

    // 统一焦点环：持有焦点且焦点非指针到达时由基类画出可见停点，使 Tab 落点不依赖各控件自带外观
    // （判据集中在 `focus_ring_shown()`，与 `dirty_bounds()` 同一份，见 widget.h）。
    // 画在溢出裁剪之后——环外扩于本控件的可见盒，若被本控件自身裁剪切掉就只剩三段残缺边。
    // 环取「最外侧 Paint 节点的盒」：链上没有 Paint 节点时退回内容盒（.align()/.padding() 展开出的
    // 留白不该被环罩住），二者都无收缩节点时与视觉盒逐位相同。
    // 自绘聚焦态外观的控件（TextInput 等）经 `wants_focus_ring()` 关闭，避免双环。
    painted_focus_ring_ = false;  // 本次是否留下盒外环带，由下方画环分支认定（见 dirty_bounds()）
    if (focus_ring_shown()) {
        // 环间距 / 环宽改读主题令牌（默认 2 / 2 与改动前常量逐位相同）；环圆角仍取常量。
        // 本分支写下的 out 同时供 dirty_bounds() 使用，绘制与标脏因此不会取到两份宽度。
        const Theme &theme = inherit_theme(ctx);
        const float ring_gap = std::max(0.0F, theme.controls.focus_ring_inset);
        const float ring_thickness = std::max(0.0F, theme.controls.focus_ring_width);
        constexpr float ring_radius = Widget::AURORA_FOCUS_RING_RADIUS;
        Rect ring_box = visual_box;  // 链上无盒收缩节点 → 与历史行为逐位一致
        if (!paint_boxes.empty()) {
            ring_box = content_box;  // 有收缩但无 Paint 节点 → 罩住实际内容盒
            for (std::size_t k = nodes.size(); k-- > 0;) {
                if (nodes[k]->paint_kind() != ModifierNode::PaintKind::None) {
                    ring_box = box_of(k);
                    break;
                }
            }
        }
        const float out = ring_gap + ring_thickness;
        const Rect ring{
            .origin = Point{.x = ring_box.origin.x - out, .y = ring_box.origin.y - out},
            .size = Size{.width = ring_box.size.width + (2.0F * out), .height = ring_box.size.height + (2.0F * out)}};

        if (ring.size.width > 0.0F && ring.size.height > 0.0F) {
            // 焦点环取极性色角色（旧 "focus.ring" 令牌的类型化承接）。
            p.draw_rounded_border(ring, ring_radius, ring_thickness, theme.roles.focus_ring);
            painted_focus_ring_ = true;  // 环像素落在自身盒外：标脏须按外扩盒，见 Widget::dirty_bounds()
            // 缓存两帧外扩：换主题那帧的脏区取并集，环宽由小变大 / 由大变小都不留残影。
            focus_ring_out_previous_ = focus_ring_out_last_;
            focus_ring_out_last_ = out;
        }
    }
}

namespace {

/// @brief 非恒等变换离屏合成用的 `Painter` 复用池（函数内 `thread_local` 惰性构造）。
///
/// 每个带旋转 / 缩放的控件每帧都要一块离屏缓冲，`begin` 会按尺寸 `assign` 整块像素。
/// 每帧新建 `Painter` 会让这块缓冲走「malloc + 首次触页」：同机实测同尺寸下 2.0MB 档
/// 新建 411µs / 复用 44µs，8.1MB 档 1613µs / 189µs（页面错误占大头）。缓冲仍须整块清零
/// （透明区域不清零会叠上上帧残影），故复用的只是容量。按嵌套深度 LIFO 取用，
/// 容量上限 `AURORA_OFFSCREEN_PAINTER_POOL_MAX`：超出即析构，避免长尾保留过多大缓冲。
auto offscreen_painter_pool() -> std::vector<std::unique_ptr<Painter>> & {
    thread_local std::vector<std::unique_ptr<Painter>>
        pool;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
    return pool;
}

/// @brief 离屏 `Painter` 的 RAII 租借：构造时从池中取（池空即新建），析构时归还。
class OffscreenPainterLease {
  public:
    OffscreenPainterLease() {
        auto &pool = offscreen_painter_pool();
        if (pool.empty()) {
            painter_ = std::make_unique<Painter>();
            return;
        }
        painter_ = std::move(pool.back());
        pool.pop_back();
    }
    // 析构期归还只做一次 `push_back`（池容量已在构造路径分配过，稳态不再增长）；
    // 即便分配失败，回收池也不该把绘制路径拖进 terminate——宁可丢一个缓冲，
    // 也不影响本帧已完成的合成。故此处按现状豁免「析构可能抛出」检查。
    // NOLINTNEXTLINE(bugprone-exception-escape)
    ~OffscreenPainterLease() {
        if (painter_ == nullptr) {
            return;
        }
        auto &pool = offscreen_painter_pool();
        if (pool.size() >= AURORA_OFFSCREEN_PAINTER_POOL_MAX) {
            return;  // 超出上限：随本对象析构
        }
        // `begin` 不复位全局透明度，归还前恢复默认值，避免下一次租借继承本次的 opacity。
        painter_->set_alpha(1.0);
        pool.push_back(std::move(painter_));
    }
    OffscreenPainterLease(const OffscreenPainterLease &) = delete;
    auto operator=(const OffscreenPainterLease &) -> OffscreenPainterLease & = delete;
    OffscreenPainterLease(OffscreenPainterLease &&) = delete;
    auto operator=(OffscreenPainterLease &&) -> OffscreenPainterLease & = delete;

    /// @brief 取出租借的离屏绘制器。
    /// @return 池中缓冲的引用；其尺寸 / 透明度由调用方按本次合成设置。
    [[nodiscard]] auto get() -> Painter & { return *painter_; }

  private:
    static constexpr std::size_t AURORA_OFFSCREEN_PAINTER_POOL_MAX = 2;  ///< 池容量上限（典型嵌套深度）
    std::unique_ptr<Painter> painter_;  ///< 本次租借的离屏绘制器（归还时移回池）
};

}  // namespace

auto Widget::render_into(Painter &dst, const Rect &local, const BuildContext &ctx) -> void {
#ifdef AURORA_ENABLE_DEBUG
    // 标记本控件本帧实际重绘（仅 render_into 入口，DL 缓存 replay / 缓存命中路径不进此处），
    // 供 repaint_highlight 判定「本帧是否重绘」。与 present_root 的调试帧计数器比较。
    debug_paint_frame_ = debug::current_debug_frame();
#endif
    const Modifier &mod = modifier();
    const Modifier::TransformInfo tf = mod.transform(local.size);

    const double saved_alpha = dst.global_alpha();
    if (tf.opacity < 1.0F) {
        dst.set_alpha(saved_alpha * static_cast<double>(tf.opacity));
    }

    if (tf.matrix.is_identity()) {
        // 恒等快速路径：与旧行为完全一致（零回归）。内容盒原点走共享 helper，与命中链
        // 逐节点记录的 `HitNode.origin` 同源（见 `content_origin`）。
        paint_content(dst, local, Rect{.origin = content_origin(local.origin, tf), .size = tf.content_size}, ctx);
    } else {
        // 离屏合成：把整棵子树渲染到离屏缓冲，再按仿射矩阵合成回目标缓冲，
        // 旋转/缩放内容（含文本经重采样）正确；命中测试用逆矩阵映射配套。
        const Point t = tf.translation;
        const Matrix2D mtx =
            Matrix2D::from_translate(t.x, t.y).compose(tf.matrix).compose(Matrix2D::from_translate(-t.x, -t.y));

        OffscreenPainterLease lease;
        Painter &sub = lease.get();
        sub.set_scale(dst.scale());
        sub.begin(static_cast<int>(local.size.width), static_cast<int>(local.size.height));
        paint_content(sub, Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = local.size},
                      Rect{.origin = t, .size = tf.content_size}, ctx);

        const Matrix2D abs = Matrix2D::from_translate(local.origin.x, local.origin.y).compose(mtx);
        // sub 是本次合成专用的离屏缓冲（由池租借、lease 析构时归还），且此处可能正处于
        // 祖先 DL 录制中：走移动版 composite，录制态直接接管其像素入池，省掉 to_image() 的
        // 整帧拷贝；该路径下缓冲被接管，下一次租借重新 `begin` 分配（与改动前等价）。
        dst.composite(std::move(sub), abs);
    }

    dst.set_alpha(saved_alpha);
}

auto Widget::paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void {
#ifdef AURORA_ENABLE_DEBUG
    // 渲染纯度守卫接线（GUIDELINE.md §27.5）：进入绘制上下文即递增 g_paint_depth，
    // 配合 current_timestamp() 的 !g_paint_depth 断言捕获「绘制中读全局时钟」的反模式。
    debug::PaintPurityGuard const aurora_paint_purity_guard;
    debug::check_render_purity();
#endif
    if (!show()) {
        return;
    }
    AURORA_PROFILE_COUNT(paint_nodes, 1);  // 本帧真正参与 paint 遍历的节点数（DL 命中的子树不计）
    detail::paint_timing().paint_nodes++;  // [性能排查] 镜像到光栅计时累加器，供 glue 归因
    paint_bounds_ = bounds;  // 记录绝对（窗口逻辑 dp）盒，供脏区裁剪绘制精确标记几何
    focus_bounds_ = bounds;  // 同源同值：方向键焦点导航的几何基准（见 focus_bounds_）

    const Modifier &mod = modifier();
    const bool cache = std::ranges::any_of(mod.nodes(), [](const std::shared_ptr<ModifierNode> &n) -> bool {
        return n->paint_kind() == ModifierNode::PaintKind::CacheLayer;
    });
    // 全局光栅状态世代（AA 模式 / 默认字体，见 FontEngine::raster_generation）：两类缓存都把
    // 光栅结果固化在生成/录制那一刻，而 mark_needs_paint 只沿父链向上失效、不触及后代缓存，
    // 故世代是「旧光栅是否已过期」的唯一 O(1) 判据——世代不匹配一律重绘，避免回放旧光栅。
    const std::uint64_t raster_gen = render::FontEngine::raster_generation();

    if (cache) {
        // 录制模式（GPU 帧 DL / 祖先 DL 缓存录制）：GPU 层缓存命令化路径——干净帧仅记一条
        // DrawLayer（子树零重绘、零像素搬运），失效帧记 BeginLayer + 子树 + EndLayer
        // （消费端重定向到常驻层纹理重绘子树）。失效判定与 paint_cache_ 同辙：内容脏
        // （invalidate_paint_cache）+ 尺寸 + 光栅世代 + 层代际（消费端层存储整体丢弃）。
        if (p.is_recording()) {
            if (gpu_layer_key_ == 0) {
                gpu_layer_key_ = render::detail::next_gpu_layer_key();
            }
            const std::uint64_t epoch = render::detail::gpu_layer_epoch();
            const Matrix2D place = Matrix2D::from_translate(bounds.origin.x, bounds.origin.y);
            if (gpu_layer_valid_ && gpu_layer_raster_gen_ == raster_gen && gpu_layer_epoch_ == epoch &&
                gpu_layer_size_.width == bounds.size.width && gpu_layer_size_.height == bounds.size.height) {
                p.draw_layer(gpu_layer_key_, place, p.scale());
                return;
            }
            p.begin_layer(gpu_layer_key_, bounds.size);
            render_into(p, Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size}, ctx);
            p.end_layer();
            p.draw_layer(gpu_layer_key_, place, p.scale());
            gpu_layer_size_ = bounds.size;
            gpu_layer_raster_gen_ = raster_gen;
            gpu_layer_epoch_ = epoch;
            gpu_layer_valid_ = true;
            return;
        }
        if (paint_cache_ && paint_cache_valid_ && paint_cache_raster_gen_ == raster_gen &&
            paint_cache_size_.width == bounds.size.width && paint_cache_size_.height == bounds.size.height) {
            p.composite(*paint_cache_, Matrix2D::from_translate(bounds.origin.x, bounds.origin.y));
            return;
        }
        paint_cache_ = std::make_unique<Painter>();
        paint_cache_->set_scale(p.scale());
        paint_cache_->begin(static_cast<int>(bounds.size.width), static_cast<int>(bounds.size.height));
        render_into(*paint_cache_, Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size}, ctx);
        paint_cache_size_ = bounds.size;
        paint_cache_raster_gen_ = raster_gen;
        paint_cache_valid_ = true;
        p.composite(*paint_cache_, Matrix2D::from_translate(bounds.origin.x, bounds.origin.y));
        return;
    }

    // Display List 快路径：仅恒等变换（无非离屏合成）参与录制/回放；
    // 旋转/缩放（非恒等 Transform）走 render_into 的离屏合成，保持原样不录制。
    // 含绘制副作用 / 每帧变动内容的控件（Hero / 转场层 / 导航宿主）不可缓存。
    // 脏区裁剪绘制（partial clip）期间跳过 DL：partial clip 下子树 paint 只画 clip 内子节点，
    // 此时录制 DL 会丢失 clip 外子节点命令，后续 full 帧 replay 该 DL 时永久丢失这些子节点，
    // 导致 partial 重绘与 full 重绘在同一像素产生不同结果。partial clip 帧 fall through 到
    // render_into 直绘（painter clip 栈保证越界裁剪），下帧 full 再重录完整 DL。
    if (!p.skip_dl_record() && mod.transform(bounds.size).matrix.is_identity() && can_cache_display_list()) {
        // 允许在外部裁剪（脏区裁剪）下命中/建立缓存：DL 本身不含外部裁剪，且所有光栅原语
        // （set_pixel / composite / fill_rect 等）在绘制时都会查裁剪栈——外部矩形裁剪会被
        // 逐像素尊重，故「在裁剪下回放缓存 DL」与「在裁剪下直绘」逐位一致，不会越界绘制。
        // 仅此一项即可消除「连续动画每帧产生脏区 → 根裁剪使全树 DL 缓存永久失效 → 每帧重录重放」
        // 的 11ms 级 glue 浪费（Google Play demo 稳态 banner/shimmer 动画持续标脏即此场景）。
        if (dl_valid_ && dl_raster_gen_ == raster_gen && bounds == last_paint_bounds_) {
            const double saved_alpha = p.global_alpha();
            AURORA_PROFILE_COUNT(dl_replays, 1);
            detail::paint_timing().dl_replays++;  // [性能排查] 镜像到光栅计时累加器，供 glue 归因
            display_list_.replay(p);  // 命中：整棵子树命令直接回放，跳过 paint 遍历
            p.set_alpha(saved_alpha);
            return;
        }
        const double saved_alpha = p.global_alpha();
        AURORA_PROFILE_COUNT(dl_records, 1);
        detail::paint_timing().dl_records++;  // [性能排查] 镜像到光栅计时累加器，供 glue 归因
        p.record(display_list_);  // 进入录制（清空并压栈）
        render_into(p, bounds, ctx);  // 全部绘制录入 display_list_（含子树）
        const bool was_dynamic = p.recording_is_dynamic();  // 在 stop() 前捕获
        p.stop();  // 退出录制（恢复 Direct）
        if (!was_dynamic) {
            dl_valid_ = true;
            dl_raster_gen_ = raster_gen;
            last_paint_bounds_ = bounds;
        }
        display_list_.replay(p);  // 立即回放（Direct）上屏
        p.set_alpha(saved_alpha);
        return;
    }
    // 不可缓存（或不可录制）的控件每帧必重绘：若正处于祖先录制中，标记该录制含动态内容，
    // 使祖先不缓存本控件的易变输出（见 Painter::mark_recording_dynamic）。
    if (p.is_recording()) {
        p.mark_recording_dynamic();
    }

    render_into(p, bounds, ctx);
}

auto Widget::invalidate_paint_cache() const -> void {
    paint_cache_valid_ = false;
    gpu_layer_valid_ = false;  // 子树内容变化：位图缓存与 GPU 层纹理一并失效
}

auto Widget::hit_test(const Point &local, const Rect &bounds, const BuildContext &ctx) -> Widget * {
    if (!show()) {
        return nullptr;
    }

    const Modifier &mod = modifier();
    // Transform 切片：命中区随内容盒平移/仿射变换（与绘制一致）。
    const Modifier::TransformInfo tf = mod.transform(bounds.size);
    const std::optional<Point> local_adj_opt = adjust_for_transform(tf, local);
    if (!local_adj_opt.has_value()) {
        return nullptr;
    }
    const Point &local_adj = *local_adj_opt;
    const Rect content_box{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = tf.content_size};
    // 自身盒尺寸按 hit_size 交给子类判定：链上没有 Align 时 hit_size == bounds.size，
    // 与历史行为逐位一致；有外侧 Align 时命中盒收缩到对齐后的子盒，与绘制盒同源。
    //
    // `self_box.origin` 取**内容盒**全局原点（与 `render_into` 喂 `paint_content` 的那份同源，
    // 见 `content_origin`），而非未经平移的布局盒原点：`local_adj` 已是内容局部坐标
    // （`adjust_for_transform` 减掉了 translation），故下传的 origin 必须与它同一坐标系，
    // 否则子节点记录的 `HitNode.origin` 会少减 `tf.translation`，派发器按 `global - origin`
    // 算出的 `local_position` 随之整体偏移（可达但点不准）。缺省路径（链上无
    // Padding / Align / Offset）tf.translation 恒为零，与改动前逐位相同。
    const Rect self_box{.origin = content_origin(bounds.origin, tf), .size = tf.hit_size};

    for (const auto &mn : mod.nodes()) {
        if (mn->kind() == ModifierNode::Kind::Input) {
            // local 是相对本 widget 原点的局部坐标，需与“内容矩形”（原点 0）比较；
            // 否则非原点控件（如纵向布局中的按钮）永远命中失败。
            if (content_box.contains(local_adj)) {
                return this;  // Clickable 拦截
            }
        }
    }

    return on_hit_test(local_adj, self_box, ctx);
}

auto Widget::hit_test_chain(const Point &local, const Rect &bounds, const BuildContext &ctx) -> std::vector<HitNode> {
    if (!show()) {
        return {};
    }

    const Modifier &mod = modifier();
    // Transform 切片：命中区随内容盒平移/仿射变换（与 hit_test / paint 一致）。
    const Modifier::TransformInfo tf = mod.transform(bounds.size);
    const std::optional<Point> local_adj_opt = adjust_for_transform(tf, local);
    if (!local_adj_opt.has_value()) {
        return {};
    }
    const Point &local_adj = *local_adj_opt;
    const Rect content_box{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = tf.content_size};
    // 命中盒尺寸按 hit_size 判定：链上无 Align 时等于布局盒（与历史行为逐位一致）；
    // 有外侧 Align 时收缩到对齐后的子盒，使「什么都没画的展开区」不再吞点击。
    //
    // `self_box.origin` 取**内容盒**全局原点（与 `render_into` 喂 `paint_content` 的那份同源，
    // 见 `content_origin`），而非未经平移的布局盒原点：`local_adj` 已是内容局部坐标
    // （`adjust_for_transform` 减掉了 translation），下传 origin 必须与它同一坐标系，否则
    // 子节点记录的 `HitNode.origin` 会少减 `tf.translation`，派发器按 `global - origin` 算出的
    // `local_position` 随之整体偏移（可达但点不准）。缺省路径（链上无 Padding / Align / Offset）
    // tf.translation 恒为零，与改动前逐位相同。
    const Rect self_box{.origin = content_origin(bounds.origin, tf), .size = tf.hit_size};
    const Rect self_local{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = tf.hit_size};
    const bool hit_shrunk = tf.hit_size.width != bounds.size.width || tf.hit_size.height != bounds.size.height;

    // 收集子树（后代）命中链（不含自身）。后代链中各节点 origin 已由递归下降填入（相对根）。
    std::vector<HitNode> descendants = on_hit_test_chain(local_adj, self_box, ctx);

    // 本节点是否进入命中链：自身可点击（Button 的 on_click 或 Clickable 修饰）、
    // 自身有 Input 修饰（Draggable/LongPress）覆盖该点、存在命中的后代（作为祖先），
    // 或自身为可滚动目标（wants_scroll：滚轮沿命中链找最近可滚动者——
    // 内容全非可点击时滚动容器自身也必须在链内，否则滚轮落空）。
    // 注意：on_hit_test_chain 仅返回后代链（不含自身），自身是否入链统一在此决定，
    // 避免叶控件在 on_hit_test_chain 返回 [this] 时与基类前缀自身重复入链。
    bool self_hit = !descendants.empty() || (wants_click() && (!hit_shrunk || self_local.contains(local_adj)));
    if (!self_hit && wants_scroll() && content_box.contains(local_adj)) {
        self_hit = true;
    }
    if (!self_hit) {
        for (const auto &mn : mod.nodes()) {
            if (mn->kind() == ModifierNode::Kind::Input && content_box.contains(local_adj)) {
                self_hit = true;
                break;
            }
        }
    }
    // 追加命中盒（覆盖绘制区）：点在盒内即自身入链。缺省无追加盒 ⇒ 本项恒 false，
    // 与历史行为逐位等价；有 Align 收缩命中盒（`hit_shrunk`）时，覆盖区正是靠这一项入链。
    // 用 covers_own_extra_hit_box（只看本控件自己的申报）而非聚合入口：自身入链意为
    // 「本控件接管这一个点」，后代申报的命中归后代所有，把中间容器一并拽进链会改变链的组成。
    // self_box.origin 即本控件**内容盒**原点在视口坐标系中的位置（与绘制同源，且是命中链里
    // 逐层下传的那份），是翻转判据所需的全局偏移——与绘制期写回的 focus_bounds_ 无关，
    // 不受其缓存缺口影响。
    if (!self_hit && covers_own_extra_hit_box(local_adj, ctx, self_box.origin)) {
        self_hit = true;
    }

    if (self_hit) {
        // 避免与 on_hit_test_chain 已返回自身（叶控件在命中点返回 [this]）重复入链。
        bool self_in_chain = false;
        for (const auto &d : descendants) {
            if (d.ptr == this) {
                self_in_chain = true;
                break;
            }
        }
        // 原地前插而非新建 result 再整链拷贝：省掉了逐层 vector 分配与整链拷贝。
        // 残余成本并未归零：每层前插把已收集的 k 个元素整体后移一位，深度 k 累计 O(k²) 次移动；
        // 且 `size == capacity` 时仍按几何级数扩容，每次命中有约 ⌈log₂k⌉ 次分配。
        // 进一步降本要改收集方向（尾插 + 最外层 reverse，需一枚递归深度）或改
        // `on_hit_test_chain` 为出参收集（公共签名 + 全部覆写）；链深 5–15 时两者差值在亚微秒级，
        // 低于测量噪声，故保留现状。
        if (!self_in_chain) {
            // 记入链的 origin 必须是**内容盒**原点（self_box.origin），与绘制同源：
            // 派发器按 `global - it.origin` 本地化坐标，用布局盒原点会让 `local_position`
            // 少减沿途累计的 `tf.translation`（Dropdown 按 local.y 反算选项序号即错位一档）。
            descendants.insert(descendants.begin(), HitNode(this, weak_from_this(), self_box.origin));
        }
        return descendants;
    }
    return descendants;
}

auto Widget::extra_hit_box(const BuildContext &ctx, const Point &ancestor_offset) const -> std::optional<Rect> {
    (void)ctx;
    (void)ancestor_offset;
    return std::nullopt;  // 缺省不追加：可命中区 == 自身布局盒
}

auto Widget::window_bounds() const -> std::optional<Rect> {
    // 与 `paint_bounds()` 的根本区别：那个是**绘制期写入**、坐标系随祖先的缓冲录制方式而变；本入口
    // 查询时现算、恒为窗口逻辑 dp。故不读任何绘制期缓存成员（它们有 DL 缓存缺口，见 paint_bounds）。
    if (!show()) {
        return std::nullopt;  // show==false ⇒ 布局期尺寸被夹成零盒，无有效几何
    }
    if (!has_measured_) {
        // 从未布局过：没有任何可上报的窗口盒。注意**不能**用「尺寸为零」代替本判据——零尺寸控件
        // （无内容控件、布局单测的探针桩）同样有确定的位置，它的窗口盒是有效答案而非空值。
        return std::nullopt;
    }
    const auto *child = this;  // 逐层上溯时会被 `child = parent` 改写，故是指向 const 的指针而非常指针
    const Widget *parent = layout_parent_;
    if (parent == nullptr) {
        // 自身即根：根的窗口盒原点取**最近一次绘制实际使用的根盒**——`Window::run_paint` 以
        // `{0,0}` 起绘，故正常窗口里恒为窗口原点；但根也可能被宿主摆在非原点（嵌入另一棵树、
        // 离屏出图），此时根原点不是 (0,0) 而只有绘制记录知道。未绘制过则回落窗口原点。
        //
        // ⚠️ 这条**只对根成立**：根之上没有缓冲录制祖先，故其绘制读数就是窗口坐标；对有祖先的
        // 控件绝不能这样取（那正是 paint_bounds 不可信的原因，见上）。
        const Point root_origin = paint_bounds_.size.width > 0.0F || paint_bounds_.size.height > 0.0F
                                      ? paint_bounds_.origin
                                      : Point{.x = 0.0F, .y = 0.0F};
        return Rect{.origin = root_origin, .size = size_};
    }
    // 本控件在父子视图里的盒：几何权威在父侧的 Node 上（见 04-widget.md §6.1「几何权威在 Node」），
    // 故**尺寸也取自该 Node**而非 `size_`——`size_` 是本控件 `on_layout` 的自报尺寸，与父写入
    // `Node::bounds_` 的盒可以不同（如自报零尺寸的探针桩、或父施加了额外约束）。
    Rect self_in_parent{};

    // 逐层上溯。递推式与 `Container::on_paint` 的下降式逐字同构，只是方向相反：
    //   子的窗口布局原点 = 父的窗口布局原点 + 父 Modifier 的内容平移 + 子在父内容区内的盒原点
    // 「父的滚动修正」一项只对滚动宿主非零：`Scroll` 的内容子节点盒写的是**内容坐标**（不含偏移），
    // 须扣掉滚动量才是它在视口里的真实位置（见 scroll.h 的「几何与命中契约」）。
    // `LazyList` / `LazyRow` / `GridView` 的偏移已参与子布局（子 bounds 直接是视口坐标），
    // 它们的 `scroll_content_offset` 保持缺省零值。
    //
    // 「坐标系重映射」是另一类、语义相反的修正：`Popup` 按 `anchor_`（**全局**坐标）绘制与命中
    // 内容，其 `on_paint` / `on_hit_test_chain` 全程不参与 `Popup` 自身在树中的位置，故经过该层时
    // 已累加的量要被 `anchor_` **替换**、且其上祖先链一律不再参与——与上面那个**加性**滚动修正
    // 不可代偿，故走另一个钩子（见 widget.h 的 `child_content_origin`）。此处不做类型判断：
    // 「哪类宿主重映射坐标系」由容器自己显式声明。
    Point origin{.x = 0.0F, .y = 0.0F};  // 相对本控件内容盒原点的累计偏移（自叶向根）
    for (;;) {
        // 几何权威只在父侧的 Node 上（见 04-widget.md §6.1），Widget 自身不持有 ⇒ 每层按地址
        // 比对回本控件在父子视图里的盒。虚拟化容器的 live_ 项不在 `child_nodes()` 里，那种形态
        // 走下面的 nullopt 出口（几何不可定），不猜。
        const std::vector<Node> &siblings = parent->child_nodes();
        // 兄弟下标的可校验缓存：命中只做一次「下标未越界 + 该槽仍是本控件」的地址比对，
        // 未命中（首次查询、父容器增删兄弟导致位移）才退回线性扫描并回写下标。上溯链每层
        // 只查一次，故缓存让重复查询（弹层锚定 / 焦点滚入视野 / 无障碍盒查询）从每层 O(兄弟数)
        // 降到 O(1)；有效性由指针比对而非失效通知保证——容器改子表无需知情。
        std::size_t index = child->sibling_index_hint_;
        if (index >= siblings.size() || &siblings[index].widget() != child) {
            const auto it =
                std::ranges::find_if(siblings, [&child](const Node &n) -> bool { return &n.widget() == child; });
            if (it == siblings.end()) {
                return std::nullopt;
            }
            index = static_cast<std::size_t>(it - siblings.begin());
            child->sibling_index_hint_ = index;
        }
        const Rect cb = siblings[index].bounds();
        if (child == this) {
            self_in_parent = cb;  // 只取**本控件自身**那一份；后续迭代拿到的是祖先的盒
        }
        // 坐标系重映射宿主的基准替换：累计量是「本控件内容盒原点 → 根」的路程，宿主把整棵子树
        // 摆在另一个绝对基准上，故以其返回值替换并终止上溯。
        if (const std::optional<Point> mapped = parent->child_content_origin(); mapped.has_value()) {
            return Rect{.origin = *mapped + origin, .size = self_in_parent.size};
        }
        Point scroll_delta{.x = 0.0F, .y = 0.0F};
        parent->scroll_content_offset(cb.origin, scroll_delta);
        // 父 Modifier 的平移按**该父实际用于绘制的盒尺寸**重算：绘制侧 `render_into` 收到的是
        // 「父下传的子盒尺寸」，故这里用 cb.size 而非父的 size_——相等时无差别，不等时与绘制同源。
        const Modifier::TransformInfo tf = parent->modifier().transform(cb.size);
        origin = origin + cb.origin + scroll_delta + tf.translation;
        const Widget *grand = parent->layout_parent();
        if (grand == nullptr) {
            break;  // parent 即根：根的窗口布局原点为 (0,0)，已在 origin 的起值里
        }
        child = parent;
        parent = grand;
    }
    return Rect{.origin = origin, .size = self_in_parent.size};
}

auto Widget::covers_own_extra_hit_box(const Point &local, const BuildContext &ctx, const Point &ancestor_offset) const
    -> bool {
    const std::optional<Rect> extra = extra_hit_box(ctx, ancestor_offset);
    return extra.has_value() && extra->contains(local);
}

auto Widget::may_declare_extra_hit_box() const -> bool { return may_declare_extra_hit_box_at(); }

auto Widget::covers_extra_hit_box(const Point &local, const BuildContext &ctx, const Point &ancestor_offset) const
    -> bool {
    // 子树申报位为假 ⇒ 自身与全部后代都不可能申报追加盒，整段聚合（自身申报 + 递归下降）跳过。
    // 判定是保守下界（缺省 true），故不覆写者的结果逐位不变；省掉的是「注定全假」的虚调用与
    // 逐层坐标折算——普通卡片表里这类子树占绝大多数（全库仅三处覆写 extra_hit_box）。
    if (!may_declare_extra_hit_box_at()) {
        return false;
    }
    // 聚合 = 自身申报 ∪ 子树申报。自身段 O(1)，后代段沿 child_nodes() 逐层折算偏移下探，
    // 与 on_hit_test_chain 的下降式同构 —— 故结果等价于「从本控件出发走一次命中链」。
    if (covers_own_extra_hit_box(local, ctx, ancestor_offset)) {
        return true;
    }
    return covers_descendant_extra_hit_box(local, ctx, ancestor_offset);
}

auto Widget::covers_descendant_extra_hit_box(const Point &local, const BuildContext &ctx,
                                             const Point &ancestor_offset) const -> bool {
    const std::vector<Node> &kids = child_nodes();
    return std::ranges::any_of(kids, [&local, &ctx, &ancestor_offset](const Node &child) {
        const Rect cb = child.bounds();
        // 折算到子节点本地坐标（与 Container::on_hit_test_chain 的下降式逐字同构）。
        // 不先判 cb.contains：追加盒本就画在子布局盒之外，用布局盒剪枝会把覆盖区剪掉。
        // 全局偏移同步累加子节点原点：与 hit_test_chain 把 bounds.origin 逐层下传同源，
        // 使「离视口多远」这类翻转判据不必依赖绘制期写回的绝对盒（focus_bounds_ 有缓存缺口）。
        const Point child_offset{.x = ancestor_offset.x + cb.origin.x, .y = ancestor_offset.y + cb.origin.y};
        return child.widget().covers_extra_hit_box(local - cb.origin, ctx, child_offset);
    });
}

auto Widget::covers_remapped_descendant(const Point &local, const BuildContext &ctx, const Point &self_origin) const
    -> bool {
    // public 非虚转发入口 → protected virtual。与 covers_extra_hit_box 的分层同构：
    // 容器下降闸要对 child.widget()（任意派生类实例）提问，protected 成员在派生类里不可达。
    return covers_remapped_descendant_at(local, ctx, self_origin);
}

auto Widget::paints_outside_layout_box() const -> bool { return paints_outside_layout_box_at(); }

auto Widget::mount(const BuildContext &ctx) -> void {
    if (mounted_) {
        // 同宿主重复挂载：跳过（转场切换复用同一 widget 实例这一既有保护不得移除）。
        // 判据是「两侧都声明了宿主且不同」才换宿主：host_id 为 0 表示未声明（无头渲染 / 裸 ctx），
        // 拿它去和窗口宿主比会把无头渲染误当成换宿主，白白重挂一遍。
        const bool same_host = (ctx.host_id == 0U) || (mount_ctx_.host_id == 0U) || (mount_ctx_.host_id == ctx.host_id);
        if (same_host) {
            return;
        }
        // 换宿主重挂：先干净卸载（释放旧宿主派生的订阅与定时档），否则旧订阅一直活着、新 ctx 又拿不到。
        unmount();
    }
    mounted_ = true;
    mount_ctx_ = ctx;
    wire_signals();

    // 含需每帧计时的手势（LongPress/Draggable）或 Tooltip 延迟检测时，开启 tick 驱动，
    // 使 Widget::tick 不提前返回，从而正确推进 Tooltip 延迟计时。
    const Modifier &mod = modifier();
    if (mod.has_gesture() || mod.has_tooltip()) {
        needs_gesture_tick_ = true;
    }

    on_mount(ctx);
}

auto Widget::wire_signals() -> void {
    StateSink sink;
    collect_signals(sink);
    sink.push(modifier_source_);
    sink.push(show_source_);
    signal_subscriptions_ = sink.watch([this]() { on_signal_dirty(); });
}

auto Widget::unmount() -> void {
    if (!mounted_) {
        return;  // 幂等：未挂载即调用是空操作，不留半个退订状态
    }
    mounted_ = false;
    // 先派发再清订阅：子类在 on_unmount 里仍可安全读自己的状态；订阅凭证的销毁（退订）发生在其后。
    on_unmount(mount_ctx_);
    signal_subscriptions_.clear();
    needs_gesture_tick_ = false;
    mount_ctx_ = BuildContext{};
}

auto Widget::request_focus() -> void {
    if (FocusManager *fm = current_focus_manager()) {
        fm->request_focus(this);
    }
}

// ---- 属性链接槽的移动面（`widget.h` 中声明，定义点收在此 TU）----
//
// 两件都要越出 `PropsHost` 自己的指针：`take_over` 要把 `PropsHost *` 下行成 `Widget *`（本类的定义点在
// `Widget` 之前，且 `props_link_->host` 按控件记账），`drop` 要经 `PropsLink` 置空宿主指针（它定义在
// `widget/props.h`）——都只能离头定义。那次下行由构造保证：`PropsHost` 除了 `Widget` 的基类子对象没有
// 第二种用途，故 `dynamic_cast` 在这里既拿不到「不是 Widget」的负例，又要给每只控件移动都要走的钩子
// 加上 RTTI 判定；lint 口径见 `CODING_STANDARDS.md` §5.2 与 `include/aurora/window/window.h` 的先例。
//
// `take_over()` 只做一件事：把这条链接位的宿主指针改成本控件，而且**只在它确实还绑在刚被搬空的那只
// 来源控件上时**才改。它不做任何「属性子对象在宿主里的位置」推算 —— 那是被否决过的相对偏移形态
// （切出宿主搬移属性对象时会在宿主之外算出一个地址当 owner 用，即伪造指针）。宿主的槽认回新的属性
// 子对象是属性侧移动构造的活，见 `AbstractProps` 的 `adopt()`；判据不同、各补一半，两端合起来才是
// 一次完整的重绑。
auto detail::PropsHost::take_over(PropsHost &source) -> void {
    // NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast): PropsHost 仅作为 Widget 的基类存在
    if (props_link_ != nullptr && props_link_->host == static_cast<Widget *>(&source)) {
        props_link_->host = static_cast<Widget *>(this);
    } else {
        // 来源那条链接已脱钩（或已被切出宿主的属性对象认走到别处）：本槽不认它，否则两只控件会争
        // 同一条链接，先析构的一边会把另一边的接线清掉。
        props_link_ = nullptr;
    }
    // NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)
}

auto detail::PropsHost::drop() -> void {
    if (props_link_ != nullptr) {
        props_link_->drop_host();
        props_link_ = nullptr;
    }
}

Widget::~Widget() {
    // 析构即取消在途系统拖出会话：事件驱动会话跨越多个帧，控件可能在会话期间被移除；
    // 不取消则 OS 侧仍会回调 DragOffer::provide，访问已销毁的控件状态。终态回调的派活另按
    // 双轨判活处理（shared_ptr 持有轨回收后 lock 失败即跳过；栈 / 成员对象轨的终态经帧循环
    // 投递时控件可能已析构，故先把存活令牌置 false，回调据此跳过——cancel 只登记终态，
    // 投递发生在之后的 pump_reads()，光靠「析构即取消」挡不住那次投递）。
    if (drag_session_active_) {
        drag_session_active_ = false;
        if (drag_session_alive_) {
            *drag_session_alive_ = false;
        }
        system_drag::cancel();
    }
}

auto Widget::begin_system_drag() -> Result<void> {
    // 要约由控件自己声明（on_provide_drag），会话本身交给 system_drag 入口——控件层不认识
    // 平台后端，也不持有宿主句柄，这层只做「有数据才发起」的判据。
    const std::optional<DragOffer> offer = on_provide_drag();
    if (!offer.has_value()) {
        // 控件自称无要约：从未发起过会话，故不派发终态（无可收尾的拖出态）。
        return make_error_raw(
            ErrorCode::SystemDragNotSupported,
            "begin_system_drag: the widget provides no drag offer (on_provide_drag returned nullopt)");
    }
    // 双轨判活（与 HitNode 同款）：由 shared_ptr 持有的控件以 weak_from_this() 守卫，
    // 回收后跳过派发；栈 / 成员对象的控件其生命周期由持有者保证，靠「析构即取消」+
    // 存活令牌兜底（终态经帧循环投递，光靠析构取消挡不住投递时的那一次解引用）。
    const std::weak_ptr<Widget> self = weak_from_this();
    const bool guarded = self.lock() != nullptr;
    Widget *const raw = this;
    const auto alive = std::make_shared<bool>(true);
    drag_session_alive_ = alive;
    Result<void> started =
        system_drag::begin(*offer, [self, alive, guarded, raw](SystemDragOutcome outcome, DragAction action) {
            std::shared_ptr<Widget> keepalive;
            Widget *w = raw;
            if (guarded) {
                keepalive = self.lock();
                w = keepalive.get();
                if (w == nullptr) {
                    return;  // 控件已回收：跳过派发
                }
            } else if (alive && !*alive) {
                return;  // 控件已析构（析构即取消时置 false）：跳过派发
            }
            w->drag_session_active_ = false;  // 会话已终结：清在途标记
            if (outcome == SystemDragOutcome::Cancelled) {
                w->on_system_drag_cancel();  // 取消路径：cancel 严格早于 end 投递
            }
            w->on_system_drag_end(outcome, action);
        });
    if (!started) {
        // 会话未建立（无后端 / 能力位 false / 要约不合法）：直接终态收尾，无 begin 回调。
        on_system_drag_end(SystemDragOutcome::Failed, DragAction::None);
        return started;
    }
    // 发起成功：会话已建立、进入拖动。
    drag_session_active_ = true;
    on_system_drag_begin();
    return {};
}

auto Widget::collect_signals(StateSink & /*out*/) -> void {}

auto Widget::describe() const -> WidgetDescriptor { return WidgetDescriptor{.name = type_name()}; }

auto Container::collect_signals(StateSink &out) -> void {
    for (Node &child : children_) {
        child.widget().collect_signals(out);
    }
}

}  // namespace aurora
