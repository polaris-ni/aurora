#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aurora/animation/animator.h"
#include "aurora/app/scroll_storage.h"
#include "aurora/core/accessibility.h"
#include "aurora/core/diagnostics.h"
#include "aurora/render/painter.h"
#include "aurora/state/state.h"
#include "aurora/theming/theme_scope.h"  // inherit_theme
#include "aurora/widget/descriptor.h"
#include "aurora/widget/detail/scrollbar.h"
#include "aurora/widget/props_io.h"
#include "aurora/widget/scroll_viewport.h"
#include "aurora/widget/widget.h"

namespace aurora {

/// @brief 虚拟滚动列表（specification/04-widget.md §3.4）：仅实例化可见区域 + 预取缓冲区的子项。
///
/// 与 `Repeater` 区分：`Repeater` 展开全部子项（适合 <100 项），`LazyList`
/// 仅构建可见窗口内的子项（适合 1000+ 项），滚出窗口的实例被回收。
///
/// 当前实现为固定行高模式（`item_extent`），可精确计算可见范围与总内容高度；
/// 可变行高模式作为后续增强。
///
/// 对标 Flutter `ListView.builder`、Qt `QListView`+delegate、WPF `VirtualizingStackPanel`。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json（标量属性回填；条目须宿主经 `set_item_builder` 挂上）
/// 本行隐式生成的拷贝/移动构造逐成员复制 std::function 回调 builder_，而其拷贝与 operator()
/// 皆无 noexcept 规格 —— 即 .clang-tidy 记录在案的系统性假告警面。该隐式特成员按 [except.spec]
/// 本就是 potentially-throwing，抛出（bad_alloc 或宿主回调自身异常）沿栈交给复制方，本库回调路径
/// 刻意不做异常捕获（CODING_STANDARDS.md §2 生命周期回调条目）。
/// NOLINTNEXTLINE(bugprone-exception-escape)
class LazyList : public Widget {
  public:
    /// @brief 条目构建器类型：按下标产出条目控件句柄。
    /// @param index 条目序号（0..count-1）。
    using ItemBuilder = std::function<Node(int index)>;

    /// @brief 默认构造：0 项、无 builder、默认行高 48。
    LazyList() = default;
    /// @brief 带参构造：固定行数与行高；非正行高降级为 48 并记 degraded。
    /// @param count 总项数（负值按 0 处理）。
    /// @param builder 条目构建器（移动接管）。
    /// @param item_extent 固定行高(dp)，默认 48。
    LazyList(int count, ItemBuilder builder, float item_extent = 48.0F)
        : count_(count < 0 ? 0 : count), builder_(std::move(builder)),
          item_extent_(
              item_extent > 0.0F
                  ? item_extent
                  : (Diagnostics::degraded("LazyList item_extent is not positive, degraded to 48", {.where = "layout"}),
                     48.0F)) {
        set_relayout_boundary(true);  // 视口尺寸由父约束决定、不依赖子节点（虚拟化）
    }

    /// @brief 类型名 "LazyList"。
    /// @return 类型名常量串。
    [[nodiscard]] auto type_name() const -> const char * override { return "LazyList"; }

    /// @brief 无障碍语义角色：列表。
    /// @return 恒为 `AccessibilityRole::List`。
    [[nodiscard]] auto accessibility_role() const -> AccessibilityRole override { return AccessibilityRole::List; }

    /// @brief 静态描述符：count/item_extent/scroll_offset/cache_extent/restore_key 与吸附属性元数据。
    /// @return 本控件类型的 WidgetDescriptor。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        return WidgetDescriptor{
            .name = "LazyList",
            .properties =
                {
                    {.name = "count",
                     .type = "int",
                     .default_value = "0",
                     .required = true,
                     .note = "Total item count",
                     .json_type = "integer",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "item_extent",
                     .type = "float",
                     .default_value = "48.0",
                     .required = false,
                     .note = "Fixed row height (dp)",
                     .json_type = "number",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "scroll_offset",
                     .type = "float",
                     .default_value = "0.0",
                     .required = false,
                     .note = "Current scroll offset (dp)",
                     .json_type = "number",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "cache_extent",
                     .type = "float",
                     .default_value = "200.0",
                     .required = false,
                     .note = "Prefetch buffer beyond the viewport (dp)",
                     .json_type = "number",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "restore_key",
                     .type = "string",
                     .default_value = "",
                     .required = false,
                     .note = "Scroll position save key (empty = excluded from restore)",
                     .json_type = "string",
                     .enum_values = {},
                     .min_value = ""},
                    {.name = "snap_extent",
                     .type = "float",
                     .default_value = "0.0",
                     .required = false,
                     .note = "Snap period (dp); <=0 disables, ignored when snap_paging=true",
                     .json_type = "number",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "snap_paging",
                     .type = "bool",
                     .default_value = "false",
                     .required = false,
                     .note = "Paging mode: snap one viewport height per page",
                     .json_type = "boolean",
                     .enum_values = {},
                     .min_value = ""},
                    {.name = "snap_alignment",
                     .type = "ScrollSnapAlignment",
                     .default_value = "Start",
                     .required = false,
                     .note = "Snap alignment (Start/Center/End)",
                     .json_type = "string",
                     .enum_values = {"Start", "Center", "End"},
                     .min_value = "",
                     .enum_cpp = "ScrollSnapAlignment"},
                },
            .events = {},
            .children_policy = "none",
            .invariants = {"count >= 0", "item_extent > 0"},
            .examples = {"au::LazyList(10000, [](int i){ return au::Text(std::to_string(i)); }, 48.0F)"},
        };
    }
    /// @brief 实例描述符：转发 describe_static()。
    /// @return 本控件的 WidgetDescriptor。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 信号收集：本控件无内建响应式来源，保持输出为空。
    /// @param out 信号视图累加表。
    auto collect_signals([[maybe_unused]] StateSink &out) -> void override {}

    /// @brief 总项数。
    /// @return 条目总数（构造/反序列化/`set_count` 后恒 ≥0）。
    [[nodiscard]] auto count() const -> int { return count_; }

    /// @brief 运行期改总项数（`count` 的可写入口）。
    ///
    /// 语义：
    /// - **越界**：负值按 0 处理（与带参构造、`deserialize_props` 同一口径，不分叉）。
    /// - **状态保持**：下标仍在新范围内的**存活条目不重建**——其内部状态（展开态、输入内容、
    ///   滚动位置、子控件身份）原样保留；只有滚出可见窗口或超出新范围的条目被回收，下次进入
    ///   窗口时由 `ItemBuilder` 重新构建。这正是「运行期改条目数」相对「重建整个列表」的
    ///   价值所在。
    /// - **回收口径**：新范围外的存活实例立即销毁（`live_` 中 `index >= count` 的条目）。
    ///   若当前焦点落在被回收的条目上，焦点随之失效（`FocusManager` 持弱引用，见
    ///   `focused()`）——宿主若需保留焦点应先把焦点移到仍在范围内的条目上。
    /// - **偏移夹取**：条目数减少后若当前偏移超出新的可滚范围，按新范围夹取并标脏，
    ///   否则列表会停在内容末尾之外的空白处。
    ///
    /// @param count 新的总项数（负值按 0 处理）。
    /// @note Side-effects: may recycle live items, clamps scroll offset, marks layout dirty
    auto set_count(int count) -> void {
        const int target = (count < 0) ? 0 : count;
        if (target == count_) {
            return;
        }
        count_ = target;
        // 立即回收越界实例（不等下一次布局）：否则 set_count 之后到重排之间，
        // live_ 里仍留着已不存在的条目，命中链会命中它们。
        for (auto it = live_.begin(); it != live_.end();) {
            if (it->first >= count_) {
                it = live_.erase(it);
            } else {
                ++it;
            }
        }
        // 条目减少后偏移可能越界：按新范围夹取（apply_offset 内部判重，值未变则不标脏）。
        apply_offset(offset_, /*cancel_glide=*/true);
        mark_needs_layout();
        mark_needs_paint();
    }

    /// @brief 当前滚动偏移（dp，向下为正）。
    /// @return 实时偏移，已钳制在 [0, max_scroll_offset()]。
    [[nodiscard]] auto scroll_offset() const -> float { return offset_; }

    /// @brief 设置滚动偏移（钳制到内容范围；外部跳转语义，会作废进行中的收位滑动）。
    /// @param offset 目标偏移(dp)，越界按内容范围夹取。
    auto set_scroll_offset(float offset) -> void { apply_offset(offset, /*cancel_glide=*/true); }

    /// @brief snap/paging 吸附（默认关闭，须显式配置）：每次滚轮收位后经短滑动吸附到条目对齐点。
    ///        `ScrollSnap::page()` 以视口高为一页；reduce-motion 下直落端点。
    /// @return 吸附配置（引用，宿主可只读检视）。
    [[nodiscard]] auto snap() const -> const ScrollSnap & { return snap_; }
    /// @brief 设置吸附配置（链式）。
    /// @param snap 吸附配置（拷贝接管）。
    /// @return *this（链式）。
    auto set_snap(ScrollSnap snap) -> LazyList & {
        snap_ = snap;
        return *this;
    }

    /// @brief 滚动位置保存键（空 = 不参与恢复；控件重建后据 `app::ScrollStorage` 恢复偏移）。
    /// @return 保存键常量引用。
    [[nodiscard]] auto restore_key() const -> const std::string & { return restore_key_; }
    /// @brief 设置滚动位置保存键（链式）。
    /// @param key 保存键（移动接管；空串关闭恢复）。
    /// @return *this（链式）。
    auto set_restore_key(std::string key) -> LazyList & {
        restore_key_ = std::move(key);
        return *this;
    }

    /// @brief 滚动到指定项（使其顶端对齐可视区顶端）。
    /// @param index 目标项下标（越界按 [0, count-1] 夹取）。
    /// @param animate true = 经收位滑动过渡（reduce-motion 下自动直落端点）；false = 立即就位。
    auto scroll_to_item(int index, bool animate = false) -> void {
        const float target = static_cast<float>(std::clamp(index, 0, std::max(0, count_ - 1))) * item_extent_;
        if (!animate || current_accessibility_settings().reduce_motion) {
            set_scroll_offset(target);
            return;
        }
        scroll_restored_ = true;  // 同 set_scroll_offset：外部程序化设置视为已就位
        glide_.start(offset_, target);
        needs_gesture_tick_ = true;
        request_frame(false);
    }

    /// @brief 程序化滚动到指定偏移（snap 对齐点由调用方决定；本接口只做夹取）。
    /// @param offset 目标偏移(dp)，夹取到 [0, max_scroll_offset()]。
    /// @param animate true = 经收位滑动过渡（reduce-motion 下直落）；false = 立即就位。
    /// @return 目标与当前偏移不同（即发生了移动或启动滑动）时为 true。
    auto scroll_to(float offset, bool animate = true) -> bool {
        const float target = std::clamp(offset, 0.0F, max_scroll_offset());
        if (target == offset_) {
            return false;
        }
        if (!animate || current_accessibility_settings().reduce_motion) {
            set_scroll_offset(target);
            return true;
        }
        scroll_restored_ = true;  // 同 set_scroll_offset：外部程序化设置视为已就位
        glide_.start(offset_, target);
        needs_gesture_tick_ = true;
        request_frame(false);
        return true;
    }

    /// @brief 是否正在收位滑动（测试/外部控制器观测点）。
    /// @return 滑动进行中为 true。
    [[nodiscard]] auto is_gliding() const -> bool { return glide_.active; }

    /// @brief 滚动到内容末尾（跟尾：日志 / 终端 / 监视卡这类「行只增不减」的落位）。
    ///
    /// **布局前调用表达的是意图**，不是无效调用：末尾偏移取决于 `max_scroll_offset()`，而它含
    /// 视口高，首次布局前 `viewport_height_` 为 0、算出来的是整个内容高而非末尾（差一个视口）。
    /// 故未布局时本方法把「末尾」记进既有的显式待定偏移单槽（`pending_offset_`，与
    /// `deserialize_props` 的 `scroll_offset` 同一枚槽、同一条应用路径、同一优先级——显式意图
    /// 优先于 `restore_key`），由**首次可滚动布局**按当时的真实范围夹取落地。走同一条路径的
    /// 好处是「与 `restore_key` 同时存在时谁赢」这条口径不需要重新定义。
    /// 布局后调用等价于 `scroll_to(max_scroll_offset(), animate)`，夹取与 reduce-motion 分支全部
    /// 沿用 `scroll_to` 既有实现，不另造一条滑动时序。
    ///
    /// 与「持续贴底」不同：本方法是一次性意图（跟尾 / 冻结的判定属显示状态机，不归控件），
    /// 用户随后手动滚动即自然取消。空表（或零行高 / 零视口）夹取结果为 0，不产生伪变化。
    /// @param animate 已布局时的过渡方式：true 经收位滑动（reduce-motion 下自动直落），
    ///        false 立即就位。布局前调用时该形参无意义（意图由首次布局直落，不做滑动）。
    /// @note Side-effects: marks layout/paint dirty when the offset changes; may arm a pending intent
    auto scroll_to_end(bool animate = false) -> void {
        if (viewport_height_ <= 0.0F) {
            // 未布局：记成不可达的大偏移，由首次可滚动布局夹到那一时刻的真实末尾。
            pending_offset_ = AURORA_END_OFFSET_SENTINEL;
            scroll_restored_ = false;  // 与 deserialize_props 的显式偏移同处置
            mark_needs_layout();
            return;
        }
        scroll_to(max_scroll_offset(), animate);
    }

    /// @brief 拖入自动滚边（系统拖放 `Over` 态由派发器调用，见
    ///        `Widget::on_system_drag_auto_scroll`）：记录落点，帧计时里按侵入深度推进。
    ///
    /// 垂直虚拟列表：只对上下边缘带内的落点给速（方向与边缘一致）；落点在带外或传入
    /// `std::nullopt`（`Leave` / `Drop` 收车）即收车。复用 `offset_` 既有滚动状态
    /// （经 `apply_offset` 走与滑动帧同一路径），不新增滚动实现。
    /// @param position 落点（窗口逻辑 dp）；`std::nullopt` = 收车。
    /// @return 恒 true：本控件即可滚动祖先，意图到此不再上溯。
    auto on_system_drag_auto_scroll(const std::optional<Point> &position) -> bool override {
        if (!position.has_value()) {
            drag_auto_scroll_.stop();
            // 收车路径没有帧首时刻：取 epoch 作保守下界，保持窗口 / 悬停 / 待兑现滚动在途时
            // needs_frame_tick 恒真，帧计时留给下一次 tick_gestures(now) 按真实时刻裁决。
            if (!glide_.active && !scrollbar_.needs_frame_tick(std::chrono::steady_clock::time_point{})) {
                needs_gesture_tick_ = false;  // 无收位滑动在途：摘除帧计时，回到空闲节流
            }
            return true;
        }
        drag_auto_scroll_.drive(*position);
        needs_gesture_tick_ = true;
        request_frame(false);
        return true;
    }

    /// @brief 滚动偏移只读信号（滚动驱动动画原语）：宿主以纯函数派生视差/进度/淡入淡出。
    ///        懒创建；偏移每次变化（滚轮/滑动帧/程序化）写入。
    /// @note Side-effects: reads state (registers reactive dependency in computed/effect scope)
    /// @return 偏移信号的只读句柄（懒创建后恒有效）。
    [[nodiscard]] auto offset_signal() -> ReadOnlyState<float> {
        if (!offset_state_) {
            offset_state_ = State<float>(offset_);
            published_offset_ = offset_;
        }
        return *offset_state_;
    }

    /// @brief 偏移变更回调（命令式旁听口；与 `offset_signal()` 并存、同一次落位各驱动一次）。
    ///
    /// 存在的理由是**不必进响应式作用域也能收通知**：只读句柄的 `subscribe` 是固定来源订阅，
    /// 而本控件的 `collect_signals` 返回空表（不向控件树暴露该信号），宿主若不想建立响应式派生，
    /// 用这个回调即可把「滚到底了没有」的判断输入直接拿到：偏移**实际落位**时调用一次，参数为新偏移。
    ///
    /// 口径：
    /// - 来源不限——滚轮、滑动帧（每帧一次）、`set_scroll_offset`、无障碍滚动、拖入自动滚边、
    ///   待定偏移与 `restore_key` 落地都经同两条落位路径，故都通知；
    /// - **同值不通知**：两条落位路径都以「夹取后与当前值相同即直接返回」开头，故到底后再请求
    ///   更大的偏移、或重复 set 同一值都不产生回调；
    /// - 主线程、随控件销毁自然失效（回调是本控件成员，无需注销句柄）；传空 `std::function`
    ///   即注销；
    /// - 回调在偏移与新脏标记都已落定之后调用，因此回调内读 `scroll_offset()` 得到的就是刚送出的
    ///   那个值；回调内再次改偏移属正常重入，与外部直接调用入口同一条路径。
    /// @param cb 变更回调（移动接管；空 = 注销）。
    /// @return *this（链式）。
    auto set_on_scroll_changed(std::function<void(float)> cb) -> LazyList & {
        on_scroll_changed_ = std::move(cb);
        return *this;
    }

    /// @brief 最大滚动偏移（内容高 - 视口高，不小于 0）。
    /// @return max(0, content_height() - 视口高)，单位 dp。
    [[nodiscard]] auto max_scroll_offset() const -> float {
        return std::max(0.0F, content_height() - viewport_height_);
    }

    /// @brief 总内容高度。
    /// @return count × item_extent，单位 dp。
    [[nodiscard]] auto content_height() const -> float { return static_cast<float>(count_) * item_extent_; }

    /// @brief 当前可见范围 [first, last)（含 cache_extent 缓冲）。
    /// @return 半开区间；无可视项（空表/零行高/零视口）时为 (0, 0)。
    [[nodiscard]] auto visible_range() const -> std::pair<int, int> {
        if (count_ == 0 || item_extent_ <= 0.0F || viewport_height_ <= 0.0F) {
            return {0, 0};
        }
        const float lo = std::max(0.0F, offset_ - cache_extent_);
        const float hi = offset_ + viewport_height_ + cache_extent_;
        const int first = std::clamp(static_cast<int>(std::floor(lo / item_extent_)), 0, count_);
        const int last = std::clamp(static_cast<int>(std::ceil(hi / item_extent_)), 0, count_);
        return {first, last};
    }

    /// @brief 当前存活（已实例化）的子项数（测试观测点：应远小于 count）。
    /// @return live_ 表大小。
    [[nodiscard]] auto live_item_count() const -> std::size_t { return live_.size(); }

    /// @brief 设置预取缓冲区高度（链式）。
    /// @param extent 缓冲(dp)，负值按 0 处理。
    /// @return *this（链式）。
    auto set_cache_extent(float extent) -> LazyList & {
        cache_extent_ = extent < 0.0F ? 0.0F : extent;
        return *this;
    }

    /// @brief 挂上 / 换掉条目构建器（`LazyRow::set_item_builder` 同族）。
    ///
    /// `ItemBuilder` 是运行时回调、不参与序列化，故 `from_json` 重建出的列表「属性齐备而暂无条目」——
    /// 本接口就是那句「由宿主回填」的落点：宿主要么在此挂 builder，要么直接以带参构造建表。
    /// 赋值后标布局脏，下一帧按当前窗口构建条目。
    /// @param builder 新条目构建器（移动接管）。
    /// @return *this（链式）。
    auto set_item_builder(ItemBuilder builder) -> LazyList & {
        builder_ = std::move(builder);
        mark_needs_layout();
        return *this;
    }

    /// @brief 刷新条目内容：回收全部存活实例，下一帧按**当前构建器**重建可见窗口。
    ///
    /// 与 `set_item_builder`（只换构建器并标布局脏）和 `set_count`（只改总数）的分工是
    /// **动内容 vs 动总数 vs 动来源**：换 builder 或改数据后，已在 `live_` 里的下标会被
    /// `on_layout` 直接复用、不重跑 builder，故「数据变了但行还是旧文本」需要这一枚显式失效。
    /// `set_count` 刻意不承担刷新——它的价值正是「范围内存活条目不重建、内部状态原样保留」。
    ///
    /// 时机口径：本方法**只置位**，回收排在下一帧布局（与刷新语义相关的一切建树动作同在那一帧
    /// 发生）。调用栈内不销毁任何控件：数据回调常常与事件派发同栈，当场回收正在被派发的条目
    /// 是 use-after-free 的形状，故一律推迟。
    ///
    /// 不动的东西：`count` / 滚动偏移 / `restore_key` / snap 配置全部原样（刷新的是内容不是位置）；
    /// 焦点若落在被回收条目上则随之失效，与 `set_count` 的回收**同口径**（`FocusManager` 持弱引用），
    /// 宿主若需保留焦点应先把焦点移到别的条目上。
    /// @note Side-effects: marks layout dirty; live items are recycled on the next layout pass
    /// @note Thread: main-thread only
    auto invalidate_items() -> void {
        invalidate_pending_ = true;
        mark_needs_layout();
        mark_needs_paint();
    }

    /// @brief 滚轮滚动。
    /// @param e 滚轮事件（读 delta_y，写 is_handled/remaining_y）。
    auto on_scroll(ScrollEvent &e) -> void override {
        const float before = offset_;
        set_scroll_offset(offset_ - (e.delta_y * AURORA_SCROLL_STEP));
        e.is_handled = true;
        // 余量回传（嵌套滚动协调）：端点被夹掉的部分上冒给更浅可滚动祖先。
        e.remaining_y = ScrollViewport::remaining_offset(before, offset_, e.delta_y, AURORA_SCROLL_STEP);
        // snap/paging：收位后向条目对齐点短滑动收束（reduce-motion 下直落端点）。
        if (snap_.enabled(viewport_height_)) {
            begin_snap_glide();
        }
    }

    /// @brief 真实滚动控件：滚轮派发时本控件是可滚动目标（最深优先）。
    /// @return 恒为 true。
    [[nodiscard]] auto wants_scroll() const -> bool override { return true; }

    /// @brief 悬停进出通知：浮层档据此定夺滚动条显隐，经典档恒可见、无需帧计时唤醒。
    /// @param entered true = 指针进入本控件（命中链 diff 判定）；false = 离开。
    auto on_hover_change(bool entered) -> void override {
        Widget::on_hover_change(entered);
        if (!scrollbar_.overlay) {
            return;
        }
        scrollbar_.set_pointer_inside(entered);
        needs_gesture_tick_ = true;
        request_frame(false);
    }

    /// @brief 指针事件入口：条带内或拖拽在途时消费事件，新偏移交给既有 apply_offset 路径。
    /// @param e 鼠标事件；命中条时置 `is_handled` 且不再冒泡，未命中条时原样交基类。
    auto on_pointer_event(MouseEvent &e) -> void override {
        const bool was_hovered = scrollbar_.interaction.hovered;
        const auto action = e.action == MouseAction::Press  ? detail::ScrollbarPointerAction::Press
                            : e.action == MouseAction::Move ? detail::ScrollbarPointerAction::Move
                                                            : detail::ScrollbarPointerAction::Release;
        const auto result = scrollbar_.pointer(action, e.local_position);
        if (result.handled) {
            e.is_handled = true;
            if (result.offset_changed) {
                apply_offset(result.offset, /*cancel_glide=*/true);
            }
        } else {
            Widget::on_pointer_event(e);
        }
        if (was_hovered != scrollbar_.interaction.hovered) {
            mark_needs_paint();  // 悬停加粗的进出帧须重绘条带
        }
    }

    /// @brief 无障碍滚动量：{0, 最大偏移, 当前偏移} + 视口高/内容高两量。
    /// 供 UIA `IScrollProvider::get_VerticalViewSize` 按几何算百分比（而非按跨度反解）。
    /// @note Side-effects: reads state
    /// @return `{min=0, max=max_scroll_offset(), position=offset_, viewport=viewport_height_,
    /// content=content_height()}`。
    [[nodiscard]] auto accessibility_scroll() const -> std::optional<AccessibilityScrollRange> override {
        return AccessibilityScrollRange{.min = 0.0,
                                        .max = static_cast<double>(max_scroll_offset()),
                                        .position = static_cast<double>(offset_),
                                        .viewport = static_cast<double>(viewport_height_),
                                        .content = static_cast<double>(content_height())};
    }

    /// @brief 无障碍滚动定位：走 `set_scroll_offset` 既有夹取路径（标布局/绘制脏）。
    /// @param offset 目标偏移（内容坐标，double 来自读屏协议）；越界值按可滚范围夹取。
    /// @note Side-effects: mutates scroll state
    auto accessibility_scroll_to(double offset) -> void override { set_scroll_offset(static_cast<float>(offset)); }

    /// @brief 读屏滚动动作：按一屏（视口高）增量滚动，方向为 down 正 / up 负。
    /// @param req 动作请求：只处理 `ScrollDown`/`ScrollUp`，其余动作转交 `Widget` 基类。
    /// @return 偏移实际变化为 true（基类动作取基类结果）。
    /// @note Side-effects: mutates scroll state
    auto perform_accessibility_action(const AccessibilityActionRequest &req) -> bool override {
        const bool down = req.action == AccessibilityAction::ScrollDown;
        const bool up = req.action == AccessibilityAction::ScrollUp;
        if (!down && !up) {
            return Widget::perform_accessibility_action(req);
        }
        const float dir = down ? 1.0F : -1.0F;
        set_scroll_offset(offset_ + (dir * viewport_height_));
        return true;
    }

    /// @brief 序列化标量属性（行数/行高/偏移/缓冲/保存键/吸附）。
    /// @param props 目标 JSON 对象（基类通用属性先写入）。
    auto serialize_props(Json &props) const -> void override {
        // 先链入基类通用属性。
        Widget::serialize_props(props);
        props.set("count", count_);
        props.set("item_extent", item_extent_);
        props.set("scroll_offset", offset_);
        props.set("cache_extent", cache_extent_);
        props.set("restore_key", restore_key_);
        props.set("snap_extent", snap_.extent);
        props.set("snap_paging", Json{snap_.paging});
        props.set("snap_alignment", Json{std::string{aurora::to_string(snap_.alignment)}});
    }

    /// @brief 从静态 JSON 回填标量属性。虚拟化条目仍持运行时 `ItemBuilder`（不可序列化），
    ///        故重建出的是「属性齐备、暂无条目」的列表——宿主挂上 builder 即照常工作。
    ///        非正值一律按 `Diagnostics::degraded` 降级，判据与构造器逐字一致（避免
    ///        「构造路径夹取、反序列化路径直写」的双标）。
    /// @param props 源 JSON 对象（仅回填存在的标量属性）。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        if (props.contains("count")) {
            const int declared = props.at("count")->as_or<std::int32_t>(0);
            count_ = declared < 0 ? 0 : declared;
        }
        if (props.contains("item_extent")) {
            const auto declared = props.at("item_extent")->as_or<float>(0.0F);
            item_extent_ = declared > 0.0F
                               ? declared
                               : (Diagnostics::degraded("LazyList item_extent is not positive, degraded to 48",
                                                        {.where = "layout"}),
                                  48.0F);
        }
        if (props.contains("cache_extent")) {
            set_cache_extent(props.at("cache_extent")->as_or<float>(0.0F));
        }
        if (props.contains("restore_key")) {
            set_restore_key(props.at("restore_key")->as_or<std::string>(""));
        }
        if (props.contains("snap_extent")) {
            snap_.extent = props.at("snap_extent")->as_or<float>(0.0F);
        }
        if (props.contains("snap_paging")) {
            snap_.paging = props.at("snap_paging")->as_or<bool>(false);
        }
        detail::read_enum_prop<ScrollSnapAlignment>(props, "snap_alignment",
                                                    [this](ScrollSnapAlignment v) { snap_.alignment = v; });
        if (props.contains("scroll_offset")) {
            // 显式偏移优先于 restore_key 恢复（见 maybe_restore_scroll）：记入 pending 待布局后应用。
            pending_offset_ = props.at("scroll_offset")->as_or<float>(0.0F);
            scroll_restored_ = false;
        }
    }

    /// @brief 遍历当前存活子项（滚出窗口的实例已回收，不在遍历范围）。
    /// @param fn 对每个存活子控件调用一次。
    auto for_each_child(const std::function<void(const Widget &)> &fn) const -> void override {
        for (const auto &val : live_ | std::views::values) {
            fn(val.widget());
        }
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        Size self = c.max;
        if (!c.max.has_finite_width()) {
            self.width = 320.0F;
        }
        if (!c.max.has_finite_height()) {
            self.height = 480.0F;
        }
        viewport_height_ = self.height;
        const Theme &theme = inherit_theme(ctx);
        scrollbar_.configure(detail::ScrollbarAxis::Vertical,
                             theme.conventions.scrollbar_mode == ScrollbarMode::Overlay,
                             theme.controls.scrollbar_thickness);
        // 内容高 = count × item_extent，与宽度无关，故一次定夺即可；Classic 溢出时
        // 只为右侧条带收窄条目宽，不改内容高（条几何与 accessibility_scroll 同源）。
        scrollbar_.refresh(content_height(), self.height, offset_, self);
        content_width_ = std::max(1.0F, self.width - scrollbar_.reserve_band());
        const float item_width = content_width_;
        // 滚动位置恢复（首次可滚动布局时生效）——须在计算可见窗口之前，使恢复在本帧即生效。
        maybe_restore_scroll();

        // 条目刷新的落地处：整表回收存活实例，随后按当前窗口与当前 builder 重建。
        // 回收排在这里而不是 `invalidate_items()` 的调用栈内——数据回调常与事件派发同栈。
        if (invalidate_pending_) {
            invalidate_pending_ = false;
            live_.clear();
        }

        // 计算可见窗口并同步存活实例：新进入的构建、滚出的回收
        const auto [first, last] = visible_range();

        // 回收滚出窗口的实例
        for (auto it = live_.begin(); it != live_.end();) {
            if (it->first < first || it->first >= last) {
                it = live_.erase(it);
            } else {
                ++it;
            }
        }
        // 构建新进入窗口的实例
        if (builder_) {
            for (int i = first; i < last; ++i) {
                if (!live_.contains(i)) {
                    Node item = builder_(i);
                    if (item) {
                        item.widget().mount(ctx);
                        live_.emplace(i, std::move(item));
                    }
                }
            }
        }
        // 布局存活实例（固定行高，宽度撑满视口）
        Constraints item_c;
        item_c.min = Size{.width = item_width, .height = item_extent_};
        item_c.max = Size{.width = item_width, .height = item_extent_};
        for (auto &kv : live_) {
            kv.second.widget().set_layout_parent(this);
            kv.second.widget().layout(item_c, ctx);
            const float y = (static_cast<float>(kv.first) * item_extent_) - offset_;
            kv.second.set_bounds(
                Rect{.origin = Point{.x = 0.0F, .y = y}, .size = Size{.width = item_width, .height = item_extent_}});
        }
        return c.constrain(self);
    }

    /// @brief 吸顶覆盖层：把窗口内「已滚过头顶」的 sticky 项按 pin 位压顶绘制于视口顶部，
    ///        后到的头部把先前的向上顶出（与 Scroll 的覆盖层同一语义，虚拟化下只看窗口内项）。
    /// @param p 绘制器（转发给被钉驻项的 paint）。
    /// @param bounds 本控件绘制区域（钉驻矩形以此为基准偏移）。
    /// @param ctx 构建上下文（转发给被钉驻项）。
    /// @note 须在滚动位绘制**之后**调用，钉驻头部才能压在内容之上。
    auto paint_sticky_overlay(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void {
        std::vector<Node *> stickies;  // index 升序（live_ 为有序 map）
        for (auto &kv : live_ | std::views::values) {
            if (kv.widget().is_sticky_header()) {
                stickies.push_back(&kv);
            }
        }
        float stack = 0.0F;
        for (std::size_t i = 0; i < stickies.size(); ++i) {
            Node &node = *stickies[i];
            const float h = std::min(node.bounds().size.height, viewport_height_);
            if (h <= 0.0F || node.bounds().origin.y >= 0.0F) {
                continue;  // 尚未滚过头顶：随窗口正常滚动绘制
            }
            // 顶出规则同 Scroll：下一条 sticky 的视口顶部逼近时，本条被它向上顶出；最后一条到底。
            const float next_top =
                (i + 1 < stickies.size()) ? stickies[i + 1]->bounds().origin.y : viewport_height_ + h;
            const float pin_y = std::min(stack, next_top - h);
            if (pin_y + h <= 0.0F || pin_y >= viewport_height_) {
                continue;  // 已整条离开视口（其位置由顶出它的后继占据）
            }
            node.widget().paint(p,
                                Rect{.origin = Point{.x = bounds.origin.x, .y = bounds.origin.y + pin_y},
                                     .size = Size{.width = content_width_ > 0.0F ? content_width_ : bounds.size.width,
                                                  .height = node.bounds().size.height}},
                                ctx);
            stack = pin_y + h;
        }
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        // 裁剪到视口：软件 Painter 直接写内存缓冲，子项（含 cache 区，局部 y 可能为负或越界）
        // 若绘制坐标溢出缓冲会触发访问越界（0xC0000005）。必须裁剪到视口，与 scroll.h 的
        // ScrollingWidget 一致。
        p.push_clip(bounds);
        for (auto &kv : live_ | std::views::values) {
            const Rect cb = kv.bounds();
            // 完全在视口外的跳过绘制（缓冲区实例保留但不绘制）；用包含性边界判断，
            // 避免浮点边界处（cb 恰好贴边）的行被误绘到视口外。
            if (cb.origin.y + cb.size.height <= 0.0F || cb.origin.y >= bounds.size.height) {
                continue;
            }
            // 已滚过头顶的 sticky 项不在滚动位绘制（其可见性完全由下方覆盖层承载，
            // 跳过条件与 paint_sticky_overlay 的入口条件逐项一致，否则留空洞）。
            if (cb.origin.y < 0.0F && kv.widget().is_sticky_header()) {
                continue;
            }
            const Rect global{.origin = Point{.x = bounds.origin.x + cb.origin.x, .y = bounds.origin.y + cb.origin.y},
                              .size = cb.size};
            kv.widget().paint(p, global, ctx);
        }
        // 覆盖层最后绘制：钉驻头部压在滚动内容之上（与 Scroll 的 blit-后-压顶同序）。
        paint_sticky_overlay(p, bounds, ctx);
        scrollbar_.refresh(content_height(), viewport_height_, offset_, bounds.size);
        paint_scrollbar(p, bounds, ctx);  // 条画在内容之后、容器自身盒内
        p.pop_clip();
    }

    // 滚轮命中：整视口优先返回自身（与 Scroll 一致）。若改回「子项优先」，
    // 光标落在子项（Text）时 hit_test 解析为叶控件，ScrollEvent 派发到叶子后 on_scroll
    // 为空操作，列表永不滚动。指针事件仍走 on_hit_test_chain（保留子项点击命中）。
    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext & /*ctx*/) -> Widget * override {
        return Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size}.contains(local) ? this : nullptr;
    }

    auto on_hit_test_chain(const Point &local, const Rect &bounds, const BuildContext &ctx)
        -> std::vector<HitNode> override {
        // 条带命中即「本容器接管此点」：返回空后代链，基类因 `wants_scroll()` 把自身记入命中链。
        scrollbar_.refresh(content_height(), viewport_height_, offset_, bounds.size);
        if (scrollbar_.hit(local)) {
            return {};
        }
        // 视口钳位与本控件 on_hit_test / on_paint 同口径：点在视口外一律不命中。虚拟化使 live_
        // 里留有视口外的缓存条目（cache_extent 预取），不加钳位时「条目已滚出视口、其覆盖绘制
        // 区却仍被祖先的闸认」⇒ 肉眼不可见的区域变得可点。
        const Rect viewport{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size};
        if (!viewport.contains(local)) {
            return {};
        }
        for (auto &kv : live_ | std::views::values) {
            const Rect cb = kv.bounds();
            // 闸并入条目的追加命中盒：条目内控件的覆盖绘制区（如条目里的展开面板）画在条目盒外，
            // 只按条目盒判定会拿不到点击（与 `Container::on_hit_test_chain` 同口径）。
            if (cb.contains(local) ||
                kv.widget().covers_extra_hit_box(local - cb.origin, ctx, bounds.origin + cb.origin)) {
                const Rect global{
                    .origin = Point{.x = bounds.origin.x + cb.origin.x, .y = bounds.origin.y + cb.origin.y},
                    .size = cb.size};
                std::vector<HitNode> r = kv.widget().hit_test_chain(local - cb.origin, global, ctx);
                if (!r.empty()) {
                    return r;
                }
            }
        }
        return {};
    }

    /// @brief 子树追加命中盒的聚合下降：遍历 live_ 条目（虚拟化子项不在 `child_nodes()` 里）。
    ///
    /// 视口钳位与本控件 `on_hit_test_chain` **逐字同构**——这是「闸认、自身不认」分叉的禁令来源：
    /// 祖先（`Column` 等）问本控件是否覆盖某点时走的正是本入口，此处不钳位则视口外缓存条目的
    /// 面板会被申报出去，而真实派发链上那一点会被 `on_hit_test_chain` 的钳位拒掉，两者分叉。
    /// @param local 待测点（本控件本地坐标）。
    /// @param ctx 构建上下文，原样透传给条目子树。
    /// @param ancestor_offset 本控件原点在视口坐标系中的 y（祖先下降时逐层累加；
    ///        缺省零表示调用方不知全局位置，覆写体须按纯本地几何判定）。
    /// @return 任一条目的子树申报覆盖此点为 true；点在视口外恒 false。
    /// @note Side-effects: pure
    [[nodiscard]] auto covers_descendant_extra_hit_box(const Point &local, const BuildContext &ctx,
                                                       const Point &ancestor_offset) const -> bool override {
        // 视口盒取自身尺寸（与 on_hit_test 的 `bounds.size` 同源：本控件在常规流中的盒即视口）。
        const Rect viewport{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = size()};
        if (!viewport.contains(local)) {
            return false;
        }
        // 与 on_hit_test_chain 同口径：条带区不申报后代覆盖，避免「闸认、自身不认」分叉。
        // 该入口是 const，只读最近一次布局 / 绘制刷新的几何，不在此重算。
        if (scrollbar_.hit(local)) {
            return false;
        }
        // live_ 是 std::map：any_of 直接吃 associative_range，无需物化 values 视图
        // （Node 不可拷贝构造，物化那条路走不通）。
        return std::ranges::any_of(live_, [&local, &ctx, &ancestor_offset](const auto &kv) {
            const Rect cb = kv.second.bounds();
            return kv.second.widget().covers_extra_hit_box(local - cb.origin, ctx, ancestor_offset + cb.origin);
        });
    }

    /// @brief 收位滑动逐帧推进（自驱动 tick，不占 Animator；同 Scroll/Dismissible 模式。步长在本入口
    ///        经 scaled_frame_dt 折算一次，ScrollGlide::tick 只吃折算值——两层都乘会让倍率变平方）。
    ///        与 Scroll 的差异：本控件偏移参与子布局，每滑动帧经 apply_offset 标布局脏，
    ///        由虚拟化窗口重建保证开销仅与可见项数相关。
    /// @param now 本次 tick 的墙钟时刻（推进滑动步进与子控件节拍）。
    auto tick_gestures(std::chrono::steady_clock::time_point now) -> void override {
        Widget::tick_gestures(now);
        if (scrollbar_.tick(now)) {
            mark_needs_paint();  // 浮层档显隐翻转：瞬时切换，同帧两次重绘像素一致
        }
        for (auto &kv : live_ | std::views::values) {
            kv.widget().tick(now);
        }
        if (drag_auto_scroll_.active) {
            tick_drag_auto_scroll(now);  // 拖入自动滚边：Over 态驱动、按帧推进
        }
        // 三者都空闲才摘除共用帧计时，滚动条不得单独掐掉在途的收位滑动或滚边。
        if (!glide_.active && !drag_auto_scroll_.active && !scrollbar_.needs_frame_tick(now)) {
            needs_gesture_tick_ = false;  // 静止后摘除每帧计时，回到空闲节流
            return;
        }
        if (!glide_.active) {
            // 仅自动滚边在途：收位滑动段整段跳过。未激活的 `glide_.tick` 交回的是**陈旧终点**
            // （从未滑动过时为初始 `to == 0`），无条件写回会把滚边本帧刚推进的 offset 盖回那个
            // 旧值——两条驱动共用一次 tick，写段只归激活的那条。判据与 `Scroll::tick_gestures`
            // 同形（本控件此前漏了这一段，故拖文件到列表边缘时列表反而跳回开头）。
            return;
        }
        const double raw =
            glide_last_.has_value() ? std::chrono::duration<double>(now - *glide_last_).count() : (1.0 / 60.0);
        glide_last_ = now;
        // 单一 dt 漏斗：应用内全局时间缩放在此折算一次，`ScrollGlide::tick` 只吃折算后的步长。
        const double dt = scaled_frame_dt(raw);
        if (dt <= 0.0) {
            // 冻结帧的空闲纪律：不推进、不标脏、不请求帧；在途标志与 `glide_last_` 保留，
            // 解冻的那一帧由此续跑（见 `Animator::take_rearm_request`）。与 `Scroll` 同形。
            return;
        }
        float v = glide_.tick(dt);
        // 布局可能在滑动中改变内容/视口尺寸：目标随动夹取，防滑出可滚范围。
        v = std::clamp(v, 0.0F, max_scroll_offset());
        // 本帧抵达终点、无滚边在途且滚动条保持窗口已到期：摘除帧计时。
        if (!glide_.active && !drag_auto_scroll_.active && !scrollbar_.needs_frame_tick(now)) {
            glide_last_.reset();
            needs_gesture_tick_ = false;
        }
        if (v != offset_) {
            apply_offset(v, /*cancel_glide=*/false);
            request_frame(false);  // 活跃帧信号：滑动期逐帧标脏，decide_wait 不误判空闲深睡
        }
    }

  private:
    /// @brief 拖入自动滚边逐帧推进（系统拖放 `Over` 态驱动，见 `on_system_drag_auto_scroll`）。
    ///        经 `apply_offset` 走与滑动帧同一路径（偏移参与子布局，须标布局脏由虚拟化窗口重建）。
    /// @param now 本次 tick 的墙钟时刻（单调时钟），与上一推进时刻求差得本帧 dt。
    auto tick_drag_auto_scroll(std::chrono::steady_clock::time_point now) -> void {
        const std::optional<Rect> box = window_bounds();
        if (!box.has_value()) {
            drag_auto_scroll_.stop();  // 从未布局：无从换算落点，收车
            return;
        }
        const float delta = drag_auto_scroll_.advance(*box, now);
        if (!drag_auto_scroll_.active || delta == 0.0F) {
            return;  // 带外 / 新鲜度超时（advance 已就地收车）或零增量：本帧不推进
        }
        const float target = std::clamp(offset_ + delta, 0.0F, max_scroll_offset());
        if (target == offset_) {
            drag_auto_scroll_.stop();  // 已到可滚边缘：收车（单次拖放不会再有反方向意图）
            return;
        }
        apply_offset(target, /*cancel_glide=*/false);
        request_frame(false);  // 活跃帧信号：滚边期逐帧标脏，decide_wait 不误判空闲深睡
    }

    /// @brief 启动向 snap 对齐点的收位滑动；reduce-motion 下直落端点
    ///        （对齐 `AnimationController::tick` 短路语义：状态与走完一致，只是无中间帧）。
    auto begin_snap_glide() -> void {
        const float target = ScrollViewport::snap_target(offset_, content_height(), viewport_height_, snap_);
        if (target == offset_) {
            return;
        }
        if (current_accessibility_settings().reduce_motion) {
            set_scroll_offset(target);
            return;
        }
        glide_.start(offset_, target);
        needs_gesture_tick_ = true;
        request_frame(false);
    }

    /// @brief 偏移落位的统一实现：夹取 → 赋值 → 写回/发布 → 标脏。
    /// @param offset 期望落位的滚动偏移（像素）；先夹取到 [0, max_scroll_offset()]，
    ///        夹取后与当前偏移相同则直接返回，不写回/发布/标脏。
    /// @param cancel_glide 收位滑动帧须传 `false`——公开入口的「外部程序化跳转作废滑动」语义
    ///        若作用于滑动自身，snap 收位只会推进一帧便冻结在中途。
    auto apply_offset(float offset, bool cancel_glide) -> void {
        const float clamped = std::clamp(offset, 0.0F, max_scroll_offset());
        if (clamped == offset_) {
            return;
        }
        if (cancel_glide) {
            glide_.active = false;
        }
        note_scrollbar_scroll();  // 滚轮 / 拖拽 / 程序化 / 滑动帧统一在此登记浮层保持窗口
        offset_ = clamped;
        scroll_restored_ = true;  // 外部程序化设置 / 用户滚动：视为已就位，不再被键恢复覆盖
        write_back_offset();
        publish_offset();
        mark_needs_layout();
        mark_needs_paint();
        fire_scroll_changed();
    }

    /// @brief 偏移信号写入（仅当宿主索取过 offset_signal() 且值确实变化）。
    ///        用镜像值比较而非 `State::get()`——后者在 effect 作用域会自订阅本控件。
    auto publish_offset() -> void {
        if (!offset_state_ || published_offset_ == offset_) {
            return;
        }
        published_offset_ = offset_;
        offset_state_->set(offset_);
    }

    /// @brief 恢复路径专用：夹取 → 赋值 → 标脏（不写回、不改归属标记）。
    auto apply_restored_offset(float raw) -> void {
        const float clamped = std::clamp(raw, 0.0F, max_scroll_offset());
        if (clamped == offset_) {
            return;
        }
        offset_ = clamped;
        publish_offset();
        mark_needs_layout();
        mark_needs_paint();
        fire_scroll_changed();
    }

    /// @brief 偏移变更回调派发（空回调直接返回；参数与 `scroll_offset()` 同源）。
    ///        两条落位路径（`apply_offset` / `apply_restored_offset`）共用这一处，通知口径只有一份。
    auto fire_scroll_changed() const -> void {
        if (on_scroll_changed_) {
            on_scroll_changed_(offset_);
        }
    }

    /// @brief 首次可滚动布局时按 `restore_key` 恢复滚动位置；内容尚不可滚动则等待下一帧布局。
    ///        经 `deserialize_props` 显式声明的 `scroll_offset`（`pending_offset_`）**优先于**按键
    ///        恢复——前者是树里写明的状态，后者存在的意义正是「树没写时记住位置」（同 `Scroll` / `LazyRow`）。
    auto maybe_restore_scroll() -> void {
        if (scroll_restored_ || max_scroll_offset() <= 0.0F) {
            return;
        }
        if (pending_offset_.has_value()) {
            scroll_restored_ = true;
            const float explicit_offset = *pending_offset_;
            pending_offset_.reset();
            apply_restored_offset(explicit_offset);
            return;
        }
        if (restore_key_.empty()) {
            return;
        }
        scroll_restored_ = true;
        ScrollStorage::instance().claim(restore_key_, this);
        if (const auto stored = ScrollStorage::instance().read(restore_key_); stored.has_value()) {
            apply_restored_offset(*stored);
        }
    }

    /// @brief 位置变化时写回注册表（**仅内存**：落盘由 App 经 `ScrollStorage::sync` + `Preferences::flush` 决定）。
    auto write_back_offset() const -> void {
        if (restore_key_.empty()) {
            return;
        }
        ScrollStorage::instance().write(restore_key_, offset_);
    }

    /// @brief 在内容之后绘制滚动条：轨道凹槽 + 滑块，颜色只经两枚色角色取。
    /// @param p 视口画笔。
    /// @param bounds 本帧自身盒（条几何为局部坐标，须加其原点）。
    /// @param ctx 构建上下文：读取 `scrollbar_thumb` / `scrollbar_track`。
    auto paint_scrollbar(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void {
        if (!scrollbar_.visible()) {
            return;
        }
        const Theme &theme = inherit_theme(ctx);
        const Rect track{.origin = bounds.origin + scrollbar_.geometry.track.origin,
                         .size = scrollbar_.geometry.track.size};
        const Rect thumb{.origin = bounds.origin + scrollbar_.paint_thumb().origin,
                         .size = scrollbar_.paint_thumb().size};
        const float radius = 0.5F * std::min(track.size.width, track.size.height);
        p.fill_rounded_rect(track, radius, theme.roles.scrollbar_track);
        p.fill_rounded_rect(thumb, radius, theme.roles.scrollbar_thumb);
    }

    /// @brief 滚动发生后登记浮层档保持窗口并唤醒一次帧计时；经典档零开销。
    auto note_scrollbar_scroll() -> void {
        if (!scrollbar_.overlay) {
            return;
        }
        scrollbar_.note_scroll();
        needs_gesture_tick_ = true;
        request_frame(false);
    }

    static constexpr float AURORA_SCROLL_STEP = 40.0F;  ///< 每单位滚轮增量对应的 dp

    /// @brief 「末尾」在待定偏移单槽里的表达形态：一枚不可达的大偏移，由首次可滚动布局
    ///        夹到那一时刻的真实 `max_scroll_offset()`。命名而不用裸字面量，是为了让
    ///        `scroll_to_end()` 与 `deserialize_props` 共用同一条路径时读得出意图。
    static constexpr float AURORA_END_OFFSET_SENTINEL = std::numeric_limits<float>::max();

    int count_ = 0;
    ItemBuilder builder_;
    float item_extent_ = 48.0F;
    float offset_ = 0.0F;
    float cache_extent_ = 200.0F;
    float viewport_height_ = 0.0F;
    float content_width_ = 0.0F;  ///< 经典档收缩后的条目宽（钉驻覆盖层同宽，不越到条带里）。
    detail::ScrollbarBinding scrollbar_;  ///< 滚动条几何、交互与显隐状态（四容器共用内核的接线层）。
    std::string restore_key_;  ///< 滚动位置保存键（空 = 不参与恢复）
    std::optional<float> pending_offset_;  ///< 显式反序列化的偏移（优先于 restore_key 恢复）
    bool scroll_restored_ = false;  ///< 是否已就位（恢复过一次 / 用户或外部程序化设置过）
    bool invalidate_pending_ = false;  ///< 条目刷新待落地（invalidate_items 置位，on_layout 消费）
    std::function<void(float)> on_scroll_changed_;  ///< 偏移变更回调（set_on_scroll_changed 安装）
    std::map<int, Node> live_;  ///< 存活实例：index -> Node（按序遍历便于绘制）
    ScrollSnap snap_;  ///< snap/paging 吸附配置（默认关闭）
    ScrollGlide glide_;  ///< snap 收位 / scroll_to 的短滑动时序
    DragAutoScroll drag_auto_scroll_;  ///< 拖入自动滚边状态（系统拖放 Over 态驱动，与收位滑动互不抢占）
    std::optional<std::chrono::steady_clock::time_point> glide_last_;  ///< 上一滑动帧时刻（墙钟差 = dt）
    std::optional<State<float>> offset_state_;  ///< 懒创建的偏移来源（滚动驱动动画原语，经 offset_signal 暴露）
    float published_offset_ = 0.0F;  ///< 最近一次发布的偏移值（镜像，避免回读 get() 误订阅）
};

}  // namespace aurora
