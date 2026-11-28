# PE32 friendly split and merge commit

Enable `MNM_FRIENDLY_SOURCE_COMMIT=1` with full RTS controls in a
native-rendered, resident No-CD campaign. The option installs two guarded
commit hooks inside `0x423590`. Proposal search, scoring, eligibility
and the decision to replace an existing task run in the original planner.

- **Split at `0x424a8a`.** Retire the previous task, collect the
  zero-mask leaves in traversal order, detach them into a new managed
  group, install the winning task on the retained source and register
  the remainder with the planning queues.
- **Merge at `0x424e17`.** Retire tasks on the selected source and its
  partner in that order. Remove the partner from the three pending deques
  and pending root work. Use an existing group when available, or build
  a new group for two leaves, and install the winning task on that group.
  Rebase occupied child cursors when a vector moves.

The hooks keep the engine's traversal, allocation, task maps, training
release, task installation and cleanup services. The original epilogue
resets the planner and destroys its scratch vector. Underlying queue
admission and the active-task replacement hook have independent opt-ins.

Set `MNM_FRIENDLY_SOURCE_COMMIT_OBSERVE=1` to record commit, forwarding,
retirement and allocation counters when the DLL shuts down.
[Original source topology](owner-source-lifecycle.md)

The isolated fixture and packaged DLL loaded in Wine each matched the
original across 1,024 paired planner calls. The release DLL recorded
427 native splits, 413 native merges and 105 forwarded commits. The
original planner rejected 79 proposals before either commit hook.
The fixture checked packed topology, queue and cursor state, task
retirement and training callback order, allocator traffic, x87 state
and Win32 LastError. It supplied task-side recorders and an arena
allocator. Campaign execution and performance remain unverified.
[Original comparison](friendly-source-commit-pe32-compare.json)
[Release Wine comparison](friendly-source-commit-pe32-wine.json)
[Source-queue regression](friendly-source-commit-pe32-source-queue-regression.json)

The combined tree repeated the same 1,024 paired calls with the packaged
DLL. The incoming World ACK change passed its three retained World
snapshot queue fixtures and the legacy ACK controls on that tree.
[Combined Wine comparison](friendly-source-commit-pe32-combined-wine.json)
[Combined host checks](friendly-source-commit-pe32-combined-host.json)
