# Ingredient checklists for saves without campaign history

`NP.legacy-ingredient-checklist` extends the ordinary original campaign-map
hover. When a map has no recorded result, it lists script ingredients against
the current primary wizard's inventory: **Already owned** and **Not yet owned**.
It distinguishes a missing script from a known empty checklist. Recorded maps
retain their observed winning-attempt ingredient history and best-XP display.
No save migration or companion backfill is necessary.

These labels describe current ownership, not historical pickups or completion.
An ingredient can have been obtained elsewhere; region ownership can change
without playing that map. Old map XP and missing original mission starts remain
unknown. This feature neither grants rewards nor enables replay without a start.

The bounded catalog scans valid `EVENT_1` through `EVENT_512`, `ItemGained`
IDs0–20, and artefact IDs97–117 in `DeployedArtefact`, `CharactersArtefact`,
`DependentArtefact`, `SpeechArtefact` and `Artefact1` through `Artefact10`.
Other quest/food artefacts are excluded. The offline reader independently
cross-checks selected Specific/Random MPS placements (Kind5, parameter0).
All ingredients placed in the canonical selected sections are included by the
script catalog. Arbitrary custom scripts and dynamic changes are not exhaustive.
This is native checklist policy, not a new recovered-function mapping.

`tools/inspect-campaign-ingredients.py --save SAVE --game INSTALL --html
working/reports/checklist.html --report research/runtime/NEW/inspection.json`
creates a read-only report for Celtic, Greek and Medieval maps. Its packed save
reader uses the existing No-CD container decoder. Primary-wizard XP at `+58`
and the 25 inventory words at `+8c` are checked against original named Load in
the scoped Ben fixture. Special inventory IDs are retained separately from the
21 spell ingredients. The original save is never rewritten.

Ben input SHA256 `0562aeadd8fdd1a7d51acfe68a5e4d9c158dea5c4eb25bb1d87e044d4e33d8d4`
loads in Greece with XP balance8 and ingredient mask703: Alectorius, Brimstone,
Tincal, Mandrake, Holly, Laurel, Hemlock and Clover. It owns every listed Celtic
ingredient. Belladonna (Thessaly) and Phosphorus (Parnassus) are not yet owned.
Neither observation establishes a missed historical pickup.

The installed RealmView configurations lead Celtic → Greek → Medieval, with
no previous-realm target. The separate [native realm-travel policy](campaign-realm-travel.md)
now adds travel between reached realms, preserving the current character and
captured realm progress. Ben's first Celtic visit deliberately reopens its starting
map state because historical Celtic map state is absent. The HTML checklist
itself remains read-only and does not change Ben's realm.

[Acceptance](legacy-ingredients-ben-20261123/acceptance-01.json) joins five
offline controls, PE32 checklist/reward/ABI/refusal controls, unchanged Ben's
original named Load, all37 installed battle-map catalogs and a physical mouse
hover screenshot of Thessaly. Separate original-engine replay and fresh-process
Load regressions retain the existing authored outcome/score limits. This is not
natural victory, cross-realm travel, historical XP reconstruction, native pixel
equivalence or complete original-script reconstruction. The parent applicability
planner encountered a historical archive hash mismatch; fresh scoped executions
supply current proof instead of rewriting the parent's evidence identities.
