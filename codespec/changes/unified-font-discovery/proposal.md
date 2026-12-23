# CHG-178 字体体系重构：库不再内置字体，目录扫描统一为跨平台字体发现

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-178 |
| 提出日期 | 2026-12-23 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.PLATFORM.CONSISTENT-BEHAVIOR.001 |
| 影响面 | 删除公共 API `render::noto_sans_ttf()`（Breaking，记 alpha.13）与内部内置字节数组（Noto Sans ~431 KB + Cascadia Code ~379 KB）；`render/font_discovery.cpp` 默认链语义从「内置 Noto + 各平台硬编码候选文件清单」改为「目录扫描 catalog 唯一事实来源 + 平台偏好族名表驱动」；新增测试资产 `tests/fixtures/fonts/` 与测试框架字体自动注册；文档同批回写。不新增编译开关、不改 CMake 目标结构。另关联 SPEC.TEST.RENDER.DETERMINISTIC-SNAPSHOT.001（确定性由测试资产承接）与 SPEC.QUALITY.CORE.GRACEFUL-DEGRADATION.001（无字体降级 `BitmapFont`） |

## 动机

1. **~810 KB OFL 字体字节以生成数组编进库**（noto_font_data.cpp 与 cascadia_font_data.cpp，均在 render/ 模块）：每个静态链入 aurora 的可执行文件（250+ 测试与 demo 目标、下游应用）都无条件承担这份体积与冷启动字节，而其中多数用不到内置族；`asset-pipeline`（CHG-171）已确立「资产由应用提供、库不内置」的方向，字体是最后一件仍烧进二进制的大资产。
2. **默认字体不随系统**：内置 Noto Sans 挂默认链，Windows 上 UI 文本也渲染成 Noto Sans 而非 Segoe UI，观感与原生应用脱节；主题四档虽声明平台族名偏好，但无头 / 未装该字体的机器一律落回内置 Noto，真机观感与 golden 基线两套口径长期并存。
3. **发现机制三套并存、口径不一致**：① `register_system_fallbacks()` 的各平台硬编码候选**文件清单**（Win 8 文件名 / Linux 10 路径 / macOS 9 路径）——清单外的已装字体（如 Ubuntu 的 `fonts-noto-core`、macOS 的 `PingFang.ttc` 缺席）漏装即缺字；② `serif → Times New Roman`、`monospace → Consolas` 两处**写死族名特判**——Linux / macOS 上基本落空；③ 目录扫描 catalog（`list_font_families()` 的同源保证依赖它）——扫描结果却只服务枚举与显式按族解析，不参与默认链。三套机制各管一段，新增平台 / 发行版要同时维护三处。

业界对照（纯自绘 UI 框架在 Web/WASM 上的字体供应）：Flutter Web 引擎零内置、字体以**应用资产**分发（CJK 需打包 Noto 子集，缺打包即 tofu）；Qt for WebAssembly 在模块内嵌**小覆盖集**（Bitstream Vera / DejaVu 三枚）作兜底、应用经 `FontLoader`（URL / 资源系统）补真实字体；egui 选择「默认字体内嵌进库二进制」——即本提案要移除的形态。Aurora 采 Flutter / Qt 形态：库零内置，无字体时以既有 `BitmapFont`（代码位图，非字体文件资产）承担 Qt「内嵌兜底小集」的角色。

## 变更内容

1. **删除内置字体**：删公共头 `noto_font_data.h`（include/aurora/render/，`noto_sans_ttf()`）与其实现 `noto_font_data.cpp`、内部头 `cascadia_font_data.h` 与实现 `cascadia_font_data.cpp`（均在 src/aurora/render/）；`init_font_discovery()` 移除内置注册段；伞头清单（tools/check/umbrella_manifest.txt）移除对应行。Breaking 变更记 CHANGELOG（alpha.13）并给迁移路径（`register_font_file` / `register_font_memory` / `register_font_asset`）。

2. **统一跨平台字体发现（catalog 表驱动）**：目录扫描 catalog（族名 → 文件路径，`FT_Face::family_name` 为准，懒物化）成为默认链的**唯一事实来源**；新增内部「generic 族偏好表」（按平台编译期数据、三平台同机制仅数据不同）：
   - `sans-serif`：Windows `Segoe UI / Segoe UI Variable / Arial / Tahoma`；Linux `Noto Sans / DejaVu Sans / Liberation Sans / FreeSans`；macOS `Helvetica Neue / Helvetica / Arial`。
   - `serif`：Windows `Times New Roman / Cambria / Georgia`；Linux `Noto Serif / DejaVu Serif / Liberation Serif / FreeSerif`；macOS `Times New Roman / Georgia / Palatino`。
   - `monospace` / `mono`：Windows `Cascadia Code / Cascadia Mono / Consolas / Courier New`；Linux `Noto Sans Mono / DejaVu Sans Mono / Liberation Mono / FreeMono`；macOS `Menlo / Monaco / Courier New`。
   - CJK 覆盖表（并入默认链尾段，保 CJK 非 tofu）：Windows `Microsoft YaHei / Microsoft YaHei UI / SimSun / MS Gothic / Malgun Gothic / Yu Gothic UI`；Linux `Noto Sans CJK SC / JP / TC / KR、WenQuanYi Micro Hei / Zen Hei、Droid Sans Fallback`；macOS `PingFang SC / Hiragino Sans GB / Songti SC / Apple SD Gothic Neo / Aqua Kana / Arial Unicode MS`。
   - 解析顺序（`resolve_faces` 兜底段）：用户显式注册的默认键（`""` / `"sans-serif"` / `"default"`，`set_default_font` / `register_font_*` 写入）→ sans 表逐族 → CJK 表逐族；`serif` / `monospace` 特判改走 serif 表 / mono 表。表条目经与 `list_font_families()` **同一条** catalog 懒加载路径解析（同源不变量保持），未安装的族**跳过**；全部落空时链为空，上层回退 `BitmapFont`。删除 `register_system_fallbacks()` 与两处族名特判。
   - 无链 / 有链两条解析路径统一为**分段发射**（每族一段、段内按请求字重稳定排序、段间严格保序）：原「无链时全局字重重排」会让默认链尾段的平台真粗体面（如 Segoe UI Bold）在 700 请求下越过用户默认键窜到链首，钉死测试确定性的注册默认因此失效；分段保住「用户默认键恒为链首」。同时修正链式路径「段内排序只作用于 owned 缓存、返回的裸指针序列未同步」的既有缺陷（返回序列与缓存自此严格同序）。
   - 合成粗体改**按实际选面字重逐字形裁决**：`FT_Outline_Embolden` 只施加在从低字重面取得且请求 `weight >= 600` 的字形上——链级 any_of 判定「链上已有粗体面就跳过合成」在新默认链（含平台真粗体面）下会让私有静态族的 700 请求静默失去粗体；逐字形裁决下真粗体面不叠加、低字重面照常合成，既有 golden（默认链首为注册的静态字体）逐位不变。
   - 新增公共查询 `resolve_family_faces(family, weight)`（font_discovery.h）：返回**族自身**候选面（主族 + generic 表，不含默认链兜底尾段）；`font_variation_axes` 改走该查询——默认链尾段含可变字体（如 Segoe UI Variable）时，静态族的轴查询不再被链尾污染返回错误轴集合。
   - 表条目族名以 Windows 本机实测的 `FT_Face::family_name` 定名；Linux / macOS 条目按发行版惯例列出，不存在即跳过（无害），由 CI 与真机补证。

3. **测试确定性承接**：把内置 Noto Sans / Cascadia Code 原始字节**导出为仓库测试资产** `tests/fixtures/fonts/NotoSans-Regular.ttf`（~431 KB）与 `tests/fixtures/fonts/CascadiaCode-Regular.ttf`（~379 KB），随附各自 OFL 许可文本；测试框架（`tests/framework/`）启动与按需重注册时经 `register_font_memory`/`register_font_file` 把 Noto 注册到默认链首（`""` / `"sans-serif"` / `"Noto Sans"` / `"default"`）、Cascadia 注册到 `"Cascadia Code"`——与今日内置形态逐字节等价，故**全部既有 golden 逐位不变、无需重生成**。生产二进制不再携带任何字体字节。

4. **测试适配**：`utest_font_discovery.cpp` / `utest_font_engine.cpp` 中 `noto_sans_ttf()` / `cascadia_code_ttf()` 夹具字节改从测试资产文件读取（框架提供路径助手）；`utest_noto_font_data.cpp` 随被测单元删除；依赖 shutdown / re-init 的用例在 re-init 后显式重注册测试字体；macOS 平台门控用例（默认链首族名断言）语义保持。

5. **WASM 与无字体环境**：catalog 目录清单为空 → 默认链为空 → 文本走 `BitmapFont`（既有兜底路径，`measure_*` / `draw_text` / `monospace_cell` 均已实现）。文档写明：WASM 应用须经 asset 系统或 `register_font_memory` 注册真实字体。

6. **公共头注释与规格同步**：`font_engine.h` / `font_discovery.h` 注释中「内置 Noto Sans / 字体由引擎内置打包 / 内置等宽族」的记述改为「系统字体发现 + 应用注册」口径；`codespec/specification/03-layout-render.md` §8.2（默认字体、`list_font_families`、系统保底链、主题风格族名偏好与确定性渲染两面）、`codespec/GUIDELINE.md` 字体章、`codespec/manual-test/06-render.md`、`THIRD_PARTY_LICENSES.md`（内置字体条目改为测试资产条目）同批回写。

## 验收判据

1. 全仓 `grep` 对 `noto_font_data|cascadia_font_data|noto_sans_ttf|cascadia_code_ttf` 零命中（`codespec/changes/` 历史提案除外）；`tools/check/umbrella_manifest.txt` 无残留行。
2. 导出的两个 TTF 与被删源内字节数组**逐字节相同**（导出工具对账 + FreeType 打开冒烟）；aurora 静态库体积较改前减少约 800 KB。
3. 全量 `ctest --preset ninja-test` 绿：既有 golden **不重生成**即逐位通过（测试字体字节等价 ⇒ 度量与字形不变）；`utest_noto_font_data` 不再存在，其余字体相关用例改写后全绿。
4. 默认链构成实证（本机 Windows）：`resolve_faces` 的 sans 表段物化出 Segoe UI / Segoe UI Variable / Arial、CJK 表段物化出 Microsoft YaHei 等真实系统面（实现期调试输出核验）；链构成语义由 `utest_font_discovery` 的链段用例守门。真机观感冒烟（demo 窗口文本为 Segoe UI、中文无 tofu）与 Linux / macOS / WASM 三腿一并留待 CI / 真机补证。
5. 门禁全绿：`check_api_schema_sync`（先刷 `aurora_api_json`）、`check_naming_conventions`、`check_api_budget`、`check_doc_comments`、`check_umbrella_header`、`check_platform_macros`、`check_codespec_xref`、`check_code_doc_sync`、`check_manual_test_format`、`check_change_proposals`、`lint`（改动文件定向）、`format-check`。
6. 诚实边界：Linux / macOS / WASM 三腿的真实机器行为（偏好表命中、CJK 落点、BitmapFont 兜底）本机无法实跑，以 catalog「不存在即跳过」的静态语义 + CI 与真机补证；若某平台表条目族名与实装不符，按实测名修正表数据，不改机制。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.2：默认字体段、字体族枚举段（伪族名与测试资产族两条）、按族回退链段、主题风格族名偏好与确定性两面段。
- `codespec/GUIDELINE.md`：字体章默认字体记述与最小配方注释。
- `codespec/manual-test/06-render.md`：noto_font_data.h 行改写为测试资产口径。
- `codespec/changes/unified-font-discovery/proposal.md` 自身状态随批次流转（已提议 → 实施中 → 已归档）。
- 非 codespec 落点（随代码同批提交，按 AGENTS.md 硬规则 5 不列为回写落点）：仓库根 THIRD_PARTY_LICENSES（Noto Sans / Cascadia Code 条目改测试资产口径）、仓库根 CHANGELOG（alpha.13 Breaking / Added / Migration）、公共头 font_engine.h / font_discovery.h 注释、伞头清单 umbrella_manifest 行。

## 实施证据（本机 Windows）

- 内置字节 → 测试资产：noto_font_data.cpp / cascadia_font_data.cpp 生成数组逐字节导出为 tests/fixtures/fonts/ 两份 TTF（431364 / 387948 字节，与源内 `sizeof` 常量逐位一致；sfnt 魔数与 `FT_Face::family_name` = "Noto Sans" / "Cascadia Code" 经 name 表解析核验）；OFL 1.1 许可全文随资产分发。
- 全量 ctest（407 项，含全部 golden 与静态门禁）：最终构建 **506/506 全绿**（含全部 golden 零重生成逐位通过）；期间一轮 503 过、3 失败均为文档门禁（提案格式 / 已删路径交叉引用 / tests/assets 目录类型），修复后复跑全绿。
- 定向 lint（8 个改动 TU）：初跑 9 项（7 命名 + 2 const-move），按 GlobalConstant = `AURORA_*` / StaticConstant = UPPER_CASE 规约改名、const 移除后复跑 0 项；format-check 绿。
- 公共 API 门禁：`aurora_api_json` 刷新后 `check_api_schema_sync` / `check_naming_conventions` / `check_api_budget` / `check_doc_comments` / `check_umbrella_header` / `check_platform_macros` 全绿（新增公共查询 `resolve_family_faces` 记入 schema）。
