#!/usr/bin/env python3
# ============================================================================
# aurora_api.json schema-drift guard
# ----------------------------------------------------------------------------
# 守护「代码真实 API」与「提交的 aurora_api.json」不漂移：
#   直接调用真实构建产物 gen_api_tools（与 AuroraTools.cmake 的 aurora_api_json 目标同源），
#   以 `-` 参数取得「纯代码视角」JSON —— 该模式不做 merge，输出不含既有文件里的
#   error_codes / debug 段（二者分别由 cmake/aurora_gen_error_codes.cmake /
#   cmake/aurora_gen_debug_api.cmake 在 configure 阶段维护），
#   因此比对范围是生成器自己负责的 widgets / enums 两段与它发射的顶层非条目块；error_codes / debug
#   两段由各自生成器维护、仅在写文件时合并进来，故从提交侧键集里剔除后再比。
#
# 比对项：
#   1) widgets 的 type 集合（新增控件未刷新 json / 已删控件仍在 json 残留）；
#   2) 每个共同 type 的属性键集合（单一 props 表：props[].name）；
#   3) enums 的名称集合；
#   4) 顶层非条目块（theme_tokens / accessor_rules / layout_rules / state_patterns …）：两侧键集相同，
#      且代码侧每一枚都须在 NON_ENTRY_BLOCKS 里登记 —— 生成器新发一块而本脚本视而不见即红。
#   任一项差集非空 → 非零退出并打印缺失 / 多余明细。
#
# 为什么不自己解析 C++ 源码提取类型清单：
#   生成器经 WidgetRegistry 运行时反射 + 各 widget 的 serializeProps 提取，手写解析器
#   必然与生成器口径漂移（三方漂移）。复用构建产物是零漂移的唯一可靠做法。
#
# 前提：须先构建 gen_api_tools（与 check_gen_api_merge 同前提，CI 必须先 build 再跑该用例）。
#
# Usage:
#   python tools/check/check_api_schema_sync.py <build_dir> [repo_root]
#   (build_dir defaults to "build"; repo_root defaults to the repo root where the script lives)
# ============================================================================
import json
import os
import subprocess
import sys


def repo_root_of(path):
    """Walk up to find the repo root containing CMakeLists.txt (still resolves correctly when the
    script lives under tools/check/)."""
    d = os.path.dirname(os.path.abspath(path))
    while d and d != os.path.dirname(d):
        if os.path.isfile(os.path.join(d, "CMakeLists.txt")):
            return d
        d = os.path.dirname(d)
    return d


def prop_keys(widget):
    """Collect the property-key set of one widget entry (symmetric on both sides).

    属性面是单一权威表 props（对象数组，键序 = 描述符声明序 + 布局公共条目）。
    """
    keys = set()
    props = widget.get("props")
    if isinstance(props, list):
        for entry in props:
            if isinstance(entry, dict):
                name = entry.get("name")
                if name:
                    keys.add(name)
            elif isinstance(entry, str):  # 兼容旧格式（名字列表）
                keys.add(entry)
    keys.discard(None)
    return keys


def widget_map(api):
    """type -> property-key set."""
    out = {}
    for widget in api.get("widgets", []) or []:
        if not isinstance(widget, dict):
            continue
        name = widget.get("type")
        if name:
            out[name] = prop_keys(widget)
    return out


def enum_names(api):
    """Enum name set (compat with both dict entries and bare strings)."""
    out = set()
    for item in api.get("enums", []) or []:
        if isinstance(item, dict):
            name = item.get("name")
        else:
            name = item
        if name:
            out.add(name)
    return out


# Top-level sections holding the per-widget / per-enum tables (compared item by item above).
ENTRY_TABLES = frozenset({"widgets", "enums"})

# Top-level sections the generator itself owns and that are NOT per-widget / per-enum tables.
# Registered on purpose: the guard compares the top-level key set as well, so a new block emitted by
# the generator but missing here (or missing from the committed json) goes red instead of being
# silently ignored. `theme_tokens` / `accessor_rules` carry the machine-readable token vocabulary and
# the accessor naming rules; both are derived from tables in the headers, never hand-copied.
NON_ENTRY_BLOCKS = frozenset(
    {
        "library",
        "include",
        "alias",
        "language",
        "layout_rules",
        "state_patterns",
        "theme_tokens",
        "accessor_rules",
        "perf",
    }
)

# Sections maintained by configure-phase scripts (cmake/aurora_gen_error_codes.cmake /
# aurora_gen_debug_api.cmake) and merged into the committed file only: the pure code view
# (`gen_api_tools -`) never carries them.
MERGE_ONLY_BLOCKS = frozenset({"error_codes", "debug"})


def top_level_sections(api, *, drop_merge_only):
    """Top-level key set, with the two merge-only sections excluded from the committed side.

    Entry tables (`widgets` / `enums`) are compared field by field elsewhere; here they only need to be
    present on both sides, so they are counted as part of the same set.
    """
    names = set(api.keys())
    if drop_merge_only:
        names -= MERGE_ONLY_BLOCKS
    return names


def resolve_exe(build_dir, name):
    """Resolve a built tool executable under *build_dir*, accounting for multi-config
    generators (Visual Studio / Xcode) that place outputs under build_dir/<CONFIG>/
    (e.g. build/Release/gen_api_tools.exe). Falls back to the single-config layout
    where the executable sits directly under build_dir (build/gen_api_tools)."""
    suffix = ".exe" if os.name == "nt" else ""
    base = name + suffix
    candidates = [os.path.join(build_dir, base)]
    if os.name == "nt":
        for cfg in ("Release", "Debug", "RelWithDebInfo", "MinSizeRel"):
            candidates.append(os.path.join(build_dir, cfg, base))
    for path in candidates:
        if os.path.isfile(path):
            return path
    return candidates[0]


def main() -> int:
    repo = sys.argv[2] if len(sys.argv) > 2 else repo_root_of(__file__)
    build = sys.argv[1] if len(sys.argv) > 1 else "build"
    build_abs = build if os.path.isabs(build) else os.path.join(repo, build)

    # Cross-platform executable name: build artifacts carry a .exe suffix on Windows, but not on
    # other platforms (Linux/macOS). resolve_exe also handles multi-config generators
    # (Visual Studio / Xcode) that place the executable under build_dir/<CONFIG>/.
    gen_api = resolve_exe(build_abs, "gen_api_tools")

    if not os.path.isfile(gen_api):
        print(f"[FAIL] gen_api_tools not found: {gen_api}")
        print("       Build it first: cmake --build <build_dir> --target gen_api_tools")
        print("       (this guard shares the same prerequisite as check_gen_api_merge)")
        return 2

    # `-` => pure code view: no merge of existing error_codes / debug sections, JSON to stdout.
    # encoding="utf-8": gen_api emits UTF-8 JSON; on Windows text=True would otherwise decode
    # with the system locale (GBK) and crash with UnicodeDecodeError inside the reader thread.
    proc = subprocess.run(
        [gen_api, "-"], cwd=repo, capture_output=True, text=True, encoding="utf-8", errors="replace"
    )
    if proc.returncode != 0:
        print(f"[FAIL] gen_api_tools exited {proc.returncode}")
        if proc.stderr:
            print(proc.stderr.strip())
        return 2
    try:
        fresh = json.loads(proc.stdout)
    except json.JSONDecodeError as exc:
        print(f"[FAIL] gen_api_tools output is not valid JSON: {exc}")
        return 2

    api_path = os.path.join(repo, "aurora_api.json")
    try:
        with open(api_path, encoding="utf-8") as handle:
            committed = json.load(handle)
    except (OSError, json.JSONDecodeError) as exc:
        print(f"[FAIL] cannot read {api_path}: {exc}")
        return 2

    fresh_widgets, committed_widgets = widget_map(fresh), widget_map(committed)
    problems = []

    missing = sorted(set(fresh_widgets) - set(committed_widgets))
    extra = sorted(set(committed_widgets) - set(fresh_widgets))
    if missing:
        problems.append(
            "widgets in code but missing from aurora_api.json (run --target aurora_api_json):\n      "
            + ", ".join(missing)
        )
    if extra:
        problems.append(
            "widgets in aurora_api.json but no longer in code (stale entries):\n      "
            + ", ".join(extra)
        )

    for name in sorted(set(fresh_widgets) & set(committed_widgets)):
        lost = sorted(fresh_widgets[name] - committed_widgets[name])
        gained = sorted(committed_widgets[name] - fresh_widgets[name])
        if lost:
            problems.append(f"widget '{name}': property keys missing from json: {', '.join(lost)}")
        if gained:
            problems.append(f"widget '{name}': property keys stale in json: {', '.join(gained)}")

    fresh_enums, committed_enums = enum_names(fresh), enum_names(committed)
    enum_missing = sorted(fresh_enums - committed_enums)
    enum_extra = sorted(committed_enums - fresh_enums)
    if enum_missing:
        problems.append(f"enums missing from json: {', '.join(enum_missing)}")
    if enum_extra:
        problems.append(f"enums stale in json: {', '.join(enum_extra)}")

    # 比对项 4：顶层非条目块。两侧键集必须相同，且代码侧每一枚都须已登记进 NON_ENTRY_BLOCKS ——
    # 「生成器新发一块而门禁视而不见」正是本项要堵的口子（登记与生成同批，漏登记即红）。
    fresh_sections = top_level_sections(fresh, drop_merge_only=False)
    committed_sections = top_level_sections(committed, drop_merge_only=True)
    section_missing = sorted(fresh_sections - committed_sections)
    section_extra = sorted(committed_sections - fresh_sections)
    if section_missing:
        problems.append(
            "top-level blocks emitted by the generator but missing from aurora_api.json "
            f"(run --target aurora_api_json): {', '.join(section_missing)}"
        )
    if section_extra:
        problems.append(
            f"top-level blocks stale in aurora_api.json (no longer emitted): {', '.join(section_extra)}"
        )
    unregistered = sorted(fresh_sections - NON_ENTRY_BLOCKS - ENTRY_TABLES)
    if unregistered:
        problems.append(
            "top-level blocks emitted by the generator but not registered in this guard's "
            f"NON_ENTRY_BLOCKS: {', '.join(unregistered)}"
        )

    if problems:
        print("[FAIL] aurora_api.json is out of sync with the current public API:")
        for item in problems:
            print(f"  - {item}")
        print(f"\n  widgets: code={len(fresh_widgets)} json={len(committed_widgets)}"
              f" | enums: code={len(fresh_enums)} json={len(committed_enums)}"
              f" | top-level: code={len(fresh_sections)} json={len(committed_sections)}")
        print("  Fix: cmake --build <build_dir> --target aurora_api_json")
        print("       (a new non-entry block must also be added to NON_ENTRY_BLOCKS in this script)")
        return 1

    print(f"[OK] aurora_api.json in sync: {len(fresh_widgets)} widget types, "
          f"{len(fresh_enums)} enums, {len(fresh_sections)} top-level blocks.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
