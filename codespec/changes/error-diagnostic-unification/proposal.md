# CHG-175 Error 与诊断载荷归一化及 Error 体量瘦身

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-175 |
| 提出日期 | 2026-12-18 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.QUALITY.CORE.STRUCTURED-ERROR.001 |
| 影响面 | 公共头 `include/aurora/core/result.h` / `include/aurora/core/diagnostics.h` 及实现 `src/aurora/core/result.cpp` / `src/aurora/core/diagnostics.cpp`（`Error` 紧凑布局、派生访问器、`ErrorOverrides` 收窄、删除 `suggestion` / `docs` / 冗余字段与辅助函数；`Diagnostic` 复用 `Error` 载荷与序列化；`Diagnostics` 增加 `Error` 重载与共用收尾入口）；`src/aurora/debug/debug_runtime.cpp`（调试快照改用统一序列化）；`src/aurora/inspector/inspector_api.cpp`（`validate` 直接由 `Error` 构造诊断）；`src/aurora/cli/args.cpp`、调用点与测试的字段/访问器迁移；文档 `codespec/specification/01-core.md`、`codespec/ARCHITECTURE.md`、`codespec/specification/08-tooling.md`、仓库根 `CHANGELOG.md`。 |

## 动机

1. **两套并行载荷字段重复**：`Diagnostic` 的 `severity` / `domain` / `kind` / `message` / `where` / `code` / `code_enum` 是 `Error` 字段的真子集，却各自独立声明、各自维护默认值与注释；`Error` 增加字段（如 `retryable`）时诊断侧不会自动跟上。
2. **两套 JSON 输出面不一致**：`Error::to_json()` 与 `Diagnostic::to_json_line()` 键集不同，`debug::diagnostics()` 又手工拼第三份键集，工具链消费三种形态，违背单一事实。
3. **上报入口繁琐**：拿着 `Result<T>` 的失败要上报时，调用方必须手工拆 `error().message` / `error().where` / `error().code` 三个字段传给 `Diagnostics::report`，既丢元数据又易漏字段。
4. **`Error` 体量过大且字段职责漂移**：每次构造错误都携带 6 个 `std::string`（`code` / `message` / `suggestion` / `docs` / `where` / `hint`）加多个元数据字段，常见错误路径也会分配/格式化整套字符串；`suggestion` 与 `hint` 双轨表达修复建议、`docs` 几乎无消费，`code` / `hint` / `where` / `domain` / `kind` / `retryable` 均可从表或调用点推导。

## 变更内容

### 载荷归一与紧凑布局

- `Error` 改为紧凑布局：仅保留 `std::string message`、`ErrorSeverity severity`、`ErrorCode code_enum` 三个对外可读字段；调用点只存 `const char*` 文件名指针与行号（不再为每条错误格式化 `where` 字符串）；可选覆写（`hint` / `where` / 未知 slug）收进按需分配的私有 `Detail`；常见错误零额外堆分配，`sizeof(Error)` 从不计尾部填充的约 200 字节压到 64 字节以内。拷贝/移动/析构改为 `result.cpp` 内实现以隐藏 `Detail` 定义并保持可拷贝。
- 删除字段并改为派生访问器：`code` 字符串字段 → `code()` 返回表内冻结 slug 的 `std::string_view`（无码时为空；未知 slug 经 `Detail` 保留原文）；`hint` 字符串字段 → `hint()` 返回覆写或表内默认 `hint_of()`；`where` 字符串字段 → `where()` 由调用点 `文件:行` 或覆写按需格式化；`domain` / `kind` / `retryable` 字段 → `domain()` / `kind()` / `retryable()` 按 `code_enum` 查生成表。默认构造保持无码、`GeneralUnknown`、`Error`、`General`、`Internal`、`retryable == false`。
- 删除 `suggestion` 与 `docs`：修复建议只保留 `hint` 单一通道（调用点特化建议经 `make_error(..., hint)` 或 `ErrorOverrides.hint` 覆盖表默认值）；`docs` 无消费方，直接移除。`ErrorOverrides` 收窄为 `{hint, where}`。
- 删除冗余函数：公开辅助 `make_error_from_table` 收为 `result.cpp` 私有实现；`detail::format_source_location` 移除；`Diagnostic::to_json_line()` 移除并由 `to_json()` 统一序列化；`Diagnostic::severity_str()` / `domain_str()` / `kind_str()` 与已废弃别名 `DiagnosticSeverity` 删除。
- `Error::to_json()` 改为直接读取派生访问器，键面固定为 `code` / `message` / `code_enum` / `severity` / `domain` / `kind` / `retryable`，`where` / `hint` 非空才输出；不再输出 `suggestion` / `docs`。

### 诊断复用与统一上报

- `Diagnostic` 改为 `struct Diagnostic final : Error`：默认构造仅把 `severity` 设为 `Warning`；新增 `Diagnostic(const Error&)` 与 `Diagnostic(Error&&)` 隐式转换构造，保留完整载荷与调用点；删除自身字段、`to_json_line()` 与三个字符串辅助函数，序列化直接继承 `Error::to_json()`。
- `Diagnostics` 新增 `report(const Error&, bool is_degraded = false)` / `warn(const Error&)` / `degraded(const Error&)` 重载；字符串路径与 `Error` 路径共用私有收尾入口 `record(Diagnostic&&, bool)`（Logger 桥接、累计与环形缓冲）。无码（`GeneralUnknown`）时按 `is_degraded` 退化 `Error` / `Warning`；表内码保留表驱动 `severity`，`Error` 直传保留其 `severity` 与覆写 `hint` / `where`。
- 字符串上报路径将已知 slug 解析为 `code_enum` 并经表注入元数据；未知 slug 保留原文（`code()` 返回原文）并按无码退化。`degraded` 的严格模式判定与 `explain_diagnostic()` 不变。
- `debug::diagnostics()` 逐条改为 `json::parse(d.to_json())` 回填快照数组，删除手工键集拼装；`Inspector::validate` 由 `Diagnostic(result.error())` 构造并仅覆写「整树验证失败按 Error 级上报」的 severity。
- 全仓调用点迁移：`.code` / `.hint` / `.where` / `.suggestion` / `.docs` 字段读写改为访问器或 `ErrorOverrides`；CLI 的 did-you-mean / allowed-values 建议在构造时作为 `hint` 传入；验证错误仍然保留其自身 `ValidationError.suggestion` 对外 JSON。

## 验收判据

- `utest_result`：`sizeof(Error) <= 64` 且 `sizeof(Diagnostic) == sizeof(Error)`；`make_error` / `make_error_raw` 的 `code()` / `hint()` / `where()` / `domain()` / `kind()` / `retryable()` 与表元数据一致；hint 覆写优先于表值、`where` 覆写优先于调用点；默认构造无码且字段中性；拷贝/移动保留 `Detail` 覆写；`to_json()` 键面与转义往返正确且不再含 `suggestion` / `docs`。
- `utest_diagnostics`：`Diagnostics::warn(err)` 后取回的诊断保留 `err` 的 message / where / code / hint / severity 与派生元数据，`to_json()` 与 `err.to_json()` 逐字一致；默认 `Diagnostic` 为 `Warning` / `General` / `Internal` 且无码 JSON 含 `"code":""`、`"code_enum":"GeneralUnknown"`、`"retryable":false`；`degraded(Error)` 保留表内 severity；未知 slug 字符串上报仍保留原始 code；`Diagnostics::warn` 等字符串调用点无需改动即可编译。
- `utest_debug_runtime` 快照条目键面与 `to_json()` 一致（含 `code_enum` / `retryable`），旧 `category` / `fix` 键不出现；`utest_inspector_api` 的 `validate` 用例 severity 与 message 断言不回归且保留真实 `domain` / `kind`。
- 全量构建通过；`ctest --preset ninja-test` 全绿（含 `check_api_schema_sync` / `check_doc_comments` / `check_naming_conventions` 等静态门禁），`format-check` 与改动 TU 的 clang-tidy 通过，`aurora_api.json` 经生成器刷新后同步。

## 回写落点

- `codespec/specification/01-core.md` §3.3 / §4.1 / §4.2：`Error` 紧凑布局与派生访问器、`ErrorOverrides` 字段、上报示例改为 `Error` 直传；`Diagnostic` 继承 `Error` 的载荷与默认值口径；统一 JSON 键面；收集器方法表补 `Error` 重载。
- `codespec/ARCHITECTURE.md` §12.2：诊断记录复用 `Error` 载荷与序列化、上报双入口共用收尾路径、`Error` 载荷内存布局。
- `codespec/specification/08-tooling.md` §10.1：`Error` 字段条目更新为访问器与统一键面。
- `codespec/CODING_STANDARDS.md` / `codespec/GUIDELINE.md`（若含旧字段示例）：同步 `code()` / `hint()` / `where()` 用法。
- 仓库根变更记录：记录 `Error` 布局与字段/函数删减、`Diagnostic` 归一化与统一 JSON 键面。