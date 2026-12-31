# 核心基础层（core）

> 覆盖 `include/aurora/core/`（38 个头文件）与根级 `todo.h`、`commands.h`。
> 本文件是错误、诊断、日志、异步底座、基础几何类型与 JSON 值容器的**唯一权威**；错误码全量清单见 [`ERROR_CATALOG.md`](../ERROR_CATALOG.md)（生成物），编码层面的错误写法规则见 [`CODING_STANDARDS.md`](../CODING_STANDARDS.md#1-错误处理) §1。

---

## 1 模块范围

| 关注点 | 头文件 |
|:---|:---|
| 几何与尺寸意图 | `types.h`、`dimension.h`、`transform.h`、`math.h` |
| 颜色 | `color.h`、`color_space.h` |
| 错误与结果 | `result.h`、`error_codes.h`、`error_codes.gen.h` |
| 诊断与降级 | `diagnostics.h`、`strict_mode.h`、`aurora_assert.h` |
| 日志 | `log.h`、`debug.h` |
| 异步底座 | `thread_pool.h`、`thread.h` |
| 时间与周期 | `time.h`、`duration.h`、`event_stream.h`、`file_watcher.h` |
| 文本与编码 | `utf8.h`、`string_util.h`、`directionality.h`、`unicode_width.h` |
| 平台与能力查询 | `platform.h`、`enums.h`、`native_surface.h` |
| 无障碍（a11y） | `accessibility.h`（角色 / 动作 / 节点 / 事件 / 设置等纯数据类型与指针级钩子）、`a11y_types.h`（状态 / 取值域 / 选区值类型）、`a11y_provider.h`（桥抽象与注册表）、`a11y_text.h`（UTF-8 ↔ UTF-16 偏移映射） |
| JSON 值容器 | `json.h`（公共轻头；实现位于 `src/aurora/core/json/`，契约见 §9） |
| HTTP 头集合 | `headers.h`（大小写不敏感、同名保序多值的头表值类型，契约见 §10） |
| URL 值类型 | `url.h`（解析即规范化的 URL / 相对引用 / 百分号编解码 / 查询参数多值表，契约见 §11） |
| 其他 | `image.h`、`font.h`、`literals.h`、`version.h` |

根级头文件：`aurora.h`（唯一入口）、`aurora_fwd.h`（仅前向声明，供只需指针/引用的编译单元降低包含成本）、`aurora_pch.h`、`commands.h`、`todo.h`、`imperative.h`（命令式逃生舱：就地执行一段命令式代码块）。（原根级 `test_helpers.h` 已迁至 `tests/support/test_helpers.h`，定位为仓库私有测试设施，退出公共 API 与 `aurora_api.json`）

---

## 2 几何与尺寸意图

### 2.1 基础结构

定义于 `include/aurora/core/types.h`。

| 结构 | 字段 / 方法 |
|:---|:---|
| `Point` | `x`、`y`（`types.h`） |
| `Size` | `width`、`height`；`Size::infinity()` 表示不限制；`has_finite_width()` / `has_finite_height()` 逐轴判定有限性（非 NaN、非 ±inf），`is_finite()` 委托二者（两轴均有限才为真）；单轴布局判定一律用对应轴谓词，不得拿 `is_finite()` 代替（`types.h`） |
| `Rect` | `origin: Point`、`size: Size`；`right() = x + w`，`bottom() = y + h`（`types.h`） |
| `EdgeInsets` | `left` / `top` / `right` / `bottom`；`horizontal()` = 左右之和，`vertical()` = 上下之和（`types.h`） |

### 2.2 Length：尺寸意图

`Length` 表达「控件想要的尺寸」，由 AI 直接写在 `width` / `height` 属性上（`types.h`）。

```cpp
struct Length {
    LengthKind kind = LengthKind::WrapContent;
    float      value = 0.0F;   // Fixed：像素；Fraction：比例（0~1）
};
```

`LengthKind`（`types.h`）是**四个无参枚举值**，尺寸数值存放在 `Length::value` 中：

| 枚举值 | 语义 | 约束求解 |
|:---|:---|:---|
| `WrapContent` | 按内容决定 | `max` = 父剩余空间 |
| `Expand` | 填满父级可用空间 | `min = max = parentSize` |
| `Fixed` | 精准固定尺寸 | `min = max = value` |
| `Fraction` | 占父级比例 | `min = max = parent × value`，`value ∈ [0,1]` |

静态工厂：`Length::wrap()` / `expand()` / `fixed(px)` / `ratio(f)`。`fixed()` 与 `ratio()` 带 `AURORA_ASSERT` 边界校验。

### 2.3 强类型尺寸工厂

定义于 `include/aurora/core/dimension.h`，全部工厂位于 `namespace aurora` 内（`dimension.h`）；`au` 是 `aurora` 的推荐别名，因此 `au::px(...)` 等写法直接可用。

| 工厂 | 等价 |
|:---|:---|
| `px(float)` | `Length::fixed(v)` |
| `dp(float)` | `Length::fixed(v)`（当前实现与 `px` 同义） |
| `percent(float)` | `Length::ratio(fraction)` |
| `fill()` | `Length::expand()` |
| `auto_length()` | `Length::wrap()` |

用户字面量：`operator""_px`、`operator""_dp`（`long double` 与 `unsigned long long` 两个重载）。

### 2.4 Constraints：布局约束

```cpp
struct Constraints {
    Size min;
    Size max = Size::infinity();
    bool loose_width = false;   // 该轴上限只是「按需剩余空间」，非父级既定槽位
    bool loose_height = false;
    auto constrain(const Size& s) const noexcept -> Size;  // 逐轴 clamp 到 [min, max]
};
```

`operator==` 逐字段比较（含 `loose_*`），用作布局缓存键。`min ≤ max` 逐轴成立是布局求解的前提不变量；畸形区间（`min > max`，可由反序列化 / 派生构造产生）在 `constrain()` 中按该轴有效上界抬到 `min` 降级处理（结果稳定为 `min`），不走 `std::clamp` 的前置条件违例路径。

`loose_width` / `loose_height` 是上限的**供给性质**标注，由 `FlexLayouter` 在给孩子施加约束时写入（语义与 Flutter 对照见 [`03-layout-render.md`](03-layout-render.md#23-两阶段布局协议) §2.3）：`true` 轴的 `max` 只表示「还能给你这么多」，因此「展开自身占满父级」的修饰（`Modifier::align`）必须跳过该轴，否则会吞掉同轴兄弟的空间；纯几何 clamp（`constrain`）与 `fill_max_*` 不看该标记。

---

## 3 错误与结果

### 3.1 Error

`Error`（`core/result.h`）是结构化错误值，采用紧凑布局（`sizeof(Error) <= 72`，64 位平台当前实测 72 字节），只暴露三个可读字段，其余信息按需派生：

- 公开字段：`message`（人类可读描述）、`code_enum`（编译期枚举码，默认 `GeneralUnknown`）、`severity`（严重级，表驱动填充，默认 `Error`）。
- 派生访问器：`code()` 返回表内冻结 slug 的 `std::string_view`（无码为空；未知 slug 保留调用方原文）；`domain()` / `kind()` / `retryable()` 按 `code_enum` 查生成表；`hint()` 按 `Detail::hint` → `static_hint_` → 表内默认 `hint` 的优先级返回修复提示；`where()` 返回调用点 `文件名:行号` 或显式覆写（按需格式化）。
- 内部存储：调用点只保存静态文件名指针与行号，可选覆写（`hint` / `where` / 未知 slug）收进按需分配的私有 `Detail`；新增 `std::string_view static_hint_` 保存指向静态存储期的候选提示（如 `enum_hint_view<E>()`），不触发 `Detail` 分配。拷贝保留 `Detail` 与 `static_hint_`；移动后被移走对象回到中性状态且 `static_hint_` 清空、`hint()` 为空。`sizeof(Error)` 64 位基线为 72 字节。

构造入口分工：

- `make_error(code, params = {}, hint = {}, loc = std::source_location::current())`：模板路径。按 `errors.toml` 的 `message_tpl` 渲染 `message`，缺占位符参数在 debug 构建触发 `AURORA_ASSERT`（Release 保留占位符原文）；`hint` 非空时覆盖表内默认修复提示；`loc` 记录调用点位置。
- `make_error_raw(code, message, overrides = {}, loc = std::source_location::current())`：自定义消息路径。调用方给出最终 `message`，其余表元数据照常填充；可选字段经 `ErrorOverrides{.hint, .where}` 具名传入，空 `hint` 回退表默认值，空 `where` 回退调用点 `文件名:行号`。两者分离，避免自定义消息与模板参数混传到同一重载产生歧义或静默丢参。
- `make_error_static_hint(code, static_hint, loc = std::source_location::current())`：无占位符消息模板（如 `"Bad enum"`）专用；`static_hint` 必须指向字符串字面量或 `inline constexpr` 静态存储（生命周期不短于该 `Error` 的全部拷贝），直接写 `static_hint_` 而不分配 `Detail`、不构造堆字符串。`format_message` 对参数表做线性 `string_view` 匹配，避免按 key 临时构造 `std::string`。

`find_error_by_slug(slug)` 通过生成期按 slug 排序的索引表做 O(log N) 查找并返回对应的 `const ErrorMeta*`（未知返回 `nullptr`）；`Diagnostics` 的 code 元数据注入与 `explain_diagnostic()` 均走该入口，不再线性扫描 `AURORA_ERROR_TABLE`。

`domain()`（`ErrorDomain`）答「去哪个子系统排查」、`kind()`（`ErrorKind`）答「坏了什么、因此下一步做什么」，两轴正交且互不派生；维度定义与取值清单见 [`ARCHITECTURE.md`](../ARCHITECTURE.md#123-分类维度) §12.3。

其中 `retryable()` 是**声明性**标记，只回答「同一输入重跑一次是否可能换到不同结果」，**不**回答「这次该不该重试」。后者由调用方结合幂等性、退避预算与 `error_class_of()` 的归因档共同决定（网络侧的判据与算式见 [`088-net-core.md`](06-app-platform/088-net-core.md#88-socket-操作层auroranet) §8.8.x）；库内唯一按此合成的判定是 `net::detail::should_retry_error()`。

`Error::to_json()` 输出单行 JSON，字符串字段做完整 RFC 8259 转义（引号、反斜杠与全部控制字符，与 `json::dump` 共用实现）；`code` / `message` / `code_enum` / `severity` / `domain` / `kind` / `retryable` 恒输出，`where` / `hint` 非空才输出；不再输出 `suggestion` / `docs`。其中 `code_enum` 为枚举成员名，`severity` / `domain` / `kind` 来自 `severity_slug` / `domain_slug` / `kind_slug` 的小写线名，两者来源分离；`ErrorCode` / `ErrorDomain` / `ErrorKind` / `ErrorSeverity` 不提供非模板 `to_string` 重载。

错误码的**单一声明源**是 [`errors.toml`](../errors.toml)，由 `cmake/aurora_gen_error_codes.cmake` 在 CMake configure 阶段生成 `error_codes.gen.h`、`enum_traits.gen.h`（4 个错误枚举的 `EnumTraits` 特化）、[`ERROR_CATALOG.md`](../ERROR_CATALOG.md) 与 `aurora_api.json` 的 `error_codes` 段。新增或修改错误码只改 `errors.toml` 后重跑 CMake configure，不手改产物；`GeneralInvalidEnumValue` 提供 `"Bad enum"` 消息模板与 `"Use one of the declared enum member names"` 表内兜底提示。

### 3.1.1 枚举字符串契约（`SPEC.API.STRONG-TYPES.001`）

- 公开 `enum class` 的**唯一线格式**是 C++ 成员名（如 `"Bold"` / `"BottomCenter"` / `"Underline | LineThrough"`）：`aurora::to_string(E)` 对普通枚举返回 `std::string_view`（`constexpr`、`noexcept`，越界值返回空视图），对 flags 枚举返回 `std::string`（`" | "` 连接、零值 `"None"`、脏位返回空串）。
- `aurora::from_string<E>(std::string_view) -> Result<E>` 只接受精确成员名；普通枚举区分大小写并拒绝数字串 / 旧小写 / kebab 线名；flags 按 `" | "` 拆分、拒绝空段与 `None | X` 混合。失败返回 `make_error_static_hint(ErrorCode::GeneralInvalidEnumValue, detail::enum_hint_view<E>())`，`hint()` 为 `"Expected one of: ..."`，构造路径零 `Detail` 分配、零堆字符串分配；调用方可用 `ok()` 判错或 `value_or(fallback)` 取回落值。
- 登记宏：`AURORA_ENUM_STRINGIFY(TYPE, TYPE::Member, ...)` 用于普通枚举，`AURORA_ENUM_STRINGIFY_FLAGS` 用于 flags 枚举（全库 4 个：`TextDecoration` / `ClipboardEventKind` / `AccessibilityAction` / `ModifierKey`）；flags 必须含零值成员 `None`，非零成员为互不重叠的单比特值。宏登记须位于 `namespace aurora` 内、与枚举定义处于相同条件编译块，类型参数写在 `aurora` 下的相对限定路径（子命名空间 `net::http::Method`、嵌套类 `SvgShape::Kind`）。13 个私有 / `detail` 枚举不登记 `EnumTraits`。
- `aurora::json::Type` 已改名 `aurora::JsonType`（同时登记 `EnumTraits<JsonType>`）；`KeyCode` 成员名使用 `Keypad*`（102 项），而 `key_name()` 的快捷键线名与 `key_code_from_name()` 保持原字符串契约。`aurora::asset::asset_kind_text`、`cli::cli_value_kind_text` 分别承载资产清单与 CLI schema 的 kebab 线名，不覆盖泛型 `to_string`。
- `PropCodec<E>` 的枚举特化统一继承 `detail::EnumPropCodec<E>` 基座（`AURORA_PROP_ENUM_CODEC(E)`，22 个特化：`props.h` 15 + `button.h` 2 + `divider.h`/`web_view.h`/`drawer.h`/`splitter.h`/`toast.h` 各 1），提供 `type_text`/`cpp_qualifier`/`is_flags`/`json_text`/`enum_names`/`to_json`/`validate`，不提供宽容 `from_json`。枚举属性写路径校验失败时 `Diagnostics::degraded(checked.error(), {.where = entry.name})` 拒写并保留静态候选 hint。

### 3.2 Result\<T\>

`Result<T>`（`core/result.h`）是值语义的成功/失败二选一，构造 `Result(T value)` 与 `Result(Error err)` 均为隐式。`Result<T>` 与 `Result<void>` 均为类级 `[[nodiscard]]`：调用方必须检查返回值，确需显式丢弃时写 `(void)` 并注明理由。

| 成员 | 签名 |
|:---|:---|
| `ok()` | `[[nodiscard]] auto ok() const -> bool`（`result.h`） |
| `operator bool` | `explicit operator bool() const`（无 `[[nodiscard]]`，`result.h`） |
| `error()` | `[[nodiscard]] auto error() const -> const Error&`（`result.h`） |
| `value()` | `const T&` 与 `T&` 两个重载（`result.h`） |
| `unwrap()` | `[[nodiscard]] auto unwrap() const & -> T`（失败抛 `ErrorException`，携带 Error 拷贝）与 `[[nodiscard]] auto unwrap() && -> T`（失败 move Error，成功 move 出值，支持 move-only `T`） |
| `value_or()` | `[[nodiscard]] auto value_or(T fallback) const & -> T` 与 `&& -> T`（成功取值 / move，失败回退） |
| `operator*()` | `[[nodiscard]] auto operator*() const & -> const T&` / `& -> T&` / `&& -> T&&`（失败抛 `std::bad_variant_access`） |
| `operator->()` | `[[nodiscard]] auto operator->() const -> const T*` / `-> T*`（失败抛 `std::bad_variant_access`） |

失败态调用 `unwrap()` 抛 `ErrorException`（`core/result.h`，继承 `std::runtime_error`）：`what()` 等于 `Error::message`，`error()` 返回完整的 `const Error&`，既有 `catch (const std::runtime_error&)` 保持兼容；`unwrap()` 仅用于不可恢复场景，业务边界仍以 `ok()` 分支处理。

`Result<void>` 为特化（`result.h`），提供 `ok()` / `error()` / `operator bool`，**不提供** `value()` 与 `unwrap()`。成功态调用 `Result<void>::error()` 属契约违例：debug 构建触发 `AURORA_ASSERT`，Release 返回默认构造 `Error`（调用方只应在 `!ok()` 分支读取）。

`Result<T>` 是成功/失败二态的唯一载体，公共 API 一律返回它；不再提供第二套等价的二态包装类型——同义并存只会让读者在两条出口间做无谓选择。

**常见误写**：`Result` **没有** `is_ok()` 成员。判成功一律用 `ok()` 或 `if (r)`。

### 3.3 使用约定

失败是值，不是异常：涉及外部输入（反序列化、文件、构造工厂）的函数返回 `Result<T>`，调用方必须先判 `ok()` 再取 `value()`。构造错误优先用表模板 `make_error(code, params)`；需要调用方拼接最终 message（如附带路径或底层库原文）时用 `make_error_raw(code, message, ErrorOverrides{...})`，不要为了覆写 message 绕过表元数据。`unwrap()` / `operator*()` / `value_or()` 属不可恢复或兜底场景的便捷入口，业务边界仍应显式分支处理 `Error`。

```cpp
auto restored = au::serialization::from_json(json);
if (!restored.ok()) {
    au::Diagnostics::report(restored.error());
    return;
}
auto widget = restored.value();
```

---

## 4 诊断与降级

### 4.1 Diagnostic

`Diagnostic`（`core/diagnostics.h`）是库在「输入非法 / 部分代码缺失」时产出的结构化记录，而非崩溃或白屏。它直接继承 `Error`（`struct Diagnostic final : Error`），不再声明独立字段：

- 默认构造：仅把 `severity` 设为 `Warning`，其余元数据取零值哨兵 `ErrorCode::GeneralUnknown` 那一行的中性值（`General` / `Internal`），不引入第三种 `(domain, kind)` 组合。
- `Diagnostic(const Error&)` / `Diagnostic(Error&&)`：由结构化错误构造，保留 `message` / `code` / `where` / `hint` / `severity` 与全部表驱动元数据。
- 序列化直接继承 `Error::to_json()`（统一键面，不再有单独的 `to_json_line()`）；字段读取使用 `Error` 的公开字段与派生访问器。

修复指引只有一个来源：[`errors.toml`](../errors.toml) 的 `hint`（或 `Error` 携带的调用点覆写），经 `explain_diagnostic()` 出码。诊断记录**不携带**独立的修复载荷——库只上报错误信息与机器码，代调用方决定怎么修会把「库知道你的代码」这一不存在的前提写进契约。

### 4.2 Diagnostics 收集器

`Diagnostics`（`core/diagnostics.h`）是全局诊断收集器，单线程 UI 无需加锁。

`DiagnosticContext`（`core/diagnostics.h`）是字符串上报的具名上下文聚合：`where`（位置或控件类型名，空为未指定）与 `code`（冻结错误码 slug），经指定初始化 `{.where = "layout", .code = "render-degraded"}` 传入。视图不拥有：上报调用同步把内容复制进 `Error` / `Diagnostic` 字段，不跨调用持有视图。字符串重载不再接受按位排列的多个 `string_view` 与 `is_degraded` 布尔。

| 方法 | 说明 |
|:---|:---|
| `report(message, context = {})` | 字符串普通上报路径（等价 `warn(message, context)`）：元数据由 `context.code` 经 `find_error_by_slug()` 表驱动注入，未知 slug 保留原文；`code` 为空或未知且无表项时退化为 `Warning` / `General` / `Internal`，日志走 Warn。降级路径须显式调用 `degraded` |
| `report(error, is_degraded = false)` | 结构化路径：保留 `Error` 的 `message` / `code` / `where` / `hint` / `severity` 与派生元数据；仅当 `code_enum == GeneralUnknown` 时按 `is_degraded` 退化 severity。与字符串路径共用内部收尾入口 `record()` |
| `warn(message, context = {})` / `warn(error)` | 便捷：普通警告（字符串或结构化 `Error` 重载） |
| `degraded(message, context = {})` / `degraded(error)` | 便捷：降级渲染（字符串或结构化 `Error` 重载）。严格模式下升级为硬失败；字符串入口无数值布尔参数 |
| `take()` | 取出并清空累计诊断（测试 / 工具用） |
| `count()` | 当前累计诊断数 |
| `get_last_diagnostics()` | 最近诊断环形缓冲（上限 `AURORA_RECENT_CAP` = 64） |
| `explain_diagnostic(code)` | slug → 人类可读解释，两个重载（字符串 / `ErrorCode`）；这是修复指引的唯一出口 |

### 4.3 严格模式

`StrictMode`（`core/strict_mode.h`）取值 `Off`（默认）与 `On`。`On` 时 `Diagnostics::degraded` 升级为硬失败，用于 CI 把「降级渲染 / 深度超限」这类本应容忍的问题变为构建阻断。

- 推荐入口是 `Application` 上下文：`au::App().strict_mode(au::StrictMode::On).run(...)`；`Application` 另提供 `set_strict_mode()` / `strict_mode()`（`app/application.h`）。
- 无 App 上下文的场景（单元测试）用线程级全局开关 `aurora::set_strict_mode(m)` / `aurora::strict_mode()`；该状态是 `thread_local`，避免多线程竞争。
- 硬失败经 `on_strict_failure(message)` 执行：先 `AURORA_LOG_FATAL`，再调用注入的 handler（若有），最后 `std::terminate()`。它**不依赖** `AURORA_ASSERT`，因此 Release / `NDEBUG` 构建同样被阻断。
- 测试可注入 handler 拦截硬失败：`aurora::set_strict_failure_handler(h)`，传空恢复默认。

### 4.4 校验入口

`au::validate(root, max_depth = 64) -> Result<bool>`（`app/validate.h`）把空子节点、深度超限、未知类型报告为结构化 `Error`。子节点合法性是**运行时校验**：容器统一接受任意 `Node`，无编译期白名单。

---

## 5 日志

### 5.1 级别与格式

`LogLevel`（`core/log.h`）取值 `Trace` / `Debug` / `Info` / `Warn` / `Error` / `Fatal`；短标签由 `log_level_label()` 映射为 `TRC` / `DBG` / `INF` / `WRN` / `ERR` / `FTL`。

统一行格式：

```text
[YYYY-MM-DD HH:MM:SS][LEVEL][module@threadId filename:line] > content
```

### 5.2 Logger

`Logger`（`core/log.h`）是单例，默认级别 `Info`，默认输出到 stderr。日志输出（`log` / `raw`）可从多线程并发调用：时间戳经平台线程安全变体（`localtime_s` / `localtime_r`）换算，行内以 threadId 区分来源；配置面（`set_level` / `set_sink` / `set_enabled` / `set_raw_sink`）仅限启动期（首次并发日志前）调用，与并发日志同时调用为数据竞争，外部 sink 回调的线程安全由调用方保证。

| 方法 | 说明 |
|:---|:---|
| `instance()` | 取得全局唯一实例 |
| `set_level(LogLevel)` / `level()` | 设置 / 读取最低输出级别（低于阈值被丢弃） |
| `set_sink(LogSink)` | 重定向输出目标，传 `nullptr` 恢复默认 stderr |
| `set_enabled(bool)` / `is_enabled()` | 全局开关，禁用后静默丢弃 |
| `log(file, line, level, category, message)` | 记录一条日志（供宏调用） |
| `raw(category, message)` | 无前缀纯文本输出通道 |
| `set_raw_sink(LogSink)` | 设置 raw 通道目标，传 `nullptr` 恢复默认 stdout |

**`raw` 与诊断日志的区分**：`raw` 不过级别阈值、不加时间戳/级别/分类前缀，直接写 stdout，用于「程序产品」输出——CLI 的 JSON 结果与 usage、benchmark 表格、LSP/MCP 的 stdio 线协议帧。诊断、错误、警告一律走 `AURORA_LOG_*` 系列。

### 5.3 宏家族

定义于 `core/log.h`。

| 宏 | 级别 |
|:---|:---|
| `AURORA_LOG_TRACE(category, ...)` | Trace |
| `AURORA_LOG_DEBUG(category, ...)` | Debug |
| `AURORA_LOG_INFO(category, ...)` | Info |
| `AURORA_LOG_WARN(category, ...)` | Warn |
| `AURORA_LOG_ERROR(category, ...)` | Error |
| `AURORA_LOG_FATAL(category, ...)` | Fatal |
| `AURORA_LOG_RAW(category, ...)` | 无前缀，走 `Logger::raw`，始终输出 |

消息支持任意数量的类型安全可变参数，按 `operator<<` 折叠拼接；宏自动附加 `file:line`。

**硬规则**：项目中禁止直接使用 `std::cout` / `std::cerr` / `printf` / `fprintf` / `puts`。唯一允许直接触达标准输出的是 `src/aurora/core/log.cpp` 内的 sink 实现。`tools/`、`examples/`、`tests/` 中的遗留诊断打印经 `AURORA_TEST_PRINTF` / `AURORA_TEST_PRINTF_ERR` 桥接。

`init_console()`（Windows 生效，其它平台空实现）把控制台切到 UTF-8 代码页；`Logger` 首次使用时亦会自动触发。

---

## 6 异步执行底座

### 6.1 ThreadPool

`ThreadPool`（`core/thread_pool.h`）是有界线程池，析构时 stop + join，无悬挂线程。

| 成员 | 说明 |
|:---|:---|
| `explicit ThreadPool(worker_count = default_worker_count(), force_deferred = false)` | 构造并启动 worker；传 0 回落默认值；`force_deferred=true` 任意平台显式开延迟排空模式 |
| `default_worker_count()` | `hardware_concurrency()`，下限 2 |
| `worker_count()` | 当前 worker 线程数（deferred 模式恒为 0） |
| `is_deferred()` | 是否处于「任务只入队、由宿主 `pump()` 排空」的延迟模式 |
| `pump() -> std::size_t` | 延迟模式专用：在**当前线程**执行至多「进入时已入队」的任务（新入队留待下次，防饿死宿主帧），返回实际执行数；非 deferred 恒 0 |
| `pending_count()` | 当前排队未执行任务数（近似值，仅供诊断） |
| `execute(std::function<void()>)` | fire-and-forget，异常在 worker 内被捕获，不向外传播 |
| `submit(F&&) -> std::future<R>` | 提交并返回 future，异常经 future 传播 |
| `default_pool()` | 进程级默认池（Meyers 单例），`au::async` 与协程均经它调度 |

拷贝与移动均被删除。

**延迟排空（deferred）模式**：`AURORA_COMPILE_TIME_DEFERRED` 仅在 Emscripten 且未启用 pthreads（`__EMSCRIPTEN_PTHREADS__` 未定义）时为 true——浏览器单线程下 `std::thread` 不可用，池不启动 worker，任务只入队，由宿主在安全点 `pump()` 于当前线程排空。宿主接线点是 `Application::step_frame()` 的**帧尾**（`pump_deferred_work()`，见 [`02-application-scene-2.md`](06-app-platform/02-application-scene-2.md#24-多窗口) §2.4），刻意**不放在 `present()` 上屏路径**：空闲帧被脏区决策整段跳过就没有 present，挂那里会让续体饿死。故 `au::async` / 协程续体在浏览器下随帧回写、不开线程也不丢任务；真并行经构建开关 `AURORA_ENABLE_WASM_PTHREADS`（`-pthread`，见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md)）回到普通 worker 池语义，但宿主页面须跨源隔离（该开关的取舍与前提同条）。注意：deferred 下 `submit()` 的 `future.get()` 不可与 `pump()` 同线程互等（会自锁），消费续体应经 `Task::then` / 协程或帧尾泵。deferred 池析构同样排空剩余队列，与 worker 池「drain-until-empty」语义对齐。`is_deferred()` 是运行期口径的唯一查询面（消费者勿散写 `#ifdef`）。

### 6.2 使用约定

禁止裸 `std::thread` 执行后台工作，也禁止在 `on_click` 等 UI 回调中直接阻塞。所有耗时操作经 `au::async` / `au::co_async` 提交到默认池（契约见 [`02-state.md`](02-state.md#5-异步与协程) §5）。

`core/thread.h` 提供单线程 UI 契约的配套守卫：`MainThreadOnly<T>`（`thread.h`）包装一个值，debug 下断言读写均发生在构造它的线程，模板参数 `Check = false` 时为零开销特化（不存 owner 线程、不断言）；宏 `AURORA_MAIN_THREAD` 为函数标注「必须在主线程调用」（clang `annotate` 属性，供静态分析 / 文档工具识别；GCC 下为 no-op，运行期契约仍由 `MainThreadOnly` 兜底）。

---

## 7 其他基础能力

| 头文件 | 能力 |
|:---|:---|
| `color.h` | `Color` 结构（`color.h`）与具名颜色（`aurora::colors` 子命名空间），加全库唯一的感知亮度对：`relative_luminance` / `contrast_ratio`（WCAG 2.x 定义，sRGB 线性化后加权求和 / 亮度商；**alpha 不参与**，半透明层的对比度只在合成之后有定义）。阈值不在函数里——3:1 / 4.5:1 是「哪一类配对」的属性，判档见 [`07-environment-modifier.md`](07-environment-modifier.md#51-主题值对象与角色集) §5.1；无障碍配对断言、色角色对比度门禁与派生实现共读这一份，不得另写第二套公式 |
| `time.h` / `duration.h` | 时间表示与时长 |
| `event_stream.h` | 事件流 |
| `file_watcher.h` | 文件监听 |
| `utf8.h` / `string_util.h` | UTF-8 处理与字符串工具 |
| `platform.h` | 编译期平台 / 架构 / 能力宏探测（零运行时成本） |
| `enums.h` | 跨模块共享枚举 |
| `image.h` / `font.h` | 图像与字体的基础类型（具体能力见 [`03-layout-render.md`](03-layout-render.md)） |
| `version.h` | 库版本 |
| `accessibility.h` | 无障碍基础（语义树 / 事件 / 设置；详见 §7.2） |
| `unicode_width.h` | Unicode 码点占位格数判定（详见 §7.3） |
| `todo.h`（根级） | `au::TODO` 占位回调 |

`EventStream<T>`（`event_stream.h`）的 `emit()` 在派发前快照订阅 id，逐项取当前回调副本调用：回调内退订自身或他人不会使迭代器失效，尚未轮到的订阅被退订则本轮跳过，回调内新增的订阅留到下一次 `emit` 生效。

`UtfOffsetMap`（`a11y_text.h`）的 `advance_utf8()` 起点一律向下夹紧到所属码点起点（含 `count == 0`），越过串尾返回文本字节长度；映射只保存文本视图，调用方须保证文本在其生命周期内存活不变。`expand_to_unit(Word)` 采用零分配双指针扫描，不构造临时 `UtfOffsetMap`。

### 7.1 au::TODO

`au::TODO`（根级 `todo.h`）是占位回调，用于标记尚未实现的事件处理——编译通过，运行时触发时经 `Diagnostics::warn("TODO", {.where = what})` 输出警告。它是占位回调而非错误码。

```cpp
auto btn = au::Button(au::ButtonProps().set_label("OK"));
btn.set_on_click(au::TODO("handle_click"));   // 编译通过，运行时留可读警告
```

### 7.2 无障碍基础（a11y）

无障碍能力按**依赖方向**分居两层：`core/` 提供平台中立的**类型与指针级钩子**，需要遍历控件树的构建与快照逻辑落在 `widget/`（见 [`04-widget.md`](04-widget.md#1-模块范围) §1）。以下四头全部**平台中立**（不含任何平台头，不依赖 GUI 后端）：

| 头文件 | 内容 |
|:---|:---|
| `accessibility.h` | 角色（`AccessibilityRole`）、动作（`AccessibilityAction` / `AccessibilityActionRequest`）、节点（`AccessibilityNode`）、事件（`AccessibilityEvent` / `AccessibilityEventKind`）、设置（`AccessibilitySettings`）、语义裁剪（`apply_semantic_pruning`）、默认动作（`default_actions`）。角色类型与默认动作在 core，角色值由 `Widget::accessibility_role()` 自声明（基类默认 `Generic`），core 不按 `type_name()` 推断。**只以指针持有 `Widget`**（前置声明），树遍历入口见 `widget/a11y_tree.h` |
| `a11y_types.h` | 纯值类型：`AccessibilityState`（13 位状态集）、`AccessibilityRange`（min/max/step/value）、`AccessibilityTextSelection`（UTF-8 字节半开区间）、`AccessibilityScrollRange`（min/max/position + `viewport`/`content` 两量，供 UIA `get_VerticalViewSize` 算「可见内容占全部内容的百分比」）。另含平台中立纯函数 `compute_vertical_view_size(range) -> double`（`viewport/content×100` 夹到 `[0,100]`；无跨度/不支持滚动报 100）——UIA provider 与三桥共用的唯一真源，便于脱离 COM 做三桥单测 |
| `a11y_provider.h` | 桥抽象 `a11y::Provider` + 进程级 `a11y::detail::ProviderRegistry`（注册 / 广播 / 注销） |
| `a11y_text.h` | `UtfOffsetMap`（UTF-8 ↔ UTF-16 偏移换算，代理对按码点起点夹取）、`utf8_to_utf16` / `utf16_to_utf8`、`TextUnit` / `expand_to_unit` |

**语义树节点（`AccessibilityNode`）** 在既有 `role / name / value / hint / bounds / actions` 之外新增：

| 字段 | 说明 |
|:---|:---|
| `id` | `Widget::runtime_id()` 取值——进程级原子自增、构造时分配、生命周期内恒定。**不用**路径字符串（虚拟化列表复用 / 重排下不稳定）也不用指针值（无跨事件可比性） |
| `state` | `AccessibilityState` 位集 |
| `range` | `std::optional<AccessibilityRange>` |
| `level` | `std::optional<int>`，标题层级（文档结构导航用） |
| `is_control` / `is_content` | 裁剪结论：是否进入平台的「控件视图」/「内容视图」 |
| `stable_key` | 宿主经 `Widget::set_stable_key()` 声明的**跨重建**稳定键（对标 HTML `id`；空 = 未设） |
| `labelled_by` | 名字来源的**键**（`Widget::set_labelled_by()`，对标 `aria-labelledby`；空 = 未声明） |
| `labelled_by_id` | 上述键在**本次投影内**解析出的目标 `id`（0 = 未声明 / 未命中 / 环上 / 目标无名）；三桥据此投影关系 |

新增字段一律带默认成员初始化，且**追加在既有字段之后**——既有聚合初始化与序列化面零变化。

`id` 与 `stable_key` 是**两套身份**，各司其职、不可互替：`id = runtime_id()` 进程级自增、重建即变，是平台侧元素句柄（事件目标、缓存键）；`stable_key` 由宿主命名、跨重建不变，是**宿主持久引用**的唯一合法形式（`labelled_by` 只能引它，否则同名重排的树一对不上）。

**名称回退链（对标 ARIA accessible name computation）**：**引用式标签关联**（宿主经 `Widget::set_labelled_by()` 声明，对标 `aria-labelledby`）→ `explicit_accessibility_label()`（宿主经 `Widget::set_accessibility_label()` 声明，对标 `aria-label`）→ `accessibility_label()` 覆写（`Button` 取 label、`Text` 取内容…）→ （`Text` / `TextInput` 角色）控件文本 / 取值 → **兄弟标签关联** → **唯一文本子节点**之标签。第 2–6 级求值实现在 `a11y_tree.h` 的 `detail::resolve_accessibility_name`，与上述顺序逐字一致；**引用式关联**一级**不在**该函数内求值（见下）。

- **兄弟标签关联**（`detail::sibling_label_name`）是**几何启发式**：同容器直接子节点中取与本控件「垂直重叠 + 水平相邻（间隙 ≤ 12 DIP）」的最近文本兄弟，且只对 `Checkbox` / `Switch` / `Slider` 三种角色生效；未绘制、无父、纵向堆叠（`Column { Slider, Text }`）一律不命中——**宁可不念也不猜错**。
- **唯一文本子节点**只在该子树恰有一个 `Text` / `RichText` / `Label` 子节点时生效（多个候选即弃权，避免把整段内容拼成名字）。
- 标签来源（兄弟级与子节点级各读一段文本）统一走 `detail::declared_label`，故「钩子覆写取到名的控件」与「显式声明取到名的控件」互为可用的标签来源，两条路同源。
- `set_accessibility_label(std::string)` 返回 `Widget &`（可链式），键名 `accessibility_label` 随基类 props 往返（**未声明不写键**，空串语义是「撤除声明、回落回退链」而非「名字为空」）；同值重复设置不上报事件，值真变化上报 `NameChanged`。
- **引用式标签关联**（`set_stable_key` + `set_labelled_by`，对标 HTML `id` + `aria-labelledby`）是回退链的**最高优先级**，也是唯一不在 `resolve_accessibility_name` 内求值的一级：引用可指向树序上**更靠前**的控件（先声明的标题），单趟递归建名时无从查起，故由 `detail::apply_labelled_by_relations` 在整棵节点树建完后做**两趟**后置解析（一趟收集键索引 + 一趟解析，成本 O(节点数)，无人声明时除空遍历外零成本）。生产路径唯一入口是 `build_accessibility_tree`，三桥（UIA / AT-SPI / ARIA）与 `a11y_diff::build_tree_snapshot` 共用其结果，故 `labelled_by_id` 与跟随后的 `name` 天然同值。
- 引用的降级判据（每种原因**每进程提示一次**，经 `Diagnostics::degraded`，读屏在线时不逐帧刷屏）：① 键不在本次投影的树内（含目标 `show == false` 未入树）⇒ 保留自身名字、`labelled_by_id = 0`；② 目标自身无可读名字 ⇒ 同上（**宁念旧名也不念空**，且 ARIA 的 `aria-labelledby` 会压制 `aria-label`，投影空目标等于抹掉名字）；③ 链式引用（A→B→C）逐层展开，菱形引用经已解析集合去重、**环**（含自引用）在闭合处断掉，断环者不投影关系 ⇒ 三桥侧投影出的关系图始终无环；④ 同树多个控件共用一个 `stable_key` ⇒ 取先序第一个并提示一次。
- `set_stable_key` / `set_labelled_by` 同样「未声明不写键」，键名 `stable_key` / `labelled_by` 随基类 props 往返（可过 `to_json` / `from_json`）；`set_stable_key` 不动名字故不上报事件，`set_labelled_by` 变化上报 `NameChanged`。名字跟随的失效面：目标改名 ⇒ 引用者的 `name` 随之变化，`TreeDiff` 对**两侧节点各报一次** `FieldChange::Name`（判据在 `utest_a11y_diff.referenced_label_rename_propagates_name_to_dependent`）。
- **动态性的边界（如实申报）**：名字跟随发生在「下一次语义树投影」，而投影是拉取式惰性的（事件只 `mark_dirty()`）。`Text::content` 等控件自带文案的变化**不上报** a11y 事件，故若一帧内再无其他脏源，读屏读到的仍是旧名。要即时跟随，请用 `set_accessibility_label()` 改标签源（上报 `NameChanged`）或让目标随任一已接线事件（取值 / 焦点 / 结构变化）一起更新。

**三桥投影口径**：`set_labelled_by` 的关系对象在三条平台桥**均已投影**——Windows UIA（`UIA_LabeledByPropertyId`，真机判据见 `tools/verify/win32_ua_live_probe.cpp` #21）、浏览器 ARIA（`aria-labelledby` IDREF）、Linux AT-SPI（`GetRelationSet` 的 `LABELLED_BY` 与 `LABEL_FOR` 两项，签名 `a(ua(so))`）。两向都投影：**前向** `LABELLED_BY`（引用方 → 目标）取 `labelled_by_id` 对应的对象路径；**反向** `LABEL_FOR`（目标 → 引用方）由折算层在快照同步时建的目标 → 引用方索引应答，不逐查询全树扫描。同一关系按类型聚成一行，类型升序（反向 1 在前、前向 2 在后），多个引用方聚成一行多目标。

名字与关系共用同一判据 `labelled_by_id`，故不会出现「名字跟随了但关系说没有」的分叉。一处平台差异：AT-SPI 折算会裁剪装饰节点（`!is_control && !is_content`），没有可解析对象路径的节点不参与关系——前向看目标是否被裁剪、反向看引用方是否被裁剪，涉及它的那一侧整条不投影（投影出去就是客户端无法解析的坏链）；此时引用方的 `name` 仍是目标的文案，只是失去「由 … 标注」这条可导航边。

**事件通道（两条并列，互不覆盖）。** 事件处理器在 `accessibility.h` 内是**进程级单槽**（`current_accessibility_event_handler()`，宿主用）；桥另经 `detail::a11y_broadcast_hook` 独立接收同一批事件。两条通道**并列**而非链式：宿主处理器永远被调用，桥广播独立生效，安装顺序无关（历史上「保存旧处理器 + 链式包裹」会让先安装者失效）。另有第三条并列通道 `detail::a11y_widget_destroy_hook`：控件实例销毁前**带上其指针**广播一次，供桥判定「我缓存的根是不是没了」（语义树事件只能给出宿主容器，无法承载这一判定）。

`AccessibilityEventKind` 含 `Announcement`（动态播报 / Live Region）：`announce_accessibility(text, target)` 走独立事件通道，**不经**语义树 diff——toast / 状态提示 / 异步结果这类临时文本没有焦点或取值变化，只有此通道能被读屏感知。

**三枚开关的消费点是唯一物化点，不在本层**。`reduce_motion` / `high_contrast` / `font_scale` 作为输入折进主题快照的那一处（`Theme::with_accessibility`，口径与逐开关折法见 [`07-environment-modifier.md`](07-environment-modifier.md#51-主题值对象与角色集) §5.1）之后即退场：控件与图表读的是折好的令牌，不再回读这些位，因此本类型与 `Theme` 之间不存在并行的第二条通道。三处口径：

- 读取入口统一为 `resolved_accessibility_settings(ctx)`——上下文注入优先，缺失回落进程级单例 `current_accessibility_settings()`。链上没有 `BuildContext` 的子系统（动画驱动器由控件墙钟 tick 推进）传 `BuildContext{}` 走兜底档，那是同一入口的缺省腿而非旁路。
- `resolved_font_scale()` 是倍率的唯一取用形态：非正 / 非有限值归一化为 1.0，故宿主反复写入同一非法值不会被窗口误判成换档。裸字段 `font_scale` 不参与比较与解算。
- `screen_reader_active` 不是渲染输入：它不改任何主题取值，只影响语义树播报与桥的通知映射，因此既不入物化也不入窗口的解算键（窗口的换档差量比对同样跳过该位）。

`screen_reader_active`（`AccessibilitySettings`）的语义是 **heuristic**：以「读屏主动取根对象」近似「有读屏在线」，由桥激活时回填 `true`、桥去激活时回填 `false`；读屏退出无反向信号，故不保证及时复位。

### 7.3 Unicode 码点宽度判定（`unicode_width.h`）

等宽网格（终端、表格控件一类按「列」排版的面）需要知道一个码点占几格。字形宽度随字体而变，本层不猜字体，只申报** Unicode 数据规定的占位格数**：

| 出口 | 契约 |
|:---|:---|
| `unicode_cell_width(char32_t, AmbiguousWidthMode) -> std::uint8_t` | 返回值**只可能是 0 / 1 / 2**。0 表示该码点不独立占格（组合符号与格式字符），须并入前一个基础格；1 / 2 即占位格数。`noexcept`、纯函数、可枚举、线程安全 |
| `AmbiguousWidthMode{Narrow, Wide}` | East Asian Width 中 `A`（Ambiguous）类在本场景按几格。UTF-8 本机与 SSH 场景取 `Narrow`，GB18030 / GBK 串口一类场景取 `Wide`。**框架不替调用方选边**，口径一律以入参传入，故同一码点在不同连接类型下可以不同宽 |

**判定次序是本条原语的全部内容**：先按 `General_Category ∈ {Mn, Me, Cf}` 判零宽，再按 East Asian Width 判 1 / 2。次序不可交换——`0300..036F`、`FE00..FE0F`、`E0100..E01EF` 这些组合与格式区段在 UCD 里同时带 `A` 标记，先查宽度表就会让 `Wide` 口径下的一个重音符占 2 格，把它依附的基础格挤成半格错位。

**数据面**：`src/aurora/core/unicode_width.cpp` 内三张 `constexpr` 区间表（零宽 / 宽+全角 / 歧义），由 Unicode CDATA 的 `EastAsianWidth-18.0.0.txt` 与 `DerivedGeneralCategory-18.0.0.txt`（2026-06-29）合并相邻同类区间导出，许可与再生成口径见 [`../../THIRD_PARTY_LICENSES.md`](../../THIRD_PARTY_LICENSES.md) 第 9 节。表须保持「按 `first` 升序且互不相交」——二分查找的正确性全靠该不变量，改动数据后跑 `tests/unit/utest_unicode_width.cpp` 的区间端点用例。**该不变量现有第二个依赖者**：`unicode_cell_width` 开头那条单宽短路（`AURORA_UNICODE_SINGLE_WIDTH_BELOW`）同样建立在它之上，故破坏升序或相交会同时打掉二分与短路两条路径。

**单宽短路**：三表皆升序且互不相交 ⇒ 存在一个**由表导出**的单宽下界 `AURORA_UNICODE_SINGLE_WIDTH_BELOW = std::min`（三表 `front().first`）——小于三表最小首项的码点必不落在任何表内，ASCII 与拉丁-1 前段（全部低于该界）不经二分即判为 1。这是**可证明等价而非近似**：落在界内的码点按既有判定次序（三次查表全不命中）结果恒为 1，与 `AmbiguousWidthMode` 无关。界由表导出而非写死阈值字面量，数据表再生成后若首项下移即随之自动收紧，无需人工同步。等价性由 `tests/unit/utest_unicode_width.cpp` 的全码点穷举例守门（两种口径下的分布计数 + 覆盖全部码点的 FNV-1a 64 位摘要，常数取自短路加入之前的树）。

**职责边界**：本函数只回答「占几格」。字素簇切分（基础码点与组合序列的成组）、变体选择符对字形的影响、以及「把零宽码点并入前一个基础格」的存储动作都不在此头内——前者属文本整形（见 [`03-layout-render.md`](03-layout-render.md)），后者由调用方的网格层承担。

---

## 8 需求规格

### 8.1 SPEC.QUALITY.CORE.MEMORY-SAFETY.001 安全的内存与所有权模型

**核心目标：** AI 生成无悬空指针、无泄漏的代码。

**需求陈述：**

- UI 树通过 `std::shared_ptr<Widget>` 管理所有权，父子关系即「树内拥有」：拷贝即共享、移动即转移，整棵树随根 `Node` 析构而析构。AI 不需要手动 `delete`，也不必担心 use-after-free。
- 禁止**拥有语义**的裸指针进入公开 API；非拥有的观察指针（如 `BuildContext::env` 指向祖先 `Environment`）与按值传递的状态句柄（`State<T>` / `ReadOnlyState<T>`）不在此列。事件回调需要引用「触发者」时，用稳定标识 `Node::id()` 加查询，而非引用或指针。
- **例外**：Inspector / 调试内部句柄（如 `selected_widget()`、`set_surface_getter`）可返回裸 `Widget*` / `Surface*`，但必须配弱引用守卫（生命周期由树 `shared_ptr` 持有），且不得进入业务公开 API。

```cpp
// 规则：跨组件引用 = 稳定标识，非裸指针
struct AppState {
    std::string focused_field_id;   // 对应 Node::set_id() / id() 的稳定标识
};
auto node = au::find_node_by_path(root, path);  // widget/inspect.h，位于 aurora 命名空间（无 inspect 子命名空间）；返回 Node，生命周期由树 shared_ptr 持有

// ❌ void on_click(Button* sender, Event* e);
// ✅ void on_click(std::string_view sender_id, const au::Event& e);
```

**单线程 UI（不变量，非并发 API）：** 所有 UI 构建、状态变更、事件派发、重绘都在 UI 线程进行，无锁无原子。`State<T>` 的读写与 `Node` 的复制移动只在 UI 线程发生，天然无数据竞争。`shared_ptr` 仅用于简化树的生命周期管理，并非为多线程共享；快照等只读场景可安全跨线程共享。

**验收标准：** 公开头文件中不出现裸 `Widget*` 子节点或回调参数；AI 生成的树代码没有任何 `delete`；耗时工作的结果只经 SPEC.FEAT.CORE.ASYNC-CONCURRENCY.001 的回投路径写回状态。

### 8.2 SPEC.FEAT.CORE.ASYNC-CONCURRENCY.001 结构化异步与并发模型

**核心目标：** AI 轻松处理耗时操作。

**需求陈述：** UI 线程唯一，所有 UI 更新必须在 UI 线程；耗时操作必须经 Aurora 提供的异步原语执行，禁止裸 `std::thread`，也禁止在 UI 回调中直接阻塞。后台执行底座是 `aurora::ThreadPool`（§6.1），`au::async` / `au::co_async` 均向该池提交任务。

**验收标准：** 全部后台工作都可在无 GUI 环境（headless）下完成并回到主线程；`ThreadPool` 存活期间不出现新建的游离 `std::thread`；超时与取消路径只改变结果的投递去向，绝不中断用户函数。

> 异步 API 契约（`au::async`、`Task<T>::then`、`co_async`、`CoroTask<T>`、`launch`）见 [`02-state.md`](02-state.md#5-异步与协程) §5；定时与周期任务由 `Scheduler` / `Timer` 承担，见 [`06-app-platform.md`](06-app-platform.md)。

**主线程队列与值班租约**（`core/main_queue.h` 的 `MainQueue`，不变量）

跨线程回投只有一个进程级队列：全静态门面，队列、值班位、世代计数与唤醒通道同址同锁，「投进谁家队列」与「叫谁起床」不再由安装者决定。世代号与打烊标记在锁内判定并落值、以原子发布，`current_epoch()` / `is_closing()` 免锁读取（发起路径不必为读这两个标量各加一次锁）。消费权经 `on_duty(wake)` 领取 RAII 租约 `Lease`；同一时刻至多一个循环在岗，CAS 只拒**并发**（归还后重入的循环可再次领取，覆盖 WASM `raf_tick` 后重跑 `run()` 的形态）。

- **世代号**：`on_duty` 成功时单调分配（自 1 起，永不重置 / 复用 / 回退）。`current_epoch()` 是值班世代的全函数——在岗返回当前世代号，否则恒为 `0`；`has_on_duty()` 只是该式的可读别名，判据单源。接受判据（与入队原子）：`current_epoch() != 0 && (expected_epoch == 0 || expected_epoch == current_epoch())`。三条推论：打烊期一切投递（含代际无关的网络 / 协程）拒绝；重入 run 领到更大的新世代 ⇒ 上一世在途任务拒绝；同世在途任务放行。`expected_epoch == 0` 是「代际无关」哨兵，发起时捕获世代的追踪任务恒为 ≥1。
- **两相失败**：**发起时**（`au::async` / `Task<T>::then`）按时间相三分——在岗 ⇒ 正常发起并捕获本世世代；打烊窗口（`is_closing()`）⇒ **出生即取消**（不排工，立即返回 `is_cancelled()` 的 Task，`then` 恒不执行、`on_cancel` 登记即触发）；其余无值班 ⇒ 纯编程错误，经 `on_contract_violation` 硬失败（FATAL 日志 + 默认 terminate，与线程局部 strict 开关无关，故 worker 线程上的违规同样被拦）。**落地时**（`MainQueue::post` / `try_post`）无值班或世代失配 ⇒ 合法生命周期事实：不投递、不 terminate，记 ERROR 诊断并累加 `dropped_count()`；`post` 返回 void（失败无可行动作），契约边界需要失败知识处走 `try_post`（返回 false，且不触发失败处理器）。**不存在「空槽就地执行」的回退**——旧语义会让回调在 worker 线程写 `State`，正是本机制要根除的跨线程写入。
- **时序纪律**：`loop_end` 先 `Lease::release()`（世代归 0），再以 `MainQueue::closing_scope()` 守卫罩住 `take_batch()` 的收尾排空，守卫析构即关窗。`closing` 必须**有界**：绝不延到下次 `on_duty` 才清，否则「循环结束后仍发起异步」会被弱化成静默取消而丢掉 fail-fast。`take_batch()` 不要求值班在手（收尾排空专用），捞完后队列不可能再被写入。
- **唤醒与等待决策**：`wake` 在投递者线程的锁外调用，只负责打断值班者的 `wait_events`；`has_pending()` 供帧末等待决策（有待办即不深睡）。唤醒方式由上岗者注入，`core` 不认识 `Application`。

```cpp
const auto lease = aurora::MainQueue::on_duty([this] { request_wake_all(); });
if (!lease) { /* 并发 run：硬失败，见 on_contract_violation */ }
// ... 帧循环：MainQueue::take_batch() 逐个执行 ...
lease->release();
{
    const auto closing = aurora::MainQueue::closing_scope();  // 收尾排空窗口
    drain_posted();
}
```

**验收标准：** `utest_main_queue` 覆盖租约互不冒卸与归还后重领、`release()` 前入队项必被收尾捞全、世代失配落地不 terminate、`try_post` 两种失败均返回 false、epoch 全函数与重入世代防线、打烊窗口发起二分；`utest_async` / `utest_coroutine` / `utest_state_resource` 以 `Lease` + `take_batch` 替身迁移后全绿。

### 8.3 SPEC.QUALITY.CORE.GRACEFUL-DEGRADATION.001 错误恢复与降级渲染

**核心目标：** AI 生成的错误 UI 不会崩溃。

**规则：**

1. 任何组件在任何非法状态下都不崩溃。无 `source` 的 `ImageView` 渲染为带虚线框的占位符；非法 `font_size` 回退默认值并告警；负 `gap` 钳到 0 并告警。
2. 降级渲染有统一视觉语言：边框 + 灰色背景 + 说明文字。可直接使用 `au::Placeholder`（`widget/placeholder.h`）作为通用降级占位盒，AI 通过快照即可识别「这个位置降级了」。
3. 所有降级产生结构化警告（§4.1），典型如：

```text
[render-degraded] Image.source:
  - Received: "" (empty string)
  - Fallback: placeholder rendered (200x150, dashed border)
  - Fix: provide a valid file path or URL
  - Location: main.cpp
```

4. 严格模式用于生产与 CI（§4.3）下，降级即致命失败。默认宽松语义由各组件内置降级：非法或缺失属性 → 渲染占位框 + 结构化警告。

**验收标准：** 对任意非法输入构造的树，`HeadlessSurface` 渲染不崩溃、产出占位像素与结构化警告；开启严格模式后同一输入返回致命失败。

### 8.4 SPEC.QUALITY.CORE.PARTIAL-TOLERANCE.001 部分代码容错（半成品可编译可运行）

**核心目标：** AI 可增量开发。

**需求陈述：** 任何组件在任何「半成品」状态下都不应崩溃，而是优雅降级。这对 AI 的增量开发循环至关重要：先生成骨架 → 编译通过 → 逐步填充 → 每步都可运行。

- 编译期：未完成的组件不应导致整个项目编译失败；以 `au::TODO`（§7.1）占位标记尚未实现的事件处理。
- 运行时：缺少必要属性的组件渲染为占位框而非崩溃（降级视觉语言见 SPEC.QUALITY.CORE.GRACEFUL-DEGRADATION.001）。

**验收标准：** 只填了 label 的控件、带 `au::TODO` 回调的界面，均可编译、可渲染、可运行，并留下可读警告指明未完成处。

---

## 9 JSON 值容器（`core/json.h`）

> 覆盖 `include/aurora/core/json.h`（公共轻头）与 `src/aurora/core/json/`（`value.cpp` / `parse.cpp` /
> `sax.cpp` / `pointer.cpp` / `dump.cpp`）。
> 本模块是 Aurora 自有 JSON **值容器与编解码器**的唯一权威；UI 树线格式、差分补丁与工具链侧的
> 序列化契约见 [`08-tooling.md`](08-tooling.md#2-序列化) §2，复制即用配方见 [`GUIDELINE.md`](../GUIDELINE.md)。

### 9.1 定位与边界

`aurora::json`（别名 `au::json`）提供纯 DOM 的 JSON 值容器与解析 / 序列化，取代此前对第三方单头
JSON 库的全量依赖。四条边界约束：

| 约束 | 内容 |
|:---|:---|
| **公共模块** | 头位于 `include/aurora/core/json.h`，随 semver 承诺稳定性；值类型判别 `aurora::json::Type` 经 `tools/include/known_enums.h` 以 `JsonType` 进 `aurora_api.json` 的 `enums` 段（AI 可枚举） |
| **轻头承诺** | 目标 < 500 行；头内不落模板实现与大段逻辑，实现全部在 `src/aurora/core/json/`。这是编译收益的前提——伞头 `aurora.h` 经 `widget/props_io.h` 传递包含本头，其体量直接进入每个消费者 TU |
| **层边界** | 只允许 `#include "aurora/core/..."` 与标准库，由 `tools/check/check_core_layer_boundary.py` 守护 |
| **零外部依赖** | 纯计算模块：不触网络、不触 GPU、不触平台 API |

值类型与读写语义刻意区别于常见的第三方 JSON 库：**读缺失键绝不隐式插入**、**无隐式出向类型转换**、
**对象键序为插入序**、**数值三判别 + 超域保真**、**const 与非 const 访问行为一致**。

### 9.2 类型系统（9 值）

| `Type` | 序数 | 承载类型 | 语义 |
|:---|--:|:---|:---|
| `Null` | 0 | — | `null` |
| `Bool` | 1 | `bool` | `true` / `false` |
| `Int` | 2 | `std::int64_t` | 有符号整数（int64 域内） |
| `UInt` | 3 | `std::uint64_t` | 无符号整数（> `INT64_MAX` 的正整数） |
| `Double` | 4 | `double` | 双精度浮点 |
| `RawNumber` | 5 | `RawNumber` | 保真数字（超 int64/uint64 域，或与 double 最短往返不一致的原字面量） |
| `String` | 6 | `std::string` | UTF-8 字符串 |
| `Array` | 7 | `std::vector<Value>` | 数组（插入序） |
| `Object` | 8 | `std::vector<std::pair<std::string, Value>>` | 对象（插入序） |

**序数与内部 `std::variant` 的 alternative index 强制同构**（模块内部契约）：`type()` 实现为
`static_cast<Type>(data_.index())`，零分支。两表任一侧重排即由 `tests/unit/utest_json.cpp` 的逐
枚举量断言捕获，不存在静默漂移窗口。

类型谓词：`is_null()` / `is_bool()` / `is_int()` / `is_uint()` / `is_double()` / `is_raw_number()` /
`is_string()` / `is_array()` / `is_object()`，外加合成谓词 `is_number()`（Int ∪ UInt ∪ Double ∪
RawNumber）与 `is_integer()`（Int ∪ UInt）。

**对象键查找是线性扫描，不加并行键索引**：`Object` 是公共类型别名（`std::vector<std::pair<std::string, Value>>`），
调用方可直接构造、持有并按 `std::vector` 语义改动它；任何旁挂索引都会与别名的可写语义脱钩（经别名改键时
索引不更新），而把别名换成带索引的类型属公共 API 变更。本层对象是描述符 / 属性表一类小对象（十余键），
线性扫描的常数与缓存局部性优于哈希查找；插入序仍是序列化与 `diff` 的唯一顺序依据。

### 9.3 读出口三族

| 族 | 入口 | 缺失 / 类型不符时的行为 |
|:---|:---|:---|
| **宽容** | `as_or(fallback)`、`as_or(key, fallback)`、`as_or_at(index, fallback)` | 回退 `fallback`；空安全、零 UB、不返回指针 |
| **指针** | `at(key)`、`at(index)`、`find(key)` | 返回 `nullptr`；**不抛异常** |
| **严格** | `as<T>()`、`get<T>(key)` | 返回 `Result<T>`，失败码 `json-type-mismatch` |

宽容族是「取不到就用默认」场景的官方入口，指针族用于需要区分「缺失」与「类型不符」的场合，
严格族用于必须成功且需要结构化错误的位置。另有**无模板族**（免实例化，供热路径与
`widget/props_io.h` 的宽容解析复用）：`as_bool()` / `as_int()` / `as_double()` / `as_string()` /
`as_raw_number()`，统一返回 `std::optional`。

**`at` 不抛是对 STL 的刻意偏离**：STL 与常见 JSON 库的 `at` 一律「缺失或越界即抛
`std::out_of_range`」，本模块的 `at` 返回指针、缺失返回 `nullptr`，使调用方在 `noexcept` 路径上
也能安全探测。`find(key)` / `contains(key)` 是 `at(key)` 的等价入口，保留供键语义自述。

**`as<T>` 支持封闭类型集**（无用户特化点；域外类型编译期拒绝）：`bool` / `int` / `std::int64_t` /
`std::uint64_t` / `std::size_t` / `float` / `double` / `std::string` / `std::string_view`。数值族按
「值域内可提升、收窄可丢精度」规则转换。**`RawNumber` 全程不参与数值转换**——`is_string()` 对其为
false，`as_string()` 亦不返回其文本，唯一读出口是 `as_raw_number()`；保真语义与「可被数值消费」
互斥，混入会掩盖精度损失。

### 9.4 写接口与引用失效

| 接口 | 适用 | 语义 |
|:---|:---|:---|
| `set(key, v)` | Object | 插入或覆盖；**重复键后值覆盖前值，位置保持首次插入处** |
| `push_back(v)` | Array | 追加（不提供 `emplace_back`） |
| `reserve(n)` | Array / Object | 容量预留（批量构造热路径） |
| `erase(key)` / `erase_at(index)` | Object / Array | 删除，返回是否命中 |
| `clear()` | 容器 | 清空为对应空容器 |

**写操作使既有引用与指针失效**：Array / Object 由 `std::vector` 承载，故 `set` / `push_back` /
`erase` / `clear` 之后，先前取得的 `Value&` 与指针均不可再用。这是写接口返回 `void` 而非引用的
原因——嵌套写入统一走指针重载，失效点显式可见，不提供「返回引用且可链式持有」的接口。

**禁隐式出向转换**：算术与字符串构造为**隐式入向**（按 `T` 的精确类别落域，绝不跨类别），但
**不提供** `operator T()` / `operator bool()`。判空与取值一律走显式谓词与读族，避免
「`if (value)` 编译通过」这类静默错误。

### 9.5 相等语义

**同 `Type` 严格比较**：跨数值类型不相等（`Int(1) != Double(1.0)`）。这比「按值跨类型相等」的
第三方惯例更严格，代价是差分把 `1` → `1.0` 视为一次真实变更，收益是类型变更不再被吞掉；
`RawNumber` 按文本比较。

### 9.6 解析

```cpp
struct ParseOptions {
    std::size_t max_depth = 512;   // 嵌套深度上限，超限 → json-depth-exceeded
    bool validate_utf8 = true;     // 字符串与文档级 UTF-8 校验
};

// 解析完整 RFC 8259 文档；失败持结构化 Error（含 line / column / offset）
[[nodiscard]] auto parse(std::string_view input, ParseOptions opts = {}) -> Result<Value>;
```

实现为手写递归下降字符级引擎（位于 `src/aurora/core/json/sax.cpp`，见 §9.10），`parse.cpp` 只是
「引擎 + 内置 DOM 装配器」的薄壳。`parse` 的唯一出口是 `Result`——**无抛出式重载、无 discarded
双模式**，`Error` 携带 line / column / offset 与 ≤ 24 字节的上下文片段。

| 边界情形 | 规则 |
|:---|:---|
| 前导 UTF-8 BOM | **拒绝**（RFC 8259 §8.1 明禁），无宽容开关 |
| `\u0000` | **合法**：解出内嵌 NUL 原样存入 `std::string`，视图长度不被截断 |
| 孤立代理项（未配对 / 配对顺序错） | **拒绝** |
| 顶层标量（`42` / `"s"` / `true`） | **合法**（`JSON-text = ws value ws`） |
| 顶层尾随内容（`{} {}`） | 拒绝 |
| 重复键 | 后值覆盖前值，位置保持首次插入处 |
| 空输入 / 仅空白 | 拒绝 |
| 嵌套深度超限 | `json-depth-exceeded` |

**字符串零拷贝**：无转义的字符串（常态）直接以输入文本的视图交出，不再逐字节搬进复用缓冲；遇到
`\` 才把已扫描前缀整体搬入缓冲并走解码路径。两条路径对未闭合、控制字符与 UTF-8 序列的校验、以及
交出内容逐字节一致（`tests/unit/utest_json.cpp` 的 `parses_unescaped_strings_without_rebuilding_them`
锚定内容、键序与 dump 文本）。

**数字分派（三判别 + 保真）**：整数字面量先试 `int64`、再试 `uint64`，两者皆溢出则存为
`RawNumber`；小数字面量经 `std::from_chars` 解析为 `double`，若域外（如 `1e999`）或
`std::to_chars` 最短往返与原文不一致（忽略符号、小数点、指数与前后零后比对）则同样存为
`RawNumber`。单一规则，无特例分支。`-0` 归 `Int(0)`（JSON 无负零整数语义），`-0.0` 归
`Double(-0.0)`。

### 9.7 序列化

```cpp
struct DumpOptions {
    int indent = -1;             // < 0 紧凑单行；≥ 0 为每层缩进空格数
    bool ensure_ascii = false;   // true 时非 ASCII 转 \uXXXX（含代理对编码）
};

[[nodiscard]] auto dump(const Value &v, DumpOptions opts = {}) -> Result<std::string>;
auto dump_into(const Value &v, std::string &out, DumpOptions opts = {}) -> Result<void>;
```

- 键序 = 插入序；
- `Double` 文本化走 `std::to_chars` 最短往返，整值补 `.0` 后缀（`3.0` 不退化为 `3`，类型可辨识）；
- `RawNumber` 原样输出存储的字面量（保真闭环）；
- **非有限值硬失败**：`NaN` / `Inf` 无 RFC 8259 文本形态，返回 `json-value-not-serializable`，
  不宽容转 `null`；
- 转义：`"` 与 `\` 必转，`< 0x20` 控制字符转 `\u00XX`，`/` 不转；`ensure_ascii` 时非 ASCII 转
  `\uXXXX`（BMP 之外经代理对）；
- 字符串写入按「无需转义的连续字节」整段追加（非逐字节 `push_back`），输出与逐字节写法逐字节一致；
- `dump_into` 复用调用方缓冲，供响应帧热路径避免每帧分配。

### 9.8 错误码

复用既有 `JsonParseError` / `json-parse-error` 作为解析失败与 DOM 访问失败的统一码位；新增三条
（`domain` 一律 `json`，`kind` 逐条分开：深度触顶是 `exhausted`、类型不符与不可序列化是 `invalid`，
被解析的字节不合形状才是 `corrupt`；元数据见 [`errors.toml`](../errors.toml)，全量清单见
[`ERROR_CATALOG.md`](../ERROR_CATALOG.md)）：

| enum | slug | 触发 |
|:---|:---|:---|
| `JsonDepthExceeded` | `json-depth-exceeded` | 解析嵌套超 `ParseOptions::max_depth` |
| `JsonTypeMismatch` | `json-type-mismatch` | `as<T>()` / `get(key)` 类型不符或域外 |
| `JsonValueNotSerializable` | `json-value-not-serializable` | `dump` 遇 `NaN` / `Inf` |

错误消息模板含多个占位符（`{max}` / `{line}` / `{column}` / `{expected}` / `{actual}`），而
`format_message` 对**缺失占位符原样保留**，故这些模板每次调用都必须传齐全部键——实现以「构造错误
消息的唯一私有工厂」集中保证，不在调用点散落手拼。

### 9.9 与序列化层的值类型关系

`widget/` 层的序列化接口（`to_json` / `from_json` / `diff` / `apply_patch` 等）以 `Json` 别名作为
值类型，该别名即 `aurora::json::Value`（定义于 `widget/props_io.h` 与 `widget/yaml.h`，见
[`08-tooling.md`](08-tooling.md#21-线格式) §2.1）。历史上由第三方单头 JSON 库承载，已全量收敛至本
模块：库内、工具、测试改写完毕，第三方单头与迁移期对拍脚手架均已删除。

本模块的覆盖用例分三处（套件名恒等于文件 stem）：`tests/unit/utest_json.cpp`——语法合规矩阵、
边界语义、全类型往返、键序与重复键、错误位置与占位符填充、类型判别与内部存储的同构、封闭读类型集、
保真数字不参与数值转换、严格相等语义、容器读写与迭代视图、序列化转义与非有限值拒绝、Pointer 寻址
与写路径补齐；`tests/unit/utest_json_sax.cpp`——SAX 出口（§9.10）；`tests/unit/utest_json_conformance.cpp`
——外部语料合规验收（§9.12）。

### 9.10 SAX 出口（`parse_sax`）

```cpp
class SaxHandler {
  public:
    SaxHandler() = default;
    virtual ~SaxHandler() = default;
    SaxHandler(const SaxHandler &) = delete;            // 不可拷贝
    SaxHandler &operator=(const SaxHandler &) = delete;
    SaxHandler(SaxHandler &&) = delete;                 // 不可移动
    SaxHandler &operator=(SaxHandler &&) = delete;

    virtual auto on_null() -> bool = 0;
    virtual auto on_bool(bool value) -> bool = 0;
    virtual auto on_int(std::int64_t value) -> bool = 0;
    virtual auto on_uint(std::uint64_t value) -> bool = 0;
    virtual auto on_double(double value) -> bool = 0;
    virtual auto on_raw_number(std::string_view digits) -> bool = 0;
    virtual auto on_string(std::string_view decoded) -> bool = 0;
    virtual auto on_array_start() -> bool = 0;
    virtual auto on_array_end(std::size_t count) -> bool = 0;
    virtual auto on_object_start() -> bool = 0;
    virtual auto on_object_key(std::string_view key) -> bool = 0;
    virtual auto on_object_end(std::size_t count) -> bool = 0;
};

[[nodiscard]] auto parse_sax(std::string_view input, SaxHandler &handler, ParseOptions opts = {}) -> Result<void>;
```

**单引擎不分叉**：`parse_sax` 与 `parse` 共用同一字符级引擎。DOM 出口的实质是「本引擎 + 内置装配器
（`DomBuilder`，一个 `SaxHandler` 实现）」，故词法、数字分派、转义还原、边界语义与错误消息全仓只有
一份实现，不存在 DOM 与 SAX 行为漂移的可能。

| 事件 | 触发时机与载荷 |
|:---|:---|
| `on_null` | 遇到 `null` |
| `on_bool` | 遇到 `true` / `false`，载荷为已判别的 `bool` |
| `on_int` / `on_uint` / `on_double` | 数字按 §9.6 的三判别落域后，以**对应域**回调 |
| `on_raw_number` | 数字落 `RawNumber`（超域或往返失真），载荷为**原字面量文本** |
| `on_string` | 字符串：**转义与 `\uXXXX`（含代理对）已还原为 UTF-8** 后才回调 |
| `on_array_start` / `on_array_end(count)` | 数组开闭；闭合事件载荷为元素个数 |
| `on_object_start` / `on_object_key(key)` / `on_object_end(count)` | 对象开 / 键 / 闭合；闭合载荷为成员个数 |

三条语义约束：

- **提前终止即成功**：回调返回 `false` 表示消费者主动停止（如只关心前几个字段），`parse_sax` 立即
  停止解析并返回**成功**——这是消费者的决定而非错误。DOM 路径的装配器恒返回 `true`，故 DOM 出口
  永不触发该分支。
- **视图仅在回调期间有效**：`on_string` / `on_object_key` / `on_raw_number` 收到的 `string_view`
  在无转义时**别名输入文本**，含转义时别名引擎内部的可复用缓冲（下一次回调即被覆写）；两种情况都
  只保证回调期间有效，需要留存必须自行拷贝。
- **失败口径与 DOM 出口逐字一致**：非法文档的 `Error`（code / message）与 `parse` 完全相同，由
  `tests/unit/utest_json_sax.cpp` 对同一批非法输入逐字比对 message 守住。

覆盖用例见 `tests/unit/utest_json_sax.cpp`：事件序列（标量 / 容器 / 混合嵌套）、转义与代理对在发
事件前已还原、闭合事件的成员与元素计数、提前终止（含首个事件前终止）按成功返回且后续事件不再
派发、失败口径与 DOM 出口一致、深度上限同样生效、顶层标量。

### 9.11 JSON Pointer（RFC 6901 最小集）

```cpp
[[nodiscard]] auto find_pointer(const Value &root, std::string_view pointer) -> const Value *;
[[nodiscard]] auto find_pointer(Value &root, std::string_view pointer) -> Value *;
[[nodiscard]] auto resolve_for_write(Value &root, std::string_view pointer) -> Result<Value *>;
[[nodiscard]] auto erase_pointer(Value &root, std::string_view pointer) -> Result<bool>;
```

| 入口 | 语义 |
|:---|:---|
| `find_pointer`（const / 非 const 重载） | 只读寻址。命中返回子值指针；未命中返回 `nullptr` |
| `resolve_for_write` | 写路径寻址：**自动补齐缺失的中间容器**，返回可写槽位 |
| `erase_pointer` | 删除末段所指成员；成功时 `bool` 表示**是否命中**（未命中不是错误） |

段查找不做无谓拷贝：不含 `~` 的段（常态）直接以视图查键，含 `~` 时才构造反转义副本；`erase_pointer`
单趟切段定位父容器，不预先收集全部段。

**路径语法**：段以 `/` 分隔（`"/a/0/b"`）；**空串指向 `root` 自身**；段内 `~1` 还原为 `/`、`~0`
还原为 `~`。**非空且不以 `/` 开头即语法非法**——不存在「相对路径」或省略前导斜杠的宽容形式。

**错误归属二分**（错误码见 §9.8）：

| 情形 | 结果 |
|:---|:---|
| `pointer` 语法非法（非空且不以 `/` 开头） | `find_pointer` 返 `nullptr`；写路径返 `json-parse-error` |
| 段不存在 / 数组索引越界 / 段与值类型不符 / 对非容器取子项 | `find_pointer` 返 `nullptr`；写路径返 `json-type-mismatch` |
| 空 `pointer` 传入 `erase_pointer`（指向根自身） | 恒失败——根不可删除 |
| 写路径 `pointer` 为空 | 成功，返回 `&root` |

**写路径补齐规则**：中间段遇 `null` 占位时，按**本段**的形态决定建 `Object` 还是 `Array`（本段形如
十进制数字或 `-` 则建 Array，否则建 Object；已存在的对象成员不覆盖，仅在缺失时补 `null` 占位）。
末段落在数组上时，段为 `-`（RFC 6901 追加记号）或数字等于当前长度均按**追加**处理；数字大于当前
长度不补齐空位，报 `json-type-mismatch`。**`-` 与「等于长度的索引」都只能出现在末段**，出现在中间
段一律报 `json-type-mismatch`（不存在「追加后再往下走」的目标）。

**与 §9.4 的引用失效规则叠加**：`resolve_for_write` 补齐容器会触发 `push_back` / `set`，故返回的
指针在**后续任何写操作**后即失效——路径化写入必须「取指针 → 立即写」成对使用，不得跨写持有。

覆盖用例见 `tests/unit/utest_json.cpp` 的 Pointer 段落：成员寻址、未命中返空、写路径补齐缺失层级、
非法写路径拒绝、路径化删除。

### 9.12 RFC 8259 合规验收

正确性由**仓库之外**的权威语料背书，而不是自产断言。语料快照位于
`tests/fixtures/json_test_suite/`（来源、commit 锚点与更新流程见该目录 `README.md`），唯一消费方是
`tests/unit/utest_json_conformance.cpp`。

| 语料 | 条数 | 断言口径 |
|:---|:---|:---|
| `test_parsing/` 下 `y_` | 95 | **硬断言**：必须全部接受，任一条被拒即失败 |
| `test_parsing/` 下 `n_` | 188 | **硬断言**：必须全部拒绝，任一条被收即失败 |
| `test_parsing/` 下 `i_` | 35 | **行为快照**：接受或拒绝均合规范，但必须与测试内登记的处置表一致 |
| `test_transform/` | 22 | 可解析者做 `parse → dump → parse` 值相等 + `dump` 幂等三重断言 |

`i_` 与 `test_transform` 各有一张**处置表**逐文件名登记期望值，且与语料清单双向比对：语料增删或
行为漂移都必须显式改表，不会静默通过。改表的唯一正当理由是「有意的实现策略变更」——实现缺陷一律
改实现。表的作用是把行为变更变成一次可评审的动作，而不是让测试自动跟随实现。

当前处置（随语料的 commit 锚点固定）：

- `i_` 中 11 条接受、24 条拒绝。接受的是超大指数与超域整数——走保真数字域（§9.6）保留原字面量，
  不做数值转换；拒绝的是无效 UTF-8 序列、孤立代理项、非 UTF-8 编码文本与 UTF-8 BOM。
  **BOM 的拒绝是有意选择**：RFC 8259 §8.1 允许实现忽略 BOM，也允许视其为错误；本模块选择报错，
  理由是「静默吞掉前导字节」会让下游把编码问题误判为文档问题。
- `test_transform/` 中 16 条可解析且往返自洽，其余 6 条是含无效码点的字符串语料，属正确拒绝。

语料根默认取仓库内 `tests/fixtures/json_test_suite`，可经环境变量 `AURORA_JSON_TEST_SUITE_DIR`
覆盖以指向另一份 checkout；语料目录缺失时用例**失败而非跳过**——该资产随仓库分发，缺失即环境错误。

---

## 10 HTTP 头集合（`core/headers.h`）

> 覆盖 `include/aurora/core/headers.h`（header-only 值类型，无 `.cpp`）。
> 该类型是通用网络栈的两个 `core/` 基础件之一（另一个是 `Url`，契约见 §11）；
> HTTP / SSE / WebSocket 握手与 Inspector 的头部读写共用它，动机见
>  §12。

### 10.1 定位与边界

`aurora::Headers` 表达一组「字段名 → 值」，是纯值类型：不含句柄、无共享状态、无平台头，
可在任意线程拷贝与比较。它之所以不能用 `std::map<std::string, std::string>` 或
`std::unordered_map` 顶替，是因为 RFC 9110 §5 的三条语义与「按键去重的字典」直接冲突：

| 语义 | 内容 | 被字典形态破坏的方式 |
|:---|:---|:---|
| 字段名大小写不敏感 | `Content-Type` 与 `content-type` 是同一个字段 | 大小写敏感的键使同一字段读成两个 |
| 同名字段可重复且顺序有意义 | `Set-Cookie` 每条独立生效，多条不得合并 | 按键去重会静默丢弃第二条起的全部 Cookie |
| 书写拼写需保留 | 序列化到线上时按写入者拼发送 | 统一小写会改变可观测的报文形态 |

因此存储是**有序条目表**（`std::vector<Entry>`），名字折叠只发生在比较时；`entries()` 是遍历与
序列化的唯一出口，给出原始拼写与插入顺序。

### 10.2 接口契约

| 接口 | 语义 |
|:---|:---|
| `set(name, value)` | 先移除**全部**同名条目，再把新条目**追加到末尾**（非原位覆盖） |
| `append(name, value)` | 不去重，新条目置于末尾；多值字段的正确写入形态 |
| `get(name)` | 返回**首个**匹配条目的值，无匹配为 `std::nullopt` |
| `values(name)` | 返回全部匹配值，按写入顺序；未命中为空序列而非错误 |
| `contains(name)` | 存在至少一个同名条目 |
| `remove(name)` | 移除全部同名条目，返回真实条数；重复调用为 no-op（幂等） |
| `clear()` / `size()` / `empty()` | `size()` 按**条目数**计（同名重复计多条） |
| `entries()` | 只读条目序列：`{name, value}`，原始拼写 + 插入顺序 |
| `operator==` | 逐条目比较：名字折叠 ASCII 大小写、值严格比较、**顺序敏感** |

两条口径值得显式记录，因为它们都是「实现容易悄悄走偏」的点：

- **`set` 挪到末尾**是刻意的：让同一 `Headers` 序列化出的字段次序与调用时序一致。HTTP/1.1
  本身不依赖字段次序，但 Inspector 时间线与测试断言依赖它稳定可复现。
- **折叠只在 ASCII 字母范围**，不做 locale 相关的 Unicode 折叠：HTTP 字段名本就是 ASCII
  令牌（RFC 9110 §5.1），非 ASCII 名字按不相等处理；实现用逐字节 `unsigned char` 区间判断，
  不经 `std::tolower`（后者受 locale 影响且对负值 `char` 是 UB 温床）。

### 10.3 相等语义

顺序敏感是**有意的严格**：折叠后内容相同但次序不同的两个头表判不等。理由是二者序列化出的
报文不同，而该类型的使用场景（请求构造、响应快照、时间线回放）需要「相等 ⇒ 报文相同」这一
方向的保证；反向放宽会让 Inspector 的差分把真实的报文变化读成无变化。

### 10.4 层边界与回归

- 只依赖标准库（`<optional>` / `<string>` / `<string_view>` / `<vector>`），由
  `tools/check/check_core_layer_boundary.py` 守护；不引入 `net/` 任何头，避免 `core → net` 反向依赖。
- header-only，随伞头 `aurora/aurora.h` 收录（`tools/check/umbrella_manifest.txt` 同步）。
- 回归：`utest_core_headers`（大小写不敏感存取与原始拼写保留、`append` 保序不折叠、`set`
  覆盖全部同名并移到末尾、`remove` 计数与幂等、逐条目相等的三个维度：名字折叠 / 值严格 / 顺序敏感）。

---

## 11 URL 值类型（`core/url.h`）

> 覆盖 `include/aurora/core/url.h` + `src/aurora/core/url.cpp`。
> 两个 `core/` 基础件中的另一个（`Headers` 见 §10）；`Request` / `WebSocket::connect` /
> Inspector 的 URL 读写共用它，动机见
>  §12。

### 11.1 定位与边界

存在的理由是提案里的一句话——**手拼 URL 恰是 AI 生成代码的头号错误源**。因此网络栈对外的入口一律
收 `Url`，裸字符串只能经 `Url::parse` 显式进入。`Url` 与 `QueryParams` 都是纯值类型：无句柄、
无共享状态、无平台头，可在任意线程拷贝与比较。

文法与相对解析按 RFC 3986 手写，不调用任何平台 API：Windows 的 `UrlEscape/UrlUnescape` 是 IE 依赖，
而「哪些畸形串被谁容忍」会随 libc 漂移——两者都违反 `SPEC.PLATFORM.CONSISTENT-BEHAVIOR.001`
（同一输入在 Win32 / POSIX / wasm 上必须给出同一结果与同一条诊断）。

### 11.2 解析即规范化

存的是规范化后的分量，不是原文；`to_string()` 输出规范形态，且 `parse(x.to_string())` 必得回与
`x` 相等的对象——**幂等是「规范化」的定义**，由黄金语料逐行兜住而不是靠单条断言。

| 口径 | 内容 | 不这么做的后果 |
|:---|:---|:---|
| scheme 与注册名主机转小写 | `HTTPS://Example.COM` → `https://example.com` | 同一主机因拼写产生两个缓存键 |
| 三元组大写化 + 无保留还原 | `%41`→`A`、`%7e`→`~`、`%2f`→`%2F` | 语义相同的两个 URL 判不等 |
| `%2F` **不**还原成 `/` | 路径里 `a%2Fb` 与 `a/b` 是两个资源 | 悄悄合并不同资源 |
| 绝对 URL 做点段消除 | `/a/../b` → `/b`（RFC 3986 §5.2.4 / §6.2.2） | 规范化不完整 |
| 相对引用**保留**点段 | `../g` 原样存 | 提前消除会抹掉引用携带的层级（§5.2.4 定义在合并之后） |
| 主机尾点去除 | `example.com.` ≡ `example.com` | 根标签是同一名字的另一种拼写 |

`%2e%2e` / `%2e` 的归宿由「先还原无保留字符、再做点段消除」的次序决定，因此与 WHATWG 同色
（`http://a/b/c/%2e%2e/g` → `http://a/b/g`）；`%2F` 因不属无保留集，永远不会变成新的分隔符。

拒绝而非「自动修复」的输入一律返回 `net-url-invalid`，`message` 携 `detail=` 指明原因与位置：控制字节
与空格（不做浏览器式补 `%20`——静默改写会把手抖的空格变成对端可见的资源身份）、截断或非法的百分号
三元组、主机段的百分号转义、非点分四段 / 前导零 / 超范围的 IPv4、括号不配对或 `::` 多现的 IPv6、
含空标签或首尾为 `-` 的注册名、`xn--` 后为空的标签、非十进制或超 65535 的端口、非法 scheme token。

### 11.3 接口契约

编码态与解码态的分工是这套 API 的第一规则：**分量出口恒为编码态线上形态**（`userinfo()` /
`host()` / `path()` / `query()` / `fragment()`，`to_string()` 直接拼接它们），可读文本走
`percent_decode()` 与 `query_params()`（解码态）。`from_parts` 与出口同口径，收**编码态**入参。

| 接口 | 语义 |
|:---|:---|
| `parse(text)` | 绝对 URL 与相对引用都接受；引用形态 `is_absolute()` 为 false |
| `from_parts(scheme, host, port, path, query, fragment)` | 结构化入口；裸 IPv6 自动补方括号；`nullopt` 与空串在 query / fragment 上语义不同（「无该段」vs「写了 `?` / `#`」） |
| `resolve(reference)` | 引用带 scheme 时整体胜出（基址不参与，故 `http:g` → `http:g`）；基址无 scheme 时报错而非猜 |
| `port()` / `effective_port()` | 前者只回答「文本里写了没有」，后者回答「连到哪」（`http`/`ws` → 80，`https`/`wss` → 443，其余 scheme 无默认值）；显式写出的默认端口原样保留，不折叠 |
| `host()` / `host_kind()` | 主机三型显式：`Name` / `Ipv4` / `Ipv6` / `Empty`，由解析结果决定而非按字符串形态猜 |
| `query_params()` | 查询串 → 有序多值表（键值均解码态） |
| `is_secure()` | **只看 scheme**：`http://127.0.0.1` 依然明文，`NetPolicy` 据此拒非白名单明文，而不是靠「本机地址看起来无害」放行 |
| `to_unicode_host()` | 显示出口：punycode 标签解回 UTF-8；字面量原样返回 |
| `operator==` | 逐分量比较规范化后的存储形态 |

`PercentSet` 四套集合的差别只在定界符，选错即改变资源身份：

| 集合 | 额外保留 | 用途 |
|:---|:---|:---|
| `Unreserved` | 无（仅字母数字与 `-` `.` `_` `~`） | 生成不可歧义的片段 |
| `PathSegment` | `!$&'()*+,;=` `:` `@` `/` | 路径段（RFC 3986 §3.3） |
| `QueryParam` | 同上再加 `?`，但 `&` `=` 作定界符须转义 | 查询串里的单个键或值 |
| `Fragment` | 同上再加 `#` | 片段 |

`QueryParams` 与 §10 `Headers` 同构而口径相反：键**大小写敏感**（URL 查询串没有同键折叠惯例，
`?a=1&A=2` 是两个键）、同键不折叠且保序、`a=` 是空串而非缺失、`&&` 的空槽不产出幽灵参数。

`percent_decode()` 不把 `+` 当空格——那是 `application/x-www-form-urlencoded` 的历史约定，不外溢到
URL 层；截断的三元组判失败而非「原样保留」，否则 `%2` 会一路走到对端再变成不可预期字节。

### 11.4 主机与 IDNA

注册名走**缩减版 IDNA**：逐标签处理，纯 ASCII 标签原样保留，含非 ASCII 的标签做 ASCII 小写 +
punycode（RFC 3492 §6.3，`adapt` 见 §6.1）。参数为 base 36 / tmin 1 / tmax 26 / skew 38 / damp 700 /
initial bias 72 / initial n 0x80，前缀 `xn--`、定界符 `-`。

三条有意的限制（语料里有成对向量把差异钉成事实，见 `tests/fixtures/url_vectors/README.md`）：

- **不做 Unicode 归一化**（无 NFC/NFD、无 Unicode 大小写折叠），只做 ASCII 小写。所以 `MÜNCHEN.test`
  → `xn--mnchen-psa.test`，而浏览器先按 UTS #46 把 `Ü` 折成 `ü` 再编码，得 `xn--mnchen-3ya.test`；
  `ß` 按码点走 `xn--zca`，与主流浏览器的 nontransitional 结果同色。取舍理由：归一化表随 Unicode
  版本变动，而本库要求各平台逐值同色，优先级高于与浏览器判等。
- **主机段拒绝百分号转义**（`http://m%C3%BCnchen.test/` 直接报错）：转义在 DNS 侧没有 1:1 对应，
  且 `%2e%2e` 一类写法可被利用做前缀仿冒。
- **非四段数字主机按注册名**（`1.2.3`、`1.2.3.4.5` 是 `Name`）：本层不做 `inet_aton` 式缩写，
  免得同一地址有两种拼写却判不等。

### 11.5 层边界与回归

- 只依赖标准库与 `core/result.h`；IPv4 / IPv6 语法在本层自行校验，**不**引用 `net/`（避免
  `core → net` 反向依赖），但口径与 `net::Endpoint` 一致（点分四段、禁前导零），由
  `tools/check/check_core_layer_boundary.py` 守护。
- 实现落在 `src/aurora/core/url.cpp`（非模板纯逻辑离头）；头随伞头 `aurora/aurora.h` 收录，
  `tools/check/umbrella_manifest.txt` 同步。
- 错误码一枚：`net-url-invalid`（`codespec/errors.toml` 登记 → 生成 `error_codes.gen.h` 与
  [`ERROR_CATALOG.md`](../ERROR_CATALOG.md)），全族共用，畸形细节进 `message` 的 `detail=`。
- 回归 `utest_core_url`（14 例，纯内存、无平台分支）：规范化五口径与幂等、`port()` 与
  `effective_port()` 的三态、四套 `PercentSet` 与解码侧 `+`、`QueryParams` 保序多值与键大小写敏感、
  主机三型与 IDNA 往返、`from_parts` 的裸 IPv6 补括号、相等比较按规范化形态，外加两个**黄金语料驱动**
  的用例——`tests/fixtures/url_vectors/parse.tsv`（解析 / 规范化 / 拒绝，含 IDN 与 punycode 多次插入
  向量）与 `tests/fixtures/url_vectors/resolve.tsv`（RFC 3986 §5.4 两张示例表逐条照录）。语料的
  来源、格式与加行方式见该目录 `README.md`。

## 12 压缩解压编解码器与注册表（`core/compression.h`）

### 12.1 定位与边界

`aurora::compression` 回答两个问题：**「把一份按某种格式压缩的字节流还原成原始字节」**与**「应用如何换掉或新增某个格式的实现」**。它是 core 层共用基础件（与 `Headers` / `Url` 同格局），首个消费者是网络栈 HTTP 发起侧的 `Content-Encoding` 透明解压（见 [`088-net-tls-http-4.md` §8.8.20](06-app-platform/088-net-tls-http-4.md#8820-http-发起侧客户端clientsend6--12-发起侧核心闭环)）；任何需要「按格式压缩 / 解压」的模块复用本能力，不各自 vendored 一份 inflate。

四条形态约束：

- **格式 ID 是小写字符串，显式入参，不做内容嗅探**：格式与线上包装的对应是精确的——`AURORA_COMPRESS_FORMAT_GZIP` = RFC 1952 包装、`AURORA_COMPRESS_FORMAT_ZLIB` = RFC 1950 包装、`AURORA_COMPRESS_FORMAT_DEFLATE` = RFC 1951 裸 DEFLATE。内置三格式经头文件预定义常量暴露（先例：`net/detail/http_encoding.h` 的 `AURORA_HTTP_ACCEPT_ENCODING`）；自定义格式（zstd / brotli / 应用私有 ID）由应用自选字符串注册。格式 ID 按字节精确匹配、大小写敏感：拼错的 ID 在运行期落 `compression-unavailable` 且 detail 点名（诚实失败，不静默回落）。HTTP 的 `Content-Encoding: deflate` 名义上是 zlib 格式但存在历史服务器发裸流的歧义，该歧义的消解（先试 zlib、失败回落裸流）属 HTTP 层编排，不进本通用 API。
- **实现可替换、注册即用**：全部入口经 `CompressionCodecRegistry` 按格式 ID 分派；`register_codec` 为**覆盖语义**（同格式 ID 后注册者替换先注册者，内置 wuffs 实现即被覆盖对象），`unregister_codec` 清除覆盖并回落内置（若有）——注销即回默认态，测试隔离因此确定。编解码器只写流式解压即自动获得一次性入口（框架派生）；编解码器方法返回的错误原样透传（不包装、不改码）。
- **解压炸弹防护双层**：实现层收到的 `DecompressOptions::max_output_bytes` 即产出上限，实现应自行止步（CPU 视角不白烧）；框架层再以计数装饰器兜底——越限即止交并落 `compression-output-too-large`，不依赖实现是否自觉。限额的单一事实源是 `DecompressOptions`，装饰器是兜底而非第二真源；是否注入限额由各消费面决定，HTTP 流式入口在未显式设定 `max_decompressed_bytes()` 时逐层不限。
- **内置实现恒在、可替换**：内置 wuffs 编解码器随库恒编入并注册三族格式槽，编解码器抽象、注册表与自由函数同样恒在；应用经注册表按格式 ID 覆盖或新增实现即可（失败时诚实报错，不静默把压缩字节当明文交出）。

### 12.2 接口契约

- 格式 ID：`std::string_view` 入参；注册表内部以 `std::string` 持存，调用方的 `string_view` 不要求长命（注册即拷贝）。错误 detail 直接点名格式 ID 字符串，无枚举到文本的映射表。
- `class CompressionCodec`（抽象基类）：`name()` 纯虚（实现方稳定标识，诊断与 `registered()` 用）；`can_compress()` 默认 false；`compress(format, input, options)` 默认落 `general-not-supported`（detail 带 name()）；`create_decompressor(format, options)` 默认落 `compression-unavailable`（流式是可选能力，不实现即没有）。**两方法首参为注册表分派时透传的槽位格式 ID**——同一实现可注册到多个格式 ID（一份 zlib 绑定同服 gzip 与 zlib 两槽、内置 wuffs 一份实现服务三族），格式绑定在注册点、实现自身不持格式状态。全部方法 const、实现须线程安全（同 `ImageCodec` 契约）；五法则禁拷贝移动、析构虚，只经 `shared_ptr` 注入。
- `class Decompressor`（抽象基类）：`push` / `finish` 流式契约与逐字语义不变（const 限定、可空跨段、单条流作用域）；实例经 `unique_ptr` 持有，moved-from 即空指针（经其调用属调用方用法错误，库不设「已移动」状态）。push-after-finish 落 `compression-data-corrupt`、finish 幂等由注册表交出的装饰器**统一收口**，编解码器实现可免于自行维护流态。经基类指针删除，析构虚。
- `DecompressSink`：解压产物消费回调（`std::function<void(std::span<const char>)>`），同步调用，不得在回调内再驱动同一实例。
- `CompressOptions{level}`：单旋钮 `optional<int>`，nullopt = 实现自定义默认，数值语义由实现定义（如 zlib 0–9 / zstd 1–22），框架只透传不解释——不为猜测中的编码器预造旋钮阵。
- `CompressionCodecRegistry`（进程单例，`instance()` 首次访问即注册内置三族）：内置 + 覆盖两张表、互斥量护槽位、全部方法 const（与 `ImageCodecRegistry` 同形态）；分派时锁内取 `shared_ptr` 副本、锁外调用实现——不在持锁期间运行实现方代码，与实现内重入注册也不会互锁。`registered()` 诊断列表逐格式给出当前生效实现（覆盖优先），条目形态 `RegisteredCodec{format, name}`，按格式 ID 字典序。
- 自由函数 `register_codec` / `unregister_codec` / `compress` / `decompress` / `create_decompressor`：一行转调单例同名方法，第一参数均为格式 ID；一次性 `decompress` 在框架侧由流式派生（create → push 全量 → finish 收集），语义与流式逐字等价。
- 不可用口径分两种 detail（码同为 `compression-unavailable`）：格式无任何编解码器 → 点名格式 ID；有编解码器但 `can_compress()` 为假 → 点名实现名与缺失的方向（由注册表压缩分派前预检产生）。

### 12.3 wuffs 驱动口径（跨轮协程）

内置实现对三方件 wuffs（`third_party/wuffs`，单文件 C 库）的复用：`wuffs_{gzip,zlib,deflate}__decoder` 经 `transform_io` 从 src 压缩字节向 dst 产出解压字节。**wuffs 的 io_transformer 是可恢复协程**：每次调用从 `a_dst->meta.wi` 重建续写指针，并在挂起点把新产产物快照进内部 32 KiB 窗口。故驱动循环必须**保留 dst 写位置、消费只推进 `meta.ri`、缓冲满时 `compact`**；轮次间把 `meta.wi` 重置为 0 会令写位置回退、内部历史计数与缓冲区内容错位，表现为伪 `#deflate: bad distance`（小载荷单轮完成不触发，大载荷跨轮必触发——由 `utest_core_compression` 的三格式大夹具对拍钉死）。wuffs 对压缩格式只提供解码器（无任何编码器符号），压缩方向的实现供给经注册表交给应用，内置实现 `can_compress()` 恒假。

### 12.4 层边界与回归

- 公共头只依赖标准库与 `core/result.h`；wuffs 只在实现 `src/aurora/core/compression.cpp` 出现（对齐 `core/image.cpp` 桥接编解码器的先例），`tools/check/check_core_layer_boundary.py` 守护头层不反向依赖。
- 头随伞头 `aurora/aurora.h` 收录；压缩格式已非枚举，`tools/include/known_enums.h` 与 `tests/integration/itest_known_enums.cpp` 相应移除 `CompressionFormat` 登记（格式 ID 走字符串，不进 `aurora_api.json` 的 `enums` 段）。
- 错误码三枚（`codespec/errors.toml` 登记 → 生成 `error_codes.gen.h` 与 [`ERROR_CATALOG.md`](../ERROR_CATALOG.md)）：`compression-data-corrupt`（流损坏 / 截断 / trailing garbage）、`compression-output-too-large`（越 `max_output_bytes`）、`compression-unavailable`（格式无注册实现——detail 点名 ID；或注册实现不支持该方向——detail 点名实现与方向）。
- 回归 `utest_core_compression`（压缩能力随库恒编入，全部用例实跑）：**注册表契约**——三枚常量取值、路由与调用计数、覆盖 / 注销回落、方向独立、未知格式与大小写敏感口径、框架护栏对不限额桩兜底、一次性与流式对拍、装饰器流态收口、诊断列表、压缩预检 detail、内置三槽恒注册；**内置 golden**——三格式小载荷逐值往返、截断与中部损坏落 corrupt、炸弹上限差一字节即拒（等于即放）、流式逐字节喂入对拍且大产物经 Sink 多段交出（三格式大载荷各一遍）、trailing garbage、finish 后再 push、finish 幂等、`compress` 恒 unavailable、空输入落 corrupt、覆盖 gzip 槽后改走桩且注销逐字节回落内置。
