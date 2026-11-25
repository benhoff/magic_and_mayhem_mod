# Creature title preference

Preferences includes **Show creature titles**, a host-only checkbox that defaults
to On. OK accepts it; Cancel and Escape discard the draft. It uses the same
availability as OK, remains independent of radio/audio drafts and preserves its
draft across asset reloads. The checkbox occupies the free row below Border
Picture and above the action buttons, within the scaled 800x600 canvas.

The application loads/saves `presentation/v1/showCreatureTitles` in the existing
user-scoped `MagicAndMayhemMod/QtShell` INI settings. The widget emits a semantic
apply signal; it performs no persistence or game-address work. The application
updates the viewport on OK and reports a persistence failure through its status
message. Other INI keys are preserved. The original Preferences Settings struct,
controller's seven-value wire and original configuration writer are unchanged.

Off immediately removes any visible title and stops its hover timer. Re-enabling
starts a fresh one-second dwell. Original hover observation is unchanged; this
setting controls host presentation only. Normal player startup loads the saved
choice before presenting a game. Standalone menu previews remain local previews.

`tools/test-creature-title-setting.py` records synthetic widget Cancel/Escape/OK,
default On, persisted Off/On and unrelated-key preservation, controller/campaign
Preferences regressions, and normal/fractional-DPI viewport Off/On controls.
The existing hit-channel/original-game boundaries remain in
[the hover contract](creature-hover-title.md). This change introduces no engine
contract or fresh original-game/pixel-equivalence claim. Live play and physical
appearance remain pending.
