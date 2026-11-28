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
entry it calculates the wait using the `0x51e6c0` contract. The port returns
the lowest signed wait and reports whether there were any known pairs. An
unknown spell and a known infinite wait have the same wait value and different
return values.

Same-owner waits enter `0x51e530`, so enabling `MNM_SPELL_READINESS=1` also
applies its existing PE32 hook. A cross-owner query first subtracts observed
mana at caster offset `+0xe2b + 4*peer_owner` from the spell cost shifted by
eight, with DWORD wrapping. A nonpositive signed deficit returns zero. The
power-point scan reads the querying owner's column at
`0x6c5640 + 32*row + 4*peer_owner`. Each row owned by the caster's owner adds
the configured rate shifted by eight. Nonpositive signed income or a cost
above the caster's unsigned maximum returns `INT_MAX`. Other cases use the
same wrapped rounding, signed division and period multiplication as same-owner
readiness.

Calls outside the resident World use the original `0x40a950` body and its
`0x51e6c0` call. The adapter verifies the `0x40a950` displaced bytes before
installing the hook. The paired fixture pins `0x51e6c0` and its original
call instruction at `0x40a9ff`.

## Validation

The isolated i386 and packaged Wine fixtures each compare 1,024 calls, with
native mana readiness enabled in 512 patched cases. The cases cover all
eight caster owners, all four wizard classes, unknown and known infinite
results, zero and positive waits, signed wrapped waits, inactive casters,
overlapping cursors and nested peer traversal. The paired fixture also compares 1,232 direct cross-owner waits across
all 56 distinct owner pairs, with directed cases for signed row counts,
unsigned maximum mana, accumulated income and wrapped delays. In the
composed comparison, a fail-fast callback detects any stock `0x51e6c0`
call on the admitted resident path. The fixture compares packed actor and
source state, observations, power rows, shared pool cursor and calling
thread state. The guard fixture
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
