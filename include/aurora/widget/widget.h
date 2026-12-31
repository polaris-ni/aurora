#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "aurora/core/a11y_types.h"
#include "aurora/core/accessibility.h"
#include "aurora/core/aurora_assert.h"
#include "aurora/core/diagnostics.h"
#include "aurora/core/enum_traits.h"
#include "aurora/core/platform.h"  // NOLINT
#include "aurora/core/strict_mode.h"
#include "aurora/core/types.h"
#include "aurora/debug/debug_paint.h"
#include "aurora/debug/debug_trace.h"
#include "aurora/environment/build_context.h"
#include "aurora/event/event.h"
#include "aurora/modifier/modifier.h"
#include "aurora/render/display_list.h"
#include "aurora/render/painter.h"
#include "aurora/state/read_only_state.h"
#include "aurora/state/subscription.h"
#include "aurora/widget/descriptor.h"
#include "aurora/widget/node.h"
#include "aurora/widget/props_io.h"
#include "aurora/widget/scroll_viewport.h"

namespace aurora {

/// @brief widget 树默认最大深度（specification/01-core.md §4.4 有界层深度守卫）。超过此深度的递归展开（如
/// Repeater 嵌套 / 极深容器链）经 `Diagnostics` 降级截断，避免栈溢出 / 渲染雪崩。
inline constexpr std::size_t AURORA_DEFAULT_MAX_WIDGET_DEPTH = 64;

class Painter;  // 前向声明（render 模块定义于 render/painter.h）

class Widget;  // 前向声明（HitNode 以 std::weak_ptr<Widget> 作为成员；Widget 在下方定义）

namespace detail {
struct PropsLink;  // 前向声明（widget/props.h 定义；本类与 `PropsHost` 各以 friend 关系给它开放一条通道）

/// @brief 属性链接槽：`Widget` 的基类子对象，只持有「指向本控件属性对象链接位」这一枚指针。
///
/// 为什么是「一枚指针 + 一个基类」，而不是手写 `Widget(Widget &&)`：控件本体有数十枚数据成员，
/// 逐成员搬运既冗长又会在成员增删时静默漏项；而**默认生成的移动面必然先移动基类子对象**，于是把
/// 「移动后把链接位的宿主指向新控件」这件事收进一个只含一枚指针的基类，`Widget` 与全部派生控件的
/// 移动面就能一律保持 `= default`——零逐成员代码、零逐控件手写。
///
/// 次序是这个设计成立的前提：派生控件（`class Button : public LeafWidget, public ButtonProps`）的
/// 隐式移动面按基类声明次序处理，先 `Widget`（连带本槽）、后 `ButtonProps`。所以本槽先把接管来的
/// 链接位的宿主改成新控件，属性子对象随后把自己登记为新控件的槽值——两端各补一半，整控件移动与
/// 移动赋值之后标脏、换源重订阅照常命中**新**宿主，而移动来源彻底脱钩（其写入不再标脏）。
///
/// 双向链接在两端各自析构时互解：本槽只把那条链接位的宿主置空，属性侧只把宿主的槽置空（且仅当槽
/// 确实指向自己）。于是「把已绑定的属性对象切出宿主单独搬移」这条不支持面也不留悬垂——两种销毁
/// 次序都只退化成不标脏。
class PropsHost {
  public:
    /// @brief 默认构造：未接线（本控件还没有属性对象与之相连）。
    PropsHost() = default;
    /// @brief 禁止拷贝构造（拷贝控件本身已被 `Widget` 删除，此处不留第二条路）。
    PropsHost(const PropsHost &) = delete;
    /// @brief 禁止拷贝赋值（同拷贝构造：`Widget` 的拷贝面整体不存在）。
    /// @return 该重载恒为 `= delete`，任何拷贝赋值尝试止于编译期。
    auto operator=(const PropsHost &) -> PropsHost & = delete;
    /// @brief 移动构造：把来源槽指向的链接位接到本控件名下，并摘空来源。
    /// @param other 来源控件的槽。
    PropsHost(PropsHost &&other) noexcept : props_link_(other.props_link_) {
        other.props_link_ = nullptr;
        take_over(other);
    }
    /// @brief 移动赋值：先与本槽原链接位脱钩，再接管来源（语义同移动构造）。
    /// @param other 来源控件的槽。
    /// @return 赋值后的自身引用。
    auto operator=(PropsHost &&other) noexcept -> PropsHost & {
        if (this != &other) {
            drop();
            props_link_ = other.props_link_;
            other.props_link_ = nullptr;
            take_over(other);
        }
        return *this;
    }
    /// @brief 析构：与本槽指向的链接位脱钩，属性对象比宿主活得久时不留悬垂槽。
    ~PropsHost() { drop(); }

  private:
    // 槽的值只由三处写：`PropsLink` 的接线件（`bind` 与属性子对象移动面，见 widget/props.h）、本类的
    // 移动面、以及本类的析构。控件本体与全部派生类取不到它，于是「宿主 ↔ 链接位」的双向关系不存在
    // 第四只手，也就不可能有一侧悄悄改了另一侧不认的接线。
    friend struct PropsLink;

    /// @brief 接管 `other` 让过来的那条链接位：它确实还绑在 `other` 所属的控件上才改绑到本控件，
    ///        否则本槽清零（已脱钩的链接、或已被切出宿主的属性对象认走到别处的链接，都不认）。
    ///
    /// 「不认」这半是必需的：两只控件争同一条链接时，先析构的那一边会把另一边的接线清掉。
    /// @param source 让出链接位的来源槽（与本槽现为同一条链接）。
    /// @note 定义在 `src/aurora/widget/widget.cpp`：这里要把基类子对象 `PropsHost *` 下行成 `Widget *`，
    ///       而本类的定义点在 `Widget` 之前。该下行由构造保证——`PropsHost` 除作 `Widget` 的基类外
    ///       没有第二种用途，故取 `static_cast` 而非 `dynamic_cast`（口径详见定义点上方注释）。
    auto take_over(PropsHost &source) -> void;
    /// @brief 与本槽指向的链接位脱钩（把它那侧的宿主指针置空），随后清零本槽。
    /// @note 定义位置同 `take_over`：置空宿主指针需要 `PropsLink` 完整，而它定义在 widget/props.h。
    auto drop() -> void;

    PropsLink *props_link_ = nullptr;  ///< 指向本控件属性对象的链接位（未接线为空）
};

/// @brief 读手写序列化面的一枚枚举属性：缺键静默，非法类型或非法成员名拒写并上报诊断。
/// @tparam E 已登记 `EnumTraits` 的单值或 flags 枚举类型。
/// @tparam Setter 接收解析出枚举值的可调用体（仅在解析成功时调用）。
/// @param props 源 JSON 对象。
/// @param key 属性键名（写入诊断的 `where`）。
/// @param setter 写回目标字段的可调用体。
template <StringifiableOrFlagsEnum E, typename Setter>
inline void read_enum_prop(const Json &props, std::string_view key, Setter &&setter) {
    const Json *raw = props.at(key);
    if (raw == nullptr) {
        return;
    }
    if (raw->is_string()) {
        auto r = aurora::from_string<E>(raw->as_or<std::string>(""));
        if (r.ok()) {
            std::forward<Setter>(setter)(r.value());
            return;
        }
        Diagnostics::degraded(r.error(), {.where = key});
        return;
    }
    Diagnostics::degraded(make_error_static_hint(ErrorCode::GeneralInvalidEnumValue, detail::enum_hint_view<E>()),
                          {.where = key});
}

}  // namespace detail

/// @brief 上报**焦点变化**到无障碍事件通道（`AccessibilityEventKind::FocusChanged`）。
///
/// 定义在 `src/aurora/widget/widget.cpp`（与无障碍事件通道实现同处一个 TU，头内只留声明）。
/// @param target 焦点发生变化的控件
/// @note Thread: main-thread only
/// @note Side-effects: invokes accessibility event handler
auto notify_accessibility_focus_changed(const Widget *target) -> void;

/// @brief 上报**结构变化**到无障碍事件通道（`AccessibilityEventKind::StructureChanged`）。
/// 定义位置同 `notify_accessibility_focus_changed`。
/// @param host 子节点发生增删/替换的容器（可为 nullptr：宿主未知时的合法取值，§4.6）
/// @note Thread: main-thread only
/// @note Side-effects: invokes accessibility event handler
auto notify_accessibility_structure_changed(const Widget *host) -> void;

/// @brief 上报**动态播报**（Live Region / Announcement）到无障碍事件通道。
///
/// 与 `Widget::announce(text)` 的区别：本入口不绑定控件（`target` 可空），供 toast /
/// 异步结果等无控件归属的临时文本使用；控件级播报用 `Widget::announce`。
/// 定义位置同 `notify_accessibility_focus_changed`。
/// @param text 待朗读文本（UTF-8；空串不上报）
/// @param target 关联控件（可为 nullptr）
/// @note Thread: main-thread only
/// @note Side-effects: invokes accessibility event handler
auto notify_accessibility_announcement(const std::string &text, const Widget *target) -> void;

/// @brief 命中链节点：携带命中控件及其相对根的全局 origin（用于事件坐标本地化）。
/// 命中链递归下降时，子节点的 `Node::bounds_.origin` 即其全局 origin，直接带入；
/// 派发器（EventDispatcher）在冒泡到某控件前，以 `e.local_position = e.position - origin`
/// 写入本地坐标，控件无需再查询自身在树中的绝对位置。
///
/// 生命周期安全：虚拟列表（LazyList）等会在滚动时回收并销毁子控件，若命中链（悬停链
/// `hover_chain_`、指针捕获 `pointer_capture_`）持有裸指针，回收后即为悬垂指针，下一次
/// `update_hover` / 指针事件派发时解引用即触发 use-after-free（访问违规 0xC0000005）。
/// 因此 `HitNode` 同时保存裸指针 `ptr` 与弱引用 `guard`：`guard` 非空（控件由 `shared_ptr`
/// 持有，如 LazyList 复用的子项）时 `get()` 以 `guard.lock()` 判活，控件被回收后返回
/// `nullptr`、派发器据此安全跳过；`guard` 为空（控件为栈对象 / 成员对象，`weak_from_this()`
/// 返回空弱引用）时其生命周期由持有者保证，`get()` 直接返回 `ptr`。
///
/// 若仅用 `weak_ptr`，栈上构造的控件（测试与大量 demo 的常见写法）`weak_from_this()`
/// 恒为空 → `lock()` 恒失败 → 全部指针事件被静默丢弃。故必须保留裸指针作为可达性来源。
///
/// @note 双轨判活：`guarded` 只能在构造时（此刻控件必然存活）以 `guard.lock()` 是否成功
///       确定，事后无法区分「空弱引用」与「已失效弱引用」。
struct HitNode {
    Widget *ptr = nullptr;  ///< 命中链上的控件（root→target 顺序）
    std::weak_ptr<Widget> guard;  ///< 生命周期守卫；仅当控件由 shared_ptr 持有时有效
    bool guarded = false;  ///< guard 是否关联控制块（区分「空弱引用」与「已失效弱引用」）
    Point origin{};  ///< 该控件相对根的全局 origin

    /// @brief 默认构造：得到全空占位节点（`ptr` 为空、`guard` 为空、`guarded` 为 false、`origin` 为零盒）。
    ///        保留它是为让 `std::vector<HitNode>` 一类容器可默认构造与重置；空节点即「未命中」。
    HitNode() = default;

    /// @brief 从控件与全局 origin 构造命中链节点：自动探测该控件是否由 `shared_ptr` 持有。
    /// @param w 命中控件（非空），派发器据此取方法入口。
    /// @param lifetime_guard 该控件的弱引用守卫，由调用方以 `weak_from_this()` 传入（可空）。
    /// @param global_origin 该控件相对根的全局 origin，用于事件坐标本地化。
    HitNode(Widget *w, std::weak_ptr<Widget> lifetime_guard, const Point &global_origin)
        : ptr(w), guard(std::move(lifetime_guard)), origin(global_origin) {
        // 空弱引用与已失效弱引用的 expired() 都为 true，无法事后区分；
        // 故在构造时（此刻控件必然存活）判定：能 lock 成功即说明由 shared_ptr 持有。
        guarded = guard.lock() != nullptr;
    }

    /// @brief 取存活控件指针；已被回收返回 nullptr。
    ///
    /// 仅用于**不解引用**的用途（如与另一指针比较是否同一控件）。返回值不带生命周期
    /// 保证：`guard.lock()` 产生的临时 `shared_ptr` 在本函数返回时即析构，若控件的最后一个
    /// 强引用就在其中，指针当场悬垂——要调用控件方法请改用 `lock()`。
    /// @return 守卫有效时返回 `guard.lock()` 的裸指针（控件已回收则为 nullptr）；未被
    ///         `shared_ptr` 持有（栈 / 成员对象）时直接返回 `ptr`。
    /// @warning 需要解引用或跨调用持住生命周期时，必须改用 `lock()`。
    [[nodiscard]] auto get() const -> Widget * {
        if (guarded) {
            return guard.lock().get();  // shared_ptr 持有：回收后返回 nullptr
        }
        return ptr;  // 栈/成员对象：生命周期由持有者保证
    }

    /// @brief 取存活控件指针，并把强引用写入 `out_keepalive` 以延长其生命周期至调用方作用域结束。
    ///
    /// 派发回调（`on_pointer_event` → 用户 `on_click`）可能销毁控件自身所在的子树
    /// （典型：点击按钮触发 `NavigatorHost::push_replacement`，重建时丢掉该按钮的最后一个
    /// 强引用），而回调返回后 `Widget::on_pointer_event` 仍要写 `pressed_` 等成员。
    /// 因此凡要解引用命中链节点，都必须在整个调用期间持住强引用。
    /// @param out_keepalive 出参：控件由 `shared_ptr` 持有时写入强引用；栈 / 成员对象时置空。
    /// @return 存活控件指针；`guarded` 且控件已被回收时为 nullptr（调用方据此跳过派发）。
    [[nodiscard]] auto lock(std::shared_ptr<Widget> &out_keepalive) const -> Widget * {
        if (guarded) {
            out_keepalive = guard.lock();
            return out_keepalive.get();  // 回收后为 nullptr
        }
        out_keepalive.reset();
        return ptr;  // 栈/成员对象：生命周期由持有者保证
    }
};

/// @brief widget 抽象基类：声明布局/绘制/命中/挂载接口与通用属性。
///
/// 对应 ARCHITECTURE.md §4.4：具体 widget 继承并实现各 `Impl` 虚函数；`modifier`
/// 修饰链在基类的 layout/paint/hit_test 中统一包裹，避免各 widget 重复 props。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
class Widget : public std::enable_shared_from_this<Widget>, public detail::PropsHost {
  public:
    /// @brief 虚析构：控件一律以基类指针（`shared_ptr<Widget>`）销毁，故析构函数必须为虚。
    ///
    /// 析构即取消本控件持有的在途系统拖出会话（见 `begin_system_drag()`）：事件驱动会话跨越
    /// 多个帧，控件可能在会话期间被移除；不取消则 OS 侧仍会回调 `DragOffer::provide`，访问
    /// 已销毁的控件状态。终结回调的派活另按双轨判活处理（`shared_ptr` 持有轨以
    /// `weak_from_this()` 守卫，栈 / 成员对象轨靠本析构兜底）。
    virtual ~Widget();

    /// @brief 默认构造：分配进程级唯一运行时身份（见 `runtime_id()`），脏标记与布局盒取初始值。
    Widget() : runtime_id_(next_runtime_id()) {}

    /// @brief 禁止拷贝构造：拷贝会复制 `runtime_id_`，令两个实例共用同一身份、破坏语义树与平台桥寻址。
    Widget(const Widget &) = delete;
    /// @brief 禁止拷贝赋值（同拷贝构造：共用运行时身份会破坏 diff 键的唯一性前提）。
    /// @return 该重载恒为 `= delete`，任何拷贝赋值尝试止于编译期。
    auto operator=(const Widget &) -> Widget & = delete;
    /// @brief 移动构造保留默认实现（成员众多且含不可移动项）：**移动源与移动目标共享 runtime_id**。
    ///
    /// Widget 通常由 `Node` 以 shared_ptr 就地构造、不做移动，被移动后的源对象随即析构，
    /// 故此共享在实践中不可观测；若将来出现「移动后仍使用源对象」的形态须显式改派 id。
    ///
    /// 属性链接位不在此处手写：基类 `detail::PropsHost` 自带移动面，默认实现会先移动它，于是
    /// 「控件整体移动 / 移动赋值后 setter 仍命中标脏」零逐控件代码（详见该类的次序说明）。
    Widget(Widget &&) = default;
    /// @brief 移动赋值保留默认实现（语义同移动构造：运行时身份随成员一并搬移，不重新分配）。
    /// @return 赋值后的自身引用。
    auto operator=(Widget &&) -> Widget & = default;

    /// @brief 进程级唯一运行时身份（原子自增，自 1 起；0 保留为无效）。
    ///
    /// 用途：语义树节点身份（`AccessibilityNode::id`）与平台桥的 diff 键。
    /// 构造时分配、实例生命周期内恒定；非序列化属性。
    /// @return 构造时分配的运行时身份 id（自 1 起；0 保留为无效）。
    /// @note Side-effects: pure
    [[nodiscard]] auto runtime_id() const noexcept -> std::uint64_t { return runtime_id_; }

    /// @brief 测量：应用 modifier 包裹后调用 layoutImpl。
    /// @param c 父级下发的尺寸约束（固定 / 撑满 / 百分比意图在该轴上被夹成等式）。
    /// @param ctx 构建上下文（主题 / 环境等读取入口）。
    /// @return 本控件的布局尺寸（写入 `size()`；位置由父节点经 `Node::set_bounds` 决定）。
    virtual auto layout(const Constraints &c, const BuildContext &ctx) -> Size;
    /// @brief 绘制：应用 modifier（背景等）后调用 on_paint。
    /// @param p 目标画笔（软件光栅 `Painter`，可为离屏缓冲或 Display List 录制器）。
    /// @param bounds 本控件本次绘制实际收到的盒，入口即记入 `paint_bounds()` / `focus_bounds()`。
    ///        ⚠️ 一般是窗口逻辑 dp 绝对盒，但**离屏缓冲内的子树收到的是缓冲坐标**（如 `Scroll`
    ///        内容，原点含 `-buffer_origin_y_`）——该坐标系不是恒定的窗口坐标，
    ///        需要窗口绝对盒时用 `window_bounds()`（见 `paint_bounds()` 的 `@warning`）。
    /// @param ctx 构建上下文（基类焦点环从中取主题，环色见命名令牌 `focus.ring`）。
    auto paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void;
    /// @brief 使离屏缓存（`Modifier::cache_layer`）失效，下次绘制重新渲染子树。
    auto invalidate_paint_cache() const -> void;
    /// @brief 命中测试：Clickable 拦截后委托 on_hit_test。
    /// @param local 相对本控件原点的局部坐标（先经修饰链平移 / 逆仿射映射）。
    /// @param bounds 本控件的绝对盒（其原点用于向子节点本地化坐标）。
    /// @param ctx 构建上下文。
    /// @return 命中的控件指针；`show == false` 或未命中时为 nullptr。
    auto hit_test(const Point &local, const Rect &bounds, const BuildContext &ctx) -> Widget *;

    /// @brief 命中链：返回根→最深命中的完整 widget 路径（`this` 起算，含自身与所有命中的祖先/后代）。
    /// 用于事件自底向上冒泡派发（specification/05-event-navigation.md §3）：派发器从链尾（最深）向链头（根）逐个调用，
    /// 某节点写 `e.is_handled = true` 即停止。命中即止的 `hit_test` 保留供兼容/纯命中查询。
    /// @param local 相对本控件原点的局部坐标（与 `hit_test` 同一套变换）。
    /// @param bounds 本控件的绝对盒，其原点随命中链带入每个 `HitNode::origin`。
    /// @param ctx 构建上下文。
    /// @return 根→最深命中的 `HitNode` 链；自身与后代均未命中时为空链。
    auto hit_test_chain(const Point &local, const Rect &bounds, const BuildContext &ctx) -> std::vector<HitNode>;

    /// @brief 子类可覆写：声明「画在自身布局盒之外、仍归本控件接管」的追加命中盒（本地坐标）。
    ///
    /// 覆盖绘制的控件（下拉面板 / 菜单浮层 / 标题栏 Snap 弹窗）把面板画在自身布局盒之外，
    /// 而祖先下降前的包含闸按**布局盒**判定（`child.bounds().contains(local)`）⇒ 覆盖区永远
    /// 进不了命中链。真实派发只经 `on_hit_test_chain`，故这类控件把判据写进 `on_hit_test`
    /// 是无效的——必须由祖先侧的闸把覆盖区并入判定，追加盒就是控件交给闸的那份声明。
    ///
    /// **形态约束（列表行内禁用）**：追加盒只放宽「能否下降」，**不改变兄弟间的 z 序**——
    /// `on_paint` 按子节点前向绘制、`on_hit_test_chain` 逆序下降，两者不对称。故覆盖绘制不占
    /// 布局的面板会被**更晚绘制**的兄弟行盖住：追加盒让面板可点，但视觉上是残段，且重叠处
    /// 点击归视觉更上层的兄弟（与视觉一致，非缺陷）。**列表行内不得使用覆盖绘制不占布局的
    /// 控件**；需要行内浮层时把内容挂到真正的浮层宿主（`OverlayHost` / `Popup`），它们按
    /// 自身次序自顶向下询问。详见 `05-event-navigation.md` §3.2.2。
    ///
    /// @param ctx 构建上下文：本次命中判定的环境读数（与 `on_hit_test` 同一 pass）。
    /// @param ancestor_offset 本控件原点在视口坐标系中的 y（祖先下降时逐层累加传入；缺省零）。
    ///        覆写方**只在需要按「离视口多远」决定几何时**用它（如面板翻转）——纯本地几何的
    ///        覆写方直接忽略该形参即可，不必在自己的签名里改名或加名（`const Point &` 匿名即可）。
    /// @return 追加命中盒（**本地坐标**：原点即自身左上角，与 `on_hit_test` 的 `local` 同坐标系）；
    ///         `std::nullopt` = 不追加，此时可命中区 == 自身布局盒，与未覆写时逐位等价。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto extra_hit_box(const BuildContext &ctx,
                                             const Point &ancestor_offset = Point{.x = 0.0F, .y = 0.0F}) const
        -> std::optional<Rect>;

    /// @brief 判定本地坐标点是否落在追加命中盒内，或是否被**子树**中任一后代申报覆盖。
    ///
    /// 祖先的下降闸调这一个入口（单源化，杜绝「闸认、自身不认」或反之的分叉）。
    /// 自身入链判定用 `covers_own_extra_hit_box`（只看自己那份申报）——见该入口的说明。
    ///
    /// **聚合语义（递归）**：本入口问的是「以本控件为根的子树是否覆盖此点」，不止节点自身。
    /// 判定分两段——① 节点自身由 `extra_hit_box(ctx)` 申报的追加盒；② 逐个直接子节点，
    /// 按其 `bounds().origin` 把点折算到子节点本地坐标，递归问该子节点的同一入口。
    /// 递归是必须的：孙辈覆写了 `extra_hit_box()` 而中间层（`Row` / `Column` 等）自己不申报时，
    /// 若只问直接子节点，门就在中间层判假，覆盖区仍进不了链（三层嵌套 `LazyList → Row → Dropdown`
    /// 即此形态）。逐层折算偏移与 `on_hit_test_chain` 的下降式逐字同构，故聚合结果等价于
    /// 「从该子节点出发走一次命中链」——**这是与自身入链判定同源的前提**。
    ///
    /// **裁剪必须由容器自己声明**：带视口裁剪的容器（`Scroll` / `LazyList` / `GridView`）
    /// 覆写本入口并加视口钳位，否则被裁出视口的子孙会把追加盒申报出去——肉眼不可见的区域
    /// 变得可点，比不做修复更糟。`Popup` 覆写恒返回 `false`：它按 `anchor_` 在自己的
    /// `on_hit_test_chain` 里重映射下降，是「正面范式」，不需要祖先开闸。
    ///
    /// **全局偏移（翻转判据需要）**：部分覆盖绘制控件要按「自己离视口多远」决定面板往哪翻
    /// （`Dropdown` 贴视口下沿时向上翻）。这需要**全局**位置，而本入口的坐标是本地的——
    /// 故由祖先在下降时把自己已累加的偏移传下来：`ancestor_offset` 是「本控件原点在视口坐标系
    /// 中的 y」。缺省 `{0, 0}` 表示调用方不知道全局位置（顶层直接查询、或未接入累加的闸），
    /// 此时控件只能按纯本地几何判定，不得凭空假设自己在视口中的位置。
    ///
    /// @param local 待测点（本控件本地坐标，已减去自身 origin）。
    /// @param ctx 构建上下文。
    /// @param ancestor_offset 本控件原点在视口坐标系中的 y（祖先累加；缺省零）。
    /// @return 点落在自身或子树的追加命中盒内为 true；无追加盒为 false（可命中区仍等于自身布局盒）。
    /// @note Side-effects: pure
    [[nodiscard]] auto covers_extra_hit_box(const Point &local, const BuildContext &ctx,
                                            const Point &ancestor_offset = Point{.x = 0.0F, .y = 0.0F}) const -> bool;

    /// @brief 判定本地坐标点是否落在**坐标系被重映射的子树内容**上（供容器下降闸放行用）。
    ///
    /// 与 `covers_extra_hit_box` 同为 **public 非虚转发入口**，真正的判定在 protected virtual
    /// `covers_remapped_descendant`（缺省恒 false）。做成转发入口是访问权限所迫：`Container`
    /// 的下降闸要对 `child.widget()`（可能是任意派生类实例）问这个问题，protected 成员在派生类
    /// 里不可达——与 `covers_extra_hit_box` / `covers_own_extra_hit_box` 的分层同构。
    ///
    /// 存在的理由：`Popup` 按 `anchor_`（**全局**坐标）绘制与命中其内容，而它在常规流中占
    /// **零尺寸**盒。零尺寸盒与 clip 的 `Rect::intersects`（严格比较）恒假、闭区间 `contains`
    /// 也恒假 ⇒ 基类的绘制闸与命中闸对整棵子树判假，浮层**画不出也点不到，且不抛错不告警**。
    /// 本入口让这类宿主自己申报「我的内容摆在别处、这个点落在我内容上」。
    ///
    /// @param local 待测点（本控件本地坐标，已减去自身 origin）。
    /// @param ctx 构建上下文。
    /// @param self_origin 本控件的**全局原点**（x 与 y；`Container` 的闸传 `bounds.origin + cb.origin`）。
    /// @return 该点落在被重映射的子树内容上为 true；否则 false。
    /// @note Side-effects: pure
    [[nodiscard]] auto covers_remapped_descendant(const Point &local, const BuildContext &ctx,
                                                  const Point &self_origin) const -> bool;

    /// @brief 判定本控件是否在**自身布局盒之外**绘制内容（供 `Container::on_paint` 的遮挡剔除闸放行用）。
    ///
    /// 与 `covers_remapped_descendant` 同为 **public 非虚转发入口**，真正的判定在 protected
    /// virtual `paints_outside_layout_box`（缺省恒 false）。两者**必须同改**：本入口管绘制侧、
    /// `covers_remapped_descendant` 管命中侧，只改其一会造成「画得出点不到」或反向分叉。
    ///
    /// @return 在自身布局盒之外绘制内容为 true。
    /// @note Side-effects: pure
    [[nodiscard]] auto paints_outside_layout_box() const -> bool;

    /// @brief 判定本地坐标点是否落在**本节点自身**申报的追加命中盒内（不递归子树）。
    ///
    /// 与 `covers_extra_hit_box` 的区别仅在**是否含子树**：本入口只看 `extra_hit_box(ctx)` 一份
    /// 声明，恒为 O(1)。`Widget::hit_test_chain` 判定「自身是否入链」时用本入口——
    /// 自身入链是**本控件自己接管**这个点，子树申报的命中属于子控件，不该把中间容器一并拽进链。
    ///
    /// `ancestor_offset` 语义与 `covers_extra_hit_box` 相同（本控件原点的全局 y）；默认零。
    ///
    /// @param local 待测点（本控件本地坐标）。
    /// @param ctx 构建上下文。
    /// @param ancestor_offset 本控件原点在视口坐标系中的 y（缺省零）。
    /// @return 点落在自身追加命中盒内为 true；无追加盒为 false。
    /// @note Side-effects: pure
    [[nodiscard]] auto covers_own_extra_hit_box(const Point &local, const BuildContext &ctx,
                                                const Point &ancestor_offset = Point{.x = 0.0F, .y = 0.0F}) const
        -> bool;

    /// @brief 判定以本控件为根的**子树**是否可能申报追加命中盒（保守下界，缺省 `true`）。
    ///
    /// 用途：`covers_extra_hit_box` 的聚合在「整棵子树都不申报」时可整段跳过。一张普通卡片表
    /// （`Column → Row → Chip`）每次命中要对每个不含该点的兄弟行各做一次全子树扫描，而这类
    /// 子树里没有任何覆盖绘制控件——扫描注定全假，却按节点逐个付虚调用与 `optional<Rect>` 构造。
    /// 本入口是那份扫描的 O(1) 前置闸：为假时 `covers_extra_hit_box` 直接返回 `false`。
    ///
    /// **判定是保守下界**：返回 `true` 只表示「可能」，不保证真有盒；返回 `false` 则是
    /// 「本子树永远不会有追加盒」的**断言**，判错会让覆盖区静默不可点。故：
    /// - 缺省 `true`：任何不覆写的类保持既有行为，`covers_extra_hit_box` 结果逐位不变；
    /// - `LeafWidget` 覆写为 `false`（叶控件无子树，库内叶控件均不申报）；
    /// - `Container` / `SingleChild` 覆写为「任一直接子节点可能申报」的聚合（每次查询现算，
    ///   不缓存：子表可由派生类直接增删，缓存失效点无法收全）；
    /// - **自行覆写 `extra_hit_box` 的控件必须把本入口覆写为 `true`**（`LeafWidget` 派生亦然），
    ///   否则其声明会被祖先闸整段跳过。
    ///
    /// @return 本控件或其子树可能申报追加盒为 `true`；可证明必然不申报为 `false`。
    /// @note Side-effects: pure
    [[nodiscard]] auto may_declare_extra_hit_box() const -> bool;

    /// @brief 挂载：注册响应式依赖并递归挂载子树（由 build 后一次性调用）。
    ///
    /// 幂等判据是**宿主身份**（`ctx.host_id`），不是「是否已挂载」这一个布尔：
    /// - 已挂载且同宿主 ⇒ 跳过。转场切换复用同一 widget 实例、同一 ctx 重复 `mount` 都走这条，
    ///   既有「只订阅一次」的保护原样保留。
    /// - 已挂载但换宿主 ⇒ 先 `unmount()`（释放旧宿主派生的订阅）再挂载，否则新 ctx 永远拿不到，
    ///   而旧订阅会一直活着。
    ///
    /// 判同一性刻意不用 `env` 指针或 `scale_factor` / 主题等值：中途换 `Provider` 只是换了环境链上的
    /// 一层覆盖（`NavigatorHost` 每次换页都新建包裹 `Provider`），不是换宿主；值相等更不等于同一宿主。
    ///
    /// @param ctx 构建上下文，透传给 `on_mount` 供子类读取主题 / 环境；其 `host_id` 同时被记为本控件的挂载宿主。
    auto mount(const BuildContext &ctx) -> void;

    /// @brief 卸载：释放本控件的响应式订阅与手势 tick 位，并递归通知子树（与 `mount` 对称）。
    ///
    /// 由**持有者显式**发起，或由 `mount` 的换宿主重挂路径内部发起；容器**不会**在移除子项时代调
    /// ——摘除时刻容器无从判断这只子件是否「活在容器之外仍被持有」，按引用计数自动退订会误伤仍存活的子树。
    ///
    /// 未挂载即调用是幂等空操作：既不崩溃，也不留下「已清订阅却仍标着已挂载」的半个状态。
    /// 重复调用同样幂等（第二次直接返回）。
    auto unmount() -> void;

    /// @brief 收集本 widget 的响应式信号（供基类注册依赖）；子类覆写 push 自身信号。
    /// 默认实现为空：无信号叶控件无需再写空 override（子节点在自身 mount 时自行订阅）。
    /// @param out 采集出口：本控件自身句柄经 `out.push(member_)` 依次登记（只登记来源身份，不附带属性标签）。
    virtual auto collect_signals(StateSink &out) -> void;

    // ---- 通用属性 ----

    /// @brief 修饰链当前值（背景 / 边框 / 裁剪 / 变换 / 手势等节点序列）。
    ///
    /// 链上节点在 `layout` / `paint` / `hit_test` 入口按序包裹生效，控件自身无需重复处理；
    /// 已安装来源被 `mount` 订阅，链变化即标脏布局与绘制。展示属性换源走
    /// `set_modifier(...)` / `set_modifier_source(...)`。
    /// @return 当前修饰链的只读引用。
    [[nodiscard]] auto modifier() const -> const Modifier & { return modifier_source_.get(); }

    /// @brief 修饰链来源句柄（只读）。
    /// @return 已安装的修饰链来源。
    [[nodiscard]] auto modifier_source() const -> ReadOnlyState<Modifier> { return modifier_source_; }

    /// @brief 换入常量修饰链（自有常量来源）：未挂载时只保存，挂载后调用会退订旧源并订阅新链。
    /// @param chain 新的修饰链（移动进自有来源）。
    /// @return 自身引用，便于链式配置。
    auto set_modifier(Modifier chain) -> Widget & {
        return set_modifier_source(ReadOnlyState<Modifier>{std::move(chain)});
    }

    /// @brief 替换修饰链来源（展示属性换源）。
    /// @param source 新的修饰链来源；挂载后调用会重建订阅、标脏布局与绘制。
    /// @return 自身引用，便于链式配置。
    auto set_modifier_source(ReadOnlyState<Modifier> source) -> Widget & {
        modifier_source_ = std::move(source);
        mark_needs_layout();
        mark_needs_paint();
        resubscribe_signals();
        return *this;
    }

    /// @brief 当前可见性（非结构性隐藏：隐藏时布局零盒、不绘制、不参与命中与焦点）。
    /// @return true = 可见。
    [[nodiscard]] auto show() const -> bool { return show_source_.get(); }

    /// @brief 可见性来源句柄（只读）。
    /// @return 已安装的可见性来源。
    [[nodiscard]] auto show_source() const -> ReadOnlyState<bool> { return show_source_; }

    /// @brief 换入常量可见性（自有常量来源）。
    /// @param visible true = 可见。
    /// @return 自身引用，便于链式配置。
    auto set_show(bool visible) -> Widget & { return set_show_source(ReadOnlyState<bool>{visible}); }

    /// @brief 替换可见性来源（展示属性换源）。
    /// @param source 新的可见性来源；挂载后调用会重建订阅、标脏布局与绘制。
    /// @return 自身引用，便于链式配置。
    auto set_show_source(ReadOnlyState<bool> source) -> Widget & {
        show_source_ = std::move(source);
        mark_needs_layout();
        mark_needs_paint();
        resubscribe_signals();
        return *this;
    }

    /// @brief 显式宽度意图（specification/01-core.md §2.2 / 需求 SPEC.QUALITY.LAYOUT.ALGEBRA.001）：默认
    /// `auto`（按内容）。 用 `au::px(120)` / `au::fill()` / `au::percent(0.5f)` 等强类型设置；
    /// **裸整数编译失败**（无 `Length(int)` 隐式转换）。
    /// @param len 宽度意图：`Fixed` / `Fraction` / `Expand` 在布局时把该轴夹成等式。
    /// @return 自身引用，供链式继续设置其它属性。
    virtual auto width(Length len) -> Widget & {
        if (width_.kind == len.kind && width_.value == len.value) {
            return *this;  // 尺寸意图未变：无需标脏（避免无谓重排）
        }
        width_ = len;
        mark_size_intent_changed();  // 尺寸意图变更：自身 + 父侧均需重排
        return *this;
    }
    /// @brief 显式高度意图（语义同 `width`）。
    /// @param len 高度意图（强类型 `Length`，裸整数不可编译）。
    /// @return 自身引用，供链式继续设置其它属性。
    virtual auto height(Length len) -> Widget & {
        if (height_.kind == len.kind && height_.value == len.value) {
            return *this;  // 尺寸意图未变：无需标脏（避免无谓重排）
        }
        height_ = len;
        mark_size_intent_changed();  // 尺寸意图变更：自身 + 父侧均需重排
        return *this;
    }
    /// @brief 读取当前宽度意图（设定值，非测量结果）。
    /// @return 宽度 `Length` 的引用（生命周期同本控件）。
    [[nodiscard]] auto width_spec() const -> const Length & { return width_; }
    /// @brief 读取当前高度意图（语义同 `width_spec()`）。
    /// @return 高度 `Length` 的引用（生命周期同本控件）。
    [[nodiscard]] auto height_spec() const -> const Length & { return height_; }

    /// @brief 溢出策略（参考 CSS overflow）：控制子内容超出本控件边界时的行为。
    /// Visible=溢出可见（默认）；Hidden/Clip=裁剪到本控件盒子内（Clip 保留 hit-test，预留语义）；
    /// Scroll=裁剪 + **滚轮滚动**（落地）：内容按滚轮增量垂直平移，经共享 `ScrollViewport`
    /// 内核夹取；滚轮沿命中链路由到最近可滚动祖先（`wants_scroll`），可点击子控件不拦截。
    /// 轻量实现不建离屏缓冲，重内容/长列表请用 Scroll / LazyList。
    /// @param strategy 溢出策略；`Scroll` 同时使控件成为滚轮派发目标（见 `wants_scroll()`）。
    /// @return 自身引用，供链式继续设置其它属性。
    virtual auto overflow_strategy(OverflowStrategy strategy) -> Widget & {
        overflow_ = strategy;
        mark_needs_layout();  // 裁剪盒与内容高变化影响测量：标脏布局
        mark_needs_paint();  // 裁剪 / 平移需重录绘制结果：标脏绘制
        return *this;
    }
    /// @brief 读取当前溢出策略。
    /// @return 最近一次 `overflow_strategy(...)` 设定的策略（默认 `Visible`）。
    [[nodiscard]] auto overflow_strategy() const -> OverflowStrategy { return overflow_; }

    /// @brief 当前滚动偏移（仅 OverflowStrategy::Scroll 有意义；0 = 顶部）。
    /// @return 内容纵向滚动偏移（dp）；取自共享视口 `ScrollViewport::offset_y`，未滚动时为 0。
    [[nodiscard]] auto scroll_offset_y() const -> float { return scroll_viewport_.offset_y; }
    /// @brief 程序化滚动（供测试/无障碍/外部控制器驱动），语义同滚轮：delta_y 正方向为向上滚动。
    ///
    /// 设为虚：真实滚动控件（`Scroll`）需以同名同签名覆写，否则派生版本会**隐藏**本非虚函数
    /// （同名仅返回类型不同不构成重载），静态分析据此报警且经基类引用调用时语义不一致。
    /// @param delta_y 滚动增量，以「滚轮单位」计（经 `ScrollViewport::step` 换算为 dp）。
    /// @return 滚动偏移是否实际变化（到达端点后再滚返回 false）。
    virtual auto scroll_by(float delta_y) -> bool {
        ScrollEvent e;  // 合成的滚轮事件：只填 delta_y，交由 on_scroll 走共享视口内核
        e.delta_y = delta_y;
        const bool changed = [&] {
            const float before = scroll_viewport_.offset_y;
            on_scroll(e);  // 经虚函数派发：派生滚动控件在此改写自身视口
            return scroll_viewport_.offset_y != before;
        }();
        return changed;
    }

    // ---- 脏标记（specification/04-widget.md §2.4）----
    /// @brief 标记本控件需要重新布局，并沿布局父链向上失效传播（业务 / 状态直接触发的根因）。
    auto mark_needs_layout() -> void { mark_needs_layout_impl(false); }

    /// @brief 设置布局父节点，供缓存失效与脏标记向上传播。
    /// @param p 新布局父节点（裸指针、非拥有；nullptr = 脱离父链，本控件的脏标记将不再向上溯达）。
    ///
    /// @note 通常**无需手工调用**：`Widget::layout()` 会以「当前正在布局的控件」自动登记
    ///       （布局调用天然嵌套，见 widget.cpp 的 `t_layout_parent`），使父链由构造保证完整。
    ///       本接口保留给「不经父容器 `layout()` 入口就地重排子树」的特殊场景与历史调用点。
    auto set_layout_parent(Widget *p) -> void { layout_parent_ = p; }

    /// @brief 布局父节点（未接入树时为 nullptr）。
    /// @return 布局父指针（非拥有）；由容器 `layout()` 入口自动登记，`request_frame` / 脏传播沿此链上溯。
    [[nodiscard]] auto layout_parent() const -> Widget * { return layout_parent_; }

    /// @brief 本控件是否可被 Display List 缓存（恒等变换且绘制无副作用、内容不每帧变动）。
    /// @return 是否允许把本控件子树的绘制命令并入祖先 Display List 缓存并回放。
    ///        默认 true；绘制时产生副作用（如 Hero 几何注册）或内容每帧变化（转场淡变）的
    ///        控件须覆盖为 false，否则缓存回放会跳过必要的每帧绘制（见 NavigatorHost/Hero/TransitionLayer）。
    ///        `OverflowStrategy::Scroll` 例外——滚动偏移是每帧可变的绘制输入（同 Scroll
    ///        组件禁自身 DL 缓存的同理），声明滚动的控件不缓存自身 DL。
    [[nodiscard]] virtual auto can_cache_display_list() const -> bool { return overflow_ != OverflowStrategy::Scroll; }

    /// @brief 本控件布局结果是否可被缓存（约束不变 ⇒ on_layout 结果不变、且无非布局副作用）。
    /// @return 是否允许在输入约束未变时复用上次布局得到的尺寸。
    ///        默认 true；与 `can_cache_display_list()` 对称：绘制每帧变动 → 禁 DL 缓存，
    ///        布局非纯函数 → 禁布局缓存。若 `on_layout` 含时间 / 状态依赖的副作用（首屏骨架→真实内容切换、入场动画、
    ///        随外部状态重建子节点等“延期布局”），须覆盖为 false。否则布局缓存
    ///        在约束不变时直接复用缓存尺寸、完全跳过 `on_layout`，使延期逻辑永不触发——
    ///        表现为白屏 / 内容冻结（即 Path B 类 bug）。`mark_needs_layout()` 只能沿“显式标脏”
    ///        路径失效缓存；凡是靠时钟或帧驱动在 `on_paint`/`tick` 中触发重建的控件，必须以此开关
    ///        退出布局缓存，方能保证 `on_layout` 在每个布局 pass 被真正执行。
    ///
    ///        @see Widget::layout（缓存短路条件含 `can_cache_layout()`）
    ///        @see mark_needs_layout（向上失效传播，不覆盖“约束不变但状态已变”的情形）
    [[nodiscard]] virtual auto can_cache_layout() const -> bool { return true; }

    /// @brief 重排边界：自身尺寸由约束决定、不依赖子节点（固定/撑满/百分比宽高）。
    /// 该属性用于布局缓存的语义标识；当前缓存失效策略统一向上传播至根以保证正确性。
    /// @return 是否构成重排边界：显式声明过（`set_relayout_boundary`）或任一轴设了非 WrapContent 尺寸意图即为 true。
    [[nodiscard]] auto is_relayout_boundary() const -> bool {
        return is_relayout_boundary_ || width_.kind != LengthKind::WrapContent ||
               height_.kind != LengthKind::WrapContent;
    }
    /// @brief 读取上次成功布局的输入约束（布局缓存键）；present_root 对脏 boundary 子树
    ///        局部重排时据此从正确的约束入口重排。
    /// @return 上次布局记录的输入约束（引用，生命周期同本控件）；从未成功布局时为默认构造值。
    [[nodiscard]] auto cached_constraints() const -> const Constraints & { return cached_constraints_; }
    /// @brief 标记本控件需要重绘：置绘制脏位、沿布局父链向上失效 Display List 缓存，并请求一次重绘帧。
    ///        实现体委托 `mark_needs_paint_impl(false)`（propagated=false = 业务/状态直接触发）。
    auto mark_needs_paint() -> void { mark_needs_paint_impl(false); }

    /// @brief 使本控件 Display List 失效并沿布局父链向上传播：子树绘制命令被并入祖先 DL，
    ///        故任一后代内容变化时祖先须重录。已在失效链上则短路避免重复递归。
    auto invalidate_display_list_up() -> void {
        if (dl_valid_) {
            dl_valid_ = false;
            if (layout_parent_ != nullptr) {
                layout_parent_->invalidate_display_list_up();
            }
            return;
        }
        // 已失效：可缓存控件此前已向上传播过祖先失效，可短路跳过。
        // 但「内容每帧变化、永不缓存」的控件（can_cache_display_list()==false）dl_valid_ 恒为
        // false，其绘制被并入祖先 DL——若不持续向上失效祖先，祖先缓存会冻结该后代的首帧
        // （如自驱动出场/轮播动画控件永远停在 ent≈0，表现为空白/淡灰）。故对此类控件必须继续上溯。
        if (!can_cache_display_list() && (layout_parent_ != nullptr)) {
            layout_parent_->invalidate_display_list_up();
        }
    }
    /// @brief 子树级缓存失效：清本控件**及其全部后代**的布局缓存与 Display List 缓存。
    ///
    /// 脏标记只有向上通道（`mark_needs_layout` / `invalidate_display_list_up` 沿布局父链上溯祖先），
    /// 因此「本控件的输入变了、但没有任何后代自身变脏」时，后代缓存会沿用旧输入的结果。环境注入换值
    /// 正属此类：文本在布局期按 `ctx.environment<Locale>()` 解析，子树缓存不清则整子树停在旧 locale。
    /// 故由环境注入点（`Provider` 换值、`Window::set_locale`）显式发起一次向下清零。
    ///
    /// 代价是 O(子树) 且只在换值那一帧发生——一次切换 = 整子树重排重录，与首帧同量级；
    /// 稳态帧不经过本函数，布局 / DL 缓存收益不受影响。
    /// @note 遍历经 `for_each_child`（const 签名）后安全去 const：该遍历的既有非 const 用法见
    ///       `form.h` 的 FormField 验证（同一约定，虚拟化容器只枚举已实体化子节点，未建者本无缓存可清）。
    auto invalidate_subtree_caches() -> void {
        layout_cache_valid_ = false;
        dl_valid_ = false;
        for_each_child([](const Widget &child) -> void {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): 见上文说明，遍历接口只给 const 视图
            const_cast<Widget &>(child).invalidate_subtree_caches();
        });
    }
    /// @brief 挂在**本控件自身**上的重绘请求回调；bool=true 表示含布局脏（需重排）。
    ///
    /// 供直接持有某控件、需单独观察其标脏的场景（单元测试、自定义驱动）使用，
    /// 不参与树级脏传播；渲染器不再逐控件接线此回调（见 `on_subtree_dirty`）。
    /// @return 回调对象本身（未接线即为空，可直接判空跳过）；调用它返回 void，脏信息由 bool 实参传出。
    std::function<void(bool)> on_dirty;  // NOLINT(*-non-private-member-variables-in-classes)

    /// @brief 子树脏汇聚点：由渲染器（`Window`/`Scene`）安装在**根控件**上，全树仅一处。
    /// 任一后代 `request_frame` 时沿布局父链上溯到根，在此回调一次，
    /// `origin` = 最初标脏的控件（渲染器据其 `paint_bounds()` / `is_relayout_boundary()` 决策）。
    ///
    /// 取代旧的「渲染器每帧递归接线整棵树的 `on_dirty`」：接线本质是树结构的一次**快照**，
    /// 而自驱动控件常在 `on_layout` 中动态新建子控件（骨架→真实内容、轮播 banner、卡片），
    /// 这些新控件不在快照内 → 其 `mark_needs_paint` 无人接收 → 自驱动动画冻结在首帧、
    /// 骨架永不切换（表现为白屏/淡灰）；每帧重接又会让链式包装（`prev` 嵌套）无界增长。
    /// 上溯式传播不存在快照，动态新建的子树天然被覆盖。
    /// @param origin 回调入参：最初标脏的后代控件（渲染器据其 `paint_bounds()` / `is_relayout_boundary()` 决策）。
    /// @param layout 回调入参：本次脏是否含布局脏（需重排）。
    /// @return 回调对象本身：仅被渲染器接线的根控件非空，其余控件为空；调用它返回 void。
    std::function<void(Widget &origin, bool layout)>
        on_subtree_dirty;  // NOLINT(*-non-private-member-variables-in-classes)

    /// @brief 后代标脏通知：`request_frame` 沿布局父链上溯时在**每个祖先**上调用。
    /// 默认空实现。持有离屏内容缓冲的容器（`Scroll`）覆写以置「内容脏」，
    /// 使缓冲仅在后代内容真变化时重录、纯滚动帧只平移合成。
    /// @param origin 最初标脏的后代控件（引用，非拥有）。
    /// @param layout 本次脏是否含布局脏（需重排）。
    virtual auto on_descendant_dirty(Widget &origin, bool layout) -> void {
        (void)origin;
        (void)layout;
    }

    /// @brief 激活（如点击）：事件派发在命中目标上调用；默认无操作。
    virtual auto activate() -> void {}

    /// @brief 悬停态变化通知（由 `EventDispatcher` 在无捕获 Move 的命中链 diff 时调用）。
    /// 默认仅记录 `hover_`（不标脏：否则悬停穿过任意控件都会触发父容器整块重绘）；
    /// 需要 hover 视觉反馈的控件（Checkbox 等）覆写并追加 `mark_needs_paint()`。
    /// @param entered true = 指针进入本控件（命中链 diff 判定）；false = 离开。
    virtual auto on_hover_change(bool entered) -> void { hover_ = entered; }

    /// @brief 指针当前是否悬停在本控件上（命中链内即算，含被子控件覆盖的父容器）。
    /// @return 悬停状态位 `hover_`；由 `EventDispatcher` 在无捕获 Move 时经 `on_hover_change` 维护。
    [[nodiscard]] auto hovered() const -> bool { return hover_; }

    /// @brief 本控件是否作为点击目标消费指针事件（用于点击/长按互斥与冒泡停止）。
    /// 默认：修饰链含 Clickable 修饰即为点击目标；Button 等自带 on_click 的叶控件覆写返回 true。
    /// @return 是否为点击目标：基类按 `modifier().has_clickable()` 判定。
    [[nodiscard]] virtual auto wants_click() const -> bool { return modifier().has_clickable(); }

    /// @brief 指针事件入口（specification/05-event-navigation.md §3）：在命中目标上调用。
    /// 仅在「先按下、再抬起」且未达长按阈值、未拖拽构成一次完整点击时触发 activate / Clickable 回调；
    /// 悬停移动（Move）不触发点击，但有 `draggable`/`longPress` 修饰时驱动拖拽/长按计时。
    /// `e.is_handled` 仅在本控件自身消费事件（含 Clickable/Draggable/LongPress/ContextMenu 任一手势）时置位，
    /// 否则保持 false 交由派发器沿命中链向上冒泡给父级。
    /// @param e 鼠标事件（就地派发：实现读写其 `action` / `button` / `position` / `pointer_id` / `is_handled` 字段）。
    virtual auto on_pointer_event(MouseEvent &e) -> void {
        const Modifier &mod = modifier();
        const bool consumes = wants_click() || mod.has_gesture() || mod.has_context_menu();
        switch (e.action) {
            case MouseAction::Press:
                // 右键按下：打开上下文菜单
                if (e.button == MouseButton::Right && mod.has_context_menu()) {
                    mod.open_context_menu(e.position);
                    e.is_handled = true;
                    return;
                }
                pressed_ = true;
                press_pos_ = e.position;
                last_drag_pos_ = e.position;
                click_pending_ = wants_click();
                drag_moved_ = false;
                if (mod.has_gesture()) {
                    needs_gesture_tick_ = true;  // 开启手势计时，使 tick 递归驱动长按/拖拽阈值
                    mod.invoke_drag_start(e.pointer_id);
                    mod.press_long_press(std::chrono::steady_clock::now(), e.pointer_id);
                }
                e.is_handled = consumes;
                break;
            case MouseAction::Release:
                if (pressed_) {
                    const bool fire_click = wants_click() && click_pending_ && !mod.long_press_fired() && !drag_moved_;
                    if (fire_click) {
                        activate();
                        mod.invoke_click();
                    }
                    if (mod.has_gesture()) {
                        mod.invoke_drag_end(e.pointer_id);
                        mod.cancel_long_press(e.pointer_id);
                    }
                    click_pending_ = false;
                }
                pressed_ = false;
                e.is_handled = consumes;
                break;
            case MouseAction::Move:
                if (pressed_ && mod.has_gesture()) {
                    const Point delta = e.position - last_drag_pos_;
                    if (std::abs(delta.x) > 1.0F || std::abs(delta.y) > 1.0F) {
                        drag_moved_ = true;
                    }
                    mod.invoke_drag(delta, e.position, e.pointer_id);
                    last_drag_pos_ = e.position;
                    e.is_handled = true;  // 拖拽进行中：消费移动，父级不再收到 Move
                }
                break;  // 悬停/移动不直接触发点击
            default:
                break;
        }
    }

    /// @brief 原始多点触摸事件入口：默认仅把完整 `TouchEvent` 交给修饰链（`touch()` / `PinchRecognizer` 等消费），
    ///        不驱动 `Draggable`/`LongPress`/`Clickable`（这些手势由派发器按每个触点合成的 `MouseEvent` 驱动）。
    ///        子类可覆盖以处理多点原始流；务必调用修饰链以免 `touch()` 修饰器失效。
    /// @param e 原始多点触摸事件（就地传递，修饰链可回写其消费状态）。
    virtual auto on_pointer_event(TouchEvent &e) -> void { modifier().on_pointer_event(e); }

    /// @brief 由 `Application::tick` 周期性调用的公开入口：驱动手势计时（长按阈值检测）。
    /// 内部委派给受保护虚函数 `tick_gestures`；本 widget 与子树经此统一入口递归计时。
    /// 优化：若本 widget 及子树均无需手势计时（`needs_gesture_tick_ == false`），直接跳过。
    /// @param now 本次计时的时点（steady_clock），供长按阈值 / Tooltip 延迟判定。
    virtual auto tick(std::chrono::steady_clock::time_point now) -> void {
        if (!needs_gesture_tick_) {
            return;
        }
        tick_gestures(now);  // 委派给受保护虚函数：容器类覆写它即可递归子树计时
    }

    /// @brief 键盘事件入口（焦点 widget 上调用）。默认标记为已消费。
    /// @param e 键盘事件；默认实现只置 `e.is_handled = true`（吞键，不产生控件级语义）。
    virtual auto on_key_event(KeyEvent &e) -> void { e.is_handled = true; }

    /// @brief 焦点作用域根优先观察按键（Esc / Enter 等模态快捷键）。默认不观察。
    /// @param e 键盘事件；消费时写 `is_handled = true`，未消费则继续走常规快捷键与焦点路由。
    virtual auto on_scope_key(KeyEvent &e) -> void { (void)e; }

    /// @brief 滚轮事件入口（命中目标上调用）。默认标记为已消费。
    ///
    /// 声明了 `OverflowStrategy::Scroll` 的控件在此获得**轻量滚动**能力——
    /// 经共享 `ScrollViewport` 内核（与 Scroll 组件同一 clamp/符号约定）按滚轮增量
    /// 平移内容绘制（见 `paint_content` 的平移与裁剪），不建离屏缓冲（重内容请用 Scroll）。
    /// 派发路由见 `EventDispatcher::dispatch(ScrollEvent &)`：滚轮沿命中链自最深向根
    /// 找 `wants_scroll()` 者，可点击子控件不拦截滚轮；clamp 吃不尽的余量经
    /// `ScrollEvent::remaining_y` 上冒给更浅可滚动祖先（嵌套滚动协调）。
    /// @param e 滚轮事件：读取 `delta_y`（滚轮单位增量），回写 `is_handled`（恒置 true）与
    ///        未吸收余量 `remaining_y`（仅 `OverflowStrategy::Scroll` 时参与视口夹取）。
    virtual auto on_scroll(ScrollEvent &e) -> void {
        e.is_handled = true;
        if (overflow_ == OverflowStrategy::Scroll) {
            scroll_viewport_.content_h = scroll_content_height();
            scroll_viewport_.viewport_h = size_.height;
            const float before = scroll_viewport_.offset_y;
            if (scroll_viewport_.apply_scroll(e.delta_y)) {
                // 仅内容平移：请求重绘但不失效布局/显示列表缓存（与 Scroll 滚动帧同策略）。
                request_frame(false);
            }
            e.remaining_y =
                ScrollViewport::remaining_offset(before, scroll_viewport_.offset_y, e.delta_y, scroll_viewport_.step);
        }
    }

    /// @brief 本控件是否为「可滚动目标」：滚轮派发沿命中链自最深向根找第一个
    ///       wants_scroll 者派发。默认：声明了 `OverflowStrategy::Scroll` 的控件；
    ///       真实滚动控件（Scroll / LazyList / LazyRow / GridView）覆写为 true，
    ///       保证嵌套时**最深滚动者优先**（外层 Overflow::Scroll 不抢内层滚轮）。
    /// @return 是否为本控件的滚轮目标（默认等价于 `overflow_ == OverflowStrategy::Scroll`）。
    [[nodiscard]] virtual auto wants_scroll() const -> bool { return overflow_ == OverflowStrategy::Scroll; }

    /// @brief 本控件是否为「吸顶头部」：`StickyHeader` 覆写为 true，供滚动宿主（`Scroll`）
    ///        在 blit 合成后以**覆盖层**按 pin 位重绘——内容缓冲不因此逐帧重录
    ///        （sticky 是纯绘制层语义，不改布局盒，spec §6.5）。默认 false。
    /// @return 是否为吸顶头部：基类恒为 false，`StickyHeader` 覆写为 true。
    [[nodiscard]] virtual auto is_sticky_header() const -> bool { return false; }

    /// @brief 激活键（Enter/Space）是否优先投递给 `on_key_event`。
    ///
    /// 派发器对 Enter/Space 的默认处理是直接调用 `activate()`（按钮等「按下即激活」语义），
    /// 控件本身观察不到这两个按键。文本录入类控件需要看到 Enter 本身（提交 / 换行），
    /// 故覆写为 true：派发器先调 `on_key_event`，其消费（`is_handled`）即止；未消费再回落 `activate()`。
    /// 默认 false，保持既有激活语义（按钮 / Checkbox / Switch 等不受影响）。
    /// @return true = Enter/Space 先投递 `on_key_event`；false（默认）= 派发器直接调用 `activate()`。
    [[nodiscard]] virtual auto wants_activation_keys() const -> bool { return false; }

    /// @brief 方向键（↑/↓/←/→）是否优先投递给 `on_key_event`。
    ///
    /// 派发器对方向键的默认处理是**几何焦点导航**（`FocusManager::move_focus(Up/Down/Left/Right)`）：
    /// 有候选即移动焦点并消费，焦点控件观察不到按键。自带方向键语义的复合控件（列表内部光标与
    /// 键盘重排、树展开折叠、分页表格……）需覆写本钩子为 true：派发器先调 `on_key_event`，
    /// 其消费（`is_handled`）即止；**未消费则回落焦点导航**，故控件只需处理自己认识的按键，
    /// 其余按键行为保持不变。与 `wants_activation_keys()` 同一「控件优先、宿主兜底」约定。
    /// 默认 false，保持既有焦点导航语义（按钮 / 复选框 / 滚动容器等不受影响）；
    /// 文本录入控件（`TextInput` / `RichTextEdit`）覆写为 true，否则方向键会被焦点导航吃掉、光标无法移动。
    /// @return true = 方向键先投递 `on_key_event`；false（默认）= 派发器直接做几何焦点导航。
    [[nodiscard]] virtual auto wants_navigation_keys() const -> bool { return false; }

    /// @brief Tab / Shift+Tab 是否优先投递给 `on_key_event`。
    ///
    /// 派发器对 Tab 的默认处理是**焦点序遍历**（`FocusManager::move_focus(Forward/Backward)`）：
    /// 有候选即移动焦点并消费，焦点控件观察不到按键。自带 Tab 语义的复合控件（字段列表的
    /// 「跳到下一组」、树件的同级折叠切换、分区跳转……）需覆写本钩子为 true：派发器先调
    /// `on_key_event`，其消费（`is_handled`）即止；**未消费则回落焦点序遍历**，故控件只需处理
    /// 自己认识的组合键，其余 Tab 行为保持不变。与 `wants_navigation_keys()` /
    /// `wants_activation_keys()` 同一「控件优先、宿主兜底」约定；复数形式指 Tab 与 Shift+Tab
    /// 一对都算（方向由事件自身的 Shift 修饰位给出，钩子不区分）。
    /// 默认 false，保持既有焦点序遍历语义（按钮 / 复选框 / 输入框等不受影响）。
    /// @return true = Tab/Shift+Tab 先投递 `on_key_event`；false（默认）= 派发器直接做焦点序遍历。
    [[nodiscard]] virtual auto wants_tab_keys() const -> bool { return false; }

    /// @brief 文本输入入口（焦点 widget 上调用）。默认标记为已消费。
    /// @param e 文本输入事件；默认实现只置 `e.is_handled = true`（不落任何文本）。
    virtual auto on_text_input(TextInputEvent &e) -> void { e.is_handled = true; }

    /// @brief IME 组合输入入口（焦点 widget 上调用）。默认标记为已消费但**不落地任何文本**：
    ///       未接组合语义的控件吞掉事件，避免平台侧因「无人处理」而重复上屏。
    ///       可编辑控件（`TextInput` / `RichTextEdit`）覆写之：先落 `committed`，再更新 preedit 显示态。
    /// @param e IME 组合事件（含 committed 已确认文本与 preedit 组合串）；默认实现仅置 `is_handled = true`、不落文本。
    virtual auto on_text_composition(TextCompositionEvent &e) -> void { e.is_handled = true; }

    /// @brief IME 候选窗定位盒（最近一次绘制的**绝对窗口逻辑 dp** 盒）。
    ///
    /// 平台输入法桥（Win32 IMM32/TSF、macOS `characterRangeForBounds:` 等）需要把候选列表
    /// 摆到插入点旁，而组合期 preedit 尚未进 `value_`，故单列此钩子而非复用无障碍盒。
    /// 默认回退 `focus_bounds_`（整个控件盒）——未覆写的控件候选窗落在控件左上角，仍可用；
    /// 文本录入类控件（`TextInput` / `RichTextEdit`）覆写为 **preedit 光标处** 的零宽竖盒。
    /// 从未绘制过则返回零盒，平台侧按「无有效定位」处理（IMM32 用系统默认位置）。
    /// @return 候选窗定位盒（绝对窗口逻辑 dp）：基类回退 `focus_bounds_`（整个控件盒），从未绘制过时为零盒。
    [[nodiscard]] virtual auto composition_caret_bounds() const -> Rect { return focus_bounds_; }

    /// @brief 系统拖放（跨进程）落在本控件时触发；四个阶段共用本入口，消费时置 `e.is_handled`。
    ///
    /// 默认不处理（不消费、不回写 `is_handled`）。四态一律不冒泡、只交给命中目标，故本入口
    /// 每次会话可能收到多次（`Enter` / `Over` 按指针采样频率，`Drop` 至多一次）。
    /// **只有 `Drop` 态保证带载荷**：`Enter` / `Over` 读载荷按空口径返回，不得假定有数据。
    /// @param e 系统拖放事件（阶段、落点、可用格式、动作与载荷句柄）。
    virtual auto on_system_drop(SystemDropEvent &e) -> void { (void)e; }

    /// @brief 查询本控件是否接受这批格式的拖入，以及接受哪个动作（accept 语义的**唯一真值源**）。
    ///
    /// 宿主在 `Enter` / `Over` 态调用它以决定 OS 光标反馈（例如「可复制」与「禁止放置」），
    /// 派发器据此与源建议动作求交后写入 `SystemDropEvent::allowed`。基类默认 `DragAction::None`
    /// = 不接受；**返回值不是「建议」而是「本控件会执行什么」**，故与 `Drop` 态的实际处理须一致。
    ///
    /// 实现须常量级：本调用发生在 `Over` 态（按指针采样频率到达），**禁止在此触发重布局**；
    /// 格式匹配走预编译的格式表，不做线性外查找以外的任何工作。
    /// @param formats 本次拖放可用格式的 MIME 清单（与 `SystemDropEvent::formats` 同内容）。
    /// @return 接受时返回 `Copy` / `Move` / `Link`；不接受返回 `DragAction::None`（基类默认）。
    [[nodiscard]] virtual auto query_system_drag_accept(const std::vector<std::string> &formats) -> DragAction {
        (void)formats;
        return DragAction::None;
    }

    /// @brief 声明本控件可拖出的数据（拖出要约）；默认不提供（该控件不可作为拖出源）。
    ///
    /// 与 `on_system_drop`（拖入）分工：本入口只描述「我能给出什么」，会话发起走
    /// `begin_system_drag()`。返回 `std::nullopt` 即不可拖出。
    /// @return 拖出要约（格式清单 + 按 MIME 取字节的回调）；基类默认 `std::nullopt`。
    [[nodiscard]] virtual auto on_provide_drag() -> std::optional<DragOffer> { return std::nullopt; }

    /// @brief 以 `on_provide_drag()` 的要约发起一次系统拖出会话（**发起即返回**，事件驱动）。
    ///
    /// **动作口径**：返回值只表「会话是否发起成功」——无后端 / 能力位为 false / 要约不合法时
    /// 返回结构化 `Error`，**不再承载最终动作**；最终结局与动作经 `on_system_drag_end` 投递，
    /// 由宿主每帧 `system_drag::pump_reads()` 排空兑现（宿主不排空 ⇒ 收不到终态，与
    /// `NotificationCenter::pump_events()` 同款「不谎报」口径）。发起失败（`begin` 返回
    /// `Error`）时直接派发 `on_system_drag_end(Failed, None)` 收尾——「失败同样要收尾」的
    /// 口径不变：会话结束是控件清理拖出态的唯一时机；`on_provide_drag()` 返回 `std::nullopt`
    /// （控件自称无要约）时不派发终态，因为从未发起过会话、无可收尾的拖出态。
    /// @return 发起成功为 `Ok`；无要约 / 无后端 / 要约不合法时为结构化 `Error`。
    [[nodiscard]] auto begin_system_drag() -> Result<void>;

    /// @brief 系统拖出会话已建立（进入拖动）：`begin_system_drag()` 发起成功后**立即**派发。
    ///
    /// 事件驱动模型无嵌套消息泵，故本回调内可安全执行改动控件树的写操作（不触发嵌套派发）。
    /// 基类默认空实现。
    virtual auto on_system_drag_begin() -> void {}

    /// @brief 系统拖出会话被取消（Esc 或系统取消）：严格早于同次的
    ///        `on_system_drag_end(Cancelled, None)` 投递；只出现在被取消路径。
    /// 基类默认空实现。
    virtual auto on_system_drag_cancel() -> void {}

    /// @brief 系统拖出会话结束回调：会话已终结，结局与动作一并交给控件。
    ///
    /// 与进程内拖拽的 `on_drag_end` **刻意分名**：同一控件上两套拖拽语义不共名，避免覆写时
    /// 误接另一条路径。基类默认为空实现（不消费、不重绘）。
    ///
    /// **派发序列**：`begin_system_drag()` 发起成功即派发 `on_system_drag_begin()`；此后终态
    /// 经帧循环排空兑现——`Cancelled` 先派发 `on_system_drag_cancel()` 再派发本回调，
    /// `Succeeded` / `Rejected` / `Failed` 直接派发。把 outcome 写进签名是为让「被拒绝」与
    /// 「会话中途异常」两条回调序列（逐字相同，都是 begin → end(None)）在控件层可分辨。
    /// @param outcome 会话结局（四种终结态见 `SystemDragOutcome`）。
    /// @param action 终态动作：`Succeeded` 时为协商出的动作；Move 回滚路径（落放已成、源侧
    ///        删除失败，库自产 `system-drag-move-rollback`）为 `Move`；其余结局为 `DragAction::None`。
    virtual auto on_system_drag_end(SystemDragOutcome outcome, DragAction action) -> void {
        (void)outcome;
        (void)action;
    }

    /// @brief 拖入近边缘滚动意图（自动滚边协议的派发落点；系统拖放 `Over` 态由派发器调用）。
    ///
    /// 基类沿 `layout_parent()` 链上溯，把落点交给**最近可滚动祖先**（覆写本钩子并返回 true
    /// 者即「可滚动」）；滚动推进由该祖先在自己的帧计时里完成，复用既有滚动状态——本契约
    /// **不新增滚动实现**，只补「拖入时谁驱动滚动」。触发带宽度取共享缺省常量
    /// `AURORA_AUTO_SCROLL_THRESHOLD_DP`（进程内拖拽与跨进程拖放两条路径共用一套手感）。
    /// @param position 落点（窗口逻辑 dp）；`std::nullopt` = 收车（`Leave` / `Drop` 态，
    ///        或宿主无从取得落点时由滚动祖先的新鲜度超时兜底收车）。
    /// @return true = 意图被本控件或链上某个可滚动祖先接管；false = 链上无可滚动者。
    virtual auto on_system_drag_auto_scroll(const std::optional<Point> &position) -> bool {
        if (Widget *parent = layout_parent()) {
            return parent->on_system_drag_auto_scroll(position);
        }
        return false;  // 链上无可滚动者
    }

    /// @brief 本控件是否接受系统拖入（**静态能力声明**，无障碍树构建期求值）。
    ///
    /// 与 `query_system_drag_accept` 的分工：后者按拖放会话的格式清单**动态**判定 accept
    /// （运行时唯一真值源），本查询是类级静态声明——无障碍树构建期拿不到会话格式，无法调用
    /// 前者，故单列此口。可接收拖放的控件须同时提供 `system_drag_alternative_path()`。
    /// @return 声明接受系统拖入为 true；基类默认 false。
    [[nodiscard]] virtual auto accepts_system_drag() const -> bool { return false; }

    /// @brief 非拖拽替代路径描述（可达性契约）：可接收拖放的控件须同时提供一条不经拖拽的
    ///        等价入口，本查询返回其人类可读描述（如「上下文菜单的『移动到』项」）。
    ///
    /// 缺省为空 = 本控件只有拖拽一条路，工具与无障碍桥据此把节点标记为「仅拖拽可达」并告警
    /// （`AccessibilityNode::is_drag_only_reachable`）。该查询与既有 `AccessibilityNode`
    /// 角色动作体系分工，只补「替代路径」这一项，不重复表达控件语义。
    /// @return 替代路径描述；缺省为空串。
    [[nodiscard]] virtual auto system_drag_alternative_path() const -> std::string { return {}; }

    /// @brief 焦点变更通知（获焦 focus=true / 失焦 focus=false）。
    /// 基类默认维护 `is_focused_` 以便 `is_focused()` 正确；子类可覆写以更新聚焦态绘制。
    /// 无论是否覆写，进入本实现即代表一次真实焦点转移，故在此统一上抛无障碍事件。
    /// @param focused true = 获得焦点；false = 失去焦点。
    virtual auto on_focus_change(bool focused) -> void {
        is_focused_ = focused;
        mark_needs_paint();  // 焦点态外观（基类统一焦点环，见 wants_focus_ring）随焦点变化
        notify_accessibility_focus_changed(this);  // 上抛焦点事件：三桥下一次投影同步 focused 位
    }

    // ---- 焦点能力（specification/05-event-navigation.md §4）----
    /// @brief 是否可参与焦点序（默认 true）。
    /// 这是**宿主侧的显式开关**：`false` 一票否决，`true` 只是「未否决」——能否成为 Tab 停点
    /// 还取决于 `wants_focus()`（该控件是否真有输入语义）。二者分工见 §4.2。
    /// @return 开关当前值（`focusable()`）；配套 `set_focusable(v)` 返回 `*this` 以续写链式属性。
    [[nodiscard]] auto focusable() const -> bool { return focusable_; }
    /// @brief 设定焦点否决开关（链式）：false 一票否决本控件参与焦点序；true 仅表示「未否决」。
    /// @param v 否决位新值——能否成为 Tab 停点还需结合 wants_focus() 判定（二者分工见 §4.2）。
    /// @return 自身引用 `*this`，支持继续链式设置焦点属性。
    auto set_focusable(bool v) -> Widget & {
        focusable_ = v;
        return *this;
    }

    /// @brief 本控件是否应被键盘焦点序纳入（Tab 停点 / 方向键导航候选的谓词）。
    ///
    /// **分级默认**（specification/05-event-navigation.md §4.2）：基类返回 `true`，即「控件默认可
    /// Tab 到」。自定义控件、第三方控件因此无需任何声明即参与焦点序，也不会因未声明交互谓词而
    /// 静默失去键盘可达性。只有**纯布局容器**（`Container` / `SingleChild` 及其派生的 `Row` /
    /// `Column` / `Stack` / `Show` / `Provider` …）与**纯展示件**（`Text` / `Divider` / `Image` /
    /// `Spacer` …）把本谓词覆写为 `has_input_semantics()`：它们自身不接收输入，只有宿主挂上点击 /
    /// 手势 / 上下文菜单 / 滚动 / 键盘认领时才重新成为停点——谓词是动态的，不按类型一刀切。
    /// 不受本谓词约束的两条路径：`FocusManager::set_focus` / `request_focus` 的**显式聚焦**，
    /// 以及指针 Press 的焦点归属（见 §4.3）——二者仍只看 `focusable()`。
    /// @return 是否应被纳入键盘焦点序（基类恒为 true = 「控件默认可 Tab 到」）。
    [[nodiscard]] virtual auto wants_focus() const -> bool { return true; }

    /// @brief 持焦时是否由基类统一绘制焦点环（默认 true）。
    ///
    /// 基类在 `Widget::paint_content` 末尾为**任何持有焦点**的控件画出焦点环（环色取主题命名令牌
    /// `focus.ring`，未登记时回退 `primary`），使 Tab 停点
    /// 在任意控件上都可观测（specification/05-event-navigation.md §4.4）。已自带聚焦态外观的
    /// 控件（`TextInput` 画 Fluent 式主题色加粗边框）覆写为 `false` 以免双环。
    /// 仅影响绘制，不影响焦点序归属与 `focusable()` / `wants_focus()` 判定。
    /// @return 是否在持焦时由基类绘制焦点环：基类恒为 true。
    /// @note 本谓词只是画环的必要条件之一；「本帧到底画不画」看 `focus_ring_shown()`（还须持焦且
    ///       焦点不是指针到达）。
    [[nodiscard]] virtual auto wants_focus_ring() const -> bool { return true; }

    /// @brief 本帧基类是否会为本控件画出统一焦点环 = 持焦 ∧ 未关闭环 ∧ 焦点既非指针到达也非作用域入口落点。
    ///
    /// 指针按下把焦点交给控件时不画环：此刻控件已有 pressed / hover 反馈，再补一圈会被知觉归组成
    /// 「控件自带的一圈边框」（用户报的「按钮点后变小、外侧多一圈边」的成因），与浏览器
    /// `:focus-visible`、WinUI `FocusVisual`、Qt `TabFocusReason` vs `MouseFocusReason` 同口径
    /// （specification/05-event-navigation.md §4.4）。焦点作用域入口（弹层打开时 `push_scope` 自动移入
    /// 子树首个可聚焦控件）同样不画环：那是弹层默认落点而非用户导航到达，鼠标打开弹层时首个控件
    /// （常为关闭钮）不应立刻套环，首次 Tab / 方向键导航转 `Keyboard` 后才画。
    ///
    /// `Widget::paint_content` 的画环分支与 `dirty_bounds()` 的外扩判据**共用本谓词**，避免两处各写
    /// 一份条件而漂移：画了却不标脏 = 环被脏区裁剪吃掉；标脏却不画 = 白擦一圈。
    /// @return 是否画环；等价 `is_focused() && wants_focus_ring() && focus_arrival() != Pointer &&
    ///         focus_arrival() != ScopeEntry`。
    [[nodiscard]] auto focus_ring_shown() const -> bool {
        return is_focused_ && wants_focus_ring() && focus_arrival_ != FocusArrival::Pointer &&
               focus_arrival_ != FocusArrival::ScopeEntry;
    }

    /// @brief 读取最近一次获焦的到达方式。
    /// @return `FocusArrival`；由 `FocusManager::set_focus` 随焦点写入。从未获焦过的控件返回
    ///         `Programmatic`——该值仅在 `is_focused()` 为真时才参与绘制判定，故默认值无观测面。
    [[nodiscard]] auto focus_arrival() const -> FocusArrival { return focus_arrival_; }

    /// @brief 写入焦点到达方式（供 `FocusManager::set_focus` 在改焦点时调用）。
    /// @param a 本次焦点到达方式。
    /// @note 只改状态位，不标脏也不重发 `on_focus_change`——由调用方在值真变时负责 `mark_needs_paint()`
    ///       （`set_focus` 即如此），否则「环该消失却没重绘」会留下残影像素。
    auto set_focus_arrival(FocusArrival a) -> void { focus_arrival_ = a; }

    /// @brief Tab 序权重（默认 0，越小越靠前）；move_focus 按此排序。
    /// @return 当前 Tab 序权重。
    [[nodiscard]] auto tab_index() const -> int { return tab_index_; }
    /// @brief 设定 Tab 序权重（链式）：改写 `tab_index()`，焦点导航据此排序停点。
    /// @param i 权重值（可为负，表示早于默认序列；0 = 未声明权重）
    /// @return 自身引用 `*this`，支持继续链式设置焦点属性。
    auto set_tab_index(int i) -> Widget & {
        tab_index_ = i;
        return *this;
    }

    /// @brief 当前是否持有焦点。
    /// @return 焦点状态位 `is_focused_`；由焦点管理器经 `on_focus_change` 维护。
    [[nodiscard]] auto is_focused() const -> bool { return is_focused_; }

    /// @brief 经派发期间当前焦点管理器主动请求焦点（无管理器时无效）。
    /// @note 定义见 `src/aurora/widget/widget.cpp`；读取 `current_focus_manager()`，无需持有指针。
    auto request_focus() -> void;

    /// @brief widget 类型名（结构快照 JSON 用）。
    /// @return 类型名字符串字面量（静态存储期，如 "Button"）：结构快照 `type` 字段与代码生成类型表的键；角色不由
    /// `type_name()` 推断。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto type_name() const -> const char * = 0;

    /// @brief 运行时自描述（规格附录 B）：返回本控件完整元数据。
    /// 子类以 static describe_static() 提供编译期可访问版本，此虚函数供运行时多态调用。
    /// 默认实现返回 `{ .name = type_name() }`：无富描述控件（叶/简单容器）可省略 override，
    /// 仅当需要额外 properties/events/children_policy 时才覆写。
    /// @return 本控件的元数据描述（基类默认实现只填 `name = type_name()`）。
    [[nodiscard]] virtual auto describe() const -> WidgetDescriptor;

    /// @brief 无障碍可读名称（语义树 `AccessibilityNode::name`）：屏幕阅读器对控件的播报名。
    ///
    /// 默认返回 `explicit_label_`（未显式设置即空串）；需要自带语义的控件覆写返回可读文本
    /// （Button 取 label、Text 取显示文本…）。
    /// 覆写返回值**优先于**任何按默认规则推断的取值，但**低于**宿主经
    /// `set_accessibility_label()` 显式声明的名字（回退链的「显式声明」一级，引用式关联优先级更高；
    /// 见 `a11y_tree.h`）。
    /// @return 播报名（UTF-8）：未显式设置且控件无自带语义时为空串（由语义树按回退链继续推断）。
    /// @note Side-effects: reads state
    [[nodiscard]] virtual auto accessibility_label() const -> std::string {
        if (!explicit_label_.empty()) {
            return explicit_label_;
        }
        // 声明态而非可见态：读屏用户不会悬停触发提示，故用声明原文作兜底名。
        return modifier().declared_tooltip();
    }

    /// @brief 声明语义模态：语义树只投影本节点子树，不改命中与焦点规则。
    /// @param value true = 本节点为模态边界；false = 撤除声明。
    auto set_accessibility_modal(bool value) -> void { accessibility_modal_ = value; }

    /// @brief 读取语义模态声明。
    /// @return 当前是否声明为模态边界。
    [[nodiscard]] auto is_accessibility_modal() const -> bool { return accessibility_modal_; }

    /// @brief 宿主显式声明的读屏名（对标 ARIA `aria-label`）；未设置为空串。
    /// @return `explicit_label_` 的引用（生命周期同本控件）；未显式声明时为空串。
    /// @note Side-effects: pure
    [[nodiscard]] auto explicit_accessibility_label() const -> const std::string & { return explicit_label_; }

    /// @brief 声明读屏名：回退链的**最高优先级**来源，空串 = 撤除声明（回落既有回退链）。
    ///
    /// 用途：`Checkbox` / `Switch` / `Slider` 这类无内置文本的叶子控件，其标签在视觉上常是
    /// **兄弟**节点，语义树按几何启发式关联（`sibling_label_name`）只在同行相邻时命中；
    /// 本方法给出与布局无关的确定名字，免去了「为取个名字而子类化覆写钩子」。
    /// 名字变化上报 `NameChanged` 事件 ⇒ 三桥在下一次投影发出 Name 属性变更。
    /// @param label 读屏名（UTF-8，按值接收后搬入 `explicit_label_`）；空串 = 撤除声明、回落回退链。
    /// @return 自身引用 `*this`（同值不重复上报，可直接续写链式设置）。
    /// @note Side-effects: mutates state, notifies accessibility event channel
    auto set_accessibility_label(std::string label) -> Widget & {
        if (explicit_label_ == label) {
            return *this;  // 同值不重复上报（`present_root` 之外的每帧幂等调用亦安全）
        }
        explicit_label_ = std::move(label);
        notify_accessibility_event(AccessibilityEvent{.kind = AccessibilityEventKind::NameChanged, .target = this});
        return *this;
    }

    // ---- 稳定键与引用式标签关联（对标 ARIA `id` + `aria-labelledby`）----

    /// @brief 用户可设的**跨重建稳定标识**（对标 HTML `id`）；未设置为空串。
    ///
    /// 与 `runtime_id()` 的分工：后者是进程级自增、构造时分配、**不可序列化**的运行时身份（语义树
    /// 节点 id、三桥元素寻址都用它），页面重启 / `from_json` 重建后即变；本键由宿主命名，随 props
    /// 往返，是「同一棵 saved 树里稳定指认某个控件」的唯一途径。
    /// 当前消费者是 `set_labelled_by()`（引用式标签关联）；同树重名按先序取第一个并在投影路径提示一次。
    /// @return 宿主设定的稳定键（UTF-8）；未设置为空串。
    /// @note Side-effects: pure
    [[nodiscard]] auto stable_key() const -> const std::string & { return stable_key_; }

    /// @brief 设定稳定键（链式）。键内容不解析、不去空白，仅要求非空（空串 = 撤除）。
    /// @param key 稳定键（UTF-8，move 存入 `stable_key_`）；空串 = 撤除声明。
    /// @return 自身引用 `*this`，支持继续链式设置（不触发无障碍事件上报）。
    /// @note Side-effects: mutates state
    auto set_stable_key(std::string key) -> Widget & {
        stable_key_ = std::move(key);
        return *this;
    }

    /// @brief 本控件声明的「名字来源键」（对标 `aria-labelledby`）；未声明为空串。
    /// @return 引用目标控件的 `stable_key`（UTF-8）；未声明为空串。
    /// @note Side-effects: pure
    [[nodiscard]] auto labelled_by_key() const -> const std::string & { return labelled_by_; }

    /// @brief 引用式标签关联：读本控件名字的控件应改读**同树内 `stable_key() == key` 的那个控件**的名字。
    ///
    /// 对标 ARIA `aria-labelledby`——名字是**动态引用**而非一次性拷贝：被引用控件改名后，本控件的
    /// 读屏名在下一次语义树投影时自动跟随（`Name` 变化由既有 `TreeDiff::FieldChange::Name` 发出）。
    /// 求值发生在 `build_accessibility_tree` 的后置遍历里（见 `widget/a11y_tree.h`），三条桥共用同一
    /// 结果，故 UIA / AT-SPI / ARIA 读到的名字一致。
    /// 语义要点：① **优先级最高**（压制 `set_accessibility_label` 与控件自带文案，与 ARIA 一致）；
    /// ② 引用未命中（键不存在 / 子树外 / `show == false` 未入树）⇒ 保留本控件自身名字并降级申报一次，
    /// **不**念空；③ 链式引用（A→B→C）逐层解析，**环**检测后断环保自身名；④ 目标名字为空时同样保留
    /// 自身名。空串 = 撤除引用（回落 Name 回退链）。引用变化上报 `NameChanged`。
    /// @param key 目标控件的 `stable_key()`（仅在同树内查找）；空串 = 撤除引用。
    /// @return 自身引用 `*this`（同值不重复上报）。
    /// @note Side-effects: mutates state, notifies accessibility event channel
    auto set_labelled_by(std::string key) -> Widget & {
        if (labelled_by_ == key) {
            return *this;  // 同值不重复上报（同 `set_accessibility_label` 的幂等纪律）
        }
        labelled_by_ = std::move(key);
        notify_accessibility_event(AccessibilityEvent{.kind = AccessibilityEventKind::NameChanged, .target = this});
        return *this;
    }

    /// @brief 无障碍当前值（语义树 `AccessibilityNode::value`）：可变量控件的现值文本。
    ///
    /// 默认空串；可取值的控件覆写返回当前值（TextInput 取内容、Checkbox/Switch 取布尔、
    /// Slider/Progress 取数值…）。语义树构建时每次实时读取，故 reflected 值变化自动同步。
    /// @return 当前值文本（UTF-8）；无可变量语义时为空串。
    /// @note Side-effects: reads state
    [[nodiscard]] virtual auto accessibility_value() const -> std::string { return std::string{}; }

    /// @brief 无障碍用途提示（语义树 `AccessibilityNode::hint`）：补充 name 语义的操作说明。
    ///
    /// 默认空串；宿主可覆写给屏幕阅读器额外的用法描述（如「双击展开」）。不参与布局与绘制。
    /// @return 用途提示文本（UTF-8）：基类恒为空串。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto accessibility_hint() const -> std::string { return std::string{}; }

    // ---- 无障碍语义钩子 ----

    /// @brief 无障碍语义角色：基类默认返回 `AccessibilityRole::Generic`。
    ///
    /// 具非通用语义的控件须覆写本方法自声明角色（图表族覆写为 `Image` 等）；派生控件未覆写时
    /// 沿虚继承链继承父控件角色，不读取 `type_name()` 做字符串推断。
    /// @return 语义角色：默认 `Generic`，控件覆写时为自声明角色。
    /// @note 定义见 `src/aurora/widget/widget.cpp`（需完整 `AccessibilityRole`）。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto accessibility_role() const -> AccessibilityRole;

    /// @brief 无障碍动作位集：默认按角色的 `default_actions` 推导。
    ///
    /// 控件有角色不足以表达的动作（如列表项的选中）时覆写本钩子并置位，
    /// 执行仍由 `perform_accessibility_action` 负责，二者分工：本钩子只声明「能做什么」。
    /// @return 动作位集：基类返回 `default_actions(accessibility_role())`。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto accessibility_actions() const -> AccessibilityAction {
        return default_actions(accessibility_role());
    }

    /// @brief 无障碍状态位集：基类默认只填 `focused`。
    ///
    /// 派生位 `visible` / `focusable` / `offscreen` 由共享语义层（`core/accessibility.h`
    /// 的 `build_accessibility_node`）统一填，覆写时无需关心。
    /// @return 状态位集：基类仅填 `focused = is_focused_`，其余位交由共享语义层补齐。
    /// @note Side-effects: reads state
    [[nodiscard]] virtual auto accessibility_state() const -> AccessibilityState {
        return AccessibilityState{.focused = is_focused_};
    }

    /// @brief 无障碍取值域：默认无（nullopt）；Slider / ProgressIndicator 覆写。
    /// @return 取值域（最小值 / 最大值 / 当前值）；无可取值语义时为 `nullopt`。
    /// @note Side-effects: reads state
    [[nodiscard]] virtual auto accessibility_range() const -> std::optional<AccessibilityRange> { return std::nullopt; }

    /// @brief 标题层级：`Header` 角色控件的 `aria-level` / UIA level；默认无。
    /// @return 标题层级值：基类非标题控件恒为 `nullopt`。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto accessibility_level() const -> std::optional<int> { return std::nullopt; }

    /// @brief 是否参与语义树（裁剪钩子）：默认 true。
    ///
    /// 纯装饰控件覆写返回 false ⇒ 读屏完全忽略（对标 Flutter `excludeSemantics` /
    ///  Chromium `IsIgnored`）；判定在共享层生效，三桥语义一致。
    /// @return 是否参与语义树：基类恒为 true；覆写 false 后语义树不再为该控件建节点。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto accessibility_is_semantic() const -> bool { return true; }

    /// @brief 无障碍滚动量：默认无（nullopt）；`Scroll` 等滚动容器覆写返回 {min,max,position}。
    /// @return 滚动量三元组（可滚范围与当前位置）；非滚动控件为 `nullopt`。
    /// @note Side-effects: reads state
    [[nodiscard]] virtual auto accessibility_scroll() const -> std::optional<AccessibilityScrollRange> {
        return std::nullopt;
    }

    /// @brief 无障碍滚动定位：把偏移直接设到 `offset`（语义同 `accessibility_scroll()`
    ///        的 position 分量）；非滚动控件默认 no-op。
    ///
    /// 供 UIA `IScrollProvider::SetScrollPercent` / AT-SPI2 `Component.ScrollTo` 这类
    /// 「绝对定位」通道使用——逐次 `ScrollUp` / `ScrollDown` 无法表达百分比跳转。
    /// @param offset 目标偏移（由桥按 min/max 夹取后传入）
    /// @note Side-effects: mutates scroll state
    virtual auto accessibility_scroll_to([[maybe_unused]] double offset) -> void {}

    // ---- 无障碍文本语义钩子（全部默认空实现，仅可编辑文本控件覆写）----

    /// @brief 纯文本全文（UTF-8；不含组合期 preedit——组合中文本属未确定态，读屏读 value 即可）。
    /// @return 控件当前纯文本的只读视图（生命周期至下一次文本变更前）；基类无可读文本语义，恒为空视图。
    [[nodiscard]] virtual auto accessibility_text() const -> std::string_view { return std::string_view{}; }
    /// @brief 当前选区（UTF-8 字节偏移半开区间）；无选区语义时返回 nullopt。
    /// @return 选区半开区间：基类无选区语义，恒为 `nullopt`。
    [[nodiscard]] virtual auto accessibility_selection() const -> std::optional<AccessibilityTextSelection> {
        return std::nullopt;
    }
    /// @brief 设置选区（UTF-8 字节偏移）；无选区语义时 no-op。
    /// @param start 选区起点（UTF-8 字节偏移；基类默认实现不消费该参数）
    /// @param end 选区终点（UTF-8 字节偏移，半开区间右端）
    virtual auto accessibility_set_selection([[maybe_unused]] std::size_t start, [[maybe_unused]] std::size_t end)
        -> void {}
    /// @brief 单字符盒（**窗口本地 DIP**）；无字体度量 / 越界时返回 nullopt（不得崩溃）。
    /// @return 目标字符的包围盒：基类无字体度量，恒为 `nullopt`。
    [[nodiscard]] virtual auto accessibility_char_bounds(std::size_t /*utf8_index*/) const -> std::optional<Rect> {
        return std::nullopt;
    }
    /// @brief 替换文本（编辑动作；UTF-8 字节偏移半开区间）；只读 / 无编辑语义时 no-op。
    /// @param start 被替换区间起点（UTF-8 字节偏移；基类默认实现不消费该参数）
    /// @param end 被替换区间终点（UTF-8 字节偏移，半开区间右端）
    /// @param utf8 替换文本（UTF-8 字节序列，可为空串表示纯删除）
    virtual auto accessibility_replace_text([[maybe_unused]] std::size_t start, [[maybe_unused]] std::size_t end,
                                            [[maybe_unused]] std::string_view utf8) -> void {}

    // ---- 无障碍动作通道 ----

    /// @brief 读屏反向操作入口。
    ///
    /// 默认实现路由到**真实事件路径**：Focus → 焦点管理器；Click/Invoke → 与
    /// `Inspector::simulate_click` 同口径的中心点 press+release 派发（不可命中则失败）。
    /// Toggle / Value / Select 语义强相关，基类不支持，须控件显式覆写。
    /// @param req 动作请求：`action` 动作位 + Value 动作携带的 `number` / `text`（由平台桥翻译而来）。
    /// @return 是否执行；false = 动作不支持（桥转平台侧「不支持」应答）。
    /// @note 定义见 `src/aurora/widget/widget.cpp`（需完整 `AccessibilityActionRequest`）。
    /// @note Side-effects: dispatches events
    virtual auto perform_accessibility_action(const AccessibilityActionRequest &req) -> bool;

    /// @brief 动态播报：请求读屏立即朗读本段文本（Live Region）。
    ///
    /// 不经语义树 diff（临时文本没有焦点或取值变化），由各桥直译平台「立即朗读」信号；
    /// 无读屏在线时为空转（事件通道无处理器）。
    /// @param text 待朗读文本（UTF-8）
    /// @note 定义见 `src/aurora/widget/widget.cpp`（需完整 `AccessibilityEvent`）。
    /// @note Side-effects: invokes accessibility event handler
    auto announce(const std::string &text) const -> void;

    /// @brief 控件级默认悬停光标（光标形状 API）。
    ///
    /// 默认空 = 无控件级声明；文本编辑控件覆写返回 `IBeam`、按钮类返回 `PointingHand`。
    /// 解析优先级：修饰链上的 `Modifier::cursor(...)` 声明**优先于**本钩子，本钩子优先于
    /// 「含 Clickable 修饰 → PointingHand」的缺省策略（解析逻辑在 `EventDispatcher` 悬停链）。
    /// @return 控件级声明的光标形状；未声明为 `nullopt`（继续走修饰链与缺省策略）。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto cursor_shape() const -> std::optional<CursorShape> { return std::nullopt; }

    /// @brief 首行文本基线相对**内容盒顶**的距离（`nullopt` = 本控件无基线概念）。
    ///
    /// 语义：内容盒顶 → 首行基线的距离，**含**控件自身内边距与垂直居中偏移（如 Button/TextInput
    /// 的 padding），**不含** `Modifier` 造成的内容盒位移——后者由容器换算到布局盒时补入
    /// （见 `widget/containers.h` 的 `container_baseline`）。
    /// 供 `CrossAxisAlignment::Baseline` 使用（见 specification/03-layout-render.md §3.8）；
    /// 默认 `nullopt`，布局器对无基线子项按 CSS 式合成基线（交叉轴底边）处理。
    /// @param ctx 构建上下文：覆写者据此解析有效字体（`Text` 走 `effective_font(font, ctx)`），
    ///             基类默认实现不使用该参数。
    /// @return 内容盒顶 → 首行基线的距离（dp）；本控件无基线概念时为 `nullopt`。
    /// @warning 返回值**不做整像素 snap**：容器按 `cross_pos = max_above - baseline` 定位后，
    ///          绘制侧 `pen_y = floor(top + ascent + 0.5)` 里的 ascent 与之相消，各子项实绘基线
    ///          像素一致（幅度不超过 1px 的取整差被 floor 吸收）；若在此提前 snap 反而会引入
    ///          0.5dp 偏置。勿"顺手"补 floor。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto baseline_distance([[maybe_unused]] const BuildContext &ctx) const
        -> std::optional<float> {
        return std::nullopt;
    }

    /// @brief 序列化自有属性到 props JSON（结构快照/工具链用）。
    /// 子类覆写时应先调用基类默认实现以保留通用属性。
    /// @param props 输出用 JSON 对象：基类写入 `width` / `height` / `show` / `overflow`，
    ///        以及非空的 `accessibility_label` / `stable_key` / `labelled_by`（未设不写键）。
    /// @note Rebuildable: yes, via from_json
    virtual auto serialize_props(Json &props) const -> void {
        props.set("width", length_to_json(width_));
        props.set("height", length_to_json(height_));
        props.set("show", Json{show()});
        props.set("overflow", Json{std::string{aurora::to_string(overflow_)}});
        // 未声明不输出：空串即「回落 Name 回退链」，写出空值会让结构快照误读为「名字已清空」。
        if (!explicit_label_.empty()) {
            props.set("accessibility_label", explicit_label_);
        }
        // 同一条「未设不写键」纪律：两键的空串语义都是「未声明」，写出空值会被误读为撤除指令。
        if (!stable_key_.empty()) {
            props.set("stable_key", stable_key_);
        }
        if (!labelled_by_.empty()) {
            props.set("labelled_by", labelled_by_);
        }
    }

    /// @brief 从 props JSON 反序列化自有属性（to_json/from_json 闭环）。
    /// 子类覆写时应先调用基类默认实现以恢复通用属性。
    /// @param props 来源 JSON：仅读取存在的键，缺失键保持当前值不变（与 `serialize_props` 的
    ///        「未设不写键」对称，故缺键读作「未声明」而非「撤除指令」）。
    virtual auto deserialize_props(const Json &props) -> void {
        if (const auto *v = props.at("width"); v != nullptr) {
            width_ = json_to_length(*v);
        }
        if (const auto *v = props.at("height"); v != nullptr) {
            height_ = json_to_length(*v);
        }
        if (const auto *v = props.at("show"); v != nullptr) {
            set_show(v->as_or<bool>(false));
        }
        detail::read_enum_prop<OverflowStrategy>(props, "overflow",
                                                 [this](OverflowStrategy v) { overflow_strategy(v); });
        if (const auto *v = props.at("accessibility_label"); v != nullptr) {
            set_accessibility_label(v->as_or<std::string>(""));
        }
        if (const auto *v = props.at("stable_key"); v != nullptr) {
            set_stable_key(v->as_or<std::string>(""));
        }
        if (const auto *v = props.at("labelled_by"); v != nullptr) {
            set_labelled_by(v->as_or<std::string>(""));
        }
    }

    /// @brief 验证当前属性值是否满足约束（debug/strict 模式下 deserialize_props 后自动调用）。
    /// @return 成功返回空 Result，失败返回含 ErrorCode 的 Error。
    /// @note Thread: main-thread only
    /// @note Side-effects: none
    [[nodiscard]] virtual auto validate_props() const -> Result<void> { return Result<void>{}; }

    /// @brief 反序列化时接纳子节点列表（Container 覆写；默认无子节点）。
    /// @param kids 待接管的子节点（右值引用；基类无子节点，故不消费也不必 move）。
    virtual auto adopt_children([[maybe_unused]] std::vector<Node> &&kids) -> void {
    }  // NOLINT(cppcoreguidelines-rvalue-reference-param-not-moved)

    /// @brief 遍历直接子节点（结构快照用；默认无子节点）。
    virtual auto for_each_child(const std::function<void(const Widget &)> & /*fn*/) const -> void {}

    /// @brief 返回直接子节点**视图**（引用，零拷贝；introspection/深度守卫用）。默认空。
    /// Container/Repeater/SingleChild 覆写以暴露真实子节点。
    /// @note 以引用返回（而非副本）：副本析构不得改变任何控件的 `layout_parent_`。
    ///       该不变量由「摘除一律走父侧 `detach_child_layout_parent`」保证（`~Node` 已不再清
    ///       父指针，见 `widget.cpp`），故按值返回除多余拷贝外是安全的；仍以引用返回是为
    ///       零拷贝，历史上 `Node::~Node` 的无条件清零曾使本接口按值返回即断链
    ///       （历史 bug：grid_rows 滚动失效）。
    /// @warning 返回的引用在树重建（子节点增删）期间可能失效，仅限单帧内只读遍历。
    /// @return 直接子节点的引用视图；基类返回静态空表（无子节点的控件）。
    [[nodiscard]] virtual auto child_nodes() const -> const std::vector<Node> & {
        // 不用 static constexpr：MSVC STL 的 constexpr 容器仅 _ITERATOR_DEBUG_LEVEL==0 可用，
        // Debug（IDL=2）下报 C2131；static const（magic static）语义等价且跨编译器安全。
        static const std::vector<Node> EMPTY;  // NOLINT
        return EMPTY;
    }

    /// @brief 返回直接子节点的**可写**视图（供容器下行清父链用）。
    ///
    /// 与 `child_nodes()` 的关系：默认实现返回本控件的可写存储（`const_cast` 掉 `child_nodes()`
    /// 的 const），故对**没有**覆写 `child_nodes()` 的控件恒为空、对覆写者与 const 版同源。
    /// 之所以不直接在 `child_nodes()` 上 `const_cast`：`child_nodes()` 的 const 是 introspection
    /// 通道的契约（`dump_tree` / `find_widget_by_path` 只读），把可写能力混进同一入口会让
    /// 「谁在改子树」不可辨识。
    ///
    /// 覆写 `child_nodes()` 的容器（`Container` / `SingleChild` 等）应**同时**覆写本函数返回
    /// 可写引用，使下行清零不必依赖 `const_cast`。
    /// @warning 返回的引用在树重建（子节点增删）期间失效；仅供容器析构 / 换子路径单次遍历。
    /// @return 直接子节点的可写引用视图；基类返回静态空表（无子节点的控件）。
    [[nodiscard]] virtual auto child_nodes_mut() -> std::vector<Node> & {
        // 理由：覆写者返回自身可变成员；未覆写者返回的就是本控件的静态空表，
        // const_cast 无副作用。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        return const_cast<std::vector<Node> &>(child_nodes());
    }

    /// @brief 读取最近一次布局得到的自身尺寸（`Widget::layout` 写回 `size_` 的读数）。
    /// @return 本控件尺寸（dp）：`show == false` 时为零盒，显式宽高意图则严格等于设定值。
    [[nodiscard]] auto size() const -> Size { return size_; }

    /// @brief 摘除一个子控件：清零它的布局父指针，使「这控件确实脱离了这一只父」可被观测。
    ///
    /// 父侧下行清零的唯一入口。**所有**让子节点离开本容器的路径（容器析构、`remove_child`、
    /// `set_children` / `adopt_children` / `set_child` 整体替换）都必须经此调用，理由：
    ///
    /// - 布局父链是脏标记上溯（`mark_needs_layout_impl` / `request_frame`）与布局 / Display List
    ///   缓存向上失效的**共同前提**（见 `widget.cpp` 的 `t_layout_parent`）。留一个已死的父
    ///   指针 = 上溯解引用悬垂；留一个「已脱离却仍挂着旧父」的指针 = 脏标记传播到不该到的子树。
    /// - 判定必须留在**父侧**：`Node` 是可共享句柄，控件析构时无从判断自己是临时句柄还是
    ///   唯一持有者（`use_count()` 对「临时副本」与「父先亡」两种情形取值相同，分不开）。
    ///   父容器明确知道「这些子节点要脱离我了」，故这里是唯一真值源。
    ///
    /// 另发一条 `AURORA_LOG_WARN`：**仅当子节点在本容器之外仍被持有**（即它脱离本容器后还要
    /// 继续活）时才发——这是消费方可观测的断链信号，用于把「控件已脱离树却仍被标脏」与「忘记
    /// 标脏」区分开。调用方 `detach_all_children_layout_parent` 会在「容器持最后一份、子节点随
    /// 本容器即刻销毁」这一正常档位上先行静默清理（见该函数），故正常树销毁不刷此告警；
    /// 真正「活在容器之外被摘走」（如 `remove_child` 后仍被外部持有）才命中。消息正文经
    /// `log_concat` 折叠拼接，类型名以独立参数给出（非 printf 占位符）。
    /// @param child 待摘除的子控件（非空，且其 `layout_parent()` 确为 `this`）。
    /// @note Side-effects: 写 `child->layout_parent_`（清零）；子控件仍存活，不触及其析构。
    /// @note Thread: main-thread only
    void detach_child_layout_parent(Widget *child) const;

    /// @brief 摘除全部直接子节点的布局父指针（父先亡那一半的悬垂防护）。
    ///
    /// 子控件被外部 `shared_ptr` 持有时，父容器析构不会连带销毁它，此时它的 `layout_parent_`
    /// 会指向已析构的父 —— 后续 `mark_needs_layout()` 沿链上溯即解引用悬垂指针。
    /// 基类析构体执行时 `this` 仍是合法 `Widget*`（派生部分已析构，但本函数只调子控件的
    /// `set_layout_parent`，不触碰 `this` 的派生状态），故可安全下行。
    ///
    /// 持有子节点的容器**必须**在其析构路径调用本函数（`~Widget` 基类版本遍历
    /// `child_nodes()`；容器子类若自行覆写析构则须在析构体首行调用），否则该容器摘除时
    /// 留悬垂父链。
    ///
    /// 告警分档：本函数按「容器是否持最后一份」区分两种情形——
    /// - `use_count()==1`（容器是唯一持有者）：子节点随本容器即刻销毁，属**正常**路径，
    ///   静默清指针、不发 WARN（否则每次正常树销毁都逐子刷屏，真断链会被噪声淹没）；
    /// - `use_count()>1`（子节点在容器之外仍被持有，脱离后还要继续活）：属**异常**断链，
    ///   逐子发 `AURORA_LOG_WARN`。
    ///
    /// 判别式与 a11y 结构事件的唯一所有权判定同口径（`Node::use_count`），且为父侧在析构时刻
    /// 即得的读数，不依赖「延迟到子控件析构再判」。指针清理两种情形都执行。
    /// @note Side-effects: 写各子控件的 `layout_parent_`（清零）；可能发 WARN。
    /// @note Thread: main-thread only
    void detach_all_children_layout_parent();

  protected:
    /// @brief 本容器对**任一**直接子节点持有的 `shared_ptr` 份数（供 `detach_all` 判唯一所有权）。
    ///
    /// `child_nodes_mut()` 对多数容器就是真实存储本身（`Container` 的 `children_`）⇒ 每子一份；
    /// 但 `SingleChild` 返回的是 `child_view_mut_`（`child_` 的拷贝副本，可能另有 `child_view_`
    /// 惰性缓存），其自身即持多份。`detach_all_children_layout_parent` 据此把
    /// `Node::use_count() <= child_owned_ref_count()` 判为「无外部持有者」（正常、静默清理），
    /// 否则判为「子节点活在容器之外」（异常、告警）。**必须**覆写持视图副本的容器，否则
    /// `use_count()` 恒大于自身份数 ⇒ 正常销毁被误报。
    /// @return 自身持有的份数（≥1）。
    [[nodiscard]] virtual auto child_owned_ref_count() const -> long;

    /// @brief 子类实现：在给定约束下返回自身尺寸（可写入子节点 bounds）。
    /// @param c 父容器下发的尺寸约束（min/max，dp）；本控件的测量必须落在其范围内。
    /// @param ctx 构建上下文：本次布局 pass 的环境读数（主题 / locale 等，见 `build_context.h`）。
    /// @return 本控件在该约束下测得的尺寸（由 `Widget::layout` 写回 `size_`）。
    /// @note Side-effects: mutates layout
    virtual auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size = 0;
    /// @brief 子类实现：在 bounds 内绘制自身内容。
    /// @param p 目标画笔（本帧的离屏 / 直绘 Painter，裁剪状态由其自带）。
    /// @param bounds 本控件内容盒（全局逻辑 dp 坐标，原点即内容左上角）。
    /// @param ctx 构建上下文：本次绘制 pass 的环境读数（主题 / locale 等）。
    /// @note Side-effects: paints
    virtual auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void = 0;
    /// @brief 子类实现：命中测试（不含 modifier 拦截，已在外层处理）。
    /// @param local 待测点（本控件本地坐标，已减去 bounds 原点）。
    /// @param bounds 本控件盒（全局逻辑 dp 坐标），供派生类换算子节点局部坐标。
    /// @param ctx 构建上下文：本次命中测试的环境读数。
    /// @return 命中的后代控件指针；基类默认无人命中 → nullptr（叶控件即「命中自身」由外层判定）。
    /// @note Side-effects: pure
    virtual auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext &ctx) -> Widget * {
        (void)local;
        (void)bounds;
        (void)ctx;
        return nullptr;
    }
    /// @brief 子类实现：返回本 widget 子树内命中的后代链（不含自身）。
    /// 默认无后代（叶控件）；容器/单子控件覆写以递归下降。命中链由 `hit_test_chain` 组装。
    /// @param local 待测点（本控件本地坐标，已减去 bounds 原点）。
    /// @param bounds 本控件盒（全局逻辑 dp 坐标），供派生类换算子节点全局 origin。
    /// @param ctx 构建上下文：本次命中链组装 pass 的环境读数。
    /// @return 命中的后代节点链（root→target 顺序）；无命中则为空。
    virtual auto on_hit_test_chain(const Point &local, const Rect &bounds, const BuildContext &ctx)
        -> std::vector<HitNode> {
        (void)local;
        (void)bounds;
        (void)ctx;
        return {};
    }
    /// @brief 子类可覆写：判定「本节点的**后代**子树是否申报覆盖了此局部点」（不含节点自身）。
    ///
    /// 是 `covers_extra_hit_box` 聚合语义的**递归下降段**，与 `on_hit_test_chain` 同构：
    /// 默认实现遍历 `child_nodes()`，按每个子节点的 `bounds().origin` 把点折算到子节点本地坐标，
    /// 递归问该子节点的 `covers_extra_hit_box`。节点自身的追加盒由调用方先问
    /// `covers_own_extra_hit_box`，故本入口只管后代。
    ///
    /// **覆写场景（两类）**：
    /// ① 子节点来源不是 `child_nodes()` 或坐标系与布局盒不一致时——`LazyList` / `GridView` 的子项
    ///    在 `live_` 表里（虚拟化，非 `children_`），须自行遍历；`Popup` 按 `anchor_` 全局映射，
    ///    覆写为恒 `false`（它是「正面范式」，在自己的 `on_hit_test_chain` 里重映射下降，
    ///    不经祖先开闸）。
    /// ② **带视口裁剪的容器必须覆写并加视口钳位**（`Scroll` / `LazyList` / `GridView`）：
    ///    否则被裁出视口的子孙会照样申报追加盒，一个肉眼不可见的区域变得可点。
    ///
    /// 覆写时必须与本控件 `on_hit_test_chain` 的下降口径**逐字同构**（同一套钳位与坐标换算），
    /// 否则出现「闸认、自身不认」的分叉。
    ///
    /// @param local 待测点（本控件本地坐标，已减去自身 origin）。
    /// @param ctx 构建上下文。
    /// @param ancestor_offset 本控件原点在视口坐标系中的 y（祖先下降时逐层累加；
    ///        缺省零表示调用方不知全局位置，覆写体须按纯本地几何判定）。
    /// @return 后代子树中任一节点申报覆盖此点为 true；否则 false。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto covers_descendant_extra_hit_box(const Point &local, const BuildContext &ctx,
                                                               const Point &ancestor_offset) const -> bool;

    /// @brief 子类可覆写：本控件子树是否**可能**申报追加命中盒（`may_declare_extra_hit_box` 的虚实现段）。
    ///
    /// 缺省 `true`（保守：不覆写者行为逐位不变）。覆写分两类，语义见 public 入口的说明：
    /// - `LeafWidget` 返回 `false`——叶控件无子树；
    /// - `Container` / `SingleChild` 返回「任一直接子节点可能申报」的聚合，让不含申报型后代的
    ///   普通容器整段跳过聚合下降。
    ///
    /// ⚠️ 返回 `false` 是断言而非常规优化开关：凡覆写 `extra_hit_box` 的类都必须返回 `true`，
    /// 否则覆盖区会静默不可点。
    ///
    /// @return 本控件或子树可能申报追加盒为 `true`。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto may_declare_extra_hit_box_at() const -> bool { return true; }

    /// @brief 子类可覆写：判定本地坐标点是否落在**坐标系被重映射的子树内容**上。
    ///
    /// 由 public 转发入口 `covers_remapped_descendant` 调用（后者是容器下降闸唯一能问到的入口）。
    /// 缺省返回 `false`，即「本控件没有坐标系重映射的可达区」——绝大多数控件的情形，
    /// 故既有判定逐位不变。
    ///
    /// **与 `covers_descendant_extra_hit_box` 的分工**（两者同族，语义不同、不可互相代偿）：
    /// - `covers_descendant_extra_hit_box` 问「后代申报的**追加命中盒**（本地坐标）是否覆盖此点」，
    ///   偏移由 `ancestor_offset` 逐层累加给出（该形参语义是「本控件原点的视口 y」）；
    /// - 本入口问「子树的**内容被摆在别处**时该点是否落在那片内容上」。⚠️ 本入口的 `self_origin`
    ///   语义与上面**不同**：它是本控件的**完整全局原点（x 与 y）**，因为换算到内容坐标系需要 x。
    ///
    /// 仅「内容坐标系与布局盒不一致」的宿主需要覆写——`Popup` 按 `anchor_`（**全局**坐标）绘制与
    /// 命中其内容，而它占零尺寸盒，基类两道闸对它恒判假。覆写体必须与本控件 `on_hit_test_chain`
    /// 下传给子树的内容盒**逐字同构**，否则出现「画得出点不到」或反向分叉。
    ///
    /// @param local 待测点（本控件本地坐标，已减去自身 origin）。
    /// @param ctx 构建上下文。
    /// @param self_origin 本控件的**全局原点**（x 与 y）。
    /// @return 该点落在被重映射的子树内容上为 true；否则 false。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto covers_remapped_descendant_at(const Point &local, const BuildContext &ctx,
                                                             const Point &self_origin) const -> bool {
        (void)local;
        (void)ctx;
        (void)self_origin;
        return false;
    }

    /// @brief 子类可覆写：本控件是否在**自身布局盒之外**绘制内容（覆盖绘制 / 坐标系重映射）。
    ///
    /// 由 public 转发入口 `paints_outside_layout_box` 调用（后者是 `Container::on_paint` 的遮挡
    /// 剔除闸唯一能问到的入口）。缺省返回 `false`，即「只在自身布局盒内绘制」——绝大多数控件的
    /// 情形，既有行为逐位不变。
    ///
    /// 存在的理由：`Container::on_paint` 的遮挡剔除闸按「子节点全局盒与裁剪区无交集就整棵跳过」
    /// 判定，而覆盖绘制型控件的内容画在布局盒之外，其布局盒可能与裁剪区**完全无交集**
    /// （`Popup` 在常规流中占零尺寸盒，`Rect::intersects` 是严格比较 ⇒ 恒假）⇒ 不放行则它整棵
    /// 画不出来，且**失败完全静默**（不抛错、不告警）。
    ///
    /// ⚠️ 与 `covers_remapped_descendant_at` **必须同改**：本入口管绘制侧放行、后者管命中侧放行。
    ///
    /// @return 在自身布局盒之外绘制内容为 true。
    /// @note Side-effects: pure
    [[nodiscard]] virtual auto paints_outside_layout_box_at() const -> bool { return false; }

    /// @brief 内容自然高度（OverflowStrategy::Scroll 用）：滚轮夹取上限 = 内容高 − 视口高。
    /// 默认取自身尺寸（叶控件无溢出内容 → 不可滚）；容器覆写为子节点 bounds 的最大 bottom。
    /// @return 内容自然高度（dp）；基类返回自身 `size_.height`。
    [[nodiscard]] virtual auto scroll_content_height() const -> float { return size_.height; }

    /// @brief 子类可覆写：本控件作为「滚动偏移坐标系宿主」时，其子节点几何相对**视口原点**的平移量。
    ///
    /// `window_bounds()` 沿布局父链上溯累加时，每途经一个滚动宿主就要问一次本入口，以把该宿主的
    /// 滚动偏移从子节点盒里扣掉——否则滚动容器内的后代会带着一个滚动量返回窗口盒。
    ///
    /// 缺省返回零偏移，即「本控件的子节点盒就是相对视口原点的盒」，这是**绝大多数控件**的情形：
    /// 普通容器的 `bounds.origin` 已是父级内容区全局原点，累加即得；`LazyList` / `LazyRow` /
    /// `GridView` 的偏移已参与子布局（子 bounds 直接写视口坐标），同样无需扣减。
    /// 仅 `Scroll` 需覆写——它的内容子节点 bounds 是**内容坐标**（不含偏移，见 `scroll.h`
    /// 的「几何与命中契约」）。
    ///
    /// @param out 输出平移量（引用，就地写入）；缺省实现置零。
    /// @note Side-effects: writes `out`
    virtual auto scroll_content_offset(const Point & /*child_origin*/, Point &out) const -> void {
        out = Point{.x = 0.0F, .y = 0.0F};
    }

    /// @brief 子类可覆写：本控件作为「坐标系重映射宿主」时，其子树的窗口盒基准被重映射到哪个绝对坐标。
    ///
    /// `window_bounds()` 沿布局父链上溯时，每层先问一次本入口：返回非空值 `O` 表示
    /// 「本控件子树内任一后代 `W` 的窗口盒原点 = `O` + `W` 相对本控件内容盒原点的偏移」，
    /// 累加量以 `O` **替换**、上溯到此**终止**；返回 `std::nullopt`（缺省）表示子树沿父链正常递推。
    ///
    /// 与 `scroll_content_offset` 的分工：后者是**加性**修正（从子节点盒里扣掉一个滚动量，
    /// 基准仍是父链递推结果）；本入口是**替换性**重映射（基准本身被换掉，故其上祖先链一律不参与）。
    /// 两者语义不可互相代偿，故设两个入口。
    ///
    /// 缺省返回 `std::nullopt`，这是**绝大多数控件**的情形：普通容器的 `bounds.origin` 已是父级
    /// 内容区全局原点，递推即得。仅覆盖绘制 / 坐标系与布局盒不一致的宿主需要覆写——`Popup` 按
    /// `anchor_`（**全局**坐标）绘制与命中其内容，`on_paint` / `on_hit_test_chain` 全程不参与
    /// `Popup` 自身在树中的位置，故只有它给出替换性基准（见 `popup.h` 的「几何与命中契约」）。
    ///
    /// ⚠️ 覆写体必须与本控件 `on_paint` / `on_hit_test_chain` 下传给子树的盒**同源**：返回的坐标
    /// 就是那两条路径实际使用的子树基准原点，另算一份必然与派发链分叉。
    ///
    /// @return 子树的窗口盒基准绝对坐标；不重映射（绝大多数控件）时为 `std::nullopt`。
    [[nodiscard]] virtual auto child_content_origin() const -> std::optional<Point> { return std::nullopt; }

    /// @brief 子类可覆写：挂载时额外逻辑（默认递归挂载在 Container 中处理）。
    /// @param ctx 挂载上下文；基类默认实现不消费（覆写者用它的 environment / 层级信息）。
    virtual auto on_mount(const BuildContext &ctx) -> void { (void)ctx; }

    /// @brief 子类可覆写：卸载时额外逻辑，与 `on_mount` 对称（默认无动作）。
    ///
    /// 拿到的 `ctx` 是**当初挂载的那一份**（基类按挂载期记录回传），因此重挂场景下这里读到的仍是旧
    /// 宿主的环境，而不是新宿主的。释放挂载期启动的资源（定时器句柄、额外订阅、缓存的环境指针）写在此处。
    /// 需要递归子树卸载的容器（`Container` / `SingleChild` / `TabBar` 等）各自覆写，与它们覆写
    /// `on_mount` 的位置一一对应。
    ///
    /// @param ctx 本控件挂载时记录的那份上下文。
    virtual auto on_unmount(const BuildContext &ctx) -> void { (void)ctx; }

    /// @brief 登记「本控件在运行期追加了子树，待补挂」——由持有子项的控件在追加后调用。
    ///
    /// 补挂本身**不在这里**发生：追加那一刻父侧未必拿得到 `BuildContext`（这正是 `add_overlay` /
    /// `add_tab` 过去漏挂的原因）。这里只置位，真正的 `mount(ctx)` 由 `Widget::layout` 入口在下次布局时
    /// 调 `flush_pending_mounts` 完成——与 `LayoutBuilder` / `LazyList` 「父侧持有 `on_layout` 的那份 ctx，
    /// 新增子树即时挂载」的既有时机同一条。
    auto note_pending_mount() -> void { pending_mount_flush_ = true; }

    /// @brief 消费待补挂子树：以本次布局的 ctx 把新增子树挂上（`Widget::layout` 入口调用）。
    ///
    /// 缺省无动作——只有真正持有多份子项并在运行期追加的控件才覆写（`Container` / `TabBar`）。覆写体
    /// 应遍历自己持有的子项逐个 `mount(ctx)`：已挂载且同宿主的子项由 `mount` 自身的幂等判据跳过。
    /// @param ctx 本次布局的构建上下文。
    virtual auto flush_pending_mounts(const BuildContext &ctx) -> void { (void)ctx; }

    /// @brief 驱动手势计时（长按阈值检测 + Tooltip 延迟检测）。默认处理本 widget 修饰链中的 LongPress/Tooltip；
    /// 容器类覆写以递归子树。由公开入口 `tick` 委派调用。
    /// @param now 本帧的单调时钟时刻，用于长按阈值与 Tooltip 延迟的计时基准。
    virtual auto tick_gestures(std::chrono::steady_clock::time_point now) -> void {
        modifier().tick_long_press(now);  // 长按阈值计时：修饰链自持按下时刻，到点即触发长按回调
        modifier().tick_tooltip(now);  // Tooltip 计时：悬停持续到延迟到点才出提示
    }

    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    /// @brief 本 widget 修饰链是否含需每帧计时的手势（LongPress/Tooltip 等）；`tick` 据此短路。
    bool needs_gesture_tick_ = false;
    /// @brief 最近一次布局得到的自身尺寸（`size()` 的存储；`show == false` 时为零盒）。
    Size size_;
    /// @brief 布局脏标记：由 `mark_needs_layout_impl` 置位，供断点/调试指认本控件的重排请求。
    bool needs_layout_ = false;
    /// @brief 本控件是否至少完成过一次**成功测量**（`Widget::layout` 量出 `size_` 后置位）。
    ///
    /// 供 `window_bounds()` 区分「从未布局过」与「布局过但尺寸为零」：后者是合法几何（无内容控件、
    /// 纯布局单测里的探针桩），前者没有可上报的窗口盒。**不能用 `size_` 是否为零来判**——零尺寸
    /// 控件同样有确定的位置。
    /// @note 非几何字段（不缓存任何盒），故不违反「`Widget` 上不存在任何几何字段」。
    bool has_measured_ = false;
    /// @brief 绘制脏标记：由 `mark_needs_paint_impl` 置位；帧调度本身不读此位（重绘由 `request_frame` 驱动）。
    bool needs_paint_ = false;
    // NOLINTEND(*-non-private-member-variables-in-classes)

    // ---- why_trace 热路径埋点（AURORA_ENABLE_DEBUG）----
    /// @brief 尺寸意图（`width` / `height`）变更的脏标记。
    ///
    /// 与 `mark_needs_layout` 的关键差别：尺寸意图是本控件**向父侧申报**的尺寸，其值一变，
    /// 父分给本控件的盒随之改变，故**无论本控件是否 relayout boundary 都必须让父侧重排**。
    /// 定尺寸控件天然满足 `is_relayout_boundary()`（尺寸不依赖子节点，`is_relayout_boundary()`
    /// 对非 `WrapContent` 轴返回 true），若沿用其短路，本控件只在局部重排里刷新自身 `size_`，
    /// 而父侧 Node 几何停留旧值——`window_bounds()` 读到的是过期盒（原生子视图几何据此下发
    /// 即不跟随父侧新盒）。
    auto mark_size_intent_changed() -> void {
        needs_layout_ = true;
        layout_cache_valid_ = false;
#ifdef AURORA_ENABLE_DEBUG
        debug::detail::record_dirty(debug::DirtyKind::Layout, type_name(), debug::current_debug_frame(), false);
#endif
        // 尺寸意图必须穿透自身 boundary 的短路：从父侧起置位并上溯到第一个 boundary（含）。
        // 只走一遍祖先链：旧写法先 `mark_needs_layout()` 再从父侧二次传播，父链被重扫两遍、
        // `invalidate_display_list_up` 与 `request_frame` 也各发两次。
        Widget *origin = layout_parent_;
        invalidate_layout_ancestors(/*propagate_needs=*/true);
        // 失效自本控件覆盖到根（一次即可）；发帧以父侧为 origin——子树脏汇聚点看到的是
        // 「父的重排」，与尺寸意图改变的是父分给本控件的盒这一事实一致。
        invalidate_display_list_up();
        if (origin != nullptr) {
            if (on_dirty) {
                on_dirty(true);  // 本控件自身的观察回调（单测/自定义驱动）仍需看到这次脏
            }
            origin->request_frame(true);
        } else {
            request_frame(true);
        }
    }
    /// @brief 沿布局父链失效祖先的布局缓存（**一路到根**），并按需置 `needs_layout_`。
    ///
    /// 缓存失效必须到根：整树重排入口（`Window::run_layout` 的整树分支）靠「布局缓存有效 ⇒
    /// 该子树无脏」短路下探，任何一级祖先留着旧缓存，这次重排就在那里被截断，本控件的
    /// `on_layout` 整帧不执行；同一帧里已登记的 `dirty_boundaries_` 随后被 `clear()`，
    /// 请求彻底丢失（表现：数据已变、界面要等下一次无关交互才刷新）。
    /// 置 `needs_layout_` 仍只到第一个重排边界为止——局部重排分支只按该位定位脏子树，
    /// 边界以上是否重排由整树入口的缓存决定，不必重复置位。
    /// @param propagate_needs 是否把 `needs_layout_` 向上置到第一个边界；边界自身标脏时为 false。
    auto invalidate_layout_ancestors(bool propagate_needs) -> void {
        bool stop_needs = !propagate_needs;
        for (Widget *p = layout_parent_; p != nullptr; p = p->layout_parent_) {
            p->layout_cache_valid_ = false;
            if (!stop_needs) {
                p->needs_layout_ = true;
#ifdef AURORA_ENABLE_DEBUG
                debug::detail::record_dirty(debug::DirtyKind::Layout, p->type_name(), debug::current_debug_frame(),
                                            true);
#endif
                if (p->is_relayout_boundary()) {
                    stop_needs = true;
                }
            }
        }
    }
    /// @brief 布局脏标记的实现体：公开入口 `mark_needs_layout` 委托至此。
    ///        置位后沿布局父链上溯失效祖先布局缓存，并请求一次重排帧。
    /// @param propagated 传播点显式传 true，使 `why_trace` 能区分「业务/状态直接触发的根因」
    ///        与「引擎沿父链自动冒泡的传播」；直接调用为 false。
    auto mark_needs_layout_impl([[maybe_unused]] bool propagated) -> void {
        needs_layout_ = true;
        layout_cache_valid_ = false;
        // 沿布局父链**一次**上溯：`needs_layout_` 置到第一个重排边界为止（局部重排据此定位脏子树），
        // 布局缓存失效则一路到根（见 `invalidate_layout_ancestors`）。
        // 旧写法是逐层递归，每层回程再各自 `request_frame` 走到根 —— 深度 d 的树上单次标脏即
        // O(d²) 次虚调用与脏回调；动画/状态每帧多次标脏时是主要胶水开销。
        invalidate_layout_ancestors(/*propagate_needs=*/!is_relayout_boundary());
        // 缓存失效与发帧请求各只需一次：两者本就沿父链自本控件走到根（见各自实现），
        // 逐层重复调用是同一批祖先上的幂等重扫。
        invalidate_display_list_up();
        request_frame(true);
#ifdef AURORA_ENABLE_DEBUG
        debug::detail::record_dirty(debug::DirtyKind::Layout, type_name(), debug::current_debug_frame(), propagated);
#endif
    }
    /// @brief 绘制脏标记的实现体：公开入口 `mark_needs_paint` 委托至此。
    ///        置位后向上失效 Display List 缓存，并请求一次重绘帧。
    /// @param propagated 传播点显式传 true（沿父链自动冒泡），直接调用为 false；口径同
    ///        `mark_needs_layout_impl`。
    auto mark_needs_paint_impl([[maybe_unused]] bool propagated) -> void {
        needs_paint_ = true;
        invalidate_display_list_up();
        request_frame(false);
#ifdef AURORA_ENABLE_DEBUG
        debug::detail::record_dirty(debug::DirtyKind::Paint, type_name(), debug::current_debug_frame(), propagated);
#endif
    }

    // ---- 布局缓存 ----
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    /// @brief 布局缓存有效位：true 表示 `cached_size_` 对应 `cached_constraints_`，约束未变时可复用。
    bool layout_cache_valid_ = false;
    Constraints cached_constraints_{};  ///< 上一次成功布局时的输入约束（缓存键）
    Size cached_size_{};  ///< 上一次成功布局得到的尺寸
    Widget *layout_parent_ = nullptr;  ///< 布局父节点（容器在布局入口设置）
    /// @brief 「本控件在父侧 `child_nodes()` 中的下标」的可校验缓存（`window_bounds()` 专用）。
    ///
    /// 上溯链每层都要在父侧子表里找回自己；命中先用「下标未越界 + 该槽仍是本控件」的地址比对
    /// 校验，失配才退回线性扫描并回写。有效性靠指针比对而非失效通知，父容器增删兄弟无需知情；
    /// `static_cast<std::size_t>(-1)` 表示尚未查询过。
    mutable std::size_t sibling_index_hint_ = static_cast<std::size_t>(-1);
    /// @brief 本控件是否持有在途系统拖出会话（`begin_system_drag()` 发起成功即置位）。
    ///
    /// 析构即取消（见 `~Widget`）：异步会话跨越多个帧，控件可能在会话期间被移除，不取消则
    /// OS 侧仍会回调 `DragOffer::provide` 访问已销毁的控件状态。终态回调投递时清零，避免
    /// 控件销毁后误取消其它控件发起的新会话。
    bool drag_session_active_ = false;
    /// @brief 在途拖出会话的存活令牌（`begin_system_drag()` 创建，终态回调捕获）。
    ///
    /// 栈 / 成员对象轨的第二道判活：终结回调经帧循环排空投递，而 `system_drag::cancel()`
    /// 只**登记**终态、投递发生在之后的 `pump_reads()`——控件若在两次之间析构，回调里捕获的
    /// 裸指针即成悬垂指针。析构先把令牌置 false，回调据此跳过派发（`shared_ptr` 持有轨另由
    /// `weak_from_this()` 守卫，见 `begin_system_drag()` 的双轨判活）。
    std::shared_ptr<bool> drag_session_alive_;
    bool is_relayout_boundary_ = false;  ///< 显式重排边界声明（见 is_relayout_boundary）
    bool mounted_ = false;  ///< 是否已挂载（`mount` 幂等的第一道判；换宿主重挂由 `mount_ctx_` 的宿主身份区分）
    /// @brief 挂载期记录的上下文：既是 `unmount()` 回传给 `on_unmount` 的那一份，也承载宿主身份。
    ///
    /// 只在 `mount` 成功时写入。⚠️ 其中 `env` 指向当时的注入环境：正常路径下宿主先于控件存活，
    /// 但若宿主已销毁而控件仍被外部持有，此时再 `unmount()`，`on_unmount` 里读 `env` 是悬垂访问
    /// ——故 `on_unmount` 的实现只应读「与宿主存活解耦」的状态（自己的定时器句柄、订阅、缓存指针）。
    BuildContext mount_ctx_{};
    bool pending_mount_flush_ = false;  ///< 运行期追加了子树、待下次布局补挂（见 note_pending_mount）
    bool pressed_ = false;  ///< 指针是否在本控件上按下（用于识别一次完整点击）
    bool hover_ = false;  ///< 指针是否悬停在本控件上（EventDispatcher 命中链 diff 维护）
    bool click_pending_ = false;  ///< 本次按下后待触发点击（松开且未达长按/拖拽阈值时触发）
    bool drag_moved_ = false;  ///< 本次按下后是否发生超过阈值的移动（用于抑制点击）
    Point press_pos_{.x = 0.0F, .y = 0.0F};  ///< 本次按下的绝对坐标（拖拽位移基准）
    Point last_drag_pos_{.x = 0.0F, .y = 0.0F};  ///< 上次 Move 的绝对坐标（计算拖拽增量）

    Length width_;  ///< 显式宽度意图（默认 WrapContent）
    Length height_;  ///< 显式高度意图（默认 WrapContent）
    ReadOnlyState<Modifier> modifier_source_;  ///< 已安装的修饰链来源（构建期配置装入后唯一生效）
    ReadOnlyState<bool> show_source_{true};  ///< 已安装的可见性来源（默认可见）
    OverflowStrategy overflow_ = OverflowStrategy::Visible;  ///< 溢出策略（默认 Visible）
    /// @brief 滚动视口内核：OverflowStrategy::Scroll 的 offset/step 状态与夹取数学，
    ///        与 Scroll 组件共享同一约定（见 scroll_viewport.h）。
    ScrollViewport scroll_viewport_{};

    /// @brief 最近一次绘制遍历写入的全局盒，充当方向键焦点导航（`FocusManager::move_focus`）的几何基准。
    ///
    /// 与 `paint_bounds_` 同源同值：二者都在 `Widget::paint` 入口按传入的绝对盒写入。之所以不放在
    /// 布局期，是因为布局只确定自身尺寸、位置由父节点写 `Node::bounds_`（见 `Widget::layout`），
    /// 布局调用链上拿不到控件自身的绝对盒。
    /// @note 离屏缓冲（如 `Scroll` 内容）内的后代处于**内容坐标系**，其盒不等于屏幕坐标——同一视口
    ///       内的相对几何仍成立，跨视口比较不精确（此限制与 `paint_bounds_` 相同）。
    ///       需要窗口逻辑 dp 绝对盒时用 `window_bounds()`（本成员不承诺窗口坐标）。
    Rect focus_bounds_;

    /// @brief 最近一次 paint **实际收到**的盒，`dirty_bounds()` 的基准盒，使
    ///        `Window::present_root` 的脏区裁剪绘制（push_clip）命中正确区域，避免整帧重绘。
    ///
    /// ⚠️ 坐标系随祖先的离屏缓冲录制方式而变，**不是恒定的窗口坐标**（`Scroll` 内容后代为
    /// 缓冲坐标、原点含 `-buffer_origin_y_`）；需要窗口绝对盒时用 `window_bounds()`。
    /// 另：本成员是绘制期写入，DL 缓存命中的帧上不会被刷新（带缓存缺口）。
    Rect paint_bounds_{};

    /// @brief 上一帧是否画过统一焦点环（即是否在自身盒外留下了像素）。
    ///
    /// 与 `is_focused_` 一起决定 `dirty_bounds()` 是否按外扩盒标脏：获焦帧需要外扩才能让环落在
    /// 脏区裁剪之内，失焦帧则要靠外扩把上一帧的环像素重绘掉（否则残留成「盒外一圈环色」）。
    bool painted_focus_ring_ = false;

    // ---- 统一焦点环几何（绘制与脏区外扩共用这一份常量，见 Widget::paint_content）----
    static constexpr float AURORA_FOCUS_RING_GAP = 2.0F;  ///< 环间距令牌的默认值（dp），也是两枚外扩缓存的初值
    static constexpr float AURORA_FOCUS_RING_THICKNESS = 2.0F;  ///< 环宽令牌的默认值（dp），也是两枚外扩缓存的初值
    static constexpr float AURORA_FOCUS_RING_RADIUS = 4.0F;  ///< 环圆角（dp）：本批不新增圆角令牌，仍取常量

    /// @brief 最近一次画环实际使用的外扩距离（dp）；初值 2 + 2 = 4，与改动前常量逐位相同。
    float focus_ring_out_last_ = AURORA_FOCUS_RING_GAP + AURORA_FOCUS_RING_THICKNESS;
    /// @brief 上上次画环使用的外扩距离（dp）；换主题那帧的脏区取两帧并集，见 `dirty_bounds()`。
    float focus_ring_out_previous_ = AURORA_FOCUS_RING_GAP + AURORA_FOCUS_RING_THICKNESS;

#ifdef AURORA_ENABLE_DEBUG
    /// @brief 调试叠层（repaint_highlight）用：本控件最近一次实际重绘（render_into 入口）所在的
    ///        调试帧序号。值为 `aurora::debug::current_debug_frame()`；与当前帧相等即代表本帧重绘。
    std::uint64_t debug_paint_frame_ = 0;
#endif

    // NOLINTEND(*-non-private-member-variables-in-classes)

  public:
    /// @brief 覆盖焦点导航几何盒（测试 seam）：直接构造、未经绘制遍历的控件用它给出手工盒。
    ///        生产路径由 `Widget::paint` 每次绘制按真实绝对盒写入，调用方无需设置。
    /// @param r 手工指定的焦点盒（绝对窗口逻辑 dp 坐标），直接覆盖 `focus_bounds_`。
    auto set_focus_bounds(const Rect &r) -> void { focus_bounds_ = r; }
    /// @brief 读取焦点导航几何盒（最近一次绘制写入的盒；从未绘制过则为零盒）。
    /// @return `focus_bounds_` 的值拷贝。
    /// @warning 与 `paint_bounds()` 同限制：该盒坐标系随祖先的离屏缓冲录制方式而变，**不是恒定的
    ///          窗口坐标**（`Scroll` 内容后代为缓冲坐标），且绘制期写入、在 DL 缓存命中的帧上不刷新。
    ///          需要窗口绝对盒时用 `window_bounds()`。
    [[nodiscard]] auto focus_bounds() const -> Rect { return focus_bounds_; }

    /// @brief 读取最近一次 paint **实际收到**的盒。
    ///
    /// @return `paint_bounds_` 的值拷贝；从未绘制过则为默认零盒。
    ///
    /// @warning 该盒的坐标系**随祖先的离屏缓冲录制方式而变**，不是恒定的窗口坐标：
    ///          - 普通子树：窗口逻辑 dp 绝对盒（`Widget::paint` 的 `bounds` 入参即窗口坐标）。
    ///          - 离屏缓冲内的子树（`Scroll` 的内容）：**缓冲坐标**，其原点含 `-buffer_origin_y_`
    ///            （见 `widget/scroll.h` 的「几何与命中契约」）。故 `Scroll` 内容后代的本读数
    ///            与其在屏幕上的实际位置差一个缓冲锚点。
    ///          - 其它覆盖绘制 / 离屏合成的控件（`Popup` 按 `anchor_`、非恒等 matrix 的 Transform）
    ///            同样可能不是窗口坐标。
    ///          **需要「控件 → 窗口逻辑 dp 绝对盒」的事后查询时，一律改用 `window_bounds()`。**
    ///
    /// @note 标脏请用 `dirty_bounds()`：本盒只含控件自身，画在盒外的装饰（基类统一焦点环）不在其中。
    /// @note 本读数是**绘制期写入**，在显示列表缓存命中的帧上 `Widget::paint` 会提前返回而不刷新它
    ///       （见 `Widget::paint` 的缓存命中分支），故它带有缓存缺口，不适合作为精确几何的基准。
    [[nodiscard]] auto paint_bounds() const -> Rect { return paint_bounds_; }

    /// @brief 事后查询本控件的**窗口逻辑 dp 绝对盒**（与 `MouseEvent::position` 同一坐标空间）。
    ///
    /// 这是公共面上「控件 → 窗口绝对盒」的唯一入口：沿 `layout_parent()` 链自叶向根累加每层
    /// `Node::bounds().origin` 与 Modifier 的内容盒平移（复用绘制/命中链同一份
    /// `Modifier::TransformInfo::translation`，见 `content_origin`），并逐段扣掉滚动祖先的
    /// 滚动偏移，使读数与派发链同源——同一控件、同一帧、同一坐标空间。
    ///
    /// 两类宿主修正各走一个钩子，口径不可互换：**加性**修正由 `scroll_content_offset` 承载
    /// （`Scroll` 把内容写在内容坐标系，扣掉滚动量，基准仍是父链递推结果）；**替换性**重映射由
    /// `child_content_origin` 承载（`Popup` 按 `anchor_` 把内容摆在全局坐标，其上祖先链不参与，
    /// 故以该坐标替换累计量并终止上溯）。
    ///
    /// @return 有有效窗口盒时为该盒；以下情形返回 `std::nullopt`：
    ///         - 本控件 `show == false`（布局期尺寸被夹成零盒，无有效几何）；
    ///         - 本控件从未布局过（`size()` 为零盒）；
    ///         - 不在任何已布局的树内（`layout_parent()` 为空）且自身无根盒。
    ///         取空值而非零盒，是为了让调用方能区分「查不到有效窗口盒」与「盒恰好在窗口原点」
    ///         ——否则空盒会被「非空即采用」的几何判据（如语义树的绘制盒回退）当成有效几何。
    ///
    /// @note 与 `paint_bounds()` 的区别：后者是绘制期写入、坐标系随祖先缓冲方式而变（见其
    ///       `@warning`）；本入口是**查询时现算**、恒为窗口坐标，且不依赖绘制是否发生过。
    /// @note 代价：O(树深 × 每层子节点数) 的上溯查找，且每层需重算该层的 Modifier 变换。
    ///       故本入口面向平台桥 / 无障碍 / 调试观测这类**低频事后查询**，不得引入每帧绘制路径。
    /// @note 语义与 `Node::bounds_` 是几何权威这一既有约定一致（见 `04-widget.md` §3.6）：
    ///       `Widget` 自身不持有几何缓存，本入口亦不缓存结果。
    [[nodiscard]] auto window_bounds() const -> std::optional<Rect>;

    /// @brief 读取本控件本次标脏应覆盖的绝对（窗口逻辑 dp）盒 = 自身绘制盒 ∪ 画在盒外的装饰。
    ///
    /// 基类统一焦点环画在自身盒**外** `inset + width` 处（两枚值来自 `ControlMetrics`，由
    /// `Widget::paint_content` 在绘制期读取后缓存），而 `paint_bounds()` 只含自身盒：只按自身盒标脏
    /// 会使环带落在脏区裁剪之外——获焦那帧环画不上屏，失焦那帧上一帧的环残留成「盒外一圈环色」。
    /// 换主题那帧取「上上帧缓存的外扩、最近一帧绘制所用外扩」的并集：环宽由小变大时只按旧值标脏
    /// 会裁掉新增环带，由大变小时同理要把旧环带擦掉。窗口脏区收集与 `Scroll` 离屏缓冲两处读取方
    /// 都调本入口，天然同源，不得只改一处。
    /// @return 本帧要画环（`focus_ring_shown()`）或上一帧画过环时，为 `paint_bounds()` 四边各外扩
    ///         两帧环带宽并集的盒；其余情况与 `paint_bounds()` 逐位相同。
    /// @note 覆盖绘制落在布局盒外的控件（如 `Dropdown` 的展开面板）须覆写本入口，
    ///       并入当前覆盖区与上一帧已画覆盖区（收起首帧用于擦除残留）。
    [[nodiscard]] virtual auto dirty_bounds() const -> Rect {
        const Rect box = paint_bounds_;
        if (!focus_ring_shown() && !painted_focus_ring_) {
            return box;
        }
        const float out = std::max(focus_ring_out_previous_, focus_ring_out_last_);
        return Rect{.origin = Point{.x = box.origin.x - out, .y = box.origin.y - out},
                    .size = Size{.width = box.size.width + (2.0F * out), .height = box.size.height + (2.0F * out)}};
    }

#ifdef AURORA_ENABLE_DEBUG
    /// @brief 读取最近一次实际重绘所在的调试帧序号（repaint_highlight 用）。
    ///        Release 构建不暴露此成员（见 `debug_paint_frame_`）。
    /// @return 本控件最近一次进入 `render_into`（真重绘，非 DL 回放）时的 `current_debug_frame()` 值。
    [[nodiscard]] auto debug_paint_frame() const -> std::uint64_t { return debug_paint_frame_; }
#endif

  protected:
    /// @brief 重新采集并重建本控件的响应式订阅。
    ///
    /// 供「挂载后换源」的入口调用：控件把某个展示属性的句柄换成另一来源后，
    /// 旧订阅仍固定旧来源，必须重建一次才对新来源生效。未挂载时为空操作
    /// （下次 `mount` 会重新采集）。
    auto resubscribe_signals() -> void {
        if (!mounted_) {
            return;
        }
        signal_subscriptions_.clear();
        wire_signals();
    }

    /// @brief 被跟踪信号变化时的标脏口径：默认标脏本控件（布局 + 绘制，向上溯达祖先缓存）。
    ///
    /// 覆写点用于「本控件的脏其实来自一份**向下传播**的输入」的场景：环境注入器（`Provider`）换值时，
    /// 子树后代自身没有变脏，默认口径只能失效到本控件及其祖先，后代仍按旧环境回放缓存。故其覆写为
    /// 默认口径 + 子树缓存清零（见 `invalidate_subtree_caches`）。
    virtual auto on_signal_dirty() -> void {
        mark_needs_layout();
        mark_needs_paint();
    }

    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    std::vector<Subscription> signal_subscriptions_;  ///< 自身与子控件信号的订阅凭证（随控件析构/卸载退订）
    bool focusable_ = true;  ///< 宿主侧焦点否决位（默认未否决）；实际入 Tab 序还需 wants_focus()
    int tab_index_ = 0;  ///< Tab 序权重（越小越靠前）
    bool is_focused_ = false;  ///< 当前是否持有焦点
    /// @brief 最近一次获焦的到达方式（由 `FocusManager::set_focus` 写入）；默认按可见处理，
    ///        使「未经理事人直接改 `is_focused_`」的既有路径保持改动前观感。
    FocusArrival focus_arrival_ = FocusArrival::Programmatic;
    /// @brief 宿主显式声明的读屏名（对标 ARIA `aria-label`）：Name 回退链最高优先级，空串 = 未声明。
    std::string explicit_label_;
    bool accessibility_modal_ = false;  ///< 语义模态声明（默认非模态）
    /// @brief 用户可设的跨重建稳定标识（对标 HTML `id`），空串 = 未设；见 `stable_key()`。
    std::string stable_key_;
    /// @brief 引用式标签关联的目标键（对标 `aria-labelledby`），空串 = 未声明；见 `set_labelled_by()`。
    std::string labelled_by_;
    // NOLINTEND(*-non-private-member-variables-in-classes)

  private:
    // 属性机制层（widget/props.h）以本类的宿主链接位调用受保护的 `resubscribe_signals()`：
    // 来源型属性换源后必须重建订阅，而那条通道只该给表驱动的属性面用。friend 而非把成员
    // 升为 public / protected —— 前者不扩公共面，后者会让全部派生控件都能绕过换源契约。
    // 同理，`bind` 接线与属性子对象移动时的自登记要写基类 `PropsHost` 的槽，也不经本类公共面。
    friend struct detail::PropsLink;

    /// @brief 采集本控件的全部信号并建立订阅（`mount` 与换源重建共用）。
    auto wire_signals() -> void;

    /// @brief 分配下一个运行时身份（进程级原子自增，自 1 起；0 保留为无效）。
    [[nodiscard]] static auto next_runtime_id() -> std::uint64_t {
        static std::atomic<std::uint64_t> counter{0};  // NOLINT
        return counter.fetch_add(1, std::memory_order_relaxed) + 1;
    }

  protected:
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    std::uint64_t runtime_id_ = 0;  ///< 运行时身份（构造时分配；见 `runtime_id()`）
    // NOLINTEND(*-non-private-member-variables-in-classes)
    /// @brief 声明本控件为 relayout boundary（尺寸由约束决定、不依赖子节点）。
    ///        虚拟化列表/滚动容器等应在构造时调用，以截断布局脏向上冒泡、避免整树重排。
    /// @param v true 把本控件标为 relayout boundary（布局脏不再上溯）；false 取消。
    auto set_relayout_boundary(bool v) -> void { is_relayout_boundary_ = v; }

    /// @brief 「有输入语义」判据：纯布局容器与纯展示件用它实现 `wants_focus()`。
    /// 命中任一即认为该控件需要键盘可达：点击目标（含 `.clickable()` 修饰）、指针手势、
    /// 上下文菜单、滚动视口、或认领方向键 / 激活键 / Tab 键。
    /// @return 上述任一输入语义命中时为 true；全部未命中为 false。
    [[nodiscard]] auto has_input_semantics() const -> bool {
        const Modifier &mod = modifier();
        return wants_click() || mod.has_gesture() || mod.has_context_menu() || wants_scroll() ||
               wants_navigation_keys() || wants_activation_keys() || wants_tab_keys();
    }

  private:
    /// @brief 绘制内容主体（背景 + on_paint + 边框），供直接绘制与离屏合成复用。
    /// @param p painter
    /// @param visual_box  控件视觉矩形（含 Padding/Border 的完整盒子，用于背景/裁剪/边框/阴影）。
    /// @param content_box 内容矩形（已含 Align/Offset/Padding 平移；用于子节点 on_paint）。
    /// @param ctx context
    virtual auto paint_content(Painter &p, const Rect &visual_box, const Rect &content_box, const BuildContext &ctx)
        -> void;

    /// @brief 把整棵子树渲染到目标缓冲（局部坐标），供直接绘制与离屏缓存复用。
    auto render_into(Painter &dst, const Rect &local, const BuildContext &ctx) -> void;

    /// @brief 离屏缓存（`Modifier::cache_layer`）状态：缓存位图、尺寸与失效标志。
    mutable std::unique_ptr<Painter> paint_cache_;
    mutable Size paint_cache_size_{.width = 0.0F, .height = 0.0F};
    mutable bool paint_cache_valid_ = false;
    /// @brief 离屏缓存生成时的光栅状态世代（`render::FontEngine::raster_generation`）。
    ///        世代变更即代表 AA 模式 / 默认字体已变，缓存中的光栅结果过期，必须重绘。
    mutable std::uint64_t paint_cache_raster_gen_ = 0;

    // ---- GPU 层缓存状态（录制模式专用；软件直绘不走层命令）----
    // 语义见 specification/03 §8.7：子树内容脏 / 尺寸变 / 光栅世代变 / 层代际变（消费端
    // 层存储整体丢弃）任一发生即重录 BeginLayer；干净帧仅记一条 DrawLayer（子树零重绘）。
    mutable std::uint64_t gpu_layer_key_ = 0;  ///< 进程内唯一层键（0 = 未分配）
    mutable bool gpu_layer_valid_ = false;  ///< 层纹理是否与子树内容同步
    mutable Size gpu_layer_size_{.width = 0.0F, .height = 0.0F};  ///< 层录制时的子树尺寸
    mutable std::uint64_t gpu_layer_raster_gen_ = 0;  ///< 层录制时的光栅状态世代
    mutable std::uint64_t gpu_layer_epoch_ = 0;  ///< 层录制时的层代际（消费端整体失效信号）

    // ---- Display List 缓存 ----
    DisplayList display_list_;  ///< 本控件子树（含后代）的录制命令缓冲
    bool dl_valid_ = false;  ///< 缓存是否有效（内容未变且 bounds 未变）
    Rect last_paint_bounds_{};  ///< 上次录制时的绘制全局矩形（bounds 变化须重录）
    /// @brief 录制时的光栅状态世代（同 `paint_cache_raster_gen_`）：DL 的 DrawText 命令
    ///        固化了录制时的 AA 模式，世代不匹配即须重录，否则回放旧光栅。
    std::uint64_t dl_raster_gen_ = 0;

  protected:
    /// @brief 请求下一帧重绘（不失效自身/祖先 Display List 缓存）。
    /// 子类在「仅内容平移、无需重栅整树」的场景（如滚动容器平移合成）用它替代
    /// `mark_needs_paint`，以避免 `invalidate_display_list_up` 击穿祖先缓存导致整树重录。
    ///
    /// 传播路径（**结构式**，不依赖任何接线快照）：沿 `layout_parent_` 链上溯，
    ///   ① 在每个祖先上调用 `on_descendant_dirty`（离屏缓冲宿主据此置内容脏）；
    ///   ② 到达链顶（根控件）后调用其 `on_subtree_dirty`，把脏交给渲染器。
    /// 复杂度 O(depth)（层深上限 `AURORA_DEFAULT_MAX_WIDGET_DEPTH`），与既有
    /// `invalidate_display_list_up` / `mark_needs_layout` 的上溯同量级，不引入新数量级。
    /// @param layout 是否连带标布局脏；透传给 `on_descendant_dirty` / `on_subtree_dirty` / `on_dirty`。
    auto request_frame(bool layout = false) -> void {
        const auto *top = this;
        for (Widget *p = layout_parent_; p != nullptr; p = p->layout_parent_) {
            p->on_descendant_dirty(*this, layout);
            top = p;
        }
        if (top->on_subtree_dirty) {
            top->on_subtree_dirty(*this, layout);
        }
        if (on_dirty) {
            on_dirty(layout);  // 直接挂在本控件上的观察回调（单测/自定义驱动）
        }
        // StrictMode 不变量：已接入树（有布局父）却上溯不到任何汇聚点 ⇒ 布局父链断裂，
        // 本次脏标记被静默丢弃（表现为自驱动动画冻结 / 白屏）。属编程错误，严格模式下硬失败。
        if (strict_mode() == StrictMode::On && layout_parent_ != nullptr && !top->on_subtree_dirty && !on_dirty) {
            AURORA_ASSERT(false,
                          "Dirty flag never reached the render root: the layout parent chain is broken - a container "
                          "relaid out its children without entering Widget::layout() (or relaid out in place without "
                          "set_layout_parent), so descendant dirty marks are dropped");
        }
    }
};

/// @brief 容器基类：持有子节点，统一递归挂载/绘制/命中。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
///
class Container : public Widget {
  public:
    /// @brief 析构：下行清零全部子节点的布局父指针（父先亡的悬垂防护）。
    ///
    /// 子控件被外部 `shared_ptr` 持有时容器析构不连带销毁它，其 `layout_parent_` 若留着
    /// 本容器地址，后续 `mark_needs_layout()` 沿链上溯即解引用悬垂指针。`~Node` 已不再清
    /// 父指针（它分不清临时句柄与真摘除），故这一半必须由父侧承担。
    /// @note Side-effects: 写各子控件的 `layout_parent_`（清零）。
    /// @note Thread: main-thread only
    /// @note 定义在 widget.cpp：与 `Node::~Node` 同理，析构所需的工具豁免注释与头内文档块的
    ///       邻接关系会与 `check_doc_comments` 的 DOC-R3 / DOC-R4 互斥，故定义移出头文件。
    ~Container() override;

    /// @brief 默认构造（显式补回，值实现）：声明移动构造 / 析构后默认构造不再隐式生成。
    Container() = default;

    /// @brief 拷贝构造：禁用（`Widget` 已禁用拷贝——拷贝会复制 `runtime_id_`，令两个实例共用身份）。
    Container(const Container &) = delete;

    /// @brief 拷贝赋值：禁用（同拷贝构造）。
    /// @return 该重载恒为 `= delete`，任何拷贝赋值尝试止于编译期。
    auto operator=(const Container &) -> Container & = delete;

    /// @brief 移动构造（显式补回，值实现）：声明了析构函数后，编译器不再隐式生成移动构造，
    ///       而派生容器（`Row` / `Column` 等）被整体搬入 `Node` 是既有形态
    ///       （见 `media/video_controls.cpp` 的 `make_unique<Row>(std::move(row))`）。
    /// @param other 源容器（其子节点随本容器接管；源容器随即不再持有这些子节点）。
    Container(Container &&other) noexcept = default;

    /// @brief 移动赋值（显式补回，理由同 `Container(Container&&)`）。
    /// @param other 源容器。
    /// @return 自身引用。
    auto operator=(Container &&other) noexcept -> Container & = default;

  protected:
    std::vector<Node> children_;  // NOLINT(*-non-private-member-variables-in-classes)

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        // child.bounds() 存的是“相对本容器内容区”的局部坐标；
        // 绘制前需叠加本容器内容区全局原点（bounds.origin），转为全局坐标。
        const Rect clip = p.clip_bounds();  // 当前有效裁剪（视口/圆角容器等）逻辑 dp 全局坐标
        for (Node &child : children_) {
            const Rect cb = child.bounds();
            const auto global{Rect{.origin = bounds.origin + cb.origin, .size = cb.size}};
            // 遮挡剔除：子控件全局盒与裁剪区无交集则整棵子树跳过（保守外接矩形判定）。
            // ⚠️ 「坐标系重映射宿主」（如 `Popup` 按 `anchor_` 在**全局**坐标绘制内容，而自身在常规流中
            // 占零尺寸盒）必须放行：零尺寸盒与 clip 的 `intersects` 恒假，不放行则它整棵画不出来。
            // 与下面两处命中闸**必须同改**，只改其一会让「画得出点不到」或反向分叉。
            if (!global.intersects(clip) && !child.widget().paints_outside_layout_box()) {
                continue;
            }
            child.widget().paint(p, global, ctx);
        }
    }

    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext &ctx) -> Widget * override {
        // 反向遍历：与 on_paint 的绘制顺序一致（后者绘制=视觉顶层），
        // 因此重叠子节点中「视觉在最上层」的控件优先命中，避免底层控件在重叠区
        // 抢走本应属于顶层控件的事件（即「顶层控件被底层控件遮挡」问题）。
        for (auto &child : std::views::reverse(children_)) {
            const Rect cb = child.bounds();
            // local 处于本容器局部坐标系：子节点位置为 cb（相对本容器内容区）。
            // 闸 = 子布局盒 ∪ 子的追加命中盒 ∪ 子的坐标系重映射可达区：覆盖绘制（下拉面板/菜单浮层/
            // Snap 弹窗）画在布局盒外，只按布局盒判定会让那片区域永远进不了命中链；而坐标系重映射
            // 宿主（`Popup` 占零尺寸盒、按 `anchor_` 在全局坐标绘制与命中）连布局盒判定都过不去，
            // 须由它自己申报可达区（`covers_remapped_descendant`，缺省 false ⇒ 本支零变化）。
            if (cb.contains(local) ||
                child.widget().covers_extra_hit_box(local - cb.origin, ctx, bounds.origin + cb.origin) ||
                child.widget().covers_remapped_descendant(local - cb.origin, ctx, bounds.origin + cb.origin)) {
                // 向下传递子节点“全局”盒（本容器全局原点 + 子相对原点），供更深层级本地化。
                const auto global{Rect{.origin = bounds.origin + cb.origin, .size = cb.size}};
                Widget *r = child.widget().hit_test(local - cb.origin, global, ctx);
                if (r != nullptr) {
                    return r;
                }
            }
        }
        return nullptr;
    }

    auto on_hit_test_chain(const Point &local, const Rect &bounds, const BuildContext &ctx)
        -> std::vector<HitNode> override {
        // 同样反向遍历，使重叠时视觉顶层控件成为命中链最深（最后派发）目标。
        for (auto &child : std::views::reverse(children_)) {
            const Rect cb = child.bounds();
            // 闸 = 子布局盒 ∪ 子的追加命中盒 ∪ 子的坐标系重映射可达区（与 `on_hit_test` 同一口径）：
            // 真实派发只走本入口，只按布局盒判定时覆盖绘制区（面板/浮层/弹窗）拿不到点击；
            // 坐标系重映射宿主（`Popup`）占零尺寸盒，前两项恒假，须由第三项放行。
            if (cb.contains(local) ||
                child.widget().covers_extra_hit_box(local - cb.origin, ctx, bounds.origin + cb.origin) ||
                child.widget().covers_remapped_descendant(local - cb.origin, ctx, bounds.origin + cb.origin)) {
                // global.origin 即子节点全局 origin，随命中链带入，供派发器本地化坐标。
                const auto global{Rect{.origin = bounds.origin + cb.origin, .size = cb.size}};
                std::vector<HitNode> r = child.widget().hit_test_chain(local - cb.origin, global, ctx);
                if (!r.empty()) {
                    return r;
                }
            }
        }
        return {};
    }

    /// @brief 子树申报位：任一直接子节点可能申报追加盒即为真。
    ///
    /// 现算不缓存：`children_` 是 protected 成员，派生容器有若干直接增删点（构造、整体换子、
    /// 虚拟化回收），缓存失效点收不全 ⇒ 漏失效会把覆盖区静默判成不可点。逐次扫描的量级与
    /// 被省掉的全子树聚合下降同阶，仍是净收益。
    /// @return 任一直接子节点的 `may_declare_extra_hit_box()` 为 true 时为 true。
    [[nodiscard]] auto may_declare_extra_hit_box_at() const -> bool override {
        return std::ranges::any_of(
            children_, [](const Node &child) -> bool { return child.widget().may_declare_extra_hit_box(); });
    }

    auto on_mount(const BuildContext &ctx) -> void override { flush_pending_mounts(ctx); }

    /// @brief 递归卸载子树（与 `on_mount` 逐字对称）。
    ///
    /// 由**持有者显式**发起或换宿主重挂路径内部发起，本控件的 `remove_child` / `set_children` /
    /// `adopt_children` **不代调**——摘除时无从判断子件是否仍在容器之外被持有。
    /// @param ctx 本容器挂载时记录的那份上下文。
    auto on_unmount(const BuildContext &ctx) -> void override {
        (void)ctx;  // 子节点各自回传自己挂载时记录的那份（带本容器的 env 链），这里不替它们重建
        for (Node &child : children_) {
            child.widget().unmount();
        }
    }

    /// @brief 逐个子项补挂：容器整体挂载与「运行期追加子树后的补挂」是同一个动作，只是时机不同。
    /// @param ctx 挂载 / 本次布局的构建上下文。
    auto flush_pending_mounts(const BuildContext &ctx) -> void override {
        pending_mount_flush_ = false;
        for (Node &child : children_) {
            child.widget().mount(ctx);
        }
    }

    /// @brief 内容自然高度：取子节点 bounds 的最大 bottom（子 bounds 为相对本容器
    ///        内容区的局部坐标，与 on_paint 的定位一致）。溢出滚动夹取上限据此计算。
    /// @return 各子节点 bounds 的最大 bottom（dp）；无子节点时为 0。
    [[nodiscard]] auto scroll_content_height() const -> float override {
        float h = 0.0F;
        for (const Node &child : children_) {
            h = std::max(h, child.bounds().bottom());
        }
        return h;
    }

    auto tick_gestures(std::chrono::steady_clock::time_point now) -> void override {
        Widget::tick_gestures(now);  // 本节点修饰链（LongPress 等）
        for (std::size_t i = 0; i < children_.size();) {
            Widget *cur = &children_[i].widget();
            cur->tick(now);
            // 子项 tick 可能从本容器摘除自身（如 Dismissible 飞出）：当前元素被后继顶替，
            // 不前进、复查同一位置；地址比对保护其他位置的收缩（契约：子项只摘自身）。
            if (i < children_.size() && &children_[i].widget() == cur) {
                ++i;
            }
        }
    }

  public:
    /// @brief 纯布局容器默认不是 Tab 停点：只有挂上点击/手势/菜单/滚动/键盘认领时才可聚焦
    /// （覆写基类 public virtual，保持对外可见；分级默认见 §4.2）。
    /// @return 是否纳入键盘焦点序：仅当容器自身具备输入语义（`has_input_semantics()`）时为 true。
    [[nodiscard]] auto wants_focus() const -> bool override { return has_input_semantics(); }

    /// @brief 公开 tick 入口（覆写基类 public virtual）：递归子树计时，保持对外可见。
    /// @param now 本次计时的时点（steady_clock），透传给本容器的 `tick_gestures` 与全部子控件。
    auto tick(std::chrono::steady_clock::time_point now) -> void override {
        if (needs_gesture_tick_) {
            // 经虚函数 tick_gestures 分发：默认处理 LongPress/Tooltip；
            // 派生类（如 ToastHost 的过期、VideoPlayer 的播放时钟）可扩展自身每帧逻辑。
            tick_gestures(now);
        }
        for (std::size_t i = 0; i < children_.size();) {
            Widget *cur = &children_[i].widget();
            cur->tick(now);
            // 同 tick_gestures：子项 tick 中摘除自身时不前进，避免迭代器失效 UB。
            if (i < children_.size() && &children_[i].widget() == cur) {
                ++i;
            }
        }
    }
    /// @brief 遍历直接子节点（Container 实现：按 `children_` 顺序逐个回调，即挂载/绘制顺序）。
    /// @param fn 子控件回调（入参为子控件引用，仅在本次调用期间有效）。
    auto for_each_child(const std::function<void(const Widget &)> &fn) const -> void override {
        for (const Node &child : children_) {
            fn(child.widget());
        }
    }

    /// @brief 接纳子节点列表（Container 实现：整体搬入 `children_`，替换既有子树）。
    /// @param kids 待接管的子节点；本实现以 `std::move` 消费，故抑制「右值形参未 move」告警。
    /// @note 替换掉的旧子节点先经 `detach_child_layout_parent` 清父链：它们若被外部
    ///       `shared_ptr` 持有则继续存活，留着指向本容器的旧父链已不成立（`~Node` 不再兜底）。
    auto adopt_children(std::vector<Node> &&kids) -> void override {
        detach_all_children_layout_parent();
        children_ = std::move(kids);
        note_pending_mount();  // 换进来的子树在下次布局补挂（构造期调用则由首次挂载/布局消费掉）
    }  // NOLINT(cppcoreguidelines-rvalue-reference-param-not-moved)

    /// @brief 子节点视图（Container 实现）：直接返回 `children_` 本体，零拷贝。
    /// @return 直接子节点的引用视图；树结构变更（`add` / `remove_child` / `adopt_children`）期间可能失效。
    [[nodiscard]] auto child_nodes() const -> const std::vector<Node> & override { return children_; }

    /// @brief 可写子节点视图（`Container` 实现）：供析构 / 换子路径下行清父链，避免 `const_cast`。
    /// @return `children_` 的可写引用。
    [[nodiscard]] auto child_nodes_mut() -> std::vector<Node> & override { return children_; }

    /// @brief 默认收集子节点信号（遍历 `children_`）。
    /// 容器子类若有自身信号，覆写时先 push 自身信号再调用 `Container::collect_signals(out)`。
    /// @param out 采集出口：按 `children_` 顺序递归登记容器子树各控件自身的句柄。
    auto collect_signals(StateSink &out) -> void override;

    /// @brief 便捷辅助：从扁平初始化列表接管子节点（供 Column/Row 等便捷构造复用，避免重复代码）。
    /// @param kids 子节点初始化列表：整体赋值覆盖既有 `children_`（非追加）。
    auto set_children(std::initializer_list<Node> kids) -> void {
        children_.assign(kids.begin(), kids.end());
        note_pending_mount();  // 同 adopt_children：运行期整体替换后由下次布局补挂
    }

    /// @brief 运行时追加子节点（aurora::ui 工厂层与动态增子复用）。尾插并标脏，下一帧重排。
    /// @param child 待追加的子节点：拷贝入 `children_` 尾部，子控件生命周期自此由父树 `shared_ptr` 接管。
    /// @note 子控件生命周期由父树 `shared_ptr` 持有，返回/持有的裸指针仅在父树存活期间有效。
    auto add(const Node &child) -> void {
        children_.push_back(child);  // 尾插：节点的持有权随子控件留在本容器
        note_pending_mount();  // 运行期追加的子树在下一次布局由父侧 ctx 挂载（见 note_pending_mount）
        mark_needs_layout();  // 子树多了一个子节点：标脏布局，下一帧重排纳入测量
        notify_accessibility_structure_changed(this);  // 结构变化上报：三桥下一次投影重建语义树
    }

    /// @brief 按控件地址移除子节点（如 Dismissible 飞出后自摘；Node 随之析构释放）。
    /// @param w 待移除的子控件地址（与 `children_` 中节点的 `widget()` 地址比对；只读，不用于解引用）。
    /// @return 是否找到并移除。移除后标记重排（树结构变化对外可见，可后续 observe）。
    /// @note 先清该子节点的布局父指针再 erase：子控件可能被外部 `shared_ptr` 持有而继续
    ///       存活，`~Node` 不再兜底清父链（它分不清临时句柄与真摘除），故「真摘除」这一半
    ///       由本路径显式承担。
    auto remove_child(const Widget *w) -> bool {
        const auto it = std::ranges::find_if(children_, [w](const Node &n) { return &n.widget() == w; });
        if (it == children_.end()) {
            return false;
        }
        detach_child_layout_parent(it->operator->());
        children_.erase(it);
        mark_needs_layout();
        return true;
    }

    /// @brief 运行时访问第 `i` 个子节点（可变，用于设置 `id` / 替换内容等）。越界抛 `std::out_of_range`。
    /// @param i 子节点下标（0 ≤ i < `child_count()`）。
    /// @return 第 i 个 `Node` 的可变引用（生命周期至子树增删前）。
    [[nodiscard]] auto child(size_t i) -> Node & { return children_.at(i); }
    /// @brief 子节点数量。
    /// @return `children_` 中直接子节点的个数。
    [[nodiscard]] auto child_count() const -> size_t { return children_.size(); }

    /// @brief 布局入口（布局缓存）：先为所有子节点登记布局父节点，
    ///        再走基类布局（命中缓存时整体跳过子树，依赖父链保证安全）。
    /// @param c 父级下发的尺寸约束（透传给 `Widget::layout`）。
    /// @param ctx 构建上下文（透传给 `Widget::layout`）。
    /// @return 本容器测得的布局尺寸（缓存命中时为上次记录的 `cached_size_`）。
    auto layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        for (Node &child : children_) {
            child.widget().set_layout_parent(this);
        }
        return Widget::layout(c, ctx);
    }
};

/// @brief 叶 widget 基类：无子节点，命中即自身。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
///
class LeafWidget : public Widget {
  protected:
    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext &ctx) -> Widget * override {
        (void)ctx;
        // local 是相对本 widget 原点的局部坐标，需与“局部矩形”（原点 0）比较；
        // bounds 含绝对 origin，直接用 bounds.contains(local) 会使非原点控件永远命中失败。
        return Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size}.contains(local) ? this : nullptr;
    }

// clang 无 "-Wdangling-pointer" 告警组（实测报 -Wunknown-warning-option），故压制只在 GCC 下展开。
#ifdef AURORA_COMPILER_GCC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdangling-pointer"
#endif
    auto on_hit_test_chain(const Point &local, const Rect &bounds, const BuildContext &ctx)
        -> std::vector<HitNode> override {
        (void)ctx;
        // 叶控件自身即最深命中：返回 [this]（命中链组装时由基类统一前置自身）。
        // 基类 Widget::hit_test_chain 会检测自身是否已在后代链中，避免重复入链。
        // bounds.origin 即本控件全局 origin，随命中链带入，供派发器本地化坐标。
        // weak_from_this() 返回的 weak_ptr 已被安全拷贝进 HitNode（非悬垂）；
        // 此处抑制 GCC 对该标准库惯用法的已知 -Wdangling-pointer 误报。
        return Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size}.contains(local)
                   ? std::vector{HitNode{this, weak_from_this(), bounds.origin}}
                   : std::vector<HitNode>{};
    }
#ifdef AURORA_COMPILER_GCC
#pragma GCC diagnostic pop
#endif

    /// @brief 叶控件无子树，且库内叶控件均不申报追加盒：聚合下降可整段跳过。
    ///
    /// ⚠️ 派生叶控件若覆写 `extra_hit_box`（在自身布局盒外接管命中），必须把本入口覆写为
    /// `true`，否则其追加盒会被祖先闸静默跳过。
    /// @return 恒 `false`。
    [[nodiscard]] auto may_declare_extra_hit_box_at() const -> bool override { return false; }
};

/// @brief 单子 widget 基类（Provider / 装饰器使用）。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
///
class SingleChild : public Widget {
  public:
    /// @brief 析构：下行清零唯一子节点的布局父指针（父先亡的悬垂防护）。
    /// @note Side-effects: 写子控件的 `layout_parent_`（清零）。
    /// @note Thread: main-thread only
    /// @note 定义在 widget.cpp：理由同 `~Container`（豁免注释与文档块的邻接关系会与
    ///       `check_doc_comments` 的 DOC-R3 / DOC-R4 互斥）。
    ~SingleChild() override;

    /// @brief 拷贝构造：禁用（`Widget` 已禁用拷贝，理由同 `Container`）。
    SingleChild(const SingleChild &) = delete;

    /// @brief 拷贝赋值：禁用（同拷贝构造）。
    /// @return 该重载恒为 `= delete`，任何拷贝赋值尝试止于编译期。
    auto operator=(const SingleChild &) -> SingleChild & = delete;

    /// @brief 移动构造（显式补回，值实现）：理由同 `Container(Container&&)`——声明析构函数后
    ///       编译器不再隐式生成移动构造，而单子容器被整体搬入 `Node` 是既有形态。
    /// @param other 源容器（其子节点随本容器接管）。
    SingleChild(SingleChild &&other) noexcept = default;

    /// @brief 移动赋值（显式补回，理由同 `SingleChild(SingleChild&&)`）。
    /// @param other 源容器。
    /// @return 自身引用。
    auto operator=(SingleChild &&other) noexcept -> SingleChild & = default;

  protected:
    SingleChild() = default;
    explicit SingleChild(Node child) : child_(std::move(child)) {}

    /// @brief 运行时替换唯一子节点（aurora::ui 工厂层复用）。标脏，下一帧重排。
    /// @param child 新的子节点；移入 `child_`，旧子节点随之释放。
    /// @note 旧子节点先清父链：它若被外部 `shared_ptr` 持有则继续存活，留着指向本容器的
    ///       旧父链已不成立（`~Node` 不再兜底，见 `Widget::detach_child_layout_parent`）。
    auto set_child(Node child) -> void {
        detach_all_children_layout_parent();
        child_ = std::move(child);
        child_view_valid_ = false;
        mark_needs_layout();
    }

    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    Node child_;
    /// @brief child_nodes() 视图缓存（const 方法返回引用需持久存储；set_child 时置失效）。
    mutable std::vector<Node> child_view_;
    mutable bool child_view_valid_ = false;
    /// @brief child_nodes_mut() 的可写视图：与 `child_` 同步维护的**单元素**表。
    ///
    /// 不能直接对 `child_view_` 取可写引用（它是 `child_nodes()` 的缓存拷贝，改它只改副本、
    /// 真实子节点不受影响），故另存一份与 `child_` 同步的可写表；`set_child` / 析构期重建。
    std::vector<Node> child_view_mut_;
    // NOLINTEND(*-non-private-member-variables-in-classes)

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        if (child_) {
            child_.widget().paint(p, bounds, ctx);
        }
    }
    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext &ctx) -> Widget * override {
        return child_ ? child_.widget().hit_test(local, bounds, ctx) : nullptr;
    }
    auto on_hit_test_chain(const Point &local, const Rect &bounds, const BuildContext &ctx)
        -> std::vector<HitNode> override {
        return child_ ? child_.widget().hit_test_chain(local, bounds, ctx) : std::vector<HitNode>{};
    }

    /// @brief 子树申报位：唯一子节点可能申报追加盒即为真（理由与 `Container` 的同名覆写相同）。
    /// @return 子节点存在且其 `may_declare_extra_hit_box()` 为 true 时为 true。
    [[nodiscard]] auto may_declare_extra_hit_box_at() const -> bool override {
        return child_ && child_.widget().may_declare_extra_hit_box();
    }
    auto on_mount(const BuildContext &ctx) -> void override {
        if (child_) {
            child_.widget().mount(ctx);
        }
    }
    /// @brief 递归卸载唯一子节点（与 `on_mount` 逐字对称）。
    /// @param ctx 本控件挂载时记录的那份上下文。
    auto on_unmount(const BuildContext &ctx) -> void override {
        (void)ctx;  // 子节点各自回传自己挂载时记录的那份，这里不替它重建
        if (child_) {
            child_.widget().unmount();
        }
    }

    auto tick_gestures(std::chrono::steady_clock::time_point now) -> void override {
        Widget::tick_gestures(now);  // 本节点修饰链
        if (child_) {
            child_.widget().tick(now);
        }
    }

  public:
    /// @brief 单子节点包装件（`Show`/`Provider`/`Lifecycle`/`Badge` …）默认不是 Tab 停点：
    /// 它们是透传壳，只有自身挂上输入语义（如 `ExpansionPanel` 的点击展开）才可聚焦
    /// （覆写基类 public virtual，保持对外可见；分级默认见 §4.2）。
    /// @return 是否纳入键盘焦点序：仅当包装壳自身具备输入语义（`has_input_semantics()`）时为 true。
    [[nodiscard]] auto wants_focus() const -> bool override { return has_input_semantics(); }

    /// @brief 公开 tick 入口（覆写基类 public virtual）：递归子控件计时，保持对外可见。
    /// @param now 本次计时的时点（steady_clock），透传给 `tick_gestures` 与子控件 `tick()`。
    auto tick(std::chrono::steady_clock::time_point now) -> void override {
        if (needs_gesture_tick_) {
            // 经虚函数 tick_gestures 分发：默认处理 LongPress/Tooltip；
            // 派生类（如 ToastHost 的过期）可扩展自身每帧逻辑。
            tick_gestures(now);
        }
        if (child_) {
            child_.widget().tick(now);
        }
    }

    /// @brief 遍历直接子节点（SingleChild 实现）：`child_` 非空时对其回调一次，空壳不调用。
    /// @param fn 子控件回调（入参为子控件引用，仅在本次调用期间有效）。
    auto for_each_child(const std::function<void(const Widget &)> &fn) const -> void override {
        if (child_) {
            fn(child_.widget());
        }
    }

    /// @brief 单子节点视图（惰性重建缓存：child_ 变化时经 set_child 置失效，避免每次拷贝）。
    /// @return 单子节点视图 `child_view_` 的引用（零拷贝）：`child_` 为空时为空表。
    [[nodiscard]] auto child_nodes() const -> const std::vector<Node> & override {
        if (!child_view_valid_) {
            child_view_.clear();
            if (child_) {
                child_view_.push_back(child_);
            }
            child_view_valid_ = true;
        }
        return child_view_;
    }

    /// @brief 布局入口（布局缓存）：为子节点登记布局父节点，再走基类布局。
    /// 空子节点（默认构造的 SingleChild）为合法状态：跳过登记，基类 on_layout 由派生类自守。
    /// @param c 父级下发的尺寸约束（透传给 `Widget::layout`）。
    /// @param ctx 构建上下文（透传给 `Widget::layout`）。
    /// @return 本控件测得的布局尺寸（缓存命中时为上次记录的 `cached_size_`）。
    auto layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        if (child_) {
            child_.widget().set_layout_parent(this);
        }
        return Widget::layout(c, ctx);
    }

    /// @brief 可写子节点视图（`SingleChild` 实现）：返回与 `child_` 同步的单元素可写表。
    ///
    /// **不可**复用 `child_nodes()` 的 `child_view_` 缓存：那是一份**拷贝**，对它取可写引用
    /// 会让清父链的副作用落在缓存副本上（真实子节点的 `layout_parent_` 反而没被清）。
    /// 每次调用按 `child_` 惰性重建，保证析构 / 换子路径读到的一定是当前真实子节点。
    /// @return 与 `child_` 同步的可写引用（`child_` 为空时返回静态空表）。
    [[nodiscard]] auto child_nodes_mut() -> std::vector<Node> & override {
        if (!child_) {
            static std::vector<Node> EMPTY;  // NOLINT: 故意可变（返回类型为非 const 引用）
            return EMPTY;
        }
        if (child_view_mut_.size() != 1U || &child_view_mut_.front().widget() != &child_.widget()) {
            child_view_mut_.clear();
            child_view_mut_.push_back(child_);
        }
        return child_view_mut_;
    }

  protected:
    /// @brief 自身持有份数（`SingleChild` 实现）：`child_` + 可能已建的 `child_view_mut_`
    ///        + 可能已建且有效的 `child_view_`。
    ///
    /// `child_nodes_mut()`（`detach_all` 的遍历源）每次访问都会物化 `child_view_mut_` 一份
    /// `child_` 的拷贝，故调用时刻它必然存在；`child_view_` 则仅在被 `child_nodes()` 访问过
    /// 后才有效（`child_view_valid_`）。二者都是**本容器自己的**持有，不算外部持有者。
    /// @return 自身持有的份数（≥1；空壳返回 1，与「无子可摘」一致）。
    [[nodiscard]] auto child_owned_ref_count() const -> long override {
        if (!child_) {
            return 1L;
        }
        long count = 1L;  // child_ 本体
        if (child_view_mut_.size() == 1U && &child_view_mut_.front().widget() == &child_.widget()) {
            ++count;  // 可写视图副本（detach_all 遍历时刚物化）
        }
        if (child_view_valid_ && child_view_.size() == 1U && &child_view_.front().widget() == &child_.widget()) {
            ++count;  // const 视图惰性缓存副本
        }
        return count;
    }
};

}  // namespace aurora
