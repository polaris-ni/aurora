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
# aurora_option(<NAME> <doc> <auto-default> [REASON <ascii>])
# 全部编译开关的统一声明入口（显式优先 / 未指定时按当前环境重算 / 登记日志），
# 末尾由 aurora_option_summary() 打印全量开关表；探测辅助 aurora_probe_program
# 每次 configure 重算，不沿用上一次的 find_program 缓存条目。
#
# aurora_find_clang_format(<out_var>)
# 定位「真能读懂本仓 .clang-format」的 clang-format（生成链与排版门禁共用同一判据，见函数上方注释）。
# ============================================================

# ---------------------------------------------------------------------------
# 三个日志宏（log / warn / error）共用同一形态：
#   1. 实参数防御（上限 8）；
#   2. `${ARGN}` 文本替换成实参列表后带引号落进普通变量，list(JOIN) 无分隔拼接；
#   3. 前缀输出。
#
# 输出形态与 message() 一致，仅统一加 `BUILD AURORA:` 前缀。定位不写进消息文本：
# CMake 原生 `CMake Warning/Error at <file>:<line>` 与 Call Stack 已给出真实调用点，
# 宏展开时 Call Stack 直接落到调用方（函数包装会多一层本文件内部帧）；STATUS 行
# 本身无原生位置，保持纯输出行。行号不能靠 CMAKE_CURRENT_LIST_LINE 伪造——实测
# 宏/函数里该变量取到的是定义处行号，而非调用行号。
#
# ⚠️ 两处宏实参引用陷阱（CI toggles 作业实锤，两次故障同源）：
#   ① 裸 ARGC：if() 里的 ARGC 按变量名解析——宏实参引用只在「宏收到的实参数范围内」
#      替换，AR GC=1 时 `${ARGV1}` 等**保留原文**随后按变量名在外层作用域解析；
#      在外层 function（实参数 14）内调用 aurora_log 时，裸 ARGC 取到 14，
#      单实参调用被误判超限 FATAL。防御必须写 `${ARGC}`。
#   ② ARGV 引用同理：`${ARGV1}` 未替换时按变量名取到**外层 function 的 ARGV1**，
#      消息内容整体错位（曾实锤于 unity 排除日志：每行把后续模式串拼进消息）。
#      故一律不引用 ${ARGV<n>}，只走 ${ARGN}（替换总是发生）。
#
# 用**宏**而非函数：CMAKE_CURRENT_LIST_FILE 在宏内为调用点文件（函数为定义处文件）。
# 变参语义与 message() 逐字一致：多实参无分隔符拼接，单实参含分号原样保留。
# 当前仓库实际最多 6 个实参，上限取 8 作防御。
# ---------------------------------------------------------------------------
macro(aurora_log)
    if (${ARGC} GREATER 8)
        message(FATAL_ERROR "BUILD AURORA: aurora_log accepts at most 8 message arguments")
    endif ()
    set(_aurora_log_args "${ARGN}")
    list(JOIN _aurora_log_args "" _aurora_log_message)
    # STATUS 状态行：`-- BUILD AURORA: <msg>`。
    message(STATUS "BUILD AURORA: ${_aurora_log_message}")
    unset(_aurora_log_args)
    unset(_aurora_log_message)
endmacro()

macro(aurora_warn)
    if (${ARGC} GREATER 8)
        message(FATAL_ERROR "BUILD AURORA: aurora_warn accepts at most 8 message arguments")
    endif ()
    set(_aurora_warn_args "${ARGN}")
    list(JOIN _aurora_warn_args "" _aurora_warn_message)
    message(WARNING "BUILD AURORA: ${_aurora_warn_message}")
    unset(_aurora_warn_args)
    unset(_aurora_warn_message)
endmacro()

macro(aurora_error)
    if (${ARGC} GREATER 8)
        message(FATAL_ERROR "BUILD AURORA: aurora_error accepts at most 8 message arguments")
    endif ()
    set(_aurora_error_args "${ARGN}")
    list(JOIN _aurora_error_args "" _aurora_error_message)
    # 复用 FATAL_ERROR，保证错误中断与退出码不变。
    message(FATAL_ERROR "BUILD AURORA: ${_aurora_error_message}")
    unset(_aurora_error_args)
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
# aurora_option(<NAME> <doc> <auto-default> [REASON <ascii text>])
#   统一开关声明入口：全部 `AURORA_BUILD_*` / `AURORA_BACKEND_*` / `AURORA_ENABLE_*`
#   开关都经它声明，不再裸写 option()。三条语义：
#
#   1. 显式优先。命令行 -D、CMakePresets 的 cacheVariables、手工写进 CMakeCache.txt 的值
#      一律生效，且**每次 configure 都不被自动值覆盖**。
#   2. 未指定时按当前环境重算。自动值写进 cache，同时在一枚 INTERNAL 影子项
#      `_AURORA_AUTO_<NAME>` 里记下「这个值是 aurora_option 算的」。下次 configure：
#        - cache 现值 == 影子值  -> 仍归我们，重算并覆盖（依赖装上 / 卸掉即时反映）；
#        - cache 现值 != 影子值  -> 用户改过，此后恒为显式；
#        - 影子项不存在          -> 视为显式（既有构建目录升级后行为逐字不变）。
#      ⚠️ 已知边界：用户显式传的值恰好等于当时的自动值时，二者不可区分，后续仍会随环境
#      变化自动调整——configure 日志每行都标了来源，取值变化看得见。
#   3. 登记日志。`NAME|取值|来源|原因` 追加进全局属性，由 aurora_option_summary() 在
#      configure 末尾统一打印（开与关都打印）。
#
#   REASON 必须是 ASCII：`check_no_cjk_literals` 扫 cmake/*.cmake 的引号实参。
# ---------------------------------------------------------------------------
function(aurora_option _name _doc _auto)
    cmake_parse_arguments(_aurora_opt "" "REASON" "" ${ARGN})
    # 原因文本里的分号会被 cmake_parse_arguments 的列表语义拆成多余实参（实测：后半句被静默
    # 吞掉，日志只剩前半句）。接回去，宁可日志里多个空格也不丢信息。
    if (_aurora_opt_REASON AND _aurora_opt_UNPARSED_ARGUMENTS)
        list(JOIN _aurora_opt_UNPARSED_ARGUMENTS " " _aurora_opt_extra)
        string(APPEND _aurora_opt_REASON " ${_aurora_opt_extra}")
    endif ()
    set(_shadow "_AURORA_AUTO_${_name}")
    set(_source "auto")
    if (DEFINED CACHE{${_name}})
        if (DEFINED CACHE{${_shadow}} AND "$CACHE{${_name}}" STREQUAL "$CACHE{${_shadow}}")
            set(_source "auto")
        else ()
            set(_source "explicit")
        endif ()
    endif ()

    if (_source STREQUAL "explicit")
        set(_value "$CACHE{${_name}}")
        if (_auto)
            set(_auto_shown "ON")
        else ()
            set(_auto_shown "OFF")
        endif ()
        # 显式时把「自动值本会是什么」一并写出来：否则同一行只看得到当前值，判不清这次配置
        # 到底偏离了环境探测多少。
        if (_aurora_opt_REASON)
            set(_reason "explicit override, auto default would be ${_auto_shown}: ${_aurora_opt_REASON}")
        else ()
            set(_reason "explicit override, auto default would be ${_auto_shown}")
        endif ()
    else ()
        set(_value "${_auto}")
        set(${_name} "${_value}" CACHE BOOL "${_doc}" FORCE)
        set(${_shadow} "${_value}" CACHE INTERNAL
                "Last value aurora_option computed for ${_name}; differs from the cache value once the user overrides it")
        if (NOT _aurora_opt_REASON)
            set(_reason "auto default")
        else ()
            set(_reason "${_aurora_opt_REASON}")
        endif ()
    endif ()

    # 归一为 ON/OFF 再登记：缓存里可能是 1/0/TRUE/FALSE，日志表只印两种形态。
    if (_value)
        set(_shown "ON")
    else ()
        set(_shown "OFF")
    endif ()
    # 登记项以 `;` 拆字段、字段内以 `|` 分列：原因文本里出现这两个字符会被 CMake 列表语义
    # 拆散（实测：原因里的分号把后面半句吞掉，还多出一条幽灵条目），故就地归一。
    string(REPLACE ";" "," _reason "${_reason}")
    string(REPLACE "|" "/" _reason "${_reason}")
    set_property(GLOBAL APPEND PROPERTY AURORA_BUILD_OPTION_LOG
            "${_name}|${_shown}|${_source}|${_reason}")
endfunction()

# aurora_option_is_explicit(<NAME> <out_var>)
#   判断经 aurora_option 声明的开关是否为用户显式取值（true = 显式，false = 自动/未声明）。
#   判据与 aurora_option 内部来源判定同口径：cache 现值与 INTERNAL 影子项相等（或影子项
#   不存在但 cache 项存在）即显式；用于「默认 ON 的开关在特定构建形态下自动退化」类判断
#   （如 clang-tidy 门禁下的 AURORA_UNITY_BUILD），避免 reconfigure 时把自动值误判为用户意图。
#   调用前须已执行该开关的 aurora_option 声明，否则未给 -D 时 cache 项不存在、返回 false。
function(aurora_option_is_explicit _name _out)
    set(_explicit OFF)
    if (DEFINED CACHE{${_name}})
        if (DEFINED CACHE{_AURORA_AUTO_${_name}} AND "$CACHE{${_name}}" STREQUAL "$CACHE{_AURORA_AUTO_${_name}}")
            set(_explicit OFF)
        else ()
            set(_explicit ON)
        endif ()
    endif ()
    set(${_out} "${_explicit}" PARENT_SCOPE)
endfunction()

# aurora_option_summary()
#   在 configure 末尾打印全量开关表（开关名 / 取值 / 来源 / 原因），每行一条 aurora_log。
#   全局属性为空（没有任何开关经 aurora_option 声明）时静默返回。
function(aurora_option_summary)
    get_property(_entries GLOBAL PROPERTY AURORA_BUILD_OPTION_LOG)
    if (NOT _entries)
        return()
    endif ()
    set(_width 0)
    foreach (_entry IN LISTS _entries)
        string(FIND "${_entry}" "|" _bar)
        string(SUBSTRING "${_entry}" 0 ${_bar} _entry_name)
        string(LENGTH "${_entry_name}" _entry_len)
        if (_entry_len GREATER _width)
            set(_width ${_entry_len})
        endif ()
    endforeach ()
    aurora_log("---- build options: value / source / reason ----")
    foreach (_entry IN LISTS _entries)
        string(REPLACE "|" ";" _fields "${_entry}")
        list(GET _fields 0 _entry_name)
        list(GET _fields 1 _entry_value)
        list(GET _fields 2 _entry_source)
        list(GET _fields 3 _entry_reason)
        string(LENGTH "${_entry_name}" _entry_len)
        math(EXPR _pad "${_width} - ${_entry_len}")
        string(REPEAT " " ${_pad} _spaces)
        aurora_log("${_entry_name}${_spaces}  ${_entry_value}  [${_entry_source}] ${_entry_reason}")
    endforeach ()
    aurora_log("---- end of build options ----")
endfunction()

# aurora_probe_program(<out_var> <candidate>...)
#   每次 configure 都重新在 PATH 上找（先清掉上一次的 find_program 缓存条目，否则装上工具后
#   仍读到旧的 NOTFOUND）。命中第一个候选即返回其绝对路径；一个都没有则写空串（不 FATAL）。
function(aurora_probe_program _out)
    set(_found "")
    foreach (_candidate IN LISTS ARGN)
        unset(_aurora_probe_hit CACHE)
        unset(_aurora_probe_hit)
        find_program(_aurora_probe_hit NAMES "${_candidate}")
        if (_aurora_probe_hit)
            set(_found "${_aurora_probe_hit}")
            break()
        endif ()
    endforeach ()
    set(${_out} "${_found}" PARENT_SCOPE)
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
