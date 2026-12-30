#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "aurora/core/color.h"
#include "aurora/core/enums.h"
#include "aurora/core/json.h"
#include "aurora/core/types.h"
#include "aurora/widget/scroll_viewport.h"

/// @brief Aurora 命名空间：本头承载属性值 <-> JSON 的双向序列化自由函数。
namespace aurora {

/// @brief 序列化所用的 JSON 值类型别名（aurora 自研 core/json::Value）。
using Json = json::Value;

/// @brief 强类型尺寸意图 → JSON：["px",v] / ["percent",v] / "fill" / "auto"。
/// @param len 尺寸意图；WrapContent/Expand 编为字符串，Fixed/Fraction 编为二元数组（kind + 数值）。
/// @return 编码后的 JSON 值；kind 越界等异常状态回退 "auto"。
[[nodiscard]] inline auto length_to_json(const Length &len) -> Json {
    switch (len.kind) {
        case LengthKind::WrapContent:
            return "auto";
        case LengthKind::Expand:
            return "fill";
        case LengthKind::Fixed: {
            Json a = Json::array();
            a.push_back("px");
            a.push_back(len.value);
            return a;
        }
        case LengthKind::Fraction: {
            Json a = Json::array();
            a.push_back("percent");
            a.push_back(len.value);
            return a;
        }
    }
    return "auto";
}

/// @brief JSON → 强类型尺寸意图（解析 lengthToJson 的输出）。
/// @param j 序列化产物："auto"/"fill" 或 ["px"|"percent", 数值] 二元数组。
/// @return 对应 Length；无法识别的字符串、数组形态一律回退 wrap（按内容自适应）。
[[nodiscard]] inline auto json_to_length(const Json &j) -> Length {
    if (j.is_string()) {
        const auto s = j.as_or<std::string>("");
        if (s == "auto") {
            return Length::wrap();
        }
        if (s == "fill") {
            return Length::expand();
        }
        return Length::wrap();
    }
    if (j.is_array() && j.size() == 2) {
        const auto kind = j.as_or_at<std::string>(0, "");
        const auto v = j.as_or_at<float>(1, 0.0F);
        if (kind == "px") {
            return Length::fixed(v);
        }
        if (kind == "percent") {
            return Length::ratio(v);
        }
    }
    return Length::wrap();
}

/// @brief 颜色 → JSON：[r,g,b,a]（0-255）。
/// @param c 颜色分量。
/// @return 四元素整数数组。
[[nodiscard]] inline auto color_to_json(const Color &c) -> Json {
    Json a = Json::array();
    a.push_back(c.r);
    a.push_back(c.g);
    a.push_back(c.b);
    a.push_back(c.a);
    return a;
}

/// @brief JSON → 颜色（解析 colorToJson 的输出；格式不符回退黑色）。
/// @param j 四元（及以上）整数数组 [r,g,b,a]，各分量 0-255。
/// @return 解码颜色；非数组或元素不足 4 个时返回黑色。
[[nodiscard]] inline auto json_to_color(const Json &j) -> Color {
    if (j.is_array() && j.size() >= 4) {
        return Color{static_cast<std::uint8_t>(j.as_or_at<std::int32_t>(0, 0)),
                     static_cast<std::uint8_t>(j.as_or_at<std::int32_t>(1, 0)),
                     static_cast<std::uint8_t>(j.as_or_at<std::int32_t>(2, 0)),
                     static_cast<std::uint8_t>(j.as_or_at<std::int32_t>(3, 0))};
    }
    return Color::black();
}

/// @brief EdgeInsets -> JSON 对象 {left,top,right,bottom}。
/// @param e 四边内边距。
/// @return 含 left/top/right/bottom 四键的 JSON 对象。
[[nodiscard]] inline auto edge_insets_to_json(const EdgeInsets &e) -> Json {
    Json o = Json::object();
    o.set("left", e.left);
    o.set("top", e.top);
    o.set("right", e.right);
    o.set("bottom", e.bottom);
    return o;
}

/// @brief JSON -> EdgeInsets（解析 edge_insets_to_json 输出；缺字段回退 0）。
/// @param j {left,top,right,bottom} 对象；非对象输入整体视为缺省。
/// @return 各边内边距；缺失的键取 0。
[[nodiscard]] inline auto json_to_edge_insets(const Json &j) -> EdgeInsets {
    EdgeInsets e{};
    if (j.is_object()) {
        e.left = j.as_or<float>("left", 0.0F);
        e.top = j.as_or<float>("top", 0.0F);
        e.right = j.as_or<float>("right", 0.0F);
        e.bottom = j.as_or<float>("bottom", 0.0F);
    }
    return e;
}

// ---------- 共享容器 <-> JSON ----------
//
// 本对函数原居 `widget/chart_common.h`：它只认「数值数组 ⇔ `std::vector<double>`」，不含任何图表
// 语义，而属性单一声明面要求裸值类型的编解码登记（`PropCodec<std::vector<double>>`）与转换器同层可见
// —— 机制层头（`widget/props.h`）不该反向包含某控件域的头，故转换器随键名一起落到本头。
// 图表侧（`ChartSeries::values`、`Sparkline::values`）仍经同一对函数读写，实现只有一份。

/// @brief `vector<double>` → JSON 数组（非数值元素跳过）。
/// @param v 数值序列。
/// @return JSON 数组；非有限值按 0.0 写出（保证 JSON 可序列化）。
[[nodiscard]] inline auto double_vector_to_json(const std::vector<double> &v) -> Json {
    Json a = Json::array();
    for (const double x : v) {
        a.push_back(std::isfinite(x) ? x : 0.0);
    }
    return a;
}

/// @brief JSON 数组 → `vector<double>`（非数组 / 非数值元素跳过，绝不抛异常）。
/// @param j 待解析的 JSON 值。
/// @return 数值序列（非数组时为空）；非有限数值按 0.0 收。
[[nodiscard]] inline auto json_to_double_vector(const Json &j) -> std::vector<double> {
    std::vector<double> out;
    if (!j.is_array()) {
        return out;
    }
    out.reserve(j.size());
    for (const auto &item : j) {
        if (item.is_number()) {
            const auto v = item.as_or<double>(0.0);
            out.push_back(std::isfinite(v) ? v : 0.0);
        }
    }
    return out;
}

}  // namespace aurora

// ---- validate_prop<T>：属性值约束验证（specification/04-widget.md §2.2） ----
// validate_prop 模板特化定义在 descriptor.h（需要 PropDescriptor 完整定义，
// 而 descriptor.h 已 include 本头文件，避免循环依赖）。
