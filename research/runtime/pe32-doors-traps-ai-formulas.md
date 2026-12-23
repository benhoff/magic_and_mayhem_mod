# Static PE32 Formula Audit: Doors, Scenario Traps, and `ai.cfg` Empirical AI Dispatch (`Chaos.exe` `40209ca7`)

- **Target binary:** `working/game-nocd/Chaos.exe` (`2,076,755` bytes, SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`).
- **Verifier & tests:** [verify-pe32-doors-traps-ai-formulas.py](file:///home/hoff/swdev/magic_and_mayhem_mod/tools/verify-pe32-doors-traps-ai-formulas.py) and [test-pe32-doors-traps-ai-formulas.py](file:///home/hoff/swdev/magic_and_mayhem_mod/tests/test-pe32-doors-traps-ai-formulas.py).
- **Evidence boundary:** Static PE32 disassembly and installed-config cross-check only. Does **not** assert live PE32 runtime equivalence or promote `live_replacement`.

---

## 1. Doors & Gates (`CFG/doors.cfg`)

### 1.1 Loader (`0x00487570`) and `DoorDef` Layout (`0x10` bytes)
- Called from map load (`0x004EE667`) and level init (`0x004721D7`); freed by `0x004879F0` (`0x0046AD62`) and shutdown (`0x005579C4`).
- Reads `[HEADER] NumberOfDoors` clamped to `[0, 500]` (`0x1F4`), allocates `count * 16` bytes, and stores the pointer in global `g_doorTablePtr = 0x006E1F84`.
- For each `[DOOR_<i>]` (`0 <= i < count`), populates 4 `int32` fields:
  - `+0x00` `Height`: clamped `[0, 10]` (`0x0A`).
  - `+0x04` `OpenAnim`: clamped `[0, 9999]` (`0x270F`). **Key mismatch negative finding:** the loader queries `"OpenAnim"` (`0x005E00BC`), whereas shipped `CFG/doors.cfg` uses `"OpenAnims"` and `"CloseAnims"`. `"CloseAnims"` is never queried anywhere.
  - `+0x08` `SoundNum`: clamped `[0, 9999]` (`0x270F`).
  - `+0x0C` `ObjectNum`: `"NONE"` (`0x005E009C`) stores `-1` (`0xFFFFFFFF`); otherwise clamped `[0, 9999]`.
- **Post-load tile pass (`0x0048797D..0x004879E4`):** scans every map tile (`stride 0x0C` at `[0x006C54DC]`, count `[0x006C54A4]`). When `[terrainDef + 0xAC] != 0xFF` and `g_doorTablePtr[doorIdx].ObjectNum == -1`, sets tile flag bit `0x0080` (`or word ptr [tile + 0x0A], 0x80`), marking an unlocked proximity door. Locked doors carry bit `0x0100` from the map tile flags.

### 1.2 Runtime Door Opening (`0x004F35D0`) & Proximity Key Check (`0x0050F850`)
- **Negative finding (`OpenAnim` / `SoundNum` write-only):** `g_doorTablePtr` (`0x006E1F84`) has exactly **8** `.text` xrefs (`0x48769A`, `0x4876C3`, `0x4879CC`, `0x4879F1`, `0x487A04`, `0x4F3719`, `0x4F379E`, `0x5579C4`). Neither `+0x04` (`OpenAnim`) nor `+0x08` (`SoundNum`) is ever read at runtime; `0x004F3828` hardcodes sound ID `0x032D` (`813`).
- **`OpenDoor` (`0x004F35D0`):**
  1. Requires tile flag `(flags & 0x0080) || (flags & 0x0100)`.
  2. Walks downward (`z--`) while the tile beneath shares the same `doorIdx = [terrainDef + 0xAC]`.
  3. Computes vertical span multiplier from terrain dimensions `[+0x84], [+0x88], [+0x8C]`: `1` if `a == b`, `2` if `a == c`, else `4`.
  4. Loops `Height * mult` vertical slices: clears the tile (`0x004EB710(tile, 0)`), clears both door bits (`and word ptr [tile + 0x0A], 0xFE7F`), and notifies navigation (`0x00540140`).
  5. Recursively opens the 4 orthogonal wrapped neighbors `[(0,-1), (1,0), (0,1), (-1,0)]` (`0x005E4538`) and outputs sound `813` (`0x032D`).
- **Proximity key unlock (`0x0050F850..0x0050FA7B`):**
  - Checks 4 offsets around the actor (`0x005E5310` for 1x1: `(0,-1),(1,0),(0,1),(-1,0)`; `0x005E5330` for 2x2: `(0,-1),(2,0),(1,2),(-1,2)`).
  - For locked doors (`flags & 0x0100`), ignores `DoorDef.ObjectNum` and restricts unlocking to wizard archetypes (`species in {0x00, 0x18, 0x19, 0x1A}`) carrying an active inventory item (`[slot + 0x14] != 0`) with hardcoded `objectId == 0x33` (`51`, 1-use key) or `0x10` (`16`, 3-use key), unless cheat global `[0x006E1F0C] != 0`.

---

## 2. Scenario Traps (`EventType = 5`)

### 2.1 Parser (`0x0055AC15`, `0x0055F800..0x0055FF20`)
- `TRAP` sets `[event + 0x04] = 5`, initializes `TrapSpell` (`+0x30C`) to `-1`, and zeroes `+0x330..+0x340`:
  - `+0x2CC`: `TrapTargetCharacter` (string), `+0x2EC`: `TrapTargetLocation` (string), `+0x30C`: `TrapSpell` (int32), `+0x310`: `SourceLocation` (string).
  - `+0x330`: `TrapTarget` (`0=NONE`, `1=CHARACTER`, `2=LOCATION`, `6=CREATURE_TYPE` [`0x0055fc73`, shares triggering-actor handler `0x00569dfb` with `ACTIVE`], `7=ACTIVE`).
  - `+0x334`: `TerrainEvent` (`0=NONE`, `1=DESTRUCTION`, `2=COLLAPSE`, `3=CREATION`).
  - `+0x338`: `CreatedTerrain` (int32), `+0x33C`: `PoisonCharacter` (int32), `+0x340`: `Promotion` (`0=COMMON`, `1=LORD`, `2=KING`).

### 2.2 Runtime Executor (`0x00569C80..0x0056A897`)
1. **Spell Trap (`[event + 0x30C] != -1`):**
   - Resolves target via jump table `0x0056A898` (`1..7`), converts tiles to pixel center `(x*32+16, y*32+16, z*16)`, and dispatches:
     - **Spell `55` (`0x37`, Teleport, `0x0056A093`):** swaps source and target positions, unlocks Teleport notification if visible to player, and invokes spellcast `0x0057B710` with `caster = -1`, `power = 4`.
     - **Spell `60` (`0x3C`, Unsummon, `0x00569F97`):** calls `0x0051E820` directly on the target creature, plays sound `0x02D8` (`728`), and unlocks Unsummon notification if visible.
     - **All other spells (`0x00569EF8`):** dispatches `0x0057B710` from `SourceLocation` to target with `caster = -1`, `power = 4`.
2. **Terrain Event (`[event + 0x334] != 0` at `0x0056A32A`):**
   - `1` (`DESTRUCTION`, `0x0056A502`): if `(cell+0xa & 0x08) != 0`, unlinks animated tile via `0x004F2EB0(cell, 0)` (clearing `0x0008` and calling `0x004EB710`); clears tile (`0x004EB710(tile, 0)`), clears door bits `0xFE7F`, spawns destruction debris (`0x004EC8B0`), and updates navigation (`0x00540430`/`0x00540140`).
   - `2` (`COLLAPSE`, `0x0056A4E8`): enqueues non-empty tile into collapse manager `[0x006CBB78]` (`0x0046F3C0`).
   - `3` (`CREATION`, `0x0056A345`): if `(cell+0xa & 0x08) != 0`, unlinks animated tile via `0x004F2EB0(cell, 0)`; looks up orientation-specific tile variant (`0..3` via `0x0056A8B4` reading `[terrainDef + 0x84/0x90/0x8C/0x88]`), writes tile (`0x004EB710`), clears door bits `0xFE7F`, and updates navigation.
3. **Poison & Promotion (`0x0056A799..0x0056A85F`):**
   - If `PoisonCharacter != 0`: applies poison via `0x00522F30(target, poisonAmount, -1, 0)`.
   - If `Promotion != 0` and target is not a wizard (`species not in {0, 0x18, 0x19, 0x1A}`):
     - `1` (`LORD`): if `rank == 0`, calls `AddExperience(lordThreshold + 1)` (`0x00514E40`).
     - `2` (`KING`): promotes `0 -> 1` via `lordThreshold + 1` and `1 -> 2` via `kingThreshold + 1`.

---

## 3. Empirical AI Decision Engine (`CFG/Encrypted/ai.cfg`)

### 3.1 Loader (`0x00407F60..0x0040A090`) and Table Layout
- Called from `0x004E99BB` with `"cfg\\ai.cfg"` (`0x005E3FEC`). Reads section `[EMPIRICAL_DECISION_DATA]` (`0x005D9040`) with `sscanf(buf, "%f ,%f", &center[slot], &spread[slot])` for **130** contiguous slots (`1..130`):
  - `1..58`: `OG_*` (`58` Own-Group metrics)
  - `59..112`: `EG_*` (`54` Enemy-Group metrics)
  - `113..124`: `WA_*` (`12` Wizard-Army metrics)
  - `125..130`: `SC_*` (`6` Spell-Cast metrics: `SC_MANA_REMAINING`, `SC_MANA_DELAY`, `SC_SPELL_COST`, `SC_RANGE_USED`, `SC_DHEALTH`, `SC_CHANCE`)
- Stored in zero-initialized BSS arrays `g_aiCenter[slot]` at `0x005F8260 + 4*slot` and `g_aiSpread[slot]` at `0x005F87F0 + 4*slot`.
- **Shipped `ai.cfg` findings:** `58` of `130` keys carry `(center, spread)` pairs and `72` are blank (`key =`). Six blank keys also have spelling/colon mismatches (`OG_INVISIBILTY`/`EG_INVISIBILTY`, `*_POTENTIAL_MANA:`, `*_WIZARD_IN_GROUP:`).
- **Runtime reachability:** `AiComputeFactors` (`0x0040B420`) dispatches all `124` slots `1..124` via outer jump table `0x0040DFE4` (6 groups); all 6 `SC_*` slots (`125..130`) are passed directly to `AiCombineFactor` (`0x0040EA00`).

### 3.2 Normalization & Weighted Hyperbolic Utility Fusion (`0x0040EA00`)
Given `(signed_slot, int value, float weight, float* total_weight, float* acc)`:
1. `slot = abs(signed_slot)`, `c = (int)g_aiCenter[slot]`, `s = (int)g_aiSpread[slot]`.
2. Rational hyperbolic normalization into `(-1, 1)`:
   $$x = \operatorname{sign}(\text{signed\_slot}) \cdot \frac{\text{value} - c}{s + |\text{value} - c|}$$
3. Let $W = \text{*total\_weight}$, $w = \text{weight}$, $p_1 = W / (W + w)$, $p_2 = w / (W + w)$:
   $$a' = \frac{(1 + A)^{p_1} - (1 - A)^{p_1}}{(1 + A)^{p_1} + (1 - A)^{p_1}}, \qquad x' = \frac{(1 + x)^{p_2} - (1 - x)^{p_2}}{(1 + x)^{p_2} + (1 - x)^{p_2}}$$
   (with $a' = 0$ when $W = 0$).
4. Relativistic / hyperbolic velocity addition (`0x0040EB24`):
   $$A_{\text{new}} = \begin{cases} \dfrac{a' + x'}{1 + a' x'} & \text{if } 1 + a' x' > 0 \\ 0 & \text{otherwise} \end{cases}, \qquad W_{\text{new}} = W + w$$
   Mathematically equivalent to $\tanh\bigl(p_1 \operatorname{atanh}(A) + p_2 \operatorname{atanh}(x)\bigr)$, i.e. weighted geometric mean of odds ratios $\frac{1+A}{1-A} = \prod_i \bigl(\frac{1+x_i}{1-x_i}\bigr)^{w_i / \sum w}$.
- `AiCombineBatch` (`0x0040EBA0`, 116 callers) loops over a variadic list of `(signed_slot, weight)` pairs, fetching each metric from `0x0040B420` and folding it through `0x0040EA00`.

### 3.3 Spell-Cast Scoring (`0x0040EC70`) and Personality Bias (`0x0040EDB0`)
- `AiScoreSpellCast` (`0x0040EC70`, 47 callers):
  1. If `range > 200` (`0xC8`), writes `-1.0f` and returns immediately.
  2. Folds 3 `SC_*` factors into `(total_weight, score)` via `0x0040EA00`:
     - `+125` (`SC_MANA_REMAINING`): `value = mana_fp8 >> 8`, `weight = W * 0.1f`.
     - `-126` (`-SC_MANA_DELAY`): `value = range`, `weight = W`.
     - `-127` (`-SC_SPELL_COST`): `value = spellManaCost * castCount`, `weight = W * (1/6)`.
  3. Applies Möbius / Bayes prior scaling (`0x0040ED0E`) using spell table prior `p = [spellEntry + 0x6B13E5]`:
     $$s \leftarrow \frac{(p + 1)s + (p - 1)}{(p - 1)s + (p + 1)}$$
  4. Adds uniform RNG jitter `(((rand() & 0x7FFFFFFF) % 100) - 50) * 0.001f` (`[-0.050, +0.049]`) and clamps `s` to `[-1.0, +1.0]`.
- `AiApplyWizardPersonalityBias` (`0x0040EDB0`): switches on action IDs `6..14` (`[wizard + 0x936..0x956]`); when `pref != 100`, rescales `s = (s + 1.0) * pref * 0.01 - 1.0`.

### 3.4 Creature/Species Profile Scorer (`0x0040F1B0`) & Strength Helpers
- `AiScoreCreatureProfile` (`0x0040F1B0..0x0040F78E`, called by Kind 15 Summon `0x004422A0`, Kind 26 Raise Dead `0x004496E4`/`0x00449B9F`, Kind 27 Subversion `0x0044B5E6`, and Kind 57 Illusion `0x00461F6D`):
  - **Kind-15 base score (`0x0044220F..0x00442269`):** folds `(-1, 4.0)`, `(-4, 2.0)`, `(-5, 2.0)`, `(+59, 4.0)`, `(+62, 2.0)`, `(+63, 2.0)` over `(friendlyGroup, enemyGroup)`.
  - **Role 1 (`utilityScore`, init `w=0, acc=0`):** folds `(-78, 3.0)`, `(-59, 2.0)`, `(-1, 3.0)` on `(friendlyGroup, enemyGroup)`, `(-55, casterDanger, 2.0)`, then on candidate singleton `(+3, 2.0)`, `(+18, 1.0)`, `(+5, 1.0)`, `(+4, 0.5)`, `(+2, 0.5)`.
  - **Role 2 (`meleeScore`, init `w=8.0, acc=baseScore`):** folds `(-55, casterDanger, 2.0)`, then `(+6, 3.0)`, `(+7, 3.0)`, `(-64, 3.0)`, `(-65, 3.0)` against `threatGroup` (`0x0040FC40` attackers targeting `friendlyGroup`), then `(+3, effectiveSpeed, 3.0)`.
  - **Role 3 (`tankScore`):** `-1.0f` when `candidate.species == 8` (Hell Hound); otherwise init `w=8.0, acc=baseScore`, folds `(+55, casterDanger, 2.0)`, `(+6, 3.0)`, `(+7, 3.0)`, `(-64, 3.0)`, `(-65, 3.0)` against `threatGroup`, then `(+2, candidate.health, 2.0)`.
  - **Role combine & 13 observed hostile-wizard spell counters (`0x0040F400..0x0040F78E`):** sets `acc = max(utility, melee, tank)` with `w = 50.0f`, then for each active hostile wizard owner `0..7` checks `spells[sp]+0x17D` (`observed[casterOwner][enemyOwner]`):
    - `SPELL_33` Gooey Blob -> `+18 (w=1.0)`, `SPELL_35` Tangle Vine -> `+18 (w=1.0)`,
    - `SPELL_38` Bury -> if `candidate.isUndead`: `-16 (w=2.0)`, `+8 (w=1.0)`,
    - `SPELL_44` Earthbind -> `-18 (w=1.0)`, `SPELL_46` Gorgon Stare -> `+8 (w=1.0)`,
    - `SPELL_54` Subversion -> `+8 (w=4.0)`, `SPELL_81` Judgement -> `+8 (w=4.0)`,
    - `SPELL_50` Lure -> `+13 (w=1.0)`, `SPELL_76` Terror -> `+27 (w=1.0)`,
    - `SPELL_77` Magic Mist -> `+13 (w=1.0)`, `SPELL_91` Totem of Fear -> `+27 (w=1.0)`,
    - `SPELL_92` Lorelei -> `+13 (w=1.0)`, `SPELL_65` Pestilence -> `+16 (w=1.0)`.
- **Leaf stat helpers:**
  - `GetEffectiveSpeed` (`0x00520620`): `baseSpeed` (`CreatureDef+0x589`), `*2` if `+0x778 > 0`, `/2` if `+0x77C > 0`.
  - `SpecificHthVs` (`0x00524CE0` / `0x0040E2D0`): `HTH_Matrix[self][target]` (`/3` when living attacks undead), `+ giantPct*base/100`, `*2` if bloodlust, `+ lord/king %`, `+ excaliburBonus`, then `*(100 - ironSkinPct)/100` if target has Iron Skin.
  - `SpecificLrcVs` (`0x00524D80` / `0x0040E460`): returns `10` for species `8` (Hell Hound) and `20` (Champion of Law), else `LRC_Matrix[self][target]` (`/3` when living attacks undead), `+ lord/king %`, `+ scythianBowBonus`, then Iron Skin reduction.
  - `ComputeGeneralStrength` (`0x005244F0`): `generalHth = (sum_{sp=0..27} HthVs(sp) / 28) * health`; `generalLrc = (sum_{sp=0..27} LrcVs(sp) / 28) * health` (halved for `OG_GENERAL_*` when `stunnedOrBlocked`).

### 3.5 Task Kind 7 Cautious Attack (`0x004330C0` / `0x00433CD0`, vtable `0x005C599C`)
- **Preparation (`0x004330C0..0x00433C99`):** feeds the 67-feature `hostileTaskFeatureIds` prefix + 5 tail features (`isqrt(spread)`, `maxTravel`, `avgDestDanger`, `avgStartRisk`, `hasAlliedReinforcement`, lifetime `travelMax + 100.0f`) into `Brain.dat` model `7`, applying `.wzd` `CautiousAttack` via `0x0040EDB0`.
- **Execution (`0x00433CD0..0x0043435F`):**
  1. Aborts and stops all members if any member exceeds danger (`0x0052A430`), or aborts if the owner's wizard is in danger (`0x0052A3A0`).
  2. Computes formation cohesion and standoff envelopes from member distances to target center:
     - `cohesionMidSq`: if `isqrt(maxNonWizSq) - isqrt(minAllSq) > N + 1`, `((isqrt(maxNonWizSq) + isqrt(minAllSq)) / 2)^2`, else `0`.
     - `wizardStandOffSq`: if `maxNonWizSq > 0`, `(isqrt(maxNonWizSq) + 3)^2`, else `0`.
     - `meleeHoldSq`: if `isqrt(maxMeleeSq) - isqrt(minMeleeSq) > N + 1`, `((isqrt(maxMeleeSq) + isqrt(minMeleeSq)) / 2)^2`, else `0`.
  3. Completes (`return false`) when `minAllSq <= 9` and target group is empty.
  4. Allocates targets across squad members using `assignedThreat[slot]` (`0x005FB940`):
     `priority = ((threatVal - assignedThreat) * 1000) / (hp * hp)`, halved when living attacks undead, `*4` for enemy wizards (`*8` when attacker has ranged attack), `*4` when enemy targets our wizard, `*2` when enemy targets our ranged unit; holds front melee behind `meleeHoldSq` and wizard behind `wizardStandOffSq`.

### 3.6 Brain1 Tactical Spell-Aiming Helpers (`0x00414180`, `0x00413940`, `0x00412630`)
- **Chokepoint corridor scanner (`0x00414180`, called by `0x00443FD0` Gooey Blob `33` & `0x0044EC8C` Tangle Vine `35`):** walks consecutive approach path steps (stopping within `minDist` of anchor), sweeps both perpendicular rays `(-dy, +dx)` and `(+dy, -dx)` across `dz in {+1, 0, -1}` traversability checks, and returns the narrowest walkable corridor cell.
- **Hierarchical unit clusterer (`0x00413940`, called by `0x0045E677` Guardian `70`, `0x0045F1C2` Totem of Life `69`, `0x0045FEA7` Totem of Fear `91` / Lorelei `92`):** greedily merges the closest same-`canFly` pair minimizing `metric = distSq(A, B) + (A.spread + B.spread) / 2` while `metric <= 100` (`0x64`), updating centroid `(A + B) / 2` and `spread = metric`.
- **Sloth forward-cone target collector (`0x00412630`, called by `0x0045B069` Sloth `68`):** computes 8-way compass direction via `0x004EACC0` (`atan2(dx, -dy)`), shifts cone apex 1 tile back along `0x005D85D0[dir]`, filters un-slowed units within `radius`, and tests the exact ±60° 3D forward cone along `0x005D8610[dir]`: `dot >= 0` and `4 * dot^2 >= (fx^2 + fy^2 + fz^2) * (Dx^2 + Dy^2)` (`fx, fy << 5`, `fz << 4`).

### 3.7 Full Spellbook `0x0040B420` / `0x0040EBA0` / `0x0040EC70` Evaluators (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`)
- **Group metric evaluator (`0x0040B420`) & batch combiner (`0x0040EBA0`):** `pe32AiEvalGroupMetric` and `pe32AiCombineGroupFactors` implement the exact 31 `OG_*` / `EG_*` / `WA_*` slots consumed across all 19 `owner_campaign_*.cpp` brain1 spell evaluators, including Place-of-Power mana-gain (`12` / `70` / `120`: `onPowerPoint ? (1000 * ManaRecovery / ManaRecoveryDelay) : 0` = `33` per unit at `0x0040B7B6`), illusion percentage (`57` at `0x0040C6C6`), non-illusion wizard counts (`20` / `78` at `0x0040B8B2`), and raw wizard HP (`123` at `0x0040DC90`).
- **Complete spell-family evaluators wired into `apps/native-encounter/strategic_ai.cpp` (`selectFullWizardTacticalPlan`):**
  - **Healing, protection & movement buffs:** Cure (`41`), Iron Skin (`74`), Invisibility (`85`), Blood Lust (`42`), Scythian Bow (`78`), Ornithopter (`84`), Excalibur (`83`), Haste (`82` self-move + group), Teleport (`55` with `distance_metric(2*dx, 2*dy, dz)` and departure/destination danger).
  - **Control & debuffs:** Gorgon Stare (`46`), Subversion (`54` combining `0x0040F1B0` profile + MR chance + status bonuses), Earthbind (`44` airborne drop damage), Levitate (`80`), Lure (`50`).
  - **Bolts & lightning:** Fireball (`71`), Chain Lightning (`87` multi-hop net damage forecast), Lightning (`72`, instant `1.0` on affordable wizard kill), Magic Sphere (`73`).
  - **Fire, bombardment, AoE, terrain, hazards & totems:** Fire (`58`), Super Fireball (`62` / `89`), Meteor Shower (`34`), Storm Lightning (`88`), Pestilence (`65`), Judgement (`81`), Bury (`38`), Disenchant (`43`), Terror (`76`), Magic Mist (`77`), Sloth (`68` + `0x00412630` cone), Tornado (`75`), Gooey Blob (`33` + `0x00414180` chokepoint), Tangle Vine (`35`), Totem of Life (`69` + `0x00413940` clustering), Guardian (`70`), Totem of Fear (`91`), Lorelei (`92`).
  - **Sacrifice & illusion:** Lucifer's Farewell (`79` exact net blast forecast rejecting `net <= 0`), Unsummon (`60` low-mana deficit gate), and Illusion (`86` `0x0040F1B0` + `-57` / `-71` group fold). All spells compete on the unified PE32 `[-1.0, +1.0]` scale with `0x0040EC70` (`SC_MANA_REMAINING`, `-SC_MANA_DELAY`, `-SC_SPELL_COST`, `AI_Adjustment`) and `0x0040EE3C` WZD personality bias.

### 3.8 Brain1 Bounded Dijkstra Stand-Search (`0x0042ED60`) & Order Snapshot/Restore
- **Bounded Dijkstra stand finder (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}` `pe32AiFindSpellCastStand`):**
  - Zero-allocation fast path: tests `canCastFrom(start)` first (`expanded = 1`, `travelCost = 0`, `travelTicks = 0`) so ready in-range/clear-LOS casts incur zero search overhead.
  - Otherwise expands 8-way walkable cells (orthogonal cost `10`, diagonal cost `14`, `dz in {0, +1, -1}` via `NativeCreatureGeometry`) using a deterministic min-heap keyed by `(cost, seq)`, bounded by `maxRadiusTiles` (`5` tiles) and per-spell expansion grants (`25`/`50`/`100`, capped by a per-call budget of `160`).
  - Converts minimum path cost to `travelTicks = max(1, (travelCost * 461) / max(1, motionSpeed))` (matching `Chaos.exe` `4608 / motionSpeed` ticks per ortho tile), which feeds `-SC_MANA_DELAY` (`-126`) in `0x0040EC70` so walking to a stand is penalized naturally against immediate in-place casts.
  - Range admission uses exact 2× octagonal `creatureDistance(cell, aim, dims) <= range * 2` (matching `WizardFrame::inRange`). For LOS projectile spells (`71` Fireball, `73` Magic Sphere, `89` Super Fireball), candidate stands probe `hasClearProjectileShotFrom(...)` using the exact compass-8 muzzle offset (`pe32AiCompassDirection8` + `muzzleOffsets` / `admission.muzzle[73]`).
- **Move-to-stand execution & `snapshotOrder`/`restoreOrder` (`apps/native-encounter/{wizards.cpp,wizards_ai.cpp}`, `apps/command-session/native_providers.cpp`, `reconstruction/creature-ai/transfer_commands_owned.cpp`):**
  - When `p.stand != wizard.ai.position`, `WizardFrame::select` extends the PE32 task lifetime (`max(life, max(1, p.summonWait) + 40)`), issues `commands.move(wizard, p.stand)`, and snapshots any active move (`behavior == 2`) or attack (`behavior == 3`) order onto `c.execution[v.actor].orders` using the exact non-cycling two-leg queue `[standLeg, resume]` (`orderCursor = standLeg.serial`, `queuedCount = 2`, `queuedFlag = 0` — already persisted in `CMD1`, zero wire-format changes).
  - On arrival at `p.stand`, `NativeContext::idle` holds the queued order via `OwnedCreatureCommands::idle`'s `s.queue` guard while `v.active && !v.active->issued` or `v.pendingCast` is active so the wizard stops cleanly on `p.stand` without walking off or interrupting `castWindup > 0`. `WizardFrame::runPostCreatureSpells()` triggers `execute(v)` on the arrival tick (re-verifying `clearShot` for `71`/`73`/`89`), and `execute` / `advancePendingWizardCasts` / `retire` pop `[standLeg, resume]` and restore the prior order immediately on cast commit or early abort.

### 3.9 Live Spell Observation, Mana-Wait Lookahead, Kind 59 Mana Reserve & Kind 58 Scripted AI Cast
- **Live spell observation (`apps/native-encounter/wizards_casting.cpp`):** alongside `admitCast` (`0x0057b710`, which marks `admission.spells[sp].observed[owner][casterOwner] = 1` when the caster is directly visible), `WizardFrame::castSpellImmediate` also marks `observed[owner][casterOwner] = 1` when an affected target is owned by or visible to `owner`, or any living unit of `owner` is within 8 tiles of `aim`, ensuring all 13 `0x0040f1b0` spell-counter adjustments and `Brain.dat` enemy-spell features react to fog-of-war casts too (already persisted in `CMD1`).
- **Mana-wait lookahead & Kind 59 Mana Reserve (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}` `pe32AiScoreManaReserve`, `apps/native-encounter/strategic_ai.cpp`):**
  - `selectFullWizardTacticalPlan` admits spells within `0 <= wait <= 45` ticks of mana regeneration, feeding `max(manaWait, stand.travelTicks)` into `0x0040ec70` `-SC_MANA_DELAY` (`-126`) and task lifetime.
  - Exact `owner_campaign_mana.cpp` (`0x0044b6d0`) Kind 59 Mana Reserve competes as a conservation floor against non-emergency spell candidates: `((deficit + activeProducers * producerRate * 5 * 3) * 0.005) - 0.1`, subtracting `0.7` when pressured (or `0.2` when `reservePct > (summonCount * 40) / summonLimit + 10`) and `{0.1, 0.1, 0.1, 0.2}` as regional danger ratio exceeds `{0.5, 1.0, 2.0, 4.0}`.
- **Kind 58 Scripted AI Wizard `SpellToCast` (`game/simulation/scenario_runner.{hpp,cpp}`, `apps/native-encounter/campaign_mission_actions.cpp`):**
  - Forwards `ManaBoost` onto `ScenarioCommandAction::manaBoost` (`fundCast`), fixes `TargetCharacter`/`SpellTarget` resolution for both player and AI wizards, and installs scripted casts for AI wizards (`owner != 0`, e.g. `MedievalScript8.CFG` `[EVENT_42]` Lucan `SpellToCast = 41`) onto `ctrl.active` with `fundCast` mana funding, `0x0042ed60` stand-move, and exact task serial conservation.

### 3.10 Section B EffectRadius Circle Table, 27-Offset Totem Finder & 7 Observation-Group Collectors (`0x00484150`, `0x00412FC0`, `0x00410500`..`0x00412CC0`)
- **`EffectRadius` midpoint-circle span table (`0x00484150` + `0x004840C0`, `game/simulation/pe32_spell_handlers.{hpp,cpp}` `pe32BuildEffectCircleSpanTable` / `pe32EffectCircleGetNthCell` / `pe32SampleEffectCircleOffset`):**
  - Integer midpoint-circle algorithm (`x=0, y=r, d=0, dX=1, dY=2*r-1`, `minY = -r - 1`, `2*r + 2` rows) building symmetric `[minX, maxX]` row spans and `totalSpanSum` (`+0x4`), sampled by Storm Lightning (`0x0048DEC7`) and Meteor Shower (`0x0048E0ED`) in `apps/native-encounter/spell_catalog.cpp`.
- **27-offset 3D totem/hazard cell finder (`0x00412FC0`, `game/simulation/pe32_spell_ai_scoring.{hpp,cpp}` `pe32AiFindTotemHazardCell`):**
  - Steps target 1 tile toward caster with toroidal shortest-path sign, chooses spell headroom via `0x004132B0`/`0x004132BC` (`H=7` for `65` Pestilence, `70` Guardian, `92` Lorelei; `H=6` for `69` Totem of Life, `91` Totem of Fear), probes `i=0..26` using `0x005E1780`, validates `(TTD+0xb0 & 8) != 0`, steps up +1 layer if standing on a non-air `classification_94 == 0x10` solid block, rejects floating air-over-air, requires empty creature/item slots (`0xffff`) and `H` clear air layers above, and returns `baseCell` + `topZ = baseZ + H - 1`. Wired into all 5 callers (`65`, `69`, `70`, `91`, `92`) in `apps/native-encounter/strategic_ai.cpp`.
- **7 tactical AI observation-group collectors (`0x00419920` + `0x00410500`/`0x00411E70`, `0x00410860`/`0x004121C0`, `0x00410BC0`, `0x00411790`/`0x00412CC0`, `game/simulation/pe32_spell_ai_scoring.{hpp,cpp}` `pe32AiWithinTileDistance3D` / `pe32AiMatchesObsGroupFilter`):**
  - Unified parameterized collector enforcing toroidal 3D squared distance (`(((dx<<5)^2 + (dy<<5)^2 + (dz<<4)^2) >> 10) <= r^2`), per-spell Z elevation (`baseZ` for Lure/Magic Mist, `z + height/2` for Terror, `z + height - 1` for Guardian/Totem of Life), wizard/incapacitated/behavior-6 exclusions, and `0x004E14A0` 3D voxel LOS (`pe32TraceLineOfSightQuarterSub`) where required (`Lure`, `Magic Mist`, `Guardian`, `Totem of Life`; no LOS for `Terror`). Wired into `apps/native-encounter/strategic_ai.cpp`.
  - Audited CRT infrastructure `0x004C02A0` (`OwnerBrain::OwnerBrain` static ctor) and `0x00406290` (`atexit` Task-54 prototype dtor) require no pure-native implementation.

### 3.11 Kind 16 Spying Eye (`0x00442860`), Kind 54 Group Haste, and Kind 5 Scripted Interactions (`0x004408E0..0x00442040`)
- **Kind 16 Spying Eye (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`, `apps/native-encounter/{strategic_ai.cpp,wizards_ai.cpp}`):**
  - Excludes species `22` from Kind 15 combat summoning (`Chaos.exe 0x004420d0`: species `1..21` and `23`).
  - `pe32AiSpyingEyeAdmits` enforces exact `owner_campaign_scout_raise.cpp:114-131` capacity (`limit > used + 4`), count (`existingEyes <= 4`, `otherOwned >= 3`), and 3:1 ratio (`otherOwned / existingEyes >= 3`) gates.
  - `pe32AiScoreSpyingEye` scores up to 30 candidate columns within cast range (preferring elevated perches above solid columns via `upperEyeAim`, counting unobstructed sight samples `+0.05` each, ground restricted penalties `-0.08`, height term `(20 - aimZ) * 0.02`, and `{+1:1.5, -59:1.0}` + `0x0040EC70`), and `WizardFrame::execute` preserves `p.aim` when casting spell `22` with `wait + 30` lifetime.
- **Kind 54 Group Haste (`game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`, `apps/native-encounter/{strategic_ai.cpp,wizards_ai.cpp}`):**
  - `pe32AiScoreGroupHaste` implements exact `owner_campaign_group_haste.cpp:25-60` squad travel measurement `(totalTravelMetric - maxRange) / (unhurriedCount * 4) > 0`, progressive `alreadyHurried / (alreadyHurried + unhurriedCount) - 0.5` seed, `+128` (`SC_RANGE_USED`, w=4), group factor fold `{2:2.5, 4:2, 5:2, 8:1, 13:1, 61:2}`, and `castCount`-scaled `SC_SPELL_COST`. `WizardFrame::select` paces chained moving-squad Haste casts at the exact 10-tick Kind 54 cooldown.
- **Kind 5 Scripted Artefact Interactions (`apps/native-encounter/campaign_mission*.{hpp,cpp}`):**
  - Implements multi-tick travel-then-interact `MissionPendingInteraction` tasks (`GiveArtefact`, `DropArtefact`, `DestinationType = ARTEFACT` pickup) with 20-tick periodic target refresh (`owner_campaign_interaction.cpp:287`), `< 10` octagonal actor arrival proximity, `TargetCharacter` non-attack guard for `GiveArtefact` (`CelticScript6 EVENT_24`), NPC pickup isolation from player `gainedItems_`, and backward-compatible `MNMMIS01 v3` cold-checkpoint persistence.

### 3.12 Group 4 — Strategic & Tactical Spell AI (17 Active PE32 Functions)
All 17 active functions (plus helper predicates `0x00522610`, `0x00448F70`, `0x0052A3A0`) are verified by exact byte anchors in [verify-pe32-doors-traps-ai-formulas.py](file:///home/hoff/swdev/magic_and_mayhem_mod/tools/verify-pe32-doors-traps-ai-formulas.py), implemented purely natively in `game/simulation/pe32_spell_ai_scoring.{hpp,cpp}`, and wired into `apps/native-encounter/strategic_ai*.cpp`:
- **Raise Dead Graveyard Tile Cache (`0x00448E60` + `0x00448F70`):** `pe32AiBuildGraveyardCache` scans `y=0..dimY-1, x=0..dimX-1, z=0..dimZ-1` recording the first graveyard tile (`tileId != 0 && (flags_b0 & 0x04) != 0`) per `(x,y)` column up to capacity `100` (`0x64`). `pe32AiHasGraveyardInRange` tests cached tiles within octile distance `<= 2 * range` and live-rechecks `(flags_b0 & 0x04)` before admitting Raise Dead (`52`).
- **10 Specialized AI Observation Collectors (`0x0040F9E0..0x00412500` + `0x00522610` open-sky):**
  - `0x0040F9E0`: global visible hostiles excluding Hermes (`+0xA8 != 27`).
  - `0x0040FF50` / `0x00411AB0`: visible hostiles / strict-owned (`+0x174 == owner`) within `0x00419920` 3D range.
  - `0x004100B0` / `0x00411BE0` (`-> 0x00522610` `pe32AiHasOpenSky`): 3D range + unobstructed column above head `[z + height .. mapZ - 1]` (`tileId == 0 && occupant == 0xFFFF`), wired to Lightning (`72`) and Storm Lightning (`88`).
  - `0x00410220`: visible non-levitating (`+0x798 == 0`) hostiles in 3D range (Levitate `80`).
  - `0x00410390` / `0x00411D20`: visible non-undead (`+0xF8 == 0`) hostiles / strict-owned in 3D range (Pestilence `65`).
  - `0x00410EA0` / `0x00412500`: visible undead-only (`+0xF8 != 0`) hostiles / strict-owned in 3D range (Bury `38`).
- **Totem Count / Fallback Targeting (`0x00414BC0`):** `pe32AiCountTotemsInRange` counts active Totem of Life (`69`) / Guardian (`70`) effects matching hostile/allied filter within `0x00419920` 3D range; wired into Bombardment (`34`/`88`), Super Fireball (`62`/`89`), and standalone hostile-totem fallback targeting for Super Fireball and Lightning (`72`).
- **Route-Aware Caster-in-Effect Predicate (`0x00414CC0`):** `pe32AiCasterWillEnterEffect` checks current cell, early-outs if idle (`behavior == 1`) or `dest == pos`, walks up to `50` remaining regional waypoints, and checks final destination against `0x00419920` 3D radius; wired to guard self-harming AoE/hazards (`34`, `88`, `58`, `65`, `75`, and totem Super Fireball).
- **Kind 10 Prepare Gates (`0x004378D0` + `0x0052A3A0`) & Kinds 6–14 Deadlines (`0x0040EFF0`, jump table `0x0040F184`):**
  - `pe32AiTaskEvaluationDeadline`: K6/K7 `base + 20 + 2N`, K8 `base + 40 + 2N`, K9 `base + 15`, K10 `base + 10`, K11 `base + 5 + 2N`, K12 `base + 15 + 2N`, K13 `base + 5`, K14 `base + 10 + 2N`, default `base + 30`.
  - `pe32AiWizardIsCriticalLowHealthAndDanger` (`0x0052A3A0`): `isWizard && !blocked7c && hp <= maxHp/2 && double(num)/(den+1) > 0.5` (`0x005C5A88` `f64 0.5`).
  - `pe32AiCanPrepareKind10EvadeDetection` (`0x004378D0`): enforces all 8 gates (`evadeWeight > 0`, valid group, valid regions `0x40AA40`, (`0x40AA90` off special cells OR `0x40AAE0` single unblocked wizard with mana), `0x40AB60` group has unblocked wizard, owner wizard exists and not `0x0052A3A0` critical, visible hostiles > 0) and returns `deadline = tick + 10`.
- **Roam Support Predicate (`0x00415300`, jump table `0x004154EC`):** `pe32AiRoamCellSupported` checks outer 3D ring (`<= maxRadius`), inner exclusion ring (`> min(ownerRange, maxRadius) - 1`), and 4-mode stand/water switch (`0`: always true; `1`: standable; `2`: `!standable && z >= waterLevel`; `3`: `!standable && waterLevel - height <= z < waterLevel`).
- **Teleport Regional Danger (`0x00523360`):** `pe32AiTeleportDestinationDanger` returns sentinel `50` (`0x32`) when no mapped region covers destination (`regionIdx < 0`), wired into `dangerNearCell` for Teleport (`55`).
