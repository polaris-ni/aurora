# CHG-128 分段线性渐变的内区按 SIMD 宽度批量落笔

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-128 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/painter_simd.{h,inl}`（新增 lanes 写入内核与宽度查询）、`src/aurora/render/painter.cpp`（`draw_linear_gradient` 分段内区批量）、`tests/unit/utest_painter.cpp`（alpha 口径对照用例现同时覆盖批量 / 标量）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

分段线性渐变的内区（全覆写、`t` 单调、同一色标段）此前逐像素完成插值、截断与 4 字节落笔。整屏渐变 + 胶囊裁剪在 1920×1080 仍需 7.66 ms，是当前场景表的最大单项。

不能直接复用既有扫描线内核 `gradient_linear_fill`：它按 `t = ((x−sx)·dx + py)·inv_len_sq` 直接求值，而分段路径按 `t = t + t_step` 逐步递推，两者尾数可差 1 ulp（实测整幅差 2–4 像素），换用会破坏逐位不变。

## 变更内容

1. 新增 `gradient_linear_lanes4_sse2` / `gradient_linear_lanes8_avx2`：颜色口径与对应扫描线内核逐字相同，但 `t` 由调用方以数组给出；只做钳位、插值、截断与打包。
2. 新增分发入口 `gradient_linear_lanes_fill`（AVX2 → 8 宽、SSE2 → 4 宽、否则标量）与 `gradient_linear_lanes_width()`。
3. `draw_linear_gradient` 分段内区：在「源不透明 + 全局透明度 1」口径下，按同一递推生成一组 `t`，整组仍在 `(0,1)` 且不越出本段时一次写完；否则回落原单像素写入。
4. 逐像素递推、钳位、段推进与回退分支均未改动。

## 验收判据

1. 逐位一致：`utest_painter.linear_gradient_unit_alpha_matches_quantized_path` 以 `set_alpha(1.0)`（批量）对
   `set_alpha(0.999999)`（标量）逐字节比对，覆盖分段 / 回退 / 圆角裁剪；既有 golden 全部不变。
2. 性能：同机同构建交错 A/B，`linear_gradient_pill_clip` 应下降，其余场景不退化。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：分段路径补「按 SIMD 宽度成组、递推不得换成闭式」。
- `codespec/ARCHITECTURE.md` §10.5：补「批量化只能搬运算术、不能替换算术」。

## 实施记录

已归档。落地内容与实测：

- 新增两个 lanes 内核与分发入口；分段内区在满足口径时按 8（AVX2）/ 4（SSE2）像素成组写入。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，运行时分发命中 AVX2）：

| 场景 | 1280x720@1.0 | 1920x1080@1.0 | 2560x1440@1.0 |
|:---|:---|:---|:---|
| `linear_gradient_pill_clip` | 3.45 → 1.90 ms | 7.55 → 4.21 ms | 13.47 → 7.25 ms |

- 对照在噪声内：`radial_gradient_pill_clip` 1.82 → 1.76 ms、`radial_gradient_multistop` 1.88–1.90 → 1.91–1.96 ms、
  `linear_gradient_full` 1.29–1.31 → 1.25–1.33 ms、`tree_full_redraw` 0.92–0.97 → 0.89–0.96 ms、`fill_alpha_full` /
  `text_cjk_12lines` 无方向性变化。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；改动 TU
  与用例 clang-tidy 0 告警；`aurora_api.json` 无差异。
