# 06-app-platform / 平台 Shell（续1）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

### 8.2 剪贴板

`Clipboard`（`app/clipboard.h`）是同址的一个类（文本 / 图像 / 富格式三族都在它上面，不另开门面类），全部静态接口**一律返回 `Result<...>`**，失败必机器可见（不再以空串 / 静默 no-op 冒充成功）：

| 接口 | 签名 | 说明 |
|:---|:---|:---|
| 写文本 | `set_text(const std::string &) -> Result<bool>` | Windows 经 `OpenClipboard` + `SetClipboardData(CF_UNICODETEXT)`；UTF-8 入参，平台按需转码 |
| 读文本 | `get_text() -> Result<std::string>` | 可读但无文本 → `Ok("")` |
| 写图像 | `set_image(const Image &) -> Result<bool>` | 仅 Windows 经 `CF_DIB`；其它平台 `GeneralNotSupported` |
| 读图像 | `get_image() -> Result<Image>` | 格式不存在 → `Ok(空 Image)`（`width == 0`） |

**失败口径**：

| 情形 | 错误码 | retryable |
|:---|:---|:---|
| 剪贴板打不开 / 被别的线程或进程占用 / 外壳工具（xclip、xsel、pbcopy）缺失 / 跨进程载荷非法 | `ClipboardAccessFailed` | ✅（占用是暂时态，可退避重试） |
| 已打开但载荷提交失败（`GlobalAlloc` / `GlobalLock` / `SetClipboardData`）/ 入参文本不是合法 UTF-8 | `ClipboardWriteFailed` | ❌ |
| 本平台无剪贴板实现 | `GeneralNotSupported` | ❌ |
| 图像尺寸超限或像素缓冲与维度不一致（调用方参数错） | `GeneralInvalidArgument` | ❌ |
| 本平台无该 MIME 的读写机制（富格式族） | `ClipboardFormatUnsupported` | ❌（机制缺失是稳态） |
| 变更订阅参数错：空回调 / 空 `kinds` / owner 非 `std::shared_ptr` 托管 | `GeneralInvalidArgument` | ❌ |
| 变更订阅：请求 `ContentChanged` 而本平台无监听机制（只请求 `OwnershipLost` 不校验） | `ClipboardListenUnsupported` | ❌（机制缺失是稳态） |

- **空内容不是失败**：「可访问但当前没有文本/图像」是正常态，返回 `Ok`，不得与「读不到」混为一谈。
- **空写入是契约内 no-op**：空文本 / 空图像不触碰剪贴板、**保留既有内容**，返回 `Ok`。
- **Windows 写文本先转码后开剪贴板**：`MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ...)` 在 `EmptyClipboard` **之前**校验，非法 UTF-8 那一笔被拒时不会把用户原本复制的内容清掉；同理 `SetClipboardData` 失败意味着所有权未转移，须 `GlobalFree` 归还，不泄漏句柄。
- 声明与迁移：四函数由「`void` / `std::string` 静默返回」改为 `Result`，属预览期破坏性收敛（semver 记录随版本收口批量落 `CHANGELOG.md`）；消费端把原 `std::string` 返回值改 `.value()` 即可保持旧行为，但**建议检查 `error()`**，否则又回到静默吞失败。

**富格式族（files / uri-list / HTML / 自定义 MIME）**：`available_formats()`、`set_payload(mime, bytes)` / `get_payload(mime)`、`set_files(paths)` / `get_files()`、`set_html(html)` / `get_html()`。要点：

- **MIME 词汇表单一真源**是 `app/mime_types.h` 的常量表（`AURORA_MIME_*`，命名空间作用域 `constexpr std::string_view`）：`text/plain`、`text/uri-list`、`image/png`、`text/html`、`aurora/widget`（应用内拖拽既有词汇），另附 `is_known_mime()`。剪贴板侧与**系统拖放**侧同引此表（拖放事件结构本身用裸 `std::string`，因为 `event/` 不依赖 `app/`；两侧取值一致由常量表保证），各处禁止就地硬编码 MIME 串。
- **`available_formats()` 如实反映此刻能读到什么**：平台路径上由已登记的后端按平台机制枚举（Win32 `EnumClipboardFormats`、macOS `NSPasteboard.types`，只列本库认识且确实持有的格式）；后端未登记时退回既有机制覆盖的档（`text/plain` 三平台、`image/png` 仅 Windows）；测试侧 memory 后端下反映实际写入的格式。**不因「API 已声明」就谎报可用**。
- **`text/uri-list` 编解码是纯逻辑**（`src/aurora/app/uri_list.h`，无平台依赖）：编码逐条路径产出 `file://` URI（空 authority 的第三个斜杠按需补出，空格等保留字符 `%XX` 大写十六进制），行以 CRLF 结尾；解码容错 CRLF / LF / CR 三种分隔符、忽略空行、`file://` 行百分号解码为本地路径并还原盘符形态（`file:///C:/x` → `C:/x`；POSIX 绝对路径的前导 `/` 保留）。**非 `file` scheme 的行（`http://` 等）不映射为路径、静默跳过**——`get_files()` 只返回可映射为本地路径的条目，完整原始行经 `get_payload(AURORA_MIME_URI_LIST)` 取得；全部条目被跳过时是 `Ok(空清单)`。解码出口另有结构性闸门：带内嵌 NUL / 控制字节（含百分号编码后现形的 CRLF）、独立 `..` 段、空条目或非空 authority 的条目按同一口径静默跳过；反斜杠、盘符与 UTF-8 多字节序列属合法路径字符，逐字节往返契约不变。**过滤不等于授权**——库不触碰文件系统，路径是否落在允许目录内、符号链接与权限由调用方负责。`set_files` **只接受本地路径**（URL 类内容走 `set_payload`），与解码侧口径对称。
- **空口径沿旧约**：格式不存在 = `Ok` 空值（空内容不是失败）；空串 / 空清单 / 空字节写入 = no-op，**保留既有内容**；`mime` 为空串是调用方参数错（`GeneralInvalidArgument`）。
- **平台实现现状**：Win32 与 macOS 两腿的富格式、惰性提供与所有权通知已接线（见下两条）；X11 / Wayland 的富格式仍按 `ClipboardFormatUnsupported` 报错，接线另行安排——selection 与 `wl_data_device` 的语义与 Win32 不同源（所有者协商走 `TARGETS`、惰性提供由 selection owner 应答），不共用同一座桥。测试侧 memory 后端已覆盖富格式往返。

**惰性提供、监听与清空（`ClipboardOffer` 同址扩充，不新开门面类）**：

- **`set_offer(ClipboardOffer)` 注册延迟渲染要约**：各格式的数据在真正被读取时才经 `provide` 回调生成（对标 Win32 `SetClipboardData(format, NULL)` 的 `WM_RENDERFORMAT`、macOS pasteboard promise、GTK4 `GdkContentProvider`）。注册后回调**一次都不被调用**；读取某格式时只对该格式回调一次。`formats` 为空或 `provide` 为空回调是调用方参数错，返回 `general-invalid-argument` 而非静默成功。
- **渲染结果只生成一次并缓存**（对标平台 `WM_RENDERFORMAT` 后由系统托管）；`provide` 返回 `Error` **不缓存**，每次读取各自重试提供。重复注册以新要约**整体替换**旧要约（含其已渲染缓存）。
- **与立即写混用合法且互不覆盖**：同一份内容上一格式走 `set_payload` 立即写、另一格式走要约惰性声明，两者都能被读到且结果各自正确；立即写的格式不触发惰性回调。同一 MIME 被随后的**非空**立即写通道写入时，该格式自要约改由立即写接管（与平台「后写者接管该格式」同款）。
- **提供失败口径**：`provide` 返回 `Error`（或为空而该格式被真正请求）时读取侧拿到 `clipboard-provider-failed`（`retryable = false`——同一笔数据是否重试由应用决定，库不代做重试），而非既有三枚之一。
- **`on_event(kinds, callback)`**：唯一订阅入口，`kinds` 是 `ClipboardEventKind` 位掩码（`ContentChanged` / `OwnershipLost`），**必填**且至少一类；返回既有 `Subscription` 作为注销凭证（析构或 `reset()` 即注销，注销不需要监听机制）。
  - **纯多播**：同一回调注册几次就收几次，互不替换；派发按注册先后（FIFO）取**注册快照**逐条调用——回调内新注册的条目**下一轮**才生效，回调内取消的条目**立即**停止接收（含本轮尚未轮到的后序条目）。
  - **owner 守卫形态** `on_event(Widget&, kinds, callback)`：owner 必须由 `std::shared_ptr` 托管（`weak_from_this()` 可用），否则注册失败 `general-invalid-argument`——弱守卫无从建立时静默退化为强引用会拖长控件生命周期。owner 销毁即停止投递；派发永远逐条判活。
  - **入口侧惰性清扫**：维护带守卫条目计数，计数为 0 时任何入口都不清扫（纯句柄形态零开销）；计数 > 0 时**全部公共入口**按 5 秒时间窗口节流整表回收（`core::current_timestamp()`），用于释放 owner 已销毁的条目内存。`clear()` 只清内容，不注销监听。
  - **失败口径**：空回调或空 `kinds` 为 `general-invalid-argument`；请求 `ContentChanged` 而本平台无监听机制时**注册即失败**，返回 `clipboard-listen-unsupported`（`retryable = false`，机制缺失是稳态）；只请求 `OwnershipLost` **恒成功**且不做能力校验（所有权丢失来自既有平台通知）。宁可如实报错，也不让调用方逻辑静默失效，与 `available_formats()` 「不因 API 已声明就谎报可用」同款定调。
  - 回调在派发线程上串行调用，实现须轻量、不得触发重布局或再次读写剪贴板。
- **所有权丢失语义**：别的进程清空 / 覆写剪贴板（Win32 `WM_DESTROYCLIPBOARD` 与 owner 窗口销毁、macOS `pasteboardFinishedWithDataProvider:` 配合 `changeCount` 区分「数据已供完」与「所有权易主」、X11 `SelectionClear`、Wayland `wl_data_source.cancelled`）触发 `OwnershipLost`，与 `set_offer` 成对，用于释放惰性提供所依赖的缓存与临时资源；未持有惰性要约时不触发（没有可失去的所有权的要约）。所有权丢失是**正常态不是故障**，走回调而不产出错误码。
- **`clear()` 与空写入语义相反**：`clear()` 是**主动清空**（清空后 `available_formats()` 返回 `Ok(空清单)`；错误口径 `ClipboardAccessFailed` / `ClipboardWriteFailed` / `GeneralNotSupported`）；而空文本 / 空图像 / 空字节 / 空清单的 `set_*` 是契约内 no-op、**保留既有内容**。二者并列写明以防误用。监听注册不是内容：`clear()` 清内容（要约即所有权声明，随内容一并清空），监听注册留存。
- **两条通道要约同构**：`ClipboardOffer` 与拖出侧 `DragOffer`（§8.9）字段形态一致（格式清单 + 同签名 `provide`），MIME 取值同出 `app/mime_types.h`——同一个 `provide` 回调可同时交给两条通道；两侧不合并（`event/` 不依赖 `app/` 的分层约束），取值一致由常量表保证。
- **平台接线现状（Win32）**：富格式（文件清单 / HTML / 自定义 MIME / uri-list）与惰性提供、所有权通知、变更监听、`clear()` 已接至 `src/aurora/window/detail/win32_clipboard.cpp`，经**进程级后端单槽**（`src/aurora/app/detail/clipboard_backend.h`）注入门面——单槽未登记即「本进程无富格式机制」，沿用 `ClipboardFormatUnsupported` / `ClipboardListenUnsupported`，不谎报。文件清单走 `CF_HDROP`（另在同一打开态内并存 `uri-list` 注册格式，两者是同一份语义的两种线上形态），HTML 按 `CF_HTML` 组帧，自定义 MIME 经 `RegisterClipboardFormat` 注册后按名读写；`CF_HDROP` 与 `CF_HTML` 的字节布局由零平台头折算层（`src/aurora/window/detail/clipboard_win32_translate.h`）承载，可在无头 CI 上逐字节断言。
- **平台接线现状（macOS）**：`src/aurora/app/detail/macos_clipboard.cpp` 把同一张函数表接到 `NSPasteboard` 的 general pasteboard——`text/plain` → `public.utf8-plain-text`、`image/png` → `public.png`、`text/html` → `public.html`、其余 MIME 以字面量作自定义 type；文件清单以 `NSURL` 数组写入（`public.file-url`）并在同一次写入中并存 `text/uri-list` 文本档，读取优先原生清单、缺失时回退文本档；惰性提供经 `NSPasteboardItem` + `NSPasteboardItemDataProvider`（`provide` 按请求的 MIME 逐条兑现），所有权丢失经 `pasteboardFinishedWithDataProvider:` 用写入后记录的 `changeCount` 区分「数据已全部提供」与「所有权易主」，只有后者触发 `OwnershipLost`。后端与窗口宿主无关（pasteboard 是应用级资源），门面首次查询后端时自举登记；**变更监听经 `changeCount` 轮询补齐**：`NSPasteboard` 没有系统变更通知，节拍状态机（`clipboard_change_poll.h`，节拍重读 + 稳定一拍派发一次，典型派发延迟不超过两个节拍）由 `MacOSSurface::poll_platform_events` 每帧驱动、`wait_events` 收敛到下一拍承担空闲期感知，无订阅者时零读取零唤醒；`set_change_listener` 槽位已填报（纯能力探针），`on_event` 请求 `ContentChanged` 在 macOS 上可用。
- **平台接线现状（X11）**：`src/aurora/window/detail/x11_clipboard.cpp` 把同一张函数表接到 X11 的 `CLIPBOARD` 选择（`Selection` 异步协议），桥由 `X11Surface::Impl` 持有，`install()` 失败即整条富格式通路降级并留 WARN（不谎报已有通路）。填的是**九枚**入口——`set_payload` / `get_payload` / `set_files` / `get_files` / `set_html` / `get_html` / `set_offer` / `available_formats` / `set_change_listener`；`set_text` / `get_text` / `set_image` / `get_image` / `clear` **刻意不填**，仍由门面走 `xsel` / `xclip` 外壳。两路落到同一枚 `CLIPBOARD` 选择，后写者接管（与 Win32「后写者接管该格式」同义）。**惰性提供天然成立**：`set_payload` / `set_offer` 只经 `XSetSelectionOwner` 声明所有权，数据在别的进程发 `SelectionRequest` 时才渲染送达；超过单属性直送上限的载荷双向走 **INCR** 分片（读入靠本窗口私有属性的 `PropertyNotify` 推进，写出发块靠请求方窗口的同名通知）。**变更监听**经 XFIXES 的 selection-owner 通知（含 client-close / window-destroy 两类），扩展不可用时 `set_change_listener` 如实返回 `clipboard-listen-unsupported`。**多窗口**：后端表是进程级单槽，由最近登记的存活桥接管，先关的窗口不拆仍在世窗口的通路；读本地内容必须落在当前 owner 桥——同步等待期间没人泵 owner 窗口的 `SelectionRequest`。
- **平台接线现状（Wayland）**：`src/aurora/window/detail/wayland_clipboard.cpp` 把同一张表接到 `wl_data_device` / `wl_data_source`。**不复刻 `wl_data_device`**——它每 seat 唯一、与拖放共用同一枚，故由拖放桥把 `selection` 的 `wl_data_offer` 与名称清单经 `set_clipboard_forwarder` 转交本桥，本桥只额外建 `wl_data_source` 并用那枚 device 的 `set_selection` 声明所有权。**写侧必须带真实输入 serial**：协议要求该 serial 来自本客户端某次真实输入，编造或复用陈旧值会被合成器静默拒绝，故无输入通路时如实报 `clipboard-write-failed` 而不声明。**读写节奏刻意不对称**：`get_payload` 在原地同步读完（管道读 + 墙钟超时），`wl_data_source.send` 则非阻塞、由帧循环的 `tick()` 逐帧推进（对端节奏不可控，同步写会钉死 UI 线程）。**变更监听恒支持**（`selection` 事件不需要额外扩展）；所有权丢失由 `wl_data_source.cancelled` 触发。`set_text` / `get_text` / `set_image` / `get_image` / `clear` 与 X11 同口径不填，仍走 `xsel` / `xclip`；多窗口同样是最近存活桥接管进程级单槽。
- **清空语义**：`clear()` 三腿均已接线（Win32 `EmptyClipboard`、Linux `xsel --clear`、macOS `pbcopy` 空输入重写 pasteboard）；macOS 上重写 pasteboard 会使既有惰性要约失效，provider 的 finished 回调按上述 `changeCount` 判定触发一次所有权丢失。
- **三件以 owner 窗口为投递目标**：`WM_RENDERFORMAT`（惰性提供）、`WM_DESTROYCLIPBOARD`（所有权丢失）、`AddClipboardFormatListener` / `WM_CLIPBOARDUPDATE`（变更监听）**都以剪贴板 owner 窗口为投递目标**——`OpenClipboard(nullptr)` 不建立 owner，延迟渲染因此没有投递目标。故它们随 `Win32Host` 存活而成立：owner 取**最近登记的存活窗口**（覆盖式登记），该窗口销毁即退位并触发一次 `OwnershipLost`；**无窗口时 `set_offer` 与 `on_event`（`ContentChanged`）如实报不支持**，这是平台事实而非降级。`WM_RENDERFORMAT` 处理期间剪贴板由请求方持有，本方不再 `OpenClipboard`，只提交数据。
- **接线后 `clipboard-format-unsupported` 的适用边界收窄**：只在「该平台确实没有对应格式」时成立；「本平台有但本库没实现」与「本平台没有」是两件事，混在一起就是谎报——与 `on_event`「无机制即如实报错」同款定调。
- **桌面四腿均已接线（Win32 / macOS / X11 / Wayland）**：X11 / Wayland 两桥落 `src/aurora/window/detail/x11_clipboard.{h,cpp}` 与 `wayland_clipboard.{h,cpp}`，与 Win32 / macOS 共用同一个进程级后端单槽与同一套门面语义，但各自按 selection 语义实现——X11 走 `TARGETS` 协商 + `SelectionRequest` 应答 + ICCCM `INCR` 双向分片，读入侧带墙钟超时（对端挂死不会永久阻塞帧循环）；变更监听靠 XFIXES 扩展，构建期要求 `libXfixes`（缺项 configure 期 FATAL），运行期扩展缺失则 `on_event` 请求 `ContentChanged` 时如实报 `ClipboardListenUnsupported`（XFIXES 事件在 `XEvent` 联合里没有成员，桥按结构体前导布局 `memcpy` 取一份，避免 union 类型双关）。Wayland 走 `wl_data_source` 写侧（非阻塞、逐帧 `tick()` 推进）与 selection 事件读侧；`wl_data_device` 每 seat 唯一，剪贴板桥复用拖放桥创建的那一枚，selection offer 的所有权转交剪贴板桥、MIME 名由拖放桥的转发器按增量送达；变更监听由 selection 事件恒支持。**Wayland 声明所有权需要真实输入事件 serial**（`set_selection` 的协议实参，libwayland 公开 API 不提供「当前 serial」查询）：表面在指针按键与键盘按键路径记录 `last_input_serial`，桥经 hooks 取用；无 serial 时 `set_payload` / `set_offer` 如实报 `ClipboardWriteFailed` 且不声明所有权——不伪造 serial 去赌协议合法性。文本 / 图像 / `clear()` 在 Linux 仍沿既有 `xsel` 路径（口径见上「清空语义」条），富格式与它们落到同一 CLIPBOARD 选择、后写者接管。
**仍缺位的方向**：wasm 与 Headless 无 OS 剪贴板机制，`Clipboard` 只走内建最小实现，富格式在其上如实报 `ClipboardFormatUnsupported`——「本平台有但本库没实现」与「本平台没有」仍不混谈。

**控件层（`TextInput` / `Text` / `RichTextEdit` 的主修饰键+C/X/V）**：这里的「主修饰键」指 Windows / Linux 的 Ctrl、macOS 的 ⌘，判定只经 `has_primary_modifier`（折算口径见 [`05-event-navigation.md`](../05-event-navigation.md) §2.2）。这些快捷键路径无 `Result` 出口（`on_key_event` 返回 `void`），故失败经 `Diagnostics::warn(msg, where, code)` 上报——桥接 Logger 且进 `Diagnostics::report()` 收集，机器可读，与 `widget.cpp` / `timer.h` 既有口径一致。同时快捷键语义随失败收紧：

- **主修饰键+X 只在复制成功后才删选区**：剪贴板写入失败时保留选区与内容（剪切 = 复制 + 删除，复制没成就不该半程提交造成内容丢失）。
- **主修饰键+V 读失败视为空剪贴板**：不插入任何内容，同时上报 `Diagnostics::warn`。
- 只读态的降级路径（主修饰键+C / 主修饰键+X 仅复制、主修饰键+V 忽略）不变。

**测试侧 memory 后端（不在公共头）**：进程内 memory 后端整体位于 [`tests/framework/clipboard_memory_backend.h`](../../../tests/framework/clipboard_memory_backend.h)，经内部接缝 [`clipboard_backend.h`](../../../src/aurora/app/detail/clipboard_backend.h) 注册到与平台后端**同一张全通道函数表**——`set_text` / `get_text` / `set_image` / `get_image` / `clear` / `set_payload` / `get_payload` / `set_files` / `get_files` / `set_html` / `get_html` / `set_offer` / `available_formats` 全部由该表承载，不触碰系统剪贴板。公共头不再保留任何 test-only 成员，门面也不再有测试宏分支。

- 测试侧入口：`install()` 清空内容并安装（同时模拟「有变更监听机制」）、`reset()` 仅清内容、`remove()` 卸载并清空（返回此前是否安装）、`installed()` 查询安装态、`set_listen_supported(bool)` 模拟有无监听机制（不填 `set_change_listener` 字段即无机制）、`emit_change()` / `emit_ownership_lost()` 经 `clipboard::detail::fire_change()` / `fire_ownership_lost()` 与真实平台桥共用同一条派发路径。
- 被测的始终是产品代码本身：门面每个入口只做「表里有该字段则委托」的一次判断，不存在与平台路径并行的第二实现。
- 该后端随测试框架编译（`tests/framework/*.cpp` 由构建自动收集），不依赖 `AURORA_ENABLE_DEBUG`，Release 测试构建同样可用。

**Linux/macOS 实现（及为何测试不得断言系统剪贴板）**：非 Win32 平台经 `xsel`/`xclip`（macOS `pbcopy`/`pbpaste`）外壳进程中转（`popen`），并在作用域内把 `SIGPIPE` 置为忽略，避免工具缺失或无显示时子进程立即退出导致写已关闭管道把本进程杀掉。该路径的 selection 所有权是**异步**的（xsel 二次写入依赖既有守护进程交接、xclip 常驻等待读者），内容读回还受各工具的换行约定影响——因此**仓库测试禁止用系统剪贴板做内容断言**（既非确定，也不是 aurora 自身的契约）：`itest_text_selection` 的 Ctrl+C 复制用例改为先断言环境无关的选区范围，再经测试侧 memory 后端（`clipboard_memory::install()`）断言复制内容，用例末尾卸载；选区/焦点/按键消费断言不依赖该后端。

> 本节续见：[08-platform-shell-3.md](08-platform-shell-3.md)
