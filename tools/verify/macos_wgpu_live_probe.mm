// tools/verify/macos_wgpu_live_probe.mm — macOS + wgpu GPU 栅格真机探针（非 CTest）。
//
// 覆盖：AURORA_BACKEND_GPU_WGPU + AURORA_BACKEND_MACOS 构建下的 macOS 宿主路径——
// WgpuMacOSSurface 宿主窗口与 WgpuRhi（离屏直驱）在真实 AppKit / Metal 上的接线。
//
// 自动段（无需人工）：
//   1. 宿主装配：create_window(MacOSOptions)+GpuWgpu 真实开窗；surface 动态类型
//      WgpuMacOSSurface；gpu_backend() 非空且 name == "gpu-wgpu"；is_available() /
//      gpu_active() 初值为真。
//   2. 能力与契约：capabilities().gpu == true、native_surface_import == false（仅契约位）；
//      import_native_surface 空帧恒返回 0（不崩溃）。
//   3. 离屏直驱像素（Metal 读回）：流式纹理逐版本红/蓝与层缓存冷/暖帧经 read_pixels 核对，
//      证明真实队列上传、采样与常驻层纹理在 Metal 驱动上生效。
//   4. 平台 present 链路：真实窗口多帧 present_root（色块网格 + Text + 流式图像），
//      frame_count 增长且 gpu_active() 保持为真；软件路径上屏帧数恒 0（白闪签名）。
//   5. 尺寸变更：set_size 后继续 present 多帧，frame_count 继续递增、gpu_active() 保持、
//      软件路径上屏帧数仍为 0。
//   6. 读回口径：GPU 生效期 data() 恒为 nullptr（CPU 侧无帧缓冲）；capture_window 只验调用
//      可返回（视图缓存抓不到专用 Metal 子层内容，不作为画面物证，只打印 NOTE）。
// 人工段（--interactive）：常驻窗口，流式「视频」与旋转层缓存网格并存，目视确认无花屏/
//   撕裂/错位；关闭窗口退出。退出码：
//   0 全过；1 自动断言失败；2 环境不可用（无图形会话 / 无 adapter / 特性未编译）。
//
// 运行：build 目录下 ./aurora_verify_macos_wgpu [--interactive]

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "aurora/aurora.h"
#include "aurora/core/log.h"
#include "aurora/window/wgpu_macos_surface.h"
#include "verify_args.h"

#ifdef AURORA_BACKEND_GPU_WGPU
#include "aurora/render/rhi/wgpu_rhi.h"
#endif

namespace {

auto emit(const std::string &text) -> void { AURORA_LOG_RAW("verify", text, "\n"); }

/// 失败计数：函数局部静态 + 访问器收敛（探针退出码的依据），避免命名空间级可变全局量。
auto failures() -> int & {
    static int count = 0;
    return count;
}

auto check(bool ok, const std::string &label) -> void {
    emit(std::string("[") + (ok ? "PASS" : "FAIL") + "] " + label);
    if (!ok) {
        failures()++;
    }
}

#if defined(AURORA_BACKEND_GPU_WGPU) && defined(AURORA_BACKEND_MACOS)

// 合成「视频帧」：内容恒定、颜色随版本切换（红/蓝），流式通道按版本增量重传。
auto make_video_frame(int w, int h, std::uint8_t r, std::uint8_t g, std::uint8_t b) -> aurora::Image {
    aurora::Image img;
    img.width = w;
    img.height = h;
    img.pixels.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U);
    for (std::size_t i = 0; i + 3 < img.pixels.size(); i += 4) {
        img.pixels[i + 0] = r;
        img.pixels[i + 1] = g;
        img.pixels[i + 2] = b;
        img.pixels[i + 3] = 255;
    }
    return img;
}

// 流式「视频」控件：pixels 恒定、仅 stream_version 递增（流式通道逐帧重传的语义）。
class StreamVideoBox final : public aurora::LeafWidget {
  public:
    StreamVideoBox(int w, int h, std::uint64_t key) : frame_(make_video_frame(w, h, 255, 0, 0)) {
        frame_.stream_key = key;
        frame_.stream_version = 1;
        sz_ = aurora::Size{.width = static_cast<float>(w), .height = static_cast<float>(h)};
    }

    void advance_version() { frame_.stream_version++; }

    [[nodiscard]] auto type_name() const -> const char * override { return "StreamVideoBox"; }

  protected:
    auto on_layout(const aurora::Constraints &c, const aurora::BuildContext & /*ctx*/) -> aurora::Size override {
        return c.constrain(sz_);
    }
    void on_paint(aurora::Painter &p, const aurora::Rect &b, const aurora::BuildContext & /*ctx*/) override {
        p.draw_image(frame_, b);
    }

  private:
    aurora::Size sz_;
    aurora::Image frame_;
};

// 静态盒（色块网格内容）。
class GridBox final : public aurora::LeafWidget {
  public:
    GridBox(float w, float h, aurora::Color color) : sz_{.width = w, .height = h}, color_(color) {}

    [[nodiscard]] auto type_name() const -> const char * override { return "GridBox"; }

  protected:
    auto on_layout(const aurora::Constraints &c, const aurora::BuildContext & /*ctx*/) -> aurora::Size override {
        return c.constrain(sz_);
    }
    void on_paint(aurora::Painter &p, const aurora::Rect &b, const aurora::BuildContext & /*ctx*/) override {
        p.fill_rect(b, color_);
    }

  private:
    aurora::Size sz_;
    aurora::Color color_;
};

// read_pixels 输出（RGBA8，行序自上而下）取样，越界返回全零。
auto sample(const std::vector<std::uint8_t> &px, int canvas_w, int x, int y) -> std::array<int, 3> {
    const std::size_t idx =
        ((static_cast<std::size_t>(y) * static_cast<std::size_t>(canvas_w)) + static_cast<std::size_t>(x)) * 4U;
    if (px.size() < idx + 3) {
        return {0, 0, 0};
    }
    return {px[idx], px[idx + 1], px[idx + 2]};
}

#endif  // AURORA_BACKEND_GPU_WGPU && AURORA_BACKEND_MACOS

}  // namespace

// 入口不吞异常：未捕获异常 → 非零退出码/terminate 呈现，捕获反而把失败压成 0。
// 口径与 tools/verify/ 其余探针、examples/ 各 demo 入口同。
// NOLINTNEXTLINE(bugprone-exception-escape)
auto main(int argc, char **argv) -> int {
    const auto cli = aurora_verify::parse_interactive("macOS + wgpu present live probe", argc, argv);
    if (!cli.arguments) {
        return cli.exit_code;
    }
    const bool interactive = cli.arguments->flag("interactive");

    emit("== aurora verify: macOS wgpu GPU raster (host window + offscreen streams) ==");

#if !defined(AURORA_BACKEND_GPU_WGPU) || !defined(AURORA_BACKEND_MACOS)
    (void)interactive;
    emit("[SKIP] this build has no macOS wgpu channel (AURORA_BACKEND_GPU_WGPU / AURORA_BACKEND_MACOS)");
    return 2;
#else
    aurora::WindowOptions base;
    base.size = aurora::Size{.width = 560.0F, .height = 420.0F};
    base.title = "aurora-verify-macos-wgpu";
    base.renderer = aurora::RendererPreference::GpuWgpu;
    aurora::MacOSOptions opts{base};
    auto created = aurora::create_window(opts);
    if (!created.ok()) {
        AURORA_LOG_ERROR("verify", "create_window(MacOS+GpuWgpu) failed (no window server / no adapter / device init)");
        return 2;
    }
    auto win = std::move(created.value());

    auto *ws = dynamic_cast<aurora::WgpuMacOSSurface *>(&win->surface());
    check(ws != nullptr, "surface dynamic type is WgpuMacOSSurface");
    if (ws == nullptr) {
        return 2;
    }
    auto *sink = win->surface().gpu_backend();
    if (sink == nullptr) {
        emit("[FAIL] gpu_backend() is null (WgpuRhi not loaded or already fell back)");
        return 1;
    }
    check(sink->name() == "gpu-wgpu", "GPU channel name == gpu-wgpu");
    check(ws->is_available(), "is_available() (AppKit host + wgpu device ready)");
    check(ws->gpu_active(), "gpu_active() starts true (GPU raster path active)");
    check(ws->native_handle() != nullptr, "native NSWindow handle present");

    auto *gpu_host = dynamic_cast<aurora::rhi::WgpuRhi *>(&sink->backend());
    check(gpu_host != nullptr, "host backend dynamic type is WgpuRhi");
    if (gpu_host == nullptr) {
        return 1;
    }
    const auto caps = gpu_host->capabilities();
    check(caps.gpu, "capabilities().gpu == true");
    check(!caps.native_surface_import, "capabilities().native_surface_import == false (contract bit only)");

    // ---- 契约位：导入空帧恒 0（不崩溃）----
    aurora::NativeSurfaceFrame empty_frame;
    check(gpu_host->import_native_surface(empty_frame) == 0,
          "import_native_surface(empty frame) == 0 (contract not fulfilled)");

    // ---- 离屏直驱通道（读回窗口：end_frame 之后、下一 begin_frame 之前）----
    aurora::rhi::WgpuRhiOptions off_opts;
    off_opts.native_window = nullptr;  // 离屏：无 swapchain，渲染目标为内部纹理
    off_opts.metal_layer = nullptr;
    off_opts.offscreen_width = 1;
    off_opts.offscreen_height = 1;
    aurora::rhi::WgpuRhi offscreen(off_opts);
    if (!offscreen.valid()) {
        emit("[FAIL] offscreen WgpuRhi failed to load (no Metal adapter?)");
        return 1;
    }

    // 流式纹理逐版本像素：v1 红（建槽 + 首传）→ 同版本重绘（槽复用）→ v2 蓝（增量重传）。
    constexpr int frame_w = 96;
    constexpr int frame_h = 64;
    constexpr int canvas_w = frame_w + 8;
    constexpr std::uint64_t stream_key = 7;
    const auto stream_frame = [](aurora::rhi::WgpuRhi &gpu, std::uint8_t r, std::uint8_t g, std::uint8_t b,
                                 std::uint64_t version) -> std::vector<std::uint8_t> {
        aurora::Image img = make_video_frame(frame_w, frame_h, r, g, b);
        img.stream_key = stream_key;
        img.stream_version = version;
        aurora::DisplayList dl;
        aurora::Painter p;
        p.begin(canvas_w, frame_h + 8);
        p.record(dl);
        p.draw_image(img, aurora::Rect{.origin = aurora::Point{.x = 4.0F, .y = 4.0F},
                                       .size = aurora::Size{.width = static_cast<float>(frame_w),
                                                            .height = static_cast<float>(frame_h)}});
        p.stop();
        (void)gpu.begin_frame(canvas_w, frame_h + 8, 1.0F);
        dl.replay(gpu.backend());
        gpu.end_frame();
        std::vector<std::uint8_t> pixels;
        (void)gpu.read_pixels(pixels);
        return pixels;
    };
    const auto c_red1 = sample(stream_frame(offscreen, 255, 0, 0, 1), canvas_w, canvas_w / 2, (frame_h + 8) / 2);
    const auto c_red2 = sample(stream_frame(offscreen, 255, 0, 0, 1), canvas_w, canvas_w / 2, (frame_h + 8) / 2);
    const auto c_blue = sample(stream_frame(offscreen, 0, 0, 255, 2), canvas_w, canvas_w / 2, (frame_h + 8) / 2);
    check(c_red1[0] > 180 && c_red1[1] < 80 && c_red1[2] < 80, "stream v1 center is red (new slot + first upload)");
    check(c_red2[0] > 180 && c_red2[1] < 80 && c_red2[2] < 80, "stream same-version redraw stays red (slot reused)");
    check(c_blue[2] > 180 && c_blue[0] < 80 && c_blue[1] < 80, "stream v2 center is blue (incremental reupload works)");

    // 层缓存持久性：冷帧 BeginLayer+内容+EndLayer+DrawLayer；暖帧仅 DrawLayer（命中常驻层纹理）。
    constexpr std::uint64_t layer_key = 77;
    constexpr int lw = 80;
    constexpr int lh = 60;
    constexpr int lcanvas_w = lw + 40;
    const auto layer_frame = [&](bool content) {
        aurora::DisplayList dl;
        aurora::Painter p;
        p.begin(lcanvas_w, lh + 40);
        p.record(dl);
        if (content) {
            p.begin_layer(layer_key, aurora::Size{.width = static_cast<float>(lw), .height = static_cast<float>(lh)});
            p.fill_rect(
                aurora::Rect{.origin = aurora::Point{.x = 0.0F, .y = 0.0F},
                             .size = aurora::Size{.width = static_cast<float>(lw), .height = static_cast<float>(lh)}},
                aurora::Color{0, 200, 80, 255});
            p.end_layer();
        }
        p.draw_layer(layer_key, aurora::Matrix2D::from_translate(20.0F, 20.0F), 1.0F);
        p.stop();
        (void)offscreen.begin_frame(lcanvas_w, lh + 40, 1.0F);
        dl.replay(offscreen.backend());
        offscreen.end_frame();
        std::vector<std::uint8_t> pixels;
        (void)offscreen.read_pixels(pixels);
        return pixels;
    };
    const auto s_cold_in = sample(layer_frame(true), lcanvas_w, 40, 40);
    const auto s_warm_in = sample(layer_frame(false), lcanvas_w, 40, 40);
    check(s_cold_in[1] > 140 && s_cold_in[0] < 90, "cold frame green inside the layer (BeginLayer+content+DrawLayer)");
    check(s_warm_in[1] > 140 && s_warm_in[0] < 90, "steady frame green inside the layer (DrawLayer hits resident)");
    check(s_cold_in == s_warm_in, "cold and steady layer pixels match (persists across frames)");

    // ---- 平台 present 链路（真实窗口多帧上屏，含文本与流式图像）----
    auto video = std::make_shared<StreamVideoBox>(160, 90, stream_key + 1U);
    std::vector<aurora::Node> rows;
    for (int r = 0; r < 6; ++r) {
        std::vector<aurora::Node> rp;
        for (int c = 0; c < 8; ++c) {
            const auto hue = static_cast<std::uint8_t>((((r * 8) + c) * 29U) % 256U);
            rp.emplace_back(std::make_shared<GridBox>(32.0F, 18.0F, aurora::Color{hue, 130, 200, 255}));
        }
        rows.emplace_back(std::make_shared<aurora::Row>(std::move(rp)));
    }
    std::shared_ptr<aurora::Widget> video_widget = video;  // 共享别名入树（video 本体留供 advance_version）
    std::vector<aurora::Node> grid_props = std::move(rows);
    std::vector<aurora::Node> cp;
    cp.emplace_back(std::move(video_widget));
    cp.emplace_back(std::make_shared<aurora::Text>(
        aurora::TextProps().set_content(aurora::LocalizedString{"wgpu macos verify 0123"})));
    cp.emplace_back(std::make_shared<aurora::Column>(std::move(grid_props)));
    auto root_widget = std::make_shared<aurora::Column>(std::move(cp));
    // Node 以 shared_ptr 重载接管所有权；present_root(Node&) 需命名左值逐帧传引用，
    // 跨帧指针身份稳定，窗口脏区追踪的根指针比较才能命中。
    aurora::Node root_node(root_widget);

    bool present_ok = true;
    constexpr int auto_frames = 8;
    for (int i = 0; i < auto_frames; ++i) {
        root_widget->set_modifier(aurora::Modifier{}.cache_layer().rotate(static_cast<float>(i) * 4.0F));
        video->advance_version();
        win->force_full_redraw();  // 绕过 idle 跳帧，逐帧走完整 GPU 路径
        if (!win->present_root(root_node)) {
            present_ok = false;
        }
        win->surface().poll_platform_events();
    }
    const int frames_before_resize = win->surface().frame_count();
    check(present_ok, "present_root succeeded for " + std::to_string(auto_frames) +
                          " consecutive frames (real window present + text + streaming image)");
    check(frames_before_resize >= auto_frames,
          "frame_count() >= " + std::to_string(auto_frames) + " (got " + std::to_string(frames_before_resize) + ")");
    check(ws->gpu_active(), "gpu_active() is still true after the frames (no permanent software-path fallback)");
    check(ws->software_present_count() == 0, "frames presented via the software path == 0 (no white flash frame; got " +
                                                 std::to_string(ws->software_present_count()) + ")");
    check(win->surface().data() == nullptr,
          "data() == nullptr while GPU path is active (no CPU-side frame buffer; read-back is offscreen-only)");

    // ---- 尺寸变更：set_size 后继续上屏，GPU 路径不因 swapchain 重建失效 ----
    win->surface().set_size(aurora::Size{.width = 640.0F, .height = 480.0F});
    check(win->surface().size().width > 560.0F && win->surface().size().height > 420.0F,
          "set_size reflected by Surface::size()");
    bool resize_present_ok = true;
    constexpr int resize_frames = 3;
    for (int i = 0; i < resize_frames; ++i) {
        video->advance_version();
        win->force_full_redraw();
        if (!win->present_root(root_node)) {
            resize_present_ok = false;
        }
        win->surface().poll_platform_events();
    }
    check(resize_present_ok, "present_root succeeded after set_size (swapchain re-created on resize)");
    check(win->surface().frame_count() >= frames_before_resize + resize_frames,
          "frame_count() keeps increasing after resize (got " + std::to_string(win->surface().frame_count()) + ")");
    check(ws->gpu_active(), "gpu_active() is still true after resize");
    check(ws->software_present_count() == 0,
          "no software-path present after resize (got " + std::to_string(ws->software_present_count()) + ")");
    check(win->surface().data() == nullptr, "data() stays nullptr after resize while GPU path is active");

    // ---- capture 口径：只验调用可返回，不把视图缓存截图当成 Metal 画面物证 ----
    {
        const std::string capture_path = "/tmp/aurora_verify_macos_wgpu_capture.png";
        const auto captured = win->surface().capture_window(capture_path);
        if (captured) {
            std::remove(capture_path.c_str());
            emit("  · NOTE capture_window returned ok; the view-cache bitmap cannot see the Metal sublayer, "
                 "so it is not used as pixel evidence");
        } else {
            emit("  · NOTE capture_window unavailable here (" + captured.error().message +
                 "); Metal presentation is verified via frame_count/gpu_active instead");
        }
    }

    // ---- 人工段 ----
    if (interactive) {
        emit("\n[Manual] Window stays open: a streaming 'video' (reuploaded each frame) on top; the tree carries");
        emit("cache_layer and rotates - expect smooth rotation with no corruption, tearing or misalignment; close the");
        emit("window to exit.");
        float angle = 0.0F;
        while (!win->should_close()) {
            angle += 1.5F;
            root_widget->set_modifier(aurora::Modifier{}.cache_layer().rotate(angle));
            video->advance_version();
            (void)win->present_root(root_node);
            win->surface().poll_platform_events();
        }
    } else {
        emit("\nHint: pass --interactive for the resident-window visual check.");
    }

    emit(std::string("\nResult: ") + (failures() == 0 ? "ALL PASS" : std::to_string(failures()) + " FAILURES"));
    return failures() == 0 ? 0 : 1;
#endif  // AURORA_BACKEND_GPU_WGPU && AURORA_BACKEND_MACOS
}