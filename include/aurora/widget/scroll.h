#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "aurora/animation/animator.h"
#include "aurora/app/scroll_storage.h"
#include "aurora/core/accessibility.h"
#include "aurora/core/transform.h"
#include "aurora/environment/build_context.h"
#include "aurora/event/event.h"
#include "aurora/perf/counters.h"
#include "aurora/render/detail/paint_timing.h"
#include "aurora/render/detail/scroll_shift.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/painter.h"
#include "aurora/state/state.h"
#include "aurora/theming/theme_scope.h"  // inherit_theme
#include "aurora/widget/descriptor.h"
#include "aurora/widget/detail/scrollbar.h"
#include "aurora/widget/props.h"
#include "aurora/widget/props_io.h"
#include "aurora/widget/scroll_viewport.h"
#include "aurora/widget/widget.h"

namespace aurora {

/// @brief `Scroll` 的属性权威表：滚轮步长、离屏缓冲倍率、位置保存键与吸附三件套六行常量档；
///        内容子节点与运行时滚动偏移都不入表。
///
/// 六行里只有 `overscan` 是**绘制档**：它决定离屏缓冲的逻辑高度，写入须触发重绘才能按新倍率重建缓冲。
/// `step` 只在滚轮夹取时读取、`restore_key` 只决定偏移往哪个键写回、吸附三行只在收位裁决时读取，
/// 四者都不改几何也不改像素，故无脏档。
///
/// 子节点不入表：它只能随构造移入（`Scroll(Node, ScrollProps)` 或 `Scroll{ Column{...} }`），
/// 构造后换内容走容器自身的 `set_child`。运行时滚动偏移由交互产生、构造期无内容高度可夹取，
/// 是序列化面上的表外键（读写经 `set_offset()` / `offset_y()`，不经属性行）。
///
/// @note Thread: main-thread only
/// @note Side-effects: 写入经宿主链接位标脏；未挂载时是纯 DTO
class ScrollProps : public AbstractProps<ScrollProps> {
  public:
    // ---- 权威表：参数顺序即 schema 顺序 ----

    /// @brief 可空值件：每单位滚轮增量的滚动像素。只在滚轮夹取时读取 ⇒ 无脏档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto step_row() {
        return prop_row<&ScrollProps::step_>("step")
            .fallback(&ScrollProps::step_default)
            .note("Wheel scroll delta (px)");
    }

    /// @brief 可空值件：离屏缓冲上下各留几屏。决定缓冲逻辑高度 ⇒ 绘制档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto overscan_row() {
        return prop_row<&ScrollProps::overscan_>("overscan")
            .paint()
            .fallback(&ScrollProps::overscan_default)
            .note("Off-screen buffer padding in viewport heights above and below (1.0 = 3 viewport-heights total)");
    }

    /// @brief 可空值件：滚动位置保存键（空 = 不参与恢复）。只决定偏移写回哪个键 ⇒ 无脏档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto restore_key_row() {
        return prop_row<&ScrollProps::restore_key_>("restore_key")
            .fallback(&ScrollProps::restore_key_default)
            .note("Scroll position save key (empty = excluded from restore)");
    }

    /// @brief 可空值件：吸附周期（dp）；<=0 关闭，`snap_paging` 为真时忽略 ⇒ 无脏档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto snap_extent_row() {
        return prop_row<&ScrollProps::snap_extent_>("snap_extent")
            .fallback(&ScrollProps::snap_extent_default)
            .bounds("0")
            .note("Snap period (dp); <=0 disables, ignored when snap_paging=true");
    }

    /// @brief 可空值件：分页吸附（以视口高为一页）⇒ 无脏档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto snap_paging_row() {
        return prop_row<&ScrollProps::snap_paging_>("snap_paging")
            .fallback(&ScrollProps::snap_paging_default)
            .note("Paging mode: snap one viewport height per page");
    }

    /// @brief 可空值件：吸附对齐方位（Start/Center/End）⇒ 无脏档。
    /// @return 本行的表行对象。
    [[nodiscard]] static constexpr auto snap_alignment_row() {
        return prop_row<&ScrollProps::snap_alignment_>("snap_alignment")
            .fallback(&ScrollProps::snap_alignment_default)
            .note("Snap alignment (Start/Center/End)");
    }

    /// @brief 权威表本体：本控件全部属性行的元组。
    /// @return 按声明顺序排列的行元组（发射面与序列化面都遍历它）。
    [[nodiscard]] static constexpr auto rows() {
        return make_prop_rows(step_row(), overscan_row(), restore_key_row(), snap_extent_row(), snap_paging_row(),
                              snap_alignment_row());
    }

    // ---- 读面：每行恰一件，六行皆常量档 ⇒ 全部无参 ----

    /// @brief 当前生效的滚轮步长（每单位增量的滚动像素）。
    /// @return 生效步长；未表态时为 16。
    [[nodiscard]] auto step() const -> float { return stated(step_row()); }

    /// @brief 当前生效的离屏缓冲倍率（视口高的倍数）。
    /// @return 生效倍率；未表态时为 1（上下各一屏）。
    [[nodiscard]] auto overscan() const -> float { return stated(overscan_row()); }

    /// @brief 当前生效的滚动位置保存键。
    /// @return 生效键名；未表态时为空串（不参与恢复）。
    [[nodiscard]] auto restore_key() const -> std::string { return stated(restore_key_row()); }

    /// @brief 当前生效的吸附周期（dp）。
    /// @return 生效周期；未表态时为 0（关闭吸附）。
    [[nodiscard]] auto snap_extent() const -> float { return stated(snap_extent_row()); }

    /// @brief 当前是否启用分页吸附。
    /// @return 未表态时为 false（不吸附）。
    [[nodiscard]] auto snap_paging() const -> bool { return stated(snap_paging_row()); }

    /// @brief 当前生效的吸附对齐方位。
    /// @return 未表态时为 `ScrollSnapAlignment::Start`。
    [[nodiscard]] auto snap_alignment() const -> ScrollSnapAlignment { return stated(snap_alignment_row()); }

    // ---- 写面：实参一律裸 T；一次写入即「表态」，未表态才轮到回落点 ----

    /// @brief 装入滚轮步长。
    /// @param value 新的每单位增量像素；非正值由滚动路径的兜底夹取处理。
    /// @return 引用本属性对象，便于链式续写。
    auto set_step(float value) -> ScrollProps & { return assign(step_row(), value); }

    /// @brief 装入离屏缓冲倍率。
    /// @param value 视口高的倍数；0 表示不留上下缓冲。
    /// @return 引用本属性对象，便于链式续写。
    auto set_overscan(float value) -> ScrollProps & { return assign(overscan_row(), value); }

    /// @brief 装入滚动位置保存键。
    /// @param value 新键名；空串是「显式不参与恢复」，与「未表态」同值不同意。
    /// @return 引用本属性对象，便于链式续写。
    auto set_restore_key(const std::string &value) -> ScrollProps & { return assign(restore_key_row(), value); }

    /// @brief 装入吸附周期（dp）。
    /// @param value 新周期；<=0 关闭吸附。
    /// @return 引用本属性对象，便于链式续写。
    auto set_snap_extent(float value) -> ScrollProps & { return assign(snap_extent_row(), value); }

    /// @brief 装入分页吸附开关（以视口高为一页）。
    /// @param value 是否分页吸附。
    /// @return 引用本属性对象，便于链式续写。
    auto set_snap_paging(bool value) -> ScrollProps & { return assign(snap_paging_row(), value); }

    /// @brief 装入吸附对齐方位。
    /// @param value 对齐方位（Start/Center/End）。
    /// @return 引用本属性对象，便于链式续写。
    auto set_snap_alignment(ScrollSnapAlignment value) -> ScrollProps & { return assign(snap_alignment_row(), value); }

    // ---- 回落点提供者：常量档的唯一基线（与迁移前的字段声明处默认值逐值相同） ----

    /// @brief 滚轮步长回落基线。
    /// @return 16.0F。
    [[nodiscard]] static auto step_default() -> float { return 16.0F; }

    /// @brief 离屏缓冲倍率回落基线。
    /// @return 1.0F（上下各一屏）。
    [[nodiscard]] static auto overscan_default() -> float { return 1.0F; }

    /// @brief 保存键回落基线。
    /// @return 空串（不参与滚动位置恢复）。
    [[nodiscard]] static auto restore_key_default() -> std::string { return {}; }

    /// @brief 吸附周期回落基线。
    /// @return 0.0F（关闭吸附）。
    [[nodiscard]] static auto snap_extent_default() -> float { return 0.0F; }

    /// @brief 分页吸附回落基线。
    /// @return false（不吸附）。
    [[nodiscard]] static auto snap_paging_default() -> bool { return false; }

    /// @brief 吸附对齐方位回落基线。
    /// @return `ScrollSnapAlignment::Start`。
    [[nodiscard]] static auto snap_alignment_default() -> ScrollSnapAlignment { return ScrollSnapAlignment::Start; }

  private:
    std::optional<float> step_;  ///< 滚轮步长表态位（px）
    std::optional<float> overscan_;  ///< 离屏缓冲倍率表态位（视口高的倍数）
    std::optional<std::string> restore_key_;  ///< 滚动位置保存键表态位
    std::optional<float> snap_extent_;  ///< 吸附周期表态位（dp）
    std::optional<bool> snap_paging_;  ///< 分页吸附表态位
    std::optional<ScrollSnapAlignment> snap_alignment_;  ///< 吸附对齐方位表态位

    friend class AbstractProps<ScrollProps>;
};

/// @brief 单子滚动容器：在固定视口内裁切内容，按滚轮增量垂直滚动。
///
/// 内容在宽松约束下测量自然尺寸；容器自身取父约束给出的视口尺寸。
///
/// 性能模型（滚动流畅、跟手、不卡顿的关键，滑动窗口缓冲）：
/// - 内容在宽松约束下测量自然尺寸；容器自身取父约束给出的视口尺寸。
/// - 离屏缓冲 `content_` 是**滑动窗口**而非整页：尺寸 = 视口宽 × 视口高 ×(1 + 2×overscan)，
/// 与内容总量解耦（缓冲内存随内容 ×10 不增长）。缓冲以「稳定的内容坐标」录制
/// （子控件的 Display List 缓存不被滚动偏移击穿）。
/// - 滚动只改变下方 `composite` 的平移量，纯滚动帧整页仅一次 blit（平移合成），**不重新栅格化**。
/// - 视口滚出缓冲安全区（上下各 overscan 屏）时才**重锚点并整块重录有界缓冲**；重录频率正比于
/// 滚动距离（每滚约 1 屏触发一次），而非内容总量 —— 这才是正确的复杂度。
/// - 非滚动帧（如自动轮播 banner 标脏）重录同一块有界缓冲（已从上百 MB 降到约 3 屏量级）。
/// 这避免了旧实现把偏移烤进 bounds + 绘制时压裁剪，导致每帧重栅整页内容而卡顿的问题。
///
/// @section scroll_geom 几何与命中契约
///
/// **内容子节点的 `bounds` 是内容坐标**（原点 = 内容左上角，不含滚动偏移），与
/// `on_paint` 录制进离屏缓冲时传入的盒（`origin.y = -buffer_origin_y_`）同一坐标系。
/// 该坐标系是三条路径的共同基准，不可改成视口坐标：
/// - 绘制：`composite` 按 `bounds.origin.y + buffer_origin_y_ - offset_y_` 平移合成；
/// - 命中：`on_hit_test_chain` 把局部命中点 **加上** `offset_y_` 换算回内容坐标再下降；
/// - 吸顶：`collect_stickies` 沿内容子树累加 `bounds().origin.y` 得 `natural_y`，
///   `paint_sticky_overlay` 以 `natural_y >= offset_y_` 判钉驻——若 `bounds` 烘焙了偏移，
///   该判据即失配、吸顶功能坏掉。
///
/// ⚠️ 这与 `LazyList` / `LazyRow` / `GridView` 的模型**不同**：它们让偏移参与子布局，
/// 写的是 `y = index * extent - offset`（视口坐标），命中链因此可直接照抄基类。
/// 两类滚动容器不可互相参照实现。
///
/// 属性面全部经 `ScrollProps` 的读写件访问（本类公有继承它，故 `scroll.set_step(24.0F)` 与
/// `scroll.step()` 都直接可用）；内容子节点不入属性表，只能随构造移入：
/// `Scroll(Node, ScrollProps)` 或 `Scroll{ Column{...} }`。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
///
class Scroll : public Container, public ScrollProps {
  public:
    /// @brief 默认构造：无内容子节点、六行未表态（生效值即回落点），并接线宿主。
    Scroll() { bind(*this); }
    /// @brief 子节点 + 配置块构造：内容子树随构造移入容器，属性接管后接线宿主。
    /// @param child 唯一内容子节点；空节点时保持无内容（`on_paint` 直接返回）。
    /// @param props 滚动属性对象；默认全未表态，生效值即各行回落点。
    explicit Scroll(Node child, ScrollProps props = {}) : ScrollProps(std::move(props)) {
        if (child) {
            children_.push_back(std::move(child));
        }
        bind(*this);
    }
    /// @brief 以属性聚合构造（内容子树另经 `Scroll(Node, ScrollProps)` 交入）。
    /// @param props 滚动属性对象，移动进本实例的 `ScrollProps` 基类子对象。
    explicit Scroll(ScrollProps props) : ScrollProps(std::move(props)) { bind(*this); }
    /// @brief 便捷构造：扁平罗列子项，取首项为唯一子节点（Scroll{ Column{...} }）。
    /// @param kids 子项列表；只消费首项，其余静默忽略（本容器 children_policy = single）。
    Scroll(std::initializer_list<Node> kids) {
        // `std::initializer_list` 无 `empty()`（标准只给 size/begin/end），故以迭代器判空，
        // 而非 clang-tidy 提示的 `empty()`——该形态在 libstdc++/libc++ 下均不可编译。
        if (kids.begin() != kids.end()) {
            children_.push_back(*kids.begin());
        }
        bind(*this);
    }

    /// @brief 运行时可查询的默认属性值（属性表的单一事实来源）。
    /// @return 一份缺省构造的 `ScrollProps`：六行未表态，生效值即该行回落点。
    [[nodiscard]] static auto defaults() -> ScrollProps { return {}; }

    /// @brief 登记需订阅的信号视图：本表六行皆为值形态，没有可登记的来源。
    /// @param out 信号采集出口；本控件不向其写入任何信号。
    auto collect_signals(StateSink &out) -> void override { collect_prop_sources(out); }
    /// @brief 类型名（序列化 / 诊断 / 语义树寻址用）。
    /// @return 固定 `"Scroll"`。
    [[nodiscard]] auto type_name() const -> const char * override { return "Scroll"; }

    /// @brief 运行时自描述（规格附录 B）：属性项全部由权威表发射，控件只补自己的事实。
    /// @return 名为 "Scroll" 的描述表：`properties` 按 `rows()` 点名顺序，无事件，子策略 single。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        auto descriptor = props_descriptor("Scroll");
        descriptor.children_policy = "single";
        descriptor.examples = {"au::Scroll{ au::Column{ au::Text(\"long content\") } }"};
        return descriptor;
    }
    /// @brief 实例自描述：本控件无实例级差异，直接复用静态描述。
    /// @return `describe_static()` 的 WidgetDescriptor（属性表 / children_policy = single）。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 导出当前属性，含运行期滚动位置（AI-first 可观测）。
    /// @param props 输出 JSON 对象（引用，就地写入）：先由基类补通用属性，再写已表态的属性行，
    ///              最后追加 `offset`（= 当前 `offset_y_`，与 LazyList/GridView 同口径，非属性行）。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);
        props_serialize(props);
        props.set("offset", offset_y_);  // 运行时滚动位置（AI-first 可观测；表外键，非属性行）
    }
    /// @brief 从属性 JSON 回填：已表态的属性行逐一还原，`offset` 延迟到首次可滚动布局时应用。
    /// @param props 输入 JSON 对象：表内键按行写入；`offset` 不立即生效——记入 `pending_offset_`
    ///              并复位 `scroll_restored_`，待首次可滚动布局时由 `maybe_restore_scroll` 应用
    ///              （显式偏移优先于 `restore_key` 的存储值）。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        props_deserialize(props);
        if (props.contains("offset")) {
            // 显式偏移优先于 restore_key 恢复（见 maybe_restore_scroll）：记入 pending 待布局后应用。
            pending_offset_ = props.at("offset")->as_or<float>(0.0F);
            scroll_restored_ = false;
        }
    }

    /// @brief Scroll 自行管理离屏内容缓冲，禁用框架对 Scroll 自身的 DL 缓存，
    /// 避免缓存录制依赖会变化的 `content_` 缓冲。
    /// @return 恒为 false。
    [[nodiscard]] auto can_cache_display_list() const -> bool override { return false; }

    /// @brief Scroll 的布局结果可缓存，**仅当其直接内容子控件也可缓存时**。
    ///        原因：Scroll::on_layout 直接调用 `children_[0].widget().layout()`；
    ///        若子控件覆写了 can_cache_layout()=false（on_layout 含时间/状态依赖副作用，
    ///        如骨架→真实内容切换），Scroll 缓存自身布局会跳过 on_layout → 不调用子控件 layout()
    ///        → 子控件的延期逻辑永不触发 → 内容冻结/白屏（Path B 类 bug）。
    ///
    ///        此检查仅针对直接子控件，不向上递归——更远的祖先不受影响（避免 grid_rows 等测试
    ///        因 AppShell 额外 on_layout 调用导致动画状态提前推进）。
    /// @return 无子节点时 true；否则原样取 `children_[0].widget().can_cache_layout()`。
    [[nodiscard]] auto can_cache_layout() const -> bool override {
        if (children_.empty()) {
            return true;
        }
        return children_[0].widget().can_cache_layout();
    }

    /// @brief 后代标脏 ⇒ 离屏内容缓冲失效，下帧重录（区分「内容真变化」与「仅需重新合成」）。
    ///
    /// 取代旧的递归接线（`wire_content_dirty`）：接线是布局时的树**快照**，而 `on_layout` 中
    /// 动态新建的子控件（骨架切换后的 banner / 卡片等自驱动动画）永不在快照内 → 其
    /// `mark_needs_paint` 不会置内容脏 → Scroll 判定「内容未变」只平移合成 → 子树 `on_paint`
    /// 再不执行 → 动画冻结在首帧、骨架永不切成真实内容（白屏类 bug）。`Widget::request_frame`
    /// 的上溯式传播没有快照，动态新建的子树天然被覆盖。
    ///
    /// 后代的 `request_frame` 上溯到 `Window` 汇聚点（`on_subtree_dirty`）时，标记的是**起源控件**
    /// 自身的 `dirty_bounds()`——而离屏缓冲内的后代处于**内容坐标系**，其 `dirty_bounds()` 不等于
    /// Scroll **视口的屏幕坐标**，不会覆盖视口区域 → `present_root` 的增量裁剪把视口排除在外 →
    /// 视口永不重绘（白屏 / 内容冻结）。故此处显式 `mark_needs_paint()`：它经布局父链上溯到 sink 时
    /// 标记的是 **Scroll 自身的视口（窗口坐标）**，保证离屏缓冲重录后合成到屏幕的视口被真正重绘。
    ///
    /// @param origin 触发标脏的后代控件（不含 Scroll 自身）；绘制脏时以它的 `dirty_bounds()` 并入脏带。
    /// @param layout true = 后代布局脏（尺寸/结构可能变，整块重录）；false = 仅绘制脏（局部重录）。
    ///
    /// @note 只响应**后代**：Scroll 自身 `on_scroll` 的 `request_frame(false)` 不经此路径，
    ///       故纯滚动帧仍只平移合成、不重栅 3 屏缓冲（滚动跟手的关键路径不受影响）。
    auto on_descendant_dirty(Widget &origin, bool layout) -> void override {
        if (layout) {
            content_dirty_ = true;  // 布局变化：尺寸/结构可能变，整块重录
        } else {
            // 仅绘制变化（动画后代）：合并其绘制区域（缓冲局部坐标）为脏带，下一帧只重录该带，
            // 避免把整块 3 屏离屏缓冲每帧全量重录（动画标脏拖垮帧率的症结）。
            // origin.dirty_bounds() 处于内容坐标系；本 Scroll 以内容坐标固定录制缓冲
            // （children_[0].paint 传入 bounds.origin=(0,-buffer_origin_y_)），故该盒
            // 即缓冲局部坐标（x∈[0,content_w], y∈[0,buffer_h]），可直接夹到缓冲窗口使用，无需屏幕坐标换算。
            // 用 dirty_bounds() 而非 paint_bounds()：统一焦点环画在后代自身盒外（见 Widget::paint_content），
            // 脏带须含环带，否则该后代失焦后缓冲只重录自身盒，上一帧的环像素残留。
            const Rect ob = origin.dirty_bounds();
            if (has_dirty_band_) {
                const float x0 = std::min(dirty_band_.origin.x, ob.origin.x);
                const float y0 = std::min(dirty_band_.origin.y, ob.origin.y);
                const float x1 = std::max(dirty_band_.right(), ob.right());
                const float y1 = std::max(dirty_band_.bottom(), ob.bottom());
                dirty_band_ =
                    Rect{.origin = Point{.x = x0, .y = y0}, .size = Size{.width = x1 - x0, .height = y1 - y0}};
            } else {
                dirty_band_ = ob;
                has_dirty_band_ = true;
            }
        }
        // 把 Scroll 自身视口标脏：确保其 on-screen 区域被重绘（见上方类注释）。
        // 不递归到自身：本调用发生在后代的 request_frame 遍历中，mark_needs_paint 触发的是
        // 从 Scroll 向上的新一次遍历，不会再次进入 Scroll::on_descendant_dirty。
        mark_needs_paint();
    }

    /// @brief 滚轮事件入口：经共享 ScrollViewport 内核夹取新偏移，并回传端点余量。
    /// @param e 滚动事件（引用，就地改写）：读 `delta_y`；置 `is_handled = true`；
    ///          `remaining_y` 回传被夹掉的余量供嵌套滚动上冒给更浅祖先。
    ///        偏移实际变化时才置 `scrolling_`、写回 `ScrollStorage`、发布偏移信号并只请求
    ///        重绘本视口（不重录内容缓冲）；启用的 snap/paging 在收位后发起短滑动。
    /// @note Side-effects: mutates scroll state, requests a frame
    auto on_scroll(ScrollEvent &e) -> void override {
        // clamp/符号约定走共享 ScrollViewport 内核（与 Widget 基类 Overflow::Scroll 一致）。
        const float before = offset_y_;
        const float unit = step();
        const float target = ScrollViewport::clamp_offset(offset_y_, e.delta_y, unit, content_h_, viewport_h_);
        e.is_handled = true;
        note_scrollbar_scroll();  // 浮层档：滚动后保持窗口，由帧首注入的 now 兑现
        // 余量回传（嵌套滚动协调）：端点被夹掉的部分上冒给更浅可滚动祖先。
        e.remaining_y = ScrollViewport::remaining_offset(before, target, e.delta_y, unit);
        if (target != offset_y_) {
            offset_y_ = target;
            // 仅请求重绘本视口、不触发子树缓存失效：滚动不改内容，只改下方 composite 平移量，
            // 复用已录制的离屏内容缓冲，整页仅一次 blit → 跟手、不卡顿。
            scrolling_ = true;
            scroll_restored_ = true;  // 用户主动滚动：放弃尚未生效的键恢复
            write_back_offset();
            publish_offset();
            request_frame(false);
        }
        // snap/paging：收位后向条目对齐点短滑动收束（reduce-motion 下直落端点）。
        if (snap_config().enabled(viewport_h_)) {
            begin_snap_glide();
        }
    }

    /// @brief 真实滚动控件：滚轮派发时本控件是可滚动目标（最深优先）。
    /// @return 恒为 true。
    [[nodiscard]] auto wants_scroll() const -> bool override { return true; }

    /// @brief 程序化滚动（供测试 / 无障碍 / 外部控制器驱动），delta_y 正方向为向上滚动。
    ///        覆写 `Widget::scroll_by`（基类为虚，避免同名隐藏非虚函数）。
    /// @param delta_y 滚动增量，按 `step` 换算后由 `on_scroll` 统一夹取（端点外余量上冒）。
    /// @return 偏移是否实际变化（未布局 / 已在端点时为 false）。
    auto scroll_by(float delta_y) -> bool override {
        ScrollEvent e;
        e.delta_y = delta_y;
        const float before = offset_y_;
        on_scroll(e);
        return offset_y_ != before;
    }
    /// @brief 当前滚动偏移（内容坐标下视口顶的位置）。
    /// @return `offset_y_`，未经额外夹取（布局后由滚动路径保证在 `[0, 内容高−视口高]` 内）。
    [[nodiscard]] auto offset_y() const -> float { return offset_y_; }

    /// @brief 无障碍滚动量：{0, 内容量−视口量, 当前偏移} + 视口高/内容高两量。
    ///
    /// 供读屏驱动滚动（UIA `IScrollProvider` / AT-SPI2 `Component.ScrollTo` /
    /// macOS `accessibilityPerformScrollToVisible`）；不可滚时 max = 0，桥据此不暴露滚动 pattern。
    /// `viewport`/`content` 直接取自布局期已知量，供 `get_VerticalViewSize` 按几何算百分比。
    /// @note Side-effects: reads state
    /// @return `{min = 0, max = max(0, content_h_ − viewport_h_), position = offset_y_,
    ///          viewport = viewport_h_, content = content_h_}`。
    [[nodiscard]] auto accessibility_scroll() const -> std::optional<AccessibilityScrollRange> override {
        const float max_offset = std::max(0.0F, content_h_ - viewport_h_);
        return AccessibilityScrollRange{.min = 0.0,
                                        .max = static_cast<double>(max_offset),
                                        .position = static_cast<double>(offset_y_),
                                        .viewport = static_cast<double>(viewport_h_),
                                        .content = static_cast<double>(content_h_)};
    }

    /// @brief 无障碍滚动定位：走 `set_offset` 既有夹取路径（不标布局脏）。
    /// @param offset 目标偏移（内容坐标，double 来自读屏协议）；越界值按可滚范围夹取。
    /// @note Side-effects: mutates scroll state
    auto accessibility_scroll_to(double offset) -> void override {
        (void)set_offset(static_cast<float>(offset));
        mark_needs_paint();
    }

    /// @brief 读屏滚动动作：按自身 step 换算「一屏」增量（比基类的通用估算精确）。
    /// @param req 动作请求：只处理 `ScrollDown`/`ScrollUp`（按 `viewport_h_ / step` 换算屏数，
    ///            方向为 down 负 / up 正），其余动作原样转交 `Container`。
    /// @return 偏移实际变化为 true（转交基类的动作则取基类结果）。
    /// @note Side-effects: mutates scroll state
    auto perform_accessibility_action(const AccessibilityActionRequest &req) -> bool override {
        const bool down = req.action == AccessibilityAction::ScrollDown;
        const bool up = req.action == AccessibilityAction::ScrollUp;
        if (!down && !up) {
            return Container::perform_accessibility_action(req);
        }
        const float raw_step = step();
        const float unit = raw_step > 0.0F ? raw_step : 16.0F;
        const float delta = (down ? -1.0F : 1.0F) * (viewport_h_ / unit);
        return scroll_by(delta);
    }

    /// @brief 程序化设置滚动偏移（返回是否实际变化）：夹取到 `[0, 内容高 - 视口高]`。
    ///
    /// 与 `scroll_by` 同一符号约定（offset 增大 = 内容上移、露出下方内容）。契约（与
    /// `LazyList::set_scroll_offset` 的差异见 specification/03-layout-render.md §8.1）：
    /// - **不标布局脏**：偏移不参与子布局（内容以稳定内容坐标录制，子控件 bounds 不随偏移变化）；
    /// - **不置 `content_valid_ = false`**：大跳越出已录制窗口时，由 `on_paint` 的
    ///   `!in_buffer → reanchor` 分支整块/条带重录兜底，无需在此强制整块重录；
    /// - 内容/视口尚未确定（未布局过）时夹到 0 并返回 `false`——调用方（如 `restore_key` 恢复）
    ///   须等到「首次可滚动布局」再调用。
    ///
    /// @param offset 期望偏移（可越界，内部按 `[0, 内容高 − 视口高]` 夹取）。
    /// @return 夹取后的目标与当前偏移不同（即发生移动）时为 true；未布局或已在目标处为 false。
    auto set_offset(float offset) -> bool {
        const float target = ScrollViewport::clamp_offset(offset, 0.0F, step(), content_h_, viewport_h_);
        if (target == offset_y_) {
            return false;
        }
        glide_.active = false;  // 外部程序化跳转：作废进行中的收位滑动
        note_scrollbar_scroll();  // 滚动条翻页 / 拖拽 / 无障碍定位同样走保持窗口
        offset_y_ = target;
        scroll_restored_ = true;  // 外部程序化设置：视为已就位，不再被键恢复覆盖
        write_back_offset();
        publish_offset();
        // 只请求重绘本视口：滚动不改内容，越窗跳转由重锚点路径重录（见上）。
        request_frame(false);
        return true;
    }

    /// @brief 程序化滚动到指定偏移（snap 关闭时即普通夹取目标）。
    /// @param offset 目标偏移；先夹到 `[0, 内容高 − 视口高]`，越界值按端点就位。
    /// @param animate true = 经收位滑动过渡（reduce-motion 下自动直落端点）；false = 立即就位。
    /// @return 目标与当前偏移不同（即发生了移动或启动滑动）时为 true。
    /// @note Side-effects: mutates scroll state
    auto scroll_to(float offset, bool animate = true) -> bool {
        const float target = std::clamp(offset, 0.0F, std::max(0.0F, content_h_ - viewport_h_));
        if (target == offset_y_) {
            return false;
        }
        if (!animate || current_accessibility_settings().reduce_motion) {
            return set_offset(target);
        }
        note_scrollbar_scroll();  // 程序化滑动同样刷新浮层档保持窗口
        scroll_restored_ = true;  // 同 set_offset：外部程序化设置视为已就位
        glide_.start(offset_y_, target);
        needs_gesture_tick_ = true;
        request_frame(false);
        return true;
    }

    /// @brief 滚动偏移只读信号（滚动驱动动画原语）：宿主以纯函数派生视差/进度/淡入淡出。
    ///        懒创建；偏移每次变化（滚轮/拖拽/滑动帧/程序化）写入。
    /// @note Side-effects: reads state (registers reactive dependency in computed/effect scope)
    /// @return 该偏移信号的只读句柄（首次调用时按当前 `offset_y_` 懒建来源）。
    [[nodiscard]] auto offset_signal() -> ReadOnlyState<float> {
        if (!offset_state_) {
            offset_state_ = State<float>(offset_y_);
            published_offset_ = offset_y_;
        }
        return *offset_state_;
    }

    /// @brief 是否正处于收位/程序化滑动中（测试与帧调度观测点）。
    /// @return `glide_.active`；滑动抵达终点的那一帧之后即为 false。
    [[nodiscard]] auto is_gliding() const -> bool { return glide_.active; }

    /// @brief 拖入自动滚边（系统拖放 `Over` 态由派发器调用，见
    ///        `Widget::on_system_drag_auto_scroll`）：记录落点，帧计时里按侵入深度推进。
    ///
    /// 垂直滚动容器：只对上下边缘带内的落点给速（方向与边缘一致）；落点在带外或传入
    /// `std::nullopt`（`Leave` / `Drop` 收车）即收车。复用 `offset_y_` / `content_h_` 既有
    /// 滚动状态，不新增滚动实现。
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

    /// @brief 指针事件入口：条带内或拖拽在途时消费事件，新偏移交给既有 set_offset 路径。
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
                (void)set_offset(result.offset);
            }
        } else {
            Widget::on_pointer_event(e);
        }
        if (was_hovered != scrollbar_.interaction.hovered) {
            mark_needs_paint();  // 悬停加粗的进出帧须重绘条带
        }
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        // 垂直滚动容器的内容宽度应受视口宽度约束，避免子节点返回 inf 宽度，
        // 导致离屏内容缓冲尺寸计算出现 lround(inf) 等未定义行为而大面积黑块。
        const float viewport_w = [this, &c]() -> float {
            if (c.max.width != Size::infinity().width) {
                return c.max.width;
            }
            return (viewport_w_ > 0.0F) ? viewport_w_ : 1.0F;
        }();

        const Theme &theme = inherit_theme(ctx);
        scrollbar_.configure(detail::ScrollbarAxis::Vertical,
                             theme.conventions.scrollbar_mode == ScrollbarMode::Overlay,
                             theme.controls.scrollbar_thickness);

        // 满宽排一次、先判溢出，再决定是否为经典档的条收窄内容列。反过来先收窄会产生
        // 假阳性条：满宽放得下、收窄后换行变多反而溢出，条凭空出现还把内容无谓收窄。
        const auto measure = [this, &ctx](float width) -> Size {
            if (children_.empty()) {
                return Size{.width = width, .height = 0.0F};
            }
            Constraints cc;
            cc.min = Size{.width = width, .height = 0.0F};
            cc.max = Size{.width = width, .height = Size::infinity().height};
            return children_[0].widget().layout(cc, ctx);
        };
        Size content = measure(viewport_w);
        const float vh = (c.max.height != Size::infinity().height) ? c.max.height : content.height;
        const Size self_box{.width = viewport_w, .height = vh};
        scrollbar_.refresh(content.height, vh, offset_y_, self_box);
        const float band = scrollbar_.reserve_band();
        if (band > 0.0F) {
            // 最坏两次测量且只在真溢出时发生；条几何一律取重排后的最终内容高，
            // 与 accessibility_scroll() 申报的 content 同源，不取测量中间值。
            content = measure(std::max(1.0F, viewport_w - band));
        }
        if (!children_.empty()) {
            // 几何权威写入 Node::bounds_（内容坐标，见类注释「几何与命中契约」）：
            // 命中链按此盒下降并自行换算偏移。不写则内容子树停留在默认零盒，
            // 其内按钮/输入框一个都点不到，且命中链只剩本控件（点击被容器吞掉）。
            children_[0].set_bounds(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = content});
        }
        // 内容尺寸变化 → 离屏缓冲失效，下帧整体重建；视口尺寸变化不影响内容缓冲。
        if (content.width != content_w_ || content.height != content_h_) {
            content_valid_ = false;
        }
        content_h_ = content.height;
        content_w_ = content.width;
        scrollbar_.refresh(content_h_, vh, offset_y_, self_box);
        // 吸顶节点发现（布局帧一次，绘制帧 O(1) 短路）：树形变化必经布局，缓存不会漏新头部。
        sticky_nodes_.clear();
        collect_stickies(children_, 0.0F, sticky_nodes_);

        viewport_h_ = vh;
        viewport_w_ = viewport_w;
        // 内容脏由 on_descendant_dirty 结构式接收（后代 request_frame 沿布局父链上溯），
        // 此处无需接线——旧的 wire_content_dirty 快照式接线漏掉 on_layout 中动态新建的子控件。
        // 恢复滚动位置（延迟到内容/视口确定之后；内容尚不可滚动时继续等待下一帧布局）。
        maybe_restore_scroll();
        return c.constrain(Size{.width = viewport_w, .height = vh});
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        p.push_clip(bounds);
        if (children_.empty()) {
            p.pop_clip();
            return;
        }
        ensure_content_buffer(ctx);
        if (content_ == nullptr || content_->width() <= 0) {
            p.pop_clip();
            return;
        }
        // 计量：滑动窗口离屏缓冲的常驻字节数（RGBA8888）。缓冲尺寸 = 视口宽 × 视口高×(1+2×overscan)，
        // 与内容总量无关（内容 ×10 时缓冲不增长），这是「整页缓冲 → 滑动窗口」优化的直接验收锚点，
        // 不埋点就没有优化前的对照读数。
        AURORA_PROFILE_COUNT(scroll_buffer_bytes, static_cast<std::uint64_t>(content_->width()) *
                                                      static_cast<std::uint64_t>(content_->height()) * 4U);

        // 滑动窗口逻辑高（与 ensure_content_buffer 一致）：视口高 ×(1 + 2×overscan)，
        // 与内容总量解耦。必须用逻辑 dp（viewport_h_ 系列），不得取 content_->height()
        // （那是设备像素，scale≠1 时会把物理高误当逻辑高算入 max_origin/reanchor/clear/裁剪）。
        const float scan = overscan();
        const float buffer_h = viewport_h_ * (1.0F + (2.0F * scan));
        const float overscan_h = viewport_h_ * scan;
        const float max_origin = std::max(0.0F, content_h_ - buffer_h);
        // 视口是否仍完全落在已录制的缓冲窗口 [origin, origin+buffer_h] 内（纯 blit 的前提）。
        const bool in_buffer =
            offset_y_ >= buffer_origin_y_ && (offset_y_ + viewport_h_) <= (buffer_origin_y_ + buffer_h);
        // 增量重绘触发条件：内容缓冲有效，且滚动偏移自上次绘制后发生变化（滚轮 / 程序化跳转 /
        //  收位滑动）或视口脱离缓冲窗口。视口仍在缓冲窗口内时**不搬移缓冲**：新进视口的行段按
        //  内容坐标原位补绘，锚点保持不动，每帧省掉一次整屏 `memmove`，只有视口逼近缓冲边缘才
        //  真正重锚一次。重锚点只搬移新视口内能由**旧视口像素**覆盖的行段
        //  （`detail::ScrollShiftAccess`），覆盖不到的前导条带按段重绘；视口之外的缓冲行从不参与
        //  合成，不搬移（整块搬 3 屏时其中 2 屏是纯带宽浪费）。短内容（max_origin==0）永不重锚点，
        //  走 blit 只做平移合成（最廉价）。
        //  content_valid_ 是增量路径的前提：缓冲刚重建/内容尺寸变化时里面没有可复用像素，
        //  此时若走增量只绘条带会漏画其余部分，必须回落整块重录。
        // 重录策略（同一帧可叠加）：
        //  ① 整块重录：缓冲无效（首建/尺寸变化/刚 resize）或后代布局标脏（content_dirty_）。
        //  ② 增量重绘：偏移变化——视口在缓冲内原位补绘新进行段，逼近边缘时才搬移重锚（见下方注释）。
        //  ③ 局部重录：后代仅绘制标脏（动画）——只重录合并脏带（按本帧锚点位移换算到新锚点），
        //     与 ② 同帧时两者都做，其余缓冲像素经下方 blit 复用。
        //  ④ 其余（缓冲有效、内容未变、非增量重绘、无脏带）仅平移合成（blit），不重栅。
        // 全局光栅状态世代（AA 模式 / 默认字体，见 FontEngine::raster_generation）：content_ 把整棵
        // 子树的光栅结果固化在录制那一刻，而 mark_needs_paint 只沿父链向上失效、不触及后代缓存，故世代
        // 是「缓冲内旧光栅是否过期」的唯一 O(1) 判据。世代不匹配一律整块重录，避免回放切换 AA 前的旧
        // 光栅（表现为「F6 切了没变化、直到某子控件标脏时局部才零星刷新」）。
        const std::uint64_t raster_gen = render::FontEngine::raster_generation();
        bool whole_redraw = !content_valid_ || content_dirty_ || content_raster_gen_ != raster_gen;
        // 原位补绘要求 blit 的物理位移是整数（纯平移映射），否则映射会与「搬移 + 前导条带」路径
        // 分叉（合成按 floor 取最近源行），故亚像素偏移与缩放比不成整数时仍走逐帧重锚。
        const float sc_content = content_->scale();
        const bool offset_changed = content_valid_ && !whole_redraw && offset_y_ != last_painted_offset_y_;
        const bool aligned_now =
            std::round((buffer_origin_y_ - offset_y_) * sc_content) == (buffer_origin_y_ - offset_y_) * sc_content;
        // 既有重锚路径的 blit 位移恒为 -overscan，须同为整数才能与既有像素基线同口径。
        const bool aligned_anchor = std::round(-overscan_h * sc_content) == (-overscan_h * sc_content);
        const bool defer_shift = offset_changed && in_buffer && aligned_now && aligned_anchor;
        const bool moved = content_valid_ && !whole_redraw && (offset_changed || !in_buffer);
        const bool recenter = moved && !defer_shift;
        float delta = 0.0F;
        float new_origin = buffer_origin_y_;
        if (recenter) {
            new_origin = std::clamp(offset_y_ - overscan_h, 0.0F, max_origin);
            delta = buffer_origin_y_ - new_origin;  // 逻辑 dp：旧像素相对新锚点的位移（>0=下移，露出顶条带）
        }
        // 脏带坐标是「上次绘制所用锚点」下的缓冲局部坐标；本帧若重锚点，先按 delta 换到新锚点。
        // 重锚点后只有当前视口行会被后续帧读取（搬移源 = 旧视口行），故脏带夹到视口行段：
        // 视口外的动画更新不必重绘，等其滚入视口时由前导条带按段绘出。
        Rect band;
        bool band_redraw = false;
        if (has_dirty_band_ && !whole_redraw) {
            Rect b = dirty_band_;
            b.origin.y += delta;
            b.origin.x = std::max(0.0F, b.origin.x - 1.0F);  // 外扩 1dp 吸收圆角 AA / dp→物理取整
            b.origin.y = std::max(0.0F, b.origin.y - 1.0F);
            const float bx1 = std::min(content_w_, b.right() + 1.0F);
            const float by1 = std::min(buffer_h, b.bottom() + 1.0F);
            b = Rect{
                .origin = Point{.x = b.origin.x, .y = b.origin.y},
                .size = Size{.width = std::max(0.0F, bx1 - b.origin.x), .height = std::max(0.0F, by1 - b.origin.y)}};
            if (b.size.width > 0.0F && b.size.height > 0.0F) {
                const float band_origin = moved ? new_origin : buffer_origin_y_;
                const float vp_top = offset_y_ - band_origin;
                const float vy0 = std::max({0.0F, vp_top, b.origin.y});
                const float vy1 = std::min({buffer_h, vp_top + viewport_h_, b.bottom()});
                if (vy1 > vy0) {
                    band = Rect{.origin = Point{.x = b.origin.x, .y = vy0},
                                .size = Size{.width = b.size.width, .height = vy1 - vy0}};
                    band_redraw = true;
                }
            } else {
                content_dirty_ = true;  // 脏带无效/越界：保守降级整块重录
                whole_redraw = true;
            }
        }
        const bool reanchor = recenter && !whole_redraw;
        const bool inplace = moved && !recenter && !whole_redraw;
        const bool need_redraw = whole_redraw || band_redraw || reanchor || inplace;
        // [性能排查] 累积计数：本帧「整块/脏带/重锚重录」vs「仅平移合成」，归因滚动缓冲开销。
        auto &pt = detail::paint_timing();
        if (!need_redraw) {
            pt.scroll_r_blit++;
        } else if (whole_redraw) {
            pt.scroll_r_whole++;
        } else if (reanchor || inplace) {
            pt.scroll_r_reanchor++;  // 增量重绘帧数（重锚搬移或锚点不动的原位补绘）
        } else {
            pt.scroll_r_band++;
        }
        // 渲染前清脏（时序与 present_root 一致）：下方重录会调用内容子树的 paint，自驱动动画
        // （骨架微光、banner 入场/轮播）在其 on_paint 内 mark_needs_paint 以驱动下一帧，该标记经
        // on_descendant_dirty 置回 content_dirty_ / 合并脏带。若在重录之后才清零（旧逻辑），本次录制
        // 期间产生的新脏会被一并擦掉 → 下一帧判定「内容未变」仅平移合成 → 子树 on_paint 永不再执行 →
        // 自驱动动画冻结在首帧（白屏）。
        content_dirty_ = false;
        has_dirty_band_ = false;
        // need_redraw 为假时（缓冲有效、内容未变、非重锚、无脏带）无论是否滚动都只做下方平移合成（blit），不重栅。
        if (need_redraw) {
            if (whole_redraw) {
                // 整块重录（首建 / 内容尺寸变化 / 子控件布局标脏）：锚点重对齐到视口，全窗口重录。
                // 锚点必须重新对齐到当前视口：缓冲失效时旧 origin 可能与 offset_y_ 相距甚远
                // （如已滚到中段后内容尺寸变化触发重建），沿用旧 origin 会把视口落到缓冲窗口
                // 之外而整片空白。重算后视口必然落在 [origin, origin+buffer_h] 内。
                buffer_origin_y_ = std::clamp(offset_y_ - overscan_h, 0.0F, max_origin);
                // 先清零（子控件常以半透明内容自绘，若不先清，新帧半透明像素会与上帧残留 source-over
                // 叠加，阴影/黑边逐帧累积致黑）；再按 -buffer_origin_y_ 偏移把子控件绘制进缓冲，
                // 仅缓冲窗口 [buffer_origin_y_, +buffer_h] 内的内容被录制。
                content_->clear_rect(
                    Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = content_w_, .height = buffer_h}});
                content_->push_clip(
                    Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = content_w_, .height = buffer_h}});
                children_[0].widget().paint(*content_,
                                            Rect{.origin = Point{.x = 0.0F, .y = -buffer_origin_y_},
                                                 .size = Size{.width = content_w_, .height = content_h_}},
                                            ctx);
                content_->pop_clip();
                content_valid_ = true;
                content_raster_gen_ = raster_gen;  // 整块重录后全缓冲统一为当前光栅世代
                valid_lo_ = 0.0F;  // 整块重录后缓冲每一行都与当前锚点一致
                valid_hi_ = buffer_h;
            } else {
                const float sc = content_->scale();
                const int h_px = content_->height();
                auto to_px = [sc, h_px](float dp) {
                    return std::clamp(static_cast<int>(std::lround(dp * sc)), 0, h_px);
                };
                // 视口内覆盖不到的行段重绘（重锚时的前导条带 / 原位补绘时的新进视口行）：
                // 两端各外扩 1 物理像素吸收 dp→px 取整差；外扩落在仍有效的旧像素上，须先归零
                // 基底再重绘（否则半透明内容二次叠加变黑）。
                auto repaint_rows = [&](int y0, int y1) {
                    y0 = std::max(0, y0);
                    y1 = std::min(h_px, y1);
                    if (y1 <= y0) {
                        return;
                    }
                    const Rect strip{.origin = Point{.x = 0.0F, .y = static_cast<float>(y0) / sc},
                                     .size = Size{.width = content_w_, .height = static_cast<float>(y1 - y0) / sc}};
                    content_->clear_rect(strip);
                    content_->push_clip(strip);
                    {
                        // 局部条带是 partial clip：与 Window 脏区裁剪绘制同一纪律，必须抑制
                        // Display List 的录制/回放，否则 ① 命中旧 DL 时回放的是按旧条带裁剪过的
                        // 命令集，新条带缺内容；② 未命中时整棵子树重录，条带重绘退化为全树录制。
                        const bool prev_skip = content_->skip_dl_record();
                        content_->set_skip_dl_record(true);
                        children_[0].widget().paint(*content_,
                                                    Rect{.origin = Point{.x = 0.0F, .y = -buffer_origin_y_},
                                                         .size = Size{.width = content_w_, .height = content_h_}},
                                                    ctx);
                        content_->set_skip_dl_record(prev_skip);
                    }
                    content_->pop_clip();
                };
                if (reanchor) {
                    // 增量重锚：只有新视口内能由「旧视口像素」覆盖的行段需要搬移
                    // （Painter::shift_pixels 整块搬 3 屏，其中 2 屏从不参与合成）；覆盖不到的
                    // 前导行段按段重绘。旧做法是整块 memmove，再在缓冲边缘补画让出的条带。
                    buffer_origin_y_ = new_origin;
                    const int shift_px = static_cast<int>(std::lround(delta * sc));
                    const float b0_new = offset_y_ - new_origin;  // 新锚点下视口顶（缓冲行）
                    // 位移取整为 0（亚像素）时不做像素搬移，映射按恒等处理；否则旧有效行段整体
                    // 平移 delta 后与新视口取交。`valid_lo_/hi_` 记录当前锚点下仍可读的行段：
                    // 整块重录后为整块缓冲，发生行搬移后收窄为新视口，再随后续条带重绘扩展。
                    const float cov_off = shift_px != 0 ? delta : 0.0F;
                    const float cov_lo = std::max(b0_new, valid_lo_ + cov_off);
                    const float cov_hi = std::min(b0_new + viewport_h_, valid_hi_ + cov_off);
                    int cov_lo_px = to_px(cov_lo);
                    int cov_hi_px = to_px(cov_hi);
                    if (shift_px != 0) {
                        const auto moved_rows =
                            detail::ScrollShiftAccess::shift_rows(*content_, delta, cov_lo_px, cov_hi_px);
                        cov_lo_px = moved_rows.first;
                        cov_hi_px = moved_rows.second;
                    }
                    const int vtop_px = to_px(b0_new);
                    const int vbot_px = to_px(b0_new + viewport_h_);
                    if (cov_lo_px > vtop_px) {
                        repaint_rows(vtop_px - 1, cov_lo_px + 1);
                    }
                    if (vbot_px > cov_hi_px) {
                        repaint_rows(cov_hi_px - 1, vbot_px + 1);
                    }
                    // 搬移会改写映射：视口之外的旧有效行与新锚点不再对应，有效段收窄为新视口；
                    // 未搬移（亚像素 / 锚点未变）时映射不变，有效段按新旧视口并集生长。
                    if (shift_px != 0) {
                        valid_lo_ = b0_new;
                        valid_hi_ = b0_new + viewport_h_;
                    } else {
                        valid_lo_ = std::min(valid_lo_, b0_new);
                        valid_hi_ = std::max(valid_hi_, b0_new + viewport_h_);
                    }
                } else if (inplace) {
                    // 锚点不动：视口仍在缓冲窗口内，新进视口的行段按内容坐标原位补绘即可，
                    // 不做任何像素搬移（本帧 blit 位移为整数，映射与原「搬移 + 前导条带」路径同口径）。
                    const float b0 = offset_y_ - buffer_origin_y_;
                    const float lo = std::max(0.0F, b0);
                    const float hi = std::min(buffer_h, b0 + viewport_h_);
                    if (lo < valid_lo_) {
                        repaint_rows(to_px(lo) - 1, to_px(std::min(valid_lo_, hi)) + 1);
                    }
                    if (hi > valid_hi_) {
                        repaint_rows(to_px(std::max(valid_hi_, lo)) - 1, to_px(hi) + 1);
                    }
                    valid_lo_ = std::min(valid_lo_, lo);
                    valid_hi_ = std::max(valid_hi_, hi);
                }
                if (band_redraw) {
                    // 局部重录：仅重绘脏带（动画后代区域），其余缓冲像素（静态内容）经下方 blit 复用。
                    // 脏带已按本帧锚点位移 delta 换算并夹到缓冲窗口（见上方计算）。
                    content_->clear_rect(band);
                    content_->push_clip(band);
                    {
                        // 与条带重绘同一条纪律：partial clip 下抑制 DL 录制/回放（见 repaint_rows 注释）。
                        const bool prev_skip = content_->skip_dl_record();
                        content_->set_skip_dl_record(true);
                        children_[0].widget().paint(*content_,
                                                    Rect{.origin = Point{.x = 0.0F, .y = -buffer_origin_y_},
                                                         .size = Size{.width = content_w_, .height = content_h_}},
                                                    ctx);
                        content_->set_skip_dl_record(prev_skip);
                    }
                    content_->pop_clip();
                    valid_lo_ = std::min(valid_lo_, band.origin.y);
                    valid_hi_ = std::max(valid_hi_, band.origin.y + band.size.height);
                }
                content_valid_ = true;
            }
        }
        // 注意：content_dirty_ 已在 need_redraw 判定后、重录之前清零（见上方注释），
        // 此处不得再清——否则会擦掉内容子树在本次录制期间产生的新脏，冻结自驱动动画。

        // 仅一次平移合成：把有界缓冲按滚动偏移贴到视口（与旧整页缓冲的可见像素逐位一致）。
        const float dx = bounds.origin.x;
        const float dy = bounds.origin.y + buffer_origin_y_ - offset_y_;
        p.composite(*content_, Matrix2D::from_translate(dx, dy));

        paint_sticky_overlay(p, bounds, ctx);  // 吸顶覆盖层：blit 后重绘，不触发内容重录

        scrollbar_.refresh(content_h_, viewport_h_, offset_y_, bounds.size);
        paint_scrollbar(p, bounds, ctx);  // 条画在内容之后、容器自身盒内

        p.pop_clip();
        scrolling_ = false;  // 消费本帧滚动标记
        last_painted_offset_y_ = offset_y_;  // 本帧视口位置：下一帧重锚点据此判断可复用行段
    }

    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext & /*ctx*/) -> Widget * override {
        if (bounds.contains(local)) {
            return this;  // 整个视口可滚动（容器优先）
        }
        return nullptr;
    }

    /// @brief 滚动偏移坐标系修正（`Widget::window_bounds` 上溯用）：内容子节点的盒原点须扣掉偏移。
    ///
    /// 本控件是 `Widget::scroll_content_offset` 唯一非零的覆写者：`Scroll` 的内容子树几何写在
    /// **内容坐标**（`children_[0].bounds().origin` 恒为 (0,0)、不含滚动偏移，见类注释
    /// 「几何与命中契约」），而 `window_bounds()` 要的是窗口坐标，故按 `-offset_y_` 折算。
    ///
    /// `buffer_origin_y_` **不参与**此折算：它是离屏缓冲的录制锚点（只影响 `paint_bounds()`
    /// 那条读数），与控件在视口里的实际位置无关，扣它会二次偏移。
    ///
    /// @param out 输出平移量（引用，就地写入）：y = `-offset_y_`，x = 0。
    /// @note Side-effects: writes `out`
    auto scroll_content_offset(const Point & /*child_origin*/, Point &out) const -> void override {
        out = Point{.x = 0.0F, .y = -offset_y_};
    }

    /// @brief 命中链：把局部命中点换算到内容坐标后下降给内容子树。
    ///
    /// 换算：`local.y + offset_y_`（`bounds_` 是内容坐标，见类注释「几何与命中契约」）。
    /// 不换算则滚过一段后点击落点与视觉错位一个滚动量——按钮画在 A 处、判定在 B 处。
    ///
    /// 可视区裁剪取**显式钳位**：命中点须先落在视口盒内才换算下降。内容盒与视口盒的相交
    /// 只说明「有内容可见」，不能替代逐点判定——点在视口上下边缘之外时，换算后仍可能落进
    /// 某个行的范围（该行位于内容区但不在可视区），故必须先按视口盒钳位。
    /// 越界项的收紧由内容子树自身逐层 `bounds.contains` 完成，本处不重复裁剪。
    ///
    /// 容器自身仍在链上（`wants_scroll()` 为真，滚轮/拖拽需要它），但排在内容之后——
    /// 派发器自链尾向链头派发，故内容先收到事件、不会被容器吞掉。
    ///
    /// @param local 相对本控件视口原点的命中点。
    /// @param bounds 本控件的视口盒（`bounds.origin` 为其全局原点）。
    /// @param ctx 构建上下文，原样透传给内容子树。
    /// @return 命中内容的子树链；点在可视区外或无子节点时为空链。
    auto on_hit_test_chain(const Point &local, const Rect &bounds, const BuildContext &ctx)
        -> std::vector<HitNode> override {
        // 条带命中即「本容器接管此点」：返回空后代链，基类因 `wants_scroll()` 把自身记入命中链。
        // 不拦这一下，浮层档的轨道点击会穿过条带落到下面的内容子树。
        scrollbar_.refresh(content_h_, viewport_h_, offset_y_, bounds.size);
        if (scrollbar_.hit(local)) {
            return {};
        }
        if (children_.empty()) {
            return {};
        }
        // 视口盒（本控件自身盒，原点归零）。与 on_hit_test 的整视口判定同口径：
        // 点在视口外一律不命中——包括可视区外的内容（被 offset 推出的那段）。
        const Rect viewport{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = bounds.size};
        if (!viewport.contains(local)) {
            return {};
        }
        const Rect content_box = children_[0].bounds();
        if (!content_box.intersects(viewport)) {
            return {};  // 内容整体滚出可视区
        }
        // 视口→内容坐标：加回滚动偏移（内容坐标系的原点随内容上移）。
        const Point content_local{.x = local.x, .y = local.y + offset_y_};
        // 闸并入内容的追加命中盒（同 `Container::on_hit_test_chain` 口径）：覆盖绘制区画在内容盒外，
        // 只按内容盒判定会被判成「可视区内的空白处」而丢弃。
        if (!content_box.contains(content_local) &&
            !children_[0]->covers_extra_hit_box(content_local - content_box.origin, ctx,
                                                bounds.origin + content_box.origin)) {
            return {};  // 命中点在内容盒外（含可视区内的空白处）
        }
        // 内容子树的全局原点 = 视口原点 + 内容盒原点 − `offset_y_`（内容盒原点恒为 (0,0)，
        // 但仍按通用式求和，避免与绘制/命中再次分叉）。
        //
        // ⚠️ `− offset_y_` 不可省：`HitNode.origin` 的语义是**窗口坐标**（派发器按
        // `local_position = position − origin` 本地化坐标），而内容子树的 bounds 是**内容坐标**。
        // 漏扣则 origin 整体偏大一个滚动量，滚动容器内每个控件收到的 local_position 都错位
        // `offset_y_`（用 local_position 做本地几何判定的控件——Dropdown 反算序号、TextInput
        // 定光标落点、拖拽阈值——全部偏一个滚动量）。
        //
        // 与上面 `local.y + offset_y_` 的换算是**两侧各自职责**、不是重复扣减：那一侧把探测点
        // 从视口坐标送回内容坐标系（命中判定用），这一侧把子树的原点从内容坐标送回窗口坐标
        // （事件本地化用）。只改一侧都会坏：改 local 会使命中整体错位、漏改 origin 会让本地化错位。
        const Rect global{.origin = Point{.x = bounds.origin.x + content_box.origin.x,
                                          .y = bounds.origin.y + content_box.origin.y - offset_y_},
                          .size = content_box.size};
        return children_[0]->hit_test_chain(content_local - content_box.origin, global, ctx);
    }

    /// @brief 子树追加命中盒的聚合下降：换算到内容坐标后问内容子树（与本控件 on_hit_test_chain 同构）。
    ///
    /// 两处必须与 `on_hit_test_chain` 逐字一致，否则分叉：
    /// ① **视口钳位**——点在视口外一律不申报，否则被滚出视口的子孙（及其覆盖绘制区）可点；
    /// ② **内容坐标换算**（`local.y + offset_y_`）——不换算则申报区与绘制区错位一个滚动量。
    /// @param local 待测点（本控件视口本地坐标）。
    /// @param ctx 构建上下文，原样透传给内容子树。
    /// @param ancestor_offset 本控件原点在视口坐标系中的 y（祖先下降时逐层累加；
    ///        缺省零表示调用方不知全局位置，覆写体须按纯本地几何判定）。
    /// @return 内容子树申报覆盖此点为 true；点在视口外或无子节点时 false。
    /// @note Side-effects: pure
    [[nodiscard]] auto covers_descendant_extra_hit_box(const Point &local, const BuildContext &ctx,
                                                       const Point &ancestor_offset) const -> bool override {
        if (children_.empty()) {
            return false;
        }
        // 视口盒：与 on_hit_test_chain 的整视口判定同口径。
        const Rect viewport{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = size()};
        if (!viewport.contains(local)) {
            return false;
        }
        // 与 on_hit_test_chain 同口径：条带区不申报后代覆盖，避免「闸认、自身不认」分叉。
        // 该入口是 const，只读最近一次布局 / 绘制刷新的几何，不在此重算。
        if (scrollbar_.hit(local)) {
            return false;
        }
        const Rect content_box = children_[0].bounds();
        const Point content_local{.x = local.x, .y = local.y + offset_y_};
        // 内容子树的祖先偏移：`ancestor_offset` + 内容盒原点。**刻意不扣 `offset_y_`**——
        // `ancestor_offset` 的语义是「本控件原点在**视口坐标系**中的 y」（见 widget.h），而
        // 追加命中盒的用途正是判「离视口多远」（`Dropdown::panel_box` 据此决定面板翻上/翻下），
        // 该距离本就**不含滚动量**：面板贴视口下沿时无论滚到哪都应翻上。改成窗口坐标会改掉
        // 这个翻转阈值（嵌套滚动场景下行为变化）。
        //
        // ⚠️ 故 `on_hit_test_chain` 下传的 `HitNode.origin`（窗口坐标）与这里的 `ancestor_offset`
        // （视口坐标）**是两个有意不同的坐标系**，不是漏改的同一处：前者供
        // `position − origin` 本地化，后者供视口相对几何决策。改动其一必须重新审视另一。
        const Point content_offset{.x = ancestor_offset.x + content_box.origin.x,
                                   .y = ancestor_offset.y + content_box.origin.y};
        return children_[0]->covers_extra_hit_box(content_local - content_box.origin, ctx, content_offset);
    }

    /// @brief 收位滑动逐帧推进（自驱动 tick，不占 Animator；同 Dismissible/ReorderableList 模式。
    ///        步长在本入口经 scaled_frame_dt 折算一次，ScrollGlide::tick 只吃折算值）。
    ///        滑动帧与滚轮帧同策略：仅平移 blit，不重录内容缓冲。
    ///        滑动步长经 `scaled_frame_dt` 折算：应用内全局时间缩放与冻结对本控件生效，
    ///        自动滚边段不在此列（速度型手感，见该函数的就地裁决）。
    /// @param now 本帧时刻（单调时钟），与上一滑动时刻求差推进收位滑动插值。
    auto tick_gestures(std::chrono::steady_clock::time_point now) -> void override {
        Container::tick_gestures(now);  // 子树手势照常计时
        if (scrollbar_.tick(now)) {
            mark_needs_paint();  // 浮层档显隐翻转：瞬时切换，同帧两次重绘像素一致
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
            // （从未滑动过时为初始 `to == 0`），旧形态无条件写回会把滚边本帧刚推进的 offset
            // 盖回 0——两条驱动共用一次 tick，写段只归激活的那条。
            return;
        }
        const double raw =
            glide_last_.has_value() ? std::chrono::duration<double>(now - *glide_last_).count() : (1.0 / 60.0);
        glide_last_ = now;
        // 单一 dt 漏斗：应用内全局时间缩放在此折算，`ScrollGlide::tick` 只吃折算后的步长
        // （它自己不再缩放——两层都乘会让倍率变成平方）。
        const double dt = scaled_frame_dt(raw);
        if (dt <= 0.0) {
            // 冻结帧的空闲纪律：不推进、不写回、不标脏、不请求帧（否则「停着不动却满帧唤醒」）。
            // 在途标志与 `glide_last_` 原样保留：解冻由 `Animator::take_rearm_request` 送一帧进来，
            // 本函数照常走到这里续跑，冻结前进度不丢（锚点已逐帧刷新，深睡停摆的折算见
            // `Animator::set_time_scale` 的就地取舍）。
            return;
        }
        float v = glide_.tick(dt);
        // 布局可能在滑动中改变内容/视口尺寸：目标随动夹取，防滑出可滚范围。
        v = std::clamp(v, 0.0F, std::max(0.0F, content_h_ - viewport_h_));
        // 本帧抵达终点、无滚边在途且滚动条保持窗口已到期：摘除帧计时。
        if (!glide_.active && !drag_auto_scroll_.active && !scrollbar_.needs_frame_tick(now)) {
            glide_last_.reset();
            needs_gesture_tick_ = false;
        }
        if (v != offset_y_) {
            offset_y_ = v;
            scrolling_ = true;
            write_back_offset();
            publish_offset();
            request_frame(false);  // 活跃帧信号：滑动期逐帧标脏，decide_wait 不误判空闲深睡
        }
    }

    /// @brief 拖入自动滚边逐帧推进（系统拖放 `Over` 态驱动，见 `on_system_drag_auto_scroll`）。
    ///        与收位滑动同策略：仅平移 blit，不重录内容缓冲。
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
        const float target = std::clamp(offset_y_ + delta, 0.0F, std::max(0.0F, content_h_ - viewport_h_));
        if (target == offset_y_) {
            drag_auto_scroll_.stop();  // 已到可滚边缘：收车（单次拖放不会再有反方向意图）
            return;
        }
        offset_y_ = target;
        write_back_offset();
        publish_offset();
        request_frame(false);
    }

  private:
    /// @brief 把吸附三行拼成共享内核消费的 `ScrollSnap`。
    /// @return 由 `snap_paging()` / `snap_extent()` / `snap_alignment()` 现拼的吸附配置。
    [[nodiscard]] auto snap_config() const -> ScrollSnap {
        return ScrollSnap{.paging = snap_paging(), .extent = snap_extent(), .alignment = snap_alignment()};
    }

    /// @brief 启动向 snap 对齐点的收位滑动；reduce-motion 下直落端点
    ///        （对齐 `AnimationController::tick` 短路语义：状态与走完一致，只是无中间帧）。
    auto begin_snap_glide() -> void {
        const float target = ScrollViewport::snap_target(offset_y_, content_h_, viewport_h_, snap_config());
        if (target == offset_y_) {
            return;
        }
        if (current_accessibility_settings().reduce_motion) {
            glide_.active = false;
            set_offset(target);
            return;
        }
        glide_.start(offset_y_, target);
        needs_gesture_tick_ = true;
        request_frame(false);
    }

    /// @brief 偏移信号写入（仅当宿主索取过 offset_signal() 且值确实变化）。
    ///        用镜像值比较而非 `State::get()`——后者在 effect 作用域会自订阅本控件。
    auto publish_offset() -> void {
        if (!offset_state_ || published_offset_ == offset_y_) {
            return;
        }
        published_offset_ = offset_y_;
        offset_state_->set(offset_y_);
    }

    ScrollGlide glide_;  ///< snap 收位 / scroll_to 的短滑动时序
    DragAutoScroll drag_auto_scroll_;  ///< 拖入自动滚边状态（系统拖放 Over 态驱动，与收位滑动互不抢占）
    std::optional<std::chrono::steady_clock::time_point> glide_last_;  ///< 上一滑动帧时刻（墙钟差 = dt）
    std::optional<State<float>> offset_state_;  ///< 懒创建的偏移来源（滚动驱动动画原语，经 offset_signal 暴露）
    float published_offset_ = 0.0F;  ///< 最近一次发布的偏移值（镜像，避免回读 get() 误订阅）

    /// @brief 内容子树中 `StickyHeader` 节点的发现缓存（on_layout 重建树时刷新；空 = 覆盖层零开销）。
    ///        natural_y 在收集时沿遍历路径累加（Node 不指回父，bounds 只存于父的 children 视图）。
    struct StickyEntry {
        const Node *node;  ///< 指向 children_ 视图里的吸顶节点（随 on_layout 重建缓存而失效）
        float natural_y;  ///< 内容坐标下的顶部（Scroll 内容空间）
    };
    std::vector<StickyEntry> sticky_nodes_;  ///< 吸顶节点缓存：on_layout 每帧重收；空则覆盖层零开销

    /// @brief 递归发现内容子树中的吸顶节点（就地短路，不再深入其子树）。
    /// @param kids 本层候选子节点（布局时的 children_ 视图）。
    /// @param base 本层顶部在内容坐标系的累计偏移（父级原点；逐层加子节点 bounds.origin.y）。
    /// @param out 输出：命中的 StickyHeader 以 `{node, natural_y}` 追加于此（已滚过头顶者由绘制端筛）。
    static auto collect_stickies(const std::vector<Node> &kids, float base, std::vector<StickyEntry> &out) -> void {
        for (const Node &n : kids) {
            if (n.widget().is_sticky_header()) {
                out.push_back(StickyEntry{.node = &n, .natural_y = base + n.bounds().origin.y});
            } else {
                collect_stickies(n.widget().child_nodes(), base + n.bounds().origin.y, out);
            }
        }
    }

    /// @brief 吸顶覆盖层：把「已滚过头顶」的 StickyHeader 按 pin 位重绘于视口顶部，
    ///        后来的头部把先前的向上顶出（内容序即堆叠序）。纯绘制路径——内容缓冲照常
    ///        blit/重录，sticky 不进缓冲（否则每滚动帧都要整块重录，缓冲模型即告破产）。
    /// @param p 视口画笔（覆盖层直接绘到屏幕，非离屏 `content_` 缓冲）。
    /// @param bounds 本帧 Scroll 的视口矩形：其 origin 作为钉驻坐标的基准（pin_y 为视口内偏移）。
    /// @param ctx 构建上下文，原样透传给被重绘的头部控件。
    auto paint_sticky_overlay(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void {
        if (sticky_nodes_.empty()) {
            return;
        }
        std::ranges::sort(sticky_nodes_,
                          [](const StickyEntry &a, const StickyEntry &b) { return a.natural_y < b.natural_y; });
        float stack_bottom = 0.0F;  // 已钉驻头部占用的顶部区带高度
        for (std::size_t i = 0; i < sticky_nodes_.size(); ++i) {
            const StickyEntry &s = sticky_nodes_[i];
            const float h = s.node->bounds().size.height;
            if (h <= 0.0F || s.natural_y >= offset_y_) {
                continue;  // 尚未滚过头顶（或零高）：随内容缓冲正常滚动
            }
            // 顶出规则（CSS position:sticky / RecyclerView 同语义）：下一个头部的视口顶部
            // (next_natural − offset) 一旦逼近，本头部就被它向上顶出；最后一个头部的分组延伸到
            // 内容末尾，故无顶出对手。
            const float next_natural = (i + 1 < sticky_nodes_.size()) ? sticky_nodes_[i + 1].natural_y : content_h_;
            const float pin_y = std::min(stack_bottom, (next_natural - offset_y_) - h);
            if (pin_y + h <= 0.0F || pin_y >= viewport_h_) {
                continue;  // 已整条离开视口（其位置由顶出它的后继占据）
            }
            // paint 本身是非虚 public 入口（含修饰链/缓存），绘制期可安全可变更节点。
            // 缓存里的 const Node* 源自 const 遍历链（`child_nodes()` 给出 const 视图），节点本体始终是
            // `children_` 持有的活对象、本帧内不销毁；回非 const 只为调用非 const 的 paint，并不改常量
            // 对象。无损替代需把整条遍历链改成非 const（收益为负），故按既定写法豁免。
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            const_cast<Node *>(s.node)->widget().paint(
                p,
                Rect{.origin = Point{.x = bounds.origin.x, .y = bounds.origin.y + pin_y},
                     .size = Size{.width = content_w_ > 0.0F ? content_w_ : bounds.size.width, .height = h}},
                ctx);
            stack_bottom = pin_y + h;
        }
    }

    /// @brief 恢复路径专用：夹取 → 赋值 → 强制整块重录（不写回、不改归属标记）。
    /// @param raw 待恢复的原始偏移（显式反序列化的 `offset` 或 `ScrollStorage` 中的存储值）。
    auto apply_restored_offset(float raw) -> void {
        const float target = ScrollViewport::clamp_offset(raw, 0.0F, step(), content_h_, viewport_h_);
        if (target == offset_y_) {
            return;
        }
        offset_y_ = target;
        publish_offset();
        // 恢复是一次性成帧：显式置缓冲无效（首帧本就无效，此处只为语义明确、防未来改动回放旧像素）。
        content_valid_ = false;
        mark_needs_paint();
    }

    /// @brief 首次可滚动布局时恢复滚动位置：
    ///        ① 显式反序列化的 `offset` 优先；② 否则查 `ScrollStorage` 的 `restore_key`；
    ///        ③ 内容尚不可滚动（`content_h_ <= viewport_h_`）时保持等待，避免先夹到 0 再被内容吞掉。
    auto maybe_restore_scroll() -> void {
        if (scroll_restored_) {
            return;
        }
        if (pending_offset_.has_value()) {
            scroll_restored_ = true;
            const float explicit_offset = *pending_offset_;
            pending_offset_.reset();
            apply_restored_offset(explicit_offset);
            return;
        }
        const std::string key = restore_key();
        if (key.empty() || content_h_ <= viewport_h_) {
            return;
        }
        scroll_restored_ = true;
        ScrollStorage::instance().claim(key, this);
        if (const auto stored = ScrollStorage::instance().read(key); stored.has_value()) {
            apply_restored_offset(*stored);
        }
    }

    /// @brief 位置变化时写回注册表（**仅内存**：落盘由 App 经 `ScrollStorage::sync` + `Preferences::flush` 决定）。
    auto write_back_offset() const -> void {
        const std::string key = restore_key();
        if (key.empty()) {
            return;
        }
        ScrollStorage::instance().write(key, offset_y_);
    }

    /// @brief 按需创建/复位滑动窗口离屏缓冲：逻辑尺寸 = 内容宽 × (视口高 ×(1 + 2×overscan))。
    /// @param ctx 构建上下文：取 `scale_factor`（<=0 视为 1）换算物理像素尺寸；逻辑宽高变化时
    ///            重新 `begin()` 并置 `content_valid_ = false`（下帧整块重录）。
    ///        内容宽或视口高尚未确定（未布局过）时直接返回，不建缓冲。
    auto ensure_content_buffer(const BuildContext &ctx) -> void {
        if (content_w_ <= 0.0F || viewport_h_ <= 0.0F) {
            return;
        }
        // 滑动窗口缓冲：高度 = 视口高 ×(1 + 2×overscan)，与内容总量解耦。
        const float buffer_h = viewport_h_ * (1.0F + (2.0F * overscan()));
        const float scale = ctx.scale_factor > 0.0F ? ctx.scale_factor : 1.0F;
        const int w = static_cast<int>(std::lround(content_w_));
        const int h = static_cast<int>(std::lround(buffer_h));
        if (!content_) {
            content_ = std::make_unique<Painter>();
        }
        const int pw = static_cast<int>(std::lround(static_cast<float>(w) * scale));
        const int ph = static_cast<int>(std::lround(static_cast<float>(h) * scale));
        if (content_->width() != pw || content_->height() != ph) {
            content_->set_scale(scale);
            content_->begin(w, h);
            content_valid_ = false;  // 尺寸变化：下帧重建缓冲
        }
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

    detail::ScrollbarBinding scrollbar_;  ///< 滚动条几何、交互与显隐状态（四容器共用内核的接线层）。
    float offset_y_ = 0.0F;  ///< 当前滚动偏移（内容坐标下的视口顶位置；经 `offset` 属性对外可见）
    std::optional<float> pending_offset_;  ///< 显式反序列化的偏移（优先于 restore_key 恢复，布局后应用）
    bool scroll_restored_ = false;  ///< 是否已就位（恢复过一次 / 用户或外部程序化设置过）
    float content_h_ = 0.0F;  ///< 内容自然高（宽松约束测得；决定可滚范围上界）
    float content_w_ = 0.0F;  ///< 内容宽 = 视口宽（垂直滚动容器受视口约束，避免 inf 宽缓冲）
    float viewport_h_ = 0.0F;  ///< 视口高（父约束给出；inf 时退化为内容高）
    float viewport_w_ = 0.0F;  ///< 视口宽（同时用作内容宽与缓冲宽，供 inf 约束兜底）
    float buffer_origin_y_ = 0.0F;  ///< 滑动窗口锚点：缓冲顶对应的内容坐标 Y（重锚点时更新）
    float last_painted_offset_y_ = 0.0F;  ///< 上次绘制时的滚动偏移（重锚点判断旧视口在缓冲中的行段）
    float valid_lo_ = 0.0F;  ///< 当前锚点下缓冲中仍可读的有效行段起点（dp，含）
    float valid_hi_ = 0.0F;  ///< 当前锚点下缓冲中仍可读的有效行段终点（dp，不含）
    std::unique_ptr<Painter> content_;  ///< 滑动窗口离屏缓冲（尺寸 = 视口宽 × 视口高×(1+2×overscan)，与滚动偏移无关）
    bool content_valid_ = false;  ///< 离屏缓冲是否需要整体重建（首建 / 内容尺寸变化 / 重锚点）
    std::uint64_t content_raster_gen_ = 0;  ///< 离屏缓冲栅格化时的光栅状态世代（AA 模式 / 默认字体变更须整块重录）
    bool scrolling_ = false;  ///< 本帧是否由滚动驱动（=true 时走增量重锚路径：长内容按条带重录，见 :292 / :345-375）
    bool content_dirty_ = true;  ///< 内容子树自上次栅格化后是否变化（由 on_descendant_dirty 置位；首帧必重录）
    Rect dirty_band_{.origin = Point{.x = 0.0F, .y = 0.0F},
                     .size = Size{.width = 0.0F, .height = 0.0F}};  ///< 后代绘制标脏合并的脏带（缓冲局部坐标）
    bool has_dirty_band_ = false;  ///< 是否存在绘制标脏带（布局标脏走整块重录）
};

}  // namespace aurora
