# CHG-090 wgpu 双宿主几何原语转发

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-090 |
| 提出日期 | 2026-11-25 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `WgpuX11Surface` / `WgpuWin32Surface` 各新增四枚 `Surface` 虚方法覆写（`minimize` / `toggle_maximize` / `set_fullscreen` / `set_window_mode`），逐槽转发内嵌宿主；不新增公共类型 / 枚举 / 属性键 / 错误码；`SurfaceKind` 与 `PlatformCapabilities` 不变（wgpu 是宿主 + GPU 上屏路径、非独立 kind，能力位按宿主 kind 置位，已随宿主覆盖）；影响判据面：`codespec/specification/06-app-platform.md` 几何 setter 段与已知缺口条目、根目录 `CHANGELOG.md` 的 `Unreleased` Changed 条目。 |

## 动机

1. **用户可见的静默失效。** `Surface::minimize` / `toggle_maximize` / `set_fullscreen` / `set_window_mode` 的基类默认是空实现。`WgpuX11Surface` / `WgpuWin32Surface` 组合内嵌宿主却未覆写这四槽——标题栏按钮、快捷键、应用级几何恢复调用了公共入口，OS 侧无任何反应，且能力位按宿主 kind 已声称支持（`runtime_window_mode` / `runtime_fullscreen` 对 Win32 / X11 均为 true），调用方无从降级。D3D11 与 WgpuWayland 此前已补四槽转发，同源两面落后。

2. **宿主侧能力齐备，补转发是最小闭包。** `Win32Host` 与 `X11Surface` 均已实现四槽（`set_window_mode` 为几何恢复的实际入口），两个 GPU 面只需逐槽转发内嵌宿主，不复制任何 OS 逻辑、不引入新依赖。范围裁定为四槽而非规格 §已知缺口字面登记的三枚：`set_window_mode` 不补，则「读档恢复窗口模式」在 wgpu 后端仍静默失效，与本次补齐意图直接冲突；四槽亦与两个已补范式后端完全一致。

3. **编译矩阵可实证。** 两个面分属不同平台宏（`AURORA_BACKEND_WIN32` / `AURORA_BACKEND_X11`），本机 Windows 与 WSL Ubuntu 均有完整 Rust + libclang + C++ 工具链，可各配置一个 `AURORA_BACKEND_GPU_WGPU=ON` 构建做真实编译，而非仅靠 `-fsyntax-only` 与同构对照。

## 变更内容

### 1 WgpuWin32Surface 四槽转发

在 `include/aurora/window/wgpu_win32_surface.h` 的 `begin_window_move` / `begin_window_resize` 相邻处新增四枚覆写，逐槽转发共享宿主 `win_`：

- `minimize()` → `win_->set_window_mode(WindowMode::Minimized)`（与 `Win32Surface` / `D3D11Surface` 同源口径）；
- `toggle_maximize()` → 按 OS 实值 `IsZoomed(win_->hwnd())` 下发 `Normal` / `Maximized`；
- `set_fullscreen(bool on)` → `win_->set_fullscreen(on)`（borderless 全屏，含几何还原）；
- `set_window_mode(WindowMode m)` → `win_->set_window_mode(m)`（几何恢复入口）。

`begin_window_move` / `begin_window_resize` 已在本类实现，保持原样。

### 2 WgpuX11Surface 四槽转发

在 `include/aurora/window/wgpu_x11_surface.h` 的宿主转发段新增四枚覆写，逐槽转发内嵌 `host_`（`X11Surface`）：

- `minimize()` / `toggle_maximize()` / `set_fullscreen(bool on)` / `set_window_mode(WindowMode m)` → `host_->` 同名方法。

X11 宿主未覆写 `begin_window_move` / `begin_window_resize`（基类空实现），本类不补该两槽的透传——转发到空实现不产生可观测差异，且与 X11 宿主口径一致。

### 3 不变面

- 不新增 `SurfaceKind` 项、不改 `PlatformCapabilities` 的置位规则：宿主 kind 已覆盖 `runtime_window_mode` / `runtime_fullscreen`。
- 不改 GPU / 软件路径分流、帧调度、swapchain、错误码与日志。
- 不改两个面的构造签名、析构与所有权。

### 4 测试与验证策略

- **真实编译**：Windows `build-wgpu`（`AURORA_BACKEND_GPU_WGPU=ON` + `AURORA_BACKEND_WIN32=ON`）编译 `WgpuWin32Surface` 头；WSL Ubuntu `build-wgpu`（`AURORA_BACKEND_GPU_WGPU=ON` + `AURORA_BACKEND_X11=ON`）编译 `WgpuX11Surface` 头。两处均经 cargo 真实构建 `wgpu-native` 静态库。
- **行为判据边界**：机器无可用 GPU adapter 时 `is_available()` false，无法做窗口模式往返的像素/几何断言；不新增依赖 GPU 硬件的单测，也不伪造 adapter。本轮判据止于「四槽在目标宏组合下真实编译 + 逐槽转发与同族后端同源」，OS 层往返仍需真机验证，如实标注未实测。
- **门禁**：格式 dry-run、文档一致性、改动 TU 增量 clang-tidy。

## 验收判据

1. 两个目标宏组合下，四槽覆写均真实编译通过（非 `-fsyntax-only`、非宏未展开的空转）。
2. 转发目标与同族后端一致：Win32 面同 `D3D11Surface`，X11 面同 `WgpuWaylandSurface` 的 `host_->` 范式。
3. `SurfaceKind` / 能力位矩阵零改动。
4. 规格已知缺口条目改写、CHANGELOG 登记；文档与提案门禁全绿。
5. 真机几何往返不在本机判据内，提案实施记录须如实标注「未实测」。

## 回写落点

- `codespec/specification/06-app-platform.md`：几何 setter 现状段补两个面的转发说明；已知缺口条目移除该条并说明归属。
- 变更记录：`Unreleased` Changed 记「wgpu 双宿主补齐窗口模式转发」。
## 实施记录

- 四槽落码：`WgpuX11Surface` 四槽内联转发 `host_`；`WgpuWin32Surface` 三槽内联转发 `win_`、`toggle_maximize` 在同族 `.cpp` 以 `IsZoomed` 实值判档后下发，`begin_window_move` / `begin_window_resize` 既有实现不动。
- 双构建真编：Windows `build-wgpu`（`AURORA_BACKEND_GPU_WGPU=ON` + `AURORA_BACKEND_WIN32=ON`，`x86_64-pc-windows-gnu`）与 WSL Ubuntu `build-wgpu-wsl`（同开关 + `AURORA_BACKEND_X11=ON`）各自经 cargo 真实构建 `wgpu-native` 后编过 `wgpu_win32_surface.cpp` / `wgpu_x11_surface.cpp`，两端 `BUILD_EXIT=0`。
- 符号证据：Windows 目标文件含四个 `WgpuWin32Surface` 覆写符号、对 `Win32Host::set_fullscreen` / `set_window_mode` 的引用与 `IsZoomed` 引用；WSL 目标文件含 `WgpuX11Surface` 四槽符号。`SurfaceKind` / 能力位矩阵零改动。
- 验证：格式 dry-run 通过；文档一致性三项门禁全绿；wgpu 构建数据库的增量 clang-tidy 四个 TU 全分析、0 finding。
- **未实测项**：本机无可用 GPU adapter，窗口模式往返的 OS 几何/像素断言未跑；真机验收仍依赖各宿主探针，本轮不声称该层已验证。
- 本提案：验收判据逐条取得证据、文档回写完成后状态流转至已归档。
