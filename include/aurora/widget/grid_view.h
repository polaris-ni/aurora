#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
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

/// @brief 二维虚拟网格：纵向滚动 + 固定列数 + 固定单元格高度，
/// 仅实例化可见行内的单元格。
///
/// 对标 Flutter `GridView`（`SliverGridDelegateWithFixedCrossAxisCount`）、
/// Qt `QListView`+`setIconSize`、WPF `UniformGrid`+虚拟化。
///
/// 与 `LazyList` 区分：`LazyList` 一维单列；`GridView` 一维索引映射到 (row,col) 二维布局，
/// 适合图库 / 数据卡片网格。当前为固定行高 + 等宽列模式；可变尺寸作为后续增强。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json（标量属性回填；条目须宿主经 `set_item_builder` 挂上）
/// NOLINTNEXTLINE(bugprone-exception-escape): 构造/复制路径的异常（bad_alloc / 宿主 builder 异常）沿栈交给调用方，本库不捕获
class GridView : public Widget {
  public:
    /// @brief 单元格构建器：按一维索引产出节点（运行时回调，不参与序列化）。
    /// @param index 传入的一维条目索引。
    using ItemBuilder = std::function<Node(int index)>;

    /// @brief 默认构造：空数据、1 列占位（保持既有默认行为，避免 0 列除零）。
    /// 重建路径（serialization 工厂）使用此构造——条目由宿主经运行时 builder 回填。
    GridView() : GridView(0, 1, nullptr) {}
    /// @brief 按条目数/列数/单元构建器构造；非法数值降级为默认并记录诊断。
    /// @param count 条目总数，负数按 0 处理。
    /// @param columns 列数，非正数降级为 1（避免除零）。
    /// @param builder 单元格构建器，可为空（由宿主运行时回填）。
    /// @param cell_extent 单元格基准边长（像素），非正数降级为 96。
    GridView(int count, int columns, ItemBuilder builder, float cell_extent = 96.0F)
        : count_(count < 0 ? 0 : count),
          columns_(
              columns > 0
                  ? columns
                  : (Diagnostics::degraded("GridView columns is not positive, degraded to 1", {.where = "layout"}), 1)),
          builder_(std::move(builder)),
          cell_extent_(
              cell_extent > 0.0F
                  ? cell_extent
                  : (Diagnostics::degraded("GridView cell_extent is not positive, degraded to 96", {.where = "layout"}),
                     96.0F)) {
        set_relayout_boundary(true);  // 视口尺寸由父约束决定、不依赖子节点（虚拟化）
    }

    /// @brief 类型名字符串 "GridView"。
    /// @return 静态字符串常量，指向类型名。
    [[nodiscard]] auto type_name() const -> const char * override { return "GridView"; }

    /// @brief 无障碍语义角色：网格按列表处理。
    /// @return 恒为 `AccessibilityRole::List`。
    [[nodiscard]] auto accessibility_role() const -> AccessibilityRole override { return AccessibilityRole::List; }

    /// @brief 静态属性描述符：count/columns/cell_extent/滚动与吸附等标量属性声明。
    /// @return 名为 "GridView"、子策略为 none 的完整描述符。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        return WidgetDescriptor{
            .name = "GridView",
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
                    {.name = "columns",
                     .type = "int",
                     .default_value = "1",
                     .required = true,
                     .note = "Column count",
                     .json_type = "integer",
                     .enum_values = {},
                     .min_value = "1"},
                    {.name = "cell_extent",
                     .type = "float",
                     .default_value = "96.0",
                     .required = false,
                     .note = "Cell height (dp), width = viewport width / column count",
                     .json_type = "number",
                     .enum_values = {},
                     .min_value = "0"},
                    {.name = "scroll_offset",
                     .type = "float",
                     .default_value = "0.0",
                     .required = false,
                     .note = "Vertical scroll offset (dp)",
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
                     .note = "Row snap period (dp); <=0 disables, ignored when snap_paging=true",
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
            .invariants = {"count >= 0", "columns >= 1", "cell_extent > 0"},
            .examples = {"au::GridView(1000, 3, [](int i){ return au::Text(std::to_string(i)); }, 96.0F)"},
        };
    }

    /// @brief 运行时自描述：转发到静态描述符。
    /// @return 与 `describe_static()` 相同的描述符。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 无信号依赖：滚动偏移与存活实例均为运行时内部状态（信号经 `offset_signal` 单独索取）。
    /// @param out 信号输出向量；本控件不向其写入任何信号。
    auto collect_signals([[maybe_unused]] StateSink &out) -> void override {}

    /// @brief 总项数。
    /// @return 构造/反序列化设定的条目总数。
    [[nodiscard]] auto count() const -> int { return count_; }
    /// @brief 列数。
    /// @return 固定列数（构造时已保证 >= 1）。
    [[nodiscard]] auto columns() const -> int { return columns_; }
    /// @brief 当前滚动偏移（dp，内容上移为正）。
    /// @return 内部偏移量 offset_。
    [[nodiscard]] auto scroll_offset() const -> float { return offset_; }
    /// @brief 单元格高度。
    /// @return 固定行高 cell_extent_（dp）。
    [[nodiscard]] auto cell_extent() const -> float { return cell_extent_; }
    /// @brief 存活（已实例化）单元格数。
    /// @return 当前可见窗口（含缓冲）内构建出的节点数量。
    [[nodiscard]] auto live_item_count() const -> std::size_t { return live_.size(); }

    /// @brief 总行数。
    /// @return 按列数向上取整的行数（count 为 0 时是 0）。
    [[nodiscard]] auto row_count() const -> int { return (count_ + columns_ - 1) / columns_; }
    /// @brief 总内容高度。
    /// @return 行数 × 单元格高度（dp）。
    [[nodiscard]] auto content_height() const -> float { return static_cast<float>(row_count()) * cell_extent_; }
    /// @brief 最大滚动偏移。
    /// @return 内容高 - 视口高（不小于 0）；尚未布局时视口高为 0，等于内容高。
    [[nodiscard]] auto max_scroll_offset() const -> float {
        return std::max(0.0F, content_height() - viewport_height_);
    }

    /// @brief 设置滚动偏移（钳制到内容范围；外部跳转语义，会作废进行中的收位滑动）。
    /// @param offset 期望偏移（dp）；越界部分被钳制。
    auto set_scroll_offset(float offset) -> void { apply_offset(offset, /*cancel_glide=*/true); }

    /// @brief snap/paging 吸附（默认关闭，须显式配置）：每次滚轮收位后经短滑动吸附到行对齐点。
    ///        `ScrollSnap::page()` 以视口高为一页；reduce-motion 下直落端点。
    /// @return 吸附配置的常量引用。
    [[nodiscard]] auto snap() const -> const ScrollSnap & { return snap_; }
    /// @brief 替换吸附配置（链式）。
    /// @param snap 新的 ScrollSnap（extent/paging/alignment 等）。
    /// @return 自身引用，便于链式调用。
    auto set_snap(ScrollSnap snap) -> GridView & {
        snap_ = snap;
        return *this;
    }

    /// @brief 程序化滚动到指定偏移（吸附点对齐由 `snap` 或调用方决定；本接口只做夹取）。
    /// @param offset 目标偏移（dp）；先钳制到 `[0, max_scroll_offset()]`。
    /// @param animate 是否经短滑动过渡；false 或 reduce-motion 时直落目标。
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
    /// @return 短滑动时序仍处于活跃状态时为 true。
    [[nodiscard]] auto is_gliding() const -> bool { return glide_.active; }

    /// @brief 拖入自动滚边（系统拖放 `Over` 态由派发器调用，见
    ///        `Widget::on_system_drag_auto_scroll`）：记录落点，帧计时里按侵入深度推进。
    ///
    /// 垂直网格：只对上下边缘带内的落点给速（方向与边缘一致）；落点在带外或传入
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
    /// @return 偏移信号的只读句柄（进程内共享同一来源）。
    [[nodiscard]] auto offset_signal() -> ReadOnlyState<float> {
        if (!offset_state_) {
            offset_state_ = State<float>(offset_);
            published_offset_ = offset_;
        }
        return *offset_state_;
    }

    /// @brief 滚动位置保存键（空 = 不参与恢复；控件重建后据 `app::ScrollStorage` 恢复偏移）。
    /// @return 保存键的常量引用。
    [[nodiscard]] auto restore_key() const -> const std::string & { return restore_key_; }
    /// @brief 设置滚动位置保存键（链式）。
    /// @param key 保存键；空串表示不参与恢复。
    /// @return 自身引用，便于链式调用。
    auto set_restore_key(std::string key) -> GridView & {
        restore_key_ = std::move(key);
        return *this;
    }

    /// @brief 设置视口外预取缓冲（链式；负值夹为 0）。
    /// @param extent 缓冲长度（dp）。
    /// @return 自身引用，便于链式调用。
    auto set_cache_extent(float extent) -> GridView & {
        cache_extent_ = extent < 0.0F ? 0.0F : extent;
        return *this;
    }

    /// @brief 当前可见行范围 [first_row, last_row)（含 cache_extent 缓冲）。
    /// @return 首/末行半开区间；无数据或单元格高/视口高非法时为 {0, 0}。
    [[nodiscard]] auto visible_row_range() const -> std::pair<int, int> {
        if (count_ == 0 || cell_extent_ <= 0.0F || viewport_height_ <= 0.0F) {
            return {0, 0};
        }
        const float lo = std::max(0.0F, offset_ - cache_extent_);
        const float hi = offset_ + viewport_height_ + cache_extent_;
        const int first = std::clamp(static_cast<int>(std::floor(lo / cell_extent_)), 0, row_count());
        const int last = std::clamp(static_cast<int>(std::ceil(hi / cell_extent_)), 0, row_count());
        return {first, last};
    }

    /// @brief 挂上 / 换掉单元格构建器（`LazyRow::set_item_builder` 同族）。
    ///
    /// `ItemBuilder` 是运行时回调、不参与序列化，故 `from_json` 重建出的网格「几何齐备而暂无条目」——
    /// 本接口就是那句「由宿主回填」的落点。赋值后标布局脏，下一帧按当前窗口构建单元格。
    /// @param builder 单元格构建器（按一维索引产出节点）。
    /// @return 自身引用，便于链式调用。
    auto set_item_builder(ItemBuilder builder) -> GridView & {
        builder_ = std::move(builder);
        mark_needs_layout();  // 条目集合变化影响行窗口，须重布局
        return *this;
    }

    /// @brief 滚轮滚动：按 `delta_y × 40dp` 步进偏移，余量回传外层，snap 开启时启动收位滑动。
    /// @param e 滚动事件；置 `is_handled`，`remaining_y` 为端点夹掉后未消费的余量。
    auto on_scroll(ScrollEvent &e) -> void override {
        const float before = offset_;
        set_scroll_offset(offset_ - (e.delta_y * AURORA_SCROLL_STEP));
        e.is_handled = true;
        // 余量回传（嵌套滚动协调）：端点被夹掉的部分上冒给更浅可滚动祖先。
        e.remaining_y = ScrollViewport::remaining_offset(before, offset_, e.delta_y, AURORA_SCROLL_STEP);
        // snap/paging：收位后向行对齐点短滑动收束（reduce-motion 下直落端点）。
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

    /// @brief 序列化：通用属性 + 几何/滚动标量 + snap 三字段。
    /// @param props 目标 JSON 对象。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);  // 先由基类写入通用属性（width/height/show 等）
        props.set("count", count_);
        props.set("columns", columns_);
        props.set("cell_extent", cell_extent_);
        props.set("scroll_offset", offset_);
        props.set("cache_extent", cache_extent_);
        props.set("restore_key", restore_key_);
        props.set("snap_extent", snap_.extent);
        props.set("snap_paging", Json{snap_.paging});
        props.set("snap_alignment", Json{std::string{aurora::to_string(snap_.alignment)}});
    }

    /// @brief 从静态 JSON 回填标量属性。单元格内容仍持运行时 `ItemBuilder`（不可序列化），
    ///        故重建出的是「几何与滚动状态齐备、暂无条目」的网格——宿主挂上 builder 即照常工作。
    ///        非正值一律按 `Diagnostics::degraded` 降级，判据与构造器逐字一致。
    /// @param props 源 JSON 对象；仅读取存在的键，缺失键保持当前值。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);  // 先由基类恢复通用属性
        if (props.contains("count")) {
            const int declared = props.at("count")->as_or<std::int32_t>(0);
            count_ = declared < 0 ? 0 : declared;
        }
        if (props.contains("columns")) {
            const int declared = props.at("columns")->as_or<std::int32_t>(0);
            columns_ =
                declared > 0
                    ? declared
                    : (Diagnostics::degraded("GridView columns is not positive, degraded to 1", {.where = "layout"}),
                       1);
        }
        if (props.contains("cell_extent")) {
            const auto declared = props.at("cell_extent")->as_or<float>(0.0F);
            cell_extent_ = declared > 0.0F
                               ? declared
                               : (Diagnostics::degraded("GridView cell_extent is not positive, degraded to 96",
                                                        {.where = "layout"}),
                                  96.0F);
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

    /// @brief 遍历存活单元格的子控件（供快照/树遍历设施使用）。
    /// @param fn 对每个存活子控件的回调。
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
        // 内容高 = 行数 × cell_extent，与宽度无关，故一次定夺即可；Classic 溢出时
        // 只为右侧条带收窄单元格总宽，条几何与 accessibility_scroll 同源。
        scrollbar_.refresh(content_height(), self.height, offset_, self);
        const float grid_width = std::max(1.0F, self.width - scrollbar_.reserve_band());
        cell_width_ = grid_width / static_cast<float>(columns_);
        // 滚动位置恢复（首次可滚动布局时生效）——须在计算可见窗口之前，使恢复在本帧即生效。
        maybe_restore_scroll();

        const auto [first, last] = visible_row_range();

        // 回收滚出窗口的实例
        for (auto it = live_.begin(); it != live_.end();) {
            const int row = it->first / columns_;
            if (row < first || row >= last) {
                it = live_.erase(it);
            } else {
                ++it;
            }
        }
        // 构建新进入窗口的实例
        if (builder_) {
            for (int r = first; r < last; ++r) {
                for (int col = 0; col < columns_; ++col) {
                    const int idx = (r * columns_) + col;
                    if (idx >= count_) {
                        break;
                    }
                    if (!live_.contains(idx)) {
                        Node item = builder_(idx);
                        if (item) {
                            item.widget().mount(ctx);
                            live_.emplace(idx, std::move(item));
                        }
                    }
                }
            }
        }
        // 布局存活实例
        Constraints cell_c;
        cell_c.min = Size{.width = cell_width_, .height = cell_extent_};
        cell_c.max = Size{.width = cell_width_, .height = cell_extent_};
        for (auto &kv : live_) {
            kv.second.widget().set_layout_parent(this);
            kv.second.widget().layout(cell_c, ctx);
            const int row = kv.first / columns_;
            const int col = kv.first % columns_;
            const float x = static_cast<float>(col) * cell_width_;
            const float y = (static_cast<float>(row) * cell_extent_) - offset_;
            kv.second.set_bounds(
                Rect{.origin = Point{.x = x, .y = y}, .size = Size{.width = cell_width_, .height = cell_extent_}});
        }
        return c.constrain(self);
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        // 裁剪到视口矩形：避免被圆角/裁剪父容器包裹时 Painter 慢路径越界访问
        // （与 LazyList 同类崩溃修复）。
        p.push_clip(bounds);
        for (auto &val : live_ | std::views::values) {
            const Rect cb = val.bounds();
            if (cb.origin.y + cb.size.height < 0.0F || cb.origin.y > bounds.size.height) {
                continue;
            }
            const Rect global{.origin = Point{.x = bounds.origin.x + cb.origin.x, .y = bounds.origin.y + cb.origin.y},
                              .size = cb.size};
            val.widget().paint(p, global, ctx);
        }
        scrollbar_.refresh(content_height(), viewport_height_, offset_, bounds.size);
        paint_scrollbar(p, bounds, ctx);  // 条画在内容之后、容器自身盒内
        p.pop_clip();
    }

    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext &ctx) -> Widget * override {
        (void)ctx;
        // 整视口优先返回自身（与 Scroll / LazyList 一致）：滚轮事件须命中被滚动容器本身，
        // 否则落到子单元格后 on_scroll 为空操作，网格永不滚动。点击 / 指针命中经
        // on_hit_test_chain 递归子节点，不受此处影响。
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
        // 里留有视口外的缓存行，不加钳位时视口外单元格的覆盖绘制区仍会被祖先的闸认。
        const Rect viewport{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size};
        if (!viewport.contains(local)) {
            return {};
        }
        for (auto &val : live_ | std::views::values) {
            const Rect cb = val.bounds();
            // 闸并入单元格的追加命中盒（同 `Container::on_hit_test_chain` 口径）。
            if (cb.contains(local) ||
                val.widget().covers_extra_hit_box(local - cb.origin, ctx, bounds.origin + cb.origin)) {
                const Rect global{
                    .origin = Point{.x = bounds.origin.x + cb.origin.x, .y = bounds.origin.y + cb.origin.y},
                    .size = cb.size};
                std::vector<HitNode> r = val.widget().hit_test_chain(local - cb.origin, global, ctx);
                if (!r.empty()) {
                    return r;
                }
            }
        }
        return {};
    }

    /// @brief 子树追加命中盒的聚合下降：遍历 live_ 单元格（虚拟化子项不在 `child_nodes()` 里）。
    ///
    /// 视口钳位与 `on_hit_test_chain` **逐字同构**（同 `LazyList` 的纪律）：祖先问本控件是否覆盖
    /// 某点时走本入口，不钳位则与派发链分叉。
    /// @param local 待测点（本控件本地坐标）。
    /// @param ctx 构建上下文，原样透传给单元格子树。
    /// @param ancestor_offset 本控件原点在视口坐标系中的 y（祖先下降时逐层累加；
    ///        缺省零表示调用方不知全局位置，覆写体须按纯本地几何判定）。
    /// @return 任一单元格的子树申报覆盖此点为 true；点在视口外恒 false。
    /// @note Side-effects: pure
    [[nodiscard]] auto covers_descendant_extra_hit_box(const Point &local, const BuildContext &ctx,
                                                       const Point &ancestor_offset) const -> bool override {
        const Rect viewport{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = size()};
        if (!viewport.contains(local)) {
            return false;
        }
        // 与 on_hit_test_chain 同口径：条带区不申报后代覆盖，避免「闸认、自身不认」分叉。
        // 该入口是 const，只读最近一次布局 / 绘制刷新的几何，不在此重算。
        if (scrollbar_.hit(local)) {
            return false;
        }
        return std::ranges::any_of(live_, [&local, &ctx, &ancestor_offset](const auto &val) {
            const Rect cb = val.second.bounds();
            return val.second.widget().covers_extra_hit_box(local - cb.origin, ctx, ancestor_offset + cb.origin);
        });
    }

    /// @brief 收位滑动逐帧推进（自驱动 tick，不占 Animator；同 Scroll/LazyList 模式。步长在本入口经
    ///        scaled_frame_dt 折算一次，ScrollGlide::tick 只吃折算值——两层都乘会让倍率变平方）。
    ///        本控件偏移参与子布局，每滑动帧经 apply_offset 标布局脏，
    ///        由虚拟化行窗口保证开销仅与可见行相关。
    /// @param now 本帧时刻（单调时钟），透传给存活子项 tick 并折算收位滑动的帧间隔。
    auto tick_gestures(std::chrono::steady_clock::time_point now) -> void override {
        Widget::tick_gestures(now);
        if (scrollbar_.tick(now)) {
            mark_needs_paint();  // 浮层档显隐翻转：瞬时切换，同帧两次重绘像素一致
        }
        for (auto &val : live_ | std::views::values) {
            val.widget().tick(now);
        }
        if (drag_auto_scroll_.active) {
            tick_drag_auto_scroll(now);  // 拖入自动滚边：Over 态驱动、按帧推进
        }
        // 三者都空闲才摘除共用帧计时，滚动条不得单独掐掉在途的收位滑动或滚边。
        if (!glide_.active && !drag_auto_scroll_.active && !scrollbar_.needs_frame_tick(now)) {
            needs_gesture_tick_ = false;  // 静止后摘除每帧计时，回到空闲节流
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

    static constexpr float AURORA_SCROLL_STEP = 40.0F;

    /// @brief 拖入自动滚边逐帧推进（系统拖放 `Over` 态驱动，见 `on_system_drag_auto_scroll`）。
    ///        经 `apply_offset` 走与滑动帧同一路径（偏移参与子布局，须标布局脏由虚拟化行窗口重建）。
    /// @param now 本帧时刻（单调时钟），与上一推进时刻求差得本帧 dt。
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

    /// @brief 偏移信号写入（仅当宿主索取过 offset_signal() 且值确实变化）。
    ///        用镜像值比较而非 `State::get()`——后者在 effect 作用域会自订阅本控件。
    auto publish_offset() -> void {
        if (!offset_state_ || published_offset_ == offset_) {
            return;
        }
        published_offset_ = offset_;
        offset_state_->set(offset_);
    }

    int count_ = 0;
    int columns_ = 1;
    ItemBuilder builder_;
    float cell_extent_ = 96.0F;
    float cell_width_ = 0.0F;
    float offset_ = 0.0F;
    float cache_extent_ = 200.0F;
    float viewport_height_ = 0.0F;
    detail::ScrollbarBinding scrollbar_;  ///< 滚动条几何、交互与显隐状态（四容器共用内核的接线层）。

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

    std::string restore_key_;  ///< 滚动位置保存键（空 = 不参与恢复）
    std::optional<float> pending_offset_;  ///< 显式反序列化的偏移（优先于 restore_key 恢复）
    bool scroll_restored_ = false;  ///< 是否已就位（恢复过一次 / 用户或外部程序化设置过）
    std::map<int, Node> live_;
    ScrollSnap snap_;  ///< snap/paging 吸附配置（默认关闭）
    ScrollGlide glide_;  ///< snap 收位 / scroll_to 的短滑动时序
    DragAutoScroll drag_auto_scroll_;  ///< 拖入自动滚边状态（系统拖放 Over 态驱动，与收位滑动互不抢占）
    std::optional<std::chrono::steady_clock::time_point> glide_last_;  ///< 上一滑动帧时刻（墙钟差 = dt）
    std::optional<State<float>> offset_state_;  ///< 懒创建的偏移来源（滚动驱动动画原语，经 offset_signal 暴露）
    float published_offset_ = 0.0F;  ///< 最近一次发布的偏移值（镜像，避免回读 get() 误订阅）
};

}  // namespace aurora
