# 10 资产管理（`asset/`）

本规格是 `aurora::asset` 子系统的权威文档：逻辑路径、清单 schema、变体解析、AUPK 包格式、来源与挂载、四类生命周期、缓存、热重载、适配器、工具与 CMake 助手。源码头为 `include/aurora/asset/{path,manifest,source,loader,asset}.h`，实现位于 `src/aurora/asset/`。

## 10.1 模块边界与公共头

| 公共头 | 主要类型 | 职责 |
|:---|:---|:---|
| `aurora/asset/path.h` | `AssetPath` | 构造即校验的 ASCII 逻辑路径（唯一公共身份） |
| `aurora/asset/manifest.h` | `AssetManifest`、`AssetEntry`、`AssetVariantEntry`、`AssetBlob`、`AssetKind`、`AssetVariant`、`AssetAppearance`、`AssetPlatform`、`AssetTag` | 清单解析 / 序列化 / 查询、变体轴 |
| `aurora/asset/source.h` | `AssetSource`、`AssetReader`、`AssetStat`、`AssetEntryInfo`、`AssetChange`、`MemorySource`、`DirectorySource`、`PackSource`、`EmbeddedSource` | 来源抽象与四种内置来源 |
| `aurora/asset/loader.h` | `AssetLoaderRegistry`、`AssetLoader`、`AssetLoadContext`、`AssetLoadOptions`、`AssetBytes` | 类型擦除的 loader 注册与分派 |
| `aurora/asset/asset.h` | `AssetManager`、`AssetRequest`、`AssetValue<T>`、`AssetLease<T>`、`AssetLeaseBudget`、`LeaseFactory<T>`、`AssetDocument`、`AssetOptions`、`AssetCacheStats`、`AssetSubscription`、`AssetCancelToken`、`default_asset_manager()` | 门面、四类生命周期、值缓存与租约预算 |

边界约束：

- 公共身份只用逻辑路径，不暴露公共整数 ID；整数只允许作为内部索引。
- `asset/` 公共头不依赖 `net/`，也不依赖 `state/async.h` 的 `Task`。
- 主题、着色器、音频、视频不内建为 loader；第三方类型走 `AssetLoaderRegistry` 或按 `Binary` 取字节。
- 资产缓存与 `ImageCache` 各自独立预算，v1 不做桥接。

## 10.2 逻辑路径与命名

- 合法字符：ASCII `[a-z0-9._-]` 与 `/`；`AssetPath::parse` 拒绝绝对路径、盘符、冒号、反斜杠、空段、`.`、`..`、首尾 `/`、`//`、控制字节、非 ASCII 与超过 255 字节的路径。
- `AssetPath::root()` 是显式根值（`str()` 为 `/`），只用于 `mount` / `list` 的根；`parse("")` 与 `parse("/")` 返回 `asset-path-invalid`。
- 路径语义：小写、表达用途（`images/logo.png`、`fonts/ui/regular.ttf`），不表达物理位置或构建产物编号。
- 扫描器的文件名约定：逻辑路径 = 相对目录（小写）+ 主文件名（小写保留未识别点段）+ 扩展名（小写）。主文件名尾部按从右向左剥离变体段：附着在主名尾部的 `@<scale>x`（如 `logo@2x.png`、`logo@2x.dark.png`，剥离后主名保留 `logo`）、点分隔的 `dark`/`light`、`windows`/`macos`/`linux`/`wasm`、BCP 47 locale（两字母或带 `-` 的 `xx-YY` 形态）；变体段不进入逻辑路径，只是同一逻辑路径的变体维度。物理目录 / 文件名必须是 ASCII，非 ASCII 文件名直接报 `asset-path-invalid`。
- 扩展名 → kind：`png/jpg/jpeg/webp/bmp/gif` → `Image`，`svg` → `Svg`，`ttf/otf/ttc/woff/woff2` → `Font`，`aum/aum1` → `MessageCatalog`，其余 → `Binary`。

## 10.3 清单 schema（JSON schema 1）

顶层字段：`schema`（= 1）、`generator`、`blobs`、`assets`。

- `blobs`：`hash → { size, offset, codec }`；目录清单 `offset` 恒 0，包清单 `offset` 相对 blob 区起点；v1 `codec` 只允许 `store`。
- `assets[]`：`path`、`kind`（`image` / `svg` / `font` / `message-catalog` / `binary`）、`media_type`、可选 `tags` / `depends_on`、`variants[]`。
- `variants[]`：`scale`（正浮点）、`appearance`（`any`/`light`/`dark`）、`locale`（ASCII）、`platform`（`any`/`windows`/`macos`/`linux`/`wasm`）、可选 `tags`、`hash`（小写 SHA-256 hex）、`source`（根内相对文件路径，拒绝 `/` 开头、反斜杠与 `..`）。
- 校验：路径 / kind / 变体唯一；`depends_on` 不得成环且目标存在；`hash` 长度 64 小写 hex；`source` 必须落在根内。错误统一为 `asset-manifest-corrupt` / `asset-duplicate-entry`。

## 10.4 变体解析与打分

解析先硬过滤，再打分取最高；同分报 `asset-ambiguous`。

- **硬过滤**：请求 `appearance` 非 `Any` 时，候选必须为同一 appearance 或 `Any`（相反档直接排除）；请求 `locale` 非空时，候选 locale 必须是请求的前缀链成员（大小写敏感，`zh-Hans-CN → zh-Hans → zh`）；请求 `tags` 每个 `key=value` 都必须命中候选。
- **打分**：`scale` 精确 8 / 大于请求的最小档 7 / 其余最大下档 6；`appearance` 精确 4 / `Any` 3；`locale` 子标签深度 1–3 按 2 分；`platform` 精确 1 / `Any` 1；每个命中 tag 1 分。
- **性能示例**：请求 1.8 命中 2.0（不是 1.0）；请求 2.7 命中 3.0；同时有 1.0/2.0 时请求 4.0 命中 2.0。

## 10.5 AUPK v1 包格式

小端、16 字节对齐、只读：

| 偏移 | 类型 | 字段 |
|:---|:---|:---|
| 0 | 4 字节 | magic `AUPK`（`41 55 50 4B`） |
| 4 | `u16` | version = 1 |
| 6 | `u16` | flags = 0 |
| 8 | `u32` | manifest_size（紧凑 UTF-8 JSON 字节数，不含对齐填充） |
| 12 | `u64` | blob_offset（从文件起始计，16 字节对齐） |
| 20 | `u64` | blob_size（blob 区总字节数） |
| 28 | 32 字节 | SHA-256(manifest 字节) |
| 60 | 4 字节 | reserved = 0 |
| 64 | `manifest_size` 字节 | 紧凑 JSON 清单 |
| `blob_offset` | `blob_size` 字节 | blob 区：按哈希升序拼接的去重载荷 |

确定性：blob 按哈希排序、条目按 path + variant 排序、不写时间戳与构建机路径；同一输入两次 `pack` 字节一致。`verify` 校验头、清单哈希、blob 哈希与每条变体可读；坏头 / 坏清单哈希报 `asset-pack-corrupt`，坏 blob 报 `asset-hash-mismatch`。包不压缩（`codec=store`），未知 codec 报 `asset-unsupported-codec`。

## 10.6 来源与挂载

- `MemorySource`：程序化注册，可写，测试 / 插件用。`MemorySource::save` 后经 `poll` 刷新合并视图。
- `DirectorySource`：根目录 + 清单（默认 `aurora.assets.json`）。每次读写做 canonical 根内校验，拒绝越界路径与反斜杠；缺失文件映射 `asset-not-found`；`write` 写回磁盘，内存清单哈希需 `poll` 刷新。`AURORA_PLATFORM_WASM` 下 `create` 直接返回 `asset-source-unavailable`。
- `PackSource`：打开 `.aupak` 文件或 `from_memory`，只读，按清单 blob 表范围读。
- `EmbeddedSource`：由 `embed` 生成的 C++ 字节数组构造，与 `PackSource` 共用解析路径。
- 挂载：`AssetManager::mount(prefix, source, priority)` 按最长前缀匹配、同前缀高优先级覆盖低优先级；跨源合并同逻辑路径的变体集合。

## 10.7 四类生命周期与缓存

| 生命周期 | 入口 | 语义 |
|:---|:---|:---|
| `AssetValue<T>` | `load<T>` / `load_async<T>` | 不可变解码值 + `AssetMeta`；`shared_ptr` 共享；受 LRU 预算约束 |
| `AssetReader` | `open` | 流式读 / `seek` / `size` / `meta`；不缓存、不计预算 |
| `AssetLease<T>` | `acquire<T>(request, factory)` | 设备 / 后端句柄租约；独立 `AssetLeaseBudget`（默认 128 个上限），超限或工厂返回空句柄时回收并报错；释放恰好一次 |
| `AssetDocument` | `open_document` | 可写来源的可变文档；`save()` 写回并返回刷新元数据，`reload()` 重读；不进入值缓存 |

- 缓存键：`path + hash + kind + result_type + loader registry version + AssetLoadOptions::signature()`；LRU 默认 64 MB（`AssetOptions::cache_budget_bytes`）。
- `load` 整块上限 `max_asset_bytes`（默认 256 MB）；`max_asset_bytes != 0` 时 `read_bytes` 先 stat 预检，超限报 `asset-too-large`。
- 同一键并发 `load_async` 单飞（in-flight 表）；取消令牌在回调前检查，不再投递。
- `invalidate(path)` 递增代际，防止过期在途解码回填；`debug_cache_stats()` 在未开 `AURORA_ENABLE_DEBUG` 时 `available == false`。
- 已发出的 `AssetValue` 是不可变快照，缓存失效后继续有效。

## 10.8 热重载

- `AssetOptions::hot_reload = true` 时 `mount` 对目录源调用 `watch`；`AssetManager::poll()` 显式推进（应用挂帧循环或定时器，不新增线程）。
- 流程：`FileWatcher` 报变更 → `DirectorySource` 重算哈希 → 哈希未变忽略 → 变更则更新该源清单视图（`source` / `hash`）→ `AssetManager` 失效对应条目缓存 → `on_changed` 订阅者收到 `AssetChange{path, kind, old_hash, new_hash, source}`。
- `AssetDocument::save` 走同一条 `poll()` 管线，不另建更新路径。

## 10.9 适配器与注入

- `aurora/render/font_asset.h`：`render::register_font_asset(manager, family, request)` 从资产请求取字体字节并注册逻辑族名，薄封装既有 `register_font_memory`。
- `aurora/i18n/catalog_asset.h`：`register_catalog_loader(AssetManager&)` 注册 `MessageCatalog` loader；未注册时加载报 `asset-unsupported-kind`。
- `aurora/icon/icon_asset.h`：`register_icon_assets(AssetManager&, prefix = root)` 把前缀下 `.svg` 资产注册进既有 `IconRegistry`，不新建名字层。
- `aurora/widget/image_widget.h`：`ImageView::from_asset(manager, request)` 经 `manager.load<Image>` 解码，失败返回空位图。
- 默认实例：`default_asset_manager()` 返回无挂载来源的进程级单例；应用 / 测试用 `Environment::with<AssetManager*>(&manager)` 沿着链条传递，调用方用 `environment().get<AssetManager*>()` 读取。

## 10.10 工具 `aurora_assets`

构建产物 `build/aurora_assets`（`tools/asset/aurora_assets.cpp`）。所有子命令支持 `--json`，错误为结构化 `Error::to_json()`；退出码 0 成功 / 1 业务失败 / 2 用法错误。

| 子命令 | 作用 | 关键选项 |
|:---|:---|:---|
| `scan <root>` | 扫描目录生成确定性清单（含 blobs 表） | `--manifest NAME`、`--output FILE`、`--check`、`--json` |
| `pack <root>` | 从目录源生成确定性 `.aupak` 包 | `--output FILE`（必填）、`--manifest`、`--check`、`--json` |
| `embed <pack>` | 把包字节生成为 C++ 头（命名空间 `aurora::asset::generated`，`<symbol>` 与 `<symbol>_size`） | `--output FILE`、`--symbol NAME`、`--json` |
| `verify <pack-or-root>` | 校验清单 / 包头 / blob 哈希 / 每条变体 | `--manifest`、`--json` |
| `list <pack-or-root>` | 列出前缀下条目与变体 | `--prefix PATH`、`--manifest`、`--json` |
| `extract <pack-or-root> <path>` | 按变体轴解析并写出原始字节 | `--output FILE`、`--scale`、`--appearance`、`--locale`、`--platform`、`--tag key=value`、`--json` |
| `watch <root>` | 轮询目录源并输出变更 | `--interval-ms`、`--iterations`（0 = 持续）、`--json` |

`scan --check` 与 `pack --check` 用于 CI 门禁：生成物缺失或不一致时返回 1，不写文件。

## 10.11 CMake 助手

`cmake/AuroraAssets.cmake` 在 `include(AuroraTools)` 之后引入，定义 `aurora_assets` 目标与两个助手（均支持 `EXCLUDE_FROM_ALL`）：

```cmake
aurora_add_asset_pack(<target>
    ROOT <dir> [MANIFEST <name>] [OUTPUT <file.aupak>] [ARGS <extra...>])
aurora_embed_asset_pack(<target>
    PACK <file.aupak> OUTPUT <header.hpp> SYMBOL <identifier>)
```

- 输出路径经 PARENT_SCOPE 变量 `<target>_OUTPUT` 回传；`add_custom_command` 以源树文件列表与 `aurora_assets` 为依赖。
- `examples/demos/demo_asset_gallery.cpp` 是消费示例：开发态读 `DirectorySource`，发布态读 `EmbeddedSource`（构建期 `scan` 清单 → `pack` → `embed` 生成头，再由 AUTO-GENERATED 桥接单元暴露访问函数，demo 源码不直接包含生成头）。

## 10.12 错误码

`codespec/errors.toml` 的 `asset` 域（`ErrorDomain::Asset = 29`）登记 15 个 slug：`asset-path-invalid`、`asset-not-found`、`asset-variant-unresolved`、`asset-ambiguous`、`asset-duplicate-entry`、`asset-unsupported-kind`、`asset-unsupported-codec`、`asset-source-unavailable`、`asset-too-large`、`asset-lease-exhausted`、`asset-manifest-corrupt`、`asset-pack-corrupt`、`asset-hash-mismatch`、`asset-decode-failed`、`asset-write-failed`。全部失败走 `Result<T>` + 结构化 `Error`，不静默回落。