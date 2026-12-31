#include "aurora/layout/flex_layouter.h"

#include <algorithm>
#include <deque>

#include "aurora/layout/detail/flex_scratch_probe.h"

namespace aurora {

// 布局工作态：把一个 FlexLayouter::layout 调用的中间量集中起来，
// 使各趟 pass（测量 / 主轴分配 / 交叉轴对齐 / 定位后处理）成为独立、可读、可单测的成员函数。
// 全部算术与原单体函数逐位一致（无重排、无近似），golden 像素基线不变。
namespace {

/// @brief 布局中间量缓冲：`sizes` / `baselines` 两项按嵌套深度分层复用。
/// `layout` 是静态入口且可重入（子项测量会递归进入嵌套容器的布局），共享一份缓冲会被
/// 内层调用覆写，故按深度各占一层；同层串行复用，容量跨调用保留。
/// `rects` 不入池——它的所有权随 `FlexLayout::children` 移交调用方，无法回收。
struct LayoutScratch {
    std::vector<Size> sizes;
    std::vector<std::optional<float>> baselines;
};

/// @brief 线程局部的缓冲层池与占用游标（函数内 `thread_local`，非命名空间级可变全局）。
/// 层对象常驻不销毁：只有嵌套深度创新高时才追加一层，之后同深度的每次布局都命中同一层对象，
/// `assign` 在既有容量足够时不分配 ⇒ `sizes` / `baselines` 的容量真正跨调用保留。
/// （若析构时 `pop_back` 弹出元素，层内 vector 随之析构、容量释放，复用只剩块内存，等于没复用。）
/// 用 `std::deque` 而非 `std::vector`：追加新层不使既有元素的引用失效，
/// 外层租约持有的 `sizes` / `baselines` 引用在嵌套布局追加新层后依然有效。
struct ScratchPool {
    std::deque<LayoutScratch> layers;  ///< 按嵌套深度排列的常驻层
    std::size_t depth = 0;  ///< 当前占用层数，同时也是下一份租约的层下标
};

/// @brief 当前线程的缓冲层池。
auto scratch_pool() -> ScratchPool & {
    thread_local ScratchPool pool;
    return pool;
}

/// @brief 缓冲层租约：构造时占用当前深度的层并重置为 `n` 项空值，析构时只归还占用。
/// @note Thread: main-thread only（层池线程局部；布局本身即单线程 UI 路径）
class ScratchLease {
  public:
    /// @brief 占用当前深度的缓冲层，并把两项工作态重置为 `n` 个空值。
    /// @param n 子项数（与工作态向量等长）。
    explicit ScratchLease(std::size_t n) : pool_(scratch_pool()), slot_(pool_.depth) {
        if (slot_ == pool_.layers.size()) {
            pool_.layers.emplace_back();  // 仅嵌套深度创新高时构造，此后该层一直复用
        }
        LayoutScratch &layer = pool_.layers[slot_];
        // 两项重置走 assign：既有容量 >= n 时一行都不分配，复用收益正落在这里。
        layer.sizes.assign(n, Size{});
        layer.baselines.assign(n, std::nullopt);
        // 两项都重置成功后才推进游标：assign 抛分配异常时深度不漂移，下一次仍命中同一层。
        ++pool_.depth;
    }
    // 析构只回退游标（noexcept）：层对象与层内容量保持原样，供同深度的下一次布局复用。
    ~ScratchLease() { --pool_.depth; }

    ScratchLease(const ScratchLease &) = delete;
    auto operator=(const ScratchLease &) -> ScratchLease & = delete;
    ScratchLease(ScratchLease &&) = delete;
    auto operator=(ScratchLease &&) -> ScratchLease & = delete;

    /// @brief 本租约的缓冲层（引用在租约存活期内稳定）。
    /// @return 该深度层的缓冲引用。
    [[nodiscard]] auto scratch() const -> LayoutScratch & { return pool_.layers[slot_]; }

  private:
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-const-or-ref-data-members) 借用线程局部层池，租约存活期内稳定
    ScratchPool &pool_;
    std::size_t slot_;  ///< 本租约占用的层下标（析构时只回退游标）
};

/// @brief 单轴夹取：畸形约束（min > max）时把有效上界抬到 min，与 `Constraints::constrain` 同口径。
///        避免 `std::clamp` 要求 `lo <= hi` 的前置条件违例（UB）。
[[nodiscard]] auto clamp_constraint_axis(float v, float lo, float hi) noexcept -> float {
    return std::clamp(v, lo, hi < lo ? lo : hi);
}

struct FlexLayoutContext {
    Flex config;
    Constraints parent;
    // 子项表只读借用调用方的 vector（生命周期覆盖整个 layout 调用），不再整体拷贝一份。
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-const-or-ref-data-members) 只读借用，调用期内存活
    const std::vector<FlexItem> &items;
    bool horizontal = false;
    bool reverse = false;
    int main_axis;
    float inf;
    bool main_finite;

    float parent_max_main;
    float parent_min_main;
    float parent_max_cross;
    float parent_min_cross;
    float gap;

    // ---- 工作态（逐趟累积）----
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-const-or-ref-data-members) 借用租约缓冲，布局调用期内存活
    std::vector<Size> &sizes;
    // 各项「布局盒顶 → 基线」距离（仅 Baseline 模式填充）
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-const-or-ref-data-members) 同上
    std::vector<std::optional<float>> &baselines;
    float used_main = 0.0F;
    float max_cross = 0.0F;
    float total_flex = 0.0F;
    float max_above = 0.0F;  ///< 基线上沿最大值（仅 Baseline 模式）
    float max_below = 0.0F;  ///< 基线下沿最大值（仅 Baseline 模式）

    float container_main = 0.0F;
    float container_cross = 0.0F;
    float free_space = 0.0F;

    float leading = 0.0F;
    float between = 0.0F;

    FlexLayoutContext(const Flex &cfg, const Constraints &p, const std::vector<FlexItem> &it, LayoutScratch &scratch)
        : config(cfg), parent(p), items(it),
          horizontal(cfg.direction == FlexDirection::Row || cfg.direction == FlexDirection::RowReverse),
          reverse(cfg.direction == FlexDirection::RowReverse || cfg.direction == FlexDirection::ColumnReverse),
          main_axis(horizontal ? 0 : 1), inf(Size::infinity().width), main_finite(p_max_main() != inf),
          parent_max_main(p_max_main()), parent_min_main(p_min_main()), parent_max_cross(p_max_cross()),
          parent_min_cross(p_min_cross()), gap(cfg.gap > 0.0F ? cfg.gap : 0.0F), sizes(scratch.sizes),
          baselines(scratch.baselines) {}

    // ---- 轴访问器（与主轴/交叉轴选择绑定）----
    [[nodiscard]] auto get_main(const Size &s) const -> float { return main_axis == 0 ? s.width : s.height; }
    [[nodiscard]] auto get_cross(const Size &s) const -> float { return main_axis == 1 ? s.width : s.height; }
    auto set_main(Size &s, float v) const -> void {
        if (main_axis == 0) {
            s.width = v;
        } else {
            s.height = v;
        }
    }
    auto set_cross(Size &s, float v) const -> void {
        if (main_axis == 1) {
            s.width = v;
        } else {
            s.height = v;
        }
    }

    /// @brief 是否走基线对齐路径：仅水平主轴（Row）下 `CrossAxisAlignment::Baseline` 有意义。
    ///        纵向主轴（Column）的交叉轴是水平的，基线无意义 ⇒ 按 `Start` 处理。
    [[nodiscard]] auto baseline_mode() const -> bool {
        return horizontal && config.cross_axis == CrossAxisAlignment::Baseline;
    }

  private:
    [[nodiscard]] auto p_max_main() const -> float { return main_axis == 0 ? parent.max.width : parent.max.height; }
    [[nodiscard]] auto p_min_main() const -> float { return main_axis == 0 ? parent.min.width : parent.min.height; }
    [[nodiscard]] auto p_max_cross() const -> float { return main_axis == 1 ? parent.max.width : parent.max.height; }
    [[nodiscard]] auto p_min_cross() const -> float { return main_axis == 1 ? parent.min.width : parent.min.height; }

  public:
    /// @brief 按主轴/交叉轴写入两轴的供给性质（loose = 按需剩余空间，非既定槽位）。
    /// @param cc 待写入的约束对象。
    /// @param main_loose 主轴性质；交叉轴沿用父容器同轴性质（父级本就宽松时，本容器的该轴也不是槽位）。
    /// @param horizontal 主轴是否为水平方向（决定主轴/交叉轴到宽高的映射）。
    auto apply_supply(Constraints &cc, bool main_loose, bool horizontal) const -> void {
        const bool cross_loose = horizontal ? parent.loose_height : parent.loose_width;
        cc.loose_width = horizontal ? main_loose : cross_loose;
        cc.loose_height = horizontal ? cross_loose : main_loose;
    }

    // 阶段一(A)+ (B) + 固定间距计入：先测量非 flex 子项，再按权重瓜分剩余主轴，最后把
    // 相邻子项间的固定间距计入容器主轴占用。
    auto measure_pass() -> void {
        const size_t n = items.size();
        for (size_t i = 0; i < n; ++i) {
            // 基准测量热路径：.at()
            // 的边界检查开销会影响计时
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
            if (items[i].flex > 0.0F && main_finite) {
                // 基准测量热路径：.at()
                // 的边界检查开销会影响计时
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                total_flex += items[i].flex;  // 延后到阶段一(B)
                continue;
            }
            Constraints cc;
            set_main(cc.min, 0.0F);
            set_cross(cc.min, parent_min_cross);
            const float remaining = main_finite ? std::max(0.0F, parent_max_main - used_main) : inf;
            set_main(cc.max, remaining);
            set_cross(cc.max, parent_max_cross);
            // 供给性质：主轴上限是「剩余空间」的按需供给（非既定槽位），一律标 loose；交叉轴沿用父级同轴性质。
            // 展开类修饰（`Align`）据此只在交叉轴展开，不会吞掉同列/同行后续兄弟的空间。
            // 对标 Flutter `RenderFlex` 给非 flex 子项施加的 `asFlexChild`（主轴 max=无限）。
            apply_supply(cc, true, horizontal);
            // 基准测量热路径：.at()
            // 的边界检查开销会影响计时
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
            const Size s = items[i].do_measure(cc);
            // 基准测量热路径：.at()
            // 的边界检查开销会影响计时
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
            sizes[i] = s;
            used_main += get_main(s);
            max_cross = std::max(max_cross, get_cross(s));
        }

        // flex 子项按权重瓜分剩余主轴空间（仅主轴有限时才有意义）。
        if (main_finite && total_flex > 0.0F) {
            // 固定间距（相邻子项间）须先从可用主轴空间中扣除，否则 flex 子项会溢出容器。
            const float total_gap = (n > 1) ? static_cast<float>(n - 1) * gap : 0.0F;
            const float free = std::max(0.0F, parent_max_main - used_main - total_gap);
            for (size_t i = 0; i < n; ++i) {
                // 基准测量热路径：.at()
                // 的边界检查开销会影响计时
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                if (items[i].flex <= 0.0F) {
                    continue;
                }
                // 基准测量热路径：.at()
                // 的边界检查开销会影响计时
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                const float alloc = std::max(0.0F, free * items[i].flex / total_flex);
                Constraints cc;
                // 加权子项的主轴是**既定槽位**：min 与 max 同时钉为分配量（Flutter RenderFlex
                // 对 flex 子项施加的 tight 主轴约束）。只钉 max 时子项可返回更小的内容尺寸，
                // 而定位 pass 用的是返回尺寸 ⇒ 槽位空出的宽度不会被后继兄弟占用，兄弟 rect 全部
                // 前移：`Row{定宽侧栏, expand 条目区, 定宽详情}` 里详情面板会挤到侧栏右边并与
                // 条目区重叠，纵向则是 `expand` 内容区不撑满、底部栏停在内容末尾。
                set_main(cc.min, alloc);
                set_cross(cc.min, parent_min_cross);
                set_main(cc.max, alloc);
                set_cross(cc.max, parent_max_cross);
                // flex 子项的主轴上限是按权重分配到的**既定槽位**，故主轴不标 loose（`.align()` 可在该轴展开）。
                apply_supply(cc, false, horizontal);
                // 基准测量热路径：.at()
                // 的边界检查开销会影响计时
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                const Size s = items[i].do_measure(cc);
                // 基准测量热路径：.at()
                // 的边界检查开销会影响计时
                // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                sizes[i] = s;
                used_main += get_main(s);
                max_cross = std::max(max_cross, get_cross(s));
            }
        }

        // 固定间距占用（相邻子项间）：计入容器主轴尺寸，使 gap 成为布局的内在部分。
        if (n > 1) {
            used_main += static_cast<float>(n - 1) * gap;
        }
    }

    // 主轴分配 pass：容器主轴尺寸取内容所需（或撑满父级），剩余即对齐时的自由空间；
    // 容器交叉轴尺寸取子项最大交叉尺寸夹入父约束。
    auto main_axis_alloc_pass() -> void {
        // MainAxisSize::Max：把容器主轴撑满父级可用主轴空间（仅当主轴约束有限时），
        // 从而产生可见自由空间，使 main_axis 对齐（Center/End/Space*）真正生效。
        // MainAxisSize::Min（默认）：容器主轴取内容所需尺寸，与历史行为保持一致。
        if (config.main_axis_size == MainAxisSize::Max && main_finite) {
            container_main = parent_max_main;
        } else {
            container_main = clamp_constraint_axis(used_main, parent_min_main, parent_max_main);
        }
        free_space = container_main - used_main;
        free_space = std::max(free_space, 0.0F);

        container_cross = clamp_constraint_axis(max_cross, parent_min_cross, parent_max_cross);
    }

    // 交叉轴基线 pass：仅 Baseline 模式做事。
    //
    // 调用时机关键：必须在 main_axis_alloc_pass **之前**——容器交叉轴尺寸在那里按 max_cross
    // 夹取定稿，而基线对齐要求交叉轴 = max(基线上沿) + max(基线下沿)，需先于它写入 max_cross。
    // 非 Baseline 配置下本 pass 保持空操作，既有四值路径与历史逐位一致。
    auto cross_axis_align_pass() -> void {
        if (!baseline_mode()) {
            return;
        }
        const size_t n = items.size();
        for (size_t i = 0; i < n; ++i) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access) 与 measure_pass 同源热路径
            const Size s = sizes[i];
            const float cross_size = get_cross(s);
            // CSS 式合成基线：无基线的子项（如纯图标）以自身交叉轴底边为基线，宽容降级不报错。
            // baseline 已由容器换算为「布局盒顶 → 基线」，此处仅做边界夹取。
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access) 同上
            const float b = std::clamp(items[i].do_baseline(s).value_or(cross_size), 0.0F, cross_size);
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access) 同上
            baselines[i] = b;
            max_above = std::max(max_above, b);
            max_below = std::max(max_below, cross_size - b);
        }
        // 每项恒有 above + below == cross_size，故 max_above + max_below >= 原 max_cross。
        max_cross = max_above + max_below;
    }

    // 主轴对齐 pass：由 main_axis 对齐方式推出首项前导间距 leading 与子项间间距 between。
    auto main_axis_align_pass() -> void {
        const size_t n = items.size();
        if (n == 0) {
            return;
        }
        switch (config.main_axis) {
            case MainAxisAlignment::Start:
                leading = 0.0F;
                between = 0.0F;
                break;
            case MainAxisAlignment::Center:
                leading = free_space / 2.0F;
                between = 0.0F;
                break;
            case MainAxisAlignment::End:
                leading = free_space;
                between = 0.0F;
                break;
            case MainAxisAlignment::SpaceBetween:
                leading = 0.0F;
                between = (n > 1) ? (free_space / static_cast<float>(n - 1)) : 0.0F;
                break;
            case MainAxisAlignment::SpaceAround:
                leading = free_space / static_cast<float>(n) / 2.0F;
                between = free_space / static_cast<float>(n);
                break;
            case MainAxisAlignment::SpaceEvenly:
                leading = free_space / static_cast<float>(n + 1);
                between = free_space / static_cast<float>(n + 1);
                break;
        }
    }

    // 定位后处理 pass：逐子项定位（主轴：前导 + 累加；交叉轴：按对齐方式），
    // 反向布局时沿主轴镜像每个子项位置（对齐语义随之反向，与 Flutter 一致）。
    auto place_children_pass(std::vector<Rect> &rects) const -> void {
        const size_t n = items.size();
        rects.resize(n);
        float pos = leading;
        for (size_t i = 0; i < n; ++i) {
            if (i > 0) {
                pos += gap;  // 相邻子项间的固定间距（首个子项前不加）
            }
            // 基准测量热路径：.at()
            // 的边界检查开销会影响计时
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
            Size s = sizes[i];
            float cross_size = get_cross(s);
            // 非 Baseline 模式下 baselines[i] 为 nullopt ⇒ 取 cross_size（该分支不使用此值）。
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access) 同上
            const float cross_baseline = baselines[i].value_or(cross_size);
            float cross_pos = 0.0F;
            switch (config.cross_axis) {
                case CrossAxisAlignment::Start:
                    cross_pos = 0.0F;
                    break;
                case CrossAxisAlignment::Center:
                    cross_pos = (container_cross - cross_size) / 2.0F;
                    break;
                case CrossAxisAlignment::End:
                    cross_pos = container_cross - cross_size;
                    break;
                case CrossAxisAlignment::Stretch:
                    cross_size = container_cross;
                    cross_pos = 0.0F;
                    break;
                case CrossAxisAlignment::Baseline:
                    // 各子项基线共线在 max_above 处；纵向主轴无基线语义 ⇒ 0（Start）。
                    cross_pos = horizontal ? (max_above - cross_baseline) : 0.0F;
                    break;
            }
            cross_pos = std::max(cross_pos, 0.0F);

            Point origin;
            Size rsize;
            if (horizontal) {
                origin = Point{.x = pos, .y = cross_pos};
                rsize = Size{.width = s.width, .height = cross_size};
            } else {
                origin = Point{.x = cross_pos, .y = pos};
                rsize = Size{.width = cross_size, .height = s.height};
            }
            // 基准测量热路径：.at()
            // 的边界检查开销会影响计时
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
            rects[i] = Rect{.origin = origin, .size = rsize};
            pos += get_main(s) + between;
        }

        if (reverse) {
            for (Rect &r : rects) {
                const float m = get_main(r.size);
                const float start_m = horizontal ? r.origin.x : r.origin.y;
                if (horizontal) {
                    r.origin.x = container_main - (start_m + m);
                } else {
                    r.origin.y = container_main - (start_m + m);
                }
            }
        }
    }
};

}  // namespace

auto FlexLayouter::layout(const Flex &config, const Constraints &parent, const std::vector<FlexItem> &items)
    -> FlexLayout {
    // 中间量缓冲按嵌套深度复用（测量 pass 会递归进入嵌套容器的布局，故不能共享一份）。
    // 租约先于上下文构造：上下文只借用该层缓冲，生命周期由租约覆盖整个布局调用。
    const ScratchLease lease(items.size());
    FlexLayoutContext ctx(config, parent, items, lease.scratch());

    // 测量 pass：非 flex + flex 瓜分 + 固定间距计入容器主轴占用。
    ctx.measure_pass();
    // 交叉轴基线 pass：须在主轴分配 pass 之前（容器交叉轴尺寸在那里按 max_cross 定稿）；
    // 非 Baseline 配置为空操作，不改变既有四值路径的任何算术。
    ctx.cross_axis_align_pass();
    // 主轴分配 pass：容器尺寸 + 自由空间 + 交叉轴尺寸。
    ctx.main_axis_alloc_pass();
    // 主轴对齐 pass：leading / between。
    ctx.main_axis_align_pass();
    // 定位后处理 pass：逐子项定位 + 反向镜像。
    // `rects` 的所有权随即移交给 `result.children`，不能充当可复用缓冲，故每次新建；
    // `sizes` / `baselines` 则来自 `layout` 入口取的租约缓冲（见 `ScratchLease`）。
    std::vector<Rect> rects;
    ctx.place_children_pass(rects);

    FlexLayout result;
    result.children = std::move(rects);
    if (ctx.horizontal) {
        result.size = Size{.width = ctx.container_main, .height = ctx.container_cross};
    } else {
        result.size = Size{.width = ctx.container_cross, .height = ctx.container_main};
    }
    // 布局镜像：RTL 时把全部子项在容器内容宽度内做水平镜像（水平主轴翻子项顺序 +
    // Start/End 对调；垂直主轴翻交叉轴 Start/End；Center/Space* 对称不变）。
    // 镜像在「相对容器原点」的最终 rect 上做，天然覆盖 overflow 越界子项（镜像到负 x）。
    if (config.rtl) {
        for (auto &r : result.children) {
            r.origin.x = result.size.width - r.origin.x - r.size.width;
        }
    }
    return result;
}

namespace detail {

auto flex_scratch_stats(std::size_t slot) -> FlexScratchStats {
    const ScratchPool &pool = scratch_pool();
    FlexScratchStats stats;
    stats.layers = pool.layers.size();
    if (slot < pool.layers.size()) {
        stats.sizes_capacity = pool.layers[slot].sizes.capacity();
        stats.baselines_capacity = pool.layers[slot].baselines.capacity();
    }
    return stats;
}

}  // namespace detail

}  // namespace aurora