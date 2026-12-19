#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

    /// @brief 解析语言标签为规范化区域设置（BCP-47 与常见 POSIX 形态）。
    ///
    /// 分隔符 `-` 与 `_` 同义，`.` 之后的编码后缀与 `@` 之后的修饰符直接截断，故
    /// `zh_CN.UTF-8` 与 `sr_RS@latin` 都能直接喂入。子标签做大小写归一（language 小写、
    /// script 首字母大写、region 大写），变体、单字符私有段（`x-…`）与 `-u-` 扩展段忽略。
    ///
    /// @param tag 语言标签（如 `zh-Hans-CN` / `en-US` / `zh_CN.UTF-8`）。
    /// @return 规范化区域设置；空串、`und`、语言子标签非字母或长度越界时回落 `Locale{}`（`en`）。
    /// @note 不做「最佳匹配打分」，匹配见 `match_locale`。
    /// @note Thread: thread-safe (pure function)
    /// @note Side-effects: none
    /// @note Rebuildable: no
    [[nodiscard]] static auto from_tag(std::string_view tag) -> Locale;
};

/// @brief 解析偏好语言列表（`Accept-Language` 形态）为按权重降序的区域设置序列。
///
/// 每项形如 `zh-CN;q=0.9`：`q` 缺省为 1.0，`q=0` 视为不可接受而剔除，`*` 通配与空项跳过；
/// 权重相同时保持出现顺序（稳定排序）。每项标签经 `Locale::from_tag` 规范化。
///
/// @param header 逗号分隔的偏好串（如 `"zh-CN,zh;q=0.9,en;q=0.8"`）。
/// @return 规范化并按权重降序排列的区域设置；全为通配或权重为 0 时为空。
/// @note Thread: thread-safe (pure function)
/// @note Side-effects: none
/// @note Rebuildable: no
[[nodiscard]] auto parse_preferred_locales(std::string_view header) -> std::vector<Locale>;

/// @brief 在可用集合中为一个偏好挑出最佳区域设置（CLDR 右删阶梯 + 语言级兜底）。
///
/// 阶梯依次为「完整 tag → language-script → language-region → language」，逐个在
/// `available` 中找规范化后 tag 相等的候选；阶梯全落空时退到语言级最佳匹配：
/// script 相同优先，其次 region 相同，再次同语言任意变体。
///
/// @param desired 期望区域设置（内部先经 `Locale::from_tag` 规范化）。
/// @param available 宿主实际支持的候选集合（顺序即同语言兜底的优先级）。
/// @return 命中的候选（原样返回 `available` 中的元素）；无任何同语言候选时为空。
/// @note 刻意不回落 `available.front()`：把不认识的偏好错配成列表首项，比明确无匹配更难排查。
/// @note Thread: thread-safe (pure function)
/// @note Side-effects: none
/// @note Rebuildable: no
[[nodiscard]] auto match_locale(const Locale &desired, std::span<const Locale> available) -> std::optional<Locale>;

/// @brief 按偏好顺序逐个匹配，返回首个命中的区域设置。
/// @param preferred 偏好序列（通常来自 `parse_preferred_locales`）。
/// @param available 宿主实际支持的候选集合。
/// @return 首个命中的候选；全部落空时为空。
/// @note Thread: thread-safe (pure function)
/// @note Side-effects: none
/// @note Rebuildable: no
[[nodiscard]] auto match_locales(std::span<const Locale> preferred, std::span<const Locale> available)
    -> std::optional<Locale>;

}  // namespace aurora
