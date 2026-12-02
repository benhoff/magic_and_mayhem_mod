# Portable campaign planner task methods

The C++17 library `mnm-original-creature-ai` exposes ten methods from the
No-CD planner as typed functions over logical IDs, coordinates, feature
vectors and caller-supplied World services.

The addresses identify only No-CD `Chaos.exe` SHA-256
`40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`.
The [method and comparison report](portable-campaign-task-check-20261201.json) pins the
entry bytes and reviewed body ranges. The current whole-image inventory
payload is unavailable locally. These are static component mappings.

| Kind | Method | Original | Portable behavior |
| --- | --- | --- | --- |
| 8 | Prepare | `0x4343b0` | Check enabled ordinary root, assigned/ready members and commander. Distress applies only when the source contains a wizard. Order cells by distance with the original CRT tie permutation, reset the index, acquire observations and context, and set the deadline. |
| 8 | Save winner | `0x4269b0` | Copy cell, XYZ, risk, duration and feature words out of scratch. |
| 8 | Execute | `0x435ac0` | Debit eight, handle the lost cell and group risk, check commander and source readiness, then choose the nearest observation and preferred actor. Compute formation assignments or the spread around the saved cell before emitting orders. |
| 9 | Prepare | `0x436900` | Apply ordinary-root, cell or singleton, readiness, wizard-presence and commander gates. Establish the actor cursor, context and deadline. |
| 9 | Save winner | `0x426dc0` | Copy selected actor source, effect, risk, duration and feature words. |
| 9 | Execute | `0x437680` | Debit eight, resolve the leader from the winning source, check risk, commander and effect activity, then visit the task's current source. The leader targets the effect and eligible followers outside the inclusive distance-five test target the leader. |
| 13 | Prepare | `0x43b3f0` | Apply ordinary-root, cell or singleton, readiness and commander gates. Record wizard presence on successful preparation. |
| 13 | Save winner | `0x427f40` | Copy selected source, effect, risk, duration and feature words. |
| 13 | Install lifetime | `0x43c390` | Register the saved feature vector, retain the returned registration identity, and return the saved duration. |
| 15 | Prepare summon | `0x4420d0` | Check the singleton source, caster capacity and success ratio. Query readiness for each spell in order and retain finite waits for nonzero species below 22 or species 23. For a nonempty batch, supply the six original weighted features to the population scorer, set the deadline, and reset the candidate cursor. |

## Service boundaries

Preparation consumes typed root and commander queries, source iterators,
observation pools and feature-context handles. Kind 8 uses the original
cell-distance comparison and sort permutation over supplied geometry; the
source center and cell coordinates come from the World. Kind 15 receives stable
access to the current caster state and calls readiness before applying the
species filter. The caller owns the readiness and population-feature bodies.

Execution uses ordered source traversal, actor and effect lookups, risk and
busy queries, distance geometry, stand adjustment and command delivery as
services. Kind 8 retains the priority, strict observation distance cutoff,
formation weighting, command ordering and first-placement flag. The portable
implementation uses local scratch records keyed by actor ID and delegates
actor and memory mutation to those services.

The focused native fixture uses the existing count selector to run a kind 13
winner through a budget yield, a later losing candidate, and installation.
It also covers tied cell ordering, both kind 8 execution branches, kind 9's
leader/follower and termination behavior, and kind 15's ordered readiness
queries. The isolated i386 reference checks the three in-capacity winner
copies and kind 13 lifetime with a recording feature registration service.
The original CRT and portable orderings agree across 512 inputs, including
tied sort keys and both size ranges. The remaining work covers candidate
producers, feature and command services in an actual World, timed budgeting,
and a paired original campaign run. See the existing [kind 13 candidate](kind13-candidate-pe32.md),
[kind 13 execution](group-task-execution-pe32.md),
[kind 8 and 9 candidates](wizard-probed-candidates-pe32.md), and
[kind 15 candidate](summon-candidate-pe32.md) scopes.

Run the release fixture separately against the pinned original. Use the main
checkout for immutable inputs and fresh output and report paths.

```sh
python3 -B tools/test-owner-campaign-tasks.py --original-root /path/to/main-checkout \
  --output working/campaign-task-comparison \
  --report research/runtime/campaign-task-comparison-local.json
```

```sh
cmake -S reconstruction/creature-ai -B working/campaign-task-build
cmake --build working/campaign-task-build --target owner-campaign-tasks-test
ctest --test-dir working/campaign-task-build --output-on-failure
```
