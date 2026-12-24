#!/usr/bin/env python3
"""Import an original Magic & Mayhem (1998) No-CD .sav/.vas campaign save into a pure-native JSON slot."""
import argparse
from datetime import datetime, timezone
import importlib.util
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
MAX_SAVE_BYTES = 2 * 1024 * 1024
SAV_MAGIC = 0x00564153
EXPECTED_VERSION = 20
EXPECTED_BUILD = 999
WIZARD_COUNT = 80
WIZARD_PREFIX_BYTES = 0x14A
WIZARD_RECORDS_BYTES = 1000
WIZARD_EXT_BYTES = 0x57C
PATHS_BYTES = 0x200
REALM_BYTES = 0x13DC
CONTROLLER_BYTES = 0x16C
GLOBALS_BYTES = 0x18
POST_GLOBALS_BYTES = 0x3268
ACTIVE_BATTLE_MARKER = 0x17
PURE_NATIVE_SCHEMA = 1

REALM_INDEX = {'celtic': 0, 'greek': 1, 'medieval': 2}
REALM_DEFAULT_REGIONS = ['celtic-1', 'greek-1', 'medieval-1']
REALM_CANONICAL_COUNT = {'celtic': 9, 'greek': 14, 'medieval': 17}
ALIGNMENT_NAMES = ('law', 'neutral', 'chaos')


def _load_cfg_codec():
    spec = importlib.util.spec_from_file_location('decode_cfg_codec', ROOT / 'tools/decode-cfg.py')
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _fixed_ascii(buf, offset, length):
    raw = buf[offset:offset + length]
    nul = raw.find(b'\x00')
    if nul >= 0:
        raw = raw[:nul]
    try:
        text = raw.decode('ascii')
    except UnicodeDecodeError as exc:
        raise ValueError('Non-ASCII text in original save') from exc
    if any(ord(ch) < 32 or ord(ch) == 127 for ch in text):
        raise ValueError('Non-printable control character in original save')
    return text


def decrypt_nocd_save(data):
    """Decrypt an encrypted No-CD .sav buffer or pass through a plain .vas buffer."""
    if len(data) < 20 or len(data) > MAX_SAVE_BYTES:
        raise ValueError(f'Save file size {len(data)} outside valid bounds (20..{MAX_SAVE_BYTES})')
    magic, version, build = struct.unpack_from('<3I', data, 0)
    if magic == SAV_MAGIC and version == EXPECTED_VERSION and build == EXPECTED_BUILD:
        return bytes(data)

    codec = _load_cfg_codec()
    seed = struct.unpack_from('<I', data, 0)[0]
    buf = bytearray(data)
    gen = codec.CipherGenerator(seed)
    off = 4
    while off + 4 <= len(buf):
        val = struct.unpack_from('<I', buf, off)[0] ^ gen.next()
        struct.pack_into('<I', buf, off, val)
        off += 4
    while off < len(buf):
        buf[off] ^= gen.next() & 0xFF
        off += 1

    plain_len, chk1, chk2, _reserved = struct.unpack_from('<4I', buf, 4)
    plain = bytes(buf[20:])
    if plain_len != len(plain):
        raise ValueError(f'Decrypted save payload length mismatch ({len(plain)} != {plain_len})')
    actual_chk = codec.alternating_checksum(plain)
    if chk1 != actual_chk or chk2 != actual_chk:
        raise ValueError('Encrypted .sav checksum verification failed')
    return plain


def parse_original_campaign_save(raw_bytes):
    """Strictly parse and validate an original No-CD .sav/.vas campaign save."""
    plain = decrypt_nocd_save(raw_bytes)
    if len(plain) < 12 + PATHS_BYTES:
        raise ValueError('Truncated campaign save header')
    magic, version, build = struct.unpack_from('<3I', plain, 0)
    if magic != SAV_MAGIC or version != EXPECTED_VERSION or build != EXPECTED_BUILD:
        raise ValueError(
            f'Unsupported save header (magic=0x{magic:08x}, version={version}, build={build})'
        )
    off = 12
    realm_cfg_path = _fixed_ascii(plain, off, 256)
    realm_short = _fixed_ascii(plain, off + 256, 256)
    off += PATHS_BYTES

    player = None
    active_wizards = 0
    for slot in range(WIZARD_COUNT):
        if off + WIZARD_PREFIX_BYTES + 4 > len(plain):
            raise ValueError(f'Truncated wizard record {slot}')
        prefix = plain[off:off + WIZARD_PREFIX_BYTES]
        off += WIZARD_PREFIX_BYTES

        entry_count = struct.unpack_from('<I', plain, off)[0]
        off += 4
        if entry_count > 42:
            raise ValueError(f'Wizard {slot} start-object entry count {entry_count} exceeds 42')
        entries_bytes = entry_count * 4
        if off + entries_bytes + WIZARD_RECORDS_BYTES + 12 > len(plain):
            raise ValueError(f'Truncated wizard {slot} records')
        off += entries_bytes + WIZARD_RECORDS_BYTES

        _l0, active_spells, list_cap = struct.unpack_from('<3I', plain, off)
        off += 12
        if list_cap > 256 or active_spells > list_cap:
            raise ValueError(f'Wizard {slot} invalid spell list ({active_spells}/{list_cap})')
        if off + list_cap * 4 + 1 > len(plain):
            raise ValueError(f'Truncated wizard {slot} spell list')
        spell_list = struct.unpack_from(f'<{list_cap}I', plain, off)[:active_spells]
        off += list_cap * 4

        has_ext = plain[off]
        off += 1
        if has_ext not in (0, 1):
            raise ValueError(f'Wizard {slot} invalid extension flag {has_ext}')
        grimoire_nonzero = 0
        if has_ext == 1:
            if off + WIZARD_EXT_BYTES > len(plain):
                raise ValueError(f'Truncated wizard {slot} extension')
            ext = plain[off:off + WIZARD_EXT_BYTES]
            off += WIZARD_EXT_BYTES
            for level in ext[:1240]:
                if level > 4:
                    raise ValueError(f'Wizard {slot} grimoire knowledge level {level} exceeds 4')
                if level > 0:
                    grimoire_nonzero += 1

        active = struct.unpack_from('<I', prefix, 0x00)[0] != 0
        secondary = struct.unpack_from('<I', prefix, 0x08)[0] != 0
        if active:
            active_wizards += 1
        if slot == 0:
            if not active or secondary:
                raise ValueError('Primary player wizard record is inactive or secondary')
            name = _fixed_ascii(prefix, 0x0C, 16)
            if not name:
                raise ValueError('Primary player wizard name is empty')
            max_mana, max_hp, ctrl_limit, magic_res, intel, combat_mod, _diff_mod = struct.unpack_from(
                '<7i', prefix, 0x3C
            )
            xp = struct.unpack_from('<I', prefix, 0x58)[0]
            if not (0 <= max_mana <= 1000 and 0 <= max_hp <= 800 and 0 <= ctrl_limit <= 40):
                raise ValueError('Primary player wizard stats out of campaign bounds')
            if xp > 1_000_000_000:
                raise ValueError('Primary player wizard experience out of bounds')
            talisman_counts = list(struct.unpack_from('<3I', prefix, 0xF0))
            if any(c > 7 for c in talisman_counts):
                raise ValueError('Primary player talisman count exceeds 7')
            seen_ing = set()
            ingredients = []
            for idx in range(25):
                item_id = struct.unpack_from('<I', prefix, 0x8C + idx * 4)[0]
                if item_id == 0xFFFFFFFF:
                    continue
                if item_id < 21:
                    if item_id in seen_ing:
                        raise ValueError(f'Duplicate spell ingredient {item_id} in wizard inventory')
                    seen_ing.add(item_id)
                    ingredients.append(item_id)
            seen_sp = set()
            unlocked_spells = []
            for sp in spell_list:
                if sp > 103:
                    raise ValueError(f'Unlocked spell ID {sp} exceeds catalog bound (103)')
                if sp in seen_sp:
                    raise ValueError(f'Duplicate unlocked spell ID {sp}')
                seen_sp.add(sp)
                unlocked_spells.append(sp)
            player = {
                'name': name,
                'max_mana': max_mana,
                'max_health': max_hp,
                'control_limit': ctrl_limit,
                'magic_resistance': magic_res,
                'intelligence': intel,
                'combat_modifier': combat_mod,
                'experience': xp,
                'talisman_counts': talisman_counts,
                'ingredients': ingredients,
                'unlocked_spells': unlocked_spells,
                'grimoire_nonzero': grimoire_nonzero,
            }

    if off + REALM_BYTES + CONTROLLER_BYTES + GLOBALS_BYTES + POST_GLOBALS_BYTES + 12 > len(plain):
        raise ValueError('Truncated realm/controller/globals section')

    realm_block = plain[off:off + REALM_BYTES]
    off += REALM_BYTES
    realm_name = _fixed_ascii(realm_block, 0, 256)
    realm_key = realm_name.lower()
    if realm_key not in REALM_INDEX:
        raise ValueError(f'Unsupported realm name in original save: {realm_name!r}')
    _r0, _r1, region_count = struct.unpack_from('<3i', realm_block, 0x100)
    expected_regions = REALM_CANONICAL_COUNT[realm_key]
    if region_count <= 0 or region_count > expected_regions:
        raise ValueError(f'Invalid region_count {region_count} for realm {realm_name}')
    region_owners = list(struct.unpack_from(f'<{region_count}i', realm_block, 0x138C))

    ctrl_block = plain[off:off + CONTROLLER_BYTES]
    off += CONTROLLER_BYTES
    ctrl_tals = list(struct.unpack_from('<3I', ctrl_block, 0))
    if any(c > 7 for c in ctrl_tals):
        raise ValueError('Spellbox controller talisman count exceeds 7')
    assignments = []
    for align_idx in range(3):
        for slot_idx in range(21):
            ing = struct.unpack_from('<i', ctrl_block, 12 + (align_idx * 21 + slot_idx) * 4)[0]
            if ing == -1:
                continue
            if slot_idx >= ctrl_tals[align_idx]:
                raise ValueError(
                    f'Dangling spellbox slot {slot_idx} >= talisman count {ctrl_tals[align_idx]} '
                    f'for {ALIGNMENT_NAMES[align_idx]}'
                )
            if not (0 <= ing < 21):
                raise ValueError(f'Invalid spellbox ingredient ID {ing}')
            assignments.append({
                'alignment': ALIGNMENT_NAMES[align_idx],
                'slot': slot_idx,
                'ingredient_id': ing,
            })

    globs_block = plain[off:off + GLOBALS_BYTES]
    off += GLOBALS_BYTES
    difficulty = struct.unpack_from('<I', globs_block, 0x14)[0]
    if difficulty > 3:
        raise ValueError(f'Campaign difficulty {difficulty} out of bounds (0..3)')

    off += POST_GLOBALS_BYTES
    _tail0, _tail1, world_marker = struct.unpack_from('<3I', plain, off)
    had_active_battle = (world_marker == ACTIVE_BATTLE_MARKER)

    return {
        'realm': realm_name,
        'realm_index': REALM_INDEX[realm_key],
        'realm_cfg_path': realm_cfg_path,
        'realm_short': realm_short,
        'difficulty': difficulty,
        'region_count': region_count,
        'region_owners': region_owners,
        'active_wizards': active_wizards,
        'player_wizard': player,
        'spellbox_talisman_counts': ctrl_tals,
        'spellbox_assignments': assignments,
        'had_active_battle': had_active_battle,
    }


def sanitize_slot_name(raw_name):
    base = Path(raw_name).stem.strip()
    cleaned = re.sub(r'[^A-Za-z0-9_-]+', '_', base).strip('_-')
    if not cleaned:
        cleaned = 'imported_campaign'
    return cleaned[:48]


def build_pure_native_campaign_json(parsed, source_label, strip_active_battle=False):
    if parsed['had_active_battle'] and not strip_active_battle:
        raise ValueError(
            'Refusing mid-battle original save (worldMarker=0x17): PE32 battle state is never '
            'restored into a live native simulation. Pass --strip-active-battle to import '
            'campaign progress only.'
        )

    realm_idx = parsed['realm_index']
    realm_prefix = ('celtic', 'greek', 'medieval')[realm_idx]
    player = parsed['player_wizard']
    difficulty = int(parsed['difficulty'])

    # Map player-owned regions (owner == 0) into completed region_progress entries.
    region_progress = {}
    region_difficulties = {}
    first_unowned = None
    for idx, owner in enumerate(parsed['region_owners'], start=1):
        rid = f'{realm_prefix}-{idx}'
        region_difficulties[rid] = difficulty
        if owner == 0:
            region_progress[rid] = {
                'best_experience': 0,
                'highest_difficulty': difficulty,
                'victories': 1,
                'attempts': 1,
            }
        elif first_unowned is None:
            first_unowned = rid

    selected = list(REALM_DEFAULT_REGIONS)
    selected[realm_idx] = first_unowned or f'{realm_prefix}-1'

    talisman_loadout = []
    for entry in parsed['spellbox_assignments']:
        talisman_loadout.append({
            'talisman_id': f"{entry['alignment']}-{entry['slot'] + 1}",
            'item_id': f"ingredient-{entry['ingredient_id']:02d}",
            'spell_id': 0,
            'alignment': entry['alignment'],
        })

    # Convert original wizard stats onto pure-native 6-element stats array
    # [Mana, Health, Control, Speed, Toughness, Combat].
    stats = [
        int(player['max_mana']),
        int(player['max_health']),
        int(player['control_limit']),
        45,
        int(player['magic_resistance']),
        int(player['combat_modifier']),
    ]

    return {
        'schema': PURE_NATIVE_SCHEMA,
        'campaign_id': 'original-sav-import',
        'wizard_name': player['name'],
        'active_realm': realm_idx,
        'selected_regions': selected,
        'experience_points': int(player['experience']),
        'total_experience_earned': int(player['experience']),
        'stats': stats,
        'region_difficulties': region_difficulties,
        'region_progress': region_progress,
        'talisman_loadout': talisman_loadout,
        'saved_utc': datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'),
        'imported_from': {
            'source': str(source_label),
            'realm': parsed['realm'],
            'difficulty': difficulty,
            'had_active_battle': parsed['had_active_battle'],
            'controlled_regions': len(region_progress),
            'total_regions': parsed['region_count'],
            'unlocked_spells': list(player['unlocked_spells']),
            'ingredients': list(player['ingredients']),
            'talisman_counts': list(player['talisman_counts']),
        },
    }


def import_save_file(sav_path, output_dir, slot_name=None, strip_active_battle=False, inspector=None):
    src = Path(sav_path)
    if src.is_symlink():
        raise ValueError(f'Refusing symlinked save file: {src}')
    if not src.is_file():
        raise ValueError(f'Save file not found: {src}')
    raw = src.read_bytes()
    parsed = parse_original_campaign_save(raw)

    # Optional cross-check against native C++ mnm-persistence-inspect binary when supplied.
    if inspector is not None:
        insp = Path(inspector)
        if not insp.is_file():
            raise ValueError(f'Inspector binary not found: {insp}')
        kind = 'vas-campaign' if src.suffix.lower() == '.vas' else 'sav-campaign'
        proc = subprocess.run(
            [str(insp), str(src.parent.resolve()), kind, src.name],
            capture_output=True, text=True, check=False,
        )
        if proc.returncode != 0:
            raise ValueError(f'Native persistence inspector rejected {src.name}: {proc.stderr.strip()}')
        native_doc = json.loads(proc.stdout)['campaign']
        if (native_doc['realm'] != parsed['realm'] or
                native_doc['difficulty'] != parsed['difficulty'] or
                native_doc['player_wizard']['name'] != parsed['player_wizard']['name'] or
                native_doc['player_wizard']['experience'] != parsed['player_wizard']['experience']):
            raise ValueError('Cross-check mismatch between Python importer and mnm-persistence-inspect')

    payload = build_pure_native_campaign_json(parsed, src.name, strip_active_battle=strip_active_battle)

    out_dir = Path(output_dir)
    if out_dir.is_symlink():
        raise ValueError(f'Refusing symlinked save output directory: {out_dir}')
    out_dir.mkdir(parents=True, exist_ok=True)
    slot = sanitize_slot_name(slot_name if slot_name else src.name)
    out_path = out_dir / f'{slot}.json'
    if out_path.is_symlink():
        raise ValueError(f'Refusing symlinked destination save: {out_path}')
    tmp_path = out_dir / f'.{slot}.json.tmp'
    tmp_path.write_text(json.dumps(payload, indent=2) + '\n', encoding='utf-8')
    tmp_path.replace(out_path)
    return out_path, payload


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sav', type=Path, help='Path to original No-CD .sav (or decrypted .vas) campaign save')
    parser.add_argument('--output-dir', type=Path, default=ROOT / 'working/native-player/campaign-saves',
                        help='Destination directory for pure-native campaign JSON saves')
    parser.add_argument('--slot', default=None, help='Output save slot name (defaults to input filename stem)')
    parser.add_argument('--strip-active-battle', action='store_true',
                        help='Allow importing campaign progress from a mid-battle .sav by stripping PE32 battle state')
    parser.add_argument('--inspector', type=Path, default=None,
                        help='Optional path to mnm-persistence-inspect binary for C++ cross-check')
    parser.add_argument('--json', action='store_true', help='Emit machine-readable import summary JSON')
    args = parser.parse_args(argv)
    try:
        out_path, payload = import_save_file(
            args.sav,
            args.output_dir,
            slot_name=args.slot,
            strip_active_battle=args.strip_active_battle,
            inspector=args.inspector,
        )
        summary = {
            'imported_save': str(out_path),
            'wizard_name': payload['wizard_name'],
            'active_realm': payload['active_realm'],
            'experience_points': payload['experience_points'],
            'controlled_regions': payload['imported_from']['controlled_regions'],
            'total_regions': payload['imported_from']['total_regions'],
            'unlocked_spells': len(payload['imported_from']['unlocked_spells']),
            'had_active_battle': payload['imported_from']['had_active_battle'],
        }
        if args.json:
            print(json.dumps(summary, indent=2))
        else:
            print(
                f"Imported '{payload['wizard_name']}' ({payload['imported_from']['realm']}, "
                f"{summary['controlled_regions']}/{summary['total_regions']} regions, "
                f"{summary['experience_points']} XP, {summary['unlocked_spells']} spells) -> {out_path}"
            )
        return 0
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        print('Original save import refused: ' + str(exc), file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
