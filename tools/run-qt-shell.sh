#!/usr/bin/env bash
set -Eeuo pipefail
SCRIPT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
REPO_DIR=$(cd -- "$SCRIPT_DIR/.." && pwd -P)
BUILD_DIR="$REPO_DIR/working/build/qt-shell"
BUILD_TESTS=${MNM_QT_BUILD_TESTS:-OFF}
BUILD_TYPE=${MNM_QT_BUILD_TYPE:-RelWithDebInfo}
case "$BUILD_TESTS" in
    ON|OFF) ;;
    *) echo "MNM_QT_BUILD_TESTS must be ON or OFF" >&2; exit 2 ;;
esac
cache_value() {
    local name=$1
    [[ -f "$BUILD_DIR/CMakeCache.txt" ]] || return 0
    sed -n "s/^${name}:[^=]*=//p" "$BUILD_DIR/CMakeCache.txt"
}
if [[ ${MNM_QT_RECONFIGURE:-0} == 1 ||
      $(cache_value CMAKE_HOME_DIRECTORY) != "$REPO_DIR/apps/qt-shell" ||
      $(cache_value CMAKE_BUILD_TYPE) != "$BUILD_TYPE" ||
      $(cache_value BUILD_TESTING) != "$BUILD_TESTS" ||
      ! -f "$BUILD_DIR/Makefile" && ! -f "$BUILD_DIR/build.ninja" ]]; then
    cmake -S "$REPO_DIR/apps/qt-shell" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE="$BUILD_TYPE" -DBUILD_TESTING="$BUILD_TESTS"
fi
# CMake's generated build still checks dependencies and regenerates when needed.
if [[ "$BUILD_TESTS" == ON ]]; then
    cmake --build "$BUILD_DIR" --parallel 4
else
    cmake --build "$BUILD_DIR" --target mnm-qt-shell --parallel 4
fi
# Wine and the shell must share the X11 display for foreign-window hosting.
export QT_QPA_PLATFORM=${QT_QPA_PLATFORM:-xcb}
# Ordinary launches skip the full original-media scan; diagnostics opt in.
export MNM_VERIFY_ORIGINALS=${MNM_VERIFY_ORIGINALS:-0}
export MNM_VERIFY_ASSETS=${MNM_VERIFY_ASSETS:-0}
export MNM_CACHE_ADAPTERS=${MNM_CACHE_ADAPTERS:-1}
export MNM_RTS_CONTROLS=${MNM_RTS_CONTROLS-selection}
# Public play defaults to crowd moves and bounded idle yielding. Preserve the
# original controls opt-out and diagnostics that own conflicting hooks.
crowd_default=0
if [[ $MNM_RTS_CONTROLS == selection || $MNM_RTS_CONTROLS == 1 ]]; then
    if [[ ! ${MNM_ENGINE_CADENCE_TRACE+x} ]]; then crowd_default=1; fi
fi
export MNM_CROWD_NAVIGATION=${MNM_CROWD_NAVIGATION-$crowd_default}
yield_default=0
if [[ $MNM_CROWD_NAVIGATION == 1 && ${MNM_CAMPAIGN_ORDER_ADMISSION:-0} != 1 ]]; then
    yield_default=1
fi
export MNM_CROWD_YIELD=${MNM_CROWD_YIELD-$yield_default}
# Keep profiling arms explicit about whether they measure completed Move holds.
hold_default=0
if [[ $yield_default == 1 && ${MNM_NAV_PERFORMANCE:-0} == 0 ]]; then
    hold_default=1
fi
export MNM_CROWD_HOLD_MOVE=${MNM_CROWD_HOLD_MOVE-$hold_default}
# Resolve the public combat default against the staged gameplay profile.
export MNM_COMBAT_APPROACH_PUBLIC_DEFAULT=1
# Ordinary campaign play can use the guarded Move planner in selection mode.
# The engine cadence and scene production probes measure isolated paths.
if [[ $MNM_RTS_CONTROLS == selection && $(uname -m) == aarch64 &&
      ! ${MNM_ENGINE_CADENCE_TRACE+x} && ! ${MNM_SCENE_PRODUCTION_PROBE+x} ]]; then
    export MNM_ORDINARY_ROUTE_PUBLIC_DEFAULT=1
fi
# Public native sessions use the guarded glyph adapter unless explicitly disabled.
# Standalone observation/comparison launchers keep their own mode selection.
export MNM_GLYPH_BACKEND=${MNM_GLYPH_BACKEND-takeover}
if [[ ${MNM_ACCEPTANCE_SAMPLE_STALLS:-0} == 1 ]]; then
    exec python3 -B "$REPO_DIR/tools/sample-rendering-stall.py" \
        --binary "$BUILD_DIR/mnm-qt-shell" --repo "$REPO_DIR" \
        --owner "${MNM_NATIVE_OUTPUT_OWNER:?Diagnostic owner receipt required}" \
        --output "${MNM_ACCEPTANCE_STALL_SAMPLER_DIR:?Diagnostic output required}" \
        -- --repo "$REPO_DIR" "$@"
fi
exec "$BUILD_DIR/mnm-qt-shell" --repo "$REPO_DIR" "$@"
