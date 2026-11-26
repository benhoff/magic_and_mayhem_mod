# Frozen-map combat approach provider

This native headless adapter connects the combat-approach controller to actual
MNMWLD01 terrain, support, clearance, occupancy and movement records. It uses the
recovered melee-reach helper and its source-to-target diagonal line. It issues
no game orders and changes no crowd-travel code.

`mnm::legacy::combat_approach::Provider` deeply owns one ordinary living ground
type17 actor's map/profile and a separately supplied stationary target sample.
Service closures retain ownership after the provider wrapper goes away. Actor
slot/generation/order/pose/footprint and target identity/pose/footprint must match.
`request(session, environment, budget)` constructs the matching single-actor
request with explicit cross-layer mode. Advanced service composition must preserve
map dimensions and the controller's semantic environment binding.

The caller must establish a living hostile stationary target. The world packet
has only one actor and cannot establish enemy identity or pose. The retained-case
runner brackets the enemy's observed pose/profile/fine height at main frames78
and79. This is not authoritative lifetime or mid-World atomicity. CLI generation
and order values are evaluation-local tokens for one snapshot only.

## Graph, bounds and certificates

The provider combines recovered26-neighbor enumeration and ordinary movement
acceptance with full occupancy on every edge. XY wraps; Z and full footprint
height must fit. Target volume is explicitly blocked. All other occupancy stays
frozen, including at goals: the original special destination exemption is disabled.

A goal-independent native breadth-first tree retains full predecessors. Only a
visited admitted goal returns `reachable`; `path(goal)` returns its complete path
without16-waypoint truncation. An unvisited goal is `pending` while any frontier
remains; only queue exhaustion returns `blocked`. That is relative to this
conservative frozen graph, not global/dynamic unreachability or original weighted
search equivalence. Partial original routes and standing legality are not proof.

One unit of work expands one node with at most26 recovered movement checks.
Calls consume at most the offered0..4096 work and resume without discarding a
last expansion. Known certificates and exhausted refusals cost zero additional
work. The controller shares its allowance across candidate queries. Canonical
maps are capped at262144 cells with4..256XY and1..32Z; parent/frontier storage
is bounded by that count. Widths1/2 and heights1..5 are admitted. Unsupported
profiles, noncanonical maps and unusable starts are refused. Computation failure
invalidates the provider, preventing later path consumption. Use one owning thread.

New endpoints remain at target Z and require standing, melee reach and a complete
route. An already usable current-height melee contact may be held. New endpoint
fine height is Z*16; since these endpoints share the target's logical Z, melee's
cross-height fine-height test is inapplicable. Current contact uses captured
actor fine height. Arbitrary attack-height enumeration remains separate work.

## Build and validation

```sh
cmake -S apps/combat-approach-replay -B working/build/combat-approach-replay -DCMAKE_CXX_COMPILER=clang++
cmake --build working/build/combat-approach-replay --parallel 3
ctest --test-dir working/build/combat-approach-replay --output-on-failure
```

The CLI takes `WORLD TARGET_SLOT X Y Z WIDTH HEIGHT FINE_HEIGHT WORK_BUDGET`.
It emits one controller update, full positive path and candidate standing/reach/
route diagnostics. Diagnostic queries use zero additional search work. The
packet's old requested goal does not replace the independently supplied enemy.

`tools/test-combat-snapshot-approach.py --output working/tests/NEW --report
research/runtime/NEW.json --parent-root /path/to/main` runs normal and ASan/UBSan
builds, actual compiler-dependency review, CTest, authored terrain controls and a
retained original-input case. Parent/input hashes, the selected world, bracketing
trace and parent definition, logs and tested executables remain SQLite-backed.
This is a fresh native-policy result, not a new original-game execution/verdict.

Terrain fixtures admit small and two-wide/two-high actors up stairs, check
budget-one continuation, block occupied/overhead footprint columns and closed
toroidal bands, and test ownership, bindings and malformed inputs. Existing
allocator/intent/geometry controls cover the default and opt-in extensions.

The retained slot5 case starts at68,29,1. Enemy2 is at79,23,6, width1/height4,
fine height97; the original goal77,23,6 is a fighting anchor, not its center.
Five of twelve target-layer anchors pass standing and melee reach. Native search
exhausts its75-node component without reaching them. The controller stays blocked
with no destination. Budgets0/1 remain planning. Expansion counts are not directly
comparable to the original priority search. Other attack heights, temporary peer
departure and future reachability are unproven.

Live identities/orders, semantic environment ownership, dynamic occupancy and
an intent-preserving engine-thread adapter still need separate validation.
