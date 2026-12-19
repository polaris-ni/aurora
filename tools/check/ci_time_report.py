#!/usr/bin/env python3
# ============================================================================
# ci_time_report.py - per-leg CI timing roll-up (observability, never fails)
# ----------------------------------------------------------------------------
# Reads the build-timing-* artifacts of one workflow run (each holding a
# build-baseline.json written by build_baseline.py) and prints one table:
#
#   leg | wall s | edges | edge-seconds | p95 s | ccache hit% | cache GB
#
# plus the matrix p50/p90 against the documented budget (single leg <= 35 min,
# matrix p50 <= 40 min; see codespec/ARCHITECTURE.md 14.4). The budget line is
# informational only: runner jitter (the same leg measured 24.4 min and 48.0 min
# on two consecutive pushes) would turn a hard threshold into a permanent false
# red, so this script never gates.
#
# Exit code: always 0 (observability only; missing directory / broken JSON are
# reported as one line each, not as failures).
#
# Usage:
#   python tools/check/ci_time_report.py --dir timing
#   python tools/check/ci_time_report.py --dir timing --summary "$GITHUB_STEP_SUMMARY"
#   python tools/check/ci_time_report.py --dir timing --json timing-rollup.json
# ============================================================================
import argparse
import json
import os
import sys

BUDGET_LEG_MINUTES = 35.0
BUDGET_P50_MINUTES = 40.0


def find_baselines(root):
    """Yield (leg_name, path) for every build-baseline.json under root.

    Actions' download-artifact with a pattern materialises one directory per
    artifact: <root>/build-timing-<leg>/build-baseline.json (or, when the
    uploaded paths kept their build/ prefix, .../build/build-baseline.json).
    """
    for dirpath, _dirnames, filenames in os.walk(root):
        if "build-baseline.json" not in filenames:
            continue
        name = os.path.basename(os.path.normpath(dirpath))
        if name == "build":  # nested build/ directory: use its parent artifact dir
            name = os.path.basename(os.path.normpath(os.path.dirname(dirpath)))
        if name.startswith("build-timing-"):
            name = name[len("build-timing-"):]
        yield name, os.path.join(dirpath, "build-baseline.json")


def load_rows(root):
    rows = []
    for leg, path in sorted(find_baselines(root)):
        try:
            with open(path, encoding="utf-8") as handle:
                data = json.load(handle)
        except (OSError, ValueError) as exc:
            print(f"[warn] {leg}: unreadable baseline ({exc})")
            continue
        ninja = data.get("ninja") or {}
        ccache = data.get("ccache") or {}
        wall = data.get("wall") or {}
        seconds = wall.get("seconds")
        if seconds is None:
            seconds = ninja.get("wall_seconds")
        rows.append({
            "leg": leg,
            "wall_seconds": seconds,
            "edges": ninja.get("edges"),
            "edge_seconds": ninja.get("total_edge_seconds"),
            "p95": ninja.get("p95_edge_seconds"),
            "hit_rate": ccache.get("hit_rate"),
            "cache_gb": ccache.get("cache_size_gb"),
        })
    return rows


def percentile(values, fraction):
    """Nearest-rank percentile over a small sample (matches build_baseline.py)."""
    ordered = sorted(values)
    if not ordered:
        return None
    index = max(0, min(len(ordered) - 1, int(round(fraction * (len(ordered) - 1)))))
    return ordered[index]


def fmt(value, spec="{:.1f}", dash="-"):
    return dash if value is None else spec.format(value)


def render(rows):
    lines = []
    lines.append("| leg | wall (min) | edges | edge-seconds | p95 (s) | ccache hit% | cache (GB) |")
    lines.append("|:---|---:|---:|---:|---:|---:|---:|")
    for row in rows:
        wall_min = None if row["wall_seconds"] is None else row["wall_seconds"] / 60.0
        hit_pct = None if row["hit_rate"] is None else row["hit_rate"] * 100.0
        lines.append("| {leg} | {wall} | {edges} | {edge_s} | {p95} | {hit} | {size} |".format(
            leg=row["leg"],
            wall=fmt(wall_min),
            edges=fmt(row["edges"], "{:d}"),
            edge_s=fmt(row["edge_seconds"], "{:.0f}"),
            p95=fmt(row["p95"], "{:.2f}"),
            hit=fmt(hit_pct, "{:.1f}"),
            size=fmt(row["cache_gb"], "{:.2f}"),
        ))
    return lines


def budget_lines(rows):
    walls = [r["wall_seconds"] for r in rows if r["wall_seconds"]]
    if not walls:
        return ["budget: no wall-clock data (single leg <= 35 min, matrix p50 <= 40 min)"]
    minutes = [w / 60.0 for w in walls]
    p50 = percentile(minutes, 0.50)
    p90 = percentile(minutes, 0.90)
    worst = max(minutes)
    # ASCII markers only: this text ends up in a GITHUB_STEP_SUMMARY block that may
    # be inspected by the same tooling as the gates (ASCII-only output rule).
    leg_state = "OK" if worst <= BUDGET_LEG_MINUTES else "OVER"
    p50_state = "OK" if p50 <= BUDGET_P50_MINUTES else "OVER"
    return [
        "budget (observational, never red): single leg <= {:.0f} min, matrix p50 <= {:.0f} min".format(
            BUDGET_LEG_MINUTES, BUDGET_P50_MINUTES),
        "  slowest leg {:5.1f} min [{}]   p50 {:5.1f} min [{}]   p90 {:5.1f} min   legs {}".format(
            worst, leg_state, p50, p50_state, p90, len(minutes)),
    ]


def main():
    parser = argparse.ArgumentParser(description="Per-leg CI timing roll-up (observability, not a gate)")
    parser.add_argument("--dir", required=True, help="Directory holding build-timing-* artifacts")
    parser.add_argument("--summary", default=None, help="Append the markdown table to this file (GITHUB_STEP_SUMMARY)")
    parser.add_argument("--json", default=None, help="Also write the roll-up as JSON to this path")
    args = parser.parse_args()

    if not os.path.isdir(args.dir):
        print(f"[timing] {args.dir}: not found (skipped)")
        return 0

    rows = load_rows(args.dir)
    if not rows:
        print(f"[timing] {args.dir}: no build-baseline.json found (skipped)")
        return 0

    table = render(rows)
    budget = budget_lines(rows)
    text = "\n".join(table + [""] + budget)

    print(text)
    if args.summary:
        with open(args.summary, "a", encoding="utf-8") as handle:
            handle.write("\n### CI timing roll-up (per leg)\n\n")
            handle.write("\n".join(table))
            handle.write("\n\n")
            handle.write("\n".join(budget))
            handle.write("\n")

    if args.json:
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump({"legs": rows}, handle, ensure_ascii=False, indent=2)
        print(f"\nJSON roll-up written: {args.json}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
