# Host-native summon inventory readiness

Set `MNM_SUMMON_READINESS_INVENTORY=1` with `MNM_SUMMON_READINESS_HOST=1`
to extend the pinned resident ARM64 No-CD route to mana-item readiness.
Use `MNM_SUMMON_READINESS_HOST=shadow` for same-call PE32 comparison.
The default host readiness mode covers current mana only.

The V2 channel adds 42 fixed-width mana magnitudes in slot order. The guest
projects each available kind 19 slot while the caster has a shortfall. The
host uses `wizardSpellWait` with the same credit from each slot as the original.
When a deficit remains, the guest calls the original readiness routine so its
production scan can update the shared iterator. Excessive magnitudes also
forward. The game owns the item count and actual mana writes.

V3 lineage records consumption only when the original execution visit that
uses the native item-ready result reduces the first eligible slot's quantity
by one and increases current mana. A later issue must use the same installed
task generation, caster, owner, and spell before the analyzer can join it to the
original debit and a uniquely observed birth.

## Exact cost and live comparison

The native worker and an isolated call into the original No-CD i386 readiness
routine used the same two mana-item magnitudes and partial current mana. At
exact cost, both returned zero wait. One fixed-point unit below cost, the
native worker forwarded the request and the original returned `INT_MAX` with
production disabled. Both original boundary calls left the production cursor
unchanged. The same oracle also ran the 8,192 existing cases.

Both live runs used the same private prepared Griffin save and companions.
The preparation added one kind 19 mana item to each of two non-player
wizards. The run kept original scoring and summon submission. The original
readiness run matched all 13 host item-ready replies (12 preparation, one
execution) and 15 current-mana replies. Both arms forwarded 11 inventory
preparation shortfalls and recorded zero timeouts, refusals or disagreements.

In the host run, an item-ready decision for owner 2, caster slot 3, and kind
15 reached original execution. PE32 consumed one item from slot 0 and raised
current mana from zero to 30. The same installed task cast the summon, PE32
debited six mana, and creature slot 12 first appeared alive 213 ms later.
This live witness covers the prepared save. Default activation, production
replacement, and unmodified campaign coverage remain open.

[Paired live result](wizard-inventory-readiness-20261202-paired.json) ·
[Host evidence](wizard-inventory-readiness-20261202-save-host.json) ·
[Original shadow evidence](wizard-inventory-readiness-20261202-save-shadow.json) ·
[Original oracle](wizard-inventory-readiness-20261202-pe32-oracle.json)
