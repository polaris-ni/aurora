/// 测试类型: unit
/// 目标单元: include/aurora/render/effects.h + include/aurora/render/painter.h（材质效果契约层）
/// 测试说明: 覆盖颜色矩阵的确定性与逐位不变口径（identity / 强度 / 灰度 / 夹取）、
/// 效果命令的录制回放一致性（参数池布局契约）、未实现效果原语的「跳过 + 一次 Warn」降级、
/// 软件后端效果能力位与 Modifier 效果工厂的 PaintKind 鉴别

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "aurora/modifier/modifier.h"
#include "aurora/render/display_list.h"
#include "aurora/render/effects.h"
#include "aurora/render/painter.h"
#include "aurora/render/rhi/software_rhi.h"
#include "framework/aurora_test.h"

namespace aurora::test_cases::utest_render_effects {

namespace {

/// @brief 用几种固定杂色铺满整块画布（各通道值不同，便于检验跨通道矩阵）。
/// @param p 目标画布（已 begin）。
auto fill_pattern(Painter &p) -> void {
    const int w = p.width();
    const int h = p.height();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const auto r = static_cast<std::uint8_t>(((x * 37) + (y * 11)) % 256);
            const auto g = static_cast<std::uint8_t>(((x * 5) + (y * 91)) % 256);
            const auto b = static_cast<std::uint8_t>(((x * 173) + (y * 3)) % 256);
            p.blend_pixel(x, y, Color{r, g, b, 255});
        }
    }
}

/// @brief 判断两块画布像素是否逐位一致。
/// @param a 画布一。
/// @param b 画布二。
/// @return 尺寸与全部 RGBA 字节一致时为 true。
auto buffers_equal(const Painter &a, const Painter &b) -> bool {
    if (a.width() != b.width() || a.height() != b.height()) {
        return false;
    }
    const auto n = static_cast<std::size_t>(a.width()) * static_cast<std::size_t>(a.height()) * 4U;
    return std::memcmp(a.data(), b.data(), n) == 0;
}

/// @brief 命令捕获后端：按序缓存 submit 收到的命令与变长数据，供参数布局断言。
class CapturingBackend final : public rhi::RhiBackend {
  public:
    /// @brief 后端标识。
    /// @return 静态字符串视图 `"capturing"`。
    [[nodiscard]] auto name() const -> std::string_view override { return "capturing"; }
    /// @brief 捕获一条命令。
    /// @param cmd 命令本体。
    /// @param data 解析后的变长数据。
    auto submit(const DrawCmd &cmd, const rhi::CmdData &data) -> void override { entries.emplace_back(cmd, data); }
    std::vector<std::pair<DrawCmd, rhi::CmdData>> entries;  ///< 按提交序缓存的命令序列
};

}  // namespace

AURORA_TEST_CASE(color_matrix_identity_and_default_adjust_are_exact) {
    // 单位阵逐元素为 1/0；ColorAdjust{} 组合出的矩阵浮点精确等于单位阵（offset 列为精确 0）。
    const ColorMatrix id = ColorMatrix::identity();
    const ColorMatrix adj = ColorAdjust{}.matrix();
    AURORA_TEST_CHECK(std::equal(id.m.begin(), id.m.end(), adj.m.begin()));
    AURORA_TEST_CHECK_EQ(id.m[0], 1.0F);
    AURORA_TEST_CHECK_EQ(id.m[4], 0.0F);
    AURORA_TEST_CHECK_EQ(id.m[18], 1.0F);
    AURORA_TEST_CHECK_EQ(id.m[19], 0.0F);
}

AURORA_TEST_CASE(color_matrix_identity_is_bitwise_noop) {
    Painter p;
    p.begin(16, 16);
    fill_pattern(p);
    Painter expected = p;  // 基准：不做任何效果
    p.color_matrix_region(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 16.0F, .height = 16.0F}},
                          ColorMatrix::identity());
    AURORA_TEST_CHECK(buffers_equal(p, expected));
}

AURORA_TEST_CASE(color_matrix_zero_strength_is_noop) {
    // strength 0 = 不应用：即便矩阵非单位也不改像素（Modifier::color_matrix 的钳制下界）。
    Painter p;
    p.begin(16, 16);
    fill_pattern(p);
    Painter expected = p;
    p.color_matrix_region(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 16.0F, .height = 16.0F}},
                          ColorMatrix::saturation(0.0F), 0.0F);
    AURORA_TEST_CHECK(buffers_equal(p, expected));
}

AURORA_TEST_CASE(color_matrix_saturation_zero_grays_pixels) {
    // saturation(0)：每像素 R/G/B 相等（灰度），值 = Rec.709 亮度四舍五入。
    // 基准值：(200,100,50) → round(255 * (0.213*(200/255) + 0.715*(100/255) + 0.072*(50/255))) = 118。
    Painter p;
    p.begin(8, 1);
    p.blend_pixel(0, 0, Color{200, 100, 50, 255});
    p.color_matrix_region(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 8.0F, .height = 1.0F}},
                          ColorMatrix::saturation(0.0F));
    const Color gray = p.get_pixel(0, 0);
    AURORA_TEST_CHECK_EQ(gray.r, gray.g);
    AURORA_TEST_CHECK_EQ(gray.g, gray.b);
    AURORA_TEST_CHECK_EQ(gray.r, 118);
    AURORA_TEST_CHECK_EQ(gray.a, 255);
}

AURORA_TEST_CASE(color_matrix_brightness_clamps_both_ends) {
    // brightness(+1)：任何输入抬到上限 → 255；brightness(-1)：压到下限 → 0（越界夹取负向用例）。
    Painter p;
    p.begin(4, 1);
    p.blend_pixel(0, 0, Color{10, 20, 30, 255});
    const Rect box{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 4.0F, .height = 1.0F}};
    p.color_matrix_region(box, ColorMatrix::brightness(1.0F));
    const Color up = p.get_pixel(0, 0);
    AURORA_TEST_CHECK_EQ(up.r, 255);
    AURORA_TEST_CHECK_EQ(up.g, 255);
    AURORA_TEST_CHECK_EQ(up.b, 255);
    p.color_matrix_region(box, ColorMatrix::brightness(-1.0F));
    const Color down = p.get_pixel(0, 0);
    AURORA_TEST_CHECK_EQ(down.r, 0);
    AURORA_TEST_CHECK_EQ(down.g, 0);
    AURORA_TEST_CHECK_EQ(down.b, 0);
    // alpha 行不受亮度偏移影响：恒为单位行。
    AURORA_TEST_CHECK_EQ(down.a, 255);
}

AURORA_TEST_CASE(color_matrix_record_replay_matches_direct) {
    // 命令流一致性：直绘路径与「录制 → replay(Painter)」输出逐位一致（参数走 float 池）。
    const Rect box{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 16.0F, .height = 16.0F}};
    Painter direct;
    direct.begin(16, 16);
    fill_pattern(direct);
    direct.color_matrix_region(box, ColorMatrix::saturation(0.5F), 0.8F);

    DisplayList dl;
    Painter source;
    source.begin(16, 16);
    fill_pattern(source);
    source.record(dl);
    source.color_matrix_region(box, ColorMatrix::saturation(0.5F), 0.8F);
    source.stop();

    Painter replayed;
    replayed.begin(16, 16);
    fill_pattern(replayed);
    dl.replay(replayed);
    AURORA_TEST_CHECK(buffers_equal(direct, replayed));
}

AURORA_TEST_CASE(color_matrix_cmd_pool_layout_roundtrip) {
    // 参数池布局契约：ColorMatrix 命令的 params 数组 = 20 元素行主序矩阵，f0 = 强度。
    const ColorMatrix m = ColorMatrix::saturation(0.25F);
    DisplayList dl;
    Painter p;
    p.begin(4, 4);
    p.record(dl);
    p.color_matrix_region(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 4.0F, .height = 4.0F}}, m,
                          0.7F);
    p.stop();
    AURORA_TEST_CHECK_EQ(dl.cmd_count(), static_cast<std::size_t>(1));
    CapturingBackend backend;
    dl.replay(backend);
    AURORA_TEST_REQUIRE(backend.entries.size() == 1);
    const DrawCmd &cmd = backend.entries[0].first;
    const rhi::CmdData &data = backend.entries[0].second;
    AURORA_TEST_CHECK_EQ(cmd.kind, CmdKind::ColorMatrix);
    AURORA_TEST_CHECK_NEAR(cmd.f0, 0.7F, 1e-6);
    AURORA_TEST_REQUIRE(data.params != nullptr);
    const std::vector<float> &params = *data.params;
    AURORA_TEST_CHECK_EQ(params.size(), m.m.size());
    auto pit = params.begin();
    for (const float v : m.m) {
        AURORA_TEST_CHECK_EQ(*pit, v);
        ++pit;
    }
}

AURORA_TEST_CASE(unimplemented_effect_commands_record_then_skip_pixels) {
    // 像素实现未落地的效果原语：录制完整命令；直绘跳过（Warn 一次），回放后像素逐位不变。
    Painter p;
    p.begin(16, 16);
    fill_pattern(p);
    Painter expected = p;

    BackdropFilterSpec backdrop{};
    backdrop.blur_radius = 8.0F;
    RefractionSpec refraction{};
    ShadowSpec shadow{};
    BorderSpec border{};
    NoiseSpec noise{};
    noise.intensity = 0.5F;
    noise.seed = 42;

    DisplayList dl;
    p.record(dl);
    p.backdrop_filter_region(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 16.0F, .height = 16.0F}},
                             backdrop);
    p.refract_region(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 16.0F, .height = 16.0F}},
                     refraction);
    p.draw_shadow(Rect{.origin = Point{.x = 1.0F, .y = 1.0F}, .size = Size{.width = 8.0F, .height = 8.0F}}, shadow);
    p.draw_rounded_border(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 16.0F, .height = 16.0F}},
                          border);
    p.noise_region(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 16.0F, .height = 16.0F}}, noise);
    p.fill_ellipse(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 8.0F, .height = 8.0F}},
                   Color{255, 0, 0, 255});
    p.stroke_ellipse(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 8.0F, .height = 8.0F}}, 2.0F,
                     Color{0, 255, 0, 255});
    p.stop();
    // 七条效果命令全部入流（契约可录制），直绘不落像素。
    AURORA_TEST_CHECK_EQ(dl.cmd_count(), static_cast<std::size_t>(7));
    AURORA_TEST_CHECK(buffers_equal(p, expected));
    // 回放（SoftwareRhi 转发回同批原语 → 同样跳过）：输出仍逐位不变。
    Painter replayed;
    replayed.begin(16, 16);
    fill_pattern(replayed);
    dl.replay(replayed);
    AURORA_TEST_CHECK(buffers_equal(replayed, expected));
}

AURORA_TEST_CASE(software_rhi_reports_effect_capabilities) {
    // 软件后端可兑现全部效果命令（效果位 true）；硬件类位保持 false。
    const rhi::RhiCapabilities caps = rhi::SoftwareRhi{}.capabilities();
    AURORA_TEST_CHECK(caps.backdrop_filter);
    AURORA_TEST_CHECK(caps.refraction);
    AURORA_TEST_CHECK(caps.color_matrix);
    AURORA_TEST_CHECK(caps.noise);
    AURORA_TEST_CHECK(!caps.gpu);
    AURORA_TEST_CHECK(!caps.compute);
}

AURORA_TEST_CASE(modifier_effect_factories_produce_paint_kinds) {
    // 各效果工厂入链后的 PaintKind 鉴别（渲染层 switch 分发依赖）。
    const Modifier m = Modifier{}
                           .backdrop_filter(BackdropFilterSpec{})
                           .refraction(RefractionSpec{})
                           .color_matrix(ColorMatrix::saturation(0.0F))
                           .noise(NoiseSpec{})
                           .shadow(ShadowSpec{})
                           .inner_shadow(ShadowSpec{})
                           .border(BorderSpec{});
    const auto &nodes = m.nodes();
    AURORA_TEST_REQUIRE(nodes.size() == 7);
    AURORA_TEST_CHECK_EQ(nodes[0]->paint_kind(), ModifierNode::PaintKind::BackdropFilter);
    AURORA_TEST_CHECK_EQ(nodes[1]->paint_kind(), ModifierNode::PaintKind::Refraction);
    AURORA_TEST_CHECK_EQ(nodes[2]->paint_kind(), ModifierNode::PaintKind::ColorMatrix);
    AURORA_TEST_CHECK_EQ(nodes[3]->paint_kind(), ModifierNode::PaintKind::Noise);
    AURORA_TEST_CHECK_EQ(nodes[4]->paint_kind(), ModifierNode::PaintKind::ShadowSDF);
    AURORA_TEST_CHECK_EQ(nodes[5]->paint_kind(), ModifierNode::PaintKind::ShadowSDF);
    AURORA_TEST_CHECK_EQ(nodes[6]->paint_kind(), ModifierNode::PaintKind::BorderGradient);
    // inner_shadow 强制置位 / shadow 强制清除 inner 标志（工厂契约）。
    const auto *outer = dynamic_cast<const ShadowSpecNode *>(nodes[4].get());
    const auto *inner = dynamic_cast<const ShadowSpecNode *>(nodes[5].get());
    AURORA_TEST_REQUIRE_NOT_NULL(outer);
    AURORA_TEST_REQUIRE_NOT_NULL(inner);
    AURORA_TEST_CHECK(!outer->spec().inner);
    AURORA_TEST_CHECK(inner->spec().inner);
}

AURORA_TEST_CASE(border_gradient_cmd_roundtrip_layout) {
    // BorderGradient 布局契约：params 前 3 个为标量（线宽/圆角/角度），其余为渐变停靠。
    BorderSpec spec;
    spec.width = 2.0F;
    spec.radius = 4.0F;
    spec.angle_deg = 90.0F;
    spec.colors = {Color{255, 0, 0, 255}, Color{0, 0, 255, 255}};
    spec.stops = {0.0F, 1.0F};
    DisplayList dl;
    Painter p;
    p.begin(8, 8);
    p.record(dl);
    p.draw_rounded_border(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = Size{.width = 8.0F, .height = 8.0F}},
                          spec);
    p.stop();
    CapturingBackend backend;
    dl.replay(backend);
    AURORA_TEST_REQUIRE(backend.entries.size() == 1);
    const DrawCmd &cmd = backend.entries[0].first;
    const rhi::CmdData &data = backend.entries[0].second;
    AURORA_TEST_CHECK_EQ(cmd.kind, CmdKind::BorderGradient);
    AURORA_TEST_REQUIRE(data.colors != nullptr);
    AURORA_TEST_CHECK_EQ(data.colors->size(), static_cast<std::size_t>(2));
    AURORA_TEST_REQUIRE(data.params != nullptr);
    const std::vector<float> &params = *data.params;
    AURORA_TEST_CHECK_EQ(params.size(), static_cast<std::size_t>(5));
    AURORA_TEST_CHECK_NEAR(params[0], 2.0F, 1e-6);
    AURORA_TEST_CHECK_NEAR(params[1], 4.0F, 1e-6);
    AURORA_TEST_CHECK_NEAR(params[2], 90.0F, 1e-6);
    AURORA_TEST_CHECK_NEAR(params[3], 0.0F, 1e-6);
    AURORA_TEST_CHECK_NEAR(params[4], 1.0F, 1e-6);
}

}  // namespace aurora::test_cases::utest_render_effects
