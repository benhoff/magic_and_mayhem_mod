# PE32 general-queue evaluator

`MNM_GENERAL_QUEUE_EVALUATOR=1` enables the guarded `0x421f70` entry on the
pinned No-CD build through full RTS controls. The same entry is reached from
the original owner planner and the opt-in PE32 owner scheduler. Set
`MNM_GENERAL_QUEUE_EVALUATOR_OBSERVE=1` to write `general-queue-evaluator.bin`
on shutdown. After the eight-byte `MNMGQE01` signature, the little-endian
32-bit counters give native calls, forwarded calls, preparation calls for
kinds 5, 12 and 14, budget yields and candidate installations.

## Recovered sequence

| Stage | Behavior |
| --- | --- |
| Entry | Read and drain the source iterator at traversal mode 3. Restore the incoming traversal mode. Restart if the source is inactive or the brain belongs to the other family. |
| 0–1 | Look up the first source actor's owner. Choose kind 12 if an idle wizard is present and the engine's readiness predicate approves the owner actor. Choose kind 5 otherwise. Scan evaluator slots in list order and prepare the first match. |
| 2 | Ask the chosen evaluator for its next candidate, passing the brain's actual score storage. Take a successful result with any remaining count. When the evaluator returns no candidate and the signed count is spent, keep stage 2 and the selected slot. With budget left, discard its scratch state and proceed to stage 3. |
| 3–4 | Repeat the owner lookup and idle wizard check. Prepare kind 14, with its evaluator flag set, if the wizard is present and the owner predicate returns false. Otherwise restart. |
| 5 | Run the same candidate and budget protocol for kind 14. Restart on exhaustion with count remaining. |
| Winner | Save the candidate, clear weighted selection, refresh the snapshot as requested, and call the original task installer in traversal mode 3. Reload the selected evaluator before setting the installed task flag and refreshing again. Set mode 2 and enter the original queue cleanup at `0x4222c1`. The cleanup removes the source from specialized queues and pending roots unless the resulting evaluator is kind 14. |

An absent evaluator in a populated list leaves the winner cursor at the end
and returns without setting the restart byte. Prepare stages 1 and 4 need
a kind chosen in the same invocation. The hook forwards entries that attempt
to resume either prepare stage, negative stage states, timed calls and calls
outside the resident World. It checks both the entry and cleanup signatures
before installing the jump.

## Validation

The paired i386 and packaged Wine fixtures each compare 136 cases over 152
calls, with 80 installations and 16 kind 14 installations that retain the
specialized queues. The native hook handles 136 calls and forwards 16. The
fixture uses original source traversal and rewind, owner lookup, readiness,
discard, and queue cleanup. It supplies evaluator callbacks, task installation
and snapshot-refresh endpoints, and a release recorder. Both paths compare
packed brain and source state, callback order, score storage, budget, both
resume phases, evaluator slot replacement, the installed task flag, and
single-block and cross-block queue mutations. Campaign behavior and
performance remain unverified.

```sh
python3 -B tools/test-hostile-candidate-pe32.py --general-queue-evaluator \
  --original-root /path/to/main-checkout --output working/general-evaluator/release \
  --report research/runtime/general-queue-evaluator-pe32-release.json \
  --wine-prefix working/general-evaluator/wineprefix
```
