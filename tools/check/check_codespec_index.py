#!/usr/bin/env python3
"""check_codespec_index.py - guard freshness and structure of the AI-readable index.

Guards:
  IDX1  codespec/INDEX.json and root llms.txt exist and match the generator output
        byte-for-byte (re-run tools/gen/gen_codespec_index.py --write to refresh).
        llms.txt stays a thin entry map (<= 6144 bytes): it must link every core
        doc, every main specification entry and the derived-wiki entrance;
        split parts and per-page details stay in INDEX.json.
  IDX2  INDEX.json schema is 1, doc entries are unique, and every scoped doc
        (top-level codespec/*.md, codespec/specification/**/*.md, codespec/derived/**/*.md)
        has an entry.
  IDX3  Heading anchors are unique inside each doc; numbered headings carry anchors.
  IDX4  Every requirement target points at an indexed doc and (when non-empty)
        at an anchor that exists in that doc.

Usage:
  python tools/check/check_codespec_index.py [repo_root]
Exit codes: 0 clean, 1 violation(s), 2 cannot scan.
"""
import importlib.util
import json
import os
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8")
except (AttributeError, ValueError, OSError):
    pass


def repo_root_of(path):
    d = os.path.dirname(os.path.abspath(path))
    while d and d != os.path.dirname(d):
        if os.path.isfile(os.path.join(d, "CMakeLists.txt")):
            return d
        d = os.path.dirname(d)
    return d


def load_generator(repo):
    gen_path = os.path.join(repo, "tools", "gen", "gen_codespec_index.py")
    spec = importlib.util.spec_from_file_location("gen_codespec_index", gen_path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    repo = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else repo_root_of(__file__)
    problems = []
    gen = load_generator(repo)

    expected = gen.targets(repo)
    _index_obj, expected_index_text, expected_llms_text = expected

    index_path = os.path.join(repo, "codespec", "INDEX.json")
    llms_path = os.path.join(repo, "llms.txt")
    if not os.path.isfile(index_path):
        print("[FAIL] IDX1 codespec/INDEX.json missing")
        return 1
    if not os.path.isfile(llms_path):
        print("[FAIL] IDX1 llms.txt missing")
        return 1
    with open(index_path, encoding="utf-8") as handle:
        actual_index_text = handle.read()
    with open(llms_path, encoding="utf-8") as handle:
        actual_llms_text = handle.read()
    if actual_index_text != expected_index_text:
        problems.append("IDX1 codespec/INDEX.json is stale; run tools/gen/gen_codespec_index.py --write")
    if actual_llms_text != expected_llms_text:
        problems.append("IDX1 llms.txt is stale; run tools/gen/gen_codespec_index.py --write")

    try:
        index = json.loads(actual_index_text)
    except ValueError as exc:
        print(f"[FAIL] IDX2 codespec/INDEX.json is not valid JSON: {exc}")
        return 1
    if index.get("schema") != 1:
        problems.append("IDX2 INDEX.json schema must be 1")
    docs = index.get("docs")
    if not isinstance(docs, list) or not docs:
        problems.append("IDX2 INDEX.json has no docs array")
        docs = []
    paths = [d.get("path") for d in docs]
    if len(paths) != len(set(paths)):
        problems.append("IDX2 duplicate doc paths in INDEX.json")
    top, specs, derived = gen.collect_paths(repo)
    scope = top + specs + derived
    missing = [p for p in scope if p not in set(paths)]
    if missing:
        problems.append(f"IDX2 docs missing from INDEX.json: {', '.join(missing[:5])}")
    extra = [p for p in paths if p not in set(scope)]
    if extra:
        problems.append(f"IDX2 INDEX.json lists unknown docs: {', '.join(extra[:5])}")

    anchors_by_doc = {}
    for doc in docs:
        path = doc.get("path", "<missing>")
        headings = doc.get("headings") or []
        anchors = [h.get("anchor") for h in headings]
        anchors_by_doc[path] = {a for a in anchors if a}
        if len(anchors) != len(set(anchors)):
            problems.append(f"IDX3 duplicate heading anchors in {path}")
        for heading in headings:
            if heading.get("number") and not heading.get("anchor"):
                problems.append(f"IDX3 numbered heading without anchor in {path}: {heading.get('text')}")

    requirements = index.get("requirements")
    if not isinstance(requirements, dict) or not requirements:
        problems.append("IDX4 requirements map is empty")
    else:
        for req_id, targets in requirements.items():
            if not gen.REQ_RE.fullmatch(req_id):
                problems.append(f"IDX4 malformed requirement id: {req_id}")
                continue
            for target in targets:
                tpath = target.get("path")
                tanchor = target.get("anchor")
                if tpath not in anchors_by_doc:
                    problems.append(f"IDX4 {req_id} target not indexed: {tpath}")
                elif tanchor and tanchor not in anchors_by_doc[tpath]:
                    problems.append(f"IDX4 {req_id} anchor missing in {tpath}: {tanchor}")

    # IDX1 llms.txt structure: H1 first line + thin entry map checks.
    if not actual_llms_text.startswith("# Aurora\n"):
        problems.append("IDX1 llms.txt must start with '# Aurora'")
    llms_bytes = len(actual_llms_text.encode("utf-8"))
    if llms_bytes > 6144:
        problems.append(f"IDX1 llms.txt is {llms_bytes} bytes; keep it a thin entry map <= 6144 bytes")
    required_llms = list(top) + [p for p in specs if p.count("/") == 2]
    required_llms += ["codespec/derived/wiki/README.md", "codespec/derived/wiki/00-index.md"]
    for path in required_llms:
        token = f"]({path})"
        if token not in actual_llms_text:
            problems.append(f"IDX1 llms.txt does not link entry doc: {path}")
    for path in scope:
        target = os.path.join(repo, *path.split("/"))
        if not os.path.isfile(target):
            problems.append(f"IDX1 indexed doc target missing on disk: {path}")

    if problems:
        print(f"[FAIL] codespec index: {len(problems)} problem(s):")
        for p in problems[:40]:
            print("  " + p)
        if len(problems) > 40:
            print(f"  ... and {len(problems) - 40} more")
        return 1
    print(f"[OK] codespec index clean: {len(docs)} docs, {len(requirements or {})} requirement targets.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
