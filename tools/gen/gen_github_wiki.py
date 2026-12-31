#!/usr/bin/env python3
"""Publish codespec/derived/wiki pages to a GitHub Wiki checkout.

codespec/ in the main repository stays the authoritative source. This tool
renders the derived wiki pages into a local checkout of <repo>.wiki.git:
  - 00-index.md becomes Home.md; README.md becomes Derived-Wiki.md;
  - links between derived pages become Wiki page links;
  - links to repository files become GitHub blob URLs pinned to --repo-ref;
  - _Sidebar.md and _Footer.md are generated for navigation and contract notes.

Usage:
  python tools/gen/gen_github_wiki.py --out <wiki-checkout> [--repo-ref REF]
Exit: 0 success, 1 link/source validation failure, 2 usage/IO failure.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

MARKER = "<!-- aurora-wiki-mirror: generated from codespec/derived/wiki; do not edit in Wiki -->"
DEFAULT_REPO_SLUG = "polaris-ni/aurora"
DEFAULT_REPO_REF = "master"

PAGE_NAMES = {
    "00-index.md": "Home",
    "README.md": "Derived-Wiki",
}

LINK_RE = re.compile(r"(?<!!)\[([^\]]+)\]\(([^)\s]+)\)")
H1_RE = re.compile(r"^#\s+(.+?)\s*$", re.MULTILINE)


def page_name_for(src_name: str) -> str:
    return PAGE_NAMES.get(src_name, Path(src_name).stem)


def ordered_sources(wiki_dir: Path) -> list[Path]:
    files = {p.name: p for p in wiki_dir.glob("*.md") if p.is_file()}
    if "00-index.md" not in files:
        raise ValueError(f"missing entry page: {wiki_dir / '00-index.md'}")
    names = sorted(files)
    ordered = ["00-index.md"]
    ordered.extend(n for n in names if n not in ("00-index.md", "README.md"))
    if "README.md" in files:
        ordered.append("README.md")
    return [files[n] for n in ordered]


def page_names_for(sources: list[Path]) -> dict[str, str]:
    mapping = {p.name: page_name_for(p.name) for p in sources}
    if len(set(mapping.values())) != len(mapping):
        raise ValueError("two derived wiki source files map to the same Wiki page name")
    return mapping


def extract_title(text: str, fallback: str) -> str:
    m = H1_RE.search(text)
    return m.group(1).strip() if m else fallback


def rewrite_links(
    text: str,
    src: Path,
    wiki_dir: Path,
    repo_root: Path,
    repo_url: str,
    repo_ref: str,
    page_names: dict[str, str],
    problems: list[str],
) -> str:
    in_fence = False

    def rewrite_dest(dest: str) -> str:
        if not dest or dest.startswith(("#", "http://", "https://", "mailto:")):
            return dest
        path_part, sep, fragment = dest.partition("#")
        if not path_part:
            return dest
        target = (src.parent / path_part).resolve()
        try:
            rel_wiki = target.relative_to(wiki_dir.resolve())
        except ValueError:
            rel_wiki = None
        if rel_wiki is not None and rel_wiki.parent == Path(".") and target.suffix == ".md":
            page = page_names.get(target.name)
            if page is None:
                problems.append(f"{src.name}: link points to unknown derived page: {dest}")
                return dest
            return page + (f"#{fragment}" if sep else "")
        try:
            rel_repo = target.relative_to(repo_root.resolve()).as_posix()
        except ValueError:
            problems.append(f"{src.name}: link escapes the repository: {dest}")
            return dest
        if not target.exists():
            problems.append(f"{src.name}: link target does not exist: {dest}")
        url = f"{repo_url}/blob/{repo_ref}/{rel_repo}"
        if sep:
            url += f"#{fragment}"
        return url

    out_lines = []
    for line in text.splitlines(keepends=True):
        stripped = line.lstrip()
        if stripped.startswith("```") or stripped.startswith("~~~"):
            in_fence = not in_fence
            out_lines.append(line)
            continue
        if not in_fence:
            line = LINK_RE.sub(lambda m: f"[{m.group(1)}]({rewrite_dest(m.group(2))})", line)
        out_lines.append(line)
    return "".join(out_lines)


def render_footer(repo_url: str, repo_ref: str) -> str:
    # CJK-LITERAL: wiki-footer - generated Wiki footer text is user-facing Chinese documentation
    line = (
        f"> 本页由 [Aurora 仓库]({repo_url}) 的 `codespec/derived/wiki/` 自动同步，属于衍生物、非契约；"
        f"请到仓库内 `codespec/` 修改权威源文档（源引用：`{repo_ref}`）。\n"
    )
    return f"{MARKER}\n\n---\n\n{line}"


def render_sidebar(sources: list[Path], titles: dict[str, str], page_names: dict[str, str]) -> str:
    lines = [MARKER, "", "# Aurora Wiki", ""]
    for src in sources:
        title = titles[src.name].replace("]", "\\]")
        lines.append(f"- [{title}]({page_names[src.name]})")
    lines.append("")
    return "\n".join(lines)


def write_text(path: Path, text: str) -> None:
    with path.open("w", encoding="utf-8", newline="\n") as handle:
        handle.write(text)


def is_generated_page(path: Path) -> bool:
    try:
        first = path.read_text(encoding="utf-8").splitlines()[:1]
    except OSError:
        return False
    return bool(first) and first[0].strip() == MARKER


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Render codespec/derived/wiki into a GitHub Wiki checkout")
    ap.add_argument("--out", required=True, help="path to the cloned <repo>.wiki.git checkout")
    ap.add_argument("--repo-slug", default=DEFAULT_REPO_SLUG, help="owner/repo used for repo links")
    ap.add_argument("--repo-ref", default=DEFAULT_REPO_REF, help="branch or tag used in repository blob URLs")
    args = ap.parse_args(argv)

    repo_root = Path(__file__).resolve().parents[2]
    wiki_dir = repo_root / "codespec" / "derived" / "wiki"
    out_dir = Path(args.out).resolve()

    if not wiki_dir.is_dir():
        print(f"[FAIL] derived wiki directory missing: {wiki_dir}", file=sys.stderr)
        return 2
    if not out_dir.is_dir():
        print(f"[FAIL] output directory does not exist: {out_dir}", file=sys.stderr)
        return 2
    if out_dir == repo_root or out_dir == wiki_dir:
        print("[FAIL] refusing to write into the source repository directory", file=sys.stderr)
        return 2

    try:
        sources = ordered_sources(wiki_dir)
        page_names = page_names_for(sources)
    except ValueError as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1

    repo_url = f"https://github.com/{args.repo_slug}"
    titles: dict[str, str] = {}
    rendered: dict[str, str] = {}
    problems: list[str] = []

    for src in sources:
        original = src.read_text(encoding="utf-8")
        titles[src.name] = extract_title(original, src.stem)
        rewritten = rewrite_links(
            original,
            src,
            wiki_dir,
            repo_root,
            repo_url,
            args.repo_ref,
            page_names,
            problems,
        )
        rendered[f"{page_names[src.name]}.md"] = f"{MARKER}\n\n{rewritten.rstrip()}\n"

    rendered["_Sidebar.md"] = render_sidebar(sources, titles, page_names)
    rendered["_Footer.md"] = render_footer(repo_url, args.repo_ref)

    if problems:
        for problem in problems:
            print(f"[FAIL] {problem}", file=sys.stderr)
        return 1

    expected = set(rendered)
    for old in sorted(out_dir.glob("*.md")):
        if old.name not in expected and is_generated_page(old):
            old.unlink()

    for name, content in sorted(rendered.items()):
        write_text(out_dir / name, content)

    print(f"[OK] wrote {len(rendered)} wiki files to {out_dir} (repo-ref={args.repo_ref})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
