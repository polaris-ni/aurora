# event 模块人工测试用例

> **文档状态：临时**
> 本文件按固定格式编写，供程序解析：字段顺序、字段名、值域与分隔符均为约定的一部分，见 §1.5。
> 格式规范与首份示例见 `codespec/manual-test/01-core.md`。

## 1 适用范围与约定

### 1.1 被测模块

`event/` —— 输入事件层（6 个公共头），在实测依赖分层中位于 L4。

| 头 | 职责 |
|:---|:---|
| `event.h` | 事件类型定义（鼠标 / 键盘 / 触摸 / 文本输入） |
| `dispatcher.h` | 事件分发：命中测试与冒泡 |
| `focus.h` | 焦点管理、Tab 遍历、焦点作用域（焦点陷阱） |
| `gesture.h` | 手势识别（拖拽 / 双指缩放 / 旋转） |
| `drag_drop.h` | 拖放 |
| `keycode.h` | 键码映射 |

本模块的**人工增益极高**：真实输入设备的行为（按下后移出控件再松开、拖拽跨越控件边界、键盘焦点遍历）无法由程序构造出等价场景——单元测试能喂入合成事件对象，但无法复现「指针被系统捕获后仍把移动事件送回原控件」这类真实链路。

### 1.2 执行载体

复用既有示例程序，不新增载体：

| 载体 | 构建目标 | 用途 |
|:---|:---|:---|
| `examples/demos/demo_event.cpp` | `demo_event` | 点击命中与派发、高频点击 |
| `examples/demos/demo_multitouch.cpp` | `demo_multitouch` | 拖拽路由、指针捕获、多点触控原始流、Tab 焦点遍历 |
| `examples/demos/demo_text_input.cpp` | `demo_text_input` | 主修饰键的文本编辑组合（TC-EVENT-011：⌘A / ⌘C 经系统剪贴板验证） |
| `examples/demos/demo_command_palette.cpp` | `demo_command_palette` | 应用内快捷键注册（TC-EVENT-011：⌘H / ⌘T 触发命令动作） |

两个载体均将观测结果写入 stderr（分类均为 `demo`），因此**判定依赖 stderr 行数**，运行前须重定向。

### 1.3 执行环境

| 项目 | 要求 |
|:---|:---|
| 平台 | Windows 本机（实测环境为 MinGW/GCC + Ninja） |
| 构建 | 库已构建；两个载体为按需目标，不在默认构建内 |
| 终端 | 支持 UTF-8 输出 |
| 分离输出 | 诊断日志写 stderr；判定前须重定向 |
| 指针 | 真实鼠标（触摸板亦可，但拖拽类用例建议用鼠标） |
| 触摸屏 | **仅 TC-EVENT-006 需要**；无多点触控硬件时该用例记 `SKIP` |

**无人值守执行时的输入通道与观测口径**（实测环境为锁定的会话，真实鼠标 / 键盘不可用）：

| 通道 | 能驱动什么 | 不能证明什么 |
|:---|:---|:---|
| 窗口消息（`PostMessage` 的 move / down / up / wheel / key） | 点击、滚轮、拖拽——消息直达 `Win32Host` 的 wndproc → `on_mouse` → `EventDispatcher`，与物理输入共用同一条派发链；`Shift+Tab` 一类**组合键也可用投递键构造**（修饰态随消息队列推进，不再在派发时刻采样物理按键，见 `specification/05-event-navigation.md` §2.2） | 不经系统输入队列与 OS 捕获（`SetCapture`），故高频点击的 OS 侧合并 / 丢弃、以及「越出窗口仍被系统送回 Move」须另由代码走读佐证；投递键也**不覆盖前台语义**——修饰键只在持有键盘焦点的那个窗口内计数，故「别的窗口上物理按住的 Ctrl」与系统级 chord 抢注两类断言仍须真键盘 + 真前台 |
| 进程内注入（`build/aurora_e2e_client.exe --port <n>` 的 `tap` / `drag` / `scroll` / `text`，载体须以 `AURORA_INSPECTOR_PORT` 启动且构建时开 `AURORA_BUILD_INSPECTOR_SERVER`） | 以目标控件中心为原点的一次完整 按下→移动→松开 序列，可跨控件边界派发 | 一次调用只含**一个** Move，不产出连续拖动；注入后需等 ≥2 s 让只绘帧落地 |
| 像素（`PrintWindow` 抓帧） | 控件底色 / 文本带的位置与差异计数；**焦点落点**——持有焦点且焦点既非指针到达也非作用域入口落点的控件由基类在其盒外 2–4 dp 环带画出焦点环（`Widget::focus_ring_shown()` = `is_focused()` ∧ `wants_focus_ring()` ∧ `focus_arrival() != FocusArrival::Pointer` ∧ `focus_arrival() != FocusArrival::ScopeEntry`，见 `specification/05-event-navigation.md` §4.4），故可用「盒外环带内相对未获焦帧新增的染色像素数 + 内缩中心不染色」判为空环外显（TC-EVENT-007 即此判据，其执行时环尚无条件绘制）。判据**不得锁定色相**：环色由主题命名令牌 `focus.ring` 决定，浅色主题为纯黑、深色主题为纯白，与页面底色仅差 alpha 的情况也存在（Headless 帧底为全透明黑），故须按 RGBA 四通道差分而非「蓝主导」筛 | 环本身不给出「焦点在第几个停点」这类序关系；**指针点击后与弹层作用域入口落点的焦点无环**（键盘 Tab / 显式程序化聚焦才出环），故「有无环」不等价于「有无焦点」，指针路径的焦点落点只以 `/api/tree` 里带 `focused: true` 的节点为准。`TextInput` 关闭了基类环（自带 Fluent 聚焦边框），对其不能用「有无环」判焦点 |

### 1.4 用例编号规则

格式 `TC-<模块段>-<三位序号>`，自 001 起连续编号。
模块段为**模块目录名的大写形式**（`core` → `CORE`、`i18n` → `I18N`；取 `include/aurora/` 下的模块目录名，本目录文件名前缀 `NN-` 是文档序号、不计入模块段，如 `01-core.md` → `CORE`），**不得自创缩写**——目录名含数字时数字原样保留，故正则为 `^TC-[A-Z0-9]+-\d{3}$`。
本模块目录名 `event`，即 `TC-EVENT-001` 起。序号在本模块内唯一且**不复用**；用例被删除后其编号作废，新用例取下一个可用序号。
用例在文档中**按编号升序声明**——该顺序即默认执行顺序，也是依赖列表排序的依据（见 §1.5）。

### 1.5 用例字段清单与格式规范

每条用例由**六个固定字段**组成，排布于同一张 Markdown 表格内。**字段顺序固定、字段名一字不差、每字段独占一行、单元格内不换行**（需要多条内容时用 `<br>` 分隔）：

| 序号 | 字段 | 格式 | 正则约束 | 说明 |
|:--:|:---|:---|:---|:---|
| 1 | 用例编号 | 单行 | `^TC-[A-Z0-9]+-\d{3}$` | 模块内唯一且不复用 |
| 2 | 测试目的 | 单行 | 自由文本 | 一句话，指向**单一**验证目标 |
| 3 | 前置条件 | 单行 | 自由文本 | 只描述**环境状态**；「必须先执行某用例」属依赖用例字段，不在此重复 |
| 4 | 依赖用例 | 单行 | `^无$` 或 `^TC-[A-Z0-9]+-\d{3}(, TC-[A-Z0-9]+-\d{3})*$` | 见下方规范 |
| 5 | 操作步骤 | 条目列表 | 每条目以 `^\d+\. ` 开头，条目间以 `<br>` 分隔 | 自 1 起连续编号 |
| 6 | 预期结果 | 条目列表 | 同操作步骤；编号是步骤号的**子集** | 见 §1.6 |

**依赖用例字段规范（四条硬性要求）：**

1. 无依赖时**必须**写 `无`，不得留空、不得写 `-`、`N/A`、`none` 等变体。
2. 有依赖时写**用例编号全称**（含模块段），不写省略形式；跨模块依赖同样写全称。
3. 多项依赖以**半角逗号加一个空格**（`, `）分隔；逗号前后不得出现空格以外的字符。
4. 多项依赖的**排列顺序即依赖先后**——先决者在前。因用例按编号升序声明，等价于按被依赖用例的**编号升序**排列。

**模块级约定**：本模块两个载体的构建步骤统一置于 `TC-EVENT-001` 的步骤 1（该步骤一次构建两个目标）；其余用例不在步骤中重复构建，而是通过依赖用例字段间接依赖其产出的已构建载体。

**为什么必须统一格式**：本文件由 `tools/check/check_manual_test_format.py` 解析守护（CTest 用例 `check_manual_test_format`，校验字段名与顺序、取值域、依赖拓扑、步骤-预期同号映射与执行记录表格式）。上述约定使每个字段可用**单条正则**校验，无需自然语言推断。

### 1.6 操作步骤与预期结果编号规则

**预期结果与操作步骤同号一一对应**：`预期结果 N` 即「步骤 N 的对应结果」。

1. 预期结果的序号**等于**其对应步骤的序号，两者严格相等——不得因省略而重排、压缩或重新连续编号。
2. 纯执行步骤**不产生预期结果**，其序号在预期结果列表中直接跳过。
3. 故预期结果的序号**不要求连续**，条数也无需等于步骤数。
4. 步骤列表中，纯执行步骤在文本末尾标注「（纯执行，无预期结果）」，供与预期结果列表逐号对照。

示例：某用例有步骤 1、2、3、4，其中步骤 3 为纯执行步骤，则该用例的预期结果共 3 条，编号为 1、2、4。

**该规则解决的问题**：执行者按步骤顺序推进时，编号本身即是映射关系，无需自行推断「这条预期结果对应哪一步」；执行记录可借步骤号精确落到失败点。

### 1.7 判定与记录

| 结果 | 含义 |
|:---|:---|
| PASS | 全部非空预期结果均满足 |
| FAIL | 任一非空预期结果不满足；须在记录表登记该预期结果对应的**步骤号**、实际现象与缺陷编号 |
| BLOCKED | 前置条件无法满足（如载体构建失败），未开始执行 |
| SKIP | 主动判定不适用于本环境（如被测平台与用例限定平台不符） |

输出中含**时间戳、线程 id、行号**的字段属可变部分，判定时只核对格式与是否出现，不比对具体值。

**执行记录表格式**（列顺序固定）：

| 列 | 格式 | 允许值 / 正则 |
|:---|:---|:---|
| 用例编号 | 单行 | 与 §2 用例编号一致 |
| 执行日期 | 单行 | `^\d{4}-\d{2}-\d{2}$` |
| 执行人 | 单行 | 自由文本 |
| 结果 | 单行 | `PASS` / `FAIL` / `BLOCKED` / `SKIP` |
| 失败步骤号 | 单行 | 留空（未失败或未执行），或 `^\d+(, \d+)*$`（多个以半角逗号加一个空格分隔） |
| 实际现象 | 单行 | 自由文本 |
| 缺陷编号 | 单行 | 留空或缺陷单号 |
| 备注 | 单行 | 自由文本 |

未执行的取值一律**留空单元格**，不写 `-`、`TBD`、`N/A` 等占位符。

### 1.8 覆盖取舍

本模块按「人工判定是否优于程序判定」取舍。

**纳入人工测试的子域**：

| 子域 | 人工判定优于程序判定的原因 |
|:---|:---|
| 指针捕获 | 「按住后移出控件、松开在原位」这一链路把「事件仍回到原控件」与「事件转投新命中控件」两种实现区分开来，合成事件无法复现 |
| 多指针独立路由 | 多根手指同时作用于不同控件时的隔离性，需真实多触点 |
| 高频派发完整性 | 是否存在丢事件或重复派发，需真实输入速率 |
| 焦点遍历顺序 | 是否与视觉顺序一致属人因判断，程序只能断言遍历集合 |
| 键码表稳定性 | 枚举取值不得在版本间漂移，跨运行一致是必要条件 |

**不纳入人工测试的头及其理由**：

| 头 | 理由 | 已有覆盖 |
|:---|:---|:---|
| `event.h` | 事件对象为纯数据结构，字段与取值可穷举断言 | `utest_event` |
| `dispatcher.h` | 分发顺序、冒泡与拦截为确定性逻辑 | `utest_dispatcher` `itest_keyboard_nav` `itest_context_menu_tooltip` |
| `focus.h` | 焦点状态机与作用域栈为确定性逻辑；其**遍历顺序的合理性**由 TC-EVENT-007 覆盖 | `utest_focus` `itest_text_focus` |
| `gesture.h` | 识别器输出为数值（缩放比例、旋转弧度、位移、主轴锁定），程序判定更精确 | `utest_gesture` |
| `drag_drop.h` | 拖放数据传递为确定性流程 | `utest_drag_drop` |
| `keycode.h` | 键码映射表为静态查表 | `utest_keycode` |

## 2 用例清单

### 2.1 载体基线

#### TC-EVENT-001 载体构建与启动基线

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-001 |
| 测试目的 | 确认本模块两个载体均可构建、启动并正常显示窗口，为后续用例提供基线 |
| 前置条件 | 位于仓库根目录；`build/` 已完成 CMake 配置；本机工具链可用 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 构建载体：`cmake --build build --target demo_event demo_multitouch`（纯执行，无预期结果）<br>2. 启动 `./build/demo_event.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>3. 查看窗口标题栏文本<br>4. 查看 `err.txt` 的内容与行数<br>5. 关闭窗口并记录进程退出码<br>6. 以同法启动 `./build/demo_multitouch.exe`，查看其窗口标题与 `err.txt` |
| 预期结果 | 3. 标题为 `Event · Aurora Demo`<br>4. 恰 1 行，级别为 `INF`，消息含 `[run_demo] window shown: Event · Aurora Demo`；此时**尚不含**任何点击或拖拽日志<br>5. 退出码为 0，`err.txt` 中无 `ERR` 或 `FTL` 级日志<br>6. `demo_multitouch` 标题为 `Multi-Touch · Aurora Demo`，`err.txt` 同为恰 1 行 `INF` 级 `[run_demo] window shown: Multi-Touch · Aurora Demo` |

### 2.2 指针事件与命中

#### TC-EVENT-002 点击派发到命中控件，落空不触发

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-002 |
| 测试目的 | 验证事件按命中测试派发到目标控件，且点击空白区域不会误触发该控件回调 |
| 前置条件 | 载体 `demo_event` 已构建成功；当前目录可写；鼠标可用 |
| 依赖用例 | TC-EVENT-001 |
| 操作步骤 | 1. 启动 `./build/demo_event.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 在窗口内标注 `clickable area` 的方块中央单击一次（纯执行，无预期结果）<br>3. 查看 `err.txt` 中新增行的分类与消息<br>4. 在方块之外、卡片之内的空白处单击一次（纯执行，无预期结果）<br>5. 再次查看 `err.txt` 的行数变化<br>6. 读取窗口内 `KeyCode::Enter =` 行的内容 |
| 预期结果 | 3. 新增恰 1 行，级别为 `INF`，分类为 `demo`，消息含 `[event] clicked (MouseEvent dispatched to this widget)`<br>5. 行数与步骤 3 之后保持一致，**无新增**（点击落空不触发该控件回调）<br>6. 显示 `KeyCode::Enter = ` 后接一个十进制非负整数；该值与 `include/aurora/event/keycode.h` 中 `KeyCode::Enter` 的枚举声明一致 |

#### TC-EVENT-003 拖拽在按下控件内持续触发，且不溢出到其他控件

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-003 |
| 测试目的 | 验证拖拽回调绑定在按下时的命中控件上，拖动过程中不转投相邻控件 |
| 前置条件 | 载体 `demo_multitouch` 已构建成功；鼠标可用；两个拖拽方块均可见 |
| 依赖用例 | TC-EVENT-001 |
| 操作步骤 | 1. 启动 `./build/demo_multitouch.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 在 `Drag me A` 方块中央按下左键，保持按住水平拖动约 100 像素，然后松开（纯执行，无预期结果）<br>3. 查看 `err.txt` 中 `[drag]` 行的内容与所属标识<br>4. 在 `Drag me B` 方块上重复一次同样的拖动（纯执行，无预期结果）<br>5. 查看 `err.txt` 中新增的 `[drag]` 行 |
| 预期结果 | 3. 出现若干条 `[drag] A`（拖动过程中**持续**产出，非仅按下或松开时各一条），且**不含** `[drag] B`<br>5. 新增行全部为 `[drag] B`，不含 `[drag] A`（每次拖拽仅归属按下时命中的控件） |

#### TC-EVENT-004 按住后移出控件，松开前事件仍回到原控件

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-004 |
| 测试目的 | 验证拖拽期间指针被捕获：光标离开按下控件后，移动事件仍送回原控件直至松开 |
| 前置条件 | 载体 `demo_multitouch` 已构建成功；鼠标可用；窗口可移出屏幕边缘或以其他窗口覆盖 |
| 依赖用例 | TC-EVENT-001, TC-EVENT-003 |
| 操作步骤 | 1. 启动 `./build/demo_multitouch.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 在 `Drag me A` 上按下左键，保持按住把光标移到 `Drag me B` 上方（纯执行，无预期结果）<br>3. 查看 `err.txt` 中此时的 `[drag]` 行<br>4. 继续按住并把光标移出窗口客户区之外，再移动若干像素（纯执行，无预期结果）<br>5. 查看 `err.txt` 中此时的 `[drag]` 行数量变化<br>6. 松开左键，再移动鼠标若干像素，查看 `err.txt` |
| 预期结果 | 3. 仍为 `[drag] A`，**未切换**为 `[drag] B`（捕获期间事件不按当前位置重新命中）<br>5. 行数继续增长（光标已在控件之外，仍持续收到移动事件），证明捕获生效<br>6. 松手后移动鼠标**不再产生**新的 `[drag]` 行 |

### 2.3 高频派发

#### TC-EVENT-005 高频点击不重复派发，丢失率可接受

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-005 |
| 测试目的 | 验证快速连续点击下事件不重复派发，且丢失率在可接受范围内 |
| 前置条件 | 载体 `demo_event` 已构建成功；鼠标可用；可辨认点击次数 |
| 依赖用例 | TC-EVENT-001, TC-EVENT-002 |
| 操作步骤 | 1. 启动 `./build/demo_event.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 在 `clickable area` 方块内以约每秒 5 次的节奏连续点击 20 次（纯执行，无预期结果）<br>3. 统计 `err.txt` 中 `[event] clicked` 的行数<br>4. 计算行数与实际点击次数之差 |
| 预期结果 | 3. 行数**不多于**实际点击次数（无重复派发）<br>4. 丢失次数不超过实际点击次数的 10%；超过则 FAIL（记录实际点击次数与行数） |

### 2.4 多点触控

#### TC-EVENT-006 多指并发路由与原始流触点计数

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-006 |
| 测试目的 | 验证触摸原始流交付的触点数量与活跃数与实际相符，且多指作用于不同控件时各自独立 |
| 前置条件 | 载体 `demo_multitouch` 已构建成功；**需多点触控硬件**，无该硬件时记 `SKIP` |
| 依赖用例 | TC-EVENT-001 |
| 操作步骤 | 1. 启动 `./build/demo_multitouch.exe 1> out.txt 2> err.txt`（纯执行，无预期结果）<br>2. 单指触摸 `Raw stream listener` 区域并保持，查看 `err.txt` 中 `[multitouch]` 行<br>3. 在保持第一指的同时，第二指触摸同一区域，再次查看<br>4. 抬起第二指，再次查看<br>5. 全部抬起后再查看 |
| 预期结果 | 2. 出现 `[multitouch] points=` 后接触点数的行，此时 ` active=` 为 1<br>3. 新行的触点数与活跃数均变为 2<br>4. 新行的活跃数回落到 1<br>5. 不再产生新行（或 `active=` 为 0），且期间无 `ERR` / `FTL` 级日志 |

### 2.5 焦点遍历

#### TC-EVENT-007 Tab 焦点遍历顺序与视觉顺序一致

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-007 |
| 测试目的 | 验证键盘焦点遍历顺序符合视觉排布，且遍历完整、不重复 |
| 前置条件 | 载体 `demo_multitouch` 已构建成功；键盘可用 |
| 依赖用例 | TC-EVENT-001 |
| 操作步骤 | 1. 启动 `./build/demo_multitouch.exe`（纯执行，无预期结果）<br>2. 反复按 `Tab` 键，逐个记录焦点依次落在哪些控件上（纯执行，无预期结果）<br>3. 对照窗口的视觉排布，核对遍历顺序<br>4. 继续按 `Tab` 直至回到起始控件，统计遍历一轮经过的控件数量<br>5. 按 `Shift+Tab` 若干次，记录反向遍历顺序 |
| 预期结果 | 3. 遍历顺序与视觉顺序一致：先落在 `Drag me A`，再 `Drag me B`，最后 `Raw stream listener`；不出现跳序<br>4. 一轮经过的控件数量等于窗口内可聚焦控件总数（无跳过、无重复进入同一控件）<br>5. 反向遍历顺序与正向相反，且不跳过任何控件 |

### 2.6 Alt 组合派发（Win32 `WM_SYSKEY*`）

#### TC-EVENT-008 Alt+字母进入派发链且修饰位带 Alt

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-008 |
| 测试目的 | 验证 Win32 宿主把 `WM_SYSKEY*`（按住 Alt 期间的按键）与常规键同路送进派发链，且修饰态推进早于派发 |
| 前置条件 | 探针 `aurora_verify_win32_syskey` 已构建（`cmake -S . -B build-verify -DAURORA_BACKEND_WIN32=ON -DAURORA_BUILD_VERIFY_TOOLS=ON`，再 `--target aurora_verify_win32_syskey`）；控制台会话已解锁且活动 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 运行 `build-verify/aurora_verify_win32_syskey.exe`（纯执行，无预期结果）<br>2. 记录 stdout 中全部 `[PASS]` / `[FAIL]` / `[SKIP]` 行（纯执行，无预期结果）<br>3. 逐行核对下列判据：Alt 组合进派发链、Alt 自身不派发、F10 不派发、释放阶段亦派发<br>4. 核对「消费态路径可达」一行：处理器在消费开关打开时仍看到了 Alt+F4 事件<br>5. 确认「消费即止 / 未消费回落」那一对为 `[SKIP]` 行且附有成因说明，而非 `[PASS]`<br>6. 记录进程退出码 |
| 预期结果 | 3. `WM_SYSKEYDOWN(Alt+A)` 恰好送达处理器一条 `KeyEvent`，`action` 为 `KeyAction::Down`、`key` 为 `KeyCode::A`；`WM_SYSKEYUP` 同样送达一条且 `action` 为 `KeyAction::Up`<br>4. `WM_SYSKEYDOWN(VK_MENU)` 送达 0 条 `KeyEvent`（Alt 自身是纯修饰语义），但紧随其后注入的字母事件仍带 `ModifierKey::Alt` 位——若修饰态未提前推进，该位会缺失；`WM_SYSKEYDOWN(VK_F10)` 同样送达 0 条（系统菜单键归系统语义）<br>5. 该行必须**是** `[SKIP]`：若它显示 `[PASS]`，说明判据被换成了注入通道下恒真的空转断言，等于没验<br>6. 全部自动段断言通过时退出码为 0 |

> **判据说明（实测结论）**：消费 / 未消费的区分**不用** `handle_syskey` 的返回值——
> `DefWindowProcA` 对 `WM_SYSKEYDOWN` 本就返回 0（它只把 accelerator 查一遍，无匹配即返回 0），
> 无区分力。改用下游的 `WM_SYSCOMMAND` 作机器证据（窗口子类记录）也**只能走真键盘**：
> `DefWindowProcA` 判「此刻是否按住 Alt」读的是 `GetKeyState(VK_MENU)` 这一**物理**态，
> `SendMessage` 注入只改消息流、不改物理键态。裸 Win32 对照实测（不经 Aurora、直接
> `DefWindowProcA`）证实注入 Alt+F4 / Alt+Space / Alt+Enter 一个 `WM_SYSCOMMAND` 都不产生。
> 故探针自动段对这一对如实记 `SKIP`（并附上述成因），该语义由 `TC-EVENT-009` 的人工段验收。

#### TC-EVENT-009 Alt+F4 未消费时关窗、消费时不关窗

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-009 |
| 测试目的 | 验证 `WM_SYSKEY*` 的「消费即止、未消费回落 `DefWindowProcA`」在真机上成立：系统默认行为不被无条件掐死，也不会被无条件吞掉 |
| 前置条件 | 探针 `aurora_verify_win32_syskey` 已构建；控制台会话已解锁且活动 |
| 依赖用例 | TC-EVENT-008 |
| 操作步骤 | 1. 运行 `build-verify/aurora_verify_win32_syskey.exe --interactive`，自动段跑完后进入人工段（纯执行，无预期结果）<br>2. 探针提示 `Step 1 (unconsumed path)` 时，在**探针窗口**上按 `Alt+F4`（纯执行，无预期结果）<br>3. 等待最多 30s，观察探针输出的该段判定行<br>4. 探针提示 `Step 2 (consumed path)` 时，再在探针窗口上按一次 `Alt+F4`（纯执行，无预期结果）<br>5. 等待最多 30s，观察该段判定行<br>6. 记录进程退出码 |
| 预期结果 | 3. 未消费段判「`SC_CLOSE` 已到达系统」为 `[PASS]`：探针窗口**不会**真的关闭（子类拦下 `WM_SYSCOMMAND` 不交回）<br>5. 消费段的两行均为 `[PASS]`：处理器看到了事件、且**未**出现 `SC_CLOSE`<br>6. 两段均通过时退出码为 0 |

> 人工段由探针的窗口子类**自动判读** `WM_SYSCOMMAND(SC_CLOSE)`：子类记录但不交回，因此「关窗」
> 不会真的发生，操作者按错一次也不必重跑。若某段判 `[FAIL]`，先排除环境因素——锁屏会话不投递
> 键盘输入、探针窗口未获焦点都会让 `SC_CLOSE` 收不到。
>
> **载体可用性已实测（2026-10-03）**：`--interactive` 此前**被静默跳过**——输出停在
> `Skipping the interactive stage` 且退出码 0，按本用例文档跑会得出「自动段全绿」的假通过。
> 根因是探针 argv 入口把声明表交给 `cli::parse` 时传的是函数返回的**临时量**，`parse` 返回即销毁，
> 17 份探针读 `--interactive` 全部读到已释放内存（详见 `CHANGELOG.md` 同版本 `Fixed` 段与
> `specification/09-cli.md` §8.4）。已改走 `cli::parse_owned` 并加单测钉住。修复后实测：
> `--interactive` 确实进入人工段并打出 `Step 1 (unconsumed path)` 提示；因执行时无人按 `Alt+F4`，
> 两段判据在 30s 超时后如实报 `[FAIL]`——**这正是判据在正常工作的表现**（不是回归）。
> 故本用例**不得**在未按 `Alt+F4` 的情况下记 PASS。

#### TC-EVENT-010 窗口激活期间切换 NumLock，快捷键与小键盘导航档即时跟随

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-010 |
| 测试目的 | 验证锁定态修饰位在真机上随消息流推进：激活期间切换 NumLock 后，应用级快捷键仍命中、小键盘导航档的语义随之改变 |
| 前置条件 | 载体 `demo_command_palette` 已构建成功；窗口处于前台激活状态；键盘带 NumLock 键 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 启动 `./build/demo_command_palette.exe`，保持窗口在前台（纯执行，无预期结果）<br>2. 按一次 `Ctrl+Shift+P` 打开命令面板，关闭面板<br>3. 按一次 `NumLock` 切到开启档（纯执行，无预期结果）<br>4. 不切换焦点、再按一次 `Ctrl+Shift+P`<br>5. 按一次小键盘 `Home` 键（`VK_NUMLOCK` 开启时其上档为导航档），观察焦点落点<br>6. 按一次 `NumLock` 切回关闭档（纯执行，无预期结果）<br>7. 按一次小键盘 `1` 键，观察输入的字符 |
| 预期结果 | 2. 命令面板打开，作为步骤 4 的对照：同一组合在未切档时即已命中<br>4. 命令面板打开——`KeyCombo::matches` 只比可按住的位，事件上的锁定态位被屏蔽，故 `NumLock` 开着不影响命中<br>5. 焦点落到导航目标；该位随消息流推进，不停留在激活时刻的播种值<br>7. 输入字符为 `1`（NumLock 关闭档），即小键盘数字档随锁定态改变 |

### 2.7 主修饰键组合（macOS）

#### TC-EVENT-011 macOS 主修饰键驱动应用内组合键与文本编辑

| 项目 | 内容 |
|:---|:---|
| 用例编号 | TC-EVENT-011 |
| 测试目的 | 验证应用内快捷键与文本编辑组合键按平台主修饰键命中：macOS 上 ⌘ 触发以 `Control` 申报的命令动作与 ⌘A / ⌘C 编辑判定，动作恰触发一次且物理 Ctrl 与 ⌘ 同解 |
| 前置条件 | macOS 真机（物理 ⌘ 键可用）；终端可执行 `pbpaste`；两个载体已构建；当前目录可写 |
| 依赖用例 | 无 |
| 操作步骤 | 1. 构建载体：`cmake --build build --target demo_text_input demo_command_palette`（纯执行，无预期结果）<br>2. 启动 `./build/demo_text_input`（纯执行，无预期结果）<br>3. 点击预填 `Ada Lovelace` 的第二个输入框使其获得焦点（纯执行，无预期结果）<br>4. 按一次 ⌘A 全选，再按一次 ⌘C 复制，随后关闭窗口（纯执行，无预期结果）<br>5. 在终端执行 `pbpaste` 并比对输出<br>6. 启动 `./build/demo_command_palette`，窗口保持前台（纯执行，无预期结果）<br>7. 按一次 ⌘H，观察状态卡片文本<br>8. 按一次 ⌘T，观察状态卡片文本<br>9. 按一次**物理 Ctrl+H**，观察状态卡片文本<br>10. 按一次 ⌘K，观察命令面板；按 Esc 关闭 |
| 预期结果 | 5. 输出恰为 `Ada Lovelace`（⌘A 全选 + ⌘C 复制把选区写进了系统剪贴板）<br>7. 状态卡片文本变为 `Executed: Say Hello`（以 `ModifierKey::Control` 申报的命令快捷键由 ⌘H 命中）<br>8. 文本变为 `Executed: Invert Theme`（单次按键动作恰触发一次，不重复叠加）<br>9. 文本回到 `Executed: Say Hello`（折叠把物理 Ctrl 与 ⌘ 折到同一枚主修饰键位，两者同解）<br>10. 面板打开；Esc 后关闭，运行期间无 `ERR` / `FTL` 级日志 |

## 3 执行记录表

| 用例编号 | 执行日期 | 执行人 | 结果 | 失败步骤号 | 实际现象 | 缺陷编号 | 备注 |
|:---|:---|:---|:---|:---|:---|:---|:---|
| TC-EVENT-001 | 2026-09-26 | Qoder Agent | PASS | | 步骤 3：标题 `Event · Aurora Demo`（客户区 780×570 物理像素）；步骤 4：`err.txt` 恰 1 行 `INF` 级 `[run_demo] window shown: Event · Aurora Demo(close window to exit)`，无点击 / 拖拽日志；步骤 5：退出码 0，`ERR`+`FTL` 0 行；步骤 6：`demo_multitouch` 标题 `Multi-Touch · Aurora Demo`（客户区 930×690），同为恰 1 行 `INF` 级 window shown，退出码 0 | | 客户区像素为 150% DPI 下的物理值，对应 520×380 与 620×460 dp；两载体均按 §1.3 的窗口消息通道执行 |
| TC-EVENT-002 | 2026-09-26 | Qoder Agent | PASS | | 步骤 3：单击方块中心（客户区 px 254,202）后 `clicked` 行新增恰 1，整行为 `INF`+分类 `demo`+`[event] clicked (MouseEvent dispatched to this widget)`，源位置标注 `demo_event.cpp:15`；步骤 5：改击方块右侧空白 (528,202) 与方块下方空白（卡片内、掩码盒外）各一次，新增均 0；步骤 6：控件树读出 `KeyCode::Enter = 38`，与 `keycode.h` 隐式序号推导（Unknown=0，A–Z=1..26，D0–D9=27..36，Escape=37，Enter=38）一致 | | 方块与卡片位置由帧内底色掩码求得（方块包络 21,130..488,274，卡片 2,30..777,566）；另以进程内注入 `tap path=0/2` 做通道对照，同样新增恰 1 行且无重复 |
| TC-EVENT-003 | 2026-09-26 | Qoder Agent | PASS | | 步骤 2/3：在 A 中心 (141,185) 按住左键右移 150px（12 步投递）→ 新增 24 条 `[drag] A`、0 条 B，即拖动过程中持续产出而非按下/松开各一条；步骤 4/5：在 B 中心 (391,220) 重复同样拖动 → 新增 24 条全部 `[drag] B`、0 条 A | | 两个拖拽盒位置按修饰底色掩码包络确定（A 22,60..260,310；B 272,130..510,310），每投递一个 Move 得 2 条回调日志 |
| TC-EVENT-004 | 2026-09-26 | Qoder Agent | PASS | | 步骤 3：按住 A 后分 8 步把坐标移到 B 盒内（x 141→391）→ 区间新增 16 条全部 `[drag] A`，未切换为 B；步骤 5：继续按住并把坐标移出客户区 4 个位置 (1252,185)、(1252,946)、(-200,-300)、(70,-100) → 再新增 8 条仍全为 A，说明指针已在控件与客户区之外仍持续收到 Move；步骤 6：松开左键后再移动 3 次 → 新增 0 条 | | 本通道证明的是框架侧捕获语义（事件按按下时命中的控件路由，不按当前位置重命中）；宿主在按下时调用 `SetCapture`（`src/aurora/window/win32_host.cpp:367`）保证 OS 真把越界 Move 送回，属代码走读佐证，不由投递消息证明 |
| TC-EVENT-005 | 2026-09-26 | Qoder Agent | PASS | | 步骤 2/3：以 200ms 节拍连发 20 次 down/up，实测用时 4.02 秒（4.97 次/秒，符合约每秒 5 次）→ `clicked` 新增 20 行；步骤 4：重复派发 0 次、丢失 0 次（丢失率 0% ≤ 10%）；对照轮把节奏加倍（20 次 / 2.02 秒 = 9.9 次/秒）→ 新增仍为 20，重复 0 | | 锁屏会话下真实鼠标不可用（`SendInput` 被静默丢弃），故按 §1.3 的窗口消息通道连发：它覆盖派发与去重路径，但不经系统输入队列，OS 侧的按键合并与丢弃不在本用例证明范围内 |
| TC-EVENT-006 | 2026-09-26 | Qoder Agent | SKIP | | 本机 `GetSystemMetrics(SM_DIGITIZER) = 0`（无数字化器 / 触摸屏），`SM_MAXIMUMTOUCHES = 10` 只是系统对指针设备的虚拟报告，无法产生真实两指并发流；用例未开始执行 | | 按 §1.3「无多点触控硬件时记 SKIP」处置；`touch()` 修饰器与 `TouchEvent` 的触点计数语义已有合成事件单测覆盖（`tests/unit/utest_event.cpp`、`tests/unit/utest_dispatcher.cpp`、`tests/unit/utest_gesture.cpp`），本用例只补真机多指这一层 |
| TC-EVENT-007 | 2026-09-28 | Qoder Agent | PASS | | 解锁会话用真实 `SendInput`（`VK_TAB` / `Shift+VK_TAB` 扫描码）复跑，焦点落点同时由 `/api/tree` 的 `focused` 标记与像素焦点环两路读出。步骤 2/3：起始无焦点，正向连按 12 次得循环序列 `Button@/0/2/0 → Button@/0/2/2 → Button@/0/4 → Button@/0/2/0 → …`（每 3 次回卷一轮），首个停点即 `Drag me A`（`/0/2/0`），随后 `Drag me B`（`/0/2/2`）、`Raw stream listener`（`/0/4`），相对顺序与视觉排布一致、无跳序；步骤 4：一轮恰经过 3 个不同停点、无重复，3 等于该载体内交互控件总数（上一轮的 12 个停点里混入的 3 个布局容器、1 个标题、3 个空名间隔件与 2 段说明文本已全部退出 Tab 序）；步骤 5：`Shift+Tab` 连按 6 次得 `Button@/0/2/2 → Button@/0/2/0 → Button@/0/4 → …`，与正向序列严格互逆且不跳过；焦点可视化：焦点落在 `/0/2/0` 后新帧的蓝染色像素净增 425，其外接盒 (22,132)-(266,316) 即该按钮盒外扩环带，把盒外 4 dp 再内缩一圈的中心区蓝染色为 0，判为空心环（环带 2–4 dp、不压控件自身边缘像素） | | 本条由 FAIL 改判 PASS 的前提是契约已定并落地：**Tab 停点按控件类型分级默认**——`Widget::wants_focus()` 基类返回 `true`（自定义/交互控件零声明即键盘可达），只有纯布局容器（`Container` / `SingleChild`）与纯展示件（`Text` / `Divider` / `Spacer` / `RichText` 等 11 类）覆写为 `has_input_semantics()`，即挂上点击 / 手势 / 上下文菜单 / 滚动 / 键盘认领时才重新成为停点，谓词动态、不按类型一刀切；`focusable()` 改为纯宿主否决位（`false` 一票否决，`true` 只代表未否决）。判据链见 `specification/05-event-navigation.md` §4.2，回归 `utest_focus.wants_focus_tiered_defaults` / `utest_focus.tab_cycle_hits_only_interactive_controls`。焦点环为基类统一绘制（`specification/05-event-navigation.md` §4.4），`on_focus_change` 同时 `mark_needs_paint()`，`TextInput` 经 `wants_focus_ring()` 关闭基类环以免与自带 Fluent 聚焦边框双环；回归 `utest_focus_ring` 两条。载体 `examples/demos/demo_common.h` 的 `GradientTitle` 因是自定义叶控件（基类默认可入序）改由宿主侧 `set_focusable(false)` 让位。本轮不采用 `:focus-visible`（仅键盘触发环）：它需给 `FocusDirection` 增来源信息且使指针点击后的焦点在像素上重新不可判定，与本条要证明的可观测性相反。 |
| TC-EVENT-008 | 2026-10-02 | Aurora Agent | PASS | | 自动段 12 行输出：10 条 `[PASS]`、1 条 `[SKIP]`、0 条 `[FAIL]`，退出码 0。`WM_SYSKEYDOWN(Alt+A)` 恰 1 条 `KeyEvent`（`action=Down`、`key=KeyCode::A`）；`VK_MENU` 送 0 条、其后字母仍带 `Alt` 位；`VK_F10` 送 0 条；消费开关打开时处理器仍见到 Alt+F4；`WM_SYSKEYUP` 1 条且 `action=Up`。「消费即止 / 未消费回落」那一对为 `[SKIP]`，成因已打印 | | SKIP 的成因经**裸 Win32 对照**实测确认（不经 Aurora、直接 `DefWindowProcA`）：注入 Alt+F4 / Alt+Space / Alt+Enter 均不产生 `WM_SYSCOMMAND`——`DefWindowProcA` 读 `GetKeyState(VK_MENU)` 物理态，`SendMessage` 改不了。故该对语义由 TC-EVENT-009 的真键盘段验收，不以注入通道的空转断言充数。库内判据本体（哪些 vk 进派发）另有单测 `utest_win32_modifiers.syskey_dispatches_all_but_alt_itself_and_f10` / `syskey_exceptions_still_advance_the_modifier_state` 覆盖 |
| TC-EVENT-009 | 2026-10-03 | WorkBuddy | SKIP | | 未执行：本次只验「载体能否进入人工段」，未按 `Alt+F4`（`Step 1` 提示后 30s 超时，两段判据如实报 `[FAIL]`）——**该 FAIL 是判据在正常工作**（`SC_CLOSE` 收不到），不是缺陷。未在无按键情况下记 PASS | | 成因是前置「控制台会话已解锁且活动」不满足（执行时无人值守），非判据失败。载体可用性已在此确认：`--interactive` 修复前被**静默跳过**（输出 `Skipping the interactive stage`、退出码仍 0），修复后确实进入人工段并打出 `Step 1` 提示 |
| TC-EVENT-010 |  |  |  |  |  |  |  |
| TC-EVENT-011 | 2026-12-02 | CodeBuddy Code | BLOCKED | | 已按步骤 1 构建 `demo_text_input` / `demo_command_palette`（rc=0）；启动 `demo_text_input` 后 stderr 只出现 `[run_demo] window shown: TextInput · Aurora Demo(close window to exit)`，窗口起后无任何帧推进，步骤 2 的点击与步骤 4 的 ⌘A / ⌘C 均无事件可达控件，剪贴板未被写入。lldb backtrace 定位主线程卡在 `MacOSSurface::poll_platform_events` → `NSApp nextEventMatchingMask:untilDate:` → `_NS_SetBasicPasteTelemetry` → `_LSCopyFrontApplication` → LaunchServices 同步 XPC；同一卡死在 `demo_net_http` 上 70 s 不恢复，CLI 直启与 `.app` bundle 注册后均复现，故 ⌘ 键注入通道在此环境不可用 | | 平台前置已满足（本机 macOS 12-02），原 2026-11-22 的 SKIP 行由本行取代；阻塞在 AppKit 事件泵而非用例判据本身。待在真机 Mac（或修复 `poll_platform_events` 的 LaunchServices XPC 路径后）重跑全部 10 步并回写实际现象 |
