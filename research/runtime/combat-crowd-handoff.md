# Combat approaches and group travel in one session

The native campaign launcher can enable small-group combat approaches and
crowd Move spreading together. Completed Move hold can also be enabled.

```sh
MNM_CROWD_NAVIGATION=1 MNM_CROWD_YIELD=0 MNM_CROWD_HOLD_MOVE=1 \
  MNM_COMBAT_APPROACH_SLOTS=9,11 ./run-native.sh
```

Choose the creature slots for the current battle. The same combination is
available with the single-slot combat option. Combat approaches and completed
Move hold remain opt-in. The normal launcher enables idle yielding by default,
so set `MNM_CROWD_YIELD=0` with either manual slot option. Automatic Attack
groups support the normal idle-yield setting. Navigation profiling requires
a separate run. [Automatic Attack setup](combat-auto-cohort.md)

The RTS bridge owns the guarded original submit entry at `0x537bd0` in a
combined session. The combat observer checks that the installed jump belongs
to that bridge before attaching to the other combat lifecycle sites. Each
submission still executes the original command producer. Crowd planning can
rewrite only the validated batch of ordinary ground Move records. When it
spreads a queued Move, the combat observer updates the matching pending
destination on the owning World thread. The correction preserves the
submission serial. A later or unrelated command cannot acknowledge the
earlier Move through a stale correction.

A pending Move retires combat eligibility immediately. Its original commit
uses the final queued coordinates. A later accepted Attack takes a fresh
order identity and can request a combat approach. The completed Move hold
uses the existing command invalidation on Attack. Combat continues to change
only the three eligible destination arguments at `0x51a038`, and the original
engine owns route installation and execution.

The combined campaign check used ordinary right-clicks with five selected
creatures. Slot 11 accepted Attack 8 on enemy 2, and the original engine
returned a ready approach route. Crowd spreading changed that creature's
ground Move from `(82, 25, 7)` to `(81, 26, 7)`. The original Move 13
committed at the spread destination and cleared the pending submission on the
same creature generation. Attack 22 then committed against enemy 2 with a
fresh order identity. Completed Move hold was enabled in this run. Arrival
hold, moving targets and long-duration crowd or combat stability have separate
validation scopes. [Campaign check](combat-handoff-qualified06-20261126.json)

The command identity and launcher controls exercise stale-route cancellation,
matching coordinate rewrites and compatibility with both combat channels.
[Headless controls](combat-handoff-controls-final-20261126.json)
