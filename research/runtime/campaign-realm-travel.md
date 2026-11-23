# Campaign travel between reached realms

Native policy `NP.campaign-realm-travel` extends the ordinary campaign map in
the V23 launcher. **Page Up** returns to the preceding realm; **Page Down**
visits the next realm already reached by that campaign. Region hovers include
these shortcuts. Repeated keydown, active missions/replays, transitions,
unsupported player slots and unreached destinations refuse travel.

The current character travels with full original-serialized wizard state,
including experience, ingredients, attributes, spells, research extension and
lists. The original controller serializer preserves the current loadout;
current global fields/counters and the primary name/portrait are carried too.
Each realm retains its own full original campaign save: ownership, locations,
scripts and opponent wizard records. The current campaign-history ledger stays
active during the snapshot Load, retaining best results across realms.

An older save such as Ben contains no previous realm block. The user explicitly
selected reopening Celtic from its starting map state with the current character.
Greece is first captured intact; subsequent trips restore the saved realm states.
This does not reconstruct historical Celtic ownership, pickups or XP. New
campaigns capture the source realm before ordinary forward transitions. A normal
forward exit into a realm with an existing snapshot restores that snapshot with
the current character, rather than reinitializing its map.

The first region in a reopened realm can put the player beside an opponent.
A guarded native predicate defers that automatic encounter while browsing its
starting region. The original availability filter otherwise hides every flag
when the player owns no territory. For a deliberately reopened Celtic realm at
region1 with no owned visible regions, three guarded read gates expose only the
current first region's flag, hover and click. The original click branch still
opens its normal enemy mission entry. The exception ends after gaining territory
or leaving that starting location; fresh campaigns, replay, other realms and
remote regions retain original eligibility.
Movement/ownership fields are not modified to bypass the encounter. Fresh New
Game and ordinary movement outside that reopened starting region keep the
original automatic entry. A redirected forward exit retires its old Realm tick
after pushing original Load, before that old view's resources run again.

## Original invocation boundaries

Build SHA256: `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.

| Address | Bounded use |
| --- | --- |
| `0055181f` (seven bytes) → `00551826` | Admitted movement-state read before automatic-encounter test; native gate preserves registers/stack and supplies nonzero only for the browsing policy |
| `0055072d` (six bytes) → `00550733` | Flag loop's mode read; only loop index0 may see starting-region access |
| `005512ed` (five bytes) → `005512f2` | Hover eligibility mode read; only hovered region1 may see starting-region access |
| `00551ace` (five bytes) → `00551ad3` | Click eligibility mode read; only selected region1 may see starting-region access; later battle/movement mode reads stay unchanged |
| `00592e90`, `00593560` | Original single-wizard writer/reader using the original CRT stream |
| `00577580`, `00577610` | Original controller writer/reader |
| `0059cae2`, `0059c4c3` | Original CRT open/close; never mix these pointers with Win32 file handles |
| `00552105`, `00552167` | Admitted original configured realm-change state/path loader; a missing older snapshot uses canonical realm configuration |
| `0056cf00` | Original script reset for the deliberately reopened realm only |
| `00659e51 + e8c/84c` | Current primary portrait/name metadata; complete realm state remains original-serialized |

All four read gates and delegated dependencies are checked, and every affected
page protection is acquired, before any travel hook is written. Unsupported bytes disable travel independently of the
existing history feature. These are scoped invocation/admission contracts, not
complete recovered-function or binary-range claims. The historical full binary
census is unavailable locally; existing mapping statuses are not promoted.

## Persistence and recovery

Original saves gain a separate `.sav.mnt` companion: 192 explicit bytes, magic
`MNMTRV01`, version1, build tag `40209ca7`, exact original-save SHA256, existing
history-profile SHA256, highest reached realm, reopened-realm bitmask, eight zero
reserved bytes and three snapshot SHA256 values. No pointers/object layouts are
persisted in this companion. Mismatched/invalid metadata refuses travel.

Snapshots are immutable original `.sav` files under
`Save/__mnm_campaign/<profile>/T-<save SHA256>.sav`. Branching through an older
named save retains that save's referenced realm versions. The bounded persistent
save store carries companions/snapshots across disposable sessions and preserves
concurrent-copy conflict checks. Original Delete also retires the orphan travel
companion. Unreferenced snapshot collection is not implemented.

`Realm recovery N` checkpoints the source before travel; `Realm arrival N`
records the completed arrival. Only a hash-bound automatic save of the same
profile may be reused; user named saves are not overwritten for these slots.
An interrupted flight can be recovered through the normal Load menu. Ordinary
Save/Load and replay cannot start during an active travel operation. A failed
original target Load requests the saved source through original Load; metadata
and cached-byte failures remain explicit. This is not a multi-file power-loss
transaction or a guarantee of automatic process-crash continuation.

## Validation

[Acceptance](campaign-realm-travel-20261123/acceptance-01.json) joins physical
Page Up/Page Down cycles from unchanged Ben, a configured forward-exit fixture,
fresh-process original Load and repeated travel. Complete original-serialized
primary records/controller/global fields are compared, as are captured realm
bytes except the20 current-primary name/portrait bytes (checked separately),
all script/path bytes and all79 opponent records. Explicit test inputs add
one XP, Belladonna, Celtic region2 ownership and opponent XP321. A physical map
click and original Enter callback start Celtic World1 through clock20 after the
fixture grants region2 ownership. That earlier fixture did not establish access
from the untouched reopened starting state. This is not natural conquest/victory.

PE32 controls cover metadata/hash/profile/bounds/temporary-file recovery,
unreached/repeated/busy/roster/renderer refusals, all79 admission-byte mutations,
repeat installation refusal. Mutable fixture state is isolated above the original
address arena with explicit layout guards. The original-engine cycles exercise
the actual mid-function gate without modifying serialized movement state;
it is not invoked as a C function. Fourteen save-store controls and fresh replay/reload,
restart and legacy-hover regressions retain their stated scopes. Earlier stalled
arrival/fixture failures remain separate SQLite-backed records. The historical
applicability planner fails an archive-hash check; fresh scoped runs supply current
proof without rewriting parent evidence. All-map/Medieval gameplay, natural
final-region conquest, complete crash/failure matrices and native pixel equivalence
remain unvalidated.

## Reopened starting region correction

The blank Celtic map reported with `run-native.sh` exposed a gap in the previous
fixture: it granted region2 ownership before testing map entry. Unchanged Ben's
reopened Celtic state owns none of its nine visible regions, so the original
flag/hover/click predicates reject every region while the encounter gate keeps
the player on the map. Missing historical conquest flags and missing starter
access are separate issues.

[Starting-access acceptance](blank-celtic-20261123/acceptance-02.json) binds the
newly admitted flag/hover/click read sites to 29,184 PE32 internal-frame cases
(all GPRs, EFLAGS and ESP), every one of 95 travel admission-byte mutations,
unchanged-Ben original-engine flag/click/World20 execution, and a separate
native-only public-input journey using the production menu adapter. Original
and native arrival saves retain the complete current primary/controller/global
state, XP8 and ingredient mask703 without granting territory. The native journey
uses the unchanged main-checkout Qt executable with this checkout's runtime
sources, a stopped admitted prefix clone and isolated host/legacy displays.
The DirectPlay archive path is redirected to its immutable owner through a
retained test-only Python bootstrap. Normal Quit, all-map unlock, historical
ownership reconstruction, natural victory and native pixel equivalence remain
outside this check. Harness preparation/target-discovery failures remain separate
records rather than successful game validation.
