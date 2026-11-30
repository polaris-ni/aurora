# CHG-133 渐变扫描线内核以重叠整组补齐尾段

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-133 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/painter_simd.inl`（四个扫描线内核的尾段）、`include/aurora/render/detail/painter_simd.h`（四个分发器的补尾调用）、`tests/unit/utest_simd_parity.cpp`（返回计数断言）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-125（分段线性渐变按 SIMD 宽度批量落笔）、CHG-129（多色标径向 run 终点解析估计） |

## 动机

线性 / 径向渐变的 SIMD 扫描线内核此前只填充「向量宽度整数倍」的像素，余数（0～7 个）交由调用方逐像素标量补。两色标整屏渐变每行只有一次调用、余数代价被行长摊薄；但多色标径向每行被段边界切成多个 run，每个 run 都要付一次 4～7 像素的标量尾——每像素一次 `sqrt`、一次除法与三通道量化，开销随 run 数而非像素数增长。探针显示单次全行内核调用 1.42 ms，而通用分段循环即使每半边也只有一个 run 仍约 1.88 ms，差额主要来自逐 run 的标量尾与内核分发。

## 变更内容

1. 扫描线内核每组像素只依赖本组首列 x（`x = x0 + i`），故对同一起点重复执行会写出逐字节相同的结果。尾段改由「起点前移（宽度−余数）的整组」重写同值补齐，内核恒返回 n。
2. 改写同时覆盖 SSE2 / AVX2 的线性与径向四个内核（`gradient_linear_scanline_sse2/avx2`、`gradient_radial_scanline_sse2/avx2`）：循环体抽象为带 target 属性的 `step4` / `step8` lambda，主循环按整数倍推进，`n >= W` 时以 `step(n - W)` 补尾。
3. 不足一组（`n < W`）时仍在内核内部回落标量黄金，不产生重叠越界。
4. 四个 `gradient_*_fill` 分发器的标量补尾调用加 `if (d < n)` 守卫（内核已恒填满整行）。

## 验收判据

1. 逐位一致：`utest_simd_parity` 的「标量 ↔ SSE2 ↔ AVX2」三元组全部逐字节相同；返回计数断言改为恒等于 n。
2. 性能：同机同构建交错 A/B，多色标径向与圆角裁剪径向下降，其余场景在噪声内。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「扫描线内核自填整行，尾段以重叠整组重写同值」。
- `codespec/ARCHITECTURE.md` §10.5：新增「扫描线渐变内核尾段须以重叠整组补齐」约束与实测。

## 实施记录

已归档。落地内容与实测：

- 四个内核尾段改为重叠整组补尾、恒返回 n；分发器标量补尾加 `if (d < n)` 守卫。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，`simd_level=2`）：

| 场景 | 1280×720@1.0 | 1920×1080@1.0 | 2560×1440@1.0 |
|:---|:---|:---|:---|
| `radial_gradient_multistop` | 0.83 → 0.68 ms | 1.71 → 1.46 ms | 2.89 → 2.58 ms |
| `radial_gradient_pill_clip` | 0.90 → 0.72 ms | 1.84 → 1.52 ms | 2.93 → 2.58 ms |
| `radial_gradient_full` | — | 1.42 → 1.38 ms | — |
| `linear_gradient_full`（对照） | 噪声内 | 噪声内 | 噪声内 |
| `linear_gradient_pill_clip`（对照） | 噪声内 | 噪声内 | 噪声内 |
| `fill_opaque_full`（对照） | 噪声内 | 噪声内 | 噪声内 |

- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；
  改动 TU clang-tidy 0 告警；`aurora_api.json` 无差异。
