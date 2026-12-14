#!/usr/bin/env python3
"""Read-only worker for parallel SQLite evidence verification and JSON extraction.

Each worker opens its own read-only Resolver, verifies full decompression,
chunk boundaries, exact byte size, and SHA-256 via Store.copy(), parses JSON,
and returns only the small requested pointer values for the current audit
invocation. Any missing, corrupt, or unparseable object is skipped so the main
audit process executes its standard error path identically.
"""
import io
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from coverage_evidence import Resolver, _local_archive_mode


def _pointer(value, path):
    if path == '':
        return value
    if not path.startswith('/'):
        raise ValueError('JSON pointer must start with /')
    for key in path[1:].split('/'):
        key = key.replace('~1', '/').replace('~0', '~')
        value = value[int(key)] if isinstance(value, list) else value[key]
    return value


def main():
    request = json.loads(sys.stdin.buffer.read())
    root = Path(request['root'])
    archive_mode = request.get('archive_mode')
    token = _local_archive_mode.set(archive_mode) if archive_mode is not None else None
    resolver = Resolver(root)
    verified = []
    extracted = {}
    try:
        for job in request['jobs']:
            sha = job['sha']
            size = job['size']
            pointers = job['pointers']
            retain = set(job['retain'])
            buf = io.BytesIO()
            try:
                resolver.copy(sha, size, buf)
                doc = json.loads(buf.getvalue())
            except Exception:
                # Let the main audit thread report the exact standard error.
                continue
            verified.append([sha, size])
            fields = {}
            for ptr in pointers:
                if not ptr:
                    continue
                try:
                    value = _pointer(doc, ptr)
                except Exception:
                    continue
                if ptr in retain:
                    fields[ptr] = value
                elif not isinstance(value, (dict, list)) and (not isinstance(value, str) or len(value) <= 4096):
                    fields[ptr] = value
                else:
                    # Retain small structured assertion values too so `after`
                    # avoids re-decoding the whole report.
                    try:
                        encoded = json.dumps(value, separators=(',', ':'))
                        if len(encoded) <= 4096:
                            fields[ptr] = value
                    except Exception:
                        pass
            if fields:
                extracted[sha] = fields
    finally:
        resolver.close()
        if token is not None:
            _local_archive_mode.reset(token)
    sys.stdout.buffer.write(
        json.dumps({'verified': verified, 'fields': extracted}, separators=(',', ':')).encode('utf-8')
    )
    sys.stdout.buffer.flush()


if __name__ == '__main__':
    main()
