#pragma once

#include <algorithm>
#include <chrono>
#include <optional>

#include "aurora/animation/animator.h"
#include "aurora/core/color.h"
#include "aurora/render/painter.h"
#include "aurora/theming/theme.h"
#include "aurora/theming/theme_scope.h"  // inherit_theme：未显式设色时取主题角色
#include "aurora/widget/props_io.h"  // color_to_json / json_to_color
#include "aurora/widget/widget.h"

namespace aurora {

/// @brief 骨架屏占位控件（叶控件）。
///
/// 常见加载占位 UX：以底色矩形 + 横向移动的高亮带模拟「内容正在加载」。
/// - `tick(now)` 推进 shimmer 相位（0..1 循环），变化时请求重绘；
/// - `phase()` 暴露当前相位，便于测试与外部驱动；
/// - `size` 宽度为 0 时占满约束最大宽度（适配列表行占位）。
///
/// headless 渲染：底色 `fill_rect` + 高亮带 `fill_rect`，无 GUI 依赖。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
///
class Skeleton : public LeafWidget {
  public:
    /// @brief 纯展示件默认不是 Tab 停点：只有挂上点击 / 手势 / 菜单 / 滚动 / 键盘认领时
    ///        才可聚焦（覆写基类 public virtual；分级默认见 specification/05 §4.2）。
    /// @return 具备输入语义时为 true，否则 false。
    [[nodiscard]] auto wants_focus() const -> bool override { return has_input_semantics(); }
    /// @brief 默认构造：占位尺寸取 0x16（宽 0 = 占满约束），三色与周期取成员默认。
    Skeleton() = default;
    /// @brief 以占位尺寸构造：开启 gesture-tick 以逐帧推进 shimmer 相位。
    /// @param sz 占位盒尺寸；宽/高为 0 时布局分别占满约束最大宽/取 16。
    explicit Skeleton(Size sz) : size_(sz) {
        // 骨架屏持续动画：每帧需 tick 推进相位，须开启 gesture-tick 驱动
        // （Widget::tick 在 !needs_gesture_tick_ 时直接返回，否则 tick_gestures 永不运行）。
        needs_gesture_tick_ = true;
    }

    /// @brief 当前占位盒尺寸。
    /// @return size_（宽 0 表示布局时占满约束最大宽）。
    [[nodiscard]] auto size_hint() const -> Size { return size_; }
    /// @brief 设置占位尺寸（链式）。
    /// @param s 新占位盒尺寸。
    /// @return 自身引用，便于链式调用。
    auto set_size(Size s) -> Skeleton & {
        size_ = s;
        return *this;
    }
    /// @brief 设置底色（链式）。
    /// @param c 新底色。
    /// @return 自身引用，便于链式调用。
    auto set_color(Color c) -> Skeleton & {
        base_ = c;
        return *this;
    }
    /// @brief 设置高亮带颜色（链式）。
    /// @param c 新高亮带色。
    /// @return 自身引用，便于链式调用。
    auto set_highlight(Color c) -> Skeleton & {
        highlight_ = c;
        return *this;
    }
    /// @brief shimmer 循环周期（秒），<=0 视为默认 1.5s。
    /// @param seconds 新周期秒数；非正值回退 1.5。
    /// @return 自身引用，便于链式调用。
    auto set_duration(double seconds) -> Skeleton & {
        duration_ = seconds > 0.0 ? seconds : 1.5;
        return *this;
    }
    /// @brief 当前 shimmer 相位 [0,1)。
    /// @return 由 tick 推进的归一化相位。
    [[nodiscard]] auto phase() const -> double { return phase_; }

    /// @brief 解析生效底色：未显式设色时经 ctx 取主题 `surface_variant`（ThemeScope 换肤即生效），显式设色优先。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @return 生效底色。
    [[nodiscard]] auto resolve_base(const BuildContext &ctx) const -> Color {
        return base_.value_or(inherit_theme(ctx).roles.surface_variant);
    }

    /// @brief 解析生效高亮带色：未显式设色时经 ctx 取主题 `surface_container_lowest`（ThemeScope 换肤即生效），
    ///        显式设色优先。
    /// @param ctx 构建上下文：供主题取色；无注入时 `inherit_theme` 回落 light。
    /// @return 生效高亮带色。
    [[nodiscard]] auto resolve_highlight(const BuildContext &ctx) const -> Color {
        return highlight_.value_or(inherit_theme(ctx).roles.surface_container_lowest);
    }

    /// @brief 类型名，供序列化与运行时自描述使用。
    /// @return C 字符串 "Skeleton"。
    [[nodiscard]] auto type_name() const -> const char * override { return "Skeleton"; }

    /// @brief 骨架屏是纯装饰占位，不进无障碍树；角色保持通用、语义声明关闭。
    /// @return `AccessibilityRole::Generic`（默认推断值）。
    [[nodiscard]] auto accessibility_role() const -> AccessibilityRole override { return AccessibilityRole::Generic; }

    /// @brief 纯装饰占位不产生可访问语义，避免读屏把加载动画读成图片。
    /// @return 恒为 false。
    [[nodiscard]] auto accessibility_is_semantic() const -> bool override { return false; }

    /// @brief 运行时自描述（规格附录 B）。
    /// @return Skeleton 的控件描述符（宽高/双色/周期属性）。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        return WidgetDescriptor{
            .name = "Skeleton",
            .properties =
                {
                    {.name = "width",
                     .type = "Length",
                     .default_value = "auto",
                     .required = false,
                     .note = "Placeholder width (0 = fill available)"},
                    {.name = "height",
                     .type = "Length",
                     .default_value = "16",
                     .required = false,
                     .note = "Placeholder height"},
                    {.name = "color",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::surface_variant>(),
                     .required = false,
                     .note = "Base color (follows theme surface_variant when unset)"},
                    {.name = "highlight",
                     .type = "Color",
                     .default_value = theme_token_expr<&ColorRoles::surface_container_lowest>(),
                     .required = false,
                     .note = "Highlight band color (follows theme surface_container_lowest when unset)"},
                    {.name = "duration",
                     .type = "double",
                     .default_value = "1.5",
                     .required = false,
                     .note = "Shimmer period (seconds)"},
                },
            .events = {},
            .children_policy = "none",
            .examples = {"au::Skeleton(au::Size{120,16})"},
        };
    }
    /// @brief 运行时自描述：转发静态描述符。
    /// @return Skeleton 的控件描述符。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }

    /// @brief 收集本控件的可订阅信号视图。
    /// @param out 输出参数，收集响应式来源；Skeleton 无信号，恒不写入。
    auto collect_signals([[maybe_unused]] StateSink &out) -> void override {}

    /// @brief 序列化骨架属性：宽高、底色/高亮色与 shimmer 周期。
    /// @param props 目标 JSON 对象。
    auto serialize_props(Json &props) const -> void override {
        Widget::serialize_props(props);
        props.set("width", size_.width);
        props.set("height", size_.height);
        // 底色/高亮带色仅在显式设置时输出：保留「跟随主题角色」语义（迁移批）。
        if (base_.has_value()) {
            props.set("color", color_to_json(*base_));
        }
        if (highlight_.has_value()) {
            props.set("highlight", color_to_json(*highlight_));
        }
        props.set("duration", duration_);
    }

    /// @brief 反序列化骨架属性：按存在的键逐一还原宽高/双色/周期，缺键保持当前值。
    /// @param props 源 JSON 对象。
    auto deserialize_props(const Json &props) -> void override {
        Widget::deserialize_props(props);
        if (props.contains("width")) {
            size_.width = props.at("width")->as_or<float>(0.0F);
        }
        if (props.contains("height")) {
            size_.height = props.at("height")->as_or<float>(0.0F);
        }
        if (props.contains("color")) {
            base_ = json_to_color(*props.at("color"));
        }
        if (props.contains("highlight")) {
            highlight_ = json_to_color(*props.at("highlight"));
        }
        if (props.contains("duration")) {
            duration_ = props.at("duration")->as_or<double>(0.0);
        }
    }

  protected:
    auto on_layout(const Constraints &c, const BuildContext & /*ctx*/) -> Size override {
        const float w = size_.width > 0.0F ? size_.width : c.max.width;
        const float h = size_.height > 0.0F ? size_.height : 16.0F;
        return c.constrain(Size{.width = w, .height = h});
    }

    auto on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void override {
        p.fill_rect(bounds, resolve_base(ctx));
        const float band_w = bounds.size.width * 0.3F;
        const float travel = bounds.size.width + band_w;
        float x = bounds.origin.x + (static_cast<float>(phase_) * travel) - band_w;
        x = std::max(x, bounds.origin.x);
        const Rect band{.origin = Point{.x = x, .y = bounds.origin.y},
                        .size = Size{.width = band_w, .height = bounds.size.height}};
        p.fill_rect(band, resolve_highlight(ctx));
    }

    /// @brief 逐帧推进 shimmer 相位（自驱动 tick，走动画时间轴）。
    ///        相位由**累积的折算步长**得出（不再直接取墙钟差 / 周期），因此应用内全局时间缩放
    ///        与冻结对微光动画生效：冻结帧步长为 0 → 相位不动 → 不标脏、不请求帧。
    /// @param now 本次 tick 的墙钟时刻（与上一时刻求差得裸帧间隔）。
    auto tick_gestures(std::chrono::steady_clock::time_point now) -> void override {
        const double raw = last_tick_.has_value() ? std::chrono::duration<double>(now - *last_tick_).count() : 0.0;
        last_tick_ = now;
        // 单一 dt 漏斗：与 `Scroll` / `Dismissible` 家族同口径（`Animator::current()` 为空时恒等返回）。
        elapsed_ += scaled_frame_dt(raw);
        const double dur = duration_ > 0.0 ? duration_ : 1.5;
        double ph = std::fmod(elapsed_ / dur, 1.0);
        if (ph < 0.0) {
            ph += 1.0;
        }
        if (ph != phase_) {
            phase_ = ph;
            mark_needs_paint();
        }
    }

  private:
    Size size_{.width = 0.0F, .height = 16.0F};
    std::optional<Color> base_ = std::nullopt;  ///< 底色；空 = 跟随主题 surface_variant（ThemeScope 换肤即生效）
    std::optional<Color> highlight_ = std::nullopt;  ///< 高亮带色；空 = 跟随主题 surface_container_lowest
    double duration_ = 1.5;
    double phase_ = 0.0;
    std::optional<std::chrono::steady_clock::time_point> last_tick_;  ///< 上一帧时刻（求裸帧间隔；首帧为 0 步长）
    double elapsed_ = 0.0;  ///< 已累积的动画时间轴时长（秒，经缩放折算；冻结时不增长）
};

}  // namespace aurora
