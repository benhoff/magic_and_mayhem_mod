# Greenhenge Regus Save and Load in the native viewer

The native encounter viewer opens the same captured Greenhenge crop used
by the [headless campaign continuation](campaign-kind5-regus-save.md). It
starts paused at tick 2 with the selected CelticScript2 event 8 candidate
and installs the order through the recovered kind 5 lifetime method
(`0x441600`). Native World plans and advances the movement. The recovered
executor (`0x441770`) visits the active task alongside each World step.

Save pauses playback and writes the active World route, fine position and
campaign interaction to a native `.mnw` file. Load resolves the same bound
terrain and validates the attempt, mover, selected destination and task
clock before showing the restored frame. The scene uses a fixed camera
and an installed Unicorn ANI display record at the authoritative fine
position. The viewer stays paused on the loaded tick. It ends playback
when the native World arrives and the kind 5 executor completes the
interaction.

## Verified scope

The open-window Save at tick 33 produced the same checkpoint bytes as
the headless campaign replay at World tick 31, route cursor 4 and fine
progress 123. The saving process closed before a fresh process opened the
viewer and used its Load dialog. The saved and restored frames had
identical pixels. The 42 rendered frames from tick 33 through tick 74
matched an uninterrupted run. The cell positions equal the retained
original trace for those ticks. Regus's order completed once at
`(23, 29, 6)` and the resumed session issued zero new Moves. Loading a
truncated file left the prior scene and Step control usable.

The scope is an already selected, one-shot coordinate event in a sealed
terrain crop. The viewer uses one fixed Unicorn display record. Whole-map
script selection, ANI timing parity, original save import and live PE32
handoff remain open.

[Reproduction and viewer controls](../../apps/scene-session/README.md#native-greenhenge-campaign-checkpoint)

[Installed Qt comparison](native-campaign-regus-viewer-20261212.json)
