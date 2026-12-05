# ============================================================
# AuroraTests.cmake — 注册式测试 runner（CTest）
# ------------------------------------------------------------
# tests/unit、tests/integration 与 tests/e2e（真实后端端到端，AURORA_BUILD_TESTS=ALL 时纳入）
# 下全部用例 TU 链入单一可执行 aurora_test_runner：
#   - 全量构建从「每文件一个 exe、各自链接 libaurora」降为一次链接（极速构建的核心）；
#   - 用例由框架静态注册，main 由框架唯一提供（tests/framework/test_main.cpp 的 main()）；
#     测试文件禁止自定义 main()。
#   - CTest 粒度：每条 add_test = runner --run=<stem>（文件级，进程隔离）。
#
# ⚠️ 空源集 guard：测试体系重写期间（「破旧」与「立骨」之间）tests/unit 与
#    tests/integration 可能为空。此时 add_executable 收到空源集会直接报 CMake 错误，
#    registry_integrity 依赖的 $<TARGET_FILE:aurora_test_runner> 亦无法解析。
#    故静态校验类用例先行注册，随后对空源集提前 return —— 只保留静态校验，
#    跳过 runner 相关的一切。
#
# 已移除的旧机制（重写清理，勿恢复）：
#   - 全局属性 _aurora_test_targets：全仓零消费者；AURORA_ENABLE_DEBUG 现由 aurora 的
#     PUBLIC 编译定义自动传播给所有消费者，测试 target 无需额外处理。
#   - RUN_SERIAL 硬编码注入：并行模型改为「进程隔离 + 资源虚拟化」，由框架在用例边界
#     隔离共享资源（tmpdir / cwd / 单例 / 剪贴板），不再依赖 CTest 串行。
#   - WORKING_DIRECTORY 白名单（原 14 条）：框架启动时统一把 cwd 切到仓库根，
#     相对路径经 tests/support/paths.h 解析。
#
# 注册逻辑按职责拆在同前缀子模块：AuroraTestGates.cmake 注册静态校验 / 门禁，
# AuroraTestRunner.cmake 定义 runner、分片与用例注册；空源集 guard 留在父模块，
# 以保证重写中间态下两项职责仍按原顺序生效。
# ============================================================

# 测试构建三档（单枚举，消除「E2E=ON 而 TESTS=OFF」一类无效组合）：
#   OFF  = 不建 runner、不注册任何 check_* 门禁（ctest 空跑，不是通过）
#   UNIT = tests/*.cpp + tests/unit + tests/integration（无真实后端 E2E）
#   ALL  = UNIT 再加 tests/e2e（etest_ 前缀；Emscripten 下仍强制排除）
# 产物类开关默认 OFF：对「把 Aurora 当框架用」的下游没有意义，默认关才能让消费侧零配置。
# 本仓自身开发与 CI 经 CMakePresets.json 与流水线显式打开，故 ctest 覆盖面不变。
set(AURORA_BUILD_TESTS "OFF" CACHE STRING
        "Build Aurora tests: OFF = none, UNIT = unit + integration, ALL = UNIT + real-backend E2E")
set_property(CACHE AURORA_BUILD_TESTS PROPERTY STRINGS OFF UNIT ALL)
if (NOT AURORA_BUILD_TESTS MATCHES "^(OFF|UNIT|ALL)$")
    aurora_error("AURORA_BUILD_TESTS must be one of OFF, UNIT, ALL (got '${AURORA_BUILD_TESTS}';"
            " the legacy boolean ON/OFF form is no longer accepted)")
endif ()
if (NOT AURORA_BUILD_TESTS STREQUAL "OFF")
    enable_testing()
    # 框架源（registry / runner / main）恒参与构建；用例源可为空（重写中间态）。
    file(GLOB AURORA_TEST_FRAMEWORK_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/framework/*.cpp")
    file(GLOB AURORA_TEST_CASE_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/*.cpp")
    # 真实后端端到端用例（tests/e2e/）。Emscripten 交叉构建下不纳入：wasm 产物没有宿主
    # 窗口与显示（WASM E2E 走 opt-in 的真实浏览器 + CDP 通道）。此处口径必须与下方
    # registry_integrity 的 --tests-dir 完全一致，否则该配置会扫到未注册的 stem 而误红。
    if (AURORA_BUILD_TESTS STREQUAL "ALL" AND NOT EMSCRIPTEN)
        file(GLOB AURORA_TEST_E2E_SOURCES CONFIGURE_DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/*.cpp")
    else ()
        set(AURORA_TEST_E2E_SOURCES "")
    endif ()
    list(APPEND AURORA_TEST_CASE_SOURCES ${AURORA_TEST_E2E_SOURCES})
    set(AURORA_TEST_SOURCES ${AURORA_TEST_FRAMEWORK_SOURCES} ${AURORA_TEST_CASE_SOURCES})

include(AuroraTestGates)

    # ---- 空源集 guard ----
    if (NOT AURORA_TEST_SOURCES)
        aurora_log("Tests: no test sources found (tests/unit|integration empty) - runner target skipped")
        return ()
    endif ()

include(AuroraTestRunner)
else ()
    # ⚠️ 必须说清：门禁与用例全部挂在 enable_testing() 之下（include(AuroraTestGates) 在上面的
    # if 里），本开关关掉时 ctest 在该构建目录里**一个用例都不注册**——空跑得全绿，不是通过。
    aurora_warn("AURORA_BUILD_TESTS=OFF: no test runner is built, enable_testing() is not called and"
            " NONE of the check_* gates are registered -- ctest in this build directory runs nothing"
            " (an empty run is NOT a pass). Turn it on with -DAURORA_BUILD_TESTS=UNIT or ALL"
            " (the repository presets and CI use ALL).")
endif ()
