#!/usr/bin/env bash
# Installed integration check for the Asahi workstation. No desktop input.
set -euo pipefail
if (( $# >= 3 && $# <= 5 )); then
    export BATTLE_SUITE=${4:-all}
    case "$BATTLE_SUITE" in
        all|smoke|tactics|roster) (( $# <= 4 )) || exit 2 ;;
        skirmish)
            (( $# == 5 )) && [[ -f $5/runs.sqlite3 ]] || exit 2
            export BATTLE_CASES=$(realpath "$5")
            ;;
        *) echo "Unknown battle suite" >&2; exit 2 ;;
    esac
    export BATTLE_BUILD=$(realpath "$1") BATTLE_INSTALL=$(realpath "$2")
    mkdir "$3"
    export BATTLE_OUT=$(realpath "$3")
    private=$(mktemp -d /tmp/mnm-battle.XXXXXXXX)
    cleanup() {
        # The private document portal can finish unmounting after KWin exits.
        for attempt in {1..20}; do
            if rm -rf -- "$private" 2>/dev/null; then return; fi
            sleep 0.25
        done
        rm -rf -- "$private"
    }
    trap cleanup EXIT
    unset DISPLAY WAYLAND_DISPLAY XAUTHORITY DBUS_SESSION_BUS_ADDRESS
    export TMPDIR=$private XDG_RUNTIME_DIR=$private/run XDG_CONFIG_HOME=$private/config
    export XDG_DATA_HOME=$private/data XDG_CACHE_HOME=$private/cache
    mkdir -m 700 "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME"
    # Keep portal activation and service display variables inside this test bus.
    mkdir -m 700 "$XDG_CONFIG_HOME/xdg-desktop-portal"
    printf '[preferred]\ndefault=none\n' >"$XDG_CONFIG_HOME/xdg-desktop-portal/portals.conf"
    dbus-run-session -- kwin_wayland --virtual --width 1440 --height 1000 \
        --no-lockscreen --no-global-shortcuts --socket battle-test \
        --exit-with-session "$(realpath "$0")" >"$BATTLE_OUT/kwin.log" 2>&1
    if grep -Ei 'core dumped|segmentation fault|could not connect to display|aborted' "$BATTLE_OUT/kwin.log"; then
        exit 1
    fi
    test -f "$BATTLE_OUT/passed"
    exit
fi
if (( $# )) || [[ ${WAYLAND_DISPLAY:-} != battle-test || -z ${BATTLE_OUT:-} ]]; then
    echo "Usage: $0 BUILD INSTALL NEW_OUTPUT_DIRECTORY [all|smoke|tactics|roster|skirmish RUN_DIRECTORY]" >&2
    exit 2
fi
coproc SERVER { exec Xwayland -displayfd 1 -fullscreen -geometry 1440x1000 -nolisten tcp; }
pid=$SERVER_PID
trap 'kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true' EXIT
read -r -t 30 screen <&"${SERVER[0]}"
export DISPLAY=:$screen QT_QPA_PLATFORM=xcb QT_XCB_GL_INTEGRATION=xcb_glx QT_QPA_PLATFORMTHEME=generic
activation=(WAYLAND_DISPLAY DISPLAY)
if [[ -n ${XAUTHORITY:-} ]]; then activation+=(XAUTHORITY); fi
dbus-update-activation-environment "${activation[@]}"
cd "$BATTLE_OUT"
printf 'driver %s parent %s Xwayland %s display %s\n' "$$" "$PPID" "$pid" "$DISPLAY" >session.log
exec >player.log 2>&1
glxinfo -B >glxinfo.txt
grep -q 'direct rendering: Yes' glxinfo.txt
grep -q 'Accelerated: yes' glxinfo.txt
grep -q 'OpenGL renderer string: Apple M1' glxinfo.txt
player() {
    local mode=$1 dir=$2
    shift 2
    printf 'player %s %s\n' "$mode" "$dir" >>session.log
    timeout 660 "$BATTLE_BUILD/battle-player" "$mode" "$BATTLE_INSTALL" "$dir" "$DISPLAY" "$@"
}
compare() {
    for stage in mid end; do
        cmp "$1/$stage.mnw" "$2/$stage.mnw"
        cmp "$1/$stage.png" "$2/$stage.png"
    done
}
if [[ $BATTLE_SUITE == smoke ]]; then
    player controls controls
    touch passed
    exit
fi
if [[ $BATTLE_SUITE == skirmish ]]; then
    count=0
    for dir in "$BATTLE_CASES"/[0-9]*; do
        [[ -d $dir ]] || continue
        name=${dir##*/}
        if [[ -f $dir/failure.mnw || -f $dir/cold.mnw || ! -f $dir/end.mnw ]]; then
            for stage in failure cold end fight start; do
                [[ -f $dir/$stage.mnw ]] || continue
                player inspect "$name" "$dir/$stage.mnw"
                cmp "$dir/$stage.mnw" "$name/diagnostic.mnw"
                break
            done
            test -f "$name/diagnostic.png"
        else
            player skirmish "$name" "$dir"
            cmp "$name/mid.mnw" "$dir/fight.mnw"
            cmp "$name/mid.png" "$name/loaded.png"
            cmp "$name/end.mnw" "$dir/end.mnw"
        fi
        (( ++count ))
    done
    (( count > 0 ))
    touch passed
    exit
fi
if [[ $BATTLE_SUITE == roster ]]; then
    player roster roster
    cmp roster/fight.mnw roster/mid.mnw
    player roster roster-replay roster/fight.mnw
    compare roster roster-replay
    touch passed
    exit
fi
player recovery recovery
cmp recovery/fight.mnw recovery/mid.mnw
player recovery replay recovery/fight.mnw
compare recovery replay
for stage in loss replacement; do
    for ext in mnw png; do
        cmp "recovery/$stage.$ext" "replay/$stage.$ext"
    done
done
player line line
if [[ $BATTLE_SUITE == tactics ]]; then
    touch passed
    exit
fi
encounter=$BATTLE_BUILD/encounter/native-encounter
"$encounter" run-combined-planner "$BATTLE_INSTALL" 0 0 32 32 17 0 base.mnw
player reference reference base.mnw
player reference restored reference/mid.mnw
compare reference restored
"$encounter" resume base.mnw 160 simulation.mnw
cmp simulation.mnw reference/end.mnw
player controls controls
player play live
cmp live/fight.mnw live/mid.mnw
player play cold live/fight.mnw
compare live cold
"$encounter" resume live/fight.mnw 1032 continued.mnw
cmp continued.mnw live/end.mnw
player defeat idle
player mana power
player mana reloaded power/fight.mnw
cmp power/fight.mnw power/mid.mnw
compare power reloaded
player turnover turnover power/branch.mnw
player veterancy veteran
player veterancy resumed veteran/fight.mnw
cmp veteran/fight.mnw veteran/mid.mnw
compare veteran resumed
cmp veteran/rank.png resumed/rank.png
cmp veteran/branch.png power/branch.png
cmp veteran/end.png power/end.png
player turnover reuse veteran/branch.mnw
player commander command
player commander restored-command command/fight.mnw
cmp command/fight.mnw command/mid.mnw
compare command restored-command
player roster roster
cmp roster/fight.mnw roster/mid.mnw
player roster roster-replay roster/fight.mnw
compare roster roster-replay
touch passed
