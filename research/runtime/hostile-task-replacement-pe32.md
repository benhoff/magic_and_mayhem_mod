# PE32 direct-root active-task replacement

Set `MNM_HOSTILE_TASK_REPLACEMENT=1` in the resident native-render game
launcher with full RTS controls. The opt-in is independent of the selector and
kind 6 hooks. Set `MNM_HOSTILE_TASK_REPLACEMENT_OBSERVE=1` to collect
`hostile-task-replacement.bin` on shutdown.

The pinned No-CD `0x423590` owner driver dispatches its selected type-0
proposal to `0x425a70` after the proposal sweep. The detour covers a present
active task owned by the same living hostile singleton in count mode. It uses
the original weighted exact-one check, strict normalized improvement
threshold, and strict progress threshold with a positive candidate. The
engine's `0x40a3b0` progress and `0x59bcc0` power routines supply the same
x87 inputs to the native decision.

An accepted proposal resumes at the original retirement and installation path
`0x425b45`. A rejected proposal resumes at the original sweep cleanup at
`0x425b9f`. Absent previous tasks and cases outside the guard execute the
original branch. The grouped proposal branches each have their own gate.
[Original behavior and evidence](owner-task-replanning.md)

The [isolated comparison](hostile-task-replacement-pe32-compare.json)
matched 4,096 paired decisions, including weighted and improvement
boundaries, a wrapping clock, and fallbacks. The original progress,
owner lookup and power routines ran in both arms. The fixture records
the continuation and the live replay exercises the engine continuations.

The [live replay](hostile-task-replacement-pe32-live.json) ran with
the original selector and the native kind 6 candidate, feature,
grouping, preparation and winner-save hooks.
The saved Griffin battle recorded 1 native replacements (0 completed, 1
improved, 0 below the progress threshold), 546 native retentions, 542
out-of-scope calls and 41 without a previous task. The game advanced 538
World updates and shut down normally.
Broader campaign equivalence and performance remain open.

[Combined-tree replay](hostile-task-replacement-pe32-combined-live.json)
The combined Griffin replay recorded 3 native replacements and 633 retentions in 579 World updates with normal shutdown. The tested PE32 DLL matches the feature replay exactly.
