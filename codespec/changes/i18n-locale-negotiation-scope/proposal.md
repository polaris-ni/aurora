# CHG-167 i18n 接入面补全：locale 解析协商、词表作用域与翻译工程链路

| 字段 | 值 |
| :--- | :--- |
| 变更编号 | CHG-167 |
| 提出日期 | 2026-12-09 |
| 当前状态 | 实施中 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/i18n/locale.h`（新增 4 枚解析/协商 API）、新增 `src/aurora/i18n/locale.cpp`、`include/aurora/widget/provider.h`（`MessageCatalogProvider` + `catalog_of`）、`include/aurora/window/window.h`（`set_catalog` 与帧级注入）、`include/aurora/widget/` 下 text / button / command_palette / rich_text 的解析调用点、`tools/gen/gen_i18n.cpp`（伪本地化、缺译校验与 XLIFF 双向）、`tools/check/check_i18n_gen_golden.py`、`cmake/AuroraI18n.cmake`、`tests/unit/utest_locale.cpp`、`tests/integration/itest_locale_injection.cpp`、`codespec/specification/07-environment-modifier.md` §6、`codespec/specification/08-tooling.md`、`CHANGELOG.md` |

## 动机

1. **没有 locale 解析，也没有语言协商。** `Locale` 只有 `tag()` 拼装，宿主拿到 OS 的 `zh-Hans-CN`、POSIX 的 `zh_CN.UTF-8` 或浏览器 `Accept-Language: zh-CN,zh;q=0.9` 之后，必须自己拆子标签、自己做大小写归一并自己挑可用语言。「跟随系统语言」这条最常见用法没有可调用的公共能力（`include/aurora/i18n/locale.h` 全文只有 `tag()` 与 `text_direction()`）。
2. **词表是进程级单例，控件硬编码取它。** 文本与按钮在渲染路径上写死 `resolve(&default_catalog(), loc)`（`include/aurora/widget/text.h:641`、`button.h:684`、`command_palette.h:719`、`rich_text.h:84`、`reorderable_list.h:1099`），没有注入点：多窗口不同词表、插件与租户隔离、并行测试都做不到，测试只能靠 `MessageCatalog` 拷贝构造做保存/还原。
3. **本地化工程链路缺两件硬事。** 一是没有伪本地化，德语/俄语长文案的溢出与截断只能等译文回来才发现；二是缺译只发 WARN（`missing_translations`），没有构建期硬失败，叠加「库不预置译文」容易出现某语言大面积回落英文而无人发现。

## 变更内容

1. **`Locale::from_tag`（静态成员，纯函数）**：解析 BCP-47 与常见 POSIX 形态，输出规范化 `Locale`。
   - 分隔符 `-` 与 `_` 同义；截断 `.` 编码后缀与 `@` 修饰符（`zh_CN.UTF-8` → `zh-CN`、`sr_RS@latin` → `sr-RS`）。
   - 大小写归一：language 小写、script 首字母大写、region 大写；比较与归档一律走规范化后的 `tag()`。
   - 忽略变体、单字符私有段（`x-`）、`-u-` 扩展段与未知子标签。
   - `und`、空串、语言子标签非字母 → 回落 `Locale{}`（`en`），不抛异常。
2. **`parse_preferred_locales`**：解析逗号分隔的偏好列表（`Accept-Language` 形态），支持 `;q=` 权重；`q=0` 视为不可接受而剔除，`*` 通配与空项跳过；按 q 降序稳定排序（同权重保持出现顺序）；每项经 `from_tag` 规范化。
3. **`match_locale` / `match_locales`（纯函数，零数据依赖）**：按 CLDR 右删阶梯在可用集合中匹配。
   - 单偏好阶梯：完整 tag → language-script → language-region → language。
   - 阶梯全部落空时退到语言级最佳匹配：script 相同优先，其次 region 相同，再次同语言任意变体。
   - 无任何同语言候选 → `nullopt`；**不静默返回 `available.front()`**，避免宿主把不认识的偏好错配成列表首项。
   - `match_locales` 逐个偏好调用，首个命中即返回。
4. **词表作用域注入**：新增 `using MessageCatalogProvider = Provider<MessageCatalog *>;` 与 `catalog_of(const BuildContext &)`（环境里有 `MessageCatalog*` 用它，否则回落 `default_catalog()`）；`Window::set_catalog(MessageCatalog *)` 与 `set_locale` 同构（只存值、下一帧根注入、换值向下失效子树缓存）。控件解析调用点统一改走 `catalog_of(ctx)`；`descriptor` 的序列化面没有环境，保留 `default_catalog()`（规范名 ↔ Id 反查与渲染无关）。
5. **伪本地化（`gen_i18n --pseudo <tag>`）**：以基准语言为源，按 ICU 伪本地化惯例派生一条伪语言词表——字面量段加长（重复元音，约 +30%）、整体包裹标记、ASCII 字母替换为带变音符形态；占位、选择器、`#`、引号转义与分支结构原样保留，只改可翻译文本。产出并入 `AUM1` 的 locale 槽表，运行期按普通 locale 载入，用于布局溢出与文案截断走查。
6. **缺译校验（`gen_i18n --check-coverage`）**：对每个译文 locale 统计相对基准缺失或空串的词条，逐条点名规范名并以非零码退出（两件产物都不落盘）；`aurora_i18n_generate` 增 `COVERAGE_STRICT` 开关把该校验接进构建步骤，宿主可逐项目启用。默认不开启，避免既有词表未补齐时整库构建红灯。
7. **XLIFF 1.2 双向交换**：`gen_i18n --export-xliff <out.xlf> <base.json> [locale.json…]` 每语言一个 `<file>`，`<source>` 收基准模板、`<target>` 收译文（缺译写 `state="needs-translation"` 自闭合），内置保留区骨架与覆盖项一并导出；`--import-xliff <in.xlf> <out.json>` 读单 `<file>` 回灌为 `{"locale","messages"}`，空 target 不回灌，多 `<file>` / 缺 `target-language` / 重复 `id` 拒绝且不写产物。占位与分支以 ICU 原文整体保留，不拆 `<ph>`。
8. **`RichText` 布局纳入作用域**：`layout_rich_text` / `measure_rich_text` 增可选 `const MessageCatalog *catalog = nullptr`（缺省回落 `default_catalog()`），`RichText` 的 `on_layout` / `on_paint` 传 `&catalog_of(ctx)`；`accessibility_label()` 的无 ctx 分支仍走缺省目录。
9. **不做清单**：ICU LocaleMatcher 的「最佳匹配打分」全算法（需要 CLDR likely-subtags 数据，收益与体积不成正比）；`-u-` 扩展语义（numbering system / calendar）解析与表达；XLIFF 2.0（1.2 是 TMS 覆盖面最广的形态，2.0 的单 `<unit>/<segment>` 语义对纯 ICU 模板没有额外表达力）；词表热卸载；MF2 迁移。以上留作后续独立变更。

## 验收判据

1. 单测：`from_tag` 覆盖 BCP-47、POSIX、大小写归一、扩展/私有段丢弃、非法回落；`parse_preferred_locales` 覆盖 q 排序、`q=0`、通配、空白；`match_locale` 覆盖四档阶梯、语言级兜底、跨语言不误配、无匹配返回 `nullopt`。
2. 注入：`MessageCatalogProvider` 子树内 `Text` 按该目录解析，子树外仍走 `default_catalog()`；`Window::set_catalog` 当帧不变、下一帧生效；与 `set_locale` 叠加时互不覆盖。
3. 伪本地化：生成头可编译、bin 可载入，伪语言下所有词条命中且占位参数仍正确替换；同输入重复生成逐字节一致。
4. 缺译开关：缺一条译文即非零退出并点名规范名；全齐时零退出。
5. XLIFF 往返：导出→导入后 `messages` 与原 JSON 逐键相等（含内置覆盖项），`& < > " '` 与换行 / 制表无损；多 `<file>`、缺 `target-language` 拒绝且不写产物。
6. 门禁：`check_api_schema_sync`（先 `--target aurora_api_json`）、`check_naming_conventions`、`check_doc_comments`、`check_change_proposals`、`format-check`、`lint` 绿；`ctest --preset ninja-test` 相关套件绿（含 `check_i18n_gen_golden` 的 XLIFF 往返腿）。

## 回写落点

- `codespec/specification/07-environment-modifier.md` §6（新增 §6.6「locale 解析与协商」与 §6.7「词表作用域」，§6 语义表补 4 组 API）
- `codespec/specification/08-tooling.md` §7.4.2（`gen_i18n` CLI 增 `--pseudo` / `--check-coverage` / `--export-xliff` / `--import-xliff`，`aurora_i18n_generate` 增 `PSEUDO` / `COVERAGE_STRICT`，门禁补 XLIFF 往返腿）
