#!/usr/bin/env bash
# ============================================================================
# run_macos_probes.sh - run every built macOS real-machine probe in one pass
# ----------------------------------------------------------------------------
# Implements the uniform probe exit-code contract (see each probe's header):
#   0 = PASS   (all automatic assertions passed)
#   2 = SKIP   (environment unavailable: no window server / no audio device / feature off)
#   3 = SKIP   (PENDING: manual or bundle-only leg not exercised in this environment)
#   anything else (1, 5, signal, ...) = FAIL
#
# Runs every `aurora_verify_macos_*` executable in the build dir (preferring the
# signed .app bundle executable for recent-documents / notification / tray when
# present), plus `aurora_verify_coreaudio_audio` and `aurora_verify_webview_wkwebview`
# when those targets were built. Runs sequentially and non-interactively.
#
# Usage: tools/verify/run_macos_probes.sh [build_dir]
# Exit:  0 = no probe failed (skips allowed); 1 = at least one FAIL; 2 = usage/setup error
# ============================================================================
set -uo pipefail

BUILD_DIR=${1:-build-macos}
if [ ! -d "$BUILD_DIR" ]; then
    echo "run_macos_probes.sh: build dir does not exist: $BUILD_DIR" >&2
    exit 2
fi
BUILD_DIR=$(cd "$BUILD_DIR" && pwd)

declare -a names=()
declare -a cmds=()

add_probe() {
    local name="$1"
    local path="$2"
    if [ -x "$path" ]; then
        names+=("$name")
        cmds+=("$path")
    fi
}

shopt -s nullglob
for f in "$BUILD_DIR"/aurora_verify_macos_*; do
    [ -f "$f" ] && [ -x "$f" ] || continue
    base=$(basename "$f")
    case "$base" in
        *.dSYM|*.txt|*.json|*.log) continue ;;
    esac
    path="$f"
    case "$base" in
        aurora_verify_macos_recent_documents)
            bundle="$BUILD_DIR/AuroraMacOSRecentProbe.app/Contents/MacOS/$base"
            [ -x "$bundle" ] && path="$bundle"
            ;;
        aurora_verify_macos_notification)
            bundle="$BUILD_DIR/AuroraMacOSNotificationProbe.app/Contents/MacOS/$base"
            [ -x "$bundle" ] && path="$bundle"
            ;;
        aurora_verify_macos_tray)
            bundle="$BUILD_DIR/AuroraMacOSTrayProbe.app/Contents/MacOS/$base"
            [ -x "$bundle" ] && path="$bundle"
            ;;
    esac
    add_probe "$base" "$path"
done
add_probe "aurora_verify_coreaudio_audio" "$BUILD_DIR/aurora_verify_coreaudio_audio"
add_probe "aurora_verify_webview_wkwebview" "$BUILD_DIR/aurora_verify_webview_wkwebview"

if [ "${#names[@]}" -eq 0 ]; then
    echo "run_macos_probes.sh: no macOS verify probes built under $BUILD_DIR" >&2
    exit 2
fi

passed=0
skipped=0
failed=0
declare -a failed_names=()

for i in "${!names[@]}"; do
    name="${names[$i]}"
    path="${cmds[$i]}"
    echo "================================================================================"
    echo "== PROBE: $name ($path)"
    echo "================================================================================"
    "$path"
    rc=$?
    case "$rc" in
        0)
            echo "-- RESULT: PASS $name"
            passed=$((passed + 1))
            ;;
        2|3)
            echo "-- RESULT: SKIP $name (exit $rc)"
            skipped=$((skipped + 1))
            ;;
        *)
            echo "-- RESULT: FAIL $name (exit $rc)"
            failed=$((failed + 1))
            failed_names+=("$name(exit $rc)")
            ;;
    esac
done

echo "================================================================================"
echo "SUMMARY: total=${#names[@]} pass=$passed skip=$skipped fail=$failed"
if [ "$failed" -gt 0 ]; then
    echo "FAILED: ${failed_names[*]}"
    exit 1
fi
exit 0