#!/usr/bin/env bash

set -Eeuo pipefail

SCRIPT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
REPO_DIR=$(cd -- "$SCRIPT_DIR/.." && pwd -P)
ORIGINAL_DIR="$REPO_DIR/original"
MEDIA_SOURCE="$ORIGINAL_DIR/MagicMayhem_CD"
NOCD_SOURCE="$ORIGINAL_DIR/Arcane_Nocd"
WORKING_DIR="$REPO_DIR/working"
MEDIA_DEST="$WORKING_DIR/source-disc"
CLEAN_DEST="$WORKING_DIR/game-clean"
NOCD_DEST="$WORKING_DIR/game-nocd"
MANIFEST_DIR="$WORKING_DIR/manifests"
PLAYER_MARKER="$MANIFEST_DIR/player-setup.json"
EXPECTED_NOCD_CHAOS_SHA256='40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
EXPECTED_DX6_SHA256='a9daa6ec591514337ccfa3df83e363bfa29010ffccf654c0e14ff55dabf98f81'
TEMPORARY_PATH=
ASSUME_YES=0
PLAYER_MODE=0
EXPLICIT_NOCD_DIR=0
NOCD_ENABLED=1
ISO_SOURCE=
DX6_VERIFIED=0

usage() {
    cat <<'EOF'
Usage: ./tools/prepare-working.sh [auto] [--player] [--from-iso FILE] [--cd-dir DIR] [--nocd-dir DIR] [--yes]
       ./tools/prepare-working.sh stage-media [--player] [--from-iso FILE] [--cd-dir DIR]
       ./tools/prepare-working.sh install [--player] [--from-iso FILE] [--cd-dir DIR] [--nocd-dir DIR] [--from-installed DIR] [--yes]
       ./tools/prepare-working.sh verify [--player]

Commands:
  auto         Complete missing preparation steps, or verify an existing build
               (default).
  stage-media  Stage the CD contents into working/source-disc.
  install      Build working/game-clean (and working/game-nocd when No-CD
               inputs are present or outside --player mode). By default this
               requires unshield to extract the InstallShield 4/5 data1.cab.
  verify       Verify all existing working-tree manifests.

Options:
  --player     Pure-native player setup: extract game data assets into
               working/game-clean without requiring Wine, a No-CD Chaos.exe,
               or a full research/original-files.tsv manifest match. When
               --nocd-dir (or original/Arcane_Nocd) is present, also validates
               the pinned No-CD Chaos.exe SHA-256 and builds working/game-nocd
               for optional --wine-hosted launches.
  --from-iso FILE
               Extract a standard ISO 9660 disc image into working/source-disc
               using 7z without modifying original/. Implies --player.
  --cd-dir DIRECTORY
               Path to an extracted CD directory (default:
               original/MagicMayhem_CD). Implies --player.
  --nocd-dir DIRECTORY
               Optional path to the No-CD directory containing Chaos.exe and
               CDROMDrive.cfg (default: original/Arcane_Nocd when present).
               Implies --player.
  --from-installed DIRECTORY
               Use a clean, already-installed game directory instead of
               extracting data1.cab. Its complete contents are copied.
  --yes        Confirm replacement of existing generated installations without
               an interactive prompt.

Existing generated installations are verified by the default command and are
only replaced by an explicit install after confirmation.
EOF
}

die() {
    printf 'Error: %s\n' "$*" >&2
    exit 1
}

cleanup() {
    if [[ -n $TEMPORARY_PATH && -e $TEMPORARY_PATH ]]; then
        rm -rf -- "$TEMPORARY_PATH"
    fi
}

sha256_file() {
    local digest
    digest=$(sha256sum -- "$1")
    printf '%s\n' "${digest%% *}"
}

confirm_install_replacement() {
    local answer
    (( ASSUME_YES )) && return 0
    if [[ ! -t 0 ]]; then
        printf 'Refusing to replace existing working installations without a terminal; rerun with --yes.\n' >&2
        return 1
    fi
    read -r -p 'Replace working/game-clean and working/game-nocd? [y/N] ' answer
    [[ $answer == [yY] || $answer == [yY][eE][sS] ]]
}

remove_generated_install() {
    local target=$1
    case $target in
        "$CLEAN_DEST"|"$NOCD_DEST"|"$MEDIA_DEST")
            [[ ! -e $target ]] || find "$target" -depth -delete
            ;;
        *) die "Refusing to remove unexpected path: $target" ;;
    esac
}

tree_manifest() {
    local root=$1 destination=$2 file relative size digest
    printf 'sha256\tsize\tpath\n' >"$destination"
    while IFS= read -r -d '' file; do
        relative=${file#"$root/"}
        size=$(stat -c '%s' -- "$file")
        digest=$(sha256sum -- "$file")
        digest=${digest%% *}
        printf '%s\t%s\t%s\n' "$digest" "$size" "$relative" >>"$destination"
    done < <(find "$root" -type f -print0 | LC_ALL=C sort -z)
}

write_manifest() {
    local root=$1 name=$2 temporary
    mkdir -p -- "$MANIFEST_DIR"
    temporary=$(mktemp "$MANIFEST_DIR/${name}.tsv.partial.XXXXXX")
    tree_manifest "$root" "$temporary"
    mv -f -- "$temporary" "$MANIFEST_DIR/${name}.tsv"
    chmod 0644 -- "$MANIFEST_DIR/${name}.tsv"
}

write_player_marker() {
    local temporary dx6_json
    mkdir -p -- "$MANIFEST_DIR"
    dx6_json=false
    (( DX6_VERIFIED )) && dx6_json=true
    temporary=$(mktemp "$MANIFEST_DIR/player-setup.json.partial.XXXXXX")
    if (( NOCD_ENABLED )); then
        cat >"$temporary" <<EOF
{
  "schema": 1,
  "mode": "player",
  "nocd_chaos_sha256": "$EXPECTED_NOCD_CHAOS_SHA256",
  "dx6_source_verified": $dx6_json
}
EOF
    else
        cat >"$temporary" <<EOF
{
  "schema": 1,
  "mode": "player",
  "pure_native_only": true,
  "nocd_installed": false,
  "dx6_source_verified": $dx6_json
}
EOF
    fi
    mv -f -- "$temporary" "$PLAYER_MARKER"
    chmod 0644 -- "$PLAYER_MARKER"
}

verify_tree() {
    local root=$1 manifest=$2 temporary
    [[ -d $root ]] || die "Working directory not found: $root"
    [[ -f $manifest ]] || die "Working manifest not found: $manifest"
    temporary=$(mktemp "$WORKING_DIR/.manifest.verify.XXXXXX")
    tree_manifest "$root" "$temporary"
    if ! cmp -s -- "$manifest" "$temporary"; then
        diff -u -- "$manifest" "$temporary" >&2 || true
        rm -f -- "$temporary"
        die "Working tree does not match its manifest: $root"
    fi
    rm -f -- "$temporary"
    printf 'Verified %s\n' "${root#"$REPO_DIR/"}"
}

verify_player_nocd() {
    local chaos="$NOCD_SOURCE/Chaos.exe" cfg="$NOCD_SOURCE/CDROMDrive.cfg" actual
    [[ -d $NOCD_SOURCE ]] || die "No-CD directory not found: $NOCD_SOURCE (supply --nocd-dir DIRECTORY or place files in original/Arcane_Nocd)"
    [[ -f $chaos && ! -L $chaos ]] || die "No-CD Chaos.exe not found: $chaos"
    actual=$(sha256_file "$chaos")
    [[ $actual == "$EXPECTED_NOCD_CHAOS_SHA256" ]] ||
        die "No-CD Chaos.exe SHA-256 mismatch at $chaos (got $actual, expected $EXPECTED_NOCD_CHAOS_SHA256)"
    [[ -f $cfg && ! -L $cfg ]] || die "No-CD CDROMDrive.cfg not found: $cfg"
}

verify_player_dx6() {
    local root=$1 dx6 actual
    DX6_VERIFIED=0
    dx6="$root/DirectX6/Win95/Dx6eng.exe"
    if [[ -f $dx6 && ! -L $dx6 ]]; then
        actual=$(sha256_file "$dx6")
        [[ $actual == "$EXPECTED_DX6_SHA256" ]] ||
            die "DirectX6 archive SHA-256 mismatch at $dx6 (got $actual, expected $EXPECTED_DX6_SHA256)"
        DX6_VERIFIED=1
        return
    fi
    if (( NOCD_ENABLED )); then
        printf 'Note: %s not found; not needed for pure-native ./run-native.sh (only needed for optional --wine-hosted DirectPlay).\n' "$dx6" >&2
    fi
}

verify_originals() {
    if (( PLAYER_MODE )); then
        return 0
    fi
    "$SCRIPT_DIR/original-manifest.sh" verify
}

stage_media() {
    local expected actual
    verify_originals
    mkdir -p -- "$WORKING_DIR" "$MANIFEST_DIR"

    if [[ -n $ISO_SOURCE ]]; then
        [[ -f $ISO_SOURCE ]] || die "ISO file not found: $ISO_SOURCE"
        command -v 7z >/dev/null 2>&1 || die '7z is required to extract --from-iso FILE'
        if [[ -d $MEDIA_DEST ]]; then
            if [[ -f $MANIFEST_DIR/source-disc.tsv ]]; then
                verify_tree "$MEDIA_DEST" "$MANIFEST_DIR/source-disc.tsv"
                verify_player_dx6 "$MEDIA_DEST"
                printf 'Source media is already staged.\n'
                return
            fi
            die "Existing working/source-disc lacks a manifest; remove it before staging from ISO"
        fi
        [[ ! -e $MEDIA_DEST ]] || die "Output exists and is not a directory: $MEDIA_DEST"
        TEMPORARY_PATH=$(mktemp -d "$WORKING_DIR/.source-disc.partial.XXXXXX")
        trap cleanup EXIT
        7z x -y "-o$TEMPORARY_PATH" -- "$ISO_SOURCE" >/dev/null ||
            die "7z could not extract ISO: $ISO_SOURCE"
        [[ -f $TEMPORARY_PATH/data1.cab || -d $TEMPORARY_PATH/Realms ]] ||
            die "Extracted ISO does not look like a Magic & Mayhem CD (missing data1.cab and Realms/): $ISO_SOURCE"
        verify_player_dx6 "$TEMPORARY_PATH"
        mv -- "$TEMPORARY_PATH" "$MEDIA_DEST"
        TEMPORARY_PATH=
        trap - EXIT
        write_manifest "$MEDIA_DEST" source-disc
        printf 'Staged source media from ISO at %s\n' "${MEDIA_DEST#"$REPO_DIR/"}"
        return
    fi

    [[ -d $MEDIA_SOURCE ]] || die "CD source directory not found: $MEDIA_SOURCE (supply --from-iso FILE, --cd-dir DIRECTORY, or place extracted CD files in original/MagicMayhem_CD)"

    if [[ -d $MEDIA_DEST ]]; then
        if [[ ! -f $MANIFEST_DIR/source-disc.tsv ]]; then
            expected=$(mktemp "$WORKING_DIR/.source.expected.XXXXXX")
            actual=$(mktemp "$WORKING_DIR/.source.actual.XXXXXX")
            tree_manifest "$MEDIA_SOURCE" "$expected"
            tree_manifest "$MEDIA_DEST" "$actual"
            if ! cmp -s -- "$expected" "$actual"; then
                rm -f -- "$expected" "$actual"
                die 'Staged source media differs from the source directory'
            fi
            rm -f -- "$expected"
            mv -f -- "$actual" "$MANIFEST_DIR/source-disc.tsv"
            chmod 0644 -- "$MANIFEST_DIR/source-disc.tsv"
        fi
        verify_tree "$MEDIA_DEST" "$MANIFEST_DIR/source-disc.tsv"
        (( PLAYER_MODE )) && verify_player_dx6 "$MEDIA_DEST"
        printf 'Source media is already staged.\n'
        return
    fi
    [[ ! -e $MEDIA_DEST ]] || die "Output exists and is not a directory: $MEDIA_DEST"

    TEMPORARY_PATH=$(mktemp -d "$WORKING_DIR/.source-disc.partial.XXXXXX")
    trap cleanup EXIT
    cp -a --reflink=auto -- "$MEDIA_SOURCE/." "$TEMPORARY_PATH/"

    expected=$(mktemp "$WORKING_DIR/.source.expected.XXXXXX")
    actual=$(mktemp "$WORKING_DIR/.source.actual.XXXXXX")
    tree_manifest "$MEDIA_SOURCE" "$expected"
    tree_manifest "$TEMPORARY_PATH" "$actual"
    if ! cmp -s -- "$expected" "$actual"; then
        rm -f -- "$expected" "$actual"
        die 'Staged source media differs from the source directory'
    fi
    rm -f -- "$expected"
    (( PLAYER_MODE )) && verify_player_dx6 "$TEMPORARY_PATH"

    mv -- "$TEMPORARY_PATH" "$MEDIA_DEST"
    TEMPORARY_PATH=
    trap - EXIT
    mv -f -- "$actual" "$MANIFEST_DIR/source-disc.tsv"
    chmod 0644 -- "$MANIFEST_DIR/source-disc.tsv"
    verify_originals
    printf 'Staged source media at %s\n' "${MEDIA_DEST#"$REPO_DIR/"}"
}

copy_cd_resident_assets() {
    local game_root=$1 directory
    for directory in Realms FMV; do
        if [[ -d $MEDIA_DEST/$directory ]]; then
            mkdir -p -- "$game_root/$directory"
            cp -a --reflink=auto -- "$MEDIA_DEST/$directory/." "$game_root/$directory/"
        fi
    done
}

validate_install() {
    local game_root=$1 require_exe=${2:-1}
    if (( require_exe )); then
        [[ -f $game_root/Chaos.exe ]] || die "Installed tree lacks Chaos.exe: $game_root"
    fi
    [[ -d $game_root/CFG || -d $game_root/Cfg || -d $game_root/cfg ]] ||
        die "Installed tree lacks its CFG directory: $game_root"
    [[ -d $game_root/Realms || -d $game_root/realms ]] ||
        die "Installed tree lacks its Realms directory: $game_root"
}

extract_installshield() {
    local destination=$1 raw_extract=$2 log_file=$3 group_name target_path group_source group_dest
    command -v unshield >/dev/null 2>&1 || die \
        'unshield is required for data1.cab; install it or use --from-installed DIRECTORY'

    mkdir -p -- "$MANIFEST_DIR"
    if ! unshield t "$MEDIA_DEST/data1.cab" >"$log_file" 2>&1; then
        cp -- "$log_file" "$MANIFEST_DIR/unshield.failed.log"
        die 'unshield could not validate data1.cab; see working/manifests/unshield.failed.log'
    fi
    if ! unshield -d "$raw_extract" x "$MEDIA_DEST/data1.cab" >>"$log_file" 2>&1; then
        cp -- "$log_file" "$MANIFEST_DIR/unshield.failed.log"
        die 'unshield could not extract data1.cab; see working/manifests/unshield.failed.log'
    fi

    # InstallShield stores the destination mapping in setup metadata, while
    # unshield emits one sanitized top-level directory per file group. Rebuild
    # the installer's maximum-install layout explicitly and deterministically.
    while IFS='|' read -r group_name target_path; do
        group_source="$raw_extract/$group_name"
        if [[ ! -d $group_source ]]; then
            cp -- "$log_file" "$MANIFEST_DIR/unshield.failed.log"
            die "Expected InstallShield file group is missing: $group_name"
        fi
        if [[ $target_path == . ]]; then
            group_dest=$destination
        else
            group_dest="$destination/$target_path"
            mkdir -p -- "$group_dest"
        fi
        cp -a --reflink=auto -- "$group_source/." "$group_dest/"
    done <<'EOF'
Program_Executable_Files|.
Program_DLLs|.
Readme_Files|.
Configuration_Files|CFG
Creature_Files|Creatures
Bitmaps|Bitmaps
Cursors|Cursors
Realms|Realms
Sound_Files|Sounds
Sprite_Files|Sprites
Text_Files|Text
Wizard_Files|Wizards
AI_Experience_Files|AI
Interface_Screens_-_Generic|Interface
Interface_Screens_-_Low_Res|Interface
Interface_Screens_-_High_Res|Interface
Portraits_-_Low_Res|Portraits/640x480
Portraits_-_High_Res|Portraits/800x600
SpeechBox_-_Low_Res|SpeechBox/640x480
SpeechBox_-_High_Res|SpeechBox/800x600
EOF
}

install_game() {
    local installed_source=${1:-} build_root clean_build nocd_build raw_extract log_file replace_existing=0
    NOCD_ENABLED=1
    if (( PLAYER_MODE )); then
        if (( EXPLICIT_NOCD_DIR )) || [[ -d $NOCD_SOURCE ]]; then
            verify_player_nocd
        else
            NOCD_ENABLED=0
        fi
    fi

    if [[ -n $installed_source && $PLAYER_MODE -eq 1 && -z $ISO_SOURCE && ! -d $MEDIA_SOURCE ]]; then
        mkdir -p -- "$WORKING_DIR" "$MANIFEST_DIR"
        if [[ -d $MEDIA_DEST ]]; then
            verify_player_dx6 "$MEDIA_DEST"
        else
            verify_player_dx6 "$ORIGINAL_DIR/MagicMayhem_CD"
        fi
    else
        stage_media
    fi

    if [[ -e $CLEAN_DEST || -e $NOCD_DEST ]]; then
        if ! confirm_install_replacement; then
            printf 'Installation replacement cancelled.\n' >&2
            return 1
        fi
        replace_existing=1
    fi

    TEMPORARY_PATH=$(mktemp -d "$WORKING_DIR/.install.partial.XXXXXX")
    trap cleanup EXIT
    build_root=$TEMPORARY_PATH
    clean_build="$build_root/game-clean"
    nocd_build="$build_root/game-nocd"
    raw_extract="$build_root/cabinet-raw"
    log_file="$build_root/unshield.log"
    mkdir -p -- "$clean_build"

    if [[ -n $installed_source ]]; then
        [[ -d $installed_source ]] || die "Installed source is not a directory: $installed_source"
        cp -a --reflink=auto -- "$installed_source/." "$clean_build/"
    else
        mkdir -p -- "$raw_extract"
        extract_installshield "$clean_build" "$raw_extract" "$log_file"
    fi

    copy_cd_resident_assets "$clean_build"
    validate_install "$clean_build" "$NOCD_ENABLED"

    if (( NOCD_ENABLED )); then
        cp -a --reflink=auto -- "$clean_build" "$nocd_build"
        cp -a -- "$NOCD_SOURCE/Chaos.exe" "$nocd_build/Chaos.exe"
        cp -a -- "$NOCD_SOURCE/CDROMDrive.cfg" "$nocd_build/CDROMDrive.cfg"
        validate_install "$nocd_build" 1
    fi

    if (( replace_existing )); then
        remove_generated_install "$CLEAN_DEST"
        remove_generated_install "$NOCD_DEST"
    fi
    mv -- "$clean_build" "$CLEAN_DEST"
    if (( NOCD_ENABLED )); then
        mv -- "$nocd_build" "$NOCD_DEST"
    else
        rm -f -- "$MANIFEST_DIR/game-nocd.tsv"
    fi
    if [[ -f $log_file ]]; then
        mkdir -p -- "$MANIFEST_DIR"
        mv -- "$log_file" "$MANIFEST_DIR/unshield.log"
    fi
    cleanup
    TEMPORARY_PATH=
    trap - EXIT

    write_manifest "$CLEAN_DEST" game-clean
    if (( NOCD_ENABLED )); then
        write_manifest "$NOCD_DEST" game-nocd
    fi
    if (( PLAYER_MODE )); then
        write_player_marker
    else
        rm -f -- "$PLAYER_MARKER"
    fi
    verify_originals
    verify_tree "$CLEAN_DEST" "$MANIFEST_DIR/game-clean.tsv"
    if (( NOCD_ENABLED )); then
        verify_tree "$NOCD_DEST" "$MANIFEST_DIR/game-nocd.tsv"
    fi
    if (( PLAYER_MODE )); then
        if (( NOCD_ENABLED )); then
            printf 'Prepared clean and no-CD working installations (player mode).\n'
        else
            printf 'Prepared pure-native game assets at working/game-clean (player mode; no Wine or No-CD required).\n'
        fi
    else
        printf 'Prepared clean and no-CD working installations.\n'
    fi
}

verify_working() {
    local actual
    verify_originals
    [[ ! -d $MEDIA_DEST ]] || verify_tree "$MEDIA_DEST" "$MANIFEST_DIR/source-disc.tsv"
    [[ ! -d $CLEAN_DEST ]] || verify_tree "$CLEAN_DEST" "$MANIFEST_DIR/game-clean.tsv"
    [[ ! -d $NOCD_DEST ]] || verify_tree "$NOCD_DEST" "$MANIFEST_DIR/game-nocd.tsv"
    if (( PLAYER_MODE )) && [[ -f $NOCD_DEST/Chaos.exe ]]; then
        actual=$(sha256_file "$NOCD_DEST/Chaos.exe")
        [[ $actual == "$EXPECTED_NOCD_CHAOS_SHA256" ]] ||
            die "Working No-CD Chaos.exe SHA-256 mismatch (got $actual, expected $EXPECTED_NOCD_CHAOS_SHA256)"
    fi
}

auto_prepare() {
    if [[ -d $CLEAN_DEST ]] && { [[ -d $NOCD_DEST && -d $MEDIA_DEST ]] || (( PLAYER_MODE )); }; then
        verify_working
    else
        install_game "$installed_source"
    fi
}

command_name=auto
installed_source=
if [[ $# -gt 0 ]]; then
    case $1 in
        auto|stage-media|install|verify)
            command_name=$1
            shift
            ;;
        -h|--help|help)
            usage
            exit 0
            ;;
    esac
fi

while [[ $# -gt 0 ]]; do
    case $1 in
        --player)
            PLAYER_MODE=1
            shift
            ;;
        --from-iso)
            [[ $# -ge 2 ]] || { usage >&2; exit 2; }
            ISO_SOURCE=$2
            PLAYER_MODE=1
            shift 2
            ;;
        --cd-dir)
            [[ $# -ge 2 ]] || { usage >&2; exit 2; }
            MEDIA_SOURCE=$2
            PLAYER_MODE=1
            shift 2
            ;;
        --nocd-dir)
            [[ $# -ge 2 ]] || { usage >&2; exit 2; }
            NOCD_SOURCE=$2
            EXPLICIT_NOCD_DIR=1
            PLAYER_MODE=1
            shift 2
            ;;
        --from-installed)
            [[ $# -ge 2 ]] || { usage >&2; exit 2; }
            installed_source=$2
            shift 2
            ;;
        --yes)
            ASSUME_YES=1
            shift
            ;;
        -h|--help|help)
            usage
            exit 0
            ;;
        *) usage >&2; exit 2 ;;
    esac
done

case $command_name in
    auto)
        auto_prepare
        ;;
    stage-media)
        [[ -z $installed_source ]] || { usage >&2; exit 2; }
        stage_media
        ;;
    install)
        install_game "$installed_source"
        ;;
    verify)
        [[ -z $installed_source ]] || { usage >&2; exit 2; }
        verify_working
        ;;
    *) usage >&2; exit 2 ;;
esac
