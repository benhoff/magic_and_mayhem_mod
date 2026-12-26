#!/usr/bin/env python3
"""Opt-in Linux desktop integration installer for Magic & Mayhem (pure-native mnm-native).

Installs (or removes with --uninstall) under XDG_DATA_HOME (default ~/.local/share):
  - applications/magic-and-mayhem.desktop   (app launcher + .mnr file handler)
  - mime/packages/magic-and-mayhem-replay.xml (application/x-mnm-replay for *.mnr / MNMREP01)
  - icons/hicolor/<size>x<size>/apps/magic-and-mayhem.png (extracted from game assets)
"""
from __future__ import annotations

import argparse
from collections import deque
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parents[1]
APP_ID = 'magic-and-mayhem'
MIME_TYPE = 'application/x-mnm-replay'
DESKTOP_FILENAME = f'{APP_ID}.desktop'
MIME_XML_FILENAME = f'{APP_ID}-replay.xml'
ICON_FILENAME = f'{APP_ID}.png'
DEFAULT_ICON_SIZE = 128

# Ordered preference of authentic 164x80 double-medallion wizard bitmaps in Bitmaps/.
ICON_BITMAP_CANDIDATES = (
    'Cornelius Middle.bmp',
    'Cornelius Young.BMP',
    'Cornelius Old.BMP',
    'Overlord.bmp',
)

# Characters that require double-quoting in a FreeDesktop Exec= argument.
_EXEC_RESERVED = set(' \t\n"\'\\><~|&;$*?`()#')
_EXEC_DOUBLE_QUOTE_ESCAPE = set('"`$\\')


def resolve_data_home(explicit: Path | None = None, env: dict[str, str] | None = None) -> Path:
    if explicit is not None:
        return explicit.expanduser().resolve()
    env_map = os.environ if env is None else env
    xdg = env_map.get('XDG_DATA_HOME', '').strip()
    if xdg:
        return Path(xdg).expanduser().resolve()
    return (Path.home() / '.local/share').resolve()


def resolve_assets_dir(repo: Path, explicit: Path | None = None) -> Path:
    if explicit is not None:
        return explicit.expanduser().resolve()
    clean = (repo / 'working/game-clean').resolve()
    nocd = (repo / 'working/game-nocd').resolve()
    if (clean / 'Bitmaps').is_dir():
        return clean
    if (nocd / 'Bitmaps').is_dir():
        return nocd
    return clean


def find_icon_source_bitmap(assets_dir: Path) -> Path | None:
    bitmaps_dir = assets_dir / 'Bitmaps'
    if not bitmaps_dir.is_dir():
        return None
    by_lower = {entry.name.lower(): entry for entry in bitmaps_dir.iterdir() if entry.is_file()}
    for name in ICON_BITMAP_CANDIDATES:
        match = by_lower.get(name.lower())
        if match is not None and not match.is_symlink():
            return match
    return None


def _encode_png_rgba(width: int, height: int, rgba: bytes) -> bytes:
    """Encode an RGBA buffer as a standard PNG without third-party dependencies."""
    if len(rgba) != width * height * 4:
        raise ValueError('RGBA buffer length does not match width * height * 4')

    def chunk(chunk_type: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(chunk_type)
        crc = zlib.crc32(data, crc) & 0xFFFFFFFF
        return struct.pack('>I', len(data)) + chunk_type + data + struct.pack('>I', crc)

    raw_rows = bytearray()
    stride = width * 4
    for y in range(height):
        raw_rows.append(0)  # Filter type 0 (None)
        raw_rows.extend(rgba[y * stride : (y + 1) * stride])

    ihdr = struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw_rows), level=9)
    return (
        b'\x89PNG\r\n\x1a\n'
        + chunk(b'IHDR', ihdr)
        + chunk(b'IDAT', idat)
        + chunk(b'IEND', b'')
    )


def _read_uncompressed_24bit_bmp(path: Path) -> tuple[int, int, bytearray]:
    """Decode an uncompressed 24-bit Windows BMP into (width, height, RGBA bytearray)."""
    raw = path.read_bytes()
    if len(raw) < 54 or raw[:2] != b'BM':
        raise ValueError(f'Not a BMP file: {path}')
    pixel_offset = struct.unpack_from('<I', raw, 10)[0]
    dib_size = struct.unpack_from('<I', raw, 14)[0]
    if dib_size < 40:
        raise ValueError(f'Unsupported BMP DIB header size ({dib_size}): {path}')
    width, height_signed, planes, bpp, compression = struct.unpack_from('<iiHHI', raw, 18)
    top_down = height_signed < 0
    height = abs(height_signed)
    if planes != 1 or bpp != 24 or compression != 0 or width <= 0 or height <= 0:
        raise ValueError(f'Unsupported BMP format ({width}x{height} {bpp}bpp comp={compression}): {path}')

    row_stride = ((width * 3 + 3) // 4) * 4
    rgba = bytearray(width * height * 4)
    for y in range(height):
        src_row = y if top_down else (height - 1 - y)
        row_start = pixel_offset + src_row * row_stride
        if row_start + width * 3 > len(raw):
            raise ValueError(f'Truncated BMP pixel data: {path}')
        dst_row = y * width * 4
        for x in range(width):
            b = raw[row_start + x * 3]
            g = raw[row_start + x * 3 + 1]
            r = raw[row_start + x * 3 + 2]
            dst = dst_row + x * 4
            rgba[dst] = r
            rgba[dst + 1] = g
            rgba[dst + 2] = b
            rgba[dst + 3] = 255
    return width, height, rgba


def _is_chroma_blue(r: int, g: int, b: int) -> bool:
    return b >= 220 and r <= 32 and g <= 32


def _extract_left_medallion_rgba(width: int, height: int, rgba: bytearray) -> tuple[int, int, bytearray]:
    """Crop the living-wizard left medallion and flood-fill exterior chroma-key blue to transparent."""
    # 164x80 bitmaps pack two 80x80 medallions with a small gap between them; crop strictly height wide.
    crop_w = height if width >= height * 2 else width
    crop_h = height
    cropped = bytearray(crop_w * crop_h * 4)
    for y in range(crop_h):
        src_start = y * width * 4
        dst_start = y * crop_w * 4
        cropped[dst_start : dst_start + crop_w * 4] = rgba[src_start : src_start + crop_w * 4]

    # Flood-fill chroma-key blue strictly from border pixels so interior orb blues remain intact.
    visited = bytearray(crop_w * crop_h)
    queue: deque[tuple[int, int]] = deque()

    def try_seed(x: int, y: int) -> None:
        idx = y * crop_w + x
        if visited[idx]:
            return
        off = idx * 4
        if _is_chroma_blue(cropped[off], cropped[off + 1], cropped[off + 2]):
            visited[idx] = 1
            queue.append((x, y))

    for x in range(crop_w):
        try_seed(x, 0)
        try_seed(x, crop_h - 1)
    for y in range(crop_h):
        try_seed(0, y)
        try_seed(crop_w - 1, y)

    while queue:
        cx, cy = queue.popleft()
        off = (cy * crop_w + cx) * 4
        cropped[off] = 0
        cropped[off + 1] = 0
        cropped[off + 2] = 0
        cropped[off + 3] = 0
        for nx, ny in ((cx - 1, cy), (cx + 1, cy), (cx, cy - 1), (cx, cy + 1)):
            if 0 <= nx < crop_w and 0 <= ny < crop_h:
                nidx = ny * crop_w + nx
                if not visited[nidx]:
                    noff = nidx * 4
                    if _is_chroma_blue(cropped[noff], cropped[noff + 1], cropped[noff + 2]):
                        visited[nidx] = 1
                        queue.append((nx, ny))

    # Trim to tight non-transparent bounding box and center into a square with gentle padding.
    min_x, min_y = crop_w, crop_h
    max_x, max_y = -1, -1
    for y in range(crop_h):
        for x in range(crop_w):
            if cropped[(y * crop_w + x) * 4 + 3] > 0:
                if x < min_x:
                    min_x = x
                if y < min_y:
                    min_y = y
                if x > max_x:
                    max_x = x
                if y > max_y:
                    max_y = y

    if max_x < min_x or max_y < min_y:
        return crop_w, crop_h, cropped

    bw = max_x - min_x + 1
    bh = max_y - min_y + 1
    pad = max(2, max(bw, bh) // 24)
    side = max(bw, bh) + pad * 2
    square = bytearray(side * side * 4)
    ox = (side - bw) // 2
    oy = (side - bh) // 2
    for y in range(bh):
        src_off = ((min_y + y) * crop_w + min_x) * 4
        dst_off = ((oy + y) * side + ox) * 4
        square[dst_off : dst_off + bw * 4] = cropped[src_off : src_off + bw * 4]
    return side, side, square


def _scale_rgba_bilinear(src_w: int, src_h: int, src: bytearray, dst_w: int, dst_h: int) -> bytes:
    """Premultiplied-alpha bilinear resize in pure Python (fallback when Pillow is absent)."""
    if src_w == dst_w and src_h == dst_h:
        return bytes(src)
    out = bytearray(dst_w * dst_h * 4)
    for dy in range(dst_h):
        sy = (dy + 0.5) * src_h / dst_h - 0.5
        y0 = max(0, min(src_h - 1, int(math.floor(sy))))
        y1 = min(src_h - 1, y0 + 1)
        fy = max(0.0, min(1.0, sy - y0))
        for dx in range(dst_w):
            sx = (dx + 0.5) * src_w / dst_w - 0.5
            x0 = max(0, min(src_w - 1, int(math.floor(sx))))
            x1 = min(src_w - 1, x0 + 1)
            fx = max(0.0, min(1.0, sx - x0))
            weights = (
                (x0, y0, (1.0 - fx) * (1.0 - fy)),
                (x1, y0, fx * (1.0 - fy)),
                (x0, y1, (1.0 - fx) * fy),
                (x1, y1, fx * fy),
            )
            pr = pg = pb = pa = 0.0
            for px, py, w in weights:
                off = (py * src_w + px) * 4
                a = src[off + 3] / 255.0
                pr += src[off] * a * w
                pg += src[off + 1] * a * w
                pb += src[off + 2] * a * w
                pa += a * w
            doff = (dy * dst_w + dx) * 4
            if pa > 1e-6:
                out[doff] = max(0, min(255, int(round(pr / pa))))
                out[doff + 1] = max(0, min(255, int(round(pg / pa))))
                out[doff + 2] = max(0, min(255, int(round(pb / pa))))
                out[doff + 3] = max(0, min(255, int(round(pa * 255.0))))
    return bytes(out)


def render_fallback_emblem_png(size: int) -> bytes:
    """Render a crisp procedural gold-rimmed arcane medallion PNG when game assets are absent."""
    rgba = bytearray(size * size * 4)
    cx = (size - 1) / 2.0
    cy = (size - 1) / 2.0
    outer_r = size * 0.46
    rim_r = size * 0.40
    inner_r = size * 0.36
    star_r = size * 0.24

    for y in range(size):
        dy = y - cy
        for x in range(size):
            dx = x - cx
            dist = math.hypot(dx, dy)
            off = (y * size + x) * 4
            if dist > outer_r + 1.0:
                continue
            alpha = 255
            if dist > outer_r:
                alpha = max(0, min(255, int(round((outer_r + 1.0 - dist) * 255.0))))
            if dist >= rim_r:
                # Burnished gold rim with top-left specular highlight.
                shine = max(0.0, min(1.0, 0.55 - (dx + dy) / (size * 1.1)))
                r = int(175 + 75 * shine)
                g = int(130 + 85 * shine)
                b = int(42 + 45 * shine)
            elif dist >= inner_r:
                r, g, b = 36, 26, 14
            else:
                # Deep midnight-sapphire orb with radial arcane glow + golden 4-point star emblem.
                t = dist / max(inner_r, 1.0)
                r = int(28 + 26 * (1.0 - t * t))
                g = int(48 + 58 * (1.0 - t * t))
                b = int(112 + 108 * (1.0 - t * t))
                ax, ay = abs(dx), abs(dy)
                diamond = (ax + ay) / max(star_r, 1.0)
                cross = min(ax, ay) / max(star_r * 0.28, 1.0)
                if (diamond <= 1.0 and cross <= 1.0) or (diamond <= 0.55):
                    r, g, b = 238, 198, 86
            rgba[off] = r
            rgba[off + 1] = g
            rgba[off + 2] = b
            rgba[off + 3] = alpha
    return _encode_png_rgba(size, size, bytes(rgba))


def build_icon_png(assets_dir: Path, size: int = DEFAULT_ICON_SIZE) -> tuple[bytes, str]:
    """Build the PNG application icon bytes and return (png_bytes, source_description)."""
    if size < 16 or size > 512:
        raise ValueError('--icon-size must be between 16 and 512')
    bitmap = find_icon_source_bitmap(assets_dir)
    if bitmap is None:
        return render_fallback_emblem_png(size), 'procedural arcane emblem (game Bitmaps/ not found)'

    src_w, src_h, rgba = _read_uncompressed_24bit_bmp(bitmap)
    sq_w, sq_h, sq_rgba = _extract_left_medallion_rgba(src_w, src_h, rgba)

    try:
        from PIL import Image
    except ImportError:
        scaled = _scale_rgba_bilinear(sq_w, sq_h, sq_rgba, size, size)
        return _encode_png_rgba(size, size, scaled), str(bitmap)

    import io

    img = Image.frombytes('RGBA', (sq_w, sq_h), bytes(sq_rgba))
    if (sq_w, sq_h) != (size, size):
        resample = getattr(Image, 'Resampling', Image).LANCZOS
        img = img.resize((size, size), resample=resample)
    buf = io.BytesIO()
    img.save(buf, format='PNG', optimize=True)
    return buf.getvalue(), str(bitmap)


def format_desktop_exec_arg(value: str) -> str:
    """Quote an Exec= argument per the FreeDesktop Desktop Entry Specification."""
    if not value:
        return '""'
    needs_quotes = any(ch in _EXEC_RESERVED for ch in value)
    if not needs_quotes:
        return value
    escaped_chars: list[str] = []
    for ch in value:
        if ch in _EXEC_DOUBLE_QUOTE_ESCAPE:
            # First escape for Exec quoting, then double backslash for .desktop string value parsing.
            escaped_chars.append('\\\\' + ch)
        else:
            escaped_chars.append(ch)
    return '"' + ''.join(escaped_chars) + '"'


def format_desktop_string(value: str) -> str:
    """Escape a plain string value (e.g., Path=) for a .desktop file."""
    return (
        value.replace('\\', '\\\\')
        .replace('\n', '\\n')
        .replace('\r', '\\r')
        .replace('\t', '\\t')
    )


def render_desktop_entry(repo: Path) -> str:
    launcher = (repo / 'run-native.sh').resolve()
    launcher_exec = format_desktop_exec_arg(str(launcher))
    repo_path = format_desktop_string(str(repo.resolve()))
    return (
        '[Desktop Entry]\n'
        'Version=1.0\n'
        'Type=Application\n'
        'Name=Magic & Mayhem (1998)\n'
        'GenericName=Real-Time Strategy Game\n'
        'Comment=Play Magic & Mayhem (1998) natively on Linux (pure-native mnm-native engine, no Wine required)\n'
        f'Exec={launcher_exec} %f\n'
        f'Path={repo_path}\n'
        f'Icon={APP_ID}\n'
        'Terminal=false\n'
        'Categories=Game;StrategyGame;\n'
        'Keywords=Magic;Mayhem;RTS;Strategy;Mythos;Chaos;Replay;\n'
        f'MimeType={MIME_TYPE};\n'
        'StartupWMClass=mnm-native\n'
        'Actions=Tutorial;Spellbook;\n'
        '\n'
        '[Desktop Action Tutorial]\n'
        'Name=Play Tutorial (Celtic Region 9)\n'
        f'Exec={launcher_exec} --tutorial\n'
        '\n'
        '[Desktop Action Spellbook]\n'
        'Name=Quick Spellbook Battle\n'
        f'Exec={launcher_exec} --spellbook\n'
    )


def render_mime_xml() -> str:
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">\n'
        f'  <mime-type type="{MIME_TYPE}">\n'
        '    <comment>Magic &amp; Mayhem Battle Replay</comment>\n'
        f'    <icon name="{APP_ID}"/>\n'
        '    <magic priority="60">\n'
        '      <match type="string" offset="0" value="MNMREP01"/>\n'
        '    </magic>\n'
        '    <glob pattern="*.mnr"/>\n'
        '  </mime-type>\n'
        '</mime-info>\n'
    )


def planned_paths(data_home: Path, icon_size: int = DEFAULT_ICON_SIZE) -> dict[str, Path]:
    return {
        'desktop': data_home / 'applications' / DESKTOP_FILENAME,
        'mime': data_home / 'mime' / 'packages' / MIME_XML_FILENAME,
        'icon': data_home / 'icons' / 'hicolor' / f'{icon_size}x{icon_size}' / 'apps' / ICON_FILENAME,
    }


def refresh_desktop_databases(data_home: Path, dry_run: bool = False) -> list[str]:
    """Run standard XDG database refresh tools best-effort when installed."""
    ran: list[str] = []
    candidates = [
        ('update-mime-database', [str(data_home / 'mime')], (data_home / 'mime').is_dir()),
        (
            'update-desktop-database',
            [str(data_home / 'applications')],
            (data_home / 'applications').is_dir(),
        ),
        (
            'gtk-update-icon-cache',
            ['-f', '-t', str(data_home / 'icons' / 'hicolor')],
            (data_home / 'icons' / 'hicolor' / 'index.theme').is_file(),
        ),
    ]
    for tool, args, ready in candidates:
        binary = shutil.which(tool)
        if binary is None:
            continue
        if not dry_run and not ready:
            continue
        cmd = [binary, *args]
        label = ' '.join([tool, *args])
        if dry_run:
            ran.append(f'[dry-run] {label}')
            continue
        res = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if res.returncode == 0:
            ran.append(label)
        else:
            detail = (res.stderr or res.stdout).strip()
            ran.append(f'{label} (warning: exit {res.returncode}: {detail})')
    return ran


def install_desktop_integration(
    repo: Path,
    assets_dir: Path,
    data_home: Path,
    icon_size: int = DEFAULT_ICON_SIZE,
    dry_run: bool = False,
    update_db: bool = True,
) -> dict[str, object]:
    launcher = (repo / 'run-native.sh').resolve()
    if not launcher.is_file():
        raise ValueError(f'Missing launcher script: {launcher}')

    paths = planned_paths(data_home, icon_size)
    desktop_text = render_desktop_entry(repo)
    mime_text = render_mime_xml()
    icon_png, icon_source = build_icon_png(assets_dir, size=icon_size)

    if not dry_run:
        for path in paths.values():
            path.parent.mkdir(parents=True, exist_ok=True)
        paths['desktop'].write_text(desktop_text, encoding='utf-8')
        paths['mime'].write_text(mime_text, encoding='utf-8')
        paths['icon'].write_bytes(icon_png)

    db_updates = refresh_desktop_databases(data_home, dry_run=dry_run) if update_db else []
    return {
        'action': 'install',
        'dry_run': dry_run,
        'repo': str(repo.resolve()),
        'assets_dir': str(assets_dir.resolve()),
        'data_home': str(data_home),
        'icon_source': icon_source,
        'icon_size': icon_size,
        'files': {k: str(v) for k, v in paths.items()},
        'db_updates': db_updates,
    }


def uninstall_desktop_integration(
    data_home: Path,
    dry_run: bool = False,
    update_db: bool = True,
) -> dict[str, object]:
    targets: list[Path] = [
        data_home / 'applications' / DESKTOP_FILENAME,
        data_home / 'mime' / 'packages' / MIME_XML_FILENAME,
    ]
    hicolor = data_home / 'icons' / 'hicolor'
    if hicolor.is_dir():
        targets.extend(sorted(hicolor.glob(f'*/apps/{ICON_FILENAME}')))

    removed: list[str] = []
    for path in targets:
        if path.exists() or path.is_symlink():
            removed.append(str(path))
            if not dry_run:
                path.unlink()

    db_updates = (
        refresh_desktop_databases(data_home, dry_run=dry_run)
        if (update_db and removed)
        else []
    )
    return {
        'action': 'uninstall',
        'dry_run': dry_run,
        'data_home': str(data_home),
        'removed': removed,
        'db_updates': db_updates,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description='Install or remove Linux desktop launcher (.desktop), app icon, '
                    'and .mnr replay MIME association for Magic & Mayhem (mnm-native).'
    )
    parser.add_argument(
        '--repo',
        type=Path,
        default=ROOT,
        help='Repository checkout containing run-native.sh (default: this checkout)',
    )
    parser.add_argument(
        '--assets',
        type=Path,
        default=None,
        help='Prepared game assets directory for icon extraction '
             '(default: <repo>/working/game-clean or working/game-nocd)',
    )
    parser.add_argument(
        '--data-home',
        type=Path,
        default=None,
        help='Target XDG data directory (default: $XDG_DATA_HOME or ~/.local/share)',
    )
    parser.add_argument(
        '--icon-size',
        type=int,
        default=DEFAULT_ICON_SIZE,
        help=f'Square PNG icon size in pixels (default: {DEFAULT_ICON_SIZE})',
    )
    parser.add_argument(
        '--dry-run',
        action='store_true',
        help='Show planned file paths and commands without modifying the filesystem',
    )
    parser.add_argument(
        '--uninstall',
        action='store_true',
        help='Remove installed desktop entry, MIME association, and icons',
    )
    parser.add_argument(
        '--no-update-db',
        action='store_true',
        help='Skip running update-mime-database / update-desktop-database / gtk-update-icon-cache',
    )
    args = parser.parse_args(argv)

    try:
        data_home = resolve_data_home(args.data_home)
        if args.uninstall:
            result = uninstall_desktop_integration(
                data_home=data_home,
                dry_run=args.dry_run,
                update_db=not args.no_update_db,
            )
            prefix = '[dry-run] Would remove' if args.dry_run else 'Removed'
            if result['removed']:
                for item in result['removed']:
                    print(f'{prefix}: {item}')
            else:
                print(f'Nothing to remove under {data_home}')
            for cmd in result['db_updates']:
                print(f'Updated DB: {cmd}')
            return 0

        repo = args.repo.expanduser().resolve()
        assets_dir = resolve_assets_dir(repo, args.assets)
        result = install_desktop_integration(
            repo=repo,
            assets_dir=assets_dir,
            data_home=data_home,
            icon_size=args.icon_size,
            dry_run=args.dry_run,
            update_db=not args.no_update_db,
        )
        prefix = '[dry-run] Would write' if args.dry_run else 'Installed'
        print(f'Magic & Mayhem Linux desktop integration ({data_home})')
        print(f'  Desktop entry: {prefix} {result["files"]["desktop"]}')
        print(f'  MIME package:  {prefix} {result["files"]["mime"]}')
        print(
            f'  App icon:      {prefix} {result["files"]["icon"]} '
            f'({result["icon_size"]}x{result["icon_size"]}, source: {result["icon_source"]})'
        )
        for cmd in result['db_updates']:
            print(f'  DB refresh:    {cmd}')
        return 0
    except (ValueError, OSError) as err:
        print(f'Error: {err}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
