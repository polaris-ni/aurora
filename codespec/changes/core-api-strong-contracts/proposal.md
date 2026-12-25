# CHG-182 core 公共契约收口：强类型字重、单轴有限性、纯值求逆、结构化诊断参数与无障碍角色自声明

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-182 |
| 提出日期 | 2026-12-25 |
| 当前状态 | 已归档 |
| 关联需求 | SPEC.API.STRONG-TYPES.001 |
| 影响面 | 公共头 `include/aurora/core/font.h`、`include/aurora/core/enums.h`（只读引用枚举）、`include/aurora/core/types.h`、`include/aurora/core/transform.h`、`include/aurora/core/diagnostics.h`、`include/aurora/core/accessibility.h`、`include/aurora/render/font_discovery.h`、`include/aurora/render/font_engine.h`、`include/aurora/widget/widget.h`；控件层 `include/aurora/theming/type_scale.h`、`include/aurora/widget/text.h`、`include/aurora/widget/button.h`、`include/aurora/widget/rich_text.h`、`include/aurora/widget/rich_text_edit.h`、`include/aurora/widget/checkbox.h`、`include/aurora/widget/switch.h`、`include/aurora/widget/slider.h`、`include/aurora/widget/image_widget.h`、`include/aurora/widget/lazy_list.h`、`include/aurora/widget/grid_view.h`、`include/aurora/widget/data_widgets.h`、`include/aurora/widget/progress.h`、`include/aurora/widget/dialog.h`、`include/aurora/widget/popup.h`、`include/aurora/widget/drawer.h`、`include/aurora/widget/codegen.h`；实现 `src/aurora/core/diagnostics.cpp`、`src/aurora/render/font_engine.cpp`、`src/aurora/render/font_discovery.cpp`、`src/aurora/render/painter.cpp`、`src/aurora/widget/widget.cpp` 及仓内字符串参数形态的 `Diagnostics` 调用点；测试 `tests/unit/utest_types.cpp`、`tests/unit/utest_transform.cpp`、`tests/unit/utest_painter.cpp`、`tests/unit/utest_diagnostics.cpp`、`tests/unit/utest_accessibility.cpp`、`tests/integration/itest_to_code.cpp` 及字体/组件相关既有套件；`examples/demos/demo_common.h`；生成物根 `aurora_api.json`（预期属性表零漂移，以目标重生成核对为准）。不新增公共头文件，不改动 `errors.toml` 错误表行 |

## 动机

core 接口审查在字段、返回类型、参数形态与语义来源四处发现了「编译能过、错在运行期」的薄弱点。以下事实均已对照头文件与实现核实：

- **字重双轨与未校验强转**：`core/enums.h` 已有九档 `FontWeight`（`std::uint16_t`，`Thin` = 100 到 `Black` = 900，默认档 `Normal` = 400），控件属性 `TextProps` / `ButtonProps` 内部存的也是 `FontWeight`，但拼装 `Font` 时靠 `static_cast<int>` 落进裸 `int` 的 `Font::weight`（`core/font.h` 默认 400）。同时 `TextProps` 与 `ButtonProps` 另开 `set_font_weight(int)` 重载，直接 `static_cast<FontWeight>(value)`——传入 `123` 等非档整数会产出**不在任何枚举器上的非法枚举值**，与属性校验纪律相悖。`widget/codegen.h` 因此特设 `emit_font_weight` 分支把 `"400"` 发成整数 `700`/`400` 字面量，注释还把落点误写为 `Font::weight`（实际落点是 `set_font_weight(int)`），并在 `descriptor_enum_expression` 侧留下「`FontWeight` 取值不是合法标识符时不拼枚举项」的特例。公开查询入口 `resolve_faces`、`resolve_family_faces`、`font_variation_axes`（`render/font_discovery.h`）与 `FontEngine::variation_axes`（`render/font_engine.h`）同样收 `int weight = 400`，形成整型与枚举两套公共词汇。
- **缺单轴有限性判定导致误伤另一轴**：`Size::is_finite()` 只在两轴均为有限值（非 NaN、非 ±inf）时为真，语义本身正确；但调用方要判的常常只是**一个轴**是否有界。当前组件层 17 个头文件有 22 处 `is_finite()` 调用，多处拿两轴判定做单轴决策并造成真实误伤：例如 `widget/popup.h` 的 `free.max = Size{.width = c.max.is_finite() ? c.max.width : 4096.0F, .height = ...}` 在**宽有界、高无界**（纵向 `Scroll` 中常见）时把有限的 `c.max.width` 错换成 4096；同文件另两处 `!c.max.is_finite()` 与 `widget/dialog.h` 的 `if (!c.max.is_finite()) self = Size{400, 300}` 也会在仅单轴无界时连同有限轴一起重置。`examples/demos/demo_common.h` 已被迫留下「绝不能用 `c.max.is_finite()` 判定宽度」的绕行注释，但绕行写法 `c.max.width != std::numeric_limits<float>::infinity()` 仍会让 NaN 宽度漏过（NaN 不等于 +inf，被误判为有界宽度直接使用）。
- **纯数字类型埋全局副作用并给出错误降级值**：`core/transform.h` 的 `Matrix2D::inverse()` 是内联值类型方法，却在 `|det| < 1e-6` 时调用 `Diagnostics::degraded`（全局收集器 + 全局 Logger 日志，且 `StrictMode::On` 下升级为 `std::terminate` 硬失败），随后返回**单位矩阵**。这不仅迫使纯矩阵头引入 `diagnostics.h`（连带 `result.h`、错误码表与日志链），还让两个消费方承接受害：`painter.cpp` 离屏合成在缩放矩阵奇异（如 `scale(0)`）时拿单位矩阵逆映射，把本应缩为零面积的内容**按未变换原样绘制**；`widget.cpp` 的 `adjust_for_transform` 在命中测试里同样用单位矩阵逆映射，使缩放为 0（或压扁为一线）的控件**在原未缩放坐标处仍可被点中**。而「缩放到 0」本身是入场动画的合法中间帧，严格模式下不该终止进程。连带可见的维护漂移是 `matrix2d-degenerate` 只作为字符串 slug 出现在 `transform.h` 与测试里，并未登记进 `errors.toml`，靠 `GeneralUnknown` 兜底改 severity。
- **诊断字符串入口按位堆叠 `string_view`**：`Diagnostics::report(message, where, code, is_degraded)`、`warn(message, where, code)`、`degraded(message, where, code)` 把三个语义完全不同的 `string_view` 并排摆放（再加一个布尔尾巴），`warn("TODO", what)` 把说明文字落进 `where`、`atspi_bridge.cpp` 末尾传 `"aurora.atspi", {}` 都是这种按位接口直接诱发的形态，与同文件 `ErrorOverrides` 注释批评的「按位字符串参数」自相矛盾。另外字符串版 `report(..., is_degraded = false)` 默认路径与 `warn(...)` 逐字等价，仅为内部转发多背一个公开布尔参数。
- **无障碍角色靠字符串魔法匹配且夹带死键**：`core/accessibility.h` 的内联 `infer_accessibility_role(std::string_view)` 维护约二十个字面量分支，`Widget::accessibility_role()` 基类默认调 `infer_accessibility_role(type_name())`。问题有三：① 新增控件若忘了改这张字符串表，或非通用容器想显式 `Generic`，都会与「漏配」混在一处，静默回落 `Generic`；② 子类一旦覆写 `type_name()`（如自定义派生按钮起自己的类型名）就会**丢掉父类本该继承的角色**；③ 字符串表里已混入并不存在的类型名——`"ImageView"`、`"SvgImage"`、`"Label"`、`"Header"`、`"AppBar"` 既不是任何控件 `type_name()` 的返回值，也不是 `aurora_api.json` 中任何 `"type"` 条目（真实图像控件 `type_name()` 是 `"Image"`），维护者改这张表时根本得不到编译期或 schema 校验。而库内另有 `Dropdown`、`Chip`、五个图表族控件等一批类已经直接用 `accessibility_role() const -> AccessibilityRole override` 自声明角色，`ARCHITECTURE.md` §8.5 也已写明角色应由控件覆写自声明——基类默认的字符串推断与这一架构口径相冲突。

五项变更同属「把运行期魔法/弱类型约定前移为编译期类型与显式声明」一类契约收口，共用一次破坏性变更与迁移批次发布，避免分五次连续打碎同批调用点（如 `Font` 拼装处同时涉及字重与类型转换）。

### 与既有设计不变量的对齐

- 对齐 `SPECIFICATIONS.md` §5 的 `SPEC.API.STRONG-TYPES.001`（强类型 + 编译期校验）、`SPEC.API.MINIMAL-COMPOSITION.001`（正交最小 API，不堆兼容重载）、`SPEC.API.EXPLICIT-FIRST.001`（显式优于隐式）与 `SPEC.PERF.API.TOKEN-EFFICIENCY.001`（精简公共头依赖链，纯数值矩阵头不再拖入诊断链）。
- 不违背 `ARCHITECTURE.md` §12.4「`slug` 冻结只增不删」：`errors.toml` 零删改（`matrix2d-degenerate` 本就不在表内）。
- 不违背 `ARCHITECTURE.md` §8.5「不扩 `AccessibilityRole` 的现有取值」：本提案只改角色声明方式，不新增/重命名枚举项。
- `Font` 非标准连续字重不塞进枚举：可变字体任意 `wght` 取值（如 450）继续由既有 `Font::variations`（`FontVariation{"wght", 450.0F}`）承载。

## 变更内容

### 字重公共面统一为 FontWeight

**1. `Font` 与公共查询签名收口**（`core/font.h` 新增 `#include "aurora/core/enums.h"`）：

```cpp
struct Font {
    std::string family = "sans-serif";
    float size_pt = 14.0F;
    FontWeight weight = FontWeight::Normal;  // 九档枚举字重；默认 Normal(400)。连续可变字重走 variations 的 wght 轴
    std::vector<FontVariation> variations;
    // operator== 逐字段不变（FontWeight 可直接 == 比较，保留现有手写 noexcept 比较形式）
};
```

`render/font_discovery.h` 与 `render/font_engine.h` 公共签名同步改为枚举（默认值由字面 `400` 改 `FontWeight::Normal`，调用端可省略实参的默认值语义不变）：

- `resolve_faces(const std::string &family, FontWeight weight = FontWeight::Normal) -> const std::vector<FontFace *> &`
- `resolve_faces(const std::string &family, FontWeight weight, std::span<const std::string> fallback_families) -> const std::vector<FontFace *> &`
- `resolve_family_faces(const std::string &family, FontWeight weight = FontWeight::Normal) -> const std::vector<FontFace *> &`
- `font_variation_axes(const std::string &family, FontWeight weight = FontWeight::Normal) -> std::vector<FontAxisInfo>`
- `FontEngine::variation_axes(const std::string &family, FontWeight weight = FontWeight::Normal) -> std::vector<FontAxisInfo>`

**2. 序列化与 FreeType 边界显式转换**：

- `FontFace::weight` 保持 `int` 不动（它是 FreeType/OS 选面的**实际字重**记录，含平台非标准字重与 `wght` 变轴派生取值，并参与逐字形 `weight < 600` 合成粗体裁决）。
- `font_discovery.cpp` / `font_engine.cpp` 内的选面、分段构建（`SegmentBuilder::weight`）与缓存键内部实现保留 `int weight` 形参（放匿名命名空间或 `detail` 内部函数，不进公共头）。公共 `resolve_faces` 等入口仅在 `.cpp` 入口边界做一次 `static_cast<int>(weight)` 转交内部实现，内部不再对同一调用链重复转类型。
- 绘制/度量处的阈值比较直接利用 scoped enum 的关系运算：`Font::weight` 上把 `f.weight >= 600` 写为 `f.weight >= FontWeight::SemiBold`（`SemiBold` 值即 600，与旧阈值数值完全等价）；需要与 `FontFace::weight`（`int`）比较或计算 `delta` 的地方显式 `static_cast<int>(f.weight)`。
- `Font` 拼装处（`Text`、`Button` 等 widget 以及 `TypeScale` 的 15 处指定初始化 `Font{.size_pt = ..., .weight = 400/500}`）全部改为枚举字面量：`400` → `FontWeight::Normal`、`500` → `FontWeight::Medium`、`700` → `FontWeight::Bold`（其余数值按同名档位一一对应），删去拼装处的 `static_cast<int>(font_weight())`。`font_discovery.cpp` 的 `SegmentBuilder{.weight = weight}` 与 `locale.cpp` 的 `Weighted` 等同名非 `Font` 字段不做机械替换，按结构体类型甄别。

**3. 控件写件与代码生成去整型旁路**：

- 删除 `TextProps::set_font_weight(int)` 与 `ButtonProps::set_font_weight(int)` 两个重载（`text.h` / `button.h`），仅保留 `set_font_weight(FontWeight)`；头注释去掉「代码生成器按数值字面量发射」说明。
- JSON 线协议不变：`props_io.h` 的 `font_weight_to_json`（写 `"100"`…`"900"` 数值字符串）与 `json_to_font_weight`（读数值字符串/整数并映射到枚举）保持现有编码不变，`Font` 的 `operator==` 行为不变。
- `widget/codegen.h` 收口 `FontWeight` 发射分支：`descriptor_enum_expression` 删除对 `FontWeight` 数值字符串「不拼枚举项」的特殊绕行（若该绕行在通用自描述函数内，改为只对声明了标准标识符枚举的类型生效，`FontWeight` 统一交给专用分支，避免产出 `au::FontWeight::400` 这种非法表达式）；`emit_font_weight` 改为「`json_to_font_weight(value)` 得 `FontWeight` → 映射到枚举项名（`Normal` / `Bold` 等九名）→ 经 `emit_enum_value` 或等价拼接发射 `au::FontWeight::<名>`」，供 `.set_font_weight(au::FontWeight::<名>)` 调用。非九档数值字符串按 `json_to_font_weight` 现行规则回落 `FontWeight::Normal`（发射 `au::FontWeight::Normal`），与 `from_json` 反序列化结果保持一致，往返语义 `from_json(to_json)` 不变。

**消费者迁移**：`Font{.weight = 700}` → `Font{.weight = FontWeight::Bold}`；`resolve_faces("sans", 700)` → `resolve_faces("sans", FontWeight::Bold)`；`text.set_font_weight(700)`（或 `.font_weight(700)` 形式若存在整型重载，一并核查收敛为枚举）→ `.set_font_weight(FontWeight::Bold)`。外部动态整数配置在序列化边界用 `json_to_font_weight` 转成枚举；要表达非九档连续字重（如 450），用 `Font::variations` 加 `FontVariation{"wght", 450.0F}`，不再写进 `Font::weight`。

### Size 补单轴有限性查询并迁移调用点

在 `core/types.h` 的 `Size` 上新增两个 `constexpr` 成员，并让 `is_finite()` 委托二者：

```cpp
[[nodiscard]] constexpr auto has_finite_width() const noexcept -> bool { return std::isfinite(width); }
[[nodiscard]] constexpr auto has_finite_height() const noexcept -> bool { return std::isfinite(height); }
[[nodiscard]] constexpr auto is_finite() const noexcept -> bool { return has_finite_width() && has_finite_height(); }
```

命名遵循「函数名一律为动词或动词短语，命名风格统一」：新增谓词采用 `has_` + 形容词名词短语（`has_finite_width` / `has_finite_height`），与库内既有 `has_interactive_action()`、`has_action()`、`has_pending()` 同构；两者词序严格对称（`has_finite_` 前缀后接轴名），不采用名词起头的 `width_is_finite` 写法。既有 `is_finite()`（`is` + 形容词性质谓词）保留原名，三个成员同属 be/have 动词族谓词，风格一致。本提案及其实现拆出的其他新增辅助函数同样一律以动词起头（动词或动词短语），禁止名词短语当函数名。

仓内所有 `Size::is_finite()` 调用点逐处按语义归类迁移（不按文件一刀切）：

- **只服务宽度决策的**改 `c.max.has_finite_width()`；**只服务高度决策的**改 `c.max.has_finite_height()`（典型如 `dialog.h`、标题栏、滑块宽度、抽屉/分割面板宽度）。
- **逐轴分别构造 `Size` 的**两轴各用各的谓词（典型如 `popup.h` 的 `free.max`：`width = c.max.has_finite_width() ? c.max.width : 4096.0F`，`height = c.max.has_finite_height() ? c.max.height : 4096.0F`）。
- **同一段代码在单轴无界时需按轴独立回退的**（如 `popup.h` 两处分支、其他 `if (!c.max.is_finite())` 同时覆盖两轴的逻辑）：按 `width` 是否有限、`height` 是否有限分别决定该轴取 `c.max` 还是回退值/内容测量值，而不是两轴共用一个布尔分支。迁移时逐处核对回退方向（`loose` 两轴独立语义不变）。
- **确需双轴同时有界的**（若审查后存在）保留 `is_finite()`。
- `examples/demos/demo_common.h` 宽度判断改为 `c.max.has_finite_width()`，删掉「绝不能用 `c.max.is_finite()`」绕行注释与 `!= infinity` 手写比较（顺带消除 NaN 宽度被误判为有界的漏洞）。`include/aurora/modifier/` 下若留有同类绕行注释同步清理。

此迁移属于行为纠偏：只在「一轴有限、另一轴为 ±inf 或 NaN」的输入下改变原先被误替换的轴取值；双轴有界与双轴均无界的既有输入输出不变。

### Matrix2D::inverse 改返回 std::optional 并上移副作用

`core/transform.h`：

- `inverse()` 新签名为 `[[nodiscard]] auto inverse() const -> std::optional<Matrix2D>`：当 `std::fabs(det) < 1e-6F` 时返回 `std::nullopt`，不再调用 `Diagnostics::degraded`、不再返回单位矩阵；可逆分支用 `*result` 值返回 `Matrix2D`（零堆分配，数学阈值 `1e-6` 不变）。
- 头依赖清理：去掉 `#include "aurora/core/diagnostics.h"`，加入 `<optional>`；`Matrix2D` 类注释与 `inverse()` 文档去掉「上报 `matrix2d-degenerate` 降级记录 / 降级为单位矩阵」与错误降级需求引用，改为「数学上不可逆（`|det| < 1e-6`）返回空 `std::optional`，不读全局状态、不产生诊断、不抛异常；调用方按自身语境决定跳过绘制或判定未命中」。`transform.h` 因此不再向每个包含矩阵的使用者传导 `result.h` / `error_codes.gen.h` / `log.h` 头链。门禁关系已核对：`check_no_optional_in_public_signature` 只扫继承 `AbstractProps` 的已迁移属性类，而 `Matrix2D` 是普通几何结构体、不在该门禁判定面内，因此无需改动其 `EXEMPTIONS` 白名单（也不得为省事扩改该门禁）。

全部已知调用点（实现 2 处、测试 3 处，实施时再全仓检索 `inverse(` 兜底复核）同步迁移：

1. `src/aurora/render/painter.cpp` 离屏像素合成（`composite_pixels` 中求逆处）：改为 `const std::optional<Matrix2D> inv = matrix.inverse(); if (!inv.has_value()) { return; }`——行列式为 0 意味着二维源图被压成零面积点/线，**正确行为是不绘制**，而非旧代码拿单位矩阵把源图整张画上屏幕。此处**不补发** `Diagnostics::degraded`（保证 `scale` 从 0 开始的缩放动画在 `StrictMode::On` 下也不触发硬失败，且不逐帧刷诊断）。下文对 `inv` 的分量读取全部改为 `inv->m11` / `(*inv).m11` 等指针/解引用访问。
2. `src/aurora/widget/widget.cpp` 的 `hit_test` 与 `hit_test_chain` 共用的匿名命名空间 `adjust_for_transform`：返回类型改为 `std::optional<Point>`；`local_mat.inverse()` 无值时返回 `std::nullopt`，有值时返回 `inv->apply_to_point(local) - tf.translation`。两个调用点 `hit_test`（原取 `const Point local_adj`）与 `hit_test_chain` 在拿到 `!local_adj` 时直接判未命中（前者返回 `nullptr`，后者返回空链 `{}`）——零面积不可见内容既不绘制也不应响应指针，取代旧代码「用单位矩阵在原未变换位置命中」的错误行为。
3. 测试：`tests/unit/utest_transform.cpp` 可逆往返用例对 `inv` 解引用取值；原 `degenerate_inverse_degrades_to_identity` 改写为「退化矩阵返回 `std::nullopt` 且零诊断零副作用」用例；`tests/unit/utest_painter.cpp` 两处 `inverse()` 调用同步解引用 `inv`（这两处矩阵本身可逆，像素期望不变）。

### Diagnostics 字符串上报参数结构化

在 `core/diagnostics.h` 的 `namespace aurora` 下新增聚合结构体（置于 `Diagnostics` 类外，遵循扁平命名空间）：

```cpp
/// @brief Diagnostics 字符串上报的位置与错误码上下文（用具名指定初始化替代按位 string_view 序列）。
/// @note 视图非拥有：上报入口同步把内容复制进 Diagnostic/Error 字段，不跨调用持有视图。
/// @note Thread: main-thread only
/// @note Side-effects: none
struct DiagnosticContext {
    std::string_view where{};  ///< 位置（file:line 或控件类型名；空为未指定）
    std::string_view code{};   ///< 冻结 slug（驱动表元数据注入；空或未知按无码兜底）
};
```

`Diagnostics` 公开静态入口收敛为（结构化 `Error` 重载保留不动）：

- `static auto report(std::string_view message, DiagnosticContext context = {}) -> void;`
- `static auto report(const Error &error, bool is_degraded = false) -> void;`（保留）
- `static auto warn(std::string_view message, DiagnosticContext context = {}) -> void;`
- `static auto warn(const Error &error) -> void;`（保留）
- `static auto degraded(std::string_view message, DiagnosticContext context = {}) -> void;`
- `static auto degraded(const Error &error) -> void;`（保留）

行为与迁移口径：

- **删除**旧公开重载 `report(string_view, string_view, string_view, bool)`、`warn(string_view, string_view, string_view)`、`degraded(string_view, string_view, string_view)`，不保留兼容转发重载（避免花括号 `{a, b}` 与结构体/字符串视图产生二义，也不留两套形态长期并存）。
- **字符串 `report(message, context)` 语义固定为非降级普通上报**（等价于 `warn(message, context)`）；原第 4 参 `is_degraded = true` 的调用方改调 `degraded(message, context)`。这样 `is_degraded` 布尔不再出现在字符串入口上，`warn` / `degraded` 的语义名与行为一一对应。
- `src/aurora/core/diagnostics.cpp` 内部用匿名命名空间单一辅助函数（形参 `message`、`context`、`bool is_degraded`）承载原字符串组装与 slug 查表注入逻辑，三个公开字符串入口只做薄转发；`record(Diagnostic &&, bool)` 收尾、`code_enum == GeneralUnknown` 时的 severity/日志级别推导、`StrictMode::On` 对 `degraded` 的硬失败、环形缓冲与 `take()` 语义全部逐字不变。`DiagnosticContext` 中的 `string_view` 只在本次调用内复制使用（`Error` 各字段本身是 `std::string` 持有副本），无悬垂风险。
- **仓内调用点迁移规则**（覆盖 `src/`、`include/`、`tests/` 下全部多参调用；单参 `warn(msg)` / `warn(error)` / `degraded(err)` / `report(err)` 源码零改动）：
  - `Diagnostics::warn(m, w)` → `Diagnostics::warn(m, {.where = w})`（例如 `todo.h` 的 `warn("TODO", what)` → `warn("TODO", {.where = what})`，`where` 落位修正）。
  - `Diagnostics::warn(m, w, c)` / `degraded(m, w, c)` → `Diagnostics::warn(m, {.where = w, .code = c})` / `degraded(...)`；原第 3 参为 `{}` 的（如 `atspi_bridge.cpp` 多处 `"aurora.atspi", {}`）省略 `.code`，写 `{.where = ...}`。
  - `Diagnostics::report(m, w, c, false)` → `Diagnostics::report(m, {.where = w, .code = c})`；`Diagnostics::report(m, "", "", true)` → `Diagnostics::degraded(m)`；带非空 `where`/`code` 且 `true` 的写 `Diagnostics::degraded(m, {.where = ..., .code = ...})`。
  - 注释内示例同步更新：`include/aurora/state/coroutine.h` 注释中的 `Diagnostics::report(r.error().message, {}, r.error().code());` 改为 `Diagnostics::report(r.error());`（结构化重载完整保留 message/where/code 与表驱动元数据，比拆字段更优）；`modifier/`、`widget/` 头内联降级调用（如 `modifier_layout.h` 的 `degraded("...", "layout")`）改为 `{.where = "layout"}`。

### 无障碍角色由控件覆写自声明并加注册表全量门禁

1. **删除字符串推断函数**：从 `core/accessibility.h` 删除内联 `infer_accessibility_role(std::string_view)`（连同那批含死键的字符串分支）；`AccessibilityNode::role` 的字段注释改为「由控件 `accessibility_role()` 自声明」。`default_actions` 及其他按 `AccessibilityRole` 值运算的纯函数保持不变。`core/` 继续保持零 `widget/` 依赖、不生成任何类型名字符串表进 core。
2. **基类默认与内置控件覆写补齐**：
   - `Widget::accessibility_role()`（声明在 `widget/widget.h`，定义在 `src/aurora/widget/widget.cpp`）默认实现改为 `return AccessibilityRole::Generic;`，**不读 `type_name()`**。Doxygen 改为「基类默认返回 `Generic`；具非通用语义的控件须覆写本方法自声明角色，派生控件未覆写时沿虚继承链继承父控件角色」。
   - 对当前 18 个依赖字符串推断拿到非 `Generic` 角色、且有真实 `type_name()` 返回值的控件类，在各自类声明中补齐显式覆写（行内返回常量即可，角色取值与原映射**逐项一致**，不借机改读屏角色）：

| 控件头文件 | 补齐 `accessibility_role()` 的类 | 返回值（与原字符串推断一致） |
|:---|:---|:---|
| `widget/button.h` | `Button` | `AccessibilityRole::Button` |
| `widget/text.h` / `widget/rich_text.h` | `Text` / `RichText` | `AccessibilityRole::Text` |
| `widget/text_input.h` / `widget/rich_text_edit.h` | `TextInput` / `RichTextEdit` | `AccessibilityRole::TextInput` |
| `widget/checkbox.h` / `widget/switch.h` / `widget/slider.h` | `Checkbox` / `Switch` / `Slider` | `AccessibilityRole::Checkbox` / `Switch` / `Slider` |
| `widget/image_widget.h` | `Image` | `AccessibilityRole::Image` |
| `widget/lazy_list.h` / `widget/grid_view.h` / `widget/data_widgets.h` | `LazyList` / `GridView` / `ListView` / `DataTable` / `TreeView` | `AccessibilityRole::List` |
| `widget/progress.h` | `ProgressIndicator` | `AccessibilityRole::Progress` |
| `widget/dialog.h` / `widget/popup.h` / `widget/drawer.h` | `Dialog` / `Popup` / `Drawer` | `AccessibilityRole::Dialog` |

   - 这 18 类之外、已经自己覆写了 `accessibility_role()` 的 19 个头文件类（如 `Dropdown`、`Chip`、`skeleton.h` 的 `Skeleton` 显式 `Generic`、图表族五控件返回 `Image` 等）保持不动；其余普通容器/布局控件继续走基类 `Generic`（无需为纯容器强加样板覆写）。注意 `ProgressDialog` 的 `type_name()` 是 `"ProgressDialog"`，从未命中旧推断表（旧映射只含 `"Dialog"` / `"Popup"` / `"Drawer"`），迁移后继续为 `Generic`，不做顺带角色变更；未注册进 `WidgetRegistry` 的 `Dialog` 类在单测中直接断言其覆写返回 `AccessibilityRole::Dialog`。
   - **有意的多态改进**：派生自上述控件的子类，即使覆写了 `type_name()`，只要未覆写 `accessibility_role()`，就会经 C++ 虚函数继承拿到父类角色（旧逻辑下改 `type_name()` 会静默掉成 `Generic`）；子类若确需不同角色或 `Generic`，显式覆写即可。死键 `"ImageView"` / `"SvgImage"` / `"Label"` / `"Header"` / `"AppBar"` 不再产生隐式映射（自定义类若确实需要这些角色，覆写虚函数即可）。
3. **门禁选型：用 `WidgetRegistry` + 测试内冻结期望表做全量角色对账（不加生成字符串表、不新增脚本门禁）**：
   - 依据现有事实：`WidgetRegistry::instance().list_types()`（配 `register_core_widgets()`）的键集合已与 `aurora_api.json` `widgets[].type` 一一对应（`itest_api_json_integrity` 有差集断言守着两者同步）；`itest_default_construct` 已证明除 `Canvas` / `Repeater` / `Provider` / `ReorderableList` 四个不可由空 JSON 重建的运行时类型外，其余类型均可用 `WidgetRegistry::instance().make(type, Json::object())` 构造出真实实例。
   - 在既有 `tests/unit/utest_accessibility.cpp` 中把原 `infer_role_maps_known_type_names` 与 `infer_role_unknown_falls_back_to_generic` 两例替换，并同步迁移依赖 `ProbeLeaf::type_name()` 隐式推断的既有用例（`build_tree_maps_roles_and_default_actions`、`build_tree_recurses_and_counts_nodes` 中的 `ProbeLeaf{"Button"}` / `{"Text"}` / `{"Header"}` / `{"Slider"}` 改为显式角色测试桩或真实内置控件，角色断言值不变；`Header` 属被删死键，改用显式 `AccessibilityRole::Header` 桩保留递归计数意图），新增用例如下：
     - `base_role_does_not_infer_from_type_name`：测试桩控件覆写 `type_name()` 返回 `"Button"`、不覆写 `accessibility_role()`，断言 `accessibility_role() == AccessibilityRole::Generic`（证明字符串魔法匹配彻底移除）。
     - `derived_widget_inherits_declared_role_without_matching_name`：测试桩继承 `Button`、覆写 `type_name()` 返回自定义名字、不覆写 `accessibility_role()`，断言拿到 `AccessibilityRole::Button`。
     - `every_registered_widget_role_is_explicitly_declared`：建一张**测试文件内冻结的 `std::map<std::string, AccessibilityRole>` 期望角色表**（覆盖 `list_types()` 每一个类型键，含显式标为 `Generic` 的布局容器）。遍历 `list_types()`：① 表必须含该键（新注册控件未表态 → 立即转红）；② 对可 `make` 的类型构造实例断言 `instance->accessibility_role() == expected`，对那 4 个不可空构造类型维持 `make` 失败断言并核对其声明的期望角色（四者均为 `Generic`；未来若其中一个补上覆写，同步在表中与构造方式中更新）；③ 遍历结束后断言表中不存在 `list_types()` 之外的陈旧键（删控件未清表同样转红）。

### 非目标

- 不新增 `AccessibilityRole` 枚举取值（如不把 `TreeView`/`DataTable` 改为新角色值，原返回 `List` 维持不变）；不改 `AccessibilityNode` 字段与平台四桥（UIA / AT-SPI / ARIA / macOS AX）代码（桥只读 `w.accessibility_role()` 产出的角色，天然消费新结果）。
- 不改动 `FontFace::weight`、`SegmentBuilder::weight`、`TitleBarStyle::title_font_weight` 的 `int` 类型（前两者属 FreeType/选面内部门户，末者属原生窗口样式度量），不新增连续字重数值属性键；`font_weight` 的 JSON 编码保持 `"100"`…`"900"` 数值字符串。
- 不改 `Diagnostics` 收集器/环形缓冲的线程模型、`record()` 的元数据注入与严重级别推导、`StrictMode` 语义，也不改 `ErrorOverrides` 定义；不处理 `errors.toml` 行增删（`matrix2d-degenerate` 不再发出，不新增表项也不删表项）。
- 不改 `Constraints` 求解协议、Flex/Grid 算法与 golden 基线预期（`Size` 单轴纠偏若有意外 golden 变化，须先逐像素核查是预期纠偏还是误伤，再决定是否更新基线并在变更记录写明）。
- 审查报告中的低优先一致性清单（include 风格统一、`Point`/`Size`/`EdgeInsets` 补 `operator==`、`Error::where()` 缓存、`Provider::name()` 返回类型、`utf8.h` 平台段、`math.h` 命名、`thread_pool.h` 接口可见性、`strict_mode.h` 宏暴露）不在本提案范围内，后续按各自性质另批处理。

## 验收判据

- **字重类型与负向编译期检查**：在 `tests/unit/` 既有对应测试文件中补 `static_assert` 与运行时断言：
  - `static_assert(std::is_same_v<std::remove_cvref_t<decltype(std::declval<Font &>().weight)>, FontWeight>)` 成立；`static_assert(!std::is_assignable_v<decltype(std::declval<Font &>().weight), int>)` 成立（整型字面量不可再隐式赋给 `Font::weight`）。
  - 对 `TextProps::set_font_weight` 与 `ButtonProps::set_font_weight` 用显式成员函数指针类型 `TextProps &(TextProps::*)(FontWeight)` / `ButtonProps &(ButtonProps::*)(FontWeight)` 取址，配合 `std::is_invocable_v<..., Props &, int>` 断言对 `int` 实参不可调用（确认 `int` 重载已删且 `int` 不能隐式转 `FontWeight`）。
  - `Font::operator==` 对 `weight` 相异（`FontWeight::Normal` vs `FontWeight::Bold`）判不等；`Font{}` 默认 `weight == FontWeight::Normal`；`TypeScale` 的 `title_medium` / `label_small` 等默认字重分别为 `FontWeight::Medium` / `FontWeight::Medium`、正文档为 `FontWeight::Normal`（与旧数值 400/500 等价）。
  - 可变字重贯通：给带 `wght` 轴的测试可变字体（沿用现有字体测试夹具与 SKIP 口径）设 `Font{.weight = FontWeight::Normal, .variations = {{"wght", 700.0F}}}`，断言派生面按 `wght` 取值生效且不叠合成粗体——证明连续字重改道 `variations` 后既有能力不丢。
  - `resolve_faces("sans-serif", FontWeight::Bold)`、`resolve_family_faces(..., FontWeight::Bold)`、`font_variation_axes(..., FontWeight::Normal)`、`FontEngine::variation_axes(..., FontWeight::Bold)` 与旧数值 700/400 解析出的同一批面集合一致。
- **序列化与 `to_code` 往返**：
  - `font_weight` 属性 JSON 读写仍为 `"100"`…`"900"` 数值字符串（如 `Bold` 序列化出 `"700"`，`json_to_font_weight` 读 `"700"` 回 `FontWeight::Bold`，读非法值按现行规则回落 `Normal`）；刷新 `cmake --build build --target aurora_api_json` 后 `check_api_schema_sync` 通过，`aurora_api.json` 中 `font_weight` 属性键、`type`、`default` 零变化（若因描述文字修订产生差异，须核对仅为预期描述更新）。
  - `itest_to_code` 相关断言改为检查产物包含 `set_font_weight(au::FontWeight::Bold)`（按该文件既有 `au::` 限定断言方式精确匹配），不含 `.set_font_weight(700)`；对 `"400"`、`"500"`、`"700"`、`"900"` 生成代码均为 `au::FontWeight::Normal` / `Medium` / `Bold` / `Black` 合法枚举项。`itest_codegen_matrix` 产物编译矩阵继续全绿（不因 `FontWeight` 发射形态变化产生编译失败格或豁免清单变动）。
- **`Size` 单轴有限性判别测试**（放 `utest_types.cpp` 与覆盖 `Popup`/`Dialog` 的既有对应单测文件，套件名与源文件 stem 保持一致）：
  - 构造 `Size{.width = 800.0F, .height = std::numeric_limits<float>::infinity()}`：`has_finite_width() == true`、`has_finite_height() == false`、`is_finite() == false`；反向单轴 `-inf` 与单轴 `NaN` 同样 `has_finite_width()` 判假（`NaN` 用例直接覆盖，防止退回 `!= inf` 写法）。
  - 对仅 `height` 无界的约束 `Constraints{.min = {0,0}, .max = {800, inf}}` 调 `Popup`（`widget/popup.h` 对应分支）与 `Dialog` 的 `layout`：断言传给子内容或本控件的 `max.width` 保持 **800**（旧代码分别误改 4096 或 400），而 `max.height` 走该分支既定的无界轴回退/内容测量逻辑；宽无界、高有界（`max = {inf, 600}`）对称用例断言 `max.height` 保持 **600** 不被重置。先用旧实现跑这两例确认**能转红**，再落修复确认转绿（避免非判别性测试假绿）。
- **矩阵求逆纯值化与调用方行为**：
  - `utest_transform` 新用例 `degenerate_inverse_returns_nullopt_without_side_effect`：对 `Matrix2D::from_scale(0.0F, 0.0F)` 及奇异 shear 矩阵调用 `inverse()` 返回 `!has_value()`；调用前后 `Diagnostics::count()` 增量为 **0**（不触发 Logger/收集器）；在 `set_strict_mode(StrictMode::On)`（RAII 恢复为 `strict_mode()` 进入前取值）下重复调用**不终止**、正常返回空 optional。可逆矩阵 `inverse()` 有值且 `M * M⁻¹` 与恒等误差 `< 1e-4F`（`utest_transform` 往返用例改为解引用 optional 后保持原精度阈值）。
  - 编译/依赖核验：`include/aurora/core/transform.h` 中不再出现 `diagnostics.h` 包含（可用预处理或静态文本核查，不再经矩阵头传递引入 `Diagnostics` 声明）。
  - 调用方行为：在 `utest_painter`（或对应变换合成用例所在套件）补「对非恒等基底色画布以 `scale(0, 0)` 矩阵合成一张不透明源图」用例——断言目标画布像素**保持底色不变**（证明不再用单位矩阵画原图），且诊断计数不变；在 widget 命中测试既有套件补「`.scale(0.0F)`（缩放坍缩为零面积）的控件在原布局中心点做 `hit_test` / `hit_test_chain` 均不命中」用例（先用旧实现验证该断言能转红）。
- **`Diagnostics` 结构化参数与行为等价**：
  - 类型检查：`std::is_aggregate_v<DiagnosticContext>` 为真；`DiagnosticContext{}` 的 `where` 与 `code` 均空；支持 `{.where = "w", .code = "slug"}` 指定初始化与省略 `.code` 部分初始化。
  - 旧按位调用不再可编译：通过 `std::is_invocable`（静态成员函数指针类型）`static_assert` 验证不存在接受 `(std::string_view, std::string_view, std::string_view, bool)` 的 `report` 签名、也不存在接受三 `string_view` 的 `warn`/`degraded` 签名。
  - 行为等价：迁移 `utest_diagnostics` 既有全部用例（表驱动 slug 注入元数据、`where` 字段、`custom-unknown-slug` 保留原码、`GeneralUnknown` 在 warn/degraded 下的 severity 与 Logger 级别差异、`report(error, true)` 与 `degraded(error)` 的 `StrictMode` 拦截、环形缓冲上限与 `take()` 清空），除调用语法改为 `DiagnosticContext` 外**断言期望一条不改**地通过。补一例验证 `DiagnosticContext` 传临时 `std::string` 的 `.c_str()` 构造视图（在调用表达式内同步消费）后，`take()` 取出的 `Diagnostic` 字段内容完整（验证视图已复制而非存视图）。
  - 全仓文本核查：`include/`、`src/`、`tests/` 下不再存在 `Diagnostics::(report|warn|degraded)` 的第二、第三个位置 `string_view` 旧式多字符串实参调用；`coroutine.h` 与 `todo.h` 的注释/实现示例与新签名一致。
- **无障碍角色零回归与门禁有效性**：
  - 上节 `every_registered_widget_role_is_explicitly_declared` 用例落地后，对本次迁移涉及的 18 个控件角色与迁移前字符串映射**逐个相等**（同一份冻结表在改动前先跑一次：临时让它对旧代码跑这 18 项非 Generic 期望断言确认全部一致，再删 `infer_accessibility_role` 落新表），保证内置控件读屏角色零回退。
  - 门禁自证：手工在临时分支新增一个假注册类型（或在测试中临时向 `list_types` 对应集合模拟一个不在表内的键 / 从冻结表删一个真实键），确认 `every_registered_widget_role_is_explicitly_declared` 如期转红（缺键与陈旧键两个方向都能抓）；验毕移除临时改动。
  - `utest_accessibility` 中原两个字符串推断测试已删除，全仓 `include/`、`src/`、`tests/` 对 `infer_accessibility_role` 的引用归零；`AccessibilityRole` 枚举项数量与取值不变，`default_actions` 测试原样通过；`itest_api_json_integrity`（`WidgetRegistry` 与 `aurora_api.json` 类型集一致）与 `itest_default_construct`（可重建类型判定名单）继续通过。预期本提案不改变任何 widget 的 `describe()` 属性表 ⇒ `aurora_api.json` 无角色相关新键。
- **全量门禁与跨模块回归**：`cmake --build build --target aurora_api_json` 后跑 `ctest --preset ninja-test --output-on-failure` 全量通过（含全部 `check_*` 静态门禁，重点核对 `check_api_schema_sync`、`check_naming_conventions`、`check_doc_comments`、`check_api_budget`、`check_core_layer_boundary`、`check_codespec_xref`、`check_code_doc_sync`、`check_change_proposals`、`check_declared_gates`）；`format-check` 通过；改动公共头按 `AGENTS.md` §3.1 完成 `lint` 定向检查（无新增 finding）。若 `Size` 单轴纠偏触发个别既有 golden 像素差异，必须先附差异定位与逐像素核对结论（确认属预期单轴纠偏而非回归）再更新基线并在 CHANGELOG 记录；其余场景 golden 零变化。所有头文件新增/修改公共符号注释符合 `CODING_STANDARDS.md` §13（`@brief` 居首、`@param`/`@return` 齐备），字符串字面量不含中文，代码/注释/文档（本目录提案文件除外）不出现本提案编号与语义短名，也不出现任务编号词。

## 回写落点

- `codespec/specification/01-core.md`：§2.1 的 `Size` 行补 `has_finite_width()` / `has_finite_height()`（含 NaN/±inf 判定与 `is_finite()` 委托关系）；§4.2 方法表改为 `DiagnosticContext` 具名上下文档（写明 `report(message, context)` 等价普通告警路径、`degraded` 才走严格模式硬失败、字符串视图同步复制），删按位四参描述；§7.1 把 `Diagnostics::warn("TODO", what)` 示例改为 `Diagnostics::warn("TODO", {.where = what})`；§7.2 的 accessibility.h 表行删 `infer_accessibility_role`，补「角色类型与默认动作在 core，角色值由 `Widget::accessibility_role()` 自声明」。
- `codespec/specification/03-layout-render.md`：§2.1 补布局/控件测量中「单轴是否有界一律用 `has_finite_width` / `has_finite_height` 判对应轴，禁止拿两轴 `is_finite` 做单轴回退」约定；§8.1 `composite` / `composite_pixels` 段补「变换矩阵奇异（不可求逆）按零面积内容不绘制，不以单位矩阵代替，也不上报 `degraded`」，并补 `Matrix2D::inverse()` 返回 `std::optional<Matrix2D>`、纯数值零诊断副作用说明；§8.2 设计轴与选面段把 `Font::weight` 口径改为 `FontWeight` 九档枚举（默认 `Normal`）、`Font::variations` 的 `wght` 轴承载连续取值，把 `FontEngine::variation_axes` 及正文的 `resolve_faces` / `resolve_family_faces` / `font_variation_axes` `weight` 参数说明改为 `FontWeight`（默认 `FontWeight::Normal`），并注明 `FontFace::weight` 为选面实际字重保留 `int`、边界处显式转换。
- `codespec/specification/04-widget.md`：§2.5 补「字重写件统一只收 `FontWeight`，数值 JSON 经 `json_to_font_weight` 在反序列化边界转换，无 `int` 重载」；§2.6 表与导语删掉「基类走 `infer_accessibility_role(type_name())` 兜底」「自定义控件零改动仍可被推断」旧句，改为「基类返回 `Generic`、非通用控件覆写 `accessibility_role()` 自声明、派生未覆写继承父角色，并由 `WidgetRegistry` 全类型角色冻结表单测对账（新增注册类型未表态即红灯）」；§3.2 `Button` 关键属性行与 §3.1 `Text` 相关行说明 `set_font_weight` 接收 `FontWeight` 枚举；§6.2 补 UI→代码字重发射 `au::FontWeight::<枚举项>` 的口径。
- `codespec/specification/07-environment-modifier.md`：§7.3 中 `Transform` 切片命中说明由「命中测试用逆矩阵映射本地坐标」补全为「取 `inverse()` 可逆时的逆矩阵映射本地坐标；变换奇异（如缩放到 0）时内容零面积不可见，自身与变换内子树均不命中且不产生诊断」，§7.2 `.transform(Matrix2D)` / `.scale` 相关退化说明同步指向该口径。
- `codespec/specification/08-tooling.md`：§2.5.1 第 1、2 条删「`font_weight` 专用整数分支」「`FontWeight` 的 `"400"` 取值名不是合法标识符（落点 `Font::weight` 本就是 int）所以不拼枚举项名」的旧口径，改为「`font_weight` 数值字符串在发射边界映射为 `au::FontWeight::<枚举项>`（`json_to_font_weight` 同口径，非九档值回落 `Normal`），落点为 `set_font_weight(FontWeight)`」；§10.7 若含字重产物字面示例同步核对一致。
- `codespec/ARCHITECTURE.md`：§8.5 角色归属段补「`core/` 不再提供 `type_name()` 字符串角色推断，基类 `Widget::accessibility_role()` 默认 `Generic`、内置与自定义控件以覆写自声明、派生沿虚继承继承角色，注册表全类型角色由测试冻结表全量对账」；§11 设计不变量补「纯几何/数值类型（如 `Matrix2D::inverse`）不读不改全局诊断状态、不触发严格模式终止，降级/跳过策略由消费副作用的调用方决定」。
- `codespec/CODING_STANDARDS.md`：§2 命名段补一条明文化命名规则——函数命名一律为动词或动词短语（以动词起头，如 `set_*` / `get_*` / `make_*` / `find_*` / `resolve_*` / `has_*` / `is_*`），禁止以名词短语起头；布尔谓词前缀按语义统一分族：性质状态用 `is_` + 形容词（如 `is_finite`），拥有/具备关系用 `has_` + 名词短语（如 `has_interactive_action`、本批新增的 `has_finite_width` / `has_finite_height`）；同组多轴或多对象函数的词序严格对称，不混用两套前缀与同义异序写法。
- `codespec/GUIDELINE.md`：§37（自定义控件无障碍配方所在节）核对并在需要处补一句「未覆写 `accessibility_role()` 的自定义控件恒为 `Generic`（不按 `type_name()` 推断），具按钮/滑块等语义的自定义控件必须显式覆写返回对应角色」（`37.3` 已有覆写示例，保持并引用其口径）。
- 非 codespec 落点（随代码同批提交）：仓库根 CHANGELOG.md 在 Unreleased 的 Breaking 段逐项列出 `Font::weight` 与公共字重查询参数改 `FontWeight`、删除 `set_font_weight(int)` 重载、`Matrix2D::inverse` 改返回 `std::optional<Matrix2D>` 且去掉诊断副作用与单位矩阵回落、`Diagnostics` 字符串重载改 `DiagnosticContext` 且删 `is_degraded` 字符串参数、删除 `infer_accessibility_role` 五组破坏性变更并逐条给 Migration 替换示例，在 Added 记 `Size::has_finite_width` / `has_finite_height`，在 Fixed 记单轴无界下 `Popup`/`Dialog` 有限轴被误重置、`NaN` 宽度在绕行比较中漏判、奇异矩阵合成画原图与命中测试误命中、派生自 `Button` 等控件但覆写 `type_name()` 后角色掉成 `Generic` 等问题，并同步 Unreleased 顶部版本元数据无需变动（版本号递增规则按 SPECIFICATIONS.md §12 由发布批次统一处理）；生成物仓库根 aurora_api.json 用 `cmake --build build --target aurora_api_json` 刷新核对；font.h、types.h、transform.h、diagnostics.h、accessibility.h、font_discovery.h、font_engine.h、widget.h、text.h、button.h 等头文件内 Doxygen 注释同步本批契约（不引用行号、不写提案编号）。
