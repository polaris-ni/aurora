#include <algorithm>

#include "aurora/core/log.h"  // AURORA_LOG_WARN：图标槽解析失败上报
#include "aurora/render/font_engine.h"
#include "aurora/render/painter.h"
#include "aurora/theming/theme_scope.h"  // inherit_theme：未显式设色时取主题角色
#include "aurora/widget/button.h"
#include "aurora/widget/text.h"

namespace aurora {

auto Text::on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void {
    // resolved_text 缓存：若 on_layout 已计算则直接复用，否则回退计算
    if (resolved_dirty_) {
        cached_resolved_text_ = resolved_text(ctx);
        resolved_dirty_ = false;
    }
    const std::string &s = cached_resolved_text_;
    display_text_ = s;  // 缓存显示文本供命中测试/选区
    const Font f = effective_font(current_font(ctx));
    layout_font_ = f;  // 未经布局也要让命中测试拿到同一份字体（见 layout_font_）
    const render::TextLayoutOpts opts{.letter_spacing = letter_spacing(),
                                      .word_spacing = word_spacing(),
                                      .italic = (font_style() == FontStyle::Italic),
                                      .direction = effective_direction(ctx)};
    const render::TextAAMode aa = text_aa_mode_.has_value() ? *text_aa_mode_ : render::FontEngine::text_aa_mode();
    paint_scale_ = p.scale();  // 实显宽度校正与绘制同源：命中测试（无 Painter）复用最近一次绘制的像素比

    // 若布局阶段未产出行（极端情况），在此兜底计算
    float line_h = line_h_;
    if (lines_.empty() || line_h <= 0.0F) {
        line_h = render::FontEngine::measure_height(f) * std::max(0.1F, line_height());
        auto [lines, cp_start] = wrap_lines(s, f, bounds.size.width, soft_wrap(), max_lines(), text_overflow(), opts);
        lines_ = std::move(lines);
        line_cp_start_ = std::move(cp_start);
        // 写回成员：即使未经过 on_layout（如独立文本/测试场景），后续命中测试
        // （on_pointer_event 依赖 line_h_ 定位可视行）也能拿到有效行高，避免早退。
        line_h_ = line_h;
    }

    const bool justify = (text_align() == TextAlign::Justify);
    float y = bounds.origin.y;
    // 文字色：显式优先，否则跟随主题 on_surface（迁移批；ThemeScope 换肤即生效）。
    const Color fg = resolve_text_color(ctx);
    // Start/End 为方向相对语义：RTL 时 Start=Right、End=Left（每行一致，行外解析一次）。
    const bool rtl = effective_direction(ctx) == TextDirection::RTL;
    for (std::size_t li = 0; li < lines_.size(); ++li) {
        // NOLINTNEXTLINE 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
        const std::string &line = lines_[li];
        const float line_w = render::FontEngine::measure_width(line, f, opts);
        float x = bounds.origin.x;
        switch (text_align()) {
            case TextAlign::Right:
                x = bounds.origin.x + (bounds.size.width - line_w);
                break;
            case TextAlign::End:
                x = rtl ? bounds.origin.x : (bounds.origin.x + (bounds.size.width - line_w));
                break;
            case TextAlign::Start:
                x = rtl ? (bounds.origin.x + (bounds.size.width - line_w)) : bounds.origin.x;
                break;
            case TextAlign::Center:
                x = bounds.origin.x + ((bounds.size.width - line_w) * 0.5F);
                break;
            case TextAlign::Left:
            case TextAlign::Justify:
            default:
                break;
        }

        // 文本底色
        const Color bg = background_color();
        if (bg.a > 0) {
            p.fill_rect(Rect{.origin = Point{.x = bounds.origin.x, .y = y},
                             .size = Size{.width = bounds.size.width, .height = line_h}},
                        bg);
        }

        // 本行绘制范围（用于装饰线对齐）；Justify 时整行铺满。
        float line_left = x;
        float line_right = x + line_w;

        // 文本（含 opts：letter/word spacing & italic）。
        // justify 且为多行非末行 → 逐词均分剩余宽度做两端对齐（与 measure/caret 一致）。
        const bool justify_line = justify && lines_.size() > 1 && (li + 1 < lines_.size());
        if (justify_line) {
            auto words = split_words(line);
            if (words.size() >= 2) {
                float sum_ww = 0.0F;
                for (const auto &w : words) {
                    sum_ww += render::FontEngine::measure_width(w, f, opts);
                }
                const float avail = bounds.size.width;
                const float step = (avail - sum_ww) / static_cast<float>(words.size() - 1);
                float wx = bounds.origin.x;
                for (const auto &word : words) {
                    const float ww = render::FontEngine::measure_width(word, f, opts);
                    p.draw_text(Rect{.origin = Point{.x = wx, .y = y}, .size = Size{.width = ww, .height = line_h}},
                                word, f, fg, aa, opts);
                    wx += ww + step;
                }
                line_left = bounds.origin.x;
                line_right = bounds.origin.x + avail;
            } else {
                p.draw_text(Rect{.origin = Point{.x = x, .y = y}, .size = Size{.width = line_w, .height = line_h}},
                            line, f, fg, aa, opts);
            }
        } else {
            p.draw_text(Rect{.origin = Point{.x = x, .y = y}, .size = Size{.width = line_w, .height = line_h}}, line, f,
                        fg, aa, opts);
        }

        // 装饰线（上划线 / 下划线 / 删除线）按整行绘制。
        const TextDecoration deco = decoration();
        if (deco != TextDecoration::None) {
            const Color dc = decoration_color(ctx);
            const float thick = std::max(1.0F, line_h * 0.06F);
            if (decoration_has(deco, TextDecoration::Underline)) {
                p.fill_rect(Rect{.origin = Point{.x = line_left, .y = y + (line_h * 0.82F)},
                                 .size = Size{.width = line_right - line_left, .height = thick}},
                            dc);
            }
            if (decoration_has(deco, TextDecoration::Overline)) {
                p.fill_rect(Rect{.origin = Point{.x = line_left, .y = y + (line_h * 0.12F)},
                                 .size = Size{.width = line_right - line_left, .height = thick}},
                            dc);
            }
            if (decoration_has(deco, TextDecoration::LineThrough)) {
                p.fill_rect(Rect{.origin = Point{.x = line_left, .y = y + (line_h * 0.5F)},
                                 .size = Size{.width = line_right - line_left, .height = thick}},
                            dc);
            }
        }

        y += line_h;
    }

    // 选区高亮：必须画在文本「之后」（叠在文本上方），否则 ClearType 路径会以文本原点
    // 处像素为背景、把整个文本包围盒填成单一底色，覆盖掉先画的半透明高亮矩形。
    // 叠在上方的半透明高亮既不会被 ClearType 覆盖，选中文字也仍可读。
    // 注：Text 是只读显示控件，不绘制编辑光标（caret）——点击/获焦均不显示插入点；
    // 仅保留选区高亮（拖选 + Ctrl+A/Ctrl+C 复制），与「只读展示」语义一致。
    // 关键：高亮必须裁剪到本控件 bounds，否则当相邻控件之间仅余极小间隙时，
    // 半透明高亮矩形会渗入下一行相邻 Text，造成「选中一行却让邻行看起来被选中」的假象。
    // 只裁剪高亮、不裁剪文本，因此带 Modifier::scale/rotate 的 Text（如 demo 的缩放方块）
    // 的变换溢出绘制不受影响。
    // 选区高亮（含头含尾模型）：逐可视行绘制选区片段，确保多行/折行选区的高亮
    // 严格贴合字符几何，且端点字符（行首/行尾）始终被计入选区。
    // 无选区（sel_end_ == k_no_sel）时 has_selection() 为 false，不绘制任何高亮，
    // 避免旧模型下「sel_start_ != sel_end_」在无选区时被误判为有选区而画出垃圾高亮。
    // push_clip(bounds) 作为兜底，确保任何几何取整/变换下高亮都不越出本控件盒子、
    // 也不会渗入下方相邻控件造成「邻行被选中」的假象。
    if (has_selection()) {
        const size_t a = std::min(sel_start_, sel_end_);
        const size_t b = std::max(sel_start_, sel_end_);
        p.push_clip(bounds);
        for (std::size_t li = 0; li < lines_.size(); ++li) {
            // NOLINTNEXTLINE 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
            const size_t line_cp0 = line_cp_start_[li];
            // NOLINTNEXTLINE 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
            const size_t line_n = cp_count(lines_[li]);
            if (line_n == 0) {
                continue;
            }
            const size_t line_cp1 = line_cp0 + line_n;  // 本行尾（不含）
            if (b < line_cp0 || a >= line_cp1) {
                continue;  // 本行与选区无交叠
            }
            const size_t seg_a = std::max(a, line_cp0);
            const size_t seg_b = std::min(b, line_cp1 - 1);  // 含头含尾的终点字符
            // NOLINTNEXTLINE 容器类型无法本地确证为顺序容器，operator[] 与 .at() 语义不同（map/json 的 [] 会插入键）
            const float line_w = render::FontEngine::measure_width(lines_[li], f, opts);
            float line_off = 0.0F;
            switch (text_align()) {
                case TextAlign::Right:
                    line_off = bounds.size.width - line_w;
                    break;
                case TextAlign::End:
                    line_off = rtl ? 0.0F : (bounds.size.width - line_w);
                    break;
                case TextAlign::Start:
                    line_off = rtl ? (bounds.size.width - line_w) : 0.0F;
                    break;
                case TextAlign::Center:
                    line_off = (bounds.size.width - line_w) * 0.5F;
                    break;
                default:
                    line_off = 0.0F;
                    break;
            }
            // 行内 x 经 line_caret_x 计算：Justify 行按逐词均分布局取词位（行尾 = 行右缘），
            // 与上方两端对齐绘制严格同源；非 Justify 行取实显 caret（物理 DPI 前缀 extent
            // 折算回 dp，逐字符与实绘字形对齐）——否则高亮按 96dp 自然测量计算，缩放屏下
            // hinting 取整不成比例，行尾欠高亮、行内字符高亮边界与实绘错位。
            const float seg_x0 =
                bounds.origin.x + line_off + line_caret_x(li, seg_a - line_cp0, f, opts, bounds.size.width);
            const float seg_x1 =
                bounds.origin.x + line_off + line_caret_x(li, seg_b - line_cp0 + 1, f, opts, bounds.size.width);
            const float yy = bounds.origin.y + (static_cast<float>(li) * line_h);
            p.fill_rect(
                Rect{.origin = Point{.x = seg_x0, .y = yy}, .size = Size{.width = seg_x1 - seg_x0, .height = line_h}},
                inherit_theme(ctx).roles.primary.with_alpha(110));
        }
        p.pop_clip();
    }
}

auto Button::paint_background(Painter &p, const Rect &bounds, Color bg, float radius) -> void {
    if (radius > 0.0F) {
        p.fill_rounded_rect(bounds, radius, bg);
    } else {
        p.fill_rect(bounds, bg);
    }
}

auto Button::baseline_distance(const BuildContext &ctx) const -> std::optional<float> {
    // 与 paint_label 同源：标签在内容盒内垂直居中（ty = top + (h - th) / 2），
    // 故基线 = 居中偏移 + 字体 ascent。有效字体（含字阶正文档兜底）与 th 的口径均取自 paint_label。
    const Font f = effective_font(ctx);
    const float th = render::FontEngine::measure_height(f);
    return ((size().height - th) * 0.5F) + render::FontEngine::measure_ascent(f);
}

auto Button::paint_border(Painter &p, const Rect &bounds, float radius, Color color, float width) -> void {
    // 画不画看生效线宽与不透明度：未表态的「无边框」由 on_paint 解成 0 线宽 / 透明色后才到这里。
    if (width <= 0.0F || color.a == 0) {
        return;
    }
    const Color bc = enabled() ? color : color.with_alpha(128);  // 禁用态边框半透淡化
    if (radius > 0.0F) {
        p.draw_rounded_border(bounds, radius, width, bc);
    } else {
        p.draw_rect(bounds, bc);
    }
}

auto Button::paint_label(Painter &p, const Rect &label_box, Color text_color, const std::string &display) -> void {
    const Font f = layout_font_;  // 与 on_layout 度量同一份字体：本扩展点没有 BuildContext，不得另解一次
    // 缓存失效：显示串变了（或尚未测过）就重测，避免复用另一 locale 下的旧宽。
    ensure_text_metrics(display);
    const float tw = cached_text_width_;
    const float th = cached_text_height_;
    const float tx = label_box.origin.x + ((label_box.size.width - tw) * 0.5F);
    const float ty = label_box.origin.y + ((label_box.size.height - th) * 0.5F);
    p.draw_text(Rect{.origin = Point{.x = tx, .y = ty}, .size = Size{.width = tw, .height = th}}, display, f,
                text_color);
}

auto Button::paint_icon_slot(Painter &p, const Rect &box, const IconSlot &slot, Color color) const -> void {
    icon::IconData data;
    if (slot.data.has_value()) {
        data = *slot.data;
    } else {
        const auto found = icon::IconRegistry::lookup(slot.name);
        if (!found.ok()) {
            AURORA_LOG_WARN("button.icon", "%s", found.error().message.c_str());
            return;  // 未注册语义名：跳过该槽，不画占位、不崩溃
        }
        data = found.value();
    }
    icon::paint_icon_data(p, box, data, color, 0.0F);
}

auto Button::on_paint(Painter &p, const Rect &bounds, const BuildContext &ctx) -> void {
    // 绘制分阶段（继承扩展点）：背景 → 状态层 → 边框 → 文字；状态色由 resolve_* 钩子解析
    // （未显式设色时经 ctx 取主题角色）。悬停/按下是半透明叠色，画在基色之上而不改基色。
    // 圆角同理：本帧解算一次（表态值优先，未表态取主题 shapes.small），同一份值同时喂背景与
    // 边框两阶段，避免同帧换档时两阶段取到不同半径。
    const float radius = corner_radius(ctx);
    paint_background(p, bounds, resolve_background(ctx), radius);
    // 状态层与背景同形：同一份 bounds / radius 再叠一层（源覆盖混合，半透明色生效）。
    if (const auto overlay = resolve_state_overlay(ctx)) {
        paint_background(p, bounds, *overlay, radius);
    }
    // 边框生效色 / 线宽：表态优先；Outlined 档两行都未表态才回落主题描边（1dp）。
    Color border_color_value = border_color();
    float border_width_value = border_width();
    if (variant() == ButtonVariant::Outlined) {
        if (!present(border_color_row())) {
            border_color_value = inherit_theme(ctx).roles.outline_variant;
        }
        if (!present(border_width_row())) {
            border_width_value = 1.0F;
        }
    }
    paint_border(p, bounds, radius, border_color_value, border_width_value);
    // 未经布局也要让文字绘制拿到本轮作用域的生效字体（见 layout_font_）。
    layout_font_ = effective_font(ctx);
    // 本帧只解析一次：量宽与落笔共用 display 这一份副本。
    const std::string display = resolved_label(ctx);
    ensure_text_metrics(display);
    const Color text_color = resolve_text_color(ctx);

    // 前槽 / 文字 / 后槽作为一个整体在盒内水平居中：无图标时组宽即文字宽，落点与迁移前逐位相同；
    // 空标签 + 单槽即「图标钮」形态（槽自身居中）。
    const IconSlot lead = leading_icon();
    const IconSlot trail = trailing_icon();
    const bool has_text = !display.empty();
    const float lead_w = icon_reserved(lead, has_text, cached_text_height_, ctx);
    const float trail_w = icon_reserved(trail, has_text, cached_text_height_, ctx);
    const float group_w = lead_w + cached_text_width_ + trail_w;
    float x = bounds.origin.x + ((bounds.size.width - group_w) * 0.5F);
    if (!lead.empty()) {
        const float edge = icon_edge(lead, cached_text_height_);
        paint_icon_slot(p,
                        Rect{.origin = Point{.x = x, .y = bounds.origin.y + ((bounds.size.height - edge) * 0.5F)},
                             .size = Size{.width = edge, .height = edge}},
                        lead, text_color);
        x += lead_w;
    }
    paint_label(p,
                Rect{.origin = Point{.x = x, .y = bounds.origin.y},
                     .size = Size{.width = cached_text_width_, .height = bounds.size.height}},
                text_color, display);
    if (!trail.empty()) {
        const float edge = icon_edge(trail, cached_text_height_);
        const float tx = x + cached_text_width_ + (has_text ? icon_gap(trail, ctx) : 0.0F);
        paint_icon_slot(p,
                        Rect{.origin = Point{.x = tx, .y = bounds.origin.y + ((bounds.size.height - edge) * 0.5F)},
                             .size = Size{.width = edge, .height = edge}},
                        trail, text_color);
    }
}

}  // namespace aurora