#pragma once

// ============================================================
// 测试框架（tests/framework/）—— 确定性测试字体
// ------------------------------------------------------------
// 库本体不再内置任何字体（默认字体来自系统字体发现或应用注册）。golden 与
// 度量类用例要求「同一份字形字节跨机逐位一致」，故框架在仓库
// tests/fixtures/fonts/ 下随仓分发两份 OFL 字体（Noto Sans / Cascadia Code），
// 由 runner 启动时注册进默认链：默认链首 = Noto Sans（与历史内置默认字体
// 逐字节等价，golden 基线不漂移）；Cascadia Code 只挂自己的族名，供等宽
// 与回退链类用例作夹具。
//
// ensure_test_fonts() 幂等且自愈：字体子系统被任何用例 shutdown 后再次调用
// 即可恢复注册（以默认链首的来源路径判定），用例无需各自维护注册状态。
// ============================================================

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace aurora::testing {

/// @brief 把确定性测试字体注册进字体发现默认链（幂等；字体子系统被清空后重入可恢复）。
///
/// 默认链首 = tests/fixtures/fonts/NotoSans-Regular.ttf（经 `set_default_font_file`
/// 注册到 `""` / `"sans-serif"` 两键，共享同一 face，保持「sans-serif 与默认键
/// 同源」的别名不变量）；`"Noto Sans"` 与 `"Cascadia Code"` 各注册到自己的族键。
/// 资产文件缺失时报告到 stderr 并跳过注册——文本类用例随后落系统字体 / 位图字体
/// 兜底，不复位 golden 基线（缺失属环境缺项，不静默假绿）。
auto ensure_test_fonts() -> void;

/// @brief 测试资产字体文件的绝对路径（仓库根 + `tests/fixtures/fonts/` + 文件名）。
/// @param file_name 资产文件名（如 `NotoSans-Regular.ttf`）。
/// @return 绝对路径字符串；仓库根定位失败时为相对形态（runner 已把 cwd 统一到仓库根）。
[[nodiscard]] auto test_font_path(std::string_view file_name) -> std::string;

/// @brief 读取测试资产字体的完整字节（夹具用：与历史内置字节数组逐字节等价）。
/// @param file_name 资产文件名。
/// @return 文件字节；文件缺失 / 不可读时为空向量。
[[nodiscard]] auto test_font_bytes(std::string_view file_name) -> std::vector<std::uint8_t>;

}  // namespace aurora::testing
