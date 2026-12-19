# ============================================================
# AuroraMSVCTargets.cmake — MSVC 专用目标设置（目标创建后）
# ------------------------------------------------------------
# 由根 CMakeLists.txt 在 add_library(aurora) 之后 include；实现函数供 AuroraCompiler.cmake
# 的分发函数调用（CMake 函数体在执行期解析）。
# 编译选项/标志的全局设置见 cmake/AuroraMSVC.cmake。
# ============================================================

# Debug hybrid 优化（MSVC 面）：aurora 库与 freetype/harfbuzz 一并抬 /O2，保留 -g 调试信息。
# /RTC1 已在前置模块从 Debug 标志中清除（D8016 不兼容）；freetype/harfbuzz 补 NDEBUG 关闭
# 热路径上的 FT_ASSERT（详见 AuroraCompiler.cmake 的 aurora_compiler_debug_optimize 注释）。
function(aurora_msvc_debug_optimize)
    target_compile_options(aurora PRIVATE /O2)
    foreach (_tp freetype harfbuzz)
        if (TARGET ${_tp})
            target_compile_options(${_tp} PRIVATE /O2)
            target_compile_definitions(${_tp} PRIVATE NDEBUG)
        endif ()
    endforeach ()
endfunction()
