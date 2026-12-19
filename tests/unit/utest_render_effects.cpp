/// 测试类型: unit
/// 目标单元: include/aurora/render/effects.h + include/aurora/render/painter.h（材质效果契约与像素路径）
/// 测试说明: 覆盖颜色矩阵的确定性与逐位不变口径（identity / 强度 / 灰度 / 夹取）、七枚效果原语的
/// 像素落地（退化档与既有原语逐位等价、形状内外判据、参数为零时不变、确定性种子）、效果命令的
/// 录制回放一致性（参数池布局 + 双端同源）、软件后端效果能力位与 Modifier 效果工厂的 PaintKind
/// 鉴别，以及一张效果族像素 golden 基线（material_effect_primitives.png）

#include <algorithm>
#include <cmath>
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
#include "framework/golden.h"
#include "support/gpu_golden_scenes.h"

namespace aurora::test_cases::utest_render_effects {

namespace golden = aurora::testing::golden;

namespace {

/// @brief 以左上角 + 尺寸构造矩形（逻辑 dp），替代逐处展开聚合初始化。
/// @param x 左边界。
/// @param y 上边界。
/// @param w 宽。
/// @param h 高。
/// @return 对应矩形。
auto rect_at(float x, float y, float w, float h) -> Rect {
    return Rect{.origin = Point{.x = x, .y = y}, .size = Size{.width = w, .height = h}};
}

/// @brief 整盒区域（测试内高频形态）。
/// @param side 边长（逻辑 dp）。
/// @return 覆盖 (0,0) 起边长 side 的矩形。
auto box_of(float side) -> Rect { return rect_at(0.0F, 0.0F, side, side); }

/// @brief 效果场景：七枚效果原语各调一次，参数固定（直绘与回放两条路径共用）。
/// @param p 目标画布（已铺好底图）。
auto apply_effect_scene(Painter &p) -> void {
    BackdropFilterSpec backdrop;
    backdrop.blur_radius = 4.0F;
    backdrop.adjust = ColorAdjust{.saturation = 0.3F, .brightness = 0.1F, .contrast = 1.1F};
    backdrop.tint = Color{255, 120, 40, 255};
    backdrop.tint_strength = 0.4F;
    backdrop.corner_radius = 5.0F;
    RefractionSpec refraction;
    refraction.corner_radius = 4.0F;
    refraction.strength = 5.0F;
    refraction.edge_width = 7.0F;
    refraction.chromatic_shift = 1.0F;
    ShadowSpec shadow;
    shadow.offset_y = 2.0F;
    shadow.blur = 4.0F;
    shadow.spread = 1.5F;
    shadow.corner_radius = 4.0F;
    BorderSpec border;
    border.width = 2.0F;
    border.radius = 4.0F;
    border.colors = {Color::red(), Color::blue()};
    border.stops = {0.0F, 1.0F};
    border.angle_deg = 90.0F;
    NoiseSpec noise;
    noise.intensity = 0.5F;
    noise.cell_size = 3.0F;
    noise.seed = 4242;
    p.backdrop_filter_region(box_of(24.0F), backdrop);
    p.refract_region(box_of(24.0F), refraction);
    p.draw_shadow(rect_at(2.0F, 2.0F, 10.0F, 8.0F), shadow);
    p.draw_rounded_border(box_of(24.0F), border);
    p.noise_region(box_of(24.0F), noise);
    p.fill_ellipse(rect_at(4.0F, 14.0F, 10.0F, 6.0F), Color{20, 200, 120, 220});
    p.stroke_ellipse(rect_at(14.0F, 4.0F, 8.0F, 12.0F), 2.0F, Color{200, 20, 200, 255});
}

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

AURORA_TEST_CASE(backdrop_filter_rect_matches_blur_then_matrix_then_blend) {
    // 退化档逐位等价：corner_radius = 0 时，背景滤镜 = 「区域模糊 → 颜色矩阵 → 模式染色」串联。
    // 这条判据同时钉住三段算术与既有区域原语同源（任一改动公式都会转红）。
    const Rect box = rect_at(0.0F, 0.0F, 24.0F, 24.0F);
    const Color tint{200, 40, 40, 255};
    Painter chained;
    chained.begin(24, 24);
    fill_pattern(chained);
    chained.blur_region(box, 4.0F);
    chained.color_matrix_region(box, ColorMatrix::saturation(0.0F));
    chained.blend_region(box, BlendMode::Overlay, tint, 0.6F);

    BackdropFilterSpec spec;
    spec.blur_radius = 4.0F;
    spec.adjust = ColorAdjust{.saturation = 0.0F, .brightness = 0.0F, .contrast = 1.0F};
    spec.tint = tint;
    spec.tint_strength = 0.6F;
    spec.tint_mode = BlendMode::Overlay;
    spec.corner_radius = 0.0F;
    Painter fused;
    fused.begin(24, 24);
    fill_pattern(fused);
    fused.backdrop_filter_region(box, spec);
    AURORA_TEST_CHECK(buffers_equal(chained, fused));
}

AURORA_TEST_CASE(backdrop_filter_rounded_shape_leaves_exterior_untouched) {
    // 形状档：覆盖度为 0 的角落像素必须逐位退回效果前（「形状外不写、不多采」）。
    const Rect box = rect_at(0.0F, 0.0F, 24.0F, 24.0F);
    BackdropFilterSpec spec;
    spec.blur_radius = 6.0F;
    spec.tint = Color{0, 120, 255, 255};
    spec.tint_strength = 1.0F;
    spec.corner_radius = 6.0F;
    Painter before;
    before.begin(24, 24);
    fill_pattern(before);
    Painter p = before;
    p.backdrop_filter_region(box, spec);
    // 左上角落在圆角之外（距圆弧 > 0.5px），四通道均不得改变。
    const Color corner = Color{static_cast<std::uint8_t>(0), static_cast<std::uint8_t>(0), static_cast<std::uint8_t>(0),
                               static_cast<std::uint8_t>(255)};
    AURORA_TEST_CHECK_EQ(p.get_pixel(0, 0).r, before.get_pixel(0, 0).r);
    AURORA_TEST_CHECK_EQ(p.get_pixel(0, 0).g, before.get_pixel(0, 0).g);
    AURORA_TEST_CHECK_EQ(p.get_pixel(0, 0).b, before.get_pixel(0, 0).b);
    AURORA_TEST_CHECK_EQ(p.get_pixel(1, 1).b, before.get_pixel(1, 1).b);
    // 形状中心在满强度染色下必然改变（否则整条链路是空转）。
    const Color mid = p.get_pixel(12, 12);
    AURORA_TEST_CHECK(mid.b != before.get_pixel(12, 12).b || mid.r != before.get_pixel(12, 12).r);
    AURORA_TEST_CHECK_NE(corner.b, mid.b);
}

AURORA_TEST_CASE(refract_zero_strength_is_bitwise_noop) {
    const Rect box = rect_at(0.0F, 0.0F, 16.0F, 16.0F);
    Painter p;
    p.begin(16, 16);
    fill_pattern(p);
    Painter expected = p;
    RefractionSpec spec;
    spec.strength = 0.0F;
    spec.edge_width = 6.0F;
    p.refract_region(box, spec);
    AURORA_TEST_CHECK(buffers_equal(p, expected));
}

AURORA_TEST_CASE(refract_shifts_boundary_toward_center_only) {
    // 左半白 / 右半黑的硬边界：边界列被朝盒心方向拉出一段灰阶，深处的低位移列保持纯白。
    const Rect box = rect_at(0.0F, 0.0F, 16.0F, 16.0F);
    Painter p;
    p.begin(16, 16);
    p.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 16.0F), Color{255, 255, 255, 255});
    p.fill_rect(rect_at(8.0F, 0.0F, 8.0F, 16.0F), Color{0, 0, 0, 255});
    Painter before = p;
    RefractionSpec spec;
    spec.strength = 3.0F;
    spec.edge_width = 8.0F;
    spec.respect_shape = false;  // 矩形档：整盒生效
    p.refract_region(box, spec);
    // 边界列 x=7：位移后取到 x≈7.375 → 白黑之间，红通道必然下降。
    AURORA_TEST_CHECK(p.get_pixel(7, 8).r < before.get_pixel(7, 8).r);
    // 距边界 4px 处位移只剩一半（约 1.5px），取样点仍在纯白段内 → 逐位不变。
    AURORA_TEST_CHECK_EQ(p.get_pixel(4, 8).r, before.get_pixel(4, 8).r);
    // 折射不改变 alpha 通道的不透明性。
    AURORA_TEST_CHECK_EQ(p.get_pixel(7, 8).a, 255);
}

AURORA_TEST_CASE(shadow_spec_degenerate_matches_rect_shadow) {
    // 退化档（直角、无 spread、外阴影）与既有矩形阴影逐位一致：新原语不得改变既有画面。
    const Rect shape = rect_at(3.0F, 4.0F, 12.0F, 9.0F);
    Painter legacy;
    legacy.begin(24, 24);
    legacy.fill_rect(rect_at(0.0F, 0.0F, 24.0F, 24.0F), Color{255, 255, 255, 255});
    legacy.draw_shadow(shape, 2.0F, 3.0F, 5.0F, Color{10, 20, 30, 180});
    Painter spec;
    spec.begin(24, 24);
    spec.fill_rect(rect_at(0.0F, 0.0F, 24.0F, 24.0F), Color{255, 255, 255, 255});
    ShadowSpec shadow;
    shadow.offset_x = 2.0F;
    shadow.offset_y = 3.0F;
    shadow.blur = 5.0F;
    shadow.color = Color{10, 20, 30, 180};
    spec.draw_shadow(shape, shadow);
    AURORA_TEST_CHECK(buffers_equal(legacy, spec));
    // 阴影确实画出来了（否则两两相等只是空转）。
    AURORA_TEST_CHECK(spec.get_pixel(20, 16).b > 0);
}

AURORA_TEST_CASE(inner_shadow_darkens_inside_edge_only) {
    // 内阴影：仅形状内侧受影，越深入越淡；形状外与深内部逐位不变。
    const Rect shape = rect_at(2.0F, 2.0F, 16.0F, 16.0F);
    Painter p;
    p.begin(20, 20);
    p.fill_rect(rect_at(0.0F, 0.0F, 20.0F, 20.0F), Color{255, 255, 255, 255});
    Painter before = p;
    ShadowSpec shadow;
    shadow.offset_x = 0.0F;
    shadow.offset_y = 0.0F;
    shadow.blur = 4.0F;
    shadow.inner = true;
    shadow.color = Color{0, 0, 0, 200};
    p.draw_shadow(shape, shadow);
    AURORA_TEST_CHECK(p.get_pixel(3, 10).b < before.get_pixel(3, 10).b);  // 内侧 1px：变暗
    AURORA_TEST_CHECK_EQ(p.get_pixel(10, 10).b, before.get_pixel(10, 10).b);  // 深度 8 > 模糊半径：不变
    AURORA_TEST_CHECK_EQ(p.get_pixel(1, 10).b, before.get_pixel(1, 10).b);  // 形状外：不写
}

AURORA_TEST_CASE(border_spec_solid_and_invalid_gradient_fall_back_to_legacy) {
    // 纯色档与「色标 / 停靠长度不等」的非法渐变档，均须与既有单色描边逐位一致。
    const Rect shape = rect_at(1.0F, 1.0F, 14.0F, 10.0F);
    auto paint_legacy = [&](Painter &p) {
        p.begin(16, 16);
        p.fill_rect(rect_at(0.0F, 0.0F, 16.0F, 16.0F), Color{255, 255, 255, 255});
        p.draw_rounded_border(shape, 3.0F, 2.0F, Color{10, 120, 200, 255});
    };
    Painter legacy;
    paint_legacy(legacy);
    Painter solid;
    solid.begin(16, 16);
    solid.fill_rect(rect_at(0.0F, 0.0F, 16.0F, 16.0F), Color{255, 255, 255, 255});
    BorderSpec border;
    border.width = 2.0F;
    border.radius = 3.0F;
    border.color = Color{10, 120, 200, 255};
    solid.draw_rounded_border(shape, border);
    AURORA_TEST_CHECK(buffers_equal(legacy, solid));

    Painter broken;
    broken.begin(16, 16);
    broken.fill_rect(rect_at(0.0F, 0.0F, 16.0F, 16.0F), Color{255, 255, 255, 255});
    BorderSpec mismatched;
    mismatched.width = 2.0F;
    mismatched.radius = 3.0F;
    mismatched.color = Color{10, 120, 200, 255};
    mismatched.colors = {Color::red(), Color::blue()};
    mismatched.stops = {0.0F};  // 长度不等：不得猜意图，回落纯色档
    broken.draw_rounded_border(shape, mismatched);
    AURORA_TEST_CHECK(buffers_equal(legacy, broken));
}

AURORA_TEST_CASE(border_gradient_interpolates_along_angle) {
    // 渐变档：水平轴（0°）下环的左缘偏起始色、右缘偏终止色；中线介于两者之间。
    const Rect shape = rect_at(0.0F, 0.0F, 20.0F, 20.0F);
    Painter p;
    p.begin(20, 20);
    p.fill_rect(rect_at(0.0F, 0.0F, 20.0F, 20.0F), Color{255, 255, 255, 255});
    BorderSpec border;
    border.width = 3.0F;
    border.radius = 0.0F;
    border.colors = {Color{255, 0, 0, 255}, Color{0, 0, 255, 255}};
    border.stops = {0.0F, 1.0F};
    border.angle_deg = 0.0F;
    p.draw_rounded_border(shape, border);
    const Color left = p.get_pixel(1, 10);
    const Color right = p.get_pixel(18, 10);
    AURORA_TEST_CHECK(left.r > left.b);
    AURORA_TEST_CHECK(right.b > right.r);
    // 渐变描边确有像素落地（非空转）：中心区域仍是底色。
    AURORA_TEST_CHECK_EQ(p.get_pixel(10, 10).r, 255);
}

AURORA_TEST_CASE(noise_zero_intensity_is_bitwise_noop) {
    const Rect box = rect_at(0.0F, 0.0F, 16.0F, 16.0F);
    Painter p;
    p.begin(16, 16);
    fill_pattern(p);
    Painter expected = p;
    NoiseSpec noise;
    noise.intensity = 0.0F;
    noise.seed = 7;
    p.noise_region(box, noise);
    AURORA_TEST_CHECK(buffers_equal(p, expected));
}

AURORA_TEST_CASE(noise_is_deterministic_and_seed_sensitive) {
    const Rect box = rect_at(0.0F, 0.0F, 16.0F, 16.0F);
    NoiseSpec a;
    a.intensity = 1.0F;
    a.mode = BlendMode::Normal;  // Normal 档：像素等于噪声灰度本身，可作正交判据
    a.seed = 42;
    Painter first;
    first.begin(16, 16);
    fill_pattern(first);
    first.noise_region(box, a);
    Painter second;
    second.begin(16, 16);
    fill_pattern(second);
    second.noise_region(box, a);
    AURORA_TEST_CHECK(buffers_equal(first, second));
    // 满强度 Normal 下三通道相等（灰度颗粒），且并非全同值（确有颗粒分布）。
    const Color sample = first.get_pixel(5, 6);
    AURORA_TEST_CHECK_EQ(sample.r, sample.g);
    AURORA_TEST_CHECK_EQ(sample.g, sample.b);
    AURORA_TEST_CHECK_NE(first.get_pixel(5, 6).r, first.get_pixel(12, 3).r);

    NoiseSpec b = a;
    b.seed = 43;
    Painter other;
    other.begin(16, 16);
    fill_pattern(other);
    other.noise_region(box, b);
    AURORA_TEST_CHECK(!buffers_equal(first, other));
}

AURORA_TEST_CASE(noise_cell_size_groups_pixels_into_blocks) {
    // 胞元档：同一 cell_size × cell_size 块内取值相同，跨块不同。
    const Rect box = rect_at(0.0F, 0.0F, 16.0F, 16.0F);
    Painter p;
    p.begin(16, 16);
    fill_pattern(p);
    NoiseSpec spec;
    spec.intensity = 1.0F;
    spec.mode = BlendMode::Normal;
    spec.cell_size = 4.0F;
    spec.seed = 11;
    p.noise_region(box, spec);
    for (int y = 8; y < 12; ++y) {
        for (int x = 8; x < 12; ++x) {
            AURORA_TEST_CHECK_EQ(p.get_pixel(x, y).r, p.get_pixel(8, 8).r);
        }
    }
    AURORA_TEST_CHECK_NE(p.get_pixel(9, 9).r, p.get_pixel(13, 9).r);
}

AURORA_TEST_CASE(fill_ellipse_matches_circle_distance_field) {
    // 自建正交基准（本原语无既有 golden）：正圆内 |dist − r| 的两侧判据。
    // 直径 21 → rx = ry = 10.5、圆心 (10.5, 10.5)；覆盖度 saturate(0.5 − (dist − r))。
    Painter p;
    p.begin(21, 21);
    p.fill_ellipse(rect_at(0.0F, 0.0F, 21.0F, 21.0F), Color{0, 0, 0, 255});
    const float cx = 10.5F;
    const float cy = 10.5F;
    const float r = 10.5F;
    for (int y = 0; y < 21; ++y) {
        for (int x = 0; x < 21; ++x) {
            const float dx = static_cast<float>(x) + 0.5F - cx;
            const float dy = static_cast<float>(y) + 0.5F - cy;
            const float dist = std::sqrt((dx * dx) + (dy * dy));
            const auto alpha = static_cast<std::uint8_t>(p.get_pixel(x, y).a);
            if (dist <= (r - 0.6F)) {
                AURORA_TEST_CHECK_EQ(alpha, 255);
            } else if (dist >= (r + 0.6F)) {
                AURORA_TEST_CHECK_EQ(alpha, 0);
            }
        }
    }
    // 中心必实、四角必空（判据非空转）。
    AURORA_TEST_CHECK_EQ(p.get_pixel(10, 10).a, 255);
    AURORA_TEST_CHECK_EQ(p.get_pixel(0, 0).a, 0);
}

AURORA_TEST_CASE(stroke_ellipse_rings_only_the_boundary_band) {
    // 环带档：|dist − r| ≤ t/2 − 0.5 全实、≥ t/2 + 0.5 全空（t = 4 → 半宽 2）。
    Painter p;
    p.begin(21, 21);
    p.stroke_ellipse(rect_at(0.0F, 0.0F, 21.0F, 21.0F), 4.0F, Color{0, 0, 0, 255});
    const float cx = 10.5F;
    const float cy = 10.5F;
    const float r = 10.5F;
    for (int y = 0; y < 21; ++y) {
        for (int x = 0; x < 21; ++x) {
            const float dx = static_cast<float>(x) + 0.5F - cx;
            const float dy = static_cast<float>(y) + 0.5F - cy;
            const float off = std::fabs(std::sqrt((dx * dx) + (dy * dy)) - r);
            const auto alpha = static_cast<std::uint8_t>(p.get_pixel(x, y).a);
            if (off <= 1.4F) {
                AURORA_TEST_CHECK_EQ(alpha, 255);
            } else if (off >= 2.6F) {
                AURORA_TEST_CHECK_EQ(alpha, 0);
            }
        }
    }
    AURORA_TEST_CHECK_EQ(p.get_pixel(10, 10).a, 0);  // 环心为空（距周线 10 > 半宽 + 阈值）
    AURORA_TEST_CHECK_EQ(p.get_pixel(3, 10).a, 0);  // 环带外缘为空（距周线 3.5 > 半宽 + 阈值）
}

AURORA_TEST_CASE(effect_commands_record_replay_bitwise_identical) {
    // 双端同源：七枚效果命令经「录制 → replay(Painter)」与直绘逐位一致（SoftwareRhi 同路径）。
    Painter direct;
    direct.begin(24, 24);
    fill_pattern(direct);
    apply_effect_scene(direct);

    DisplayList dl;
    Painter source;
    source.begin(24, 24);
    fill_pattern(source);
    source.record(dl);
    apply_effect_scene(source);
    source.stop();
    AURORA_TEST_CHECK_EQ(dl.cmd_count(), static_cast<std::size_t>(7));

    Painter replayed;
    replayed.begin(24, 24);
    fill_pattern(replayed);
    dl.replay(replayed);
    AURORA_TEST_CHECK(buffers_equal(direct, replayed));

    Painter rhi_replayed;
    rhi_replayed.begin(24, 24);
    fill_pattern(rhi_replayed);
    rhi::SoftwareRhi backend(rhi_replayed);
    dl.replay(backend);
    AURORA_TEST_CHECK(buffers_equal(direct, rhi_replayed));
}

AURORA_TEST_CASE(golden_material_effect_primitives_match_baseline) {
    // 效果族像素 golden：一张画布上按序叠折射 / 背景滤镜 / 形状阴影 / 渐变描边 / 噪声 / 椭圆。
    // 全部为几何与区域算术，不涉字体，跨机逐位可比。
    Painter p;
    p.begin(64, 64);
    p.fill_rect(rect_at(0.0F, 0.0F, 64.0F, 64.0F), Color{235, 235, 240, 255});
    p.fill_rect(rect_at(6.0F, 6.0F, 20.0F, 20.0F), Color{220, 60, 60, 255});
    p.fill_rect(rect_at(10.0F, 10.0F, 24.0F, 16.0F), Color{60, 120, 220, 255});
    p.fill_rect(rect_at(34.0F, 8.0F, 22.0F, 22.0F), Color{70, 180, 90, 255});
    ShadowSpec shadow;
    shadow.offset_y = 3.0F;
    shadow.blur = 6.0F;
    shadow.spread = 1.0F;
    shadow.corner_radius = 5.0F;
    shadow.color = Color{0, 0, 0, 140};
    p.draw_shadow(rect_at(34.0F, 40.0F, 22.0F, 16.0F), shadow);
    p.draw_shadow(rect_at(6.0F, 40.0F, 20.0F, 16.0F), shadow);
    BackdropFilterSpec backdrop;
    backdrop.blur_radius = 4.0F;
    backdrop.adjust = ColorAdjust{.saturation = 0.4F, .brightness = 0.1F, .contrast = 1.2F};
    backdrop.tint = Color{255, 255, 255, 255};
    backdrop.tint_strength = 0.35F;
    backdrop.corner_radius = 8.0F;
    p.backdrop_filter_region(rect_at(4.0F, 4.0F, 26.0F, 26.0F), backdrop);
    RefractionSpec refraction;
    refraction.corner_radius = 6.0F;
    refraction.edge_width = 10.0F;
    refraction.strength = 6.0F;
    refraction.chromatic_shift = 1.5F;
    p.refract_region(rect_at(32.0F, 4.0F, 26.0F, 26.0F), refraction);
    BorderSpec border;
    border.width = 2.0F;
    border.radius = 8.0F;
    border.colors = {Color{255, 210, 40, 255}, Color{40, 60, 255, 255}};
    border.stops = {0.0F, 1.0F};
    border.angle_deg = 45.0F;
    p.draw_rounded_border(rect_at(4.0F, 4.0F, 26.0F, 26.0F), border);
    ShadowSpec inner;
    inner.blur = 5.0F;
    inner.corner_radius = 6.0F;
    inner.inner = true;
    inner.color = Color{0, 0, 40, 180};
    p.draw_shadow(rect_at(32.0F, 4.0F, 26.0F, 26.0F), inner);
    NoiseSpec noise;
    noise.intensity = 0.25F;
    noise.cell_size = 2.0F;
    noise.seed = 2026;
    p.noise_region(rect_at(4.0F, 34.0F, 26.0F, 26.0F), noise);
    p.fill_ellipse(rect_at(6.0F, 36.0F, 22.0F, 12.0F), Color{250, 160, 40, 200});
    p.stroke_ellipse(rect_at(34.0F, 38.0F, 22.0F, 20.0F), 3.0F, Color{20, 20, 120, 255});
    golden::compare_or_update_painter("material_effect_primitives", p);
}

AURORA_TEST_CASE(golden_color_matrix_matches_baseline) {
    // 颜色矩阵像素 golden（GPU 容差层共用的软件 SSOT）：三段区域分别是全强度去饱和、
    // 半强度过饱和、亮度偏移，覆盖矩阵乘加 + 强度插值两条公式。
    Painter p;
    p.begin(64, 64);
    testing::gpu_golden::draw_color_matrix(p);
    golden::compare_or_update_painter("material_color_matrix", p);
}

AURORA_TEST_CASE(golden_noise_matches_baseline) {
    // 噪声像素 golden（GPU 容差层共用的软件 SSOT）：全强度逐像素 Overlay + 半强度 3dp 胞元
    // Screen，覆盖整数混淆、8 种混合算式与向零截断插值。
    Painter p;
    p.begin(64, 64);
    testing::gpu_golden::draw_noise(p);
    golden::compare_or_update_painter("material_noise", p);
}

AURORA_TEST_CASE(golden_backdrop_filter_matches_baseline) {
    // 背景滤镜像素 golden（GPU 容差层共用的软件 SSOT）：矩形模糊 + 圆角形状档的
    // 模糊/快照还原/去饱和/染色四段合成同源口径。
    Painter p;
    p.begin(64, 64);
    testing::gpu_golden::draw_backdrop_filter(p);
    golden::compare_or_update_painter("material_backdrop_filter", p);
}

AURORA_TEST_CASE(golden_refraction_matches_baseline) {
    // 折射像素 golden（GPU 容差层共用的软件 SSOT）：矩形档无色散 + 圆角形状档色散，
    // 覆盖形状覆盖度、朝盒心双线性重采样与 R/B 分通道位移三条公式。
    Painter p;
    p.begin(64, 64);
    testing::gpu_golden::draw_refraction(p);
    golden::compare_or_update_painter("material_refraction", p);
}

AURORA_TEST_CASE(golden_shadow_sdf_matches_baseline) {
    // 形状阴影像素 golden（GPU 容差层共用的软件 SSOT）：软外阴影 + 内阴影 + 硬边阴影，
    // 覆盖圆角盒 SDF、模糊线性衰减与 spread 外扩三条公式。
    Painter p;
    p.begin(64, 64);
    testing::gpu_golden::draw_shadow_sdf(p);
    golden::compare_or_update_painter("material_shadow_sdf", p);
}

AURORA_TEST_CASE(golden_border_gradient_matches_baseline) {
    // 渐变描边像素 golden（GPU 容差层共用的软件 SSOT）：水平双色档 + 垂直三色档，
    // 覆盖投影轴取色与环带覆盖度。
    Painter p;
    p.begin(64, 64);
    testing::gpu_golden::draw_border_gradient(p);
    golden::compare_or_update_painter("material_border_gradient", p);
}

AURORA_TEST_CASE(golden_ellipse_matches_baseline) {
    // 椭圆像素 golden（GPU 容差层共用的软件 SSOT）：实心 / 半透明实心 / 环带描边，
    // 覆盖归一化半径 SDF 覆盖度与环带羽化。
    Painter p;
    p.begin(64, 64);
    testing::gpu_golden::draw_ellipse(p);
    golden::compare_or_update_painter("material_ellipse", p);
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
