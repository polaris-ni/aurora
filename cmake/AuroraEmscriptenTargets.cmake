# ============================================================
# AuroraEmscriptenTargets.cmake — Emscripten 专用目标设置（目标创建后）
# ------------------------------------------------------------
# 由根 CMakeLists.txt 在 add_library(aurora) 之后 include，与其余三个家族的后置模块成对编排。
#
# Emscripten 当前没有专属的目标级旗标：
#   - -fexceptions / -pthread 是编译 + 链接同参的全局标志，见 cmake/AuroraEmscripten.cmake；
#   - 非 MSVC 通用告警、Debug hybrid -O3、-std=c99、第三方告警抑制
#     走 cmake/AuroraCompiler.cmake 的分发函数（Emscripten 的 COMPILER_ID 为 Clang）。
# 后续若新增 Emscripten 专属目标旗标，落在本文件并在 AuroraCompiler.cmake 的对应分发函数中
# 以 EMSCRIPTEN 优先分支调用。
# ============================================================
