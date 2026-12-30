# 序列化、检查器与工具链（serialization / inspector / tooling / log）

> 覆盖 `widget/serialization.h`、`widget/codegen.h`、`widget/yaml.h`、`widget/inspect.h`、`inspector/`、`core/log.h`、`core/json.h`（JSON 值容器，契约见 [`01-core.md`](01-core.md#9-json-值容器corejsonh) §9）、`debug/`、仓库私有 `tests/support/test_helpers.h` 与 `tools/`。
> 本文件是 UI 树线格式、差分补丁、代码生成、运行时检查、MCP / CLI / LSP 工具链、日志通道与**运行时性能测量口径**的**唯一权威**；`manual-test/17-perf.md` 只保留人工执行记录，`tools/check/perf_gates.json` 只保留阈值，两者都不是口径来源。
> `WidgetDescriptor` / `PropDescriptor` 结构见 [`04-widget.md`](04-widget.md#21-类型标识与自描述) §2.1；`Result` 与 `Error` 见 [`01-core.md`](01-core.md#3-错误与结果) §3。

---

## 1 模块范围

| 关注点 | 头文件 / 目标 |
|:---|:---|
| JSON 值容器 | `core/json.h`（自有 JSON 值与编解码器，契约见 [`01-core.md`](01-core.md#9-json-值容器corejsonh) §9） |
| 序列化与补丁 | `widget/serialization.h` |
| 代码生成 | `widget/codegen.h` |
| YAML 输出 | `widget/yaml.h` |
| 控件树检查 | `widget/inspect.h` |
| 检查面板与远程服务 | `widget/inspector_panel.h`、`inspector/inspector_server.h`、`inspector/inspector_api.h` |
| 日志 | `core/log.h`（通道契约见 §9） |
| 测试原语 | 根级 `test_helpers.h` |
| 工具可执行文件 | `aurora_mcp`、`aurora_cli`、`aurora_lsp`、`gen_api_tools`（完整清单与生成器 / 校验器 / 基准见 §7.4；AI 兼容性验证见 `itest_ai_compat` 集成测试，`ctest -R itest_ai_compat`） |

---

## 2 序列化

### 2.1 线格式

节点形态固定为：

```json
{ "type": "<type_name>", "props": { ... }, "children": [ ... ] }
```

`children` 为空时不输出。**属性一律位于 `props` 子对象下**，因此补丁 path 形如 `/children/0/props/show`。

**值类型**：UI 树的 JSON 值由自研容器 `au::json::Value`（`core/json.h`）承载；`Json` 是它的别名，
定义于 `widget/props_io.h` 与 `widget/yaml.h` 两处安装头。容器自身的类型系统、读写契约与错误码见
[`01-core.md`](01-core.md#9-json-值容器corejsonh) §9。

| 第三方单头用法 | 收敛后写法 |
|:---|:---|
| `Json::parse(s)` | `json::parse(s)` → `Result<Value>` |
| `Json::parse(s, nullptr, false)` + `is_discarded()` | `if (auto r = json::parse(s)) { … }` |
| `try { parse } catch (parse_error&)` | Result 解包（`r.ok()` / `r.error()`） |
| `j["k"] = v;`（写） | `j.set("k", v);` |
| `j["k"].get<T>()`（读，可缺失） | `j.as_or<T>("k", fallback)`（空安全，不隐式插入） |
| `j.at("k").get<T>()`（读，保证存在） | 判空后 `j.at("k")->as<T>()`，或 `j.get<T>("k")` |
| `j.contains("k")` | 同名保留 |
| `j.erase("k")` | `j.erase("k")`；JSON Pointer 写路径用 `json::erase_pointer` |
| `for (auto& [k, v] : j.items())` | `for (auto e : j.entries())`，取 `e.key` / `e.value` |
| `j.push_back(v)` / `j.emplace_back(...)` | `push_back(v)`（不提供 `emplace_back`） |
| `j.dump()` / `j.dump(2)` | `json::dump(j)` / `json::dump(j, {.indent = 2})`，返回 `Result` |
| `a == b` | 同名；**语义收严为同类型比较**——跨数值类型不再相等（`1 != 1.0`） |
| `is_boolean` / `is_number_integer` / `is_number_float` | `is_bool` / `is_integer` / `is_double` |
| `json::json_pointer(p)` | `json::find_pointer(root, p)` / `resolve_for_write` / `erase_pointer` |

⚠️ **ADL 命名冲突约束**：仓内已存在域级函数 `aurora::serialization::from_json` 与成员 / 域级
`to_json`，故自有 JSON 模块**不得**定义可被 ADL 命中的同名自由函数模板。其转换入口一律为成员 /
静态函数（`parse` / `dump` / `as<T>` / `as_or`），且 `aurora::json` 与 `aurora::serialization`
之间不得 `using namespace` 互相引入。

部分控件的序列化 `type` 名与 C++ 类名不同（`Image` → `ImageView` / `ImageViewProps`）。

### 2.2 API

本表函数除 `list_all_schemas` / `describe_component_view` / `list_all_schema_views` 外均位于 `aurora::serialization` 命名空间（**不是** `aurora`）。这三个声明在 `serialization` 块之外，属 `aurora` 命名空间（`serialization.h`，与 `list_all_components` / `describe_component` / `search_components` 同区），调用写作 `au::list_all_schemas()`。

| 函数 | 签名 | 位置 |
|:---|:---|:---|
| `to_json` | `[[nodiscard]] auto to_json(const Widget &w) -> Json` | `serialization.h` |
| `from_json` | `[[nodiscard]] auto from_json(const Json &j) -> Result<std::shared_ptr<Widget>>` | `serialization.h` |
| `diff` | `[[nodiscard]] auto diff(const Json &a, const Json &b) -> std::vector<JsonPatchOp>` | `serialization.h` |
| `diff_into` | `auto diff_into(const Json &a, const Json &b, const std::string &path, std::vector<JsonPatchOp> &out) -> void` | `serialization.h` |
| `apply_patch` | `auto apply_patch(Json &target, const std::vector<JsonPatchOp> &patch) -> void` | `serialization.h` |
| `to_yaml` | `[[nodiscard]] auto to_yaml(const Widget &w) -> std::string` | `serialization.h` |
| `component_schema` | `[[nodiscard]] auto component_schema(const std::string &name) -> Json` | `serialization.h` |
| `component_schema_view` | `[[nodiscard]] auto component_schema_view(const std::string &name) -> std::shared_ptr<const Json>` | `serialization.h` |
| `list_all_schemas` | `[[nodiscard]] auto list_all_schemas() -> std::vector<Json>` | `serialization.h` |
| `describe_component_view` | `[[nodiscard]] auto describe_component_view(const std::string &name) -> std::shared_ptr<const Json>` | `serialization.h` |
| `list_all_schema_views` | `[[nodiscard]] auto list_all_schema_views() -> std::vector<std::shared_ptr<const Json>>` | `serialization.h` |

**只读视图**：`*_view` 入口返回缓存持有的同一份 schema（命中时只做引用计数递增，不做深拷贝），按值入口保持原契约。视图可在任意时长持有——重注册或缓存失效只影响之后的查询，已取得的视图继续指向当时的快照。只读消费端（prompt 构建、代码生成、校验）应优先用视图；需要独立对象或向外交付 `Json` 值的边界仍用按值入口。

`to_yaml` 有 `Widget` 与 `Json` 两个重载；**YAML 只有输出方向，无 `from_yaml`**。

**发射契约**（`widget/yaml.h`，逐条由 `tests/unit/utest_yaml.cpp` 的 `yaml_block_form_exact_lines` 等用例锁定）：

1. **缩进**：固定 2 空格一级，无 Tab、无行尾空格；顶层不缩进。
2. **嵌套容器一律块形态**：对象/数组作为**键的值**时，先写 `key:` 再换行，子块整体下沉一级缩进。把嵌套映射内联在 `key:` 同一行（`props: {width: 100}`）抹掉了层级，产出的不是合法 YAML——这是曾经的缺陷形态，勿回归。
3. **空容器只在值位置内联**：`key: {}` / `key: []`；标量与空容器之外不存在内联形态。非空容器任何时候都走块形态。
4. **列表项**：每项 `- ` 起一行，行首缩进为父级 + 1。项本身是容器时，其块首行由 `- ` 前缀接管（`- ` 恰占两列，与一级缩进同宽），其余行天然对齐在同一列，故只需削掉子块首行的前导空格。嵌套数组因此形如 `- - 1`。
5. **标量形态**：`null` / `true` / `false` 小写；整数原样；浮点数保证带小数点或指数位（`2` → `2.0`），NaN/无穷用 `.nan` / `.inf` / `-.inf`。
6. **字符串按需加引号**：空串、YAML 保留字/布尔字面量（`yes`/`on`/`~` 等大小写变体）、可被整体解析为数字的串、含 YAML 特殊字符、首尾带空白的串，一律双引号包裹并转义 `" \ \n \r \t`；其余裸写。键名走同一判定。

```cpp
au::Json json = au::serialization::to_json(my_tree);          // 返回 au::Json（非 std::string）
auto restored = au::serialization::from_json(json);           // 返回 Result，使用前判 ok()
if (!restored.ok()) { /* restored.error() 含 code / message / hint */ }

auto patch = au::serialization::diff(before_json, after_json);
// [{op:"replace", path:"/children/1/props/label", value:"Updated"}]
au::serialization::apply_patch(json, patch);                  // 第一参数是 au::Json（非 widget 树）
```

**失败语义**：`from_json` 返回 `Result`，失败经 `Result::Error` 表达，**不抛异常、不产出半合法的树**。节点缺 `type` 或类型未注册即失败；嵌套深度超过 `AURORA_DEFAULT_MAX_WIDGET_DEPTH` 返回 `widget-depth-exceeded`。

组件通过 `serialize_props` / `deserialize_props` 虚钩子声明可序列化属性。

### 2.3 组件工厂注册表

`serialization::WidgetRegistry`（`serialization.h`）:

| 方法 | 签名 |
|:---|:---|
| `instance()` | 静态，返回 `WidgetRegistry&`（`serialization.h`） |
| `register_factory(type, WidgetFactory)` | 注册工厂（`serialization.h`） |
| `make(type, props)` | `[[nodiscard]] auto make(const std::string &type, const Json &props) const -> Result<std::shared_ptr<Widget>>`（`serialization.h`） |
| `list_types()` | `[[nodiscard]] auto list_types() const -> std::vector<std::string>`（`serialization.h`） |

`WidgetFactory = std::function<Result<std::shared_ptr<Widget>>(const Json&)>`（`serialization.h`）。

### 2.4 差分补丁协议

```cpp
struct JsonPatchOp {
    std::string op;    // "replace" | "add" | "remove"
    std::string path;  // JSON Pointer，如 "/children/0/props/show"
    Json value;        // remove 时为空
};
```

协议是 **RFC6902 的子集**，仅支持 `replace` / `add` / `remove` 三类操作，以 JSON Pointer 定位。

数组分支按下标对齐生成 `/items/<i>` 形式的路径，越界侧为 `add` / `remove`。实现对下标路径复用同一块缓冲、并在两侧子树相等时跳过拼接；路径文本、补丁顺序与操作类型与逐个拼接完全一致，只省掉重复分配。

**线格式**：`diff` 的返回值是 `std::vector<JsonPatchOp>`，序列化为**一个裸 JSON 数组**，无信封包装。

```json
[
  { "op": "replace", "path": "/children/1/props/label", "value": "Updated" },
  { "op": "add",     "path": "/children/2", "value": { "type": "Text", "props": { "content": "New" } } },
  { "op": "remove",  "path": "/children/0" }
]
```

`apply_patch` 的第一参数是 `au::Json`（**非** widget 树），因此 AI 可只发部分 UI 树的 patch 做增量修改，不必重传整树。

### 2.5 代码生成

`aurora::serialization::to_code`（`widget/codegen.h`）把结构快照还原为 C++ 源码，三个重载：

| 重载 | 位置 |
|:---|:---|
| `to_code(const Json &node, int indent = 0, std::string_view ns_prefix = "aurora") -> std::string` | `codegen.h` |
| `to_code(const Json &node, CodeStyle style, int indent = 0, std::string_view ns_prefix = "aurora") -> std::string` | `codegen.h` |
| `to_code(const Widget &w, std::string_view ns_prefix = "aurora") -> std::string` | `codegen.h` |

```cpp
enum class CodeStyle : std::uint8_t { Fluent, StepByStep, DesignatedInit };   // codegen.h
```

| 枚举值 | 生成形态 |
|:---|:---|
| `Fluent`（默认） | 链式构造表达式：叶控件 `au::Type(au::TypeProps().set_key(值)…)`，子节点是构造首参的容器 `au::Column({子项}, au::ColumnProps()…)`，不在名单内的类型 `au::Type{子项}` / `au::Type{}` |
| `StepByStep` | `auto w = au::Type{…}; w.set_key(值);`（或 `w.key = 值;`）分步赋值形式，唯一**完整**承载全部落点的风格 |
| `DesignatedInit` | **`Fluent` 的逐字节别名**，不另开发射路径。指定初始化器要求 `*Props` 的公有同名成员，而属性迁到链式形态后 18 型字段一律私有（`au::ButtonProps{ .label = "OK" }` 编译红）、其余 58 型不在发射名单内（属性按能力边界省略，见下表）—— 没有一条产物再发设计符。枚值保留只为 CLI `--style di` / MCP / Inspector 的 `style=2` 不破约，`itest_to_code` 逐字节钉住两风格同产物 |

**风格能力表**（`Fluent` 与 `DesignatedInit` 是同一条构造表达式管线的两个名字，`StepByStep` 另走语句管线；差别只在「能否承载某一类落点」）：

| 属性类别 | Fluent / DesignatedInit | StepByStep |
|:---|:---|:---|
| 链式形态 `*Props` 的自有属性（`props_chain_writers` 的 18 型，字段私有、公共面只有 `set_<键>`） | ✅ 发 `au::Type(au::TypeProps().set_key(值)…)`；子节点是构造首参的容器发 `au::Column({子项}, au::ColumnProps()…)` | ✅ `w.set_key(值)` |
| 不在链式写件名单内的类型（其余 58 型）的自有属性 | ❌ 没有能装入属性的构造入口，只发 `au::T{}` / `au::T{子项}`（臆造 `au::StackProps` 会编译失败） | ❌ 字段是 protected + 访问器，同名赋值编译不过，故**未登记落点的键一律省略并告警** |
| 基类属性（`width`/`height`/`show`/非 Text 的 `overflow`/a11y 三键） | ❌ 不是 `*Props` 成员，构造表达式无从安放，一律省略 | ✅ 链式 setter / 公有成员 / `set_*()` |
| 嵌套成员路径（成员为结构体、需逐子键写入的落点） | ❌ 构造表达式承载不了「逐子键写入」这件事 | ✅ `w.成员.子键 = 值;` |
| setter-only 落点（`Stack.fit`、`Skeleton` 的色 / 高亮 / 时长三键、`TitleBar` 的四键…） | ❌ 落点所属类型都在 18 型之外，表达式片段里没有这种调用 | ✅ `w.set_duration(1.5);` |

### 2.5.1 发射管线：一切落点须可核对

`emit_props` 的每个键都要先经 **「类型自描述 + 落点登记表」** 换算成真实写入路径，才决定发射还是省略：

1. **取值形态分派**（`emit_prop_value`）：`bool` / `int` / `float` / `double` / `string` / `LocalizedString`（字符串形态命中 string 分支）/ `Color`（`[r,g,b,a]`）/ `Length`（`["px",N]`、`["percent",N]`、`{}` 旧格式、`"auto"`/`"fill"`，以及 schema `props` 表 `default` 里那种**裸数字**——按 px 语义包成 `au::px(N)`，因为 `Length` 不可由 `float` 隐式转换）/ `EdgeInsets` / 枚举（由 schema `enum`/`enum_cpp`/`flags` 驱动，见下条）。产物命名空间前缀默认 `aurora`（调用方可用 `ns_prefix` 参数改传 `"au"` 等），控件类不在 `aurora` 直属时（在册 76 型只有 `WebView`，真身 `aurora::webview::WebView`）沿用 schema 给出的子命名空间，类名、`*Props` 聚合名与枚举限定名共用这一前缀—— 漏掉任一处都不是「少发一条属性」，而是产出一个不存在的名字。
2. **枚举还原只认 schema 三键**（`descriptor_enum_expression`）：`props[].enum` 给合法成员名、`props[].enum_cpp` 给相对 `aurora` 的 C++ 限定路径、`props[].flags` 标记位掩码数组形态；`type` 只作扁平分类与可赋值性判断，不再充当 C++ 类型名来源，也不再有 `enum_type_for_key` 静态表、忽略大小写匹配、旧数字 / 小写回译或内置 `font_weight` 专用分支。取值必须与成员名**精确匹配**（`"Center"` 发射 `aurora::TextAlign::Center`，`"center"` / `"700"` / 未声明成员不发射）；`flags` 数组值映射为按位或表达式。非法枚举值经 `AURORA_LOG_WARN("codegen", ...)` 告警并省略该属性赋值。
3. **表序**：链式写件续在同一个 `TProps()` 之后，形态本身**没有**顺序约束（曾有的是指定初始化器的「乱序 GCC 直接报 `designator order … does not match declaration order`」，该判据随指定初始化器一并退出）。发射前仍按 `props` 表的数组下标（即权威表的点名序）稳定排序，为的是产物与 schema、描述符逐行可对照 —— 快照 JSON 的键是字典序，不排就会漂。StepByStep 的语句序无约束，沿用同一顺序便于两风格逐行对照。
4. **落点换算**：链式形态的 18 型不进登记表 —— 词根与序列化键同名，落点直接由键名推出 `set_<键>`（这是读面词根规则在发射侧的兑现）。其余键查 `prop_target` 登记表得「成员路径 / 嵌套路径 / setter 名」，基类键走 `base_target`。**表外键的查表默认（同名直接赋值）只是回退值**，两条发射路径都在取落点之前把它滤掉（表达式问 `expressible`、语句问 `statement_assignable`），所以当前没有产物走到赋值那一支；它保留是给「登记表新增一档落点」留的默认，不是「同名公有成员可直写」的承诺。`no_write_path` 显式登记「确认无写入通道」的键（`Scroll.offset`/`LazyRow.offset` 是运行态、`Image.image_width`/`image_height` 是解码派生值、`Skeleton.width`/`height` 需成对的 `set_size()`），`is_base_key` 则处理基类布局键：`Text` 的文本溢出已独立为自有键 `text_overflow`（`TextOverflow`）并走普通描述行发射，基类 `overflow` 对所有控件（含 `Text`）都按 `OverflowStrategy` 发射；`Skeleton` 的 `width`/`height`、`TitleBar` 的 `height` 仍是控件自有键，不得按基类 `Length` 发射。发射集合只由输入快照键决定，不按「默认值相等省略」筛选。

### 2.5.2 能力边界：宁缺不伪

写不出合法 C++ 的属性/子节点**一律省略并在 stderr 告警**（`AURORA_LOG_WARN("codegen", …)`），既不产出编译不过的语句，也不静默丢语义：

- **类型没有通用构造入口**（`is_bespoke_ctor`，21 项）：位置参数构造（`Badge(count, child)`、`Drawer(content, panel, side, width)`、`Splitter`、`TabBar`、`PageView`、`Show`、`Timer`、`VideoPlayer`…）、类模板需实参（`Provider`/`Repeater`/`ReorderableList` 及其三个 `*Provider` 别名）、子树由运行时构建闭包产出（`BreakpointBuilder`）、或子项本就惰性构建（`LazyRow`，`children_policy = "virtual"`）。对它们只生成空构造，**告警丢弃子节点**——硬编位置参数实参等于臆造 API。
- **连空构造都不存在**（`is_unconstructible`，8 项：`Dismissible`/`Hero`/`LocaleProvider`/`MediaQueryProvider`/`Provider`/`ReorderableList`/`Repeater`/`ThemeProvider`）：产物按真实类型名发射 `au::T{}` 并告警点名「须手工补构造实参」，不改写成别的控件（替换比报错更难发现）。名单曾登记 `BreakpointBuilder` 并把成因写成「不在 `aurora` 命名空间下」——该理由与源码不符（它在 `aurora` 内且有 `= default` 构造），矩阵实测 `au::BreakpointBuilder{}` 可编译，故已移出；同一轮补入 `Dismissible`（只有 `Dismissible(Node child, …)` 位置构造，无默认形态，此前漏登记故不告警）。
- **只可 `shared_ptr` 持有**（`shared_ptr_owned`，1 项：`WebView`）：拷贝与移动均 `= delete`，`Node` 的按值构造（内部 `std::make_shared<T>(std::forward<W>(w))` 要求可移动）编译不过。表达式风格发射 `au::Node{std::make_shared<au::webview::WebView>(au::webview::WebViewProps()…)}`，分步风格声明 `auto __wN = std::make_shared<…>()`、写件走 `->`、交给父节点时拷贝指针副本而非 `std::move`。这与库内既有的使用形态一致（`utest_web_view` / `utest_offscreen` 一律 `std::make_shared<webview::WebView>`）。
- **字段为 protected 且未登记 setter** 的类型（`Slider`/`Checkbox`/`Chip`/`Popup`…）：StepByStep 省略该属性并告警。全量类型体检（73 类型 × 550 条默认属性，**属性面批量迁移前的读数，本批未重跑**）中，StepByStep 发射 342 条、告警省略 208 条；把 208 条补齐需要逐类型登记真实 setter，属可选增强，不影响产物可编译性。
- **取值形态无法还原**（如枚举属性给了数字、或命中 `Image`/`FlexWeight`/`Flex`/`Json` 这 4 类无专用分支的形态）：告警省略，不再静默。

表达式风格的构造形由 `emit_node` 决定，**每条分支都必须是可编译的真实构造**（在册 76 型的实测落点见末列）：

| 分支 | 判据 | 发射形态 | 落点 |
|:---|:---|:---|---:|
| 0 | 只可 `shared_ptr` 持有（`shared_ptr_owned`） | `au::Node{std::make_shared<au::T>(au::TProps().set_x(…))}` | 1 型 |
| 1 | 不在链式写件名单内（`!props_chain_writers`，即无聚合的 58 型） | `au::T{}` / `au::T{ 子项 }` | 58 型 |
| 2 | 有链式写件、本节点无子节点 | `au::T(au::TProps().set_x(…))` | 12 型 |
| 3 | 子节点是构造首参的容器（`kids_first_ctor`：`Column`/`Row`/`Grid`） | `au::T({ 子项 }, au::TProps().set_x(…))`，无属性时免 `Props` 形参 | 3 型 |
| 3b | 子节点是构造首参的单子容器（`single_child_first_ctor`：`Scroll`/`PullToRefresh`） | `au::T(子节点, au::TProps().set_x(…))`，无属性时 `au::T(子节点)` | 2 型 |
| 4 | 有子节点却两者皆非 | 告警丢弃子节点，只发 `au::T(au::TProps()…)` | 0 型 |

本表曾有第六条「免 `Props` 包裹的多子扁平容器」（判据 `is_flat_container`，名单 `Column`/`Row`/`Stack`/`Grid`/`Scroll`/`Card`）与第七条「`*Props` 里仍带 `.children` 成员的聚合容器」兜底发射 `.children = { 子项 }`。两档现都已删除：前者的六型里四型改走 3/3b、`Stack` 走 1、`Card` 在库里根本没有这个类型；后者的产物在字段私有化之后编译红。分支 4 因此是**给「新增容器却忘了登记构造槽」预留的守卫**，不是当前任何一种控件的形态。

**产物可编译性的验证口径**：`tests/integration/itest_to_code.cpp`（31 例）锁形态，其中「DesignatedInit 与 Fluent 逐字节相同」「子节点槽守卫产物仍可编译」两例钉住本节上面的别名裁决与分支 4，「带子命名空间的类型落在自己的子命名空间里」「禁复制与移动的类型经 `make_shared` 落进 `Node`」两例钉住 `cpp_namespace` 的三处拼名与分支 0（含作为子节点时的指针副本交出，并断言产物里不出现 `std::move`）。另有全量「类型 × 3 风格」产物逐条 `g++ -fsyntax-only` 体检与真实 UI 树 fixture（`tests/fixtures/ai_compat/`）锁可编译性 —— **该矩阵的名单与读数取自属性面批量迁移之前（73 型 × 3 风格：fluent 65/73、di 65/73、step 65/73，缺的 8 项恰是 `is_unconstructible` 名单；fixture 11 棵树 × 3 风格产物 33/33 全通过），本批未重跑**，schema 现为 76 型，故三个数字都是过期读数，只作方法留档；迁移后 `di` 档与 `fluent` 档由同一条发射路径产出，逐字节相同属构造上的事实（由 `itest_to_code` 的样本断言背书），不是重跑矩阵的实测。矩阵须按**每类型一座独立 TU**编译：把全部产物拼进单座大 TU（省时但）会被 GCC 的级联报错污染——一处失败即波及后续命名空间，实测把 65/73 误报成 50/73、18/73，归属不可信。

**该体检已常驻化**：`tools/gen/gen_codegen_matrix.cpp` 按 `aurora_api.json` 的在册类型生成矩阵，`tests/integration/itest_codegen_matrix.cpp` 整份 include 后随 runner 编译，于是「产物可编译」由编译器判定、不再依赖一次性手工体检。当前读数：76 型中 **68 型 × 3 风格 = 204 格全编译**（fluent 68/68、di 68/68、step 68/68），其余 **8 型**登记在 `tools/gen/codegen_matrix_exemptions.txt`：6 个模板 / 别名型（`Provider` / `Repeater` / `ReorderableList` 与三个 `*Provider`）与 2 个仅位置构造型（`Hero` / `Dismissible`），两类都是设计边界而非缺陷。`WebView` 曾以「可构造但禁复制与移动」列在豁免清单里，`shared_ptr_owned` 发射分支落地后已可编译并从清单移除——那次是矩阵当场抓到的真实产物缺口，不是设计边界。清单是实测基线：新增控件自动进矩阵，某型修好后须手工删除对应条目，否则不会自动纳管。清单自身受一条一致性判据守护——每条豁免都必须落在 codegen 的告警面（`is_unconstructible` ∪ `is_bespoke_ctor`）内，否则说明出现了「codegen 以为能发、实际编不过」的产物缺口，必须在发射侧修掉而不是登记成设计边界；`WebView` 的 `shared_ptr_owned` 分支正是被这条判据逼出来的。

与本段旧体检的口径差异如实登记：本矩阵把全部可编译格**拼进单座 TU**，而非每型一座独立 TU。旧口径的级联污染风险由豁免清单前置吸收（已知不可编译的型根本不进编译面）；若将来新增某型失败，clang 的报错仍逐条归到 `codegen_matrix.inc` 的行号，必要时以 `--dump <Type>` 单独核对三种产物。GCC 腿若出现归属混乱，按同一分工处置。

```cpp
std::string code = au::serialization::to_code(json, au::serialization::CodeStyle::Fluent);
```

---

### 2.6 自然语言 → UI

分三层，**红线是核心零网络依赖**：本库绝不发起 HTTP 请求，调用 LLM 的是外部 Agent。

| 层 | 符号（`app/`） | 作用 |
|:---|:---|:---|
| 确定性生成 | `generate_ui(description) -> Result<Json>`<br>`validate_generate_ui(description) -> bool`（`generate_ui.h`） | 关键词匹配（**不依赖 LLM**）。覆盖面由 `serialization::list_all_components()` 派生 —— 新增控件无需改代码即可被识别；另有口语别名表。文案属性写**控件真实读的键**（`Text`→`content`、`Button`→`label`），不再硬编码 `text` |
| prompt 投影 | `build_ui_prompt(types, opt) -> std::string`<br>`ui_prompt_for(description) -> std::string`（`ui_prompt.h`） | 把 schema 压缩成一段紧凑文本供外部 LLM 消费。`UiPromptOptions{include_children_policy, include_defaults, include_examples, max_types}`。`ui_prompt_for` 先用关键词探测相关类型、再补上 `Stack`/`Column`/`Row`/`Text`，避免把全量 schema 塞进上下文 |
| 自修复环 | `repair_ui_tree(tree) -> Json`<br>`generate_ui_repair(description, llm = {}, max_attempts = 3) -> UiRepairResult`（`ui_prompt.h`） | 机修 + 重试。**机修优先**：未知类型（大小写/拼写）、缺属性（按 schema `props` 表的 `default` 回填）、`children_policy=none` 却带子节点（丢弃）三类可确定性修好，不浪费一次 LLM 往返。修不了的才把 `ValidationError{path,message,suggestion}` 拼进 prompt 让 LLM 重来 |

`GenerateUiFn = std::function<Json(const std::string &prompt, const std::vector<ValidationError> &errors)>`
由调用方注入；**不注入时只用关键词生成 + 机修**，仍然自洽可测。`UiRepairResult` 带逐轮 `history`
（每轮的产物 / 错误 / 是否机修好），供人或 AI 自省「为什么没修好」。

MCP 侧对应三个工具：`generate_ui` / `build_ui_prompt` / `repair_tree`。

---

### 2.7 JSON 热重载

`HotReload`（`app/hot_reload.h`）：监视 JSON 变化 → `from_json` 重建整棵树，并保留上一棵树里源文件**未显式声明**的属性值。

- **状态保留按「树路径」而非 id**：`Widget::id` 不经 JSON 往返（`serialize_props` 不含 id、`from_json` 也不读），故按 id 匹配在热重载下根本对不上 —— 树路径（`"0"` / `"1/2"`，与 `Inspector::find_node` 同格式）只要结构没变就稳定，且无需给 `Widget` 增加新虚接口。
- **只回填标量**（string / number / boolean）：回调、订阅者、复杂对象无法经 JSON 表达。
- **源文件显式声明的值永远优先**：热重载不该把用户刚改的 JSON 覆盖回去。
- 只对**新旧都存在**的路径回填；结构重排后宁可少恢复几项也不猜。仅保留标量属性，不保留订阅者。
- 逐节点状态经 `Inspector::set_prop` 落回活控件。

---

## 3 控件树检查

UI 树 dump 统一以 `widget/inspect.h` 内的**自由函数**提供，**不提供 `Widget::dump()` 成员方法**——富格式需求由 `dump_tree_rich` 覆盖，避免为每个控件重复实现 dump 逻辑。

| 函数 | 说明 |
|:---|:---|
| `dump_tree(root)` | 人类可读缩进树 |
| `dump_tree_rich(root, depth = 0, tree_chars = true)` | 富格式树，含 `#id` / bounds / visible / text / style / listeners，以 `├─ └─ │` 连接 |
| `dump_tree_json*` / `dump_tree_json_full(root) -> Json` | JSON 快照；`dump_tree_json_full` 含属性（每节点 type / props / children），持有焦点者另有 `focused: true`（只在为真时出现，无焦点节点不增键） |
| `widget_tree_to_items(root) -> std::vector<TreeItem>` | Widget 树 → TreeItem 树（供 `TreeView` 消费） |
| `find_node_by_path(root, path) -> Node` | 按索引路径定位节点（如 `"0/2/1"`）。只沿 `child_nodes()` 下降 ⇒ 到不了虚拟化容器的子树 |
| `find_widget_by_path(root, path) -> Widget *` | 同上，但返回裸控件指针、下降全程走**统一子节点遍历** ⇒ 可跨越虚拟化容器；越界或非法路径段返回 `nullptr` |
| `get_widget_props(w) -> Json` | 获取 Widget 属性快照（`describe` + `serialize_props`） |
| `set_widget_prop(w, key, value)` | 单属性回写（经 `deserialize_props`） |
| `collect_widget_boxes(root) -> std::vector<WidgetBox>` | 把控件树拍平成「布局盒表」（`{path, type, bounds}`）。**输出顺序即先序**，是差异归因 tie-break 依赖的契约 |
| `diff_trees(old, new) -> std::vector<WidgetPatchOp>` | 逐节点产出把旧树变成新树的**属性补丁**（最小 patch，非整树替换）；只比较公共前缀，不越界 |
| `trees_differ_structurally(old, new) -> bool` | 是否存在属性补丁**表达不了**的结构差异（类型变了 / 某层子节点数不同）；为真时调用方须整树替换 |

`dump_tree_rich` 输出形态：

```text
Column#root { bounds:[0,0,640,480]; visible:true; listeners:[on_click] }
├─ Text#title { bounds:[20,20,200,24]; text:"Hello"; style:{font_size:24} }
└─ Button#ok  { bounds:[20,52,88,36]; text:"Click"; listeners:[on_click] }
```

`Node` 标识由 `Widget::set_id(std::string_view)` / `id()` 提供，`dump_tree_rich` 经 `#id` 渲染。

**子节点枚举与路径寻址必须同源。** 虚拟化容器（`NavigatorHost`、`LazyList`、`GridView`、`TransitionLayer` 等）把子节点存在 `Node` 之外的私有表中，按约定**不覆写** `child_nodes()` —— 它们没有可交出的 `Node`，只经 `for_each_child` 暴露子树（`widget/a11y_tree.h` 采用同款兜底）。因此树快照的枚举（`dump_tree_json_full`）与按路径的寻址统一走 `for_each_child_unified`：`child_nodes()` 非空则用其一，为空则回退 `for_each_child`。两处若取不同遍历源，同一路径在树快照与单控件查询下会指向不同控件 —— 这是本模块的核心不变量，新增遍历相关能力时须一并遵守。

`find_node_by_path` 只沿 `child_nodes()` 下降，故**到不了**这类容器的子树；且它会把某一层的 `child_nodes()` 拷进临时容器，副本析构会清掉该层**兄弟节点**的 `layout_parent_`，脏标记传播随之断裂。需要跨越虚拟化容器、或不想引入该副作用（如 HTTP / MCP 这类按路径寻址的入口）时，用 `find_widget_by_path`。

`aurora::Inspector`（`inspector/inspector_api.h`，实现 `src/aurora/inspector/inspector_api.cpp`）是操作 UI 树的统一编程门面：全静态方法、仅主线程，各方法委托上表自由函数或组件注册表，无新增运行时开销。除树导出（`tree_text` / `tree_rich` / `tree_json` / `tree_json_full`）外，还提供：

| 能力 | 成员 | 说明 |
|:---|:---|:---|
| 节点查询 | `query(type, root)` / `get_state(path, root)` / `find_node(root, path)` / `find_widget(root, path)` / `widget_info(w)` | 按类型名检索、按路径取状态片段、按索引路径定位节点（`find_node` 返回 `Node` 副本、只走 `child_nodes()`；`find_widget` 返回裸指针、走统一遍历，可跨越虚拟化容器，两条路径的取舍见 §3）、Widget 完整信息 |
| 属性读写 | `get_prop(w)` / `get_prop_value(w, key)` / `set_prop(w, key, val)` / `apply_patch(root, patch)` | 单属性回写返回 `Result<void>`；`apply_patch` 把 JSON Patch 逐条经 `set_prop` 应用到树 |
| 交互模拟 | `simulate_click(w)` / `simulate_drag(w, dx, dy)` / `simulate_scroll(w, dx, dy)` / `simulate_text_input(w, text)` / `simulate_pointer(w, position, action)` | 合成事件经 `EventDispatcher` 走真实命中测试 + 冒泡派发。前四者为**目标式**：派发根与坐标原点均为 `w` 自身、指针取 `w` 中心，故不依赖控件在树中的绝对位置（无需先绘制，但目标须已布局——未布局时尺寸为零、中心退化为自身原点）。`drag` 派发 Press（中心）→ Move（中心+delta）→ Release（终点）。目标不可命中时返回 `GeneralNotSupported` 且不派发、不改状态。<br>`simulate_pointer` 为**坐标式单步**：在 `w` 本地坐标系给定点派发单个 `MouseEvent`（仅 `Press`/`Move`/`Release`，其余动作返回 `GeneralNotSupported`），且只对 `Press` 预先做命中校验——`Move`/`Release` 放行，因为真实拖拽正是靠派发器的 `pointer_capture_`（Press 时缓存的命中链）把后续 Move 继续投给按下的控件。用途：拖拽带不在控件中心时（`Splitter` 分隔条、滚动条滑块、Slider 轨道任意位）逐步合成连续拖拽 |
| 组件发现 | `components()` / `component_schema(name)` | 已注册组件 schema 列表 / 单组件 schema |
| 代码生成 | `to_code(root)` | UI 树 → 源码（转发 §2.5） |
| 验证 | `validate(root) -> std::vector<Diagnostic>` | 整树验证（`inspector_api.h`） |
| 变化订阅 | `subscribe_changes(cb)` / `unsubscribe(id)` / `notify_changes(patch)` | `mark_needs_paint` / 布局标脏时向订阅者广播补丁，返回订阅 id |

---

## 4 InspectorPanel

`InspectorPanel`（`widget/inspector_panel.h`）是左右分栏的检查器控件：左侧树形浏览器展示 Widget 层级，右侧属性面板展示选中 Widget 的类型与属性值。支持分隔条拖拽调整比例、运行时属性回写。

| 方法 | 说明 |
|:---|:---|
| `InspectorPanel(root_getter, ratio)` | 构造：接受目标树获取函数 + 左侧树占比 |
| `set_root(getter)` | 设置 / 更新目标树 |
| `refresh()` | 刷新树映射与属性面板 |
| `on_select_widget` | 选中 Widget 回调 |
| `selected_widget()` | 当前选中 Widget 指针 |
| `current_props()` | 属性名值对列表 |
| `export_code()` | 将当前 widget 树导出为 C++ 源码字符串 |
| `on_export_code` | 「Export Code」按钮点击回调，参数为生成的代码字符串 |

`export_code()` + 「Export Code」按钮 + `on_export_code` 回调实现「Inspector → 代码」闭环。

---

## 5 InspectorServer（远程 HTTP）

`InspectorServer`（`inspector/inspector_server.h`）是 localhost-only HTTP 服务器，暴露 REST 端点供外部 Inspector 工具远程访问运行时 widget 树。跨平台传输经同步阻塞工具面 `aurora::net::blocking`（建立，§4 归位为「仅供非 UI 线程的工具与测试宿主」，契约见 [`088-net-core.md`](06-app-platform/088-net-core.md#88-socket-操作层auroranet) §8.8 与 §8.8.16；socket 运行时由库侧随句柄钉住，服务器自身不再持有任何「会话」对象；Windows 的 `ws2_32` / POSIX 的 `pthread` 分别由 `aurora` 与 `aurora_inspector_server` 目标传导），CMake 开关 `AURORA_BUILD_INSPECTOR_SERVER`（默认 OFF）。

```cpp
InspectorServer server{ []() -> au::Node { return build_ui(); } };
server.start(6280);   // 启动 HTTP 服务器（默认端口 6280），后台线程运行
server.is_running();
server.port();
server.stop();        // 停止并 join 工作线程
```

| 方法 | 说明 |
|:---|:---|
| `InspectorServer(root_getter)` | 构造：接受返回 `Node` 的函数 |
| `start(port = 6280) -> bool` | 启动，后台工作线程运行，成功返回 `true` |
| `stop()` | 停止服务器并 join 工作线程 |
| `is_running() -> bool` | 查询是否运行中 |
| `port() -> uint16_t` | 返回监听端口（未启动返回 0） |
| `set_surface_getter(std::function<Surface*()>)` | 注入 Surface 获取器：调试端点（`snapshot` / `state`）借此访问运行时 Surface；可选，未设置时这两类端点返回 400。`pick` 不依赖（未设置时以根控件尺寸为命中范围） |
| `set_window_tree_getter(std::function<Node(std::uint32_t)>)` | 注入「按窗口 id 取树根」获取器（多窗口）：`GET /api/tree?window=<id>` 借此返回指定窗口的树；可选，未设置时带 `window` 参数返回 400。回调经主线程 marshal 执行（与 `Surface` 的 main-thread-only 约束一致）；无效 id 应返回空 `Node`，路由层据此回 404 |

### 5.1 REST 端点

凡触碰活动 widget 树的端点（`/api/tree`、`/api/widget/*`、`/api/patch`、`/api/yaml`、`/api/find`、`/api/input/*`、`/api/debug/{tree,pick}`）一律经主线程 marshal 执行，树端点由 `InspectorServer::Impl::on_tree` 统一派发：树在帧内会被增删（重排、虚拟化行回收），accept worker 线程直接下树遍历即与改树并发并读到已释放节点（宿主表现为 `0xC0000005`）。`tree_mutex` 与遍历在同一闭包内持取，只负责串行化并发 inspector 请求；`root_getter` 本身复制根 `shared_ptr`，同样必须在主线程调用；根为空统一回 500。

| 方法 | 路径 | 说明 |
|:---|:---|:---|
| GET | `/api/tree` | 完整 widget 树 JSON；`?window=<id>` 取指定窗口树（需 `set_window_tree_getter`），无效 id 回 404、未注册 getter 时带 `window` 参数回 400 |
| GET | `/api/widget/{path}` | 单 widget 属性 JSON（`path` 为索引路径如 `0/1/2`） |
| PUT | `/api/widget/{path}/{prop}` | 回写指定属性（请求体为 JSON 值） |
| POST | `/api/patch` | **最小属性补丁**：请求体为 JSON **数组**，每项 `{path, value}`，`path` 形如 `/1/content`（最后一段是属性名，其余为索引路径，根为空）。一次请求批量回写，交由 `Inspector::apply_patch`；非数组返回 400，属性写失败返回 400 并带原因。**只覆盖属性**，结构性增删无法表达（见 `trees_differ_structurally`） |
| GET | `/api/components` | 全部已注册组件 schema 列表 |
| GET | `/api/yaml` | 当前 widget 树的 YAML 格式字符串 |
| POST | `/api/to_code` | UI 树 → C++ 代码。请求体可含 `style` 参数：`0`=Fluent、`1`=StepByStep、`2`=DesignatedInit（`0` 的别名，产物逐字节相同，见 §2.5）；`style` 存在但非整数返回 400，越界整数回退 Fluent |
| POST | `/api/input/{click\|scroll\|drag\|text\|pointer}` | 交互模拟：以 `path` 命中的控件为派发根与坐标原点合成事件，经 `EventDispatcher` 走真实命中测试 + 冒泡派发。请求体须为对象且 `path` 为字符串（空串=树根）；`scroll`/`drag` 另取数值 `dx`/`dy`（缺省 0；drag 为目标中心起算的拖拽位移），`text` 另取字符串 `text`，`pointer` 另取字符串 `phase`（`press`\|`move`\|`release`，必填）与可选数值 `x`/`y`（控件本地 dp，缺省为该控件中心）——单步派发一个指针动作，供调用方自行合成跨子区域的连续拖拽。前四种为**目标式**（指针取控件中心），`pointer` 为**坐标式**。经主线程 marshal 执行，成功返回 `{status:"ok", action, widget_path}`；路径不存在 404、目标存在但不可派发 400、字段类型不符 400、方法非 POST 405 |
| GET | `/api/find` | 按 key/type/text 定位控件：`?key=<Node::set_id 标识>&type=<type_name>&text=<文本>`，至少给一个参数（否则 400），多参数 AND。返回 `{matches:[{path, type, id}], count}`——`path` 为索引路径（根为空串），与 `/api/widget/{path}`、`/api/input/*` 同口径，可直接喂给寻址端点；`text` 比对文本类属性启发式（`content\|text\|label\|value\|hint\|placeholder`，与 `TestController::find_by_text` 同源）。遍历走 `child_nodes()` 原存储 const 引用（不构造 `Node` 副本，活树安全）；虚拟化容器（不覆写 `child_nodes()`）的子树不可见（与 `find_node_by_path` 同限：宁可少报、不可错报）。零命中回 200 + 空 `matches`（非错误，由调用方裁决）；方法非 GET 回 405。query 值一律先按 RFC 3986 百分号解码再比对（`%20` → 空格、UTF-8 字节序列 → 中文标签，`+` 保持字面量），故含空格/非 ASCII 的 `label` 可直接经 URL 编码定位；畸形百分号（`%zz`、尾部孤立 `%`）按字面量保留，不升级成错误响应 |
| GET | `/api/network` | 进程级网络活动快照（`InspectorJson` 面呈现、最新在前）。查询参数：`limit`（0 = 全部，非负整数）、`host`（精确、ASCII 大小写不敏感、空串 400）、`status`（整数 0..65535）；**先过滤再取 `limit`**，`limit` 不影响 `dropped` / `truncated`。非法参数 400；返回 `{available, count, dropped, truncated, entries}`；Release 回 `{available:false, reason:"AURORA_ENABLE_DEBUG not enabled"}`（200） |
| GET | `/api/network/request?id=<X-Request-Id>` | 同一逻辑请求的多跳展开：返回 `{available, request_id, entry, timelines}`——`entry` 为最新一条活动条目（含 path / host / status / 失败归因），`timelines` 按 `exchange_id` 升序、逐跳带 `StageMark`。缺 `id` 或空串 400；未知 id 404 且**不回显调用方 id**；Release 同上 unavailable。契约与阶段语义见 [`088-net-observe-2.md`](06-app-platform/088-net-observe-2.md#8837-请求时间线与活动条目httpstage--stagemark--httprequesttimeline) §8.8.37、§8.8.39 |

> `/api/input/*` 中 `click`/`scroll`/`drag`/`text` 为「目标式」语义：落点取目标控件中心，故目标须已布局（未布局时尺寸为零、中心退化为自身原点）。`pointer` 是唯一的「坐标式」通道：落点由请求体 `x`/`y` 给定（控件本地 dp），一次只派发一个指针动作，逐步调用即可合成跨子区域的连续拖拽——派发器在 Press 时缓存命中链为 `pointer_capture_`，故后续 `move` 仍会投给被按住的控件，与真实指针一致。失败（路径不存在 / 不可派发 / 参数不符）一律在派发前返回，**不改变任何控件状态**。滚动只派发事件，偏移量不在响应里（控件虽各自序列化 `offset` / `scroll_offset`，但响应体不回传），需要读回偏移请读控件属性或写 C++ 测试。

### 5.2 调试端点

以下端点需先 `set_surface_getter`（除纯 JSON 状态类外）；所有 Surface / 树 / 全局状态读取经**主线程 marshal**（`marshal_opt` / `marshal_json` 经进程级唯一队列 `MainQueue::try_post` 入队、阻塞等待值班循环执行）后返回，与 `Surface` 的 main-thread-only 约束一致。**无在岗循环时 `try_post` 拒入队、端点回 HTTP 503**（不做跨线程直读，也不静默就地执行）。

| 方法 | 路径 | 返回 | 说明 |
|:---|:---|:---|:---|
| GET | `/api/debug/state` | `application/json` | `aurora::debug::surface_state`（Release 返回 `available:false`） |
| GET | `/api/debug/snapshot?source=fb\|win` | `image/png` | `aurora::debug::capture` 写临时 PNG 后返回字节；`source=win` 为真实屏幕窗口（Headless / Wayland unsupported）；Release 返回 500 |
| GET | `/api/debug/perf` | `application/json` | `aurora::debug::perf_snapshot` |
| GET | `/api/debug/timeline` | `application/json` | `aurora::debug::frame_phase_timeline` |
| GET | `/api/debug/diagnostics` | `application/json` | `aurora::debug::diagnostics` |
| GET | `/api/debug/why` | `application/json` | `aurora::debug::why_trace`（含 `propagated` 根因 / 传播区分） |
| GET | `/api/debug/tree` | `application/json` | `aurora::debug::widget_tree`（区别于基础 `/api/tree`） |
| GET | `/api/debug/pick?x=&y=` | `application/json` | `aurora::debug::widget_picker`：`{ hit, chain:[{type_name,bounds}] }`；坐标取窗口逻辑 dp；Release 返回 `{hit:false,chain:[]}` |
| POST | `/api/debug/flags` | `application/json` | 请求体为 `DebugPaintFlags` 子集 JSON，调用 `aurora::debug::set_flags` 实时开关叠层；返回 `{status:"ok", flags:{...}}`。请求体须为对象且字段值须为 boolean（类型不符返回 400；字段缺省保持默认 false） |

### 5.3 线程安全

`InspectorServer` 内部以 `std::mutex` 保护 widget 树访问，`root_getter` 回调在 HTTP 工作线程中被调用。使用者应确保 `root_getter` 返回的 `Node` 是线程安全的（如每次返回新树，或在回调内加锁）。

调试门面的完整能力见 [`11-debug-facade.md`](06-app-platform/11-debug-facade.md#11-调试门面auroradebug) §11。

### 5.4 MCP 如何连到运行中的应用

`aurora_mcp` 是被 AI 客户端 spawn 的**独立进程**，其离线工具（以 `tree` 入参）在自身进程内临时建树，
**与运行中的应用无关**。要操作**正在运行**的 UI，走 `live_*` 工具族 —— 它们是本 HTTP 服务的客户端：

- `live_tree` / `live_widget_get` / `live_widget_set` / `live_patch` / `live_simulate`，分别映射到 §5.1 表的
  `GET /api/tree` / `GET /api/widget/{path}` / `PUT /api/widget/{path}/{prop}` / `POST /api/patch` / `POST /api/input/*`。
- `list_network_activity` / `describe_network_request`，分别映射到 §5.1 表的 `GET /api/network` /
  `GET /api/network/request?id=`；工具把 Inspector 的 JSON 原文交回（条目已按 `InspectorJson` 面脱敏），
  会话发现同上。时间线与阶段语义见 [`088-net-observe-2.md`](06-app-platform/088-net-observe-2.md#8837-请求时间线与活动条目httpstage--stagemark--httprequesttimeline) §8.8.37。
- **会话发现按「方案 ③」（不落进程注册表文件）**：优先级为 ① 工具入参 `session`（`"6280"` 或 `"127.0.0.1:6280"`）
  ② 环境变量 `AURORA_INSPECTOR_PORT` ③ 默认 `6280`（与 `InspectorServer::start()` 默认值一致）。
  主机**恒被 pin 到回环**：客户端不做 DNS，只认 `127.0.0.1` / `localhost` / `::1`，且一律连到 `127.0.0.1`。
- HTTP 客户端只落在 `tools/servers/inspector_client.h`（**不进 `include/` / `src/`**）：该头不再自带平台适配，只余 HTTP 组帧/解析——socket 传输经同步阻塞工具面 `aurora::net::blocking`（见 [`088-net-core.md`](06-app-platform/088-net-core.md#88-socket-操作层auroranet) §8.8 与 §8.8.16）。
- 前提：应用需自己 opt-in 启动 `InspectorServer`（CMake 开关 `AURORA_BUILD_INSPECTOR_SERVER`）；
  未启动时 `live_*` 返回传输层错误（连不上）而非空结果。`demo_common.h` 的 `run_demo` 已内置
  该 opt-in（见 §5.5）。

`InspectorServer::start(0)` 可由系统分配临时端口（`port()` 读回实际值），但 MCP 侧不做端口扫描
—— 需要临时端口时请自行经 `session` 入参或环境变量告知。

### 5.5 进程外 E2E 客户端（aurora_e2e_client）

CI 步骤、探针与人工终端共用的最小驱动入口：经本机 `InspectorServer` 的 §5.1 REST 面查树、
定位、注入输入、抓帧。目标 `aurora_e2e_client`（`tools/e2e/e2e_client.cpp`）为
**EXCLUDE_FROM_ALL**（按需 `cmake --build build --target aurora_e2e_client`），Emscripten 下不定义
（浏览器运行时无 BSD socket 语义，与 §8.2 内核同口径）。

三层分工（均不进 `include/` / `src/`，不改核心零依赖承诺）：

| 层 | 位置 | 职责 |
|:---|:---|:---|
| 裸传输 | `tools/servers/inspector_client.h` | 一次 HTTP 请求（回环 pin、超时、4MiB 上限），§5.4 共用 |
| 能力层 | `tools/include/e2e/inspector_driver.h` | header-only：按端点命名的调用 + 失败二分（见下）；**不解析 JSON**，body 原样上交 |
| CLI | `tools/e2e/e2e_client.cpp` | argv 解析、输出与退出码（0 成功 / 1 请求失败 / 2 用法错误） |

CLI 命令：`tree [window]`、`find key=<k> type=<t> text=<x>`（k=v 任意组合，AND）、
`get <path>`、`tap <path>`、`drag <path> <dx> <dy>`、`scroll <path> <dx> <dy>`、
`text <path> <string>`、`snapshot [fb|win] [-o <file.png>]`。树查询类成功时响应 JSON 原样透传
stdout（`AURORA_LOG_RAW`，无前缀）；失败行以 `[transport-error]` / `[http-error]` / `[usage]`
为前缀，供脚本按行分类。

**失败二分**（§5.1 语义错误与「服务不在」的可区分判据）：`CallResult::Kind::TransportError`
表示未获得 HTTP 响应（connect 拒绝 / 超时 / 非回环拒单），`status` 恒 0、无 body——调用方
绝不该把它解释成空树；`Kind::HttpError` 表示服务端回了 4xx/5xx，详情在 body JSON 的
`error` 字段。

**端口解析（客户端侧约定）**：`--port` 入参 > 环境变量 `AURORA_INSPECTOR_PORT` > 默认 `6280`；
环境变量值须全串十进制 1..65535，脏值按未声明回落默认。`InspectorServer` 本身不读环境变量，
解析发生在客户端——外部驱动者不必与被测应用共享端口常量。参数字符串按原始 UTF-8 字节直通
（服务端 query 解析无 URL 解码），含 `&` / `=` / 空格的定位值在当前协议下不可用。

**demo 侧 opt-in**（驱动任意 demo 的路径）：`AURORA_BUILD_INSPECTOR_SERVER=ON` 时**全部** demo
目标链接 `aurora_inspector_server`（构建期宏统一注入——`run_demo` 为所有 demo 共用启动器，
只给个别 demo 链接会让共享头在不同 demo 下编译出不同形态）；运行期设置 `AURORA_INSPECTOR_PORT`
即随 demo 启动 `InspectorServer`（root getter 捕 demo 树、surface getter 捕窗口 Surface），
未设置不启动、demo 默认安静。注意 demo 目标是 EXCLUDE_FROM_ALL：驱动某个 demo 前须先按名
或经聚合目标 `demos` 构建它。

---

## 6 自描述发现 API

| API | 说明 |
|:---|:---|
| `component_schema(type)` | 返回完整 JSON schema，含单一 `props` 属性表（声明序、带类型/默认值/枚举等元数据）与 `events`、`children_policy`、`examples` 增强字段 |
| `component_schema_view(type)` | 同 `component_schema`，返回缓存共享的只读视图（`std::shared_ptr<const Json>`），不做深拷贝 |
| `list_all_schemas()` | 返回所有已注册组件的完整 schema 列表（`std::vector<Json>`） |
| `list_all_schema_views()` | 返回全量 schema 的只读视图列表（`std::vector<std::shared_ptr<const Json>>`），与 `list_all_schemas()` 同序 |
| `describe_component(type)` | 同 `component_schema`，公共别名 |
| `describe_component_view(type)` | 同 `describe_component`，返回缓存共享的只读视图 |
| `search_components(keyword)` | 按名称模糊搜索已注册组件 |
| `list_all_components()` | 返回 `std::vector<std::string>`，仅组件类型名列表 |

> `list_all_components()` 与 `list_all_schemas()` 是两个**真实且不同**的函数：`list_all_components()` 返回类型名列表（供 MCP `list_components` 消费），`list_all_schemas()` 返回完整 schema（供 MCP `get_schema` 消费）。二者并存。

**`children_policy` 语义**

| 值 | 含义 | 典型控件 |
|:---|:---|:---|
| `"none"` | 叶控件，不接受子节点 | `Button`、`Text`、`TextInput`、`Checkbox` |
| `"single"` | 单子容器 | `Scroll`、`Show` |
| `"multiple"` | 多子容器 | `Column`、`Row`、`Stack`、`Grid` |

`descriptor_to_json(WidgetDescriptor)` / `descriptor_to_json(PropDescriptor)` 输出标准 JSON，供 `gen_api_tools` 消费生成 `aurora_api.json`。

**图标控件的 schema 口径**：`Icon` / `IconButton` 的 `icon` 属性是**语义名字符串**（经 `IconRegistry` 查表），不是枚举——库不内置图标清单，`aurora_api.json` 因此**不含** `IconName` 枚举段；`IconData::Kind`（`Glyph` / `Svg`）是值类型内部判别，不进属性 schema。代码侧直绘走 `IconData` 字面（`au::Icon(icon::IconData::glyph(族名, 码位))` 或 `svg(源字节)`），该路径不经序列化（字节体量不适于 JSON 树）。未注册语义名的树经 `validate_ui` 报 `icon-name-not-registered`，错误的 message 回带已注册名候选供纠错。

---

## 7 工具链

### 7.1 MCP Server（`aurora_mcp`）

stdio JSON-RPC 2.0。传输格式：`Content-Length: <N>\r\n\r\n<JSON-RPC 2.0 body>`。协议方法：`initialize` / `tools/list` / `tools/call` / `ping`。

| MCP Tool | 输入 | 输出 | 消费的库 API |
|:---|:---|:---|:---|
| `list_components` | 无 | 组件类型名列表 | `list_all_components()` |
| `describe_component` | `{name}` | 完整 schema JSON | `describe_component(name)` |
| `search_components` | `{query}` | 匹配组件列表 | `search_components(query)` |
| `validate_tree` | `{tree}` | 校验结果 | `from_json()` + `validate()` |
| `validate_ui` | `{tree}` | 结构化诊断 | `validate_ui_tree_json()` |
| `render_snapshot` | `{tree, width?, height?}` | 逻辑快照 JSON | `render_to_logical_snapshot()` |
| `render_png` | `{tree, width?, height?, path?}` | PNG 文件路径 | `render_to_png()` |
| `compare_snapshot` | `{tree, baseline_path, width?, height?, tolerance?}` | 逐像素统计 + 按控件归因的空间聚类差异区 + 文本摘要 | `Image::load()` + `render_to_image()` + `collect_widget_boxes()` + `build_snapshot_diff_report()`（`baseline_path` 限工作目录内相对路径、禁 `..`） |
| `to_code` | `{tree, style?}` | C++ 代码 | `to_code()` |
| `to_yaml` | `{tree}` | YAML 格式字符串 | `serialization::to_yaml(Json)` |
| `generate_ui` | `{description}` | UI 树 JSON（`{"node": …}` 包装）；无 LLM、未命中回退 `Text` | `generate_ui()` |
| `build_ui_prompt` | `{description}` | 给外部 LLM 的紧凑 schema 提示文本（库自身不发起任何网络请求） | `ui_prompt_for()` |
| `repair_tree` | `{tree}`（接受 `{"node": …}` 包装） | `{tree, valid, errors}`：确定性修复未知类型、补 schema 缺省、`children_policy=none` 的类型丢弃子节点 | `repair_ui_tree()` + `validate_ui_tree()` |
| `live_tree` | `{session?, window?}` | 运行中应用的真实 widget 树 JSON（`?window=` 取指定窗口） | `GET /api/tree`（经 `InspectorSession`） |
| `live_widget_get` | `{session?, path}` | 单个控件的全部属性 JSON | `GET /api/widget/{path}` |
| `live_widget_set` | `{session?, path, prop, value}` | 回写结果（失败带原因） | `PUT /api/widget/{path}/{prop}` |
| `live_patch` | `{session?, ops}` | 批量属性补丁结果（只覆盖属性，不能增删结构） | `POST /api/patch` |
| `live_simulate` | `{session?, path, action, dx?, dy?, text?}` | `{status, action, widget_path}`：经真实命中与派发路径 | `POST /api/input/*` |
| `list_network_activity` | `{session?, limit?, host?, status?}` | Inspector network 快照 JSON `{available, count, dropped, truncated, entries}`（已脱敏） | `GET /api/network` |
| `describe_network_request` | `{session?, request_id}` | `{available, request_id, entry, timelines}`：最新条目 + 逐跳阶段时间线 | `GET /api/network/request?id=` |
| `get_schema` | 无 | 完整 API schema | `list_all_schemas()` + enums |
| `simulate_interaction` | `{tree, path, action, dx?, dy?, text?, width?, height?}` | 目标控件属性 + 交互后逻辑快照 | `from_json()` + `render_to_logical_snapshot()`（派发前布局）+ `find_node()` + `simulate_click/scroll/text_input()` + `get_prop()` |
| `list_commands` | `{commands, query?, limit?, include_disabled?}` | 过滤排序后的命令描述符 + 计数 | `command_fuzzy_score()`（与命令面板同一打分与排序） |
| `invoke_command` | `{commands, id}` | 命中信息与可调用性 `status` | 描述符解析 + 启用 / 可调用判定（**不执行**宿主动作） |

> `list_commands` / `invoke_command` 是**无状态**工具：命令描述符由调用方随请求传入（宿主 `CommandRegistry::to_json()` 的产物，接受 `{"commands":[…]}` 信封或裸数组），服务器不持有运行中的应用状态。`list_commands` 复用库的 `command_fuzzy_score()` 与「得分降序、标题升序」排序，故 AI 侧检索次序与用户看到的命令面板一致。`invoke_command` **只解析与校验**——`status` 取 `invocable` / `not-found` / `disabled` / `not-invocable`，并返回调用意图；真正的调用由宿主完成。对无法远程调用的命令（无动作体 / 启用条件不满足）如实报出状态，**不伪报成功**。

> `simulate_interaction` 把「生成 → 交互 → 断言」闭环搬到无头环境：`action` 取 `click`/`scroll`/`text`，`path` 为索引路径（空串=树根），返回目标控件的属性快照与整棵树的交互后逻辑快照；目标未找到或中心不可命中时置 `isError`（此时不改状态）。**只能验证可观测状态**：JSON 树不带用户回调，故点击须经状态变化（如 `Checkbox.checked`、焦点转移）而非回调副作用来确认；滚动偏移不经此通道暴露（`Scroll` 序列化 `offset`、`LazyList`/`GridView` 序列化 `scroll_offset`，但后两者的工厂是 `reg_no_props` 空占位、静态 JSON 树给不出），偏移须由 C++ 测试读回。

### 7.2 CLI（`aurora_cli`）

命令面是**一棵 `aurora::cli::CommandSpec` 声明表**（`tools/servers/aurora_cli.cpp` 的 `build_spec()`），由
[`09-cli.md`](09-cli.md) 的 `aurora::cli::parse` 消费：解析、每层 `--help`、usage 行与 `schema_json` 全部由同一份声明派生。
`-w W` / `-h H` / `-o out.png` / `--style` 是**按子命令声明**的局部选项（cobra 式「选项属于当前命令」），尺寸取值域
`[1, 8192]`，越界即 `cli-range-violated`（退出码 `2`）。

```bash
aurora_cli components                         # 列出所有已注册组件类型
aurora_cli describe <name>                    # 输出单个组件的完整 schema（JSON）
aurora_cli search <keyword>                   # 按名称搜索组件
aurora_cli validate <tree.json>               # 校验 UI 树 JSON，输出诊断
aurora_cli snapshot <tree.json> [-w W] [-h H] # 输出逻辑快照 JSON
aurora_cli render <tree.json> [-w W] [-h H] [-o out.png]  # 离屏渲染为 PNG
aurora_cli preview <tree.json> [-w W] [-h H]  # 快速预览 UI（启动临时窗口；无显示后端回退无头渲染一帧退出）
aurora_cli to-code <tree.json> [--style fluent|step|di]   # UI 树 → C++ 代码（di 是 fluent 的逐字节别名，见 §2.5）
aurora_cli to-yaml <tree.json>                            # UI 树 → YAML 格式
aurora_cli schema                             # 输出运行时重建的 API 骨架（非仓库内 aurora_api.json）
aurora_cli --help    (-h 仅根层)               # 显示用法帮助（每一层都可用，如 `render --help`）
aurora_cli --version (-V)                      # 显示版本号
```

退出码：成功 `0`，校验失败 `1`，用法错误 `2`（含缺子命令、未知子命令、未知选项、取值越界）。所有输出默认 JSON（机器可读）。
`snapshot` / `render` / `preview` 三层把 `-h` 声明给了 `--height`，故内建 help 在**该层**降级为仅 `--help`
（短名让位，见 [`09-cli.md`](09-cli.md#46-提前展示通道earlyview与内建---help----version) §4.6）；根层无冲突，`-h` 仍是帮助。

### 7.3 LSP（`aurora_lsp`）

stdio JSON-RPC 2.0 语言服务，对 `au::<Type>(au::<Type>Props().set_<key>(...))` 这类链式声明式写法提供 completion / hover / diagnostics / codeAction 四件套。

| LSP 方法 | 说明 |
|:---|:---|
| `initialize` / `initialized` / `shutdown` / `exit` | 生命周期 |
| `textDocument/didOpen` · `didChange` · `didClose` | 文档同步；`didOpen` / `didChange` 后发布 `textDocument/publishDiagnostics` |
| `textDocument/completion` | `au::` 后补类型 / 枚举；`XxxProps()` 链的 `.` 后补 `set_<key>()` 写件（显示默认值 / 必填 / 文档；匹配同时接受裸键与写件名，输入 `lab` 也能命中 `set_label`）；枚举属性的写件实参内补枚举值 |
| `textDocument/hover` | `au::Type` 组件概要（属性数 / 事件 / 示例）；`set_<key>` 的类型 / 默认值 / 必填 / 文档 |
| `textDocument/codeAction` | 为缺失必填属性生成「补全缺失必填属性」快速修复（在链尾插入 `.set_<key>(<default>)`）；为花括号属性块生成整块改写为链式的迁移修复（该类型没有 `Props` 聚合时不提供改写） |

`publishDiagnostics` 报告：未知组件类型、未知属性写件、非法枚举值、缺失必填属性（warning，只对闭合的构造实参报）、花括号属性块（error，一个块一条而不是逐键一条）。

**schema 来源**：库 live API（`describe_component` + `known_enums`），**不读取 `aurora_api.json` 文件**，始终与代码同步。`known_enums` 的 52 个策展键与 `known_enum_cpp_names()` 全部从 `EnumTraits` 派生（`CurveKind` 取代旧键 `Curve`，删 `ColorPalette`，增 `OverflowStrategy`）；`EnumSchema` 新增 `cpp_name`，`find_enum_qualified` 支持 `au::`/`aurora::` 前缀、子命名空间与完整成员限定链解析，`au::` 后枚举类型补全使用 `cpp_name`，`validate_enum_values` 抓完整限定链校验成员存在性。

**能力位来源**：链式名单、基类键分流与属性写件落点同源取 `include/aurora/widget/codegen.h` 的 `props_chain_writers` / `is_base_key` / `expressible` / `prop_target` / `cpp_class` / `cpp_props`，经唯一链接库的桥 `tools/include/lsp_live_schema.h` 取用（其上是三层不依赖库的 `lsp_schema.h` / `lsp_document.h` / `lsp_features.h`）。补全插出的写件名与代码生成器发射的落点因此是同一枚字符串，两份名单手抄必然漂移，而漂移的表现是「补出来的代码编译不过」。

### 7.4 工具可执行与自定义目标

工具 target 分两类：**可执行**（`add_executable`，直接运行）与**自定义目标**（`add_custom_target`，经 `cmake --build build --target <name>` 触发）。全部定义见 `cmake/AuroraTools.cmake`。

**可执行目标**

| 目标 | 源 | 说明 |
|:---|:---|:---|
| `gen_api_tools` | `tools/gen/gen_api.cpp` | 反射公共 API 生成 `aurora_api.json`（schema / 类型 / 属性键 / 枚举），并保留既有 `error_codes` / `debug` 段 |
| `gen_i18n` | `tools/gen/gen_i18n.cpp` | 读 ARB 形态词表 JSON → 生成薄头（强类型 Id 常量 + 具名形参构造函数）与 `AUM1` 二进制词表；i18n 引擎与 CLDR 复数表**按源文件编入**，与运行期同源（详见 §7.4.2） |
| `aurora_mcp` | `tools/servers/aurora_mcp.cpp` | MCP Server（stdio JSON-RPC 2.0），见 §7.1 |
| `aurora_cli` | `tools/servers/aurora_cli.cpp` | CLI 工具链，见 §7.2 |
| `aurora_lsp` | `tools/servers/aurora_lsp.cpp` | LSP 语言服务，见 §7.3 |
| `bench_render` | `tools/bench/bench_render.cpp` | 渲染基准（HeadlessSurface + Painter 计时，非 CTest 断言） |
| `bench_scroll` | `tools/bench/bench_scroll.cpp` | 滚动基准（确定性滚动序列；`app` 场景为自包含应用形态负载，`synthetic` 为对照组，`lazy` / `grid` 为隔离场景） |
| `bench_win32_present` | `tools/bench/bench_win32_present.cpp` | Win32 上屏诊断基准（无 Win32 后端时跳过） |
| `bench_idle_cpu` | `tools/bench/bench_idle_cpu.cpp` | 空闲 CPU 基准（无 Win32 后端时跳过） |
| `bench_theme` | `tools/bench/bench_theme.cpp` | 主题读面基准（Headless 下才可运行；同一棵树跑「整值拷贝 / 按引用 / 不读」三形态 × 字体族名三档——小串内的 Material 基线档、注入的越界长族名档、以及缺省配置下窗口每帧注入的本机平台族名档，输出一帧内主题解析次数、每次解析的堆分配与纳秒、换肤一帧耗时；非 CTest 断言） |
| `bench_gpu` | `tools/bench/bench_gpu.cpp` | GPU 离屏基准（CPU 对照两形态恒在；wgpu 后端编入时追加四形态，未编入如实标注跳过，非 CTest 断言） |

错误码三份产物与 debug API 段由纯 CMake 脚本 `cmake/aurora_gen_error_codes.cmake` / `cmake/aurora_gen_debug_api.cmake` 在 **CMake configure 阶段**生成（不编译、不运行任何生成期可执行文件），二者共用 `cmake/aurora_gen_api_json_merge.cmake` 的 merge-only 与损坏拒写口径：`CMAKE_CONFIGURE_DEPENDS` 监听 [`errors.toml`](../errors.toml) 与 [`debug_api.toml`](../debug_api.toml) 变更，脚本解析并生成到 `<build>/_gen_error_codes_stage/`，经 clang-format 兜底后 `copy_if_different` 回源码树；内容不变时零触碰（不抬 mtime、不破坏 PCH），且 configure 先于任何 target 编译，天然规避 ninja 依赖环与交叉编译宿主工具负担。

交叉编译（含 Emscripten 与 MSVC `-A ARM64`）下，仅剩的构建期可执行生成器 `gen_i18n` 由 `<build>/_native_tools` 宿主子配置产出并执行（`AuroraToolGenerators.cmake` 的 `_aurora_host_tools_required` 分支，`EMSCRIPTEN OR CMAKE_CROSSCOMPILING` 加目标/宿主处理器差异兜底）；目标架构 exe 不会在构建机运行，生成命令仍依赖宿主 exe 先行构建。

**自定义目标**

| 目标 | 说明 |
|:---|:---|
| `generate_error_codes` | 兼容空目标（实际生成已在 configure 阶段完成，供 `--target generate_error_codes` 与依赖边继续使用）。脚本 `cmake/aurora_gen_error_codes.cmake` 的四个路径参数一律必需，缺省即拒绝执行，以免绕过暂存与版本控制流程直写版控文件；产物先落 `<build>/_gen_error_codes_stage/`，按 `.clang-format` 规范形态输出后经 clang-format（配置以 `file:<仓库根绝对路径>` 钉死，口径见 [`BUILD_OPTIONS.md` §4.7](../BUILD_OPTIONS.md#47-aurora_enable_clang_format)）兜底并 `copy_if_different` 回源码树 |
| `aurora_api_json` | 运行 `gen_api_tools` 直写 `aurora_api.json`（保留 configure 阶段并入的 `error_codes` / `debug` 段，单跑即得完整文件） |
| `gen_debug_api_json` | 兼容空目标（实际生成已在 configure 阶段由 `cmake/aurora_gen_debug_api.cmake` 完成） |
| `perf_gates` | 本机时间类门槛**趋势对照**（`tools/check/check_perf_gates.ps1`，仅 Windows，不进 CI）。判定口径：计入项**取不到读数即失败**（显示 `FAIL(no data)`、退出码 1），只作信息项的 G-9~G-11 未给 PROFILING 构建时记 `n/a` 且不计入；`bench_scroll` 的读数按 CSV **表头列名**定位（历史上写死下标取到的是 p95，门槛被放松一个百分位）。空表一律不判通过。独立进程三次取最小值只作趋势对照，**不是统计判定来源**；统计判定由本节的夜间同机交错对照承担 |

> AI 兼容性批量验证**不是** cmake 目标，而是 CTest 集成用例 `itest_ai_compat`（`tests/integration/itest_ai_compat.cpp`）：遍历 `tests/fixtures/ai_compat/` 下的 JSON fixture，无 LLM 调用；`valid_*` 期望通过、`error_*` 期望报错、`interact_*` 为「静态树 → TestController 交互 → 状态断言」回归脚本（`itest_ai_compat.cpp` 中段消费）。运行：`ctest -R itest_ai_compat`。

**运行时性能测量与持续看护（权威口径）**：六个基准工具每次运行都落盘一份结构化结果文件（契约在 `tools/include/bench_result.h`，编解码复用 `include/aurora/core/json.h`），字段含契约版本、运行元数据（提交、构建指纹、编译器、构建类型、后端、测试环境、场景、重复序号与交错种子）、读数段与可信度结论；原有标准输出一字不变。采样不可信、后端不可用或场景跳过时仍落盘带原因码的结果，判数据缺失而非通过。结果默认写在 `bench-results/`，可由 `AURORA_BENCH_RESULT_DIR` 改向。

阈值与读数是两类数据：`tools/check/perf_gates.json` 仍是 G-1 至 G-14 的唯一阈值登记册，本机 `tools/check/check_perf_gates.ps1` 与 `tests/unit/utest_scroll.cpp` 两个读取方及三次取最小值口径都不变；`tools/check/perf_baselines.json` 才是入库的跨提交趋势读数，按测试环境、构建口径、后端与场景分桶，只允许由显式写入动作更新。`tools/check/bench_compare.py` 是零依赖统计判定载体：同一份代码两臂同码对照标定噪声预算，每臂有效重复不少于九次，交错顺序由显式种子决定，相对变化同时超过噪声预算与最小可检出变化后经双样本秩检验与多重比较校正给出「通过 / 回归 / 噪声不足 / 数据缺失」四种结论；小样本无并列值走精确秩分布、否则走带并列与连续性校正的正态近似，因为正态近似在九对九完全分离时给出的 p 值经数百指标同族校正后不再显著，判定会恒为通过；入库基线只作趋势，同次双构建交错对照才作回归判定，任一侧缺失即判数据缺失，不回退静态阈值。九次重复的分辨率有限：同族校正后只有近乎完全分离的差异才会被判红，因此回归告警不等于「没有退化」。

`tools/check/bench_nightly.py` 驱动 `.github/workflows/nightly-bench.yml` 的独立夜间作业：同一运行器内构建父提交与当前提交两套产物，先跑同码标定再跑交错对照，机器可读报告与作业摘要上传为产物；跳过或不可信读数单独列为覆盖缺口，不混入有效读数。该作业不进持续集成测试注册、不进 `tools/check/declared_gates.txt` 现役声明清单，时间类超阈值只产生告警，不改变拉取请求状态与既有作业通过失败语义；计数类确定性判据仍由既有单元测试硬红守护。量化需求见 `SPEC.PERF.RUNTIME.FRAME-BUDGET.001`，运行配方见 [`GUIDELINE.md` §14](../GUIDELINE.md#14-渲染性能测量确定性基准)，下游恒开帧监控门面见 `include/aurora/perf/frame_monitor.h`。

#### 7.4.1 空闲 / 叠加层刷新实测基线与复现

空闲期分两种场景，必须分别度量：**无叠加层**（事件驱动深睡）与**叠加层可见**（每 500 ms 一帧）。所有 CPU 占比均为**占单核百分比**（进程 CPU 时间 ÷ 墙钟时间 × 100），非整机百分比；采样窗口跳过启动与首帧构图，只取稳态区间。两类场景的设计语义（停帧陈旧口径、脏决策三态、HUD 刷新周期）见 [`ARCHITECTURE.md`](../ARCHITECTURE.md#101-framestats) §10.1 / §10.2 / §10.4。

载具与配置：

| 项 | 无叠加层 | 叠加层可见 |
|:---|:---|:---|
| 载具 | `bench_idle_cpu` | 已移除：原 `demo_google_play.cpp`（该 demo 退役时一并移除；叠加层刷新语义由 `tests/integration/itest_perf_overlay_refresh` 自动化覆盖） |
| 后端 | Win32 软件渲染（`AURORA_BACKEND_WIN32`） | 同左 |
| 构建 | `build/` | `build-inspector/`（调试开启 + Inspector 服务开启） |
| 帧率上限 | 默认（60） | `opts.max_fps = 60` |
| 观测窗口 | 3 s | 静止 6 s 采样窗口 |

**无叠加层：事件驱动深睡**（基准自带判定，人工用例见 [`../manual-test/17-perf.md`](../manual-test/17-perf.md) TC-PERF-006）：

| 观测 | 值 | 判定 |
|:---|:---|:---|
| 空闲 CPU 占比 | 0.5% | PASS（门槛 < 5%） |
| 空闲「渲染帧率」 | 0.3 fps | 几乎不出帧，符合预期 |
| 空闲唤醒频率 | 4.3 / 秒 | 事件驱动，非轮询 |

- 门槛与判定由 `bench_idle_cpu` 自身给出（空闲 < 5%；旧实现忙轮询时该值会顶到约 100%）。活跃场景同次实测为 CPU 6.7%、帧率 35.8（被夹在 60 附近），PASS。
- 该场景**未挂叠加层** ⇒ 不触发 HUD-only 帧（态 ②），因而空闲帧语义的改动对它无影响；改动后已实测复验通过。

**叠加层可见：每 500 ms 一帧**（人工用例 TC-PERF-008 随其载具 `demo_google_play` 退役而移除；当前由集成用例 `tests/integration/itest_perf_overlay_refresh.cpp` 覆盖。以下为退役前实测，仅作口径参照）：

| 观测 | 值 |
|:---|:---|
| 稳态 CPU（静止 6 s 采样窗口） | **3.4%**（占单核） |
| `idle` 计数逐秒增量 | `2, 2, 2, 16, 2, 2, 19, 2, 2, 2` |
| `(stale)` 标记出现率 | 6 / 11 个打印秒 |
| 静止期 FPS 取值 | 保持末值（如 39.499）而非归零 |
| 空闲 1.2 s 的叠加层重绘像素差 | 18716 字节 |

- 增量基线恒为 **+2 / 秒**，与 500 ms 叠加层刷新周期一致 ⇒ 空闲唤醒确实由叠加层驱动，且**没有**退化成「一帧都不出」。
- 增量为 16 / 19 的两秒是轮播动画在推进（动画期内本就应出帧），不属于空闲异常。
- 若叠加层唤醒退化成忙轮询，该 CPU 值会顶到约 100%；实测 3.4% 说明唤醒是按截止时间等待的。
- 像素差来自集成用例 `tests/integration/itest_perf_overlay_refresh.cpp` 的空闲场景：1.2 s 内只推进帧循环、不强制全量重绘，断言叠加层像素确实发生变化。

**复现步骤**

无叠加层（基准自带判定，一条命令即可）：

1. 构建基准：`cmake --build build --target bench_idle_cpu`。
2. 直接运行该基准，读它打印的两行结果与 PASS / FAIL：空闲场景要求 CPU 占比 < 5%，活跃场景要求帧率被夹在 60 附近。

叠加层可见（原需自建观测；载具 `demo_google_play` 已退役，本组数字为退役前实测，仅供口径参照，复验改走 `itest_perf_overlay_refresh`）：

1. 退役前口径：构建调试开启 + Inspector 服务开启的构建目录，得到载具 `demo_google_play`。
2. 以分离进程方式启动载具，并把标准输出重定向到文件（载具的帧率摘要行经 `AURORA_LOG_RAW` 输出，即标准输出；标准错误恒为空）。
3. 间隔数秒两次采样该进程的 CPU 时间，跳过启动阶段，按上方口径计算占比。
4. 结束进程后读回输出文件：统计 `idle` 计数的逐秒增量与 `(stale)` 出现的行数。
5. 确认该载具进程已退出，避免占用目标导致下一次重编报占用错误。

> 上述数字为单次实测（Windows / Win32 软件后端），与机型、构建配置强相关；引用时必须连同口径一起复述，**不得作为跨机器绝对阈值**。时间类门槛的权威判定已收口到本节的统一结果契约与夜间同机交错对照：本机 `perf_gates` 保留为趋势对照入口，阈值仍以 `tools/check/perf_gates.json` 为唯一登记册，两个既有读取方不动。另：叠加层空闲场景的自动覆盖由 `tests/integration/itest_perf_overlay_refresh.cpp` 承担（原人工用例 TC-PERF-008 随载具退役移除）。

### 7.4.2 构建期词表生成（`gen_i18n`）与 golden 门禁

**要解决的问题**：译文若只能在运行期逐条登记，词条名就以字符串字面量散落在调用点，拼错只在运行时静默回退。本工具把「有哪些词条、各词条有哪些形参」提前到构建期确定，产出两件：

| 产物 | 内容 | 消费方 |
|:---|:---|:---|
| 薄生成头（`.hpp`） | 每 key 一枚 `constexpr MessageId` 常量（`<ns>::id::AURORA_<点分拍平大写>`，值按 bin 内序）+ 一枚**具名形参** `inline` 构造函数（`<ns>::<首段>::<末段>(args…)`，形参名与类型取自 `@key.placeholders` 元数据，顺序按字母序） | 业务源码 `#include` 后写 `<ns>::<segment>::<fn>(args…)`，实参类型或个数误用在编译期即拦下 |
| `AUM1` 二进制词表（`.bin`） | 全语言合一的紧凑词表（布局见 [`07-environment-modifier.md`](07-environment-modifier.md#63-构建期词表管线与-aum1-布局) §6.3） | 应用侧读成内存字节后 `MessageCatalog::load_binary`；**文件 IO 不在库内**，wasm 同样成立 |

**CLI 契约**：

```text
gen_i18n <out.hpp> <out.bin> <cpp-namespace> [--id-base N] [--pseudo TAG] [--check-coverage] <base.json> [locale.json...]
gen_i18n --emit-builtin <out.hpp> <builtin.json>
gen_i18n --export-xliff <out.xlf> <base.json> [locale.json...]
gen_i18n --import-xliff <in.xlf> <out.json>
```

- `base.json` 是**基准语言**档（`locale` 必填，可带 `version` / `id_base`），译文档只含 `locale` + 词条，元数据只在基准侧。
- 词条可直接置于顶层，也可包在 `messages` 里；`@<key>` 同级对象承载该词条元数据（`placeholders` 与 `description`）。
- `--id-base` 缺省紧跟内置保留区，且**只能上调**：落进 `[0, 1024)` 直接拒绝（保留区归库内置词条，允许下调等于给未来的内置词条埋撞号风险）。
- `--pseudo TAG` 以基准语言派生一条伪语言词表并入 bin：占位、选择器分支、`#` 与引用转义原样保留，只对 ASCII 字面量每第三个字母加长一次并以 `[!! … !!]` 包裹（长度约 +33%）。伪模板与基准走同一套结构树比对，故「伪语言能载入、参数仍正确替换」由既有校验一并钉住；用途是布局溢出与文案截断走查。
- `--check-coverage` 把缺译从 warn 升为 **error**：逐条点名「locale X is missing translation for entry Y」，非零退出且两件产物都不落盘。
- `--export-xliff` 把基准与各译文导出为 XLIFF 1.2：每语言一个 `<file>`，`<source>` 收基准模板、`<target>` 收译文（缺译写 `state="needs-translation"` 的自闭合元素）；内置保留区的英文骨架与已登记覆盖项一并导出，否则内置译文会在往返中丢失。占位与复数分支以 ICU 原文整体保留在文本里、不拆 `<ph>`，译员改动花括号内会在回灌后的结构比对中被拦下。
- `--import-xliff` 读单 `<file>` 的 `<target>` 回灌为译文 JSON（`{"locale", "messages"}`，可直接当 `locale.json` 喂给生成模式）；空 target 与自闭合元素不回灌（交给缺译校验点名），多 `<file>`、缺 `target-language`、重复 `id` 一律拒绝且不写产物。
- 退出码：有 error → 1 且**两件产物都不落盘**（不留半份词表）；只有 warn → 0 并照常产出、逐条打印。

**校验清单（error，全部拦产出）**——模板走的是**运行期同一个解析器**（`src/aurora/i18n/detail/message_engine.h` 直接编入本工具），故「构建期过了」等价于「运行期不会退化成裸模板串」：

| 类别 | 判据 |
|:---|:---|
| 输入形态 | JSON 可解析；`locale` tag 形态合法；key 形态合法（点分小写）；`@key` 必须有同名词条 |
| 元数据 ↔ 模板 | 模板里的每个占位都要有 `@key.placeholders` 条目；形参类型限 `string` / `int64` / `double` / `date`；元数据声明却未使用的形参只 warn |
| 选择器 | `plural` / `selectordinal` 操作数须 `int64` 或 `double`，`select` 操作数须 `string`；分支须是 CLDR 类别或 `=N` 精确值；`plural` 必须有 `other` 兜底 |
| 格式化 | `number` / `currency` / `date` 之外的函数不支持；`{, date}` 必须写成 date 形态且 style 只取 short/medium/long；`{, currency}` 须数值型形参 + 三字母 ISO 码 |
| 跨语言结构 | 译文与基准的结构树（分支集合、选择值集合）必须一致——译文**不得新增**基准没有的 `select` 值，也不得丢分支（丢分支即该语言查表出残缺串） |
| 保留区 | 基准档不得重定义库内置词条名；点分拍平后的 Id 常量名不得互相冲突 |
| 通用 | UTF-8 合法性、`#` 只在数值语境生效（非数值语境 warn）、嵌套深度 ≤ 8 |

**确定性**：同一命令重复执行逐字节同输出；译文档在命令行上的**顺序无关**（产物按 locale tag 归档，不按 argv 次序）。这是 golden 可比的前提。

**下游接入**：`cmake/AuroraI18n.cmake` 的 `aurora_i18n_generate(TARGET … NAMESPACE … BASE … LOCALES … OUT_DIR … [ID_BASE n] [PSEUDO tag] [COVERAGE_STRICT])` 把上面那条命令行包成构建步骤——生成头进 target 源列表，bin `copy_if_different` 到 `$<TARGET_FILE_DIR>`，并给 target 注入 `AURORA_I18N_BIN_PATH` 编译定义（in-tree 唯一消费 leg 是 `demo_i18n`）。`PSEUDO` 与 `COVERAGE_STRICT` 透传为上表两枚开关：前者默认关，后者一经开启即让缺译变成构建失败（宿主可按交付阶段逐项目启用）。

**门禁 `check_i18n_gen_golden`**（`tools/check/check_i18n_gen_golden.py`，需先 `cmake --build build --target gen_i18n`）跑**真实构建产物**而非脚本复刻，共八条腿：① 确定性（两次同字节）② argv 顺序无关 ③ golden 一致（生成后再过 clang-format，与 `generate_error_codes` 同口径；无可用 clang-format 时**只跳头相关腿**，bin 腿与 ①② 不跳）④ 内置词表同源锁（`codespec/i18n_builtin.json` 经 `--emit-builtin` 重出必须等于入库的 `builtin_messages.gen.h`，防手改）⑤ 错误类（每类畸形输入非零退出、诊断点名规则、两件产物均未写）⑥ warn-only 形态（可疑但合法的模板须**零退出 + 有告警**，防 error/warn 口径一边倒）⑦ 非空转（golden / 错误类 / Id 常量条数下限，防 fixture 被清空后全绿）⑧ XLIFF 往返（导出全部语言再逐语言回灌，`messages` 必须与原 JSON 逐键相等——含内置覆盖项）。改词表后刷新 golden：`python tools/check/check_i18n_gen_golden.py build --update`。

> 与 C++ 侧的分工：`tests/integration/itest_i18n_pipeline.cpp` 验「生成件能被 `MessageCatalog` 正确载入并解析」，本门禁验「生成件本身没漂移」。两条都要跑，缺一条就是半边失控。

### 7.4.3 现役门禁声明的注册核对（`check_declared_gates`）

文档与 CI 注释把某个 CTest 名写成「逐位比对、一票否决」时，此前没有任何门禁核对这个名字是不是真的注册过。`cmake/AuroraTests.cmake` 按 `tests/*.cpp` 的文件 stem GLOB 注册，源文件不存在即零验证；`check_codespec_xref` 的 R4 只校验带扩展名且含路径分隔符的反引号 token（裸名当符号提及跳过），`check_test_registry.py` 比对的是 runner 用例表与源码宏、完全不读文档。于是「声明为现役」到「CTest 真实注册」之间是空的。

**门禁 `check_declared_gates`**（`tools/check/check_declared_gates.py <build-dir>`）以本构建目录的 `CTestTestfile.cmake`（含 `subdirs()` 递归）为注册真值，逐项核对 `tools/check/declared_gates.txt` 里**显式审定**的现役声明名；分片 runner 注册的 `<stem>_s<N>` 亦算 `<stem>` 命中。四类硬失败：清单解析为空、注册集合解析为空、任一声明名未注册、同一名字同时进清单与豁免表。`tools/check/declared_gates_exemptions.txt` 逐条写明命名示例 / 历史退场 / 提案待建 / 正则误抓的理由；豁免名哪天真的注册了只打印清理提示、不判红。

> 为什么不做「扫文档裸名自动判」：全量审计 21 个未注册名里只有 1 个是真幽灵，其余 20 个是命名示例、已随源退场的历史引用、提案里的待建名与 `check_color` 一类属性名，自动判误报率过高。生成器依赖型门禁（`check_api_schema_sync` 等）在 Emscripten 交叉构建下按 `AuroraTests.cmake` 的口径不注册，故**不进声明清单**，否则会把本来绿的交叉构建判红。

配套实物 `tests/unit/utest_simd_parity.cpp` 直接包含 `painter_simd.inl` 拿同源内联定义，对五组「标量黄金 ↔ SSE2 ↔ AVX2」三元组以同一份确定性输入逐字节比对，扫描线两组按 SIMD 返回值裁剪向量段、再按生产分发形态用标量补齐尾部后比整行；非 x86 档五例在**用例体内** `AURORA_TEST_SKIP`（SIMD 已恒开，无关闭档），声明不被 `#ifdef` 摘掉，`registry_integrity` 不漂移。

### 7.5 真机验收探针（`tools/verify/`）
探针证明的是**无头 CI 无法证明**的平台接线：单元测试只能断言到「平台中立层」（快照 / diff / 偏移映射 / 动作路由），而「平台回调是否真的到达、平台侧对象是否真的可查」只能建真实窗口、在真实桌面会话里验收。全部由 `cmake/AuroraVerify.cmake` 定义、`AURORA_BUILD_VERIFY_TOOLS` 门控、**不进 CTest**（会创建真实窗口 / 读取屏幕状态，非确定且干扰用户桌面）。

| 探针 | 验证目标 | 读回方式 |
|:---|:---|:---|
| `aurora_verify_win32_cursor` / `aurora_verify_x11_cursor` / `aurora_verify_macos_cursor` / `aurora_verify_glfw_cursor` | `Surface::set_cursor` 是否真的改变了屏幕上显示的**光标**（Win32 一支同时验 `Win32Surface`(GDI)、`D3D11Surface` 与 `WgpuWin32Surface` 三个宿主调用点，共用 `detail::set_win32_cursor` 映射） | 平台查询读回（Win32 `GetCursorInfo` / X11 XFIXES `XFixesGetCursorImage` / macOS `[NSCursor currentCursor]` 单例同一性；GLFW 无查询 API → 能力核对 + 人工目视） |
| `aurora_verify_wayland_cursor` | `WaylandSurface::set_cursor` 是否真的把该形状的光标位图**提交给了合成器**（客户端主题光标三步：`wl_cursor_theme_load` → cursor `wl_surface` attach 主题自有 `wl_buffer` → `wl_pointer_set_cursor`） | **本端提交事实读回**（`WaylandSurface::cursor_state()`：主题命中名 / 位图尺寸 / 热点 / `wl_buffer` 身份 / 提交次数）——Wayland 协议**没有**客户端可达的「屏幕当前光标」查询，故「合成器画出来了」由 `--interactive` 人工目视段负责；实测（WSLg Weston + Adwaita）自动段 9 条 `[PASS]`：11/11 形状命中名逐字等于 `cursor_rfc_name`、位图均 24x24、11 个互异 `wl_buffer`、`wait` 动画 60 帧取首帧、同形状重复下发幂等（14→14） |
| `aurora_verify_win32_ua` | Win32 UIA 无障碍桥与 Windows 的接缝：根对象能否应答、语义树能否 `Navigate`、必需属性是否有值、各 pattern 能否 QueryInterface 到 | **COM UIA 客户端**（`CUIAutomation8`，与 NVDA / Narrator 同路径）`ElementFromHandle` 取根 → 控件视图遍历器先序下钻 → 逐节点读属性与 pattern 并与期望表比对；`FrameworkId == "Aurora"` 区分桥投影元素与 UIA 默认 HWND provider 合成的非客户区 |
| `aurora_verify_atspi` | Linux AT-SPI2 桥与真实 a11y 总线的接缝：`Socket.Embed` 握手、树可见性、状态集 / 动作 / 几何 / 文本读回、`GetRelationSet` 的 `LABELLED_BY` 投影、`DoAction` 回灌宿主（`on_click` 真实执行）、**事件推送段**（客户端注册 7 类精确事件监听，父进程按时间表做声明式变更：标题/输入值/ReorderableList 收缩再增长/播报，断言 `focus:`、`state-changed:focused`、`property-change:accessible-{value,name}`、`children-changed:{add,remove}`、`announcement` 全部被动收到） | **libatspi 客户端**（探针内起 `python3-gi` 子进程，与 Orca 同路径）从桌面树按 app/frame/button/entry/static/relation 逐检查项断言并打印 `RES|pass/fail`；实测（WSLg）Wayland 与 X11 两路 20/20 ALL PASS，新增的 `relation-labelled-by` 一项待真机复核。运行需 `GI_TYPELIB_PATH`/`PYTHONPATH` 指向解包好的 gir 仓库（见源文件头注释） |
| `aurora_verify_linux_double_click` | Linux `os_double_click_ms()` 是否真经 GLib GSettings 跟随系统双击速度：独立经 dlopen 再读 `org.gnome.desktop.peripherals.mouse` → `double-click` 作交叉见证，与库返回值比对；缺 GLib / 无会话 / schema 未装时断言优雅回退 `AURORA_DEFAULT_CLICK_WINDOW_MS`；`gsettings` CLI 作第二见证（仅 WARN） | **独立 GLib GSettings 读回**（`g_settings_new`/`g_settings_get_int` 经 `libgio-2.0`/`libgobject-2.0` dlopen，与库内 `click_config.cpp` 同机制、独立调用栈）+ `gsettings` CLI 取值对照；纯函数探针，不建窗口、不依赖任何后端 |
| `aurora_verify_windows_double_click` | Windows `os_double_click_ms()` 是否真经 `GetDoubleClickTime()` 跟随系统双击速度：再调一遍 `GetDoubleClickTime()` 作交叉见证，与库返回值比对；极罕见地返回 0 时仅 WARN 提示 | **独立 `GetDoubleClickTime()` 读回**（与库内 `click_config.cpp` Windows 分支同机制、独立调用栈）；纯函数探针，不建窗口、不依赖任何后端 |

| `aurora_verify_macos_wgpu` | `WgpuMacOSSurface` 宿主窗口与 `WgpuRhi` 在真实 AppKit / Metal 上的接线：建窗后 surface 类型、`gpu_backend()` 名称、`is_available()` / `gpu_active()`、`capabilities()` 契约位、`import_native_surface` 空帧恒 0；离屏 `WgpuRhi` 的流式纹理逐版本（红 / 蓝）与层缓存冷 / 暖帧 `read_pixels` 像素核对；真实窗口多帧 `present_root`（色块网格 + Text + 流式图像）后 `frame_count()` 递增、`gpu_active()` 保持、`software_present_count()==0`、`data()==nullptr`；`set_size` 后继续 present 多帧并保持上述不变量；`capture_window` 仅验证调用可返回（视图缓存不含 Metal 子层，不作像素物证）；`--interactive` 人工目视段 | **离屏 `WgpuRhi::read_pixels`**（Metal 读回，验证 GPU 光栅化真实生效）+ 真窗口 `frame_count()` / `gpu_active()` / `software_present_count()` / `data()` 计数读回；无 adapter / 无窗口会话以退出码 2 报环境不可用 |

| `aurora_verify_macos_double_click` | macOS `os_double_click_ms()` 是否真经 AppKit `+[NSEvent doubleClickInterval]` 取系统双击速度：探针以**自带算式**（秒 × 1000、四舍五入、亚毫秒夹 1、非正 / 非有限回退常量）独立折算后与库返回值比对，并要求 AppKit 秒值 ∈ (0, 10]；另核对 `EventDispatcher` / `TouchDispatcher` 的 `click_window_ms` **初值**与该返回值一致。**本机实测取证边界（如实登记）**：出厂读数 0.5s 与库级回退常量同为 500ms，该等值判据此刻不具区分力，探针显式记 WARN；且写入候选用户默认键（`NSGlobalDomain` 的 `com.apple.mouse.doubleClickInterval`、`com.apple.AppleMultitouchMouse` 的 `MouseButtonDivision`）、`NSUserDefaults` 与参数域都**不**改动该读数，故「跟随滑杆」无法做成自动判据，改由 `--interactive` 段现场挪滑杆并按秒轮询取证（观察不到变化即 PENDING、退出码 3，不冒充已验收） | **独立 AppKit 读回 + 探针自带折算**（与库内 `src/aurora/event/detail/macos_click_config.{h,cpp}` 同口径、不同实现——刻意不 include 那枚纯函数头，否则库被改坏时见证跟着坏）；纯读数探针，不建窗口、不依赖任何后端。**实测（macOS 26.7.2）自动段 5/5 PASS + 1 条 WARN** |

| `aurora_verify_macos_ax` | macOS AppKit 无障碍桥（`MacOSAxBridge` / `AuroraAxElement`）与系统协议面的接缝：桥的**惰性激活时机**（首次查询前为空、查询后成树）、语义树逐类投影（角色 + 名称含兄弟标签回退）、屏幕几何非空、`accessibilityHitTest:` 回指被点控件、`accessibilityValue` 有值、`accessibilityPerformPress` 被接受且动作往返后值**重投影**翻转 | **AppKit 协议面直读**（探针经内核 `e2e::open(Backend::MacOS)` 建窗，从 `contentView` 向下转型递归 `accessibilityChildren` 取投影，与 VoiceOver 走同一套 `NSAccessibility` 协议方法）；同一进程内的 `AXUIElement` 客户端加强腿（`e2e::ax_collect`）仅在 TCC「辅助功能」授权后执行，未授权时打印 `SKIP` 行。**实测（macOS 26.7.2 + 真窗口会话）18/18 通过，投影 12 元素** |

| `aurora_verify_macos_os_input` | macOS 的 OS 级输入注入两条腿：**同进程 AppKit 事件队列注入**驱动的整段管线——点击 → `sendEvent:` → 内容视图 → Surface 翻译 → 派发/命中 → Checkbox **往返两次**翻转、且新帧在语义盒区域内确有像素变化；点击 TextInput 获焦 → 合成 `keyDown` 的 `characters:` 上屏并经 `on_changed` 回读实值。**CGEvent 加强腿的自我申报**——未授权时 `e2e::cg_click` 带原因回不可用，且裸 `CGEventPostToPid` 实测一个事件都不送达（状态纹丝不动、API 不报错），把「什么都没发生」这一最易读成通过的形状固定成判据 | **AppKit 队列注入**（经 `e2e::open(Backend::MacOS)` 建 `Normal` 档窗口——OS 输入不打进隐藏窗口是本层硬前提；目标矩形取 AppKit 协议面的 `accessibilityFrame`，经 `convertRectFromScreen:` 折算成 `NSEvent.locationInWindow`）；已持有 TCC「辅助功能」授权时改跑 `e2e::cg_click` 真注入，未授权打印 `SKIP` 行。**实测（macOS 26.7.2 + 真窗口会话）20/20 通过**（连跑十轮同数）；注入前须先落一枚无 widget 角落的 priming 点击——`NSView` 默认 `acceptsFirstMouse:` 为 NO，未激活窗口的首个 `mouseDown:` 被 AppKit 用作「点击获焦」不转发给视图，实测无铺垫时十轮里两三次首点丢失 |

各探针的验收范围、逐项期望与退出码语义写在对应源文件头注释内（`tools/verify/*.cpp|.mm`）；真机验收须在**对应平台**手工执行。

**静态分析可见性**：这些探针（含 `inspector/inspector_server.cpp`）此前只被 CI 的构建作业编译、不进任何静态分析口径。lint 门禁扩面后，`AURORA_BUILD_VERIFY_TOOLS=ON` 进了主 Linux 遍的 configure，平台专属探针（`tools/verify/{win32_*,wasapi_audio}_live_probe.cpp` 等）另由 `lint-windows` 与 `macos-lint` 作业（矩阵两遍）在各自平台的编译库里覆盖：Windows 与 macOS 均按平台 token 定向选集只扫平台相关 TU、每周定时跑全量兜底（macOS 两遍 `DEBUG=OFF` / `ON`）——覆盖面与边界见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md#45-aurora_enable_clang_tidy) §4.5。

**探针与 E2E 驱动内核（§8.2）的分工**：探针手写的「建窗 / 帧推进 / 像素读回」与内核能力**行为重叠**时，建窗升级为经内核 `e2e::open`（统一 RAII 与失败翻译），探针只保留平台专属判据、断言与退出码；手写段本身即判据本体的保持原样。已升级：`win32_wgpu` / `x11_wgpu`（建窗经 `e2e::open(Backend::Wgpu)`，`WindowSpec` 显式 `Normal` 可见性保持探针窗口可见；WgpuRhi 离屏直驱段是探针核心目的——验证 wgpu 光栅化路径本身，且其读回基底是 RHI 离屏 FBO 而非内核的 `Surface::data()`，保留手写）、`glfw_gpu_features`（建窗经 `open(Backend::Glfw, gpu=true)`；`max_fps=0` 不再显式设置——该字段只作用于 `Application::run` 帧预算，不影响直驱 `present_root` 循环）、`win32_cursor`（Win32/D3D11/Wgpu 三路宿主建窗统一经内核，设备不可用判定由 `open` 失败翻译 + 具体类型 `is_available()` 承担）、`macos_ax`（建窗经 `e2e::open(Backend::MacOS)`，`NoActivate` 可见性使探针窗口不夺前台；无窗口会话由 `open` 失败翻译为退出码 2）、`macos_os_input`（建窗经 `e2e::open(Backend::MacOS)`，`Normal` 可见性是本层硬前提——OS 输入不打进隐藏窗口；无窗口会话同样由 `open` 失败翻译为退出码 2）。保持原样（逐项裁定）：`wayland_wgpu`——内核 `WindowSpec` 无法表达「`WaylandOptions` + `RendererPreference::GpuWgpu` 直达」宿主路由组合；`glfw_cursor`——窗口是裸 `GLFWwindow`，建窗方式与映射镜像同为判据本体（验证 GLFW 环境能力而非 aurora 接线）；`win32_ime`——走正规 `Application` 路径（真实消息泵与焦点序是判据前提），内核 `Session` 无 `Application` 语义；`win32_ua`——建窗带 `RendererPreference::GpuD3D11` 路由，内核无法表达；`wasm_*`——内核 `Backend` 枚举无 Wasm 后端；`wasapi_audio` / `alsa_audio` / `wasm_audio` 为纯音频设备探针、`macos_cursor` 无 aurora 建窗段，天然无重叠；`x11_cursor` / `wayland_cursor` / `x11_ime` / `wayland_ime` / `atspi` 的手写建窗仅为具体类型 `Surface` 的 2–3 行构造（探针自带的不可用判定与降级语义与之等价，平台判据——XFIXES 读回 / 提交事实读回 / IME 状态机 / DBus 协议面——才是本体），经内核建窗后仍须向下转型回具体类型，无行为收益。

**由后台进程执行时的物理前提**（不是软件缺陷，探针按退出码如实申报而非假通过）：凡判据落在「屏幕上真实显示的指针/光标」上的探针（`aurora_verify_win32_cursor`，以及各探针的 `--interactive` 人工段），要求**已解锁且处于活动状态的交互桌面**——探针会把被测窗口置顶（`HWND_TOPMOST`）并依次试摆「屏幕中心 → 四角内侧」共 5 个落点（同处置顶带内他人窗口可长期压住中心点，`SetForegroundWindow` 又受前台锁约束），多次不中才以退出码 3 报出「期望落点 / 实际指针位置 / 该点上的窗口类名 / 试过的落点数」现场证据后终止（远程桌面会话隔离、锁屏时的 `LockScreenBackstopFrame` 同理）。纯逻辑/句柄类判据（如 GLFW 探针自动段：`glfwCreateStandardCursor` 句柄互异计数）不受此约束，可在任意会话内跑通。

**读回屏幕光标前必须真正派发平台事件**（探针侧时序约束，非库缺陷）：`Surface::wait_events` 只等待、不派发（Win32 侧派发在 `poll_platform_events` 的 `PeekMessage`/`DispatchMessage`），而 `GetCursorInfo` 读回的共享光标随 WM_SETCURSOR 走完 wndproc 才刷新——只 wait 不 poll 会让读回恒停在上一手的值，本线程 `GetCursor()` 却逐形状命中，极易误判成「本会话读不回」。故 Win32 探针每形状按时序「1px 位移 → 派发 → `set_cursor` → 立刻读回（不再派发，避免 DefWindowProc 用窗口类光标覆盖）」执行；实测（Windows 11 + MinGW 构建）`Win32Surface` / `D3D11Surface` / `WgpuWin32Surface` 三路各 11/11 读回命中且两两互异。

**Wayland 侧取 `wl_pointer.enter` 的 serial 只能靠铺满窗口**（同上类约束）：`wl_pointer.set_cursor` 的 serial **必须**来自本表面的 `wl_pointer.enter`，而 Wayland 客户端**没有** warp 指针的 API（指针位置由合成器持有），故探针只能把窗口铺满输出、让静止的物理指针必然落入表面。铺满分两级：先最大化，拿不到 enter 再全屏——实测（WSLg 3840x2160）**最大化不够**：其最大化表面只有 3840x2088（顶部让出面板带），静止指针恰好停在带上，enter 永不到达；全屏（3840x2160）随即取到。判据无从执行时以退出码 3 报出，并打印「累计鼠标事件」区分「本会话根本没有指针设备」（0 条）与「有指针但落不进窗口」。

**X11 侧落点必须按窗口自身几何求，不能按请求坐标**（同上类约束）：`XMoveResizeWindow` 只是请求，rootless Xwayland 下合成器会把窗口安放到别处（实测请求全屏 `(0,0,7680x2160)` 后窗口报回左上角 `(639,1214)`），故「按硬编码点 warp + 按另一份几何判」两套口径互斥、恒判「指针放不过去」。探针改为等窗口几何稳定且完整落在 root 内、按**该几何中心** warp、再用同一次读回判命中（强判据 `XQueryPointer` 的 `child==win`，Xwayland 常不回 child 故按几何包含放行）。放行不是假阳性——判据仍是 XFIXES 读回；实测（WSLg）11 形状读回 11/11 互异且逐行等于 `x11_cursor_glyph` 期望字形名。

---

## 8 测试原语（`aurora::test`）

`tests/support/test_helpers.h`（**仓库私有设施**：位于 `tests/` 下，不进 `include/`、不进 `aurora.h`、
不进 `aurora_api.json`，不受公共 API 兼容承诺约束），使用方须显式包含：

| 原语 | 说明 |
|:---|:---|
| `init_headless(w, h)` | 初始化无头环境 |
| `pump(env)` | 确定性 mount + layout（内部即 `render_to_logical_snapshot`） |
| `tap(env, widget)` | 合成 `MouseEvent` Press + Release |
| `type_text(env, widget, text)` | 合成 `TextInputEvent` |
| `expect_text` / `expect_tree_contains` / `expect_bounds` / `expect_visible` / `expect_count` | 断言辅助（内部统一 `AURORA_TEST_CHECK*` 宏族，依赖 `tests/framework/aurora_test.h`） |

`tests/support/fake_gl.h`（同为**仓库私有设施**）：`aurora::testing::FakeGl` 全量 GLFn 驱动桩——
模拟「3.3 core 完整实现」并记录 draw / clear / blit / 上传与纹理分配/删除计数，供
`utest_gpu_gl_rhi`（GpuGlRhi 契约断言）与 `tools/bench/bench_gpu.cpp`（GPU 特性基准的
确定性计数器，无需真实 GL 上下文）共用。
`bench_gpu` 的**两套口径**同档并存：场景一/二用 `FakeGl` 计数器隔离「CPU 侧翻译与纹理生命周期策略」
（分配/删除次数、上传字节，跨机器确定），场景三/四/五/六在 `AURORA_BACKEND_GPU_WGPU` 配置下改用
`WgpuRhi` **真 GPU 离屏**端到端帧成本（流式槽 vs content_hash 缓存、`cache_layer` 层缓存、大图 compute
mip 链、区域效果 compute vs 片元两路——后者经 `set_compute_effects_enabled` 切换），无可用 adapter 时整段
如实跳过。真 GPU 段每帧报「提交（CPU）」与「端到端（批尾一次排空）」两列：
后者靠 `WgpuRhi::set_readback_enabled(false)` 关掉逐帧读回、末尾一帧重开并单次 `read_pixels` 排空队列
（逐帧 `read_pixels` 会让每帧都吃一次平台睡眠量子，Windows 实测把全部场景压成同一地板值，见
[`specification/03-layout-render.md`](03-layout-render.md#88-gpu-wgpu-栅格后端wgpurhi与-wgpuwin32surface) §8.8 运行时契约注意）。基准数为**本机相对量**
（不进 CTest，跨机器不可比）。

**无障碍桥签（`RecordingProvider`，`tests/unit/utest_a11y_bridge.cpp`）**：沿 `FakeSink` / `FakeGl`
同款「假实现记录调用序列」范式，`RecordingProvider : a11y::Provider` 只观测「桥侧收到了什么」
（激活 / 置脏 / 事件 / 播报 / 控件销毁通知），不触任何平台 API——使桥注册表语义、事件广播与宿主
处理器并存、播报直投、`screen_reader_active` 回填、语义根销毁通知等**平台中立契约可在无头环境
端到端断言**。平台实现（Win32 UIA COM provider / 平台事件 API）不在单测射程内，由 `tools/verify/`
的真机探针覆盖（§7.5）。

### 8.1 框架设施（`tests/framework/`）

| 设施 | 说明 |
|:---|:---|
| `AURORA_TEST_CASE(<Case>)` | 静态注册用例；全名 `<文件 stem>.<Case>`，套件名由 `__FILE__` 推导、不可自定义 |
| `AURORA_TEST_CHECK_*` / `AURORA_TEST_REQUIRE_*` | 非致命 / 致命两族断言，谓词清单与语义见 [`CODING_STANDARDS.md`](../CODING_STANDARDS.md#31-注册式测试-runner) §3.1 |
| `AURORA_TEST_F(<Fixture>, <Case>)` | fixture 用例：`SetUp` → 用例体 → `TearDown`（用例抛异常同样清理），每用例重建实例 |
| `AURORA_TEST_P` + `AURORA_INSTANTIATE_TEST_SUITE_P[_GEN]` | 值参数化：fixture 派生自 `TestWithParam<V>`，体内 `param()` 取值；取值表 `values_of(...)` / `values_in(container)`，`_GEN` 变体带名字生成器 |
| `AURORA_TYPED_TEST_SUITE` + `AURORA_TYPED_TEST` | 类型参数化：对 `TypeList<...>` 逐类型展开成独立用例 |
| `AURORA_TEST_CHECK_THAT(value, matcher)` | 匹配器断言；工厂与组合器在 `aurora::testing::matchers::`（`eq` / `str_eq` / `contains` / `each` / `size_is` / `all_of` / `any_of` / `negated` …） |
| `AURORA_TEST_SKIP(原因)` | 运行时跳过（后端 / 平台未编译时注册 skip 桩，计入 Skipped 不算失败） |
| `AURORA_TEST_TRACE(说明)` | 作用域追踪栈，随作用域自动出栈；本作用域内失败自动附带 |
| `aurora::testing::ValuePrinter<T>` | 值打印定制点：测试侧显式特化即接管该类型在失败信息里的渲染 |
| `AURORA_TEST_CHECK_DEATH(stmt, expectation)` | 死亡测试：spawn 子进程重跑同一用例，只有该站点执行语句；`expectation` 为子串或匹配器（校验子进程 stderr），空串=只要求致死 |
| `aurora::testing::write_report` | 结果报告：`.xml` → JUnit XML，其余 JSON；超时路径同样落盘已完成部分（`tests/framework/reporter.h`） |
| `aurora_test_runner` | 唯一 `main`（`tests/framework/test_main.cpp`），测试 TU 禁止自定义 `main()`；起手执行 `TestRegistry::finalize()` 统一展开参数化用例，故 `--list` / `--run` 即展开后全集；`--report` / `--shuffle` / `--repeat` / `--timeout`（看门狗，退出码 3）见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md#71-aurora_test_runner-cli) §7.1 |

### 8.2 真实后端 E2E 驱动内核（`tools/include/e2e/harness.h`）

真实后端端到端测试（`tests/e2e/` 下 `etest_` 用例，`AURORA_BUILD_TESTS=ALL` 时纳入）的**框架无关**驱动
内核。它不是新增开发，而是**既有真实后端测试代码的抽取与统一**：建窗 / 帧推进 / 像素读回在仓库内
只有这一份实现，不得出现第二套容差常量或第二套 skip 约定。

| 项 | 约定 |
|:---|:---|
| 位置与依赖 | `tools/include/e2e/harness.h`，**只依赖 aurora 公共头**，不含任何 `AURORA_TEST_*` 宏——故 `tests/`（`etest_` 用例）与 `tools/verify/`（真机验收探针）可共用同一份实现 |
| 分层 | 场景层（`examples/demos/scenes/` 下 header-only 场景头，与 demo 同源）→ 进程内驱动内核（本头）→ 进程外客户端（`InspectorServer` REST，见 §5） |
| 后端标识 | `e2e::Backend` 枚举器**无条件出现**（不随 `AURORA_BACKEND_*` 裁剪）：未编译的后端请求得到明确的「不可用 + 原因」，而非编译失败。`backend_compiled()` 是纯编译期事实，`open()` 的运行期失败以 `ok()` / `reason()` 如实上报 |
| 建窗 | `e2e::open(WindowSpec)` 经类型安全的 `create_window(XxxOptions)` 工厂；**不静默降级**——请求的后端未编译或初始化失败即失败。「跳过还是失败」是测试侧策略，落在 `tests/e2e/e2e_expect.h`（`AURORA_E2E_EXPECT` 期望集），内核不裁决 |
| 窗口可见性 | `WindowSpec::visibility` 默认 `Hidden`（与公共 `WindowOptions::visibility` 的默认 `Normal` 刻意不同）：E2E 默认不把窗口推入用户视野；三档语义与各宿主落地见 [`specification/03-layout-render.md`](03-layout-render.md#83-surface) §8.3 与 [`03-window-frameloop.md`](06-app-platform/03-window-frameloop.md#33-事件驱动帧节流) §3.3 |
| 帧推进 | 帧序复用 `TestController` 已验证的既有序列（泵平台事件 → `Widget::tick` 手势计时 → `Animator::tick` → `Scheduler::tick` → `Window::present_root`）：内核自持 `Animator` / `Scheduler` 并经其 `set_current` 挂为进程内当前实例，使 mount 期注册的动画与定时任务可被逐帧推进。**不新增任何公共单帧 API**（`Application::step_frame()` 保持 `private`） |
| 收敛与超时 | `pump_until_settled(max_frames)` 以「`Window::is_idle_frame()` 且无运行中动画」收敛；预算内未收敛返回 `RuntimeAsyncTimeout`，消息含已推进帧数、最后脏区状态、idle 帧状态与活跃动画数（可直接作为失败原因）。注意：**自驱动手势滑动**（`Scroll` 收位滑动等，不占 `Animator`，只吃 `scaled_frame_dt` 折算后的步长）不在此判据覆盖内，其收敛协议见下文交互流往返层 |
| 像素读回 | `capture_frame(const Surface &)` = `Surface::data()` + `Surface::framebuffer_size()` 组合，返回帧缓冲**物理像素**的 RGBA 帧；**未新增 `Surface` 公共读回虚方法**。`data()` 为 `nullptr`（后端未覆写读回，或该后端的读回受 `AURORA_ENABLE_DEBUG` 门控且未生效）时返回 `GeneralNotSupported`，消息沿用 `save_snapshot` 既有的 "framebuffer capture unavailable"；不返回空帧、不伪造内容 |
| 查询面 | `collect_preorder` / `find_by_key` / `find_by_type` / `find_by_text` / `read_prop` 全部建立在**公共自描述通道**上（`Node::id()` / `Widget::type_name()` / `Widget::serialize_props` / `Widget::child_nodes()`），**不依赖 `TestController`**——后者依赖无头帧循环驱动（无头后端恒编入，但查询面不建立在它之上是设计纪律：查询能力的成立不系于任何一个后端宏） |
| 语义快照 | `Session::semantic_snapshot()` 返回统一语义快照（`a11y::TreeSnapshot`：先序扁平 + `parent_id` + `by_id`，形状与 `widget/a11y_diff.h` 一致），`find_semantic_node()` 按角色（可选名称）先序取首个命中、`semantic_role_name()` 供报告可读名。快照与平台桥**同源**（同一 `build_accessibility_tree`，含 Name 回退链与 labelled_by 解析）——对快照成立的断言，平台桥投影也应成立；未建窗 / 未挂根返回 `GeneralInvalidArgument`，与 `read_pixels` 漏检口径一致 |
| 输入注入 | `tap` / `drag` / `scroll` / `enter_text` 经 `Inspector::simulate_*` 走真实命中测试与冒泡派发（目标式语义），而非直接改控件状态；注入成功后登记「下一帧全量重绘」，模拟真实平台输入事件唤醒帧循环 |
| 生命周期 | `Session` 以 RAII 兜底窗口生命周期：用例中途断言失败、抛出异常或提前 return 时析构即关闭窗口并回收宿主，不残留幽灵窗口；该保证不依赖用例显式调用清理函数，也不依赖测试框架的断言宏 |

内核自测在 `tests/unit/utest_e2e_harness.cpp`（以 `HeadlessSurface` 为后端运行，不依赖真实显示环境）。

**CI 能力边界（GitHub Actions 三平台实测）**：真实建窗 + 像素读回的能力因 runner 环境而异，
E2E 的 CI 期望集（`AURORA_E2E_EXPECT`）须按平台声明：`windows-latest` 上 Win32 与 D3D11 可用，
GLFW 不可用（VM 无 OpenGL 3.3，WGL 通用驱动无法建 GPU 上下文）；`ubuntu-latest` + `xvfb-run` 上
X11 与 GLFW 可用（llvmpipe 软件 GL 可建 3.3 上下文；GLFW 源码构建需 `wayland-scanner` 等
Wayland 依赖）；`macos-latest` 无人值守会话无窗口系统，GLFW 腿不可用；AppKit 腿由 `macos (clang, unified)` 作业的 unified 构建阶段以 `tools/verify/run_macos_probes.sh` 自动探针实测取证（无窗口会话时探针如实记 SKIP，具体窗口能力
以日志为准），E2E 期望集仍按「不声明未实测后端」留空（期望集留空 = 全部 skipped by policy，
编译与注册面仍被覆盖）。Wayland（CI 无 compositor）与 wgpu（默认不编译）不进
CI 默认范围，由真机或本地会话 opt-in。另有两点硬约束：CI 的 E2E 步骤必须以
`AURORA_ENABLE_DEBUG=ON` 或 Debug 配置构建（部分后端读回受该宏门控，宏未注入时读回一律按
「能力不可用」记账）；期望集内环境不可用即 FAIL_FATAL 红灯，因此期望集声明的是「该环境必须
可跑」的最小集，宁可留空也不声明未实测的后端。

**CI 作业口径**：期望集在 [`.github/workflows/ci-matrix.yml`](../../.github/workflows/ci-matrix.yml) 中以
矩阵字段 `e2e-expect` 逐作业声明并注入 `AURORA_E2E_EXPECT`，判据是「该作业**实际编译**出的真实
后端 ∩ 该环境**实测可用**」的交集。`ci-full.yml` / `ci-weekly.yml` 调用的 full 模式与 `ci-fast.yml` 调用的
fast 模式共用同一份展开定义，镜像腿沿用对应 full 腿的期望值；逐作业如下：

| 作业（ci-matrix.yml） | 车道归属 | 后端编译面 | 期望集 | 理由 |
|:---|:---|:---|:---|:---|
| core 的 linux ×3 与 windows Release ×2（`windows-msvc` / `windows-mingw`） | full（`fast-linux-gcc` 镜像 `linux-gcc-release`、`fast-windows-mingw` 镜像 `windows-mingw`） | 纯 Headless（X11/GLFW/D3D11 等默认 OFF） | 空 | 无真实后端编译进来，E2E 全部 skipped by policy（编译与注册面由内核自测覆盖）；空集是声明的事实而非疏漏 |
| core 的 windows Debug（`windows-msvc-debug` / `windows-llvm`） | full（`fast-windows-clang-cl` 镜像 `windows-llvm`：Debug、PCH 关、ccache） | Win32 默认编译，Debug 下 DEBUG 宏生效 | `win32` | Win32 读回受 `AURORA_ENABLE_DEBUG` 门控——Release 型作业（DEBUG=AUTO→OFF）若声明期望必误红，win32 的 E2E 运行覆盖由 Debug 型作业承担；`windows-msvc-debug` 与 `windows-msvc` 同为 VS 多配置生成器、各自声明期望集 |
| `macos (clang, unified)` 作业（unified 构建阶段；一次配置：默认装配 + 真实后端 + TLS provider 共存） | full（`fast-macos` 镜像该阶段） | MacOS/GLFW/WGPU 编译，DEBUG=ON，能力开关开满（音频 / 三枚图片解码 / SQLite / 压缩 / WebView 门面 / Tracing + wgpu 宿主）+ VERIFY_TOOLS；含 `demos-smoke` 与全量 ctest（含 SecureTransport 系统栈与 Homebrew OpenSSL provider 共存套件） | 空 | 合并原 core 默认装配、backends 真实后端/探针与 TLS provider 两遍，只付一次配置/构建与一套全量 ctest；以 `tools/verify/run_macos_probes.sh` 串跑全部 macOS 自动探针（含 `aurora_verify_macos_wgpu`，0 PASS / 2 或 3 SKIP / 1 FAIL）；无人值守会话无窗口系统，窗口类探针如实记 SKIP，故 E2E 期望集留空——全部 skipped by policy，编译与注册面仍被覆盖 |
| backends `linux-x11-wayland-glfw` | full（`fast-linux-backends` 镜像同腿） | X11+GLFW+Wayland + 显式 `-DAURORA_ENABLE_DEBUG=ON` | `x11,glfw` | Release 作业须显式 DEBUG=ON 使 X11 读回可用；xvfb + llvmpipe 实测可建 GLX 3.3 上下文（GLFW 可跑）；Wayland 无 compositor 不期望 |
| backends `windows-d3d11-glfw` | full | D3D11+GLFW + 显式 DEBUG=ON（Win32 随平台默认编译） | `win32,d3d11` | DEBUG=ON 使 Win32 读回可用；D3D11 读回无条件可用；GLFW 在该 runner 无 GL 环境实测不可建窗，不期望；快车道不设镜像腿，由 full 车道覆盖 |
| fast-windows-mingw | fast | 同 core `windows-mingw`（Release、MinGW + ccache + unity） | 空 | 与全量 Release 腿同镜像，纯 Headless 无真实后端编译；`win32` 读回需 `AURORA_ENABLE_DEBUG`，由 Debug 型腿承担——期望集必须是空而不是 `win32` |
| asan / coverage | full | 纯 Headless 默认面 | —（ctest 带 `-LE e2e` 排除） | 无真实后端可跑、全 skip 无信息量，排除以省 ctest 时间；coverage 聚合目标内置的 ctest 同口径排除 |
| `macos (clang, asan)` 作业（full 模式无条件运行） | full | macOS 腿，能力开关按该作业 configure；`-LE e2e` 排除 | —（`-LE e2e`） | 与 Linux 同口径的 macOS ASan+UBSan 覆盖 |
| `macos (clang, coverage)` 作业（full 模式无条件运行） | full | macOS 腿，能力开关按该作业 configure；`coverage` 聚合目标内置 `-LE e2e` 排除 | —（`-LE e2e`） | 与 Linux 同口径的 macOS LLVM 覆盖率覆盖；经 `tools/coverage/coverage_report_llvm.sh` 汇总 profraw 产 CSV/HTML artifact |
| `macos (clang, tsan)` 作业（full 模式无条件运行） | full | macOS 腿，头文件注入 `-fsanitize=thread -O1 -g` | —（`tsan_gate.sh` 定点四例） | 与 `tsan` 同口径与同一判据脚本，补 macOS 平台竞态覆盖 |
| asan-graphics | full（无条件运行） | X11+GLFW 编入且 `AURORA_ENABLE_ASAN=ON`，显式 `-DAURORA_ENABLE_DEBUG=ON` | `x11,glfw`（只跑 `-L e2e`） | 真实图形栈 × 插桩的专用通道：平台 TU（X11Surface 建窗/上屏/输入、GlfwSurface 的 GLX 上下文）只在这里被 ASan+UBSan 覆盖。期望集与 backends `linux-x11-wayland-glfw` 同镜像同依赖，故照抄；`ASAN_OPTIONS=detect_leaks=0` 仅限本作业——GLX/llvmpipe 与 Xlib 未被插桩，其退出期分配属噪声，泄漏检测仍由纯 Headless 的 asan 作业承担 |
| tsan | full（无条件运行） | 纯 Headless 默认面，C/C++ 全量插入 `-fsanitize=thread` | —（`-R` 定点四例，不跑 E2E） | 竞态定点红线，只跑四个网络用例；不装配网络能力公共前缀，避免扩大插桩面与第三方噪声 |
| fast-tidy | fast | native(DEBUG OFF/ON) 与 wasm 三套编译库，增量选集 | —（不跑 ctest） | `--changed-only` 只扫改动集中本身即 TU 的文件；头文件或全局配置改动记 `idle: true`，闭包与间接宏覆盖留给 full 全量 tidy |

full 模式不含 `fast-*` 腿；fast 模式不含 MSVC VS 两腿、`windows-d3d11-glfw` 真后端腿、wasm 两遍（默认与 pthreads）、
sanitizers（asan / asan-graphics / tsan / macos-asan / macos-tsan）、coverage（含 macos-coverage）、install-consumer、toggles、toggles-windows、tls-providers、
全量 lint（主遍 6 片 / polarity / aux / windows / macos-lint 两遍）与 demos 全量。

**demo 编译面按腿分档**（`demos` 的全量语义不变）：

| 作业 | demo 目标 | 说明 |
|:---|:---|:---|
| `core` 的 `linux-gcc-release` | `demos`（全量） | full 车道每轮全量（PR / master / 周遍 / 手动）；`fast-linux-gcc` 镜像同一构建配置但只编 `demos-smoke`（同 ccache 桶，缓存共享） |
| `core` 的 `windows-llvm` | `demos-smoke` | clang 侧全量 demo 编译面由 full 车道统一承担，单腿只编选集；`fast-windows-clang-cl` 同为 `demos-smoke` |
| `macos (clang, unified)` 作业 · unified 构建阶段 | `demos-smoke` | 原 core 与 backends 两条 macOS 编译面的 demo 编译统一并入一次 unified 构建阶段 |
| 其余全部作业 | 不建 | demo 验的是「公开 API 写得出的程序能编能链」，不承担后端覆盖；后端覆盖由 `backends` 矩阵与探针承担 |

smoke 十枚代表：`demo_button` / `demo_text` / `demo_form` / `demo_line_chart` / `demo_animation` / `demo_i18n` / `demo_image_view` / `demo_multi_window` / `demo_command_palette` / `demo_inspector`——控件族（基础控件 / 图表 / 动画）、能力面（i18n 外部词表 / 图像解码 / Inspector）、装配面（多窗口 / 锚定浮层）各有代表。选集判据与改名报错口径见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md#21-demo-构建方式) §2.1。

**线程消毒定点判据**（`tools/check/tsan_gate.sh`，`tsan` 作业）：判定必须同时看 ctest 退出码与 `TSAN_OPTIONS` 的 `log_path` 落盘报告正文，任一非零即红。三条假绿陷阱须同时防住——① data race 是 `WARNING` 级，不令断言失败却令进程退出码非零，只看 `[ RUN ]/[ OK ]` 会误判成测试逻辑挂了；② TSan 默认写 stderr，而 ctest 不回显通过用例的输出，`--output-log` 里命中数恒为零，不用 `log_path` 落盘就是零报告假绿；③ `halt_on_error=1` 也不保证非零退出。另两条纪律：每轮开头先清 `report.*` 残留，否则上轮报告被重复计数；`TSAN_OPTIONS` 绝不可含 `exitcode=0`——那是把红洗成绿的开关，只出现在变异自证里。`ignore_noninstrumented_modules=1` 用于抑制第三方未插桩库（glib / gio / dconf）内部噪声，实测该开关不掩盖本库竞态。项目无对应 CMake 开关，注入参数见 [`BUILD_OPTIONS.md`](../BUILD_OPTIONS.md#4-aurora_enable_插桩--分析--能力开关) §4。

**覆盖引导模糊测试短跑判据**（`tools/check/fuzz_gate.sh`，独立 `.github/workflows/fuzz.yml`）：五个正式目标覆盖 URI list 往返、JSON 的 DOM 与 SAX 出口、HTTP 响应头与分块装配、WebSocket 解帧、内置 BMP 解码，各跑九十秒、输入长度上限四千零九十六字节；语料只入初始种子，每轮复制进临时目录，避免演化单元写回仓库。判定次序是**先让有效性自证转红**：`fuzz_effectiveness` 故意含一处有符号溢出与一处越界读，必须产生崩溃输入与消毒报告，否则说明 `UBSAN_OPTIONS=halt_on_error=1` 或插桩没接上，其余五个目标的零发现全部无效、作业整体失败。随后每个正式目标同时看退出码、崩溃输入文件、日志中的消毒报告正文与 `Done N runs` 正常收尾行；缺收尾行本身就是红信号（崩溃路径不打印它），通过用例的输出不会自动回显到作业日志，故日志须落盘后逐条 grep。每轮开头先清上轮残留。零发现只对内存错误与未定义行为成立，语义类缺陷（如合法解析出危险路径）不在此覆盖内；BMP 目标在头部校验即拒绝绝大多数输入，边覆盖显著偏低，其零发现置信度须打折。PNG / GIF / WebP 与 JPEG 走第三方解码器，归版本治理而非本仓模糊测试。

另三条边界结论：wgpu（`AURORA_BACKEND_GPU_WGPU`，需 Rust 工具链与真机 GPU）不进任何 CI 默认作业，
由真机探针（§7.5）与本地会话 opt-in；wasm 作业的 E2E 在 CMake 层即排除（`AURORA_BUILD_TESTS=ALL` 在
Emscripten 下仍强制排除 `tests/e2e/`）；install-consumer 作业只验证 `find_package` / 静态链接 / feature 宏导出
一致性，不构建 tests，故无 E2E 面。

场景库与组件 demo **同源**：被 E2E 引用的组件在 `examples/demos/scenes/` 下建 header-only 场景头
（`scene_<组件>.h`，inline 构建函数返回根 `Node`），对应 `demo_<组件>.cpp` 退化为「薄 `main()` +
`run_demo(...)`」，人类可见的 demo 行为（尺寸 / 标题 / 渲染结果）逐字节不变；**未被引用的 demo 零改动**，
全量抽取（所有 demo 薄 `main()` 化）留作后续增量。使用 `Application` 装配的 demo 只抽 UI 构建，
装配留在其 `main()` 内，E2E 用例以同一构建函数取根节点经内核自行驱动。场景枚举由场景库自带：
`examples/demos/scenes/scene_registry.h` 注册表头 + `examples/demos/scene_tool.cpp` 小工具（`--list` 列场景 /
`--render` 以 HeadlessSurface 软件路径渲染 PNG——后者同时是 golden 基线的软件 SSOT 渲染器），
**不占用 runner 的 `--list`**（用例/套件面与场景面是不同 CLI 面）。进入 golden 用例集的场景须满足
确定性渲染契约：不依赖墙钟时间、不依赖随机数（或固定种子）、动画在捕获前推进到静止态；
含文本场景（demo 房风含 GradientTitle 与标签）须按字体依赖单列更大的差异像素预算。

**golden 容差层**（`tests/e2e/etest_smoke_render.cpp` 第二用例组，场景 × 后端矩阵展开）：

- 基线：`scene_tool --render` 生成的软件 SSOT PNG（`tests/golden/e2e_<场景>.png`，scale=1）。软件读回
  路径（Win32/GDI、GLFW-软件、X11）与基线同一条 Painter 链路，漂移恒 0；预算只为 GPU 路径的跨驱动
  AA 差异买单。
- 背景口径：基线渲染与真实窗口上屏必须同底色——`render_to_image` / `render_to_png` /
  `Scene::render_to_png` 提供 `std::optional<Color> background` 默认参（默认不填 = 零初始化透明黑，
  行为不变），`scene_tool --render` 传 `Surface::clear_color()` 同款 `{245,245,247,255}`。
- 判据单源：`golden::compare_gpu_tolerance`（差异像素数 ≤ 场景预算 + 单通道容差 tol=48，失败消息含
  差异区域与控件归因）。预算**按场景级申报**（`SceneGoldenBudget`：预算 + 覆盖形态 + `requires_scale_one`），
  不读全局旋钮 `AURORA_GOLDEN_MAX_*`；预算为防御值——CI 探针实测默认矩阵全部后端（含 D3D11 增量上屏
  偏置路径）与基线同一条 Painter 软件栅格链路、漂移恒 0，收紧或放宽须以新的实测证据为准。
- DPI 口径分两层：**帧尺寸维度**——读回帧是帧缓冲物理像素，帧尺寸 ≠ 请求逻辑尺寸即环境缩放生效，
  逐位比对不适用，记 SKIP；**内容域维度**——帧尺寸一致也可能不等：经物理域离屏缓冲的控件（如
  Scroll 滑动窗口按 `ctx.scale_factor` 高清录制、composite 下采样回逻辑缓冲）在 scale ≠ 1 环境下
  字形光栅与 scale=1 基线不同，此类场景以 `requires_scale_one` 申报，surface scale ≠ 1 时记 SKIP
  （CI 100% DPI 环境全跑保证门禁有效性，本地高 DPI 环境诚实跳过）。
- 度量 artifact：`AURORA_E2E_METRICS_FILE` 置定时逐用例追加 JSONL（差异像素数 / 最大单通道差 /
  帧与基线尺寸 / 预算与判定 / 失败帧 PNG 路径），供 CI 上传与容差校准；未置不写、写失败不影响用例。
- 失败落盘：比对超预算时把实际帧 PNG 写 `build/e2e-failures/`（预判用 `compare_snapshots`，判据仍以
  `compare_gpu_tolerance` 单源）。

**交互流往返层**（`tests/e2e/etest_interaction_flow.cpp`）：在像素冒烟与 golden 容差之上覆盖「交互经真实
窗口往返」——点击 / 拖拽 / 滚动 / 文本输入经内核注入（`Inspector::simulate_*` 目标式语义）后，**控件状态与
渲染像素双通道**断言，按序独立推进、独立记账（失败消息携带实测值 / 采样点 / 期望 RGBA，可分别诊断）。
要点与实测约束：

- 像素采样点一律取纯色区域内部（无 glyph、无 AA 边），按帧/逻辑尺寸比例映射——DPI 缩放环境仍可用，
  容差只吸收跨后端上屏取整噪声；状态与像素断言相互独立，不互为推导。
- 键盘路由另有**窗口事件路由面**覆盖：经 `Surface::set_event_handler` 接线 `FocusManager`（对齐 demo
  `run_demo`「鼠标派发必须携带 FocusManager」纪律），以窗口坐标合成平台事件走 命中测试 → 焦点 →
  键盘/文本路由 的完整链路，与目标式注入互补；目标式注入的焦点上下文由 `Inspector` 内部解析（无当前
  `FocusManager` 时以目标为根就地构建），两条通道都依赖控件聚焦后的自身状态（`is_focused()`）成立。
- 交互触发动画（点击回调启动 `Scroll` 收位滑动）以「注入后立即处于滑动中 + 滑动归假后偏移与像素
  到位」双向断言。实测约束有二：滑动按**真实时钟**推进（dt 取 `steady_clock` 实测间隔），泵帧无节流，
  帧数上界只防死循环（成功路径的泵帧数受滑动墙钟时长自然约束）；且滑动是**自驱动 tick 不占
  `Animator`**（同 Dismissible/ReorderableList 模式），`pump_until_settled` 的「idle 帧 + 无 Animator
  动画」判据会在缓动尾段的**浮点驻停区间**提前返回——eased 距端点不足 1 ulp 时偏移已停在 `to` 上而
  `elapsed` 未走满 duration，偏移不再变化 → 不再标脏 → idle 帧被判收敛，而 `glide_.active` 仍为 true
  （泵帧快于约 0.5 ms/帧的机器上尾段必落入驻停区间，曾致 CI win32/llvm 双红）。滑动收敛须以
  `is_gliding()` 归假为主判据、`pump` 逐帧推进，收敛后再推帧 flush 终帧渲染。
- 场景装配教训（写成对后续用例的约束）：行交叉轴默认拉伸会改变控件几何（`Switch` 被行撑高后滑块直径
  随之变大、盖住按自然尺寸推算的采样点），采样点依赖的几何须用 `Modifier::size` 显式钉住；
  `ScrollEvent::delta_y` 正方向为**向上**滚动（offset 减小），注入负值才是向下滚。
- 后端矩阵与 skip/失败记账语义同冒烟层（`AURORA_E2E_EXPECT` 期望集）；后端矩阵套件的 fixture 类名在
  注册表中按类名串合并，多个 `etest_` 文件不得共用同名 fixture 类，否则实例矩阵相互叠加导致用例双跑。

**多窗口与生命周期层**（`tests/e2e/etest_multi_window.cpp`）：真实窗口语义中「多实例」侧的可观测
行为——同进程多会话并存、程序化 resize、`present_root` 脏区裁剪语义、`WindowVisibility` 档位并存
（与 `utest_multi_window` / `utest_window_lifecycle` 的抽象层断言互补，E2E 只断言真实窗口下可观测的
行为）。要点与实测口径：

- 双窗独立性：两窗各自 `present` 后帧尺寸等比且中心色独立命中；各自经 `Surface::set_event_handler`
  接线独立 `FocusManager` 后合成窗口事件互不串台；应用内焦点互不干扰（获焦只改变本窗聚焦控件的
  聚焦背景）。
- 帧等比率口径：读回帧与逻辑尺寸的**等比率**（纵横比一致，容差 0.02）是跨后端不变量；断言不得
  绑定绝对物理像素，`scale_factor()` 逐窗动态读取，DPI 缩放环境下的采样点按帧/逻辑尺寸比例映射。
  「物理 = 逻辑 × scale」现已**升为跨后端不变量**（GLFW 侧已收敛，见下条），但仍按后端声明的
  `framebuffer_size()` 而非推算值取尺寸——断言的是「后端自己声明的帧缓冲尺寸与逻辑尺寸之比」。
- 生命周期：关闭一窗不影响另一窗继续渲染读回；RAII 兜底经异常路径验证（中途 throw 后 `Session`
  析构关窗、不残留幽灵窗口）；同规格重建与连续开关循环成功（资源不泄漏的可移植运行时证据；OS 层
  枚举窗口数不可移植，不做）。
- resize：程序化 `Surface::set_size` 后整树重排重绘收敛、帧尺寸随动且保持等比，连续多轮 resize 每轮
  收敛。GLFW、`set_size` 传导链已闭合：`GlfwSurface::set_size` 调用 `glfwSetWindowSize`（含逻辑
  dp → 物理像素换算）后同步写入逻辑尺寸缓存，尺寸回调 `Impl::on_window_size` 亦按帧缓冲物理像素
  重算同一缓存（二者同源，与 `begin_frame` 同一换算口径）；`evaluate_dirty_plan` 下一帧即看出
  `size_changed` 走重排重绘，不再 idle 死锁。X11 与 Wayland 已 override `set_size`（口径见
  `06-app-platform.md` 的几何 setter 现状段；Wayland 为约束提议语义）。
- resize 的 Win32 几何口径：`Win32Host::set_size` 已与构造路径同换算（逻辑 × scale → 非客户区补偿 →
  `SetWindowPos`），保证客户区尺寸 == 请求逻辑尺寸——此前逻辑值被直接当外框尺寸传
  下去，客户区被 chrome 挤占（标题栏随 DPI 放大尤甚，150% 显示器上客户区逻辑高度可比请求值缩水近半）。
  补偿经 `win_rect_size_for_client` 统一裁决：系统装饰档走 `AdjustWindowRectEx` 外扩；**吞框档（CSD：
  ClientSide/Borderless）零补偿**——`WM_NCCALCSIZE` 吞框后客户区 == 窗口矩形（`DWMWA_EXTENDED_FRAME_BOUNDS`
  实测 == 窗口矩形，整窗可见），若仍外扩，客户区反比请求多出不可见边框带宽（150% DPI 下每边 10px），
  布局视口与真实客户区错位（底部/右侧纯背景带，拉伸窗口触发 `WM_SIZE` 重新布局后才消失）。
  **DPI 单点真值源（已修复，原 skip 守卫已解除）**：`Win32Host::Impl::scale` 曾有两处不同源的取值
  ——成员初始化列表里的 `dpi_scale()`（此时 `hwnd == nullptr`、进程 DPI 感知尚未启用，
  `GetDeviceCaps` 恒回 96 ⇒ 进程首窗 scale 恒 1.0）与 `WM_SIZE` / `WM_GETMINMAXINFO` 里的现调
  `dpi_scale()`（感知生效后为系统真实缩放）。≠100% DPI 显示器上二者发散，帧 / 逻辑 / scale 三方
  记账对不上，resize 与 smoke 用例只能以 skip 守卫记为「库层缺口」。现收敛为：
  - **awareness 启用前移**到 `window_factory.cpp` 的 `make_window()`——它是所有 `create_window`
    重载的公共出口，且早于任何 `Surface` 构造（即早于 `CreateWindowExA`）。`Impl` 构造体内保留一处
    幂等兜底，供不经工厂直接构造 `Win32Host` 的消费者使用。
  - **`scale` 改为句柄就绪后求值**：建窗成功后立刻 `refresh_scale()`（`GetDpiForWindow` → 回落
    `GetDpiForSystem` → 回落 96），此后 `WM_DPICHANGED` / 跨屏迁移复用同一函数更新。
  - **建窗期这一路径（后补，闭合上一条遗留）**：上一条只解决了「句柄就绪后」，建窗**之前**仍是
    缺口——`CreateWindowExA` 前调 `refresh_scale()` 时 `hwnd == nullptr`，`GetDpiForWindow(nullptr)`
    返回 **0**，而当时的降级判据挂在「函数指针为空」的 `else if` 上（Win10+ 该函数恒已导出），
    0 被当成有效读数落到 `dpi > 0 ? dpi/96 : 1.0` ⇒ **scale 恒 1.0** ⇒ `WindowOptions::size`
    请求的逻辑 dp 被原样当物理像素消费（150% 屏上请求 960×640 得到含边框 982×696 物理窗口，折回
    dp 恰为 655×464）。现改为：① 降级判据改为「**取到 > 0 才算成功**」，0 也算失败、继续往下落，
    使 `GetDpiForSystem` → `GetDeviceCaps` → 96 逐级真正可达；② 建窗期新增「按**落位显示器**」一级
    （`MonitorFromPoint(工作区中心)` → `GetDpiForMonitor`），句柄就绪后仍优先按窗口；③ 建窗成功后
    若真实 scale 与建窗期不同（多显示器混合 DPI 下 `CW_USEDEFAULT` 可能把窗口放到另一块屏），在
    **`ShowWindow` 之前**按真实 scale 重设一次尺寸——首帧客户区逻辑尺寸必须等于请求的 dp，而纠正
    发生在窗口进入用户视野之前，故不产生可见的「两帧不一致」。取值实现收进可单测内部头
    `src/aurora/window/detail/win32_dpi.h`（`read_dpi` 接受注入的 `DpiApi`），「各级可达」由
    `utest_win32_dpi` 逐条钉住；换算点单源由 `tools/check/check_dpi_single_source.py`（进 CTest）
    静态守卫——这类分叉在 100% DPI 的 CI 上恒不显形，只能靠静态检查拦住。
  - **换算收敛为唯二入口**：`to_physical(Size)` / `to_logical(int, int)`。构造尺寸、`set_size`、
    `WM_GETMINMAXINFO`、鼠标、滚轮、文件拖放、IME hook、a11y 投影矩形全部经它们；宿主内不再有
    裸写的 `* scale` / `/ scale`。`a11y` 桥（`win32_ua.cpp`）同步改走 `GetDpiForWindow`，与宿主
    真正同源（此前它自读 `GetDeviceCaps`，与宿主可能各报各的）。
  - 验收：`tools/verify/win32_dpi_live_probe.cpp`（真机，不进 CTest）在 ≠100% DPI 环境下跑六条判据
    ——(a) `set_size` 往返、(b) `WM_SIZE` 后三方同源、(c) 鼠标 dp 映射、(d) `WM_GETMINMAXINFO` 与
    `set_size` 同换算（防 150% 屏上的往返漂移）、(e) a11y 与鼠标同源、**(f) 建窗期尺寸**（以
    800×600 dp 新建窗口、不经 `set_size`，首帧客户区逻辑尺寸须逐位等于请求值——(a)–(e) 全部走
    `set_size` 之后，覆盖不到建窗那一刻）。**本机 150% DPI 实测 `scale=1.5`，六条全 PASS、退出码 0**。
    (f) 的变异自证：还原「建窗期 scale 恒 1.0 + 不做建窗后纠正」的历史形态时，(f) 精确复现
    `533.33×400 vs 800×600` 并转红。该探针另设一条「宿主 scale == 独立系统 DPI 读数」的
    环境自证断言：删掉建窗后的 `refresh_scale()` 时，(a)–(d) 仍会**自洽地**全绿（三方都是 1.0），
    唯有这条断言转红——原缺陷的隐蔽性正在于此，不可省。
  - **尺寸与标量的单位口径已跨后端一致**：GLFW 侧原先把
    `glfwGetWindowSize`（GLFW 3.3 起是**屏幕坐标**＝物理像素）直接当逻辑 dp 用，却又把
    `glfwGetWindowContentScale` 原样上报为 `scale_factor()`，于是同一时刻对外宣称
    「size = 320 dp」与「scale = 1.5」，而窗口实际是 320 物理像素 = 213 dp——`WindowOptions::size`
    请求的 dp 被系统性缩小了一个 scale 倍，且 100% DPI 下 scale 恰为 1.0、两种单位解读重合，
    **该分叉在 CI 上完全不显形**。现补 `Painter::set_scale`（Win32 / D3D11 / X11 / Wayland 早有，
    唯独 GLFW 漏调）+ `framebuffer_size()` override + 建窗与 `set_size` 的 dp↔px 换算（收敛在内部头
    `window/detail/glfw_dpi.h`，由 `utest_glfw_dpi` 钉住）。
- **缩放变化上报的跨后端现状**（各后端的上报通路；共同出口是基类 `Surface::notify_scale_change()`，
  故多数后端并不覆写 `set_scale_change_handler` 那个槽——「有没有 override 它」不构成接线判据）：
  - **Win32 / D3D11 / wgpu-Win32**：`WM_DPICHANGED` → 重读 scale → **变化才上报**。已收敛。
  - **GLFW**：经 `glfwSetWindowContentScaleCallback`（Win32 上由 `WM_DPICHANGED` 驱动、X11 /
    Wayland 上由输出 scale 事件驱动）上报，同样只报变化。真机验收见
    `tools/verify/glfw_dpi_live_probe.cpp`——自动段**注入 `WM_DPICHANGED` 造变化**（不需要第二块
    显示器）断言回调被调用且值与 `scale_factor()` 一致；随后**再注入一次同值 DPI** 断言 handler
    **不再被调用**，即「变化才上报」的去重分支也被覆盖。人工段做真跨屏拖动。
    该探针依赖 `GlfwSurface::native_handle()` 取 HWND（此前本后端未覆写，是四个真实窗口后端里
    唯一的缺口，导致 GLFW 跨屏行为在本仓不可观测）。
    - **同值注入是去重分支唯一的驱动手段，且不可省**：GLFW 自身**不去重**——
      `win32_window.c` 收 `WM_DPICHANGED` 时无条件调 `_glfwInputWindowContentScale`，该函数
      （`window.c`）只要注册了回调就无条件派发。于是「再递一次相同值」时回调**一定到达**，
      `GlfwSurface::Impl::on_content_scale` 的 `if (next == self->scale) return;` 是唯一拦截点。
      探针此前**恰好排除了同值注入**（理由写作「去重会静默返回」），致该分支在自动段永远走不到：
      删掉去重后变异仍全 PASS 暴露。现补 (e5)（计数不得增加）+ (e6)（成员 scale 须仍为注入值，
      排除「靠提前 return 连换算一起吞掉」的实现）。变异自证：删去重 ⇒ (e5) 转红且其余判据仍绿。
  - **Wayland**：经 `wl_surface.enter` / `leave` 维护「表面当前所在输出」集合，
    取值决策收敛在内部头 `window/detail/wayland_output_scale.h` 的纯函数
    `select_wayland_buffer_scale()`（跨在两屏上时取较大者，与合成器「按最大者渲染才不被
    拉伸」的约束一致）；未 enter 时退回全部输出的最大值以保首帧不糊。变化时先
    `notify_scale_change` 再 `present_request_`（顺序反了会有一帧用旧 scale 渲染）。
    - 该头**刻意不加** `AURORA_BACKEND_WAYLAND` 门控（与 `glfw_dpi.h` 的差异是有意的）：它只含
      纯整数逻辑、不含平台 API，门控没有编译期收益，代价却是让唯一能覆盖它的单测在非 Linux
      平台退化成 SKIP 桩。实测 Windows `build/` 下 `utest_wayland_output_scale` 5 条**真跑**
      （对照：同目录 `utest_glfw_dpi` 因门控裁掉而恒 4 条 SKIP）。已核 `check_platform_macros` /
      `check_arch_module_map` 不因此判红。
    - 该决策只在窗口**跨屏**时才与「取全部输出最大值」给出不同答案，而 CI 无头、单机无第二屏，
      跨屏无法自然复现 ⇒ 这正是它必须可单测的原因。`utest_wayland_output_scale` 三条分支各有用例，
      变异自证：关闭 per-output 分支 ⇒ `entered_output_wins_over_global_maximum` 与
      `unknown_output_key_never_inflates_the_scale` 转红、另 3 条仍绿。
    - Linux 侧真机验证已可跑：WSL Ubuntu + WSLg 合成器（`WAYLAND_DISPLAY=wayland-0`）下
      `AURORA_LIVE_WAYLAND=1` 令 `utest_wayland_surface` 的 `live_cursor_commit_sweep` 真建窗
      真提交光标通过。剩余 2 条 SKIP 各有具体成因（单测不碰 OS 资源 / 合成器未宣告 text-input-v3），
      非本仓缺陷；后者完整验收在 `aurora_verify_wayland_ime` 探针。
  - **X11**：经根窗口 `RESOURCE_MANAGER`（`Xft.dpi` 所在）的 `PropertyNotify` 上报。构造期对该根窗口
    追加 `PropertyChangeMask`；属性变化时用 `XGetWindowProperty` **每次直读服务器**重解析 `Xft.dpi`
    （`XResourceManagerString` 把首读值缓存在 `Display` 上，运行期改用它永远读到旧值），仅在值变化时
    先按 `XGetGeometry` 的物理尺寸重算逻辑尺寸、再 `notify_scale_change` 与 `present_request_`。
    真机验收见 `tools/verify/x11_geometry_live_probe.cpp` 的缩放段（运行期改 `Xft.dpi` 后
    `scale_factor()` 跟随、逻辑尺寸按新 scale 重算、自注册 handler 收到新值且同值通知被去重）。
    **边界**：X11 核心没有 per-monitor DPI 概念，`Xft.dpi` 是进程级全局值，故「跨屏」在 X11 上本就
    不会引起 scale 变化、无信号可报；per-monitor 缩放要另接 XRandR，那是新特性而非补通知。
- **尚未验收的缩放场景（如实记，非缺陷）**：GLFW 探针的**人工段 (d) 真跨屏拖动**在本开发机
  **客观不可执行**——机器只有一块物理显示器（`\.\DISPLAY1` 3840×2160 @150%，`DISPLAY2-5` 的
  `stateFlags=0` 即未挂载），无第二个不同缩放的输出可拖。探针此时按约定报 `PENDING MANUAL`
  （退出码 3）而**非 PASS**，并已实测确认该退出码。⇒ 跨屏端到端仍属人工验收项，
  须在双屏异缩放机器上跑 `--interactive` 后方可记通过；在此之前不得据自动段结论推断跨屏正确。
- 脏区语义（`present_root` partial-clip 路径）：树状态已变但无脏登记时 idle 跳帧（`frame_count` 不增、
  `has_pending_dirty()` 为假）；手动 `mark_dirty` 局部矩形后仅裁剪区重绘、**裁剪外保留上帧像素**（与
  「整屏刷底色」实现可区分——后者会画出已变的新色）；随后补标另一侧再验证增量覆盖。
- 可见性档位：`NoActivate` 与 `Hidden` 四窗并存各自渲染读回正常、帧计数独立；NoActivate 的 OS 前台
  行为已在内核探针验证（Windows 前台锁定策略下无人值守断言不可移植），此处只断言并存可用与渲染
  正确。
- 已知口径（多会话动画驱动器）：`Animator::set_current` 是进程级登记，每个会话首次 `ensure_drivers`
  都会挂自己的驱动器（最近 open 者为当前实例），mount 期之后的运行期动画注册落当时的当前实例、
  `pump` 只推进本会话自己的 `Animator`——多会话交错推进时跨会话动画推进无保证。多窗用例因此只用
  静态场景，交互动画推进语义由交互流往返层覆盖。

**无障碍语义通道层**（`tests/e2e/etest_a11y_semantics.cpp`）：像素冒烟证明「画得出」，本层证明
「说得出」——控件树的无障碍语义经真实窗口上屏链路**到达平台**。七后端矩阵 × 两用例（`Backend::MacOS`
随内核枚举补入后进入矩阵），与矩阵套件
通用纪律（fixture 类名唯一、`AURORA_E2E_EXPECT` 记账）一致。要点与实测口径：

- 统一期望表：进程内快照与平台通道投影**共用同一张期望表**（同源语义树，断言同词汇）。五类控件
  覆盖三类动作面（Invoke / Toggle / Value）与两条名称回退链（显式 label、兄弟标签）。
- 用例一 `semantic_snapshot_matches_widgets`（全矩阵）：像素通道与语义快照断言**并列独立记账**——
  读回不可用按期望集口径记账，不推翻语义断言、也不被语义断言掩盖。语义面锁 角色 / 名称回退链 /
  动作位（Invoke|Click|Focus、Toggle、Value）/ 几何非空 / 状态位（checked）/ 值域投影。
- 用例二 `platform_bridge_projects_semantics`（按平台选通道）：真实平台查询端到端——Windows 经
  UIA 客户端直连（`tools/include/e2e/uia_client.h`：`CoCreateInstance(CUIAutomation8)` →
  `ElementFromHandle` 内部即 `WM_GETOBJECT` → 控件视图遍历器先序下钻，与读屏完全同径），只比对
  `FrameworkId=="Aurora"` 的库自有投影（排除系统在同一层合成的非客户区元素）；Linux 经 AT-SPI
  子进程客户端（`tools/include/e2e/atspi_client.h`：python3-gi 枚举桌面树找 FRAME==窗口标题，
  输出 `NODE|role|name` 行；客户端可用性以 python3-gi 探测，无会话总线是合法永久降级）；
  macOS 分两级（`tools/include/e2e/macos_ax_client.h`）：**默认证据在 AppKit 协议面**——探针
  `aurora_verify_macos_ax` 从 `contentView` 递归 `accessibilityChildren` 读投影、`accessibilityHitTest:`
  回指、`accessibilityPerformPress` 往返，与 VoiceOver 同径，本 etest 用例在未授权时按策略 skip 并在
  skip 原因里点名该探针；**加强腿 `e2e::ax_collect`** 用 `AXUIElementCreateApplication(getpid())` 走真
  AX IPC，只在 `AXIsProcessTrusted()` 为真（系统设置 → 隐私与安全性 → 辅助功能）时执行。分级的前提是
  本机实测（macOS 26.7.2、SIP 开、TCC 不可脚本化）：未授权时跨进程查询恒返 `-25211`
  `kAXErrorAPIDisabled`，同进程查询虽返 `kAXErrorSuccess` 但属性**退化**（逐元素 role 均为
  `AXApplication`、name 为进程名、`kAXDescriptionAttribute` 返 -25205、`kAXIdentifierAttribute` 返
  -25212）——拿它当默认证据只会得到「查询成功但读不到语义」的假绿。通道内的角色/名称/pattern/几何断言
  与快照用例同表。
- 库层修复回写（`WM_GETOBJECT` 激活回归）：`win32_host.cpp` 的根请求比较此前写作
  `std::cmp_not_equal(static_cast<DWORD>(lParam), UiaRootObjectId)`——混合符号安全比较按**数学值**
  判等，`0xFFFFFFE7` 与 `-25` 永不命中，内置桥无法经 `WM_GETOBJECT` 激活（真机探针时代的
  「两侧都截断到 DWORD」惯例被后续类型安全改写静默破坏；当时无 etest 覆盖故未发现）。恢复两侧
  截断比较（UIA 协议本身即 `(DWORD)lParam == (DWORD)id`）后，UIA 返回完整 Aurora 投影。
- 平台客户端实现口径：`uia_client.h` / `atspi_client.h` / `macos_ax_client.h` 位于 `tools/include/e2e/`，
  与探针、etest 共用；UIA 侧属性读取走 `GetCurrentPropertyValueEx(..., TRUE)`（不因属性缺失抛错）、树遍历按
  深度/总量封顶逐层 `Release`；MinGW 的 `uiautomation.h` 是 stub（常量为 `#define`、无
  `UIA_PROPERTY_ID` 类型别名），接口形参按 int 收敛；AX 侧 `CFTypeRef` 由 RAII `CfHolder` 统一释放、
  整轮采集跑在专用 worker 线程（`AXUIElementCopyAttributeValue` 在目标 App 无响应时会阻塞调用线程，
  放主线程会卡死事件泵），主线程只按 `wait_events` 推进窗口事件并做有界 join，超时原因带 `AXError` 名
  与实际观察到的 FRAME 标题返回。

**OS 级输入注入通道层**（`tests/e2e/etest_os_input.cpp`，真机增强层）：交互流往返层证明「框架内
模拟输入走通命中与派发」，本层证明「**真实 OS 输入** → 窗口过程 → Aurora 事件管线」整段接线
（前半段是模拟注入覆盖不到的）。内核通道在 `tools/include/e2e/os_input.h`，与 harness 同纪律
（只依赖公共头、无测试框架宏）。要点与实测口径：

- 平台通道四分：Windows `SendInput`（全局注入——移动真实光标后投递给光标所在窗口，最接近真人
  操作的全链路）与 `PostMessage`（定向投递——不经光标/焦点系统直达窗口过程，管线接线可单独取证；
  文本走逐字符 `WM_CHAR`，与 `aurora_verify_win32_ime_live` 探针同款）；Linux XTest（经 X 服务器
  合成真实输入事件，`dlopen` libX11/libXtst 免构建依赖，与 `aurora_verify_x11_ime_live` 探针同款；
  键盘焦点铺垫用 `XSetInputFocus`——无窗口管理器时点击不自动夺焦，等价 WM 的 click-to-focus）；
  macOS `CGEvent`（`e2e::cg_click` / `e2e::cg_text`，经 `kCGHIDEventTap` 投真实输入流，字符腿用
  `CGEventKeyboardSetUnicodeString` 挂 Unicode 载荷、免键位表）；WASM 经 CDP `Input.dispatch*`
  由浏览器外部驱动（`tools/verify/wasm_input_cdp_drive.mjs`，真实浏览器 opt-in）。覆盖面与 a11y
  通道同口径：win32/d3d11 共用 Win32Host 输入管线（以 win32 为代表）、x11、macos（以 AppKit
  后端为代表）；GLFW 不暴露原生句柄（`native_handle()` 为基类空实现）、Wayland 无 XTest 等价物，
  均为已知缺口。
- **macOS 分两级，且 CGEvent 只是加强腿**（实测口径，决定了实现形态）：未持有 TCC「辅助功能」
  授权时 `CGEventPost(kCGSessionEventTap / kCGHIDEventTap)` 与 `CGEventPostToPid(getpid(), …)`
  **两条路一个事件都不送达**——AppKit 侧连 `addLocalMonitorForEventsMatchingMask:` 都收不到，
  控件状态与像素毫无变化，而投递侧不报任何错（`CGEventPostToPid` 无返回值、`CGEventPost` 恒
  success）；把应用激活、把窗口做成 key 后结论不变，即不是命中测试打偏而是事件根本没进进程。
  「什么都没发生 + 没有错误」是最容易被读成通过的形状，故 `cg_input_channel_available()`（=
  `AXIsProcessTrusted()`）为假时用例一律带原因记 skip，**绝不拿静默无效判绿**（SIP 环境下授权
  无法脚本授予：`tccutil` 只能重置不能写入）。默认证据改由 `aurora_verify_macos_os_input` 探针
  在**同进程 AppKit 事件队列**上取证：`[NSApp postEvent:]` → `nextEventMatchingMask:` →
  `sendEvent:` → 内容视图 `mouseDown:` / `keyDown:` → Surface 翻译 → 派发 / 命中 / 手势状态机 →
  控件翻转并落进新帧像素。该腿与 Win32 的 `post_click` 同侧（投递侧绕过 OS 输入流，管线后半段
  单独取证）；`os_input.h` 是纯 C++ 编译面，ObjC++ 消息发送语法与 ARC 落不进去，故这一腿只在
  `.mm` 探针里——与 a11y 通道的「协议面探针 + 已授权客户端加强腿」完全同构。
- **已授权不等于可注入：加强腿另有一道前台态门**（CI 实测口径）：无人值守会话里
  `AXIsProcessTrusted()` 可以为真、`cg_click` 也返回成功，但 `kCGHIDEventTap` 全局注入没有前台
  接收方，事件被静默丢弃、控件状态纹丝不动。故 `aurora_verify_macos_os_input` 在 `raise()` +
  `focus_window()` 之后读 `[NSApp isActive]` 与 `isKeyWindow`：任一为假即带原因记 `SKIP`，并打印
  `app_active` / `window_key` / `visible` 三枚状态供取证；两者皆真后仍不翻转才判 `FAIL`。这是
  「环境性静默丢弃」与「管线断裂」的分界，不是把失败冒充通过。该门只约束全局注入腿，上面的
  AppKit 队列腿按事件自带的 `windowNumber:` 派发，其 `state` 行仍只供判读、不立判据。
- **macOS 队列注入须先落一枚 priming 点击**（实测前提，非优化）：`NSView` 默认
  `acceptsFirstMouse:` 为 NO，窗口未取得激活态时 AppKit 把落在本进程的第一次 `mouseDown:` 用作
  「点击获焦」而**不转发给视图**——无铺垫时同一份判据十轮里两三次首点丢失，失败集合恒为「首点
  未翻 + 次点翻到了 + 终态非未选中」，即少一次转发而非管线断裂。故 `aurora_verify_macos_os_input`
  在两条腿之前先向无 widget 的角落投一次点击，并把「该点击不得改变勾选状态」自身列为判据；加铺垫
  后连跑十轮 20/20 同数。另记两条反直觉前提：**key 态与前台态都不是本腿的前提**——该探针全程
  `app_active=0 window_key=0 visible=1`（经命令行启动的二进制不是前台应用），队列路径按事件自带
  的 `windowNumber:` 派发，与 key 态无关，故这些状态只打印供判读、不立为判据。
- **opt-in 门控**：环境变量 `AURORA_E2E_OS_INPUT`（置 `1`/`on`/`yes`/`true` 方启用，大小写不敏感）。
  未置位时用例为 skip 桩，在默认 `ctest` 中天然不参与并行。SendInput 是全局注入、无法定向窗口，
  多窗口并存必然串台——既有模型「进程隔离 + 资源虚拟化」隔离的是资源，全局输入是无法虚拟化的
  **共享设备**，故该用例组须以独立 ctest 调用按 stem 独占执行（`ctest -L e2e -R etest_os_input`），
  **不使用 `RUN_SERIAL` 属性**（TEST-R7 禁止）。
- **no_interactive_desktop 拒绝语义**：锁定屏幕/安全桌面/服务会话等非交互桌面（Windows 侧
  `OpenInputDesktop` 打不开输入桌面）、无 X 显示（`DISPLAY` 未设）与无 WindowServer 主显示面
  （macOS 无头 / SSH 无 Aqua 会话登录时 `CGMainDisplayID()` 为 0 或显示框为空）环境下，注入通道
  以明确原因 skip，不静默失败、不挂起、不误判通过（`os_input.h` 的 `interactive_desktop()`）。
  macOS 侧把「有没有显示面」与「有没有授权」**分成两道门**：前者归本探测，后者归
  `cg_input_channel_available()`——两件事的原因与解法都不同，合成一道会把「有屏无授权」误报成
  「无屏」。实测本探测覆盖不到全部锁屏形态，须与下条落点守卫两道门互补。
- **SendInput 落点守卫**（`os_input.h` 的 `sendinput_landing_check`）：全局注入投给光标所在窗口，
  故注入前先 best-effort 抬升目标（`BringWindowToTop` → `SetForegroundWindow`，仍被盖时升
  `TOPMOST`），再用 `WindowFromPoint` 复核屏幕落点命中的**根窗口**仍是目标；不过即带原因拒绝，
  用例侧记 skip 而非把环境竞争误判成管线故障。原因分两型：落点在目标矩形之内而被别的窗口盖住
  （环境竞争，文案带盖住者的窗口类名）／落点落在目标矩形之外（坐标换算故障，须查库不得跳环境）。
  实测本机锁屏态：`OpenInputDesktop` 仍放行（输入桌面名仍是 `Default`），而全屏
  `LockScreenBackstopFrame` 盖住一切，`SendInput` 不报错而是被静默吞掉（旁路守卫的对照实验里
  同坐标的 Checkbox 纹丝不动）——这类环境由落点守卫兜底；同坐标的 `post_click` 用例照常通过，
  正是「坐标没错、投递没到」的判别对照。守卫的放行分支须在真实可交互桌面（未锁屏）上取证。
  macOS 的 CGEvent 腿**没有等价守卫**，口径如实写明：抬升只能做到 `Surface::raise()` +
  `Surface::focus_window()`（对应 Win32 的 `BringWindowToTop` / `SetForegroundWindow`），而按屏幕点
  复核命中需要读**客户区**原点——纯 C++ 侧拿不到（见下条坐标口径），`CGWindowListCopyWindowInfo`
  另需「屏幕录制」这枚独立 TCC 权限。因此该腿只在已授权、且调用方确认刚抬升过目标时成立，环境
  竞争（别的窗口压在落点上）会以「状态未翻转」的真实失败暴露，不静默跳过。
- **窗口策略固定 `Normal`**：OS 输入投递到完全隐藏的窗口在 Win32 上语义不成立（SendInput 投给
  光标所在窗口，隐藏窗口不在命中路径）——本层用例不得改用 `Hidden` 档。
- **本层用例不得调用 `Surface::set_event_handler`**：该槽是宿主的派发接线本身，写入即**覆盖**
  `WindowHost` 为surface 装上的分发器（实测 macOS 腿：装上计数 handler 后事件仍被出队、窗口
  存活、monitor 也看得到，但控件状态纹丝不动——派发落空）。要读派发结果一律用外部可读的实值：
  语义快照（`Session::semantic_snapshot`）与帧像素（`Session::read_pixels`）。
- 断言形态与交互流层一致：注入后断言**控件状态**（共享 `State` / 语义快照）与**渲染像素**
  （注入前后帧在控件区域有差异）；坐标换算为「语义盒（窗口绝对 dp）中心 × `scale_factor` =
  客户区物理像素」，与宿主 `on_mouse` 的 px/scale 换算互逆。全局落点还得再加一次「客户区原点 →
  屏幕原点」：Windows 走 `ClientToScreen`、X11 走 `XTranslateCoordinates`，两者都以客户区为原点；
  macOS 的 `Surface::position()` 交回的是**窗口外框**原点（含标题栏）折算到左上原点的物理像素，
  库面没有客户区原点的读点，故 etest 侧无法为 macos 腿算出正确的屏幕点——指针通道的屏幕坐标
  折算由 `.mm` 探针经 AppKit 协议面（`accessibilityFrame` + `convertRectFromScreen:`）完成，
  etest 的 macos 用例因此只跑不需要几何的键盘通道。
- 库层接线修复（harness）：`Session` 由此改以 `WindowHost` 持有窗口并 `attach_surface()` 接上
  派发通道——此前 harness 直接持有裸 `Window`，surface 的 event handler 无人设置，真实 OS 输入
  经窗口过程上抛后**派发落空**（进程内模拟注入 `Inspector::simulate_*` 不经该通道，故既有测试
  全部无感）。渲染仍走 `Session::present_root` 原路径，既有用例行为零变更。

### 8.3 供应链台账的两枚静态门禁

`third_party/` 全部以整树源码 vendored，仓库无包管理清单，包管理器与依赖更新机器人的 C++ 生态都看不到这些依赖。版本事实因此必须由仓库自己表达并自我核对。

- **版本唯一真值源**是 `codespec/third_party_versions.json`，覆盖 `third_party/` 全部顶层项，每条记录名称、版本、权威源文件、解析正则、上游仓库、许可与 `version_kind`。无标准发布号的两项（`wgpu-native` 以 `Cargo.lock` 的 wgpu-core 版本、`webview2` 以 SDK 内嵌目标浏览器版本）标为 `proxy` 并写明原因，不与上游发布号比较；三段宏拼接的版本（FreeType、GLFW）用 `compose` 规则表达；跟固定版本线的库（mbedTLS 3.6 LTS、Wuffs 0.3、libwebp 1）用 `version_line` 限定上游比对范围。根目录许可台账只承担用途与许可全文索引，版本号改以清单为准。
- **`check_third_party_versions`**（实现 `tools/check/check_third_party_versions.py`）逐条以声明正则从 vendored 源码解析版本并比对，另交叉核对 `cmake/AuroraImageCodecs.cmake` 的 libjpeg-turbo 镜像。硬失败项：清单缺失 / 无法解析 / 零条目、字段为空、名字重复、源文件不存在、正则 0 命中或多命中、版本漂移、以及**覆盖守卫**——清单与 `third_party/` 顶层项须双向齐备，新增库漏登即红灯。诊断全 ASCII。升级依赖的正确顺序是「先换源码 → 改清单 → 跑门禁」，清单不是可随手抄改的文档。
- **`check_workflow_yaml`**（实现 `tools/check/check_workflow_yaml.py`）把 `.github/workflows/` 下全部工作流 YAML 里只写在注释中的折叠标量纪律变成强制判据：只检查 `env:` 下折叠（`>` / `>-`）标量的 `#` 行与含 `#` 的值，因为这些值会经 `${{ env.* }}` 折成单行 shell 命令；`run: |` 字面块内的 `#` 是传给 bash 的合法 shell 注释，不受影响。另做不依赖第三方解析库的结构自检（顶层键、`jobs:` 存在、tab 缩进、重复键、零命中守卫），PyYAML 可用时追加 `safe_load` 全解析。两枚门禁都在 `cmake/AuroraTests.cmake` 的静态门禁段注册，并列入 `tools/check/declared_gates.txt` 受 `check_declared_gates` 守护。
- **用途边界**：`tools/sca/generate_sbom.py` 把清单转成 CycloneDX 物料清单（确定性字节、proxy 以属性保留）；`tools/sca/report_upstream.py` 按周向上游发布接口出「当前 / 上游最新 / 状态」表格，供人工复核，过滤预发布、按版本线限定、把不可读显式标为 `unavailable` 而非「无漏洞」。上游报告是人工复核输入，**不是自动漏洞裁决**：OSV 对这些 C++ 库按包名 + 版本查询连已知含漏洞的旧版本都返回零命中（库内以 Git 提交范围记录，无包版本映射）。周期性编排见 `.github/workflows/sca.yml`，它不修改 `ci-matrix.yml` 的全量矩阵。

---

## 9 日志通道

### 9.1 双通道

| 通道 | 宏 | 目标 | 特征 |
|:---|:---|:---|:---|
| 诊断通道 | `AURORA_LOG_{TRACE,DEBUG,INFO,WARN,ERROR,FATAL}(category, ...)` | 默认 **stderr** | 统一前缀 `[YYYY-MM-DD HH:MM:SS][级别][module@threadId filename:line] > content`；受 `set_level`（默认 `Info`）与 `set_enabled` 阈值过滤 |
| 功能输出通道 | `AURORA_LOG_RAW(category, ...)` | 默认 **stdout** | 无前缀、不受级别阈值 / 启用开关限制、**始终输出**；`default_raw_sink` 调 `std::fflush(stdout)` 保证 stdio 线协议逐条即时送达 |

`module` 即 `category`，`threadId` 为当前线程 id，自动带 file:line。

功能输出通道用于 CLI 的 JSON 结果与 usage 文本、benchmark 表格、LSP / MCP 的 `Content-Length:` 协议帧等「程序产品」输出，避免污染下游解析。

### 9.2 重定向与桥接

- `Logger::set_sink(LogSink)` / `set_raw_sink(LogSink)`：把两通道重定向到文件或测试捕获；传 `nullptr` 恢复默认。
- `AURORA_TEST_PRINTF` / `AURORA_TEST_PRINTF_ERR`：先把 `printf` 风格经 `std::snprintf` 写入**内存缓冲**（非标准输出），再经 `AURORA_LOG_INFO/ERROR("test", ...)` 输出，作为遗留诊断代码的兼容桥接。**新代码请直接用 `AURORA_LOG_*` / `AURORA_LOG_RAW`**，勿新增 `printf` 调用。

### 9.3 不变量

库代码唯一允许直接触达标准输出之处是 `src/aurora/core/log.cpp` 内 `default_sink` / `default_raw_sink` 的 sink 实现（含 `init_console()` 的 UTF-8 代码页设置）；其余源码（含 `tools/`、`examples/`、`tests/`）一律走日志接口。

---

## 10 需求规格

### 10.1 SPEC.QUALITY.CORE.STRUCTURED-ERROR.001 结构化错误信息（JSON 可解析）

**核心目标：** AI 易调试——错误必须可被 AI 直接解析，而不只是被人读懂。

**验收标准：**

- 运行时错误以**值语义**返回 `au::Result<T>`（内含 `au::Error`），**不抛异常**；错误对象自带定位与建议，使 AI 能在一次迭代内读到「哪里错了 + 怎么改」。
- `Error` 采用紧凑布局（`sizeof(Error) <= 72`，64 位平台当前基线 72 字节）：公开字段为 `message` / `code_enum` / `severity`；`code()`（冻结对外 slug）/ `domain()`（`ErrorDomain`，子系统归属）/ `kind()`（`ErrorKind`，故障性质）/ `retryable()` 由表驱动派生；`hint()` 取调用点覆写或表驱动默认修复提示；`where()` 默认由 `std::source_location` 按需格式化为调用点 `文件名:行号`，可由 `ErrorOverrides.where` 覆盖为配置路径 / 资源定位。表模板构造走 `make_error(code, params = {}, hint = {}, loc = std::source_location::current())`，自定义消息构造走 `make_error_raw(code, message, ErrorOverrides{.hint, .where}, loc = std::source_location::current())`；slug 查表走生成表 `find_error_by_slug(slug)`（按 slug 排序的二分索引，未知返回 `nullptr`）。
- `Platform` 域的桌面外壳集成（文档输出 / 打印会话 / URL 方案 / 文件关联 / 登录项）按「机制缺位」与「本次未落地」两分：前者是 `*-unsupported`（kind `unsupported`，`retryable = false`），后者是 `*-failed`（kind `io`，message 带平台明因）。能力位为 false 与 `Result` 失败是两层口径，不得互相顶替；逐码语义见 `ERROR_CATALOG.md`。
- **机器可解析形态由 `Error::to_json()` 提供**：`{ "code", "message", "code_enum", "severity", "domain", "kind", "retryable", "where"?, "hint"? }`，可选字段仅非空时输出，`suggestion` / `docs` 已移除；字符串字段按 RFC 8259 完整转义（与 `json::dump` 共用实现）。`Diagnostic` 继承 `Error` 并复用同一 `to_json()` 键面。本库只产出修复**建议**，不自动修改用户代码。
- 渲染前的整树静态检查走 `au::validate(const Node& root, int max_depth = 64) -> Result<bool>`；UI 树 JSON 校验走 `au::validate_ui_tree_json()`（MCP `validate_ui` 工具）。
- **两条输出流分工**：诊断日志走 `AURORA_LOG_*`；CLI 的 JSON 诊断结果 / usage、LSP 线协议帧等「程序产品」输出走 `AURORA_LOG_RAW`，两者互不污染，保证下游管道可直接解析。
- 编译期诊断用自定义 `static_assert` 消息（C++20/23），必须在第一个错误点给出、不级联。
- 运行期降级（SPEC.QUALITY.CORE.GRACEFUL-DEGRADATION.001）必须同时产生结构化警告，让 AI 从渲染快照与日志两侧都能识别「此处被降级」。

**设计决策：** 不采用 SARIF。SARIF 面向静态分析工具，而 Aurora 的错误涵盖运行时场景（空子元素、非法属性值），故采用自定义 JSON 错误格式，同时覆盖编译期与运行时。

**错误码权威：** 所有错误码的真实产生点与语义见 [`ERROR_CATALOG.md`](../ERROR_CATALOG.md)（由代码 `make_error(...)` / `make_error_raw(...)` 调用逐项核对），本文不复述清单。

### 10.2 SPEC.FEAT.TOOLING.UI-INSPECTOR.001 内置 UI Inspector

**核心目标：** AI 可观测运行时。

```cpp
std::string dump = au::dump_tree_json(root).dump();
// {
//   "type": "Column",
//   "children": [
//     {"type": "Text", "props": {"content": "Hello", "font_size": 24}},
//     {"type": "Button", "props": {"label": "Click", "enabled": true}}
//   ]
// }
```

**关键约束：**

- 运行时 Inspector 提供 HTTP 服务接口（§5）。
- 不仅人类可用，AI Agent 也能通过 MCP 协议查询组件树、属性、状态快照。
- 形成「代码 → 运行 → 检查 → 修复」的反馈闭环。
- UI 树 dump 统一以 `widget/inspect.h` 内的自由函数提供，**不提供 `Widget::dump()` 成员方法**。
- **网络可观测面同址暴露**：`GET /api/network`（活动快照，按 `limit` / `host` / `status` 过滤，先过滤再截断）与 `GET /api/network/request?id=<X-Request-Id>`（同一逻辑请求的多跳展开）；MCP 侧对应 `list_network_activity` / `describe_network_request`，工具把 Inspector 的 JSON 原文交回、不另开面。契约与阶段语义见 [`088-net-observe.md`](06-app-platform/088-net-observe.md#8836-网络事件总线与进程级活动存储neteventsink--activityoptions--七枚配置与查询口) §8.8.36–§8.8.39。Release 构建如实回 `{available:false, reason:"AURORA_ENABLE_DEBUG not enabled"}`，不静默回空表。
- **导出必过脱敏闸**：`/api/tree`、`/api/debug/tree`、`/api/yaml`、`/api/widget/{path}` 的字符串属性与两枚 network 端点同批量经 `net::present_field` / `present_url`——`Secret` 恒折叠、宿主无权放大，`Sensitive` 默认折叠、按 `(ExportSurface + 键)` 放行，消息体恒不导出；未安装策略时树导出逐字节不变。`/api/to_code`（纯输入变换）、`/api/find` `/api/debug/pick`（只回路径 / 类型 / 边界）、`/api/patch`（只回状态）不在 walk 范围。键词汇、分级与折叠形态见 [`088-net-observe-2.md`](06-app-platform/088-net-observe-2.md#8838-凭据分级脱敏与进程级-exportpolicyexportsurface--fieldclass--两段式呈现) §8.8.38。

**验收标准：** 任一运行时 UI 树可经 `dump_tree_json*` 导出且能被 `from_json` 重建；`InspectorPanel` 可浏览与回写属性；网络活动可按 `X-Request-Id` 展开逐跳阶段且四个导出面（`Timeline` / `InspectorJson` / `Log` / `ErrorDetail`）不泄漏凭据原值。

### 10.3 SPEC.FEAT.TOOLING.API-SCHEMA.001 机器可读 API Schema

**核心目标：** AI 工具链直接消费。

随库发布结构化的 API 描述文件 `aurora_api.json`，供 LLM 直接作为 function calling 的 schema。

```json
{
  "component": "Button",
  "namespace": "aurora",
  "properties": [
    { "name": "label", "type": "LocalizedString", "required": true, "default": "" },
    { "name": "color", "type": "Color", "default": "blue",
      "note": "背景色（视觉变体靠背景色区分，无 variant 枚举）" },
    { "name": "corner_radius", "type": "float", "default": "6.0" },
    { "name": "padding", "type": "EdgeInsets", "default": "12,6,12,6" },
    { "name": "enabled", "type": "bool", "default": "true" },
    { "name": "on_click", "type": "callback<void>", "required": false }
  ],
  "events": ["on_click"],
  "children_policy": "none",
  "examples": [
    "au::Button(au::ButtonProps().set_label(\"Submit\")).set_on_click(handle_submit)"
  ]
}
```

**关键约束：**

- 格式为 JSON Schema / OpenAPI 风格接口描述。
- 不仅包含函数签名，还要包含**类型约束、默认值、组件组合规则**。
- Schema 从代码**自动生成**（`gen_api_tools`），保证与实现同步。
- **上面的片段是早期示意，真实产物按 `widgets` 数组（76 型）与一批顶层非条目块组织**，实际消费方须以 `aurora_api.json` 为准。顶层除 `library` / `language` / `include` / `alias` / `widgets` / `enums` / `error_codes` / `debug` / `state_patterns` / `layout_rules` 外另有两枚**一次性常量规则块**：`theme_tokens` 登记五组主题令牌的逐组 `{owner, field, prefix, type, tokens, count}`（69 枚短名，口径见 [`07-environment-modifier.md`](07-environment-modifier.md#51-主题值对象与角色集) §5.1），`accessor_rules` 登记「表键词根 → 访问器名与签名」的 15 条规则（读件两形互斥、值写件与换源写件同名重载、已退役名字清单与其适用面），使消费方**不读头文件也能推全公共名**。两枚块与逐键的 `source` 布尔位、provider 条目的 `payload`（`{type, channel}`，`ThemeProvider` / `LocaleProvider` / `MediaQueryProvider` 三枚）同属「代码是唯一天，块只登记规则与集合」这一类；它们登记进 `check_api_schema_sync` 的非条目白名单，一致性由 `check_theme_token_registry`（表 ↔ 字段双向）与 `check_no_theme_display_literals`（源码不得手抄令牌显示串）判定。**两块目前尚无消费端**——MCP / CLI / LSP 仍只读 `widgets` 与 `enums`，接线随后续批。

**验收标准：** `aurora_api.json` 覆盖全部已注册控件；新增 / 删除 widget 或类型后重跑生成器即可同步，无手工维护项。

### 10.4 SPEC.FEAT.TOOLING.UI-SERIALIZATION.001 UI 树序列化 + 差分 Patch 协议

**核心目标：** AI 可增量修改 UI——整树可往返，局部改动不必重传全树。

```cpp
au::Json json = au::serialization::to_json(my_widget_tree);
auto restored = au::serialization::from_json(json);   // 返回 Result，使用前判 ok()

// YAML 输出（当前仅输出方向，无 from_yaml）
std::string yaml = au::serialization::to_yaml(my_widget_tree);  // Widget 树 → YAML
std::string yaml2 = au::serialization::to_yaml(json_value);     // Json → YAML
```

**验收标准：**

- 任何 UI 树都可以双向转换（`to_json` ↔ `from_json`，形态与失败语义见 §2.2），并支持从结构化描述直接构建 UI 树。
- 差分协议基于 JSON Pointer 定位 + `replace` / `add` / `remove` 三类操作，允许 AI 只发送部分 UI 树 patch 而不是整树（这是「AI 编辑现有界面」的成本下限：改动越小，token 越少）。
- 反序列化失败必须是**值语义的失败**（`Result` + 结构化 `Error`），不得抛异常或产出一棵「半合法」树（与 SPEC.QUALITY.CORE.STRUCTURED-ERROR.001 / SPEC.QUALITY.CORE.GRACEFUL-DEGRADATION.001 的错误与降级策略一致）。

### 10.5 SPEC.FEAT.TOOLING.RECIPE-DOCS.001 示例驱动文档（Recipe 形式）

**核心目标：** AI 从示例高效学习。

```cpp
int main() {
    auto root = au::Column(
        {
            std::move(au::Text("Button Examples").font_size(20).bold()),
            au::Button(au::ButtonProps().set_label("Primary")),
            std::move(au::Button(au::ButtonProps().set_label("Disabled").set_enabled(false))),
        },
        au::ColumnProps().set_gap(8.0F));
    root.modifier = au::Modifier{}.padding(20);
    auto win_res = au::create_window(au::Win32Options{ .title = "Button Example" });
    au::Application app{ au::Scene{ std::move(root) },
                         win_res ? std::move(win_res.value()) : nullptr,
                         au::WindowOptions{ .title = "Button Example" } };
    app.run();
}
```

**关键约束：**

- 每个示例 **≤ 30 行**，可独立编译运行。
- 示例覆盖所有组件的所有常见用法。
- 示例本身就是集成测试。
- 示例被组织成配方形式（见 [`GUIDELINE.md`](../GUIDELINE.md)），AI 可以通过检索示例直接拼接出目标代码。

### 10.6 SPEC.FEAT.TOOLING.AI-TOOLCHAIN.001 LSP / MCP Server / CLI 工具链

**核心目标：** AI Agent 直接集成。

三件套的 API 契约见 §7：

- **MCP Server（`aurora_mcp`）**：stdio JSON-RPC 2.0，暴露 24 个 MCP tools（清单见 §7.1；含 `live_*` 五枚、`list_network_activity` / `describe_network_request` 两枚网络工具）。
- **CLI（`aurora_cli`）**：子命令 `components` / `describe` / `search` / `validate` / `snapshot` / `render` / `preview` / `to-code` / `to-yaml` / `schema`，以及全局选项 `--help`（`-h`）/ `--version`（`-V`）。
- **LSP（`aurora_lsp`）**：stdio JSON-RPC 2.0 语言服务，对链式声明式写法（`au::<Type>(au::<Type>Props().set_<key>(...))`）提供 completion / hover / diagnostics / codeAction 四件套，消费库 live API（`describe_component` + `known_enums`）并经 `tools/include/lsp_live_schema.h` 同源取 `codegen.h` 的链式名单与写件落点，无需读取 `aurora_api.json` 文件，始终与代码同步。

**验收标准：** AI Agent 可仅凭工具链完成「发现控件 → 校验树 → 渲染快照 → 生成代码」全链路，无需读取源码。

### 10.7 SPEC.FEAT.TOOLING.UI-TO-CODE.001 可逆性：UI → 代码的参考还原

**核心目标：** AI 可分析现有界面并重构。定位是「结构化往返」而非「完全可逆」。

**往返语义：**

- 正向：代码 → UI 树（JSON）**必须支持**（`serialization::to_json`）。
- 反向：UI 树（JSON）→ 代码**只提供参考实现**（`serialization::to_code`），生成的是**规范形式**，不保留原始代码的变量名、注释与结构。
- 序列化格式（JSON）是 **canonical form**，不含代码风格信息——风格由调用方通过 `CodeStyle` 选择。
- `to_code` 生成的代码**必须可编译**。
- 语义等价判定标准：`to_json(from_json(to_code(json))) == json`（往返一致性）。

**关键约束：**

- 这是**工具层**功能（CLI / MCP / InspectorPanel），不是库核心 API。
- 与 SPEC.FEAT.TOOLING.UI-INSPECTOR.001 Inspector 集成：`to_code(dump_tree_json_full(root))` 可直接获取当前 UI 的代码表示。
- 与 SPEC.FEAT.TOOLING.AI-TOOLCHAIN.001 CLI 集成：`aurora_cli to-code tree.json --style fluent`。
- `InspectorPanel` 已支持导出代码：`export_code()` + 「Export Code」按钮 + `on_export_code` 回调，实现 Inspector → 代码闭环。
