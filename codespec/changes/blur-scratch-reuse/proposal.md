# CHG-107 box blur 复用中间缓冲，去除每帧分配与零初始化

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-107 |
| 提出日期 | 2026-11-28 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/painter.h`（`Painter` 增私有 `std::vector<std::uint8_t> blur_scratch_`）、`include/aurora/render/detail/painter_simd.h`（`blur_region_sse2/avx2` 与分发入口 `blur_region` 增加 `scratch` 参数）、`include/aurora/render/detail/painter_simd.inl`（两处 `std::vector tmp` 改为使用调用方缓冲）、`src/aurora/render/painter.cpp`（`blur_region` 按容量复用并传入）、`tests/unit/utest_simd_parity.cpp`（直调 SIMD 内核处传 scratch）。**公共 API 无变化、`aurora_api.json` 无差异** |

## 动机

`blur_region_sse2/avx2` 每次调用都构造 `std::vector<std::uint8_t> tmp(rw*rh*4)`：一次堆分配 + **值初始化（memset 整块）**，而 tmp 随即被水平遍整块覆写，零初始化是纯浪费。隔离探针实测（`probe_alloc`，同进程）：

- 1920×1080：总耗时 11.5–13.1 ms，其中 tmp 构造 1.7–2.3 ms，占 **14–20%**（纯 malloc/free 仅约 0.02 ms，主要成本是零初始化与页触碰）；
- 600×400 / 320×200：占比约 3–4%，可忽略。

即：全屏背景模糊（毛玻璃典型场景）每帧有约 1/6 花在可完全省掉的分配与清零上。

## 变更内容

1. `Painter` 新增私有中间缓冲 `blur_scratch_`，`blur_region` 在半径/区域校验后按 `rw*rh*4` 扩容（`resize` 仅在容量不足时增长并首次零填，之后同尺寸复用为无操作），把 `data()` 传入分发入口。
2. `detail::blur_region(_sse2/_avx2)` 增加 `std::uint8_t *scratch` 参数（容量 ≥ `rw*rh*4`），函数内以该缓冲充当 `tmp`，不再分配、不再零初始化。
3. `blur_region_scalar` 保持原样（分配自带缓冲），作为测试黄金参考；SIMD 的 `denom > 4096` 回落分支仍调标量版。
4. 逐字节不变：缓冲内容、两遍顺序、clamp、魔数除法均不变，只是把每帧「新分配+清零」换成「复用」。

## 验收判据

1. 逐位一致：`utest_simd_parity` 标量 / SSE2 / AVX2 逐字节相等（直调处补传 scratch）；守卫页探针不变。
2. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、对改动 TU `lint`；`aurora_api.json` 无差异。
3. 性能：`probe_alloc` 复测——全屏模糊 tmp 分配占比应降到 ~0；`probe_blur` 全屏端到端应有可测下降。`perf_gates.json` 不收紧、golden 不改。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「中间缓冲按容量复用、跳过零初始化」。
- `codespec/ARCHITECTURE.md` §10.5：补同一约束（复用缓冲区、免每帧分配与清零）。

## 实施记录

已归档。落地内容与实测：

- `Painter` 新增私有 `blur_scratch_`；`blur_region` 按 `rw*rh*4` 扩容（容量不足才增长），传 `data()` 给分发入口。`detail::blur_region(_sse2/_avx2)` 增加 `std::uint8_t *scratch` 参数并以之为 tmp，不再分配/清零；标量黄金与 `denom>4096` 回落分支仍用自带缓冲。
- 确定性收益（`probe_alloc`，同进程）：全屏 1920×1080 每次省去 tmp 构造 1.7–2.4 ms（纯 malloc/free 仅约 0.02 ms，主体为零初始化与页触碰）；600×400 / 320×200 约 0.01–0.03 ms。
- 端到端绝对值受当时机器负载影响波动明显（同一构建观察到 1920×1080 r=8 在约 4.9–10 ms 之间跳动），故不以单次绝对值宣称倍数；可确定的是每次调用固定省下上述分配+清零。安静负载下单次可见端到端从约 11.5 ms 降至约 4.9 ms，且等于两遍隔离耗时之和（约 2.3–2.9 ns/px，说明分配/冷页造成的差距被消除）。
- 门禁：`ctest --preset ninja-test` 488/488；`utest_simd_parity` 直调处补传 scratch，标量 / SSE2 / AVX2 仍逐字节相等；`format-check` 0 差异；`painter.cpp`、`utest_simd_parity.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
- 说明：`painter.h` 增私有成员会触发大量包含该头的 TU 重编，构建时间较长（与本变更功能无关）。

