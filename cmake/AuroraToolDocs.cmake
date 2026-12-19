# ============================================================
# AuroraToolDocs.cmake — Doxygen 文档站聚合目标（由 AuroraTools.cmake 在原有位置 include）
# ------------------------------------------------------------
# include() 不创建新作用域：父模块的变量、函数与目标在此直接可见；
# 本文件的内容按原顺序整段拆出，include 顺序即原定义顺序。
# ============================================================

# ---- 文档站（Doxygen）：可选 `docs` 目标 ----------------------------------
# 注释规范口径见 codespec/CODING_STANDARDS.md §13.7：Doxyfile 是配置单一来源，
# WARN_AS_ERROR=YES 让「注释写了但 Doxygen 读不出」在 CI 上红灯；标记形态与齐全度下限
# 由 tools/check/check_doc_comments.py 独立守护（两者互补，不重叠）。
# doxygen 属外部工具：不在 PATH 时由使用者显式传入 -DAURORA_DOXYGEN_EXECUTABLE=<路径>，
# 仓库内不写死任何本机路径（CODING_STANDARDS.md §10.5 第 10 条）。
# 产物类开关默认 OFF：本仓开发与 CI 经预设 / 流水线显式打开；下游消费不需要 `docs` 目标。
aurora_option(AURORA_BUILD_DOCS "Provide the 'docs' target that renders the API reference with Doxygen"
        OFF REASON "build product: irrelevant to framework consumers, this repo turns it on via presets/CI")
if (AURORA_BUILD_DOCS)
    set(AURORA_DOXYGEN_EXECUTABLE "" CACHE FILEPATH
            "Path to the doxygen executable (empty = search PATH)")
    if (AURORA_DOXYGEN_EXECUTABLE)
        set(_aurora_doxygen "${AURORA_DOXYGEN_EXECUTABLE}")
    else ()
        find_program(_aurora_doxygen NAMES doxygen doxygen.exe)
    endif ()
    if (_aurora_doxygen AND EXISTS "${AURORA_SOURCE_DIR}/Doxyfile")
        add_custom_target(docs
                COMMAND "${_aurora_doxygen}" -s "${AURORA_SOURCE_DIR}/Doxyfile"
                WORKING_DIRECTORY "${AURORA_SOURCE_DIR}"
                COMMENT "Generate the API doc site (Doxygen; warnings fail, output in build/docs/)"
                EXCLUDE_FROM_ALL
                VERBATIM)
        aurora_log("Doxygen docs: 'docs' target available (${_aurora_doxygen})")
    else ()
        aurora_log("Doxygen docs: 'docs' target skipped (doxygen not found; point at it with -DAURORA_DOXYGEN_EXECUTABLE=<path>)")
    endif ()
endif ()
