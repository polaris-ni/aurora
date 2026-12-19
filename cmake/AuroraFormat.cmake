# ============================================================
# AuroraFormat.cmake — clang-format 门禁（按需聚合目标，不进默认构建）
# ------------------------------------------------------------
# 提供两个目标：
#   format-check — 只读校验 first-party 源码是否符合仓库根 .clang-format；
#                  有任何一处不一致即退出码 1（CI 用）。
#   format       — 就地重写（等价于 clang-format -i），供人工整理后 git diff 审阅。
#
# 与 clang-tidy 门禁的分工：
#   lint        — 语义 / 检查项；
#   format-*    — 纯排版。两者互不重叠，也都不进默认构建，避免拖慢日常编译。
#
# ⚠️ 依赖 tools/check/run_clang_format.py。脚本内的 third_party 排除 + 绝对路径调用形态
#    是正确性的一部分，勿在外层自行传文件列表绕过。
# ⚠️ 可执行文件由 aurora_find_clang_format 选出并显式传给脚本（--clang-format），不靠脚本自己
#    在 PATH 上撞运气：本仓 `.clang-format` 用了枚举形态取值（`BinPackParameters: BinPack`），
#    把它当布尔的构建（含 GitHub runner 预装的 clang-format-20/21/22 旧 patch 构建）会
#    `error: invalid boolean` 后整条命令失败——门槛是迁移后的较新 patch 构建，不是主版本号 ≥ 20，
#    实测口径见 cmake/AuroraUtils.cmake 的探针注释；与生成链（AuroraTools 的
#    generate_error_codes）取同一个判据，两处不会落在不同版本上。
# ============================================================

# 默认值按依赖探测取：能解析本仓 `.clang-format` 的可执行（沿用 aurora_find_clang_format 的
# 判据，主版本号 >= 20 不够）+ python 解释器 + runner 脚本三者齐备才默认开；缺任一项即默认关
# 并把缺的那一项写进日志（显式 -D 打开时仍按下方既有分支打警告并跳过目标，不硬失败）。
# 探测只做一次：结果直接落在 `AURORA_CLANG_FORMAT_BIN` / `PYTHON3_EXE` 上，默认值与下方目标
# 共用同一份结论（重复调用会让 `--dump-config` 跑两遍，并把候选被拒日志打两遍）。
# `PYTHON3_EXE` 若已被更早的模块（测试门禁 / lint）探测进 cache 则直接复用，不重复 find_program。
set(_aurora_format_default OFF)
set(_aurora_format_reason "no clang-format on PATH parses the repo .clang-format")
aurora_find_clang_format(AURORA_CLANG_FORMAT_BIN)
if (NOT PYTHON3_EXE)
    aurora_probe_program(PYTHON3_EXE python3 python)
endif ()
if (AURORA_CLANG_FORMAT_BIN AND NOT PYTHON3_EXE)
    set(_aurora_format_reason "clang-format found but no python interpreter on PATH")
elseif (AURORA_CLANG_FORMAT_BIN AND PYTHON3_EXE)
    if (EXISTS "${AURORA_SOURCE_DIR}/tools/check/run_clang_format.py")
        set(_aurora_format_default ON)
        set(_aurora_format_reason "clang-format + python + runner script present")
    else ()
        set(_aurora_format_reason "runner script tools/check/run_clang_format.py missing")
    endif ()
endif ()
aurora_option(AURORA_ENABLE_CLANG_FORMAT "Provide the 'format' / 'format-check' aggregate targets (clang-format)"
        ${_aurora_format_default} REASON "${_aurora_format_reason}")
unset(_aurora_format_default)
unset(_aurora_format_reason)
if (NOT AURORA_ENABLE_CLANG_FORMAT)
    aurora_log("clang-format: disabled (AURORA_ENABLE_CLANG_FORMAT=OFF)")
    return ()
endif ()

if (NOT AURORA_CLANG_FORMAT_BIN)
    aurora_warn("AURORA_ENABLE_CLANG_FORMAT=ON but no clang-format on PATH parses the repo .clang-format "
                "(probed: ${AURORA_CLANG_FORMAT_CANDIDATES}); 'format' targets skipped. "
                "Install a clang-format build that parses this repo .clang-format (apt.llvm.org "
                "llvm-22 snapshot works; CI does it via ./.github/actions/setup-clang-format) or "
                "point AURORA_CLANG_FORMAT_CANDIDATES at one. A >= 20 major version is NOT enough: "
                "the runner-provided 20/21/22 patch builds are rejected.")
    return ()
endif ()
if (NOT PYTHON3_EXE)
    aurora_warn("AURORA_ENABLE_CLANG_FORMAT=ON but no python interpreter found; 'format' targets skipped.")
    return ()
endif ()

set(_format_script "${AURORA_SOURCE_DIR}/tools/check/run_clang_format.py")
if (NOT EXISTS "${_format_script}")
    aurora_warn("clang-format: runner script missing (${_format_script}); 'format' targets skipped.")
    return ()
endif ()

add_custom_target(format-check
        COMMAND ${PYTHON3_EXE} "${_format_script}" --jobs 8 --clang-format "${AURORA_CLANG_FORMAT_BIN}"
        WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
        COMMENT "clang-format: verifying first-party sources against .clang-format (fails on any divergence)")

add_custom_target(format
        COMMAND ${PYTHON3_EXE} "${_format_script}" --fix --jobs 8 --clang-format "${AURORA_CLANG_FORMAT_BIN}"
        WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
        COMMENT "clang-format: rewriting first-party sources in place (review 'git diff' before committing)")

aurora_log("clang-format: 'format' / 'format-check' targets available (${AURORA_CLANG_FORMAT_BIN})")
