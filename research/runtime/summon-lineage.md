# AI summon decision and birth observation

The opt-in lineage trace wraps five original kind 15 vtable entries on the pinned
No-CD build. Preparation at `0x4420d0` starts a session-local task generation.
Candidate enumeration at `0x4422a0` records the final score and the applied host
request, when present. The original winner save at `0x442660`, lifetime
installation at `0x442680` and execution at `0x4426d0` each forward to the
engine body. An issue row requires the original issued latch to change.

The replay joins those rows on the guest gameplay thread using generation,
caster, owner and species. The spell observer supplies original mana debit
during the execution call. The gameplay observer supplies a unique new living
actor with the selected owner and species. An overlapping accepted cast
or ambiguous birth supplies no attribution. The trace has a fixed bound and
a closing record. It stores no memory addresses and makes no simulation edits.

`tools/test-crowd-navigation-live.py --summon-lineage stock` and
`--summon-lineage host` take a private prepared save triplet with
`--arm original --controller tools/navigation-scale-controller.py`. The
controller loads the battle through the original menus and advances it using
ordinary input. Pass `--summon-quick-battle` in place of `--seed-save` to
start the documented Quick Battle setup. The host arm also requires the
checked ARM64 score worker.

## Local Quick Battle result

The scoring adapter also admits the pinned local single-player Quick Battle
World when the checked host channel is active. Full RTS controls, the original
World receiver, x87 mode, task data and scoring bounds remain guarded. The
original task still owns candidate enumeration, winner installation and casting.

The host-scoring run on map 2 used the documented four-player setup with 200
mana, 800 health and 30 control capacity. It accepted 64 of 64 host scores
without timeouts, refusals or disagreements, over 510 advancing World updates.
Two host-scored winners reached unique observed creature births.

| Host request | Owner / caster slot | Spell / species | Mana debit (fixed point) | New creature slot |
| --- | --- | --- | --- | --- |
| 16 | 1 / 1 | 15 | 1536 | 9 |
| 56 | 2 / 2 | 19 | 3840 | 14 |

The stock and host arms start fresh instances of the same scenario with 102
matching source fingerprints. Over 509 advancing World updates, the stock arm
traced six complete summons. Both arms observed caster slot 1, owner 1,
summon species 15 with a 1536 fixed-point mana debit.
Quick Battle uses its results menu on Escape. The retained Forest and Overlord saves yielded no scored summon-to-birth
witness. A later [native submission handoff](summon-cast-host.md) uses the
installed winner after original placement. Timing qualification remains open.
[Host result](wizard-summon-lineage-20261202-quick-host-local.json) ·
[Stock result](wizard-summon-lineage-20261202-quick-stock-final.json)


The rebuilt DLL matches the binary used in both live arms. Its separate
original i386 and packaged Wine regressions match 1,792 callback slices. All
64 host requests in the Wine regression were applied. The fixture supplies
the lower actors, profiles and scoring endpoints.
[Packaged callback regression](wizard-summon-lineage-20261202-release-check.json)


## Identical Griffin save comparison

Both arms loaded the same verified three-file save. All 15 candidate records
and eight provisional winner records matched on stage, generation, owner,
caster, species, predecessor and recorded score bits. Stock observed 929
advancing World updates. The host observed 930 and applied all 15 scores with
zero timeouts, refusals or disagreements. Neither arm installed a summon task
during the 45-second window, so this saved campaign validates the scoring
and winner-save boundary. [Shared-save comparison](wizard-summon-lineage-20261202-saved-pair.json)

## Handoff to ordinary planning

The combined Quick Battle probe joins a complete kind 15 lineage to a
later kind 6 task and movement or stop on that same summoned creature.
It can require all three existing native summon handoffs on that lineage.
[Combined planner acceptance](owner-task6-composed-loop.md#live-link-from-summon-to-kind-6)
