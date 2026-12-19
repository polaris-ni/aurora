# CHG-174 错误构造自动记录调用点，slug 查表改为生成索引

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-174 |
| 提出日期 | 2026-12-18 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.QUALITY.CORE.STRUCTURED-ERROR.001 |
| 影响面 | 公共头 `include/aurora/core/result.h`（`make_error` / `make_error_raw` 增加 `std::source_location` 默认参数并写入 `Error::where`，`make_error_from_table` 增加可选 where 参数，新增 detail 路径规整 helper）；生成器 `tools/gen/gen_error_codes.cpp` 与生成头 `include/aurora/core/error_codes.gen.h`（生成按 slug 排序的索引表与 `find_error_by_slug()` 二分查找）；`src/aurora/core/diagnostics.cpp`（`Diagnostics::report` 元数据注入与 `explain_diagnostic` 改用索引查表）；测试 `tests/unit/utest_result.cpp` / `utest_error_codes.cpp`；文档 `codespec/specification/01-core.md`、`codespec/CODING_STANDARDS.md`、`codespec/ARCHITECTURE.md`、`codespec/specification/08-tooling.md`、仓库根 CHANGELOG.md。 |

## 动机

1. **`Error::where` 在绝大多数错误上为空**：规范曾承诺精确到 `文件:行`，但 `make_error` / `make_error_raw` 不会自动填；只有 `preferences.cpp` 等少量调用点手工给配置路径。失败 JSON 缺少调用点，AI / 工具拿到错误后无法直接定位生产点。项目已是 C++20，可用 `std::source_location` 默认参数零调用方配合地补上，同时保留 `ErrorOverrides.where` 对配置路径 / 资源定位的覆盖权。
2. **`Diagnostics` 按 slug 线性扫描 184 行错误表**：`Diagnostics::report()` 与 `explain_diagnostic()` 每次执行 `for (m : AURORA_ERROR_TABLE) if (m.slug == code)`，O(N) 字符串比较落在诊断与降级路径上。生成器已持有全量条目与唯一 slug，可在生成期按 slug 排序并产出索引，让查表降为 O(log N) 二分。

## 变更内容

- `make_error(code, params, hint, loc = std::source_location::current())` 与 `make_error_raw(code, message, overrides, loc = std::source_location::current())` 增加默认调用点参数；`make_error_from_table` 增加可选 `where` 参数，模板路径与自定义消息路径分别把调用点或 `ErrorOverrides.where` 写入 `Error::where`。
- 调用点格式由 `aurora::detail::format_source_location` 规整为 `文件名:行号`（去掉目录前缀，避免构建机绝对路径进入错误 JSON）；`overrides.where` 非空时优先，不被调用点覆盖。
- 生成器产出 `detail::AURORA_ERROR_SLUG_ORDER`（按冻结 slug 升序的 `AURORA_ERROR_TABLE` 下标数组）与 `find_error_by_slug(std::string_view) -> const ErrorMeta*`（constexpr 二分查询，未知返回 `nullptr`）；`Diagnostics::report` 的元数据注入与 `explain_diagnostic(slug)` 均改用该入口，删除线性扫描。
- 新增单测：`make_error` / `make_error_raw` 默认 `where` 含当前测试文件名与行号、`ErrorOverrides.where` 覆盖生效、`make_error_from_table` 不自动填 where；`find_error_by_slug` 命中表内全部条目、拒绝未知 / 空 / 大小写不符 / 前缀截断 slug。
- 文档同步 `where` 新默认口径、构造签名与 `find_error_by_slug` 查找路径；`CHANGELOG.md` 记录新增入口与行为变化。

## 验收判据

- `utest_result` 新增用例通过：默认构造错误的 `where` 含 `utest_result.cpp:`，显式 `ErrorOverrides.where` 原样保留，底层 `make_error_from_table` 默认不填 where。
- `utest_error_codes` 新增用例通过：184 条错误逐项 `find_error_by_slug(entry.slug) == &entry`，未知 slug 均返回 `nullptr`；`utest_diagnostics` / `utest_debug_runtime` 既有行为不回归。
- 重新运行 `generate_error_codes` 后 `error_codes.gen.h` 仅增加排序索引与查找函数，`ERROR_CATALOG.md` / `aurora_api.json` 无非预期改动；`ctest --preset ninja-test` 全绿，`format-check` 与改动 TU 的 clang-tidy 通过。

## 回写落点

- `codespec/specification/01-core.md` §3.1 / §4.2：`where` 默认调用点与覆盖规则、构造入口签名、slug 索引查找。
- `codespec/CODING_STANDARDS.md` §1 / §4：错误定位口径更新为 `std::source_location` 默认填 `文件名:行号`。
- `codespec/ARCHITECTURE.md` §12.2：`Error::where` 自动定位与 `find_error_by_slug()` 说明。
- `codespec/specification/08-tooling.md` §10.1：`Error` 字段说明、构造签名与 slug 查表入口。
- 仓库根 CHANGELOG.md [Unreleased]：记录自动调用点与 slug 索引。