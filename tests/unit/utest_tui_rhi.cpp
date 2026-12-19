/// 测试类型: unit
/// 目标单元: src/aurora/render/rhi/tui_rhi.h
/// 测试说明: 终端单元格命令汇——FillRect/ClearRect/DrawText/DrawRect/裁剪栈/UTF-8 宽字符/降级矩阵

#include "aurora/window/tui_surface.h"
#include "framework/aurora_test.h"

#ifdef AURORA_BACKEND_TUI

#include <string>

#include "aurora/render/display_list.h"
#include "aurora/render/rhi/tui_rhi.h"

namespace aurora::test_cases::utest_tui_rhi {

namespace {

constexpr aurora::Color AURORA_RED{255, 0, 0, 255};
constexpr aurora::Color AURORA_BLUE{0, 0, 255, 255};
constexpr aurora::Color AURORA_GREEN{0, 255, 0, 255};
constexpr aurora::Color AURORA_WHITE{255, 255, 255, 255};

/// @brief 建立 cols × rows 的网格（默认 8×16 格）。
auto begin_grid(aurora::rhi::TuiRhi &rhi, int cols, int rows) -> void {
    (void)rhi.begin_frame(cols * 8, rows * 16, 1.0F);
}

/// @brief 造一条矩形命令。
auto rect_cmd(aurora::CmdKind kind, aurora::Rect bounds, aurora::Color color) -> aurora::DrawCmd {
    aurora::DrawCmd cmd;
    cmd.kind = kind;
    cmd.bounds = bounds;
    cmd.color = color;
    return cmd;
}

}  // namespace

AURORA_TEST_CASE(fill_rect_and_clear_rect) {
    aurora::rhi::TuiRhi rhi(8, 16);
    begin_grid(rhi, 3, 2);
    const aurora::Rect two_cells{.origin = {.x = 0.0F, .y = 0.0F}, .size = {.width = 16.0F, .height = 16.0F}};
    const aurora::rhi::CmdData empty{};
    rhi.submit(rect_cmd(aurora::CmdKind::FillRect, two_cells, AURORA_RED), empty);
    AURORA_TEST_CHECK(rhi.cell(0, 0).bg == AURORA_RED);
    AURORA_TEST_CHECK(rhi.cell(1, 0).bg == AURORA_RED);
    AURORA_TEST_CHECK_EQ(rhi.cell(2, 0).bg.a, 0);
    AURORA_TEST_CHECK_EQ(rhi.cell(0, 1).bg.a, 0);

    rhi.submit(rect_cmd(aurora::CmdKind::ClearRect, two_cells, AURORA_RED), empty);
    AURORA_TEST_CHECK_EQ(rhi.cell(0, 0).bg.a, 0);
    AURORA_TEST_CHECK_EQ(rhi.cell(1, 0).bg.a, 0);
}

AURORA_TEST_CASE(draw_text_utf8_and_cjk_double_width) {
    aurora::rhi::TuiRhi rhi(8, 16);
    begin_grid(rhi, 4, 1);
    const std::string text = "A\xE4\xB8\xAD";  // "A" + U+4E2D
    aurora::DrawCmd cmd;
    cmd.kind = aurora::CmdKind::DrawText;
    cmd.bounds = aurora::Rect{.origin = {.x = 0.0F, .y = 0.0F}, .size = {.width = 32.0F, .height = 16.0F}};
    cmd.color = AURORA_WHITE;
    aurora::rhi::CmdData data;
    data.text = &text;
    rhi.submit(cmd, data);
    AURORA_TEST_CHECK(rhi.cell(0, 0).text == "A");
    AURORA_TEST_CHECK(rhi.cell(0, 0).fg == AURORA_WHITE);
    AURORA_TEST_CHECK(rhi.cell(1, 0).text == "\xE4\xB8\xAD");
    AURORA_TEST_CHECK(rhi.cell(2, 0).continuation);
    AURORA_TEST_CHECK(rhi.cell(2, 0).text.empty());
    AURORA_TEST_CHECK(!rhi.cell(3, 0).continuation);
}

AURORA_TEST_CASE(draw_text_fixed_cell_advance) {
    aurora::rhi::TuiRhi rhi(8, 16);
    begin_grid(rhi, 4, 1);
    const std::string text = "AB";
    aurora::DrawCmd cmd;
    cmd.kind = aurora::CmdKind::DrawText;
    cmd.bounds = aurora::Rect{.origin = {.x = 0.0F, .y = 0.0F}, .size = {.width = 32.0F, .height = 16.0F}};
    cmd.color = AURORA_WHITE;
    cmd.text_cell_px = 16.0F;  // 每字形 2 格
    aurora::rhi::CmdData data;
    data.text = &text;
    rhi.submit(cmd, data);
    AURORA_TEST_CHECK(rhi.cell(0, 0).text == "A");
    AURORA_TEST_CHECK(rhi.cell(1, 0).continuation);
    AURORA_TEST_CHECK(rhi.cell(2, 0).text == "B");
    AURORA_TEST_CHECK(rhi.cell(3, 0).continuation);
}

AURORA_TEST_CASE(nested_clips_and_out_of_bounds_drop) {
    aurora::rhi::TuiRhi rhi(8, 16);
    begin_grid(rhi, 3, 1);
    const aurora::rhi::CmdData empty{};
    const aurora::Rect all_cells{.origin = {.x = 0.0F, .y = 0.0F}, .size = {.width = 24.0F, .height = 16.0F}};

    rhi.submit(rect_cmd(aurora::CmdKind::PushClip,
                        aurora::Rect{.origin = {.x = 0.0F, .y = 0.0F}, .size = {.width = 16.0F, .height = 16.0F}},
                        AURORA_WHITE),
               empty);
    rhi.submit(rect_cmd(aurora::CmdKind::PushClip,
                        aurora::Rect{.origin = {.x = 8.0F, .y = 0.0F}, .size = {.width = 16.0F, .height = 16.0F}},
                        AURORA_WHITE),
               empty);
    rhi.submit(rect_cmd(aurora::CmdKind::FillRect, all_cells, AURORA_RED), empty);
    AURORA_TEST_CHECK_EQ(rhi.cell(0, 0).bg.a, 0);  // 裁剪交集只剩第 1 列
    AURORA_TEST_CHECK(rhi.cell(1, 0).bg == AURORA_RED);
    AURORA_TEST_CHECK_EQ(rhi.cell(2, 0).bg.a, 0);

    rhi.submit(rect_cmd(aurora::CmdKind::PopClip, {}, AURORA_WHITE), empty);
    rhi.submit(rect_cmd(aurora::CmdKind::PopClip, {}, AURORA_WHITE), empty);
    rhi.submit(rect_cmd(aurora::CmdKind::FillRect, all_cells, AURORA_GREEN), empty);
    AURORA_TEST_CHECK(rhi.cell(0, 0).bg == AURORA_GREEN);
    AURORA_TEST_CHECK(rhi.cell(2, 0).bg == AURORA_GREEN);

    // 超界裁剪：左侧越界的裁剪区被夹到网格内，只保留第 0 列。
    rhi.submit(rect_cmd(aurora::CmdKind::PushClip,
                        aurora::Rect{.origin = {.x = -64.0F, .y = 0.0F}, .size = {.width = 72.0F, .height = 16.0F}},
                        AURORA_WHITE),
               empty);
    rhi.submit(rect_cmd(aurora::CmdKind::FillRect, all_cells, AURORA_BLUE), empty);
    rhi.submit(rect_cmd(aurora::CmdKind::PopClip, {}, AURORA_WHITE), empty);
    AURORA_TEST_CHECK(rhi.cell(0, 0).bg == AURORA_BLUE);
    AURORA_TEST_CHECK(rhi.cell(1, 0).bg == AURORA_GREEN);
}

AURORA_TEST_CASE(draw_rect_uses_box_drawing_characters) {
    aurora::rhi::TuiRhi rhi(8, 16);
    begin_grid(rhi, 3, 2);
    const aurora::rhi::CmdData empty{};
    rhi.submit(rect_cmd(aurora::CmdKind::DrawRect,
                        aurora::Rect{.origin = {.x = 0.0F, .y = 0.0F}, .size = {.width = 24.0F, .height = 32.0F}},
                        AURORA_WHITE),
               empty);
    AURORA_TEST_CHECK(rhi.cell(0, 0).text == "\xE2\x94\x8C");  // ┌
    AURORA_TEST_CHECK(rhi.cell(1, 0).text == "\xE2\x94\x80");  // ─
    AURORA_TEST_CHECK(rhi.cell(2, 0).text == "\xE2\x94\x90");  // ┐
    AURORA_TEST_CHECK(rhi.cell(0, 1).text == "\xE2\x94\x94");  // └
    AURORA_TEST_CHECK(rhi.cell(1, 1).text == "\xE2\x94\x80");  // ─
    AURORA_TEST_CHECK(rhi.cell(2, 1).text == "\xE2\x94\x98");  // ┘
}

AURORA_TEST_CASE(gradient_uses_first_color_stop) {
    aurora::rhi::TuiRhi rhi(8, 16);
    begin_grid(rhi, 2, 1);
    const std::vector<aurora::Color> colors{AURORA_BLUE, AURORA_RED};
    const std::vector<float> stops{0.0F, 1.0F};
    aurora::DrawCmd cmd;
    cmd.kind = aurora::CmdKind::LinearGradient;
    cmd.bounds = aurora::Rect{.origin = {.x = 0.0F, .y = 0.0F}, .size = {.width = 16.0F, .height = 16.0F}};
    aurora::rhi::CmdData data;
    data.colors = &colors;
    data.stops = &stops;
    rhi.submit(cmd, data);
    AURORA_TEST_CHECK(rhi.cell(0, 0).bg == AURORA_BLUE);
    AURORA_TEST_CHECK(rhi.cell(1, 0).bg == AURORA_BLUE);
}

AURORA_TEST_CASE(rounded_border_uses_same_box_characters) {
    aurora::rhi::TuiRhi rhi(8, 16);
    begin_grid(rhi, 3, 2);
    const aurora::rhi::CmdData empty{};
    rhi.submit(rect_cmd(aurora::CmdKind::RoundedBorder,
                        aurora::Rect{.origin = {.x = 0.0F, .y = 0.0F}, .size = {.width = 24.0F, .height = 32.0F}},
                        AURORA_WHITE),
               empty);
    AURORA_TEST_CHECK(rhi.cell(0, 0).text == "\xE2\x94\x8C");  // 圆角映射同框线字符
    AURORA_TEST_CHECK(rhi.cell(1, 0).text == "\xE2\x94\x80");
    AURORA_TEST_CHECK(rhi.cell(2, 1).text == "\xE2\x94\x98");
}

AURORA_TEST_CASE(push_clip_rounded_intersects_and_drops) {
    aurora::rhi::TuiRhi rhi(8, 16);
    begin_grid(rhi, 3, 1);
    const aurora::rhi::CmdData empty{};
    rhi.submit(rect_cmd(aurora::CmdKind::PushClipRounded,
                        aurora::Rect{.origin = {.x = 8.0F, .y = 0.0F}, .size = {.width = 8.0F, .height = 16.0F}},
                        AURORA_WHITE),
               empty);
    rhi.submit(
        rect_cmd(aurora::CmdKind::FillRect,
                 aurora::Rect{.origin = {.x = 0.0F, .y = 0.0F}, .size = {.width = 24.0F, .height = 16.0F}}, AURORA_RED),
        empty);
    rhi.submit(rect_cmd(aurora::CmdKind::PopClip, {}, AURORA_WHITE), empty);
    AURORA_TEST_CHECK_EQ(rhi.cell(0, 0).bg.a, 0);
    AURORA_TEST_CHECK(rhi.cell(1, 0).bg == AURORA_RED);
    AURORA_TEST_CHECK_EQ(rhi.cell(2, 0).bg.a, 0);
}

AURORA_TEST_CASE(unsupported_kind_warns_exactly_once) {
    aurora::rhi::TuiRhi rhi(8, 16);
    begin_grid(rhi, 2, 1);
    const aurora::rhi::CmdData empty{};
    const aurora::Color before = rhi.cell(0, 0).bg;
    const aurora::DrawCmd shadow =
        rect_cmd(aurora::CmdKind::Shadow,
                 aurora::Rect{.origin = {.x = 0.0F, .y = 0.0F}, .size = {.width = 16.0F, .height = 16.0F}}, AURORA_RED);
    rhi.submit(shadow, empty);
    rhi.submit(shadow, empty);
    AURORA_TEST_CHECK_EQ(rhi.warn_count(aurora::CmdKind::Shadow), 1U);
    AURORA_TEST_CHECK(rhi.cell(0, 0).bg == before);
    AURORA_TEST_CHECK_EQ(rhi.warn_count(aurora::CmdKind::DrawImage), 0U);
}

}  // namespace aurora::test_cases::utest_tui_rhi

#else

namespace aurora::test_cases::utest_tui_rhi {

// OFF 构建下仍注册同名用例：registry_integrity 要求源码字面量与 runner --list 一一对应。
AURORA_TEST_CASE(fill_rect_and_clear_rect) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(draw_text_utf8_and_cjk_double_width) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(draw_text_fixed_cell_advance) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(nested_clips_and_out_of_bounds_drop) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(draw_rect_uses_box_drawing_characters) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(gradient_uses_first_color_stop) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(rounded_border_uses_same_box_characters) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(push_clip_rounded_intersects_and_drops) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }
AURORA_TEST_CASE(unsupported_kind_warns_exactly_once) { AURORA_TEST_SKIP("AURORA_BACKEND_TUI=OFF"); }

}  // namespace aurora::test_cases::utest_tui_rhi

#endif  // AURORA_BACKEND_TUI
