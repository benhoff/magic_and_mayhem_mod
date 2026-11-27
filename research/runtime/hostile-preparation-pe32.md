# PE32 hostile task preparation

Enable the preparation callback in the No-CD native-rendered campaign with full RTS controls.

```sh
MNM_RTS_CONTROLS=1 MNM_HOSTILE_PREPARATION=1 ./run-native.sh
```

The switch also works with `MNM_HOSTILE_CANDIDATE=1`. With
`MNM_HOSTILE_PREPARATION_OBSERVE=1`, normal shutdown writes the preparation,
rejection and forwarding counts to the owned session's `hostile-preparation.bin`.

## Callback boundary

The adapter checks the kind 6 vtable slot at `0x5c596c` for the original
`0x431be0` pointer before publishing the compiled callback. Count-mode calls for
living hostile singleton sources use the PE32 preparation path. Forwarded calls
enter the original callback before evaluator writes.

The callback clears eligibility, evaluates the source and owner predicates in
original order, and requests the engine's hostile-memory group cache. It leaves
the evaluator ineligible if the cache has no active group. A successful
preparation publishes the cache cursor, wizard flag, fresh-candidate flag and
the wrapped deadline `tick + 20 + 2 * source_count`. Original iterator, actor
lookup, special-cell, distress and grouping services supply that work.

## Verification

The [i386 comparison](hostile-preparation-pe32-compare.json) dispatches both
implementations through the actual vtable slot on 4,096 identical packed inputs.
It compares the complete evaluator, source and cache fixture bytes and callback
order, including wrapped deadlines, nonzero negative task percentages and
exhausted iterator slots. The fixtures witness 12 successful native preparations,
2,036 native rejections and 2,048 original forwards. The special-cell, owner
distress and memory-group providers are supplied by the comparison.

The [saved campaign replay](hostile-preparation-pe32-live.json) ran both PE32
hooks with the original selector. It recorded eight successful preparations,
439 native rejections, 458 forwards and eight candidate completions across
401 advancing World updates. The game shut down normally. This establishes
live execution for one saved battle. Campaign-wide equivalence and timing
remain open.
