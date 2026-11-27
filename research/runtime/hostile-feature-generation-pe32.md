# PE32 hostile feature generation

Enable the fixed 67-feature prefix inside the hostile candidate detour
with full RTS controls in the No-CD native-rendered campaign.

```sh
MNM_RTS_CONTROLS=1 MNM_HOSTILE_CANDIDATE=1 MNM_HOSTILE_FEATURES=1 ./run-native.sh
```

Set `MNM_HOSTILE_FEATURES_OBSERVE=1` to collect native prefixes and guard refusal
counts in the owned session's `hostile-features.bin` at normal
shutdown.

## Candidate boundary

The original `0x40b420` mapping is recorded under
`AI.owner-hostile-group-features`. The guarded PE32 path replaces the
fixed prefix request made inside the kind 6 candidate detour. It takes
one living hostile singleton source and a bounded target tree of up to
16 active actors. Unsupported map geometry and target trees fall back to
the original prefix before the feature vector or traversal state changes.

The compiled loop emits the original feature order, including wrapped
group spread, signed averages, combat values, effective speed, resource
scores, spell availability and wizard health. It preserves the original
active-leaf iterator effects and uses the engine's danger, mana, income,
maximum health, spell-wait and vector services. The existing candidate detour appends the five path features,
calls model inference and publishes the score.

## Verification

The [isolated i386 comparison](hostile-feature-generation-pe32-compare-casting.json)
matched all 67 feature values, complete packed fixture bytes, allocation and
release order, and x87 exception and stack state across 2,048 pairs. It
covered 1,920 native prefixes, 128 original fallbacks and 1,378 admitted
cases with vector growth. Inputs include nested target trees, inactive leaf
markers, occupied iterator slots, wrapped coordinates, nonzero mana and
income, combat block and speed modifiers, and casting profiles. The
comparison supplied the spell-wait endpoint and matched the order of all
190,044 calls from native prefixes.

The [live replay](hostile-feature-generation-pe32-live-final.json) enabled
grouping, preparation and candidate completion with the original selector.
The saved Griffin battle produced 9 native feature prefixes, 0 forwarded
prefixes, 9 candidate completions, 9 successful preparations and 14
grouping merges over 497 advancing World updates. The game shut down
normally.
Broader campaign equivalence and performance remain open.
