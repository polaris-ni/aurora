# CHG-186 窗口 API 签名、const 限定与常量命名清理

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-186 |
| 提出日期 | 2026-12-26 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.API.NAMING-CONSISTENCY.001 |
| 影响面 | `Surface::set_event_handler` 及其全部后端覆写的参数形态；`Win32Host` 全部 setter 的 const 限定；`Window::AURORA_HUD_REFRESH_MS` 常量名；`macos_surface.h` 文件注释顺序；相关调用点、测试与文档 |

## 动机

窗口模块公共接口存在四处同类一致性缺口：

1. `Win32Host` 的 setter 通过 pimpl 修改宿主状态（调用 `SetWindowText` / `SetWindowPos` / 回调槽赋值等），却全部声明为 `const` 成员函数，既未去掉 `const` 也未按项目惯例做逻辑常量申报，与 `Surface` 同族写入口的非 const 语义不一致。
2. `Surface::set_event_handler` 及除 `Win32Host` 外的全部后端覆写仍按 `const EventHandler&` 接收，随后在实现中拷贝赋值入槽；与同文件 `set_window_state_handler` / `set_window_mode_handler` / `set_present_request` 等「按值 + `std::move`」的既有形态不一致，也无法让调用方移动传入回调。
3. `macos_surface.h` 的 `@file` 位于 `@brief` 与描述文字之后，与已调正的 `wasm_surface.h` 文件注释口径不一致。
4. `Window::AURORA_HUD_REFRESH_MS` 是类内 `static constexpr` 成员常量而非宏，却带 `AURORA_` 宏前缀，不符合静态成员常量「全大写无前缀」的命名约定；改名需同批回写引用它的架构与平台规格文档。

四项同属窗口公共接口签名与命名收口，合并为一份提案统一验收。

## 变更内容

1. `Win32Host` 全部 `set_*` 成员（事件/状态/几何回调、标题与 CSD 样式、owner、可用、位置、尺寸、显隐、置顶、DPI / 明暗回调、无障碍根 / 钩子、IME 候选窗定位）去掉 `const` 限定，头文件声明与实现定义同步调整；只读查询与动作入口保持原样。
2. `Surface::set_event_handler` 改为按值接收 `EventHandler`，全部后端覆写（Win32 / D3D11 / WgpuWin32 / Glfw / X11 / WgpuX11 / Wayland / WgpuWayland / MacOS / WgpuMacOS / Wasm / TUI）同步改为 `EventHandler h` 并在实现中以 `std::move(h)` 写入回调槽；`Win32Host` 与各宿主转发同步移动，调用点无需改动。
3. `macos_surface.h` 将 `@file macos_surface.h` 移到 `@brief` 之后、描述文字之前，与 `wasm_surface.h` 的文件注释块一致。
4. `Window::AURORA_HUD_REFRESH_MS` 更名为 `Window::HUD_REFRESH_MS`，同步更新实现、单测、`PerfOverlay` 注释以及架构与平台规格文档中的引用；同步修正编码规范中关于 `WasmSurface` pimpl 的陈旧例外描述。

## 验收判据

1. `Win32Host` 头文件中所有 `set_*` 成员声明均无 `const` 限定，实现定义同步；`Win32Host` 其他查询接口签名保持不变。
2. 公共头与实现中不存在 `set_event_handler(const EventHandler &)` 或 `set_event_handler(const EventHandler&)` 形态；各后端实现均以 `std::move` 写入回调槽。
3. `macos_surface.h` 前两行文档命令顺序为 `@brief`、`@file`，与 `wasm_surface.h` 同构。
4. 全仓不再出现 `AURORA_HUD_REFRESH_MS` 引用，`Window::HUD_REFRESH_MS` 在实现、单测与文档中一致。
5. `cmake --build build --target aurora aurora_test_runner`、`cmake --build build-auto-defaults --target aurora` 与 `ctest --preset ninja-test` 全部通过。
6. `check_doc_comments`、`check_change_proposals`、`check_code_doc_sync`、`check_codespec_xref`、`check_pimpl_isolation`、`check_naming_conventions`、`check_platform_macros`、`check_arch_module_map` 门禁通过。

## 回写落点

- `codespec/specification/06-app-platform.md`
- `codespec/specification/03-layout-render.md`
- `codespec/ARCHITECTURE.md`
- `codespec/CODING_STANDARDS.md`
