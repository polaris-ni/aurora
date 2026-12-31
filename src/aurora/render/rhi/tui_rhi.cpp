#include "aurora/render/rhi/tui_rhi.h"

#ifdef AURORA_BACKEND_TUI

#include <algorithm>
#include <cmath>
#include <utility>

#include "aurora/core/log.h"
#include "aurora/core/utf8.h"

namespace aurora::rhi {

namespace {

// 框线字符以 UTF-8 字节转义书写，保证源码字面量全 ASCII（口径见 CODING_STANDARDS.md §14）。
constexpr std::string_view AURORA_H = "\xE2\x94\x80";  // U+2500 BOX DRAWINGS LIGHT HORIZONTAL
constexpr std::string_view AURORA_V = "\xE2\x94\x82";  // U+2502 BOX DRAWINGS LIGHT VERTICAL
constexpr std::string_view AURORA_TL = "\xE2\x94\x8C";  // U+250C BOX DRAWINGS LIGHT DOWN AND RIGHT
constexpr std::string_view AURORA_TR = "\xE2\x94\x90";  // U+2510 BOX DRAWINGS LIGHT DOWN AND LEFT
constexpr std::string_view AURORA_BL = "\xE2\x94\x94";  // U+2514 BOX DRAWINGS LIGHT UP AND RIGHT
constexpr std::string_view AURORA_BR = "\xE2\x94\x98";  // U+2518 BOX DRAWINGS LIGHT UP AND LEFT

/// @brief 解码一个 UTF-8 码点并前移游标。
/// @param s 字节串。
/// @param i 当前字节下标（输入输出；越界或非法序列时至少前进 1）。
/// @param out 解码出的码点（非法字节按单字节值返回）。
/// @return 该码点对应的 UTF-8 子串视图。
auto next_codepoint(std::string_view s, std::size_t &i, std::uint32_t &out) -> std::string_view {
    if (i >= s.size()) {
        out = 0;
        return {};
    }
    const auto first = static_cast<unsigned char>(s[i]);
    const int want = utf8_cp_len(first);
    const std::size_t avail = s.size() - i;
    uint32_t cp = 0;
    if (want <= 1 || std::cmp_greater(want, avail)) {
        out = first;
        return s.substr(i++, 1);
    }
    if (want == 2) {
        cp = static_cast<std::uint32_t>(first & 0x1FU);
    } else if (want == 3) {
        cp = static_cast<std::uint32_t>(first & 0x0FU);
    } else {
        cp = static_cast<std::uint32_t>(first & 0x07U);
    }
    for (int k = 1; k < want; ++k) {
        const auto b = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
        if ((b & 0xC0U) != 0x80U) {
            out = first;  // 非法续字节：退化为单字节，避免吞掉后续可读文本
            return s.substr(i++, 1);
        }
        cp = (cp << 6U) | static_cast<std::uint32_t>(b & 0x3FU);
    }
    const std::string_view glyph = s.substr(i, static_cast<std::size_t>(want));
    i += static_cast<std::size_t>(want);
    out = cp;
    return glyph;
}

/// @brief 码点是否为东亚全角 / 宽字符（终端占 2 格）。
/// @param cp Unicode 码点。
/// @return 占 2 格时为 true。
auto is_wide_codepoint(std::uint32_t cp) -> bool {
    return (cp >= 0x1100U && cp <= 0x115FU) || (cp >= 0x2E80U && cp <= 0xA4CFU) || (cp >= 0xAC00U && cp <= 0xD7A3U) ||
           (cp >= 0xF900U && cp <= 0xFAFFU) || (cp >= 0xFE10U && cp <= 0xFE19U) || (cp >= 0xFE30U && cp <= 0xFE6FU) ||
           (cp >= 0xFF00U && cp <= 0xFF60U) || (cp >= 0xFFE0U && cp <= 0xFFE6U) || (cp >= 0x1F300U && cp <= 0x1F64FU) ||
           (cp >= 0x1F900U && cp <= 0x1F9FFU) || (cp >= 0x20000U && cp <= 0x3FFFDU);
}

/// @brief 码点是否为组合附加符（不独立占格，附着到前一格字形）。
/// @param cp Unicode 码点。
/// @return 组合符为 true。
auto is_combining(std::uint32_t cp) -> bool {
    return (cp >= 0x0300U && cp <= 0x036FU) || (cp >= 0x1AB0U && cp <= 0x1AFFU) || (cp >= 0x1DC0U && cp <= 0x1DFFU) ||
           (cp >= 0x20D0U && cp <= 0x20FFU) || (cp >= 0xFE20U && cp <= 0xFE2FU);
}

/// @brief 两个格位矩形求交。
/// @param a 左操作数。
/// @param b 右操作数。
/// @return 交集（可能为空，判据为 x1 <= x0 或 y1 <= y0）。
auto intersect(const TuiRhi::CellRect &a, const TuiRhi::CellRect &b) -> TuiRhi::CellRect {
    return TuiRhi::CellRect{
        .x0 = std::max(a.x0, b.x0),
        .y0 = std::max(a.y0, b.y0),
        .x1 = std::min(a.x1, b.x1),
        .y1 = std::min(a.y1, b.y1),
    };
}

}  // namespace

TuiRhi::TuiRhi(int cell_width, int cell_height) : cell_w_(std::max(1, cell_width)), cell_h_(std::max(1, cell_height)) {}

auto TuiRhi::begin_frame(int device_width, int device_height, float scale) -> bool {
    scale_ = scale > 0.0F ? scale : 1.0F;
    cols_ = std::max(1, device_width / cell_w_);
    rows_ = std::max(1, device_height / cell_h_);
    cells_.assign(static_cast<std::size_t>(cols_) * static_cast<std::size_t>(rows_), TuiCell{});
    clips_.clear();
    clips_.push_back(CellRect{.x0 = 0, .y0 = 0, .x1 = cols_, .y1 = rows_});
    return true;
}

auto TuiRhi::cell(int col, int row) const -> const TuiCell & {
    static const TuiCell AURORA_SENTINEL_CELL{};
    if (col < 0 || row < 0 || col >= cols_ || row >= rows_) {
        return AURORA_SENTINEL_CELL;
    }
    return cells_[(static_cast<std::size_t>(row) * static_cast<std::size_t>(cols_)) + static_cast<std::size_t>(col)];
}

auto TuiRhi::warn_count(CmdKind kind) const -> std::size_t { return warned_.contains(static_cast<int>(kind)) ? 1 : 0; }

auto TuiRhi::to_cell_rect(const Rect &r) const -> CellRect {
    const float x0f = std::floor(r.origin.x * scale_ / static_cast<float>(cell_w_));
    const float y0f = std::floor(r.origin.y * scale_ / static_cast<float>(cell_h_));
    const float x1f = std::ceil((r.origin.x + r.size.width) * scale_ / static_cast<float>(cell_w_));
    const float y1f = std::ceil((r.origin.y + r.size.height) * scale_ / static_cast<float>(cell_h_));
    CellRect out;
    out.x0 = std::clamp(static_cast<int>(x0f), 0, cols_);
    out.y0 = std::clamp(static_cast<int>(y0f), 0, rows_);
    out.x1 = std::clamp(static_cast<int>(x1f), 0, cols_);
    out.y1 = std::clamp(static_cast<int>(y1f), 0, rows_);
    if (out.x1 < out.x0) {
        std::swap(out.x0, out.x1);
    }
    if (out.y1 < out.y0) {
        std::swap(out.y0, out.y1);
    }
    return out;
}

auto TuiRhi::current_clip() const -> const CellRect & {
    static constexpr CellRect AURORA_EMPTY_RECT{};
    return clips_.empty() ? AURORA_EMPTY_RECT : clips_.back();
}

auto TuiRhi::visible(int col, int row) const -> bool {
    if (clips_.empty()) {
        return col >= 0 && row >= 0 && col < cols_ && row < rows_;
    }
    const CellRect &c = clips_.back();
    return col >= c.x0 && col < c.x1 && row >= c.y0 && row < c.y1;
}

auto TuiRhi::mutable_cell(int col, int row) -> TuiCell & {
    return cells_[(static_cast<std::size_t>(row) * static_cast<std::size_t>(cols_)) + static_cast<std::size_t>(col)];
}

auto TuiRhi::clear_wide_span(int col, int row) -> void {
    if (col < 0 || row < 0 || col >= cols_ || row >= rows_) {
        return;
    }
    TuiCell &here = mutable_cell(col, row);
    if (here.continuation && col > 0) {
        TuiCell &left = mutable_cell(col - 1, row);
        left = TuiCell{};
    }
    here = TuiCell{};
    if (col + 1 < cols_) {
        TuiCell &right = mutable_cell(col + 1, row);
        if (right.continuation) {
            right = TuiCell{};
        }
    }
}

auto TuiRhi::write_glyph(int col, int row, std::string_view glyph, int cells, const Color &fg, const Color &bg)
    -> void {
    if (row < 0 || row >= rows_) {
        return;
    }
    const int width = std::max(1, cells);
    if (col < 0 || col >= cols_) {
        return;
    }
    clear_wide_span(col, row);
    if (width >= 2 && col + 1 < cols_) {
        clear_wide_span(col + 1, row);
    }
    if (visible(col, row)) {
        TuiCell &target = mutable_cell(col, row);
        target.text.assign(glyph);
        target.fg = fg;
        target.bg = bg;
        target.continuation = false;
    }
    if (width >= 2 && col + 1 < cols_ && visible(col + 1, row)) {
        TuiCell &cont = mutable_cell(col + 1, row);
        cont.text.clear();
        cont.fg = fg;
        cont.bg = bg;
        cont.continuation = true;
    }
}

auto TuiRhi::fill_cells(const CellRect &r, const Color &color) -> void {
    const CellRect area = intersect(r, CellRect{.x0 = 0, .y0 = 0, .x1 = cols_, .y1 = rows_});
    for (int y = area.y0; y < area.y1; ++y) {
        for (int x = area.x0; x < area.x1; ++x) {
            TuiCell &c = mutable_cell(x, y);
            c.text = " ";
            c.fg = Color{229, 229, 229, 255};
            c.bg = color;
            c.continuation = false;
        }
    }
}

auto TuiRhi::stroke_border(const CellRect &r, const Color &color) -> void {
    if (r.x1 <= r.x0 || r.y1 <= r.y0) {
        return;
    }
    const int w = r.x1 - r.x0;
    const int h = r.y1 - r.y0;
    for (int x = r.x0; x < r.x1; ++x) {
        for (const int y : {r.y0, r.y1 - 1}) {
            if (visible(x, y)) {
                TuiCell &c = mutable_cell(x, y);
                c.text.assign(AURORA_H);
                c.fg = color;
                c.continuation = false;
            }
        }
    }
    for (int y = r.y0; y < r.y1; ++y) {
        for (const int x : {r.x0, r.x1 - 1}) {
            if (visible(x, y)) {
                TuiCell &c = mutable_cell(x, y);
                c.text.assign(AURORA_V);
                c.fg = color;
                c.continuation = false;
            }
        }
    }
    if (w >= 2 && h >= 2) {
        struct Corner {
            int x = 0;
            int y = 0;
            std::string_view glyph;
        };
        const Corner corners[] = {
            {.x = r.x0, .y = r.y0, .glyph = AURORA_TL},
            {.x = r.x1 - 1, .y = r.y0, .glyph = AURORA_TR},
            {.x = r.x0, .y = r.y1 - 1, .glyph = AURORA_BL},
            {.x = r.x1 - 1, .y = r.y1 - 1, .glyph = AURORA_BR},
        };
        for (const Corner &corner : corners) {
            if (visible(corner.x, corner.y)) {
                TuiCell &c = mutable_cell(corner.x, corner.y);
                c.text.assign(corner.glyph);
                c.fg = color;
                c.continuation = false;
            }
        }
    }
}

auto TuiRhi::warn_unsupported(CmdKind kind, std::string_view label) -> void {
    if (warned_.insert(static_cast<int>(kind)).second) {
        AURORA_LOG_WARN("tui", "TuiRhi: command kind '", label, "' is not supported by the terminal backend; skipped");
    }
}

auto TuiRhi::submit(const DrawCmd &cmd, const CmdData &data) -> void {
    switch (cmd.kind) {
        case CmdKind::FillRect: {
            fill_cells(intersect(to_cell_rect(cmd.bounds), current_clip()), cmd.color);
            break;
        }
        case CmdKind::ClearRect: {
            const CellRect area = intersect(to_cell_rect(cmd.bounds), current_clip());
            for (int y = area.y0; y < area.y1; ++y) {
                for (int x = area.x0; x < area.x1; ++x) {
                    if (visible(x, y)) {
                        mutable_cell(x, y) = TuiCell{};
                    }
                }
            }
            break;
        }
        case CmdKind::DrawRect:
        case CmdKind::RoundedBorder: {
            stroke_border(intersect(to_cell_rect(cmd.bounds), current_clip()), cmd.color);
            break;
        }
        case CmdKind::DrawText: {
            if (data.text == nullptr) {
                break;
            }
            const int row = static_cast<int>(std::floor(cmd.bounds.origin.y * scale_ / static_cast<float>(cell_h_)));
            int col = static_cast<int>(std::floor(cmd.bounds.origin.x * scale_ / static_cast<float>(cell_w_)));
            if (row < 0 || row >= rows_) {
                break;
            }
            // text_cell_px 为「每字形物理推进量」，已含 scale；按格宽折算固定占格数。
            const int fixed_cells =
                cmd.text_cell_px > 0.0F
                    ? std::max(1, static_cast<int>(std::lround(cmd.text_cell_px / static_cast<float>(cell_w_))))
                    : 0;
            const std::string &text = *data.text;
            std::size_t i = 0;
            while (i < text.size()) {
                std::uint32_t cp = 0;
                const std::string_view glyph = next_codepoint(text, i, cp);
                if (is_combining(cp)) {
                    const int prev = col - 1;
                    if (prev >= 0 && prev < cols_ && visible(prev, row)) {
                        mutable_cell(prev, row).text.append(glyph);
                    }
                    continue;
                }
                const int width = fixed_cells > 0 ? fixed_cells : (is_wide_codepoint(cp) ? 2 : 1);
                const Color bg = (col >= 0 && col < cols_) ? mutable_cell(col, row).bg : Color{0, 0, 0, 0};
                write_glyph(col, row, glyph, width, cmd.color, bg);
                col += width;
            }
            break;
        }
        case CmdKind::PushClip: {
            const CellRect next = intersect(to_cell_rect(cmd.bounds), current_clip());
            clips_.push_back(next);
            break;
        }
        case CmdKind::PushClipRounded: {
            const CellRect next = intersect(to_cell_rect(cmd.bounds), current_clip());
            clips_.push_back(next);
            break;
        }
        case CmdKind::PopClip: {
            if (clips_.size() > 1) {
                clips_.pop_back();
            }
            break;
        }
        case CmdKind::LinearGradient:
        case CmdKind::RadialGradient: {
            if (data.colors != nullptr && !data.colors->empty()) {
                fill_cells(intersect(to_cell_rect(cmd.bounds), current_clip()), data.colors->front());
            } else {
                warn_unsupported(cmd.kind, "gradient-without-colors");
            }
            break;
        }
        case CmdKind::BorderGradient: {
            Color stroke = cmd.color;
            if (data.colors != nullptr && !data.colors->empty()) {
                stroke = data.colors->front();  // 首色标纯色近似
            }
            if (stroke.a == 0) {
                warn_unsupported(cmd.kind, "BorderGradient");
                break;
            }
            stroke_border(intersect(to_cell_rect(cmd.bounds), current_clip()), stroke);
            break;
        }
        case CmdKind::SetAlpha:
            break;  // 终端无整体 alpha 通道；忽略不改变后续命令颜色
        case CmdKind::DrawLine:
            warn_unsupported(cmd.kind, "DrawLine");
            break;
        case CmdKind::DrawImage:
            warn_unsupported(cmd.kind, "DrawImage");
            break;
        case CmdKind::Shadow:
            warn_unsupported(cmd.kind, "Shadow");
            break;
        case CmdKind::BlurRegion:
            warn_unsupported(cmd.kind, "BlurRegion");
            break;
        case CmdKind::BlendRegion:
            warn_unsupported(cmd.kind, "BlendRegion");
            break;
        case CmdKind::MaskRegion:
            warn_unsupported(cmd.kind, "MaskRegion");
            break;
        case CmdKind::Composite:
            warn_unsupported(cmd.kind, "Composite");
            break;
        case CmdKind::Polyline:
            warn_unsupported(cmd.kind, "Polyline");
            break;
        case CmdKind::Sector:
            warn_unsupported(cmd.kind, "Sector");
            break;
        case CmdKind::BeginLayer:
            warn_unsupported(cmd.kind, "BeginLayer");
            break;
        case CmdKind::EndLayer:
            warn_unsupported(cmd.kind, "EndLayer");
            break;
        case CmdKind::DrawLayer:
            warn_unsupported(cmd.kind, "DrawLayer");
            break;
        case CmdKind::BackdropFilter:
            warn_unsupported(cmd.kind, "BackdropFilter");
            break;
        case CmdKind::Refraction:
            warn_unsupported(cmd.kind, "Refraction");
            break;
        case CmdKind::ColorMatrix:
            warn_unsupported(cmd.kind, "ColorMatrix");
            break;
        case CmdKind::Noise:
            warn_unsupported(cmd.kind, "Noise");
            break;
        case CmdKind::ShadowSDF:
            warn_unsupported(cmd.kind, "ShadowSDF");
            break;
        case CmdKind::Ellipse:
            warn_unsupported(cmd.kind, "Ellipse");
            break;
        case CmdKind::EllipseStroke:
            warn_unsupported(cmd.kind, "EllipseStroke");
            break;
        case CmdKind::PolygonFill:
            warn_unsupported(cmd.kind, "PolygonFill");
            break;
    }
}

}  // namespace aurora::rhi

#endif  // AURORA_BACKEND_TUI
