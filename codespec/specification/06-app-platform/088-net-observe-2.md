# 06-app-platform / 8.8 Socket 操作层（5/5 可观测与 Inspector）（续1）

> 返回章节目录：[06-app-platform.md](../06-app-platform.md) · 本文件是应用、窗口与平台规格的拆分章节，保留原 § 编号。

#### 8.8.37 请求时间线与活动条目（`HttpStage` / `StageMark` / `HttpRequestTimeline`）

本节记 §8.8.36 那枚头里的值层：公共枚举 `HttpStage` 与 `http_stage_text()`，结构体 `StageMark` / `HttpRequestTimeline` / `HttpActivityEntry` / `ActivitySnapshot`。阶段划分**不新造**——埋点只加在既有三档与建连出口上，「到点记一笔」；语义按真实控制流定死：

| 阶段 | 到达点 | 缺席 / 边界 |
|:---|:---|:---|
| `Connect` | TCP（或代理隧道）建立 | 含 DNS 解析与双栈竞速；DNS 失败记本阶段，`error_class = Dns` |
| `TlsHandshake` | TLS 握手完成 | 明文目标与复用连接不出现 |
| `ConnectionAcquired` | 传输就绪 | 新连接在 Connect / TLS 之后；复用连接的首枚 mark（offset 从 0 起） |
| `RequestSent` | 头与体全部交给传输层 | 流式体以最后一笔写入为界 |
| `FirstByte` | 读到应答头首字节 | 重定向跳也标；握手失败则无 |
| `BodyDone` | 最终一跳的线上体读完 | 中间重定向跳、`sink` 主动停读、WebSocket 握手不标 |

落码口径：

- **不设 `Dns` 阶段**：DNS 解析发生在全库唯一建连出口 `detail::await_connect_via` 内部（解析器 → 双栈竞速 → 建连，代理隧道也在同一出口内），HTTP 层拿不到独立的 DNS 边界。把「解析完成」硬铸成一枚阶段等于让阶段表记录一件观测点看不见的事；DNS 失败仍是可区分的——`error_class` 落 `Dns`、`failed_stage` 落 `Connect`。这条与网络栈提案 §13 的「DNS / connect」措辞冲突，按 §16 追加裁决记此。
- **`StageMark` 只留 `{stage, offset}`，不带字节数**：把「截至本阶段累计」与「本阶段增量」混进一枚字段，消费者无法判断该做差还是直接读；字节事实在条目的 `sent` / `received` 上已有唯一位置。偏移一律取自 `std::chrono::steady_clock`、单位微秒——墙钟会被 NTP 校时推着走，拿它做差值会得出负数或突跳；毫秒会把池化复用与本地回环那类亚毫秒交换整片量化成 0，而它们恰是性能排障最常问的那一段。`http_stage_text()` 交出稳定小写令牌（`connect` / `tls_handshake` / `connection_acquired` / `request_sent` / `first_byte` / `body_done`），跨进程只认这枚文本。
- **序标三枚**：`exchange_id` 进程内唯一、递增，是配对与排序的主键（从 1 起，进程生命周期内不回收）；`hop` 是重定向跳序号（0 起）；`pass` 是物理尝试序号（0 起，重试与凭据重放都递增）。凭据重放复用重试环的 `attempt` 配额，**不能**拿配额当尝试序号，否则「第几次物理往来」在认证重放里会重复；`pass` 独立计数，`hop` 只在一次尝试内部随 3xx 递增。
- **`timeline_of()` 取同一 `request_id` 下 `exchange_id` 最大的一跳（含在途）**：同一条逻辑请求的每一跳都记，最新一跳是「此刻它在哪」的答案；`timelines_of()` 按 `exchange_id` 升序交全部。空 `request_id` 或未知 id 分别回 `nullopt` / 空数组。`X-Request-Id` 被调用方显式关掉或熵不可得时，条目仍在、`request_id` 为空，只能从 `/api/network` 看见、不能被 `/api/network/request` 寻址——库不替调用方伪造标识。
- **失败归因复用既有纯函数 `error_class_of()`**：`error_class` 用 `std::optional`——成功 2xx 为空，≥400 为 `Status`（`error_class_of_status()`），传输失败为对应档。`failed_stage` 是**失败时正在进行的阶段**：守卫在进入每个阶段时记下当前阶段、失败收摊时读取；建连之外的本地拒绝（策略闸、能力闸、不可重放判定）在阶段开始前就失败，故为 `nullopt`。`status` 是「已收到应答头则为其状态码」——200 的体在中途断了仍是 200 + `net-recv-failed`，不是 0；只有根本没收到应答头才是 0。
- **覆盖面由不变量决定**：一次会完成的交换 = 一条条目。`send` 与 `open_stream` 都有体完成终点，全量收；`open_sse` 的每条流（含每一次重连）本身就是一次有始有终的 `open_stream`，按每条流一条收；`connect_websocket` 只收**握手**那一条，升级后的会话不进请求活动表（会话的收摊事实在 `WsCloseInfo` 里，属会话观测而非请求观测）。新鲜缓存命中记 `from_cache=true`、零 mark、`sent=0`、`received` 为交付体字节；陈旧副本的 304 重验证是一次真实线上交换，记 `from_cache=false`，最终体来自缓存这一层不另分叉；钩子短路交付同为零 mark、`sent=0`、`received` 为交出的体字节，但 `from_cache=false` 且带状态码（它与上面两类的辨认形态见 §8.8.40）。
- **两枚耗时的口径**：条目上的 `elapsed` 与时间线上的 `total` 都是微秒，在途时取「取快照那一刻的已耗时」，收摊后取守卫记下的定值。条目另带 `in_flight` / `abandoned` / `reused_connection` / `from_cache` / `truncated` 五枚事实位；`ActivitySnapshot.entries` 最新在前，`limit` 只影响返回条数、不影响 `dropped` / `truncated` 两枚计数器。
- **`host` 是呈现后的 authority**：含非缺省端口，IPv6 加方括号，**永不含用户信息段**；`path` 是呈现后的 origin-form（含查询串）。时间线只含 `request_id` / 序标 / 耗时 / 事实位 / marks，都是 `Public` 事实，故不过脱敏闸；条目里的文本字段逐个经 `present_field`（§8.8.38）。

判据：`utest_net_observability` 的 `stage_tokens_are_stable_lower_case`（六枚令牌逐字）、`lifecycle_pairs_begin_marks_and_end`（marks 单调不减且不超过 `total`、`request_id` / `method` / `path` / `host` / 状态 / 字节逐值、空 `request_id` 与未知 id 回 `nullopt` / 空数组）、`timeline_of_returns_newest_hop_including_in_flight`（同一 `request_id` 两跳：`timeline_of` 取较新那跳、在途时 `in_flight=true` 且 `total>0`、`timelines_of` 按 `exchange_id` 升序；较新者收摊后 `in_flight` 转假）、`error_classification_keeps_status_and_failed_stage`（404 无错误码、DNS 失败落 `error_class=Dns` / `error_code=net-dns-failed` / `failed_stage=Connect`、`pass` 随物理尝试递增）。发起侧阶段语义另有 `utest_net_http_client`（84 例）内的既有用例承担：`a_reused_connection_starts_at_connection_acquired`（复用连接无 `Connect` / `TlsHandshake`、首枚是 offset 0 的 `ConnectionAcquired`、`reused_connection=true`）、`a_mid_body_failure_keeps_the_answered_status`（200 的体中途失败仍是 200 + `failed_stage=BodyDone`，且时间线里没有 `BodyDone`）、重定向 / 重试 / 凭据重放的 `hop` / `pass` 展开例。`ActivitySnapshot` 的 `limit` 与计数器口径由 §8.8.36 那批用例与 §8.8.39 的端点例共同覆盖。

判据非空转已两轮变异自证：把 `timeline_of` 的「取最大 `exchange_id`」比较符反过来 → **只让** `timeline_of_returns_newest_hop_including_in_flight` 转红（12/13）；把复用连接首枚 mark 的 `reused_origin` 判据改成恒假 → 首枚 `ConnectionAcquired` 的偏移不再为 0，**只让** `utest_net_http_client.a_reused_connection_starts_at_connection_acquired` 转红（83/84）。后者证明「offset 从 0 起」是断言而非注释，前者证明「最新一跳」不是碰巧。

#### 8.8.38 凭据分级脱敏与进程级 `ExportPolicy`（`ExportSurface` / `FieldClass` / 两段式呈现）

公共面新增 `include/aurora/net/observability.h`（命名空间 `aurora::net`；只做脱敏，不依赖 HTTP）与实现 `src/aurora/net/observability.cpp`：两枚枚举 `ExportSurface` / `FieldClass`、抽象类 `ExportPolicy`（两枚纯虚 / 虚口 `allows` / `present`）、四枚自由函数 `install_export_policy` / `export_policy` / `present_field` / `present_url`。落码口径：

- **四枚导出面、没有 `McpJson`**：`Log`、`Timeline`、`InspectorJson`、`ErrorDetail`。MCP 的两枚工具经 Inspector 取 JSON，若另开一面，同一份数据可能在 MCP 面被放行而在 Inspector 面被折叠，等于给「换个端口看」留后门。
- **分级由库裁定，宿主只能收窄、不能放大**：`FieldClass{Public, Sensitive, Secret}`。键名字里能认出凭据的，无论调用方声明哪一档都上调为 `Secret`（`effective_class`）——固定名 `Authorization` / `Proxy-Authorization` / `Cookie` / `Set-Cookie`，或名字含 `token` / `secret` / `password` / `api-key` / `api_key` 的头部；查询参数名在百分号解码、ASCII 小写、`-` 归一为 `_` 之后命中令牌名单（`token` / `access_token` / `refresh_token` / `id_token` / `api_key` / `key` / `secret` / `signature` / `sig` / `session` / `password` / `code`）。`access%5Ftoken` 这类编码绕过因此不成立。其余头部与非令牌查询值为 `Sensitive`；方法、主机、状态码、字节数、时刻、`exchange_id` / `request_id`、以及 `path` 为 `Public`。
- **两段式：`allows()` 先答「能不能给」，`present()` 再答「给成什么样」**：`allows(surface, key, field_class)` 只对 `Sensitive` 询问，缺省 `false`；`Secret` 恒不问（宿主无权放行），`Public` 恒不问（本就可给）。`present()` 对每个导出字段调用一次，拿到的是库**已决定愿意给出**的值：`Secret` 恒为折叠形态，`Sensitive` 未放行时为 `"***"`、放行时为原值，`Public` 为原值。宿主返回什么就是最终文本，库不再展开——但它拿不到 `Secret` 原值，故「原样返回」的调试桩也放大不了。`allows()` 与 `present()` 各自的异常都被就地捕获并回退：`Sensitive` / `Secret` 回退到折叠形态，`Public` 回退到原值；异常不穿越 net，也不中断交换。无策略时 `Public` 原样、`Sensitive` / `Secret` 折叠。
- **折叠形态按类别分化**：认证类头部保留方案与长度（如 `Bearer len=40`），`Cookie` / `Set-Cookie` 与一般 `Sensitive` 为 `"***"`，查询令牌保留 `name=***`，用户信息段 `"***"`，消息体**恒不导出**（不是折叠，是不出现）。折叠函数是库内唯一实现（`fold_secret`），呈现面与 Inspector 树共用同一份。
- **`present_url()` 接受绝对或 origin-form**：解析失败只回 `"<unparsable-url>"`，绝不回显输入；绝对形态去掉 userinfo、按上述键规则折叠查询；origin-form 只处理路径与查询。`path` 定为 `Public` 是刻意的取舍——把整条路径默认折叠会废掉 Inspector 的首要功能，而路径段里的令牌没有名字可供库侧推断；库侧能可靠覆盖的是 userinfo 与令牌查询参数，宿主若把令牌放进路径段，应在 `present(InspectorJson, "path", …)` 里收窄，`Public` 允许收窄正是为此留的。
- **两枚 helper 都按调用时刻取进程级策略**，不构成跨整份导出的事务；需要整份一致时先安装好策略再导出。策略以 `shared_ptr<const ExportPolicy>` 安装，调用期间持一枚临时强引用，故策略不会在调用中途析构；`install_export_policy(nullptr)` 清回「未设」。
- **Inspector 这一轨**覆盖 `/api/tree`（含 `?window=`）、`/api/debug/tree`、`/api/yaml`、`/api/widget/{path}` 的 GET：`props` / `values` 的字符串叶子按 `tree.<属性键>` 走 `Sensitive`，递归折叠嵌套对象 / 数组里的字符串叶子；`type`、`descriptor.name`、属性名等结构键**不参与**折叠（否则类型名会被打成 `***`，Inspector 直接失去可读性）。走法是「每个 handler 入口取一份策略快照；未安装策略时整条 walk 不执行、输出逐字节不变」。`/api/to_code` 不在此列（它把调用方自己送进来的树转成代码，是纯输入变换而非状态导出）；`/api/find` 与 `/api/debug/pick` 只回路径、类型、id、边界，不回属性值；`/api/patch` 只回状态。MCP 的 `live_tree` / `live_widget_get` 经同一端点，自动继承。
- **`Log` 与 `ErrorDetail` 是守门出口，不冒充活出口**：今天 `log_exchange_identity` 只写标识 / 方法 / 主机，错误 message 也不含 URL 或头部（建连类 detail 只有 `host:port`，属 `Public`），这两条路上没有凭据可折；本件不为了「看起来有活」去改日志格式，而是把「未来任何 detail 必须走 `present_field` 此闸」写进 `CODING_STANDARDS.md` §4.1，§15 加一条反例。判据形态是四出口同一断言集，但如实区分活出口（`Timeline` / `InspectorJson`）与守门出口。
- **脱敏归属 `aurora::net` 而非 `aurora::core`，且不经 `AURORA_ENABLE_DEBUG` 裁切**：Inspector 已依赖 net，依赖方向成立；挂进 core 会让 L0 长出「导出面」这一非 core 概念，挂进 `aurora::debug` 则违反分层方向（net 不得反向依赖到依赖 widget 的门面层）。Release 裁掉的只有总线、存储与 emit（§8.8.36），树导出保护照常。

判据：`utest_net_observability` 的四例——`redaction_folds_by_class_and_never_amplifies_secret`（无策略时三档各按缺省、`Secret` 在「全放行、原样返回」的身份策略下仍折叠、`Sensitive` 按 `(导出面 + 键)` 放行、`Public` 可由 `present` 再收窄、`present` 抛出时回退折叠且不抛出、凭据类键名在声明为 `Sensitive` 或 `Public` 时上调为 `Secret`）、`present_url_folds_userinfo_query_and_never_echoes_bad_input`（userinfo 摘除、令牌查询折成 `name=***`、非令牌查询按面放行、同一 URL 在 `Timeline` 与 `InspectorJson` 两面给出不同呈现、解析失败只回占位符且输入不出现在结果里）、`snapshot_surface_changes_presentation`（条目文本按面呈现）、`bounded_budget…` 的呈现值截断断言。Inspector 侧两例——`tree_export_folds_property_strings_only_under_a_policy`（未装策略时输出与改造前逐字节相同；装策略后 `props` / `values` 的字符串折叠而结构与类型名不动）与 `tree_export_policy_gates_each_property_key`（键传播到 `allows` / `present`、按 `(面 + 键)` 分别放行）。`Log` / `ErrorDetail` 两枚守门出口由 helper 单测与「当前日志行、错误 message 不含原值」的既有断言共同覆盖，不另称活出口。

判据非空转已两轮变异自证：把 `effective_class` 的上调摘掉（`resolved = field_class`）→ **只让** `redaction_folds_by_class_and_never_amplifies_secret` 转红（12/13），证明「凭据类键名强制 `Secret`」不是一条无人走的旁路；把树导出的 `allows` 结果压成恒假 → **只让** `tree_export_policy_gates_each_property_key` 转红（33/34），证明那条用例的放行腿真的经过策略，而不是只看折叠形态。

#### 8.8.39 Inspector 路由注册表与 network 端点

`route_request` 的 if 链改为文件内静态表，匹配逻辑抽到内部头 `src/aurora/inspector/route_match.h` 的模板 `match_route(std::span<const Entry>, std::string_view)`；新增两枚端点、MCP 22 → 24。落码口径：

- **条目五字段、handler 取成员函数指针**：`pattern` / `kind(Exact|Prefix)` / `methods` 位掩码 / `label` / handler。handler 是**指向 `InspectorServer::Impl` 成员函数的指针**而非 `std::function`——仓内 `.clang-tidy` 已记录「任何转入 `std::function` 的可调用对象一律判为不应抛出」这条系统性假告警面，不值得为一张表去招它。`RouteCall{method, path, route, body}` 把四枚事实交入 handler，`path` 仍为 `const std::string &`（`query_param` 签名如此）。
- **匹配器两趟：先全体精确项、再前缀族按登记次序**：前缀项之间**不做最长匹配**——先登记者先命中，故「更具体的前缀族排在更宽的前缀族之前」是登记次序的责任。前缀项要求整段前缀相等，`/api/widgetX` 不命中 `/api/widget/`。匹配器只要求条目暴露 `pattern` 与 `kind`，测试用合成条目即可覆盖；生产表与测试共用同一份匹配代码，不存在两套次序。
- **方法闸统一收在派发处**：先匹配路由，再判该方法是否在条目的位掩码里；不在即 `405`，`label` 由条目在登记时说出（精确项就是 pattern，前缀项**不带尾斜杠**）。通过方法闸后才进 handler，handler 里的「路径退化」检查（如 `/api/widget/` 的空余段）继续回 `400`。行为差异面只有「动词本就不被支持 **且** 路径恰好退化」这一个交集（`DELETE /api/widget/`、`/api/widget//` 一类）由 400 变 405——405 说的是「这个端点不接受这个动词」，路径形状对错改变不了动词不被支持这一更基本的事实。404 兜底仍用含查询串的原样 path；405 文案仍为 `Method not allowed for <label>`；匹配前剥 query（`/api/tree?x=1` 不再误 404）。其余状态码与响应体逐值不变。
- **`GET /api/network`**：按 `InspectorJson` 面取全量快照后再过滤、再截断——`limit` 是调用方视野的上限，不是过滤前的窗口取舍。`limit` 0 = 全部、非负整数；`host` 精确、ASCII 大小写不敏感、空串回 400；`status` 整数 0..65535，越界或非整数回 400。响应 `{available, count, dropped, truncated, entries}`，`entries` 最新在前；`limit` 只影响返回条数、不影响 `dropped` / `truncated`。先过滤再 `limit` 是有意的：按一枚罕见状态码找一条记录，若先截断再过滤，答案会随表里更新的无关流量消失。
- **`GET /api/network/request?id=<X-Request-Id>`**：缺 `id` 或空串回 400；未知 id 回 404，**不把调用方给的 id 回显进文案**（任意输入都不进响应体）；命中时回 `{available, request_id, entry, timelines}`——`entry` 是该 id 最新一条活动条目（含 path / host / status / 失败归因），`timelines` 按 `exchange_id` 升序展开全部跳。`id` 来自 `X-Request-Id` 的原文；被显式关闭或熵不可得的交换没有可寻址标识，只能从 `/api/network` 看见（§8.8.37）。
- **`connectivity` 对象是 `/api/network` 顶层的新增字段**（§8.8.41 落地）：六枚 `state` / `source` / `generation` / `stale` / `since_ms` / `last_failure`，令牌一律经 `network_state_text()` 与 `connectivity_source_text()` 换算，`last_failure` 缺席写 `null`（不是空串），`since_ms` 是距当前 `state` 起始时刻的毫秒数（同一次应答内的读数，不做跨请求比较）。**正常形状与 Release 早退形状由同一枚构造器产出**，故 `{available:false, reason}` 那一支也带这枚对象——链路态公共面按 [`BUILD_OPTIONS.md`](../../BUILD_OPTIONS.md) §1.2 不随 `AURORA_ENABLE_DEBUG` 裁切，AI 排障的第一问在 Release 构建下同样能读到。既有字段逐值不变、MCP 工具数 24 不变（两枚网络工具交回的就是同一份 Inspector 文档）。
- **Release 两枚端点都回 `{available:false, reason:"AURORA_ENABLE_DEBUG not enabled"}`**：与既有调试门面的 unavailable JSON 形状一致，状态码 200（端点存在，只是观测面在该构建下不存在）。
- **不新增 `aurora::debug` 门面函数**：两枚查询自身在 Release 已有确定形态，Inspector 直接调 `aurora::net::http` 即可；加门面只会多一条同义的 Release 分支，还要改 `debug_api.toml` 与生成器。Inspector 已依赖 net，分层方向不变。MCP 侧 `tools/servers/aurora_mcp.cpp` 有两处登记点——`tool_definitions()` 的声明表与 `execute_tool()` 的派发链，两枚新工具同改两处：`list_network_activity{limit?, host?, status?}` 与 `describe_network_request{request_id}`，22 → **24**；工具把 Inspector 的 JSON 原文交回，不另开一面。两枚工具沿用既有 `session` 形参（`"6280"` 或 `"127.0.0.1:6280"`，缺省读 `AURORA_INSPECTOR_PORT`，再缺省 6280）。

判据：`utest_route_match`（5 例：精确项整体优先于前缀项、精确不命中回落前缀、前缀按登记次序且要求整段相等、无命中回 `nullptr`、空表平静回 `nullptr`）；`utest_inspector_server`（34 例）的 `route_registry_matches_every_registered_endpoint`（全部现存端点走同一组请求 / 响应逐值对照）、`route_registry_gates_method_before_path_shape`（405 文案整段比对：前缀 label 若误带尾斜杠即转红；方法闸先于路径退化检查）、`route_registry_strips_query_before_matching`、`network_snapshot_filters_before_limit`（先过滤再截断、`limit` 不动计数器、非法参数 400、`InspectorJson` 面呈现、Release unavailable）、`network_request_expands_hops_and_validates_id`（缺 / 空 id 400、未知 id 404 且不回显、多跳按 `exchange_id` 升序、最新一跳为 `entry`）。既有脱敏与树导出用例同批复跑。`itest_mcp`（17 例）断言 `tool_definitions()` 报 24 枚、两枚新工具各一条 stdio 往返（含缺省 limit 与按 host / status 过滤），并核对两处登记点一致。

判据非空转已四轮变异自证：把匹配器的两趟拆成一趟（按登记次序单扫）→ **只让** `route_match_prefers_exact_over_prefix` 转红（4/5）；把前缀 label 改成带尾斜杠 → **只让** `route_registry_gates_method_before_path_shape` 转红（33/34）；把 `/api/widget/` 的前缀项误登记成精确项 → 该族 14 条用例转红（20/34）；把端点改成「先截断再过滤」→ **只让** `network_snapshot_filters_before_limit` 转红（33/34）。第二轮之前先把 405 断言从子串包含改成整段 JSON 错误串比对——子串判据下 `/api/widget` 仍是 `/api/widget/` 的前缀，那条文案漂移会被放过去；这次加固本身就是「判据非空转」的一部分，故连同变异结果一起记此。生产表的等价性由全量端点对照承担，不另称一条无法暴露私有表的不变量用例。

工具链面：两枚公共头 `net/observability.h` / `net/http_observability.h` 已进伞头 `include/aurora/aurora.h` 与 `tools/check/umbrella_manifest.txt`；三枚公共枚举 `HttpStage` / `ExportSurface` / `FieldClass` 登记 `tools/include/known_enums.h` 并在 `itest_known_enums` 的编译期锚点里各加一行，`aurora_api.json` 的 `enums` 段随之 +3；`NetEventSink` / `ExportPolicy` 是抽象类、`StageMark` / `HttpRequestTimeline` / `HttpActivityEntry` / `ActivityOptions` / `ActivitySnapshot` 是结构体，都不进 `known_enums.h`。**无新增错误码**（全表仍 146 枚，复用 `net-cancelled` 与既有归因码；端点侧 400 / 404 / 405 是 HTTP 状态而非库错误码），`debug_api.toml` 与生成器不动。契约与裁决见网络栈提案 §16 追加条；本件两枚头已由伞头门禁与 API 预算门禁覆盖。

> 本节续见：[088-net-observe-3.md](088-net-observe-3.md)
