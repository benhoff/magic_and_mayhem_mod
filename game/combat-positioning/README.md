# Offline combat positions

This standalone C++17 library assigns fighting positions around one stationary
enemy. It is intentional native policy, separate from the recovered engine and
from `game/navigation` crowd travel. It issues no orders, writes no occupancy,
advances no clocks and changes no live gameplay.

`allocate(request, services, previous)` returns one result per input attacker:

- `holding`: the current position already passes standing and attack reach;
- `retained`: a prior assignment remains admitted with matching lifetime bindings;
- `assigned`: a newly admitted, non-overlapping perimeter position;
- `waiting`: no destination, with either no admitted position or contention for
  already assigned space. No waiting-area movement or enemy switch is implied.

The request admits 1..32 non-overlapping, living-actor projections supplied by the
caller, one target, widths 1/2 and heights 1..5. Positions are canonical on a
4..256 by 4..256 toroidal map with 1..32 layers. All actors start on the target's
layer by default and their height must fit; XY footprints may cross seams, Z never wraps.
The caller must establish ownership, hostility, life, stationary-target state,
movement eligibility and snapshot coherence before submitting these value types.
No raw game addresses, Qt, Wine or reconstruction types enter the library.

## Geometry and assignment

For attacker width A and target width T, candidate anchors form the square
boundary from `target - A` through `target + T` on each XY axis. This includes
negative-side positions for large attackers and all corner/side anchors.
Canonical seam aliases are deduplicated. There are at most 16 candidates per
attacker. Actual attack reach can exclude corners or any other candidate.

`Request::crossLayerApproach` explicitly admits starting heights different from
the target. New endpoints still use target Z and require all three providers.
An already usable current-height contact on the XY perimeter is an extra
candidate, so this mode has at most17 candidates per actor. It can hold contact
at another height without inventing movement. Default admission is unchanged.

Three deterministic, read-only providers consume the same snapshot:

1. `standing` checks full-footprint terrain and fixed-obstacle clearance;
2. `attackReach` binds the desired melee-reach contract;
3. `approach` certifies a viable route from the attacker to that position.

At the current position only standing/reach are needed. The policy never infers
route reachability from standing legality, distance or melee range. A future
adapter must define cohort occupancy and ongoing movement reservations in its
providers. This output is an endpoint assignment, not a simultaneous executable
travel schedule; paths may still cross or deadlock.

All admitted current fighting positions are held before planned arrivals. Next,
compatible previous assignments are retained, then unassigned actors receive new
positions. Within each pass, width, height and stable slot determine priority.
New positions prefer squared toroidal distance from the attacker, then Y/X ties.
Results retain input order; permuting inputs does not change identity-based
priority. Footprint volumes cannot overlap the enemy or another assigned actor.

Prior plans bind session, map dimensions, target identity/generation, position and
footprint. Each retained assignment additionally binds attacker identity,
generation, order and footprint. Changed bindings or newly rejected positions
are reconsidered. Duplicate prior slots make the prior plan unusable. Every
retained position is freshly checked; prior results are never admission proof.
Removing an attacker releases its claim without rearranging valid survivors.

Allocation is greedy. It favors continuity and size, and does not guarantee
maximum packing, minimum total travel, fewer route crossings, fairness over time
or freedom from starvation. `assignedSpaceOccupied` means this allocation found
admitted candidates conflicting with its assignments, not a global impossibility
proof. Waiting has no timeout or automatic action.

Each candidate's provider verdict is cached within one call. A default ceiling of
2048 provider invocations bounds work; callers can lower it. Valid geometry needs
at most32*17*3=1632 calls with cross-layer mode (1536 by default). Invalid requests throw `invalid_argument`;
exhaustion throws `BudgetExhausted`; provider exceptions propagate. Construction
is local, so none returns a partial plan or mutates the prior plan. Providers
must avoid external side effects because the library cannot undo them.

## Build and validation

```sh
cmake -S game/combat-positioning -B working/build/combat-positioning -DCMAKE_CXX_COMPILER=clang++
cmake --build working/build/combat-positioning --parallel 2
ctest --test-dir working/build/combat-positioning --output-on-failure
```

`tools/test-combat-positioning.py --output working/tests/combat-positioning-NEW
--report research/runtime/combat-positioning-NEW.json` runs normal and
ASan/UBSan builds, CTest and direct fixtures. Both destinations must be new.
Reports, command logs and tested executables are retained through the SQLite
evidence writer. Use the machine storage reservation wrapper around the runner.

Fixtures compose the unchanged recovered `meleeReach` helper with authored flat
terrain/approach providers. An independent voxel oracle checks whole-footprint
overlap. Sole-allowed-goal enumeration checks perimeter completeness against the
existing reach helper for all width pairs on a small torus. Other cases cover
mixed sizes, same-side arrivals, walls, map seams, crowd capacity, current-contact
priority, retained assignments, new orders, slot reuse, target changes, departure,
provider refusal, malformed prior points and every budget cut in a sample plan.

These are offline policy/provider tests. They establish no new original-body
equivalence, live improvement, attack timing/damage change, runtime hooks or save
format. Moving-target pursuit, actual terrain/route providers, ranged units,
flight, yielding, sustained jams and live acceptance remain separate work.
