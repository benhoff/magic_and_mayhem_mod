# PE32 per-actor regional support

The pinned No-CD callback at `0x529e40` returns a support contribution for
an actor in a requested region. The friendly regional producer calls it at
`0x41dbbb` and uses the return value for actor and commander bookkeeping.
The movement score calculation at `0x52a0f0` calls it at `0x52a11a` for
a projected region. The original recovery is recorded under
`AI.regional-danger-production`.

The PE32 path reads the queried owner's alliance row against the subject
actor's owner and resolves the associated commander through the engine.
Wizard classes and ranged actors use the broad movement descriptor, with
the original exception for a flying kind 18. Ordinary actors use their
packed profile and actor movement fields. The original `0x542810` search
checks connectivity and owns its scratch vector. Ineligible and disconnected
calls return zero.

For a connected region, the path wraps the 32-bit strength calculation before
converting it as an unsigned numerator. It divides by
`sqrt(distanceSquared) * 2304 + 10000` in the original x87 operation order.
The engine supplies the wrapped distance and truncation helpers. The result
uses signed halving for the actor's block flag, then multiplies by ten.

Set `MNM_ACTOR_REGIONAL_SUPPORT=1` with full RTS controls in a resident
native-rendered session. Add `MNM_ACTOR_REGIONAL_SUPPORT_OBSERVE=1` to write
`actor-regional-support.bin`. The `MNMARS01` header precedes six little-endian
counters in the declaration order in `actor_regional_support.h`. Calls outside
the guarded context run the original entry.

The fixtures compare 1,632 direct returns and 1,632 calls through the original
movement-scoring routine under i386 and the packaged Wine DLL. They retain the real commander lookup,
connectivity search, distance and truncation, with a supplied allocator. They
compare packed movement descriptors, scratch vector and middle region, returned
words and x87 extended values, control, status and LastError. The new proof pins
the entry and both call sites. Campaign behavior and performance remain
unverified.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --actor-regional-support \
  --original-root /path/to/main-checkout --output working/support-validation \
  --report research/runtime/actor-regional-support-local.json \
  --wine-prefix working/support-wineprefix
```
