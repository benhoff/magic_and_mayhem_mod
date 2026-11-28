# PE32 spell mana readiness

Enable `MNM_SPELL_READINESS=1` in a resident native-rendered No-CD
campaign with full RTS controls. Set `MNM_SPELL_READINESS_OBSERVE=1`
to write counts to `spell-readiness.bin` on normal shutdown.

- The hook at `0x51e530` checks the unsigned spell cost against maximum
  mana. Current mana and the required amount use the original wrapping
  32-bit fixed-point arithmetic. A signed shortfall triggers the scan
  of all 42 inventory slots. An available mana item contributes its
  magnitude shifted by eight.
- A positive remaining deficit can use production for wizard kinds
  0, 24, 25, and 26. The producer scan preserves pool order, the shared
  cursor and the original living-predicate pointer. Each active, living,
  producing actor of the same owner contributes the configured rate.
  The wait uses the original signed ceiling numerator, division and
  wrapping period multiplication. Unavailable spells return `INT_MAX`.
- Actor and inventory access is read-only.
  The installer checks the original entry and the inlined living
  predicate at `0x412aa0`. Outside a World the hook uses the original body.

[Original spell-readiness contract](wizard-ai.md#shared-spell-readiness)

The isolated i386 comparison matched 8,192 calls through the verified
entry. It checked mana and inventory edge cases, zero to 125 pool slots,
the actual original living predicate, signed wrapping waits, full actor
and live pool bytes, and the four shared iterator words. The trampoline
forwarded 482 outside-World cases.
[Original comparison](spell-readiness-pe32-compare.json)

The saved Griffin replay recorded 1,671 native spell-readiness calls, 2
immediate-ready returns, 0 maximum-cost rejections, 1,669 inventory scans,
1,669 production scans and 647 calculated waits over 745 World updates.
The game shut down normally.
[Saved Griffin replay](spell-readiness-pe32-validated-live.json)
