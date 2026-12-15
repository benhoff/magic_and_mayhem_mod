#!/usr/bin/env python3
"""Independent verification of sav-campaign / vas-campaign semantic save decoding."""
import importlib.util
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('cfg_codec', REPO / 'tools/decode-cfg.py')
codec = importlib.util.module_from_spec(spec)
spec.loader.exec_module(codec)


def pack_nocd_save(plain, seed=0x13579bdf):
    raw = struct.pack(
        '<5I',
        seed,
        len(plain),
        codec.alternating_checksum(plain),
        codec.alternating_checksum(plain),
        0,
    ) + plain
    data = bytearray(raw)
    gen = codec.CipherGenerator(seed)
    off = 4
    while off + 4 <= len(data):
        struct.pack_into('<I', data, off, struct.unpack_from('<I', data, off)[0] ^ gen.next())
        off += 4
    for _ in range(len(data) - off):
        data[off] ^= gen.next() & 0xff
    return bytes(data)


def make_wizard(active=False, name='', mana=50, hp=200, ctrl=15, xp=0,
                tals=(0, 0, 0), inv=(), spells=(), grimoire=None):
    prefix = bytearray(0x14a)
    struct.pack_into('<3I', prefix, 0, 1 if active else 0, 1 if active else 0, 0)
    enc_name = name.encode('ascii')[:15]
    prefix[0x0c:0x0c + len(enc_name)] = enc_name
    struct.pack_into('<5i', prefix, 0x3c, mana, hp, ctrl, 45, 45)
    struct.pack_into('<I', prefix, 0x58, xp)
    for i in range(25):
        val = inv[i] if i < len(inv) else 0xffffffff
        struct.pack_into('<I', prefix, 0x8c + i * 4, val)
    struct.pack_into('<3I', prefix, 0xf0, *tals)
    struct.pack_into('<2I', prefix, 0xfc, 1, 0)
    prefix[0x104:0x10a] = b'noname'

    lst = [0] * 30
    for i, sp in enumerate(spells):
        lst[i] = sp
    ext = b'\x01' + bytes(grimoire) if grimoire is not None else b'\x00'
    return (
        bytes(prefix)
        + struct.pack('<I', 0)
        + bytes(1000)
        + struct.pack('<3I', len(spells), len(spells), len(lst))
        + struct.pack(f'<{len(lst)}I', *lst)
        + ext
    )


def build_synthetic_greek_save(difficulty=2, bad_controller=False):
    paths = bytearray(0x200)
    paths[:22] = b'realms\\Greek\\Greek.CFG'
    paths[256:261] = b'greek'

    grim = bytearray(0x57c)
    grim[7] = 3
    grim[500] = 4

    wizards = [
        make_wizard(
            active=True,
            name='Cornelius',
            mana=125,
            hp=460,
            ctrl=22,
            xp=208,
            tals=(3, 3, 2),
            inv=(1, 3, 4, 2, 9, 7, 23, 0, 5, 10, 13),
            spells=(2, 41, 83, 44, 19, 17, 11, 10),
            grimoire=grim,
        )
    ] + [make_wizard() for _ in range(79)]

    realm = bytearray(0x13dc)
    realm[:5] = b'Greek'
    struct.pack_into('<3i', realm, 0x100, 0, 13, 14)
    realm[0x10c:0x10c + 28] = b'realms\\medieval\\medieval.cfg'
    for i in range(13):
        realm[0x84c + i * 16:0x84c + i * 16 + 15] = b'<_wizard_name_>'
        struct.pack_into('<i', realm, 0xd4c + i * 4, 1 if (i == 0 or i >= 8) else 0)
        struct.pack_into('<i', realm, 0xe8c + i * 4, 1 if i == 0 else 5)
        struct.pack_into('<i', realm, 0xfcc + i * 4, 8 if i == 0 else i)
        struct.pack_into('<i', realm, 0x110c + i * 4, 8 if i == 0 else i)
        struct.pack_into('<i', realm, 0x124c + i * 4, 0 if i == 0 else i + 8)
    owners = (0, 0, 0, 0, 0, 0, 0, 8, 9, 10, 11, 12, 0, 12)
    for i, owner in enumerate(owners):
        struct.pack_into('<i', realm, 0x138c + i * 4, owner)

    ctrl = bytearray(0x16c)
    struct.pack_into('<3I', ctrl, 0, 3, 3, 2)
    for i in range(63 + 25):
        struct.pack_into('<i', ctrl, 12 + i * 4, -1)
    for slot_idx, ing in ((0, 10), (1, 1), (2, 5), (21, 13), (22, 4), (23, 0), (42, 9), (43, 3)):
        struct.pack_into('<i', ctrl, 12 + slot_idx * 4, ing)
    if bad_controller:
        struct.pack_into('<i', ctrl, 12 + 3 * 4, 2)  # Dangling Law slot 3 (>= count 3).
    else:
        struct.pack_into('<i', ctrl, 12 + 63 * 4 + 0, 2)
        struct.pack_into('<i', ctrl, 12 + 63 * 4 + 4, 7)

    globs = bytearray(0x18)
    struct.pack_into('<I', globs, 0x14, difficulty)

    return (
        struct.pack('<3I', 0x00564153, 20, 999)
        + bytes(paths)
        + b''.join(wizards)
        + bytes(realm)
        + bytes(ctrl)
        + bytes(globs)
        + bytes(0x3268)
        + struct.pack('<3I', 5800, 3970, 0)
    )


def inspect(binary, root, kind, relpath):
    return subprocess.run([str(binary), str(root), kind, str(relpath)], capture_output=True, text=True)


def main():
    if len(sys.argv) != 2:
        raise SystemExit('Usage: test-save-campaign-import.py PATH_TO_MNM_PERSISTENCE_INSPECT')
    binary = Path(sys.argv[1])
    with tempfile.TemporaryDirectory(prefix='mnm-save-campaign-') as tmp:
        root = Path(tmp)
        vas = build_synthetic_greek_save()
        sav = pack_nocd_save(vas)
        (root / 'greek.vas').write_bytes(vas)
        (root / 'greek.sav').write_bytes(sav)

        r_vas = inspect(binary, root, 'vas-campaign', 'greek.vas')
        assert r_vas.returncode == 0, r_vas.stderr
        r_sav = inspect(binary, root, 'sav-campaign', 'greek.sav')
        assert r_sav.returncode == 0, r_sav.stderr
        d_vas = json.loads(r_vas.stdout)['campaign']
        d_sav = json.loads(r_sav.stdout)['campaign']
        assert d_vas == d_sav, 'vas-campaign and sav-campaign disagreed'
        assert d_sav['realm'] == 'Greek'
        assert d_sav['difficulty'] == 2
        assert d_sav['region_count'] == 14
        assert d_sav['player_wizard']['name'] == 'Cornelius'
        assert d_sav['player_wizard']['experience'] == 208
        assert d_sav['player_wizard']['talisman_counts'] == [3, 3, 2]
        assert d_sav['player_wizard']['unlocked_spells'] == [2, 41, 83, 44, 19, 17, 11, 10]
        assert d_sav['player_wizard']['other_inventory'] == [23]
        assert d_sav['player_wizard']['grimoire_nonzero'] == 2
        assert d_sav['spellbox']['populated'] is True
        assert len(d_sav['spellbox']['assignments']) == 8
        assert d_sav['spellbox']['shelf_ingredients'] == [2, 7]

        # Negative controls must fail with exit code 2.
        for name, raw in [
            ('bad-diff.sav', pack_nocd_save(build_synthetic_greek_save(difficulty=4))),
            ('bad-ctrl.sav', pack_nocd_save(build_synthetic_greek_save(bad_controller=True))),
        ]:
            (root / name).write_bytes(raw)
            bad = inspect(binary, root, 'sav-campaign', name)
            assert bad.returncode == 2, f'malformed {name} was accepted'

    print('sav-campaign / vas-campaign independent comparison passed.')


if __name__ == '__main__':
    main()
