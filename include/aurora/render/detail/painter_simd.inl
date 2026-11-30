// Aurora — 光栅内核 SIMD 双实现
// 本文件被 painter.cpp 与 tests/unit/utest_simd_parity.cpp 共同 include，故全部为 header 内联；
// 后者拿同一份内联定义逐位比对标量黄金与 SSE2 / AVX2，不复刻一份实现去比对复刻件。
// 浮点运算序列严格镜像标量黄金实现（-ffp-contract=off 由 CMake 保证），整型截断用 cvtt。
#pragma once
#include <cmath>

#include "aurora/core/platform.h"
#include "aurora/render/detail/painter_simd.h"

/// @brief 光栅内核 SIMD 双实现的内联定义：标量黄金参考、显式 SSE2/AVX2 实现与运行时探测初始化。
/// @file

#ifdef AURORA_COMPILER_MSVC
/// @brief MSVC 下 AVX2 target 属性留空：x64 基线已含 SSE2，_mm256_* 无需 /arch:AVX2 即可编译（指令照发，运行时经
/// g_simd_level 分发保证只在 AVX2 机器执行）；MSVC 不校验 intrinsic 的 target feature。
#define AURORA_AVX2_TARGET
/// @brief MSVC 下 SSE4.1 target 属性同样留空：不校验 intrinsic 的 target feature，内置函数直接编译。
#define AURORA_SSE41_TARGET
/// @brief 标记函数不被编译器内联展开（MSVC 形态）。
#define AURORA_NOINLINE __declspec(noinline)
#else
/// @brief GCC / Clang（含 clang-cl）：显式给函数加 target("avx2") 属性。
/// clang 强制校验「always_inline intrinsic 要求 target feature」，
/// 空 target 属性会让 _mm256_* 报 "requires target feature 'avx'"。
/// clang-cl 复用 MSVC 运行时但仍是 clang，同样需要该属性；noinline 与 MSVC 对齐用 __declspec。
#define AURORA_AVX2_TARGET __attribute__((target("avx2")))
/// @brief SSE2 路径用到 SSE4.1 内置（cvtepu8_epi32 / min_epi32 / max_epi32），须显式开 target("sse4.1")。
#define AURORA_SSE41_TARGET __attribute__((target("sse4.1")))
#ifdef AURORA_COMPILER_CLANG_CL
/// @brief 标记函数不被编译器内联展开（clang-cl 对齐 MSVC，用 __declspec 形态）。
#define AURORA_NOINLINE __declspec(noinline)
#else
/// @brief 标记函数不被编译器内联展开（GCC/Clang 属性形态）。
#define AURORA_NOINLINE __attribute__((noinline))
#endif
#endif

// x86 才存在 SSE2/AVX2 内置函数头；非 x86（ARM/NEON，本轮暂缓）不引用，回落标量。
#ifdef AURORA_SIMD_X86
#include <immintrin.h>
#if defined(AURORA_COMPILER_MSVC) || defined(AURORA_COMPILER_CLANG_CL)
#include <intrin.h>  // MSVC：__cpuidex / _xgetbv（detect_simd_level 的 AVX2 探测）
#endif
#endif

namespace aurora::detail {

// 【性能豁免说明】本文件自下一行起按区间豁免，仅限此 SIMD 光栅内核；名单是「删掉本区间后
// clang-tidy 实测报出的检查集」（盲点记录见 codespec/CODING_STANDARDS.md §5.2）：
// - *-pro-bounds-*：SSE/AVX 按 4 字节像素步进是技术本质（px + i*4），区域边界已由调用方的
//   裁剪交集保证（shrink_to_clips 与 set_pixel 逐字一致），C 数组按 lane 变址同属此形制；
// - *-pro-type-*：`_mm256_storeu_si256(reinterpret_cast<__m256i *>(px))` 一类向量装载、
//   alignas(32) 暂存数组与 lane 指针的往返，是 SIMD 内建函数签名的唯一写法；
// - *-narrowing-*：浮点运算序列必须与标量黄金参考逐位一致（golden 测试逐位比对），添加显式
//   转换会改变取整/运算顺序，属语义风险而非风格问题；
// - *-isolate-declaration / *-use-auto：同一行声明 8 个通道变量在 SIMD 代码里成对出现，拆开
//   反而破坏与标量参考的镜像排版对照；显式写出 float / __m128i 是自文档，改 auto 丢信息。
// 收口时另有两类告警是直接改码消除而非豁免：math-missing-parentheses（补括号 130 处）与
// uppercase-literal-suffix（字面量后缀改大写 22 处，与全仓其余代码同口径）。
// 逐像素越界访问本身已收敛到 gamma_lut.h 的唯一可信点（srgb_to_linear / linear_to_srgb_lut）。
// NOLINTBEGIN(*-pro-bounds-*, *-pro-type-*, *-narrowing-*, *-isolate-declaration, *-use-auto)

// ---------------- 标量黄金参考 ----------------
/// @brief 标量黄金参考：逐通道 alpha 的 sRGB 伽马混合，n 个连续像素逐像素调 blend_srgb_over，A 写 255。
/// @param px 像素段首指针；每像素 4 字节，RGB 就地混合写回、A 写 255。
/// @param sr 源 8 位 sRGB 红分量。
/// @param sg 源 8 位 sRGB 绿分量。
/// @param sb 源 8 位 sRGB 蓝分量。
/// @param ar 红色通道覆盖率（[0,1]）。
/// @param ag 绿色通道覆盖率（[0,1]）。
/// @param ab 蓝色通道覆盖率（[0,1]）。
/// @param n  像素个数。
inline auto blend_srgb_over_region_scalar(std::uint8_t *px, std::uint8_t sr, std::uint8_t sg, std::uint8_t sb, float ar,
                                          float ag, float ab, int n) -> void {
    for (int i = 0; i < n; ++i) {
        std::uint8_t *p = px + (static_cast<std::size_t>(i) * 4U);
        p[0] = blend_srgb_over(p[0], sr, ar);
        p[1] = blend_srgb_over(p[1], sg, ag);
        p[2] = blend_srgb_over(p[2], sb, ab);
        p[3] = 255;
    }
}

/// @brief 标量黄金参考：线性空间混合 n 个连续像素，结果 = px*finv + src*fa 向零截断，A 写 255。
/// @param px 像素段首指针；每像素 4 字节。
/// @param sr 源 8 位红分量。
/// @param sg 源 8 位绿分量。
/// @param sb 源 8 位蓝分量。
/// @param fa 源色权重。
/// @param finv 目标色权重（通常 1 - fa）。
/// @param n  像素个数。
inline auto blend_linear_region_scalar(std::uint8_t *px, std::uint8_t sr, std::uint8_t sg, std::uint8_t sb, float fa,
                                       float finv, int n) -> void {
    for (int i = 0; i < n; ++i) {
        std::uint8_t *p = px + (static_cast<std::size_t>(i) * 4U);
        p[0] = static_cast<std::uint8_t>((p[0] * finv) + (sr * fa));
        p[1] = static_cast<std::uint8_t>((p[1] * finv) + (sg * fa));
        p[2] = static_cast<std::uint8_t>((p[2] * finv) + (sb * fa));
        p[3] = 255;
    }
}

// ---------------- 整数 box blur 标量黄金参考（blur_region 栅格原语）----------------
/// @brief 整数 box blur 标量黄金参考（分离式两遍）：与 Painter::blur_region 逐位一致，
/// 实为同一算法——窗口计数 n = 2r+1 恒定（clamp 仅改变采样源、不改计数），结果 = acc[c]/n 正整数截断；SIMD
/// 路径须与此逐位一致。
/// @param pixels 帧缓冲指针（步长 full_width*4 字节），就地输出。
/// @param full_width 帧缓冲宽（像素）。
/// @param x0 区域左上角 x。
/// @param y0 区域左上角 y。
/// @param rw 区域宽（像素）。
/// @param rh 区域高（像素）。
/// @param r 窗口半径。
/// @param scratch 中间缓冲（容量 ≥ rw*rh*4 字节），由调用方复用提供；水平遍整块覆写，无需零初始化。
inline auto blur_region_scalar(std::uint8_t *pixels, int full_width, int x0, int y0, int rw, int rh, int r,
                               std::uint8_t *scratch) -> void {
    std::uint8_t *const tmp = scratch;
    const int n = (2 * r) + 1;
    // 第一遍：水平模糊（帧缓冲 → tmp）
    for (int y = 0; y < rh; ++y) {
        for (int x = 0; x < rw; ++x) {
            int acc[4] = {0, 0, 0, 0};
            for (int k = -r; k <= r; ++k) {
                const int sx = std::clamp(x + k, 0, rw - 1);
                const std::size_t src = ((static_cast<std::size_t>(y0 + y) * full_width) + (x0 + sx)) * 4;
                acc[0] += pixels[src];
                acc[1] += pixels[src + 1];
                acc[2] += pixels[src + 2];
                acc[3] += pixels[src + 3];
            }
            const std::size_t dst = ((static_cast<std::size_t>(y) * rw) + x) * 4;
            tmp[dst] = static_cast<std::uint8_t>(acc[0] / n);
            tmp[dst + 1] = static_cast<std::uint8_t>(acc[1] / n);
            tmp[dst + 2] = static_cast<std::uint8_t>(acc[2] / n);
            tmp[dst + 3] = static_cast<std::uint8_t>(acc[3] / n);
        }
    }
    // 第二遍：垂直模糊（tmp → 帧缓冲）
    for (int y = 0; y < rh; ++y) {
        for (int x = 0; x < rw; ++x) {
            int acc[4] = {0, 0, 0, 0};
            for (int k = -r; k <= r; ++k) {
                const int sy = std::clamp(y + k, 0, rh - 1);
                const std::size_t src = ((static_cast<std::size_t>(sy) * rw) + x) * 4;
                acc[0] += tmp[src];
                acc[1] += tmp[src + 1];
                acc[2] += tmp[src + 2];
                acc[3] += tmp[src + 3];
            }
            const std::size_t dst = ((static_cast<std::size_t>(y0 + y) * full_width) + (x0 + x)) * 4;
            pixels[dst] = static_cast<std::uint8_t>(acc[0] / n);
            pixels[dst + 1] = static_cast<std::uint8_t>(acc[1] / n);
            pixels[dst + 2] = static_cast<std::uint8_t>(acc[2] / n);
            pixels[dst + 3] = static_cast<std::uint8_t>(acc[3] / n);
        }
    }
}

// ---------------- 渐变扫描线标量黄金参考（gradient SIMD 双实现）----------------
/// @brief 线性渐变扫描线标量黄金参考（单行，真·逐像素公式），与 Painter 不透明快路径位级一致。
/// 双色标（stops[0..1]）、全不透明（a=255）时 sample_gradient 退化为 c = c0 + (c1-c0)*frac，
/// frac = clamp(t,0,1) 在 [stop0, stop0+range] 上的归一。浮点运算序列刻意与 SSE2/AVX2 版本 1:1 对应
/// （-ffp-contract=off，无 FMA），保证逐位一致。不读取帧缓冲：输出仅取决于几何与端点色，
/// 直接写 RGB + A(=255)；整数截断用 cvtt 语义（向零截断 + 钳位）。
/// @param row 该行 x0 处首字节指针；填充 [x0, x0+n) 共 n 个像素。
/// @param x0 首像素的 x 坐标。
/// @param n  像素个数。
/// @param sx 渐变起点 x 坐标。
/// @param py 逐行预折叠的投影常量（(y-sy)*dy，dy 已并入其中）。
/// @param dx 渐变方向向量 x 分量。
/// @param dy 渐变方向向量 y 分量；本函数不使用（已折叠进 py）。
/// @param inv_len_sq 渐变向量长度平方的倒数。
/// @param c0 起点色 RGB 三字节指针。
/// @param c1 终点色 RGB 三字节指针。
/// @param stop0 首色标的归一化停止位置。
/// @param range 两色标间跨度（<=0 时插值系数取 0）。
/// @return 已填充像素数（标量路径填完整行，恒为 n）。
inline auto gradient_linear_scanline_scalar(std::uint8_t *row, int x0, int n, float sx, float py, float dx, float dy,
                                            float inv_len_sq, const std::uint8_t *c0, const std::uint8_t *c1,
                                            float stop0, float range) -> int {
    (void)dy;  // 线性扫描线中 dy 已折叠进 py（调用方逐行预计算），此处不使用。
    for (int k = 0; k < n; ++k) {
        const float x = static_cast<float>(x0 + k);
        const float px = ((x - sx) * dx) + py;
        float t = px * inv_len_sq;
        t = std::max(0.0F, std::min(1.0F, t));
        const float frac = (range > 0.0F) ? (t - stop0) / range : 0.0F;
        std::uint8_t *p = row + (static_cast<std::size_t>(k) * 4U);
        for (int c = 0; c < 3; ++c) {
            const float val = static_cast<float>(c0[c]) + (static_cast<float>(c1[c] - c0[c]) * frac);
            int iv = static_cast<int>(val);
            if (iv < 0) {
                iv = 0;
            } else if (iv > 255) {
                iv = 255;
            }
            p[c] = static_cast<std::uint8_t>(iv);
        }
        p[3] = 255;
    }
    return n;
}

/// @brief 径向渐变扫描线标量黄金参考（单行）：t = sqrt((x-cx)^2 + py) * inv_r 后钳位归一，其余与线性版同式逐位一致。
/// @param row 该行 x0 处首字节指针；填充 [x0, x0+n) 共 n 个像素。
/// @param x0 首像素的 x 坐标。
/// @param n  像素个数。
/// @param cx 径向圆心 x 坐标。
/// @param py 逐行预计算的圆心纵向距离平方（(y-cy)^2）。
/// @param inv_r 半径倒数。
/// @param c0 起点色 RGB 三字节指针。
/// @param c1 终点色 RGB 三字节指针。
/// @param stop0 首色标的归一化停止位置。
/// @param range 两色标间跨度（<=0 时插值系数取 0）。
/// @return 已填充像素数（标量路径填完整行，恒为 n）。
inline auto gradient_radial_scanline_scalar(std::uint8_t *row, int x0, int n, float cx, float py, float inv_r,
                                            const std::uint8_t *c0, const std::uint8_t *c1, float stop0, float range)
    -> int {
    for (int k = 0; k < n; ++k) {
        const float x = static_cast<float>(x0 + k);
        const float px = x - cx;
        const float dist = std::sqrt((px * px) + py);
        float t = dist * inv_r;
        t = std::max(0.0F, std::min(1.0F, t));
        const float frac = (range > 0.0F) ? (t - stop0) / range : 0.0F;
        std::uint8_t *p = row + (static_cast<std::size_t>(k) * 4U);
        for (int c = 0; c < 3; ++c) {
            const float val = static_cast<float>(c0[c]) + (static_cast<float>(c1[c] - c0[c]) * frac);
            int iv = static_cast<int>(val);
            if (iv < 0) {
                iv = 0;
            } else if (iv > 255) {
                iv = 255;
            }
            p[c] = static_cast<std::uint8_t>(iv);
        }
        p[3] = 255;
    }
    return n;
}

#ifdef AURORA_SIMD_X86
/// @brief 单像素伽马混合的 SSE2 实现（4 像素一组）：v = dst_lin*inv + src_lin*alpha，结果转回 sRGB，逐位镜像标量黄金。
/// 标量参考：blend_srgb_over(dst, src, alpha) = linear_to_srgb(srgb_to_linear(src)*alpha + srgb_to_linear(dst)*inv)；
/// SIMD 逐通道 c：alpha = a[c]，src = s[c]；dv = srgb_to_linear[d[c]]，dsf = srgb_to_linear[s[c]]，
/// LUT 索引由 cvtt 截断 + min/max 钳位后查 linear_to_srgb_lut。
/// @param px 像素段首指针；每像素 4 字节，RGB 就地混合写回、A 写 255。
/// @param sr 源 8 位 sRGB 红分量。
/// @param sg 源 8 位 sRGB 绿分量。
/// @param sb 源 8 位 sRGB 蓝分量。
/// @param ar 红色通道覆盖率（[0,1]）。
/// @param ag 绿色通道覆盖率（[0,1]）。
/// @param ab 蓝色通道覆盖率（[0,1]）。
/// @param n  像素个数；不足 4 个一组的尾部回落标量黄金。
inline AURORA_SSE41_TARGET AURORA_NOINLINE auto blend_srgb_over_region_sse2(std::uint8_t *px, std::uint8_t sr,
                                                                            std::uint8_t sg, std::uint8_t sb, float ar,
                                                                            float ag, float ab, int n) -> void {
    const float ds_r = srgb_to_linear(sr);
    const float ds_g = srgb_to_linear(sg);
    const float ds_b = srgb_to_linear(sb);
    const __m128 v4095 = _mm_set1_ps(static_cast<float>(AURORA_LINEAR_TO_SRGB_SIZE - 1));
    const __m128 v05 = _mm_set1_ps(0.5F);
    const __m128i v0 = _mm_setzero_si128();
    const __m128i v4095i = _mm_set1_epi32(AURORA_LINEAR_TO_SRGB_SIZE - 1);

    int i = 0;
    for (; i + 4 <= n; i += 4) {
        std::uint8_t *base = px + (static_cast<std::size_t>(i) * 4U);
        for (int c = 0; c < 3; ++c) {
            const std::uint8_t d0 = base[(0 * 4) + c], d1 = base[(1 * 4) + c];
            const std::uint8_t d2 = base[(2 * 4) + c], d3 = base[(3 * 4) + c];
            const float dl0 = srgb_to_linear(d0);
            const float dl1 = srgb_to_linear(d1);
            const float dl2 = srgb_to_linear(d2);
            const float dl3 = srgb_to_linear(d3);
            const __m128 dv = _mm_setr_ps(dl0, dl1, dl2, dl3);
            const float dsf = (c == 0 ? ds_r : (c == 1 ? ds_g : ds_b));
            const float aaf = (c == 0 ? ar : (c == 1 ? ag : ab));
            const __m128 v =
                _mm_add_ps(_mm_mul_ps(dv, _mm_set1_ps(1.0F - aaf)), _mm_mul_ps(_mm_set1_ps(dsf), _mm_set1_ps(aaf)));
            const __m128 t = _mm_add_ps(_mm_mul_ps(v, v4095), v05);
            __m128i idx = _mm_cvttps_epi32(t);  // 向零截断，等同 (int)float
            idx = _mm_max_epi32(idx, v0);
            idx = _mm_min_epi32(idx, v4095i);
            alignas(16) int iarr[4];
            _mm_storeu_si128(reinterpret_cast<__m128i *>(iarr), idx);
            base[(0 * 4) + c] = linear_to_srgb_lut(iarr[0]);
            base[(1 * 4) + c] = linear_to_srgb_lut(iarr[1]);
            base[(2 * 4) + c] = linear_to_srgb_lut(iarr[2]);
            base[(3 * 4) + c] = linear_to_srgb_lut(iarr[3]);
        }
        base[(0 * 4) + 3] = 255;
        base[(1 * 4) + 3] = 255;
        base[(2 * 4) + 3] = 255;
        base[(3 * 4) + 3] = 255;
    }
    if (i < n) {
        blend_srgb_over_region_scalar(px + (static_cast<std::size_t>(i) * 4U), sr, sg, sb, ar, ag, ab, n - i);
    }
}

/// @brief 线性混合的 SSE2 实现（4 像素一组）：v = dst*finv + src*fa，cvtt 向零截断 + [0,255] 钳位，A 写 255。
/// @param px 像素段首指针；每像素 4 字节。
/// @param sr 源 8 位红分量。
/// @param sg 源 8 位绿分量。
/// @param sb 源 8 位蓝分量。
/// @param fa 源色权重。
/// @param finv 目标色权重（通常 1 - fa）。
/// @param n  像素个数；不足 4 个一组的尾部回落标量黄金。
inline AURORA_SSE41_TARGET AURORA_NOINLINE auto blend_linear_region_sse2(std::uint8_t *px, std::uint8_t sr,
                                                                         std::uint8_t sg, std::uint8_t sb, float fa,
                                                                         float finv, int n) -> void {
    const __m128 vfa = _mm_set1_ps(fa);
    const __m128 vfinv = _mm_set1_ps(finv);
    const __m128i v0 = _mm_setzero_si128();
    const __m128i v255i = _mm_set1_epi32(255);

    int i = 0;
    for (; i + 4 <= n; i += 4) {
        std::uint8_t *base = px + (static_cast<std::size_t>(i) * 4U);
        // 16 字节一次载入 4 个 RGBA8 像素，按 32 位通道提取（移位 + 掩码）后逐通道混合，
        // 再整组装配回 32 位像素一次存储——取代逐字节取放与栈往返。
        const __m128i vraw = _mm_loadu_si128(reinterpret_cast<const __m128i *>(base));
        const __m128i raw[3] = {_mm_and_si128(vraw, v255i), _mm_and_si128(_mm_srli_epi32(vraw, 8), v255i),
                                _mm_and_si128(_mm_srli_epi32(vraw, 16), v255i)};
        __m128i ch[3];
        for (int c = 0; c < 3; ++c) {
            const __m128 df = _mm_cvtepi32_ps(raw[c]);
            const float scf = static_cast<float>(c == 0 ? sr : (c == 1 ? sg : sb));
            const __m128 v = _mm_add_ps(_mm_mul_ps(df, vfinv), _mm_mul_ps(_mm_set1_ps(scf), vfa));
            __m128i o = _mm_cvttps_epi32(v);
            o = _mm_max_epi32(o, v0);
            o = _mm_min_epi32(o, v255i);
            ch[c] = o;
        }
        const __m128i vout = _mm_or_si128(
            _mm_or_si128(ch[0], _mm_slli_epi32(ch[1], 8)),
            _mm_or_si128(_mm_slli_epi32(ch[2], 16), _mm_set1_epi32(static_cast<int>(0xFF000000U))));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(base), vout);
    }
    if (i < n) {
        blend_linear_region_scalar(px + (static_cast<std::size_t>(i) * 4U), sr, sg, sb, fa, finv, n - i);
    }
}

/// @brief 线性渐变扫描线 SSE2 实现：镜像 gradient_linear_scanline_scalar 的浮点运算序列，4 像素一组。
/// 不读取帧缓冲（输出仅取决于几何与端点色），直接写入行内 RGB + A(=255)；整数截断用 cvtt 语义。
/// @param row 该行 x0 处首字节指针；填充 [x0, x0+n) 共 n 个像素。
/// @param x0 首像素的 x 坐标。
/// @param n  像素个数。
/// @param sx 渐变起点 x 坐标。
/// @param py 逐行预折叠的投影常量（(y-sy)*dy，dy 已并入其中）。
/// @param dx 渐变方向向量 x 分量。
/// @param dy 渐变方向向量 y 分量；本函数不使用（已折叠进 py）。
/// @param inv_len_sq 渐变向量长度平方的倒数。
/// @param c0 起点色 RGB 三字节指针。
/// @param c1 终点色 RGB 三字节指针。
/// @param stop0 首色标的归一化停止位置。
/// @param range 两色标间跨度（<=0 时插值系数取 0）。
/// @return SIMD 主循环已填充的像素数（4 的整数倍，可为 0）；不足一组的尾部已由内嵌标量调用补齐。
inline AURORA_SSE41_TARGET AURORA_NOINLINE auto gradient_linear_scanline_sse2(std::uint8_t *row, int x0, int n,
                                                                              float sx, float py, float dx, float dy,
                                                                              float inv_len_sq, const std::uint8_t *c0,
                                                                              const std::uint8_t *c1, float stop0,
                                                                              float range) -> int {
    (void)dy;
    const __m128 vsx = _mm_set1_ps(sx);
    const __m128 vdx = _mm_set1_ps(dx);
    const __m128 vpy = _mm_set1_ps(py);
    const __m128 vinv = _mm_set1_ps(inv_len_sq);
    const __m128 vstop0 = _mm_set1_ps(stop0);
    const __m128 vrange = _mm_set1_ps(range);
    const __m128 vzero = _mm_setzero_ps();
    const __m128 vone = _mm_set1_ps(1.0F);
    const __m128i vi0 = _mm_setzero_si128();
    const __m128i vi255 = _mm_set1_epi32(255);
    const __m128 vc0[3] = {_mm_set1_ps(static_cast<float>(c0[0])), _mm_set1_ps(static_cast<float>(c0[1])),
                           _mm_set1_ps(static_cast<float>(c0[2]))};
    const __m128 vdiff[3] = {_mm_set1_ps(static_cast<float>(c1[0] - c0[0])),
                             _mm_set1_ps(static_cast<float>(c1[1] - c0[1])),
                             _mm_set1_ps(static_cast<float>(c1[2] - c0[2]))};
    // 一组 4 像素只依赖本组首列 x，同一起点重复执行写出的字节相同（见尾部处理）。
    const auto step4 = [&](int i) AURORA_SSE41_TARGET {
        const __m128 vx = _mm_setr_ps(static_cast<float>(x0 + i), static_cast<float>(x0 + i + 1),
                                      static_cast<float>(x0 + i + 2), static_cast<float>(x0 + i + 3));
        const __m128 vpx = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(vx, vsx), vdx), vpy);
        __m128 t = _mm_mul_ps(vpx, vinv);
        t = _mm_max_ps(vzero, _mm_min_ps(vone, t));
        const __m128 frac = (range > 0.0F) ? _mm_div_ps(_mm_sub_ps(t, vstop0), vrange) : vzero;
        std::uint8_t *base = row + (static_cast<std::size_t>(i) * 4U);
        __m128i ch[3];
        for (int c = 0; c < 3; ++c) {
            const __m128 val = _mm_add_ps(vc0[c], _mm_mul_ps(vdiff[c], frac));
            __m128i iv = _mm_cvttps_epi32(val);
            iv = _mm_max_epi32(iv, vi0);
            iv = _mm_min_epi32(iv, vi255);
            ch[c] = iv;
        }
        // 32 位整组装配（小端字节序即 RGBA8）：一次 16 字节存储，替代逐通道回栈再散写字节。
        const __m128i vpix = _mm_or_si128(
            _mm_or_si128(ch[0], _mm_slli_epi32(ch[1], 8)),
            _mm_or_si128(_mm_slli_epi32(ch[2], 16), _mm_set1_epi32(static_cast<int>(0xFF000000U))));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(base), vpix);
    };
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        step4(i);
    }
    if (i < n) {
        if (n >= 4) {
            // 尾段与前一组重叠，同一公式重写重叠像素得同值，省去逐像素标量尾。
            step4(n - 4);
        } else {
            gradient_linear_scanline_scalar(row, x0, n, sx, py, dx, dy, inv_len_sq, c0, c1, stop0, range);
        }
    }
    return n;
}

/// @brief 按外部 t 序列写 4 像素的 SSE2 实现：颜色口径与 gradient_linear_scanline_sse2 完全相同，
/// 只是 t 不再由 x 直接求值，而由调用方按标量递推给出（分段批量路径必须与标量黄金逐位一致）。
/// 钳位对调用方的 (0,1) 前置条件恒等，保留只为与扫描线实现逐字对齐。
/// @param base 首像素指针（4 像素共 16 字节）。
/// @param lanes 4 个像素的 t 值。
/// @param c0 本段起点色 RGB 三字节指针。
/// @param c1 本段终点色 RGB 三字节指针。
/// @param stop0 本段首色标位置。
/// @param range 本段色标跨度（>0）。
AURORA_SSE41_TARGET AURORA_NOINLINE inline auto gradient_linear_lanes4_sse2(std::uint8_t *base, const float *lanes,
                                                                            const std::uint8_t *c0,
                                                                            const std::uint8_t *c1, float stop0,
                                                                            float range) -> void {
    const __m128 vstop0 = _mm_set1_ps(stop0);
    const __m128 vrange = _mm_set1_ps(range);
    const __m128 vzero = _mm_setzero_ps();
    const __m128 vone = _mm_set1_ps(1.0F);
    const __m128i vi0 = _mm_setzero_si128();
    const __m128i vi255 = _mm_set1_epi32(255);
    __m128 t = _mm_max_ps(vzero, _mm_min_ps(vone, _mm_loadu_ps(lanes)));
    const __m128 frac = _mm_div_ps(_mm_sub_ps(t, vstop0), vrange);
    __m128i ch[3];
    for (int c = 0; c < 3; ++c) {
        const __m128 val =
            _mm_add_ps(_mm_set1_ps(static_cast<float>(c0[c])),
                       _mm_mul_ps(_mm_set1_ps(static_cast<float>(c1[c] - c0[c])), frac));
        __m128i iv = _mm_cvttps_epi32(val);
        iv = _mm_max_epi32(iv, vi0);
        iv = _mm_min_epi32(iv, vi255);
        ch[c] = iv;
    }
    const __m128i vpix = _mm_or_si128(
        _mm_or_si128(ch[0], _mm_slli_epi32(ch[1], 8)),
        _mm_or_si128(_mm_slli_epi32(ch[2], 16), _mm_set1_epi32(static_cast<int>(0xFF000000U))));
    _mm_storeu_si128(reinterpret_cast<__m128i *>(base), vpix);
}

/// @brief 径向渐变扫描线 SSE2 实现：镜像 gradient_radial_scanline_scalar（_mm_sqrt_ps），4 像素一组，不读取帧缓冲。
/// @param row 该行 x0 处首字节指针；填充 [x0, x0+n) 共 n 个像素。
/// @param x0 首像素的 x 坐标。
/// @param n  像素个数。
/// @param cx 径向圆心 x 坐标。
/// @param py 逐行预计算的圆心纵向距离平方（(y-cy)^2）。
/// @param inv_r 半径倒数。
/// @param c0 起点色 RGB 三字节指针。
/// @param c1 终点色 RGB 三字节指针。
/// @param stop0 首色标的归一化停止位置。
/// @param range 两色标间跨度（<=0 时插值系数取 0）。
/// @return SIMD 主循环已填充的像素数（4 的整数倍，可为 0）；不足一组的尾部已由内嵌标量调用补齐。
inline AURORA_SSE41_TARGET AURORA_NOINLINE auto gradient_radial_scanline_sse2(std::uint8_t *row, int x0, int n,
                                                                              float cx, float py, float inv_r,
                                                                              const std::uint8_t *c0,
                                                                              const std::uint8_t *c1, float stop0,
                                                                              float range) -> int {
    const __m128 vcx = _mm_set1_ps(cx);
    const __m128 vpy = _mm_set1_ps(py);
    const __m128 vinv_r = _mm_set1_ps(inv_r);
    const __m128 vstop0 = _mm_set1_ps(stop0);
    const __m128 vrange = _mm_set1_ps(range);
    const __m128 vzero = _mm_setzero_ps();
    const __m128 vone = _mm_set1_ps(1.0F);
    const __m128i vi0 = _mm_setzero_si128();
    const __m128i vi255 = _mm_set1_epi32(255);
    const __m128 vc0[3] = {_mm_set1_ps(static_cast<float>(c0[0])), _mm_set1_ps(static_cast<float>(c0[1])),
                           _mm_set1_ps(static_cast<float>(c0[2]))};
    const __m128 vdiff[3] = {_mm_set1_ps(static_cast<float>(c1[0] - c0[0])),
                             _mm_set1_ps(static_cast<float>(c1[1] - c0[1])),
                             _mm_set1_ps(static_cast<float>(c1[2] - c0[2]))};
    // 一组 4 像素只依赖本组首列 x，同一起点重复执行写出的字节相同（见尾部处理）。
    const auto step4 = [&](int i) AURORA_SSE41_TARGET {
        const __m128 vx = _mm_setr_ps(static_cast<float>(x0 + i), static_cast<float>(x0 + i + 1),
                                      static_cast<float>(x0 + i + 2), static_cast<float>(x0 + i + 3));
        const __m128 vpx = _mm_sub_ps(vx, vcx);
        const __m128 vdist = _mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(vpx, vpx), vpy));
        __m128 t = _mm_mul_ps(vdist, vinv_r);
        t = _mm_max_ps(vzero, _mm_min_ps(vone, t));
        const __m128 frac = (range > 0.0F) ? _mm_div_ps(_mm_sub_ps(t, vstop0), vrange) : vzero;
        std::uint8_t *base = row + (static_cast<std::size_t>(i) * 4U);
        __m128i ch[3];
        for (int c = 0; c < 3; ++c) {
            const __m128 val = _mm_add_ps(vc0[c], _mm_mul_ps(vdiff[c], frac));
            __m128i iv = _mm_cvttps_epi32(val);
            iv = _mm_max_epi32(iv, vi0);
            iv = _mm_min_epi32(iv, vi255);
            ch[c] = iv;
        }
        // 32 位整组装配（小端字节序即 RGBA8）：一次 16 字节存储，替代逐通道回栈再散写字节。
        const __m128i vpix = _mm_or_si128(
            _mm_or_si128(ch[0], _mm_slli_epi32(ch[1], 8)),
            _mm_or_si128(_mm_slli_epi32(ch[2], 16), _mm_set1_epi32(static_cast<int>(0xFF000000U))));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(base), vpix);
    };
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        step4(i);
    }
    if (i < n) {
        if (n >= 4) {
            // 尾段与前一组重叠，同一公式重写重叠像素得同值（见 linear 版的同款处理）。
            step4(n - 4);
        } else {
            gradient_radial_scanline_scalar(row, x0, n, cx, py, inv_r, c0, c1, stop0, range);
        }
    }
    return n;
}

#endif  // AURORA_SIMD_X86 (SSE2 implementations)

#if defined(AURORA_COMPILER_GCC) || defined(AURORA_COMPILER_CLANG) || defined(AURORA_COMPILER_MSVC) || \
    defined(AURORA_COMPILER_CLANG_CL)
#ifdef AURORA_SIMD_X86
/// @brief sRGB 逐通道 alpha 混合的 AVX2 实现：8 像素一组，线性化后按覆盖率乘加、经 LUT 回写 sRGB，A 写 255。
/// AVX2 混合实现组的编译入口条件：MSVC/clang-cl 下 AURORA_AVX2_TARGET 为空宏（x64 基线已含 SSE2，
/// _mm256_* 内置函数无需 /arch:AVX2 即可编译），运行时经 g_simd_level 分发保证只在 AVX2 机器上执行。
///
/// @param px 像素段首指针；每像素 4 字节，RGB 写回混合结果、A 写 255。
/// @param sr 源 8 位 sRGB 红分量。
/// @param sg 源 8 位 sRGB 绿分量。
/// @param sb 源 8 位 sRGB 蓝分量。
/// @param ar 红色通道覆盖率（[0,1]）。
/// @param ag 绿色通道覆盖率（[0,1]）。
/// @param ab 蓝色通道覆盖率（[0,1]）。
/// @param n  像素个数。
AURORA_AVX2_TARGET AURORA_NOINLINE inline auto blend_srgb_over_region_avx2(std::uint8_t *px, std::uint8_t sr,
                                                                           std::uint8_t sg, std::uint8_t sb, float ar,
                                                                           float ag, float ab, int n) -> void {
    const float ds_r = srgb_to_linear(sr);
    const float ds_g = srgb_to_linear(sg);
    const float ds_b = srgb_to_linear(sb);
    const __m256 v4095 = _mm256_set1_ps(static_cast<float>(AURORA_LINEAR_TO_SRGB_SIZE - 1));
    const __m256 v05 = _mm256_set1_ps(0.5F);
    const __m256i v0 = _mm256_setzero_si256();
    const __m256i v4095i = _mm256_set1_epi32(AURORA_LINEAR_TO_SRGB_SIZE - 1);

    int i = 0;
    for (; i + 8 <= n; i += 8) {
        std::uint8_t *base = px + (static_cast<std::size_t>(i) * 4U);
        for (int c = 0; c < 3; ++c) {
            const std::uint8_t d0 = base[(0 * 4) + c], d1 = base[(1 * 4) + c];
            const std::uint8_t d2 = base[(2 * 4) + c], d3 = base[(3 * 4) + c];
            const std::uint8_t d4 = base[(4 * 4) + c], d5 = base[(5 * 4) + c];
            const std::uint8_t d6 = base[(6 * 4) + c], d7 = base[(7 * 4) + c];
            const float dl0 = srgb_to_linear(d0), dl1 = srgb_to_linear(d1);
            const float dl2 = srgb_to_linear(d2), dl3 = srgb_to_linear(d3);
            const float dl4 = srgb_to_linear(d4), dl5 = srgb_to_linear(d5);
            const float dl6 = srgb_to_linear(d6), dl7 = srgb_to_linear(d7);
            const __m256 dv = _mm256_setr_ps(dl0, dl1, dl2, dl3, dl4, dl5, dl6, dl7);
            const float dsf = (c == 0 ? ds_r : (c == 1 ? ds_g : ds_b));
            const float aaf = (c == 0 ? ar : (c == 1 ? ag : ab));
            const __m256 v = _mm256_add_ps(_mm256_mul_ps(dv, _mm256_set1_ps(1.0F - aaf)),
                                           _mm256_mul_ps(_mm256_set1_ps(dsf), _mm256_set1_ps(aaf)));
            const __m256 t = _mm256_add_ps(_mm256_mul_ps(v, v4095), v05);
            __m256i idx = _mm256_cvttps_epi32(t);
            idx = _mm256_max_epi32(idx, v0);
            idx = _mm256_min_epi32(idx, v4095i);
            alignas(32) int iarr[8];
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(iarr), idx);
            base[(0 * 4) + c] = linear_to_srgb_lut(iarr[0]);
            base[(1 * 4) + c] = linear_to_srgb_lut(iarr[1]);
            base[(2 * 4) + c] = linear_to_srgb_lut(iarr[2]);
            base[(3 * 4) + c] = linear_to_srgb_lut(iarr[3]);
            base[(4 * 4) + c] = linear_to_srgb_lut(iarr[4]);
            base[(5 * 4) + c] = linear_to_srgb_lut(iarr[5]);
            base[(6 * 4) + c] = linear_to_srgb_lut(iarr[6]);
            base[(7 * 4) + c] = linear_to_srgb_lut(iarr[7]);
        }
        for (int k = 0; k < 8; ++k) {
            base[(k * 4) + 3] = 255;
        }
    }
    if (i < n) {
        blend_srgb_over_region_scalar(px + (static_cast<std::size_t>(i) * 4U), sr, sg, sb, ar, ag, ab, n - i);
    }
}

/// @brief 线性混合的 AVX2 实现（8 像素一组）：v = dst*finv + src*fa，cvtt 向零截断 + [0,255] 钳位，A 写 255。
/// @param px 像素段首指针；每像素 4 字节。
/// @param sr 源 8 位红分量。
/// @param sg 源 8 位绿分量。
/// @param sb 源 8 位蓝分量。
/// @param fa 源色权重。
/// @param finv 目标色权重（通常 1 - fa）。
/// @param n  像素个数；不足 8 个一组的尾部回落标量黄金。
AURORA_AVX2_TARGET AURORA_NOINLINE inline auto blend_linear_region_avx2(std::uint8_t *px, std::uint8_t sr,
                                                                        std::uint8_t sg, std::uint8_t sb, float fa,
                                                                        float finv, int n) -> void {
    const __m256 vfa = _mm256_set1_ps(fa);
    const __m256 vfinv = _mm256_set1_ps(finv);
    const __m256i v0 = _mm256_setzero_si256();
    const __m256i v255i = _mm256_set1_epi32(255);

    int i = 0;
    for (; i + 8 <= n; i += 8) {
        std::uint8_t *base = px + (static_cast<std::size_t>(i) * 4U);
        // 32 字节一次载入 8 个 RGBA8 像素，按 32 位通道提取（移位 + 掩码）后逐通道混合，
        // 再整组装配回 32 位像素一次存储——取代逐字节取放与栈往返。
        const __m256i vraw = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(base));
        const __m256i raw[3] = {_mm256_and_si256(vraw, v255i), _mm256_and_si256(_mm256_srli_epi32(vraw, 8), v255i),
                                _mm256_and_si256(_mm256_srli_epi32(vraw, 16), v255i)};
        __m256i ch[3];
        for (int c = 0; c < 3; ++c) {
            const __m256 df = _mm256_cvtepi32_ps(raw[c]);
            const float scf = static_cast<float>(c == 0 ? sr : (c == 1 ? sg : sb));
            const __m256 v = _mm256_add_ps(_mm256_mul_ps(df, vfinv), _mm256_mul_ps(_mm256_set1_ps(scf), vfa));
            __m256i o = _mm256_cvttps_epi32(v);
            o = _mm256_max_epi32(o, v0);
            o = _mm256_min_epi32(o, v255i);
            ch[c] = o;
        }
        const __m256i vout = _mm256_or_si256(
            _mm256_or_si256(ch[0], _mm256_slli_epi32(ch[1], 8)),
            _mm256_or_si256(_mm256_slli_epi32(ch[2], 16), _mm256_set1_epi32(static_cast<int>(0xFF000000U))));
        _mm256_storeu_si256(reinterpret_cast<__m256i *>(base), vout);
    }
    if (i < n) {
        blend_linear_region_scalar(px + (static_cast<std::size_t>(i) * 4U), sr, sg, sb, fa, finv, n - i);
    }
}
/// @brief 线性渐变扫描线 AVX2 实现：镜像标量浮点运算序列，8 像素一组，不读取帧缓冲，直接写入行内 RGB + A(=255)。
/// @param row 该行 x0 处首字节指针；填充 [x0, x0+n) 共 n 个像素。
/// @param x0 首像素的 x 坐标。
/// @param n  像素个数。
/// @param sx 渐变起点 x 坐标。
/// @param py 逐行预折叠的投影常量（(y-sy)*dy，dy 已并入其中）。
/// @param dx 渐变方向向量 x 分量。
/// @param dy 渐变方向向量 y 分量；本函数不使用（已折叠进 py）。
/// @param inv_len_sq 渐变向量长度平方的倒数。
/// @param c0 起点色 RGB 三字节指针。
/// @param c1 终点色 RGB 三字节指针。
/// @param stop0 首色标的归一化停止位置。
/// @param range 两色标间跨度（<=0 时插值系数取 0）。
/// @return SIMD 主循环已填充的像素数（8 的整数倍，可为 0）；不足一组的尾部已由内嵌标量调用补齐。
AURORA_AVX2_TARGET AURORA_NOINLINE inline auto gradient_linear_scanline_avx2(std::uint8_t *row, int x0, int n, float sx,
                                                                             float py, float dx, float dy,
                                                                             float inv_len_sq, const std::uint8_t *c0,
                                                                             const std::uint8_t *c1, float stop0,
                                                                             float range) -> int {
    (void)dy;
    const __m256 vsx = _mm256_set1_ps(sx);
    const __m256 vdx = _mm256_set1_ps(dx);
    const __m256 vpy = _mm256_set1_ps(py);
    const __m256 vinv = _mm256_set1_ps(inv_len_sq);
    const __m256 vstop0 = _mm256_set1_ps(stop0);
    const __m256 vrange = _mm256_set1_ps(range);
    const __m256 vzero = _mm256_setzero_ps();
    const __m256 vone = _mm256_set1_ps(1.0F);
    const __m256i vi0 = _mm256_setzero_si256();
    const __m256i vi255 = _mm256_set1_epi32(255);
    const __m256 vc0[3] = {_mm256_set1_ps(static_cast<float>(c0[0])), _mm256_set1_ps(static_cast<float>(c0[1])),
                           _mm256_set1_ps(static_cast<float>(c0[2]))};
    const __m256 vdiff[3] = {_mm256_set1_ps(static_cast<float>(c1[0] - c0[0])),
                             _mm256_set1_ps(static_cast<float>(c1[1] - c0[1])),
                             _mm256_set1_ps(static_cast<float>(c1[2] - c0[2]))};
    // 一组 8 像素只依赖本组首列 x，故对同一起点重复执行写出的字节完全相同（见尾部处理）。
    const auto step8 = [&](int i) AURORA_AVX2_TARGET {
        const __m256 vx = _mm256_setr_ps(static_cast<float>(x0 + i), static_cast<float>(x0 + i + 1),
                                         static_cast<float>(x0 + i + 2), static_cast<float>(x0 + i + 3),
                                         static_cast<float>(x0 + i + 4), static_cast<float>(x0 + i + 5),
                                         static_cast<float>(x0 + i + 6), static_cast<float>(x0 + i + 7));
        const __m256 vpx = _mm256_add_ps(_mm256_mul_ps(_mm256_sub_ps(vx, vsx), vdx), vpy);
        __m256 t = _mm256_mul_ps(vpx, vinv);
        t = _mm256_max_ps(vzero, _mm256_min_ps(vone, t));
        const __m256 frac = (range > 0.0F) ? _mm256_div_ps(_mm256_sub_ps(t, vstop0), vrange) : vzero;
        std::uint8_t *base = row + (static_cast<std::size_t>(i) * 4U);
        __m256i ch[3];
        for (int c = 0; c < 3; ++c) {
            const __m256 val = _mm256_add_ps(vc0[c], _mm256_mul_ps(vdiff[c], frac));
            __m256i iv = _mm256_cvttps_epi32(val);
            iv = _mm256_max_epi32(iv, vi0);
            iv = _mm256_min_epi32(iv, vi255);
            ch[c] = iv;
        }
        // 32 位整组装配（小端字节序即 RGBA8）：一次 32 字节存储，替代逐通道回栈再散写字节。
        const __m256i vpix = _mm256_or_si256(
            _mm256_or_si256(ch[0], _mm256_slli_epi32(ch[1], 8)),
            _mm256_or_si256(_mm256_slli_epi32(ch[2], 16), _mm256_set1_epi32(static_cast<int>(0xFF000000U))));
        _mm256_storeu_si256(reinterpret_cast<__m256i *>(base), vpix);
    };
    int i = 0;
    for (; i + 8 <= n; i += 8) {
        step8(i);
    }
    if (i < n) {
        if (n >= 8) {
            // 尾段与前一组重叠（起点前移 8−余数），同一公式重写重叠像素得同值，省去逐像素标量尾；
            // 每个 run 只有一次这样的重写，总量远小于原「逐 run 标量补齐」。
            step8(n - 8);
        } else {
            gradient_linear_scanline_scalar(row, x0, n, sx, py, dx, dy, inv_len_sq, c0, c1, stop0, range);
        }
    }
    return n;
}

/// @brief 按外部 t 序列写 8 像素的 AVX2 实现：颜色口径与 gradient_linear_scanline_avx2 完全相同，
/// 只是 t 由调用方按标量递推给出（分段批量路径必须与标量黄金逐位一致）。
/// @param base 首像素指针（8 像素共 32 字节）。
/// @param lanes 8 个像素的 t 值。
/// @param c0 本段起点色 RGB 三字节指针。
/// @param c1 本段终点色 RGB 三字节指针。
/// @param stop0 本段首色标位置。
/// @param range 本段色标跨度（>0）。
AURORA_AVX2_TARGET AURORA_NOINLINE inline auto gradient_linear_lanes8_avx2(std::uint8_t *base, const float *lanes,
                                                                           const std::uint8_t *c0,
                                                                           const std::uint8_t *c1, float stop0,
                                                                           float range) -> void {
    const __m256 vstop0 = _mm256_set1_ps(stop0);
    const __m256 vrange = _mm256_set1_ps(range);
    const __m256 vzero = _mm256_setzero_ps();
    const __m256 vone = _mm256_set1_ps(1.0F);
    const __m256i vi0 = _mm256_setzero_si256();
    const __m256i vi255 = _mm256_set1_epi32(255);
    __m256 t = _mm256_max_ps(vzero, _mm256_min_ps(vone, _mm256_loadu_ps(lanes)));
    const __m256 frac = _mm256_div_ps(_mm256_sub_ps(t, vstop0), vrange);
    __m256i ch[3];
    for (int c = 0; c < 3; ++c) {
        const __m256 val =
            _mm256_add_ps(_mm256_set1_ps(static_cast<float>(c0[c])),
                          _mm256_mul_ps(_mm256_set1_ps(static_cast<float>(c1[c] - c0[c])), frac));
        __m256i iv = _mm256_cvttps_epi32(val);
        iv = _mm256_max_epi32(iv, vi0);
        iv = _mm256_min_epi32(iv, vi255);
        ch[c] = iv;
    }
    const __m256i vpix = _mm256_or_si256(
        _mm256_or_si256(ch[0], _mm256_slli_epi32(ch[1], 8)),
        _mm256_or_si256(_mm256_slli_epi32(ch[2], 16), _mm256_set1_epi32(static_cast<int>(0xFF000000U))));
    _mm256_storeu_si256(reinterpret_cast<__m256i *>(base), vpix);
}

/// @brief 径向渐变扫描线 AVX2 实现：镜像标量浮点运算序列（_mm256_sqrt_ps），8 像素一组，不读取帧缓冲。
/// @param row 该行 x0 处首字节指针；填充 [x0, x0+n) 共 n 个像素。
/// @param x0 首像素的 x 坐标。
/// @param n  像素个数。
/// @param cx 径向圆心 x 坐标。
/// @param py 逐行预计算的圆心纵向距离平方（(y-cy)^2）。
/// @param inv_r 半径倒数。
/// @param c0 起点色 RGB 三字节指针。
/// @param c1 终点色 RGB 三字节指针。
/// @param stop0 首色标的归一化停止位置。
/// @param range 两色标间跨度（<=0 时插值系数取 0）。
/// @return SIMD 主循环已填充的像素数（8 的整数倍，可为 0）；不足一组的尾部已由内嵌标量调用补齐。
AURORA_AVX2_TARGET AURORA_NOINLINE inline auto gradient_radial_scanline_avx2(std::uint8_t *row, int x0, int n, float cx,
                                                                             float py, float inv_r,
                                                                             const std::uint8_t *c0,
                                                                             const std::uint8_t *c1, float stop0,
                                                                             float range) -> int {
    const __m256 vcx = _mm256_set1_ps(cx);
    const __m256 vpy = _mm256_set1_ps(py);
    const __m256 vinv_r = _mm256_set1_ps(inv_r);
    const __m256 vstop0 = _mm256_set1_ps(stop0);
    const __m256 vrange = _mm256_set1_ps(range);
    const __m256 vzero = _mm256_setzero_ps();
    const __m256 vone = _mm256_set1_ps(1.0F);
    const __m256i vi0 = _mm256_setzero_si256();
    const __m256i vi255 = _mm256_set1_epi32(255);
    const __m256 vc0[3] = {_mm256_set1_ps(static_cast<float>(c0[0])), _mm256_set1_ps(static_cast<float>(c0[1])),
                           _mm256_set1_ps(static_cast<float>(c0[2]))};
    const __m256 vdiff[3] = {_mm256_set1_ps(static_cast<float>(c1[0] - c0[0])),
                             _mm256_set1_ps(static_cast<float>(c1[1] - c0[1])),
                             _mm256_set1_ps(static_cast<float>(c1[2] - c0[2]))};
    // 一组 8 像素只依赖本组首列 x，同一起点重复执行写出的字节相同（见尾部处理）。
    const auto step8 = [&](int i) AURORA_AVX2_TARGET {
        const __m256 vx = _mm256_setr_ps(static_cast<float>(x0 + i), static_cast<float>(x0 + i + 1),
                                         static_cast<float>(x0 + i + 2), static_cast<float>(x0 + i + 3),
                                         static_cast<float>(x0 + i + 4), static_cast<float>(x0 + i + 5),
                                         static_cast<float>(x0 + i + 6), static_cast<float>(x0 + i + 7));
        const __m256 vpx = _mm256_sub_ps(vx, vcx);
        const __m256 vdist = _mm256_sqrt_ps(_mm256_add_ps(_mm256_mul_ps(vpx, vpx), vpy));
        __m256 t = _mm256_mul_ps(vdist, vinv_r);
        t = _mm256_max_ps(vzero, _mm256_min_ps(vone, t));
        const __m256 frac = (range > 0.0F) ? _mm256_div_ps(_mm256_sub_ps(t, vstop0), vrange) : vzero;
        std::uint8_t *base = row + (static_cast<std::size_t>(i) * 4U);
        __m256i ch[3];
        for (int c = 0; c < 3; ++c) {
            const __m256 val = _mm256_add_ps(vc0[c], _mm256_mul_ps(vdiff[c], frac));
            __m256i iv = _mm256_cvttps_epi32(val);
            iv = _mm256_max_epi32(iv, vi0);
            iv = _mm256_min_epi32(iv, vi255);
            ch[c] = iv;
        }
        // 32 位整组装配（小端字节序即 RGBA8）：一次 32 字节存储，替代逐通道回栈再散写字节。
        const __m256i vpix = _mm256_or_si256(
            _mm256_or_si256(ch[0], _mm256_slli_epi32(ch[1], 8)),
            _mm256_or_si256(_mm256_slli_epi32(ch[2], 16), _mm256_set1_epi32(static_cast<int>(0xFF000000U))));
        _mm256_storeu_si256(reinterpret_cast<__m256i *>(base), vpix);
    };
    int i = 0;
    for (; i + 8 <= n; i += 8) {
        step8(i);
    }
    if (i < n) {
        if (n >= 8) {
            // 尾段与前一组重叠，同一公式重写重叠像素得同值（见 linear 版的同款处理）。
            step8(n - 8);
        } else {
            gradient_radial_scanline_scalar(row, x0, n, cx, py, inv_r, c0, c1, stop0, range);
        }
    }
    return n;
}

#endif  // AURORA_SIMD_X86 (AVX2 implementations)
#endif  // GNUC/Clang

// ---------------- 缩放图像双线性采样（draw_image 缩放路径）----------------
// 与 Painter::draw_image 缩放内层逐位一致的关键：权重顺序（itx*ity / tx*ity / itx*ty / tx*ty）、
// 四邻域按 (((t0+t1)+t2)+t3) 左结合求和、每通道归一除法 v/pa（不做倒数乘）、cvtt 向零截断、
// alpha 归一查同一张表。SIMD 仅并行这些运算，采样结果与标量黄金逐字节相同；
// 最终合成（set_pixel 的裁剪/全局透明度/gamma 混合）仍由调用方逐像素执行。
/// @brief 缩放图像双线性采样行的标量黄金参考（逐列镜像生产标量内层公式）。
/// @param out 输出采样数组，容量至少 n。
/// @param row0 源图第 iy 行首字节指针（RGBA8）。
/// @param row1 源图第 iy+1 行首字节指针（RGBA8）。
/// @param ci0 列映射的源列左下标数组（已钳制到图宽内）。
/// @param ci1 列映射的源列右下标数组（已钳制到图宽内）。
/// @param ctx 列映射的列内插值权重数组。
/// @param n 采样列数。
/// @param ity y 方向上侧权重（1 - ty）。
/// @param ty y 方向下侧权重。
/// @param alpha_norm 8 位 alpha 归一化浮点表（256 项）。
inline auto image_bilinear_row_scalar(ImageSample *out, const std::uint8_t *row0, const std::uint8_t *row1,
                                      const int *ci0, const int *ci1, const float *ctx, int n, float ity, float ty,
                                      const float *alpha_norm) -> void {
    for (int k = 0; k < n; ++k) {
        const float tx = ctx[k];
        const float itx = 1.0F - tx;
        const std::uint8_t *p00 = row0 + (static_cast<std::size_t>(ci0[k]) * 4U);
        const std::uint8_t *p10 = row0 + (static_cast<std::size_t>(ci1[k]) * 4U);
        const std::uint8_t *p01 = row1 + (static_cast<std::size_t>(ci0[k]) * 4U);
        const std::uint8_t *p11 = row1 + (static_cast<std::size_t>(ci1[k]) * 4U);
        const float a00 = alpha_norm[p00[3]];
        const float a10 = alpha_norm[p10[3]];
        const float a01 = alpha_norm[p01[3]];
        const float a11 = alpha_norm[p11[3]];
        const float w00 = itx * ity;
        const float w10 = tx * ity;
        const float w01 = itx * ty;
        const float w11 = tx * ty;
        const float pa = (a00 * w00) + (a10 * w10) + (a01 * w01) + (a11 * w11);
        ImageSample &s = out[k];
        s.pa = pa;
        if (!(pa > 1e-6F)) {
            // 全透明：生产路径不查色、不除法，只把目标 alpha 抬到 255（RGB 保持不变）。
            s.rgba[0] = 0;
            s.rgba[1] = 0;
            s.rgba[2] = 0;
            s.rgba[3] = 0;
            continue;
        }
        for (int c = 0; c < 3; ++c) {
            const float v =
                ((p00[c] * a00) * w00) + ((p10[c] * a10) * w10) + ((p01[c] * a01) * w01) + ((p11[c] * a11) * w11);
            s.rgba[c] = static_cast<std::uint8_t>(v / pa);
        }
        s.rgba[3] = pa >= 1.0F ? 0xFF : static_cast<std::uint8_t>(pa * 255.0F);
    }
}

#ifdef AURORA_SIMD_X86
/// @brief 缩放图像双线性采样行的 SSE2 实现（4 列一组）：逐位镜像标量黄金的运算序列。
/// 每通道的四邻域加权按 (((t0+t1)+t2)+t3) 左结合、除以 pa 用 _mm_div_ps（不做倒数乘），
/// 截断用 cvtt；全透明列（pa <= 1e-6F）的四个通道字节置 0，与标量黄金一致。
/// @param out 输出采样数组，容量至少 n。
/// @param row0 源图第 iy 行首字节指针（RGBA8）。
/// @param row1 源图第 iy+1 行首字节指针（RGBA8）。
/// @param ci0 列映射的源列左下标数组（已钳制到图宽内）。
/// @param ci1 列映射的源列右下标数组（已钳制到图宽内）。
/// @param ctx 列映射的列内插值权重数组。
/// @param n 采样列数。
/// @param ity y 方向上侧权重（1 - ty）。
/// @param ty y 方向下侧权重。
/// @param alpha_norm 8 位 alpha 归一化浮点表（256 项）。
/// @return SSE2 已填充的列数（4 的整数倍，可为 0）；不足一组的尾部由调用方以标量黄金补齐。
inline AURORA_SSE41_TARGET AURORA_NOINLINE auto image_bilinear_row_sse2(ImageSample *out, const std::uint8_t *row0,
                                                                        const std::uint8_t *row1, const int *ci0,
                                                                        const int *ci1, const float *ctx, int n,
                                                                        float ity, float ty, const float *alpha_norm)
    -> int {
    const __m128 vity = _mm_set1_ps(ity);
    const __m128 vty = _mm_set1_ps(ty);
    const __m128 vone = _mm_set1_ps(1.0F);
    const __m128 veps = _mm_set1_ps(1e-6F);
    const __m128 v255 = _mm_set1_ps(255.0F);
    const __m128i v255i = _mm_set1_epi32(255);

    int i = 0;
    for (; i + 4 <= n; i += 4) {
        const int c0[4] = {ci0[i], ci0[i + 1], ci0[i + 2], ci0[i + 3]};
        const int c1[4] = {ci1[i], ci1[i + 1], ci1[i + 2], ci1[i + 3]};
        const __m128 vtx = _mm_setr_ps(ctx[i], ctx[i + 1], ctx[i + 2], ctx[i + 3]);
        const __m128 vitx = _mm_sub_ps(vone, vtx);
        const __m128 w00 = _mm_mul_ps(vitx, vity);
        const __m128 w10 = _mm_mul_ps(vtx, vity);
        const __m128 w01 = _mm_mul_ps(vitx, vty);
        const __m128 w11 = _mm_mul_ps(vtx, vty);
        const std::uint8_t *p00[4] = {
            row0 + (static_cast<std::size_t>(c0[0]) * 4U), row0 + (static_cast<std::size_t>(c0[1]) * 4U),
            row0 + (static_cast<std::size_t>(c0[2]) * 4U), row0 + (static_cast<std::size_t>(c0[3]) * 4U)};
        const std::uint8_t *p10[4] = {
            row0 + (static_cast<std::size_t>(c1[0]) * 4U), row0 + (static_cast<std::size_t>(c1[1]) * 4U),
            row0 + (static_cast<std::size_t>(c1[2]) * 4U), row0 + (static_cast<std::size_t>(c1[3]) * 4U)};
        const std::uint8_t *p01[4] = {
            row1 + (static_cast<std::size_t>(c0[0]) * 4U), row1 + (static_cast<std::size_t>(c0[1]) * 4U),
            row1 + (static_cast<std::size_t>(c0[2]) * 4U), row1 + (static_cast<std::size_t>(c0[3]) * 4U)};
        const std::uint8_t *p11[4] = {
            row1 + (static_cast<std::size_t>(c1[0]) * 4U), row1 + (static_cast<std::size_t>(c1[1]) * 4U),
            row1 + (static_cast<std::size_t>(c1[2]) * 4U), row1 + (static_cast<std::size_t>(c1[3]) * 4U)};
        const __m128 a00 =
            _mm_setr_ps(alpha_norm[p00[0][3]], alpha_norm[p00[1][3]], alpha_norm[p00[2][3]], alpha_norm[p00[3][3]]);
        const __m128 a10 =
            _mm_setr_ps(alpha_norm[p10[0][3]], alpha_norm[p10[1][3]], alpha_norm[p10[2][3]], alpha_norm[p10[3][3]]);
        const __m128 a01 =
            _mm_setr_ps(alpha_norm[p01[0][3]], alpha_norm[p01[1][3]], alpha_norm[p01[2][3]], alpha_norm[p01[3][3]]);
        const __m128 a11 =
            _mm_setr_ps(alpha_norm[p11[0][3]], alpha_norm[p11[1][3]], alpha_norm[p11[2][3]], alpha_norm[p11[3][3]]);
        const __m128 pa =
            _mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(a00, w00), _mm_mul_ps(a10, w10)), _mm_mul_ps(a01, w01)),
                       _mm_mul_ps(a11, w11));
        const __m128i keep = _mm_castps_si128(_mm_cmpgt_ps(pa, veps));
        // 分母在保留下限处截断：只影响已被 keep 掩掉的透明列，避免 0 除触发浮点异常。
        const __m128 vden = _mm_max_ps(pa, veps);
        for (int c = 0; c < 3; ++c) {
            const __m128 c00 = _mm_setr_ps(static_cast<float>(p00[0][c]), static_cast<float>(p00[1][c]),
                                           static_cast<float>(p00[2][c]), static_cast<float>(p00[3][c]));
            const __m128 c10 = _mm_setr_ps(static_cast<float>(p10[0][c]), static_cast<float>(p10[1][c]),
                                           static_cast<float>(p10[2][c]), static_cast<float>(p10[3][c]));
            const __m128 c01 = _mm_setr_ps(static_cast<float>(p01[0][c]), static_cast<float>(p01[1][c]),
                                           static_cast<float>(p01[2][c]), static_cast<float>(p01[3][c]));
            const __m128 c11 = _mm_setr_ps(static_cast<float>(p11[0][c]), static_cast<float>(p11[1][c]),
                                           static_cast<float>(p11[2][c]), static_cast<float>(p11[3][c]));
            const __m128 v = _mm_add_ps(
                _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_mul_ps(c00, a00), w00), _mm_mul_ps(_mm_mul_ps(c10, a10), w10)),
                           _mm_mul_ps(_mm_mul_ps(c01, a01), w01)),
                _mm_mul_ps(_mm_mul_ps(c11, a11), w11));
            __m128i iv = _mm_cvttps_epi32(_mm_div_ps(v, vden));
            iv = _mm_and_si128(iv, keep);
            alignas(16) int tmp[4];
            _mm_storeu_si128(reinterpret_cast<__m128i *>(tmp), iv);
            for (int k = 0; k < 4; ++k) {
                out[i + k].rgba[c] = static_cast<std::uint8_t>(tmp[k]);
            }
        }
        __m128i at = _mm_cvttps_epi32(_mm_mul_ps(pa, v255));
        const __m128i ge = _mm_castps_si128(_mm_cmpge_ps(pa, vone));
        __m128i av = _mm_or_si128(_mm_and_si128(ge, v255i), _mm_andnot_si128(ge, at));
        av = _mm_and_si128(av, keep);
        alignas(16) int atmp[4];
        _mm_storeu_si128(reinterpret_cast<__m128i *>(atmp), av);
        alignas(16) float ptmp[4];
        _mm_storeu_ps(ptmp, pa);
        for (int k = 0; k < 4; ++k) {
            out[i + k].rgba[3] = static_cast<std::uint8_t>(atmp[k]);
            out[i + k].pa = ptmp[k];
        }
    }
    return i;
}
#endif  // AURORA_SIMD_X86 (image bilinear SSE2)

#if defined(AURORA_COMPILER_GCC) || defined(AURORA_COMPILER_CLANG) || defined(AURORA_COMPILER_MSVC) || \
    defined(AURORA_COMPILER_CLANG_CL)
#ifdef AURORA_SIMD_X86
/// @brief 缩放图像双线性采样行的 AVX2 实现（8 列一组）：与 SSE2 版同构，逐位镜像标量黄金。
/// @param out 输出采样数组，容量至少 n。
/// @param row0 源图第 iy 行首字节指针（RGBA8）。
/// @param row1 源图第 iy+1 行首字节指针（RGBA8）。
/// @param ci0 列映射的源列左下标数组（已钳制到图宽内）。
/// @param ci1 列映射的源列右下标数组（已钳制到图宽内）。
/// @param ctx 列映射的列内插值权重数组。
/// @param n 采样列数。
/// @param ity y 方向上侧权重（1 - ty）。
/// @param ty y 方向下侧权重。
/// @param alpha_norm 8 位 alpha 归一化浮点表（256 项）。
/// @return AVX2 已填充的列数（8 的整数倍，可为 0）；不足一组的尾部由调用方以标量黄金补齐。
AURORA_AVX2_TARGET AURORA_NOINLINE inline auto image_bilinear_row_avx2(ImageSample *out, const std::uint8_t *row0,
                                                                       const std::uint8_t *row1, const int *ci0,
                                                                       const int *ci1, const float *ctx, int n,
                                                                       float ity, float ty, const float *alpha_norm)
    -> int {
    const __m256 vity = _mm256_set1_ps(ity);
    const __m256 vty = _mm256_set1_ps(ty);
    const __m256 vone = _mm256_set1_ps(1.0F);
    const __m256 veps = _mm256_set1_ps(1e-6F);
    const __m256 v255 = _mm256_set1_ps(255.0F);
    const __m256i v255i = _mm256_set1_epi32(255);

    int i = 0;
    for (; i + 8 <= n; i += 8) {
        const int c0[8] = {ci0[i], ci0[i + 1], ci0[i + 2], ci0[i + 3], ci0[i + 4], ci0[i + 5], ci0[i + 6], ci0[i + 7]};
        const int c1[8] = {ci1[i], ci1[i + 1], ci1[i + 2], ci1[i + 3], ci1[i + 4], ci1[i + 5], ci1[i + 6], ci1[i + 7]};
        const __m256 vtx =
            _mm256_setr_ps(ctx[i], ctx[i + 1], ctx[i + 2], ctx[i + 3], ctx[i + 4], ctx[i + 5], ctx[i + 6], ctx[i + 7]);
        const __m256 vitx = _mm256_sub_ps(vone, vtx);
        const __m256 w00 = _mm256_mul_ps(vitx, vity);
        const __m256 w10 = _mm256_mul_ps(vtx, vity);
        const __m256 w01 = _mm256_mul_ps(vitx, vty);
        const __m256 w11 = _mm256_mul_ps(vtx, vty);
        const std::uint8_t *p00[8] = {
            row0 + (static_cast<std::size_t>(c0[0]) * 4U), row0 + (static_cast<std::size_t>(c0[1]) * 4U),
            row0 + (static_cast<std::size_t>(c0[2]) * 4U), row0 + (static_cast<std::size_t>(c0[3]) * 4U),
            row0 + (static_cast<std::size_t>(c0[4]) * 4U), row0 + (static_cast<std::size_t>(c0[5]) * 4U),
            row0 + (static_cast<std::size_t>(c0[6]) * 4U), row0 + (static_cast<std::size_t>(c0[7]) * 4U)};
        const std::uint8_t *p10[8] = {
            row0 + (static_cast<std::size_t>(c1[0]) * 4U), row0 + (static_cast<std::size_t>(c1[1]) * 4U),
            row0 + (static_cast<std::size_t>(c1[2]) * 4U), row0 + (static_cast<std::size_t>(c1[3]) * 4U),
            row0 + (static_cast<std::size_t>(c1[4]) * 4U), row0 + (static_cast<std::size_t>(c1[5]) * 4U),
            row0 + (static_cast<std::size_t>(c1[6]) * 4U), row0 + (static_cast<std::size_t>(c1[7]) * 4U)};
        const std::uint8_t *p01[8] = {
            row1 + (static_cast<std::size_t>(c0[0]) * 4U), row1 + (static_cast<std::size_t>(c0[1]) * 4U),
            row1 + (static_cast<std::size_t>(c0[2]) * 4U), row1 + (static_cast<std::size_t>(c0[3]) * 4U),
            row1 + (static_cast<std::size_t>(c0[4]) * 4U), row1 + (static_cast<std::size_t>(c0[5]) * 4U),
            row1 + (static_cast<std::size_t>(c0[6]) * 4U), row1 + (static_cast<std::size_t>(c0[7]) * 4U)};
        const std::uint8_t *p11[8] = {
            row1 + (static_cast<std::size_t>(c1[0]) * 4U), row1 + (static_cast<std::size_t>(c1[1]) * 4U),
            row1 + (static_cast<std::size_t>(c1[2]) * 4U), row1 + (static_cast<std::size_t>(c1[3]) * 4U),
            row1 + (static_cast<std::size_t>(c1[4]) * 4U), row1 + (static_cast<std::size_t>(c1[5]) * 4U),
            row1 + (static_cast<std::size_t>(c1[6]) * 4U), row1 + (static_cast<std::size_t>(c1[7]) * 4U)};
        const __m256 a00 =
            _mm256_setr_ps(alpha_norm[p00[0][3]], alpha_norm[p00[1][3]], alpha_norm[p00[2][3]], alpha_norm[p00[3][3]],
                           alpha_norm[p00[4][3]], alpha_norm[p00[5][3]], alpha_norm[p00[6][3]], alpha_norm[p00[7][3]]);
        const __m256 a10 =
            _mm256_setr_ps(alpha_norm[p10[0][3]], alpha_norm[p10[1][3]], alpha_norm[p10[2][3]], alpha_norm[p10[3][3]],
                           alpha_norm[p10[4][3]], alpha_norm[p10[5][3]], alpha_norm[p10[6][3]], alpha_norm[p10[7][3]]);
        const __m256 a01 =
            _mm256_setr_ps(alpha_norm[p01[0][3]], alpha_norm[p01[1][3]], alpha_norm[p01[2][3]], alpha_norm[p01[3][3]],
                           alpha_norm[p01[4][3]], alpha_norm[p01[5][3]], alpha_norm[p01[6][3]], alpha_norm[p01[7][3]]);
        const __m256 a11 =
            _mm256_setr_ps(alpha_norm[p11[0][3]], alpha_norm[p11[1][3]], alpha_norm[p11[2][3]], alpha_norm[p11[3][3]],
                           alpha_norm[p11[4][3]], alpha_norm[p11[5][3]], alpha_norm[p11[6][3]], alpha_norm[p11[7][3]]);
        const __m256 pa = _mm256_add_ps(
            _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(a00, w00), _mm256_mul_ps(a10, w10)), _mm256_mul_ps(a01, w01)),
            _mm256_mul_ps(a11, w11));
        const __m256i keep = _mm256_castps_si256(_mm256_cmp_ps(pa, veps, _CMP_GT_OQ));
        const __m256 vden = _mm256_max_ps(pa, veps);
        for (int c = 0; c < 3; ++c) {
            const __m256 c00 = _mm256_setr_ps(static_cast<float>(p00[0][c]), static_cast<float>(p00[1][c]),
                                              static_cast<float>(p00[2][c]), static_cast<float>(p00[3][c]),
                                              static_cast<float>(p00[4][c]), static_cast<float>(p00[5][c]),
                                              static_cast<float>(p00[6][c]), static_cast<float>(p00[7][c]));
            const __m256 c10 = _mm256_setr_ps(static_cast<float>(p10[0][c]), static_cast<float>(p10[1][c]),
                                              static_cast<float>(p10[2][c]), static_cast<float>(p10[3][c]),
                                              static_cast<float>(p10[4][c]), static_cast<float>(p10[5][c]),
                                              static_cast<float>(p10[6][c]), static_cast<float>(p10[7][c]));
            const __m256 c01 = _mm256_setr_ps(static_cast<float>(p01[0][c]), static_cast<float>(p01[1][c]),
                                              static_cast<float>(p01[2][c]), static_cast<float>(p01[3][c]),
                                              static_cast<float>(p01[4][c]), static_cast<float>(p01[5][c]),
                                              static_cast<float>(p01[6][c]), static_cast<float>(p01[7][c]));
            const __m256 c11 = _mm256_setr_ps(static_cast<float>(p11[0][c]), static_cast<float>(p11[1][c]),
                                              static_cast<float>(p11[2][c]), static_cast<float>(p11[3][c]),
                                              static_cast<float>(p11[4][c]), static_cast<float>(p11[5][c]),
                                              static_cast<float>(p11[6][c]), static_cast<float>(p11[7][c]));
            const __m256 v = _mm256_add_ps(_mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(c00, a00), w00),
                                                                       _mm256_mul_ps(_mm256_mul_ps(c10, a10), w10)),
                                                         _mm256_mul_ps(_mm256_mul_ps(c01, a01), w01)),
                                           _mm256_mul_ps(_mm256_mul_ps(c11, a11), w11));
            __m256i iv = _mm256_cvttps_epi32(_mm256_div_ps(v, vden));
            iv = _mm256_and_si256(iv, keep);
            alignas(32) int tmp[8];
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(tmp), iv);
            for (int k = 0; k < 8; ++k) {
                out[i + k].rgba[c] = static_cast<std::uint8_t>(tmp[k]);
            }
        }
        __m256i at = _mm256_cvttps_epi32(_mm256_mul_ps(pa, v255));
        const __m256i ge = _mm256_castps_si256(_mm256_cmp_ps(pa, vone, _CMP_GE_OQ));
        __m256i av = _mm256_or_si256(_mm256_and_si256(ge, v255i), _mm256_andnot_si256(ge, at));
        av = _mm256_and_si256(av, keep);
        alignas(32) int atmp[8];
        _mm256_storeu_si256(reinterpret_cast<__m256i *>(atmp), av);
        alignas(32) float ptmp[8];
        _mm256_storeu_ps(ptmp, pa);
        for (int k = 0; k < 8; ++k) {
            out[i + k].rgba[3] = static_cast<std::uint8_t>(atmp[k]);
            out[i + k].pa = ptmp[k];
        }
    }
    return i;
}
#endif  // AURORA_SIMD_X86 (image bilinear AVX2)
#endif  // GNUC/Clang

/// @brief 缩放图像双线性采样行的分发入口：列数 < 8 时整行走标量黄金，其余按 g_simd_level 择档，
/// SIMD 返回的整数倍前缀之外由标量黄金补齐（与标量黄金逐字节一致）。
/// @param out 输出采样数组，容量至少 n。
/// @param row0 源图第 iy 行首字节指针（RGBA8）。
/// @param row1 源图第 iy+1 行首字节指针（RGBA8）。
/// @param ci0 列映射的源列左下标数组。
/// @param ci1 列映射的源列右下标数组。
/// @param ctx 列映射的列内插值权重数组。
/// @param n 采样列数。
/// @param ity y 方向上侧权重（1 - ty）。
/// @param ty y 方向下侧权重。
/// @param alpha_norm 8 位 alpha 归一化浮点表（256 项）。
inline auto image_bilinear_row(ImageSample *out, const std::uint8_t *row0, const std::uint8_t *row1, const int *ci0,
                               const int *ci1, const float *ctx, int n, float ity, float ty, const float *alpha_norm)
    -> void {
    if (n <= 0) {
        return;  // 0 尺寸退化：不触碰任何指针
    }
    ensure_simd_init();
    int done = 0;
#ifdef AURORA_SIMD_X86
    if (n >= 8) {
        switch (g_simd_level) {
            case SimdLevel::AVX2:
                done = image_bilinear_row_avx2(out, row0, row1, ci0, ci1, ctx, n, ity, ty, alpha_norm);
                break;
            case SimdLevel::SSE2:
                done = image_bilinear_row_sse2(out, row0, row1, ci0, ci1, ctx, n, ity, ty, alpha_norm);
                break;
            default:
                break;
        }
    }
#endif
    if (done < n) {
        image_bilinear_row_scalar(out + done, row0, row1, ci0 + done, ci1 + done, ctx + done, n - done, ity, ty,
                                  alpha_norm);
    }
}

// ---------------- 整数 box blur SIMD 双实现（blur_region 栅格原语）----------------
// 分离式两遍整数 box blur，逐位一致镜像 blur_region_scalar。
// 关键事实：窗口计数 n = 2r+1 恒定（k 循环恒跑 2r+1 次，clamp 仅改变采样源、不改计数）；
// 结果 = acc[c] / n（正整数截断）。SIMD 路径改用滑动窗口
//   S(x) = S(x-1) + src[clamp(x+r)] - src[clamp(x-1-r)]
// 整数加法结合律保证与标量全窗求和逐位一致；最终 /n 用标量整数除法，杜绝浮点误差。
// 累加器为每通道 4 路 int32（水平/垂直遍 stride 不同，故 src/dst 步长独立传入）。

#ifdef AURORA_SIMD_X86
/// @brief 装载单个 RGBA 像素为 4 路 int32 向量，供 blur 滑动窗口的加/减更新使用。
/// @param p 指向 4 字节像素数据。
/// @return __m128i：R/G/B/A 各占一路 int32（cvtepu8 按字节解包零扩展，与端序无关）。
inline AURORA_SSE41_TARGET auto blur_load4(const std::uint8_t *p) -> __m128i {
    // 4 字节 RGBA → 4 路 int32（每通道一路）；cvtepu8 按字节解包，与端序无关。
    return _mm_cvtepu8_epi32(_mm_cvtsi32_si128(*reinterpret_cast<const int *>(p)));
}

/// @brief 4 路 int32 累加器「除以运行时常量」的精确魔数乘移实现：q = (acc * magic) >> 32，w位一致于 acc/n。
/// magic = floor(2^32/n)+1，对 0 ≤ acc ≤ 255·n 且 n ≤ 4096 逐值等于 acc/n（正整数截断）；调用方保证窗口计数
/// 在该上界内同式预计算 magic。x86 仅有偶数路的 32×32→64 无符号乘，故偶数路、奇数路各乘一次再交错回 q0..q3。
/// @param a 4 路 int32 累加值（每通道一路，均非负且 < 2^18）。
/// @param magic 广播到 4 路的魔数 floor(2^32/n)+1。
/// @return 4 路 int32 商（每通道 acc/n，与标量整除逐位一致）。
inline AURORA_SSE41_TARGET auto blur_div4_sse2(__m128i a, __m128i magic) -> __m128i {
    const __m128i ev = _mm_mul_epu32(a, magic);                     // 偶数路 0、2 的 64 位积
    const __m128i od = _mm_mul_epu32(_mm_srli_epi64(a, 32), magic);  // 奇数路 1、3 的 64 位积
    const __m128i q_ev = _mm_srli_epi64(ev, 32);                     // [q0,0,q2,0]
    const __m128i q_od = _mm_srli_epi64(od, 32);                     // [q1,0,q3,0]
    const __m128i lo = _mm_unpacklo_epi32(q_ev, q_od);               // [q0,q1,0,0]
    const __m128i hi = _mm_unpackhi_epi32(q_ev, q_od);               // [q2,q3,0,0]
    return _mm_unpacklo_epi64(lo, hi);                               // [q0,q1,q2,q3]
}

/// @brief 发射单个像素：把 4 路 int32 累加值做精确魔数除法并装配为 4 字节直写（水平遍用）。
/// @param d 目标像素首字节指针。
/// @param acc 4 路 int32 累加值（R/G/B/A 各一路）。
/// @param magic 广播到 4 路的魔数 floor(2^32/(2r+1))+1。
inline AURORA_SSE41_TARGET auto blur_emit4_sse2(std::uint8_t *d, __m128i acc, __m128i magic) -> void {
    const __m128i q = blur_div4_sse2(acc, magic);
    const __m128i w = _mm_packus_epi32(q, q);
    const __m128i b = _mm_packus_epi16(w, w);
    *reinterpret_cast<std::uint32_t *>(d) = static_cast<std::uint32_t>(_mm_cvtsi128_si32(b));
}

/// @brief 水平遍整行整数 box blur 的 SSE2 实现：边界逐像素 + 内区按 4 像素块前缀和向量化。
/// 与标量全窗求和逐位一致（整数加法结合律）：滑窗递推 `acc[x]=acc[x-1]+src[clamp(x+r)]−src[clamp(x-1-r)]`
/// 在内区等价于「上一块 acc + 块内差值前缀和」，除法仍走精确魔数乘移。
/// 左边界 `x<r+1`、右边界 `x≥n−r` 采样需 clamp，保持逐像素；内区 `[r+1,n−r)` 双索引在界内，一次装载 4 像素。
/// @param dst 输出行首像素指针（就地写入 n 个像素）。
/// @param src 输入行首像素指针（n 个像素紧邻）。
/// @param n  行内像素个数。
/// @param r  窗口半径；计数 n_win = 2r+1 恒定，clamp 仅改变采样源不改计数。
/// @param magic_bits 窗口计数 2r+1 对应的魔数 floor(2^32/(2r+1))+1。
inline AURORA_SSE41_TARGET AURORA_NOINLINE auto box_blur_row_sse2(std::uint8_t *dst, const std::uint8_t *src, int n,
                                                                 int r, std::uint32_t magic_bits) -> void {
    const __m128i magic = _mm_set1_epi32(static_cast<int>(magic_bits));
    alignas(16) int seed[4] = {0, 0, 0, 0};
    for (int k = -r; k <= r; ++k) {
        const int idx = std::clamp(k, 0, n - 1);
        const std::uint8_t *p = src + (static_cast<std::size_t>(idx) * 4);
        seed[0] += p[0];
        seed[1] += p[1];
        seed[2] += p[2];
        seed[3] += p[3];
    }
    __m128i acc = _mm_loadu_si128(reinterpret_cast<__m128i *>(seed));
    blur_emit4_sse2(dst, acc, magic);  // x = 0
    const int left_end = std::min(n, r + 1);         // [1, left_end)：左界需 clamp
    int x = 1;
    for (; x < left_end; ++x) {
        const int ridx = std::clamp(x + r, 0, n - 1);
        const int lidx = std::clamp(x - 1 - r, 0, n - 1);
        acc = _mm_sub_epi32(acc, blur_load4(src + (static_cast<std::size_t>(lidx) * 4)));
        acc = _mm_add_epi32(acc, blur_load4(src + (static_cast<std::size_t>(ridx) * 4)));
        blur_emit4_sse2(dst + (static_cast<std::size_t>(x) * 4), acc, magic);
    }
    const int right_begin = std::max(left_end, n - r);  // [left_end, right_begin)：双索引在界内，块前缀和
    for (; x + 4 <= right_begin; x += 4) {
        const __m128i ba =
            _mm_loadu_si128(reinterpret_cast<const __m128i *>(src + (static_cast<std::size_t>(x + r) * 4)));
        const __m128i bs =
            _mm_loadu_si128(reinterpret_cast<const __m128i *>(src + (static_cast<std::size_t>(x - 1 - r) * 4)));
        const __m128i d0 = _mm_sub_epi32(_mm_cvtepu8_epi32(ba), _mm_cvtepu8_epi32(bs));
        const __m128i d1 =
            _mm_sub_epi32(_mm_cvtepu8_epi32(_mm_srli_si128(ba, 4)), _mm_cvtepu8_epi32(_mm_srli_si128(bs, 4)));
        const __m128i d2 =
            _mm_sub_epi32(_mm_cvtepu8_epi32(_mm_srli_si128(ba, 8)), _mm_cvtepu8_epi32(_mm_srli_si128(bs, 8)));
        const __m128i d3 =
            _mm_sub_epi32(_mm_cvtepu8_epi32(_mm_srli_si128(ba, 12)), _mm_cvtepu8_epi32(_mm_srli_si128(bs, 12)));
        const __m128i p0 = _mm_add_epi32(acc, d0);
        const __m128i p1 = _mm_add_epi32(p0, d1);
        const __m128i p2 = _mm_add_epi32(p1, d2);
        const __m128i p3 = _mm_add_epi32(p2, d3);
        const __m128i w0 = _mm_packus_epi32(blur_div4_sse2(p0, magic), blur_div4_sse2(p1, magic));
        const __m128i w1 = _mm_packus_epi32(blur_div4_sse2(p2, magic), blur_div4_sse2(p3, magic));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + (static_cast<std::size_t>(x) * 4)), _mm_packus_epi16(w0, w1));
        acc = p3;
    }
    for (; x < right_begin; ++x) {  // 块尾（<4 像素），双索引仍在界内
        acc = _mm_sub_epi32(acc, blur_load4(src + (static_cast<std::size_t>(x - 1 - r) * 4)));
        acc = _mm_add_epi32(acc, blur_load4(src + (static_cast<std::size_t>(x + r) * 4)));
        blur_emit4_sse2(dst + (static_cast<std::size_t>(x) * 4), acc, magic);
    }
    for (; x < n; ++x) {  // 右界需 clamp
        const int ridx = std::clamp(x + r, 0, n - 1);
        const int lidx = std::clamp(x - 1 - r, 0, n - 1);
        acc = _mm_sub_epi32(acc, blur_load4(src + (static_cast<std::size_t>(lidx) * 4)));
        acc = _mm_add_epi32(acc, blur_load4(src + (static_cast<std::size_t>(ridx) * 4)));
        blur_emit4_sse2(dst + (static_cast<std::size_t>(x) * 4), acc, magic);
    }
}

/// @brief 整数 box blur 垂直遍的行主序实现：维护一行 int32 累加器，按行序读写 tmp 与帧缓冲。
/// 与列优先 `box_blur_line_sse2`（外层 x、内层跨行走）逐位一致——逐通道窗口和只是整数加法的重排，
/// 除以 n 仍走精确魔数乘移；区别仅在访存顺序，消除大区域列步长的缓存抖动。
/// 种子为 `acc = Σ_{k=-r..r} tmp[clamp(k,0,rh-1)]` 的整行逐元素和，之后每行 `acc += 下行 − 上行` 跨 x 并行。
/// @param out 帧缓冲区域首行首像素指针（元素 x0，第 y0 行起）。
/// @param out_row_stride 帧缓冲行步长（字节 = full_width*4）。
/// @param tmp 中间缓冲首行首字节指针（行宽 rw*4）。
/// @param tmp_row_stride 中间缓冲行步长（字节 = rw*4）。
/// @param rw 区域宽（像素）。
/// @param rh 区域高（像素）。
/// @param r  窗口半径；计数 n = 2r+1 恒定，clamp 到 [0, rh-1] 只改采样源不改计数。
/// @param magic_bits 窗口计数 2r+1 对应的魔数 floor(2^32/(2r+1))+1（标量传入，向量在此就地构造）。
inline AURORA_SSE41_TARGET AURORA_NOINLINE auto blur_vertical_rowmajor_sse2(std::uint8_t *out, int out_row_stride,
                                                                             const std::uint8_t *tmp,
                                                                             int tmp_row_stride, int rw, int rh, int r,
                                                                             std::uint32_t magic_bits) -> void {
    const __m128i magic = _mm_set1_epi32(static_cast<int>(magic_bits));
    const int rowch = rw * 4;
    std::vector<int> acc(static_cast<std::size_t>(rowch), 0);
    int *a = acc.data();
    // 种子：整行逐元素累加 clamp 后的行（18 通道 / 16 块 + 4 通道尾块）。
    for (int k = -r; k <= r; ++k) {
        const std::uint8_t *row = tmp + (static_cast<std::size_t>(std::clamp(k, 0, rh - 1)) * tmp_row_stride);
        int i = 0;
        for (; i + 16 <= rowch; i += 16) {
            const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i *>(row + i));
            const __m128i v0 = _mm_cvtepu8_epi32(b);
            const __m128i v1 = _mm_cvtepu8_epi32(_mm_srli_si128(b, 4));
            const __m128i v2 = _mm_cvtepu8_epi32(_mm_srli_si128(b, 8));
            const __m128i v3 = _mm_cvtepu8_epi32(_mm_srli_si128(b, 12));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(a + i),
                             _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i)), v0));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(a + i + 4),
                             _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i + 4)), v1));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(a + i + 8),
                             _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i + 8)), v2));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(a + i + 12),
                             _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i + 12)), v3));
        }
        for (; i + 4 <= rowch; i += 4) {
            const __m128i v = blur_load4(row + i);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(a + i),
                             _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i)), v));
        }
    }
    // 逐行滑动并写出：acc += 下行 − 上行；随后整行魔数除法 + packus 直写。
    for (int y = 0; y < rh; ++y) {
        if (y > 0) {
            const std::uint8_t *arow = tmp + (static_cast<std::size_t>(std::clamp(y + r, 0, rh - 1)) * tmp_row_stride);
            const std::uint8_t *srow =
                tmp + (static_cast<std::size_t>(std::clamp(y - 1 - r, 0, rh - 1)) * tmp_row_stride);
            int i = 0;
            for (; i + 16 <= rowch; i += 16) {
                const __m128i ba = _mm_loadu_si128(reinterpret_cast<const __m128i *>(arow + i));
                const __m128i bs = _mm_loadu_si128(reinterpret_cast<const __m128i *>(srow + i));
                const __m128i d0 = _mm_sub_epi32(_mm_cvtepu8_epi32(ba), _mm_cvtepu8_epi32(bs));
                const __m128i d1 = _mm_sub_epi32(_mm_cvtepu8_epi32(_mm_srli_si128(ba, 4)),
                                                 _mm_cvtepu8_epi32(_mm_srli_si128(bs, 4)));
                const __m128i d2 = _mm_sub_epi32(_mm_cvtepu8_epi32(_mm_srli_si128(ba, 8)),
                                                 _mm_cvtepu8_epi32(_mm_srli_si128(bs, 8)));
                const __m128i d3 = _mm_sub_epi32(_mm_cvtepu8_epi32(_mm_srli_si128(ba, 12)),
                                                 _mm_cvtepu8_epi32(_mm_srli_si128(bs, 12)));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(a + i),
                                 _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i)), d0));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(a + i + 4),
                                 _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i + 4)), d1));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(a + i + 8),
                                 _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i + 8)), d2));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(a + i + 12),
                                 _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i + 12)), d3));
            }
            for (; i + 4 <= rowch; i += 4) {
                const __m128i d = _mm_sub_epi32(blur_load4(arow + i), blur_load4(srow + i));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(a + i),
                                 _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i)), d));
            }
        }
        std::uint8_t *orow = out + (static_cast<std::size_t>(y) * out_row_stride);
        int i = 0;
        for (; i + 16 <= rowch; i += 16) {
            const __m128i q0 = blur_div4_sse2(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i)), magic);
            const __m128i q1 = blur_div4_sse2(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i + 4)), magic);
            const __m128i q2 = blur_div4_sse2(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i + 8)), magic);
            const __m128i q3 = blur_div4_sse2(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i + 12)), magic);
            const __m128i w0 = _mm_packus_epi32(q0, q1);
            const __m128i w1 = _mm_packus_epi32(q2, q3);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(orow + i), _mm_packus_epi16(w0, w1));
        }
        for (; i + 4 <= rowch; i += 4) {
            const __m128i q = blur_div4_sse2(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i)), magic);
            const __m128i w = _mm_packus_epi16(_mm_packus_epi32(q, q), _mm_packus_epi32(q, q));
            *reinterpret_cast<std::uint32_t *>(orow + i) = static_cast<std::uint32_t>(_mm_cvtsi128_si32(w));
        }
    }
}

/// @brief 整数 box blur 区域处理的 SSE2 实现：分离式两遍（水平 → tmp 缓冲 → 垂直），逐位镜像 blur_region_scalar。
/// 窗口计数 2r+1 的魔数乘移只在 n ≤ 4096 时精确；超出上界（病理级大半径）回落标量整数除法路径。
/// @param pixels 帧缓冲指针（步长 full_width*4 字节），就地输出。
/// @param full_width 帧缓冲宽（像素）。
/// @param x0 区域左上角 x。
/// @param y0 区域左上角 y。
/// @param rw 区域宽（像素）。
/// @param rh 区域高（像素）。
/// @param r  窗口半径；计数 n = 2r+1 恒定，结果 = acc[c]/n 正整数截断。
inline AURORA_SSE41_TARGET AURORA_NOINLINE auto blur_region_sse2(std::uint8_t *pixels, int full_width, int x0, int y0,
                                                                 int rw, int rh, int r, std::uint8_t *scratch) -> void {
    const int denom = (2 * r) + 1;
    if (denom > 4096) {  // 魔数乘移的精确域上界（逐值校验 n ≤ 4096 恒等式成立）；超出回落标量整除
        blur_region_scalar(pixels, full_width, x0, y0, rw, rh, r, scratch);
        return;
    }
    const auto magic_bits = static_cast<std::uint32_t>((0x100000000ULL / static_cast<unsigned long long>(denom)) + 1ULL);
    // scratch 由调用方提供（容量 ≥ rw*rh*4）：水平遍整块覆写，无需零初始化。
    std::uint8_t *const tmp = scratch;
    const int fb_stride = full_width * 4;
    const int tmp_stride = rw * 4;
    // 第一遍：水平（帧缓冲 → tmp）。同行像素紧邻，线内步长均为 4。
    for (int y = 0; y < rh; ++y) {
        std::uint8_t *dst = tmp + (static_cast<std::size_t>(y) * tmp_stride);
        const std::uint8_t *src = pixels + (((static_cast<std::size_t>(y0 + y) * full_width) + x0) * 4);
        box_blur_row_sse2(dst, src, rw, r, magic_bits);
    }
    // 第二遍：垂直（tmp → 帧缓冲）。按行主序整行累加，避免列优先的跨行步长访存。
    std::uint8_t *vert_out = pixels + (((static_cast<std::size_t>(y0) * full_width) + x0) * 4);
    blur_vertical_rowmajor_sse2(vert_out, fb_stride, tmp, tmp_stride, rw, rh, r, magic_bits);
}
#endif  // AURORA_SIMD_X86 (SSE2 blur)

/// @brief 整数 box blur AVX2 实现组的编译入口条件：组内滑动窗口镜像标量求和、逐位一致，
/// 累加器为 int32 lane（单线模式仅用低 4 路）；运行时经 g_simd_level 分发。
/// @return 组内首个定义 blur_load4_avx2 的返回值：__m256i 低 128 位为 4 通道 int32，高 128 位零。
#if defined(AURORA_COMPILER_GCC) || defined(AURORA_COMPILER_CLANG) || defined(AURORA_COMPILER_MSVC) || \
    defined(AURORA_COMPILER_CLANG_CL)
#ifdef AURORA_SIMD_X86
/// @brief 装载单个 RGBA 像素为 AVX2 向量的低 4 路 int32，供 blur 滑动窗口更新使用。
/// @param p 指向 4 字节像素数据。
/// @return __m256i：低 128 位为 R/G/B/A 四路 int32（cvtepu8 零扩展），高 128 位置零（单线模式仅用低 4 路）。
inline AURORA_AVX2_TARGET auto blur_load4_avx2(const std::uint8_t *p) -> __m256i {
    // 低 128 位装 4 通道，高 128 位置零（单线模式，仅用低 4 路）。
    const __m128i lo = _mm_cvtepu8_epi32(_mm_cvtsi32_si128(*reinterpret_cast<const int *>(p)));
    return _mm256_castsi128_si256(lo);
}

/// @brief 8 路 int32 累加器「除以运行时常量」的精确魔数乘移实现：q = (acc * magic) >> 32，逐位一致于 acc/n。
/// magic = floor(2^32/n)+1，对 0 ≤ acc ≤ 255·n 且 n ≤ 4096 逐值等于 acc/n（正整数截断）。按 128 位半分道做
/// 偶数路 / 奇数路各一次 32×32→64 乘再交错回 q0..q7（AVX2 的 unpack 均为分道语义）。
/// @param a 8 路 int32 累加值（单线模式仅低 4 路有效，高 4 路为零）。
/// @param magic 广播到 8 路的魔数 floor(2^32/n)+1。
/// @return 8 路 int32 商（每通道 acc/n，与标量整除逐位一致）。
inline AURORA_AVX2_TARGET auto blur_div8_avx2(__m256i a, __m256i magic) -> __m256i {
    const __m256i ev = _mm256_mul_epu32(a, magic);                     // 偶数路 0、2、4、6 的 64 位积
    const __m256i od = _mm256_mul_epu32(_mm256_srli_epi64(a, 32), magic);  // 奇数路 1、3、5、7 的 64 位积
    const __m256i q_ev = _mm256_srli_epi64(ev, 32);                    // [q0,0,q2,0 | q4,0,q6,0]
    const __m256i q_od = _mm256_srli_epi64(od, 32);                    // [q1,0,q3,0 | q5,0,q7,0]
    const __m256i lo = _mm256_unpacklo_epi32(q_ev, q_od);              // [q0,q1,0,0 | q4,q5,0,0]
    const __m256i hi = _mm256_unpackhi_epi32(q_ev, q_od);              // [q2,q3,0,0 | q6,q7,0,0]
    return _mm256_unpacklo_epi64(lo, hi);                              // [q0,q1,q2,q3 | q4,q5,q6,q7]
}

/// @brief 发射单个像素：把 AVX2 累加器低 4 路做精确魔数除法并装配为 4 字节直写（水平遍边界的逐像素路径）。
/// @param d 目标像素首字节指针。
/// @param acc __m256i 累加值（仅低 128 位的 4 路有效）。
/// @param magic 广播到 8 路的魔数 floor(2^32/(2r+1))+1。
inline AURORA_AVX2_TARGET auto blur_emit4_avx2(std::uint8_t *d, __m256i acc, __m256i magic) -> void {
    const __m256i q = blur_div8_avx2(acc, magic);
    const __m256i w = _mm256_packus_epi32(q, q);
    const __m256i b = _mm256_packus_epi16(w, w);
    *reinterpret_cast<std::uint32_t *>(d) =
        static_cast<std::uint32_t>(_mm_cvtsi128_si32(_mm256_castsi256_si128(b)));
}

/// @brief 水平遍整行整数 box blur 的 AVX2 实现：边界逐像素 + 内区按 8 像素块前缀和向量化，与标量逐位一致。
/// 内区一次装载 8 个像素（32 字节）解包为 4 个 __m256i（各含 2 像素），算块内差值 `d_i` 后沿块前缀累加，
/// 再逐组魔数除法 + `packus` 一次写 8 个像素；左/右边界采样需 clamp，保持逐像素。
/// @param dst 输出行首像素指针（就地写入 n 个像素）。
/// @param src 输入行首像素指针（n 个像素紧邻）。
/// @param n  行内像素个数。
/// @param r  窗口半径；计数 n_win = 2r+1 恒定，clamp 仅改变采样源不改计数。
/// @param magic_bits 窗口计数 2r+1 对应的魔数 floor(2^32/(2r+1))+1（标量传入，向量在此就地构造，
///        避免 256 位值跨函数调用被 GCC 以 vmovdqa 溢出到仅 16 字节对齐的栈槽）。
inline AURORA_AVX2_TARGET AURORA_NOINLINE auto box_blur_row_avx2(std::uint8_t *dst, const std::uint8_t *src, int n,
                                                                 int r, std::uint32_t magic_bits) -> void {
    const __m256i magic = _mm256_set1_epi32(static_cast<int>(magic_bits));
    alignas(32) int seed[8] = {};
    for (int k = -r; k <= r; ++k) {
        const int idx = std::clamp(k, 0, n - 1);
        const std::uint8_t *p = src + (static_cast<std::size_t>(idx) * 4);
        seed[0] += p[0];
        seed[1] += p[1];
        seed[2] += p[2];
        seed[3] += p[3];
    }
    __m256i acc = _mm256_loadu_si256(reinterpret_cast<__m256i *>(seed));
    blur_emit4_avx2(dst, acc, magic);  // x = 0
    const int left_end = std::min(n, r + 1);
    int x = 1;
    for (; x < left_end; ++x) {
        const int ridx = std::clamp(x + r, 0, n - 1);
        const int lidx = std::clamp(x - 1 - r, 0, n - 1);
        acc = _mm256_sub_epi32(acc, blur_load4_avx2(src + (static_cast<std::size_t>(lidx) * 4)));
        acc = _mm256_add_epi32(acc, blur_load4_avx2(src + (static_cast<std::size_t>(ridx) * 4)));
        blur_emit4_avx2(dst + (static_cast<std::size_t>(x) * 4), acc, magic);
    }
    const int right_begin = std::max(left_end, n - r);
    for (; x + 8 <= right_begin; x += 8) {
        const std::uint8_t *pa = src + (static_cast<std::size_t>(x + r) * 4);
        const std::uint8_t *ps = src + (static_cast<std::size_t>(x - 1 - r) * 4);
        const __m128i a_lo = _mm_loadu_si128(reinterpret_cast<const __m128i *>(pa));
        const __m128i a_hi = _mm_loadu_si128(reinterpret_cast<const __m128i *>(pa + 16));
        const __m128i s_lo = _mm_loadu_si128(reinterpret_cast<const __m128i *>(ps));
        const __m128i s_hi = _mm_loadu_si128(reinterpret_cast<const __m128i *>(ps + 16));
        const __m256i d0 = _mm256_sub_epi32(_mm256_cvtepu8_epi32(a_lo), _mm256_cvtepu8_epi32(s_lo));
        const __m256i d1 = _mm256_sub_epi32(_mm256_cvtepu8_epi32(_mm_srli_si128(a_lo, 8)),
                                            _mm256_cvtepu8_epi32(_mm_srli_si128(s_lo, 8)));
        const __m256i d2 = _mm256_sub_epi32(_mm256_cvtepu8_epi32(a_hi), _mm256_cvtepu8_epi32(s_hi));
        const __m256i d3 = _mm256_sub_epi32(_mm256_cvtepu8_epi32(_mm_srli_si128(a_hi, 8)),
                                            _mm256_cvtepu8_epi32(_mm_srli_si128(s_hi, 8)));
        // 每个 d 含 2 像素（低 128 位=前一像素，高 128 位=后一像素）：先组内前缀（后像素 += 前像素），
        // 再按组间进位（上一组末像素累计广播到两半道）累加，得到 8 个像素的独立滑窗值。
        const __m256i g0 = _mm256_add_epi32(d0, _mm256_permute2x128_si256(d0, d0, 0x08));
        const __m256i g1 = _mm256_add_epi32(d1, _mm256_permute2x128_si256(d1, d1, 0x08));
        const __m256i g2 = _mm256_add_epi32(d2, _mm256_permute2x128_si256(d2, d2, 0x08));
        const __m256i g3 = _mm256_add_epi32(d3, _mm256_permute2x128_si256(d3, d3, 0x08));
        const __m256i base2 = _mm256_broadcastsi128_si256(_mm256_castsi256_si128(acc));
        const __m256i p0 = _mm256_add_epi32(base2, g0);
        const __m256i p1 = _mm256_add_epi32(_mm256_permute2x128_si256(p0, p0, 0x11), g1);
        const __m256i p2 = _mm256_add_epi32(_mm256_permute2x128_si256(p1, p1, 0x11), g2);
        const __m256i p3 = _mm256_add_epi32(_mm256_permute2x128_si256(p2, p2, 0x11), g3);
        // 每个 q 含 2 像素（8 路 int32）：取 128 半道配对 packus → 8 word → 逐对合成字节。
        const __m256i q0 = blur_div8_avx2(p0, magic);
        const __m256i q1 = blur_div8_avx2(p1, magic);
        const __m256i q2 = blur_div8_avx2(p2, magic);
        const __m256i q3 = blur_div8_avx2(p3, magic);
        const __m128i w0 = _mm_packus_epi32(_mm256_castsi256_si128(q0), _mm256_extracti128_si256(q0, 1));
        const __m128i w1 = _mm_packus_epi32(_mm256_castsi256_si128(q1), _mm256_extracti128_si256(q1, 1));
        const __m128i w2 = _mm_packus_epi32(_mm256_castsi256_si128(q2), _mm256_extracti128_si256(q2, 1));
        const __m128i w3 = _mm_packus_epi32(_mm256_castsi256_si128(q3), _mm256_extracti128_si256(q3, 1));
        std::uint8_t *d = dst + (static_cast<std::size_t>(x) * 4);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(d), _mm_packus_epi16(w0, w1));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(d + 16), _mm_packus_epi16(w2, w3));
        acc = _mm256_zextsi128_si256(_mm256_extracti128_si256(p3, 1));  // 下一块基准 = 本块末像素（x+7）
    }
    for (; x < right_begin; ++x) {  // 块尾（<8 像素），双索引仍在界内
        acc = _mm256_sub_epi32(acc, blur_load4_avx2(src + (static_cast<std::size_t>(x - 1 - r) * 4)));
        acc = _mm256_add_epi32(acc, blur_load4_avx2(src + (static_cast<std::size_t>(x + r) * 4)));
        blur_emit4_avx2(dst + (static_cast<std::size_t>(x) * 4), acc, magic);
    }
    for (; x < n; ++x) {  // 右界需 clamp
        const int ridx = std::clamp(x + r, 0, n - 1);
        const int lidx = std::clamp(x - 1 - r, 0, n - 1);
        acc = _mm256_sub_epi32(acc, blur_load4_avx2(src + (static_cast<std::size_t>(lidx) * 4)));
        acc = _mm256_add_epi32(acc, blur_load4_avx2(src + (static_cast<std::size_t>(ridx) * 4)));
        blur_emit4_avx2(dst + (static_cast<std::size_t>(x) * 4), acc, magic);
    }
}

/// @brief 整数 box blur 区域处理的 AVX2 实现：分离式两遍（水平 → tmp 缓冲 → 垂直），逐位镜像 blur_region_scalar。
/// 窗口计数 2r+1 的魔数乘移只在 n ≤ 4096 时精确；超出上界（病理级大半径）回落标量整数除法路径。
/// @param pixels 帧缓冲指针（步长 full_width*4 字节），就地输出。
/// @param full_width 帧缓冲宽（像素）。
/// @param x0 区域左上角 x。
/// @param y0 区域左上角 y。
/// @param rw 区域宽（像素）。
/// @param rh 区域高（像素）。
/// @param r  窗口半径；计数 n = 2r+1 恒定，结果 = acc[c]/n 正整数截断。
inline AURORA_AVX2_TARGET AURORA_NOINLINE auto blur_region_avx2(std::uint8_t *pixels, int full_width, int x0, int y0,
                                                                int rw, int rh, int r, std::uint8_t *scratch) -> void {
    const int denom = (2 * r) + 1;
    if (denom > 4096) {  // 魔数乘移的精确域上界（逐值校验 n ≤ 4096 恒等式成立）；超出回落标量整除
        blur_region_scalar(pixels, full_width, x0, y0, rw, rh, r, scratch);
        return;
    }
    const auto magic_bits = static_cast<std::uint32_t>((0x100000000ULL / static_cast<unsigned long long>(denom)) + 1ULL);
    // scratch 由调用方提供（容量 ≥ rw*rh*4）：水平遍整块覆写，无需零初始化。
    std::uint8_t *const tmp = scratch;
    const int fb_stride = full_width * 4;
    const int tmp_stride = rw * 4;
    // 第一遍：水平（帧缓冲 → tmp）。线内步长均为 4。
    for (int y = 0; y < rh; ++y) {
        std::uint8_t *dst = tmp + (static_cast<std::size_t>(y) * tmp_stride);
        const std::uint8_t *src = pixels + (((static_cast<std::size_t>(y0 + y) * full_width) + x0) * 4);
        box_blur_row_avx2(dst, src, rw, r, magic_bits);
    }
    // 第二遍：垂直（tmp → 帧缓冲）。复用行主序 SSE4.1 内核：该遍历受内存带宽约束，
    // 16 通道除法已接近带宽上限，横向遍历仍走 AVX2 水平遍，避免再写一套 256 位 pack 交错代码。
    std::uint8_t *vert_out = pixels + (((static_cast<std::size_t>(y0) * full_width) + x0) * 4);
    blur_vertical_rowmajor_sse2(vert_out, fb_stride, tmp, tmp_stride, rw, rh, r, magic_bits);
}
#endif  // AURORA_SIMD_X86 (AVX2 blur)
#endif  // GNUC/Clang

// ---------------- 运行时探测 / 分发初始化 ----------------
// g_simd_level 定义在 painter_simd.h（inline 变量），此处仅实现探测/赋值。

/// @brief 运行时 CPU 能力探测：GCC/Clang 用 __builtin_cpu_supports("avx2")；MSVC/clang-cl 用 CPUID leaf 7 EBX bit5，
/// 另校验 OSXSAVE（leaf 1 ECX bit27）与 XCR0 低两位（XMM/YMM 状态由 OS 保存）；非 x86 架构直接判无 SIMD。
/// @return 探测到的能力档位：有 AVX2 返回 AVX2，x86 其余返回 SSE2（x86-64 恒有），非 x86 返回 Scalar。
inline auto detect_simd_level() noexcept -> SimdLevel {
#if defined(AURORA_ARCH_X64) || defined(AURORA_ARCH_X86)
#if defined(AURORA_COMPILER_GCC) || (defined(AURORA_COMPILER_CLANG) && !defined(AURORA_COMPILER_CLANG_CL))
    // GCC 与 clang（非 clang-cl）：__builtin_cpu_supports 由 libgcc / compiler-rt 提供，
    // 链接期需对应运行时（MinGW/clang-MinGW 静态链 libgcc，linux-clang 链 compiler-rt）。
    if (__builtin_cpu_supports("avx2")) {
        return SimdLevel::AVX2;
    }
#elif defined(AURORA_COMPILER_MSVC) || defined(AURORA_COMPILER_CLANG_CL)
    // MSVC：CPUID leaf 7 EBX bit5 = AVX2 指令集；另需 OSXSAVE（leaf 1 ECX bit27）+
    // XCR0 低两位（XMM/YMM 由 OS 保存）齐备才可安全使用 _mm256_*。
    int regs[4] = {};
    __cpuid(regs, 0);
    if (regs[0] >= 7) {
        __cpuidex(regs, 7, 0);
        const bool has_avx2 = (regs[1] & (1 << 5)) != 0;
        int leaf1[4] = {};
        __cpuid(leaf1, 1);
        const bool osxsave = (leaf1[2] & (1 << 27)) != 0;
        if (has_avx2 && osxsave && (_xgetbv(_XCR_XFEATURE_ENABLED_MASK) & 0x6ULL) == 0x6ULL) {
            return SimdLevel::AVX2;
        }
    }
#endif
    return SimdLevel::SSE2;  // x86-64 恒有 SSE2
#else
    return SimdLevel::Scalar;  // ARM/NEON 暂缓
#endif
}

/// @brief 幂等初始化：首次调用执行 detect_simd_level 并写入 g_simd_level，其后为空操作（函数内 static 标志）。
inline auto ensure_simd_init() noexcept -> void {
    static bool done = false;
    if (!done) {
        g_simd_level = detect_simd_level();
        done = true;
    }
}

}  // namespace aurora::detail
// NOLINTEND(*-pro-bounds-*, *-pro-type-*, *-narrowing-*, *-isolate-declaration, *-use-auto)
