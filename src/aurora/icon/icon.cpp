#include "aurora/icon/icon.h"

#include <algorithm>
#include <ranges>
#include <string>
#include <unordered_map>
#include <utility>

#include "aurora/core/result.h"
#include "aurora/core/utf8.h"
#include "aurora/icon/icon_svg.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/painter.h"

namespace aurora::icon {
namespace {
/// 未命中诊断里最多回带的候选名条数：够 AI 纠偏，又不让 message 无限膨胀。
constexpr std::size_t AURORA_ICON_MAX_CANDIDATES = 12U;

/// 进程级语义名表：惰性构造，跨 TU 初始化顺序安全。
auto registry_table() -> std::unordered_map<std::string, IconData> & {
    static std::unordered_map<std::string, IconData> table;
    return table;
}

/// @brief 把已注册名渲染成候选提示片段。
/// @param exclude 触发未命中的名字（候选里不必重复它，它本来就不在表中）。
/// @return 供 `{detail}` 占位使用的描述文本。
auto candidate_detail(std::string_view exclude) -> std::string {
    auto &table = registry_table();
    (void)exclude;
    if (table.empty()) {
        return "no icon names are registered";
    }
    std::vector<std::string> all;
    all.reserve(table.size());
    for (const auto &key : table | std::views::keys) {
        all.push_back(key);
    }
    std::ranges::sort(all);
    std::string out = "registered names:";
    const std::size_t n = std::min(all.size(), AURORA_ICON_MAX_CANDIDATES);
    for (std::size_t i = 0; i < n; ++i) {
        out += ' ';
        out += all[i];
    }
    if (all.size() > n) {
        out += " (+" + std::to_string(all.size() - n) + " more)";
    }
    return out;
}

/// @brief 着色乘法：对形状原生色逐通道乘 tint（白色 tint = 原色）。
///
/// 与旧位图路径 `apply_tint` 的像素乘法语义等价——矢量直绘只是把乘法从像素级
/// 上移到形状颜色级。
/// @param base 形状原生色（`a == 0` 表该层缺席，原样返回）。
/// @param tint 生效着色。
/// @return 乘法后的颜色。
[[nodiscard]] auto tint_color(Color base, Color tint) -> Color {
    if (tint == Color{255, 255, 255, 255} || base.a == 0) {
        return base;
    }
    const auto mul = [](std::uint8_t b, std::uint8_t t) -> std::uint8_t {
        return static_cast<std::uint8_t>((static_cast<int>(b) * static_cast<int>(t)) / 255);
    };
    return Color{mul(base.r, tint.r), mul(base.g, tint.g), mul(base.b, tint.b), mul(base.a, tint.a)};
}

/// @brief SVG 形状文档矢量直绘：viewBox → 绘制框映射后逐形状调 Painter 图元。
///
/// 几何在设备像素空间解析（DPR 缩放由 Painter 统一处理），小数落点由图元抗锯齿
/// 平滑表达——不存在「光栅位图再重采样」环节。描边宽度随 x 向缩放同比（与光栅化
/// 路径的几何同比口径一致）。
/// @param p 绘制上下文。
/// @param box 绘制框（viewBox 映射目标）。
/// @param doc 解析产物（用户坐标形状表，文档序 = 绘制序）。
/// @param tint 生效着色（白色 = 原色）。
auto paint_svg_doc(Painter &p, const Rect &box, const SvgShapeDoc &doc, Color tint) -> void {
    const float sx = box.size.width / doc.vb_w;
    const float sy = box.size.height / doc.vb_h;
    const auto mx = [&](float x) -> float { return box.origin.x + ((x - doc.vb_x) * sx); };
    const auto my = [&](float y) -> float { return box.origin.y + ((y - doc.vb_y) * sy); };
    for (const SvgShape &s : doc.shapes) {
        const Color fill = tint_color(s.fill, tint);
        const Color stroke = tint_color(s.stroke, tint);
        const float sw = s.stroke_width * sx;
        switch (s.kind) {
            case SvgShape::Kind::Rect: {
                const Rect r{.origin = Point{.x = mx(s.x), .y = my(s.y)},
                             .size = Size{.width = s.w * sx, .height = s.h * sy}};
                if (r.size.width <= 0.0F || r.size.height <= 0.0F) {
                    break;
                }
                const bool rounded = s.rx > 0.0F && s.ry > 0.0F;
                // 圆角半径取 x 向缩放值并钳到半宽/半高（rx≠ry 的各向异性圆角退化为单半径）。
                const float radius = rounded ? std::min({s.rx * sx, r.size.width * 0.5F, r.size.height * 0.5F}) : 0.0F;
                if (fill.a != 0) {
                    if (rounded) {
                        p.fill_rounded_rect(r, radius, fill);
                    } else {
                        p.fill_rect(r, fill);
                    }
                }
                if (stroke.a != 0 && sw > 0.0F) {
                    if (rounded) {
                        p.draw_rounded_border(r, radius, sw, stroke);
                    } else {
                        p.stroke_polyline({Point{.x = r.origin.x, .y = r.origin.y},
                                           Point{.x = r.origin.x + r.size.width, .y = r.origin.y},
                                           Point{.x = r.origin.x + r.size.width, .y = r.origin.y + r.size.height},
                                           Point{.x = r.origin.x, .y = r.origin.y + r.size.height},
                                           Point{.x = r.origin.x, .y = r.origin.y}},
                                          sw, stroke);
                    }
                }
                break;
            }
            case SvgShape::Kind::Ellipse: {
                const Rect b{.origin = Point{.x = mx(s.cx - s.r), .y = my(s.cy - s.ry)},
                             .size = Size{.width = (s.r * 2.0F) * sx, .height = (s.ry * 2.0F) * sy}};
                if (b.size.width <= 0.0F || b.size.height <= 0.0F) {
                    break;
                }
                if (fill.a != 0) {
                    p.fill_ellipse(b, fill);
                }
                if (stroke.a != 0 && sw > 0.0F) {
                    p.stroke_ellipse(b, sw, stroke);
                }
                break;
            }
            case SvgShape::Kind::Line: {
                if (stroke.a != 0 && sw > 0.0F) {
                    p.stroke_polyline({Point{.x = mx(s.x1), .y = my(s.y1)}, Point{.x = mx(s.x2), .y = my(s.y2)}}, sw,
                                      stroke);
                }
                break;
            }
            case SvgShape::Kind::Polygon: {
                if (s.pts.size() < 6) {
                    break;  // 少于 3 顶点：无面积可填、无跨度可描
                }
                std::vector<Point> poly;
                poly.reserve((s.pts.size() / 2U) + 1U);
                for (std::size_t k = 0; k + 1 < s.pts.size(); k += 2U) {
                    poly.push_back(Point{.x = mx(s.pts.at(k)), .y = my(s.pts.at(k + 1U))});
                }
                if (fill.a != 0) {
                    p.fill_polygon(poly, fill);
                }
                if (stroke.a != 0 && sw > 0.0F) {
                    if (s.closed) {
                        poly.push_back(poly.front());  // 闭合：首点回填收口
                    }
                    p.stroke_polyline(poly, sw, stroke);
                }
                break;
            }
        }
    }
}
}  // namespace

auto IconData::glyph(std::string font_family, char32_t codepoint) -> IconData {
    IconData d;
    d.data_ = GlyphIcon{.font_family = std::move(font_family), .codepoint = codepoint};
    return d;
}

auto IconData::svg(std::vector<std::uint8_t> source, std::string source_id) -> IconData {
    IconData d;
    d.data_ = SvgIcon{.source = std::move(source), .source_id = std::move(source_id)};
    return d;
}

auto IconData::kind() const -> Kind { return std::holds_alternative<SvgIcon>(data_) ? Kind::Svg : Kind::Glyph; }

auto IconData::as_glyph() const -> const GlyphIcon * { return std::get_if<GlyphIcon>(&data_); }

auto IconData::as_svg() const -> const SvgIcon * { return std::get_if<SvgIcon>(&data_); }

auto IconData::as_glyph() -> GlyphIcon * { return std::get_if<GlyphIcon>(&data_); }

auto IconData::as_svg() -> SvgIcon * { return std::get_if<SvgIcon>(&data_); }

auto IconRegistry::register_icon(std::string name, IconData data) -> void {
    registry_table().insert_or_assign(std::move(name), std::move(data));
}

auto IconRegistry::unregister(std::string_view name) -> bool { return registry_table().erase(std::string{name}) > 0U; }

auto IconRegistry::lookup(std::string_view name) -> Result<IconData> {
    auto &table = registry_table();
    const auto it = table.find(std::string{name});
    if (it != table.end()) {
        // 中转一次再返回：直接 `return it->second` 时 GCC 在 `std::variant` 拷贝的内联链上
        // 误报 -Wmaybe-uninitialized（指向 `std::string` 的 SSO 联合体，实测 GCC 15/16）；
        // 具名局部量切断该内联路径，语义不变。
        const IconData found = it->second;
        return found;
    }
    return make_error(ErrorCode::IconNameNotRegistered,
                      ErrorParams{{"name", std::string{name}}, {"detail", candidate_detail(name)}});
}

auto IconRegistry::names() -> std::vector<std::string> {
    std::vector<std::string> out;
    out.reserve(registry_table().size());
    for (const auto &key : registry_table() | std::views::keys) {
        out.push_back(key);
    }
    std::ranges::sort(out);
    return out;
}

auto IconRegistry::clear() -> void { registry_table().clear(); }

auto paint_icon_data(Painter &p, const Rect &box, const IconData &data, const Color &color, float optical_bias)
    -> void {
    if (const auto *glyph = data.as_glyph()) {
        Font const f{.family = glyph->font_family, .size_pt = box.size.height, .weight = FontWeight::Normal};
        const std::string text = utf8_encode(static_cast<std::uint32_t>(glyph->codepoint));
        const float h = render::FontEngine::measure_height(f);
        // 字号框垂直居中；跨大跨度再叠光学中心补偿（基线视觉中心偏差）。
        const float origin_y = box.origin.y + ((box.size.height - h) / 2.0F) + optical_bias;
        p.draw_text(
            Rect{.origin = Point{.x = box.origin.x, .y = origin_y}, .size = Size{.width = box.size.width, .height = h}},
            text, f, color);
        return;
    }
    if (const auto *svg = data.as_svg()) {
        const auto doc = SvgIconCache::get_or_parse(svg->source);
        if (doc.ok()) {
            paint_svg_doc(p, box, doc.value(), color);
        }
        // 解析失败（白名单 / 解析器）：不绘制、不崩溃；诊断由缓存与 `validate_ui` 承担。
    }
}
}  // namespace aurora::icon