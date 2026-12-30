#!/usr/bin/env python3
"""gen_codespec_index.py - build the machine-readable codespec index and llms.txt.

Outputs (both are GENERATED files, never edit by hand):
  codespec/INDEX.json  Structured catalog of the authoritative docs:
                       per-doc title, bytes, estimated tokens, heading anchors,
                       SPEC.* requirement reverse map. Machine backend only:
                       query it with grep/scripts; do not read it linearly.
  llms.txt             Thin repository-root entry map for external LLM tools
                       (llmstxt.org convention): one screen of core docs, main
                       specification entries and the derived-wiki entrance.
                       Split parts and per-page details stay in INDEX.json or
                       the human chapter directory.

Usage:
  python tools/gen/gen_codespec_index.py [--root <aurora_root>] [--write]
  python tools/gen/gen_codespec_index.py [--root <aurora_root>] --check
"""
import argparse
import json
import math
import os
import re
import sys

# Windows console defaults to cp1252/GBK; diagnostics may contain CJK doc paths.
try:
    sys.stdout.reconfigure(encoding="utf-8")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8")
except (AttributeError, ValueError, OSError):
    pass

HEADING_RE = re.compile(r"^(#{1,6})\s+(.*)$")
FENCE_RE = re.compile(r"^\s*(```|~~~)")
NUM_PREFIX_RE = re.compile(r"^(\d+(?:\.\d+)*)[\s、.]+")  # CJK-LITERAL: doc-note
REQ_RE = re.compile(r"SPEC\.[A-Z0-9-]+(?:\.[A-Z0-9-]+)+\.\d{3}")

TOP_DOC_ORDER = [
    "codespec/SPECIFICATIONS.md",
    "codespec/ARCHITECTURE.md",
    "codespec/CODING_STANDARDS.md",
    "codespec/CONCEPTS.md",
    "codespec/GUIDELINE.md",
    "codespec/BUILD_OPTIONS.md",
    "codespec/ERROR_CATALOG.md",
]

DOC_NOTES = {
    "codespec/SPECIFICATIONS.md": "总纲、设计原则、特性清单（需求 ID 体系）与文档导航",  # CJK-LITERAL: doc-note
    "codespec/ARCHITECTURE.md": "分层、运行时、模块映射、数据流、渲染、性能、不变量、测试与 CI 架构",  # CJK-LITERAL: doc-note
    "codespec/CODING_STANDARDS.md": "错误处理、命名、注释、字面量、测试写法、提交规范与 AI 友好性",  # CJK-LITERAL: doc-note
    "codespec/CONCEPTS.md": "核心概念、状态作用域决策树、React / Flutter / Qt 概念对照",  # CJK-LITERAL: doc-note
    "codespec/GUIDELINE.md": "复制即用配方集",  # CJK-LITERAL: doc-note
    "codespec/BUILD_OPTIONS.md": "全部 CMake 开关、feature 宏、缓存变量、环境变量、安装与 find_package",  # CJK-LITERAL: doc-note
    "codespec/ERROR_CATALOG.md": "错误码全量清单（由 errors.toml 生成）",  # CJK-LITERAL: doc-note
    "codespec/specification/01-core.md": "core/：几何、错误与结果、诊断、日志、线程池、JSON、au TODO",  # CJK-LITERAL: doc-note
    "codespec/specification/02-state.md": "state/：信号、派生、副作用、订阅生命周期、异步、资源、依赖图与撤销",  # CJK-LITERAL: doc-note
    "codespec/specification/03-layout-render.md": "layout/render/image/media：布局协议、Flex/Grid、Painter、字体、Surface、音频图",  # CJK-LITERAL: doc-note
    "codespec/specification/04-widget.md": "widget/ui：控件基契约、自描述、控件清单、可定制性",  # CJK-LITERAL: doc-note
    "codespec/specification/05-event-navigation.md": "event/animation/navigation：事件、命中、焦点、手势、动画、页面栈",  # CJK-LITERAL: doc-note
    "codespec/specification/06-app-platform.md": "app/window/preferences/storage/perf/debug 章节目录（正文拆分卷在 06-app-platform/，按主题检索）",  # CJK-LITERAL: doc-note
    "codespec/specification/07-environment-modifier.md": "environment/theming/i18n/modifier：环境、窗口装饰、主题、国际化、Modifier",  # CJK-LITERAL: doc-note
    "codespec/specification/08-tooling.md": "序列化/代码生成、控件树检查、Inspector、MCP/CLI/LSP、测试原语、日志",  # CJK-LITERAL: doc-note
    "codespec/specification/09-cli.md": "cli/：声明表驱动的 argv 解析、usage/help/schema 派生",  # CJK-LITERAL: doc-note
    "codespec/specification/10-asset.md": "asset/：逻辑路径、清单 schema、AUPK v1、生命周期缓存、热重载、适配器、工具",  # CJK-LITERAL: doc-note
}


def slugify(text):
    """GitHub-style anchor slug (identical to tools/check/check_codespec_xref.py)."""
    text = text.strip().lower()
    text = re.sub(r"[^\w\u4e00-\u9fff\- ]", "", text)
    return text.replace(" ", "-")


def token_estimate(byte_count):
    """Rough token estimate: ceil(utf8_bytes / 3). Ordering/budget signal only."""
    return int(math.ceil(byte_count / 3.0))


def read_doc(path):
    with open(path, encoding="utf-8") as handle:
        text = handle.read()
    return text.replace("\r\n", "\n").replace("\r", "\n")


def parse_doc(rel, text):
    lines = text.split("\n")
    byte_count = len(text.encode("utf-8"))
    title = os.path.splitext(os.path.basename(rel))[0]
    headings = []
    requirements = []
    seen_anchors = {}
    in_fence = False
    fence = ""
    current_anchor = ""
    for lineno, line in enumerate(lines, start=1):
        m = FENCE_RE.match(line)
        if m:
            if not in_fence:
                in_fence, fence = True, m.group(1)
                continue
            if m.group(1) == fence:
                in_fence, fence = False, ""
                continue
        if in_fence:
            continue
        hm = HEADING_RE.match(line)
        if hm:
            level = len(hm.group(1))
            raw = hm.group(2).strip()
            if level == 1 and title == os.path.splitext(os.path.basename(rel))[0]:
                title = raw
            num = NUM_PREFIX_RE.match(raw)
            base = slugify(raw)
            count = seen_anchors.get(base, 0)
            seen_anchors[base] = count + 1
            anchor = base if count == 0 else f"{base}-{count}"
            if level >= 2:
                headings.append({
                    "level": level,
                    "number": num.group(1) if num else None,
                    "text": raw,
                    "anchor": anchor,
                    "line": lineno,
                })
                current_anchor = anchor
            continue
        for req in REQ_RE.findall(line):
            requirements.append({"id": req, "anchor": current_anchor})
    req_ids = sorted({r["id"] for r in requirements})
    return {
        "path": rel,
        "title": title,
        "bytes": byte_count,
        "tokens_estimate": token_estimate(byte_count),
        "lines": len(lines),
        "requirements": req_ids,
        "headings": headings,
        "_req_occurrences": requirements,
    }


def _spec_sort_key(rel):
    """Natural order so 'foo.md' precedes split siblings 'foo-2.md'."""
    m = re.match(r"^(.*?)(?:-(\d+))?\.md$", rel)
    if not m:
        return (rel, 0)
    return (m.group(1), int(m.group(2)) if m.group(2) else 1)


def collect_paths(repo):
    codespec = os.path.join(repo, "codespec")
    top = []
    if os.path.isdir(codespec):
        for name in sorted(os.listdir(codespec)):
            if name.endswith(".md") and os.path.isfile(os.path.join(codespec, name)):
                top.append("codespec/" + name)
    ordered = [p for p in TOP_DOC_ORDER if p in top] + [p for p in top if p not in TOP_DOC_ORDER]
    specs = []
    spec_dir = os.path.join(codespec, "specification")
    if os.path.isdir(spec_dir):
        for root, dirs, files in os.walk(spec_dir):
            dirs.sort()
            for name in sorted(files):
                if name.endswith(".md"):
                    rel = os.path.relpath(os.path.join(root, name), repo).replace(os.sep, "/")
                    specs.append(rel)
    specs.sort(key=_spec_sort_key)
    derived = []
    derived_dir = os.path.join(codespec, "derived")
    if os.path.isdir(derived_dir):
        for root, dirs, files in os.walk(derived_dir):
            dirs.sort()
            for name in sorted(files):
                if name.endswith(".md"):
                    rel = os.path.relpath(os.path.join(root, name), repo).replace(os.sep, "/")
                    derived.append(rel)
    return ordered, specs, derived


def build_index(repo):
    top, specs, derived = collect_paths(repo)
    entries = []
    requirements = {}
    for category, paths in (("core", top), ("specification", specs), ("derived", derived)):
        for rel in paths:
            full = os.path.join(repo, *rel.split("/"))
            doc = parse_doc(rel, read_doc(full))
            occurrences = doc.pop("_req_occurrences")
            for occ in occurrences:
                requirements.setdefault(occ["id"], [])
                item = {"path": rel, "anchor": occ["anchor"]}
                if item not in requirements[occ["id"]]:
                    requirements[occ["id"]].append(item)
            doc["category"] = category
            entries.append(doc)
    requirements = {k: sorted(v, key=lambda x: (x["path"], x["anchor"])) for k, v in sorted(requirements.items())}
    total_bytes = sum(e["bytes"] for e in entries)
    index = {
        "schema": 1,
        "generated_by": "tools/gen/gen_codespec_index.py",
        "note": "GENERATED FILE - do not edit by hand; run: python tools/gen/gen_codespec_index.py --write",
        "token_estimate": "ceil(utf8_bytes / 3); rough ordering signal only",
        "total_bytes": total_bytes,
        "total_tokens_estimate": sum(e["tokens_estimate"] for e in entries),
        "docs": entries,
        "requirements": requirements,
    }
    return index


def render_index(index):
    return json.dumps(index, ensure_ascii=False, indent=2) + "\n"


def render_llms(index):
    out = []
    out.append("# Aurora")
    out.append("")
    out.append("> Aurora 是 C++20 跨平台 AI-first GUI 库：声明式 + 响应式 + 概念可枚举，纯软件栅格渲染。codespec/ 是仓库内唯一权威文档源；本文件与 codespec/INDEX.json 由 tools/gen/gen_codespec_index.py 生成，禁止手改。")  # CJK-LITERAL: doc-note
    out.append("")
    out.append("Machine-readable catalog (headings, anchors, token cost, requirement map): [codespec/INDEX.json](codespec/INDEX.json). Machine backend only: query with grep/scripts, do not read linearly.")
    out.append("")
    out.append("## Search first (ripgrep)")
    out.append("")
    out.append("- Requirements: `rg -n \"SPEC\\.[A-Z0-9.-]+\\.[0-9]{3}\" codespec`")
    out.append("- Headings: `rg -n \"^#{2,6} .*<keyword>\" codespec`")
    out.append("- Full text: `rg -n \"<keyword>\" codespec` then Read the matched file/anchor")
    out.append("")
    by_cat = {"core": [], "specification": [], "derived": []}
    for doc in index["docs"]:
        by_cat.setdefault(doc["category"], []).append(doc)
    out.append("## Core docs")
    out.append("")
    for doc in by_cat["core"]:
        note = DOC_NOTES.get(doc["path"], "")
        out.append(f"- [{doc['title']}]({doc['path']}): {note} (~{doc['tokens_estimate']} tokens)")
    out.append("")
    out.append("## Specifications")
    out.append("")
    for doc in by_cat["specification"]:
        if doc["path"].count("/") != 2:
            continue  # thin map: only main spec entries, split parts stay in INDEX.json
        note = DOC_NOTES.get(doc["path"], "")
        out.append(f"- [{doc['title']}]({doc['path']}): {note} (~{doc['tokens_estimate']} tokens)")
    out.append("")
    if by_cat.get("derived"):
        out.append("## Derived wiki (LLM-compiled, non-contract)")
        out.append("")
        for doc in by_cat["derived"]:
            if doc["path"] not in ("codespec/derived/wiki/README.md", "codespec/derived/wiki/00-index.md"):
                continue
            note = "衍生物，非契约；按需从 00-index 进入，以权威源文档为准"  # CJK-LITERAL: doc-note
            out.append(f"- [{doc['title']}]({doc['path']}): {note}")
        out.append("")
    out.append("## Optional")
    out.append("")
    out.append("- [AGENTS.md](AGENTS.md): 仓库级硬规则、构建/测试命令与门禁路由")  # CJK-LITERAL: doc-note
    out.append("")
    return "\n".join(out)


def targets(repo):
    index = build_index(repo)
    index_text = render_index(index)
    llms_text = render_llms(index)
    return index, index_text, llms_text


def check(repo):
    index_path = os.path.join(repo, "codespec", "INDEX.json")
    llms_path = os.path.join(repo, "llms.txt")
    _index, index_text, llms_text = targets(repo)
    problems = []
    if not os.path.isfile(index_path):
        problems.append("codespec/INDEX.json missing; run tools/gen/gen_codespec_index.py --write")
    else:
        with open(index_path, encoding="utf-8") as handle:
            if handle.read() != index_text:
                problems.append("codespec/INDEX.json is stale; regenerate with tools/gen/gen_codespec_index.py --write")
    if not os.path.isfile(llms_path):
        problems.append("llms.txt missing; run tools/gen/gen_codespec_index.py --write")
    else:
        with open(llms_path, encoding="utf-8") as handle:
            if handle.read() != llms_text:
                problems.append("llms.txt is stale; regenerate with tools/gen/gen_codespec_index.py --write")
    if problems:
        for p in problems:
            print("[FAIL] " + p)
        return 1
    print(f"[OK] codespec index fresh: {len(_index['docs'])} docs, "
          f"{len(_index['requirements'])} requirements indexed.")
    return 0


def write(repo):
    index, index_text, llms_text = targets(repo)
    index_path = os.path.join(repo, "codespec", "INDEX.json")
    llms_path = os.path.join(repo, "llms.txt")
    with open(index_path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(index_text)
    with open(llms_path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(llms_text)
    print(f"[OK] wrote codespec/INDEX.json ({len(index['docs'])} docs, "
          f"{index['total_tokens_estimate']} est. tokens) and llms.txt")
    return 0


def repo_root_of(path):
    d = os.path.dirname(os.path.abspath(path))
    while d and d != os.path.dirname(d):
        if os.path.isfile(os.path.join(d, "CMakeLists.txt")):
            return d
        d = os.path.dirname(d)
    return d


def main():
    ap = argparse.ArgumentParser(description="Generate codespec/INDEX.json and root llms.txt.")
    ap.add_argument("--root", default=None)
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--write", action="store_true", help="write generated files (default)")
    mode.add_argument("--check", action="store_true", help="verify generated files are fresh")
    args = ap.parse_args()
    repo = os.path.abspath(args.root) if args.root else repo_root_of(__file__)
    if args.check:
        return check(repo)
    return write(repo)


if __name__ == "__main__":
    sys.exit(main())
