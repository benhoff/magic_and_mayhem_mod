# Audio Coverage Ledger

Record new PCM decoding, audio playback, sound effects, and music milestones
here (newest first).

## Data-driven native sound catalog & headless realm music controller, 2026-12-15

Added a pure-native data-driven sound catalog (`audio/sound_catalog.{hpp,cpp}`)
and headless realm/state music controller (`audio/realm_music_controller.{hpp,cpp}`)
in `audio/` with zero Qt widget, Wine, DirectSound, or MCI dependencies:

- **Native sound-table catalog & headless PCM player
  (`audio/sound_catalog.{hpp,cpp}`, `audio/CMakeLists.txt` target
  `mnm-audio-sound-catalog`):**
  - Parses installed `Sounds/Sounds.ini` (`[Tuning]`, `[Optimisation]`,
    `[Sounds]`, `[Randomised]` groups, literal-first then dequoted-leaf WAV
    resolution) and `CFG/Encrypted/spells.cfg` (`SpellBoxSound` for every
    `[SPELL_N]`) via `mnm-assets` and `mnm-persistence-loader`, preserving
    genuinely absent assets (ID `1016` `Stream`) as explicitly unplayable.
  - Maps all `23` creature species (`1..23`) plus friendly/enemy wizards across
    `7` semantic actions (`meleeAttack`, `rangedAttack`, `death`, `flinch`,
    `summonAck`, `idle`, `movement`), all `74` Stage S6 spells across all `11`
    spell families (summons, targeted buffs/debuffs, projectiles/AoE, lightning
    & trails, hazards, totems, teleport, sacrifice/Raise Dead, Bury terrain
    edits, Disenchant, cast-interrupt), and `26` UI/economy/world-object cues.
  - Adds pure-C++ `SoundCatalogPlayer` driving `mnm::audio::Device` with lazy
    PCM buffer caching, per-ID cooldowns, `MaxSimultaneousSounds` voice capping,
    mute/master attenuation, and `mixStereo(...)` output.
- **Headless realm/state music controller
  (`audio/realm_music_controller.{hpp,cpp}`, linked in `mnm-audio-music`):**
  - Parses installed `CFG/music.cfg` (`[GENERAL]` `mainTrack=2`, `realmTrack=4`,
    `battleEndTrack=13`; `[BATTLE_TRACKS]` `Celtic=3,4,9,10`,
    `Greek=5,6,9,10,11`, `Medieval=7,8,9,10,11,12`, `Law=-1`, `Chaos=-1`),
    failing closed on invalid/out-of-range track descriptors.
  - Implements deterministic shuffled battle playlists with wrap-around
    no-immediate-repeat, one-shot victory/defeat stings (`Track13.wav`) with
    completion callbacks, tick-stepped fade-out/fade-in volume ramps,
    pause/resume/mute, realm/section label parsing (`Celtic/Plains`, `CPsec01`,
    `GPsec01`, `MCsec00`, etc.), and a `makeMusicServiceTransport(MusicService&)`
    adapter driving real prepared CD audio (`MusicCatalog` / `MusicService`).
- **Headless verification (Clang 22.1.8, zero Wine/hardware audio):**
  - `audio-sound-catalog-test` (Release & ASan+UBSan): synthetic fixture +
    negative controls + real installed `working/game-nocd` (`413` entries,
    `412` playable, `69` randomized groups, `23/23` species × `7` actions,
    `74` Stage S6 spells across `11` families, `26` system cues, `54` cached
    real WAVs mixed to non-zero stereo PCM, mute silence, `MaxSimultaneousSounds`
    capping, ID `1016` `Stream` reported missing).
  - `audio-realm-music-controller-test` (Release & ASan+UBSan): `MusicConfig`
    negative controls + real installed `CFG/music.cfg` + deterministic Celtic/
    Greek/Medieval/Law/Chaos playlist rotation + fade transitions + victory/
    defeat stings + live `MusicService` integration against real prepared CD
    audio `working/assets/native-cd-audio-20261012` (`Track02..Track13`).
  - Release CTest: `72/73` headless `audio/` + `assets/` tests passed (`#28
    audio-sound-catalog`, `#29 audio-realm-music-controller`, `#7
    audio-native-music-service`, `#27 audio-catalog-preflight`, all `44` asset
    tests; only `#2 audio-voice-output-backend-recovery` failed inside the
    sandbox due to read-only PulseAudio/PipeWire socket access).
  - Scope boundary: native headless sound-table/music services only; `apps/qt-shell`
    adoption, live speaker audibility, original DirectSound/MCI caller parity,
    and `live_equivalence` / `live_replacement` remain unpromoted.

Earlier entries (2026-10 through 2026-12-13) live in
[archive-2026-10-to-12.md](archive-2026-10-to-12.md).
