# CHG-115 标量 box blur 复用调用方中间缓冲

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-115 |
| 提出日期 | 2026-11-28 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/painter_simd.h`（`blur_region_scalar` 增 `scratch` 形参、分发入口注释与豁免改写）、`include/aurora/render/detail/painter_simd.inl`（标量黄金改以调用方缓冲充当中间缓冲）、`tests/unit/utest_simd_parity.cpp`（直调处补传缓冲）。**公共 API 无变化、`aurora_api.json` 无差异** |

## 动机

区域模糊的中间缓冲已在 SIMD 内核改为由调用方复用，但标量黄金仍每次自带 `std::vector`：无 SIMD 分支的配置（wasm 等）整条生产路径都走标量，每帧仍付一次堆分配与整块零初始化，与已消除的 SIMD 开销同量级（全屏 1920×1080 约 1.7–2.4 ms）。

这一形态还让分发入口的 `scratch` 在该口径下只剩空转使用，跨配置静态检查据此把形参判为可指向 const，只能以定点豁免压住；让标量接到同一缓冲可从根上去掉这条豁免。

## 变更内容

1. `blur_region_scalar` 增加 `std::uint8_t *scratch` 形参（容量 ≥ `rw*rh*4`），以之充当第一遍的中间缓冲，函数内不再分配、不再零初始化——水平遍整块覆写，与 SIMD 内核同口径。
2. 分发入口 `blur_region` 在所有分支都把 `scratch` 传下去，删除该形参上的定点豁免与 `(void)scratch`；SIMD 的 `n > 4096` 回落分支同样透传。
3. 语义逐位不变：两遍顺序、越界侧 clamp、窗口计数除法与写出位置均不改，只换中间缓冲的来源。
4. `utest_simd_parity` 的直调处补齐缓冲，使标量 / SSE2 / AVX2 三者仍共用同一比对口径。

## 验收判据

1. 逐位一致：`utest_simd_parity` 的标量 / SSE2 / AVX2 在全部区域用例上逐字节相等，含 `n > 4096` 回落标量与水平遍边界 clamp 用例。
2. 静态检查：wasm 口径下 `readability-non-const-parameter` 对 `blur_region` 恒不报出（先去掉豁免再复现一次，确认豁免确已无用），`check_nolint_layout`、`check_doc_comments` 与格式门禁通过。
3. 构建与测试：LLVM 构建目录全量构建通过，`ctest` 全绿；改动 TU 的增量 clang-tidy 0 告警。
4. 性能：无 SIMD 分支的配置下每次区域模糊不再产生中间缓冲分配；SIMD 口径的像素输出与耗时不变。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：中间缓冲复用改为三路径共用，删去「标量黄金仍用自带缓冲」。
- `codespec/ARCHITECTURE.md` §10.5：同一条约束同步。

## 实施记录

已归档。落地与实测：

- `blur_region_scalar` 增加 `scratch` 形参并以之为 `tmp`，函数体内不再出现容器；分发入口与 SSE2 / AVX2 的 `n > 4096` 回落分支都把调用方缓冲透传下去，原定点豁免与 `(void)scratch` 一并删除。
- 逐位一致：临时探针对 1920×1080 r=8 做「原自带缓冲实现 vs 现复用缓冲实现」逐字节比对，结果 `identical`；`utest_simd_parity`（含 `n > 4096` 回落用例）与 `itest_blur` 均通过。
- 耗时（同一构建、同进程，取 8 次最小值）：自带缓冲 45.17 ms → 复用缓冲 42.76 ms，省 2.42 ms（5.4%），与先行消除 SIMD 缓冲时测得的零初始化量级一致。
- 静态检查：以非 x86 目标口径直跑 `readability-non-const-parameter`，`blur_region` 0 告警；对同一头文件注入「`scratch` 只空转」的变异后，该行立即重新报出，复原后归零——证明这条豁免确已无用。`check_nolint_layout`、`check_doc_comments`、格式门禁与改动 TU（含 `painter.cpp` 消费方）的增量 clang-tidy 均 0 finding。
- 构建：`cmake-build-debug-llvm` 全量构建通过。`utest_simd_parity.cpp` 的 `AURORA_NO_SIMD_REASON` 未使用告警为改动前既有（仅 x86 口径下出现），未纳入本次范围。
