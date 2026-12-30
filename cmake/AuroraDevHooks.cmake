# ============================================================
# AuroraDevHooks.cmake — 克隆后首次 configure 自动启用仓库内 git hooks
# ------------------------------------------------------------
# `core.hooksPath` 是本地 git 配置，不会随仓库克隆自动生效；这里在
# `cmake --preset ninja`（任何构建/测试的必经步骤）时检测 `<repo>/.git`
# 与 `.githooks/pre-commit`，若当前未设置 hooksPath 则写入 `.githooks`。
# 已有自定义 hooksPath 时不覆盖，仅提示。
# 钩子内容见 .githooks/pre-commit（提交前刷新 INDEX.json / llms.txt）
# 与 .githooks/pre-push（推送前校验索引新鲜度，兜住 --no-verify）。
# ============================================================

function(aurora_enable_git_hooks)
    if (NOT EXISTS "${AURORA_SOURCE_DIR}/.git")
        return()
    endif ()
    if (NOT EXISTS "${AURORA_SOURCE_DIR}/.githooks/pre-commit")
        return()
    endif ()

    aurora_probe_program(_aurora_git git)
    if (NOT _aurora_git)
        return()
    endif ()

    execute_process(
            COMMAND "${_aurora_git}" config --local --get core.hooksPath
            WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
            RESULT_VARIABLE _aurora_hooks_get_rc
            OUTPUT_VARIABLE _aurora_hooks_path
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    if (_aurora_hooks_get_rc EQUAL 0 AND NOT _aurora_hooks_path STREQUAL "")
        if (NOT _aurora_hooks_path STREQUAL ".githooks")
            aurora_log("Git hooks path is '${_aurora_hooks_path}' (expected .githooks; run: git config core.hooksPath .githooks)")
        endif ()
        return()
    endif ()

    execute_process(
            COMMAND "${_aurora_git}" config --local core.hooksPath .githooks
            WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
            RESULT_VARIABLE _aurora_hooks_set_rc
            OUTPUT_QUIET
            ERROR_QUIET)
    if (_aurora_hooks_set_rc EQUAL 0)
        aurora_log("Enabled repository git hooks: core.hooksPath=.githooks")
    else ()
        aurora_warn("Could not enable repository git hooks; run: git config core.hooksPath .githooks")
    endif ()
endfunction()

aurora_enable_git_hooks()
