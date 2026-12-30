# 06-app-platform / 平台 Shell（续2）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

### 8.3 系统托盘

`SystemTray`（`app/system_tray.h`）的公共方法与状态（`last_balloon_message` / `context_menu_items`）全平台同一份（`src/aurora/app/system_tray.cpp`），平台壳按后端分派：

- **Win32**：经 `Shell_NotifyIcon` + 隐藏消息窗口实现，支持图标、气泡、激活回调 `on_activate` 与右键菜单。
- **macOS**：`NSStatusBar` 的 `NSStatusItem`（AppKit 细节在 `src/aurora/app/detail/macos_tray.cpp`）——`set_title` 映射状态按钮 tooltip；`set_icon` 映射状态栏图像（空路径回退应用图标、按 18×18 点归一）；`show` / `hide` 切换状态项可见性；`set_context_menu` 重建 `NSMenu`（子菜单、勾选、禁用、分隔符逐项映射，叶子点击按扁平索引路由回 `MenuItem::on_click`）；无菜单时状态按钮的 target-action 触发 `on_activate`。`NSMenu` 根与子菜单一律 `autoenablesItems = NO`，否则 AppKit 会按 responder chain 改写声明式的 `enabled`。
- **其余平台**：no-op（仅记录 `last_balloon_message`）。

**缺位平台必须可预判，不许只靠「建了看有没有出现」**：`SystemTray::is_supported()` 是静态能力查询
（Windows / macOS 为 `true`，其余含 Headless 为 `false`），宿主据此决定要不要建托盘 UI；缺位平台上
构造会打一条一次性 `AURORA_LOG_WARN`（说明是平台缺位、且应先用该位预判），避免「托盘没出现」被当成
应用代码 bug 静默排查。能力查询由组件自己给而不进 `PlatformCapabilities`——后者是全平台快照、
每加一位都要九家后端同步翻位，而「本构建有没有托盘」是编译期事实，与 `OsHotkeyRegistry::enabled()`
同款口径；两处各设一位会形成第二个真相源。

**气泡语义的平台折算**：macOS 没有「托盘气泡」概念，`show_balloon` 复用本库系统通知（标识 `aurora-tray-balloon`，见 §8.7）；该通路要求 `.app` 包，裸可执行文件下按结构化失败记 WARN，不谎报成功。

**回调 `lParam` 有两种编码，按注册版本解读**：图标以 `NIM_SETVERSION` 升到 `NOTIFYICON_VERSION_4` 后，回调消息的 `lParam` 是打包值——低 16 位才是事件（鼠标消息或 `NIN_*`），高 16 位是图标的 `uID`；未升级时 `lParam` 是整值事件。故 `on_activate` 与上下文菜单的触发判定必须先取版本再取位段（`src/aurora/app/detail/tray_events.h` 的 `classify_tray_callback`），按整值比较鼠标消息会让两条路径在真实 shell 下静默失效。一次真实左键对应 4 条回调（`NIN_POPUPOPEN`、`WM_LBUTTONDOWN`、`WM_LBUTTONUP`、`NIN_SELECT`），故版本 4 分支只认 `NIN_*` 三个事件、且须排除 `uID` 不匹配的回调，否则一次单击会重复触发。

### 8.4 菜单、快捷键、命令与显示

| 头文件 | 能力 |
|:---|:---|
| `app/menu.h` | 菜单（`MenuBar` 控件的数据层；`MenuModel` 单一真源） |
| `app/native_menu_bar.h` | **原生菜单栏门面**（进程级单槽，Win32 `HMENU` / macOS `NSMenu` 桥，见下文） |
| `app/shortcuts.h` | 快捷键注册 |
| `commands.h` | 命令模型与注册表（快捷键 / 菜单 / 命令面板的统一真源） |
| `widget/command_palette.h` | 命令面板（模态浮层，模糊检索并执行命令） |
| `app/os_hotkey.h` | **OS 级全局热键**（无焦点时也触发，见 §8.6） |
| `app/notification.h` | **跨平台系统通知**（Win32 气球 / XDG 桌面通知，见 §8.7） |
| `app/display.h` | 显示设备与 DPI 查询 |

**命令是唯一真源**：`CommandRegistry`（`commands.h`）持 `Command{ id, title, icon, category, action, default_binding, scope, enabled, when_label }`。`bind_shortcuts(ShortcutRegistry&)` 与 `to_menu_items()` 是它面向快捷键与菜单的两个**投影**，命令面板是第三个消费方；三者共用 `invoke(id)` 出口，故启用条件与空动作判定单点生效。启用条件为两段式：`enabled` 谓词承担运行期判定（空 = 恒启用），`when_label` 仅作展示 / 序列化标签（**不参与求值**，也不解析条件 DSL）。`to_json()` 产出 `{"commands":[…]}` 自描述信封供工具面枚举；`search()` 与工具面共用 `command_fuzzy_score()`，故 AI 检索与用户检索次序一致。

**菜单数据模型的单一真源（`MenuModel`）**：菜单数据此前与行为、渲染提示混装在同两个结构里——`MenuItem`（`app/menu.h`）装 `on_click` 行为 + 数据 + `shortcut_text` / `icon` 渲染提示，`Menu`（`widget/menu_bar.h`）装顶级菜单名与下拉项，二者被自绘 `MenuBar`、`Modifier` 层的 `ContextMenuNode` 与 `SystemTray` 三方共用。原生菜单桥（Win32 `HMENU` / macOS `NSMenu` / Linux appmenu）需要的不是「再抄一份菜单 API」，而是**同一个模型的多投影**（与 `CommandRegistry` 的「单一真源 + 快捷键 / 菜单 / 命令面板三投影」同款范式），因此提取纯数据模型：

- `MenuModel`（`app/menu.h`）只承载数据：`id`（稳定标识，可空）、`label`、`enabled`、`checkable`、`checked`、`shortcut_text`、`separator`、`children`。**不含** `on_click`（行为留在 `MenuItem`）与 `icon`（渲染提示留在 `MenuItem`）。顶级菜单与菜单项**共用一套模型**：顶级菜单标题落在 `label`、其下拉项落在 `children`。
- 投影函数（`app/menu.h` 声明）：`to_menu_model(const MenuItem &)`、`to_menu_model(const Menu &)`（`title` → `label`、`items` → `children` 递归）、`to_menu_models(const std::vector<Menu> &)`（菜单栏整体投影，顺序逐位保真）、`from_menu_model(const MenuModel &)`（回转，`on_click` / `icon` 为空——供原生桥按 `id` 反查命令后自行接线行为）。四者均为无副作用纯函数。
- **`id` 是原生桥的前置条件**：自绘路径靠指针身份路由点击即可，原生路径跨菜单重建只能靠稳定标识，故 `MenuItem` 与 `Menu` 各增一个 `id` 字段（默认空串，自绘路径忽略、零参与）。
- **文案词条在数据层持有、投影时解析（单一真源口径）**：`Menu::title_source` / `MenuItem::label_source`（各配 `has_*` 表态位与 `localized(...)` 工厂）持有 `LocalizedString` 词条源；投影函数提供带 `(const MessageCatalog &, const Locale &)` 形参的重载，解析结果落在 `MenuModel::label` ——原生菜单桥、`SystemTray::set_context_menu` 的解析重载与自绘 `MenuBar`（布局期按作用域 locale 刷新，与 Chip 等展示属性同口径）读**同一份源、同一份解析规则**，locale 变化后重新投影 / 重设即完成热切换。无词条源的项沿用已存字面文本；本口径遵守上文「不建平行菜单 API」约束（关联 `SPEC.FEAT.APP.NATIVE-MENU-BAR.001`）。
- 自绘路径**零改动**：`MenuBar` / `ContextMenuNode` / `SystemTray` 的既有字段、构造与绘制命中逻辑一行不动，`MenuModel` 投影是新增加的消费路径。自绘与原生「二显一存」——同一份模型，任一时刻只有一条渲染路径生效。

**原生菜单栏桥（`app/native_menu_bar.h`，Win32 / macOS 已落地）**：`MenuModel` 的第二条渲染路径。`NativeMenuBar::instance()` 是进程级单槽门面（懒构造单例，禁复制 / 移动）：`install(const std::vector<MenuModel> &)` 返回 `Result<void>`——**重复调用替换旧树**（先卸旧再装新，不叠加）、**空表等同清空**（成功而非错误）、平台无机制时返回结构化错误；`uninstall()` 幂等（销毁原生菜单对象、断开窗口关联）；`is_installed()` 报最近一次净结果。点击路由**只认 `MenuModel::id`**：门面持一个 `CommandRegistry *`（由 `Application` 构造期自动登记，应用无需手动接线），原生点击按 `id` 反查 `CommandRegistry::invoke`，与自绘投影共用同一个出口。分层与各层纪律：

- **能力位**：`PlatformCapabilities::native_menu_bar` 取机制存在性语义（与 `system_drag_in` / `system_drag_out` 同款，只答「机制在不在」）——`Win32` / `D3D11` 为 `true`（同一 `HMENU` 宿主），`MacOS` 为 `true`（应用级 `NSMenu` 桥已接线），`X11` / `Wayland` / `Glfw` / `Wasm` / `Headless` 一律 `false`：Linux 无 OS 级菜单栏机制（GNOME 已取消全局菜单、KDE DBusMenu 需本库没有的 DBus 客户端）不落桥。能力缺位的平台 `install()` 返回 `native-menu-unsupported`（机制在但装不上返回 `native-menu-install-failed`，均 `retryable = false`），应用回落自绘 `MenuBar`，不静默也不谎报。
- **折算层（零平台头）**：`src/aurora/window/detail/menu_bar_translate.{h,cpp}` 把 `MenuModel` 树摊成平台无关扁平项表 `FlatMenuItem{ depth, parent_index, separator, checkable, checked, enabled, label, shortcut_text, id }`——`flatten_menu_models()` 是**前序遍历纯函数**（子项紧跟父项、字段逐值透传、空 `id` 照常建出），两座平台桥共用同一份换算，不存在两套次序。该层只引 `core/result.h` 不引任何平台头，故在含无头 Linux 的全部 CI 作业上编译并被 `utest_menu_bar_translate` 逐值单测。
- **渲染通路单槽**：折算层持可注入的 `MenuBarBackend` 函数表（`install(items, on_click)` / `uninstall()` / `is_installed()`，进程级单槽）——真机上由平台桥登记，无头单测里由伪造后端登记，**两侧走同一条代码路径**：被测的是产品代码本身而非它的复刻，这是「无头 CI 证明不了的只剩平台接缝」纪律在菜单域的落点。
- **Win32 桥**：`src/aurora/window/detail/win32_menu_bar.{h,cpp}`——`CreateMenu` / `AppendMenu`（`MF_POPUP` 挂子菜单、`MF_STRING` 挂终端项）/ `SetMenu` 建树，`WM_COMMAND` 由 `Win32Host` 现有消息泵收下后按命令基址 `AURORA_WIN32_MENU_COMMAND_BASE` 反查 `id` 回投；桥实例由 `Win32Host::Impl` 唯一持有（与无障碍桥、输入法桥、系统拖放桥同款纪律，防多份窗口映射分裂），窗口销毁期先摘菜单再放窗口。
- **macOS 桥**：`src/aurora/window/detail/macos_menu_bar.{h,cpp}`——装到**应用级** `NSApp.mainMenu`（macOS 的菜单栏归应用而不归窗口，故无宿主引用计数、无窗口绑定，进程内单份即为平台事实）；终端项挂 `target/action`，`MenuModel::id` 经 `representedObject` 携带、点击时取回回投；`setAutoenablesItems:NO` 让 `enabled` / `checked` 严格跟随模型（AppKit 的自动启用会按 responder 链改写状态，与「模型单一真源」冲突）；`separator` 走 `+separatorItem`，`checkable + checked` 映射 `NSControlStateValueOn` 并在点击时就地把状态与模型一起翻转；`shortcut_text` 以 `"\t"` 拼在标题后仅供显示，**不合成 `keyEquivalent`**（快捷键的真源是 `ShortcutRegistry`，菜单键位若另建一套会立刻出现两个真源）。后端在首个窗口建出时静态登记一次（`MacOSSurface::Impl::create_window`），无窗口时 `install()` 因能力位与后端双闸返回 `native-menu-unsupported`。
- **`id` 是硬前提**：原生路径跨菜单重建只能靠稳定标识路由点击。空 `id` 的项**照常建出、照常显示，但点击不回投**，只留一条 WARN 诊断——不静默丢弃（菜单看着建好却点不动最难排查），也不伪造 id（重建后会错位）。无登记注册表（无头 / 未接线）同口径：菜单照建，点击不路由留 WARN。两座桥的 WARN 文案逐字一致（`menu item clicked but its id is empty; click ignored`）。
- **真机接缝**：`tools/verify/win32_menu_bar_live_probe.cpp`（`AURORA_BUILD_VERIFY_TOOLS` 口径、不进 CTest）真机核验能力位、`HMENU` 建树与层级保真、点击回投、空 `id` 不回投、非本桥命令 id 不消费、重复 `install` 替换与 `uninstall` 摘除；`tools/verify/macos_menu_bar_live_probe.mm` 在 macOS 真机核验同一组语义（`NSMenu` 建树与层级、`representedObject` 回投、勾选态翻转、空 `id` 不回投、重复 `install` 替换、`uninstall` 摘除，共 23 项断言）。

**接线**：`Application::commands()` 返回注册表；`app.commands().bind_shortcuts(app.shortcuts())` 一行把默认快捷键接入。绑定为**显式**而非 `run()` 内自动执行——否则 `run()` 之后注册的命令会静默失效。`Application` 在 `dispatch*` 入口统一暴露「当前焦点管理器」（`current_focus_manager()`），快捷键动作与控件回调内同样可取到，模态弹层据此完成焦点陷阱。原「命令式逃生舱」`aurora::imperative::run_raw`（`imperative.h`）与命令系统无关。

**派发来源与既有匹配语义的边界**：`ShortcutBinding::action` 保持无参闭包，命中判定（`ShortcutScope::Global` / `Focus` 作用域、`KeyCombo::matches` 修饰位口径、命中即消费的后果）**一律不变**——活动窗口查询只做「把派发链上已知的来源传到调用方」，不参与「算不算命中」的重算，也不给闭包加来源形参（那会牵动全部既有调用点改签名）。记账位置**早于** `ShortcutRegistry::handle`，故快捷键闭包内调 `Application::active_window()` 拿到的是本次派发的目的窗口；命令落点等消费侧据此把动作路由到来源窗，不必各自维护一份与 OS 活动态可能分叉的代偿状态。

**快捷键可重绑（宿主覆盖表的启动重放）**：框架侧为此提供两个入口，二者组合才闭合——`KeyCombo::from(text)` 把覆盖表里的组合键文本反解成 `KeyCombo`，`CommandRegistry::set_binding(id, combo)` 把反解结果回灌到该命令的 `default_binding`（`id` 未注册返回 `false`）。前者与 `to_string()` **逐字节往返**：可解析的形态就是 `to_string()` 输出的那批串（不额外支持别的写法，否则组合键的显示串规范就有两份），修饰次序**不敏感**（`"Shift+Ctrl+P"` 与 `"Ctrl+Shift+P"` 同解，产出仍走 `to_string()` 的规范序），畸形输入**一律**回 `std::nullopt` 而**不**回落成「修饰位 + 空主键」的假有效值——回落会把「这一条没配上」伪装成「配上了某个键」，宿主按覆盖表重放时该条目会静默消失且不留痕迹。后者**只改绑定**：除 `default_binding` 外不动任何字段（`title` / `icon` / `action` / `category` / `scope` / `enabled` 谓词 / `when_label`），也不改变注册次序——改绑定此前只有 `add(Command)` 一条路，而它是**整条覆盖**语义，宿主重述一遍就得把 `enabled` 谓词这类「取得到、复制不了语义」的字段抄全，漏抄即静默的能力丢失。已 `bind_shortcuts` 过时 `set_binding` 连带把该条在快捷键表里的绑定换成新组合键（先撤后建），使命令表与快捷键表两个投影不各持一份真值；尚未投影过则是纯数据变更，由下一次 `bind_shortcuts`（幂等重建）生效。宿主侧的处置口径是「逐条解析、该条失败只留痕并跳过、其余照旧」——一条畸形覆盖不得挡住启动。

**命令面板键位**：`CommandPalette` 打开时把自己的作用域压入 `FocusManager`（子树内**唯一**可聚焦控件是搜索框，故左右方向键仍落到搜索框做光标移动、上下方向键不引发焦点跳转）；Enter 经搜索框的提交回调执行选中项；Esc / ↑ / ↓ 经打开期临时注册的快捷键绑定接管（依赖注册表已 `bind_shortcuts`，未接线时这几键不可用，面板以 WARN 提示）。Space 只经文本输入落字，不触发执行。命令清单可经 `to_json()` 序列化并由 MCP 工具面枚举，见 [`08-tooling.md`](../08-tooling.md) §7.1。

**`KeyCombo::matches` 的匹配语义：只比可按住的位**。`ModifierKey` 把「可按住的修饰位」（`Shift` / `Control` / `Alt` / `Meta`）与「键盘锁定态位」（`NumLock`）建模在**同一个字节**里，而四个后端都会在事件上盖章锁定位（Win32 读 `GetKeyState(VK_NUMLOCK)` 的 toggle 位、X11 折 `Mod2`、Wayland 查 `XKB_STATE_MODS_LOCKED`、GLFW 键盘路径查 `GLFW_KEY_NUM_LOCK`）。匹配前两侧都先与 `AURORA_MODIFIER_PRESSABLE_MASK` 取子集，锁定态位两侧一律屏蔽——否则 `NumLock` 开着时**任何**未登记该位的应用内快捷键恒不匹配，是整层静默失效（与焦点、作用域无关）。取完子集后、比较之前，两侧各再经一次 `fold_primary_modifier`（折算口径见 [`05-event-navigation.md`](../05-event-navigation.md) §2.2），最后**仍按等式**比较：于是 macOS 上以 `Control` 申报的组合同时命中物理 Ctrl 与 ⌘，非 macOS 构建这一段为恒等、算式逐字节不变。四个配套常量（`event.h`）：

| 常量 | 含义 | 纪律 |
|:---|:---|:---|
| `AURORA_MODIFIER_PRESSABLE_MASK` | 可按住的位并集（四个） | 判定「某修饰键是否按下」用单个位即可，无需本掩码；本掩码专用于**位集的整体比较** |
| `AURORA_MODIFIER_LOCK_MASK` | 键盘锁定态位的并集（当前只有 `NumLock`） | **新增锁定类位（`CapsLock` / `ScrollLock` 等）时必须并入本掩码**，否则该位会落进两掩码之外的缝隙、在按位比较中继续污染结果 |

两者应恒为 `ModifierKey` 全部已定义位的一个**无余划分**（并集全覆盖、交集为 0），该恒等式由 `utest_shortcuts` 的位集自证用例钉住——新增锁定位时那条用例会要求同步。

其余四条口径均为刻意决定，不得顺手改：

- **仍是「相等」而非「包含」**：`Ctrl+O` 不匹配 `Ctrl+Shift+O`。这是 Qt `QKeySequence` / WPF `KeyGesture` / Flutter `SingleActivator` 的共同语义；改成包含会让所有「更具体组合优先」的注册表失去区分度。
- **注册侧的锁定位不可表达**：`KeyCombo{Control | NumLock, K}` 里的锁定位被忽略（等价于 `Control+K`）。`matches` **刻意不加断言、不加日志、不返回 `Result`**——它在每条按键消息上被调用，热路径里的噪声比它想防的错更贵，该口径由 `matches` 的文档注释承担。`to_string()` 不列锁定位，与此恰好一致。
- **不引入 per-combo 的「要求 NumLock 开 / 关」字段**：当前无任何消费者需要，属扩大 API 预算。若将来需要，应另立字段并走一次独立的公共 API 变更。相应地**不新增匹配档位 / 枚举参数**，保持单一算式，避免同一字段出现两个真值源。
- **macOS 上 `Control` 与 `Meta` 两种申报同解**：折叠把两枚物理位并成一枚主修饰键位，故 `{Control, X}` 与 `{Meta, X}` 无法区分（注册序先命中者胜），物理 Ctrl 也读作主修饰键。这是折叠口径的固有代价，与 Qt / GTK 同款；真要区分二者的场景是 OS 级全局热键，那张表按物理位申报、不经折叠（§8.6）。

> 本节续见：[08-platform-shell-4.md](08-platform-shell-4.md)
