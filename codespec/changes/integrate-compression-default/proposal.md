# CHG-160 压缩能力恒编入：删除 AURORA_ENABLE_COMPRESSION 编译开关

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-160 |
| 提出日期 | 2026-12-05 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | cmake/AuroraCompression.cmake、cmake/AuroraTestRunner.cmake、cmake/AuroraToolGenerators.cmake（删除开关声明、条件编译与测试宏注入；wuffs OBJECT 库恒创建）；src/aurora/core/compression.cpp 删除全部宏守卫并恒注册内置三族；src/aurora/net/detail/http_encoding.{h,cpp}、include/aurora/net/http_client.h 与 include/aurora/core/compression.h 文案同步；tests/unit 下 compression / http_encoding / http_client / http_stream / document_output 五份用例删除能力缺席腿与 SKIP 分支；.github/workflows/ci.yml、e2e-probe.yml 移除开关与 compression-off 矩阵腿；codespec/errors.toml 去掉构建缺席成因并重建生成物；codespec 文档与 CHANGELOG.md 同步 |

## 动机

1. **能力是 HTTP 语义完整性件**：gzip / zlib / deflate 解码器缺席会让 HTTP 发起侧连 `Accept-Encoding` 都不敢宣告，透明解压与流式解压同时退化。此前保留开关的理由是「允许裁剪内置实现」，但关闭形态没有任何仓内消费者，CI 仅为它单开一条矩阵腿。
2. **开关只门控注册、不减少接口**：抽象、注册表与自由函数恒编入，关闭时仅内置三槽缺席，应用仍须自注册才能恢复 HTTP 能力。对绝大多数构建，开关只制造「看似可选、实则需要补位」的配置分叉。
3. **默认已是 ON**：自动推导体系下该开关默认开且无平台依赖，实际构建几乎不显式关闭；把它收敛为恒编入可以删掉一条 CI 矩阵腿、一批同名 SKIP 与两套文案分岔。
4. **前序决策已被取代**：编译开关清理时曾以「HTTP 语义完整性 + 可裁剪」为由保留本开关；本批按「默认集成、需要替换时走注册表覆盖」重新裁决，替换能力不受影响。

## 变更内容

1. **删除 option 与 PRIVATE 宏**：`cmake/AuroraCompression.cmake` 删除 `aurora_option(AURORA_ENABLE_COMPRESSION ...)` 与 `aurora_define_feature`；`cmake/AuroraTestRunner.cmake` 删除向测试目标同步注入的宏定义；`cmake/AuroraToolGenerators.cmake` 删除 `-DAURORA_ENABLE_COMPRESSION=OFF`。
2. **wuffs OBJECT 库恒创建**：`aurora_wuffs` 不再取「PNG ∨ COMPRESSION」并集条件，恒创建并链入 `aurora`；`third_party` 搜索路径恒注入。PNG 开关两侧的共享产物关系不变。
3. **源码去守卫**：`src/aurora/core/compression.cpp` 删除 wuffs 声明包含、Wuffs 编解码器族与注册表构造中的 `#ifdef AURORA_ENABLE_COMPRESSION`，`instance()` 恒注册 gzip / zlib / deflate 三槽；`unavailable_detail` 恒只点名格式 ID，不再追加构建缺席成因。
4. **文案同步**：`include/aurora/core/compression.h`、`include/aurora/net/http_client.h`、`src/aurora/net/detail/http_encoding.{h,cpp}` 的注释与建链即拒文案改为「内置解码器随库恒编入，应用可覆盖或替换」，删除 `AURORA_ENABLE_COMPRESSION=OFF` 字样。
5. **测试收敛**：五份单测删除能力缺席腿（`#else` + `AURORA_TEST_SKIP`）与两条只在缺席腿成立的用例（建链即拒、自注册恢复能力）；解码相关用例改为无条件实跑。用例名 `builtin_slots_track_the_capability_macro` 改为 `builtin_slots_are_always_registered`，`build_advertises_and_decodes_only_when_compression_is_compiled_in` 改为 `build_advertises_and_decodes_the_supported_codings`，`build_honours_the_compression_capability_leg` 改为 `build_serves_all_three_compression_slots`。
6. **CI 收敛**：移除 `AURORA_ENABLE_COMPRESSION=ON` 的显式旗标与 `compression-off` 矩阵腿；e2e 探针同步去除开关。
7. **错误目录**：`codespec/errors.toml` 的 `compression-unavailable` / `http-content-encoding-unsupported` hint 删除构建开关成因；重建 `error_codes.gen.h`、`ERROR_CATALOG.md` 与 `aurora_api.json`。

## 验收判据

1. **能力恒在**：默认构建与工具链原生子工程均编译 `compression.cpp` 的内置实现；`compression_available()` 恒真，`decompress` 对三族金样逐字节正确。
2. **注册表语义零变化**：覆盖、注销回落内置、方向独立、未知格式点名、流式与一次性对拍、炸弹护栏用例全绿；`utest_core_compression` 不再出现 `AURORA_TEST_SKIP`。
3. **HTTP 零语义变化**：`utest_net_http_encoding` / `utest_net_http_client` / `utest_net_http_stream` 的解码、解压上限、拒绝姿态用例全绿；建链即拒文案不再含构建开关字样。
4. **无残留**：仓库（`third_party/` 与历史 CHANGELOG / 变更提案除外）不再出现 `AURORA_ENABLE_COMPRESSION`；CI 无 compression 开关与矩阵腿。
5. **门禁**：相关单测、`check_api_schema_sync`（先重建 `aurora_api.json`）、`check_naming_conventions`、`check_doc_comments`、`check_codespec_xref`、`check_code_doc_sync`、`format-check` 全绿。

## 回写落点

- `codespec/BUILD_OPTIONS.md`（cmake 模块表、feature 表、特性开关行与 `-D` 清单删去本开关，改注「压缩能力恒编入」）
- `codespec/specification/01-core.md` §12（内置实现恒在、注册表恒注册、不可用 detail 去构建成因、回归用例名册）
- `codespec/specification/06-app-platform.md` §8.8.20 / §8.8.21 / §8.8.25 / §8.8.28 / §8.8.30（宣告条件、用例名册与回归口径去掉能力缺席腿与旧开关文案）
- `codespec/ARCHITECTURE.md`（http_client.h 括注改「内置解码器随库恒编入」；能力开关清单删去压缩）
- `codespec/errors.toml`（两枚 hint 去构建开关成因，连带重建生成物）
- CHANGELOG.md（Breaking + Migration 条目；该文档不在 codespec 树内）

## 验收记录

- 状态流转：已提议 → 实施中 → 已归档（2026-12-05）。
- 全仓检索：`AURORA_ENABLE_COMPRESSION` 在 `include/` / `src/` / `tests/` / `tools/` / `cmake/` / `.github/` 与生成物中零命中；仅历史 CHANGELOG 条目与既往变更提案保留字面名。
- 构建与生成物：`cmake --preset ninja` configure 成功，开关表不再列出本开关；`--target aurora_api_json` 重建 `aurora_api.json` / `error_codes.gen.h` / `ERROR_CATALOG.md`，`check_api_schema_sync` 绿。
- 测试：`utest_core_compression` / `utest_document_output` / `utest_net_http_client` / `utest_net_http_encoding` / `utest_net_http_stream` 5/5 通过。
- 门禁：`check_arch_module_map` / `check_api_schema_sync` / `check_codespec_xref` / `check_code_doc_sync` / `check_naming_conventions` / `check_platform_macros` / `check_api_budget` / `check_doc_comments` / `registry_integrity` 9/9 通过；`format-check` 1396/1396 合规。
- 增量 tidy：改动 TU 7/7 分析完成，unique findings 0 / blocking 0。
- 未执行：Windows / macOS / wasm 远端 CI 腿与全量 ctest（由推送后的 CI 矩阵覆盖；本批删除的是测试分腿与开关，不新增跨模块行为）。
