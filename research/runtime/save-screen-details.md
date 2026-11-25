# Save/Load screen details

The native Save and Load screens show the selected save's realm and region,
campaign-map versus active-mission state, current-realm territory ownership and
file modification date. Both panels fit inside the original artwork list frame. The filename list,
typed-name matching, original row IDs,
save/load/delete requests and overwrite confirmations retain their existing roles.
Typing a new or unmatched name clears the selected save's details. Metadata
failures display unavailable details without rejecting an otherwise listed save.

This is read-only display policy. `save_game_summary.cpp` uses the existing
bounded No-CD container and version-20 save readers in `assets/`; it does not
restore a World, alter save bytes or add a new save format. Reads are limited to
16 MiB of packed save data and 32 MiB decoded, 256 KiB of configuration and 1 KiB
of region title. Missing, unsupported or malformed data remains unavailable.
Names resolve through the existing case-insensitive, root-confined asset resolver.

Field meanings come from the [save envelope](../formats/save-game.md) and
[realm-state research](persistence-progression.md#realm-initialization-and-progression).
The realm block starts at original `00659e51`; player index is `+100`, current
location is `+fcc + player*4`, and the native reader's first owner at `+138c`
corresponds to original region 1 (`+1388 + region*4`). `RealmView.cfg`'s
`regionCount` includes reserved region 0; the displayed denominator excludes it.
The installed Celtic/Greek/Medieval configurations declare 10/15/17 slots and
lastRegion 9/14/16. Dormant owner storage beyond that realm's configured regions
is excluded. This is territory control in the current realm, not a historical
mission-completion percentage or a reconstruction of earlier realm visits.

Region titles come from the installed Realm Viewer text assets, with a numeric
region fallback. World marker `17` means “Mission in progress”; marker 0 means
“Campaign map”. A file's local modification time supplies the displayed date.
The persistent save store preserves that timestamp when seeding, committing and
staging unchanged bytes into another installation. Earlier dates already lost
by historical copies cannot be reconstructed. No serializer, conflict policy,
campaign progression or engine wire contract changes.

[Current synthetic controls](save-screen-details-20261124/controls06.json) cover
the actual Qt widgets/controller and independently encoded saves, normal/high DPI,
plaintext/packed configuration, missing/corrupt/unsupported fields, invalid
counts, dormant owner slots, filename editing, row selection, layout, existing
transaction/confirmation controls and 15 save-store checks including exact
timestamp copying. Fixture input hashes stay unchanged while browsing. Installed original
artwork/screenshots validate the native panel layout; no fresh original-game Save/Load, actual-user
save compatibility, full campaign completion or existing milestone promotion is
claimed. Earlier encrypted-config and denominator findings remain separate
diagnostic records.


## Campaign-map Options entry (2026-11-25)

The retained [original menu trace](campaign-load-details-20261125/prior-menu-events.bin)
records Main Load at depth3, followed by campaign-map Mini mode4/context5 at
depth4 and Load at depth5. The adapter refused this Load with reason17/value5,
leaving the original filename-only screen visible. This caller differs from
mission Mini mode2 at depth5 and its storage child at depth6.

Storage admission now accepts the exact Main/Realm/Mini/Storage stack at depth5,
including the fixed Main, Realm and Mini receivers/types, Mini mode4/context5,
and Load caller17. The Qt wire reader accepts that parent17/depth5 projection
and the existing original-viewport return restores the metadata-enabled widget.
Main depth3 and mission depth6 retain their existing guards. Campaign-map Mini
itself remains original; Cancel returns to it through the original callback.
Save uses the same guarded entry. Metadata decoding and serializer behavior are
unchanged.

[Qt controls](campaign-load-details-20261125/controls01.json) cover Main Load,
original-controlled Realm Options Load, identical selected-save details, row
changes, Cancel, mission Load and Realm Save, including once-only write intent
and invalid-depth refusals. The [old-host negative control](campaign-load-details-20261125/prior-host-negative.json)
fails the new Realm Load assertion. The [private PE32 fixture](campaign-load-details-20261125/adapter01.json)
checks both storage variants, malformed stacks/types/modes/context/caller,
original Cancel dispatch and existing transactions. Its stale test linker was
updated to include the existing menu assembly object with its required setting.
No fresh live game run, Realm Options end-to-end acceptance, save corpus
compatibility or coverage-status promotion is claimed.
