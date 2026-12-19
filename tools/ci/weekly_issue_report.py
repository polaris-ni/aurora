#!/usr/bin/env python3
# ============================================================================
# weekly_issue_report.py - failure visibility for the weekly full matrix.
# ----------------------------------------------------------------------------
# Reads the current weekly workflow run's jobs from the GitHub REST API, groups
# failed jobs by branch (caller job names are `weekly (<branch>) / <leg>`), and
# for every scheduled branch:
#   - failure / timed_out -> ensure the `weekly-ci` label exists, then create
#     or update (and reopen) one issue for that branch;
#   - all green -> close the open issue for that branch;
#   - branch deleted -> close the open issue for that branch with a note.
# `cancelled` runs do not report. Output is ASCII only.
#
# Env: GITHUB_TOKEN, GITHUB_REPOSITORY, RUN_ID, RUN_ATTEMPT, BRANCHES_JSON
# (branches scheduled this run), EXISTING_BRANCHES_JSON (master + every
# remote dev-* branch), WEEKLY_RESULT (needs.weekly.result).
# ============================================================================
import json
import os
import re
import sys
import urllib.error
import urllib.request

API = "https://api.github.com"
LABEL = "weekly-ci"
PREFIX_RE = re.compile(r"^weekly \(([^)]+)\)\s*/\s*(.+)$")
PARENT_RE = re.compile(r"^weekly \(([^)]+)\)$")
BRANCH_MARK_RE = re.compile(r"<!--\s*weekly-ci-branch:\s*(.+?)\s*-->")
FAILED_CONCLUSIONS = {"failure", "timed_out"}


def require_env(name):
    value = os.environ.get(name, "").strip()
    if not value:
        raise SystemExit("missing required env: " + name)
    return value


TOKEN = require_env("GITHUB_TOKEN")
REPO = require_env("GITHUB_REPOSITORY")
RUN_ID = require_env("RUN_ID")
RUN_ATTEMPT = os.environ.get("RUN_ATTEMPT", "1")
WEEKLY_RESULT = os.environ.get("WEEKLY_RESULT", "")
BRANCHES = json.loads(require_env("BRANCHES_JSON"))
EXISTING_BRANCHES = json.loads(require_env("EXISTING_BRANCHES_JSON"))


def api(method, path, body=None):
    data = None
    headers = {
        "Authorization": "Bearer " + TOKEN,
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "aurora-weekly-report",
    }
    if body is not None:
        data = json.dumps(body).encode("utf-8")
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(API + path, method=method, data=data, headers=headers)
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            raw = resp.read()
            return resp.status, (json.loads(raw.decode("utf-8")) if raw else None)
    except urllib.error.HTTPError as exc:
        raw = exc.read()
        try:
            parsed = json.loads(raw.decode("utf-8")) if raw else None
        except ValueError:
            parsed = None
        return exc.code, parsed


def paged(path_base):
    items = []
    page = 1
    sep = "&" if "?" in path_base else "?"
    while True:
        status, data = api("GET", f"{path_base}{sep}per_page=100&page={page}")
        if status != 200 or not isinstance(data, list):
            raise SystemExit(f"GET {path_base} failed: HTTP {status}")
        items.extend(data)
        if len(data) < 100:
            return items
        page += 1


def list_run_jobs():
    status, run = api("GET", f"/repos/{REPO}/actions/runs/{RUN_ID}")
    if status != 200 or not isinstance(run, dict):
        raise SystemExit(f"GET run {RUN_ID} failed: HTTP {status}")
    jobs = []
    page = 1
    while True:
        status, data = api(
            "GET",
            f"/repos/{REPO}/actions/runs/{RUN_ID}/jobs?per_page=100&filter=latest&page={page}",
        )
        if status != 200 or not isinstance(data, dict):
            raise SystemExit(f"GET run jobs failed: HTTP {status}")
        batch = data.get("jobs", [])
        jobs.extend(batch)
        if len(batch) < 100:
            break
        page += 1
    return run, jobs


def ensure_label():
    status, _ = api("GET", f"/repos/{REPO}/labels/{LABEL}")
    if status == 200:
        return
    if status != 404:
        print(f"label lookup returned HTTP {status}; trying create")
    status, _ = api(
        "POST",
        f"/repos/{REPO}/labels",
        {"name": LABEL, "color": "d93f0b", "description": "Weekly full-matrix failures on dev-* branches"},
    )
    if status not in (201, 422):
        raise SystemExit(f"create label failed: HTTP {status}")


def failed_step_text(job):
    steps = job.get("steps") or []
    for step in steps:
        if step.get("conclusion") in FAILED_CONCLUSIONS:
            return step.get("name", "?")
    return "?"


def issue_branch(issue):
    body = issue.get("body") or ""
    match = BRANCH_MARK_RE.search(body)
    if match:
        return match.group(1).strip()
    title = issue.get("title") or ""
    prefix = "[weekly-ci] "
    if title.startswith(prefix):
        rest = title[len(prefix):]
        marker = " "
        # Title form: [weekly-ci] <branch> <CJK suffix>; branch never contains spaces.
        if marker in rest:
            return rest.split(marker, 1)[0]
    return None


def find_issue(issues, branch):
    for issue in issues:
        if "pull_request" in issue:
            continue
        if issue_branch(issue) == branch:
            return issue
    return None


def main():
    if WEEKLY_RESULT == "cancelled":
        print("weekly matrix was cancelled; no issue updates")
        return 0
    if not BRANCHES:
        print("no branches scheduled; nothing to report")
        return 0

    run, jobs = list_run_jobs()
    run_url = run.get("html_url") or f"https://github.com/{REPO}/actions/runs/{RUN_ID}"

    failed_by_branch = {}
    parent_failed = set()
    for job in jobs:
        name = job.get("name") or ""
        match = PREFIX_RE.match(name)
        if match:
            branch, leg = match.group(1), match.group(2)
            if job.get("conclusion") in FAILED_CONCLUSIONS:
                failed_by_branch.setdefault(branch, []).append((leg, job))
            continue
        parent = PARENT_RE.match(name)
        if parent and job.get("conclusion") in FAILED_CONCLUSIONS:
            parent_failed.add(parent.group(1))

    existing_issues = [i for i in paged(f"/repos/{REPO}/issues?state=all&labels={LABEL}") if "pull_request" not in i]
    label_ready = False
    existing_set = set(EXISTING_BRANCHES)

    for branch in BRANCHES:
        failed = failed_by_branch.get(branch, [])
        branch_failed = bool(failed) or branch in parent_failed
        issue = find_issue(existing_issues, branch)

        if branch_failed:
            if not label_ready:
                ensure_label()
                label_ready = True
            lines = [
                f"<!-- weekly-ci-branch: {branch} -->",
                f"Weekly full matrix failed for branch `{branch}`.",
                "",
                f"- Run: {run_url} (attempt {RUN_ATTEMPT})",
                "- Failed jobs:",
            ]
            if failed:
                for leg, job in failed:
                    step = failed_step_text(job)
                    url = job.get("html_url") or run_url
                    lines.append(f"  - `{leg}` (first failed step: `{step}`) - {url}")
            else:
                lines.append("  - reusable workflow call failed before leaf jobs reported")
            body = "\n".join(lines) + "\n"
            # CJK-LITERAL: ci-issue-title - weekly failure issue title shown in the repository issue list
            title = f"[weekly-ci] {branch} 全量矩阵失败"  # CJK-LITERAL: ci-issue-title - issue list title
            if issue is None:
                status, created = api(
                    "POST",
                    f"/repos/{REPO}/issues",
                    {"title": title, "body": body, "labels": [LABEL]},
                )
                if status != 201:
                    print(f"create issue for {branch} failed: HTTP {status} {created}")
                else:
                    print(f"opened issue #{created.get('number')} for {branch}")
                    existing_issues.append(created)
            else:
                status, updated = api(
                    "PATCH",
                    f"/repos/{REPO}/issues/{issue['number']}",
                    {"title": title, "body": body, "state": "open", "labels": [LABEL]},
                )
                if status != 200:
                    print(f"update issue #{issue['number']} for {branch} failed: HTTP {status} {updated}")
                else:
                    print(f"updated issue #{updated.get('number')} for {branch}")
                    issue.update(updated)
            continue

        if issue is not None and issue.get("state") == "open":
            # CJK-LITERAL: ci-issue-comment - recovery comment shown in the issue thread
            comment = f"全量矩阵已恢复全绿：{run_url}（attempt {RUN_ATTEMPT}），自动关闭。"  # CJK-LITERAL: ci-issue-comment - recovery comment
            status, _ = api("POST", f"/repos/{REPO}/issues/{issue['number']}/comments", {"body": comment})
            if status != 201:
                print(f"comment on issue #{issue['number']} failed: HTTP {status}")
            status, closed = api("PATCH", f"/repos/{REPO}/issues/{issue['number']}", {"state": "closed"})
            if status != 200:
                print(f"close issue #{issue['number']} failed: HTTP {status}")
            else:
                print(f"closed issue #{issue['number']} for {branch} (green)")
                issue.update(closed)

    for issue in existing_issues:
        if issue.get("state") != "open":
            continue
        branch = issue_branch(issue)
        if not branch or branch in existing_set:
            continue
        # CJK-LITERAL: ci-issue-comment - deleted-branch comment shown in the issue thread
        comment = f"分支已不存在：{branch}，自动关闭。"  # CJK-LITERAL: ci-issue-comment - deleted-branch comment
        status, _ = api("POST", f"/repos/{REPO}/issues/{issue['number']}/comments", {"body": comment})
        if status != 201:
            print(f"comment on issue #{issue['number']} failed: HTTP {status}")
        status, _ = api("PATCH", f"/repos/{REPO}/issues/{issue['number']}", {"state": "closed"})
        if status != 200:
            print(f"close deleted-branch issue #{issue['number']} failed: HTTP {status}")
        else:
            print(f"closed issue #{issue['number']} for deleted branch {branch}")
    return 0


if __name__ == "__main__":
    sys.exit(main())