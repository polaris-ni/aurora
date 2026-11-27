# CHG-098 wgpu macOS Metal 宿主表面：WgpuMacOSSurface 补齐第四腿

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-098 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | 新增 `include/aurora/window/wgpu_macos_surface.h` 与 `src/aurora/window/wgpu_macos_surface.cpp`；`MacOSSurface` 新增内容视图访问器（公共 API，随门禁刷新 schema）；`WgpuRhiOptions` 扩展 Metal layer 装配入口与 `wgpu_rhi.cpp` 的 surface 创建 Metal 分支；`window_factory.cpp` 的 macOS wgpu 工厂路由；`cmake/AuroraBackends.cmake` 的 OBJCXX 文件表；`tests/unit/utest_native_surfaces.cpp` 与 `tests/integration/itest_wgpu_present.cpp` 的守卫与断言；`codespec/ARCHITECTURE.md` 宿主矩阵与 `codespec/specification/06-app-platform.md` 对应陈述；根目录 `CHANGELOG.md` Unreleased 条目。不改 `SurfaceKind` / `PlatformCapabilities` 置位规则、不改 wgpu ABI 守卫、不改另三腿。 |

## 动机

1. **macOS 原生后端无 GPU 上屏路径，GPU 栅格只能离屏。** `MacOSSurface` 无 `gpu_backend()` 覆写（`src/aurora/window/macos_surface.cpp` 全文无 `gpu_backend` / `set_present_dirty`），wgpu 宿主表面仅 Win32 / X11 / Wayland 三腿。wgpu-native 本身支持 Metal，`cmake/AuroraBackends.cmake` 已在 Apple 上补链 Metal / Foundation / QuartzCore / CoreFoundation 框架——缺的只是 macOS 宿主接缝。后果是 macOS 上 GPU 栅格恒走离屏，或绕道 GLFW / OpenGL 后端（后者在 macOS 属弃用 API）。

2. **三腿中 X11 / Wayland 的组合内嵌宿主模式与 macOS 同构，照抄即可。** `WgpuX11Surface` / `WgpuWaylandSurface` 持有内嵌宿主（`host_`），begin_frame / painter / present 全委托宿主，窗口模式四槽与 `set_present_dirty` 逐槽转发，`paces_frames()` 按 `gpu_ && vsync_` 判定；软件回退 present 委托宿主。macOS 侧 `MacOSSurface::Impl` 是 public struct（`macos_surface.h:209`），`NSWindow *window` / `NSView *view` 均已在（`macos_surface.cpp:102-103`）——Metal layer 的挂载点（view）与句柄（`native_handle()` 返回 `NSWindow *`）皆现成。

3. **surface 创建只差 Metal 分支。** `WgpuRhi::Impl::create_surface()`（`src/aurora/render/gpu/wgpu_rhi.cpp:1024-1076`）Windows 走 `WGPUSurfaceSourceWindowsHWND`、Linux 按 `linux_host` 分 Wayland / Xlib，`#else` 分支现直接报错。webgpu-headers 已有 `WGPUSurfaceSourceMetalLayer`（`third_party/wgpu-native/ffi/webgpu-headers/webgpu.h:3201-3217`，sType `WGPUSType_SurfaceSourceMetalLayer`），字段为 `CAMetalLayer *`—— ObjC 装配收敛在新腿的 ObjC++ TU 内完成，`wgpu_rhi.cpp` 只持 `void *` 不解引用，RHI 层零 ObjC 污染。

## 变更内容

### 1 WgpuMacOSSurface（组合内嵌宿主，抄 X11 / Wayland 模式）

新文件守卫 `#if defined(AURORA_BACKEND_GPU_WGPU) && defined(AURORA_BACKEND_MACOS)`（空 TU 模式，与另三腿一致）。成员 `host_`（`MacOSSurface`，由本类构造持有）、`gpu_`（`WgpuRhi`）、`sink_`、`gpu_dead_`、`vsync_` 与观测计数器：

- 构造：建 `MacOSSurface` → 在 ObjC++ 实现内为内容视图装配 `CAMetalLayer`（`wantsLayer = YES` + 挂层）→ `WgpuRhiOptions` 填 Metal layer 指针与 vsync → `WgpuRhi` valid 则持 GPU + `Sink`；`WgpuRhi` 不可用（无 adapter 等）时如实降级为纯软件宿主面（与 X11 腿同口径，不静默谎报 GPU）。
- begin_frame / painter / present / 事件与几何槽：全委托 `host_`；窗口模式四槽（`minimize` / `toggle_maximize` / `set_fullscreen` / `set_window_mode`）逐槽转发（对齐 CHG-090 范式）；`set_present_dirty` 不转发——macOS 软件上屏是 CGImage 整帧合成，无脏区概念，按宿主空实现口径不覆写。
- `gpu_backend()` 返回 `sink_.get()`；`paces_frames() = gpu_ && vsync_`；`native_handle()` 转发宿主；软件回退 present 委托 `host_->present()`。
- `Sink::begin_frame` 按 dp 比折算设备像素（抄 X11 腿），失败置 `gpu_dead_` 永久回退软件；`end_frame` 回放 CSD 装饰 DL（若宿主申报）后 `rhi_->end_frame()`。

### 2 MacOSSurface 内容视图访问器

`MacOSSurface` 新增访问器（如 `content_view()`）以 `void *` 承载 `NSView *`，`///` 注释按规范写全；供 wgpu 腿取层挂载点。公共 API 增量走 `aurora_api_json` 刷新与 `check_api_schema_sync` 门禁。不动 `Impl` 既有成员与既有可见性。

### 3 WgpuRhi 的 Metal surface 创建分支

`WgpuRhiOptions` 扩展一枚字段（如 `void *metal_layer`，默认空）承载 CAMetalLayer 指针；`create_surface()` 的平台分支新增 `AURORA_PLATFORM_MACOS` 腿：layer 为空如实报错（复用既有 `renderer-unavailable` 口径），非空则填 `WGPUSurfaceSourceMetalLayer`。RHI 层不包含任何 ObjC 语法，头文件平台无污染。Windows / Linux 分支与 `linux_host` 语义零改动。

### 4 工厂路由与构建接线

`window_factory.cpp` 新增 macOS wgpu 分支：按 `RendererPreference::GpuWgpu` 强制路由到 `WgpuMacOSSurface`，失败报 `renderer-unavailable` 不降级（与另三腿同口径）；`create_window(WgpuOptions)` 的宿主硬序补 macOS 腿。`AuroraBackends.cmake` 把新 `.cpp` 纳入 OBJCXX foreach 文件表（同 `macos_surface.cpp`）；Apple 框架链已含 Metal / QuartzCore，零新增。

### 5 不变面

不新增 `SurfaceKind` 项、不改 `PlatformCapabilities` 置位规则（wgpu 仍是宿主 + GPU 上屏路径、非独立 kind）；不改 wgpu ABI 守卫（CHG-093 口径）；不改另三腿任何行为；不改 `MacOSSurface` 软件上屏路径；不新增第三方依赖。

### 6 测试与验证策略

- **真实编译**：本机配置 `AURORA_BACKEND_GPU_WGPU=ON` + `AURORA_BACKEND_MACOS=ON` 构建经 cargo 真实构建 wgpu-native（Rust 工具链经国内镜像安装），新腿与 RHI Metal 分支均真实编译而非 `-fsyntax-only`。
- **静态钉子**：`utest_native_surfaces.cpp` 照既有 static_assert 范式补 macOS 腿段（wgpu 面必须覆写 `set_cursor` 等宿主契约）；`itest_wgpu_present.cpp` 守卫扩 `AURORA_BACKEND_MACOS`，缺 adapter / 无会话用 `AURORA_TEST_SKIP`。
- **行为判据边界**：本机无 Metal 硬件断言不可行时，像素级 GPU 上屏往返如实标注未实测，交真机 / CI 把关；不伪造 adapter。
- **门禁**：`check_api_schema_sync`（先刷 `aurora_api_json`）、`check_naming_conventions`、`check_api_budget`、`check_doc_comments`、`lint`（改动 TU）、`format-check`、文档三项门禁。

## 验收判据

1. `AURORA_BACKEND_GPU_WGPU=ON` + `AURORA_BACKEND_MACOS=ON` 构建下 `wgpu_macos_surface.cpp` 与 `wgpu_rhi.cpp` Metal 分支真实编译通过、链接成功（BUILD_EXIT=0），非宏未展开空转。
2. 转发目标与同族后端同源：四槽 / 事件 / 几何 / `native_handle` 委托 `host_`，与 `WgpuX11Surface` 范式逐槽对照；`SurfaceKind` / 能力位矩阵零改动。
3. `utest_native_surfaces` macOS 腿 static_assert 段在目标宏组合下生效；`itest_wgpu_present` macOS case 编入且 skip 桩按实现面正确（有 adapter 真跑、无 adapter SKIP）。
4. `MacOSSurface` 新访问器过全量公共 API 门禁（schema 刷新、命名、注释、预算）。
5. ARCHITECTURE 宿主矩阵与 06-app-platform 陈述改写、CHANGELOG 登记；文档与提案门禁全绿。
6. 本机不可实测项（如无 Metal adapter 的像素往返）在实施记录如实申报，不据离屏或软件路径结果推断。

## 回写落点

- `codespec/ARCHITECTURE.md` 宿主矩阵表（:291-302 一带）补 `WgpuMacOSSurface` 行；wgpu 概述段四腿口径。
- `codespec/specification/06-app-platform.md`：四槽转发现状段（:295 一带）与能力位表（:508 一带）按新腿补述。
- `codespec/specification/03-layout-render.md` §8.8：新腿段落、后端表行与测试陈述按四腿口径补述。
- 根目录变更记录（CHANGELOG.md，Unreleased Added 记「wgpu macOS Metal 宿主表面」与 MacOSSurface 新访问器）与公共 API schema 生成物（aurora_api.json）不属 codespec 树，按 AGENTS.md 硬规则 5 不列为回写落点，实际已同步。
- 本提案在判据齐备后流转至已归档；落码开始时置为实施中。

## 实施记录

- 落码：新文件 `include/aurora/window/wgpu_macos_surface.h`、`src/aurora/window/wgpu_macos_surface.cpp`（守卫 `AURORA_BACKEND_GPU_WGPU ∧ AURORA_BACKEND_MACOS`，空 TU 模式；Metal 层挂专用子视图 `AuroraMacMetalView`，`hitTest:` 事件穿透 + autoresizing 随父）；`MacOSSurface::content_view()`（`void *` 承载 `NSView *`）；`WgpuRhiOptions.metal_layer` 字段与 `WgpuRhi::Impl::create_surface()` 的 `AURORA_PLATFORM_MACOS` 分支；`window_factory.cpp` macOS wgpu 路由；`AuroraBackends.cmake` 的 OBJCXX 文件表。**判据 1-5 兑现**：`build-wgpu-macos`（`AURORA_BACKEND_GPU_WGPU=ON` + `AURORA_BACKEND_MACOS=ON`，wgpu-native 经 cargo 真实构建）编译链接成功、全量 ctest 489/489 全绿；`utest_native_surfaces` macOS 腿 static_assert 编入生效；`aurora_api.json` 已随新访问器刷新，过 schema / 命名 / 注释 / 预算门禁；ARCHITECTURE 宿主矩阵、06-app-platform、03-layout-render §8.8、CHANGELOG 同批改写并过文档三项门禁。
- 实施中追加落点（提案影响面未逐列，同批补齐）：
  - e2e harness 的 wgpu 开窗分支守卫漏 macOS（`tools/include/e2e/harness.h` 的 `Backend::Wgpu` 段补 `|| AURORA_BACKEND_MACOS`），否则 `itest_wgpu_present` 的 macOS 腿整段编不进。
  - `include/aurora/window/window.h` 两处 `WgpuOptions` 守卫/声明漏 macOS（择序注与 `create_window(WgpuOptions)` 声明的 `#if` 补 `AURORA_BACKEND_MACOS`），已修。
  - 新增 `WgpuMacOSSurface::sync_metal_layer_scale(scale)`：`CAMetalLayer.contentsScale` 逐帧对齐宿主缩放，落 `Sink::begin_frame` 首行——drawable 尺寸 = bounds × contentsScale，须先于按设备像素的 RHI configure 到位。
- 如实申报（判据 6）：本机为 Intel 黑苹果且 GPU 加速不可用，`WgpuRhi` 取不到 Metal adapter，`itest_wgpu_present` 四用例按设计在本机 SKIP——其中强制路由用例 `gpu_wgpu_preference_routing` 真跑到错误分支、`renderer-unavailable` 断言实际通过（不静默降级）；**像素级 GPU 上屏往返未实测**，须交 Metal adapter 可用的真机 / CI 把关，不据离屏或软件路径结果推断。
- 门禁申报：本机无 clang-tidy，改动 TU 的增量 `lint` 交 CI 裁决；`format-check` 与生成折行管线随另一提案（同批生成物）用 clang-format 22.1.0 闭环，`error_codes.gen.h` diff 收敛到一处实质变更、折行与 HEAD 同口径。
