# ============================================================
# AuroraCompiler.cmake — 编译器专用设置的统一分发入口
# ------------------------------------------------------------
# 家族实现成对放置，前置模块在 add_library(aurora) 之前 include（全局标志 / 链接选项 /
# 目录属性），Targets 模块在其后 include（目标级选项）：
#   cmake/AuroraMSVC.cmake        / cmake/AuroraMSVCTargets.cmake
#   cmake/AuroraGNU.cmake         / cmake/AuroraGNUTargets.cmake
#   cmake/AuroraLLVM.cmake        / cmake/AuroraLLVMTargets.cmake
#   cmake/AuroraEmscripten.cmake  / cmake/AuroraEmscriptenTargets.cmake
#
# 本模块只放**跨家族共用**的 GCC 风格旗标（非 MSVC 通用）与分发函数；单家族专属旗标
# 一律留在家族模块。CMake 函数体在执行期解析，故分发函数可先于家族实现定义。
# 全部开关/宏/环境变量统一列于 codespec/BUILD_OPTIONS.md（唯一权威来源）。
# ============================================================

# Warnings（mirrors CODING_STANDARDS.md §10）——aurora 自身目标级，不污染三方库与消费者目标。
# -Wno-missing-field-initializers：本库仍有大量采用聚合 Props 的部分初始化（仅给部分字段赋值），
# 其余字段本就会被值初始化为零，该告警纯属噪音，故关闭。
# -Werror / /WX：告警即错误。存量告警随本次接入清零；GCC 16 对 std::variant / std::optional
# 联合存储析构路径的 -Wmaybe-uninitialized 误报无法用 TU 内 pragma 抑制（告警无用户代码锚点，
# 实测文件级 / 语句级 / 包含前后各形态均无效），测试 runner 侧按目标级 -Wno- 收敛，理由与
# 实证写在 cmake/AuroraTestRunner.cmake；库目标保持该告警组全武装。
# MSVC 分支维持默认 /W3 告警面（不改宽度），加 /WX 与 GCC/Clang 腿同口径；MSVC 全口径
# （库 + runner + bench/tools + demos + verify 探针）零 C 告警已经本机 VS18 实测验证——
# 唯一遗留是 jpeg TU 刻意 /EHa 触发的驱动层提示 D9025（/wd 只收 C 告警号、不可抑制，/WX
# 不将其升为错误；该 TU 已关 PCH 消除 C4652），见 cmake/AuroraImageCodecs.cmake。
# 无独立开关：-Werror / /WX 是恒开约束（不存在 AURORA_ENABLE_WERROR 之类的 -D 旋钮，
# 也不随构建类型 / 插桩放宽）；口径见 codespec/BUILD_OPTIONS.md §8。
function(aurora_compiler_library_warnings _tgt)
    if (MSVC)
        target_compile_options(${_tgt} PRIVATE /WX)
    else ()
        target_compile_options(${_tgt} PRIVATE
                -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif ()
endfunction()

# 消费者目标（demo / 测试 / 工具）的编译器旗标：非 MSVC 走 GCC 风格告警，
# MinGW 另有 COFF 段数上限与静态 runtime 专属处置（见 AuroraGNUTargets.cmake）。
function(aurora_compiler_consumer_options _tgt)
    aurora_compiler_library_warnings(${_tgt})
    if (MINGW)
        aurora_gnu_consumer_mingw_options(${_tgt})
    endif ()
endfunction()

# 与 aurora_compiler_consumer_options 成对：链接选项在 aurora_setup_consumer_target 中的
# 调用位置保持不变（原实现在 ARGN include 目录之后），避免链接命令行旗标顺序漂移。
function(aurora_compiler_consumer_link_options _tgt)
    if (MINGW)
        aurora_gnu_consumer_mingw_link_options(${_tgt})
    endif ()
endfunction()

# 第三方源码告警抑制：MSVC 只认 /w，GCC 风格编译器用 -w（外加调用方给的 -Wno-*）。
function(aurora_compiler_suppress_third_party_warnings _tgt)
    if (MSVC)
        target_compile_options(${_tgt} PRIVATE /w)
    else ()
        target_compile_options(${_tgt} PRIVATE -w ${ARGN})
    endif ()
endfunction()

# C 目标语言标准：MSVC 用默认标准，GCC 风格编译器钉 -std=c99。
function(aurora_compiler_c_standard _tgt)
    if (NOT MSVC)
        target_compile_options(${_tgt} PRIVATE -std=c99)
    endif ()
endfunction()

# 抑制 MSVC 对 std::fopen 等 POSIX 函数的弃用警告（render/png.h 使用 std::fopen）。
# clang(MSVC ABI、GNU 前端) 下 CMake 的 MSVC 变量为假但 SIMULATE_ID=MSVC，UCRT 的
# __declspec(deprecated) 同样生效（getenv/freopen 报 -Wdeprecated-declarations），一并覆盖。
function(aurora_compiler_secure_crt_warnings _tgt)
    if (MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC" OR CMAKE_C_SIMULATE_ID STREQUAL "MSVC")
        target_compile_definitions(${_tgt} PUBLIC _CRT_SECURE_NO_WARNINGS)
    endif ()
endfunction()

# Debug 构建优化级别：aurora 库 + 第三方库抬优化（hybrid debug）。
# 默认 CMake Debug 为 -g -O0，渲染热点（库内光栅内核 + 第三方文本光栅 freetype）在 -O0 下
# 比 Release(-O3) 慢数倍，导致 demo/测试在 Debug 下卡顿且难以排查真实性能问题。
# 仅给 aurora 库加优化只能把 Debug 从 ~15 抬到 ~30（paint 仍被 -O0 的 freetype 拖死），
# 故对 aurora 库 + freetype/harfbuzz 等第三方库一并施加（保留 -g 调试信息）：
# 实测把重 UI demo（原应用级 demo_google_play，已退役）的 Debug 帧率从 ~15 抬到接近 Release 的
# ~50 FPS（与 build/ 对齐）。
# 折中方案（hybrid debug）：aurora 库与第三方库优化，demo/测试等消费者目标仍按 -O0 编译，
# 保证你能在自己的 demo 代码里正常单步/断点，而库内光栅热点与第三方文本光栅得到优化。
# 注：freetype 在 Debug 下的逻辑 target 仍为 `freetype`（输出名 libfreetyped.a，带 debug postfix），
#     此处直接作用于其逻辑 target 即可。harfbuzz 同理。
# 覆盖率/ASan 模式会强制 -O0（见 AuroraInstrumentation 的 _aurora_instrument_all_targets 注入），
# 那里以 target_compile_options 追加的 -O0 在命令行末尾生效，覆盖本处的优化旗标，无冲突。
function(aurora_compiler_debug_optimize)
    if (NOT (CMAKE_BUILD_TYPE STREQUAL "Debug"
            AND NOT AURORA_ENABLE_COVERAGE AND NOT AURORA_ENABLE_ASAN))
        return ()
    endif ()
    if (MSVC)
        aurora_msvc_debug_optimize()
    else ()
        # GCC / Clang / Emscripten 共用 -O3。
        target_compile_options(aurora PRIVATE -O3)
        # 第三方库（freetype/harfbuzz）在 Debug 下默认 -O0 编成无优化版本（libfreetyped.a 等），
        # 其文本/shaping 光栅位于 paint 热路径，必须一并抬到 -O3 才能真正释放 Debug 帧率。
        # 这些 target 由 AuroraThirdParty.cmake 经 add_subdirectory 引入，此处直接作用于其逻辑 target。
        foreach (_tp freetype harfbuzz)
            if (TARGET ${_tp})
                target_compile_options(${_tp} PRIVATE -O3)
                # freetype/harfbuzz 在 CMAKE_BUILD_TYPE=Debug 下不会自动获得 NDEBUG，
                # 其内部 FT_ASSERT / 调试检查会在文本/shaping 光栅热路径上每帧执行，
                # 即便 -O3 也仍生效，导致 Debug 帧率被拖到 Release 的一半。
                # 这里显式补 NDEBUG 关闭断言，配合 -O3 真正释放 Debug 帧率。
                target_compile_definitions(${_tp} PRIVATE NDEBUG)
            endif ()
        endforeach ()
    endif ()
    aurora_log("Debug optimization: -O3 on aurora lib + third-party (freetype/harfbuzz) (hybrid debug; replaces default -O0)")
endfunction()
