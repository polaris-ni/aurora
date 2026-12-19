# ============================================================
# AuroraEmscripten.cmake — Emscripten 专用构建设置（目标创建前）
# ------------------------------------------------------------
# 由根 CMakeLists.txt 在 add_library(aurora) 之前 include：全局 C/CXX/链接标志必须早于
# 三方目标的 add_subdirectory（子目录对 CMAKE_*_FLAGS 取快照）。
# 目标创建后的 Emscripten 设置见 cmake/AuroraEmscriptenTargets.cmake。
# ============================================================

# Emscripten：显式启用 C++ 异常。
# Emscripten 默认「编译期开异常、运行期禁捕获」——JS 胶水里的 __Unwind_RaiseException
# 直接是 `abort()`，实测任何 throw 都以 `Aborted(undefined)` 结束进程（测试框架
# AURORA_TEST_SKIP 抛 CaseSkipped、Result::unwrap 抛 runtime_error 等一律中招）。
# 必须编译 + 链接同参：链接期决定 JS 胶水是否带上 EH 运行时与 invoke_* 包装。
# 用 Emscripten 的 JS 版 EH（-fexceptions）而非 -fwasm-exceptions：后者改 wasm EH ABI，
# 与本仓以 -fno-exceptions 编译的 harfbuzz 目标混链会冲突；JS 版允许混链。
if (EMSCRIPTEN)
    string(APPEND CMAKE_CXX_FLAGS " -fexceptions")
    aurora_log("Emscripten: C++ exceptions enabled (-fexceptions; runtime abort-on-throw otherwise)")
endif ()

# ---- WASM 真并行（`-pthread`；默认 OFF）——须先于 include(AuroraThirdParty) ----
# 浏览器多线程是**编译期能力**而非运行期试探：`-pthread` 定义 `__EMSCRIPTEN_PTHREADS__`，
# `AURORA_CAP_THREADS` 随之翻 1，`ThreadPool` 从「任务只入队、宿主帧尾 pump 排空」回到真 worker 池。
# 代价由**宿主页面**承担：产物要求 SharedArrayBuffer，页面必须跨源隔离
# （`Cross-Origin-Opener-Policy: same-origin` + `Cross-Origin-Embedder-Policy: require-corp`），
# 否则 wasm 实例化即失败（裸 Node 无此约束）。故默认 OFF——宁用单线程 deferred 排空（不丢任务），
# 也不给「没配头的服务器」换回一个打不开的产物。
# 为什么在全局标志而非 `target_compile_options(aurora PUBLIC)`：`-pthread` 是**整个链接闭包**的
# 约束，`add_subdirectory(third_party/*)` 在建立子目录时对 `CMAKE_*_FLAGS` 取快照，晚注入会漏掉
# freetype/harfbuzz 的 `.o`，链接期报 `wasm-ld: --shared-memory is disallowed by harfbuzz.cc.o`
# （未带 atomics/bulk-memory 特性，实测）。与 `-fexceptions` 同处、同「编译 + 链接同参」口径。
# 与 LLD/CCACHE 同口径：纯构建标志，**不注入 feature 宏**（能力宏由 `-pthread` 自己定义），
# 故不出现在 `debug::feature_flags` 镜像里；运行期查询走 `ThreadPool::default_pool().is_deferred()`。
# 默认保持 OFF：代价由**宿主页面**承担而非构建机（见上），开了就可能换回一个打不开的产物，
# 故不做平台自动开。
aurora_option(AURORA_ENABLE_WASM_PTHREADS
        "Build WASM with -pthread (real ThreadPool workers; host page must be crossOriginIsolated)"
        OFF REASON "kept off: host page must send COOP/COEP, otherwise the wasm fails to instantiate")
if (AURORA_ENABLE_WASM_PTHREADS)
    if (NOT EMSCRIPTEN)
        aurora_error("AURORA_ENABLE_WASM_PTHREADS is only meaningful with the Emscripten toolchain;"
                " configure with the `wasm` preset (or emcmake cmake) or drop the option.")
    endif ()
    string(APPEND CMAKE_C_FLAGS " -pthread")
    string(APPEND CMAKE_CXX_FLAGS " -pthread")
    string(APPEND CMAKE_EXE_LINKER_FLAGS " -pthread")
    aurora_log("WASM pthreads enabled (ThreadPool = real worker pool; host page must send COOP/COEP)")
endif ()
