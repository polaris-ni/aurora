#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "aurora/core/enums.h"

namespace aurora {

/// @brief 可变字体的一根设计轴取值（OpenType `fvar` 轴 + 选择的设计坐标）。
///
/// 轴标签是四个 ASCII 字符（`wght` 字重、`wdth` 宽度、`opsz` 光学尺寸、`slnt` 倾斜……）。
/// 取值单位随轴而定，与 CSS `font-variation-settings` 同口径：`wght` 为 100..900 这类
/// 无单位数值。本结构只表达「要什么」，能否生效取决于字体是否真有这根轴——非可变字体
/// 上请求变轴是**静默无效果**而非错误（同一份 UI 代码要能同时跑在可变与静态字体上）。
struct FontVariation {
    std::string tag;  ///< 四字符轴标签（如 "wght"）；不足四字符或未知标签的请求不生效。
    float value = 0.0F;  ///< 设计坐标取值；越界时由后端夹到该轴声明的最小 / 最大值。

    /// @brief 相等比较：标签与取值全等。
    /// @param o 右操作数。
    /// @return 两者均相等时为 true。
    [[nodiscard]] auto operator==(const FontVariation &o) const noexcept -> bool {
        return tag == o.tag && value == o.value;
    }
};

/// @brief 可变字体某一根设计轴的静态信息（供「轴滑杆」这类 UI 直接消费）。
///
/// 数值全部取自字体自身的 `fvar` 表，后端不做任何推断：轴名是字体作者写的本地化名，
/// 范围为设计坐标（不是归一化坐标）。
struct FontAxisInfo {
    std::string tag;  ///< 四字符轴标签（如 "wght"）。
    std::string name;  ///< 轴的人类可读名（字体内记录，可能为空）。
    float min_value = 0.0F;  ///< 该轴最小设计坐标。
    float default_value = 0.0F;  ///< 该轴默认设计坐标（不给 `FontVariation` 时生效的值）。
    float max_value = 0.0F;  ///< 该轴最大设计坐标。
};

/// @brief 字体描述（资源类型；实际字形解码在 render 后端完成）。
struct Font {
    std::string family = "sans-serif";  ///< 字体族名；后端找不到时回退平台默认族。
    float size_pt = 14.0F;  ///< 字号（单位：磅 pt）。
    FontWeight weight = FontWeight::Normal;  ///< 九档枚举字重（默认 Normal=400）；连续可变字重经 variations 的 wght 轴

    /// @brief 显式设计轴取值（空 = 不干预）。仅对真正带对应轴的可变字体生效；同一族在多处用不同
    ///        取值时，后端为每组取值各持一个独立字面，故「一份文档里两种字重」不会互相串扰。
    std::vector<FontVariation> variations;

    /// @brief 相等比较：族名、字号、字重、设计轴取值四者全等。
    /// @param o 右操作数。
    /// @return 四者均相等时为 true；字重按 `FontWeight` 枚举直接比较。
    [[nodiscard]] auto operator==(const Font &o) const noexcept -> bool {
        if (family != o.family || size_pt != o.size_pt || weight != o.weight) {
            return false;
        }
        // 手写逐项比较而不是 vector::operator==：后者不是 noexcept，会让本函数丢掉 noexcept。
        if (variations.size() != o.variations.size()) {
            return false;
        }
        for (std::size_t i = 0; i < variations.size(); ++i) {
            if (!(variations[i] == o.variations[i])) {
                return false;
            }
        }
        return true;
    }

    /// @brief 不等比较：对 `operator==` 取反。
    /// @param o 右操作数。
    /// @return 任一字段不相等时为 true。
    [[nodiscard]] auto operator!=(const Font &o) const noexcept -> bool {
        return !(*this == o);
    }  // NOLINT(*-redundant-parentheses)
};

}  // namespace aurora
