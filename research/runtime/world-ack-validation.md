# World ACK descriptor validation

The native host checks the World request's descriptor table directly in the
already-acquired request bytes. The validated record count determines the
descriptor vector's capacity. A bounded backend table selects the accepted
entry addresses. The Linux ARM64 CRC path combines the existing canonical
little-endian header with the checked payload CRC without a temporary buffer.
Other hosts use the same existing checksum implementation.

Handoff preparation collects checkpoint oracles while inspecting the records.
It normalizes earlier checkpoints through the entry boundary on the owned
path. The descriptor, payload, AX, ownership, queue closure and actual
original return checks continue to apply to both descriptor versions.

An isolated thread-CPU profile of three captured first Worlds measured
about 0.97 ms inside version 5 descriptor validation and 0.02 ms in the
final queue check. The paired same-process comparison checks both versions
of each packet against the previous handoff. Each packet contained 3,732
draw descriptors. Version 5 median handoff CPU dropped by 0.032–0.034 ms.
Version 6 dropped by 0.053–0.055 ms. Ordered operations, payloads, descriptors
and checkpoint fields matched. The native channel controls exercised mixed
descriptor versions, refused corrupt descriptors, and verified the ordered
imports and original-return protocol. The timing starts after decode and
excludes engine wake and end-to-end cadence.

[Measured phases, paired comparison and reproduction inputs](world-ack-validation-controls-final-20261128.json)

The rebuilt production host ran the 12-creature save and verified 385
original returns. Its last sampled status counted 384 imports and one
pending import. A released slot retained the version 6 request for World
393. The live replay checks normal acknowledgement and return on this
route. Terminal drainage and live speedup remain outside the result.
[Live acceptance witness](world-ack-validation-acceptance-20261128.json)

The combined base rebuilt the host byte for byte and passed the three
retained packet controls again. The added opt-in source queue paths are
disabled by the recorded profiling route. [Combined check](world-ack-validation-combined-20261128.json)
