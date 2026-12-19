# ============================================================
# AuroraInstrumentation.cmake — 插桩开关：覆盖率 / ASan+UBSan / 渲染性能埋点
# ------------------------------------------------------------
# 覆盖率与 ASan 互斥（都改写代码生成），共用两段辅助逻辑：
#   _aurora_strip_optimization_flags() — 清除 Release 默认 -O3/-Os/-DNDEBUG
#   _aurora_instrument_all_targets(<flags...>) — 对所有已定义可编译目标注入插桩
# 渲染性能埋点（AURORA_ENABLE_PROFILING / AURORA_ENABLE_TRACING）只加编译定义，
# 不改代码生成，与上述两者互不冲突。
# ⚠️ 本模块须在所有目标（库/demo/工具/测试）定义之后 include，否则遍历不到后定义目标。
# ============================================================

# 清除 Release 默认注入的 -O3/-Os/-DNDEBUG（插桩需要干净 -O0 与可断言环境）。
macro(_aurora_strip_optimization_flags)
    foreach (_v CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_RELEASE CMAKE_CXX_FLAGS_DEBUG
            CMAKE_C_FLAGS CMAKE_C_FLAGS_RELEASE CMAKE_C_FLAGS_DEBUG)
        string(REGEX REPLACE "-O[0-9s]" "" ${_v} "${${_v}}")
        string(REPLACE "-DNDEBUG" "" ${_v} "${${_v}}")
    endforeach ()
endmacro()

# 对当前目录所有已定义目标（静态库 aurora + 测试/demo/工具）统一注入插桩编译/链接选项。
# 必须覆盖测试目标：大量 widget 是 header-only，仅在测试 TU 中编译，若测试 exe 不插桩，
# 这些 widget 的覆盖率将完全缺失；共同插桩也避免 ASan annotate_string 取值不一致
# （=1 vs =0）导致 lld-link /failifmismatch 链接失败。
function(_aurora_instrument_all_targets)
    get_property(_tgts DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    foreach (_tgt ${_tgts})
        # 跳过不可编译目标（add_custom_target 产生的 UTILITY 目标，如 aurora_api_json），
        # 否则 target_compile_options / target_link_options 会报 non-compilable target 错误。
        get_target_property(_type ${_tgt} TYPE)
        if (_type STREQUAL "UTILITY" OR _type STREQUAL "INTERFACE")
            continue()
        endif ()
        # PCH 与覆盖率行映射 / sanitizer 插桩常冲突：逐目标关闭。
        set_target_properties(${_tgt} PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)
        target_compile_options(${_tgt} PRIVATE ${ARGV})
        target_link_options(${_tgt} PRIVATE ${ARGV})
    endforeach ()
endfunction()

# ---- 代码覆盖率（终端摘要，不生成 HTML） ----
# 按编译器分流（同一开关，工具链自适应）：
#   GCC   → gcov（--coverage，.gcda/.gcno）
#   Clang → LLVM 原生 source-based（-fprofile-instr-generate -fcoverage-mapping，.profraw）
# ⚠️ Clang 下禁止注入 --coverage：clang 的 gcov 兼容运行时（llvm_gcda_*）在 Windows
# 进程退出刷写 .gcda 时稳定崩溃（0xC0000005，关闭窗口/测试退出即触发）。
# 默认保持 OFF：插桩改的是产物语义与性能口径（覆盖率 / 消毒器会让时间类硬门槛与像素 golden
# 全部失真），不属于平台 / 特性 / 依赖三类，不做自动探测。
aurora_option(AURORA_ENABLE_COVERAGE "Build with coverage instrumentation (GCC gcov / Clang source-based)"
        OFF REASON "kept off: instrumentation changes codegen and timing baselines")
if (AURORA_ENABLE_COVERAGE)
    _aurora_strip_optimization_flags()
    set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
    if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        _aurora_instrument_all_targets(-fprofile-instr-generate -fcoverage-mapping -O0 -g)
    else ()
        # MinGW 的 COFF 目标文件默认段数上限在 -O0 --coverage 组合下会被大 TU
        # （实测 src/aurora/widget/serialization.cpp）击穿，汇编器报
        # "can't write ... bytes to section .text: file too big"。
        # -Wa,-mbig-obj 把上限放宽到 2^32 段；仅覆盖率构建的 -O0 组合需要，
        # 默认/Release 构建（-O3，或 Clang 分支）不注入。
        if (MINGW)
            _aurora_instrument_all_targets(--coverage -O0 -g -Wa,-mbig-obj)
        else ()
            _aurora_instrument_all_targets(--coverage -O0 -g)
        endif ()
        # MinGW GCC 已知代码生成缺陷：-O0 --coverage 下对带 target("sse4.1")/target("avx2")
        # 属性的函数（painter_simd.inl 的 SIMD 栅格内核，仅编入 painter.cpp 一个 TU）生成
        # 崩溃代码——box blur AVX2 路径在 itest_blur 稳定 0xC0000005，-O3（默认构建）与
        # 标量路径均正常。对齐由编译器在 -O1+ 自行修复，故仅对 painter.cpp 提升到 -O1：
        # 源文件级 COMPILE_OPTIONS 追加在命令行尾部覆盖目标的 -O0，gcov 行映射仍完整，
        # SIMD 实现行不会被豁免出覆盖率统计。
        if (MINGW)
            set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/src/aurora/render/painter.cpp"
                    PROPERTIES COMPILE_OPTIONS "-O1")
        endif ()
    endif ()

    # 覆盖率终端摘要：Linux/macOS 走 gcov + tools/coverage/coverage_report.sh；
    # Windows 走 tools/coverage/coverage_report.ps1；Clang 走 LLVM 原生
    # source-based（llvm-profdata merge + llvm-cov report/export，Windows 用
    # tools/coverage/coverage_report_llvm.ps1，POSIX 用 coverage_report_llvm.sh 产
    # CSV + HTML）。
    # 用法：cmake -S . -B build -DAURORA_ENABLE_COVERAGE=ON ... && cmake --build build --target coverage
    # coverage target 必须先构建被测对象（runner + 静态校验所需的生成器/JSON 聚合），
    # 否则全新构建目录下 ctest 全部 Not Run（runner 不存在）、registry/校验类用例假红。
    # ctest 带 -LE e2e：覆盖率作业的默认后端面无真实后端（E2E 全部 skipped by policy），
    # 排除以省时；需要覆盖 E2E 时单独跑 ctest（不排除）再执行聚合脚本即可。
    if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        # LLVM_PROFILE_FILE 用 %p（pid）模板：ctest 并行多进程各写独立 .profraw，不互相覆盖，
        # 故 POSIX Clang 的 coverage 目标按宿主 CPU 数并行跑 ctest；GCC gcov 仍保持串行。
        include(ProcessorCount)
        ProcessorCount(_aurora_coverage_jobs)
        if (NOT _aurora_coverage_jobs GREATER 0)
            set(_aurora_coverage_jobs 1)
        endif()
        get_filename_component(_aurora_llvm_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        if (WIN32)
            add_custom_target(coverage
                    COMMAND ${CMAKE_COMMAND} -E env "LLVM_PROFILE_FILE=${CMAKE_BINARY_DIR}/profraw/aurora-%p.profraw"
                    ${CMAKE_CTEST_COMMAND} --output-on-failure -LE e2e
                    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
                    -File "${AURORA_SOURCE_DIR}/tools/coverage/coverage_report_llvm.ps1"
                    -BuildDir "${CMAKE_BINARY_DIR}"
                    -SrcRoot "${AURORA_SOURCE_DIR}"
                    -LlvmBin "${_aurora_llvm_bin}"
                    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
                    COMMENT "Running ctest then aggregating llvm-cov line coverage (terminal summary, no HTML)")
        else ()
            # macOS / Linux Clang：脚本自行按 LlvmBin → PATH → xcrun 解析工具链
            # （macOS 的 /usr/bin/c++ 旁边没有 llvm-profdata，须回落 CommandLineTools）。
            add_custom_target(coverage
                    COMMAND ${CMAKE_COMMAND} -E env "LLVM_PROFILE_FILE=${CMAKE_BINARY_DIR}/profraw/aurora-%p.profraw"
                    ${CMAKE_CTEST_COMMAND} --output-on-failure -LE e2e -j ${_aurora_coverage_jobs}
                    COMMAND bash "${AURORA_SOURCE_DIR}/tools/coverage/coverage_report_llvm.sh"
                    "${CMAKE_BINARY_DIR}" "${AURORA_SOURCE_DIR}" "${_aurora_llvm_bin}"
                    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
                    COMMENT "Running ctest then aggregating llvm-cov line coverage (terminal + CSV + HTML)")
        endif ()
    else ()
        if (WIN32)
            add_custom_target(coverage
                    COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure -LE e2e
                    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
                    -File "${AURORA_SOURCE_DIR}/tools/coverage/coverage_report.ps1"
                    -BuildDir "${CMAKE_BINARY_DIR}"
                    -SrcRoot "${AURORA_SOURCE_DIR}"
                    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
                    COMMENT "Running ctest then aggregating gcov line coverage (terminal summary, no HTML)")
        else ()
            add_custom_target(coverage
                    COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure -LE e2e
                    COMMAND bash "${AURORA_SOURCE_DIR}/tools/coverage/coverage_report.sh"
                    "${CMAKE_BINARY_DIR}"
                    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
                    COMMENT "Running ctest then aggregating gcov line coverage via coverage_report.sh (terminal summary, no HTML)")
        endif ()
    endif ()
    # gen_i18n / gen_contrast_tools 同属「静态校验所需的生成器」：`check_i18n_gen_golden` 与
    # `check_theme_contrast` 直接调用真实构建产物，本目标若不带它们，coverage 作业里这两道门禁
    # 即以「not built」判红——该作业只建 `coverage` 这一个目标，不会顺带编出工具。
    add_dependencies(coverage aurora_test_runner aurora_api_json gen_error_codes gen_debug_api gen_i18n
            gen_contrast_tools)
endif ()

# ---- 内存错误检测（AddressSanitizer + UndefinedBehaviorSanitizer） ----
# 开启后注入 -fsanitize=address,undefined 插桩，运行时检测越界、use-after-free、
# 整数溢出、空指针解引用等。与 AURORA_ENABLE_COVERAGE 互斥（二者都改写代码生成）。
# clang/Windows（MSVC ABI）的 CRT 统一（release CRT）与 ASan 运行时 DLL 暂存是**前置决策**，
# 位于 cmake/AuroraLLVM.cmake 的 ASan 前置决策——CMAKE_MSVC_RUNTIME_LIBRARY 只影响其后创建的
# 目标，须先于三方 freetype/harfbuzz（_ITERATOR_DEBUG_LEVEL 混链约束），故不放在本模块。
aurora_option(AURORA_ENABLE_ASAN "Build with AddressSanitizer and UndefinedBehaviorSanitizer"
        OFF REASON "kept off: sanitizer runtime changes CRT, link surface and timing")
if (AURORA_ENABLE_ASAN)
    if (AURORA_ENABLE_COVERAGE)
        aurora_error("AURORA_ENABLE_COVERAGE and AURORA_ENABLE_ASAN are mutually exclusive. "
                "Choose one: turn off coverage or turn off ASan.")
    endif ()
    if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        if (MINGW)
            aurora_warn("MinGW GCC AddressSanitizer support may be incomplete "
                    "(requires libasan DLL at runtime). If tests fail to start, "
                    "copy libasan.dll from MinGW bin/ or use clang-cl instead.")
        endif ()
        _aurora_strip_optimization_flags()
        set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
        _aurora_instrument_all_targets(-fsanitize=address,undefined -fno-omit-frame-pointer -g -O0)
        aurora_log("ASan/UBSan enabled (${CMAKE_CXX_COMPILER_ID}): -fsanitize=address,undefined")
    else ()
        aurora_warn("AURORA_ENABLE_ASAN=ON but compiler (${CMAKE_CXX_COMPILER_ID}) does not "
                "support -fsanitize. ASan is only available with GCC or Clang.")
    endif ()
endif ()

# ---- 渲染性能埋点 ----
# 分级策略：帧级指标（FrameStats/PerfOverlay）常开、无开关；
# 作用域计时（AURORA_PROFILE_SCOPE）与绘制计数（AURORA_PROFILE_COUNT）由本宏控制，
# 关闭时埋点宏展开为 ((void)0)，编译期彻底归零，发布态天然零开销。
#
# AURORA_ENABLE_PROFILING 是**三态**开关（AUTO / ON / OFF），默认 AUTO：
#   AUTO → Debug、RelWithDebInfo 定义宏；Release、MinSizeRel 不定义。
#          用生成式表达式而非 CMAKE_BUILD_TYPE 判断，使多配置生成器（MSVC/Xcode）
#          与单配置生成器（Ninja/Make）行为完全一致。
#   ON   → 恒定义（用于在 Release 下采集确定性计数类指标）
#   OFF  → 恒不定义（用于采集时间类门槛数据，排除观察者效应）
# ⚠️ 埋点宏只影响宏展开，不改变任何类/结构体的内存布局，故库与消费者取值不一致亦安全。
set(AURORA_ENABLE_PROFILING "AUTO" CACHE STRING
        "Fine-grained render profiling instrumentation: AUTO (Debug/RelWithDebInfo only) | ON | OFF")
set_property(CACHE AURORA_ENABLE_PROFILING PROPERTY STRINGS AUTO ON OFF)

string(TOUPPER "${AURORA_ENABLE_PROFILING}" _aurora_profiling_mode)
set(AURORA_PROFILING_FORCED_ON OFF)   # 供 AuroraInstall.cmake 决定是否随安装导出该宏
if (_aurora_profiling_mode STREQUAL "AUTO")
    aurora_define_feature(AURORA_ENABLE_PROFILING
            RAW "$<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:AURORA_ENABLE_PROFILING>")
    aurora_log("Render profiling: AUTO (ON for Debug/RelWithDebInfo, OFF for Release/MinSizeRel)")
elseif (AURORA_ENABLE_PROFILING)
    aurora_define_feature(AURORA_ENABLE_PROFILING)
    set(AURORA_PROFILING_FORCED_ON ON)
    aurora_log("Render profiling: ON (forced for all configurations)")
else ()
    aurora_log("Render profiling: OFF (forced for all configurations)")
endif ()

# Chrome Trace Event 时间线导出：产出文件且开销显著，**两种构建下一律默认 OFF**。
# 打开即隐含强制打开 PROFILING（TraceWriter 消费 Profiler 的 zone 样本，否则无数据可写）。
aurora_option(AURORA_ENABLE_TRACING "Emit Chrome Trace Event timeline files (implies AURORA_ENABLE_PROFILING=ON)"
        OFF REASON "kept off: implies PROFILING=ON and writes timeline files at runtime")
if (AURORA_ENABLE_TRACING)
    aurora_define_feature(AURORA_ENABLE_TRACING)
    if (NOT AURORA_PROFILING_FORCED_ON)
        aurora_define_feature(AURORA_ENABLE_PROFILING)
        set(AURORA_PROFILING_FORCED_ON ON)
        aurora_log("Render tracing: ON (AURORA_ENABLE_PROFILING forced ON as a prerequisite)")
    else ()
        aurora_log("Render tracing: ON")
    endif ()
endif ()

# ---- 真实后端 DEBUG 能力（DEBUG_BACKEND_PLAN.md） ----
# 三态开关（AUTO / ON / OFF），默认 AUTO，分级策略对齐 AURORA_ENABLE_PROFILING：
#   AUTO → Debug、RelWithDebInfo 注入宏；Release、MinSizeRel 不注入。
#   ON   → 恒注入（用于在 Release 下强制开启调试能力）。
#   OFF  → 恒不注入。
# 导出为 PUBLIC（而非 PRIVATE）：Widget 类在宏下新增数据成员（m_debug_paint_frame），会改变类 ABI 布局，
# 因此消费端（demo / tests / 宿主应用）必须与库使用同一宏取值，否则构造与读成员偏移错位 → ODR / 访问冲突。
# 自由函数式调试 API 本身仍按宏在 .cpp 裁切、关闭时返回 disabled（与宏取值无关，仅影响能否进入成功路径）。
set(AURORA_ENABLE_DEBUG "AUTO" CACHE STRING
        "Real-backend debug capabilities (framebuffer/OS-window screenshot, widget tree, perf snapshot, debug paint flags): AUTO (Debug/RelWithDebInfo only) | ON | OFF")
set_property(CACHE AURORA_ENABLE_DEBUG PROPERTY STRINGS AUTO ON OFF)

string(TOUPPER "${AURORA_ENABLE_DEBUG}" _aurora_debug_mode)
set(AURORA_DEBUG_FORCED_ON OFF)   # 供 AuroraInstall.cmake 决定是否随安装导出该宏
if (_aurora_debug_mode STREQUAL "AUTO")
    set(_aurora_debug_genex "$<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:AURORA_ENABLE_DEBUG>")
    aurora_define_feature(AURORA_ENABLE_DEBUG RAW "${_aurora_debug_genex}")
    aurora_log("Backend debug: AUTO (ON for Debug/RelWithDebInfo, OFF for Release/MinSizeRel)")
elseif (AURORA_ENABLE_DEBUG)
    set(_aurora_debug_genex "AURORA_ENABLE_DEBUG")
    aurora_define_feature(AURORA_ENABLE_DEBUG)
    set(AURORA_DEBUG_FORCED_ON ON)
    aurora_log("Backend debug: ON (forced for all configurations)")
else ()
    set(_aurora_debug_genex "")
    aurora_log("Backend debug: OFF (forced for all configurations)")
endif ()

# 注：AURORA_ENABLE_DEBUG 现已作为 aurora 的 PUBLIC 编译定义导出，所有链接 aurora 的消费者
# （test / demo / 宿主应用）都会自动获得与库完全一致的宏取值，故无需再为测试目标单独注入。

# ---- 测试注入点：并入 AURORA_ENABLE_DEBUG，无独立开关 ------------------------------------
# 仓库私有测试设施（进程内 memory 剪贴板后端等）经公共类暴露的最小注入面。设计对齐 DEBUG API：
# 注入 API 在头文件始终声明（消费端调用始终可编译），实现体按 `AURORA_ENABLE_DEBUG` 单宏裁切，
# 关闭时返回 false / no-op。真正的行为开关一直是 DEBUG（Release 下 AUTO 自动关闭 → 注入点
# 自动失效 → 依赖注入的测试运行时 AURORA_TEST_SKIP，不产生竞态也不产生编译错误）。
# PUBLIC 导出同理 DEBUG：消费者（tests / demo）须与库同值，避免不同 TU 对注入点判定不一致。
