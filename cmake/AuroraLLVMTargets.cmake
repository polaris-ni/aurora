# ============================================================
# AuroraLLVMTargets.cmake — LLVM / Clang 专用目标设置（目标创建后）
# ------------------------------------------------------------
# 由根 CMakeLists.txt 在 add_library(aurora) 之后 include，与其余三个家族的后置模块成对编排。
#
# LLVM 家族当前没有专属的目标级旗标：
#   - 非 MSVC 通用告警 / _CRT_SECURE_NO_WARNINGS（含 clang-cl 的 SIMULATE_ID 分支）
#     见 cmake/AuroraCompiler.cmake；
#   - Debug hybrid 的 -O3 见 cmake/AuroraCompiler.cmake 的 aurora_compiler_debug_optimize；
#   - -std=c99 / 第三方告警抑制见 cmake/AuroraCompiler.cmake 的分发函数；
#   - ASan CRT 与 lld 链接选项须早于目标创建，见 cmake/AuroraLLVM.cmake。
# 后续若新增 LLVM 专属目标旗标（如 clang-cl 专有开关），落在本文件并在
# AuroraCompiler.cmake 的对应分发函数中按 SIMULATE_ID / COMPILER_ID 分支调用。
# ============================================================
