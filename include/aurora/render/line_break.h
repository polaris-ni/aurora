// Aurora — 内部断行（UAX #14 务实子集）：断点判定与按行切分。
//
// 定位与 `render/bidi.h` 同构：纯函数、不依赖 FreeType/HarfBuzz，可独立单测；
// `widget/text.cpp` 只负责把切出的字节区间还原成子串并记录行首码点下标。
//
// 覆盖范围与已知边界：
// - 断行类只覆盖本库文本流实际会遇到的字符：ASCII 空白与全角空格、CJK 表意文字与标点、
//   连字符、不换行空格与组合符/变体选择符。**不实现完整 pair table**（那需要全量
//   LineBreak.txt 分类表）；未列出的码点归字母类，内部不可断。
// - 禁则按两类判：行首禁则（句读 / 闭括号）与行尾禁则（开括号）。判定在**裁掉断点处空白
//   之后**的行末上做——否则「开括号 + 空格 + 断点」会留下以开括号结尾的行。
// - NBSP / ZWJ / 词连接符前后都不可断（UAX #14 LB12 `GL ×`）；组合符与变体选择符只保证
//   「其前不可断」（它们向后黏附到基字，断在其后是合法的）。
// - 应急断行（没有任何合法断点放得下）受 UAX #14 语义支配：允许违反禁则，但必须在黏附类
//   之前停下，且每次至少前进一个码点。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace aurora::render::detail {

/// @brief 断行类（UAX #14 分类的务实归并）。
enum class LineBreakClass : std::uint8_t {
    SP,  ///< 可断空白（空格 / Tab / 全角空格 / 各类排版空格）：断点在其后，其前不可断。
    GL,  ///< 向后黏附（组合符 / 变体选择符 / 肤色修饰符）：其前不可断，其后可断。
    NB,  ///< 双向黏附（NBSP / 词连接符 / ZWJ / BOM）：**前后都不可断**（UAX #14 LB12 `GL ×`）。
    OP,  ///< 行尾禁则：开括号类，断点不得落在其后。
    CL,  ///< 行首禁则：闭括号 / 句读 / 长音符 / 省略号，断点不得落在其前。
    HY,  ///< 连字符与破折号：其后可断，其前不可断。
    ID,  ///< CJK 表意文字 / 假名 / 谚文 / emoji：边界可断（受禁则约束）。
    AL,  ///< 字母数字与其余字符：内部不可断。
};

/// @brief 码点 → 断行类。
/// @param cp 待分类的码点。
/// @return 该码点的断行类；未列出的码点归 `AL`（内部不可断）。
/// @note 判定次序有语义：全角标点（U+FF00–U+FF60）必须先被 `OP`/`CL` 摘走，否则会被 `ID` 区间吞掉。
[[nodiscard]] auto line_break_class(char32_t cp) -> LineBreakClass;

/// @brief 相邻两码点之间是否允许断行（只看两侧类别）。
/// @param prev 前一码点的断行类。
/// @param next 后一码点的断行类。
/// @return 该处可作为断点时为 true。
/// @note 这是**必要不充分**条件：行尾禁则还要看裁掉空白之后的末字符，见 `can_break_at`。
[[nodiscard]] auto can_break_between(LineBreakClass prev, LineBreakClass next) -> bool;

/// @brief 码点序列在 `b` 处（`b` 之前）是否可作为断点。
/// @param cps 码点序列。
/// @param b 候选断点的码点下标（含义为「在此码点之前断行」）。
/// @return 可断时为 true；`b == 0` 或越界恒 false。
[[nodiscard]] auto can_break_at(std::span<const char32_t> cps, std::size_t b) -> bool;

/// @brief 一条可视行在原文本中的位置。
struct WrappedLine {
    std::size_t byte_begin;  ///< 行首字节偏移（已跳过行首空白）。
    std::size_t byte_end;  ///< 行尾字节偏移（不含；已裁掉断点处空白）。
    std::size_t first_cp;  ///< 行首字符在整段文本中的码点下标（供 caret / 命中测试换算）。
};

/// @brief 按断行机会把 UTF-8 文本切成可视行（内部完成解码、断点判定与空白裁剪）。
/// @param text UTF-8 字节串（单段；换行符按普通字符处理，由调用方先行分段）。
/// @param max_w 行宽上限（像素）；非正值按单行返回。
/// @param measure 度量回调：给定一段字节视图，返回其排版宽度。
/// @return 每行的字节区间与行首码点下标；纯空白输入返回单条空行（`{0,0,0}`）。
/// @note 行内容为原文字的精确子串——不重排、不折叠空白，故 `first_cp` 与行内偏移之和
///       严格对应原文码点下标（既有按词拼接的实现会折叠连续空格，使该换算失真）。
/// @note 复杂度：断点表 O(n)，每行在候选断点上二分，度量次数 O(行数 · log n)。
[[nodiscard]] auto wrap_utf8(const std::string &text, float max_w,
                             const std::function<float(std::string_view)> &measure) -> std::vector<WrappedLine>;

}  // namespace aurora::render::detail
