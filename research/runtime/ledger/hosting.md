# Hosting, PE32 & Launcher Coverage Ledger

Record new PE32 observation/hook, Wine/X11 adapter, menu/resident hosting,
input, and launcher milestones here (newest first).

## Native HUD V4 completeness, seamless widescreen dialogue & #6 cursor/overlay bypass, 2026-12-15

Upgraded `protocols/include/mnm/hud_actions_v1.h` to V4 (`4096` bytes) across
`runtime/rts-controls/hud_actions.h`, `runtime/rts-controls/bridge.c`,
`runtime/native-draw/cursor_owner.h`, `apps/gameplay-hud/`, and
`apps/qt-shell/` (`LiveGameplayHud`, `LiveHudAssets`, `HudActionsChannel`,
`NativeRenderWorker`, `ViewportPresentation`, `main.cpp`):

- **HUD completeness & assets:** Added multi-wizard rivals (up to 7), control
  group counts (`0..9`) + `SELECT_GROUP`/`SELECT_IDLE` actions, rich floating
  hover tooltips (`HoverTooltipWidget`), real installed creature/wizard
  portraits (`Sprites/spotIcons.spr` frames `0..23`,
  `Interface/CharacterScreen/800x600/WizardFace0..2.JPG`), live in-game
  alert/chat capture (`0x4d86e0`), native `#1` item-charge cooldown tick
  decrement (`0x6a2dd0 + 0x17ec`, calling `0x4d69e0`/`0x4d53d0` only on actual
  expiry ticks), and dark `WA_StyledBackground` styling.
- **Seamless widescreen Campaign dialogue:** Allowed `hud_actions_v1` `ready=1`
  with `MNM_HUD_STATE_FLAG_DIALOGUE_ACTIVE` during in-world Hermes speech
  (`0x6c4859 == 1 && 0x6c485a == 0`) while cleanly yielding and flushing Qt
  layout (`!liveHud_->isHidden()`) for blocking confirmation modals
  (`0x6c485a == 1` or Quit `0x6a5088`).
- **`#6` cursor/overlay & FBO bypass:** Added `MNM_HUD_HOST_FLAG_NATIVE_CURSOR_ACTIVE`
  and `RtsControlsNativeCursorActiveV1()` so `MnmDraw.dll` skips legacy 40×40
  software cursor blits (slots `4..7`, repainting on menu transition), bypassed
  legacy 800×600 tooltip (`0x4db7e0`) and alert (`0x4d84b0`) blits while
  preserving timers, and skipped unused 800×600 `renderedOverlay_` FBO copies
  in `NativeRenderWorker` on normal gameplay frames while preserving
  `overlayLogicalSize_` (`800×600`) for `InputForwarder`.
- **Live Apple M1 OpenGL verification (`1440×1000` private KWin + Xwayland,
  `Apple M1 (G13G B1)`):**
  - Paired Quick Battle A/B (identical 435 completed Worlds, 0 refusals, clean
    `normal_quit_retired=true`): PE32 `time_to_pacer_ms` dropped from median
    `25.33 ms` / p95 `37.86 ms` (`n=445`) to median `16.33 ms` / p95 `28.46 ms`
    (`n=441`, **-35.5% median / -24.8% p95**); time inside pacer
    (`advancing_update_pacer_wait_ms`) shifted from median `24.28 ms` / p95
    `36.05 ms` to median `33.41 ms` / p95 `45.51 ms`; host
    `producer_ms_per_world` `2.16 -> 0.58 ms`, `native_ms_per_world`
    `16.00 -> 12.65 ms`, `commands` wall `5,099 -> 2,295 ms` (-55.0%), wire
    bytes `17.76 MB -> 0.70 MB` (25.4× smaller); bypass counts `#1=431`,
    `#3=431`, `#5=431`, `#6=2,478`.
  - Campaign Forest of Pain smoke (`returncode=0`, `journey_success=true`,
    `normal_quit=true`, 0 refusals, 0 journal errors): 9 Hermes opening
    dialogue samples live in widescreen (`ready=1`, `host_flags=3`,
    `state_flags=1`, zero 800×600 snap-back), F12 skip cleanly cleared
    `state_flags=0` and resumed `world_tick` (`71 -> 73`), and full Escape ->
    Mini Menu -> Resume -> Quit `"No"` resume -> Quit `"Yes"` exit succeeded.
- **Remaining boundaries:** Pixel-level HUD chrome equivalence, multiplayer
  chat input, and remaining PE32 modal/banner fallbacks remain open; no
  `live_equivalence` or `live_replacement` status is promoted.

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).
