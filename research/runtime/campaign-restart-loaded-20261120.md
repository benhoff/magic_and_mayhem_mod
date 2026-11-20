# Restarting a loaded campaign mission

The previous implementation explicitly discarded Restart availability on every
named Load and only armed capture after a native Region Enter request. Being
inside a valid campaign mission was insufficient. This change removes that
session-history dependency without treating a mid-mission snapshot as its start.

For the pinned No-CD build
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`,
the named loader `004ea280` restores campaign/wizard blocks, then six generation
DWORDs at `00656620`, before its call at `004ea4d2` to World reader `00471af0`.
Ordinary Load and exact checkpoint restarts continue through that reader. Only a
confirmed Restart using a loaded mid-mission input substitutes the original
initializer `00470950`. It uses the restored path/configuration and seed
`00656624`, resets the World clock and recreates the mission's entities/scripts.
The original World teardown `0046ab30` runs before the named loader restores
campaign data. The original abandon-script rollback `0056d0a0`, receiver
`006f37f8`, argument one, runs after that restore and before initialization.
Otherwise the loader reintroduces active script records bound to old creatures.
The rollback retires transient mission records, resets uncompleted permanent
records and preserves completed markers and campaign completion flags.
Original World activation `0046a460` follows fresh initialization, pairing with
the full teardown and restoring initialized/UI/session ownership before resume.
The reader's preceding original release `00477060` (receiver `006c3898`) and
map-owner clear `005458b0` (World+12) run before initialization. No raw simulation
pool writes are introduced.

The call at `005512a4` in original campaign battle launch is also wrapped to arm
start capture after successful initialization. This covers original Region
controls reached from loaded campaign maps. Both five-byte call anchors and the
called body prefixes must match before either call displacement changes.
The executable remains unchanged on disk. V23's existing semantic request,
generation, ACK, original Mini/Load callbacks and native renderer handoff remain
the transport and lifecycle boundary. No new address or filename travels over
the wire.

The first initialized World tick after a named Load writes a private restart
input. An already-zero clock uses it as an exact start; a progressed clock marks
it for regeneration on Restart. After regeneration the first World tick captures
an exact new start. Saving or loading a named file never overwrites that named
file as part of Restart. Main/exit invalidate pending state and failed writes
never enable Restart.

This policy preserves the persistent campaign data present in the loaded save.
It does not recover earlier wizard/campaign values if they were already changed
and committed before that save. Full original RNG/AI/script/world equivalence,
all campaign maps, malformed/corrupt save recovery and serializer durability
remain separate boundaries. The prior Celtic checkpoint result remains a
historical result with its original source fingerprints.

These address links describe native orchestration of original callees, not newly
recovered implementations of those bodies. The unchanged historical whole-binary
inventory is unavailable locally; this work claims no whole-corpus inventory
audit or new recovered-function mapping. Native policy and its bounded execution
witnesses remain separate from original semantic recovery statuses.

The [fresh-process run](campaign-restart-loaded-20261120/live-fresh-06.json)
loads an original Celtic Adept mission saved at clock 3, regenerates it on the
first Restart, then restores its new checkpoint on the second. Both original
Load boundaries have clock 0 and match the original initial wizard's checked
slot/type/owner/health/position/mana fields. Fresh native resident presentation
resumes after each. The named save remains byte-identical. Its initial reference
and mid-mission save came from a retained acquisition whose later encompassing
journey failed; the new run pins those exact input hashes and does not relabel
the old journey as passing.

[Save comparison](campaign-restart-loaded-20261120/progress-01.json) preserves
all 80 wizard records, the raw realm block, configuration/map paths and all six
generation DWORDs. [PE32 controls](campaign-restart-loaded-20261120/adapter-09.json)
pass 61 mutated admission anchors and execute the actual original script rollback
body against active/transient/completed records and campaign flags. The UI's
four [focused Qt tests](campaign-restart-loaded-20261120/qt-01.json) also pass.

Failed setup/input attempts and earlier source phases remain retained. In
particular, [the fault context](campaign-restart-loaded-20261120/live-fault-01.json)
binds an inactive creature 1 to the original script-deployment caller 0x5692df and
maximum-health fault 0x5075f7. Resetting the restored script transaction and pairing
teardown/activation resolves this observed path. Optional diagnostic capture
writes one 384-byte context and continues the original exception chain; it never
suppresses a failure. These controls establish no complete campaign, all-map,
normal-Quit or original engine equivalence milestone.

The combined candidate against master `026aaaaa` rebuilds the shell and passes
the four Qt controls again. A [fresh live run](campaign-restart-loaded-20261120/live-combined-01.json)
with the optional fault diagnostic disabled repeats both restarts, observes
World clocks `[3, 0, 0]`, resumes resident rendering and preserves the named save.
Its [progress comparison](campaign-restart-loaded-20261120/progress-combined-01.json)
again preserves all 80 wizard records, realm and generation inputs. These new
reports retain their own source fingerprints; historical results are unchanged.
