# ============================================================
# AuroraTests.cmake — 注册式测试 runner（CTest）
# ------------------------------------------------------------
# tests/unit、tests/integration 与 tests/e2e（真实后端端到端，受 AURORA_BUILD_E2E 门控）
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

option(AURORA_BUILD_TESTS "Build Aurora tests" ON)
# 真实后端端到端用例（tests/e2e/，etest_ 前缀）：建真实窗口 + 走上屏链路，需要显示环境，
# 故独立开关便于无显示环境整体退避；Emscripten 交叉构建下另行强制不纳入（见下方 GLOB）。
option(AURORA_BUILD_E2E "Build Aurora end-to-end (real backend) tests" ON)
if (AURORA_BUILD_TESTS)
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
    if (AURORA_BUILD_E2E AND NOT EMSCRIPTEN)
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
endif ()
