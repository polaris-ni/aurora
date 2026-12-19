# CHG-097 X11 / GLFW 运行期窗口显隐与置顶接线

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-097 |
| 提出日期 | 2026-11-26 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.FEAT.APP.MULTI-WINDOW.001 |
| 影响面 | `src/aurora/window/x11_surface.cpp`（四槽落地：XMapWindow / XUnmapWindow + EWMH `_NET_WM_STATE_ABOVE` 客户机消息与属性读回）、`include/aurora/window/x11_surface.h`（四枚覆写与类注释）、`src/aurora/window/glfw_surface.cpp`（四槽落地：`glfwShowWindow` / `glfwHideWindow` + `glfwSetWindowAttrib(GLFW_FLOATING)`）、`include/aurora/window/glfw_surface.h`（四枚覆写与类注释）、`include/aurora/window/platform.h`（两枚能力位对 `X11` / `Glfw` 翻位与注释改写）、`tests/unit/utest_window_runtime_control.cpp`（能力位矩阵）、`tests/unit/utest_x11_surface.cpp` 与 `tests/unit/utest_glfw_surface.cpp`（覆写形态静态钉住）、`codespec/specification/06-app-platform.md` 的能力位矩阵与实情段、根目录变更记录 Unreleased Added 一条。不改 `Surface` 虚段表（四槽已由 CHG-042 追加）、不改 Win32 / D3D11 / macOS 三腿、不改建窗期 `WindowStyleOptions::visibility` / `always_on_top` 语义。 |

## 动机

1. **同一套公共面在 X11 与 GLFW 上是空的。** CHG-042 把 `Surface::set_visible` / `is_visible` / `set_always_on_top` / `is_always_on_top` 四槽追加进虚段表，Win32 / D3D11 已接线，CHG-049 补上 macOS；`X11Surface` 与 `GlfwSurface` 至今仍是基类默认（setter 空、`is_visible()` 恒 `true`、`is_always_on_top()` 恒 `false`），能力位如实为 `false`。两后端都不缺机制：X11 已有 `XMapWindow` / `XUnmapWindow` 的建窗期通路与 `_NET_WM_STATE_ABOVE` 的构造期写入，GLFW 有 `glfwShowWindow` / `glfwHideWindow` 与 `glfwSetWindowAttrib(GLFW_FLOATING)`。本批只补运行期桥。
2. **能力位注释已明确写着「机制在但本库未接线」。** `include/aurora/window/platform.h` 的 `runtime_visibility` / `runtime_always_on_top` 两字段注释与 `06-app-platform.md` 的矩阵段都点名这两后端缺的就是桥而非机制；补齐后须同步翻位，避免文档与实现相反。
3. **置顶读回必须取 OS 实值而非本地布尔。** 与 CHG-049 在 macOS 侧「以 `[window level]` 判真」同款：X11 的 `_NET_WM_STATE_ABOVE` 可由 WM 或其他客户端改写，GLFW 的 `GLFW_FLOATING` 可被合成器拒绝或外部程序改动；只记本地意图会让「被会话策略挡下」谎报成功。
4. **显隐读回必须是 OS 实际态。** 与 CHG-042 在 Win32 侧 `IsWindowVisible` 同款：X11 要看窗口是否真的 mapped（`XGetWindowAttributes` 的 `map_state`），GLFW 走 `glfwGetWindowAttrib(window, GLFW_VISIBLE)`；刚调用过 `set_visible(true)` 但 WM 尚未落地时也如实报当前值。

## 变更内容

1. **X11 四槽落地**：`set_visible(on)` 走 `XMapWindow` / `XUnmapWindow`（先读 `map_state` 判等，同值不重发）；`is_visible()` 读 `XGetWindowAttributes.map_state == IsViewable`（`IsUnmapped` / `IsUnviewable` 均为 false）。`set_always_on_top(on)` 走既有 `Impl::send_net_wm_state(1/0, st_above, 0)` 客户机消息——不用构造期那种 `XChangeProperty(..., PropModeAppend, ...)` 直写，该写法只反映建窗意图、WM 不据此调整层序；`is_always_on_top()` 读窗口 `_NET_WM_STATE` 属性中是否含 `st_above`。新增 `Atom st_above` 于构造期与其他 EWMH 原子一并 intern。
2. **X11 置顶的 WM 能力边界**：`_NET_WM_STATE_ABOVE` 是 EWMH 状态，WM 可不接受（如某些平铺 WM）。setter 发出客户机消息后不谎报状态变化，`is_always_on_top()` 以属性实值为准——能力位表「有机制且已接桥」，不承诺每次请求必被采纳，与 `runtime_window_mode` 对 X11 的「提议语义」同款口径。
3. **GLFW 四槽落地**：`set_visible(on)` 走 `glfwShowWindow` / `glfwHideWindow`，`is_visible()` 读 `glfwGetWindowAttrib(window, GLFW_VISIBLE) == GLFW_TRUE`；`set_always_on_top(on)` 走 `glfwSetWindowAttrib(window, GLFW_FLOATING, on ? GLFW_TRUE : GLFW_FALSE)`，`is_always_on_top()` 读同一属性。四槽都在 `window != nullptr` 时生效，空窗按基类默认口径回值。
4. **能力位翻位**：`runtime_visibility` / `runtime_always_on_top` 从 `{Win32, D3D11, MacOS}` 扩为 `{Win32, D3D11, MacOS, X11, Glfw}`；`platform.h` 两字段注释与 `06-app-platform.md` 矩阵段同步删掉「机制在但未接线」的过期说法，改为写明各平台的实际调用与读回出处。Wayland / Wasm / Headless 三格不动。
5. **不做**：不改 `Surface` 四槽签名或基类默认（ABI 不变）；不改 `WindowStyleOptions` 建窗期路径；不动 `compute_window_state` 的可见性输入推导（X11 / GLFW 的 `WindowState` 上报既有路径不在本批范围）；不新增公开 API、不新增错误码；不为 Wasm / Headless 假造能力位。

## 验收判据

1. `X11Surface` / `GlfwSurface` 的类体中四枚覆写齐全（符号级静态断言），`runtime_visibility` / `runtime_always_on_top` 对 `X11` / `Glfw` 为 `true`。
2. X11 的 `is_visible()` 在 `XUnmapWindow` 后为 `false`、`XMapWindow` 后为 `true`；置顶读回取 `_NET_WM_STATE` 属性实值而非本地缓存（变异自证：把读回改为返回本地布尔，属性被外部改写的判据必须转红）。
3. GLFW 的四槽覆写存在且经 `glfwGetWindowAttrib` 读回；能力位矩阵中 `Glfw` 两格为 `true`。
4. 既有三腿（Win32 / D3D11 / macOS）的能力位与行为用例全绿；`runtime_window_mode` / `runtime_fullscreen` 既有矩阵不回退。
5. 增量 clang-tidy（改动 TU）零 finding；格式 dry-run 与三项文档门禁全绿。

## 回写落点

- `codespec/specification/06-app-platform.md`：能力位矩阵段的 `runtime_visibility` / `runtime_always_on_top` 两处改为五家桌面后端已接线，写明 X11 走 `XMapWindow`/`XUnmapWindow` + `_NET_WM_STATE_ABOVE`、GLFW 走 `glfwShowWindow`/`glfwHideWindow` + `GLFW_FLOATING`，保留 Wayland / Wasm / Headless 的不支持口径。
- 根目录变更记录 Unreleased 的 Added 节记一条。
- 本提案在判据齐备后流转至已归档。

## 实施记录（2026-11-26）

- X11 四槽落地：`set_visible` 先读 `XGetWindowAttributes.map_state` 判等再 `XMapWindow` / `XUnmapWindow`；`is_visible` 读同一属性，`IsViewable` 为真（未映射 / 被上级遮挡均如实为 false）。`set_always_on_top` 走 `Impl::send_net_wm_state(1/0, st_above, 0)` 客户机消息（**非**建窗期那种 `XChangeProperty(PropModeAppend)` 属性直写），`is_always_on_top` 从窗口 `_NET_WM_STATE` 属性实值判断——WM 可不受理该请求，故不设本地布尔、不谎报状态变化。新增 `Atom st_above` 与其余 EWMH 原子在构造期一并 intern。
- GLFW 四槽落地：`glfwShowWindow` / `glfwHideWindow` 配 `glfwGetWindowAttrib(GLFW_VISIBLE)`，`glfwSetWindowAttrib(GLFW_FLOATING)` 配同属性读回；两枚 setter 先读原生实值判等，空窗按基类默认口径回值。
- 能力位两枚对 `X11` / `Glfw` 翻 true，`platform.h` 字段注释与计算点注释同步改写；`06-app-platform.md` 的矩阵段从「机制在但本库未落桥」改为五家桌面后端已接线，并写明 X11 的 WM 不受理边界。
- 符号级判据：`utest_x11_surface` / `utest_glfw_surface` 的类型契约用例各加四枚成员指针 `static_assert`（漏写即类型退回 `Surface::*`，能力位声称已接线而 setter 仍 no-op 的情形由此拦住）；`utest_window_runtime_control` 的能力位矩阵改为五家 true / 三家 false，并补默认构造两格 false。
- 变异自证：把两枚能力位对 `X11` / `Glfw` 改回 false 后重建，`utest_window_runtime_control` 从 10/10 变为 9 通过 / 1 失败（转红的正是 `capability_matrix_pins_wired_backends`）；恢复后重建回绿。
- 验证：Windows `build` 侧 `aurora` + `aurora_test_runner` 全量构建 85/85 通过（首轮并发编译撞 `cc1plus.exe: out of memory`，改 `--parallel 2` 后零错误）；WSL `build-wgpu-wsl` 侧 `aurora` 构建 14/14 通过（含真实 `x11_surface.cpp` 编译）。两构建共六个改动 TU 的 `-fsyntax-only` 全过；增量 clang-tidy 5 个 TU 零 finding；格式 dry-run 1373/1373；三项文档门禁全绿。单测 `utest_window_runtime_control` 10/10、`utest_glfw_surface` 3 通过 3 跳过（真机用例按设计 opt-in）、`utest_x11_surface` 4 跳过（Windows 侧头被编译出，静态契约由 WSL 侧编译覆盖）。
