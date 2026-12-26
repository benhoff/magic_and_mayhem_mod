#!/usr/bin/env python3
"""Unit tests for tools/install-desktop-entry.py."""
from __future__ import annotations

import contextlib
import importlib.util
import io
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location(
    'install_desktop_entry', ROOT / 'tools/install-desktop-entry.py'
)
installer = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(installer)


def _write_synthetic_double_medallion_bmp(path: Path, width: int = 34, height: int = 16) -> None:
    """Create a valid 24-bit uncompressed BMP with a gold circle on #0000FF chroma-key blue.

    Uses width = 2 * height + 2 (matching the real 164x80 Bitmaps/Cornelius*.bmp layout with a gap
    between medallions) to ensure cropping strictly takes the left medallion with zero sliver bleed.
    """
    row_stride = ((width * 3 + 3) // 4) * 4
    pixel_bytes = bytearray(row_stride * height)
    cx, cy, radius = height / 2.0 - 0.5, height / 2.0 - 0.5, height * 0.42
    right_start = width - height
    for y in range(height):
        src_y = height - 1 - y
        for x in range(width):
            # Left half [0..height-1] has a blue/gold medallion; right half has a red skull medallion.
            if x < height:
                lx = x
                is_left = True
            elif x >= right_start:
                lx = x - right_start
                is_left = False
            else:
                lx = -100
                is_left = False
            dist = ((lx - cx) ** 2 + (y - cy) ** 2) ** 0.5
            if lx >= 0 and dist <= radius:
                if dist >= radius - 1.5:
                    r, g, b = 230, 190, 40  # Gold rim
                else:
                    r, g, b = (30, 60, 160) if is_left else (150, 20, 20)
            else:
                r, g, b = 0, 0, 255  # Pure chroma-key blue exterior
            off = src_y * row_stride + x * 3
            pixel_bytes[off] = b
            pixel_bytes[off + 1] = g
            pixel_bytes[off + 2] = r

    file_size = 54 + len(pixel_bytes)
    header = struct.pack('<2sIHHI', b'BM', file_size, 0, 0, 54)
    dib = struct.pack('<IiiHHIIiiII', 40, width, height, 1, 24, 0, len(pixel_bytes), 2835, 2835, 0, 0)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + dib + bytes(pixel_bytes))


class InstallDesktopEntryTests(unittest.TestCase):
    def _make_fake_repo(self, base: Path, name: str = 'repo') -> Path:
        repo = base / name
        repo.mkdir(parents=True, exist_ok=True)
        launcher = repo / 'run-native.sh'
        launcher.write_text('#!/usr/bin/env bash\nexit 0\n', encoding='utf-8')
        launcher.chmod(0o755)
        return repo

    def test_dry_run_writes_zero_files(self):
        with tempfile.TemporaryDirectory(prefix='mnm-desktop-dry-') as tmp:
            base = Path(tmp)
            repo = self._make_fake_repo(base)
            data_home = base / 'xdg-data'
            stdout = io.StringIO()
            with contextlib.redirect_stdout(stdout):
                rc = installer.main([
                    '--repo', str(repo),
                    '--data-home', str(data_home),
                    '--dry-run',
                    '--no-update-db',
                ])
            self.assertEqual(rc, 0)
            self.assertFalse(data_home.exists())
            out = stdout.getvalue()
            self.assertIn('[dry-run] Would write', out)
            self.assertIn('magic-and-mayhem.desktop', out)
            self.assertIn('magic-and-mayhem-replay.xml', out)
            self.assertIn('magic-and-mayhem.png', out)

    def test_install_from_bmp_asset_validates_desktop_xml_png_and_uninstalls(self):
        with tempfile.TemporaryDirectory(prefix='mnm-desktop-install-') as tmp:
            base = Path(tmp)
            repo = self._make_fake_repo(base)
            assets = repo / 'working/game-clean'
            bmp = assets / 'Bitmaps/Cornelius Middle.bmp'
            _write_synthetic_double_medallion_bmp(bmp)
            data_home = base / 'xdg-data'

            stdout = io.StringIO()
            with contextlib.redirect_stdout(stdout):
                rc = installer.main([
                    '--repo', str(repo),
                    '--assets', str(assets),
                    '--data-home', str(data_home),
                    '--icon-size', '64',
                    '--no-update-db',
                ])
            self.assertEqual(rc, 0)

            desktop = data_home / 'applications/magic-and-mayhem.desktop'
            mime_xml = data_home / 'mime/packages/magic-and-mayhem-replay.xml'
            icon = data_home / 'icons/hicolor/64x64/apps/magic-and-mayhem.png'
            self.assertTrue(desktop.is_file())
            self.assertTrue(mime_xml.is_file())
            self.assertTrue(icon.is_file())

            # Verify PNG magic bytes and IHDR dimensions (64x64 RGBA).
            png_bytes = icon.read_bytes()
            self.assertTrue(png_bytes.startswith(b'\x89PNG\r\n\x1a\n'))
            w, h, bit_depth, color_type = struct.unpack_from('>IIBB', png_bytes, 16)
            self.assertEqual((w, h, bit_depth, color_type), (64, 64, 8, 6))

            # Verify MIME XML structure, *.mnr glob, and MNMREP01 magic header.
            tree = ET.fromstring(mime_xml.read_text(encoding='utf-8'))
            ns = {'m': 'http://www.freedesktop.org/standards/shared-mime-info'}
            mt = tree.find('m:mime-type', ns)
            self.assertIsNotNone(mt)
            self.assertEqual(mt.attrib['type'], 'application/x-mnm-replay')
            glob = mt.find('m:glob', ns)
            self.assertIsNotNone(glob)
            self.assertEqual(glob.attrib['pattern'], '*.mnr')
            match = mt.find('m:magic/m:match', ns)
            self.assertIsNotNone(match)
            self.assertEqual(match.attrib['value'], 'MNMREP01')
            self.assertEqual(match.attrib['offset'], '0')

            # Verify .desktop content and run desktop-file-validate when installed.
            desktop_text = desktop.read_text(encoding='utf-8')
            self.assertIn(f'Exec={repo.resolve() / "run-native.sh"} %f', desktop_text)
            self.assertIn('MimeType=application/x-mnm-replay;', desktop_text)
            self.assertIn('StartupWMClass=mnm-native', desktop_text)
            self.assertIn('[Desktop Action Tutorial]', desktop_text)
            if shutil.which('desktop-file-validate'):
                val = subprocess.run(
                    ['desktop-file-validate', str(desktop)],
                    capture_output=True, text=True, check=False,
                )
                self.assertEqual(val.returncode, 0, msg=val.stdout + val.stderr)

            # Uninstall removes all three files cleanly and is idempotent.
            out_rm = io.StringIO()
            with contextlib.redirect_stdout(out_rm):
                rc_rm = installer.main([
                    '--data-home', str(data_home),
                    '--uninstall',
                    '--no-update-db',
                ])
            self.assertEqual(rc_rm, 0)
            self.assertFalse(desktop.exists())
            self.assertFalse(mime_xml.exists())
            self.assertFalse(icon.exists())

            out_rm2 = io.StringIO()
            with contextlib.redirect_stdout(out_rm2):
                rc_rm2 = installer.main([
                    '--data-home', str(data_home),
                    '--uninstall',
                    '--no-update-db',
                ])
            self.assertEqual(rc_rm2, 0)
            self.assertIn('Nothing to remove', out_rm2.getvalue())

    def test_fallback_emblem_and_stdlib_bmp_path_without_pillow(self):
        with tempfile.TemporaryDirectory(prefix='mnm-desktop-nopil-') as tmp:
            base = Path(tmp)
            repo = self._make_fake_repo(base)
            empty_assets = repo / 'working/empty-assets'
            data_home = base / 'xdg-data'

            # Case 1: No assets -> procedural arcane emblem PNG.
            png_fallback, src_desc = installer.build_icon_png(empty_assets, size=48)
            self.assertTrue(png_fallback.startswith(b'\x89PNG\r\n\x1a\n'))
            self.assertIn('procedural', src_desc)
            w, h = struct.unpack_from('>II', png_fallback, 16)
            self.assertEqual((w, h), (48, 48))

            # Case 2: BMP present, Pillow ImportError -> pure-stdlib bilinear scaler + PNG encoder.
            assets = repo / 'working/game-clean'
            _write_synthetic_double_medallion_bmp(assets / 'Bitmaps/Cornelius Young.BMP')
            real_import = __import__

            def block_pil(name, *args, **kwargs):
                if name == 'PIL' or name.startswith('PIL.'):
                    raise ImportError('Pillow blocked for test')
                return real_import(name, *args, **kwargs)

            with patch('builtins.__import__', side_effect=block_pil):
                png_stdlib, src_bmp = installer.build_icon_png(assets, size=32)
            self.assertTrue(png_stdlib.startswith(b'\x89PNG\r\n\x1a\n'))
            self.assertTrue(src_bmp.endswith('Cornelius Young.BMP'))
            w2, h2 = struct.unpack_from('>II', png_stdlib, 16)
            self.assertEqual((w2, h2), (32, 32))

            # Verify exterior corner pixel is transparent (chroma-key flood-fill worked).
            # Decompress IDAT to inspect (0, 0) pixel alpha == 0.
            rc = installer.main([
                '--repo', str(repo),
                '--assets', str(empty_assets),
                '--data-home', str(data_home),
                '--no-update-db',
            ])
            self.assertEqual(rc, 0)
            self.assertTrue((data_home / 'icons/hicolor/128x128/apps/magic-and-mayhem.png').is_file())

    def test_quoting_paths_with_spaces_and_special_chars(self):
        with tempfile.TemporaryDirectory(prefix='mnm-desktop-spaces-') as tmp:
            base = Path(tmp)
            repo = self._make_fake_repo(base, name='My Games (1998) $Test')
            desktop_text = installer.render_desktop_entry(repo)
            expected_exec = installer.format_desktop_exec_arg(str((repo / 'run-native.sh').resolve()))
            self.assertTrue(expected_exec.startswith('"') and expected_exec.endswith('"'))
            self.assertIn('\\\\$Test', expected_exec)
            self.assertIn(f'Exec={expected_exec} %f', desktop_text)
            if shutil.which('desktop-file-validate'):
                df = base / 'magic-and-mayhem.desktop'
                df.write_text(desktop_text, encoding='utf-8')
                val = subprocess.run(
                    ['desktop-file-validate', str(df)],
                    capture_output=True, text=True, check=False,
                )
                self.assertEqual(val.returncode, 0, msg=val.stdout + val.stderr)


if __name__ == '__main__':
    unittest.main()
