# PE32 wizard spell availability

Set `MNM_WIZARD_SPELL_AVAILABILITY=1` with full RTS controls in a resident
native-rendered session on the pinned No-CD build. Set the corresponding
`_OBSERVE=1` flag to write `wizard-spell-availability.bin` on shutdown. Its
eight-byte `MNMWAV01` signature precedes four little-endian 32-bit counts
for native queries, forwarded queries, known results and individual observed
wait estimates.

The `0x40a950` detour initializes the output to `INT_MAX`. It checks that the
request names a direct source leaf and that its active actor is a wizard. The
original source iterator performs both reads of the caster leaf. For each
eligible peer in traversal order, the port reads the spell observation at
`0x6b13ed + 721*spell + 4*(8*peer_owner + caster_owner)`. For every nonzero
entry it calls the original wait routine `0x51e6c0` on the caster with that
peer owner. The port returns the lowest signed wait and reports whether
there were any known pairs. An unknown result and a known infinite wait
have the same wait value and different return values.

Same-owner waits enter `0x51e530`, so enabling `MNM_SPELL_READINESS=1` also
applies its existing PE32 hook. Cross-owner estimates use the engine's
observed mana and power-point table. Calls outside the resident World use
the original `0x40a950` body. The entry verifies its displaced instructions
before installing the hook.

## Validation

The isolated i386 and packaged Wine fixtures each compare 1,024 calls, with
native mana readiness enabled in 512 patched cases. The cases cover all
eight caster owners, all four wizard classes, unknown and known infinite
results, zero and positive waits, signed wrapped waits, inactive casters,
overlapping cursors and nested peer traversal. The fixture executes the
original traversal, observed wait routine, and cross-owner power-point
scan. It compares packed actor and source state, observations, power rows,
shared pool cursor and the state of the calling thread. The guard fixture
rejects incompatible entry bytes and rolls back a failed cache flush.
Campaign behavior and performance remain unverified.

Use fresh output and report paths for each comparison. The release comparison
takes an initialized, owned Wine prefix under `working/`.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --wizard-spell-availability \
  --original-root /path/to/main-checkout --output working/wizard-availability-recheck \
  --report research/runtime/wizard-availability-recheck.json \
  --wine-prefix working/wizard-availability-wineprefix
```
