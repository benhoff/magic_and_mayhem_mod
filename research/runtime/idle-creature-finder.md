# Idle creature finder

The native player shows **Idle: N (F2)** near the top-right of the displayed World.
Click it or press F2 to select and center on the next eligible summon. Repeated
requests wrap through the current eligible actors. A held key does not cycle.
The count excludes ordinary and alternate wizard types0/24/25/26; the action changes neither orders nor teams.
Confirmed feedback names the selected creature type. Empty and refused searches
retain explicit outcomes rather than reporting selection success.

The feature accompanies the ordinary selection-only and full RTS controls modes.
`MNM_RTS_CONTROLS=0`, Quick Battle/multiplayer, menus, dialogue/chat, casting and
unavailable/stale observation hide the control and retain original key handling.
There is no session-persistent setting or save change.

## Assignment boundary

The existing conservative idle predicate requires behavior1, no follow reference,
queued-order byte, command mode, movement transition or engagement. This finder
also excludes nonzero actor `+fc`, which original No-CD `51e66b..51e696` reads when
counting living same-owner mana producers in `51e530`. Static inspection used
immutable SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
This field exclusion protects observed producer state even during behavior1.
It does not recover every guard/Power transition or infer intent from merely
standing still. A deliberately parked creature without a recognized assignment
can still be counted. Actual live guard/Power occupation remains a playtest gap.
The optional full shortcut pack's preexisting idle predicate is unchanged.

## Boundaries and lifecycle

Widgets express a semantic find action; session code owns the file/channel.
`<menu-channel>.idle` is a version1,128-byte little-endian numeric wire contract
specified in `protocols/include/mnm/idle_creatures_v1.h`. Separate host and engine
seqlocks bind request sequence, session, player owner, count, acknowledgement and
outcome. No actor/host pointer or C++ object layout crosses this wire.

After each ordinary original World callback, the Menu adapter calls the controls
DLL's versioned process-local `RtsIdleFeedbackV1` peer with its local mapping.
Observation never claims the input owner; the first ordinary input must establish
it through the existing adapter. The controls adapter admits that owner and settled campaign
World, re-captures the pool and current order flags, then invokes the preflighted
original selection/focus helpers. Post-helper selection flags must agree before
success is reported. The callback adds no simulation tick or command submission.
The peer is available in either DLL initialization order and absent controls
leave the optional channel unpublished.

Host request identities bind current session/owner. Each request is acknowledged
once, including rejected requests; empty search preserves selection. The host
allows one outstanding request, expires unchanged publications after500ms and
revokes pending identities while inactive. Runtime host lease is1000ms. Leaving
the eligible context advances a finder-only epoch, invalidating prior requests.
Slot-reset generations and pool/tick rollback reuse the existing controls policy.
The button rechecks session/owner across mouse press/release; F2 repeats are
suppressed and matching releases are consumed even if modifiers change.

## Validation

Run `python3 tools/test-idle-creatures.py --build OWNED_QT_BUILD --output
NEW_WORKING_DIRECTORY --report NEW_RESEARCH_REPORT` after configuring the Qt
build with Clang and `BUILD_TESTING=ON`. The producer retains serialized reports
and tested binaries/logs in SQLite. On ARM its isolated i386 fixture executes
through muvm/FEX, with explicit synthetic API/selection/camera peers.

The bounded report records current source fingerprints and a prospective claim.
Synthetic exclusions, cycling/wrap, empty search, exact-once requests, malformed
wire, ownership/context/lease failures and helper refusal are separate from the
Qt presentation/input checks and PE32/native shell builds. Existing selection
regressions run inside the fixture; finder normal/fractional-DPI and session
startup regressions run alongside it.

Broader unchanged viewport tests failed in attempt02 at their fullscreen-chrome
readiness assertion. The finder is not linked into that test; its presentation,
viewport and test source bytes are unchanged. A temporary diagnostic build
passed that initial assertion without production changes. Those attempts remain
in SQLite; this feature's acceptance does not renew full rendering/fullscreen
validation or claim that fullscreen readiness failure resolved. No live campaign or original
selection/camera equivalence is claimed. Parent evidence retains its historical
source identity and is not refreshed by these checks.


The [final bounded result](idle-creature-finder-owner-final-20261125.json) includes
explicit alternate-wizard exclusions and refuses to claim input ownership. The earlier bounded result retains its
own tested source hashes; it is not refreshed for the final adapter bytes.


## Combined callback review

Master advanced to9507b032 while this feature was prepared. The combined World
wrapper retains the combat observer immediately after the original callback and
the idle peer after hover sampling, with the original result/LastError handling.
Fresh component fixtures and PE32 builds bind the combined sources in
`idle-creature-finder-combined-20261125.json` and
`combat-observe-idle-finder-combined-final-20261125.json`. Both metadata indexes are
regenerated after reviewed keyed-record/journal/ledger union. This does not renew
live campaign, original callback equivalence or broader rendering claims.
