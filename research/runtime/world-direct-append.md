# Direct append for resident World raster references

On a resident raster cache hit, the producer validates the emitter thread
against the batch owner and holds the ordinary emission lock. The prefix check,
exact source lookup, slot state and record/byte budgets still apply. The
producer copies the raster header directly into the WRITING slot and sets the
wire length, sequence, source reference and zero payload extent there. The
caller keeps its canonical payload length, source field and cached checksum for
the existing descriptor validation and caller-state commit.

A new source definition, exhausted source table, non-raster reference,
unsupported route or failed fast-path guard goes through the existing emitter.
The change introduces no new protocol fields.

## Measurement

The unchanged append first measured about 0.19 ms per 3,700 records in an
isolated FEX model of the admitted slot. The paired i386 comparison used the
existing emitter and the exact new append bodies in one process. The median
was **0.188 ms → 0.096 ms CPU per 3,700 admitted records**. The test also
compares complete wire and canonical headers, covers all four slot
alignments and verifies nine refusal cases leave the input unchanged.
The fixture starts after source lookup and locking. Full publishing and game
cadence savings remain unmeasured.

Reproduce with an owned checkout and the local i386 FEX microVM.

```sh
python3 tools/test-world-direct-append.py --muvm \
  --output working/world-direct-append-check \
  --report research/runtime/world-direct-append-check.json
```

[Paired i386 check](world-direct-append-i386-final-20261128.json)

## Saved-battle comparison

The matching first World contains 3,123 ordered rows and 3,732 raster calls,
with 2,576 raster calls referencing a previously defined source. The captured
row state, payloads, AX, clip and queue entry and return state match the
retained previous publisher. A fresh scene build on `22d0d4833` reproduced the
captured DLL byte for byte. The incoming RTS change adds an opt-in scheduler.
The saved-battle capture uses the original arm. Direct presented-pixel parity
and whole-session performance are outside this comparison.

[Live capture](world-direct-append-validated-20261128.json) ·
[Ordered comparison](world-direct-append-comparison-20261128.json) ·
[Exact candidate inputs](world-direct-append-comparison-acceptance-20261128.json)
