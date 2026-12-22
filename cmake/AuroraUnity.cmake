# ============================================================
# AuroraUnity.cmake — Unity（jumbo）构建开关
# ------------------------------------------------------------
# 把目标的多个源文件合并为少量 unity TU（生成 #include 原文件的批处理源），
# 摊薄「每个 TU 各解析一遍 aurora.h 伞头（315 个公共头）」的重复成本，
# 是全量 / 冷构建场景的编译加速旋钮。
#
# ⚠️ 选型理由（与 ccache 的相互关系，实测数据见 BUILD_OPTIONS.md §4.8）：
#   unity 用「单文件迭代变慢」换「全量构建变快」——改动一个文件会令其所在
#   整个批次（AURORA_UNITY_BATCH_SIZE 个文件）一起重编，且批次内容变了
#   ccache 亦不命中。缺省 ON（全量构建收益为主，批大小缺省 8 把单文件迭代
#   劣化压低约一半；实测端到端约 2.6 倍，2 倍硬门槛需显式
#   -DAURORA_UNITY_BUILD=OFF）。
#   按目标开启：AURORA_UNITY_TARGETS 列出目标名（分号分隔），即使全局关闭也为
#   这些目标启用（如 -DAURORA_UNITY_BUILD=OFF -DAURORA_UNITY_TARGETS=aurora_test_runner）。
#
# ⚠️ 插桩构建（覆盖率 / ASan）强制关闭：覆盖率行归属会全部落到生成的 unity
#   文件上，per-file 归因失效；ASan 的符号归因同样劣化。与 cmake/AuroraPCH.cmake
#   的 PCH 门控（AURORA_PCH_ENABLED）同口径——同样依赖 -D 传入时 cache 项已存在。
#
# ⚠️ clang-tidy 门禁构建（显式 -DAURORA_ENABLE_CLANG_TIDY=ON，CI lint 作业形态）
#   强制关闭：lint 从 compile_commands.json 取 TU 清单，unity 下清单变成构建
#   目录里的生成文件（内容 = 被合并的全部源），按路径的排除名单、分片与
#   --git-diff 挑选全部失真。lint 需要真实 TU 路径，故该配置下不合并；
#   用户同时显式 -DAURORA_UNITY_BUILD=ON 时以用户意图为准（已知取舍，见 §4.8）。
#
# 生效目标：aurora 库、aurora_test_runner（含分片）、aurora_add_tool 族与
# aurora_json；单文件目标（各 demo / gen_* 生成器）合并无收益，自动为空操作。
# 覆盖率 / ASan / clang-tidy 之外的消费者（demo / 工具）经
# aurora_setup_consumer_target 统一接入，无需逐个目标接线。
# ============================================================

# 默认 ON：全量 / 冷构建收益主导，批大小缺省 8 将单文件迭代劣化压低约一半
# （实测见 BUILD_OPTIONS.md §4.8）；它不属于平台 / 特性 / 依赖三类，不做自动探测。
aurora_option(AURORA_UNITY_BUILD
        "Combine target sources into unity (jumbo) batches to speed up full builds; slows single-file iteration"
        ON REASON "default on: full-build speedup with batch size 8 bounds single-file iteration slowdown; set OFF for per-file iteration priority")

set(AURORA_UNITY_BATCH_SIZE "8" CACHE STRING
        "Maximum sources per unity TU when AURORA_UNITY_BUILD=ON (larger = faster full builds, slower single-file rebuilds)")
if (NOT AURORA_UNITY_BATCH_SIZE MATCHES "^[1-9][0-9]*$")
    aurora_error("AURORA_UNITY_BATCH_SIZE must be a positive integer (got '${AURORA_UNITY_BATCH_SIZE}')")
endif ()

# 按目标启用清单（分号分隔的目标名）：全局 AURORA_UNITY_BUILD=OFF 时仍为列出的目标启用
# unity（例如只让最大的测试 runner 合并：-DAURORA_UNITY_TARGETS=aurora_test_runner；
# 分片 runner 目标名为 aurora_test_runner_s0 / _s1 …，需逐个列出）。全局 ON 时本清单多余，
# 但列出的目标不受「未显式开 unity」的自动退化约束（等同用户对该目标显式表态）。
set(AURORA_UNITY_TARGETS "" CACHE STRING
        "Semicolon-separated target names that enable unity batching even when AURORA_UNITY_BUILD=OFF (e.g. aurora_test_runner)")

# aurora_apply_unity(<tgt>)：对单个目标应用 unity 属性。
# 空操作条件：开关关闭 / 插桩构建 / clang-tidy 门禁构建。
function(aurora_apply_unity _tgt)
    # 全局开关或按目标清单任一为真即启用（清单允许在全局 OFF 时只给指定目标开）。
    set(_aurora_unity_enabled OFF)
    if (AURORA_UNITY_BUILD)
        set(_aurora_unity_enabled ON)
    endif ()
    if (_tgt IN_LIST AURORA_UNITY_TARGETS)
        set(_aurora_unity_enabled ON)
        set(_aurora_unity_target_explicit ON)
    else ()
        set(_aurora_unity_target_explicit OFF)
    endif ()
    if (NOT _aurora_unity_enabled)
        return()
    endif ()
    # 插桩关闭口径与 cmake/AuroraPCH.cmake 的 AURORA_PCH_ENABLED 一致：依赖 -D 传入时 cache 项
    # 在 include 本模块前已存在（开关声明在 AuroraInstrumentation，最后 include）。
    if (AURORA_ENABLE_COVERAGE OR AURORA_ENABLE_ASAN)
        return()
    endif ()
    # clang-tidy 门禁构建：lint 从 compile_commands.json 取 TU 清单，unity 下清单
    # 变成构建目录里的生成文件（内容 = 被合并的全部源），按路径的排除名单、分片与
    # --git-diff 挑选全部失真；CI lint 作业经 -DAURORA_ENABLE_CLANG_TIDY=ON 传入，
    # 需要真实 TU 路径，故其构建目录不合并。
    # 极性判定：clang-tidy **显式**开启（-D/-DAURORA_ENABLE_CLANG_TIDY=ON，CI lint 作业与
    # 固定公共串形态）且 unity 未被用户显式表态（全局显式 -DAURORA_UNITY_BUILD=ON，或目标
    # 列入 AURORA_UNITY_TARGETS）时跳过。只认显式 lint：依赖探测自动得到的 lint=ON 不应
    # 悄悄关掉默认 ON 的 unity（否则装有 clang-tidy 的机器默认构建与 reconfigure 行为漂移）；
    # 显式同时开两者时以用户意图为准（lint 将看到 unity TU，属已知取舍，见 BUILD_OPTIONS.md
    # §4.8）。开关声明 Timing：AuroraLint 在末尾才 aurora_option 声明本开关，故未给 -D 时
    # 本处读到 false（视为未显式）；显式 -D 的 cache 项在目标定义前已存在，判定稳定。
    aurora_option_is_explicit(AURORA_UNITY_BUILD _aurora_unity_global_explicit)
    aurora_option_is_explicit(AURORA_ENABLE_CLANG_TIDY _aurora_lint_explicit)
    if (AURORA_ENABLE_CLANG_TIDY AND _aurora_lint_explicit
            AND NOT _aurora_unity_global_explicit AND NOT _aurora_unity_target_explicit)
        return()
    endif ()
    # 单源文件目标（各 demo / gen_* 生成器）合并零收益，且协程 lambda 等 TU-local 类型
    # 在合并 TU 中触发 -Werror=subobject-linkage（CI linux-gcc-release 的 demo_async 实测：
    # Frame 字段类型 internal / no linkage）——跳过。BUILD_OPTIONS.md §4.8「单文件目标
    # 自动为空操作」的判定落点即此处。
    get_target_property(_aurora_unity_sources ${_tgt} SOURCES)
    list(LENGTH _aurora_unity_sources _aurora_unity_source_count)
    if (_aurora_unity_source_count EQUAL 1)
        return()
    endif ()
    set_target_properties(${_tgt} PROPERTIES
            UNITY_BUILD ON
            UNITY_BUILD_BATCH_SIZE ${AURORA_UNITY_BATCH_SIZE})

    # Win32 对象式宏守卫：unity 把多个 TU 合并进同一批处理源，批次内任一 TU 先包含
    # <windows.h> 后，DrawText / CreateWindow / LoadImage 等对象式宏对**后续所有** TU
    # 生效，把本仓公共标识符（如 CmdKind::DrawText）替换掉——与 ODR 重名同族的
    # 「依赖 batch 边界运气」问题，单文件排除无法收敛（详见 BUILD_OPTIONS.md §4.8）。
    # 本仓从不调用裸 DrawText / CreateWindow API（LoadImage 只用带后缀的 LoadImageW），
    # 故逐 include 前置 undef 不破坏任何 Win32 API 调用。用 CMake 原生的逐 include
    # 注入属性（非文件顶部单次 undef——后者会被同批次后续 TU 的 #define 重新污染），
    # 与顶层 NOMINMAX 全局范式同款。只在 Windows 注入：Linux / macOS 无这些宏，
    # 注入空转且会给非 Windows unity 腿徒增生成差异。
    # small：MSVC / clang-cl 的 Windows SDK 链（rpc.h → rpcndr.h）定义 `#define small
    # char`，MinGW 无此头链——测试代码大量以 small 作变量名 / 字段名（shapes.small 等），
    # CI windows-msvc / windows-llvm 实锤（C2059 / C2628）。本仓不使用 RPC，undef 安全。
    if (WIN32)
        set(_aurora_unity_macro_guard [[
#if defined(DrawText)
#undef DrawText
#endif
#if defined(CreateWindow)
#undef CreateWindow
#endif
#if defined(LoadImage)
#undef LoadImage
#endif
#if defined(small)
#undef small
#endif
#if defined(far)
#undef far
#endif
#if defined(near)
#undef near
#endif
]])
        set_target_properties(${_tgt} PROPERTIES
                UNITY_BUILD_CODE_BEFORE_INCLUDE "${_aurora_unity_macro_guard}")
    endif ()
endfunction()

# aurora_unity_exclude(<路径模式>...)：把匹配到的源文件标记为「不进 unity 批次」
# （SKIP_UNITY_BUILD_INCLUSION，CMake 4.4 起对普通源文件生效）——合并进同一 TU
# 会 ODR 重定义的文件独立编译，与关闭 unity 时逐字节相同，其余 TU 照常合并。
# 用法传目录（递归）或单文件；开关关闭时为空操作。
function(aurora_unity_exclude)
    # 全局关闭但 AURORA_UNITY_TARGETS 指定了目标时，排除仍须生效（如 aurora 库被点名）。
    if (NOT AURORA_UNITY_BUILD AND NOT AURORA_UNITY_TARGETS)
        return()
    endif ()
    foreach (_pat ${ARGN})
        file(GLOB_RECURSE _excl CONFIGURE_DEPENDS "${_pat}")
        if (_excl)
            set_source_files_properties(${_excl} PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
            list(LENGTH _excl _n)
            aurora_log("Unity: excluded ${_n} file(s) from batching (ODR): ${_pat}")
        endif ()
    endforeach ()
endfunction()
