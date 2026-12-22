/// 测试类型: integration
/// 目标单元: src/aurora/render/gpu/wgpu_rhi.cpp + tests/framework/golden.h
/// 测试说明: GPU 容差 golden 层的 wgpu 侧（确定性双层策略的像素层落地）：同一场景的 DisplayList
///           经离屏 WgpuRhi 重放并 read_pixels 读回，与软件 SSOT 基线 PNG 按场景级申报的
///           单通道容差 + 差异像素预算比对（判据词汇与 golden 红线同源）。场景集覆盖三类跨驱动
///           敏感面：几何 AA（stroke 折线 / 扇形环带）、文本字形（golden_basic_column）、复合控件
///           图表（chart_bar：轴文字 + 圆角条 + 多系列）；场景与帧装配取自
///           tests/support/gpu_golden_scenes.h，GL 侧 itest_gl_golden 共用同一批场景与同一张基线。
///           软件侧零漂移仍由各同名 utest 逐位红线守门，本 TU 只申报 GPU≈软件 的容差带。
///           `AURORA_BACKEND_GPU_WGPU` 未开启或无 wgpu adapter 时按惯例落 skip 桩。
///
///           不经 E2E 内核（`e2e::Session`）的理由：本 TU 验的是 **RHI 离屏重放**
///           （`native_window = nullptr` + 离屏尺寸），不建窗口、不推进 `present_root`，读回走
///           `RhiFrameSink::read_pixels`（离屏 FBO），而内核的窗口面读回基底是 `Surface::data()`
///           ——两者是不同层的读回通道；本 TU 与 GL 侧共用 `support/gpu_golden_scenes.h` 的场景
///           与帧装配、共用 `golden::compare_gpu_tolerance` 判据，已是单源。

#include "aurora/core/platform.h"
#include "framework/aurora_test.h"

namespace au = aurora;

#ifdef AURORA_BACKEND_GPU_WGPU

#include "aurora/render/rhi/wgpu_rhi.h"
#include "framework/golden.h"
#include "support/gpu_golden_scenes.h"

namespace golden = aurora::testing::golden;
namespace scenes = aurora::testing::gpu_golden;

namespace aurora::test_cases::itest_wgpu_golden {
namespace {

// ---- 场景级容差带（Windows Vulkan 与 WSLg vGPU 双侧实测几乎同值——同一 WGSL 管线的确定性
// 残差；预算取实测 ≈2.3× 余量。实测 tol 48 口径：polyline 139px / sector 109px / column 870px /
// chart_bar 5437px；max delta ≤255 来自细笔画错位互补——是定位抖动而非色差）----
constexpr int AURORA_GEOMETRY_TOL = 48;  // 单通道差 > tol 才算差异像素（golden 判据词汇）
constexpr std::size_t AURORA_POLYLINE_BUDGET = 320;  // 64×64 ≈ 8% 画布（描边周长占比较高）
constexpr std::size_t AURORA_SECTOR_BUDGET = 256;  // 64×64 曲线边界同理
constexpr std::size_t AURORA_TEXT_BUDGET = 2048;  // 240×120 字形边缘 AA 与次像素定位抖动
constexpr std::size_t AURORA_CHART_BUDGET = 12800;  // 320×200 网格细线 + 小字号文本复合
constexpr std::size_t AURORA_COLOR_MATRIX_BUDGET = 64;  // 区域乘加量化后逐位一致，留跨驱动取整余量
constexpr std::size_t AURORA_NOISE_BUDGET = 64;  // 整数混淆与截断混合逐位一致，留跨驱动余量
constexpr std::size_t AURORA_BACKDROP_BUDGET = 64;  // 整数域 box blur + 快照插值逐位一致，留跨驱动余量
constexpr std::size_t AURORA_REFRACTION_BUDGET = 64;  // 整数域双线性重采样逐位一致，留跨驱动余量
constexpr std::size_t AURORA_SHADOW_SDF_BUDGET = 320;  // 模糊外环 + 内阴影的 SDF 距离残差（半像素采样口径差）
constexpr std::size_t AURORA_BORDER_GRAD_BUDGET = 256;  // 环带羽化与 LUT 半像素对齐残差
constexpr std::size_t AURORA_ELLIPSE_BUDGET = 256;  // 归一化半径近似 SDF 的边缘覆盖度残差

/// @brief 每例独立 adapter 装载口径：`WgpuRhi` 禁搬移，须逐例就地构造后查 `valid()`。
[[nodiscard]] auto gpu_options() -> au::rhi::WgpuRhiOptions {
    au::rhi::WgpuRhiOptions opts;
    opts.native_window = nullptr;
    opts.offscreen_width = 1;
    opts.offscreen_height = 1;
    return opts;
}

}  // namespace

// AURORA_TEST_SKIP 终止当前用例（runner 捕获后记 Skipped），只能出现在用例函数体内；
// 本宏把「就地构造离屏 Rhi → 无 adapter 即 SKIP」包成一条语句，依赖这条早退控制流，
// constexpr 模板函数复刻不了（具名构造 + 早退控制流无函数等价物，与 itest_gl_golden 的 skip 宏同口径）。
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu)                                                                       \
    au::rhi::WgpuRhi gpu(gpu_options());                                                                         \
    if (!(gpu).valid()) {                                                                                        \
        AURORA_TEST_SKIP("no usable wgpu adapter/device (CI or missing driver), skipping GPU tolerance golden"); \
    }

AURORA_TEST_CASE(gpu_polyline_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_polyline, false);
    golden::compare_gpu_tolerance("painter_polyline", current, AURORA_GEOMETRY_TOL, AURORA_POLYLINE_BUDGET);
}

AURORA_TEST_CASE(gpu_sector_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_sector, false);
    golden::compare_gpu_tolerance("painter_sector", current, AURORA_GEOMETRY_TOL, AURORA_SECTOR_BUDGET);
}

AURORA_TEST_CASE(gpu_text_column_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    au::Node root = scenes::build_text_column();
    const auto current = scenes::render_tree(gpu, root, 240, 120, false);
    golden::compare_gpu_tolerance("golden_basic_column", current, AURORA_GEOMETRY_TOL, AURORA_TEXT_BUDGET, &root);
}

AURORA_TEST_CASE(gpu_color_matrix_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_color_matrix, false);
    golden::compare_gpu_tolerance("material_color_matrix", current, AURORA_GEOMETRY_TOL, AURORA_COLOR_MATRIX_BUDGET);
}

AURORA_TEST_CASE(gpu_noise_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_noise, false);
    golden::compare_gpu_tolerance("material_noise", current, AURORA_GEOMETRY_TOL, AURORA_NOISE_BUDGET);
}

AURORA_TEST_CASE(gpu_backdrop_filter_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_backdrop_filter, false);
    golden::compare_gpu_tolerance("material_backdrop_filter", current, AURORA_GEOMETRY_TOL, AURORA_BACKDROP_BUDGET);
}

AURORA_TEST_CASE(gpu_refraction_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_refraction, false);
    golden::compare_gpu_tolerance("material_refraction", current, AURORA_GEOMETRY_TOL, AURORA_REFRACTION_BUDGET);
}

AURORA_TEST_CASE(gpu_shadow_sdf_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_shadow_sdf, false);
    golden::compare_gpu_tolerance("material_shadow_sdf", current, AURORA_GEOMETRY_TOL, AURORA_SHADOW_SDF_BUDGET);
}

AURORA_TEST_CASE(gpu_border_gradient_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_border_gradient, false);
    golden::compare_gpu_tolerance("material_border_gradient", current, AURORA_GEOMETRY_TOL, AURORA_BORDER_GRAD_BUDGET);
}

AURORA_TEST_CASE(gpu_ellipse_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_ellipse, false);
    golden::compare_gpu_tolerance("material_ellipse", current, AURORA_GEOMETRY_TOL, AURORA_ELLIPSE_BUDGET);
}

AURORA_TEST_CASE(gpu_bar_chart_within_tolerance_of_software_golden) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    au::Node root = scenes::build_bar_chart();
    const auto current = scenes::render_tree(gpu, root, 320, 200, false);
    golden::compare_gpu_tolerance("chart_bar", current, AURORA_GEOMETRY_TOL, AURORA_CHART_BUDGET, &root);
}


AURORA_TEST_CASE(gpu_color_emoji_uses_own_colors_without_text_tint) {
    AURORA_ITEST_WGPU_GPU_OR_SKIP(gpu);
    if (!scenes::register_color_emoji_fixture()) {
        AURORA_TEST_SKIP("color emoji fixture font missing in the repo");
    }
    const auto red = scenes::render_display_list(
        gpu, 192, 128,
        [](au::Painter &p) { scenes::draw_color_emoji(p, au::Color{255, 0, 0, 255}); }, false);
    const auto blue = scenes::render_display_list(
        gpu, 192, 128,
        [](au::Painter &p) { scenes::draw_color_emoji(p, au::Color{0, 0, 255, 255}); }, false);
    AURORA_TEST_CHECK_TRUE(scenes::has_real_hue(red));  // 单色剪影通道差恒 0
    AURORA_TEST_CHECK_TRUE(red.pixels == blue.pixels);  // 换文字色像素逐位不变

    // 半透明（SetAlpha 0.5）：按 v_color.a 比例变淡且仍保留色相。
    const auto dim = scenes::render_display_list(
        gpu, 192, 128,
        [](au::Painter &p) { scenes::draw_color_emoji(p, au::Color{255, 0, 0, 255}, 0.5); }, false);
    AURORA_TEST_CHECK_TRUE(dim.pixels != red.pixels);
    AURORA_TEST_CHECK_TRUE(scenes::has_real_hue(dim));

    // 圆角裁剪 coverage：裁剪框（x<32）外保持白底，框内仍有彩色墨迹。
    const auto clipped = scenes::render_display_list(
        gpu, 192, 128,
        [](au::Painter &p) { scenes::draw_color_emoji(p, au::Color{255, 0, 0, 255}, 1.0, true); }, false);
    AURORA_TEST_CHECK_EQ(scenes::count_non_white_from_x(clipped, 32), 0U);
    AURORA_TEST_CHECK_TRUE(scenes::count_non_white_from_x(red, 32) > 0U);
}

}  // namespace aurora::test_cases::itest_wgpu_golden

#else  // 后端未编译

namespace aurora::test_cases::itest_wgpu_golden {

AURORA_TEST_CASE(gpu_polyline_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled, the WgpuRhi offscreen path is compiled out by the macro");
}
AURORA_TEST_CASE(gpu_sector_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}
AURORA_TEST_CASE(gpu_text_column_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}
AURORA_TEST_CASE(gpu_bar_chart_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}
AURORA_TEST_CASE(gpu_noise_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}
AURORA_TEST_CASE(gpu_color_matrix_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}
AURORA_TEST_CASE(gpu_backdrop_filter_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}
AURORA_TEST_CASE(gpu_refraction_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}
AURORA_TEST_CASE(gpu_shadow_sdf_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}
AURORA_TEST_CASE(gpu_border_gradient_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}
AURORA_TEST_CASE(gpu_ellipse_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}
AURORA_TEST_CASE(gpu_color_emoji_uses_own_colors_without_text_tint) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GPU_WGPU not enabled");
}

}  // namespace aurora::test_cases::itest_wgpu_golden

#endif  // AURORA_BACKEND_GPU_WGPU
