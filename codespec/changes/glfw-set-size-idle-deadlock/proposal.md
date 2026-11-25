# CHG-092 GLFW 程序化 set_size 的 idle 死锁修复

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-092 |
| 提出日期 | 2026-11-25 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/window/glfw_surface.cpp` 的尺寸回调与 `set_size` 尺寸缓存同步；`tests/e2e/etest_multi_window.cpp` 的 GLFW resize skip 解除；`codespec/specification/08-tooling.md` §8.2 库层缺口段；根目录变更记录的 Unreleased Fixed 条目。不改公共 API、不改换算口径、不改其它后端。 |

## 动机

1. **程序化 resize 在 GLFW 上永久不传导。** `GlfwSurface::set_size`（`src/aurora/window/glfw_surface.cpp`）已调 `glfwSetWindowSize` 并做 dp→物理像素换算，GLFW 随后在 `WM_SIZE` 中派发 `on_window_size`；但该回调是空实现，surface 的 `logical_size` 缓存只在 `begin_frame` 里从帧缓冲重算。帧循环 `Window::present_root` 的 `evaluate_dirty_plan`（`include/aurora/window/window.h`）以 `size()`（即 surface 的逻辑尺寸）与上一帧比较得出 `size_changed`，无脏且尺寸未变即判 idle 跳过整帧——`begin_frame` 不执行，缓存永不更新，下一帧仍是同一结论，构成自锁。用户拖拽缩放能收敛，是因为 OS 反复派发事件维持泵活；一次性程序化 `set_size` 后无后续事件，死锁稳定复现（`hidden` 与 `NoActivate` 均然）。
2. **同族后端已证明修法。** X11 的 `ConfigureNotify` 在尺寸变化时同步 `d.size` 并调 `present_request_`，Wayland 的 configure 同样先更新尺寸再请求重绘；二者都让 `size()` 在**下一帧的脏决策之前**反映新值。GLFW 缺的正是这一步同步。
3. **这是规格已记录的库层缺口，不是新策略。** `codespec/specification/08-tooling.md` §8.2 与 e2e skip 桩均如实登记该缺口并注明「修复后解除」。本批只兑现既有承诺，不扩张语义。

## 变更内容

### 1 尺寸回调同步逻辑尺寸

`GlfwSurface::Impl::on_window_size` 取回调的物理像素尺寸（Win32 上 `WM_SIZE` 的 width/height 即帧缓冲物理像素，见 `third_party/glfw/src/win32_window.c`），经 `detail::glfw_dp_from_px(width, scale)` 换算后更新 `logical_size`。换算口径与 `begin_frame` 逐字同源（同一内部头、同一 `scale` 真值），避免两处各算各的。仅当换算结果与缓存不同才写，防止同值事件制造多余变化。

### 2 set_size 同步逻辑尺寸缓存

`GlfwSurface::set_size` 在下发 `glfwSetWindowSize` 后，把请求尺寸（逻辑 dp）同步写入 `logical_size`，与 X11 `set_size` 同口径——几何恢复在首帧之前下发，若等回调才更新，首帧会按旧尺寸布局（差一帧错位）。回调稍后到达时按帧缓冲物理像素重算，二者同源收敛。

两处都只更新缓存，不调用 `present_request_`：GLFW surface 未覆写该回调（基类默认空），且 `size_changed` 已足以让 `evaluate_dirty_plan` 走重排重绘路径，不绕开脏区决策。

### 3 解除 e2e skip 并回写规格

`tests/e2e/etest_multi_window.cpp` 的 `resize_relayout_converges` 删除 GLFW 的 `AURORA_TEST_SKIP`，改为真实执行；头部注释与用例内说明同步改成「已修复」。`08-tooling.md` §8.2 的「已知库层缺口」段删除 GLFW 条，保留 X11/Wayland 的已 override 口径。

### 4 不变面

不改 `glfw_px_from_dp` / `glfw_dp_from_px`（含编译期基准），不改 `begin_frame` 的换算与缓冲分配，不改 GLFW 的 `present_request_` 空口径，不改其它后端与其它 skip 桩（Wayland 协议语义、非 Windows wgpu、100% DPI 三条原样保留）。

## 验收判据

1. **程序化 resize 真收敛**：在带 GLFW 后端的构建上以 `AURORA_E2E_EXPECT=glfw` 跑 `etest_multi_window`，`resize_relayout_converges` 的 GLFW 实例真实执行（不再 skip），放大与三轮连续 resize 每轮 `frame size` 随动且等比、末轮像素正确，0 失败。
2. **变异自证**：两处同步**同时**回退到改动前形态（`on_window_size` 空实现 + `set_size` 不同步缓存）后，同一用例的 GLFW 实例精确转红——放大处 `frame size should follow the enlarging resize` 与三轮 `resize round N: frame size should follow` 共四条断言同时失败，帧尺寸恒为初始值（证明两条同步路径共同构成判据依赖，绿不是巧合）；恢复后回绿。单独回退任一处仍转绿：另一条路径足以兜住，故变异必须双回退。
3. **无回归**：X11 解除 skip 后的执行、Wayland / 非 Windows wgpu / 100% DPI 三条 skip 的记账不变；`utest_glfw_dpi` / `utest_glfw_surface` 全绿（前者真跑、后者按无显示策略跳过）。
4. 增量 clang-tidy 改动 TU 零 finding；格式 dry-run 通过；文档门禁（`check_codespec_xref` / `check_code_doc_sync` / `check_change_proposals`）全绿。

## 回写落点

- `codespec/specification/08-tooling.md` §8.2 resize 段：删除 GLFW `set_size` idle 死锁的库层缺口条目，改为「已修复」的现状说明（回调同步逻辑尺寸 + set_size 同步缓存）。
- 根目录变更记录 Unreleased Fixed 节记一条「GLFW 程序化 resize 不再 idle 死锁」。
- 本提案在判据齐备后流转至已归档。

## 实施记录（2026-11-25）

- `src/aurora/window/glfw_surface.cpp`：`on_window_size` 由空实现改为按 `glfw_dp_from_px(width, scale)` 同步 `logical_size`（仅值变化才写）；`set_size` 下发 `glfwSetWindowSize` 后同步写入请求 dp。换算统一走 `src/aurora/window/detail/glfw_dpi.h`，与 `begin_frame` 同源。
- `tests/e2e/etest_multi_window.cpp`：删除 GLFW resize skip，头部注释与用例内说明同步回写。
- 判据证据：① `build/`（GLFW=ON）增量构建 `aurora_test_runner` 成功；`AURORA_E2E_EXPECT=glfw` 跑 `etest_multi_window` 10 通过 / 20 按策略跳过、0 失败，其中 `resize_relayout_converges/glfw` 单独过滤真跑（289 ms，非 skip）。② 双回退变异后同一用例 FLUNK 四条尺寸随动断言、帧尺寸恒 360×240，恢复后回绿；单独回退任一处仍绿（另一路兜住），故判据按双回退记。③ 格式 dry-run 与文档三项门禁全绿。增量 clang-tidy 见工作日志。
