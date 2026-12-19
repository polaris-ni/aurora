#!/usr/bin/env python3
# ============================================================================
# prune_actions_caches.py - cap ccache generations in GitHub Actions cache
# ----------------------------------------------------------------------------
# ccache-action saves a fresh cache entry per run with a timestamped key
# (ccache-<job>-<ts>Z). GitHub Actions never deletes the superseded ones on
# its own: they pile up until the repository hits the 10 GB cache quota, and
# LRU eviction then drops whichever entries were least recently accessed -
# in practice the small macOS jobs, which go cold on the next run.
#
# This script keeps only the newest N generations per ccache key family and
# deletes the older ones through the Actions caches API. Keys that do not
# carry the ISO-8601 timestamp suffix (cargo-wgpu-*, cargo-registry-*,
# sccache/*) are never touched.
#
# Auth / target come from the standard Actions environment:
#   GITHUB_TOKEN, GITHUB_REPOSITORY, GITHUB_API_URL (default api.github.com)
#
# Usage:
#   python3 tools/ci/prune_actions_caches.py                 # dry run
#   python3 tools/ci/prune_actions_caches.py --apply         # delete old
#   python3 tools/ci/prune_actions_caches.py --keep 2 --apply
#
# Exit: 0 clean, 1 API error. Output is ASCII only.
# ============================================================================
import argparse
import json
import os
import re
import sys
import urllib.error
import urllib.request

TS_FAMILY = re.compile(r"^(ccache-.+)-(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d+)?Z)$")


def api(method, url, token, payload=None):
    data = None
    headers = {
        "Authorization": "Bearer " + token,
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "aurora-cache-prune",
    }
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=30) as resp:
        body = resp.read().decode("utf-8")
    return json.loads(body) if body else None


def list_caches(base, repo, token):
    entries = []
    page = 1
    while True:
        url = "%s/repos/%s/actions/caches?per_page=100&page=%d" % (base, repo, page)
        data = api("GET", url, token)
        batch = data.get("actions_caches", []) if data else []
        if not batch:
            break
        entries.extend(batch)
        if len(batch) < 100:
            break
        page += 1
    return entries


def plan(entries, keep):
    """Return (keep_ids, delete_entries, families) for the given generations."""
    families = {}
    for entry in entries:
        m = TS_FAMILY.match(entry["key"])
        if not m:
            continue
        families.setdefault(m.group(1), []).append(entry)
    keep_ids = set()
    delete = []
    summary = []
    for family in sorted(families):
        gens = sorted(families[family], key=lambda e: e["created_at"], reverse=True)
        for entry in gens[:keep]:
            keep_ids.add(entry["id"])
        stale = gens[keep:]
        delete.extend(stale)
        summary.append((family, len(gens), [e["key"] for e in gens[:keep]],
                        sum(e.get("size_in_bytes", 0) for e in stale)))
    return keep_ids, delete, summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--keep", type=int, default=1,
                        help="newest generations to keep per key family (default 1)")
    parser.add_argument("--apply", action="store_true",
                        help="delete superseded entries (default: dry run)")
    args = parser.parse_args()
    if args.keep < 1:
        print("--keep must be >= 1", file=sys.stderr)
        return 2

    token = os.environ.get("GITHUB_TOKEN", "")
    repo = os.environ.get("GITHUB_REPOSITORY", "")
    base = os.environ.get("GITHUB_API_URL", "https://api.github.com").rstrip("/")
    if not token or not repo:
        print("GITHUB_TOKEN and GITHUB_REPOSITORY are required", file=sys.stderr)
        return 2

    entries = list_caches(base, repo, token)
    total_bytes = sum(e.get("size_in_bytes", 0) for e in entries)
    print("caches: %d entries, %.0f MB" % (len(entries), total_bytes / 1e6))

    _, delete, summary = plan(entries, args.keep)
    reclaimed = sum(e.get("size_in_bytes", 0) for e in delete)
    for family, count, kept_keys, stale_bytes in summary:
        if count > args.keep:
            print("  %-52s generations=%d keep=%s stale=%.0f MB"
                  % (family, count, ",".join(kept_keys), stale_bytes / 1e6))

    if not delete:
        print("nothing to prune (keep=%d)" % args.keep)
        return 0

    print("stale entries: %d, reclaimable %.0f MB" % (len(delete), reclaimed / 1e6))
    if not args.apply:
        print("dry run: pass --apply to delete")
        return 0

    deleted = 0
    freed = 0
    for entry in delete:
        url = "%s/repos/%s/actions/caches/%s" % (base, repo, entry["id"])
        try:
            api("DELETE", url, token)
            deleted += 1
            freed += entry.get("size_in_bytes", 0)
            print("  deleted %s (%.0f MB)" % (entry["key"], entry.get("size_in_bytes", 0) / 1e6))
        except urllib.error.HTTPError as exc:
            # A concurrent eviction (404) is not an error for the end state.
            if exc.code == 404:
                print("  already gone %s" % entry["key"])
            else:
                raise
    print("deleted %d entries, freed %.0f MB" % (deleted, freed / 1e6))
    return 0


if __name__ == "__main__":
    sys.exit(main())