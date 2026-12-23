#include "aurora/render/font_engine.h"

#include <ft2build.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include FT_FREETYPE_H
#include FT_OUTLINE_H  // FT_Outline_Embolden（合成粗体）
#include <hb-ft.h>
#include <hb.h>

#include "aurora/core/log.h"
#include "aurora/core/utf8.h"
#include "aurora/perf/counters.h"
#include "aurora/render/bidi.h"
#include "aurora/render/bitmap_font.h"
#include "aurora/render/detail/glyph_blit.h"
#include "aurora/render/font_discovery.h"
#include "aurora/render/glyph_atlas.h"
#include "aurora/render/glyph_emit.h"

namespace aurora::render {

namespace {

// 字体引擎需要跨调用保持状态；收敛为函数局部静态变量，避免命名空间作用域全局可变对象告警。
[[nodiscard]] auto atlas() -> GlyphAtlas & {
    static GlyphAtlas a;
    return a;
}
[[nodiscard]] auto aa_mode() -> TextAAMode & {
    static auto m = TextAAMode::Supersample;
    return m;
}
// 光栅状态世代（见 FontEngine::raster_generation）：任何全局影响字形光栅结果的设置变更
// 都在此自增，控件缓存以它判定「录制时的光栅状态是否仍然成立」。
[[nodiscard]] auto raster_gen_counter() -> std::uint64_t & {
    static std::uint64_t g = 0;
    return g;
}
auto bump_raster_generation() -> void { ++raster_gen_counter(); }

// ---------- 字形命中直通缓存 ----------
// 逐字形发射时，同一段文本里的重复字符（空格、常见字母）会反复对同一个键查图集；图集
// `find` 命中仍要付一次哈希查找。这里用固定容量数组记住最近查过的键与图集内部记录句柄，
// 键比较命中即直接取条目——不复查哈希表，也不在每次调用时分配内存。
//
// 失效：图集每次 `insert` / `clear` 都自增世代号，插入可能淘汰既有记录让句柄悬垂；世代号
// 不一致时把缓存整体作废。判定成本只是一次整数比较，且不需要知道图集当前条目数。
// 像素边界向下取整：与 std::floor 对 float 逐位等价（|x| < 2^23 内精确）。基线构建（SSE2）下
// std::floor 不内联、落到 libm，而字形落点每字形要两次，故在此用整数换算。
[[nodiscard]] auto floor_px(float x) -> int {
    const int t = static_cast<int>(x);
    return (static_cast<float>(t) > x) ? t - 1 : t;
}

struct GlyphProbe {
    std::uint64_t key = 0;  ///< 字形缓存键（`make_key` 复合键，已含 face / px / glyph / AA 模式等）
    void *record = nullptr;  ///< 图集内部记录句柄（不透明，只经 `detail::GlyphAtlasAccess` 使用）
};

constexpr std::size_t AURORA_GLYPH_PROBE_CAPACITY = 12;

struct GlyphProbeCache {
    std::uint64_t generation = 0;  ///< 当前内容对应的图集世代
    std::size_t count = 0;  ///< 有效项数；[0, count) 按最近使用从新到旧排列
    std::array<GlyphProbe, AURORA_GLYPH_PROBE_CAPACITY> items{};
};

[[nodiscard]] auto glyph_probe_cache() -> GlyphProbeCache & {
    static GlyphProbeCache c;
    return c;
}

// 世代同步：图集插入/清空后旧句柄可能悬垂，整体作废（保守但正确）。
auto glyph_probe_sync() -> void {
    auto &cache = glyph_probe_cache();
    const std::uint64_t generation = detail::GlyphAtlasAccess::generation(atlas());
    if (generation != cache.generation) {
        cache.generation = generation;
        cache.count = 0;
    }
}

// 命中返回条目并复现 `find` 的 LRU 提升，未命中返回 nullptr。
[[nodiscard]] auto glyph_probe_lookup(std::uint64_t key) -> const GlyphAtlas::Entry * {
    glyph_probe_sync();
    auto &cache = glyph_probe_cache();
    // 迭代器在 MSVC STL 下不是裸指针，`auto *const` 形态不可移植（实测编译失败）⇒ 保持 `auto`。
    // NOLINTNEXTLINE(readability-qualified-auto)
    const auto end = std::next(cache.items.begin(), static_cast<std::ptrdiff_t>(cache.count));
    // NOLINTNEXTLINE(readability-qualified-auto)
    const auto it =
        std::find_if(cache.items.begin(), end, [key](const GlyphProbe &probe) -> bool { return probe.key == key; });
    if (it == end) {
        return nullptr;
    }
    // 最近优先：命中项移到队首，后续同键查找落在一次比较上。
    const GlyphProbe hit = *it;
    std::rotate(cache.items.begin(), it, std::next(it));
    // 必须复现 `find` 的使用序号更新，否则淘汰顺序偏离基线（像素不受影响，但缓存命中性会变）。
    return detail::GlyphAtlasAccess::touch(atlas(), hit.record);
}

// 记录一次成功的图集查找（未命中→插入→再查找的收尾同样适用）。
auto glyph_probe_store(std::uint64_t key, void *record) -> void {
    glyph_probe_sync();  // 刚发生的插入会推进世代，此处整体作废旧项
    auto &cache = glyph_probe_cache();
    // 满时丢弃最久未用的队尾，否则整体后移一格腾出队首。
    const std::size_t keep = cache.count == cache.items.size() ? cache.count - 1 : cache.count;
    std::move_backward(cache.items.begin(), std::next(cache.items.begin(), static_cast<std::ptrdiff_t>(keep)),
                       std::next(cache.items.begin(), static_cast<std::ptrdiff_t>(keep + 1)));
    cache.items.front() = GlyphProbe{.key = key, .record = record};
    cache.count = keep + 1;
}

class ShapeCache;  // 前向声明：定义在下方，函数体随后置。
[[nodiscard]] auto shape_cache() -> ShapeCache &;

constexpr float AURORA_LOGICAL_DPI = 96.0F;
constexpr float AURORA_POINTS_PER_INCH = 72.0F;

// ---------- UTF-8 工具（utf8_cp_len 已收口到 aurora::utf8_cp_len，见 core/utf8.h） ----------
auto utf8_decode(std::string_view s, std::size_t &i, unsigned &cp) -> int {
    const auto c0 = static_cast<unsigned char>(s.at(i));
    int len = utf8_cp_len(c0);
    // 序列长度只由首字节决定，故截断的多字节序列（"…\xF0" 之类）会让下方后续字节访问
    // 越过字符串末尾读堆内存。文本可来自 JSON / 剪贴板 / 按字节截断的字段，属不可信输入：
    // 长度不足时退化为单字节处理（等价 U+FFFD 替换，不改变合法文本的行为）。
    if (i + static_cast<std::size_t>(len) > s.size()) {
        len = 1;
    }
    const auto byte = [&](std::size_t k) -> unsigned char { return static_cast<unsigned char>(s.at(i + k)); };
    unsigned u = 0;
    switch (len) {
        case 1:
            u = c0;
            break;
        case 2:
            u = ((c0 & 0x1FU) << 6U) | (byte(1) & 0x3FU);
            break;
        case 3:
            u = ((c0 & 0x0FU) << 12U) | ((byte(1) & 0x3FU) << 6U) | (byte(2) & 0x3FU);
            break;
        default:
            u = ((c0 & 0x07U) << 18U) | ((byte(1) & 0x3FU) << 12U) | ((byte(2) & 0x3FU) << 6U) | (byte(3) & 0x3FU);
            break;
    }
    cp = u;
    i += static_cast<std::size_t>(len);
    return len;
}

[[nodiscard]] auto cp_count(std::string_view s) -> std::size_t {
    std::size_t c = 0;
    std::size_t i = 0;
    const std::size_t n = s.size();
    while (i < n) {
        unsigned cp = 0;
        utf8_decode(s, i, cp);
        ++c;
    }
    return c;
}

[[nodiscard]] auto cp_substr(const std::string &s, std::size_t count) -> std::string {
    std::string out;
    std::size_t i = 0;
    std::size_t got = 0;
    const std::string::size_type n = s.size();
    while (i < n && got < count) {
        const std::size_t start = i;
        unsigned cp = 0;
        utf8_decode(s, i, cp);
        out.append(s, start, i - start);
        ++got;
    }
    return out;
}

// ---------- FreeType 辅助 ----------
[[nodiscard]] auto px_measure(const Font &f) -> int {
    return std::max(1, static_cast<int>(std::lround(f.size_pt * AURORA_LOGICAL_DPI / AURORA_POINTS_PER_INCH)));
}

auto find_glyph(const std::vector<FontFace *> &faces, unsigned cp, FontFace *&ff, FT_UInt &gi) -> bool {
    for (auto *fc : faces) {
        const FT_UInt g = FT_Get_Char_Index(fc->face, cp);
        if (g != 0) {
            ff = fc;
            gi = g;
            return true;
        }
    }
    ff = faces.front();
    gi = FT_Get_Char_Index(ff->face, cp);
    return false;
}

[[nodiscard]] auto line_height_px(const std::vector<FontFace *> &faces, int px) -> float {
    const FT_Face face = faces.front()->face;  // NOLINT
    FT_Set_Pixel_Sizes(face, 0, px);
    return static_cast<float>(face->size->metrics.height) / 64.0F;
}

// 主 face 的基线上升（ascender，物理 px）：draw_text 的 r.origin.y 是行盒顶（GDI TA_TOP
// 历史语义，全库调用方均按此传值），首行基线 = 顶 + ascender；回退 face 的字形统一按
// 主 face 基线对齐，保证混排（拉丁+CJK）同行基线一致。
[[nodiscard]] auto ascender_px(const std::vector<FontFace *> &faces, int px) -> float {
    const FT_Face face = faces.front()->face;  // NOLINT
    FT_Set_Pixel_Sizes(face, 0, px);
    return static_cast<float>(face->size->metrics.ascender) / 64.0F;
}

// key 布局（43 bit 有效）：
// [0:15]  glyph_index  (16 bit, max 65535)
// [16:31] px           (16 bit, max 65535)
// [32:39] face_id      (8 bit, max 255)
// [40]    mode         (1 bit, 0=normal/Gray, 1=Lcd)
// [41]    italic       (1 bit)
// [42]    embolden     (1 bit，合成粗体：常规与加粗字形位图不同，必须分键避免图集碰撞)
[[nodiscard]] constexpr auto make_key(std::uint32_t face_id, std::uint32_t glyph_index, std::uint32_t px,
                                      std::uint8_t mode, bool italic, bool embolden) -> std::uint64_t {
    // mode 占 2 位（0=Gray / 1=Lcd / 2=Color）：彩色字形与同字号的覆盖度条目必须分开缓存，
    // 否则同一 (face, glyph, px) 会在两种排布之间互相命中。italic/embolden 顺延到 42/43 位。
    return static_cast<std::uint64_t>(face_id) << 32U | static_cast<std::uint64_t>(glyph_index) |
           static_cast<std::uint64_t>(px) << 16U | static_cast<std::uint64_t>(mode) << 40U |
           static_cast<std::uint64_t>(italic ? 1 : 0) << 42U | static_cast<std::uint64_t>(embolden ? 1 : 0) << 43U;
}

// ---- CBDT 彩色位图字形的字号适配 ----
//
// FreeType 对 CBDT/CBLC 位图只做精确 strike 匹配（FT_Match_Size 要求请求 ppem 与
// strike ppem 逐字相等），无匹配即回落兼容外轮廓——彩色 emoji 渲染成单色文字色。
// 彩色位图字号的适配由引擎承担：向最近的 strike 请求位图，再由 resample_bgra()
// 重采样到目标字号。

// 返回应向 FreeType 请求的位图分辨率：请求字号在彩色 face 的固定 strike 里精确
// 命中（或 face 无彩色/无固定 strike）时返回 0（走 FreeType 既有路径）；否则返回
// 最接近请求字号的 strike ppem。仅彩色 face 偏离既有行为，传统灰度 EBDT 字体
// （精确匹配语义）不变。
[[nodiscard]] auto match_color_strike_px(FT_Face face, int px) -> int {
    if (px <= 0 || !FT_HAS_COLOR(face) || !FT_HAS_FIXED_SIZES(face)) {
        return 0;
    }
    // FreeType 把 available_sizes 的 ppem 存成 26.6 定点数（sfobjs.c 里 `<< 6`），
    // 此处换算回像素数；实测 Noto Color Emoji 2.051 的 strike 即以 ppem=109 登记
    // （位图 136×128），按裸值请求必然 Invalid_Pixel_Size。
    const std::span<const FT_Bitmap_Size> sizes(face->available_sizes, static_cast<std::size_t>(face->num_fixed_sizes));
    int best = 0;
    int best_diff = 0;
    for (FT_Int i = 0; i < face->num_fixed_sizes; ++i) {
        const int ppem = static_cast<int>(sizes[static_cast<std::size_t>(i)].y_ppem) >> 6;
        if (ppem <= 0) {
            continue;
        }
        if (ppem == px) {
            return 0;  // 精确命中
        }
        const int diff = ppem > px ? ppem - px : px - ppem;
        if (best == 0 || diff < best_diff) {
            best = ppem;
            best_diff = diff;
        }
    }
    return best;
}

// BGRA 直通 alpha 位图的盒式重采样（CBDT strike 分辨率 → 目标字号）。
// 先按 alpha 预乘再做覆盖度加权的面积平均，最后还原直通 alpha——透明像素不把
// 颜色拉黑出暗边。输出为紧凑行距（4 字节/像素）的 BGRA 缓冲；算式确定性（纯
// 定点化前的浮点面积权重，无随机源），同输入逐位同输出。
[[nodiscard]] auto resample_bgra(std::span<const std::uint8_t> src, int src_w, int src_h, int src_pitch, int dst_w,
                                 int dst_h) -> std::vector<std::uint8_t> {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) * 4U);
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 || src.empty()) {
        return out;
    }
    if (src_w == dst_w && src_h == dst_h) {
        for (int y = 0; y < dst_h; ++y) {
            std::copy_n(src.begin() + static_cast<std::ptrdiff_t>(y) * src_pitch, static_cast<std::size_t>(dst_w) * 4U,
                        out.begin() + static_cast<std::ptrdiff_t>(y) * static_cast<std::ptrdiff_t>(dst_w) * 4);
        }
        return out;
    }
    const auto fx0 = static_cast<float>(src_w);
    const auto fy0 = static_cast<float>(src_h);
    for (int dy = 0; dy < dst_h; ++dy) {
        const float sy0 = static_cast<float>(dy) * fy0 / static_cast<float>(dst_h);
        const float sy1 = static_cast<float>(dy + 1) * fy0 / static_cast<float>(dst_h);
        for (int dx = 0; dx < dst_w; ++dx) {
            const float sx0 = static_cast<float>(dx) * fx0 / static_cast<float>(dst_w);
            const float sx1 = static_cast<float>(dx + 1) * fx0 / static_cast<float>(dst_w);
            float acc_b = 0.0F;
            float acc_g = 0.0F;
            float acc_r = 0.0F;
            float acc_a = 0.0F;
            float wsum = 0.0F;
            const int sy_end = std::min(src_h, static_cast<int>(std::ceil(sy1)));
            const int sx_end = std::min(src_w, static_cast<int>(std::ceil(sx1)));
            for (int sy = static_cast<int>(sy0); sy < sy_end; ++sy) {
                const float wy = std::min(sy1, static_cast<float>(sy + 1)) - std::max(sy0, static_cast<float>(sy));
                if (wy <= 0.0F) {
                    continue;
                }
                for (int sx = static_cast<int>(sx0); sx < sx_end; ++sx) {
                    const float wx = std::min(sx1, static_cast<float>(sx + 1)) - std::max(sx0, static_cast<float>(sx));
                    if (wx <= 0.0F) {
                        continue;
                    }
                    const float w = wy * wx;
                    const std::size_t base = (static_cast<std::size_t>(sy) * static_cast<std::size_t>(src_pitch)) +
                                             (static_cast<std::size_t>(sx) * 4U);
                    const float a = static_cast<float>(src[base + 3U]) / 255.0F;
                    acc_b += static_cast<float>(src[base + 0U]) * a * w;
                    acc_g += static_cast<float>(src[base + 1U]) * a * w;
                    acc_r += static_cast<float>(src[base + 2U]) * a * w;
                    acc_a += a * w;
                    wsum += w;
                }
            }
            const std::size_t oidx =
                ((static_cast<std::size_t>(dy) * static_cast<std::size_t>(dst_w)) + static_cast<std::size_t>(dx)) * 4U;
            const float out_a = wsum > 0.0F ? acc_a / wsum : 0.0F;
            out[oidx + 3U] = static_cast<std::uint8_t>(std::clamp(std::lround(out_a * 255.0F), 0L, 255L));
            if (acc_a > 0.0F) {
                // 预乘平均后按平均 alpha 还原直通色：sum(p·a·w) / sum(a·w)
                out[oidx + 0U] = static_cast<std::uint8_t>(std::clamp(std::lround(acc_b / acc_a), 0L, 255L));
                out[oidx + 1U] = static_cast<std::uint8_t>(std::clamp(std::lround(acc_g / acc_a), 0L, 255L));
                out[oidx + 2U] = static_cast<std::uint8_t>(std::clamp(std::lround(acc_r / acc_a), 0L, 255L));
            } else {
                out[oidx + 0U] = 0;
                out[oidx + 1U] = 0;
                out[oidx + 2U] = 0;
            }
        }
    }
    return out;
}

auto apply_italic(FT_Face face, bool italic) -> void {
    if (italic) {
        // 仿斜（oblique）：FT_Matrix 变换为 x' = xx·x + xy·y，y' = yx·x + yy·y（字形空间 y 向上）。
        // 正常斜体是「越高的点越向右」：x' = x + slant·y → 斜量设在 xy 分量；
        // 若误设在 yx（y' = y + slant·x）则变成竖向歪斜（字形逆时针翻转、基线在字内爬坡）。
        // xy 剪切不改变 advance.x（advance 向量 (adv,0) 的 x' = adv），度量/命中不受影响。
        FT_Matrix shear{};
        shear.xx = 0x10000;
        shear.xy = static_cast<FT_Fixed>(0.22 * 0x10000);
        shear.yx = 0;
        shear.yy = 0x10000;
        FT_Set_Transform(face, &shear, nullptr);
    } else {
        FT_Set_Transform(face, nullptr, nullptr);
    }
}

// ---------- HarfBuzz shaping ----------
// 单字形 shaping 结果（px 尺寸，已换算为 float）：hb_shape 输出字形序号、placement 偏移与推进。
struct ShapedGlyph {
    FontFace *face;  // 来源面（回退）
    FT_UInt gi;  // 字形序号（= hb codepoint）
    unsigned cp;  // 原始码点（用于空格字距判定）
    float x_off;  // 字形水平放置偏移（px）
    float y_off;  // 字形垂直放置偏移（px）
    float x_adv;  // 水平推进（px，hb 已含 kerning / OT 特性与 hinting 取整）
};

struct ShapedLine {
    std::vector<ShapedGlyph> glyphs;
};

// ---------- 文本 shaping 缓存 ----------
// `shape_line(line, faces, px, opts)` 是纯函数：输出只依赖这四个输入。缓存命中即跳过
// hb_shape（每帧纯 CPU 空烧约 10ms 的主因），返回与重算逐位一致的字形序列——不改变任何
// 输出像素（golden 零影响），故无条件开启（非 AURORA_ENABLE_PROFILING 门控）。
struct ShapeCacheKey {
    /// 键按值持有整行文本，而不是调用方保活的 `string_view`：`shape_line` 的入参既可能是控件
    /// 的临时字符串，也可能是每次重排都重建的缓冲，寿命远短于缓存条目（最多 4096 条、跨帧存活）。
    /// 持有视图会在调用方释放后留下悬垂键——查找、哈希与比较随即读已释放内存，且故障不可复现。
    std::string line;
    int px = 0;
    TextLayoutOpts opts;
    std::uint64_t faces_key = 0;
    /// @brief 回退链的内容摘要，由构造处（`shape_line`，非 noexcept）预计算。
    ///
    /// 为什么不直接在本键上哈希链内容：`ShapeCacheKeyHash::operator()` 标了 `noexcept`，
    /// 而 `std::hash<std::string>` 可能抛 `bad_alloc` —— 在 `noexcept` 函数里新增字符串哈希
    /// 调用点会被 `bugprone-exception-escape` 拦（2026-10-03 CI wasm lint 分片实测）。
    /// 摘要挪到构造处算一次、这里只混数值，语义不变（仍是「按链内容区分条目」）。
    std::uint64_t chain_key = 0;
    // 豁免理由（相邻行式）：`noexcept` 是刻意的 —— 本函数在 shaping 缓存的**查找路径**上被调用
    // （unordered_map 每次查找都比键），那条路径不允许异常逃逸，否则一次 bad_alloc 会把
    // 整个排版流程变成 terminate、连降级兜底都进不去。
    // 报警告的两处字符串比较（`line == o.line` 与经 `opts == o.opts` 传导的链比较）在理论
    // 上可能抛 bad_alloc，但那一刻进程本就已在 OOM 边缘，「让排版继续」并无意义；
    // 去掉 `noexcept` 反而会把异常带进 unordered_map 的查找而中断整条 shaping 路径。
    // 链内容已另由 chain_key 覆盖（其计算在非 noexcept 的构造处），故此处只做内容比对。
    // NOLINTNEXTLINE(bugprone-exception-escape)
    auto operator==(const ShapeCacheKey &o) const noexcept -> bool {
        return px == o.px && opts == o.opts && faces_key == o.faces_key && chain_key == o.chain_key && line == o.line;
    }
};

// 查找探针：只借用调用方的行视图与排版选项，供**透明查找**用——命中路径不再为构造键
// 拷贝整行文本与回退链（长行每帧每行一次的堆分配）。
//
// 只在 `shape_line` 的一次查找期间存活，不得存进任何容器（`line` 与 `opts` 均为借用）。
struct ShapeCacheProbe {
    std::string_view line;
    int px = 0;
    const TextLayoutOpts *opts = nullptr;
    std::uint64_t faces_key = 0;
    std::uint64_t chain_key = 0;
};

// 键与探针共用的混合式：两者相等时哈希必须逐位相同，故行文本一律按 `string_view` 求哈希
// （不与 `std::hash<std::string>` 混用：跨类型哈希一致不在标准保证内）。
[[nodiscard]] auto shape_hash_of(std::string_view line, int px, const TextLayoutOpts &opts, std::uint64_t faces_key,
                                 std::uint64_t chain_key) noexcept -> std::size_t {
    auto h = std::hash<std::string_view>{}(line);
    const auto mix = [&](std::uint64_t v) -> void {
        h ^= static_cast<std::size_t>(v) + 0x9e3779b97f4a7c15ULL + (h << 6U) + (h >> 2U);
    };
    mix(static_cast<std::uint64_t>(px));
    std::uint32_t u = 0;
    std::memcpy(&u, &opts.letter_spacing, 4);
    mix(u);
    std::memcpy(&u, &opts.word_spacing, 4);
    mix(u);
    mix(opts.italic ? 0x1001ULL : 0ULL);
    // direction 进缓存键：nullopt=guess（0），显式 LTR/RTL 各占一档。
    mix(opts.direction.has_value() ? (0x2000ULL + static_cast<std::uint64_t>(*opts.direction)) : 0ULL);
    // 回退链进缓存键：链决定选面。摘要由构造处预计算（见 chain_key 字段的注释：哈希函数
    // 是 noexcept，不能在里面哈希字符串）。faces_key 已覆盖解析出的面序列，链摘要只补
    // 「两条链解析出同一组面」时的那部分差异 —— 保守方向：宁可少命中，不可命中错的。
    mix(chain_key);
    // fixed_cell_advance_px 不影响 shaping 输出（只改 pen 推进），但推进相关的度量函数
    // 复用本缓存的 glyphs，故必须进键 —— 否则开了档与没档会互相命中，字距静默错位。
    mix(opts.fixed_cell_advance_px.has_value()
            ? (0x4000ULL +
               static_cast<std::uint64_t>(std::lround(static_cast<double>(*opts.fixed_cell_advance_px) * 64.0)))
            : 0ULL);
    mix(faces_key);
    return h;
}

// 透明哈希：键与探针各一条重载，保证同内容同哈希。
struct ShapeCacheKeyHash {
    // 标准以固定小写名 `is_transparent` 识别透明重载，与本仓类型别名命名规则冲突，就地豁免。
    // NOLINTNEXTLINE(readability-identifier-naming)
    using is_transparent = void;
    auto operator()(const ShapeCacheKey &k) const noexcept -> std::size_t {
        return shape_hash_of(k.line, k.px, k.opts, k.faces_key, k.chain_key);
    }
    auto operator()(const ShapeCacheProbe &p) const noexcept -> std::size_t {
        return shape_hash_of(p.line, p.px, *p.opts, p.faces_key, p.chain_key);
    }
};

struct ShapeCacheKeyEqual {
    // 同上：`is_transparent` 是标准约定的标记名。
    // NOLINTNEXTLINE(readability-identifier-naming)
    using is_transparent = void;
    auto operator()(const ShapeCacheKey &a, const ShapeCacheKey &b) const noexcept -> bool { return a == b; }
    // 探针比较沿用键自身的 noexcept 口径（理由见 `ShapeCacheKey::operator==` 上方注释）。
    // NOLINTNEXTLINE(bugprone-exception-escape)
    auto operator()(const ShapeCacheKey &a, const ShapeCacheProbe &b) const noexcept -> bool {
        return a.px == b.px && a.opts == *b.opts && a.faces_key == b.faces_key && a.chain_key == b.chain_key &&
               a.line == b.line;
    }
    // NOLINTNEXTLINE(bugprone-exception-escape)
    auto operator()(const ShapeCacheProbe &a, const ShapeCacheKey &b) const noexcept -> bool { return (*this)(b, a); }
};

// LRU + 双限（条目数 / 估算字节数）淘汰。单线程 UI 模型，无锁。
class ShapeCache {
  public:
    // 注意：不标 noexcept——成员 map/stats 构造理论上可抛 bad_alloc，让其正常传播而非 terminate。
    ShapeCache(std::size_t max_entries, std::size_t max_bytes) : max_entries_(max_entries), max_bytes_(max_bytes) {}

    // 透明查找：探针只借用行视图与 opts，命中路径零分配（旧式按值键会拷贝整行）。
    [[nodiscard]] auto find(const ShapeCacheProbe &p) -> const std::vector<ShapedGlyph> * {
        const auto it = map_.find(p);
        if (it == map_.end()) {
            ++stats_.misses;
            return nullptr;
        }
        lru_.splice(lru_.begin(), lru_, it->second.second);  // 提到 MRU
        ++stats_.hits;
        return &it->second.first;
    }

    // 返回入库条目内字形数组的地址：调用方直接引用，省掉命中/未命中各一次整份拷贝。
    // 指针有效期到该条目被淘汰（LRU）或 clear() 为止。
    auto insert(ShapeCacheKey k, std::vector<ShapedGlyph> glyphs) -> const std::vector<ShapedGlyph> * {
        const std::size_t bytes = glyph_bytes(glyphs);
        evict_to_fit(1, bytes);
        const auto node = lru_.insert(lru_.begin(), std::move(k));
        const auto res = map_.emplace(*node, std::make_pair(std::move(glyphs), node));
        sync_stats();
        return &res.first->second.first;
    }

    auto clear() -> void {
        map_.clear();
        lru_.clear();
        stats_ = ShapeCacheStats{};
    }

    [[nodiscard]] auto stats() const -> ShapeCacheStats { return stats_; }

  private:
    static auto glyph_bytes(const std::vector<ShapedGlyph> &g) -> std::size_t {
        return (g.size() * sizeof(ShapedGlyph)) + 32U;  // 估算（含对齐）
    }
    auto evict_to_fit(std::size_t extra, std::size_t extra_bytes) -> void {
        while ((map_.size() + extra > max_entries_ || stats_.bytes + extra_bytes > max_bytes_) && !lru_.empty()) {
            const auto &old = lru_.back();
            auto it = map_.find(old);
            if (it != map_.end()) {
                stats_.bytes -= glyph_bytes(it->second.first);
                map_.erase(it);
            }
            lru_.pop_back();
        }
        sync_stats();
    }
    auto sync_stats() -> void { stats_.entries = map_.size(); }
    std::list<ShapeCacheKey> lru_;  // MRU 在前
    std::unordered_map<ShapeCacheKey, std::pair<std::vector<ShapedGlyph>, std::list<ShapeCacheKey>::iterator>,
                       ShapeCacheKeyHash, ShapeCacheKeyEqual>
        map_;
    std::size_t max_entries_;
    std::size_t max_bytes_;
    ShapeCacheStats stats_;
};

// 全局实例。容量：4096 条目 / 8 MiB 估算字节，双限 LRU。
[[nodiscard]] auto shape_cache() -> ShapeCache & {
    static ShapeCache c(4096U, static_cast<std::size_t>(8U * 1024U * 1024U));
    return c;
}

[[nodiscard]] auto faces_key_of(const std::vector<FontFace *> &faces) -> std::uint64_t {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (const auto *fc : faces) {
        h ^= static_cast<std::uint64_t>(fc->id);
        h *= 0x100000001b3ULL;
    }
    return h;
}

/// @brief 按族回退链的内容摘要（FNV-1a，空链为固定基值）。
///
/// 供 `ShapeCacheKey::chain_key` 用，在**非 noexcept 的构造处**调用：`ShapeCacheKeyHash`
/// 与 `operator==` 都是 `noexcept`，在那里哈希 `std::string` 会被 `bugprone-exception-escape`
/// 拦（`std::hash<std::string>` 可能抛 `bad_alloc`）。空链也参与哈希（长度混入），
/// 使「空链」与「某个哈希恰好为基值的链」不撞。
[[nodiscard]] auto chain_key_of(const TextLayoutOpts &opts) -> std::uint64_t {
    std::uint64_t h = 0xcbf29ce484222325ULL ^ (static_cast<std::uint64_t>(opts.font_fallback_chain_size) * 0x9E37ULL);
    for (std::size_t i = 0; i < opts.font_fallback_chain_size; ++i) {
        for (const char ch : opts.font_fallback_chain.at(i)) {
            h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
            h *= 0x100000001b3ULL;
        }
        h ^= 0x1FULL;  // 族名分隔符，防 {"a","bc"} 与 {"ab","c"} 撞
        h *= 0x100000001b3ULL;
    }
    return h;
}

// 前向声明（定义见下方）：_uncached 是真正跑 hb_shape 的纯函数体。
[[nodiscard]] auto shape_line_uncached(std::string_view line, const std::vector<FontFace *> &faces, int px,
                                       const TextLayoutOpts &opts) -> ShapedLine;

// 带缓存的 shape_line：命中直接返回缓存条目视图（不拷贝字形），未命中走 _uncached、入库后返回同一条目。
//
// 返回值指向缓存内部（LRU 节点），有效期到**该行条目被淘汰**为止：刚返回的条目已是 MRU，
// 淘汰只从 LRU 尾部取，故「取出 → 立刻消费」的调用形态下不会失效；调用方不得跨多行/跨帧
// 长期持有（缓存上限 4096 条，长循环里早先取出的条目可能被后续插入挤掉）。
[[nodiscard]] auto shape_line(std::string_view line, const std::vector<FontFace *> &faces, int px,
                              const TextLayoutOpts &opts) -> std::span<const ShapedGlyph> {
    if (line.empty()) {
        return {};
    }
    const std::uint64_t faces_key = faces_key_of(faces);
    const std::uint64_t chain_key = chain_key_of(opts);
    const ShapeCacheProbe probe{.line = line, .px = px, .opts = &opts, .faces_key = faces_key, .chain_key = chain_key};
    if (const auto *cached = shape_cache().find(probe)) {
        AURORA_PROFILE_COUNT(shape_cache_hits, 1);  // 命中：跳过 hb_shape，与重算逐位一致（golden 零影响）。
        return *cached;
    }
    AURORA_PROFILE_COUNT(shape_cache_misses, 1);
    // 键按值持有整行文本与 opts（条目跨帧存活），故 miss 路径仍拷贝一次；命中路径零分配。
    ShapeCacheKey key{
        .line = std::string{line}, .px = px, .opts = opts, .faces_key = faces_key, .chain_key = chain_key};
    ShapedLine fresh = shape_line_uncached(line, faces, px, opts);
    return *shape_cache().insert(std::move(key), std::move(fresh.glyphs));
}

// 把一行文本按「面回退（find_glyph）」切成连续同面 run；每个 run 经 hb 做 OpenType shaping，
// 得到字形序号 / 偏移 / 推进，按绘制顺序合并为整行 ShapedGlyph 序列。
[[nodiscard]] auto shape_line_uncached(std::string_view line, const std::vector<FontFace *> &faces, int px,
                                       const TextLayoutOpts &opts) -> ShapedLine {
    ShapedLine out;
    if (line.empty()) {
        return out;
    }
    // 段落基准方向：显式 direction 优先，否则按首个强方向字符推断（UBA P2/P3）。
    // 该基准同时作为各 run 的 hb 基准方向（hb 在其下应用 UBA，嵌的异向子段仍保持可读），
    // 并驱动下方的跨 run 视觉重排。
    const TextDirection base = opts.direction.has_value() ? *opts.direction : detail::guess_paragraph_direction(line);
    // 1) 解码整行码点并标注每个码点所属面。
    struct CpInfo {
        unsigned cp;
        FontFace *face;
        std::size_t byte_start;
        std::size_t byte_end;
    };
    std::vector<CpInfo> cps;
    {
        std::size_t i = 0;
        const std::size_t n = line.size();
        while (i < n) {
            const std::size_t bs = i;
            unsigned cp = 0;
            utf8_decode(line, i, cp);
            FontFace *ff = nullptr;
            FT_UInt gi = 0;
            find_glyph(faces, cp, ff, gi);
            cps.push_back({.cp = cp, .face = ff, .byte_start = bs, .byte_end = i});
        }
    }
    // 2) 完整 UBA（UAX #9）：逐码点嵌入层级（X/W/N/I 规则），供「面 + 层级」双键切 run
    //    与跨 run 的 L2 层叠反转重排。
    std::vector<char32_t> cps32;
    cps32.reserve(cps.size());
    for (const auto &c : cps) {
        cps32.push_back(static_cast<char32_t>(c.cp));
    }
    const std::uint8_t base_level = (base == TextDirection::RTL) ? 1U : 0U;
    const auto levels = detail::uba_levels(cps32, base_level);
    // 3) 把「同面且同层级」的连续码点切为 run；逐 run 调 hb_shape，每个 run 的字形序列先独立收集。
    //    run 层级单一，hb 基准方向取该 run 层级奇偶（显式 direction 时；否则交给 hb guess）。
    std::vector<std::vector<ShapedGlyph>> segs;
    std::vector<std::uint8_t> seg_levels;
    for (std::size_t k = 0; k < cps.size();) {
        const auto &cp = cps.at(k);
        FontFace *rf = cp.face;
        const std::uint8_t run_level = levels.at(k);
        const std::size_t run_byte_start = cp.byte_start;
        std::size_t run_byte_end = cp.byte_end;
        std::size_t kk = k + 1;
        while (kk < cps.size() && cps.at(kk).face == rf && levels.at(kk) == run_level) {
            run_byte_end = cps.at(kk).byte_end;
            ++kk;
        }
        k = kk;
        // 视图切片：run 文本不再逐段建串（原实现每 run 一次堆分配，长行多面回退时按 run 数放大）。
        const std::string_view run_str = line.substr(run_byte_start, run_byte_end - run_byte_start);
        if (run_str.empty()) {
            continue;
        }
        std::vector<ShapedGlyph> seg;
        const FT_Face face = rf->face;  // NOLINT
        FT_Set_Pixel_Sizes(face, 0, px);
        apply_italic(face, opts.italic);  // 决定字形变换，使 shaping 与绘制变换一致（斜体剪切不改变 x 推进）
        hb_font_t *hb_font = hb_ft_font_create(face, nullptr);
        // hb-ft 默认 FT_LOAD_NO_HINTING（advance 为设计空间线性值），而绘制侧 FT_Load_Glyph
        // 用 FT_LOAD_DEFAULT（hinted）。二者不一致会让度量与实绘像素错位（缩放屏下行尾差数 px）。
        // 切到 FT_LOAD_DEFAULT，使 hb 的 x_advance 与绘制侧 slot->advance 逐位一致。
        hb_ft_font_set_load_flags(hb_font, FT_LOAD_DEFAULT);
        hb_buffer_t *buf = hb_buffer_create();
        hb_buffer_add_utf8(buf, run_str.data(), static_cast<int>(run_str.size()), 0, static_cast<int>(run_str.size()));
        hb_buffer_guess_segment_properties(buf);
        // 显式 direction 时按该 run 的 UBA 层级奇偶设定基准方向（run 层级单一，内序
        // 由 hb 反转为视觉序）；无显式 direction 时保持 hb guess（与接入前行为逐位一致）。
        if (opts.direction.has_value()) {
            hb_buffer_set_direction(buf, (run_level % 2U) != 0U ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
        }
        hb_shape(hb_font, buf, nullptr, 0);
        unsigned int ng = 0;
        const hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buf, &ng);
        const hb_glyph_position_t *poss = hb_buffer_get_glyph_positions(buf, &ng);
        // HarfBuzz 返回 C 风格数组，此处是三方 C API 的必经指针遍历；用区间式豁免收口。
        // NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        seg.reserve(ng);
        for (unsigned int j = 0; j < ng; ++j) {
            ShapedGlyph sg{};
            sg.face = rf;
            sg.gi = infos[j].codepoint;
            // cluster 为 run_str 中的字节偏移，解码出该字形起始码点（用于空格判定）。
            std::size_t off = infos[j].cluster;
            if (off >= run_str.size()) {
                off = run_str.empty() ? 0 : run_str.size() - 1;
            }
            unsigned tmp = 0;
            utf8_decode(run_str, off, tmp);
            sg.cp = tmp;
            sg.x_off = static_cast<float>(poss[j].x_offset) / 64.0F;
            sg.y_off = static_cast<float>(poss[j].y_offset) / 64.0F;
            sg.x_adv = static_cast<float>(poss[j].x_advance) / 64.0F;
            // 双向格式控制符（LRE/RLE/PDF/LRO/RLO/LRI/RLI/FSI/PDI 与 LRM/RLM）视觉上为零宽
            // 不可见标记；即便字体为其提供非零 advance（如缺字形回退 .notdef），也强制零推进，
            // 使 measure_width / caret_x / hit_test_char 的度量与字体无关、确定为零宽。
            if (detail::is_bidi_format_control(static_cast<char32_t>(sg.cp))) {
                sg.x_adv = 0.0F;
            }
            seg.push_back(sg);
        }
        // NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        hb_buffer_destroy(buf);
        hb_font_destroy(hb_font);
        seg_levels.push_back(run_level);
        segs.push_back(std::move(seg));
    }
    // 4) 跨 run 视觉重排（完整 UBA L2）：按 run 层级序列层叠反转——RTL 段整体翻转、段内
    //    数字内序保持、LTR 段内 RTL 子段原位等均由此统一推出；全零层级为恒等变换（与
    //    接入前逐位一致，golden 零影响）。run 内字形已为该 run 视觉序，此处只重排 run 间序。
    const auto order = detail::uba_visual_order(seg_levels);
    for (const std::size_t idx : order) {
        if (idx < segs.size()) {
            out.glyphs.insert(out.glyphs.end(), segs[idx].begin(), segs[idx].end());
        }
    }
    return out;
}

// 逐行回调：按 '\n' 切分并把每行（视图）交给 fn；空文本回调一次空行（与旧返回值语义一致）。
// 旧实现每次调用都建一个 vector（单行文本也付一次堆分配），而单行是绘制/度量/光标/命中的常态。
// 按值收下回调：行回调会被调用多次，转发引用在这里只会误导（不转发、不移动）。
template <typename Fn>
auto for_each_line(std::string_view text, Fn fn) -> void {
    std::size_t start = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            fn(text.substr(start, i - start));
            start = i + 1;
        }
    }
    fn(text.substr(start));  // 与旧实现一致：空文本也给出一行空行
}

// 单个字形的水平推进量（px）：默认取 HarfBuzz 给出的该 face 自身 advance；
// 开启 `fixed_cell_advance_px` 档位时一律取该固定值。
//
// 提取成函数而非在三处各写 if：绘制侧（emit_glyphs_with_context）与度量侧
// （line_prefix / hit_test_single_pass）必须**逐位同源** —— 档位一旦在绘制侧生效而度量侧
// 仍按各自 advance 累加，选区高亮 / caret / 命中就会与实绘像素错位（差值逐字累积）。
[[nodiscard]] inline auto glyph_advance_px(const ShapedGlyph &g, const TextLayoutOpts &opts) -> float {
    return opts.fixed_cell_advance_px.has_value() ? *opts.fixed_cell_advance_px : g.x_adv;
}

// 整行前缀推进：前 count 个字形（绘制顺序）的 pen 推进，与 draw_text_impl 逐位同源
// （同 px、同 hb 推进、同 letter/word_spacing 语义）。spacing_scale 把 dp 间距换算到 px 空间。
[[nodiscard]] auto line_prefix(std::span<const ShapedGlyph> glyphs, const TextLayoutOpts &opts, float spacing_scale,
                               std::size_t count) -> float {
    float w = 0.0F;
    const std::size_t m = std::min(count, glyphs.size());
    for (std::size_t j = 0; j < m; ++j) {
        if (j > 0) {
            w += opts.letter_spacing * spacing_scale;  // 相邻字形间加字距，整串共 (n-1) 次
        }
        const auto &g = glyphs[j];
        w += glyph_advance_px(g, opts);
        if (g.cp == ' ' && opts.word_spacing != 0.0F) {
            w += opts.word_spacing * spacing_scale;
        }
    }
    return w;
}

// 前缀推进量（px 像素）：前 char_index 个码点所在行的 pen 推进，与 draw_text_impl 逐位同源
// （同 px、同 hb 推进、同 letter/word_spacing 语义）。spacing_scale 把逻辑 dp 间距换算到 px 空间。
// 实显度量必须按物理尺寸真算（lround(px*scale)），不得用自然度量线性近似，避免跨字符累计误差
// 造成命中 off-by-one。
[[nodiscard]] auto prefix_advance_px(const std::string &text, std::size_t char_index,
                                     const std::vector<FontFace *> &faces, int px, const TextLayoutOpts &opts,
                                     float spacing_scale) -> float {
    std::size_t acc = 0;
    bool found = false;
    float result = 0.0F;
    std::string_view last_line;
    for_each_line(text, [&](std::string_view line) {
        if (found) {
            return;
        }
        last_line = line;
        const std::size_t lcount = cp_count(line);
        if (char_index <= acc + lcount) {
            const std::size_t local = char_index - acc;
            const auto sl = shape_line(line, faces, px, opts);
            // RTL：逻辑下标 ↔ 视觉位置镜像。逻辑首字符在右缘：逻辑 caret i（前 i 个
            // 字符的左边界）= 右起第 i 个视觉字形处 = 视觉前缀 (n - i) 的推进。
            result = opts.direction == TextDirection::RTL
                         ? line_prefix(sl, opts, spacing_scale, sl.size() - std::min(local, sl.size()))
                         : line_prefix(sl, opts, spacing_scale, local);
            found = true;
            return;
        }
        acc += lcount + 1;  // +1 计 '\n'
    });
    if (found) {
        return result;
    }
    const auto sl = shape_line(last_line, faces, px, opts);
    return line_prefix(sl, opts, spacing_scale, sl.size());
}

// 整串宽度（px 像素，多行取最宽行）：与 prefix_advance_px 同源的整串版。
[[nodiscard]] auto max_line_width_px(const std::string &text, const std::vector<FontFace *> &faces, int px,
                                     const TextLayoutOpts &opts, float spacing_scale) -> float {
    float max_w = 0.0F;
    for_each_line(text, [&](std::string_view line) {
        const auto sl = shape_line(line, faces, px, opts);
        max_w = std::max(max_w, line_prefix(sl, opts, spacing_scale, sl.size()));
    });
    return max_w;
}

// 实显像素尺寸：与 draw_text_impl 的 px 计算完全一致（lround(px_measure * scale)）。
[[nodiscard]] auto px_display(const Font &f, float scale) -> int {
    return std::max(1, static_cast<int>(std::lround(static_cast<float>(px_measure(f)) * scale)));
}

// 单趟字符命中：在一次前缀推进扫描内完成命中，避免「逐边界重算前缀」的 O(n²)
// （63 码点单次命中 ≈1ms，252 码点 ≈15ms，全屏不折行长行拖选卡顿的主因）。
// 累加顺序与 line_prefix 逐位相同，每个边界除以 divisor 后与 x 比较（自然版
// divisor=1，实显版 divisor=scale，与逐次调用 caret_x / display_caret_x 的边界值逐位一致）。
// inclusive=false：caret 语义（相邻边界中点取舍，返回 0..total）；
// inclusive=true：含头含尾（x ≤ 右边界即命中该字符，行尾右侧命中末字符，返回 0..total-1）。
// RTL：视觉序字形数组按下标镜像回逻辑下标（视觉字形 j = 逻辑 m-1-j，m 为该行字形数）；
// x 左右两端语义对调（x≤0 为逻辑末尾、x 超右缘为逻辑开头）。BitmapFont 兜底路径不支持 RTL。
[[nodiscard]] auto hit_test_single_pass(const std::string &text, float x, const std::vector<FontFace *> &faces, int px,
                                        const TextLayoutOpts &opts, float spacing_scale, float divisor, bool inclusive)
    -> std::size_t {
    const bool rtl = opts.direction == TextDirection::RTL;
    if (x <= 0.0F) {
        // 左缘之外：LTR=逻辑开头；RTL=逻辑末尾（视觉最左=逻辑最后）。
        if (!rtl) {
            return 0;  // 空串返回 0 亦为此值，故无需先数码点
        }
        const std::size_t total = cp_count(text);
        return total == 0 ? 0 : (inclusive ? total - 1U : total);
    }
    float w = 0.0F;
    float prev_boundary = 0.0F;
    std::size_t line_char_offset = 0;  // 当前行首在全局文本中的字符下标（含前导 '\n'）
    std::size_t hit = 0;
    bool found = false;
    // 循环不变量：间距代入与除数分支只算一次。`divisor == 1` 时 `w / 1.0F` 与 `w` 逐位相同，
    // 故自然版（多数命中路径）可整条省掉逐字符一次浮点除法，实显版仍走原除法、口径不变。
    const float ls = opts.letter_spacing * spacing_scale;
    const float ws = opts.word_spacing * spacing_scale;
    const bool one_divisor = divisor == 1.0F;
    for_each_line(text, [&](std::string_view line_str) {
        if (found) {
            return;
        }
        const auto sl = shape_line(line_str, faces, px, opts);
        const std::size_t m = sl.size();
        w = 0.0F;  // 每行 pen 推进归零（与 draw_text_impl 每行重置 pen_x 一致）
        for (std::size_t j = 0; j < m; ++j) {
            if (j > 0) {
                w += ls;
            }
            const auto &g = sl[j];
            w += glyph_advance_px(g, opts);
            if (g.cp == ' ' && opts.word_spacing != 0.0F) {
                w += ws;
            }
            const float boundary = one_divisor ? w : (w / divisor);  // 与 caret_x/display_caret_x 返回值逐位一致
            if (inclusive) {
                if (x <= boundary) {
                    // 视觉字形 j = 逻辑 m-1-j（RTL）；LTR 直接 j。
                    hit = line_char_offset + (rtl ? (m - 1U - j) : j);
                    found = true;
                    return;
                }
            } else {
                const float mid = (prev_boundary + boundary) * 0.5F;
                if (x < mid) {
                    // 视觉前缀 j 的 caret 位置 = 逻辑 caret (m - j)（RTL）；LTR 直接 j。
                    hit = line_char_offset + (rtl ? (m - j) : j);
                    found = true;
                    return;
                }
                prev_boundary = boundary;
            }
        }
        line_char_offset += cp_count(line_str) + 1;  // +1 计 '\n'
    });
    if (found) {
        return hit;
    }
    // 行尾右侧：LTR=逻辑末尾（caret total / 含入末字符）；RTL=逻辑开头（caret 0 / 含入首字符）。
    if (rtl) {
        return 0;
    }
    // 只有落到「行尾右侧」这一支才需要全串码点数：行内命中已在上面提前返回，省掉一次整串扫描。
    const std::size_t total = cp_count(text);
    if (total == 0) {
        return 0;
    }
    return inclusive ? total - 1U : total;
}

// ---------- 位图字体兜底（FT 不可用时） ----------
[[nodiscard]] auto bitmap_pixel(const Glyph &g, int x, int y) -> bool {
    return std::string_view(g.rows.at(static_cast<std::size_t>(y)), 8).at(static_cast<std::size_t>(x)) == '#';
}

auto draw_text_bitmap_fallback(Painter &p, const Rect &r, const std::string &text, const Font &f, Color c,
                               const TextLayoutOpts &opts) -> void {
    const int ps = BitmapFont::pixel_size(f.size_pt);
    float pen_x = r.origin.x;
    float pen_y = r.origin.y;
    std::size_t i = 0;
    const std::string::size_type n = text.size();
    while (i < n) {
        unsigned cp = 0;
        const int len = utf8_decode(text, i, cp);
        (void)len;
        if (cp == '\n') {
            pen_x = r.origin.x;
            pen_y += static_cast<float>(BitmapFont::AURORA_CELL) * static_cast<float>(ps);
            continue;
        }
        if (cp < 128) {
            AURORA_PROFILE_COUNT(glyphs_rendered, 1);
            const Glyph &g = BitmapFont::glyph(static_cast<char>(cp));
            for (int y = 0; y < BitmapFont::AURORA_CELL; ++y) {
                for (int x = 0; x < BitmapFont::AURORA_CELL; ++x) {
                    if (bitmap_pixel(g, x, y)) {
                        p.blend_pixel(static_cast<int>(std::floor(pen_x)) + (x * ps),
                                      static_cast<int>(std::floor(pen_y)) + (y * ps), c);
                    }
                }
            }
        }
        pen_x += static_cast<float>(BitmapFont::AURORA_CELL) * static_cast<float>(ps);
        if (cp == ' ' && opts.word_spacing != 0.0F) {
            pen_x += opts.word_spacing;
        }
        pen_x += opts.letter_spacing;
    }
}

// ---------- 字形发射核心（软件 blit 与 GPU 图集上传共用） ----------
// 与 draw_text 历史语义逐位一致：faces 解析 → px（lround(px_measure·scale)）→ 行切分 →
// 逐行 shape_line → 逐字形确保软件图集条目（未命中即 FT 光栅化插入）→ 回调 sink。
// 返回 false 表示无可用字体面（调用方自行兜底，如软件路径回退 BitmapFont）。
// sink 以 `const&` 接收：它在字形循环内被逐字形多次调用（转发/move 语义不适用），
// 而各调用点传入的都是临时 lambda，`const&` 可同时绑定左值与右值。

// 发射所需的派生量只依赖 (Font, scale)：字体面解析要构造 "family#weight" 键再查缓存，像素尺寸、
// 行高与 ascender 各含一次 FT_Set_Pixel_Sizes 状态变更。逐段 draw_text 时每段都得重做，而网格类
// 调用是整屏同一个 Font，故批量入口把派生量单独提出、只在 Font 变化时重建。
// faces 指向 resolve_faces 的结果缓存（unordered_map 的值，仅字体注册时整体清空），单次批量循环
// 内持有其指针安全——批量绘制不可能是重入点，UI 线程在循环内不会注册字体。
struct EmitContext {
    const std::vector<FontFace *> *faces = nullptr;
    int px = 0;
    float scale = 1.0F;  ///< dp→物理像素倍率：排版里的 letter/word spacing 须在物理像素空间叠加
    float line_h = 0.0F;
    float ascent = 0.0F;
    FT_Pos embolden_strength = 0;
    float embolden_px = 0.0F;
};

// 按 (Font, 回退链) 解析候选面：度量、命中、绘制三条路径共用的唯一入口。
//
// 提取成函数是为了让「哪些度量接口受回退链影响」一眼可数：凡经此函数取 faces 的接口，
// 都与绘制侧选出**同一组面**，故 measure / caret / hit_test / 像素四者自动同源。漏掉任何一处
// （例如只改绘制不改度量）都会让选区与实绘错位，且不会触发任何编译或运行错误。
[[nodiscard]] auto resolve_faces_for(const Font &f, const TextLayoutOpts &opts) -> const std::vector<FontFace *> & {
    const auto &base = resolve_faces(f.family, f.weight, opts.fallback_chain_view());
    // 变轴在「选面」之后施加：先按族 / 字重 / 回退链定出候选面，再为每组轴取值派生独立的
    // 字面实例。派生面各有新 id，故图集与 shaping 缓存自动分键——同一段文字用两种轴取值
    // 渲染时不会互相串成同一份字形。`variations` 为空时这里直接返回上游列表（一次比较的代价）。
    return resolve_variable_faces(base, f.variations);
}

[[nodiscard]] auto make_emit_context(const Font &f, const TextLayoutOpts &opts, float scale)
    -> std::optional<EmitContext> {
    // 回退链为空时走无链重载：缓存键与加链前逐字节相同，既有消费者的缓存条目与选面结果不变。
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty()) {
        return std::nullopt;
    }
    // 与度量（px_measure）保持一致的逻辑像素尺寸，再按设备缩放；保证绘制字形尺寸 == 布局度量尺寸。
    const int px = std::max(1, static_cast<int>(std::lround(static_cast<float>(px_measure(f)) * scale)));
    // 合成粗体：请求 weight>=600 时经 FT_Outline_Embolden 加粗轮廓，**按实际选面字重逐字形
    // 裁决**（见 emit_glyphs_with_context 内 glyph_bold 的判定）。embolden_px 同时叠加到 pen
    // 推进与图集 advance，避免字形相互重叠（度量/命中走常规 advance，粗体文本选区宽度差约
    // 1px，可接受）。
    const bool want_bold = f.weight >= 600;
    const FT_Pos embolden_strength =
        want_bold ? static_cast<FT_Pos>(std::lround(static_cast<float>(px) * 0.045F * 64.0F)) : 0;
    EmitContext ctx;
    ctx.faces = &faces;
    ctx.px = px;
    ctx.scale = scale;
    ctx.line_h = line_height_px(faces, px);
    ctx.ascent = ascender_px(faces, px);
    ctx.embolden_strength = embolden_strength;
    ctx.embolden_px = static_cast<float>(embolden_strength) / 64.0F;
    return ctx;
}

template <typename Sink>
auto emit_glyphs_with_context(const EmitContext &ctx, const std::string &text, const TextLayoutOpts &opts,
                              TextAAMode aa, Color c, float origin_x, float origin_y, const Sink &sink) -> void {
    const GlyphAtlas::Mode mode =
        (aa == TextAAMode::ClearType && c.a == 255) ? GlyphAtlas::Mode::Lcd : GlyphAtlas::Mode::Gray;

    // 与度量/绘制逐位同源：整段按行切分，逐行调用 shape_line（hb_shape）得到字形序列，
    // 再按 shaped run 推进 pen 并合成为像素——度量（measure/caret）与命中测试复用同一逻辑。
    // origin_y 为行盒顶（历史 GDI TA_TOP 语义），FreeType 以基线定位字形：
    // 首行基线 = 顶 + ascender，否则整体上移一个 ascent（顶部控件文字被裁出窗外）。
    // 将行首 snap 到整数物理像素：hinted 字形 advance 为整像素，从整数坐标开始绘制
    // 可避免高 DPI/非整数列宽造成的半像素模糊（如 125% DPI 下 GridView 列宽为半整数
    // 时，1、3 列清晰而 2、4 列发虚）。
    float pen_y = std::floor(origin_y + ctx.ascent + 0.5F);
    for_each_line(text, [&](std::string_view line_str) {
        const auto sl = shape_line(line_str, *ctx.faces, ctx.px, opts);
        float pen_x = std::floor(origin_x + 0.5F);  // 每行 pen 推进归零并 snap 到整数像素
        for (std::size_t j = 0; j < sl.size(); ++j) {
            const auto &sg = sl[j];
            // 双向格式控制符（LRE/RLE/PDF/LRO/RLO/LRI/RLI/FSI/PDI 与 LRM/RLM）为零宽不可见
            // 标记：跳过字形加载、光栅化与绘制，连字形推进一并跳过（其 x_adv 已在 shape 阶段
            // 置零）。确保任何字体（含无对应字形→.notdef 豆腐盒）下都不出现可见墨迹或占位宽度。
            if (detail::is_bidi_format_control(static_cast<char32_t>(sg.cp))) {
                continue;
            }
            const FT_Face face = sg.face->face;  // NOLINT
            // 合成粗体逐字形裁决：链级 any_of 判定会误判——默认链尾段含平台真实粗体面
            // （如 Segoe UI Bold）时，私有静态族的 700 请求会被跳过合成，而字形其实从
            // 低字重主面取得。真粗体面（weight>=600）上的字形不再叠加轮廓加粗。
            const bool glyph_bold = (ctx.embolden_strength > 0) && (sg.face->weight < 600);
            std::uint64_t key = make_key(static_cast<std::uint32_t>(sg.face->id), static_cast<std::uint32_t>(sg.gi),
                                         static_cast<std::uint32_t>(ctx.px), static_cast<std::uint8_t>(mode),
                                         opts.italic, glyph_bold);
            // 直通缓存优先：键比较命中即跳过图集哈希查找（命中时仍按 `find` 语义提升 LRU）。
            void *record = nullptr;
            const GlyphAtlas::Entry *e = glyph_probe_lookup(key);
            if (e == nullptr) {
                e = detail::GlyphAtlasAccess::lookup(atlas(), key, record);
            }
            AURORA_PROFILE_COUNT(glyphs_rendered, 1);
            AURORA_PROFILE_COUNT(glyph_cache_hits, e != nullptr ? 1 : 0);
            AURORA_PROFILE_COUNT(glyph_cache_misses, e == nullptr ? 1 : 0);
            if (e == nullptr) {
                // atlas 未命中才加载/光栅化字形槽；命中时 left/top/advance 已在 atlas 中，
                // blit 只用 atlas 字段，跳过 FT_Load_Glyph 省下每字形 ~10µs（文本快路径关键）。
                // 彩色位图 face（CBDT/CBLC）在请求字号无精确 strike 时改向最近 strike 请求，
                // 位图由下方重采样到目标字号（FreeType 自身不做 CBDT 缩放，见 helper 注释）。
                const int bitmap_ppem = match_color_strike_px(face, ctx.px);
                FT_Set_Pixel_Sizes(face, 0, bitmap_ppem > 0 ? static_cast<FT_UInt>(bitmap_ppem) : ctx.px);
                apply_italic(face, opts.italic);  // 与首绘同字形变换，保证逐位一致
                // FT_LOAD_COLOR 让 FreeType 对 COLR / CBDT 等彩色字形产出 BGRA 位图；对普通
                // 字形是无副作用的标志位（不改变灰度/子像素渲染结果）。
                FT_Load_Glyph(face, sg.gi, FT_LOAD_DEFAULT | FT_LOAD_COLOR);
                const FT_GlyphSlot slot = face->glyph;  // NOLINT
                // 合成粗体：加载后、渲染前加粗轮廓（strength 为 F26.6 像素）。仅低字重面上的
                // 可缩放轮廓有效（glyph_bold 的判定见上）。
                if (glyph_bold && (slot->format == FT_GLYPH_FORMAT_OUTLINE)) {
                    FT_Outline_Embolden(&slot->outline, ctx.embolden_strength);
                }
                FT_Render_Glyph(slot, mode == GlyphAtlas::Mode::Lcd ? FT_RENDER_MODE_LCD : FT_RENDER_MODE_NORMAL);
                // 彩色字形：自带颜色，故 AA 模式（子像素）与合成粗体（对位图无效）都不适用。
                // 此时缓存键必须换成 Color 模式——否则会与同字号的灰度条目共用一条，
                // 两种排布互相命中。换键后要再查一次（别的字号/路径可能已插入过）。
                const bool colored = slot->bitmap.pixel_mode == FT_PIXEL_MODE_BGRA;
                // CBDT 位图重采样产物（非空 = 位图来自非请求字号的 strike，已缩放到 ctx.px）。
                // 缓存条目整体按重采样后的几何填写：left/top/advance 同步按比例缩放，
                // 布局推进（sg.x_adv，来自 hb 在目标字号的度量）与位图宽度因此一致。
                std::vector<std::uint8_t> resampled;
                int entry_left = slot->bitmap_left;
                int entry_top = slot->bitmap_top;
                int entry_advance = static_cast<int>(slot->advance.x);
                int entry_width = static_cast<int>(slot->bitmap.width);
                int entry_rows = static_cast<int>(slot->bitmap.rows);
                int entry_pitch = slot->bitmap.pitch;
                if (colored && bitmap_ppem > 0) {
                    const float k = static_cast<float>(ctx.px) / static_cast<float>(bitmap_ppem);
                    const int dst_w =
                        std::max(1, static_cast<int>(std::lround(static_cast<float>(slot->bitmap.width) * k)));
                    const int dst_h =
                        std::max(1, static_cast<int>(std::lround(static_cast<float>(slot->bitmap.rows) * k)));
                    resampled = resample_bgra(std::span<const std::uint8_t>(
                                                  slot->bitmap.buffer, static_cast<std::size_t>(slot->bitmap.pitch) *
                                                                           static_cast<std::size_t>(slot->bitmap.rows)),
                                              static_cast<int>(slot->bitmap.width), static_cast<int>(slot->bitmap.rows),
                                              slot->bitmap.pitch, dst_w, dst_h);
                    entry_left = static_cast<int>(std::lround(static_cast<float>(slot->bitmap_left) * k));
                    entry_top = static_cast<int>(std::lround(static_cast<float>(slot->bitmap_top) * k));
                    entry_advance = static_cast<int>(std::lround(static_cast<float>(slot->advance.x) * k));
                    entry_width = dst_w;
                    entry_rows = dst_h;
                    entry_pitch = dst_w * 4;
                }
                if (colored) {
                    key = make_key(static_cast<std::uint32_t>(sg.face->id), static_cast<std::uint32_t>(sg.gi),
                                   static_cast<std::uint32_t>(ctx.px),
                                   static_cast<std::uint8_t>(GlyphAtlas::Mode::Color), opts.italic, false);
                    record = nullptr;
                    e = detail::GlyphAtlasAccess::lookup(atlas(), key, record);
                }
                if (e == nullptr) {
                    GlyphAtlas::Entry ne;
                    ne.mode = colored ? GlyphAtlas::Mode::Color : mode;
                    ne.left = entry_left;
                    ne.top = entry_top;
                    // LCD 模式下 FT 位图宽度为逻辑宽 ×3（RGB 子像素），但绘制循环按逻辑列遍历，
                    // 故 ne.width 存逻辑宽（bitmap.width/3）。Gray / Color 下宽度即像素列数。
                    ne.width = mode == GlyphAtlas::Mode::Lcd && !colored ? static_cast<int>(slot->bitmap.width) / 3
                                                                         : entry_width;
                    ne.rows = entry_rows;
                    ne.pitch = entry_pitch;
                    ne.advance =
                        (static_cast<float>(entry_advance) / 64.0F) + (glyph_bold ? ctx.embolden_px : 0.0F);
                    if (!resampled.empty()) {
                        // CBDT 重采样：紧凑行距缓冲整体移交。
                        ne.buf = std::move(resampled);
                    } else {
                        // copy_w 为 FT 位图每行真实字节数（LCD 已含 3× 子像素宽度、Color 为
                        // 4 字节/像素，均与绘制循环的行步长一致）。
                        const int copy_w = static_cast<int>(slot->bitmap.width) * (colored ? 4 : 1);
                        ne.buf.resize(static_cast<std::size_t>(copy_w) * static_cast<std::size_t>(ne.rows));
                        const std::span<const std::uint8_t> src_span(
                            slot->bitmap.buffer,
                            static_cast<std::size_t>(slot->bitmap.pitch) * static_cast<std::size_t>(ne.rows));
                        for (int y = 0; y < ne.rows; ++y) {
                            const std::size_t src_off =
                                static_cast<std::size_t>(y) * static_cast<std::size_t>(slot->bitmap.pitch);
                            const std::size_t dst_off = static_cast<std::size_t>(y) * static_cast<std::size_t>(copy_w);
                            std::copy_n(src_span.subspan(src_off, static_cast<std::size_t>(copy_w)).begin(),
                                        static_cast<std::size_t>(copy_w),
                                        ne.buf.begin() + static_cast<std::ptrdiff_t>(dst_off));
                        }
                    }
                    atlas().insert(key, std::move(ne));
                    e = detail::GlyphAtlasAccess::lookup(atlas(), key, record);
                }
            }
            if (record != nullptr) {
                glyph_probe_store(key, record);
            }

            // hb placement 偏移（x_off/y_off）已实现连字/复杂脚本的字形微位移。
            const int dx0 = floor_px(pen_x + sg.x_off) + e->left;
            const int dy0 = floor_px(pen_y + sg.y_off) - e->top;
            sink(*e, e->mode, dx0, dy0, key);

            // 推进：hb 的 x_adv 已在物理 px 空间（已含 hinting/kerning/OT 特性），
            // 叠加 letter/word_spacing（dp 间距须乘 scale 换算到物理像素），与 metric 同源。
            // letter_spacing 仅加在相邻字形之间（整串共 (n-1) 次），末字形后不加，与 line_prefix 一致。
            // 合成粗体额外叠加 embolden_px：轮廓加粗向右扩展约 strength/64，若不扩推进，
            // 相邻字形会以 embolden_px 重叠（仅对合成粗体的字形叠加，真粗体面上的字形不加）。
            //
            // 固定格档位（fixed_cell_advance_px）：推进量由调用方给定，不再看各 face 自己的
            // advance —— 回退面的双宽字形因此不再把同 run 后续字形逐字推偏。此档下**不叠加**
            // embolden_px：格宽是约定值不是量出来的推进，加粗字形溢出半格也不该推挤邻格
            // （与 `monospace_cell` 「合成粗体不加进格宽」的既有口径一致）。
            const bool fixed_cell = opts.fixed_cell_advance_px.has_value();
            if (fixed_cell) {
                pen_x += *opts.fixed_cell_advance_px;
            } else {
                pen_x += sg.x_adv + (glyph_bold ? ctx.embolden_px : 0.0F);
            }
            if (sg.cp == ' ' && opts.word_spacing != 0.0F) {
                pen_x += opts.word_spacing * ctx.scale;
            }
            if (j + 1 < sl.size()) {
                pen_x += opts.letter_spacing * ctx.scale;
            }
        }
        pen_y += ctx.line_h;
        pen_y = std::floor(pen_y + 0.5F);  // 下一行同样 snap 到整数像素
    });
}

// 单次绘制的便捷封装：现派生上下文再发射。批量入口（draw_text_runs）走 make_emit_context +
// emit_glyphs_with_context，以便相邻同 Font 片段复用派生量。
template <typename Sink>
auto emit_text_glyphs_core(const std::string &text, const Font &f, const TextLayoutOpts &opts, float scale,
                           TextAAMode aa, Color c, float origin_x, float origin_y, const Sink &sink) -> bool {
    const auto ctx = make_emit_context(f, opts, scale);
    if (!ctx.has_value()) {
        return false;
    }
    emit_glyphs_with_context(*ctx, text, opts, aa, c, origin_x, origin_y, sink);
    return true;
}

// 软件 blit 的 sink：把图集条目的覆盖度按整块一次性合成（裁剪只判一次，内联 gamma 混合，
// 消除逐像素与逐行入口开销）。颜色持指针而非值：批量入口用同一个 sink 服务整批片段，逐片段只改写
// 指针所指的色，不必重建闭包。
struct SoftwareBlitSink {
    Painter *p = nullptr;
    const Color *c = nullptr;

    auto operator()(const GlyphAtlas::Entry &e, GlyphAtlas::Mode mode, int dx0, int dy0, std::uint64_t /*key*/) const
        -> void {
        // 字形位图通常只有十几行、每行不足十字：逐行调用时每行的入口检查、裁剪判定与源色
        // 查表会压过像素本身，故整块一次进内核；混合公式与写出口径逐字节不变。
        if (mode == GlyphAtlas::Mode::Color) {
            // 彩色字形自带颜色（预乘 BGRA），与文字色无关：整块按源自带色混合。
            aurora::detail::GlyphBlitAccess::blend_color_block(*p, dx0, dy0, e.buf.data(), e.width, e.rows,
                                                               e.width * 4);
        } else if (mode == GlyphAtlas::Mode::Gray) {
            aurora::detail::GlyphBlitAccess::blend_block(*p, dx0, dy0, *c, e.buf.data(), e.width, e.rows, e.width,
                                                         false, static_cast<float>(c->a) / 255.0F);
        } else {
            aurora::detail::GlyphBlitAccess::blend_block(*p, dx0, dy0, *c, e.buf.data(), e.width, e.rows, e.width * 3,
                                                         true, 1.0F);
        }
    }
};

// ---------- 真·FreeType 绘制 ----------
auto draw_text_impl(Painter &p, const Rect &r, const std::string &text, const Font &f, Color c, TextAAMode aa,
                    const TextLayoutOpts &opts) -> void {
    const bool emitted = emit_text_glyphs_core(text, f, opts, p.scale(), aa, c, r.origin.x, r.origin.y,
                                               SoftwareBlitSink{.p = &p, .c = &c});
    if (!emitted) {
        draw_text_bitmap_fallback(p, r, text, f, c, opts);
    }
}

}  // namespace

// ============================ 公共 API ============================

// ---- 字形发射桥（glyph_emit.h；软件 blit 与 GPU 图集上传共用的对外出口） ----
auto emit_text_glyphs(const std::string &text, const Font &f, const TextLayoutOpts &opts, float scale, TextAAMode aa,
                      Color c, float origin_x, float origin_y, const GlyphEmitSink &sink) -> bool {
    return emit_text_glyphs_core(text, f, opts, scale, aa, c, origin_x, origin_y,
                                 [&sink](const GlyphAtlas::Entry &e, GlyphAtlas::Mode mode, int dx0, int dy0,
                                         std::uint64_t key) { sink(e, mode, dx0, dy0, key); });
}

// ---- DrawText 录制/回放的排版选项编解码（glyph_emit.h 声明，三后端共用） ----
//
// 链的序列化格式：族名以 U+001F（UNIT SEPARATOR）连接，整体作为一条字符串进 `str_pool_`。
// 选分隔符而非逗号/竖线：族名理论上可含任意可打印字符，而 U+001F 是控制字符、不出现在真实
// 字体族名里，解析因此无歧义。空链不占池位（`text_chain_idx` 保持 -1）。
namespace {
constexpr char AURORA_CHAIN_SEP = '\x1F';
}  // namespace

void encode_text_layout(DrawCmd &cmd, const TextLayoutOpts &opts) {
    cmd.text_ls = opts.letter_spacing;
    cmd.text_ws = opts.word_spacing;
    cmd.text_italic = opts.italic;
    // direction：nullopt → -1（回放侧还原为 nullopt，即按内容 guess）。
    cmd.text_dir = opts.direction.has_value() ? static_cast<int>(*opts.direction) : -1;
    // 固定格档位：nullopt → 0（回放侧还原为 nullopt）。
    cmd.text_cell_px = opts.fixed_cell_advance_px.value_or(0.0F);
    // text_chain_idx 不在此设置：链的序列化与入池需要 DisplayList，本函数拿不到。
}

auto decode_text_layout(const DrawCmd &cmd, const std::string &chain_str) -> TextLayoutOpts {
    TextLayoutOpts opts;
    opts.letter_spacing = cmd.text_ls;
    opts.word_spacing = cmd.text_ws;
    opts.italic = cmd.text_italic;
    if (cmd.text_dir >= 0) {
        // 录制端只可能写入 LTR(0) / RTL(1) 两个字面量，故直接强转；越界值按 LTR 兜底
        // （损坏的命令不应让回放抛异常）。
        opts.direction =
            (cmd.text_dir == static_cast<int>(TextDirection::RTL)) ? TextDirection::RTL : TextDirection::LTR;
    }
    if (cmd.text_cell_px > 0.0F) {
        opts.fixed_cell_advance_px = cmd.text_cell_px;
    }
    if (!chain_str.empty()) {
        // 由序列化串重建定长链（回放侧每条命令一次；源串已被 str_pool_ 持有）。
        opts.font_fallback_chain_size = 0;
        std::size_t start = 0;
        while ((start <= chain_str.size()) && (opts.font_fallback_chain_size < AURORA_TEXT_FALLBACK_CHAIN_MAX)) {
            const std::size_t pos = chain_str.find(AURORA_CHAIN_SEP, start);
            const std::size_t end = (pos == std::string::npos) ? chain_str.size() : pos;
            opts.font_fallback_chain.at(opts.font_fallback_chain_size) = chain_str.substr(start, end - start);
            ++opts.font_fallback_chain_size;
            if (pos == std::string::npos) {
                break;
            }
            start = pos + 1;
        }
        // 超出容量的项被丢弃（与录制侧 with_fallback_chain 的截断口径一致：保留前 N 项）。
    }
    return opts;
}

auto FontEngine::instance() -> FontEngine & {
    static FontEngine s;
    return s;
}

auto FontEngine::shape_cache_stats() -> ShapeCacheStats { return shape_cache().stats(); }

auto FontEngine::shape_cache_clear() -> void { shape_cache().clear(); }

auto FontEngine::set_default_font(const std::string &ttf_path) -> void {
    shape_cache_clear();
    bump_raster_generation();
    set_default_font_file(ttf_path);
}

auto FontEngine::register_font(const std::string &family, const std::string &ttf_path) -> void {
    shape_cache_clear();
    bump_raster_generation();
    register_font_file(family, ttf_path);
}

auto FontEngine::register_font_from_memory(const std::string &family, const std::vector<std::uint8_t> &ttf_bytes)
    -> void {
    shape_cache_clear();
    bump_raster_generation();
    register_font_memory(family, std::vector<std::uint8_t>(ttf_bytes));
}

auto FontEngine::variation_axes(const std::string &family, int weight) -> std::vector<FontAxisInfo> {
    return font_variation_axes(family, weight);
}

auto FontEngine::set_text_aa_mode(TextAAMode mode) -> void {
    if (aa_mode() == mode) {
        return;  // 同值不自增世代：避免无谓击穿全树 DL / 离屏层缓存
    }
    aa_mode() = mode;
    bump_raster_generation();
}

auto FontEngine::text_aa_mode() -> TextAAMode { return aa_mode(); }

auto FontEngine::raster_generation() -> std::uint64_t { return raster_gen_counter(); }

auto FontEngine::measure_width(const std::string &text, const Font &f) -> float {
    return measure_width(text, f, TextLayoutOpts{});
}

auto FontEngine::measure_width(const std::string &text, const Font &f, const TextLayoutOpts &opts) -> float {
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty()) {
        return BitmapFont::measure_width(text, f.size_pt);
    }
    // 自然度量：96 DPI 逻辑像素尺寸，dp 间距不需换算（spacing_scale=1）。
    return max_line_width_px(text, faces, px_measure(f), opts, 1.0F);
}

auto FontEngine::display_width(const std::string &text, const Font &f, const TextLayoutOpts &opts, float scale)
    -> float {
    // 实显宽度：按绘制同源的物理像素尺寸真算后折回 dp。FT hinting 把 advance 取整到
    // 整像素，同一字形在两个像素尺寸下的 advance 不成 scale 比例，故不能用自然度量
    // 线性近似（行尾可差数 dp，行内累计误差造成选区/命中与实绘错位）。
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty() || scale == 1.0F) {
        return measure_width(text, f, opts);
    }
    return max_line_width_px(text, faces, px_display(f, scale), opts, scale) / scale;
}

auto FontEngine::display_caret_x(const std::string &text, std::size_t char_index, const Font &f,
                                 const TextLayoutOpts &opts, float scale) -> float {
    // 实显 caret：物理像素尺寸下的前缀推进折回 dp，与 draw_text_impl 的 pen_x 逐字符对齐；
    // scale=1 退化为 caret_x（两者同源，结果逐位相等）。
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty() || scale == 1.0F) {
        return caret_x(text, char_index, f, opts);
    }
    return prefix_advance_px(text, char_index, faces, px_display(f, scale), opts, scale) / scale;
}

auto FontEngine::measure_height(const Font &f) -> float {
    // 走与绘制同一条选面入口：变轴派生面与原面的度量可能不同（可变字体的字面框随轴变化），
    // 这里若只按族 / 字重取面，行盒会按「默认轴取值」算，与实绘的轴取值错开。
    // opts 用具名变量而非临时量：`resolve_faces_for` 返回的是缓存内引用，传临时量会让
    // GCC 的 -Wdangling-reference 误判（它无法知道返回引用不指向参数）。
    const TextLayoutOpts opts{};
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty()) {
        return BitmapFont::measure_height(f.size_pt);
    }
    return line_height_px(faces, px_measure(f));
}

auto FontEngine::measure_ascent(const Font &f) -> float {
    const TextLayoutOpts opts{};
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty()) {
        return BitmapFont::measure_ascent(f.size_pt);
    }
    // 与 draw_text 的首行基线同源：同一 px_measure 尺寸下的主 face ascender；绘制侧在此基础上
    // 额外做整像素 snap（emit_text_glyphs_core 的 pen_y），布局度量保持未 snap 值。
    return ascender_px(faces, px_measure(f));
}

auto FontEngine::monospace_cell(const Font &f, float scale) -> CellMetrics {
    const float sc = (scale > 0.0F) ? scale : 1.0F;
    // 刻意传空 opts（无回退链、无固定格档位）：格宽是**主族自身的**度量属性，链只影响缺字时
    // 回退到哪一族、不参与格宽决定；固定格档位更不能参与 —— 否则档位值依赖格宽、格宽又依赖
    // 档位，形成自我循环。故本函数与 `fixed_cell_advance_px` 的关系是「先由本函数量出格宽、
    // 再由调用方把该值填进档位」，而不是本函数读档位。
    const auto ctx = make_emit_context(f, TextLayoutOpts{}, sc);
    if (!ctx.has_value()) {
        // 无字体面时与绘制路径同兜底：内置位图字体本就是整格网格，三值直接取其格宽/行高/上沿。
        const int ps = BitmapFont::pixel_size(f.size_pt);
        return CellMetrics{.cell_width_px = BitmapFont::AURORA_CELL * ps,
                           .cell_height_px = BitmapFont::AURORA_CELL * ps,
                           .ascent_px = (BitmapFont::AURORA_CELL - 1) * ps};
    }
    // 参考字形集刻意含制表符 U+2500（其 UTF-8 字节序列）：它在部分字体里比 ASCII 数字宽，
    // 只按数字定格宽会让边框压进相邻格。hinted advance 本身已是整像素，lround 只做定型。
    // 合成粗体的 embolden 不加进格宽：按格排布的调用方切粗体时字形可溢出半格，但不推挤邻格。
    int cell_w = 0;
    for (const std::string &ref : {std::string{"0"}, std::string{"\xE2\x94\x80"}}) {
        const auto sl = shape_line(ref, *ctx->faces, ctx->px, TextLayoutOpts{});
        float acc = 0.0F;
        for (const auto &g : sl) {
            acc += g.x_adv;
        }
        cell_w = std::max(cell_w, static_cast<int>(std::lround(acc)));
    }
    return CellMetrics{.cell_width_px = std::max(1, cell_w),
                       .cell_height_px = std::max(1, static_cast<int>(std::floor(ctx->line_h + 0.5F))),
                       .ascent_px = static_cast<int>(std::floor(ctx->ascent + 0.5F))};
}

auto FontEngine::caret_x(const std::string &text, std::size_t char_index, const Font &f) -> float {
    return caret_x(text, char_index, f, TextLayoutOpts{});
}

auto FontEngine::caret_x(const std::string &text, std::size_t char_index, const Font &f, const TextLayoutOpts &opts)
    -> float {
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty()) {
        return BitmapFont::measure_width(cp_substr(text, char_index), f.size_pt);
    }
    // 自然 caret：96 DPI 逻辑像素尺寸下的前缀推进（spacing_scale=1）。
    return prefix_advance_px(text, char_index, faces, px_measure(f), opts, 1.0F);
}

auto FontEngine::hit_test_char(const std::string &text, float x, const Font &f) -> std::size_t {
    return hit_test_char(text, x, f, TextLayoutOpts{});
}

auto FontEngine::hit_test_char(const std::string &text, float x, const Font &f, const TextLayoutOpts &opts)
    -> std::size_t {
    // RTL：x≤0（视觉左缘之外）= 逻辑末尾——视觉最左即逻辑最后，caret 语义落逻辑尾边界；
    // 与 `hit_test_single_pass` 的 x≤0 分支及 `display_hit_test_char` 语义一致。
    // 空串返回 0（与 LTR 分支同值），故不在此之前数码点：整串扫描只在真需要 total 的分支里做。
    if (x <= 0.0F) {
        return opts.direction == TextDirection::RTL ? cp_count(text) : 0;
    }
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty()) {
        // BitmapFont 兜底：逐边界走 caret_x（位图字体恒定宽，成本低，无需单趟优化）。
        const std::size_t total = cp_count(text);
        float prev = 0.0F;
        for (std::size_t i = 1; i <= total; ++i) {
            const float boundary = caret_x(text, i, f, opts);
            const float mid = (prev + boundary) * 0.5F;
            if (x < mid) {
                return i - 1;
            }
            prev = boundary;
        }
        return total;
    }
    // 单趟扫描：边界值与逐次 caret_x 逐位一致，避免 O(n²)（长行拖选卡顿主因）。
    return hit_test_single_pass(text, x, faces, px_measure(f), opts, 1.0F, 1.0F, false);
}

auto FontEngine::hit_test_char_inclusive(const std::string &text, float x, const Font &f) -> std::size_t {
    return hit_test_char_inclusive(text, x, f, TextLayoutOpts{});
}

auto FontEngine::hit_test_char_inclusive(const std::string &text, float x, const Font &f, const TextLayoutOpts &opts)
    -> std::size_t {
    // RTL：x≤0（视觉左缘之外）= 命中逻辑尾字符（含头含尾语义，镜像 LTR 的「行尾右侧
    // 命中末字符」）；与 hit_test_single_pass 的 x≤0 分支及 display_hit_test_char_inclusive
    // 语义一致。空串返回 0；整串码点数只在真需要 total 的分支里数码点。
    if (x <= 0.0F) {
        if (opts.direction != TextDirection::RTL) {
            return 0;
        }
        const std::size_t total = cp_count(text);
        return total == 0 ? 0 : total - 1U;
    }
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty()) {
        // BitmapFont 兜底：逐边界走 caret_x。
        const std::size_t total = cp_count(text);
        if (total == 0) {
            return 0;
        }
        for (std::size_t i = 0; i < total; ++i) {
            if (x <= caret_x(text, i + 1, f, opts)) {
                return i;
            }
        }
        // 含入语义：落在整行最右（超出末字符右缘）时，命中末字符本身（而非 caret 越界），
        // 使拖拽到行尾也能选中末字符（消除行尾漏选）。
        return total - 1U;
    }
    return hit_test_single_pass(text, x, faces, px_measure(f), opts, 1.0F, 1.0F, true);
}

auto FontEngine::display_hit_test_char(const std::string &text, float x, const Font &f, const TextLayoutOpts &opts,
                                       float scale) -> std::size_t {
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty() || scale == 1.0F) {
        return hit_test_char(text, x, f, opts);
    }
    // 实显命中（caret 语义）：单趟扫描，边界与逐次 display_caret_x 逐位一致，
    // 与实绘字形逐字符对齐且避免 O(n²)。
    return hit_test_single_pass(text, x, faces, px_display(f, scale), opts, scale, scale, false);
}

auto FontEngine::display_hit_test_char_inclusive(const std::string &text, float x, const Font &f,
                                                 const TextLayoutOpts &opts, float scale) -> std::size_t {
    const auto &faces = resolve_faces_for(f, opts);
    if (faces.empty() || scale == 1.0F) {
        return hit_test_char_inclusive(text, x, f, opts);
    }
    // 实显命中（含头含尾）：单趟扫描；行尾右侧命中末字符（消除行尾漏选）。
    return hit_test_single_pass(text, x, faces, px_display(f, scale), opts, scale, scale, true);
}

auto FontEngine::draw_text(Painter &p, const Rect &r, const std::string &text, const Font &f, Color c) -> void {
    draw_text_impl(p, r, text, f, c, aa_mode(), TextLayoutOpts{});
}

auto FontEngine::draw_text(Painter &p, const Rect &r, const std::string &text, const Font &f, Color c,
                           const TextLayoutOpts &opts) -> void {
    draw_text_impl(p, r, text, f, c, aa_mode(), opts);
}

auto FontEngine::draw_text(Painter &p, const Rect &r, const std::string &text, const Font &f, Color c,
                           TextAAMode aa_mode) -> void {
    draw_text_impl(p, r, text, f, c, aa_mode, TextLayoutOpts{});
}

auto FontEngine::draw_text(Painter &p, const Rect &r, const std::string &text, const Font &f, Color c,
                           TextAAMode aa_mode, const TextLayoutOpts &opts) -> void {
    draw_text_impl(p, r, text, f, c, aa_mode, opts);
}

auto FontEngine::draw_text_runs(Painter &p, std::span<const TextRun> runs, TextAAMode aa_mode,
                                const TextLayoutOpts &opts) -> void {
    std::optional<EmitContext> ctx;
    Font ctx_font;  // 与 ctx 同源的字体描述：相邻同 Font 的片段复用派生量，换字体才重建
    Color current{};  // sink 经指针读取它，逐片段改写即可完成换色
    const auto sink = SoftwareBlitSink{.p = &p, .c = &current};
    const float sc = p.scale();
    for (const auto &run : runs) {
        // faces 由 (Font, 回退链) 共同决定，故复用判据必须同时看两者：只比 Font 会在
        // 「同 Font 不同链」时复用错的 faces，缺字回退到错误的族且无任何编译/运行报错。
        if (!ctx.has_value() || run.font != ctx_font) {
            ctx = make_emit_context(run.font, opts, sc);
            ctx_font = run.font;
        }
        current = run.color;
        // 片段原点是逻辑 dp（本入口的刻意约定，理由见头文件），此处折算到物理像素后与
        // Painter::draw_text 预缩放的路径完全同形。
        const Rect pr{.origin = Point{.x = run.box.origin.x * sc, .y = run.box.origin.y * sc}, .size = run.box.size};
        const std::string text(run.text);
        if (!ctx.has_value()) {
            draw_text_bitmap_fallback(p, pr, text, run.font, run.color, opts);
            continue;
        }
        emit_glyphs_with_context(*ctx, text, opts, aa_mode, run.color, pr.origin.x, pr.origin.y, sink);
    }
}

}  // namespace aurora::render
