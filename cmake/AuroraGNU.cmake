# ============================================================
# AuroraGNU.cmake — GNU 家族（GCC / MinGW）专用构建设置（目标创建前）
# ------------------------------------------------------------
# 由根 CMakeLists.txt 在 add_library(aurora) 之前 include，与 AuroraMSVC / AuroraLLVM /
# AuroraEmscripten 成对编排，保持四个家族的 include 位置一致。
#
# GNU 家族当前没有必须在目标创建前注入的全局设置：
#   - 消费者目标的 -Wa,-mbig-obj / 静态 runtime 见 cmake/AuroraGNUTargets.cmake；
#   - 关 PCH 的决策见 cmake/AuroraPCH.cmake；
#   - -Wall 等 GCC 风格告警与非 MSVC 通用，见 cmake/AuroraCompiler.cmake；
#   - -std=c99 见 cmake/AuroraCompiler.cmake 的 aurora_compiler_c_standard。
# 后续若新增 GNU 专属全局标志（须早于三方目标取 CMAKE_*_FLAGS 快照），落在本文件。
# ============================================================
