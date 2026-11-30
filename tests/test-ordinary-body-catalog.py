#!/usr/bin/env python3
"""Check family slices and independent launcher admission for the body cache."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
import live_terrain_handoff as handoff


def sprite(path, frame_count):
    path.parent.mkdir(parents=True, exist_ok=True)
    frames = [struct.pack('<10I', 40, 0, 0, index, 0, 0, 0, 0, 0, 0)
              for index in range(frame_count)]
    table = struct.pack(f'<{frame_count}I', *(index*40 for index in range(frame_count)))
    body = table+b''.join(frames)
    path.write_bytes(struct.pack('<4s5I', b'SPR\0', 24+len(body), 4, frame_count, 0, 0)+body)


class OrdinaryBodyCatalog(unittest.TestCase):
    def test_family_slices_and_independent_digest_admission(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            game = output/'game'
            redcap, skeleton, zombie = (game/handoff.BODY_SPRITES[family] for family in (10, 11, 14))
            sprite(redcap, 2)
            sprite(skeleton, 3)
            sprite(zombie, 4)
            proof = handoff.prepare_redcap_cache(output, game)
            self.assertEqual(proof['asset_paths'],
                             {str(family): handoff.BODY_SPRITES[family].as_posix()
                              for family in (10, 11, 14)})
            self.assertEqual(set(proof['asset_paths']), set(proof['sprites']))
            cache = (output/handoff.REDCAP_CACHE_NAME).read_bytes()
            self.assertEqual(struct.unpack_from('<8s8I', cache),
                             (b'MNMOBC02', len(cache), 2, 0x40209ca7, 3, 0, 0, 0, 0))
            offset = 40+32*32*4
            self.assertEqual(struct.unpack_from('<9I', cache, offset), (10, 0, 2, 11, 2, 3, 14, 5, 4))
            self.assertEqual(len(cache), offset+36+9*8)
            self.assertEqual(handoff.admitted_body_families(game, proof), (1<<10)|(1<<11)|(1<<14))
            skeleton.unlink()
            self.assertEqual(handoff.admitted_body_families(game, proof), (1<<10)|(1<<14))
            sprite(skeleton, 3)
            sprite(redcap, 1)
            self.assertEqual(handoff.admitted_body_families(game, proof), (1<<11)|(1<<14))

    def test_uninstalled_family_keeps_the_other_slice(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            game = output/'game'
            sprite(game/handoff.BODY_SPRITES[10], 1)
            proof = handoff.prepare_redcap_cache(output, game)
            cache = (output/handoff.REDCAP_CACHE_NAME).read_bytes()
            offset = 40+32*32*4
            self.assertEqual(struct.unpack_from('<3I', cache, offset), (10, 0, 1))
            self.assertEqual(len(cache), offset+12+8)
            self.assertEqual(handoff.admitted_body_families(game, proof), 1<<10)

    def test_wraith_is_admitted_to_the_appender_and_resident_catalog(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            game = output/'game'
            sprite(game/handoff.BODY_SPRITES[10], 1)
            wraith = game/handoff.BODY_SPRITES[13]
            sprite(wraith, 1)
            proof = handoff.prepare_redcap_cache(output, game)
            self.assertEqual(handoff.admitted_body_families(game, proof), (1<<10)|(1<<13))
            self.assertEqual(proof['asset_paths']['13'], 'Creatures/Wraith.spr')
            sprite(wraith, 2)
            self.assertEqual(handoff.admitted_body_families(game, proof), 1<<10)
            wraith.unlink()
            self.assertEqual(handoff.admitted_body_families(game, proof), 1<<10)

    def test_shadow_uses_configured_families_with_body_cache_off(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {handoff.MODE: '1', handoff.WORLD_CAPTURE: '1', handoff.REDCAP_SHADOW: '1',
                   handoff.REDCAP_BODY: '0', handoff.BODY_FAMILY_WIRE: 'ffffffff',
                   handoff.BODY_SHADOW_FAMILY_WIRE: 'ffffffff'}
            with patch.object(handoff, 'validate', return_value=root):
                handoff.authorize(root, {'live_terrain_handoff': {}}, env)
            expected = sum(1 << family for family in handoff.BODY_SPRITES)
            self.assertEqual(env[handoff.BODY_SHADOW_FAMILY_WIRE], f'{expected:08x}')
            self.assertNotIn(handoff.BODY_FAMILY_WIRE, env)
            self.assertNotIn(handoff.REDCAP_CACHE_WIRE, env)

            env[handoff.REDCAP_SHADOW] = '0'
            with patch.object(handoff, 'validate', return_value=root):
                handoff.authorize(root, {'live_terrain_handoff': {}}, env)
            self.assertNotIn(handoff.BODY_SHADOW_FAMILY_WIRE, env)
            self.assertNotIn(handoff.REDCAP_WIRE, env)


if __name__ == '__main__':
    unittest.main()
