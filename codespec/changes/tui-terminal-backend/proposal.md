# CHG-163 TUI 终端后端（语义单元格渲染最小切片）

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-163 |
| 提出日期 | 2026-12-04 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.PLATFORM.ZERO-IFDEF.001 |
| 影响面 | `include/aurora/window/window.h`（`SurfaceKind` 尾追 `Tui = 8`）、`include/aurora/window/surface.h`（`gpu_backend()` 头注释语义由「GPU 帧调度挂点」扩为「帧级命令汇」，签名零改动）、新增 `include/aurora/window/tui_surface.h` + `src/aurora/window/tui_surface.cpp`（pimpl 隔离、`create()` 工厂返回 `Result`）、新增内部实现 `src/aurora/render/rhi/tui_rhi.{h,cpp}`（`TuiRhi` 同时实现 `rhi::RhiFrameSink` 与 `rhi::RhiBackend`，不新增公共头）、新增 `src/aurora/window/detail/tui_input_translate.{h,cpp}`（零平台头输入折算层）、`src/aurora/environment/media_query.cpp` 与 `tests/unit/utest_media_query.cpp`（`SurfaceKind::Tui` 的家族/设备折算与覆盖矩阵）、`include/aurora/render/rhi/rhi_frame_sink.h` 与 `include/aurora/render/rhi/rhi_backend.h` 的头注释（GPU 措辞改为命令汇措辞）、`examples/demos/demo_theme_styles.cpp`（`surface_label` 补 `Tui` 分支）、`cmake/AuroraBackendPlatforms.cmake`（`AURORA_BACKEND_TUI` 开关登记，默认 OFF）、`tests/unit/` 新增两枚测试 TU、`examples/demos/` 新增一枚 demo、`codespec/` 与 CHANGELOG 回写 |

## 动机

1. **终端是 Aurora 当前唯一覆盖不到的「无处不在显示面」。** SSH 会话、容器、救援环境、CI 代理机上没有窗口系统，现有后端家族（Win32/GLFW/X11/Wayland/macOS/Wasm/D3D11/wgpu）全部依赖 OS 窗口或浏览器，`HeadlessSurface` 只能落 PNG 无法交互。一套声明式组件树若能在终端里以字符界面运行，等于把同一份「状态 → 视图」函数投影到第二条显示通道。
2. **架构已预留本扩展点，不需要动核心。** `Surface` 是公开可注入边界（`Application(Scene, unique_ptr<Surface>)`），`DisplayList` 是绘制命令唯一来源、后端只是 command sink（`ARCHITECTURE.md` §2「命令流与执行分离」）；`Window::present_root` 在 `Surface::gpu_backend()` 非空时走「整帧录制 → RhiFrameSink 回放 → Surface::present()」路径。该路径的本质是**帧级命令汇**而非 GPU 专属——一个把 `DrawCmd` 栅格化成终端单元格的 sink 与 GPU 后端是平级消费者，`Window` / `Painter` / widget 层零改动、零 `#ifdef`。
3. **像素降采样路线（半块/盲文点阵贴图）已评估并被否决。** 它改动量最小，但文字由 `Painter` 光栅化成像素后在终端里不可读、不可选中、不可复制，且该硬伤无法通过后续优化消除——只能产出「在终端里贴一张低分辨率截图」的错觉形态。真 TUI 必须让 `DrawText` 命令重新落成**真实字符**，即语义单元格渲染。
4. **单元格网格天然继承确定性快照测试范式。** cell 网格是纯值数据结构，`HeadlessSurface` 式「给定树 + 尺寸 → 确定产物 → 断言」的验收口径（`SPEC.TEST.RENDER.DETERMINISTIC-SNAPSHOT.001`）可直接复用，且比像素快照更易读、更稳定。
5. **`gpu_backend()` 的文档语义需要一句如实修正。** 该槽现有头注释通篇以「GPU」表述，但机制上是中立的命令汇；本批复用该槽接入非 GPU 消费者，若不修文档，「接口描述与实际能力不一致」正是本仓库最难查的缺陷形态（与运行期窗口显隐提案同口径：能力要在头注释里如实申报）。

## 变更内容

1. **`SurfaceKind::Tui = 8`（枚举尾追，不改既有值序）**
   - 按 `window.h` 既有稳定性契约，所有枚举器无条件出现、显式赋值。
   - 同步 `media_query.cpp` 的 `platform_from_surface_kind` / `device_from_surface_kind`：`Tui` 与 `Glfw` 同口径，平台家族取编译期 OS 家族、设备形态取编译期 OS 设备形态；`utest_media_query` 的覆盖矩阵补 `Tui`。
   - `demo_theme_styles.cpp` 的 `surface_label` 补 `Tui` 分支，避免穷举 switch 出现 `-Wswitch`。
   - `auto_detect_surface()` 不产出 `Tui`：终端是否可用不能作为全局默认探测结果（否则从终端启动的桌面应用会被意外路由到 TUI）。`TuiSurface` 经显式注入路径使用。

2. **`TuiSurface`（`Surface` 子类，pimpl 隔离，公共头零平台头）**
   - 公开 `struct Options { int cell_width = 8; int cell_height = 16; bool alternate_screen = true; bool enable_mouse = true; };`
   - 公开 `static auto create(Options options = {}) -> Result<std::unique_ptr<TuiSurface>>`：在构造期完成终端探测与失败判定（stdin/stdout 非 TTY、取尺寸失败、终端模式切换失败均返回明确错误），替代「构造函数返回错误」这种 `Surface` 契约无法表达的形态。
   - `begin_frame(width, height)`：以「1 cell = `cell_w` × `cell_h` 像素」折算；device 尺寸即 `cols * cell_w × rows * cell_h`。终端尺寸经 `ioctl(TIOCGWINSZ)` / `GetConsoleScreenBufferInfo` 探测，探测失败在 `create()` 阶段报错；运行期探测失败回落上一次尺寸并留一次 WARN。**该实现忽略窗口传入的宽高提示**，头注释如实申报这一契约例外。
   - 终端 resize：安装 `SIGWINCH`（POSIX）或在 `poll_platform_events` 轮询控制台尺寸（Win32）；尺寸变化时更新 `size()` 并调用 `present_request_` 触发整帧重排重绘，避免 `present_root` 的 idle 跳帧导致 resize 永远检测不到。
   - `present()`：把 `TuiRhi` 的 cell 网格与上帧做**差分刷新**（仅重写变化格），ANSI 转义序列经 `AURORA_LOG_RAW` 输出（产品输出唯一通道，禁 `printf`）；每次输出后显式 `fflush(stdout)`（`Logger::raw` 默认 sink 不 flush）。颜色按终端能力协商降级（truecolor → 256 → 16 → 单色）。
   - 终端模式：raw/非阻塞 stdin、关闭回显；启用 alternate screen（可经 `Options` 关闭）、隐藏光标、启用 SGR 1006 鼠标（`?1000h` / `?1006h`，可经 `Options` 关闭）；析构时按逆序恢复原模式并退出 alternate screen。Win32 侧启用 `ENABLE_VIRTUAL_TERMINAL_PROCESSING` 与 UTF-8 输出代码页。
   - `poll_platform_events()`：读取 stdin 就绪字节，交折算层增量解析，产出 `aurora::Event` 后经 `set_event_handler` 安装的处理器上抛。
   - `set_event_handler(const EventHandler &)`：保存处理器（基类默认空实现，必须覆写，否则事件永远到不了 `Application`）。
   - `wait_events(double timeout_ms)`：把 stdin 与 `request_wake` 自唤醒管道并入 `poll` / `WaitForMultipleObjects` 等待集；`timeout_ms < 0` 按基类口径分段兜底，`== 0` 立即返回。
   - `request_wake()`：写自唤醒管道，使阻塞在 `wait_events` 的帧循环立即返回。
   - `size()`：返回 `cols * cell_w × rows * cell_h`。`scale_factor()` 恒 1.0（cell 即几何基准）。
   - `should_close()`：仅 Ctrl+C（0x03）置位；`q` 键退出属 demo 行为，不下沉到框架（否则文本输入无法输入 q）。`cancel_close()` 清位。
   - `gpu_backend()` 返回内部 `TuiRhi` 的 `RhiFrameSink*`；`painter()` 返回占位 `Painter`（命令路径不消费像素缓冲，头注释说明）。
   - 多窗口契约两问如实回答：`pumps_thread_queue()` / `waits_thread_queue()` 均 false（单终端会话仅支持单窗口，第二窗口 `create()` 返回明确错误而非静默复用同一 stdout）。

3. **`TuiRhi`（内部实现，同时实现 `rhi::RhiFrameSink` + `rhi::RhiBackend`）**
   - `begin_frame(device_width, device_height, scale)` 以 `device_width / cell_w × device_height / cell_h` 建立 `cols × rows` 网格并清零基底；`end_frame()` 后网格处于可呈现态。
   - `submit(const DrawCmd&, const CmdData&)` 逐命令消费，**每个 `CmdKind` 都必须有明确落点**：
     - `FillRect` → 背景色格填充；`ClearRect` → 恢复默认空格。
     - `DrawRect` → 矩形框线字符（`─│┌┐└┘`）；`RoundedBorder` → 同框线（圆角映射同字符，线宽忽略）。
     - `DrawText` → UTF-8 解码后逐码点写真实字符；优先使用 `DrawCmd::text_cell_px`（> 0 时）折算每字符格数，否则按 1 码点 1 格；CJK/全角码点占 2 格并以延续格标记；超出裁剪栈的格位丢弃。
     - `PushClip` / `PushClipRounded` → 格位裁剪栈（矩形求交，亚格精度向外取整）；`PopClip` → 弹栈。
     - `LinearGradient` / `RadialGradient` / `BorderGradient` → 首色标纯色近似（无颜色时跳过并 WARN）。
     - `SetAlpha` → 忽略（不改变后续命令颜色）；`DrawLine` / `Polyline` / `Sector` / `Ellipse` / `EllipseStroke` / `DrawImage` / `Shadow` / `ShadowSDF` / `BlurRegion` / `Refraction` / `Noise` / `Composite` / `BlendRegion` / `MaskRegion` / `BeginLayer` / `EndLayer` / `DrawLayer` → 跳过并每个 kind 恰一次 WARN。
   - **降级矩阵**（对齐 GPU 后端「未申报命令跳过 + 一次 WARN」的既有口径）：`RhiCapabilities` 各效果位如实报 false，`gpu` 报 false。
   - 提供只读网格访问口供 `TuiSurface` 做差分刷新与 `utest_tui_rhi` 断言（内部头，不进公共 API）。

4. **输入折算层（`src/aurora/window/detail/tui_input_translate.{h,cpp}`，零平台头）**：字节流 → `aurora::Event` 的增量解析器——按键转义序列（含方向键 / 功能键 / 修饰键）→ `KeyEvent` + `TextInputEvent`；SGR 1006 鼠标序列 → `MouseEvent`（坐标按 `cell_w` / `cell_h` 折算 dp）；CSI 探测终端能力应答（未知应答按终止字节整段消费，不污染后续输入）。残缺序列跨次喂入保留在缓冲区，不丢字节。折算层全部语义可在无头 CI 用字节序列喂入断言（分层判据与 `ime_composition` 同款：无头 CI 证明不了的只剩 stdin 接缝）。

5. **公共面最小增量**：`SurfaceKind` 尾追 `Tui = 8`；新增 `include/aurora/window/tui_surface.h`（pimpl，`*_surface.h` 属伞头既有豁免族）；`Surface::gpu_backend()` 头注释语义修正——不新增 `Surface` 虚槽、不改任何既有签名。`TuiRhi` 保持内部实现，不进入 `include/`。

6. **构建**：`AURORA_BACKEND_TUI`（默认 OFF），登记在 `cmake/AuroraBackendPlatforms.cmake`；关闭时 `tui_surface.*` / `tui_rhi.*` / `tui_input_translate.*` 整体剪裁，零代码增量；开启后不引入任何三方依赖。测试与 demo 按仓库口径用 `#ifdef AURORA_BACKEND_TUI` + `AURORA_TEST_SKIP`（测试）/ 空 main（demo）保证 OFF 构建可编译。

7. **范围外（本批不做，留待后续提案）**：TUI 专属主题预设（本批颜色由 `TuiRhi` 量化默认主题）；IME / 剪贴板（OSC 52）/ a11y 桥；键盘焦点遍历增强（现有 `FocusManager` 键盘路径维持现状）；半块字符双倍垂直分辨率；Sixel / Kitty 图像协议。

## 验收判据

1. `ctest --preset ninja-test` 全绿；`AURORA_BACKEND_TUI=ON` 与 `=OFF` 两种配置均能编译、测试均不因缺符号或未跳过而失败；含 `check_platform_macros` / `check_api_schema_sync` / `check_arch_module_map` / `check_doc_comments` / `check_change_proposals` / `check_umbrella_header` / `format-check` 零新增违例。
2. `utest_tui_rhi`：录制固定 `DisplayList`（含 `FillRect` / `DrawText` / `DrawRect` / `RoundedBorder` / `ClearRect` / `PushClip` / `PushClipRounded`）回放进 `TuiRhi`，cell 网格逐格断言（字符 + 前景 + 背景全等）；含裁剪栈嵌套、超界丢弃、UTF-8 多字节与 CJK 双宽、`text_cell_px` 推进用例；含降级命令「跳过 + 恰一次 WARN」用例。
3. `utest_tui_input_translate`：按键序列（含方向键 / Ctrl 组合 / SGR 鼠标）字节流增量喂入，产出的 `Event` 字段逐项断言；含残缺序列跨次喂入的分帧用例。
4. `AURORA_BACKEND_TUI=OFF` 构建产物不含 `TuiSurface` / `TuiRhi` 符号（剪裁验证）；`=ON` 构建在无终端环境（管道 stdin/stdout）下 `TuiSurface::create()` 返回明确错误而非崩溃；终端 resize 后下一帧 `size()` 与布局同步更新。
5. demo（`examples/demos/demo_tui.cpp`）在 Windows Terminal / Linux 终端真机人工验收：文本可选中复制、差分刷新无整屏闪烁、resize 正确重排、Ctrl+C 干净退出并恢复终端原模式；人工段按 `codespec/manual-test/` 格式登记。
6. 全部终端输出经 `AURORA_LOG_RAW`，仓内不新增 `printf` / `std::cout`（`grep` 验证），且每帧输出后显式 flush。

## 回写落点

- `codespec/ARCHITECTURE.md`：§4.2 渲染核心表（内部实现 render/rhi/tui_rhi.h，在 §8.4 备注）、§4.3 平台抽象表（tui_surface.h）、§8.4 后端家族表（`TuiSurface` 行：上屏方式 = ANSI 差分刷新经 `AURORA_LOG_RAW`，开关 = `AURORA_BACKEND_TUI`）、§8.1 补「`gpu_backend()` = 帧级命令汇」语义修正。
- `codespec/SPECIFICATIONS.md`：§4.1 范围「平台 Surface」清单补 TUI。
- `codespec/BUILD_OPTIONS.md`：§3 后端开关表与后端矩阵补 `AURORA_BACKEND_TUI`（默认 OFF，Windows/Linux 可用，Emscripten 下不提供）。
- `codespec/specification/03-layout-render.md`：`TuiRhi` 命令消费契约、UTF-8/宽字符映射与降级矩阵。
- `codespec/specification/06-app-platform.md`：`TuiSurface` 生命周期 / 事件泵 / 终端模式恢复 / resize 契约。
- `codespec/manual-test/`：新增 demo 真机人工验收条目（按既有 `TC-<module>-<NNN>` 格式）。
- CHANGELOG 的 `[Unreleased] Added` 记录本批能力。
- aurora_api.json 落码后重建核对；`SurfaceKind` 与 `TuiSurface` 不进入 widgets / enums 生成面，预期零差异。

## 实施记录与偏离（落码期回写）

- **实施完成**：`SurfaceKind::Tui = 8`、`TuiSurface`（pimpl + `create()` 工厂）、内部 `TuiRhi`、输入折算层、`AURORA_BACKEND_TUI` 开关、两枚单测、`demo_tui`、枚举消费面与文档回写均已落地。
- **偏离 1（工厂重载）**：`create()` 拆为无参与 `create(Options)` 两个重载，而非 `create(Options = {})`——GCC 在类体内对嵌套 `Options` 的花括号默认实参报「could not convert brace-enclosed initializer list」，重载保持同一调用面且规避该编译问题。
- **偏离 2（`BorderGradient`）**：优先取 `CmdData::colors` 首色标做纯色描边；无颜色标且 `DrawCmd::color` 有 alpha 时退回纯色档；两者皆空才跳过并 WARN。
- **偏离 3（OFF 测试注册）**：`AURORA_BACKEND_TUI=OFF` 时测试文件仍注册同名 `AURORA_TEST_SKIP` 用例，满足 `registry_integrity` 对「源码字面量 ↔ runner `--list`」的对应要求。
- **偏离 4（Windows 输入读取）**：`ReadFile` 在控制台输入队列只有窗口/焦点事件时会等待按键，导致首帧永不渲染；改为 `ReadConsoleInputW` 逐条消费 `INPUT_RECORD`，按键转 UTF-8/ANSI 序列、鼠标转 SGR 1006、其余事件丢弃。Windows 输入模式改为 `ENABLE_EXTENDED_FLAGS`（关闭行输入/回显/已处理输入）。
- **偏离 5（Painter 初始化）**：`begin_frame` 漏初始化占位 `Painter` 会使裁剪区退化为 0×0、整树被裁空；现按终端尺寸调用 `detail::begin_frame`（同 D3D11/WGPU 路径），像素不参与命令路径且同尺寸帧跳过清零。
- **偏离 6（视口归位与复制）**：Windows 进入终端模式后把控制台视口钉到缓冲区顶部；`demo_tui` 关闭鼠标上报以保留终端原生拖选/复制（后端能力保留，可经 `Options::enable_mouse` 开启）。
- **验证**：`build`（OFF）与 `build-tui`（ON）各 496 项 `ctest` 全绿；`format-check` 1396 文件全部合规；`nm` 确认 OFF 静态库不含 `TuiSurface` / `TuiRhi` / `TuiInputTranslator` 符号；`aurora_api.json` 重建零差异。Windows Terminal 实机首帧已显示三行示例文本（蓝/灰/白分层）。
- **待人工确认**：`TC-RENDER-015` 的文本拖选复制、resize 重排与 Ctrl+C 后终端模式恢复，需在 Windows Terminal / Linux 终端按用例逐项确认。
- 原拟编号 CHG-158 与既有 `material-effect-gpu-paths` 提案冲突，按编号唯一性契约顺延为 CHG-163。
