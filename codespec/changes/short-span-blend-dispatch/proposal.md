# CHG-141 短段混合绕开 SIMD 内核

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-141 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/painter_simd.h`（`blend_srgb_over_region` / `blend_linear_region` 分发的短段阈值）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-140（圆角填充的直边段行区间预计算与跨行复用） |

## 动机

两个混合分发入口原先无条件下发 SIMD 内核，而内核的循环是 `i + W <= n`，不足一组的尾部原样交给标量黄金。于是 `n = 1`（AA 边缘带 / 圆角覆盖带的逐像素写入、`set_pixel` 的每次混合）也要付一次内核的向量常量装配（AVX2 约十余条 `_mm256_set1_*`），装配开销与真正的混合相当。

## 变更内容

1. `blend_srgb_over_region`：AVX2 档 `n ≥ 8` 才进内核，否则落到 SSE2 档判断；SSE2 档 `n ≥ 4` 才进内核，否则走标量黄金。
2. `blend_linear_region`：同样按档位设阈值。
3. 输出不变：标量黄金与内核尾部是同一实现，短段原本就落到标量。

## 验收判据

1. 逐位一致：全部 golden 不变；`utest_painter`、`utest_simd_parity` 全绿。
2. 性能：同机同构建交错 A/B，逐像素带主导的场景（`stroke_wide_slanted`）下降；大段混合不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「短段混合必须绕开 SIMD 内核」。
- `codespec/ARCHITECTURE.md` §10.5：新增同主题约束与实测。

## 实施记录

已归档。落地内容与实测：

- 两处分发加短段阈值（AVX2 8 / SSE2 4）。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，`simd_level=2`）：

| 场景 | 1280×720@1.0 | 1920×1080@1.0 | 1920×1080@1.5 | 1920×1080@2.0 |
|:---|:---|:---|:---|:---|
| `stroke_wide_slanted` | 0.193 → 0.178 ms | 0.296 → 0.280 ms | 0.472 → 0.423 ms | 0.676 → 0.617 ms |

- 降幅 -5%～-10%；大段混合（`fill_alpha_full`）与 `tree_full_redraw` 在噪声内（其过渡带像素占比小）。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；
  改动 TU clang-tidy 0 告警；`aurora_api.json` 无差异。
