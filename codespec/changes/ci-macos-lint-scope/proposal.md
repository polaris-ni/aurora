# CHG-177 macOS 静态检查作业改为平台 TU 定向选集并保留每周全量兜底

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-177 |
| 提出日期 | 2026-12-20 |
| 当前状态 | 已提议 |
| 关联需求 | 无 |
| 影响面 | 只动 CI 编排与其文档：`ci-matrix.yml` 的 `macos-lint` 矩阵两遍（debug-off / debug-on）从「全量编译库 lint」改为「按平台 token 定向选集 + `--changed-only` 只扫平台相关 TU」，保留 `schedule` 事件的全量兜底；不改公共 API、`aurora_api.json`、构建开关取值语义与 CMake 装配。两遍的 configure 能力串、超时、矩阵拆法、findings 上传口径全部保留 |

## 动机

`macos-lint` 矩阵两遍（debug-off / debug-on）此前刻意从旧的 token 定向选集改为全量编译库两遍，理由是旧口径（实测命中 79 文件 / 48 平台 TU）会漏掉公共 TU 在 macOS 宏极性下才展开的分支。全量口径在 4 vCPU 的 macOS runner 上实测单遍 867 TU、需 100–110 分钟，而 lint 步超时上限是 75 分钟——2026-12-19 的 master 全量 run（#50514645345）两遍均在第 75 分钟被取消，分别停在 531/867 与 611/867 TU；重试白名单自动重跑一次仍同样超时，整轮 CI 因此无法收口。日志证据表明这是墙钟不足而非代码缺陷：已处理 TU 全部 `exit 0`、零 finding、零 `clang-diagnostic-error`，两份 `lint-findings.json` 均未生成。

Windows 平台子作业长期用「`git grep` 平台 token 定向选集 + `--changed-only` 只扫平台相关 TU + 每周定时全量兜底」的形态，已验证可在不牺牲最终覆盖面的前提下把日常墙钟压到分钟级；平台 TU 在两平台编译库里才能展开的宏分支，由每周全量遍补回。本批把 `macos-lint` 对齐到同一形态：日常只扫 macOS 平台相关 TU（墙钟降至分钟级，CI 能稳定收口），共享代码在 macOS 极性下的分支由 `schedule` 全量兜底覆盖。这是覆盖面编排的取舍——把「每次都全量」换成「每次定向 + 每周全量」，不是删掉覆盖。

## 变更内容

1. **`ci-matrix.yml` 的 `macos-lint` 作业**：在 configure 与 `lint-prereq` 之后、`lint` 之前插入定向选集步——用 `git -c core.quotepath=off grep -lE <macOS 平台 token 集> -- src tools tests examples include` 现场生成文件清单，交 `select_lint_tus.py --changed-only --shards 1` 保留其中「本身即 TU」的那些（沿用 `lint-windows` 与 `fast-tidy` 的同款选集链路，不落硬编码文件表）。token 集覆盖 `AURORA_PLATFORM_MACOS` / `AURORA_BACKEND_MACOS` / `__APPLE__` / AppKit 与 Foundation 符号 / `macos_` 命名 / Objective-C 语法标记等 macOS 专属形态。

2. **分析步改为两分支**：`schedule` 事件（含 `ci-weekly.yml` 经 `workflow_call` 触发，被调用工作流保留 `github.event_name == 'schedule'`）走 `cmake --build <dir> --target lint` 全量兜底；其余事件走 `run_clang_tidy.py --tu-list <sel>/tus_0.txt --json-out <dir>/findings.json --jobs "$(sysctl -n hw.ncpu)"`（macOS 用 `sysctl` 取核数，不用 `nproc`）。选集为空时显式报错退出，杜绝「0 待跑被读成干净」。

3. **保留项**：两遍矩阵（debug-off / debug-on）、job 90 分钟与 step 75 分钟超时、configure 能力串（GLFW / wgpu / Profiling / Tracing / mbedTLS / WebView 等）、`lint-prereq` 先物化生成头、findings 逐遍上传（周遍追加分支后缀）。findings 文件名统一为 `findings.json`，与 `lint-windows` / `lint-polarity` 口径一致。

4. **回写**：`BUILD_OPTIONS.md` §4.5 与 `ARCHITECTURE.md` §14.4 / §14.6 中「macOS 改为全量编译库两遍、不再按 token 选集」的记述改为「平台 TU 定向选集 + 每周全量兜底」，`specification/08-tooling.md` §8.2 同步。

## 验收判据

1. 推送触发的 master 全量 CI 中，`macos (clang-tidy, debug-off)` 与 `macos (clang-tidy, debug-on)` 两遍均在 step 75 分钟超时内跑完，`findings.json` 落盘，`unique_findings = 0` 且 `broken_tus = []`；选集非空（selection 日志给出命中 TU 数）。
2. 定向选集命中 TU 数明显少于全量 867（目标量级 60–120 TU），墙钟降至分钟级；两遍 `tidy-findings-macos-*` 工件正常上传。
3. `schedule` 全量兜底路径保留：workflow 中该作业在 `github.event_name == 'schedule'` 时走 `cmake --build <dir> --target lint`，静态可读。
4. 报告型门禁不回归：`check_change_proposals`、`check_codespec_xref`、`check_code_doc_sync`、`check_workflow_yaml`、`check_no_hardcoded_paths`、`check_no_cjk_literals` 全绿。
5. 诚实边界：`schedule` 全量兜底与 macOS 平台 token 在本机（Windows）无法实跑，以 CI 首跑与 workflow 静态结构为证；若首跑定向遍出现漏选导致的红，按覆盖面阶梯补 token，不改回全量。

## 回写落点

- `codespec/BUILD_OPTIONS.md` §4.5（平台子作业一节：macOS 两遍改「定向选集 + 每周全量」，写清与 Windows 同形态、token 选集命中量级、覆盖取舍由每周全量兜底）
- `codespec/ARCHITECTURE.md` §14.4 / §14.6（CI 执行层与门禁矩阵：macOS lint 覆盖面口径从全量两遍改为定向 + 兜底）
- `codespec/specification/08-tooling.md` §8.2（静态分析可见性：macOS 与 Windows 平台探针的选集形态对齐）
- `codespec/changes/ci-macos-lint-scope/proposal.md` 自身状态随批次流转（已提议 → 实施中 → 已归档）
