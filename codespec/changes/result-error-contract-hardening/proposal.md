# CHG-173 收口 Result / Error 契约：转义、重载歧义、异常载荷与 nodiscard

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-173 |
| 提出日期 | 2026-12-18 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.QUALITY.CORE.STRUCTURED-ERROR.001 |
| 影响面 | 公共头 `include/aurora/core/result.h`（Error 字段注释与 to_json 契约、新增 ErrorOverrides / ErrorException、make_error 重载收敛、新增 make_error_raw、Result 类级 nodiscard / unwrap 右值 / value_or / operator* / operator->、Result<void>::error 成功态断言）；`src/aurora/core/result.cpp`（to_json 改用共享 JSON 字符串转义）；新增私有头 `src/aurora/core/json/escape.h`（从 dump.cpp 抽出的转义实现，dump.cpp 与 result.cpp 共用）；生成器 `tools/gen/gen_error_codes.cpp` 与生成头 `include/aurora/core/error_codes.gen.h`（format_message 缺参断言 + 引入 aurora_assert.h）；全仓调用点从旧重载迁移到 make_error_raw + ErrorOverrides（约 700 处自定义 message 调用改走 make_error_raw，约 40 处 4/5 参调用改为具名字段），并修复 7 处被静默丢弃的 ErrorParams、5 处 format_message 缺键调用；测试 `tests/unit/utest_result.cpp` / `utest_error_codes.cpp`；构建配置 `cmake/AuroraTools.cmake`（`aurora_json` 补 log / string_util，满足 Debug 生成器链接）；文档 `codespec/specification/01-core.md`、`codespec/CODING_STANDARDS.md`、`codespec/ARCHITECTURE.md`、`codespec/specification/08-tooling.md`、`codespec/specification/06-app-platform.md`、`codespec/GUIDELINE.md`、仓库根 CHANGELOG.md。**不在本次范围**：Error 体量/布局瘦身、where 与 std::source_location 的语义重定义、Diagnostic 与 Error 的 schema 合并、Diagnostics::report 的 slug 查找优化、把 suggestion 并入 errors.toml、迁移到 C++23 std::expected / tl::expected。 |

## 动机

1. **Error::to_json() 产出的 JSON 不合法**：`src/aurora/core/result.cpp` 只转义 `"`、`\`、`\n`，消息里的 `\r`、`\t`、`\b`、`\f` 及其余 `< 0x20` 控制字符原样输出，下游严格 JSON 解析器会拒绝；而 `Diagnostic::to_json_line()` 走的是完整的 `json::dump`，同一进程存在两套转义口径。
2. **Result<void>::error() 成功态静默返回默认 Error**：与 `Result<T>::error()` 成功态抛 `std::bad_variant_access` 行为不一致，调用方漏判成功态时得到假错误码。
3. **make_error 三重载靠参数类型猜意图**：实测 `make_error(code, {})` 与 `make_error(code, "msg", {})` 有编译歧义；`(code, message, ErrorParams)` 会静默丢弃 params（全仓已有 7 处生产调用踩中）；`(code, message, "...")` 的第三个字符串落在 suggestion 而非 hint。旧 4/5 参重载还承担 40 处左右的 suggestion / docs / where 注入，不能简单删除。
4. **format_message 缺参静默保留占位符**：已扫出 5 处生产调用缺键（macOS / Wayland / X11 剪贴板），例如需要 `{detail}` 却传 `mime`、需要 `{mime}` 却传 `detail`，用户会直接看到 `{detail}` / `{mime}` 原文。
5. **unwrap() 只能拷贝且丢失结构化错误**：`Result<std::unique_ptr<T>>` 等 move-only T 无法解包；失败时抛 `std::runtime_error(message)`，`code_enum` / `suggestion` / `hint` 等结构化载荷全部丢失。`Result<T>` 也缺 `value_or` 与解引用运算符。
6. **[[nodiscard]] 漏标严重**：`clipboard.h` 等大量返回 Result 的接口未标 `[[nodiscard]]`，调用方静默忽略失败。
7. **suggestion 文档与实现漂移**：`CODING_STANDARDS.md` 仍把 suggestion 描述成所有错误必须具备的表驱动字段，而实际分工是 `hint` 表驱动默认、`suggestion` 调用点特化（CLI did-you-mean 等），文档需与 CHG-024 对齐。

## 变更内容

- `Error::to_json()` 改用 `src/aurora/core/json/escape.h` 的共享转义实现（完整 RFC 8259 字符串转义，覆盖引号、反斜杠与全部控制字符），`src/aurora/core/json/dump.cpp` 同步改用该共享实现，保持输出键序不变；`utest_result` 增加控制字符与 `json::parse` 往返用例。
- 新增 `ErrorOverrides`（`hint` / `suggestion` / `docs` / `where` 四个具名字段）与 `make_error_raw(ErrorCode, std::string message, ErrorOverrides = {})`；`make_error` 只保留模板路径单重载 `make_error(ErrorCode, const ErrorParams& = {}, std::string hint = {})`，删除 `(code, message, params, hint)` 与 `(code, message, suggestion, docs, where)` 两个靠位置/类型猜意图的重载。
- 全仓迁移旧调用点：自定义 message 的 2 参调用改 `make_error_raw(code, message)`；4/5 参 legacy 调用改 `make_error_raw(code, message, {.suggestion=..., .docs=..., .where=...})`；json pointer / sax 的 `ErrorParams{}` + hint 调用改 `{.hint = ...}`；7 处曾传 `(code, message, ErrorParams)` 的生产调用改为拼出包含路径与原因的最终 message（asset.h、loader.cpp、manager.cpp ×4、catalog_asset.cpp），不再静默丢参。
- `format_message` 在 debug 构建对缺参（含空 key）触发 `AURORA_ASSERT`（Release 保留原样输出），生成器补 include `aurora/core/aurora_assert.h`；修复 macOS / Wayland / X11 剪贴板 5 处缺键调用并更新 `utest_error_codes` 的缺参用例为 NDEBUG 条件断言。
- `Result<T>` 与 `Result<void>` 类级加 `[[nodiscard]]`；补齐 `Result<T>::unwrap() const &` / `unwrap() &&`（move-only T 可用）、`value_or`（const& 与 &&）、`operator*`（const& / & / &&）、`operator->`（const / 非 const）。
- 新增 `ErrorException : std::runtime_error`（`what()` 为 `Error::message`，`error()` 取回完整 Error，构造时 move 保存 Error）；`unwrap()` 失败改抛 `ErrorException`，兼容既有 `catch (const std::runtime_error&)`。
- `Result<void>::error()` 在成功态加 `AURORA_ASSERT(!ok_, ...)`（debug 拦截漏判，Release 保持原返回值并写入注释契约）。
- 清理类级 `[[nodiscard]]` 暴露的弃值调用（如 `AudioContext` 析构中显式 `(void)close()` 并注明理由），测试中的弃值调用改为 `AURORA_TEST_REQUIRE(...ok())`。
- `cmake/AuroraTools.cmake` 给 `aurora_json` 增加 `src/aurora/core/log.cpp` 与 `src/aurora/core/string_util.cpp`：Debug 构建下生成头 `format_message` 与 `Result<void>::error` 的内联 `AURORA_ASSERT` 会展开到 Logger，而 `gen_error_codes` / `gen_debug_api` / `gen_i18n` 只链接 `aurora_json`、不链接 aurora 库；补齐后三种生成器在 Debug 配置可链接。
- 文档回写：`01-core.md` §3.1/§3.2 补充 ErrorOverrides / make_error_raw / ErrorException / 新成员表与 suggestion-vs-hint、where 口径；`CODING_STANDARDS.md` 修正 suggestion / where 旧表述；`ARCHITECTURE.md` §12.2、`08-tooling.md` §10.1、`06-app-platform.md` 旧重载表述与 `GUIDELINE.md` 示例同步改为新入口；`CHANGELOG.md` [Unreleased] 记 Breaking / Added / Fixed / Migration。

## 验收判据

- `cmake --build build --target aurora` 成功（`-Werror` 下无弃值 / 重载歧义告警）。
- `utest_result` 新增用例通过：控制字符转义子串齐全且 `json::parse(e.to_json()).value().as_or<std::string>("message", ...)` 逐字节还原原消息；`std::move(result).unwrap()` 可解包 `std::unique_ptr`；失败 `unwrap` 抛出的 `ErrorException` 同时满足 `what() == message` 与 `error()` 保留 code_enum/suggestion/docs/where；`make_error(code, {})` 与 `make_error_raw(code, msg, {.hint=...})` 均可编译并得到预期字段。
- `utest_error_codes` 在 Release（NDEBUG）全量 ctest 中通过（缺参用例由条件断言验证保留占位符回退）；Debug 构建下 `gen_error_codes` / `gen_debug_api` / `gen_i18n` 三个生成器目标均能成功编译链接（`AURORA_ASSERT` 展开所需 Logger 符号由 `aurora_json` 一并提供）。
- 对全仓 `include/ src/ tests/ tools/ examples/` 的 `make_error(` 调用扫描：除 `ErrorCode + ErrorParams/params` 模板路径外无旧式 message 位置参数调用；`make_error_raw` 调用参数不超过 3 个。
- 生成器重跑后 `error_codes.gen.h` 仅包含断言与 include 变更，`ERROR_CATALOG.md` / `aurora_api.json` 无非预期改动；`check_change_proposals`、`check_codespec_xref`、`check_code_doc_sync`、`check_doc_comments`、`check_naming_conventions`、`check_core_layer_boundary`、`format-check` 与 ctest 全量通过。

## 回写落点

- `codespec/specification/01-core.md` §3.1 / §3.2 / §3.3：Error 字段与构造入口、Result 成员表、unwrap / ErrorException / nodiscard 契约。
- `codespec/CODING_STANDARDS.md` §1 / §4 / §6.9：suggestion 与 hint 的分工、where 口径、错误 JSON 字段说明。
- `codespec/ARCHITECTURE.md` §12.2：Error 字段说明、make_error_raw、unwrap 抛 ErrorException。
- `codespec/specification/08-tooling.md` §10.1：Error 字段、to_json 字段、make_error_raw 说明。
- `codespec/specification/06-app-platform.md` §8.8.20：客户端身份错误构造由旧覆写重载改为 make_error_raw 的描述修正。
- `codespec/GUIDELINE.md` net HTTP 示例：make_error 自定义 message 改 make_error_raw。
- 仓库根 CHANGELOG.md [Unreleased]：Breaking / Added / Fixed / Migration。