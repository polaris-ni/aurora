# CHG-118 渐变扫描线内核按 32 位像素整组装配，去掉逐通道拆字节的栈往返

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-118 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `include/aurora/render/detail/painter_simd.inl`（`gradient_linear_scanline_sse2/avx2`、`gradient_radial_scanline_sse2/avx2` 的装配尾部）、`tests/unit/utest_simd_parity.cpp`（沿用既有逐字节三元组比对）。公共 API 与 `aurora_api.json` 无差异 |

## 动机

`bench_render` 当前榜首：`radial_gradient_multistop` 6.86 ms、`radial_gradient_full` 3.52 ms、`linear_gradient_full` 3.12 ms（1920×1080 @ scale 1.0）。两条双色标路径都已走 SIMD 扫描线内核，但内核的**装配尾部**是瓶颈：每组像素对三个通道各做一次 `cvtt` + 夹取 + `storeu` 到栈上 `int[4]/int[8]`，再用 3×4 / 3×8 次标量字节写回目标行，最后逐个写 alpha 字节。即每组 16 / 32 次标量字节存储 + 一次向量→栈→标量往返，装配成本压过了插值本身（全屏 200 万像素约 1.5 ns/像素，而同为整块写出的 `fill_opaque_full` 仅 0.09 ns/像素）。

## 变更内容

1. 四个内核的装配尾部改为「32 位像素整组装配」：三通道各得 `__m128i`/`__m256i`（已 `cvtt` 并夹到 `[0,255]`），按小端布局拼成 `R | G<<8 | B<<16 | 0xFF000000`，一次 16 / 32 字节存储写出整组像素。
2. 取值与量化口径完全不变：仍是同一浮点表达式、`cvtt` 向零截断与 `[0,255]` 夹取，只是把结果装配成 32 位字而非逐字节散写；小端 x86 下字节序即 RGBA8。
3. 标量黄金参考、尾部不足一组的回落路径、目标行区间与 alpha 恒 255 语义不变。

## 验收判据

1. 逐位一致：`utest_simd_parity` 的标量 ↔ SSE2 ↔ AVX2 三元组逐字节比对全绿（线性 / 径向扫描线各覆盖）；`bench_render` 像素不受影响（黄金场景全绿）。
2. 性能：同机同构建重跑 `bench_render`，`linear_gradient_full` / `radial_gradient_full` / `radial_gradient_multistop` 应有可测下降；`perf_gates.json` 不收紧。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：渐变批量内核补「整组 32 位像素装配、单次存储」。
- `codespec/ARCHITECTURE.md` §10.5：补「SIMD 装配不得逐通道回到栈上再散写字节」一条。

## 实施记录

已归档。落地内容与实测：

- 四个内核（`gradient_linear_scanline_sse2/avx2`、`gradient_radial_scanline_sse2/avx2`）的装配尾部改为三通道各留 `__m128i`/`__m256i`，按 `R | G<<8 | B<<16 | 0xFF000000` 拼成 32 位像素后一次 `storeu` 写出；逐通道回栈与散写字节全部删除。
- 同机 `bench_render`（Release，MinGW GCC）1920×1080 @ scale 1.0 改前 → 改后：`linear_gradient_full` 3.123 → 1.365 ms、`radial_gradient_full` 3.517 → 1.540 ms、`radial_gradient_multistop` 6.863 → 5.106 ms。
- 门禁：`ctest --preset ninja-test` 489/489 全绿；`format-check` 0 差异；`src/aurora/render/painter.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。`utest_simd_parity` 六组三元组逐字节一致，golden 场景全绿。
- 余项：`radial_gradient_multistop` 的剩余成本来自色标段 run 的**逐像素发现**（每像素一次 `sqrt` + 饱和判定 + 段号探针，随后内核再算一遍 t），约占 3.5 ms/全屏；按半边单调性用「同一 float 谓词的二分求界」替代线性扫描可望降至约 1.8 ms，另案实施。
