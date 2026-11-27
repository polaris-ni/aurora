#include "aurora/render/painter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

#include "aurora/core/math.h"
#include "aurora/perf/counters.h"
#include "aurora/render/detail/frame_base.h"
#include "aurora/render/detail/gamma_lut.h"
#include "aurora/render/detail/paint_timing.h"
#include "aurora/render/detail/painter_simd.h"
#include "aurora/render/detail/painter_simd.inl"
#include "aurora/render/display_list.h"
#include "aurora/render/font_engine.h"
#include "aurora/render/glyph_emit.h"

// 【性能豁免说明】本 TU 自下一行起按区间豁免 `*-pro-bounds-*`（像素缓冲按裸指针逐通道步进与
// 变址）、`*-narrowing-*`（float→uint8 装配须与 SIMD 路径逐位一致，golden 测试逐位比对）、
// `*-use-auto`（热点里显式写出类型是自文档，改 auto 反而丢信息），理由与 painter_simd.inl 头部
// 一致。逐像素越界由裁剪交集（shrink_to_clips 与 set_pixel 矩形裁剪逐字一致）在区域边界保证。
// 名单是「删掉本区间后 clang-tidy 实测报出的检查集」，不是随手写的大桶 —— 区间曾以跨行列表书写，
// 被 clang-tidy 22 解析成空列表而豁免一切，盲点与修法见 codespec/CODING_STANDARDS.md §5.2。
// NOLINTBEGIN(*-pro-bounds-*, *-narrowing-*, *-use-auto)

namespace aurora {

namespace {
// 把逻辑 dp 矩形按 device pixel ratio 放大为物理像素矩形（几何绘制用）。
auto scale_rect(const Rect &r, float s) -> Rect {
    return Rect{.origin = Point{.x = r.origin.x * s, .y = r.origin.y * s},
                .size = Size{.width = r.size.width * s, .height = r.size.height * s}};
}

}  // namespace

// SIMD 双实现：标量参考与 SIMD 路径逐位一致。
// gamma LUT / 标量 golden 混合实现见 aurora/render/detail/gamma_lut.{h,cpp} 与 painter_simd.inl。
using aurora::detail::blend_linear_region;
using aurora::detail::blend_srgb_over;
using aurora::detail::blend_srgb_over_region;
using aurora::detail::blur_region;
using aurora::detail::g_gamma_tables;
using aurora::detail::gradient_linear_fill;
using aurora::detail::gradient_radial_fill;
using aurora::detail::image_bilinear_row;
using aurora::detail::ImageSample;
using aurora::detail::init_gamma_tables;
using aurora::detail::linear_to_srgb;

namespace {

// [性能排查] 各光栅热点耗时累加器（结构/计时器/访问器见 detail/paint_timing.h）。
// 性能排查累加器为跨函数共享的可变模块状态，设计为有意的命名空间级全局；见 paint_timing()/paint_timing_last()。
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
detail::PaintTiming g_pt;  // 当前帧累加器（aurora::g_pt）
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
detail::PaintTiming g_pt_last;  // 上一完成绘制帧快照

// 覆盖率恒为 1 的行区间整段写入：与 set_pixel 在「无圆角裁剪、coverage == 1」下逐位一致
// （不透明直写；半透明走与 set_pixel 同一批量混合）。row 指向该行区间首像素。
auto fill_opaque_span(std::uint8_t *row, int count, Color c) -> void {
    if (c.a == 255) {
        for (int i = 0; i < count; ++i) {
            std::uint8_t *p = row + (static_cast<std::size_t>(i) * 4U);
            p[0] = c.r;
            p[1] = c.g;
            p[2] = c.b;
            p[3] = 255;
        }
        return;
    }
    const float a = static_cast<float>(c.a) / 255.0F;
    blend_srgb_over_region(row, c.r, c.g, c.b, a, a, a, count);
}

// 覆盖率恒为 1 的横向区间整段写入：frame 为帧缓冲首像素，width 为缓冲宽（像素）。
auto fill_opaque_row(std::uint8_t *frame, int width, int y, int xa, int xb, Color c) -> void {
    if (xa >= xb) {
        return;
    }
    fill_opaque_span(
        frame + (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width)) + static_cast<std::size_t>(xa)) * 4U),
        xb - xa, c);
}

// 8 位 alpha → [0,1] 浮点查表：与逐像素 `v / 255.0F` 逐位相同（同一除法的常量折叠），
// 供 draw_image 缩放路径省掉每像素 4 次除法。
struct AlphaNormLut {
    std::array<float, 256> v{};
    constexpr AlphaNormLut() {
        for (std::size_t i = 0; i < v.size(); ++i) {
            v[i] = static_cast<float>(i) / 255.0F;
        }
    }
};
constexpr AlphaNormLut AURORA_ALPHA_NORM{};

/// @brief 缩放图像 SIMD 采样分块列数：把采样缓冲固定在栈上（每列 8 字节），整行按块连续处理。
constexpr int AURORA_IMAGE_ROW_CHUNK = 256;

}  // namespace

auto detail::paint_timing() -> detail::PaintTiming & { return g_pt; }
auto detail::paint_timing_last() -> const detail::PaintTiming & { return g_pt_last; }
auto detail::commit_paint_frame(bool drew) -> void {
    // 仅绘制帧覆盖快照；idle 帧（未进 paint 域）保留上一绘制帧快照，避免清零成零值污染。
    if (drew) {
        g_pt_last = g_pt;
    }
    // 保留滚动缓冲重录/合成累积计数（不随帧清零，用于归因占比）。
    const std::uint64_t r0 = g_pt.scroll_r_whole;
    const std::uint64_t r1 = g_pt.scroll_r_band;
    const std::uint64_t r2 = g_pt.scroll_r_reanchor;
    const std::uint64_t r3 = g_pt.scroll_r_blit;
    g_pt = detail::PaintTiming{};  // 当前帧清零，下帧从零计
    g_pt.scroll_r_whole = r0;
    g_pt.scroll_r_band = r1;
    g_pt.scroll_r_reanchor = r2;
    g_pt.scroll_r_blit = r3;
}

// [性能排查] 构建 JSON：把给定 PaintTiming 按 divisor 折算为每帧均值（divisor=1 即原始值）。
// scene 是「整段 widget 绘制」超集，故 total 仅累加非 scene 原子类别，避免重复计数。
static auto paint_timing_to_json(const detail::PaintTiming &t, double divisor) -> std::string {
    const double d = divisor > 0.0 ? divisor : 1.0;
    const double total = t.fill + t.text + t.shadow + t.gradient + t.image + t.blur + t.border + t.line + t.composite +
                         t.clear + t.shift + t.region + t.other;
    // glue = scene 内「非栅格」胶水耗时（树遍历 / DL 回放调度 / 修饰遍历 / 命令分发等）。
    // 各栅格原语已被逐位计入 total，故 glue = scene - total 即未归类的残留；夹紧到 ≥0
    // （HUD composite 在 scene 计时域外但已计入 composite，可能略减 residue，不影响归因）。
    const double glue = t.scene > total ? (t.scene - total) : 0.0;
    const auto f = [d](double v) -> std::string { return std::to_string(v / d); };
    std::string s = "{";
    s += "\"fill\":" + f(t.fill);
    s += ",\"text\":" + f(t.text);
    s += ",\"shadow\":" + f(t.shadow);
    s += ",\"gradient\":" + f(t.gradient);
    s += ",\"image\":" + f(t.image);
    s += ",\"blur\":" + f(t.blur);
    s += ",\"border\":" + f(t.border);
    s += ",\"line\":" + f(t.line);
    s += ",\"composite\":" + f(t.composite);
    s += ",\"clear\":" + f(t.clear);
    s += ",\"shift\":" + f(t.shift);
    s += ",\"region\":" + f(t.region);
    s += ",\"scene\":" + f(t.scene);
    s += ",\"glue\":" + f(glue);
    s += ",\"other\":" + f(t.other);
    s += ",\"total\":" + f(total);
    s += ",\"paint_nodes\":" + std::to_string(t.paint_nodes);
    s += ",\"dl_replays\":" + std::to_string(t.dl_replays);
    s += ",\"dl_records\":" + std::to_string(t.dl_records);
    s += ",\"scroll_r_whole\":" + std::to_string(t.scroll_r_whole);
    s += ",\"scroll_r_band\":" + std::to_string(t.scroll_r_band);
    s += ",\"scroll_r_reanchor\":" + std::to_string(t.scroll_r_reanchor);
    s += ",\"scroll_r_blit\":" + std::to_string(t.scroll_r_blit);
    s += "}";
    return s;
}

// [性能排查] 整个累计窗口的逐原语耗时（按 per_frame_divisor 折算每帧均值），读取后清零。
// 仅供 DEBUG 排查，不用于生产。
auto paint_primitive_timing_json(double per_frame_divisor) -> std::string {
    const std::string s = paint_timing_to_json(g_pt, per_frame_divisor);
    g_pt = detail::PaintTiming{};  // 读取后清零
    return s;
}

// [性能排查] 上一完成绘制帧的逐原语耗时（divisor=1，即该帧真实耗时），不重置。
// 用于每秒打印「代表性绘制帧」分解，避免 idle 帧零值污染与整秒/FPS 折算误差。
auto paint_primitive_timing_last_json() -> std::string { return paint_timing_to_json(g_pt_last, 1.0); }

auto paint_timing_scene_last() -> double { return g_pt.scene; }

// 给定扫描线 y，计算圆角矩形 SDF ≤ t 的 x 范围（半开区间 [x0, x1)）。
// 在此范围内 coverage 恒为 1.0（全覆写），可走快速路径跳过逐像素 sqrt。
// t = -0.5（anti_alias）或 0（硬边）对应 coverage == 1.0 的精确边界。
auto Painter::rounded_full_x_range(const ClipRegion &cr, int y, float t) -> std::pair<int, int> {
    const Rect &r = cr.rect;
    const float rad = std::min(cr.radius, std::min(r.size.width, r.size.height) * 0.5F);
    const float left = r.origin.x;
    const float right = r.right();
    const float top = r.origin.y;
    const float bottom = r.bottom();
    const float cx = (left + right) * 0.5F;
    const float cy = (top + bottom) * 0.5F;
    const float hw = (right - left) * 0.5F;
    const float hh = (bottom - top) * 0.5F;
    const float py = std::fabs(static_cast<float>(y) - cy) - hh + rad;
    const float rr = rad + t;  // 有效半径：AA 阈值把全覆写边界外扩 |t|
    if (py > rr) {
        return {0, 0};
    }
    float half_range = NAN;
    if (py <= 0.0F) {
        // 直边段：coverage==1 的精确边界是 |px| ≤ hw + t（t=-0.5 时收进半像素），
        // 用 hw 会把「覆盖率恰为 0.5」的边界列当成全覆写（整数锚点的圆角矩形左沿
        // 因此硬化一像素）。加 t 后与逐像素 SDF 逐位一致。
        half_range = hw + t;
    } else {
        const float disc = (rr * rr) - (py * py);
        if (disc < 0.0F) {
            return {0, 0};
        }
        half_range = hw - rad + std::sqrt(disc);
    }
    // 采样点是整数像素坐标：全覆写区为 |x−cx| ≤ half_range，故左界取 ceil
    // （首个落入区间的像素）、右界取 floor+1（末个落入者再加一，构成半开区间）。
    // 旧式右界用 ceil(cx+half_range)+1，当锚点非整数时会多含一个采样点——该点覆盖率
    // 恒小于 1，被误当全覆写会硬化边缘；此处按 floor 精确收口。
    int x0 = static_cast<int>(std::ceil(cx - half_range));
    int x1 = static_cast<int>(std::floor(cx + half_range)) + 1;
    x0 = std::max(x0, static_cast<int>(std::ceil(left)));
    x1 = std::min(x1, static_cast<int>(std::floor(right)) + 1);
    return {x0, x1};
}

// 逐像素原语的迭代范围收缩：与裁剪栈各矩形求交（物理像素，取整与 fill_rect 快路径/
// coverage 的 contains 含右/下边界语义像素级等价）。coverage 对任何裁剪区（含圆角）
// 先做 rect.contains 硬门槛，裁剪矩形外的像素必然写不进去——收缩只剔除必被丢弃的
// 迭代，结果逐位不变；部分脏区重绘（push_clip 脏矩形）下避免全屏逐像素白扫
// （全屏圆角背景/渐变/阴影在拖选帧扫全窗，大窗口下数十 ms/帧）。
auto Painter::shrink_to_clips(int &x0, int &y0, int &x1, int &y1) const -> bool {
    for (const ClipRegion &cr : clip_stack_) {
        x0 = std::max(x0, static_cast<int>(std::ceil(cr.rect.origin.x)));
        y0 = std::max(y0, static_cast<int>(std::ceil(cr.rect.origin.y)));
        x1 = std::min(x1, static_cast<int>(std::floor(cr.rect.right())) + 1);
        y1 = std::min(y1, static_cast<int>(std::floor(cr.rect.bottom())) + 1);
    }
    return x0 < x1 && y0 < y1;
}

auto Painter::rebuild_clip_bounds() -> void {
    // 与 coverage 的 `rect.contains` 门槛像素级等价：左/上取 ceil、右/下取 floor（含边界），
    // 各层取交即可把「每像素遍历裁剪栈」降为一次整数比较。
    clip_x0_ = 0;
    clip_y0_ = 0;
    clip_x1_ = width_ - 1;
    clip_y1_ = height_ - 1;
    for (const ClipRegion &cr : clip_stack_) {
        clip_x0_ = std::max(clip_x0_, static_cast<int>(std::ceil(cr.rect.origin.x)));
        clip_y0_ = std::max(clip_y0_, static_cast<int>(std::ceil(cr.rect.origin.y)));
        clip_x1_ = std::min(clip_x1_, static_cast<int>(std::floor(cr.rect.right())));
        clip_y1_ = std::min(clip_y1_, static_cast<int>(std::floor(cr.rect.bottom())));
    }
}

auto Painter::begin(int width, int height) -> void { begin_with_base(width, height, false); }

auto Painter::begin_with_base(int width, int height, bool skip_clear) -> void {
    // 逻辑 dp 尺寸 → 物理像素缓冲（高 DPI 清晰、1:1 贴窗口）。
    const int new_width = std::max(1, static_cast<int>(std::lround(width * scale_)));
    const int new_height = std::max(1, static_cast<int>(std::lround(height * scale_)));
    const std::size_t bytes = static_cast<size_t>(new_width) * static_cast<size_t>(new_height) * 4U;
    // 跳过清零的充分条件：缓冲尺寸与 scale 均未变（旧像素就是上帧同尺寸同 scale 的画面）、
    // 且容量吻合。调用方须保证紧接着以不透明底色铺满整块缓冲，否则会看到上帧残留。
    // 尺寸变化 / 首次分配（begin_scale_ == 0）/ set_scale 之后的首帧一律回到全零基底。
    const bool reusable =
        skip_clear && new_width == width_ && new_height == height_ && begin_scale_ == scale_ && pixels_.size() == bytes;
    width_ = new_width;
    height_ = new_height;
    begin_scale_ = scale_;
    if (!reusable) {
        pixels_.assign(bytes, 0);
    }
    // 新帧裁剪栈归零兜底：push/pop 由调用方配对，但若某处失衡（历史上曾因
    // push_clip_rounded 双压泄漏造成整窗白屏），不得跨帧扩散。
    clip_stack_.clear();
    has_rounded_clip_ = false;
    rebuild_clip_bounds();  // 裁剪交集缓存回到画布范围
    // gamma 表在帧起点统一就绪：逐像素原语（set_pixel / blend_subpixel）不再各自
    // 查 ready 标志，省掉每像素一次 acquire 语义的原子读 + 分支。
    init_gamma_tables();
}

namespace detail {
auto FrameBaseAccess::begin(Painter &painter, int width, int height, bool skip_clear) -> void {
    painter.begin_with_base(width, height, skip_clear);
}
}  // namespace detail

auto Painter::width() const -> int { return width_; }

auto Painter::height() const -> int { return height_; }

auto Painter::data() const -> const std::uint8_t * { return pixels_.data(); }

auto Painter::fill_rect(const Rect &r, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::FillRect;
        cmd.bounds = r;
        cmd.color = c;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    const Rect pr = scale_rect(r, scale_);
    int x0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.x)));
    int y0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.y)));
    int x1 = static_cast<int>(std::ceil(std::min(static_cast<float>(width_), pr.origin.x + pr.size.width)));
    int y1 = static_cast<int>(std::ceil(std::min(static_cast<float>(height_), pr.origin.y + pr.size.height)));
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(fill_rects, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    detail::PaintTimer guard{&g_pt.fill};
    // 快速路径命中即绘制并返回；否则 x0..y1 保持未裁剪交集，交由慢路径处理。
    if (fill_rect_fast_path(x0, y0, x1, y1, c)) {
        return;
    }
    fill_rect_slow_path(x0, y0, x1, y1, c);
}

auto Painter::fill_rect_fast_path(int &x0, int &y0, int &x1, int &y1, Color c) -> bool {
    // 行级快速路径：全局透明度为 1 且裁剪栈全为非圆角矩形时，把裁剪收缩进边界后
    // 整行写入，避免逐像素的裁剪栈遍历与浮点混合——全屏背景/容器底色/选区高亮
    // 都走此路径；最大化窗口（如 2560×1440 物理）下逐像素路径单次全屏填充 >10ms，
    // 每帧两次全屏填充（清屏 + 容器背景）即是拖选时选区高亮卡顿的主因。
    bool rect_clips_only = (global_alpha_ == 1.0);
    if (rect_clips_only) {
        for (const ClipRegion &cr : clip_stack_) {
            if (cr.rounded && cr.radius > 0.0F) {
                rect_clips_only = false;
                break;
            }
        }
    }
    if (!rect_clips_only) {
        return false;
    }

    // 与 coverage 的 contains 语义像素级等价：保留 x ∈ [ceil(origin.x), floor(right())]
    // （contains 含右/下边界），故上界为 floor(...)+1（半开）。
    for (const ClipRegion &cr : clip_stack_) {
        x0 = std::max(x0, static_cast<int>(std::ceil(cr.rect.origin.x)));
        y0 = std::max(y0, static_cast<int>(std::ceil(cr.rect.origin.y)));
        x1 = std::min(x1, static_cast<int>(std::floor(cr.rect.right())) + 1);
        y1 = std::min(y1, static_cast<int>(std::floor(cr.rect.bottom())) + 1);
    }
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, width_);
    y1 = std::min(y1, height_);
    if (x0 >= x1 || y0 >= y1) {
        return true;
    }
    const std::size_t row_bytes = static_cast<std::size_t>(x1 - x0) * 4U;
    std::uint8_t *first =
        pixels_.data() +
        (((static_cast<std::size_t>(y0) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) * 4U);
    if (c.a == 255) {
        // 不透明覆写：构造首行后其余行整行 memcpy（与 set_pixel 在 a=255 时结果一致）。
        for (int x = 0; x < x1 - x0; ++x) {
            first[(static_cast<std::size_t>(x) * 4U) + 0U] = c.r;
            first[(static_cast<std::size_t>(x) * 4U) + 1U] = c.g;
            first[(static_cast<std::size_t>(x) * 4U) + 2U] = c.b;
            first[(static_cast<std::size_t>(x) * 4U) + 3U] = 255;
        }
        for (int y = y0 + 1; y < y1; ++y) {
            std::memcpy(pixels_.data() + (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) +
                                           static_cast<std::size_t>(x0)) *
                                          4U),
                        first, row_bytes);
        }
    } else {
        // 半透明：走 SIMD 批量混合（与 set_pixel 的 a<255 分支同一浮点公式，位级一致），
        // 省去逐像素的越界/裁剪/全局透明度开销。
        // 注意：必须乘以全局透明度 global_alpha_（转场淡入淡出依赖），
        // 与 set_pixel 的 c.a *= global_alpha_ 语义一致。
        const float a = (static_cast<float>(c.a) * static_cast<float>(global_alpha_)) / 255.0F;
        const float inv = 1.0F - a;
        const int count = x1 - x0;
        for (int y = y0; y < y1; ++y) {
            std::uint8_t *row =
                pixels_.data() +
                (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) *
                 4U);
            blend_linear_region(row, c.r, c.g, c.b, a, inv, count);
        }
    }
    return true;
}

auto Painter::fill_rect_slow_path(int x0, int y0, int x1, int y1, Color c) -> void {
    init_gamma_tables();
    // 慢路径：圆角裁剪（SDF 覆盖度）/ 全局透明度 <1 时逐像素处理；
    // 迭代范围仍收缩进裁剪交集（裁剪外像素 coverage 恒为 0，扫到也是白扫）。
    // 行级优化：每行计算圆角全覆写 x 范围（rounded_full_x_range），范围内直接
    // source-over 混合（与 set_pixel coverage=1 时位级一致），仅圆弧过渡行走
    // 逐像素 coverage（含 sqrt）。大窗口 Button 场景下 >95% 像素走快速路径。
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    // 与快速路径一致：圆角裁剪交集可能越过缓冲边界（如卡片贴边时 clip 右沿 == 宽），
    // 必须夹回缓冲，否则下方逐像素内联快写会越界写（0xC0000005）。
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, width_);
    y1 = std::min(y1, height_);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    // 预计算各圆角裁剪的 coverage=1 阈值：anti_alias 时 SDF≤-0.5 → cov=1，
    // 硬边时 SDF≤0 → cov=1。
    struct RoundedInfo {
        const ClipRegion *cr;
        float threshold;
    };
    // 常规裁剪栈（≤8 层圆角）完全走栈上定长缓冲，省掉每次填充的一次 new/delete；
    // 仅在异常深的裁剪栈下才回落 vector，行为与原来一致。
    constexpr int rounded_stack_cap = 8;
    std::array<RoundedInfo, static_cast<std::size_t>(rounded_stack_cap)> rounded_buf{};
    std::vector<RoundedInfo> rounded_heap;
    int rounded_n = 0;
    for (const ClipRegion &cr : clip_stack_) {
        if (cr.rounded && cr.radius > 0.0F) {
            const RoundedInfo info{.cr = &cr, .threshold = cr.anti_alias ? -0.5F : 0.0F};
            if (rounded_n < rounded_stack_cap) {
                rounded_buf[static_cast<std::size_t>(rounded_n)] = info;
            } else {
                if (rounded_heap.empty()) {
                    rounded_heap.assign(rounded_buf.begin(), rounded_buf.end());
                }
                rounded_heap.push_back(info);
            }
            ++rounded_n;
        }
    }
    const RoundedInfo *rounded_infos = rounded_heap.empty() ? rounded_buf.data() : rounded_heap.data();
    const int rounded_count = rounded_heap.empty() ? rounded_n : static_cast<int>(rounded_heap.size());
    // 慢路径逐像素 source-over 仍须乘以全局透明度 global_alpha_（与 set_pixel 一致），
    // 否则 set_alpha(<1) 淡入淡出对矩形填充无效（转场/全局淡变）。
    const float fa = (static_cast<float>(c.a) * static_cast<float>(global_alpha_)) / 255.0F;
    const float finv = 1.0F - fa;
    for (int y = y0; y < y1; ++y) {
        // 全覆写 x 范围 = 所有圆角裁剪各行全覆写范围的交集
        int safe_x0 = x0;
        int safe_x1 = x1;
        for (int ci = 0; ci < rounded_count; ++ci) {
            const RoundedInfo &ri = rounded_infos[ci];
            const auto [fx0, fx1] = rounded_full_x_range(*ri.cr, y, ri.threshold);
            safe_x0 = std::max(safe_x0, fx0);
            safe_x1 = std::min(safe_x1, fx1);
        }
        if (safe_x0 > safe_x1) {
            safe_x0 = safe_x1 = x0;  // 退化：全行走逐像素
        }
        // 左过渡区（圆弧）：逐像素 coverage
        for (int x = x0; x < safe_x0; ++x) {
            set_pixel(x, y, c);
        }
        // 行内快速路径：coverage 恒为 1，直接 source-over（与 set_pixel 位级一致）
        if (safe_x0 < safe_x1) {
            std::uint8_t *row = pixels_.data() + (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) +
                                                   static_cast<std::size_t>(safe_x0)) *
                                                  4U);
            const int count = safe_x1 - safe_x0;
            blend_linear_region(row, c.r, c.g, c.b, fa, finv, count);
        }
        // 右过渡区（圆弧）：逐像素 coverage
        for (int x = safe_x1; x < x1; ++x) {
            set_pixel(x, y, c);
        }
    }
}

auto Painter::draw_rect(const Rect &r, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::DrawRect;
        cmd.bounds = r;
        cmd.color = c;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    const float x0 = r.origin.x;
    const float y0 = r.origin.y;
    const float w = r.size.width;
    const float h = r.size.height;
    fill_rect(Rect{.origin = Point{.x = x0, .y = y0}, .size = Size{.width = w, .height = 1.0F}}, c);
    fill_rect(
        Rect{.origin = Point{.x = x0, .y = y0 + std::max(0.0F, h - 1.0F)}, .size = Size{.width = w, .height = 1.0F}},
        c);
    fill_rect(Rect{.origin = Point{.x = x0, .y = y0}, .size = Size{.width = 1.0F, .height = h}}, c);
    fill_rect(
        Rect{.origin = Point{.x = x0 + std::max(0.0F, w - 1.0F), .y = y0}, .size = Size{.width = 1.0F, .height = h}},
        c);
}

auto Painter::draw_line(Point a, Point b, float width, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::DrawLine;
        cmd.pt0 = a;
        cmd.pt1 = b;
        cmd.f0 = width;
        cmd.color = c;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (width <= 0.0F || c.a == 0) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    detail::PaintTimer guard{&g_pt.line};
    // 逻辑 dp → 物理像素；半宽 + 1px 羽化带决定包围盒。
    const float ax = a.x * scale_;
    const float ay = a.y * scale_;
    const float bx = b.x * scale_;
    const float by = b.y * scale_;
    const float hw = width * scale_ * 0.5F;
    const float pad = hw + 1.0F;
    int x0 = static_cast<int>(std::floor(std::min(ax, bx) - pad));
    int y0 = static_cast<int>(std::floor(std::min(ay, by) - pad));
    int x1 = static_cast<int>(std::ceil(std::max(ax, bx) + pad)) + 1;
    int y1 = static_cast<int>(std::ceil(std::max(ay, by) + pad)) + 1;
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, width_);
    y1 = std::min(y1, height_);
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    const float dx = bx - ax;
    const float dy = by - ay;
    const float len_sq = (dx * dx) + (dy * dy);
    // 内部覆写带：dist ≤ 半宽 − 0.5 时 cov 恒为 1，可整段写入。判据留 1% 余量并以平方比较，
    // 既避免逐像素 sqrt 又不触碰羽化带；圆角裁剪或全局透明度 ≠ 1 时仍逐像素走 set_pixel。
    const float r_core = hw - 0.5F;
    const bool batch_ok = !has_rounded_clip_ && global_alpha_ == 1.0 && r_core >= 0.05F;
    const float r_core_sq = batch_ok ? (r_core * 0.99F) * (r_core * 0.99F) : -1.0F;
    // 羽化带外沿的平方上界：dist > hw+0.5 时 cov 必为 0。先以平方比较剔除这些像素，
    // 仅真正跨界的像素才求 sqrt；平方判据用 (hw+0.5)² 的 1% 余量，与 saturate 口径不交叉。
    const float feather_outer_sq = (hw + 0.5F) * (hw + 0.5F) * 1.01F;
    for (int y = y0; y < y1; ++y) {
        int run_start = -1;
        for (int x = x0; x < x1; ++x) {
            // 点到线段距离（像素中心采样）：投影参数 t 钳到 [0,1] 得圆帽。
            const float px = static_cast<float>(x) + 0.5F - ax;
            const float py = static_cast<float>(y) + 0.5F - ay;
            const float t = len_sq > 0.0F ? aurora::saturate(((px * dx) + (py * dy)) / len_sq) : 0.0F;
            const float ex = px - (t * dx);
            const float ey = py - (t * dy);
            const float dist_sq = (ex * ex) + (ey * ey);
            if (batch_ok && dist_sq <= r_core_sq) {
                if (run_start < 0) {
                    run_start = x;
                }
                continue;
            }
            if (run_start >= 0) {
                fill_opaque_row(pixels_.data(), width_, y, run_start, x, c);
                run_start = -1;
            }
            // 羽化外沿：dist > hw+0.5 时 cov 必为 0，原路径也要 sqrt 后才 continue。
            // 这里的阈值略大于真正的 (hw+0.5)²（1% 余量），只会把「本就写不进」的像素
            // 提前剔除，不会越过 cov>0 的边界；带内仍逐字走原 sqrt / lround。
            if (dist_sq > feather_outer_sq) {
                continue;
            }
            const float dist = std::sqrt(dist_sq);
            const float cov = aurora::saturate(hw + 0.5F - dist);  // 1px 羽化
            if (cov <= 0.0F) {
                continue;
            }
            Color pc = c;
            pc.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(c.a) * cov));
            set_pixel(x, y, pc);  // set_pixel 另行应用裁剪 coverage 与全局透明度
        }
        if (run_start >= 0) {
            fill_opaque_row(pixels_.data(), width_, y, run_start, x1, c);
        }
    }
}

auto Painter::fill_rounded_rect(const Rect &r, float radius, Color c) -> void {
    // 组合实现：录制模式下三条子命令均可录制，无需新增命令类型。
    if (radius <= 0.0F) {
        fill_rect(r, c);
        return;
    }
    push_clip_rounded(r, radius);
    fill_rect(r, c);
    pop_clip();
}

auto Painter::stroke_polyline(const std::vector<Point> &pts, float width, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Polyline;
        cmd.f0 = width;
        cmd.color = c;
        cmd.pt_idx = recording_stack_.back()->add_points(pts);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (pts.size() < 2 || width <= 0.0F || c.a == 0) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    detail::PaintTimer guard{&g_pt.line};
    // 逻辑 dp → 物理像素；半宽 + 1px 羽化带决定包围盒（与 draw_line 同口径）。
    const float hw = width * scale_ * 0.5F;
    const float pad = hw + 1.0F;
    struct Segment {
        float ax, ay, dx, dy, len_sq, min_y, max_y;
    };
    std::vector<Segment> segs;
    segs.reserve(pts.size() - 1);
    float bb_x0 = pts[0].x * scale_;
    float bb_y0 = pts[0].y * scale_;
    float bb_x1 = bb_x0;
    float bb_y1 = bb_y0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        const float ax = pts[i].x * scale_;
        const float ay = pts[i].y * scale_;
        const float bx = pts[i + 1].x * scale_;
        const float by = pts[i + 1].y * scale_;
        bb_x0 = std::min(bb_x0, bx);
        bb_y0 = std::min(bb_y0, by);
        bb_x1 = std::max(bb_x1, bx);
        bb_y1 = std::max(bb_y1, by);
        const float dx = bx - ax;
        const float dy = by - ay;
        segs.push_back(Segment{.ax = ax,
                               .ay = ay,
                               .dx = dx,
                               .dy = dy,
                               .len_sq = (dx * dx) + (dy * dy),
                               .min_y = std::min(ay, by),
                               .max_y = std::max(ay, by)});
    }
    int x0 = std::max(0, static_cast<int>(std::floor(bb_x0 - pad)));
    int y0 = std::max(0, static_cast<int>(std::floor(bb_y0 - pad)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(bb_x1 + pad)) + 1);
    int y1 = std::min(height_, static_cast<int>(std::ceil(bb_y1 + pad)) + 1);
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    // 内部覆写带（到折线距离 ≤ 半宽 − 0.5 ⇒ cov 恒为 1）整段写入；距离以平方累计，
    // 带内像素连 sqrt 都省掉，带外仍按原公式逐像素（含圆角裁剪/全局透明度）。
    const float r_core = hw - 0.5F;
    const bool batch_ok = !has_rounded_clip_ && global_alpha_ == 1.0 && r_core >= 0.05F;
    const float r_core_sq = batch_ok ? (r_core * 0.99F) * (r_core * 0.99F) : -1.0F;
    // 与 draw_line 同口径：折线包围盒的空像素先以平方判据剔除，仅跨界像素求 sqrt。
    const float feather_outer_sq = (hw + 0.5F) * (hw + 0.5F) * 1.01F;
    for (int y = y0; y < y1; ++y) {
        const float py = static_cast<float>(y) + 0.5F;
        int run_start = -1;
        for (int x = x0; x < x1; ++x) {
            const float px = static_cast<float>(x) + 0.5F;
            // 到折线的最小距离：join / cap 由 min 天然融合为圆角 / 圆帽（半透明下也不会二次合成）。
            float min_dist_sq = pad * pad;  // 初值即羽化带外边界：更近者才可能产生覆盖
            for (const Segment &s : segs) {
                if ((py < s.min_y - pad) || (py > s.max_y + pad)) {
                    continue;  // 扫描线早退：y 区间外线段不可能贡献覆盖
                }
                const float wx = px - s.ax;
                const float wy = py - s.ay;
                const float t = s.len_sq > 0.0F ? aurora::saturate(((wx * s.dx) + (wy * s.dy)) / s.len_sq) : 0.0F;
                const float ex = wx - (t * s.dx);
                const float ey = wy - (t * s.dy);
                min_dist_sq = std::min(min_dist_sq, (ex * ex) + (ey * ey));  // 与手写分支同码（minss）
            }
            if (batch_ok && min_dist_sq <= r_core_sq) {
                if (run_start < 0) {
                    run_start = x;
                }
                continue;
            }
            if (run_start >= 0) {
                fill_opaque_row(pixels_.data(), width_, y, run_start, x, c);
                run_start = -1;
            }
            // 羽化外沿的平方判据：min_dist_sq 超过 (hw+0.5)² 后 cov 必为 0，
            // 原路径也要 sqrt 后才 continue；提前剔除，带内仍走原 sqrt / lround。
            if (min_dist_sq > feather_outer_sq) {
                continue;
            }
            const float cov = aurora::saturate(hw + 0.5F - std::sqrt(min_dist_sq));  // 1px 羽化
            if (cov <= 0.0F) {
                continue;
            }
            Color pc = c;
            pc.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(c.a) * cov));
            set_pixel(x, y, pc);  // set_pixel 另行应用裁剪 coverage 与全局透明度
        }
        if (run_start >= 0) {
            fill_opaque_row(pixels_.data(), width_, y, run_start, x1, c);
        }
    }
}

auto Painter::fill_sector(Point center, float outer_r, float inner_r, float a0, float a1, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Sector;
        cmd.pt0 = center;
        cmd.f0 = outer_r;
        cmd.f1 = inner_r;
        cmd.f2 = a0;
        cmd.f3 = a1;
        cmd.color = c;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    constexpr float two_pi = 6.28318530717958647692F;
    const float sweep = a1 - a0;
    if (outer_r <= 0.0F || sweep <= 0.0F || c.a == 0) {
        return;
    }
    const float inner = std::max(0.0F, inner_r);
    if (inner >= outer_r) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    detail::PaintTimer guard{&g_pt.fill};
    const float cx = center.x * scale_;
    const float cy = center.y * scale_;
    const float outer = outer_r * scale_;
    const float inner_px = inner * scale_;
    const bool full = sweep >= two_pi - 1.0e-4F;  // 角差 ≥ 2π 视为整圆 / 整环
    int x0 = std::max(0, static_cast<int>(std::floor(cx - outer - 1.0F)));
    int y0 = std::max(0, static_cast<int>(std::floor(cy - outer - 1.0F)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(cx + outer + 1.0F)) + 1);
    int y1 = std::min(height_, static_cast<int>(std::ceil(cy + outer + 1.0F)) + 1);
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    // 覆盖率恒为 1 的区间整段写入：只在没有圆角裁剪且全局透明度为 1 时成立
    // （其余情形由 set_pixel 逐像素叠乘裁剪覆盖度与全局透明度）。
    const bool batch_ok = !has_rounded_clip_ && global_alpha_ == 1.0;
    // 角向核心判定用两条径向边的单位方向向量：像素中心到边所在直线的垂距即 |u × p|，
    // 垂距 ≥ 0.5px 时角向覆盖度恒为 1，免掉逐像素 atan2 / fmod。
    const float e0x = std::cos(a0);
    const float e0y = std::sin(a0);
    const float e1x = std::cos(a1);
    const float e1y = std::sin(a1);
    // 径向核心的精确判据（与下方逐像素路径同一浮点表达式）：min(radial, angular) ≥ 0.5 时
    // cov 恰为 1，set_pixel 只做 cov==1 的 source-over。
    auto radial_core = [&](float px, float py) -> bool {
        const float r = std::sqrt((px * px) + (py * py));
        float radial = outer - r;
        if (inner_px > 0.0F) {
            radial = std::min(radial, r - inner_px);
        }
        return radial >= 0.5F;
    };
    auto write_span = [&](int xa, int xb, int y) -> void {
        if (xa >= xb) {
            return;
        }
        std::uint8_t *row =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(xa)) * 4U);
        fill_opaque_span(row, xb - xa, c);
    };
    for (int y = y0; y < y1; ++y) {
        const float py = static_cast<float>(y) + 0.5F - cy;
        // 该行「径向核心」的 x 区间（内半径 > 0 时环带被中心挖空，故至多两段）。
        // 候选区间按几何解析求出并各向外放宽 2px，端点再用精确判据收缩——只会向内剔除，
        // 不会漏判；r 关于 |px| 单调，段内不会断开。
        int spans[2][2] = {{0, 0}, {0, 0}};
        int span_n = 0;
        if (batch_ok) {
            const float r_hi = outer - 0.5F;
            const float r_lo = inner_px > 0.0F ? inner_px + 0.5F : 0.0F;
            const float py2 = py * py;
            if (r_hi > 0.0F) {
                const float hi = std::sqrt(std::max(0.0F, (r_hi * r_hi) - py2)) + 2.0F;
                int xa = std::max(x0, static_cast<int>(std::ceil(cx - hi - 0.5F)));
                int xb = std::min(x1, static_cast<int>(std::floor(cx + hi - 0.5F)) + 1);
                if (r_lo > 0.0F) {
                    // 环带中心挖空：孔洞取「超集」（解析半宽再放宽 2px），只会少批量、
                    // 不会把羽化区误当全覆写；孔洞边缘由下方逐像素路径精确计算。
                    const float hole = std::sqrt(std::max(0.0F, (r_lo * r_lo) - py2)) + 2.0F;
                    const int ha = static_cast<int>(std::ceil(cx - hole - 0.5F));
                    const int hb = static_cast<int>(std::floor(cx + hole - 0.5F)) + 1;
                    if (ha > xa) {
                        spans[span_n][0] = xa;
                        spans[span_n][1] = std::min(xb, ha);
                        if (spans[span_n][1] > spans[span_n][0]) {
                            ++span_n;
                        }
                    }
                    xa = std::max(xa, hb);
                }
                if (xb > xa) {
                    spans[span_n][0] = xa;
                    spans[span_n][1] = xb;
                    ++span_n;
                }
                for (int si = 0; si < span_n; ++si) {
                    int a = spans[si][0];
                    int b = spans[si][1];
                    while (a < b && !radial_core(static_cast<float>(a) + 0.5F - cx, py)) {
                        ++a;
                    }
                    while (b > a && !radial_core(static_cast<float>(b - 1) + 0.5F - cx, py)) {
                        --b;
                    }
                    spans[si][0] = a;
                    spans[si][1] = b;
                }
            }
        }
        int run_start = -1;
        for (int x = x0; x < x1; ++x) {
            const float px = static_cast<float>(x) + 0.5F - cx;
            bool core = false;
            for (int si = 0; si < span_n; ++si) {
                if (x < spans[si][0]) {
                    break;  // 两段按 x 递增排列，后续段不会命中
                }
                if (x < spans[si][1]) {
                    core = true;
                    break;
                }
            }
            if (core && !full) {
                // 两条径向边的垂距都 ≥ 0.5px ⇒ 角向覆盖度恒为 1（整圆/整环无角向约束）。
                core = ((e0x * py) - (e0y * px) >= 0.5F) && ((e1y * px) - (e1x * py) >= 0.5F);
            }
            if (core) {
                if (run_start < 0) {
                    run_start = x;
                }
                continue;
            }
            if (run_start >= 0) {
                write_span(run_start, x, y);
                run_start = -1;
            }
            const float r = std::sqrt((px * px) + (py * py));
            // 径向带符号距离（正 = 带内）：外弧与内弧取近者。
            float radial = outer - r;
            if (inner_px > 0.0F) {
                radial = std::min(radial, r - inner_px);
            }
            if (radial <= -1.0F) {
                continue;
            }
            // 角向带符号距离（正 = 区间内）：弧长 = 半径 × 角差，与径向同为 px 单位。
            float angular = radial;  // 整圆 / 整环：无角向约束
            if (!full) {
                float t = std::atan2(py, px) - a0;
                t = std::fmod(t, two_pi);
                if (t < 0.0F) {
                    t += two_pi;
                }
                angular = (t <= sweep) ? std::min(t, sweep - t) * r : -std::min(t - sweep, two_pi - t) * r;
            }
            const float cov = aurora::saturate(std::min(radial, angular) + 0.5F);
            if (cov <= 0.0F) {
                continue;
            }
            Color pc = c;
            pc.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(c.a) * cov));
            set_pixel(x, y, pc);
        }
        if (run_start >= 0) {
            write_span(run_start, x1, y);
        }
    }
}

auto Painter::stroke_arc(Point center, float radius, float thickness, float a0, float a1, Color c) -> void {
    if (radius <= 0.0F || thickness <= 0.0F) {
        return;
    }
    const float half = thickness * 0.5F;
    fill_sector(center, radius + half, std::max(0.0F, radius - half), a0, a1, c);
}

auto Painter::draw_rounded_border(const Rect &r, float radius, float thickness, Color c) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::RoundedBorder;
        cmd.bounds = r;
        cmd.f0 = radius;
        cmd.f1 = thickness;
        cmd.color = c;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (thickness <= 0.0F || c.a == 0 || r.size.width <= 0.0F || r.size.height <= 0.0F) {
        return;
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    detail::PaintTimer guard{&g_pt.border};
    // 圆角矩形 SDF 带状覆盖度：外缘 d=0、内缘 d=-t（向内描边），两侧各 0.5px 羽化。
    const Rect pr = scale_rect(r, scale_);
    const float t = thickness * scale_;
    const float rad = std::min(radius * scale_, std::min(pr.size.width, pr.size.height) * 0.5F);
    const float cx = pr.origin.x + (pr.size.width * 0.5F);
    const float cy = pr.origin.y + (pr.size.height * 0.5F);
    const float hw = pr.size.width * 0.5F;
    const float hh = pr.size.height * 0.5F;
    int x0 = static_cast<int>(std::floor(pr.origin.x - 1.0F));
    int y0 = static_cast<int>(std::floor(pr.origin.y - 1.0F));
    int x1 = static_cast<int>(std::ceil(pr.right() + 1.0F)) + 1;
    int y1 = static_cast<int>(std::ceil(pr.bottom() + 1.0F)) + 1;
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, width_);
    y1 = std::min(y1, height_);
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    // 内部安全区（距边框带 > 1px 的矩形）整行跳过，避免大矩形内部白扫。
    const float inset = t + rad + 1.0F;
    const int sx0 = static_cast<int>(std::ceil(pr.origin.x + inset));
    const int sx1 = static_cast<int>(std::floor(pr.right() - inset));
    const int sy0 = static_cast<int>(std::ceil(pr.origin.y + inset));
    const int sy1 = static_cast<int>(std::floor(pr.bottom() - inset));
    // 直边段（SDF 退化为单轴线性）在带状核心内 cov 恒为 1，可按行整段写入；
    // 圆角象限与羽化边仍逐像素走原公式。
    const float band_core = (t * 0.5F) - 0.5F;
    const bool batch_ok = !has_rounded_clip_ && global_alpha_ == 1.0 && band_core >= 0.0F;
    for (int y = y0; y < y1; ++y) {
        const float qy = std::fabs(static_cast<float>(y) + 0.5F - cy) - (hh - rad);  // 行内不变量
        int run_start = -1;
        for (int x = x0; x < x1; ++x) {
            if (y >= sy0 && y <= sy1 && x >= sx0 && x <= sx1) {
                if (run_start >= 0) {
                    fill_opaque_row(pixels_.data(), width_, y, run_start, x, c);
                    run_start = -1;
                }
                x = sx1;  // 内部安全区：跳到右缘（循环自增后继续扫右侧边框）
                continue;
            }
            // 圆角矩形 SDF（像素中心采样）。
            const float qx = std::fabs(static_cast<float>(x) + 0.5F - cx) - (hw - rad);
            const bool straight_edge = qx > 0.0F ? (qy <= 0.0F) : (qy > 0.0F);
            if (batch_ok && straight_edge) {
                // 恰一轴为正：SDF = 该轴分量 − rad（无 sqrt），带内覆盖度恒为 1。
                const float d_lin = (qx > 0.0F ? qx : qy) - rad;
                if (std::fabs(d_lin + (t * 0.5F)) <= band_core) {
                    if (run_start < 0) {
                        run_start = x;
                    }
                    continue;
                }
            }
            if (run_start >= 0) {
                fill_opaque_row(pixels_.data(), width_, y, run_start, x, c);
                run_start = -1;
            }
            const float ox = std::max(qx, 0.0F);
            const float oy = std::max(qy, 0.0F);
            const float d = std::sqrt((ox * ox) + (oy * oy)) + std::min(std::max(qx, qy), 0.0F) - rad;
            // 带状覆盖：|d + t/2| <= t/2 为实体，两侧 0.5px 羽化。
            const float band = std::fabs(d + (t * 0.5F));
            const float cov = aurora::saturate((t * 0.5F) + 0.5F - band);
            if (cov <= 0.0F) {
                continue;
            }
            Color pc = c;
            pc.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(c.a) * cov));
            set_pixel(x, y, pc);
        }
        if (run_start >= 0) {
            fill_opaque_row(pixels_.data(), width_, y, run_start, x1, c);
        }
    }
}

auto Painter::clear_rect(const Rect &r) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::ClearRect;
        cmd.bounds = r;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    // 新帧零基底重置：直接写零，不走混合/裁剪/全局透明度。取整与 fill_rect 快路径的
    // 裁剪收缩语义一致（保留 x ∈ [ceil(l), floor(r)]，含右/下边界），保证被后续裁剪绘制
    // 触及的每个像素都先回到与 begin 后一致的零基底。
    detail::PaintTimer guard{&g_pt.clear};
    const Rect pr = scale_rect(r, scale_);
    const int x0 = std::max(0, static_cast<int>(std::ceil(pr.origin.x)));
    const int y0 = std::max(0, static_cast<int>(std::ceil(pr.origin.y)));
    const int x1 = std::min(width_, static_cast<int>(std::floor(pr.right())) + 1);
    const int y1 = std::min(height_, static_cast<int>(std::floor(pr.bottom())) + 1);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    const std::size_t row_bytes = static_cast<std::size_t>(x1 - x0) * 4U;
    for (int y = y0; y < y1; ++y) {
        std::memset(pixels_.data() + (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) +
                                       static_cast<std::size_t>(x0)) *
                                      4U),
                    0, row_bytes);
    }
}

auto Painter::shift_pixels(float dy) -> void {
    if (is_recording()) {
        // Display List 无「像素搬移」命令：本原语只服务直绘的离屏缓冲（滚动 reanchor），
        // 录制态静默忽略，避免录出与回放不一致的半成品。
        return;
    }
    detail::PaintTimer guard{&g_pt.shift};
    if (pixels_.empty() || width_ <= 0 || height_ <= 0) {
        return;
    }
    // 逻辑 dp → 物理行数（与 begin 的 lround 取整一致）。
    const int shift = static_cast<int>(std::lround(dy * scale_));
    if (shift == 0) {
        return;
    }
    const int abs_shift = shift > 0 ? shift : -shift;
    const std::size_t row_bytes = static_cast<std::size_t>(width_) * 4U;
    std::uint8_t *base = pixels_.data();
    AURORA_PROFILE_COUNT(draw_calls, 1);
    if (abs_shift >= height_) {
        // 位移超过缓冲高度：无像素可复用，整块回到零基底。
        AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(width_) * static_cast<std::uint64_t>(height_));
        std::memset(base, 0, pixels_.size());
        return;
    }
    const auto keep_rows = static_cast<std::size_t>(height_ - abs_shift);
    const std::size_t keep_bytes = keep_rows * row_bytes;
    const std::size_t gap_bytes = static_cast<std::size_t>(abs_shift) * row_bytes;
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(width_) * static_cast<std::uint64_t>(height_));
    if (shift > 0) {
        // 内容下移：行 [0, keep_rows) → [abs_shift, height_)，顶部 abs_shift 行让出。
        std::memmove(base + gap_bytes, base, keep_bytes);
        std::memset(base, 0, gap_bytes);
    } else {
        // 内容上移：行 [abs_shift, height_) → [0, keep_rows)，底部 abs_shift 行让出。
        std::memmove(base, base + gap_bytes, keep_bytes);
        std::memset(base + keep_bytes, 0, gap_bytes);
    }
}

auto Painter::draw_text(const Rect &r, const std::string &s, const Font &f, Color c) -> void {
    if (is_recording()) {
        record_text_cmd(r, s, f, c, render::FontEngine::text_aa_mode(), render::TextLayoutOpts{});
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(draw_texts, 1);
    // 委托给 FontEngine：唯一字体内核为 FreeType（HarfBuzz 做 shaping），无 GDI 文本路径。
    // 原点换算为物理像素（FontEngine 以物理分辨率光栅字形并逐物理像素写入，不再乘 scale）。
    {
        const float sc = scale_;
        const Rect pr{.origin = Point{.x = r.origin.x * sc, .y = r.origin.y * sc}, .size = r.size};
        detail::PaintTimer guard{&g_pt.text};
        render::FontEngine::draw_text(*this, pr, s, f, c);
    }
}

auto Painter::draw_text(const Rect &r, const std::string &s, const Font &f, Color c, const render::TextLayoutOpts &opts)
    -> void {
    if (is_recording()) {
        record_text_cmd(r, s, f, c, render::FontEngine::text_aa_mode(), opts);
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(draw_texts, 1);
    {
        const float sc = scale_;
        const Rect pr{.origin = Point{.x = r.origin.x * sc, .y = r.origin.y * sc}, .size = r.size};
        detail::PaintTimer guard{&g_pt.text};
        render::FontEngine::draw_text(*this, pr, s, f, c, opts);
    }
}

auto Painter::draw_text(const Rect &r, const std::string &s, const Font &f, Color c, render::TextAAMode aa_mode,
                        const render::TextLayoutOpts &opts) -> void {
    if (is_recording()) {
        record_text_cmd(r, s, f, c, aa_mode, opts);
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(draw_texts, 1);
    {
        const float sc = scale_;
        const Rect pr{.origin = Point{.x = r.origin.x * sc, .y = r.origin.y * sc}, .size = r.size};
        detail::PaintTimer guard{&g_pt.text};
        render::FontEngine::draw_text(*this, pr, s, f, c, aa_mode, opts);
    }
}

auto Painter::draw_text_runs(std::span<const render::TextRun> runs) -> void {
    // 单参重载委托到显式重载：抗锯齿取进程级默认、排版取默认 opts，行为与历史版本逐位一致。
    draw_text_runs(runs, render::FontEngine::text_aa_mode(), render::TextLayoutOpts{});
}

auto Painter::draw_text_runs(std::span<const render::TextRun> runs, const render::TextLayoutOpts &opts) -> void {
    draw_text_runs(runs, render::FontEngine::text_aa_mode(), opts);
}

auto Painter::draw_text_runs(std::span<const render::TextRun> runs, render::TextAAMode aa_mode,
                             const render::TextLayoutOpts &opts) -> void {
    if (runs.empty()) {
        return;
    }
    if (is_recording()) {
        // 录制态逐片段各落一条 DrawText：回放后端（software / gpu_gl / wgpu）因此无需认识新的
        // 命令类型，批量化的收益只落在直绘路径——那正是终端/表格每帧重画整屏的走法。
        // 整批共用 opts / aa_mode：回放端据 DrawCmd 的 aa_mode / text_ls / text_ws / text_italic 重建，
        // 因此与逐个 draw_text(..., aa_mode, opts) 录出的命令序列逐位一致。
        //
        // 片段文本先落到一份线程局部的临时串再入池：池化本身就复制一次，若用
        // `std::string{run.text}` 构造临时串，每片段会多付一次堆分配（整屏数百段即数百次）。
        // 复用缓冲把额外分配降为摊销零，池内内容与逐段构造完全一致。
        thread_local std::string run_text;
        for (const auto &run : runs) {
            run_text.assign(run.text);
            record_text_cmd(run.box, run_text, run.font, run.color, aa_mode, opts);
        }
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(draw_texts, 1);
    {
        detail::PaintTimer guard{&g_pt.text};
        render::FontEngine::draw_text_runs(*this, runs, aa_mode, opts);
    }
}

auto Painter::blend_pixel(int x, int y, Color c) -> void { set_pixel(x, y, c); }

auto Painter::blend_rect(const Rect &r, Color c) -> void { fill_rect(r, c); }

auto Painter::draw_image(const Image &img, const Rect &dest) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::DrawImage;
        cmd.bounds = dest;
        cmd.image_idx = recording_stack_.back()->add_image(img);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.image};
    init_gamma_tables();
    if (img.pixels.empty() || img.width <= 0 || img.height <= 0) {
        return;
    }
    // 校验 Image 的核心不变量：pixels 至少覆盖 width*height*4（RGBA8）。
    // 该不变量此前无人强制：Image 的字段是公开可写的，且解码器/用户代码可能构造出
    // 「声明尺寸大于实际缓冲」的图（如解码中途失败仍保留了 width/height），
    // 此时下方只按 width/height 钳制源下标，会越界读堆内存并把它画到屏幕上。
    if (static_cast<std::uint64_t>(img.pixels.size()) <
        static_cast<std::uint64_t>(img.width) * static_cast<std::uint64_t>(img.height) * 4U) {
        return;
    }
    const Rect pd = scale_rect(dest, scale_);
    int dx0 = static_cast<int>(std::floor(std::max(0.0F, pd.origin.x)));
    int dy0 = static_cast<int>(std::floor(std::max(0.0F, pd.origin.y)));
    int dx1 = static_cast<int>(std::ceil(std::min(static_cast<float>(width_), pd.origin.x + pd.size.width)));
    int dy1 = static_cast<int>(std::ceil(std::min(static_cast<float>(height_), pd.origin.y + pd.size.height)));
    if (!shrink_to_clips(dx0, dy0, dx1, dy1)) {
        return;  // 裁剪外纯白扫（set_pixel 恒丢弃），直接早退
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(std::max(0, dx1 - dx0)) *
                                            static_cast<std::uint64_t>(std::max(0, dy1 - dy0)));
    const float sx = pd.size.width > 0.0F ? img.width / pd.size.width : 1.0F;
    const float sy = pd.size.height > 0.0F ? img.height / pd.size.height : 1.0F;
    const auto img_w = static_cast<std::size_t>(img.width);
    const std::size_t row4 = img_w * 4U;
    // 1:1 直拷快路径：目标物理尺寸与源尺寸相同、锚点为整数、全局透明度为 1 且无圆角裁剪时，
    // 双线性采样退化为恒等映射（x0 = x − origin、tx = ty = 0）。图标/像素图/离屏层贴回等
    // 最常见形态因此省掉每像素 4 次取样与约 20 次浮点运算。整段覆盖写入要求源全不透明，
    // 故先校验一遍 alpha 再逐行 memcpy；半透明图回落下方通用路径（多出的一遍扫描远小于
    // 双线性逐像素的代价）。
    if (sx == 1.0F && sy == 1.0F && pd.origin.x == std::floor(pd.origin.x) && pd.origin.y == std::floor(pd.origin.y) &&
        global_alpha_ == 1.0F && !has_rounded_clip_) {
        const int src_x0 = dx0 - static_cast<int>(pd.origin.x);
        const int src_y0 = dy0 - static_cast<int>(pd.origin.y);
        const auto copy_w = static_cast<std::size_t>(dx1 - dx0);
        bool all_opaque = true;
        for (int y = dy0; y < dy1 && all_opaque; ++y) {
            const std::uint8_t *src_row = &img.pixels[(static_cast<std::size_t>(src_y0 + (y - dy0)) * row4) +
                                                      (static_cast<std::size_t>(src_x0) * 4U)];
            for (std::size_t i = 0; i < copy_w; ++i) {
                if (src_row[(i * 4U) + 3U] != 0xFFU) {
                    all_opaque = false;
                    break;
                }
            }
        }
        if (all_opaque) {
            for (int y = dy0; y < dy1; ++y) {
                const std::uint8_t *src_row = &img.pixels[(static_cast<std::size_t>(src_y0 + (y - dy0)) * row4) +
                                                          (static_cast<std::size_t>(src_x0) * 4U)];
                std::uint8_t *dst_row = &pixels_[((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) +
                                                  static_cast<std::size_t>(dx0)) *
                                                 4U];
                std::memcpy(dst_row, src_row, copy_w * 4U);
            }
            return;
        }
    }
    // 缩放路径：x 方向的「源列下标 + 插值权重」只与列有关，逐列预计算一次供所有行复用，
    // 省掉每行的 floor/乘法/除法；源行指针按行取一次（原实现每像素做 4 次 y 方向钳制）。
    // 列映射按列分解为三张并列表，SIMD 内核可连续读取，无需按列做结构体拆包。
    const int cols = dx1 - dx0;
    const int img_w_max = img.width - 1;
    const int img_h_max = img.height - 1;
    image_i0_.resize(static_cast<std::size_t>(cols));
    image_i1_.resize(static_cast<std::size_t>(cols));
    image_tx_.resize(static_cast<std::size_t>(cols));
    for (int k = 0; k < cols; ++k) {
        const float fx = ((static_cast<float>(dx0 + k) + 0.5F - pd.origin.x) * sx) - 0.5F;
        const int ix = static_cast<int>(std::floor(fx));
        const std::size_t col = static_cast<std::size_t>(k);
        image_tx_[col] = fx - static_cast<float>(ix);
        image_i0_[col] = std::clamp(ix, 0, img_w_max);
        image_i1_[col] = std::clamp(ix + 1, 0, img_w_max);
    }
    // 无圆角裁剪时，dx0..dx1 已收缩进矩形裁剪交集，set_pixel 的裁剪判定恒成立。
    const bool flat_clip = !has_rounded_clip_;
    // 采样（双线性插值 + alpha 归一）走 SIMD 内核批量计算，合成仍逐像素调 set_pixel：
    // 后者携带裁剪/全局透明度/gamma 混合语义，且逐像素只读写自身目标像素，故批量前后结果逐字节不变。
    const float *alpha_norm = AURORA_ALPHA_NORM.v.data();
    alignas(16) ImageSample samples[AURORA_IMAGE_ROW_CHUNK];
    for (int y = dy0; y < dy1; ++y) {
        const float fy = ((static_cast<float>(y) + 0.5F - pd.origin.y) * sy) - 0.5F;
        const int iy = static_cast<int>(std::floor(fy));
        const float ty = fy - static_cast<float>(iy);
        const float ity = 1.0F - ty;
        const std::uint8_t *row0 = &img.pixels[static_cast<std::size_t>(std::clamp(iy, 0, img_h_max)) * row4];
        const std::uint8_t *row1 = &img.pixels[static_cast<std::size_t>(std::clamp(iy + 1, 0, img_h_max)) * row4];
        std::uint8_t *dst_row =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(dx0)) * 4U);
        for (int k = 0; k < cols;) {
            const int chunk = std::min(AURORA_IMAGE_ROW_CHUNK, cols - k);
            image_bilinear_row(samples, row0, row1, image_i0_.data() + k, image_i1_.data() + k, image_tx_.data() + k,
                               chunk, ity, ty, alpha_norm);
            for (int j = 0; j < chunk; ++j) {
                const ImageSample &s = samples[j];
                const int px = k + j;
                if (!(s.pa > 1e-6F)) {
                    // 全透明：set_pixel 对 a==0 只把目标 alpha 抬到 255（RGB 经 gamma 往返恒等）。
                    if (flat_clip) {
                        dst_row[(static_cast<std::size_t>(px) * 4U) + 3U] = 255;
                    } else {
                        set_pixel(dx0 + px, y, Color{0, 0, 0, 0});
                    }
                    continue;
                }
                set_pixel(dx0 + px, y, Color{s.rgba[0], s.rgba[1], s.rgba[2], s.rgba[3]});
            }
            k += chunk;
        }
    }
}

auto Painter::push_clip(const Rect &r) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::PushClip;
        cmd.bounds = r;
        recording_stack_.back()->push_cmd(cmd);
        // 录制模式下同步维护裁剪栈，使 clip_bounds() 在录制期间返回正确区域
    }
    if (clip_stack_.empty()) {
        clip_stack_.push_back(
            ClipRegion{.rect = scale_rect(r, scale_), .rounded = false, .radius = 0.0F, .anti_alias = false});
        rebuild_clip_bounds();
        return;
    }
    const Rect &top = clip_stack_.back().rect;
    const Rect pr = scale_rect(r, scale_);
    const float x = std::max(top.origin.x, pr.origin.x);
    const float y = std::max(top.origin.y, pr.origin.y);
    const float right = std::min(top.right(), pr.right());
    const float bottom = std::min(top.bottom(), pr.bottom());
    clip_stack_.push_back(
        ClipRegion{.rect = Rect{.origin = Point{.x = x, .y = y},
                                .size = Size{.width = std::max(0.0F, right - x), .height = std::max(0.0F, bottom - y)}},
                   .rounded = false,
                   .radius = 0.0F});
    // push_clip 只压矩形，has_rounded_clip_ 不变
    rebuild_clip_bounds();
}

auto Painter::push_clip_rounded(const Rect &r, float radius, bool anti_alias) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::PushClipRounded;
        cmd.bounds = r;
        cmd.f0 = radius;
        cmd.rounded_aa = anti_alias;
        recording_stack_.back()->push_cmd(cmd);
        // 录制模式下同步维护裁剪栈，使 clip_bounds() 在录制期间返回正确区域
    }
    // 每次调用只压入一个 ClipRegion（与 pop_clip 一对一）：旧版误压两个（先压自身再压
    // 「与自身的交集」）导致裁剪栈泄漏——后续所有绘制被永久裁剪到首个圆角控件区域
    // （整窗白屏只剩最后一个圆角控件）。保留原始圆角矩形几何（SDF 形状正确）；
    // 与既有裁剪的交集由 coverage/快路径遍历所有栈层天然实现（AND 语义），无需显式求交。
    // anti_alias 始终透传，首个圆角裁剪也不退化。
    clip_stack_.push_back(
        ClipRegion{.rect = scale_rect(r, scale_), .rounded = true, .radius = radius, .anti_alias = anti_alias});
    has_rounded_clip_ = true;
    rebuild_clip_bounds();
}

auto Painter::pop_clip() -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::PopClip;
        recording_stack_.back()->push_cmd(cmd);
        // 录制模式下同步维护裁剪栈
    }
    if (!clip_stack_.empty()) {
        clip_stack_.pop_back();
        // 弹出后重新计算圆角标志（可能弹出了唯一的圆角裁剪）
        has_rounded_clip_ = false;
        for (const ClipRegion &cr : clip_stack_) {
            if (cr.rounded && cr.radius > 0.0F) {
                has_rounded_clip_ = true;
                break;
            }
        }
        rebuild_clip_bounds();
    }
}

auto Painter::has_clip() const -> bool { return !clip_stack_.empty(); }

auto Painter::clip_bounds() const -> Rect {
    if (clip_stack_.empty()) {
        // 无裁剪：返回整块画布（逻辑 dp）
        return Rect{.origin = Point{.x = 0.0F, .y = 0.0F},
                    .size = Size{.width = static_cast<float>(width_), .height = static_cast<float>(height_)}};
    }
    // clip_stack_.back().rect 已是各层矩形裁剪的交集（物理像素，pushClip 时与上一层取交），
    // 圆角裁剪退化为其外接矩形（保守，保证不误剔除）。转回逻辑 dp 以匹配控件全局坐标。
    const Rect &pr = clip_stack_.back().rect;
    const float inv = scale_ > 0.0F ? 1.0F / scale_ : 1.0F;
    return Rect{.origin = Point{.x = pr.origin.x * inv, .y = pr.origin.y * inv},
                .size = Size{.width = pr.size.width * inv, .height = pr.size.height * inv}};
}

auto Painter::record(DisplayList &dl) -> void {
    dl.clear();
    recording_stack_.push_back(&dl);
    rec_dynamic_.push_back(0);
}

auto Painter::stop() -> void {
    if (!recording_stack_.empty()) {
        recording_stack_.pop_back();
        rec_dynamic_.pop_back();
    }
}

auto Painter::mark_recording_dynamic() -> void {
    // 置全部层级：任何录制了动态内容的祖先都不应缓存其 Display List。
    for (auto &d : rec_dynamic_) {
        d = 1;
    }
}

auto Painter::record_text_cmd(const Rect &r, const std::string &s, const Font &f, Color c, render::TextAAMode aa,
                              const render::TextLayoutOpts &opts) const -> void {
    DrawCmd cmd;
    cmd.kind = CmdKind::DrawText;
    cmd.bounds = r;
    cmd.color = c;
    cmd.font_idx = recording_stack_.back()->add_font(f);
    cmd.aa_mode = aa;
    render::encode_text_layout(cmd, opts);
    // 回退链按值序列化进字符串池（定长数组不跨录制边界传递）：族名以 U+001F 连接。
    // 空链不入池，避免每帧为「无链」白占一个池位。
    if (opts.font_fallback_chain_size > 0) {
        std::string serialized;
        for (std::size_t i = 0; i < opts.font_fallback_chain_size; ++i) {
            if (!serialized.empty()) {
                serialized += '\x1F';
            }
            serialized += opts.font_fallback_chain.at(i);
        }
        cmd.text_chain_idx = recording_stack_.back()->add_string(serialized);
    }
    cmd.str_idx = recording_stack_.back()->add_string(s);
    recording_stack_.back()->push_cmd(cmd);
}

namespace {
// 圆角矩形有符号距离场（iq 圆角盒 SDF）：负值在内部，正值在外部。
auto sd_round_rect(float x, float y, const Rect &r, float rad) -> float {
    const float left = r.origin.x;
    const float top = r.origin.y;
    const float right = r.right();
    const float bottom = r.bottom();
    const float half_w = (right - left) * 0.5F;
    const float half_h = (bottom - top) * 0.5F;
    rad = std::min({rad, half_w, half_h});
    const float px = x - ((left + right) * 0.5F);
    const float py = y - ((top + bottom) * 0.5F);
    const float qx = std::fabs(px) - half_w + rad;
    const float qy = std::fabs(py) - half_h + rad;
    const float outside =
        std::sqrt((std::max(qx, 0.0F) * std::max(qx, 0.0F)) + (std::max(qy, 0.0F) * std::max(qy, 0.0F)));
    return std::min(std::max(qx, qy), 0.0F) + outside - rad;
}
}  // namespace

auto Painter::ClipRegion::coverage(float x, float y) const -> float {
    if (!rect.contains(Point{.x = x, .y = y})) {
        return 0.0F;
    }
    if (!rounded || radius <= 0.0F) {
        return 1.0F;
    }
    const float d = sd_round_rect(x, y, rect, radius);
    if (!anti_alias) {
        return d <= 0.0F ? 1.0F : 0.0F;  // 硬遮罩（无羽化）
    }
    return std::max(0.0F, std::min(1.0F, 0.5F - d));  // 1px 抗锯齿羽化
}

auto Painter::get_pixel(int x, int y) const -> Color {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) {
        return Color{0, 0, 0, 0};  // 越界返回透明色（而非默认 a=255 的不透明黑）
    }
    const std::size_t i =
        ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)) * 4U;
    return Color{
        pixels_[i + 0],
        pixels_[i + 1],
        pixels_[i + 2],
        pixels_[i + 3],
    };
}

auto Painter::set_pixel(int x, int y, Color c) -> void {
    // 裁剪交集缓存一次判界：同时覆盖「画布越界」与「矩形裁剪外」两种丢弃，
    // 替代逐像素遍历 clip_stack_（文本与抗锯齿路径每像素都会走这里）。
    if (x < clip_x0_ || y < clip_y0_ || x > clip_x1_ || y > clip_y1_) {
        return;
    }
    // 应用全局透明度（转场淡入淡出）：与梯度批量路径共用 quantize_global_alpha 唯一口径。
    c.a = detail::quantize_global_alpha(c.a, global_alpha_);
    const std::size_t i =
        ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)) * 4U;
    // 快速路径：无圆角裁剪时 coverage 恒为 1（交集缓存已保证在全部矩形裁剪内），
    // 不再逐层做浮点 coverage 遍历。
    if (!has_rounded_clip_) {
        // 不透明快路径：当 global_alpha×c.a 仍为全不透明（a==1）时，
        // sRGB↔线性往返是恒等映射（g_gamma_tables.srgb_to_linear / g_gamma_tables.linear_to_srgb
        // 逐值互逆，已验证 0..255 全位级一致），故结果数学上等价于直接写入 sRGB 颜色 c，
        // 跳过 9 次 gamma LUT 往返。
        // 与旧实现位级一致，且对渐变/不透明填充/文字等 opaque 绘制普遍提速。
        if (c.a == 255) {
            pixels_[i + 0] = c.r;
            pixels_[i + 1] = c.g;
            pixels_[i + 2] = c.b;
            pixels_[i + 3] = 255;
            return;
        }
        // coverage == 1.0，直接 source-over 混合（在线性光空间进行，避免 sRGB 空间
        // 线性 alpha 造成的半透明边缘发暗/文字发虚）。
        const float a = c.a / 255.0F;
        blend_srgb_over_region(&pixels_[i], c.r, c.g, c.b, a, a, a, 1);
        return;
    }
    // 慢路径：圆角裁剪（SDF 覆盖度 0..1 抗锯齿）
    float cov = 1.0F;
    for (const ClipRegion &cr : clip_stack_) {
        cov *= cr.coverage(static_cast<float>(x), static_cast<float>(y));
    }
    if (cov <= 0.0F) {
        return;  // 被裁剪区域外（含圆角硬边）
    }
    c.a = static_cast<std::uint8_t>(std::max(0.0, std::min(255.0, static_cast<double>(c.a) * cov)));
    const float a = c.a / 255.0F;
    pixels_[i + 0] = blend_srgb_over(pixels_[i + 0], c.r, a);
    pixels_[i + 1] = blend_srgb_over(pixels_[i + 1], c.g, a);
    pixels_[i + 2] = blend_srgb_over(pixels_[i + 2], c.b, a);
    pixels_[i + 3] = 255;
}

auto Painter::blend_subpixel(int x, int y, Color c, std::uint8_t cr, std::uint8_t cg, std::uint8_t cb) -> void {
    // 同 set_pixel：裁剪交集缓存一次判界（含画布范围与全部矩形裁剪）。
    if (x < clip_x0_ || y < clip_y0_ || x > clip_x1_ || y > clip_y1_) {
        return;
    }
    float cov = 1.0F;
    if (has_rounded_clip_) {
        // 慢路径：圆角裁剪 SDF 覆盖度
        for (const ClipRegion &cr2 : clip_stack_) {
            cov *= cr2.coverage(static_cast<float>(x), static_cast<float>(y));
        }
        if (cov <= 0.0F) {
            return;
        }
    }
    cov *= global_alpha_;
    const float fr = (cr / 255.0F) * cov;
    const float fg = (cg / 255.0F) * cov;
    const float fb = (cb / 255.0F) * cov;
    const std::size_t i =
        ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x)) * 4U;
    blend_srgb_over_region(&pixels_[i], c.r, c.g, c.b, fr, fg, fb, 1);
}

auto Painter::blend_subpixel_span(int x0, int y, Color c, const std::uint8_t *src, int n, bool lcd, float src_alpha)
    -> void {
    if (n <= 0) {
        return;
    }
    init_gamma_tables();  // 整段入口一次（逐像素回退亦复用同一份表）
    const auto blend_pixel_at = [&](int x) {
        const int k = x - x0;
        if (lcd) {
            blend_subpixel(x, y, c, src[(k * 3) + 0], src[(k * 3) + 1], src[(k * 3) + 2]);
        } else {
            blend_subpixel(x, y, c, src[k], src[k], src[k]);
        }
    };
    // 逐像素回退：录制态语义不同不能批量；圆角裁剪下若源 alpha 归一因子不为 1，
    // 批量公式（global_alpha_ × src_alpha）与 blend_subpixel（只乘 global_alpha_）不等价。
    if (is_recording() || (has_rounded_clip_ && src_alpha != 1.0F)) {
        for (int x = 0; x < n; ++x) {
            blend_pixel_at(x0 + x);
        }
        return;
    }
    if (y < 0 || y >= height_) {
        return;
    }
    // 纯矩形裁剪栈：求 x 区间与全部裁剪矩形 + 屏幕边界的交集（只算一次，不必逐像素遍历）。
    // 必须先按 y 判否：整行落在任一裁剪矩形之外时直接返回。
    // 【修复】此前只裁剪 X、漏裁 Y —— 部分脏区帧的裁剪矩形不含本行 y 时，背景 fill_rect
    // 被正确裁掉（不重绘背景）而文字仍逐行写出，导致同一字形每帧往上一帧的墨迹上再混合，
    // 墨量累积 → 文字逐帧变粗、边缘发糙（表现为「过一会儿开始锯齿/发虚」），约 1~2s 饱和。
    // 取整约定与 blend_subpixel 慢路径一致：下边界 ceil、上边界 floor。
    for (const ClipRegion &cr2 : clip_stack_) {
        const int cy0 = static_cast<int>(std::ceil(cr2.rect.origin.y));
        const int cy1 = static_cast<int>(std::floor(cr2.rect.bottom()));
        if (y < cy0 || y > cy1) {
            return;
        }
    }
    int x_lo = x0;
    int x_hi = x0 + n - 1;
    for (const ClipRegion &cr2 : clip_stack_) {
        const int cx0 = static_cast<int>(std::ceil(cr2.rect.origin.x));
        const int cx1 = static_cast<int>(std::floor(cr2.rect.right()));
        x_lo = std::max(cx0, x_lo);
        x_hi = std::min(cx1, x_hi);
    }
    x_lo = std::max(x_lo, 0);
    x_hi = std::min(x_hi, width_ - 1);
    if (x_lo > x_hi) {
        return;
    }
    // 源色线性光（整段恒定，逐像素仅查一次，省去每像素 3 次 srgb_to_linear 查表）。
    const float sr_lin[3] = {g_gamma_tables.srgb_to_linear[c.r], g_gamma_tables.srgb_to_linear[c.g],
                             g_gamma_tables.srgb_to_linear[c.b]};
    const float cov = static_cast<float>(global_alpha_) * src_alpha;
    const std::size_t row_base = static_cast<std::size_t>(y) * static_cast<std::size_t>(width_);
    // 行内区间批量混合：coverage 恒为 1 时与逐像素 blend_subpixel 逐位一致
    // （同一 gamma-correct source-over 公式，A 通道同样写 255）。
    // skip_zero 仅用于纯矩形裁剪路径，保持其原有的「零覆盖不写」行为。
    const auto blend_range = [&](int lo, int hi, bool skip_zero) {
        for (int x = lo; x <= hi; ++x) {
            const int k = x - x0;
            const std::uint8_t cr = lcd ? src[(k * 3) + 0] : src[k];
            const std::uint8_t cg = lcd ? src[(k * 3) + 1] : src[k];
            const std::uint8_t cb = lcd ? src[(k * 3) + 2] : src[k];
            const float fr = (cr / 255.0F) * cov;
            const float fg = (cg / 255.0F) * cov;
            const float fb = (cb / 255.0F) * cov;
            if (skip_zero && fr <= 0.0F && fg <= 0.0F && fb <= 0.0F) {
                continue;  // 零覆盖像素跳过（等同原 blend_subpixel 的 continue）
            }
            const std::size_t i = (row_base + static_cast<std::size_t>(x)) * 4U;
            std::uint8_t *p = &pixels_[i];
            // gamma-correct source-over（逐位等价于 blend_srgb_over），已验证与旧实现位级一致。
            p[0] = linear_to_srgb((sr_lin[0] * fr) + (g_gamma_tables.srgb_to_linear[p[0]] * (1.0F - fr)));
            p[1] = linear_to_srgb((sr_lin[1] * fg) + (g_gamma_tables.srgb_to_linear[p[1]] * (1.0F - fg)));
            p[2] = linear_to_srgb((sr_lin[2] * fb) + (g_gamma_tables.srgb_to_linear[p[2]] * (1.0F - fb)));
            p[3] = 255;
        }
    };
    if (!has_rounded_clip_) {
        blend_range(x_lo, x_hi, true);
        return;
    }
    // 圆角裁剪：逐行求 coverage 恒为 1 的列区间（多个圆角裁剪取交集），区间内走同一批量混合，
    // 只有圆弧过渡列继续逐像素 SDF 回退。端点再用与逐像素回退完全相同的 coverage() 复核，
    // 确保区间内每个裁剪的覆盖度恰为 1，批量结果与逐像素结果逐位一致。
    int safe_lo = x_lo;
    int safe_hi = x_hi;
    for (const ClipRegion &cr2 : clip_stack_) {
        if (cr2.rounded && cr2.radius > 0.0F) {
            const auto [fx0, fx1] = rounded_full_x_range(cr2, y, cr2.anti_alias ? -0.5F : 0.0F);
            safe_lo = std::max(safe_lo, fx0);
            safe_hi = std::min(safe_hi, fx1 - 1);
        }
    }
    const auto covers_fully = [&](int x) {
        float v = 1.0F;
        for (const ClipRegion &cr2 : clip_stack_) {
            v *= cr2.coverage(static_cast<float>(x), static_cast<float>(y));
        }
        return v == 1.0F;
    };
    while (safe_lo <= safe_hi && !covers_fully(safe_lo)) {
        ++safe_lo;
    }
    while (safe_lo <= safe_hi && !covers_fully(safe_hi)) {
        --safe_hi;
    }
    if (safe_lo <= safe_hi) {
        blend_range(safe_lo, safe_hi, false);
        for (int x = x_lo; x < safe_lo; ++x) {
            blend_pixel_at(x);
        }
        for (int x = safe_hi + 1; x <= x_hi; ++x) {
            blend_pixel_at(x);
        }
        return;
    }
    for (int x = x_lo; x <= x_hi; ++x) {
        blend_pixel_at(x);
    }
}

auto Painter::set_alpha(double a) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::SetAlpha;
        cmd.alpha = (a < 0.0) ? 0.0 : (a > 1.0 ? 1.0 : a);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    global_alpha_ = (a < 0.0) ? 0.0 : (a > 1.0 ? 1.0 : a);
}

// ---- GPU 层缓存命令（仅录制模式；Direct 模式 no-op——软件直绘走 paint_cache_ 位图路径）----

auto Painter::begin_layer(std::uint64_t key, const Size &size) const -> void {
    if (!is_recording()) {
        return;
    }
    DrawCmd cmd;
    cmd.kind = CmdKind::BeginLayer;
    cmd.bounds = Rect{.origin = Point{.x = 0.0F, .y = 0.0F}, .size = size};
    cmd.aux_key = key;
    recording_stack_.back()->push_cmd(cmd);
}

auto Painter::end_layer() const -> void {
    if (!is_recording()) {
        return;
    }
    DrawCmd cmd;
    cmd.kind = CmdKind::EndLayer;
    recording_stack_.back()->push_cmd(cmd);
}

auto Painter::draw_layer(std::uint64_t key, const Matrix2D &matrix, float src_scale) const -> void {
    if (!is_recording()) {
        return;
    }
    DrawCmd cmd;
    cmd.kind = CmdKind::DrawLayer;
    cmd.aux_key = key;
    cmd.matrix_idx = recording_stack_.back()->add_matrix(matrix);
    cmd.composite_scale = src_scale;
    recording_stack_.back()->push_cmd(cmd);
}

auto Painter::composite(const Painter &src, const Matrix2D &matrix) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Composite;
        cmd.matrix_idx = recording_stack_.back()->add_matrix(matrix);
        cmd.composite_scale = src.scale_;
        // to_image() 是本次调用的临时产物：走移动版入池，省掉整帧缓冲的第二份拷贝。
        cmd.image_idx = recording_stack_.back()->add_image(src.to_image());
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (width_ <= 0 || height_ <= 0 || src.width() <= 0 || src.height() <= 0) {
        return;
    }
    composite_pixels(src.pixels_.data(), src.width(), src.height(), src.scale_, matrix);
}

// NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): 只接管成员 pixels_
auto Painter::composite(Painter &&src, const Matrix2D &matrix) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Composite;
        cmd.matrix_idx = recording_stack_.back()->add_matrix(matrix);
        cmd.composite_scale = src.scale_;
        // 先按源尺寸/缩放构造快照，再把像素缓冲整体移动入池：与 to_image() 的临时产物
        // 同语义，但省掉一次整帧拷贝。src 在合成后不再使用，掏空其缓冲是安全的。
        Image img;
        img.width = src.width_;
        img.height = src.height_;
        // 只接管像素缓冲（整对象 move 会连矩阵/裁剪栈一起搬，既无必要也会提前掏空 src）。
        img.pixels = std::move(src.pixels_);
        cmd.image_idx = recording_stack_.back()->add_image(std::move(img));
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (width_ <= 0 || height_ <= 0 || src.width() <= 0 || src.height() <= 0) {
        return;
    }
    composite_pixels(src.pixels_.data(), src.width(), src.height(), src.scale_, matrix);
}

auto Painter::composite(const Image &src, const Matrix2D &matrix, float src_scale) -> void {
    // 录制态：缓存 DL（含 cache_layer 位图 / 像素缓存）回放进祖先录制时，必须把该合成
    // 重新录为 Composite 命令而非就地执行——否则祖先 DL 不含本合成，回放时子树像素缺失
    // （GridView 的 AppCell 像素缓存表现为单元格整体透明）。
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Composite;
        cmd.matrix_idx = recording_stack_.back()->add_matrix(matrix);
        cmd.composite_scale = src_scale;
        cmd.image_idx = recording_stack_.back()->add_image(src);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    if (width_ <= 0 || height_ <= 0 || src.width <= 0 || src.height <= 0) {
        return;
    }
    // 同 draw_image：composite_pixels 按 width/height 索引裸指针，
    // 故须先确认缓冲确实覆盖 width*height*4，否则声明尺寸虚高的 Image 会导致越界读。
    if (static_cast<std::uint64_t>(src.pixels.size()) <
        static_cast<std::uint64_t>(src.width) * static_cast<std::uint64_t>(src.height) * 4U) {
        return;
    }
    composite_pixels(src.pixels.data(), src.width, src.height, src_scale, matrix);
}

auto Painter::to_image() const -> Image {
    Image img;
    img.width = width_;
    img.height = height_;
    img.pixels = pixels_;  // 拷贝设备像素缓冲
    return img;
}

auto Painter::composite_pixels(const std::uint8_t *spix, int sw, int sh, float sscale, const Matrix2D &matrix) -> void {
    detail::PaintTimer guard{&g_pt.composite};
    init_gamma_tables();
    const float lw = static_cast<float>(sw) / sscale;
    const float lh = static_cast<float>(sh) / sscale;

    // 源内容四角在逻辑空间的包围盒（物理像素），用于限定遍历范围。
    const Point corners[4] = {Point{.x = 0, .y = 0}, Point{.x = lw, .y = 0}, Point{.x = 0, .y = lh},
                              Point{.x = lw, .y = lh}};
    int minx = width_;
    int miny = height_;
    int maxx = 0;
    int maxy = 0;
    for (const auto corner : corners) {
        Point p = matrix.apply_to_point(corner);
        p.x *= scale_;
        p.y *= scale_;
        minx = std::min(minx, static_cast<int>(std::floor(p.x)));
        miny = std::min(miny, static_cast<int>(std::floor(p.y)));
        maxx = std::max(maxx, static_cast<int>(std::ceil(p.x)));
        maxy = std::max(maxy, static_cast<int>(std::ceil(p.y)));
    }
    minx = std::max(0, minx);
    miny = std::max(0, miny);
    maxx = std::min(width_ - 1, maxx);
    maxy = std::min(height_ - 1, maxy);
    {
        // 收缩进裁剪交集（半开→闭区间适配）：裁剪外像素 set_pixel 恒丢弃。
        int cx1 = maxx + 1;
        int cy1 = maxy + 1;
        if (!shrink_to_clips(minx, miny, cx1, cy1)) {
            return;
        }
        maxx = cx1 - 1;
        maxy = cy1 - 1;
    }
    if (maxx < minx || maxy < miny) {
        return;
    }

    const Matrix2D inv = matrix.inverse();

    // ---- 可分离仿射 + 同 scale 快路径（纯平移 / 非均匀缩放 / 翻转及其复合）----
    // 输入矩阵的 m12、m21 恰为 0 时逆变换同样可分离（逆矩阵同名分量为 0），故 lp.x 只依赖
    // x、lp.y 只依赖 y：把慢路径的逐像素映射预计算为两张一维映射表——表项用与慢路径**逐字相同**
    // 的浮点表达式求得，故结果逐位一致（无需假设 (x+0.5)/s*s 往返无舍入）。
    // 内层随之退化为「查表 + 连续内存扫描」：滚动容器每帧离屏 blit 走纯平移分支，缩放 / 翻转
    // 动画走对角分量非 1 的分支（此前一律落慢路径，实测单像素成本差一个数量级）。
    // 前置条件：范围已收缩进裁剪交集（shrink_to_clips 与 set_pixel 的矩形裁剪判据逐字一致，
    // 故区间内像素必然通过裁剪）；圆角裁剪按 SDF 覆盖度加权、global_alpha<1 需按像素乘 alpha，
    // 二者 set_pixel 另有语义，保守回退慢路径。
    if (matrix.m12 == 0.0F && matrix.m21 == 0.0F && sscale == scale_ && !has_rounded_clip_ && global_alpha_ == 1.0) {
        // 单线程 UI 每帧复用，避免逐帧分配（表长 = 目标遍历宽/高，量级为视口尺寸）。
        thread_local std::vector<int> sx_map;
        thread_local std::vector<int> sy_map;
        sx_map.resize(static_cast<std::size_t>(maxx) - static_cast<std::size_t>(minx) + 1U);
        sy_map.resize(static_cast<std::size_t>(maxy) - static_cast<std::size_t>(miny) + 1U);
        for (int x = minx; x <= maxx; ++x) {
            const Point lp = inv.apply_to_point(Point{.x = (x + 0.5F) / scale_, .y = 0.0F});
            sx_map[static_cast<std::size_t>(x - minx)] =
                (lp.x >= 0.0F && lp.x < lw) ? static_cast<int>(std::floor(lp.x * sscale)) : -1;
        }
        for (int y = miny; y <= maxy; ++y) {
            const Point lp = inv.apply_to_point(Point{.x = 0.0F, .y = (y + 0.5F) / scale_});
            sy_map[static_cast<std::size_t>(y - miny)] =
                (lp.y >= 0.0F && lp.y < lh) ? static_cast<int>(std::floor(lp.y * sscale)) : -1;
        }
        // 有效列为连续区间：先收缩掉两端越界列，省去内层的逐像素判断。
        int vx0 = minx;
        int vx1 = maxx;
        while (vx0 <= vx1 && sx_map[static_cast<std::size_t>(vx0 - minx)] < 0) {
            ++vx0;
        }
        while (vx1 >= vx0 && sx_map[static_cast<std::size_t>(vx1 - minx)] < 0) {
            --vx1;
        }
        const std::size_t dst_stride = static_cast<std::size_t>(width_) * 4U;
        const std::size_t src_stride = static_cast<std::size_t>(sw) * 4U;
        for (int y = miny; y <= maxy; ++y) {
            const int sy = sy_map[static_cast<std::size_t>(y - miny)];
            if (sy < 0) {
                continue;
            }
            const std::uint8_t *srow = spix + (static_cast<std::size_t>(sy) * src_stride);
            std::uint8_t *drow = pixels_.data() + (static_cast<std::size_t>(y) * dst_stride);
            for (int x = vx0; x <= vx1; ++x) {
                const int sx = sx_map[static_cast<std::size_t>(x - minx)];
                if (sx < 0) {
                    continue;
                }
                const std::uint8_t *sp = srow + (static_cast<std::size_t>(sx) * 4U);
                const std::uint8_t sa = sp[3];
                if (sa == 0) {
                    continue;  // 与慢路径的 c.a > 0 判据一致（全透明源不写目标）
                }
                std::uint8_t *dp = drow + (static_cast<std::size_t>(x) * 4U);
                if (sa == 255) {
                    // 与 set_pixel 的不透明快路径一致：sRGB↔线性往返恒等，直接覆写。
                    dp[0] = sp[0];
                    dp[1] = sp[1];
                    dp[2] = sp[2];
                    dp[3] = 255;
                    continue;
                }
                const float a = static_cast<float>(sa) / 255.0F;
                blend_srgb_over_region(dp, sp[0], sp[1], sp[2], a, a, a, 1);
            }
        }
        return;
    }

    // ---- 一般仿射（旋转 / 斜切）：逐像素映射 ----
    // 与旧实现逐位一致：坐标表达式与 `apply_to_point` / `set_pixel` 的分支次序逐字相同，
    // 只把可安全提升的量提出循环——列中心 x 及其两个线性乘项每次调用算一遍（旧实现每行每像素
    // 一次除法 + 两次乘法），行中心 y 与它的两个乘项每行一遍。不改成增量累加：浮点结合律差异会
    // 让边缘像素跳 1 格。暂存布局：[0, cols) 为 `inv.m11 * xc`，[cols, 2·cols) 为 `inv.m21 * xc`。
    const std::size_t cols = static_cast<std::size_t>(maxx) - static_cast<std::size_t>(minx) + 1U;
    composite_x_.resize(cols * 2U);
    float *const prod_x = composite_x_.data();
    float *const prod_y = composite_x_.data() + cols;
    for (int x = minx; x <= maxx; ++x) {
        const float xc = (x + 0.5F) / scale_;
        const std::size_t i = static_cast<std::size_t>(x - minx);
        prod_x[i] = inv.m11 * xc;
        prod_y[i] = inv.m21 * xc;
    }
    const bool inline_write = !has_rounded_clip_;  // 有圆角裁剪时仍由 set_pixel 施加 SDF 覆盖度
    // `global_alpha == 1` 时 `quantize_global_alpha` 是恒等（lround(a) 夹取后仍是 a），
    // 直接取源 alpha，省掉逐像素的 float→double 提升与 lround。谓词不变量，分支可预测。
    const bool ga_one = inline_write && global_alpha_ == 1.0;
    const std::size_t dst_stride = static_cast<std::size_t>(width_) * 4U;
    for (int y = miny; y <= maxy; ++y) {
        const float yc = (y + 0.5F) / scale_;
        const float row_x = inv.m12 * yc;
        const float row_y = inv.m22 * yc;
        std::uint8_t *drow = pixels_.data() + (static_cast<std::size_t>(y) * dst_stride);
        for (int x = minx; x <= maxx; ++x) {
            const std::size_t i = static_cast<std::size_t>(x - minx);
            const float lpx = prod_x[i] + row_x + inv.tx;
            const float lpy = prod_y[i] + row_y + inv.ty;
            // 与旧实现同序：先判界（NaN 落到「不写」一侧）再取样。
            if (lpx >= 0.0F && lpx < lw && lpy >= 0.0F && lpy < lh) {
                const int sx = static_cast<int>(std::floor(lpx * sscale));
                const int sy = static_cast<int>(std::floor(lpy * sscale));
                const std::size_t si =
                    ((static_cast<std::size_t>(sy) * static_cast<std::size_t>(sw)) + static_cast<std::size_t>(sx)) * 4U;
                const std::uint8_t *sp = spix + si;
                if (sp[3] != 0) {  // 与 set_pixel 的 c.a > 0 判据一致（全透明源不写目标）
                    if (!inline_write) {
                        set_pixel(x, y, Color{sp[0], sp[1], sp[2], sp[3]});
                    } else {
                        // 内联 set_pixel 的无圆角分支：clips 已由 shrink_to_clips 收缩、coverage 恒 1，
                        // 先按唯一口径量化全局透明度，再走「a == 255 直写 / 否则线性光混合」。
                        std::uint8_t *dp = drow + (static_cast<std::size_t>(x) * 4U);
                        const std::uint8_t a = ga_one ? sp[3] : detail::quantize_global_alpha(sp[3], global_alpha_);
                        if (a == 255) {
                            dp[0] = sp[0];
                            dp[1] = sp[1];
                            dp[2] = sp[2];
                            dp[3] = 255;
                        } else {
                            const float af = static_cast<float>(a) / 255.0F;
                            blend_srgb_over_region(dp, sp[0], sp[1], sp[2], af, af, af, 1);
                        }
                    }
                }
            }
        }
    }
}

// ---------- 渐变绘制 ----------

namespace {
/// 在色标数组中按 t∈[0,1] 线性插值 RGBA。
auto sample_gradient(const std::vector<Color> &colors, const std::vector<float> &stops, float t) -> Color {
    if (colors.empty()) {
        return Color{};
    }
    if (colors.size() == 1 || t <= 0.0F) {
        return colors.front();
    }
    if (t >= 1.0F) {
        return colors.back();
    }
    // 找到 t 所在的区间。colors/stops 由调用方传入，长度可能不一致（如反序列化的
    // DisplayList 或用户直接调用），故索引上界取两者较小值，避免 colors[i+1] 越界读。
    const std::size_t n = std::min(colors.size(), stops.size());
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (t >= stops[i] && t <= stops[i + 1]) {
            const float range = stops[i + 1] - stops[i];
            const float frac = (range > 0.0F) ? (t - stops[i]) / range : 0.0F;
            const Color &a = colors[i];
            const Color &b = colors[i + 1];
            return Color{
                static_cast<std::uint8_t>(a.r + ((b.r - a.r) * frac)),
                static_cast<std::uint8_t>(a.g + ((b.g - a.g) * frac)),
                static_cast<std::uint8_t>(a.b + ((b.b - a.b) * frac)),
                static_cast<std::uint8_t>(a.a + ((b.a - a.a) * frac)),
            };
        }
    }
    return colors.back();
}

/// 单调区间的分段采样：t 沿 x 单向推进时，色标区间索引只前进不回退，省去逐像素
/// sample_gradient 的线性搜索。与 sample_gradient 共用同一插值表达式与量化口径；
/// 仅当 stops 已规范化（非降、覆盖 [0,1]、colors/stops 等长）时调用，其余形态走回退。
struct GradientSpan {
    const std::vector<Color> *colors;
    const std::vector<float> *stops;
    std::size_t seg;
    bool increasing;

    /// @brief 按 sample 的同一条件推进色标段号并返回；仅在 0 < t < 1 时调用（饱和端点不推进）。
    auto locate(float t) -> std::size_t {
        const std::size_t n = stops->size();
        if (increasing) {
            while (seg + 2U < n && t > (*stops)[seg + 1U]) {
                ++seg;
            }
        } else {
            while (seg > 0U && t <= (*stops)[seg]) {
                --seg;
            }
        }
        return seg;
    }

    auto sample(float t) -> Color {
        if (colors->size() == 1 || t <= 0.0F) {
            return colors->front();
        }
        if (t >= 1.0F) {
            return colors->back();
        }
        const std::size_t n = stops->size();
        if (increasing) {
            while (seg + 2U < n && t > (*stops)[seg + 1U]) {
                ++seg;
            }
        } else {
            while (seg > 0U && t <= (*stops)[seg]) {
                --seg;
            }
        }
        const float range = (*stops)[seg + 1U] - (*stops)[seg];
        const float frac = (range > 0.0F) ? (t - (*stops)[seg]) / range : 0.0F;
        const Color &a = (*colors)[seg];
        const Color &b = (*colors)[seg + 1U];
        return Color{
            static_cast<std::uint8_t>(a.r + ((b.r - a.r) * frac)),
            static_cast<std::uint8_t>(a.g + ((b.g - a.g) * frac)),
            static_cast<std::uint8_t>(a.b + ((b.b - a.b) * frac)),
            static_cast<std::uint8_t>(a.a + ((b.a - a.a) * frac)),
        };
    }
};
}  // namespace

auto Painter::draw_linear_gradient(const Rect &area, Point start, Point end, const std::vector<Color> &colors,
                                   const std::vector<float> &stops) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::LinearGradient;
        cmd.bounds = area;
        cmd.pt0 = start;
        cmd.pt1 = end;
        cmd.col_idx = recording_stack_.back()->add_colors(colors);
        cmd.flt_idx = recording_stack_.back()->add_floats(stops);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.gradient};
    init_gamma_tables();
    if (colors.empty() || stops.empty()) {
        return;
    }
    const Rect pr = scale_rect(area, scale_);
    int x0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.x)));
    int y0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.y)));
    int x1 = static_cast<int>(std::ceil(std::min(static_cast<float>(width_), pr.origin.x + pr.size.width)));
    int y1 = static_cast<int>(std::ceil(std::min(static_cast<float>(height_), pr.origin.y + pr.size.height)));
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;  // 裁剪外纯白扫
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(std::max(0, x1 - x0)) *
                                            static_cast<std::uint64_t>(std::max(0, y1 - y0)));

    // 渐变方向向量（物理像素空间）
    const float sx = start.x * scale_;
    const float sy = start.y * scale_;
    const float ex = end.x * scale_;
    const float ey = end.y * scale_;
    float dx = ex - sx;
    float dy = ey - sy;
    const float len_sq = (dx * dx) + (dy * dy);
    if (len_sq < 0.001F) {
        // 退化：方向为零，用首色填充
        fill_rect(area, colors.front());
        return;
    }
    const float inv_len_sq = 1.0F / len_sq;

    const bool fast = !has_rounded_clip_ && clip_stack_.empty();
    // SIMD 扫描线快路径：仅双色标 + 全不透明（a=255）且无任何裁剪时启用，与标量黄金逐位一致；
    // 其余回落「圆角/矩形裁剪感知」优化路径（见下），再不行才逐像素 set_pixel。
    const bool simd_grad = fast && colors.size() == 2 && stops.size() == 2 && colors[0].a == 255 && colors[1].a == 255;
    if (simd_grad) {
        for (int y = y0; y < y1; ++y) {
            std::uint8_t *row =
                pixels_.data() +
                (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) *
                 4U);
            const int w = x1 - x0;
            const std::uint8_t g0[4] = {colors[0].r, colors[0].g, colors[0].b, 255};
            const std::uint8_t g1[4] = {colors[1].r, colors[1].g, colors[1].b, 255};
            const float py = (static_cast<float>(y) - sy) * dy;
            gradient_linear_fill(row, x0, w, sx, py, dx, dy, inv_len_sq, g0, g1, stops[0], stops[1] - stops[0]);
        }
        return;
    }

    // 圆角/矩形裁剪感知优化路径（仿 fill_rect_slow_path）：预收集全部圆角裁剪的 coverage=1 阈值；
    // 逐行用 rounded_full_x_range 求全覆写 x 区间（多圆角裁剪取交集），区间内 coverage 恒为 1，
    // 直接 source-over（与 set_pixel 位级一致，跳过逐像素裁剪栈遍历 + SDF）；仅四角圆弧过渡带
    // 走 set_pixel 逐像素 coverage。banner 卡片渐变（圆角裁剪 + 每帧重绘）此前全走慢路径，此优化为主因。
    struct GradRoundedInfo {
        const ClipRegion *cr;
        float threshold;
    };
    // 常规裁剪栈（≤8 层圆角）走栈上定长缓冲，省掉每次渐变的一次 new/delete；
    // 仅在异常深的裁剪栈下才回落 vector。
    constexpr int grad_rounded_stack_cap = 8;
    std::array<GradRoundedInfo, static_cast<std::size_t>(grad_rounded_stack_cap)> grad_rounded_buf{};
    std::vector<GradRoundedInfo> grad_rounded_heap;
    int grad_rounded_n = 0;
    for (const ClipRegion &cr : clip_stack_) {
        if (cr.rounded && cr.radius > 0.0F) {
            const GradRoundedInfo info{.cr = &cr, .threshold = cr.anti_alias ? -0.5F : 0.0F};
            if (grad_rounded_n < grad_rounded_stack_cap) {
                grad_rounded_buf[static_cast<std::size_t>(grad_rounded_n)] = info;
            } else {
                if (grad_rounded_heap.empty()) {
                    grad_rounded_heap.assign(grad_rounded_buf.begin(), grad_rounded_buf.end());
                }
                grad_rounded_heap.push_back(info);
            }
            ++grad_rounded_n;
        }
    }
    const GradRoundedInfo *grad_rounded_infos =
        grad_rounded_heap.empty() ? grad_rounded_buf.data() : grad_rounded_heap.data();
    const int grad_rounded_count =
        grad_rounded_heap.empty() ? grad_rounded_n : static_cast<int>(grad_rounded_heap.size());
    // 停止点规范化：仅当「本可走分段路径、唯独末个色标早于 1」时补一个终点色标（取尾色），
    // 让尾部平台区也走分段批量写入。补出的段两端同色，插值结果与 sample_gradient 的尾色
    // 回退逐位一致；首标晚于 0、乱序、色标与颜色长度不符等形态保持原逐像素采样，不改像素。
    std::vector<Color> normalized_colors;
    std::vector<float> normalized_stops;
    if (colors.size() == stops.size() && stops.size() >= 2 && stops.front() <= 0.0F && stops.back() < 1.0F &&
        std::is_sorted(stops.begin(), stops.end())) {
        normalized_colors = colors;
        normalized_stops = stops;
        normalized_colors.push_back(colors.back());
        normalized_stops.push_back(1.0F);
    }
    const std::vector<Color> &gcolors = normalized_colors.empty() ? colors : normalized_colors;
    const std::vector<float> &gstops = normalized_stops.empty() ? stops : normalized_stops;
    // 多色标：stops 覆盖 [0,1] 且非降序时，t 在行内单调，当前色标区间可随 x 单向推进，
    // 免去逐像素 sample_gradient 的区间线性搜索；其余形态保持原逐像素采样。
    const std::size_t n_seg = std::min(gcolors.size(), gstops.size());
    bool segmented = gcolors.size() == gstops.size() && n_seg >= 2 && gstops.front() <= 0.0F && gstops.back() >= 1.0F;
    if (segmented) {
        for (std::size_t si = 1; si < n_seg; ++si) {
            if (gstops[si] < gstops[si - 1]) {
                segmented = false;
                break;
            }
        }
    }
    const auto ga = static_cast<float>(global_alpha_);  // 与 set_pixel 一致的全局透明度
    for (int y = y0; y < y1; ++y) {
        std::uint8_t *row =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) * 4U);
        // 本行全覆写 x 区间 = 所有圆角裁剪各行全覆写范围的交集（无圆角裁剪时即 [x0,x1)）。
        int safe_x0 = x0;
        int safe_x1 = x1;
        for (int ci = 0; ci < grad_rounded_count; ++ci) {
            const GradRoundedInfo &ri = grad_rounded_infos[ci];
            const auto [fx0, fx1] = rounded_full_x_range(*ri.cr, y, ri.threshold);
            safe_x0 = std::max(safe_x0, fx0);
            safe_x1 = std::min(safe_x1, fx1);
        }
        if (safe_x0 >= safe_x1) {
            safe_x0 = safe_x1 = x0;  // 退化：整行走逐像素 set_pixel
        }
        // 左过渡区（圆弧）：逐像素 coverage（set_pixel 含裁剪 + gamma）
        for (int x = x0; x < safe_x0; ++x) {
            float t = (((static_cast<float>(x) - sx) * dx) + ((static_cast<float>(y) - sy) * dy)) * inv_len_sq;
            t = std::max(0.0F, std::min(1.0F, t));
            set_pixel(x, y, sample_gradient(colors, stops, t));
        }
        // 行内全覆写区：coverage 恒为 1，直接 source-over（与 set_pixel 位级一致）
        if (safe_x0 < safe_x1) {
            float t = (((static_cast<float>(safe_x0) - sx) * dx) + ((static_cast<float>(y) - sy) * dy)) * inv_len_sq;
            const float t_step = dx * inv_len_sq;  // 沿 +x 每像素 t 增量（t 沿 x 线性）
            // 恒等色整段批量写入：alpha 判定与下方逐像素分支逐字一致。
            const auto fill_constant = [&](int xa, int xb, const Color &col) {
                if (xb <= xa) {
                    return;
                }
                const int ca = detail::quantize_global_alpha(col.a, static_cast<double>(ga));
                const int ca_c = ca;
                const int cnt = xb - xa;
                std::uint8_t *p = row + (static_cast<std::size_t>(xa - x0) * 4U);
                if (ca_c >= 255) {
                    for (int k = 0; k < cnt; ++k) {
                        std::uint8_t *px = p + (static_cast<std::size_t>(k) * 4U);
                        px[0] = col.r;
                        px[1] = col.g;
                        px[2] = col.b;
                        px[3] = 255;
                    }
                } else if (ca_c > 0) {
                    const float a = static_cast<float>(ca_c) / 255.0F;
                    blend_srgb_over_region(p, col.r, col.g, col.b, a, a, a, cnt);
                }
            };
            if (!segmented) {
                for (int x = safe_x0; x < safe_x1; ++x) {
                    t = std::max(0.0F, std::min(1.0F, t));
                    const Color c = sample_gradient(colors, stops, t);
                    t += t_step;
                    std::uint8_t *p = row + (static_cast<std::size_t>(x - x0) * 4U);
                    // 与 set_pixel 一致：同一助手折算 alpha，再判不透明快路径 / gamma 混合。
                    const int ca = detail::quantize_global_alpha(c.a, static_cast<double>(ga));
                    const int ca_c = ca;
                    if (ca_c >= 255) {
                        p[0] = c.r;
                        p[1] = c.g;
                        p[2] = c.b;
                        p[3] = 255;
                    } else if (ca_c <= 0) {
                    } else {
                        const float a = static_cast<float>(ca_c) / 255.0F;
                        blend_srgb_over_region(p, c.r, c.g, c.b, a, a, a, 1);
                    }
                }
            } else {
                // t 单调：色标区间随 x 单向推进；落在 t 钳位平台（0 或 1）的尾部是常数色，整段批量。
                std::size_t seg = (t_step >= 0.0F) ? 0U : (n_seg - 2U);
                int x = safe_x0;
                while (x < safe_x1) {
                    t = std::max(0.0F, std::min(1.0F, t));
                    Color c;
                    bool saturated = false;
                    if (t <= 0.0F) {
                        c = gcolors.front();
                        saturated = (t_step <= 0.0F);
                    } else if (t >= 1.0F) {
                        c = gcolors.back();
                        saturated = (t_step >= 0.0F);
                    } else {
                        if (t_step >= 0.0F) {
                            while (seg + 2U < n_seg && t > gstops[seg + 1U]) {
                                ++seg;
                            }
                        } else {
                            while (seg > 0U && t <= gstops[seg]) {
                                --seg;
                            }
                        }
                        const float range = gstops[seg + 1U] - gstops[seg];
                        const float frac = (range > 0.0F) ? (t - gstops[seg]) / range : 0.0F;
                        const Color &ca = gcolors[seg];
                        const Color &cb = gcolors[seg + 1U];
                        c = Color{
                            static_cast<std::uint8_t>(ca.r + ((cb.r - ca.r) * frac)),
                            static_cast<std::uint8_t>(ca.g + ((cb.g - ca.g) * frac)),
                            static_cast<std::uint8_t>(ca.b + ((cb.b - ca.b) * frac)),
                            static_cast<std::uint8_t>(ca.a + ((cb.a - ca.a) * frac)),
                        };
                    }
                    if (saturated) {
                        fill_constant(x, safe_x1, c);
                        break;
                    }
                    std::uint8_t *p = row + (static_cast<std::size_t>(x - x0) * 4U);
                    const int ca_c = detail::quantize_global_alpha(c.a, static_cast<double>(ga));
                    if (ca_c >= 255) {
                        p[0] = c.r;
                        p[1] = c.g;
                        p[2] = c.b;
                        p[3] = 255;
                    } else if (ca_c > 0) {
                        const float a = static_cast<float>(ca_c) / 255.0F;
                        blend_srgb_over_region(p, c.r, c.g, c.b, a, a, a, 1);
                    }
                    t += t_step;
                    ++x;
                }
            }
        }
        // 右过渡区（圆弧）：逐像素 coverage
        for (int x = safe_x1; x < x1; ++x) {
            float t = (((static_cast<float>(x) - sx) * dx) + ((static_cast<float>(y) - sy) * dy)) * inv_len_sq;
            t = std::max(0.0F, std::min(1.0F, t));
            set_pixel(x, y, sample_gradient(colors, stops, t));
        }
    }
}

auto Painter::draw_radial_gradient(const Rect &area, Point center, float radius, const std::vector<Color> &colors,
                                   const std::vector<float> &stops) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::RadialGradient;
        cmd.bounds = area;
        cmd.pt0 = center;
        cmd.f0 = radius;
        cmd.col_idx = recording_stack_.back()->add_colors(colors);
        cmd.flt_idx = recording_stack_.back()->add_floats(stops);
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.gradient};
    init_gamma_tables();
    if (colors.empty() || stops.empty() || radius <= 0.0F) {
        return;
    }
    const Rect pr = scale_rect(area, scale_);
    int x0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.x)));
    int y0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.y)));
    int x1 = static_cast<int>(std::ceil(std::min(static_cast<float>(width_), pr.origin.x + pr.size.width)));
    int y1 = static_cast<int>(std::ceil(std::min(static_cast<float>(height_), pr.origin.y + pr.size.height)));
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;  // 裁剪外纯白扫
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(std::max(0, x1 - x0)) *
                                            static_cast<std::uint64_t>(std::max(0, y1 - y0)));

    const float cx = center.x * scale_;
    const float cy = center.y * scale_;
    const float r = radius * scale_;
    const float inv_r = 1.0F / r;

    const bool fast = !has_rounded_clip_ && clip_stack_.empty();
    // SIMD 扫描线快路径：仅双色标 + 全不透明（a=255）且无任何裁剪时启用，与标量黄金逐位一致。
    const bool simd_grad = fast && colors.size() == 2 && stops.size() == 2 && colors[0].a == 255 && colors[1].a == 255;
    if (simd_grad) {
        for (int y = y0; y < y1; ++y) {
            std::uint8_t *row =
                pixels_.data() +
                (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) *
                 4U);
            const int w = x1 - x0;
            const std::uint8_t g0[4] = {colors[0].r, colors[0].g, colors[0].b, 255};
            const std::uint8_t g1[4] = {colors[1].r, colors[1].g, colors[1].b, 255};
            const float py = (static_cast<float>(y) - cy) * (static_cast<float>(y) - cy);  // (y - cy)^2
            gradient_radial_fill(row, x0, w, cx, py, inv_r, g0, g1, stops[0], stops[1] - stops[0]);
        }
        return;
    }

    // 圆角/矩形裁剪感知优化路径（同 draw_linear_gradient）：逐行求全覆写 x 区间，区间内直接
    // source-over，仅四角圆弧过渡带走 set_pixel。圆角裁剪下的径向渐变（如圆形光晕）同样受益。
    struct GradRoundedInfo {
        const ClipRegion *cr;
        float threshold;
    };
    // 常规裁剪栈（≤8 层圆角）走栈上定长缓冲，省掉每次渐变的一次 new/delete；
    // 仅在异常深的裁剪栈下才回落 vector。
    constexpr int radial_rounded_stack_cap = 8;
    std::array<GradRoundedInfo, static_cast<std::size_t>(radial_rounded_stack_cap)> grad_rounded_buf{};
    std::vector<GradRoundedInfo> grad_rounded_heap;
    int grad_rounded_n = 0;
    for (const ClipRegion &cr : clip_stack_) {
        if (cr.rounded && cr.radius > 0.0F) {
            const GradRoundedInfo info{.cr = &cr, .threshold = cr.anti_alias ? -0.5F : 0.0F};
            if (grad_rounded_n < radial_rounded_stack_cap) {
                grad_rounded_buf[static_cast<std::size_t>(grad_rounded_n)] = info;
            } else {
                if (grad_rounded_heap.empty()) {
                    grad_rounded_heap.assign(grad_rounded_buf.begin(), grad_rounded_buf.end());
                }
                grad_rounded_heap.push_back(info);
            }
            ++grad_rounded_n;
        }
    }
    const GradRoundedInfo *grad_rounded_infos =
        grad_rounded_heap.empty() ? grad_rounded_buf.data() : grad_rounded_heap.data();
    const int grad_rounded_count =
        grad_rounded_heap.empty() ? grad_rounded_n : static_cast<int>(grad_rounded_heap.size());
    const auto ga = static_cast<float>(global_alpha_);  // 与 set_pixel 一致的全局透明度

    // 多色标分段：仅当色标已规范化（等长、非降、首标 ≤0、末标 <1 时补尾平台）时，
    // 行内全覆写区按 t 的单调段推进色标索引，省去逐像素 sample_gradient 的线性搜索。
    // 补出的尾段两端同色，插值结果与 sample_gradient 的 t>末标回退 colors.back() 逐位一致。
    // 其余形态（乱序、长度不符等）保持原逐像素采样，不改像素。
    std::vector<Color> normalized_colors;
    std::vector<float> normalized_stops;
    if (colors.size() == stops.size() && stops.size() >= 2 && stops.front() <= 0.0F &&
        std::is_sorted(stops.begin(), stops.end())) {
        normalized_colors = colors;
        normalized_stops = stops;
        if (normalized_stops.back() < 1.0F) {
            normalized_colors.push_back(colors.back());
            normalized_stops.push_back(1.0F);
        }
    }
    const bool radial_segmented =
        !normalized_stops.empty() && normalized_stops.front() <= 0.0F && normalized_stops.back() >= 1.0F;
    // 按段复用扫描线内核的守卫：全不透明色 + 全局透明度为 1 + 无圆角裁剪（全覆写区即行区间）。
    // 成立时同段连续 run 交给 gradient_radial_fill；否则逐像素采样，写出口径不变。
    const bool span_batch =
        radial_segmented && global_alpha_ == 1.0 && grad_rounded_count == 0 &&
        std::all_of(normalized_colors.begin(), normalized_colors.end(), [](const Color &c) { return c.a == 255; });

    // 行内全覆写区的像素写入：分段与回退两路共用，量化与混合口径逐字一致。
    const auto write_opaque_pixel = [&](std::uint8_t *row_ptr, int x_base, int x, const Color &c) -> void {
        std::uint8_t *p = row_ptr + (static_cast<std::size_t>(x - x_base) * 4U);
        const int ca_c = detail::quantize_global_alpha(c.a, static_cast<double>(ga));
        if (ca_c >= 255) {
            p[0] = c.r;
            p[1] = c.g;
            p[2] = c.b;
            p[3] = 255;
        } else if (ca_c <= 0) {
        } else {
            const float a = static_cast<float>(ca_c) / 255.0F;
            blend_srgb_over_region(p, c.r, c.g, c.b, a, a, a, 1);
        }
    };
    for (int y = y0; y < y1; ++y) {
        std::uint8_t *row =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) * 4U);
        int safe_x0 = x0;
        int safe_x1 = x1;
        for (int ci = 0; ci < grad_rounded_count; ++ci) {
            const GradRoundedInfo &ri = grad_rounded_infos[ci];
            const auto [fx0, fx1] = rounded_full_x_range(*ri.cr, y, ri.threshold);
            safe_x0 = std::max(safe_x0, fx0);
            safe_x1 = std::min(safe_x1, fx1);
        }
        if (safe_x0 >= safe_x1) {
            safe_x0 = safe_x1 = x0;
        }
        // 左过渡区（圆弧）
        for (int x = x0; x < safe_x0; ++x) {
            const float px = static_cast<float>(x) - cx;
            const float py = static_cast<float>(y) - cy;
            const float dist = std::sqrt((px * px) + (py * py));
            float t = std::max(0.0F, std::min(1.0F, dist * inv_r));
            set_pixel(x, y, sample_gradient(colors, stops, t));
        }
        // 行内全覆写区
        if (safe_x0 < safe_x1) {
            const float py = static_cast<float>(y) - cy;
            if (radial_segmented) {
                // t = dist/r 在 x 方向呈 V 形：cx 左侧随 x 递减、右侧递增。按 cx 拆两段，
                // 各自单向推进色标索引；sqrt 几何与量化口径与回退路径逐字一致。
                // 守卫成立时，把同段且 t 严格在 (0,1) 内的连续 run 交给扫描线内核（RGB+A=255），
                // t 饱和端点仍走逐像素采样以保留 front()/back() 早退与段号不推进的语义。
                const std::size_t n = normalized_stops.size();
                const int left_end = std::min(safe_x1, std::max(safe_x0, static_cast<int>(std::floor(cx))));
                const float py2 = py * py;
                const auto fill_half = [&](int xa, int xb, bool increasing) {
                    if (xa >= xb) {
                        return;
                    }
                    GradientSpan span{.colors = &normalized_colors,
                                      .stops = &normalized_stops,
                                      .seg = increasing ? 0U : n - 2U,
                                      .increasing = increasing};
                    int x = xa;
                    while (x < xb) {
                        const float px = static_cast<float>(x) - cx;
                        const float dist = std::sqrt((px * px) + py2);
                        const float t = std::max(0.0F, std::min(1.0F, dist * inv_r));
                        const bool interior = t > 0.0F && t < 1.0F;
                        if (!interior) {
                            write_opaque_pixel(row, x0, x, span.sample(t));
                            ++x;
                            continue;
                        }
                        if (!span_batch) {
                            write_opaque_pixel(row, x0, x, span.sample(t));
                            ++x;
                            continue;
                        }
                        const std::size_t seg = span.locate(t);
                        int run_end = x + 1;
                        while (run_end < xb) {
                            const float rpx = static_cast<float>(run_end) - cx;
                            const float rdist = std::sqrt((rpx * rpx) + py2);
                            const float rt = std::max(0.0F, std::min(1.0F, rdist * inv_r));
                            const bool rinterior = rt > 0.0F && rt < 1.0F;
                            if (!rinterior) {
                                break;
                            }
                            std::size_t probe = seg;
                            if (increasing) {
                                while (probe + 2U < n && rt > normalized_stops[probe + 1U]) {
                                    ++probe;
                                }
                            } else {
                                while (probe > 0U && rt <= normalized_stops[probe]) {
                                    --probe;
                                }
                            }
                            if (probe != seg) {
                                break;  // 段切换：当前 run 在此收口，下一轮从新段开始
                            }
                            ++run_end;
                        }
                        const Color &ca = normalized_colors[seg];
                        const Color &cb = normalized_colors[seg + 1U];
                        const std::uint8_t g0[4] = {ca.r, ca.g, ca.b, 255};
                        const std::uint8_t g1[4] = {cb.r, cb.g, cb.b, 255};
                        const float stop0 = normalized_stops[seg];
                        gradient_radial_fill(row + (static_cast<std::size_t>(x - x0) * 4U), x, run_end - x, cx, py2,
                                             inv_r, g0, g1, stop0, normalized_stops[seg + 1U] - stop0);
                        x = run_end;
                    }
                };
                fill_half(safe_x0, left_end, false);
                fill_half(left_end, safe_x1, true);
            } else {
                for (int x = safe_x0; x < safe_x1; ++x) {
                    const float px = static_cast<float>(x) - cx;
                    const float dist = std::sqrt((px * px) + (py * py));
                    const float t = std::max(0.0F, std::min(1.0F, dist * inv_r));
                    write_opaque_pixel(row, x0, x, sample_gradient(colors, stops, t));
                }
            }
        }
        // 右过渡区（圆弧）
        for (int x = safe_x1; x < x1; ++x) {
            const float px = static_cast<float>(x) - cx;
            const float py = static_cast<float>(y) - cy;
            const float dist = std::sqrt((px * px) + (py * py));
            float t = std::max(0.0F, std::min(1.0F, dist * inv_r));
            set_pixel(x, y, sample_gradient(colors, stops, t));
        }
    }
}

auto Painter::draw_shadow(const Rect &shape, float offset_x, float offset_y, float blur_radius, Color color) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::Shadow;
        cmd.bounds = shape;
        cmd.f0 = offset_x;
        cmd.f1 = offset_y;
        cmd.f2 = blur_radius;
        cmd.color = color;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    // 阴影矩形（偏移后）
    const Rect shadow_rect{.origin = Point{.x = shape.origin.x + offset_x, .y = shape.origin.y + offset_y},
                           .size = shape.size};

    if (blur_radius <= 0.0F) {
        // 硬边阴影
        fill_rect(shadow_rect, color);
        return;
    }

    // 模糊阴影：扩展区域并逐像素计算覆盖度（简化高斯：距离衰减）
    const float expand = blur_radius * 2.0F;
    const Rect expanded{.origin = Point{.x = shadow_rect.origin.x - expand, .y = shadow_rect.origin.y - expand},
                        .size = Size{.width = shadow_rect.size.width + (expand * 2.0F),
                                     .height = shadow_rect.size.height + (expand * 2.0F)}};

    const Rect pr = scale_rect(expanded, scale_);
    int x0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.x)));
    int y0 = static_cast<int>(std::floor(std::max(0.0F, pr.origin.y)));
    int x1 = static_cast<int>(std::ceil(std::min(static_cast<float>(width_), pr.origin.x + pr.size.width)));
    int y1 = static_cast<int>(std::ceil(std::min(static_cast<float>(height_), pr.origin.y + pr.size.height)));
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;  // 裁剪外纯白扫（blend_pixel 经 set_pixel 恒丢弃）
    }
    init_gamma_tables();
    AURORA_PROFILE_COUNT(draw_calls, 1);

    // 阴影矩形（物理像素）
    const Rect spr = scale_rect(shadow_rect, scale_);
    const float blur_px = blur_radius * scale_;
    const float inv_blur = 1.0F / (blur_px > 0.0F ? blur_px : 1.0F);

    // 性能优化：阴影内部（矩形内）衰减因子恒为 1，等效于整块 fill_rect——直接走半透明
    // source-over 快路径（无逐像素 sqrt / 裁剪栈遍历），大幅降低大面积阴影（GridView
    // 多单元格 / banner 卡片）的重栅开销。仅对「扩展区 − 内部矩形」的边缘环做距离衰减羽化。
    fill_rect(shadow_rect, color);

    detail::PaintTimer guard{&g_pt.shadow};
    // 内部矩形的物理像素边界取与 fill_rect 一致的 ceil/floor（含右/下边界），
    // 使边缘环恰好从 fill 之外开始，不重不漏。横向边界以 floor(L)+1 / floor(R)+1 表示，
    // 与旧实现的 `fx < L` / `fx > R` 严格对应（内部段即两者之间的整数列）。
    const int sj0 = static_cast<int>(std::ceil(spr.origin.y));
    const int sj1 = static_cast<int>(std::floor(spr.origin.y + spr.size.height));

    // 边缘环按行解析羽化带：衰减因子只在 dist < blur_px 时非零，而扩展区比羽化带宽一倍，
    // 旧实现对整片逐像素 sqrt，其中一半输入的 alpha 截断为 0、不写入任何像素。这里先按行
    // 求出半宽 w = sqrt(blur² − dy²)，把横向迭代收进 [L−w, R+w]；带内逐像素算术（dx / dy /
    // sqrt / 截断 / blend_pixel）与原实现逐字相同，仅去掉恒零像素的迭代。
    // 左带取 x ≤ floor(L)、右带取 x ≥ floor(R)+1，与旧实现的 `fx < L` / `fx > R` 严格对应；
    // 矩形上下的行没有内部段（dx 恒为 0），左右带与其间的中段连成一段处理。
    const float spr_l = spr.origin.x;
    const float spr_r = spr.origin.x + spr.size.width;
    const float spr_t = spr.origin.y;
    const float spr_b = spr.origin.y + spr.size.height;
    const float blur2 = blur_px * blur_px;
    const int l_end = static_cast<int>(std::floor(spr_l)) + 1;  // 左带右界（不含）
    const int r_begin = static_cast<int>(std::floor(spr_r)) + 1;  // 右带左界（含）

    const auto paint_column = [&](int x, int y, float dx, float dy) -> void {
        const float dist = std::sqrt((dx * dx) + (dy * dy));
        float alpha_factor = 1.0F;
        if (dist > 0.0F) {
            alpha_factor = std::max(0.0F, 1.0F - (dist * inv_blur));
        }
        if (alpha_factor > 0.0F) {
            Color c = color;
            c.a = static_cast<std::uint8_t>(color.a * alpha_factor);
            if (c.a > 0) {
                blend_pixel(x, y, c);
            }
        }
    };

    for (int y = y0; y < y1; ++y) {
        const auto fy = static_cast<float>(y);
        const bool y_in = (y >= sj0 && y <= sj1);
        float dy = 0.0F;
        if (fy < spr_t) {
            dy = spr_t - fy;
        } else if (fy > spr_b) {
            dy = fy - spr_b;
        }
        // dy 恒定：dy ≥ blur 时本行 alpha 恒为 0（c.a 截断为 0），整行跳过。
        const float rem = blur2 - (dy * dy);
        if (rem <= 0.0F) {
            continue;
        }
        const float half = std::sqrt(rem) + 1.0F;  // +1 像素余量，边界像素不被误跳
        if (y_in) {
            // 内部段已由 fill_rect 覆盖，只扫左右两带（两带天然不重叠：l_end ≤ r_begin）。
            const int la = std::max(x0, static_cast<int>(std::ceil(spr_l - half)));
            const int lb = std::min(x1, l_end);
            for (int x = la; x < lb; ++x) {
                paint_column(x, y, spr_l - static_cast<float>(x), dy);
            }
            const int ra = std::max(x0, r_begin);
            const int rb = std::min(x1, static_cast<int>(std::floor(spr_r + half)) + 1);
            for (int x = ra; x < rb; ++x) {
                paint_column(x, y, static_cast<float>(x) - spr_r, dy);
            }
        } else {
            // 矩形上下的行：左带、中段（dx=0）、右带连成一段，dx 按旧分支口径取。
            const int xa = std::max(x0, static_cast<int>(std::ceil(spr_l - half)));
            const int xb = std::min(x1, static_cast<int>(std::floor(spr_r + half)) + 1);
            for (int x = xa; x < xb; ++x) {
                const auto fx = static_cast<float>(x);
                float dx = 0.0F;
                if (fx < spr_l) {
                    dx = spr_l - fx;
                } else if (fx > spr_r) {
                    dx = fx - spr_r;
                }
                paint_column(x, y, dx, dy);
            }
        }
    }
}

auto Painter::blur_region(const Rect &region, float radius) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::BlurRegion;
        cmd.bounds = region;
        cmd.f0 = radius;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.blur};
    if (radius <= 0.0F || width_ <= 0 || height_ <= 0) {
        return;
    }
    // 物理像素区域与模糊半径
    const Rect pr = scale_rect(region, scale_);
    const int x0 = std::max(0, static_cast<int>(std::floor(pr.origin.x)));
    const int y0 = std::max(0, static_cast<int>(std::floor(pr.origin.y)));
    const int x1 = std::min(width_, static_cast<int>(std::ceil(pr.origin.x + pr.size.width)));
    const int y1 = std::min(height_, static_cast<int>(std::ceil(pr.origin.y + pr.size.height)));
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    const int r = std::max(1, static_cast<int>(radius * scale_));
    const int rw = x1 - x0;
    const int rh = y1 - y0;

    // 分离式两遍 box blur（水平 → 垂直），边缘采样钳制到区域内（不漏采区外像素，
    // 毛玻璃语义下区域外背景不参与）。中间缓冲按容量复用（水平遍整块覆写，无需清零），
    // 避免每帧分配与零初始化。
    // SIMD 双实现：标量黄金 / SSE2 / AVX2 逐位一致，分发由 g_simd_level 决定。
    const std::size_t scratch_bytes = static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh) * 4U;
    if (blur_scratch_.size() < scratch_bytes) {
        blur_scratch_.resize(scratch_bytes);
    }
    aurora::detail::blur_region(pixels_.data(), width_, x0, y0, rw, rh, r, blur_scratch_.data());
}

auto Painter::blend_region(const Rect &region, BlendMode mode, Color tint, float strength) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::BlendRegion;
        cmd.bounds = region;
        cmd.blend_mode = mode;
        cmd.color = tint;
        cmd.f0 = strength;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.region};
    if (width_ <= 0 || height_ <= 0) {
        return;
    }
    strength = aurora::saturate(strength);
    if (strength <= 0.0F) {
        return;
    }
    const Rect pr = scale_rect(region, scale_);
    int x0 = std::max(0, static_cast<int>(std::floor(pr.origin.x)));
    int y0 = std::max(0, static_cast<int>(std::floor(pr.origin.y)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(pr.origin.x + pr.size.width)));
    int y1 = std::min(height_, static_cast<int>(std::ceil(pr.origin.y + pr.size.height)));
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    // 与逐像素原语同口径：矩形裁剪并入迭代域，圆角裁剪在像素循环内按 SDF 覆盖度衰减效果。
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    const int tr = tint.r;
    const int tg = tint.g;
    const int tb = tint.b;
    // 每通道的混合结果只取决于「目标通道值 + 该通道 tint」，故把当前模式折算成三张 256 项
    // 查表：像素循环里只剩查表与强度 lerp（原实现每像素一次 switch 与最多 6 次整除）。
    std::array<int, 256> lut_r{};
    std::array<int, 256> lut_g{};
    std::array<int, 256> lut_b{};
    for (int v = 0; v < 256; ++v) {
        switch (mode) {
            case BlendMode::Normal:
                lut_r[v] = tr;
                lut_g[v] = tg;
                lut_b[v] = tb;
                break;
            case BlendMode::Multiply:
                lut_r[v] = v * tr / 255;
                lut_g[v] = v * tg / 255;
                lut_b[v] = v * tb / 255;
                break;
            case BlendMode::Screen:
                lut_r[v] = 255 - ((255 - v) * (255 - tr) / 255);
                lut_g[v] = 255 - ((255 - v) * (255 - tg) / 255);
                lut_b[v] = 255 - ((255 - v) * (255 - tb) / 255);
                break;
            case BlendMode::Overlay:
                lut_r[v] = v < 128 ? 2 * v * tr / 255 : 255 - (2 * (255 - v) * (255 - tr) / 255);
                lut_g[v] = v < 128 ? 2 * v * tg / 255 : 255 - (2 * (255 - v) * (255 - tg) / 255);
                lut_b[v] = v < 128 ? 2 * v * tb / 255 : 255 - (2 * (255 - v) * (255 - tb) / 255);
                break;
            case BlendMode::Darken:
                lut_r[v] = std::min(v, tr);
                lut_g[v] = std::min(v, tg);
                lut_b[v] = std::min(v, tb);
                break;
            case BlendMode::Lighten:
                lut_r[v] = std::max(v, tr);
                lut_g[v] = std::max(v, tg);
                lut_b[v] = std::max(v, tb);
                break;
            case BlendMode::Difference:
                lut_r[v] = std::abs(v - tr);
                lut_g[v] = std::abs(v - tg);
                lut_b[v] = std::abs(v - tb);
                break;
            case BlendMode::Exclusion:
                lut_r[v] = v + tr - (2 * v * tr / 255);
                lut_g[v] = v + tg - (2 * v * tg / 255);
                lut_b[v] = v + tb - (2 * v * tb / 255);
                break;
            default:
                lut_r[v] = v;
                lut_g[v] = v;
                lut_b[v] = v;
                break;
        }
    }
    const bool rounded_clip = has_rounded_clip_;
    for (int y = y0; y < y1; ++y) {
        std::uint8_t *row = pixels_.data() + ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) * 4U) +
                            (static_cast<std::size_t>(x0) * 4U);
        for (int x = x0; x < x1; ++x) {
            float cov = 1.0F;
            if (rounded_clip) {
                for (const ClipRegion &cr : clip_stack_) {
                    cov *= cr.coverage(static_cast<float>(x), static_cast<float>(y));
                }
                if (cov <= 0.0F) {
                    continue;
                }
            }
            std::uint8_t *p = row + (static_cast<std::size_t>(x - x0) * 4U);
            const int sr = p[0];
            const int sg = p[1];
            const int sb = p[2];
            const int br = lut_r[static_cast<std::size_t>(sr)];
            const int bg = lut_g[static_cast<std::size_t>(sg)];
            const int bb = lut_b[static_cast<std::size_t>(sb)];
            const float s = rounded_clip ? strength * cov : strength;
            if (s >= 1.0F) {
                p[0] = aurora::saturate_u8(br);
                p[1] = aurora::saturate_u8(bg);
                p[2] = aurora::saturate_u8(bb);
                continue;
            }
            p[0] = aurora::saturate_u8(sr + static_cast<int>(s * static_cast<float>(br - sr)));
            p[1] = aurora::saturate_u8(sg + static_cast<int>(s * static_cast<float>(bg - sg)));
            p[2] = aurora::saturate_u8(sb + static_cast<int>(s * static_cast<float>(bb - sb)));
        }
    }
}

auto Painter::mask_region(const Rect &region, ShaderMaskKind kind, float strength) -> void {
    if (is_recording()) {
        DrawCmd cmd;
        cmd.kind = CmdKind::MaskRegion;
        cmd.bounds = region;
        cmd.mask_kind = kind;
        cmd.f0 = strength;
        recording_stack_.back()->push_cmd(cmd);
        return;
    }
    detail::PaintTimer guard{&g_pt.region};
    if (width_ <= 0 || height_ <= 0) {
        return;
    }
    strength = aurora::saturate(strength);
    if (strength <= 0.0F) {
        return;
    }
    const Rect pr = scale_rect(region, scale_);
    int x0 = std::max(0, static_cast<int>(std::floor(pr.origin.x)));
    int y0 = std::max(0, static_cast<int>(std::floor(pr.origin.y)));
    int x1 = std::min(width_, static_cast<int>(std::ceil(pr.origin.x + pr.size.width)));
    int y1 = std::min(height_, static_cast<int>(std::ceil(pr.origin.y + pr.size.height)));
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    // 与逐像素原语同口径：矩形裁剪并入迭代域，圆角裁剪在像素循环内按 SDF 覆盖度衰减效果。
    if (!shrink_to_clips(x0, y0, x1, y1)) {
        return;
    }
    AURORA_PROFILE_COUNT(draw_calls, 1);
    AURORA_PROFILE_COUNT(pixels_filled, static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0));
    const int rw = x1 - x0;
    const int rh = y1 - y0;
    const float cx = rw * 0.5F;
    const float cy = rh * 0.5F;
    const float max_r = std::sqrt((cx * cx) + (cy * cy)) + 1e-3F;
    const bool rounded_clip = has_rounded_clip_;
    // 线性类遮罩的因子只随行变化（行内常量）：按行预算 factor，行内只剩乘法，省掉每像素的
    // switch 与除法。其余类型中只有 RadialFade 逐像素变化；未识别的类型因子恒为 1（不改像素）。
    if (kind == ShaderMaskKind::LinearFade || kind == ShaderMaskKind::LinearRise) {
        const bool fade = kind == ShaderMaskKind::LinearFade;
        for (int y = y0; y < y1; ++y) {
            const float fy = static_cast<float>(y - y0);
            float base = fade ? 1.0F - (fy / rh) : fy / rh;
            base = aurora::saturate(base);
            const float row_factor = 1.0F - (strength * (1.0F - base));
            std::uint8_t *row =
                pixels_.data() +
                (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) *
                 4U);
            for (int k = 0; k < rw; ++k) {
                float factor = row_factor;
                if (rounded_clip) {
                    float cov = 1.0F;
                    for (const ClipRegion &cr : clip_stack_) {
                        cov *= cr.coverage(static_cast<float>(x0 + k), static_cast<float>(y));
                    }
                    if (cov <= 0.0F) {
                        continue;
                    }
                    factor = 1.0F - (strength * cov * (1.0F - base));
                }
                std::uint8_t *p = row + (static_cast<std::size_t>(k) * 4U);
                p[0] = aurora::saturate_u8(static_cast<int>(p[0] * factor));
                p[1] = aurora::saturate_u8(static_cast<int>(p[1] * factor));
                p[2] = aurora::saturate_u8(static_cast<int>(p[2] * factor));
            }
        }
        return;
    }
    if (kind != ShaderMaskKind::RadialFade) {
        return;
    }
    for (int y = y0; y < y1; ++y) {
        const float fy = static_cast<float>(y - y0);
        const float dy = fy - cy;
        const float dy2 = dy * dy;  // 行内不变量
        std::uint8_t *row =
            pixels_.data() +
            (((static_cast<std::size_t>(y) * static_cast<std::size_t>(width_)) + static_cast<std::size_t>(x0)) * 4U);
        for (int k = 0; k < rw; ++k) {
            const float dx = static_cast<float>(k) - cx;
            float base = 1.0F - (std::sqrt((dx * dx) + dy2) / max_r);
            base = aurora::saturate(base);
            float factor = 1.0F - (strength * (1.0F - base));
            if (rounded_clip) {
                float cov = 1.0F;
                for (const ClipRegion &cr : clip_stack_) {
                    cov *= cr.coverage(static_cast<float>(x0 + k), static_cast<float>(y));
                }
                if (cov <= 0.0F) {
                    continue;
                }
                factor = 1.0F - (strength * cov * (1.0F - base));
            }
            std::uint8_t *p = row + (static_cast<std::size_t>(k) * 4U);
            p[0] = aurora::saturate_u8(static_cast<int>(p[0] * factor));
            p[1] = aurora::saturate_u8(static_cast<int>(p[1] * factor));
            p[2] = aurora::saturate_u8(static_cast<int>(p[2] * factor));
        }
    }
}

}  // namespace aurora
// NOLINTEND(*-pro-bounds-*, *-narrowing-*, *-use-auto)
