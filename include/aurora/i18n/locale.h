#pragma once

#include <string>

#include "aurora/core/enums.h"

namespace aurora {

/// @brief 区域设置：语言 / 文字 / 地区代码，用于 i18n 字符串解析。
///
/// 子标签按 BCP-47 语义命名：`language`（必填）、`script`（文字，如 "Hans"/"Hant"）、
/// `region`（地区，如 "CN"/"US"）。回退阶梯（载入期物化，见 `MessageCatalog`）按
/// 「先丢 region 后丢 script」的 CLDR 右删次序展开。
///
/// @note Thread: thread-safe (pure value type)
/// @note Side-effects: none
/// @note Rebuildable: no
struct Locale {
    std::string language = "en";  ///< 语言子标签（如 "en"），默认英文
    std::string script;  ///< 文字子标签（如 "Hans"/"Hant"），空串表示不区分文字
    std::string region;  ///< 地区子标签（如 "CN"），空串表示不限地区

    /// @brief 拼装完整语言标签。
    /// @return 按 `language[-script][-region]` 拼接，空子标签跳过。
    [[nodiscard]] auto tag() const -> std::string {
        std::string out = language;
        if (!script.empty()) {
            out += "-" + script;
        }
        if (!region.empty()) {
            out += "-" + region;
        }
        return out;
    }

    /// @brief 由本 locale 推导书写方向（RTL 语言/文字 → `RTL`，其余 → `LTR`）。
    /// @return 推导出的书写方向；`script` 非空时以文字为准，否则按语言子标签判定。
    /// @note 用途是「换语言 ⇒ 换默认书写方向」：`Window::set_locale` 据此注入根级
    ///       `Directionality`，使阿拉伯/希伯来等 RTL 语言开箱即为 RTL，不必宿主再手工接线。
    /// @note 判据集合刻意取保守子集：只收「该语言没有 LTR 书写传统」的语种，混用双语种
    ///       （如 az / ku / sd 的拉丁变体）按 `script` 显式表态为准，不在此处猜测。
    [[nodiscard]] auto text_direction() const -> TextDirection {
        // 文字子标签优先：调用方显式写了 Arab/Hebr 等就该听它的（如 az-Arab 是 RTL）。
        if (!script.empty()) {
            if (script == "Arab" || script == "Hebr" || script == "Thaa" || script == "Nkoo" || script == "Adlm" ||
                script == "Syrc" || script == "Mand" || script == "Samr" || script == "Rohg" || script == "Yezi") {
                return TextDirection::RTL;
            }
            // 认得的 LTR 文字直接定档（Hans/Hant/Cyrl/Latn 等），不再看语言。
            return TextDirection::LTR;
        }
        // 语言级判定：下列语言的标准书写文字为 RTL（含历史子标签 `iw`）。
        if (language == "ar" || language == "he" || language == "iw" || language == "fa" || language == "ur" ||
            language == "ps" || language == "sd" || language == "ug" || language == "yi" || language == "dv" ||
            language == "ckb" || language == "syr" || language == "nqo" || language == "arc" || language == "sam" ||
            language == "mand" || language == "mzn" || language == "prs" || language == "lrc" || language == "glk" ||
            language == "bal" || language == "bqi") {
            return TextDirection::RTL;
        }
        return TextDirection::LTR;
    }
};

}  // namespace aurora
