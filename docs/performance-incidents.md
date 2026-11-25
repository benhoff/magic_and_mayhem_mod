# Performance incidents

The native player records bounded timing incidents by default. Open
**Performance** in the launcher, or press **Ctrl+Shift+P**, including from
fullscreen. **Ctrl+Shift+M** marks a moment to investigate. **Record incidents**
changes the next session's setting; its adjacent status describes the current
recorder. **Scenario…** labels the next session with a repeatable save/input
recipe. Neither control changes the current game's timing policy.

Browse saved incidents without starting Wine:

```sh
./tools/run-qt-shell.sh --performance
```

`MNM_PERFORMANCE_RECORDING=0 ./run-native.sh` disables recording. Disabled sessions
are recorded as disabled, not as incident-free successes. The SQLite store is
`working/performance/incidents.sqlite3`; `MNM_PERFORMANCE_DATABASE` selects another
local path. Stores from separate checkouts are independent unless an explicit
path selects the same database. The full native frame trace and replay recording
remain separate opt-in diagnostics; neither is enabled by this recorder.

## Navigation and interpretation

**Problems** groups episodes by screen, recent input category and observed timing
boundary. Select a problem to see occurrences across sessions, then select an
incident for its timing lanes and metadata. The incident's **Delivery state** tab summarizes retained source/GPU queue
occupancy, presentation-lease refusals and deadline blockage states. These are
correlated observations, not independent frame counts or root-cause assertions.
The **World processing** tab lists the twenty slowest retained synchronous owned
World updates, with their generation, native consumption total, producer
application, resource binding, scene submission and remaining native wall time.
Work counters show source records, visible draws, GL draws, uploaded bytes,
image-cache evictions and destination snapshot pixels for that update. Existing
phase timers/counters supply these observations; recording adds no pixel readback,
GPU completion wait or per-draw timer. Source decode/handoff occur upstream and
are excluded. The remaining span includes validation, assembly and presentation;
scene submission may include driver waits and does not establish GPU busy time.
Older recordings, idle/source-only polls and asynchronous delivery have no such
breakdown. Existing schema-1 windows remain readable; optional trailing columns
carry the new data without rewriting retained incidents.
The breakdown applies to newly launched player sessions. Reopening Performance
cannot add phase detail to an older recording.
Labels, status and notes are editable; split an occurrence into a new problem or merge groups when investigation warrants
it. Grouping is provisional. Pointer movement, clicks, directional keys and other
keys are input observations, not proof of camera movement or accepted game orders.
Known Qt menu screens supply context; original gameplay remains a generic viewport.
Browsing Performance is excluded from recording until the review windows close.

**Sessions** distinguishes completed, not-finalized, disabled and failed recording.
It shows producer queue drops and omitted episode summaries. A process crash may
leave a not-finalized row; the UI does not infer whether an unfinalized process is
still running. Refresh explicitly to see newly persisted data. Live status remains
available even if a database failure prevents writing its error into SQLite.

**Compare** joins full-session per-screen World-update, paint-gap and GUI-lateness
distributions, including healthy sessions with zero incidents. Histogram p95/p99
are bounds, not exact quantiles. Owner work, GUI lateness and paint cadence are
different measures and must not be added. Unmatched conditions, incomplete data,
uncommitted launch sources or absent/different scenario labels are descriptive
comparisons only. Identical labels attest only to the operator's scenario recipe;
they do not prove identical input or a causal gain. Repeat matched runs and confirm
with recording disabled before claiming a performance improvement. Saved C-IDs
retain result/metadata snapshots and investigation notes linked to the problem.

S-, I-, P- and C-prefixed stable IDs identify sessions, incidents, problems and
comparisons. Session metadata retains launch checkout revision/dirty state, exact
host executable SHA-256, machine/architecture/kernel, renderer, relevant capture
and rendering settings, scenario label and the original session directory.
The launch revision is not a reconstructed compiler-source receipt. Session
directories are references, not copied installations or promises of replay.

## Capture bounds

GUI/render producers enqueue scalar timing samples into an 8,192-entry bounded
queue. A dedicated consumer owns SQLite, compression, grouping and retention.
There is no producer disk I/O, screenshot, readback or live JSON serialization.
The recorder makes no original-process or wire-clock changes.

The recent-history ring retains up to five seconds or 8,192 samples. An incident
starts on an eligible owner turn over 33.334 ms, a completed-paint gap or GUI
heartbeat lateness of at least 50 ms, a manual marker, or a one-second bucket with
at least ten completed World updates and at least 20 percent over 16.667 ms.
Hidden/paused/cold World observations are excluded; GUI lateness covers the active
shell. Completed-paint gaps are not monitor scanout. Host wall spans include
driver/OS waits; stage proportions cannot establish GPU utilization or CPU stacks.

Further triggers within two seconds extend the episode. Recovery completion
requires a normal observation from the triggering timing stream after the quiet
window; elapsed time alone cannot mark a stalled stream recovered. Context changes and
shutdown can end it with recovery incomplete. Detail is capped at 8,192 rows;
long episodes continue aggregate accounting and report clipped detail. Queue
overflow clears continuity and is reported rather than blocking rendering.
Each problem/session retains detailed first, worst and most recent examples,
at most three; all episode summaries remain until the 4,096-per-session summary
limit, after which an omission counter increases. Counts describe merged episodes;
selected examples are not a statistical sample. Per-screen timing histograms
retain every accepted eligible measurement, including normal activity.

Observed delay unions the portions of triggering host intervals beyond 16.667 ms
within each episode, avoiding addition of overlapping GUI/owner intervals. It is
not missing simulation time or input latency. Extremely long/clipped episodes can
produce a lower bound. Separate episodes/contexts may still overlap; do not sum
groups to infer an exact fraction of total gameplay lost.

The database has a 256 MiB page limit and a truncated rollback journal. It never
silently deletes old sessions to make room. Full, unavailable or contended storage
stops recording with an error while gameplay continues. Existing repository disk
reserves still apply. Operational sample selection occurs during capture; once
incident data is consumed as accepted project evidence, preserve those exact
inputs through integration plus 14 days under the repository evidence lifecycle.

## Validation boundary

The fixture exercises an authored hour, healthy-run denominators, episode merging,
detail limits/clipping, explicit disabled recording, queue overflow, storage
failure, stalled-stream recovery, manual markers/review exclusion, detail integrity and actual Qt browsing
and saved comparisons. This is synthetic application validation. Actual-game
overhead, hour-long live capture, causal diagnoses, broader semantic action
markers and renderer replay acquisition remain separate validation/work.

The November23 recordings include native World consumption peaks near287ms.
Their timing windows lack this phase breakdown and source replay instructions;
they establish a symptom, not a root cause or a repaired stall. The added
diagnostics and authored resident/UI controls do not establish a performance gain.
