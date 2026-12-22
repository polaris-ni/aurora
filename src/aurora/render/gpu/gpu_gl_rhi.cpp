#include "aurora/render/rhi/gpu_gl_rhi.h"

// 本 TU 无条件编译（无开关）：全部 GL 访问经 GLFn 函数表指针，不含任何 GL 原生头。
// 公共头无条件声明 GpuGlRhi / load_gl，库恒提供符号；GlfwSurface 的 GPU 模式随 GLFW
// 后端一并接线（见 glfw_surface.cpp / AuroraBackends.cmake），GL 上下文不可用即
// valid() = false，调用方走软件回退。

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <ranges>
#include <string>
#include <unordered_map>

#include "aurora/core/log.h"
#include "aurora/render/detail/gpu_layer.h"
#include "aurora/render/effects.h"
#include "aurora/render/glyph_emit.h"
#include "aurora/render/gpu/gl_core.h"

namespace aurora::rhi {
// GL 3.3 core 常量子集（aurora::rhi::gl，见 gl_core.h）：本 TU 内以裸名直接引用，
// 函数调用则恒经 GLFn 函数表成员（fn 指针），二者命名空间互不重叠。
using namespace gl;

namespace {
// ---- GLSL 3.3 core 着色器源（顶点共享；逻辑 dp 坐标系 → NDC y 翻转） ----

// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_VERT = R"(#version 330 core
layout(location=0) in vec2 a_pos;
layout(location=1) in vec2 a_uv;
layout(location=2) in vec4 a_color;
uniform vec2 u_logical;   // 逻辑画布尺寸（dp）：NDC 映射基准
out vec2 v_pos;
out vec2 v_uv;
out vec4 v_color;
void main() {
    v_pos = a_pos;
    v_uv = a_uv;
    v_color = a_color;
    vec2 ndc = vec2(a_pos.x / u_logical.x * 2.0 - 1.0,
                    1.0 - a_pos.y / u_logical.y * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
)";

// 实心 quad（FillRect/ClearRect/DrawRect/DrawLine）+ shader 内 SDF 裁剪。
// 裁剪不用 scissor：矩形/圆角统一 SDF alpha（float 精度、与软件路径逐像素交叠语义同源）；
// 不 discard——alpha=0 经 blend 写 dst=dst，语义等价且保留 early-z 之外的路径简单性。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_SOLID = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform vec4 u_clip;      // x,y,w,h（逻辑 dp）
uniform vec3 u_clip_ctl;  // (radius, on, aa)
out vec4 o;
float sd_rbox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
void main() {
    vec4 c = v_color;
    if (u_clip_ctl.y > 0.5) {
        vec2 ctr = u_clip.xy + u_clip.zw * 0.5;
        float d = sd_rbox(v_pos - ctr, u_clip.zw * 0.5, u_clip_ctl.x);
        float cov = (u_clip_ctl.z > 0.5) ? (1.0 - smoothstep(-0.5, 0.5, d)) : step(d, 0.0);
        c.a *= cov;
    }
    o = c;
}
)";

// 圆角描边带（RoundedBorder）：外缘 d=0、内缘 d=-thickness（向内描边）、两侧 0.5px 羽化，
// 与软件 painter::draw_rounded_border 的覆盖度语义逐项对齐。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_BORDER = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform vec4 u_clip;
uniform vec3 u_clip_ctl;
uniform vec4 u_shape_box;  // cx, cy, half_w, half_h（逻辑 dp）
uniform vec2 u_border;     // (radius, thickness)
out vec4 o;
float sd_rbox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
void main() {
    vec4 c = v_color;
    if (u_clip_ctl.y > 0.5) {
        vec2 ctr = u_clip.xy + u_clip.zw * 0.5;
        float d = sd_rbox(v_pos - ctr, u_clip.zw * 0.5, u_clip_ctl.x);
        float cov = (u_clip_ctl.z > 0.5) ? (1.0 - smoothstep(-0.5, 0.5, d)) : step(d, 0.0);
        c.a *= cov;
    }
    float d = sd_rbox(v_pos - u_shape_box.xy, u_shape_box.zw, u_border.x);
    float t = u_border.y;
    float cov = smoothstep(-t - 0.5, -t + 0.5, d) * (1.0 - smoothstep(-0.5, 0.5, d));
    c.a *= cov;
    o = c;
}
)";

// 渐变（Linear/Radial）：1D LUT 纹理采样（256×1 RGBA8，内容键缓存，见 acquire_lut）。
// t 由几何参数在片元内计算：linear = dot(P-a,d)/dot(d,d)（退化方向回落首色，镜像软件
// sample_gradient 的 front 回退）；radial = |P-c|/r。1D 采样做半像素对齐（t*255+0.5)/256，
// 保证 t=0/1 精确落在端点 texel。全局 alpha 经 v_color.a 烘焙进片元，与实心管线同源。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_GRAD = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_lut;
uniform vec2 u_ga;        // linear: 起点；radial: 圆心（逻辑 dp）
uniform vec2 u_gb;        // linear: 终点；radial: 未用
uniform float u_gr;       // radial: 半径（逻辑 dp）
uniform int u_radial;
uniform vec4 u_clip;
uniform vec3 u_clip_ctl;
out vec4 o;
float sd_rbox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
void main() {
    float t;
    if (u_radial == 1) {
        t = length(v_pos - u_ga) / u_gr;
    } else {
        vec2 d = u_gb - u_ga;
        float dd = dot(d, d);
        t = (dd < 1e-6) ? 0.0 : dot(v_pos - u_ga, d) / dd;
    }
    t = clamp(t, 0.0, 1.0);
    vec4 g = texture(u_lut, vec2((t * 255.0 + 0.5) / 256.0, 0.5));
    vec4 c = vec4(g.rgb, g.a * v_color.a);
    if (u_clip_ctl.y > 0.5) {
        vec2 ctr = u_clip.xy + u_clip.zw * 0.5;
        float d = sd_rbox(v_pos - ctr, u_clip.zw * 0.5, u_clip_ctl.x);
        float cov = (u_clip_ctl.z > 0.5) ? (1.0 - smoothstep(-0.5, 0.5, d)) : step(d, 0.0);
        c.a *= cov;
    }
    o = c;
}
)";

// 图像（DrawImage）：RGBA8 直色图上传时预乘 alpha（PMA），LINEAR 双线性滤波在 PMA 空间
// 插值——与软件路径的 premultiplied 采样语义同源，避免半透明缩放边缘暗晕。片元输出按
// PMA 语义整体缩放（rgb 与 a 同乘全局 alpha × 裁剪 coverage），混合走 ONE/ONE_MINUS_SRC_ALPHA。
// u_pma = 1：直色纹理（常驻流式通道上传未预乘像素），片元内一乘做 PMA（`t.rgb *= t.a`）——
// 视频逐帧更新免全帧 CPU 预乘副本；静态图保持 u_pma = 0（上传期预乘，行为不变）。
constexpr auto AURORA_GLSL_IMAGE = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_tex;
uniform int u_pma;
uniform vec4 u_clip;
uniform vec3 u_clip_ctl;
out vec4 o;
float sd_rbox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
void main() {
    vec4 t = texture(u_tex, v_uv);
    if (u_pma == 1) {
        t.rgb *= t.a;
    }
    float cov = 1.0;
    if (u_clip_ctl.y > 0.5) {
        vec2 ctr = u_clip.xy + u_clip.zw * 0.5;
        float d = sd_rbox(v_pos - ctr, u_clip.zw * 0.5, u_clip_ctl.x);
        cov = (u_clip_ctl.z > 0.5) ? (1.0 - smoothstep(-0.5, 0.5, d)) : step(d, 0.0);
    }
    o = t * (v_color.a * cov);
}
)";

// 文本（DrawText）：灰度字形图集（R8 coverage）采样着色，coverage 进入 alpha（颜色不变，
// 再乘全局 alpha × 裁剪 coverage），混合走直色 src-over——与软件 blend_subpixel_span 的
// 灰度路径同源。字形位图按物理像素 1:1 对齐（原点与行基线均 snap 整数物理像素，同软件
// 路径），采样点恒落 texel 中心，NEAREST 即逐位精确。LCD 子像素在 GPU 路径降级灰度
// （发射桥强制 Supersample，设计容差决策），故无 RGB 分量分支。
constexpr auto AURORA_GLSL_TEXT = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_atlas;
uniform vec4 u_clip;
uniform vec3 u_clip_ctl;
out vec4 o;
float sd_rbox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
void main() {
    float cov = texture(u_atlas, v_uv).r;
    vec4 c = vec4(v_color.rgb, v_color.a * cov);
    if (u_clip_ctl.y > 0.5) {
        vec2 ctr = u_clip.xy + u_clip.zw * 0.5;
        float d = sd_rbox(v_pos - ctr, u_clip.zw * 0.5, u_clip_ctl.x);
        float clip_cov = (u_clip_ctl.z > 0.5) ? (1.0 - smoothstep(-0.5, 0.5, d)) : step(d, 0.0);
        c.a *= clip_cov;
    }
    o = c;
}
)";

// 彩色字形（TextColor）：RGBA8 字形图集，上传字节为原始 BGRA 顺序（零重排），片元
// `.bgra` swizzle 还原为 RGBA；预乘源色不乘文字色，仅按 v_color.a（全局/图层 alpha）与
// 裁剪 coverage 同比例缩放 rgb/a，混合走 PMA（ONE / ONE_MINUS_SRC_ALPHA）。
constexpr auto AURORA_GLSL_TEXT_COLOR = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_atlas;
uniform vec4 u_clip;
uniform vec3 u_clip_ctl;
out vec4 o;
float sd_rbox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
void main() {
    vec4 tex = texture(u_atlas, v_uv).bgra;
    float f = v_color.a;
    if (u_clip_ctl.y > 0.5) {
        vec2 ctr = u_clip.xy + u_clip.zw * 0.5;
        float d = sd_rbox(v_pos - ctr, u_clip.zw * 0.5, u_clip_ctl.x);
        f *= (u_clip_ctl.z > 0.5) ? (1.0 - smoothstep(-0.5, 0.5, d)) : step(d, 0.0);
    }
    o = vec4(tex.rgb * f, tex.a * f);
}
)";

// 阴影（Shadow）：矩形外部的欧氏距离线性衰减。软件 draw_shadow 的衰减因子为
// alpha = max(0, 1 - dist / blur_px)，其中 dist = 到阴影矩形（偏移后）的欧氏距离
// （外部；内部恒 1 由 fill_rect 快路径承担）。片元内 length(max(q, 0)) 与软件逐像素
// 的 sqrt(dx²+dy²) 逐项同构（内部 = 0 → 因子 1 = fill），blur 半径逻辑/物理换算后
// scale 相消，直接用逻辑 dp 计算。硬阴影（blur ≤ 0）不走本管线，翻译期退化为实心 quad。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_SHADOW = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform vec4 u_box;       // 阴影矩形 cx, cy, half_w, half_h（逻辑 dp）
uniform float u_blur;     // 模糊半径（逻辑 dp，> 0）
uniform vec4 u_clip;
uniform vec3 u_clip_ctl;
out vec4 o;
float sd_rbox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
void main() {
    vec4 c = v_color;
    if (u_clip_ctl.y > 0.5) {
        vec2 ctr = u_clip.xy + u_clip.zw * 0.5;
        float d = sd_rbox(v_pos - ctr, u_clip.zw * 0.5, u_clip_ctl.x);
        float cov = (u_clip_ctl.z > 0.5) ? (1.0 - smoothstep(-0.5, 0.5, d)) : step(d, 0.0);
        c.a *= cov;
    }
    vec2 q = abs(v_pos - u_box.xy) - u_box.zw;
    float dist = length(max(q, vec2(0.0)));
    c.a *= max(0.0, 1.0 - dist / u_blur);
    o = c;
}
)";

// 形状阴影（ShadowSDF）：圆角盒 SDF + spread/内阴影/模糊衰减，与软件
// `Painter::draw_shadow` 同构。外阴影：d > 0 线性衰减、d ≤ 0 走圆角填充 AA
// `saturate(0.5 − d)`；内阴影：仅 d < 0 生效并随深度变淡；blur ≤ 0 退化为纯圆角填充。
// 距离按设备像素计算（v_pos × u_scale），与软件物理像素口径一致；spread 已在 CPU 侧烘进盒尺寸。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_SHADOW_SDF = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform vec4 u_shape;   // cx, cy, half_w, half_h（设备像素）
uniform vec4 u_sdf;     // (radius, blur, inner, _)（半径/模糊为设备像素）
uniform float u_scale;  // 设备像素 / 逻辑 dp
uniform vec4 u_clip;
uniform vec3 u_clip_ctl;
out vec4 o;
float sd_rbox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
void main() {
    vec4 c = v_color;
    if (u_clip_ctl.y > 0.5) {
        vec2 ctr = u_clip.xy + u_clip.zw * 0.5;
        float dc = sd_rbox(v_pos - ctr, u_clip.zw * 0.5, u_clip_ctl.x);
        float cc = (u_clip_ctl.z > 0.5) ? (1.0 - smoothstep(-0.5, 0.5, dc)) : step(dc, 0.0);
        c.a *= cc;
    }
    float d = sd_rbox((v_pos * u_scale) - u_shape.xy, u_shape.zw, u_sdf.x);
    float cov = 0.0;
    if (u_sdf.z > 0.5) {
        cov = (d < 0.0) ? clamp(1.0 + d / max(u_sdf.y, 1e-6), 0.0, 1.0) : 0.0;
    } else if (u_sdf.y <= 0.0) {
        cov = clamp(0.5 - d, 0.0, 1.0);
    } else {
        cov = (d > 0.0) ? clamp(1.0 - d / u_sdf.y, 0.0, 1.0) : clamp(0.5 - d, 0.0, 1.0);
    }
    c.a *= cov;
    o = c;
}
)";

// 渐变描边（BorderGradient）：环带覆盖同 Border（外缘 d=0、内缘 d=−t、两侧线性羽化），
// 源色按 angle_deg 投影轴取自 LUT（与软件 sample_gradient 的半像素对齐同式）。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_BORDER_GRAD = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_lut;
uniform vec4 u_shape_box;  // cx, cy, half_w, half_h（设备像素）
uniform vec4 u_bg;         // (radius, thickness, axis_x, axis_y)（半径/线宽为设备像素）
uniform vec4 u_gaxis;      // (center_x, center_y, inv_extent, _)
uniform float u_scale;
uniform vec4 u_clip;
uniform vec3 u_clip_ctl;
out vec4 o;
float sd_rbox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
void main() {
    vec2 p = v_pos * u_scale;
    float clip_cov = 1.0;
    if (u_clip_ctl.y > 0.5) {
        vec2 ctr = u_clip.xy + u_clip.zw * 0.5;
        float dc = sd_rbox(v_pos - ctr, u_clip.zw * 0.5, u_clip_ctl.x);
        clip_cov = (u_clip_ctl.z > 0.5) ? (1.0 - smoothstep(-0.5, 0.5, dc)) : step(dc, 0.0);
    }
    float d = sd_rbox(p - u_shape_box.xy, u_shape_box.zw, u_bg.x);
    float t = u_bg.y;
    float cov = clamp((t * 0.5) + 0.5 - abs(d + (t * 0.5)), 0.0, 1.0);
    float proj = dot(p - u_gaxis.xy, u_bg.zw);
    float g = clamp(0.5 + (proj * u_gaxis.z), 0.0, 1.0);
    vec4 gc = texture(u_lut, vec2((g * 255.0 + 0.5) / 256.0, 0.5));
    o = vec4(gc.rgb, gc.a * cov * v_color.a * clip_cov);
}
)";

// 椭圆（Ellipse / EllipseStroke）：归一化半径近似 SDF，覆盖度 `saturate(0.5 − d)`；
// 描边取以周线为心、宽 t 的环带 `saturate(t/2 + 0.5 − |d|)`（与软件 detail::sd_ellipse 同式）。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_ELLIPSE = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform vec4 u_ellipse;  // cx, cy, rx, ry（设备像素）
uniform float u_stroke;  // 环带宽度（设备像素；<= 0 = 填充）
uniform float u_scale;
uniform vec4 u_clip;
uniform vec3 u_clip_ctl;
out vec4 o;
float sd_rbox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
float sd_ellipse(vec2 p, vec2 c, vec2 r) {
    vec2 n = (p - c) / r;
    return (length(n) - 1.0) * min(r.x, r.y);
}
void main() {
    vec2 p = v_pos * u_scale;
    float d = sd_ellipse(p, u_ellipse.xy, u_ellipse.zw);
    float cov = (u_stroke > 0.0) ? clamp((u_stroke * 0.5) + 0.5 - abs(d), 0.0, 1.0)
                                : clamp(0.5 - d, 0.0, 1.0);
    vec4 c = v_color;
    if (u_clip_ctl.y > 0.5) {
        vec2 ctr = u_clip.xy + u_clip.zw * 0.5;
        float dc = sd_rbox(v_pos - ctr, u_clip.zw * 0.5, u_clip_ctl.x);
        float cc = (u_clip_ctl.z > 0.5) ? (1.0 - smoothstep(-0.5, 0.5, dc)) : step(dc, 0.0);
        c.a *= cc;
    }
    c.a *= cov;
    o = c;
}
)";

// 区域模糊（BlurRegion）：两遍分离 box blur（水平 → 垂直），FBO ping-pong。采样与软件
// blur_region_scalar 逐项同构：n = 2r+1 恒权、tap 索引钳制在区域内（毛玻璃不漏采区外）、
// 整数和除 n 截断。texel 值经 unorm 往返需先 ×255 取整还原成整数域再做整数平均（截断
// floor），写回时 /255 由 GL unorm 转换逐字节精确复原。区域坐标全部为设备像素。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_BLUR = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_src;
uniform vec2 u_origin;    // 区域原点（设备像素）
uniform vec2 u_size;      // 区域尺寸（设备像素）
uniform vec2 u_canvas;    // 画布尺寸（设备像素）
uniform float u_scale;    // 设备像素 / 逻辑 dp
uniform int u_radius;     // box 半径（设备像素，≥ 1）
uniform int u_dir;        // 0 = 水平 / 1 = 垂直
out vec4 o;
void main() {
    vec2 ipx = floor(v_pos * u_scale) - u_origin;  // 区域内像素索引
    vec2 cl = clamp(ipx, vec2(0.0), u_size - vec2(1.0));
    vec4 acc = vec4(0.0);
    for (int k = -u_radius; k <= u_radius; ++k) {
        vec2 t = cl;
        if (u_dir == 0) {
            t.x = clamp(ipx.x + float(k), 0.0, u_size.x - 1.0);
        } else {
            t.y = clamp(ipx.y + float(k), 0.0, u_size.y - 1.0);
        }
        acc += floor(texture(u_src, (u_origin + t + vec2(0.5)) / u_canvas) * 255.0 + 0.5);
    }
    o = floor(acc / float(2 * u_radius + 1)) / 255.0;
}
)";

// 区域混合（BlendRegion）：把已绘内容与 tint 按 BlendMode 逐像素回写（CSS mix-blend-mode
// 子集）。软件 blend_region 全程整数运算（乘除 255 截断、强度回插向零截断），GPU 在浮点域
// 近似（归一化乘法 / mix），逐通道偏差 ≤ 1 LSB——设计容差内。alpha 通道不参与（软件只写 RGB）。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_BLEND = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_src;
uniform int u_mode;       // BlendMode 枚举值
uniform vec3 u_tint;      // tint（归一化）
uniform float u_strength; // 强度 [0,1]
out vec4 o;
void main() {
    vec4 s4 = floor(texture(u_src, v_uv) * 255.0 + 0.5);
    vec3 s = s4.rgb / 255.0;
    vec3 t = u_tint;
    vec3 r;
    if (u_mode == 0) {
        r = t;
    } else if (u_mode == 1) {
        r = s * t;
    } else if (u_mode == 2) {
        r = 1.0 - (1.0 - s) * (1.0 - t);
    } else if (u_mode == 3) {
        r = mix(2.0 * s * t, 1.0 - 2.0 * (1.0 - s) * (1.0 - t), step(vec3(0.5), s));
    } else if (u_mode == 4) {
        r = min(s, t);
    } else if (u_mode == 5) {
        r = max(s, t);
    } else if (u_mode == 6) {
        r = abs(s - t);
    } else if (u_mode == 7) {
        r = s + t - 2.0 * s * t;
    } else {
        r = s;
    }
    vec3 outc = clamp(s + u_strength * (r - s), 0.0, 1.0);
    o = vec4(outc, s4.a / 255.0);
}
)";

// 区域遮罩（MaskRegion）：把区域像素 RGB 乘以渐变因子（LinearFade/LinearRise/RadialFade），
// 与软件 mask_region 同构：因子基于区域内像素索引（整数域），radial 中心/最大半径按区域
// 设备像素尺寸计算，factor = 1 - strength*(1-base)，alpha 通道不变。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_MASK = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_src;
uniform int u_kind;       // ShaderMaskKind 枚举值
uniform float u_strength; // 强度 [0,1]
uniform vec2 u_origin;    // 区域原点（设备像素）
uniform vec2 u_size;      // 区域尺寸（设备像素）
uniform float u_scale;    // 设备像素 / 逻辑 dp
out vec4 o;
void main() {
    vec2 ipx = floor(v_pos * u_scale) - u_origin;
    float base = 1.0;
    if (u_kind == 0) {
        base = 1.0 - ipx.y / u_size.y;
    } else if (u_kind == 1) {
        base = ipx.y / u_size.y;
    } else if (u_kind == 2) {
        vec2 c = u_size * 0.5;
        base = 1.0 - length(ipx - c) / (length(c) + 0.001);
    }
    base = clamp(base, 0.0, 1.0);
    float factor = 1.0 - u_strength * (1.0 - base);
    vec4 s4 = floor(texture(u_src, v_uv) * 255.0 + 0.5);
    vec3 rgb = clamp(floor(s4.rgb / 255.0 * factor * 255.0), 0.0, 255.0);
    o = vec4(rgb / 255.0, s4.a / 255.0);
}
)";

// 颜色矩阵（ColorMatrix）：与软件 `color_matrix_region` / `detail::apply_color_matrix` 逐项
// 同构——输入归一化 sRGB 通道做 4x5 乘加、clamp [0,1]、+0.5 截断量化回 8bit；强度 < 1 时按
// `p + trunc(s × (n − p))` 向零截断插值（同 C++ `static_cast<int>`）。恒等阵与 strength ≤ 0
// 在命令分支早退，不进入本程序。单 pass：resolve 采样 → 回写画布/层。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_COLOR_MATRIX = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_src;
uniform vec2 u_canvas;    // 源纹理设备像素尺寸（uv 归一化基准）
uniform vec4 u_r0;        // R 行：输入 R/G/B/A 系数
uniform vec4 u_r1;        // G 行
uniform vec4 u_r2;        // B 行
uniform vec4 u_r3;        // A 行
uniform vec4 u_boff;      // 四行偏移 m[4] / m[9] / m[14] / m[19]
uniform float u_strength; // 生效强度 [0,1]
out vec4 o;
void main() {
    // 按帧缓冲坐标取源纹素：GL 纹理行 0 与帧缓冲行 0 同在底部，gl_FragCoord 与之一致，
    // 免掉逻辑坐标 v 的上下翻转；输出写回同一位置，区域逐像素 1:1。
    vec4 s4 = floor(texture(u_src, (floor(gl_FragCoord.xy) + vec2(0.5)) / u_canvas) * 255.0 + 0.5);
    vec4 s = s4 / 255.0;
    vec4 n = clamp(vec4(dot(u_r0, s), dot(u_r1, s), dot(u_r2, s), dot(u_r3, s)) + u_boff, 0.0, 1.0);
    vec4 n4 = floor(n * 255.0 + 0.5);
    vec4 outp = (u_strength >= 1.0) ? n4 : (s4 + trunc(u_strength * (n4 - s4)));
    o = outp / 255.0;
}
)";

// 噪声（Noise）：与软件 `detail::noise_byte` / `detail::blend_channel` 逐位同构——32 位
// murmur3 形态混淆（uint 乘法按 2^32 回绕）、胞元坐标按绝对物理像素 ÷ 胞元边长取整，故
// 图案不随脏区收缩位移；混合走整数截断除法，强度插值与颜色矩阵同式（向零截断）。alpha 不参与。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_NOISE = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_src;
uniform vec2 u_canvas;      // 源纹理设备像素尺寸
uniform float u_intensity;  // 生效强度 [0,1]
uniform float u_inv_cell;   // 1 / 胞元边长（设备像素）
uniform float u_seed;       // 确定性种子（整数值，float 承载）
uniform int u_mode;         // BlendMode 枚举值
out vec4 o;
uint mix_u32(uint x) {
    x += 0x9E3779B9u;
    x = (x ^ (x >> 16u)) * 0x21F0AAADu;
    x = (x ^ (x >> 15u)) * 0x735A2D97u;
    return x ^ (x >> 15u);
}
int blend_ch(int mode, int tint, int dst) {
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
        return dst < 128 ? 2 * dst * tint / 255 : 255 - (2 * (255 - dst) * (255 - tint) / 255);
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
void main() {
    vec2 fpx = floor(gl_FragCoord.xy);                 // 帧缓冲像素：取源纹素（纹理行与帧缓冲同序）
    vec2 lpx = vec2(fpx.x, u_canvas.y - 1.0 - fpx.y);  // 逻辑像素（y 向下）：噪声胞元坐标，与软件同系
    vec4 s4 = floor(texture(u_src, (fpx + vec2(0.5)) / u_canvas) * 255.0 + 0.5);
    int cx = int(floor(lpx.x * u_inv_cell));
    int cy = int(floor(lpx.y * u_inv_cell));
    uint h = mix_u32(uint(u_seed) ^ (uint(cx) * 0x27D4EB2Fu + uint(cy) * 0x165667B1u));
    int grain = int(h >> 24u);
    int r = int(s4.r);
    int g = int(s4.g);
    int b = int(s4.b);
    int nr = blend_ch(u_mode, grain, r);
    int ng = blend_ch(u_mode, grain, g);
    int nb = blend_ch(u_mode, grain, b);
    vec3 rgb;
    if (u_intensity >= 1.0) {
        rgb = vec3(float(nr), float(ng), float(nb));
    } else {
        rgb = vec3(float(r + int(u_intensity * float(nr - r))), float(g + int(u_intensity * float(ng - g))),
                   float(b + int(u_intensity * float(nb - b))));
    }
    o = vec4(rgb, s4.a) / 255.0;
}
)";

// 背景滤镜水平遍（BackdropFilter）：在 `AURORA_GLSL_BLUR` 的整数域恒权 box 之上加
// 形状掩码——形状覆盖度为 0 的 tap 按「效果前已清成透明」计入（镜像软件模糊前的清屏）。
// 区域坐标一律取 `gl_FragCoord`（GL 窗口自底向上），形状判定换算回自顶向下行号；
// 这样两遍模糊与回读合成都无需再做 y 翻转。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_BACKDROP_H = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_src;
uniform vec2 u_origin;     // 区域原点（GL 窗口坐标，自底向上）
uniform vec2 u_size;       // 区域尺寸（设备像素）
uniform vec2 u_canvas;     // 源纹理尺寸（uv 归一化基准）
uniform float u_target_h;  // 逻辑目标高度（top-down 行号换算）
uniform int u_radius;      // box 半径（设备像素，≥ 1）
uniform vec4 u_shape;      // 形状盒 cx, cy, half_w, half_h（设备像素，top-down）
uniform float u_shape_rad; // 圆角半径（设备像素）
uniform int u_shaped;      // 1 = 形状内生效
out vec4 o;
float sd_rbox(vec2 p, vec2 c, vec2 half_sz, float r) {
    vec2 q = abs(p - c) - half_sz + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
float shape_cov(vec2 top) {
    float r = min(u_shape_rad, min(u_shape.z, u_shape.w));
    return clamp(0.5 - sd_rbox(top, u_shape.xy, u_shape.zw, r), 0.0, 1.0);
}
void main() {
    vec2 gp = floor(gl_FragCoord.xy);
    vec2 ipx = gp - u_origin;
    vec2 cl = clamp(ipx, vec2(0.0), u_size - vec2(1.0));
    vec4 acc = vec4(0.0);
    for (int k = -u_radius; k <= u_radius; ++k) {
        vec2 t = cl;
        t.x = clamp(ipx.x + float(k), 0.0, u_size.x - 1.0);
        vec2 ap = u_origin + t;
        vec4 s = floor(texture(u_src, (ap + vec2(0.5)) / u_canvas) * 255.0 + 0.5);
        if (u_shaped == 1 && shape_cov(vec2(ap.x, u_target_h - 1.0 - ap.y)) <= 0.0) {
            s = vec4(0.0);
        }
        acc += s;
    }
    o = floor(acc / float(2 * u_radius + 1)) / 255.0;
}
)";

// 背景滤镜合成遍（BackdropFilter）：垂直 box blur（可选）+ 形状外快照还原 + 颜色矩阵
// 调整 + 染色，逐项镜像 `Painter::backdrop_filter_region` 的三段合成与量化口径。
// 形状外写回快照原值（等价于不写）；形状边界按覆盖度与快照插值后折算调整/染色强度。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_BACKDROP = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_src;         // 水平模糊结果（无模糊时即原图）
uniform sampler2D u_snap;        // 效果前快照（原图）
uniform vec2 u_origin;
uniform vec2 u_size;
uniform vec2 u_canvas;           // 模糊源纹理尺寸
uniform vec2 u_snap_canvas;      // 快照纹理尺寸
uniform float u_target_h;
uniform int u_radius;            // 0 = 不模糊
uniform int u_snap_on;           // 1 = 形状档需要快照还原
uniform vec4 u_shape;
uniform float u_shape_rad;
uniform int u_shaped;
uniform vec4 u_r0;
uniform vec4 u_r1;
uniform vec4 u_r2;
uniform vec4 u_r3;
uniform vec4 u_boff;
uniform int u_adj_on;
uniform vec3 u_tint;             // 染色 RGB（0..255）
uniform int u_tint_mode;
uniform float u_tint_strength;
uniform int u_tint_on;
out vec4 o;
float sd_rbox(vec2 p, vec2 c, vec2 half_sz, float r) {
    vec2 q = abs(p - c) - half_sz + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
float shape_cov(vec2 top) {
    float r = min(u_shape_rad, min(u_shape.z, u_shape.w));
    return clamp(0.5 - sd_rbox(top, u_shape.xy, u_shape.zw, r), 0.0, 1.0);
}
int blend_ch(int mode, int tint, int dst) {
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
        return dst < 128 ? 2 * dst * tint / 255 : 255 - (2 * (255 - dst) * (255 - tint) / 255);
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
void main() {
    vec2 gp = floor(gl_FragCoord.xy);
    vec2 ipx = gp - u_origin;
    vec4 s4 = floor(texture(u_snap, (gp + vec2(0.5)) / u_snap_canvas) * 255.0 + 0.5);
    vec4 b4;
    if (u_radius > 0) {
        vec2 cl = clamp(ipx, vec2(0.0), u_size - vec2(1.0));
        vec4 acc = vec4(0.0);
        for (int k = -u_radius; k <= u_radius; ++k) {
            vec2 t = cl;
            t.y = clamp(ipx.y + float(k), 0.0, u_size.y - 1.0);
            vec2 ap = u_origin + t;
            vec4 v = floor(texture(u_src, (ap + vec2(0.5)) / u_canvas) * 255.0 + 0.5);
            if (u_shaped == 1 && shape_cov(vec2(ap.x, u_target_h - 1.0 - ap.y)) <= 0.0) {
                v = vec4(0.0);
            }
            acc += v;
        }
        b4 = floor(acc / float(2 * u_radius + 1));
    } else {
        b4 = floor(texture(u_src, (gp + vec2(0.5)) / u_canvas) * 255.0 + 0.5);
    }
    float cov = 1.0;
    if (u_shaped == 1) {
        cov = shape_cov(vec2(gp.x, u_target_h - 1.0 - gp.y));
        if (cov <= 0.0) {
            o = s4 / 255.0;
            return;
        }
    }
    vec4 p = b4;
    if (u_snap_on == 1 && cov < 1.0) {
        p = floor(s4 + trunc(cov * (b4 - s4)));
    }
    if (u_adj_on == 1) {
        vec4 sf = p / 255.0;
        vec4 n = clamp(vec4(dot(u_r0, sf), dot(u_r1, sf), dot(u_r2, sf), dot(u_r3, sf)) + u_boff, 0.0, 1.0);
        vec4 n4 = floor(n * 255.0 + 0.5);
        p = (cov >= 1.0) ? n4 : floor(p + trunc(cov * (n4 - p)));
    }
    if (u_tint_on == 1) {
        float ts = u_tint_strength * cov;
        int sr = int(p.x);
        int sg = int(p.y);
        int sb = int(p.z);
        int br = blend_ch(u_tint_mode, int(u_tint.x), sr);
        int bg = blend_ch(u_tint_mode, int(u_tint.y), sg);
        int bb = blend_ch(u_tint_mode, int(u_tint.z), sb);
        if (ts >= 1.0) {
            p = vec4(float(br), float(bg), float(bb), p.w);
        } else {
            p = vec4(floor(p.x + trunc(ts * float(br - sr))), floor(p.y + trunc(ts * float(bg - sg))),
                     floor(p.z + trunc(ts * float(bb - sb))), p.w);
        }
    }
    o = p / 255.0;
}
)";

// 折射（Refraction）：与软件 `Painter::refract_region` + `detail::sample_bilinear` 逐项同构——
// 按形状覆盖度只对形状内像素做朝盒心的双线性重采样，位移强度沿「到边界内侧深度」线性衰减，
// 色散档 R/B 沿位移方向各多走一档。源坐标为裁剪后区域左上原点的 top-down 设备像素；GL 纹理
// 行 0 在底部，故取纹素时把 top-down 行翻回 `u_canvas.y - 1 - c.y`。逐位量化口径同软件：
// 采样四邻 +0.5 截断回整数域，合成 `p + trunc(cov × (s − p))`，形状外/盒心/位移归零写回快照。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_GLSL_REFRACT = R"(#version 330 core
in vec2 v_pos;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_src;
uniform vec2 u_region;     // 裁剪后区域左上（top-down 设备像素）
uniform vec2 u_size;       // 区域尺寸（设备像素）
uniform vec2 u_canvas;     // 源纹理尺寸（设备像素）
uniform float u_target_h;  // 目标高度（top-down 行号换算）
uniform vec4 u_shape;      // 形状盒 cx, cy, half_w, half_h（top-down 设备像素）
uniform float u_rad;       // 圆角半径（设备像素）
uniform int u_respect;     // 1 = 形状内生效
uniform float u_strength;  // 位移强度（设备像素）
uniform float u_edge;      // 位移带宽（设备像素，> 0）
uniform float u_chroma;    // 色散位移（设备像素）
out vec4 o;
float sd_rbox(vec2 p, vec2 c, vec2 half_sz, float rad) {
    float r = min(rad, min(half_sz.x, half_sz.y));
    vec2 q = abs(p - c) - half_sz + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}
vec4 refr_fetch(vec2 c) {
    // top-down 设备像素 → GL 纹理纹素（行 0 在底部）。
    vec2 t = vec2(c.x + 0.5, u_canvas.y - 1.0 - c.y + 0.5);
    return floor(texture(u_src, t / u_canvas) * 255.0 + 0.5);
}
vec4 refr_bilinear(vec2 s) {
    // 与软件 sample_bilinear 同式：区域局部坐标钳到 [0, w-1]/[0, h-1]，四邻权重 +0.5 截断。
    float max_x = u_size.x - 1.0;
    float max_y = u_size.y - 1.0;
    vec2 cl = clamp(s, vec2(0.0), vec2(max_x, max_y));
    vec2 lo = floor(cl);
    vec2 hi = min(lo + vec2(1.0), vec2(max_x, max_y));
    float tx = cl.x - lo.x;
    float ty = cl.y - lo.y;
    vec4 tl = refr_fetch(u_region + vec2(lo.x, lo.y));
    vec4 tr = refr_fetch(u_region + vec2(hi.x, lo.y));
    vec4 ll = refr_fetch(u_region + vec2(lo.x, hi.y));
    vec4 lr = refr_fetch(u_region + vec2(hi.x, hi.y));
    vec4 top = tl + tx * (tr - tl);
    vec4 bot = ll + tx * (lr - ll);
    return floor(top + ty * (bot - top) + 0.5);
}
float refr_mix1(float p, float s, float cov) {
    return clamp(p + trunc(cov * (s - p)), 0.0, 255.0);
}
void main() {
    float row = u_target_h - 1.0 - floor(gl_FragCoord.y);
    vec2 gp = vec2(floor(gl_FragCoord.x), row);  // 绝对 top-down 设备像素
    vec4 s4 = refr_fetch(gp);                    // 效果前快照原值
    vec2 lp = gp - u_region;                     // 区域局部坐标
    float cov = 1.0;
    if (u_respect == 1) {
        cov = clamp(0.5 - sd_rbox(gp, u_shape.xy, u_shape.zw, u_rad), 0.0, 1.0);
        if (cov <= 0.0) {
            o = s4 / 255.0;
            return;
        }
    }
    vec2 d = u_shape.xy - gp;
    float len = length(d);
    if (len <= 0.0) {
        o = s4 / 255.0;
        return;
    }
    vec2 u = d / len;
    float depth = max(0.0, -sd_rbox(gp, u_shape.xy, u_shape.zw, u_rad));
    float mag = u_strength * (1.0 - min(depth, u_edge) / u_edge);
    if (mag <= 0.0) {
        o = s4 / 255.0;
        return;
    }
    vec2 base = lp + u * mag;
    if (u_chroma == 0.0) {
        vec4 smp = refr_bilinear(base);
        o = vec4(refr_mix1(s4.x, smp.x, cov), refr_mix1(s4.y, smp.y, cov), refr_mix1(s4.z, smp.z, cov),
                 refr_mix1(s4.w, smp.w, cov)) / 255.0;
        return;
    }
    // 色散：R 沿位移方向多走一档、B 少走一档（G/A 保持主位移），同软件按通道分别采样。
    vec4 sr = refr_bilinear(base + u * u_chroma);
    vec4 sg = refr_bilinear(base);
    vec4 sb = refr_bilinear(base - u * u_chroma);
    o = vec4(refr_mix1(s4.x, sr.x, cov), refr_mix1(s4.y, sg.y, cov), refr_mix1(s4.z, sb.z, cov),
             refr_mix1(s4.w, sg.w, cov)) / 255.0;
}
)";

// ---- 顶点布局：20 字节（pos2f + uv2f + color4ub 归一化）----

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

// 常量：MSAA 采样数（GL 3.3 core 保证 GL_MAX_SAMPLES ≥ 4）
constexpr int AURORA_MSAA_SAMPLES = 4;

// ---- 编译/链接辅助 ----

// GL 状态/错误码的 8 位十六进制诊断串（info log 为空的驱动上提供最低限度可定位信息）。
auto hex_u32(std::uint32_t v) -> std::string {
    std::string s(8, '0');
    for (int i = 7; i >= 0; --i) {
        constexpr auto digits = "0123456789abcdef";
        // 固定 8 字符十六进制缓冲，下标由循环变量限定在 [0,7]；格式化热路径不宜引入 .at()
        // NOLINTNEXTLINE(*-bounds-constant-array-index, *-bounds-pointer-arithmetic)
        s[static_cast<std::size_t>(i)] = digits[v & 0xFU];
        v >>= 4U;
    }
    return s;
}

auto compile_shader(const GLFn &gl, GLenum_ type, const char *src, std::string &err) -> GLuint_ {
    const GLuint_ sh = gl.create_shader(type);
    gl.shader_source(sh, 1, &src, nullptr);
    gl.compile_shader(sh);
    GLint_ ok = 0;
    gl.get_shader_iv(sh, COMPILE_STATUS, &ok);
    if (ok == 0) {
        char log[512] = {};
        GLsizei_ len = 0;
        gl.get_shader_info_log(sh, static_cast<GLsizei_>(sizeof(log)), &len, log);
        err = std::string(log, static_cast<std::size_t>(len > 0 ? len : 0));
        if (err.empty()) {
            // 部分驱动失败时 info log 为空：附加 GL 错误码辅助定位（编译期无上下文错误也明确）。
            err = "compile failed, GL error 0x" + hex_u32(gl.get_error()) + ", type 0x" + hex_u32(type);
        }
        gl.delete_shader(sh);
        return 0;
    }
    return sh;
}

// 以预编译顶点着色器链接程序（九条管线共享同一 vs，编译一次省 8 次 compile）；
// 片元着色器逐条编译，链接后即删。失败返回 0 并回填 err。
auto link_program_with(const GLFn &gl, GLuint_ vs, const char *frag_src, std::string &err) -> GLuint_ {
    const GLuint_ fs = compile_shader(gl, FRAGMENT_SHADER, frag_src, err);
    if (fs == 0) {
        return 0;
    }
    const GLuint_ prog = gl.create_program();
    gl.attach_shader(prog, vs);
    gl.attach_shader(prog, fs);
    gl.link_program(prog);
    gl.delete_shader(fs);
    GLint_ ok = 0;
    gl.get_program_iv(prog, LINK_STATUS, &ok);
    if (ok == 0) {
        char log[512] = {};
        GLsizei_ len = 0;
        gl.get_program_info_log(prog, static_cast<GLsizei_>(sizeof(log)), &len, log);
        err = std::string(log, static_cast<std::size_t>(len > 0 ? len : 0));
        if (err.empty()) {
            err = "link failed, GL error 0x" + hex_u32(gl.get_error());
        }
        gl.delete_program(prog);
        return 0;
    }
    return prog;
}

// 软件端 sample_gradient（painter.cpp）的逐位镜像，仅供 LUT 生成期采样：texel j 以
// t = j/255 取值，保证 GPU 端 1D 采样与软件路径的插值语义精确一致——含 t<=0 取首色、
// t>=1 取尾色、无区间命中回落尾色（stops 不从 0 起 / 不到 1 止的边界怪癖）等全部行为。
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
    // colors/stops 长度可能不一致（反序列化 / 用户直传），索引上界取较小者，避免越界读。
    const std::size_t n = std::min(colors.size(), stops.size());
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (t >= stops[i] && t <= stops[i + 1]) {
            const float range = stops[i + 1] - stops[i];
            const float frac = (range > 0.0F) ? (t - stops[i]) / range : 0.0F;
            const Color &a = colors[i];
            const Color &b = colors[i + 1];
            // 显式在各分量上做 float 转换：uint8_t/int 直接参与 float 运算会触发
            // bugprone-narrowing-conversions（int → float 可能丢精度）。
            return Color{
                static_cast<std::uint8_t>(static_cast<float>(a.r) + (static_cast<float>(b.r - a.r) * frac)),
                static_cast<std::uint8_t>(static_cast<float>(a.g) + (static_cast<float>(b.g - a.g) * frac)),
                static_cast<std::uint8_t>(static_cast<float>(a.b) + (static_cast<float>(b.b - a.b) * frac)),
                static_cast<std::uint8_t>(static_cast<float>(a.a) + (static_cast<float>(b.a - a.a) * frac)),
            };
        }
    }
    return colors.back();
}

// 渐变 LUT 尺寸：256 texel 覆盖 t∈[0,1]，半像素对齐采样下端点精确落在 texel 0/255。
constexpr int AURORA_LUT_WIDTH = 256;
// LUT 缓存容量上限：超出即整体清空重建（每帧渐变种类少量，抖动概率可忽略）。
constexpr std::size_t AURORA_LUT_CACHE_CAP = 64;
// 图像纹理缓存容量上限（与 LUT 同策略：溢出清空重建）。
constexpr std::size_t AURORA_IMAGE_CACHE_CAP = 64;
// 字形图集多页策略：常规页固定边长（R8，1 MB/页），满页开新页；页数达上限后淘汰
// 最久未用页（槽位清空重排、纹理对象复用）。替代旧「单页倍增至 2048 封顶后整页失效」，
// 消除 CJK 多字号/多字重场景页满即全量字形重传的抖动悬崖。超大字形（任一维超常规页）
// 开 AURORA_GLYPH_PAGE_MAX 以内的专用页；仍放不下则放弃该字形（同旧契约）。
constexpr int AURORA_GLYPH_PAGE = 1024;
constexpr int AURORA_GLYPH_PAGE_MAX = 2048;
constexpr std::size_t AURORA_GLYPH_PAGE_CAP = 8;  // 灰度页池上限（8 × 1 MB）
// 彩色图集总内存预算（RGBA8 页 4 MB/常规页、16 MB/2048 超大页；超预算即 LRU 淘汰）。
constexpr std::size_t AURORA_GLYPH_COLOR_BUDGET = 16U * 1024U * 1024U;
}  // namespace

// ---- GLFn：装载与完整性 ----

auto GLFn::complete() const -> bool {
    return create_shader != nullptr && shader_source != nullptr && compile_shader != nullptr &&
           get_shader_iv != nullptr && get_shader_info_log != nullptr && delete_shader != nullptr &&
           create_program != nullptr && attach_shader != nullptr && link_program != nullptr &&
           get_program_iv != nullptr && get_program_info_log != nullptr && delete_program != nullptr &&
           use_program != nullptr && get_uniform_location != nullptr && uniform1i != nullptr && uniform1f != nullptr &&
           uniform2f != nullptr && uniform3f != nullptr && uniform4f != nullptr && gen_vertex_arrays != nullptr &&
           delete_vertex_arrays != nullptr && bind_vertex_array != nullptr && gen_buffers != nullptr &&
           delete_buffers != nullptr && bind_buffer != nullptr && buffer_data != nullptr &&
           enable_vertex_attrib_array != nullptr && vertex_attrib_pointer != nullptr && gen_textures != nullptr &&
           delete_textures != nullptr && bind_texture != nullptr && active_texture != nullptr &&
           tex_image_2d != nullptr && tex_sub_image_2d != nullptr && tex_parameter_i != nullptr &&
           pixel_store_i != nullptr && viewport != nullptr && clear_color != nullptr && clear != nullptr &&
           enable != nullptr && disable != nullptr && scissor != nullptr && blend_func_separate != nullptr &&
           draw_elements != nullptr && draw_arrays != nullptr && flush != nullptr && gen_framebuffers != nullptr &&
           delete_framebuffers != nullptr && bind_framebuffer != nullptr && framebuffer_texture_2d != nullptr &&
           framebuffer_renderbuffer != nullptr && check_framebuffer_status != nullptr && gen_renderbuffers != nullptr &&
           delete_renderbuffers != nullptr && bind_renderbuffer != nullptr &&
           renderbuffer_storage_multisample != nullptr && blit_framebuffer != nullptr && read_pixels != nullptr &&
           get_string != nullptr && get_integer_v != nullptr && get_error != nullptr;
}

auto load_gl(void *(*proc)(const char *name)) -> GLFn {
    GLFn fn{};
    if (proc == nullptr) {
        return fn;
    }
    // 泛型 lambda 走显式模板形参（C++20）：FnPtr 直接就是 GLFn 成员的函数指针类型，
    // 无需再从 decltype(dst) 反解，形参类型在签名里即可读。
    const auto load = [proc]<typename FnPtr>(const char *name, FnPtr &dst) {
        // NOLINTNEXTLINE(*-pro-type-reinterpret-cast)
        dst = reinterpret_cast<FnPtr>(proc(name));
    };
    // 着色器与程序
    load("glCreateShader", fn.create_shader);
    load("glShaderSource", fn.shader_source);
    load("glCompileShader", fn.compile_shader);
    load("glGetShaderiv", fn.get_shader_iv);
    load("glGetShaderInfoLog", fn.get_shader_info_log);
    load("glDeleteShader", fn.delete_shader);
    load("glCreateProgram", fn.create_program);
    load("glAttachShader", fn.attach_shader);
    load("glLinkProgram", fn.link_program);
    load("glGetProgramiv", fn.get_program_iv);
    load("glGetProgramInfoLog", fn.get_program_info_log);
    load("glDeleteProgram", fn.delete_program);
    load("glUseProgram", fn.use_program);
    load("glGetUniformLocation", fn.get_uniform_location);
    load("glUniform1i", fn.uniform1i);
    load("glUniform1f", fn.uniform1f);
    load("glUniform2f", fn.uniform2f);
    load("glUniform3f", fn.uniform3f);
    load("glUniform4f", fn.uniform4f);
    // 顶点数组与缓冲
    load("glGenVertexArrays", fn.gen_vertex_arrays);
    load("glDeleteVertexArrays", fn.delete_vertex_arrays);
    load("glBindVertexArray", fn.bind_vertex_array);
    load("glGenBuffers", fn.gen_buffers);
    load("glDeleteBuffers", fn.delete_buffers);
    load("glBindBuffer", fn.bind_buffer);
    load("glBufferData", fn.buffer_data);
    load("glEnableVertexAttribArray", fn.enable_vertex_attrib_array);
    load("glVertexAttribPointer", fn.vertex_attrib_pointer);
    // 纹理
    load("glGenTextures", fn.gen_textures);
    load("glDeleteTextures", fn.delete_textures);
    load("glBindTexture", fn.bind_texture);
    load("glActiveTexture", fn.active_texture);
    load("glTexImage2D", fn.tex_image_2d);
    load("glTexSubImage2D", fn.tex_sub_image_2d);
    load("glTexParameteri", fn.tex_parameter_i);
    load("glPixelStorei", fn.pixel_store_i);
    // 状态与绘制
    load("glViewport", fn.viewport);
    load("glClearColor", fn.clear_color);
    load("glClear", fn.clear);
    load("glEnable", fn.enable);
    load("glDisable", fn.disable);
    load("glScissor", fn.scissor);
    load("glBlendFuncSeparate", fn.blend_func_separate);
    load("glDrawElements", fn.draw_elements);
    load("glDrawArrays", fn.draw_arrays);
    load("glFlush", fn.flush);
    // 帧缓冲
    load("glGenFramebuffers", fn.gen_framebuffers);
    load("glDeleteFramebuffers", fn.delete_framebuffers);
    load("glBindFramebuffer", fn.bind_framebuffer);
    load("glFramebufferTexture2D", fn.framebuffer_texture_2d);
    load("glFramebufferRenderbuffer", fn.framebuffer_renderbuffer);
    load("glCheckFramebufferStatus", fn.check_framebuffer_status);
    load("glGenRenderbuffers", fn.gen_renderbuffers);
    load("glDeleteRenderbuffers", fn.delete_renderbuffers);
    load("glBindRenderbuffer", fn.bind_renderbuffer);
    load("glRenderbufferStorageMultisample", fn.renderbuffer_storage_multisample);
    load("glBlitFramebuffer", fn.blit_framebuffer);
    load("glReadPixels", fn.read_pixels);
    // 查询
    load("glGetString", fn.get_string);
    load("glGetIntegerv", fn.get_integer_v);
    load("glGetError", fn.get_error);
    return fn;
}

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
auto note_effect_cmd_skipped(CmdKind kind, const RhiCapabilities &caps, GpuGlRhi::FrameStats &stats) -> void {
    ++stats.skipped_cmds;
    if (effect_cmd_supported(caps, kind)) {
        // 能力位已申报却落到跳过分支 = 申报与实现脱节（当前 GL 路径不会出现）：只计数，不重复告警。
        return;
    }
    static std::uint64_t warned_mask = 0U;
    const auto bit = std::uint64_t{1} << static_cast<unsigned>(static_cast<std::uint8_t>(kind));
    if ((warned_mask & bit) != 0U) {
        return;
    }
    warned_mask |= bit;
    AURORA_LOG_WARN("gpu-gl", "effect command ", effect_cmd_name(kind),
                    " skipped: capability bit not advertised by this backend, frame output lacks it");
}
}  // namespace

// ---- Impl ----

struct GpuGlRhi::Impl {
    // 管线标识（批 key 用）。Composite 命令复用 Image 管线（采样模式以 nearest_filter 区分）。
    enum class Pipeline : std::uint8_t {
        Solid = 1,
        Border = 2,
        Grad = 3,
        Image = 4,
        Text = 5,
        TextColor = 10,  ///< 彩色字形（RGBA8 图集、片元 .bgra swizzle、PMA 混合）
        Shadow = 6,
        ShadowSdf = 7,
        BorderGrad = 8,
        Ellipse = 9
    };

    // 裁剪态（批 key 成员；变化即断批）
    struct ClipState {
        bool on = false;
        Rect rect{};
        float radius = 0.0F;
        bool aa = true;
        auto operator==(const ClipState &) const -> bool = default;
    };

    // 批 key：任一成员变化即 flush 当前批
    struct BatchKey {
        Pipeline pipeline = Pipeline::Solid;
        ClipState clip{};
        bool blend_off = false;
        float border_radius = 0.0F;  // Border 管线专用（其余管线恒 0）
        float border_width = 0.0F;
        float shape_cx = 0.0F;  // Border 管线：圆角矩形中心/半宽半高（SDF uniform 对）
        float shape_cy = 0.0F;
        float shape_hw = 0.0F;
        float shape_hh = 0.0F;
        // Grad 管线专用：渐变几何参数与 LUT 纹理（纹理名即内容身份，同内容同纹理可合批）
        bool grad_radial = false;
        float grad_ax = 0.0F;
        float grad_ay = 0.0F;
        float grad_bx = 0.0F;
        float grad_by = 0.0F;
        float grad_r = 0.0F;
        GLuint_ grad_lut = 0;
        // Image 管线专用：PMA 纹理与混合模式（PMA 走 ONE/ONE_MINUS_SRC_ALPHA，变化断批）
        bool blend_pma = false;
        bool pma_in_shader = false;  // 1 = 直色纹理片元内 PMA（常驻流式通道；静态图恒 false）
        GLuint_ image_tex = 0;
        // Text 管线专用：槽位所在字形图集页纹理（多页图集；跨页文本自然断批）
        GLuint_ glyph_atlas_tex = 0;
        // Shadow 管线专用：阴影矩形（偏移后）中心/半宽半高与模糊半径（逻辑 dp）
        float shadow_cx = 0.0F;
        float shadow_cy = 0.0F;
        float shadow_hw = 0.0F;
        float shadow_hh = 0.0F;
        float shadow_blur = 0.0F;
        // ShadowSdf 专用：形状盒（设备像素，复用 shape_cx/cy/hw/hh）+ 半径/模糊/内阴影标志
        float sdf_radius = 0.0F;
        float sdf_blur = 0.0F;
        float sdf_inner = 0.0F;
        // BorderGrad 专用：渐变轴（复用 grad_ax/ay 作方向、grad_lut 作 LUT）+ 中心/投影归一
        float grad_cx = 0.0F;
        float grad_cy = 0.0F;
        float grad_inv_extent = 0.0F;
        // Ellipse 专用：环带宽度（设备像素；<= 0 = 填充）
        float ellipse_stroke = 0.0F;
        // Image 管线专用：采样模式（Composite 离屏合成走 NEAREST——软件 composite_pixels
        // 为逐像素 floor 取样；DrawImage 双线性插值走 LINEAR）。纹理参数随批即时切换。
        bool nearest_filter = false;
        auto operator==(const BatchKey &) const -> bool = default;
    };

    // 渐变 LUT 缓存条目：键 = 色标数组内容拷贝（线性查找精确比对），值 = 1D RGBA8 纹理。
    struct LutEntry {
        std::vector<Color> colors;
        std::vector<float> stops;
        GLuint_ tex = 0;
    };

    // 图像纹理缓存条目：键 = 像素内容摘要 + 维度（64 位摘要，碰撞概率可忽略）。
    struct ImageTexEntry {
        std::uint64_t hash = 0;
        int width = 0;
        int height = 0;
        GLuint_ tex = 0;
    };

    // 字形图集槽位：所在页纹理 + 页内像素矩形 + 预归一化 uv（页尺寸各异，放置时即算；
    // Gray 条目按 width×rows 紧密排列，无 padding）。w/h ≤ 0 = 无需绘制。
    struct GlyphSlotRect {
        GLuint_ tex = 0;
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        float u0 = 0.0F;
        float v0 = 0.0F;
        float u1 = 0.0F;
        float v1 = 0.0F;
    };

    // 字形图集页：独立纹理（灰度 R8 / 彩色 RGBA8）+ 架式打包游标 + LRU 计数（命中/放置时刷新）。
    struct GlyphPage {
        GLuint_ tex = 0;
        int w = 0;
        int h = 0;
        bool color = false;  // true = RGBA8 彩色页；false = R8 灰度页
        int pack_x = 0;
        int pack_y = 0;
        int pack_row_h = 0;
        std::uint64_t lru = 0;
    };

    GLFn gl;
    bool failed = false;

    // GL 对象
    GLuint_ program_solid = 0;
    GLuint_ program_border = 0;
    GLuint_ program_grad = 0;
    GLuint_ program_image = 0;
    GLuint_ program_text = 0;
    GLuint_ program_text_color = 0;
    GLuint_ program_shadow = 0;
    GLuint_ program_blur = 0;
    GLuint_ program_blend = 0;
    GLuint_ program_mask = 0;
    GLuint_ program_color_matrix = 0;
    GLuint_ program_noise = 0;
    GLuint_ program_backdrop_h = 0;
    GLuint_ program_backdrop = 0;
    GLuint_ program_refract = 0;
    GLuint_ program_shadow_sdf = 0;
    GLuint_ program_border_grad = 0;
    GLuint_ program_ellipse = 0;
    GLint_ solid_u_logical = -1;
    GLint_ solid_u_clip = -1;
    GLint_ solid_u_clip_ctl = -1;
    GLint_ border_u_logical = -1;
    GLint_ border_u_clip = -1;
    GLint_ border_u_clip_ctl = -1;
    GLint_ border_u_shape_box = -1;
    GLint_ border_u_border = -1;
    GLint_ grad_u_logical = -1;
    GLint_ grad_u_clip = -1;
    GLint_ grad_u_clip_ctl = -1;
    GLint_ grad_u_ga = -1;
    GLint_ grad_u_gb = -1;
    GLint_ grad_u_gr = -1;
    GLint_ grad_u_radial = -1;
    GLint_ grad_u_lut = -1;
    GLint_ image_u_logical = -1;
    GLint_ image_u_clip = -1;
    GLint_ image_u_clip_ctl = -1;
    GLint_ image_u_tex = -1;
    GLint_ image_u_pma = -1;
    GLint_ text_u_logical = -1;
    GLint_ text_u_clip = -1;
    GLint_ text_u_clip_ctl = -1;
    GLint_ text_u_atlas = -1;
    GLint_ tc_u_logical = -1;
    GLint_ tc_u_clip = -1;
    GLint_ tc_u_clip_ctl = -1;
    GLint_ tc_u_atlas = -1;
    GLint_ shadow_u_logical = -1;
    GLint_ shadow_u_clip = -1;
    GLint_ shadow_u_clip_ctl = -1;
    GLint_ shadow_u_box = -1;
    GLint_ shadow_u_blur = -1;
    GLint_ blur_u_src = -1;
    GLint_ blur_u_origin = -1;
    GLint_ blur_u_size = -1;
    GLint_ blur_u_canvas = -1;
    GLint_ blur_u_scale = -1;
    GLint_ blur_u_radius = -1;
    GLint_ blur_u_dir = -1;
    GLint_ blend_u_src = -1;
    GLint_ blend_u_mode = -1;
    GLint_ blend_u_tint = -1;
    GLint_ blend_u_strength = -1;
    GLint_ mask_u_src = -1;
    GLint_ mask_u_kind = -1;
    GLint_ mask_u_strength = -1;
    GLint_ mask_u_origin = -1;
    GLint_ mask_u_size = -1;
    GLint_ mask_u_scale = -1;
    GLint_ cm_u_src = -1;
    GLint_ cm_u_canvas = -1;
    GLint_ cm_u_r0 = -1;
    GLint_ cm_u_r1 = -1;
    GLint_ cm_u_r2 = -1;
    GLint_ cm_u_r3 = -1;
    GLint_ cm_u_boff = -1;
    GLint_ cm_u_strength = -1;
    GLint_ noise_u_src = -1;
    GLint_ noise_u_canvas = -1;
    GLint_ noise_u_intensity = -1;
    GLint_ noise_u_inv_cell = -1;
    GLint_ noise_u_seed = -1;
    GLint_ noise_u_mode = -1;
    GLint_ bdh_u_src = -1;
    GLint_ bdh_u_origin = -1;
    GLint_ bdh_u_size = -1;
    GLint_ bdh_u_canvas = -1;
    GLint_ bdh_u_target_h = -1;
    GLint_ bdh_u_radius = -1;
    GLint_ bdh_u_shape = -1;
    GLint_ bdh_u_shape_rad = -1;
    GLint_ bdh_u_shaped = -1;
    GLint_ bd_u_src = -1;
    GLint_ bd_u_snap = -1;
    GLint_ bd_u_origin = -1;
    GLint_ bd_u_size = -1;
    GLint_ bd_u_canvas = -1;
    GLint_ bd_u_snap_canvas = -1;
    GLint_ bd_u_target_h = -1;
    GLint_ bd_u_radius = -1;
    GLint_ bd_u_snap_on = -1;
    GLint_ bd_u_shape = -1;
    GLint_ bd_u_shape_rad = -1;
    GLint_ bd_u_shaped = -1;
    GLint_ bd_u_r0 = -1;
    GLint_ bd_u_r1 = -1;
    GLint_ bd_u_r2 = -1;
    GLint_ bd_u_r3 = -1;
    GLint_ bd_u_boff = -1;
    GLint_ bd_u_adj_on = -1;
    GLint_ bd_u_tint = -1;
    GLint_ bd_u_tint_mode = -1;
    GLint_ bd_u_tint_strength = -1;
    GLint_ bd_u_tint_on = -1;
    GLint_ refr_u_src = -1;
    GLint_ refr_u_region = -1;
    GLint_ refr_u_size = -1;
    GLint_ refr_u_canvas = -1;
    GLint_ refr_u_target_h = -1;
    GLint_ refr_u_shape = -1;
    GLint_ refr_u_rad = -1;
    GLint_ refr_u_respect = -1;
    GLint_ refr_u_strength = -1;
    GLint_ refr_u_edge = -1;
    GLint_ refr_u_chroma = -1;
    // 效果程序共用顶点着色器（NDC 映射依赖 u_logical），各自持有独立 location
    GLint_ blur_u_logical = -1;
    GLint_ blend_u_logical = -1;
    GLint_ mask_u_logical = -1;
    GLint_ cm_u_logical = -1;
    GLint_ noise_u_logical = -1;
    GLint_ bdh_u_logical = -1;
    GLint_ bd_u_logical = -1;
    GLint_ refr_u_logical = -1;
    GLint_ sdf_u_logical = -1;
    GLint_ sdf_u_clip = -1;
    GLint_ sdf_u_clip_ctl = -1;
    GLint_ sdf_u_shape = -1;
    GLint_ sdf_u_sdf = -1;
    GLint_ sdf_u_scale = -1;
    GLint_ bg_u_logical = -1;
    GLint_ bg_u_clip = -1;
    GLint_ bg_u_clip_ctl = -1;
    GLint_ bg_u_shape_box = -1;
    GLint_ bg_u_bg = -1;
    GLint_ bg_u_gaxis = -1;
    GLint_ bg_u_scale = -1;
    GLint_ bg_u_lut = -1;
    GLint_ ell_u_logical = -1;
    GLint_ ell_u_clip = -1;
    GLint_ ell_u_clip_ctl = -1;
    GLint_ ell_u_ellipse = -1;
    GLint_ ell_u_stroke = -1;
    GLint_ ell_u_scale = -1;
    GLuint_ vao = 0;
    GLuint_ vbo = 0;
    GLuint_ ibo = 0;
    std::uint32_t ibo_quads = 0;  // 索引缓冲当前覆盖的 quad 数
    GLuint_ msaa_fbo = 0;
    GLuint_ msaa_rb = 0;
    GLuint_ resolve_fbo = 0;
    GLuint_ resolve_tex = 0;
    // 效果管线（Blur/Blend/Mask）用普通纹理 FBO：内容采样回写的 ping-pong 中转。
    GLuint_ temp_fbo = 0;
    GLuint_ temp_tex = 0;
    bool msaa_dirty = true;  // MSAA 自上次 resolve 后有新绘制（效果采样前置与 end_frame 复用）
    std::vector<LutEntry> lut_cache;
    std::vector<ImageTexEntry> image_cache;

    // 字形图集（GPU 侧多页 R8 架式打包）：槽位键 = 软件图集键（同字形同键 → 跨帧
    // 复用零重复上传）；位图内容来自软件 GlyphAtlas 条目（发射回调内即时拷贝上传，规避
    // 淘汰悬垂）。glyph_page_size_ 可注入（默认 AURORA_GLYPH_PAGE；测试缩小以覆盖翻页/
    // LRU 淘汰路径）。批 key 携带槽位页纹理名——跨页文本自然断批，同页连续字形合批。
    std::unordered_map<std::uint64_t, GlyphSlotRect> glyph_slots;
    std::vector<GlyphPage> glyph_pages;  // 惰性创建；灰/彩各自独立活跃页
    int active_glyph_page = -1;        // 当前灰度放置页下标（-1 = 无）
    int active_color_page = -1;        // 当前彩色放置页下标（-1 = 无）
    std::uint64_t glyph_lru_clock = 0;
    int glyph_page_size = AURORA_GLYPH_PAGE;

    // 画布
    int device_w = 0;
    int device_h = 0;
    float scale = 1.0F;  // 设备像素 / 逻辑 dp

    // 批与状态
    std::vector<Vertex> verts;
    BatchKey key{};
    bool key_active = false;
    double alpha = 1.0;
    std::vector<ClipState> clip_stack;

    FrameStats stats;

    // ---- GL 错误 ----
    auto check_error(const char *where) -> void {
        if (failed) {
            return;
        }
        const GLenum_ e = gl.get_error();
        if (e != NO_ERROR) {
            AURORA_LOG_ERROR("gpu-gl", "GL error ", static_cast<unsigned>(e), " at ", where);
            failed = true;
        }
    }

    // ---- 初始化（构造期调用；任何失败 → failed，valid() 即 false）----
    auto init() -> void {
        if (!gl.complete()) {
            AURORA_LOG_ERROR("gpu-gl", "GL 3.3 core function table incomplete (driver too old?)");
            failed = true;
            return;
        }
        // 版本门槛：核心版本 ≥ 3.3。数字解析 major.minor（兼容 "4.5.0 - build 27" /
        // "10.1 ..." 等驱动形态；非数字开头解析失败即拒绝）。
        const auto *ver =
            reinterpret_cast<const char *>(gl.get_string(VERSION));  // NOLINT(*-pro-type-reinterpret-cast)
        int major = 0;
        int minor = 0;
        bool parsed = false;
        if (ver != nullptr) {
            const char *p = ver;
            if (*p >= '0' && *p <= '9') {
                while (*p >= '0' && *p <= '9') {
                    // 驱动返回的 GL 版本串逐字符扫描，改 std::from_chars 会改变对非数字前缀的容错行为
                    // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
                    major = (major * 10) + (*p++ - '0');
                }
                if (*p == '.') {
                    // 驱动返回的 GL 版本串逐字符扫描，改 std::from_chars 会改变对非数字前缀的容错行为
                    // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
                    ++p;
                    while (*p >= '0' && *p <= '9') {
                        // 驱动返回的 GL 版本串逐字符扫描，改 std::from_chars 会改变对非数字前缀的容错行为
                        // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
                        minor = (minor * 10) + (*p++ - '0');
                    }
                    parsed = true;
                }
            }
        }
        if (!parsed || major < 3 || (major == 3 && minor < 3)) {
            AURORA_LOG_ERROR("gpu-gl", "OpenGL 3.3+ required, got: ", ver != nullptr ? ver : "(null)");
            failed = true;
            return;
        }

        // 十八条管线共享同一顶点着色器：编译一次，逐条链接后释放。
        std::string err;
        const GLuint_ shared_vs = compile_shader(gl, VERTEX_SHADER, AURORA_GLSL_VERT, err);
        if (shared_vs == 0) {
            AURORA_LOG_ERROR("gpu-gl", "vertex shader compile failed: ", err);
            failed = true;
            return;
        }
        const char *frag_srcs[18] = {AURORA_GLSL_SOLID,        AURORA_GLSL_BORDER,  AURORA_GLSL_GRAD,
                                     AURORA_GLSL_IMAGE,        AURORA_GLSL_TEXT,    AURORA_GLSL_SHADOW,
                                     AURORA_GLSL_BLUR,         AURORA_GLSL_BLEND,   AURORA_GLSL_MASK,
                                     AURORA_GLSL_COLOR_MATRIX, AURORA_GLSL_NOISE,   AURORA_GLSL_BACKDROP_H,
                                     AURORA_GLSL_BACKDROP,     AURORA_GLSL_REFRACT, AURORA_GLSL_SHADOW_SDF,
                                     AURORA_GLSL_BORDER_GRAD,  AURORA_GLSL_ELLIPSE, AURORA_GLSL_TEXT_COLOR};
        GLuint_ *progs[18] = {&program_solid,    &program_border,       &program_grad,       &program_image,
                              &program_text,     &program_shadow,       &program_blur,       &program_blend,
                              &program_mask,     &program_color_matrix, &program_noise,      &program_backdrop_h,
                              &program_backdrop, &program_refract,      &program_shadow_sdf, &program_border_grad,
                              &program_ellipse,  &program_text_color};
        const char *names[18] = {"solid",    "border",     "gradient",   "image",       "text",   "shadow",
                                 "blur",     "blend",      "mask",       "color-matrix", "noise",  "backdrop-h",
                                 "backdrop", "refraction", "shadow-sdf", "border-grad",  "ellipse", "text-color"};
        for (int i = 0; i < 18; ++i) {
            // 固定 18 元着色器源/句柄表，下标由 for 的常量上界约束；逐 texel 热路径不宜引入 .at() 异常路径
            // NOLINTNEXTLINE(*-bounds-constant-array-index)
            *progs[i] = link_program_with(gl, shared_vs, frag_srcs[i], err);
            // 固定 18 元着色器源/句柄表，下标由 for 的常量上界约束；逐 texel 热路径不宜引入 .at() 异常路径
            // NOLINTNEXTLINE(*-bounds-constant-array-index)
            if (*progs[i] == 0) {
                // 固定 18 元着色器源/句柄表，下标由 for 的常量上界约束；逐 texel 热路径不宜引入 .at() 异常路径
                // NOLINTNEXTLINE(*-bounds-constant-array-index)
                AURORA_LOG_ERROR("gpu-gl", names[i], " program link failed: ", err);
                gl.delete_shader(shared_vs);
                failed = true;
                return;
            }
        }
        gl.delete_shader(shared_vs);
        check_error("init-programs");
        // 原生 GPU 表面导入探测（扩展点契约，specification/03 §8.7）：GL 3.3 仅探测扩展并
        // 记录诊断，不做真实导入（import_native_surface 恒回退）；能力位保守置 false，
        // 真实导入（memory object 绑定 / EGLImage）随 wgpu 阶梯兑现。
        const GLubyte_ *ext_str = gl.get_string(EXTENSIONS);
        // ⚠️ 部分驱动在 core profile 下对 glGetString(GL_EXTENSIONS) 抛 INVALID_ENUM（真机探针实测）：
        // 该查询仅服务于扩展探测诊断（能力位在 GL 3.3 契约上恒 false，见下），错误不判败——
        // 查询后清空错误队列，防粘滞错误污染后续 init 检查点与帧内 check_error。
        while (gl.get_error() != NO_ERROR) {
        }
        // glGetString 返回 const GLubyte*，转 const char* 是 GL API 的既定视图别名
        // NOLINTNEXTLINE(*-pro-type-reinterpret-cast)
        const std::string extensions = ext_str != nullptr ? reinterpret_cast<const char *>(ext_str) : "";
        // NOLINTNEXTLINE(*-pro-type-reinterpret-cast)
        native_surface_ext = extensions.find("GL_EXT_memory_object") != std::string::npos ||
                             extensions.find("GL_OES_EGL_image") != std::string::npos;
        if (native_surface_ext) {
            AURORA_LOG_INFO("gpu-gl",
                            "native surface import extensions present (GL_EXT_memory_object/EGLImage), "
                            "import stays on wgpu ladder");
        }
        solid_u_logical = gl.get_uniform_location(program_solid, "u_logical");
        solid_u_clip = gl.get_uniform_location(program_solid, "u_clip");
        solid_u_clip_ctl = gl.get_uniform_location(program_solid, "u_clip_ctl");
        border_u_logical = gl.get_uniform_location(program_border, "u_logical");
        border_u_clip = gl.get_uniform_location(program_border, "u_clip");
        border_u_clip_ctl = gl.get_uniform_location(program_border, "u_clip_ctl");
        border_u_shape_box = gl.get_uniform_location(program_border, "u_shape_box");
        border_u_border = gl.get_uniform_location(program_border, "u_border");
        grad_u_logical = gl.get_uniform_location(program_grad, "u_logical");
        grad_u_clip = gl.get_uniform_location(program_grad, "u_clip");
        grad_u_clip_ctl = gl.get_uniform_location(program_grad, "u_clip_ctl");
        grad_u_ga = gl.get_uniform_location(program_grad, "u_ga");
        grad_u_gb = gl.get_uniform_location(program_grad, "u_gb");
        grad_u_gr = gl.get_uniform_location(program_grad, "u_gr");
        grad_u_radial = gl.get_uniform_location(program_grad, "u_radial");
        grad_u_lut = gl.get_uniform_location(program_grad, "u_lut");
        image_u_logical = gl.get_uniform_location(program_image, "u_logical");
        image_u_clip = gl.get_uniform_location(program_image, "u_clip");
        image_u_clip_ctl = gl.get_uniform_location(program_image, "u_clip_ctl");
        image_u_tex = gl.get_uniform_location(program_image, "u_tex");
        image_u_pma = gl.get_uniform_location(program_image, "u_pma");
        text_u_logical = gl.get_uniform_location(program_text, "u_logical");
        text_u_clip = gl.get_uniform_location(program_text, "u_clip");
        text_u_clip_ctl = gl.get_uniform_location(program_text, "u_clip_ctl");
        text_u_atlas = gl.get_uniform_location(program_text, "u_atlas");
        tc_u_logical = gl.get_uniform_location(program_text_color, "u_logical");
        tc_u_clip = gl.get_uniform_location(program_text_color, "u_clip");
        tc_u_clip_ctl = gl.get_uniform_location(program_text_color, "u_clip_ctl");
        tc_u_atlas = gl.get_uniform_location(program_text_color, "u_atlas");
        shadow_u_logical = gl.get_uniform_location(program_shadow, "u_logical");
        shadow_u_clip = gl.get_uniform_location(program_shadow, "u_clip");
        shadow_u_clip_ctl = gl.get_uniform_location(program_shadow, "u_clip_ctl");
        shadow_u_box = gl.get_uniform_location(program_shadow, "u_box");
        shadow_u_blur = gl.get_uniform_location(program_shadow, "u_blur");
        blur_u_src = gl.get_uniform_location(program_blur, "u_src");
        blur_u_origin = gl.get_uniform_location(program_blur, "u_origin");
        blur_u_size = gl.get_uniform_location(program_blur, "u_size");
        blur_u_canvas = gl.get_uniform_location(program_blur, "u_canvas");
        blur_u_scale = gl.get_uniform_location(program_blur, "u_scale");
        blur_u_radius = gl.get_uniform_location(program_blur, "u_radius");
        blur_u_dir = gl.get_uniform_location(program_blur, "u_dir");
        blend_u_src = gl.get_uniform_location(program_blend, "u_src");
        blend_u_mode = gl.get_uniform_location(program_blend, "u_mode");
        blend_u_tint = gl.get_uniform_location(program_blend, "u_tint");
        blend_u_strength = gl.get_uniform_location(program_blend, "u_strength");
        mask_u_src = gl.get_uniform_location(program_mask, "u_src");
        mask_u_kind = gl.get_uniform_location(program_mask, "u_kind");
        mask_u_strength = gl.get_uniform_location(program_mask, "u_strength");
        mask_u_origin = gl.get_uniform_location(program_mask, "u_origin");
        mask_u_size = gl.get_uniform_location(program_mask, "u_size");
        mask_u_scale = gl.get_uniform_location(program_mask, "u_scale");
        cm_u_src = gl.get_uniform_location(program_color_matrix, "u_src");
        cm_u_canvas = gl.get_uniform_location(program_color_matrix, "u_canvas");
        cm_u_r0 = gl.get_uniform_location(program_color_matrix, "u_r0");
        cm_u_r1 = gl.get_uniform_location(program_color_matrix, "u_r1");
        cm_u_r2 = gl.get_uniform_location(program_color_matrix, "u_r2");
        cm_u_r3 = gl.get_uniform_location(program_color_matrix, "u_r3");
        cm_u_boff = gl.get_uniform_location(program_color_matrix, "u_boff");
        cm_u_strength = gl.get_uniform_location(program_color_matrix, "u_strength");
        noise_u_src = gl.get_uniform_location(program_noise, "u_src");
        noise_u_canvas = gl.get_uniform_location(program_noise, "u_canvas");
        noise_u_intensity = gl.get_uniform_location(program_noise, "u_intensity");
        noise_u_inv_cell = gl.get_uniform_location(program_noise, "u_inv_cell");
        noise_u_seed = gl.get_uniform_location(program_noise, "u_seed");
        noise_u_mode = gl.get_uniform_location(program_noise, "u_mode");
        bdh_u_src = gl.get_uniform_location(program_backdrop_h, "u_src");
        bdh_u_origin = gl.get_uniform_location(program_backdrop_h, "u_origin");
        bdh_u_size = gl.get_uniform_location(program_backdrop_h, "u_size");
        bdh_u_canvas = gl.get_uniform_location(program_backdrop_h, "u_canvas");
        bdh_u_target_h = gl.get_uniform_location(program_backdrop_h, "u_target_h");
        bdh_u_radius = gl.get_uniform_location(program_backdrop_h, "u_radius");
        bdh_u_shape = gl.get_uniform_location(program_backdrop_h, "u_shape");
        bdh_u_shape_rad = gl.get_uniform_location(program_backdrop_h, "u_shape_rad");
        bdh_u_shaped = gl.get_uniform_location(program_backdrop_h, "u_shaped");
        bd_u_src = gl.get_uniform_location(program_backdrop, "u_src");
        bd_u_snap = gl.get_uniform_location(program_backdrop, "u_snap");
        bd_u_origin = gl.get_uniform_location(program_backdrop, "u_origin");
        bd_u_size = gl.get_uniform_location(program_backdrop, "u_size");
        bd_u_canvas = gl.get_uniform_location(program_backdrop, "u_canvas");
        bd_u_snap_canvas = gl.get_uniform_location(program_backdrop, "u_snap_canvas");
        bd_u_target_h = gl.get_uniform_location(program_backdrop, "u_target_h");
        bd_u_radius = gl.get_uniform_location(program_backdrop, "u_radius");
        bd_u_snap_on = gl.get_uniform_location(program_backdrop, "u_snap_on");
        bd_u_shape = gl.get_uniform_location(program_backdrop, "u_shape");
        bd_u_shape_rad = gl.get_uniform_location(program_backdrop, "u_shape_rad");
        bd_u_shaped = gl.get_uniform_location(program_backdrop, "u_shaped");
        bd_u_r0 = gl.get_uniform_location(program_backdrop, "u_r0");
        bd_u_r1 = gl.get_uniform_location(program_backdrop, "u_r1");
        bd_u_r2 = gl.get_uniform_location(program_backdrop, "u_r2");
        bd_u_r3 = gl.get_uniform_location(program_backdrop, "u_r3");
        bd_u_boff = gl.get_uniform_location(program_backdrop, "u_boff");
        bd_u_adj_on = gl.get_uniform_location(program_backdrop, "u_adj_on");
        bd_u_tint = gl.get_uniform_location(program_backdrop, "u_tint");
        bd_u_tint_mode = gl.get_uniform_location(program_backdrop, "u_tint_mode");
        bd_u_tint_strength = gl.get_uniform_location(program_backdrop, "u_tint_strength");
        bd_u_tint_on = gl.get_uniform_location(program_backdrop, "u_tint_on");
        blur_u_logical = gl.get_uniform_location(program_blur, "u_logical");
        blend_u_logical = gl.get_uniform_location(program_blend, "u_logical");
        mask_u_logical = gl.get_uniform_location(program_mask, "u_logical");
        cm_u_logical = gl.get_uniform_location(program_color_matrix, "u_logical");
        noise_u_logical = gl.get_uniform_location(program_noise, "u_logical");
        bdh_u_logical = gl.get_uniform_location(program_backdrop_h, "u_logical");
        bd_u_logical = gl.get_uniform_location(program_backdrop, "u_logical");
        refr_u_src = gl.get_uniform_location(program_refract, "u_src");
        refr_u_region = gl.get_uniform_location(program_refract, "u_region");
        refr_u_size = gl.get_uniform_location(program_refract, "u_size");
        refr_u_canvas = gl.get_uniform_location(program_refract, "u_canvas");
        refr_u_target_h = gl.get_uniform_location(program_refract, "u_target_h");
        refr_u_shape = gl.get_uniform_location(program_refract, "u_shape");
        refr_u_rad = gl.get_uniform_location(program_refract, "u_rad");
        refr_u_respect = gl.get_uniform_location(program_refract, "u_respect");
        refr_u_strength = gl.get_uniform_location(program_refract, "u_strength");
        refr_u_edge = gl.get_uniform_location(program_refract, "u_edge");
        refr_u_chroma = gl.get_uniform_location(program_refract, "u_chroma");
        refr_u_logical = gl.get_uniform_location(program_refract, "u_logical");
        sdf_u_logical = gl.get_uniform_location(program_shadow_sdf, "u_logical");
        sdf_u_clip = gl.get_uniform_location(program_shadow_sdf, "u_clip");
        sdf_u_clip_ctl = gl.get_uniform_location(program_shadow_sdf, "u_clip_ctl");
        sdf_u_shape = gl.get_uniform_location(program_shadow_sdf, "u_shape");
        sdf_u_sdf = gl.get_uniform_location(program_shadow_sdf, "u_sdf");
        sdf_u_scale = gl.get_uniform_location(program_shadow_sdf, "u_scale");
        bg_u_logical = gl.get_uniform_location(program_border_grad, "u_logical");
        bg_u_clip = gl.get_uniform_location(program_border_grad, "u_clip");
        bg_u_clip_ctl = gl.get_uniform_location(program_border_grad, "u_clip_ctl");
        bg_u_shape_box = gl.get_uniform_location(program_border_grad, "u_shape_box");
        bg_u_bg = gl.get_uniform_location(program_border_grad, "u_bg");
        bg_u_gaxis = gl.get_uniform_location(program_border_grad, "u_gaxis");
        bg_u_scale = gl.get_uniform_location(program_border_grad, "u_scale");
        bg_u_lut = gl.get_uniform_location(program_border_grad, "u_lut");
        ell_u_logical = gl.get_uniform_location(program_ellipse, "u_logical");
        ell_u_clip = gl.get_uniform_location(program_ellipse, "u_clip");
        ell_u_clip_ctl = gl.get_uniform_location(program_ellipse, "u_clip_ctl");
        ell_u_ellipse = gl.get_uniform_location(program_ellipse, "u_ellipse");
        ell_u_stroke = gl.get_uniform_location(program_ellipse, "u_stroke");
        ell_u_scale = gl.get_uniform_location(program_ellipse, "u_scale");
        check_error("init-uniforms");

        // VAO + 流式 VBO + 共享 quad 索引（GL core 必须经 VAO 绘制）
        GLuint_ va = 0;
        GLuint_ bufs[2] = {0, 0};
        gl.gen_vertex_arrays(1, &va);
        gl.gen_buffers(2, bufs);
        vao = va;
        vbo = bufs[0];
        ibo = bufs[1];
        gl.bind_vertex_array(vao);
        gl.bind_buffer(ARRAY_BUFFER, vbo);
        gl.enable_vertex_attrib_array(0);
        gl.vertex_attrib_pointer(0, 2, FLOAT, FALSE_, 20, reinterpret_cast<const void *>(0));  // NOLINT
        gl.enable_vertex_attrib_array(1);
        gl.vertex_attrib_pointer(1, 2, FLOAT, FALSE_, 20, reinterpret_cast<const void *>(8));  // NOLINT
        gl.enable_vertex_attrib_array(2);
        gl.vertex_attrib_pointer(2, 4, UNSIGNED_BYTE, TRUE_, 20, reinterpret_cast<const void *>(16));  // NOLINT
        gl.bind_buffer(ELEMENT_ARRAY_BUFFER, ibo);
        gl.bind_vertex_array(0);
        check_error("init-vao");

        // 状态初始化（blend 语义与软件路径同源：直色 src-over）
        gl.disable(SCISSOR_TEST);
        gl.blend_func_separate(SRC_ALPHA, ONE_MINUS_SRC_ALPHA, ONE, ONE_MINUS_SRC_ALPHA);
        check_error("init");
    }

    void destroy() const {
        if (vao != 0) {
            const GLuint_ va = vao;
            gl.delete_vertex_arrays(1, &va);
        }
        const GLuint_ bufs[2] = {vbo, ibo};
        if (bufs[0] != 0 || bufs[1] != 0) {
            gl.delete_buffers(2, bufs);
        }
        if (msaa_fbo != 0 || resolve_fbo != 0 || temp_fbo != 0) {
            const GLuint_ fbos[3] = {msaa_fbo, resolve_fbo, temp_fbo};
            gl.delete_framebuffers(3, fbos);
        }
        if (msaa_rb != 0) {
            const GLuint_ rb = msaa_rb;
            gl.delete_renderbuffers(1, &rb);
        }
        if (resolve_tex != 0 || temp_tex != 0) {
            const GLuint_ texs[2] = {resolve_tex, temp_tex};
            gl.delete_textures(2, texs);
        }
        for (const LutEntry &e : lut_cache) {
            if (e.tex != 0) {
                GLuint_ tex = e.tex;
                gl.delete_textures(1, &tex);
            }
        }
        for (const ImageTexEntry &e : image_cache) {
            if (e.tex != 0) {
                GLuint_ tex = e.tex;
                gl.delete_textures(1, &tex);
            }
        }
        for (const GlyphPage &pg : glyph_pages) {
            if (pg.tex != 0) {
                const GLuint_ tex = pg.tex;
                gl.delete_textures(1, &tex);
            }
        }
        for (const auto &val : stream_slots | std::views::values) {
            const GLuint_ tex = val.tex;
            if (tex != 0) {
                gl.delete_textures(1, &tex);
            }
        }
        for (const auto &val : layer_cache | std::views::values) {
            const LayerEntry &e = val;
            if (e.fbo != 0 || e.aux_fbo != 0) {
                const GLuint_ fbos[2] = {e.fbo, e.aux_fbo};
                gl.delete_framebuffers(2, fbos);
            }
            if (e.tex != 0 || e.aux_tex != 0) {
                const GLuint_ texs[2] = {e.tex, e.aux_tex};
                gl.delete_textures(2, texs);
            }
        }
        if (program_solid != 0) {
            gl.delete_program(program_solid);
        }
        if (program_border != 0) {
            gl.delete_program(program_border);
        }
        if (program_grad != 0) {
            gl.delete_program(program_grad);
        }
        if (program_image != 0) {
            gl.delete_program(program_image);
        }
        if (program_text != 0) {
            gl.delete_program(program_text);
        }
        if (program_text_color != 0) {
            gl.delete_program(program_text_color);
        }
        if (program_shadow != 0) {
            gl.delete_program(program_shadow);
        }
        if (program_blur != 0) {
            gl.delete_program(program_blur);
        }
        if (program_blend != 0) {
            gl.delete_program(program_blend);
        }
        if (program_mask != 0) {
            gl.delete_program(program_mask);
        }
        if (program_shadow_sdf != 0) {
            gl.delete_program(program_shadow_sdf);
        }
        if (program_border_grad != 0) {
            gl.delete_program(program_border_grad);
        }
        if (program_ellipse != 0) {
            gl.delete_program(program_ellipse);
        }
    }

    // ---- 渐变 LUT 缓存 ----
    // 键 = 色标数组内容（精确比对）；命中即复用纹理，未命中生成 256×1 RGBA8 并入缓存。
    // 纹理过滤 LINEAR：半像素对齐采样下 t=0/1 精确落在端点 texel，texel 间线性过渡逼近
    // 软件连续插值；wrap CLAMP_TO_EDGE 防 t 精度漂移越界。
    auto acquire_lut(const std::vector<Color> &colors, const std::vector<float> &stops) -> GLuint_ {
        for (const LutEntry &e : lut_cache) {
            if (e.colors == colors && e.stops == stops) {
                return e.tex;
            }
        }
        if (lut_cache.size() >= AURORA_LUT_CACHE_CAP) {
            // 先 flush：待提交批可能仍引用将被删除的 LUT 纹理（同字形图集满页 flush 的成因），
            // 先删除会把 flush 时的纹理绑定变成悬垂名 → GL error 判死整个后端。
            flush_batch();
            for (const LutEntry &e : lut_cache) {
                if (e.tex != 0) {
                    GLuint_ tex = e.tex;
                    gl.delete_textures(1, &tex);
                }
            }
            lut_cache.clear();
        }
        std::array<std::uint8_t, static_cast<std::size_t>(AURORA_LUT_WIDTH) * 4U> texels{};
        for (int j = 0; j < AURORA_LUT_WIDTH; ++j) {
            const Color c = sample_gradient_lut(colors, stops, static_cast<float>(j) / 255.0F);
            // 按 RGBA 分量序写入 LUT texel 的固定 4 字节记录，下标即内存布局本身
            // NOLINTNEXTLINE(*-bounds-constant-array-index)
            texels[(static_cast<std::size_t>(j) * 4U) + 0] = c.r;
            // 按 RGBA 分量序写入 LUT texel 的固定 4 字节记录，下标即内存布局本身
            // NOLINTNEXTLINE(*-bounds-constant-array-index)
            texels[(static_cast<std::size_t>(j) * 4U) + 1] = c.g;
            // 按 RGBA 分量序写入 LUT texel 的固定 4 字节记录，下标即内存布局本身
            // NOLINTNEXTLINE(*-bounds-constant-array-index)
            texels[(static_cast<std::size_t>(j) * 4U) + 2] = c.b;
            // 按 RGBA 分量序写入 LUT texel 的固定 4 字节记录，下标即内存布局本身
            // NOLINTNEXTLINE(*-bounds-constant-array-index)
            texels[(static_cast<std::size_t>(j) * 4U) + 3] = c.a;
        }
        GLuint_ tex = 0;
        gl.gen_textures(1, &tex);
        gl.bind_texture(TEXTURE_2D, tex);
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MIN_FILTER, static_cast<GLint_>(LINEAR));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MAG_FILTER, static_cast<GLint_>(LINEAR));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_S, static_cast<GLint_>(CLAMP_TO_EDGE));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_T, static_cast<GLint_>(CLAMP_TO_EDGE));
        gl.tex_image_2d(TEXTURE_2D, 0, static_cast<GLint_>(RGBA8), AURORA_LUT_WIDTH, 1, 0, RGBA, UNSIGNED_BYTE,
                        texels.data());
        check_error("acquire_lut");
        if (failed || tex == 0) {
            return 0;
        }
        lut_cache.push_back(LutEntry{.colors = colors, .stops = stops, .tex = tex});
        return tex;
    }

    // ---- 图像纹理缓存 ----
    // 键 = Image::content_hash()（惰性摘要，add_image 预热源后逐帧拷贝零重算）+ 维度；
    // 未命中时上传预乘 alpha（PMA）副本，LINEAR 滤波在 PMA 空间插值（与软件双线性
    // 语义同源）。管线输出按 PMA 语义整体缩放，混合走 ONE/ONE_MINUS_SRC_ALPHA
    // （blend_pma 批成员）。直接改写 pixels 的调用方须先 invalidate_content_hash()。
    auto acquire_image_tex(const Image &img) -> GLuint_ {
        std::uint64_t hash = img.content_hash();
        hash ^= static_cast<std::uint64_t>(img.width);
        hash *= 1099511628211ULL;
        hash ^= static_cast<std::uint64_t>(img.height);
        hash *= 1099511628211ULL;
        for (const ImageTexEntry &e : image_cache) {
            if (e.hash == hash && e.width == img.width && e.height == img.height) {
                return e.tex;
            }
        }
        if (image_cache.size() >= AURORA_IMAGE_CACHE_CAP) {
            // 先 flush：同 LUT 缓存——待提交批可能仍引用将被删除的图像纹理。
            flush_batch();
            for (const ImageTexEntry &e : image_cache) {
                if (e.tex != 0) {
                    GLuint_ tex = e.tex;
                    gl.delete_textures(1, &tex);
                }
            }
            image_cache.clear();
        }
        // 预乘 alpha：dst = src.rgb * src.a / 255（四舍五入）；一次上传成本，换取
        // GPU 端 PMA 空间双线性滤波与软件路径一致的边缘语义。
        std::vector<std::uint8_t> pma(img.pixels.size());
        const std::size_t n = img.pixels.size();
        for (std::size_t i = 0; i + 3 < n; i += 4) {
            const unsigned a = img.pixels[i + 3];
            pma[i + 0] = static_cast<std::uint8_t>(((static_cast<unsigned>(img.pixels[i + 0]) * a) + 127) / 255);
            pma[i + 1] = static_cast<std::uint8_t>(((static_cast<unsigned>(img.pixels[i + 1]) * a) + 127) / 255);
            pma[i + 2] = static_cast<std::uint8_t>(((static_cast<unsigned>(img.pixels[i + 2]) * a) + 127) / 255);
            pma[i + 3] = static_cast<std::uint8_t>(a);
        }
        GLuint_ tex = 0;
        gl.gen_textures(1, &tex);
        gl.bind_texture(TEXTURE_2D, tex);
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MIN_FILTER, static_cast<GLint_>(LINEAR));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MAG_FILTER, static_cast<GLint_>(LINEAR));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_S, static_cast<GLint_>(CLAMP_TO_EDGE));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_T, static_cast<GLint_>(CLAMP_TO_EDGE));
        gl.pixel_store_i(UNPACK_ALIGNMENT, 1);
        gl.tex_image_2d(TEXTURE_2D, 0, static_cast<GLint_>(RGBA8), img.width, img.height, 0, RGBA, UNSIGNED_BYTE,
                        pma.data());
        check_error("acquire_image_tex");
        if (failed || tex == 0) {
            return 0;
        }
        image_cache.push_back(ImageTexEntry{.hash = hash, .width = img.width, .height = img.height, .tex = tex});
        return tex;
    }

    // ---- GPU 字形图集（多页 R8 架式打包 + LRU 页淘汰）----
    // 页策略：常规字形放活跃页（glyph_page_size_ 见方，架式游标推进）；放不下即开新页；
    // 页数达 AURORA_GLYPH_PAGE_CAP 后改为淘汰最久未用页（清其槽位、复位游标，纹理对象
    // 复用——槽位重排覆盖旧内容，无需清除）。淘汰/换页前先 flush：待提交批可能仍引用
    // 该页上的字形（与纹理缓存淘汰同因）。超大字形开 AURORA_GLYPH_PAGE_MAX 以内专用页。
    auto new_glyph_page(int w, int h, bool color) -> int {
        GlyphPage page;
        GLuint_ tex = 0;
        gl.gen_textures(1, &tex);
        page.tex = tex;
        page.w = w;
        page.h = h;
        page.color = color;
        gl.bind_texture(TEXTURE_2D, tex);
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MIN_FILTER, static_cast<GLint_>(NEAREST));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MAG_FILTER, static_cast<GLint_>(NEAREST));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_S, static_cast<GLint_>(CLAMP_TO_EDGE));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_T, static_cast<GLint_>(CLAMP_TO_EDGE));
        gl.pixel_store_i(UNPACK_ALIGNMENT, 1);
        gl.tex_image_2d(TEXTURE_2D, 0, static_cast<GLint_>(color ? RGBA8 : R8), w, h, 0, color ? RGBA : RED,
                        UNSIGNED_BYTE, nullptr);
        check_error("new_glyph_page");
        if (failed) {
            return -1;
        }
        glyph_pages.push_back(page);
        return static_cast<int>(glyph_pages.size()) - 1;
    }

    [[nodiscard]] auto glyph_page_bytes(const GlyphPage &pg) const -> std::size_t {
        const std::size_t px = static_cast<std::size_t>(pg.w) * static_cast<std::size_t>(pg.h);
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

    // 淘汰指定池（灰 / 彩）最久未用页：先 flush，清其槽位、删纹理并从页表移除。
    auto evict_glyph_page(bool color) -> bool {
        std::size_t victim = glyph_pages.size();
        for (std::size_t i = 0; i < glyph_pages.size(); ++i) {
            if (glyph_pages[i].color != color) {
                continue;
            }
            if (victim == glyph_pages.size() || glyph_pages[i].lru < glyph_pages[victim].lru) {
                victim = i;
            }
        }
        if (victim == glyph_pages.size()) {
            return false;
        }
        // 先 flush：待提交批可能引用该页上的字形，保证已发射字形采样到原位图。
        flush_batch();
        const GLuint_ victim_tex = glyph_pages[victim].tex;
        std::erase_if(glyph_slots, [victim_tex](const auto &kv) { return kv.second.tex == victim_tex; });
        if (victim_tex != 0) {
            gl.delete_textures(1, &victim_tex);
        }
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
    auto spawn_glyph_page(int w, int h, bool color) -> int {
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

    // 取字形槽位；未命中即放置上传。返回空矩形（w/h ≤ 0）= 无需绘制
    // （空位图字形、pitch 不满足紧凑契约或超出 AURORA_GLYPH_PAGE_MAX 的异常大字形）。
    auto acquire_glyph_slot(std::uint64_t glyph_key, const render::GlyphAtlas::Entry &e) -> GlyphSlotRect {
        const auto it = glyph_slots.find(glyph_key);
        if (it != glyph_slots.end()) {
            // 命中：刷新所在页 LRU。
            const GLuint_ tex = it->second.tex;
            for (GlyphPage &pg : glyph_pages) {
                if (pg.tex == tex) {
                    pg.lru = ++glyph_lru_clock;
                    break;
                }
            }
            return it->second;
        }
        // 空字形（空格等）：位图为空，无需图集槽位（发射核心照常推进 pen）。
        if (e.width <= 0 || e.rows <= 0 || e.buf.empty()) {
            return GlyphSlotRect{};
        }
        const bool color = e.mode == render::GlyphAtlas::Mode::Color;
        const int w = e.width;
        const int h = e.rows;
        // 彩色条目要求紧凑行距 width×4（BGRA 4 字节/像素）；FreeType 契约只保证 pitch ≥，
        // 不满足则按超大字形失败口径放弃该字形、pen 照常推进（不越界读）。
        if (color && e.pitch != w * 4) {
            return GlyphSlotRect{};
        }
        const int side = glyph_page_size;
        int &active = color ? active_color_page : active_glyph_page;
        // 超大字形：开专用页（pow2 上限 AURORA_GLYPH_PAGE_MAX）；仍放不下则放弃。
        if (w > side || h > side) {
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
        // 架式放置：行满换行，页满换页。
        if (pg->pack_x + w > pg->w) {
            pg->pack_x = 0;
            pg->pack_y += pg->pack_row_h;
            pg->pack_row_h = 0;
        }
        if (pg->pack_y + h > pg->h) {
            active = spawn_glyph_page(side, side, color);
            if (active < 0) {
                return GlyphSlotRect{};
            }
            pg = &glyph_pages[static_cast<std::size_t>(active)];  // 重取（push 可能重分配）
            if (w > pg->w || h > pg->h || pg->pack_x + w > pg->w) {
                return GlyphSlotRect{};  // 换页后仍放不下（异常大字形），放弃
            }
        }
        const GlyphSlotRect slot{.tex = pg->tex,
                                 .x = pg->pack_x,
                                 .y = pg->pack_y,
                                 .w = w,
                                 .h = h,
                                 .u0 = static_cast<float>(pg->pack_x) / static_cast<float>(pg->w),
                                 .v0 = static_cast<float>(pg->pack_y) / static_cast<float>(pg->h),
                                 .u1 = static_cast<float>(pg->pack_x + w) / static_cast<float>(pg->w),
                                 .v1 = static_cast<float>(pg->pack_y + h) / static_cast<float>(pg->h)};
        gl.bind_texture(TEXTURE_2D, pg->tex);
        gl.pixel_store_i(UNPACK_ALIGNMENT, 1);
        // 字节原样直传（彩色 BGRA 行宽 width×4 原序），由片元 .bgra swizzle 还原。
        gl.tex_sub_image_2d(TEXTURE_2D, 0, slot.x, slot.y, w, h, color ? RGBA : RED, UNSIGNED_BYTE, e.buf.data());
        check_error("acquire_glyph_slot");
        if (failed) {
            return GlyphSlotRect{};
        }
        pg->pack_x += w;
        pg->pack_row_h = std::max(pg->pack_row_h, h);
        pg->lru = ++glyph_lru_clock;
        glyph_slots.emplace(glyph_key, slot);
        return slot;
    }

    // ---- 帧缓冲尺寸管理 ----
    auto ensure_framebuffer(int w, int h) -> bool {
        if (w == device_w && h == device_h && msaa_fbo != 0) {
            return true;
        }
        if (msaa_fbo == 0) {
            GLuint_ fbo = 0;
            gl.gen_framebuffers(1, &fbo);
            msaa_fbo = fbo;
            GLuint_ rb = 0;
            gl.gen_renderbuffers(1, &rb);
            msaa_rb = rb;
            GLuint_ rfbo = 0;
            gl.gen_framebuffers(1, &rfbo);
            resolve_fbo = rfbo;
            GLuint_ tex = 0;
            gl.gen_textures(1, &tex);
            resolve_tex = tex;
            GLuint_ tfbo = 0;
            gl.gen_framebuffers(1, &tfbo);
            temp_fbo = tfbo;
            GLuint_ ttex = 0;
            gl.gen_textures(1, &ttex);
            temp_tex = ttex;
        }
        gl.bind_renderbuffer(RENDERBUFFER, msaa_rb);
        gl.renderbuffer_storage_multisample(RENDERBUFFER, AURORA_MSAA_SAMPLES, RGBA8, w, h);
        gl.bind_framebuffer(FRAMEBUFFER, msaa_fbo);
        gl.framebuffer_renderbuffer(FRAMEBUFFER, COLOR_ATTACHMENT0, RENDERBUFFER, msaa_rb);
        if (gl.check_framebuffer_status(FRAMEBUFFER) != FRAMEBUFFER_COMPLETE) {
            AURORA_LOG_ERROR("gpu-gl", "MSAA framebuffer incomplete (", w, "x", h, ")");
            failed = true;
            return false;
        }
        // resolve 目标：普通纹理 FBO（效果管线采样与 read_pixels 依赖）
        gl.pixel_store_i(UNPACK_ALIGNMENT, 1);
        gl.bind_texture(TEXTURE_2D, resolve_tex);
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MIN_FILTER, static_cast<GLint_>(LINEAR));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MAG_FILTER, static_cast<GLint_>(LINEAR));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_S, static_cast<GLint_>(CLAMP_TO_EDGE));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_T, static_cast<GLint_>(CLAMP_TO_EDGE));
        gl.tex_image_2d(TEXTURE_2D, 0, static_cast<GLint_>(RGBA8), w, h, 0, RGBA, UNSIGNED_BYTE, nullptr);
        gl.bind_framebuffer(FRAMEBUFFER, resolve_fbo);
        gl.framebuffer_texture_2d(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, resolve_tex, 0);
        if (gl.check_framebuffer_status(FRAMEBUFFER) != FRAMEBUFFER_COMPLETE) {
            AURORA_LOG_ERROR("gpu-gl", "resolve framebuffer incomplete (", w, "x", h, ")");
            failed = true;
            return false;
        }
        // 效果 ping-pong 中转纹理（画布同尺寸；Blur/Blend/Mask pass 的采样/回写缓冲）
        gl.bind_texture(TEXTURE_2D, temp_tex);
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MIN_FILTER, static_cast<GLint_>(LINEAR));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MAG_FILTER, static_cast<GLint_>(LINEAR));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_S, static_cast<GLint_>(CLAMP_TO_EDGE));
        gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_T, static_cast<GLint_>(CLAMP_TO_EDGE));
        gl.tex_image_2d(TEXTURE_2D, 0, static_cast<GLint_>(RGBA8), w, h, 0, RGBA, UNSIGNED_BYTE, nullptr);
        gl.bind_framebuffer(FRAMEBUFFER, temp_fbo);
        gl.framebuffer_texture_2d(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, temp_tex, 0);
        if (gl.check_framebuffer_status(FRAMEBUFFER) != FRAMEBUFFER_COMPLETE) {
            AURORA_LOG_ERROR("gpu-gl", "effect framebuffer incomplete (", w, "x", h, ")");
            failed = true;
            return false;
        }
        gl.bind_framebuffer(FRAMEBUFFER, msaa_fbo);
        // 视口随画布（效果 pass 与常规批共用同一全局视口）
        gl.viewport(0, 0, w, h);
        device_w = w;
        device_h = h;
        msaa_dirty = true;  // 尺寸变化后 resolve 内容作废
        // 逻辑画布尺寸（NDC 映射与裁剪基准）：随 scale 换算
        check_error("ensure_framebuffer");
        return !failed;
    }

    [[nodiscard]] auto logical_w() const -> float {
        // 层重定向中：逻辑尺寸为层自身（NDC / 裁剪 / 效果区域均以层为基准）。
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

    // ---- 常驻流式纹理槽（specification/03 §8.7）----
    // 固定槽复用：不走 content_hash 缓存、不参与 AURORA_IMAGE_CACHE_CAP 淘汰；直色上传
    // （无 CPU 预乘，采样期片元一乘），按 stream_version 增量 sub-upload。
    struct StreamSlot {
        int width = 0;
        int height = 0;
        std::uint64_t version = 0;  // 已上传内容对应的流式版本
        GLuint_ tex = 0;
    };

    std::unordered_map<std::uint64_t, StreamSlot> stream_slots;

    /// @brief 取流式槽（不存在则建槽；尺寸变化就地重定义存储）。失败返回 nullptr。
    auto ensure_stream_slot(std::uint64_t stream_key, int width, int height) -> StreamSlot * {
        if (stream_key == 0 || width <= 0 || height <= 0 || failed) {
            return nullptr;
        }
        auto it = stream_slots.find(stream_key);
        if (it == stream_slots.end()) {
            GLuint_ tex = 0;
            gl.gen_textures(1, &tex);
            gl.bind_texture(TEXTURE_2D, tex);
            gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MIN_FILTER, static_cast<GLint_>(LINEAR));
            gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MAG_FILTER, static_cast<GLint_>(LINEAR));
            gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_S, static_cast<GLint_>(CLAMP_TO_EDGE));
            gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_T, static_cast<GLint_>(CLAMP_TO_EDGE));
            gl.pixel_store_i(UNPACK_ALIGNMENT, 1);
            gl.tex_image_2d(TEXTURE_2D, 0, RGBA8, width, height, 0, RGBA, UNSIGNED_BYTE, nullptr);
            check_error("stream-alloc");
            if (failed || tex == 0) {
                if (tex != 0) {
                    gl.delete_textures(1, &tex);
                }
                return nullptr;
            }
            it =
                stream_slots.emplace(stream_key, StreamSlot{.width = width, .height = height, .version = 0, .tex = tex})
                    .first;
        } else if (it->second.width != width || it->second.height != height) {
            // 尺寸变化：先落地可能引用旧存储的待提交批，再就地重定义。
            flush_batch();
            gl.bind_texture(TEXTURE_2D, it->second.tex);
            gl.pixel_store_i(UNPACK_ALIGNMENT, 1);
            gl.tex_image_2d(TEXTURE_2D, 0, RGBA8, width, height, 0, RGBA, UNSIGNED_BYTE, nullptr);
            check_error("stream-resize");
            if (failed) {
                return nullptr;
            }
            it->second.width = width;
            it->second.height = height;
            it->second.version = 0;
        }
        return &it->second;
    }

    // ---- GPU 层缓存（FBO 常驻层纹理；specification/03 §8.7）----
    struct LayerEntry {
        GLuint_ fbo = 0;
        GLuint_ tex = 0;
        GLuint_ aux_fbo = 0;  // 层内效果（Blur/Blend/Mask）的采样拷贝（惰性分配）
        GLuint_ aux_tex = 0;
        int width = 0;  // 设备像素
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
    bool native_surface_ext = false;  // 原生表面扩展探测结果（仅诊断；能力位恒 false）
    bool native_import_warned = false;  // import_native_surface 回退告警只发一次

    /// @brief 建 / 调整层附件（纹理 + FBO）。NEAREST：层合成与软件位图 floor 采样同语义。
    auto create_layer_attachment(GLuint_ *fbo, GLuint_ *tex, int width, int height, const char *where) -> bool {
        if (*fbo == 0) {
            GLuint_ f = 0;
            GLuint_ t = 0;
            gl.gen_framebuffers(1, &f);
            gl.gen_textures(1, &t);
            gl.bind_texture(TEXTURE_2D, t);
            gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MIN_FILTER, static_cast<GLint_>(NEAREST));
            gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MAG_FILTER, static_cast<GLint_>(NEAREST));
            gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_S, static_cast<GLint_>(CLAMP_TO_EDGE));
            gl.tex_parameter_i(TEXTURE_2D, TEXTURE_WRAP_T, static_cast<GLint_>(CLAMP_TO_EDGE));
            *fbo = f;
            *tex = t;
        } else {
            gl.bind_texture(TEXTURE_2D, *tex);
        }
        gl.pixel_store_i(UNPACK_ALIGNMENT, 1);
        gl.tex_image_2d(TEXTURE_2D, 0, RGBA8, width, height, 0, RGBA, UNSIGNED_BYTE, nullptr);
        gl.bind_framebuffer(FRAMEBUFFER, *fbo);
        gl.framebuffer_texture_2d(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, *tex, 0);
        if (gl.check_framebuffer_status(FRAMEBUFFER) != FRAMEBUFFER_COMPLETE) {
            AURORA_LOG_ERROR("gpu-gl", "Layer framebuffer incomplete (layer attachment incomplete)");
            failed = true;
            return false;
        }
        check_error(where);
        return !failed;
    }

    /// @brief 把层当前内容拷贝到层 aux 采样纹理（层内效果读侧，避免反馈环）。
    auto copy_layer_to_aux(LayerEntry &entry) -> bool {
        if ((entry.aux_fbo == 0) &&
            (!create_layer_attachment(&entry.aux_fbo, &entry.aux_tex, entry.width, entry.height, "layer-aux"))) {
            return false;
        }

        flush_batch();
        gl.bind_framebuffer(READ_FRAMEBUFFER, entry.fbo);
        gl.bind_framebuffer(DRAW_FRAMEBUFFER, entry.aux_fbo);
        gl.blit_framebuffer(0, 0, entry.width, entry.height, 0, 0, entry.width, entry.height, COLOR_BUFFER_BIT,
                            static_cast<GLint_>(NEAREST));
        check_error("layer-aux-blit");
        return !failed;
    }

    // ---- 顶点发射 ----
    auto ensure_ibo(std::uint32_t quads) -> void {
        if (quads <= ibo_quads) {
            return;
        }
        const std::uint32_t want = quads * 2 < 4096 ? 4096 : quads * 2;
        // 增量追加：thread_local 模式跨帧保留，只补新生 quad 段（整体重传
        // buffer_data，孤儿化重分配，流式用法标准姿势）。
        thread_local std::vector<GLuint_> pattern;
        pattern.reserve(static_cast<std::size_t>(want) * 6);
        for (std::uint32_t q = ibo_quads; q < want; ++q) {
            const GLuint_ b = q * 4;
            pattern.insert(pattern.end(), {b, b + 1, b + 2, b + 2, b + 3, b});
        }
        gl.bind_buffer(ELEMENT_ARRAY_BUFFER, ibo);
        gl.buffer_data(ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr_>(pattern.size() * sizeof(GLuint_)), pattern.data(),
                       STATIC_DRAW);
        ibo_quads = want;
    }

    static auto bake_alpha(Color c, double a) -> Color {
        const double scaled = static_cast<double>(c.a) * a;
        c.a = static_cast<std::uint8_t>(scaled < 0.0 ? 0 : (scaled > 255.0 ? 255 : scaled + 0.5));
        return c;
    }

    auto push_quad(float x0, float y0, float x1, float y1, Color c) -> void {
        push_quad_uv(x0, y0, x1, y1, 0.0F, 0.0F, 1.0F, 1.0F, c);
    }

    auto push_quad_uv(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Color c) -> void {
        const Vertex base[4] = {
            Vertex{.x = x0, .y = y0, .u = u0, .v = v0, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x1, .y = y0, .u = u1, .v = v0, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x1, .y = y1, .u = u1, .v = v1, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x0, .y = y1, .u = u0, .v = v1, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
        };
        // 以「首指针 + 常量 4 顶点」追加一个四边形顶点块，与 std::copy 区间写法等价
        // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
        verts.insert(verts.end(), base, base + 4);
    }

    /// @brief 追加一个三角形（以末点复重的退化 quad 表达：索引模式 0,1,2,2,3,0 的
    /// 第二个三角形退化为零面积，不产生可见像素）。
    auto push_tri(float x0, float y0, float x1, float y1, float x2, float y2, Color c) -> void {
        const Vertex base[4] = {
            Vertex{.x = x0, .y = y0, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x1, .y = y1, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x2, .y = y2, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
            Vertex{.x = x2, .y = y2, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
        };
        // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
        verts.insert(verts.end(), base, base + 4);
    }

    auto begin_batch(const BatchKey &k) -> void {
        if (key_active && !(key == k)) {  // NOLINT
            flush_batch();
        }
        key = k;
        key_active = true;
    }

    auto flush_batch() -> void {
        if (verts.empty()) {
            return;
        }
        const bool is_border = key.pipeline == Pipeline::Border;
        const bool is_grad = key.pipeline == Pipeline::Grad;
        const bool is_image = key.pipeline == Pipeline::Image;
        const bool is_text = key.pipeline == Pipeline::Text || key.pipeline == Pipeline::TextColor;
        GLuint_ program = program_solid;
        GLint_ u_logical = solid_u_logical;
        GLint_ u_clip = solid_u_clip;
        GLint_ u_ctl = solid_u_clip_ctl;
        switch (key.pipeline) {
            case Pipeline::Border:
                program = program_border;
                u_logical = border_u_logical;
                u_clip = border_u_clip;
                u_ctl = border_u_clip_ctl;
                break;
            case Pipeline::Grad:
                program = program_grad;
                u_logical = grad_u_logical;
                u_clip = grad_u_clip;
                u_ctl = grad_u_clip_ctl;
                break;
            case Pipeline::Image:
                program = program_image;
                u_logical = image_u_logical;
                u_clip = image_u_clip;
                u_ctl = image_u_clip_ctl;
                break;
            case Pipeline::Text:
                program = program_text;
                u_logical = text_u_logical;
                u_clip = text_u_clip;
                u_ctl = text_u_clip_ctl;
                break;
            case Pipeline::TextColor:
                program = program_text_color;
                u_logical = tc_u_logical;
                u_clip = tc_u_clip;
                u_ctl = tc_u_clip_ctl;
                break;
            case Pipeline::Shadow:
                program = program_shadow;
                u_logical = shadow_u_logical;
                u_clip = shadow_u_clip;
                u_ctl = shadow_u_clip_ctl;
                break;
            case Pipeline::ShadowSdf:
                program = program_shadow_sdf;
                u_logical = sdf_u_logical;
                u_clip = sdf_u_clip;
                u_ctl = sdf_u_clip_ctl;
                break;
            case Pipeline::BorderGrad:
                program = program_border_grad;
                u_logical = bg_u_logical;
                u_clip = bg_u_clip;
                u_ctl = bg_u_clip_ctl;
                break;
            case Pipeline::Ellipse:
                program = program_ellipse;
                u_logical = ell_u_logical;
                u_clip = ell_u_clip;
                u_ctl = ell_u_clip_ctl;
                break;
            case Pipeline::Solid:
            default:
                break;
        }
        gl.use_program(program);
        gl.uniform2f(u_logical, logical_w(), logical_h());
        // 裁剪 uniform（栈顶 = 各层矩形交集，语义与 Painter::push_clip 一致）
        const ClipState &clip = key.clip;
        gl.uniform4f(u_clip, clip.rect.origin.x, clip.rect.origin.y, clip.rect.size.width, clip.rect.size.height);
        gl.uniform3f(u_ctl, clip.radius, clip.on ? 1.0F : 0.0F, clip.aa ? 1.0F : 0.0F);
        if (is_border) {
            gl.uniform4f(border_u_shape_box, key.shape_cx, key.shape_cy, key.shape_hw, key.shape_hh);
            gl.uniform2f(border_u_border, key.border_radius, key.border_width);
        }
        if (is_grad) {
            // LUT 绑定到纹理单元 0（采样器 uniform 一次设 0；纹理名随批 key 变化即断批重绑）。
            gl.active_texture(TEXTURE0);
            gl.bind_texture(TEXTURE_2D, key.grad_lut);
            gl.uniform1i(grad_u_lut, 0);
            gl.uniform2f(grad_u_ga, key.grad_ax, key.grad_ay);
            gl.uniform2f(grad_u_gb, key.grad_bx, key.grad_by);
            gl.uniform1f(grad_u_gr, key.grad_r);
            gl.uniform1i(grad_u_radial, key.grad_radial ? 1 : 0);
        }
        if (is_image) {
            gl.active_texture(TEXTURE0);
            gl.bind_texture(TEXTURE_2D, key.image_tex);
            gl.uniform1i(image_u_tex, 0);
            gl.uniform1i(image_u_pma, key.pma_in_shader ? 1 : 0);
            // 采样模式随批切换（DrawImage 双线性 / Composite 逐像素取样）——纹理参数是
            // 纹理对象状态，同纹理可能被两种管线复用，flush 时显式设定消除跨批残留。
            const auto filter = static_cast<GLint_>(key.nearest_filter ? NEAREST : LINEAR);
            gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MIN_FILTER, filter);
            gl.tex_parameter_i(TEXTURE_2D, TEXTURE_MAG_FILTER, filter);
        }
        if (is_text) {
            gl.active_texture(TEXTURE0);
            gl.bind_texture(TEXTURE_2D, key.glyph_atlas_tex);
            gl.uniform1i(key.pipeline == Pipeline::TextColor ? tc_u_atlas : text_u_atlas, 0);
        }
        const float s = scale > 0.0F ? scale : 1.0F;
        if (key.pipeline == Pipeline::ShadowSdf) {
            gl.uniform4f(sdf_u_shape, key.shape_cx, key.shape_cy, key.shape_hw, key.shape_hh);
            gl.uniform4f(sdf_u_sdf, key.sdf_radius, key.sdf_blur, key.sdf_inner, 0.0F);
            gl.uniform1f(sdf_u_scale, s);
        }
        if (key.pipeline == Pipeline::BorderGrad) {
            gl.active_texture(TEXTURE0);
            gl.bind_texture(TEXTURE_2D, key.grad_lut);
            gl.uniform1i(bg_u_lut, 0);
            gl.uniform4f(bg_u_shape_box, key.shape_cx, key.shape_cy, key.shape_hw, key.shape_hh);
            gl.uniform4f(bg_u_bg, key.border_radius, key.border_width, key.grad_ax, key.grad_ay);
            gl.uniform4f(bg_u_gaxis, key.grad_cx, key.grad_cy, key.grad_inv_extent, 0.0F);
            gl.uniform1f(bg_u_scale, s);
        }
        if (key.pipeline == Pipeline::Ellipse) {
            gl.uniform4f(ell_u_ellipse, key.shape_cx, key.shape_cy, key.shape_hw, key.shape_hh);
            gl.uniform1f(ell_u_stroke, key.ellipse_stroke);
            gl.uniform1f(ell_u_scale, s);
        }
        if (key.blend_off) {
            gl.disable(BLEND);
        } else {
            gl.enable(BLEND);
            // 混合函数逐批设置（直色 src-over vs PMA 全量 src-over；GL 全局态跨批残留）。
            if (key.blend_pma) {
                gl.blend_func_separate(ONE, ONE_MINUS_SRC_ALPHA, ONE, ONE_MINUS_SRC_ALPHA);
            } else {
                gl.blend_func_separate(SRC_ALPHA, ONE_MINUS_SRC_ALPHA, ONE, ONE_MINUS_SRC_ALPHA);
            }
        }
        gl.bind_vertex_array(vao);
        gl.bind_buffer(ARRAY_BUFFER, vbo);
        gl.buffer_data(ARRAY_BUFFER, static_cast<GLsizeiptr_>(verts.size() * sizeof(Vertex)), verts.data(),
                       STREAM_DRAW);
        ensure_ibo(static_cast<std::uint32_t>(verts.size() / 4));
        gl.draw_elements(TRIANGLES, static_cast<GLsizei_>(verts.size() / 4 * 6), UNSIGNED_INT, nullptr);
        stats.draw_calls++;
        stats.vertices += static_cast<std::uint32_t>(verts.size());
        verts.clear();
        if (layer_stack.empty()) {
            msaa_dirty = true;  // 主目标内容已变：效果采样前置与后续 resolve 需刷新（层重定向不触及 MSAA）
        }
        check_error("flush");
    }

    // ---- 效果 pass 机制（BlurRegion/BlendRegion/MaskRegion：读已绘内容 → 回写画布）----
    // 已绘内容位于 MSAA 渲染缓冲（不可采样），效果 pass 前先 resolve 成 resolve 纹理。
    // msaa_dirty 门控：同帧连续效果只在内容变化后重新 resolve，避免重复 blit。

    /// 效果前置：待提交批先落 MSAA，再把 MSAA 内容 resolve 成可采样纹理（脏时才 blit）。
    auto flush_and_resolve() -> void {
        flush_batch();
        if (!msaa_dirty) {
            return;
        }
        gl.bind_framebuffer(READ_FRAMEBUFFER, msaa_fbo);
        gl.bind_framebuffer(DRAW_FRAMEBUFFER, resolve_fbo);
        gl.blit_framebuffer(0, 0, device_w, device_h, 0, 0, device_w, device_h, COLOR_BUFFER_BIT, NEAREST);
        check_error("effect-resolve");
        msaa_dirty = false;
    }

    auto bind_sample_tex(GLuint_ tex) const -> void {
        gl.active_texture(TEXTURE0);
        gl.bind_texture(TEXTURE_2D, tex);
    }

    /// 效果 pass 单 quad 即时绘制（不经批系统：专用程序 + 直写替换语义，混合由调用方禁用）。
    /// 坐标为逻辑 dp；uv 为画布归一化采样矩形（blend/mask 经 v_uv 采样，blur 在片元内用
    /// 绝对设备坐标计算采样，v_uv 传入保持顶点形状一致）。
    auto draw_effect_quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1) -> void {
        const Vertex base[4] = {
            Vertex{.x = x0, .y = y0, .u = u0, .v = v0, .r = 255, .g = 255, .b = 255, .a = 255},
            Vertex{.x = x1, .y = y0, .u = u1, .v = v0, .r = 255, .g = 255, .b = 255, .a = 255},
            Vertex{.x = x1, .y = y1, .u = u1, .v = v1, .r = 255, .g = 255, .b = 255, .a = 255},
            Vertex{.x = x0, .y = y1, .u = u0, .v = v1, .r = 255, .g = 255, .b = 255, .a = 255},
        };
        gl.bind_vertex_array(vao);
        gl.bind_buffer(ARRAY_BUFFER, vbo);
        gl.buffer_data(ARRAY_BUFFER, static_cast<GLsizeiptr_>(sizeof(base)), base, STREAM_DRAW);
        ensure_ibo(1);
        gl.draw_elements(TRIANGLES, 6, UNSIGNED_INT, nullptr);
        stats.draw_calls++;
        stats.vertices += 4;
    }

    /// 区域效果共享的物理像素区域换算：floor/ceil + 当前绘制目标钳制（同软件三原语；
    /// 层重定向中区域坐标为层局部，钳制基准 = 层尺寸）。
    /// 返回 false = 空区域（调用方直接跳过，同软件提前返回）。
    [[nodiscard]] auto effect_region_px(const Rect &region, int &rx0, int &ry0, int &rx1, int &ry1) const -> bool {
        const float s = scale > 0.0F ? scale : 1.0F;
        rx0 = std::max(0, static_cast<int>(std::floor(region.origin.x * s)));
        ry0 = std::max(0, static_cast<int>(std::floor(region.origin.y * s)));
        rx1 = std::min(target_w(), static_cast<int>(std::ceil((region.origin.x + region.size.width) * s)));
        ry1 = std::min(target_h(), static_cast<int>(std::ceil((region.origin.y + region.size.height) * s)));
        return rx1 > rx0 && ry1 > ry0;
    }

    // ---- 命令翻译 ----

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

    // NOLINTNEXTLINE(readability-function-size): 集中式命令翻译表，分支与 CmdKind 一对一，拆分破坏审计对应
    void translate(const DrawCmd &cmd, const CmdData &data, const RhiCapabilities &caps) {
        switch (cmd.kind) {
            case CmdKind::FillRect: {
                BatchKey k{};
                k.pipeline = Pipeline::Solid;
                k.clip = effective_clip();
                begin_batch(k);
                push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                          cmd.bounds.origin.y + cmd.bounds.size.height, bake_alpha(cmd.color, alpha));
                break;
            }
            case CmdKind::ClearRect: {
                // 语义：区域归零（RGBA 全零，不走混合、不受裁剪/alpha 影响）——镜像 Painter::clear_rect。
                BatchKey k{};
                k.pipeline = Pipeline::Solid;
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
                k.pipeline = Pipeline::Solid;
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
                k.pipeline = Pipeline::Solid;
                k.clip = effective_clip();
                begin_batch(k);
                const Color c = bake_alpha(cmd.color, alpha);
                const Vertex base[4] = {
                    Vertex{.x = ax + nx, .y = ay + ny, .u = 0.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = bx + nx, .y = by + ny, .u = 1.0F, .v = 0.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = bx - nx, .y = by - ny, .u = 1.0F, .v = 1.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                    Vertex{.x = ax - nx, .y = ay - ny, .u = 0.0F, .v = 1.0F, .r = c.r, .g = c.g, .b = c.b, .a = c.a},
                };
                // 以「首指针 + 常量 4 顶点」追加一个四边形顶点块，与 std::copy 区间写法等价
                // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
                verts.insert(verts.end(), base, base + 4);
                break;
            }
            case CmdKind::Polyline: {
                if (data.points == nullptr || data.points->size() < 2 || cmd.f0 <= 0.0F || cmd.color.a == 0) {
                    break;
                }
                const float hw = cmd.f0 * 0.5F;
                BatchKey k{};
                k.pipeline = Pipeline::Solid;
                k.clip = effective_clip();
                begin_batch(k);
                const Color c = bake_alpha(cmd.color, alpha);
                // 首版降级：逐段方头 quad（与 DrawLine 同形）+ 顶点方形帽近似软件的 round join/cap。
                // 顶点处会二次合成（半透明系列呈串珠），与软件真 SDF 不逐位一致——
                // GPU 与软件的逐位对齐由后续「容差 golden」阶梯收口，本波只保证结构正确。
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
                    // 以「首指针 + 常量 4 顶点」追加一个四边形顶点块，与 std::copy 区间写法等价
                    // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
                    verts.insert(verts.end(), quad, quad + 4);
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
                // 有向面积定绕向：耳切只在一致绕向下判定凸角，符号翻转时反转判据。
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
                k.pipeline = Pipeline::Solid;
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
                k.pipeline = Pipeline::Solid;
                k.clip = effective_clip();
                begin_batch(k);
                const Color c = bake_alpha(cmd.color, alpha);
                // 首版降级：把（环）扇按角度细分为梯形 quad，以弦逼近弧（无 SDF 羽化）。
                // 与软件 SDF 不逐位一致，同 Polyline 归后续容差 golden 阶梯。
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
                    // 以「首指针 + 常量 4 顶点」追加一个四边形顶点块，与 std::copy 区间写法等价
                    // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
                    verts.insert(verts.end(), quad, quad + 4);
                }
                break;
            }
            case CmdKind::RoundedBorder: {
                if (cmd.f1 <= 0.0F || cmd.color.a == 0 || cmd.bounds.size.width <= 0.0F ||
                    cmd.bounds.size.height <= 0.0F) {
                    break;
                }
                BatchKey k{};
                k.pipeline = Pipeline::Border;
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
                // GPU 层缓存（specification/03 §8.7）：重定向到 FBO 常驻层纹理。层键缺席
                // / 尺寸变化时（重）分配；随后清空层内裁剪栈（层局部坐标），全局 alpha 保持
                // （子树命令自带绝对 SetAlpha，与 DL 语义一致）。
                const std::uint64_t lkey = cmd.aux_key;
                if (lkey == 0 || failed) {
                    break;
                }
                const float s = scale > 0.0F ? scale : 1.0F;
                const int lw = std::max(1, static_cast<int>(std::lround(cmd.bounds.size.width * s)));
                const int lh = std::max(1, static_cast<int>(std::lround(cmd.bounds.size.height * s)));
                LayerEntry &entry = layer_cache[lkey];
                if (entry.width != lw || entry.height != lh) {
                    // 尺寸变化：层与 aux 采样拷贝一并重定义；待提交批可能引用旧层纹理，先落地。
                    flush_batch();
                    if (entry.aux_fbo != 0) {
                        gl.delete_framebuffers(1, &entry.aux_fbo);
                        gl.delete_textures(1, &entry.aux_tex);
                        entry.aux_fbo = 0;
                        entry.aux_tex = 0;
                    }
                    if (!create_layer_attachment(&entry.fbo, &entry.tex, lw, lh, "layer-alloc")) {
                        layer_cache.erase(lkey);
                        break;
                    }
                    entry.width = lw;
                    entry.height = lh;
                } else {
                    flush_batch();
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
                gl.bind_framebuffer(FRAMEBUFFER, entry.fbo);
                gl.viewport(0, 0, lw, lh);
                gl.clear_color(0.0F, 0.0F, 0.0F, 0.0F);
                gl.clear(COLOR_BUFFER_BIT);
                clip_stack.clear();  // 层局部坐标：外部裁剪不带入（合成时经 DrawLayer 批裁剪）
                break;
            }
            case CmdKind::EndLayer: {
                // 层内容落盘，恢复重定向前的目标与状态（裁剪栈 / alpha）。
                if (layer_stack.empty()) {
                    break;  // 防御：不配对的 EndLayer
                }
                flush_batch();
                const LayerFrame frame = std::move(layer_stack.back());
                layer_stack.pop_back();
                clip_stack = frame.saved_clip;
                alpha = frame.saved_alpha;
                gl.bind_framebuffer(FRAMEBUFFER, msaa_fbo);
                gl.viewport(0, 0, device_w, device_h);
                break;
            }
            case CmdKind::DrawLayer: {
                // 层合成：常驻层纹理按放置矩阵上屏（直色 src-over 语义 + NEAREST 采样）。
                const auto it = layer_cache.find(cmd.aux_key);
                if (it == layer_cache.end() || it->second.fbo == 0) {
                    // 冷存储未命中（后端重建等）：本帧跳过并整体失效层代际，下帧重录自愈。
                    if (!layer_miss_warned) {
                        AURORA_LOG_WARN("gpu-gl",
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
                k.pipeline = Pipeline::Image;
                k.clip = effective_clip();
                k.nearest_filter = true;  // 与软件位图 floor 采样同语义
                k.image_tex = entry.tex;  // 层纹理为画布同构直色内容：非 PMA 混合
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
                // 以「首指针 + 常量 4 顶点」追加一个四边形顶点块，与 std::copy 区间写法等价
                // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
                verts.insert(verts.end(), quad, quad + 4);
                break;
            }
            case CmdKind::DrawText: {
                // 与 software_rhi 同形的数据契约；缺文本/字体直接跳过（录制方恒带 font_idx，
                // 正常路径不会触发）。空色不绘（软件同契约）。
                if (data.text == nullptr || data.font == nullptr || data.text->empty() || cmd.color.a == 0 || failed) {
                    break;
                }
                const render::TextLayoutOpts opts =
                    render::decode_text_layout(cmd, data.text_chain != nullptr ? *data.text_chain : std::string{});
                // 软件路径同源：FontEngine 全程物理像素语义；DrawCmd.bounds 为逻辑 dp，原点先换算。
                const float origin_x = cmd.bounds.origin.x * scale;
                const float origin_y = cmd.bounds.origin.y * scale;
                const ClipState clip = effective_clip();
                // aa 恒 Supersample：GPU v1 容差决策——LCD 子像素着色依赖精确的 RGB 条纹布局，
                // 降级灰度保证颜色安全（设计文档 §5 DrawText 行）。
                const bool ok = render::emit_text_glyphs(
                    *data.text, *data.font, opts, scale, render::TextAAMode::Supersample, cmd.color, origin_x, origin_y,
                    [this, &clip, &cmd](const render::GlyphAtlas::Entry &entry, render::GlyphAtlas::Mode mode, int dx0,
                                        int dy0, std::uint64_t glyph_key) {
                        // 仅承载 A8 覆盖度与 RGBA8 彩色字形；LCD 子像素不进来（aa 恒 Supersample，
                        // 理论上不会出现）。彩色字形走 TextColor 管线：用字形自身颜色，不乘文字色，
                        // 仅按 v_color.a 缩放（见 codespec/specification/03-layout-render.md §8.2）。
                        if (mode == render::GlyphAtlas::Mode::Lcd) {
                            return;
                        }
                        const bool is_color = mode == render::GlyphAtlas::Mode::Color;
                        // 取槽位可能触发满页 flush/淘汰，须在 begin_batch 之前完成。
                        const GlyphSlotRect slot = acquire_glyph_slot(glyph_key, entry);
                        if (slot.w <= 0 || slot.h <= 0 || failed) {
                            return;
                        }
                        BatchKey k{};
                        k.pipeline = is_color ? Pipeline::TextColor : Pipeline::Text;
                        k.clip = clip;
                        k.glyph_atlas_tex = slot.tex;  // 槽位所在页纹理（跨页文本自然断批）
                        k.blend_pma = is_color;        // 彩色预乘源 → PMA 混合（ONE / ONE_MINUS_SRC_ALPHA）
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
                // 软件端契约：空像素 / 非法维度 / 缓冲不足 w*h*4 直接返回（不变量校验同形）。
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
                // 版本增量 sub-upload（无 PMA 全帧副本、不参与通用缓存淘汰）；版本未变零上传。
                if (img.stream_key != 0) {
                    StreamSlot *slot = ensure_stream_slot(img.stream_key, img.width, img.height);
                    if (slot == nullptr || failed) {
                        break;
                    }
                    if (slot->version != img.stream_version) {
                        flush_batch();  // 版本重定义前落地可能引用旧内容的待提交批
                        gl.bind_texture(TEXTURE_2D, slot->tex);
                        gl.pixel_store_i(UNPACK_ALIGNMENT, 1);
                        gl.tex_sub_image_2d(TEXTURE_2D, 0, 0, 0, img.width, img.height, RGBA, UNSIGNED_BYTE,
                                            img.pixels.data());
                        check_error("stream-update");
                        if (failed) {
                            break;
                        }
                        slot->version = img.stream_version;
                    }
                    BatchKey k{};
                    k.pipeline = Pipeline::Image;
                    k.clip = effective_clip();
                    k.blend_pma = true;  // 片元一乘 PMA → 输出 PMA 语义，混合同静态图
                    k.pma_in_shader = true;  // 直色纹理：PMA 下沉到片元（上传期无 CPU 预乘）
                    k.image_tex = slot->tex;
                    begin_batch(k);
                    push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                              cmd.bounds.origin.y + cmd.bounds.size.height,
                              bake_alpha(Color{255, 255, 255, 255}, alpha));
                    break;
                }
                const GLuint_ tex = acquire_image_tex(img);
                if (tex == 0 || failed) {
                    break;
                }
                BatchKey k{};
                k.pipeline = Pipeline::Image;
                k.clip = effective_clip();
                k.blend_pma = true;
                k.image_tex = tex;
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
                // 软件端退化阈值：物理像素 len_sq < 0.001 → fill_rect(首色)（走实心管线，
                // 含裁剪 + 全局 alpha）；此处同形翻译，scale² 把逻辑长度折算到物理域。
                const float len_sq_phys = ((dx * dx) + (dy * dy)) * scale * scale;
                if (len_sq_phys < 0.001F) {
                    BatchKey k{};
                    k.pipeline = Pipeline::Solid;
                    k.clip = effective_clip();
                    begin_batch(k);
                    push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                              cmd.bounds.origin.y + cmd.bounds.size.height, bake_alpha(data.colors->front(), alpha));
                    break;
                }
                const GLuint_ lut = acquire_lut(*data.colors, *data.stops);
                if (lut == 0 || failed) {
                    break;
                }
                BatchKey k{};
                k.pipeline = Pipeline::Grad;
                k.clip = effective_clip();
                k.grad_ax = ax;
                k.grad_ay = ay;
                k.grad_bx = cmd.pt1.x;
                k.grad_by = cmd.pt1.y;
                k.grad_lut = lut;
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
                const GLuint_ lut = acquire_lut(*data.colors, *data.stops);
                if (lut == 0 || failed) {
                    break;
                }
                BatchKey k{};
                k.pipeline = Pipeline::Grad;
                k.clip = effective_clip();
                k.grad_radial = true;
                k.grad_ax = cmd.pt0.x;
                k.grad_ay = cmd.pt0.y;
                k.grad_r = cmd.f0;
                k.grad_lut = lut;
                begin_batch(k);
                push_quad(cmd.bounds.origin.x, cmd.bounds.origin.y, cmd.bounds.origin.x + cmd.bounds.size.width,
                          cmd.bounds.origin.y + cmd.bounds.size.height, bake_alpha(Color{255, 255, 255, 255}, alpha));
                break;
            }
            case CmdKind::Shadow: {
                // 软件契约：blur ≤ 0 硬阴影 = 偏移矩形实心填充；模糊阴影 = 内部实心 + 外环
                // 距离衰减。GPU 用单个 Shadow quad 覆盖扩展区（内部 dist=0 → 因子 1 = fill，
                // 外部线性衰减），与软件语义同构且一次批提交；扩展区 = blur × 2（软件同形）。
                const Rect shadow_rect{
                    .origin = Point{.x = cmd.bounds.origin.x + cmd.f0, .y = cmd.bounds.origin.y + cmd.f1},
                    .size = cmd.bounds.size};
                if (cmd.f2 <= 0.0F) {
                    BatchKey k{};
                    k.pipeline = Pipeline::Solid;
                    k.clip = effective_clip();
                    begin_batch(k);
                    push_quad(shadow_rect.origin.x, shadow_rect.origin.y, shadow_rect.origin.x + shadow_rect.size.width,
                              shadow_rect.origin.y + shadow_rect.size.height, bake_alpha(cmd.color, alpha));
                    break;
                }
                const float expand = cmd.f2 * 2.0F;
                BatchKey k{};
                k.pipeline = Pipeline::Shadow;
                k.clip = effective_clip();
                k.shadow_cx = shadow_rect.origin.x + (shadow_rect.size.width * 0.5F);
                k.shadow_cy = shadow_rect.origin.y + (shadow_rect.size.height * 0.5F);
                k.shadow_hw = shadow_rect.size.width * 0.5F;
                k.shadow_hh = shadow_rect.size.height * 0.5F;
                k.shadow_blur = cmd.f2;
                begin_batch(k);
                push_quad(shadow_rect.origin.x - expand, shadow_rect.origin.y - expand,
                          shadow_rect.origin.x + shadow_rect.size.width + expand,
                          shadow_rect.origin.y + shadow_rect.size.height + expand, bake_alpha(cmd.color, alpha));
                break;
            }
            case CmdKind::BlurRegion: {
                // 软件契约：radius ≤ 0 直接返回；区域物理像素换算同软件（floor/ceil + 画布钳制），
                // 半径 r = max(1, trunc(radius × scale))。两遍分离 box blur（水平 → 垂直）经
                // resolve → temp → MSAA ping-pong，tap 钳制在区域内（毛玻璃不漏采区外），
                // 回写为直写替换（结果已含源内容），混合禁用。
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
                const float inv_s = 1.0F / s;
                const float lx0 = static_cast<float>(rx0) * inv_s;
                const float ly0 = static_cast<float>(ry0) * inv_s;
                const float lx1 = static_cast<float>(rx1) * inv_s;
                const float ly1 = static_cast<float>(ry1) * inv_s;
                if (!layer_stack.empty()) {
                    // 层内模糊：层内容 blit 到 aux 采样拷贝 → 读 aux 写 temp → 读 temp 回写层
                    // FBO（避免反馈环）。区域坐标为层局部；temp（画布尺寸）以层 viewport 写入
                    // 左上子区，层局部像素 1:1 对应。
                    LayerEntry &entry = layer_cache[layer_stack.back().key];
                    if (!copy_layer_to_aux(entry)) {
                        break;
                    }
                    gl.disable(BLEND);
                    gl.use_program(program_blur);
                    gl.uniform2f(blur_u_logical, logical_w(), logical_h());
                    gl.uniform1i(blur_u_src, 0);
                    gl.uniform1i(blur_u_radius, r);
                    gl.uniform1f(blur_u_scale, s);
                    gl.uniform2f(blur_u_origin, static_cast<float>(rx0), static_cast<float>(ry0));
                    gl.uniform2f(blur_u_size, static_cast<float>(rx1 - rx0), static_cast<float>(ry1 - ry0));
                    gl.uniform1i(blur_u_dir, 0);
                    gl.uniform2f(blur_u_canvas, static_cast<float>(entry.width), static_cast<float>(entry.height));
                    bind_sample_tex(entry.aux_tex);
                    gl.bind_framebuffer(FRAMEBUFFER, temp_fbo);
                    gl.viewport(0, 0, entry.width, entry.height);
                    draw_effect_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F);
                    gl.uniform1i(blur_u_dir, 1);
                    gl.uniform2f(blur_u_canvas, static_cast<float>(device_w), static_cast<float>(device_h));
                    bind_sample_tex(temp_tex);
                    gl.bind_framebuffer(FRAMEBUFFER, entry.fbo);
                    gl.viewport(0, 0, entry.width, entry.height);
                    draw_effect_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F);
                    check_error("blur-region-layer");
                    break;
                }
                flush_and_resolve();
                gl.disable(BLEND);
                gl.use_program(program_blur);
                gl.uniform2f(blur_u_logical, logical_w(), logical_h());
                gl.uniform1i(blur_u_src, 0);
                gl.uniform1i(blur_u_radius, r);
                gl.uniform2f(blur_u_canvas, static_cast<float>(device_w), static_cast<float>(device_h));
                gl.uniform1f(blur_u_scale, s);
                gl.uniform2f(blur_u_origin, static_cast<float>(rx0), static_cast<float>(ry0));
                gl.uniform2f(blur_u_size, static_cast<float>(rx1 - rx0), static_cast<float>(ry1 - ry0));
                const float u0 = static_cast<float>(rx0) / static_cast<float>(device_w);
                const float v0 = static_cast<float>(ry0) / static_cast<float>(device_h);
                const float u1 = static_cast<float>(rx1) / static_cast<float>(device_w);
                const float v1 = static_cast<float>(ry1) / static_cast<float>(device_h);
                gl.uniform1i(blur_u_dir, 0);
                bind_sample_tex(resolve_tex);
                gl.bind_framebuffer(FRAMEBUFFER, temp_fbo);
                draw_effect_quad(lx0, ly0, lx1, ly1, u0, v0, u1, v1);
                gl.uniform1i(blur_u_dir, 1);
                bind_sample_tex(temp_tex);
                gl.bind_framebuffer(FRAMEBUFFER, msaa_fbo);
                draw_effect_quad(lx0, ly0, lx1, ly1, u0, v0, u1, v1);
                msaa_dirty = true;
                check_error("blur-region");
                break;
            }
            case CmdKind::BlendRegion: {
                // 软件契约：strength 截断到 [0,1]，≤ 0 直接返回；只改 RGB，alpha 原样保留。
                // 枚举序与着色器 u_mode 分支一一对应（BlendMode Normal..Exclusion = 0..7）。
                // 浮点域近似软件整数运算（乘除 255 截断、强度回插向零截断），逐通道偏差
                // ≤ 1 LSB（设计容差内）。单 pass：resolve 采样 → 回写 MSAA。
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
                const float s = scale > 0.0F ? scale : 1.0F;
                if (!layer_stack.empty()) {
                    // 层内混合：读 aux 采样拷贝 → 回写层 FBO（单 pass；区域坐标为层局部）。
                    LayerEntry &entry = layer_cache[layer_stack.back().key];
                    if (!copy_layer_to_aux(entry)) {
                        break;
                    }
                    gl.bind_framebuffer(FRAMEBUFFER, entry.fbo);
                    gl.disable(BLEND);
                    gl.use_program(program_blend);
                    gl.uniform2f(blend_u_logical, logical_w(), logical_h());
                    gl.uniform1i(blend_u_src, 0);
                    gl.uniform1i(blend_u_mode, static_cast<int>(cmd.blend_mode));
                    gl.uniform3f(blend_u_tint, static_cast<float>(cmd.color.r) / 255.0F,
                                 static_cast<float>(cmd.color.g) / 255.0F, static_cast<float>(cmd.color.b) / 255.0F);
                    gl.uniform1f(blend_u_strength, strength);
                    bind_sample_tex(entry.aux_tex);
                    draw_effect_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s,
                                     static_cast<float>(rx1) / s, static_cast<float>(ry1) / s,
                                     static_cast<float>(rx0) / static_cast<float>(entry.width),
                                     static_cast<float>(ry0) / static_cast<float>(entry.height),
                                     static_cast<float>(rx1) / static_cast<float>(entry.width),
                                     static_cast<float>(ry1) / static_cast<float>(entry.height));
                    check_error("blend-region-layer");
                    break;
                }
                flush_and_resolve();
                gl.bind_framebuffer(FRAMEBUFFER, msaa_fbo);
                gl.disable(BLEND);
                gl.use_program(program_blend);
                gl.uniform2f(blend_u_logical, logical_w(), logical_h());
                gl.uniform1i(blend_u_src, 0);
                gl.uniform1i(blend_u_mode, static_cast<int>(cmd.blend_mode));
                gl.uniform3f(blend_u_tint, static_cast<float>(cmd.color.r) / 255.0F,
                             static_cast<float>(cmd.color.g) / 255.0F, static_cast<float>(cmd.color.b) / 255.0F);
                gl.uniform1f(blend_u_strength, strength);
                bind_sample_tex(resolve_tex);
                draw_effect_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s, static_cast<float>(rx1) / s,
                                 static_cast<float>(ry1) / s, static_cast<float>(rx0) / static_cast<float>(device_w),
                                 static_cast<float>(ry0) / static_cast<float>(device_h),
                                 static_cast<float>(rx1) / static_cast<float>(device_w),
                                 static_cast<float>(ry1) / static_cast<float>(device_h));
                msaa_dirty = true;
                check_error("blend-region");
                break;
            }
            case CmdKind::MaskRegion: {
                // 软件契约：strength 截断到 [0,1]，≤ 0 直接返回；RGB 乘渐变因子（基于区域内
                // 像素索引，radial 中心/最大半径按区域设备像素尺寸），alpha 不变。单 pass。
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
                const float s = scale > 0.0F ? scale : 1.0F;
                if (!layer_stack.empty()) {
                    // 层内遮罩：读 aux 采样拷贝 → 回写层 FBO（单 pass；区域坐标为层局部）。
                    LayerEntry &entry = layer_cache[layer_stack.back().key];
                    if (!copy_layer_to_aux(entry)) {
                        break;
                    }
                    gl.bind_framebuffer(FRAMEBUFFER, entry.fbo);
                    gl.disable(BLEND);
                    gl.use_program(program_mask);
                    gl.uniform2f(mask_u_logical, logical_w(), logical_h());
                    gl.uniform1i(mask_u_src, 0);
                    gl.uniform1i(mask_u_kind, static_cast<int>(cmd.mask_kind));
                    gl.uniform1f(mask_u_strength, strength);
                    gl.uniform2f(mask_u_origin, static_cast<float>(rx0), static_cast<float>(ry0));
                    gl.uniform2f(mask_u_size, static_cast<float>(rx1 - rx0), static_cast<float>(ry1 - ry0));
                    gl.uniform1f(mask_u_scale, s);
                    bind_sample_tex(entry.aux_tex);
                    draw_effect_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s,
                                     static_cast<float>(rx1) / s, static_cast<float>(ry1) / s,
                                     static_cast<float>(rx0) / static_cast<float>(entry.width),
                                     static_cast<float>(ry0) / static_cast<float>(entry.height),
                                     static_cast<float>(rx1) / static_cast<float>(entry.width),
                                     static_cast<float>(ry1) / static_cast<float>(entry.height));
                    check_error("mask-region-layer");
                    break;
                }
                flush_and_resolve();
                gl.bind_framebuffer(FRAMEBUFFER, msaa_fbo);
                gl.disable(BLEND);
                gl.use_program(program_mask);
                gl.uniform2f(mask_u_logical, logical_w(), logical_h());
                gl.uniform1i(mask_u_src, 0);
                gl.uniform1i(mask_u_kind, static_cast<int>(cmd.mask_kind));
                gl.uniform1f(mask_u_strength, strength);
                gl.uniform2f(mask_u_origin, static_cast<float>(rx0), static_cast<float>(ry0));
                gl.uniform2f(mask_u_size, static_cast<float>(rx1 - rx0), static_cast<float>(ry1 - ry0));
                gl.uniform1f(mask_u_scale, s);
                bind_sample_tex(resolve_tex);
                draw_effect_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s, static_cast<float>(rx1) / s,
                                 static_cast<float>(ry1) / s, static_cast<float>(rx0) / static_cast<float>(device_w),
                                 static_cast<float>(ry0) / static_cast<float>(device_h),
                                 static_cast<float>(rx1) / static_cast<float>(device_w),
                                 static_cast<float>(ry1) / static_cast<float>(device_h));
                msaa_dirty = true;
                check_error("mask-region");
                break;
            }
            case CmdKind::Composite: {
                // 软件契约（composite_pixels 前置校验同形）：空像素 / 非法维度 / 缓冲不足
                // 直接返回。仿射矩阵直烘进四角顶点（旋转/错切正确；纯平移/缩放退化为轴对齐
                // quad），uv = 源逻辑角点归一化——NEAREST 采样下 texel = floor(uv × 尺寸)，
                // 与软件逆映射逐像素 floor 取样同构；PMA 直色（acquire_image_tex 预乘上传）。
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
                const GLuint_ tex = acquire_image_tex(img);
                if (tex == 0 || failed) {
                    break;
                }
                constexpr Matrix2D identity{};
                const Matrix2D &mat = data.matrix != nullptr ? *data.matrix : identity;
                const float src_scale = cmd.composite_scale > 0.0F ? cmd.composite_scale : 1.0F;
                const float lw = static_cast<float>(img.width) / src_scale;
                const float lh = static_cast<float>(img.height) / src_scale;
                BatchKey k{};
                k.pipeline = Pipeline::Image;
                k.clip = effective_clip();
                k.blend_pma = true;
                k.image_tex = tex;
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
                // 以「首指针 + 常量 4 顶点」追加一个四边形顶点块，与 std::copy 区间写法等价
                // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
                verts.insert(verts.end(), quad, quad + 4);
                break;
            }
            case CmdKind::ColorMatrix: {
                // 软件契约（`Painter::color_matrix_region`）：strength 截断到 [0,1]，≤ 0 直接
                // 返回；恒等阵在任意强度下像素逐位不变（快速路径）。参数池缺失/不足 20 元素
                // 视为不可执行，仍计入降级观测点。单 pass：resolve 采样 → 回写画布/层。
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
                const float s = scale > 0.0F ? scale : 1.0F;
                auto upload_matrix = [&](int canvas_w, int canvas_h) {
                    gl.uniform1i(cm_u_src, 0);
                    gl.uniform2f(cm_u_canvas, static_cast<float>(canvas_w), static_cast<float>(canvas_h));
                    gl.uniform4f(cm_u_r0, m[0], m[1], m[2], m[3]);
                    gl.uniform4f(cm_u_r1, m[5], m[6], m[7], m[8]);
                    gl.uniform4f(cm_u_r2, m[10], m[11], m[12], m[13]);
                    gl.uniform4f(cm_u_r3, m[15], m[16], m[17], m[18]);
                    gl.uniform4f(cm_u_boff, m[4], m[9], m[14], m[19]);
                    gl.uniform1f(cm_u_strength, strength);
                };
                if (!layer_stack.empty()) {
                    // 层内颜色矩阵：读 aux 采样拷贝 → 回写层 FBO（单 pass；区域坐标为层局部）。
                    LayerEntry &entry = layer_cache[layer_stack.back().key];
                    if (!copy_layer_to_aux(entry)) {
                        break;
                    }
                    gl.bind_framebuffer(FRAMEBUFFER, entry.fbo);
                    gl.disable(BLEND);
                    gl.use_program(program_color_matrix);
                    gl.uniform2f(cm_u_logical, logical_w(), logical_h());
                    upload_matrix(entry.width, entry.height);
                    bind_sample_tex(entry.aux_tex);
                    draw_effect_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s,
                                     static_cast<float>(rx1) / s, static_cast<float>(ry1) / s,
                                     static_cast<float>(rx0) / static_cast<float>(entry.width),
                                     static_cast<float>(ry0) / static_cast<float>(entry.height),
                                     static_cast<float>(rx1) / static_cast<float>(entry.width),
                                     static_cast<float>(ry1) / static_cast<float>(entry.height));
                    check_error("color-matrix-layer");
                    break;
                }
                flush_and_resolve();
                gl.bind_framebuffer(FRAMEBUFFER, msaa_fbo);
                gl.disable(BLEND);
                gl.use_program(program_color_matrix);
                gl.uniform2f(cm_u_logical, logical_w(), logical_h());
                upload_matrix(device_w, device_h);
                bind_sample_tex(resolve_tex);
                draw_effect_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s, static_cast<float>(rx1) / s,
                                 static_cast<float>(ry1) / s, static_cast<float>(rx0) / static_cast<float>(device_w),
                                 static_cast<float>(ry0) / static_cast<float>(device_h),
                                 static_cast<float>(rx1) / static_cast<float>(device_w),
                                 static_cast<float>(ry1) / static_cast<float>(device_h));
                msaa_dirty = true;
                check_error("color-matrix");
                break;
            }
            case CmdKind::Noise: {
                // 参数池布局见 `Painter::noise_region` 录制端：[intensity, cell_size, seed]。
                // 强度 0 逐位不变；胞元按绝对物理像素切分（与软件同口径，图案不随脏区游走）。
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
                const float inv_cell = 1.0F / std::max(1.0F, cell_size * s);
                auto upload_noise = [&](int canvas_w, int canvas_h) {
                    gl.uniform1i(noise_u_src, 0);
                    gl.uniform2f(noise_u_canvas, static_cast<float>(canvas_w), static_cast<float>(canvas_h));
                    gl.uniform1f(noise_u_intensity, intensity);
                    gl.uniform1f(noise_u_inv_cell, inv_cell);
                    gl.uniform1f(noise_u_seed, np[2]);
                    gl.uniform1i(noise_u_mode, static_cast<int>(cmd.blend_mode));
                };
                if (!layer_stack.empty()) {
                    LayerEntry &entry = layer_cache[layer_stack.back().key];
                    if (!copy_layer_to_aux(entry)) {
                        break;
                    }
                    gl.bind_framebuffer(FRAMEBUFFER, entry.fbo);
                    gl.disable(BLEND);
                    gl.use_program(program_noise);
                    gl.uniform2f(noise_u_logical, logical_w(), logical_h());
                    upload_noise(entry.width, entry.height);
                    bind_sample_tex(entry.aux_tex);
                    draw_effect_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s,
                                     static_cast<float>(rx1) / s, static_cast<float>(ry1) / s,
                                     static_cast<float>(rx0) / static_cast<float>(entry.width),
                                     static_cast<float>(ry0) / static_cast<float>(entry.height),
                                     static_cast<float>(rx1) / static_cast<float>(entry.width),
                                     static_cast<float>(ry1) / static_cast<float>(entry.height));
                    check_error("noise-layer");
                    break;
                }
                flush_and_resolve();
                gl.bind_framebuffer(FRAMEBUFFER, msaa_fbo);
                gl.disable(BLEND);
                gl.use_program(program_noise);
                gl.uniform2f(noise_u_logical, logical_w(), logical_h());
                upload_noise(device_w, device_h);
                bind_sample_tex(resolve_tex);
                draw_effect_quad(static_cast<float>(rx0) / s, static_cast<float>(ry0) / s, static_cast<float>(rx1) / s,
                                 static_cast<float>(ry1) / s, static_cast<float>(rx0) / static_cast<float>(device_w),
                                 static_cast<float>(ry0) / static_cast<float>(device_h),
                                 static_cast<float>(rx1) / static_cast<float>(device_w),
                                 static_cast<float>(ry1) / static_cast<float>(device_h));
                msaa_dirty = true;
                check_error("noise");
                break;
            }
            case CmdKind::BackdropFilter: {
                // 参数池布局见 `Painter::backdrop_filter_region` 录制端：
                // [blur_radius, saturation, brightness, contrast, tint_strength, corner_radius, respect_shape]。
                // 三段合成顺序与软件一致：模糊 → 颜色调整 → 染色，各段按形状覆盖度折算强度；
                // 形状档先以快照为源、形状外 tap 计零，合成遍再按覆盖度从快照还原。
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
                const float cx = (cmd.bounds.origin.x + (cmd.bounds.size.width * 0.5F)) * s;
                const float cy = (cmd.bounds.origin.y + (cmd.bounds.size.height * 0.5F)) * s;
                const float hw = cmd.bounds.size.width * 0.5F * s;
                const float hh = cmd.bounds.size.height * 0.5F * s;
                const float lx0 = static_cast<float>(rx0) / s;
                const float ly0 = static_cast<float>(ry0) / s;
                const float lx1 = static_cast<float>(rx1) / s;
                const float ly1 = static_cast<float>(ry1) / s;
                auto set_h = [&](int tex_w, int tex_h, float target_h, float oy) {
                    gl.uniform1i(bdh_u_src, 0);
                    gl.uniform2f(bdh_u_origin, static_cast<float>(rx0), oy);
                    gl.uniform2f(bdh_u_size, static_cast<float>(rx1 - rx0), static_cast<float>(ry1 - ry0));
                    gl.uniform2f(bdh_u_canvas, static_cast<float>(tex_w), static_cast<float>(tex_h));
                    gl.uniform1f(bdh_u_target_h, target_h);
                    gl.uniform1i(bdh_u_radius, r);
                    gl.uniform4f(bdh_u_shape, cx, cy, hw, hh);
                    gl.uniform1f(bdh_u_shape_rad, rad);
                    gl.uniform1i(bdh_u_shaped, shaped ? 1 : 0);
                };
                auto set_bd = [&](int tex_w, int tex_h, int snap_w, int snap_h, float target_h, float oy) {
                    gl.uniform1i(bd_u_src, 0);
                    gl.uniform1i(bd_u_snap, 1);
                    gl.uniform2f(bd_u_origin, static_cast<float>(rx0), oy);
                    gl.uniform2f(bd_u_size, static_cast<float>(rx1 - rx0), static_cast<float>(ry1 - ry0));
                    gl.uniform2f(bd_u_canvas, static_cast<float>(tex_w), static_cast<float>(tex_h));
                    gl.uniform2f(bd_u_snap_canvas, static_cast<float>(snap_w), static_cast<float>(snap_h));
                    gl.uniform1f(bd_u_target_h, target_h);
                    gl.uniform1i(bd_u_radius, r);
                    gl.uniform1i(bd_u_snap_on, (shaped && r > 0) ? 1 : 0);
                    gl.uniform4f(bd_u_shape, cx, cy, hw, hh);
                    gl.uniform1f(bd_u_shape_rad, rad);
                    gl.uniform1i(bd_u_shaped, shaped ? 1 : 0);
                    gl.uniform4f(bd_u_r0, matrix.m[0], matrix.m[1], matrix.m[2], matrix.m[3]);
                    gl.uniform4f(bd_u_r1, matrix.m[5], matrix.m[6], matrix.m[7], matrix.m[8]);
                    gl.uniform4f(bd_u_r2, matrix.m[10], matrix.m[11], matrix.m[12], matrix.m[13]);
                    gl.uniform4f(bd_u_r3, matrix.m[15], matrix.m[16], matrix.m[17], matrix.m[18]);
                    gl.uniform4f(bd_u_boff, matrix.m[4], matrix.m[9], matrix.m[14], matrix.m[19]);
                    gl.uniform1i(bd_u_adj_on, adjust_on ? 1 : 0);
                    gl.uniform3f(bd_u_tint, static_cast<float>(cmd.color.r), static_cast<float>(cmd.color.g),
                                 static_cast<float>(cmd.color.b));
                    gl.uniform1i(bd_u_tint_mode, static_cast<int>(cmd.blend_mode));
                    gl.uniform1f(bd_u_tint_strength, tint_strength);
                    gl.uniform1i(bd_u_tint_on, tint_on ? 1 : 0);
                };
                if (!layer_stack.empty()) {
                    LayerEntry &entry = layer_cache[layer_stack.back().key];
                    if (!copy_layer_to_aux(entry)) {
                        break;
                    }
                    const auto oy = static_cast<float>(entry.height - ry1);
                    gl.disable(BLEND);
                    if (r > 0) {
                        gl.use_program(program_backdrop_h);
                        gl.uniform2f(bdh_u_logical, logical_w(), logical_h());
                        set_h(entry.width, entry.height, static_cast<float>(entry.height), oy);
                        bind_sample_tex(entry.aux_tex);
                        gl.bind_framebuffer(FRAMEBUFFER, temp_fbo);
                        gl.viewport(0, 0, entry.width, entry.height);
                        draw_effect_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F);
                    }
                    gl.use_program(program_backdrop);
                    gl.uniform2f(bd_u_logical, logical_w(), logical_h());
                    set_bd(r > 0 ? device_w : entry.width, r > 0 ? device_h : entry.height, entry.width, entry.height,
                           static_cast<float>(entry.height), oy);
                    gl.active_texture(TEXTURE0);
                    gl.bind_texture(TEXTURE_2D, r > 0 ? temp_tex : entry.aux_tex);
                    gl.active_texture(TEXTURE1);
                    gl.bind_texture(TEXTURE_2D, entry.aux_tex);
                    gl.bind_framebuffer(FRAMEBUFFER, entry.fbo);
                    gl.viewport(0, 0, entry.width, entry.height);
                    draw_effect_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F);
                    check_error("backdrop-layer");
                    break;
                }
                flush_and_resolve();
                const auto oy = static_cast<float>(device_h - ry1);
                gl.disable(BLEND);
                if (r > 0) {
                    gl.use_program(program_backdrop_h);
                    gl.uniform2f(bdh_u_logical, logical_w(), logical_h());
                    set_h(device_w, device_h, static_cast<float>(device_h), oy);
                    bind_sample_tex(resolve_tex);
                    gl.bind_framebuffer(FRAMEBUFFER, temp_fbo);
                    gl.viewport(0, 0, device_w, device_h);
                    draw_effect_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F);
                }
                gl.bind_framebuffer(FRAMEBUFFER, msaa_fbo);
                gl.use_program(program_backdrop);
                gl.uniform2f(bd_u_logical, logical_w(), logical_h());
                set_bd(device_w, device_h, device_w, device_h, static_cast<float>(device_h), oy);
                gl.active_texture(TEXTURE0);
                gl.bind_texture(TEXTURE_2D, r > 0 ? temp_tex : resolve_tex);
                gl.active_texture(TEXTURE1);
                gl.bind_texture(TEXTURE_2D, resolve_tex);
                draw_effect_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F);
                msaa_dirty = true;
                check_error("backdrop");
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
                const float rad = respect ? (rp[0] * s) : 0.0F;
                const float strength_px = rp[2] * s;
                const float edge_px = rp[1] * s;
                const float chroma_px = rp[3] * s;
                const float cx = (cmd.bounds.origin.x + (cmd.bounds.size.width * 0.5F)) * s;
                const float cy = (cmd.bounds.origin.y + (cmd.bounds.size.height * 0.5F)) * s;
                const float hw = cmd.bounds.size.width * 0.5F * s;
                const float hh = cmd.bounds.size.height * 0.5F * s;
                auto set_refr = [&](int canvas_w, int canvas_h, float target_h) {
                    gl.uniform1i(refr_u_src, 0);
                    gl.uniform2f(refr_u_region, static_cast<float>(rx0), static_cast<float>(ry0));
                    gl.uniform2f(refr_u_size, static_cast<float>(rx1 - rx0), static_cast<float>(ry1 - ry0));
                    gl.uniform2f(refr_u_canvas, static_cast<float>(canvas_w), static_cast<float>(canvas_h));
                    gl.uniform1f(refr_u_target_h, target_h);
                    gl.uniform4f(refr_u_shape, cx, cy, hw, hh);
                    gl.uniform1f(refr_u_rad, rad);
                    gl.uniform1i(refr_u_respect, respect ? 1 : 0);
                    gl.uniform1f(refr_u_strength, strength_px);
                    gl.uniform1f(refr_u_edge, edge_px);
                    gl.uniform1f(refr_u_chroma, chroma_px);
                };
                const float lx0 = static_cast<float>(rx0) / s;
                const float ly0 = static_cast<float>(ry0) / s;
                const float lx1 = static_cast<float>(rx1) / s;
                const float ly1 = static_cast<float>(ry1) / s;
                if (!layer_stack.empty()) {
                    // 层内折射：读 aux 采样拷贝 → 回写层 FBO（单 pass；区域/形状坐标为层局部）。
                    LayerEntry &entry = layer_cache[layer_stack.back().key];
                    if (!copy_layer_to_aux(entry)) {
                        break;
                    }
                    gl.bind_framebuffer(FRAMEBUFFER, entry.fbo);
                    gl.disable(BLEND);
                    gl.use_program(program_refract);
                    gl.uniform2f(refr_u_logical, logical_w(), logical_h());
                    set_refr(entry.width, entry.height, static_cast<float>(entry.height));
                    bind_sample_tex(entry.aux_tex);
                    gl.viewport(0, 0, entry.width, entry.height);
                    draw_effect_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F);
                    check_error("refraction-layer");
                    break;
                }
                flush_and_resolve();
                gl.bind_framebuffer(FRAMEBUFFER, msaa_fbo);
                gl.disable(BLEND);
                gl.use_program(program_refract);
                gl.uniform2f(refr_u_logical, logical_w(), logical_h());
                set_refr(device_w, device_h, static_cast<float>(device_h));
                bind_sample_tex(resolve_tex);
                gl.viewport(0, 0, device_w, device_h);
                draw_effect_quad(lx0, ly0, lx1, ly1, 0.0F, 0.0F, 1.0F, 1.0F);
                msaa_dirty = true;
                check_error("refraction");
                break;
            }
            case CmdKind::ShadowSDF: {
                // 参数池布局见 `Painter::draw_shadow` 录制端：
                // [offset_x, offset_y, blur, spread, corner_radius, inner]。
                // 缺失/不足视为不可执行，仍计入降级观测点。
                if (cmd.color.a == 0 || cmd.bounds.size.width <= 0.0F || cmd.bounds.size.height <= 0.0F) {
                    break;
                }
                if (data.params == nullptr || data.params->size() < 6U) {
                    note_effect_cmd_skipped(cmd.kind, caps, stats);
                    break;
                }
                const std::vector<float> &sp = *data.params;
                // 投影域 = 形状按 spread 四边外扩后整体偏移（负 spread 内收），与软件同式。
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
                // quad 覆盖：外阴影外扩 2× 模糊（软档）或 1px（硬边，容纳填充 AA）；内阴影只在形状内。
                const float pad = inner ? 0.0F : ((blur > 0.0F) ? (blur * 2.0F) : 1.0F);
                BatchKey k{};
                k.pipeline = Pipeline::ShadowSdf;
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
                    // 纯色档：与 RoundedBorder 同一条 Border 管线（含圆角/线宽/裁剪）。
                    if (cmd.color.a == 0) {
                        break;
                    }
                    BatchKey k{};
                    k.pipeline = Pipeline::Border;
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
                const GLuint_ lut = acquire_lut(*data.colors, stops);
                if (lut == 0 || failed) {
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
                k.pipeline = Pipeline::BorderGrad;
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
                k.grad_lut = lut;
                begin_batch(k);
                // 片元色取自 LUT；顶点色只承载全局 alpha。
                push_quad(cmd.bounds.origin.x - 1.0F, cmd.bounds.origin.y - 1.0F,
                          cmd.bounds.origin.x + cmd.bounds.size.width + 1.0F,
                          cmd.bounds.origin.y + cmd.bounds.size.height + 1.0F,
                          bake_alpha(Color{255, 255, 255, 255}, alpha));
                break;
            }
            case CmdKind::Ellipse:
            case CmdKind::EllipseStroke: {
                // 填充 / 环带描边共用一条 SDF 管线，以 u_stroke 区分（<= 0 = 填充）。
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
                // 外接半径：填充含 1px 羽化；描边为 max 半轴 + t/2 + 1px。
                const float reach = std::max(rx, ry) + (stroke ? ((cmd.f0 * 0.5F) + 1.0F) : 1.0F);
                BatchKey k{};
                k.pipeline = Pipeline::Ellipse;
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
};

// ---- GpuGlRhi 公共方法 ----

GpuGlRhi::GpuGlRhi() = default;

GpuGlRhi::GpuGlRhi(const GLFn &fn) : impl_(std::make_unique<Impl>()) {
    impl_->gl = fn;
    impl_->init();
}

GpuGlRhi::~GpuGlRhi() {
    if (impl_ != nullptr) {
        impl_->destroy();
    }
}

auto GpuGlRhi::valid() const -> bool { return impl_ != nullptr && !impl_->failed; }

auto GpuGlRhi::submit(const DrawCmd &cmd, const CmdData &data) -> void {
    if (impl_ == nullptr || impl_->failed) {
        return;
    }
    // 能力位取 `capabilities()`（唯一事实源，构造期确定、帧间不变）：效果命令的降级分支据此判定。
    impl_->translate(cmd, data, GpuGlRhi::capabilities());
}

auto GpuGlRhi::begin_frame(int device_width, int device_height, float scale) -> bool {
    if (impl_ == nullptr || impl_->failed || device_width <= 0 || device_height <= 0) {
        return false;
    }
    impl_->scale = scale > 0.0F ? scale : 1.0F;
    if (!impl_->ensure_framebuffer(device_width, device_height)) {
        return false;
    }
    // 帧零基底：整帧清透明（与软件 begin 后零基底同源；窗口底色由 DL 内的 FillRect 承担）。
    impl_->gl.bind_framebuffer(FRAMEBUFFER, impl_->msaa_fbo);
    impl_->gl.clear_color(0.0F, 0.0F, 0.0F, 0.0F);
    impl_->gl.clear(COLOR_BUFFER_BIT);
    impl_->msaa_dirty = true;  // 清屏使上一帧 resolve 内容作废：效果采样必须重新 resolve
    impl_->stats = FrameStats{};
    impl_->clip_stack.clear();
    impl_->alpha = 1.0;
    return !impl_->failed;
}

auto GpuGlRhi::end_frame() -> void {
    if (impl_ == nullptr || impl_->failed) {
        return;
    }
    impl_->flush_batch();
    if (impl_->failed) {
        return;
    }
    const GLsizei_ w = impl_->device_w;
    const GLsizei_ h = impl_->device_h;
    // 呈现：resolve 纹理仍新鲜（本帧效果 pass 已 resolve 且其后无新绘制）时直接从它上屏；
    // 否则 MSAA 直 blit 默认帧缓冲（多重采样 resolve blit），跳过无人消费的中间 resolve——
    // resolve 延迟到 read_pixels / 后续效果 pass 按需补做（msaa_dirty 保持脏标记）。
    impl_->gl.bind_framebuffer(READ_FRAMEBUFFER, impl_->msaa_dirty ? impl_->msaa_fbo : impl_->resolve_fbo);
    impl_->gl.bind_framebuffer(DRAW_FRAMEBUFFER, 0);
    impl_->gl.blit_framebuffer(0, 0, w, h, 0, 0, w, h, COLOR_BUFFER_BIT, NEAREST);
    impl_->check_error("end_frame");
}

auto GpuGlRhi::stats() const -> FrameStats { return impl_ != nullptr ? impl_->stats : FrameStats{}; }

auto GpuGlRhi::set_glyph_page_size(int side) const -> void {
    if (impl_ != nullptr && side > 0) {
        impl_->glyph_page_size = side;
    }
}

auto GpuGlRhi::read_pixels(std::vector<std::uint8_t> &out) const -> bool {
    if (impl_ == nullptr || impl_->failed || impl_->resolve_fbo == 0 || impl_->device_w <= 0 || impl_->device_h <= 0) {
        return false;
    }
    // 批渲染的 GL 绘制集中在 flush_batch（end_frame 内触发）；若在 end_frame 之前读回
    // （探针/测试直驱通道），须先把挂起顶点批落地，否则读回的是清屏零基底。
    // end_frame 后调用则批已空，本调用为空操作。
    impl_->flush_batch();
    if (impl_->failed) {
        return false;
    }
    // 懒 resolve：end_frame 走 MSAA 直 blit 时 resolve 纹理已过期，读回前按需补一次 blit。
    // 调用窗口：end_frame 之后、下一次 begin_frame 之前（此后 MSAA 已被清屏为下一帧零基底）。
    if (impl_->msaa_dirty) {
        impl_->gl.bind_framebuffer(READ_FRAMEBUFFER, impl_->msaa_fbo);
        impl_->gl.bind_framebuffer(DRAW_FRAMEBUFFER, impl_->resolve_fbo);
        impl_->gl.blit_framebuffer(0, 0, impl_->device_w, impl_->device_h, 0, 0, impl_->device_w, impl_->device_h,
                                   COLOR_BUFFER_BIT, NEAREST);
        impl_->msaa_dirty = false;
        impl_->check_error("read_pixels-resolve");
        if (impl_->failed) {
            return false;
        }
    }
    out.resize(static_cast<std::size_t>(impl_->device_w) * static_cast<std::size_t>(impl_->device_h) * 4U);
    impl_->gl.bind_framebuffer(READ_FRAMEBUFFER, impl_->resolve_fbo);
    impl_->gl.read_pixels(0, 0, impl_->device_w, impl_->device_h, RGBA, UNSIGNED_BYTE, out.data());
    impl_->check_error("read_pixels");
    return !impl_->failed;
}

// ---- RhiBackend 能力位与流式纹理契约（specification/03 §8.7）----

auto GpuGlRhi::capabilities() const -> RhiCapabilities {
    // GL 3.3 core：GPU 实路径；原生表面导入不实现（扩展探测仅启动期诊断，见 init）；
    // 无 compute（GL 3.3 无 compute shader）。颜色矩阵、噪声、背景滤镜与折射均由专用
    // 片元 pass 兑现（见 translate）。
    return impl_ != nullptr && !impl_->failed ? RhiCapabilities{.gpu = true,
                                                                .backdrop_filter = true,
                                                                .refraction = true,
                                                                .color_matrix = true,
                                                                .noise = true}
                                              : RhiCapabilities{};
}

auto GpuGlRhi::acquire_stream_image(std::uint64_t key, int width, int height) -> StreamImageId {
    if (impl_ == nullptr || impl_->failed) {
        return 0;
    }
    // 句柄 = 槽纹理名；DrawImage 流式分支按键寻址同一存储，两路共享同槽。
    const auto *slot = impl_->ensure_stream_slot(key, width, height);
    return slot != nullptr ? slot->tex : 0;
}

auto GpuGlRhi::update_stream_image(StreamImageId id, const std::uint8_t *pixels, std::size_t stride_bytes, int x, int y,
                                   int w, int h) -> void {
    if (impl_ == nullptr || impl_->failed || id == 0 || pixels == nullptr || w <= 0 || h <= 0) {
        return;
    }
    for (const auto &val : impl_->stream_slots | std::views::values) {
        if (val.tex != id) {
            continue;
        }
        const auto &slot = val;
        if (x < 0 || y < 0 || x + w > slot.width || y + h > slot.height) {
            return;  // 脏矩形越界：按契约忽略（界内性由调用方保证）
        }
        impl_->flush_batch();  // 上传改绑纹理状态：先落地可能引用该槽的待提交批
        impl_->gl.bind_texture(TEXTURE_2D, slot.tex);
        impl_->gl.pixel_store_i(UNPACK_ALIGNMENT, 1);
        // 行跨距经 UNPACK_ROW_LENGTH 表达（单位 = 像素数）；0 = 紧凑行无需设置。
        impl_->gl.pixel_store_i(UNPACK_ROW_LENGTH, stride_bytes != 0 ? static_cast<GLint_>(stride_bytes / 4U) : 0);
        const std::size_t stride = stride_bytes != 0 ? stride_bytes : static_cast<std::size_t>(slot.width) * 4U;
        impl_->gl.tex_sub_image_2d(
            TEXTURE_2D, 0, x, y, w, h, RGBA, UNSIGNED_BYTE,
            // glTexSubImage2D 行首偏移 = 行距 × y + 每像素 4 字节 × x，是 GL 像素布局的定义式
            // NOLINTNEXTLINE(*-bounds-pointer-arithmetic)
            pixels + (stride * static_cast<std::size_t>(y)) + (static_cast<std::size_t>(x) * 4U));
        impl_->gl.pixel_store_i(UNPACK_ROW_LENGTH, 0);
        impl_->check_error("stream-update");
        return;
    }
}

auto GpuGlRhi::release_stream_image(StreamImageId id) -> void {
    if (impl_ == nullptr || impl_->failed || id == 0) {
        return;
    }
    for (auto it = impl_->stream_slots.begin(); it != impl_->stream_slots.end(); ++it) {
        if (it->second.tex != id) {
            continue;
        }
        impl_->flush_batch();  // 待提交批可能引用该纹理：先落地再删除
        const GLuint_ tex = it->second.tex;
        impl_->gl.delete_textures(1, &tex);
        impl_->stream_slots.erase(it);
        return;
    }
}

auto GpuGlRhi::import_native_surface(const NativeSurfaceFrame &frame) -> StreamImageId {
    (void)frame;
    // GL 3.3 core 不实现真实导入（能力位恒 false，扩展探测仅诊断）：单次告警 + 回退 CPU 上传。
    if (impl_ != nullptr && !impl_->failed && !impl_->native_import_warned) {
        impl_->native_import_warned = true;
        AURORA_LOG_WARN("gpu-gl", "import_native_surface: not supported on GL 3.3 core; falling back to CPU upload");
    }
    return 0;
}
}  // namespace aurora::rhi