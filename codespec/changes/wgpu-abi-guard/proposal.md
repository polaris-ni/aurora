# CHG-091 wgpu 静态库 ABI 守卫按编译器实际 target 判定

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-091 |
| 提出日期 | 2026-11-25 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `cmake/AuroraBackends.cmake` 的 wgpu-native 配置期工具链探测（ABI 守卫与产物名判定）；`codespec/BUILD_OPTIONS.md` §3 wgpu 配置期探测口径；根目录变更记录的 Unreleased Changed 条目。不触及任何 C++ 公共 API / feature 宏 / 平台后端分支。 |

## 动机

1. **配置期守卫存在可复现的漏判。** `AuroraBackends.cmake` 的 Windows ABI 守卫以 CMake 变量 `MSVC` 判 C++ 编译器族：`if (WIN32 AND NOT MSVC ...)` 要求 Rust host 为 `windows-gnu`。但 LLVM clang++ 在 Windows 上以 GNU 风格驱动名运行时，`MSVC` 为假、`CMAKE_CXX_SIMULATE_ID` 却为 `MSVC`、实际 target 为 `x86_64-pc-windows-msvc`（本机 `clang++ -dumpmachine` 实测）。守卫据此放行 `windows-gnu` 的 Rust 工具链，C++ 侧却以 msvcrt + lld-link 链接，最终 `aurora_test_runner.exe` 链接期报 `_Unwind_*` / `_GCC_specific_handler` 未定义——MinGW unwinder 符号无法由 MSVC 风格链接器解析。这是配置期承诺「ABI 一致才放行」与实际行为不符的缺陷，不是用户配置错误。

2. **产物名判定同源误判。** 同文件以 `if (MSVC)` 选 `wgpu_native.lib` 还是 `libwgpu_native.a`。产物名由 **Rust target** 决定（cargo 对 `windows-msvc` 产 `.lib`、`windows-gnu` 产 `.a`），与 C++ 编译器族无关；用 `MSVC` 判定会在 clang++ 场景下取错文件名，即使 ABI 匹配也拷贝失败。

3. **已声明的契约不该等到链接期才失败。** `BUILD_OPTIONS.md` §3 已写明「host 三元组与 C++ 编译器 ABI 一致（MinGW↔windows-gnu、MSVC↔windows-msvc）」并在配置期 FATAL。缺陷只是判据没兑现契约，修复属于收敛既有契约的实现，不是新增策略。

## 变更内容

### 1 ABI 守卫按 C++ 编译器实际 target 判定

在 `AuroraBackends.cmake` 的 Rust host 三元组探测之后、现有 ABI 守卫之前，探测 C++ 编译器的**实际 target 三元组**：

- 对 Clang / GNU 编译器执行 `<CMAKE_CXX_COMPILER> -dumpmachine`（clang 亦支持 `-print-target-triple`；MSVC 的 `cl.exe` 不支持该开关），取首行三元组；失败时回退到 `MSVC` 变量判据，不放宽也不误杀。
- Windows 上以 target 是否含 `windows-msvc` / `windows-gnu` 判 C++ ABI 族，要求 Rust host 同族：msvc↔`*-windows-msvc`、gnu↔`*-windows-gnu`。`CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC"` 作为 `-dumpmachine` 不可用时的兜底信号。
- 保留 Linux 侧 `*-linux-(gnu|musl)` 守卫不变；macOS / 其它平台不动。
- FATAL 文案给出与当前 C++ target 匹配的修复命令（如 C++ target 为 `x86_64-pc-windows-msvc` 时提示 `rustup default stable-x86_64-pc-windows-msvc`）。

### 2 产物名按 Rust host 三元组判定

把 `if (MSVC)` 的产物名分支改为按 `AURORA_RUST_HOST_TRIPLE` 判定：`*-windows-msvc` → `wgpu_native.lib`，其余（windows-gnu / Linux / macOS）→ `libwgpu_native.a`。与 cargo 实际产物名同源，消除对 C++ 编译器族的隐式依赖。

### 3 不变面

- 不改 `wgpu_native` 导入目标、链接库清单、`wgpu.h` 隔离与 feature 宏声明。
- 不改 cargo 命令、`RUSTUP_TOOLCHAIN` 注入与 libclang 四级探测。
- 不改任何 C++ 代码、测试与运行时行为。

## 验收判据

1. **本机 msvc 路径真实链接成功**：以 C++ 编译器为 `clang++`（target `x86_64-pc-windows-msvc`）+ Rust 活动工具链 `stable-x86_64-pc-windows-msvc` 配置 `AURORA_BACKEND_GPU_WGPU=ON` 构建，`aurora_test_runner` 链接通过（不再出现 `_Unwind_*` / `_GCC_specific_handler` 未定义）；`aurora.lib` 仍构建通过。
2. **误配组合配置期 FATAL**：同一 C++ 编译器 + Rust 活动工具链 `stable-x86_64-pc-windows-gnu` 配置时，configure 阶段即以 ABI 不匹配 FATAL，文案指出 C++ target 与 msvc 工具链修复命令——不再拖到链接期。
3. **MinGW 路径不回归**：C++ 编译器 g++（target `x86_64-w64-mingw32`）+ Rust gnu 工具链配置可通过守卫，产物名仍为 `libwgpu_native.a`。
4. **WSL 路径不回归**：既有 `build-wgpu-wsl`（g++ + linux-gnu Rust）增量配置与构建仍通过。
5. 文档门禁（`check_codespec_xref` / `check_code_doc_sync` / `check_change_proposals`）全绿；本提案在判据齐备后流转至已归档。

## 回写落点

- `codespec/BUILD_OPTIONS.md` §3 的配置期探测口径：把「MSVC 要求 windows-msvc」细化为「按 C++ 编译器实际 target 三元组判定，clang++ 在 Windows 上即使驱动名为 GNU 风格也按 msvc 目标要求 windows-msvc Rust」。
- 根目录变更记录的 Unreleased Changed 节记一条「wgpu 构建期的 Rust ABI 守卫改按编译器实际目标判定，消除 clang++ 场景的链接期误配」。
- 本提案自身：验收判据逐条取得证据、文档回写完成后状态流转至已归档。

## 实施记录（2026-11-25）

- `cmake/AuroraBackends.cmake`：Rust host 探测之后新增 C++ 实际 target 探测（`-dumpmachine`，MSVC/clang-cl 按 `MSVC` / `CMAKE_CXX_SIMULATE_ID` 兜底），Windows ABI 守卫改按 target 族比对；产物名改按 Rust host 三元组判定。两处 FATAL 文案并入单一字符串参数——`aurora_error` 只取首个参数，多字符串拼接会被静默丢弃（既有写法缺陷，本轮一并修正所改的两条）。
- `codespec/BUILD_OPTIONS.md` §3 探测口径细化；根目录变更记录 Unreleased Changed 记一条。
- 判据证据：① `build-wgpu-msvc`（clang++ target `x86_64-pc-windows-msvc` + `RUSTUP_TOOLCHAIN=stable-x86_64-pc-windows-msvc`）`aurora_test_runner` 链接成功（`BUILD_EXIT=0`）、`utest_surface` 9/9、exe 内 `_GCC_specific_handler` / `_Unwind_Resume` 引用为 0；② 同编译器 + gnu toolchain 配置期 FATAL，文案含双方 target 与 msvc 修复命令（`build-wgpu-guardtest`，验后删除）；③ MinGW（g++ + gnu toolchain）配置通过、产物名 `libwgpu_native.a`；④ WSL `build-wgpu-wsl` 增量配置通过；⑤ 文档门禁 3/3。
- 环境说明：本机 clang++ 编译大 TU 时曾两次挂死（CPU 零增量、日志停写），首次为 ccache launcher、禁用后仍复现一次为编译器自身；均按杀进程树续跑处置，与本次改动无关。
