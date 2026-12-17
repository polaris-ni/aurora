#include "aurora/window/d3d11_surface.h"

#ifdef AURORA_BACKEND_D3D11

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
/// @brief Windows SDK 精简包含宏：阻断 Winsock/DDE 等旧子系统头文件，缩减 windows.h 包含面。
/// @param naming 非真实形参：门禁解析把本宏行尾行内豁免标记中的括号误当参数表；宏本身无参数。
#define WIN32_LEAN_AND_MEAN  // NOLINT(readability-identifier-naming)
#endif
#include <d3d11.h>
#include <d3dcompiler.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <utility>

#include "aurora/core/log.h"
#include "aurora/render/detail/frame_base.h"
#include "aurora/window/win32_capture.h"
#include "aurora/window/win32_cursor.h"

namespace aurora {

struct D3D11Surface::Impl {
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    // 由 D3D11CreateDeviceAndSwapChain 创建，返回的是 IDXGISwapChain（非 1 版本）接口；
    // 本类只用到其 GetBuffer/Present 等 IDXGISwapChain 方法，故按该类型持有，避免向下转换。
    IDXGISwapChain *swap = nullptr;
    ID3D11RenderTargetView *rtv = nullptr;
    ID3D11Texture2D *src = nullptr;  ///< 源纹理（CPU 上传目标，与 painter 同尺寸）
    ID3D11ShaderResourceView *src_srv = nullptr;
    ID3D11VertexShader *vs = nullptr;
    ID3D11PixelShader *ps = nullptr;
    ID3D11SamplerState *samp = nullptr;
    ID3D11InputLayout *layout = nullptr;
    ID3D11BlendState *bs = nullptr;
};

namespace {

template <typename T>
auto safe_release(T *&p) -> void {
    if (p != nullptr) {
        p->Release();
        p = nullptr;
    }
}

// 全屏三角形：无顶点缓冲，经 SV_VertexID 生成；纹理采样做任意比例 GPU 缩放。
// CJK-LITERAL: shader-source - comment inside GPU shader source, never printed
constexpr auto AURORA_VS = R"HLSL(
struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VSOut VSMain(uint id : SV_VertexID) {
    float2 p = float2(id == 2 ? 3.0F : -1.0F, id == 1 ? 3.0F : -1.0F);
    VSOut o;
    o.pos = float4(p, 0.0F, 1.0F);
    // Painter 与 D3D11 纹理均为顶行优先（top-down），V=0 在顶部。
    // NDC Y=+1（屏幕顶部）→ v=0（纹理顶部 = Painter 顶部），无需 Y 翻转。
    o.uv = float2(p.x * 0.5f + 0.5f, 0.5f - p.y * 0.5f);
    return o;
}
)HLSL";

constexpr auto AURORA_PS = R"HLSL(
Texture2D tex : register(t0);
SamplerState samp : register(s0);
struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
float4 PSMain(VSOut i) : SV_Target {
    return tex.Sample(samp, i.uv);
}
)HLSL";

auto compile_shader(const char *src, const char *entry, const char *profile, ID3DBlob **blob) -> bool {
    ID3DBlob *err = nullptr;
    const HRESULT hr = D3DCompile(src, std::char_traits<char>::length(src), nullptr, nullptr, nullptr, entry, profile,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &err);

    if (FAILED(hr)) {
        if (err != nullptr) {
            AURORA_LOG_ERROR("d3d11", "shader compile failed: ", static_cast<const char *>(err->GetBufferPointer()));
            err->Release();
        }
        return false;
    }
    return true;
}

auto make_sampler_desc() -> D3D11_SAMPLER_DESC {
    D3D11_SAMPLER_DESC sd;
    // 用线性采样：源纹理与后缓冲/视口尺寸若因 DPI 取整或缩放差 1px，最近邻会出现锯齿/闪烁，
    // 线性可在微小差异下保持边缘平滑；1:1 时与点采样等价。
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MipLODBias = 0.0F;
    sd.MaxAnisotropy = 1;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.BorderColor[0] = sd.BorderColor[1] = sd.BorderColor[2] = sd.BorderColor[3] = 0.0F;
    sd.MinLOD = 0.0F;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    return sd;
}

auto make_blend_desc() -> D3D11_BLEND_DESC {
    D3D11_BLEND_DESC bd;
    bd.AlphaToCoverageEnable = FALSE;
    bd.IndependentBlendEnable = FALSE;
    for (auto &rt : bd.RenderTarget) {
        rt.BlendEnable = FALSE;
        rt.SrcBlend = D3D11_BLEND_ONE;
        rt.DestBlend = D3D11_BLEND_ZERO;
        rt.BlendOp = D3D11_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlendAlpha = D3D11_BLEND_ZERO;
        rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    }
    return bd;
}

}  // namespace

D3D11Surface::D3D11Surface(int width, int height, const std::string &title, const WindowStyleOptions &style,
                           WindowVisibility visibility)
    : impl_(std::make_unique<Impl>()) {
    win_ = std::make_unique<Win32Host>(width, height, title, style, visibility);
    if (win_->hwnd() == nullptr) {
        AURORA_LOG_ERROR("d3d11", "Win32Host creation failed");
        return;
    }
    ok_ = init_device(width, height);
    if (!ok_) {
        AURORA_LOG_ERROR("d3d11", "D3D11 device init failed (no adapter?)");
    }
}

D3D11Surface::~D3D11Surface() { release_device(); }

auto D3D11Surface::toggle_maximize() -> void {
    const bool zoomed = IsZoomed(static_cast<HWND>(win_->hwnd())) != FALSE;
    win_->set_window_mode(zoomed ? WindowMode::Normal : WindowMode::Maximized);
}

auto D3D11Surface::set_cursor(CursorShape shape) -> void { detail::set_win32_cursor(shape); }

auto D3D11Surface::capture_window(const std::string &path) -> Result<bool> {
#ifdef AURORA_ENABLE_DEBUG
    // 与 Win32Surface 同源：D3D11 复用同一 Win32Host 宿主（共享 HWND），
    // 直接走共享的 PrintWindow 截图路径抓取真实窗口（含非客户区）。
    return detail::capture_window_by_hwnd(static_cast<HWND>(native_handle()), path);
#else
    (void)path;
    return Result<bool>{
        make_error(ErrorCode::GeneralNotSupported, "capture_window: disabled (AURORA_ENABLE_DEBUG not enabled)")};
#endif
}

auto D3D11Surface::release_device() -> void {
    safe_release(impl_->bs);
    safe_release(impl_->layout);
    safe_release(impl_->samp);
    safe_release(impl_->ps);
    safe_release(impl_->vs);
    safe_release(impl_->src_srv);
    safe_release(impl_->src);
    safe_release(impl_->rtv);
    safe_release(impl_->swap);
    safe_release(impl_->ctx);
    safe_release(impl_->device);
    swap_w_ = 0;
    swap_h_ = 0;
}

auto D3D11Surface::poll_platform_events() -> void {
    // device-lost 恢复：在 present_root 外的安全时机重建，避开重入护栏。
    if (need_reinit_) {
        try_recover_device();
    }
    win_->poll_platform_events();
}

auto D3D11Surface::try_recover_device() -> void {
    need_reinit_ = false;
    release_device();
    const Size sz = win_->size();
    ok_ = init_device(static_cast<int>(sz.width), static_cast<int>(sz.height));
    if (ok_) {
        AURORA_LOG_INFO("d3d11", "device recovered after device-lost");
        // 强制一次全量重渲染上屏：新设备的源纹理/后缓冲为空，不可沿用增量脏区。
        dirty_.clear();
        if (present_request_) {
            present_request_();
        }
    } else {
        AURORA_LOG_ERROR("d3d11", "device recovery failed; surface stays unavailable");
    }
}

auto D3D11Surface::init_device(int width, int height) -> bool {
    constexpr std::array levels = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                   D3D_FEATURE_LEVEL_10_0};
    const int w = std::max(1, static_cast<int>(std::lround(static_cast<float>(width) * win_->scale_factor())));
    const int h = std::max(1, static_cast<int>(std::lround(static_cast<float>(height) * win_->scale_factor())));

    // 使用 D3D11CreateDeviceAndSwapChain 直接创建设备和交换链，避免手动获取工厂
    DXGI_SWAP_CHAIN_DESC scd{};
    scd.OutputWindow = static_cast<HWND>(win_->hwnd());
    scd.Windowed = TRUE;
    scd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.BufferDesc.Width = static_cast<UINT>(w);
    scd.BufferDesc.Height = static_cast<UINT>(h);
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.SampleDesc.Count = 1;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;

    IDXGISwapChain *swap_raw = nullptr;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels.data(),
        static_cast<UINT>(levels.size()), D3D11_SDK_VERSION, &scd, &swap_raw, &impl_->device, nullptr, &impl_->ctx);
    if (FAILED(hr)) {
        AURORA_LOG_INFO("d3d11", "Hardware adapter failed, trying WARP...");
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                           levels.data(), static_cast<UINT>(levels.size()), D3D11_SDK_VERSION, &scd,
                                           &swap_raw, &impl_->device, nullptr, &impl_->ctx);
        if (FAILED(hr)) {
            AURORA_LOG_ERROR("d3d11", "Both hardware and WARP adapters failed, hr=", hr);
            return false;
        }
    }
    if (impl_->device == nullptr || impl_->ctx == nullptr || swap_raw == nullptr) {
        AURORA_LOG_ERROR("d3d11", "Device, context or swapchain is null");
        safe_release(swap_raw);
        return false;
    }
    impl_->swap = swap_raw;

    // 编译着色器。
    ID3DBlob *vs_blob = nullptr;
    ID3DBlob *ps_blob = nullptr;
    if (!compile_shader(AURORA_VS, "VSMain", "vs_5_0", &vs_blob)) {
        AURORA_LOG_ERROR("d3d11", "Vertex shader compilation failed");
        safe_release(vs_blob);
        safe_release(ps_blob);
        return false;
    }
    if (!compile_shader(AURORA_PS, "PSMain", "ps_5_0", &ps_blob)) {
        AURORA_LOG_ERROR("d3d11", "Pixel shader compilation failed");
        safe_release(vs_blob);
        safe_release(ps_blob);
        return false;
    }
    const HRESULT vs_hr =
        impl_->device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr, &impl_->vs);
    const HRESULT ps_hr =
        impl_->device->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), nullptr, &impl_->ps);
    // VS 仅用 SV_VertexID，无真实顶点输入；提供一个虚拟输入元素以满足 CreateInputLayout 的 E_INVALIDARG 检查。
    constexpr D3D11_INPUT_ELEMENT_DESC dummy_desc = {.SemanticName = "POSITION",
                                                     .SemanticIndex = 0,
                                                     .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                                     .InputSlot = 0,
                                                     .AlignedByteOffset = 0,
                                                     .InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA,
                                                     .InstanceDataStepRate = 0};
    const HRESULT layout_hr = impl_->device->CreateInputLayout(&dummy_desc, 1, vs_blob->GetBufferPointer(),
                                                               vs_blob->GetBufferSize(), &impl_->layout);
    safe_release(vs_blob);
    safe_release(ps_blob);
    if (FAILED(vs_hr) || (impl_->vs == nullptr)) {
        AURORA_LOG_ERROR("d3d11", "CreateVertexShader failed, hr=", vs_hr);
        return false;
    }
    if (FAILED(ps_hr) || (impl_->ps == nullptr)) {
        AURORA_LOG_ERROR("d3d11", "CreatePixelShader failed, hr=", ps_hr);
        return false;
    }
    if (FAILED(layout_hr) || (impl_->layout == nullptr)) {
        AURORA_LOG_ERROR("d3d11", "CreateInputLayout failed, hr=", layout_hr);
        return false;
    }

    // 线性采样器（GPU 缩放）+ 不透明混合。
    const D3D11_SAMPLER_DESC sd = make_sampler_desc();
    const HRESULT samp_hr = impl_->device->CreateSamplerState(&sd, &impl_->samp);
    if (FAILED(samp_hr) || (impl_->samp == nullptr)) {
        AURORA_LOG_ERROR("d3d11", "CreateSamplerState failed, hr=", samp_hr);
        return false;
    }

    const D3D11_BLEND_DESC bd = make_blend_desc();
    const HRESULT blend_hr = impl_->device->CreateBlendState(&bd, &impl_->bs);
    if (FAILED(blend_hr) || (impl_->bs == nullptr)) {
        AURORA_LOG_ERROR("d3d11", "CreateBlendState failed, hr=", blend_hr);
        return false;
    }

    dev_w_ = w;
    dev_h_ = h;
    return ensure_swap_chain(w, h);
}

auto D3D11Surface::ensure_swap_chain(int w, int h) -> bool {
    if (impl_->swap == nullptr) {
        AURORA_LOG_ERROR("d3d11", "ensure_swap_chain: swapchain is null");
        return false;
    }
    if (w <= 0 || h <= 0) {
        AURORA_LOG_ERROR("d3d11", "ensure_swap_chain: invalid dimensions ", w, "x", h);
        return false;
    }
    // 尺寸变化：先 ResizeBuffers 重建交换链后缓冲至新尺寸，再重建 RTV 与源纹理。
    // ResizeBuffers 前须释放所有对后缓冲的引用（RTV），否则返回 DXGI_ERROR_INVALID_CALL。
    if (swap_w_ != w || swap_h_ != h) {
        safe_release(impl_->rtv);
        safe_release(impl_->src_srv);
        safe_release(impl_->src);
        // BufferCount=0 保留原缓冲数；Width/Height=0 自动取窗口客户区尺寸；
        // NewFormat=DXGI_FORMAT_UNKNOWN 保留创建时格式。
        const HRESULT rb_hr = impl_->swap->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(rb_hr)) {
            AURORA_LOG_ERROR("d3d11", "ensure_swap_chain: ResizeBuffers failed, hr=", rb_hr);
            return false;
        }
        swap_w_ = w;
        swap_h_ = h;
    }
    // RTV 须在 ResizeBuffers 后（或首次）重建。
    if (impl_->rtv == nullptr) {
        ID3D11Texture2D *back = nullptr;
        // 显式 IID（等价于 IID_ID3D11Texture2D），避免 IID_PPV_ARGS 展开出的 __uuidof 扩展 token 警告。
        static constexpr IID IID_TEX2_D = {.Data1 = 0x6f15aaf2,
                                           .Data2 = 0xd208,
                                           .Data3 = 0x4e89,
                                           .Data4 = {0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c}};
        void *back_tmp = nullptr;
        const HRESULT get_hr = impl_->swap->GetBuffer(0, IID_TEX2_D, &back_tmp);
        if (FAILED(get_hr)) {
            AURORA_LOG_ERROR("d3d11", "ensure_swap_chain: GetBuffer failed, hr=", get_hr);
            return false;
        }
        back = static_cast<ID3D11Texture2D *>(back_tmp);
        const HRESULT rtv_hr = impl_->device->CreateRenderTargetView(back, nullptr, &impl_->rtv);
        safe_release(back);
        if (FAILED(rtv_hr)) {
            AURORA_LOG_ERROR("d3d11", "ensure_swap_chain: CreateRenderTargetView failed, hr=", rtv_hr);
            return false;
        }
    }
    // 源纹理与 painter 同尺寸，尺寸变化后（impl_->src 已释放）重建。
    if (impl_->src == nullptr) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const HRESULT tex_hr = impl_->device->CreateTexture2D(&td, nullptr, &impl_->src);
        if (FAILED(tex_hr)) {
            AURORA_LOG_ERROR("d3d11", "ensure_swap_chain: CreateTexture2D failed, hr=", tex_hr);
            return false;
        }
        const HRESULT srv_hr = impl_->device->CreateShaderResourceView(impl_->src, nullptr, &impl_->src_srv);
        if (FAILED(srv_hr)) {
            AURORA_LOG_ERROR("d3d11", "ensure_swap_chain: CreateShaderResourceView failed, hr=", srv_hr);
            return false;
        }
    }
    dev_w_ = w;
    dev_h_ = h;
    return true;
}

auto D3D11Surface::begin_frame(int width, int height) -> Result<bool> {
    const float s = scale_factor();
    dev_w_ = std::max(1, static_cast<int>(std::lround(static_cast<float>(width) * s)));
    dev_h_ = std::max(1, static_cast<int>(std::lround(static_cast<float>(height) * s)));
    // Painter 按 scale 将逻辑 dp 坐标映射到物理像素：begin 传入逻辑尺寸，
    // Painter 内部 ×scale_ 分配物理缓冲；故设置 scale 后传逻辑 w/h（与 Win32Surface 同源）。
    painter_.set_scale(s);
    // 本帧紧接着以不透明底色铺满整块缓冲，故同尺寸帧可跳过 `begin` 的整缓冲清零。
    detail::begin_frame(painter_, width, height, detail::FrameBase{.color = Color{245, 245, 245, 255}});
    // 用不透明背景色填充 painter 缓冲区（与 present() 的 ClearRenderTargetView 颜色一致）。
    // Painter 的 set_pixel 在混合后将 alpha 强制写 255，若缓冲区初始为透明黑(0,0,0,0)，
    // 文字抗锯齿边缘会与黑色混合导致发暗/黑边。预填不透明背景使抗锯齿与正确底色混合。
    // 传逻辑尺寸：Painter 内部 ×scale_ 映射到物理像素，覆盖整个缓冲区。
    painter_.fill_rect(Rect{.origin = Point{.x = 0.0F, .y = 0.0F},
                            .size = Size{.width = static_cast<float>(width), .height = static_cast<float>(height)}},
                       Color{245, 245, 245, 255});
    if (ok_) {
        ensure_swap_chain(dev_w_, dev_h_);
    }
    return Result{true};
}

auto D3D11Surface::upload_region(int x, int y, int w, int h) const -> bool {
    if (impl_->src == nullptr) {
        AURORA_LOG_ERROR("d3d11", "upload_region: impl_->src is null");
        return false;
    }
    x = std::clamp(x, 0, dev_w_);
    y = std::clamp(y, 0, dev_h_);
    w = std::clamp(w, 0, dev_w_ - x);
    h = std::clamp(h, 0, dev_h_ - y);
    if (w <= 0 || h <= 0) {
        AURORA_LOG_ERROR("d3d11", "upload_region: w=", w, " or h=", h, " <= 0");
        return false;
    }
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U);
    // Painter 与 D3D11 纹理均为顶行优先（top-down），直接同行拷贝（RGBA→BGRA swizzle）。
    const std::span painter_data(painter_.data(),
                                 static_cast<std::size_t>(dev_w_) * static_cast<std::size_t>(dev_h_) * 4U);
    const std::span buf_span(buf);
    for (int ry = 0; ry < h; ++ry) {
        const int src_y = y + ry;
        const std::size_t src_row_start =
            ((static_cast<std::size_t>(src_y) * static_cast<std::size_t>(dev_w_)) + static_cast<std::size_t>(x)) * 4U;
        const auto src_row = painter_data.subspan(src_row_start, static_cast<std::size_t>(w) * 4U);
        const std::size_t dst_row_start = static_cast<std::size_t>(ry) * static_cast<std::size_t>(w) * 4U;
        const auto dst_row = buf_span.subspan(dst_row_start, static_cast<std::size_t>(w) * 4U);
        for (std::size_t cx = 0; std::cmp_less(cx, w); ++cx) {
            const std::size_t s = cx * 4U;
            const std::size_t d = cx * 4U;
            dst_row[d + 0] = src_row[s + 2];  // B NOLINT(*-pro-bounds-avoid-unchecked-container-access)
            dst_row[d + 1] = src_row[s + 1];  // G NOLINT(*-pro-bounds-avoid-unchecked-container-access)
            dst_row[d + 2] = src_row[s + 0];  // R NOLINT(*-pro-bounds-avoid-unchecked-container-access)
            dst_row[d + 3] = src_row[s + 3];  // A NOLINT(*-pro-bounds-avoid-unchecked-container-access)
        }
    }
    D3D11_BOX box{};
    box.left = static_cast<UINT>(x);
    box.top = static_cast<UINT>(y);
    box.front = 0;
    box.right = static_cast<UINT>(x + w);
    box.bottom = static_cast<UINT>(y + h);
    box.back = 1;
    impl_->ctx->UpdateSubresource(impl_->src, 0, &box, buf.data(), static_cast<UINT>(w * 4),
                                  static_cast<UINT>(w * h * 4));
    return true;
}

auto D3D11Surface::present() -> Result<bool> {
    if (!ok_ || (impl_->swap == nullptr)) {
        return make_error(ErrorCode::PlatformUnavailable, "D3D11Surface::present: device unavailable.",
                          "No D3D11 adapter; use Win32Surface or HeadlessSurface.", "aurora/window/d3d11_surface.h");
    }
    if ((impl_->rtv == nullptr) || (impl_->src_srv == nullptr)) {
        return make_error(ErrorCode::PlatformUnavailable, "D3D11Surface::present: swap chain not ready.", "",
                          "aurora/window/d3d11_surface.h");
    }
    // CSD 自绘标题栏带（幂等覆绘；未激活时零开销直返）：必须在纹理上传**之前**绘进
    // CPU 帧缓冲——上传的是 painter_ 的像素，装饰只能随缓冲一起上去（与 Win32Surface
    // 的 present 内绘绘时序一致，仅上屏通道不同）。
    win_->paint_decoration(painter_);
    // 增量上传：脏矩形非空时仅更新变化区，否则整帧上传。
    // 向外取整（floor/ceil）覆盖裁剪绘制触及的全部像素，与 Painter 的 ceil/floor 取整一致。
    bool upload_ok = false;
    if (dirty_.empty()) {
        upload_ok = upload_region(0, 0, dev_w_, dev_h_);
    } else {
        bool any_upload = false;
        for (const Rect &r : dirty_) {
            const int x0 = std::max(0, static_cast<int>(std::floor(r.origin.x)));
            const int y0 = std::max(0, static_cast<int>(std::floor(r.origin.y)));
            const int x1 = std::min(dev_w_, static_cast<int>(std::ceil(r.right())));
            const int y1 = std::min(dev_h_, static_cast<int>(std::ceil(r.bottom())));
            const int w = x1 - x0;
            const int h = y1 - y0;
            // 退化（零面积）脏矩形：逻辑坐标下合法、经设备坐标 floor/ceil 取整后塌缩为零高度/宽度，
            // 本就无像素可传。跳过它，既避免无谓报错，也（关键地）不让它把整批上传结果判为失败。
            if (w <= 0 || h <= 0) {
                continue;
            }
            if (upload_region(x0, y0, w, h)) {
                any_upload = true;
            }
        }
        upload_ok = any_upload;
        // 脏集非空但全部为退化矩形（没有任何有效区域被上传）→ 降级整帧上传，
        // 否则本帧变更区域完全未上屏，纹理停留上一帧 → 残影/发虚。
        if (!any_upload) {
            upload_ok = upload_region(0, 0, dev_w_, dev_h_);
        }
    }
    dirty_.clear();

    // 清屏后绘制全屏三角形（GPU 缩放采样源纹理）。
    // 先清 RTV，再上传纹理（避免 GPU 还在读 impl_->src 时写入导致 stall）。
    impl_->ctx->OMSetRenderTargets(1, &impl_->rtv, nullptr);
    // 设置视口（D3D11 默认 viewport 宽高为 0，不设则光栅化全部裁剪 → 白屏）。
    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(dev_w_);
    vp.Height = static_cast<float>(dev_h_);
    vp.MinDepth = 0.0F;
    vp.MaxDepth = 1.0F;
    impl_->ctx->RSSetViewports(1, &vp);
    constexpr std::array clear = {0.96F, 0.96F, 0.96F, 1.0F};
    impl_->ctx->ClearRenderTargetView(impl_->rtv, clear.data());
    // 上传纹理数据（清屏后执行）。
    if (!upload_ok) {
        AURORA_LOG_ERROR("d3d11", "present upload FAILED, skipping draw");
    }
    impl_->ctx->IASetInputLayout(impl_->layout);
    impl_->ctx->VSSetShader(impl_->vs, nullptr, 0);
    impl_->ctx->PSSetShader(impl_->ps, nullptr, 0);
    impl_->ctx->PSSetShaderResources(0, 1, &impl_->src_srv);
    impl_->ctx->PSSetSamplers(0, 1, &impl_->samp);
    impl_->ctx->OMSetBlendState(impl_->bs, nullptr, 0xFFFFFFFFU);
    impl_->ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    impl_->ctx->Draw(3, 0);

    const HRESULT hr = impl_->swap->Present(vsync_ ? 1 : 0, 0);
    if (FAILED(hr)) {
        // device-lost 恢复：标记不可用 + 置重建标志，下次 poll_platform_events
        // 重建 device/swapchain 并触发全量重渲染；request_wake 确保睡眠中的帧循环即刻处理。
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            ok_ = false;
            need_reinit_ = true;
            win_->request_wake();
        }
        return make_error(ErrorCode::PlatformUnavailable, "D3D11Surface::present failed.", "",
                          "aurora/window/d3d11_surface.h");
    }
    ++frame_;
    return Result{true};
}

}  // namespace aurora

#endif  // AURORA_BACKEND_D3D11
