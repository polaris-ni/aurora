# CHG-101 X11 全局热键后端

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-101 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/app/os_hotkey.cpp`（X11 后端：自有连接、根窗口抓键、`KeyPress` 泵）、`src/aurora/window/keysym_map.h`（新增反向表 `keycode_to_keysym`）、`src/aurora/window/detail/x11_modifiers.h`（新增反向折算 `mods_to_x11_state`）、`include/aurora/app/os_hotkey.h`（平台矩阵与触发时机注释）、`tests/unit/utest_keysym_map.cpp` / `utest_x11_modifiers.cpp`（往返用例）、`codespec/specification/06-app-platform.md` §8.6、`codespec/GUIDELINE.md` §43、根目录变更记录 Unreleased Added 一条。不改公开 API 形状（`enabled()` 在 X11 构建下的返回值语义收紧，见下）。 |

## 动机

1. **§8.6 平台矩阵里唯一「有机制、无实现」的桌面平台。** Windows（`RegisterHotKey`）与 macOS（Carbon `RegisterEventHotKey`）两路早已落地，Linux/X11 那行此前写作「无已落地实现（本矩阵此前误记 `xcb_grab_key`，代码中无该后端）」——文档还留着一条被撤回的错误记录，代码里也确实只有 `platform_supported()` 的 `#else` 分支。
2. **X11 有成熟的公开机制，不需要权限也不依赖合成器协议。** `XGrabKey` + 根窗口 `KeyPress` 就是 xbindkeys 一类工具的长期做法；与 Wayland 不同，它不需要门户或特权接口，因此「Wayland 无全局热键协议」这条限制不构成 X11 不做的理由。
3. **能力位必须与实现同步。** `enabled()` 是应用「先查询再降级」的唯一入口；只差这一路会让 X11 桌面应用把全局热键整体降级，而机制其实是现成的。

## 变更内容

### 反向表：逻辑键码 → 平台值（两处）

- `detail::keycode_to_keysym(KeyCode)`（`src/aurora/window/keysym_map.h`）：`keysym_to_keycode` 的反向。返回 0（X11 的 `NoSymbol`）的三类均刻意——`Unknown`、四个修饰键（只作修饰位，不能当被注册的主键，与 Win32 回 0 / macOS 回哨兵的既有口径一致）、以及本枚举中不存在码位的键（当前没有）。
- `detail::mods_to_x11_state(ModifierKey)`（`src/aurora/window/detail/x11_modifiers.h`）：`mods_from_x11_state` 的反向，与正向同处一文件、共用 `x11_state_mask` 常量。`Lock` 位**恒不产出**（`ModifierKey` 里没有 CapsLock 语义位），锁定态变体由抓键方叠加。
- 两处都按位拆字节实现（`operator&` 是 `ModifierKey` 的非 constexpr 重载，直接用会把折算函数拖成运行期）。

### X11 后端（`src/aurora/app/os_hotkey.cpp`）

- **自持连接**：注册表在首次注册时 `XOpenDisplay(nullptr)` 并缓存 `DefaultRootWindow`，析构时 `XCloseDisplay`。形态与 Win32 自持隐藏消息窗口、macOS 自挂应用事件目标一致——不依赖任何 `Surface` 实例，也不要求应用先建窗。
- **抓键覆盖锁定态变体**：X 的被动抓取按修饰态**精确匹配**激活，只抓裸组合时 CapsLock / NumLock 开着的那一半时间热键静默失效。故每条组合抓四个变体（无 / Lock / Mod2 / 两者）。
- **不另选输入掩码**：被动抓取激活后事件按「主动键盘抓取」语义直接报给发起抓取的客户端，与抓取窗口的事件掩码无关（X11 协议 `GrabKey` 一节）。故本实现**刻意不**在根窗口 `XSelectInput(KeyPressMask)`——选上反而会在焦点落到根窗口时把全部普通按键也拉到本连接，纯属噪声。该判据经真机交叉验证：去掉这一步后探针照样命中，且未注册的按键一条也收不到（证明只有抓来的组合会到达）。
- **错误处理器**：`XGrabKey` 的拒绝是异步的，且 Xlib 默认处理器对协议错误**直接终止进程**——一条被别的客户端占住的组合足以让 `add()` 变成崩溃。故在「自有连接 + 紧随其后的 `XSync`」这一窄窗口内临时装一个只记录错误码的处理器，读取后立即还原；窗口期内该连接上除这几条 `XGrabKey` 没有别的请求。错误码非 0 时撤掉本次已抓的变体并按 `OsHotkeyRegisterFailed` 上报。
- **命中泵**：X11 没有「系统替你把事件送进来」的回调入口，故 `Impl::pump_native()` 在自有连接上非阻塞取走已到的 `KeyPress` 并只入队；该函数在 `drain_pending()` 开头调用，其余平台为空操作。**对调用方仍是「每帧一次 `drain_pending()`」**，不新增公开泵接口。
- **匹配复用唯一口径**：事件换算成 `KeyEvent` 后交给 `KeyCombo::matches`，而不是另写一份位比较——后者会与「可按住位掩码 + macOS 折叠」这套既有语义漂移（X11 上折叠恒等，但口径仍只有一份）。
- **`enabled()` 收紧**：X11 构建下还要求会话连得上 X server（进程内探测、只缓存成功结果，探测连接即刻关闭；连不上时下次调用重试，X server 晚于进程就绪仍能恢复）。纯 Wayland 且无 XWayland 的会话如实报 false，应用据此降级，而不是等到 `add()` 才失败。

## 验收判据

- 反向表与正向表**全枚举互逆**：`0..123` 逐值扫，凡反向给出非 0 的都必须被正向原样还原；可映射码位不少于 97（漏写反向分支即转红）。
- 反向折算与正向折算逐位互逆：单位与四位组合都往返回原值；`Lock` / `Mod3` 恒不产出；`Mod1 = Alt` / `Mod4 = Meta` 与正向同源。
- 真机（WSLg/XWayland，XTEST 注入）：注册 `Ctrl+Shift+K` 后注入该组合 → `drain_pending()` 触发动作；注入未注册的 `Ctrl+Shift+J` → 不触发；`remove()` 之后再注入原组合 → 不触发。
- 变异自证（真机探针，两处）：把泵里的命中入队语句去掉 → 命中用例转红（`hit_attempts=4`、`RESULT=FAIL`）；把反向折算里 `Shift` 折成 `Mod4` → 抓到的组合与注入的组合对不上，同样转红。复原后三次连跑均 `hit_attempts=1` / `PASS`。
- 全量构建（X11 ON 与 OFF 两套）、增量 clang-tidy 零 finding、格式与文档门禁全绿。

## 回写落点

- `codespec/specification/06-app-platform.md` §8.6：平台矩阵 X11 行由「无已落地实现」改为支持并写明机制；补一节「X11 两支边界」——XWayland 下只有 X11 窗口持焦点才生效、`BadAccess` 的显式失败口径、keysym 换不出 keycode 时注册失败；触发时机段补 X11 轮询口径。
- `codespec/GUIDELINE.md` §43：平台矩阵段订正（原文把 macOS 也列为「无接口」，且写的是未落地的 `xcb_grab_key`）。
- 根目录变更记录 Unreleased 的 Added 节记一条。
- 本提案在判据齐备后流转至已归档。

## 实施记录

- **门控**：`src/aurora/app/os_hotkey.cpp` 内以 `AURORA_PLATFORM_LINUX ∧ !AURORA_PLATFORM_ANDROID ∧ AURORA_BACKEND_X11` 定义一个内部宏，Xlib 头与两个 detail 头都在该门内包含；其余平台（含 Linux 上的 Wayland / Headless 构建）不引入任何 X11 依赖。Xlib 头必须排在 aurora 头之后，包含后立即 `#undef` `None` / `Bool` / `Status` / `True` / `False` 五个通用词宏，否则 `ModifierKey::None` 一类记号会被预处理器破坏。
- **`KeyCode` 撞名**：Xlib 在全局作用域 `typedef unsigned char KeyCode`，与 `aurora::KeyCode` 同名。库内代码在 `namespace aurora` 内故无歧义；涉及原生键码的局部量一律用 `unsigned int` 承接，不写 Xlib 的 `KeyCode` 类型名。
- **`constexpr` 折算**：`mods_to_x11_state` 初版直接写 `mods & ModifierKey::Shift`，被 gcc 判 `call to non-constexpr function`（`ModifierKey` 的 `operator&` 不是 constexpr）——改为按字节拆位后既是常量表达式，也避免在常量上下文里退化成运行期。
- **`XSelectInput` 的结论被实测推翻（重要）**：初版按「被动抓取按抓取窗口的事件掩码派发」加了 `XSelectInput(root, KeyPressMask)`，理由是隔离实验里不选掩码时 `PRESSES=0`。后续发现那次实验有**两个**环境干扰：① 组合选了 `Ctrl+Alt+F9`，被 WSLg 合成器当 VT 切换吞掉；② WSLg/XWayland 下**合成器空闲后的第一条 XTEST 注入常被丢弃**（本机实测：同一条命令连跑，首次必然落空、第二次起稳定命中）。把组合换成 `Ctrl+Shift+K` 并在探针里加一次预热注入后，不选掩码同样每跑必中，且**未注册的按键根本不到达本连接**——于是按协议与实测去掉了 `XSelectInput`（选上只会把焦点在根窗口时的全部按键拉进来）。
- **错误处理器不可省**：Xlib 默认处理器对协议错误直接终止进程，一条被占用的组合足以让 `add()` 变成崩溃。临时装、紧随 `XSync` 后立即还原，窗口期内只读错误码。
- **匹配口径复用**：泵里不写位比较，构造 `KeyEvent` 后交给 `KeyCombo::matches`，与事件派发侧同一份语义（含锁定位掩码）。
- **测试侧连带修正**：`utest_os_hotkey` 的 `require_unsupported_platform()` 原先假定「非 Windows / macOS ⇒ 平台不支持」，X11 落地后该假定在 `AURORA_ENABLE_DEBUG=OFF` 的 X11 构建上不成立（装不上 inert 后端却又真有后端）。门控补上「Linux ∧ X11」一支，与另两个平台同口径跳过。
- **公共头注释同步**：`include/aurora/app/os_hotkey.h` 的类注释平台清单、失败口径表、触发时机与 `enabled()` 语义四处随实现改写（头文件不是本提案的回写落点，属实现同改）。
- 验证（WSL X11 构建）：库编译通过；`utest_keysym_map` 12/12（新增 2 例）、`utest_x11_modifiers` 4/4（新增 1 例）、`utest_os_hotkey` 4 passed / 7 skipped（该构建 DEBUG 关，inert 后端装不上，属既有口径）。这三项结果取自 `enabled()` 探测口径改动**之前**的构建：改动后重编测试 runner 被环境问题挡住（`/mnt` 挂载上 glob 校验每次都判脏 → 触发重新配置，配置本身要跑约一分钟，反复循环），该口径改动的验证由下面的真机探针承担。
- 验证（真机，WSLg + XTEST）：端到端探针三次连跑 `enabled=1` / `hit_attempts=1` / `RESULT=PASS`，且未注册组合（`Ctrl+Shift+J`）与注销后的同一组合均不命中；`enabled()` 探测口径改动后重新链接探针复跑，结果不变。变异两处（不入队 / 把 `Shift` 折成 `Mod4`）均转红。
- 验证（Windows 侧，X11 代码不参与编译）：`utest_os_hotkey` 11/11、`utest_keysym_map` 12/12、`utest_x11_modifiers` 全 skip（头被编译门排除，符合预期）。
- 门禁：改动涉及的 5 个 TU 跑增量 clang-tidy 零 finding；`format-check` 全量 1373 文件 conforming；提案 / 交叉引用 / 代码-文档同步 / API 契约 / 注释 / CJK 字面量六项全过。

