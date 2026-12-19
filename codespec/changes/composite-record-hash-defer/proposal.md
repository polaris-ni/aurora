# CHG-116 离屏合成录制态不再对临时图像预计算内容摘要

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-116 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/display_list.h`（`DisplayList::add_image(Image &&)` 去掉 `content_hash()` 预热）、`codespec/specification/03-layout-render.md`（§8.1 图像入池段、§8.7 DrawImage 行与摘要契约段）、`codespec/ARCHITECTURE.md`（§10.5）。公共 API 签名与 `aurora_api.json` 无差异 |

## 动机

`bench_render` 中 `composite_record_move` / `composite_record_copy` 长期占据原语耗时榜首（1920×1080 @ scale 1.0 为 9.70 / 11.23 ms，@ scale 2.0 为 38.07 / 43.33 ms）。隔离探针（`probe_hash`，同进程，Release `-O3`，1920×1080 全屏源）拆开这段成本：

| 子项 | 实测 |
|:---|:---|
| `Image::content_hash()` 全量扫描（每次摘要失效重算） | 7.28 ms（0.88 ns/字节） |
| 源像素整块拷贝 | 1.25 ms |
| 离屏源分配 + 整帧填充 | 2.01 ms |
| `record` + `composite(Painter&&, ...)` 合计 | 9.08 ms |
| `record` + `composite(const Painter&, ...)` 合计 | 10.31 ms |

即移动版约 80%、常量版约 70% 的耗时是 FNV-1a 逐字节摘要扫描。该摘要的唯一消费方是 GPU 纹理缓存（`wgpu_rhi` / `gpu_gl_rhi` 上传时按摘要寻址）；纯软件栅格路径不读摘要。而 `add_image(Image &&)` 的入池对象是「本次调用新建、调用后即弃」的临时离屏缓冲（`Widget::apply_transform` 的 `composite(std::move(sub), abs)` 每帧重建），预计算摘要不可能被后续拷贝摊薄——它只是把 GPU 上传时本就要算的那一次摘要提前到软件路径上无条件执行。

## 变更内容

1. `DisplayList::add_image(Image &&)` 不再调用 `content_hash()`，只把像素缓冲移动入池；摘要留待消费方（GPU 上传）首次取用时惰性求值。
2. `DisplayList::add_image(const Image &)` 保留预热：该重载的源对象常跨帧复用（如 `paint_cache_`），预热后逐帧池拷贝携带有效缓存，仍是必要的摊销手段。
3. 语义不变：入池对象、下标分配、像素内容、回放路径完全一致；摘要值不变（仍是同一 FNV-1a 64 位），只是求值时机从「录制」推迟到「上传」。GPU 构建的每帧总成本不增加——离屏缓冲每帧内容都变，摘要每帧反正要算一次，只是不再在软件路径上白算。
4. 像素路径零改动，不涉及采样、混合或裁剪口径。

## 验收判据

1. 逐位一致：不触碰任何像素写入路径；既有 golden 与 `utest_offscreen` / `utest_painter` 全绿即为证。
2. 语义等价：`utest_display_list` 的 `add_image_move_preserves_pixels` 仍绿；GPU 侧 `utest_gpu_gl_rhi` / `utest_wgpu_rhi` 仍绿（摘要由上传路径惰性求值，值不变）。
3. 性能：同机同构建重跑 `bench_render`，`composite_record_move` / `composite_record_copy` 应有量级下降；`perf_gates.json` 不收紧。
4. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动文件 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：图像入池段补「移动版不预计算摘要，留待上传惰性求值」。
- `codespec/specification/03-layout-render.md` §8.7：DrawImage 行与 `Image::content_hash()` 契约段补同一纪律。
- `codespec/ARCHITECTURE.md` §10.5：补「仅为 GPU 纹理缓存服务的摘要不得在软件路径上无条件预计算」一条。

## 实施记录

已归档。落地内容与实测：

- `DisplayList::add_image(Image &&)` 删除 `content_hash()` 预热，只 `push_back(std::move(img))`；`add_image(const Image &)` 保持预热不变。头文件注释与 `specification/03-layout-render.md` §8.1 / §8.7、`ARCHITECTURE.md` §10.5 同批更新。
- 同机 `bench_render`（Release，MinGW GCC，单进程）改前 → 改后：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 1920x1080@2.0 | 2560x1440@2.0 |
|:---|:---|:---|:---|:---|
| `composite_record_move` | 4.240 → 0.824 ms | 9.703 → 2.018 ms | 38.068 → 8.603 ms | 65.898 → 18.571 ms |
| `composite_record_copy` | 4.682 → 1.379 ms | 11.229 → 3.359 ms | 43.330 → 14.528 ms | 77.693 → 28.498 ms |

- 剩余耗时即场景自身的源缓冲分配（值初始化）+ 整帧填充（1920×1080 约 2.0 ms），以及常量版额外的一次整帧快照拷贝（约 1.3 ms）；不再随摘要扫描增长。`composite_rot_scale`（真实合成回放）不受影响，读数在噪声内。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含全部 `check_*` 与 golden）；`format-check` 0 差异；`src/aurora/render/display_list.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
- 语义：摘要仍在首次被 GPU 后端取用时求值，值不变；`utest_gpu_gl_rhi` / `utest_wgpu_rhi` 的纹理寻址与失效用例全绿。
