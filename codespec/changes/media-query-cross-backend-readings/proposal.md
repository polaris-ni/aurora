# CHG-094 MediaQuery 三栏跨后端接线：渲染后端平台、设备形态与减弱动效

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-094 |
| 提出日期 | 2026-11-25 |
| 当前状态 | 已提议 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/environment/media_query.cpp` 的非 Win32 分支填充 `platform` / `device` / `prefer_reduced_motion` 三栏；`include/aurora/environment/media_query.h` 的公共契约注释；`codespec/specification/07-environment-modifier.md` §3.1 的 `MediaQuery::from_surface` 口径；`tests/unit/utest_media_query.cpp` 与 `tests/integration/itest_media_query_auto.cpp` 的断言行；根目录变更记录的 Unreleased Added 条目。不改 `Platform` / `AccessibilitySettings` 公共类型，不改主题解算判据，不改 Win32 路径。 |

## 动机

1. **三栏在非 Win32 后端落默认值，且注释给出的阻塞理由已过期。** `src/aurora/environment/media_query.cpp:45-47` 写「`platform` / `device` 两栏本批不动：它们的公共注释是『后端矩阵』陈述（只在 Win32 填），且 `platform` 是 `Theme::default_style` 的风格判据来源——改动它属跨后端一致性契约变更」。回代码复核：风格判据现由 `theme_style::style_from(platform().kind, ...)` 承担，`theme_style.h:60` 明示「须取 `platform().kind`，不是 `MediaQuery::platform`——后者表渲染后端」；`media_query.h:57` 亦明示本栏语义是**渲染后端**而非 OS 家族。`MediaQuery::platform` 从主题判据解耦已经成立，注释所列的第一条阻塞理由不再成立。
2. **三栏各有就地可得的真值源，无需新 OS 探测。** `platform` 可经 `auto_detect_surface()` 的 `SurfaceKind` 映射到既有 `PlatformKind`（Win32 / MacOs / Linux / Web / Unknown）；`device` 可由编译期 OS 宏 + Surface 类别给出（桌面后端恒 `Desktop`）；`prefer_reduced_motion` 可直接读进程级 `os_accessibility_settings().reduce_motion`——该值已在 Win32 / macOS / Linux 三平台实现并由 `Window::sync_accessibility_fold()` 持续刷新，Win32 的 `SPI_GETCLIENTAREAANIMATION` 已是同源读法，无需各 MediaQuery 分支再读一遍系统。
3. **保持「无证据不猜」的既有口径。** `PlatformKind::Unknown` / `DeviceKind::Unknown` 就是「本后端无对应分类」的合法值；本提案只把**已有确定证据**的后端从 Unknown 改为确定值，不改变枚举、不编造读数。macOS / Linux 的系统字号缩放客观上无全局读数，`text_scale_factor` 继续恒 1.0，不在本提案范围（代码注释「如实无证据，不冒充有」）。

## 变更内容

### 1 非 Win32 分支填 platform / device

`MediaQuery::from_surface` 的 `#else` 分支（Headless / GLFW / X11 / Wayland / WASM / macOS 非 Win32 路径）按 `auto_detect_surface()` 的 `SurfaceKind` 填 `platform`，按编译期 OS 宏填 `device`：桌面 OS + 真实窗口后端得 `Desktop`，其余保持 `Unknown`。`SurfaceKind` 到 `PlatformKind` 的映射收敛为一处纯函数（内部头或 TU 内 `constexpr` 表），并配一条枚举序/映射完备性单测。语义严格对齐 `media_query.h` 注释：`platform` 表**渲染后端**，不是 OS 家族；不得把 `MacOs` / `Linux` 这类 OS 家族值塞进本栏来「补齐」。

### 2 prefer_reduced_motion 统一走 OS 无障碍真值源

把 `from_surface` 两支都改为读 `os_accessibility_settings().reduce_motion`：Win32 支删去直接的 `SystemParametersInfoA(SPI_GETCLIENTAREAANIMATION)` 调用（与 `win32_platform.cpp` 同源读法，去掉第二处证据分叉）；非 Win32 支由恒 `false` 改为读同一进程级值。该只读查询无额外副作用（Linux 读 GTK 配置文件、macOS 读 `NSWorkspace` 偏好、其余平台默认全关），与 `platform()` 的「显式查询、跳过探测」口径一致。

### 3 澄清注释与规格，不动主题判据

修正 `media_query.cpp:45-47` 的过期注释（风格判据不再取本栏）；`media_query.h` 的字段注释放宽到非 Win32 也会填确定值；`07-environment-modifier.md` §3.1 的 `from_surface` 行同步改写。`theme_style::style_from` 与 `Theme::default_style` 继续取 `platform().kind`，**不**改为读 `MediaQuery::platform`——两栏语义不同，混用会把「渲染后端」误当「OS 家族」。

### 4 不变面

不改 `PlatformKind` / `DeviceKind` / `AccessibilitySettings` 公共枚举与结构体字段；不改 `MediaQuery::of(ctx)` 的默认实例语义；不改 `text_scale_factor` 的恒 1.0 口径；不改 Win32 的 `screen_size` / `orientation` 取法；不改无障碍单例的播种与通知链。

## 验收判据

1. **三栏真值**：`utest_media_query` 增例——非 Win32 的 headless / GLFW 后端下 `platform` / `device` 按映射表给出确定值（不得恒 `Unknown`），`prefer_reduced_motion` 跟随注入的 `os_accessibility_settings` 结果；Win32 支的减弱动效读法与 `win32_platform.cpp` 同源（同一 API、同一取反口径）。
2. **语义不串味**：`utest_theme_probe` 的既有断言全绿——`style_from` 仍只认 `platform().kind`，`MediaQuery::platform` 填了 `MacOs` 等值也不影响风格解算；映射表完备性（每个 `SurfaceKind` 有明确落点）由单测钉住。
3. **跨平台真编**：以 `AURORA_BACKEND_WIN32=ON`、`AURORA_BACKEND_X11=ON`（WSL）、默认 headless 三种构建分别增编 `media_query.cpp` 所属 TU，0 错误；`itest_media_query_auto` 三构建下全绿。
4. 格式 dry-run 通过；文档门禁（`check_codespec_xref` / `check_code_doc_sync` / `check_change_proposals`）全绿；增量 clang-tidy 改动 TU 零 finding。

## 回写落点

- `codespec/specification/07-environment-modifier.md` §3.1 的 `MediaQuery::from_surface` 行：三栏从「未在 macOS 接线、落默认值」改为「按渲染后端 / 编译期 OS / OS 无障碍真值填充」；保留 `text_scale_factor` 恒 1.0 的如实口径。
- 公共头 media_query.h 的 `platform` / `device` / `prefer_reduced_motion` 字段注释：与实现对齐（该头非 codespec 文档，仅在此说明改动意图，不列为文档回写目标）。
- 根目录变更记录 Unreleased Added 节记一条（同上，变更记录不在 codespec 树内）。
- 本提案在判据齐备后流转至已归档；当前为已提议，不把权威文档改写成代码已具备三栏能力。

## 实施记录（待实施）

本提案仅完成现状取证，未落码、未编译、未运行测试。真机侧 macOS `NSWorkspace` 减弱动效读数与 Linux GTK 配置文件读法需在各自平台复核（本机为 Windows + WSL，macOS 侧不可验）；届时应按平台分别取证，不据本机结果推断 macOS 正确。
