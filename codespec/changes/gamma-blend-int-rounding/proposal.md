# CHG-111 标量 gamma 混合改用整数取整

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-111 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/gamma_lut.h`（`linear_to_srgb` 的取整实现）、`tests/unit/utest_gamma_lut.cpp`（新增等价性用例）。公共 API 结构与 `aurora_api.json` 无差异（`detail/` 头不进 schema） |

## 动机

同机实测（Release `-O3`，库外探针，源 1280×720@2 的半透明离屏子树）：

| 场景 | 实测 |
|:---|:---|
| 不透明源旋转 15° 合成 | 12.8 ms（3.6 ns/目标像素） |
| **半透明源旋转 15° 合成** | **77.3 ms（约 6 倍）** |
| `blend_srgb_over_region` n=1 | 11.2 ns/次（≈ 35 周期） |
| 同上 n=8 | 9.1 ns/像素 |
| 同上 n=1（去掉 `lroundf` 的等价实现） | 8.3 ns/次 |
| 同上 n≥8（去掉 `lroundf` 的等价实现） | 3.1–3.6 ns/像素 |

差异全部落在单像素 gamma 混合的取整上：标量参考 `linear_to_srgb` 用 `std::lroundf`，GCC 在 `-O3` 下
不内联它（对象文件里 `lroundf` 是外部未定义符号），每个通道一次 libm 调用，单像素三次。SIMD 双实现
（SSE2 / AVX2）本就采用 `v * 4095 + 0.5` 再 `cvtt` 截断 + 夹取，且由 `utest_simd_parity` 证明与标量
逐位一致——标量路径的 `lroundf` 因此是**唯一的一处 libm 调用**，也是它比 SIMD 慢一个数量级的原因。

半透明合成每像素要调一次单像素混合（源像素按映射散取，无法凑成同一源色的 4/8 连写），故该调用频次
与像素数一比一；所有半透明矩形填充 / 圆角填充 / 线条 / 文本降级路径也走同一函数。

## 变更内容

1. `linear_to_srgb` 的取整改写为 `static_cast<int>(v * 4095.0F + 0.5F)`，随后沿用既有 `clamp` 到
   `[0, AURORA_LINEAR_TO_SRGB_SIZE - 1]`。与 SIMD 双实现已有的整数取整形式对齐。
2. 逐位一致的论证：`x = v * 4095` 在 `[0, 4095]` 内时 `x + 0.5` 在 float 中精确可表示（`0.5` 是该量级
   `ulp` 的整数倍），向零截断即 `floor(x + 0.5)`，与 `lroundf` 的「四舍五入、远离零」在非负域相等；
   `x < 0` 或 `x > 4095` 时两式的结果都落在 `clamp` 的同一端（0 / 4095），差异被夹取吸收。对全部
   `alpha × dst × src`（256³ ≈ 1678 万）组合穷举比对，差异像素为 0。
3. 其余不动：LUT 内容与填充时机、`srgb_to_linear`、SIMD 双实现、`quantize_global_alpha` 一律保持原样。

## 验收判据

1. 逐位一致：全部 golden / `utest_gamma_lut` / `utest_simd_parity` / `utest_painter` / `utest_offscreen` 通过；
   新增对 `linear_to_srgb` 与 `lroundf` 参考实现的穷举（或密集网格）比对用例。
2. 性能：同机同构建，记录 `blend_srgb_over_region` 的 n=1 / n=8 / n=64 与半透明整屏填充的改动前后数字；
   只接受实测改善。
3. 门禁：`aurora_api.json` 无差异；`ctest --preset ninja-test` 全绿；`format-check` 与改动文件 `lint` 通过。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：在混合与取整口径处补一句「标量与 SIMD 共用
  `+0.5` 截断的整数取整，标量侧不得回退 libm 取整」。
- `codespec/ARCHITECTURE.md` §10.5「SIMD 双实现确定性」条：补充「标量黄金的取整也必须是整数形式，
  libm 取整会同时拖慢所有 1 像素混合，且与 SIMD 形式分叉」。

## 实施记录

- 改动：`linear_to_srgb` 取整改为 `static_cast<int>(v * 4095.0F + 0.5F)` 后沿用原 `clamp`；新增
  `utest_gamma_lut.linear_to_srgb_matches_lroundf_reference`（参考实现保留 `std::lroundf`，采样覆盖
  `[-0.25, 1.25]`）。`quantize_global_alpha` 未改：`std::lround`（double）在优化构建下可内联，
  对象文件里只有 `lroundf` 是外部符号。
- 实测（同机 Release `-O3`，库外探针，改动前后同源同数据）：

| 场景 | 改动前 | 改动后 |
|:---|:---|:---|
| `blend_srgb_over_region` n=1 | 11.2 ns/次 | 8.3 ns/次 |
| 同上 n=8 | 9.1 ns/像素 | 4.3 ns/像素 |
| 同上 n=64 | 9.0 ns/像素 | 3.0 ns/像素 |
| 半透明源旋转 15° 合成 | 77.3 ms | 64.0 ms |

- `bench_render` 的文本 / 阴影 / 半透明合成场景同向下降，但本轮本机跑间噪声达 ±20–40%（不参与判据的场景亦如此），
  故只以库外探针的同进程对照数字为准。
- 门禁：`ctest --preset ninja-test` 全绿；`format-check` 0 差异；改动文件 `lint` 通过；`aurora_api.json` 无差异。

