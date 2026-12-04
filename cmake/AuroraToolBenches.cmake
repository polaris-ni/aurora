# ============================================================
# AuroraToolBenches.cmake — 性能基准与本机时间门槛（由 AuroraTools.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

# 渲染基准：HeadlessSurface + Painter 多矩阵计时（非 CTest 断言，仅性能基线）。
aurora_add_tool(bench_render tools/bench/bench_render.cpp)

# 滚动基准：ScrollBenchHarness 在 Headless 下跑确定性滚动序列，产出 §7 基线。
# app 场景（自包含于 bench_scroll.cpp，复刻真实商店首页形态）即 §7 的滚动基线口径载体，
# 不依赖 examples/ 下任何 fixture 头；synthetic 为无应用形态的对照组。
aurora_add_tool(bench_scroll tools/bench/bench_scroll.cpp)

# 主题读面基准：同一棵树跑「整值拷贝 / 按引用 / 不读」三形态，产出一帧内主题解析次数、
# 每次解析的堆分配与纳秒、换肤一帧耗时（非 CTest；Headless 后端下才可运行）。
aurora_add_tool(bench_theme tools/bench/bench_theme.cpp)

# 状态订阅与序列化基准：全量重订阅的单次耗时、大数组差分的耗时与分配数、
# schema 按值取值与只读视图取值的耗时与分配字节数（非 CTest；分配数是稳定判据）。
aurora_add_tool(bench_state_serial tools/bench/bench_state_serial.cpp)

# Win32 上屏诊断基准：拆分拖选帧的 paint / GDI blit 成本（非 CTest；无 Win32 后端时直接跳过）。
aurora_add_tool(bench_win32_present tools/bench/bench_win32_present.cpp)

# 空闲 CPU 基准：验证事件驱动帧循环的静态界面 CPU 占比与
# 活跃帧 max_fps 节流（非 CTest；无 Win32 后端时直接跳过）。
aurora_add_tool(bench_idle_cpu tools/bench/bench_idle_cpu.cpp)

# GPU 特性基准：常驻流式纹理（视频逐帧更新）与 GPU 层缓存（transform-only 动画）的
# CPU/分配计数对比（非 CTest）。fake GL 驱动桩与 utest_gpu_gl_rhi 共用
# tests/support/fake_gl.h（全量 GLFn 桩 + 确定性计数器），无需真实 GL 上下文。
aurora_add_tool(bench_gpu tools/bench/bench_gpu.cpp)
target_include_directories(bench_gpu PRIVATE "${AURORA_SOURCE_DIR}/tests")

# 本机时间类门槛校验（check_perf_gates.ps1）：门槛已外置为 tools/check/perf_gates.json。
# 仅 Windows 有 bench 上屏基准可执行；pwsh 缺失时跳过（不阻断构建/CI）。
# 说明：时间类门槛受环境抖动影响，不进 CTest；本目标供本机趋势对比，可选运行。
if (WIN32)
    find_program(PWSH_EXE NAMES pwsh powershell)
    if (PWSH_EXE)
        add_custom_target(perf_gates
                COMMAND ${PWSH_EXE}
                        "${AURORA_SOURCE_DIR}/tools/check/check_perf_gates.ps1"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
                COMMENT "Local timing thresholds check (not in CI, local trend comparison only)"
                VERBATIM)
    endif ()
endif ()
