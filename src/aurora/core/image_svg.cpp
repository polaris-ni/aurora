// 内置 SVG 子集光栅化（集成到 Image::load / ImageView）。
//
// 支持子集（图标级 SVG）：
// - 形状：<rect>(含 rx/ry 椭圆圆角)、<circle>、<ellipse>、<line>、<polygon>、<polyline>、<path>
// - path 命令：M/L/H/V/C/S/Q/T/A/Z（A 按端点→中心参数化真弧展平；曲线/弧段数随设备尺寸自适应）
// - 分组：<g> 上的 fill / stroke / stroke-width 向子元素继承，`transform` 复合到子元素
// - 颜色：#rgb / #rrggbb / 常用命名色 / none；fill 与 stroke(+stroke-width) 分层绘制（描边盖填充）
// - 描边：line/polygon/polyline 逐边距离精确；rect/circle 居中带精确；ellipse 沿射线近似
// - 画布：viewBox 或 width/height 推导固有尺寸（缺省 64x64）；目标尺寸缩放光栅化
// - 抗锯齿：自适应超采样——像素中心 + 四角探针一致即整像素取该类，分歧才细分 8×8 子采样，
//   覆盖率按命中占比以 source-over（直 alpha）混合；形状先经包围盒（含描边半宽）快速拒绝
// - 不支持：渐变、滤镜（遇到未知元素跳过，降级不失败）
//
// 设计：点内测试 + 边缘像素超采样（内部/外部像素只付探针成本），零三方依赖，与 stb_image 同风格。
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "aurora/core/image.h"
#include "aurora/core/result.h"

namespace aurora::detail {
namespace {
/// @brief 角度 → 弧度换算常数；`std::numbers` 的单一来源。
constexpr float AURORA_SVG_DEG_TO_RAD = std::numbers::pi_v<float> / 180.0F;
/// @brief 一整圈弧度（椭圆采样用）。
constexpr float AURORA_SVG_TAU = 2.0F * std::numbers::pi_v<float>;
/// @brief 防御上限：单 path 展平点数（超出截断降级，不失败；自适应段数下恶意文档的点数防线）。
constexpr std::size_t AURORA_MAX_PATH_POINTS = 65536;
/// @brief 自适应展平段数上限（封顶防超大设备尺寸拖死点内测试）。
constexpr int AURORA_SVG_MAX_SEGMENTS = 128;

struct SvgColor {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
    bool none = true;  ///< fill="none" 或缺省
};

/// @brief 将十六进制字符转为 0-15 的整数（非法字符返回 0）。
[[nodiscard]] auto to_hex_digit(char ch) -> int {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return 0;
}

/// @brief 解析命名色：命中则写入 c 的通道并置 none=false；未知色名将 none 置为 true（降级）。
auto apply_named_color(SvgColor &c, const std::string &s) -> void {
    if (s == "black") {
        c.r = c.g = c.b = 0;
        c.none = false;
    } else if (s == "white") {
        c.r = c.g = c.b = 255;
        c.none = false;
    } else if (s == "red") {
        c.r = 255;
        c.none = false;
    } else if (s == "green") {
        c.g = 128;
        c.none = false;
    } else if (s == "lime") {
        c.g = 255;
        c.none = false;
    } else if (s == "blue") {
        c.b = 255;
        c.none = false;
    } else if (s == "yellow") {
        c.r = 255;
        c.g = 255;
        c.none = false;
    } else if (s == "gray" || s == "grey") {
        c.r = c.g = c.b = 128;
        c.none = false;
    } else if (s == "orange") {
        c.r = 255;
        c.g = 165;
        c.none = false;
    } else if (s == "purple") {
        c.r = 128;
        c.b = 128;
        c.none = false;
    } else {
        c.none = true;  // 未知色名视为 none（降级）
    }
}

/// @brief 解析颜色字符串（#rgb/#rrggbb/命名色/none）。
[[nodiscard]] auto parse_color(const std::string &s) -> SvgColor {
    SvgColor c;
    if (s.empty() || s == "none" || s == "transparent") {
        return c;
    }
    c.none = false;
    if (s.at(0) == '#') {
        if (s.size() >= 7) {
            c.r = static_cast<std::uint8_t>((to_hex_digit(s.at(1)) * 16) + to_hex_digit(s.at(2)));
            c.g = static_cast<std::uint8_t>((to_hex_digit(s.at(3)) * 16) + to_hex_digit(s.at(4)));
            c.b = static_cast<std::uint8_t>((to_hex_digit(s.at(5)) * 16) + to_hex_digit(s.at(6)));
        } else if (s.size() >= 4) {
            c.r = static_cast<std::uint8_t>(to_hex_digit(s.at(1)) * 17);
            c.g = static_cast<std::uint8_t>(to_hex_digit(s.at(2)) * 17);
            c.b = static_cast<std::uint8_t>(to_hex_digit(s.at(3)) * 17);
        }
        return c;
    }
    // 常用命名色
    apply_named_color(c, s);
    return c;
}

/// @brief 提取标签内属性值：attr="..."。找不到返回空串。
/// @note 属性名必须出现在「词边界」（前一字符为空白或 '<'）：朴素子串查找会让
///       查 "x" 命中 rx=" 内部、查 "width" 命中 stroke-width=" 内部，属性值错乱
///       （如 <rect rx="10" x="5"> 会把 10 当作 x）。
[[nodiscard]] auto attr_of(const std::string &tag, const std::string &name) -> std::string {
    const std::string needle = name + "=\"";
    std::string::size_type pos = 0;
    while ((pos = tag.find(needle, pos)) != std::string::npos) {
        const char prev = (pos == 0) ? '\0' : tag.at(pos - 1);
        if (prev == ' ' || prev == '\t' || prev == '\n' || prev == '\r' || prev == '<') {
            const auto start = pos + needle.size();
            const auto end = tag.find('"', start);
            if (end == std::string::npos) {
                return {};
            }
            return tag.substr(start, end - start);
        }
        ++pos;
    }
    return {};
}

[[nodiscard]] auto attr_f(const std::string &tag, const std::string &name, float fallback = 0.0F) -> float {
    const std::string v = attr_of(tag, name);
    if (v.empty()) {
        return fallback;
    }
    try {
        return std::stof(v);
    } catch (...) {
        return fallback;
    }
}

/// @brief 单个已解析形状（统一以点内测试光栅化）。
struct Shape {
    /// @brief Polyline 与 Polygon 的差别只在**描边**是否闭合；填充按 SVG 规范一律按闭合区域算。
    enum class Kind : std::uint8_t { Rect, Circle, Ellipse, Line, Polygon, Polyline } kind = Kind::Rect;

    float x = 0;  // rect
    float y = 0;
    float w = 0;
    float h = 0;
    float rx = 0;  // rect 圆角横半径（解析期已做 rx/ry 互补）
    float cx = 0;  // circle/ellipse
    float cy = 0;
    float r = 0;
    float ry = 0;  // ellipse 纵半径 / rect 圆角纵半径
    float x1 = 0;  // line
    float y1 = 0;
    float x2 = 0;
    float y2 = 0;
    float sw = 1;
    std::vector<float> pts;  // polygon 顶点（x,y 交替）
    SvgColor fill;
    SvgColor stroke;
};

/// @brief 点内测试：<rect>（含 rx/ry 椭圆圆角；rx 钳到 w/2、ry 钳到 h/2，与 SVG 口径一致）。
[[nodiscard]] auto hit_rect(const Shape &s, float px, float py) -> bool {
    if (px < s.x || px > s.x + s.w || py < s.y || py > s.y + s.h) {
        return false;
    }
    if (s.rx > 0.0F && s.ry > 0.0F) {
        // 圆角：四角区域做椭圆内测试（rx==ry 时退化为圆）
        const float rx = std::min(s.rx, s.w * 0.5F);
        const float ry = std::min(s.ry, s.h * 0.5F);
        const float lx = s.x + rx;
        const float rxx = s.x + s.w - rx;
        const float ty = s.y + ry;
        const float by = s.y + s.h - ry;
        float dx = 0.0F;
        float dy = 0.0F;
        if (px < lx) {
            dx = (lx - px) / rx;
        } else if (px > rxx) {
            dx = (px - rxx) / rx;
        }
        if (py < ty) {
            dy = (ty - py) / ry;
        } else if (py > by) {
            dy = (py - by) / ry;
        }
        return ((dx * dx) + (dy * dy)) <= 1.0F;
    }
    return true;
}

/// @brief 点内测试：<circle>。
[[nodiscard]] auto hit_circle(const Shape &s, float px, float py) -> bool {
    const float dx = px - s.cx;
    const float dy = py - s.cy;
    return ((dx * dx) + (dy * dy)) <= (s.r * s.r);
}

/// @brief 点内测试：<ellipse>。
[[nodiscard]] auto hit_ellipse(const Shape &s, float px, float py) -> bool {
    if (s.r <= 0.0F || s.ry <= 0.0F) {
        return false;
    }
    const float dx = (px - s.cx) / s.r;
    const float dy = (py - s.cy) / s.ry;
    return ((dx * dx) + (dy * dy)) <= 1.0F;
}

/// @brief 点到线段 [a,b] 的距离（len2==0 时退化为到端点 a 的距离）。
[[nodiscard]] auto distance_to_segment(float px, float py, float ax, float ay, float bx, float by) -> float {
    const float vx = bx - ax;
    const float vy = by - ay;
    const float len2 = (vx * vx) + (vy * vy);
    const float t = len2 > 0.0F ? std::clamp((((px - ax) * vx) + ((py - ay) * vy)) / len2, 0.0F, 1.0F) : 0.0F;
    const float dx = px - (ax + (t * vx));
    const float dy = py - (ay + (t * vy));
    return std::sqrt((dx * dx) + (dy * dy));
}

/// @brief 点内测试：<line>（距线段的距离 <= stroke-width/2）。
[[nodiscard]] auto hit_line(const Shape &s, float px, float py) -> bool {
    return distance_to_segment(px, py, s.x1, s.y1, s.x2, s.y2) <= std::max(0.5F, s.sw * 0.5F);
}

/// @brief 点内测试：<polygon>（射线法）。
[[nodiscard]] auto hit_polygon(const Shape &s, float px, float py) -> bool {
    const std::size_t n = s.pts.size() / 2;
    if (n < 3) {
        return false;
    }
    bool inside = false;
    for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
        const float xi = s.pts.at(i * 2);
        const float yi = s.pts.at((i * 2) + 1);
        const float xj = s.pts.at(j * 2);
        const float yj = s.pts.at((j * 2) + 1);
        if (((yi > py) != (yj > py)) && (px < ((((xj - xi) * (py - yi)) / (yj - yi)) + xi))) {
            inside = !inside;
        }
    }
    return inside;
}

/// @brief 描边命中：SVG 描边以轮廓**为中心**、法向厚度 = stroke-width。
/// polygon/polyline 按逐边距离精确判定（polyline 不闭合）；rect 用带符号的边界距离（圆角处的
/// 角区误差 ≤ stroke-width/2）；ellipse 用「射线方向上到边界的距离」近似（忽略法向与射线的夹角）。
[[nodiscard]] auto hit_stroke(const Shape &s, float px, float py) -> bool {
    const float half = std::max(0.5F, s.sw * 0.5F);
    switch (s.kind) {
        case Shape::Kind::Line:
            return distance_to_segment(px, py, s.x1, s.y1, s.x2, s.y2) <= half;
        case Shape::Kind::Polygon:
        case Shape::Kind::Polyline: {
            const std::size_t n = s.pts.size() / 2;
            if (n < 2) {
                return false;
            }
            const std::size_t edges = s.kind == Shape::Kind::Polygon ? n : n - 1;  // polyline 不收口
            for (std::size_t i = 0; i < edges; ++i) {
                const std::size_t j = (i + 1) % n;
                if (distance_to_segment(px, py, s.pts.at(i * 2), s.pts.at((i * 2) + 1), s.pts.at(j * 2),
                                        s.pts.at((j * 2) + 1)) <= half) {
                    return true;
                }
            }
            return false;
        }
        case Shape::Kind::Rect: {
            const float inward = std::min({px - s.x, s.x + s.w - px, py - s.y, s.y + s.h - py});  // 内为正、外为负
            return std::abs(inward) <= half;
        }
        case Shape::Kind::Circle:
            return std::abs(std::hypot(px - s.cx, py - s.cy) - s.r) <= half;
        case Shape::Kind::Ellipse: {
            if (s.r <= 0.0F || s.ry <= 0.0F) {
                return false;
            }
            const float dx = px - s.cx;
            const float dy = py - s.cy;
            const float t = std::hypot(dx, dy);
            if (t <= 0.0F) {
                return false;
            }
            // n = t / 该射线方向上的边界半径，故 t*|n-1|/n 就是沿射线量到的边界距离。
            const float n = std::hypot(dx / s.r, dy / s.ry);
            return std::abs(t * (n - 1.0F) / n) <= half;
        }
    }
    return false;
}

/// @brief 点内测试（SVG 用户坐标空间）。
[[nodiscard]] auto hit(const Shape &s, float px, float py) -> bool {
    switch (s.kind) {
        case Shape::Kind::Rect:
            return hit_rect(s, px, py);
        case Shape::Kind::Circle:
            return hit_circle(s, px, py);
        case Shape::Kind::Ellipse:
            return hit_ellipse(s, px, py);
        case Shape::Kind::Line:
            return hit_line(s, px, py);
        case Shape::Kind::Polygon:
        case Shape::Kind::Polyline:
            return hit_polygon(s, px, py);
    }
    return false;
}

/// @brief 将文本解析为浮点；解析失败（或前导 '+' 等不可解析形式）返回 std::nullopt。
[[nodiscard]] auto try_parse_float(const std::string &num) -> std::optional<float> {
    if (num.empty()) {
        return std::nullopt;
    }
    // std::from_chars 不接受前导 '+'，这里与 std::stof 行为对齐（用 string_view 切片避免裸指针算术）。
    const std::string_view sv{num};
    const std::string_view body = sv.front() == '+' ? sv.substr(1) : sv;
    const char *const data = body.data();
    const char *const last = std::next(data, static_cast<std::ptrdiff_t>(body.size()));
    float value = 0.0F;
    const auto res = std::from_chars(data, last, value);
    if (res.ec != std::errc() || res.ptr != last) {
        return std::nullopt;
    }
    return value;
}

/// @brief 解析 points="x1,y1 x2,y2 ..."（逗号/空白分隔均可）。
[[nodiscard]] auto parse_points(const std::string &s) -> std::vector<float> {
    std::vector<float> out;
    std::string num;
    for (const char ch : s) {
        if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '+' || ch == 'e' || ch == 'E') {
            num.push_back(ch);
        } else if (!num.empty()) {
            if (const auto v = try_parse_float(num)) {
                out.push_back(*v);
            }
            num.clear();
        }
    }
    if (!num.empty()) {
        if (const auto v = try_parse_float(num)) {
            out.push_back(*v);
        }
    }
    if (out.size() % 2 != 0) {
        out.pop_back();
    }
    return out;
}

/// @brief 仿射矩阵（SVG 用户坐标 → 画布坐标）：x' = a*x + c*y + e，y' = b*x + d*y + f。
struct Matrix {
    float a = 1.0F;
    float b = 0.0F;
    float c = 0.0F;
    float d = 1.0F;
    float e = 0.0F;
    float f = 0.0F;
};

/// @brief 矩阵乘法：先 `n` 后 `m`（对应 SVG 变换表从左到右逐项复合）。
/// @param m 左矩阵。
/// @param n 右矩阵。
/// @return m * n。
[[nodiscard]] auto matrix_mul(const Matrix &m, const Matrix &n) -> Matrix {
    return Matrix{.a = (m.a * n.a) + (m.c * n.b),
                  .b = (m.b * n.a) + (m.d * n.b),
                  .c = (m.a * n.c) + (m.c * n.d),
                  .d = (m.b * n.c) + (m.d * n.d),
                  .e = (m.a * n.e) + (m.c * n.f) + m.e,
                  .f = (m.b * n.e) + (m.d * n.f) + m.f};
}

/// @brief 矩阵是否为单位阵（单位阵走原形状路径，保留 rect 圆角等精确几何）。
[[nodiscard]] auto matrix_identity(const Matrix &m) -> bool {
    return m.a == 1.0F && m.b == 0.0F && m.c == 0.0F && m.d == 1.0F && m.e == 0.0F && m.f == 0.0F;
}

/// @brief 变换一个点。
/// @param m 矩阵。
/// @param x 输入 x。
/// @param y 输入 y。
/// @return 变换后的点（x 在 first，y 在 second）。
[[nodiscard]] auto matrix_point(const Matrix &m, float x, float y) -> std::pair<float, float> {
    return {(m.a * x) + (m.c * y) + m.e, (m.b * x) + (m.d * y) + m.f};
}

/// @brief 分组继承的呈现属性（`<g>` 上的 fill / stroke / stroke-width）。
struct Style {
    std::optional<SvgColor> fill;  ///< 已表态的填充色（含显式 none）
    std::optional<SvgColor> stroke;  ///< 已表态的描边色（含显式 none）
    std::optional<float> stroke_width;  ///< 已表态的描边宽度
};

/// @brief 从标签读取呈现属性并覆盖到继承样式。
/// @param tag 标签文本。
/// @param inherited 继承样式（父分组链的合并结果）。
/// @return 合并后的样式。
[[nodiscard]] auto style_of(const std::string &tag, const Style &inherited) -> Style {
    Style s = inherited;
    const std::string fill = attr_of(tag, "fill");
    if (!fill.empty()) {
        s.fill = parse_color(fill);
    }
    const std::string stroke = attr_of(tag, "stroke");
    if (!stroke.empty()) {
        s.stroke = parse_color(stroke);
    }
    const std::string width = attr_of(tag, "stroke-width");
    if (!width.empty()) {
        s.stroke_width = attr_f(tag, "stroke-width", 1.0F);
    }
    return s;
}

/// @brief 把生效样式落到形状：缺省 fill=black（line 除外）、line 缺省描边黑、描边宽度缺省 1。
auto apply_style(const Style &style, Shape &s) -> void {
    if (style.fill.has_value()) {
        s.fill = *style.fill;
    } else {
        s.fill = s.kind == Shape::Kind::Line ? SvgColor{} : parse_color("black");
    }
    s.stroke = style.stroke.value_or(SvgColor{});
    if (s.kind == Shape::Kind::Line && s.stroke.none) {
        s.stroke = parse_color("black");
    }
    s.sw = style.stroke_width.value_or(1.0F);
}

/// @brief 读一个数字（支持指数）；失败返回 false 且不推进游标。
[[nodiscard]] auto read_number(const std::string &s, std::size_t &i, float &out) -> bool {
    // 前导分隔符（空白与逗号）：path 的坐标对之间允许任意分隔，'10-5' 的负号本身也充当分隔。
    while (i < s.size()) {
        const char ch = s.at(i);
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == ',') {
            ++i;
            continue;
        }
        break;
    }
    std::size_t begin = i;
    bool seen_digit = false;
    if (i < s.size() && (s.at(i) == '-' || s.at(i) == '+')) {
        ++i;
    }
    while (i < s.size()) {
        const char ch = s.at(i);
        if (ch >= '0' && ch <= '9') {
            seen_digit = true;
            ++i;
            continue;
        }
        if (ch == '.') {
            ++i;
            continue;
        }
        if ((ch == 'e' || ch == 'E') && seen_digit && i + 1 < s.size()) {
            ++i;
            if (s.at(i) == '+' || s.at(i) == '-') {
                ++i;
            }
            continue;
        }
        break;
    }
    if (!seen_digit) {
        i = begin;
        return false;
    }
    const auto v = try_parse_float(s.substr(begin, i - begin));
    if (!v.has_value()) {
        return false;
    }
    out = *v;
    return true;
}

/// @brief 跳过分隔符（空白与逗号）。
auto skip_separators(const std::string &s, std::size_t &i) -> void {
    while (i < s.size() &&
           (s.at(i) == ' ' || s.at(i) == '\t' || s.at(i) == '\n' || s.at(i) == '\r' || s.at(i) == ',')) {
        ++i;
    }
}

/// @brief 解析 `transform` 列表（translate/scale/rotate/matrix/skewX/skewY），无法解析项忽略。
/// @param text 属性值。
/// @return 复合矩阵（左到右逐项相乘，与 SVG 语义一致）。
[[nodiscard]] auto parse_transform(const std::string &text) -> Matrix {
    Matrix m;
    std::size_t i = 0;
    while (true) {
        skip_separators(text, i);
        if (i >= text.size()) {
            break;
        }
        std::size_t name_end = i;
        while (name_end < text.size() && ((text.at(name_end) >= 'a' && text.at(name_end) <= 'z') ||
                                          (text.at(name_end) >= 'A' && text.at(name_end) <= 'Z'))) {
            ++name_end;
        }
        const std::string name = text.substr(i, name_end - i);
        i = name_end;
        skip_separators(text, i);
        if (i >= text.size() || text.at(i) != '(') {
            break;  // 形态不合法：放弃剩余项（降级不失败）
        }
        ++i;
        std::vector<float> args;
        while (true) {
            skip_separators(text, i);
            if (i >= text.size() || text.at(i) == ')') {
                ++i;
                break;
            }
            float v = 0.0F;
            if (!read_number(text, i, v)) {
                ++i;  // 跳过无法识别的字符，避免死循环
                continue;
            }
            args.push_back(v);
        }
        Matrix op;
        if (name == "translate" && !args.empty()) {
            op = Matrix{.e = args.at(0), .f = args.size() > 1 ? args.at(1) : 0.0F};
        } else if (name == "scale" && !args.empty()) {
            const float sy = args.size() > 1 ? args.at(1) : args.at(0);
            op = Matrix{.a = args.at(0), .d = sy};
        } else if (name == "rotate" && !args.empty()) {
            const float rad = args.at(0) * AURORA_SVG_DEG_TO_RAD;
            const float cs = std::cos(rad);
            const float sn = std::sin(rad);
            Matrix rot{.a = cs, .b = sn, .c = -sn, .d = cs};
            if (args.size() >= 3) {
                // 绕指定点旋转：T(cx,cy) * R * T(-cx,-cy)
                const Matrix to{.e = args.at(1), .f = args.at(2)};
                const Matrix back{.e = -args.at(1), .f = -args.at(2)};
                op = matrix_mul(matrix_mul(to, rot), back);
            } else {
                op = rot;
            }
        } else if (name == "matrix" && args.size() >= 6) {
            op = Matrix{
                .a = args.at(0), .b = args.at(1), .c = args.at(2), .d = args.at(3), .e = args.at(4), .f = args.at(5)};
        } else if (name == "skewX" && !args.empty()) {
            op = Matrix{.c = std::tan(args.at(0) * AURORA_SVG_DEG_TO_RAD)};
        } else if (name == "skewY" && !args.empty()) {
            op = Matrix{.b = std::tan(args.at(0) * AURORA_SVG_DEG_TO_RAD)};
        }
        m = matrix_mul(m, op);
    }
    return m;
}

/// @brief 一条子路径：展平后的点列与闭合标记。
struct SubPath {
    std::vector<float> pts;  ///< x,y 交替
    bool closed = false;  ///< Z 收口
};

/// @brief 按设备空间展平长度自适应段数：段数 ≈ 3·√extent（弦高随尺寸平方收敛），钳 [8,128]。
/// @param extent_px 曲线/弧在输出像素下的展平长度估计。
/// @return 展平段数。
[[nodiscard]] auto segments_for_extent(float extent_px) -> int {
    const auto n = static_cast<int>(std::ceil(std::sqrt(std::max(extent_px, 0.0F)) * 3.0F));
    return std::clamp(n, 8, AURORA_SVG_MAX_SEGMENTS);
}

/// @brief 把三次贝塞尔展平为折线（段数随设备尺寸自适应：控制多边形长 × 缩放）。
auto flatten_cubic(SubPath &sub, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3,
                   float scale) -> void {
    const float extent =
        (std::hypot(x1 - x0, y1 - y0) + std::hypot(x2 - x1, y2 - y1) + std::hypot(x3 - x2, y3 - y2)) * scale;
    const int segments = segments_for_extent(extent);
    for (int k = 1; k <= segments; ++k) {
        const float t = static_cast<float>(k) / static_cast<float>(segments);
        const float u = 1.0F - t;
        const float b0 = u * u * u;
        const float b1 = 3.0F * u * u * t;
        const float b2 = 3.0F * u * t * t;
        const float b3 = t * t * t;
        sub.pts.push_back((b0 * x0) + (b1 * x1) + (b2 * x2) + (b3 * x3));
        sub.pts.push_back((b0 * y0) + (b1 * y1) + (b2 * y2) + (b3 * y3));
    }
}

/// @brief 把二次贝塞尔展平为折线（段数随设备尺寸自适应）。
auto flatten_quad(SubPath &sub, float x0, float y0, float x1, float y1, float x2, float y2, float scale) -> void {
    const float extent = (std::hypot(x1 - x0, y1 - y0) + std::hypot(x2 - x1, y2 - y1)) * scale;
    const int segments = segments_for_extent(extent);
    for (int k = 1; k <= segments; ++k) {
        const float t = static_cast<float>(k) / static_cast<float>(segments);
        const float u = 1.0F - t;
        sub.pts.push_back((u * u * x0) + (2.0F * u * t * x1) + (t * t * x2));
        sub.pts.push_back((u * u * y0) + (2.0F * u * t * y1) + (t * t * y2));
    }
}

/// @brief 把椭圆弧展平为折线（SVG 附录 F.6.5/F.6.6：端点 → 中心参数化，含半径越界修正）。
/// @param sub 目标子路径（追加点列，末点精确落在终点上）。
/// @param x0 起点 x（用户坐标）。
/// @param y0 起点 y。
/// @param rx 弧横半径（取绝对值；0 退化为直线）。
/// @param ry 弧纵半径。
/// @param rot_deg x 轴旋转角（度）。
/// @param large 大弧标志（large-arc-flag）。
/// @param sweep 扫描方向标志（sweep-flag，true = 角度递增方向）。
/// @param x1 终点 x。
/// @param y1 终点 y。
/// @param scale 设备像素 / 用户单位（段数自适应用）。
auto flatten_arc(SubPath &sub, float x0, float y0, float rx, float ry, float rot_deg, bool large, bool sweep, float x1,
                 float y1, float scale) -> void {
    const auto line_to_end = [&]() -> void {
        sub.pts.push_back(x1);
        sub.pts.push_back(y1);
    };
    if ((x0 == x1 && y0 == y1) || rx == 0.0F || ry == 0.0F) {
        if (x0 != x1 || y0 != y1) {
            line_to_end();  // 半径为 0：按 SVG 规范退化为直线
        }
        return;
    }
    rx = std::abs(rx);
    ry = std::abs(ry);
    const float phi = rot_deg * AURORA_SVG_DEG_TO_RAD;
    const float cs = std::cos(phi);
    const float sn = std::sin(phi);
    // F.6.5.1：起点/终点差旋到弧自身坐标系。
    const float dx2 = (x0 - x1) * 0.5F;
    const float dy2 = (y0 - y1) * 0.5F;
    const float x1p = (cs * dx2) + (sn * dy2);
    const float y1p = (-sn * dx2) + (cs * dy2);
    // F.6.6.2：半径不足以跨接两端点时按比例放大。
    const float lambda = ((x1p * x1p) / (rx * rx)) + ((y1p * y1p) / (ry * ry));
    if (lambda > 1.0F) {
        const float k = std::sqrt(lambda);
        rx *= k;
        ry *= k;
    }
    // F.6.5.2：弧坐标系下的圆心。
    const float rx2 = rx * rx;
    const float ry2 = ry * ry;
    const float num = (rx2 * ry2) - (rx2 * y1p * y1p) - (ry2 * x1p * x1p);
    const float den = (rx2 * y1p * y1p) + (ry2 * x1p * x1p);
    float co = den > 0.0F ? std::sqrt(std::max(0.0F, num / den)) : 0.0F;
    if (large == sweep) {
        co = -co;
    }
    const float cxp = co * ((rx * y1p) / ry);
    const float cyp = -co * ((ry * x1p) / rx);
    // F.6.5.3：圆心旋回用户坐标系。
    const float ccx = (cs * cxp) - (sn * cyp) + ((x0 + x1) * 0.5F);
    const float ccy = (sn * cxp) + (cs * cyp) + ((y0 + y1) * 0.5F);
    // F.6.5.5/F.6.5.6：起始角与扫过角。
    const auto angle_between = [](float ux, float uy, float vx, float vy) -> float {
        const float len = std::sqrt(((ux * ux) + (uy * uy)) * ((vx * vx) + (vy * vy)));
        const float a = len > 0.0F ? std::acos(std::clamp(((ux * vx) + (uy * vy)) / len, -1.0F, 1.0F)) : 0.0F;
        return ((ux * vy) - (uy * vx)) < 0.0F ? -a : a;
    };
    const float ux = (x1p - cxp) / rx;
    const float uy = (y1p - cyp) / ry;
    const float vx = (-x1p - cxp) / rx;
    const float vy = (-y1p - cyp) / ry;
    const float theta1 = angle_between(1.0F, 0.0F, ux, uy);
    float dtheta = angle_between(ux, uy, vx, vy);
    if (!sweep && dtheta > 0.0F) {
        dtheta -= AURORA_SVG_TAU;
    } else if (sweep && dtheta < 0.0F) {
        dtheta += AURORA_SVG_TAU;
    }
    const int segments = segments_for_extent(std::max(rx, ry) * std::abs(dtheta) * scale);
    for (int k = 1; k < segments; ++k) {
        const float t = theta1 + (dtheta * (static_cast<float>(k) / static_cast<float>(segments)));
        const float ex = rx * std::cos(t);
        const float ey = ry * std::sin(t);
        sub.pts.push_back(ccx + (cs * ex) - (sn * ey));
        sub.pts.push_back(ccy + (sn * ex) + (cs * ey));
    }
    line_to_end();  // 末点精确落终点，避免三角累积误差
}

/// @brief 解析 `d` 属性为若干子路径（M/L/H/V/C/S/Q/T/A/Z；A 为真椭圆弧展平，段数随设备尺寸自适应）。
/// @param d path 数据。
/// @param scale 设备像素 / 用户单位（曲线/弧展平段数自适应用）。
/// @return 展平后的子路径表（总点数超防御上限时截断降级）。
[[nodiscard]] auto flatten_path(const std::string &d, float scale) -> std::vector<SubPath> {
    std::vector<SubPath> subs;
    SubPath cur;
    std::size_t total_pts = 0;  // 已收口子路径的点数（防御上限对账用）
    float cx = 0.0F;
    float cy = 0.0F;
    float startx = 0.0F;
    float starty = 0.0F;
    float last_ctrl_x = 0.0F;  // 上一段曲线的末控制点（S/T 反射用）
    float last_ctrl_y = 0.0F;
    char prev_cmd = 0;
    char cmd = 0;
    std::size_t i = 0;
    const auto push = [&](float x, float y) {
        cur.pts.push_back(x);
        cur.pts.push_back(y);
        cx = x;
        cy = y;
    };
    const auto read_flag = [&](bool &flag) -> bool {
        skip_separators(d, i);
        if (i >= d.size() || (d.at(i) != '0' && d.at(i) != '1')) {
            return false;
        }
        flag = d.at(i) == '1';
        ++i;
        return true;
    };
    while (true) {
        if ((total_pts + (cur.pts.size() / 2)) >= AURORA_MAX_PATH_POINTS) {
            break;  // 点数防线：截断降级（SVG 属不可信输入）
        }
        skip_separators(d, i);
        if (i >= d.size()) {
            break;
        }
        const char ch = d.at(i);
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
            cmd = ch;
            ++i;
            if (cmd == 'Z' || cmd == 'z') {
                if (!cur.pts.empty()) {
                    cur.closed = true;
                    if (cur.pts.size() >= 4) {
                        cur.pts.push_back(startx);
                        cur.pts.push_back(starty);
                    }
                    total_pts += cur.pts.size() / 2;
                    subs.push_back(std::move(cur));
                    cur = SubPath{};
                }
                cx = startx;
                cy = starty;
                prev_cmd = cmd;
                continue;
            }
            if (cmd == 'M' || cmd == 'm') {
                // 新的子路径起点
                if (!cur.pts.empty()) {
                    total_pts += cur.pts.size() / 2;
                    subs.push_back(std::move(cur));
                    cur = SubPath{};
                }
                float x = 0.0F;
                float y = 0.0F;
                if (!read_number(d, i, x) || !read_number(d, i, y)) {
                    break;
                }
                if (cmd == 'm') {
                    x += cx;
                    y += cy;
                }
                startx = x;
                starty = y;
                push(x, y);
                cmd = (cmd == 'm') ? 'l' : 'L';  // 后续坐标对按 lineto 解释
                prev_cmd = 'M';
                continue;
            }
            continue;
        }
        // 隐式重复上一个命令（SVG 允许省略连续同型命令的字母）
        float x1 = 0.0F;
        float y1 = 0.0F;
        float x2 = 0.0F;
        float y2 = 0.0F;
        switch (cmd) {
            case 'L':
            case 'l': {
                if (!read_number(d, i, x1) || !read_number(d, i, y1)) {
                    return subs;
                }
                push(cmd == 'l' ? cx + x1 : x1, cmd == 'l' ? cy + y1 : y1);
                break;
            }
            case 'H':
            case 'h': {
                if (!read_number(d, i, x1)) {
                    return subs;
                }
                push(cmd == 'h' ? cx + x1 : x1, cy);
                break;
            }
            case 'V':
            case 'v': {
                if (!read_number(d, i, y1)) {
                    return subs;
                }
                push(cx, cmd == 'v' ? cy + y1 : y1);
                break;
            }
            case 'C':
            case 'c': {
                float c1x = 0.0F;
                float c1y = 0.0F;
                if (!read_number(d, i, c1x) || !read_number(d, i, c1y) || !read_number(d, i, x1) ||
                    !read_number(d, i, y1) || !read_number(d, i, x2) || !read_number(d, i, y2)) {
                    return subs;
                }
                if (cmd == 'c') {
                    c1x += cx;
                    c1y += cy;
                    x1 += cx;
                    y1 += cy;
                    x2 += cx;
                    y2 += cy;
                }
                flatten_cubic(cur, cx, cy, c1x, c1y, x1, y1, x2, y2, scale);
                last_ctrl_x = x1;
                last_ctrl_y = y1;
                cx = x2;
                cy = y2;
                break;
            }
            case 'S':
            case 's': {
                if (!read_number(d, i, x1) || !read_number(d, i, y1) || !read_number(d, i, x2) ||
                    !read_number(d, i, y2)) {
                    return subs;
                }
                float c1x = cx;
                float c1y = cy;
                if (prev_cmd == 'C' || prev_cmd == 'c' || prev_cmd == 'S' || prev_cmd == 's') {
                    c1x = (2.0F * cx) - last_ctrl_x;
                    c1y = (2.0F * cy) - last_ctrl_y;
                }
                if (cmd == 's') {
                    x1 += cx;
                    y1 += cy;
                    x2 += cx;
                    y2 += cy;
                }
                flatten_cubic(cur, cx, cy, c1x, c1y, x1, y1, x2, y2, scale);
                last_ctrl_x = x1;
                last_ctrl_y = y1;
                cx = x2;
                cy = y2;
                break;
            }
            case 'Q':
            case 'q': {
                if (!read_number(d, i, x1) || !read_number(d, i, y1) || !read_number(d, i, x2) ||
                    !read_number(d, i, y2)) {
                    return subs;
                }
                if (cmd == 'q') {
                    x1 += cx;
                    y1 += cy;
                    x2 += cx;
                    y2 += cy;
                }
                flatten_quad(cur, cx, cy, x1, y1, x2, y2, scale);
                last_ctrl_x = x1;
                last_ctrl_y = y1;
                cx = x2;
                cy = y2;
                break;
            }
            case 'T':
            case 't': {
                if (!read_number(d, i, x1) || !read_number(d, i, y1)) {
                    return subs;
                }
                float qx = cx;
                float qy = cy;
                if (prev_cmd == 'Q' || prev_cmd == 'q' || prev_cmd == 'T' || prev_cmd == 't') {
                    qx = (2.0F * cx) - last_ctrl_x;
                    qy = (2.0F * cy) - last_ctrl_y;
                }
                if (cmd == 't') {
                    x1 += cx;
                    y1 += cy;
                }
                flatten_quad(cur, cx, cy, qx, qy, x1, y1, scale);
                last_ctrl_x = qx;
                last_ctrl_y = qy;
                cx = x1;
                cy = y1;
                break;
            }
            case 'A':
            case 'a': {
                // 椭圆弧：端点 → 中心参数化真弧展平（flags 按单字符读，容忍无分隔符写法）。
                float rx = 0.0F;
                float ry = 0.0F;
                float rot = 0.0F;
                bool large = false;
                bool sweep = false;
                if (!read_number(d, i, rx) || !read_number(d, i, ry) || !read_number(d, i, rot) || !read_flag(large) ||
                    !read_flag(sweep) || !read_number(d, i, x1) || !read_number(d, i, y1)) {
                    return subs;
                }
                const float ex = cmd == 'a' ? cx + x1 : x1;
                const float ey = cmd == 'a' ? cy + y1 : y1;
                flatten_arc(cur, cx, cy, rx, ry, rot, large, sweep, ex, ey, scale);
                cx = ex;
                cy = ey;
                break;
            }
            default:
                // 未知命令：跳过该数字，避免原地打转
                if (!read_number(d, i, x1)) {
                    ++i;
                }
                break;
        }
        prev_cmd = cmd;
    }
    if (!cur.pts.empty()) {
        subs.push_back(std::move(cur));
    }
    return subs;
}

/// @brief 把一个形状按矩阵变换后写入输出表（非单位阵时统一折成折线，避免丢几何）。
/// @param s 源形状（单位阵时原样保留）。
/// @param style 生效样式。
/// @param m 变换矩阵。
/// @param out 输出形状表。
/// @param scale 设备像素 / 用户单位（折线段数自适应用）。
auto emit_shape(Shape s, const Style &style, const Matrix &m, std::vector<Shape> &out, float scale) -> void {
    apply_style(style, s);
    if (matrix_identity(m)) {
        out.push_back(std::move(s));
        return;
    }
    // 矩阵的最大奇异值估计（行列缩放上限）：与 viewBox 缩放相乘得设备像素密度。
    const float mscale = std::sqrt(std::max((m.a * m.a) + (m.b * m.b), (m.c * m.c) + (m.d * m.d)));
    auto polygon_from = [&](std::vector<float> pts) {
        Shape p;
        p.kind = Shape::Kind::Polygon;
        p.pts = std::move(pts);
        p.fill = s.fill;
        p.stroke = s.stroke;
        p.sw = s.sw;
        for (std::size_t k = 0; k + 1 < p.pts.size(); k += 2) {
            const auto pt = matrix_point(m, p.pts.at(k), p.pts.at(k + 1));
            p.pts.at(k) = pt.first;
            p.pts.at(k + 1) = pt.second;
        }
        out.push_back(std::move(p));
    };
    switch (s.kind) {
        case Shape::Kind::Rect: {
            std::vector<float> pts;
            if (s.rx > 0.0F && s.ry > 0.0F && s.w > 0.0F && s.h > 0.0F) {
                // 圆角矩形折线化保留圆角：四角各取四分之一椭圆（段数随设备尺寸自适应）。
                const float rx = std::min(s.rx, s.w * 0.5F);
                const float ry = std::min(s.ry, s.h * 0.5F);
                const int corner =
                    std::max(2, segments_for_extent(AURORA_SVG_TAU * std::max(rx, ry) * mscale * scale) / 4);
                const auto corner_pts = [&](float ccx, float ccy, float a0) {
                    for (int k = 0; k <= corner; ++k) {
                        const float ang =
                            a0 + ((AURORA_SVG_TAU * 0.25F) * (static_cast<float>(k) / static_cast<float>(corner)));
                        pts.push_back(ccx + (rx * std::cos(ang)));
                        pts.push_back(ccy + (ry * std::sin(ang)));
                    }
                };
                corner_pts(s.x + s.w - rx, s.y + ry, -AURORA_SVG_TAU * 0.25F);  // 右上
                corner_pts(s.x + s.w - rx, s.y + s.h - ry, 0.0F);  // 右下
                corner_pts(s.x + rx, s.y + s.h - ry, AURORA_SVG_TAU * 0.25F);  // 左下
                corner_pts(s.x + rx, s.y + ry, AURORA_SVG_TAU * 0.5F);  // 左上
            } else {
                pts = {s.x, s.y, s.x + s.w, s.y, s.x + s.w, s.y + s.h, s.x, s.y + s.h};
            }
            polygon_from(std::move(pts));
            break;
        }
        case Shape::Kind::Circle:
        case Shape::Kind::Ellipse: {
            const float rx = s.r;
            const float ry = s.kind == Shape::Kind::Circle ? s.r : s.ry;
            const int segments = segments_for_extent(AURORA_SVG_TAU * std::max(rx, ry) * mscale * scale);
            std::vector<float> pts;
            pts.reserve(static_cast<std::size_t>(segments) * 2U);
            for (int k = 0; k < segments; ++k) {
                const float ang = (AURORA_SVG_TAU * static_cast<float>(k)) / static_cast<float>(segments);
                pts.push_back(s.cx + (rx * std::cos(ang)));
                pts.push_back(s.cy + (ry * std::sin(ang)));
            }
            polygon_from(std::move(pts));
            break;
        }
        case Shape::Kind::Line: {
            const auto p1 = matrix_point(m, s.x1, s.y1);
            const auto p2 = matrix_point(m, s.x2, s.y2);
            s.x1 = p1.first;
            s.y1 = p1.second;
            s.x2 = p2.first;
            s.y2 = p2.second;
            out.push_back(std::move(s));
            break;
        }
        case Shape::Kind::Polygon:
        case Shape::Kind::Polyline: {
            for (std::size_t k = 0; k + 1 < s.pts.size(); k += 2) {
                const auto pt = matrix_point(m, s.pts.at(k), s.pts.at(k + 1));
                s.pts.at(k) = pt.first;
                s.pts.at(k + 1) = pt.second;
            }
            out.push_back(std::move(s));
            break;
        }
    }
}

/// @brief 解析单个标签为形状（含 `<path>` 展平）；不支持的标签返回空表（跳过降级）。
/// @param tag 标签文本。
/// @param style 继承样式（分组链合并结果）。
/// @param parent 分组链复合矩阵（叶子自身 `transform` 在本函数内再复合）。
/// @param scale 设备像素 / 用户单位（曲线/弧/折线段数自适应用）。
/// @return 本标签产出的形状表（path 可产出多条子路径）。
[[nodiscard]] auto parse_one_tag(const std::string &tag, const Style &style, const Matrix &parent, float scale)
    -> std::vector<Shape> {
    std::vector<Shape> out;
    const Style eff = style_of(tag, style);
    // 叶子自身的 `transform` 先复合到分组矩阵上，再参与形状变换。
    const Matrix m = [&] {
        const std::string tr = attr_of(tag, "transform");
        return tr.empty() ? parent : matrix_mul(parent, parse_transform(tr));
    }();
    Shape s;
    if (tag.starts_with("<rect")) {
        s.kind = Shape::Kind::Rect;
        s.x = attr_f(tag, "x");
        s.y = attr_f(tag, "y");
        s.w = attr_f(tag, "width");
        s.h = attr_f(tag, "height");
        s.rx = attr_f(tag, "rx");
        s.ry = attr_f(tag, "ry");
        // SVG 口径：只给其一时另一轴取同值（rx/ry 互补）。
        if (s.rx <= 0.0F) {
            s.rx = s.ry;
        }
        if (s.ry <= 0.0F) {
            s.ry = s.rx;
        }
        emit_shape(std::move(s), eff, m, out, scale);
    } else if (tag.starts_with("<circle")) {
        s.kind = Shape::Kind::Circle;
        s.cx = attr_f(tag, "cx");
        s.cy = attr_f(tag, "cy");
        s.r = attr_f(tag, "r");
        emit_shape(std::move(s), eff, m, out, scale);
    } else if (tag.starts_with("<ellipse")) {
        s.kind = Shape::Kind::Ellipse;
        s.cx = attr_f(tag, "cx");
        s.cy = attr_f(tag, "cy");
        s.r = attr_f(tag, "rx");
        s.ry = attr_f(tag, "ry");
        emit_shape(std::move(s), eff, m, out, scale);
    } else if (tag.starts_with("<line")) {
        s.kind = Shape::Kind::Line;
        s.x1 = attr_f(tag, "x1");
        s.y1 = attr_f(tag, "y1");
        s.x2 = attr_f(tag, "x2");
        s.y2 = attr_f(tag, "y2");
        emit_shape(std::move(s), eff, m, out, scale);
    } else if (tag.starts_with("<polyline")) {
        s.kind = Shape::Kind::Polyline;
        s.pts = parse_points(attr_of(tag, "points"));
        emit_shape(std::move(s), eff, m, out, scale);
    } else if (tag.starts_with("<polygon")) {
        s.kind = Shape::Kind::Polygon;
        s.pts = parse_points(attr_of(tag, "points"));
        emit_shape(std::move(s), eff, m, out, scale);
    } else if (tag.starts_with("<path")) {
        for (SubPath &sub : flatten_path(attr_of(tag, "d"), scale)) {
            Shape p;
            p.kind = (sub.closed && sub.pts.size() >= 6) ? Shape::Kind::Polygon : Shape::Kind::Polyline;
            p.pts = std::move(sub.pts);
            emit_shape(std::move(p), eff, m, out, scale);
        }
    } else {
        return out;  // 未知/不支持标签（含渐变、defs）：跳过降级
    }
    return out;
}

/// @brief 抗锯齿子采样网格边长：每像素 8×8 = 64 个采样点，覆盖率 = 命中占比（64 级灰阶）。
constexpr int AURORA_SVG_AA_GRID = 8;

/// @brief 形状包围盒（用户坐标，含描边半宽外扩）：逐像素快速拒绝，外部像素不付采样成本。
struct Bounds {
    float x0 = 0.0F;
    float y0 = 0.0F;
    float x1 = 0.0F;
    float y1 = 0.0F;
};

/// @brief 计算形状包围盒：按 kinds 取几何极值，再按描边半宽外扩。
/// @param s 已应用样式的形状。
/// @return 含描边带的包围盒。
[[nodiscard]] auto shape_bounds(const Shape &s) -> Bounds {
    Bounds b;
    switch (s.kind) {
        case Shape::Kind::Rect:
            b = Bounds{.x0 = s.x, .y0 = s.y, .x1 = s.x + s.w, .y1 = s.y + s.h};
            break;
        case Shape::Kind::Circle:
            b = Bounds{.x0 = s.cx - s.r, .y0 = s.cy - s.r, .x1 = s.cx + s.r, .y1 = s.cy + s.r};
            break;
        case Shape::Kind::Ellipse:
            b = Bounds{.x0 = s.cx - s.r, .y0 = s.cy - s.ry, .x1 = s.cx + s.r, .y1 = s.cy + s.ry};
            break;
        case Shape::Kind::Line:
            b = Bounds{.x0 = std::min(s.x1, s.x2),
                       .y0 = std::min(s.y1, s.y2),
                       .x1 = std::max(s.x1, s.x2),
                       .y1 = std::max(s.y1, s.y2)};
            break;
        case Shape::Kind::Polygon:
        case Shape::Kind::Polyline: {
            if (!s.pts.empty()) {
                b.x0 = s.pts.at(0);
                b.x1 = s.pts.at(0);
                b.y0 = s.pts.at(1);
                b.y1 = s.pts.at(1);
                for (std::size_t k = 2; k + 1 < s.pts.size(); k += 2) {
                    b.x0 = std::min(b.x0, s.pts.at(k));
                    b.x1 = std::max(b.x1, s.pts.at(k));
                    b.y0 = std::min(b.y0, s.pts.at(k + 1));
                    b.y1 = std::max(b.y1, s.pts.at(k + 1));
                }
            }
            break;
        }
    }
    const float pad = s.stroke.none ? 0.0F : std::max(0.5F, s.sw * 0.5F);
    b.x0 -= pad;
    b.y0 -= pad;
    b.x1 += pad;
    b.y1 += pad;
    return b;
}

/// @brief source-over 混合（直 alpha）：把 src 色按覆盖率叠到目标像素上。
/// @param px 像素缓冲（RGBA8 直 alpha）。
/// @param off 目标像素首字节偏移。
/// @param c 源颜色。
/// @param coverage 覆盖率 [0,1]（子采样命中占比）。
auto blend_pixel(std::vector<std::uint8_t> &px, std::size_t off, const SvgColor &c, float coverage) -> void {
    const float sa = (static_cast<float>(c.a) / 255.0F) * coverage;
    if (sa <= 0.0F) {
        return;
    }
    const float da = static_cast<float>(px.at(off + 3)) / 255.0F;
    const float out_a = sa + (da * (1.0F - sa));
    if (out_a <= 0.0F) {
        return;
    }
    const auto channel = [&](std::uint8_t sc, std::uint8_t dc) -> std::uint8_t {
        const float v = ((static_cast<float>(sc) * sa) + (static_cast<float>(dc) * da * (1.0F - sa))) / out_a;
        return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0F, 255.0F)));
    };
    px.at(off) = channel(c.r, px.at(off));
    px.at(off + 1) = channel(c.g, px.at(off + 1));
    px.at(off + 2) = channel(c.b, px.at(off + 2));
    px.at(off + 3) = static_cast<std::uint8_t>(std::lround(out_a * 255.0F));
}

/// @brief 光栅化：逐像素映射回 SVG 用户坐标，后画的形状覆盖先画的；边缘像素超采样抗锯齿。
///
/// 每个形状先经包围盒快速拒绝；命中盒的像素做「中心 + 四角」五点探针：同类（全外 / 全填充 /
/// 全描边）即整像素取该类，探针分歧才细分 8×8 子采样按命中占比混合——内部与外部像素只付
/// 探针成本，超采样开销集中在边缘。细于探针间距的几何可能与旧单点采样一样被漏采（不回归）。
[[nodiscard]] auto rasterize(const std::vector<Shape> &shapes, int out_w, int out_h, float vb_x, float vb_y, float vb_w,
                             float vb_h) -> Image {
    Image img;
    img.width = out_w;
    img.height = out_h;
    img.pixels.assign(static_cast<std::size_t>(out_w) * out_h * 4, 0);  // 透明底
    std::vector<Bounds> bounds;
    bounds.reserve(shapes.size());
    for (const Shape &s : shapes) {
        bounds.push_back(shape_bounds(s));
    }
    const float sx = vb_w / static_cast<float>(out_w);
    const float sy = vb_h / static_cast<float>(out_h);
    constexpr auto grid = static_cast<float>(AURORA_SVG_AA_GRID);
    constexpr float total = grid * grid;
    for (int py = 0; py < out_h; ++py) {
        for (int px = 0; px < out_w; ++px) {
            const float ux0 = vb_x + (static_cast<float>(px) * sx);
            const float uy0 = vb_y + (static_cast<float>(py) * sy);
            const float ux1 = ux0 + sx;
            const float uy1 = uy0 + sy;
            const std::size_t off = ((static_cast<std::size_t>(py) * out_w) + px) * 4;
            for (std::size_t si = 0; si < shapes.size(); ++si) {
                const Shape &s = shapes.at(si);
                const Bounds &b = bounds.at(si);
                if (ux1 < b.x0 || ux0 > b.x1 || uy1 < b.y0 || uy0 > b.y1) {
                    continue;  // 包围盒外：零采样成本
                }
                const bool can_fill = s.kind != Shape::Kind::Line && !s.fill.none;
                const bool can_stroke = !s.stroke.none;
                // 采样分类：0 未命中 / 1 填充 / 2 描边（描边压在填充之上，SVG 绘制顺序）。
                const auto classify = [&](float x, float y) -> int {
                    if (can_stroke && hit_stroke(s, x, y)) {
                        return 2;
                    }
                    if (can_fill && hit(s, x, y)) {
                        return 1;
                    }
                    return 0;
                };
                const float cx = (ux0 + ux1) * 0.5F;
                const float cy = (uy0 + uy1) * 0.5F;
                const int probe = classify(cx, cy);
                float fill_cov = 0.0F;
                float stroke_cov = 0.0F;
                if (probe == classify(ux0, uy0) && probe == classify(ux1, uy0) && probe == classify(ux0, uy1) &&
                    probe == classify(ux1, uy1)) {
                    // 五点一致：整像素按同一类处理；全描边时填充仍按中心探针近似（只对半透明描边可见）。
                    stroke_cov = probe == 2 ? 1.0F : 0.0F;
                    fill_cov = probe == 1 || (probe == 2 && can_fill && hit(s, cx, cy)) ? 1.0F : 0.0F;
                } else {
                    int n_fill = 0;
                    int n_stroke = 0;
                    for (int gy = 0; gy < AURORA_SVG_AA_GRID; ++gy) {
                        for (int gx = 0; gx < AURORA_SVG_AA_GRID; ++gx) {
                            const float x = ux0 + (((static_cast<float>(gx) + 0.5F) / grid) * sx);
                            const float y = uy0 + (((static_cast<float>(gy) + 0.5F) / grid) * sy);
                            if (can_stroke && hit_stroke(s, x, y)) {
                                ++n_stroke;
                            }
                            if (can_fill && hit(s, x, y)) {
                                ++n_fill;
                            }
                        }
                    }
                    fill_cov = static_cast<float>(n_fill) / total;
                    stroke_cov = static_cast<float>(n_stroke) / total;
                }
                // 先填充后描边：与逐采样点的画家顺序一致（描边盖填充）。
                if (fill_cov > 0.0F) {
                    blend_pixel(img.pixels, off, s.fill, fill_cov);
                }
                if (stroke_cov > 0.0F) {
                    blend_pixel(img.pixels, off, s.stroke, stroke_cov);
                }
            }
        }
    }
    return img;
}
}  // namespace

/// @brief 单文档形状数量上限：数万形状 × 8192² 逐像素命中测试构成 CPU/内存 DoS
/// （SVG 文件属不可信输入），超限直接拒绝解码。
constexpr std::size_t AURORA_MAX_SVG_SHAPES = 4096;

/// @brief viewBox 推导：viewBox 优先，否则 width/height 属性，缺省 64（与光栅化口径一致）。
/// @param doc SVG 文档文本。
/// @return 固有视口；非 SVG 文档或固有尺寸非法返回结构化错误。
[[nodiscard]] static auto read_view_box(const std::string &doc) -> Result<std::array<float, 4>> {
    const auto svg_pos = doc.find("<svg");
    if (svg_pos == std::string::npos) {
        return make_error_raw(ErrorCode::IOParseFailed, "load_image_svg: not an SVG document (no <svg> root)");
    }
    const auto svg_end = doc.find('>', svg_pos);
    const std::string root =
        doc.substr(svg_pos, svg_end == std::string::npos ? std::string::npos : svg_end - svg_pos + 1);
    float vb_x = 0.0F;
    float vb_y = 0.0F;
    float vb_w = 0.0F;
    float vb_h = 0.0F;
    const std::string vb = attr_of(root, "viewBox");
    if (!vb.empty()) {
        const auto nums = parse_points(vb);  // 复用数字扫描
        if (nums.size() >= 4) {
            vb_x = nums.at(0);
            vb_y = nums.at(1);
            vb_w = nums.at(2);
            vb_h = nums.at(3);
        }
    }
    if (vb_w <= 0.0F || vb_h <= 0.0F) {
        vb_w = attr_f(root, "width", 64.0F);
        vb_h = attr_f(root, "height", 64.0F);
        vb_x = 0.0F;
        vb_y = 0.0F;
    }
    if (vb_w <= 0.0F || vb_h <= 0.0F) {
        return make_error_raw(ErrorCode::LayoutInvalidConstraints, "load_image_svg: invalid intrinsic size");
    }
    return std::array<float, 4>{vb_x, vb_y, vb_w, vb_h};
}

/// @brief 解析全部支持的形状标签（文档序 = 绘制序）；`<g>` 维护样式与变换的继承栈。
/// @param doc SVG 文档文本。
/// @param dev_scale 设备像素 / 用户单位（曲线/弧/折线的展平段数按此自适应）。
/// @return 形状表；形状数超上限返回结构化错误。
[[nodiscard]] static auto parse_shape_list(const std::string &doc, float dev_scale) -> Result<std::vector<Shape>> {
    const auto svg_pos = doc.find("<svg");
    const auto svg_end = doc.find('>', svg_pos);
    std::vector<Shape> shapes;
    Style style;  // 当前分组合并样式
    Matrix matrix;  // 当前分组复合矩阵
    std::vector<Style> style_stack;
    std::vector<Matrix> matrix_stack;
    std::size_t cursor = svg_end == std::string::npos ? svg_pos : svg_end;
    while (true) {
        const auto lt = doc.find('<', cursor);
        if (lt == std::string::npos) {
            break;
        }
        const auto gt = doc.find('>', lt);
        if (gt == std::string::npos) {
            break;
        }
        const std::string tag = doc.substr(lt, gt - lt + 1);
        cursor = gt + 1;

        if (tag.starts_with("</g")) {
            if (!style_stack.empty()) {
                style = style_stack.back();
                style_stack.pop_back();
            }
            if (!matrix_stack.empty()) {
                matrix = matrix_stack.back();
                matrix_stack.pop_back();
            }
            continue;
        }
        const bool is_group = tag.size() > 2 && tag.at(0) == '<' && tag.at(1) == 'g' &&
                              (tag.at(2) == ' ' || tag.at(2) == '>' || tag.at(2) == '/');
        if (is_group) {
            const bool self_closing = tag.size() >= 2 && tag.at(tag.size() - 2) == '/';
            if (!self_closing) {
                // 自闭合 <g/> 不影响兄弟项
                style_stack.push_back(style);
                matrix_stack.push_back(matrix);
                style = style_of(tag, style);
                const std::string tr = attr_of(tag, "transform");
                if (!tr.empty()) {
                    matrix = matrix_mul(matrix, parse_transform(tr));
                }
            }
            continue;
        }

        std::vector<Shape> produced = parse_one_tag(tag, style, matrix, dev_scale);
        for (Shape &shape : produced) {
            shapes.push_back(std::move(shape));
            if (shapes.size() > AURORA_MAX_SVG_SHAPES) {
                return make_error_raw(ErrorCode::IOParseFailed, "load_image_svg: too many shapes (limit 4096)");
            }
        }
    }
    return shapes;
}

/// @brief 内部形状 → 公开描述符（`SvgColor::none` 折叠为 `Color{0,0,0,0}`）。
/// @param s 内部形状。
/// @return 公开形状描述符。
[[nodiscard]] static auto to_public_shape(const Shape &s) -> SvgShape {
    const auto pub_color = [](const SvgColor &c) -> Color {
        return c.none ? Color{0, 0, 0, 0} : Color{c.r, c.g, c.b, 255};
    };
    SvgShape out;
    out.stroke_width = s.sw;
    out.fill = pub_color(s.fill);
    out.stroke = pub_color(s.stroke);
    switch (s.kind) {
        case Shape::Kind::Rect:
            out.kind = SvgShape::Kind::Rect;
            out.x = s.x;
            out.y = s.y;
            out.w = s.w;
            out.h = s.h;
            out.rx = s.rx;
            out.ry = s.ry;
            break;
        case Shape::Kind::Circle:
            out.kind = SvgShape::Kind::Ellipse;
            out.cx = s.cx;
            out.cy = s.cy;
            out.r = s.r;
            out.ry = s.r;
            break;
        case Shape::Kind::Ellipse:
            out.kind = SvgShape::Kind::Ellipse;
            out.cx = s.cx;
            out.cy = s.cy;
            out.r = s.r;
            out.ry = s.ry;
            break;
        case Shape::Kind::Line:
            out.kind = SvgShape::Kind::Line;
            out.x1 = s.x1;
            out.y1 = s.y1;
            out.x2 = s.x2;
            out.y2 = s.y2;
            break;
        case Shape::Kind::Polygon:
            out.kind = SvgShape::Kind::Polygon;
            out.closed = true;
            out.pts = s.pts;
            break;
        case Shape::Kind::Polyline:
            out.kind = SvgShape::Kind::Polygon;
            out.closed = false;
            out.pts = s.pts;
            break;
    }
    return out;
}

auto parse_svg_shapes(const std::vector<std::uint8_t> &buf) -> Result<SvgShapeDoc> {
    const std::string doc(buf.begin(), buf.end());
    auto vb = read_view_box(doc);
    if (!vb.ok()) {
        return vb.error();
    }
    // 展平段数按固有尺寸自适应（dev_scale = 1）：绘制尺寸更小时段数只多不少。
    auto shapes = parse_shape_list(doc, 1.0F);
    if (!shapes.ok()) {
        return shapes.error();
    }
    SvgShapeDoc out_doc;
    out_doc.vb_x = vb.value().at(0);
    out_doc.vb_y = vb.value().at(1);
    out_doc.vb_w = vb.value().at(2);
    out_doc.vb_h = vb.value().at(3);
    out_doc.shapes.reserve(shapes.value().size());
    for (const Shape &s : shapes.value()) {
        out_doc.shapes.push_back(to_public_shape(s));
    }
    return out_doc;
}

auto load_image_svg(const std::vector<std::uint8_t> &buf, int target_w, int target_h) -> Result<Image> {
    const std::string doc(buf.begin(), buf.end());
    auto vb = read_view_box(doc);
    if (!vb.ok()) {
        return vb.error();
    }
    const float vb_x = vb.value().at(0);
    const float vb_y = vb.value().at(1);
    const float vb_w = vb.value().at(2);
    const float vb_h = vb.value().at(3);

    const int out_w = target_w > 0 ? target_w : static_cast<int>(std::lround(vb_w));
    const int out_h = target_h > 0 ? target_h : static_cast<int>(std::lround(vb_h));
    if (out_w <= 0 || out_h <= 0 || out_w > 8192 || out_h > 8192) {
        return make_error_raw(ErrorCode::LayoutSizeOutOfConstraints, "load_image_svg: output size out of range");
    }

    // 设备像素 / 用户单位：曲线/弧/折线的展平段数按此自适应（大图多段、小图少段）。
    const float dev_scale = std::max(static_cast<float>(out_w) / vb_w, static_cast<float>(out_h) / vb_h);
    auto shapes = parse_shape_list(doc, dev_scale);
    if (!shapes.ok()) {
        return shapes.error();
    }

    return rasterize(shapes.value(), out_w, out_h, vb_x, vb_y, vb_w, vb_h);
}
}  // namespace aurora::detail