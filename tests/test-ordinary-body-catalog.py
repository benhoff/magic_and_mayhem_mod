#!/usr/bin/env python3
"""Check family slices and independent launcher admission for the body cache."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest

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
            redcap, zombie = (game/handoff.BODY_SPRITES[family] for family in (10, 14))
            sprite(redcap, 2)
            sprite(zombie, 3)
            proof = handoff.prepare_redcap_cache(output, game)
            cache = (output/handoff.REDCAP_CACHE_NAME).read_bytes()
            self.assertEqual(struct.unpack_from('<8s8I', cache),
                             (b'MNMOBC02', len(cache), 2, 0x40209ca7, 2, 0, 0, 0, 0))
            offset = 40+32*32*4
            self.assertEqual(struct.unpack_from('<6I', cache, offset), (10, 0, 2, 14, 2, 3))
            self.assertEqual(len(cache), offset+24+5*8)
            self.assertEqual(handoff.admitted_body_families(game, proof), (1<<10)|(1<<14))
            zombie.unlink()
            self.assertEqual(handoff.admitted_body_families(game, proof), 1<<10)
            sprite(zombie, 3)
            sprite(redcap, 1)
            self.assertEqual(handoff.admitted_body_families(game, proof), 1<<14)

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


if __name__ == '__main__':
    unittest.main()
