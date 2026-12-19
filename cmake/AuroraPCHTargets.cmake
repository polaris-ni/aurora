# ============================================================
# AuroraPCHTargets.cmake — 消费者共享 PCH 锚点目标
# ------------------------------------------------------------
# 与 AuroraPCH.cmake 成对：本模块在 aurora 目标创建、后端 / TLS / SIMD 装配之后 include，
# 须早于全部消费者目标（AuroraTools / AuroraTests / AuroraDemos）。门控变量
# AURORA_PCH_ENABLED 与其单一真相决策见 AuroraPCH.cmake。
#
# 消费者 TU 的最大解析成本是 aurora.h 伞头（全部 widget/render 公共头）。aurora 库自身
# 的 PCH 刻意不含库内头（保证库开发时命中率），但对消费者而言 aurora.h 变更本就会
# 触发其 TU 重编，把它整体预编译并共享**不增加任何失效面**，只省去 250+ TU 的重复解析：
# 锚定到一个空静态库目标编一份 .gch，全部消费者经 REUSE_FROM 复用（入口为
# AuroraPCH.cmake 的 aurora_pch_reuse）。
# ============================================================

if (AURORA_PCH_ENABLED)
    file(WRITE "${CMAKE_BINARY_DIR}/aurora_consumer_pch.cpp"
            "// Auto-generated: anchor TU for the shared consumer PCH (no content, it only carries the .gch build).\n")
    add_library(aurora_consumer_pch STATIC "${CMAKE_BINARY_DIR}/aurora_consumer_pch.cpp")
    target_link_libraries(aurora_consumer_pch PUBLIC aurora)
    # 显式钉 C++20：消费者经 aurora_setup_consumer_target 统一设 CXX_STANDARD 20，此处须一致，
    # 否则锚点用编译器默认标准（可能因全局 CMAKE_CXX_STANDARD 切换而偏离）→ 预定义宏
    # （如 __cpp_runtime_arrays，仅 C++17/20 定义）与消费 TU 不符，触发 -Winvalid-pch 回退。
    set_target_properties(aurora_consumer_pch PROPERTIES CXX_STANDARD 20)
    # 项目统一告警（含 -Werror）：PCH 锚点 TU 编的是同一份伞头，与消费者 TU 同口径。
    aurora_compiler_library_warnings(aurora_consumer_pch)
    # Clang PCH 的时间戳开关必须在 PCH 生成边上也生效（与消费者同选项，见 AuroraPCH.cmake）。
    target_compile_options(aurora_consumer_pch PRIVATE ${AURORA_PCH_CCACHE_OPTIONS})
    target_precompile_headers(aurora_consumer_pch PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include/aurora/aurora.h")
endif ()
