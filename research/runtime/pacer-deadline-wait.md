# Guarded 50 ms pacer wait

The original No-CD loop at `0x4e3f89` calls the clock through ESI, subtracts
the previous tick stored at `0x6e8100`, compares unsigned elapsed time with
EDI, and loops while elapsed time is below the period. This loop contains
clock polling. The enclosing pacer call also includes bookkeeping and other
paths. Every original instruction in that function remains executable. The
[existing pacer guard research](native-portrait-rendering.md) supplies the
original build and clock-loop mapping.

The optional `MNM_CAMPAIGN_PACER_DEADLINE=1` policy runs only at the clock
return PC `0x4e3f8b` on the active resident route with an EDI period of
50 ms. A PE32 entry reads the actual return PC and EDI before entering C.
If the game's current deadline is more than 3 ms away, the clock adapter
sleeps for the remaining time minus 3 ms. It then reads the configured
real clock again and returns its actual result with the original LastError
contract. The original comparison still decides whether to loop.

The existing byte guards bind the indirect clock import and the complete
wait-loop instructions. The optional mode also checks the pacer entry and
final clock call, the previous-tick extent and the fine clock's actual
uptime epoch. A bounded versioned session file supplies the experimental
arm and the accumulated sleeps, requested sleep time, and 50 ms clock
commits. Sleep0 mode is a separate experiment. The default uses polling.

## Paired live result

[The corrected saved-battle run](pacer-deadline-abba02-20261126.json) uses
one No-CD process, the same host and seed in every arm, both guarded code
paths, and a fixed twelve-actor sampled population. The exact PE32 DLL
matches the staged build and focused control hash. Reanalysis of the
retained trace and controller database reproduces every reported value.

| Arm | Pacer CPU ms/update | CPU outside pacer ms/update | Advancing Hz | Update wall p95 ms | Intervals over 51 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Poll | 12.90 | 29.68 | 19.34 | 57.15 | 31 / 241 |
| Deadline | 1.79 | 31.79 | 19.56 | 57.26 | 45 / 243 |
| Deadline | 2.18 | 32.84 | 19.69 | 57.37 | 33 / 245 |
| Poll | 10.83 | 31.40 | 19.99 | 50.70 | 8 / 248 |

Mean pacer CPU fell from 11.86 to 1.99 ms per update. Total engine-thread
CPU over the marked epochs averaged 42.47 versus 34.14 ms per update.
The two sleep epochs counted 374 sleep calls. The polling arms counted zero sleeps. The 50 ms
period witnesses and accepted-update counters agree within their
marker boundary allowance. This measures the CPU cost of the
enclosing pacer call with this route.

Cadence remained near 20 Hz and the largest epoch p95 rose from 57.15
to 57.37 ms, within the comparison's 1 ms tolerance. The matched
polling epochs have different tails. Pooling both epochs in each
arm, intervals over 50 ms were 255/489 with polling and 264/488 with
sleeping. Intervals over 51 ms were 39/489 and 78/488. The heavier
observed tail and control drift keep this route opt-in. Longer runs,
dense scenes, diverse machines and scheduling conditions remain
outside this comparison.

## Controls and reproduction

The [PE32 policy controls](pacer-deadline-controls-20261126.json) exercise
near- and past-deadline cases, a different period, natural DWORD wrap, and
the second real clock read and LastError after a sleep. The existing
caller, byte-anchor and original-clock controls also pass.

The [first live trace](pacer-deadline-abba01-20261126.json) retained actual
guarded sleep counters and four controller epochs. Its controller omitted
F12 stage activation and therefore supplied no valid pacer CPU partitions.

Use the private navigation harness with `--arm original --profile-stages
--pacer-deadline`, the retained host from the World reply route and
`tools/world-queue-controller.py` with
`tests/fixtures/navigation-active-route.json`. It uses the exact saved
battle and signalled World replies, starts the v3 accepted-update and
call-body counters, then runs poll, sleep, sleep and poll epochs in one
process. F11 brackets each epoch. Each epoch applies the same two
ground orders. The dense World probe is disabled. Verify accepted engine
cadence, 50 ms and 51 ms interval counts, p95 wall time and CPU inside
and outside the primary pacer using the retained trace and actual control
counters.
