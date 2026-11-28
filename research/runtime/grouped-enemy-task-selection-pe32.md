# Grouped and biased enemy task selection in PE32

The No-CD controls bridge uses the native count-mode selector for the three
`0x423590` calls to `0x4284e0`.

| Call site | Proposal |
| --- | --- |
| `0x423aba` | The current source, including a grouped root |
| `0x424390` | The temporary source for a split proposal |
| `0x4246a7` | A combined source for a merge proposal, which can supply a previous task, bias, and exact-one rejection |

Each call site checks its pinned instruction bytes before the adapter redirects
it. The adapter checks hostility using the first eligible member of the source
without advancing its cursor. During selection it uses the original source traversal,
evaluator preparation, candidate generation, and winner callbacks. Parentless
sources pay the original one-unit debit at sweep reset. Parented sources skip
that debit.

The selector applies the previous-task filter to the raw candidate using the
engine’s progress and power routines. It then applies exact-one rejection and
bias. The biased score is stored as binary32, while maximum and weighted ranking
use the original x87 intermediate. The code preserves the strategic RNG, tie
order, and pending evaluator across count-budget slices.

Use `MNM_RTS_CONTROLS=1 MNM_ENEMY_TASK_SELECTION=1 ./run-native.sh`.
The existing observation flag and counter format also cover the grouped calls.
Timed budgets, unsupported x87 modes, and ineligible sources forward to the
original selector. The engine applies the chosen task and any topology change.

The isolated i386 fixture and the packaged DLL in Wine each matched 10,775
paired calls across 2,048 cases. The calls included 2,691 current-source
slices, 4,050 split-proposal slices, and 4,034 merge-proposal slices. The
packaged DLL recorded 8,474 native calls and 2,301 forwards. Each comparison
checked return values, original source cursors, chooser and evaluator bytes,
callback order, budgets, strategic RNG, x87 stack depth and control word, and
LastError. The fixture supplied evaluator and progress owner lookup callbacks.
Campaign execution and performance remain unverified.
[Original and release comparison](grouped-enemy-task-selection-pe32-wine.json)

The synthetic controls test passed 168 checks, including incompatible call
bytes and injected instruction-cache failure at each of the three sites.
The direct selector, active-task replacement, task retirement, and kind 8
and kind 9 candidate controls matched their accepted results.
[Installer checks](grouped-enemy-task-selection-pe32-adapter-guard.json)
[Direct selector regression](grouped-enemy-task-selection-pe32-direct-regression.json)
[Replacement regression](grouped-enemy-task-selection-pe32-task-replacement-regression.json)
[Retirement regression](grouped-enemy-task-selection-pe32-task-retirement-regression.json)
[Kind 8 and kind 9 regression](grouped-enemy-task-selection-pe32-wizard-regression.json)
