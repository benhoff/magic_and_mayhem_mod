#!/usr/bin/env python3
"""Index current sources against explicitly registered implementation/test links."""
import argparse
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE_ROOTS = ('assets', 'audio', 'renderer', 'reconstruction', 'runtime', 'compat', 'apps', 'game', 'protocols', 'tools', 'tests')
SUFFIXES = {'.cpp', '.hpp', '.c', '.h', '.inc', '.S', '.py', '.java', '.sh', '.json', '.html', '.css', '.js'}
BUILD_NAMES = {'CMakeLists.txt', 'Makefile', 'GNUmakefile', 'meson.build', 'meson_options.txt',
               'pyproject.toml', 'requirements.txt', 'CMakePresets.json', 'CMakeUserPresets.json'}
BUILD_SUFFIXES = {'.cmake', '.mk', '.pro', '.pri'}


_SOURCE_ROOT_SET = frozenset(SOURCE_ROOTS)
_EXCLUDED_PARTS = frozenset({'original', 'working', '.git', '__pycache__'})


def in_scope(path):
    s = path.as_posix() if isinstance(path, Path) else str(path)
    if not s or '/' not in s:
        if not s or s in _EXCLUDED_PARTS:
            return False
        name = s
        dot = name.rfind('.')
        suffix = name[dot:] if 0 < dot < len(name) - 1 else ''
        return name in BUILD_NAMES or suffix in BUILD_SUFFIXES
    if '//' in s or s.startswith('/') or s.endswith('/'):
        parts = Path(s).parts
    else:
        parts = s.split('/')
    if not parts or any(p in _EXCLUDED_PARTS for p in parts):
        return False
    name = parts[-1]
    dot = name.rfind('.')
    suffix = name[dot:] if 0 < dot < len(name) - 1 else ''
    return (parts[0] in _SOURCE_ROOT_SET and (suffix in SUFFIXES or name in BUILD_NAMES
                                              or suffix in BUILD_SUFFIXES)
            or len(parts) == 1 and (name in BUILD_NAMES or suffix in BUILD_SUFFIXES))


def source_paths(root):
    import os
    root = Path(root)
    found = set()
    root_str = str(root)
    for name in SOURCE_ROOTS:
        top = root / name
        if not top.is_dir():
            continue
        for dirpath, dirnames, filenames in os.walk(top):
            dirnames[:] = [d for d in dirnames if d not in _EXCLUDED_PARTS]
            rel_dir = os.path.relpath(dirpath, root_str).replace(os.sep, '/')
            for fn in filenames:
                rel = f'{rel_dir}/{fn}'
                if in_scope(rel) and os.path.isfile(os.path.join(dirpath, fn)):
                    found.add(rel)
    with os.scandir(root) as it:
        for entry in it:
            if entry.is_file() and in_scope(entry.name):
                found.add(entry.name)
    return sorted(found)


def source_references(behaviors, aliases=None):
    """Invert links once, retaining behavior/role order and membership semantics."""
    references = {}
    alias_map = aliases or {}
    for behavior in behaviors:
        for role in ('implementation', 'tests', 'validation_dependencies'):
            for path in dict.fromkeys(behavior.get(role, [])):
                actual = alias_map.get(path, path)
                references.setdefault(actual, []).append({'behavior': behavior['id'], 'role': role})
    return references


def index(root, register, aliases=None):
    if aliases is None:
        import path_aliases
        aliases = path_aliases.load(root)
    root = Path(root)
    paths = source_paths(root)
    if len(paths) >= 64:
        from concurrent.futures import ThreadPoolExecutor
        import os
        workers = min(4, max(1, os.cpu_count() or 1))
        def _hash(rel):
            return hashlib.sha256((root / rel).read_bytes()).hexdigest()
        with ThreadPoolExecutor(max_workers=workers) as pool:
            shas = dict(zip(paths, pool.map(_hash, paths)))
        return index_paths(paths, register, shas.__getitem__, aliases=aliases)
    return index_paths(paths, register, lambda path: hashlib.sha256((root/path).read_bytes()).hexdigest(),
                       aliases=aliases)


def index_paths(paths, register, sha256, aliases=None):
    rows = []
    linked = source_references(register['behaviors'], aliases=aliases)
    nested_prefixes = ('apps', 'runtime', 'reconstruction', 'compat')
    for path in paths:
        references = linked.get(path, [])
        slash = path.find('/')
        if slash == -1:
            prefix = path
            name = path
        else:
            top = path[:slash]
            if top in nested_prefixes:
                second = path.find('/', slash + 1)
                prefix = path if second == -1 else path[:second]
            else:
                prefix = top
            name = path[path.rfind('/') + 1:]
        dot = name.rfind('.')
        suffix = name[dot:] if 0 < dot < len(name) - 1 else ''
        if name in BUILD_NAMES or suffix in BUILD_SUFFIXES:
            role = 'build'
        elif path.startswith('tests/'):
            role = 'test'
        elif path.startswith('tools/'):
            role = 'tool'
        elif path.startswith('protocols/'):
            role = 'protocol'
        else:
            role = 'code'
        rows.append({'path': path, 'sha256': sha256(path),
                     'component': prefix, 'role': role, 'references': references})
    return {'schema': 1, 'scope': 'Source census and explicit links only; file presence is not semantic or validation coverage.',
            'roots': list(SOURCE_ROOTS), 'suffixes': sorted(SUFFIXES),
            'build_names': sorted(BUILD_NAMES), 'build_suffixes': sorted(BUILD_SUFFIXES), 'files': rows}


def main():
    from coverage_evidence import write_report
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--register', type=Path, default=ROOT/'research/runtime/coverage/register.json')
    parser.add_argument('--output', type=Path, required=True, help='New source-index snapshot; refuses overwrite')
    args = parser.parse_args()
    from coverage_register import load_register
    result = index(ROOT, load_register(ROOT, args.register))
    if args.output.exists():
        parser.error('Refusing to overwrite source index: '+str(args.output))
    write_report(ROOT, args.output.resolve(), (json.dumps(result, indent=2)+'\n').encode())
    print(f'{len(result["files"])} source/build files; {sum(bool(r["references"]) for r in result["files"])} explicitly linked')


if __name__ == '__main__':
    main()
