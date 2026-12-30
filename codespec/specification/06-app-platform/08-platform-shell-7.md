# 06-app-platform / 平台 Shell（续6）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

### 8.14 文件关联（`app/file_association.h`）

`associated_application(extension)`（当前实际生效的归属：`application` + `source`）、`register_file_association(declaration, identity)`（声明本应用可处理某扩展名与 MIME 类型）、`unregister_file_association(extension, identity)`（撤销本应用的声明）。

- **立场是「查询 + 声明候选」，不是「抢占默认」**。默认处理程序属用户偏好且抢占不可逆，是越界动作；这也与本仓库既有的同源判例一致（`tools/servers/aurora_mcp.cpp` 明确拒绝写入自启动目录以防 confused deputy——「写到 OS 会自动生效的位置」是需要显式授权的事，不是库该代劳的事）。具体到各平台：
  - **Windows**：只写**用户级** `HKCU`——ProgID（`HKCU\Software\Classes\Aurora.<stem>.<ext>`，含 `shell\open\command` 与 `DefaultIcon`）、应用级 `HKCU\Software\AuroraApplications\<stem>\Capabilities\FileAssociations` 与 `HKCU\Software\RegisteredApplications` 的登记值，写完调 `SHChangeNotify(SHCNE_ASSOCCHANGED)` 刷新壳缓存。**只写 ProgID 不行**：Windows 自 Win8 起不允许以编程方式设置默认处理程序，且不登记 Capabilities 时本应用根本不会出现在「打开方式」列表里——只写 ProgID 的实施会得到「注册成功但列表里没有我」的假阴性。
  - **macOS**：由 UTI + Launch Services 查询（`LSCopyDefaultApplicationURLForContentType`，`source = "launch-services"`）；声明侧要求 `CFBundleDocumentTypes` 已有静态条目，运行期只能刷新 Launch Services 登记（`LSRegisterURL`），不在 `.app` 包内或未声明时返回 `file-association-failed` 并点名 `CFBundleDocumentTypes`；撤销同理如实报「从包内删条目重建」（没有运行期撤销 API）。
  - **Linux**：归属取决于桌面条目数据库——查询读 `$XDG_CONFIG_HOME/mimeapps.list` 的 `[Default Applications]`（`source = "mimeapps.list"`）；声明写 `$XDG_DATA_HOME/applications/aurora-file-<stem>.desktop`（`MimeType=` 合入）并在 `mimeapps.list` 的 **`[Added Associations]`（候选）**登记，**绝不写 `[Default Applications]`**（默认归用户）；撤销只从 `[Added Associations]` 摘掉本应用并把本应用桌面条目的 `MimeType` 减掉该项，别人的条目零改动。
- **查询只答「当前实际生效的归属」，并在 `source` 里点明来源**（`windows-assocquery` / `launch-services` / `mimeapps.list`）。系统默认与用户另层偏好（Windows 的用户选择、macOS 的历史关联列表）不混成一次查询——混了就必须回答「谁覆盖谁」，而那在不同 Windows 版本上还不是同一个答案。**空集合不是错误**：没有关联时返回空 `AssociationInfo` 配 `Ok`。
- **词汇表不另起炉灶**：`include/aurora/app/mime_types.h` 是剪贴板与系统拖放共用的 MIME 唯一真源；本层只补「扩展名 → MIME」这一方向（`mime_type_for_extension`，`constexpr`），未登记扩展名可让调用方在声明里自带 MIME。两张表若各自演化，同一扩展名迟早查出两个 MIME。
- **扩展名规范化**（折算层）：去掉一个前导点、ASCII 小写；空串、孤立点、含路径分隔符或内嵌点一律拒收（`general-invalid-argument` 并点名原值）。`.PNG` / `png` / `PNG` 折叠为同一键。
- **撤销先验归属**：本应用没声明过该扩展名 → 幂等成功；别的应用声明过 → 本函数只摘本应用的登记，不动别人的。缺失可执行路径时无法拼出命令模板 / 无法验归属，直接 `general-invalid-argument`。

错误：能力缺位 `file-association-unsupported`；机制在但没落地 `file-association-failed`（detail 点名注册表 / Launch Services / 目录不可写）。两者都 `retryable = false`。

回归：`utest_file_association`（规范化折叠与非法拒收、MIME 方向映射与显式覆盖、缺身份拒收、桥原样透传、无后端 `unsupported`、撤销验归属）+ `utest_shell_integration_translate`。真机：`aurora_verify_file_association`（声明后可查、撤销后回基线、`[Default Applications]` / 系统默认处理程序逐字节不变、探针自建的应用级登记收尾删除）。

### 8.15 登录项（`app/run_at_login.h`）

`RunAtLoginStatus{Enabled, Disabled, Unsupported}`、`RunAtLoginState{status, detail}`、`run_at_login(identity)` 与 `set_run_at_login(bool, identity)`。

- **三态不能压成布尔**：「OS 侧此刻没让我自启」至少有四种成因——从未设置、用户手动禁用、该平台无此机制、查询本身失败。布尔会把后三种并成同一个 `false`，应用就分不清「我调一下就能开」和「这台机器不可能」。
- **`Disabled` 是「机制在、条目在 / 未设，但此刻不生效」**，与 `Unsupported` 互不顶替：用户手工禁用时条目**仍然存在且带禁用标记**，查询应报 `Disabled`（Windows 的 `StartupApproved\Run` 首字节 bit0 为 0 即属此形态，detail 点明「在 Windows 启动设置里被禁用」），写入也不该把它当成「没设置过」而抹掉。`Unsupported` 必带 detail 点名成因；`Enabled` 的 detail 为空；`Disabled` 可按平台附一句成因。
- **平台落法**：Windows 写 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`（值名为可执行文件 stem，命令模板是「exe + 逐参数安全引用的命令行快照」）——**不用 `HKLM`**（需要提权，属动用户机器的越界动作）；显式开启会清掉 `StartupApproved\Run` 里的禁用记录（否则 Run 值写了也不生效），关闭只删 Run 值、**保留** StartupApproved 记录。Linux 写 `$XDG_CONFIG_HOME/autostart/aurora-autostart-<stem>.desktop`，启用与禁用**表达在同一个文件里的开关键**（`Hidden=`，若原文件带 `X-GNOME-Autostart-enabled` 则同向同步），**不做「删文件当禁用」**——删掉会同时抹掉用户手工禁用留下的那条记录；两态的差异只在开关键，其余行原样保留。macOS 经 `SMAppService`（macOS 13+，要求 bundle）；沙箱形态如实报 `Unsupported` 并点名原因；`RequiresApproval`（已登记但用户尚未在系统设置里放行）按 `Disabled` 报——OS 此刻确实不会启动本应用。
- **身份前提**：`set_run_at_login` 要求 `AppIdentity` 至少有可执行路径或 bundle identifier；都缺时 `general-invalid-argument`（不能盲写一个没有命令的条目）。机制缺位 `run-at-login-unsupported`，机制在但这一回没写进去 `run-at-login-failed`（detail 点名注册表被拒 / 登录项服务拒绝 / 自动启动目录不可写）。

回归：`utest_run_at_login`（三态互不顶替、`Unsupported` 必带 detail、查询与写入原样走桥、空身份拒写、平台失败透传、无桥如实 `Unsupported`）+ `utest_shell_integration_translate`（桌面条目开关键翻转只改键、不删文件）。真机：`aurora_verify_run_at_login`（启用后 OS 侧出现、用户禁用形态报 `Disabled` 且条目仍在、关闭后删除且不碰其它条目、逐值还原基线——Windows 侧另核对命令行快照里带空格的参数仍被正确引用）。

---
