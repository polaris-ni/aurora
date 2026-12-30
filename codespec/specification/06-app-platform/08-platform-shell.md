# 06-app-platform / 平台 Shell

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

## 8 平台 Shell

### 8.1 文件对话框

`app/file_dialog.h` 提供 `file_dialog::open_file` / `save_file` / `open_folder` 三个入口，签名两腿共用：`Options{title, initial_dir, suggested_name, default_extension, filters}` + `interactive` 开关。`Options` 各键的语义在每条腿上都必须被真实消费，或把头注释与本节如实写成「不消费」（见下方「`Options` 消费口径」），不得像旧版非 Windows 分支那样 `(void)opts` 丢弃全部字段。

#### 8.1.1 两个真实实现腿

- **Win32 腿**（`src/aurora/app/file_dialog_win32.cpp`，`AURORA_PLATFORM_WINDOWS`）：经 COM 实现——`IFileOpenDialog` 多选 / `IFileSaveDialog` / `FOS_PICKFOLDERS` 文件夹选择器。钩子优先、`interactive == false` 回空、否则弹真框等用户。意图投递集中在 `file_dialog::detail::apply_initial_dir` / `apply_save_name`（声明见 `src/aurora/app/detail/file_dialog_win32_apply.h`，内部头以 `void *` 做类型擦除、不外泄 `<windows.h>`）：`SetFolder` 接初始目录、`SetFileName` 接建议名、`SetDefaultExtension` 接缺省扩展名。`initial_dir` 先 `utf8_to_wstr`（`CP_UTF8`）再 `GetFullPathNameW` 归一，然后交 `SHCreateItemFromParsingName`——该 API 拒正斜杠写法，且其声明由 `_WIN32_IE >= 0x0700` 门控；任一步失败一律 `AURORA_LOG_WARN`（tag `file_dialog`）降级停在 OS 默认位置，不返回 `Error`（解析不了目录是位置问题，不是选择失败）。
- **macOS 原生腿**（`src/aurora/app/file_dialog_macos.cpp`，`AURORA_PLATFORM_MACOS && AURORA_BACKEND_MACOS`）：`NSOpenPanel`（文件多选 / 目录模式）与 `NSSavePanel` 的同步 `runModal`。选择原生面板而不是自绘，是因为 macOS 用户对侧栏位置、iCloud / 网络卷可见性、沙盒授权（security-scoped URL）有明确预期，而自绘腿走 `std::filesystem` 在沙盒进程里触达不到这些系统位置。投递：`title` → `setMessage:`（面板提示行，不覆盖系统窗口标题）、`initial_dir` → 先 `std::filesystem::is_directory` 校验再 `setDirectoryURL:`（不可解析 / 不存在 ⇒ WARN 停在系统默认位置）、`filters` 的扩展名经 `file_dialog_plan::last_path_segment` + 去 `*` / 前导点折成 `UTType` 白名单（`Filter::name` 无从投递——原生面板没有命名筛选器）、`suggested_name` → `setNameFieldStringValue:`、`default_extension` 排进首选 `UTType` 并在确认后按 `with_default_extension` 兜底（与自绘腿逐字节同解）。无 `NSApplication` 上下文时 WARN 后回空（刻意不调 `sharedApplication` 创建 AppKit，避免无头进程悄悄拉起模态窗）。
- **折算层（跨腿共用、零平台依赖）**（`src/aurora/app/detail/file_dialog_plan.{h,cpp}`，namespace `aurora::file_dialog_plan`）：末段折算、前导点 / 首尾空白削法、确认名的补全规则只有这一份，每条 CI 腿都编译它并有逐值无头单测（`tests/unit/utest_file_dialog_plan.cpp`）；OS 桥只做投递与失败归因，不再各自写一遍规则。
- **桌面自绘腿**（Linux，以及「macOS 但未启用 AppKit 后端」的 GLFW / X11 / Headless 构建，`src/aurora/app/file_dialog_selfdrawn.cpp`；L0–L2 在 macOS 上也编译以便无头断言，L3 入口只在该腿真实生效的组合上定义）：框架自绘选择器，零第三方依赖（不引入 GTK / Qt 链接期桌面库、不引入 DBus 客户端、不把「装了外部二进制」变成运行期前提）。架构为四层：
  - L0 数据源 `DirectorySource` 概念（`list_dir` / `is_dir` / `to_absolute` / `root`），默认 `std::filesystem` 实现，测试可注入 mock 无头证；
  - L1 状态机 `FilePickerModel`：当前目录、条目、过滤匹配、选择、确认 / 取消，纯逻辑、完全无头；
  - L2 装配 `FilePickerView`：以 `Dialog`（居中内容 + 遮罩 + 焦点作用域）承载、`ListView` / `TextInput` / `Button` 装配的模态面板，**自带零帧循环**，不进 `WidgetRegistry`、不新增公共 widget；
  - L3 三入口路由：钩子优先 → `interactive == false` 回空 → 有 `Application` 上下文走 `Application::run_modal` 嵌套帧循环 → 无上下文 WARN 回空。
- **其余平台（WASM / Android / BSD 等）**：保留 `file_dialog.h` 内联回退（钩子语义 + 等价取消回空），`AURORA_PLATFORM_WASM` 不做真实选择器（主线程不可阻塞、文件系统是 MEMFS 而非用户真实磁盘），仅在注释与本节如实申报。

#### 8.1.2 钩子与 `interactive` 的优先级次序（各支共用）

1. 三个 headless 钩子（`headless_open_result` / `headless_save_result` / `headless_folder_result`）任意非空 → 直接返回该预设，**不构造选择器**（计数可证），不消费 `Options`；
2. `interactive == false` → 回空（等价取消），不弹 UI；
3. 否则进入真实 / 自绘路径。

观测面：三入口在**钩子判定之前**把收到的 `Options` 原样记进 `file_dialog::headless_last_options`（`std::optional<Options>`，NOLINT 进程级静态槽，测试用后须复位）。记的是原始入参（未折算），因此钩子命中、非交互、真弹三条路径都留下可断言的入参记账；折算结果另由 `file_dialog_plan` 单测逐值断。

#### 8.1.3 `Options` 消费口径

逐腿真值表（「消费」= 落到该腿的真实机制；「不消费」= 头注释如实申报，不做「尽力而为」）：

| 字段 | Win32 腿 | macOS 原生腿 | 桌面自绘腿 | 其余平台内联回退 |
|:---|:---|:---|:---|:---|
| `title` | `SetTitle`；空 = 形态默认标题 | `setMessage:`（提示行）；空 = 系统默认 | `Dialog` 标题；空 = 形态默认标题 | 不消费（无 UI） |
| `initial_dir` | `SetFolder`（三入口共用同一条投递）；解析不了 ⇒ WARN + 停在 OS 默认位置 | `setDirectoryURL:`（先校验是目录）；不存在 / 不可读 ⇒ WARN + 停在系统默认位置 | 初始目录；不存在 / 不可读 ⇒ 降级数据源根 + 一条可归因 WARN | 不消费 |
| `suggested_name` | **仅 `save_file`**：`SetFileName`（带目录分隔取末段并 WARN） | **仅 `save_file`**：`setNameFieldStringValue:`（同一末段折算） | **仅 `save_file`**：种进模型 `save_name_` 与名字输入框初值 | 不消费 |
| `default_extension` | **仅 `save_file`**：`SetDefaultExtension`（削掉前导点后交 OS 补全） | **仅 `save_file`**：首选 `UTType` + 确认后 `with_default_extension` 兜底 | **仅 `save_file`**：确认时按 `with_default_extension` 补在返回名末尾 | 不消费 |
| `filters` | `SetFileTypes`（`open_file` / `save_file`）；`open_folder` 不投 | 扩展名折成 `allowedContentTypes` 白名单；`Filter::name` 不消费（原生面板无命名筛选器）；`open_folder` 不投 | 过滤列表展示；`open_folder` 形态忽略——目录无类型语义 | 不消费 |

- `suggested_name` 与 `default_extension` 是**保存形态专属**意图：`open_file` / `open_folder` 不消费，头注释与本表同口径。
- 建议名的折算：空 = 不表达意图（不投、不留痕）；末段为空（尾随分隔符）= 指到目录而非文件名 ⇒ WARN 后按「不表达意图」处理；带目录分隔 ⇒ WARN 后取末段。
- 扩展名的折算：前导点与首尾空白一起反复削（`.txt` 与 `txt` 同解，Win32 侧必须是**不含点**那一份，否则 OS 补出 `name..txt`）；自绘腿 `with_default_extension` 只在名字末段**没有点**时补全，用户自己打过的扩展名不改写。

#### 8.1.4 取消与降级的错误语义

- **取消不是失败**：用户取消、目录不可选、无可用通道三路径一律返回 `Ok(空串 / 空列表)`（调用方不必分支），**仅系统级异常回 `Error`**。
- 错误面按腿分开：Win32 腿在 COM 初始化失败时回 `PlatformComInitFailed`、对话框创建失败时回 `platform-dialog-create-failed`（见 [`ERROR_CATALOG.md`](../../ERROR_CATALOG.md)，errors.toml 零新增）；macOS 原生腿与桌面自绘腿都不返回 `Error`——AppKit 面板与自绘浮层没有可失败的构造步骤，无 GUI / 无 `Application` 上下文如实 WARN 后按取消回空。
- 若某平台态确实拿不出选择器，须 `AURORA_LOG_WARN`（tag `file_dialog`）留痕后回空，不弹半残浮层、不回假路径。

#### 8.1.5 `run_modal` 执行模型与「无上下文即等价非交互」路由

macOS 原生腿以 `runModal` 在调用线程内阻塞到用户作答；桌面自绘腿同口径（与 `QFileDialog::exec()` 同一执行模型）。自绘腿的执行模型为「恰好一层嵌套模态」：

- 选择器由菜单 / 帧回调 / 脚本化直调打开时，调用点未必在派发栈内，故 `FilePickerView::show_modal` 自包装当前焦点管理器后再 `Dialog::show`，保证焦点作用域配对；
- **有 `Application` 上下文**（`loop_begin` 经 `Application::set_loop_application` 登记，自绘三入口据此判「有无上下文」）→ 把选择器挂上主窗口场景根、驱动 `Application::run_modal`（`run_modal` 入口保存进程级单例——`Scheduler` / `Animator` / 主回投器 / 焦点管理器 / 严格模式 / 帧循环所属应用登记——出口逐项还原，模态期新建的定时器 / 动画 / 回投归本应用，退出后外层口径与入口相等，不会半身不遂）；
- **无上下文**（无头 / 纯库调用 / 尚未 `run`）→ 不挂起、不新建 `Application`，WARN 后回空，直接对三个自由函数断言即可；
- **嵌套深度**：允许一枚选择器叠在另一枚的内层打开（A 的确认回调内再开 B，结果各走实例局部变量、不经全局钩子），第三层即 WARN 拒绝并回空——不死锁、不半身不遂；
- **模态期派发抑制**：`run_modal` 入口置 `detail::modal_dispatch_suppressed()`、出口还原，嵌套循环里的点击经 `WindowHost::dispatch` 派发时不得翻转活动窗口记账（与活动窗口查询的记账点协同）；
- 选择器运行期间宿主自己的关闭请求照常进入关闭闸门。

#### 8.1.6 性能口径

目录枚举是 UI 线程上的同步 I/O，按需创建、关闭即释（不常驻）。第一版不设上限、不后台化；超大目录的枚举存在帧卡顿风险，规格留记。

> 本节续见：[08-platform-shell-2.md](08-platform-shell-2.md)
