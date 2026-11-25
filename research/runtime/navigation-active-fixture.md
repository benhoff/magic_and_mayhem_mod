# Sustained navigation fixture

The original Save UI produced a settled checkpoint with twelve living actors
and two group2 movers. Repeated commands alternate between two calibrated
lower-floor destinations. This supplies active navigation work for the existing
performance harness; it does not establish army capacity or yielding benefit.

The [authored route](../../tests/fixtures/navigation-active-route.json) binds all
three save hashes, actor slots19/20, group2, F4 focus, zero additional camera
rotations, two viewport points and their original command goals. The viewport is
1100x850. These coordinates belong to this checkpoint and camera setup.

| Endpoint | Viewport point | Slot19 original goal | Slot20 original goal |
| --- | --- | --- | --- |
| A | 750,330 | 21,46,4 | 22,45,4 |
| B | 450,450 | 22,40,4 | 23,39,4 |

The checkpoint save SHA-256 is
`6d836c7ac445a3c3cd38a3fa7d64b0436b9f5ceeabbdfb6c662d9b111a492b8a`.
The companion hashes are part of the route contract. The preparation uses
ordinary selection, movement, pause and Save commands. It edits no save bytes,
positions, health or simulation memory. Existing native launch configuration
and RTS policies remain part of the captured context, independently of original
gameplay equivalence or balance validation.

## Reproduce the measured route

Restore `navactive.sav` and its `.mnm` / `.mnt` companions from the checkpoint
artifacts in [the preparation](navigation-active-calibration02-20261125.json),
using `coverage_evidence.Reader` and verifying the authored hashes. The original's
staged `game/Save` files are authoritative: a private persistent-store merge may
not have completed when the backend closes. Retained payloads are needed in
addition to a source checkout.

Build the host in an owned worktree and run under the local storage policy with
a 2 GiB live-session reservation and fresh output/report paths:

```sh
python3 tools/run-navigation-scale.py --main-root /path/to/main \
  --shell working/build/qt-shell/mnm-qt-shell \
  --seed-save working/checkpoint/navactive.sav \
  --fixture tests/fixtures/navigation-active-route.json \
  --output working/tests/active-matrix \
  --report research/runtime/active-matrix.json \
  --population 12 --group-size 2 --groups 1 --seconds 40 --repeats 2
```

The requested workload must match the fixture. Requests for16/64/128/256 actors,
larger cohorts or concurrent groups need independently prepared fixtures; this
checkpoint cannot earn those claims. Existing policy budgets remain unchanged.

The controller verifies every save companion before input. It pauses preparation,
recalls group2 and focuses with F4, resumes, then brackets a fixed even sequence
of alternating ground orders with two F11 timing markers. Each leg waits five
seconds. It issues no Stop inside the measured window. The nominal seconds
argument chooses a fixed input count; actual marker duration is measured.

The driver copies the exact route JSON beside the captured controller and passes
that copy to the child. The matrix compares its identity alongside the exact
save, native source, host, DLL, configuration, template and input-sequence
bindings. Unexpected controller exits terminate collection rather than leaving
the probe running until its deadline. Private X11 tree enumeration can race a
disappearing child window; up to ten consecutive query failures are recorded
and retried. Ambiguous Workshop windows still refuse.

## Workload qualification

The strict decoder requires completed, uncapped traces. Qualification is bounded
to the actual measured World-counter window, excluding preparation commands.
Each actor must retain one lifetime/owner, receive the expected number of original
commands at both calibrated goals, have multiple distinct fine positions and
actual moved samples, and have no allocation refusal in this movement fixture.
Unexpected cohort members or missing commands refuse qualification.

In addition, the sampled minimum and maximum living population must both be12,
at least100ticks must track the full cohort, and at least25% of measured ticks
must have active tracking. Pending orders alone cannot establish movement.
Arrival counts are reported separately; the gate does not assert completion of
every leg, continuous occupancy or deadlock recovery.

Qualification and performance budgets remain separate results. A correct active
fixture can expose a performance failure. Neither result grants gameplay success,
multi-group ownership or army-scale validation. See
[the performance boundary](navigation-performance.md) for CPU clock quantization,
observer controls, timing domains and pending scenarios.

## Preparation evidence and rejected cases

[Calibration01](navigation-active-calibration01-20261125.json) confirmed that the
suggested return clicks selected upper layers rather than the intended floor.
[Calibration02](navigation-active-calibration02-20261125.json) found a second
ground point, drove repeated movement, observed the population settling14→13→12,
then used the original Save UI. Those changing-population measurements are not
performance qualification.

[Restore03](navigation-active-restore03-20261125.json) showed that omitting F4
left the viewport at the wizard; its first attempted point produced no group
plan. [Restore04](navigation-active-restore04-20261125.json) kept twelve actors
through sixteen legs but found a different endpoint at23,46,5 whose overlapping
original goals produced allocation refusal. That remains a refusal observation,
not a proof that the original route is unreachable.

[Restore05](navigation-active-restore05-20261125.json) failed during private X11
window enumeration before game admission. Its negative result is preserved.
[Restore06](navigation-active-restore06-20261125.json) calibrated the final
lower-floor points and kept twelve actors across eight legs, with242moved and
16arrived samples,18unchanged actor plans and no allocation refusal. The two
additional plans belong to calibration before the leg sequence. GP observations
are read directly after input acknowledgement; the driver's general state cache
can lag a just-completed wait command.

These preparation captures retain their exact source identities. Later controller
and qualification changes do not retroactively make those historical hashes
current. The matched timing collection uses the finalized controller and route.

## First matched result

The [complete collection](navigation-active-matrix01-20261125.json) ran one
original/spread/yield block with input-only observer controls before and after.
All five cases completed with matched save/source/host/DLL/configuration/template/
controller/route/input bindings. The
[current retained-data analysis](navigation-active-fixture-analysis-20261125.json)
qualifies both navigation workloads: twelve sampled living actors throughout,
four commands per endpoint per actor, many distinct fine positions, no allocation
refusals, and active tracking for85.8% /91.4% of measured ticks. No native yield
append occurred, so this does not demonstrate yielding benefit.

| Profiled arm | Advancing updates/sec | Mean whole engine-thread CPU ms/update, in20-update blocks |
| --- | ---: | ---: |
| Original | 16.85 | 55.35 |
| Spread | 14.16 | 62.84 |
| Yield | 14.08 | 62.75 |

The preset19Hz minimum,1ms added mean thread CPU and2% cadence budgets fail.
Navigation C-body p99 was0.0624 /0.0632ms and mouse callback p99 was0.2376 /
0.3457ms, within their1ms /2ms p99 limits. Those timings exclude the outer
preservation thunk and observer bookkeeping; they cannot establish total cost.
The raw reports retain maxima and quantized CPU-block measurements.

The observer controls themselves changed from16.96 to14.53Hz and54.26 to61.49ms
thread CPU/update over their full marker windows. This7.23ms CPU range and1.167
cadence ratio exceed the existing0.5ms /1.02 control limits. The measured arm
deltas therefore cannot establish causal navigation cost. Both controls also
miss the19Hz minimum. The gate now explicitly refuses inconsistent controls and
an underspeed unprofiled baseline, including when individual profiled arms would
otherwise pass.

This additional check was validated by reanalyzing the retained raw captures;
no game recollection or historical hash refresh was needed. The analyzer/test
source drift is named, while all native/controller/route bytes match the captured
inputs. [Final bounded checks](navigation-active-controls02-20261125.json) bind
the current source. The result is `fixture_qualified=true`,
`performance_pass=false`, and `large_scale_verified=false`.

These are measurements on this ARM/FEX machine and captured native host, with
one trial per arm. Runtime contention, scheduling, thermal state, original
simulation/rendering work and observer perturbation have not been separated.
Stabilize and attribute the complete engine-thread/control workload before
claiming a navigation regression or increasing the validated population. No
statistical confidence, army-scale readiness or recovery promotion is inferred.
