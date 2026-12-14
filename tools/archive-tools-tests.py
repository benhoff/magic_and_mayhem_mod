#!/usr/bin/env python3
"""Preview or archive unreachable historical one-off probes from flat tools/ and tests/.

Computes the conservative transitive reference closure from all active build,
CI, hook, app, engine, launcher, and recent (Dec 2026+) harnesses, leaving all
active files untouched in place. Unreachable flat files under tools/ and tests/
are moved byte-identically into {tools,tests}/archive/<subsystem>/ and recorded
in research/runtime/coverage/path-aliases.json so historical evidence pins and
reverse staleness tracking remain 100% intact.
"""
import argparse
from collections import Counter
from contextlib import closing
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess

from coverage_bookkeeping import atomic_replace
from coverage_scoped import REGISTER, View, git
from evidence_local import local_evidence
import path_aliases

EXEC_ROOTS = (
    'Makefile', 'CMakeLists.txt', 'CMakePresets.json', 'README.md', 'AGENTS.md',
    'run-native.sh', 'run-asahi.sh', 'run-x86.sh', 'tools/README.md',
    '.githooks', '.github', 'apps', 'assets', 'audio', 'compat', 'game',
    'patches', 'protocols', 'reconstruction', 'renderer', 'runtime',
)
SKIP_EXEC_FILES = {
    'apps/coverage-ui/importance.json',
    'apps/coverage-ui/critical-needs.json',
}
ALWAYS_KEEP_TEST_PREFIXES = (
    'tests/test-coverage-',
    'tests/test-evidence-',
    'tests/test-pre-commit-',
    'tests/test-path-aliases',
    'tests/test-integration-',
    'tests/test-scoped-',
    'tests/test-candidate-',
    'tests/test-commit-',
    'tests/test-tooling',
)

PAT_PATH = re.compile(r'(?:tools|tests)/([A-Za-z0-9_.-]+)')
PAT_BASE = re.compile(r'([A-Za-z0-9_.-]+\.(?:py|cpp|hpp|c|h|sh|S|inc|json))')
PAT_IMPORT = re.compile(r'(?:from|import)\s+([A-Za-z_][A-Za-z0-9_]*)')


def _active_tools_set(root):
    spec = importlib.util.spec_from_file_location('layout_inventory', root / 'tools/layout-inventory.py')
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return set(mod.ACTIVE_TOOLS)


def _normalize_subsystem(sub, fname):
    s = (sub or '').lower()
    if any(k in s for k in ('render', 'draw', 'terrain', 'palette', 'sprite', 'font', 'surface', 'visual', 'scene')):
        return 'rendering'
    if any(k in s for k in ('ai', 'creature', 'combat', 'cast', 'spell', 'melee', 'skirmish', 'sim')):
        return 'gameplay'
    if any(k in s for k in ('nav', 'move', 'path', 'world')):
        return 'world'
    if any(k in s for k in ('audio', 'music', 'sound')):
        return 'audio'
    if any(k in s for k in ('campaign', 'menu', 'ui', 'input', 'host', 'runtime', 'app', 'session', 'save', 'storage', 'persist')):
        return 'hosting'
    if any(k in s for k in ('tool', 'coverage', 'evidence')):
        return 'tooling'
    low = fname.lower()
    if any(k in low for k in ('render', 'draw', 'surface', 'sprite', 'palette', 'terrain', 'font', 'pixel', 'canvas', 'blt', 'dc', 'cursor', 'broader', 'screen', 'frame')):
        return 'rendering'
    if any(k in low for k in ('creature', 'owner', 'combat', 'melee', 'spell', 'ai', 'summon', 'skirmish')):
        return 'gameplay'
    if any(k in low for k in ('audio', 'sound', 'music', 'cd', 'voice')):
        return 'audio'
    if any(k in low for k in ('nav', 'route', 'move', 'world', 'map', 'minimap')):
        return 'world'
    if any(k in low for k in ('campaign', 'menu', 'save', 'load', 'qt', 'wine', 'launch', 'input', 'dialog')):
        return 'hosting'
    return 'misc'


def plan(root, *, since='2026-12-01'):
    tools_flat = {
        f for f in git(root, 'ls-files', 'tools/').decode().splitlines()
        if f.count('/') == 1 and not f.endswith('README.md')
    }
    tests_flat = {
        f for f in git(root, 'ls-files', 'tests/').decode().splitlines()
        if f.count('/') == 1 and not f.endswith('README.md')
    }
    all_flat = tools_flat | tests_flat

    exec_files = [
        f for f in git(root, 'ls-files', *EXEC_ROOTS).decode().splitlines()
        if f not in SKIP_EXEC_FILES
        and not (f.endswith('.md') and f not in {'README.md', 'AGENTS.md', 'tools/README.md'})
    ]
    recent = set(git(root, 'log', f'--since={since}', '--name-only', '--pretty=format:').decode().splitlines())

    tool_by_base = {Path(f).name: f for f in tools_flat}
    test_by_base = {Path(f).name: f for f in tests_flat}
    tool_py_mod = {Path(f).stem: f for f in tools_flat if f.endswith('.py') and '-' not in Path(f).stem}

    def extract_refs(text, self_path=None):
        outs = set()
        for m in PAT_PATH.findall(text):
            if m in tool_by_base and tool_by_base[m] != self_path:
                outs.add(tool_by_base[m])
            if m in test_by_base and test_by_base[m] != self_path:
                outs.add(test_by_base[m])
        for m in PAT_BASE.findall(text):
            if m in tool_by_base and tool_by_base[m] != self_path:
                outs.add(tool_by_base[m])
            if m in test_by_base and test_by_base[m] != self_path:
                outs.add(test_by_base[m])
        for m in PAT_IMPORT.findall(text):
            if m in tool_py_mod and tool_py_mod[m] != self_path:
                outs.add(tool_py_mod[m])
        return outs

    seeds = set()
    for f in exec_files:
        p = root / f
        if p.is_file():
            seeds |= extract_refs(p.read_text(errors='ignore'), f)
    seeds |= (recent & all_flat)
    seeds |= {f'tools/{n}' for n in _active_tools_set(root) if f'tools/{n}' in tools_flat}
    seeds |= {f for f in all_flat if f.endswith('.sh')}
    seeds |= {f for f in tests_flat if f.startswith(ALWAYS_KEEP_TEST_PREFIXES)}

    adj = {}
    for f in sorted(all_flat):
        p = root / f
        adj[f] = extract_refs(p.read_text(errors='ignore'), f) if p.is_file() else set()

    active = set(seeds)
    stack = list(seeds)
    while stack:
        cur = stack.pop()
        for nxt in adj.get(cur, ()):
            if nxt not in active:
                active.add(nxt)
                stack.append(nxt)

    with local_evidence(root, verify_archives=False), closing(View(root, revision='HEAD')) as view:
        reg = view.value(REGISTER)
        existing_aliases = dict(view.aliases)

    file_sub = {}
    for b in reg.get('behaviors', ()):
        sub = b.get('subsystem', 'misc')
        for role in ('implementation', 'tests', 'validation_dependencies'):
            for p in b.get(role, ()):
                file_sub.setdefault(p, sub)

    moves = {}
    for old_path in sorted(all_flat - active):
        if old_path in existing_aliases:
            continue
        top, _, base = old_path.partition('/')
        bucket = _normalize_subsystem(file_sub.get(old_path), base)
        new_path = f'{top}/archive/{bucket}/{base}'
        if (root / new_path).exists() or new_path in existing_aliases.values():
            raise ValueError('Archive target collision: ' + new_path)
        moves[old_path] = new_path

    return {
        'tools_active': len(tools_flat & active),
        'tests_active': len(tests_flat & active),
        'moves': moves,
        'existing_aliases': existing_aliases,
    }


def archive(root, execute, *, since='2026-12-01'):
    root = Path(root).resolve()
    branch = git(root, 'symbolic-ref', '--short', 'HEAD').strip()
    head = git(root, 'rev-parse', 'HEAD').decode().strip()
    if execute and (branch in (b'master', b'main') or git(root, 'status', '--porcelain')):
        raise ValueError('Use a clean owned task checkout')
    planned = plan(root, since=since)
    moves = planned['moves']
    buckets = Counter(new.rsplit('/', 1)[0] for new in moves.values())

    if execute and moves:
        if git(root, 'rev-parse', 'HEAD').decode().strip() != head or git(root, 'status', '--porcelain'):
            raise ValueError('Checkout changed during planning')
        for old_path, new_path in moves.items():
            src = root / old_path
            dst = root / new_path
            if src.is_symlink() or not src.is_file():
                raise ValueError('Refusing to move non-regular file: ' + old_path)
            if dst.exists() or dst.is_symlink():
                raise ValueError('Target already exists: ' + new_path)
        for old_path, new_path in moves.items():
            src = root / old_path
            dst = root / new_path
            dst.parent.mkdir(parents=True, exist_ok=True)
            os.replace(src, dst)
        merged = dict(planned['existing_aliases'])
        merged.update(moves)
        alias_path = root / path_aliases.ALIASES
        prev = alias_path.read_bytes() if alias_path.is_file() else None
        atomic_replace(alias_path, path_aliases.encode(merged), prev)
        subprocess.run(
            ['git', '-C', str(root), 'update-index', '--force-remove', '-z', '--stdin'],
            input=b''.join(os.fsencode(p) + b'\0' for p in sorted(moves)),
            check=True,
        )
        add_paths = sorted(moves.values()) + [path_aliases.ALIASES]
        subprocess.run(
            ['git', '-C', str(root), 'add', '--pathspec-from-file=-', '--pathspec-file-nul'],
            input=b''.join(os.fsencode(p) + b'\0' for p in add_paths),
            check=True,
        )
        with closing(View(root, revision=head)) as old_v, closing(View(root, staged=True)) as staged_v:
            changed = set(moves) | set(moves.values()) | {path_aliases.ALIASES}
            verified, rev = path_aliases.check_transition(old_v, staged_v, changed)
            if verified != (set(moves) | set(moves.values())) or rev:
                raise ValueError('Staged path-alias transition verification failed')

    return {
        'base': head,
        'execute': execute,
        'tools_active': planned['tools_active'],
        'tests_active': planned['tests_active'],
        'moved_total': len(moves),
        'moved_tools': sum(1 for p in moves if p.startswith('tools/')),
        'moved_tests': sum(1 for p in moves if p.startswith('tests/')),
        'buckets': dict(sorted(buckets.items())),
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--execute', action='store_true')
    parser.add_argument('--since', default='2026-12-01')
    args = parser.parse_args()
    print(json.dumps(archive(Path.cwd().resolve(), args.execute, since=args.since), indent=2))
