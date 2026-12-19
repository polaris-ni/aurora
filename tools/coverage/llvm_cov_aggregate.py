#!/usr/bin/env python3
# ============================================================================
# llvm_cov_aggregate.py - llvm-cov export JSON -> terminal summary + CSV + HTML
# ----------------------------------------------------------------------------
# Consumed by tools/coverage/coverage_report_llvm.sh after llvm-profdata merge.
# `llvm-cov export` emits per-file line/function/region summaries; this script
# filters to src/aurora/ + include/aurora/, emits the same CSV columns and the
# same-shaped HTML table as the gcov branch (tools/coverage/gcov_aggregate.py),
# plus a terminal summary with files below the threshold.
#
# Usage:
#   python3 llvm_cov_aggregate.py <export.json> --src-root <repo> --build-dir <dir>
#       [--threshold 90] --csv coverage.csv --html coverage.html
# ============================================================================
import argparse
import csv
import html
import json
import os
import sys


def normalize(path, src_root, build_dir):
    p = path.replace("\\", "/")
    if not os.path.isabs(p):
        base = build_dir if build_dir else src_root
        p = os.path.normpath(os.path.join(base, p)).replace("\\", "/")
    return p


def in_scope(p, src_root):
    p = p.replace("\\", "/")
    root = src_root.replace("\\", "/").rstrip("/")
    return p.startswith(root + "/src/aurora/") or p.startswith(root + "/include/aurora/")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("export_json")
    ap.add_argument("--src-root", required=True)
    ap.add_argument("--build-dir", default=None)
    ap.add_argument("--threshold", type=float, default=90.0)
    ap.add_argument("--csv", default=None)
    ap.add_argument("--html", default=None)
    args = ap.parse_args()

    src_root = os.path.abspath(args.src_root).replace("\\", "/").rstrip("/")
    build_dir = os.path.abspath(args.build_dir).replace("\\", "/").rstrip("/") if args.build_dir else None

    with open(args.export_json, encoding="utf-8", errors="replace") as fh:
        doc = json.load(fh)

    by_rel = {}
    for dataset in doc.get("data", []):
        for entry in dataset.get("files", []):
            path = normalize(entry.get("filename", ""), src_root, build_dir)
            if not in_scope(path, src_root):
                continue
            summary = entry.get("summary", {}).get("lines", {})
            total = int(summary.get("count", 0))
            covered = int(summary.get("covered", 0))
            if total <= 0:
                continue
            rel = path[len(src_root) + 1:]
            prev = by_rel.get(rel)
            if prev is None or total > prev[1] or (total == prev[1] and covered > prev[0]):
                by_rel[rel] = (covered, total)

    rows = []
    for rel, (covered, total) in by_rel.items():
        pct = 100.0 * covered / total if total else 0.0
        rows.append((pct, rel, covered, total))
    rows.sort()

    overall_c = sum(r[2] for r in rows)
    overall_t = sum(r[3] for r in rows)
    overall = 100.0 * overall_c / overall_t if overall_t else 0.0

    print("=" * 62)
    print(f"Aurora line coverage (llvm-cov export, {len(rows)} source files, threshold {args.threshold:.0f}%)")
    print("=" * 62)
    print(f"Overall: {overall:.1f}%  ({overall_c}/{overall_t} executable lines)")
    low = [r for r in rows if r[0] < args.threshold]
    print(f"\nFiles below {args.threshold:.0f}% threshold ({len(low)}, ascending):")
    for pct, rel, c, t in low:
        print(f"  {pct:6.1f}%  {rel}  ({c}/{t})")

    if args.csv:
        with open(args.csv, "w", newline="", encoding="utf-8") as fh:
            w = csv.writer(fh)
            w.writerow(["coverage_pct", "covered_lines", "executable_lines", "file"])
            for pct, rel, c, t in rows:
                w.writerow([f"{pct:.1f}", c, t, rel])
        print(f"\nFull table written to: {args.csv}")

    if args.html:
        parts = ["<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>",
                 "<title>Aurora Line Coverage Report (LLVM)</title>",
                 "<style>body{font-family:monospace;margin:2rem}table{border-collapse:collapse;"
                 "width:100%}td,th{border:1px solid #ccc;padding:4px 8px;text-align:right}"
                 "td.file,th.file{text-align:left}.low{color:#b00}.ok{color:#070}</style></head><body>",
                 "<h1>Aurora Line Coverage Report (LLVM)</h1>",
                 f"<p>Overall <b>{overall:.1f}%</b> ({overall_c}/{overall_t} executable lines), "
                 f"threshold {args.threshold:.0f}%</p>",
                 "<table><tr><th class='file'>file</th><th>coverage %</th><th>covered</th>"
                 "<th>executable</th></tr>"]
        for pct, rel, c, t in rows:
            cls = "low" if pct < args.threshold else "ok"
            parts.append(f"<tr><td class='file'>{html.escape(rel)}</td>"
                         f"<td class='{cls}'>{pct:.1f}</td><td>{c}</td><td>{t}</td></tr>")
        parts.append("</table>")
        parts.append("<p>Per-line annotated HTML (when produced): coverage-html/index.html</p>")
        parts.append("</body></html>")
        with open(args.html, "w", encoding="utf-8") as fh:
            fh.write("\n".join(parts))
        print(f"HTML report written to: {args.html}")

    return 0


if __name__ == "__main__":
    sys.exit(main())