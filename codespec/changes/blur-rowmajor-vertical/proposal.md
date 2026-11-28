# CHG-114 box blur 垂直遍改为行主序整行累加器

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-114 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/painter_simd.inl`（新增行主序垂直内核 `blur_vertical_rowmajor_sse2`，`blur_region_sse2/avx2` 的第二遍改调用它）、`tests/unit/utest_simd_parity.cpp`（补一组较宽区域以覆盖整行分块的多块 + 尾块）。**公共 API 与 `aurora_api.json` 无差异** |

## 动机

分离式两遍 box blur 的第二遍（垂直）当前以列优先遍历：外层 x、内层沿 y 走，tmp 与帧缓冲都按「行步长」跨行访问。区域越大，列优先的步长访问越频繁命中缓存行失效——隔离探针实测垂直遍耗时随区域膨胀：1920×1080 达 4.15–4.40 ns/px，600×400 / 320×200 约 2.0–2.3 ns/px，而 1920×1080 的整块模糊因此比小区块更慢（上一轮遗留的、唯一与尺寸相关的性能缺口）。

## 现状

`blur_region_sse2/avx2` 第二遍对每个 x 调 `box_blur_line_*`，线内步长 = 行步长（tmp 行宽 `rw*4` / 帧缓冲行宽 `full_width*4`），即一次只推进一列、跨行跳跃。逐像素除法已是精确魔数乘移（CHG-113）。

## 变更内容

1. 新增 `blur_vertical_rowmajor_sse2`：维护一行 int32 累加器 `acc[rw*4]`。
   - 种子：`acc = Σ_{k=-r..r} tmp[clamp(k,0,rh-1)]`，整行逐元素向量累加（一次，O(r) 行）。
   - 滑动：`y>0` 时 `acc += tmp[clamp(y+r)] − tmp[clamp(y-1-r)]`，逐元素、跨 x 完全并行（无前缀和）。
   - 输出：逐行按 16 通道（4 像素）做魔数除法 + `packus` 装配为整行字节；不足 16 的尾部按 4 通道处理。
   - 按行序读写 tmp 与帧缓冲，消除列步长的缓存抖动。
2. `blur_region_sse2/avx2` 的第二遍改为单次调用行主序内核（AVX2 侧亦复用该 SSE4.1 内核：该遍历受内存带宽约束，16 通道除法已接近带宽上限，横向遍历仍走 AVX2 水平遍；避免再写一套 256 位 pack 交错代码）。
3. 语义不变：整数加法的交换/结合使逐通道窗口和与列优先完全一致，除以 `n` 仍走精确魔数乘移，clamp 与两遍分离不变 → 与标量黄金逐位一致。

## 验收判据

1. 逐位一致：`utest_simd_parity::box_blur_region_is_bitwise_identical_across_kernels` 保持标量 / SSE2 / AVX2 逐字节相等；补一组较宽区域（`rw ≥ 5` 触发整行多块 + 尾块）。
2. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、对改动 TU `lint`；`aurora_api.json` 无差异。
3. 性能：同机同构建、库外探针记录垂直遍与整块模糊改动前后 ns/px；`perf_gates.json` 不收紧、golden 不改。隔离探针（SSE4.1）实测垂直遍：1920×1080 r=8 4.15 → 1.21 ns/px（3.4×）、r=24 4.40 → 1.22（3.6×）、600×400 2.0 → 1.2（1.6×）、320×200 2.2 → 1.2（约 1.8×），逐字节相同。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「垂直遍按行主序整行累加器，消除列优先的缓存抖动」。
- `codespec/ARCHITECTURE.md` §10.5：补同一条热路径约束（大区域模糊按行序访问）。

## 实施记录

已归档。落地内容与实测：

- 新增 `blur_vertical_rowmajor_sse2`（一行 int32 累加器；种子整行累加 `Σ tmp[clamp(k,0,rh-1)]`，逐行 `acc += 下行 − 上行`；16 通道魔数除法 + `packus` 整行直写，4 通道尾块）。`blur_region_sse2` 与 `blur_region_avx2` 的第二遍均改调用它（AVX2 侧复用：受内存带宽约束，16 通道已接近上限，水平遍仍走 AVX2）。整数加法重排使结果与列优先逐位一致。
- 隔离探针（同进程 A/B，SSE4.1，`probe_vert`）垂直遍：1920×1080 r=8 4.15 → 1.21 ns/px（3.4×）、r=24 4.40 → 1.22（3.6×）、600×400 r=12 2.00 → 1.23（1.6×）、r=40 2.10 → 1.21（1.7×）、320×200 r=9 2.33 → 1.17（2.0×）、r=32 2.10 → 1.26（1.7×），逐字节相同。行主序耗时与区域尺寸、半径基本无关（约 1.2 ns/px）。
- 整块模糊（`probe_blur`，`Painter::blur_region`）现为约 3–5 ns/px，1920×1080 与小区块同量级，尺寸惩罚消失；多次运行存在机器负载相关的波动，故以同进程 A/B 的隔离垂直遍数字作为主证据。
- 门禁：`ctest --preset ninja-test` 488/488；`utest_simd_parity` box blur 组扩到 8 组（新增 17×10 r=4 覆盖整行多块 + 4 通道尾块），标量 / SSE2 / AVX2 逐字节相等；守卫页探针 2000 轮 × 8 区域无越界、逐字节一致；`format-check` 0 差异；`painter.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
- 未采纳：为 AVX2 单独实现 32 通道 pack 交错的垂直内核（收益受带宽限制、复杂度与出错面更大，复用 SSE4.1 行主序已达成目标）。

