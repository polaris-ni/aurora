# CHG-112 多色标径向渐变分段复用扫描线内核

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-112 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`GradientSpan` 增加段定位、`draw_radial_gradient` 行内全覆写区的按段 span 复用）与 `tests/unit/utest_painter.cpp`（新增逐字节一致性用例）。**公共 API 与 `aurora_api.json` 无差异** |

## 动机

`draw_radial_gradient` 的多色标行内全覆写区逐像素执行 `sqrt`、色标段推进、插值除法与颜色装配，1920×1080 单帧实测约 22.79 ms（11 ns/px）；同尺寸双色标已走扫描线 SIMD 内核，仅 4.10 ms（2 ns/px）。同一几何下，多色标的额外成本全部落在逐像素的段推进与插值上，而这段计算正是既有内核 `detail::gradient_radial_fill` 的逐位等价覆盖范围。

## 变更内容

1. `GradientSpan` 增加 `locate(float t)`：仅在 `0 < t < 1` 时执行与 `sample` 完全相同的段推进（升/降两向），返回推进后的段号，不产生颜色。

2. `draw_radial_gradient` 的行内全覆写区改为按半行（圆心左右）逐像素计算 `t` 并推进段号；当守卫
   - `radial_segmented` 成立；
   - `global_alpha_ == 1.0`；
   - 无圆角裁剪（`grad_rounded_count == 0`，全覆写区等于行区间）；
   - 全部规范化色标 `a == 255`；

   成立时，把同一段号且 `t` 严格在 `(0,1)` 内的连续 run 交给 `gradient_radial_fill`，由该入口按运行时档位分发 AVX2 / SSE2 / 标量。`t <= 0` 与 `t >= 1` 的像素保持逐像素采样（`GradientSpan::sample` 的 `front()` / `back()` 早退语义与段号不推进），不进入内核。

3. 守卫不成立或 run 为一像素时维持原逐像素路径，写入口径（`write_opaque_pixel`）不变。

4. 逐位等价依据：内核的 `t`、`frac`、通道插值与向零截断＋钳位序列与 `GradientSpan::sample` 逐字相同；守卫下 `quantize_global_alpha` 恒等，直写 RGB+A=255。

## 验收判据

1. 像素一致性：既有 `radial_gradient_segmented_matches_per_pixel_reference`（独立逐像素参考）保持 0 差异；新增用例在同一场景下比较 `set_alpha(1.0)`（span 批处理）与 `set_alpha(0.999999)`（逐像素回退，量化仍为 255）两张画布逐字节相同。
2. SIMD 逐位：内核已在 `utest_simd_parity` 中覆盖标量 / SSE2 / AVX2 逐字节一致，本次不改内核。
3. 门禁：`ctest --preset ninja-test` 全绿（含全部 `check_*`）、`format-check`、`lint`；`aurora_api.json` 无差异。
4. 性能：同机同构建、同进程 A/B（`set_alpha(1.0)` 对比 `set_alpha(0.999999)`，两者工作量与输出一致）记录改动前后单帧耗时；`perf_gates.json` 阈值不收紧。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「多色标径向在守卫成立时按段复用扫描线内核，`t` 饱和像素仍逐像素」。
- `codespec/ARCHITECTURE.md` §10.5：补同一条约束（热路径按段复用与饱和端点的处理边界）。

## 实施记录

已归档。落地内容与实测：

- `GradientSpan` 增加 `locate(float t)`（与 `sample` 同推进条件）；`draw_radial_gradient` 的行内全覆写区改由 `fill_half` 按半行逐像素定段，守卫成立时把同段且 `t ∈ (0,1)` 的连续 run 交给 `gradient_radial_fill`，`t <= 0` / `t >= 1` 仍逐像素采样。
- 门禁：`ctest --preset ninja-test` 488/488 通过（含 `utest_painter` 既有独立逐像素基准与新增 `radial_gradient_span_batch_matches_per_pixel_fallback`）；`format-check` 0 差异；`painter.cpp` / `utest_painter.cpp` 的 clang-tidy 0 告警；`aurora_api.json` 无差异。
- 实测（库外探针，同进程 A/B，1920×1080 五色标、圆心非整数）：span 批处理 7.96–8.61 ms（3.84–4.15 ns/px），逐像素回退 15.89–16.41 ms（7.66–7.91 ns/px），约 1.85–2.04 倍；两次的像素缓冲逐字节相同。
- 未采纳：为省掉 run 扫描的第二次 `sqrt` 而新增「传入预计算 `t`」的内核——需扩内核接口与三套实现，收益待测，本轮不引入。
