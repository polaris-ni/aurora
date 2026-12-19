# CHG-138 文本命中扫描的循环不变量外提

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-138 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/font_engine.cpp`（`hit_test_single_pass` 的前缀推进循环）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-137（字形落点取整去掉 libm） |

## 动机

字符级命中（`hit_test_char` / `display_hit_test_char`）走单趟前缀推进：逐码点累加推进、再算边界并与 x 比较。内层每字符做一次浮点除法 `w / divisor`，以及两次间距乘法。这些量在循环内恒定（间距乘积、`divisor` 是否为 1），却被逐字符重算；252 码点行的命中约 1.1 µs，除法占其中可观比例。

## 变更内容

1. 把 `letter_spacing × spacing_scale` 与 `word_spacing × spacing_scale` 提到 `for_each_line` 之外（同一对操作数乘法，逐位不变）。
2. 增加 `one_divisor = (divisor == 1.0F)`：为真时边界直接取 `w`（IEEE 下 `w / 1.0F` 与 `w` 逐位相同），否则仍 `w / divisor`。
3. 多行、RTL、inclusive / caret 两种语义与行尾兜底分支均不动。

## 验收判据

1. 逐位一致：全部 golden 不变；`utest_font_engine` 与字符命中相关用例全绿。
2. 性能：同机同构建交错 A/B，`char_hit_x100_n63` / `char_hit_x100_n252` 下降。
3. 门禁：`ctest --preset ninja-test` 全绿、`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「文本命中扫描的循环不变量必须提到循环外」。
- `codespec/ARCHITECTURE.md` §10.5：新增同主题约束与实测。

## 实施记录

已归档。落地内容与实测：

- 间距乘积与除数分支外提；自然版（divisor=1）省掉逐字符除法。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，`simd_level=2`）：

| 场景 | 1.0 缩放 | 1.5 缩放 |
|:---|:---|:---|
| `char_hit_x100_n252` | 0.114 → 0.080 ms | 0.080 → 0.063 ms |
| `char_hit_x100_n63` | 0.033 → 0.030 ms | 0.024 → 0.019 ms |

- 降幅 -9%～-30%（长行更明显：逐字符固定项被摊薄的除法与乘法占比较大）。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；
  改动 TU clang-tidy 0 告警；`aurora_api.json` 无差异。
