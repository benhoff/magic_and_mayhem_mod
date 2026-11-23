# Native Realm Viewer preview

RealmViewerWidget displays the three original realm-map BMPs and supplied
regions with explicitly selected SPR flag frames. It is a native offline
campaign-map preview, not a live campaign service or replacement of original
menu execution. Main Menu's New Game now opens it; --realm-viewer opens the
same sample campaign directly. No engine commands or game process are started.

## Model, input and navigation

Campaign carries opaque ID/name, three region lists, realm and auxiliary
availability, active realm and a remembered selected ID for each realm. Regions
carry opaque ID/name, explicit Region Entry artwork ordinal, supplied flag-cell
position/frame, availability and Region Entry auxiliary availability. No banner
selection or unlock state is inferred from those IDs. Duplicate region IDs or
art ordinals, invalid realms/selections/art/positions, and oversized inputs are
rejected before mutation. Native limits are 8/12/16 records per realm, IDs up to
128 and names up to 256 single-line characters, flag frame -1 or 0..88, and cell
positions X=0..752/Y=0..548. -1 retains literal text fallback. Empty lists have no
entry request. An unavailable region remains selectable for inspection, but OK,
Enter and double-click cannot open it. Caller-disabled realm/auxiliary controls
remain disabled.

A single flag click selects it. OK, double-click or Enter on a flag requests
Region Entry with typed campaign/region/realm/artwork fields. Enter repeat is
suppressed; Escape/Cancel returns to Main Menu with New Game focus. Tab traverses
realm selectors, flags and actions. Selection is retained separately for each
realm. Long heading text is elided with its complete plain-text tooltip and
accessible label retained.

MenuPreview resolves an accepted region request against the current supplied
campaign and atomically loads the Region Entry model/art. Region Entry Cancel
returns to the same map/selection with flag focus. Each campaign/region's chosen difficulty
survives return/reopen locally; opening a different region starts at Initiate.
A second campaign with the same region IDs has its own difficulty snapshot.
Region Entry's nested Character/Grimoire/Spellbox paths still return to Entry.
The map's direct Portmanteau/Grimoire/Character paths return to the map icon.
Options opens native Preferences and returns to the map on apply/cancel; this
Options routing is a preview policy, not a recovered original callback.
Standalone Region Entry/auxiliary return routes retain their own callers.
A failed map, catalog, auxiliary or selected-region asset load retains the caller
and previously accepted models/art. The Region Entry loader now accepts a supplied
region plus root in one transaction, avoiding a partially changed previous screen.

The application adapter binds accepted Realm Viewer open/auxiliary/cancel signals
to existing optional menu audio. UI widgets contain no audio session lifecycle,
engine addresses or thread command encoding. Flag selection/realm switching do
not invent an accepted engine command or progression update.

## Art and native display policies

Maps, button pairs and flags use bounded native BMP/SPR APIs. loadAssets validates
all three maps and required sprites/tooltips before replacing display assets.
The separate application catalog reads installed display names and first FP
positions through AssetStore/native FP decoding; it supplies illustrative
sample-* IDs and exposes all 36 regions. Those IDs and all-enabled availability
are authored sample state, not original campaign state. [Asset evidence and
FP placement limits](../formats/realm-viewer-assets.md).

The 800x600 map scales with 4:3 letterboxing. Static flags use explicit frame zero
in the sample, with original signed origins, a 48x52 canvas and a selected outline.
The sample uses the first stored FP flag position, shifted upward 52 pixels and
clamped at the top as a native placement policy. Native realm selectors occupy
(530+90*r,10,84,39), and the elided heading (600,550,190,39); final captures verify
that these controls do not obscure the 36 sample flags. Cancel/OK/Spell Selection/
Grimoire use the original RlmBtn visual pairs at X=10/110/210/310,Y=550,94x39;
Character uses the shared face triplet at (410,530,60,60); Options is native text
at (480,550,94,39). Hover/pressed pairing and control placement remain native approximations.
Original SFT mask fonts are covered by [shared font integration](menu-font-integration.md).
PCX region silhouettes/borders, flags.ani and stored-route previews are now
covered by [visual integration](realm-viewer-visuals.md). Spell Research and exact
original screenshot/transition equivalence remain unimplemented/unverified.

## Verification

The synthetic qt-realm-viewer check covers bounded catalog reads, model validation,
all realms/remembered selection, availability guards, typed open/auxiliary signals,
Enter/double-click/repeat/Escape, literal labels, sprite/map/config rollback,
scaling/letterboxing, Main New Game navigation, per-region difficulty, nested/direct
Grimoire returns, selected-art failure and standalone-caller preservation.
All 23 targeted Qt menu/image/sprite/audio/help/startup checks pass.

An installed inspector under working/tests/realm-viewer-preview opens and returns
from all 36 Region Entry images, checks difficulty, all four direct auxiliary
returns, map reopen and Main New Game. Celtic-preview.png, Greek-preview.png and
Medieval-preview.png were visually inspected; a detected Medieval flag/control
collision was corrected before the final inspection. Installed --realm-viewer and
--main-menu smoke checks pass; conflicting menu flags exit 2. All 2,927 original
files verify unchanged before and after installed-asset experiments.

Campaign unlocking/ownership, actual wizard/loadout/knowledge snapshots, progression,
pause/session flow and engine-thread dispatch remain pending. These native checks
do not establish original live menu equivalence.

```bash
./tools/run-qt-shell.sh --realm-viewer
./tools/run-qt-shell.sh --main-menu
ctest --test-dir working/build/qt-shell -R '^qt-realm-viewer$' --output-on-failure
```

## Result hover and replay controls (2026-11-23)

The supplied region model accepts an optional earned-XP/difficulty result,
completion state and independent replay availability. Both a flag hover and
its map silhouette show the same escaped title, earned XP and one of Initiate,
Apprentice, Adept or Wizard. A recorded zero is displayed as zero; absent history
is labelled not recorded. The default model supplies no completion claim.

Optional per-map ingredient lists carry stable item IDs, display names and collected
flags. Hovers distinguish all collected, a collected/total count with missing
names, known empty maps and unknown history. Lists are bounded to 21 unique
items; names and IDs are validated and displayed literally.

A completed selection exposes a separate Replay map button above the ordinary
Open Region action. The campaign caller must explicitly enable replay. Mouse and
keyboard activation emit a typed replay request with campaign, realm, region and
artwork identity; ordinary travel/entry remains a separate request. Replaying can
be available when travel is unavailable. Model replacement and leaving the map
clear stale hover details; disabled widgets cannot emit replay requests.

This is presentation support only. The current live Realm wire has no per-map
result or replay command, and LiveRealmController supplies neither. The normal
native-render launch still uses original Realm presentation. No campaign score
history is inferred from ownership, no original save is changed, and no gameplay
replay or reward/persistence policy is implemented by this widget. Original
mission launch, script reset, reward handling and campaign-return validation
remain required before this request is available during ordinary play.

The synthetic [UI controls](campaign-map-results-20261123/qt-controls-02.json)
cover exact result labels/bounds, absent history, literal titles, separate typed
replay and travel intents, unavailable and disabled replay, keyboard repeat,
transactional invalid models, silhouette/flag tooltip parity and stale-hover
cleanup. The existing Realm bridge regression also passes. The visual fixture's
installed-assets loop now retains its campaign snapshot for the range lifetime,
fixing a Clang 22 dangling-reference diagnostic. No original/live validation
status is promoted.

The requested gameplay policy is XP earned per completed map, retaining the best
result and granting only `max(0, replay XP - previous best XP)` on replay. The
hover must also identify missed ingredients. These are accepted requirements for
the unfinished live service, not behavior supplied by the presentation widget.
The UI-only source batch remains independent. The subsequent
[live campaign service](campaign-history-live.md) implements acquisition,
hash-bound persistence and playable replay in the original Realm presentation
used by the normal V23 launch. Its R-key replay path and original-engine fixture
evidence are separate from this widget's synthetic replay signal.
