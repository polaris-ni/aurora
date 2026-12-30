# 06-app-platform / 偏好与存储

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

## 9 偏好与存储

### 9.1 Preferences

`Preferences`（`preferences/preferences.h`）是键值持久化门面：类型化读写，`watch<T>` 返回只读句柄 `ReadOnlyState<T>`。

| 成员 | 说明 |
|:---|:---|
| `Preferences(file)` / `Preferences()` | 绑定配置文件路径即获得持久化；无路径时为内存模式 |
| `at(file, opts)` / `with_location(name, dir = default_config_dir(), opts)` | 文件模式便捷静态构造：指定完整路径 / 在 `dir` 下按 `name`（自动补 `.json`）落位（`:85` / `:91`） |
| `instance(name = "app")` / `instance(name, dir)` / `instance_at(name, file)` | 按名注册表的进程级单例（懒构造、线程安全；同名重复调用返回同一实例，`:102`–`:108`） |
| `default_config_dir()` | 解析平台默认配置目录：XDG_CONFIG_HOME → LOCALAPPDATA(Windows) → HOME/.config → 当前工作目录（`:112`） |
| `is_persistent()` / `file_path()` | 持久化状态与路径查询（`:115` / `:118`） |
| `last_load_error()` | 上次加载错误（`:121`） |
| `group(name) -> Group` | 命名空间分组（`:181`） |
| `flush()` / `reload()` | 写盘 / 重载，返回 `Result<void>`（`:210` / `:213`） |
| `keys()` / `contains(key)` / `remove(key)` / `clear()` | 键集合操作（`:218`–`:227`） |
| `get<T>(key, fallback)` / `set(key, value)` | 类型化读写；`get` 在键缺失或类型不符时回退 `fallback`，`set` 只更新内存并推送订阅者 |
| `watch<T>(key, fallback)` | 惰性创建并缓存该键的只读句柄 `ReadOnlyState<T>`；初始值为当前存储值或 `fallback`，此后 `set` / `reload` 自动推送 |

未绑定文件时为**内存模式**，写盘返回 `prefs-not-persistent` 错误（slug 见 [`ERROR_CATALOG.md`](../../ERROR_CATALOG.md)）。

**`watch` 是只读通道，不是双向绑定。** 同键同类型重复调用返回**同一来源**（多处 watch 共享推送）；同键换类型（`watch<int>` → `watch<std::string>`）则重建来源，旧句柄停在旧类型、不再收到推送。推送方向只有一个：`set` / `remove` / `clear` / `reload` 改存储后写回句柄，句柄本身没有写入口——修改配置只走这些命令，落盘仍须 `flush()`。表单草稿由应用自己的 `State` 保存，提交时显式 `set(key, value)` 再 `flush()`；本类不提供读写双向绑定。

两条交付口径：① 推送在**写入调用方线程**上、`Preferences` 互斥锁**外**同步发生——订阅回调里可以安全地再调 `get` / `set`，不会自锁；② 推送值按该句柄注册时的 `T` 宽容读——存储侧换成不兼容类型或键被删除时，句柄收到的是注册时的 `fallback`（不抛错、不清存储），故「删除 + 旧句柄」表现为回退默认值而非句柄失效。

`flush()` 把内存快照写盘（写临时文件 + 原子 `rename`，期间持 `<file>.lock` 跨进程文件锁）；`reload()` 从文件重读、按「版本化 LWW + 墓碑 + 全局清空纪元」合并后推送到全部已订阅句柄。两者都返回 `Result<void>`，内存模式下返回错误；`set` 从不隐式写穿文件。

### 9.2 Storage

`Storage`（`storage/storage.h`，命名空间 `aurora::storage`）是记录级存储抽象，支持 JSON 与二进制载荷、异步卸载与变更通知。

**构造与默认实例**

| 方法 | 说明 |
|:---|:---|
| `create(FilesystemOptions = {}) -> Result<Storage>` | 打开缺省文件系统后端（零额外依赖，始终可构造）；打开失败返回 `storage-backend-unavailable` 错误（`:28`） |
| `create(SqliteOptions) -> Result<Storage>` | SQLite 后端（**需 `AURORA_ENABLE_STORAGE_SQLITE=ON`**，默认 OFF 时该重载不声明）：单文件库或 `:memory:`（`in_memory`），文件库默认 WAL（`wal`）；路径空 → `default_config_dir()/"aurora_storage.db"`；打开失败返回 `storage-backend-unavailable` |
| `create(unique_ptr<StorageBackend>) -> Storage` | 注入任意后端（自定义 / SQLite / 测试 Memory），对标 `Application(Scene, unique_ptr<Surface>)`（`:31`） |
| `create(unique_ptr<StorageBackend>, StorageEncryptionOptions, key_file) -> Result<Storage>` | 注入任意后端并施加静态加密（自定义后端同样获得封存能力）；封存器装配失败返回 `storage-crypto-unavailable` |
| `set_default(Storage)` / `default_instance()` | 可选的进程级默认实例（对标 `Preferences::instance`，`:156`–`:157`） |

**同步 API**

| 方法 | 说明 |
|:---|:---|
| `put(id, const Json&)` / `get(id)` / `remove(id)` / `list()` / `contains(id)` / `clear()` | JSON 记录 CRUD（`:34`–`:39`） |
| `put(id, const StorageBytes&)` / `get_bytes(id)` | 二进制载荷（`:43`–`:44`） |
| `get_value(id)` | 返回原始 variant `StorageValue`（Json 或 bytes，`:45`） |
| `put_record(id, const StorageRecord&)` / `get_record(id)` | 信封级记录读写（`:48`–`:49`） |
| `put<T>(id, const T&)` / `get<T>(id)` | 类型化便捷层（`StorageStorable<T>` 约束，`:64`–`:125`）：自动信封化类型名 / 版本 / 编码（JSON 或二进制，按 `StorageBinarySerializable<T>` 分派）；`get<T>` 返回 `Result<T>`，类型不匹配报 `storage-type-mismatch`、编码不支持报 `storage-encoding-mismatch`；存储版本**低于** `storage_version(const T*)` 时自动经 `migrate_storage(old_version, const T*, payload)` 升版迁移，**高于**时经 `downgrade_storage(new_version, const T*, payload)` 降版（无钩子报 `storage-version-unsupported`） |

三个定制点（`serializable.h`）均以 `const T*` 指针实参触发 ADL，用户在 T 所在命名空间定义非模板同名函数即可覆盖（零参模板调用依赖「显式模板实参参与 ADL」，GCC/MSVC 未实现，故不用）：

- `storage_version(const T*) -> std::uint32_t`：默认恒 1。
- `storage_type_name(const T*) -> const std::string&`：默认 typeid 短名（static 缓存零分配）。
- `migrate_storage(std::uint32_t old_version, const T*, Json|StorageBytes) -> Result<Json|StorageBytes>`：升版钩子，默认恒等返回。
- `downgrade_storage(std::uint32_t new_version, const T*, Json|StorageBytes) -> Result<Json|StorageBytes>`：降版钩子，**默认返回 `storage-version-unsupported` 而不是恒等透传**。

**双向版本的纪律（为什么降版默认是错误）**：只有升版时，旧版客户端读到新版写的数据会走到「没有迁移钩子」的分支，按老结构去解析新载荷——解析很可能「成功」并得到错数据，这比读不出来更糟（错数据会被当真值继续写回）。故 `get<T>` 在记录版本高于当前版本时显式走降版钩子，而默认实现直接报 `storage-version-unsupported`（detail 点名记录版本），把选择权交回宿主：要么提供 `downgrade_storage` 把新结构折回当前版本，要么升级读取端；记录本身不被改写。二进制线同口径（两条 `get<T>` 分支各接一次）。断言在 `utest_storage`：`newer_version_record_needs_a_downgrade_hook`（无钩子 → 该错误码；有钩子 → 折回后正常读出）与 `binary_record_newer_version_needs_a_downgrade_hook`（二进制线同判）。

**异步 API**（返回 `aurora::Task<...>`，见 [`02-state.md`](../02-state.md) §5）

`async_put` / `async_get` / `async_get_value` / `async_remove` / `async_list`（`:53`–`:58`）。

**事务与变更通知**

- `transaction(std::function<Result<void>(Storage&)>) -> Result<void>`（`:61`）：跨记录事务。
- `on_change(StorageChangeCallback) -> aurora::Subscription`（`:153`）：变更订阅，返回 RAII 句柄。

**后端抽象**：`storage/storage_backend.h` 定义后端接口，`fs_backend.h`（文件系统）与 `memory_backend.h`（内存）是两个恒编译实现，`sqlite_backend.h`（`SqliteBackend`，opt-in：`AURORA_ENABLE_STORAGE_SQLITE`）是第三后端——真事务（`BEGIN IMMEDIATE`/`COMMIT`/`ROLLBACK`，嵌套加入同一事务）、二进制载荷 BLOB 内联（`blob_ref` 恒空，无 sidecar）、`contains` 走 SELECT EXISTS、`clear` 单语句 DELETE、`flush` 做 WAL checkpoint；`serializable.h` 定义可序列化概念，`storage_types.h` 定义 `StorageRecord` / `StorageValue` / `StorageBytes` / `FilesystemOptions` / `SqliteOptions`。

存储相关错误码：`storage-backend-unavailable`、`storage-record-not-found`、`storage-record-corrupt`、`storage-type-mismatch`、`storage-encoding-mismatch`、`storage-io-error`、`storage-crypto-unavailable`、`storage-decrypt-failed`（见 [`ERROR_CATALOG.md`](../../ERROR_CATALOG.md)）。

**静态加密**（`storage/storage_crypto.h`）

三个层次，从「零代码」到「全自定义」：**可选**（`StorageEncryptionOptions::enabled`，缺省关闭）、**可插拔**（`StorageSealer` 抽象接口）、**可定制**（`custom_sealer` 非空即完全接管算法与线格式）。加密在门面层装配，后端完全不知道密钥与算法存在——`SealedBackend` 装饰真实后端，写路径把载荷封成 `StorageBytes` 并标编码 `Sealed`，读路径解封后还原原始编码。因此换后端（文件 / SQLite / 自定义）与换算法互不牵连，事务内的写也不会绕过封存（事务体拿到的是装饰器而非内层后端）。

| 装配路径 | 主密钥来源 | 说明 |
|:---|:---|:---|
| `FilesystemOptions::encryption` | `key_source = Keystore` | 密钥标识 `<resolve_root(opts)>/.aurora_master.key`：Windows 为落盘密钥文件，Linux 为 Secret Service 条目 `id`，macOS 为登录钥匙串 `kSecClassGenericPassword` 条目 `org.aurora.StorageMasterKey`（account = 该路径）；首次使用自动生成 |
| `SqliteOptions::encryption` | `key_source = Keystore` | 密钥标识 `<库路径>.key`（Windows 落盘 / Linux Secret Service 条目 / macOS Keychain 条目），首次使用自动生成 |
| 任意后端 | `key_source = HostProvided` | 宿主给定 32 字节主密钥：无密钥库平台的唯一出路 |
| 任意后端 | `custom_sealer` | 宿主实现 `StorageSealer`，算法、密钥管理、线格式全部自负 |

- **能力查询而不猜测**：`storage_crypto_capabilities()` 返回 `{cipher, keystore, cipher_backend, keystore_backend}`，后端名恒为静态字符串。缺能力时 `Storage::create` **直接失败**并报 `storage-crypto-unavailable`，绝不静默降级为明文落盘。
- **内置算法** = AES-256-GCM（96 位 nonce / 128 位标签），经平台密码学栈实现：Windows 走 CNG（`BCRYPT_AES_ALGORITHM` + GCM 链模式，不引入任何第三方库），非 macOS 的 unix 走运行期 `dlopen` 的 libcrypto（**不进构建依赖**：一个可选的存储加密不该反向拖进整套密码学库，且它在 macOS 上并非系统库），macOS 走内置 `CommonCrypto` / `libSystem`（**不引入第三方依赖、也不走 dlopen**：macOS 26 的 dyld 对第三方签名的 libcrypto 判「unsafe way」加载并强制 abort 整个进程，故 macOS 不碰 libcrypto；`cipher_backend = "commoncrypto"`）。CommonCrypto 没有公开的 GCM 模式 API，本仓用 `CCCryptorCreateWithMode(kCCModeECB)` 做单块 AES 变换、仓内按 NIST SP 800-38D 实现 GHASH（位反射乘 + `nonce||0x00000002` 起始计数器）拼出 AES-GCM，NIST 已知答案向量（空明文 / 16 字节块 / 60 字节明文 + 20 字节 AAD，及篡改标签/AAD 被拒）由 `utest_storage_crypto` 钉住。三次封存三次随机 nonce，同一明文不会产生相同密文。
- **密钥库**：Windows 用 DPAPI（`CryptProtectData`，用户作用域）把主密钥封装后落盘，故密钥文件本身跨用户不可读。Linux 用 Secret Service：运行期 `dlopen` `libsecret-1.so.0`（不引构建依赖），按固定 schema `org.aurora.StorageMasterKey` 的字符串属性 `id`（即密钥标识）以 `application/octet-stream` 二进制条目存取 32 字节主密钥；库与 GLib/`SecretSchema` 的 ABI 在 TU 内按公开布局自声明，缺失 libsecret 或会话总线不可用时 `keystore_available()` 为假、`keystore_backend = "none"`。macOS 用 Keychain（`Security.framework`，链接 `-framework Security`）：`kSecClassGenericPassword` 条目 service 固定 `org.aurora.StorageMasterKey`、account 为密钥标识（路径串），32 字节主密钥以 `kSecValueData` 存取，`SecItemCopyMatching` / `SecItemAdd` / `SecItemUpdate` / `SecItemDelete` 都在进程内直调（不落盘、不走 dlopen），create 侧以互斥量串行且遇 `errSecDuplicateItem` 回读既有密钥；缺省钥匙串不可用（无登录会话 / 钥匙串锁定）时 `keystore_available()` 为假、`keystore_backend = "none"`，缺位形态下 `HostProvided` 都是可用替代路径。
- **认证绑位置**：AAD = 魔数 `AURS` + 格式版本 + marker（原始编码）+ 记录 id。把某条记录的密文挪到另一个 id 下直接认证失败（`storage-decrypt-failed`），而不是解出错乱数据。错主密钥、篡改密文、换封存器同样走这一条。
- **与历史数据的相容**：编码不是 `Sealed` 的记录（启用加密之前写入的）原样透传可读，下次写入时才被封存——给已有存储打开加密不会废掉存量数据。反之用「不加密」打开一份含封存记录的存储，读该记录报 `storage-crypto-unavailable`（点名「缺封存器」），而不是含糊的编码不匹配。
- **不加密是硬默认**：`enabled = false` 且无 `custom_sealer` 时落盘形态与引入加密前逐字节同构（`utest_storage_crypto` 的 `store_without_encryption_stays_plaintext` 按「盘上能找到明文」钉死这一点）。

**待建**：Preferences 的静态加密不在本轮范围内——`Preferences::instance()` 返回引用、没有错误通道，密钥不可用时无法向宿主汇报；且「解不开就重建」会静默销毁用户设置。需要先补错误通道与恢复策略，再谈加密该档。

### 9.3 ScrollStorage

`ScrollStorage`（`app/scroll_storage.h`）是滚动位置注册表：`restore_key → offset`，让滚动容器在重建 / 重启后回到原位置（对标 Flutter `PageStorage` + Android `rememberSaveable`）。

| 成员 | 说明 |
|:---|:---|
| `instance()` | 进程级单例（main-thread only；单线程 UI 故不加锁） |
| `write(key, offset)` / `read(key)` | 会话内读写。`write` 只动内存 map（滚动热路径零 JSON / 零磁盘）；`read` 内存优先，缺失且已 `attach` 时**懒回读** `Preferences` 并缓存 |
| `clear(key)` / `clear_all()` / `size()` | 清除单个键（对持久化侧打墓碑，随下次 `sync` 删除）/ 全量重置（测试用） |
| `attach(prefs)` / `detach()` / `attached()` | 绑定/解绑持久化后端（非拥有）。`attach` 不做全量预热枚举——读取走懒回读，避免大配置文件在注入时被整体搬运 |
| `sync()` / `pending_writes()` | 把待落盘改动（值 + 墓碑）**批量**写穿 `Preferences` 内存；文件落盘仍由 `Preferences::flush()` 决定。未 `attach` 时为空操作且不丢内存值。同键反复写只占 1 条待落盘（按**键数**而非滚动次数付费） |
| `Scope`（RAII） / `current_scope()` | 多窗口作用域：内部键为 `scope + 0x1f + key`；同值重复构造走零分配快路径 |
| `claim(key, owner)` / `release` / `owner_count` | 键认领：同一键被**不同持有者**认领时提示一次（`Diagnostics::warn`），运行语义为「后写覆盖、最后活跃者为准」 |

**数据落点**：`Preferences::group("scroll_positions")` 下，键为作用域化后的完整键。

**多窗口隔离**：`BuildContext` 不携带窗口标识，故由 `WindowHost::render_frame` 在渲染入口构造 `ScrollStorage::Scope`（作用域 = 本窗口 id 的字符串形式）；无头 / 无 `WindowHost` 的路径（`TestController`、golden、单窗口用法）作用域为空，退化为全局单桶，行为与不隔离时一致。

**恢复时机**：控件在**首次可滚动布局**恢复（`Scroll` 判 `content_h_ > viewport_h_`，虚拟化控件判 `max_scroll_offset() > 0`）——不可滚动时保持等待，避免先夹到 0 后真正可滚动时再也恢复不了；恢复只生效一次，用户主动滚动后不再被回拉。控件侧契约见 [`04-widget.md`](../04-widget.md) §3.3。

**示例与验收**：`examples/demos/demo_scroll_restore.cpp`、`tests/integration/itest_scroll_restore.cpp`。

---
