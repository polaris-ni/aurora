# CHG-103 WASM DataTransfer 系统拖放

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-103 |
| 提出日期 | 2026-11-28 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/window/detail/system_drag_translate.{h,cpp}`（DOM 格式名 / 动作位 / 修饰键折算）、`src/aurora/window/wasm_drag.cpp`（新增内部桥）、`include/aurora/window/wasm_surface.h`（装配口前向声明与回投口）、`include/aurora/window/platform.h`（Wasm 双向能力位）、`tests/unit/utest_system_drag_translate.cpp`、`tests/unit/utest_drag_payload.cpp`、`tools/verify/wasm_drag_live_probe.cpp` / `wasm_drag_shell.html`、`wasm_drag_cdp_drive.mjs`、`cmake/AuroraVerify.cmake`、`codespec/specification/06-app-platform.md` §8.9、`codespec/BUILD_OPTIONS.md`、根目录变更记录 Unreleased 的 Added 一条。不新增公共 API 符号、不改 `aurora_api.json`。 |

## 动机

1. **CHG-027 留下的最后一座平台桥。** 系统拖放已在 Win32 / D3D11 / X11 / Wayland / macOS 双向接线，只有 Wasm 两个方向都恒 false。浏览器原生支持 HTML5 DnD，`dataTransfer` 提供格式清单、文本与文件，缺的不是机制而是把协议接到 Aurora 四态契约上的桥。
2. **文件语义必须先定死。** 浏览器 `File` 是内存字节 + 文件名，不是宿主路径；Aurora 的 `files()` 走 `text/uri-list`，只认 `file://`。若合成 `file://` 伪路径，应用随后 `open()` 必失败——与「不谎报」红线冲突。本批裁定：文件按 `File.type` 作 MIME 暴露原始字节，`files()` 在 Wasm 恒空，并在规格中如实申报。
3. **平台头缺口需要另一条路。** Emscripten `html5.h` 没有 DnD 回调（事件常量止于 `CONTEXTMENU`），只能经 EM_JS 挂原生监听器；这与既有 wasm fetch / WebAudio 桥同形态，JS 片段与 `extern "C"` 交接口须留在内部 TU，不能进安装头。

## 变更内容

### 折算层（`system_drag_translate.{h,cpp}`）

- 新增 `modifiers_from_wasm_drag_flags`：DOM 四枚 bool → `ModifierKey`（浏览器无锁定态位）。
- 新增 `mime_from_wasm_data_transfer_type` / `wasm_data_transfer_type_from_mime`：`DataTransfer.types` ↔ 规范 MIME，认 `text` / `url` 两条 HTML 遗留别名，`Files` 与未登记格式一律不映射；`aurora/widget` 是进程内词汇，不进浏览器拖放。
- 新增 `action_from_wasm_drop_effect` / `wasm_drop_effect_from_action` 与其位形版本 `WasmEffectBit`：DOM 动作串与桥—JS 之间过整型的紧凑形态互换，复合值按 Copy → Move → Link 取一，与另外三平台同源。

### 桥（`wasm_drag.{h,cpp}`）

- 两个装配口 `wasm_drag_install` / `wasm_drag_uninstall` 由 `WasmSurface` 构造 / 析构按 canvas 选择器配对调用；声明只放在公共头里，避免安装头依赖 `src/`，实现与 JS 片段全留在内部 TU。
- EM_JS 在 canvas 上挂 `dragenter` / `dragover` / `dragleave` / `drop` / `dragstart` / `dragend`：`enter` / `over` / `leave` 只投事件并回写 `dropEffect`；`drop` 先同步取文本格式、再异步 `arrayBuffer()` 读齐文件，读齐后一次性提交 `Drop`；`dragstart` 从 C++ 暂存的要约同步写 `setData` / `items.add(File)`；`dragend` 结算会话终态。
- 拖入经 `system_drag::ingress::dispatch` 投 `SystemDropEvent`——与生产路径唯一入口同款，inert 拖入后端仍可拦截。文本条目在 C++ 侧折算成规范 MIME；文件条目按 `File.type`（空落 `application/octet-stream`）原样作 MIME，载荷走 `DragPayload::from_bytes` 内存通道。
- 拖出注册 `SystemDragOutBackend` 进程级单槽：`begin` 同步调 `DragOffer::provide` 把每行字节暂存，`dragstart` 时搬到 JS；`cancel` 清暂存；`dragend` 经 `complete_drag_out_session` 登记终态，帧循环投递。
- 坐标取 canvas 客户区 CSS 像素，与鼠标路径的 `targetX` / `targetY` 同域；多窗口按 Surface 指针分别暂存条目与要约，不共用进程级单槽。

## 验收判据

- 折算层纯函数：四条别名 / 未登记 / 进程内词汇的映射、`WasmEffectBit` 位形优先序、四枚修饰位与组合全部钉死。
- 能力位表 Wasm 行双向为 true；其余后端不变。
- Wasm 构建下库与测试 runner 编译通过，折算层与载荷单测全绿。
- 浏览器真机（无头 Edge + CDP）：合成 `DragEvent` 走完四态，`enter` / `over` 的 `dropEffect` 回写正确，`drop` 后控件收到文本与文件字节；拖动源侧 `dragstart` 写出的数据可被 `DataTransfer` 读回，`dragend` 结算终态。
- 变异自证：折算层动作串与位形优先序改成 Move 优先，对应折算用例转红；能力位由期望表单测与真机要约注册双向钉住。
- 增量 clang-tidy 零 finding、格式与文档门禁全绿。

## 回写落点

- `codespec/specification/06-app-platform.md` §8.9：平台后端接入点、已接线范围、能力位表与 WASM 数据口径条目。
- 根目录变更记录 Unreleased 的 Added 节记一条。
- 本提案在判据齐备后流转至已归档。

## 实施记录（2026-11-28）

- 文件字节不做 `file://` 伪路径，按用户裁定按 MIME 暴露；`files()` 在 Wasm 恒空。
- 拖出要约必须在 `dragstart` 同步写 `DataTransfer`，故 `provide()` 在该事件里同步调用（UI 线程，单线程纪律内），不引入跨线程索取；这与 Win32 拖拽线程上的跨线程要约索取是同一契约的两种平台形态。
- 局限如实申报：应用须先经 `begin_system_drag()` 登记要约，否则 `dragstart` 直接 `preventDefault()`；未拖动的登记会话须由应用 `system_drag::cancel()` 收尾。
- 宏保护必须先包含 `include/aurora/core/platform.h` 再判 `AURORA_PLATFORM_WASM`：只从内部头起手时该宏尚未定义，整个 TU 会静默编成空对象并留下未定义符号。
- headless 浏览器对合成 `DragEvent` 的 `DataTransfer.dropEffect` 赋值不落盘（实测 `in:none|set:none|after:none`），桥因此另把折算出的动作名写进页面 trace；驱动断言这条折算结果，真实拖拽仍照常写 DOM 属性。
- 变异自证实测：把 `linkMove` 从 Move 分支摘掉、并把位形 Move/Link 判断次序对调，折算用例两条断言转红；复原后 42/42 回绿。
