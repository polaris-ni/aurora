// Canvas widget demo (three sections):
//   1 Default    - original GradientTitle + gauge Canvas preserved (TC-RENDER-004/007).
//   2 Properties - Canvas(w, h, PaintFn) fixed vs Canvas(PaintFn) parent-sized; rectangle, ellipse, line,
//                  text and gradient primitives in independent paint closures.
//   3 Linkages   - data-driven gauge repaint, responsive vector grid/waveform, painter primitive ordering.
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "demo_common.h"

namespace {

void draw_gauge(au::Painter &p, const au::Rect &b, float v) {
    constexpr float pad = 12.0F;
    const au::Rect track{.origin = {.x = b.origin.x + pad, .y = b.origin.y + (b.size.height * 0.5F) - 8.0F},
                         .size = {.width = b.size.width - (2.0F * pad), .height = 16.0F}};
    p.fill_rect(track, au::Color{226, 232, 240});
    p.fill_rect(
        au::Rect{.origin = track.origin,
                 .size = au::Size{.width = track.size.width * std::clamp(v, 0.0F, 1.0F), .height = track.size.height}},
        pal::AURORA_PRIMARY);
    const float th = aurora::render::FontEngine::measure_height(au::Font{.size_pt = 14.0F});
    p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + pad, .y = b.origin.y + 8.0F},
                         .size = au::Size{.width = b.size.width - (2.0F * pad), .height = th}},
                "CPU " + std::to_string(static_cast<int>(v * 100)) + "%", au::Font{.size_pt = 14.0F}, pal::AURORA_TEXT);
}

}  // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
auto main() -> int {
    // 1 Default: original gauge preserved.
    au::Canvas gauge{
        220, 120, [](au::Painter &p, const au::Rect &b) -> void {
            constexpr float v = 0.7F;
            constexpr float pad = 12.0F;
            const au::Rect track{.origin = {.x = b.origin.x + pad, .y = b.origin.y + (b.size.height * 0.5F) - 8.0F},
                                 .size = {.width = b.size.width - (2.0F * pad), .height = 16.0F}};
            p.fill_rect(track, au::Color{226, 232, 240});
            p.fill_rect(au::Rect{.origin = track.origin,
                                 .size = au::Size{.width = track.size.width * v, .height = track.size.height}},
                        pal::AURORA_PRIMARY);
            const float th = aurora::render::FontEngine::measure_height(au::Font{.size_pt = 14.0F});
            p.draw_text(au::Rect{.origin = au::Point{.x = b.origin.x + pad, .y = b.origin.y + 8.0F},
                                 .size = au::Size{.width = b.size.width - (2.0F * pad), .height = th}},
                        "CPU " + std::to_string(static_cast<int>(v * 100)) + "%", au::Font{.size_pt = 14.0F},
                        pal::AURORA_TEXT);
        }};
    au::Column default_col{GradientTitle{"Canvas widget"}, gap(12),
                           au::Text{au::LocalizedString{"Free drawing via Painter callback"}}, std::move(gauge)};
    au::Node default_body{std::move(default_col)};

    // 2 Properties: ctor PaintFn variants.
    au::Canvas small_gauge{
        140.0F, 70.0F, [](au::Painter &p, const au::Rect &b) -> void {
            p.fill_rounded_rect(b, 8.0F, pal::AURORA_PRIMARY_SOFT);
            p.fill_sector({.x = b.origin.x + (b.size.width * 0.5F), .y = b.origin.y + (b.size.height * 0.8F)}, 30.0F,
                          16.0F, -3.14F, -1.57F, pal::AURORA_PRIMARY);
            p.draw_text(au::Rect{.origin = b.origin, .size = {.width = b.size.width, .height = 20.0F}}, "fixed 140x70",
                        au::Font{.size_pt = 12.0F}, pal::AURORA_TEXT);
        }};
    au::Canvas stretch_bar{[](au::Painter &p, const au::Rect &b) -> void {
        p.fill_rounded_rect(b, 6.0F, pal::AURORA_BORDER);
        p.fill_rounded_rect(
            au::Rect{.origin = b.origin, .size = {.width = b.size.width * 0.62F, .height = b.size.height}}, 6.0F,
            pal::AURORA_OK);
    }};
    stretch_bar.set_modifier(au::Modifier{}.height(28.0F));
    au::Canvas vector_art{180.0F, 100.0F, [](au::Painter &p, const au::Rect &b) -> void {
                              p.fill_rect(b, au::Color{248, 250, 252});
                              p.draw_line({.x = b.origin.x + 10.0F, .y = b.origin.y + 80.0F},
                                          {.x = b.origin.x + 170.0F, .y = b.origin.y + 20.0F}, 2.0F,
                                          pal::AURORA_ACCENT);
                              p.stroke_ellipse({.origin = {.x = b.origin.x + 50.0F, .y = b.origin.y + 20.0F},
                                                .size = {.width = 80.0F, .height = 60.0F}},
                                               2.0F, pal::AURORA_PRIMARY);
                              p.draw_text({.origin = {.x = b.origin.x + 12.0F, .y = b.origin.y + 82.0F},
                                           .size = {.width = 150.0F, .height = 16.0F}},
                                          "rect + line + ellipse", au::Font{.size_pt = 11.0F}, pal::AURORA_MUTED);
                          }};
    std::vector<au::Node> props;
    props.push_back(demo_prop_label("props: [] - demonstrates constructors and PaintFn slots only"));
    props.push_back(
        demo_prop_specimen("Canvas(float w, float h, PaintFn) fixed 140x70 gauge", au::Node{std::move(small_gauge)}));
    props.push_back(demo_prop_specimen("Canvas(PaintFn) auto width fills parent, explicit height 28 via modifier",
                                       au::Node{std::move(stretch_bar)}));
    props.push_back(
        demo_prop_specimen("Canvas(float, float, PaintFn) vector primitives: rounded rect, line, ellipse, text",
                           au::Node{std::move(vector_art)}));
    au::Node props_body = demo_group(std::move(props), 6.0F);

    // 3 Linkages.
    auto level = std::make_shared<au::State<float>>(0.35F);
    auto gauge_view = std::make_shared<au::Canvas>(
        240.0F, 100.0F, [level](au::Painter &p, const au::Rect &b) -> void { draw_gauge(p, b, level->get()); });
    auto inc_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("data +20%"));
    inc_btn->on_click = [level, gauge_view]() -> void {
        level->set(std::min(1.0F, level->get() + 0.2F));
        gauge_view->mark_needs_paint();
    };
    auto dec_btn = std::make_shared<au::Button>(au::ButtonProps().set_label("data -20%"));
    dec_btn->on_click = [level, gauge_view]() -> void {
        level->set(std::max(0.0F, level->get() - 0.2F));
        gauge_view->mark_needs_paint();
    };
    au::Node data_stage = demo_group({demo_prop_label("data-driven repaint: button updates State<double> and calls "
                                                      "mark_needs_paint(); paint closure reads the latest value"),
                                      au::Row{au::Node{inc_btn}, au::Node{dec_btn}}, au::Node{gauge_view}},
                                     4.0F);

    auto responsive = std::make_shared<au::Canvas>([](au::Painter &p, const au::Rect &b) -> void {
        p.fill_rect(b, au::Color{250, 250, 255});
        const float h = b.size.height;
        const float w = b.size.width;
        for (int i = 0; i <= 10; ++i) {
            const float x = b.origin.x + (w * static_cast<float>(i) / 10.0F);
            p.draw_line({.x = x, .y = b.origin.y + 4.0F}, {.x = x, .y = b.origin.y + h - 4.0F}, 1.0F,
                        pal::AURORA_BORDER);
        }
        for (int i = 0; i < 64; ++i) {
            const float x0 = b.origin.x + (w * static_cast<float>(i) / 64.0F);
            const float x1 = b.origin.x + (w * static_cast<float>(i + 1) / 64.0F);
            const float y0 = b.origin.y + (h * 0.5F) - (std::sin(static_cast<float>(i) * 0.3F) * (h * 0.3F));
            const float y1 = b.origin.y + (h * 0.5F) - (std::sin(static_cast<float>(i + 1) * 0.3F) * (h * 0.3F));
            p.draw_line({.x = x0, .y = y0}, {.x = x1, .y = y1}, 2.0F, pal::AURORA_PRIMARY);
        }
    });
    responsive->set_modifier(au::Modifier{}.height(90.0F));
    au::Node responsive_stage = demo_group(
        {demo_prop_label(
             "responsive vector grid/waveform: Canvas(PaintFn) recomputes spacing from actual bounds on every layout"),
         au::Node{responsive}},
        4.0F);

    auto layered = std::make_shared<au::Canvas>(260.0F, 100.0F, [](au::Painter &p, const au::Rect &b) -> void {
        p.fill_rect(b, au::Color{241, 245, 249});
        for (int i = 1; i < 5; ++i) {
            const float y = b.origin.y + (b.size.height * static_cast<float>(i) / 5.0F);
            p.draw_line({.x = b.origin.x, .y = y}, {.x = b.origin.x + b.size.width, .y = y}, 1.0F, pal::AURORA_BORDER);
        }
        p.fill_rect({.origin = {.x = b.origin.x + 30.0F, .y = b.origin.y + 30.0F},
                     .size = {.width = b.size.width - 60.0F, .height = 40.0F}},
                    pal::AURORA_PRIMARY_SOFT);
        p.fill_ellipse(
            {.origin = {.x = b.origin.x + 120.0F, .y = b.origin.y + 12.0F}, .size = {.width = 36.0F, .height = 36.0F}},
            pal::AURORA_ACCENT);
        p.draw_text(
            {.origin = {.x = b.origin.x + 10.0F, .y = b.origin.y + 8.0F}, .size = {.width = 230.0F, .height = 16.0F}},
            "background > grid > shape > circle > text", au::Font{.size_pt = 11.0F}, pal::AURORA_TEXT);
    });
    au::Node order_stage = demo_group(
        {demo_prop_label(
             "immediate-mode order: later draw calls paint over earlier ones (background, grid, rect, ellipse, text)"),
         au::Node{layered}},
        4.0F);

    au::Node linkages_body =
        demo_group({std::move(data_stage), std::move(responsive_stage), std::move(order_stage)}, 12.0F);
    return run_sections_demo(std::move(default_body), std::move(props_body), std::move(linkages_body),
                             "Canvas · Aurora Demo", 520.0F, 380.0F, "canvas");
}
