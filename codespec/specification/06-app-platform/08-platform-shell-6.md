# 06-app-platform / 平台 Shell（续5）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

### 8.10 最近文档（`app/recent_documents.h`）

`RecentDocuments` 是应用级「新 → 旧」有序集合，供「文件 → 最近打开」类菜单消费；形态与 `ScrollStorage`（§9.3）同构——进程级单例 + `Preferences` attach / detach + 内存优先懒回读，**但不引入 `Scope`**：最近文档是应用级全局语义（多窗口共享同一列表），不是窗口作用域状态。

- `instance()`（进程级单例，懒构造）、`AURORA_MAX_ENTRIES = 16`（容量上限，声明处可见；**无运行期 setter**，避免「设置与容量不一致」的第二真源）、`AURORA_GROUP_NAME = "recent_documents"`（持久化分组名）。
- 会话内读写：`add(path)`（同路径去重并置顶、超容量淘汰最旧；空路径 no-op）、`list()`（新 → 旧序值拷贝）、`clear()`（清内存并打墓碑）、`size()`、`clear_all()`（测试与重置用）。
- OS 投影读写：`project_to_os()`（把当前列表折成投影计划后整体投递给 OS；空计划是成功的 no-op，幂等由平台侧记录去重）、`clear_os_projection()`（撤销本进程投影记录内的条目）。两者都**只**动 OS 侧，不改内存列表、不写 `Preferences`。
- **路径口径：只做字符串级存取**——不校验文件是否存在、不做路径规范化（`..` / 相对路径 / 大小写差异一律按原样字符串比较）。理由：本类在主线程且不触碰文件系统，读存在性会引入不可测的 IO 副作用与竞态；「最近文档里留着已删文件要不要显示」是应用侧决策。
- **持久化信封**：分组下单键 JSON 数组 `{"documents":[...]}`。与 `ScrollStorage` 的「每键一条目」是**有意分歧**：最近文档是有序集合、顺序即语义，用索引当键会把顺序编码进键名，墓碑与重排逻辑都不必要地复杂。`sync()` 只写 `Preferences` 内存并通知订阅者，**落盘由 `App` 的 `flush()` 决定**（与 `ScrollStorage` 同口径）；读取懒回读，不做全量预热。
- **宽容降级**：读缺失或信封损坏（值非数组、元素非字符串）得到空列表，不抛错、不清除用户数据。
- **无内置变更通知**：本类只管存取，菜单刷新由调用方在 `add` / `clear` 后自行驱动（同 `ScrollStorage` 口径，避免引入第二套通知机制）。
- **OS 投影是显式动作**：`add` / `clear` **不**触碰 OS 侧，推送只由 `project_to_os()` 发起、撤销只由 `clear_os_projection()` 发起（两者均返回 `Result<void>`）。理由：投影改的是 OS 状态（可能被系统审计或同步），而撤销一条已推给 OS 的记录比不推麻烦得多——文档「打开成功」才该进最近列表，而打开失败也常常已经走过 `add` 的调用点。时机归应用。
- **投影计划（`src/aurora/window/detail/recent_documents_translate.h`，零平台头）**：`build_projection_plan(list, max_entries)` 把内存列表折成平台无关的投递清单——去空串、按 `max_entries` **从尾部（最旧）截断**（新→旧序下保住最近的那几条）、按首次出现去重、空列表得空计划；**不做路径规范化**（与上方路径口径同源：相对路径与不存在的路径原样进计划，由应用在 `add` 前自行决定）。折算层另持进程级**后端单槽**（`ProjectionBackend{max_entries, project, clear}` + `register` / `unregister` / `projection_backend()`），槽的登记与注销由平台桥负责，折算层不含任何 OS 调用，因此计划规则可无头单测。
- **Win32 桥（`src/aurora/window/detail/win32_recent_documents.h`，内部头）**：`SHAddToRecentDocs(SHARD_PATHW, path)` 逐条投递，资源管理器「快速访问 → 最近使用」与任务栏跳转列表同源。三条如实申报的平台事实：① 该 API 返回 `void`、无回执（`GetLastError` 也不是它的约定失败通道），故「成功」的确切含义是**已投递给 OS**，不等于 OS 已落记录；② 快捷方式的实际写出**晚于**返回（实测毫秒级迟到），所以任何「调用后立即读 OS」的判据都要有界轮询，撤销侧也据此**只销「确认删掉了」的账**、其余留账待下次撤销认领；③ 用户在系统设置里关掉「在跳转列表中显示最近打开的项目」（`HKCU\...\Explorer\Advanced\Start_TrackDocs=0`）时该 API **静默无操作**，桥读这条注册表作为可证旁证、如实返回 `platform-unavailable`，不谎报成功。可证的失败只有三处：UTF-8→UTF-16 转换失败、用户 Recent 目录取不到 / 枚举失败、上述追踪开关关闭。
- **撤销没有 OS API**：OS 侧最近文档是**用户级全局集合**，既无「清空」也无逐条撤销标志。落地形态是桥维护一份**本进程投影记录**，撤销时枚举 `%APPDATA%` 下的 `Microsoft\Windows\Recent\*.lnk`、经 `IShellLinkW` 解析每条的真实目标、只删目标命中记录的条目（按大小写不敏感比较，Windows 路径本不敏感），并 `SHChangeNotify` 通知壳刷新。两条边界：同一文件若也被别的应用打开过，那条快捷方式属**共享记录**，撤销对它同样生效；注册表侧按扩展名的 MRU（`HKCU\...\Explorer\RecentDocs`）是用户全局的二进制 MRU，改写需自备 `MRUListEx` 重排、写坏会污染别的应用的记录，**本库不碰**。
- **macOS 桥（`src/aurora/window/detail/macos_recent_documents.h`，内部头）**：`NSDocumentController` 的 `noteNewRecentDocumentURL:` 逐条投递——macOS 上「最近打开」的一等入口，Dock 的「最近使用的文稿」与应用内系统菜单同源。四条如实申报的平台事实：① 投递**没有回执**（返回 void），成功的含义是「已交给 NSDocumentController」，不是「OS 已落盘」；② `clearRecentDocuments:` 清的是**整个应用**的最近文档集合（AppKit 无逐条移除 API），作用域比 Win32 桥「只删本进程记账的 .lnk」更宽；③ 条目上限取 `NSRecentDocumentsLimit` 的系统默认 10，小于本库 store 的 16，由折算层按新 → 旧截断；④ `NSDocumentController` 只对**已签名的 `.app` 包**真正记录，裸可执行文件调用成功但集合恒空——真机探针因此封装为 ad-hoc 签名的 `.app`，裸形态按环境不可用申报。可证的失败只有 UTF-8 → `NSString`/`NSURL` 形态转换失败与 controller 不可用。
- **失败隔离**：投影 / 撤销的失败**不回滚、不改动应用内列表**，也不触发 `Preferences` 写入——`list()` 在投影前后同源同值（判据见 `utest_recent_documents_translate` 与真机探针）。能力位缺位的平台返回 `recent-documents-projection-unsupported`（`retryable = false`），应用内一致列表照常可用；Linux 三形态因此保持「应用内一致、OS 侧缺位」形态（macOS 桥已落地，不在此列）。
- **宿主持有**：桥以引用计数守卫（`Win32RecentDocumentsBridge`）由 `Win32Host::Impl` 持有，销毁期先散守卫再放窗口（与输入法桥 / 拖放桥同款纪律）；通路本身与 `HWND` 无关，故无宿主进程（纯命令行 / 无窗应用）由 `project_to_os()` 侧的按需自举取得同一条通路——「先记文档、后建窗口」同样能投影。macOS 同款：`MacOSRecentDocumentsBridge` 由 `MacOSSurface::Impl` 持有，无窗口宿主由 `macos_recent_documents_ensure_registered()` 自举。

回归：`utest_recent_documents`（去重置顶 / 容量淘汰 / 顺序 / 持久化往返 / 空口径 / 损坏信封降级）+ `utest_recent_documents_translate`（投影计划四规则、能力位矩阵（含 macOS 为 true）、显式性、后端失败隔离、无后端时报 `projection-unsupported`）。真机：`aurora_verify_win32_recent_documents`（独立取证「投影后 OS 出现条目 / 重复投影幂等 / 撤销后消失 / 撤销不碰 store」，见 [`../../BUILD_OPTIONS.md`](../../BUILD_OPTIONS.md) §2.4）与 `aurora_verify_macos_recent_documents`（同一组判据的 macOS 形态，封装为 ad-hoc 签名 `.app`，经 `recentDocumentURLs` 独立取证）。

---

### 8.11 文档输出（`app/document_output.h`）

`PageMargins` / `PageSpec` / `page_content_raster()` / `export_pdf()` 是跨平台、无 OS 依赖的文档合成层：**每页先按纸张几何用软件 `Painter` 光栅化，再作为图像嵌入 PDF**。它与 §8.12 的打印会话共用同一份页面描述，但不依赖任何平台桥——任何能把文件写出去的环境都能导出（含无头 CI）。

五条约束是硬条款，任一条含糊都会产出「看起来对、形体错位」的 PDF：

- **页边长用物理单位，不用 dp**：`width_mm` / `height_mm` / `PageMargins.*_mm` 一律毫米，`dpi` 只决定栅格密度。A4 210×297mm 折到 96 dpi 是 793.7 dp，**整数 dp 表达不了**；写成 `size_dp` 等于先在纸张几何上损失约 0.4% 再一路传到每页像素。内容侧仍走 dp 绘制路径，由本层把 dp 映射到页内容区的物理像素。
- **物理像素数以 Painter 的读回值为唯一真源**：`page_content_raster()` 走 `set_scale(dpi / 96.0F)` → `begin(内容区 dp)` → 读 `width()` / `height()`（`Painter` 按 dp × scale 四舍五入）。本层不另算一套 `ceil` / `round`——两套规则会差一个像素，而这种差错在肉眼走查里看不出来。
- **先合成到不透明底色再嵌入**：`Painter` 帧缓冲是 RGBA8 直色，未绘制区域是透明黑，而 `DeviceRGB` 图像 XObject 不带 alpha 通道；直接嵌等于丢掉 alpha，未覆盖区域会印成黑块。`export_pdf()` 在回调之前先铺 `PageSpec::background`（默认纸白），回调之后再合成一次——**进入写出器的位图 alpha 恒为 255**，这一条由单测逐像素断言，不是纸面承诺。
- **多页落在签名上**：`export_pdf(path, spec, page_count, draw)` 收「页数 + 逐页绘制回调」；回调每收到一枚已 `begin()` 的内容区 `Painter` 就画一页，页边界由调用方决定。只收一棵树的 `export_pdf(scene, spec)` 形态与「多页边界由调用方决定」自相矛盾，故不提供。
- **不复用既有离屏通道**：`render::offscreen` 的 `render_to_image` 明写「逻辑像素 = 设备像素」、无 device pixel ratio 形参、缩放恒为 1，出不了 600 dpi 的页；`Application::render_to_png` / `Scene::render_to_png` 是**屏幕密度快照**，不是文档路径。两条通道不混为一谈。

PDF 写出器（`src/aurora/render/detail/pdf_writer.h`，内部头）产 PDF 1.4：Catalog / Pages / Page / 内容流 / 图像 XObject（`/DeviceRGB`、8 bpc、`/Filter /FlateDecode`）+ xref 表与 trailer，输出**确定性**（同输入逐字节一致）。内容流只做一次 `cm` + `/Im0 Do`（垂直翻转放在矩阵里），**没有文本操作符**——这是栅格入 PDF 的机械证据，单测遍历内容流断言无 `BT` / `ET` / `Tj` / `TJ` / `Tf`，后续提案不得把它顺手宣称成矢量能力。`FlateDecode` 按 ISO 32000 是 **zlib 包装**（RFC 1950 两字节头 + Adler-32 尾），由写出器自带的 stored DEFLATE 块（RFC 1951 BTYPE=00）编码器产出，不链 zlib；压缩率不是本通道的目标（真源是帧缓冲）。

三条局限如实申报：**文本不可选择、不可搜索**（页面里只有图像 XObject，没有字形与 ToUnicode 映射）；**放大会失真**（位图按页 DPI 采样，超出即插值放大）；**文件体积随页数线性膨胀**（每页一幅独立图像）。要做矢量文本须给 `Painter` 增加记录式后端，并把 DisplayList 语义映射到 PDF 操作集（渐变、bidi 重排后的字形 advance、`.notdef` 回退、CIDFontToWidth 与 ToUnicode CMap），代价远超「打印出来是对的」这个主诉求，本批如实申报局限，不暗示超越实际的能力。

**为什么不设能力位**：文档输出是纯库内能力，不依赖任何 OS 机制；设位会污染「能力位 = OS 机制存在性」这条既有口径。它缺依赖时走既有的 `io-image-encode-failed`，目标文件写不出去走 `io-file-not-found`，参数非法（页尺寸 / 边距 / DPI / 页数 / 页尺寸漂移）走 `general-invalid-argument`，不新开错误域。

回归：`utest_document_output`（页面折算三组：96 dpi / 600 dpi / A4 内容区在 96 dpi 下非整数；PDF 头标识与版本、对象与 xref 偏移、`FlateDecode` 流解压回读等于输入 RGBA8、无文本操作符、逐页 alpha 恒 255、逐页回调升序）。

### 8.12 打印会话（`app/document_output.h`）

`print_targets()` 返回 `Result<std::vector<PrintTarget>>`（`id` / `name` / `is_default`）；`PrintSession` 是移动语义的 RAII 会话：`open(target_id, spec)` → 逐页 `submit_page(const Image &)` → `finish()` / `abort()`，`is_open()` 可查。

- **空集合不是错误**：机器上没有任何打印机时 `print_targets()` 返回**空列表配 `Ok`**——上层据此弹「没有可用打印机」；`print-session-unsupported` 只在机制缺位时出现，两者不互相顶替。
- **页尺寸与不透明度**：`submit_page` 要求位图尺寸等于 `page_content_raster(spec)` 的读回值、像素为 RGBA8；提交前自动合成到 `PageSpec::background`，后端只会收到不透明位图。`finish()` 幂等（已结束 / 空会话为空操作），`abort()` 与析构都会收口未完成会话；提交失败不改会话状态，调用方可继续提交或中止。
- **打印面板一律自绘**：本库是 UI 库，目标选择与页面预览由应用用 `Painter` 自绘（`print_targets()` 提供候选、`export_pdf` 同款页面描述提供预览），**不弹系统打印对话框**。理由有二：避免为 Linux 引入 GTK 依赖（本库迄今零 GTK 依赖），且保证三平台观感一致。macOS 侧显式 `setShowsPrintPanel:NO` / `setShowsProgressPanel:NO`，不是漏了系统面板。
- **三平台落法不对称，并如实说出来**：Windows 用打印后台处理程序（`EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS)` 枚举、`GetDefaultPrinterW` 标默认、`CreateDCW("WINSPOOL", ...)` + `StartDocW` / `StartPage` / 位图传输 / `EndPage` / `EndDocW` 提交页）；macOS 用 AppKit（`NSPrinter.printerNames`、`NSPrinter` 按名取目标、`NSPrintInfo` + 自绘 `NSView` 的 `NSPrintOperation`）；**Linux 不声称原生打印会话**——本库不引入 libcups（第三方形态全是 vendored 源码，系统动态库是第一次开的口子，为此换来一段打印会话这笔账本批不认），能力位如实为 `false`，替代路径是 `export_pdf()` 后交给默认处理程序。**未决项已收口**：本批不引 CUPS；若日后引入，须先在本文与 [`../../BUILD_OPTIONS.md`](../../BUILD_OPTIONS.md) 登记 CMake 变量与能力位翻位口径，不得先翻位再找补。
- **错误口径**：机制缺位 `print-session-unsupported`（`kind = unsupported`，`retryable = false`）；机制在但这一回没成 `print-session-failed`（`kind = io`，`retryable = false`，detail 点名打印机 / 后台处理程序 / 页面被拒）。枚举失败与「没有打印机」分开报。

回归：`utest_document_output`（空系统为 `Ok(空)`、目标清单透传、无后端报 `unsupported`、页尺寸不符与参数非法被拒、提交前合成不透明）。真机：`aurora_verify_document_output`（导出 PDF 并复核结构、枚举目标、打开会话提交页；见 [`../../BUILD_OPTIONS.md`](../../BUILD_OPTIONS.md) §2.4）。

### 8.13 URL 方案注册与单实例转交（`app/url_scheme.h`、`app/single_instance.h`）

`register_url_scheme(scheme, display_name, identity)` / `unregister_url_scheme(scheme, identity)` / `is_url_scheme_registered(scheme)` / `registered_url_scheme_owner(scheme)`。折算层（`src/aurora/app/detail/shell_integration_translate.h`，零平台头）负责 RFC 3986 方案文法（`ALPHA *( ALPHA / DIGIT / "+" / "-" / "." )`）与保留方案拒收（`http` / `https` / `file` / `mailto` / `ftp` / `ftps` / `tel` / `sms` / `data` / `javascript` / `about` / `ws` / `wss` / `ssh` / `urn` / `ldap` / `gopher` / `news`），三平台桥共用同一份判定；文法非法与保留方案都落 `general-invalid-argument`，但 message 分别点名「不符文法」与「属保留方案」，而不是同一句笼统失败。

- **注册落点全为用户级**：Windows 写 `HKCU\Software\Classes\<scheme>`（`URL Protocol` 标记 + `DefaultIcon` + `shell\open\command` 的 `"<exe>" "%1"`），不碰需要提权的 `HKLM`；Linux 写 `$XDG_DATA_HOME/applications/aurora-url-<scheme>.desktop`（`MimeType=x-scheme-handler/<scheme>`）并在 `$XDG_CONFIG_HOME/mimeapps.list` 的 `[Default Applications]` 登记 `x-scheme-handler/<scheme>=<desktop id>`——方案处理器按定义就是「该方案唯一的处理器」，这条与 §8.14 文件关联的「不抢默认」边界不冲突；macOS 的 `CFBundleURLTypes` 是**包内静态声明**，运行期只在已声明时刷新 Launch Services 登记，不在 `.app` 包内或未声明时返回 `url-scheme-failed` 并点名 `CFBundleURLTypes`（能力位仍 true——机制在、桥已接）。
- **撤销先验归属**：`unregister_url_scheme` 先查当前归属——归属为空视为**幂等成功**；归属是别的应用则**一个字节都不改**并返回 `url-scheme-failed`、message 带上对方的命令模板 / desktop id。「撤销」不得越过别人的登记。macOS 没有按方案撤销的公开 API，故撤销在验明归属后如实返回 `url-scheme-unsupported` 并提示从 `CFBundleURLTypes` 删条目重建包。
- **单实例是深链的另一半**：只补注册不补转交，用户点链接的观感就是「闪一个新的空窗口」。`SingleInstance::instance().acquire(identity)` 返回 `Primary` / `Forwarded` / `FallbackNewInstance`；`set_on_uri_received(cb)` 供首实例在存续期内接收后续唤起（重复登记替换旧回调），`poll()` 排空平台通道（**Linux 必须由应用每帧调用**；Windows / macOS 由消息泵推进、此函数为空操作），`release()` 幂等，`is_primary()` / `instance_key()` 可查。未登记回调时收到的 URI 留在队列里、不丢。
- **交付必须有人负责后果**：`Forwarded` 的语义是「已送达并确认」。Windows 用 `Local\AuroraInstance_<key>` 有名互斥量判首实例、隐藏消息窗上的 `WM_COPYDATA` 送 URI 并等 `Local\AuroraInstanceAck_<key>` 事件（3 秒超时）；Linux 把 URI 写进首实例的用户私有 Unix 套接字（4 字节长度前缀 + URI）并逐条等 `'A'` 确认。确认超时 / 对端已退出 / 找不到首实例窗口时**回落为 `FallbackNewInstance`**，「第二实例默默退出」这条路径被禁——它表现为「点了链接什么都没发生」。macOS 由 Launch Services 保证同一 `.app` 只有一个运行实例、唤起经 `kAEGetURL` 直接投递到本进程，故此平台 `acquire` 恒报 `Primary`（没有第二个进程可转交，「已转发」在这一平台不存在）。
- **本机通道要挡住同机其他用户**：Linux 的目录取 `$XDG_RUNTIME_DIR`（缺失时退回 `$HOME/.cache/aurora/runtime`），以 `0700` 创建；锁文件 `flock`、套接字 `chmod 0600`，服务端还会用 `SO_PEERCRED` 复核对端 uid——**不得用 `/tmp` 下的可预测名字**（否则同机其他用户可以预先占住该名字做拒绝服务，或抢先监听那个套接字接收本应用的 URI）。Windows 有名互斥量落在 `Local\` 命名空间、macOS 唤起通道由 OS 兜底，无需额外处理；这一不对称在头注释里写明。
- **转交来的 URI 是不可信输入**：本层只从命令行参数（不含 argv[0]）里提取第一条合法 URI（方案文法合法、长度 ≥ 2 以避开 Windows 盘符 `C:`、`:` 后不是反斜杠），**只交给既有的 `Navigator::open_uri` 走路由注册表**；命中不到路由的行为沿用导航层现状（本层不替它兜底），也**不把 URI 拼进任何待执行的命令行**。
- **实例键必须稳定**：`derive_instance_key(executable_path)` 规范化分隔符、词法消解 `.` / `..`、Windows / macOS 大小写折叠、存在时解析符号链接，然后取 FNV-1a 64 的 16 位十六进制；**不混入版本号、mtime 或命令行内容**——键一变，互斥量与锁文件就认不出自己，表现为「每次都当成首个实例」。`AppIdentity.instance_key` 显式给出时以调用方值为准（可用于同一可执行文件按配置区分实例）。

回归：`utest_url_scheme`（文法通过 / 数字开头 / 下划线 / 冒号被拒；保留方案点名拒因；注册 / 归属 / 幂等撤销；异主撤销零改动且报出对方；无后端 `unsupported`）+ `utest_single_instance`（三种结局互不顶替、首实例命令行 URI 入队、回调替换、`poll` 按到达序交付、实例键稳定性与规范化、通道故障不改状态、`release` / `clear_all` 幂等）+ `utest_shell_integration_translate`（方案文法与保留名单、命令行 URI 提取、`Exec=` 引用、桌面条目与 INI 解析）。真机：`aurora_verify_url_scheme`（注册后系统查询承认归属、异主撤销被拒且原登记不变、撤下后归属回空、二次撤销幂等）。

> 本节续见：[08-platform-shell-7.md](08-platform-shell-7.md)
