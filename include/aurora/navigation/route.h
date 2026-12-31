#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include "aurora/animation/easing.h"
#include "aurora/core/enum_traits.h"
#include "aurora/widget/widget.h"

namespace aurora {

/// @brief 转场类型（specification/05-event-navigation.md §7.1）：决定新旧页如何合成。
enum class TransitionKind : std::uint8_t {
    Fade,  ///< 淡入淡出：旧页淡出 + 新页淡入
    Slide,  ///< 水平滑动：旧页左出 + 新页右入（整幅对开）
    Cupertino,  ///< 视差推入：新页整幅右入，旧页只左移三成并逐帧压暗（返回时反向）
    Zoom,  ///< 缩放穿越：旧页放大淡出（1 → 1.12），新页自 0.88 放大淡入（对照 Material fade-through）
    ContainersTransform,  ///< 容器变换：旧页缩回并淡出（1 → 0.92），新页自 0.92 放大淡入并轻微上抬
};
AURORA_ENUM_STRINGIFY(TransitionKind, TransitionKind::Fade, TransitionKind::Slide, TransitionKind::Cupertino,
                      TransitionKind::Zoom, TransitionKind::ContainersTransform);

/// @brief 路由转场配置（specification/05-event-navigation.md §7.1）：驱动 NavigatorHost 的视觉合成。
struct RouteTransition {
    bool animated = false;  ///< 是否使用转场动画
    TransitionKind kind = TransitionKind::Fade;  ///< 转场类型
    Curve curve = Curves::linear();  ///< 转场缓动（动画框架，specification/05-event-navigation.md §6.1）
    double duration_seconds = 0.3;  ///< 转场时长（秒）
};

/// @brief 路由：一个页面（子树根）。
///
/// 对应 specification/05-event-navigation.md §7.1 的 `Route`（即一个 Scene 或子树根）。
/// 持有 widget 树根节点、可选名称与转场配置。`Node` 内部为 `shared_ptr`，故 `Route`
/// 可安全拷贝/移动。
class Route {
  public:
    Route() = default;

    /// @brief 构造路由：装载页面子树根与可选名称/转场配置。
    /// @param root 页面子树根节点。
    /// @param name 路由名称（默认空串，仅用于标识/调试）。
    /// @param transition 转场配置（默认构造：不动画、Fade）。
    explicit Route(Node root, std::string name = "", RouteTransition transition = {})
        : root_(std::move(root)), name_(std::move(name)), transition_(std::move(transition)) {}

    /// @brief 页面子树根（可变访问）。
    /// @return root_ 的原样引用（未装载时为空 `Node`）。
    [[nodiscard]] auto root() -> Node & { return root_; }
    /// @brief 页面子树根（只读访问）。
    /// @return root_ 的 const 引用。
    [[nodiscard]] auto root() const -> const Node & { return root_; }
    /// @brief 读取路由名称。
    /// @return 名称引用（未提供时为空串）。
    [[nodiscard]] auto name() const -> const std::string & { return name_; }
    /// @brief 读取转场配置。
    /// @return 转场配置引用。
    [[nodiscard]] auto transition() const -> const RouteTransition & { return transition_; }
    /// @brief 是否空路由（无根节点）。
    /// @return root_ 为空时 true（默认构造即空路由）。
    [[nodiscard]] auto empty() const -> bool { return !static_cast<bool>(root_); }

  private:
    Node root_;
    std::string name_;
    RouteTransition transition_;
};

/// @brief 声明式页面路由构造器（specification/05-event-navigation.md §7.1）：
/// 把「页面子树 + 名称 + 转场」一次写成，产物仍是 `Route`，不引入第二套栈语义。
///
/// 用法：`PageRouteBuilder{detail_page, "detail"}.set_animated().set_kind(TransitionKind::Slide).build()`。
/// 未调用 `set_animated` 时与 `RouteTransition{}` 的缺省一致（不动画、Fade、线性、0.3 秒）。
class PageRouteBuilder {
  public:
    /// @brief 构造构造器：装载页面子树根与可选名称。
    /// @param root 页面子树根节点。
    /// @param name 路由名称（默认空串，仅用于标识/调试）。
    explicit PageRouteBuilder(Node root, std::string name = "") : root_(std::move(root)), name_(std::move(name)) {}

    /// @brief 设置是否使用转场动画。
    /// @param animated true = 入栈/出栈时合成转场；默认参数即 true。
    /// @return 自身引用（链式调用）。
    auto set_animated(bool animated = true) -> PageRouteBuilder & {
        transition_.animated = animated;
        return *this;
    }

    /// @brief 设置转场形态。
    /// @param kind 转场类型（Fade / Slide）。
    /// @return 自身引用（链式调用）。
    auto set_kind(TransitionKind kind) -> PageRouteBuilder & {
        transition_.kind = kind;
        return *this;
    }

    /// @brief 设置转场缓动曲线。
    /// @param curve 缓动曲线（按值持有）。
    /// @return 自身引用（链式调用）。
    auto set_curve(Curve curve) -> PageRouteBuilder & {
        transition_.curve = std::move(curve);
        return *this;
    }

    /// @brief 设置转场时长。
    /// @param seconds 时长（秒；非正值由 `AnimationController` 夹取为 1e-6）。
    /// @return 自身引用（链式调用）。
    auto set_duration(double seconds) -> PageRouteBuilder & {
        transition_.duration_seconds = seconds;
        return *this;
    }

    /// @brief 读回当前转场配置。
    /// @return 转场配置的常量引用（生命周期随本构造器）。
    [[nodiscard]] auto transition() const -> const RouteTransition & { return transition_; }

    /// @brief 交出成品路由（页面、名称与转场配置一并移交）。
    /// @return 新建的 `Route`（`Node` 内部为 `shared_ptr`，故与本构造器共享同一页面子树）。
    [[nodiscard]] auto build() const -> Route { return Route{root_, name_, transition_}; }

  private:
    Node root_;
    std::string name_;
    RouteTransition transition_;
};

}  // namespace aurora
