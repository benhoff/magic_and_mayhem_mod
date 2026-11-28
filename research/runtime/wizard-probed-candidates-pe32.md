# PE32 kind 8 and kind 9 candidate probing

The detours target the No-CD executable with SHA-256
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
The resident controls bridge enables each kind independently in a native-render
world session.

| Original evaluator | Detours | Native work |
| --- | --- | --- |
| Kind 8, `0x434500` | `0x43460e`, `0x434a86`, `0x434f42` | Evaluate cells in the prepared order, check source and competing assignments, apply regional spell availability, and accumulate member path features. |
| Kind 9, `0x4369d0` | `0x436ac8`, `0x436f75` | For each ready wizard leaf, find the closest active kind-19 world effect in pool order, check competing claims, and collect path features. Equal distances keep the first effect. |

Both ports preserve the original 150-count per-search cap and its grant,
refund and resume state. They run the original regional path search in its
original stack frame and use the engine's source and world-pool iterators,
travel and danger helpers, feature construction, and model scoring.
Timed-budget mode, nonresident calls, and unsupported x87 modes forward
through the original instructions.

Set `MNM_KIND8_CANDIDATE=1` or `MNM_KIND9_CANDIDATE=1` to activate
a kind. Set its corresponding `_OBSERVE=1` to write the session counters
to `kind8-candidate.bin` or `kind9-candidate.bin`. Each file starts
with its eight-byte signature (`MNMA0801` or `MNMA0901`) followed by
six little-endian 32-bit counters for targets, probes, budget yields,
native candidate completions, misses, and forwarded hook hits. For kind 8
a completion is the handoff to original feature construction. For kind 9
it follows a successful search.

The isolated i386 fixture and the packaged PE32 DLL in Wine each matched
15,360 paired calls across 384 starting cases per kind, with 20 budget
slices per case. The fixtures observed 492 kind 8 and 312 kind 9
completions, including completions through fallback. The comparison
covered task and source bytes, budgets and cursors, allocation, feature
inputs, scoring calls, RNG, x87 state, and LastError. Regional search ran
in the original executable. The fixture supplied cell, spell, risk, and
scoring endpoints and used an arena allocator. Campaign execution and
performance remain unverified.
[Isolated and packaged DLL comparison](wizard-probed-candidates-pe32-wine.json)
[Original evaluator attribution](navigation-call-bodies.md)

The same release DLL reproduced the prior friendly split/merge and source
queue test results.
[Friendly split/merge regression](wizard-probed-candidates-pe32-friendly-source-commit-regression.json)
[Source queue regression](wizard-probed-candidates-pe32-source-queue-regression.json)
