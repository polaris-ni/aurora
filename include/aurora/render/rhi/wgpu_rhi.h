#pragma once

// ============================================================
// wgpu_rhi.h — GPU 栅格后端：DisplayList 的 wgpu（WebGPU C API）消费者
// ------------------------------------------------------------
// 跨平台 GPU 主力路径（策略 B）：同一套 WGSL 管线覆盖 Vulkan / D3D12 / Metal / GLES，
// 经 third_party/wgpu-native（Rust 源码静态库，AURORA_BACKEND_GPU_WGPU）交付。
// 与 `GpuGlRhi` 平级：同为 `RhiBackend` + `RhiFrameSink` 实现，命令语义、批切分与
// 裁剪/混合口径以 GL 路径与软件路径为同源参照（specification/03-layout-render.md §8.7）。
//
// 本类仅在 `AURORA_BACKEND_GPU_WGPU=ON` 时存在（区别于 GpuGlRhi 的恒编译口径）：
// 实现 TU 链接 Rust 静态库，特性关闭时库内无该目标文件，声明亦不导出。
// wgpu 头（webgpu.h / wgpu.h）不外泄：全部资源持有关于 `Impl`（pimpl）。
// ============================================================

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include "aurora/core/enum_traits.h"
#include "aurora/render/rhi/rhi_backend.h"
#include "aurora/render/rhi/rhi_frame_sink.h"

#ifdef AURORA_BACKEND_GPU_WGPU

namespace aurora::rhi {

/// @brief wgpu 后端装配选项。
struct WgpuRhiOptions {
    /// @brief 底层图形 API 选择。Auto 按 wgpu 平台偏好（Windows: D3D12 → Vulkan → GLES；
    /// Linux: Vulkan → GLES；macOS: Metal）。
    enum class Backend : std::uint8_t {
        Auto,  ///< 平台默认优先级链
        Vulkan,  ///< 显式 Vulkan
        D3D12,  ///< 显式 D3D12（仅 Windows）
        Metal,  ///< 显式 Metal（仅 macOS/iOS）
        GLES,  ///< 显式 OpenGL ES（兼容兜底，能力受限：无 compute）
    };

    Backend backend = Backend::Auto;  ///< 底层图形 API 选择，默认 Auto 按平台偏好链

    /// @brief Linux 原生窗口协议：两个 void* 句柄无法自述归属，须显式判别
    /// （Xlib 与 Wayland 的 surface 创建走不同 `WGPUSurfaceSource*` 链）。Win32 忽略。
    enum class LinuxHost : std::uint8_t {
        X11,  ///< Xlib：native_display = `Display*`，native_window = XID `Window`
        Wayland,  ///< Wayland：native_display = `wl_display*`，native_window = `wl_surface*`
    };

    LinuxHost linux_host = LinuxHost::X11;  ///< Linux 原生窗口协议判别（Win32 忽略），默认 X11

    /// @brief 原生窗口句柄（`Surface::native_handle()` 口径：Win32 为 HWND，X11 为
    /// XID `Window`，Wayland 为 `wl_surface*`——Linux 下须同时给 `native_display`，
    /// 协议按 `linux_host` 判别）。`nullptr` = 离屏模式（渲染目标为内部纹理，供
    /// `read_pixels` 读回；无 swapchain，测试/探针通道）。
    void *native_window = nullptr;

    /// @brief 原生显示连接（X11 `Display*` / Wayland `wl_display*`，按 `linux_host`
    /// 判别；Win32 忽略）。
    void *native_display = nullptr;

    /// @brief Metal 层（macOS `CAMetalLayer *`，以 `void *` 承载；其余平台忽略）。
    ///
    /// surface 创建走 `WGPUSurfaceSourceMetalLayer`，层由宿主面（`WgpuMacOSSurface`）装配——
    /// RHI 层只持指针不解引用，零 ObjC 语法。`nullptr` = 离屏模式（macOS 上同其余平台口径，
    /// 渲染目标为内部纹理）。
    void *metal_layer = nullptr;

    /// @brief 离屏模式初始尺寸（设备像素；非离屏模式忽略，`begin_frame` 可再重设）。
    int offscreen_width = 0;
    int offscreen_height = 0;  ///< 离屏模式初始高度（设备像素；口径同 `offscreen_width`）。

    /// @brief 垂直同步（FIFO）。离屏模式无意义。
    bool vsync = true;
};

/// @brief GPU 栅格后端：`DisplayList` 的 wgpu 消费者（`RhiBackend` + `RhiFrameSink`）。
///
/// 与 `GpuGlRhi` 同构的命令消费口径：`submit` 只做「命令 → 顶点/状态」翻译，GPU 调用
/// 集中在批提交与帧收尾；批切分保序不重排（管线/裁剪/纹理变化即断批）。裁剪统一
/// shader 内 SDF alpha（不用 scissor），与软件路径逐像素交叠语义同源。
///
/// 初始化失败（无可用 adapter / device 申请失败 / 着色器编译失败）→ `valid()` 为 false，
/// 调用方整体回退软件路径，不做逐命令混合（对齐 `RhiFrameSink::begin_frame` 契约）。
///
/// 能力位（`capabilities()`）：gpu=true；compute 随所选后端（Vulkan/D3D12/Metal=true，
/// GLES=false）——true 时已有实路径：静态大图整条 mip 链由 compute shader（2×2 box
/// 降采样）生成，DrawImage 缩小采样走三线性 mip；native_surface_import 本轮为 false——
/// wgpu-native C API（v29）未暴露外部共享纹理导入入口，兑现路径随上游 C API 扩展
/// （探测回退契约不变）。
///
/// 材质效果命令（BackdropFilter/Refraction/ColorMatrix/Noise/ShadowSDF/BorderGradient/
/// Ellipse/EllipseStroke）本轮同样未申报能力位：按能力位降级——跳过该命令、
/// `FrameStats::skipped_cmds` 自增、每种命令首次跳过记一条 Warn（口径见
/// `specification/03-layout-render.md` §11.2）。
///
/// @note Thread: main-thread only（wgpu device/surface 所属线程）
class WgpuRhi final : public RhiBackend, public RhiFrameSink {
  public:
    /// @brief 帧级诊断计数（性能观测 / 测试断言；与 GpuGlRhi::FrameStats 同意形）。
    struct FrameStats {
        std::uint32_t draw_calls = 0;  ///< 批提交次数（= 渲染 pass 内 draw 数）
        std::uint32_t vertices = 0;  ///< 本帧提交顶点数
        std::uint32_t skipped_cmds =
            0;  ///< 本帧因效果能力位未申报而降级跳过的材质效果命令条数（未知命令值不计；逐帧 `begin_frame` 复位）
    };

    /// @brief 默认构造：不初始化 wgpu（`valid()` 为 false），供占位与测试桩场景。
    WgpuRhi();
    /// @brief 装载构造：创建 instance/adapter/device（+ 离屏目标或 swapchain surface）。
    /// 失败时 `valid()` 为 false，不抛异常。
    /// @param options 装配选项：后端选择、原生窗口句柄、vsync 与离屏初始尺寸。
    explicit WgpuRhi(const WgpuRhiOptions &options);
    /// @brief 析构：经 pimpl 释放全部 wgpu 资源（批、目标纹理、读回缓冲、device/instance）。
    ~WgpuRhi() override;
    WgpuRhi(const WgpuRhi &) = delete;
    auto operator=(const WgpuRhi &) -> WgpuRhi & = delete;
    WgpuRhi(WgpuRhi &&) = delete;
    auto operator=(WgpuRhi &&) -> WgpuRhi & = delete;

    /// @brief wgpu 资源是否就绪（构造成功且未发生设备丢失级失败）。
    /// @return `true` = device 就绪可用；`false` = 初始化失败或设备丢失（永久回退）。
    [[nodiscard]] auto valid() const -> bool;

    /// @brief 后端名标识（供选择逻辑与诊断日志的稳定字符串）。
    /// @return 恒为 `"gpu-wgpu"`。
    [[nodiscard]] auto name() const -> std::string_view override { return "gpu-wgpu"; }

    /// @brief 命令消费面视图（`DisplayList::replay` 入口）；帧调度与命令消费同对象。
    /// @return 本对象自身引用（`*this`）。
    [[nodiscard]] auto backend() -> RhiBackend & override { return *this; }

    /// @brief 消费一条命令（翻译进当前批；提交延迟到批切换/帧尾）；帧外提交的命令不消费。
    /// @param cmd 命令类型（`DrawCmd` 枚举项）。
    /// @param data 与该命令对应的载荷参数。
    auto submit(const DrawCmd &cmd, const CmdData &data) -> void override;

    /// @brief RhiFrameSink 帧起点：结清上帧未消费读回、复位帧状态并获取本帧渲染目标
    ///        （swapchain 尺寸变化时重配；离屏目标按需重建）。
    /// @param device_width 帧缓冲宽（设备像素，须为正）。
    /// @param device_height 帧缓冲高（设备像素，须为正）。
    /// @param scale 系统缩放系数（非正值按 1.0 处理）。
    /// @return `false` = 本帧不可绘（设备未就绪、取帧/重配/建目标失败；设备丢失级失败为永久回退）。
    [[nodiscard]] auto begin_frame(int device_width, int device_height, float scale) -> bool override;
    /// @brief RhiFrameSink 帧尾：落地挂起批、关 pass、提交命令缓冲；swapchain 模式上屏，
    ///        离屏模式按需登记读回拷贝与映射。
    auto end_frame() -> void override;

    /// @brief 本帧（自 `begin_frame` 起）累计诊断计数。
    /// @return 帧内统计快照（未初始化时返回零值）。
    [[nodiscard]] auto stats() const -> FrameStats;

    /// @brief 字形图集页边长（默认 1024；须在 `begin_frame` 前设置，非正值忽略）。
    /// 常规消费者无须调用；测试用小页覆盖「满页开新页 / 页数封顶 LRU 淘汰」路径。
    /// @param side 图集页边长（像素，非正值为无效输入、不改状态）。
    auto set_glyph_page_size(int side) const -> void;

    /// @brief 离屏读回通道开关（默认 `true`，即每帧 `end_frame` 录一次目标纹理 → MAP_READ
    /// 缓冲拷贝并登记 `bufferMapAsync`）。仅供离屏诊断通路（`read_pixels`）使用。
    ///
    /// 关掉它用于**连帧提交而不逐帧读回**的场合（吞吐基准、队列排空测量）：读回缓冲是单块
    /// 复用缓冲，帧尾登记映射后必须由 `read_pixels` 或下一帧 `begin_frame` 结清，否则
    /// wgpu 会对「向映射中的缓冲提交拷贝」报 Validation Error（Rust panic 经 C FFI 不可
    /// unwind）。关闭期间 `read_pixels` 返回 false；重新打开后的**下一帧**起才有读回数据。
    ///
    /// 真窗口（swapchain）模式不登记读回，本开关无作用。
    /// @param on `true` = 帧尾登记读回拷贝与映射；`false` = 跳过（期间 `read_pixels` 返回 false）。
    auto set_readback_enabled(bool on) const -> void;

    /// @brief 区域效果 compute 路开关（默认 `true`）：置 false 后 `BlurRegion`/`BlendRegion`/
    /// `MaskRegion`（画布路与层路）整体强制走**片元兜底路**，如同 compute 管线未建成。
    ///
    /// 仅供基准对比（`bench_gpu` 场景六「compute vs 片元帧成本」）与两路行为差异诊断；
    /// `cs_mip` 大图重采样不受本开关影响。两路语义同源（`blur_tap`/`blend_rgb`/`mask_base`
    /// 单一来源），像素差异仅 quantization 顺序级别（见规格 §8.8）。
    /// @param on `true` = compute 管线就绪时走 compute 路；`false` = 三效果族整体强制片元兜底路。
    auto set_compute_effects_enabled(bool on) const -> void;

    /// @brief 当前帧内容读回（RGBA8，行序自上而下）。仅供诊断/快照/容差 golden。
    /// 调用窗口：`end_frame` 之后、下一次 `begin_frame` 之前。返回 false = 不可用或失败。
    /// @param out 输出参数：成功时被整帧像素字节覆写。
    /// @return `true` = 读回成功；`false` = 读回关闭、非离屏模式或映射失败。
    [[nodiscard]] auto read_pixels(std::vector<std::uint8_t> &out) const -> bool;

    /// @brief RhiBackend 能力位（specification/03 §8.7）：device 就绪时 gpu=true，compute 随
    ///        所选后端（GLES=false）；native_surface_import 恒 false。
    /// @return 能力位快照（device 未就绪时为全默认值，gpu=false）。
    [[nodiscard]] auto capabilities() const -> RhiCapabilities override;

    /// @brief 取常驻流式纹理槽（键寻址，槽复用、尺寸变化就地重定义；与 `DrawImage`
    /// 流式分支共享同一存储）。@return 句柄（非零）；`0` = 后端不可用。
    /// @param key 常驻槽键（句柄即此键）。
    /// @param width 纹理宽（像素）。
    /// @param height 纹理高（像素）。
    [[nodiscard]] auto acquire_stream_image(std::uint64_t key, int width, int height) -> StreamImageId override;

    /// @brief 流式图像增量更新：`pixels` 为整图像素基址（RGBA8 直色非预乘），
    /// `stride_bytes` 行跨距字节数（`0` = 紧凑行），脏矩形 (x,y,w,h) sub-upload
    /// （wgpu `queueWriteTexture` + bytes_per_row/rows_per_image 布局参数）。
    /// 越界脏矩形与非正宽高按契约忽略；上传前先落地挂起批，避免帧内读到半新内容。
    /// @param id acquire_stream_image 返回的槽句柄（`0` 或未知槽忽略）。
    /// @param pixels 整图像素基址（RGBA8 直色非预乘；空指针忽略）。
    /// @param stride_bytes 行跨距字节数；`0` 表示紧凑行（宽 × 4）。
    /// @param x 脏矩形左上角 x（像素）。
    /// @param y 脏矩形左上角 y（像素）。
    /// @param w 脏矩形宽（像素，非正值忽略）。
    /// @param h 脏矩形高（像素，非正值忽略）。
    auto update_stream_image(StreamImageId id, const std::uint8_t *pixels, std::size_t stride_bytes, int x, int y,
                             int w, int h) -> void override;

    /// @brief 释放流式图像槽（纹理由已录制 bind group 引用保活，无须先落地待提交批；
    /// 句柄此后无效，未知句柄与重复释放无害）。
    /// @param id 要释放的槽句柄。
    auto release_stream_image(StreamImageId id) -> void override;

    /// @brief 原生表面导入：wgpu-native v29 C API 无外部共享纹理导入入口 → 单次告警并
    /// 返回 `0`，调用方回退 CPU 上传路径（契约行为与 GL 后端一致，能力位恒 false）。
    /// @param frame 待导入的原生帧（本实现不消费）。
    /// @return 恒 `0`（导入不可用）。
    [[nodiscard]] auto import_native_surface(const NativeSurfaceFrame &frame) -> StreamImageId override;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace aurora::rhi

namespace aurora {
AURORA_ENUM_STRINGIFY(rhi::WgpuRhiOptions::Backend, rhi::WgpuRhiOptions::Backend::Auto,
                      rhi::WgpuRhiOptions::Backend::Vulkan, rhi::WgpuRhiOptions::Backend::D3D12,
                      rhi::WgpuRhiOptions::Backend::Metal, rhi::WgpuRhiOptions::Backend::GLES);
AURORA_ENUM_STRINGIFY(rhi::WgpuRhiOptions::LinuxHost, rhi::WgpuRhiOptions::LinuxHost::X11,
                      rhi::WgpuRhiOptions::LinuxHost::Wayland);
}  // namespace aurora

#endif  // AURORA_BACKEND_GPU_WGPU
