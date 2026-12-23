# Static PE32 Audit: UI, Campaign, Preferences, Multiplayer & Screen Dispatch Tables (`nocd-40209ca7`)

Static PE32 disassembly and `.rdata` boundary verification closing all **11**
remaining UI, campaign, preferences, multiplayer-form, and screen-vtable
dispatch tables in `research/runtime/coverage/register.json` against No-CD
`Chaos.exe` (SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`),
verified by `tools/verify-pe32-ui-campaign-mp-tables.py` and
`tests/test-pe32-ui-campaign-mp-tables.py`.

> **Scope note:** Static PE32 branch/table/vtable-bound audit and register
> closeout only. Existing behavior comparison/integration statuses remain
> unchanged; no `live_equivalence` or `live_replacement` promotions are claimed.

---

## 1. Campaign & Preferences Button Callbacks

1. **`campaign.gameplay-mini-callback` (`0x004b23f0`, jump table `0x004b24dc[0..4]`):**
   - If `[0x68991c] != 0`, adds `+2` to the button index (skipping Load/Save in restricted/MP mode).
   - Guard `0x004b2422: cmp eax, 4; ja 0x4b2444; jmp [4*eax + 0x4b24dc]`.
   - `0` (`0x4b242e`): Load Game (`[0x6de548] = this+4; this+0x33 = 0x6de4e8; this+0x43 = 1`, `CP.save-load-menu-controls`, `UI.load_game`).
   - `1` (`0x4b2458`): Save Game (`this+0x33 = 0x6de7c8; this+0x43 = 1`, `CP.save-load-menu-controls`, `UI.save_game`).
   - `2` (`0x4b2461`): Preferences (`this+0x33 = 0x6a4948; this+0x43 = 1`, `CP.campaign-mini-preferences`, `UI.preferences`).
   - `3` (`0x4b246a`): Quit confirmation modal (`CP.campaign-mini-quit`).
   - `4` (`0x4b243d`): Cancel (`this+0x43 = 1`, `CP.campaign-mini-cancel`).
   - `default-out-of-range` (`> 4`, `0x4b2444`): return `0` no-op (`CP.campaign-mini-lifecycle`).
2. **`campaign.gameplay-mini-confirmation` (`0x004b24f0`):**
   - Always sets `this+0x43 = 1` and destroys modal `this+0x3b`, then branches on `test eax, eax; jne 0x4b25c1`:
     - `0` (Yes): `this+0x53 == 4` Realm mode-4 return (`CP.realm-mode4-mini-return`), else `[0x689920] == 5` campaign defeat exit (`CP.campaign-mini-quit`), else `[0x6dbc19] = 1`.
     - `1` / any nonzero (`jne 0x4b25c1`): plays UI click SFX `0x4a39a0(0x16)` and returns `0`.
3. **`campaign.quit-defeat-ok` (`0x004747a0`, 21 bytes):**
   - Ignores its stack argument completely: calls `0x557510`, sets `this+0x43 = 1`, returns `0` (`ret 4`) for both local index `21` and any other argument value.
4. **`campaign.preferences-buttons` (`0x004a9840`):**
   - `sub eax, 0; je 0x4a98ea` (`0` = OK apply), `dec eax; jne 0x4a9af3` (`1` = Cancel rollback), any other value (`!= 0 && != 1`) jumps to `0x4a9af3: xor eax, eax; pop esi; ret 4` pure no-op.

---

## 2. Multiplayer Form & Session Callbacks

5. **`multiplayer-join-form-actions` (`0x004af910`):**
   - `0` (`je 0x4af933`): OK validate non-empty text -> `0x557510` + `this+0x6f = 1`.
   - `1`: Cancel (`0x557510` + `this+0x43 = 1`).
   - `default` (`!= 0 && != 1`, `jne 0x4af992`): `pop edi; xor eax, eax; pop ebp; ret 4` pure no-op.
6. **`multiplayer-create-form-actions` (`0x004b1840`):**
   - `0` (`je 0x4b186b`): OK validate non-empty name + session -> submit.
   - `1`: Cancel (`0x557510` + `this+0x43 = 1`).
   - `default` (`!= 0 && != 1`, `jne 0x4b1913`): `pop edi; pop esi; pop ebp; xor eax, eax; pop ebx; ret 4` pure no-op.
7. **`multiplayer-session-actions` (`0x004b0a00`, 43 bytes):**
   - `0` (`je 0x4b0a21`): Join (`this+0x64 = 1`).
   - `1`: Cancel (`0x557510`, `this+0x37 = 0x6e0020`).
   - `default` (`!= 0 && != 1`, `jne 0x4b0a25`): `xor eax, eax; pop esi; ret 4` pure no-op.

---

## 3. Four `.rdata`-Bounded Screen/Menu Vtables (43 Slots Total)

Every vtable below is bounded immediately in `.rdata` by the next `.text`-referenced vtable (zero unmapped trailing slots):

| Dispatch Table | Start VA | Slots | Offsets | Next `.rdata` Vtable Boundary (`.text`-referenced) |
| --- | --- | ---: | --- | --- |
| `preferences.vtable` | `0x005c648c` | `12` | `+0..+44` | `0x005c64bc` (`0x4a8e8e`) |
| `minimal-screen-transition-vtable-5c6564` | `0x005c6564` | `12` | `+0..+44` | `0x005c6594` (`0x4ac799`) |
| `campaign.region-entry-prefix` | `0x005c667c` | `12` | `+0..+44` | `0x005c66ac` (`0x4b2cff`) |
| `campaign.realm-vtable-prefix` | `0x005c6a60` | `7` | `+0..+24` | `0x005c6a7c` (`0x4c15fc`) |

Notable verified slot details:
- `preferences.vtable`: `+8` (`0x4a8be0`) tail-calls `[ecx]+4` (`OnLeave`), `+12` (`0x4a8bd0`) guards `[ecx+8] == 0` -> `[ecx]+0` (`OnEnter`), `+16` (`0x5595d0`) shared tick, `+20` (`0x559390`) shared draw, `+44` (`0x475c40`) shared class11 cleanup.
- `minimal-screen-transition-vtable-5c6564`: `+0..+12` transition callbacks (`0x4b9b90..0x4b9bc0`), `+16/+20` shared tick/draw, `+24` (`0x4732d0`, 1-byte `ret`), `+28` (`0x4b96c0`), `+32/+36/+40` (`0x59b823` `_purecall`), `+44` (`0x475c40`).
- `campaign.region-entry-prefix`: `+40` (`0x4b3390`) and `+44` (`0x4b3880`, already linked in `CP.region-entry-actions`) complete the 12-slot vtable.
- `campaign.realm-vtable-prefix`: `+24` (`0x4732d0`, 1-byte `ret` base no-op) completes the 7-slot vtable.
