# PE32 regional threat and friendly support

Set `MNM_REGIONAL_THREAT_SUPPORT=1` with full RTS controls in a resident
native-rendered session on the pinned No-CD build. The two instruction
signatures must match. The owner driver continues to schedule both
producers for either of its original contexts. The option is independent
of the PE32 owner scheduler.

| Producer | Native decisions and engine handoffs |
| --- | --- |
| Threat at `0x41a060` | Resume at `0x41a0ea`. Find the next memory record by tree lower bound, preserving the original key at exhaustion. Skip zero-health and regionless records, and compute strength from the greater of maximum resource and available or estimated resource plus threat. Hand off to the original observation, aging and neighborhood code at `0x41a4aa`. |
| Friendly support at `0x41d270` | Resume at `0x41d2be`. Scan active, living, region-bound actors and require the original own-owner or both shared and allied relationship. Calculate the native input strength with the original unsigned truncation. Hand off to neighborhood expansion at `0x41d567`. |

The native loops preserve the owner sequence, the four-record or
four-qualified-actor return gates, and the 32-region effect and base
passes. Published rows and commander totals advance at the original
publication boundary. The original routines expand neighborhoods, calculate actor-specific
support, and copy and clear row storage. Native PE32 classification handles
all three per-region scans in both producer loops. Nonresident calls forward through the displaced
original instructions.

With `MNM_REGIONAL_THREAT_SUPPORT_OBSERVE=1`, shutdown writes
`regional-threat-support.bin`. The `MNMRTS01` signature precedes
seven little-endian 32-bit counts in declaration order in
`regional_threat_support.h`.

## Spell effects and base hazards

The admitted producer paths calculate hostile spell effects (`0x41f6a0`),
friendly spell effects (`0x4202e0`) and base hazards (`0x420e20`) in PE32
under the same launch switch. The classifiers preserve the original alliance
direction, contributing kinds, ordered hazard lists, animation-selected ranges,
unsigned division by ten, and saturating pending-byte writes. Horizontal
distance wraps at the map boundaries. The original squared-distance calculation
wraps before shifting and compares with the signed squared radius. Unsupported
region metadata uses the original classifiers.

## Validation

The isolated i386 and packaged Wine fixtures each run 768 paired
updates with both producers, or 1,536 paired producer calls. Cases cover
disabled owners, removed memory keys, aging and regionless observations,
qualified actors at the far end of the pool, alliance changes, resets,
nonresident forwarding, and partial effect sweeps. The comparison checks
packed pending and published regions, associated actor totals, actor
support, allocator activity, cursor state, and x87 state after every call.
Real engine topology and row-publication routines run with fixture-supplied
packed data and allocator storage. The classifier fixture compares 5,120 spell
cases, 480 hazard cases and nine original fallbacks. Cases cover every selector from `0x41` to `0x5c`, adjacent out-of-range kinds, all owners,
range boundaries, wrapped coordinates, altitude, saturation and unsigned
hazard amounts. For resident producer calls, fail-fast callbacks in the private
fixture image catch unexpected use of stock classifiers. Campaign behavior
and performance remain unverified.

The original callback and helper mappings are already recorded in
`AI.regional-danger-production`. [Original producer contract](regional-danger-production.md)

Use fresh outputs and an initialized, owned Wine prefix under `working/`
to repeat the comparison.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --regional-threat-support \
  --original-root /path/to/main-checkout --output working/regional-threat-recheck \
  --report research/runtime/regional-threat-recheck.json \
  --wine-prefix working/regional-threat-wineprefix
```
