#!/usr/bin/env python3
# ============================================================================
# check_pimpl_isolation.py - platform-backend header isolation gate (CODING_STANDARDS.md 6.7)
# ----------------------------------------------------------------------------
# Spec: codespec/CODING_STANDARDS.md 6.7 "platform backend headers must be
#   pimpl-isolated". Any Surface / window-host class depending on a platform SDK
#   must keep the heavy header and native types out of its public header; the
#   implementation lives behind std::unique_ptr<Impl> in the .cpp.
#
# Check points (all reported with a Pn tag so mutation self-proofs map 1:1):
#   P1  heavy platform SDK #include in a public window header.
#   P2  native platform type token in non-comment code (members, signatures,
#       inline bodies). Aurora's own `Window` / `Rect` / `Point` are NOT in the
#       set: only upper-case SDK spellings and library-prefixed types count.
#   P3  direct platform SDK call in non-comment code (inline bodies in the
#       header are the dangerous case -- they drag the SDK into consumer TUs).
#
# Scope: include/aurora/window/*_surface.h and *_host.h only. Application-level
# guarded calls (e.g. emscripten_request_animation_frame_loop in application.h)
# are out of scope by design: 6.7 constrains Surface / window-host classes.
# FreeType types in render/ are third-party, not a platform SDK, and are out.
#
# Exemptions are per-file with a mandatory reason; a stale entry (one that no
# longer matches any finding) is itself a violation, so the registry cannot
# silently rot. An empty scan set is also a violation (a gate that scans
# nothing is a false green).
#
# Output is all ASCII (ctest side code-page constraint).
#
# Exit code: 1 when any violation is found; otherwise 0.
#
# Usage:
#   python3 tools/check/check_pimpl_isolation.py [--root <aurora_root>] [--verbose]
# ============================================================================
import argparse
import os
import re
import sys

# P1: platform / graphics SDK headers that must never appear in a public header.
HEAVY_INCLUDE_RE = re.compile(
    r'^\s*#\s*include\s*[<"]'
    r'(?:windows\.h|windowsx\.h|d3d11\.h|d3d12\.h|dxgi\.h|d3dcompiler\.h|'
    r'GL/gl\.h|GLFW/glfw3\.h|X11/Xlib\.h|X11/X\.h|wayland-client\.h|'
    r'emscripten\.h|emscripten/html5\.h|AppKit\.h|Foundation\.h|'
    r'wgpu\.h|webgpu\.h|vulkan/vulkan\.h)'
    r'[>"]',
    re.IGNORECASE,
)

# P2: native SDK type spellings. Word-boundary + exact case; `Window` (Aurora),
# `Rect`, `Point` and other project types are deliberately absent.
NATIVE_TYPE_RE = re.compile(
    r'\b(?:HWND|HDC|HBITMAP|HGDIOBJ|HINSTANCE|HICON|HMENU|HPEN|HBRUSH|'
    r'WNDPROC|WPARAM|LPARAM|MSG|RECT|POINT|DWORD|BOOL|UINT|LRESULT|'
    r'ID3D11\w*|IDXGI\w*|D3D11_\w+|DXGI_\w+|'
    r'GLFWwindow|GLFWmonitor|XDisplay|wl_display|wl_surface|'
    r'FT_Face|FT_Library|FT_GlyphSlot)\b'
)

# P3: direct SDK calls. `emscripten_*` and `EM_ASM` cover the wasm surface;
# the Win32 set covers window/GDI operations that used to be inline.
SDK_CALL_RE = re.compile(
    r'\b(PostMessageW?|SendMessageW?|IsZoomed|SetWindowPos|ShowWindow|'
    r'GetDC|ReleaseDC|BitBlt|CreateCompatibleDC|CreateDIBSection|'
    r'SelectObject|DeleteDC|DeleteObject|GetSystemMetrics|'
    r'EM_ASM\w*|EM_JS|emscripten_\w+)\s*\('
)

# Per-file exemptions. Every entry needs a concrete reason: which guard limits
# the exposure and why the conversion is deferred. Stale entries fail below.
EXEMPTIONS = {
    "include/aurora/window/wasm_surface.h": (
        "guarded by AURORA_PLATFORM_WASM && AURORA_BACKEND_WASM, so non-wasm consumers are untouched; "
        "15 inline SDK calls include EM_ASM blocks in present() (hot path) - pimpl conversion is "
        "tracked as a separate change with real wasm validation"
    ),
}

MIN_SURFACE_HEADERS = 6  # guard against a scan set emptied by a glob/path mistake


def strip_comments(text):
    """Remove // and /* */ comments while keeping line count for finding positions.
    String literals are left intact; SDK tokens in string literals are rare and
    a false positive there is preferable to silently skipping an inline body.
    """
    out = []
    i = 0
    n = len(text)
    in_block = False
    while i < n:
        c = text[i]
        if in_block:
            if c == "*" and i + 1 < n and text[i + 1] == "/":
                in_block = False
                i += 2
            else:
                out.append("\n" if c == "\n" else " ")
                i += 1
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            in_block = True
            i += 2
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def repo_root_of(path):
    d = os.path.dirname(os.path.abspath(path))
    while d and d != os.path.dirname(d):
        if os.path.isfile(os.path.join(d, "CMakeLists.txt")):
            return d
        d = os.path.dirname(d)
    return d


def iter_window_headers(root):
    base = os.path.join(root, "include", "aurora", "window")
    for name in sorted(os.listdir(base)):
        if name.endswith("_surface.h") or name.endswith("_host.h"):
            yield os.path.join(base, name), "include/aurora/window/" + name


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=None, help="Aurora repo root (default: derived from this script)")
    ap.add_argument("--verbose", action="store_true", help="print per-header census before the verdict")
    args = ap.parse_args()
    root = args.root or repo_root_of(__file__)

    findings = []
    exemption_hits = set()
    scanned = 0

    for path, rel in iter_window_headers(root):
        scanned += 1
        with open(path, encoding="utf-8", errors="replace") as handle:
            raw = handle.read()
        code = strip_comments(raw)
        code_lines = code.splitlines()
        hits_for_file = []

        for lineno, line in enumerate(code_lines, start=1):
            if HEAVY_INCLUDE_RE.match(line):
                hits_for_file.append((lineno, "P1", "heavy platform SDK include in a public header"))
            for matched in NATIVE_TYPE_RE.finditer(line):
                hits_for_file.append((lineno, "P2", f"native platform type `{matched.group(0)}` leaks into the "
                                                     "public header; expose a void* handle instead"))
            for matched in SDK_CALL_RE.finditer(line):
                hits_for_file.append((lineno, "P3", f"direct SDK call `{matched.group(1)}()` inline in a public "
                                                     "header; move it into the .cpp behind Impl"))

        if hits_for_file and rel in EXEMPTIONS:
            exemption_hits.add(rel)
            if args.verbose:
                print(f"[info] exempt {rel}: {len(hits_for_file)} hit(s), reason: {EXEMPTIONS[rel]}")
            continue
        for lineno, tag, why in hits_for_file:
            findings.append(f"{rel}:{lineno}: [{tag}] {why}")

    for rel in sorted(set(EXEMPTIONS) - exemption_hits):
        findings.append(f"[P0] exemption entry `{rel}` matches nothing -- the registry is stale, drop it "
                        "or fix the path")

    if scanned < MIN_SURFACE_HEADERS:
        findings.append(f"[P0] only {scanned} window surface/host header(s) scanned (expected at least "
                        f"{MIN_SURFACE_HEADERS}) -- the scan set is broken, a green result here would be false")

    if args.verbose:
        print(f"[info] scanned {scanned} window surface/host public header(s), "
              f"{len(exemption_hits)} exemption(s) hit")

    if findings:
        print("[FAIL] platform SDK leaks into public surface/host headers "
              f"({len(findings)} finding(s), criteria P1-P3 of 6.7):")
        for finding in findings:
            print(f"  {finding}")
        print("  keep heavy headers, native types and SDK calls in the .cpp behind std::unique_ptr<Impl>;")
        print("  a legitimate exception must be registered in EXEMPTIONS with a concrete reason")
        return 1

    print(f"[PASS] {scanned} window surface/host public header(s) free of platform SDK headers, types "
          f"and inline calls ({len(exemption_hits)} registered exemption(s) in force)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
