# Early retirement of ARM jitter capture streams

On 2026-11-29, the user approved early retirement of the six ARM jitter
recordings listed below. The integration was observed on 2026-11-27 at
16:09:01 UTC, with an ordinary retention window ending on 2026-12-11. The
[retirement record](jitter-raw-retirement-20261129.json)
binds the 18 viewport, export, and command streams by SHA-256 and records the
consumer review, historical results, and capture procedure. Together the files
occupy 927,805,440 bytes of file allocation before removal.

| Trial | Historical result |
| --- | --- |
| `jitter-prepared-capture` and `jitter-retained-capture` | Longer runs refused the recording queue budget. |
| `jitter-prepared-capture-small` and `jitter-prepared-capture-dpr1` | The existing guarded Hermes dismissal failed in the scaled-input runs. |
| `jitter-prepared-short` | The completed capture passed 33 unchanged World/UI comparisons. |
| `jitter-retained-short` | The completed capture passed 16 unchanged World/UI comparisons. |

This declaration covers raw-input custody for `ARMJIT12.image-reuse01`, `NR.native-retained-world-image`, and `NP.arm-independent-frame-delivery`. The retirement ends exact replay and pixel reanalysis of those streams. A new
comparison requires a fresh acquisition. The local observation SQLite database
passed its integrity check and retains the successful analyses, negative trial
records, and fixture and launcher controls. The archived aggregate summary's
exact payload was already unavailable at review. Its reference and registered
result remain recorded. The archive retains the tested executables, harness
versions, launch observations, configuration, and other recordings.
