# CHG-161 Storage 加密接入 Linux Secret Service

| 字段 | 值 |
| :--- | :--- |
| 变更编号 | CHG-161 |
| 提出日期 | 2026-12-05 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | **只改库内部密钥库实现**（不新增公共符号、不改签名）：`src/aurora/storage/detail/crypto_platform.cpp`（新增 Linux `libsecret` 运行期 `dlopen` 分支，`keystore_load` / `keystore_create` / `keystore_available` / `keystore_backend_name` 择路）、`include/aurora/storage/storage_crypto.h` 与 `include/aurora/storage/storage_types.h`（文档口径：`keystore_backend` 取值、`from_keystore` 在 Linux 上以条目属性标识密钥而非落盘文件）、`src/aurora/storage/storage_crypto.cpp`（错误文案）、`tests/unit/utest_storage_crypto.cpp`（密钥持久化用例按后端区分落盘断言，补一条 `Keystore` 来源的门面用例）；`codespec/specification/06-app-platform.md` §9.2、`codespec/ARCHITECTURE.md` §4.8 与根 `CHANGELOG.md` 同批回写。**不改算法、线格式、错误码与构建开关** |

## 动机

1. **Linux 是存储加密唯一「有密文无密钥库」的平台。** 当前 `keystore_available()` 在非 Windows 恒 `false`，`keystore_load` / `keystore_create` 恒回 `Unavailable`：Linux 用户想加密只能自己派生 32 字节主密钥走 `HostProvided`，而「首次使用自动生成并安全保存」这条缺省路径在 Linux 上不存在。规格 §9.2 与 `StorageKeySource::Keystore` 的注释都把 Linux Secret Service 记为「待建」，属已交付能力的平台缺口。
2. **缺口的成因已消失。** 此前文档给出的理由是「本仓无法在本机编译验证那两套 API」；当前开发机为 Linux 桌面会话，`org.freedesktop.secrets` 由 gnome-keyring 提供，`libsecret-1.so.0` 与 `libdbus-1.so.3` 运行期均在位，可完成真实存取验证。按本仓「平台能力必须实测后再声明」的纪律，这一批只补 Linux，macOS Keychain 仍如实保留为待建。
3. **沿用既有「运行期 `dlopen`、不进构建依赖」的取向。** 存储加密是可选能力，不应让 `libsecret` / GLib 成为所有消费者的构建依赖；Linux 发行版常由 GTK 栈带入它们，缺失时如实报 `keystore_backend = "none"`，`HostProvided` 仍是可用出口。这与 `cipher` 侧对 libcrypto 的处理同源。
4. **密钥是随机 32 字节，必须走二进制接口。** `secret_password_*_sync` 的文本接口以 NUL 结尾，随机密钥会含 `\0` 且不保证 UTF-8；故采用 `secret_password_store_binary_sync` / `secret_password_lookup_binary_sync` + `SecretValue`，按 `application/octet-stream` 原样存取。

## 变更内容

1. **Linux 密钥库后端 = Secret Service（经 libsecret 运行期解析）。** 新增 `AURORA_STORAGE_LIBSECRET` 内部宏（仅 `AURORA_PLATFORM_LINUX`，与既有 `AURORA_STORAGE_LIBCRYPTO` 同形态），`dlopen("libsecret-1.so.0")` + `dlopen("libglib-2.0.so.0")`，解析 `secret_password_store_binary_sync` / `secret_password_lookup_binary_sync` / `secret_value_new` / `secret_value_get` / `secret_value_unref` / `g_error_free`。任一符号缺失即整体不可用，不半启用。
2. **`SecretSchema` 按公开 ABI 自声明。** 本仓不含 libsecret / GLib 头，故在 TU 内按 `secret-schema.h` 的稳定布局声明 `SecretSchema`（name / flags / 32 个 `{name, type}` 属性槽 / 保留位）与 `GError`，只经 ABI 往返、不解引用库内私有结构。schema 名固定 `org.aurora.StorageMasterKey`，唯一字符串属性 `id` 取值 = 门面传入的密钥文件路径（Windows 落盘 / Linux 条目标识共用同一入参，签名不变）。
3. **`keystore_load` / `keystore_create` 的 Linux 分支。** load：按 `id` 查条目，取回二进制值并校验长度 32；条目不存在（`NULL` 且无 `GError`）回 `Missing`，查询出错或长度不符回 `Corrupt`。create：先用既有 `random_bytes` 生成主密钥，再以相同 `id` 写入默认集合（libsecret 的 store 按 schema 属性匹配替换同名条目），成功回 `Ok`，失败回 `Corrupt`。两者经进程内互斥串行化，避免多线程同时首用时反复建条目。
4. **能力查询如实。** `keystore_available()` 在 Linux = libsecret 符号齐全 ∧ 会话总线可用（`DBUS_SESSION_BUS_ADDRESS` 非空，或 `XDG_RUNTIME_DIR/bus` 存在）；`keystore_backend_name()` 在可用时回 `secret-service`、否则回 `none`，维持既有「后端名与可用位必须一致」的用例判据。名称仍是静态字符串字面量，无生命周期负担。
5. **不加密的硬默认与线格式零变化。** 只替换密钥的来源与保存位置；`AesGcmSealer` 的 `AURS` 线格式、AAD、nonce 与标签逻辑一行不改，`HostProvided` / `custom_sealer` 两条路径行为不变。启用加密的存储仍与平台无关地读写同一份密文。
6. **文档口径调整。** `from_keystore` 的「密钥文件」在 Linux 上是 Secret Service 条目标识而非磁盘文件；`StorageCryptoCapabilities::keystore_backend` 取值集合补 `secret-service`；规格 §9.2 的「Linux Secret Service 待建」改为「已接入（libsecret 运行期 `dlopen`），缺 libsecret 或无会话总线时回 `none`」，macOS Keychain 仍标待建。

## 验收判据

1. **真实读写往返（本机可验）**：Linux 桌面会话下 `storage_crypto_capabilities()` 给出 `cipher = true`、`keystore = true`、`keystore_backend = "secret-service"`；连续两次 `AesGcmSealer::from_keystore(key)` 取回同一主密钥，第一次的密文第二次可解，证明条目持久化而非每次重生成。
2. **无密钥库时结构化报错**：清空 `DBUS_SESSION_BUS_ADDRESS` 且 `XDG_RUNTIME_DIR` 下无 `bus` 的进程里，`keystore = false`、`keystore_backend = "none"`，`from_keystore` 回 `storage-crypto-unavailable` 且不回退明文。
3. **单测**：`utest_storage_crypto` 既有密钥持久化用例按后端区分「落盘文件」断言（`dpapi` 才检查文件存在）；新增 `keystore_source_seals_store`，以 `StorageKeySource::Keystore` 打开文件后端、写入后重开可读且盘上无私文；无密钥库环境自动 `AURORA_TEST_SKIP`。
4. **门禁**：`check_platform_macros`（新分支只用规范宏）、`check_doc_comments`、`check_naming_conventions`、`check_code_doc_sync`、`check_codespec_xref`、`check_change_proposals`、`format-check`、改动文件 `lint`，以及相关目录 `ctest --preset ninja-test -R storage` 全绿。

## 回写落点

- `codespec/specification/06-app-platform.md` §9.2：加密小节的能力查询与密钥库两条——`keystore_backend` 取值、Linux 接入方式（libsecret 运行期 `dlopen`、`SecretSchema` 自声明、二进制存取）与缺失时的降级口径；装配表 `Keystore` 行的密钥位置说明。
- `codespec/ARCHITECTURE.md` §4.8：存储契约中静态加密的「密钥库」一句补 Linux 端，并保留 macOS 待建。
- 根 CHANGELOG.md 的 `[Unreleased] / Added` 存储静态加密条目：把「macOS Keychain 与 Linux Secret Service 待建」改为「Linux Secret Service 已接入，macOS Keychain 待建」。

## 落码次序

提案（本文件）→ `crypto_platform.cpp` 的 Linux 分支与能力择路 → 公共头与规格文档口径 → 单测调整与新增 → 本机真实往返验证 → `ctest -R storage` 与相关门禁 → 根 CHANGELOG 条目 → 状态置「已归档」并补实施记录。

## 实施记录与偏离（落码期回写）

1. **本机实测落点**：`utest_storage_crypto` 13 例全绿，能力快照输出 `cipher=1 keystore=1 cipher_name=libcrypto keystore_name=secret-service`；`keystore_master_key_persists_across_instances` 与新增的 `keystore_source_seals_store_and_reopens` 均真实走 gnome-keyring 完成「首用生成 → 重开取回 → 解密成功」，证明条目持久化成立而非每次重生成。
2. **`SecretSchema` ABI 先验证再落码**：落码前用独立探针按本 TU 将要声明的布局调用 `secret_password_store_binary_sync` / `lookup_binary_sync` / `secret_value_*`，在目标机实测存取往返（32 字节含 `\0` 随机值逐字节一致）通过后才写入库内实现；探针文件在仓外临时目录，未入库。
3. **测试口径调整**：`keystore_master_key_persists_across_instances` 的「密钥文件存在」断言收窄为仅 `keystore_backend == "dpapi"` 时执行（Linux 条目本就无落盘文件）；新增用例在无密钥库环境下按既有纪律 `AURORA_TEST_SKIP`。
4. **附带清理**：`read_file` / `write_file_atomic` 仅 Windows DPAPI 分支使用，改为 `AURORA_PLATFORM_WINDOWS` 门控，消除 Linux 构建的 `-Wunused-function` 告警；不改 Windows 行为。
5. **门禁兑现**：`check_change_proposals` / `check_platform_macros` / `check_doc_comments` / `check_naming_conventions` / `check_code_doc_sync` / `check_codespec_xref` / `check_api_schema_sync` / `check_api_budget` / `check_no_hardcoded_paths` / `check_arch_module_map` / `check_umbrella_header` / `check_core_layer_boundary` 与 `format-check`（1396 文件全绿）通过；改动 TU 的 `clang-tidy` 零告警。Windows / macOS / wasm 的真实构建由 CI 矩阵兜底，本批未在本机交叉构建，故不声称已验证。
6. **未覆盖面如实申报**：会话总线存在但 `org.freedesktop.secrets` 未注册、或默认集合被锁定时，实际调用返回 `Corrupt`（`storage-crypto-unavailable`）而不触发交互式解锁提示——交互式提示需要绑定 Prompter UI，超出本批「无 UI 依赖的库内密钥库」范围，`HostProvided` 仍是无提示场景的替代路径。
