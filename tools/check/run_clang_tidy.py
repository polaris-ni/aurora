#!/usr/bin/env python3
"""Parallel clang-tidy runner for the Aurora project.

Why this exists instead of LLVM's `run-clang-tidy`:
  * it is available everywhere clang-tidy is (no dependence on the LLVM python
    helper being installed / on PATH),
  * it excludes third_party/ translation units,
  * it **deduplicates** findings: clang-tidy re-reports a header diagnostic in
    every translation unit that includes it, so a raw warning count massively
    overstates the work and makes CI numbers non-comparable across runs,
  * it emits a stable summary (by check, by file) suitable for CI logs.

Usage:
    run_clang_tidy.py --build-dir build-lint [--jobs N] [--fix] [--checks ...]
    run_clang_tidy.py --build-dir build-wasm --emscripten   # 浏览器编译库（见下）
    run_clang_tidy.py --self-test                           # 记账判据自检（不跑 tidy）

Why `--emscripten`:
  门禁的覆盖面 = 该编译库里的 TU 与被这些 TU 编译到的代码路径。Emscripten 专属 TU
  （`tools/verify/wasm_*`）与 `#ifdef AURORA_BACKEND_WASM` / `AURORA_ENABLE_AUDIO_WEBAUDIO`
  包住的分支在 native 编译库里根本不参与分析——同一文件在两种配置下的告警面并不相同。
  但 em++ 是驱动包装器，clang-tidy 无法直接吃它生成的编译库：一是 PCH 由 emsdk 自带
  clang 生成，版本稍差即判 "invalid or out-of-date precompiled header"；二是
  `__EMSCRIPTEN__` 与 `include/compat` 之类的垫片路径由驱动内部注入。故此处把编译库
  重写成 native clang-tidy 能消费的形态（换三元组、指 sysroot、弃 PCH、补驱动宏），
  写进 <build-dir>/tidy_emscripten/ 再走原有并行/去重/汇总流程。

Exit codes:
    0  no findings, and every selected TU compiled and **reported back** (or --fix mode completed)
    1  findings present with the configured severity, or some TU failed to compile / timed out /
       **died without a verdict** / produced **no completion record** (see below)
       (a TU that fails to compile emits **no** `[check]` diagnostics, so "0 findings" would be
       a coverage collapse rather than a clean bill — hence it is a hard failure, not a pass)
    2  usage / environment error (no compile database, clang-tidy missing, broken rewrite)

Why the exit status of each child is tallied (`crashed`, not just `broken`):
  安静的 TU 在 `--quiet` 下**本来就一行输出都没有**（实测 `clang-tidy -p build --quiet
  --extra-arg-before=-Wno-unknown-warning-option x.cpp` 干净时 `exit=0` 且输出长度为 0），
  所以「输出非空」不能当作「分析跑过」的凭据。进程被 OOM killer 杀掉、`abort`、栈溢出
  崩溃时同样一行诊断都不产出，判据只剩**退出码**：clang-tidy 只有编译失败（已由前端诊断
  记为 `broken`）才会非零退出，`.clang-tidy` 的 WarningsAsErrors 为空故「有告警」不改变退出码。
  于是「退出码 ≠ 0 且本 TU 没有被记为 broken」即「这次分析没有给出结论」，记为 `crashed`
  并按覆盖面塌陷处理（红灯、不写缓存）。这种形态在并行跑法下最容易被误读成干净：小 TU 先
  跑完报了告警，大 TU 的内存峰值被系统回收，整遍只剩前者的诊断——`--jobs` 越高越容易命中。

Why `--shard=i/n` (分片跑法，CI 门禁用它):
  单遍 clang-tidy 在 4 核 CI runner 上实测 498 TU / 5172s（86 分钟），而 native 门禁要跑
  DEBUG=OFF 与 DEBUG=ON 两遍——串行就是 3 小时量级，runner 侧再快也快不过核数。分片把同一份
  已排序 TU 清单按 `tus[i::n]` 切成 n 份、每份一个 job 并跑，墙钟随 n 近线性下降而**总核时不变**
  （门禁买的是覆盖面，不是把活儿砍掉）。
  ⚠️ 切分必须在 `sorted()` 之后做，且分片号只进 JSON/日志、不参与任何筛选语义：清单一旦随
  新增文件移位，「这轮少了哪几条」就无从比对。两两不相交的是 **TU 清单**，不是告警清单——头文件
  告警会在每个包含它的 TU 里重复上报，故同一条可能出现在多个分片的 `lint-findings.json` 里；
  聚合时并联各片 `findings` 后须再按 (文件, 行, check) 去重一次，片内计数也绝不能当全量读。
  判「全绿」必须 n 个分片全绿，任一片红即整门红——缺片等于缺覆盖面。
  `--print-tus` 只打印本片 TU 清单便退出，用于离线核验上面那条前提（各片两两不相交、并集 = 全量）。

Measuring a check that `.clang-tidy` currently excludes (取数用，不是门禁跑法):
    复制 .clang-tidy、删掉对应的 `  -<check>,` 一行，再 `--config <副本>` 全量跑。读结果前记两点：
    ① 输出的条数是**净新增**——已写 `NOLINT(<check>)` 的点位被 clang-tidy 自行消化、不进 JSON，
    故「开启该 check 的总成本 = 净新增 + 存量抑制数」，只看 JSON 会低估；
    ② `--config` 走 `--config-file=`，**整体替换**仓库配置（`CheckOptions` / `HeaderFilterRegex`
    必须原样带上），否则量出来的是另一套口径。副本放构建目录即可，勿往 tools/check/ 堆一次性脚本。
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed

# 编译库读取 / argv 还原 / 取依赖的底层件与 `select_lint_tus.py` 共用同一份实现：
# 两处若各写一套，选集判定的「受影响 TU」与缓存指纹覆盖的 TU 会分叉，而分叉的症状是
# 门禁少跑 TU 却仍报绿。本脚本以「脚本自身所在目录」入路径，供 CMake 目标与 CI 直接调用。
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lint_db import (  # noqa: E402  (path bootstrap above must run first)
    argv_from_command,
    count_generated_tus,
    default_exclude,
    is_lint_exempt,
    load_db,
    load_tus,
    norm,
    which,
)

# <path>:<line>:<col>: warning: <msg> [<check>]
DIAG = re.compile(r"^(.*?):(\d+):(\d+):\s+(warning|error):\s+(.*?)\s+\[(.+)\]\s*$")

# 编译器前端诊断（不含带 [check] 的 tidy 诊断）：带路径与不带路径（如
# "fatal error: too many errors emitted"、"unable to handle compilation"）两类都要抓。
FRONT_ERROR = re.compile(r"^(?:(.*?):(\d+):\d+:\s+)?(?:fatal\s+)?error:\s+(.*)$")

# 崩溃形态的原文：LLVM 的 OOM 报文、崩溃提示语、信号处理器的栈转储头。这些行不是编译器
# 诊断，但足以证明「这个 TU 没跑出结论」；大写 `LLVM ERROR:` 与崩溃提示语都不含小写
# `error:`，故 FRONT_ERROR 抓不到它们。
CRASH_HINT = re.compile(r"^(?:LLVM ERROR:|PLEASE submit a bug report|Stack dump:|#\d+\s+0x)")

# 缓存条目格式版本：参与指纹。语义一变就升，老条目自然落为 miss——否则修复前写下的
# 「死进程 = 干净」会被一直复放（条目里没有 verdict 字段，无法就地判真伪）。
CACHE_SCHEMA = "lint-cache-2"

# ---- Emscripten 编译库改写（--emscripten）------------------------------------
# 三元组与驱动注入项：em++ 会在真实 argv 里补 `__EMSCRIPTEN__` 与垫片头目录
# （`include/compat` 放 xlocale.h 之类），clang 只按三元组给 `__wasm32__` 等宏，
# 少了它们 libc++ 会走错分支（locale_base_api.h 直接报 'xlocale.h' file not found）。
EM_TRIPLE = "wasm32-unknown-emscripten"
EM_DROP_WITH_ARG = {"-include-pch", "-o", "-Xclang", "-c"}
EM_DROP_BARE = {"-Winvalid-pch", "-fpch-instantiate-templates", "-fcolor-diagnostics",
                "-fansi-escape-codes"}
# 值为目录的选项：重写后要校验目录存在（见 validate_entry）。路径写错的后果不是报错，
# 而是「该 TU 编译不过」——编译不产出带 [check] 的诊断，门禁会静默显示 0 告警。
# 值为文件的选项（-imacros/-include）可能是相对名，由 clang 在 include 路径里搜，故不校验。
EM_DIR_OPT_PREFIXES = ("-I", "-isystem", "-iquote", "-idirafter")


def emscripten_sysroot() -> tuple[str, str]:
    """由 PATH 上的 em++ 反推 Emscripten 根目录与 sysroot。

    不写死本机路径（`check_no_hardcoded_paths` 门禁也不允许）：取不到即报错退出，
    让「没装 emsdk」成为一种可辨识的环境缺失，而不是静默少测一轮。
    """
    em = which("em++") or which("em++.exe")
    if em is None:
        raise RuntimeError("em++ not found on PATH (source emsdk/activate first)")
    root = norm(os.path.dirname(os.path.realpath(em)))
    sysroot = f"{root}/cache/sysroot"
    if not os.path.isdir(sysroot):
        raise RuntimeError(f"emscripten sysroot missing: {sysroot}")
    return root, sysroot


def validate_entry(entry: dict) -> list[str]:
    """校验重写后的 argv：返回问题描述列表（空即通过）。

    只查「会让 TU 编译不过」的硬伤，不做风格审查：源文件必须在，且绝对路径形态的
    include 目录必须存在。相对形态的 include 项由 clang 自行搜索，不在此校验。
    """
    problems: list[str] = []
    if not os.path.isfile(entry["file"]):
        problems.append(f"source missing: {entry['file']}")
    args = entry["arguments"]
    for tok in args:
        path = None
        for pfx in EM_DIR_OPT_PREFIXES:
            if tok.startswith(pfx) and len(tok) > len(pfx):
                path = tok[len(pfx):]
        if path and os.path.isabs(path) and not os.path.isdir(path):
            problems.append(f"include dir missing: {path}")
    return problems


def rewrite_emscripten_db(build_dir: str) -> str:
    """把 <build_dir>/compile_commands.json 重写为 native clang-tidy 可消费的编译库。

    返回新编译库所在目录（供 -p 使用）。PCH 生成 TU 整条丢弃——它不是被测对象，
    且其产物由 emsdk 自带 clang 生成，本机 clang-tidy 版本稍有差异即拒读。

    条数守恒 + argv 存在性校验都在此处完成：本函数一旦把某条 TU 静默丢掉或写坏，
    该 TU 的告警就永久缺席，而门禁仍显示绿灯，故把「塌覆盖」升格为环境错误（exit 2）。
    """
    _root, sysroot = emscripten_sysroot()
    inc = f"{sysroot}/include"
    head = ["clang++", f"--target={EM_TRIPLE}", f"--sysroot={sysroot}", "-D__EMSCRIPTEN__=1"]
    # 垫片/标准库目录按 sysroot 实存形态取用：`include/<三元组>` 只存在于部分 emsdk
    # 布局（本机 sysroot 便无此目录），写死会让 validate_entry 判为「include 目录缺失」
    # 而拒跑——宁缺毋滥：缺一个目录至多少几条告警，写错一个目录则整轮 TU 编译不过。
    for cand in (f"{inc}/c++/v1", f"{inc}/{EM_TRIPLE}", f"{inc}/compat", inc):
        if os.path.isdir(cand):
            head.append(f"-isystem{cand}")
    with open(os.path.join(build_dir, "compile_commands.json"), encoding="utf-8") as fh:
        db = json.load(fh)
    out, dropped = [], 0
    for e in db:
        src = e.get("file", "")
        if not os.path.isabs(src):
            src = os.path.join(e.get("directory", ""), src)
        src = norm(src)
        cmd = e.get("command") or " ".join(e.get("arguments", []))
        if "cmake_pch" in src or "-emit-pch" in cmd:
            dropped += 1
            continue
        toks = argv_from_command(cmd)
        args, i = list(head), 1  # [0] 是 em++ 驱动路径，clang-tidy 用自己
        while i < len(toks):
            t = toks[i]
            if t in EM_DROP_WITH_ARG:
                i += 2
                continue
            if t in EM_DROP_BARE:
                i += 1
                continue
            if norm(t) == src:  # 原命令里的源文件位置参数：末尾统一补规范化的 src
                i += 1
                continue
            args.append(t)
            i += 1
        args.append(src)
        out.append({"directory": e.get("directory", ""), "file": src, "arguments": args})
    if dropped + len(out) != len(db):
        raise RuntimeError(f"entry count not conserved: {len(db)} != {dropped} + {len(out)}")
    if not out:
        raise RuntimeError("rewrite produced 0 translation units")
    bad: list[str] = []
    for e in out:
        probs = validate_entry(e)
        if probs:
            bad.append(f"{e['file']}: " + "; ".join(probs))
    if bad:
        raise RuntimeError("rewritten db looks broken (would silently lose coverage):\n    "
                           + "\n    ".join(bad[:10])
                           + (f"\n    ... {len(bad)} entries affected" if len(bad) > 10 else ""))
    target = os.path.join(build_dir, "tidy_emscripten")
    os.makedirs(target, exist_ok=True)
    with open(os.path.join(target, "compile_commands.json"), "w", encoding="utf-8") as fh:
        json.dump(out, fh, indent=1)
    print(f"[lint] emscripten db: {len(out)} TUs ({dropped} PCH entries dropped)", flush=True)
    return target



def parse_shard(spec: str) -> tuple[int, int]:
    """把 `--shard` 的 `i/n` 解析成 (片号, 片数)，非法即 argparse 报错退出。

    参数写错的后果是「某片 TU 谁都没跑」，而缺片在门禁日志里长得和「都跑过且干净」一样，
    故此处宁可在解析阶段硬失败，也不允许 i>=n 或 n<1 静默通过。
    """
    def fail(msg: str) -> None:
        raise argparse.ArgumentTypeError(f"--shard expects '<index>/<total>': {msg}")

    parts = spec.split("/")
    if len(parts) != 2:
        fail(f"got {spec!r}")
    try:
        idx, total = (int(p) for p in parts)
    except ValueError:
        fail(f"non-integer in {spec!r}")
    if total < 1:
        fail(f"total must be >= 1, got {total}")
    if not 0 <= idx < total:
        fail(f"index must be in [0, {total}), got {idx}")
    return idx, total


# 编译库 argv 里显式定义的 AURORA 后端 / 能力开关（汇总 JSON 的 enabled_options 来源）。
# 只收 BACKEND/ENABLE/BUILD 三组：版本宏（AURORA_VERSION_*）与派生宏（AURORA_HAVE_*）不单列。
OPTION_DEF = re.compile(r"^AURORA_(?:BACKEND|ENABLE|BUILD)_[A-Z0-9_]+$")


def detect_enabled_options(entries: list[tuple[str, list[str], str]]) -> list[str]:
    """从编译库 argv 反推本遍显式打开的 AURORA_* 开关（去重、排序）。

    为什么从 argv 反推而不是读 CMakeCache：本脚本只拿到 compile_commands.json，而汇总 JSON 要
    自证「这一遍开了哪些开关」——扩面作业 configure 时漏写一个 `-D`，结果就是覆盖面悄悄缩水而
    日志里看不出来。enabled_options 把覆盖面写进产物，便于与 BUILD_OPTIONS.md 的清单逐项比对。
    """
    found: set[str] = set()
    for _f, args, _d in entries:
        i = 0
        while i < len(args):
            t = args[i]
            if t == "-D" and i + 1 < len(args):
                name = args[i + 1].split("=", 1)[0]
                i += 2
            elif t.startswith("-D"):
                name = t[2:].split("=", 1)[0]
                i += 1
            else:
                i += 1
                continue
            if OPTION_DEF.match(name):
                found.add(name)
    return sorted(found)


def write_c_tu_config(base_config: str | None, build_dir: str) -> str:
    """为 C 翻译单元写一份剥掉 `ExtraArgs` 的 `.clang-tidy` 副本，返回其路径（不可用时为空串）。

    本仓 `.clang-tidy` 的 `ExtraArgs: ['-std=c++20']` 对 C TU 非法（clang 直接报
    `invalid argument '-std=c++20' not allowed with 'C'`），而 CLI 的 `--extra-arg` 压不住配置里的
    ExtraArgs（配置项排在 CLI 之后生效，实测过）。故对 C TU 改用整份配置的副本：删掉 ExtraArgs 行，
    其余（Checks / CheckOptions / HeaderFilterRegex）原样保留，经 `--config-file` 交给 clang-tidy。
    """
    src = base_config or ".clang-tidy"
    try:
        with open(src, encoding="utf-8") as fh:
            lines = fh.readlines()
    except OSError:
        return ""
    kept = [ln for ln in lines if not ln.lstrip().startswith("ExtraArgs:")]
    dst = os.path.join(build_dir, "tidy-c-tu.clang-tidy")
    try:
        with open(dst, "w", encoding="utf-8") as fh:
            fh.writelines(kept)
    except OSError:
        return ""
    return dst


# 一个 TU 的**结论形态**。判据刻意只看「是否给出了结论」，不看输出长短（干净 TU 在
# `--quiet` 下输出为空，见模块头的说明）。
VERDICTS = ("ok", "broken", "crashed", "timeout", "error", "missing")


def classify_run(out: str, rc: int | None) -> tuple[str, str]:
    """把一个 TU 的原始输出 + 退出码归一成 `(verdict, detail)`。

    `rc` 为 None 表示「没有退出码可读」——超时与进程起不来这两种脚本自造的哨兵占用了它，
    缓存复放的条目同样是 None（那时只有一个「上次结论为 ok」的凭据，见 `ResultCache.load`）。

    verdict 的六个取值与 main() 的记账一一对应：
      ok      给出了结论（干净或有诊断），可入缓存
      broken  编译器前端报错：有 `error:` 诊断，退出码非零属正常
      crashed 退出码非零或命中崩溃原文，但没有前端诊断 ⇒ 没有结论
      timeout 超过单 TU 时限，脚本自造 `__TIMEOUT__`
      error   进程根本没起来（OSError），脚本自造 `__ERROR__`
      missing 没有完成记录（worker 抛异常或产物缺失），脚本自造 `__MISSING__`
    """
    if out.startswith("__MISSING__"):
        return "missing", out.strip()
    if out.startswith("__TIMEOUT__"):
        return "timeout", out.strip()
    if out.startswith("__ERROR__"):
        return "error", out.strip()
    for line in out.splitlines():
        s = line.strip()
        if not s or DIAG.match(s):
            continue
        if FRONT_ERROR.match(s):
            return "broken", s
        if CRASH_HINT.match(s):
            return "crashed", s
    if rc is not None and rc != 0:
        # Windows 的访问冲突 / 快速失败是 0xC0000000 段的大正数；POSIX 被信号杀掉是负值。
        if rc < 0:
            return "crashed", f"killed by signal {-rc} with no compiler diagnostics"
        return "crashed", f"exit code {rc} (0x{rc & 0xFFFFFFFF:08X}) with no compiler diagnostics"
    return "ok", ""


def store_allowed(verdict: str) -> bool:
    """只有拿到结论（`ok`）的结果才可入缓存。

    编译失败 / 崩溃 / 超时的输出都是「没有结论」，写进缓存就是把一次覆盖塌陷固化成永久
    绿灯——同一份指纹下后续每一遍都会复放它，直到 TU 或它的依赖内容变化（见 ResultCache）。
    """
    return verdict == "ok"


def run_selftest() -> int:
    """记账判据的自检（注入式变异，不跑真实 clang-tidy）。

    判据是「退出码非零且没有前端诊断 ⇒ 没有结论」，它唯一的证据来源就是进程退出码，故这里
    把每种形态的 (输出, 退出码) 直接喂给 classify_run 与 store_allowed：改动一旦把崩溃形态
    重新归成干净（本仓实测过：被杀的子进程只留下空输出），这条自检立刻红。
    """
    cases = [
        # (名字, 输出, 退出码, 期望 verdict)
        ("clean-empty-output", "", 0, "ok"),
        ("clean-whitespace-only", "\n\n", 0, "ok"),
        ("findings", "src/a.cpp:3:5: warning: x [readability-x]\n", 0, "ok"),
        ("front-error-with-path", "src/a.cpp:3:1: error: 'x.h' file not found\n", 1, "broken"),
        ("front-error-without-path", "error: unable to handle compilation\n", 1, "broken"),
        ("silent-kill", "", 3, "crashed"),
        ("windows-fastfail", "", 3221225477, "crashed"),
        ("windows-abort", "", 3221225472, "crashed"),
        ("llvm-oom", "LLVM ERROR: Out of memory\n", 134, "crashed"),
        ("clang-crash-prompt", "PLEASE submit a bug report to https://github.com/llvm\n", 139, "crashed"),
        ("stack-dump", "Stack dump:\n#0 0x00007ff in tidy\n", 0, "crashed"),
        ("killed-by-signal", "", -11, "crashed"),
        ("killed-mid-stream", "src/a.cpp:3:5: warning: x [readability-x]\n", -9, "crashed"),
        ("timeout-sentinel", "__TIMEOUT__ src/a.cpp\n", None, "timeout"),
        ("spawn-failure-sentinel", "__ERROR__ src/a.cpp: WinError 8\n", None, "error"),
        ("missing-completion-record", "__MISSING__ src/a.cpp: no completion record\n", None, "missing"),
    ]
    failures: list[str] = []
    for name, out, rc, want in cases:
        got, detail = classify_run(out, rc)
        if got != want:
            failures.append(f"classify_run({name}) = {got}, want {want} (rc={rc})")
        if not detail and want != "ok":
            failures.append(f"classify_run({name}) returned an empty detail")
    # 缓存侧的硬边界：只有 ok 可入缓存，其余五种都必须是「没有结论」。
    for verdict in VERDICTS:
        want = verdict == "ok"
        if store_allowed(verdict) != want:
            failures.append(f"store_allowed({verdict}) != {want}")
    # 细节必须能指认成因：退出码要带十六进制，信号要带编号，否则日志里只剩「crashed」。
    _, win_detail = classify_run("", 3221225477)
    if "0xC0000005" not in win_detail:
        failures.append(f"windows exit code not spelled out: {win_detail!r}")
    _, sig_detail = classify_run("", -11)
    if "signal 11" not in sig_detail:
        failures.append(f"posix signal not spelled out: {sig_detail!r}")
    if failures:
        for f in failures:
            print(f"[FAIL] {f}")
        return 1
    print(f"[OK] lint runner accounting selftest: {len(cases) + len(VERDICTS) + 2} checks")
    return 0


def run_one(job: tuple[str, str | None, str, bool, str | None]) -> tuple[str, str, float, int | None]:
    tu, checks, build_dir, do_fix, config = job
    cmd: list[str] = [which("clang-tidy") or "clang-tidy", "-p", build_dir, "--quiet"]
    # 编译库按本仓默认工具链（GCC）生成，其中的 GCC 独有告警选项（如
    # -Wno-maybe-uninitialized——clang 无同名告警）会原样进入 clang-tidy 的前端参数，
    # 报 clang-diagnostic-unknown-warning-option；与库目标的 -Werror 叠加后直接成前端
    # 错误，整个 TU 的分析作废（被记作 broken 而非告警）。该诊断对静态分析无意义，
    # 在编译库参数之前关掉它；其余未知告警仍按 clang 默认口径处理。
    cmd.append("--extra-arg-before=-Wno-unknown-warning-option")
    if checks:
        cmd.append(f"--checks={checks}")
    if config:
        cmd.append(f"--config-file={config}")
    if do_fix:
        cmd.append("--fix")
    cmd.append(tu)
    t0 = time.time()
    try:
        r = subprocess.run(cmd, capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=1800)
        # 退出码必须原样带回：干净 TU 在 `--quiet` 下输出为空，只有退出码能区分「分析过、
        # 没有告警」与「进程没跑出结论就没了」（判据见 classify_run 与模块头）。
        return tu, (r.stdout or "") + (r.stderr or ""), time.time() - t0, r.returncode
    except subprocess.TimeoutExpired:
        return tu, f"__TIMEOUT__ {tu}\n", time.time() - t0, None
    except OSError as exc:
        return tu, f"__ERROR__ {tu}: {exc}\n", time.time() - t0, None


def _sha256_file(path: str) -> str:
    """文件内容指纹；读不到（被删 / 无权限）一律记为 `missing` 并参与指纹。

    刻意不返回 None：缺文件也是「这个 TU 此刻的形态」的一部分，把它排除在指纹之外，
    等于让「改了却读不到」的 TU 命中上一次的缓存。
    """
    try:
        with open(path, "rb") as fh:
            return hashlib.sha256(fh.read()).hexdigest()
    except OSError:
        return "missing"


class ResultCache:
    """Per-TU clang-tidy result cache: key = content fingerprint, value = raw output.

    指纹覆盖七项：缓存格式版本、clang-tidy 版本、编译器版本、`.clang-tidy` 内容、该 TU 的编译 argv、
    TU 自身内容、以及该 TU 的依赖（由 `--deps` 给出，选集脚本产出）逐文件内容。
    缺任何一项都不缓存——指纹一旦退化成「只看 TU 自身」，改了它包含的头文件却命中
    上一次结果，就是本缓存唯一能造出来的假绿。

    ⚠️ 第二条硬边界：**没有结论的结果（编译失败 / 崩溃 / 超时）绝不入缓存**。这类 TU 一条带
    `[check]` 的诊断都不产出，「0 告警」于是既可能是真干净、也可能是覆盖面塌了；把这种结果写进
    缓存，等于把一次偶发塌方固化成永久绿灯。故存储动作排在完成解析、`classify_run` 判为 `ok`
    之后（见 `main()`），条目里同时落 `verdict`，读取时再校验一遍。
    """

    def __init__(self, root: str, deps: dict[str, list[str]], db_argv: dict[str, list[str]],
                 tidy_version: str, config_text: str) -> None:
        self.root = root
        self.deps = deps
        self.db_argv = db_argv
        self.tidy_version = tidy_version
        self.config_text = config_text
        self.hits = 0
        self.misses = 0
        self.stored = 0
        self._compiler_versions: dict[str, str] = {}

    def _compiler_version(self, compiler: str) -> str:
        if compiler not in self._compiler_versions:
            try:
                r = subprocess.run([compiler, "--version"], capture_output=True, text=True,
                                   encoding="utf-8", errors="replace", timeout=60)
                self._compiler_versions[compiler] = (r.stdout or "")[:400]
            except (OSError, subprocess.TimeoutExpired):
                self._compiler_versions[compiler] = "unknown"
        return self._compiler_versions[compiler]

    def key_for(self, tu: str) -> str | None:
        """返回该 TU 的指纹；依赖清单里没有它时返回 None（调用方按「不可缓存」处理）。"""
        deps = self.deps.get(tu)
        if deps is None:
            return None
        argv = self.db_argv.get(tu, [])
        h = hashlib.sha256()
        for part in (CACHE_SCHEMA, self.tidy_version, self.config_text, "\x00".join(argv)):
            h.update(part.encode("utf-8", "replace"))
            h.update(b"\x00")
        h.update(self._compiler_version(argv[0] if argv else "").encode("utf-8", "replace"))
        h.update(_sha256_file(tu).encode("ascii"))
        for dep in sorted(deps):
            h.update(dep.encode("utf-8", "replace"))
            h.update(_sha256_file(dep).encode("ascii"))
        return h.hexdigest()

    def _path(self, key: str) -> str:
        return os.path.join(self.root, key[:2], key + ".json")

    def load(self, tu: str) -> str | None:
        """命中返回缓存的原始输出，未命中（或不可缓存）返回 None。"""
        key = self.key_for(tu)
        if key is None:
            return None
        try:
            with open(self._path(key), encoding="utf-8") as fh:
                payload = json.load(fh)
        except (OSError, ValueError):
            return None
        if payload.get("tu") != tu:
            return None
        # 老条目（无 verdict）与被拒存形态都不复放：`CACHE_SCHEMA` 已经让它们在指纹上落空，
        # 这一行是第二道闸，防的是「格式对但结论不是 ok」的手写 / 迁移条目。
        if payload.get("verdict") != "ok":
            return None
        self.hits += 1
        return payload.get("out", "")

    def store(self, tu: str, out: str) -> None:
        key = self.key_for(tu)
        if key is None:
            return
        path = self._path(key)
        try:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            tmp = path + ".tmp"
            with open(tmp, "w", encoding="utf-8") as fh:
                json.dump({"tu": tu, "key": key, "verdict": "ok", "out": out}, fh)
            os.replace(tmp, path)  # 原子落盘：并发分片不会读到写了一半的条目
            self.stored += 1
        except OSError as exc:
            print(f"[lint] cache: could not store {tu}: {exc}", flush=True)


def main() -> int:
    ap = argparse.ArgumentParser(description="Parallel clang-tidy runner for Aurora.")
    ap.add_argument("--build-dir", default=None,
                    help="CMake build directory containing compile_commands.json "
                         "(not needed with --self-test)")
    ap.add_argument("--emscripten", action="store_true",
                    help="the build-dir is an Emscripten build directory: first rewrite its compile "
                         "database into a form native clang-tidy can consume (wasm triple + sysroot, drop PCH), "
                         "so browser-only TUs and #ifdef AURORA_BACKEND_WASM branches enter the coverage")
    ap.add_argument("--jobs", type=int, default=0,
                    help="parallel clang-tidy processes (0 = CPU count)")
    ap.add_argument("--shard", type=parse_shard, default=None, metavar="I/N",
                    help="run only shard I of N: take [I::N] of the sorted TU list. "
                         "The CI gate uses it to spread one pass's full TU set across jobs, "
                         "shortening wall-clock without cutting coverage")
    ap.add_argument("--print-tus", action="store_true",
                    help="print the TUs selected for this shard, then exit 0 "
                         "(verify shard disjointness and union completeness; does not run tidy)")
    ap.add_argument("--checks", default=None,
                    help="override the Checks: list from .clang-tidy")
    ap.add_argument("--config", default=None,
                    help="use an alternate .clang-tidy file")
    ap.add_argument("--include", default=None,
                    help="regex; only lint TUs whose path matches")
    ap.add_argument("--tu-list", default=None, metavar="FILE",
                    help="newline-separated TU paths to lint (exact match, not a regex). "
                         "Produced by tools/check/select_lint_tus.py; every entry must exist in "
                         "the compile database, otherwise the run aborts (exit 2) instead of "
                         "silently analysing a smaller set")
    ap.add_argument("--deps", default=None, metavar="FILE",
                    help="JSON map TU -> dependency paths, used only for cache fingerprints")
    ap.add_argument("--cache-dir", default=None, metavar="DIR",
                    help="reuse per-TU results across runs: a TU whose fingerprint "
                         "(tidy/compiler version, config, argv, own content, dependencies) is "
                         "unchanged replays its previous output instead of being re-analysed. "
                         "Requires --deps; TUs missing from it are never cached")
    ap.add_argument("--exclude", default=None,
                    help="regex; skip TUs whose path matches (default: third_party/, the GL stub, "
                         "and build-dir generated glue — see lint_db.generated_exclude)")
    ap.add_argument("--fix", action="store_true",
                    help="apply clang-tidy fix-its in place (does not fail the run)")
    ap.add_argument("--fail-on", choices=["warning", "error"], default="warning",
                    help="minimum severity that counts as a failure")
    ap.add_argument("--json-out", default=None, help="write findings to this JSON file")
    ap.add_argument("--show", type=int, default=20,
                    help="how many top files to print")
    ap.add_argument("--self-test", action="store_true",
                    help="injected-mutation self validation of the accounting rules "
                         "(classify_run / store_allowed); needs no build dir and runs no tidy")
    a = ap.parse_args()

    if a.self_test:
        return run_selftest()
    if not a.build_dir:
        print("error: --build-dir is required (unless --self-test).", file=sys.stderr)
        return 2

    compile_db = os.path.join(a.build_dir, "compile_commands.json")
    if not os.path.isfile(compile_db):
        print(f"error: no compile_commands.json in {a.build_dir!r}.\n"
              f"Configure with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON.", file=sys.stderr)
        return 2
    if which("clang-tidy") is None and not a.print_tus:
        # `--print-tus` 只求清单，不动 tidy：核验分片切分时机器上未必装了工具链，
        # 而这类核验恰恰需要在门禁同源的编译库上做。
        print("error: clang-tidy not found on PATH.", file=sys.stderr)
        return 2

    mode = ""
    if a.emscripten:
        # 先重写编译库，再走完全相同的并行 / 去重 / 汇总流程——两种配置的口径必须可比。
        try:
            a.build_dir = rewrite_emscripten_db(a.build_dir)
        except RuntimeError as exc:
            print(f"error: --emscripten: {exc}", file=sys.stderr)
            return 2
        compile_db = os.path.join(a.build_dir, "compile_commands.json")
        mode = " [emscripten db]"

    include = re.compile(a.include) if a.include else None
    exclude = re.compile(a.exclude) if a.exclude else default_exclude(a.build_dir)
    tus = load_tus(compile_db, include, exclude)
    if a.tu_list:
        # 显式清单（选集脚本的产物）**逐项校验**必须落在本编译库里：清单路径与库内条目对不上时
        # 最常见的成因是「换了构建目录还拿着上一轮的清单」，而它的症状是 clang-tidy 静默少跑
        # 一批 TU 却给出绿灯。宁可当场拒跑。
        try:
            with open(a.tu_list, encoding="utf-8") as fh:
                listed = [ln.strip() for ln in fh if ln.strip()]
        except OSError as exc:
            print(f"error: cannot read --tu-list {a.tu_list!r}: {exc}", file=sys.stderr)
            return 2
        unknown = [t for t in listed if t not in set(tus)]
        if unknown:
            print(f"error: --tu-list has {len(unknown)} entries absent from this compile database "
                  f"(stale list for another build dir?); first: {unknown[:3]}", file=sys.stderr)
            return 2
        tus = sorted(set(listed))
    # 生成物排除留痕：编译库里有几条 TU 因「构建目录生成物」被剔除（口径见 lint_db.generated_exclude）。
    # 静默丢弃会让覆盖面缩水而无从察觉，故计数进汇总 JSON 并打印。
    generated_skipped = count_generated_tus(compile_db, a.build_dir)
    if generated_skipped:
        print(f"[lint] build-dir generated TUs excluded: {generated_skipped}")
    # 点名豁免（口径见 lint_db.LINT_EXEMPT_SOURCES）：同样计数留痕，不做静默丢弃。
    exempt_skipped = [t for t in tus if is_lint_exempt(t)]
    if exempt_skipped:
        tus = [t for t in tus if not is_lint_exempt(t)]
        print(f"[lint] exempt from analysis (generated build-time input): {len(exempt_skipped)} TU(s) "
              f"{[norm(t) for t in exempt_skipped]}")
    if not tus:
        if exempt_skipped:
            # 选集里只剩豁免项：本遍无待分析 TU，是合法结果而非「选集错」。产物照写（tu_count=0），
            # 让 CI 侧读到的仍是一份可自证「本遍确实跑过」的凭据，而不是「门禁没跑」。
            print("[lint] every selected TU is exempt; nothing to analyse")
        else:
            print("error: no translation units selected.", file=sys.stderr)
            return 2
    shard_desc = ""
    tu_total = len(tus)  # 切分前的全量条数：分片产物据此自证「这片是全量的哪一份」
    if a.shard and tus:
        idx, total = a.shard
        # 切分只在 sorted 清单上做一次 `tus[idx::total]`：顺序唯一确定「谁归哪片」，故同一份
        # 编译库上重复取片稳定、各片两两不相交、并集恰为全量。切片数取模而非按目录分组，是为了
        # 让相邻同目录（往往同样重）的 TU 摊到不同片上，而不是全压在同一片里。
        tus = tus[idx::total]
        shard_desc = f" [shard {idx}/{total}]"
        # 空片是环境错误不是「本片干净」：CI 矩阵若把片数调到超过 TU 数，缺片必须红。
        if not tus:
            print(f"error: shard {idx}/{total} selected 0 of the translation units.", file=sys.stderr)
            return 2
    if a.print_tus:
        print("\n".join(tus))
        return 0

    jobs = a.jobs or (os.cpu_count() or 4)
    # 门禁只对本仓库源码负责。`.clang-tidy` 的 HeaderFilterRegex 能滤掉绝大多数头文件告警，
    # 但 clang-analyzer 的 optin 检查（如 core.EnumCastOutOfRange）会对系统头报路径敏感诊断而
    # 绕过该过滤——观测到 MSVC STL 的 `xfilesystem_abi.h` 即属此类。系统头既不可修、又会随
    # 工具链升级漂移，故在计数前按「是否位于仓库根之下」再过滤一次。
    repo_root = norm(os.path.abspath(".")) + "/"

    cache = None
    if a.cache_dir:
        if not a.deps:
            print("error: --cache-dir requires --deps (per-TU dependency lists, as produced by "
                  "tools/check/select_lint_tus.py); without them a fingerprint cannot see header "
                  "changes and the cache would manufacture false greens.", file=sys.stderr)
            return 2
        try:
            with open(a.deps, encoding="utf-8") as fh:
                deps = json.load(fh)
        except (OSError, ValueError) as exc:
            print(f"error: cannot read --deps {a.deps!r}: {exc}", file=sys.stderr)
            return 2
        db_argv = {f: args for f, args, _d in load_db(compile_db)}
        tidy_bin = which("clang-tidy") or "clang-tidy"
        try:
            tidy_ver = subprocess.run([tidy_bin, "--version"], capture_output=True, text=True,
                                      encoding="utf-8", errors="replace", timeout=120).stdout
        except (OSError, subprocess.TimeoutExpired):
            tidy_ver = "unknown"
        config_text = ""
        try:
            with open(a.config or ".clang-tidy", encoding="utf-8") as fh:
                config_text = fh.read()
        except OSError:
            pass
        cache = ResultCache(a.cache_dir, deps, db_argv, tidy_ver, config_text)

    cached_out: dict[str, str] = {}
    to_run: list[str] = list(tus)
    if cache is not None:
        to_run = []
        for tu in tus:
            hit = cache.load(tu)
            if hit is None:
                cache.misses += 1
                to_run.append(tu)
            else:
                cached_out[tu] = hit
        print(f"[lint] cache: {cache.hits} hit / {cache.misses} miss "
              f"({len(cached_out)}/{len(tus)} replayed without re-analysis)", flush=True)

    # 打印**本轮总覆盖面**（含缓存复放）而不只是真跑的条数：读日志的人要判断的是
    # 「这一遍到底覆盖了几个 TU」，写 `0` 会被读成「这一遍没跑」。
    # 进度行按「每完成一个 TU 一行」输出：文件、已处理、未处理、耗时。CI 上 lint 动辄几十分钟，
    # 只打里程碑时日志长时间一片空白，超时被取消更是什么都看不到，判不清卡在哪个 TU。
    # 分母固定是本片总覆盖面（含缓存复放），否则「已处理 + 未处理」会随缓存命中数漂移。
    total_tus = len(tus)
    print(f"[lint] clang-tidy over {total_tus} translation units "
          f"({len(to_run)} analysed, {len(cached_out)} replayed), {jobs} parallel{mode}{shard_desc}",
          flush=True)
    print(f"[lint] progress: {len(cached_out)}/{total_tus} processed, "
          f"{len(to_run)} pending (one line per completed TU below)", flush=True)

    findings: dict[tuple[str, str, str], str] = {}
    # 每条告警的**首发 TU**：头文件告警会在每个包含它的 TU 里重复上报，去重后只剩一条，
    # 于是「谁把它拉进分析的」这个判因必需的信息就丢了——`clang-analyzer` 一类只有沿某条
    # 具体调用路径才会命中的检查尤其如此（复现只能从某个 TU 起手）。并发按真实完成顺序收结果，
    # 但解析一律按 sorted() 的 TU 清单走，与完成顺序无关，故「首发」= 报出它的最小路径 TU，
    # 跨轮次确定可比。
    found_by: dict[tuple[str, str, str], str] = {}
    by_area: Counter[str] = Counter()
    timeouts: list[str] = []
    # 编译失败（前端 error，无 [check] 标签）单独记账：这类 TU 一条告警都不会产出，
    # 「0 findings」于是既可能是真干净、也可能是覆盖面塌了。两者必须可区分。
    broken: dict[str, str] = {}
    # 退出码非零 / 命中崩溃原文、却又没有前端诊断的 TU：分析过程没有给出结论（被杀、abort、
    # OOM）。与 broken 分开记账——两者的处置相同（红灯、不入缓存），但成因不同，日志里必须
    # 能一眼区分「编译不过」与「根本没跑完」。判据见 classify_run。
    crashed: dict[str, str] = {}
    # 结果缺失：选中的 TU 没有拿到完成记录（worker 抛异常或结果字典缺项）。缺失绝不能按空
    # 输出归成 ok——那正是「进程被 OOM 杀死却静默计 0 findings」的假绿入口。
    missing: dict[str, str] = {}
    exit_codes: dict[str, int | None] = {}
    t0 = time.time()
    outputs: dict[str, str] = dict(cached_out)
    c_config = ""
    if any(t.endswith(".c") for t in to_run):
        # C TU 的 `-std=c++20` 语言分流：见 write_c_tu_config。
        c_config = write_c_tu_config(a.config, a.build_dir)
    if to_run:
        processed = len(cached_out)
        with ThreadPoolExecutor(max_workers=jobs) as ex:
            jobs_args = [(t, a.checks, a.build_dir, a.fix,
                          c_config if (c_config and t.endswith(".c")) else a.config) for t in to_run]
            # as_completed 而非 ex.map：后者按提交顺序逐个 yield，只要队首那个 TU 慢（或卡住），
            # 后面早已跑完的一批就一直不打印，进度看着像整个作业挂死。按真实完成顺序收，
            # 才能一直看到「刚跑完的是谁、还剩几个」，也才能从日志里定位拖慢整片的那个 TU。
            future_to_tu = {ex.submit(run_one, args): args[0] for args in jobs_args}
            for fut in as_completed(future_to_tu):
                tu = future_to_tu[fut]
                try:
                    tu, out, dt, rc = fut.result()
                except Exception as exc:  # noqa: BLE001 - worker 失联也必须落成可对账的缺失记录
                    dt = 0.0
                    rc = None
                    out = f"__MISSING__ {tu}: worker failed: {type(exc).__name__}: {exc}\n"
                outputs[tu] = out
                exit_codes[tu] = rc
                processed += 1
                # 完成行带上退出码：某个 TU 被杀时，这一行是唯一能事后对账的凭据（输出为空、
                # 0.4s 就「完成」的大 TU 在这里一目了然）。
                print(f"[lint] {processed}/{total_tus} processed, {total_tus - processed} pending | "
                      f"{dt:.1f}s | exit {rc if rc is not None else '?'} | {tu}", flush=True)
    else:
        print(f"[lint] {total_tus}/{total_tus} processed, 0 pending "
              f"(every TU replayed from cache; no analysis this run)", flush=True)
    # 解析一律按 sorted 的 TU 清单顺序进行：缓存复放与真跑的产物在此合流，故去重后记下的
    # 「首发 TU」与全量跑法同一口径（`found_by` 的跨轮次可比性依赖这一点）。
    # 每个 TU 在这里恰好拿到一个 verdict（六选一），收尾的完整性对账就是数这六格。
    verdicts: dict[str, str] = {}
    for tu in tus:
        if tu in outputs:
            out = outputs[tu]
        else:
            out = f"__MISSING__ {tu}: no completion record\n"
        verdict, detail = classify_run(out, exit_codes.get(tu))
        verdicts[tu] = verdict
        if verdict in ("timeout", "error"):
            timeouts.append(detail)
        if verdict == "missing":
            missing[tu] = detail
        for line in out.splitlines():
            m = DIAG.match(line.strip())
            if not m:
                e = FRONT_ERROR.match(line.strip())
                if e and tu not in broken:
                    loc = f"{norm(e.group(1))}:{e.group(2)}: " if e.group(1) else ""
                    broken[tu] = f"{loc}{e.group(3)}"
                continue
            path, line_no, _col, sev, msg, check = m.groups()
            np_ = norm(path)
            if exclude and exclude.search(np_):
                continue
            abs_p = np_ if os.path.isabs(np_) else norm(os.path.join(os.getcwd(), np_))
            if not abs_p.lower().startswith(repo_root.lower()):
                continue  # 仓库外（系统头 / 工具链头）诊断不计入门禁
            # keyed by (file, line, check): a header diagnostic is re-emitted in
            # every including TU, so later occurrences just refresh the message.
            if (np_, line_no, check) not in found_by:
                found_by[(np_, line_no, check)] = norm(tu)
            findings[(np_, line_no, check)] = (sev, msg)
            try:
                rel = os.path.relpath(np_).replace("\\", "/")
            except ValueError:
                # 诊断路径在另一盘符（如系统头在 C:，仓库在 D:），无法求相对路径
                rel = np_
            by_area[rel.split("/")[0] if "/" in rel else rel] += 1
        # 崩溃判定只在「一条前端诊断都没有」时成立：有 `error:` 的已按 broken 记账（成因不同、
        # 处置相同：红灯且不入缓存）。见 classify_run 的判据说明。
        if verdict == "crashed":
            crashed[tu] = detail
    if cache is not None:
        for tu in to_run:
            out = outputs.get(tu, "")
            verdict, _detail = classify_run(out, exit_codes.get(tu))
            if tu in broken or tu in crashed or tu in missing or not store_allowed(verdict):
                continue  # 编译失败 / 崩溃 / 超时 / 缺失的 TU 绝不入缓存：见 ResultCache 的类注释
            cache.store(tu, out)
        print(f"[lint] cache: stored {cache.stored}; "
              f"replayed {cache.hits} of {len(tus)} (elapsed {time.time() - t0:.0f}s)", flush=True)

    by_check = Counter(c for (_f, _l, c) in findings)
    by_file = Counter(f for (f, _l, _c) in findings)
    sev_rank = {"warning": 0, "error": 1}
    threshold = sev_rank[a.fail_on]
    blocking = sum(1 for s, _m in findings.values() if sev_rank.get(s, 0) >= threshold)

    print(f"\n[lint] elapsed {time.time() - t0:.0f}s")
    print(f"[lint] unique findings: {len(findings)}   blocking(>={a.fail_on}): {blocking}")
    if broken:
        print(f"\n[lint] FATAL: {len(broken)}/{len(tus)} translation units failed to compile "
              f"- their warnings are not tallied; this run's coverage is incomplete (do not treat as 'already clean')")
        for tu_, msg in list(broken.items())[:10]:
            print(f"    {norm(tu_)}: {msg}")
        if len(broken) > 10:
            print(f"    ... {len(broken) - 10} more TUs")
    if timeouts:
        print(f"[lint] problems: {len(timeouts)}")
        for t in timeouts[:10]:
            print("   ", t)
    if crashed:
        print(f"\n[lint] FATAL: {len(crashed)}/{len(tus)} translation units died without a verdict "
              f"(results missing: killed / crashed / out of memory) - their warnings are not tallied; "
              f"this run's coverage is incomplete (do not treat as 'already clean')")
        for tu_, msg in list(crashed.items())[:10]:
            print(f"    {norm(tu_)}: {msg}")
        if len(crashed) > 10:
            print(f"    ... {len(crashed) - 10} more TUs")
    if missing:
        print(f"\n[lint] FATAL: {len(missing)}/{len(tus)} translation units have no completion record "
              f"(results missing) - their warnings are not tallied; this run's coverage is incomplete "
              f"(do not treat as 'already clean')")
        for tu_, msg in list(missing.items())[:10]:
            print(f"    {norm(tu_)}: {msg}")
        if len(missing) > 10:
            print(f"    ... {len(missing) - 10} more TUs")
    # 逐项对账：选定的每一个 TU 恰好落进六格之一，六格相加必须等于 total。`unaccounted` 非零
    # 只可能来自「清单里的 TU 没进 verdicts」（脚本自身出错），故它是一条自检而非统计。
    verdict_counts = Counter(verdicts.values())
    accounted = sum(verdict_counts.values())
    print(f"[lint] completeness: {total_tus} selected | {len(to_run)} analysed + "
          f"{len(cached_out)} replayed | ok {verdict_counts['ok']} | broken {verdict_counts['broken']} | "
          f"crashed {verdict_counts['crashed']} | timed out {verdict_counts['timeout']} | "
          f"spawn-failed {verdict_counts['error']} | missing {verdict_counts['missing']} | "
          f"unaccounted {total_tus - accounted}")

    print("\n=== by area ===")
    for k, v in by_area.most_common():
        print(f"  {k:12} {v}")
    print("\n=== by check ===")
    for k, v in by_check.most_common():
        print(f"  {v:6}  {k}")
    print(f"\n=== top {a.show} files ===")
    for k, v in by_file.most_common(a.show):
        print(f"  {v:6}  {k}")

    if a.json_out:
        payload = {
            # 分片跑法下这份 JSON 只是**其中一片**：tu_count / unique_findings 都是片内计数，
            # 直接当全量读会低估。shard 字段把口径写进产物，聚合脚本据此判断「n 片齐了没」。
            "shard": list(a.shard) if a.shard else None,
            "tu_count": len(tus),
            "tu_total": tu_total,
            "unique_findings": len(findings),
            # 覆盖面自述：本遍显式打开的后端 / 能力开关（从编译库 argv 反推），以及因「构建目录
            # 生成物」被剔除的 TU 条数。两者都是「这一遍到底覆盖了什么」的证据，扩面作业靠它们
            # 核对 configure 没漏开关、生成物排除确实生效（口径见 BUILD_OPTIONS.md §4.5）。
            "enabled_options": detect_enabled_options(load_db(compile_db)),
            "generated_skipped": generated_skipped,
            # 点名豁免的 TU 条数：与 generated_skipped 同口径的自述项（见 lint_db.LINT_EXEMPT_SOURCES）。
            "exempt_skipped": len(exempt_skipped),
            "broken_tus": sorted([[f, m] for f, m in broken.items()]),
            # 与 broken_tus 并列：退出码非零 / 崩溃原文、但没有任何前端诊断的 TU。两栏都非空
            # 也合法（同一遍里既有编译失败又有被杀），聚合脚本必须两栏都读。
            "crashed_tus": sorted([[f, m] for f, m in crashed.items()]),
            # 与 crashed_tus 并列：没有完成记录的 TU（worker 异常 / 结果缺项），同样使覆盖面不完整。
            "missing_tus": sorted([[f, m] for f, m in missing.items()]),
            "by_check": by_check.most_common(),
            "by_file": by_file.most_common(),
            # 每条 = [文件, 行, check, severity, 消息, 首发 TU]
            "findings": sorted([list(k) + [v[0], v[1], found_by[k]] for k, v in findings.items()]),
        }
        with open(a.json_out, "w", encoding="utf-8") as fh:
            json.dump(payload, fh, indent=1)
        print(f"\n[saved] {a.json_out}")

    if a.fix:
        print("\n[lint] --fix applied; not failing the build (review the diff).")
        return 0
    # 没有结论的 TU 即便本轮 0 告警也必须红灯：绿灯的含义是「这些 TU 干净」，不是「没跑到」。
    # crashed / missing 与 broken / timeout 同格——被杀 / OOM / 缺记录同样让覆盖面不完整。
    if broken or timeouts or crashed or missing:
        return 1
    return 1 if blocking else 0


if __name__ == "__main__":
    sys.exit(main())
