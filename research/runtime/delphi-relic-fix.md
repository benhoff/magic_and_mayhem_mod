# Delphi relic theft and invisibility

User-reported bug, 2026-11-23: picking up Delphi's relics while Cornelius is
invisible still makes the Redcaps or Centaurs hostile. This change intentionally
adds a visibility requirement to those mission events; it is a gameplay fix,
not a claim that the retail behavior was recovered differently.

The installed `Realms/Greek/GreekScript4.CFG` has SHA-256
`a48dad7921c69d94455015520eae0acb07c5691e67e210d375cd96c16ab1a9a0`.
Events 46/48 accuse Cornelius when he possesses artefact 14/20 and has not yet
returned the other tribe's heirloom; 47/49 make the respective tribe hostile.
Events 55/64 warn about taking back a returned heirloom; 57/66 check possession
again after the existing 100-unit grace period and make the tribe hostile.
These eight events lack a visibility condition. The Place of Power theft
events 38/45 and the higher-difficulty Gaea betrayal sequence remain independent.

`tools/delphi_relic_fix.py` adds exactly these three lines to each of the eight
event sections, preserving every other source byte, CP1252 text and CRLF:

```ini
TriggerTarget = CHARACTER
TriggerCharacter = Cornelius
VisibleState = IS_VISIBLE
```

The original No-CD build is
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
Static inspection finds `VisibleState` parsing at 0x55cfc4–0x55d074:
`NULL`, `IS_VISIBLE`, `INVISIBLE` select event field +0x278 values 0, 1, 2.
The trigger-character path begins at 0x566346; a nonzero trigger target is
required to reach the character restrictions. Supplying `VisibleState` alone
would be insufficient. The visibility predicate at 0x5668e4–0x566924 rejects
mode 1 when candidate actor +0x8c is nonzero, and mode 2 when it is zero.
These are selected static links and an isolated instruction-window check;
no complete function, dispatcher census or caller equivalence is claimed.

Consequences are deferred while Cornelius is invisible. Becoming visible while
still possessing the relic can trigger the existing theft consequence. This
does not add a permanent theft exemption or infer which witnesses saw a pickup.
The relic return/reward chains, diplomacy from fighting or capturing Places of
Power, and Gaea's scripted betrayal retain their original conditions.

`prepare-menu-observer.py` applies the fix to its private game copy when actions
are enabled. Passive observation, including `original_gameplay`, bypasses it.
`run-game.sh` applies it to the writable runtime after copying the source. Both
launch paths preserve their source installation and executable bytes. Exact
patched output is accepted idempotently; missing/custom mission files are
preserved and reported as skipped. Redirected write paths are refused and an
atomic replacement prevents a hardlink from mutating a source file.

The fix applies when the engine reads this script for a newly entered/restarted
Delphi mission. It does not rewrite saved event state, remove already-saved
hostility or alter a running process. Loading an existing in-mission save has
not been validated as an adoption route.

Validation:

- Six Python controls pass: exact eight-section edits and unchanged other
  events; idempotence; drift/partial-patch refusal; private atomic writes and
  hardlink separation; custom script and unsafe-path preservation; actual
  preparer selection for action versus passive observation.
- Twenty freestanding x86 fixture cases execute the original 64-byte visibility
  predicate unchanged through muvm/FEX. Modes 0/1/2, zero/nonzero/high-bit
  invisibility words and invisible-to-visible retesting pass. The fixture supplies
  entry registers/stack and a success boundary; it does not execute script
  parsing, character lookup, event scheduling, diplomacy or a live mission.
- `bash -n tools/run-game.sh` passes. Immutable originals verify before/after.
- [Patch controls](delphi-relic-fix-20261123/patch-tests-01.json),
  [original gate](delphi-relic-fix-20261123/visibility-02.json) and the
  [sandbox refusal](delphi-relic-fix-20261123/visibility-01.json) are SQLite-backed.
  The refused VM attempt grants no execution credit.

Reproduction (use a fresh output/report identity):

```sh
python3 -B tests/test-delphi-relic-fix.py --script /path/to/installed/Realms/Greek/GreekScript4.CFG
python3 -B tools/test-delphi-visibility-gate.py --executable /path/to/installed/Chaos.exe \
  --output working/tests/delphi-visibility-new \
  --report research/runtime/delphi-relic-fix-new/visibility.json --runner 'muvm --'
```

Remaining validation: a full Delphi mission with both relics, both return orders,
visible/invisible pickup and grace-period transitions, and saved-game adoption.
No whole-mission, current-save repair or live replacement status is promoted.
