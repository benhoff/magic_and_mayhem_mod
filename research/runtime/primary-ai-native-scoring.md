# Native quadratic scoring in the primary AI planner

On the pinned No-CD build, `MNM_RTS_CONTROLS=1 MNM_PRIMARY_AI_NATIVE=1 ./run-native.sh` requests
native ARM64 scoring for budgeted primary-owner planning in the resident player.
`MNM_PRIMARY_AI_NATIVE=shadow` computes host results and compares them with the
original arithmetic throughout the session. Both modes use the ordinary game
input, renderer and pacing policies.

The PE32 adapter verifies the original primary planner's entry at `0x46b5be`,
its return at `0x46b5d3`, and the transition to task execution at `0x41639d`.
It confines the handoff to the original notional-budget planning call. Inside
`0x4766b0`, the original evaluator prepares activations and selects a model
layer. The hook at `0x4769f9` verifies the row table and copies the activation
vector and full coefficient matrix to a versioned shared file. One request
covers the entire layer. The worker returns the final score bits and a
precision indicator. PE32 retains feature generation, normalization, persistent
planner state, RNG, task decisions, task installation and execution.

The worker executes the same ordered binary64 operations and stores a binary32
score after each term. The first 32 supported layers in apply mode compare the
final score bits and all six sticky x87 flags against the original loop. The
hook calibrates the precision flag in the guest's masked 53-bit arithmetic
mode. It commits the score and reproduces the original row-loop register
endpoints before continuing through `0x476a15`. The [versioned wire](../../protocols/include/mnm/ai_energy_v1.h)
carries a single request/reply ordinal, a bounded dimension and numeric values.

A worker startup failure, unsupported operands, a guarded-byte mismatch or an
incompatible guest arithmetic mode uses the existing scorer. An arithmetic mismatch latches the session
to the existing scorer. A 500 µs response timeout uses the existing scorer
for the rest of that planning slice. Later slices can submit fresh work once
the worker releases the buffer for the discarded request. Host scoring stays opt-in while its
transport cost is compared with the current [in-process SSE2 path](navigation-call-bodies.md#campaign-inference-acceleration-on-arm64-fex).

## Apple M1 replay

The guarded four-owner Celtic Forest Two replay completed 1,133
verified Worlds, 9 accepted player summons and
125 cross-owner melee returns in its measured window.
It matched 32 complete original x87 layers, applied
1,257 native layer scores and recorded 0 disagreements.
There were 66 response timeouts. A controlled pause of the owned
worker left request 101 outstanding with 64
applications. After the worker resumed, request 104 had
advanced and the application count reached 67. The original
game files verified before and after the replay.

The focused checks cover 20 exact native layers across five dimensions, operand
and shape refusals, 2,048 i386 row comparisons under FEX, and the existing
launch and early-update controls. The replay used a bounded diagnostic close.
[Timing and recovery observation](native-primary-ai-20261201.json) ·
[Replay inputs and exact binaries](native-primary-ai-20261201-inputs.bin).

An earlier live acquisition matched all 32 startup layers and applied 607
native scores before its first response timeout latched the local scorer. The
recovery change allows later original planning slices to request a fresh score.
[Earlier cutover evidence](native-primary-ai-before-recovery-20261201.json).
