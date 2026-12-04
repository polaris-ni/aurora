# ============================================================
# AuroraUtils.cmake — 公共辅助（配置期日志 + 消费者目标统一配置 + 工具链定位）
# ------------------------------------------------------------
# aurora_log / aurora_warn / aurora_error(<message>...)
# 统一配置期日志前缀 `BUILD AURORA:`；调用形态与 message() 一致（见下方定义处注释）。
#
# aurora_setup_consumer_target(<tgt> [extra private include dirs...])
# 统一处理所有「消费 aurora 库」的可执行目标（demo/测试/工具）的样板：
#   - PRIVATE 链接 aurora（自动获得其 PUBLIC 头目录 / feature 宏 / PCH 锚点）
#   - CXX_STANDARD 20
#   - 应用 Unity 合并（aurora_apply_unity，受 AURORA_UNITY_BUILD 门控；插桩 / lint 下自动退化）
#   - 复用消费者共享 PCH（REUSE_FROM aurora_consumer_pch，受 AURORA_PCH_ENABLED 门控）
#   - 注入项目统一告警标志（与 aurora 自身一致）
#   - MinGW 下追加 -Wa,-mbig-obj（放宽 COFF 段数上限，见函数内注释）
#   - 可选额外 PRIVATE include 目录（ARGN）
# NOMINMAX 由顶层全局 add_compile_definitions 提供（第三方库同样需要），此处不再重复。
# 调用方须在本文件 include 之后、且 aurora_consumer_pch 锚点目标已定义之后调用。
#
# aurora_find_clang_format(<out_var>)
# 定位「真能读懂本仓 .clang-format」的 clang-format（生成链与排版门禁共用同一判据，见函数上方注释）。
# ============================================================

# ---------------------------------------------------------------------------
# 配置期日志：aurora_log / aurora_warn / aurora_error
#
# 输出形态与 message() 一致，仅统一加 `BUILD AURORA:` 前缀。定位不写进消息文本：
# CMake 原生 `CMake Warning/Error at <file>:<line>` 与 Call Stack 已给出真实调用点，
# 宏展开时 Call Stack 直接落到调用方（函数包装会多一层本文件内部帧）；STATUS 行
# 本身无原生位置，保持纯输出行。行号不能靠 CMAKE_CURRENT_LIST_LINE 伪造——实测
# 宏/函数里该变量取到的是定义处行号，而非调用行号。
#
# 用**宏**而非函数：CMAKE_CURRENT_LIST_FILE 在宏内为调用点文件（函数为定义处文件）。
# 变参语义与 message() 逐字一致：多实参无分隔符拼接，单实参含分号原样保留。
# 逐项取 ARGV<n> 交给 _aurora_join_message()：把 ${ARGN} 再转发一层会被列表展开
# 拆掉实参中的分号。当前仓库实际最多 6 个实参，上限取 8 作防御。
# ---------------------------------------------------------------------------
function(_aurora_join_message _out_var)
    set(_joined "")
    math(EXPR _last "${ARGC} - 2")
    if (_last GREATER -1)
        foreach (_i RANGE ${_last})
            math(EXPR _index "${_i} + 1")
            string(APPEND _joined "${ARGV${_index}}")
        endforeach ()
    endif ()
    set(${_out_var} "${_joined}" PARENT_SCOPE)
endfunction()

macro(aurora_log)
    if (ARGC GREATER 8)
        message(FATAL_ERROR "BUILD AURORA: aurora_log accepts at most 8 message arguments")
    endif ()
    _aurora_join_message(_aurora_log_message
            "${ARGV0}" "${ARGV1}" "${ARGV2}" "${ARGV3}"
            "${ARGV4}" "${ARGV5}" "${ARGV6}" "${ARGV7}")
    # STATUS 状态行：`-- BUILD AURORA: <msg>`。
    message(STATUS "BUILD AURORA: ${_aurora_log_message}")
    unset(_aurora_log_message)
endmacro()

macro(aurora_warn)
    if (ARGC GREATER 8)
        message(FATAL_ERROR "BUILD AURORA: aurora_warn accepts at most 8 message arguments")
    endif ()
    _aurora_join_message(_aurora_warn_message
            "${ARGV0}" "${ARGV1}" "${ARGV2}" "${ARGV3}"
            "${ARGV4}" "${ARGV5}" "${ARGV6}" "${ARGV7}")
    message(WARNING "BUILD AURORA: ${_aurora_warn_message}")
    unset(_aurora_warn_message)
endmacro()

macro(aurora_error)
    if (ARGC GREATER 8)
        message(FATAL_ERROR "BUILD AURORA: aurora_error accepts at most 8 message arguments")
    endif ()
    _aurora_join_message(_aurora_error_message
            "${ARGV0}" "${ARGV1}" "${ARGV2}" "${ARGV3}"
            "${ARGV4}" "${ARGV5}" "${ARGV6}" "${ARGV7}")
    # 复用 FATAL_ERROR，保证错误中断与退出码不变。
    message(FATAL_ERROR "BUILD AURORA: ${_aurora_error_message}")
    unset(_aurora_error_message)
endmacro()

function(aurora_setup_consumer_target _tgt)
    # 链接 aurora 静态库（PUBLIC 传递头目录 / feature 宏 / 版本定义）。
    target_link_libraries(${_tgt} PRIVATE aurora)
    set_target_properties(${_tgt} PROPERTIES CXX_STANDARD 20)

    # Unity 合并（AURORA_UNITY_BUILD=ON 时生效；插桩 / lint 构建下自动退化）。
    # 单文件目标（各 demo / gen_* 生成器）合并没有收益，CMake 自动为空操作。
    aurora_apply_unity(${_tgt})

    # 复用消费者共享 PCH：门控与 REUSE_FROM 实现统一在 cmake/AuroraPCH.cmake。
    aurora_pch_reuse(${_tgt})

    # 编译器旗标（告警 / MinGW -Wa,-mbig-obj）：实现见 cmake/AuroraCompiler.cmake 分发
    # 与 cmake/AuroraGNUTargets.cmake，调用位置保持原有的「告警 → mbig-obj → include → link」次序。
    aurora_compiler_consumer_options(${_tgt})

    # 可选额外 PRIVATE include 目录（如 examples/demos、tests/）。
    if (ARGN)
        target_include_directories(${_tgt} PRIVATE ${ARGN})
    endif ()

    # MinGW 静态链接 GCC runtime / winpthread（实现见 cmake/AuroraGNUTargets.cmake）。
    aurora_compiler_consumer_link_options(${_tgt})
endfunction()

# ---------------------------------------------------------------------------
# AURORA_CLANG_FORMAT_STYLE — 本仓排版配置的**钉死引用形态**（`file:<绝对路径>`）。
#
# ⚠️ 任何调用 clang-format 的地方都必须用它，不得写裸 `--style=file`。裸形态的配置解析口径
#   取决于入参类型：给**具名文件**时从「该文件所在目录」逐级上溯，只有走标准输入才看工作目录。
#   生成链（AuroraTools 的 generate_error_codes）把产物先落在 `<build>/_gen_error_codes_stage/`
#   再拷回源码树，构建目录一旦位于仓库外（`cmake -B <仓外目录>`、WSL 侧的仓外构建树），裸形态就
#   寻不到配置、**静默退化成内置 LLVM 风格（2 空格 / 80 列）**，再把这份退化产物拷进版控文件。
#   实测代价：内容与 HEAD 一字未改，仅排版退化就让 check_doc_comments 报 26 条、format-check
#   报整文件 diff。钉死路径后，配置来源与构建目录位置解耦；探测与实调用同用这一形态，退化才不可能
#   「探测通过、产物却红」。Windows 与 WSL 两侧实测（clang-format 22.1.2 / Ubuntu 21.1.8）：
#   该形态下重新生成的 error_codes.gen.h 与 HEAD 逐字节相同。
set(AURORA_CLANG_FORMAT_STYLE "file:${AURORA_SOURCE_DIR}/.clang-format")

# ---------------------------------------------------------------------------
# aurora_find_clang_format(<out_var>)
#   按 AURORA_CLANG_FORMAT_CANDIDATES 的顺序挑出**第一个能读懂本仓 `.clang-format`** 的
#   clang-format，绝对路径写入 <out_var>；一个都不行则写空串（不 FATAL_ERROR）。
#
# 生成链（AuroraTools 的 generate_error_codes）与排版门禁（AuroraFormat 的 format/format-check）
# 共用本函数，两处因此必然落在同一个可执行文件上——避免「生成时按 A 版本折行、门禁按 B 版本
# 判红」这类口径漂移。
# ---------------------------------------------------------------------------
set(AURORA_CLANG_FORMAT_CANDIDATES "clang-format-22;clang-format-21;clang-format-20;clang-format"
        CACHE STRING "clang-format executables to probe, in order (first one that parses .clang-format wins)")

function(aurora_find_clang_format _out)
    set(_picked "")
    foreach(_cand IN LISTS AURORA_CLANG_FORMAT_CANDIDATES)
        unset(_exe)
        find_program(_exe NAMES "${_cand}")
        if (NOT _exe)
            continue()
        endif ()
        # 探测用钉死形态（见 AURORA_CLANG_FORMAT_STYLE）：既不依赖 cwd，也不依赖被检查文件的位置，
        # 与生成链 / 排版门禁的实调用完全同口径——否则会出现「探测恒通过、实调用却因寻不到配置而
        # 静默退化成内置 LLVM 风格」。
        execute_process(COMMAND "${_exe}" --dump-config "--style=${AURORA_CLANG_FORMAT_STYLE}"
                RESULT_VARIABLE _rc
                OUTPUT_VARIABLE _probe_out
                ERROR_VARIABLE _probe_err)
        if (_rc EQUAL 0)
            set(_picked "${_exe}")
            break()
        endif ()
        # 把工具自己报的第一行带出来：只给退出码时，「版本读不懂配置」与「二进制压根跑不起来
        # （缺共享库 / 不是 clang-format）」在日志里长得一模一样，无法判因。
        string(STRIP "${_probe_err}${_probe_out}" _probe_msg)
        string(REGEX MATCH "[^\r\n]+" _probe_msg "${_probe_msg}")
        aurora_log("clang-format: '${_cand}' rejected (exit ${_rc}) ${_probe_msg} -- try the next candidate")
    endforeach()
    set(${_out} "${_picked}" PARENT_SCOPE)
endfunction()
