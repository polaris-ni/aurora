# ============================================================
# AuroraLint.cmake — Clang-Tidy 门禁（按需聚合目标，不进默认构建）
# ------------------------------------------------------------
# 提供三个目标：
#   lint      — 对 compile_commands.json 中全部**非 third_party**翻译单元跑 clang-tidy；
#               结果按 (file, line, check) 去重后统计，存在 warning 及以上即退出码 1。
#   lint-fix  — 同上但附加 --fix，就地应用 fix-it，且**不因告警失败**（便于人工审阅 diff）。
#   lint-generated — 只物化 lint 先决的构建期生成物（i18n 词表头 / Wayland 协议胶水），
#               不跑分析。增量入口（不经 `lint` 目标）必须先建它，否则选集中的 TU 会因
#               缺生成头先撞编译错误、把真实检查全部吞掉。
#
# 分片（AURORA_LINT_SHARD）：runner 侧 `--shard=i/n` 把已排序的 TU 清单切成 n 份、本目标只跑
# 第 i 份。存在的唯一理由是**墙钟**：CI runner 只有 4 vCPU，一遍 498 TU 实测 5172s（86 分钟），
# 而门禁要跑 DEBUG=OFF / ON 两遍——串跑 3 小时量级，分片把两遍 × n 片摊成矩阵作业，
# 总核时不变而墙钟近线性下降。当前 CI 主遍用 6 片（见 `.github/workflows/ci-matrix.yml` 的 lint 矩阵）。
# ⚠️ 分片不减覆盖面，也不改变判据：每片各自 red 即整门 red，
# 缺片等于缺覆盖面——故格式非法/索引越界在 configure 期 FATAL_ERROR，片内选中 0 个 TU 在
# runner 期 exit 2，两层都不允许「跑到了但没活儿」被读成「跑过且干净」。
# 各片 JSON 的 `shard` / `tu_total` 字段自述「本片是全量的哪一份」，聚合时据此核对片数齐没齐。
#
# 为什么不直接用 CMAKE_CXX_CLANG_TIDY 随构建执行：
#   1. 该变量必须在目标定义**之前**设置才生效，与本项目「模块在最后 include」的编排冲突；
#   2. 会让每次编译额外跑一遍 clang-tidy，日常开发构建被拖慢一个数量级；
#   3. 头文件诊断会在每个包含它的 TU 中重复上报，原始条数无法直接作为门禁计数。
# 因此改为独立目标 + tools/check/run_clang_tidy.py（并行 / 去重 / 排除 third_party）。
#
# ⚠️ 依赖 CMAKE_EXPORT_COMPILE_COMMANDS（clang-tidy -p 需要编译数据库）。未显式指定时
#    本模块会自动打开——它只影响生成期产物，不改变任何编译结果。
#
# ⚠️ Emscripten 配置下自动附加 --emscripten：em++ 写的编译库需先重写成 native clang-tidy
#    可消费的形态（wasm 三元组 + sysroot、弃 PCH），否则浏览器专属 TU 一律编译不过、
#    门禁静默报 0 告警。覆盖面的口径差异见 codespec/BUILD_OPTIONS.md §4.5。
#
# ⚠️ 本模块须在 tools 目录可访问时 include（脚本路径基于 AURORA_SOURCE_DIR，与目标无关，
#    故放在最后 include 亦可安全 return() 跳过）。
# ============================================================

# 默认值按依赖探测取：clang-tidy + python 解释器 + runner 脚本三者齐备才默认开；缺任一项即
# 默认关并把缺的那一项写进日志（显式 -D 打开时仍按下方既有分支打警告并跳过目标，不硬失败）。
# 探测只做一次：结果直接落在 `AURORA_CLANG_TIDY_EXE` / `PYTHON3_EXE` 上，默认值与下方目标
# 共用同一份结论（重复调用会重复 find_program 一遍）。探测每次 configure 重算；已有值若仍是
# 可执行文件则保留（显式 -D 指向 PATH 之外的特定构建仍然有效），否则改用本轮探测结果。
set(_aurora_tidy_default OFF)
set(_aurora_tidy_reason "clang-tidy not found on PATH")
aurora_probe_program(_aurora_tidy_probe clang-tidy)
if ((NOT AURORA_CLANG_TIDY_EXE OR NOT EXISTS "${AURORA_CLANG_TIDY_EXE}") AND _aurora_tidy_probe)
    set(AURORA_CLANG_TIDY_EXE "${_aurora_tidy_probe}")
endif ()
if (NOT PYTHON3_EXE)
    aurora_probe_program(PYTHON3_EXE python3 python)
endif ()
if (AURORA_CLANG_TIDY_EXE AND NOT PYTHON3_EXE)
    set(_aurora_tidy_reason "clang-tidy found but no python interpreter on PATH")
elseif (AURORA_CLANG_TIDY_EXE AND PYTHON3_EXE)
    if (EXISTS "${AURORA_SOURCE_DIR}/tools/check/run_clang_tidy.py")
        set(_aurora_tidy_default ON)
        set(_aurora_tidy_reason "clang-tidy + python + runner script present")
    else ()
        set(_aurora_tidy_reason "runner script tools/check/run_clang_tidy.py missing")
    endif ()
endif ()
aurora_option(AURORA_ENABLE_CLANG_TIDY "Provide the 'lint' / 'lint-fix' aggregate targets (clang-tidy)"
        ${_aurora_tidy_default} REASON "${_aurora_tidy_reason}")
unset(_aurora_tidy_default)
unset(_aurora_tidy_reason)
unset(_aurora_tidy_probe)
if (NOT AURORA_ENABLE_CLANG_TIDY)
    aurora_log("Clang-Tidy: disabled (AURORA_ENABLE_CLANG_TIDY=OFF)")
    return ()
endif ()

if (NOT AURORA_CLANG_TIDY_EXE)
    aurora_warn("AURORA_ENABLE_CLANG_TIDY=ON but clang-tidy was not found on PATH; 'lint' target skipped.")
    return ()
endif ()
if (NOT PYTHON3_EXE)
    aurora_warn("AURORA_ENABLE_CLANG_TIDY=ON but no python interpreter found; 'lint' target skipped.")
    return ()
endif ()

set(_lint_script "${AURORA_SOURCE_DIR}/tools/check/run_clang_tidy.py")
if (NOT EXISTS "${_lint_script}")
    aurora_warn("Clang-Tidy: runner script missing (${_lint_script}); 'lint' target skipped.")
    return ()
endif ()

if (NOT CMAKE_EXPORT_COMPILE_COMMANDS)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif ()

# Emscripten 配置下，本目录的编译库由 em++ 驱动写出（三元组/垫片宏/PCH 都在驱动内部注入），
# clang-tidy 不能直接消费：加 --emscripten 让 runner 先把它重写成 native 可跑的形态。
# 这样 `cmake --build build-wasm --target lint` 才真的覆盖浏览器专属 TU 与
# `#ifdef AURORA_BACKEND_WASM` 分支——否则 wasm 侧的 lint 目标会扫到一批编译不过的 TU 而报 0 告警。
set(_lint_args "")
if (EMSCRIPTEN)
    list(APPEND _lint_args --emscripten)
endif ()

# 分片透传：值形如 "0/6"，本目录只跑第 0 片（共 6 片）。CI 矩阵靠它把一遍拆成多个作业；
# 日常本机留空即「一遍跑全量」，与拆分前的行为完全一致。
# ⚠️ 校验放在 configure 期而非脚本里：把 "0/04"、"4/4"、"off" 这类写错的值一路带到 runner，
#    症状是某个作业秒退或整片缺席，而门禁日志看着像绿的——覆盖面塌了没人报。
set(AURORA_LINT_SHARD "" CACHE STRING
        "Shard the 'lint' / 'lint-fix' runs as '<index>/<total>' (empty = lint every TU in one run)")
set(_lint_shard_args "")
if (AURORA_LINT_SHARD)
    # 正则里就禁掉前导零：CMake 的 `if(LESS)` 按十进制比，但 `math()` 会把 "08" 当八进制读而出错，
    # 而 `10#` 这种强制进位前缀 math() 根本不认（实测报 "cannot parse the expression"）。
    # 与其到处设数字陷阱，不如只收规范写法。
    if (NOT AURORA_LINT_SHARD MATCHES "^(0|[1-9][0-9]*)/(0|[1-9][0-9]*)$")
        aurora_error("AURORA_LINT_SHARD must be '<index>/<total>' with plain decimal numbers "
                            "(e.g. 0/6), got '${AURORA_LINT_SHARD}'")
    endif ()
    set(_shard_i "${CMAKE_MATCH_1}")
    set(_shard_n "${CMAKE_MATCH_2}")
    if (_shard_n LESS 1 OR _shard_i GREATER_EQUAL _shard_n)
        aurora_error("AURORA_LINT_SHARD='${AURORA_LINT_SHARD}' is out of range: "
                            "total must be >= 1 and index in [0, total)")
    endif ()
    set(_lint_shard_args --shard "${_shard_i}/${_shard_n}")
    aurora_log("Clang-Tidy: sharded run ${_shard_i}/${_shard_n} (this build dir covers only that slice)")
endif ()

# `lint` 始终把结构化清单写到本目录的 lint-findings.json（tu_count / unique_findings /
# broken_tus / by_check / by_file / findings）。门禁 stdout 只有 top-N 文件表，CI 上据此
# 判因必然漏掉尾数；有了这份 JSON，聚合产物才能作为「按文件 + check 逐条列名」的依据。
# 分片跑法下这份清单只是全量的一片，故另带 shard / tu_total 两个自述字段（见文件头）。
# ⚠️ `USES_TERMINAL` + python `-u` 是给 CI 日志看的：Ninja 默认把自定义命令的 stdout 缓冲到
#    命令结束才吐，而 lint 一跑就是几十分钟——作业一旦被 timeout 取消，整段缓冲连「跑到哪了」
#    一起丢，日志只剩一行 COMMENT，判不清是卡住、变慢还是没启动。`USES_TERMINAL` 在 Ninja 下
#    把命令放进 console pool（输出直通父进程），`-u` 再关掉 Python 自身的块缓冲；脚本内每行
#    进度也显式 flush。代价只是该目标不能与其他 Ninja 任务并行——它内部本就自己开线程池，
#    且 CI 都是单独 `--target lint`，不受影响。
add_custom_target(lint
        COMMAND ${PYTHON3_EXE} -u "${_lint_script}" --build-dir "${CMAKE_BINARY_DIR}" ${_lint_args} ${_lint_shard_args}
                --json-out "${CMAKE_BINARY_DIR}/lint-findings.json"
        WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
        USES_TERMINAL
        COMMENT "Clang-Tidy: linting non-third_party TUs (deduplicated; fails on any finding)")

add_custom_target(lint-fix
        COMMAND ${PYTHON3_EXE} -u "${_lint_script}" --build-dir "${CMAKE_BINARY_DIR}" ${_lint_args} ${_lint_shard_args} --fix
        WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
        USES_TERMINAL
        COMMENT "Clang-Tidy: applying fix-its in place (review the diff before committing)")

# ⚠️ 构建期生成物是 lint 的先决：lint 不经编译链，直接对源文件跑 clang-tidy。凡是 `#include`
#    生成头的翻译单元（wayland 协议头、i18n 词表生成头即两例），在「只配不编」的构建目录里那枚
#    头尚不存在，tidy 会先撞上一条 clang-diagnostic-error 而把真实检查全部吞掉。
#    先决产物收敛成一枚聚合目标 `lint-prereq`：本机跑 `lint` / `lint-fix` 由依赖自动带上，CI 各
#    lint 腿（含不经 `lint` 目标的增量腿，它直接调 run_clang_tidy.py）显式 `--target lint-prereq`
#    一次即可——口径只在一处定义，新增生成物不必回头改工作流。清单来源：wayland 侧按目标存在性
#    认领，i18n 侧由 cmake/AuroraI18n.cmake 在全局属性上登记。
get_property(_lint_generated_prereqs GLOBAL PROPERTY AURORA_I18N_LINT_PREREQ_TARGETS)
add_custom_target(lint-prereq
        COMMENT "Building generated sources that lint reads directly")
foreach(_lint_prereq IN LISTS _lint_generated_prereqs)
    if (TARGET "${_lint_prereq}")
        add_dependencies(lint-prereq "${_lint_prereq}")
        aurora_log("Clang-Tidy: '${_lint_prereq}' attached as a lint prerequisite (generated sources)")
    endif ()
endforeach ()
if (TARGET wayland-gen)
    add_dependencies(lint-prereq wayland-gen)
    aurora_log("Clang-Tidy: 'wayland-gen' attached as a lint prerequisite (generated sources)")
endif ()
add_dependencies(lint lint-prereq)
add_dependencies(lint-fix lint-prereq)

# 增量入口（CI 增量 lint 作业、本地手跑选定 TU）不经 `lint` 目标，上面的 add_dependencies
# 帮不上忙：run_clang_tidy.py 直接吃 TU 清单，生成头没就位就先撞一条 clang-diagnostic-error
# 把真实检查全部吞掉（实测：i18n 批首次推送时 demo_i18n.cpp 在增量作业里正是这么红的）。
# 把同一份生成物先决收成可单独构建的聚合目标，「先生成再分析」从此只有一个入口；新增一类
# 构建期生成物时只需登记进 AURORA_I18N_LINT_PREREQ_TARGETS，本目标与 CI 步骤自动跟随。
add_custom_target(lint-generated)
foreach(_lint_prereq IN LISTS _lint_generated_prereqs)
    if (TARGET "${_lint_prereq}")
        add_dependencies(lint-generated "${_lint_prereq}")
    endif ()
endforeach ()
if (TARGET wayland-gen)
    add_dependencies(lint-generated wayland-gen)
endif ()
aurora_log("Clang-Tidy: 'lint-generated' aggregate target available (materialize before analysing a TU subset)")

aurora_log("Clang-Tidy: 'lint' / 'lint-fix' targets available (${AURORA_CLANG_TIDY_EXE})")
