#!/usr/bin/env python3
"""check_doc_budget.py - ratchet budget for codespec documentation size.

Why: every codespec doc is read into an AI context window; a multi-hundred-KB
single file is unusable as a retrieval unit. New docs therefore get a hard
budget, and legacy oversized docs are frozen at their recorded ceiling so they
can only shrink (split first, then ratchet the ceiling down).

Scope (markdown only):
  codespec/*.md
  codespec/specification/**/*.md
  codespec/derived/**/*.md

Rules:
  BUD1  A doc without a ceiling entry must fit DEFAULT_BUDGET_BYTES (24 KiB).
        Ceilings are frozen: --update-ceilings only ratchets existing entries
        down (and prunes vanished/shrunk ones); it never grants a ceiling to
        a new oversized doc -- split the doc instead.
  BUD2  A doc with a ceiling entry must not exceed its ceiling in bytes.
  BUD3  A ceiling entry must match a current doc and must equal its size
        (stale entries fail: run --update-ceilings to ratchet down / prune).
  BUD4  The ceilings TSV must parse; ceiling values must be integers > 0.

Usage:
  python tools/check/check_doc_budget.py [--root <aurora_root>]
  python tools/check/check_doc_budget.py [--root <aurora_root>] --update-ceilings
Exit codes: 0 clean, 1 violation(s), 2 cannot scan.
"""
import argparse
import os
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8")
except (AttributeError, ValueError, OSError):
    pass

DEFAULT_BUDGET_BYTES = 24 * 1024
CEILINGS_REL = os.path.join("tools", "check", "doc_budget_ceilings.tsv")
HEADER = (
    "# Legacy oversized codespec docs: <bytes ceiling><TAB><repo-relative path>\n"
    "# Ratchet only: lower a ceiling after splitting; never raise one without review.\n"
    "# Regenerate exact ceilings with: python tools/check/check_doc_budget.py --update-ceilings\n"
)


def repo_root_of(path):
    d = os.path.dirname(os.path.abspath(path))
    while d and d != os.path.dirname(d):
        if os.path.isfile(os.path.join(d, "CMakeLists.txt")):
            return d
        d = os.path.dirname(d)
    return d


def scope_paths(repo):
    out = []
    codespec = os.path.join(repo, "codespec")
    if os.path.isdir(codespec):
        for name in sorted(os.listdir(codespec)):
            if name.endswith(".md") and os.path.isfile(os.path.join(codespec, name)):
                out.append("codespec/" + name)
    spec_dir = os.path.join(codespec, "specification")
    if os.path.isdir(spec_dir):
        for root, dirs, files in os.walk(spec_dir):
            dirs.sort()
            for name in sorted(files):
                if name.endswith(".md"):
                    out.append(os.path.relpath(os.path.join(root, name), repo).replace(os.sep, "/"))
    derived_dir = os.path.join(codespec, "derived")
    if os.path.isdir(derived_dir):
        for root, dirs, files in os.walk(derived_dir):
            dirs.sort()
            for name in sorted(files):
                if name.endswith(".md"):
                    out.append(os.path.relpath(os.path.join(root, name), repo).replace(os.sep, "/"))
    return sorted(out)


def size_of(repo, rel):
    return os.path.getsize(os.path.join(repo, *rel.split("/")))


def load_ceilings(path):
    ceilings = {}
    problems = []
    if not os.path.isfile(path):
        return ceilings, problems
    with open(path, encoding="utf-8") as handle:
        for lineno, raw in enumerate(handle, 1):
            line = raw.rstrip("\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) != 2:
                problems.append(f"BUD4 ceilings line {lineno}: expected <bytes>TAB<path>")
                continue
            raw_bytes, rel = parts[0].strip(), parts[1].strip()
            if not raw_bytes.isdigit() or int(raw_bytes) <= 0:
                problems.append(f"BUD4 ceilings line {lineno}: bad byte value '{raw_bytes}'")
                continue
            if rel in ceilings:
                problems.append(f"BUD4 ceilings line {lineno}: duplicate entry for {rel}")
                continue
            ceilings[rel] = int(raw_bytes)
    return ceilings, problems


def update_ceilings(repo, ceilings_path):
    old, problems = load_ceilings(ceilings_path)
    if problems:
        print("[FAIL] doc budget: ceilings file is malformed; fix it before ratcheting:")
        for p in problems:
            print("  " + p)
        return 1
    docs = scope_paths(repo)
    doc_set = set(docs)
    errors = []
    lines = [HEADER]
    for rel, old_ceiling in sorted(old.items()):
        if rel not in doc_set:
            continue  # prune vanished doc
        size = size_of(repo, rel)
        if size <= DEFAULT_BUDGET_BYTES:
            continue  # prune entry now within default budget
        if size > old_ceiling:
            errors.append(
                f"{rel}: grew to {size} bytes, above frozen ceiling {old_ceiling}; "
                "restore the content or split it before ratcheting"
            )
            continue
        lines.append(f"{size}\t{rel}\n")
    for rel in docs:
        if rel in old:
            continue
        size = size_of(repo, rel)
        if size > DEFAULT_BUDGET_BYTES:
            errors.append(
                f"{rel}: new oversized doc ({size} bytes > {DEFAULT_BUDGET_BYTES}); "
                "split it instead of granting a legacy ceiling"
            )
    if errors:
        print("[FAIL] doc budget: cannot ratchet ceilings:")
        for e in errors[:40]:
            print("  " + e)
        if len(errors) > 40:
            print(f"  ... and {len(errors) - 40} more")
        return 1
    parent = os.path.dirname(ceilings_path)
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(ceilings_path, "w", encoding="utf-8", newline="\n") as handle:
        handle.writelines(lines)
    listed = sum(1 for line in lines if line and not line.startswith("#"))
    print(f"[OK] wrote {CEILINGS_REL} ({listed} legacy ceilings; default budget {DEFAULT_BUDGET_BYTES} bytes)")
    return 0


def check(repo):
    ceilings_path = os.path.join(repo, CEILINGS_REL)
    ceilings, problems = load_ceilings(ceilings_path)
    docs = scope_paths(repo)
    doc_set = set(docs)
    for rel, ceiling in sorted(ceilings.items()):
        if rel not in doc_set:
            problems.append(f"BUD3 stale ceiling for missing doc: {rel} (prune with --update-ceilings)")
            continue
        size = size_of(repo, rel)
        if size > ceiling:
            problems.append(
                f"BUD2 {rel}: {size} bytes exceeds ceiling {ceiling} "
                f"(split the doc; do not raise without review)"
            )
        elif size < ceiling:
            problems.append(
                f"BUD3 {rel}: stale ceiling {ceiling} > current {size} "
                f"(ratchet down with --update-ceilings)"
            )
    for rel in docs:
        if rel in ceilings:
            continue
        size = size_of(repo, rel)
        if size > DEFAULT_BUDGET_BYTES:
            problems.append(
                f"BUD1 {rel}: {size} bytes exceeds default budget {DEFAULT_BUDGET_BYTES}; "
                "split it (legacy ceilings are frozen and never granted to new docs)"
            )
    if problems:
        print(f"[FAIL] doc budget: {len(problems)} problem(s):")
        for p in problems[:40]:
            print("  " + p)
        if len(problems) > 40:
            print(f"  ... and {len(problems) - 40} more")
        return 1
    print(f"[OK] doc budget clean: {len(docs)} docs, {len(ceilings)} legacy ceilings, "
          f"default budget {DEFAULT_BUDGET_BYTES} bytes.")
    return 0


def main():
    ap = argparse.ArgumentParser(description="Guard codespec document size budgets.")
    ap.add_argument("--root", default=None)
    ap.add_argument("--update-ceilings", action="store_true")
    args = ap.parse_args()
    repo = os.path.abspath(args.root) if args.root else repo_root_of(__file__)
    ceilings_path = os.path.join(repo, CEILINGS_REL)
    if args.update_ceilings:
        return update_ceilings(repo, ceilings_path)
    return check(repo)


if __name__ == "__main__":
    sys.exit(main())
