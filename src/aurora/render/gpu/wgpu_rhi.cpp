#include "aurora/render/rhi/wgpu_rhi.h"

// 本 TU 整体裁切于 AURORA_BACKEND_GPU_WGPU（区别于恒编译的 gpu_gl_rhi.cpp）：实现链接
// third_party/wgpu-native 的 Rust 静态库，特性关闭时既无头也不产生符号（公共头同样裁切）。
//
// 全命令族（23 条 CmdKind）逐条移植 gpu_gl_rhi.cpp 的 GLSL/批切分/效果语义（同源参照，
// specification/03-layout-render.md §8.7）：九管线 + 层缓存 + 区域效果（两遍 A/B pass）
// + 常驻流式槽。WebGPU 读写危险约束驱动与 GL 的结构性差异：
//   • MSAA 纹理不可采样 → 画布效果经「关 pass（resolve 自动落 canvas 纹理）→ A pass 写
//     alt（读 canvas 纹理）→ B pass 回写画布」两遍，替代 GL 的手动 blit；
//   • 同一纹理不能既是被附着又是被采样 → 层内效果先把层纹 encoder 拷贝到 aux 再读；
//   • 纹理不可原地改尺寸 → 尺寸变化一律新建（旧对象经已录制 bind group 引用保活，
//     淘汰无需 flush，与 GL 的悬垂名问题不同源）。
// 同帧多批的 queue 写（writeBuffer/writeTexture）统一在下次 submit 前生效，批间无写入
// 顺序（与 GL 的「上传即落地」存在已接受偏差，见 run_effect_pair 注释）。

#ifdef AURORA_BACKEND_GPU_WGPU

#include <webgpu.h>

#include <ranges>

#include "aurora/core/platform.h"  // NOLINT

#ifdef AURORA_PLATFORM_WINDOWS
#ifndef NOMINMAX  // NOLINT(readability-identifier-naming)
#define NOMINMAX  // NOLINT(readability-identifier-naming)
#endif
#ifndef WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
#define WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
#endif
#include <windows.h>  // GetWindowLongPtrW / GetModuleHandle：HWND surface 的 HINSTANCE 推导
#undef DrawText  // wingdi.h 宏会吞掉 CmdKind::DrawText 枚举名
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "aurora/core/log.h"
#include "aurora/render/detail/gpu_layer.h"
#include "aurora/render/effects.h"
#include "aurora/render/glyph_emit.h"

namespace aurora::rhi {
namespace {
// ---- WGSL 单一模块：全部管线共享（vs_main + 18 个入口片元着色器 + 5 个 compute 入口）----
// Globals 布局 18×vec4f（288B）：逐管线取用相关分量，未用分量恒 0；uniform 与
// bind group（binding 1..3 = 源纹理 + 两级采样器）跨管线统一，断批仅由 key 变化驱动。

// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_WGSL = R"(
struct Globals {
    cv4: vec4f,        // 当前附着目标逻辑尺寸 (w, h, _, _)：NDC 映射基准
    clip: vec4f,       // 裁剪矩形 x,y,w,h（逻辑 dp）
    clip_ctl: vec4f,   // (radius, on, aa, _)
    shape: vec4f,      // Border/Shadow：SDF 盒 cx, cy, half_w, half_h（逻辑 dp）
    grad_ab: vec4f,    // 渐变：起点 a（linear 终点 b 或 radial 圆心占 xy）+ bx,by
    grad_cd: vec4f,    // 渐变：radial 半径、radial 标志（0/1）
    ctl: vec4f,        // border: (radius, thickness)；shadow: blur@z；blend: mode@w；mask: kind@z；refraction: radius@x, respect@y
    fx: vec4f,         // blend tint.rgb / mask+blend strength@a；refraction: strength/edge/chroma @ xyz
    region: vec4f,     // 效果区域（设备像素）ox, oy, w, h
    canvas_ctl: vec4f, // 效果源纹理设备尺寸 w, h（uv 归一化基准）
    tex_ctl: vec4f,    // image: (片元内 PMA, NEAREST 采样, MIP 三线性)；blur: (0,0, radius, dir)
    cm_r0: vec4f,      // 颜色矩阵 R 行系数（输入 R/G/B/A）
    cm_r1: vec4f,      // G 行
    cm_r2: vec4f,      // B 行
    cm_r3: vec4f,      // A 行
    cm_off: vec4f,     // 四行偏移 m[4] / m[9] / m[14] / m[19]
    cm_ctl: vec4f,     // x = 生效强度 [0,1]
    noise_ctl: vec4f,  // noise: (强度, 1/胞元边长, 种子, BlendMode)
};
@group(0) @binding(0) var<uniform> g: Globals;
@group(0) @binding(1) var t_src: texture_2d<f32>;
@group(0) @binding(2) var smp_point: sampler;
@group(0) @binding(3) var smp_linear: sampler;
@group(0) @binding(4) var smp_mip: sampler;
// compute mip 链专用绑定（独立 bind group layout，仅 cs_mip 引用）：
// 源 = 上一 mip 级单级 view，目标 = 写一级 storage view（WriteOnly，零 feature）。
@group(0) @binding(5) var t_mip_src: texture_2d<f32>;
@group(0) @binding(6) var t_mip_dst: texture_storage_2d<rgba8unorm, write>;
// 区域效果 compute 专用绑定（独立 bind group layout，仅 cs_blur/cs_blend/cs_mask 引用）：
// binding 0/1 与渲染路同构（uniform + 源纹理），binding 7 = 区域写出的 storage 目标。
@group(0) @binding(7) var t_fx_dst: texture_storage_2d<rgba8unorm, write>;
// 背景滤镜合成专用绑定：效果前快照（形状外还原与边界插值的原值来源）。渲染路 bind group
// 统一携带（未用该绑定的入口点忽略），compute 路布局不含此 binding。
@group(0) @binding(8) var t_snap: texture_2d<f32>;

struct VSOut {
    @builtin(position) fb: vec4f,
    @location(0) pos: vec2f,
    @location(1) uv: vec2f,
    @location(2) color: vec4f,
};

@vertex
fn vs_main(@location(0) a_pos: vec2f, @location(1) a_uv: vec2f, @location(2) a_color: vec4f) -> VSOut {
    var o: VSOut;
    o.pos = a_pos;
    o.uv = a_uv;
    o.color = a_color;
    let ndc = vec2f(a_pos.x / g.cv4.x * 2.0 - 1.0, 1.0 - a_pos.y / g.cv4.y * 2.0);
    o.fb = vec4f(ndc, 0.0, 1.0);
    return o;
}

// present：a_pos 已是裁剪坐标 NDC（全屏三角/四边形），uv 自上而下映射画布纹理。
@vertex
fn vs_present(@location(0) a_pos: vec2f, @location(1) a_uv: vec2f, @location(2) a_color: vec4f) -> VSOut {
    var o: VSOut;
    o.pos = a_pos;
    o.uv = a_uv;
    o.color = a_color;
    o.fb = vec4f(a_pos, 0.0, 1.0);
    return o;
}

fn sd_rbox(p: vec2f, b: vec2f, r: f32) -> f32 {
    let q: vec2f = abs(p) - b + vec2f(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2f(0.0))) - r;
}

// shader 内 SDF 裁剪（不用 scissor，与软件路径逐像素交叠语义同源）；不 discard——
// alpha=0 经 blend 写 dst=dst。WebGPU 帧缓冲行 0 在顶部：y 翻转后逻辑 y=0 即首行。
fn clip_cov(p: vec2f) -> f32 {
    if (g.clip_ctl.y < 0.5) {
        return 1.0;
    }
    let ctr = g.clip.xy + g.clip.zw * 0.5;
    let d = sd_rbox(p - ctr, g.clip.zw * 0.5, g.clip_ctl.x);
    return select(step(d, 0.0), 1.0 - smoothstep(-0.5, 0.5, d), g.clip_ctl.z > 0.5);
}

@fragment
fn fs_solid(in: VSOut) -> @location(0) vec4f {
    return vec4f(in.color.rgb, in.color.a * clip_cov(in.pos));
}

// 圆角描边带：外缘 d=0、内缘 d=-thickness、两侧 0.5px 羽化（同 GL border 公式）。
@fragment
fn fs_border(in: VSOut) -> @location(0) vec4f {
    let d = sd_rbox(in.pos - g.shape.xy, g.shape.zw, g.ctl.x);
    let t = g.ctl.y;
    let band = smoothstep(-t - 0.5, -t + 0.5, d) * (1.0 - smoothstep(-0.5, 0.5, d));
    return vec4f(in.color.rgb, in.color.a * clip_cov(in.pos) * band);
}

// 渐变：1D LUT（256×1 RGBA8）采样；t 片元内计算（linear 退化回落首色，同软件
// sample_gradient front 分支）；半像素对齐 (t*255+0.5)/256 保证端点精确落 texel。
@fragment
fn fs_grad(in: VSOut) -> @location(0) vec4f {
    var t = 0.0;
    if (g.grad_cd.y > 0.5) {
        t = length(in.pos - g.grad_ab.xy) / g.grad_cd.x;
    } else {
        let d = g.grad_ab.zw - g.grad_ab.xy;
        let dd = dot(d, d);
        t = select(dot(in.pos - g.grad_ab.xy, d) / max(dd, 1e-12), 0.0, dd < 1e-6);
    }
    t = clamp(t, 0.0, 1.0);
    let lg = textureSampleLevel(t_src, smp_linear, vec2f((t * 255.0 + 0.5) / 256.0, 0.5), 0.0);
    return vec4f(lg.rgb, lg.a * in.color.a * clip_cov(in.pos));
}

// 图像：LINEAR/NEAREST 随批切换（DrawImage 双线性 vs 层合成/Composite 逐像素 floor）；
// u_pma=1 直色纹理片元内一乘 PMA（常驻流式通道免 CPU 预乘副本）。输出整体缩放
// （rgb 与 a 同乘 alpha×裁剪 coverage），混合走 ONE/ONE_MINUS_SRC_ALPHA。
@fragment
fn fs_image(in: VSOut) -> @location(0) vec4f {
    var tex = textureSampleLevel(t_src, smp_linear, in.uv, 0.0);
    if (g.tex_ctl.y > 0.5) {
        tex = textureSampleLevel(t_src, smp_point, in.uv, 0.0);
    } else if (g.tex_ctl.z > 0.5) {
        // 静态大图：导数 LOD + 三线性（mip 链由 cs_mip compute 生成），降采样不再走样。
        tex = textureSample(t_src, smp_mip, in.uv);
    }
    if (g.tex_ctl.x > 0.5) {
        tex = vec4f(tex.rgb * tex.a, tex.a);
    }
    return tex * (in.color.a * clip_cov(in.pos));
}

// 文本：R8 字形图集 coverage 进 alpha（颜色不变 × 全局 alpha × 裁剪），NEAREST 采样
// 逐位精确（字形物理像素 1:1 对齐）。LCD 子像素降级灰度（GPU v1 容差决策，同 GL）。
@fragment
fn fs_text(in: VSOut) -> @location(0) vec4f {
    let cov = textureSampleLevel(t_src, smp_point, in.uv, 0.0).r;
    return vec4f(in.color.rgb, in.color.a * cov * clip_cov(in.pos));
}

// 彩色字形（TextColor）：RGBA8 图集存储原始 BGRA 字节（零重排），`.bgra` swizzle
// 还原为 RGBA；预乘源色不乘文字色，仅按 v_color.a 与裁剪 coverage 缩放，PMA 混合。
@fragment
fn fs_text_color(in: VSOut) -> @location(0) vec4f {
    let tex = textureSampleLevel(t_src, smp_point, in.uv, 0.0).bgra;
    let f = in.color.a * clip_cov(in.pos);
    return vec4f(tex.rgb * f, tex.a * f);
}

// 阴影：矩形外欧氏距离线性衰减（内部 dist=0 → 因子 1 = fill），blur 逻辑 dp 直算。
@fragment
fn fs_shadow(in: VSOut) -> @location(0) vec4f {
    let q = abs(in.pos - g.shape.xy) - g.shape.zw;
    let dist = length(max(q, vec2f(0.0)));
    let atten = max(0.0, 1.0 - dist / max(g.ctl.z, 1e-6));
    return vec4f(in.color.rgb, in.color.a * atten * clip_cov(in.pos));
}

// 形状阴影（ShadowSDF）：圆角盒 SDF + spread/内阴影/模糊衰减，与 GL/软件 draw_shadow 同构。
// 外阴影 d>0 线性衰减、d≤0 走圆角填充 AA；内阴影仅 d<0 生效并随深度变淡；blur≤0 退化为圆角填充。
// 距离按设备像素（in.fb.xy）计算，与软件物理像素口径一致；spread 已在 CPU 侧烘进盒尺寸。
@fragment
fn fs_shadow_sdf(in: VSOut) -> @location(0) vec4f {
    let d = sd_rbox(in.fb.xy - g.shape.xy, g.shape.zw, g.ctl.x);
    let blur = g.ctl.y;
    var cov = clamp(0.5 - d, 0.0, 1.0);
    if (g.ctl.z > 0.5) {
        cov = select(0.0, clamp(1.0 + d / max(blur, 1e-6), 0.0, 1.0), d < 0.0);
    } else if (blur > 0.0) {
        cov = select(clamp(0.5 - d, 0.0, 1.0), clamp(1.0 - d / blur, 0.0, 1.0), d > 0.0);
    }
    return vec4f(in.color.rgb, in.color.a * cov * clip_cov(in.pos));
}

// 渐变描边（BorderGradient）：环带覆盖同 Border（线性羽化），源色按 angle_deg 投影轴取 LUT。
@fragment
fn fs_border_grad(in: VSOut) -> @location(0) vec4f {
    let p = in.fb.xy;
    let d = sd_rbox(p - g.shape.xy, g.shape.zw, g.ctl.x);
    let t = g.ctl.y;
    let cov = clamp(t * 0.5 + 0.5 - abs(d + t * 0.5), 0.0, 1.0);
    let proj = dot(p - g.grad_ab.zw, g.grad_ab.xy);
    let gr = clamp(0.5 + proj * g.grad_cd.x, 0.0, 1.0);
    let lg = textureSampleLevel(t_src, smp_linear, vec2f((gr * 255.0 + 0.5) / 256.0, 0.5), 0.0);
    return vec4f(lg.rgb, lg.a * cov * in.color.a * clip_cov(in.pos));
}

// 椭圆（Ellipse / EllipseStroke）：归一化半径近似 SDF，填充 saturate(0.5−d)；
// 描边取宽 t 的环带 saturate(t/2 + 0.5 − |d|)（与软件 detail::sd_ellipse 同式）。
fn sd_ellipse_px(p: vec2f, c: vec2f, r: vec2f) -> f32 {
    let n = (p - c) / r;
    return (length(n) - 1.0) * min(r.x, r.y);
}

@fragment
fn fs_ellipse(in: VSOut) -> @location(0) vec4f {
    let d = sd_ellipse_px(in.fb.xy, g.shape.xy, g.shape.zw);
    var cov = clamp(0.5 - d, 0.0, 1.0);
    if (g.ctl.x > 0.0) {
        cov = clamp(g.ctl.x * 0.5 + 0.5 - abs(d), 0.0, 1.0);
    }
    return vec4f(in.color.rgb, in.color.a * cov * clip_cov(in.pos));
}

// 效果族共用直写拷贝：present（surface 上屏）与画布效果 B pass（alt → 画布区域回写）。
@fragment
fn fs_copy(in: VSOut) -> @location(0) vec4f {
    return textureSampleLevel(t_src, smp_point, in.uv, 0.0);
}

// ---- 区域效果共用公式（片元/compute 单一来源，杜绝两路漂移）----
// blur tap：恒权 box、tap 钳制在区域内（毛玻璃不漏采区外）；ipx = 区域本地索引，sz = 区域 w/h。
fn blur_tap(ipx: vec2f, k: i32, diry: bool, sz: vec2f) -> vec2f {
    var t = clamp(ipx, vec2f(0.0), sz - vec2f(1.0));
    if (diry) {
        t.y = clamp(ipx.y + f32(k), 0.0, sz.y - 1.0);
    } else {
        t.x = clamp(ipx.x + f32(k), 0.0, sz.x - 1.0);
    }
    return t;
}

// 区域混合（CSS mix-blend-mode 子集 0..7）：浮点域近似软件整数运算，逐通道 ≤ 1 LSB 容差。
fn blend_rgb(s: vec3f, t: vec3f, mode: i32) -> vec3f {
    if (mode == 0) {
        return t;
    }
    if (mode == 1) {
        return s * t;
    }
    if (mode == 2) {
        return vec3f(1.0) - (vec3f(1.0) - s) * (vec3f(1.0) - t);
    }
    if (mode == 3) {
        return mix(2.0 * s * t, vec3f(1.0) - 2.0 * (vec3f(1.0) - s) * (vec3f(1.0) - t), step(vec3f(0.5), s));
    }
    if (mode == 4) {
        return min(s, t);
    }
    if (mode == 5) {
        return max(s, t);
    }
    if (mode == 6) {
        return abs(s - t);
    }
    if (mode == 7) {
        return s + t - 2.0 * s * t;
    }
    return s;
}

// 区域遮罩渐变因子（不截断，调用方 clamp）：LinearFade/LinearRise/RadialFade，基于区域本地索引。
fn mask_base(kind: i32, ipx: vec2f, sz: vec2f) -> f32 {
    if (kind == 0) {
        return 1.0 - ipx.y / sz.y;
    }
    if (kind == 1) {
        return ipx.y / sz.y;
    }
    let c = sz * 0.5;
    return 1.0 - length(ipx - c) / (length(c) + 0.001);
}

// 区域模糊单遍：整数域恒权 box（tap 钳制在区域内），设备像素索引域 = 片元 framebuffer 坐标
// （wgpu fb.xy 已是附着设备像素，免 GL 的 v_pos*scale 换算）。compute 实路径见 cs_blur。
@fragment
fn fs_blur(in: VSOut) -> @location(0) vec4f {
    let ipx = floor(in.fb.xy) - g.region.xy;
    let r = i32(g.tex_ctl.z);
    let diry = g.tex_ctl.w > 0.5;
    var acc = vec4f(0.0);
    for (var k: i32 = -r; k <= r; k = k + 1) {
        let t = blur_tap(ipx, k, diry, g.region.zw);
        let uv = (g.region.xy + t + vec2f(0.5)) / g.canvas_ctl.xy;
        acc = acc + floor(textureSampleLevel(t_src, smp_point, uv, 0.0) * 255.0 + 0.5);
    }
    return floor(acc / f32(2 * r + 1)) / 255.0;
}

// 区域混合：alpha 通道不参与（软件只写 RGB）。compute 实路径见 cs_blend。
@fragment
fn fs_blend(in: VSOut) -> @location(0) vec4f {
    let s4 = floor(textureSampleLevel(t_src, smp_linear, in.uv, 0.0) * 255.0 + 0.5);
    let s = s4.rgb / 255.0;
    let r = blend_rgb(s, g.fx.rgb, i32(g.ctl.w));
    let outc = clamp(s + g.fx.a * (r - s), vec3f(0.0), vec3f(1.0));
    return vec4f(outc, s4.a / 255.0);
}

// 区域遮罩：RGB 乘渐变因子（1:1 映射下源纹素 = 同位设备像素），alpha 原样保留（同 GL 公式）。
// compute 实路径见 cs_mask。
@fragment
fn fs_mask(in: VSOut) -> @location(0) vec4f {
    let ipx = floor(in.fb.xy) - g.region.xy;
    let base = clamp(mask_base(i32(g.ctl.z), ipx, g.region.zw), 0.0, 1.0);
    let factor = 1.0 - g.fx.a * (1.0 - base);
    let s4 = floor(textureSampleLevel(t_src, smp_linear, in.uv, 0.0) * 255.0 + 0.5);
    let rgb = clamp(floor(s4.rgb / 255.0 * factor * 255.0), vec3f(0.0), vec3f(255.0));
    return vec4f(rgb / 255.0, s4.a / 255.0);
}

// 颜色矩阵（ColorMatrix）：与 GL / 软件 color_matrix_region 逐项同构——sRGB 域 4x5 乘加、
// clamp [0,1]、+0.5 截断量化回 8bit；强度 < 1 时按 p + trunc(s × (n − p)) 向零截断插值。
// 恒等阵与强度 ≤ 0 在命令分支早退。片元与 compute 共用同一像素函数，杜绝两路漂移。
fn color_matrix_px(s4: vec4f) -> vec4f {
    let s = s4 / 255.0;
    let n = clamp(
        vec4f(dot(g.cm_r0, s), dot(g.cm_r1, s), dot(g.cm_r2, s), dot(g.cm_r3, s)) + g.cm_off,
        vec4f(0.0), vec4f(1.0));
    let n4 = floor(n * 255.0 + 0.5);
    let st = g.cm_ctl.x;
    return select(s4 + trunc(st * (n4 - s4)), n4, st >= 1.0);
}

@fragment
fn fs_color_matrix(in: VSOut) -> @location(0) vec4f {
    // 绝对设备像素取源纹素（与 cs_color_matrix 同址），规避 uv 在缩放/层重定向下的换算偏差。
    let s4 = floor(textureLoad(t_src, vec2i(floor(in.fb.xy)), 0) * 255.0 + 0.5);
    return color_matrix_px(s4) / 255.0;
}

// 噪声（Noise）：与 GL / 软件 detail::noise_byte、blend_channel 逐位同构（u32 回绕混淆、
// 胞元按绝对物理像素切分、整数截断混合、向零截断强度插值）。片元与 compute 共用像素函数。
fn mix_u32(x0: u32) -> u32 {
    var x = x0 + 0x9E3779B9u;
    x = (x ^ (x >> 16u)) * 0x21F0AAADu;
    x = (x ^ (x >> 15u)) * 0x735A2D97u;
    return x ^ (x >> 15u);
}

fn blend_ch(mode: i32, tint: i32, dst: i32) -> i32 {
    if (mode == 0) {
        return tint;
    }
    if (mode == 1) {
        return dst * tint / 255;
    }
    if (mode == 2) {
        return 255 - ((255 - dst) * (255 - tint) / 255);
    }
    if (mode == 3) {
        if (dst < 128) {
            return 2 * dst * tint / 255;
        }
        return 255 - (2 * (255 - dst) * (255 - tint) / 255);
    }
    if (mode == 4) {
        return min(dst, tint);
    }
    if (mode == 5) {
        return max(dst, tint);
    }
    if (mode == 6) {
        return abs(dst - tint);
    }
    if (mode == 7) {
        return dst + tint - (2 * dst * tint / 255);
    }
    return dst;
}

fn noise_px(s4: vec4f, ipx: vec2f) -> vec4f {
    let inv_cell = g.noise_ctl.y;
    let cx = i32(floor(ipx.x * inv_cell));
    let cy = i32(floor(ipx.y * inv_cell));
    let h = mix_u32(u32(g.noise_ctl.z) ^ (u32(cx) * 0x27D4EB2Fu + u32(cy) * 0x165667B1u));
    let grain = i32(h >> 24u);
    let mode = i32(g.noise_ctl.w);
    let r = i32(s4.r);
    let gg = i32(s4.g);
    let b = i32(s4.b);
    let nr = blend_ch(mode, grain, r);
    let ng = blend_ch(mode, grain, gg);
    let nb = blend_ch(mode, grain, b);
    let st = g.noise_ctl.x;
    let full = vec4f(f32(nr), f32(ng), f32(nb), s4.a);
    let blend = vec4f(f32(r + i32(st * f32(nr - r))), f32(gg + i32(st * f32(ng - gg))),
                      f32(b + i32(st * f32(nb - b))), s4.a);
    return select(blend, full, st >= 1.0);
}

@fragment
fn fs_noise(in: VSOut) -> @location(0) vec4f {
    let ipx = floor(in.fb.xy);
    let s4 = floor(textureLoad(t_src, vec2i(ipx), 0) * 255.0 + 0.5);
    return noise_px(s4, ipx) / 255.0;
}

// ---- 背景滤镜（BackdropFilter）：形状掩码两遍 box blur + 快照还原 + 调整 + 染色 ----
// 与 GL / 软件 `Painter::backdrop_filter_region` 逐项同构：形状覆盖度为 0 的形状外 tap
// 计零（镜像模糊前清屏），合成遍按覆盖度从快照还原边界，再依次施加颜色矩阵与染色。
// wgpu framebuffer 行 0 在顶部，区域/形状坐标直接按自顶向下设备像素使用，无需翻转。
fn backdrop_shape_sd(p: vec2f) -> f32 {
    let r = min(g.ctl.y, min(g.shape.z, g.shape.w));
    let q = abs(p - g.shape.xy) - g.shape.zw + vec2f(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2f(0.0))) - r;
}

fn backdrop_shape_cov(p: vec2f) -> f32 {
    return clamp(0.5 - backdrop_shape_sd(p), 0.0, 1.0);
}

@fragment
fn fs_backdrop_h(in: VSOut) -> @location(0) vec4f {
    let ipx = floor(in.fb.xy) - g.region.xy;
    let r = i32(g.tex_ctl.z);
    var acc = vec4f(0.0);
    for (var k: i32 = -r; k <= r; k = k + 1) {
        let t = blur_tap(ipx, k, false, g.region.zw);
        let ap = g.region.xy + t;
        var v = floor(textureLoad(t_src, vec2i(ap), 0) * 255.0 + 0.5);
        if (g.ctl.z > 0.5 && backdrop_shape_cov(ap) <= 0.0) {
            v = vec4f(0.0);
        }
        acc = acc + v;
    }
    return floor(acc / f32(2 * r + 1)) / 255.0;
}

@fragment
fn fs_backdrop_v(in: VSOut) -> @location(0) vec4f {
    let gp = floor(in.fb.xy);
    let ipx = gp - g.region.xy;
    let s4 = floor(textureLoad(t_snap, vec2i(gp), 0) * 255.0 + 0.5);
    let r = i32(g.tex_ctl.z);
    var b4 = vec4f(0.0);
    if (r > 0) {
        var acc = vec4f(0.0);
        for (var k: i32 = -r; k <= r; k = k + 1) {
            let t = blur_tap(ipx, k, true, g.region.zw);
            let ap = g.region.xy + t;
            var v = floor(textureLoad(t_src, vec2i(ap), 0) * 255.0 + 0.5);
            if (g.ctl.z > 0.5 && backdrop_shape_cov(ap) <= 0.0) {
                v = vec4f(0.0);
            }
            acc = acc + v;
        }
        b4 = floor(acc / f32(2 * r + 1));
    } else {
        b4 = floor(textureLoad(t_src, vec2i(gp), 0) * 255.0 + 0.5);
    }
    var cov = 1.0;
    if (g.ctl.z > 0.5) {
        cov = backdrop_shape_cov(gp);
        if (cov <= 0.0) {
            return s4 / 255.0;
        }
    }
    var p = b4;
    if (g.tex_ctl.w > 0.5 && cov < 1.0) {
        p = floor(s4 + trunc(cov * (b4 - s4)));
    }
    if (g.cm_ctl.x > 0.5) {
        let sf = p / 255.0;
        let n = clamp(vec4f(dot(g.cm_r0, sf), dot(g.cm_r1, sf), dot(g.cm_r2, sf), dot(g.cm_r3, sf)) + g.cm_off,
                      vec4f(0.0), vec4f(1.0));
        let n4 = floor(n * 255.0 + 0.5);
        p = select(p + trunc(cov * (n4 - p)), n4, cov >= 1.0);
    }
    if (g.cm_ctl.y > 0.5) {
        let ts = g.fx.w * cov;
        let sr = i32(p.x);
        let sg = i32(p.y);
        let sb = i32(p.z);
        let br = f32(blend_ch(i32(g.ctl.w), i32(g.fx.x), sr));
        let bg = f32(blend_ch(i32(g.ctl.w), i32(g.fx.y), sg));
        let bb = f32(blend_ch(i32(g.ctl.w), i32(g.fx.z), sb));
        let blended = p.rgb + trunc(ts * (vec3f(br, bg, bb) - p.rgb));
        p = vec4f(select(blended, vec3f(br, bg, bb), ts >= 1.0), p.a);
    }
    return p / 255.0;
}

// ---- 折射（Refraction）：形状覆盖度 + 朝盒心双线性重采样 + 色散 ----
// 与 GL / 软件 `Painter::refract_region` + `detail::sample_bilinear` 逐项同构：形状内像素按
// 「到边界内侧深度」线性衰减的位移朝盒心取样，色散档 R/B 各多走一档。wgpu 帧缓冲行 0 在顶部，
// 绝对设备像素直接取自 in.fb.xy（无需翻转）；region/shape 坐标均为自顶向下设备像素。
fn refr_sd(p: vec2f) -> f32 {
    let r = min(g.ctl.x, min(g.shape.z, g.shape.w));
    let q = abs(p - g.shape.xy) - g.shape.zw + vec2f(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2f(0.0))) - r;
}

fn refr_fetch(c: vec2i) -> vec4f {
    return floor(textureLoad(t_src, c, 0) * 255.0 + 0.5);
}

fn refr_bilinear(s: vec2f) -> vec4f {
    let max_x = g.region.z - 1.0;
    let max_y = g.region.w - 1.0;
    let cl = clamp(s, vec2f(0.0), vec2f(max_x, max_y));
    let lo = floor(cl);
    let hi = min(lo + vec2f(1.0), vec2f(max_x, max_y));
    let tx = cl.x - lo.x;
    let ty = cl.y - lo.y;
    let o0 = vec2i(i32(g.region.x), i32(g.region.y));
    let tl = refr_fetch(o0 + vec2i(i32(lo.x), i32(lo.y)));
    let tr = refr_fetch(o0 + vec2i(i32(hi.x), i32(lo.y)));
    let ll = refr_fetch(o0 + vec2i(i32(lo.x), i32(hi.y)));
    let lr = refr_fetch(o0 + vec2i(i32(hi.x), i32(hi.y)));
    let top = tl + tx * (tr - tl);
    let bot = ll + tx * (lr - ll);
    return floor(top + ty * (bot - top) + 0.5);
}

fn refr_mix1(p: f32, s: f32, cov: f32) -> f32 {
    return clamp(p + trunc(cov * (s - p)), 0.0, 255.0);
}

@fragment
fn fs_refraction(in: VSOut) -> @location(0) vec4f {
    let gp = floor(in.fb.xy);
    let s4 = refr_fetch(vec2i(i32(gp.x), i32(gp.y)));
    let lp = gp - g.region.xy;
    var cov = 1.0;
    if (g.ctl.y > 0.5) {
        cov = clamp(0.5 - refr_sd(gp), 0.0, 1.0);
        if (cov <= 0.0) {
            return s4 / 255.0;
        }
    }
    let d = g.shape.xy - gp;
    let dlen = length(d);
    if (dlen <= 0.0) {
        return s4 / 255.0;
    }
    let dir = d / dlen;
    let depth = max(0.0, -refr_sd(gp));
    let mag = g.fx.x * (1.0 - min(depth, g.fx.y) / g.fx.y);
    if (mag <= 0.0) {
        return s4 / 255.0;
    }
    let base = lp + dir * mag;
    if (g.fx.z == 0.0) {
        let smp = refr_bilinear(base);
        return vec4f(refr_mix1(s4.x, smp.x, cov), refr_mix1(s4.y, smp.y, cov), refr_mix1(s4.z, smp.z, cov),
                     refr_mix1(s4.w, smp.w, cov)) / 255.0;
    }
    let sr = refr_bilinear(base + dir * g.fx.z);
    let sg = refr_bilinear(base);
    let sb = refr_bilinear(base - dir * g.fx.z);
    return vec4f(refr_mix1(s4.x, sr.x, cov), refr_mix1(s4.y, sg.y, cov), refr_mix1(s4.z, sb.z, cov),
                 refr_mix1(s4.w, sg.w, cov)) / 255.0;
}

// compute mip 链（capabilities().compute 的实路径）：每线程对上一级 2×2 盒均值写一级
// mip。rgba8unorm 逐 texel 精确 /255 域，×0.25 求和即整数域盒平均——奇数尺寸边缘经
// 钳位重复取样兜底（WebGPU 允许非 2 幂 mip 逐级 ceil/2）。
@compute @workgroup_size(8, 8)
fn cs_mip(@builtin(global_invocation_id) gid: vec3u) {
    let dd = textureDimensions(t_mip_dst);
    if (gid.x >= dd.x || gid.y >= dd.y) {
        return;
    }
    let sd = textureDimensions(t_mip_src);
    let sx = gid.x * 2u;
    let sy = gid.y * 2u;
    var acc = vec4f(0.0);
    for (var dy: u32 = 0u; dy < 2u; dy = dy + 1u) {
        for (var dx: u32 = 0u; dx < 2u; dx = dx + 1u) {
            let p = vec2u(min(sx + dx, sd.x - 1u), min(sy + dy, sd.y - 1u));
            acc = acc + textureLoad(t_mip_src, p, 0);
        }
    }
    textureStore(t_mip_dst, vec2u(gid.x, gid.y), acc * 0.25);
}

// ---- 区域效果 compute 实路径（capabilities().compute 兑现项，公式与 fs_blur/fs_blend/fs_mask
// 同源：blur_tap/blend_rgb/mask_base 单一来源）。约定：gid = 区域本地索引，源纹素与目标像素
// 同址（q = region.xy + gid，1:1 映射下与片元路的 NEAREST/LINEAR-in.uv 取值逐位等价——
// LINEAR 恰落纹素中心权重 1），区域外线程整体早退。区域合成（DrawLayer）维持片元路：
// 画布是 MSAA 批式累加目标，compute 读-改-写需逐条 resolve+load 整幅往返并断合批，非收益方向。

@compute @workgroup_size(8, 8)
fn cs_blur(@builtin(global_invocation_id) gid: vec3u) {
    let ipx = vec2f(f32(gid.x), f32(gid.y));
    let sz = g.region.zw;
    if (ipx.x >= sz.x || ipx.y >= sz.y) {
        return;
    }
    let r = i32(g.tex_ctl.z);
    let diry = g.tex_ctl.w > 0.5;
    // 整数域累加 + 整数除法求均值：浮点除法在部分驱动上会把 f32(2r+1) 降解为倒数乘，
    // floor(3v/d) 在 v≡0 (mod d) 时丢 1 LSB（实测每趟 −1）；整数除法是精确截断，
    // /255.0 后的 unorm8 RN 存储吸收最后一 ulp，与 CPU 参考 floor(acc/窗口长) 逐位一致。
    var acc = vec4i(0);
    for (var k: i32 = -r; k <= r; k = k + 1) {
        let p = vec2i(g.region.xy + blur_tap(ipx, k, diry, sz));
        acc = acc + vec4i(floor(textureLoad(t_src, p, 0) * 255.0 + 0.5));
    }
    textureStore(t_fx_dst, vec2i(g.region.xy + ipx), vec4f(acc / (2 * r + 1)) / 255.0);
}

@compute @workgroup_size(8, 8)
fn cs_blend(@builtin(global_invocation_id) gid: vec3u) {
    let ipx = vec2f(f32(gid.x), f32(gid.y));
    let sz = g.region.zw;
    if (ipx.x >= sz.x || ipx.y >= sz.y) {
        return;
    }
    let q = vec2i(g.region.xy + ipx);
    let s4 = floor(textureLoad(t_src, q, 0) * 255.0 + 0.5);
    let s = s4.rgb / 255.0;
    let r = blend_rgb(s, g.fx.rgb, i32(g.ctl.w));
    let outc = clamp(s + g.fx.a * (r - s), vec3f(0.0), vec3f(1.0));
    textureStore(t_fx_dst, q, vec4f(outc, s4.a / 255.0));
}

@compute @workgroup_size(8, 8)
fn cs_mask(@builtin(global_invocation_id) gid: vec3u) {
    let ipx = vec2f(f32(gid.x), f32(gid.y));
    let sz = g.region.zw;
    if (ipx.x >= sz.x || ipx.y >= sz.y) {
        return;
    }
    let q = vec2i(g.region.xy + ipx);
    let base = clamp(mask_base(i32(g.ctl.z), ipx, sz), 0.0, 1.0);
    let factor = 1.0 - g.fx.a * (1.0 - base);
    let s4 = floor(textureLoad(t_src, q, 0) * 255.0 + 0.5);
    let rgb = clamp(floor(s4.rgb / 255.0 * factor * 255.0), vec3f(0.0), vec3f(255.0));
    textureStore(t_fx_dst, q, vec4f(rgb / 255.0, s4.a / 255.0));
}

@compute @workgroup_size(8, 8)
fn cs_color_matrix(@builtin(global_invocation_id) gid: vec3u) {
    let ipx = vec2f(f32(gid.x), f32(gid.y));
    let sz = g.region.zw;
    if (ipx.x >= sz.x || ipx.y >= sz.y) {
        return;
    }
    let q = vec2i(g.region.xy + ipx);
    let s4 = floor(textureLoad(t_src, q, 0) * 255.0 + 0.5);
    textureStore(t_fx_dst, q, color_matrix_px(s4) / 255.0);
}

@compute @workgroup_size(8, 8)
fn cs_noise(@builtin(global_invocation_id) gid: vec3u) {
    let local = vec2f(f32(gid.x), f32(gid.y));
    if (local.x >= g.region.z || local.y >= g.region.w) {
        return;
    }
    let p = g.region.xy + local;
    let s4 = floor(textureLoad(t_src, vec2i(p), 0) * 255.0 + 0.5);
    textureStore(t_fx_dst, vec2i(p), noise_px(s4, p) / 255.0);
}
)";

// 顶点布局与 GL 路径同构：20 字节（pos2f + uv2f + color4ub 归一化）。
struct Vertex {
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
};

static_assert(sizeof(Vertex) == 20, "vertex layout must stay packed at 20 bytes");

// uniform 块（与 WGSL Globals 逐 vec4f 对齐，288 字节）。
struct Globals {
    float cv4[4] = {};
    float clip[4] = {};
    float clip_ctl[4] = {};
    float shape[4] = {};
    float grad_ab[4] = {};
    float grad_cd[4] = {};
    float ctl[4] = {};
    float fx[4] = {};
    float region[4] = {};
    float canvas_ctl[4] = {};
    float tex_ctl[4] = {};
    float cm_r0[4] = {};
    float cm_r1[4] = {};
    float cm_r2[4] = {};
    float cm_r3[4] = {};
    float cm_off[4] = {};
    float cm_ctl[4] = {};
    float noise_ctl[4] = {};
};

static_assert(sizeof(Globals) == 288, "uniform block must stay 288 bytes");

// ---- 管线目录：21 条（含 solid 无混合变体与 image PMA/直色变体）× 2 采样数集 ----
// 混合语义：std = 直色 src-over（color SRC_ALPHA/OMSA + alpha ONE/OMSA）；pma = 全量
// ONE/OMSA（PMA 内容）；none = 直写替换（ClearRect 与效果回写族）。

enum class PipeId : std::uint8_t {
    Solid = 0,
    SolidNo,  ///< ClearRect：无混合直写零
    Border,
    Grad,
    ImagePma,  ///< DrawImage / Composite（PMA 混合）
    ImageSrc,  ///< DrawLayer（层内容直色 src-over）
    Text,
    Shadow,
    Blur,
    Blend,
    Mask,
    ColorMatrix,  ///< 颜色矩阵区域效果（片元 / compute 双路）
    Noise,  ///< 噪声区域效果（片元 / compute 双路）
    BackdropH,  ///< 背景滤镜水平遍（形状掩码 box blur）
    BackdropV,  ///< 背景滤镜垂直遍 + 快照还原 + 颜色调整 + 染色
    Refraction,  ///< 折射区域效果（形状掩码朝盒心双线性重采样 + 色散）
    ShadowSdf,  ///< 形状阴影（圆角盒 SDF + spread/内阴影/模糊）
    BorderGrad,  ///< 渐变描边（环带覆盖 + 投影轴 LUT 采样）
    Ellipse,  ///< 椭圆填充 / 圈带描边（归一化半径近似 SDF）
    Copy,  ///< 效果 B pass 区域回写 + present 上屏
    TextColor,  ///< 彩色字形（RGBA8 图集、.bgra swizzle、PMA 混合）
    Count
};

struct PipeSpec {
    const char *fs;  ///< 片元入口名
    int blend;  ///< 0 = 无混合，1 = 直色 src-over，2 = PMA
};

// 批 key 基管线（GL 路径 Pipeline 同构；Solid 无混合 / Image PMA 变体在 flush 期解析）。
enum class BasePipe : std::uint8_t {
    Solid = 0,
    Border = 1,
    Grad = 2,
    Image = 3,
    Text = 4,
    Shadow = 5,
    ShadowSdf = 6,
    BorderGrad = 7,
    Ellipse = 8,
    TextColor = 9
};

constexpr PipeSpec AURORA_PIPE_SPECS[static_cast<std::size_t>(PipeId::Count)] = {
    PipeSpec{.fs = "fs_solid", .blend = 1},      PipeSpec{.fs = "fs_solid", .blend = 0},
    PipeSpec{.fs = "fs_border", .blend = 1},     PipeSpec{.fs = "fs_grad", .blend = 1},
    PipeSpec{.fs = "fs_image", .blend = 2},      PipeSpec{.fs = "fs_image", .blend = 1},
    PipeSpec{.fs = "fs_text", .blend = 1},       PipeSpec{.fs = "fs_shadow", .blend = 1},
    PipeSpec{.fs = "fs_blur", .blend = 0},       PipeSpec{.fs = "fs_blend", .blend = 0},
    PipeSpec{.fs = "fs_mask", .blend = 0},       PipeSpec{.fs = "fs_color_matrix", .blend = 0},
    PipeSpec{.fs = "fs_noise", .blend = 0},      PipeSpec{.fs = "fs_backdrop_h", .blend = 0},
    PipeSpec{.fs = "fs_backdrop_v", .blend = 0}, PipeSpec{.fs = "fs_refraction", .blend = 0},
    PipeSpec{.fs = "fs_shadow_sdf", .blend = 1}, PipeSpec{.fs = "fs_border_grad", .blend = 1},
    PipeSpec{.fs = "fs_ellipse", .blend = 1},    PipeSpec{.fs = "fs_copy", .blend = 0},
    PipeSpec{.fs = "fs_text_color", .blend = 2},
};

constexpr std::uint64_t AURORA_UNIFORM_ALIGN = 256;  // uniform buffer offset 对齐下限
constexpr std::uint32_t AURORA_MSAA_SAMPLES = 4;

// ---- 缓存容量（与 GL 路径同参）----
constexpr int AURORA_LUT_WIDTH = 256;
constexpr std::size_t AURORA_LUT_CACHE_CAP = 64;
constexpr std::size_t AURORA_IMAGE_CACHE_CAP = 64;
constexpr int AURORA_GLYPH_PAGE = 1024;
constexpr int AURORA_GLYPH_PAGE_MAX = 2048;
constexpr std::size_t AURORA_GLYPH_PAGE_CAP = 8;  // 灰度页池上限（8 × 1 MB）
// 彩色图集总内存预算（RGBA8 页 4 MB/常规页、16 MB/2048 超大页；超预算即 LRU 淘汰）。
constexpr std::size_t AURORA_GLYPH_COLOR_BUDGET = std::size_t{16} * 1024U * 1024U;

// 软件端 sample_gradient（painter.cpp）的逐位镜像，仅供 LUT 生成期采样（同 GL 路径）：
// texel j 以 t = j/255 取值——含 t<=0 取首色、t>=1 取尾色、无区间命中回落尾色的全部行为。
auto sample_gradient_lut(const std::vector<Color> &colors, const std::vector<float> &stops, float t) -> Color {
    if (colors.empty()) {
        return Color{};
    }
    if (colors.size() == 1 || t <= 0.0F) {
        return colors.front();
    }
    if (t >= 1.0F) {
        return colors.back();
    }
    const std::size_t n = std::min(colors.size(), stops.size());
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (t >= stops[i] && t <= stops[i + 1]) {
            const float range = stops[i + 1] - stops[i];
            const float frac = (range > 0.0F) ? (t - stops[i]) / range : 0.0F;
            const Color &a = colors[i];
            const Color &b = colors[i + 1];
            return Color{
                // NOLINTBEGIN(*-narrowing-conversions)
                static_cast<std::uint8_t>(a.r + ((b.r - a.r) * frac)),
                static_cast<std::uint8_t>(a.g + ((b.g - a.g) * frac)),
                static_cast<std::uint8_t>(a.b + ((b.b - a.b) * frac)),
                static_cast<std::uint8_t>(a.a + ((b.a - a.a) * frac)),
                // NOLINTEND(*-narrowing-conversions)
            };
        }
    }
    return colors.back();
}

auto sv(const char *s) -> WGPUStringView { return WGPUStringView{.data = s, .length = std::strlen(s)}; }

auto sv_view(const WGPUStringView &v) -> std::string {
    if (v.data == nullptr) {
        return {};
    }
    const std::size_t len = v.length == WGPU_STRLEN ? std::strlen(v.data) : v.length;
    return std::string{v.data, len};
}

auto hex_u32(std::uint32_t v) -> std::string {
    std::string s(8, '0');
    for (int i = 7; i >= 0; --i) {
        const auto *digits = "0123456789abcdef";
        s[static_cast<std::size_t>(i)] = digits[v & 0xFU];  // NOLINT(*-pro-bounds-pointer-arithmetic)
        v >>= 4U;
    }
    return s;
}

// 类型化 Release（webgpu.h 无泛型 wgpuObjectRelease）：置空 + 调用对应 Release 函数。
template <typename T>
void wgpu_release(T &obj, void (*release_fn)(T)) {
    if (obj != nullptr) {
        release_fn(obj);
        obj = nullptr;
    }
}

// 顶点属性布局（与 Vertex 逐字段对应）：pos/uv Float32x2 × 2 + color Unorm8x4。
// format 枚举无 0 枚举项（webgpu.h 的 INIT 语义以 0 占位），逐项显式初始化。
auto wgpu_vertex_attributes() -> std::array<WGPUVertexAttribute, 3> {
    return {WGPUVertexAttribute{.format = WGPUVertexFormat_Float32x2, .offset = 0, .shaderLocation = 0},
            WGPUVertexAttribute{.format = WGPUVertexFormat_Float32x2, .offset = 8, .shaderLocation = 1},
            WGPUVertexAttribute{.format = WGPUVertexFormat_Unorm8x4, .offset = 16, .shaderLocation = 2}};
}
}  // namespace

// ============================================================
// 材质效果命令的按能力位降级观测点（与 gpu_gl_rhi.cpp 同形）
// ============================================================

namespace {
/// @brief 材质效果命令的稳定英文标识（只用于日志定位「哪一类命令被降级」，不进任何数据面）。
[[nodiscard]] auto effect_cmd_name(CmdKind kind) -> const char * {
    switch (kind) {
        case CmdKind::BackdropFilter:
            return "backdrop_filter";
        case CmdKind::Refraction:
            return "refraction";
        case CmdKind::ColorMatrix:
            return "color_matrix";
        case CmdKind::Noise:
            return "noise";
        case CmdKind::ShadowSDF:
            return "shadow_sdf";
        case CmdKind::BorderGradient:
            return "border_gradient";
        case CmdKind::Ellipse:
            return "ellipse";
        case CmdKind::EllipseStroke:
            return "ellipse_stroke";
        default:
            return "unknown";
    }
}

/// @brief 效果命令对应能力位的取值。
///
/// `RhiCapabilities` 只列 backdrop_filter / refraction / color_matrix / noise 四位；形状阴影 /
/// 渐变描边 / 椭圆族**无独立能力位**，按「后端未申报」处理（口径见 specification/03 §11.2）。
[[nodiscard]] auto effect_cmd_supported(const RhiCapabilities &caps, CmdKind kind) -> bool {
    switch (kind) {
        case CmdKind::BackdropFilter:
            return caps.backdrop_filter;
        case CmdKind::Refraction:
            return caps.refraction;
        case CmdKind::ColorMatrix:
            return caps.color_matrix;
        case CmdKind::Noise:
            return caps.noise;
        default:
            return false;
    }
}

/// @brief 材质效果命令按能力位降级的观测点：计入 `FrameStats::skipped_cmds`，并在该命令种类
/// **首次**被跳过时记一条 Warn。
///
/// 告警去重口径：**进程级、按 `CmdKind` 每种各一次**（位掩码式集合去重，与 `SoftwareRhi` 的
/// `layer_miss_warned_` 同一思路；提案明确不引入时间窗限流器）。不采用「一个进程级 bool 罩住全部
/// 原语」的写法——那种形态下八类效果只在最先触发的一类留痕，无法据此判断还缺哪些效果。
/// 单线程 UI 模型：静态掩码与后端其余状态同口径，无并发访问。
auto note_effect_cmd_skipped(CmdKind kind, const RhiCapabilities &caps, WgpuRhi::FrameStats &stats) -> void {
    ++stats.skipped_cmds;
    if (effect_cmd_supported(caps, kind)) {
        // 能力位已申报却落到跳过分支 = 申报与实现脱节（当前 wgpu 路径不会出现）：只计数，不重复告警。
        return;
    }
    static std::uint64_t warned_mask = 0U;
    const auto bit = std::uint64_t{1} << static_cast<unsigned>(static_cast<std::uint8_t>(kind));
    if ((warned_mask & bit) != 0U) {
        return;
    }
    warned_mask |= bit;
    AURORA_LOG_WARN("gpu-wgpu", "effect command ", effect_cmd_name(kind),
                    " skipped: capability bit not advertised by this backend, frame output lacks it");
}
}  // namespace

// ============================================================
// Impl：全部 wgpu 资源与帧状态（pimpl，wgpu 头不外泄）
// ============================================================

struct WgpuRhi::Impl {  // NOLINT(clang-analyzer-optin.performance.Padding)
    // 单实例 pimpl：字段按语义分组（对象层级 / surface / 帧目标 / 缓存 / 批状态…），
    // 不为压缩 52B padding 打乱可读性，故显式豁免填充告警。
    // ---- 对象层级 ----
    WGPUInstance instance = nullptr;
    WGPUAdapter adapter = nullptr;
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    bool device_ok = false;
    bool compute_cap = false;  // capabilities().compute（GL/GLES 后端为 false）
    WGPUBackendType adapter_backend = WGPUBackendType_Undefined;

    WgpuRhiOptions options;

    // ---- surface（宿主模式）----
    WGPUSurface surface = nullptr;
    bool surface_configured = false;
    int surface_cw = 0;
    int surface_ch = 0;
    WGPUTextureFormat surface_format = WGPUTextureFormat_Undefined;
    WGPUPresentMode present_mode = WGPUPresentMode_Fifo;

    // ---- 帧目标：MSAA 附着 + resolve 画布纹理 + 效果中转 alt + 1×1 占位 ----
    struct Tex {
        WGPUTexture tex = nullptr;
        WGPUTextureView view = nullptr;
        int width = 0;
        int height = 0;
    };

    Tex canvas{};  ///< RGBA8 resolve 目标（可采样 + 读回拷贝源）
    Tex msaa{};  ///< 4x 渲染附着（不可采样，pass 关闭时自动 resolve）
    Tex alt{};  ///< 画布区域效果 A pass 目标（≥ 画布尺寸，层效果可撑大）
    Tex fx_snap{};  ///< 背景滤镜快照（画布→快照区域拷贝；避免采样同时作为 resolve 目标的画布）
    Tex dummy{};  ///< 1×1 RGBA8 全零：批不采样时的 binding 1 占位
    int device_w = 0;
    int device_h = 0;

    // ---- 采样器（bind group 恒绑三枚；着色器按管线取用）----
    WGPUSampler samp_point = nullptr;
    WGPUSampler samp_linear = nullptr;
    WGPUSampler samp_mip = nullptr;  // Linear/Linear + 三线性 mip（静态大图降采样）

    // ---- 着色器 / 管线 ----
    WGPUShaderModule shader = nullptr;
    WGPUBindGroupLayout bgl = nullptr;
    WGPUPipelineLayout pipeline_layout = nullptr;
    WGPURenderPipeline pipes1[static_cast<std::size_t>(PipeId::Count)] = {};  // 采样数 1：层 pass / alt pass / present
    WGPURenderPipeline pipes4[static_cast<std::size_t>(PipeId::Count)] = {};  // 采样数 4：画布 MSAA pass
    WGPURenderPipeline pipe_present = nullptr;  // vs_present + fs_copy（surface 格式）
    WGPUTextureFormat present_format = WGPUTextureFormat_Undefined;
    // compute mip 链管线（仅 compute_cap 时创建；binding5 源纹理 + binding6 storage 目标）
    WGPUBindGroupLayout bgl_mip = nullptr;
    WGPUPipelineLayout pipeline_layout_mip = nullptr;
    WGPUComputePipeline pipe_mip = nullptr;
    // 区域效果 compute 管线（同样仅 compute_cap 时创建；binding0 uniform + binding1 源 +
    // binding7 storage 写出）。任一为 null = 创建失败，对应效果族回落片元路（不降级能力位）。
    WGPUBindGroupLayout bgl_fx = nullptr;
    WGPUPipelineLayout pipeline_layout_fx = nullptr;
    WGPUComputePipeline pipe_blur = nullptr;
    WGPUComputePipeline pipe_blend = nullptr;
    WGPUComputePipeline pipe_mask = nullptr;
    WGPUComputePipeline pipe_color_matrix = nullptr;
    WGPUComputePipeline pipe_noise = nullptr;
    // 区域效果 compute 路总开关（见 WgpuRhi::set_compute_effects_enabled）：false = 三效果族
    // 强制片元兜底路，如同管线未建；cs_mip 不受影响。默认 true。
    bool fx_compute_enabled = true;

    // ---- 顶点/uniform 帧内环（CPU 暂存 + GPU 镜像；扩容时整体重放暂存，偏移稳定）----
    // 帧内各批共用一次 submit：同区域 writeBuffer 只保留最后一次写，故每批写独立区段。
    WGPUBuffer vertex_buf = nullptr;
    std::uint64_t vertex_cap = 0;
    std::vector<std::uint8_t> vstage;
    WGPUBuffer uniform_buf = nullptr;
    std::uint64_t uniform_cap = 0;
    std::vector<std::uint8_t> ustage;

    // ---- 帧状态 ----
    WGPUCommandEncoder encoder = nullptr;
    WGPURenderPassEncoder pass = nullptr;  // 当前打开的目标 pass（效果序列中可短暂为空）
    WGPUTextureView frame_view = nullptr;  // 本帧 swapchain view（持有引用，帧尾释放）
    // swapchain 纹理本体引用：⚠️ 必须活到 submit/present 之后（texture_arrays example 同序），
    // 提前释放会让 wgpu-core 在提交时判定「附着纹理已销毁」直接 Validation Error panic。
    WGPUTexture frame_tex = nullptr;

    enum class PassKind : std::uint8_t { None = 0, Canvas, Layer, Alt };

    PassKind pass_kind = PassKind::None;
    bool frame_open = false;

    // 裁剪态（批 key 成员；变化即断批）
    struct ClipState {
        bool on = false;
        Rect rect{};
        float radius = 0.0F;
        bool aa = true;
        auto operator==(const ClipState &) const -> bool = default;
    };

    // 批 key：任一成员变化即 flush 当前批（对照 gpu_gl_rhi.cpp::BatchKey；GL 纹理名换
    // wgpu view 指针——view 即内容身份，同内容同 view 可合批）。
    struct BatchKey {
        BasePipe pipeline = BasePipe::Solid;  // 基管线（Solid/Border/Grad/Image/Text/Shadow）
        ClipState clip{};
        bool blend_off = false;  // Solid：ClearRect 无混合变体
        bool blend_pma = false;  // Image：PMA 混合变体
        // Border / Shadow 共用 shape 盒（逻辑 dp 中心 + 半宽半高）
        float shape_cx = 0.0F;
        float shape_cy = 0.0F;
        float shape_hw = 0.0F;
        float shape_hh = 0.0F;
        float border_radius = 0.0F;  // Border 专用
        float border_width = 0.0F;
        float shadow_blur = 0.0F;  // Shadow 专用
        // ShadowSdf 专用：形状盒（设备像素，复用 shape_cx/cy/hw/hh）+ 半径/模糊/内阴影标志
        float sdf_radius = 0.0F;
        float sdf_blur = 0.0F;
        float sdf_inner = 0.0F;
        // BorderGrad 专用：渐变轴（复用 grad_ax/ay 作方向、view 作 LUT）+ 中心/投影归一
        float grad_cx = 0.0F;
        float grad_cy = 0.0F;
        float grad_inv_extent = 0.0F;
        // Ellipse 专用：环带宽度（设备像素；<= 0 = 填充）
        float ellipse_stroke = 0.0F;
        // Grad 专用：渐变几何参数 + LUT view
        bool grad_radial = false;
        float grad_ax = 0.0F;
        float grad_ay = 0.0F;
        float grad_bx = 0.0F;
        float grad_by = 0.0F;
        float grad_r = 0.0F;
        // Image 专用
        bool pma_in_shader = false;  // 1 = 直色纹理片元内 PMA（常驻流式通道）
        bool nearest_filter = false;  // Composite/DrawLayer 逐像素 floor 取样
        bool use_mip = false;  // 静态大图：三线性 mip 采样（compute 链已生成）
        // 源纹理 view（Grad LUT / Image / 字形页 / 层纹理；nullptr = dummy 占位）
        WGPUTextureView view = nullptr;
        auto operator==(const BatchKey &) const -> bool = default;
    };

    std::vector<ClipState> clip_stack;
    std::vector<Vertex> verts;
    BatchKey key{};
    bool key_active = false;
    double alpha = 1.0;
    float scale = 1.0F;  // 设备像素 / 逻辑 dp

    // ---- 渐变 LUT 缓存（键 = 色标数组内容精确比对；容量溢出整体清空）----
    struct LutEntry {
        std::vector<Color> colors;
        std::vector<float> stops;
        Tex tex{};
    };

    std::vector<LutEntry> lut_cache;

    // ---- 图像纹理缓存（键 = content_hash ^ 维度混列；PMA 上传）----
    struct ImageTexEntry {
        std::uint64_t hash = 0;
        int width = 0;
        int height = 0;
        Tex tex{};
        int mip_levels = 1;  // compute 链级数（1 = 无 mip：GLES 后端 / 小图）
        bool mips_pending = false;  // 新建帧首次使用前生成（需 pass 关闭 + encoder 直录）
    };

    std::vector<ImageTexEntry> image_cache;

    // ---- GPU 字形图集（多页 R8 架式打包 + LRU 页淘汰，同 GL 策略）----
    struct GlyphSlotRect {
        WGPUTextureView view = nullptr;  // 所在页纹理 view（跨页文本自然断批）
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        float u0 = 0.0F;
        float v0 = 0.0F;
        float u1 = 0.0F;
        float v1 = 0.0F;
    };

    struct GlyphPage {
        Tex tex{};
        bool color = false;  // true = RGBA8 彩色页；false = R8 灰度页
        int pack_x = 0;
        int pack_y = 0;
        int pack_row_h = 0;
        std::uint64_t lru = 0;
    };

    std::unordered_map<std::uint64_t, GlyphSlotRect> glyph_slots;
    std::vector<GlyphPage> glyph_pages;
    int active_glyph_page = -1;  // 灰度当前放置页下标
    int active_color_page = -1;  // 彩色当前放置页下标
    std::uint64_t glyph_lru_clock = 0;
    int glyph_page_size = AURORA_GLYPH_PAGE;

    // ---- 常驻流式纹理槽（键寻址；直色上传，不参与通用缓存淘汰）----
    struct StreamSlot {
        Tex tex{};
        int width = 0;
        int height = 0;
        std::uint64_t version = 0;  // 已上传内容对应的流式版本
    };

    std::unordered_map<std::uint64_t, StreamSlot> stream_slots;

    // ---- GPU 层缓存（常驻层纹理 + 效果采样拷贝 aux，惰性分配）----
    struct LayerEntry {
        Tex tex{};
        Tex aux{};  // 层内效果的采样拷贝（首次效果时分配）
        int width = 0;
        int height = 0;
    };

    struct LayerFrame {
        std::uint64_t key = 0;
        std::vector<ClipState> saved_clip;
        double saved_alpha = 1.0;
        int width = 0;
        int height = 0;
        float logical_w = 0.0F;
        float logical_h = 0.0F;
    };

    std::unordered_map<std::uint64_t, LayerEntry> layer_cache;
    std::vector<LayerFrame> layer_stack;
    bool layer_miss_warned = false;  // DrawLayer 未命中告警只发一次

    WgpuRhi::FrameStats stats;

    // ---- readback（离屏诊断通道）----
    WGPUBuffer readback = nullptr;
    std::uint64_t readback_cap = 0;
    std::uint64_t readback_len = 0;
    std::uint32_t readback_bpr = 0;
    bool map_done = false;
    bool map_armed = false;
    bool readback_enabled = true;  // 离屏帧尾是否录读回 copy + 登记 map（见 set_readback_enabled）
    bool readback_mapped = false;  // 自行跟踪映射态：v29 的 wgpuBufferGetMapState 是 unimplemented 存根，调用即 panic

    std::vector<std::uint8_t> upload_scratch;  // writeTexture 行 256 对齐暂存

    // ---- 异步回调状态 ----
    bool cb_done = false;
    std::string cb_error;
    /// 未捕获设备错误的累计计数（回调里递增，创建口前后比对判「能力不具备」）。
    std::atomic<std::uint64_t> uncaptured_errors{0};

    Impl() = default;

    explicit Impl(const WgpuRhiOptions &opts) : options(opts) {
        if (!init_instance() || !init_adapter() || !init_device()) {
            shutdown();
            return;
        }
        if (options.native_window != nullptr && !create_surface()) {
            shutdown();
            return;
        }
        if (!init_gpu()) {
            shutdown();
            return;
        }
        device_ok = true;
        AURORA_LOG_INFO("gpu-wgpu", "backend up (", backend_name(adapter_backend),
                        ", surface=", surface != nullptr ? "host" : "offscreen", ")");
    }

    ~Impl() { shutdown(); }
    Impl(const Impl &) = delete;
    auto operator=(const Impl &) -> Impl & = delete;
    Impl(Impl &&) = delete;
    auto operator=(Impl &&) -> Impl & = delete;

    void shutdown() {
        wgpu_release(pass, wgpuRenderPassEncoderRelease);
        wgpu_release(encoder, wgpuCommandEncoderRelease);
        wgpu_release(readback, wgpuBufferRelease);
        wgpu_release(uniform_buf, wgpuBufferRelease);
        wgpu_release(vertex_buf, wgpuBufferRelease);
        for (std::size_t i = 0; i < static_cast<std::size_t>(PipeId::Count); ++i) {
            wgpu_release(pipes1[i], wgpuRenderPipelineRelease);  // NOLINT(*-pro-bounds-constant-array-index)
            wgpu_release(pipes4[i], wgpuRenderPipelineRelease);  // NOLINT(*-pro-bounds-constant-array-index)
        }
        wgpu_release(pipe_present, wgpuRenderPipelineRelease);
        wgpu_release(pipe_mip, wgpuComputePipelineRelease);
        wgpu_release(pipeline_layout_mip, wgpuPipelineLayoutRelease);
        wgpu_release(bgl_mip, wgpuBindGroupLayoutRelease);
        wgpu_release(pipe_blur, wgpuComputePipelineRelease);
        wgpu_release(pipe_blend, wgpuComputePipelineRelease);
        wgpu_release(pipe_mask, wgpuComputePipelineRelease);
        wgpu_release(pipe_color_matrix, wgpuComputePipelineRelease);
        wgpu_release(pipe_noise, wgpuComputePipelineRelease);
        wgpu_release(pipeline_layout_fx, wgpuPipelineLayoutRelease);
        wgpu_release(bgl_fx, wgpuBindGroupLayoutRelease);
        for (LutEntry &e : lut_cache) {
            release_tex(&e.tex);
        }
        lut_cache.clear();
        for (ImageTexEntry &e : image_cache) {
            release_tex(&e.tex);
        }
        image_cache.clear();
        for (GlyphPage &pg : glyph_pages) {
            release_tex(&pg.tex);
        }
        glyph_pages.clear();
        glyph_slots.clear();
        for (auto &val : stream_slots | std::views::values) {
            release_tex(&val.tex);
        }
        stream_slots.clear();
        for (auto &val : layer_cache | std::views::values) {
            release_tex(&val.tex);
            release_tex(&val.aux);
        }
        layer_cache.clear();
        release_tex(&canvas);
        release_tex(&msaa);
        release_tex(&alt);
        release_tex(&fx_snap);
        release_tex(&dummy);
        wgpu_release(samp_point, wgpuSamplerRelease);
        wgpu_release(samp_linear, wgpuSamplerRelease);
        wgpu_release(samp_mip, wgpuSamplerRelease);
        wgpu_release(pipeline_layout, wgpuPipelineLayoutRelease);
        wgpu_release(bgl, wgpuBindGroupLayoutRelease);
        wgpu_release(shader, wgpuShaderModuleRelease);
        wgpu_release(frame_view, wgpuTextureViewRelease);
        wgpu_release(frame_tex, wgpuTextureRelease);
        wgpu_release(surface, wgpuSurfaceRelease);
        wgpu_release(queue, wgpuQueueRelease);
        wgpu_release(device, wgpuDeviceRelease);
        wgpu_release(adapter, wgpuAdapterRelease);
        wgpu_release(instance, wgpuInstanceRelease);
        device_ok = false;
    }

    // ---- 异步初始化（v29 全异步：回调 + 事件泵）----

    // 未捕获错误的自卫回调。wgpu-native 的**默认**处理器直接 non-unwinding panic：无 GPU /
    // 软件适配器的环境里一次管线校验失败即杀掉整个进程（CI 实测：utest_wgpu_rhi 在
    // ensure_pipelines 的 wgpuDeviceCreateRenderPipeline 上 abort，连不上降级路径）。
    // 装上本回调后错误只落日志与计数，创建口照旧返回 null，由调用点按「能力不具备」收场。
    // 计数同时兜住「返回非 null 的坏管线」：创建前后比对，有增量即判不可用。
    static void on_uncaptured_error_cb(WGPUDevice const * /*device*/, WGPUErrorType type, WGPUStringView msg, void *u1,
                                       void * /*u2*/) {
        auto *self = static_cast<Impl *>(u1);
        if (self != nullptr) {
            self->uncaptured_errors.fetch_add(1, std::memory_order_relaxed);
        }
        AURORA_LOG_ERROR("gpu-wgpu", "uncaptured device error (type=", static_cast<unsigned>(type),
                         "): ", sv_view(msg));
    }

    static void on_adapter_cb(WGPURequestAdapterStatus status, WGPUAdapter ad, WGPUStringView msg, void *u1,
                              void * /*u2*/) {
        auto *self = static_cast<Impl *>(u1);
        self->cb_done = true;
        if (status == WGPURequestAdapterStatus_Success && ad != nullptr) {
            self->adapter = ad;  // PassedWithOwnership
            return;
        }
        self->cb_error = "requestAdapter: " + sv_view(msg);
    }

    static void on_device_cb(WGPURequestDeviceStatus status, WGPUDevice dev, WGPUStringView msg, void *u1,
                             void * /*u2*/) {
        auto *self = static_cast<Impl *>(u1);
        self->cb_done = true;
        if (status == WGPURequestDeviceStatus_Success && dev != nullptr) {
            self->device = dev;
            return;
        }
        self->cb_error = "requestDevice: " + sv_view(msg);
    }

    static void on_map_cb(WGPUMapAsyncStatus status, WGPUStringView msg, void *u1, void * /*u2*/) {
        auto *self = static_cast<Impl *>(u1);
        self->map_done = true;
        if (status == WGPUMapAsyncStatus_Success) {
            self->readback_mapped = true;
        } else {
            AURORA_LOG_WARN("gpu-wgpu", "bufferMapAsync failed: ", sv_view(msg));
        }
    }

    // ⚠️ wgpu-native v29.0.1.1 实态：requestAdapter/requestDevice 在返回前**同步**触发
    // 回调；bufferMapAsync 的回调经 wgpuInstanceProcessEvents 轮询触发；而
    // wgpuInstanceWaitAny 是上游 unimplemented!() 存根（调用即 panic）——一律不可用。
    // 事件泵 = ProcessEvents 循环 + 1ms 步进 + 超时上限。
    [[nodiscard]] bool pump(const bool &done_flag, std::uint64_t timeout_ms) const {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (!done_flag) {
            if (instance == nullptr) {
                return false;
            }
            wgpuInstanceProcessEvents(instance);
            if (done_flag) {
                return true;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }

    [[nodiscard]] bool init_instance() {
        instance = wgpuCreateInstance(nullptr);
        if (instance == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "wgpuCreateInstance failed");
            return false;
        }
        return true;
    }

    [[nodiscard]] bool init_adapter() {
        cb_done = false;
        cb_error.clear();
        WGPURequestAdapterOptions opts{};
        opts.featureLevel = options.backend == WgpuRhiOptions::Backend::GLES
                                ? WGPUFeatureLevel_Compatibility
                                : WGPUFeatureLevel_Undefined;  // Undefined → Core
        opts.powerPreference = WGPUPowerPreference_Undefined;
        opts.forceFallbackAdapter = WGPU_FALSE;
        opts.backendType = backend_filter();
        if (surface != nullptr) {
            opts.compatibleSurface = surface;
        }
        // WGPUCallbackMode 无 0 枚举项（webgpu.h INIT 以 0 占位）：mode 随声明显式给值。
        WGPURequestAdapterCallbackInfo cb{.mode = WGPUCallbackMode_WaitAnyOnly};
        cb.callback = &Impl::on_adapter_cb;
        cb.userdata1 = this;
        wgpuInstanceRequestAdapter(instance, &opts, cb);  // 回调在本调用返回前同步触发
        if (!cb_done || adapter == nullptr) {
            if (cb_error.empty()) {
                cb_error = "no adapter available (timeout or none matched)";
            }
            AURORA_LOG_ERROR("gpu-wgpu", "adapter request failed: ", cb_error);
            return false;
        }
        WGPUAdapterInfo info{.adapterType = WGPUAdapterType_Unknown};  // 0 值非法：占位，GetInfo 成功即覆盖
        if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
            compute_cap = info.backendType != WGPUBackendType_OpenGL && info.backendType != WGPUBackendType_OpenGLES;
            adapter_backend = info.backendType;
        }
        return true;
    }

    [[nodiscard]] bool init_device() {
        cb_done = false;
        cb_error.clear();
        // 设备描述符装上未捕获错误回调（默认处理器会 panic，见回调注释）：软件适配器 / 无 GPU
        // 环境下随后的创建调用只落错误，不杀进程。
        WGPUUncapturedErrorCallbackInfo error_cb{};
        error_cb.callback = &Impl::on_uncaptured_error_cb;
        error_cb.userdata1 = this;
        // `WGPUDeviceDescriptor{}` 会把 deviceLostCallbackInfo.mode（WGPUCallbackMode，无 0 枚举项）
        // 零初始化成无效值，bugprone-invalid-enum-default-initialization 阻塞；用指定初始化器在花括号内
        // 显式给有效枚举项（本进程不依赖 device-lost 回调，AllowProcessEvents 即「按需可泵」）。
        WGPUDeviceDescriptor desc{.deviceLostCallbackInfo{.mode = WGPUCallbackMode_AllowProcessEvents}};
        desc.uncapturedErrorCallbackInfo = error_cb;
        WGPURequestDeviceCallbackInfo cb{.mode = WGPUCallbackMode_WaitAnyOnly};  // mode 无 0 枚举项，随声明给值
        cb.callback = &Impl::on_device_cb;
        cb.userdata1 = this;
        wgpuAdapterRequestDevice(adapter, &desc, cb);  // 回调同步触发（同上）
        if (!cb_done || device == nullptr) {
            if (cb_error.empty()) {
                cb_error = "device request failed";
            }
            AURORA_LOG_ERROR("gpu-wgpu", cb_error);
            return false;
        }
        queue = wgpuDeviceGetQueue(device);
        return queue != nullptr;
    }

    [[nodiscard]] auto backend_filter() const -> WGPUBackendType {
        switch (options.backend) {
            case WgpuRhiOptions::Backend::Vulkan:
                return WGPUBackendType_Vulkan;
            case WgpuRhiOptions::Backend::D3D12:
                return WGPUBackendType_D3D12;
            case WgpuRhiOptions::Backend::Metal:
                return WGPUBackendType_Metal;
            case WgpuRhiOptions::Backend::GLES:
                return WGPUBackendType_OpenGLES;
            case WgpuRhiOptions::Backend::Auto:
            default:
                return WGPUBackendType_Undefined;
        }
    }

    static auto backend_name(WGPUBackendType t) -> const char * {
        switch (t) {
            case WGPUBackendType_Vulkan:
                return "vulkan";
            case WGPUBackendType_D3D12:
                return "d3d12";
            case WGPUBackendType_Metal:
                return "metal";
            case WGPUBackendType_OpenGL:
                return "opengl";
            case WGPUBackendType_OpenGLES:
                return "opengles";
            default:
                return "unknown";
        }
    }

    // ---- surface ----

    [[nodiscard]] bool create_surface() {
#ifdef AURORA_PLATFORM_WINDOWS
        // hinstance 不可为 NULL：v29 下 `wgpuSurfaceGetCapabilities` 对 null-HINSTANCE 的
        // HWND surface 直接返回 Error（真机 cap 探针隔离证实）。优先取窗口实主实例，
        // 兜底 GetModuleHandle(nullptr)（webgpu.h 头注推荐值）。
        auto *hwnd = static_cast<HWND>(options.native_window);
        auto *hinstance = reinterpret_cast<void *>(GetWindowLongPtrW(hwnd, GWLP_HINSTANCE));
        if (hinstance == nullptr) {
            hinstance = GetModuleHandle(nullptr);
        }
        WGPUSurfaceSourceWindowsHWND src;  // sType 无 0 枚举项：字段就地赋值，勿零初始化
        src.chain.next = nullptr;
        src.chain.sType = WGPUSType_SurfaceSourceWindowsHWND;
        src.hinstance = hinstance;
        src.hwnd = options.native_window;
        WGPUSurfaceDescriptor desc{};
        desc.nextInChain = &src.chain;
        surface = wgpuInstanceCreateSurface(instance, &desc);
#elif defined(AURORA_PLATFORM_LINUX)
        if (options.native_display == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "native surface requires native_display (X11 Display* / Wayland wl_display*)");
            return false;
        }
        // 各分支自持链头节点并就地 create：desc.nextInChain 须在 wgpuInstanceCreateSurface
        // 返回前持续有效（此前为跨平台 union 共用节点，现分支各自成对赋值/调用，语义同）。
        auto create_with = [this](WGPUChainedStruct &chain) {
            WGPUSurfaceDescriptor desc{};
            desc.nextInChain = &chain;
            surface = wgpuInstanceCreateSurface(instance, &desc);
        };
        if (options.linux_host == WgpuRhiOptions::LinuxHost::Wayland) {
            // Wayland：display + wl_surface 双 void* 句柄直传（无 XID 那样的整数装拆）；
            // wl_surface 已由宿主在首个 xdg_toplevel.configure 后才走到这里（构造阻塞等齐）。
            // sType 无 0 枚举项：全字段指定初始化，勿零初始化后再逐个赋值。
            WGPUSurfaceSourceWaylandSurface src{
                .chain = {.next = nullptr, .sType = WGPUSType_SurfaceSourceWaylandSurface},
                .display = options.native_display,
                .surface = options.native_window,
            };
            create_with(src.chain);
        } else {
            // sType 无 0 枚举项：全字段指定初始化，勿零初始化后再逐个赋值。
            // webgpu.h 的 SurfaceSourceXlibWindow::window 是 uint64_t（XID 全宽），勿窄化为 u32。
            WGPUSurfaceSourceXlibWindow src{
                .chain = {.next = nullptr, .sType = WGPUSType_SurfaceSourceXlibWindow},
                .display = options.native_display,
                .window = static_cast<std::uint64_t>(
                    reinterpret_cast<std::uintptr_t>(options.native_window)),  // NOLINT(*-pro-type-reinterpret-cast)
            };
            create_with(src.chain);
        }
#elif defined(AURORA_PLATFORM_MACOS)
        // Metal：层由宿主面装配（AuroraMacMetalView 的 CAMetalLayer），RHI 只持指针不解引用。
        if (options.metal_layer == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "native surface requires metal_layer (CAMetalLayer*)");
            return false;
        }
        WGPUSurfaceSourceMetalLayer src;  // sType 无 0 枚举项：字段就地赋值，勿零初始化
        src.chain.next = nullptr;
        src.chain.sType = WGPUSType_SurfaceSourceMetalLayer;
        src.layer = options.metal_layer;
        WGPUSurfaceDescriptor desc{};
        desc.nextInChain = &src.chain;
        surface = wgpuInstanceCreateSurface(instance, &desc);
#else
        AURORA_LOG_ERROR("gpu-wgpu", "native window surface not supported on this platform yet");
        return false;
#endif
        if (surface == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "wgpuInstanceCreateSurface returned null");
            return false;
        }
        return true;
    }

    // 依据 surface capabilities 协商配置 swapchain；失败 = 本帧起宿主回退软件路径。
    [[nodiscard]] bool configure_surface(int w, int h) {
        WGPUSurfaceCapabilities caps{};
        if (wgpuSurfaceGetCapabilities(surface, adapter, &caps) != WGPUStatus_Success) {
            AURORA_LOG_ERROR("gpu-wgpu", "surfaceGetCapabilities failed");
            return false;
        }

        // NOLINTBEGIN(*-pro-bounds-pointer-arithmetic)

        // 格式偏好：BGRA8Unorm / RGBA8Unorm 优先（读回/合成语义直接），否则取列表首项。
        WGPUTextureFormat fmt = WGPUTextureFormat_Undefined;
        for (std::size_t i = 0; i < caps.formatCount; ++i) {
            if (caps.formats[i] == WGPUTextureFormat_BGRA8Unorm || caps.formats[i] == WGPUTextureFormat_RGBA8Unorm) {
                fmt = caps.formats[i];
                break;
            }
        }
        if (fmt == WGPUTextureFormat_Undefined && caps.formatCount > 0) {
            fmt = caps.formats[0];
        }
        const WGPUPresentMode want = options.vsync ? WGPUPresentMode_Fifo : WGPUPresentMode_Immediate;
        present_mode = WGPUPresentMode_Fifo;  // FIFO 恒有保证（头注明）
        for (std::size_t i = 0; i < caps.presentModeCount; ++i) {
            if (caps.presentModes[i] == want) {
                present_mode = want;
                break;
            }
        }
        const bool has_format = fmt != WGPUTextureFormat_Undefined;
        wgpuSurfaceCapabilitiesFreeMembers(caps);
        if (!has_format) {
            AURORA_LOG_ERROR("gpu-wgpu", "surface exposes no usable format");
            return false;
        }

        // NOLINTEND(*-pro-bounds-pointer-arithmetic)

        WGPUSurfaceConfiguration cfg{};
        cfg.device = device;
        cfg.format = fmt;
        cfg.usage = WGPUTextureUsage_RenderAttachment;
        cfg.width = static_cast<std::uint32_t>(w);
        cfg.height = static_cast<std::uint32_t>(h);
        cfg.alphaMode = WGPUCompositeAlphaMode_Auto;
        cfg.presentMode = present_mode;
        wgpuSurfaceConfigure(surface, &cfg);  // 错误在下帧 getCurrentTexture 状态中暴露
        surface_format = fmt;
        surface_cw = w;
        surface_ch = h;
        surface_configured = true;
        return true;
    }

    // ---- 纹理所（创建 / 释放 / 上传）----

    [[nodiscard]] Tex make_tex(int w, int h, WGPUTextureFormat fmt, WGPUTextureUsage usage, std::uint32_t samples = 1,
                               std::uint32_t mip_levels = 1) const {
        Tex t;
        WGPUTextureDescriptor td{};
        td.usage = usage;
        td.dimension = WGPUTextureDimension_2D;
        td.size.width = static_cast<std::uint32_t>(w);
        td.size.height = static_cast<std::uint32_t>(h);
        td.size.depthOrArrayLayers = 1;
        td.format = fmt;
        td.mipLevelCount = mip_levels;
        td.sampleCount = samples;
        t.tex = wgpuDeviceCreateTexture(device, &td);
        if (t.tex == nullptr) {
            return t;
        }
        t.view = wgpuTextureCreateView(t.tex, nullptr);
        if (t.view == nullptr) {
            wgpuTextureRelease(t.tex);
            t.tex = nullptr;
            return t;
        }
        t.width = w;
        t.height = h;
        return t;
    }

    static void release_tex(Tex *t) {
        wgpu_release(t->view, wgpuTextureViewRelease);
        wgpu_release(t->tex, wgpuTextureRelease);
        t->width = 0;
        t->height = 0;
    }

    /// @brief 紧凑行像素 → 纹理子区上传（writeTexture 行跨距 256 对齐，经暂存补齐）。
    /// `pixels` 行跨距 `src_stride`（0 = 紧凑 w*bpp）；(x,y) 为目标纹素原点。
    auto write_tex_sub(const Tex &t, int x, int y, int w, int h, const std::uint8_t *pixels, std::size_t src_stride,
                       int bpp) -> bool {
        if (t.tex == nullptr || w <= 0 || h <= 0 || pixels == nullptr) {
            return false;
        }
        const std::size_t row_bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(bpp);
        const auto bpr = static_cast<std::uint32_t>((row_bytes + 255U) & ~255ULL);
        const std::size_t stride = src_stride != 0 ? src_stride : row_bytes;
        const std::uint8_t *data = pixels;
        if (bpr != row_bytes) {
            upload_scratch.assign(static_cast<std::size_t>(bpr) * static_cast<std::size_t>(h), 0);
            for (int r = 0; r < h; ++r) {
                // NOLINTBEGIN(*-pro-bounds-pointer-arithmetic)
                std::memcpy(upload_scratch.data() + (static_cast<std::size_t>(r) * bpr),
                            pixels + (static_cast<std::size_t>(r) * stride), row_bytes);
                // NOLINTEND(*-pro-bounds-pointer-arithmetic)
            }
            data = upload_scratch.data();
        }
        WGPUTexelCopyTextureInfo dest{};
        dest.texture = t.tex;
        dest.mipLevel = 0;
        dest.origin.x = static_cast<std::uint32_t>(x);
        dest.origin.y = static_cast<std::uint32_t>(y);
        dest.aspect = WGPUTextureAspect_All;
        WGPUTexelCopyBufferLayout layout;
        layout.offset = 0;
        layout.bytesPerRow = bpr == row_bytes ? static_cast<std::size_t>(row_bytes) : bpr;
        layout.rowsPerImage = static_cast<std::uint32_t>(h);
        WGPUExtent3D extent;
        extent.width = static_cast<std::uint32_t>(w);
        extent.height = static_cast<std::uint32_t>(h);
        extent.depthOrArrayLayers = 1;
        wgpuQueueWriteTexture(queue, &dest, data, static_cast<std::size_t>(layout.bytesPerRow) * h, &layout, &extent);
        return true;
    }

    // ---- 着色器 / 管线初始化 ----

    [[nodiscard]] bool init_gpu() {
        // WGPUSType 无 0 枚举项：链头 sType 随声明显式给值（nextInChain 保持空）。
        WGPUShaderSourceWGSL wsrc{.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = sv(AURORA_WGSL)};
        wsrc.code = sv(AURORA_WGSL);
        WGPUShaderModuleDescriptor mdesc{};
        mdesc.nextInChain = &wsrc.chain;
        shader = wgpuDeviceCreateShaderModule(device, &mdesc);
        if (shader == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "WGSL module creation failed");
            return false;
        }
        // bind group：0 uniform，1 源纹理（Float：可滤性由格式推导），2/3/4 采样器
        // （point/linear/mip 三线性），8 快照纹理（仅背景滤镜合成遍历使用，其余入口点忽略）。
        WGPUBindGroupLayoutEntry bge[6] = {};
        bge[0].binding = 0;
        bge[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
        bge[0].buffer.type = WGPUBufferBindingType_Uniform;
        bge[0].buffer.minBindingSize = sizeof(Globals);
        bge[1].binding = 1;
        bge[1].visibility = WGPUShaderStage_Fragment;
        bge[1].texture.sampleType = WGPUTextureSampleType_Float;
        bge[1].texture.viewDimension = WGPUTextureViewDimension_2D;
        bge[2].binding = 2;
        bge[2].visibility = WGPUShaderStage_Fragment;
        bge[2].sampler.type = WGPUSamplerBindingType_Filtering;
        bge[3].binding = 3;
        bge[3].visibility = WGPUShaderStage_Fragment;
        bge[3].sampler.type = WGPUSamplerBindingType_Filtering;
        bge[4].binding = 4;
        bge[4].visibility = WGPUShaderStage_Fragment;
        bge[4].sampler.type = WGPUSamplerBindingType_Filtering;
        bge[5].binding = 8;
        bge[5].visibility = WGPUShaderStage_Fragment;
        bge[5].texture.sampleType = WGPUTextureSampleType_Float;
        bge[5].texture.viewDimension = WGPUTextureViewDimension_2D;
        WGPUBindGroupLayoutDescriptor bgld{};
        bgld.entryCount = 6;
        bgld.entries = bge;
        bgl = wgpuDeviceCreateBindGroupLayout(device, &bgld);
        WGPUPipelineLayoutDescriptor playout{};
        playout.bindGroupLayoutCount = 1;
        playout.bindGroupLayouts = &bgl;
        pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &playout);
        if (bgl == nullptr || pipeline_layout == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "layout creation failed");
            return false;
        }
        auto make_sampler = [&](WGPUFilterMode filter) -> WGPUSampler {
            WGPUSamplerDescriptor sd{};
            sd.addressModeU = WGPUAddressMode_ClampToEdge;
            sd.addressModeV = WGPUAddressMode_ClampToEdge;
            sd.addressModeW = WGPUAddressMode_ClampToEdge;
            sd.magFilter = filter;
            sd.minFilter = filter;
            sd.mipmapFilter = WGPUMipmapFilterMode_Nearest;
            sd.lodMinClamp = 0.0F;
            sd.lodMaxClamp = 1.0F;
            sd.maxAnisotropy = 1;
            return wgpuDeviceCreateSampler(device, &sd);
        };
        samp_point = make_sampler(WGPUFilterMode_Nearest);
        samp_linear = make_sampler(WGPUFilterMode_Linear);
        if (samp_point == nullptr || samp_linear == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "sampler creation failed");
            return false;
        }
        // mip 三线性采样器：Linear min/mag + Linear mipmap，lodMaxClamp 取宽上限
        // （32 覆盖任意 ≤4G 边长纹理；单级纹理 LOD 自动钳到 0，行为与 smp_linear 等价）。
        {
            WGPUSamplerDescriptor sd{};
            sd.addressModeU = WGPUAddressMode_ClampToEdge;
            sd.addressModeV = WGPUAddressMode_ClampToEdge;
            sd.addressModeW = WGPUAddressMode_ClampToEdge;
            sd.magFilter = WGPUFilterMode_Linear;
            sd.minFilter = WGPUFilterMode_Linear;
            sd.mipmapFilter = WGPUMipmapFilterMode_Linear;
            sd.lodMinClamp = 0.0F;
            sd.lodMaxClamp = 32.0F;
            sd.maxAnisotropy = 1;
            samp_mip = wgpuDeviceCreateSampler(device, &sd);
            if (samp_mip == nullptr) {
                AURORA_LOG_ERROR("gpu-wgpu", "mip sampler creation failed");
                return false;
            }
        }
        dummy =
            make_tex(1, 1, WGPUTextureFormat_RGBA8Unorm, WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
        if (dummy.tex == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "dummy texture creation failed");
            return false;
        }
        static constexpr std::uint8_t ZEROS[4] = {0, 0, 0, 0};
        write_tex_sub(dummy, 0, 0, 1, 1, ZEROS, 0, 4);
        ensure_compute_pipeline();
        return ensure_pipelines();
    }

    // compute mip 链管线（capabilities().compute 的兑现路径）：仅 compute_cap 时创建；
    // 失败不致命——降级 compute_cap=false（能力位如实上报，图像回单级线性采样）。
    auto ensure_compute_pipeline() -> void {
        if (!compute_cap || pipe_mip != nullptr) {
            return;
        }
        WGPUBindGroupLayoutEntry bge[2] = {};
        bge[0].binding = 5;
        bge[0].visibility = WGPUShaderStage_Compute;
        bge[0].texture.sampleType = WGPUTextureSampleType_Float;
        bge[0].texture.viewDimension = WGPUTextureViewDimension_2D;
        bge[1].binding = 6;
        bge[1].visibility = WGPUShaderStage_Compute;
        bge[1].storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
        bge[1].storageTexture.format = WGPUTextureFormat_RGBA8Unorm;
        bge[1].storageTexture.viewDimension = WGPUTextureViewDimension_2D;
        WGPUBindGroupLayoutDescriptor bgld{};
        bgld.entryCount = 2;
        bgld.entries = bge;
        bgl_mip = wgpuDeviceCreateBindGroupLayout(device, &bgld);
        WGPUPipelineLayoutDescriptor playout{};
        playout.bindGroupLayoutCount = 1;
        playout.bindGroupLayouts = &bgl_mip;
        pipeline_layout_mip = wgpuDeviceCreatePipelineLayout(device, &playout);
        WGPUComputeState cs{};
        cs.module = shader;
        cs.entryPoint = sv("cs_mip");
        WGPUComputePipelineDescriptor cpd{};
        cpd.layout = pipeline_layout_mip;
        cpd.compute = cs;
        pipe_mip = wgpuDeviceCreateComputePipeline(device, &cpd);
        if (pipe_mip == nullptr) {
            AURORA_LOG_WARN("gpu-wgpu", "compute pipeline creation failed; compute capability downgraded");
            wgpu_release(pipeline_layout_mip, wgpuPipelineLayoutRelease);
            wgpu_release(bgl_mip, wgpuBindGroupLayoutRelease);
            compute_cap = false;
            return;
        }
        // 区域效果 compute（blur/blend/mask 实路径）：bgl_fx = 0 uniform + 1 源纹理 + 7 storage 写。
        // 任一管线失败不降级 compute_cap（mip 路仍兑现）——pipe_* 留 null，对应效果族走片元路。
        WGPUBindGroupLayoutEntry bge_fx[3] = {};
        bge_fx[0].binding = 0;
        bge_fx[0].visibility = WGPUShaderStage_Compute;
        bge_fx[0].buffer.type = WGPUBufferBindingType_Uniform;
        bge_fx[1].binding = 1;
        bge_fx[1].visibility = WGPUShaderStage_Compute;
        bge_fx[1].texture.sampleType = WGPUTextureSampleType_Float;
        bge_fx[1].texture.viewDimension = WGPUTextureViewDimension_2D;
        bge_fx[2].binding = 7;
        bge_fx[2].visibility = WGPUShaderStage_Compute;
        bge_fx[2].storageTexture.access = WGPUStorageTextureAccess_WriteOnly;
        bge_fx[2].storageTexture.format = WGPUTextureFormat_RGBA8Unorm;
        bge_fx[2].storageTexture.viewDimension = WGPUTextureViewDimension_2D;
        WGPUBindGroupLayoutDescriptor bgld_fx{};
        bgld_fx.entryCount = 3;
        bgld_fx.entries = bge_fx;
        bgl_fx = wgpuDeviceCreateBindGroupLayout(device, &bgld_fx);
        WGPUPipelineLayoutDescriptor playout_fx{};
        playout_fx.bindGroupLayoutCount = 1;
        playout_fx.bindGroupLayouts = &bgl_fx;
        pipeline_layout_fx = wgpuDeviceCreatePipelineLayout(device, &playout_fx);
        auto build_fx = [&](const char *entry) -> WGPUComputePipeline {
            if (bgl_fx == nullptr || pipeline_layout_fx == nullptr) {
                return nullptr;
            }
            WGPUComputeState fx_cs{};  // 命名区别于上方 cs_mip 的 cs（避免同名遮蔽）
            fx_cs.module = shader;
            fx_cs.entryPoint = sv(entry);
            WGPUComputePipelineDescriptor d{};
            d.layout = pipeline_layout_fx;
            d.compute = fx_cs;
            return wgpuDeviceCreateComputePipeline(device, &d);
        };
        pipe_blur = build_fx("cs_blur");
        pipe_blend = build_fx("cs_blend");
        pipe_mask = build_fx("cs_mask");
        pipe_color_matrix = build_fx("cs_color_matrix");
        pipe_noise = build_fx("cs_noise");
        if (pipe_blur == nullptr || pipe_blend == nullptr || pipe_mask == nullptr || pipe_color_matrix == nullptr ||
            pipe_noise == nullptr) {
            AURORA_LOG_WARN("gpu-wgpu",
                            "region-effect compute pipeline creation failed; effects stay on fragment path");
        }
    }

    // 15 管线 × 2 采样数集（目标恒 RGBA8Unorm：画布/层/alt 全部离屏纹理；present 独立）。
    [[nodiscard]] bool ensure_pipelines() {
        // NOLINTBEGIN(*-pro-bounds-constant-array-index)

        if (pipes1[static_cast<std::size_t>(PipeId::Solid)] != nullptr &&
            pipes4[static_cast<std::size_t>(PipeId::Solid)] != nullptr) {
            return true;
        }
        const std::array<WGPUVertexAttribute, 3> attrs = wgpu_vertex_attributes();
        WGPUVertexBufferLayout vbl{};
        vbl.stepMode = WGPUVertexStepMode_Vertex;
        vbl.arrayStride = sizeof(Vertex);
        vbl.attributeCount = 3;
        vbl.attributes = attrs.data();

        WGPUVertexState vs{};
        vs.module = shader;
        vs.entryPoint = sv("vs_main");
        vs.bufferCount = 1;
        vs.buffers = &vbl;

        constexpr WGPUBlendComponent std_color{.operation = WGPUBlendOperation_Add,
                                               .srcFactor = WGPUBlendFactor_SrcAlpha,
                                               .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha};
        constexpr WGPUBlendComponent std_alpha{.operation = WGPUBlendOperation_Add,
                                               .srcFactor = WGPUBlendFactor_One,
                                               .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha};
        constexpr WGPUBlendComponent pma_factor{.operation = WGPUBlendOperation_Add,
                                                .srcFactor = WGPUBlendFactor_One,
                                                .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha};
        WGPUBlendState blend_std;
        blend_std.color = std_color;
        blend_std.alpha = std_alpha;
        WGPUBlendState blend_pma;
        blend_pma.color = pma_factor;
        blend_pma.alpha = pma_factor;

        WGPUColorTargetState target{};
        target.format = WGPUTextureFormat_RGBA8Unorm;
        target.writeMask = WGPUColorWriteMask_All;

        // ⚠️ mask 必须显式全采样掩码：descriptor 非 optional，零初始化 = 0 掩码 → 像素全丢弃。
        auto build = [&](std::uint32_t samples, PipeId pipe) -> WGPURenderPipeline {
            WGPUFragmentState fs{};
            fs.module = shader;
            fs.entryPoint = sv(AURORA_PIPE_SPECS[static_cast<std::size_t>(pipe)].fs);
            fs.targetCount = 1;
            WGPUColorTargetState t2 = target;
            const int blend_kind = AURORA_PIPE_SPECS[static_cast<std::size_t>(pipe)].blend;
            if (blend_kind != 0) {
                t2.blend = blend_kind == 2 ? &blend_pma : &blend_std;
            }
            fs.targets = &t2;
            WGPURenderPipelineDescriptor d{};
            d.layout = pipeline_layout;
            d.vertex = vs;
            d.primitive.topology = WGPUPrimitiveTopology_TriangleList;
            d.primitive.cullMode = WGPUCullMode_None;
            d.multisample.count = samples;
            d.multisample.mask = 0xFFFFFFFFU;
            d.fragment = &fs;
            return wgpuDeviceCreateRenderPipeline(device, &d);
        };
        const auto errors_before = uncaptured_errors.load(std::memory_order_relaxed);
        for (std::size_t i = 0; i < static_cast<std::size_t>(PipeId::Count); ++i) {
            const auto pipe = static_cast<PipeId>(i);
            if (pipes1[i] == nullptr) {
                pipes1[i] = build(1, pipe);
            }
            if (pipes4[i] == nullptr) {
                pipes4[i] = build(4, pipe);
            }
            if (pipes1[i] == nullptr || pipes4[i] == nullptr) {
                AURORA_LOG_ERROR("gpu-wgpu", "pipeline ", static_cast<std::uint32_t>(i),
                                 " creation failed (fs=", AURORA_PIPE_SPECS[i].fs, ")");
                return false;
            }
        }
        if (uncaptured_errors.load(std::memory_order_relaxed) != errors_before) {
            // 创建口返回了非 null 的坏管线（校验失败只走错误回调的形态）：有增量即判不可用，
            // 放它过去只会在后续渲染里以更难归因的方式坏掉。
            AURORA_LOG_ERROR("gpu-wgpu", "pipeline creation reported uncaptured device errors; backend unavailable");
            return false;
        }

        // NOLINTEND(*-pro-bounds-constant-array-index)

        return true;
    }

    // present 管线：surface 协商格式变化时重建（vs_present 直通裁剪坐标 + fs_copy）。
    [[nodiscard]] bool ensure_present_pipeline(WGPUTextureFormat format) {
        if (pipe_present != nullptr && present_format == format) {
            return true;
        }
        wgpu_release(pipe_present, wgpuRenderPipelineRelease);
        const std::array<WGPUVertexAttribute, 3> attrs = wgpu_vertex_attributes();
        WGPUVertexBufferLayout vbl{};
        vbl.stepMode = WGPUVertexStepMode_Vertex;
        vbl.arrayStride = sizeof(Vertex);
        vbl.attributeCount = 3;
        vbl.attributes = attrs.data();
        WGPUVertexState vs{};
        vs.module = shader;
        vs.entryPoint = sv("vs_present");
        vs.bufferCount = 1;
        vs.buffers = &vbl;
        WGPUColorTargetState target{};
        target.format = format;
        target.writeMask = WGPUColorWriteMask_All;
        WGPUFragmentState fs{};
        fs.module = shader;
        fs.entryPoint = sv("fs_copy");
        fs.targetCount = 1;
        fs.targets = &target;
        WGPURenderPipelineDescriptor d{};
        d.layout = pipeline_layout;
        d.vertex = vs;
        d.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        d.primitive.cullMode = WGPUCullMode_None;
        d.multisample.count = 1;
        d.multisample.mask = 0xFFFFFFFFU;
        d.fragment = &fs;
        pipe_present = wgpuDeviceCreateRenderPipeline(device, &d);
        if (pipe_present == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "present pipeline creation failed (format 0x",
                             hex_u32(static_cast<std::uint32_t>(format)), ")");
            return false;
        }
        present_format = format;
        return true;
    }

    // ---- 目标管理 ----

    /// @brief compute 区域效果/storage 写出可用时的附加用法位（GLES 兜底端为 0，不请求不支持的用法）。
    [[nodiscard]] constexpr auto storage_usage() const -> WGPUTextureUsage {
        return compute_cap ? static_cast<WGPUTextureUsage>(WGPUTextureUsage_StorageBinding)
                           : static_cast<WGPUTextureUsage>(0);
    }

    /// @brief 画布三件套随设备尺寸建/重建（旧对象经已录制引用保活，直接弃置安全）。
    [[nodiscard]] bool ensure_canvas_targets(int w, int h) {
        if (canvas.width == w && canvas.height == h && msaa.tex != nullptr) {
            return true;
        }
        release_tex(&canvas);
        release_tex(&msaa);
        release_tex(&alt);
        release_tex(&fx_snap);
        msaa = make_tex(w, h, WGPUTextureFormat_RGBA8Unorm, WGPUTextureUsage_RenderAttachment, AURORA_MSAA_SAMPLES);
        // canvas：compute blur V 段/回写通道的目标（CopyDst = alt→canvas 区域拷贝；Storage = compute 写）。
        canvas = make_tex(w, h, WGPUTextureFormat_RGBA8Unorm,
                          WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding |
                              WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst | storage_usage());
        alt = make_tex(w, h, WGPUTextureFormat_RGBA8Unorm,
                       WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc |
                           WGPUTextureUsage_CopyDst | storage_usage());
        if (msaa.tex == nullptr || canvas.tex == nullptr || alt.tex == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "canvas targets ", w, "x", h, " creation failed");
            return false;
        }
        device_w = w;
        device_h = h;
        return true;
    }

    /// @brief 效果中转纹理：层尺寸可能大于画布，不足时按 max 重建（增长-only）。
    [[nodiscard]] bool ensure_alt(int w, int h) {
        if (alt.width >= w && alt.height >= h && alt.tex != nullptr) {
            return true;
        }
        const int nw = std::max({w, device_w, 1});
        const int nh = std::max({h, device_h, 1});
        release_tex(&alt);
        alt = make_tex(nw, nh, WGPUTextureFormat_RGBA8Unorm,
                       WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc |
                           WGPUTextureUsage_CopyDst | storage_usage());
        return alt.tex != nullptr;
    }

    /// @brief 背景滤镜快照纹理（画布区域拷贝 → 合成遍采样；只读采样 + 拷贝写入）。
    [[nodiscard]] bool ensure_fx_snap(int w, int h) {
        if (fx_snap.width >= w && fx_snap.height >= h && fx_snap.tex != nullptr) {
            return true;
        }
        const int nw = std::max({w, device_w, 1});
        const int nh = std::max({h, device_h, 1});
        release_tex(&fx_snap);
        fx_snap =
            make_tex(nw, nh, WGPUTextureFormat_RGBA8Unorm, WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
        return fx_snap.tex != nullptr;
    }

    // ---- pass 管理 ----
    // 不变量：画布 pass 一律「MSAA 附着 + canvas resolveTarget」，关闭即自动 resolve——
    // canvas_ 纹理新鲜度与画布 pass 关闭一一对应，效果采样前必先关闭画布 pass。
    // resolveTarget 仅对 MSAA 附着合法（单采样 pass 置空）。

    void close_pass() {
        if (pass != nullptr) {
            wgpuRenderPassEncoderEnd(pass);
            wgpuRenderPassEncoderRelease(pass);
            pass = nullptr;
        }
        pass_kind = PassKind::None;
    }

    [[nodiscard]] bool open_pass(const Tex &target, WGPUTextureView resolve, bool clear, PassKind kind) {
        WGPURenderPassColorAttachment att{};
        att.view = target.view;
        att.resolveTarget = resolve;
        att.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
        att.loadOp = clear ? WGPULoadOp_Clear : WGPULoadOp_Load;
        att.storeOp = WGPUStoreOp_Store;
        att.clearValue = WGPUColor{.r = 0.0, .g = 0.0, .b = 0.0, .a = 0.0};
        WGPURenderPassDescriptor pd{};
        pd.colorAttachmentCount = 1;
        pd.colorAttachments = &att;
        pass = wgpuCommandEncoderBeginRenderPass(encoder, &pd);
        pass_kind = pass != nullptr ? kind : PassKind::None;
        return pass != nullptr;
    }

    /// @brief 当前层重定向的附着（层内命令的目标）；无层时 null。
    [[nodiscard]] auto current_layer_entry() -> LayerEntry * {
        if (layer_stack.empty()) {
            return nullptr;
        }
        const auto it = layer_cache.find(layer_stack.back().key);
        return it == layer_cache.end() ? nullptr : &it->second;
    }

    /// @brief pass 意外关闭后的恢复（效果序列/防御路径）：按当前目标重开 Load pass。
    [[nodiscard]] bool ensure_target_pass() {
        if (pass != nullptr) {
            return true;
        }
        if (const LayerEntry *entry = current_layer_entry(); entry != nullptr && entry->tex.tex != nullptr) {
            return open_pass(entry->tex, nullptr, false, PassKind::Layer);
        }
        return open_pass(msaa, canvas.view, false, PassKind::Canvas);
    }

    // ---- 逻辑尺寸（层重定向感知，同 GL 路径）----

    [[nodiscard]] auto logical_w() const -> float {
        if (!layer_stack.empty()) {
            return layer_stack.back().logical_w;
        }
        return static_cast<float>(device_w) / (scale > 0.0F ? scale : 1.0F);
    }

    [[nodiscard]] auto logical_h() const -> float {
        if (!layer_stack.empty()) {
            return layer_stack.back().logical_h;
        }
        return static_cast<float>(device_h) / (scale > 0.0F ? scale : 1.0F);
    }

    /// @brief 当前绘制目标设备尺寸（层重定向中 = 层纹理尺寸；否则 = 画布）。
    [[nodiscard]] auto target_w() const -> int { return layer_stack.empty() ? device_w : layer_stack.back().width; }
    [[nodiscard]] auto target_h() const -> int { return layer_stack.empty() ? device_h : layer_stack.back().height; }

    // ---- 环上传（扩容重放 CPU 暂存，旧缓冲交给 wgpu 提交后回收）----

    [[nodiscard]] bool grow_vertex_buffer(std::uint64_t need) {
        std::uint64_t cap = vertex_cap == 0 ? 1U << 20U : vertex_cap;
        while (cap < need) {
            cap *= 2;
        }
        WGPUBufferDescriptor bd{};
        bd.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
        bd.size = cap;
        const WGPUBuffer nb = wgpuDeviceCreateBuffer(device, &bd);
        if (nb == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "vertex buffer alloc failed (", cap, " bytes)");
            return false;
        }
        if (!vstage.empty()) {
            wgpuQueueWriteBuffer(queue, nb, 0, vstage.data(), vstage.size());
        }
        wgpu_release(vertex_buf, wgpuBufferRelease);
        vertex_buf = nb;
        vertex_cap = cap;
        return true;
    }

    [[nodiscard]] bool grow_uniform_buffer(std::uint64_t need) {
        std::uint64_t cap = uniform_cap == 0 ? 1U << 16U : uniform_cap;
        while (cap < need) {
            cap *= 2;
        }
        WGPUBufferDescriptor bd{};
        bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        bd.size = cap;
        const WGPUBuffer nb = wgpuDeviceCreateBuffer(device, &bd);
        if (nb == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "uniform buffer alloc failed (", cap, " bytes)");
            return false;
        }
        if (!ustage.empty()) {
            wgpuQueueWriteBuffer(queue, nb, 0, ustage.data(), ustage.size());
        }
        wgpu_release(uniform_buf, wgpuBufferRelease);
        uniform_buf = nb;
        uniform_cap = cap;
        return true;
    }

    // ---- 渐变 LUT 缓存（内容键线性查找精确比对；超容量整体清空重建）----

    [[nodiscard]] auto acquire_lut(const std::vector<Color> &colors, const std::vector<float> &stops)
        -> WGPUTextureView {
        for (const LutEntry &e : lut_cache) {
            if (e.colors == colors && e.stops == stops) {
                return e.tex.view;
            }
        }
        if (lut_cache.size() >= AURORA_LUT_CACHE_CAP) {
            // wgpu 纹理对象经已录制 bind group 引用保活，删除即时缓存不影响待提交批
            // （与 GL 悬垂名不同源，无需先 flush）。
            for (LutEntry &e : lut_cache) {
                release_tex(&e.tex);
            }
            lut_cache.clear();
        }
        std::array<std::uint8_t, static_cast<std::size_t>(AURORA_LUT_WIDTH) * 4U> texels{};
        for (int j = 0; j < AURORA_LUT_WIDTH; ++j) {
            const Color c = sample_gradient_lut(colors, stops, static_cast<float>(j) / 255.0F);
            // NOLINTBEGIN(*-pro-bounds-constant-array-index)
            texels[(static_cast<std::size_t>(j) * 4U) + 0] = c.r;
            texels[(static_cast<std::size_t>(j) * 4U) + 1] = c.g;
            texels[(static_cast<std::size_t>(j) * 4U) + 2] = c.b;
            texels[(static_cast<std::size_t>(j) * 4U) + 3] = c.a;
            // NOLINTEND(*-pro-bounds-constant-array-index)
        }
        LutEntry e;
        e.colors = colors;
        e.stops = stops;
        e.tex = make_tex(AURORA_LUT_WIDTH, 1, WGPUTextureFormat_RGBA8Unorm,
                         WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
        if (e.tex.tex == nullptr) {
            AURORA_LOG_WARN("gpu-wgpu", "LUT texture alloc failed");
            return nullptr;
        }
        write_tex_sub(e.tex, 0, 0, AURORA_LUT_WIDTH, 1, texels.data(), 0, 4);
        lut_cache.push_back(std::move(e));
        return lut_cache.back().tex.view;
    }

    // ---- 图像纹理缓存（键 = content_hash ^ 维度混列；PMA 上传，LINEAR 空间插值）----

    [[nodiscard]] auto acquire_image_tex(const Image &img) -> ImageTexEntry * {
        std::uint64_t hash = img.content_hash();
        hash ^= static_cast<std::uint64_t>(img.width);
        hash *= 1099511628211ULL;
        hash ^= static_cast<std::uint64_t>(img.height);
        hash *= 1099511628211ULL;
        for (ImageTexEntry &e : image_cache) {
            if (e.hash == hash && e.width == img.width && e.height == img.height) {
                return &e;
            }
        }
        if (image_cache.size() >= AURORA_IMAGE_CACHE_CAP) {
            for (ImageTexEntry &e : image_cache) {
                release_tex(&e.tex);
            }
            image_cache.clear();
        }
        // 预乘 alpha：dst = src.rgb * src.a / 255（四舍五入）——与软件双线性语义同源的
        // 边缘暗晕消除（同 GL 路径逐字节一致）。
        std::vector<std::uint8_t> pma(img.pixels.size());
        const std::size_t n = img.pixels.size();
        for (std::size_t i = 0; i + 3 < n; i += 4) {
            const unsigned a = img.pixels[i + 3];
            pma[i + 0] = static_cast<std::uint8_t>(((static_cast<unsigned>(img.pixels[i + 0]) * a) + 127) / 255);
            pma[i + 1] = static_cast<std::uint8_t>(((static_cast<unsigned>(img.pixels[i + 1]) * a) + 127) / 255);
            pma[i + 2] = static_cast<std::uint8_t>(((static_cast<unsigned>(img.pixels[i + 2]) * a) + 127) / 255);
            pma[i + 3] = static_cast<std::uint8_t>(a);
        }
        ImageTexEntry e;
        e.hash = hash;
        e.width = img.width;
        e.height = img.height;
        // compute mip 链（大图降采样质量）：≥4 边长才有 ≥2 级收益；GLES 后端 compute_cap
        // false → 单级纹理 + 原线性采样，行为与既有一致。
        const int max_dim = std::max(img.width, img.height);
        if (compute_cap && max_dim >= 4) {
            e.mip_levels = 1;
            for (unsigned int d = max_dim; d > 1; d >>= 1U) {
                e.mip_levels++;
            }
            e.mips_pending = true;
        }
        e.tex = make_tex(img.width, img.height, WGPUTextureFormat_RGBA8Unorm,
                         WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst |
                             (e.mip_levels > 1 ? WGPUTextureUsage_StorageBinding : static_cast<WGPUTextureUsage>(0)),
                         1, static_cast<std::uint32_t>(e.mip_levels));
        if (e.tex.tex == nullptr) {
            AURORA_LOG_WARN("gpu-wgpu", "image texture alloc failed");
            return nullptr;
        }
        write_tex_sub(e.tex, 0, 0, img.width, img.height, pma.data(), 0, 4);
        image_cache.push_back(e);
        return &image_cache.back();
    }

    /// @brief compute 生成 mip 1..levels-1（每级一条 compute pass，读上一级 storage 写下一级）。
    /// 调用契约：`encoder` 打开、无活动 render pass（同 canvas_blur 的 close 纪律）；
    /// 同帧 queueWriteTexture 的 mip0 在本 submit 生效前写入，compute 读它安全（文件头
    /// 「queue 写先于 submit」既定口径）。
    void generate_mips(const Tex &t, int levels) const {
        if (pipe_mip == nullptr || t.tex == nullptr || encoder == nullptr) {
            return;
        }
        for (int l = 1; l < levels; ++l) {
            WGPUTextureViewDescriptor vsrc{};
            vsrc.format = WGPUTextureFormat_RGBA8Unorm;
            vsrc.dimension = WGPUTextureViewDimension_2D;
            vsrc.baseMipLevel = static_cast<std::uint32_t>(l - 1);
            vsrc.mipLevelCount = 1;
            // ⚠️ 零初始化 arrayLayerCount 会被 v29 判 invalid（panic 不可 unwind）：显式 1 层。
            vsrc.arrayLayerCount = 1;
            vsrc.aspect = WGPUTextureAspect_All;
            const WGPUTextureView src = wgpuTextureCreateView(t.tex, &vsrc);
            WGPUTextureViewDescriptor vdst = vsrc;
            vdst.baseMipLevel = static_cast<std::uint32_t>(l);
            const WGPUTextureView dst = wgpuTextureCreateView(t.tex, &vdst);
            if (src == nullptr || dst == nullptr) {
                if (src != nullptr) {
                    wgpuTextureViewRelease(src);
                }
                if (dst != nullptr) {
                    wgpuTextureViewRelease(dst);
                }
                return;
            }
            WGPUBindGroupEntry entries[2] = {};
            entries[0].binding = 5;
            entries[0].textureView = src;
            entries[1].binding = 6;
            entries[1].textureView = dst;
            WGPUBindGroupDescriptor bgd{};
            bgd.layout = bgl_mip;
            bgd.entryCount = 2;
            bgd.entries = entries;
            const WGPUBindGroup bg = wgpuDeviceCreateBindGroup(device, &bgd);
            WGPUComputePassDescriptor cpd{};
            const WGPUComputePassEncoder cp = wgpuCommandEncoderBeginComputePass(encoder, &cpd);
            if (cp != nullptr) {
                wgpuComputePassEncoderSetPipeline(cp, pipe_mip);
                wgpuComputePassEncoderSetBindGroup(cp, 0, bg, 0, nullptr);
                const int dw = std::max(1, t.width >> l);  // NOLINT(*-signed-bitwise)
                const int dh = std::max(1, t.height >> l);  // NOLINT(*-signed-bitwise)
                wgpuComputePassEncoderDispatchWorkgroups(cp, static_cast<std::uint32_t>((dw + 7) / 8),
                                                         static_cast<std::uint32_t>((dh + 7) / 8), 1);
                wgpuComputePassEncoderEnd(cp);
                wgpuComputePassEncoderRelease(cp);
            }
            if (bg != nullptr) {
                wgpuBindGroupRelease(bg);
            }
            wgpuTextureViewRelease(src);
            wgpuTextureViewRelease(dst);
        }
    }

    /// @brief 区域效果 compute 单趟 dispatch：uniform 复用帧内环 + bind group（bgl_fx 三 entry）。
    /// 调用契约与 generate_mips 相同：`encoder` 打开、无活动 render pass（compute pass 不能录在
    /// 开场 pass 上）。区域绝对坐标在 `gu.region`（WGSL 侧 gid = 区域本地索引），此处仅取尺寸。
    [[nodiscard]] bool dispatch_region_fx(WGPUComputePipeline pipe, const Globals &gu, WGPUTextureView src,
                                          WGPUTextureView dst, int rw, int rh) {
        if (pipe == nullptr || bgl_fx == nullptr || encoder == nullptr || pass != nullptr || rw <= 0 || rh <= 0) {
            return false;
        }
        const std::uint64_t uoff_raw = ustage.size();
        const std::uint64_t uoff = (uoff_raw + (AURORA_UNIFORM_ALIGN - 1)) & ~(AURORA_UNIFORM_ALIGN - 1);
        if (!grow_uniform_buffer(uoff + sizeof(Globals))) {
            return false;
        }
        ustage.resize(static_cast<std::size_t>(uoff));
        const auto *gb = reinterpret_cast<const std::uint8_t *>(&gu);  // NOLINT(*-pro-type-reinterpret-cast)
        ustage.insert(ustage.end(), gb, gb + sizeof(Globals));  // NOLINT(*-pro-bounds-pointer-arithmetic)
        wgpuQueueWriteBuffer(queue, uniform_buf, uoff, &gu, sizeof(Globals));
        WGPUBindGroupEntry entries[3] = {};
        entries[0].binding = 0;
        entries[0].buffer = uniform_buf;
        entries[0].offset = uoff;
        entries[0].size = sizeof(Globals);
        entries[1].binding = 1;
        entries[1].textureView = src;
        entries[2].binding = 7;
        entries[2].textureView = dst;
        WGPUBindGroupDescriptor bgd{};
        bgd.layout = bgl_fx;
        bgd.entryCount = 3;
        bgd.entries = entries;
        const WGPUBindGroup bg = wgpuDeviceCreateBindGroup(device, &bgd);
        if (bg == nullptr) {
            return false;
        }
        constexpr WGPUComputePassDescriptor cpd{};
        const WGPUComputePassEncoder cp = wgpuCommandEncoderBeginComputePass(encoder, &cpd);
        if (cp != nullptr) {
            wgpuComputePassEncoderSetPipeline(cp, pipe);
            wgpuComputePassEncoderSetBindGroup(cp, 0, bg, 0, nullptr);
            wgpuComputePassEncoderDispatchWorkgroups(cp, static_cast<std::uint32_t>((rw + 7) / 8),
                                                     static_cast<std::uint32_t>((rh + 7) / 8), 1);
            wgpuComputePassEncoderEnd(cp);
            wgpuComputePassEncoderRelease(cp);
        }
        wgpuBindGroupRelease(bg);
        return cp != nullptr;
    }

    /// @brief encoder 区域拷贝（compute 效果回写通道）：src(rx,ry,w,h) → dst 同址区域。
    /// 调用契约同上：无活动 render pass；src 需 CopySrc、dst 需 CopyDst（画布/层/alt 恒备）。
    void copy_region(const Tex &src, const Tex &dst, int rx0, int ry0, int rw, int rh) const {
        if (encoder == nullptr || pass != nullptr || src.tex == nullptr || dst.tex == nullptr || rw <= 0 || rh <= 0) {
            return;
        }
        WGPUTexelCopyTextureInfo s{};
        s.texture = src.tex;
        s.mipLevel = 0;
        s.aspect = WGPUTextureAspect_All;
        s.origin.x = static_cast<std::uint32_t>(rx0);
        s.origin.y = static_cast<std::uint32_t>(ry0);
        WGPUTexelCopyTextureInfo d = s;
        d.texture = dst.tex;
        WGPUExtent3D extent;
        extent.width = static_cast<std::uint32_t>(rw);
        extent.height = static_cast<std::uint32_t>(rh);
        extent.depthOrArrayLayers = 1;
        wgpuCommandEncoderCopyTextureToTexture(encoder, &s, &d, &extent);
    }

    /// @brief 区域效果 uniform 装配（compute 路）：仅 region 与各内核分量，其余分量零。
    [[nodiscard]] static auto fx_globals(int rx0, int ry0, int rw, int rh) -> Globals {
        Globals gu{};
        gu.region[0] = static_cast<float>(rx0);
        gu.region[1] = static_cast<float>(ry0);
        gu.region[2] = static_cast<float>(rw);
        gu.region[3] = static_cast<float>(rh);
        return gu;
    }

    /// @brief 区域效果 compute 总入口（blend/mask 单趟 + 回写）：fx 写 alt 后区域拷回目标。
    /// 返回 false = compute 路不可用/失败，调用方走片元路（此刻仅关了 pass，无半态副作用：
    /// fx 未录或整体被覆盖——片元 A pass 以 Clear 重开 alt，读写均区域级，不与本趟残留冲突）。
    [[nodiscard]] bool fx_compute_to_target(WGPUComputePipeline pipe, const Globals &gu_fx, int rx0, int ry0, int rx1,
                                            int ry1, WGPUTextureView src_view, const Tex &dst_tex) {
        if (!dispatch_region_fx(pipe, gu_fx, src_view, alt.view, rx1 - rx0, ry1 - ry0)) {
            return false;
        }
        copy_region(alt, dst_tex, rx0, ry0, rx1 - rx0, ry1 - ry0);
        return true;
    }

    // ---- GPU 字形图集（多页 R8 架式打包 + LRU 页淘汰，策略同 GL 路径）----

    [[nodiscard]] int new_glyph_page(int w, int h, bool color) {
        GlyphPage page;
        page.color = color;
        page.tex = make_tex(w, h, color ? WGPUTextureFormat_RGBA8Unorm : WGPUTextureFormat_R8Unorm,
                            WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
        if (page.tex.tex == nullptr) {
            AURORA_LOG_WARN("gpu-wgpu", "glyph page ", w, "x", h, " alloc failed");
            return -1;
        }
        glyph_pages.push_back(page);
        return static_cast<int>(glyph_pages.size()) - 1;
    }

    [[nodiscard]] auto glyph_page_bytes(const GlyphPage &pg) const -> std::size_t {
        const std::size_t px = static_cast<std::size_t>(pg.tex.width) * static_cast<std::size_t>(pg.tex.height);
        return pg.color ? px * 4U : px;
    }

    [[nodiscard]] auto color_glyph_bytes() const -> std::size_t {
        std::size_t total = 0;
        for (const GlyphPage &pg : glyph_pages) {
            if (pg.color) {
                total += glyph_page_bytes(pg);
            }
        }
        return total;
    }

    [[nodiscard]] auto gray_glyph_page_count() const -> std::size_t {
        std::size_t n = 0;
        for (const GlyphPage &pg : glyph_pages) {
            if (!pg.color) {
                ++n;
            }
        }
        return n;
    }

    // 淘汰指定池（灰 / 彩）最久未用页：释放纹理、清该页槽位并从页表移除
    // （wgpu 纹理不可改存储，新建替换；旧对象经已录制 bind group 引用保活）。
    auto evict_glyph_page(bool color) -> bool {
        std::size_t victim = glyph_pages.size();
        for (std::size_t i = 0; i < glyph_pages.size(); ++i) {
            if (glyph_pages[i].color != color || glyph_pages[i].tex.view == nullptr) {
                continue;
            }
            if (victim == glyph_pages.size() || glyph_pages[i].lru < glyph_pages[victim].lru) {
                victim = i;
            }
        }
        if (victim == glyph_pages.size()) {
            return false;
        }
        GlyphPage &pg = glyph_pages[victim];
        const WGPUTextureView old_view = pg.tex.view;
        release_tex(&pg.tex);
        std::erase_if(glyph_slots, [old_view](const auto &kv) { return kv.second.view == old_view; });
        const auto vi = static_cast<int>(victim);
        glyph_pages.erase(glyph_pages.begin() + static_cast<std::ptrdiff_t>(victim));
        const auto fix = [vi](int &a) {
            if (a == vi) {
                a = -1;
            } else if (a > vi) {
                --a;
            }
        };
        fix(active_glyph_page);
        fix(active_color_page);
        return true;
    }

    // 按池策略开新页：灰度池页数上限 CAP；彩色池总字节预算 BUDGET（超预算先 LRU 淘汰）。
    [[nodiscard]] auto spawn_glyph_page(int w, int h, bool color) -> int {
        if (color) {
            const std::size_t need = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U;
            if (need > AURORA_GLYPH_COLOR_BUDGET) {
                return -1;
            }
            while (color_glyph_bytes() + need > AURORA_GLYPH_COLOR_BUDGET) {
                if (!evict_glyph_page(true)) {
                    return -1;
                }
            }
            const int idx = new_glyph_page(w, h, true);
            if (idx >= 0) {
                active_color_page = idx;
            }
            return idx;
        }
        if (gray_glyph_page_count() >= AURORA_GLYPH_PAGE_CAP && !evict_glyph_page(false)) {
            return -1;
        }
        const int idx = new_glyph_page(w, h, false);
        if (idx >= 0) {
            active_glyph_page = idx;
        }
        return idx;
    }

    // 取字形槽位；未命中即放置上传。返回空矩形（w/h ≤ 0）= 无需绘制（空位图字形、
    // pitch 不满足紧凑契约或超出 AURORA_GLYPH_PAGE_MAX 的异常大字形）——同 GL 契约。
    [[nodiscard]] auto acquire_glyph_slot(std::uint64_t slot_key, const render::GlyphAtlas::Entry &e) -> GlyphSlotRect {
        const auto it = glyph_slots.find(slot_key);
        if (it != glyph_slots.end()) {
            for (GlyphPage &pg : glyph_pages) {
                if (pg.tex.view == it->second.view) {
                    pg.lru = ++glyph_lru_clock;
                    break;
                }
            }
            return it->second;
        }
        if (e.width <= 0 || e.rows <= 0 || e.buf.empty()) {
            return GlyphSlotRect{};
        }
        const bool color = e.mode == render::GlyphAtlas::Mode::Color;
        const int w = e.width;
        const int h = e.rows;
        // 彩色条目要求紧凑行距 width×4；FreeType 契约只保证 pitch ≥，不满足则放弃该字形、
        // pen 照常推进（同 GL，不越界读）。
        if (color && e.pitch != w * 4) {
            return GlyphSlotRect{};
        }
        const int side = glyph_page_size;
        int &active = color ? active_color_page : active_glyph_page;
        if (w > side || h > side) {
            // 超大字形：pow2 专用页；页满按池策略淘汰。
            int big = side;
            while (big < w || big < h) {
                big *= 2;
            }
            if (big > AURORA_GLYPH_PAGE_MAX) {
                return GlyphSlotRect{};
            }
            active = spawn_glyph_page(big, big, color);
            if (active < 0) {
                return GlyphSlotRect{};
            }
        } else if (active < 0) {
            active = spawn_glyph_page(side, side, color);
            if (active < 0) {
                return GlyphSlotRect{};
            }
        }
        // 用指针而非引用：页满分支可能 push 新页使 vector 重分配，须重取。
        GlyphPage *pg = &glyph_pages[static_cast<std::size_t>(active)];
        if (pg->pack_x + w > pg->tex.width) {
            pg->pack_x = 0;
            pg->pack_y += pg->pack_row_h;
            pg->pack_row_h = 0;
        }
        if (pg->pack_y + h > pg->tex.height) {
            active = spawn_glyph_page(side, side, color);
            if (active < 0) {
                return GlyphSlotRect{};
            }
            pg = &glyph_pages[static_cast<std::size_t>(active)];
            if (w > pg->tex.width || h > pg->tex.height || pg->pack_x + w > pg->tex.width) {
                return GlyphSlotRect{};  // 换页后仍放不下（异常大字形），放弃
            }
        }
        GlyphSlotRect slot;
        slot.view = pg->tex.view;
        slot.x = pg->pack_x;
        slot.y = pg->pack_y;
        slot.w = w;
        slot.h = h;
        slot.u0 = static_cast<float>(pg->pack_x) / static_cast<float>(pg->tex.width);
        slot.v0 = static_cast<float>(pg->pack_y) / static_cast<float>(pg->tex.height);
        slot.u1 = static_cast<float>(pg->pack_x + w) / static_cast<float>(pg->tex.width);
        slot.v1 = static_cast<float>(pg->pack_y + h) / static_cast<float>(pg->tex.height);
        // 字节原样直传（彩色 BGRA 行宽 width×4 原序），由片元 .bgra swizzle 还原。
        if (!write_tex_sub(pg->tex, slot.x, slot.y, w, h, e.buf.data(), 0, color ? 4 : 1)) {
            return GlyphSlotRect{};
        }
        pg->pack_x += w;
        pg->pack_row_h = std::max(pg->pack_row_h, h);
        pg->lru = ++glyph_lru_clock;
        glyph_slots.emplace(slot_key, slot);
        return slot;
    }

    // ---- 常驻流式纹理槽（键寻址，槽复用；尺寸变化新建重定义）----

    [[nodiscard]] StreamSlot *ensure_stream_slot(std::uint64_t slot_key, int width, int height) {
        if (slot_key == 0 || width <= 0 || height <= 0) {
            return nullptr;
        }
        auto it = stream_slots.find(slot_key);
        if (it == stream_slots.end()) {
            StreamSlot slot;
            slot.width = width;
            slot.height = height;
            slot.tex = make_tex(width, height, WGPUTextureFormat_RGBA8Unorm,
                                WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
            if (slot.tex.tex == nullptr) {
                return nullptr;
            }
            it = stream_slots.emplace(slot_key, slot).first;
        } else if (it->second.width != width || it->second.height != height) {
            release_tex(&it->second.tex);
            it->second.tex = make_tex(width, height, WGPUTextureFormat_RGBA8Unorm,
                                      WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
            if (it->second.tex.tex == nullptr) {
                stream_slots.erase(it);
                return nullptr;
            }
            it->second.width = width;
            it->second.height = height;
            it->second.version = 0;
        }
        return &it->second;
    }

    // ---- GPU 层缓存 ----

    [[nodiscard]] bool create_layer_attachment(LayerEntry *entry, int w, int h) const {
        // compute blur V 段的写出目标
        const auto usage = (WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding |
                            WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst | storage_usage());
        release_tex(&entry->tex);
        release_tex(&entry->aux);  // 尺寸变化：aux 采样拷贝一并作废重建（惰性分配）
        entry->tex = make_tex(w, h, WGPUTextureFormat_RGBA8Unorm, usage);
        if (entry->tex.tex == nullptr) {
            AURORA_LOG_ERROR("gpu-wgpu", "layer texture ", w, "x", h, " creation failed");
            return false;
        }
        entry->width = w;
        entry->height = h;
        return true;
    }

    // 层内容 → aux 采样拷贝：flush + 关层 pass（内容仅在 pass 关闭时提交，encoder 拷贝
    // 必须排在关闭之后），调用方经 ensure_target_pass 以 Load 重开层 pass 继续回写。
    [[nodiscard]] bool copy_layer_to_aux(LayerEntry &entry) {
        if (entry.aux.width != entry.width || entry.aux.height != entry.height) {
            release_tex(&entry.aux);
            entry.aux = make_tex(entry.width, entry.height, WGPUTextureFormat_RGBA8Unorm,
                                 WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding |
                                     WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst);
            if (entry.aux.tex == nullptr) {
                return false;
            }
        }
        flush_batch();
        close_pass();
        WGPUTexelCopyTextureInfo src{};
        src.texture = entry.tex.tex;
        src.mipLevel = 0;
        src.aspect = WGPUTextureAspect_All;
        WGPUTexelCopyTextureInfo dst{};
        dst.texture = entry.aux.tex;
        dst.mipLevel = 0;
        dst.aspect = WGPUTextureAspect_All;
        WGPUExtent3D extent;
        extent.width = static_cast<std::uint32_t>(entry.width);
        extent.height = static_cast<std::uint32_t>(entry.height);
        extent.depthOrArrayLayers = 1;
        wgpuCommandEncoderCopyTextureToTexture(encoder, &src, &dst, &extent);
        return true;
    }

    // ---- 批处理 ----

    static auto bake_alpha(Color c, double a) -> Color {
        const double scaled = static_cast<double>(c.a) * a;
        c.a = static_cast<std::uint8_t>(scaled < 0.0 ? 0 : (scaled > 255.0 ? 255 : scaled + 0.5));
        return c;
    }

    [[nodiscard]] auto effective_clip() const -> ClipState {
        if (clip_stack.empty()) {
            return ClipState{};
        }
        return clip_stack.back();
    }

    static auto intersect(const Rect &a, const Rect &b) -> Rect {
        const float x0 = std::max(a.origin.x, b.origin.x);
        const float y0 = std::max(a.origin.y, b.origin.y);
        const float x1 = std::min(a.origin.x + a.size.width, b.origin.x + b.size.width);
        const float y1 = std::min(a.origin.y + a.size.height, b.origin.y + b.size.height);
        return Rect{.origin = Point{.x = x0, .y = y0}, .size = Size{.width = x1 - x0, .height = y1 - y0}};
    }

    void push_quad(float x0, float y0, float x1, float y1, Color c) {
        push_quad_uv(x0, y0, x1, y1, 0.0F, 0.0F, 1.0F, 1.0F, c);
    }

    void push_quad_uv(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Color c) {
        const Vertex base[4] = {
            Vertex{.x = x0, .y = y0, .u = u0, .v = v0, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x1, .y = y0, .u = u1, .v = v0, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x1, .y = y1, .u = u1, .v = v1, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x0, .y = y1, .u = u0, .v = v1, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
        };
        verts.insert(verts.end(), base, base + 4);  // NOLINT(*-pro-bounds-pointer-arithmetic)
    }

    /// @brief 追加一个三角形（以末点复重的退化 quad 表达：quad→三角形展开的第二个
    /// 三角形退化为零面积，不产生可见像素）。
    void push_tri(float x0, float y0, float x1, float y1, float x2, float y2, Color c) {
        const Vertex base[4] = {
            Vertex{.x = x0, .y = y0, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x1, .y = y1, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x2, .y = y2, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x2, .y = y2, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
        };
        verts.insert(verts.end(), base, base + 4);  // NOLINT(*-bounds-pointer-arithmetic)
    }

    void begin_batch(const BatchKey &k) {
        if (key_active && !(key == k)) {  // NOLINT
            flush_batch();
        }
        key = k;
        key_active = true;
    }

    // uniform → 环（256 对齐偏移 + CPU 暂存重放保偏移稳定），并建 bind group。
    [[nodiscard]] bool upload_globals_and_bind(const Globals &gu, WGPUTextureView view, std::uint64_t *uoff_out,
                                               WGPUBindGroup *bg_out, WGPUTextureView snap_view = nullptr) {
        const std::uint64_t uoff_raw = ustage.size();
        const std::uint64_t uoff = (uoff_raw + (AURORA_UNIFORM_ALIGN - 1)) & ~(AURORA_UNIFORM_ALIGN - 1);
        if (!grow_uniform_buffer(uoff + sizeof(Globals))) {
            return false;
        }
        ustage.resize(static_cast<std::size_t>(uoff));
        const auto *gb = reinterpret_cast<const std::uint8_t *>(&gu);  // NOLINT(*-pro-type-reinterpret-cast)
        ustage.insert(ustage.end(), gb, gb + sizeof(Globals));  // NOLINT(*-pro-bounds-pointer-arithmetic)
        wgpuQueueWriteBuffer(queue, uniform_buf, uoff, &gu, sizeof(Globals));

        WGPUBindGroupEntry entries[6] = {};
        entries[0].binding = 0;
        entries[0].buffer = uniform_buf;
        entries[0].offset = uoff;
        entries[0].size = sizeof(Globals);
        entries[1].binding = 1;
        entries[1].textureView = view != nullptr ? view : dummy.view;
        entries[2].binding = 2;
        entries[2].sampler = samp_point;
        entries[3].binding = 3;
        entries[3].sampler = samp_linear;
        entries[4].binding = 4;
        entries[4].sampler = samp_mip;
        entries[5].binding = 8;
        entries[5].textureView = snap_view != nullptr ? snap_view : dummy.view;
        WGPUBindGroupDescriptor bgd{};
        bgd.layout = bgl;
        bgd.entryCount = 6;
        bgd.entries = entries;
        *bg_out = wgpuDeviceCreateBindGroup(device, &bgd);
        *uoff_out = uoff;
        return *bg_out != nullptr;
    }

    [[nodiscard]] auto current_pipeline(PipeId pipe) const -> WGPURenderPipeline {
        const auto pipe_ix = static_cast<std::size_t>(pipe);
        // NOLINTNEXTLINE(*-pro-bounds-constant-array-index)
        return pass_kind == PassKind::Canvas ? pipes4[pipe_ix] : pipes1[pipe_ix];
    }

    auto upload_vertices(const std::vector<Vertex> &tri, std::uint64_t *voff_out, std::uint64_t *vbytes_out) -> bool {
        const std::uint64_t vbytes = tri.size() * sizeof(Vertex);
        const std::uint64_t voff = vstage.size();
        if (!grow_vertex_buffer(voff + vbytes)) {
            return false;
        }
        wgpuQueueWriteBuffer(queue, vertex_buf, voff, tri.data(), static_cast<std::size_t>(vbytes));
        const auto *vb = reinterpret_cast<const std::uint8_t *>(tri.data());  // NOLINT(*-pro-type-reinterpret-cast)
        vstage.insert(vstage.end(), vb, vb + vbytes);  // NOLINT(*-pro-bounds-pointer-arithmetic)
        *voff_out = voff;
        *vbytes_out = vbytes;
        return true;
    }

    void flush_batch() {
        if (verts.empty()) {
            key_active = false;
            return;
        }
        const BatchKey bk = key;
        const std::vector<Vertex> src = std::move(verts);
        verts.clear();
        key_active = false;
        if (!ensure_target_pass()) {
            return;
        }
        // 批键存 BasePipe 基底，混合/预乘变体在此解析为具体管线。
        auto pipe = PipeId::Solid;
        switch (bk.pipeline) {
            case BasePipe::Solid:
                pipe = bk.blend_off ? PipeId::SolidNo : PipeId::Solid;
                break;
            case BasePipe::Border:
                pipe = PipeId::Border;
                break;
            case BasePipe::Grad:
                pipe = PipeId::Grad;
                break;
            case BasePipe::Image:
                pipe = bk.blend_pma ? PipeId::ImagePma : PipeId::ImageSrc;
                break;
            case BasePipe::Text:
                pipe = PipeId::Text;
                break;
            case BasePipe::TextColor:
                pipe = PipeId::TextColor;
                break;
            case BasePipe::Shadow:
                pipe = PipeId::Shadow;
                break;
            case BasePipe::ShadowSdf:
                pipe = PipeId::ShadowSdf;
                break;
            case BasePipe::BorderGrad:
                pipe = PipeId::BorderGrad;
                break;
            case BasePipe::Ellipse:
                pipe = PipeId::Ellipse;
                break;
            default:
                break;
        }
        const WGPURenderPipeline rp = current_pipeline(pipe);
        if (rp == nullptr) {
            return;
        }
        std::vector<Vertex> tri;
        tri.reserve(src.size() / 4 * 6);
        for (std::size_t q = 0; q + 3 < src.size(); q += 4) {
            tri.push_back(src[q]);
            tri.push_back(src[q + 1]);
            tri.push_back(src[q + 2]);
            tri.push_back(src[q]);
            tri.push_back(src[q + 2]);
            tri.push_back(src[q + 3]);
        }
        std::uint64_t voff = 0;
        std::uint64_t vbytes = 0;
        if (!upload_vertices(tri, &voff, &vbytes)) {
            return;
        }
        std::uint64_t uoff = 0;
        WGPUBindGroup bg = nullptr;
        if (!upload_globals_and_bind(batch_globals_for(bk), bk.view, &uoff, &bg)) {
            return;
        }
        wgpuRenderPassEncoderSetPipeline(pass, rp);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertex_buf, voff, vbytes);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, bg, 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, static_cast<std::uint32_t>(tri.size()), 1, 0, 0);
        wgpuBindGroupRelease(bg);  // 已录制命令内部持有引用

        stats.draw_calls++;
        stats.vertices += static_cast<std::uint32_t>(tri.size());
    }

    // 批 key 快照 → uniform 块（cv4/裁剪 + 管线专用分量；未用分量保持零）。
    [[nodiscard]] auto batch_globals_for(const BatchKey &bk) const -> Globals {
        Globals gu{};
        gu.cv4[0] = logical_w();
        gu.cv4[1] = logical_h();
        gu.clip[0] = bk.clip.on ? bk.clip.rect.origin.x : 0.0F;
        gu.clip[1] = bk.clip.on ? bk.clip.rect.origin.y : 0.0F;
        gu.clip[2] = bk.clip.on ? bk.clip.rect.size.width : 0.0F;
        gu.clip[3] = bk.clip.on ? bk.clip.rect.size.height : 0.0F;
        gu.clip_ctl[0] = bk.clip.radius;
        gu.clip_ctl[1] = bk.clip.on ? 1.0F : 0.0F;
        gu.clip_ctl[2] = bk.clip.aa ? 1.0F : 0.0F;
        gu.shape[0] = bk.shape_cx;
        gu.shape[1] = bk.shape_cy;
        gu.shape[2] = bk.shape_hw;
        gu.shape[3] = bk.shape_hh;
        switch (bk.pipeline) {
            case BasePipe::Border:
                gu.ctl[0] = bk.border_radius;
                gu.ctl[1] = bk.border_width;
                break;
            case BasePipe::Grad:
                gu.grad_ab[0] = bk.grad_ax;
                gu.grad_ab[1] = bk.grad_ay;
                gu.grad_ab[2] = bk.grad_bx;
                gu.grad_ab[3] = bk.grad_by;
                gu.grad_cd[0] = bk.grad_r;
                gu.grad_cd[1] = bk.grad_radial ? 1.0F : 0.0F;
                break;
            case BasePipe::Shadow:
                gu.ctl[2] = bk.shadow_blur;
                break;
            case BasePipe::ShadowSdf:
                gu.ctl[0] = bk.sdf_radius;
                gu.ctl[1] = bk.sdf_blur;
                gu.ctl[2] = bk.sdf_inner;
                break;
            case BasePipe::BorderGrad:
                gu.ctl[0] = bk.border_radius;
                gu.ctl[1] = bk.border_width;
                gu.grad_ab[0] = bk.grad_ax;
                gu.grad_ab[1] = bk.grad_ay;
                gu.grad_ab[2] = bk.grad_cx;
                gu.grad_ab[3] = bk.grad_cy;
                gu.grad_cd[0] = bk.grad_inv_extent;
                break;
            case BasePipe::Ellipse:
                gu.ctl[0] = bk.ellipse_stroke;
                break;
            case BasePipe::Image:
                gu.tex_ctl[0] = bk.pma_in_shader ? 1.0F : 0.0F;
                gu.tex_ctl[1] = bk.nearest_filter ? 1.0F : 0.0F;
                gu.tex_ctl[2] = bk.use_mip ? 1.0F : 0.0F;
                break;
            default:
                break;
        }
        return gu;
    }

    // ---- 效果 pass 即时 quad（不经批系统：直写替换语义，混合管线内建为无）----

    // 效果 pass 即时 quad；失败仅计诊断（无分支消费方），不设 nodiscard。
    bool immediate_quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, PipeId pipe,
                        WGPUTextureView src_view, const Globals &gu, WGPUTextureView snap_view = nullptr) {
        if (pass == nullptr) {
            return false;
        }
        const WGPURenderPipeline rp = current_pipeline(pipe);
        if (rp == nullptr) {
            return false;
        }
        constexpr Color c{255, 255, 255, 255};
        const Vertex base[4] = {
            Vertex{.x = x0, .y = y0, .u = u0, .v = v0, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x1, .y = y0, .u = u1, .v = v0, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x1, .y = y1, .u = u1, .v = v1, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x0, .y = y1, .u = u0, .v = v1, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
        };
        std::vector<Vertex> tri;
        tri.reserve(6);
        for (const int idx : {0, 1, 2, 0, 2, 3}) {
            tri.push_back(base[idx]);  // NOLINT(*-pro-bounds-constant-array-index)
        }
        std::uint64_t voff = 0;
        std::uint64_t vbytes = 0;
        if (!upload_vertices(tri, &voff, &vbytes)) {
            return false;
        }
        std::uint64_t uoff = 0;
        WGPUBindGroup bg = nullptr;
        if (!upload_globals_and_bind(gu, src_view, &uoff, &bg, snap_view)) {
            return false;
        }
        wgpuRenderPassEncoderSetPipeline(pass, rp);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertex_buf, voff, vbytes);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, bg, 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, 6, 1, 0, 0);
        wgpuBindGroupRelease(bg);
        stats.draw_calls++;
        stats.vertices += 6;
        return true;
    }

    /// 区域效果共享的物理像素区域换算：floor/ceil + 当前绘制目标钳制（同软件三原语；
    /// 层重定向中区域坐标为层局部，钳制基准 = 层尺寸）。返回 false = 空区域。
    [[nodiscard]] bool effect_region_px(const Rect &region, int &rx0, int &ry0, int &rx1, int &ry1) const {
        const float s = scale > 0.0F ? scale : 1.0F;
        rx0 = std::max(0, static_cast<int>(std::floor(region.origin.x * s)));
        ry0 = std::max(0, static_cast<int>(std::floor(region.origin.y * s)));
        rx1 = std::min(target_w(), static_cast<int>(std::ceil((region.origin.x + region.size.width) * s)));
        ry1 = std::min(target_h(), static_cast<int>(std::ceil((region.origin.y + region.size.height) * s)));
        return rx1 > rx0 && ry1 > ry0;
    }

    // ---- 画布区域效果 ----
    // compute 实路径（capabilities().compute，pipe_* 创建成功时）：区域局部 dispatch，fx 直读
    // resolve 后的 canvas_ 写 alt_，回写走 encoder 区域拷贝——免掉两趟全屏 quad pass 与顶点/
    // uniform 上传路径中的 quad 顶点。片元路（GLES 兜底 / 管线缺失）保持原两遍 A/B 结构：
    // A：关画布 pass（resolve 落 canvas_）→ alt pass 读 canvas_ 跑 fx（pipe_a）；
    // B：Load 重开画布 pass → fs_copy（pipe_b=PipeId::Copy）读 alt 回写区域 → 关 pass。
    // ⚠️ 同帧 queue 写（ring writeBuffer）统一在 submit 前生效：两 pass 读取的纹理内容
    // 均为本帧已提交状态，效果采样前已 flush + 关闭画布 pass，无脏读窗口。

    /// @brief pipe_fx（PipeId::Blend/PipeId::Mask）→ compute 管线；未建或开关关闭则 null。
    [[nodiscard]] constexpr auto fx_compute_pipe_of(PipeId pipe_fx) const -> WGPUComputePipeline {
        if (!fx_compute_enabled) {
            return nullptr;
        }
        if (pipe_fx == PipeId::Blend) {
            return pipe_blend;
        }
        if (pipe_fx == PipeId::Mask) {
            return pipe_mask;
        }
        if (pipe_fx == PipeId::ColorMatrix) {
            return pipe_color_matrix;
        }
        if (pipe_fx == PipeId::Noise) {
            return pipe_noise;
        }
        return nullptr;
    }

    void canvas_blend_mask(PipeId pipe_fx, const Globals &gu_fx, int rx0, int ry0, int rx1, int ry1) {
        flush_batch();
        close_pass();  // resolve 落地：canvas_ 此刻新鲜
        if (!ensure_alt(device_w, device_h)) {
            return;
        }
        if (const WGPUComputePipeline cp = fx_compute_pipe_of(pipe_fx); cp != nullptr) {
            Globals gu = gu_fx;
            gu.cv4[0] = static_cast<float>(device_w) / (scale > 0.0F ? scale : 1.0F);
            gu.cv4[1] = static_cast<float>(device_h) / (scale > 0.0F ? scale : 1.0F);
            gu.region[0] = static_cast<float>(rx0);
            gu.region[1] = static_cast<float>(ry0);
            gu.region[2] = static_cast<float>(rx1 - rx0);
            gu.region[3] = static_cast<float>(ry1 - ry0);
            if (fx_compute_to_target(cp, gu, rx0, ry0, rx1, ry1, canvas.view, canvas)) {
                return;  // pass 维持关闭：后续命令经 ensure_target_pass 以 Load 重开
            }
        }
        const float s = scale > 0.0F ? scale : 1.0F;
        Globals gu_a = gu_fx;
        gu_a.cv4[0] = static_cast<float>(alt.width) / s;
        gu_a.cv4[1] = static_cast<float>(alt.height) / s;
        if (open_pass(alt, nullptr, true, PassKind::Alt)) {
            immediate_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s, static_cast<float>(rx1) / s,
                           static_cast<float>(ry1) / s, static_cast<float>(rx0) / static_cast<float>(device_w),
                           static_cast<float>(ry0) / static_cast<float>(device_h),
                           static_cast<float>(rx1) / static_cast<float>(device_w),
                           static_cast<float>(ry1) / static_cast<float>(device_h), pipe_fx, canvas.view, gu_a);
            close_pass();
        }
        // B：copy 回写只需 vs_main 的 NDC 换算（cv4），其余分量清零、裁剪关闭。
        Globals gu_b{};
        gu_b.cv4[0] = static_cast<float>(device_w) / s;
        gu_b.cv4[1] = static_cast<float>(device_h) / s;
        if (open_pass(msaa, canvas.view, false, PassKind::Canvas)) {
            immediate_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s, static_cast<float>(rx1) / s,
                           static_cast<float>(ry1) / s, static_cast<float>(rx0) / static_cast<float>(alt.width),
                           static_cast<float>(ry0) / static_cast<float>(alt.height),
                           static_cast<float>(rx1) / static_cast<float>(alt.width),
                           static_cast<float>(ry1) / static_cast<float>(alt.height), PipeId::Copy, alt.view, gu_b);
            close_pass();
        }
    }

    void canvas_blur(int r, int rx0, int ry0, int rx1, int ry1) {
        flush_batch();
        close_pass();
        if (!ensure_alt(device_w, device_h)) {
            return;
        }
        const float s = scale > 0.0F ? scale : 1.0F;
        // compute 实路径：H（canvas→alt）+ V（alt→canvas）两趟区域 dispatch，V 段直写
        // resolve 后的 canvas_（storage），免 B 段 MSAA 往返；canvas 保持关闭待重开。
        if (fx_compute_enabled && pipe_blur != nullptr) {
            Globals gu_h = fx_globals(rx0, ry0, rx1 - rx0, ry1 - ry0);
            gu_h.tex_ctl[2] = static_cast<float>(r);
            Globals gu_v = gu_h;
            gu_v.tex_ctl[3] = 1.0F;
            if (dispatch_region_fx(pipe_blur, gu_h, canvas.view, alt.view, rx1 - rx0, ry1 - ry0) &&
                dispatch_region_fx(pipe_blur, gu_v, alt.view, canvas.view, rx1 - rx0, ry1 - ry0)) {
                return;
            }
        }
        const auto lx0 = static_cast<float>(rx0) / s;
        const auto ly0 = static_cast<float>(ry0) / s;
        const auto lx1 = static_cast<float>(rx1) / s;
        const auto ly1 = static_cast<float>(ry1) / s;
        auto make_gu = [&](float src_w, float src_h, int dir, float cv4_w, float cv4_h) {
            Globals gu{};
            gu.cv4[0] = cv4_w;
            gu.cv4[1] = cv4_h;
            gu.region[0] = static_cast<float>(rx0);
            gu.region[1] = static_cast<float>(ry0);
            gu.region[2] = static_cast<float>(rx1 - rx0);
            gu.region[3] = static_cast<float>(ry1 - ry0);
            gu.canvas_ctl[0] = src_w;
            gu.canvas_ctl[1] = src_h;
            gu.tex_ctl[2] = static_cast<float>(r);
            gu.tex_ctl[3] = static_cast<float>(dir);
            return gu;
        };
        // A：alt ← 水平（dir0），源 = canvas_。
        if (open_pass(alt, nullptr, true, PassKind::Alt)) {
            immediate_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F, PipeId::Blur, canvas.view,
                           make_gu(static_cast<float>(device_w), static_cast<float>(device_h), 0,
                                   static_cast<float>(alt.width) / s, static_cast<float>(alt.height) / s));
            close_pass();
        }
        // B：画布 ← 垂直（dir1），源 = alt。
        if (open_pass(msaa, canvas.view, false, PassKind::Canvas)) {
            immediate_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F, PipeId::Blur, alt.view,
                           make_gu(static_cast<float>(alt.width), static_cast<float>(alt.height), 1,
                                   static_cast<float>(device_w) / s, static_cast<float>(device_h) / s));
            close_pass();
        }
    }

    // ---- 层内效果（目标 = 层纹理，源 = aux 采样拷贝；区域坐标层局部）----
    // compute 实路径：fx 直读 aux 写 alt，encoder 区域拷回层纹理，层 pass 维持关闭（后续命令
    // 经 ensure_target_pass 以 Load 重开——内容与片元路「pass 保持打开」等价，均在关闭时落地）。
    // 片元路保持原结构：aux 为源、层 pass 内直写。

    void layer_blend_mask(PipeId pipe_fx, const Globals &gu_fx, int rx0, int ry0, int rx1, int ry1) {
        LayerEntry *entry = current_layer_entry();
        if (entry == nullptr || entry->tex.tex == nullptr) {
            return;
        }
        if (!copy_layer_to_aux(*entry)) {
            return;
        }
        if (const WGPUComputePipeline cp = fx_compute_pipe_of(pipe_fx);
            cp != nullptr && ensure_alt(entry->width, entry->height)) {
            Globals gu = gu_fx;
            gu.region[0] = static_cast<float>(rx0);
            gu.region[1] = static_cast<float>(ry0);
            gu.region[2] = static_cast<float>(rx1 - rx0);
            gu.region[3] = static_cast<float>(ry1 - ry0);
            if (fx_compute_to_target(cp, gu, rx0, ry0, rx1, ry1, entry->aux.view, entry->tex)) {
                return;  // 层 pass 维持关闭（同下「compute 路」口径）
            }
        }
        if (!ensure_target_pass()) {
            return;
        }
        const float s = scale > 0.0F ? scale : 1.0F;
        Globals gu = gu_fx;
        gu.cv4[0] = logical_w();
        gu.cv4[1] = logical_h();
        immediate_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s, static_cast<float>(rx1) / s,
                       static_cast<float>(ry1) / s, static_cast<float>(rx0) / static_cast<float>(entry->aux.width),
                       static_cast<float>(ry0) / static_cast<float>(entry->aux.height),
                       static_cast<float>(rx1) / static_cast<float>(entry->aux.width),
                       static_cast<float>(ry1) / static_cast<float>(entry->aux.height), pipe_fx, entry->aux.view, gu);
        // 层 pass 保持打开（后续层内命令继续重定向）。
    }

    void layer_blur(int r, int rx0, int ry0, int rx1, int ry1) {
        LayerEntry *entry = current_layer_entry();
        if (entry == nullptr || entry->tex.tex == nullptr) {
            return;
        }
        if (!copy_layer_to_aux(*entry)) {
            return;
        }
        if (!ensure_alt(entry->width, entry->height)) {
            (void)ensure_target_pass();
            return;
        }
        const float s = scale > 0.0F ? scale : 1.0F;
        // compute 实路径：H（aux→alt）+ V（alt→层纹理 storage）两趟区域 dispatch。
        if (fx_compute_enabled && pipe_blur != nullptr) {
            Globals gu_h = fx_globals(rx0, ry0, rx1 - rx0, ry1 - ry0);
            gu_h.tex_ctl[2] = static_cast<float>(r);
            Globals gu_v = gu_h;
            gu_v.tex_ctl[3] = 1.0F;
            if (dispatch_region_fx(pipe_blur, gu_h, entry->aux.view, alt.view, rx1 - rx0, ry1 - ry0) &&
                dispatch_region_fx(pipe_blur, gu_v, alt.view, entry->tex.view, rx1 - rx0, ry1 - ry0)) {
                return;  // 层 pass 维持关闭（同 layer_blend_mask 口径）
            }
        }
        const auto lx0 = static_cast<float>(rx0) / s;
        const auto ly0 = static_cast<float>(ry0) / s;
        const auto lx1 = static_cast<float>(rx1) / s;
        const auto ly1 = static_cast<float>(ry1) / s;
        auto make_gu = [&](float src_w, float src_h, int dir, float cv4_w, float cv4_h) {
            Globals gu{};
            gu.cv4[0] = cv4_w;
            gu.cv4[1] = cv4_h;
            gu.region[0] = static_cast<float>(rx0);
            gu.region[1] = static_cast<float>(ry0);
            gu.region[2] = static_cast<float>(rx1 - rx0);
            gu.region[3] = static_cast<float>(ry1 - ry0);
            gu.canvas_ctl[0] = src_w;
            gu.canvas_ctl[1] = src_h;
            gu.tex_ctl[2] = static_cast<float>(r);
            gu.tex_ctl[3] = static_cast<float>(dir);
            return gu;
        };
        // A：alt ← 水平（dir0），源 = aux（层尺寸）。
        if (open_pass(alt, nullptr, true, PassKind::Alt)) {
            immediate_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F, PipeId::Blur, entry->aux.view,
                           make_gu(static_cast<float>(entry->aux.width), static_cast<float>(entry->aux.height), 0,
                                   static_cast<float>(alt.width) / s, static_cast<float>(alt.height) / s));
            close_pass();
        }
        // B：层 pass（Load 重开）← 垂直（dir1），源 = alt。
        if (!ensure_target_pass()) {
            return;
        }
        immediate_quad(
            lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F, PipeId::Blur, alt.view,
            make_gu(static_cast<float>(alt.width), static_cast<float>(alt.height), 1, logical_w(), logical_h()));
        // 层 pass 保持打开。
    }

    // ---- 背景滤镜（两遍片元：H → alt，V+合成 → 目标；合成需双源，故不走 compute 区域 dispatch）----

    void canvas_backdrop(const Globals &gu_h, const Globals &gu_v, int r, int rx0, int ry0, int rx1, int ry1) {
        flush_batch();
        close_pass();
        const float s = scale > 0.0F ? scale : 1.0F;
        const auto lx0 = static_cast<float>(rx0) / s;
        const auto ly0 = static_cast<float>(ry0) / s;
        const auto lx1 = static_cast<float>(rx1) / s;
        const auto ly1 = static_cast<float>(ry1) / s;
        // 画布在本帧末是 MSAA 的 resolve 目标：合成遍若直接采样 canvas.view 会与同一 pass 的
        // resolve 目标形成 usage 冲突。先把区域内容拷到只读快照，合成遍读快照写 MSAA。
        if (!ensure_fx_snap(device_w, device_h)) {
            return;
        }
        copy_region(canvas, fx_snap, rx0, ry0, rx1 - rx0, ry1 - ry0);
        if (r > 0) {
            if (!ensure_alt(device_w, device_h)) {
                return;
            }
            Globals gh = gu_h;
            gh.cv4[0] = static_cast<float>(alt.width) / s;
            gh.cv4[1] = static_cast<float>(alt.height) / s;
            if (open_pass(alt, nullptr, true, PassKind::Alt)) {
                immediate_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F, PipeId::BackdropH, canvas.view, gh);
                close_pass();
            }
        }
        Globals gv = gu_v;
        gv.cv4[0] = static_cast<float>(device_w) / s;
        gv.cv4[1] = static_cast<float>(device_h) / s;
        if (open_pass(msaa, canvas.view, false, PassKind::Canvas)) {
            immediate_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F, PipeId::BackdropV,
                           r > 0 ? alt.view : fx_snap.view, gv, fx_snap.view);
            close_pass();
        }
    }

    void layer_backdrop(const Globals &gu_h, const Globals &gu_v, int r, int rx0, int ry0, int rx1, int ry1) {
        LayerEntry *entry = current_layer_entry();
        if (entry == nullptr || entry->tex.tex == nullptr) {
            return;
        }
        if (!copy_layer_to_aux(*entry)) {
            return;
        }
        const float s = scale > 0.0F ? scale : 1.0F;
        const auto lx0 = static_cast<float>(rx0) / s;
        const auto ly0 = static_cast<float>(ry0) / s;
        const auto lx1 = static_cast<float>(rx1) / s;
        const auto ly1 = static_cast<float>(ry1) / s;
        if (r > 0) {
            if (!ensure_alt(entry->width, entry->height)) {
                (void)ensure_target_pass();
                return;
            }
            Globals gh = gu_h;
            gh.cv4[0] = static_cast<float>(alt.width) / s;
            gh.cv4[1] = static_cast<float>(alt.height) / s;
            if (open_pass(alt, nullptr, true, PassKind::Alt)) {
                immediate_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F, PipeId::BackdropH, entry->aux.view, gh);
                close_pass();
            }
        }
        Globals gv = gu_v;
        gv.cv4[0] = logical_w();
        gv.cv4[1] = logical_h();
        if (!ensure_target_pass()) {
            return;
        }
        immediate_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F, PipeId::BackdropV,
                       r > 0 ? alt.view : entry->aux.view, gv, entry->aux.view);
        // 层 pass 保持打开。
    }

    // ---- 折射（单遍片元：采样区域快照 → 朝盒心双线性重采样 → 回写目标）----

    void canvas_refraction(const Globals &gu, int rx0, int ry0, int rx1, int ry1) {
        flush_batch();
        close_pass();
        const float s = scale > 0.0F ? scale : 1.0F;
        const auto lx0 = static_cast<float>(rx0) / s;
        const auto ly0 = static_cast<float>(ry0) / s;
        const auto lx1 = static_cast<float>(rx1) / s;
        const auto ly1 = static_cast<float>(ry1) / s;
        // 画布在本帧末是 MSAA 的 resolve 目标：直接采样 canvas.view 会与同一 pass 的 resolve 目标
        // 形成 usage 冲突。先把区域内容拷到只读快照，重采样遍读快照写 MSAA。
        if (!ensure_fx_snap(device_w, device_h)) {
            return;
        }
        copy_region(canvas, fx_snap, rx0, ry0, rx1 - rx0, ry1 - ry0);
        Globals gv = gu;
        gv.cv4[0] = static_cast<float>(device_w) / s;
        gv.cv4[1] = static_cast<float>(device_h) / s;
        if (open_pass(msaa, canvas.view, false, PassKind::Canvas)) {
            immediate_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F, PipeId::Refraction, fx_snap.view, gv);
            close_pass();
        }
    }

    void layer_refraction(const Globals &gu, int rx0, int ry0, int rx1, int ry1) {
        LayerEntry *entry = current_layer_entry();
        if (entry == nullptr || entry->tex.tex == nullptr) {
            return;
        }
        if (!copy_layer_to_aux(*entry)) {
            return;
        }
        const float s = scale > 0.0F ? scale : 1.0F;
        const auto lx0 = static_cast<float>(rx0) / s;
        const auto ly0 = static_cast<float>(ry0) / s;
        const auto lx1 = static_cast<float>(rx1) / s;
        const auto ly1 = static_cast<float>(ry1) / s;
        Globals gv = gu;
        gv.cv4[0] = logical_w();
        gv.cv4[1] = logical_h();
        if (!ensure_target_pass()) {
            return;
        }
        immediate_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F, PipeId::Refraction, entry->aux.view, gv);
        // 层 pass 保持打开。
    }

    // ---- 命令翻译（23 条 CmdKind，逐条对照 gpu_gl_rhi.cpp::translate）----

    // NOLINTNEXTLINE(readability-function-size): 集中式命令翻译表，分支与 CmdKind 一对一，拆分破坏审计对应
    void translate(const DrawCmd &cmd, const CmdData &data, const RhiCapabilities &caps) {
        switch (cmd.kind) {
            case CmdKind::FillRect: {
                BatchKey k{};
                k.pipeline = BasePipe::Solid;
                k.clip = effective_clip();
                begin_batch(k);
                push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                          cmd.bounds.origin.y + cmd.bounds.size.height, bake_alpha(cmd.color, alpha));
                break;
            }
            case CmdKind::ClearRect: {
                // 语义：区域归零（RGBA 全零，不走混合、不受裁剪/alpha 影响）——镜像 Painter::clear_rect。
                BatchKey k{};
                k.pipeline = BasePipe::Solid;
                k.clip = ClipState{};  // 明确关闭裁剪
                k.blend_off = true;
                begin_batch(k);
                push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                          cmd.bounds.origin.y + cmd.bounds.size.height, Color{0, 0, 0, 0});
                break;
            }
            case CmdKind::DrawRect: {
                // 1px 内缩边框：与 Painter::draw_rect 的四条 fill_rect 逐边对齐。
                BatchKey k{};
                k.pipeline = BasePipe::Solid;
                k.clip = effective_clip();
                begin_batch(k);
                const float x0 = cmd.bounds.origin.x;
                const float y0 = cmd.bounds.origin.y;
                const float w = cmd.bounds.size.width;
                const float h = cmd.bounds.size.height;
                const Color c = bake_alpha(cmd.color, alpha);
                push_quad(x0, y0, x0 + w, y0 + 1.0F, c);
                push_quad(x0, y0 + std::max(0.0F, h - 1.0F), x0 + w, y0 + h, c);
                push_quad(x0, y0, x0 + 1.0F, y0 + h, c);
                push_quad(x0 + std::max(0.0F, w - 1.0F), y0, x0 + w, y0 + h, c);
                break;
            }
            case CmdKind::DrawLine: {
                if (cmd.f0 <= 0.0F || cmd.color.a == 0) {
                    break;
                }
                const float dx = cmd.pt1.x - cmd.pt0.x;
                const float dy = cmd.pt1.y - cmd.pt0.y;
                const float len = std::sqrt((dx * dx) + (dy * dy));
                if (len < 1e-4F) {
                    break;
                }
                const float ux = dx / len;
                const float uy = dy / len;
                const float nx = -uy * cmd.f0 * 0.5F;
                const float ny = ux * cmd.f0 * 0.5F;
                // 方头端帽：两端各延伸半宽（近似软件 AA 线段包围盒，容差覆盖）
                const float ax = cmd.pt0.x - (ux * cmd.f0 * 0.5F);
                const float ay = cmd.pt0.y - (uy * cmd.f0 * 0.5F);
                const float bx = cmd.pt1.x + (ux * cmd.f0 * 0.5F);
                const float by = cmd.pt1.y + (uy * cmd.f0 * 0.5F);
                BatchKey k{};
                k.pipeline = BasePipe::Solid;
                k.clip = effective_clip();
                begin_batch(k);
                const Color c = bake_alpha(cmd.color, alpha);
                const Vertex base[4] = {
                    Vertex{.x = ax + nx, .y = ay + ny, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = bx + nx, .y = by + ny, .u = 1.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = bx - nx, .y = by - ny, .u = 1.0F, .v = 1.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = ax - nx, .y = ay - ny, .u = 0.0F, .v = 1.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                };
                verts.insert(verts.end(), base, base + 4);  // NOLINT(*-pro-bounds-pointer-arithmetic)
                break;
            }
            case CmdKind::Polyline: {
                if (data.points == nullptr || data.points->size() < 2 || cmd.f0 <= 0.0F || cmd.color.a == 0) {
                    break;
                }
                const float hw = cmd.f0 * 0.5F;
                BatchKey k{};
                k.pipeline = BasePipe::Solid;
                k.clip = effective_clip();
                begin_batch(k);
                const Color c = bake_alpha(cmd.color, alpha);
                // 首版降级：逐段方头 quad（与 DrawLine 同形）+ 顶点方形帽近似软件的 round
                // join/cap（半透明系列呈串珠）——GPU 与软件的逐位对齐由「容差 golden」阶梯
                // 收口，本波只保证结构正确（同 GL 路径口径）。
                const std::vector<Point> &pts = *data.points;
                for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
                    const float dx = pts[i + 1].x - pts[i].x;
                    const float dy = pts[i + 1].y - pts[i].y;
                    const float len = std::sqrt((dx * dx) + (dy * dy));
                    if (len < 1e-4F) {
                        continue;
                    }
                    const float ux = dx / len;
                    const float uy = dy / len;
                    const float nx = -uy * hw;
                    const float ny = ux * hw;
                    const float ax = pts[i].x - (ux * hw);
                    const float ay = pts[i].y - (uy * hw);
                    const float bx = pts[i + 1].x + (ux * hw);
                    const float by = pts[i + 1].y + (uy * hw);
                    const Vertex quad[4] = {
                        Vertex{
                            .x = ax + nx, .y = ay + ny, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                        Vertex{
                            .x = bx + nx, .y = by + ny, .u = 1.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                        Vertex{
                            .x = bx - nx, .y = by - ny, .u = 1.0F, .v = 1.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                        Vertex{
                            .x = ax - nx, .y = ay - ny, .u = 0.0F, .v = 1.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    };
                    verts.insert(verts.end(), std::begin(quad), std::end(quad));
                }
                for (const Point &pt : pts) {
                    push_quad(pt.x - hw, pt.y - hw, pt.x + hw, pt.y + hw, c);
                }
                break;
            }
            case CmdKind::PolygonFill: {
                if (data.points == nullptr || data.points->size() < 3 || cmd.color.a == 0) {
                    break;
                }
                const std::vector<Point> &pts = *data.points;
                const std::size_t n = pts.size();
                // 首版降级：耳切三角化（无抗锯齿、方角口径），与 Polyline 的降级先例同口径——
                // 结构正确优先，GPU 与软件的逐位对齐由后续「容差 golden」阶梯收口。
                double area2 = 0.0;
                for (std::size_t i = 0; i < n; ++i) {
                    const Point &a = pts[i];
                    const Point &b = pts[(i + 1U) % n];
                    area2 += (static_cast<double>(a.x) * static_cast<double>(b.y)) -
                             (static_cast<double>(b.x) * static_cast<double>(a.y));
                }
                if (std::fabs(area2) < 1e-12) {
                    break;  // 面积退化（共线）：无可见像素
                }
                const double orient = area2 > 0.0 ? 1.0 : -1.0;
                std::vector<std::size_t> ring(n);
                for (std::size_t i = 0; i < n; ++i) {
                    ring[i] = i;
                }
                BatchKey k{};
                k.pipeline = BasePipe::Solid;
                k.clip = effective_clip();
                begin_batch(k);
                const Color c = bake_alpha(cmd.color, alpha);
                const auto cross = [&](std::size_t ai, std::size_t bi, std::size_t ci) -> double {
                    const double abx = static_cast<double>(pts[bi].x) - static_cast<double>(pts[ai].x);
                    const double aby = static_cast<double>(pts[bi].y) - static_cast<double>(pts[ai].y);
                    const double acx = static_cast<double>(pts[ci].x) - static_cast<double>(pts[ai].x);
                    const double acy = static_cast<double>(pts[ci].y) - static_cast<double>(pts[ai].y);
                    return (abx * acy) - (aby * acx);
                };
                const auto point_in_tri = [&](std::size_t pi, std::size_t ai, std::size_t bi, std::size_t ci) -> bool {
                    const double d1 = cross(ai, bi, pi);
                    const double d2 = cross(bi, ci, pi);
                    const double d3 = cross(ci, ai, pi);
                    const bool has_neg = (d1 < 0.0) || (d2 < 0.0) || (d3 < 0.0);
                    const bool has_pos = (d1 > 0.0) || (d2 > 0.0) || (d3 > 0.0);
                    return !(has_neg && has_pos);  // 含边界：保守剔除，宁可少一个耳也不翻转覆盖
                };
                std::size_t guard = 0;
                const std::size_t guard_max = (n * n) + n;  // 防死循环上限：逐耳最多失败 n 轮
                while (ring.size() > 3 && guard++ < guard_max) {
                    bool clipped = false;
                    const std::size_t m = ring.size();
                    for (std::size_t e = 0; e < m; ++e) {
                        const std::size_t ai = ring[e];
                        const std::size_t bi = ring[(e + 1U) % m];
                        const std::size_t ci = ring[(e + 2U) % m];
                        if ((cross(ai, bi, ci) * orient) <= 0.0) {
                            continue;  // 凹角或共线：不是耳
                        }
                        bool contains = false;
                        for (std::size_t q = 0; q < m; ++q) {
                            const std::size_t pi = ring[q];
                            if (pi == ai || pi == bi || pi == ci) {
                                continue;
                            }
                            if (point_in_tri(pi, ai, bi, ci)) {
                                contains = true;
                                break;
                            }
                        }
                        if (contains) {
                            continue;
                        }
                        push_tri(pts[ai].x, pts[ai].y, pts[bi].x, pts[bi].y, pts[ci].x, pts[ci].y, c);
                        ring.erase(ring.begin() + static_cast<std::ptrdiff_t>((e + 1U) % m));
                        clipped = true;
                        break;
                    }
                    if (!clipped) {
                        break;  // 剩余环切不动（数值退化）：丢弃残余，避免错覆盖
                    }
                }
                if (ring.size() == 3) {
                    push_tri(pts[ring[0]].x, pts[ring[0]].y, pts[ring[1]].x, pts[ring[1]].y, pts[ring[2]].x,
                             pts[ring[2]].y, c);
                }
                break;
            }
            case CmdKind::Sector: {
                constexpr float two_pi = 6.28318530717958647692F;
                if (cmd.f0 <= 0.0F || cmd.color.a == 0) {
                    break;
                }
                const float sweep = std::min(cmd.f3 - cmd.f2, two_pi);
                const float outer = cmd.f0;
                const float inner = std::max(0.0F, cmd.f1);
                if (sweep <= 0.0F || inner >= outer) {
                    break;
                }
                BatchKey k{};
                k.pipeline = BasePipe::Solid;
                k.clip = effective_clip();
                begin_batch(k);
                const Color c = bake_alpha(cmd.color, alpha);
                // 首版降级：（环）扇按角度细分为梯形 quad，以弦逼近弧（无 SDF 羽化）。
                constexpr float step = 0.12F;  // 每段弧度（≈6.9°），弦误差 < 外径的 0.1%
                const int slices = std::clamp(static_cast<int>(std::ceil(sweep / step)), 8, 256);
                for (int i = 0; i < slices; ++i) {
                    const float t0 = cmd.f2 + ((sweep * static_cast<float>(i)) / static_cast<float>(slices));
                    const float t1 = cmd.f2 + ((sweep * static_cast<float>(i + 1)) / static_cast<float>(slices));
                    const float c0 = std::cos(t0);
                    const float s0 = std::sin(t0);
                    const float c1 = std::cos(t1);
                    const float s1 = std::sin(t1);
                    const Vertex quad[4] = {
                        Vertex{.x = cmd.pt0.x + (c0 * inner),
                               .y = cmd.pt0.y + (s0 * inner),
                               .u = 0.0F,
                               .v = 0.0F,
                               .r = c.r,
                               .g = c.g,
                               .b = c.b,
                               .a = c.a},
                        Vertex{.x = cmd.pt0.x + (c0 * outer),
                               .y = cmd.pt0.y + (s0 * outer),
                               .u = 1.0F,
                               .v = 0.0F,
                               .r = c.r,
                               .g = c.g,
                               .b = c.b,
                               .a = c.a},
                        Vertex{.x = cmd.pt0.x + (c1 * outer),
                               .y = cmd.pt0.y + (s1 * outer),
                               .u = 1.0F,
                               .v = 1.0F,
                               .r = c.r,
                               .g = c.g,
                               .b = c.b,
                               .a = c.a},
                        Vertex{.x = cmd.pt0.x + (c1 * inner),
                               .y = cmd.pt0.y + (s1 * inner),
                               .u = 0.0F,
                               .v = 1.0F,
                               .r = c.r,
                               .g = c.g,
                               .b = c.b,
                               .a = c.a},
                    };
                    verts.insert(verts.end(), std::begin(quad), std::end(quad));
                }
                break;
            }
            case CmdKind::RoundedBorder: {
                if (cmd.f1 <= 0.0F || cmd.color.a == 0 || cmd.bounds.size.width <= 0.0F ||
                    cmd.bounds.size.height <= 0.0F) {
                    break;
                }
                BatchKey k{};
                k.pipeline = BasePipe::Border;
                k.clip = effective_clip();
                const float radius = std::min(cmd.f0, std::min(cmd.bounds.size.width, cmd.bounds.size.height) * 0.5F);
                k.border_radius = radius;
                k.border_width = cmd.f1;
                k.shape_cx = cmd.bounds.origin.x + (cmd.bounds.size.width * 0.5F);
                k.shape_cy = cmd.bounds.origin.y + (cmd.bounds.size.height * 0.5F);
                k.shape_hw = cmd.bounds.size.width * 0.5F;
                k.shape_hh = cmd.bounds.size.height * 0.5F;
                begin_batch(k);
                // 外扩 1px 容纳外侧羽化带
                push_quad(cmd.bounds.origin.x - 1.0F, cmd.bounds.origin.y - 1.0F,
                          cmd.bounds.origin.x + cmd.bounds.size.width + 1.0F,
                          cmd.bounds.origin.y + cmd.bounds.size.height + 1.0F, bake_alpha(cmd.color, alpha));
                break;
            }
            case CmdKind::PushClip: {
                flush_batch();
                ClipState cur = effective_clip();
                ClipState next;
                next.on = true;
                next.rect = cur.on ? intersect(cur.rect, cmd.bounds) : cmd.bounds;
                next.radius = 0.0F;
                next.aa = true;
                clip_stack.push_back(next);
                break;
            }
            case CmdKind::PushClipRounded: {
                flush_batch();
                ClipState cur = effective_clip();
                ClipState next;
                next.on = true;
                next.rect = cur.on ? intersect(cur.rect, cmd.bounds) : cmd.bounds;
                next.radius = std::min(cmd.f0, cur.on ? cur.radius : cmd.f0);
                next.aa = cmd.rounded_aa && (cur.on ? cur.aa : true);
                clip_stack.push_back(next);
                break;
            }
            case CmdKind::PopClip: {
                flush_batch();
                if (!clip_stack.empty()) {
                    clip_stack.pop_back();
                }
                break;
            }
            case CmdKind::SetAlpha:
                alpha = cmd.alpha;
                break;
            case CmdKind::BeginLayer: {
                // GPU 层缓存（specification/03 §8.7）：重定向到常驻层纹理。层键缺席 /
                // 尺寸变化时（重）分配；随后清空层内裁剪栈（层局部坐标），全局 alpha 保持
                // （子树命令自带绝对 SetAlpha，与 DL 语义一致）。
                const std::uint64_t lkey = cmd.aux_key;
                if (lkey == 0) {
                    break;
                }
                const float s = scale > 0.0F ? scale : 1.0F;
                const int lw = std::max(1, static_cast<int>(std::lround(cmd.bounds.size.width * s)));
                const int lh = std::max(1, static_cast<int>(std::lround(cmd.bounds.size.height * s)));
                flush_batch();
                close_pass();  // 父目标内容落地；后续 flush 按需 Load 重开
                LayerEntry &entry = layer_cache[lkey];
                if ((entry.width != lw || entry.height != lh) && (!create_layer_attachment(&entry, lw, lh))) {
                    layer_cache.erase(lkey);
                    break;
                }

                LayerFrame frame;
                frame.key = lkey;
                frame.saved_clip = clip_stack;
                frame.saved_alpha = alpha;
                frame.width = lw;
                frame.height = lh;
                frame.logical_w = cmd.bounds.size.width;
                frame.logical_h = cmd.bounds.size.height;
                layer_stack.push_back(std::move(frame));
                // Clear 层内零基底；失败由后续 flush 的 ensure_target_pass 兜底重开。
                (void)open_pass(entry.tex, nullptr, true, PassKind::Layer);
                clip_stack.clear();  // 层局部坐标：外部裁剪不带入（合成时经 DrawLayer 批裁剪）
                break;
            }
            case CmdKind::EndLayer: {
                // 层内容定稿（pass 关闭即提交），恢复重定向前的目标与状态（裁剪栈 / alpha）。
                if (layer_stack.empty()) {
                    break;  // 防御：不配对的 EndLayer
                }
                flush_batch();
                close_pass();
                LayerFrame frame = std::move(layer_stack.back());
                layer_stack.pop_back();
                clip_stack = std::move(frame.saved_clip);
                alpha = frame.saved_alpha;
                break;
            }
            case CmdKind::DrawLayer: {
                // 层合成：常驻层纹理按放置矩阵上屏（直色 src-over 语义 + NEAREST 采样）。
                const auto it = layer_cache.find(cmd.aux_key);
                if (it == layer_cache.end() || it->second.tex.tex == nullptr) {
                    // 冷存储未命中（后端重建等）：本帧跳过并整体失效层代际，下帧重录自愈。
                    if (!layer_miss_warned) {
                        AURORA_LOG_WARN("gpu-wgpu",
                                        "DrawLayer missed the resident layer texture, this frame is skipped "
                                        "(re-recorded next frame)");
                        layer_miss_warned = true;
                    }
                    render::detail::bump_gpu_layer_epoch();
                    break;
                }
                const LayerEntry &entry = it->second;
                constexpr Matrix2D identity_mat{};
                const Matrix2D &mat = data.matrix != nullptr ? *data.matrix : identity_mat;
                const float src_scale = cmd.composite_scale > 0.0F ? cmd.composite_scale : 1.0F;
                const float lw = static_cast<float>(entry.width) / src_scale;
                const float lh = static_cast<float>(entry.height) / src_scale;
                BatchKey k{};
                k.pipeline = BasePipe::Image;  // blend_pma=false：层内容为直色 src-over
                k.clip = effective_clip();
                k.nearest_filter = true;  // 与软件位图 floor 采样同语义
                k.view = entry.tex.view;
                begin_batch(k);
                // 仿射矩阵直烘进四角顶点（与 Composite 同构）；uv = 层逻辑角点归一化。
                const Point c0 = mat.apply_to_point(Point{.x = 0.0F, .y = 0.0F});
                const Point c1 = mat.apply_to_point(Point{.x = lw, .y = 0.0F});
                const Point c2 = mat.apply_to_point(Point{.x = lw, .y = lh});
                const Point c3 = mat.apply_to_point(Point{.x = 0.0F, .y = lh});
                const Color c = bake_alpha(Color{255, 255, 255, 255}, alpha);
                const Vertex quad[4] = {
                    Vertex{.x = c0.x, .y = c0.y, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = c1.x, .y = c1.y, .u = 1.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = c2.x, .y = c2.y, .u = 1.0F, .v = 1.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = c3.x, .y = c3.y, .u = 0.0F, .v = 1.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                };
                verts.insert(verts.end(), std::begin(quad), std::end(quad));
                break;
            }
            case CmdKind::DrawText: {
                // 与 software_rhi 同形的数据契约；缺文本/字体直接跳过。空色不绘。
                if (data.text == nullptr || data.font == nullptr || data.text->empty() || cmd.color.a == 0) {
                    break;
                }
                const render::TextLayoutOpts opts =
                    render::decode_text_layout(cmd, data.text_chain != nullptr ? *data.text_chain : std::string{});
                // 软件路径同源：FontEngine 全程物理像素语义；DrawCmd.bounds 为逻辑 dp，原点先换算。
                const float origin_x = cmd.bounds.origin.x * scale;
                const float origin_y = cmd.bounds.origin.y * scale;
                const ClipState clip = effective_clip();
                // aa 恒 Supersample：GPU v1 容差决策——LCD 子像素降级灰度（同 GL）。
                const bool ok = render::emit_text_glyphs(
                    *data.text, *data.font, opts, scale, render::TextAAMode::Supersample, cmd.color, origin_x, origin_y,
                    [this, &clip, &cmd](const render::GlyphAtlas::Entry &entry, render::GlyphAtlas::Mode mode, int dx0,
                                        int dy0, std::uint64_t glyph_key) {
                        // 与 GL 后端同一口径：只承载 A8 覆盖度与 RGBA8 彩色字形，LCD 不进来。
                        // 彩色字形走 TextColor 管线：用字形自身颜色，不乘文字色，仅按 v_color.a
                        // 缩放（见 codespec/specification/03-layout-render.md §8.2）。
                        if (mode == render::GlyphAtlas::Mode::Lcd) {
                            return;
                        }
                        const bool is_color = mode == render::GlyphAtlas::Mode::Color;
                        // 取槽位可能触发页新建/淘汰（不 flush：wgpu 引用保活），须在
                        // begin_batch 之前完成。
                        const GlyphSlotRect slot = acquire_glyph_slot(glyph_key, entry);
                        if (slot.w <= 0 || slot.h <= 0) {
                            return;
                        }
                        BatchKey k{};
                        k.pipeline = is_color ? BasePipe::TextColor : BasePipe::Text;
                        k.blend_pma = is_color;  // 彩色预乘源 → PMA 混合
                        k.clip = clip;
                        k.view = slot.view;  // 槽位所在页纹理（跨页文本自然断批）
                        begin_batch(k);
                        // 顶点坐标：物理像素 → 逻辑 dp（NDC 映射基准）；uv = 槽位预归一化矩形。
                        const float inv_s = 1.0F / scale;
                        const float x0 = static_cast<float>(dx0) * inv_s;
                        const float y0 = static_cast<float>(dy0) * inv_s;
                        push_quad_uv(x0, y0, x0 + (static_cast<float>(slot.w) * inv_s),
                                     y0 + (static_cast<float>(slot.h) * inv_s), slot.u0, slot.v0, slot.u1, slot.v1,
                                     bake_alpha(cmd.color, alpha));
                    });
                (void)ok;  // 无字体面（引擎恒有内置字体，理论不触发）：GPU 路径无位图兜底，跳过
                break;
            }
            case CmdKind::DrawImage: {
                // 软件端契约：空像素 / 非法维度 / 缓冲不足 w*h*4 直接返回。
                if (data.image == nullptr) {
                    break;
                }
                const Image &img = *data.image;
                if (img.pixels.empty() || img.width <= 0 || img.height <= 0) {
                    break;
                }
                if (img.pixels.size() <
                    static_cast<std::uint64_t>(img.width) * static_cast<std::uint64_t>(img.height) * 4U) {
                    break;
                }
                // 常驻流式通道（specification/03 §8.7）：stream_key != 0 走固定纹理槽复用 +
                // 版本增量上传（无 PMA 全帧副本、不参与通用缓存淘汰）；版本未变零上传。
                if (img.stream_key != 0) {
                    StreamSlot *slot = ensure_stream_slot(img.stream_key, img.width, img.height);
                    if (slot == nullptr) {
                        break;
                    }
                    if (slot->version != img.stream_version) {
                        flush_batch();  // 整帧重传前行 0 与已录制批的读危险：先落地引用旧内容的批
                        if (!write_tex_sub(slot->tex, 0, 0, img.width, img.height, img.pixels.data(), 0, 4)) {
                            break;
                        }
                        slot->version = img.stream_version;
                    }
                    BatchKey k{};
                    k.pipeline = BasePipe::Image;
                    k.clip = effective_clip();
                    k.blend_pma = true;  // 输出 PMA 语义，混合同静态图
                    k.pma_in_shader = true;  // 直色纹理：PMA 下沉到片元（上传期无 CPU 预乘）
                    k.view = slot->tex.view;
                    begin_batch(k);
                    push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                              cmd.bounds.origin.y + cmd.bounds.size.height,
                              bake_alpha(Color{255, 255, 255, 255}, alpha));
                    break;
                }
                ImageTexEntry *entry = acquire_image_tex(img);
                if (entry == nullptr) {
                    break;
                }
                // 静态大图首用：compute 生成整条 mip 链（需无开场 render pass，故先落批、
                // 关 pass，生成后再重开目标 pass 继续本帧绘制）。
                if (entry->mips_pending) {
                    flush_batch();
                    close_pass();
                    generate_mips(entry->tex, entry->mip_levels);
                    entry->mips_pending = false;
                    (void)ensure_target_pass();
                }
                BatchKey k{};
                k.pipeline = BasePipe::Image;
                k.clip = effective_clip();
                k.blend_pma = true;
                k.use_mip = entry->mip_levels > 1;
                k.view = entry->tex.view;
                begin_batch(k);
                // 片元色取自 PMA 纹理；顶点色只承载全局 alpha（uv 0..1 全图映射）。
                push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                          cmd.bounds.origin.y + cmd.bounds.size.height, bake_alpha(Color{255, 255, 255, 255}, alpha));
                break;
            }
            case CmdKind::LinearGradient: {
                // 软件端契约：空色标直接返回（不绘制）。
                if (data.colors == nullptr || data.stops == nullptr || data.colors->empty() || data.stops->empty()) {
                    break;
                }
                const float ax = cmd.pt0.x;
                const float ay = cmd.pt0.y;
                const float dx = cmd.pt1.x - ax;
                const float dy = cmd.pt1.y - ay;
                // 软件端退化阈值：物理像素 len_sq < 0.001 → fill_rect(首色)（走实心管线）；
                // 此处同形翻译，scale² 把逻辑长度折算到物理域。
                const float len_sq_phys = ((dx * dx) + (dy * dy)) * scale * scale;
                if (len_sq_phys < 0.001F) {
                    BatchKey k{};
                    k.pipeline = BasePipe::Solid;
                    k.clip = effective_clip();
                    begin_batch(k);
                    push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                              cmd.bounds.origin.y + cmd.bounds.size.height, bake_alpha(data.colors->front(), alpha));
                    break;
                }
                const WGPUTextureView lut = acquire_lut(*data.colors, *data.stops);
                if (lut == nullptr) {
                    break;
                }
                BatchKey k{};
                k.pipeline = BasePipe::Grad;
                k.clip = effective_clip();
                k.grad_ax = ax;
                k.grad_ay = ay;
                k.grad_bx = cmd.pt1.x;
                k.grad_by = cmd.pt1.y;
                k.view = lut;
                begin_batch(k);
                // 片元色取自 LUT；顶点色只承载全局 alpha（RGB 填白仅为可读性）。
                push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                          cmd.bounds.origin.y + cmd.bounds.size.height, bake_alpha(Color{255, 255, 255, 255}, alpha));
                break;
            }
            case CmdKind::RadialGradient: {
                // 软件端契约：空色标 / radius<=0 直接返回。
                if (data.colors == nullptr || data.stops == nullptr || data.colors->empty() || data.stops->empty() ||
                    cmd.f0 <= 0.0F) {
                    break;
                }
                const WGPUTextureView lut = acquire_lut(*data.colors, *data.stops);
                if (lut == nullptr) {
                    break;
                }
                BatchKey k{};
                k.pipeline = BasePipe::Grad;
                k.clip = effective_clip();
                k.grad_radial = true;
                k.grad_ax = cmd.pt0.x;
                k.grad_ay = cmd.pt0.y;
                k.grad_r = cmd.f0;
                k.view = lut;
                begin_batch(k);
                push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                          cmd.bounds.origin.y + cmd.bounds.size.height, bake_alpha(Color{255, 255, 255, 255}, alpha));
                break;
            }
            case CmdKind::Shadow: {
                // 软件契约：blur ≤ 0 硬阴影 = 偏移矩形实心填充；模糊阴影 = 单个 Shadow quad
                // 覆盖扩展区（内部 dist=0 → 因子 1 = fill，外部线性衰减），扩展区 = blur×2。
                const Rect shadow_rect{
                    .origin = Point{.x = cmd.bounds.origin.x + cmd.f0, .y = cmd.bounds.origin.y + cmd.f1},
                    .size = cmd.bounds.size};
                if (cmd.f2 <= 0.0F) {
                    BatchKey k{};
                    k.pipeline = BasePipe::Solid;
                    k.clip = effective_clip();
                    begin_batch(k);
                    push_quad(shadow_rect.origin.x, shadow_rect.origin.y, shadow_rect.origin.x + shadow_rect.size.width,
                              shadow_rect.origin.y + shadow_rect.size.height, bake_alpha(cmd.color, alpha));
                    break;
                }
                const float expand = cmd.f2 * 2.0F;
                BatchKey k{};
                k.pipeline = BasePipe::Shadow;
                k.clip = effective_clip();
                k.shape_cx = shadow_rect.origin.x + (shadow_rect.size.width * 0.5F);
                k.shape_cy = shadow_rect.origin.y + (shadow_rect.size.height * 0.5F);
                k.shape_hw = shadow_rect.size.width * 0.5F;
                k.shape_hh = shadow_rect.size.height * 0.5F;
                k.shadow_blur = cmd.f2;
                begin_batch(k);
                push_quad(shadow_rect.origin.x - expand, shadow_rect.origin.y - expand,
                          shadow_rect.origin.x + shadow_rect.size.width + expand,
                          shadow_rect.origin.y + shadow_rect.size.height + expand, bake_alpha(cmd.color, alpha));
                break;
            }
            case CmdKind::BlurRegion: {
                // 软件契约：radius ≤ 0 直接返回；区域物理像素换算同软件（floor/ceil + 目标
                // 钳制），半径 r = max(1, trunc(radius × scale))。两遍分离 box blur（水平 →
                // 垂直），tap 钳制在区域内（毛玻璃不漏采区外），回写直写替换。
                if (cmd.f0 <= 0.0F) {
                    break;
                }
                int rx0 = 0;
                int ry0 = 0;
                int rx1 = 0;
                int ry1 = 0;
                if (!effect_region_px(cmd.bounds, rx0, ry0, rx1, ry1)) {
                    break;
                }
                const float s = scale > 0.0F ? scale : 1.0F;
                const int r = std::max(1, static_cast<int>(cmd.f0 * s));
                if (!layer_stack.empty()) {
                    layer_blur(r, rx0, ry0, rx1, ry1);  // aux → alt（dir0）→ 层（dir1）
                } else {
                    canvas_blur(r, rx0, ry0, rx1, ry1);  // canvas resolve → alt（dir0）→ 画布（dir1）
                }
                break;
            }
            case CmdKind::BlendRegion: {
                // 软件契约：strength 截断到 [0,1]，≤ 0 直接返回；只改 RGB，alpha 原样保留。
                // 枚举序与 fs_blend 的 mode 分支一一对应（BlendMode Normal..Exclusion = 0..7）。
                const float strength = cmd.f0 < 0.0F ? 0.0F : (cmd.f0 > 1.0F ? 1.0F : cmd.f0);
                if (strength <= 0.0F) {
                    break;
                }
                int rx0 = 0;
                int ry0 = 0;
                int rx1 = 0;
                int ry1 = 0;
                if (!effect_region_px(cmd.bounds, rx0, ry0, rx1, ry1)) {
                    break;
                }
                Globals gu{};
                gu.ctl[3] = static_cast<float>(static_cast<int>(cmd.blend_mode));
                gu.fx[0] = static_cast<float>(cmd.color.r) / 255.0F;
                gu.fx[1] = static_cast<float>(cmd.color.g) / 255.0F;
                gu.fx[2] = static_cast<float>(cmd.color.b) / 255.0F;
                gu.fx[3] = strength;
                if (!layer_stack.empty()) {
                    layer_blend_mask(PipeId::Blend, gu, rx0, ry0, rx1, ry1);
                } else {
                    canvas_blend_mask(PipeId::Blend, gu, rx0, ry0, rx1, ry1);
                }
                break;
            }
            case CmdKind::MaskRegion: {
                // 软件契约：strength 截断到 [0,1]，≤ 0 直接返回；RGB 乘渐变因子（基于区域内
                // 设备像素索引，radial 中心/最大半径按区域尺寸），alpha 不变。
                const float strength = cmd.f0 < 0.0F ? 0.0F : (cmd.f0 > 1.0F ? 1.0F : cmd.f0);
                if (strength <= 0.0F) {
                    break;
                }
                int rx0 = 0;
                int ry0 = 0;
                int rx1 = 0;
                int ry1 = 0;
                if (!effect_region_px(cmd.bounds, rx0, ry0, rx1, ry1)) {
                    break;
                }
                Globals gu{};
                gu.ctl[2] = static_cast<float>(static_cast<int>(cmd.mask_kind));
                gu.fx[3] = strength;
                gu.region[0] = static_cast<float>(rx0);
                gu.region[1] = static_cast<float>(ry0);
                gu.region[2] = static_cast<float>(rx1 - rx0);
                gu.region[3] = static_cast<float>(ry1 - ry0);
                if (!layer_stack.empty()) {
                    layer_blend_mask(PipeId::Mask, gu, rx0, ry0, rx1, ry1);
                } else {
                    canvas_blend_mask(PipeId::Mask, gu, rx0, ry0, rx1, ry1);
                }
                break;
            }
            case CmdKind::Composite: {
                // 软件契约（composite_pixels 前置校验同形）：空像素 / 非法维度 / 缓冲不足
                // 直接返回。仿射矩阵直烘进四角顶点；uv = 源逻辑角点归一化——NEAREST 采样下
                // texel = floor(uv × 尺寸)，与软件逆映射逐像素 floor 取样同构；PMA 直色。
                if (data.image == nullptr) {
                    break;
                }
                const Image &img = *data.image;
                if (img.pixels.empty() || img.width <= 0 || img.height <= 0) {
                    break;
                }
                if (img.pixels.size() <
                    static_cast<std::uint64_t>(img.width) * static_cast<std::uint64_t>(img.height) * 4U) {
                    break;
                }
                ImageTexEntry *entry = acquire_image_tex(img);
                if (entry == nullptr) {
                    break;
                }
                constexpr Matrix2D identity{};
                const Matrix2D &mat = data.matrix != nullptr ? *data.matrix : identity;
                const float src_scale = cmd.composite_scale > 0.0F ? cmd.composite_scale : 1.0F;
                const float lw = static_cast<float>(img.width) / src_scale;
                const float lh = static_cast<float>(img.height) / src_scale;
                BatchKey k{};
                k.pipeline = BasePipe::Image;
                k.clip = effective_clip();
                k.blend_pma = true;
                k.view = entry->tex.view;
                k.nearest_filter = true;
                begin_batch(k);
                const Point c0 = mat.apply_to_point(Point{.x = 0.0F, .y = 0.0F});
                const Point c1 = mat.apply_to_point(Point{.x = lw, .y = 0.0F});
                const Point c2 = mat.apply_to_point(Point{.x = lw, .y = lh});
                const Point c3 = mat.apply_to_point(Point{.x = 0.0F, .y = lh});
                const Color c = bake_alpha(Color{255, 255, 255, 255}, alpha);
                const Vertex quad[4] = {
                    Vertex{.x = c0.x, .y = c0.y, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = c1.x, .y = c1.y, .u = 1.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = c2.x, .y = c2.y, .u = 1.0F, .v = 1.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = c3.x, .y = c3.y, .u = 0.0F, .v = 1.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                };
                verts.insert(verts.end(), std::begin(quad), std::end(quad));
                break;
            }
            case CmdKind::ColorMatrix: {
                // 软件契约（`Painter::color_matrix_region`）：strength 截断到 [0,1]，≤ 0 直接
                // 返回；恒等阵在任意强度下像素逐位不变。参数池缺失/不足 20 元素视为不可执行，
                // 仍计入降级观测点。compute 优先（cs_color_matrix），不可用时回落片元路。
                const float strength = cmd.f0 < 0.0F ? 0.0F : (cmd.f0 > 1.0F ? 1.0F : cmd.f0);
                if (strength <= 0.0F) {
                    break;
                }
                if (data.params == nullptr || data.params->size() < 20U) {
                    note_effect_cmd_skipped(cmd.kind, caps, stats);
                    break;
                }
                static constexpr std::array<float, 20> AURORA_COLOR_IDENTITY = {
                    1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F,
                    0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F};
                const std::vector<float> &m = *data.params;
                if (std::equal(AURORA_COLOR_IDENTITY.begin(), AURORA_COLOR_IDENTITY.end(), m.begin())) {
                    break;
                }
                int rx0 = 0;
                int ry0 = 0;
                int rx1 = 0;
                int ry1 = 0;
                if (!effect_region_px(cmd.bounds, rx0, ry0, rx1, ry1)) {
                    break;
                }
                Globals gu{};
                gu.cm_r0[0] = m[0];
                gu.cm_r0[1] = m[1];
                gu.cm_r0[2] = m[2];
                gu.cm_r0[3] = m[3];
                gu.cm_r1[0] = m[5];
                gu.cm_r1[1] = m[6];
                gu.cm_r1[2] = m[7];
                gu.cm_r1[3] = m[8];
                gu.cm_r2[0] = m[10];
                gu.cm_r2[1] = m[11];
                gu.cm_r2[2] = m[12];
                gu.cm_r2[3] = m[13];
                gu.cm_r3[0] = m[15];
                gu.cm_r3[1] = m[16];
                gu.cm_r3[2] = m[17];
                gu.cm_r3[3] = m[18];
                gu.cm_off[0] = m[4];
                gu.cm_off[1] = m[9];
                gu.cm_off[2] = m[14];
                gu.cm_off[3] = m[19];
                gu.cm_ctl[0] = strength;
                gu.region[0] = static_cast<float>(rx0);
                gu.region[1] = static_cast<float>(ry0);
                gu.region[2] = static_cast<float>(rx1 - rx0);
                gu.region[3] = static_cast<float>(ry1 - ry0);
                if (!layer_stack.empty()) {
                    layer_blend_mask(PipeId::ColorMatrix, gu, rx0, ry0, rx1, ry1);
                } else {
                    canvas_blend_mask(PipeId::ColorMatrix, gu, rx0, ry0, rx1, ry1);
                }
                break;
            }
            case CmdKind::Noise: {
                // 参数池布局见 `Painter::noise_region` 录制端：[intensity, cell_size, seed]。
                if (data.params == nullptr || data.params->size() < 3U) {
                    note_effect_cmd_skipped(cmd.kind, caps, stats);
                    break;
                }
                const std::vector<float> &np = *data.params;
                const float intensity = np[0] < 0.0F ? 0.0F : (np[0] > 1.0F ? 1.0F : np[0]);
                if (intensity <= 0.0F) {
                    break;
                }
                int rx0 = 0;
                int ry0 = 0;
                int rx1 = 0;
                int ry1 = 0;
                if (!effect_region_px(cmd.bounds, rx0, ry0, rx1, ry1)) {
                    break;
                }
                const float s = scale > 0.0F ? scale : 1.0F;
                const float cell_size = np[1] > 0.0F ? np[1] : 1.0F;
                Globals gu{};
                gu.noise_ctl[0] = intensity;
                gu.noise_ctl[1] = 1.0F / std::max(1.0F, cell_size * s);
                gu.noise_ctl[2] = np[2];
                gu.noise_ctl[3] = static_cast<float>(static_cast<int>(cmd.blend_mode));
                gu.region[0] = static_cast<float>(rx0);
                gu.region[1] = static_cast<float>(ry0);
                gu.region[2] = static_cast<float>(rx1 - rx0);
                gu.region[3] = static_cast<float>(ry1 - ry0);
                if (!layer_stack.empty()) {
                    layer_blend_mask(PipeId::Noise, gu, rx0, ry0, rx1, ry1);
                } else {
                    canvas_blend_mask(PipeId::Noise, gu, rx0, ry0, rx1, ry1);
                }
                break;
            }
            case CmdKind::BackdropFilter: {
                // 参数池布局见 `Painter::backdrop_filter_region` 录制端：
                // [blur_radius, saturation, brightness, contrast, tint_strength, corner_radius, respect_shape]。
                if (data.params == nullptr || data.params->size() < 7U) {
                    note_effect_cmd_skipped(cmd.kind, caps, stats);
                    break;
                }
                const std::vector<float> &bp = *data.params;
                const float blur = bp[0];
                const ColorAdjust adjust{.saturation = bp[1], .brightness = bp[2], .contrast = bp[3]};
                const ColorMatrix matrix = adjust.matrix();
                const bool adjust_on = matrix.m != ColorMatrix::identity().m;
                const float tint_strength = bp[4] < 0.0F ? 0.0F : (bp[4] > 1.0F ? 1.0F : bp[4]);
                const bool tint_on = tint_strength > 0.0F;
                if (blur <= 0.0F && !adjust_on && !tint_on) {
                    break;
                }
                int rx0 = 0;
                int ry0 = 0;
                int rx1 = 0;
                int ry1 = 0;
                if (!effect_region_px(cmd.bounds, rx0, ry0, rx1, ry1)) {
                    break;
                }
                const float s = scale > 0.0F ? scale : 1.0F;
                const int r = blur > 0.0F ? std::max(1, static_cast<int>(blur * s)) : 0;
                const float rad = bp[5] * s;
                const bool shaped = bp[6] != 0.0F && rad > 0.0F;
                Globals gu_h{};
                gu_h.region[0] = static_cast<float>(rx0);
                gu_h.region[1] = static_cast<float>(ry0);
                gu_h.region[2] = static_cast<float>(rx1 - rx0);
                gu_h.region[3] = static_cast<float>(ry1 - ry0);
                gu_h.tex_ctl[2] = static_cast<float>(r);
                gu_h.ctl[1] = rad;
                gu_h.ctl[2] = shaped ? 1.0F : 0.0F;
                gu_h.shape[0] = (cmd.bounds.origin.x + (cmd.bounds.size.width * 0.5F)) * s;
                gu_h.shape[1] = (cmd.bounds.origin.y + (cmd.bounds.size.height * 0.5F)) * s;
                gu_h.shape[2] = cmd.bounds.size.width * 0.5F * s;
                gu_h.shape[3] = cmd.bounds.size.height * 0.5F * s;
                Globals gu_v = gu_h;
                gu_v.tex_ctl[3] = (shaped && r > 0) ? 1.0F : 0.0F;
                gu_v.cm_r0[0] = matrix.m[0];
                gu_v.cm_r0[1] = matrix.m[1];
                gu_v.cm_r0[2] = matrix.m[2];
                gu_v.cm_r0[3] = matrix.m[3];
                gu_v.cm_r1[0] = matrix.m[5];
                gu_v.cm_r1[1] = matrix.m[6];
                gu_v.cm_r1[2] = matrix.m[7];
                gu_v.cm_r1[3] = matrix.m[8];
                gu_v.cm_r2[0] = matrix.m[10];
                gu_v.cm_r2[1] = matrix.m[11];
                gu_v.cm_r2[2] = matrix.m[12];
                gu_v.cm_r2[3] = matrix.m[13];
                gu_v.cm_r3[0] = matrix.m[15];
                gu_v.cm_r3[1] = matrix.m[16];
                gu_v.cm_r3[2] = matrix.m[17];
                gu_v.cm_r3[3] = matrix.m[18];
                gu_v.cm_off[0] = matrix.m[4];
                gu_v.cm_off[1] = matrix.m[9];
                gu_v.cm_off[2] = matrix.m[14];
                gu_v.cm_off[3] = matrix.m[19];
                gu_v.cm_ctl[0] = adjust_on ? 1.0F : 0.0F;
                gu_v.cm_ctl[1] = tint_on ? 1.0F : 0.0F;
                gu_v.fx[0] = static_cast<float>(cmd.color.r);
                gu_v.fx[1] = static_cast<float>(cmd.color.g);
                gu_v.fx[2] = static_cast<float>(cmd.color.b);
                gu_v.fx[3] = tint_strength;
                gu_v.ctl[3] = static_cast<float>(static_cast<int>(cmd.blend_mode));
                if (!layer_stack.empty()) {
                    layer_backdrop(gu_h, gu_v, r, rx0, ry0, rx1, ry1);
                } else {
                    canvas_backdrop(gu_h, gu_v, r, rx0, ry0, rx1, ry1);
                }
                break;
            }
            case CmdKind::Refraction: {
                // 参数池布局见 `Painter::refract_region` 录制端：
                // [corner_radius, edge_width, strength, chromatic_shift, respect_shape]。
                // 位移强度 0 或带宽非法时软件逐位不变（重采样无源即无差），直接跳过、不计降级。
                if (data.params == nullptr || data.params->size() < 5U) {
                    note_effect_cmd_skipped(cmd.kind, caps, stats);
                    break;
                }
                const std::vector<float> &rp = *data.params;
                if (rp[2] <= 0.0F || rp[1] <= 0.0F) {
                    break;
                }
                int rx0 = 0;
                int ry0 = 0;
                int rx1 = 0;
                int ry1 = 0;
                if (!effect_region_px(cmd.bounds, rx0, ry0, rx1, ry1)) {
                    break;
                }
                const float s = scale > 0.0F ? scale : 1.0F;
                const bool respect = rp[4] != 0.0F;
                Globals gu{};
                gu.region[0] = static_cast<float>(rx0);
                gu.region[1] = static_cast<float>(ry0);
                gu.region[2] = static_cast<float>(rx1 - rx0);
                gu.region[3] = static_cast<float>(ry1 - ry0);
                gu.shape[0] = (cmd.bounds.origin.x + (cmd.bounds.size.width * 0.5F)) * s;
                gu.shape[1] = (cmd.bounds.origin.y + (cmd.bounds.size.height * 0.5F)) * s;
                gu.shape[2] = cmd.bounds.size.width * 0.5F * s;
                gu.shape[3] = cmd.bounds.size.height * 0.5F * s;
                gu.ctl[0] = respect ? (rp[0] * s) : 0.0F;
                gu.ctl[1] = respect ? 1.0F : 0.0F;
                gu.fx[0] = rp[2] * s;  // 位移强度（设备像素）
                gu.fx[1] = rp[1] * s;  // 位移带宽（设备像素）
                gu.fx[2] = rp[3] * s;  // 色散位移（设备像素）
                if (!layer_stack.empty()) {
                    layer_refraction(gu, rx0, ry0, rx1, ry1);
                } else {
                    canvas_refraction(gu, rx0, ry0, rx1, ry1);
                }
                break;
            }
            case CmdKind::ShadowSDF: {
                // 参数池布局见 `Painter::draw_shadow` 录制端：
                // [offset_x, offset_y, blur, spread, corner_radius, inner]。
                if (cmd.color.a == 0 || cmd.bounds.size.width <= 0.0F || cmd.bounds.size.height <= 0.0F) {
                    break;
                }
                if (data.params == nullptr || data.params->size() < 6U) {
                    note_effect_cmd_skipped(cmd.kind, caps, stats);
                    break;
                }
                const std::vector<float> &sp = *data.params;
                const Rect grown{
                    .origin = Point{.x = cmd.bounds.origin.x + sp[0] - sp[3], .y = cmd.bounds.origin.y + sp[1] - sp[3]},
                    .size = Size{.width = cmd.bounds.size.width + (sp[3] * 2.0F),
                                 .height = cmd.bounds.size.height + (sp[3] * 2.0F)}};
                if (grown.size.width <= 0.0F || grown.size.height <= 0.0F) {
                    break;
                }
                const float s = scale > 0.0F ? scale : 1.0F;
                const bool inner = sp[5] != 0.0F;
                const float blur = sp[2];
                const float pad = inner ? 0.0F : ((blur > 0.0F) ? (blur * 2.0F) : 1.0F);
                BatchKey k{};
                k.pipeline = BasePipe::ShadowSdf;
                k.clip = effective_clip();
                k.shape_cx = (grown.origin.x + (grown.size.width * 0.5F)) * s;
                k.shape_cy = (grown.origin.y + (grown.size.height * 0.5F)) * s;
                k.shape_hw = grown.size.width * 0.5F * s;
                k.shape_hh = grown.size.height * 0.5F * s;
                k.sdf_radius = std::min({sp[4] * s, k.shape_hw, k.shape_hh});
                k.sdf_blur = blur * s;
                k.sdf_inner = inner ? 1.0F : 0.0F;
                begin_batch(k);
                push_quad(grown.origin.x - pad, grown.origin.y - pad, grown.origin.x + grown.size.width + pad,
                          grown.origin.y + grown.size.height + pad, bake_alpha(cmd.color, alpha));
                break;
            }
            case CmdKind::BorderGradient: {
                // 参数池：[width, radius, angle_deg, stop0, stop1, ...]；色标走 color 池。
                // 非法渐变形态（色标 < 2 或停靠数不等）回落纯色描边，与软件退化档逐位等价。
                if (cmd.bounds.size.width <= 0.0F || cmd.bounds.size.height <= 0.0F) {
                    break;
                }
                if (data.params == nullptr || data.params->size() < 3U) {
                    note_effect_cmd_skipped(cmd.kind, caps, stats);
                    break;
                }
                const std::vector<float> &bp = *data.params;
                const float width = bp[0];
                if (width <= 0.0F) {
                    break;
                }
                const float radius = std::min(bp[1], std::min(cmd.bounds.size.width, cmd.bounds.size.height) * 0.5F);
                const bool gradient = data.colors != nullptr && data.colors->size() >= 2U &&
                                      data.params->size() == data.colors->size() + 3U;
                if (!gradient) {
                    if (cmd.color.a == 0) {
                        break;
                    }
                    BatchKey k{};
                    k.pipeline = BasePipe::Border;
                    k.clip = effective_clip();
                    k.border_radius = radius;
                    k.border_width = width;
                    k.shape_cx = cmd.bounds.origin.x + (cmd.bounds.size.width * 0.5F);
                    k.shape_cy = cmd.bounds.origin.y + (cmd.bounds.size.height * 0.5F);
                    k.shape_hw = cmd.bounds.size.width * 0.5F;
                    k.shape_hh = cmd.bounds.size.height * 0.5F;
                    begin_batch(k);
                    push_quad(cmd.bounds.origin.x - 1.0F, cmd.bounds.origin.y - 1.0F,
                              cmd.bounds.origin.x + cmd.bounds.size.width + 1.0F,
                              cmd.bounds.origin.y + cmd.bounds.size.height + 1.0F, bake_alpha(cmd.color, alpha));
                    break;
                }
                const std::vector<float> stops(bp.begin() + 3, bp.end());
                const WGPUTextureView lut = acquire_lut(*data.colors, stops);
                if (lut == nullptr) {
                    break;
                }
                const float s = scale > 0.0F ? scale : 1.0F;
                const float rad_axis = bp[2] * std::numbers::pi_v<float> / 180.0F;
                const float ax = std::cos(rad_axis);
                const float ay = std::sin(rad_axis);
                const float hw = cmd.bounds.size.width * 0.5F * s;
                const float hh = cmd.bounds.size.height * 0.5F * s;
                const float extent = std::fabs(hw * ax) + std::fabs(hh * ay);
                BatchKey k{};
                k.pipeline = BasePipe::BorderGrad;
                k.clip = effective_clip();
                k.shape_cx = (cmd.bounds.origin.x + (cmd.bounds.size.width * 0.5F)) * s;
                k.shape_cy = (cmd.bounds.origin.y + (cmd.bounds.size.height * 0.5F)) * s;
                k.shape_hw = hw;
                k.shape_hh = hh;
                k.border_radius = radius * s;
                k.border_width = width * s;
                k.grad_ax = ax;
                k.grad_ay = ay;
                k.grad_cx = k.shape_cx;
                k.grad_cy = k.shape_cy;
                k.grad_inv_extent = extent > 0.0F ? (0.5F / extent) : 0.0F;
                k.view = lut;
                begin_batch(k);
                push_quad(cmd.bounds.origin.x - 1.0F, cmd.bounds.origin.y - 1.0F,
                          cmd.bounds.origin.x + cmd.bounds.size.width + 1.0F,
                          cmd.bounds.origin.y + cmd.bounds.size.height + 1.0F,
                          bake_alpha(Color{255, 255, 255, 255}, alpha));
                break;
            }
            case CmdKind::Ellipse:
            case CmdKind::EllipseStroke: {
                const bool stroke = cmd.kind == CmdKind::EllipseStroke;
                if (cmd.color.a == 0 || cmd.bounds.size.width <= 0.0F || cmd.bounds.size.height <= 0.0F) {
                    break;
                }
                if (stroke && cmd.f0 <= 0.0F) {
                    break;
                }
                const float s = scale > 0.0F ? scale : 1.0F;
                const float rx = cmd.bounds.size.width * 0.5F;
                const float ry = cmd.bounds.size.height * 0.5F;
                const float cx = cmd.bounds.origin.x + rx;
                const float cy = cmd.bounds.origin.y + ry;
                const float t = stroke ? cmd.f0 * s : 0.0F;
                const float reach = std::max(rx, ry) + (stroke ? ((cmd.f0 * 0.5F) + 1.0F) : 1.0F);
                BatchKey k{};
                k.pipeline = BasePipe::Ellipse;
                k.clip = effective_clip();
                k.shape_cx = cx * s;
                k.shape_cy = cy * s;
                k.shape_hw = rx * s;
                k.shape_hh = ry * s;
                k.ellipse_stroke = t;
                begin_batch(k);
                push_quad(cx - reach, cy - reach, cx + reach, cy + reach, bake_alpha(cmd.color, alpha));
                break;
            }
            default:
                // 越界命令值（枚举扩项未落到上面的分支）：跳过、不产生几何/批次，也不计入
                // skipped_cmds——该字段口径是「后端按能力位主动降级的效果命令条数」，不含未知命令。
                break;
        }
    }

    // ---- present：画布 resolve 纹理 → swapchain 全屏 quad（fs_copy 直贴）----

    void draw_present() {
        if (frame_view == nullptr || !ensure_present_pipeline(surface_format)) {
            return;
        }
        // canvas_ 行 0 = 逻辑 y = 0 = NDC +1：uv 自上而下直贴，无翻转。
        constexpr Vertex quad[4] = {
            Vertex{.x = -1.0F, .y = 1.0F, .u = 0.0F, .v = 0.0F, .r = 255, .g = 255, .b = 255, .a = 255},
            Vertex{.x = 1.0F, .y = 1.0F, .u = 1.0F, .v = 0.0F, .r = 255, .g = 255, .b = 255, .a = 255},
            Vertex{.x = 1.0F, .y = -1.0F, .u = 1.0F, .v = 1.0F, .r = 255, .g = 255, .b = 255, .a = 255},
            Vertex{.x = -1.0F, .y = -1.0F, .u = 0.0F, .v = 1.0F, .r = 255, .g = 255, .b = 255, .a = 255},
        };
        constexpr Vertex tri[6] = {quad[0], quad[1], quad[2], quad[0], quad[2], quad[3]};
        constexpr std::uint64_t vbytes = sizeof(tri);
        const std::uint64_t voff = vstage.size();
        if (!grow_vertex_buffer(voff + vbytes)) {
            return;
        }
        wgpuQueueWriteBuffer(queue, vertex_buf, voff, tri, sizeof(tri));
        // NOLINTNEXTLINE(*-pro-type-reinterpret-cast)
        const std::span tri_bytes{reinterpret_cast<const std::uint8_t *>(tri), sizeof(tri)};
        vstage.insert(vstage.end(), tri_bytes.begin(), tri_bytes.end());
        constexpr Globals gu{};  // vs_present 不用 cv4；fs_copy 只用 uv
        std::uint64_t uoff = 0;
        WGPUBindGroup bg = nullptr;
        if (!upload_globals_and_bind(gu, canvas.view, &uoff, &bg)) {
            return;
        }
        WGPURenderPassColorAttachment att{};
        att.view = frame_view;
        att.resolveTarget = nullptr;
        att.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
        att.loadOp = WGPULoadOp_Clear;
        att.storeOp = WGPUStoreOp_Store;
        att.clearValue = WGPUColor{.r = 0.0, .g = 0.0, .b = 0.0, .a = 1.0};
        WGPURenderPassDescriptor pd{};
        pd.colorAttachmentCount = 1;
        pd.colorAttachments = &att;
        const WGPURenderPassEncoder ppass = wgpuCommandEncoderBeginRenderPass(encoder, &pd);
        if (ppass == nullptr) {
            wgpuBindGroupRelease(bg);
            return;
        }
        wgpuRenderPassEncoderSetPipeline(ppass, pipe_present);
        wgpuRenderPassEncoderSetVertexBuffer(ppass, 0, vertex_buf, voff, vbytes);
        wgpuRenderPassEncoderSetBindGroup(ppass, 0, bg, 0, nullptr);
        wgpuRenderPassEncoderDraw(ppass, 6, 1, 0, 0);
        wgpuRenderPassEncoderEnd(ppass);
        wgpuRenderPassEncoderRelease(ppass);
        wgpuBindGroupRelease(bg);
        stats.draw_calls++;
        stats.vertices += 6;
    }

    // ---- 帧生命周期 ----

    [[nodiscard]] bool begin_frame(int device_width, int device_height, float frame_scale) {
        if (!device_ok || device_width <= 0 || device_height <= 0) {
            return false;
        }
        // 上一帧读回若未被消费（宿主跳过 `read_pixels`）：先把映射**结清**再允许本帧复用
        // readback 缓冲——对已映射/映射中的缓冲提交 copy 是 wgpu Validation Error（Rust 侧
        // panic 经 C FFI 不可 unwind，直接 abort）。map 回调只在 `pump` 里推进，故此处必须
        // 主动泵一次；泵不完（超时）则保持 armed，由 `end_frame` 跳过本帧读回。
        if (map_armed) {
            if (!map_done) {
                (void)pump(map_done, 2000);
            }
            if (map_done) {
                if (readback_mapped) {
                    wgpuBufferUnmap(readback);
                    readback_mapped = false;
                }
                map_armed = false;  // 映射已结清（成功解除或失败本就未映射）：缓冲可复用
            }
        }
        stats = {};
        clip_stack.clear();
        layer_stack.clear();  // 防御：上帧不配对 BeginLayer 残留
        alpha = 1.0;
        key_active = false;
        key = BatchKey{};
        verts.clear();
        vstage.clear();
        ustage.clear();
        // ⚠️ 形参更名前此处误写自赋值：成员 scale 从未被更新（dead store 即其症状）。
        scale = frame_scale > 0.0F ? frame_scale : 1.0F;
        map_done = false;

        if (surface != nullptr) {
            if ((!surface_configured || surface_cw != device_width || surface_ch != device_height) &&
                (!configure_surface(device_width, device_height))) {
                return false;
            }

            // WGPUSurfaceGetCurrentTextureStatus 无 0 枚举项：占位 Timeout，GetCurrentTexture 即覆盖。
            WGPUSurfaceTexture st{.status = WGPUSurfaceGetCurrentTextureStatus_Timeout};
            wgpuSurfaceGetCurrentTexture(surface, &st);
            if (st.status == WGPUSurfaceGetCurrentTextureStatus_Outdated ||
                st.status == WGPUSurfaceGetCurrentTextureStatus_Lost) {
                // 尺寸/设备变化：重配一次再取；仍失败则本帧放弃。
                if (st.texture != nullptr) {
                    wgpuTextureRelease(st.texture);  // Outdated 亦回纹理：先弃再重取
                }
                surface_configured = false;
                if (!configure_surface(device_width, device_height)) {
                    return false;
                }
                wgpuSurfaceGetCurrentTexture(surface, &st);
            }
            switch (st.status) {
                case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal:
                case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal:
                    break;
                case WGPUSurfaceGetCurrentTextureStatus_Lost:
                    device_ok = false;  // 设备丢失级：永久回退（契约语义）
                    return false;
                default:
                    return false;
            }
            if (st.texture == nullptr) {
                return false;
            }
            wgpu_release(frame_view, wgpuTextureViewRelease);
            wgpu_release(frame_tex, wgpuTextureRelease);  // 上帧滞留引用（防御：end_frame 未跑）
            frame_view = wgpuTextureCreateView(st.texture, nullptr);
            frame_tex = st.texture;  // 本体引用持到 end_frame submit 后释放（见成员注释）
            if (frame_view == nullptr) {
                return false;
            }
        }
        // 画布三件套与帧同尺寸（离屏/宿主统一渲染目标；present 另走上屏 pass）。
        if (!ensure_canvas_targets(device_width, device_height)) {
            return false;
        }

        encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
        if (encoder == nullptr) {
            return false;
        }
        // 帧零基底：整帧清透明（与软件 begin 后零基底同源；窗口底色由 DL 内 FillRect 承担）。
        if (!open_pass(msaa, canvas.view, true, PassKind::Canvas)) {
            wgpu_release(encoder, wgpuCommandEncoderRelease);
            return false;
        }
        frame_open = true;
        return true;
    }

    void end_frame() {
        if (!device_ok || !frame_open) {
            return;
        }
        flush_batch();
        close_pass();  // 最终 resolve：canvas_ 纹理此刻承载整帧内容

        if (surface == nullptr) {
            // 离屏诊断通道：帧尾拷贝，read_pixels 处等待 map。上一次 map 仍未落地
            // （宿主跳过 read_pixels）时**不再复用** readback 缓冲——向已映射/映射中的
            // 缓冲提交 copy 是 wgpu Validation Error（Rust 侧 panic 经 C FFI 不可 unwind，
            // 直接 abort），此处按「本帧无读回数据」降级。
            if (readback_enabled && !map_armed) {
                arm_readback();
            }
        } else {
            draw_present();
        }

        const WGPUCommandBuffer cmdbuf = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpu_release(encoder, wgpuCommandEncoderRelease);
        frame_open = false;
        if (cmdbuf == nullptr) {
            return;
        }
        wgpuQueueSubmit(queue, 1, &cmdbuf);
        wgpuCommandBufferRelease(cmdbuf);
        if (surface == nullptr) {
            map_readback();  // 提交完成后才能登记映射（见 arm_readback 注释）
        }

        if (surface != nullptr && wgpuSurfacePresent(surface) != WGPUStatus_Success) {
            AURORA_LOG_WARN("gpu-wgpu", "surfacePresent failed");
        }
        wgpu_release(frame_view, wgpuTextureViewRelease);
        wgpu_release(frame_tex, wgpuTextureRelease);
    }

    // 目标纹理 → MAP_READ 缓冲拷贝（编入本帧 command buffer）。⚠️ mapAsync 必须延后到
    // submit 之后（map_readback）：提交前登记映射会让 wgpu-core 立即完成映射，
    // 随后的 submit 因「写已映射缓冲」直接 Validation Error panic。
    void arm_readback() {
        if (canvas.tex == nullptr || device_w <= 0 || device_h <= 0) {
            return;
        }
        const std::uint32_t bpr = ((static_cast<std::uint32_t>(device_w) * 4U) + 255U) & ~255U;
        const std::uint64_t len = static_cast<std::uint64_t>(bpr) * static_cast<std::uint32_t>(device_h);
        if (readback != nullptr && readback_cap < len) {
            wgpu_release(readback, wgpuBufferRelease);
        }
        if (readback == nullptr) {
            WGPUBufferDescriptor bd{};
            bd.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
            bd.size = len;
            readback = wgpuDeviceCreateBuffer(device, &bd);
            if (readback == nullptr) {
                AURORA_LOG_WARN("gpu-wgpu", "readback buffer alloc failed (", len, " bytes)");
                return;
            }
            readback_cap = len;
        }
        WGPUTexelCopyTextureInfo src{};
        src.texture = canvas.tex;
        src.mipLevel = 0;
        src.aspect = WGPUTextureAspect_All;
        WGPUTexelCopyBufferInfo dst{};
        dst.buffer = readback;
        dst.layout.bytesPerRow = bpr;
        dst.layout.rowsPerImage = static_cast<std::uint32_t>(device_h);
        WGPUExtent3D extent;
        extent.width = static_cast<std::uint32_t>(device_w);
        extent.height = static_cast<std::uint32_t>(device_h);
        extent.depthOrArrayLayers = 1;
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &src, &dst, &extent);
        readback_bpr = bpr;
        readback_len = len;
        map_done = false;
        map_armed = true;
    }

    // submit 之后登记映射；回调经 pump(ProcessEvents) 触发。
    void map_readback() {
        if (!map_armed || readback == nullptr) {
            return;
        }
        WGPUBufferMapCallbackInfo cb{.mode = WGPUCallbackMode_WaitAnyOnly};  // mode 无 0 枚举项，随声明给值
        cb.callback = &Impl::on_map_cb;
        cb.userdata1 = this;
        wgpuBufferMapAsync(readback, WGPUMapMode_Read, 0, readback_len, cb);
    }

    [[nodiscard]] bool read_pixels(std::vector<std::uint8_t> &out) {
        // 仅离屏模式提供读回（宿主 swapchain 的读回由宿主自行缓存，对齐 GL 路径）；
        // 读回通道关闭期间帧尾不登记拷贝，故无数据可读。
        if (!device_ok || surface != nullptr || !readback_enabled || readback == nullptr || !map_armed ||
            device_w <= 0 || device_h <= 0) {
            return false;
        }
        map_armed = false;
        if (!map_done && !pump(map_done, 2000)) {
            return false;
        }
        const auto w = static_cast<std::size_t>(device_w);
        const auto h = static_cast<std::size_t>(device_h);
        out.assign(w * h * 4U, 0);
        const auto *base = static_cast<const std::uint8_t *>(
            wgpuBufferGetConstMappedRange(readback, 0, static_cast<std::size_t>(readback_len)));
        if (base == nullptr) {
            return false;
        }
        for (std::size_t y = 0; y < h; ++y) {
            // NOLINTNEXTLINE(*-pro-bounds-pointer-arithmetic)
            std::memcpy(out.data() + (y * w * 4U), base + (y * readback_bpr), w * 4U);
        }
        wgpuBufferUnmap(readback);
        readback_mapped = false;
        return true;
    }
};

// ============================================================
// WgpuRhi 公共面
// ============================================================

WgpuRhi::WgpuRhi() : impl_(std::make_unique<Impl>()) {}

WgpuRhi::WgpuRhi(const WgpuRhiOptions &options) : impl_(std::make_unique<Impl>(options)) {}

WgpuRhi::~WgpuRhi() = default;

auto WgpuRhi::valid() const -> bool { return impl_ && impl_->device_ok; }

auto WgpuRhi::submit(const DrawCmd &cmd, const CmdData &data) -> void {
    if (impl_ == nullptr || !impl_->device_ok || !impl_->frame_open) {
        return;  // 帧外提交的命令不消费（对齐 GL 路径 active 守卫）
    }
    // 能力位取 `capabilities()`（唯一事实源，构造期确定、帧间不变）：效果命令的降级分支据此判定。
    impl_->translate(cmd, data, WgpuRhi::capabilities());
}

auto WgpuRhi::begin_frame(int device_width, int device_height, float scale) -> bool {
    return impl_ != nullptr && impl_->begin_frame(device_width, device_height, scale);
}

auto WgpuRhi::end_frame() -> void {
    if (impl_ != nullptr) {
        impl_->end_frame();
    }
}

auto WgpuRhi::stats() const -> FrameStats {
    if (impl_ == nullptr) {
        return {};
    }
    return impl_->stats;
}

auto WgpuRhi::set_glyph_page_size(int side) const -> void {
    if (impl_ != nullptr && side > 0) {
        impl_->glyph_page_size = side;
    }
}

auto WgpuRhi::set_readback_enabled(bool on) const -> void {
    if (impl_ != nullptr) {
        impl_->readback_enabled = on;
    }
}

auto WgpuRhi::set_compute_effects_enabled(bool on) const -> void {
    if (impl_ != nullptr) {
        impl_->fx_compute_enabled = on;
    }
}

auto WgpuRhi::read_pixels(std::vector<std::uint8_t> &out) const -> bool {
    return impl_ != nullptr && impl_->read_pixels(out);
}

auto WgpuRhi::capabilities() const -> RhiCapabilities {
    RhiCapabilities caps;
    if (impl_ != nullptr && impl_->device_ok) {
        caps.gpu = true;
        caps.compute = impl_->compute_cap;
        // 颜色矩阵与噪声由片元 pass + compute 实路径兑现（compute 不可用时片元兜底），背景
        // 滤镜由片元两遍实路径兑现，折射由片元单遍实路径兑现，故均与 compute 位解耦、恒按已实现申报。
        caps.backdrop_filter = true;
        caps.refraction = true;
        caps.color_matrix = true;
        caps.noise = true;
    }
    // native_surface_import：wgpu-native v29 C API 无外部共享纹理导入入口，恒 false。
    return caps;
}

// ---- 流式纹理槽（specification/03 §8.7）：句柄 = 槽键，与 DrawImage 流式分支同存储 ----

auto WgpuRhi::acquire_stream_image(std::uint64_t key, int width, int height) -> StreamImageId {
    if (impl_ == nullptr || !impl_->device_ok) {
        return 0;
    }
    return impl_->ensure_stream_slot(key, width, height) != nullptr ? key : 0;
}

auto WgpuRhi::update_stream_image(StreamImageId id, const std::uint8_t *pixels, std::size_t stride_bytes, int x, int y,
                                  int w, int h) -> void {
    if (impl_ == nullptr || !impl_->device_ok || id == 0 || pixels == nullptr || w <= 0 || h <= 0) {
        return;
    }
    const auto it = impl_->stream_slots.find(id);
    if (it == impl_->stream_slots.end()) {
        return;
    }
    const Impl::StreamSlot &slot = it->second;
    if (x < 0 || y < 0 || x + w > slot.width || y + h > slot.height) {
        return;  // 脏矩形越界：按契约忽略（界内性由调用方保证）
    }
    impl_->flush_batch();  // 上传区可能与已录制批同区：先落地避免帧内读到半新内容
    const std::size_t stride = stride_bytes != 0 ? stride_bytes : static_cast<std::size_t>(slot.width) * 4U;
    impl_->write_tex_sub(slot.tex, x, y, w, h,
                         // NOLINTNEXTLINE(*-pro-bounds-pointer-arithmetic)
                         pixels + (stride * static_cast<std::size_t>(y)) + (static_cast<std::size_t>(x) * 4U), stride,
                         4);
}

auto WgpuRhi::release_stream_image(StreamImageId id) -> void {
    if (impl_ == nullptr || !impl_->device_ok || id == 0) {
        return;
    }
    const auto it = impl_->stream_slots.find(id);
    if (it == impl_->stream_slots.end()) {
        return;
    }
    // wgpu 纹理由已录制 bind group 引用保活：即时删除不影响待提交批（无需先 flush）。
    Impl::release_tex(&it->second.tex);
    impl_->stream_slots.erase(it);
}

auto WgpuRhi::import_native_surface(const NativeSurfaceFrame & /*frame*/) -> StreamImageId {
    AURORA_LOG_WARN("gpu-wgpu",
                    "import_native_surface: no external texture import in wgpu-native v29 C API; CPU upload fallback");
    return 0;
}
}  // namespace aurora::rhi

#endif