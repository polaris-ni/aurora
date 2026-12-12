#pragma once

#include "aurora/widget/list_tile.h"

namespace aurora {

/// @brief 导航项：与 ListTile 同构的选中行，用于侧栏 / 底部导航场景。
///
/// 复用列表行的布局、绘制与无障碍动作/状态，仅类型名与描述符不同。
/// @note Thread: main-thread only
/// @note Rebuildable: yes, via from_json
class NavItem : public ListTile {
  public:
    /// @brief 继承列表行的全部构造函数。
    using ListTile::ListTile;

    /// @brief 类型名。
    /// @return 静态字符串 "NavItem"。
    [[nodiscard]] auto type_name() const -> const char * override { return "NavItem"; }

    /// @brief 静态描述符：在列表行描述符基础上换名。
    /// @return `NavItem` 的组件描述符。
    [[nodiscard]] static auto describe_static() -> WidgetDescriptor {
        auto d = ListTile::describe_static();
        d.name = "NavItem";
        return d;
    }

    /// @brief 实例侧描述入口。
    /// @return 与 `describe_static()` 相同的描述符。
    [[nodiscard]] auto describe() const -> WidgetDescriptor override { return describe_static(); }
};

}  // namespace aurora
