#pragma once

// ============================================================================
// 无障碍语义树构建器（widget 层）
// ----------------------------------------------------------------------------
// 本头承载**需要 `Widget` 完整定义**的无障碍语义树构建逻辑：几何盒取值、Name 回退链
// （唯一文本子节点 / 兄弟标签关联）、递归节点与整树构建。
//
// 为何单列在 `widget/` 而非与类型同处 `core/accessibility.h`：语义树构建本质是**对控件树
// 的遍历**（调 `Widget::for_each_child` / `child_nodes()` / `window_bounds()` / `accessibility_*()`
// 钩子），据此 `core/`（基础层）会反向依赖 `widget/`（组件层），违反「core/ 不依赖任何其他
// aurora 模块」的硬边界。拆分后 `core/accessibility.h` 只保留纯数据类型与指针级钩子，
// 本头承担全部的树上遍历；`core/` 的跨模块依赖因此归零（见 ARCHITECTURE.md §2）。
//
// 依赖方向：widget/ → core/（单向）。本头是 `core/accessibility.h` 的**下游**，反之不成立。
// ============================================================================

#include <algorithm>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "aurora/core/accessibility.h"
#include "aurora/core/diagnostics.h"
#include "aurora/widget/widget.h"

namespace aurora {

namespace detail {

/// @brief 控件子树是否含语义模态边界（建树期裁剪用，不落进 AccessibilityNode 公共字段）。
/// @param w 待检查的控件。
/// @return 本控件或其任一可见后代声明了模态时为 true。
[[nodiscard]] inline auto subtree_has_modal(const Widget &w) -> bool {
    if (w.is_accessibility_modal()) {
        return true;
    }
    const auto &nodes = w.child_nodes();
    if (!nodes.empty()) {
        return std::any_of(nodes.begin(), nodes.end(),
                           [](const Node &child) { return subtree_has_modal(child.widget()); });
    }
    bool found = false;
    w.for_each_child([&found](const Widget &child) -> void {
        if (!found && child.show()) {
            found = subtree_has_modal(child);
        }
    });
    return found;
}

/// @brief 控件几何盒的**三级回退**：窗口盒 → 绘制盒 → 调用方给的布局累加盒。
///
/// 三级的必要性（每一级都对应一类真实形态，缺一级就丢一类控件的几何）：
/// ① `Widget::window_bounds()`：语义树真正需要的坐标——读屏与 UIA / AT-SPI2 桥报的是控件在
///    **窗口**里的位置。恒为窗口逻辑 dp，不依赖是否绘制过。
/// ② `Widget::paint_bounds()`：**绘制期写入**的读数，仅在已绘制时非空。它不是恒定的窗口坐标
///    （`Scroll` 内容后代为缓冲坐标，原点含 `-buffer_origin_y_`；`Popup` / 非恒等 matrix 同理），
///    且在显示列表缓存命中的帧上不会刷新——故只作次选，绝不单独依赖。
/// ③ 调用方按布局累加得到的盒：覆盖「父容器直接写 `Node::bounds_` 而不调子控件 `layout`」的形态
///    （自报尺寸为零的探针桩、某些虚拟化条目），此时子控件从未测量过、`window_bounds()` 返回空值，
///    但绘制盒与布局盒仍然有效。
///
/// @param w          目标控件
/// @param layout_box 调用方按布局累加得到的候选盒（第三级回退值）
/// @return 三级中第一个非空的盒；全为空时原样返回 `layout_box`
[[nodiscard]] inline auto resolved_geometry_box(const Widget &w, const Rect &layout_box) -> Rect {
    if (const std::optional<Rect> window_box = w.window_bounds()) {
        return *window_box;
    }
    const Rect painted = w.paint_bounds();
    if (painted.size.width > 0.0F || painted.size.height > 0.0F) {
        return painted;
    }
    return layout_box;
}

/// @brief 语义几何盒取值：`resolved_geometry_box` 的语义树侧别名（读数口径见该函数）。
[[nodiscard]] inline auto accessibility_box(const Widget &w, const Rect &layout_box) -> Rect {
    return resolved_geometry_box(w, layout_box);
}

/// @brief 控件「自带/声明的可读文本」：`explicit` 声明优先于 `accessibility_label()` 覆写。
///
/// 既用作 Name 回退链的「显式声明」一级，也用作**标签来源**（父级把子/兄弟节点的这段文本当名字读）。
/// 二者必须同源：只覆写钩子的控件（`Text` / `Button`）与只调 `set_accessibility_label()` 的
/// 控件（叶子控件）都得能被对方引用。
/// @note 虚钩子默认实现即返回显式声明值，故本函数对未覆写者恒等于 `accessibility_label()`；
///       差别只在**覆写了钩子**的控件上——此时宿主声明仍压制自带文案（宿主覆盖控件语义）。
/// @param w 目标控件
/// @return 非空的 `set_accessibility_label()` 声明优先，否则为 `w.accessibility_label()` 钩子文本
[[nodiscard]] inline auto declared_label(const Widget &w) -> std::string {
    if (const auto &explicit_label = w.explicit_accessibility_label(); !explicit_label.empty()) {
        return explicit_label;
    }
    return w.accessibility_label();
}

/// @brief 直接子节点中的「唯一文本子节点」文本（Name 回退链最后一级）。
///
/// 图标 + 文字按钮是常见形态：容器本身无 label，其唯一 `Text` 子节点即读屏应念的内容。
/// 多个文本子节点时**不猜测**（避免把整段内容拼成名字），返回空串交由调用方回落。
/// @param w 容器控件，遍历其可见直接子节点
/// @return 恰有一个可见文本子节点（Text/RichText/Label）时返回其 `declared_label`，否则空串
[[nodiscard]] inline auto unique_text_child_name(const Widget &w) -> std::string {
    std::string found;
    int text_children = 0;
    w.for_each_child([&found, &text_children](const Widget &child) -> void {
        if (!child.show()) {
            return;
        }
        const char *tn = child.type_name();
        if (tn == nullptr) {
            return;
        }
        const std::string_view name{tn};
        if (name != "Text" && name != "RichText" && name != "Label") {
            return;
        }
        ++text_children;
        if (text_children == 1) {
            found = declared_label(child);
        }
    });
    return (text_children == 1) ? found : std::string{};
}

/// @brief 兄弟标签关联（Name 回退链的「兄弟」级）。
///
/// CheckBox / Switch / Slider 是无内置文本的叶子控件，其可读标签通常是**同容器的兄弟**
/// `Text` / `Label` / `RichText` 节点（如 `Row { Text("启用"), Checkbox() }`）。「唯一文本子
/// 节点」级兜底只在标签是**子节点**时命中，对兄弟形态失效。
///
/// 启发式：在父容器的直接子节点中，找到与控件**垂直重叠**且**水平相邻**（间隙 ≈ 0，容差 12 DIP）
/// 的文本兄弟，取几何最近者作为标签。仅对需要标签的控件角色生效，避免对 Button / Generic
/// 等误关联。无父 / 几何缺失（未绘制）时安全回落空串。
///
/// @note RTL 下标签可能在控件右侧；本兜底接受左右两侧的最近者，方向无关。
/// @param w   需要标签的叶子控件（仅 Checkbox / Switch / Slider 角色生效）
/// @param box 建树已知的本节点窗口盒；为空盒时现取 `w.window_bounds()`
/// @return 父容器内垂直重叠且水平相邻、几何最近的可见文本兄弟的标签；无父/无几何/无兄弟时为空串
[[nodiscard]] inline auto sibling_label_name(const Widget &w, const Rect &box) -> std::string {
    const AccessibilityRole role = w.accessibility_role();
    if (role != AccessibilityRole::Checkbox && role != AccessibilityRole::Switch && role != AccessibilityRole::Slider) {
        return std::string{};
    }
    const Widget *parent = w.layout_parent();
    if (parent == nullptr) {
        return std::string{};
    }
    // 自身盒：优先调用方已知的盒（建树时算出的窗口盒），否则走三级回退现取。
    const Rect wb = resolved_geometry_box(w, (box.size.width > 0.0F || box.size.height > 0.0F) ? box : Rect{});
    if (wb.size.width <= 0.0F || wb.size.height <= 0.0F) {
        return std::string{};  // 几何缺失：不安全关联
    }
    const Point wc{.x = wb.origin.x + (wb.size.width * 0.5F), .y = wb.origin.y + (wb.size.height * 0.5F)};
    constexpr float tol = 12.0F;
    std::string best;
    double best_score = std::numeric_limits<double>::infinity();
    parent->for_each_child([&](const Widget &sib) -> void {
        if (&sib == &w) {
            return;
        }
        const char *tn = sib.type_name();
        if (tn == nullptr) {
            return;
        }
        const std::string_view name{tn};
        if (name != "Text" && name != "RichText" && name != "Label") {
            return;
        }
        const std::string label = declared_label(sib);
        if (label.empty()) {
            return;
        }
        // 兄弟盒走同一套三级回退：与自身盒、语义树主路径同源，避免启发式在某一层换坐标系。
        const Rect sb = resolved_geometry_box(sib, Rect{});
        if (sb.size.width <= 0.0F || sb.size.height <= 0.0F) {
            return;
        }
        // 垂直重叠（带容差）：标签与控件应在同一行。
        const bool v_overlap = (sb.origin.y + sb.size.height) >= (wb.origin.y - tol) &&
                               sb.origin.y <= (wb.origin.y + wb.size.height + tol);
        if (!v_overlap) {
            return;
        }
        const Point sc{.x = sb.origin.x + (sb.size.width * 0.5F), .y = sb.origin.y + (sb.size.height * 0.5F)};
        // 水平相邻：标签在左（gap = 控件左 − 标签右）或在右（gap = 标签左 − 控件右）。
        const double gap = (sc.x <= wc.x) ? (wb.origin.x - (sb.origin.x + sb.size.width))
                                          : (sb.origin.x - (wb.origin.x + wb.size.width));
        if (gap < -tol || gap > tol) {
            return;  // 非相邻（间隙过大或重叠过多）
        }
        const double score = std::abs(gap) + std::abs(sc.y - wc.y);
        if (score < best_score) {
            best_score = score;
            best = label;
        }
    });
    return best;
}

/// @brief Name（可访问名）回退链（对标 ARIA accessible name computation）。
///
/// ```
/// name = labelled_by 所指控件的名字（引用式关联，`set_labelled_by`，最高优先级）  // ← 后置遍历覆盖
///      ?: explicit_accessibility_label()              // 宿主显式声明（`set_accessibility_label`）
///      ?: accessibility_label()                       // 控件自带文案（Button 的 label / Text 的内容…）
///      ?: 文本内容（Text / TextInput 的 value）       // 文本类控件的内容即名字
///      ?: 兄弟标签关联（最近且相邻的文本兄弟）          // CheckBox/Slider 等叶子控件
///      ?: 唯一 Text 子节点的文本                      // 图标 + 文字按钮
///      ?: ""                                          // 装饰节点，交由树裁剪口径忽略
/// ```
/// @note 第三、四级只取**几何已绘制**的兄弟盒，未绘制时安全回落空串。
/// @note 只对本控件求值，不含子节点递归（后两级是唯一例外，且只在恰好一个文本子节点时生效）。
/// @note 最高优先级的引用式关联**不在**本函数内求值：引用可指向树序上更靠前的节点，单趟递归
///       无从查起，故由 `apply_labelled_by_relations` 在整树建好后覆盖 `name`（见该函数说明）。
/// @param w    求值的控件（只对本控件求值，不递归子树）
/// @param role 本节点角色：Text/TextInput 时启用「文本内容」级
/// @return 回退链首个非空结果（声明文案→自带文案→文本内容→兄弟标签→唯一文本子节点），全空为空串
[[nodiscard]] inline auto resolve_accessibility_name(const Widget &w, AccessibilityRole role) -> std::string {
    if (auto label = declared_label(w); !label.empty()) {
        return label;
    }
    if (role == AccessibilityRole::Text || role == AccessibilityRole::TextInput) {
        if (const auto text = w.accessibility_text(); !text.empty()) {
            return std::string{text};
        }
        return w.accessibility_value();
    }
    std::string sib = sibling_label_name(w, Rect{});
    if (!sib.empty()) {
        return sib;
    }
    return unique_text_child_name(w);
}

/// @brief 引用式标签关联（对标 `aria-labelledby`）：一次投影内的键索引与待解析表。
///
/// 为何是**后置遍历**而不是在 `resolve_accessibility_name` 里查：名回退链的求值只见到本控件
/// （无根、无全树），而引用可指向树内任意位置的控件，包括**树序上更靠前**的（先声明的标题）——
/// 单趟递归建树时目标尚未可知或已建完，两侧都要照顾就得两趟。此处自持一棵已建好的节点树，
/// 一趟收集 + 一趟解析，成本 O(节点数)，与建树同阶。
struct LabelRefIndex {
    std::unordered_map<std::string, AccessibilityNode *> by_key;  ///< `stable_key` → 节点（先序者胜）
    std::vector<AccessibilityNode *> pending;  ///< 声明了 `labelled_by` 的节点
};

/// @brief 降级申报去重：同一原因的提示**每进程一次**，避免读屏在线时逐帧刷屏。
/// @note Thread: main-thread only（无障碍全链如此，见 `AccessibilityNode` 的 `@note Thread`）
/// @param reason 降级提示文案，同时作为每进程去重集的键
inline auto report_label_ref_once(const std::string &reason) -> void {
    // 惰性构造的函数内 static 去重集：其语义就是「每进程一次」，首建时刻必须晚于任何调用点，
    // 与跨 TU 静态初始化顺序无关（本检查的担心面）。仅浏览器口径命中——native 遍同一份代码不报
    // （CODING_STANDARDS.md §5.2 的口径差异）。
    // NOLINTNEXTLINE(bugprone-dynamic-static-initializers)
    static std::unordered_set<std::string> reported;  // NOLINT(concurrency-mt-unsafe)
    if (reported.contains(reason)) {
        return;
    }
    reported.insert(reason);
    Diagnostics::degraded(reason, {.where = "accessibility_labelled_by", .code = "a11y-labelled-by-degraded"});
}

/// @brief 先序收集：建键索引、登记待解析引用，并对同键重名给出一次提示。
/// @param n   当前子树根节点（递归遍历其 children）
/// @param idx 累加结果的键索引与待解析表
inline auto collect_label_refs(AccessibilityNode &n, LabelRefIndex &idx) -> void {
    if (!n.stable_key.empty()) {
        if (const auto [at, inserted] = idx.by_key.emplace(n.stable_key, &n); !inserted) {
            report_label_ref_once(
                "Multiple widgets in the same semantic tree declare the same stable_key, "
                "labelled-by references take the first in preorder: " +
                n.stable_key);
        }
    }
    if (!n.labelled_by.empty()) {
        idx.pending.push_back(&n);
    }
    for (AccessibilityNode &child : n.children) {
        collect_label_refs(child, idx);
    }
}

/// @brief 解析单个引用节点：先解目标自身（链式引用逐层展开），再让本节点的名字取目标之名。
///
/// 入栈在查表**之前**，故自引用（`A.labelled_by == A.stable_key`）与多节点环同走一条判据；
/// 断环只惩罚「闭合环的那一个节点」（其关系不投影、名字保留自身），链上其余节点仍取目标终名，
/// 因而在三桥侧投影出的关系图始终是**无环**的。
/// @param n      待解析节点（`labelled_by` 非空）
/// @param idx    键索引
/// @param done   已解析集合：菱形引用（A→B、A→C、B→D、C→D）下每个节点至多解析一次，杜绝指数展开
/// @param stack  当前解析链上的节点 id，用于**环**检测
inline auto resolve_label_ref(AccessibilityNode *n, const LabelRefIndex &idx,
                              std::unordered_set<const AccessibilityNode *> &done, std::vector<std::uint64_t> &stack)
    -> void {
    if (n == nullptr || n->labelled_by.empty() || done.contains(n)) {
        return;
    }
    done.insert(n);  // 标记本节点已解析（菱形引用下至多展开一次）
    stack.push_back(n->id);  // 入栈：本节点进入当前解析链（环检测据此判闭合）
    const auto it = idx.by_key.find(n->labelled_by);
    if (it == idx.by_key.end()) {
        // 未命中（键不存在 / 在子树外 / 该控件 `show == false` 未入树）：保留自身名字，关系不投影。
        stack.pop_back();
        report_label_ref_once(
            "The stable_key targeted by labelled_by is not in this semantic tree, "
            "keeping the widget's own name: " +
            n->labelled_by);
        n->labelled_by_id = 0;
        return;
    }
    AccessibilityNode *target = it->second;  // 引用键命中的目标节点（可能自身也是引用者）
    if (std::ranges::find(stack, target->id) != stack.end()) {
        stack.pop_back();
        report_label_ref_once(
            "The labelled_by reference chain forms a cycle, "
            "keeping the widget's own name: " +
            n->labelled_by);
        n->labelled_by_id = 0;
        return;  // 环：目标已在本链上（含自引用），断环——保留自身名字，关系不投影
    }
    resolve_label_ref(target, idx, done, stack);  // 目标自身若也是引用者，先把它解析出来
    stack.pop_back();  // 出栈：本节点解析完毕，不再占住当前解析链
    // 关系**只在名字真的跟随目标时**才投影：三桥都按 `labelled_by_id` 让平台自行取目标之名
    // （ARIA 的 `aria-labelledby` 会压制 `aria-label`），目标名为空却投影等于把读屏的名字
    // 换成空串。此时宁保留自身名字、不申报关系。
    if (target->name.empty()) {
        report_label_ref_once(
            "The widget targeted by labelled_by has no readable name of its own, "
            "keeping the widget's own name: " +
            n->labelled_by);
        n->labelled_by_id = 0;
        return;
    }
    n->labelled_by_id = target->id;
    n->name = target->name;
}

/// @brief 引用式标签关联的整树解析（`build_accessibility_tree` 末尾调用，三桥共用其结果）。
/// @param root 已建好的语义树根，原地覆盖各引用节点的 `name` / `labelled_by_id`
inline auto apply_labelled_by_relations(AccessibilityNode &root) -> void {
    LabelRefIndex idx;
    collect_label_refs(root, idx);
    if (idx.pending.empty()) {
        return;  // 常态：无人声明引用 ⇒ 除一趟空遍历外零成本
    }
    std::unordered_set<const AccessibilityNode *> done;
    for (AccessibilityNode *node : idx.pending) {
        std::vector<std::uint64_t> stack;
        resolve_label_ref(node, idx, done, stack);
    }
}

/// @brief 递归构建单个节点：几何由 `layout_box` 累加，子节点累加各自 `Node` 局部原点。
/// @param w 当前控件
/// @param layout_box 当前控件按布局累加得到的候选全局盒（未绘制时采用）
/// @param clip_box 父级可见盒（判定 `offscreen` 用；根为其自身盒）
/// @return 填齐 id/role/name/value/bounds/state 等字段、子节点已递归建好但未做引用覆盖的单节点视图
[[nodiscard]] inline auto build_accessibility_node(const Widget &w, const Rect &layout_box, const Rect &clip_box)
    -> AccessibilityNode {
    AccessibilityNode node;  // 正在填充的当前节点视图
    node.id = w.runtime_id();
    // 稳定键与引用声明随节点入树：名字覆盖在整树建好后由 `apply_labelled_by_relations` 统一完成
    // （引用可指向树序更靠前的节点，建树单趟无从解析）。
    node.stable_key = w.stable_key();
    node.labelled_by = w.labelled_by_key();
    node.role = w.accessibility_role();
    node.actions = w.accessibility_actions();
    node.value = w.accessibility_value();
    node.hint = w.accessibility_hint();
    node.bounds = accessibility_box(w, layout_box);
    node.range = w.accessibility_range();
    node.level = w.accessibility_level();
    // 拖放可达性：控件静态声明是否接受系统拖入、以及非拖拽替代路径（空 = 仅拖拽可达，
    // 桥据此告警）。与角色动作体系分工：只补「替代路径」这一项，不重复表达控件语义。
    node.drag_reachable = w.accepts_system_drag();
    node.drag_alternative_path = w.system_drag_alternative_path();

    // 滚动语义：容器声明了可滚动量即补滚动动作位（三桥共用同一来源）。
    if (const auto scroll = w.accessibility_scroll(); scroll.has_value() && scroll->max > scroll->min) {
        node.actions = node.actions | AccessibilityAction::ScrollDown | AccessibilityAction::ScrollUp;
    }

    // 状态位：控件填自身可知的位，派生位（visible/focusable/offscreen）由共享层统一补。
    node.state = w.accessibility_state();
    node.state.visible = true;  // 已按 show 过滤：进入语义树即可见
    node.state.focusable = node.has_action(AccessibilityAction::Focus);
    const bool zero_sized = node.bounds.size.width <= 0.0F || node.bounds.size.height <= 0.0F;
    node.state.offscreen = zero_sized || !clip_box.intersects(node.bounds);

    // 子节点优先走 `child_nodes()`：其 `Node` 带父写入的局部盒，可累加出真实几何。
    // 模态裁剪按「子节点是否含模态边界」就地判定，记录与 children 平行的标志位，避免把模态
    // 状态新增到 AccessibilityNode 公共字段上（那样四座平台桥会读到一个无人消费的新字段）。
    std::vector<bool> child_has_modal;
    const auto &nodes = w.child_nodes();
    if (!nodes.empty()) {
        for (const Node &child : nodes) {
            // 不可见子节点（`show == false`）与绘制/命中同口径：不入语义树，避免屏幕阅读器
            // 读到视觉上不存在的控件。
            if (!child.widget().show()) {
                continue;
            }
            // 累加仍走**布局**原点（而非绘制盒原点）：绘制偏移 Modifier（transform 等）会改变
            // 控件自身的绘制盒，据此累加会把偏移重复计入后代；后代各自再由 accessibility_box
            // 取其精确绘制盒，二者互不干扰。
            const Rect cb = child.bounds();
            const Rect child_box{
                .origin = Point{.x = layout_box.origin.x + cb.origin.x, .y = layout_box.origin.y + cb.origin.y},
                .size = cb.size,
            };
            child_has_modal.push_back(subtree_has_modal(child.widget()));
            node.children.push_back(build_accessibility_node(child.widget(), child_box, node.bounds));
        }
    } else {
        // 兜底：虚拟化列表 / 导航栈等容器把子节点存在 `Node` 之外的私有表中，不覆写
        // `child_nodes()`（因而无 Node 局部盒），只经 `for_each_child` 暴露子树。此处与其行为对齐
        // 展开，几何缺失 ⇒ 后代继承本节点盒。（不可把 Node 拷出容器补几何：`Node` 析构会清子节点
        // 的 `layout_parent_`，脏标记传播会断链。）
        w.for_each_child([&node, &child_has_modal](const Widget &child) -> void {
            if (!child.show()) {
                return;
            }
            child_has_modal.push_back(subtree_has_modal(child));
            node.children.push_back(build_accessibility_node(child, node.bounds, node.bounds));
        });
    }

    // 模态边界吞掉同一层其余子树：读屏只投影模态节点及其后代，遮罩后的兄弟节点一律不进树。
    if (std::any_of(child_has_modal.begin(), child_has_modal.end(), [](bool v) { return v; })) {
        std::vector<AccessibilityNode> kept;
        kept.reserve(node.children.size());
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            if (child_has_modal[i]) {
                kept.push_back(std::move(node.children[i]));
            }
        }
        node.children = std::move(kept);
    }

    // Name 回退链需在子节点之后求值（「唯一文本子节点」级要读子节点文本）。
    node.name = resolve_accessibility_name(w, node.role);
    apply_semantic_pruning(node, w.accessibility_is_semantic());  // 按 `is_semantic` 声明裁剪/保留本节点分支
    return node;
}

/// @brief 递归构建单个节点（根的裁剪盒即自身盒）。
/// @param w          当前控件
/// @param layout_box 布局累加得到的根候选全局盒，同时用做根裁剪盒
/// @return 同三参版：填齐语义字段的单节点视图
[[nodiscard]] inline auto build_accessibility_node(const Widget &w, const Rect &layout_box) -> AccessibilityNode {
    return build_accessibility_node(w, layout_box, layout_box);
}

}  // namespace detail

/// @brief 递归构建控件树的无障碍视图（含几何）。
///
/// 几何来源见 `detail::accessibility_box`：已绘制取绘制盒、未绘制取布局累加盒。
/// 根节点未绘制时，其盒由 `root.size()`（布局结果）置于原点导出，故调用前应先完成一次布局
/// （`root.layout(constraints, ctx)`）以获得真实尺寸。
/// @note 不依赖 GUI 后端；name / value / hint 由 `Widget::accessibility_*()` 钩子自填。
/// @note 引用式标签关联（`set_labelled_by`）在建树之后整树解析，故本入口的返回值即三桥看到的终值。
/// @param root     控件树根
/// @param root_box 根节点全局盒（调用前先 `root.layout(...)` 获得真实尺寸）
/// @return 已解析引用式标签的整树无障碍视图
[[nodiscard]] inline auto build_accessibility_tree(const Widget &root, const Rect &root_box) -> AccessibilityNode {
    AccessibilityNode tree = detail::build_accessibility_node(root, root_box);
    detail::apply_labelled_by_relations(tree);
    return tree;
}

/// @brief 递归构建控件树的无障碍视图（根节点几何置于原点）。
/// @note Side-effects: reads layout/state
/// @param root 控件树根
/// @return 根盒取 `root.size()` 置于原点构建、引用已解析的整树视图
[[nodiscard]] inline auto build_accessibility_tree(const Widget &root) -> AccessibilityNode {
    return build_accessibility_tree(root, Rect{.origin = Point{}, .size = root.size()});
}

}  // namespace aurora
