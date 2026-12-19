#!/usr/bin/env python3
# ============================================================================
# build_baseline.py - build/test timing baseline (observability, not a gate)
# ----------------------------------------------------------------------------
# Parses Ninja and CTest logs from a build directory and prints a timing
# snapshot for manual regression comparison (never fails the build):
#
#   1) .ninja_log          -> per-edge compile durations: summary (edge count,
#                             wall clock, aggregate edge time, effective
#                             parallelism), a duration histogram (exposes I/O
#                             contention tails such as the PCH-era 10-39s
#                             spikes), and the top-N slowest edges. The wall
#                             clock is the span between the first edge start and
#                             the last edge end in the log (exact for the fresh
#                             build directories CI uses; on a reused log the span
#                             covers every edge still present, i.e. a superset).
#   2) Testing/Temporary/LastTest.log
#                          -> per-test ctest durations: summary + top-N slowest
#                             tests (the parallel-ctest critical path).
#   3) ccache              -> `ccache --show-stats --verbose` counters: hits /
#                             misses / hit rate / cache size vs. max size / PCH
#                             rejects. Separating "cache miss" from "slower
#                             compile" is the point: one leg was measured at
#                             24.4 min and 48.0 min on consecutive pushes.
#
# Exit code: always 0 (observability only; missing logs are reported, not fatal).
#
# Usage:
#   python tools/check/build_baseline.py                     # build/ defaults
#   python tools/check/build_baseline.py --build-dir build-msvc --top 20
#   python tools/check/build_baseline.py --json baseline.json --wall-seconds 493.5
# ============================================================================
import argparse
import json
import os
import re
import shutil
import subprocess
import sys


# ---------------------------------------------------------------------------
# .ninja_log parsing
# ---------------------------------------------------------------------------

def parse_ninja_log(path):
    """Parse .ninja_log lines into (output_path, start_ms, end_ms) tuples + unit scale.

    Format (ninja log v5/v6): a "# ninja log vN" header, then whitespace-
    separated records `start end mtime output cmd_hash`. The log is append-
    across-builds and compacted by ninja on exit, so entries may span more
    than one build. start/end are milliseconds (start/end magnitudes are far
    below epoch-ms, so only relative durations are meaningful; detect a
    hypothetical microsecond-scale log by magnitude).
    """
    edges = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            fields = line.split()
            if len(fields) < 5:
                continue
            try:
                start, end = int(fields[0]), int(fields[1])
            except ValueError:
                continue
            if end <= start:
                continue
            edges.append((" ".join(fields[3:-1]), start, end))

    if not edges:
        return [], 1e3

    # Unit guard: treat anomalously large timestamps as microseconds.
    scale = 1e6 if max(e[2] for e in edges) > 10_000_000_000_000 else 1e3
    return edges, scale


def histogram(durations):
    """Bucket durations (seconds) into fixed ranges that make contention tails
    (10s+ edges) visually obvious next to the sub-second majority."""
    bounds = [0.25, 0.5, 1.0, 2.0, 5.0, 10.0, float("inf")]
    labels = ["0-0.25s", "0.25-0.5s", "0.5-1s", "1-2s", "2-5s", "5-10s", "10s+"]
    counts = [0] * len(labels)
    for d in durations:
        for i, b in enumerate(bounds):
            if d < b:
                counts[i] += 1
                break
    return labels, counts


def report_ninja_log(path, top_n, wall_override=None):
    raw_edges, scale = parse_ninja_log(path)
    if not raw_edges:
        print(f"[ninja] {path}: no usable edges")
        return None

    edges = [(out, (end - start) / scale) for out, start, end in raw_edges]
    durations = [d for _, d in edges]
    total = sum(durations)
    ordered = sorted(edges, key=lambda e: e[1], reverse=True)
    span = (max(end for _, _, end in raw_edges) - min(start for _, start, _ in raw_edges)) / scale
    wall = float(wall_override) if wall_override is not None else span
    wall_source = "external" if wall_override is not None else "ninja_log_span"

    print(f"[ninja] {path}")
    print(f"  compile edges    : {len(edges)}")
    print(f"  edge time total  : {total:.1f}s (approx. compile CPU work)")
    p95 = sorted(durations)[int(len(durations) * 0.95) - 1 if len(durations) >= 20 else len(durations) - 1]
    print(f"  p95 single edge  : {p95:.2f}s   slowest edge: {ordered[0][1]:.2f}s")
    parallelism = f"; effective parallelism {total / wall:.1f}x" if wall > 0 else ""
    print(f"  wall clock       : {wall:.1f}s ({wall_source}){parallelism}")

    labels, counts = histogram(durations)
    print("  duration spread  :")
    for label, count in zip(labels, counts):
        if count:
            print(f"    {label:>10s} : {count}")

    print(f"  top-{top_n} slowest edges:")
    for out, d in ordered[:top_n]:
        print(f"    {d:8.2f}s  {out}")
    return {
        "edges": len(edges),
        "total_edge_seconds": round(total, 2),
        "p95_edge_seconds": round(p95, 3),
        "wall_seconds": round(wall, 2),
        "wall_source": wall_source,
        "effective_parallelism": round(total / wall, 2) if wall > 0 else None,
        "histogram": dict(zip(labels, counts)),
        "top": [{"seconds": round(d, 2), "output": out} for out, d in ordered[:top_n]],
    }


# ---------------------------------------------------------------------------
# ctest LastTest.log parsing
# ---------------------------------------------------------------------------

_TEST_NAME = re.compile(r"^\s*\d+/\d+\s+Testing:\s+(.+)$")
# Time line comes both with the "N/M" prefix (ctest stdout style) and without
# it (LastTest.log on this ctest version); accept either.
_TEST_TIME = re.compile(r"^\s*(?:\d+/\d+\s+)?Test\s+[Tt]ime\s*=\s*([0-9.]+)\s*sec")


def parse_ctest_log(path):
    """Parse ctest's Testing/Temporary/LastTest.log into (test_name, seconds)."""
    tests, current = [], None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = _TEST_NAME.match(line)
            if m:
                current = m.group(1).strip()
                continue
            m = _TEST_TIME.match(line)
            if m and current is not None:
                tests.append((current, float(m.group(1))))
                current = None
    return tests


def report_ctest_log(path, top_n):
    tests = parse_ctest_log(path)
    if not tests:
        print(f"[ctest] {path}: no usable entries")
        return None

    total = sum(t for _, t in tests)
    ordered = sorted(tests, key=lambda e: e[1], reverse=True)
    print(f"[ctest] {path}")
    print(f"  test count       : {len(tests)}")
    print(f"  serial time total: {total:.1f}s (critical path after parallelising ~= the slowest test)")
    print(f"  top-{top_n} slowest tests:")
    for name, t in ordered[:top_n]:
        print(f"    {t:8.2f}s  {name}")
    return {
        "tests": len(tests),
        "total_serial_seconds": round(total, 2),
        "top": [{"seconds": t, "name": name} for name, t in ordered[:top_n]],
    }


# ---------------------------------------------------------------------------
# ccache counters
# ---------------------------------------------------------------------------

def _ccache_int(text, pattern):
    match = re.search(pattern, text, re.MULTILINE)
    return int(match.group(1)) if match else None


def report_ccache():
    """Parse `ccache --show-stats --verbose` into hit/miss/size counters.

    Rationale for keeping this next to the edge timings: on this repo a single
    leg measured 24.4 min and 48.0 min on consecutive pushes with the same
    commit shape - that difference is cache residency, not compiler speed. The
    PCH-reject counter is reported separately because "could not use
    precompiled header" is the documented GCC-consumer failure mode.
    """
    program = shutil.which("ccache")
    if not program:
        print("[ccache] not on PATH (skipped)")
        return None

    try:
        proc = subprocess.run([program, "--show-stats", "--verbose"],
                              capture_output=True, text=True, timeout=120, check=False)
    except (OSError, subprocess.SubprocessError) as exc:
        print(f"[ccache] {program}: cannot read stats ({exc})")
        return None

    text = proc.stdout or ""
    if proc.returncode != 0 and not text:
        print(f"[ccache] {program}: --show-stats exited {proc.returncode} (skipped)")
        return None

    hits = _ccache_int(text, r"^\s+Hits:\s+(\d+)")
    misses = _ccache_int(text, r"^\s+Misses:\s+(\d+)")
    cacheable = _ccache_int(text, r"^Cacheable calls:\s+(\d+)")
    pch_rejects = _ccache_int(text, r"Could not use precompiled header:\s+(\d+)")
    size_match = re.search(r"Cache size \(GB\):\s+([0-9.]+)\s*/\s+([0-9.]+)", text)
    cache_gb = float(size_match.group(1)) if size_match else None
    max_gb = float(size_match.group(2)) if size_match else None
    directory = re.search(r"^Cache directory:\s+(.+)$", text, re.MULTILINE)
    total = (hits + misses) if hits is not None and misses is not None else None
    hit_rate = (hits / total) if total else None

    def fmt(value, spec):
        return "-" if value is None else spec.format(value)

    print(f"[ccache] {program}")
    print(f"  hits {fmt(hits, '{:d}')}  misses {fmt(misses, '{:d}')}"
          f"  hit rate {fmt(None if hit_rate is None else hit_rate * 100, '{:.1f}')}%"
          f"  (cacheable calls {fmt(cacheable, '{:d}')})")
    print(f"  cache size {fmt(cache_gb, '{:.2f}')} / {fmt(max_gb, '{:.2f}')} GB"
          f"  pch rejects {fmt(pch_rejects, '{:d}')}")
    return {
        "program": program,
        "cache_dir": directory.group(1).strip() if directory else None,
        "hits": hits,
        "misses": misses,
        "cacheable_calls": cacheable,
        "hit_rate": round(hit_rate, 4) if hit_rate is not None else None,
        "cache_size_gb": cache_gb,
        "max_size_gb": max_gb,
        "pch_uncacheable": pch_rejects,
    }


# ---------------------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(description="Build/test timing baseline (observability, not a gate)")
    parser.add_argument("--build-dir", default="build", help="CMake build directory (default: build)")
    parser.add_argument("--top", type=int, default=15, help="Number of slowest edges/tests to list (default: 15)")
    parser.add_argument("--ninja-log", default=None, help="Path to .ninja_log (default: <build-dir>/.ninja_log)")
    parser.add_argument("--ctest-log", default=None,
                        help="Path to ctest LastTest.log (default: <build-dir>/Testing/Temporary/LastTest.log)")
    parser.add_argument("--json", default=None, help="Also write the summary as JSON to this path")
    parser.add_argument("--wall-seconds", type=float, default=None,
                        help="Externally measured build wall time (default: span of .ninja_log edges)")
    parser.add_argument("--no-ccache", action="store_true", help="Skip the ccache counters section")
    args = parser.parse_args()

    ninja_path = args.ninja_log or os.path.join(args.build_dir, ".ninja_log")
    ctest_path = args.ctest_log or os.path.join(args.build_dir, "Testing", "Temporary", "LastTest.log")

    result = {}
    ninja_report = None
    if os.path.isfile(ninja_path):
        ninja_report = report_ninja_log(ninja_path, args.top, args.wall_seconds)
        if ninja_report:
            result["ninja"] = ninja_report
    else:
        print(f"[ninja] {ninja_path}: not found (skipped)")

    print()
    if os.path.isfile(ctest_path):
        result["ctest"] = report_ctest_log(ctest_path, args.top)
    else:
        print(f"[ctest] {ctest_path}: not found (skipped; run ctest once to produce it)")

    print()
    if not args.no_ccache:
        ccache_report = report_ccache()
        if ccache_report:
            result["ccache"] = ccache_report

    # The wall block is what ci_time_report.py aggregates across legs; keep it
    # populated even when the .ninja_log is missing but an external value was given.
    wall_seconds = args.wall_seconds
    wall_source = "external"
    if wall_seconds is None and ninja_report:
        wall_seconds = ninja_report.get("wall_seconds")
        wall_source = ninja_report.get("wall_source", "ninja_log_span")
    if wall_seconds is not None:
        result["wall"] = {"seconds": round(wall_seconds, 2), "source": wall_source}

    if args.json and result:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)
        print(f"\nJSON baseline written: {args.json}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
