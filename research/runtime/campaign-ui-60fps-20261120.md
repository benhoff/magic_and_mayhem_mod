# Settled campaign map presentation at 60 Hz

The native overhead Realm map previously used the original 50 ms UI loop. The
bulk-fill optimization removed the larger adapter cost but left that 20 Hz limit.
This change separates map presentation from the original movement/AI tick. It is
an intentional native UI policy, not an original-engine equivalence claim.

## Pinned boundary

Build `nocd-40209ca7` is staged only after executable SHA-256 verification. Runtime
entry guards verify all 24 substituted/continuation bytes and the image base:

- `0x4e3f4d`: replace the original period load with a Realm/owner-thread-only
  presentation deadline. Accumulate 17/17/16 ms deadlines using the original real
  uptime, compensate small scheduling overruns and reset after a large hitch.
  The original 50 ms period global is never changed; other owners use it.
- `0x551d79`: intercept the original Realm draw call to cache pre-draw state.
- `0x55142b`: additional draws return at the original epilogue `0x551494`, before
  the embedded buttons, tutorial, tooltip and script managers.

The four embedded image buttons use `0x4cb5a0`, a pure image-selection/rasterization
callback, not the generic menu tick `0x5595d0`. Additional draws call that paint
callback directly. Tooltip drawing at `0x4db7e0` uses a restored `0x182`-byte state
snapshot. Script callbacks/cleanup at `0x56dab0`/`0x56da70` are never replayed;
active script slots block the accelerated mode. These observations identify only
the named paths and do not recover entire bodies or unresolved indirect flows.

## Timing and state

The existing Realm wrapper calls the original custom tick at most once per 50 ms.
Movement at `0x54ead0` continues to subtract four distance units per original tick.
Intermediate draws temporarily interpolate the previous/current route distance,
then restore authoritative travel records. Route changes and arrival snap. Visual
walking deliberately trails logic by one 50 ms tick. Flag/wizard ANI controllers
and border geometry replay the same pre-draw phase and restore their post-tick
state, so extra draws do not advance their animations or movement.

The policy requires native rendering and the admitted real fine uptime policy.
`MNM_CAMPAIGN_UI_CLOCK=0` disables it for comparison. The menu channel version does
not control the presentation policy: save-loading may use V13 while the public
player uses a later version. No Qt widget owns game addresses.

Optional `MNM_CAMPAIGN_UI_TRACE` creates a bounded version1 diagnostic file:
64-byte header, capacity8192, 64-byte append-only scalar rows. It records uptime,
logical/extra draw phase, original tick counter, authoritative/visual distance,
route and region identity, owner thread and unchanged original period. Header
words8/9 count restoration failures/checks. This is diagnostic memory mapping,
not a host-pointer shared contract or an FPS overlay that counts duplicate frames.

## Validation

Final measurements and retained report identities are appended after the bounded
baseline/candidate collection. The enclosing storage collector expects an
in-mission World and therefore fails on this overhead-map save. Its failed
Save/Load journey remains a failure; only the map trace, display cadence and
copied-save invariants are candidates for scoped acceptance.

Held dialogs, tutorials, script overlays and other menus keep their original
cadence. Complete campaign progression, arbitrary saves, physical scanout, normal
Quit and original-pixel equivalence remain separate validation boundaries.

### Accepted bounded results

- [PE32 ABI/policy controls](campaign-ui-60fps-20261120/splice-abi-final.json):
  16,512 splice cases across all128 tested status-flag combinations; GPR, stack,
  flags and LastError preserved. All24 mutated pinned bytes and wrong image base
  refuse. Thread/owner/period bypass, small lateness, large hitch reset, DWORD
  wrap, route/arrival snapping and logical-deadline controls pass.
- [Copied-save comparison](campaign-ui-60fps-20261120/comparison-final.json):
  final10s eligible Qt swaps increase **20.388 → 58.498 FPS** (2.869×). The 60Hz
  target remains subject to scheduling/render hitches. Logic measures19.304Hz in
  this candidate window; authoritative player travel/route/region sequences match
  the baseline exactly. There are206 nonduplicate interpolated walking draws and
  777 additional draws with zero restoration failures, including cursor-frame
  checks. Neither trace contains in-mission World generations.
- [Observer regression](campaign-ui-60fps-20261120/observer-regression-final.json):
  original-slot/receiver/byte guards, forwarding return/LastError, bounded logs,
  navigation/resume/world telemetry controls pass with the new policy disabled.
- [Baseline native window](campaign-ui-60fps-20261120/native-map-11.png) and
  [candidate native window](campaign-ui-60fps-20261120/native-map-13.png) were
  captured only after checking the Qt window PID belongs to this owned checkout.
  Visual inspection confirms map, walking character, flags and all four buttons.

The baseline predates final cursor-frame preservation and the retired-session
check. Its exact two differing source payloads are retained as
[clock source](campaign-ui-60fps-20261120/baseline-campaign_ui_clock.h) and
[wrapper source](campaign-ui-60fps-20261120/baseline-campaign_observe.h), verified
against that run's original fingerprints. The baseline disables extra draws;
those final changes affect extra-draw cursor handling, retired-context refusal
and observer LastError restoration, not its authoritative movement. The candidate
and forwarding fixture execute the final current policy source. Historical
pacer/clock and campaign contracts receive no broader validation/status credit.

Reproduce the retained-data check with `tools/analyze-campaign-ui-clock.py` and
its `--before/--after/--before-clock/--after-clock/--report` paths pinned in the
comparison. The bounded live collector driver, private save input/store settings,
staged build manifests, tested DLLs/Qt executable and raw observations are held
in task retention through observed integration plus14days. Both encompassing
Save/Load collectors terminate without their required in-mission World; this is
not successful normal Quit, Save/Load or whole-campaign acceptance.

The [scoped status summary](campaign-ui-60fps-20261120/coverage-summary.md) concerns
only this native policy. Guard VAs above supply implementation preconditions;
no new recovered function/range inventory mapping or full-corpus audit is claimed.
The unavailable historical original function inventory is not granted freshness.

[Bound preview acceptance](campaign-ui-60fps-20261120/bound-acceptance-complete.json)
adds prospective behavior/scenario bindings, fresh PE32 execution and fresh
retained-data analysis. Every declared dependency is checked against its actual
live compiled/backend source witness, fresh fixture or acceptance-process input.
It reuses the exact current-source live13 observation and explicitly does not
claim another original-game collection. This supplies the bounded preview's
formal source/contract binding without widening any recovered claim.
