#!/usr/bin/env bash
# Run a CTest build tree configured with -fsanitize=thread and summarize the
# unique ThreadSanitizer report sites.
#
# Usage: tools/run-tsan-ctest.sh <build-dir> <out-dir> [ctest -R regex]
#
# Configure the build tree with, for example:
#   -DCMAKE_CXX_FLAGS_RELWITHDEBINFO="-O1 -g1 -fsanitize=thread -fno-omit-frame-pointer"
#   -DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld -fsanitize=thread"
# OpenGL tests start a private Xvfb, so run those outside restrictive sandboxes.
# Tests that replace global operator new (screen-resources, audio-boundaries)
# cannot link against the TSan runtime and are skipped by the build.
set -u
if [ $# -lt 2 ]; then echo "usage: $0 <build-dir> <out-dir> [ctest-regex]" >&2; exit 2; fi
BUILD="$(cd "$1" && pwd)"; OUT="$2"; REGEX="${3:-.}"
HERE="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$OUT/logs"; OUT="$(cd "$OUT" && pwd)"
rm -f "$OUT"/logs/tsan.*
export TSAN_OPTIONS="halt_on_error=0:second_deadlock_stack=1:history_size=4:report_signal_unsafe=0:suppressions=$HERE/tsan-qt.supp:log_path=$OUT/logs/tsan"
export QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-offscreen}"
(cd "$BUILD" && ctest -R "$REGEX" -j"${TSAN_JOBS:-4}" --output-on-failure) >"$OUT/ctest.txt" 2>&1
status=$?
grep -E "tests passed|\*\*\*" "$OUT/ctest.txt"
python3 -B - "$OUT" <<'PY'
import collections, pathlib, re, sys
out = pathlib.Path(sys.argv[1])
sites, examples, checks = collections.Counter(), {}, 0
for f in sorted((out / "logs").glob("tsan.*")):
    text = f.read_text(errors="replace")
    checks += text.count("ThreadSanitizer: CHECK failed")
    for block in text.split("==================")[1:]:
        m = re.search(r"WARNING: ThreadSanitizer: ([^\n(]+)", block)
        if not m:
            continue
        frames = re.findall(r"#\d+ \S+ (/\S+?):(\d+)", block)
        ours = [f"{pathlib.Path(p).name}:{n}" for p, n in frames if "/usr/" not in p]
        key = (m.group(1).strip(), " | ".join(ours[:2]) or "<library-only stacks>")
        sites[key] += 1
        examples.setdefault(key, (f.name, block[:4000]))
print(f"TSan reports: {sum(sites.values())} across {len(sites)} unique sites; runtime CHECK failures: {checks}")
for (kind, site), n in sites.most_common():
    print(f"{n:5d}  {kind:24s} {site}")
(out / "unique_reports.txt").write_text(
    "\n\n".join(f"##### {k[0]} @ {k[1]} (x{sites[k]}) from {v[0]}\n{v[1]}" for k, v in examples.items()))
PY
exit $status
