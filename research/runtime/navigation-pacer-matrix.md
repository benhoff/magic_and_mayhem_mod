# Navigation comparison with CPU outside the primary pacer

The twelve-actor save and two-creature shuttle give original, spread and yield
the same movement workload. The test brackets one original/spread/yield block
with two input-only original controls. It uses the same saved game and host
executable as the earlier queue and pacer capture. All movements use the
ordinary right-click route. The runner verifies the save and companion hashes,
host, controls DLL, controls configuration, controller, fixture, template and
command sequence across the block. [Fixture](navigation-active-fixture.md)

Each profiled arm enables version 3 call-body sampling once with F12 before the
first F11 marker. The runner excludes that diagnostic key from the input
comparison and verifies a single toggle in the trace. It partitions accepted
updates using exact World counters and ordered queue and pacer call boundaries.
For the added CPU budget it sums the five spans outside the primary pacer over
the same complete updates. The original and both navigation arms need at least
500 post-warmup updates and zero excluded intervals for that comparison.
The initial added CPU budget outside the pacer is 1 ms/update. Whole thread
CPU, cadence, callback and observer limits retain their existing budgets.
[Call-body boundaries](navigation-call-bodies.md)

Use the retained save and host bytes from the recorded capture, then invoke
the runner from an owned checkout. The example assumes those inputs are
materialized under the checkout's working directory.

```sh
python3 tools/run-navigation-scale.py \
  --main-root /path/to/main-checkout \
  --output working/tests/pacer-matrix \
  --report research/runtime/navigation-pacer-matrix.json \
  --seed-save working/replay/navigation.sav \
  --shell working/replay/mnm-qt-shell \
  --population 12 --group-size 2 --groups 1 --repeats 1 --call-bodies
```

Use the workstation's retention wrapper and storage reservation. The private
launcher uses a high-number display with the existing Xvfb ownership and
socket checks. It waits for the Load menu to report readiness and bounds the
wait for the loaded World counter at 120 seconds. A failed case preserves its
own report. The runner still attempts the remaining cases and the closing
control in call-body mode. The profiler
measures CPU on the engine thread. Outside-pacer CPU still includes rendering,
input and observer work. The control pair checks cross-process drift. The open
shuttle evaluates movement activity and bounded timing. Crowd recovery requires
a separate narrow-passage fixture with a repeatable blocking case.

## First attempts on the ARM/FEX workstation

The comparison did not qualify. Two low-number Xvfb sockets disappeared before
Wine admission. Both failed launches are retained. The dedicated high-number
display reached gameplay, but the old controller's first input-only control
averaged 8.87 updates/sec and the original arm reached its Load deadline.
The revised controller waited for menu readiness and gave the World counter
120 seconds to appear. [Failed setup and initial control](navigation-pacer-matrix03-20261125.json)

| Case in the revised block | Outcome | Advancing Hz | Whole engine-thread CPU ms/update |
| --- | --- | ---: | ---: |
| Opening input-only control | 520 advancing updates in 50.13 s | 10.37 | 73.52 |
| Original | Pause confirmation failed during fixture setup | — | — |
| Spread | Last route leg sent. The final wait and marker lacked acknowledgement before timeout | — | — |
| Yield | Unreached after the outer probe timeout | — | — |
| Closing input-only control | Unreached after the outer probe timeout | — | — |

The 10.37 Hz opening control already fails the 19 Hz floor. It uses the
original navigation path and input-only markers. The partial spread trace and
its input queue were retained when the owned processes stopped, without adding
an end marker. Both original and spread lack a qualified timing window. The
control drift and outside-pacer delta require measurements the block did not
collect. [Revised block](navigation-pacer-matrix04-20261125.json)
[Interrupted spread](navigation-pacer-matrix04-interrupted-spread.json)

The test pins the earlier host executable and save companions. The current
control DLL still matches its previously executed native and i386 checks.
The earlier near-20 Hz baseline and current input-only slowdown do not
isolate a cause. Focused Python checks cover active-window identity, complete
partitions, input matching and a CPU budget failure that total CPU alone
would miss. Retained v2 and v3 traces reproduce their earlier accepted
interval counts. [Checks and retained replays](navigation-pacer-matrix-checks-20261125.json)

The next live comparison requires a control that meets the 19 Hz floor and
reliable pause and marker acknowledgement. Narrow-passage recovery and higher
populations remain pending.

## Complete repeat on 2026-11-26

The controller allowed one second for the pause key to take effect before
checking for a stable counter. All five cases completed on the same twelve-actor
save. The save, host executable, controls DLL and configuration, controller,
fixture, prefix template and normalized gameplay inputs matched. Spread and
yield both qualified the open-route movement workload. The three active
windows contained 836, 754 and 863 complete call-body intervals with zero
exclusions. [Complete repeat](navigation-pacer-matrix05-20261126.json)

| Case | Advancing updates/sec | Whole thread CPU ms/update | CPU ms/update outside primary pacer |
| --- | ---: | ---: | ---: |
| Opening input-only control | 18.08 | 49.13 | — |
| Original | 17.16 | 52.58 | 50.07 |
| Spread | 15.51 | 54.67 | 53.52 |
| Yield | 17.69 | 51.38 | 48.91 |
| Closing input-only control | 16.20 | 55.61 | — |

The controls drifted by a 1.11587 cadence ratio and 6.48 ms/update of CPU.
These exceed their existing 1.02 and 0.5 ms/update limits. Both controls
were below 19 Hz. Spread's measured outside-pacer mean was 3.44 ms/update
higher than original and exceeded the 1 ms budget. Yield was 1.16 ms/update
lower in this block, with zero yield appends. The unstable controls prevent
causal navigation cost attribution. The wide CPU domain includes World
production, native rendering adapters, input and observer work. A change in
that number can reflect a change elsewhere in the engine even when the
navigation callback itself remains small.

The repeat has `success=true`, `matched_bindings=true` and
`performance_pass=false`. It qualifies the recording and movement workload
for these arms. Crowd recovery and larger populations remain pending.
[Current focused checks](navigation-pacer-matrix-checks02-20261126.json)
