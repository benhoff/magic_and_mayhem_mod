# Campaign dialogue skip

The native shell places a styled **Skip** button inside the dialogue parchment,
beneath the portrait, on the first two ready cards of a conversation. The toolbar
option has been removed. **F12** requests the same action and remains available
on later cards and in fullscreen. One request
advances the current linked conversation; it records no seen-history or setting.
Clicking outside a conversation does not arm a later skip.

This is an intentional convenience policy, not reconstructed baseline behavior.
The widget requests a semantic action from the input adapter, which sends one
targeted F12 press/release through the existing Windows keyboard path. There is
no host pointer crossing the wire. The optional version-1 `.dialogue` sidecar
contains only numeric panel/canvas geometry, a transient conversation/page
ordinal and a seqlock heartbeat. Session lifecycle owns this mapping.

On the hash-pinned No-CD build, the guarded World key slot at `0x5c5dec`
normally points to `0x46c070`. The adapter handles F12 only for the owning
campaign World (`0x6cbb78`, vtable `0x5c5dd8`, context 0/5), outside the console.
Other input forwards to the original handler. Repeated keydown and key release
cannot restart or extend a skip.

Speech object `0x6c4838` supplies active `+0x21`, closing `+0x22`, ready
`+0x23`, and callback event `+0x40`. The original Return branch at
`0x46c47f..0x46c4b5` checks active/ready and invokes `0x574980`. That original
function destroys/frees its speech object and invokes its script callback.
Original `0x574390` sets closing and clears ready; `0x574410` eventually
performs normal retirement. The new policy calls the same original completion
function at most once per distinct ready event after an ordinary World tick.
It lets the original script schedule the next speech, and cancels before/after
ticks on closing or inactivity. Loss of ownership, 30 seconds, or 128 pages
also ends the request. No script event is directly marked complete, and no
simulation ticks or mana/health values are invented.

## Artwork placement

The read-only collector samples after the ordinary World tick and skip action.
It uses speech widget `+0x6d` only when active, ready, not closing, and owned by
the guarded campaign World. Original render `0x5746b0..0x574729` takes its source
Surface at widget `+0xc`, draw position at `+0x2c/+0x30` and target at `+8`;
original blit `0x58bf40` reads Surface width/height `+0x10/+0x14`, hence widget
`+0x1c/+0x20`. Display flag `0x6de6d5` selects 640×480/800×600. Off-canvas,
unreadable or zero geometry refuses publication. This is a statically traced
build-specific precondition, not new original comparison or census credit.

The control uses authored `CFG/speechbox.cfg` layouts 1–6, matching exact panel
and canvas sizes. A gold border, brown inset and original converted body font
fit the parchment. The reserved rectangle sits four to eight pixels below the 80×100
portrait, left of body/heading rectangles. Loading checks every covered pixel
against the actual JPEG's blue transparency key. Other layouts keep F12.
The host scales the control with the viewport's actual image rectangle, including
letterboxing/fullscreen and fractional DPI. Stale (>250 ms), unknown, mismatched,
third/later or absent cards hide it. A click consumes native mouse input and
requests the same targeted F12 pair; accepted input suppresses further buttons
for that transient conversation. Refused input leaves the button available for retry. No assets or seen-history are written.

## Checks and limits

The native policy controls cover a linked sequence, repeated event IDs, delayed
readiness, later-conversation isolation, ownership loss, bounds, and uptime wrap.
The [final original reference](campaign-dialogue-skip-reference-20261125-compatible.json)
executes the original x86 completion and close bodies with the original thiscall
ABI under FEX. OS calls, allocation dependencies, and the script callback are
supplied. It checks three speech completions, destruction/free, closing,
later-conversation isolation, forwarding, and LastError preservation. The same
fixture cross-builds as PE32; the successful execution is an isolated Linux x86
reference, not a Wine or live-game result.

The shell and menu observer build with Clang. The actual Qt/X11 input controls
pass at normal and high DPI, including the button's single F12 pair and refusal
while suspended/detached. Full live campaign progression, original script
scheduling across every dialogue type, tutorial commands, and native/original
presentation equivalence remain pending. These checks add no recovered function
census mapping or original replacement credit.

Wine reference attempts 01–03 remain failed observations: sandbox VM admission,
mismatched Wine/server startup, then a loader refusal. Attempt04 is an earlier
passing isolated x86 reference; the final report binds the simplified producer.
The [native checks](campaign-dialogue-skip-native-checks-20261125.json) retain
the exact native test log and build identities. Old linked evidence retains its
original fingerprints and historical statuses; changed shared source paths do
not renew those results.

```sh
python3 -B tools/test-campaign-dialogue-skip.py \
  --executable /path/to/hash-pinned/Chaos.exe \
  --report research/runtime/<new-immutable-result>.json --muvm
cmake --build working/build/qt-shell --target mnm-qt-shell qt-input-test --parallel 4
ctest --test-dir working/build/qt-shell -R '^qt-shell-input' --output-on-failure
```

The RTS controls and menu adapters both use the World key slot. Each now exports
its exact versioned thiscall callback (`MenuWorldKeyV1` /
`RtsControlsWorldKeyV1`), recognizes only the original entry or that named peer,
and retains the previous callback for forwarding. This supports either load
order and refuses unknown hooks. A one-time installation guard prevents a
second initialization from creating a forwarding cycle. No function pointer
crosses a process or wire channel. The compatibility reference checks both
peer-admission directions, non-F12 forwarding, F12 interception, unknown-hook
refusal and repeat-install refusal. The complete existing synthetic RTS fixture
passes108checks; public load-order observation remains a live validation gap.

The artwork controls producer `tools/test-dialogue-artwork-skip.py` builds the
PE32 observer and native shell, executes a read-only private-i386 collector
fixture under FEX, and exercises the actual styled Qt widget on installed
parchment and portrait artwork at both resolutions and normal/fractional DPI.
The synthetic fixture covers event/page limits, unreadable/absent geometry,
ownership, skip-active, close and readiness changes and confirms no game-memory
writes. Qt checks placement, stale data, unknown sizes, page limits, one semantic
click with no viewport mouse leakage, and conversation reset. Screenshots are
native widget previews; full live campaign appearance remains unvalidated.
The existing Qt/X11 F12 input checks are rerun. Earlier evidence retains exact
historical fingerprints and does not validate this new observation contract.

The [final artwork result](dialogue-artwork-skip-20261125-attempt04.json) passes
209 synthetic read-only collector checks, 72 Qt widget checks at each display
scale, shell/PE32 builds and both existing F12 input tests. Attempt01 corrected
an invalid fixture expectation for a nonzero epoch; attempts02/03 preserve the
protective refusal on shallow style 5. Its compact control now fits within paper
and all six styles pass. No failed observation is rewritten.

The final [combined artwork checks](dialogue-artwork-skip-combined-v3-20261125.json)
pass 209 read-only collector controls and 76 widget checks at each DPI, including
input retry. The current [RTS fixture](dialogue-artwork-skip-combined-v3-rts-20261125.json)
passes108checks after crowd-tick integration. The [preference regressions](dialogue-artwork-skip-combined-v3-title-checks-20261125.json)
pass all five selected tests. These combine current master ebc8e719's title
preference, sprite batching and crowd observations with this convenience UI.
They retain the original/live-game and unsupported-artwork boundaries above.

## Mission-start visibility repair

The artwork UI was integrated into local master by `57d7c98d0`, but its observer
copied only nine bytes when appending `.dialogue` to the channel filename. That
suffix has nine characters and needs a tenth byte for its NUL terminator.
Uninitialized stack contents could extend the filename and make `CreateFileA`
fail. The observer attempts this mapping once, so the host then receives no
cards and keeps Skip hidden. Prior synthetic collector checks supplied a mapped
buffer directly; they did not exercise the production open path.

The copy now uses `sizeof(".dialogue")`. The i386 fixture poisons the unused
environment buffer and checks the exact terminated filename, mapping admission
and repeat-open guard. The opt-in live-test trace uses the same sized-copy rule
for its own filename. It records at most 128 changed, read-only speech-state
rows; ordinary launches do not create it. It changes no speech or script state.

The private [before-fix campaign probe](dialogue-skip-visible-before03-20261125.json)
entered World with 236 native frames, but saw no published dialogue card and no
Skip button. Its channel sequence remained zero while gameplay/hover channels
advanced. Earlier setup refusals and later capture/deadline failures remain
separate immutable observations; they grant no successful-session credit.
The applicability planner also refused an unrelated historical database hash;
this change does not repair or renew that historical evidence. These probes
acquire the missing opening-dialogue observation rather than rerunning a player
acceptance matrix.

The [feature-phase controls](dialogue-skip-visible-final-controls-20261125.json)
pass 261 i386 checks, 76 styled widget checks at each DPI, both F12 input tests,
and native/PE32 builds. The [final live probe](dialogue-skip-visible-final02-20261125.json)
shows Skip below Hermes's portrait on the first 800×600 campaign card, clicks it,
and observes original speech inactivity and continued native presentation.
Its captures come from the Qt window itself. The automation waits for the
asynchronous World image before capturing, and allows 40 seconds for opening
and completion. It deliberately stops its private session afterward; the
native-only wrapper correctly grants no complete-session/normal-Quit credit.
This checks one campaign opening, not all mission scripts, live low resolution,
original presentation equivalence or physical hardware appearance. Prior status
dimensions and historical fingerprints remain unchanged.


The live-tested combined candidate was based on master `281c1149f`, retaining its
configured Stop routing, crowd checkpoint and grouped destination lines. The
new input-policy header is explicitly included in Skip's source dependencies.
[Current combined controls](dialogue-skip-visible-combined-v2-controls-20261125.json)
pass the same 261 collector/open and 76-per-DPI widget checks plus both updated
input tests. The [fresh combined campaign](dialogue-skip-visible-combined-v2-live-20261125.json)
again captures Skip on Hermes's first card, accepts one click and observes speech
inactivity and continuing native frames. The [grouped-line regression](dialogue-skip-visible-combined-v2-order-lines-20261125.json)
passes 102 checks. This is the same narrow800x600/private/diagnostic-stop scope;
no broader status is promoted. Earlier candidates remain preserved as distinct
source phases when master advanced. A duplicate retrospective receipt keeps the
master record canonical and retains the incoming exact record in the merge
report, its committed feature history and a distinct pending alias; no old
execution claim or receipt reason is renewed.


Master then advanced to `0307d8f4e` with retreat-status observation/presentation.
The [boundary review](dialogue-skip-visible-combined-v3-boundary-20261125.json)
checks full hashes of every named Skip input against the281c1149 live phase;
all match. The [current component checks](dialogue-skip-visible-combined-v3-controls-20261125.json)
rebuild the shell/PE32 module and pass261 i386,76-per-DPI widget and both input
tests. [Retreat/order-line controls](dialogue-skip-visible-combined-v3-retreat-20261125.json)
pass152 checks at each documented XCB/software and raster configuration; the
initial unspecialized hover refusal is retained. No original game is rerun
merely to refresh this unrelated source phase. The earlier live opening stays
historical, with no new current-whole-player/live, original-equivalence or
applicability-preservation credit. No status dimension is promoted.


The final96fd1daf candidate preserves the newer World/combat diagnostics and
removes the probe from ordinary Qt source/build configuration. The existing
smoke-test ABI is supplied only in an explicit probe build through
`tests/dialogue-skip-live-test.cmake`; the baseline installer gets a private
symbol in that build. Production `CMakeLists.txt`, `main.cpp` and
`campaign_smoke_test.cpp` retain the exact current-master bytes. The test body
lives under tests, and the Python producer checks the opt-in cache setting.
[Final current controls](dialogue-skip-visible-combined-v4-controls-20261125.json)
pass261 collector/open,76-per-DPI widget and both input checks/builds. A
[fresh final opening](dialogue-skip-visible-combined-v4-live-20261125.json)
again shows and clicks Skip beneath Hermes, observes original inactivity and
continued native presentation, then deliberately stops its private session.
The same narrow800x600/diagnostic-stop and remaining-script/hardware limits apply.
No old source phase or broader status is renewed.

```sh
cmake -S apps/qt-shell -B working/build/dialogue-probe \
  -DCMAKE_CXX_COMPILER=clang++ -DBUILD_TESTING=ON \
  -DCMAKE_PROJECT_TOP_LEVEL_INCLUDES="$PWD/tests/dialogue-skip-live-test.cmake"
cmake --build working/build/dialogue-probe --target mnm-qt-shell --parallel 4
python3 -B tools/test-campaign-dialogue-live.py --main-root /path/to/main \
  --build working/build/dialogue-probe --output working/new-dialogue-probe \
  --report research/runtime/new-dialogue-probe.json
```

The earlier probe source paths under `apps/qt-shell/dialogue_skip_live_test.*`
remain as unbuilt historical accounting inputs: the scoped gate still consumes
their old report fingerprints. Neither file belongs to the production target or
the current optional probe target. Their original bytes are preserved.


The next combined candidate is based on master `40401c235`, retaining bounded
navigation performance and scale qualification.
[Current controls](dialogue-skip-visible-combined-v5-controls02-20261125.json)
pass261 collector/open checks,76 widget checks per DPI and both input checks.
The preceding controls invocation used a nonexistent asset alias and its
[setup failure](dialogue-skip-visible-combined-v5-controls-20261125.json) remains
immutable; it is superseded by the correctly configured successful run.
[Navigation regressions](dialogue-skip-visible-combined-v5-crowd-20261125.json)
pass native/sanitized/i386 policies, original-helper/adapter controls and guarded
staging with unchanged original sections/preferences.
[A fresh private opening](dialogue-skip-visible-combined-v5-live-20261125.json)
again shows and clicks Skip under Hermes and observes original inactivity and
continued native frames. The opt-in probe and production Qt boundary remain as
described above. The same800x600/one-opening/diagnostic-stop limits apply; no
broader status, historical freshness or normal-Quit credit is asserted.


The latest combined candidate retains master `8f60744f7` optional combat-search
diagnostics. The [source boundary review](dialogue-skip-visible-combined-v6-boundary-20261125.json)
finds two changed named inputs since the successful40401c235 opening: the World
tick calls the unarmed diagnostic guard and the builder links its probes. Skip's
collector, policy, widget, input and production Qt source/configuration all match.
[Current controls](dialogue-skip-visible-combined-v6-controls-20261125.json)
rebuild the observer and pass261 collector/open,76 widget checks per DPI and both
input tests. [Current diagnostic controls](dialogue-skip-visible-combined-v6-combat-20261125.json)
pass synthetic collector/parser/replay, i386 probe preservation and installation
guards. No original game is rerun merely to renew the unrelated optional trace.
The40401c235 opening remains a historical narrow observation, with no new live
player, applicability-preservation, whole-session or original-equivalence credit.
The missing-NUL fix and opt-in probe boundary remain unchanged.
