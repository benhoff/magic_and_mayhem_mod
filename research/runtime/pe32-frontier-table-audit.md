# Static PE32 Audit: All 16 Remaining Open-Frontier Dispatch Tables (`nocd-40209ca7`)

Exhaustive audit of the **16** remaining `complete: false` dispatch table
records in `research/runtime/coverage/register.json` against No-CD `Chaos.exe`
(SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`),
verified by `tools/verify-pe32-frontier-table-audit.py` and
`tests/test-pe32-frontier-table-audit.py`.

> **Audit outcome:** **2** of the 16 are real `.rdata` PE32 vtables whose
> remaining slots are now verified and mapped (`complete: true`, bringing total
> completed dispatch tables to **90 / 104**). **1** (`required-indexed-primary-callers-20261110`)
> has its static computed-pointer target set narrowed to an exact 4-function
> census while honestly remaining `complete: false`. The other **13** are
> synthetic source-level or runtime-observation checklists (not binary jump
> tables or vtables) whose explicit open-frontier sentinels guard unmodeled
> SEH/exception, live GPU/World, and unobserved caller domains and are
> preserved `complete: false`.

---

## 1. Closed to `complete: true` (`2` Real PE32 AI Vtables)

1. **`owner-fallback-owned-lifecycle-domain` (`0x005c53c0`, 7-slot Fallback AI Task vtable):**
   - Exact `.rdata` boundary at `+28` (`0x005c53dc` = float `1000000.0f` `0x49742400`, zero extra slots).
   - Previously mapped 6 of 7 slots (`0x415640`, `0x419e40`, `0x415670`, `0x4156a0`, `0x419900`, `0x419910`).
   - Slot 3 (`+0x0c` = `0x004181c0`) verified as a 1-byte `ret` (`0xc3`) no-op (`Save`, shared with Kind 53 Haste) and mapped to `AI.owner-task-selection` / `AI.pe32-slice1c-ai-audit`.
   - Other 53 live evaluator families are already separately closed in `AI.owner-task-factories` (`0x005d8474`).
2. **`owner-task6-owned-source-domain` (`0x005c596c`, 7-slot Kind 6 Hostile Task vtable):**
   - Exact `.rdata` boundary at `+28` (`0x005c5988` = dead Kind 7 vtable `0x00432fc0`, zero extra slots).
   - Previously listed 3 vtable slots (`0x426070` Clone, `0x4328d0` Lifetime, `0x432fb0` OnExpire) plus 8 owned-source lifecycle helpers (`0x413330`, `0x40f7f0`, `0x419990`, `0x419a10`, `0x4289e0`, `0x428b40`, `0x418050`, `0x407650`).
   - The 4 remaining vtable slots (`0x431be0` Prepare, `0x431ce0` Next, `0x4261b0` Save, `0x432900` Execute) are all already implemented, compared (`comparison: recorded`), and integrated (`integration: headless`) in `AI.owner-task6-composed-loop`, `AI.owner-task6-generated-feature-ownership`, `AI.owner-task6-generated-source-composition`, and `AI.owner-knowledge-source-cache-ownership`.

---

## 2. Statically Narrowed & Honestly Retained `complete: false` (`1` Table)

3. **`required-indexed-primary-callers-20261110` (`0x00500471`, `call dword ptr [0x006c4e3c]`):**
   - Whole-`.text` scan of all **67** references to `0x006c4e3c` proves:
     - `59` indirect `call dword ptr [0x6c4e3c]` (`ff 15`) sites.
     - `6` immediate writes (`c7 05`): `0x484519`/`0x48486e` -> `0x0059521a`, `0x484545`/`0x48489a` -> `0x005947b2`, `0x48457c`/`0x4848cb` -> `0x0057de00`.
     - `2` read/write refs in swap helper `0x00581700` (`0x581710`/`0x581716`), swapping `[0x6c4e3c]` with `[0x6f60c4]` or `0x00581730`.
   - Complete static target set for `[0x006c4e3c]` across the entire executable is `{0x0057de00, 0x00581730, 0x005947b2, 0x0059521a}`.
   - Retained `complete: false` because this record tracks live-engineering caller-state/input-domain validation (`0x500477/tags13,14`, `0x500496/tag17`), not solely the static pointer set.

---

## 3. Synthetic Source-Level / Runtime Frontier Checklists Preserved `complete: false` (`13` Tables)

All 13 remaining `complete: false` tables are explicitly documented as synthetic
source-level or runtime-observation boundary checklists (not binary jump tables
or vtables), and preserving `complete: false` accurately retains their open
SEH/exception, live GPU/World, unregistered pixel writer, and unobserved mode
boundaries:
- `10` incremental `actor-*-routing` / `actor-downstream-direct-services` checklists (`72` -> `275` routes).
- `world-complete-raster-admission-20261008` (`0x005002a0` outer observed raster routes).
- `native-other-pixel-producer-routes-20261014` (`0x005947b2` source-level guarded pixel ownership checklist).
- `cursor-hotspot-rejected-raster-20261108` (`0x0057e8e0` historical rejected live-trace observation).
