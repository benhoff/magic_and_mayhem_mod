# PE32 kind 13 candidate generation

Enable `MNM_KIND13_CANDIDATE=1` in a resident native-rendered No-CD
campaign with full RTS controls. Set `MNM_KIND13_CANDIDATE_OBSERVE=1`
to write `kind13-candidate.bin` on normal shutdown.

The hook at vtable slot `0x5c5a38` replaces the count-mode candidate
callback `0x43b4c0` under the original x87 environment.

- Pick the closest active effect of kind 0–4 or 6 after the actor's
  type, health and busy-state checks. Ties keep the first effect in
  engine order.
- Keep an effect already assigned to this source eligible. Skip a
  competing same-owner assignment from outside the source.
- Grant up to 20 units to a new goal and retain its remaining work
  on budget exhaustion. Run the original regional expansion and
  reconstruct its path through a guarded frame at `0x43b6aa`. Resume
  the same member before considering later source leaves.
- On a successful path, draw the original lifetime, request the 67
  ordered common features, and append health, maximum health, travel,
  path danger, initial danger and the destination check. Use the
  original inference and score adjustment, then advance the member
  on the next call.

Other contexts take the original candidate body. The engine owns
preparation, effect and source traversal, search containers, common
feature generation, inference, winner save and installed execution.
[Original evaluator export](../../tools/export-owner-planner.py)

The isolated i386 comparison matched all 7,680 calls across 384 cases.
The fixture uses the original regional search, effect and source
iteration, RNG and vector services. Recorder endpoints capture the
feature arguments, inference and scoring. Packed state, budget,
continuation, cursor words, 73 model features, allocation state, score,
RNG and x87 state matched. The destination test uses its region
receiver. The comparison skips the two unused descriptor words and
uninitialized search scratch words.
[Original comparison](kind13-candidate-pe32-compare.json)

Wine loaded the packaged DLL and repeated the same cases through its
installed vtable and search return. It logged 6,360 native calls,
1,320 forwarded calls, 368 regional probes, 153 budget yields and
180 emitted candidates while preserving Win32 LastError.
The saved campaign launcher failed before the original game entered
the World phase. Campaign execution and performance remain unverified.
[Release Wine fixture](kind13-candidate-pe32-wine-fixture.json)
[Campaign launch attempt](kind13-candidate-pe32-ram-validated-live.json)
