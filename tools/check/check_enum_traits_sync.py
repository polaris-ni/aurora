#!/usr/bin/env python3
"""Static gate: enum registration, flags domain, KeyCode and removed-symbol checks.

Zero third-party dependencies. Every diagnostic is ASCII (non-ASCII bytes are escaped).
"""

from __future__ import annotations

import os
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

EXEMPT_ENUMS = {
    "SpringSimulation::Regime": "include/aurora/animation/spring.h",
    "TimelineSpec::Kind": "include/aurora/animation/timeline.h",
    "AudioParam::EventKind": "include/aurora/media/audio.h",
    "AudioContext::GraphCommand::Kind": "include/aurora/media/audio.h",
    "Modifier::TransformOpKind": "include/aurora/modifier/modifier.h",
    "net::http::MultipartWriter::Stage": "include/aurora/net/http_multipart.h",
    "ReorderableList::DragState": "include/aurora/widget/reorderable_list.h",
    "detail::SimdLevel": "include/aurora/render/detail/painter_simd.h",
    "detail::ContrastTier": "include/aurora/theming/detail/contrast_audit.h",
    "detail::ScrollbarAxis": "include/aurora/widget/detail/scrollbar.h",
    "detail::ScrollbarPointerAction": "include/aurora/widget/detail/scrollbar.h",
    "detail::SourceNode::NodeRole": "include/aurora/state/detail/reactor.h",
    "render::detail::LineBreakClass": "include/aurora/render/line_break.h",
}

REMOVED_JSON_FUNCTIONS = [
    "text_align_to_json", "json_to_text_align",
    "text_direction_to_json", "json_to_text_direction",
    "text_overflow_to_json", "json_to_text_overflow",
    "font_weight_to_json", "json_to_font_weight",
    "font_style_to_json", "json_to_font_style",
    "text_decoration_to_json", "json_to_text_decoration",
    "main_axis_size_to_json", "json_to_main_axis_size",
    "snap_alignment_to_json", "json_to_snap_alignment",
    "main_axis_alignment_to_json", "json_to_main_axis_alignment",
    "cross_axis_alignment_to_json", "json_to_cross_axis_alignment",
    "stack_fit_to_json", "json_to_stack_fit",
    "box_fit_to_json", "json_to_box_fit",
    "overflow_strategy_to_json", "json_to_overflow_strategy",
    "button_variant_to_json", "json_to_button_variant",
    "button_size_tier_to_json", "json_to_button_size_tier",
    "orientation_to_json", "json_to_orientation",
    "mode_to_json", "mode_from_json",
    "legend_position_to_json", "json_to_legend_position",
]

CODEGEN_REMOVED = [
    "enum_type_for_key",
    "emit_font_weight",
    "emit_text_decoration",
    "same_ignore_case",
    "identifier_shaped",
]

PROP_CODEC_COUNTS = {
    "include/aurora/widget/props.h": 15,
    "include/aurora/widget/button.h": 2,
    "include/aurora/widget/divider.h": 1,
    "include/aurora/webview/web_view.h": 1,
    "include/aurora/widget/drawer.h": 1,
    "include/aurora/widget/splitter.h": 1,
    "include/aurora/widget/toast.h": 1,
}

FLAGS_ENUMS = {"TextDecoration", "ClipboardEventKind", "AccessibilityAction", "ModifierKey"}
EXPECTED_TOTAL_ENUMS = 167
EXPECTED_PUBLIC_ENUMS = 154
EXPECTED_HANDWRITTEN_PUBLIC = 150
EXPECTED_EXEMPT = 13
EXPECTED_KNOWN_KEYS = 52
EXPECTED_PROP_CODECS = 22
EXPECTED_KEYCODE_MEMBERS = 102

IDENT_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
NUMBER_RE = re.compile(r"(?:0[xX][0-9A-Fa-f']+|0[bB][01']+|[0-9][0-9']*)(?:[uUlL]+)?")


def ascii_text(value: str) -> str:
    return value.encode("ascii", "backslashreplace").decode("ascii")


def strip_comments(src: str, keep_strings: bool = False) -> str:
    """Replace comments with spaces keeping newlines; optionally blank string/char literals."""
    out = []
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            while i < n and src[i] != "\n":
                out.append(" ")
                i += 1
            continue
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            out.append("  ")
            i += 2
            while i < n and not (src[i] == "*" and i + 1 < n and src[i + 1] == "/"):
                out.append("\n" if src[i] == "\n" else " ")
                i += 1
            if i < n:
                out.append("  ")
                i += 2
            continue
        if c == '"':
            # Raw string literal: R"delim(...)delim"
            if i > 0 and src[i - 1] == "R" and (i < 2 or not (src[i - 2].isalnum() or src[i - 2] == "_")):
                j = i + 1
                while j < n and src[j] != "(":
                    j += 1
                if j < n:
                    delim = ")" + src[i + 1:j] + '"'
                    k = src.find(delim, j + 1)
                    end = n if k < 0 else k + len(delim)
                    chunk = src[i - 1:end]
                    if keep_strings:
                        out.append(chunk)
                    else:
                        out.append("".join("\n" if ch == "\n" else " " for ch in chunk))
                    i = end
                    continue
            j = i + 1
            while j < n:
                if src[j] == "\\" and j + 1 < n:
                    j += 2
                    continue
                if src[j] == '"':
                    j += 1
                    break
                j += 1
            chunk = src[i:j]
            if keep_strings:
                out.append(chunk)
            else:
                out.append("".join("\n" if ch == "\n" else " " for ch in chunk))
            i = j
            continue
        if c == "'":
            j = i + 1
            while j < n:
                if src[j] == "\\" and j + 1 < n:
                    j += 2
                    continue
                if src[j] == "'":
                    j += 1
                    break
                j += 1
            chunk = src[i:j]
            if keep_strings:
                out.append(chunk)
            else:
                out.append("".join("\n" if ch == "\n" else " " for ch in chunk))
            i = j
            continue
        out.append(c)
        i += 1
    return "".join(out)


@dataclass
class EnumInfo:
    name: str
    rel: str
    header: str
    condition: tuple[str, ...]
    public: bool
    members: list[str]
    exprs: list[list[str]] = field(default_factory=list)
    in_class: bool = False
    namespace_path: str = ""


@dataclass
class MacroInfo:
    name: str
    is_flags: bool
    type_arg: str
    members: list[str]
    source: str
    condition: tuple[str, ...]
    namespace_path: str
    class_depth: int
    line: int


@dataclass
class ParseResult:
    enums: list[EnumInfo]
    macros: list[MacroInfo]
    errors: list[str]


def tokenize(clean: str) -> list[tuple[str, int]]:
    tokens: list[tuple[str, int]] = []
    for lineno, line in enumerate(clean.split("\n")):
        if line.lstrip().startswith("#"):
            continue
        i = 0
        n = len(line)
        while i < n:
            c = line[i]
            if c.isspace():
                i += 1
                continue
            if c.isalpha() or c == "_":
                m = IDENT_RE.match(line, i)
                assert m is not None
                tokens.append((m.group(0), lineno))
                i = m.end()
                continue
            if c.isdigit():
                j = i + 1
                while j < n and (line[j].isalnum() or line[j] in "._'"):
                    j += 1
                tokens.append((line[i:j], lineno))
                i = j
                continue
            two = line[i:i + 2]
            if two in ("::", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "++", "--", "->", "+=", "-=",
                       "|=", "&="):
                tokens.append((two, lineno))
                i += 2
                continue
            tokens.append((c, lineno))
            i += 1
    return tokens


def condition_map(clean: str, path: str, errors: list[str]) -> list[tuple[str, ...]]:
    lines = clean.split("\n")
    result: list[tuple[str, ...]] = []
    stack: list[str] = []
    for lineno, line in enumerate(lines):
        stripped = line.lstrip()
        if stripped.startswith("#"):
            directive = stripped[1:].strip()
            m = re.match(r"([A-Za-z_]+)\s*(.*)", directive)
            if not m:
                result.append(tuple(stack))
                continue
            word, rest = m.group(1), re.sub(r"\s+", " ", m.group(2).strip())
            if word in ("if", "ifdef", "ifndef"):
                stack.append(f"{word}:{rest}")
            elif word in ("elif", "else"):
                if not stack:
                    errors.append(f"{path}:{lineno + 1}: unbalanced #{word}")
                else:
                    stack[-1] = f"{word}:{rest}"
            elif word == "endif":
                if not stack:
                    errors.append(f"{path}:{lineno + 1}: unbalanced #endif")
                else:
                    stack.pop()
        result.append(tuple(stack))
    if stack:
        errors.append(f"{path}: unterminated preprocessor condition: {stack[-1]}")
    return result


def split_top_level(tokens: list[tuple[str, int]]) -> list[list[tuple[str, int]]]:
    parts: list[list[tuple[str, int]]] = []
    cur: list[tuple[str, int]] = []
    paren = bracket = brace = 0
    for tok in tokens:
        t = tok[0]
        if t == "(":
            paren += 1
        elif t == ")":
            paren -= 1
        elif t == "[":
            bracket += 1
        elif t == "]":
            bracket -= 1
        elif t == "{":
            brace += 1
        elif t == "}":
            brace -= 1
        if t == "," and paren == 0 and bracket == 0 and brace == 0:
            parts.append(cur)
            cur = []
            continue
        cur.append(tok)
    if cur or parts:
        parts.append(cur)
    return parts


def tokens_text(tokens: list[tuple[str, int]]) -> str:
    return "".join(t[0] for t in tokens)


def parse_source(path: Path, rel_header: str) -> ParseResult:
    errors: list[str] = []
    raw = path.read_text(encoding="utf-8", errors="replace")
    clean = strip_comments(raw, keep_strings=False)
    conds = condition_map(clean, rel_header, errors)
    tokens = tokenize(clean)
    enums: list[EnumInfo] = []
    macros: list[MacroInfo] = []

    stack: list[dict] = []

    def namespace_parts() -> list[str]:
        parts: list[str] = []
        for sc in stack:
            if sc["kind"] == "namespace" and sc["name"]:
                parts.extend(sc["name"].split("::"))
        return parts

    def class_parts() -> list[str]:
        return [sc["name"] for sc in stack if sc["kind"] == "class"]

    def class_inaccessible() -> bool:
        for sc in stack:
            if sc["kind"] == "class":
                if sc["inherited_inaccessible"] or sc["access"] != "public":
                    return True
        return False

    i = 0
    n = len(tokens)
    while i < n:
        tok, line = tokens[i]

        if tok == "namespace":
            j = i + 1
            while j < n and tokens[j][0] == "inline":
                j += 1
            name_parts: list[str] = []
            while j < n and tokens[j][0] not in ("{", "=", ";"):
                name_parts.append(tokens[j][0])
                j += 1
            if j < n and tokens[j][0] == "{":
                name = "".join(name_parts)
                stack.append({"kind": "namespace", "name": name, "brace": 1})
                i = j + 1
                continue
            while j < n and tokens[j][0] != ";":
                j += 1
            i = j + 1
            continue

        if tok == "enum":
            j = i + 1
            if j < n and tokens[j][0] in ("class", "struct"):
                j += 1
                if j >= n or not IDENT_RE.fullmatch(tokens[j][0]):
                    errors.append(f"{rel_header}:{line + 1}: enum class without a name")
                    i += 1
                    continue
                enum_name = tokens[j][0]
                enum_line = tokens[j][1]
                j += 1
                while j < n and tokens[j][0] != "{":
                    if tokens[j][0] == ";":
                        break
                    j += 1
                if j >= n or tokens[j][0] != "{":
                    i = j + 1
                    continue
                body_start = j + 1
                k = body_start
                brace = 1
                while k < n and brace > 0:
                    if tokens[k][0] == "{":
                        brace += 1
                    elif tokens[k][0] == "}":
                        brace -= 1
                    k += 1
                body = tokens[body_start:k - 1]
                items = split_top_level(body)
                members: list[str] = []
                exprs: list[list[str]] = []
                for item in items:
                    if not item:
                        continue
                    # Skip leading attributes if any.
                    q = 0
                    while q + 1 < len(item) and item[q][0] == "[" and item[q + 1][0] == "[":
                        depth = 2
                        q += 2
                        while q < len(item) and depth > 0:
                            if item[q][0] == "[":
                                depth += 1
                            elif item[q][0] == "]":
                                depth -= 1
                            q += 1
                    if q >= len(item):
                        continue
                    if not IDENT_RE.fullmatch(item[q][0]):
                        errors.append(f"{rel_header}:{item[q][1] + 1}: enum member starts with unexpected token")
                        continue
                    members.append(item[q][0])
                    eq = None
                    for idx in range(q + 1, len(item)):
                        if item[idx][0] == "=":
                            eq = idx
                            break
                    exprs.append([t[0] for t in item[eq + 1:]] if eq is not None else [])
                ns_parts = namespace_parts()
                cls_parts = class_parts()
                full_parts = ns_parts + cls_parts + [enum_name]
                rel = "::".join(full_parts)
                if rel.startswith("aurora::"):
                    rel = rel[len("aurora::"):]
                public = (not class_inaccessible()) and ("detail" not in ns_parts)
                enums.append(EnumInfo(
                    name=enum_name,
                    rel=rel,
                    header=rel_header,
                    condition=conds[enum_line] if enum_line < len(conds) else (),
                    public=public,
                    members=members,
                    exprs=exprs,
                    in_class=bool(cls_parts),
                    namespace_path="::".join(ns_parts),
                ))
                i = k
                continue

        if tok in ("AURORA_ENUM_STRINGIFY", "AURORA_ENUM_STRINGIFY_FLAGS"):
            is_flags = tok.endswith("_FLAGS")
            j = i + 1
            if j < n and tokens[j][0] == "(":
                depth = 0
                args_tokens: list[tuple[str, int]] = []
                k = j + 1
                while k < n:
                    if tokens[k][0] == "(":
                        depth += 1
                    elif tokens[k][0] == ")":
                        if depth == 0:
                            break
                        depth -= 1
                    args_tokens.append(tokens[k])
                    k += 1
                args = split_top_level(args_tokens)
                if args and args[0]:
                    type_arg = tokens_text(args[0]).strip()
                    member_names: list[str] = []
                    bad = False
                    for arg in args[1:]:
                        if not arg:
                            bad = True
                            break
                        member_names.append(arg[-1][0])
                    if bad:
                        errors.append(f"{rel_header}:{line + 1}: empty argument in {tok}")
                    macros.append(MacroInfo(
                        name=tok,
                        is_flags=is_flags,
                        type_arg=type_arg,
                        members=member_names,
                        source=rel_header,
                        condition=conds[line] if line < len(conds) else (),
                        namespace_path="::".join(namespace_parts()),
                        class_depth=len(class_parts()),
                        line=line + 1,
                    ))
                i = k + 1
                continue
            i += 1
            continue

        if tok in ("class", "struct"):
            # Ignore "enum class" (already handled because enum branch consumes it).
            if i > 0 and tokens[i - 1][0] == "enum":
                i += 1
                continue
            j = i + 1
            while j + 1 < n and tokens[j][0] == "[" and tokens[j + 1][0] == "[":
                depth = 2
                j += 2
                while j < n and depth > 0:
                    if tokens[j][0] == "[":
                        depth += 1
                    elif tokens[j][0] == "]":
                        depth -= 1
                    j += 1
            if j >= n or not IDENT_RE.fullmatch(tokens[j][0]):
                i += 1
                continue
            class_name = tokens[j][0]
            j += 1
            if j < n and tokens[j][0] == "final":
                j += 1
            # Skip template specialization arguments in the class name? handled above only plain names.
            found = None
            if j < n and tokens[j][0] == "{":
                found = j
            elif j < n and tokens[j][0] == ":":
                k = j + 1
                while k < n and tokens[k][0] not in ("{", ";"):
                    k += 1
                if k < n and tokens[k][0] == "{":
                    found = k
            if found is None:
                # Forward declaration or template parameter; skip class name only.
                i = j
                continue
            inherited = any(
                sc["kind"] == "class" and (sc["inherited_inaccessible"] or sc["access"] != "public")
                for sc in stack
            )
            default_access = "public" if tok == "struct" else "private"
            stack.append({
                "kind": "class",
                "name": class_name,
                "brace": 1,
                "access": default_access,
                "default_access": default_access,
                "inherited_inaccessible": inherited,
            })
            i = found + 1
            continue

        if tok in ("public", "private", "protected"):
            if i + 1 < n and tokens[i + 1][0] == ":":
                # Access specifier applies only at the immediate class scope top.
                if stack and stack[-1]["kind"] == "class":
                    stack[-1]["access"] = tok
                i += 2
                continue

        if tok == "{":
            stack.append({"kind": "block", "brace": 1})
            i += 1
            continue

        if tok == "}":
            if stack:
                stack.pop()
            i += 1
            continue

        i += 1

    return ParseResult(enums=enums, macros=macros, errors=errors)


def eval_const_expr(tokens: list[str]) -> int | None:
    """Small integer expression evaluator for flags initializers."""
    pos = 0

    def peek() -> str | None:
        return tokens[pos] if pos < len(tokens) else None

    def take() -> str | None:
        nonlocal pos
        t = peek()
        if t is not None:
            pos += 1
        return t

    def primary() -> int | None:
        t = take()
        if t is None:
            return None
        if t == "(":
            v = parse_or()
            if v is None or take() != ")":
                return None
            return v
        if t == "-":
            v = primary()
            return None if v is None else -v
        if t == "+":
            return primary()
        m = NUMBER_RE.fullmatch(t)
        if not m:
            return None
        lit = re.sub(r"[uUlL]+$", "", t).replace("'", "")
        try:
            return int(lit, 0)
        except ValueError:
            return None

    def parse_shift() -> int | None:
        left = primary()
        if left is None:
            return None
        while peek() in ("<<", ">>"):
            op = take()
            right = primary()
            if right is None or right < 0:
                return None
            left = left << right if op == "<<" else left >> right
        return left

    def parse_and() -> int | None:
        left = parse_shift()
        if left is None:
            return None
        while peek() == "&":
            take()
            right = parse_shift()
            if right is None:
                return None
            left &= right
        return left

    def parse_or() -> int | None:
        left = parse_and()
        if left is None:
            return None
        while peek() in ("|", "^"):
            op = take()
            right = parse_and()
            if right is None:
                return None
            left = (left | right) if op == "|" else (left ^ right)
        return left

    value = parse_or()
    if value is None or pos != len(tokens):
        return None
    return value


def scan_files() -> tuple[dict[str, EnumInfo], list[MacroInfo], list[str]]:
    errors: list[str] = []
    files: list[Path] = []
    include_root = ROOT / "include"
    for p in sorted(include_root.rglob("*")):
        if p.is_file() and p.suffix in (".h", ".hpp"):
            files.append(p)

    enum_map: dict[str, EnumInfo] = {}
    all_macros: list[MacroInfo] = []
    for p in files:
        rel = p.relative_to(ROOT).as_posix()
        res = parse_source(p, rel)
        errors.extend(res.errors)
        all_macros.extend(res.macros)
        for e in res.enums:
            if e.rel in enum_map:
                errors.append(f"duplicate enum definition: {e.rel} in {e.header} and {enum_map[e.rel].header}")
            else:
                enum_map[e.rel] = e
    return enum_map, all_macros, errors


def main() -> int:
    errors: list[str] = []
    enum_map, macros, scan_errors = scan_files()
    errors.extend(scan_errors)

    generated_errors = [e for e in errors if e.startswith("include/aurora/core/error_codes.gen.h")]
    generated_count = sum(1 for e in enum_map.values() if e.header == "include/aurora/core/error_codes.gen.h")

    # 1. Total counts and visibility split.
    total = len(enum_map)
    if total != EXPECTED_TOTAL_ENUMS:
        errors.append(f"enum class total mismatch: expected {EXPECTED_TOTAL_ENUMS}, got {total}")
    public = [e for e in enum_map.values() if e.public]
    exempt = [e for e in enum_map.values() if not e.public]
    if len(public) != EXPECTED_PUBLIC_ENUMS:
        errors.append(f"public enum count mismatch: expected {EXPECTED_PUBLIC_ENUMS}, got {len(public)}")
    if len(exempt) != EXPECTED_EXEMPT:
        errors.append(f"exempt enum count mismatch: expected {EXPECTED_EXEMPT}, got {len(exempt)}")
    manual_public = [e for e in public if e.header != "include/aurora/core/error_codes.gen.h"]
    if len(manual_public) != EXPECTED_HANDWRITTEN_PUBLIC:
        errors.append(f"handwritten public enum count mismatch: expected {EXPECTED_HANDWRITTEN_PUBLIC}, got {len(manual_public)}")
    if generated_count != 4:
        errors.append(f"generated error enum count mismatch: expected 4, got {generated_count}")

    exempt_paths = {e.rel for e in exempt}
    expected_exempt = set(EXEMPT_ENUMS)
    for rel in sorted(exempt_paths - expected_exempt):
        errors.append(f"exempt set has unexpected enum: {rel}")
    for rel in sorted(expected_exempt - exempt_paths):
        errors.append(f"expected exempt enum missing or became public: {rel}")
    for rel, hdr in sorted(EXEMPT_ENUMS.items()):
        e = enum_map.get(rel)
        if e is not None and e.header != hdr:
            errors.append(f"exempt enum header mismatch for {rel}: expected {hdr}, got {e.header}")

    # 2. cpp_qualifier uniqueness and public short-name collisions rule.
    if len(enum_map) == len({e.rel for e in enum_map.values()}):
        pass  # map keys are rel by construction; kept for symmetry
    unique_public = len({e.rel for e in public})
    if unique_public != EXPECTED_PUBLIC_ENUMS:
        errors.append(f"cpp_qualifier uniqueness mismatch: expected {EXPECTED_PUBLIC_ENUMS}, got {unique_public}")
    short_counts: dict[str, int] = {}
    for e in public:
        short_counts[e.name] = short_counts.get(e.name, 0) + 1
    duplicates = sorted(k for k, v in short_counts.items() if v > 1)
    expected_dups = {"Kind", "Operation"}
    if set(duplicates) != expected_dups:
        errors.append(f"public enum short-name duplicates unexpected: {duplicates}")

    # 3. Macro registration checks (exact once per public enum / none for exempt).
    macro_by_enum: dict[str, list[MacroInfo]] = {}
    for m in macros:
        norm = m.type_arg
        if norm.startswith("::"):
            norm = norm[2:]
        if norm.startswith("aurora::"):
            norm = norm[len("aurora::"):]
        target = None
        if norm in enum_map:
            target = norm
        else:
            # Allow namespace-relative explicit specialization inside a nested namespace under aurora.
            scope = m.namespace_path
            if scope.startswith("aurora::"):
                scope = scope[len("aurora::"):]
            elif scope == "aurora":
                scope = ""
            if scope:
                cand = scope + "::" + norm
                if cand in enum_map:
                    target = cand
        if target is None:
            errors.append(f"{m.source}:{m.line}: registration macro type does not resolve to an enum: {m.type_arg}")
            continue
        macro_by_enum.setdefault(target, []).append(m)

    for rel, e in sorted(enum_map.items()):
        if not e.public:
            if rel in macro_by_enum:
                errors.append(f"exempt enum {rel} must not be registered")
            continue
        found = macro_by_enum.get(rel, [])
        if e.header == "include/aurora/core/error_codes.gen.h":
            if found:
                errors.append(f"generated enum {rel} must not use a handwritten registration macro")
            continue
        if len(found) != 1:
            errors.append(f"public enum {rel} must have exactly one registration macro, got {len(found)}")
            continue
        m = found[0]
        if m.condition != e.condition:
            errors.append(f"{rel}: registration macro condition {m.condition} differs from enum condition {e.condition}")
        if m.class_depth != 0:
            errors.append(f"{rel}: registration macro must be at namespace scope")
        if m.namespace_path != "aurora":
            errors.append(f"{rel}: registration macro must be inside namespace aurora, got {m.namespace_path}")
        expected_flags = e.name in FLAGS_ENUMS
        if m.is_flags != expected_flags:
            errors.append(f"{rel}: flags macro mismatch: expected is_flags={expected_flags}, got {m.is_flags}")
        if len(m.members) != len(e.members):
            errors.append(f"{rel}: macro member count {len(m.members)} != declared {len(e.members)}")
        else:
            for idx, (got, want) in enumerate(zip(m.members, e.members)):
                if got != want:
                    errors.append(f"{rel}: macro member[{idx}] {got} != declared {want} (order mismatch)")
                    break

    # Flags structural invariants.
    for e in public:
        if e.name not in FLAGS_ENUMS:
            continue
        if e.header == "include/aurora/core/error_codes.gen.h":
            continue
        values: list[int | None] = []
        prev = -1
        for name, expr in zip(e.members, e.exprs):
            if not expr:
                prev += 1
                values.append(prev)
                continue
            v = eval_const_expr(expr)
            if v is None:
                errors.append(f"flags enum {e.rel}: unsupported initializer for {name}: {' '.join(expr)}")
            else:
                prev = v
            values.append(v)
        zero_names = [name for name, v in zip(e.members, values) if v == 0]
        if zero_names != ["None"]:
            errors.append(f"flags enum {e.rel}: zero member must be exactly None, got {zero_names}")
        nonzero_values: list[int] = []
        for name, v in zip(e.members, values):
            if v is None:
                continue
            if name == "None":
                continue
            if v <= 0 or (v & (v - 1)) != 0:
                errors.append(f"flags enum {e.rel}: member {name} value {v} is not a single bit")
            nonzero_values.append(v)
        if len(nonzero_values) != len(set(nonzero_values)):
            errors.append(f"flags enum {e.rel}: duplicate non-zero flag values")

    # 4. known_enums 52 keys, PropCodec 22 specializations.
    known_path = ROOT / "tools/include/known_enums.h"
    if not known_path.exists():
        errors.append("missing tools/include/known_enums.h")
    else:
        known_clean = strip_comments(known_path.read_text(encoding="utf-8", errors="replace"), keep_strings=True)
        known_calls = re.findall(r"\badd(?:_curated)?\s*<\s*([^>]+?)\s*>\s*\(\s*[^,]+,\s*\"([^\"]+)\"\s*\)", known_clean)
        keys: list[str] = []
        for ty, key in known_calls:
            keys.append(key)
            norm_ty = ty.strip()
            if norm_ty.startswith("aurora::"):
                norm_ty = norm_ty[len("aurora::"):]
            if norm_ty not in enum_map:
                errors.append(f"known_enums entry {key} references unknown enum type {norm_ty}")
            elif enum_map[norm_ty].name != key:
                errors.append(f"known_enums key {key} != short_name {enum_map[norm_ty].name} of {norm_ty}")
        if len(keys) != EXPECTED_KNOWN_KEYS:
            errors.append(f"known_enums key count mismatch: expected {EXPECTED_KNOWN_KEYS}, got {len(keys)}")
        if len(set(keys)) != len(keys):
            errors.append("known_enums contains duplicate keys")

    all_codec_types: list[str] = []
    total_codecs = 0
    for rel_file, expected_count in PROP_CODEC_COUNTS.items():
        p = ROOT / rel_file
        if not p.exists():
            errors.append(f"missing PropCodec header: {rel_file}")
            continue
        text = strip_comments(p.read_text(encoding="utf-8", errors="replace"), keep_strings=True)
        text = re.sub(r"(?m)^\s*#.*$", "", text)
        calls = re.findall(r"\bAURORA_PROP_ENUM_CODEC\s*\(\s*([^)]+?)\s*\)", text)
        if len(calls) != expected_count:
            errors.append(f"{rel_file}: AURORA_PROP_ENUM_CODEC count mismatch: expected {expected_count}, got {len(calls)}")
        total_codecs += len(calls)
        for ty in calls:
            norm = ty.strip()
            if norm.startswith("aurora::"):
                norm = norm[len("aurora::"):]
            if norm not in enum_map:
                errors.append(f"{rel_file}: AURORA_PROP_ENUM_CODEC references unknown enum {norm}")
                continue
            all_codec_types.append(enum_map[norm].name)
    if total_codecs != EXPECTED_PROP_CODECS:
        errors.append(f"PropCodec enum specialization total mismatch: expected {EXPECTED_PROP_CODECS}, got {total_codecs}")
    if len(set(all_codec_types)) != len(all_codec_types):
        errors.append("PropCodec enum short names are not unique")
    if len(set(all_codec_types)) != EXPECTED_PROP_CODECS:
        errors.append(f"PropCodec unique short name count mismatch: expected {EXPECTED_PROP_CODECS}, got {len(set(all_codec_types))}")

    # 5. KeyCode specialist checks.
    keycode = enum_map.get("KeyCode")
    if keycode is None:
        errors.append("KeyCode enum not found")
    else:
        if len(keycode.members) != EXPECTED_KEYCODE_MEMBERS:
            errors.append(f"KeyCode member count mismatch: expected {EXPECTED_KEYCODE_MEMBERS}, got {len(keycode.members)}")
        bad_kp = [m for m in keycode.members if m.startswith("KP_")]
        if bad_kp:
            errors.append(f"KeyCode members still use KP_ prefix: {bad_kp}")
        keycode_path = ROOT / "include/aurora/event/keycode.h"
        kc_raw = keycode_path.read_text(encoding="utf-8", errors="replace")
        kc_clean = strip_comments(kc_raw, keep_strings=False)
        if "KP_" in "".join(keycode.members):
            errors.append("KeyCode members contain KP_")
        kc_nocomment = strip_comments(kc_raw, keep_strings=True)
        m = re.search(r"auto\s+key_name_switch\s*\([^)]*\)[^{]*\{", kc_nocomment)
        if not m:
            errors.append("key_name_switch function body not found")
        else:
            start = m.end() - 1
            depth = 0
            pos = start
            while pos < len(kc_nocomment):
                c = kc_nocomment[pos]
                if c == "{":
                    depth += 1
                elif c == "}":
                    depth -= 1
                    if depth == 0:
                        break
                pos += 1
            body = kc_nocomment[start:pos + 1]
            cases = re.findall(r"case\s+KeyCode::([A-Za-z_][A-Za-z0-9_]*)\s*:", body)
            if len(cases) != EXPECTED_KEYCODE_MEMBERS:
                errors.append(f"key_name_switch case count mismatch: expected {EXPECTED_KEYCODE_MEMBERS}, got {len(cases)}")
            if set(cases) != set(keycode.members):
                errors.append("key_name_switch case set does not equal KeyCode members")
            if any(c.startswith("KP_") for c in cases):
                errors.append("key_name_switch retains KP_ member identifier")
            returns: list[tuple[str, str]] = []
            cur_case = None
            case_re = re.compile(r"case\s+KeyCode::([A-Za-z_][A-Za-z0-9_]*)\s*:")
            ret_re = re.compile(r"return\s+\"([^\"]*)\"")
            idx = 0
            while idx < len(body):
                cm = case_re.search(body, idx)
                rm = ret_re.search(body, idx)
                if rm and (not cm or rm.start() < cm.start()):
                    returns.append((cur_case or "", rm.group(1)))
                    idx = rm.end()
                elif cm:
                    cur_case = cm.group(1)
                    idx = cm.end()
                else:
                    break
            # The trailing fallback return is after the switch.
            if len(returns) != EXPECTED_KEYCODE_MEMBERS + 1:
                errors.append(f"key_name_switch return count mismatch: expected {EXPECTED_KEYCODE_MEMBERS + 1}, got {len(returns)}")
            fallback = returns[-1][1] if returns else ""
            if fallback != "Unknown":
                errors.append(f"key_name_switch fallback return must be Unknown, got {fallback!r}")
            seen_cases: set[str] = set()
            for n_case, (member, text_val) in enumerate(returns[:-1]):
                if not member:
                    continue
                seen_cases.add(member)
                if member.startswith("D") and member[1:].isdigit():
                    expected_str = member[1:]
                elif member.startswith("Keypad"):
                    expected_str = "KP_" + member[len("Keypad"):]
                else:
                    expected_str = member
                if text_val != expected_str:
                    errors.append(f"key_name_switch {member} returns {text_val!r}, expected {expected_str!r}")
            if len(seen_cases) != EXPECTED_KEYCODE_MEMBERS:
                errors.append(f"key_name_switch covered members mismatch: got {len(seen_cases)}")
        # key_name_switch must not depend on EnumTraits / registration macros.
        if "EnumTraits" in body or "AURORA_ENUM_STRINGIFY" in body:
            errors.append("key_name_switch must not depend on EnumTraits or registration macros")

    # 6. Removed symbols and old identifiers must be gone beyond proposals/CHANGELOG.
    scan_roots = ["include", "src", "tools", "tests", "examples"]
    extensions = {".h", ".hpp", ".cpp", ".cc", ".cxx", ".inl", ".py", ".cmake", ".txt"}
    removed_all = REMOVED_JSON_FUNCTIONS
    for root_name in scan_roots:
        root = ROOT / root_name
        if not root.exists():
            continue
        for p in sorted(root.rglob("*")):
            if not p.is_file() or p.suffix not in extensions:
                continue
            if "third_party" in p.parts:
                continue
            rel = p.relative_to(ROOT).as_posix()
            if rel == "include/aurora/core/enum_traits.h":
                continue
            text = p.read_text(encoding="utf-8", errors="replace")
            clean = strip_comments(text, keep_strings=False)
            for name in removed_all:
                if re.search(r"\b" + re.escape(name) + r"\b", clean):
                    errors.append(f"{rel}: removed enum JSON function still referenced: {name}")
            if rel == "include/aurora/widget/codegen.h":
                for name in CODEGEN_REMOVED:
                    if re.search(r"\b" + re.escape(name) + r"\b", clean):
                        errors.append(f"{rel}: codegen removed identifier still present: {name}")

    # 7. No non-template to_string overload for any registered public enum.
    enum_short_names = {e.name for e in public}
    # Match a return type + to_string(EnumType ...), excluding template functions.
    to_string_re = re.compile(
        r"(?<![\w:])to_string\s*\(\s*(?:const\s+)?(?:aurora::)?(?:[A-Za-z_]\w*::)*([A-Za-z_]\w*)\s*(?:\)|,|[A-Za-z_])"
    )
    for root_name in ("include", "src"):
        root = ROOT / root_name
        if not root.exists():
            continue
        for p in sorted(root.rglob("*")):
            if not p.is_file() or p.suffix not in (".h", ".hpp", ".cpp", ".cc"):
                continue
            rel = p.relative_to(ROOT).as_posix()
            text = p.read_text(encoding="utf-8", errors="replace")
            clean = strip_comments(text, keep_strings=False)
            for line_no, line in enumerate(clean.split("\n")):
                for m in to_string_re.finditer(line):
                    ty = m.group(1)
                    if ty not in enum_short_names:
                        continue
                    before = line[:m.start()]
                    if re.search(r"\btemplate\b", before[-120:]):
                        continue
                    # Function declarations/definitions have a return type or are friend decls; calls like
                    # `return to_string(FontWeight::Bold)` have `::` right after the type name (already
                    # excluded by requiring ) , or whitespace+identifier). A bare variable argument is
                    # filtered by requiring a return-type keyword or friend prefix in the line prefix.
                    if not re.search(r"(?:auto|std::string_view|std::string|const\s+char\s*\*|friend)\s+$", before):
                        continue
                    errors.append(f"{rel}:{line_no + 1}: non-template to_string overload for enum {ty}")

    if errors:
        for e in errors:
            print(f"check_enum_traits_sync: {ascii_text(e)}", file=sys.stderr)
        print(f"check_enum_traits_sync: FAILED ({len(errors)} issue(s))", file=sys.stderr)
        return 1
    print(
        f"check_enum_traits_sync: OK ({total} enum classes, {len(public)} public, "
        f"{len(exempt)} exempt, {len(macros)} registration macros, {len(all_codec_types)} PropCodec specializations)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
