# CHG-139 字符命中的码点数改为惰性求值

| 字段 | 值 |
|:---|:---|
| 变更编号 | CHG-139 |
| 提出日期 | 2026-11-29 |
| 当前状态 | 已归档 |
| 关联需求 | 无 |
| 影响面 | `src/aurora/render/font_engine.cpp`（`hit_test_single_pass`、`hit_test_char`、`hit_test_char_inclusive`）。公共 API 与 `aurora_api.json` 无差异 |
| 前置 | CHG-138（文本命中扫描的循环不变量外提） |

## 动机

`cp_count(text)` 是一次整串 UTF-8 扫描。`hit_test_char` / `hit_test_char_inclusive` 在入口各调一次，`hit_test_single_pass` 内部再调一次；但对行内命中（绝大多数点击 / 悬停）来说，总码点数只在三个分支才需要：

1. 空串早退；
2. `x ≤ 0` 的 RTL 分支（视觉左缘之外 = 逻辑末尾）；
3. 扫描完整行仍未命中、需要返回 `total`（或 `total - 1`）的「行尾右侧」分支。

252 码点行因此每次点击白扫两遍整串（约 250 ns/次，占当时单次命中的四成以上）。

## 变更内容

1. `hit_test_single_pass`：删除入口的 `cp_count` 与 `total == 0` 早退；`x ≤ 0` 时 LTR 直接返回 0（空串同值），RTL 才数码点；「行尾右侧」分支内数码点并按需返回 `total` / `total - 1`。
2. `hit_test_char`：`x ≤ 0` 时 LTR 返回 0、RTL 返回 `cp_count(text)`；位图字体兜底分支内数码点。
3. `hit_test_char_inclusive`：同上，RTL 空串返回 0（避免 `total - 1` 下溢）；兜底分支内数码点并保留 `total == 0` 早退。
4. 行内、行尾、空串、RTL、含头含尾的返回值与改动前逐值相同；扫描、边界除法与中点判据不动。

## 验收判据

1. 行为不变：`utest_font_engine`、文本编辑 / 选择 / 命中相关用例与全部 golden 全绿（`ctest --preset ninja-test`）。
2. 性能：同机同构建交错 A/B，`char_hit_x100_n63` / `char_hit_x100_n252` 明显下降。
3. 门禁：`format-check`、改动 TU 的 `lint`；`aurora_api.json` 无差异。

## 回写落点

- `codespec/specification/03-layout-render.md` §8.1：补「字符命中的码点数必须惰性求值」。
- `codespec/ARCHITECTURE.md` §10.5：新增同主题约束与实测。

## 实施记录

已归档。落地内容与实测：

- 三处入口的 `cp_count` 改为按需调用；三个需要 `total` 的分支保持原返回值。
- 同机同构建交错 A/B（各跑三次取最小值；Release，MinGW GCC，`simd_level=2`）：

| 场景 | 1.0 缩放 | 1.5 缩放 |
|:---|:---|:---|
| `char_hit_x100_n252` | 0.081 → 0.038 ms | 0.061 → 0.033 ms |
| `char_hit_x100_n63` | 0.031 → 0.015 ms | 0.019 → 0.013 ms |

- 降幅 -32%～-53%；与字符命中循环不变量外提合并后，252 码点行 1.0 缩放由 0.114 → 0.038 ms（累计 -67%）。
- 门禁：`ctest --preset ninja-test` 489/489 全绿（含 golden 与全部 `check_*`）；`format-check` 0 差异；
  改动 TU clang-tidy 0 告警；`aurora_api.json` 无差异。
