# ============================================================
# AuroraPCH.cmake — PCH 门控决策 + 库自身 PCH + 消费者复用入口
# ------------------------------------------------------------
# 与 AuroraPCHTargets.cmake 成对：本模块在 add_library(aurora) 之后、后端 / TLS / SIMD
# 模块之前 include；锚点目标定义在其后的 AuroraPCHTargets.cmake，须早于全部消费者目标
# （demo / 测试 / 工具经 aurora_setup_consumer_target 复用）。
#
# 本模块是 PCH 相关逻辑的单一真相：
#   - AURORA_PCH_ENABLED 门控（插桩构建 + 编译器侧判定）
#   - 库自身 PCH 接入（aurora 目标 PRIVATE）
#   - aurora_pch_reuse(<tgt>)：消费者目标 REUSE_FROM 的唯一入口，供 AuroraUtils 调用。
#     函数体执行期解析，故 AuroraUtils 在前部 include 时引用本函数是安全的，只要真实
#     调用发生在 include(AuroraPCH) 之后。
#
# 编译器家族原先各自持有的 PCH 判定已归拢到 aurora_pch_enabled 内，编译器模块不再
# 感知 PCH。全部开关/宏/环境变量统一列于 codespec/BUILD_OPTIONS.md（唯一权威来源）。
# ============================================================

# PCH 编译器侧决策：GCC 直接关闭。
function(_aurora_pch_compiler_enabled _out)
    set(_enabled ON)
    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # GCC 侧实测（MinGW/gcc 16.1）：消费者 .gch 达 296MB 且从未被命中——gch 生成/消费侧
        # 编译器设置失配致每个消费者 TU 都报 -Winvalid-pch 拒用，但拒用前仍完整探测该文件；
        # 且 ccache 为算 key 也要全文 hash 一遍。每个 TU ≈ 600MB 纯亏损 I/O × 250 TU ≈ 144GB/
        # 次脏构建，16 并发下每边膨胀至 10-39s（solo 0.9s）。即便修好失配，生效的 gch 仍要
        # 每 TU 全量加载 296MB + ccache 全量 hash，净收益为负——故 GCC 直接关闭消费者 PCH，
        # 消费者走伞头文本编译 + ccache 缓存（配置经 AuroraCcache 启动器注入）。
        # 库自身 gch（122MB，标准库）同病：每库 TU 全量加载 + ccache 全文
        # hash，全量重编 155.4s（266 边）→ 关闭后库侧重编 68s（91 边），冷构建省约 1 分钟，
        # 且头文件变更不再使全部库 TU 的缓存键失效（gch 字节参与 key）。一并关闭。
        set(_enabled OFF)
    endif ()
    set(${_out} "${_enabled}" PARENT_SCOPE)
endfunction()

# PCH 单一真相变量：插桩构建强制关闭（AuroraInstrumentation 对全部目标
# DISABLE_PRECOMPILE_HEADERS，PCH 编排须一并跳过，否则 CMake 对「REUSE_FROM 一个
# DISABLE_PRECOMPILE_HEADERS 锚点」报 "ignoring" 警告）；编译器侧判定见上。
function(aurora_pch_enabled _out)
    set(_enabled ON)
    if (AURORA_ENABLE_COVERAGE OR AURORA_ENABLE_ASAN)
        set(_enabled OFF)
    endif ()
    # 用户/CI 显式关 PCH（CMAKE_DISABLE_PRECOMPILE_HEADERS=ON）时，本编排必须同步跳过：
    # 否则 target_precompile_headers 与 REUSE_FROM 仍会装配，而锚点已被 CMake 关掉，
    # 生成期报 "ignoring" 警告且消费者拿不到 gch。CI 上这是「用 PCH 换缓存命中」的开关
    # （MSVC/sccache 与 clang-cl/ccache 都不缓存 /Yu 边，关 PCH 才能整腿命中）。
    if (CMAKE_DISABLE_PRECOMPILE_HEADERS)
        set(_enabled OFF)
    endif ()
    # 编译器判定恒执行（与迁移前的判定次序一致），即使插桩已关也不短路。
    _aurora_pch_compiler_enabled(_compiler_enabled)
    if (NOT _compiler_enabled)
        set(_enabled OFF)
    endif ()
    unset(_compiler_enabled)
    set(${_out} "${_enabled}" PARENT_SCOPE)
endfunction()

aurora_pch_enabled(AURORA_PCH_ENABLED)

# Clang 系 PCH 与 ccache 共存所需的额外编译选项。ccache 手册「Precompiled headers」
# 要求 Clang 加 -fno-pch-timestamp：否则 PCH 内嵌构建时间戳，消费边即便走 -include
# 隐式 PCH，预处理/清单哈希也每次不同——表现为「不带 PCH 的三方边全命中、带 PCH 的
# 库与消费者边每跑必 miss」（macOS 腿实测 413 命中 ≈ 394 条三方边，720 miss 全是
# aurora/测试 TU）。GCC 已在 _aurora_pch_compiler_enabled 整体关 PCH，MSVC/clang-cl
# 不接 ccache，故这里只对 Clang/AppleClang 生效。PCH 生成边与全部消费边都要带。
# 必须经 -Xclang 转发：-fno-pch-timestamp 是 cc1 选项，直接传给 clang 驱动会报
# "unknown argument"（run 49320425101 的 linux-clang / wasm 腿实测）。
set(AURORA_PCH_CCACHE_OPTIONS "")
if (AURORA_PCH_ENABLED AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    list(APPEND AURORA_PCH_CCACHE_OPTIONS -Xclang -fno-pch-timestamp)
endif ()

# 库自身 PCH：只聚合「稳定且不常变更」的重型头（标准库），不纳入高频
# 变更的 aurora 自有头以保证库开发时的命中率（见 aurora_pch.h 收录原则）；PRIVATE 仅
# aurora 库编译一份 .gch。消费者（demo/测试/工具）另有含 aurora.h 的共享 PCH，见
# AuroraPCHTargets.cmake 的 aurora_consumer_pch 目标（历史上 PUBLIC + 空 PCH：每目标
# 一份空 .gch，纯开销零收益）。
if (AURORA_PCH_ENABLED)
    target_compile_options(aurora PRIVATE ${AURORA_PCH_CCACHE_OPTIONS})
    target_precompile_headers(aurora PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include/aurora/aurora_pch.h")
endif ()

# 消费者复用入口：含 aurora.h 的 .gch 只编一份；flags 不匹配时 GCC 安全回退为文本包含。
# 插桩构建下 PCH 关闭，跳过 REUSE_FROM（见 AURORA_PCH_ENABLED）。
function(aurora_pch_reuse _tgt)
    if (AURORA_PCH_ENABLED)
        target_compile_options(${_tgt} PRIVATE ${AURORA_PCH_CCACHE_OPTIONS})
        target_precompile_headers(${_tgt} REUSE_FROM aurora_consumer_pch)
    endif ()
endfunction()
