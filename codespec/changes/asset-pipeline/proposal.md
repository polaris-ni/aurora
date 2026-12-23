# CHG-171 统一资产管理：逻辑路径、清单、变体与四类生命周期

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-171 |
| 提出日期 | 2026-12-15 |
| 当前状态 | 实施中 |
| 关联需求 | SPEC.FEAT.ASSET.PIPELINE.001 |
| 影响面 | 新增公共模块 asset/（命名空间 `aurora::asset`；5 个公共头 asset.h / path.h / manifest.h / source.h / loader.h + `src/aurora/asset/` 实现）；新增 `AssetManager`、`AssetSource`、`AssetManifest`、loader registry、内部值缓存与四类生命周期；新增 tools/asset CLI 与 cmake/AuroraAssets.cmake；render/、i18n/、icon/ 各增一个资产适配器；`Environment` 经 `with<AssetManager*>` 注入；`ImageView` 增 `from_asset` 静态工厂；`codespec/errors.toml` 新增 `asset` 组；aurora_api.json 与 tools/check/umbrella_manifest.txt 同步。**不改** `Image::load` / `load_svg`、`register_font_memory` / `register_font_file`、`IconRegistry`、`MessageCatalog::load_binary` 的既有语义；不内置任何图标/字体/主题资产；不做加密、签名、DRM；包格式 v1 只做 store，不做压缩。 |

## 动机

1. **缺口不是某个 loader，而是五件事没有统一答案**：身份、清单、来源、变体、生命周期。现状是每个点都能用，但没有一条共同的链路：`Image::load` / `load_svg` 只接受文件路径（include/aurora/core/image.h），`ImageCache` 以路径为键、默认 64 MB、`get()` 返回 `Result<Image>` 拷贝（include/aurora/render/image_cache.h）；`FontEngine` 的 `register_font_memory` / `register_font_file` 按族名注册字节，`FontFace::mem` 是 `shared_ptr<vector<uint8_t>>`（include/aurora/render/font_discovery.h）；`IconRegistry` 是应用侧语义名层，库不内置图标资产（include/aurora/icon/icon.h）；`MessageCatalog::load_binary` 直接吃 `AUM1`（include/aurora/i18n/message_catalog.h）；`CompressionCodecRegistry` 内置 wuffs 只解 gzip/zlib/deflate，没有压缩器（include/aurora/core/compression.h）；`FileWatcher` 是显式 `poll()` 驱动的轮询器（include/aurora/core/file_watcher.h）；`MediaQuery::scale_factor` 只提供设备像素比（include/aurora/environment/media_query.h）。

2. **结果是同一件事在每个子系统各做一遍**：图片走路径、字体走族名、图标走语义名、词表走 `AUM1`；打包、内嵌、wasm、远程、热重载都没有统一入口。应用要自己决定目录布局、变体命名、缓存预算与失效策略；AI 生成界面时也没有一份可枚举的资产清单可对照，拼错只能等运行期变成空白或占位图。

3. **高 DPI / 明暗 / locale / 平台变体目前是各调用点的临时约定**：`MediaQuery::scale_factor` 给了比例，但没有「请求 1.8 时选 2.0 还是 1.0」的确定性规则；`ColorScheme` 给了明暗，但没有 dark→any 的回退；`Locale` 给了语言，但没有 `zh-Hans-CN → zh-Hans → zh → default` 的链。缺了统一解析，同一个资产在不同控件里可能选到不同文件。

4. **AI-first 要求资产面可枚举、可纠错**：逻辑路径自描述，清单可 `list`，拼错时能回带候选；整数 ID 把命名变成编号，稳定性依赖构建期分配规则，运行期新增/覆盖/热重载/多包/远程都无法在编译期分配，且诊断与 AI 生成都需要查表。结论是公共身份用逻辑路径，整数只做内部索引：manifest 加载后建 `path → entry` 哈希表，热路径可持 `uint32` 索引或句柄，但公共面不暴露整数 ID。

5. **打包与确定性是空白**：没有内容哈希、去重、稳定排序、无时间戳的包格式；CI 无法用一条命令验证「清单 ↔ 包 ↔ 运行时读取」一致；wasm 没有文件系统，内嵌资产只能靠手写字节表。热重载有 `FileWatcher`，但没有「变更 → 重算哈希 → 失效缓存 → 通知订阅者」的管线。

6. **业界成熟体系已经收敛出四条共同结论**。调研样本覆盖 Qt Resource System、Flutter assets、Android resources、WPF pack URI、Unity Addressables、Unreal Asset Management、Godot import process、Chromium/GRIT、iOS Asset Catalog、webpack asset modules：

| 体系 | 公共身份 | 清单 / 打包 | 变体 | 生命周期 |
|:---|:---|:---|:---|:---|
| Qt | `:/` 逻辑路径 | rcc 生成内嵌/外置资源，QResource 统一读取 | 无内建轴，靠目录/文件名约定 | 进程级注册，`QResource` 视图 |
| Flutter | AssetBundle 字符串 key | `AssetManifest` + 构建期打包 | `2.0x/` 等比例目录 | 根 bundle 持有，`load*` 返回字节/解码值 |
| Android | `R` 整数 + 资源名 | aapt2 编译，`resources.arsc` | 限定符矩阵（dpi/night/locale…） | `Resources` 句柄，配置变化重建 |
| WPF | pack URI | Resource / Content / None 统一到 pack URI | 无内建轴 | 资源字典 / 内容文件 |
| Unity | address 字符串 | Addressables catalog + bundle | labels | `AsyncOperationHandle` 显式释放 |
| Unreal | `Type:Name` | AssetRegistry + AssetBundle/Chunk | 平台/分区 | `StreamableHandle` 显式管理 |
| Godot | `res://` 路径 | 源/产物分离，`.import` 元数据 | 导入预设 | `load` / `instantiate` |
| Chromium | GRIT 资源 ID + 名字 | `.grd` 单一真源 → `.pak` | locale / scale 拆包 | `ResourceBundle` 持有 |
| iOS | Asset Catalog 名字 | 编译为 `Assets.car` | scale / appearance | `UIImage` 按需解码 |
| webpack | 模块请求 | `[contenthash]` + manifest 间接层 | 无内建轴 | 动态 import / 模块缓存 |

   四条结论：① 公共身份是逻辑键，不是物理路径，也不是公共整数 ID；② 存储形态（内嵌/外置/包）与 API 解耦；③ 变体解析是运行期职责，且有确定性回退链；④ 生命周期显式化，开发期重导入与发布期打包分开。本变更按这四条落。

7. **预算可行**：`aurora_api.json` 起草时实测 227,346 B，按 `check_api_budget` 的 4 B/token 口径约 56,837 tokens，对 75,000 预算余量约 18,163；本变更预计新增 2,500–3,500 tokens，门槛设为 ≤ 61,000。

## 变更内容

### 设计总览：四层分离

| 层 | 职责 | 明确不做 |
|:---|:---|:---|
| 身份层 | `AssetPath` + `AssetKind` + `AssetVariant`；规范化 ASCII 逻辑路径 | 不用整数 ID 做公共身份；不把物理路径当身份 |
| 清单层 | `AssetManifest`：逻辑条目 → 变体 → 内容哈希 → blob；`depends_on` / `tags` | 不在运行期把目录扫描当唯一权威；不手写 DSL |
| 来源层 | `AssetSource` 的 `stat` / `list` / `read` / `open`；挂载、前缀、优先级 | 不把 HTTP / 压缩 / 加密策略塞进 loader |
| 生命周期层 | `AssetValue<T>` / `AssetReader` / `AssetLease<T>` / `AssetDocument`；内部值缓存 | 不用一个 LRU 装下四种生命周期 |

一条请求的路径固定为：`AssetRequest{path, kind, variant}` → 路径校验 → 挂载匹配（最长前缀 + 优先级）→ 跨源合并变体 → 变体解析 → 选 blob → 校验哈希 → loader → 缓存 → `AssetValue<T>`。每一步的失败都返回结构化 `Error`，不静默回落。

### 立骨批次：asset 域与公共面

公共头（计划）与职责：

| 公共头（计划） | 主要类型 | 职责 |
|:---|:---|:---|
| asset/asset.h | `AssetManager`、`AssetRequest`、`AssetValue<T>`、`AssetLease<T>`、`LeaseFactory`、`AssetDocument`、`AssetKind`、`AssetVariant`、`AssetMeta`、`AssetBytes`、`AssetOptions`、`AssetCacheStats`、`AssetSubscription`、`AssetCancelToken` | 门面、四类生命周期、值类型 |
| asset/path.h | `AssetPath` | 构造即校验的 ASCII 逻辑路径 |
| asset/manifest.h | `AssetManifest`、`AssetEntry`、`AssetVariantEntry`、`AssetVariantSpec` | 清单解析 / 序列化 / 查询 |
| asset/source.h | `AssetSource`、`AssetReader`、`AssetStat`、`AssetEntryInfo`、`AssetChange` | 来源抽象、范围读、变更通知 |
| asset/loader.h | `AssetLoaderRegistry`、`AssetLoadContext`、`AssetLoadOptions` | 类型擦除的 loader 注册与分派 |

1. **`AssetPath` 构造即校验**：只接受 ASCII `[a-z0-9._-]` 与 `/`；拒绝绝对路径、盘符、冒号、反斜杠、空段、`.`、`..`、首尾 `/`、`//`、控制字符与超过 255 字节的路径。`AssetPath::parse` 返回 `Result<AssetPath>`，所有公共入口只收 `AssetPath`，非法路径在类型层就构造不出来。物理目录名可以含非 ASCII，但入库时必须由扫描器规范化成 ASCII 逻辑路径；映射关系写进清单的 `source` 字段。`AssetPath` 另提供 `AssetPath::root()` 表示空前缀（内部空串，`str()` 显示为 `/`），只用于 `mount` / `list` 的根；`parse("")` 与 `parse("/")` 仍返回 `asset-path-invalid`，避免把根与普通路径混为一谈。

2. **`AssetKind` 是清单分类与 loader 选择器**：`Auto`、`Image`、`Svg`、`Font`、`MessageCatalog`、`Binary`。`Auto` 只允许出现在请求里，清单条目必须是具体 kind；同一逻辑路径在清单中只能有一个 kind，跨 kind 复用同一份字节靠内容哈希去重，不靠同路径多 kind。`Text` / `JSON` 是 `load<AssetBytes>` 之上的便捷函数，不占 kind。`AssetRequest` 是值类型：构造即校验、可拷贝、可跨线程传递；路径合法性由 `AssetPath` 保证，request 不再做第二次解析。

3. **`AssetVariant` 是请求轴，`AssetVariantSpec` 是条目轴**：轴为 `scale`（float，默认 1.0）、`appearance`（`Any` / `Light` / `Dark`）、`locale`（BCP 47 ASCII，空串表示 any）、`platform`（`Any` / `Windows` / `MacOs` / `Linux` / `Wasm`）、`tags`（ASCII key/value 列表）。`AssetAppearance` 是 asset 自己的小枚举，不依赖 theming；调用方把 `ColorScheme` / `MediaQuery::scale_factor` / `Locale` 映射进来。

4. **`AssetManifest` 是唯一清单模型**：JSON schema 1，由扫描器生成并提交，不手写 DSL。顶层 `schema` / `generator` / `blobs` / `assets`；`blobs` 是 `hash → {size, offset, codec}`；`assets` 每条含 `path`、`kind`、`media_type`、`variants`、`depends_on`、`tags`；每个 variant 含轴、`hash`、`source`。条目按 `path` 再按 variant 元组排序；`from_json` / `to_json` 往返无损；未知 schema 版本报 `asset-manifest-corrupt`，不猜。`blobs` 的 `offset` 只在 pack 中有意义，directory 写 0；variant 的 `source` 只写相对来源路径，不含构建机绝对路径。

5. **`AssetSource` 是来源抽象**：`name` / `stat` / `list` / `read` / `open`；可选 `write` 与 `watch`。`read` 接 `(path, variant_spec, expected_hash)`，实现读完后由 manager 再校验一次哈希，避免 TOCTOU。`AssetReader` 提供 `read(span)` / `seek` / `size` / `meta`，供大文件与范围读；`AssetChange` 携带 `path`、`kind`、`old_hash`、`new_hash`、`source`。

6. **`AssetManager` 是门面**：`create` / `mount` / `unmount` / `stat` / `list` / `load<T>` / `load_async` / `open` / `acquire<T>` / `open_document` / `invalidate` / `on_changed` / `poll` / `manifest`。同步 `load` 只用于本地快源（embed / pack / directory / memory）；`load_async` 是回调 + 取消令牌，IO 与解码走 `ThreadPool`，完成回调回主队列；HTTP 源只允许走 async。**内部值缓存自带互斥锁**：worker 解码完成后直接 `submit` 入缓存，`get` / `submit` / 淘汰共用同一把锁，不要求先回主线程；只有 `AssetValue` 交付与 `on_changed` 通知回主队列。`AssetManager` 不做内部线程。

7. **内部值缓存**：键为 `(内容哈希, loader_id, 影响产物的选项摘要)`，成本按载荷字节计，默认 64 MB，LRU 淘汰；缓存存 `shared_ptr<const void>`，`AssetValue<T>` 按 `type_index` 校验后共享。`AssetOptions` 的字段：`cache_budget_bytes`（默认 64 MB）、`max_asset_bytes`（默认 256 MB）、`lease_limit`（默认 128）、`lease_bytes_limit`（默认 0 = 不限）、`hot_reload`（默认 false）。`max_asset_bytes` 只约束整块 `load` / `load_async`，`AssetReader` 走流式不受此限。`submit` 前先查 in-flight 表，同一键只允许一个 worker 解码，其余等待结果；in-flight 表与缓存同锁。淘汰时把被逐出的 `shared_ptr` 搬到锁外释放，避免在锁内跑析构。`ImageCache` 保持原样，asset 缓存与它各自独立预算；**v1 不提供 `ImageCache` 桥接**（不自动回写、不从 asset 反填），迁移到 asset 的应用应自行调低 `ImageCache` 预算或不再使用它。`AssetManager` 的 `debug_cache_stats()` 在头文件始终声明，`.cpp` 体按 `AURORA_ENABLE_DEBUG` 裁切；关闭时返回 `available = false` 的空统计，不把诊断面带进稳定 ABI。

8. **四类生命周期**：
   - `AssetValue<T>`：不可变值，`shared_ptr<const T>` + `AssetMeta`；可拷贝、可跨帧持有、进 LRU。
   - `AssetReader`：流 / 范围读，move-only，不缓存，生命周期跟随调用方。
   - `AssetLease<T>`：设备 / 后端租约，`release()` 幂等，析构兜底释放；不缓存，不参与 LRU，但有**独立租约上限**：`lease_limit`（默认 128）与可选 `lease_bytes_limit`（默认 0 = 不限）。`acquire<T>(request, LeaseFactory)` 先读字节，再由 `LeaseFactory` 返回 `{handle, release, cost_bytes}`；manager 按 `cost_bytes` 累计，`release` 扣减；超过上限时新申请返回 `asset-lease-exhausted`，hint 指向先 `release()` 或调高上限。`AssetLease` 的构造函数私有，只能由 `AssetManager::acquire` 产生，防止绕过计数。
   - `AssetDocument`：可变文档，持有可变字节与保存回调；`save` / `reload`；不缓存，由应用或编辑器持有。`save` 只把字节写回可写来源并返回新的 `AssetMeta`；清单视图更新复用热重载管线——`DirectorySource` 的文件变化由 `poll()` 检出后重扫该条目并失效缓存，`MemorySource` 在 `write` 内直接更新自己的条目；`save` 不隐式重建整份清单，避免每次保存都全量扫描。调用方可在 `save` 后立即 `poll()` 一次以同步清单视图，否则等下一次轮询；`save` 依赖来源的 `watch` 已启用，未启用时只写字节，清单视图由调用方重建。

9. **错误组**：`codespec/errors.toml` 新增 `asset` 组，首批 15 个 slug：

| slug | kind | 触发 |
|:---|:---|:---|
| `asset-path-invalid` | invalid | 路径不合规 |
| `asset-not-found` | not-found | 清单与来源都没有该逻辑路径 |
| `asset-variant-unresolved` | not-found | 轴回退后仍无匹配 |
| `asset-ambiguous` | conflict | 同分候选多于一个 |
| `asset-duplicate-entry` | conflict | 同 path + kind + variant 重复 |
| `asset-unsupported-kind` | unsupported | 没有为该 kind 注册 loader |
| `asset-unsupported-codec` | unsupported | 包使用了当前构建未编入的 codec |
| `asset-source-unavailable` | unavailable | 来源未挂载、离线或只支持 async |
| `asset-too-large` | exhausted | 单资产超过 `max_asset_bytes` |
| `asset-lease-exhausted` | exhausted | 租约数量 / 字节超过 `lease_limit` / `lease_bytes_limit` |
| `asset-manifest-corrupt` | corrupt | 清单 schema / 字段 / 依赖环非法 |
| `asset-pack-corrupt` | corrupt | 包 magic / 版本 / 头部 / 清单损坏 |
| `asset-hash-mismatch` | corrupt | 读出的字节与期望哈希不符 |
| `asset-decode-failed` | corrupt | loader 存在但字节无法解码 |
| `asset-write-failed` | io | `AssetDocument::save` 写失败 |

### 变体解析：确定性回退

解析不是「按目录名猜」，而是固定权重的打分：先按 path + kind 过滤，再对每个候选算分，取最高分；同分报 `asset-ambiguous` 并回带候选（path、variant、source），不取第一个。

| 轴 | 权重 | 打分 |
|:---|--:|:---|
| scale | 8 | 精确 8；大于请求的最小档 7；小于请求的最大档 6；其余 0 |
| appearance | 4 | 精确 4；`Any` 3；相反档 0 |
| locale | 2 | 按匹配子标签深度计分：`zh-Hans-CN` 3、`zh-Hans` 2、`zh` 1、default 0 |
| platform | 1 | 精确 1；`Any` 0；其他 0 |
| tags | 每标签 1 | 请求标签集合 ⊆ 条目标签集合才计分；请求为空时本维度跳过（不计 0） |

固定例子：请求 scale 1.8、候选 1.0/2.0 → 2.0（7 > 0）；请求 2.7、候选 2.0/3.0 → 3.0（7 > 6）；请求 4.0、候选 1.0/2.0 → 2.0（6 > 0）。locale `zh-Hans-CN` 依次落到 `zh-Hans-CN` → `zh-Hans` → `zh` → default；appearance dark 只接受 dark 或 `Any`，只有 light 时报 `asset-variant-unresolved`，不跨到相反档；platform windows 落到 windows 或 `Any`。请求标签为空时 tags 维度不参与打分，避免「无标签请求」被有标签条目以 0 分误伤；请求非空时，条目缺少任一请求标签即 0 分。

同分是设计上的错误，不是「先到先得」：例如两个来源都提供 `logo.png` 的 dark 变体且优先级相同，或清单里同一 path 的同一 variant 出现两次，都必须报 `asset-ambiguous` / `asset-duplicate-entry`，让冲突在构建期或首次加载时可见。

### 多源分层与包格式

1. **挂载模型**：`mount(prefix, source, priority)`；匹配按最长前缀优先，同前缀按优先级高者优先，同前缀同优先级后挂载者覆盖先挂载者。跨来源的变体集合先合并再解析：高优先级来源可以只覆盖 dark 变体，light 仍落到低优先级来源；解析出同分且来源优先级相同才报歧义。这样应用可以「只换一套暗色图」，不必复制整套资产。

2. **内建来源**：
   - `EmbeddedSource`：同一份 `AUPK` 字节的只读视图，由生成的字节数组承载；无文件系统依赖，wasm 主通道。
   - `DirectorySource`：根目录 + 清单，开发期主通道；`std::filesystem` 读取，符号链接必须 canonicalize 后仍在根内；可选 `watch`。
   - `PackSource`：`.aupak` 文件，mmap 或整读；校验 magic / 版本 / 清单哈希 / blob 哈希；只读，支持范围读。
   - `MemorySource`：程序化注册，测试与插件用；可写，供 `AssetDocument` 测试。
   - HTTP：不作为 asset 核心的公共头，落在 net/http_asset_source.h（计划）的适配器里，实现 `AssetSource` 的 async 腿；ETag / If-None-Match、内存或磁盘缓存、禁止 UI 线程同步等待。这样 asset 公共头不依赖 net，不需要网络的消费者不付链接成本。

3. **包格式 `AUPK` v1**：固定小端；magic 为 4 字节 `41 55 50 4B`（ASCII `AUPK`），随后 `u16 version = 1`、`u16 flags`、`u32 manifest_size`（**UTF-8 JSON 清单的字节数，不含对齐填充**）、`u64 blob_offset`（**从文件起始计，16 字节对齐**）、`u64 blob_size`、32 字节 SHA-256(manifest)、保留区；随后是紧凑 JSON 清单与 16 字节对齐的 blob 区。清单的 `blobs` 记录 `hash → {offset, size, codec}`；v1 `codec` 只允许 `store`，`gzip` / `zlib` 字段预留，解码器缺失时报 `asset-unsupported-codec`，不静默当 store 读。blob 按哈希排序、条目按 path + variant 排序、不写时间戳、不写构建机路径；同一输入两次构建必须字节一致。

4. **embed 不是第二种格式**：`embed` 只是把同一份 `.aupak` 字节生成成 C++ 数组，`EmbeddedSource` 用 `PackSource::from_memory` 读它。这样「目录 → 包 → 内嵌」共用一条解析路径，不会出现内嵌清单与包清单两套真源。

### 接线批次：与现有模块的薄适配

1. **Image / Svg**：asset 核心注册 `Image` loader，按清单的 `media_type` / kind 选 `image::ImageCodecRegistry` 的解码器；SVG 走既有 `load_image_svg` 的字节入口，按 `AssetLoadOptions.target_width/height` 光栅化。`ImageView::from_asset(AssetManager&, AssetRequest)` 是新增静态工厂，`from_file` 不动；`ImageCache` 不合并、不改键空间。

2. **Font**：render/font_asset.h（计划）提供 `register_font_asset(AssetManager&, family, request)`：读字节、按 `FontEngine` 既有语义注册。`FontFace::mem` 仍是 `shared_ptr<vector<uint8_t>>`，适配器接受一次编码字节拷贝（字体注册是一次性、低频，复制不进入热路径）；不为 asset 改 FontFace 的存储模型。

3. **MessageCatalog**：i18n/catalog_asset.h（计划）提供 `register_catalog_loader(AssetManager&)`，注册 `MessageCatalog` loader：`MessageCatalog` + `load_binary(span)`，返回 `shared_ptr<const MessageCatalog>`；`load<MessageCatalog>` 因此可用。未注册时返回 `asset-unsupported-kind`，hint 指向该注册函数。

4. **Icon**：icon/icon_asset.h（计划）提供 `register_icon_assets(AssetManager&, prefix = "icons/")`：`list` 出 `*.svg`，逐个 `load<AssetBytes>`，`IconData::svg(bytes, path)` 后委托 `IconRegistry::register_icon`。不新建第二套名字层；已注册的名字不覆盖，返回 `asset-duplicate-entry` 并列出冲突。

5. **Environment 注入**：`Environment::with<AssetManager*>(&manager)` 沿既有类型键值链向下传播；调用方用 `environment().get<AssetManager*>()` 读取。进程级 `default_asset_manager()` 提供空来源单例，应用/测试自行 mount；测试用 `MemorySource`，不碰文件系统。

6. **热重载**：`DirectorySource` 的 `watch` 由 `FileWatcher` 驱动，`AssetManager::poll()` 显式推进（应用挂到帧循环或 `Scheduler::set_interval`，不新增线程）。变更时重算哈希；哈希未变则忽略；变了则更新目录源的清单视图、失效旧哈希对应的缓存条目、向 `on_changed` 订阅者发 `AssetChange`。`AssetDocument::save` 写回后走同一条 `poll()` 管线，不另建清单更新路径。已经发出的 `AssetValue` 是不可变快照，继续有效；下一次 `load` 才拿新值。

7. **异步与 wasm**：`load_async(request, callback) -> AssetCancelToken`，回调在主线程恰好一次；本地快源可同步完成，HTTP 源必须异步。wasm 走 `EmbeddedSource` / `MemorySource`；`DirectorySource` 在 wasm 返回 `asset-source-unavailable`，不假装有文件系统。

### 迁移批次：加法式落地

1. **既有 API 零改动**：`Image::load` / `load_svg`、`register_font_memory` / `register_font_file`、`IconRegistry`、`MessageCatalog::load_binary` 的签名与语义都不动；asset 只增适配器。没有 deprecation，没有 breaking change。
2. **内置资产不迁入 asset**：内置词表继续走生成的字节表（`i18n/builtin_messages.gen.h`），因为它们要在 asset 系统启动前就可用，迁入会引入 bootstrap 环；它们不是应用资产，不占清单。（后续提案已将内置 Noto Sans 字体整体移除——库不再内置任何字体，字体改由统一跨平台发现与应用注册提供；本条关于词表的结论不受影响。）
3. **demo 逐步迁移**：新增 `demo_asset_gallery`，开发期用 `DirectorySource`，发布期用 `EmbeddedSource`；既有 `demo_image` 等可以继续 `from_file`，不强制迁移。CI 增加 `scan --check`、`pack`、`embed` 三步，验证清单与包不漂移。
4. **工具链**：tools/asset 的 `aurora_assets` 子命令 `scan` / `pack` / `embed` / `verify` / `list` / `extract` / `watch`；cmake/AuroraAssets.cmake 提供 `aurora_add_asset_pack` 与 `aurora_embed_asset_pack`，用 `add_custom_command` 把清单、包、生成源串成依赖。工具输出支持 `--json`，错误走结构化错误码，不新增 printf。`pack` 内置确定性门禁：只允许白名单字段，时间戳 / 构建机绝对路径 / 未排序遍历直接拒包；测试只调 `aurora_assets pack` 两次比对，不在测试里复制打包逻辑。
5. **不新增构建开关**：asset 随库常编入；工具随既有 tools 目标构建。包格式版本是数据字段，不是 feature 宏。

### 收束批次：文档、数据与治理

1. 新增子系统规格 codespec/specification/10-asset.md（已落地）：清单 schema、包格式、变体打分表、四类生命周期、热重载时序、工具与 CMake 用法、路径命名规范。
2. `codespec/ARCHITECTURE.md` §4 增 `asset/` 模块行，§11 增一条设计不变量：资产身份是逻辑路径；内容哈希只做完整性与去重；变体解析必须确定性；租约与文档不得进入值缓存，租约另有独立上限。
3. `codespec/SPECIFICATIONS.md` §5 增 `SPEC.FEAT.ASSET.PIPELINE.001`，§8.1 文档地图增 10-asset.md；`codespec/CODING_STANDARDS.md` §2 增资产路径命名条目（ASCII、小写、表达含义、变体段保留）。
4. `codespec/errors.toml` 新增 `asset` 组，重建 error_codes.gen.h、ERROR_CATALOG.md 与 aurora_api.json 的 error_codes 段；aurora_api.json 重建；tools/check/umbrella_manifest.txt 把 5 个新公共头登记进 `[direct]`；CHANGELOG.md 记 Added。
5. 性能基线、API 预算复核、golden 与手工走查；提案状态转已归档。

### 非目标边界

- 不做资产编辑器 / 导入 UI / DCC 集成；清单由 CLI 扫描生成，人只 review 生成物。
- 不做 DRM、加密、签名、许可证校验；包只保证完整性（哈希）与确定性，不保证保密性。
- v1 不做压缩编码器；`CompressionCodecRegistry` 没有压缩器，包只 store，codec 字段预留。
- 不做 3D 场景图 / 网格 / 材质管线；3D 与自定义类型走扩展 loader 或 `Binary`。
- 不做代码热重载；`app/hot_reload.h` 的 UI 热重载与 asset 数据热重载是两条线。
- 不做 CDN / 重试 / 鉴权等业务逻辑；HTTP 源只是通用取字节适配器，重试与鉴权归调用方或 `net` 层。
- 不替换 `ImageCache`、`FontEngine`、`IconRegistry`、`MessageCatalog`；它们是各自领域的权威，asset 只做薄适配。
- v1 不做 `ImageCache` 桥接；两者独立预算，同一张图可能各存一份，迁移由应用决策。
- 不内置图标 / 字体 / 主题资产；延续 CHG-019 的决策。
- 不引入公共整数 ID；内部索引可以有，公共身份只用逻辑路径。
- 不允许 HTTP 同步读跑在 UI 线程；`load` 对 async-only 来源返回 `asset-source-unavailable`，hint 指向 `load_async`。
- v1 的 `AUPK` 只读；`AssetDocument` 只写可写来源（Directory / Memory），不写包。

## 验收判据

1. **路径构造即校验**：单测覆盖绝对路径、盘符、反斜杠、`.`、`..`、空段、`//`、首尾 `/`、控制字符、非 ASCII、超 255 字节，全部返回 `asset-path-invalid`；合法路径 `images/logo.png` 通过；`AssetPath::root()` 可构造，`parse("")` / `parse("/")` 仍报 `asset-path-invalid`。**变异自证**：放开 `..` 规则，对应用例必须转红。

2. **清单往返**：`scan` 生成清单 → `pack` → `list` / `load`，path、kind、hash、variant 逐项一致；`verify` 对缺条目、重复 path + kind + variant、依赖环、坏 schema 分别报结构化错误。**变异自证**：从包里删一个 variant 条目，`verify` 必须转红。

3. **包确定性**：同一输入构建两次字节一致；打乱目录遍历顺序后仍一致；包内无时间戳、无构建机绝对路径。确定性由 `aurora_assets pack` 内置白名单门禁保证，测试只调用工具两次比对。**变异自证**：写入一个时间戳字段，两次构建字节不等，用例必须转红。

4. **变体解析表**：表驱动覆盖 scale 1.8→2.0、2.7→3.0、4.0→2.0；locale `zh-Hans-CN → zh-Hans → zh → default`；appearance dark→dark/Any、只有 light 时报 unresolved；platform windows→windows/Any；tags 请求 `{brand=acme}` 命中 `{brand=acme, theme=dark}`、不命中 `{theme=dark}`、请求空标签时跳过 tags 维度；同分报 `asset-ambiguous` 并回带候选。**变异自证**：把 scale 回退改成「取最近」（1.2 会选 1.0 而不是 2.0），用例必须转红；去掉 locale 链，`zh-Hans-CN` 用例必须转红。

5. **分层与覆盖**：目录源挂 `AssetPath::root()`、内存源挂 `/images` 且只提供 dark 变体；dark 请求命中内存源，light 请求落到目录源；unmount 后 dark 回到目录源；同前缀同优先级冲突报 `asset-ambiguous`，高优先级覆盖低优先级。**变异自证**：改成「后挂载者无条件覆盖全部变体」，light 用例必须转红。

6. **完整性错误**：坏 magic、坏版本、坏清单哈希、坏 blob 哈希分别报 `asset-pack-corrupt` / `asset-hash-mismatch`，不崩溃，`Error::where` 指向包路径，`suggestion` 给出 `aurora_assets verify` 命令；包声明 `gzip` 但本构建无解码器时报 `asset-unsupported-codec`。**变异自证**：跳过哈希校验，坏 blob 用例必须转红。

7. **缓存与所有权**：同一 `(hash, loader_id, 选项摘要)` 两次 `load<Image>` 返回同一个 `shared_ptr`；不同目标尺寸的 SVG 不共享条目；超预算按 LRU 淘汰，已持有的 `AssetValue` 仍有效；`AssetReader` / `AssetLease` / `AssetDocument` 不计入 LRU 预算；并发 `load_async` 同一键只解码一次，worker 直接 submit 到带锁缓存，`get` 与淘汰同锁。**变异自证**：缓存键只用 path，两个变体用例必须转红；把 `get()` 改成按值返回 `Image`，指针身份用例必须转红。

8. **热重载**：目录源文件内容变更 → `poll` 检出 → 哈希变化 → 旧缓存失效 → `on_changed` 恰好一次；下一次 `load` 拿新字节；旧 `AssetValue` 仍可读。**变异自证**：只失效缓存但不发通知，订阅用例必须转红；全部缓存清空，未变更资产的重载计数用例必须转红。

9. **四类生命周期**：`AssetReader` 的 `seek` / 范围读 / EOF 语义正确；`AssetLease` 的 `release` 恰好一次（计数器）；默认 128 个租约上限，第 129 个返回 `asset-lease-exhausted`；`lease_bytes_limit` 按 `cost_bytes` 累计；`AssetDocument` 在 `MemorySource` 上编辑 → `save` → `reload` 往返；`save` 后 `poll()` 能检出并更新清单视图，下一次 `load` 拿新字节，旧值仍有效；租约与文档不出现在缓存统计，统计经 `debug_cache_stats()` 断言。**变异自证**：`release` 改成可重入两次，计数器用例必须转红；把租约塞进 LRU，预算用例必须转红；去掉租约上限，第 129 个申请用例必须转红。

10. **既有模块适配**：`register_font_asset` 注册的族能渲染文本；`register_catalog_loader` 后 `load<MessageCatalog>` 能解析一条 `AUM1` 消息；`register_icon_assets` 后 `IconRegistry::lookup("close")` 命中且未新建第二套名字层。**变异自证**：绕过 `IconRegistry` 直接建一张 name→bytes 表，结构用例必须转红（不存在该 API）。

11. **wasm 与无文件系统**：`EmbeddedSource` 在 wasm 目标加载图片/字节，不引用 `std::filesystem`；`DirectorySource` 在 wasm 返回 `asset-source-unavailable`；生成物不含本机绝对路径。**变异自证**：让 `EmbeddedSource` 转调 `Image::load(path)`，wasm 用例必须转红。

12. **预算与门禁**：重建后 `check_api_budget` ≤ 61,000 tokens（起草时约 56,837，预期增量 2,500–3,500）；`check_api_schema_sync`、`check_naming_conventions`、`check_doc_comments`、`check_umbrella_header`、`check_arch_module_map`、`check_core_layer_boundary`、`check_code_doc_sync`、`check_change_proposals`、`check_codespec_xref`、`check_no_cjk_literals`、`check_no_hardcoded_paths` 全绿。**变异自证**：从 umbrella 清单删一个 asset 头，`check_umbrella_header` 必须转红。

13. **基线与走查**：`demo_asset_gallery` 在明 / 暗、1x / 2x 下出 golden，既有 golden 零差异；手工走查覆盖 Windows、Linux（X11/Wayland 任一）、macOS 三端的 directory / pack / embedded 与热重载，用例按 `TC-ASSET-001` 起连续编号，预期与实测逐字对齐。**变异自证**：把 scale 打分表里的「大于请求的最小档」改成「小于请求的最大档」，2x golden 必须转红。

## 回写落点

- `codespec/ARCHITECTURE.md`（§4 模块映射增 `asset/` 域一行；§11 设计不变量增「资产身份与缓存生命周期」一条，`check_arch_module_map` 据 §4 校验）
- `codespec/SPECIFICATIONS.md`（§5 特性清单增 `SPEC.FEAT.ASSET.PIPELINE.001`；§8.1 子系统规格表增 10-asset.md）
- codespec/specification/10-asset.md（新增，计划/待建：清单 schema、包格式、变体打分、四类生命周期、热重载、工具与 CMake）
- `codespec/CODING_STANDARDS.md`（§2 命名增资产逻辑路径规范：ASCII 小写、`/` 分隔、无 `..`、变体段保留、表达含义而非位置）
- `codespec/errors.toml`（新增 `asset` 组 15 个 slug，经生成器重建 error_codes.gen.h、ERROR_CATALOG.md 与 aurora_api.json 的 error_codes 段）
- aurora_api.json（`--target aurora_api_json` 重建，不手改）
- tools/check/umbrella_manifest.txt（5 个新公共头登记进 `[direct]`）
- CHANGELOG.md（Added：统一资产管线；版本按 MINOR 处理）
- codespec/manual-test/（可选资产卷：三端 directory / pack / embedded / 热重载走查）