# CHG-176 CI 三车道重构：全量矩阵可复用化、分支快车道与 dev-* 周遍

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-176 |
| 提出日期 | 2026-12-19 |
| 当前状态 | 实施中 |
| 关联需求 | 无 |
| 影响面 | 只动 CI 编排与其文档，不涉及公共 API、`aurora_api.json`、构建开关取值语义与 CMake 装配。① 把 `.github/workflows/ci.yml` 的全量矩阵抽取为可复用工作流 `.github/workflows/ci-matrix.yml`（`workflow_call`，输入 `mode: full\|fast` 与 `ref`），full 模式覆盖面对现状逐条保留（唯一增强：周遍与手动也获得 `tsan` 与 `asan-graphics`，见变更内容）；② 三个入口工作流分流触发：`ci-full.yml`（任意目标分支的 PR、push master、手动）、`ci-fast.yml`（push 非 master、非 master 手动）、`ci-weekly.yml`（每周定时枚举 `dev-*` 分支，逐分支调 full，并含 master 一次）；③ 新增分支快车道（6 腿：三平台快速测试 + 增量 lint，镜像全量腿的旗标、缓存 key 与 `max-size`；实测后从初版 8 腿裁出 `fast-windows-d3d11` 与 `fast-wasm`）；④ 新增 `ci-retry.yml`（`workflow_run` 按工作流名监听 full 失败，白名单腿自动重跑一次）与周遍失败 issue 通报；⑤ 删除 push/PR 查重 `gate` 作业（不再有全量双跑；open PR 分支 push 的 fast 仍并行，见取舍）。回写 `codespec/ARCHITECTURE.md` §14.4 / §14.6、`codespec/BUILD_OPTIONS.md` §4.5、`codespec/specification/08-tooling.md` §8.2 及其中旧 `ci.yml` / `gate` / 作业编号指针；旧 `.github/workflows/ci.yml` 已删除。外围工作流（codeql / sca / fuzz / release / nightly-bench / e2e-probe）不在本次范围。 |

## 动机

现状 `ci.yml` 是单文件 2500+ 行、17 个 job 键（15 组功能作业 + `gate` + 收尾 `housekeeping`），每个重作业挂一串事件 `if:`（PR/master 推送/周遍/手动才跑全量 lint 与 sanitizers，分支推送走增量）。前序 CI 收敛与编译时间专项（见 `codespec/changes/ci-duplicate-leg-prune/proposal.md` 与 `codespec/changes/ci-compile-time-budget/proposal.md` 的验收记录）已把全量矩阵压到整轮约 45–60 min，并钉住一批不可翻案的实测结论：MSVC 走 VS 生成器挂不上启动器、Ninja Multi-Config + sccache 对 PCH 占比高的 MSVC 腿负收益（已回退），clang-cl 关 PCH 后整腿可缓存（热跑约 3 min），sccache 仅 `windows-d3d11-glfw` 腿正收益，macOS ccache 需显式 `max-size` 与 `-Xclang -fno-pch-timestamp` 才能高命中，unity 已铺到 Windows 各腿但后端腿因头宏泄漏仍逐 TU 编译。本提案不重复这些优化，只解决三个结构性问题：

1. **分支推送与 PR 跑同一套重矩阵，日常迭代被全量墙钟绑架。** 现状非 master 分支推送虽走增量 lint，但仍展开 core 7 腿 + backends 2 腿 + toggles + tls + asan + coverage + wasm + install-consumer 等十余个作业（仅 PR-only 腿与全量 lint 缺席）。开发者每次 push 都要等约 45–60 min 的全量级反馈，而其中 sanitizers / coverage / 全量 tidy / 多编译器盲区对「本次改动是否编译通过、测试是否绿」的即时判断并非必需。需要一条明显更轻、三平台都有测试保障的快车道，把全量重腿留给合并门禁。

2. **全量矩阵只定义在单一事件耦合的文件里，周遍无法复用到开发分支。** GitHub `schedule` 只从默认分支的工作流文件触发，现状周遍因此只跑默认分支自身；`dev-*` 长期分支在开出 PR 之前没有全量兜底，「分支落后 master 后的组合漂移」「某 TU 长期没被任何 PR 的增量 lint 选中」这类系统性缺口要等到 PR 才暴露。需要把全量矩阵抽成可复用工作流，让 PR、master 推送、周遍共用同一份定义，周遍按分支枚举调用。

3. **全必需 + macOS 排队/flaky 缺乏自动收口。** 目标口径是 PR 全量矩阵所有 job 必需绿才能合并，但 macOS runner 容量小（账户级并发上限 5）、排队与基础设施抖动会直接把开发卡住，现状只能人工 rerun。需要步骤级重试吸收网络抖动 + job 级白名单自动重跑一次，且不让真编译/测试错误被重试掩盖。

触发去重的 `gate` 作业（push 与 PR 同 SHA 双跑查重）在新分流下失去存在理由：不再有全量双跑——push 非 master 只展开快车道，PR 事件展开全量；open PR 分支的 push 仍会跑快车道（早信号，属有意并行，成本见取舍）。唯一保留的查重是快车道 macOS 腿（同 SHA 已有 open PR 时跳过，避免与全量 macos 作业双重排队；该查询需 `pull-requests: read`，API 失败 fail-open 照跑）。

## 变更内容

### 可复用全量矩阵与入口分流

- 新增 `.github/workflows/ci-matrix.yml`（`workflow_call`，输入 `mode`: `full` | `fast`，非法值由 legs 作业直接失败；输入 `ref` 缺省取调用方 `github.sha`，checkout 用 `ref: ${{ inputs.ref || github.sha }}`；调用方传入 `ref`（周遍按分支调用）时，工件名与 tidy 结果缓存键追加由 `ref` 归一出的分支 suffix，避免同一 run 内多分支重名或串缓存）。内置一个 legs 准备作业，按 `mode` 输出**静态枚举**的腿清单 JSON（full 与 fast 清单各自写死在文件里，不由事件动态推导），下游矩阵消费该 JSON。full 清单腿名集合恒定。
- **公共环境与权限迁移**：现状 `ci.yml:185-248` 的顶层 `env:` 整体迁入 `ci-matrix.yml`：`AURORA_PINNED_DEFAULTS`、`SCCACHE_GHA_ENABLED`、`LINT_CAPABILITY_FLAGS`、`LINT_CAPABILITY_FLAGS_WASM`、`NET_CAPABILITY_FLAGS_LINUX` / `_WINDOWS` / `_MACOS` / `_WASM`；腿内专属 env（如 `PYTHONUTF8: 1`）随腿迁移。工作流默认 `permissions: contents: read`，额外权限按入口/作业显式声明（`ci-full` 与 `ci-weekly` 的矩阵调用 job 需显式授予 `actions: write`，`housekeeping` 才能清理缓存——可复用工作流不能提权；`ci-fast` 的 `mac-dedup` 需 `pull-requests: read`，其 `fast` 调用 job 同样需 `actions: write`；`ci-weekly` 的 `report` job 需 `issues: write`、`actions: read`；`ci-retry` 需 `actions: write`、`contents: read`）。
- 全量模式（`mode: full`）的腿集合：core 7 腿（`linux-gcc-release`/`linux-gcc-debug`/`linux-clang-release`/`windows-msvc`/`windows-msvc-debug`/`windows-mingw`/`windows-llvm`）、backends 2 腿（`linux-x11-wayland-glfw`/`windows-d3d11-glfw`）、macos 作业组六作业（`macos (clang, unified)` / `macos (clang, asan)` / `macos (clang, coverage)` / `macos (clang, tsan)` / `macos (clang-tidy, debug-off)` / `macos (clang-tidy, debug-on)`；unified 覆盖默认装配+能力全开+AppKit/GLFW/WGPU+SecureTransport×OpenSSL 共存+全量 ctest+探针+demos-smoke，另五腿分别承载 ASan+UBSan、LLVM coverage、TSan 定点与全量 tidy 两遍）、toggles 四阶段、tls-providers Windows 腿、asan、asan-graphics、tsan、coverage、wasm 两遍、install-consumer、lint 主遍 6 片 + lint-polarity + lint-aux（wasm 全量）+ lint-windows、housekeeping（`timing report + cache prune` 单一合并作业）。各腿 configure 旗标、E2E 期望集、缓存 key 家族与 `max-size`、unity 腿清单、demos 三态一律不改。
- **full 模式下条件腿的口径**（消除旧 `event_name` 条件在新入口下的歧义）：
  - `tsan`、`asan-graphics`：full 模式无条件运行（PR、push master、周遍、手动都跑）——较现状「仅 PR 与 master push」在周遍与手动上是覆盖面增强，周遍 `dev-*` 因此也获得这两条插桩腿，符合「周遍跑 master 的全面矩阵」。
  - macos 作业组六作业：full 模式全部无条件执行（unified / ASan / coverage / TSan / lint 两遍各自独立作业，可并行与单独重跑）。
  - `lint` 主遍 6 片：full 模式恒全量 TU；`lint-aux`：full 模式只跑 wasm 全量分支（增量分支由 fast-tidy 承担）。
  - `lint-polarity`、`lint-windows`：保留既有范围口径——`schedule`（周遍条目）走全量 `lint` 目标；`pull_request` / `push` master / `workflow_dispatch` 保持 token 定向选集。
  - `housekeeping`：full 与 fast 两种模式都跑，`needs` 各自模式的腿、`if: always() && !cancelled()`，清理步由 `--keep 1` 改为 `--keep 2`（多留一代，降低与并发 full run 的 prune 竞态）。
- 三个入口：
  - `ci-full.yml`：`pull_request`（**不设 branches 过滤**，任意目标分支的 PR 都跑全量——对应「创建 PR 时跑最全面矩阵」；默认分支确为 master）、`push`（branches `[master]`）、`workflow_dispatch`（任意 ref 的手动全量入口）。调用方 job 名固定 `full`。并发组：PR 用 `full-pr-<PR号>`、`cancel-in-progress: true`；push master 用 `full-master`、`false`（每个 master 提交留完整判定）；手动用 `full-manual-<ref>`、`false`。
  - `ci-fast.yml`：`push`（`branches-ignore: [master]`）与 `workflow_dispatch`；dispatch 的 job 加 `if: github.ref != 'refs/heads/master'`（`branches-ignore` 只约束 push，避免 master 上手动误跑快车道）。调用方 job 名固定 `fast`。并发组 `fast-<ref>`、`cancel-in-progress: true`。
  - `ci-weekly.yml`：`schedule`（cron `0 18 * * 5` UTC，即北京时间周六 02:00，替代现状周一 03:17 UTC）与 `workflow_dispatch`，见下节。调用方 job 名固定 `weekly`。
- 删除 `gate` 查重作业及其 `needs.gate.outputs.dup` 判据；下游作业不再用事件 `if:` 决定是否运行——跑什么由 `mode` 决定、何时跑由入口决定（lint 范围选择除外）。
- **必需检查名带调用方前缀**：经 `uses:` 调用可复用工作流时，check 名形如 `full / core (linux-gcc-release)`（以首轮真实 PR 实测为准），调用方 job 名 `full` 固定、改名等同破坏分支保护；`fast` / `weekly` 各自前缀与 PR 检查名不混。

### 分支快车道（三平台快速测试，镜像全量腿共享缓存）

快车道 6 腿（初版 8 腿，实测后裁出 `fast-windows-d3d11` 与 `fast-wasm`），每腿**镜像一条全量腿的 configure 旗标、缓存 key 家族与 `max-size`**，差异只在测试选择与是否跑重阶段。镜像同腿意味着分支推送暖的缓存被 PR 全量直接命中（ccache key 本就按腿名分桶、与事件无关），无需跨腿合桶——前序专项已评估通用跨腿共享仅对 Linux gcc Release 族有意义、收益与维护负担相抵，本提案不做合桶，只靠「镜像同腿」达成快/全量复用。

| 快车道腿 | 镜像的全量腿 | 测试面 | 缓存 key 家族 / max-size |
|:---|:---|:---|:---|
| fast-linux-gcc | core(`linux-gcc-release`) | 全量 ctest（含全部 check_* 门禁）+ format-check + AUTO 极性断言；demos 改 smoke（smoke 是 demos 子集，缓存共享成立） | `core-linux-gcc-release` / 2G |
| fast-linux-backends | backends(`linux-x11-wayland-glfw`) | 全量 ctest + xvfb E2E（期望 `x11,glfw`） | `backends-linux-x11-wayland-glfw` / 2G |
| fast-windows-mingw | core(`windows-mingw`) | MinGW + ccache + unity（Release），全量 ctest + E2E（期望集空：与全量 Release 腿同镜像；`win32` 读回需 `AURORA_ENABLE_DEBUG`，由 Debug 型 `fast-windows-clang-cl` / 全量 `windows-msvc-debug` 承担） | `core-windows-mingw` / 2G |
| fast-windows-clang-cl | core(`windows-llvm`) | clang-cl Debug、PCH 关、ccache，全量 ctest + E2E（期望 `win32`） | `core-windows-llvm` / 2G |
| fast-macos | `macos (clang, unified)` 作业的 unified 阶段 | 默认装配+能力全开+AppKit/GLFW/WGPU，全量 ctest + 探针 + demos-smoke；不跑②③④⑤重阶段；同 SHA 已有 open PR 则本腿跳过（需 `pull-requests: read`，API 查询失败照跑，fail-open） | `macos-unified` / 4G（configure 同传 `AURORA_CCACHE_MAX_SIZE=4G`） |
| fast-tidy | lint-aux 增量分支 | native DEBUG=OFF/ON + wasm 三套编译库，`--changed-only`：只扫改动集里「本身即 TU」的文件，**不展开 include 闭包**；改公共头 → `idle` 留痕，闭包与间接宏覆盖留给 PR/master/周遍全量 tidy（实测约 2.5 min） | `.tidy-cache-*` 结果缓存家族 |

- 增量 lint 的覆盖语义沿用现有分支增量契约（`codespec/BUILD_OPTIONS.md` §4.5、`tools/check/select_lint_tus.py:17-20`；原 `ci.yml` 增量分支已迁入 `fast-tidy`）：`--changed-only` 不展开 include 闭包，只扫改动集中本身是 TU 的文件；头文件或全局配置改动在增量口径下记 `idle: true` 留痕，由 PR/master/周遍的全量 tidy 兜底。快车道不改变这一语义（闭包模式 CI 未使用，不引入）。
- 快车道**不覆盖**的面（全量车道兜底，分支快车道不要求 100% 覆盖的显式取舍）：MSVC VS 生成器两腿（无缓存、冷建约 40/15 min）、`backends (windows-d3d11-glfw)` 真后端腿、wasm 两遍（默认单线程 + pthreads）、`linux-gcc-debug`/`linux-clang-release` 编译器盲区腿、toggles、tls-providers、asan/asan-graphics/tsan/coverage、install-consumer、全量 lint（主遍 6 片 / polarity / windows / macos-lint 两遍）、demos 全量。原 `fast-windows-d3d11` 与 `fast-wasm` 两腿在热缓存实测中仍耗时 35.6 / 11.1 min 且缓存命中率低，已裁出快车道，由 full 车道兜底。
- fast 模式同样包含 `housekeeping`：快车道各腿保留/补齐 `build-timing-*` 工件上传，收尾 job 汇总墙钟并做 `--keep 2` 清理；否则落地顺序依赖的「用 timing-report 采集快车道墙钟与命中率」不成立。
- WGPU 进快车道（Linux 腿无 adapter 只验编译、Windows/macOS 腿真像素），靠既有 `cargo-wgpu-*` 缓存压冷构建；实测热缓存下 `fast-linux-backends` 0.5–1.0 min、`fast-macos` 1.4 min，予以保留。`fast-windows-d3d11`（冷建 27–43 min）与 `fast-wasm` 已按实测裁出快车道。
- 所有 setup/网络步（apt/brew/cargo fetch/emsdk/vcpkg）包步骤级重试（3 次退避），吸收基础设施抖动。
- 快车道墙钟目标：热缓存 ≤15 min（待一周实测校准）；冷构建不设硬线。

### 每周 dev-* 全量与失败通报

- `ci-weekly.yml` 落在 master（schedule 只从默认分支文件触发）。枚举作业：`git ls-remote --heads origin 'refs/heads/dev-*'` 取 SHA → `git fetch --depth=1 origin '+refs/heads/dev-*:refs/remotes/origin/dev-*'` → `git for-each-ref --sort=-committerdate --format='%(refname:short)' refs/remotes/origin/dev-*`（剥 `origin/` 前缀）；或 `gh api` 取各分支 commit 日期。**不得直接用 `git ls-remote --sort=-committerdate` 排远端**：远端无对象时实测报 `fatal: missing object <sha>`。按最后提交时间倒序、**上限 5 个**（可配置），输出 JSON 矩阵（master 恒在首位，随后为 `dev-*`）。
- 分支矩阵作业：`strategy.max-parallel: 1`、`fail-fast: false`（一个分支红不取消剩余分支），逐项调 `ci-matrix(mode=full, ref=<branch>)`。串行保证任一时刻只占一份全量矩阵的并发，日常 PR 不被周遍饿死。周遍顶层并发组 `weekly`、`cancel-in-progress: false`，与 PR / 快车道各自并发组互不打断。
- **master 每周全量是刻意冗余**：master 推送时已有 full；周遍再跑一次 master 的判据是抓 runner 镜像 / brew / apt / 依赖源漂移（代码未变也可能环境漂移），不是覆盖代码改动。
- 失败可见化：周遍某分支 `conclusion == failure || timed_out` → 开/更新对应 issue（标题 `[weekly-ci] <branch> 全量矩阵失败`，正文列失败 job + run 链接 + 首条错误摘要，标签 `weekly-ci`，标签缺失时先 `gh label create --force`）；下一周该分支绿则自动关闭；分支已删除时关闭并注明；`cancelled` 不通报。权限：`contents: read`、`issues: write`、`actions: read`。

### 全必需 + 自动重试

- 分支保护必需检查 = full 模式全部 check 名（`full / …` 前缀，静态枚举、名稳定）；快车道 job 不进必需（push 事件与 PR check 列表无关）。
- 步骤级重试见上。job 级：新增 `ci-retry.yml`，`workflow_run`（types: completed）**按工作流 `name` = `CI Full`** 监听（不是按文件名——`ci-full.yml` 的 `name:` 与 `ci-retry.yml` 的 `workflows:` 必须写同一常量，改名即静默失效，两处同步并纳入验收）。条件 = `conclusion == failure` **且** `github.event.workflow_run.run_attempt == 1` **且** 失败 job 名（剥去 `full / ` 前缀后）⊆ flaky 白名单（初期为 macos 作业组六腿与含网络安装步的腿）→ `gh run rerun <id> --failed`。失败 job 列表为空或含未知腿 → 不重跑。`run_attempt` 守卫杜绝循环；白名单外失败（真编译/测试错误）不重试、直接红。
- **重试范围与安全**：只覆盖 `ci-full`；`ci-weekly` 失败走 issue 通报、`ci-fast` 失败由开发者重推或手动 rerun。`workflow_run` 拿得到写权限 token，看门狗只经 API 读 run/job 元数据并调 rerun，不 checkout、不执行任何 PR 代码；fork PR 触发同样只走元数据路径。权限：`actions: write`、`contents: read`。
- 已知 flaky 测试可另加 ctest `--repeat until-pass:2` 白名单，默认不开——仓库纪律是确定性测试，重试只兜基础设施，不兜代码竞态（TSan 腿的存在意义就是抓它们）。

## 验收判据

1. **全量覆盖面不削弱（含一处有意增强）**：`mode: full` 展开的 job/腿集合与改前 `ci.yml` 全量事件逐条对账：core 7 腿、backends 2 腿、macos 六作业（full 下无条件）、toggles 四阶段、tls Windows 腿、asan、asan-graphics、tsan、coverage、wasm 两遍、install-consumer、lint 主遍 6 片、lint-polarity、lint-aux（wasm 全量）、lint-windows、housekeeping；各腿 configure 旗标与 E2E 期望集不变（以 `codespec/specification/08-tooling.md` §8.2 期望集表为准）；ctest 注册用例数以 core(`linux-gcc-release`) 为参照不变。**有意增强**：tsan 与 asan-graphics 在 full 模式所有入口（含周遍、手动）运行；lint-polarity / lint-windows 在 schedule（周遍）下走全量 `lint`、其余 full 入口保持定向选集。
2. **触发分流**：push 非 master 只展开 fast 清单（6 腿）；任意目标分支的 PR 与 push master 只展开 full 清单；`ci-matrix.yml` 中 `gate` 作业零残留；旧 `ci.yml` 已删除（master 当前未设分支保护，后续真实 PR 实跑后再登记 `full / …` 必需检查）；`ci-fast` 的 dispatch 在 master 上为空操作。open PR 分支 push 时 fast 6 腿（mac 腿命中查重时跳过）与 PR full 并行属预期，成本按取舍记录。
3. **检查名与必需**：真实 PR 的 check 名形态符合 `full / <job>`（实测后逐一登记 required，缺一不可），调用方 job 名固定 `full`。
4. **缓存共享与 fast 观测**：每条快车道腿与对应全量腿的 ccache/sccache key 家族与 `max-size` 相同；连续「分支 push → 开 PR」运行中，镜像腿命中率不低于同腿历史热跑水平（以 `ccache --show-stats` / `sccache --show-stats` 读数为准）；fast 模式的 `housekeeping` 产出包含快车道腿的 timing 汇总，prune 为 `--keep 2`。
5. **周遍**：schedule 触发后按 commit 时间排序得到 master + ≤5 个 `dev-*` 分支（不使用远端 `ls-remote --sort`）；`max-parallel: 1`、`fail-fast: false`；任一分支红/超时开或更新 `weekly-ci` issue，绿后自动关闭，`cancelled` 不通报；标签不存在时自动创建；分支删除时关闭对应 issue。
6. **重试**：构造一次白名单腿失败，watchdog 恰好重跑一次（`run_attempt` 升到 2）；非白名单失败、失败列表为空不重跑；不产生循环；看门狗无 checkout / 执行 PR 代码步骤。
7. **门禁**：`check_workflow_yaml`、`check_change_proposals`、`check_codespec_xref`、`check_code_doc_sync`、`check_no_hardcoded_paths` 全绿；新增各工作流经 `yaml.safe_load` 解析通过。
8. **文档回写**：下列回写落点全部更新，无旧 `ci.yml` / `gate` / 旧 cron / 旧作业编号残留（历史提案里的旧腿名属历史记录，不计）。

## 回写落点

- `codespec/ARCHITECTURE.md`：§14.4 CI 编排段（三车道、可复用工作流、触发分流、检查名前缀、周遍枚举与 issue 通报、自动重试、缓存共享）；§14.6 CI 静态检查编排行（载体 job 名与「全量出口不得削弱」契约：PR / master / 周遍 / 手动四类事件仍走全量 lint 矩阵与全量测试，分支推送走增量——契约不变，只换载体与口径说明）。同文件既有 `ci.yml` 指针同步：502 / 651–653 / 668 / 686（「不改动 ci.yml 全量矩阵」等表述）、725（作业 8 / 8w / 8p / 8win / 8mac 编号与门禁载体）。
- `codespec/BUILD_OPTIONS.md`：§4.5（`gate` 查重描述、cron `周一 03:17 UTC` → `0 18 * * 5` UTC、分支增量口径明确为 `--changed-only`、快车道承载 job）；83（tls-providers / WGPU 作业指针核对）；589 / 601（lint 家族载体名与全量/增量边界）。
- `codespec/specification/08-tooling.md`：§8.2 期望集表（`作业（ci.yml）` 表头与逐腿车道归属 full / fast；E2E 期望集逐腿不变）；1190–1191（`check_workflow_yaml` 描述中的 `ci.yml` 指向与 `sca`「不改 ci.yml 全量矩阵」表述）。
- `codespec/specification/06-app-platform.md`：仅核对 1238 / 1378 的「统一 macos 作业」表述，job 名保持 `macos` 则无需改动。
- `codespec/changes/ci-lanes/proposal.md`：状态流转与验收记录。

## 兼容性与迁移

- 公共 API、`aurora_api.json`、构建开关默认值、`CMakePresets.json` 均无差异；本地构建与 `add_subdirectory` 消费方不受影响。
- 变更记录按 AGENTS.md 硬规则 5 记入仓库根 `CHANGELOG.md`。
- 分支保护必需检查清单需整体换名（旧裸 job 名 → `full / <job>` 形态）；master 当前未设分支保护，无切换窗口空窗风险，旧 `ci.yml` 已直接删除，待首次真实 PR 核对 `full / <job>` 后再登记必需项。
- 入口调用方 job 名（`full` / `fast` / `weekly`）与 `ci-full.yml` 的工作流 `name` 是跨文件契约（分支保护 / `ci-retry.yml` 的 `workflow_run`），改名即破坏，需在文件头注释与文档写死。
- 缓存 key 家族不变（快车道镜像腿复用既有桶），prune 由 `--keep 1` 改 `--keep 2`（多留一代，配额水位需观测）；无其他缓存状态迁移。
- 旧 `ci.yml` 删除后，仓库内所有对 `.github/workflows/ci.yml` 的文档与工具注释引用按回写落点同步。

## 风险与取舍

- **open PR 分支 push 的 fast + full 并行**：旧 `gate` 会整轮跳过 push 重作业；新设计保留快车道（除 mac 腿）以换分钟级早信号，代价是同一 SHA 上 6 条 fast 腿（mac 腿命中查重时 5 条）与 PR full 的镜像腿重复跑（同配置、同测试、同缓存桶），并在账户并发 20 内与 full 抢槽位、多存 ccache 代际。若实测发现拖慢 full 排队，回退旋钮是：同 SHA 有 open PR 时整条 fast 跳过（回到旧 gate 语义）或只保留轻量腿；当前以早信号优先，成本由 timing-report 量化。
- **快车道墙钟与「不是 mini-full」**：6 腿里 5 条跑全量 ctest（仅 fast-tidy 不跑 ctest），按「先理论最大值、再实测裁剪」是有意选择；墙钟目标热缓存 ≤15 min，首轮实测后已裁掉 `fast-windows-d3d11`（35.6 min）与 `fast-wasm`（11.1 min），当前其余腿热缓存墙钟约 0.3–1.7 min，继续观察 WGPU 冷/热波动。
- **macOS 排队**：mac fast 腿与全量 macos 作业同 SHA 查重跳过；周遍 `max-parallel: 1` + 周末凌晨错峰。macOS 账户级并发上限 5 是硬约束，三车道叠加时仍以全量 PR 优先；full 的 macos 作业组拆成 6 个独立作业后峰值会超出 5 并发位，由排队与失败白名单重试兜底（full 不常跑，墙钟与失败归因优先于并发位）。
- **runner 硬件方差**：前序专项实测同腿墙钟可差数倍（10 ↔ 59 min），故墙钟只看「同轮相对基线」与逐腿可复现改动，沿用 timing-report 观测口径，不设硬红门禁。
- **可复用工作流与必需检查名**：full 清单静态枚举保名稳定；实际检查名带调用方前缀 `full / …`，以一次真实 PR 核对后逐一登记，避免动态矩阵导致必需检查名漂移。
- **周遍机时与分支饥饿**：公开仓分钟免费、并发 20 账户级共享；一次周遍 = 1 + ≤5 份 full 串行（每份约 1 小时量级，整轮可达 6 小时以上）；cap 5 按最近提交排序会让更旧的 `dev-*` 长期轮不到——分支数增长时调 cap、缩短 cron 间隔或维护轮转名单（待实测项）。
- **重试提示面**：`workflow_run` 只看 `ci-full`、按工作流 `name` 匹配；改名、白名单与 job 名前缀形态漂移都会静默失效，靠两处同步常量与验收约束。
- **配额**：prune `--keep 2` 多留一代，10G 配额需观察；超限时按 key 家族再收紧或缩短保留窗口。
- **快车道覆盖缺口**：MSVC VS 生成器、sanitizers、全量 lint、多编译器盲区腿等不在快车道，由 PR/master/周遍兜底——这是「分支快车道不要求 100% 覆盖」的显式接受取舍。

## 落地顺序与回滚

1. 抽取 `ci-matrix.yml`（full 模式）+ `ci-full.yml` 入口，与旧 `ci.yml` 并行跑（新工作流暂不进必需），逐腿对账覆盖面与真实 check 名。
2. fast 模式（含 housekeeping）+ `ci-fast.yml` 上线，采集各腿墙钟与命中率（timing-report 覆盖两种模式），据此裁剪快车道。
3. `ci-weekly.yml` + `ci-retry.yml` + issue 通报上线；切换分支保护必需检查清单（`full / …`）；删除旧 `ci.yml` 与 `gate` 作业（实际执行：master 未设分支保护且旧 `ci.yml` 在 `push **` 上持续重复触发，已直接删除旧 `ci.yml`；PR/master 实跑仍待手动触发后验收）。

回滚 = 恢复旧 `ci.yml` + 还原必需检查清单；CI 无持久状态，缓存 key 家族不变、新旧互不污染。

## 待实测项

- 快车道各腿真实墙钟与缓存命中率（墙钟目标 ≤15 min 热缓存）：2026-12-19 两轮实测后已裁掉 `fast-windows-d3d11`（35.6 min、sccache 8.57%）与 `fast-wasm`（11.1 min、ccache 0%）；继续观察其余腿与 WGPU 冷/热波动。
- 公开仓 larger runner 可用性：试开一条 8 vCPU tidy 腿，可用则主遍分片 6 → 3/4。
- macos 增量平台 tidy 是否进 fast-macos（现仅由 full 的 `macos-lint` 两遍承担）：按该腿实测耗时定。
- `dev-*` 周遍 cap、cron 时点与饥饿策略：按实际分支数与排队情况调整。
- prune `--keep 2` 下的 10G 配额水位。
- 可复用工作流真实 check 名前缀形态（`full / <job>`）与 `run_attempt` 重跑行为在 fork PR 下的表现。

## 验收记录

- **2026-12-19 实现与静态门禁**：`ci-matrix.yml`（初版 25 job：legs + 16 full + 8 fast；清理后 23 job：legs + 16 full + 6 fast）、`ci-full.yml`、`ci-fast.yml`、`ci-weekly.yml`、`ci-retry.yml`、`retry-command` 复合动作、`weekly_issue_report.py` 与文档回写全部落地；`check_workflow_yaml`（当前 11 个工作流，旧 `ci.yml` 已删除）、`check_change_proposals`（174 份提案）、`check_codespec_xref`（212 篇文档）、`check_code_doc_sync`、`check_no_hardcoded_paths`、`check_no_cjk_literals`、`check_version_consistency` 全绿，新增工作流经 `yaml.safe_load` 解析通过。本提案原占用 `CHG-173` 与既有 `result-error-contract-hardening` 重复，已改为 `CHG-176`。
- **实现期修正**：`fast-windows-mingw`（Release 型）E2E 期望集为空而非 `win32`；`fast-wasm` 的 ccache `max-size` 对齐全量 `wasm` 腿为 1.5G（本表原写 4G 为笔误）；`ci-matrix.yml` 调用方 job（`full` / `fast` / `weekly`）必须显式授予 `actions: write` 才能让被调用的 `housekeeping` 清理缓存（可复用工作流不能提权）；周遍多分支调用时全量工件名与 tidy 结果缓存键追加分支 suffix 隔离；`fast-wasm` / `fast-tidy` 的 `emsdk_env.sh` 在 `set -u` 下因 `EMSDK_PYTHON` 未绑定失败，改为 `set +u` 包裹 source 并对环境变量用 `${VAR:-}` 兜底（首轮 run 50480450553 实测暴露后修复）。
- **2026-12-19 dev 分支快车道实跑**：`dev-1.0.0-alpha.12` 推送 commit `7256043a` 触发 `CI Fast` run `50481049899`（<https://github.com/polaris-ni/aurora/actions/runs/50481049899>），**整轮 success**：`mac-dedup`、`fast / legs (fast manifest)`、8 条 fast 腿与 `fast / timing report + cache prune (housekeeping)` 全绿；`housekeeping` 下载 8 份 `build-timing-fast-*` 工件并产出逐腿表，prune 执行 `--keep 2 --apply`（首轮无可清理代际）。逐腿墙钟（`ci_time_report.py` 读数）：`fast-windows-d3d11` 21.5 min（冷 sccache，首次建缓存）、`fast-wasm` 11.6、`fast-linux-gcc` 7.0、`fast-tidy` 1.7、`fast-macos` 1.4、`fast-windows-clang-cl` 0.6、`fast-linux-backends` 0.5、`fast-windows-mingw` 0.4；p50 1.7 min，观测预算不红。`fast-tidy` 三遍增量 lint 通过，`fast-windows-mingw` / `fast-windows-clang-cl` 全量 ctest 507 项全过（含 `check_change_proposals`）。
- **尚未实跑（待手动触发 PR / master 后收尾）**：`ci-full.yml` 真实 PR / master 运行的 check 名（`full / <job>`）核对与分支保护必需检查切换；周遍 `ci-weekly.yml`（`schedule` 仅在默认分支生效，`prepare` 本地已用真实 `git ls-remote` 验证有 `dev-1.0.0-alpha.12`）与 `weekly_issue_report.py` 的真实开 / 关 issue；`ci-retry.yml` 的 `workflow_run` 实跑与 fork PR 场景；`mac-dedup` 同 SHA open PR 跳过 `fast-macos` 的命中分支。旧 `ci.yml` 已删除（master 未设分支保护），分支保护必需检查登记待首次真实 PR 触发后完成。
- **快车道热缓存复核与裁剪**：第二轮 `CI Fast` run `50483778008`（commit `cddf58f8`）整轮 success，`fast-windows-d3d11` 35.6 min（sccache 18 hits / 192 misses ≈ 8.57%）、`fast-wasm` 11.1 min（ccache 恢复成功但 0 hits / 908 misses），其余腿 0.3–1.7 min；两腿超过 ≤15 min 热缓存目标且拖慢开发迭代，已从快车道裁出。
- **2026-12-19 精简与旧工作流清理**：① 删除旧 `.github/workflows/ci.yml`——其 `push.branches: ['**']` 导致每次 dev 推送同时展开旧全量矩阵（约 19 个活动 job，含旧 `gate` 查重后全套 core 7 腿 / backends 2 腿 / macos / toggles / tls-providers / asan / coverage / wasm / install-consumer / lint-aux / housekeeping）与 `CI Fast`，master 当前未设分支保护，删除无保护空窗；② `ci-matrix.yml` 删除 `fast-windows-d3d11` 与 `fast-wasm` 两条 job 定义，fast 清单改为 `fast-linux-gcc`、`fast-linux-backends`、`fast-windows-mingw`、`fast-windows-clang-cl`、`fast-macos`、`fast-tidy` + `housekeeping`，`housekeeping.needs` 同步精简；D3D11 真后端与 wasm 两遍仍由 `CI Full` / `CI Weekly` 覆盖；③ 同步更新 `ARCHITECTURE.md`、`08-tooling.md`、`CHANGELOG.md` 与本提案。
- **2026-12-19 精简后 dev 复验**：`dev-1.0.0-alpha.12` 推送 commit `4aeff0b6` 仅触发 `CI Fast` run `50488921909`（<https://github.com/polaris-ni/aurora/actions/runs/50488921909>，无旧 `CI` 并发），**整轮 success**；活跃 job 9 个 = `mac-dedup`、`fast / legs (fast manifest)`、6 条 fast 腿与 `fast / timing report + cache prune (housekeeping)`，full 模式 15 条功能 job 在运行图中为 skipped（不占 runner）；`housekeeping` 汇总 6 份 `build-timing-fast-*` 工件并完成 prune。
- **2026-12-20 macOS 作业组拆分**：full 的单个 `macos` 顺序作业拆为 `macos (clang, unified)`、`macos (clang, asan)`、`macos (clang, coverage)`、`macos (clang, tsan)`、`macos (clang-tidy, debug-off)`、`macos (clang-tidy, debug-on)` 六个独立作业；`housekeeping.needs` 与 `ci-retry` 白名单同步补齐，unified 缓存仍为 `macos-unified` 4G，三个插桩腿各自独立 1.5G key；`fast-macos` 与快车道不变。