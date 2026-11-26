# Paired campaign check for large melee creatures

One saved native campaign encounter was run twice with ordinary right-click
Attack orders. Five 2×2 creatures in slots 1, 5, 9, 11 and 22 targeted hostile
slot 2. The baseline used the original combat route arguments. The second
run enabled the approach planner for all five selected creatures. Both runs
used the same save bytes, No-CD build, host and PE32 adapters. Crowd spreading,
idle yielding and completed Move hold were disabled for both attacks.

The baseline accepted Attack at World tick 17414 and the planner run at
17406. The latest matching pre-attack observation was within ten ticks of
each order. Every captured start field matched except slot 11's fine
position. It occupied the same standing cell in both runs. The planner kept
slot 9's standing footprint and supplied a separate approach to
`(77, 24, 6)` for slot 11 five ticks after Attack. The original route call
returned ready with four waypoints. This was the sole applied approach in
the five-slot session.

| Observed metric | First 32 ticks, off | First 32 ticks, on | First 360 ticks, off | First 360 ticks, on |
| --- | ---: | ---: | ---: | ---: |
| Active attacker samples with a preceding trace frame | 155 | 155 | 1513 | 1513 |
| Adjacent stationary-target attacker comparisons | 155 | 155 | 1513 | 1469 |
| Chosen approach destination changes | 1 | 1 | 1 | 1 |
| Movement destination changes | 3 | 3 | 7 | 4 |
| Route-cursor resets | 2 | 2 | 13 | 13 |
| Next-route footprint contacts with selected allies | 0 | 0 | 3 | 3 |
| Attributed melee hits after the first post-Attack sample | 1 | 1 | 14 | 15 |

The shorter window matched on all counts. The longer planner arm had fewer
observed movement destination changes across a slightly smaller number of
stationary-target comparisons. Both longer windows had the same reset and
contact counts. Slots 9 and 11 landed hits in both. A footprint contact
describes the sampled next waypoint and the ally's observed position. The
counters do not resolve original collision decisions, changes between
samples, or elapsed performance.

This pair records one encounter and one applied approach. The small
difference at the start, plus the one-run-per-arm sample, limits causal
interpretation. Combat approaches retain explicit opt-in. Moving enemies,
multiple simultaneous applied approaches, and repeatability remain open.
[Paired campaign report](combat-cohort-comparison-paired-20261126.json)

The analyzer uses the original accepted Attack as the alignment point. Its
inputs are the acquisition and ordinary-input reports for each arm, whose
paths are in the paired campaign report. It verifies the recorded artifact
hashes before decoding and writes the comparison to the SQLite evidence
store. [Analyzer](../../tools/compare-combat-cohort-play.py)
