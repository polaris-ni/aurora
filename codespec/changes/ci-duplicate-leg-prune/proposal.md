# CHG-164 CI 作业收敛：删重复腿、同 runner 串行合并

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-164 |
| 提出日期 | 2026-12-08 |
| 当前状态 | 实施中 |
| 关联需求 | 无 |
| 影响面 | 只动 CI 作业构成与其文档，不涉及公共 API、构建开关取值语义与 CMake 装配。第一轮：① 删除 `tls-providers` 的 Linux 腿 `linux-mbedtls-plus-openssl` 及随其唯一消费者消失的 `Install apt packages` 步与空 `apt-pkgs` 字段；② `toggles` 的 `debug-off` 全量构建腿改判为 `AUTO` 解析的 configure-only 断言。第二轮（同 runner 串行合并，判据一条不丢）：③ 该断言与排版门禁 `fmt` 并入 `core(linux-gcc-release)` 的步骤；④ `windows-msvc` Release/Debug 合为 VS 多配置单腿；⑤ `wasm` 双腿合为单 job 两遍；⑥ `tls-providers` macOS 双腿合为单腿两遍；⑦ `core(macos-clang)` 判据并入 `backends(macos-appkit-glfw)` 第二遍。涉及 `.github/workflows/ci.yml`、`codespec/ARCHITECTURE.md` §14.4、`codespec/BUILD_OPTIONS.md` §2 / §4.5、`codespec/specification/08-tooling.md` §8.2、`codespec/specification/06-app-platform.md` 的 CI 腿指针。 |

## 动机

改前全量事件（PR / master 推送）展开约 40 个 job。两类浪费：

1. **配置逐项相同、判据面是子集的重复腿。** `tls-providers (linux-mbedtls-plus-openssl)` 与 `toggles (tls-openssl-shared)` 展开后是同一份 cache 值（Linux 公共网络串 + `shared:/usr` + Release/gcc/Ninja），后者跑全量 ctest（含前者那两套件），是严格超集；`toggles (debug-off)` 与 `core (linux-gcc-release)` 编译边逐条相同（`AUTO` 是 `$<CONFIG:Debug,RelWithDebInfo>` genex，Release 下求值为空，显式 `OFF` 同样不注入），前者只是把 core 连构建带 ctest 再跑一遍。ccache 按 job 名分桶、跨腿不复用，这些腿付的是同一份冷构建却只贡献「同一件事再做一遍」。

2. **job 数本身带来的排队与 setup 重复。** GitHub 托管 runner 并发上限是账户级的（Free 20 / macOS 5，Pro 40 / Team 60 亦 macOS 5），约 40 个 job 必然分批排队；每个 job 各付一遍 checkout + 工具链安装 + configure（约 3–5 分钟）。macOS 侧改前恰好 5 个 job（core macos-clang、backends macos、tls macOS ×2、lint-macos），顶满上限，两个 PR 并行即排队，而 macOS 分钟计费是 Linux 的 10 倍。

但 `debug-off` 腿背后有一条**从没人验证过的真实判据**：`AUTO` 本身有没有解析错。若 genex 被写坏（例如去掉 `$<CONFIG:...>` 守卫），core 各腿各自仍自洽、跑全绿，直到消费端拿 `find_package` 导入的宏与库不一致才以 ABI 错位暴露（Widget 在宏下新增数据成员，偏移错位是运行期访问冲突，不是编译错误）。因此这条腿不该直接删，而该换判据：保留「AUTO 解析正确」，去掉重复的构建与 ctest。

第二轮的合并是「串行双配置」而非「删判据」：被合并的腿从并行变串行，墙钟约翻倍，但省一个排队位与一遍 setup；分钟级判据（AUTO 断言、format-check）并入既有腿则几乎零墙钟代价。macOS 两刀（⑥⑦）把每 PR 的 macOS job 从 5 降到 3，是缓解 macOS 排队最有效的手段。

## 变更内容

### 第一轮：删 Linux TLS 腿、DEBUG 强制关腿改判 AUTO 解析

- `tls-providers` 矩阵删除 `linux-mbedtls-plus-openssl` 项及其注释；`Install apt packages` 步（`if: matrix.apt-pkgs`）随唯一调用方一起删除，空 `apt-pkgs: ""` 字段一并清掉。作业头注释就地写明「Linux 双引擎不在这里单列腿：与 toggles 的 TLS 反极性腿同一份 cache 值，由那条腿的全量 ctest 承担」。
- `toggles` 的 `debug-off` 全量构建腿先改造为 configure-only 的 `AUTO` 解析断言（两次 configure 各导出编译数据库，内联 Python 断言 Release 面零注入、Debug 面主库 TU 逐条注入）；第二轮再把这个断言搬进 `core(linux-gcc-release)`（见下），toggles 不再保留该腿。
- 判据边界：只看**主库目标**（`compile_commands.json` 里 `output` 含 `CMakeFiles/aurora.dir/` 的条目）。`aurora_json` / `gen_i18n` 这类伴随目标是独立静态库与生成器，不继承 `aurora` 的 `PUBLIC` 宏定义（本机实测 6 + 3 条），算作「库 TU」会让判据常年红。

### 第二轮：同 runner 串行合并

- **AUTO 断言 + fmt 并入 core(linux-gcc-release)。** `Assert AUTO debug polarity (configure only)` 作为该腿 Test 后的末步（独立 `build-auto-Release` / `build-auto-Debug` 目录，不依赖本腿构建产物）；`Check formatting (format-check)` 作为 Configure 后、Build 前的一步（该腿本就装好 repo-parseable clang-format、公共串 `AURORA_ENABLE_CLANG_FORMAT=ON`）。删除独立 `fmt` job 与 toggles 的 `debug-auto-polarity` 腿及其 `no-build` 守卫。
- **windows-msvc 多配置单腿。** 删除 `windows-msvc-debug` 矩阵项；`windows-msvc` 一次 configure（VS 多配置生成器），通用 Build/Test 走 Release，追加 `Build (Debug, MSVC multi-config)` / `Test (Debug, MSVC multi-config)` 两步走 Debug（E2E 期望集 `win32`）。`AUTO` genex 逐 config 求值；MSVC 本就不接 ccache，零缓存损失。
- **wasm 单 job 两遍。** 删除矩阵，共享 emsdk 安装与 checkout；`build-wasm`（默认单线程）与 `build-wasm-pthreads`（`-DAURORA_ENABLE_WASM_PTHREADS=ON`）各 configure/build/ctest 一遍，ws 保险两目录各装。job 名 `wasm (default + pthreads)`。
- **tls-providers macOS 单腿两遍。** 两个 macOS 矩阵项合为 `macos-system-then-openssl`（`homebrew-openssl: true`）：第一遍 `build-sys` 只走系统栈（configure/build/两套件），第二遍 `build` 给 homebrew OpenSSL provider + 显式 `SYSTEM=ON`（configure/build/两套件，`DYLD_LIBRARY_PATH` 补 keg-only 路径）。Windows 腿的通用 Configure/Build 加 `if: matrix.os == 'windows-latest'`。OpenSSL 引擎宏是目标级 PRIVATE 注入，第二遍整库冷编。
- **core(macos-clang) 并入 backends macOS 第二遍。** 从 core 矩阵删 `macos-clang`；`backends(macos-appkit-glfw)` 在既有「真实后端 + GLFW/wgpu/探针 + DEBUG=ON」遍之后，追加 `Configure/Build/Build demos/Test (macOS default-assembly pass)` 四步（`build-core` 目录，音频/三枚图片解码/SQLite/Tracing/WebView 门面全开、DEBUG 走 AUTO→OFF、含 demos 与全量 ctest、E2E 期望集空）。backends `timeout-minutes` 由 120 抬到 180（macOS 两遍墙钟约翻倍）。

## 验收判据

1. 全仓检索 `linux-mbedtls-plus-openssl` / `windows-msvc-debug` / `macos-clang`（作为 CI 矩阵项）/ `debug-auto-polarity`（作为 toggles 腿）/ 独立 `fmt` job 零命中；历史提案里的旧腿名属历史记录，不计。
2. 矩阵规模：`core` 6 腿、`backends` 3 腿、`toggles` 4 腿、`tls-providers` 2 腿、`wasm` 无矩阵（单 job 两遍）；job 键共 17 个（16 组功能 + gate）。PR 全量事件展开 33 个 job（lint 按 6 片展开、lint-incremental 仅 push 触发不计入 PR；改前约 40），macOS job 由 5 降到 3（backends macos / tls macos / lint-macos）。
3. `core(linux-gcc-release)` 含 `Check formatting` 与 `Assert AUTO debug polarity` 两步；`windows-msvc` 含 Debug 追加两步；`backends(macos-appkit-glfw)` 含 default-assembly 四步；`tls-providers` macOS 腿含系统栈 / 共存两遍各自 configure/build/test。
4. 本地复现 AUTO 断言口径：`-DCMAKE_BUILD_TYPE=Release` 的 `compile_commands.json` 中 `-DAURORA_ENABLE_DEBUG` 零命中；`=Debug` 那份里主库目标（`CMakeFiles/aurora.dir/`）每条 TU 均命中。把 `AuroraInstrumentation.cmake` 的 `AUTO` 分支临时改成恒注入，则 Release 面应红、Debug 面仍绿（判据对解析漂移敏感）。
5. `check_workflow_yaml`、`check_change_proposals`、`check_codespec_xref`、`check_code_doc_sync`、`check_no_hardcoded_paths` 全绿；`ci.yml` 经 `yaml.safe_load` 解析通过且矩阵规模与判据 2 一致。

## 回写落点

- `codespec/ARCHITECTURE.md`：§14.4 的 `ci.yml` 行（core / backends / toggles / wasm / tls-providers / 排版门禁各子句与「16 组功能 job + gate」计数）、同节网络公共前缀段的 Linux mbedTLS 装配口径（内置源码，非 `/opt` 安装根）。
- `codespec/BUILD_OPTIONS.md`：§2 的 CI 侧 mbedTLS 装配说明与 `tls-providers` 矩阵口径（两腿）、§4 的 `AURORA_TEST_OPT_LEVEL` 行里 `windows-msvc` Debug 配置与 wasm 两遍的引用。
- `codespec/specification/08-tooling.md`：§8.2「CI 作业口径」期望集表（windows Debug 行、macOS 两遍行）。
- `codespec/specification/06-app-platform.md`：macOS 编译验证与 SecureTransport 运行裁决的 CI 腿指针（backends macOS 默认装配遍 / tls-providers macOS 第一遍）。
- `codespec/changes/ci-duplicate-leg-prune/proposal.md`：状态流转与验收记录。

## 兼容性与迁移

- 构建开关、公共 API、`aurora_api.json` 均无差异；本地构建不受影响（`build-auto-<Config>` / `build-core` / `build-sys` / `build-wasm-pthreads` 等目录名只出现在 CI）。
- Linux 双引擎（内置源码 mbedTLS + 动态 OpenSSL）的运行期判据由 `toggles (tls-openssl-shared)` 单独承担（已含两套件、两枚引擎在案）。
- 分支保护若按 job 名做了必需检查，需同步换名：摘掉 `tls provider (linux-mbedtls-plus-openssl)`、`toggles (debug-off)`、`core (macos-clang)`、`core (windows-msvc-debug)`、`wasm (default)`、`wasm (pthreads-on)`、`tls provider (macos-securetransport-system)`、`tls provider (macos-securetransport-plus-openssl)`、`clang-format`；保留 / 换成 `core (linux-gcc-release)`、`core (windows-msvc)`、`backends (macos-appkit-glfw)`、`wasm (default + pthreads)`、`tls provider (macos-system-then-openssl)` 与 toggles 四腿。
- 墙钟取舍：被合并的串行遍墙钟约翻倍（wasm +约 10 分钟、macOS 两遍约翻倍），换的是排队位与 setup 重复；分钟级判据并入几乎零代价。

## 验收记录

- 状态流转：已提议 → 实施中（2026-12-08，两轮同日落地）。原拟编号 CHG-163 与先推送的 `tui-terminal-backend` 提案冲突，按编号唯一性契约顺延为 CHG-164。
- 第一轮本地门禁与配置实证（Windows 本机，gcc 16.1 + Ninja）：Release 面 `-DAURORA_ENABLE_DEBUG` 命中 0 条；Debug 面主库目标 240/240 条命中，`aurora_json`（6 条）与 `gen_i18n`（3 条）不继承该宏；断言脚本对真实两份编译数据库退出 0，对三种扰动（Release 注入 1 条 / Debug 主库抽 1 条 / 主库集清空）均退出 1 并点名。
- 第二轮本地门禁：`check_change_proposals` / `check_codespec_xref` / `check_code_doc_sync` / `check_workflow_yaml` / `check_no_hardcoded_paths` 通过；`ci.yml` 经 `yaml.safe_load` 解析通过，17 个 job 键、core 6 腿、backends 3 腿、toggles 4 腿、tls-providers 2 腿、wasm 无矩阵，与判据 2 一致。
- 未执行：GHA 远端各腿（本轮不推送，待推送后由流水线自行确认合并后的 core / backends / wasm / tls-providers 各组绿，以及 macOS 排队是否缓解）。