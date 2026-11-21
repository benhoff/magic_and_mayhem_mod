# Native rendering slowdown in timed.sav

A private copy of the 440335-byte save (SHA-256
`740787f2d72ffcffdb993c7b3f3dce972c084b00720dcba13bf93b1d1264d66e`)
reproduces 9.75 engine FPS with native Apple M1 rendering. Native
presentation is 19.74 FPS, with no World pixel readback or legacy fallback
in the measured loaded scene. The user save remains unchanged.

The loaded scene retains the original 50 ms/20 Hz pacing target. A bounded 256-update
trace has one counter increment, one World queue and eight global ANI calls per
update, with draw suppression 0. Update intervals average 105.71 ms; 10.59 ms precede
scene production, 1.74 ms reach the World queue, and 93.21 ms remain through the next
update. These are nested wall intervals, not separate CPU self times.

The protected-store census finds 28,504 scalar WORD writes at twelve sites in the
original `0x556380..0x556807` leaf. A guarded leaf-copy experiment replaces only those writes
with the existing native value-only store service, keeping original geometry and
control flow. In the same instrumented native-only scene it raises engine FPS
from 9.33 to 19.81 and native presentation from 31.52 to 55.91; all 28,504 writes use
the service, with zero guarded-store faults. The earlier less-instrumented
9.75/19.74 figures are separate witnesses, not the paired baseline.

The final default-path replay, without the temporary profiling hooks, completes
434 Worlds at **19.96 engine FPS / 57.11 native presentation FPS**. World readbacks,
pixel reply bytes and native readbacks are all zero. These are bounded diagnostic
observations, not a universal FPS guarantee or display scanout measurement.

The final candidate defaults to this path when the native write provider exists.
`MNM_MINIMAP_SCALAR_STORES=0` selects the prior guarded-store path. It does not
change saves, preferences, simulation speed, draw skipping or game balance.

The original leaf remains executable build-specific code. The new policy owns
its full-body guard (1,159 bytes), relocation of 27 internal branches and twelve store-service thunks;
it does not claim to recover the complete minimap algorithm. Synthetic pixel and
machine-state comparison and a final default-path native run are recorded
separately. The final [isolated original comparison](timed-fps-20261120/scalar-controls-09.json)
passes 384 cases, 11,316 service stores and 1,164 controls. It compares complete
pixels/padding and object state, general registers, defined flags/DF, LastError
and floating-point state, including nonempty x87 stacks, varying TOP and pending
unmasked exceptions. The latter retain the original WORD instruction without
calling the provider. Every original leaf byte is independently mutated to
check refusal. Provider/option guards and installation idempotence also pass.

The earlier individual-site detour attempt crashed because branches entered
overwritten following instructions; it was abandoned. The accepted clone copies
the complete leaf and remaps its internal targets. External/same-process thread
sampling stalled the emulated game and supplies no performance credit. The
retained negative results distinguish those attempts from the passing controls.

The campaign diagnostic temporarily extended the loaded-scene dwell and bypassed
an unavailable screenshot OCR step. Its source and tested shell are retained;
those diagnostic Qt edits are absent from the final source. The production PE32
sources in the final replay match this change. The enclosing campaign harness
still fails on leaving the mission for the campaign map, and cancellation ends
the bounded render-owner session. Full campaign/normal-Quit acceptance,
unknown original callers, fault-PC equivalence and original-driver equivalence
remain separate milestones. Earlier minimap proofs retain their historical
identities and source-drift limits.

[Analysis and reproduction inputs](timed-fps-20261120/analysis-accepted.json),
[final native counters](timed-fps-20261120/loaded-16-native.json) and
[retained payload inventory](timed-fps-20261120/retained-inputs.json) are SQLite-backed.
Reproduce the isolated comparison with `tools/test-minimap-scalar-stores.py`
using an owned stopped Wine prefix, prospective claims and a new report path;
the report records exact commands and source hashes. The private campaign driver
and per-attempt launch/configuration are retained for diagnostic replay.

The pinned whole-binary inventory is unavailable locally. Formal census mapping
of `0x556380` and the coverage comparison milestone therefore remain pending.
The native policy retains exact executable/body hashes and address links above;
the passing mapped controls do not replace the missing inventory or confer a
recovered-behavior promotion.
