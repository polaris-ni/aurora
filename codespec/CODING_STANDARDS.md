# Aurora 编码规范

> 本文件规定 Aurora 的编码与 API 设计硬规范，所有贡献必须遵守。
> 架构与设计原则见 [`ARCHITECTURE.md`](ARCHITECTURE.md)；功能规格与 API 契约见 [`SPECIFICATIONS.md`](SPECIFICATIONS.md) 及 `specification/`；概念映射见 [`CONCEPTS.md`](CONCEPTS.md)；配方见 [`GUIDELINE.md`](GUIDELINE.md)；编译选项见 [`BUILD_OPTIONS.md`](BUILD_OPTIONS.md)。

---

## 1 错误处理

- **统一错误类型**：全部可失败操作返回 `Result<T>`，不要用裸 `std::optional` 或抛异常表示业务错误。
- **构造即校验**：可失败构造（如 `ImageView::load`、`serialization::from_json`）提供 `make_*()` 工厂，构造时即校验，非法输入立即返回 `Result` 而非延迟崩溃。
- **携带修复建议**：`Error::hint()` 取 [`errors.toml`](errors.toml) 表驱动的默认修复提示；静态表无法表达的调用点特化建议（did-you-mean、合法值枚举等）经 `make_error(..., hint)` 或 `ErrorOverrides.hint` 覆盖，只有 `hint` 单一通道。
- **部分生成容错**：AI 生成的局部代码片段（单文件 / 单函数）应能独立编译；不要把必须的前置声明 / 类型散落在不可见的上文。`Error` 的 `hint()` 直接给出缺失件。
- **调试可定位**：`Error::where()` 由 `make_error` / `make_error_raw` 通过 `std::source_location` 默认参数记录调用点 `文件名:行号`，配置路径 / 资源定位等由 `ErrorOverrides.where` 显式覆盖；日志调用点由 `AURORA_LOG_*` 宏自动附加 `文件:行`；`AURORA_CHECK` 常开（所有构建下失败即 abort，用于继续执行必 UB 的硬不变量）；`AURORA_ASSERT` debug-only（NDEBUG 下裁切，用于参数契约与热路径校验）。

错误的设计模型、分类与生成管线见 [`ARCHITECTURE.md`](ARCHITECTURE.md#12-错误处理架构) §12；错误码全量清单见 [`ERROR_CATALOG.md`](ERROR_CATALOG.md)。

---

## 2 命名

- **名序一致**：属性 / 参数名序与 React / Flutter 对齐（回调用 `on_xxx` 如 `on_click`，非 `click_handler`；子节点用 `children`；尺寸用 `width` / `height`）。避免自创词序。
- **函数名为动词或动词短语**：函数命名一律以动词起头（如 `set_*` / `get_*` / `make_*` / `find_*` / `resolve_*` / `has_*` / `is_*`），禁止以名词短语起头。布尔谓词按语义统一分族：性质状态用 `is_` + 形容词（如 `is_finite`），拥有 / 具备关系用 `has_` + 名词短语（如 `has_interactive_action`、`has_finite_width` / `has_finite_height`）；同组多轴或多对象函数的词序严格对称，不混用两套前缀与同义异序写法。
- **默认参数友好**：高频构造提供默认参数 / 便捷工厂（如 `au::colors::AURORA_BLUE`、`dp(16)`），降低记忆负担。
- **顺序容错**：多参数构造优先用具名写法而非位置参数，具体形态按目标类型选——属性对象一律用 `XxxProps().set_x(...)` 链式写件（`*Props` 已无公有字段，指定初始化器编译即红，见 §11.1）；子节点是构造首参的容器写 `Column({ 子项 }, ColumnProps()...)`；指定初始化器只留给 `Theme` / `ChartSeries` 这类纯数据聚合。三者的共同点是「每个实参都带名字」，避免位置参数顺序错误。
- **强类型几何**：`Length` / `Color` / `Size` / `Point` 为强类型；禁止 `Length(int)` 隐式转换（裸整数编译失败）。已采纳用户字面量 `au::literals`（`100_dp`、`16_ms`、`0xRRGGBB_rgb`），`px(100)` 与 `100_dp` 互补；**禁止头文件全局 `using`**，字面量只在 TU 内按需引入（示例代码用 `using namespace au::literals;`，测试代码按 §3.1 用 using 声明 / 命名空间别名引入，不得用 using-directive）。
- **所有权清晰**：资源所有权用 `unique_ptr` / `shared_ptr` 明确；跨边界传递用 `std::move`。状态句柄（`State<T>` / `ReadOnlyState<T>`）按值传递与捕获——复制即共享同一来源，`get()` 返回借用，不得跨写入、来源重绑或最后持有者释放保存。
- **成员变量命名**：`struct` 成员与类 `public` 成员用**裸名**（无前缀、无后缀，如 `Color::r`、`DragData::mime_type`）；类的 `protected` / `private` 非静态成员统一**尾部下划线**后缀（如 `children_`、`value_`、`on_close_`）；**全仓禁止 `m_` 前缀**。`static` 常量按下一条「常量命名」走 `AURORA_` 前缀 + `UPPER_CASE`（如 `AURORA_NO_SEL`）；`static` 可变成员、`static` `protected`/`private` 成员规则与普通成员一致（尾部下划线）。
- **常量命名**：命名空间 / 文件级与类内 `static constexpr` 常量统一 `AURORA_` 前缀 + `UPPER_CASE` 全大写下划线（如 `AURORA_DEFAULT_MAX_WIDGET_DEPTH`）；禁止 `k` 前缀 CamelCase。**豁免**：镜像外部标准 API 枚举值的常量按官方名原样保留（`AURORA_` 前缀会破坏与外部文档 / 官方头的逐名对照），前提是收敛在专属命名空间内隔离作用域——现有两例：`colors` 命名空间的色板常量（`core/color.h`）与 `rhi::gl` 命名空间的 GL 枚举镜像（`src/aurora/render/gpu/gl_core.h`，如 `TEXTURE_2D` / `RGBA8`，值逐一取自 GL 官方规范）。`FALSE_` / `TRUE_` 的尾部下划线为规避平台宏碰撞的例外，不作为成员命名惯例。
- **生命周期回调强类型**：`au::Lifecycle` 的 `on_mount` / `on_unmount`、窗口级 `WindowState` / `WindowMode` 的 `set_on_*` 回调均为具名 `std::function` 强类型（`MountCb = std::function<void(const BuildContext&)>`、`UnmountCb = std::function<void()>`，`WindowStateHandler` / `WindowModeHandler` 同理）；枚举取值穷尽且按「可见性 / 几何态」正交划分（`WindowState` 不并入 `Maximized`），AI 无需猜测「是否还有隐藏状态」。回调均可空（无副作用时不传），且不走异常捕获（与主线程事件回调一致）。
- **图标语义名**：`IconRegistry` 的键是 ASCII `snake_case`、表达**含义而非位置或尺寸**（`settings` / `close` / `chevron_right`，而非 `icon_1` / `left_24px` / `red_star`）。语义名由应用注册、库不预置条目；引用未注册名字在运行期返回 `icon-name-not-registered` 结构化错误（message 回带已注册名候选），库侧**不做**静默占位或字符串模糊匹配纠偏。
- **资产逻辑路径**：`asset::AssetPath` 只用 ASCII 小写 `[a-z0-9._-]` 与 `/` 分隔，无绝对路径 / 盘符 / 反斜杠 / `.` / `..` / 空段 / 首尾 `/`；表达**含义与用途而非物理位置或尺寸**（`images/logo.png`、`fonts/ui/regular.ttf`）；变体段（`@2x`、`dark`、locale、平台）保留在文件名尾部由扫描器剥离为变体轴，不并入逻辑路径，也不手写重复变体目录。

---

## 3 文档与示例

- **示例即文档**：每个 widget 提供最小可编译示例，集中在 `examples/demos/`（`demo_<组件>.cpp`，1:1）与 [`GUIDELINE.md`](GUIDELINE.md)。
- **API 描述可机读**：`gen_api_tools` 输出 `aurora_api.json`，含类型 / 属性键 / 枚举，供 LSP 与文档生成器消费。
- **零平台魔法**：示例不依赖特定平台 GUI 事件循环；`HeadlessSurface` 可离线渲染 PNG，便于测试与 AI 复现。
- **源—示例—测试 1:1 映射**：每个公共源文件（widget / 子系统头）原则上对应一个 `demo_*.cpp`（`examples/demos/`）与一个 `utest_*.cpp`（`tests/unit/`）。允许少量「复杂场景」demo / test（跨控件集成、端到端流程）作为例外，但须明确标注其跨源性质（跨控件集成用例放 `tests/integration/`，以 `itest_` 前缀命名）。所有 demo 收敛到 `examples/demos/`（CMake 仅 GLOB 该目录，新增组件 demo 放到此处即自动纳入构建，无需改 CMake）。测试头部「目标单元」与单元头之间的严格 1:1 声明约束由 §3.2 `TEST-R3` 界定。
- **文件夹区分**：demo 与 test 以目录区分——示例在 `examples/`，测试在 `tests/`（单元 `tests/unit/`、集成 `tests/integration/`、真实后端端到端 `tests/e2e/`）；二者不混放。
- **test 文件前缀**：测试文件统一以 `utest`（单元）/ `itest`（集成）/ `etest`（真实后端端到端）为前缀（`utest_xxx.cpp` / `itest_xxx.cpp` / `etest_xxx.cpp`），与示例的 `demo` 前缀风格一致；每个测试 TU 的用例包裹在 `namespace aurora::test_cases::utest_<名>`（集成用例为 `itest_<名>`，端到端用例为 `etest_<名>`）内。聚合多个不相关控件的「catch-all」测试文件视为反模式，应拆为各 `utest_<控件>.cpp`（正式编号见 §3.2 `TEST-R10`）。
- **`itest_` 与 `etest_` 的归属判据**：需要真实 OS 窗口 + 真实上屏链路（真实建窗 / 帧推进 / 像素读回）的用例放 `tests/e2e/`（`etest_`，`AURORA_BUILD_TESTS=ALL` 时纳入）；其余跨控件 / 子系统集成——含经离屏后端（`HeadlessSurface`、`WgpuRhi` 离屏模式）验证渲染的——一律放 `tests/integration/`（`itest_`）。判据是**是否依赖真实窗口系统**，不是「测试是否重要」。
- **E2E 场景纪律**：被 E2E 引用的组件 UI 在 `examples/demos/scenes/` 下建 header-only 场景头，与 `demo_<组件>.cpp` **同源**（单一来源），**禁止**在测试里复制 demo 布局代码（复制品会随 demo 演进静默漂移）；进入 golden 用例集的场景须满足确定性渲染契约：不依赖墙钟时间、不依赖随机数（或固定种子）、动画在捕获前推进到静止态（契约细节见 [`specification/08-tooling.md` §8.2](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh)）。

### 3.1 注册式测试 runner

`tests/framework/*.cpp`（框架）+ `tests/unit/*.cpp` 与 `tests/integration/*.cpp`（用例）全部链入**单一可执行** `aurora_test_runner`
（由 `cmake/AuroraTests.cmake` 配置），`main()` 由 `tests/framework/test_main.cpp` 唯一提供，**测试文件禁止自定义 `main()`**；
框架入口头 `tests/framework/aurora_test.h` 为仓库私有设施（不进 `include/`、不进 `aurora_api.json`）。

- 用例经 `AURORA_TEST_CASE(<Case>)` 宏静态自注册，全名 `<文件 stem>.<Case>`。**套件名由 `__FILE__` 推导、恒等于测试文件 stem、不可自定义**
  （保证 CTest 的 `--run=<stem>` 能筛中该文件下全部用例；自定义套件会导致用例被静默跳过，见 §3.2 `TEST-R8`）。同一文件可注册多个用例。
- 注册在静态初始化期完成，故注册路径**不得做任何动态分配**：套件名与用例名为指向字面量的 `std::string_view`，
  注册表以侵入式链表串接（见 `tests/framework/test_types.h`）。新增设施若破坏该约束，会触发 `bugprone-throwing-static-initialization`。
- 断言一律走 `tests/framework/aurora_test.h` 的 `AURORA_TEST_CHECK*`（非致命，记录后继续）/ `AURORA_TEST_REQUIRE*`
  （致命，抛 `aurora::testing::CaseAbort` 终止本用例）家族，失败计数汇入框架上下文，由 runner 统一决定退出码；
  **不得自造 `g_test_failures` / `return 0/1` 式退出码**。每个谓词两族齐备，形态为 `CHECK_<谓词>` / `REQUIRE_<谓词>`：

  | 谓词 | 覆盖 |
  |:---|:---|
  | （裸宏） | 布尔表达式；`_MSG(expr, 说明)` 供无法用谓词表达的复杂判定 |
  | `TRUE` / `FALSE` | 布尔值，失败时打印 `Actual` / `Expected` |
  | `EQ` / `NE` / `LT` / `LE` / `GT` / `GE` | 关系比较；两侧各只求值一次；容器 / `std::optional` 等可直接用 `EQ` |
  | `NEAR(a, b, eps)` | 浮点近似（对称差 `|a-b| <= eps`），失败时打印差值与容差 |
  | `STREQ` / `STRNE` / `STRCASEEQ` / `STRCASENE` | **按内容**比较字符串（C 数组、`const char*`、`std::string`、`std::string_view` 可混用），避免指针相等误判 |
  | `THROW(stmt, 异常类型)` / `NO_THROW(stmt)` / `ANY_THROW(stmt)` | 异常判定 |
  | `NULL` / `NOT_NULL` | 指针空判定 |
  | `FAIL(说明)` / `FAIL_FATAL(说明)` | 无条件记账 |

- 失败信息必须带上**实际值**：框架按类型渲染（bool / 字符 / 整数 / 浮点 / 枚举 / 字符串 / 指针 / `optional` 形 /
  pair-tuple / 容器 / 字节序列），无可用渲染路径时输出 `<unprintable 类型名>` 与表达式原文。枚举值名走工具链单一来源
  `tools/include/known_enums.h`（稀疏枚举退回底层数值，避免张冠李戴）。需要更友好输出时，测试侧显式特化
  `aurora::testing::ValuePrinter<T>` 即接管该类型，**不要**在断言里手写 `<<` 拼接。
- 嵌套上下文用 `AURORA_TEST_TRACE(说明)`（RAII，随作用域自动出栈），本作用域内的失败自动附带追踪栈，
  替代「为定位一处失败而临时加打印」。

  **组织设施**（与 GoogleTest 能力对齐，名字按本仓库命名规范调整）：

  | 写法 | 用途 | 约定 |
  |:---|:---|:---|
  | `AURORA_TEST_F(<Fixture>, <Case>)` | 有生命周期状态的用例 | fixture 派生自 `aurora::testing::Fixture`，覆写 protected 的 `SetUp` / `TearDown`；用例体是生成类的成员函数，可直接访问 fixture 的 protected 成员；**每个用例重建实例**，状态不跨用例泄漏 |
  | `AURORA_TEST_P(<Fixture>, <Case>)` + `AURORA_INSTANTIATE_TEST_SUITE_P(<prefix>, <Fixture>, values_of(...))` | 值参数化 | fixture 派生自 `TestWithParam<V>`，体内 `param()` 取值；`_GEN` 变体带名字生成器；取值表用 `values_of(...)` / `values_in(container)`，**不写裸花括号**（生成器为每个取值提供报告用取值名）；`INSTANTIATE` 须写在同文件的 `TEST_P` 之后 |
  | `AURORA_TYPED_TEST_SUITE(<Fixture>, <Types...>)` + `AURORA_TYPED_TEST(<Fixture>, <Case>)` | 类型参数化 | `<Fixture>` 是「以单个类型为模板参数、派生自 `Fixture`」的类模板；体内以 `TestType` 引用当前类型，**访问 fixture 成员须写 `this->member_`**（依赖基不做普通查找） |
  | `AURORA_TEST_CHECK_THAT(value, matcher)` | 匹配器断言 | 工厂在 `aurora::testing::matchers::`（`eq` / `ne` / `lt` / `le` / `gt` / `ge` / `str_eq` / `str_ne` / `str_case_eq` / `contains` / `has_substr` / `starts_with` / `ends_with` / `size_is` / `is_empty` / `each` / `all_of` / `any_of` / `negated`），可嵌套；别名 `namespace m = aurora::testing::matchers;` 引入，不用 using-directive |

  - 参数化用例名形如 `<文件 stem>.<prefix>/<Fixture>_<Case>/<取值名或序号>`（类型参数化为 `<文件 stem>.<Case>/<类型短名>`）；
    **套件名仍是文件 stem**，CTest 的 `--run=<stem>` 与 `TEST-R8` 不受影响。
  - fixture 类名一律 **PascalCase**（`readability-identifier-naming.ClassCase`）；`SetUp` / `TearDown` 与共享状态放 `protected:`
    区，该区用 `// NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes)` … `NOLINTEND` 成对豁免
    （保护成员被派生用例使用是刻意设计，与库侧同类豁免同口径）。
  - 参数化用例的**数量与名字**由取值表决定，无法在静态初始化期注册（需动态分配）。框架因此把展开推迟到 runner 起手的
    `TestRegistry::finalize()`（钩子只在静态期挂链，不分配）；`--list` / `--run` / `--filter` 看到的即展开后的全集，
    写守护脚本或读注册表时**必须先 finalize**。
- **实参里的逗号**：断言宏（`CHECK` / `REQUIRE` 两族全部谓词）与 `AURORA_INSTANTIATE_TEST_SUITE_P` 均为
  **变参宏**（尾参 `...`），实参含裸逗号——如 `AURORA_TEST_CHECK_EQ(std::vector<int>{1, 2}, other)` 的
  花括号初始化列表——不会被预处理器切裂成多余宏参数，可直接内联。风格上仍建议较长或复用的实参先提为
  命名变量，保持断言行一眼可读。
- 后端 / 平台专属用例在 feature 宏未开启的 `#else` 分支以 `AURORA_TEST_SKIP(原因)` 注册 skip 桩（计入 Skipped，不算失败、不伪造通过）。
  ⚠️ `#if / #else` 写在**用例体内**，`AURORA_TEST_CASE(<名>)` 的声明本身必须无条件可见——`registry_integrity`
  拿「静态扫源码得到的用例名字面量」与 `runner --list` 逐条比对，被预处理摘掉的声明在另一种构建里必然单边
  失踪（要么「源码有、注册无」红灯，要么整类用例在某平台静默不跑）。需要整文件不参与某平台编译时，把
  include 与辅助函数包进 `#ifndef`，用例声明照旧留在外面、体内只 `AURORA_TEST_SKIP`（见 `tests/unit/utest_x11_surface.cpp`）。
- **平台能力守卫**：用例依赖的平台能力缺失时，在用例体首行写 `AURORA_TEST_REQUIRE_THREADS()` /
  `AURORA_TEST_REQUIRE_SUBPROCESS()`（能力具备时展开为 `static_cast<void>(0)`，缺失时即 `AURORA_TEST_SKIP`）。
  目前唯一触发场景是 Emscripten：未开 `-pthread` 时无 `std::thread`（`-pthread` 会让产物要求
  SharedArrayBuffer + COOP/COEP，属产品级取舍），且运行时没有 fork/exec。**判据以编译期能力宏为准**
  （`core/platform.h` 的 `AURORA_CAP_THREADS` 与 `AURORA_PLATFORM_WASM`），不用「运行时 try 一下」的方式探测。
- **用例不得依赖进程隔离兜住全局副作用**：CTest 虽按文件分进程，但单进程顺序跑（`aurora_test_runner`
  全量 / `--shuffle`）是同等受支持的跑法。凡操作进程级单例或全局状态，用例结束前须走该子系统的
  **完整关闭/重置路径**——例：关闭字体走 `shutdown_font_discovery()`（先逐个释放 FT_Face 再销毁
  FT_Library），而非裸 `ft_shutdown()`；后者留下野 FT_Face，崩点随执行顺序漂移到任意用例。不要在
  用例注释里写「各用例进程隔离，故不影响其他测试文件」这类免责假设。
- 会让进程异常终止的路径用 `AURORA_TEST_CHECK_DEATH(statement, expectation)`：框架 spawn 子进程**重跑同一用例**，
  只有该站点真正执行 statement（其余站点在子进程里被跳过）。`expectation` 给子串或 `matchers::` 匹配器时校验子进程
  stderr，传 `""` 表示只要求致死（宏为变参，`expectation` 含裸逗号同样安全）。约束：**死亡断言必须在用例内**（要靠用例身份重跑子进程）；语句里的副作用会因重跑
  发生一次，故只放无前置依赖的语句；嵌套死亡测试在子进程中被禁用。
- 诊断开关（见 [`BUILD_OPTIONS.md` §7.1](BUILD_OPTIONS.md#71-aurora_test_runner-cli)）：`--report=<path>` 出 JUnit XML / JSON；`--shuffle[=<seed>]` 暴露顺序依赖；
  `--repeat=<n>` 暴露状态泄漏；`--timeout=<ms>` 由看门狗兜住死循环——超时前已完成的用例仍写进报告。
  排查偶发失败时优先 `--shuffle` + `--repeat`，而不是给用例加打印。
- 新增文件漏写注册宏不会报链接错误；参数化用例漏写 `INSTANTIATE` 会静默不运行——两者都由 CTest 的 `registry_integrity`
  守护（`tools/check/check_test_registry.py` 做**用例级**比对：`runner --list` 输出 vs 测试源中的用例宏，见 §3.2 `TEST-R6`）。
  CTest 粒度：每条 = `--run=<stem>`（文件级进程隔离）。
- 退出码协议：`0` 全通过（Skipped 不计失败）、`1` 有失败、`2` CLI 错误 / 筛选为空 / 报告写不出、
  `3` 超时（看门狗触发，部分结果仍落报告）。CI 须把 `3` 与 `1` 分开归类——文件级粒度下超时会让该文件剩余用例不执行。
- **命名可见性**：测试 TU **禁止 using-directive**（`using namespace aurora;` / `using namespace au;` 等）。需要裸名时按优先级用：using 声明（`using aurora::Color;`、`using aurora::preferences::Preferences;`）、命名空间别名（`namespace ar = aurora::render;`）、或显式限定（`au::Rect`）。用户字面量按实际用到的后缀逐个声明（`using aurora::literals::operator""_dp;`、`using std::chrono_literals::operator""ms;`）。
  using 声明 / 别名须放在**使用点之前**的作用域内（分段式测试文件里，各 `namespace sec_xxx { ... }` 段各自引入自己用到的名字），不要图省事放到文件顶部。
  **禁止**为 using-directive 追加 `NOLINT(google-build-using-namespace)` 之类的抑制：改用声明即可根治，抑制只会掩盖真实告警，且在检查不触发的位置（如函数体内的 using）会形成无效的 NOLINT 噪声。

### 3.2 单元测试目标单元约定

每个 `utest_*.cpp` 头部须有三行块（`/// 测试类型:` / `/// 目标单元:` / `/// 测试说明:`），`目标单元` 指向**具体模块头**，且满足 **1:1**：一个测试文件只声明一个目标单元，一个单元头至多被一个 `tests/unit/` 测试声明。

规则编号统一为 **`TEST-R1`–`TEST-R10`**（与守门脚本 `tools/check/check_code_doc_sync.py`、`tools/check/check_test_registry.py`、测试审计脚本同口径）：

| 编号 | 规则 | 内容 | 守门 |
| --- | --- | --- | --- |
| `TEST-R1` | 头部三行块完整 | 必含 `/// 测试类型` / `/// 目标单元` / `/// 测试说明`；历史 `// 目标源单元：` 约定不计入标准块、视为违规须归一 | 是 |
| `TEST-R2` | 目标路径有效 | `目标单元`（含头部注释里的路径引用）所声明的路径必须真实存在，防注释路径烂掉 | 是 |
| `TEST-R3` | 一一对应 1:1 | 一测试文件只声明一个目标单元、一单元头至多被一个 `tests/unit/` 测试声明；无法拆到独立单元者（同时覆盖多个互不相关单元、或属跨模块流程验证）归 `tests/integration/`——两目录由同一 target GLOB、注册名取文件 stem，迁移不改构建与运行行为 | 否（评审 + 审计） |
| `TEST-R4` | 禁止指向聚合头 | 目标单元不得为 `aurora.h` / `aurora_fwd.h` / `aurora_pch.h`；也不得在头部注释以「域/文件名.h」或「src/aurora/域/文件名.cpp」路径形式再声明其他单元——注释路径引用同样计入；注释提及被测类型时写类型名（如 `TextSpan`）不写头路径 | 是 |
| `TEST-R5` | 公共头覆盖 | 每个公共单元头须被某测试显式声明为目标单元，或在该测试中直接 `#include`、其符号在 `tests/` 全树被引用 | 是 |
| `TEST-R6` | 注册完整性 | `runner --list` 输出的**用例级**集合必须与测试源中注册的用例集合一致；含「`TEST_P` 漏 `INSTANTIATE` → 用例静默不运行」检测 | 是（CTest `registry_integrity`，由 `tools/check/check_test_registry.py` 承担） |
| `TEST-R7` | 并行安全 | 测试体系禁止新增 `RUN_SERIAL`（CMake 编排与测试源一并扫描）；并行模型为 CTest 进程隔离 + 框架用例边界资源虚拟化，申请串行须登记脚本内 `TEST_R7_WHITELIST` 并注明根因 | 是 |
| `TEST-R8` | 命名纪律 | 目录定类型 + 前缀强制——`tests/unit/` 一律 `utest_`、`tests/integration/` 一律 `itest_`、`tests/e2e/` 一律 `etest_`；`tests/` 下的子目录须落在已知类型目录（`unit` / `integration` / `e2e`）或设施目录（`framework` / `support` / `fixtures` / `golden` / `fuzz`）白名单内，测试 TU 不得游离在外；**Suite 强制等于文件 stem、不可自定义**（`__FILE__` 推导，自定义套件宏禁止） | 是 |
| `TEST-R9` | 禁止 using-directive | 测试代码禁止 `using namespace`（函数体内亦然）；using 声明 / 命名空间别名须置于使用点之前的作用域内 | 是（脚本） |
| `TEST-R10` | 禁止 catch-all（跨域） | 单个测试跨 ≥3 个模块域视为 catch-all；因被测主模块自身依赖面广（如测 `Widget` 必带 layout/render/event/navigation）的跨域**不视为违规、不强行拆分**，基线 **20**、只看增量，趋势由守门脚本输出、不在本文档硬编码以免随重构漂移 | 否（趋势指标） |

其中 `TEST-R1` / `TEST-R2` / `TEST-R4` / `TEST-R5` / `TEST-R7` / `TEST-R8` / `TEST-R9` 由 `tools/check/check_code_doc_sync.py` 在 CTest 的 `code_doc_sync` 用例守门（只做确定性判定、存量豁免走白名单、只拦增量）；`TEST-R6` 由 `tools/check/check_test_registry.py` 在 CTest 的 `registry_integrity` 用例守门；`TEST-R3` 靠评审与审计，`TEST-R10` 只作趋势指标，均不纳入守门。

> `tests/fuzz/` 登记为设施目录（第五项）：其中的模糊测试目标不是 CTest 用例，故不受 `TEST-R1` 三行块与类型目录前缀约束；`TEST-R7`（禁 `RUN_SERIAL`）、`TEST-R9`（禁 `using namespace`）、临时文件与字符串字面量门禁仍照常适用。有效性自证目标故意含内存与未定义行为缺陷，只在 Clang 独立构建里编译，不得链进产品库或常规测试 runner。

> 命名消歧：文档交叉引用门禁 `tools/check/check_codespec_xref.py` 另有一套 `R1`–`R5`（链接可达 / 章节号格式 / 反引号路径 / 特性表落点），与本文 `TEST-RN` 无关，勿混用。

> 性能验收另守三条纪律（不新增 `TEST-RN` 编号，由评审与注入变异自证承担）：判据必须有独立基准，并且**真注入一次变异看它转不转红**——判据全绿不是证据；零开销与生命周期类判据只能钉可确定性区分的量（底层钩子注册数、堆分配次数、时钟读取次数、产物字节数），不得用「多读几次」或单独的墙钟中位数差证明修好；时间类读数的回归判定须有同机交错对照、足量重复、噪声预算与并行指标族的多重比较校正，禁止用单次绝对值或本机多次取最小值代替统计判定。

### 3.3 覆盖率工作流

行覆盖率以 GCC `--coverage` 构建（CMake 开关 `AURORA_ENABLE_COVERAGE=ON`）并跑完 CTest 后，用 `tools/coverage/coverage_report.sh`（Linux / macOS）或 `tools/coverage/coverage_report.ps1`（Windows）聚合为终端摘要 + `<build_dir>/coverage.csv`，此为唯一口径。

- 逐源文件阈值 **90%**；低于阈值的文件须在其宿主测试文件头部以「覆盖率说明」注明现状与归类（补测缺口 / 平台门控豁免 / 数据头噪声），不得静默留白。
- 平台门控后端（Win32 / macOS / WASM / D3D11 等）在非对应平台天然 0 覆盖；纯数据 / 生成头（如 `render/bitmap_font.h`、`core/error_codes.gen.h`）的 constexpr 初始化无运行时计数。二者均按豁免处理。
- 公共 API ↔ 测试函数的映射经审计落在各 `utest_*.cpp` 文件头部注释块中；内部命名空间（`aurora::internal` / `detail`）不属于对外承诺面，不入映射。

---

### 3.4 测试临时文件规范

所有测试产生的临时文件**一律**经框架隔离机制走 `aurora::testing::isolation::temp_dir()`（即运行路径下的 `test_temp/<case>/`），**禁止**自行调用 `std::filesystem::temp_directory_path()`、裸写 `"/tmp"`，或往当前工作目录 / 仓库根写文件：

- 用例边界由 `tests/framework/isolation.cpp` 统一接管 `TMPDIR/TMP/TEMP`，基目录定为 `fs::current_path()/test_temp`；每用例一个唯一子目录，用例结束自动清理，会话结束 `test_temp/` 清空（显式给定路径如 `--report` 产物除外）。
- 取临时文件时，用 `temp_dir()` 拼路径——如 `std::filesystem::path{aurora::testing::isolation::temp_dir()} / "foo.png"`，不要手写系统临时目录。
- 确有特殊原因须绕过的（框架自检在用例隔离前运行、`current_path()` 断言产品默认输出目录、模拟拖入的假路径字符串等），必须在调用点上方紧邻注释写明 `TEST_TEMP_EXEMPT: <原因>`，由守门脚本 `tools/check/check_test_temp_hygiene.py` 放行。
- 守护：`check_test_temp_hygiene`（CTest 用例）扫描 `tests/` 内 `temp_directory_path` / 裸 `/tmp` / 写 cwd 的未豁免写法，命中即红灯。

### 3.5 golden 基线测试规范

新增或改动像素 / 逻辑 golden 测试时，**一律走共享设施 `tests/framework/golden.h`**（`aurora::testing::golden`），**禁止**在测试文件里再抄一份 `golden_dir()` / `env_value|flag|int` / `compare_or_update*`：

- 该文件提供 `dir()`、`env_value` / `env_flag` / `env_int`、`write_temp_png(painter, tag)`、`compare_or_update(name, current_path, root = nullptr)` 与 `compare_or_update_painter(name, painter)`；判据与四个运行时环境变量见 [`specification/03-layout-render.md`](specification/03-layout-render.md#842-golden-测试的共享设施) §8.4.2。
- **尽量传 `root`**（已完成布局的控件树根）：`compare_or_update` 只在失败时才顺带做差异归因，把 `SnapshotDiffReport::to_text()` 附进断言消息 —— 给出差异区域的位置与归因到的控件路径，而不是只有一句「N px, max delta M」。通过路径上零额外开销。
- 历史原因：这三者曾在 7 个测试文件里各抄一份，导致任何 golden 基础设施的改进都要改 7 处。收敛后已全部迁移，新增用例不得再复制。

### 3.6 设备后端在单测里必须显式桩化

单测不得让 `AudioContext` 走默认设备工厂（`create_default_device_backend()`）：默认构造在有声卡的机器上会拉起 WASAPI/ALSA 回调线程，与用例里手工 `render_block` **并发消费同一节点图**，块级时序断言随之漂移——并行 ctest 偶发红灯，单机直跑却次次通过。静默与否不应由 CI 机器有没有声卡决定。

- 凡涉及逐块渲染、时钟推进、起播/延迟块位的断言，一律注入 fail-start 桩令上下文静默：`AudioContext ctx{std::make_unique<aurora::testing::FakeAudioDevice>(rate, channels, /*fail_start=*/true)};`（桩在 `tests/support/fake_audio.h`，`utest_audio.cpp` 的 `SilentRig` 即此形态）。
- 只测拓扑校验 / 非法参数路径的用例同样显式注入，别把「碰巧没声卡」当成通过条件。
- 确需真实设备的验证不进单测：放 `tools/verify/` 真机探针（条件构建、不进 CTest），见 [`BUILD_OPTIONS.md`](BUILD_OPTIONS.md#24-aurora_build_verify_tools真机验收探针) §2.4 的 `aurora_verify_*`。

### 3.7 异步等待与测试替身口径

被测对象在别的线程或别的时钟上时，用例只允许通过 `tests/framework/` 里的两份辅助等待，不得再各自手写轮询圈。这条与 §3.5 golden 基线的收敛同源：同一段设施曾在多个文件里各抄一份，任何改进都要改多处。

- **等一个条件**用 `tests/framework/async_wait.h` 的 `wait_until(subject, pred, budget)`；缺省预算取该头的 `AURORA_WAIT_BUDGET`（单一真值，勿在文件内另立数值）。等待是通知驱动或有界轮询，**禁止忙等**（无条件空转的 `while` 圈）、禁止 `sleep_for` 一把然后直接断言、禁止无界等待。
- **超时必须自报**：`WaitOutcome` 带 `subject` / `elapsed` / `budget` / `polls`，正向判据用 `AURORA_TEST_WAIT_UNTIL(outcome)` 把现场写进红灯文本。辅助本身**不得替调用方判定正反**——凡转发给既有断言点的辅助（`CHECK` / `REQUIRE` / `CHECK_FALSE` 三向都可能），一律返回静默 `bool`，否则「这段时间里不该发生」的负向判据会被反着报成红灯。
- **等的时候谁来泵**用 `tests/framework/net_wait.h`：宿主驱动形态取 `HostDriven` + `pump_once` / `drive_until` / `pump_idle`，引擎驱动形态取 `EngineGuard`（析构把常驻线程、投递接缝与驱动方开关一并交回缺省态，见 §3.1「用例不得依赖进程隔离兜住全局副作用」）。同一枚事件源不得由引擎与宿主同时等待（[`06-app-platform/088-net-core-2.md`](specification/06-app-platform/088-net-core-2.md#884-引擎与常驻-poll-线程auroranetengine--capabilities底座) §8.8.4 的互斥口径）。
- **三类替身各司其职**：`tests/framework/fake_engine.h` 的 `FakeEngine` 只管**时间**（脚本化到期任务），`tests/framework/scripted_peer.h` 的 `ScriptedPeer` 只管**对端字节**，`net_wait.h` 只管**就绪泵**；`FakeEngineScope` 安装替身时钟时同步将 `run_pending` 挂进泵尾巴，否则 `Engine::post` 的立即任务（名字解析、竞速交错）在脚本化时钟下永不推进，红成「超时」而不是「忘了跑」。
- **零出站**：网络用例只连回环，未监听的端口经「绑定即关闭」取得，并对端做回环校验；用例必须在无出站网络的 CI 上跑通。
- **竞态类缺陷不得只钉行为计数**：无锁状态下「恰好恢复一次」「端口仍是旧值」这类行为判据仍可能偶然全绿，绿不是修好的证据。验收须以消毒器落盘报告正文 + 测试退出码的组合为准，并真注入一次变异看它转红；判据形态见 [`specification/08-tooling.md`](specification/08-tooling.md#82-真实后端-e2e-驱动内核toolsincludee2eharnessh) §8.2「线程消毒定点判据」。

## 4 元数据与可观测

- **错误可机读**：`Error::to_json()` 输出结构化错误（`code` / `message` / `code_enum` / `severity` / `domain` / `kind` / `retryable` 及非空的 `where` / `hint`，字符串按 RFC 8259 完整转义），供 AI 解析。
- **快照可比对**：`HeadlessSurface` 输出确定性 PNG，CI 用 golden test 比对（见 `tests/unit/utest_offscreen.cpp` 的 golden 基准段）。
- **降级而非中止**：非法输入 / 缺失类型产出 `Diagnostics` 并降级到安全默认；`from_json` 含不可重建控件（如 `Repeater` / `Canvas`）时返回预期错误而非崩溃。
- **可观测**：`Logger` 双通道（诊断 `AURORA_LOG_*` / 功能 `AURORA_LOG_RAW`）输出，`Diagnostics` 汇总「做了什么降级」。
- **增量编译友好**：头文件尽量只放声明，实现下沉 `src/aurora/*.cpp`；非模板纯逻辑类实现移 `.cpp`，减少 TU 重编。
- **错误定位**：`Error::where()` 默认由构造入口的 `std::source_location` 默认参数记录调用点 `文件名:行号`，配置路径 / 资源定位用 `ErrorOverrides.where` 覆盖；诊断日志的 `文件:行` 由 `AURORA_LOG_*` 自动附加；`AURORA_CHECK` / `AURORA_ASSERT` 输出 FATAL 上下文后 abort（前者常开，后者仅 debug）。

### 4.1 统一日志与输出纪律

**禁止直接使用 `std::cout` / `std::cerr` / `printf` / `fprintf` / `puts` 等标准输出。**

| 通道 | 宏 | 去向 | 特征 |
|:---|:---|:---|:---|
| 诊断 | `AURORA_LOG_{TRACE,DEBUG,INFO,WARN,ERROR,FATAL}(category, ...)` | stderr | 带 `[时间][级别][module@threadId filename:line] > 消息` 前缀，受级别阈值与启用开关控制 |
| 功能输出 | `AURORA_LOG_RAW(category, ...)` | stdout | 无前缀、不受阈值 / 开关限制、始终输出，且 `fflush` 保证即时送达 |

功能输出通道用于 CLI 的 JSON 结果与 usage 文本、benchmark 表格、LSP / MCP 等基于 stdio 的线协议帧等「程序产品」输出。

基准类工具另有**落盘纪律**：每次运行必须额外写一份带契约版本、运行元数据、读数段与可信度结论的结构化结果文件（契约在 `tools/include/bench_result.h`），原标准输出表格逐项保持不变，既有解析方继续可用。采样不可信、后端不可用或场景跳过时仍须落盘带原因码的结果并判数据缺失，禁止静默不写，也禁止写成看似可用的读数；默认落在 `bench-results/`，由 `AURORA_BENCH_RESULT_DIR` 改向。落盘只产本库结构化数据与 Chrome Trace 兼容时间线，不接外部遥测或网络上报。

遗留 `printf` 风格诊断用 `AURORA_TEST_PRINTF` / `AURORA_TEST_PRINTF_ERR` 桥接宏（先 `snprintf` 入**内存缓冲**再经 `Logger` 输出，非标准输出）。

两通道均可通过 `set_sink` / `set_raw_sink` 重定向到文件或测试捕获。契约见 [`specification/08-tooling.md`](specification/08-tooling.md#9-日志通道) §9。

**凭据一律折叠，四个导出面同口径**：头部、URL（含 userinfo 与令牌查询参数）、消息体与控件属性中的凭据，不得以原值进入任何导出文本——日志行、错误 `detail`、Inspector JSON、活动快照一视同仁。库侧只对自己知情的那半分级（`net::FieldClass`）：`Secret` 恒折叠、宿主无权放行；`Sensitive` 默认折叠、按 `(net::ExportSurface + 键)` 显式放行；`Public` 原样但宿主可再收窄；消息体恒不导出（不折叠，直接不出现）。新增任何 detail 或导出字段必须经 `net::present_field` / `net::present_url`，不得手拼；宿主策略拿不到 `Secret` 原值，故「原样返回」的调试桩也放大不了。分级名单、折叠形态与两段式策略见 [`06-app-platform/088-net-observe-2.md`](specification/06-app-platform/088-net-observe-2.md#8838-凭据分级脱敏与进程级-exportpolicyexportsurface--fieldclass--两段式呈现) §8.8.38。

**库上跑的宿主回调只许快、不许炸、不许回头咬库**：凡由库在同一调用栈上同步派发的宿主回调（HTTP 交换钩子的两问是当前的例子），契约一律是同一条——**不得阻塞、不得做 I/O、不得抛异常穿越回调、不得持有发起它的那个对象**（引用环让资源永不释放），并自行保证并发安全（不同交换可并发问同一枚实现）。非主线程的回调里不得直接触碰 UI。库侧的两条配套纪律：WARN 与错误 detail 只带序号 / 腿 / 标识这类可公开事实，不带 URL、头值与异常 `what()`（与上一条同源）；回调抛出的异常就地捕获、按该回调的定位决定失败或降级，绝不带出库边界（与协程出口「以 `Result` 表达成败、不抛」同一条纪律）。完整契约与落点见 [`06-app-platform/088-net-observe-3.md`](specification/06-app-platform/088-net-observe-3.md#8840-交换钩子客户端级登记链与-send-上的短路交付exchangehook--exchangerequestview--exchangeleg--exchangehookregistration) §8.8.40。

---

## 5 契约与表达

- **显式标注**：纯函数 / 非纯、线程安全、是否可重建，用文档注释显式标注；`serialization` 重建约束在 `include/aurora/widget/serialization.h` 注明。
- **标注格式**：`@note Thread: ...`、`@note Side-effects: ...`、`@note Rebuildable: ...`。全部公共头文件均须带统一契约标注。

**同步流程（强制执行）**：

- 新增公共类 / 结构体时，**必须**在类级别 Doxygen 注释中添加契约标注：
  - `@note Thread: main-thread only` / `thread-safe` / `thread-safe with mutex` / `thread-safe with rwlock`——四者为**规范基值**。具体标注可在基值后追加括号限定（如 `thread-safe (pure value type)` / `thread-safe (pure function)`）；流水线 / 生产者-消费者类对象（如 `media/audio.h`、`render/rhi`）则以一句短自由文本说明各线程角色（如「采集线程 push；渲染线程拉取」），不要求退化为四个基值之一。
  - `@note Side-effects: pure` / `none` / `paints` / `mutates layout`
  - `@note Rebuildable: yes, via from_json` / `no`
- 修改现有类的线程安全语义、副作用行为或序列化支持时，**必须**同步更新对应标注。
- Code Review 中应将契约标注一致性作为审查项。
- 读写锁（`std::shared_mutex`）仅用于读多写少场景（如缓存表），**禁止在控件 / Props 等主线程对象中使用**；使用 `shared_mutex` 的类必须标注 `@note Thread: thread-safe with rwlock` 并说明为何选择 rwlock 而非普通 mutex。

### 5.1 特殊成员函数豁免

多态基类定义了虚析构后，原则上应删除（或 `= default` 定义）全部拷贝 / 移动特殊成员函数。仅当现有 API **刻意依赖**隐式拷贝 / 移动时（如 `State<T>` / `ReadOnlyState<T>` 依赖隐式拷贝共享来源、控件按值持有句柄并依赖移动语义、`Provider<T>` 依赖隐式移动传递注入值），才允许用 `// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions)` 抑制，且必须用紧邻注释写明依赖原因。

不得默默无视告警，也不得为消除告警而删除仍被使用的拷贝 / 移动（先全量构建验证再决定）。

### 5.2 NOLINT 抑制规则

凡用 `NOLINT` / `NOLINTNEXTLINE` 抑制 Clang-Tidy 告警，必须：

1. 写明具体检查名（禁止裸 `NOLINT` 的新增使用）；
2. 紧邻注释说明「为何不能按建议修复」。

豁免只在**物理行**上生效，而 `.clang-format`（`ColumnLimit: 120`）会折行，于是两类写法会让抑制**静默失效**（所点名的 check 处于关闭态时，clang-tidy 不给任何提示；一旦开启，告警直接漏出）：

1. **理由写在指令同一行**（本仓的主要成因）：`// NOLINTNEXTLINE(check) 一长段理由……` 超过 120 列时，clang-format 把折下来的后半段排成指令的**下一物理行**，而 `NOLINTNEXTLINE` 只管紧邻的那一行——它罩住的是注释，代码行无人豁免。理由一律整段写在指令**之前**。
2. **被豁免的语句本身排成多行**：告警落在第 2、3 行时同样落空。凡可能被折行的语句一律改用 `NOLINTBEGIN(...)` / `NOLINTEND(...)` 成对覆盖整段，`NOLINTNEXTLINE` 只留给确定单行的语句（本条早期实测两处：环形 PCM 的 `pro-bounds-pointer-arithmetic`、COM 出参的 `pro-type-reinterpret-cast`）。
3. **检查清单写成多物理行**（比前两条更危险的一类）：`NOLINTBEGIN(a, b,` 折到下一行 `c)` 时，clang-tidy 22 只解析指令所在物理行的括号，跨行括号被读成**空列表**，而空列表的语义是「豁免一切」——整段区间内**所有**检查一律不报。`NOLINTEND(` 与代码行尾的 `NOLINT(` 同形同因。前两条是豁免落空、告警漏出（门禁看得见），这一条是超额豁免、把真实存量一并吞掉（只有把名单改对后复跑才暴露）。名单必须**单行写完**；超过 120 列时按下列顺序收敛：① 删掉 `.clang-tidy` 里本已关闭的检查名；② 改用通配压缩（`*-pro-bounds-*` 一类——通配是**按名匹配**，实测不会退化成豁免一切，且不匹配的通配也不会误豁免）；③ 把理由整段移到指令之前，只留名单。区间名单一律写成「删掉该区间后 clang-tidy 实测报出的检查集」，不得顺手抄大桶。

⚠️ 同族还有一条硬失败：**`NOLINT` 令牌只能出现在真指令里**——注释文本里出现的 `NOLINTBEGIN(` / `NOLINTEND(` 字样同样被解析成指令，未配对的 `NOLINTBEGIN` 不是告警而是 `clang-tidy-nolint` **硬错误**，直接中断该翻译单元的整轮分析（表现为「该 TU 零告警」的假干净）；裸令牌（不带括号列表）则会对下一物理行形成一次全量豁免。指代他处的既有豁免时写「紧邻式豁免」/「区间式豁免」，勿抄令牌。

**上游词汇绑定型豁免**（`readability-identifier-naming` 唯一该走豁免而非改名的子类）：当标识符名**逐字取自上游 C API**、且该名字本身就是「读到这里就去查上游文档」的检索锚点，改名即切断可追溯性时，才允许豁免。写法为**区间式**（`NOLINTBEGIN(check)` … `NOLINTEND(check)` 成对覆盖整段）。历史实例是 `inspector_server.cpp` 顶部的 Winsock→POSIX 兼容垫片（`INVALID_SOCKET` / `SOCKET_ERROR` / `SD_BOTH` / `WSAStartup` / `WSACleanup` / `WSAGetLastError` / `MAKEWORD` 七个名字与 Windows 腿逐字同名）——该垫片已随统一 socket 层（`aurora::net`，见 []()）删除，**本仓当前零实例**；此规则作为判据保留，供后续真出现词汇绑定场景时套用。三条纪律：① 点名判据是「词汇绑定」而非「是外部符号」——**仅表达本仓命名约定偏离的**（如 libdbus / X11 的简写常量、缺前缀的 `wl_listener` 对象）一律改名到位，不放宽到命名检查的 `CheckOptions`；② 理由整段写在 `NOLINTBEGIN` **之前**（受上面第 1 类折行失效的同一约束）；③ 名单与 `NOLINTEND` 同行闭合（受上面第 3 类约束）。机理与逐条清单见 []()。

以上四类排版由 CTest 门禁 `check_nolint_layout`（`tools/check/check_nolint_layout.py`）常驻把关——脚本内把违规标为 **规则 1**（上方第 1、2 条：指令与代码之间插入任何行）、**规则 2**（⚠️ 段：散文抄令牌）、**规则 3**（上方第 3 条：清单跨行）。它只看注释行的排布与括号是否在本行闭合，补的正是 clang-tidy 看不见的那一段。实测第 1 类在本仓一次成型 **234 处、涉及 98 个文件**，其中 194 处恰好落在真实告警行上，已全部改写为「理由前置 + 指令紧贴代码」（只动注释行，代码行零改动）。第 3 类实测成型 **4 段大区间**（`painter.cpp`、`painter_simd.inl`、`win32_ua.cpp`、`system_tray.cpp`，合计覆盖约 5 000 行），把名单改对后复跑浮出 **795 条从未被报告的告警**：其中 363 条直接改码消除（补括号 130 + 字面量后缀改大写 233，与全仓其余代码同口径），余下才按实测集合收进区间名单。理由注释的位置约束另见 §8.5 末尾与 [`BUILD_OPTIONS.md` §4.7](BUILD_OPTIONS.md#47-aurora_enable_clang_format)。

判因纪律：告警**跨标准库 / 跨目标三元组**出现差异时，先按真实差异处理，不得为凑门禁口径而放宽配置。已实测的四类真实差异——libc++ 的 `basic_string_view(const char *)` 构造非 `noexcept`（静态初始化期即触发 `bugprone-throwing-static-initialization`，框架侧以 `literal_view` 免掉该构造）、wasm32 的 `long` 为 32 位（`long long` → `difference_type` 是真·窄化）、Emscripten libc++ 的 `std::span` 无 `.at()`、`bugprone-dynamic-static-initializers` **只在浏览器口径命中**（该检查的判据是「初始化能否常量完成」，结论随标准库的 `constexpr` 覆盖面而变：`include/` 下同一批函数内 `static` 在 native 遍 0 条、`--emscripten` 遍 16 条。A/B 复验取单一 TU `tests/unit/utest_image_cache.cpp`、同一份 `.clang-tidy`，分别喂 native 与浏览器两份编译库，前者静默、后者报 `render/image_cache.h:27`）。第四条按逐点豁免处置：函数内 `static` 本就靠惰性构造规避跨 TU 初始化顺序，正是该检查担心面的反面。

「**仅浏览器口径命中**」是一个可复用的族名，不止上面一条：同检查、同头文件，native 遍 0 条而 `--emscripten` 遍命中的还有 `bugprone-unchecked-optional-access`（`state/coroutine.h` 的 `*optional` 解引用——libc++ `std::optional` 的内部形态不同，检查的数据流结论随之不同）、`readability-redundant-smartptr-get`（`State` 的值读取口被误读成 `shared_ptr::get()`）、`bugprone-exception-escape`（`std::function` 假告警面在 libc++ 侧才走通调用图）。凡归入本族者，处置口径统一：**判据本身没变、代码也没错，差异只在两条口径的分析深度**，故逐点豁免并写明「native 遍同一份代码不报」，不改配置、不为凑口径改码。

⚠️ 同族另一条口径陷阱：**命中的预处理分支随编译目标而变**，与豁免粒度的关系更隐蔽。`core/platform.h` 的 `macro-to-enum` 即为一例——Windows 命中 `AURORA_ARCH_X64`、Linux 命中 `AURORA_PLATFORM_UNIX` 首支、浏览器命中 `AURORA_ARCH_WASM`，同一段代码三条口径各报各的分支，故「本机 0 条」不代表 CI 0 条。这类豁免一律用**区间式覆盖整段宏定义**而非逐点写，否则逐点名单会随口径漂移成「此处清干净、彼处又冒出来」。

抑制属于显式契约决策，随代码评审、随文档同步。

### 5.3 状态句柄与响应式属性

状态模型（`State<T>` / `ReadOnlyState<T>` / `computed` / `effect`）的日常契约见 [`specification/02-state.md`](specification/02-state.md#2-能力选型与信号原语) §2–§3；编码层遵守以下约定：

- **按值传、按值捕获**：参数与属性类型直接写 `State<T>` / `ReadOnlyState<T>`，复制即共享来源。不要写 `const State<T>&` 充当只读边界（const 只限制重绑，不撤销写权限），也不要保存 `get()` 的引用或 `[&]` 捕获局部句柄跨作用域使用。
- **值 setter 与来源 setter 分工**：可编辑模型用 `set_value(T)` 写当前格，确需换线时用独立的 `set_value_source(State<T>)`；展示属性用 `set_xxx(ReadOnlyState<T>)` 换源。不要重载 `set_value(State<T>)` 表达两义，也不给展示属性保留隐式写回。
- **换源必须成对退订 / 订阅**：换源入口先退旧来源、保存新句柄、已挂载时订阅新来源并失效布局/绘制缓存；即使新旧读数相等也必须执行。未挂载只保存来源，挂载时订阅，卸载清空，重挂只订当前来源。
- **响应式成员统一采集**：每个 `State` / `ReadOnlyState` 成员都在 `collect_signals(StateSink &out)` 中 `out.push(...)` 登记，新增响应式属性不得漏采；临时构造的常量属性由采集结果保活。内部成员不可从外部绕过 getter / setter 赋值。
- **构造即有效**：来源在构造期就绪；注册、首跑或派生初次求值失败时按已构造成员 RAII 清理，不留下半登记状态（内核侧不变量见 `02-state.md` 附录 A）。
- **测试判据**：属性换源测试须覆盖「新旧来源初值相等」的情形（只测值变化会漏掉换线）；上游变化测试除像素外，还要用绘制 / 重算计数断言未读取该来源的同级不产生工作。

---

## 6 AI 友好性

本库面向 AI 编码助手友好。以下为**编码规则层**的全部评估条目；架构 / 设计理念层条目见 [`ARCHITECTURE.md`](ARCHITECTURE.md#13-ai-first-设计原则) §13。

### 6.1 部分生成容错

当 AI 生成的代码片段（单文件 / 单函数 / 局部片段）单独编译 / 运行时，应「部分生成也能容错」：缺失的前置声明、类型别名、include 不应导致不可理解的错误。库须保证「复制任一 widget 的构造片段即可独立编译」（`Error::hint()` 直接给出缺失件）。

### 6.2 默认参数

高频构造提供默认参数 / 便捷工厂，降低记忆负担。所有 `XxxProps` 结构体字段均须有合理默认值。运行时默认构造与挂载冒烟验证在 `tests/integration/itest_default_construct.cpp`（全部公共控件逐个默认构造并布局一帧）。

**同步流程（强制执行）**：

- 新增控件类时，**必须**提供默认构造器（`Xxx() = default` 或自定义默认构造）。
- 新增 `XxxProps` 聚合类型时，**必须**确保所有字段都有合理默认值。
- 新增公共构造函数时，**必须**评估是否可为高频参数提供默认值。
- 新增控件时，**必须**在 `tests/integration/itest_default_construct.cpp` 的默认构造冒烟用例中登记该控件（默认构造 + 挂入容器布局一帧），确保运行时构造不变量持续被验证。

### 6.3 元编程边界

模板 / 宏等元编程仅用于「无法用普通函数表达」之处（如 `State` / `ReadOnlyState` / `Modifier` 的声明式组合）；禁止为「炫技」引入深层模板，避免 AI 难以展开实例化错误。

**控件样板减负同样遵循此原则**：基类以**非模板虚函数默认实现**消除重复——`Widget::describe()` 默认返回 `{ .name = type_name() }`、`Container::collect_signals()` 默认遍历 `children_` 收集子节点信号，新增控件只需实现 `type_name()`（+ `describe_static()`）。**禁止为减负引入 CRTP / 模板基类**：那会把实现搬进头文件，破坏声明 / 实现分离，并增大 AI 理解单函数所需加载的上下文。

**同步流程（强制执行）**：

- 新增模板 / 概念 / 元编程代码时，**必须**确认属于「无法用普通函数表达」的场景。
- 禁止引入 CRTP、模板基类、深层模板实例化（> 2 层嵌套）。头文件**允许** `#include <mutex>` 并持有 `std::mutex`（及配套 `std::lock_guard`）：`preferences.h` / `app/application.h` / `core/thread_pool.h` / `state/async.h` / `render/image_cache.h` 等多个公共头已这样做，且 `preferences.h` 明确注释其选型——**不**用 `std::shared_mutex` 是因为 MinGW-w64 winpthreads 的 rwlock 在并发写锁竞争下会间歇性返回非零，触发 libstdc++ `__shared_mutex_pthread::lock()` 断言。**避免在头文件中使用 `std::shared_mutex`**（读写锁风险）；确需在头文件暴露 `shared_mutex` 类的场景，须按 §5.1 标注 `@note Thread: thread-safe with rwlock` 并说明选型理由。
- 如确需引入，**必须**在代码注释中说明为何无法用普通函数替代。

### 6.4 二层属性划分（固有属性 + 正交 Modifier）

- **固有属性层**：描述控件**自身**视觉 / 行为身份（如 `Text::text_align`、`Button::corner_radius`、`Slider::active_color`），以 `XxxProps` 的 snake_case 字段暴露，随控件序列化，是 Inspector / `aurora_api.json` 可枚举的一等属性。
- **正交修饰层**：跨切面、可叠加、可随状态句柄变化的通用装饰，挂在每个 `Widget::modifier`，作用于**任意**控件。
- **重叠规则**：优先控件固有属性；`Modifier` 同类项保留用于「给任意控件套一层」的跨切面场景，绘制时 `Modifier` 在外、固有属性在内，可叠加。

**为何保留 `Modifier`（AI 友好）**：装饰能力收敛于**单个 `Modifier` 类型**（约 44 个链式工厂 / 访问器、48 个重载，另有 `Kind` 枚举可枚举），远少于纯包裹控件模型所需的十余个独立 widget 类型（`Padding` / `Container` / `DecoratedBox` / `GestureDetector` / `Align` / `Opacity` / `Transform` / `ClipRRect` / `SizedBox` / `Expanded`…）；扁平 `.modifier` 链比深层 `Container(GestureDetector(Opacity(...)))` 嵌套更不易生成错位；且与现有**扁平** `aurora_api.json` / `diff` / `apply_patch` 序列化模型天然契合。

### 6.5 外观变更只标绘制（不重排）

控件在运行时变更应区分「是否影响布局几何」并调用对应的标脏原语，以配合脏区追踪（默认开启，`Window::present_root` 的 layout / paint 分离）：

- **仅影响外观、不影响几何**的变更（文本选区高亮、颜色 / 主题切换、光标位置、滚动偏移等）**必须**调用 `mark_needs_paint()`（仅置「绘制脏」），让拖选 / 主题切换等帧跳过整树 `layout`。
- **影响布局几何**的变更（尺寸 / 约束 / 子节点增删、结构性 `Modifier` 如 `rotate` / `scale` 重算包围盒）调用 `mark_needs_layout()`（置「布局脏 + 绘制脏」），下一帧 `layout + paint`。
- `Widget::on_dirty` 为 `std::function<void(bool)>`（`true` = 含布局脏），经 `Window::wire_dirty` 递归接线整棵树；子控件的句柄属性（`State` / `ReadOnlyState`）与 `Modifier` 变更经控件采集的订阅自动落到上述两个原语，无需手工标脏。
- **反模式**：外观变更误调 `mark_needs_layout()` 会迫使每帧重排，抵消脏追踪的性能收益。

### 6.6 控件可定制性契约

新增 / 改造交互控件必须遵守四条契约（完整定义见 [`specification/04-widget.md`](specification/04-widget.md#4-控件可定制性契约) §4）：

1. **强调色主题回退**：`active_color` 类属性用 `std::optional<Color>`，未设置时绘制期经 `inherit_theme(ctx).primary` 解析，且未设置不序列化（保留意图）。
2. **状态色统一派生**：hover / pressed 用 `Color::shaded(k)` 乘性调暗，淡色底 / 选区用 `Color::with_alpha(a)`；不手写逐通道乘法。所有交互控件提供 `set_enabled(bool)`：禁用态灰化、吞事件不冒泡、不改值。
3. **绘制分阶段**：`on_paint` 分解为 protected 虚钩子（状态色经 `resolve_*`）；控件成员用 protected 而非 private，使子类可单点覆盖某阶段而无需重写整个 `on_paint`。
4. **常量属性化**：行高 / 盒高 / 字号 / 圆角等尺寸不得硬编码，升级为可序列化属性；`corner_radius < 0` 统一表示「自动」；影响几何的 setter 调 `mark_needs_layout()`，仅外观的调 `mark_needs_paint()`。

### 6.7 平台后端头必须 pimpl 隔离（硬规则）

任何依赖平台 SDK 的 `Surface` / 窗口宿主类，其**公共头不得包含平台重型头**（`<windows.h>`、`<windowsx.h>`、`<GLFW/glfw3.h>`、`<GL/gl.h>`、`<X11/Xlib.h>`、`wayland-client.h`、AppKit 等），一律以 `std::unique_ptr<Impl> pimpl_` 形式把细节收进对应 `.cpp`。

- **动机**：① 头依赖收敛——消费者 TU 不因「某后端被开启」而被拉入数万行平台头；② 宏污染隔离——`<windows.h>` 的 `min` / `max` / `ERROR`、Xlib 的 `None` / `Bool` / `Status` 不再泄漏到用户命名空间；③ 增量编译——改后端实现只重编 1 个 TU。
- **句柄暴露**：确需向外暴露原生句柄时，返回 **`void*`** 而非平台类型（如 `hwnd() -> void*`），调用方在自身已含平台头的 TU 内 `static_cast<HWND>(...)` 还原。此类访问器属「平台逃生舱」，其静态类型不计入 API 稳定性承诺。
- **回调归属**：平台 C 回调（GLFW callback、Win32 `WNDPROC`）声明为 `Impl` 的**静态成员**而非文件级自由函数，以便直接访问私有 `Impl`；用户指针（`glfwSetWindowUserPointer` / `GWLP_USERDATA`）存 `Impl*`。
- **现状**：`Win32Host`、`Win32Surface`、`D3D11Surface`、`GlfwSurface`、`X11Surface`、`WaylandSurface`、`MacOSSurface`、`WasmSurface`、`TuiSurface` 均已合规；新增后端须遵循同一形态。`WasmSurface` 的实现、键表与 `EM_ASM` 热路径已收进实现 TU 的私有 `Impl`，公共头不暴露 Emscripten 头与 JS 交互。
- **机械判据**：`check_pimpl_isolation` 扫描 `include/aurora/window/` 下全部 `*_surface.h` / `*_host.h`，判重型平台头 include（P1）、非注释区原生类型（P2）、内联 SDK 调用（P3）；例外须在脚本 `EXEMPTIONS` 逐文件登记理由，登记失效或扫描集异常一律判红。

### 6.8 SIMD 双实现同步修改（硬规则）

凡引入「标量黄金 + SIMD 快路径」双实现的渲染函数（当前 `gradient_*_scanline_*` / `gradient_*_fill`，位于 `aurora::detail`），两条路径必须保持**逐位一致**，且修改任一实现时**必须同步另一份并跑 `utest_simd_parity` 全量比对**。

- **动机**：① 双实现随时间演化漂移会产生「SIMD 开启 / 关闭给出不同像素」的静默正确性 bug；② parity 测试覆盖不到的边界输入（alpha = 0 / 255、非 8 倍数宽、负坐标、裁剪边界）是漂移高发区。
- **约束**：SIMD 路径须沿用标量浮点运算序列（同序、`-ffp-contract=off` 禁 FMA），整型截断统一用 `cvtt`（`_mm_cvttps_epi32` / `_mm256_cvttps_epi32`），sRGB 转换沿用同一 LUT；禁止为「提速」引入标量未做的近似或重排。
- **验收**：每次改动后 `utest_simd_parity` 必须 0 failure（一票否决）；若某函数无法在保持逐位一致前提下向量化，停下来单独提出，不擅自放宽。实物在 `tests/unit/utest_simd_parity.cpp`，五组三元组逐字节比对且每例以非空缓冲为前提；新写一条「现役门禁」声明时同步 `tools/check/declared_gates.txt`，由 `check_declared_gates` 核对它真的注册在 CTest 里——**声明现役即须真实注册**，示例 / 历史 / 规划名进带理由的豁免表，不进清单。
- **恒开**：SIMD 双实现（标量参考 + SSE2/AVX2 快路径）无开关、恒编入，由运行期 CPUID 分发；双实现均属 `aurora::detail` 内部，不计入 `aurora_api.json`。
- **三实现逐位**：同一内核的标量参考、SSE2 与 AVX2 三份实现必须对同一输入逐字节一致，新增内核同批纳入 `utest_simd_parity`；非 x86 架构时同名用例在体内以 `AURORA_TEST_SKIP` 退让（用例声明不删、`registry_integrity` 不漂移），不得整段注释掉。

### 6.9 错误可机读与局部修复建议

`Error` 提供 `to_json()`，结构含 `code` / `message` / `code_enum` / `severity` / `domain` / `kind` / `retryable` 与非空的 `where` / `hint`；修复建议只有 `hint()` 单一通道（表驱动默认值或调用点覆写），不再有独立的 `suggestion` / `docs`。`Diagnostic` 继承 `Error` 并复用同一字段与序列化。

### 6.10 无障碍 lint

不提供对比度 / 标签缺失 / 焦点可达性等无障碍 lint（用户明确移出范围）。

### 6.11 Schema 强制与工具链

- **Schema 强制**：公共 API 的入参 / 出参有 Schema 校验；`gen_api_tools` 输出 `aurora_api.json` 即机器可读 Schema。
- **代码补全 / LSP**：`aurora_lsp` 消费库 live API（`describe_component` + `known_enums`）并经 `tools/include/lsp_live_schema.h` 同源取 `codegen.h` 的链式名单与写件落点，对 `au::XxxProps().set_<key>(...)` 链式声明式写法做 completion / hover / diagnostics / codeAction；花括号属性块按非法形态报一条 error 并给整块改写。
- **MCP / CLI**：stdio JSON-RPC 2.0 MCP Server（`aurora_mcp`，10 个 tools）+ CLI 工具（`aurora_cli`），消费 `describe()` / `list_all_schemas()` / `validate()` / `render_to_png()` / `to_code()` 等库 API。
- **序列化 diff**：`to_json` / `from_json` / `diff` / `apply_patch` 提供树级 diff，便于 AI 推断「改了什么」。
- **示例文档化**：每个 widget 的最小可编译示例随 API 文档发布（`examples/` + [`GUIDELINE.md`](GUIDELINE.md)）。
- **零平台魔法**：示例不依赖特定平台事件循环；`HeadlessSurface` 可离线渲染 PNG。
- **版本稳定**：次要版本只增不删（见 §7）；破坏性变更进主版本并写迁移指南。
- **Playground / REPL**：不提供在线 Playground / REPL（用户明确移出范围）。

契约细节见 [`specification/08-tooling.md`](specification/08-tooling.md#7-工具链) §7。

### 6.12 组件发现

每个控件实现静态 `describe_static()`（注册表 / 工具链消费的完整 `WidgetDescriptor`，含属性 / 事件 / 子节点策略 / 示例）与必写的 `type_name()`；`describe()` 现由 `Widget` 提供默认实现（无富描述控件可省略 override），仅当需要额外 properties / events / children_policy 时才覆写。

`component_schema()` 消费 `describe()` 输出并增强 `props`（单一属性表，含类型/默认值/枚举等元数据） / `events` / `children_policy` / `examples` 字段；`list_all_schemas()` 批量返回全部已注册组件 schema；`aurora_api.json` 自动包含新字段。

### 6.13 评分方法

以「AI 在有限上下文窗口内能否一次生成可编译、可运行代码」为验收标准，而非仅人类可读。

### 6.14 热路径分配纪律

主帧路径上的函数（绘制原语、布局测量与定位、事件分发、响应式提交）**不得每次调用新建固定临时容器或闭包捕获的堆对象**。可复用的缓冲提升为成员并在 `begin` / 帧入口复位；小规模临时量优先栈上 `std::array` 或定长数组。

- **判据**：同一输入重复调用时，该路径的堆分配次数为 0（或为测试内可断言的确定数量）；做不到时须在**代码注释里写明原因与量级**，不能只在提交信息里提。
- **理由**：这类成本与窗口内容无关，随指针事件频率、控件数量与图层深度线性放大；一次 `std::function` 构造或一次 `std::vector` 新建就是一次堆往返。
- **例外**：首帧与容量增长（`reserve` 不足）、以及淘汰 / 诊断导出这类冷路径不受此约束，但要让**热路径本身**不再分配。改裁剪、渐变这类像素路径时仍受 §6.8 与 [`ARCHITECTURE.md` §10.5](ARCHITECTURE.md#105-硬约束) 的逐位约束。
- **几何快路径的自证**：把逐像素计算改为批量写入 / 提前剔除 / 单调推进前，须有一条同画布的逐位对照用例——一条路径走快路径，另一条走与实现正交的逐像素基准（测试内独立采样或 golden 基线），逐像素差异必须为 0；并至少注入一次**会改变输出**的变异（区间放宽、索引不推进、阈值越过边界），确认该用例转红后还原。绿不算证据、转红才算；「退回逐像素」这类等价改写不是有效变异。像素 golden 不得靠放宽容差或重生成基线掩盖差异。
- **缓存命中返回只读视图**：进程级缓存（schema、描述表一类）在命中路径上返回共享只读视图（`std::shared_ptr<const Json>`）而不是按值深拷贝；按值入口保留给需要独立对象的边界，其实现即对视图解引用。视图的失效语义要写进文档：失效只影响之后的查询，已取得的视图保持当时快照。
- **登记唯一性不做热路径防御扫描**：以「调用方保证唯一 + Debug 断言」替代每次登记时的线性查重。热路径上反复出现的、为吸收上游重复而做的 O(n) 扫描，应先消除上游的重复来源（预登记标记、身份索引），而不是在入口处再发现一次；唯一性违约在 Release 下不静默去重，在 Debug 下立即中止。

### 6.15 文档层的 AI 可读契约

codespec/ 供人类与 AI 检索，遵守五条：

- **先搜后读**：默认 `ripgrep`（`SPEC.*` 需求、`^#{2,6} .*关键词` 标题、命中后按 path+锚点 Read），勿通读索引；外部 MCP 可选，不进 CI。
- **可寻址**：跨文档写「链接 + 锚点」（如 [`01-core.md`](specification/01-core.md)）或需求 ID，不写裸 `§N`；`check_codespec_xref` 校验可达。
- **分层取用**：`INDEX.json` 仅机器缓存；根 `llms.txt` 为薄入口地图（≤ 6144 B）；均由 `tools/gen/gen_codespec_index.py` 生成、禁止手改，`check_codespec_index` 校验新鲜度与体量。
- **体量预算**：单篇 ≤ 24 KiB；存量按 `tools/check/doc_budget_ceilings.tsv` 只降不升，由 `check_doc_budget` 守护。
- **编译层边界**：`derived/wiki/` 是 LLM 编译衍生物，非契约、不进判据；勘误只改权威源文档。

---

## 7 版本与变更管理

公开 API 的稳定性直接影响生成代码的可用性，故单列。Aurora 采用**语义化版本（SemVer 2.0）**：`主.次.补`（MAJOR.MINOR.PATCH）。

### 7.1 规则

- **次要版本只增不删**：新增 API / 类型 / 属性可在 MINOR 增加；不得删除或破坏既有公开 API（保持向后兼容）。
- **主版本允许破坏性变更**：破坏性修改（删除 / 改语义）只能进 MAJOR，并附迁移指南。
- **补丁版本**：缺陷修复、文档、性能，不引入 API 变更。
- **变更追踪**：所有公开 API 变更写入 `CHANGELOG.md`（类型化，版本真相以 `currentVersion` 为准）；`aurora_api.json` 无顶层版本字段，仅按条目 `since` 标注引入版本。
- **AI 友好性影响**：API 删除会让依赖旧签名的生成代码失效，因此非 MAJOR 不删。

### 7.2 流程

1. 改动公开 API → 更新 `CHANGELOG.md` 条目。
2. 运行 `cmake --build build --target aurora_api_json`（内部执行 `gen_api_tools aurora_api.json`）刷新 API 描述。
3. 破坏性变更 → 写迁移说明并 bump MAJOR。

### 7.3 第三方组件与许可证

`third_party/` 下每个内嵌（vendored）组件都携带独立许可证，其合规声明集中记录于根目录 `THIRD_PARTY_LICENSES.md`。

- **强制同步**：新增、删除或修改 `third_party/` 下任何第三方组件（含版本升级、子模块增删、补丁改动）时，**必须同步更新** `THIRD_PARTY_LICENSES.md`，保持组件清单与其许可证类型、版权信息、上游来源一致，杜绝「代码有、清单无」或「清单有、已移除」的漂移。
- **联动项**：若组件的引入 / 移除影响构建（新增 `AURORA_*` 开关、链接库或源码构建目标），一并核对 `BUILD_OPTIONS.md` 相应章节；引入新许可证时确认与项目 MIT 许可兼容。
- **归类**：此类改动按 [`CODING_STANDARDS.md` §10](CODING_STANDARDS.md#10-提交信息规范) 记为 `build` 类型提交，并在需要时于 `CHANGELOG.md` 备注依赖变化。

---

## 8 函数签名

### 8.1 优先使用引用

当参数不需要转移所有权、且为必传（不可空）时，优先使用左值引用（`const T&` / `T&`）而非裸指针；仅当需表达「可选 / 可空 / 可重绑定」或 C 互操作边界时才使用指针。引用消除空指针歧义、约束调用方传入有效对象，提升静态分析与 AI 可读性。

### 8.2 未使用形参保留名称注释

在虚函数重写 / 接口实现等「签名必须保留但实现内不使用」的场景，不得省略参数名称（不写成 `void f(int)`），而应以注释保留其语义名称，例如 `void on_event(Event /* ctx */)`。此写法既保留 API 自描述性，又避免未使用参数告警。

### 8.3 尾置返回类型

函数（成员函数、自由函数）**新增代码必须**统一使用尾置返回类型 `auto f(...) -> Ret`（lambda 与显然的短返回可省略）；存量代码允许例外（已知前置返回类型集中在 `storage/storage.h`、`inspector/inspector_server.h`、`image/image_codec.h`、`app/hot_reload.h`、`app/system_tray.h`、`navigation/hero.h`）。尾置写法使参数列表首屏完整可见、复杂 / 模板返回类型更易对齐，利于 AI 生成与 diff 比对。

### 8.4 控制语句大括号不可省略

`if` / `for` / `while` / `do-while` 等控制语句，**即使受控体仅一行也必须使用 `{}` 包裹**，禁止「尾随单语句省略大括号」的写法。

该约束由 `.clang-format` 机械强制——`InsertBraces: true` 负责补齐缺失的大括号；`AllowShortIfStatementsOnASingleLine: WithoutElse`（无 `else` 分支时才允许压成单行）与 `AllowShortLoopsOnASingleLine: false` 控制短语句是否允许单行。此规则对 `switch` 的 `case` 标签（无受控体括号语义）不适用。

### 8.5 指针 / 引用对齐：右对齐

`*` 与 `&` **贴在变量名一侧**（`Type *name` / `Type &name`），由仓库根 `.clang-format` 的 `PointerAlignment: Right` 机械保证。

理由：C++ 语法里 `*` 绑定的是声明符而非类型说明符，`int *a, b;` 中只有 `a` 是指针、`b` 是 `int`——右对齐让读法与语法事实一致；左对齐写法 `int* a, b;` 会造成「两个都是指针」的误读。此外全仓存量代码压倒性地采用右对齐（实测指针 1826 : 218、引用 4823 : 785），改为左对齐会翻出约 1.5 万行无谓差异。

⚠️ `DerivePointerAlignment` **必须保持 `false`**：它由 `BasedOnStyle: Google` 带入 `true`，一旦生效就会「按每个文件里多数的写法推导」，`PointerAlignment` 退化成兜底值，格式化结果随内容漂移、不再幂等。

⚠️ `clang-format` 会重排注释，可能把 `NOLINTNEXTLINE` 的理由注释折到它与目标行之间、使抑制失效。**理由注释一律写在 `NOLINTNEXTLINE` 之前**（参见 §10 的 NOLINT 约定）。

### 8.6 JS 互操作宏体整块排除排版

`EM_JS` / `EM_ASM` / `MAIN_THREAD_EM_ASM_*` 的宏体是 JavaScript，clang-format 按 C++ 解析会把 `===` 拆成 `== =`、`=>` 拆成 `= >`、并吃掉 `EM_JS` 形参列表的外层括号——排版门禁全绿、WASM 构建才炸。因此**每一处 JS 宏块都用 `// clang-format off` … `// clang-format on` 整块包住**，指令必须裸写（带尾注的 `// clang-format off (理由)` 不生效），理由写在指令上一行。机制细节与实测落点见 [`BUILD_OPTIONS.md` §4.7](BUILD_OPTIONS.md#47-aurora_enable_clang_format)。

---

## 9 内部工具层约定

重构抽取的内部通用函数统一收口于 `include/aurora/core/`，避免新增命名空间与额外公共导出面。

| 助手 | 位置 | 说明 |
|:---|:---|:---|
| `utf8_encode` / `utf8_cp_len` / `utf8_cp_count` / `utf8_cp_slice` | `core/utf8.h` | header-only、零依赖、可被常量上下文使用，供 widget / window 统一调用以消除重复编码实现 |
| `aurora::internal::string_format` | `core/string_util.h` + `.cpp` | printf 风格、`vsnprintf` 自动扩容；**仅内部使用、不进 `aurora.h` 公共导出**，用于收敛各模块 `std::snprintf` 进栈缓冲的重复样板 |
| `aurora::saturate(float)` / `saturate_u8(float)` | `core/math.h` | header-only，收口渲染热路径中散落的 `std::clamp(x, 0, 255)` / `std::clamp(x, 0.0F, 1.0F)` 样板；**不抽取与 `std` 重复的通用 `clamp` / `lerp`**。`saturate_u8` 保留 `static_cast<uint8_t>` 的截断（向零）语义 |

**归属原则**：跨多模块高频且语义中立的纯函数收口 `core/`；单领域复用就近归入所属模块；平台特定逻辑保留在对应后端（如 `window/swizzle.h`），不污染 `core/`。

---

## 10 提交信息规范

本规范约定仓库提交信息的统一写法，确保 `git log` 可读、可自动归类，并与 §7 的 SemVer 版本策略和 `CHANGELOG.md` 变更追踪对齐。提交信息支持**简体中文或英文**（二选一，同一仓库内保持一致即可）。

### 10.1 格式

采用 Conventional Commits 结构：头部一行 + 空行 + 可选正文 + 空行 + 可选脚注。

```text
<type>(<scope>): <subject>

<body>

<footer>
```

- `type`：提交类型（英文小写，见 §10.3）。
- `scope`：受影响的模块 / 子系统（中文或英文均可，见 §10.4）。可省略。
- `subject`：一句话简述，**动词开头、不加句号、≤ 50 字 / 词**。
- `body`：说明**为什么**做此改动、**做了什么**。每行 ≤ 72 字，可多段。
- `footer`：破坏性变更、关联 Issue / PR、对应 `CHANGELOG.md` 条目等。

### 10.2 示例

```text
feat(painter): 新增圆角矩形填充接口

为支持卡片阴影与气泡背景，Painter 新增 fill_rounded_rect，
内部走 SDF 慢路径，与现有 fill_rect 共享裁剪逻辑。

Ref #142
对应 CHANGELOG.md: added Painter.fill_rounded_rect
```

破坏性变更：

```text
refactor(widget)!: 统一 on_paint 入参为全局坐标

on_paint 接收的 bounds 现统一为相对窗口客户区的全局坐标，
子控件需基于 bounds.origin 计算绘制位置。

BREAKING CHANGE: 自定义 Widget 的 on_paint 实现须改用全局坐标，
否则绘制偏移错误。
```

### 10.3 Type 列表

| type | 含义 | 版本影响 |
|:---|:---|:---|
| `feat` | 新增功能 / 公共 API | MINOR |
| `fix` | 缺陷修复 | PATCH |
| `docs` | 仅文档（`codespec/`、`README`、注释型文档） | PATCH |
| `perf` | 性能优化（不改变对外行为） | PATCH |
| `refactor` | 重构（不改变对外行为） | PATCH |
| `test` | 新增 / 修正测试（`tests/`） | PATCH |
| `build` | 构建系统 / 依赖（`CMakeLists.txt`、`cmake/`、`third_party/`） | PATCH |
| `ci` | CI / 工作流（`.github/`） | PATCH |
| `style` | 格式化（不影响逻辑，如 clang-format） | PATCH |
| `chore` | 杂务（版本号 bump、清理、非代码改动） | PATCH |
| `revert` | 回滚某次提交 | 视被回滚内容 |

> 破坏性变更：在 `type` 或 `type(scope)` 后加 `!`，并在 footer 写 `BREAKING CHANGE: <说明>`。破坏性变更须触发 **MAJOR** 版本 bump。

### 10.4 Scope 取值

优先取受影响的子系统名，保持与代码目录 / 命名空间一致：

- 渲染：`painter`、`render`、`image`、`font`
- 控件：`widget`、`button`、`scroll`、`lazy_list`、`chip`、`navigator`
- 布局：`layout`、`flex`
- 后端：`surface`、`win32`、`x11`、`wayland`、`glfw`、`wasm`、`macos`、`headless`
- 子系统：`storage`、`animation`、`event`、`core`、`logger`
- 工程：`cmake`、`tests`、`examples`、`tools`、`docs`、`ci`

多个模块受影响时可省略 scope，或取最关键的一个。

### 10.5 编写要求

1. **中文或英文**：subject 与 body 使用简体中文或英文（二选一）；技术专有名词（`Painter`、API 名、CMake 选项）保留英文。
2. **动词开头**：中文用「新增 / 修复 / 重构 / 优化 / 移除 / 调整」等祈使句；英文用祈使句。
3. **不写句号**：中文 subject 末尾不加 `。`；英文 subject 末尾不加 `.`。
4. **一行一个语义**：一次提交聚焦一件事；若含多类改动（如 feat + fix），拆成多次提交。
5. **关联可追溯**：涉及 Issue / PR 时在 footer 写 `Ref #<id>` / `Close #<id>`；API 变更须注明对应 `CHANGELOG.md` 条目。
6. **与版本策略对齐**：`feat` → 升 MINOR；`fix` / `perf` / `docs` 等 → 升 PATCH；带 `!` 或 `BREAKING CHANGE:` → 升 MAJOR，并写迁移说明。
7. **不提交无关文件**：仅纳入本次实际改动的业务文件；构建产物（`build*/`）与本地 AI 工具目录（`.codebuddy/` 等）已由 `.gitignore` 忽略，勿 `git add -A` 强行纳入。
8. **提交前必跑 LINT 且零告警**：**每次提交代码前**必须跑一遍静态检查并确保**零告警**——`cmake --build build --target lint`（配置源为仓库根 `.clang-tidy`，扫描 `compile_commands.json` 中全部非 `third_party` 翻译单元，按 `(file, line, check)` 去重后凡存在 warning 及以上即以退出码 1 失败）。有告警先修；确需抑制时按 §5.2 写明**具体检查名 + 为何不能按建议修复**，不得用裸 `NOLINT` 掩盖。仅做格式化可用 `cmake --build build --target lint-fix` 就地应用 fix-it，但**须人工审阅 diff**，且与逻辑改动分开提交（见 §10.6）。选项、目标与运行器说明见 [`BUILD_OPTIONS.md` §4.5](BUILD_OPTIONS.md#45-aurora_enable_clang_tidy)。
9. **提交前必跑排版校验**：排版校验与 lint 是两道独立门禁，`lint` 通过不代表排版合规。提交前必须 `cmake --build build --target format-check`（依据仓库根 `.clang-format` 校验全部非 `third_party` 源文件，任一文件存在差异即以退出码 1 失败）；需要归一整先用 `cmake --build build --target format` 就地重写（同样须人工审阅 diff）。运行器见 `tools/check/run_clang_format.py`。
10. **仓库内禁止写死本机路径**：任何受版控文件都不得出现本机专属绝对路径——非系统盘盘符路径（`D:/...`；`C:` 为 Windows 系统盘，其 `Program Files` 等系统位不在此列）、用户主目录（`C:/Users/<name>`、`/home/<name>`、`/Users/<name>`）、以及盘符下的本机特征目录段（`.../Development/...`、`.../Projects/...`、`.../msys64/...`）。需要定位外部工具 / 库时一律**由使用者显式传入**：CMake 选项（`-DAURORA_LIBCLANG_DIR=<目录>`、`-DAURORA_LLD_DIR=<目录>`）或环境变量（`LIBCLANG_PATH`）；CMake 内的自动探测只作兜底，且**不得含盘符**——改用 `%ProgramFiles%`、LLVM 安装器写入的注册表键、`/usr/lib/llvm-*` 等相对量。守护：`check_no_hardcoded_paths`（CTest 用例）扫描全部受版控文本文件，命中即红灯；确属必要的例外须在匹配行或其上 2 行内写明 `HARDPATH_EXEMPT: <原因>`。
11. **工作流折叠标量内禁写 `#` 注释行**：`env:` 下的 `>` / `>-` 折叠标量里，`#` 是**字面内容**而非 YAML 注释，会随 `${{ env.* }}` 展开进 shell，把该行剩余部分连同续行一起注释掉（轻则丢参、重则 `command not found`）。注释一律写在键外。反面不适用：`run: |` 字面块内的 `#` 是传给 bash 的合法 shell 注释，不得一刀切删除。守护：`check_workflow_yaml`（CTest 用例）只针对 `env:` 折叠标量判红，并另做结构自检；改 `.github/workflows/` 须一并跑该门禁。

### 10.6 禁止事项

- 禁止 subject 为空或仅写 `update` / `fix bug` 这类无信息内容。
- 禁止把不相关的多个 feature / 修复混在同一提交（破坏 bisect 与 revert 粒度）。
- 禁止在 `style` 提交里夹带逻辑改动；格式化与逻辑改动分开提交。
- 禁止提交被 `.gitignore` 忽略的产物。
- 禁止在 LINT 存在告警的状态下提交（见 §10.5 第 8 条）。

---

## 11 需求规格

### 11.1 SPEC.API.DECLARATIVE-DUAL-API.001 声明式双模 API（链式 / 分步 / 配置块等价）

**核心目标：** AI 易生成。

**问题背景：** Fluent API 往往产生长链式调用，AI 容易在链中间遗漏括号或参数顺序错误。

**需求陈述：** 同一控件必须提供三种**语义完全等价**的构建形态，AI 可按复杂度选择——① 链式 setter（简短组件）、② 属性对象链式装入 `XxxProps().set_<key>(...)`（嵌套结构，可分块生成）、③ 对已构造对象逐行赋值（复杂组件）。等价性由「控件继承其 Props」保证：`class Xxx : public XxxProps`，属性声明只有 `XxxProps` 这一处，不再用私有 `m_*` 重复声明同一属性；字段本身是私有的，对外只有逐行的读件与 `set_<键>()` 写件（收口口径见 [`specification/04-widget.md`](specification/04-widget.md#25-双模-api-与-props-约定) §2.5）。

```cpp
// 形态一：链式 setter（setter 返回引用）
auto btn = au::Button(au::ButtonProps().set_label("OK"));
btn.set_on_click(fn);

// 形态二：属性对象链式装入
auto btn2 = au::Button(au::ButtonProps().set_label("OK"));
btn2.set_on_click(fn);

// 形态三：对已构造对象逐行赋值
auto btn3 = au::Button();
btn3.set_label(au::LocalizedString{ "OK" });
btn3.set_on_click(fn);
```

**关键约束：**

- **控件类不是聚合类型**，不能用 `au::Button{ .label = ... }` 这类指定初始化器构造控件（编译失败）。合法写法只有三种：① 属性对象——`XxxProps().set_x(...)` 链式装入（库内的 `*Props` 全部收在权威表里，没有可直写的公有字段）；② 初始化列表 `au::Column{ au::Text("A"), au::Text("B") }`（`Column` / `Row` 接受 `std::initializer_list<Node>`），要同时给属性时写 `au::Column({ ... }, au::ColumnProps().set_gap(8.0F))`（子节点是构造首参、不入属性表）；③ 对已构造对象调链式 setter。
- 指定初始化器**只适用于 `Theme` / `ChartSeries` 这类纯数据聚合**（`*Props` 本体已无此类形态）；其中字段顺序无关，遗漏字段回退默认值。
- 链式 setter 返回引用；作为子节点放入 `children` 时必须用 `std::move` 包裹（`Widget` 拷贝构造被删除，`Node` 仅移动派生对象）。
- 嵌套声明推荐 `au::Column({ 子项... }, au::ColumnProps().set_gap(8.0F))` 的树形结构（子节点是构造首参；属性表内没有 `children` 槽）。
- **属性面已无两种形态并存**：`BarChart` / `BottomNavBar` / `Button` / `Column` / `Divider` / `Grid` / `ImageView` / `LazyRow` / `LineChart` / `PieChart` / `PullToRefresh` / `Row` / `ScatterChart` / `Scroll` / `Sparkline` / `Text` / `TextInput` / `WebView`（真身 `au::webview::WebView`）共 18 型的 `*Props` 已无公有字段，形态二写作链式装入 `au::Button(au::ButtonProps().set_label("OK"))`、形态三的逐行赋值改走 `set_*()` 写件（`btn.set_label(...)`），直写成员名不再合法；未采用继承式双模的控件（`Checkbox` / `Slider` 一类）仍是私有成员 + setter，与本条无关。
- 控件可用 `au::` 或 `aurora::` 前缀；推荐 `namespace au = aurora;`。

**验收标准：** 同一界面用三种形态各写一遍，编译产物与运行时行为一致；AI 只需记住「属性名 + `*Props`」即可生成整棵嵌套树，无需记忆顺序位置参数。

### 11.2 SPEC.API.NAMING-CONSISTENCY.001 极致命名一致性 + 扁平命名空间

**核心目标：** AI 易补全。

**需求陈述：**

- **相同语义在所有组件使用完全相同的名称**（`on_click` 在所有可点击控件同名同参），杜绝 `setCaption` / `setValue` / `size().x` 一类同义异名；属性设置器一律为「属性直接赋值」风格。
- **命名与类型拼写规则**（属性用名词、事件 `on_` 前缀、布尔取 `show` / `enabled` 语义、杜绝缩写、名序与 React / Flutter 对齐、属性对象链式装入 `XxxProps().set_x(...)` 优先、强类型几何、常量前缀等）以 [`CODING_STANDARDS.md`](CODING_STANDARDS.md#2-命名) §2 为唯一权威。
- **扁平命名空间**：所有公共组件、类型、自由函数直接位于 `aurora`，禁止深层嵌套（`aurora::widgets::buttons::MaterialButton` 列为反模式）；变体通过属性区分而非类型区分。对外承诺稳定的**公共子命名空间**为：`colors`（具名颜色常量）、`platform`（平台查询 API）、`debug`（`aurora::debug` 调试门面自由函数，受 §11.2 lint 校验）、`ui`（声明式工厂 `ui::`，用户面构造语法糖）、`storage`（数据存储门面 `aurora::storage`）、`image`（图像编解码）、`imperative`（imperative API）、`webview`（原生 Web 嵌入控件 `au::webview::WebView` 与其 `WebViewMode` 等配套类型——它是 76 型里唯一不挂在 `aurora` 直属下的控件，代码生成的产物因此按 `au::webview::…` 发，见 [`specification/08-tooling.md`](specification/08-tooling.md#251-发射管线一切落点须可核对) §2.5.1）；其余如 `render` / `detail` / `preferences` 等为内部或辅助命名空间，**不属对外承诺稳定的公共 API 表面**。
- 前缀与别名写法见 [`SPECIFICATIONS.md`](SPECIFICATIONS.md) §命名速查。

**验收标准：** AI 在只见过组件名与属性名的情况下，能凭直觉拼出正确 API；`itest_ai_compat` 不出现因「同义异名」导致的生成失败。

**自动化守护**：`tools/check/check_naming_conventions.py`（CTest 用例 `check_naming_conventions`）以 `aurora_api.json`（API SSOT）为数据源校验：控件/枚举类型 PascalCase、属性键 snake_case、事件名 snake_case 且 `on_` 前缀、`aurora::debug` 自由函数 snake_case；枚举值 PascalCase，`colors` 命名空间的 `AURORA_*` 常量（`core/color.h` 的 `constexpr Color`）按「常量前缀」惯例豁免。

### 11.3 SPEC.API.MINIMAL-COMPOSITION.001 正交可组合的最小核心 API

**核心目标：** AI 少幻觉。

**问题背景：** 「最小」可能导致 API 功能缺失，AI 为补全功能会自行虚构 API（幻觉）。因此目标定为「**正交且可组合的最小核心 API**」，而非单纯求小。

**需求陈述：**

- 核心概念控件与每组件核心方法保持精简（Token 经济优先，避免方法无序膨胀；**不预设硬性数量上限**）。控件总清单见 [`specification/04-widget.md`](specification/04-widget.md#3-控件清单) §3。
- 高级功能通过**组合**而非继承实现：横切能力由 `Modifier` 表达（见 [`specification/07-environment-modifier.md`](specification/07-environment-modifier.md#7-modifier-修饰系统) §7），布局能力由正交原语表达（见 [`specification/03-layout-render.md`](specification/03-layout-render.md#3-flex-分配算法flexlayouter) §3）。
- 高频模式必须以**可从原语推导的组合配方**形式直接提供：

| 配方 | 由何推导 | 头文件 |
|:---|:---|:---|
| `au::Form()` / `au::FormField()` | 表单：label 列宽 + 控件自动对齐 | `widget/form.h` |
| `au::ToolBar()` | `Row` + 固定高度 + 溢出折叠 | `widget/toolbar.h` |
| `au::Drawer()` | 可折叠侧边面板 | `widget/drawer.h` |
| `au::TabBar()` + `au::PageView()` | 顶部 Tab + 页体切换 | `widget/tab_bar.h` / `widget/drawer.h` |
| `au::MenuBar()` | `Row` + 下拉菜单 | `widget/menu_bar.h` |

**验收标准：** 任一常见界面（表单、工具栏、抽屉、Tab 页、菜单条）都有具名配方；不存在「只有某个控件才有、别处需要自行虚构」的孤立能力。

### 11.4 SPEC.API.STRONG-TYPES.001 强类型 + 单位标注 + 编译期校验

**核心目标：** AI 生成的代码编译即验证。

**需求陈述：**

- 枚举与尺寸均为强类型：错误取值与缺失单位必须在编译期失败，而不是运行期静默降级。强类型尺寸 / 颜色工厂与用户字面量的具体规则见 §2。
- **编译错误信息需直接指出单位错误，而不是模板爆栈**：

```cpp
button.alignment(au::Alignment::Cenetr);   // 编译错误：拼写错误立刻发现
// [widget-invalid-prop] Button.width():
//   - Expected: au::Length (px / dp / percent / auto)
//   - Received: int (120)
//   - Fix: Use au::px(120) or au::dp(120)
```

- **子节点合法性采用运行时校验**（容器统一接受任意 `Node`，无编译期白名单）：`au::validate(root)` 把空子节点 / 深度超限 / 未知类型报告为结构化 `Error`；公开 API 不接受裸指针作子节点参数，`Node` 化是唯一入口。
- **约束：** 模板深度 ≤ 3 层，避免模板元编程导致的编译爆炸与不可读错误。

**枚举字符串契约（同属强类型要求，`SPEC.API.STRONG-TYPES.001`）：**

- 公开 `enum class` 的成员名满足大驼峰 `^[A-Z][A-Za-z0-9]*$`（禁下划线）；小键盘键位使用 `Keypad0` / `KeypadInsert` 等标识符，`key_name()` 的快捷键线名仍为 `"KP_0"` / `"KP_Insert"`，成员名与领域线名分离。
- 公开 `enum class` 必须在定义处经 `AURORA_ENUM_STRINGIFY(TYPE, TYPE::Member, ...)` 或 flags 枚举的 `AURORA_ENUM_STRINGIFY_FLAGS` 登记 `EnumTraits<>(TYPE, ...)`；子命名空间与嵌套类枚举在 `namespace aurora` 内用完整相对限定类型（如 `net::http::Method`、`SvgShape::Kind`）登记，声明序与实参逐项一致。私有 / `detail` 豁免枚举零特化，新增公开枚举必须同步 `tools/check/check_enum_traits_sync.py`。
- `aurora::to_string(E)` 对普通枚举返回 `std::string_view`（编译期 `constexpr`、`noexcept`），flags 返回 `std::string`（`" | "` 分隔、零值 `"None"`）；`aurora::from_string<E>(std::string_view) -> Result<E>` 只接受精确成员名（普通枚举区分大小写、拒数字串与旧线名；flags 按 ` | ` 解析并幂等去重、拒混合 `None | X`）。失败返回 `ErrorCode::GeneralInvalidEnumValue`，携带指向静态存储期候选串的 `static_hint_`（`AURORA_ENUM_STRINGIFY` 生成 `enum_hint_view<E>()`），构造过程不分配 `Detail` 或堆字符串。
- `Error::hint()` 优先级为 `Detail::hint` → `static_hint_` → 表内默认 `hint`；移动后源对象的 `static_hint_` 清空，`hint()` 返回空视图。`std::string_view` 静态提示必须指向字符串字面量或 `inline constexpr` 静态存储，不得传临时串。
- 禁止为公开枚举另写非模板 `to_string(E)` 重载或 `xxx_to_json` / `json_to_xxx` 枚举转换函数；枚举属性写入只经 `PropCodec<E>::validate`（失败 `Diagnostics::degraded(error, {.where = key})` 拒写，不静默回落），不新增宽容 `from_json` 通道。
- `from_string` / `to_string` 归属 `aurora` 命名空间，调用方按需写 `using aurora::to_string;` 或完全限定；不要用 `au::` 硬编码类型限定参与契约生成。

**验收标准：** 典型误用（错枚举值、裸整数当尺寸、忘写单位）全部在编译期失败并给出可读修复建议；枚举字符串化与解析由 `check_enum_traits_sync`、`utest_enum_traits` 与 `itest_known_enums` 持续验证。

### 11.5 SPEC.API.SENSIBLE-DEFAULTS.001 合理默认值（声明处可见）

**核心目标：** AI 少写少错。

**需求陈述：** 只需写「与默认值不同」的部分；默认值须适用于绝大多数场景，避免 AI 每次都要显式指定。

```cpp
au::Button(au::ButtonProps().set_label("OK"));
// 默认：enabled=true, visible=true,
//       alignment=Center, font_size=14,
//       padding={12,6,12,6}, corner_radius=6
```

**关键约束：**

- 默认值文档化在**声明处**：代码中可省略（保持简洁），但 LSP hover 时可见（保持透明），AI 工具无需查阅外部文档。
- 新增 `XxxProps` 的每个字段必须有合理默认值（规则见 §6.2）。
- **度量 / 形状 / 配色类默认值以「平台风格解算出的主题令牌」表达，不写字面量**：属性侧用 `std::optional<T>`（空 = 跟随主题），绘制期经 `resolve_xxx(const BuildContext&)` 读 `inherit_theme(ctx)` 的令牌（`shapes.*` / `spacing.*` / `controls.*` / `roles.*` / `conventions.*`），落点清单见 [`specification/04-widget.md`](specification/04-widget.md#41-主题回退) §4.1。理由：字面量默认值把「Material 档的取值」误当成「跨风格通用的取值」，同一枚按钮在 KDE 与 macOS 上本该不同的高度和圆角；声明处可见性不受影响——描述符的 `default_value` / `default_expr` 元数据**由该行的回落点派生出发射面**（活令牌档经登记表反查出短名，派生档另可给 `.shows_token<&X::y>()` 由表生成显示串），未显式设置时**不序列化**该键。**串本身不得手抄**：源码里出现 `"theme.` 字面量即为违规，由 `check_no_theme_display_literals` 按裸串 / 转义串 / raw-string 三种拼法各自清点（带定界符的 raw-string 归入 raw-string 档；豁免仅限登记表自身的短名列表、`theme_token_groups()` 的前缀串、就地标了 `THEME-LITERAL:` 的行与名案文件四类）；把串写回源码会让「令牌改名即编译失败」这条防线退化成静默的过期显示串，见 [`specification/07-environment-modifier.md`](specification/07-environment-modifier.md#51-主题值对象与角色集) §5.1。
- 运行时可查询默认值：各控件提供静态 `defaults()`（如 `au::Button::defaults()` 返回默认 `ButtonProps`）。
- `defaults()` 是**同名不同主**的两族：`Xxx::defaults()` 出该控件的属性快照，`Theme::defaults()` 出「本机风格档的整套标定主题」（只定风格轴、不定明暗档，见 [`specification/07-environment-modifier.md`](specification/07-environment-modifier.md#51-主题值对象与角色集) §5.1）。生成代码或文档时按主语选，不要把主题实例当属性快照。

**验收标准：** 空构造 + 单一必填属性即可得到可用控件；`defaults()` 与头文件声明的默认值一致。

---

## 12 约束总结

- 架构与运行时不变量见 [`ARCHITECTURE.md`](ARCHITECTURE.md#11-设计不变量) §11。
- 线程安全边界：`State::set` 与控件树操作只在主线程；异步结果经 `au::async` 回投主线程后再写状态。
- 强类型几何：尺寸 / 颜色 / 长度使用强类型，禁止裸整数隐式转换。
- 输出纪律：禁止直接使用标准输出，一律走 `Logger` 双通道（§4.1）。
- 更多设计原则见 [`ARCHITECTURE.md`](ARCHITECTURE.md#13-ai-first-设计原则) §13（AI-first 设计原则）；「显式优于隐式（含样式继承）」的需求规格见 [`specification/05-event-navigation.md`](specification/05-event-navigation.md#81-specapiexplicit-first001-显式优于隐式含样式继承) §8.1（SPEC.API.EXPLICIT-FIRST.001）。
- 注释形态与文档注释齐全度：一律遵守 §13（Doxygen 注释规范），由 `tools/check/check_doc_comments.py` 门禁把关。
- 字符串字面量的语言：注释之外不得出现中日韩字符，一律遵守 §14（字面量语言规范），由 `tools/check/check_no_cjk_literals.py` 门禁把关。

---

## 13 注释规范（Doxygen）

本节是**硬规则**：注释的标记形态、命令前缀、注释与声明的归属关系、齐全度下限在此钉死，不接受「同义写法都行」。理由写在每条的「为什么」里——这些约束都是工具链（clang-format / clang-tidy / Doxygen / `gen_api_tools` / LSP）**不会**替你拦住的漂移，只有门禁能拦。

**适用范围**：受版控的 C/C++ 源文件 `include/`、`src/`、`tools/`、`tests/`、`examples/`（扩展名 `.h/.hpp/.hh/.hxx/.inl/.cpp/.cc/.cxx`）。`third_party/` 是外部代码，一律不改、不判。

**规则编号**：`DOC-R1`—`DOC-R8`，与门禁脚本 `tools/check/check_doc_comments.py` 的输出编号一一对应；注释里引用本节须写 `§13.x` 或 `DOC-Rn`，不得写行号（§AGENTS 硬规则 11）。

### 13.1 标记形态唯一（DOC-R1）

- **文档注释只有一种形态**：紧邻声明上方的 `///` 行块。
- **成员尾注只有一种形态**：同行行尾的 `///< 简述`（用于数据成员 / 枚举项的短说明，见 §13.4）。
- **禁止**下列 Doxygen 同样接受、但本项目一律拒绝的等价写法：
  - `/** ... */` 与 `/*! ... */` 块文档注释；
  - `//!` 行文档注释；
  - 尾注 `/**< ... */` 与 `/*!< ... */`。
- 非文档的块注释 `/* ... */`（如整段被注释掉的代码、许可证头、临时屏蔽块）不在此列，允许保留。
- **为什么**：块注释的 ` * ` 续行缩进由作者与 clang-format 两边争夺（`ReflowComments` 会重排），跨目录得到不同形态；检索「本项目有多少文档注释」的自动化只能认一种标记，混用会让文档生成、AI 面投影与注释体检各得不同结果。

**改写口径**：`/** @brief X */` → `/// @brief X`，原块内每行的前导 ` * ` 改为 `/// `，原本 `///` 之后的空行须保留为 `///`（空文档行），不得删成代码与注释之间的空行（那会断开归属关系，触发 DOC-R3）。

### 13.2 命令前缀与命令集（DOC-R2）

- 命令前缀一律 `@`，禁止 `\`（`@brief` ✅、`\brief` ❌）。
- **允许的命令子集**（超出子集须先在本节登记，再使用）：
  `@brief`、`@param`、`@return`、`@retval`、`@note`、`@warning`、`@tparam`、`@see`、`@deprecated`、`@todo`、`@code`/`@endcode`、`@file`、`@details`、`@example`。
- 契约标注沿用 §5 的三种 `@note`（`Thread` / `Side-effects` / `Rebuildable`），形态与取值基值以 §5 为准，本节不重复定义。
- **为什么**：`\` 与 `@` 在 Doxygen 里等价，但混用会让「按 `@` 前缀 grep 注释」的脚本（含本门禁与文档生成器）漏项；命令子集是防止把 `@verbatim`/`@par`/`@cond` 之类冷命令当习惯用法，导致 AI 与人工阅读都需要查手册。

### 13.3 文档注释的结构模板

紧邻声明的 `///` 块按此顺序书写：

```cpp
/// @brief 一句话职责（必填，祈使句，不超过一行语义单元；结尾不加句号）。
/// 可选：紧接着的续行仍属于 brief。
///
/// 可选：空 /// 行之后是详述（细节、约束、算法、与其他 API 的关系）。
///
/// @param key 键名（UTF-8，非空；含 '.' 时按 §x.x 的分层规则切段）。
/// @param value 待写入的值。
/// @return 写入是否成功。
/// @note Thread: main-thread only
/// @note Side-effects: none
/// @note Rebuildable: yes, via from_json
```

- `@param` 每个**具名形参**一条，顺序与签名一致；unnamed 形参（如 `const BuildContext & /*ctx*/`）不写。
- `@param` 支持 Doxygen 的方括号缺省形态 `@param[in] x ...` / `@param[out] y ...`，一旦某函数用了方向标注，则该函数的全部 `@param` 都须带方向。
- 返回 `void` 的函数不写 `@return`；非 `void` 必须写（构造函数 / 析构函数除外）。「必写」侧由 `DOC-R5` 执法，「禁写」侧由 `DOC-R7` 执法（§13.5.3）。
- 代码示例一律 `/// @code` … `/// @endcode`，不用缩进块、不用三反引号（三反引号只在 `codespec/` 的 Markdown 里用）。
- **为什么**：顺序钉死后，`@brief` 首行成为文档生成器与 LSP 悬浮提示的稳定第一行；把 `@param`/`@return` 钉在散文之后，才能机械判断「散文书在命令之后」这类排版错误。

### 13.4 `//`、`///`、`///<` 的界限（DOC-R3 / DOC-R4 / DOC-R8）

判据是**位置**，不是内容，因而可机械判定：

- **DOC-R3（正向）**：`///` 块必须紧邻一个可文档化声明——类型（`class`/`struct`/`union`/`enum`）、命名空间、变量 / 数据成员、函数 / 方法、`#define` 宏，或带 `@file` 的文件级注释。「紧邻」= 中间无空行、同缩进；声明与注释块之间允许只隔条件编译行（`#ifdef`/`#endif`/`#else`/`#elif`），且至多两跳。不满足就**不是**任何声明的文档，而是实现叙述，必须降级为 `//`。
- **文档块挂在 `template` 头之上，不挂在模板头与声明之间**：`template <class T>` 与它修饰的声明视为**同一个可文档化声明**，`///` 块写在模板头**之前**。实测依据：把块写在模板头之后，Doxygen 在被检文件单独抽取时确实能绑定，但一旦与同命名空间下的其它头文件一起抽取就会**静默失去归属**——既不当作文档、也不报未文档化，注释内容不进文档站，等于白写（`include/aurora/animation/timeline.h` 的 `lerp` 家族是最初的现场）。静默失效比报错危险，因为 `docs` 目标全绿也证明不了文档存在。执法：`DOC-R3` 把「模板头与声明之间」的块判成未紧邻可文档化声明。函数体的花括号内同理：写在体内的 `///` 块不是任何成员的文档（DOC-R8）。
- **DOC-R4（反向）**：`include/` 里以 `//` 写成、且按上面的判据紧邻公共声明的散文注释，**就是**该声明的文档，必须升级为 `///`。分节装饰线（只含 `-`/`=`/`#`/空白）与字面量不算；§13.5.1 的豁免面（`detail` 等内部实现命名空间、`private` / `protected` 域、平凡 `= default` 特殊成员、类外限定定义）也不算——把它们升级成 `///` 等于把内部细节投影进文档站。
- **尾注 `///<`**：只用于数据成员与枚举项的一行短说明，视为该成员的文档（满足 §13.5 的覆盖要求）；函数、类型不得用尾注代替上方文档块。两条实测边界：
  - **函数 / 运算符一律禁止尾注**（DOC-R8）：只有 `@brief` 的尾注在 Doxygen 里不算完整文档，带具名形参或非 `void` 返回的函数用尾注必报 `parameters ... are not documented` / `return type of ... is not documented`——即 §13.5.2 的矩阵对尾注同样生效，而尾注一行放不下 `@param`/`@return`，所以这类声明必须用上方的 `///` 块。
  - **一行一声明一尾注**（DOC-R8）：`float f0 = 0, f1 = 0, f2 = 0, f3 = 0;  ///< …` 这类多声明符行，Doxygen 只把尾注给其中**一个**成员，其余三个静默未文档化。要么逐行展开各自加尾注，要么改由类型级文档说明，禁止共用一条尾注。
- **DOC-R8（尾注只挂真实成员）**：函数体内的语句与局部声明**不是**成员，一律不得加 `///<`——它们是 `//` 的正当用途（上一条）。这条专门拦住「为了让门禁闭嘴给语句补尾注」的写法：语句进了 `///<` 既误导读者以为它是 API 的一部分，又把真成员的文档缺口埋进噪音里。判据同为位置：该行若落在某个函数体的花括号内，就不是成员。
- **`//` 的正当用途**：实现步骤说明、为什么这样写、workaround 与不变量提醒、被屏蔽的代码、分节装饰线。这类内容**不得**升格为 `///`——它们不进文档站，也不该进。
- **工具指令行的唯一合法位置（`NOLINT` / `NOLINTNEXTLINE` / `clang-format off` 等）**：这类指令必须紧贴其作用对象，而文档块又必须紧贴同一声明——两者抢同一行位置。裁决：**并入上方的 `///` 块**，作为该块的续行写（`/// @note 原因说明…` 换 `/// NOLINTNEXTLINE(check-name)`，指令行留在块尾、紧邻声明），不得另起 `//` 段夹在文档块与声明之间。为什么这样定而非「让 `//` 段算透明」：Doxygen 认不出隔了一行其它注释的文档块，`///` 块会静默失去归属，`docs` 目标（`WARN_AS_ERROR=YES`）随即报未文档化；而 `///` 前缀对 clang-tidy 仍是普通注释，抑制语义一字不损。仓库先例：`include/aurora/widget/codegen.h`、`include/aurora/widget/dropdown.h`、`include/aurora/core/thread_pool.h`。
  - **指令行必须是块内最后一行**：它下面再跟任何注释行（含同块的续写散文），clang-tidy 的「下一物理行」就落在注释上，豁免静默落空——代码照报。理由散文放在指令行**之上**（作为块内续写）或整体移到文档块上方用 `//` 写。执法：`tools/check/check_nolint_layout.py` 规则 1。
  - **散文不得复述令牌**：`NOLINT` / `NOLINTNEXTLINE` / `NOLINTBEGIN` / `NOLINTEND` 这些字面词一旦出现在解释性注释正文里，clang-tidy 会把它们再解析成一条真指令并对下一行施加全量豁免（等于悄悄关掉本不打算关的检查）。指代豁免一律写语义：「紧邻式豁免」「区间式豁免」。执法：同脚本规则 2。
- **测试文件头部的三行块是 `///`，且首行写 `@file`**：`tests/**` 每个用例文件顶部那块「测试类型 / 目标单元 / 测试说明」按 §13.4 属文件级文档，必须以 `///` 写并带 `@file <文件名>`（样板：`tests/unit/utest_json.cpp`）。两个门禁在此同向：`tools/check/check_code_doc_sync.py` 的 TEST-R1 要求该块存在且为 `///`，DOC-R3 要求孤立的 `///` 块要么紧邻可文档化声明、要么带 `@file`——把整块降成 `//` 会让前者红灯，保留 `///` 而不写 `@file` 会让后者红灯。
- **为什么**：Doxygen 把 `///` 与 `//` 的差别解释成「进不进文档」。写反的代价是双向的：实现叙述混进公共 API 文档（噪声、误导消费者），或 API 契约只存在于源码而不见于文档站与 LSP。

### 13.5 命令必选矩阵与覆盖范围（DOC-R5 / DOC-R7）

本节回答两个问题：**哪些符号必须有文档**、**每类符号必须有哪几条命令**。「必选」= 缺失即门禁红灯；「可选」= 出现时须符合 §13.2 子集与 §13.3 顺序，缺失不算违规。

#### 13.5.1 覆盖范围（哪些符号必须有文档）

- **必须有**：`include/` 中处于 **public 访问域**的类 / 结构体 / 联合体 / 枚举 / 类型别名 / 命名空间级函数 / 成员函数 / 数据成员 / 枚举项，`#define` 函数宏与有语义的常量宏，以及每个 `include/` 头文件的**文件级注释块**。
- **明确豁免**（不需要文档注释，也不得为此补文档）：
  - **类型**前向声明（`class Widget;`、`template <class T> struct X;`）——契约在其定义处。注意**函数**声明没有这层豁免：`include/` 里的函数声明就是契约本体（实现在 `src/`，那边只写 `//` 实现叙述，即本节的「类外限定定义」豁免），必须带完整 `///` 块；类外**定义**不重复索要。
  - `friend` 声明；
  - `private:` / `protected:` 访问域下的成员（内部实现；其注释按 §13.4 用 `//`，或自愿写 `///`）。注意「豁免」只免「必须写」，不免「写了要齐全」——见下条「写则写全」；
  - 按编译器语义平凡的 `= default` / `= delete` 特殊成员（见 §5.1；确有非平凡行为时用 `//` 说明原因，不升格为文档）；
  - **类外限定定义**（`auto Foo::bar(...) -> T { … }`、`template <class T> void Foo<T>::reset() {}`）——文档契约只挂在其**类内声明**处，类外重复索要 `@tparam`/`@param` 只会产出一份会漂移的副本；实现思路用 `//` 写在此处（§13.4）；
  - **内部实现命名空间**（`namespace detail {` / `internal` / `impl`，含 `aurora::detail` 这类末段命中者）里的声明——不是消费者可见的 API 面，热路径取舍与实现理由按 §13.4 用 `//` 写在此处即可；命名空间名只在末段匹配，`namespace aurora::visible {` 不享有本豁免。
  - `tests/`、`examples/`、`tools/` 里的用例体、示例主体与脚本内部（这些目录只受 §13.1—§13.4 约束，不受本节齐全度约束）。
- **写则写全（必写面 ≠ 齐全面）**：上面的必写面限定在 public，但**一旦某个 public / protected 成员挂了 `///` 块，§13.5.2 矩阵的齐全度就全额适用**（`@brief` + 每个具名形参的 `@param` + 非 `void` 的 `@return` + 每个具名模板形参的 `@tparam`）。理由是 Doxygen 的 `WARN_NO_PARAMDOC` 对**所有被抽取的成员**（含 protected）一视同仁，只写 `@brief` 不写 `@param`/`@return` 会在 `docs` 目标上红灯；而文档站里半截签名对消费者同样是误导。执法：`DOC-R5` 把 protected 的已注释成员与 public 同级判定。`private` 成员不在此列——它们不被抽取，写了也只作源码内注记。抽取面本身经最小 fixture 实测：protected 成员是 Doxygen 的**默认行为**，无需（也无从）配置——当前 Doxygen 版本已不认识 `EXTRACT_PROTECTED`，写了只得到 `ignoring unsupported tag`，故 `Doxyfile` 内不设该标签；同一 fixture 里 public / protected 的缺 `@param` 都进了 `WARN_LOGFILE`，private 的没有，正是本条与 `EXTRACT_PRIVATE = NO` 配合的依据。
- **访问域判据**：按最近的 `public:` / `private:` / `protected:` 标签；无标签时 `class` 默认 `private`、`struct` / `union` / `enum` 默认 `public`。作用域按**嵌套栈**跟踪：进入类型 / 命名空间体时压栈，花括号深度回落到该体之下时出栈并**恢复外层作用域记录的访问域**——类内嵌套的 `enum class` / `struct` 收尾（其自身的 `};`）不改变外层类的 `private` / `protected` 判定，`friend class` 定义体同理。**外层访问域是内层成员可见性的上界**：`private:` 下的嵌套 `struct OpenZone` 即便自身按 `struct` 默认 `public`，其成员对外仍不可达，故一并豁免（给它们补文档只会把内部细节投影进文档站）。

#### 13.5.2 命令必选矩阵（每类符号必须有哪几条命令）

| 符号种类 | 必选命令 | 可选命令 | 不适用（写了反而违规） |
|:---|:---|:---|:---|
| 头文件文件级块 | `@brief` | `@file`、`@details`、`@code` | `tests/` `examples/` `tools/` |
| 命名空间包装（`namespace aurora {`） | —（不强制：同一命名空间在数十个头里重复开启，逐处补写只增噪音） | `@brief`（写了即合法，`///` 块紧邻命名空间声明不算悬挂） | — |
| 类 / 结构体 / 联合体 / 枚举 | `@brief`；§5 的三条契约 `@note`（`Thread` / `Side-effects` / `Rebuildable`） | `@see`、`@example`、`@deprecated`、`@details` | 前向声明 |
| 模板形参（类型 / 函数模板） | 每个具名模板形参一条 `@tparam` | — | 未具名模板形参 |
| 函数 / 方法 / 函数宏 | `@brief`；每个**具名形参**一条 `@param`；非 `void` 返回一条 `@return` | `@retval`、`@note`、`@warning`、`@see`、`@code`、`@deprecated` | 无参函数不写 `@param`；`void` 不写 `@return`；构造 / 析构不写 `@return`；签名里**无名**的形参不写 `@param`（见 §13.5.3） |
| 数据成员 / Props 字段 | 一行说明：`///<` 尾注，或紧邻 `///` 块（含 `@brief` 时按 §13.3） | `@note`（单位、合法域、线程约束等） | `private` / `protected` 成员；一行多个声明符时不得共用一条尾注（§13.4） |
| 枚举项 | 一行说明：`///<` 尾注，或紧邻 `///` | `@note` | 写在同一物理行上的枚举项（`enum class Type : std::uint8_t { Linear, Radial };`）——该行容不下逐项尾注，改由枚举自身的 `@brief` / 详述承担取值含义；要把某项语义写细，就先把它逐行展开 |
| 类型别名（`using` / `typedef`） | `@brief` | `@see`、`@note` | — |
| 常量宏 | 一行说明：尾注或紧邻 `///` 块 | `@note` | — |

- **`@param` 方向标注的一致性**：一旦某函数用了 `@param[in]` / `@param[out]` / `@param[in,out]`，该函数的**全部** `@param` 都须带方向——半标注比不标注更误导，读者会把未标注的那条默认读成 `in`。
- **形参包也要写 `@param`**：`template <typename... Args> auto f(Args &&...args)` 里 Doxygen 认的形参名是 `args`（不是 `Args`，也不是包声明本身），故须写 `@param args`；只补 `@tparam Args` 会让 `args` 报未文档化。C 可变参（`printf` 风格包装，`void f(const char *fmt, ...)`）写 `@param ...`：真 Doxygen 实测认这一形态（`@param ... args` 同样不告警），省略号本身不算须逐个文档化的形参，而形参名写错（`@param nope`）照样报 `argument ... is not found in the argument list`。
- **`@deprecated` 的附加义务**：一旦出现 `@deprecated`，同一行必须给出替代路径（`改用 Xxx::yyy`）与生效版本；只写「已废弃」不构成文档。
- **`@retval` 与 `@return` 的分工**：`@return` 说整体语义，`@retval` 只在「按值分支解释更有用」时补（枚举返回、`Result` 的错误码等），不得替代 `@return`。
- **一行说明的门槛**：数据成员与枚举项的一行说明必须带**信息量**——所有权（`非拥有` / `拥有`）、单位、合法域、哨兵值语义至少占其一；`///< 值` 这类复述标识符的写法不算达标（门禁不判语义，评审判）。
- **为什么钉死矩阵**：齐全度的漏洞从来不是「完全没写注释」，而是「写了 `@brief` 就以为文档已完成」。缺 `@param` 让调用方只能猜顺序与单位，缺 `@return` 让 `nullptr` / 空串 / `-1` 这类哨兵语义失踪，缺 `@tparam` 让模板约束退化成编译期报错。这三类正是 AI 生成代码最容易踩、编译器又完全不会报的坑；`aurora_api.json` 与文档站的可信面全靠它们撑着。

#### 13.5.3 命令下限的反面：禁写项（DOC-R7）

上表「不适用」列不是风格建议，而是与 `DOC-R5` 对等的硬约束，由 `DOC-R7` 单独执法。四种形态即红灯：

- **`@param` 的名字不在签名形参表里**：拼错、改名后忘同步、给匿名形参（`const BuildContext & /*ctx*/`）补 `@param ctx`，都算。Doxygen 拿文档名去匹配签名，对不上就报 `document parameter ... is not in the list`，并把**真实**形参留成未文档化——写错名字比不写更坏，读者以为已有文档。
- **签名把形参写成无名时，整张形参表没有可匹配的名字**：`Application(const Application &);` 这类声明上写出的任何 `@param` 都是悬空项，Doxygen 报 `argument 'X' of command @param is not found in the argument list`，**必然红灯、没有侥幸**（实测：与是否 `[[maybe_unused]]`、参数个数无关）。两条出路，按该参数要不要被读者感知来选：
  - **补上形参名**：签名里写 `explicit Application(const Application &other)`，文档再写 `@param other`；未使用的形参用 `[[maybe_unused]]` 标注以避开 clang-tidy 的 `unused-parameter`，而不是靠注释掉名字来消警告（注释掉名字等于对消费者隐瞒这个参数）。
  - **删掉该 `@param` 行**：`= default` / `= delete` 特殊成员、以及按 §13.5.1 本就可留白的内部签名走这条——签名无名就不索要文档，二者必须一致。
- **`@tparam` 的名字不在模板形参表里**：同上，且模板形参改名后旧文档不会有任何编译期信号。
- **同一个成员挂两处 `///` 块**（类内声明一份、类外限定定义又一份）：Doxygen 会把两份合并，报 `argument X ... has multiple @param documentation sections` + `too many @param commands ... Found 6 while function has 3 parameters`。契约只挂类内声明（§13.5.1），类外那份删掉或降级成 `//` 实现叙述——留白不告警，重复必告警。
- **同名重载组内形参名互异**：`create(FilesystemOptions opts)` 写 `@param opts`、`create(std::unique_ptr<StorageBackend> backend)` 写 `@param backend`，Doxygen 按**整组**校验文档名，于是每个签名都读到别的重载的形参名，报 `argument 'opts' of command @param is not found in the argument list of ... create(...)` + `too many @param commands`。同组重载要么统一形参名，要么该组一律不写 `@param`、把参数说明并入 `@brief` 散文。连带后果：**文档块必须整体落在 `#ifdef` 门内**——块写在门外而声明被裁掉时，这块文档会漏挂到下一个同名重载上，凭空产生上述冲突（`Storage::create` 组实测）。
- **`void` 函数写 `@return`**：Doxygen 仍会渲染出 Returns 段，读者据此以为存在返回通道。
- **构造函数 / 析构函数写 `@return`**：二者无返回类型，返回值语义由 `@brief` 与 `@note Side-effects` 承担。
- **`@example` / `@code` 缺内容**：`@example` 后面必须有示例源文件名（`examples/demos/` 下的 `<stem>.cpp` 之一），空命令或指向不存在的文件都算——示例链接是文档站的入口，断链等于没有示例。

判据只看**挂注释的那一个成员**：门禁会先把声明串截到该成员的结束处，再取形参表与返回类型。`{` 出现在注释正文里（如「花括号」这类措辞）、行尾块注释 `int /*n*/`、`std::function<void(int)>` 这类把括号写在 `<…>` 内的**数据成员**，都不构成函数签名，不得向其索要 `@param` / `@return`。

- **为什么单列一条**：补文档的动作天然是「单向加东西」——写作者朝必选项补齐，却不会主动删掉多余的。没有反向执法，`@return` 会像装饰一样扩散到 `void` 函数上，`@param` 会残留成改名后的化石。门禁的正反两条合起来才把矩阵钉成双射：必选项不得缺，禁写项不得有。

### 13.6 排版（DOC-R6）

- `@brief` 必须在 `///` 块**首行**。
- 一旦出现命令行（`@param`/`@return`/`@note`/`@warning`/`@tparam`/`@see`/`@deprecated`），其后**不得另起散文段落**：即「空 `///` 行 + 散文」这一形态。命令行描述的**跨行续写**（紧随命令行的 `///` 行，无空行分隔）属合法形态——clang-format 的 `ColumnLimit: 120` 折行正是这一形态，判它违规等于与格式化工具对打。确需补充的段落级信息要么前移到详述，要么并入 `@note`。
- 段落之间用空 `///` 行分隔，禁止把 `///` 之后的内容写在这一行的下一物理行而不带 `///`（那是 DOC-R3 的悬挂形态）。
- **散文里的尖括号必须转义或改写**（`docs` 目标执法）：Doxygen 开着 `MARKDOWN_SUPPORT`，注释正文里的裸尖括号会被当作 HTML 标签解析——`<T>`、`<tt>…` 这类写法报 `unknown command` / `Found unknown HTML parameter` / 未闭合标签，而断掉的标签会让整段详述渲染成空白。四种合法写法任选（均经真 Doxygen 实测消警）：改用反引号（`` `std::vector<T>` ``）、用 HTML 实体（`&lt;T&gt;`）、用反斜杠转义（`\<T\>`）、或换成中文表述（「模板实参 T」）。代码片段一律走 `/// @code` … `/// @endcode`（§13.3），不要在散文里内联尖括号。
- **`#` 开头的字面串必须加反引号或转义**（`docs` 目标执法）：Doxygen 把 `#Word` 读成**显式链接请求**，于是 `#include`、`#ifdef`、色值 `#E01B24` 这类写法报 `explicit link request to 'include' could not be resolved`（色值还会把后面的中文一并吸进链接名）。写 `` `#include` `` 或 `\#include` 即消。
- **反斜杠字面串要写双份**：散文里出现 `\uXXXX` 会被当命令解析，报 `Found unknown command '\uXXXX'`；要表达 JSON 转义序列本身，写 `\\uXXXX`。
- **`@file` 只出现在文件级块**：成员 / 函数注释里提一句「见本头的 `@file` 级注释」会被当真命令读取，报 `the name '…' supplied as the argument in the \file statement is not an input file`。指代文件级说明一律改写成文字（「本头顶部的文件级注释」）。
- **反引号跨度的内容不要以 `.` 开头且紧贴前文**：`` （`.surface()`） ``、`` ：`.background` `` 这类形态会让 Doxygen 的 Markdown 转换产出不成对的 `<tt>`，报 `found </tt> tag without matching <tt>`（实测：去掉跨度起始的点、或让开引号前留一个空格，均可消除）。成员名写作 `Type.field` 或 `field()` 比 `.field` 更明确。同一告警在 `::` 开头且跨度内还含冒号的形态上复现（IPv6 内嵌地址 `::ffff:127.0.0.1`），而只写回环本机地址那一枚 `::1` 不复现——触发点不止「首字符是点」，遇到时按最小 fixture 实测（§13.8）定位，把前导冒号留在跨度外即可消。
- **内联码里含 `*/` 要改用 `<code>` 标签**（`docs` 目标执法）：`` `bytes */1234` `` 这类跨度里出现注释结束标记时，Doxygen 在扫描阶段就把 `*/` 当作当前 `///` 块所继承的 C 块注释的结尾，报 `Found end of C comment inside a '`' block without matching start of the comment`——且它出现在文档构建按 warning 终止的配置里会直接掐断整轮生成。两种改写经实测取舍：拆成多段跨度（`` `bytes ` `` + `` `1234` ``）渲染成带空格的碎片、丢原文；HTML `<code>bytes */1234</code>` 渲染保留原文（星号的十进制数字实体在 code span 内不解码，文档面会显示成字面实体串，不可用）。故此类一律写 `<code>`。
- **散文里不得出现裸的命令行令牌**：`@param`、`@brief`、`@note` 这类字面串写进描述正文时，Doxygen 照样把它解析成**真命令**，于是该行之后的内容被归进这条命令的参数，文档结构错位。指代命令一律加反引号（`` `@param` ``）或写中文（「形参说明行」）。
- **装饰线不要用 `====` / `----` 纯符号行**：Markdown 解析会把它们读成 setext 标题或分隔线，把上一行正文吸进标题层；分节请写 `/// @name 分节名` 或直接用文字。
- **`@ref` / 链接目标必须可达**：指向头文件、类或函数的显式链接写法要能在文档站内解析，断链即 `docs` 目标红灯（`Referenced ... not existing`）。宁可不写链接、只留仓库相对路径文字，也不要留悬空 `@ref`。
- 注释行长受 `.clang-format` 的 `ColumnLimit: 120` 约束，与代码同宽；禁止为了对齐而手工补空格（clang-format 会重排）。

### 13.7 工具链与门禁

- **文档生成**：仓库根 `Doxyfile` 是文档站的唯一配置，`INPUT` **只覆盖 `include/`**（公共 API 面）——`src/` 的实现注释不进文档站，`codespec/` 的 Markdown 也不进（Doxygen 的 Markdown 解析器会在散文里不成对的反引号上报「未闭合 verb」，那与注释规范无关，文档站只承担 API 参考），`third_party/`、`build*/`、`.git/` 在 `EXCLUDE_PATTERNS` 里，`aurora::test_cases` / `aurora::detail` 在 `EXCLUDE_SYMBOLS` 里。生成入口：CMake 选项 `AURORA_BUILD_DOCS=ON` 且本机 `doxygen` 可用时提供 `docs` 目标（doxygen 不在 `PATH` 时由使用者显式传 `AURORA_DOXYGEN_EXECUTABLE=<路径>`，仓库内不写死本机路径，见 §10.5 第 10 条）；两个条件任一不满足则该目标不注册（CI 与无 doxygen 的机器不因此变红，但也不得据此声称文档已验证，见 §13.8）。配置项口径见 [`BUILD_OPTIONS.md`](BUILD_OPTIONS.md)。
- **告警口径：只兜「写了但 Doxygen 读不出」，不兜「必须写」**（`Doxyfile` 的关键取舍）：
  - `WARN_IF_UNDOCUMENTED = NO`——它把「凡被抽取的成员就必须有文档块」当下限，比 §13.5.1 的必写面（public 必写；protected / private / `detail` 可留白，但写了就按 §13.5.1「写则写全」补齐全）宽得多，也与平凡 `= default` 特殊成员的豁免直接冲突。开着它只会诱导「为消警而补零信息套话」，那正是 §13.4 明令禁止的形态。必写面由 `check_doc_comments` 的 `DOC-R4` / `DOC-R5` 守。
  - `WARN_IF_DOC_ERROR = YES`、`WARN_IF_INCOMPLETE_DOC = YES`、`WARN_NO_PARAMDOC = YES`、`WARN_AS_ERROR = YES`——这四项是 `check_doc_comments` 判不了的语义层（命令令牌错位、块未闭合、文档名与签名对不上），只能在真 Doxygen 上暴露，故一律升级为错误。
  - **`WARN_NO_PARAMDOC` 的实测边界（别把它当齐全度门禁）**：最小 fixture 里「只有 `@brief`、一条 `@param` 都没有」的成员在 `WARN_IF_UNDOCUMENTED = NO` 下**不告警**，而「写了 `@param` 但名字对不上签名」必告警。也就是说 Doxygen 只兜「写了但读不出 / 写歪」，兜不住「整条形参说明没写」——后者是 §13.5.2 的齐全度下限，只能由 `check_doc_comments`（`DOC-R5`）执法。据此不得用 `docs` 目标 0 告警来论证齐全度合规。
  - **两套门禁互补、不重叠**：`check_doc_comments` 管形态与齐全度（本机无 doxygen 也能跑，常驻 CTest）；`docs` 目标管 Doxygen 实际解析结果（复验要求见 §13.8，本机无 doxygen 时不得声称已验证）。任一侧单独通过都不构成「注释合规」的结论。
- **形态门禁**：`tools/check/check_doc_comments.py`（CTest `check_doc_comments`）判 §13.1—§13.6 全部规则（`DOC-R1`—`DOC-R8`），退出码 `0` 无违规 / `1` 有违规 / `2` 读取或 CLI 错误。字符串与原始串内容在扫描前被掩掉，故 WGSL/GLSL 源码里的 `@group`、`@binding`、`//` 不会被误判为注释或命令。
- **当前基线**：全仓 `check_doc_comments` 输出 `总计 0 条`、`include/` 与 `src/` 内 `DOC-EXEMPT` 计数为 `0`，真 Doxygen 的 `docs` 目标退 `0` 且告警日志 `build/docs/doxygen_warnings.log` 为空、进程 stderr 亦无任何 `warning:`（含 `ignoring unsupported tag`——`Doxyfile` 里不留当前 Doxygen 版本不认识的标签，此类标签被静默忽略，留着只会让配置与实效漂移）。这三项是「注释规范已落地」的判据，任何新增违规都必须在提交前清零，不得以豁免放行存量之外的新违规。
- **局部自查**：`python tools/check/check_doc_comments.py --rules DOC-R1,DOC-R5 --files include/aurora/state`，改动某个模块时按目录自查，无需跑全仓。
- **豁免写法**：确有不合理判定需要放行时，在被放行行本身或其上 2 行内写 `DOC-EXEMPT: <规则> <原因>`（如 `DOC-EXEMPT: DOC-R5 生成体逐字镜像 08-tooling.md`）；放行整行全部规则用 `DOC-EXEMPT: * <原因>`。豁免必须**逐条**给出、写明原因，不得写空泛措辞，也不得成段批发。
- **为什么需要独立门禁**：clang-format 只管列宽与折行、clang-tidy 只管诊断，两者都不判标记形态与齐全度；Doxygen 只在跑起来时报少量语法告警，且本机常无 doxygen。因此 §13.1—§13.6 的任何一条都可能无声漂移，必须由 `check_doc_comments` 常驻红灯。

### 13.8 整改与复验纪律

- 存量整改按「先形态、后归属、再内容」的顺序推进：先做 §13.1/§13.2 的机械统一（单独一次提交，type 取 §10.3 的 `style`、scope 取 §10.4 的 `docs`），再做 §13.4 的 `//`/`///` 界限重划，最后补 §13.5 的内容缺口。禁止三者混在同一提交里——混提会让 review 无法区分「纯排版」与「语义新增」。
- 补内容缺口时，`@brief`/`@param`/`@return` 的文字**必须来自对实现与调用点的阅读**，不得凭签名猜语义（同 `AGENTS.md` 硬规则 4：不得凭训练记忆假设接口行为）。补不进来的，写 `DOC-EXEMPT` 并在评审里说明，比编造一句废话更有价值。
- **告警根因用最小 fixture 实测，不得凭猜改标记**：Doxygen 的 Markdown/命令解析对形态高度敏感，同一写法在不同上下文（`///<` 尾注 vs `///` 块、跨度前是否紧贴标点）结论可能相反。定位办法：把可疑行原样复制进 `build/` 下一个一次性头（`#include <…>` 缺失不影响抽取），用 `sed` 从 `Doxyfile` 派生一份把 `INPUT` 指向该目录、`OUTPUT_DIRECTORY` / `WARN_LOGFILE` 落在 `build/` 内、`WARN_AS_ERROR = NO` 且 `EXCLUDE_PATTERNS` 清空的配置，跑一次真 Doxygen 读告警。据此写成的规则才可信，fixture 不入库。
- 每轮整改后须依次复验：`check_doc_comments` → `format-check` → 全量构建 → `ctest` 全绿。注释改动同样会破坏编译（把 `///` 写成未闭合、或在 `@code` 块里误触标记），因此「只改注释」不豁免构建验证。
- Doxygen 告警的复验需要真机 `doxygen`：本机缺 `doxygen` 时，只可声明「形态门禁通过」，不可声明「Doxygen 语法已验证」。

---

## 14 字面量语言规范（控制台可读性）

### 14.1 规则

- **LIT-1（阻断）**：**注释之外不得出现中日韩字符**。`include/` `src/` `examples/` `tests/` `tools/` 内 C++/Python 的字符串字面量、字符字面量与 raw string，以及 `cmake/` 与根 `CMakeLists.txt` 的引号参数 / bracket 参数，一律用英文书写；`//`、`///`、`/* */`、Python/CMake `#`、`#[[ ]]` 与 docstring 属文档散文，保持中文不受此限。判定对象是「会离开源码的东西」——字面量经 `Logger`/`AURORA_LOG_RAW`/`Diagnostics`/`AURORA_CHECK`/Inspector/CLI/LSP/CTest 输出抵达控制台，而控制台代码页不受本库控制：GBK（cp936）等窄代码页下 UTF-8 中文串会呈现为问号与方块，同一份文案在不同代码页上结果不同（本仓整改的直接起因是跑门禁脚本时 `UnicodeEncodeError: 'gbk' codec can't encode character`）。注释不会离开源码，故不受限。
- **LIT-2（阻断）**：脚本内 `EXEMPT_FILES` 的文件级白名单条目一旦不再命中任何诊断即判红灯。白名单机制常设、列表默认留空，防止清单腐烂。
- **字体族名照 LIT-1 取 ASCII 原文**：主题标定表里的 `Font::family` 字面量一律写系统字体的英文/拉丁族名（`"Segoe UI Variable Text"`、`"SF Pro Text"`、`"Adwaita Sans"`、`"Noto Sans"`），**不得**为「中文正文该用什么字体」写汉字族名。理由与 LIT-1 同一条链路：族名既进 `FT_Face` 名匹配，也进 `aurora_api.json` 的 `default_expr` 与 LSP hover 文本，代码页一换就匹配不到、读不出来。需要说明「该档在中文环境下的实际观感」时写注释，不写字面量。
- 规则编号 `LIT-1`/`LIT-2` 与 `tools/check/check_no_cjk_literals.py` 的输出编号一一对应；引用本节写 `§14.x` 或 `LIT-n`，不得写行号（`AGENTS.md` 硬规则 11）。

### 14.2 例外：功能必需的中文数据

换成英文会让「被测事实」本身消失的场合，保留原文并就地标记。合法类别只有下表六个标识（门禁只认 `CJK-LITERAL` 令牌、不校验类别名，取错名字靠评审兜底）：

| 标记理由 | 适用 | 典型 |
|:---|:---|:---|
| `cjk-fixture` | 必须为汉字/假名才能成立的断言素材 | 无障碍语义树 Name 断言、IME 组合（preedit/commit）串、CJK 字体排版与 BiDi 用例、UTF-8↔UTF-16 映射、喂给 golden 图像比对的绘制文本 |
| `locale-output` | 中文输出即功能本身 | zh/ja 日期格式化的「年/月/日」 |
| `on-screen-demo` | 只绘进窗口、从不打印的 demo 文案 | `LocalizedString{"拖拽或滚轮…"}` 之类的上屏提示 |
| `shader-source` | 交给 GPU 的着色器源码里的注释 | WGSL/GLSL raw string 内的中文注释 |
| `regex-semantic` / `doc-schema` | Python 工具里充当匹配模式或文档字段名的中文片段 | 识别 `架构 §N` 引用、全角 ``、manual-test 中文字段名 |

标记形态：`// CJK-LITERAL: <类别> - <一句话原因>`（Python 用 `# CJK-LITERAL: …`），写在命中行本身或其上 3 行内；跨行拼接的句子要整句改写，不得留下孤立的 `）`、` 个` 之类残片。**诊断文案不属例外**——那正是控制台输出，一律翻译。

### 14.3 门禁与自查

- **实现**：`tools/check/check_no_cjk_literals.py`（CTest `check_no_cjk_literals`）。注释在扫描前剥离，字符串 / 字符 / raw string、Python docstring 与 CMake 引号 / bracket 参数由各语言词法器区分（C++ 数字分隔符 `60'000` 不误判为字符字面量；CMake 引号内的 `#` 不当注释起点，故 900 余行中文注释零误报）；`--json <path>` 输出机器可读工单，`--files-with-cjk` 给出按文件计数的整改清单。
- **门禁输出必须 ASCII**：违规字面量里的非 ASCII 一律转义成 `\uXXXX` 再打印。门禁日志若乱码，等于门禁不可读。
- **不在扫描面**：`codespec/` 文档正文（中文是本仓文档语言）与 `third_party/`。`cmake/` 与根 `CMakeLists.txt` **在**扫描面内：`aurora_log()` / `add_custom_target(COMMENT)` 的文案进配置与构建控制台，`CACHE` 描述进 cmake-gui 面板，与库内诊断是同一类「会离开源码的文本」（该目录下的中文注释同样放行）。
- **自查**：`python tools/check/check_no_cjk_literals.py --limit 0` 跑全量；整改过程中反复跑并只看自己的文件。新增或修改公共控件的 `.note`/`.description` 时直接写英文，避免先写中文再翻译的往返。

## 15 常见反例速查（AI 协作）

本节是高频错误做法与唯一正确做法的对照表，供写码与评审时逐条扫。左列是在本仓反复出现过的做法，右列是唯一允许的做法；**本表只做定位，不是规范正文**——条文分散在 §1 错误处理、§4.1 统一日志与输出纪律、§5 契约与表达、§6 AI 友好性、§10 提交信息、§13 注释规范、§14 字面量语言规范，以及根目录 `AGENTS.md` 的硬规则与门禁映射表。本表与正文冲突时以正文为准。

| 反例 | 正确做法 |
|:---|:---|
| 凭训练记忆调用「应该有」的 API | 先 `grep` / 查 `aurora_api.json` / 查 `GUIDELINE.md` 配方，找不到就当不存在（§6.11） |
| 顺手把 `protected` 虚回调改 `public`、把私有字段挪区 | 保持改动前的访问区，除非本次语义确实要求（并在说明里写理由，见 `AGENTS.md` 硬规则 9） |
| 用 `#ifdef` 包住整个虚函数/成员**定义** | 定义无条件写、分支放进函数体——否则 Release vtable 悬空引用 |
| `#if` 包住 `AURORA_TEST_CASE` 声明 | 条件编译只能在**用例体内**，声明须无条件可见，否则 `registry_integrity` 单边失踪（§3.1） |
| 测试文件里自己写 `main()` | `main` 由 `tests/framework/test_main.cpp` 唯一提供（§3.1） |
| 用 `std::string_view` 或 `"\x03abc"` 形态的字面量承载含 `\0` 的二进制测试输入 | 两条坑叠加：`std::string_view` 从 `const char*` 构造会在首个 `\0` 截断（长度变成 0 而不是预期字节数），而 `\x` 转义**贪婪吞掉后续十六进制数字**（`"\x03abc"` 是一个越界转义，不是「`0x03` 后跟 `abc`」）。二进制输入一律显式带长度（`std::span<const char>(literal, N - 1)` 形态的helper），并把转义与其后的可打印字节用相邻字面量拼接隔开：`"\x03" "abc"` |
| 在完成回调里写致命断言（`AURORA_TEST_REQUIRE*`） | 回调可能在**析构边界内**派发（如 `~StreamListener` → `close()` → 交付尾批），致命断言抛出的 `CaseAbort` 穿过 `noexcept` 即 `std::terminate`，整条测试进程连带消失、报告里看不见失败原因；回调内只用非致命断言记录失败（[`06-app-platform/088-net-core-4.md`](specification/06-app-platform/088-net-core-4.md#8811-异步流传输streamtransport--streamlistener传输族首件) §8.8.11） |
| 在库同步派发的宿主回调（HTTP 交换钩子的两问）里做无界阻塞 I/O，或让钩子持有同一枚 `Client` 自反馈上报 | 回调只许快、不许抛、不许持有发起它的对象（链 → 钩子 → `Client` → 链是引用环）；要在回调里发起交换就换一枚不挂同一组钩子的客户端，把上报挪到回调之外（§4.1 末段与 [`06-app-platform/088-net-observe-3.md`](specification/06-app-platform/088-net-observe-3.md#8840-交换钩子客户端级登记链与-send-上的短路交付exchangehook--exchangerequestview--exchangeleg--exchangehookregistration) §8.8.40） |
| 把 `ConnectivityMonitor::snapshot()` 或订阅回调当作「发不发这次请求」的闸门 | 链路态只是读者可查询的事实与退避提示，**闸一律在 `NetPolicy` 与能力闸两处**。探测口径与真实路径不等价（服务可只在链路本地可达、VPN 路由在探测面外、容器里读不到拓扑），拿它当闸等于把可交付的请求变成库侧自己发起的失败——那类失败对端不留痕、时间线上看不出根因（[`06-app-platform/088-net-observe-4.md`](specification/06-app-platform/088-net-observe-4.md#8841-链路态监听同步采集腿不对称状态机与变更订阅networkstate--connectivitysource--connectivitychangecause--connectivityfact--connectivitychange--connectivityoptions--connectivitymonitor--connectivityregistration) §8.8.41） |
| 把一次连接失败（`Dns` / `Unreachable` / `Proxy` 一类）记成链路负证、据此判离线 | 负证只能来自探测腿的合格读数；连接失败只触发一次合并采样并把码写进 `last_failure`，且**永不计负证**。`Dns` 同时覆盖 NXDOMAIN 与解析器故障、`Unreachable` 同时覆盖 ECONNREFUSED 与 ENETUNREACH、`Proxy` 覆盖 407 与配置读不到，任一类当负证都会造出假离线（§8.8.41） |
| 新增 `std::cout` / `printf` / `puts` | 走 `AURORA_LOG_*`（stderr）/ `AURORA_LOG_RAW`（stdout 产品输出）/ 测试与工具里的 `AURORA_TEST_PRINTF*`（§4.1） |
| 把 `Authorization` / `Cookie` / 带令牌的查询串原值直接拼进日志、错误 `detail` 或 Inspector JSON | 一律经 `net::present_field` / `net::present_url`：`Secret` 恒折叠且宿主不可放大、`Sensitive` 按 `(导出面 + 键)` 放行、消息体不导出（§4.1、[`06-app-platform/088-net-observe-2.md`](specification/06-app-platform/088-net-observe-2.md#8838-凭据分级脱敏与进程级-exportpolicyexportsurface--fieldclass--两段式呈现) §8.8.38） |
| 字符串字面量里写中文 | 字面量写英文 + ASCII 标点；确属功能必需中文时就地 `CJK-LITERAL: <类别> - <原因>`（§14） |
| 只写 `@brief` 就交差 | 按 §13.5.2「命令必选矩阵」补齐 `@param[in/out]`、`@return`、`@tparam`、枚举项/常量说明 |
| 在代码/文档留 `P0` / `Phase 1` / 旧编号 | 一律改成语义化表述（唯一稳定标识是需求 ID 与文档章节号，见 §11 与 `AGENTS.md` 硬规则 10） |
| 引用本机路径、临时草稿、构建目录 | 只引用随仓库分发的相对路径 + 真实存在的章节锚点（门禁 `check_no_hardcoded_paths`） |
| 改完代码不回写文档 | 按 `AGENTS.md` §3.1 回写列与 [`ARCHITECTURE.md`](ARCHITECTURE.md#15-试行变更落地的端到端流程) §15 的出口判据补齐；文档与运行时冲突时以代码为准并回填文档 |
| 把 demo 当成默认构建目标 | `--target demos` 或按名单独构建（demo 是 `EXCLUDE_FROM_ALL`，见 `AGENTS.md` §3） |

