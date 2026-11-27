# CHG-106 box blur 水平遍按像素块前缀和向量化

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-106 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/painter_simd.inl`（`box_blur_line_sse2/avx2` 的逐像素滑窗改为按行整体实现：边界逐像素 + 内区按块前缀和；新增 `blur_emit4_sse2/avx2` 发射助手）、`tests/unit/utest_simd_parity.cpp`（补一组宽 19 以覆盖 8 像素块 + 尾块）。**公共 API 与 `aurora_api.json` 无差异** |

## 动机

水平遍当前逐像素推进：每像素两次 4 字节装载（`blur_load4`）+ cvtepu8 解包 + 加减 + 4 路魔数除法 + 4 字节直写。滑窗本身 O(1)，但逐像素的装载/解包/写回指令数是剩余瓶颈。垂直遍（CHG-105）已按行主序整行处理，水平遍是最后一个逐像素热点。

## 现状

`box_blur_line_sse2/avx2` 维护 4 路 int32 滑窗 `acc`（`acc[x] = acc[x-1] + src[clamp(x+r)] − src[clamp(x-1-r)]`），逐像素解包/除法/写回。

## 变更内容

1. 改为按整行实现的 `box_blur_row_sse2` / `box_blur_row_avx2`（仅水平遍使用，步长恒为 4）：
   - 左/右边界（`x < r+1` 或 `x ≥ n-r`）仍需 clamp，保持逐像素路径。
   - 内区 `[r+1, n-r)` 双索引都在界内：一次装载连续 4（SSE）/ 8（AVX2）个像素，解包为多个 `__m128i/__m256i`，计算块内差值 `d_i = src[x+r+i] − src[x-1-r+i]`，再沿块做前缀累加 `p_i = p_{i-1} + d_i`（初始为上一块/边界的 `acc`），最后逐组魔数除法 + `packus` 一次写 4/8 个像素。
   - 块尾不足 4/8 像素时按逐像素处理（仍在界内，无 clamp）。
   - 每个块的前缀链是 4/8 次有序加法，跨像素并行化装载与除法，取代逐像素重复装载。
2. 语义不变：整数加法重排（滑窗递推 → 块内前缀）得到相同的逐通道窗口和，除以 n 仍走精确魔数乘移，clamp 与两遍分离不变 → 与标量黄金逐位一致。

## 验收判据

1. 逐位一致：`utest_simd_parity` 保持标量 / SSE2 / AVX2 逐字节相等；补一组宽 19（触发 8 像素块 + 尾块，且非 8 的整数倍）。
2. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、对改动 TU `lint`；`aurora_api.json` 无差异。
3. 性能：同进程 A/B 探针对比水平遍前后 ns/px；整块模糊复测；`perf_gates.json` 不收紧、golden 不改。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「水平遍内区按像素块前缀和向量化」。
- `codespec/ARCHITECTURE.md` §10.5：补同一热路径约束。

## 实施记录

已归档。落地内容与实测：

- `box_blur_line_sse2/avx2` 替换为 `box_blur_row_sse2`（4 像素块）/ `box_blur_row_avx2`（8 像素块），新增 `blur_emit4_sse2/avx2` 发射助手；边界逐像素 clamp，内区块前缀和 + 整组魔数除法 + `packus` 直写。
- AVX2 每寄存器含 2 像素（低/高 128 位各一像素），块内前缀须先做组内前缀（高半道 += 低半道，`_mm256_permute2x128_si256(.., .., 0x08)` 取 [0, lo]）再按组间进位累加（上一组末像素广播 `0x11`）；直接 `p_i = p_{i-1} + d_i` 会让每对后一像素漏掉前一像素的累积量（首版即因此逐字节不一致，测试立即报出后修正）。
- 隔离探针（同进程 A/B，AVX2，`probe_horiz`）水平遍：1920×1080 r=8 2.8 → 1.1–1.7 ns/px（约 1.7–2.9×）、r=24 2.0–2.8 → 1.7–2.0、600×400 1.7 → 0.9–1.0、320×200 1.7 → 1.0–1.2（约 1.4–1.8×），逐字节相同。
- 门禁：`ctest --preset ninja-test` 488/488；`utest_simd_parity` box blur 组扩到 9 组（新增 19×9 r=3，覆盖水平 8 像素块 + 尾块），标量 / SSE2 / AVX2 逐字节相等；守卫页探针 2000 轮 × 9 区域无越界、逐字节一致；`format-check` 0 差异；`painter.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
- 未采纳：为 AVX2 采用 4 像素/块（每寄存器单像素）以简化前缀——那会浪费一半 AVX2 位宽且并不更快；选择 8 像素/块 + 组内/组间两级前缀。

