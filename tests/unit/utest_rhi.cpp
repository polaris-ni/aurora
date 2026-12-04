/// 测试类型: unit
/// 目标单元: include/aurora/render/rhi/rhi_backend.h
/// 测试说明: 覆盖 RHI 回放抽象：记录型后端按录制顺序收到同批命令、且变长数据已由 DisplayList 解析为
/// 指针（含负下标 → nullptr 的回退）；SoftwareRhi 逐条转发回 Painter 后帧缓冲与直接绘制逐位一致；
/// 未绑定目标的 submit 为 no-op；bind 可切换目标。SoftwareRhi 头亦在此直接 include（见下）。
/// 另钉能力位降级的可观测面：fake GL 桩下的 `GpuGlRhi` 对未申报效果位的效果命令逐条计入
/// `FrameStats::skipped_cmds`（告警按命令种类去重、不影响其余命令统计、逐帧复位）。

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "aurora/core/color.h"
#include "aurora/core/font.h"
#include "aurora/core/image.h"
#include "aurora/core/transform.h"
#include "aurora/core/types.h"
#include "aurora/render/display_list.h"
#include "aurora/render/painter.h"
#include "aurora/render/rhi/gpu_gl_rhi.h"
#include "aurora/render/rhi/rhi_backend.h"
#include "aurora/render/rhi/software_rhi.h"
#include "framework/aurora_test.h"
#include "support/fake_gl.h"

namespace aurora::test_cases::utest_rhi {

namespace {

using aurora::testing::FakeGl;

[[nodiscard]] auto rect_at(float x, float y, float w, float h) -> Rect {
    return Rect{.origin = Point{.x = x, .y = y}, .size = Size{.width = w, .height = h}};
}

/// @brief 实心矩形命令（与 GPU 后端用例里的 `make_fill` 同形）。
[[nodiscard]] auto make_fill_cmd(Rect bounds, Color color) -> DrawCmd {
    DrawCmd cmd;
    cmd.kind = CmdKind::FillRect;
    cmd.bounds = bounds;
    cmd.color = color;
    return cmd;
}

/// @brief 材质效果命令（参数池留空——降级分支不读参数，命令种类就是契约断言的全部输入）。
[[nodiscard]] auto make_effect_cmd(CmdKind kind) -> DrawCmd {
    DrawCmd cmd;
    cmd.kind = kind;
    cmd.bounds = rect_at(4.0F, 4.0F, 16.0F, 16.0F);
    cmd.color = Color{10, 20, 30, 255};
    cmd.f0 = 1.0F;
    return cmd;
}

/// @brief 记录型后端：把收到的命令与解析后的数据指针存下来供断言。
///
/// 它就是「第二个平级消费者」的最小证据 —— 证明 `DisplayList` 的命令流可以喂给一个**完全不碰
/// `Painter`** 的后端；GPU 后端将来替换的是这里的实现，而不是 `DisplayList`。
class RecordingRhi final : public rhi::RhiBackend {
  public:
    struct Entry {
        CmdKind kind = CmdKind::FillRect;
        Rect bounds{};
        Color color;
        const std::string *text = nullptr;
        const Font *font = nullptr;
        const std::vector<Color> *colors = nullptr;
        const std::vector<float> *stops = nullptr;
        const Image *image = nullptr;
        const Matrix2D *matrix = nullptr;
    };

    [[nodiscard]] auto name() const -> std::string_view override { return "recording"; }

    auto submit(const DrawCmd &cmd, const rhi::CmdData &data) -> void override {
        entries.push_back(Entry{.kind = cmd.kind,
                                .bounds = cmd.bounds,
                                .color = cmd.color,
                                .text = data.text,
                                .font = data.font,
                                .colors = data.colors,
                                .stops = data.stops,
                                .image = data.image,
                                .matrix = data.matrix});
    }

    std::vector<Entry> entries;
};

/// @brief 逐字节比较两块帧缓冲（golden 红线的等价表述：像素输出不许有任何差异）。
[[nodiscard]] auto same_pixels(const Painter &a, const Painter &b) -> bool {
    if (a.width() != b.width() || a.height() != b.height()) {
        return false;
    }
    const auto bytes = static_cast<std::size_t>(a.width()) * static_cast<std::size_t>(a.height()) * 4U;
    const std::uint8_t *pa = a.data();
    const std::uint8_t *pb = b.data();
    if (pa == nullptr || pb == nullptr) {
        return false;
    }
    for (std::size_t i = 0; i < bytes; ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): 逐字节比较两块裸缓冲，下标即字节偏移
        if (pa[i] != pb[i]) {
            return false;
        }
    }
    return true;
}

}  // namespace

AURORA_TEST_CASE(backend_name_identifies_implementation) {
    Painter painter;
    painter.begin(4, 4);
    rhi::SoftwareRhi const software{painter};
    RecordingRhi const recording;
    AURORA_TEST_CHECK_EQ(std::string{software.name()}, std::string{"software"});
    AURORA_TEST_CHECK_EQ(std::string{recording.name()}, std::string{"recording"});
}

AURORA_TEST_CASE(replay_reaches_non_painter_backend_in_recorded_order) {
    // 录制端仍是 Painter（录制是 RecordPattern 的既有能力），但**回放端完全不碰 Painter**。
    Painter recorder;
    recorder.begin(32, 32);
    DisplayList list;
    recorder.record(list);
    recorder.fill_rect(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color::red());
    recorder.draw_text(rect_at(0.0F, 8.0F, 16.0F, 8.0F), std::string{"hi"}, Font{}, Color::black());
    recorder.draw_linear_gradient(rect_at(0.0F, 16.0F, 16.0F, 8.0F), Point{.x = 0.0F, .y = 16.0F},
                                  Point{.x = 16.0F, .y = 16.0F}, {Color::red(), Color::blue()}, {0.0F, 1.0F});
    recorder.stop();

    RecordingRhi sink;
    list.replay(sink);

    AURORA_TEST_REQUIRE(list.cmd_count() == 3U);
    AURORA_TEST_REQUIRE(sink.entries.size() == 3U);
    AURORA_TEST_CHECK_TRUE(sink.entries[0].kind == CmdKind::FillRect);
    AURORA_TEST_CHECK_TRUE(sink.entries[1].kind == CmdKind::DrawText);
    AURORA_TEST_CHECK_TRUE(sink.entries[2].kind == CmdKind::LinearGradient);

    // 变长数据已按池下标解析为指针（后端不必理解池语义）。
    AURORA_TEST_REQUIRE(sink.entries[1].text != nullptr);
    AURORA_TEST_CHECK_EQ(*sink.entries[1].text, std::string{"hi"});
    AURORA_TEST_CHECK_TRUE(sink.entries[1].font != nullptr);
    AURORA_TEST_REQUIRE(sink.entries[2].colors != nullptr);
    AURORA_TEST_CHECK_EQ(sink.entries[2].colors->size(), 2U);
    AURORA_TEST_REQUIRE(sink.entries[2].stops != nullptr);
    AURORA_TEST_CHECK_EQ(sink.entries[2].stops->size(), 2U);
    // 未引用池的命令其数据字段为空指针（回退语义由后端决定）。
    AURORA_TEST_CHECK_TRUE(sink.entries[0].text == nullptr);
    AURORA_TEST_CHECK_TRUE(sink.entries[0].colors == nullptr);
}

AURORA_TEST_CASE(negative_pool_indices_resolve_to_null_pointers) {
    // 手工构造（等价于「录制方未引用任何池」）：负下标必须解析为 nullptr 而非越界访问。
    DisplayList list;
    DrawCmd cmd;
    cmd.kind = CmdKind::FillRect;
    cmd.bounds = rect_at(0.0F, 0.0F, 4.0F, 4.0F);
    cmd.color = Color::green();
    list.push_cmd(cmd);

    RecordingRhi sink;
    list.replay(sink);

    AURORA_TEST_REQUIRE(sink.entries.size() == 1U);
    AURORA_TEST_CHECK_TRUE(sink.entries[0].text == nullptr);
    AURORA_TEST_CHECK_TRUE(sink.entries[0].font == nullptr);
    AURORA_TEST_CHECK_TRUE(sink.entries[0].colors == nullptr);
    AURORA_TEST_CHECK_TRUE(sink.entries[0].stops == nullptr);
    AURORA_TEST_CHECK_TRUE(sink.entries[0].image == nullptr);
    AURORA_TEST_CHECK_TRUE(sink.entries[0].matrix == nullptr);
}

AURORA_TEST_CASE(image_and_matrix_indices_resolve_for_composite) {
    // Composite 命令引用图像 + 变换矩阵两个池：两者都要解析到，且指向池内同一元素。
    DisplayList list;
    DrawCmd cmd;
    cmd.kind = CmdKind::Composite;
    cmd.image_idx = list.add_image(Image{});
    cmd.matrix_idx = list.add_matrix(Matrix2D::from_translate(3.0F, 4.0F));
    cmd.composite_scale = 1.5F;
    list.push_cmd(cmd);

    RecordingRhi sink;
    list.replay(sink);

    AURORA_TEST_REQUIRE(sink.entries.size() == 1U);
    AURORA_TEST_CHECK_TRUE(sink.entries[0].image == &list.image_at(cmd.image_idx));
    AURORA_TEST_CHECK_TRUE(sink.entries[0].matrix == &list.matrix_at(cmd.matrix_idx));
}

AURORA_TEST_CASE(software_rhi_replay_matches_direct_painting_bitwise) {
    // 零行为变化红线：同一批绘制，经 SoftwareRhi 回放与直接调用 Painter 必须逐位一致。
    constexpr int aurora_width = 24;
    constexpr int aurora_height = 24;

    Painter direct;
    direct.begin(aurora_width, aurora_height);
    direct.fill_rect(rect_at(0.0F, 0.0F, 12.0F, 12.0F), Color::red());
    direct.draw_line(Point{.x = 0.0F, .y = 0.0F}, Point{.x = 23.0F, .y = 23.0F}, 1.0F, Color::blue());
    direct.draw_linear_gradient(rect_at(0.0F, 12.0F, 12.0F, 12.0F), Point{.x = 0.0F, .y = 12.0F},
                                Point{.x = 12.0F, .y = 12.0F}, {Color::red(), Color::green()}, {0.0F, 1.0F});

    Painter recorded;
    recorded.begin(aurora_width, aurora_height);
    DisplayList list;
    recorded.record(list);
    recorded.fill_rect(rect_at(0.0F, 0.0F, 12.0F, 12.0F), Color::red());
    recorded.draw_line(Point{.x = 0.0F, .y = 0.0F}, Point{.x = 23.0F, .y = 23.0F}, 1.0F, Color::blue());
    recorded.draw_linear_gradient(rect_at(0.0F, 12.0F, 12.0F, 12.0F), Point{.x = 0.0F, .y = 12.0F},
                                  Point{.x = 12.0F, .y = 12.0F}, {Color::red(), Color::green()}, {0.0F, 1.0F});
    recorded.stop();
    list.replay(recorded);  // 走 replay(Painter&) → SoftwareRhi

    AURORA_TEST_REQUIRE(list.cmd_count() == 3U);
    AURORA_TEST_CHECK_TRUE(same_pixels(direct, recorded));

    // 同一命令流手工喂给 SoftwareRhi：结果同帧（证明 SoftwareRhi 与 replay(Painter&) 同一路径）。
    Painter via_rhi;
    via_rhi.begin(aurora_width, aurora_height);
    rhi::SoftwareRhi software{via_rhi};
    list.replay(software);
    AURORA_TEST_CHECK_TRUE(same_pixels(direct, via_rhi));
}

AURORA_TEST_CASE(unbound_software_rhi_submits_are_noop) {
    rhi::SoftwareRhi software;  // 未绑定
    AURORA_TEST_CHECK_TRUE(software.painter() == nullptr);
    DrawCmd cmd;
    cmd.kind = CmdKind::FillRect;
    cmd.bounds = rect_at(0.0F, 0.0F, 4.0F, 4.0F);
    cmd.color = Color::red();
    const rhi::CmdData data;
    AURORA_TEST_CHECK_NO_THROW(software.submit(cmd, data));
}

AURORA_TEST_CASE(bind_switches_target_painter) {
    Painter first;
    first.begin(4, 4);
    Painter second;
    second.begin(4, 4);

    rhi::SoftwareRhi software{first};
    AURORA_TEST_CHECK_TRUE(software.painter() == &first);
    software.bind(second);
    AURORA_TEST_CHECK_TRUE(software.painter() == &second);

    DrawCmd cmd;
    cmd.kind = CmdKind::FillRect;
    cmd.bounds = rect_at(0.0F, 0.0F, 4.0F, 4.0F);
    cmd.color = Color::red();
    const rhi::CmdData data;
    software.submit(cmd, data);

    AURORA_TEST_CHECK_EQ(static_cast<int>(second.get_pixel(0, 0).r), 255);
    AURORA_TEST_CHECK_EQ(static_cast<int>(first.get_pixel(0, 0).r), 0);  // 旧目标未被写入
}

AURORA_TEST_CASE(replay_empty_list_into_recording_backend_submits_nothing) {
    const DisplayList list;
    RecordingRhi sink;
    list.replay(sink);
    AURORA_TEST_CHECK_TRUE(sink.entries.empty());
}

// 能力位降级的可观测面落在本文件而非 utest_gpu_gl_rhi：钉的是 rhi_backend.h 的
// 「未申报即跳过 + 计数」契约本身（GL 后端是这条契约的最小可无头构造实现，fake GL 桩下即可跑）。
AURORA_TEST_CASE(gpu_effect_cmd_degradation_is_counted_not_silent) {
    FakeGl fake;  // 恒编译进库的 fake GL 驱动桩：无需真实上下文即可装配 GpuGlRhi
    rhi::GpuGlRhi gpu(fake.fn);
    AURORA_TEST_REQUIRE(gpu.valid());

    // 申报口径：GL 报 gpu + backdrop_filter / refraction / color_matrix / noise（专用片元 pass 已兑现）。
    const rhi::RhiCapabilities caps = gpu.backend().capabilities();
    AURORA_TEST_CHECK_TRUE(caps.gpu);
    AURORA_TEST_CHECK_TRUE(caps.backdrop_filter);
    AURORA_TEST_CHECK_TRUE(caps.refraction);
    AURORA_TEST_CHECK_TRUE(caps.color_matrix);
    AURORA_TEST_CHECK_TRUE(caps.noise);

    AURORA_TEST_REQUIRE(gpu.begin_frame(64, 48, 1.0F));
    DisplayList dl;
    dl.push_cmd(make_fill_cmd(rect_at(0.0F, 0.0F, 64.0F, 48.0F), Color{200, 40, 40, 255}));
    dl.push_cmd(make_effect_cmd(CmdKind::BackdropFilter));
    dl.push_cmd(make_effect_cmd(CmdKind::ColorMatrix));
    dl.push_cmd(make_effect_cmd(CmdKind::Noise));
    dl.replay(gpu.backend());
    gpu.end_frame();

    // 逐条计数（非逐种类计数）：三条效果命令 → skipped_cmds=3。其中 ColorMatrix 与 Noise 虽已
    // 申报能力位，但本组命令未携带各自参数池（裸 push_cmd，flt_idx = -1），按不可执行计入降级。
    const auto stats = gpu.stats();
    AURORA_TEST_CHECK_EQ(stats.skipped_cmds, 3U);
    // 其余命令的统计不受影响：单条 fill 仍是 1 批 / 4 顶点。
    AURORA_TEST_CHECK_EQ(stats.draw_calls, 1U);
    AURORA_TEST_CHECK_EQ(stats.vertices, 4U);
    AURORA_TEST_CHECK_EQ(fake.draw_calls, 1);  // 效果命令不产生 GL 绘制

    // 逐帧复位：下一帧无效果命令 → 回到恒零。
    AURORA_TEST_REQUIRE(gpu.begin_frame(64, 48, 1.0F));
    AURORA_TEST_CHECK_EQ(gpu.stats().skipped_cmds, 0U);
    DisplayList frame2;
    frame2.push_cmd(make_fill_cmd(rect_at(0.0F, 0.0F, 8.0F, 8.0F), Color{40, 200, 40, 255}));
    frame2.replay(gpu.backend());
    gpu.end_frame();
    AURORA_TEST_CHECK_EQ(gpu.stats().skipped_cmds, 0U);
}

AURORA_TEST_CASE(gpu_color_matrix_effect_is_consumed_not_skipped) {
    // 颜色矩阵实路径：带完整 20 元素参数池的 ColorMatrix 命令不进入降级分支，而是
    // resolve 已绘内容后以专用片元 pass 回写（每帧多一次效果 quad 绘制）。
    FakeGl fake;
    rhi::GpuGlRhi gpu(fake.fn);
    AURORA_TEST_REQUIRE(gpu.valid());
    AURORA_TEST_CHECK_TRUE(gpu.backend().capabilities().color_matrix);

    AURORA_TEST_REQUIRE(gpu.begin_frame(64, 48, 1.0F));
    DisplayList dl;
    dl.push_cmd(make_fill_cmd(rect_at(0.0F, 0.0F, 64.0F, 48.0F), Color{200, 40, 40, 255}));
    DrawCmd cm;
    cm.kind = CmdKind::ColorMatrix;
    cm.bounds = rect_at(4.0F, 4.0F, 24.0F, 24.0F);
    cm.f0 = 1.0F;
    const ColorMatrix gray = ColorMatrix::saturation(0.0F);
    cm.flt_idx = dl.add_floats(std::vector<float>(gray.m.begin(), gray.m.end()));
    dl.push_cmd(cm);
    dl.replay(gpu.backend());
    gpu.end_frame();

    const auto stats = gpu.stats();
    AURORA_TEST_CHECK_EQ(stats.skipped_cmds, 0U);
    AURORA_TEST_CHECK_EQ(stats.draw_calls, 2U);  // 单条 fill 批 + 颜色矩阵效果 quad
    AURORA_TEST_CHECK_EQ(fake.draw_calls, 2);
}

AURORA_TEST_CASE(gpu_backdrop_filter_effect_is_consumed_not_skipped) {
    // 背景滤镜实路径：带 7 元素参数池的 BackdropFilter 命令不进入降级分支；模糊半径 > 0
    // 时走「水平 box blur → 垂直合成」两遍，故每帧多两次效果 quad 绘制。
    FakeGl fake;
    rhi::GpuGlRhi gpu(fake.fn);
    AURORA_TEST_REQUIRE(gpu.valid());
    AURORA_TEST_CHECK_TRUE(gpu.backend().capabilities().backdrop_filter);

    AURORA_TEST_REQUIRE(gpu.begin_frame(64, 48, 1.0F));
    DisplayList dl;
    dl.push_cmd(make_fill_cmd(rect_at(0.0F, 0.0F, 64.0F, 48.0F), Color{180, 120, 90, 255}));
    DrawCmd cm;
    cm.kind = CmdKind::BackdropFilter;
    cm.bounds = rect_at(8.0F, 8.0F, 32.0F, 24.0F);
    cm.color = Color{255, 220, 160, 255};
    cm.blend_mode = BlendMode::Overlay;
    cm.flt_idx = dl.add_floats(std::vector<float>{2.0F, 0.0F, 0.0F, 1.0F, 0.5F, 6.0F, 1.0F});
    dl.push_cmd(cm);
    dl.replay(gpu.backend());
    gpu.end_frame();

    const auto stats = gpu.stats();
    AURORA_TEST_CHECK_EQ(stats.skipped_cmds, 0U);
    AURORA_TEST_CHECK_EQ(stats.draw_calls, 3U);  // 单条 fill 批 + 水平遍 + 合成遍
    AURORA_TEST_CHECK_EQ(fake.draw_calls, 3);
}

AURORA_TEST_CASE(gpu_noise_effect_is_consumed_not_skipped) {
    // 噪声实路径：带 [intensity, cell_size, seed] 参数池的 Noise 命令不进入降级分支。
    FakeGl fake;
    rhi::GpuGlRhi gpu(fake.fn);
    AURORA_TEST_REQUIRE(gpu.valid());
    AURORA_TEST_CHECK_TRUE(gpu.backend().capabilities().noise);

    AURORA_TEST_REQUIRE(gpu.begin_frame(64, 48, 1.0F));
    DisplayList dl;
    dl.push_cmd(make_fill_cmd(rect_at(0.0F, 0.0F, 64.0F, 48.0F), Color{180, 150, 120, 255}));
    DrawCmd cm;
    cm.kind = CmdKind::Noise;
    cm.bounds = rect_at(8.0F, 8.0F, 32.0F, 24.0F);
    cm.blend_mode = BlendMode::Overlay;
    cm.flt_idx = dl.add_floats(std::vector<float>{1.0F, 1.0F, 1234.0F});
    dl.push_cmd(cm);
    dl.replay(gpu.backend());
    gpu.end_frame();

    const auto stats = gpu.stats();
    AURORA_TEST_CHECK_EQ(stats.skipped_cmds, 0U);
    AURORA_TEST_CHECK_EQ(stats.draw_calls, 2U);
    AURORA_TEST_CHECK_EQ(fake.draw_calls, 2);
}

AURORA_TEST_CASE(gpu_refraction_effect_is_consumed_not_skipped) {
    // 折射实路径：带 [corner_radius, edge_width, strength, chromatic_shift, respect_shape] 参数池
    // 的 Refraction 命令不进入降级分支，而是 resolve 后以专用片元 pass 回写（每帧多一次效果 quad）。
    FakeGl fake;
    rhi::GpuGlRhi gpu(fake.fn);
    AURORA_TEST_REQUIRE(gpu.valid());
    AURORA_TEST_CHECK_TRUE(gpu.backend().capabilities().refraction);

    AURORA_TEST_REQUIRE(gpu.begin_frame(64, 48, 1.0F));
    DisplayList dl;
    dl.push_cmd(make_fill_cmd(rect_at(0.0F, 0.0F, 64.0F, 48.0F), Color{200, 40, 40, 255}));
    DrawCmd cm;
    cm.kind = CmdKind::Refraction;
    cm.bounds = rect_at(4.0F, 4.0F, 32.0F, 24.0F);
    cm.flt_idx = dl.add_floats(std::vector<float>{6.0F, 8.0F, 5.0F, 1.0F, 1.0F});
    dl.push_cmd(cm);
    dl.replay(gpu.backend());
    gpu.end_frame();

    const auto stats = gpu.stats();
    AURORA_TEST_CHECK_EQ(stats.skipped_cmds, 0U);
    AURORA_TEST_CHECK_EQ(stats.draw_calls, 2U);  // 单条 fill 批 + 折射效果 quad
    AURORA_TEST_CHECK_EQ(fake.draw_calls, 2);
}

AURORA_TEST_CASE(gpu_geometry_effects_are_consumed_not_skipped) {
    // 几何效果族实路径：形状阴影 / 渐变描边 / 椭圆填充 / 椭圆描边均携带合法参数，
    // 不进入降级分支；四者分属不同 Pipeline 或不同 uniform，各自切一次批。
    FakeGl fake;
    rhi::GpuGlRhi gpu(fake.fn);
    AURORA_TEST_REQUIRE(gpu.valid());

    AURORA_TEST_REQUIRE(gpu.begin_frame(64, 64, 1.0F));
    DisplayList dl;
    dl.push_cmd(make_fill_cmd(rect_at(0.0F, 0.0F, 64.0F, 64.0F), Color{200, 40, 40, 255}));

    DrawCmd shadow;
    shadow.kind = CmdKind::ShadowSDF;
    shadow.bounds = rect_at(8.0F, 8.0F, 20.0F, 16.0F);
    shadow.color = Color{0, 0, 0, 160};
    shadow.flt_idx = dl.add_floats(std::vector<float>{2.0F, 2.0F, 4.0F, 1.0F, 5.0F, 0.0F});
    dl.push_cmd(shadow);

    DrawCmd border;
    border.kind = CmdKind::BorderGradient;
    border.bounds = rect_at(4.0F, 4.0F, 56.0F, 20.0F);
    border.color = Color{255, 255, 255, 255};
    border.col_idx = dl.add_colors(std::vector<Color>{Color{255, 90, 40, 255}, Color{40, 90, 255, 255}});
    border.flt_idx = dl.add_floats(std::vector<float>{3.0F, 8.0F, 0.0F, 0.0F, 1.0F});
    dl.push_cmd(border);

    DrawCmd ellipse;
    ellipse.kind = CmdKind::Ellipse;
    ellipse.bounds = rect_at(8.0F, 30.0F, 24.0F, 20.0F);
    ellipse.color = Color{60, 120, 220, 255};
    dl.push_cmd(ellipse);

    DrawCmd stroke;
    stroke.kind = CmdKind::EllipseStroke;
    stroke.bounds = rect_at(36.0F, 30.0F, 24.0F, 20.0F);
    stroke.color = Color{30, 30, 120, 255};
    stroke.f0 = 3.0F;
    dl.push_cmd(stroke);

    dl.replay(gpu.backend());
    gpu.end_frame();

    const auto stats = gpu.stats();
    AURORA_TEST_CHECK_EQ(stats.skipped_cmds, 0U);
    AURORA_TEST_CHECK_EQ(stats.draw_calls, 5U);  // fill 批 + 四次几何效果批
    AURORA_TEST_CHECK_EQ(fake.draw_calls, 5);
}

}  // namespace aurora::test_cases::utest_rhi
