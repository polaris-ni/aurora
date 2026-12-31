#pragma once

// ============================================================
// GPU 容差 golden 共享场景（tests/support/gpu_golden_scenes.h）
// ------------------------------------------------------------
// 「GPU 容差 golden 层」的场景与帧装配单一来源：同一批场景被 wgpu（`itest_wgpu_golden`）
// 与 GL（`itest_gl_golden`）两条 GPU 实路径共用，各自比对同一张软件 SSOT 基线 PNG。
// 场景绘制体与对应 utest 的 golden 用例逐行同源（改一处必改多处，漂移即软件侧红灯）。
//
// 容差带**不在**本头：GPU↔软件残差随后端管线（WGSL vs GLSL、MSAA vs 软件 AA）而不同，
// 各后端 TU 自行申报常量。帧装配也不申报后端类型——按 `RhiFrameSink` + `read_pixels`
// 的接口形状模板化，`WgpuRhi` 与 `GpuGlRhi` 同形可用；行序差异（GL 帧缓冲自底向上、
// wgpu 离屏读回自顶向下）由调用方以 `bottom_up` 如实申报。
// ============================================================

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

#include "aurora/aurora.h"
#include "aurora/render/display_list.h"
#include "framework/aurora_test.h"

namespace aurora::testing::gpu_golden {

namespace au = aurora;

// 场景常量：与 `utest_painter_primitives` / `utest_offscreen` / `utest_bar_chart` 同源。
constexpr float AURORA_HALF_PI = 1.57079632679489661923F;
constexpr float AURORA_TWO_PI = 6.28318530717958647692F;
constexpr std::uint8_t AURORA_DIM_ALPHA = 89;

[[nodiscard]] inline auto rect_f(float x, float y, float w, float h) -> au::Rect {
    return au::Rect{.origin = au::Point{.x = x, .y = y}, .size = au::Size{.width = w, .height = h}};
}

// ---- 场景绘制体（几何组：64×64 画布）----

// ---- 彩色字形夹具场景（同进程对照，不引固定 PNG 基线）----
// 锁定仓内 Noto Color Emoji 子集字体与码点 U+2049（CBDT 位图带真实 BGRA 色相），
// 不依赖宿主是否安装系统 emoji 字体，使「存在真实色相 / 换文字色像素不变」判据可复现。
constexpr auto AURORA_COLOR_EMOJI_FONT_REL =
    "third_party/harfbuzz/test/api/fonts/NotoColorEmoji.subset.multiple_size_tables.ttf";
constexpr auto AURORA_COLOR_EMOJI_FAMILY = "__aurora_gpu_color_fixture";
constexpr auto AURORA_COLOR_EMOJI_TEXT = "\xE2\x81\x89";

/// @brief 注册彩色字形夹具字体（family 为测试专用私有槽）；字体缺失时返回 false 供调用方 SKIP。
[[nodiscard]] inline auto register_color_emoji_fixture() -> bool {
    const auto &root = au::testing::isolation::repo_root();
    if (root.empty()) {
        return false;
    }
    const std::filesystem::path path = std::filesystem::path{root} / AURORA_COLOR_EMOJI_FONT_REL;
    if (!std::filesystem::exists(path)) {
        return false;
    }
    au::render::FontEngine::register_font(AURORA_COLOR_EMOJI_FAMILY, path.string());
    return true;
}

/// @brief 彩色字形场景：白底 + 圆角裁剪（可选）+ 全局 alpha（可选）+ 单个彩色 emoji 文本。
inline auto draw_color_emoji(au::Painter &p, au::Color text_color, double alpha = 1.0, bool clip = false) -> void {
    constexpr int w = 192;
    constexpr int h = 128;
    p.fill_rect(rect_f(0.0F, 0.0F, static_cast<float>(w), static_cast<float>(h)), au::Color::white());
    if (clip) {
        p.push_clip_rounded(rect_f(0.0F, 0.0F, 32.0F, static_cast<float>(h)), 4.0F, true);
    }
    if (alpha < 1.0) {
        p.set_alpha(alpha);
    }
    au::Font f;
    f.family = AURORA_COLOR_EMOJI_FAMILY;
    f.size_pt = 32.0F;
    p.draw_text(rect_f(12.0F, 16.0F, 168.0F, 96.0F), AURORA_COLOR_EMOJI_TEXT, f, text_color,
                au::render::TextAAMode::Supersample, au::render::TextLayoutOpts{});
    if (clip) {
        p.pop_clip();
    }
}

/// @brief 读回图是否含真实色相（存在某像素 max(R,G,B) - min(R,G,B) ≥ 40；单色剪影恒 0）。
[[nodiscard]] inline auto has_real_hue(const au::Image &img) -> bool {
    for (std::size_t i = 0; i + 3 < img.pixels.size(); i += 4U) {
        const int r = img.pixels[i];
        const int g = img.pixels[i + 1];
        const int b = img.pixels[i + 2];
        const int hi = std::max({r, g, b});
        const int lo = std::min({r, g, b});
        if (hi - lo >= 40) {
            return true;
        }
    }
    return false;
}

/// @brief 统计 x ≥ x0 区域非白底像素数（裁剪覆盖度断言：裁剪框外应全白）。
[[nodiscard]] inline auto count_non_white_from_x(const au::Image &img, int x0) -> std::size_t {
    std::size_t n = 0;
    for (int y = 0; y < img.height; ++y) {
        for (int x = x0; x < img.width; ++x) {
            const std::size_t idx =
                ((static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width)) + static_cast<std::size_t>(x)) *
                4U;
            if (img.pixels[idx] != 255 || img.pixels[idx + 1] != 255 || img.pixels[idx + 2] != 255) {
                ++n;
            }
        }
    }
    return n;
}

/// @brief 折线场景：直角折线（join）+ 三点细折线 + 半透明折线（顶点不得串珠）。
inline auto draw_polyline(au::Painter &p) -> void {
    constexpr int size = 64;
    p.fill_rect(rect_f(0.0F, 0.0F, static_cast<float>(size), static_cast<float>(size)), au::Color::white());
    p.stroke_polyline(std::vector<au::Point>{au::Point{.x = 6.0F, .y = 8.0F}, au::Point{.x = 30.0F, .y = 8.0F},
                                             au::Point{.x = 30.0F, .y = 28.0F}},
                      4.0F, au::Color::red());
    p.stroke_polyline(std::vector<au::Point>{au::Point{.x = 6.0F, .y = 40.0F}, au::Point{.x = 18.0F, .y = 52.0F},
                                             au::Point{.x = 30.0F, .y = 40.0F}, au::Point{.x = 42.0F, .y = 52.0F}},
                      1.5F, au::Color::blue());
    p.stroke_polyline(std::vector<au::Point>{au::Point{.x = 40.0F, .y = 8.0F}, au::Point{.x = 56.0F, .y = 8.0F},
                                             au::Point{.x = 56.0F, .y = 24.0F}},
                      4.0F, au::Color{255, 0, 0, AURORA_DIM_ALPHA});
}

/// @brief 扇形场景：实心扇形 + 环扇（donut）+ 整圆 + 弧线描边。
inline auto draw_sector(au::Painter &p) -> void {
    constexpr int size = 64;
    p.fill_rect(rect_f(0.0F, 0.0F, static_cast<float>(size), static_cast<float>(size)), au::Color::white());
    p.fill_sector(au::Point{.x = 16.0F, .y = 16.0F}, 14.0F, 0.0F, -AURORA_HALF_PI, 0.0F, au::Color::red());
    p.fill_sector(au::Point{.x = 46.0F, .y = 16.0F}, 14.0F, 7.0F, -AURORA_HALF_PI, AURORA_HALF_PI, au::Color::blue());
    p.fill_sector(au::Point{.x = 16.0F, .y = 46.0F}, 12.0F, 0.0F, 0.0F, AURORA_TWO_PI, au::Color::green());
    p.stroke_arc(au::Point{.x = 46.0F, .y = 46.0F}, 10.0F, 3.0F, -AURORA_HALF_PI, AURORA_HALF_PI,
                 au::Color{0, 0, 0, 255});
}

/// @brief 颜色矩阵场景：全强度去饱和 + 半强度过饱和 + 亮度偏移三段区域。
/// 全部为区域算术（无字体、无曲线），软件与 GPU 两条路径的差异只来自浮点乘加与量化。
inline auto draw_color_matrix(au::Painter &p) -> void {
    constexpr int size = 64;
    p.fill_rect(rect_f(0.0F, 0.0F, static_cast<float>(size), static_cast<float>(size)), au::Color{235, 235, 240, 255});
    p.fill_rect(rect_f(4.0F, 4.0F, 28.0F, 28.0F), au::Color{220, 60, 60, 255});
    p.fill_rect(rect_f(10.0F, 10.0F, 28.0F, 20.0F), au::Color{60, 120, 220, 255});
    p.fill_rect(rect_f(36.0F, 4.0F, 24.0F, 24.0F), au::Color{70, 180, 90, 255});
    p.fill_rect(rect_f(4.0F, 36.0F, 56.0F, 24.0F), au::Color{240, 200, 40, 255});
    p.color_matrix_region(rect_f(4.0F, 4.0F, 28.0F, 28.0F), au::ColorMatrix::saturation(0.0F), 1.0F);
    p.color_matrix_region(rect_f(34.0F, 4.0F, 26.0F, 26.0F), au::ColorMatrix::saturation(1.8F), 0.5F);
    p.color_matrix_region(rect_f(4.0F, 36.0F, 56.0F, 24.0F), au::ColorMatrix::brightness(0.12F), 0.75F);
}

/// @brief 噪声场景：全强度逐像素 Overlay + 半强度 3dp 胞元 Screen 两段。
/// 同一 seed 同参数逐位确定，软件与 GPU 的整数混淆 / 混合 / 强度插值应完全一致。
inline auto draw_noise(au::Painter &p) -> void {
    constexpr int size = 64;
    p.fill_rect(rect_f(0.0F, 0.0F, static_cast<float>(size), static_cast<float>(size)), au::Color{180, 150, 120, 255});
    p.fill_rect(rect_f(6.0F, 6.0F, 52.0F, 22.0F), au::Color{90, 160, 210, 255});
    p.fill_rect(rect_f(6.0F, 36.0F, 52.0F, 22.0F), au::Color{230, 90, 40, 255});
    p.noise_region(rect_f(6.0F, 6.0F, 52.0F, 22.0F),
                   au::NoiseSpec{.intensity = 1.0F, .cell_size = 1.0F, .seed = 1234U, .mode = au::BlendMode::Overlay});
    p.noise_region(rect_f(6.0F, 36.0F, 52.0F, 22.0F),
                   au::NoiseSpec{.intensity = 0.5F, .cell_size = 3.0F, .seed = 7U, .mode = au::BlendMode::Screen});
}

/// @brief 背景滤镜场景：上带「矩形模糊」+ 下带「圆角形状 + 模糊 + 去饱和 + 半强染色」。
/// 覆盖形状掩码（外不写/不多采）、快照还原、颜色调整与整数域染色四段合成。
inline auto draw_backdrop_filter(au::Painter &p) -> void {
    constexpr int size = 64;
    p.fill_rect(rect_f(0.0F, 0.0F, static_cast<float>(size), static_cast<float>(size)), au::Color{235, 235, 240, 255});
    p.fill_rect(rect_f(4.0F, 4.0F, 52.0F, 24.0F), au::Color{220, 60, 60, 255});
    p.fill_rect(rect_f(32.0F, 4.0F, 24.0F, 24.0F), au::Color{60, 120, 220, 255});
    p.fill_rect(rect_f(4.0F, 36.0F, 52.0F, 24.0F), au::Color{70, 180, 90, 255});
    p.fill_rect(rect_f(32.0F, 36.0F, 24.0F, 24.0F), au::Color{240, 200, 40, 255});
    p.backdrop_filter_region(rect_f(4.0F, 4.0F, 52.0F, 24.0F), au::BackdropFilterSpec{.blur_radius = 3.0F});
    p.backdrop_filter_region(rect_f(4.0F, 36.0F, 52.0F, 24.0F),
                             au::BackdropFilterSpec{.blur_radius = 2.0F,
                                                    .adjust = au::ColorAdjust{.saturation = 0.0F},
                                                    .tint = au::Color{255, 220, 160, 255},
                                                    .tint_strength = 0.5F,
                                                    .tint_mode = au::BlendMode::Overlay,
                                                    .corner_radius = 10.0F,
                                                    .respect_shape = true});
}

/// @brief 折射场景：上带「矩形档无色散」+ 下带「圆角形状档 + 色散」。
/// 覆盖形状覆盖度（形状外写回快照）、朝盒心双线性重采样与 R/B 分通道色散三路。
inline auto draw_refraction(au::Painter &p) -> void {
    constexpr int size = 64;
    p.fill_rect(rect_f(0.0F, 0.0F, static_cast<float>(size), static_cast<float>(size)), au::Color{235, 235, 240, 255});
    p.fill_rect(rect_f(4.0F, 4.0F, 52.0F, 24.0F), au::Color{220, 60, 60, 255});
    p.fill_rect(rect_f(32.0F, 4.0F, 24.0F, 24.0F), au::Color{60, 120, 220, 255});
    p.fill_rect(rect_f(4.0F, 36.0F, 52.0F, 24.0F), au::Color{70, 180, 90, 255});
    p.fill_rect(rect_f(32.0F, 36.0F, 24.0F, 24.0F), au::Color{240, 200, 40, 255});
    // 上带：矩形档、无色散（整盒生效，位移沿边界朝盒心重采样）。
    p.refract_region(rect_f(4.0F, 4.0F, 52.0F, 24.0F), au::RefractionSpec{.corner_radius = 0.0F,
                                                                          .edge_width = 8.0F,
                                                                          .strength = 5.0F,
                                                                          .chromatic_shift = 0.0F,
                                                                          .respect_shape = false});
    // 下带：圆角形状档 + 色散（边界内深度衰减，R/B 沿位移方向各偏一档）。
    p.refract_region(rect_f(4.0F, 36.0F, 52.0F, 24.0F), au::RefractionSpec{.corner_radius = 10.0F,
                                                                           .edge_width = 10.0F,
                                                                           .strength = 6.0F,
                                                                           .chromatic_shift = 1.5F,
                                                                           .respect_shape = true});
}

/// @brief 形状阴影场景：软外阴影（偏移 + spread + 圆角）+ 内阴影 + 硬边阴影三档。
/// 覆盖 SDF 圆角盒距离、模糊线性衰减、spread 外扩与内阴影深度衰减。
inline auto draw_shadow_sdf(au::Painter &p) -> void {
    constexpr int size = 64;
    p.fill_rect(rect_f(0.0F, 0.0F, static_cast<float>(size), static_cast<float>(size)), au::Color{235, 235, 240, 255});
    p.fill_rect(rect_f(4.0F, 4.0F, 24.0F, 20.0F), au::Color{220, 60, 60, 255});
    p.fill_rect(rect_f(34.0F, 4.0F, 24.0F, 20.0F), au::Color{70, 180, 90, 255});
    p.fill_rect(rect_f(4.0F, 32.0F, 24.0F, 20.0F), au::Color{60, 120, 220, 255});
    p.fill_rect(rect_f(34.0F, 32.0F, 24.0F, 20.0F), au::Color{240, 200, 40, 255});
    p.draw_shadow(rect_f(10.0F, 10.0F, 20.0F, 16.0F), au::ShadowSpec{.offset_x = 2.0F,
                                                                     .offset_y = 3.0F,
                                                                     .blur = 5.0F,
                                                                     .spread = 1.0F,
                                                                     .corner_radius = 6.0F,
                                                                     .color = au::Color{0, 0, 0, 150}});
    p.draw_shadow(
        rect_f(38.0F, 8.0F, 16.0F, 14.0F),
        au::ShadowSpec{.blur = 4.0F, .corner_radius = 5.0F, .inner = true, .color = au::Color{0, 0, 40, 170}});
    p.draw_shadow(
        rect_f(10.0F, 38.0F, 18.0F, 14.0F),
        au::ShadowSpec{
            .offset_x = 3.0F, .offset_y = 3.0F, .blur = 0.0F, .corner_radius = 4.0F, .color = au::Color{0, 0, 0, 120}});
}

/// @brief 渐变描边场景：水平双色档 + 垂直三色档（圆角）。
/// 覆盖投影轴取色、多停靠插值与环带覆盖度。
inline auto draw_border_gradient(au::Painter &p) -> void {
    constexpr int size = 64;
    p.fill_rect(rect_f(0.0F, 0.0F, static_cast<float>(size), static_cast<float>(size)), au::Color{235, 235, 240, 255});
    p.draw_rounded_border(rect_f(4.0F, 4.0F, 56.0F, 24.0F),
                          au::BorderSpec{.width = 3.0F,
                                         .radius = 10.0F,
                                         .colors = {au::Color{255, 90, 40, 255}, au::Color{40, 90, 255, 255}},
                                         .stops = {0.0F, 1.0F},
                                         .angle_deg = 0.0F});
    p.draw_rounded_border(rect_f(4.0F, 36.0F, 56.0F, 24.0F),
                          au::BorderSpec{.width = 2.0F,
                                         .radius = 6.0F,
                                         .colors = {au::Color{30, 200, 120, 255}, au::Color{250, 220, 60, 255},
                                                    au::Color{200, 40, 160, 255}},
                                         .stops = {0.0F, 0.5F, 1.0F},
                                         .angle_deg = 90.0F});
}

/// @brief 椭圆场景：实心椭圆 + 半透明实心椭圆 + 环带描边。
/// 覆盖归一化半径 SDF 覆盖度与环带羽化。
inline auto draw_ellipse(au::Painter &p) -> void {
    constexpr int size = 64;
    p.fill_rect(rect_f(0.0F, 0.0F, static_cast<float>(size), static_cast<float>(size)), au::Color{235, 235, 240, 255});
    p.fill_ellipse(rect_f(4.0F, 4.0F, 30.0F, 26.0F), au::Color{220, 60, 60, 255});
    p.fill_ellipse(rect_f(36.0F, 4.0F, 24.0F, 24.0F), au::Color{60, 120, 220, 190});
    p.stroke_ellipse(rect_f(4.0F, 34.0F, 56.0F, 26.0F), 4.0F, au::Color{30, 30, 120, 255});
}

// ---- 场景构造体（控件树组：240×120 / 320×200）----
/// @brief 文本列场景（基线 `golden_basic_column`）。
[[nodiscard]] inline auto build_text_column() -> au::Node {
    return au::Node{au::Column{
        au::Text{au::LocalizedString{"Hello, Aurora"}},
        au::Text{au::LocalizedString{"Pixel golden test"}},
    }};
}

/// @brief 柱状图场景（基线 `chart_bar`）：两系列 + 类目轴 + Y 轴刻度 + 圆角条。
[[nodiscard]] inline auto build_bar_chart() -> au::Node {
    au::BarChartProps props =
        au::BarChartProps()
            .set_series({au::ChartSeries{.name = "2024", .values = {12.0, 18.0, 9.0, 24.0, 15.0}},
                         au::ChartSeries{.name = "2025", .values = {16.0, 14.0, 20.0, 18.0, 22.0}}})
            .set_categories({"Mon", "Tue", "Wed", "Thu", "Fri"})
            .set_axis_y(au::ChartAxisSpec{.label = "sales", .tick_count = 5});
    auto chart = std::make_shared<au::BarChart>(std::move(props));
    chart->set_modifier(au::Modifier{}.width(320.0F).height(200.0F));
    return au::Node{au::Column{au::Node{chart}}};
}

// ---- 帧装配：录制 → GPU 重放 → 读回（模板化于 sink 的接口形状）----

/// @brief 读回行序归一：GPU 帧缓冲自底向上（GL）时翻转为 PNG 基线的自顶向下序。
inline auto flip_rows_y(std::vector<std::uint8_t> &px, int w, int h) -> void {
    const auto stride = static_cast<std::size_t>(w) * 4U;
    for (int y = 0; y < h / 2; ++y) {
        const auto top = static_cast<std::size_t>(y) * stride;
        const auto bottom = static_cast<std::size_t>(h - 1 - y) * stride;
        for (std::size_t i = 0; i < stride; ++i) {
            std::swap(px[top + i], px[bottom + i]);
        }
    }
}

/// @brief 命令表版帧：`Painter` 录制 → `begin_frame`（设备像素，dp==px 下 scale=1）→
///        replay → `end_frame` → `read_pixels`。与宿主 GPU 帧路径同构。
/// @tparam Sink 具备 `begin_frame(int,int,float)` / `end_frame()` / `backend()` /
///              `read_pixels(std::vector<std::uint8_t>&)` 的 GPU 后端（`WgpuRhi`、`GpuGlRhi`）
/// @param sink GPU 后端实例（满足 `@tparam Sink` 的接口约定）。
/// @param w 帧宽（设备像素）。
/// @param h 帧高（设备像素）。
/// @param draw 录制回调（在 `Painter` 上构建显示列表）。
/// @param bottom_up 读回行序自底向上（GL 帧缓冲原序）时为 true，归一到基线的自顶向下序
[[nodiscard]] inline auto render_display_list(auto &sink, int w, int h, const std::function<void(au::Painter &)> &draw,
                                              bool bottom_up) -> au::Image {
    au::DisplayList dl;
    au::Painter p;
    p.begin(w, h);
    p.record(dl);
    draw(p);
    p.stop();
    AURORA_TEST_REQUIRE_TRUE(sink.begin_frame(w, h, 1.0F));
    dl.replay(sink.backend());
    sink.end_frame();
    au::Image img;
    img.width = w;
    img.height = h;
    AURORA_TEST_REQUIRE_TRUE(sink.read_pixels(img.pixels));
    AURORA_TEST_REQUIRE_EQ(img.pixels.size(), static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U);
    if (bottom_up) {
        flip_rows_y(img.pixels, w, h);
    }
    return img;
}

/// @brief 控件树版帧：mount → layout → 录制 paint → GPU 重放读回（同 `render_to_image` 的调度序）。
///        根节点几何落定，供失败报告的控件归因（`collect_widget_boxes`）。
[[nodiscard]] inline auto render_tree(auto &sink, au::Node &root, int w, int h, bool bottom_up) -> au::Image {
    constexpr au::BuildContext ctx;
    root->mount(ctx);
    au::Constraints c;
    c.min = au::Size{.width = 0.0F, .height = 0.0F};
    c.max = au::Size{.width = static_cast<float>(w), .height = static_cast<float>(h)};
    root->layout(c, ctx);

    au::DisplayList dl;
    au::Painter p;
    p.begin(w, h);
    p.record(dl);
    root->paint(p, rect_f(0.0F, 0.0F, static_cast<float>(w), static_cast<float>(h)), ctx);
    p.stop();
    root.set_bounds(rect_f(0.0F, 0.0F, static_cast<float>(w), static_cast<float>(h)));

    AURORA_TEST_REQUIRE_TRUE(sink.begin_frame(w, h, 1.0F));
    dl.replay(sink.backend());
    sink.end_frame();
    au::Image img;
    img.width = w;
    img.height = h;
    AURORA_TEST_REQUIRE_TRUE(sink.read_pixels(img.pixels));
    AURORA_TEST_REQUIRE_EQ(img.pixels.size(), static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U);
    if (bottom_up) {
        flip_rows_y(img.pixels, w, h);
    }
    return img;
}

}  // namespace aurora::testing::gpu_golden
