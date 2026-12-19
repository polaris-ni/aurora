// Win32 present diagnostic benchmark (non-CTest): split the paint and present (GDI blit) cost of a
// drag-select frame.
//
// Background: full-screen drag-select highlight lags behind the cursor -- after fixing the O(n^2)
// glyph hit and per-pixel white scan, the remaining area-level cost candidate is present()'s
// full-window SetDIBitsToDevice (the dirty region is pushed as a whole frame buffer no matter how
// small). This tool times them separately on a real Win32 window: (1) full-window blit; (2) only
// the paragraph dirty region's paint-only present_root for a whole frame, to decide with data
// whether a "dirty-region banded blit" is worth doing.
// Usage: ./bench_win32_present (skipped with return code 0 when there is no Win32 environment)
#include "aurora/aurora.h"
#include "bench_common.h"

#ifdef AURORA_BACKEND_WIN32
#include "aurora/window/win32_surface.h"
#endif
#ifdef AURORA_BACKEND_D3D11
#include "aurora/window/d3d11_surface.h"
#endif

#ifdef AURORA_BACKEND_WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
/// @brief Windows SDK 精简包含宏：阻断 Winsock/DDE 等旧子系统头文件，缩减 windows.h 包含面。
/// @param naming 非真实形参：门禁解析把本宏行尾行内豁免标记中的括号误当参数表；宏本身无参数。
#define WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
#endif
#include <windows.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

using aurora::Color;
using aurora::Column;
using aurora::ColumnProps;
using aurora::create_window;
using aurora::enable_dpi_awareness;
using aurora::Font;
using aurora::LocalizedString;
using aurora::Node;
using aurora::Painter;
using aurora::Point;
using aurora::Rect;
using aurora::Size;
using aurora::Text;
using aurora::TextAlign;
using aurora::TextProps;
using aurora::Win32Options;
using aurora::Win32Surface;
using aurora::WindowOptions;
using aurora::bench::AURORA_BENCH_DISCLAIMER;
using aurora::bench::bench_row;
using aurora::bench::ffmt;
using aurora::bench::time_ms;
#endif

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    aurora::bench::process_result().identify("bench_win32_present", "present-split");
#ifndef AURORA_BACKEND_WIN32
    AURORA_LOG_RAW("bench", "bench_win32_present: no Win32 backend, skip\n");
    aurora::bench::process_result().skip("backend-unavailable");
    return aurora::bench::finalize_process("bench_win32_present", "present-split") ? 0 : 1;
#else
    enable_dpi_awareness();

    // Approximate fullscreen: request an oversized logical size; it is actually clamped to the
    // screen (begin_frame allocates the buffer from the real client area).
    WindowOptions wopts;
    wopts.size = Size{.width = 4000.0F, .height = 3000.0F};
    wopts.title = "bench_win32_present";
    auto win_res = create_window(Win32Options{wopts});
    if (!win_res) {
        AURORA_LOG_RAW("bench", "bench_win32_present: window creation failed (", win_res.error().message, "), skip\n");
        aurora::bench::process_result().skip("window-creation-failed");
        return aurora::bench::finalize_process("bench_win32_present", "present-split") ? 0 : 1;
    }
    auto win = std::move(win_res.value());

    // A tree with the same shape as demo_text: a long paragraph (Justify, multi-line) + several
    // short texts.
    const LocalizedString k_para =
        "The quick brown fox jumps over the lazy dog while a silent river flows "
        "beyond the quiet hills and the pale moon rises above the sleeping town. "
        "The quick brown fox jumps over the lazy dog while a silent river flows "
        "beyond the quiet hills and the pale moon rises above the sleeping town.";
    auto para = std::make_shared<Text>(
        TextProps().set_content(k_para).set_font_size(15.0F).set_text_align(TextAlign::Justify).set_soft_wrap(true));
    std::vector<Node> kids;
    kids.reserve(9);
    for (int i = 0; i < 8; ++i) {
        kids.emplace_back(std::make_shared<Text>(
            TextProps()
                .set_content(LocalizedString{"line " + std::to_string(i) + " · sample line content"})
                .set_font_size(16.0F)));
    }
    kids.emplace_back(para);
    Node root{std::make_shared<Column>(std::move(kids))};

    (void)win->present_root(root);  // First frame full paint (mount + layout + paint + present)
    const Size logical = win->size();
    const float scale = win->surface().scale_factor();
    AURORA_LOG_RAW("bench", "window: ", ffmt(0, logical.width), "x", ffmt(0, logical.height), " dp @ ", ffmt(2, scale),
                   "x = ", static_cast<int>(logical.width * scale), "x", static_cast<int>(logical.height * scale),
                   " px\n");

    // (1) pure blit: present() does a full-window SetDIBitsToDevice (no repaint).
    bench_row("present_full_blit", time_ms([&]() -> void { (void)win->present(); }, 3, 30));

    // (2) drag-select frame end-to-end: mark paragraph dirty -> present_root (dirty-region clipped
    // paint + full-window blit).
    bench_row("drag_frame_paint+blit", time_ms(
                                           [&]() -> void {
                                               win->mark_dirty(para->paint_bounds());
                                               (void)win->present_root(root);
                                           },
                                           3, 30));

    // (3) full-redraw frame (control): force_full_redraw -> present_root.
    bench_row("full_redraw_frame", time_ms(
                                       [&]() -> void {
                                           win->force_full_redraw();
                                           (void)win->present_root(root);
                                       },
                                       3, 30));

    // (4) experiment: can a persistent DIB section + BitBlt replace the SetDIBitsToDevice full path
    // -- maximize/resize always take the full blit (~130ms); if the DIB section path is
    // significantly faster, rework present().
    // Variant A: BI_RGB (native BGRA order) section, CPU does RGBA->BGRA swizzle then BitBlt;
    // Variant B: BI_BITFIELDS (RGBA mask) section, memcpy then BitBlt (swizzle handed to GDI).
    {
        auto *ws = dynamic_cast<Win32Surface *>(&win->surface());
        Painter &pt = win->surface().painter();
        if (ws != nullptr && pt.data() != nullptr) {
            const int w = pt.width();
            const int h = pt.height();
            const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
            HWND hwnd = static_cast<HWND>(ws->hwnd());
            HDC wdc = GetDC(hwnd);

            // Variant A: native BGRA section + swizzle
            HDC mdc_a = CreateCompatibleDC(wdc);
            BITMAPINFO bi_a{};
            bi_a.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi_a.bmiHeader.biWidth = w;
            bi_a.bmiHeader.biHeight = -h;
            bi_a.bmiHeader.biPlanes = 1;
            bi_a.bmiHeader.biBitCount = 32;
            bi_a.bmiHeader.biCompression = BI_RGB;
            void *bits_a = nullptr;
            HBITMAP dib_a = CreateDIBSection(wdc, &bi_a, DIB_RGB_COLORS, &bits_a, nullptr, 0);
            HGDIOBJ old_a = SelectObject(mdc_a, dib_a);
            // NOLINTBEGIN(bugprone-casting-through-void)
            const std::span<const std::uint32_t> src(
                static_cast<const std::uint32_t *>(static_cast<const void *>(pt.data())), n);
            const std::span<std::uint32_t> dst_a(static_cast<std::uint32_t *>(bits_a), n);
            // NOLINTEND(bugprone-casting-through-void)
            bench_row("dibA_swizzle_only", time_ms(
                                               [&]() -> void {
                                                   for (std::size_t i = 0; i < n; ++i) {
                                                       // 基准测量热路径：.at() 的边界检查开销会影响计时
                                                       // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                                                       const std::uint32_t px = src[i];
                                                       // 基准测量热路径：.at() 的边界检查开销会影响计时
                                                       // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
                                                       dst_a[i] = (px & 0xFF00FF00U) | ((px & 0xFFU) << 16U) |
                                                                  ((px >> 16U) & 0xFFU);
                                                   }
                                               },
                                               2, 10));
            bench_row("dibA_bitblt_only", time_ms(
                                              [&]() -> void {
                                                  BitBlt(wdc, 0, 0, w, h, mdc_a, 0, 0, SRCCOPY);
                                                  GdiFlush();
                                              },
                                              2, 10));

            // Variant B: RGBA mask section + memcpy (swizzle done by GDI during BitBlt)
            HDC mdc_b = CreateCompatibleDC(wdc);
            struct Bmi {
                BITMAPINFOHEADER hdr;
                std::array<DWORD, 3> masks;
            } bi_b{};
            bi_b.hdr.biSize = sizeof(BITMAPINFOHEADER);
            bi_b.hdr.biWidth = w;
            bi_b.hdr.biHeight = -h;
            bi_b.hdr.biPlanes = 1;
            bi_b.hdr.biBitCount = 32;
            bi_b.hdr.biCompression = BI_BITFIELDS;
            // 基准测量热路径：.at()
            // 的边界检查开销会影响计时
            // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
            bi_b.masks[0] = 0x000000FFU;
            bi_b.masks[1] = 0x0000FF00U;  // NOLINT
            bi_b.masks[2] = 0x00FF0000U;  // NOLINT
            void *bits_b = nullptr;
            HBITMAP dib_b = CreateDIBSection(
                wdc,
                static_cast<BITMAPINFO *>(static_cast<void *>(&bi_b)),  // NOLINT(bugprone-casting-through-void)
                DIB_RGB_COLORS, &bits_b, nullptr, 0);
            if (dib_b != nullptr) {
                HGDIOBJ old_b = SelectObject(mdc_b, dib_b);
                bench_row("dibB_memcpy_only",
                          time_ms([&]() -> void { std::memcpy(bits_b, pt.data(), n * 4U); }, 2, 10));
                bench_row("dibB_bitblt_only", time_ms(
                                                  [&]() -> void {
                                                      BitBlt(wdc, 0, 0, w, h, mdc_b, 0, 0, SRCCOPY);
                                                      GdiFlush();
                                                  },
                                                  2, 10));
                SelectObject(mdc_b, old_b);
                DeleteObject(dib_b);
            } else {
                AURORA_LOG_RAW("bench", "| dibB (BITFIELDS section) | create failed |\n");
            }
            DeleteDC(mdc_b);
            SelectObject(mdc_a, old_a);
            DeleteObject(dib_a);
            DeleteDC(mdc_a);
            ReleaseDC(hwnd, wdc);
        }
    }

    // (5) D3D11 variant (only when AURORA_BACKEND_D3D11=ON): compare, under same-sized windows,
    // between full-upload GPU present and dirty-rect incremental-upload present (quantify the
    // GDI -> D3D11 gain).
#ifdef AURORA_BACKEND_D3D11
    {
        using aurora::D3D11Surface;
        auto gpu = std::make_unique<D3D11Surface>(static_cast<int>(logical.width), static_cast<int>(logical.height),
                                                  "bench d3d11", aurora::WindowStyleOptions{});
        if (gpu->is_available()) {
            gpu->set_vsync(false);  // vsync off: timing reflects upload+draw cost, excluding vblank wait
            const int gw = static_cast<int>(logical.width);
            const int gh = static_cast<int>(logical.height);
            (void)gpu->begin_frame(gw, gh);
            gpu->painter().fill_rect(Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = logical},
                                     Color{230, 230, 235, 255});
            // Full upload + present (empty dirty region = whole frame).
            bench_row("d3d11_present_full", time_ms(
                                                [&]() -> void {
                                                    gpu->set_present_dirty({});
                                                    (void)gpu->present();
                                                },
                                                3, 30));
            // Incremental upload: only a paragraph-sized dirty band (same magnitude as a drag-select frame).
            const float s = gpu->scale_factor();
            const Rect band{.origin = Point{.x = 0.0F, .y = 100.0F * s},
                            .size = Size{.width = logical.width * s, .height = 160.0F * s}};
            bench_row("d3d11_present_dirty_band", time_ms(
                                                      [&]() -> void {
                                                          gpu->set_present_dirty({band});
                                                          (void)gpu->present();
                                                      },
                                                      3, 30));
        } else {
            AURORA_LOG_RAW("bench", "| d3d11 | no adapter, skip |\n");
        }
    }
#endif  // AURORA_BACKEND_D3D11

    AURORA_LOG_RAW("bench", "\n", AURORA_BENCH_DISCLAIMER, "\n");
    return aurora::bench::finalize_process("bench_win32_present", "present-split") ? 0 : 1;
#endif
}