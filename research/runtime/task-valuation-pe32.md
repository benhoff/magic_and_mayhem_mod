# Task reward and cost valuation in PE32

The pinned No-CD routine at `0x416d80` takes type and level in ECX and EDX and
four packed stack values for quantity, amount, delta and the extra term. It
returns a 32-bit valuation. Callers use the value for contributions including
damage, healing, observations and resource changes. The [original account
reconstruction](creature-services.md#numeric-contribution-account-comparison-ns43)
documents the offline model. Reward and cost posting occurs at each caller.

The PE32 routine reads the live catalog at `0x6a5f80`. Wizard profile kinds
0 and 24–26 use the signed quantity reciprocals and the wrapped, signed square
of profile 0's capacity plus one. Ordinary profiles combine 28 entries from
each of two tables with a wrapped sum, unsigned average and unsigned capacity
division. Target and source flags govern signed division by three. Kinds 8
and 20 use ten for the first table's contribution. The PE32 path reads
these values directly from the packed profile rows.

The resource and extra terms retain the original x87 operation order and
truncate through signed 64-bit integers, reusing the low 32 bits between
steps. The detour preserves the caller's x87 control settings and accepts
the three supported precisions and all four rounding modes with exceptions
masked. The original continuation handles an out-of-catalog type, zero
ordinary capacity, nonresident World or unsupported x87 mode.

Set `MNM_TASK_VALUATION=1` with full RTS controls in a resident native-render
session. Add `MNM_TASK_VALUATION_OBSERVE=1` to write `task-valuation.bin`.
The `MNMTVL01` header precedes three little-endian counters for ordinary,
wizard and forwarded valuations.

The fixture compares the stock entry with the native detour, then repeats
with the packaged DLL under Wine. It exercises packed catalogs, both profile
branches, extreme and wrapped inputs, masked exceptional results, and original
forwarding. It checks the returned word, unchanged profile bytes, LastError,
x87 control and exception flags, and a preexisting x87 stack value.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --task-valuation \
  --original-root /path/to/main-checkout --output working/valuation-validation \
  --report research/runtime/task-valuation-pe32-local.json \
  --wine-prefix working/valuation-wineprefix
```

Use a fresh output path and an owned initialized Wine prefix. The new run pins
the original image, entry, helper bytes and constants. The historical recovery
mapping remains in `AI.contribution-account`. Campaign callers and performance
remain unverified.
