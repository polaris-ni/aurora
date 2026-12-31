# CHG-185 窗口公共接口实现离头与 GLFW 构造去异常化

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-185 |
| 提出日期 | 2026-12-26 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.PERF.API.TOKEN-EFFICIENCY.001 |
| 影响面 | include/aurora/window/window.h、surface.h、wasm_surface.h、platform.h、glfw_surface.h 的实现落位与构造失败语义；新增 src/aurora/window/window.cpp、headless_surface.cpp、surface_defaults.cpp、wasm_surface.cpp、linux_platform.cpp；window_factory.cpp 与 check_pimpl_isolation.py 同步调整；公共 API 签名除新增 GlfwSurface::is_available() 与移除构造异常语义外不变 |

## 动机

窗口模块公共头存在一组同源的实现外溢与失败分层不一致问题：

1. `window.h` 的 `Window` 帧管线实现（`present_root` / `evaluate_dirty_plan` / `run_layout` / `run_paint` / HUD 合成 / GPU 帧路径）全部内联，且框架私有的 `detail::ContentInsetRoot` 定义也占据公共头依赖面，违反「非模板纯逻辑离头」约定。
2. `surface.h` 的 `HeadlessSurface` 约两百行实现整体内联，`Surface::save_snapshot` 默认实现把 `render/png.h`、`wait_events` 默认实现把 `<thread>` 强加给全部包含者；无头表面是全部单测的像素基座，离头收益覆盖整个测试编译面。
3. `wasm_surface.h` 约 580 行实现全内联且 `#include <emscripten.h>` 直接进入公共头，与同模块 `warm_aria.h` 的实现离头先例不一致。
4. `platform.h` 的 Linux GTK `settings.ini` 解析整体内联并拖入 `<fstream>`，与 Win32 / macOS 的离头先例不一致。
5. `GlfwSurface` 构造在 `glfwInit` / `glfwCreateWindow` 失败时抛 `std::runtime_error`，与 X11 / Wayland / D3D11 / wgpu 全族「构造不抛异常 + `is_available()` 判定 + 工厂 Result 回退」的失败分层不变量不一致。

五项同属窗口公共接口的编译依赖面与失败分层收口，合并为一份提案统一追踪与验收。

## 变更内容

1. 新建 src/aurora/window/window.cpp，承接 `Window` 的非模板成员定义；`detail::ContentInsetRoot`、`Window::FramePlan`、`detail::next_host_id()` 定义移入实现 TU，`inset_root_` 改为在构造函数实现中初始化；公共头只保留声明与文档注释，并清理仅实现使用的包含。
2. 新建 src/aurora/window/headless_surface.cpp 与 src/aurora/window/surface_defaults.cpp，分别承接 `HeadlessSurface` 全部成员与 `Surface::wait_events` / `Surface::save_snapshot` 默认实现；公共头移除 `<thread>` 与 render/png.h 包含。
3. 新建 src/aurora/window/wasm_surface.cpp，以私有 `Impl` 承接画布状态、JS 回调、键表与事件分发实现；公共头移除 `<emscripten.h>`、EM_ASM 块与键表，并移除 `check_pimpl_isolation` 的过期豁免登记。
4. 新建 src/aurora/window/linux_platform.cpp，承接 Linux 的 OS 明暗偏好与无障碍偏好 GTK 配置解析；`platform.h` Linux 分支改为声明 `detail::linux_os_color_scheme()` / `detail::linux_os_accessibility_settings()` 并转发，移除 `<fstream>` / `<cstdlib>` / `<string>` 等仅内联解析使用的包含。
5. `GlfwSurface` 构造捕获 GLFW 初始化与建窗失败，置不可用态而不抛异常；新增 `is_available()` 覆写（与其余后端同口径）；`window_factory.cpp` 移除 `try/catch` 特判，改由 `is_available()` 判定并返回 `PlatformUnavailable` 错误。
6. 保持既有公共方法签名、运行时行为与平台条件编译边界不变（`GlfwSurface` 构造异常契约移除按破坏性变更记录并给出迁移路径），同步回写窗口模块文档与变更记录。

## 验收判据

1. include/aurora/window/window.h 不再包含 present_root / run_layout / run_paint / evaluate_dirty_plan 等函数体，detail::ContentInsetRoot 定义仅在实现 TU 可见。
2. include/aurora/window/surface.h 不再包含 HeadlessSurface 函数体与 write_png / sleep_for 调用，且不包含 `<thread>` 与 render/png.h；include/aurora/window/wasm_surface.h 不再包含 `<emscripten.h>`、EM_ASM 块或键表定义；include/aurora/window/platform.h 不再包含 `<fstream>` 且无 std::ifstream / std::getenv 解析代码。
3. GlfwSurface 构造在无显示环境/建窗失败时不抛异常，is_available() 返回 false；create_window(GlfwOptions) 在不可用时返回 PlatformUnavailable 错误（不依赖异常捕获）。
4. cmake --build build --target aurora aurora_test_runner 与 cmake --build build-auto-defaults --target aurora（D3D11 / GLFW 开启）通过；demos 目标与既有单测编译通过。
5. check_doc_comments、check_change_proposals、check_code_doc_sync、check_codespec_xref、check_pimpl_isolation（零登记豁免）、check_naming_conventions、check_platform_macros、check_umbrella_header、check_version_consistency 门禁通过。
6. CHANGELOG.md 记录 GlfwSurface 构造异常语义移除的破坏性变更与迁移路径。

## 回写落点

- `codespec/specification/06-app-platform.md`
- `codespec/ARCHITECTURE.md`
- `codespec/specification/03-layout-render.md`
- `codespec/BUILD_OPTIONS.md`
