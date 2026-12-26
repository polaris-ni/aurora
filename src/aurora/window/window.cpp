#include "aurora/window/window.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <ranges>

#include "aurora/core/aurora_assert.h"
#include "aurora/core/log.h"
#include "aurora/core/strict_mode.h"
#include "aurora/core/transform.h"
#include "aurora/debug/debug_paint.h"
#include "aurora/environment/media_query.h"
#include "aurora/perf/profiler.h"
#include "aurora/render/detail/paint_timing.h"
#include "aurora/window/window_chrome.h"

namespace aurora {

/// @brief 帧渲染计划：由脏追踪阶段产出，供后续 begin/layout/paint/present 使用。
struct Window::FramePlan {
    bool do_layout = true;  ///< 本帧是否需要 layout。
    bool whole_tree_relayout = true;  ///< 是否整树重排（否则仅 dirty boundary 局部）。
    std::vector<Rect> dirty_dev;  ///< 设备坐标脏矩形。
    Rect clip_logical{};  ///< 逻辑坐标裁剪区。
};

namespace detail {

auto next_host_id() -> std::uint64_t {
    static std::atomic<std::uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

/// @brief CSD 安全区自动下沉根壳（框架私有，`Window::present_root` 专用）。
///
/// 应用根统一挂到本壳下：壳的修饰链挂 `PaddingEdges(surface.content_inset())`（Wayland CSD
/// 自绘标题栏/边框的预留区），测量期由修饰把约束按内缩量收紧、绘制/命中期由修饰把内容盒
/// 平移 (left, top)——几何全部复用 `Modifier` 既有机制，命中链 `HitNode.origin` 与绘制
/// 原点天然同源。inset 为零（Win32/X11 原生非客户区）时修饰链为空，行为与历史上逐位一致。
/// @note Thread: main-thread only
class ContentInsetRoot final : public SingleChild {
  public:
    ContentInsetRoot() = default;

    /// @brief 运行时替换壳下应用根（转调 protected `SingleChild::set_child`，内部已标脏）。
    /// @param child 新的应用根（移入壳）。
    auto adopt(Node child) -> void { set_child(std::move(child)); }

    /// @brief 类型名（诊断/命中链用；框架私有壳不进 CodeSpec 序列化）。
    /// @return 恒为 "ContentInsetRoot"。
    [[nodiscard]] auto type_name() const -> const char * override { return "ContentInsetRoot"; }

  protected:
    /// @brief 内容区布局：c 已被 PaddingEdges 收紧，直接测子并把子 bounds 写回内容区原点。
    /// @param c 修饰收紧后的内容区约束。
    /// @param ctx 构建上下文。
    /// @return 子节点测得尺寸（基类测量链加回内缩后即壳自身尺寸 = 窗口尺寸）。
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        // 此处收到的 c 已被 PaddingEdges 修饰收紧为内容区约束（见 Widget::layout 的修饰测量链）；
        // 子 bounds 存「相对壳内容区」的局部坐标（原点 0），下沉平移由修饰链在绘制/命中期统一施加。
        if (!child_) {
            return c.max;  // 壳先于应用根存在（present_root 每帧先接线再渲染），理论上不可达
        }
        const Size child_size = child_.widget().layout(c, ctx);
        child_.set_bounds(Rect{.origin = Point{}, .size = child_size});
        return child_size;
    }
};

}  // namespace detail

Window::Window(std::unique_ptr<Surface> surface)
    : surface_(std::move(surface)), inset_root_(std::make_shared<detail::ContentInsetRoot>()) {}

auto Window::set_accessibility_rtl(bool rtl) const -> void {
    if (surface_) {
        surface_->set_accessibility_rtl(rtl);
    }
}

auto Window::set_title(std::string t) -> void {
    title_ = std::move(t);
    if (surface_) {
        surface_->set_title(title_);  // 下发到后端；Headless/GLFW 为空实现，Win32 经 SetWindowText 生效
    }
}

auto Window::set_title_bar_style(const TitleBarStyle &style) const -> void {
    if (surface_) {
        surface_->set_title_bar_style(style);
    }
}

auto Window::set_window_frame_style(const WindowFrameStyle &style) const -> void {
    if (surface_) {
        surface_->set_window_frame_style(style);
    }
}

auto Window::set_title_bar_icon(const std::shared_ptr<Image> &icon) const -> void {
    if (surface_) {
        surface_->set_title_bar_icon(icon);
    }
}

auto Window::close() const -> void {
    if (surface_) {
        surface_->close();
    }
}

auto Window::minimize() const -> void {
    if (surface_) {
        surface_->minimize();
    }
}

auto Window::toggle_maximize() const -> void {
    if (surface_) {
        surface_->toggle_maximize();
    }
}

auto Window::set_fullscreen(bool on) const -> void {
    if (surface_) {
        surface_->set_fullscreen(on);
    }
}

auto Window::set_visible(bool on) const -> void {
    if (surface_) {
        surface_->set_visible(on);
    }
}

auto Window::set_always_on_top(bool on) const -> void {
    if (surface_) {
        surface_->set_always_on_top(on);
    }
}

auto Window::begin_window_move() const -> void {
    if (surface_) {
        surface_->begin_window_move();
    }
}

auto Window::begin_window_resize(WindowResizeEdge edge) const -> void {
    if (surface_) {
        surface_->begin_window_resize(edge);
    }
}

auto Window::set_theme(Theme t) -> void {
    theme_ = std::move(t);
    theme_pending_ = true;
    force_full_redraw();
}

auto Window::set_theme_style(ThemeStyle s) -> void {
    if (style_.has_value() && *style_ == s) {
        return;  // 同值重推：解算结果不变，不值得清一次子树缓存、更不值得整帧重绘
    }
    style_ = s;
    theme_pending_ = true;
    force_full_redraw();
}

auto Window::set_os_color_scheme(ColorScheme s) -> void {
    if (os_scheme_ == s) {
        return;  // 同档重推（宿主 attach 时常见）：解算结果不变，不置挂起位、不整帧重绘
    }
    os_scheme_ = s;
    theme_pending_ = true;
    force_full_redraw();
}

auto Window::set_locale(Locale loc) -> void {
    locale_ = std::move(loc);
    locale_pending_ = true;
}

auto Window::set_catalog(MessageCatalog *catalog) -> void {
    if (catalog_.has_value() && *catalog_ == catalog) {
        return;  // 同档重推：解算结果不变，不置挂起位
    }
    catalog_ = catalog;
    catalog_pending_ = true;
}

auto Window::begin_frame() const -> Result<bool> {
    return surface_->begin_frame(static_cast<int>(size().width), static_cast<int>(size().height));
}

auto Window::present_root(Node &root) -> Result<bool> {
    // ---- CSD 安全区自动下沉（specification/07-environment-modifier.md §3.1）----
    // 应用根统一挂到框架私有壳 `detail::ContentInsetRoot` 下：`Surface::content_inset()`
    // （Wayland CSD 自绘装饰预留）经壳的 PaddingEdges 修饰自动下沉应用内容，应用无需
    // （也不应再）手动消费 `MediaQuery::padding`——根注入的 padding 已归零，见 prepare_context。
    // inset 为零时修饰链为空，与历史行为逐位一致；inset 变化（如进出全屏归零）整帧重排重绘。
    const EdgeInsets inset = surface_->content_inset();
    // 内部重入识别：同步重渲染回调（WM_PAINT 等）把 `cached_root_`（即壳）喂回本入口，
    // 此时应用根未变，绝不可把壳 adopt 进壳自己（自引用环 ⇒ 段错误）。
    const bool reentered_with_shell = root.operator->() == inset_root_.operator->();
    bool app_root_changed = false;
    if (!inset_root_ready_ || (!reentered_with_shell && root.operator->() != app_root_.operator->())) {
        app_root_ = root;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): inset_root_ 构造即 ContentInsetRoot
        static_cast<detail::ContentInsetRoot &>(inset_root_.widget()).adopt(root);
        inset_root_ready_ = true;
        app_root_changed = true;
    }
    if (applied_inset_.left != inset.left || applied_inset_.top != inset.top ||
        applied_inset_.right != inset.right || applied_inset_.bottom != inset.bottom) {
        applied_inset_ = inset;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): inset_root_ 构造即 ContentInsetRoot
        static_cast<detail::ContentInsetRoot &>(inset_root_.widget())
            .set_modifier((inset.left == 0.0F && inset.top == 0.0F && inset.right == 0.0F && inset.bottom == 0.0F)
                              ? Modifier{}
                              : Modifier{}.padding(inset));
        force_full_redraw();  // 内缩量变化 ⇒ 子树约束与绘制位置同时变化：整帧重排重绘
    }
    Node &presented = inset_root_;  // 后续帧管线统一以壳为根

    cached_root_ = presented;  // 缓存当前根，供 resize/WM_PAINT 同步重渲染回调使用
    wire_present_request_once();
    if (presenting_) {
        return true;  // 防重入兜底（理论上不可达，回调已拦截）
    }
    presenting_ = true;
    struct PresentGuard {
        bool *flag = nullptr;
        explicit PresentGuard(bool &f) : flag(&f) {}
        ~PresentGuard() {
            if (flag != nullptr) {
                *flag = false;
            }
        }
        PresentGuard(const PresentGuard &) = delete;
        auto operator=(const PresentGuard &) -> PresentGuard & = delete;
        PresentGuard(PresentGuard &&) = delete;
        auto operator=(PresentGuard &&) -> PresentGuard & = delete;
    } guard{presenting_};
    // 渲染插桩帧作用域：开帧清零 RenderCounters 并重置 Profiler 当帧 zone；
    // 离开 present_root 时闭帧。数据在闭帧后仍可读，供基准采集器快照。
    // AURORA_ENABLE_PROFILING 关闭时本行完全消失（零开销）。
    AURORA_PROFILE_FRAME();
    idle_frame_ = false;  // 进入 present_root 即视为非 idle；idle 跳过分支会重新置 true
    // 无障碍开关换档同步：必须排在脏区计划**之前**——计划一旦判定「无脏无布局变化」就整帧跳过，
    // 在那之后标脏的换档信号会随本帧一起丢掉，「开关置位 → 生效值变」退化成「等到下次交互」。
    sync_accessibility_fold();

    FramePlan plan;
    if (dirty_tracking_) {
        if (auto skip = evaluate_dirty_plan(presented, app_root_changed, plan)) {
            return *skip;
        }
    }

    Painter &p = surface_->painter();
    // GPU 帧路径：Surface 提供 RhiFrameSink 时整帧录制为 DisplayList，随后批量回放栅格。
    // 软件路径逐行不动；两路径不做逐命令混合（同帧软硬混渲引入合成次序歧义）。
    rhi::RhiFrameSink *gpu_sink = gpu_fallback_ ? nullptr : surface_->gpu_backend();
    DisplayList frame_dl;
    if (gpu_sink != nullptr) {
        // GPU 恒全量重绘：partial clip 依赖「上帧软件像素保留」，GPU 每帧整帧重建，禁用之。
        plan.clip_logical = Rect{};
        p.record(frame_dl);
    }
    auto bf = begin_frame_for_plan(plan);
    if (!bf) {
        if (gpu_sink != nullptr) {
            p.stop();
        }
        return bf;
    }

    BuildContext const ctx = prepare_context(presented, app_root_changed);
    const double layout_ms = run_layout(presented, plan, ctx);
    const double paint_ms = run_paint(p, presented, ctx, plan);
    // 无障碍根注入：布局与绘制都完成后语义树几何才有效，故放在 paint 之后。
    // 走宿主级通道而非 `accessibility_provider()`：桥惰性构造，首个平台查询到达
    // 时它才存在，此时若无注入记录就无根可投影。无桥后端为 no-op。
    surface_->set_accessibility_root(&presented.widget());
    const bool hud_refreshed = compose_hud_maybe(p, ctx);
    if (gpu_sink != nullptr) {
        p.stop();  // HUD 合成命令亦入帧级 DL，录制到此收口
        return present_gpu_frame(*gpu_sink, frame_dl, plan, hud_refreshed, layout_ms, paint_ms);
    }
    return finish_present(plan, hud_refreshed, layout_ms, paint_ms);
}

auto Window::enable_dirty_tracking(bool on) -> void {
    dirty_tracking_ = on;
    first_frame_ = true;  // 重新启用后首帧强制全绘
    layout_dirty_ = true;  // 重新启用后首帧强制重排
    dirty_.clear();
}

auto Window::force_full_redraw() -> void {
    layout_dirty_ = true;
    dirty_.mark_all();  // 全窗标脏：下一帧无视增量矩形，整个视口从零基底重合成。
}

auto Window::set_overlay(std::shared_ptr<Widget> overlay) -> void {
    overlay_ = std::move(overlay);
    hud_rendered_ = false;  // 强制下一帧重绘 HUD 缓冲（含开关/首次设置）
}

auto Window::hud_refresh_pending() const -> bool {
    return overlay_ && (!hud_rendered_ || elapsed_since_hud_refresh_ms() >= AURORA_HUD_REFRESH_MS);
}

auto Window::hud_refresh_due_ms() const -> double {
    if (!overlay_) {
        return -1.0;
    }
    if (!hud_rendered_) {
        return 0.0;  // 尚未渲染过（首帧 / 刚 set_overlay）→ 立即到期
    }
    const double since_ms = elapsed_since_hud_refresh_ms();
    return since_ms >= AURORA_HUD_REFRESH_MS ? 0.0 : AURORA_HUD_REFRESH_MS - since_ms;
}

auto Window::has_pending_dirty() const -> bool {
    if (!dirty_tracking_) {
        return true;
    }
    return first_frame_ || layout_dirty_ || !dirty_.is_empty() || has_live_dirty_boundary();
}

auto Window::has_live_dirty_boundary() const -> bool {
    return std::ranges::any_of(dirty_boundaries_, [](const std::weak_ptr<Widget> &wp) { return !wp.expired(); });
}

auto Window::install_dirty_sink(Widget &root_widget) -> void {
    root_widget.on_subtree_dirty = [this](Widget &w, bool layout) -> void {
        if (layout) {
            // boundary 自身 layout 脏：登记到脏集合，由 present_root 局部重排，
            // 不置根脏（避免整树重排）。以 weak_ptr 持有，跨帧销毁安全。
            // weak_from_this 为空表示该控件不由 shared_ptr 持有（无法登记），回落整树重排。
            const std::shared_ptr<Widget> sp = w.is_relayout_boundary() ? w.weak_from_this().lock() : nullptr;
            if (sp) {
                register_dirty_boundary(sp);
            } else {
                layout_dirty_ = true;  // 非 boundary（或无法登记）：下一帧整树重排
            }
        }
        // 标记控件本次标脏应覆盖的绝对（窗口逻辑 dp）几何，使脏区裁剪命中精确区域；
        // 空盒（未绘制过/尺寸为 0）被 mark 忽略。布局脏仍走 mark_all → 整帧重绘。
        // 用 dirty_bounds() 而非 paint_bounds()：统一焦点环画在自身盒外（见 Widget::paint_content），
        // 只按自身盒标脏会让环带落在裁剪之外——获焦那帧环画不上屏，失焦那帧上一帧的环残留成
        // 「盒外一圈环色」。
        dirty_.mark(w.dirty_bounds());
    };
}

auto Window::register_dirty_boundary(std::weak_ptr<Widget> b) -> void {
    const auto sp = b.lock();
    if (!sp) {
        return;  // 已销毁，无需登记
    }
    const Widget *const raw = sp.get();
    for (const auto &e : dirty_boundaries_) {
        if (e.lock().get() == raw) {
            return;  // 去重（按被控对象指针）
        }
    }
    dirty_boundaries_.push_back(std::move(b));
}

auto Window::elapsed_since_hud_refresh_ms() const -> double {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - hud_last_refresh_).count();
}

auto Window::render_hud(const BuildContext &ctx) -> void {
    const Size sz = size();
    const float s = surface_->scale_factor();
    const int w = static_cast<int>(std::lround(sz.width));
    const int h = static_cast<int>(std::lround(sz.height));
    if (!hud_painter_) {
        hud_painter_ = std::make_unique<Painter>();
    }
    if (hud_painter_->width() != w || hud_painter_->height() != h || hud_scale_ != s) {
        hud_painter_->set_scale(s);
        hud_painter_->begin(w, h);  // 逻辑 dp → 内部按 scale 放大为物理缓冲
        hud_scale_ = s;
    } else {
        hud_painter_->clear_rect(
            Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = sz});  // 清回透明零基底，避免与上帧叠加
    }
    // 叠加层控件在 on_paint 内以逻辑坐标绘制；bounding 用整窗逻辑尺寸（与 composite 1:1 对齐）。
    overlay_->paint(*hud_painter_, Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = sz}, ctx);
    hud_last_refresh_ = std::chrono::steady_clock::now();
    hud_rendered_ = true;
}

auto Window::wire_present_request_once() -> void {
    if (present_wired_) {
        return;
    }
    // 性能：把「立即重绘请求」接为对缓存根再渲染一帧——后端在几何变化
    // （Win32 WM_SIZE 最大化/缩放）或系统要求重绘（WM_PAINT）时调用，使帧缓冲在
    // DWM 合成前已为新尺寸内容，从根源消除最大化白闪/黑屏。
    // 尺寸未变且无脏时本调用被脏追踪跳过（上帧缓冲仍有效，由后端兜底 blit）。
    surface_->set_present_request([this]() -> void {
        if (presenting_ || !cached_root_) {
            return;  // 防重入：渲染期间抓到的系统消息不得递归重渲染
        }
        // 系统要求的重绘（WM_PAINT/WM_SIZE）：窗口表面可能已失效（最小化还原、
        // 遮挡揭开），即便脏追踪判定整帧跳过，也必须重新上屏兜底（见下方跳帧分支）。
        system_redraw_ = true;
        (void)present_root(cached_root_);
        system_redraw_ = false;
    });
    present_wired_ = true;
}

auto Window::evaluate_dirty_plan(Node &root, bool root_changed, FramePlan &plan) -> std::optional<Result<bool>> {
    const bool size_changed = size().width != last_size_.width || size().height != last_size_.height;
    if (root_changed) {
        // 根节点变化（如导航切换页面）：必须整体重绘，避免停留旧页面。
        dirty_.mark_all();
        layout_dirty_ = true;
    }
    // 无绘制脏、无布局脏、无待重排边界、尺寸未变、根未变 → 整帧跳过（上帧画面仍有效）
    // 待重排边界必须计入：边界请求的布局脏其脏矩形可能为空（零尺寸 / 被裁到视口外），
    // `dirty_.mark` 忽略空盒后只剩 `dirty_boundaries_` 一处记账，漏判即把这次重排静默丢弃。
    if (!first_frame_ && dirty_.is_empty() && !layout_dirty_ && !size_changed && !has_live_dirty_boundary()) {
        // 软件路径下帧缓冲保留上一帧像素（本帧不重跑 `begin_frame`），故「只刷 HUD」可行：
        // 把到期的叠加层重新合成到既有画面再全量上屏即可，不重排、不重绘整树。
        // GPU 路径的软件缓冲只有底色（控件像素在 GPU 侧），裸 present 会计上屏一屏空白，
        // 故该路径只能标全脏、退回下方完整渲染决策（含帧级 DL 录制与回放）。
        const bool software_buffer_valid = surface_->gpu_backend() == nullptr || gpu_fallback_;
        const bool hud_due = hud_refresh_pending();
        if (software_buffer_valid && hud_due) {
            // 注意仍算 idle 帧：本帧没有渲染树，不能计入 FPS / 帧时间（否则 HUD 会用自己的
            // 刷新去抬高它自己显示的帧率）。`decide_wait` 侧另由 `hud_refresh_due_ms()` 保证
            // 这个「空闲」不会退化成无限深睡。
            idle_frame_ = true;
            return present_hud_only(root);
        }
        // 既无系统重绘请求、叠加层也没到期 → 真的无事可做，整帧跳过。
        if (!system_redraw_ && !hud_due) {
            idle_frame_ = true;  // 标记 idle 帧：无脏区、未做任何渲染
            return Result<bool>{true};
        }
        // 走到这里：系统要求重绘，或叠加层到期但软件缓冲不可复用。二者都需重新上屏。
        if (!software_buffer_valid) {
            // GPU 帧路径下 `present()` 上屏的是软件缓冲——而 GPU 模式 Painter 帧缓冲只铺
            // 底色、从无控件像素，直接 present 等于闪一屏空白。故标全脏落回下方正常渲染
            // 决策（本帧不再 idle），走完整的「重录帧 DL → replay → sink.end_frame」；
            // is_full 已保证无裁剪、全量上屏。
            dirty_.mark_all();
        } else {
            surface_->set_present_dirty({});  // 空向量 = 全量 blit（不残留旧增量脏区）
            return present();
        }
    }
    // 布局决策：首帧、布局脏或尺寸变化时必须重排；否则复用上帧 Node 几何仅重绘。
    plan.do_layout = first_frame_ || layout_dirty_ || size_changed || !dirty_boundaries_.empty();
    // 捕获整树重排决策快照：layout_dirty_ / first_frame_ 在下方即刻清 0，布局块须用本快照
    // 判定「整树重排」还是「仅脏 boundary 子树局部重排」；否则首帧/根脏帧会误走局部分支
    // （layout_dirty_ 已被清 0）→ 整树不重排（Root.on_layout 调用次数归零，边界尺寸未初始化）。
    plan.whole_tree_relayout = layout_dirty_ || first_frame_ || size_changed;
    // 捕获脏矩形（逻辑→设备坐标）供增量上屏；布局/尺寸变化整帧重绘则全量上传。
    if (!plan.do_layout) {
        const float s = surface_->scale_factor();
        for (const Rect &r : dirty_.rects()) {
            plan.dirty_dev.push_back(Rect{.origin = Point{.x = r.origin.x * s, .y = r.origin.y * s},
                                          .size = Size{.width = r.size.width * s, .height = r.size.height * s}});
        }
        // 脏区裁剪绘制：把脏矩形并界作为裁剪矩形（逻辑 dp，与 Painter push_clip 同坐标系）。
        // 逐像素裁剪保证脏区重绘与整帧绘制逐位一致——即便脏区边界外控件有文本/AA 溢出，
        // 其溢出像素也会被裁剪到与整帧等价的结果，不引入绘制残留。
        if (!dirty_.is_full() && !dirty_.is_empty()) {
            plan.clip_logical = dirty_.merged_bounds();
        }
    }
    // 脏区规模计数：必须在下方 dirty_.clear() 之前快照。
    // dirty_area_ratio 取「合并包围盒 / 视口」——它才是实际被裁剪重绘的面积，
    // 逐矩形面积和会因重叠而失真（且可能 > 1）。
    AURORA_PROFILE_SET(dirty_rect_count, static_cast<std::uint32_t>(dirty_.rects().size()));
    AURORA_PROFILE_SET(dirty_area_ratio, [this]() -> double {
        const Size vp = size();
        if (vp.width <= 0.0F || vp.height <= 0.0F || dirty_.is_empty()) {
            return 0.0;
        }
        if (dirty_.is_full()) {
            return 1.0;
        }
        const Rect mb = dirty_.merged_bounds();
        return static_cast<double>(mb.size.width) * static_cast<double>(mb.size.height) /
               (static_cast<double>(vp.width) * static_cast<double>(vp.height));
    }());
    // 渲染前清脏：渲染期间产生的新脏标记（如动画驱动的 State 变更）保留到下一帧。
    dirty_.clear();
    layout_dirty_ = false;
    first_frame_ = false;
    last_size_ = size();
    return std::nullopt;
}

auto Window::begin_frame_for_plan(const FramePlan &plan) const -> Result<bool> {
    const bool partial_clip = plan.clip_logical.size.width > 0.0F && plan.clip_logical.size.height > 0.0F;
    // 全量重绘标记：无裁剪帧 = 整个视口从零基底重新合成。
    AURORA_PROFILE_SET(full_redraw, !partial_clip);
    if (!partial_clip) {
        return begin_frame();
    }
    return Result<bool>{true};
}

auto Window::sync_accessibility_fold() -> void {
    const AccessibilitySettings fold = current_accessibility_settings();
    const bool differs = fold.high_contrast != last_accessibility_fold_.high_contrast ||
                         fold.resolved_font_scale() != last_accessibility_fold_.resolved_font_scale() ||
                         fold.reduce_motion != last_accessibility_fold_.reduce_motion;
    last_accessibility_fold_ = fold;
    if (!differs || theme_.has_value()) {
        return;
    }
    theme_pending_ = true;
    force_full_redraw();
}

auto Window::resolved_root_theme() const -> const Theme & {
    if (theme_.has_value()) {
        return *theme_;
    }
    const ThemeStyle style = style_.value_or(Theme::default_style());
    const ColorScheme scheme = (os_scheme_ == ColorScheme::Dark) ? ColorScheme::Dark : ColorScheme::Light;
    const AccessibilitySettings accessibility = current_accessibility_settings();
    if (!root_theme_cache_ || root_theme_cache_->style != style || root_theme_cache_->scheme != scheme ||
        root_theme_cache_->high_contrast != accessibility.high_contrast ||
        root_theme_cache_->font_scale != accessibility.resolved_font_scale() ||
        root_theme_cache_->reduce_motion != accessibility.reduce_motion) {
        root_theme_cache_ = RootThemeCache{
            .style = style,
            .scheme = scheme,
            .high_contrast = accessibility.high_contrast,
            .font_scale = accessibility.resolved_font_scale(),
            .reduce_motion = accessibility.reduce_motion,
            .value = Theme::from_style(style, scheme, accessibility),
        };
    }
    return root_theme_cache_->value;
}

auto Window::prepare_context(Node &root, bool root_changed) -> BuildContext {
    MediaQuery mq = MediaQuery::from_surface(*surface_);
    {
        // 安全区已由框架自动下沉消费（present_root 的 detail::ContentInsetRoot 壳）：
        // 根注入的 padding 归零、size 折算为内容区——应用无需也不应再手动消费
        // MediaQuery::padding（再消费即双重内缩）。原始占用区仍可经 Window::content_inset()
        // 或自建 MediaQueryProvider 获取。
        const EdgeInsets inset = surface_->content_inset();
        if (inset.left != 0.0F || inset.top != 0.0F || inset.right != 0.0F || inset.bottom != 0.0F) {
            mq.padding = EdgeInsets{};
            mq.size = Size{.width = std::max(0.0F, mq.size.width - inset.horizontal()),
                           .height = std::max(0.0F, mq.size.height - inset.vertical())};
        }
    }
    root_env_.set<MediaQuery>(mq);
    // 注入窗口级生命周期快照：子树可 ctx.env->get<WindowState>() / ctx.env->get<WindowMode>() 读取。
    root_env_.set<WindowState>(window_state_);
    root_env_.set<WindowMode>(window_mode_);
    // 注入根主题（默认根注入）：子树无 `ThemeScope` 时经 `inherit_theme(ctx)` 读到此值；
    // 三级优先链 = 显式 set_theme > set_os_color_scheme 推入的 OS 档 > 明色，其中风格轴由
    // set_theme_style / `Theme::default_style()` 定档（两轴解算见 resolved_root_theme）。子树自建
    // `ThemeScope` 仍按「最近祖先优先」覆盖此默认。
    root_env_.set<Theme>(resolved_root_theme());
    // 注入窗口 chrome 服务（与状态快照同源，同一 Surface；此处 surface_ 已解引用必非空）：
    // 子树控件经 ctx.env->get<WindowChrome>() 驱动移动/缩放/最小化/最大化/全屏/关闭。
    root_env_.set<WindowChrome>(WindowChrome{&*surface_});
    // 注入窗口级 locale（`set_locale` 一旦设定即自下一帧起每帧生效）：子树无 `LocaleProvider`
    // 时控件经 `ctx.environment<Locale>()` 读到此值。未设定则**不注入**——`Environment` 没有
    // 撤销接口，注入与否只取决于本 setter 是否被调用过，「未注入回落缺省档」口径因此保持稳定。
    if (locale_.has_value()) {
        root_env_.set<Locale>(*locale_);
    }
    // 注入窗口级词表作用域（`set_catalog` 一旦设定即自下一帧起每帧生效）：子树无
    // `MessageCatalogProvider` 时控件经 `catalog_of(ctx)` 读到此值；`nullptr` 是有效入参，
    // 表示回落进程级 `default_catalog()`（环境没有撤销接口，据此覆盖实现「撤销」）。
    if (catalog_.has_value()) {
        root_env_.set<MessageCatalog *>(*catalog_);
    }
    // 书写方向随 locale 走（`set_locale` 一设定即每帧参与）：RTL 语言（ar/he/fa/ur…）开箱即
    // RTL，不必宿主再手工接线 `set_directionality`。三处细节：
    //  - **宿主显式方向优先**：`set_directionality` 置了 `host_set` 就写宿主的档，locale 只
    //    在「宿主从未表态」时决定方向。两路都每帧写同一槽位，故宿主中途改口也能立刻生效
    //    （`Environment` 没有撤销接口，靠「每帧覆盖」而不是「注入/撤注」保持一致）。
    //  - **未设 locale 且宿主未表态时不注入**：`explicit_text_direction` 返回 nullopt，shaping
    //    保持按内容 guess——这是默认行为逐位不变的前提。
    //  - **换档要向下失效**：文本的层序与对齐都按方向解算，只改环境不失效会让后代停在旧方向
    //    （与 locale / theme 换档同口径，判据取「与上一帧注入值不同」而非每帧清）。
    std::optional<TextDirection> next_direction;
    if (const Directionality &host_dir = current_directionality(); host_dir.host_set) {
        next_direction = host_dir.direction;
    } else if (locale_.has_value()) {
        next_direction = locale_->text_direction();
    }
    if (next_direction != injected_direction_) {
        injected_direction_ = next_direction;
        root.widget().invalidate_subtree_caches();
    }
    if (next_direction.has_value()) {
        root_env_.set<Directionality>(
            Directionality{.direction = *next_direction, .host_set = current_directionality().host_set});
    }
    // 换档那一帧：整子树布局 / Display List 缓存清零。脏标记只向上溯达祖先，后代若不被失效
    // 就会沿用旧 locale 在布局期解析出的文本（见 `Widget::invalidate_subtree_caches`）。
    // 判据取 setter 置位的挂起标志而非比对新旧值：`Locale` 无等价性要求，且本 setter 由应用
    // 显式调用（低频），多清一次只等于一次重排，不影响稳态帧。
    if (locale_pending_) {
        locale_pending_ = false;
        root.widget().invalidate_subtree_caches();
    }
    // 词表换档同理：后代在布局期按环境目录解析文本，不向下失效就停在旧词表那帧的解析结果。
    if (catalog_pending_) {
        catalog_pending_ = false;
        root.widget().invalidate_subtree_caches();
    }
    // 主题换档同理：上面 `root_env_.set<Theme>` 已注入新档，但后代的布局 / Display List 缓存
    // 仍是旧档解算结果——脏标记只向上溯达祖先，后代不主动失效就停在旧观感（常驻树上换肤必现）。
    // 判据同样取挂起标志而非比对新旧主题：`Theme` 无等价性要求，且本组 setter 由应用显式调用
    // （低频），多清一次只等于一次重排，不影响稳态帧的缓存收益。
    if (theme_pending_) {
        theme_pending_ = false;
        root.widget().invalidate_subtree_caches();
    }
    BuildContext ctx;
    ctx.env = &root_env_;
    ctx.host_id = host_id_;  // 宿主身份：控件据此判「是否同一宿主」（见 BuildContext::host_id）
    ctx.scale_factor = surface_->scale_factor();
    ctx.size = size();
    // 首次（或根变化后的新树）自动挂载：接线响应式订阅，使 State/修饰变更能标脏重绘。
    if (!root_mounted_ || root_changed) {
        root.widget().mount(ctx);
        root_mounted_ = true;
    }
    // 安装子树脏汇聚点（见 install_dirty_sink）：仅在根控件实例变化时安装一次——
    // 后代脏经布局父链上溯至根，动态新建的子控件天然被覆盖，无需每帧重接。
    // 必须在 layout / paint 之前完成：这两个阶段内产生的脏（延期布局、自驱动动画在
    // on_paint 中 mark_needs_paint）需被本帧捕获，才能驱动下一帧。
    if (sink_root_.lock().get() != root.operator->()) {
        install_dirty_sink(root.widget());
        sink_root_ = root.widget().weak_from_this();
    }
    return ctx;
}

auto Window::relayout_boundary_widget(Widget &w, const BuildContext &ctx) -> void {
    const Size before = w.size();
    w.layout(w.cached_constraints(), ctx);
    if (strict_mode() == StrictMode::On) {
        // StrictMode 影子校验：合法 boundary 的尺寸只由约束决定，滚动（约束不变）
        // 不应改变其尺寸；若变化说明它实际依赖子节点，误判为 boundary。
        const Size after = w.size();
        // NDEBUG 下 AURORA_ASSERT 整体裁切，本行变量不再被读取——标注避免 -Wunused-variable。
        [[maybe_unused]] const bool size_unchanged =
            std::fabs(before.width - after.width) < 1e-3F && std::fabs(before.height - after.height) < 1e-3F;
        AURORA_ASSERT(
            size_unchanged,
            "relayout boundary misjudged: the boundary size changes across relayouts, so it depends on its "
            "children and cannot serve as a relayout boundary");
    }
}

auto Window::run_layout(Node &root, const FramePlan &plan, const BuildContext &ctx) -> double {
    // 布局整棵子树：LayoutBuilder 等依赖 layout 阶段构建子节点（约束不变则复用缓存），
    // 也是根 MediaQuery 注入对子树可见的前提。
    Constraints c;
    c.max = size();
    const auto t_layout_start = std::chrono::steady_clock::now();
    {
        AURORA_PROFILE_SCOPE("Window::layout");
        if (plan.do_layout) {
            if (plan.whole_tree_relayout) {
                // 根级脏（首帧/尺寸变化/非 boundary 子节点脏）：整树重排，沿途刷新所有布局缓存。
                root.widget().layout(c, ctx);
                dirty_boundaries_.clear();
            } else {
                // 仅脏 relayout boundary 子树局部重排；子树内未脏节点靠布局缓存短路跳过，
                // 复杂度从「全树节点数」降至「可见/脏 boundary 子树节点数」。
                for (const auto &wp : dirty_boundaries_) {
                    auto sp = wp.lock();
                    if (!sp) {
                        // boundary 已在帧间被销毁（如滚动中被回收的 lazy row）
                        // 跳过：其子树已不存在，无需重排，且避免悬垂指针 use-after-free。
                        continue;
                    }
                    relayout_boundary_widget(*sp, ctx);
                }
                dirty_boundaries_.clear();
            }
        }
    }
    const auto t_layout_end = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(t_layout_end - t_layout_start).count();
}

auto Window::run_paint(Painter &p, Node &root, const BuildContext &ctx, const FramePlan &plan) const -> double {
    const auto t_paint_start = std::chrono::steady_clock::now();
    {
        AURORA_PROFILE_SCOPE("Window::paint");
        detail::PaintTimer const scene_guard{&detail::paint_timing().scene};  // [性能排查] 整段 widget 绘制耗时
#ifdef AURORA_ENABLE_DEBUG
        // 调试帧计数器前移：使本帧 render_into 打的重绘标记与当前帧一致（repaint_highlight 时序）。
        if (debug::any_flag_enabled()) {
            debug::bump_debug_frame();
        }
#endif
        const Rect full_bounds{.origin = Point{.x = 0, .y = 0}, .size = size()};
        // 部分裁剪帧：跳过 begin_frame 保留上帧缓冲（Headless/D3D11 的 begin 会清零整帧，
        // Win32 尺寸不变时保留），再把裁剪区重置为零基底后裁剪重绘——裁剪内从零基底
        // 重新合成（与整帧重绘同序同基底），裁剪外沿用上帧像素，两侧均与整帧重绘
        // 逐位一致；若直接 begin_frame 则裁剪外被清零，产生黑屏/残留。
        if (plan.clip_logical.size.width > 0.0F && plan.clip_logical.size.height > 0.0F) {
            p.set_skip_dl_record(true);  // 抑制 DL 录制/回放：partial clip 下录制会丢失 clip 外子节点命令
            p.clear_rect(plan.clip_logical);  // 裁剪区先回到新帧零基底，避免与上帧像素双重混合
            p.push_clip(plan.clip_logical);
            // 以后端 begin_frame 的底色重铺脏区：跳过 begin_frame 保留了上帧缓冲，但脏区已被
            // clear_rect 归零；若不重铺底色，脏区内无不透明背景的控件（裸 Text / 无背景 LazyList
            // 子项）会露出零基底（黑）。铺不透明底色（a>0）覆盖零基底后再绘制内容，与整帧
            // begin_frame「铺底色 + 绘树」逐位一致（透明底色的后端如 Headless/D3D11 跳过重铺，
            // 零基底本就与其 begin_frame 一致）。
            if (const Color cc = surface_->clear_color(); cc.a > 0) {
                p.fill_rect(plan.clip_logical, cc);
            }
            root.widget().paint(p, full_bounds, ctx);
#ifdef AURORA_ENABLE_DEBUG
            // 可视化调试叠加层必须在**同一裁剪域内**叠加：若在 pop_clip 后整窗叠加，
            // 半透明引导框会在脏区外对上帧已叠加过的像素**二次混色**，破坏「脏区重绘 ==
            // 整帧重绘逐位一致」不变量（itest_dirty_clip_paint 全家踩坑）。
            if (debug::any_flag_enabled()) {
                debug::paint_debug_overlays(p, root.widget(),
                                            Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = size()}, ctx);
            }
#endif
            p.pop_clip();
            p.set_skip_dl_record(false);
        } else {
            root.widget().paint(p, full_bounds, ctx);
#ifdef AURORA_ENABLE_DEBUG
            // 全树绘制后统一叠加可视化调试层（layout_guides / relayout_boundaries /
            // layer_borders / repaint_highlight / overdraw），画在 app 树之上。
            if (debug::any_flag_enabled()) {
                debug::paint_debug_overlays(p, root.widget(),
                                            Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = size()}, ctx);
            }
#endif
        }
    }
    // [性能排查] 提交本绘制帧的光栅计时快照（idle 帧不进此域，不会用零值覆盖上一绘制帧）。
    detail::commit_paint_frame(true);
    const auto t_paint_end = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(t_paint_end - t_paint_start).count();
}

auto Window::compose_hud_maybe(Painter &p, const BuildContext &ctx) -> bool {
    // ---- 分层 HUD 叠加层 ----
    // 叠加层独立于 widget 树，仅按 AURORA_HUD_REFRESH_MS 重绘离屏缓冲；每帧（full / partial 均）
    // 合成到主缓冲。面板为不透明，故叠在「保留自上一帧」的主缓冲之上不会产生重影；app 树仅在
    // 自身脏时重绘，叠加层刷新开销被隔离在离屏缓冲内（~1–2ms），不触发整树重绘。
    bool hud_refreshed = false;
    if (overlay_) {
        if (hud_refresh_pending()) {
            render_hud(ctx);
            hud_refreshed = true;
        }
        p.composite(*hud_painter_, Matrix2D::from_translate(0.0F, 0.0F));
    }
    return hud_refreshed;
}

auto Window::present_hud_only(Node &root) -> Result<bool> {
    const BuildContext ctx = prepare_context(root, false);
    Painter &p = surface_->painter();
    (void)compose_hud_maybe(p, ctx);  // 调用点已保证处于到期态，此处必然发生离屏重绘
    // 空脏向量 = 全量上传：HUD 像素可能落在 app 脏区之外，仅增量上传会让新 HUD 滞留在主缓冲。
    surface_->set_present_dirty({});
    return present();
}

auto Window::finish_present(const FramePlan &plan, bool hud_refreshed, double layout_ms, double paint_ms) const
    -> Result<bool> {
    const auto t_present_start = std::chrono::steady_clock::now();
    Result<bool> result{true};  // 本帧结果初值：块内由 present() 覆写为真实上屏结果。
    {
        AURORA_PROFILE_SCOPE("Window::present");
        // 把本帧脏矩形交给后端（空向量 = 全量上传）；增量上屏后端据此仅更新变化区。
        // 叠加层内容本帧发生变化（2Hz 重绘）时强制全量上传：HUD 像素可能落在 app 脏区之外，
        // 仅增量上传会让新 HUD 滞留在主缓冲、未上屏（最多 1 帧滞后）。未变化则复用增量脏区。
        surface_->set_present_dirty((overlay_ && hud_refreshed) ? std::vector<Rect>{} : plan.dirty_dev);
        result = present();
    }
    const auto t_present_end = std::chrono::steady_clock::now();
    const double present_ms = std::chrono::duration<double, std::milli>(t_present_end - t_present_start).count();
    // 记录阶段计时（写入本窗口绑定的统计实例，多窗口互不干扰）
    stats_->record_phases(layout_ms, paint_ms, present_ms);
    return result;
}

auto Window::present_gpu_frame(rhi::RhiFrameSink &sink, const DisplayList &frame_dl, const FramePlan &plan,
                               bool hud_refreshed, double layout_ms, double paint_ms) -> Result<bool> {
    const Size sz = size();
    if (!sink.begin_frame(static_cast<int>(sz.width), static_cast<int>(sz.height), surface_->scale_factor())) {
        gpu_fallback_ = true;
        AURORA_LOG_INFO("gpu-gl", "GPU backend begin_frame failed; permanently falling back to software raster");
        frame_dl.replay(surface_->painter());
        return finish_present(plan, hud_refreshed, layout_ms, paint_ms);
    }
    frame_dl.replay(sink.backend());  // 帧命令回放进 GPU 后端栅格化。
    sink.end_frame();  // 收口 GPU 帧：提交并驱动上屏。
    return finish_present(plan, hud_refreshed, layout_ms, paint_ms);
}

}  // namespace aurora
