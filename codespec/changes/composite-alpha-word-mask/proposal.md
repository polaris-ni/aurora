# CHG-153 连续源段合成按字掩码判 alpha 齐一

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-153 |
| 提出日期 | 2026-11-30 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/painter.cpp`（`composite_row_run` 的整组判定）。`aurora_api.json` 无差异 |
| 前置 | CHG-149（连续源段整块搬运）、CHG-152（滚动增量补绘不搬移缓冲） |

## 动机

CHG-149 引入的连续源段快路径按 8 像素一组判 alpha 齐一：逐字节取 8 个 alpha（步长 4）做与 / 或。滚动视口每帧整幅合成（1100×608）约占整帧的三到四成，该扫描是合成路径上唯一可再压缩的固定开销。

合成微基准（1100×608，透明底 + 不透明条带 + 半透明色块，目标整幅不透明，300 次均值，三次独立进程）：

| 实现 | ms/次 |
|:---|:---|
| 逐字节取 8 个 alpha | 0.1543（中位） |
| 4 个整字载入 + alpha 槽位掩码 | 0.1428（中位） |

## 变更内容

`composite_row_run` 的 8 像素组判定改为整字读取：每组 32 字节 = 4 个字（每字 2 像素），alpha 槽位掩码由字节序列 `{0,0,0,0xFF,0,0,0,0xFF}` 经 `std::bit_cast` 合成（保持「不做字节序假设」），整组不透明 / 全透明判定各只需 4 次载入 + 掩码与 / 或。混合组仍逐像素回落，写出口径不变。

评估后**未保留**同批试做的 `clear_rect` 整幅宽度单次 `memset`：微基准显示整幅与逐行清零同为 0.060 ms（瓶颈是内存带宽而非调用开销），无可测收益，避免无效代码。

## 验收判据

1. 逐位一致：滚动 dump 的 `comp_a` / `comp_b` / `scroll` 整幅 SHA-256 与改动前相同，`mix_dirty == mix_clean`（40 / 80 / 120 / 167）四点一致；`utest_painter` / `utest_scroll` 全绿。
2. 合成微基准提速 ≥5%；端到端 `synthetic-uniform` / `app-uniform` 整帧不升。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check` 0 差异、`painter.cpp` 的 `lint` 0 告警、`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：合成段补「整组判定按字掩码」的实现口径与实测。
- `codespec/ARCHITECTURE.md` §10.5：补对应条目。

## 实施记录

已归档。落地内容与实测：

- `composite_row_run` 改为 4 个整字载入判 alpha 齐一（`alpha_mask` 由 alpha 槽位字节序列 `std::bit_cast` 合成，端序无关）；全 255 整组 32 字节直写、全 0 整组跳过、混合组逐像素，与原实现逐像素相同。
- 合成微基准（1100×608，300 次，三次独立进程）：0.1543 → 0.1428 ms（-7.5%）。
- 端到端（Release，MinGW GCC，`simd_level=2`，三次独立进程，中位）：`app-uniform` 整帧 avg 0.299 → 0.277 ms（p50 0.263 → 0.245），`synthetic-uniform` 0.329 → 0.320 ms（p50 0.308 → 0.313），`lazy` / `grid` 在噪声内；p99 受轮播过渡帧与机器噪声支配，本轮无显著变化。
- 逐位一致：`comp_a` `9C687C86D10F9E6C`、`comp_b` `BFBCD15027F83D80`、`scroll` `23F63994AB3A74B9` 与改动前相同；`mix_dirty == mix_clean` 四点一致。
- 门禁：`ctest --preset ninja-test` 489/489 全绿；`format-check` 0 差异；`painter.cpp` clang-tidy 0 告警；`aurora_api.json` 无差异。
