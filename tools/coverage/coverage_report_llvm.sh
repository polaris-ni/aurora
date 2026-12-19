#!/usr/bin/env bash
# coverage_report_llvm.sh - LLVM source-based coverage report for POSIX (macOS / Linux Clang).
#
# Prereqs: build configured with -DAURORA_ENABLE_COVERAGE=ON (Clang), tests run through the
# `coverage` target (LLVM_PROFILE_FILE=<build>/profraw/aurora-%p.profraw), or run standalone
# after a manual ctest with the same LLVM_PROFILE_FILE template.
#
# Pipeline:
#   llvm-profdata merge *.profraw -> aurora.profdata
#   llvm-cov report               -> terminal line summary (src/ + include/aurora)
#   llvm-cov export               -> llvm_cov_aggregate.py -> coverage.csv + coverage.html
#   llvm-cov show -format=html    -> coverage-html/ (best-effort per-line report)
#
# Tool resolution order: passed llvm_bin hint -> PATH -> xcrun (macOS CommandLineTools).
#
# Usage:
#   tools/coverage/coverage_report_llvm.sh [build_dir] [src_root] [llvm_bin]
set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
REPO_ROOT=$(cd "$SCRIPT_DIR/../.." && pwd)
BUILD_DIR=${1:-build-cov}
if [ -n "${2:-}" ]; then
    SRC_ROOT=$(cd "$2" && pwd)
else
    SRC_ROOT="$REPO_ROOT"
fi
LLVM_BIN_HINT=${3:-}

if [ ! -d "$BUILD_DIR" ]; then
    echo "[coverage] build dir does not exist: $BUILD_DIR" >&2
    exit 2
fi
BUILD_DIR=$(cd "$BUILD_DIR" && pwd)

resolve_tool() {
    local name="$1"
    if [ -n "$LLVM_BIN_HINT" ] && [ -x "$LLVM_BIN_HINT/$name" ]; then
        echo "$LLVM_BIN_HINT/$name"
        return 0
    fi
    if command -v "$name" >/dev/null 2>&1; then
        command -v "$name"
        return 0
    fi
    if command -v xcrun >/dev/null 2>&1; then
        local resolved
        resolved=$(xcrun -f "$name" 2>/dev/null || true)
        if [ -n "$resolved" ] && [ -x "$resolved" ]; then
            echo "$resolved"
            return 0
        fi
    fi
    return 1
}

PROFDATA=$(resolve_tool llvm-profdata) || { echo "[coverage] llvm-profdata not found (llvm_bin / PATH / xcrun)" >&2; exit 2; }
LLVMCOV=$(resolve_tool llvm-cov) || { echo "[coverage] llvm-cov not found (llvm_bin / PATH / xcrun)" >&2; exit 2; }

if [ ! -d "$BUILD_DIR/profraw" ]; then
    echo "[coverage] no profraw directory under $BUILD_DIR -- run tests via the coverage target first" >&2
    exit 2
fi
shopt -s nullglob
raws=("$BUILD_DIR"/profraw/*.profraw)
if [ "${#raws[@]}" -eq 0 ]; then
    echo "[coverage] no .profraw files under $BUILD_DIR/profraw -- run tests first" >&2
    exit 2
fi
sorted_raws=()
while IFS= read -r line; do sorted_raws+=("$line"); done < <(printf '%s\n' "${raws[@]}" | sort)

MERGED="$BUILD_DIR/aurora.profdata"
"$PROFDATA" merge -sparse -o "$MERGED" "${sorted_raws[@]}"

# Collect instrumented executables from the build root (macOS has no .exe suffix).
# Prefer aurora_test_runner as the primary binary: every src/aurora + include/aurora TU linked
# into it carries coverage mapping; generator tools are attached as extra --object inputs.
primary=""
objects=()
for f in "$BUILD_DIR"/*; do
    [ -f "$f" ] && [ -x "$f" ] || continue
    base=$(basename "$f")
    case "$base" in
        *.sh|*.py|*.json|*.txt|*.csv|*.html|*.profdata|*.dSYM) continue ;;
    esac
    if [[ "$base" =~ ^(aurora_test_runner|test_|bench_|demo_|aurora_|au-|gen_|ai_|utest_) ]]; then
        if [ "$base" = "aurora_test_runner" ] && [ -z "$primary" ]; then
            primary="$f"
        else
            objects+=("$f")
        fi
    fi
done
if [ -z "$primary" ]; then
    if [ "${#objects[@]}" -eq 0 ]; then
        echo "[coverage] no instrumented executables found in $BUILD_DIR" >&2
        exit 2
    fi
    primary="${objects[0]}"
    objects=("${objects[@]:1}")
fi

IGNORE_REGEX='third_party|_deps|tests/|tools/|examples/'
object_args=()
for obj in "${objects[@]}"; do
    object_args+=("--object=$obj")
done

echo "=== llvm-cov report (src/ + include/aurora, primary=$(basename "$primary")) ==="
"$LLVMCOV" report "$primary" "${object_args[@]}" --instr-profile="$MERGED" \
    --ignore-filename-regex="$IGNORE_REGEX"

EXPORT_JSON=$(mktemp)
trap 'rm -f "$EXPORT_JSON"' EXIT
"$LLVMCOV" export "$primary" "${object_args[@]}" --instr-profile="$MERGED" \
    --ignore-filename-regex="$IGNORE_REGEX" > "$EXPORT_JSON"

python3 "$SCRIPT_DIR/llvm_cov_aggregate.py" "$EXPORT_JSON" \
    --src-root "$SRC_ROOT" --build-dir "$BUILD_DIR" --threshold "${COVERAGE_THRESHOLD:-90}" \
    --csv "$BUILD_DIR/coverage.csv" --html "$BUILD_DIR/coverage.html"

# Per-line annotated HTML: best-effort, matching the Windows LLVM branch's output directory.
echo "=== llvm-cov show -format=html -> $BUILD_DIR/coverage-html ==="
if ! "$LLVMCOV" show "$primary" "${object_args[@]}" --instr-profile="$MERGED" \
    --ignore-filename-regex="$IGNORE_REGEX" -format=html "--output-dir=$BUILD_DIR/coverage-html"; then
    echo "[coverage] WARNING: llvm-cov show (HTML) failed; coverage.csv / coverage.html remain available" >&2
fi