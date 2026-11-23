# Live campaign history and playable replay

Native policy for No-CD `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
This extends the original campaign region-selection screen used by the normal
V23 native launcher. The separate Qt Realm prototype remains independent.

[Realm travel](campaign-realm-travel.md) adds Page Up/Page Down navigation between
reached realms while carrying the current character and preserving realm snapshots.

Hover a map to see its recorded best earned XP and completed difficulty, and
whether its ingredients were collected. Missing ingredients are named. Hover a
completed, recorded map and press **R** to replay it. Held-key repeats are ignored.
Older saves without a matching companion show unrecorded XP history and a
[current-inventory ingredient checklist](legacy-ingredient-checklists.md); a
mission without a retained start cannot be replayed through this feature.

## Reward and return policy

The original victory score getter supplies the mission's earned XP. The best
result is retained, and only `max(0, score - previous best)` is awarded. Equal
scores retain the higher completed difficulty. Ingredient completion is the
union of winning attempts. An unsuccessful attempt earns no reward.

Replay first saves the current campaign to an original-format `Replay recovery N`
save, then loads the recorded mission start through the original Load menu.
During the replay, user Save/Load actions are unavailable; Restart is supported.
After the mission returns to Realm or Main, the original loader restores the
campaign return save. Only the XP improvement and newly collected ingredients
are applied to that restored character. A recovery autosave then records the
result. Other campaign progress, character purchases and mission outcomes made
inside the isolated replay are discarded when the current campaign returns.

Return saves remain available in the normal Load list for recovery after a
process interruption. Only hash-bound automatic recovery saves belonging to the
same profile may be reused. Unrelated named saves are never selected for reuse.
Failed loads retire replay intent and retain the return save. A missing or changed
checkpoint refuses replay. Restart from an older mid-mission input regenerates
through the existing original initialization policy; it does not invent the
historical state from before that save.

## Original call boundaries

| Address | Scoped use |
| --- | --- |
| `004ea5a0`, `004ea280` | Original fastcall named Save/Load; seven verified entry bytes copied to trampolines |
| `00551a50` → `00550130` | Original Realm hover builder; append history using the original allocator pair `00597850`/`00597870` |
| `005c6a74` → `00552310` | Realm key callback; intercept non-repeated WM_KEYDOWN R, forward other input once |
| `0046b300` → `004a0e80` | Only the genuine victory award call; report score calculation elsewhere stays original |
| `00557040`, `004cd0e0`, `004aa800` | Original Load-screen push, edit setter and deferred Accept action |
| `00590bd0` | Original add-inventory operation after restoring the current character |
| `0065b250` | Primary wizard table, stride `093a`; XP at `+58`, 25 inventory words at `+8c` |
| `0046a150`, `006e9218` | Original victory transfer walks 42 six-word artefact records; types 97–117 become ingredient IDs 0–20 |

All patch sites and the called allocator/score/key/push/AddItem dependencies are
checked before any history patch is written. Original Save/Load, world reader,
mission initialization and menu lifecycle bodies remain authoritative. These
are invocation contracts, not claims that every delegated body is recovered.
Realm's custom initialized state can have base `+8 == 0`: the observed settled
return retains valid Realm resources, depth3, context5 and no world/transition.
Replay does not apply the generic initialized-menu `+8 == 1` assumption there.

Ingredient availability combines deployed artefact records observed during the
mission and valid script `ItemGained` and ingredient artefact references. Collection is read after the
original victory inventory transfer. The catalog uses installed realm scripts
and ingredient names in `CFG/mitt.cfg`. Missing script/catalog history is explicit.
This is an observed per-mission catalog, not an offline reconstruction of every
possible dynamically modified map or custom script.

## Persistence contract

Each original `Save/<name>.sav` may have `<name>.sav.mnm`. The companion is exactly
3,744 bytes: a 96-byte header and 57 explicit little-endian 64-byte rows. Header:
magic `MNMCMP01`, version1, build tag `40209ca7`, SHA-256 of the exact original
save, 32-byte profile identity, automatic-recovery flag and zero reserved bytes.
Each row stores known/best/difficulty/collected masks, checkpoint kind/size/hash,
observed available mask and catalog-known flag. No pointers or host layouts are
serialized. Invalid records are rejected transactionally. A missing or mismatched
companion supplies no per-map history. SHA-256 binds files; it is not authentication.

Original start saves live under
`Save/__mnm_campaign/<profile SHA256>/<A|B|C>-<region>.sav`.
The private cache admits only realms A–C and regions1–19. The persistent save
store carries these paths and root companions between disposable sessions,
preserving its concurrent-change checks. Deleting an original save retires its
orphan companion. The auxiliary namespace has a 512MiB aggregate bound. Copying
remains atomic per file, not a multi-file crash transaction; the companion's
save hash rejects a split timeline after interrupted copying.

## Validation and boundaries

PE32 controls cover admission-byte mutations, ABI forwarding, actual BCrypt
hashing, changed-save rejection, transactional decode, unknown/missing/all
tooltips, once-only awards, higher/lower/abandoned replays, Main/Realm return
guards, failure recovery, LastError preservation and original AddItem bytecode.
Twelve filesystem controls cover companions, cache staging, fresh sessions,
deletion, concurrent histories, unsafe paths/symlinks and storage bounds.

The isolated original-engine scenario uses an authored Celtic mission script,
explicit outcome inputs and a score increase. Original mission ticks, victory
award, Save/Load, replayed World, return restoration and fresh-process reload
execute. It proves XP100→150 awards50 to the restored XP400 campaign, and a newly
collected ingredient carries back. It does not prove a natural combat victory,
every realm/map/difficulty, native-render pixel equivalence, arbitrary scripts,
complete world/RNG/AI equivalence, power-loss safety or normal Quit. Mid-mission
regeneration without a suspended World parent has separate synthetic controls;
its full live replay matrix remains pending. Historical unrelated source
fingerprints and validation statuses are preserved.

Exploratory negative reports remain in the SQLite-backed
`campaign-history-live-20261123/` family: initial script-path and Wine sandbox
failures, a missing input catalog, fixture heartbeat expiry and first-Realm
tutorial/ready-flag handling. None grants validation credit. The existing
restart applicability planner also encountered an unavailable/mismatched
historical archive; no historical proof was refreshed or used as a current run.

The historical complete binary census is unavailable locally. Accordingly these
addresses are documented and hash-guarded native invocation contracts, matching
the existing restart policy, rather than newly asserted recovered-function/range
mappings. [Accepted controls and original-engine fixture join](campaign-history-live-20261123/acceptance-02.json) preserves that boundary.

Both replay and return Load entry also use the existing renderer-owned storage
admission service (`RenderPrepareStorageV1`, consumer1). Legacy rendering has no
owner and permits entry. A present owner must export and admit the boundary; a
refused start stays in the current campaign, while a refused return preserves
its pending reward and retries on a later ordinary tick. A fixture DLL exercises
this ABI, refusal, original-key forwarding, retry and LastError preservation.
It supplies no real renderer/driver/pixel equivalence evidence. The later
[acceptance](campaign-history-live-20261123/acceptance-03.json) supersedes the
earlier source snapshot for current implementation credit; its identity remains
retained.
