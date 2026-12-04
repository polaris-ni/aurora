#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_set>

#include "aurora/animation/timeline.h"
#include "aurora/core/types.h"
#include "aurora/navigation/hero.h"
#include "aurora/navigation/route.h"
#include "aurora/render/painter.h"
#include "aurora/state/state.h"
#include "aurora/widget/widget.h"

namespace aurora {

/// @brief 转场合成层（specification/05-event-navigation.md §7.4）：在导航转场进行中叠加渲染「旧页」与「新页」两棵子树，
/// 按 `progress`（0→1）合成淡入淡出、水平滑动或视差推入，进度到 1 后由 `NavigatorHost` 丢弃旧页。
///
/// 自身不持有动画：外部 `Animator` 通过 `AnimationController` 绑定 `progress` 状态驱动本层。
/// 两页均按本层满尺寸布局并在本层范围内裁剪：`Fade` 用 `Painter::set_alpha` 做交叉淡变，`Slide`
/// 整体平移一个层宽，`Cupertino` 新页整幅平移、旧页只走三成宽度并逐帧压暗。
/// 绘制顺序：`Fade` / `Slide` 与 `Cupertino` 压入都是旧页在下、新页在上；`Cupertino` 返回时
/// **离场页在上**（下层页先画），否则视差重叠区会把离场页盖住。滑动方向由构造时的方向位决定：
/// 缺省旧页左出、新页右入（压入），反向则旧页右出、新页左入（返回）；方向位不参与淡入淡出的计算。
///
class TransitionLayer : public Widget {
  public:
    /// @brief 构造转场合成层：装载新旧两页并绑定进度源与转场类型。
    /// @param old_root 旧页子树根（可空；转场结束由 `NavigatorHost` 丢弃）。
    /// @param new_root 新页子树根（可空）。
    /// @param progress 转场进度状态（0→1，外部 `Animator` 驱动；非空且生命周期须覆盖本层）。
    /// @param kind 转场类型（`Fade` 交叉淡变 / `Slide` 整体平移 / `Cupertino` 视差推入）。
    /// @param reverse 滑动方向（false = 旧页左出新页右入；true = 旧页右出新页左入；Fade 下忽略）。
    TransitionLayer(Node old_root, Node new_root, State<double> *progress, TransitionKind kind, bool reverse = false)
        : old_(std::move(old_root)), new_(std::move(new_root)), progress_(progress), kind_(kind), reverse_(reverse) {}

    /// @brief 接入 `NavigatorHost` 的 Hero 注册表：捕获共享元素几何并在覆盖层做插值绘制。
    /// @param reg Hero 注册表（持有捕获态，move 进本层）。
    /// @param morphing 本帧 morphing tag 集合（宿主持有、覆盖层填充；可空 = 不记录）。
    auto set_hero_registry(std::shared_ptr<HeroRegistry> reg, std::unordered_set<std::string> *morphing) -> void {
        hero_reg_ = std::move(reg);
        morphing_ = morphing;
    }

    /// @brief 运行时类型名。
    /// @return 固定字符串 "TransitionLayer"。
    [[nodiscard]] auto type_name() const -> const char * override { return "TransitionLayer"; }

    /// @brief 禁用 Display List 缓存：按 progress 每帧合成淡入淡出 / 滑动且绘制 Hero 覆盖层，
    ///        内容每帧变化，缓存回放会冻结转场。
    /// @return 恒为 false。
    [[nodiscard]] auto can_cache_display_list() const -> bool override { return false; }

    /// @brief 运行时自描述。
    /// @return 描述符：名称 TransitionLayer、多孩子策略。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override {
        return WidgetDescriptor{.name = "TransitionLayer", .children_policy = "multiple"};
    }

    /// @brief 不自行订阅 progress_：由宿主（NavigatorHost）统一订阅，避免重复绑定同一信号。
    auto collect_signals(StateSink & /*out*/) -> void override {}

    /// @brief 枚举两棵子页：旧页在前、新页在后（与绘制层序一致；空页跳过）。
    /// @param fn 对每个在场子页以 const 引用回调一次。
    auto for_each_child(const std::function<void(const Widget &)> &fn) const -> void override {
        if (old_) {
            fn(old_.widget());
        }
        if (new_) {
            fn(new_.widget());
        }
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext &ctx) -> Size override {
        // 两页均按本层满尺寸布局。
        if (old_) {
            old_.widget().layout(c, ctx);
        }
        if (new_) {
            new_.widget().layout(c, ctx);
        }
        return c.constrain(c.max);
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        const double t = clamp01(progress_->get());
        p.push_clip(bounds);  // 滑动时限制在新页/旧页可视范围内

        // ---- 两页绘制矩形与压暗量（Cupertino 只偏移 + 压暗，不做缩放）----
        Rect gb_old = bounds;
        Rect gb_new = bounds;
        double dim_old = 0.0;  // 压在旧页上的暗层不透明度（0..1）
        double dim_new = 0.0;  // 压在新页上的暗层不透明度（0..1）
        // 缩放类（Zoom / ContainersTransform）的倍率与竖直偏移：几何矩形保持满幅，缩放交给矩阵。
        float scale_old = 1.0F;
        float scale_new = 1.0F;
        float dy_old = 0.0F;
        float dy_new = 0.0F;
        const auto w = static_cast<float>(bounds.size.width);
        if (kind_ == TransitionKind::Slide) {
            // 正向左出右入，反向右出左入。
            if (old_) {
                const auto ox = static_cast<float>(reverse_ ? bounds.origin.x + (t * w) : bounds.origin.x - (t * w));
                gb_old = Rect{.origin = Point{.x = ox, .y = bounds.origin.y}, .size = bounds.size};
            }
            const auto nx = static_cast<float>(reverse_ ? bounds.origin.x - (old_ ? (1.0 - t) * w : 0.0F)
                                                        : bounds.origin.x + (old_ ? (1.0 - t) * w : 0.0F));
            gb_new = Rect{.origin = Point{.x = nx, .y = bounds.origin.y}, .size = bounds.size};
        } else if (kind_ == TransitionKind::Cupertino) {
            // 视差推入：新页整幅平移入/出，旧页只走一个比例并逐帧压暗（iOS 导航栈手感）。
            const float parallax = w * AURORA_CUPERTINO_PARALLAX;
            if (!reverse_) {
                if (old_) {
                    gb_old = Rect{.origin = Point{.x = bounds.origin.x - (static_cast<float>(t) * parallax),
                                                  .y = bounds.origin.y},
                                  .size = bounds.size};
                    dim_old = AURORA_CUPERTINO_DIM * t;
                }
                gb_new = Rect{.origin = Point{.x = bounds.origin.x + (old_ ? static_cast<float>(1.0 - t) * w : 0.0F),
                                              .y = bounds.origin.y},
                              .size = bounds.size};
            } else {
                if (old_) {
                    gb_old =
                        Rect{.origin = Point{.x = bounds.origin.x + (static_cast<float>(t) * w), .y = bounds.origin.y},
                             .size = bounds.size};
                }
                gb_new =
                    Rect{.origin = Point{.x = bounds.origin.x - (old_ ? static_cast<float>(1.0 - t) * parallax : 0.0F),
                                         .y = bounds.origin.y},
                         .size = bounds.size};
                if (old_) {
                    dim_new = AURORA_CUPERTINO_DIM * (1.0 - t);  // 露出过程中下层页由暗转亮
                }
            }
        } else if (kind_ == TransitionKind::Zoom || kind_ == TransitionKind::ContainersTransform) {
            // 缩放类不走「矩形对开」，两页都留在原位、按绕中心的缩放 + 淡变合成（见下方绘制分支）。
            // 这里只算两页的缩放倍率与竖直偏移，几何矩形保持满幅。
            const bool containers = kind_ == TransitionKind::ContainersTransform;
            scale_old = containers ? static_cast<float>(1.0 - (AURORA_CONTAINERS_SHRINK * t))
                                   : static_cast<float>(1.0 + (AURORA_ZOOM_GROW * t));
            scale_new = containers ? static_cast<float>(1.0 - (AURORA_CONTAINERS_SHRINK * (1.0 - t)))
                                   : static_cast<float>(AURORA_ZOOM_SHRINK + ((1.0 - AURORA_ZOOM_SHRINK) * t));
            if (containers) {
                // 容器变换的「抬升」：新页自下方 2% 高度处升到位，旧页同时略微下沉，制造前后景分离。
                dy_new = static_cast<float>(bounds.size.height * AURORA_CONTAINERS_LIFT * (1.0 - t));
            }
        }

        // ---- Hero 共享元素：绘制前重置捕获态 ----
        if (hero_reg_) {
            hero_reg_->source.clear();
            hero_reg_->target.clear();
            hero_reg_->capture_mode = HeroRegistry::CaptureMode::Source;
            if (morphing_ != nullptr) {
                morphing_->clear();
            }
        }

        // 单页绘制：切捕获态 → 按形态透明度画 → 叠压暗层。捕获态由本函数置位，故两页绘制次序
        // 与 Hero 采集来源无关（Cupertino 返回时须先画下层页，见下）。
        const auto paint_page = [&](Node &page, const Rect &rect, double alpha, double dim, bool is_target) {
            if (!page) {
                return;
            }
            if (hero_reg_) {
                hero_reg_->capture_mode =
                    is_target ? HeroRegistry::CaptureMode::Target : HeroRegistry::CaptureMode::Source;
            }
            p.set_alpha(alpha);
            page.widget().paint(p, rect, ctx);
            p.set_alpha(1.0);
            if (dim > 0.0) {
                p.fill_rect(rect, Color{0, 0, 0, static_cast<std::uint8_t>(std::lround(dim * 255.0))});
            }
        };

        const double alpha_old = (old_ && (kind_ == TransitionKind::Fade || kind_ == TransitionKind::Zoom ||
                                           kind_ == TransitionKind::ContainersTransform))
                                     ? (1.0 - t)
                                     : 1.0;
        const double alpha_new = (old_ && (kind_ == TransitionKind::Fade || kind_ == TransitionKind::Zoom ||
                                           kind_ == TransitionKind::ContainersTransform))
                                     ? t
                                     : 1.0;
        // 层序：Fade / Slide / Cupertino / 缩放类压入都是新页在上；Cupertino 返回时离场页在上，下层页先画。
        const bool new_on_top = kind_ != TransitionKind::Cupertino || !reverse_;
        // 缩放类走离屏合成（子树先渲一帧到单独缓冲，再按绕中心的缩放矩阵贴回）：两页都留在原位，
        // 只有倍率与透明度在变。其余类型维持直接绘制，路径与引入缩放前逐位一致。
        const bool scaled = kind_ == TransitionKind::Zoom || kind_ == TransitionKind::ContainersTransform;
        if (scaled) {
            paint_page_scaled(p, old_, bounds, scale_old, dy_old, alpha_old, /*is_target=*/false, ctx);
            paint_page_scaled(p, new_, bounds, scale_new, dy_new, alpha_new, /*is_target=*/true, ctx);
        } else if (new_on_top) {
            paint_page(old_, gb_old, alpha_old, dim_old, /*is_target=*/false);
            paint_page(new_, gb_new, alpha_new, dim_new, /*is_target=*/true);
        } else {
            paint_page(new_, gb_new, alpha_new, dim_new, /*is_target=*/true);
            paint_page(old_, gb_old, alpha_old, dim_old, /*is_target=*/false);
        }
        p.set_alpha(1.0);

        // ---- Hero 共享元素：覆盖层做矩形 lerp + 交叉淡变 ----
        if (hero_reg_) {
            hero_reg_->capture_mode = HeroRegistry::CaptureMode::None;
            draw_hero_morph(p, ctx, t);
        }

        p.pop_clip();
        p.set_alpha(1.0);  // 复位全局透明度，避免污染后续绘制
    }

    auto on_hit_test(const Point &local, const Rect &bounds, const BuildContext &ctx) -> Widget * override {
        // 新页在最上层，优先命中；未命中再回退旧页（转场中旧页仍可见）。
        if (new_) {
            Widget *hit = new_.widget().hit_test(local, bounds, ctx);
            if (hit != nullptr) {
                return hit;
            }
        }
        if (old_) {
            return old_.widget().hit_test(local, bounds, ctx);
        }
        return nullptr;
    }

    auto on_mount(const BuildContext &ctx) -> void override {
        if (old_) {
            old_.widget().mount(ctx);
        }
        if (new_) {
            new_.widget().mount(ctx);
        }
    }

    /// @brief 递归卸载旧页与新页（与 `on_mount` 逐字对称）。
    ///
    /// 转场中两页同处一棵树、分别挂载，故任一页被换宿主重挂时另一页不受影响。
    /// @param ctx 本控件挂载时记录的那份上下文。
    auto on_unmount(const BuildContext &ctx) -> void override {
        (void)ctx;
        if (old_) {
            old_.widget().unmount();
        }
        if (new_) {
            new_.widget().unmount();
        }
    }

    auto tick_gestures(std::chrono::steady_clock::time_point now) -> void override {
        Widget::tick_gestures(now);  // 本节点修饰链（LongPress 等）
        if (old_) {
            old_.widget().tick(now);
        }
        if (new_) {
            new_.widget().tick(now);
        }
    }

  private:
    /// @brief 按「绕中心缩放 + 竖直偏移」把一页合成到本层。
    ///
    /// 子树先渲进一张离屏缓冲（与层同尺寸），再经仿射矩阵贴回——`Painter` 没有「按矩形缩放绘制
    /// 子树」的原语，缩放只能走离屏合成（与 `Modifier` 的 Transform 同一手法）。开销是每帧两张
    /// 全幅缓冲，只发生在缩放类转场期间（短时、两种类型），其余转场仍走直接绘制。
    /// @param p 目标画布。
    /// @param page 页节点（空则跳过）。
    /// @param bounds 本层矩形（离屏尺寸与合成基准都取它）。
    /// @param scale 绕几何中心的缩放倍率（1 = 恒等）。
    /// @param dy 额外竖直偏移（dp，正值向下）。
    /// @param alpha 合成透明度。
    /// @param is_target true = 新页（决定 Hero 采集来源）。
    /// @param ctx 构建上下文。
    auto paint_page_scaled(Painter &p, Node &page, const Rect &bounds, float scale, float dy, double alpha,
                           bool is_target, const BuildContext &ctx) -> void {
        if (!page) {
            return;
        }
        if (hero_reg_) {
            hero_reg_->capture_mode = is_target ? HeroRegistry::CaptureMode::Target : HeroRegistry::CaptureMode::Source;
        }
        const int w = std::max(1, static_cast<int>(bounds.size.width));
        const int h = std::max(1, static_cast<int>(bounds.size.height));
        Painter sub;
        sub.set_scale(p.scale());
        sub.begin(w, h);
        page.widget().paint(sub,
                            Rect{.origin = Point{.x = 0.0F, .y = 0.0F},
                                 .size = Size{.width = static_cast<float>(w), .height = static_cast<float>(h)}},
                            ctx);
        const float lcx = static_cast<float>(w) * 0.5F;
        const float lcy = static_cast<float>(h) * 0.5F;
        // 矩阵：先绕离屏中心缩放，再移到本层的绝对位置（并加竖直偏移）。
        const Matrix2D m = Matrix2D::from_translate(bounds.origin.x, bounds.origin.y + dy)
                               .compose(Matrix2D::from_translate(lcx, lcy))
                               .compose(Matrix2D::from_scale(scale, scale))
                               .compose(Matrix2D::from_translate(-lcx, -lcy));
        p.set_alpha(alpha);
        p.composite(std::move(sub), m);
        p.set_alpha(1.0);
    }

    /// @brief 把新旧页中同 tag 的 Hero 配对，在插值矩形与插值圆角上交叉淡变绘制。
    auto draw_hero_morph(Painter &p, const BuildContext &ctx, double t) const -> void {
        for (auto &[tag, src] : hero_reg_->source) {
            auto it = hero_reg_->target.find(tag);
            if (it == hero_reg_->target.end()) {
                continue;  // 仅旧页有该 tag：退化为普通淡出，不崩溃。
            }
            HeroEntry &dst = it->second;
            const Rect r = lerp(src.bounds, dst.bounds, t);
            // 形状插值：两端的圆角半径随进度线性过渡，覆盖层按插值半径裁剪——这是「矩形 lerp +
            // 交叉淡变」之外新增的那一半：卡片从直角方框变成胶囊、或从胶囊变回方框时，中间帧的
            // 形状是连续的，不再是一路方角突然换形。
            const float radius = src.radius + ((dst.radius - src.radius) * static_cast<float>(t));
            const bool clip = radius > 0.0F;
            if (clip) {
                p.push_clip_rounded(r, radius);
            }
            if (t < 1.0) {
                p.set_alpha(1.0 - t);
                src.child.widget().paint(p, r, ctx);
                p.set_alpha(1.0);
            }
            if (t > 0.0) {
                p.set_alpha(t);
                dst.child.widget().paint(p, r, ctx);
                p.set_alpha(1.0);
            }
            if (clip) {
                p.pop_clip();
            }
            if (morphing_ != nullptr) {
                morphing_->insert(tag);
            }
        }
    }

    static auto clamp01(double v) -> double {
        if (v < 0.0) {
            return 0.0;
        }
        if (v > 1.0) {
            return 1.0;
        }
        return v;
    }

    static constexpr float AURORA_CUPERTINO_PARALLAX = 0.3F;  ///< 视差推入时下层页位移比例（× 层宽）
    static constexpr double AURORA_CUPERTINO_DIM = 0.12;  ///< 下层页最大压暗不透明度（0..1）
    static constexpr float AURORA_ZOOM_SHRINK = 0.88F;  ///< 缩放穿越：新页起始倍率（1 → 由它升到 1）
    static constexpr float AURORA_ZOOM_GROW = 0.12F;  ///< 缩放穿越：旧页最大放大增量（1 → 1.12）
    static constexpr float AURORA_CONTAINERS_SHRINK = 0.08F;  ///< 容器变换：旧页缩小量 / 新页起始差（1 ∓ 0.08）
    static constexpr float AURORA_CONTAINERS_LIFT = 0.02F;  ///< 容器变换：新页起始下移量（× 层高）

    Node old_;  ///< 旧页子树（转场结束由 NavigatorHost 丢弃）
    Node new_;  ///< 新页子树
    State<double> *progress_;  ///< 转场进度（外部 Animator 绑定驱动，非空）
    TransitionKind kind_;
    bool reverse_ = false;  ///< 滑动方向（false = 正向左出右入，true = 反向右出左入；Fade 下忽略）。
    std::shared_ptr<HeroRegistry> hero_reg_;  ///< Hero 注册表（由 NavigatorHost 注入）。
    std::unordered_set<std::string> *morphing_ = nullptr;  ///< 本帧 morphing 的 tag 集合（宿主持有，覆盖层填充）。
};

}  // namespace aurora
