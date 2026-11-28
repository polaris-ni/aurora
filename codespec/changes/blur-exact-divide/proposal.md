# CHG-113 box blur 精确常量除法（魔数乘移）替换逐像素整数除法

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-113 |
| 提出日期 | 2026-11-27 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/painter_simd.inl`（`box_blur_line_sse2` / `box_blur_line_avx2` 的分发与除法，新增两个魔数除法内联助手）、`tests/unit/utest_simd_parity.cpp`（补大半径与非对齐窗口的逐字节一致性输入）。**公共 API 与 `aurora_api.json` 无差异** |

## 动机

`Painter::blur_region` 生产路径已按运行时档位分发到 `detail::blur_region_sse2 / avx2`，但这两个内核的单条线实现 `box_blur_line_*` 在每个像素、每个通道都执行一次标量整数除法 `acc / (2r+1)`：一像素 4 次、两遍共 8 次 32 位整除。除法器吞吐远低于加减，实测 1920×1080、r=8 约 54.0 ms（26 ns/px），600×400 约 4.7 ms（19.5 ns/px），且半径几乎不影响耗时——说明成本主要落在逐像素除法与访存，而非窗口求和。

## 现状

`box_blur_line_sse2 / avx2` 用滑动窗口维护 4 路 int32 累加器，窗口计数 `n = 2r+1` 恒定，结果定义为 `acc / n` 的正整数截断（与标量黄金 `blur_region_scalar` 逐位一致）。窗口更新已向量化，但除法仍在寄存器落栈后逐通道 `s[x] / denom`，且向量存栈再标量读回带来存储转发停顿。

## 变更内容

1. 新增内联助手 `blur_div4_sse2` / `blur_div8_avx2`：对 4 / 8 路 int32 累加器做「除以运行时常量」的精确魔数乘移 `q = (acc * m) >> 32`，`m = floor(2^32 / n) + 1`。x86 仅有偶数路的 32×32→64 无符号乘，故偶数路与奇数路各乘一次再交错回 `q0..q3`。商经 `packus_epi32 / packus_epi16` 装配为 4 字节直写，不再落栈、不再存储转发。

2. `box_blur_line_sse2 / avx2` 增加 `magic` 形参（由区域入口按同式预计算一次广播），逐像素除法改为 `blur_div4_sse2` / `blur_div8_avx2`；滑动窗口求和、clamp 采样源、结果字节顺序均不变。

3. 精确性边界：`m = floor(2^32/n)+1` 对 `0 ≤ acc ≤ 255·n` 且 `n ≤ 4096` 逐值等于 `floor(acc/n)`（逐值穷举校验），与标量整除逐位一致。`n > 4096` 时区域入口回落 `blur_region_scalar`，语义不变（病理级大半径，正常 UI 半径远小于此）。

## 验收判据

1. 逐位一致：`utest_simd_parity::box_blur_region_is_bitwise_identical_across_kernels` 保持标量 / SSE2 / AVX2 逐字节相等；补一组大半径（`r` 跨过单像素半宽）与非对齐宽高的输入。
2. 门禁：`ctest --preset ninja-test` 全绿（含全部 `check_*`）、`format-check`、对改动文件 `lint`；`aurora_api.json` 无差异。
3. 性能：同机同构建、库外探针记录改动前后各区域尺寸与半径的 ns/px；`perf_gates.json` 阈值不收紧，golden 不改。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「box blur 的常量窗口计数除法用魔数乘移精确实现，大半径回落标量」。
- `codespec/ARCHITECTURE.md` §10.5：补同一条热路径约束（精确常量除法的适用上界）。

## 实施记录

已归档。落地内容与实测：

- 新增 `blur_div4_sse2` / `blur_div8_avx2`（`m = floor(2^32/n)+1`，偶数路 / 奇数路各一次 32×32→64 乘再交错），`box_blur_line_sse2 / avx2` 逐像素除法改魔数乘移并 `packus` 直写 4 字节；`n > 4096` 时区域入口回落 `blur_region_scalar`。滑动窗口、clamp 与两遍分离语义不变。
- 精度：`m` 对 `n ≤ 4096`、`0 ≤ acc ≤ 255·n` 逐值穷举校验 `floor(acc·m / 2^32) == acc/n`（首个反例在 n=4178，故上界取 4096 留余量）。
- 门禁：`ctest --preset ninja-test` 488/488 通过（含全部 `check_*`）；`utest_simd_parity` 的 box blur 组扩到 7 组输入（含半径跨半宽、窗口大于短边、`n=4101 > 4096` 回落分支），标量 / SSE2 / AVX2 逐字节相等；`format-check` 0 差异；`painter.cpp` 与 `utest_simd_parity.cpp` 的 clang-tidy 0 告警；`aurora_api.json` 无差异。
- 实测（库外探针，`Painter::blur_region`，scale=1，改动前 → 改动后）：1920×1080 r=8 54.0 → 27.3 ms（26.1 → 13.2 ns/px，约 2.0×）；1920×1080 r=24 50.4 → 27.6 ms（约 1.8×）；600×400 r=12 4.68 → 1.66 ms（19.5 → 6.9 ns/px，约 2.8×）；320×200 r=9 1.12 → 0.53 ms（17.5 → 8.3 ns/px，约 2.1×）。像素缓冲逐字节不变。
- 实现期发现并修正一个编译期陷阱：`__m256i` 魔数若作为形参跨 `box_blur_line_avx2` 调用存活，GCC 会以 `vmovdqa` 把它溢出到仅 16 字节对齐的栈槽（`target("avx2")` 帧不保证 32 字节对齐），地址布局相关地间歇触发访问违例。改为以标量 `std::uint32_t` 传入、在 `target("avx2")` 函数体内就地 `_mm256_set1_epi32` 构造；`-O3` 守卫页探针与测试套件连跑均稳定。
- 未采纳：垂直遍改为行主序整行累加器以改善大区域缓存局部性（1920×1080 仍 13 ns/px，较小区 7–8 ns/px 的差额指向垂直遍列遍历的缓存抖动）。收益待后续单独方向评估，本轮不引入。

