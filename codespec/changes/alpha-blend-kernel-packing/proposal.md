# CHG-120 线性 alpha 混合内核整组载入 / 装配，去掉逐字节取放与栈往返

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-120 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/painter_simd.inl`（`blend_linear_region_sse2/avx2` 的载入与装配）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

`fill_alpha_full`（整屏半透明 `fill_rect`）在 1920×1080 @ scale 1.0 为 2.95 ms（约 1.4 ns/像素），是当前榜首。该路径走 `blend_linear_region`：混合公式只是 `out = dst·(1−a) + src·a` 的逐通道浮点运算，但 SSE2 / AVX2 内核的实现方式是「逐通道逐像素标量读字节 → `setr` 拼向量 → 栈上落 `int[4]/int[8]` → 逐字节散写 → 再逐个写 alpha」：每组 4 / 8 像素要做 12 / 24 次标量字节读、12 / 24 次标量字节写、两次栈往返，向量计算只占很小一部分。

## 变更内容

1. AVX2（8 像素）：一次 32 字节载入 8 个 RGBA8 像素，用移位 + 掩码按 32 位通道提取 `R/G/B`（即 8 路整型），随后沿用原样浮点表达式、`cvtt` 与 `[0,255]` 夹取，最后按 `R | G<<8 | B<<16 | 0xFF000000` 整组装配并一次 32 字节存储。
2. SSE2（4 像素）：同样改为 16 字节整组载入 / 存储与移位取通道。
3. 数值口径完全不变：同一浮点表达式、`cvtt` 向零截断、`[0,255]` 夹取、第 4 字节恒 255；标量黄金参考与不足一组的尾部回落不动。

## 验收判据

1. 逐位一致：`utest_simd_parity` 的标量 ↔ SSE2 ↔ AVX2 逐字节比对全绿（线性混合在内）；golden 场景全绿。
2. 性能：同机同构建重跑 `bench_render`，`fill_alpha_full` 应有可测下降；`perf_gates.json` 不收紧。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：线性混合补「整组载入 / 装配」。
- `codespec/ARCHITECTURE.md` §10.5：把既有「SIMD 装配不得逐通道回栈散写」一条扩到**载入**侧（幂等读取同样不得逐字节）。

## 实施记录

已归档。落地内容与实测：

- SSE2（4 像素 / 16 字节）与 AVX2（8 像素 / 32 字节）改为整组 `loadu`，用两次常量移位 + 掩码取出 `R/G/B` 三路整型，混合与夹取沿用原表达式，结果按 `R | G<<8 | B<<16 | 0xFF000000` 一次 `storeu`；逐字节读、`setr`、栈往返与 alpha 散写全部删除。
- 同机 `bench_render`（Release，MinGW GCC）改前 → 改后：`fill_alpha_full` 1280×720@1.0 1.34 → 0.38 ms、1920×1080@1.0 2.95 → 1.51 ms、1920×1080@2.0（3840×2160）11.83 → 5.76 ms、2560×1440@2.0（5120×2880）20.98 → 11.67 ms。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（`utest_simd_parity` 六组三元组逐字节一致、golden 全绿）；`format-check` 0 差异；`src/aurora/render/painter.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
- 说明：`fill_rect` 的半透明整块填充走线性空间混合（`blend_linear_region`），不是 sRGB 混合；本次只改该内核的载入 / 装配，混合口径不变。
