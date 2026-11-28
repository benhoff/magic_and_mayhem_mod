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

## ARM64 sprite payload CRC

The native validator uses three 512-byte CRC-32C lanes for sprite payloads
from 1,536 to 6,143 bytes. It combines the lanes with the reflected
Castagnoli advance across 512 bytes. Smaller and larger payloads use the
existing CRC routine. The wire format, descriptor versions, source binding,
AX and ordered return checks are unchanged.

The portable reference agrees at 13 payload lengths around the block
boundaries. Both descriptor versions produce identical ordered handoffs
across three retained Worlds, each with 3,732 draw descriptors. The
resident queue checks also pass for each fixture.
[Focused controls](world-handoff-payload-crc-controls-20261128.json)

The 18-creature replay alternates the two checksum implementations in
balanced eight-World blocks with version 6 active throughout. The table
uses 483 updates without callback timers.

| Per World | Previous | Parallel payload CRC |
| --- | ---: | ---: |
| Mean handoff thread CPU | 1.21 ms | 0.96 ms |
| Mean handoff elapsed | 1.26 ms | 1.02 ms |
| Handoff elapsed p95 | 2.94 ms | 2.12 ms |
| Mean measured host work before ACK | 3.31 ms | 3.15 ms |
| Median queue-entry-to-queue-entry time | 49.94 ms | 49.98 ms |

The renderer verified 1,043 returns and ordered imports. The report writer
failed after capture, so the analysis checks the retained guest trace,
host timestamps, and input receipts directly. The performance result
covers the handoff on this workload. Whole-loop cadence improvement and
normal Quit remain open.
[Paired live analysis](world-handoff-payload-crc-analysis-20261128.json).
