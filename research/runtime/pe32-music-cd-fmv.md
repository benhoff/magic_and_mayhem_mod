# Static PE32 Recovery: Redbook CD Audio, `cfg/music.cfg` Scheduler & FMV `.AVI` Disc Verification (`Chaos.exe`)

- **Binary under inspection:** `working/game-nocd/Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`)
- **Config & media sources:** `working/game-nocd/CFG/music.cfg`, `working/game-nocd/FMV/{Intro0,Intro1,Medieval,Greek,Celtic}.avi`
- **Verification tool:** `tools/verify-pe32-music-cd-fmv.py` (`21` `.text` anchors + `.data` max-track global + FMV jump tables + installed `CFG/music.cfg` & `FMV/*.avi` byte-size verification)
- **Automated tests:** `tests/test-pe32-music-cd-fmv.py`
- **Scope & evidence status:** **Static PE32 disassembly and binary-anchored config/media verification only.** This document does **not** claim live Wine/Win32 MCI/DirectSound runtime observation (`live_equivalence`) or `live_replacement`.

---

## 1. `cfg/music.cfg` Track Loader & Iterator (`MusicTracks`, `0x0058f3c0..0x0058f6e8`, singleton `0x006f98dc`)

`GetMusicTracks()` (`0x00473900`) lazily allocates the 24-byte (`0x18`) `MusicTracks` singleton at `0x006f98dc` and a track array of **`g_maxTracksPlusOne = 14` (`0x0e`)** `int32` entries (`0x005f1a90`).

| Struct Offset | Field | Semantics |
| --- | --- | --- |
| `+0x00` | `int32_t* tracks` | Heap buffer holding up to `14` (`0x5f1a90`) parsed `[BATTLE_TRACKS]` entries |
| `+0x04` | `int32_t trackCount` | Number of parsed region battle tracks (`0..14`) |
| `+0x08` | `int32_t mainTrack` | `[GENERAL] mainTrack` (installed value `2`), clamped `[0, 13]` |
| `+0x0c` | `int32_t realmTrack` | `[GENERAL] realmTrack` (installed value `4`), clamped `[0, 13]` |
| `+0x10` | `int32_t battleEndTrack` | `[GENERAL] battleEndTrack` (installed value `13`), clamped `[0, 13]` |
| `+0x14` | `int32_t cursor` | Playback iteration index reset by `0x0058f6c0` and incremented by `0x0058f6d0` |

### 1.1 `LoadMusicCfg(const char* regionKey)` (`0x0058f3c0`)

1. Builds `<cwd>\cfg/music.cfg` (`0x005f1a94`) and reads `[GENERAL]` (`0x005e0158`) keys `mainTrack` (`0x005f1ad0`), `realmTrack` (`0x005f1ac4`), and `battleEndTrack` (`0x005f1ab4`) via `GetPrivateProfileStringA` (`0x005c507c`).
2. Parses each value with `atoi` (`0x0059c5a4`) and clamps to **`[0, g_maxTracksPlusOne - 1]` = `[0, 13]`** (`0x0058f4a3..0x0058f4c5`, repeated for `realmTrack` and `battleEndTrack`):
   - Negative or zero values map to `0` (`cmp %ebx, %eax; setle %dl; dec %edx; and %eax, %edx`).
   - Values `>= 13` clamp to `13` (`dec %ecx; cmp %ecx, %edx; jge`).
3. If `regionKey != nullptr`: reads `[BATTLE_TRACKS]` (`0x005f1aa4`) value for `regionKey` (returns `false` if missing), tokenizes on `","` (`0x005da820` via `strtok 0x0059c99c`), strips trailing `'='` (`0x3d` at `0x0058f659`) if present, and stores up to `14` entries (`0x0058f676..0x0058f6a5`) with non-positive tokens clamped to `0`:
   - Installed `CFG/music.cfg`:
     - `Celtic = 3,4,9,10`
     - `Greek = 5,6,9,10,11`
     - `Medieval = 7,8,9,10,11,12`
     - `Law = -1`, `Chaos = -1` (**binary quirk:** although the config comment says `-1 instead of list = randomise tracks on CD`, `0x0058f690..0x0058f69b` clamps `atoi("-1") == -1 <= 0` to `0`, storing `[0]` with `trackCount = 1`; `CDAudio::PlayRandom` only triggers full-disc enumeration via `MCI_STATUS_NUMBER_OF_TRACKS` when the staged playlist is empty, `count == 0`).
4. `MusicTracks::Reset()` (`0x0058f6c0`) sets `cursor = 0`; `MusicTracks::NextTrack()` (`0x0058f6d0`) returns `tracks[cursor++]` while `cursor < trackCount`, else `-1` (`0xffffffff`).

---

## 2. Game-State Music Dispatch Call Sites

| Game State / Screen | Call Sites | Track Source | Transition Rule |
| --- | --- | --- | --- |
| Main Menu / Frontend | `0x0046b24b`, `0x004a6be7..0x004a6c07`, `0x004a6eab..0x004a6ecb`, `0x004a7aeb..0x004a7b0b`, `0x004a7c2b..0x004a7c4b` | `mainTrack` (`+0x08`, `2`) | Compares `GetCurrentTrack()` (`0x00481e90`) vs `mainTrack`; if unchanged, keeps playing; otherwise `CDStop(1)` → `CDClearTracks()` → `CDAddTrack(mainTrack)` → `CDPlaySequential(1)` |
| Overworld / Realm Map & Grimoire | `0x0055229b..0x005522be`, `0x005777d5..0x0057789d` | `realmTrack` (`+0x0c`, `4`) | Same deduplication guard vs `GetCurrentTrack()`, then fade-out → clear → queue `realmTrack` → `CDPlaySequential(1)` |
| Battle Victory / Defeat Screen | `0x0047482b..0x0047484b` | `battleEndTrack` (`+0x10`, `13`) | Same deduplication guard vs `GetCurrentTrack()`, then fade-out → clear → queue `battleEndTrack` → `CDPlaySequential(1)` |
| In-Battle World Start | `0x0046a370..0x0046a453` | `[BATTLE_TRACKS]` for region | Compares `g_regionOverride` (`0x006dde58`) against `"Multiplayer"` (`0x005d9e58`): if `"Multiplayer"`, slices map path `world->0xfc61` before first `'\\'` (`0x5c`); else uses `g_regionOverride` directly. Calls `LoadMusicCfg(regionKey)`, `CDStop(1)`, `CDClearTracks()`, pushes every `NextTrack()` via `CDAddTrack()`, and starts shuffled looping playback via `CDPlayRandom(1)` (`0x00481a20`). |

---

## 3. Redbook CD Audio MCI & Mixer Engine (`CDAudio`, `0x00481490..0x00482296`, singleton `0x00657948`)

### 3.1 Device Init & Time Format (`0x00481490`, `0x00481770`)
- `CDAudio::Init(HWND)` (`0x00481490`) opens device type `"cdaudio"` (`0x005da798`) via `mciSendCommandA` (`0x005c52dc`) with `MCI_OPEN = 0x803` (`0x2102` default drive, or `0x2302` with explicit 2-char drive element at `this+0x388`), sets time format to **`MCI_FORMAT_TMSF = 10` (`0x0a`)** via `MCI_SET = 0x80d` (`0x402`), and enumerates Windows mixer devices (`mixerGetNumDevs` at `0x005c52f8`, per-mixer object stride **`0x46c`** = 1,132 bytes).
- `CDAudio::Close()` (`0x00481770`) fades out if active (`CDStop(1)`), tears down the mixer array, and sends `MCI_CLOSE = 0x804`.

### 3.2 Playlist Queue, Shuffle & Playback (`0x00481860..0x00482006`)
- **Staged playlist (`this+0x004`, count at `this+0x31c`) & active playlist (`this+0x190`, count at `this+0x320`, cursor at `this+0x324`):**
  - `CDAddTrack(track)` (`0x00481860`): capacity **`99` (`0x63`)** tracks; returns **`-2` (`0xfffffffe`)** when full.
  - `CDClearTracks()` (`0x00481890`): zeros the first 10 dwords (`rep stos` `ecx=10`) and resets `stagedCount = 0`.
  - `CDPlaySequential(bool loop)` (`0x004819b0`): returns **`-4` (`0xfffffffc`)** if `stagedCount == 0`; otherwise copies 99 dwords into `active`, sets `loop (0x334)`, and plays `active[0]` via `0x00481dc0`.
  - `CDPlayRandom(bool loop)` (`0x00481a20`):
    - If `stagedCount == 0`: queries `MCI_STATUS = 0x814` (`MCI_STATUS_NUMBER_OF_TRACKS = 3`), populates `[1..N]`, and performs **`100` (`0x64`) random pair swaps** (`0x00481afc`) using the global RNG `0x005fceb0` (`0x0054e200`, `& 0x7fffffff % count`).
    - If `stagedCount > 1`: shuffles staged tracks in-place via **`100` (`0x64`) random pair swaps** (`0x00481b8d`).
    - Copies staged playlist into active playlist and starts `active[0]`.
- **Single-track TMSF playback & last-track fallback (`0x00481dc0`):**
  - Sends `MCI_PLAY = 0x806` with flags **`0x0d` (`MCI_NOTIFY | MCI_FROM | MCI_TO`)**, `dwFrom = track & 0xff`, `dwTo = (track + 1) & 0xff`.
  - **Last-track fallback (`0x00481e24..0x00481e6f`):** if `MCI_PLAY` fails, queries `MCI_STATUS_NUMBER_OF_TRACKS = 3`; if `track == numTracks`, retries `MCI_PLAY` with flags **`0x05` (`MCI_NOTIFY | MCI_FROM`)** so the final disc track plays to end-of-disc!
- **Track completion & loop wrap (`0x00481f30`, `0x00482250`):**
  - `WM_MCINOTIFY` handler (`0x00482250`): dispatches `MCI_NOTIFY_SUCCESSFUL = 1` to `0x00481f30`, returns **`-8` (`0xfffffff8`)** on `MCI_NOTIFY_FAILURE = 8`, else `0`.
  - `OnNotifySuccess` (`0x00481f30`): advances `cursor` while `cursor < activeCount && cursor < 98 (0x62)` and `active[cursor + 1] > 0`. At end of list, wraps to `cursor = 0` if `loop != 0`, else returns **`-3` (`0xfffffffd`)**.
- **Pause/Resume (`0x00481930`):** Toggles `paused (0x330)` via `MCI_PAUSE = 0x809` and `MCI_RESUME = 0x855`.

### 3.3 16-Level Volume Scaling & 500 ms Fade-Out (`0x004818b0`, `0x00482010`, `0x00482190`)
- **Volume scale (`0..15` ↔ `0..65535`):**
  - `CDSetVolume(level)` (`0x00482190`):
    - If `level <= 0`: clamps to `0`, calls `CDStop(fadeOut = 0)`, sets `enabled (0x328) = 0`.
    - If `level > 15`: clamps to **`15` (`0x0f`)**; if `level > 0` and previously disabled, sets `enabled = 1`.
    - Scales 4-bit volume to exact 16-bit Windows mixer value via 3× `(x << 4) + x` (`0x004821e4..0x004821f3`):
      $$\text{mixer\_raw} = \text{level} \times \text{0x1111} = \text{level} \times 4369$$
      (`0 → 0`, `1 → 4369`, …, `15 → 65535`). Returns `-6` (`0xfffffffa`) on mixer error.
  - `CDGetVolume(int* outLevel)` (`0x004818b0`): converts 16-bit mixer volume back to `0..15` via fixed-point reciprocal `0x78007801` (`(raw * 0x78007801) >> 43`, exact `raw // 4369` for `0..65535`).
- **Fade-out stop (`CDStop(bool fadeOut)`, `0x00482010`):**
  - Queries `MCI_STATUS_MODE = 4`; returns early if mode is `MCI_MODE_OPEN` (`0x212`), `MCI_MODE_STOP` (`0x20d`), or `MCI_MODE_NOT_READY` (`0x20c`).
  - When `fadeOut != 0`: reads initial volume `V_init` (`0..15`, default `15`), then steps `v` down from `V_init - 1` to `0`, calling `CDSetVolume(v)` and busy-waiting on `clock()` (`0x0059d342`) for **`(1000 // V_init) // 2` ms** per step (`0x00482111..0x0048211c`, ~`500 ms` total fade), sends `MCI_STOP = 0x808`, and restores `CDSetVolume(V_init)`!

---

## 4. FMV `.AVI` Disc-Verification & No-CD Patch (`CDAudio::VerifyDisc`, `0x004822a0..0x004826ff`)

- Short-circuits immediately to `true` when `g_noCdBypass` (`0x006e2030`) is nonzero (`0x004822a0`).
- Selects one of 4 FMV files via jump table `0x00482690` (`0..3`) and looks up the expected `GetFileSize` byte count by `g_languageId` (`0x006e1ed4` in `0..5`) across 4 per-language jump tables:

| File Index | Path String VA | File Path | Language Jump Table | Expected Byte Sizes (`lang 0..5`) | Installed `FMV/*.avi` (`lang 0/1`) |
| ---: | --- | --- | --- | --- | ---: |
| `0` | `0x005da7d4` | `fmv\intro0.avi` | `0x004826a0` | `0x02411400, 0x02411400, 0x02412c00, 0x02412c00, 0x02411800, 0x0245f800` | `37,819,392` (`0x02411400`) |
| `1` | `0x005da7c4` | `fmv\intro1.avi` | `0x004826b8` | `0x01423a00, 0x014b1400, 0x014ab000, 0x014a9800, 0x014b2200, 0x0146e000` | `21,117,440` (`0x01423a00`) |
| `2` | `0x005da7b0` | `fmv\Medieval.avi` | `0x004826d0` | `0x00d88200, 0x00defa00, 0x00df9400, 0x00df9400, 0x00df0600, 0x00a9b800` | `14,189,056` (`0x00d88200`) |
| `3` | `0x005da7a0` | `fmv\Greek.avi` | `0x004826e8` | `0x00546e00, 0x00546e00, 0x00546e00, 0x00546e00, 0x00546e00, 0x0056e600` | `5,533,184` (`0x00546e00`) |

- **No-CD patch anchor (`0x004825f6..0x004825ff`):** `cmp %ebx, %eax` (`3b c3`) is followed by **`90 90` (`nop; nop`)** replacing the original `jne` so `movb $1, 0x13(%esp)` unconditionally marks verification successful in the No-CD executable.
