/// 测试类型: integration
/// 目标单元: src/aurora/render/gpu/gpu_gl_rhi.cpp + tests/framework/golden.h
/// 测试说明: GPU 容差 golden 层的 GL 侧（与 itest_wgpu_golden 同族、同判据词汇）：同一场景的
///           DisplayList 经 GpuGlRhi 重放并 read_pixels 读回，与软件 SSOT 基线 PNG 按场景级申报的
///           单通道容差 + 差异像素预算比对。场景与帧装配取自 tests/support/gpu_golden_scenes.h，
///           与 wgpu 侧共用同一张基线 PNG——两条 GPU 实路径对同一软件参考点的残差各自申报，
///           补齐「软件逐位 SSOT + GPU 容差」双层策略的后端对称性（GL 侧此前仅由真机探针承担）。
///           GL 读回行序自底向上（帧缓冲原序），由共享帧装配翻转归一。上下文经隐形 GLFW 窗口
///           取得：`GpuGlRhi` 的 MSAA/resolve 帧缓冲自持且不触默认帧缓冲，故窗口不参与渲染。
///           GLFW 后端未开启，或无显示环境 / GL 3.3 core 装载失败时按惯例落 skip 桩。
///
///           不经 E2E 内核（`e2e::Session`）的理由：本 TU 验的是 **RHI 离屏重放**，不建 aurora
///           `Window`、不推进 `present_root`，读回走 `RhiFrameSink::read_pixels`（离屏 FBO），
///           而内核的窗口面读回基底是 `Surface::data()`——两者是不同层的读回通道。此处的
///           `HiddenGlContext` 只充当 `glfwGetProcAddress` 的 current 上下文提供者，不驱动任何
///           帧；与 wgpu 侧共用 `support/gpu_golden_scenes.h` 的场景与帧装配、共用
///           `golden::compare_gpu_tolerance` 判据，已是单源。

#include "aurora/core/platform.h"
#include "framework/aurora_test.h"

namespace au = aurora;

#ifdef AURORA_BACKEND_GLFW

#include <GLFW/glfw3.h>
#ifdef AURORA_PLATFORM_MACOS
#include <CoreGraphics/CoreGraphics.h>
#endif

#include "aurora/render/rhi/gpu_gl_rhi.h"
#include "framework/golden.h"
#include "support/gpu_golden_scenes.h"

namespace golden = aurora::testing::golden;
namespace scenes = aurora::testing::gpu_golden;

namespace aurora::test_cases::itest_gl_golden {
namespace {

// ---- 场景级容差带（Windows OpenGL 3.3 与 WSLg vGPU 双侧实测，预算取 ≈2.3× 余量）----
// 实测 tol 48 口径：polyline 139px / sector 109px / column 870px / chart_bar 5437px——与 wgpu 侧
// 同值到个位。两条 GPU 实路径（GLSL + 自持 MSAA FBO / WGSL + wgpu MSAA）吃同一份 Painter 三角化
// 顶点、同一套规范化的 4× 多重采样位与同样的 resolve+blend 公式，故对软件参考点的残差是同一个
// 确定性量；差异像素 >0 本身即证明未静默回退软件（回退软件则漂移为 0）。仍按后端各自申报，
// 不共享常量：一旦某侧管线换 AA 方案，只有该侧预算需要重校准。
constexpr int AURORA_GEOMETRY_TOL = 48;  // 单通道差 > tol 才算差异像素（与 wgpu 侧同词汇）
constexpr std::size_t AURORA_POLYLINE_BUDGET = 320;  // 64×64 ≈ 8% 画布（描边周长占比较高）
constexpr std::size_t AURORA_SECTOR_BUDGET = 256;  // 64×64 曲线边界同理
constexpr std::size_t AURORA_TEXT_BUDGET = 2048;  // 240×120 字形边缘 AA 与次像素定位抖动
constexpr std::size_t AURORA_CHART_BUDGET = 12800;  // 320×200 网格细线 + 小字号文本复合
constexpr std::size_t AURORA_COLOR_MATRIX_BUDGET = 64;  // 实测 0 px（区域乘加量化后逐位一致），留跨驱动取整余量
constexpr std::size_t AURORA_NOISE_BUDGET = 64;  // 实测 0 px（整数混淆与截断混合逐位一致），留跨驱动余量
constexpr std::size_t AURORA_BACKDROP_BUDGET = 64;  // 实测 0 px（整数域 box blur + 快照插值逐位一致），留跨驱动余量
constexpr std::size_t AURORA_REFRACTION_BUDGET = 64;  // 实测 0 px（整数域双线性重采样逐位一致），留跨驱动余量
constexpr std::size_t AURORA_SHADOW_SDF_BUDGET = 320;  // 模糊外环 + 内阴影的 SDF 距离残差（半像素采样口径差）
constexpr std::size_t AURORA_BORDER_GRAD_BUDGET = 256;  // 环带羽化与 LUT 半像素对齐残差
constexpr std::size_t AURORA_ELLIPSE_BUDGET = 256;  // 归一化半径近似 SDF 的边缘覆盖度残差

/// @brief 当前进程是否有可用的显示会话。
///
/// macOS 无人值守 / 无 WindowServer 的 CI 会话里，GLFW 的 AppKit 初始化或建窗可能在
/// 窗口服务器握手处无限阻塞（2026-12-17 `backends (macos-appkit-glfw)` 即在
/// `itest_gl_golden` 卡住 2 小时后被作业超时取消）。故在触碰 GLFW 之前先用 CoreGraphics
/// 判断主显示器是否存在；不存在即按无显示环境 SKIP，不再进入 GLFW 初始化。
[[nodiscard]] auto display_session_available() -> bool {
#ifdef AURORA_PLATFORM_MACOS
    const CGDirectDisplayID main_display = CGMainDisplayID();
    if (main_display == 0U) {
        return false;
    }
    const CGRect bounds = CGDisplayBounds(main_display);
    return bounds.size.width > 0.0 && bounds.size.height > 0.0;
#else
    return true;
#endif
}

/// @brief 隐形 3.3 core 上下文宿主：只为 `load_gl` 提供 current 上下文；本 TU 不走 present
///        路径（帧缓冲与读回全在 `GpuGlRhi` 自持 FBO 内完成），窗口尺寸取场景上界以免
///        `end_frame` 的默认帧缓冲 blit 越界。
class HiddenGlContext {
  public:
    HiddenGlContext() {
        if (!display_session_available()) {
            return;
        }
        // 无显示环境的失败由 GLFW 写 stderr；本 TU 以 SKIP 如实申报，无需重复播报。
        glfwSetErrorCallback([](int, const char *) {});
        if (glfwInit() == GLFW_FALSE) {
            return;
        }
        inited_ = true;
        if (glfwGetPrimaryMonitor() == nullptr) {
            // glfwInit 成功但没有输出设备（无窗口会话的另一种形态）：不进入 glfwCreateWindow。
            glfwTerminate();
            inited_ = false;
            return;
        }
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        // 不设置 GLFW_SAMPLES：窗口默认帧缓冲不参与任何绘制/读回，GpuGlRhi 自持 MSAA FBO；
        // 在无显示会话的虚拟 GPU 上请求 4× MSAA 像素格式只会拖慢/卡住建窗。
        window_ = glfwCreateWindow(320, 200, "itest_gl_golden", nullptr, nullptr);
        if (window_ == nullptr) {
            glfwTerminate();
            inited_ = false;
            return;
        }
        glfwMakeContextCurrent(window_);
    }
    HiddenGlContext(const HiddenGlContext &) = delete;
    auto operator=(const HiddenGlContext &) -> HiddenGlContext & = delete;
    // 资源即 GLFW 全局状态（glfwInit/glfwTerminate 进程级一副），不可复制也不可搬移；
    // 显式补全五件套（与 src/ 侧 Impl 同口径），不依赖隐式生成的悬垂语义。
    HiddenGlContext(HiddenGlContext &&) = delete;
    auto operator=(HiddenGlContext &&) -> HiddenGlContext & = delete;
    ~HiddenGlContext() {
        if (window_ != nullptr) {
            glfwDestroyWindow(window_);
        }
        if (inited_) {
            glfwTerminate();
        }
    }

    /// @brief 上下文是否就绪（false = 无显示环境，开窗失败）。
    [[nodiscard]] auto ok() const -> bool { return window_ != nullptr; }

  private:
    GLFWwindow *window_ = nullptr;
    bool inited_ = false;
};

/// @brief 逐例就地装载 GL 函数表并构造后端（`GpuGlRhi` 禁拷贝/搬移）；装载失败即 invalid。
[[nodiscard]] auto load_rhi() -> au::rhi::GpuGlRhi {
    // glfwGetProcAddress 返回 GLFWglproc（C 函数指针），与 `load_gl` 回调形态的签名对齐
    // 是 C ABI 边界，唯一拼写即 reinterpret_cast（与 glfw_surface.cpp 建窗路径同口径）。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return au::rhi::GpuGlRhi{au::rhi::load_gl(reinterpret_cast<void *(*)(const char *)>(&glfwGetProcAddress))};
}

}  // namespace

// AURORA_TEST_SKIP 终止当前用例（runner 捕获后记 Skipped），只能出现在用例函数体内；
// 本宏把「建隐形上下文 → 无显示即 SKIP → 装载 GL」包成一条语句，依赖这条早退控制流，
// constexpr 模板函数复刻不了，宏形态是本测试框架下的唯一拼写（与 death_test.h 的 skip 宏同口径）。
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu)                                                             \
    if (!display_session_available()) {                                                                   \
        AURORA_TEST_SKIP("no WindowServer display session (headless/unattended), skipping GL golden");    \
    }                                                                                                     \
    HiddenGlContext ctx;                                                                                  \
    if (!(ctx).ok()) {                                                                                    \
        AURORA_TEST_SKIP("no display environment (hidden window open failed), skipping GL golden");       \
    }                                                                                                     \
    au::rhi::GpuGlRhi gpu = load_rhi();                                                                   \
    if (!(gpu).valid()) {                                                                                 \
        AURORA_TEST_SKIP("GL 3.3 core load failed (old driver / missing functions), skipping GL golden"); \
    }

AURORA_TEST_CASE(gpu_polyline_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_polyline, true);
    golden::compare_gpu_tolerance("painter_polyline", current, AURORA_GEOMETRY_TOL, AURORA_POLYLINE_BUDGET);
}

AURORA_TEST_CASE(gpu_sector_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_sector, true);
    golden::compare_gpu_tolerance("painter_sector", current, AURORA_GEOMETRY_TOL, AURORA_SECTOR_BUDGET);
}

AURORA_TEST_CASE(gpu_text_column_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    au::Node root = scenes::build_text_column();
    const auto current = scenes::render_tree(gpu, root, 240, 120, true);
    golden::compare_gpu_tolerance("golden_basic_column", current, AURORA_GEOMETRY_TOL, AURORA_TEXT_BUDGET, &root);
}

AURORA_TEST_CASE(gpu_color_matrix_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_color_matrix, true);
    golden::compare_gpu_tolerance("material_color_matrix", current, AURORA_GEOMETRY_TOL, AURORA_COLOR_MATRIX_BUDGET);
}

AURORA_TEST_CASE(gpu_noise_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_noise, true);
    golden::compare_gpu_tolerance("material_noise", current, AURORA_GEOMETRY_TOL, AURORA_NOISE_BUDGET);
}

AURORA_TEST_CASE(gpu_backdrop_filter_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_backdrop_filter, true);
    golden::compare_gpu_tolerance("material_backdrop_filter", current, AURORA_GEOMETRY_TOL, AURORA_BACKDROP_BUDGET);
}

AURORA_TEST_CASE(gpu_refraction_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_refraction, true);
    golden::compare_gpu_tolerance("material_refraction", current, AURORA_GEOMETRY_TOL, AURORA_REFRACTION_BUDGET);
}

AURORA_TEST_CASE(gpu_shadow_sdf_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_shadow_sdf, true);
    golden::compare_gpu_tolerance("material_shadow_sdf", current, AURORA_GEOMETRY_TOL, AURORA_SHADOW_SDF_BUDGET);
}

AURORA_TEST_CASE(gpu_border_gradient_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_border_gradient, true);
    golden::compare_gpu_tolerance("material_border_gradient", current, AURORA_GEOMETRY_TOL, AURORA_BORDER_GRAD_BUDGET);
}

AURORA_TEST_CASE(gpu_ellipse_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    const auto current = scenes::render_display_list(gpu, 64, 64, scenes::draw_ellipse, true);
    golden::compare_gpu_tolerance("material_ellipse", current, AURORA_GEOMETRY_TOL, AURORA_ELLIPSE_BUDGET);
}

AURORA_TEST_CASE(gpu_bar_chart_within_tolerance_of_software_golden) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    au::Node root = scenes::build_bar_chart();
    const auto current = scenes::render_tree(gpu, root, 320, 200, true);
    golden::compare_gpu_tolerance("chart_bar", current, AURORA_GEOMETRY_TOL, AURORA_CHART_BUDGET, &root);
}


AURORA_TEST_CASE(gpu_color_emoji_uses_own_colors_without_text_tint) {
    AURORA_ITEST_GL_GPU_OR_SKIP(ctx, gpu);
    if (!scenes::register_color_emoji_fixture()) {
        AURORA_TEST_SKIP("color emoji fixture font missing in the repo");
    }
    const auto red = scenes::render_display_list(
        gpu, 192, 128,
        [](au::Painter &p) { scenes::draw_color_emoji(p, au::Color{255, 0, 0, 255}); }, true);
    const auto blue = scenes::render_display_list(
        gpu, 192, 128,
        [](au::Painter &p) { scenes::draw_color_emoji(p, au::Color{0, 0, 255, 255}); }, true);
    AURORA_TEST_CHECK_TRUE(scenes::has_real_hue(red));  // 单色剪影通道差恒 0
    AURORA_TEST_CHECK_TRUE(red.pixels == blue.pixels);  // 换文字色像素逐位不变

    // 半透明（SetAlpha 0.5）：按 v_color.a 比例变淡且仍保留色相。
    const auto dim = scenes::render_display_list(
        gpu, 192, 128,
        [](au::Painter &p) { scenes::draw_color_emoji(p, au::Color{255, 0, 0, 255}, 0.5); }, true);
    AURORA_TEST_CHECK_TRUE(dim.pixels != red.pixels);
    AURORA_TEST_CHECK_TRUE(scenes::has_real_hue(dim));

    // 圆角裁剪 coverage：裁剪框（x<32）外保持白底，框内仍有彩色墨迹。
    const auto clipped = scenes::render_display_list(
        gpu, 192, 128,
        [](au::Painter &p) { scenes::draw_color_emoji(p, au::Color{255, 0, 0, 255}, 1.0, true); }, true);
    AURORA_TEST_CHECK_EQ(scenes::count_non_white_from_x(clipped, 32), 0U);
    AURORA_TEST_CHECK_TRUE(scenes::count_non_white_from_x(red, 32) > 0U);
}

}  // namespace aurora::test_cases::itest_gl_golden

#else  // 后端未编译

namespace aurora::test_cases::itest_gl_golden {

AURORA_TEST_CASE(gpu_polyline_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled, the GL raster path is unavailable");
}
AURORA_TEST_CASE(gpu_sector_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled");
}
AURORA_TEST_CASE(gpu_text_column_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled");
}
AURORA_TEST_CASE(gpu_bar_chart_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled");
}
AURORA_TEST_CASE(gpu_noise_within_tolerance_of_software_golden) { AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled"); }
AURORA_TEST_CASE(gpu_color_matrix_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled");
}
AURORA_TEST_CASE(gpu_backdrop_filter_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled");
}
AURORA_TEST_CASE(gpu_refraction_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled");
}
AURORA_TEST_CASE(gpu_shadow_sdf_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled");
}
AURORA_TEST_CASE(gpu_border_gradient_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled");
}
AURORA_TEST_CASE(gpu_ellipse_within_tolerance_of_software_golden) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled");
}
AURORA_TEST_CASE(gpu_color_emoji_uses_own_colors_without_text_tint) {
    AURORA_TEST_SKIP("AURORA_BACKEND_GLFW not enabled");
}

}  // namespace aurora::test_cases::itest_gl_golden

#endif  // AURORA_BACKEND_GLFW
