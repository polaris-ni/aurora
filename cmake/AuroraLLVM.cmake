# ============================================================
# AuroraLLVM.cmake — LLVM / Clang 专用构建设置（目标创建前）
# ------------------------------------------------------------
# 由根 CMakeLists.txt 在 add_library(aurora) 之前 include：CRT 决策与链接选项必须早于
# 三方目标的 add_subdirectory（子目录对 CMAKE_*_FLAGS 取快照，链接选项须被全部目标继承）。
# 覆盖 clang-cl / clang++ / AppleClang；Emscripten 的 Clang 分支另见 AuroraEmscripten.cmake。
# 目标创建后的 LLVM 设置见 cmake/AuroraLLVMTargets.cmake。
# ============================================================

# ---- ASan 前置决策（仅 clang/Windows 生效；须先于 include(AuroraThirdParty)） ----
# clang(Windows 非 MinGW) 的动态 ASan 运行时（clang_rt.asan_dynamic-*.dll）按 release CRT
# 构建，而 CMake Debug 默认选 /MDd 调试 CRT——二者混用时，ucrtbased/MSVCP140D 在进程退出
# 阶段的内部释放会被 ASan 判定 bad-free 稳定 abort（构建期生成器 gen_debug_api / gen_i18n 因此
# 无法运行；错误码生成器已改为 configure 阶段纯 CMake 脚本，不经此路径）。故 ASan 开启时统一切
# release CRT（MultiThreadedDLL）。CMAKE_MSVC_RUNTIME_LIBRARY
# 只影响其后创建的目标，而 harfbuzz 是 C++ 静态库、_ITERATOR_DEBUG_LEVEL 随 CRT 走，与消费
# 者混链会 LNK2038——本决策必须先于三方目标创建（含 freetype/harfbuzz）。Debug 配置下的
# MSVC 调试 STL 检查由此让位于 ASan 检测。选项本体与 -fsanitize 注入仍在 AuroraInstrumentation.cmake。
if (AURORA_ENABLE_ASAN AND WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MINGW)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
    # 动态 ASan 运行时随构建目录分发：Windows 加载器对 exe 同目录的搜索优先于 PATH，
    # 暂存后构建期生成器（gen_debug_api/gen_i18n）与测试 runner 无需手工配 PATH。
    execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-resource-dir
            OUTPUT_VARIABLE _aurora_clang_res_dir
            RESULT_VARIABLE _aurora_clang_res_rc
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    if (_aurora_clang_res_rc EQUAL 0 AND _aurora_clang_res_dir)
        file(GLOB _aurora_asan_rt_dlls "${_aurora_clang_res_dir}/lib/windows/clang_rt.asan_dynamic-*.dll")
        if (_aurora_asan_rt_dlls)
            file(COPY ${_aurora_asan_rt_dlls} DESTINATION "${CMAKE_BINARY_DIR}")
            aurora_log("ASan runtime DLL staged into build dir: ${_aurora_asan_rt_dlls}")
        else ()
            aurora_warn("AURORA_ENABLE_ASAN=ON (clang/Windows): clang_rt.asan_dynamic-*.dll not found "
                    "under '${_aurora_clang_res_dir}/lib/windows' — instrumented executables will fail "
                    "to start with 0xc0000135 (DLL not found).")
        endif ()
    else ()
        aurora_warn("AURORA_ENABLE_ASAN=ON (clang/Windows): failed to query clang resource dir via "
                "'${CMAKE_CXX_COMPILER} -print-resource-dir' — cannot stage the ASan runtime DLL.")
    endif ()
    unset(_aurora_clang_res_dir)
    unset(_aurora_clang_res_rc)
    unset(_aurora_asan_rt_dlls)
endif ()

# ---- 链接器：优先 LLVM lld（构建提速） ----
# 本项目 250+ 可执行目标全部静态链接 libaurora.a + freetype/harfbuzz，GNU ld 是
# 增量循环（改一个测试 → 编译+链接）的主要成本之一；lld 对 PE/COFF 链接通常快数倍。
# 找不到 ld.lld 或链接检查失败时静默回退 GNU ld（不影响构建正确性）；
# 显式关闭用 -DAURORA_ENABLE_LLD=OFF，非 PATH 安装用 -DAURORA_LLD_DIR=<LLVM bin 目录> 提示。
# 守卫覆盖 GNU|Clang 两家编译器（lld 是 LLVM 工具，但 GCC 驱动亦可用 -fuse-ld=lld）。
# 默认值按依赖探测取：GNU / Clang 家族且找得到 ld.lld 才默认开（找不到时保持关，日志写明
# 如何用 AURORA_LLD_DIR 指路）；显式 -D 仍优先。探测每次 configure 重算，不沿用旧的 NOTFOUND。
set(AURORA_LLD_DIR "" CACHE PATH "Directory containing ld.lld (used when it is not on PATH)")
set(_aurora_lld_default OFF)
set(_aurora_lld_reason "ld.lld not found (point at it with -DAURORA_LLD_DIR=<dir>)")
if (NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(_aurora_lld_reason "compiler family does not take -fuse-ld=lld")
else ()
    unset(AURORA_LLD_EXECUTABLE CACHE)
    unset(AURORA_LLD_EXECUTABLE)
    find_program(AURORA_LLD_EXECUTABLE NAMES ld.lld HINTS "${AURORA_LLD_DIR}")
    if (AURORA_LLD_EXECUTABLE)
        set(_aurora_lld_default ON)
        set(_aurora_lld_reason "ld.lld found")
    endif ()
endif ()
aurora_option(AURORA_ENABLE_LLD "Link with LLVM lld if available (much faster than GNU ld)"
        ${_aurora_lld_default} REASON "${_aurora_lld_reason}")
unset(_aurora_lld_default)
unset(_aurora_lld_reason)
if (AURORA_ENABLE_LLD AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # HINTS 须整体引用：目录含空格（如 C:/Program Files/LLVM/bin）时未引用会被拆成多个坏 hint。
    find_program(AURORA_LLD_EXECUTABLE NAMES ld.lld HINTS "${AURORA_LLD_DIR}")
    if (AURORA_LLD_EXECUTABLE)
        get_filename_component(_aurora_lld_dir "${AURORA_LLD_EXECUTABLE}" DIRECTORY)
        # -B flag 内嵌引号处理：链接命令行走 rsp 文件时 CMake 对 flag 段不做引用，
        # "-B<含空格目录>" 会在空格处截断成坏 flag + 伪输入文件；路径无空格时不加引号
        # （部分驱动会把引号字符混入路径导致探测目录失效）。
        set(_aurora_b_flag "-B${_aurora_lld_dir}")
        if (_aurora_lld_dir MATCHES " ")
            set(_aurora_b_flag "-B\"${_aurora_lld_dir}\"")
        endif ()
        include(CheckLinkerFlag)
        set(CMAKE_REQUIRED_LINK_OPTIONS "${_aurora_b_flag}")
        check_linker_flag(CXX "-fuse-ld=lld" AURORA_LINKER_LLD_WORKS)
        unset(CMAKE_REQUIRED_LINK_OPTIONS)
        if (AURORA_LINKER_LLD_WORKS)
            add_link_options(-fuse-ld=lld "${_aurora_b_flag}")
            aurora_log("Linker: lld (${AURORA_LLD_EXECUTABLE})")
        else ()
            aurora_log("Linker: GNU ld (lld found but link check failed)")
        endif ()
    else ()
        aurora_log("Linker: GNU ld (ld.lld not found; set AURORA_LLD_DIR to enable lld)")
    endif ()
endif ()
