#!/usr/bin/env bash
set -Eeuo pipefail
REPO_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
# Help, readiness doctor, and offline .sav import must work without Wine,
# a prepared installation, or a storage reservation.
if [[ ${1:-} == --help || ${1:-} == -h || ${1:-} == --doctor || ${1:-} == --import-sav ]]; then
    exec python3 -B "$REPO_DIR/tools/run-native-game.py" "$@"
fi
# Opt into the workspace storage guard when a local policy exists or an explicit
# policy is supplied; end-user launches without a policy run directly.
LOCAL_STORAGE_POLICY="$REPO_DIR/working/storage-policy-local.json"
STORAGE_POLICY="${MNM_WORKING_STORAGE_POLICY:-}"
if [[ -z "$STORAGE_POLICY" && -f "$LOCAL_STORAGE_POLICY" ]]; then
    STORAGE_POLICY="$LOCAL_STORAGE_POLICY"
fi
if [[ -n "$STORAGE_POLICY" && "$STORAGE_POLICY" != "off" && -f "$REPO_DIR/tools/working-retention.py" ]]; then
    export MNM_WORKING_STORAGE_POLICY="$STORAGE_POLICY"
    exec python3 -B "$REPO_DIR/tools/working-retention.py" \
        --policy "$MNM_WORKING_STORAGE_POLICY" \
        run --reserve-gib 4 -- \
        python3 -B "$REPO_DIR/tools/run-native-game.py" "$@"
fi
export MNM_WORKING_STORAGE_POLICY="off"
exec python3 -B "$REPO_DIR/tools/run-native-game.py" "$@"
