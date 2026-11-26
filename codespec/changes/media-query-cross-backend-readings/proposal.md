# CHG-094 MediaQuery 三栏跨后端接线：渲染后端折算平台、设备形态与减弱动效

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-094 |
| 提出日期 | 2026-11-25 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/environment/media_query.cpp` 的非 Win32 分支填充 `platform` / `device` / `prefer_reduced_motion` 三栏；`include/aurora/environment/media_query.h` 的字段注释与 `detail` 纯函数声明；`include/aurora/window/win32_surface.h` 的 `win32_media_query` 减弱动效读法；`codespec/specification/07-environment-modifier.md` §3.1 的 `MediaQuery::from_surface` 口径；`tests/unit/utest_media_query.cpp` 与 `tests/integration/itest_media_query_auto.cpp` 的断言行；根目录变更记录的 Unreleased Added 条目。不改 `Platform` / `AccessibilitySettings` 公共类型，不改主题解算判据。 |

## 动机

1. **三栏在非 Win32 后端落默认值，且注释给出的阻塞理由已过期。** `src/aurora/environment/media_query.cpp` 写「`platform` / `device` 两栏本批不动……且 `platform` 是 `Theme::default_style` 的风格判据来源——改动它属跨后端一致性契约变更」。回代码复核：风格判据现由 `theme_style::style_from(platform().kind, ...)` 承担，`theme_style.h` 明示「须取 `platform().kind`，不是 `MediaQuery::platform`——后者表渲染后端」。风格判据解耦已经成立，注释所列阻塞理由不再成立。
2. **三栏各有就地可得的真值源，无需新 OS 探测。** `platform` 由 `auto_detect_surface()` 的 `SurfaceKind` 折算成既有 `PlatformKind` 家族位（渲染后端折算，不扩枚举）；`device` 由编译期 OS 宏与后端是否真实窗口给出；`prefer_reduced_motion` 统一读进程级无障碍单例 `current_accessibility_settings().reduce_motion`——该单例由 `Application::refresh_os_accessibility_settings()` 与各宿主通知链播种，并与 `Window::sync_accessibility_fold()` 同源，Win32 支此前的 `SPI_GETCLIENTAREAANIMATION` 直读是第二处证据分叉，应去掉。
3. **保持「无证据不猜」的既有口径。** `PlatformKind::Unknown` / `DeviceKind::Unknown` 是「本后端无对应分类」的合法值；本提案只把**已有确定证据**的后端从 Unknown 改为确定值，不改变枚举、不编造读数。macOS / Linux 的系统字号缩放客观上无全局读数，`text_scale_factor` 继续恒 1.0，不在本提案范围。

## 变更内容

### 1 非 Win32 分支填 platform / device

`MediaQuery::from_surface` 的 `#else` 分支按 `auto_detect_surface()` 的 `SurfaceKind` 折算 `platform`，按编译期 OS 宏 + 是否真实窗口后端填 `device`。折算收敛为 `media_query.h` 的 `detail` 纯函数（头内前向声明 `SurfaceKind`，定义在 `media_query.cpp`），供单测直接钉完备性：

| SurfaceKind | PlatformKind（折算） | DeviceKind |
|:---|:---|:---|
| `Win32` / `D3D11` | `Windows` | `Desktop` |
| `X11` / `Wayland` | `Linux` | `Desktop` |
| `MacOS` | `MacOs` | `Desktop` |
| `Wasm` | `Web` | `Unknown` |
| `Glfw` | 编译期 OS 家族（Windows / MacOs / Linux / Unknown） | 编译期 OS 设备（桌面 OS → `Desktop`，其余 `Unknown`） |
| `Headless` | `Unknown` | `Unknown` |

口径澄清：`PlatformKind` 的取值本就是 OS 家族位，本栏是**渲染后端折算出的家族位**，与 `platform().kind` 的「编译期 OS 直接推断」来源不同；同一构建下二者通常一致，但不承诺恒等（例如 Windows 上以 GLFW 为探测后端时两者才重合，跨平台 GLFW 以编译期 OS 兜底）。`media_query.h` 原注释「表的是渲染后端，不是 OS 家族」与实际枚举语义不符，改为准确表述。不扩 `PlatformKind`、不新增渲染后端枚举值。

### 2 prefer_reduced_motion 统一走进程级无障碍单例

`from_surface` 两支都改为读 `current_accessibility_settings().reduce_motion`：Win32 支（`win32_media_query`）删去直接 `SystemParametersInfoA(SPI_GETCLIENTAREAANIMATION)` 调用；非 Win32 支由恒 `false` 改为读同一单例。该单例是宿主通知链与 `Application::refresh_os_accessibility_settings()` 的唯一出口，也是测试注入点，读它无额外副作用（与 `platform()` 的「显式查询、跳过探测」口径一致）。未播种时保持全默认，不臆造 OS 读数。

### 3 澄清注释与规格，不动主题判据

修正 `media_query.cpp` 的过期注释（风格判据不再取本栏）；`media_query.h` 的字段注释放宽到非 Win32 也会填确定值；`07-environment-modifier.md` §3.1 的 `from_surface` 行同步改写。`theme_style::style_from` 与 `Theme::default_style` 继续取 `platform().kind`，**不**改为读 `MediaQuery::platform`——两栏来源不同，混用会把后端折算结果误当编译期 OS 家族。

### 4 不变面

不改 `PlatformKind` / `DeviceKind` / `AccessibilitySettings` 公共枚举与结构体字段；不改 `MediaQuery::of(ctx)` 的默认实例语义；不改 `text_scale_factor` 的恒 1.0 口径；不改 Win32 的 `screen_size` / `orientation` 取法；不改无障碍单例的播种与通知链。

## 验收判据

1. **三栏真值**：`utest_media_query` 增例——`detail` 折算表对全部 `SurfaceKind` 有确定落点（映射完备性）；非 Win32 的 headless 构建下 `from_surface` 的 `platform` / `device` 按表为 `Unknown`（headless 无真实窗口，按规则落 Unknown，不强行造值），`prefer_reduced_motion` 跟随注入的 `current_accessibility_settings().reduce_motion`；Win32 支减弱动效读法与 `sync_accessibility_fold` 同源（同一单例、无第二处 SPI 直读）。
2. **语义不串味**：`utest_theme_probe` 的既有断言全绿——`style_from` 仍只认 `platform().kind`，`MediaQuery::platform` 填了 `MacOs` 等值也不影响风格解算；映射表完备性由单测钉住。
3. **跨平台真编**：以 `AURORA_BACKEND_WIN32=ON`、`AURORA_BACKEND_X11=ON`（WSL）、默认 headless 三种构建分别增编 `media_query.cpp` 所属 TU，0 错误；`itest_media_query_auto` 三构建下全绿。
4. 格式 dry-run 通过；文档门禁（`check_codespec_xref` / `check_code_doc_sync` / `check_change_proposals`）全绿；增量 clang-tidy 改动 TU 零 finding。

## 回写落点

- `codespec/specification/07-environment-modifier.md` §3.1 的 `MediaQuery::from_surface` 行：三栏从「未在 macOS 接线、落默认值」改为「按渲染后端折算 / 编译期 OS + 真实窗口 / 无障碍单例填充」；保留 `text_scale_factor` 恒 1.0 的如实口径。
- 公共头 media_query.h 的 `platform` / `device` / `prefer_reduced_motion` 字段注释：与实现对齐（该头非 codespec 文档，仅在此说明改动意图，不列为文档回写目标）。
- 根目录变更记录 Unreleased Added 节记一条（同上，变更记录不在 codespec 树内）。
- 本提案在判据齐备后流转至已归档；当前为实施中，落码与验证同步收口。

## 实施记录

裁决口径（2026-11-26）：platform 按「渲染后端折算家族位」实施，不扩公共枚举；headless 按规则落 `Unknown`，判据 1 相应收窄；`prefer_reduced_motion` 读进程级单例而非直读 OS 函数，两支同源并可注入。

判据证据：

1. 三栏真值：`utest_media_query` 新增映射完备性、headless surface 三栏、单例注入跟随三例；`from_surface` 两支的减弱动效均随注入的 `current_accessibility_settings().reduce_motion` 翻转。Win32 支的 SPI 直读已删。
2. 语义不串味：`utest_theme_probe` 既有断言全绿（`style_from` 仍只认 `platform().kind`）。
3. 跨平台编译：默认 Win32 构建与 WSL X11 构建分别全量增编测试运行器成功；三套测试在两构建下各为 `utest_media_query` 11/11、`utest_theme_probe` 5/5、`itest_media_query_auto` 3/3。纯 headless 分支以剥离后端宏的 `-fsyntax-only` 覆盖，0 错误。WSL 真编曾暴露 `MediaQuery::platform` 成员遮蔽 `aurora::platform()` 函数的问题，已改为限定名后复验通过。
4. 门禁：改动文件 clang-format dry-run 通过；增量 clang-tidy 3 个改动 TU 零 finding；提案契约、交叉引用、代码文档同步全绿。

真机侧 macOS `NSWorkspace` 减弱动效读数与 Linux GTK 配置文件读法由既有单例播种链承担，本机为 Windows + WSL，macOS 侧不可验，不据本机结果推断 macOS 正确。
