# Intentional Native Fixes for Historic Retail Bugs

This registry documents **intentional divergences** where the native port fixes
confirmed defects in the original 1998 retail `Chaos.exe` (v1.000 / v1.100).

> **Do not revert these fixes during PE32 parity sweeps.**
> When a differential test or oracle harness needs to reproduce the original
> `Chaos.exe` behavior bit-for-bit, pass the explicit `strictPe32... = true`
> opt-in flag listed below rather than restoring the bug as the native default.

## Summary Registry

| ID | Subsystem | `Chaos.exe` VA / Site | Original Retail Bug | Native Default (Fixed) | Oracle Parity Opt-In |
| --- | --- | --- | --- | --- | --- |
| `RBF-01` | Pestilence DOT & contagion | `0x00507d69`, `0x00507e85..0x00507ea4` | Deals `SPELL_65.Damage` even on the tick the creature cures itself; computes contagion using carrier `Intelligence` (`+0x14`) instead of neighbor `ImmuneSystem` (`+0x2c`). | Cure tick deals `0` damage; contagion uses each neighbor's `immuneSystem` (`game/simulation/pe32_creature_status_fsm.{hpp,cpp}`, `apps/native-encounter/combat_services_helpers.cpp`). | `StepPe32PestilenceTick(..., strictPe32PestilenceQuirks = true)` |
| `RBF-02` | Magic Resistance recovery (`MRDelay`) | `0x004e7ccd` | Loader clamps present `MRDelay` to `[0, 25]` (even though missing default is `30`), crushing retail `chaos.cfg` `MRDelay = 60` down to `25` (2.4× too fast). | Clamps `MRDelay` to `[0, 1000]`, honoring retail `MRDelay = 60` (`game/simulation/pe32_iso_drowning_speech.{hpp,cpp}`, `game/simulation/pe32_creature_status_fsm.{hpp,cpp}`, `apps/native-encounter/realm_battle_mps_terrain.cpp`). | `parsePe32RecoveryTimersConfigFromChaosCfg(..., strictPe32MrDelayClamp = true)` / `ClampPe32MrRecoveryDelay(..., true)` |
| `RBF-03` | AI wizard spell-draft `maxMana` | `0x00592385..0x0059239d` | Reads `*edi` *after* swap-popping the drafted spell out of the pool and compares against `initialMaxMana`, sizing `maxMana` from the swapped-in tail spell instead of the drafted spell. | Raises `outProfile.maxMana` monotonically against `spellManaCosts[picked]` for every drafted spell (`game/simulation/pe32_gameplay_rules.{hpp,cpp}`). | `pe32InitDefaultWizardProfile(..., strictPe32SwapPopBug = true)` |
| `RBF-04` | Missing sound `1024` (`Creature shatter`) | `0x00513ece` → `0x0056f0f1` | Calls `PlaySound3D(1024)` while `;1024='Creature shatter'` is commented out in `Sounds.ini`, falling back to `410` (`'Generic impact'`). | `SoundCatalog::resolveSoundIdWithPe32Fallback(1024)` aliases missing `1024` to `1023` (`'Creature explode'`) when playable (`audio/sound_catalog.{hpp,cpp}`). | `resolveSoundIdWithPe32Fallback(1024, seed, strictPe32Fallback = true)` |
| `RBF-05` | `music.cfg` `-1` wildcard (`Law=-1`, `Chaos=-1`) | `0x0058f690` | Clamps non-positive battle track tokens to `0`, turning `Law=-1` / `Chaos=-1` ("randomise tracks on CD") into invalid track `[0]`. | `Pe32MusicTracks::load()` expands `-1` wildcard regions to the sorted unique battle CD tracks (`3..12` in retail `music.cfg`) (`audio/pe32_music_cd_fmv.{hpp,cpp}`). | `Pe32MusicTracks::load(..., strictPe32WildcardClamp = true)` |
| `RBF-06` | Underwater palette pure-blue skip & `lightPower` | `0x005846cf`, `0x005844eb` | Pure-blue `(0, 0, B)` pixels skip `BlueFactor`; underwater shade LUT mistakenly uses surface `lightPower` instead of `uwLightPower`. | Applies `blueFactor` whenever `src.b > 0` and uses `cfg.uwLightPower` for underwater shading (`renderer/scenes/sprite_printfx.{hpp,cpp}`). | `pe32ApplyUnderwaterRgbTint(..., strictPe32Quirks = true)` / `buildPe32UnderwaterPaletteShadeTable(..., strictPe32Quirks = true)` / `applyPe32HillShadeToRgb565Image(..., strictPe32Quirks = true)` |
| `RBF-07` | Wall-summoning snap-through exploit | `0x004f5230` / summon placement | Aiming a summon onto a solid wall can snap the landing tile onto the far side of the wall inside locked rooms/crypts without a clear throw arc. | Explicit-aim summon snapping requires `hasClearBallisticThrowArc` from caster to the resolved landing cell when voxel terrain is loaded (`apps/native-encounter/wizards_summons.cpp`). | N/A (native gameplay guard; synthetic cell-less harnesses unaffected) |
| `RBF-08` | Pause-stacking duplicate spell burst | Player cast command loop | Queueing 10–15 casts of the same spell (e.g. Lightning) on a single paused tick fires all casts simultaneously on unpause and clips audio. | `WizardFrame::playerCast` refuses duplicate casts of the same spell on the same simulation tick (`apps/command-session/native_wizard_state.hpp`, `apps/native-encounter/wizards.cpp`). | N/A (distinct spells or subsequent ticks still allowed) |

## Previously Fixed Retail Bugs (Retained Here for Completeness)

- **Inverted `NOT_ALIVE_IN_BATTLE` script predicate (`0x005657ea`, `0x00566c70`):** Fixed by default in `game/simulation/pe32_evt_vm.{hpp,cpp}`; oracle parity available via `strictPe32NotAliveBug = true`.
- **3D trail clipping stale-memory read (`0x004e0758..0x004e075c`):** Deliberately omitted in native `SceneSession` (see [live-scene-world-v1.md](../research/formats/live-scene-world-v1.md)).
- **Static terrain lighting iterator/center bugs (`0x004ff7f9`, `0x004f1c60`):** Preserved only inside build-specific `reconstruction/rendering/terrain_lighting.cpp`; native `renderer/scenes/pe32_light_fow_mist.cpp` already implements clean deduplicated stamping.
- **Shipped config/script authoring typos:** Normalized cleanly by native loaders (`Sounds.ini` inline comments, `SptitePath`/`SpritPath`, `Temporay`, `InitalMana`, `AILIVE_IN_BATTLE`, `ALIVE_IN BATTLE`, `Hermes Wait`, `speechbox.cfg` `448,184m`, `ai.cfg` key typos).
