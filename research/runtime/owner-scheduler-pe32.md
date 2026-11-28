# PE32 owner scheduling

Set `MNM_OWNER_SCHEDULER=1` in a resident native-rendered No-CD campaign
with full RTS controls. Set `MNM_OWNER_SCHEDULER_OBSERVE=1` to write
scheduler counts to `owner-scheduler.bin` on normal shutdown.

The detour starts at `0x415c9c` inside `0x415c40`. The engine has already
advanced the owner clock, marked observations, run brain 1's preplanning
checks and honored the brain-disable flags. The PE32 stage admits the
two original brain families in count mode.

- Split the allocation into planning and execution budgets. Planning
  receives integer division by two. Execution receives the remainder
  of the original allocation, independent of planning use.
- Process the general, wizard, other and root planning queues from
  their tails in that order. A general entry with an installed task
  is removed without a planning call. Other entries get a planning
  call before the budget check. When a call spends its last unit,
  retain its phase and source for the next slice.
- Reuse pending roots across slices and refill from the source manager
  when required. Preserve the engine's deque-block release points.
  After a resumed plan finishes, restore its snapshot and run retirement,
  source maintenance, snapshot refresh and perception in original order
  before the next planning item.
- Refill the pending execution map from the installed map when empty
  or reset. Walk the original map order while the execution budget is
  positive. Skip expired, completed or unavailable tasks and remove
  each visited entry. Keep the unvisited remainder for the next slice.
  Write the inverted body result to task byte `+0x14`.

The engine owns retirement, perception, maintenance, snapshots, planning
and task bodies. Timed scheduler modes follow the original function.
[Original scheduler contract](owner-task-scheduler.md)

The isolated i386 comparison matched 4,608 calls in 192 episodes.
It checked both brain families, disabled slices, signed and odd allocations,
all queue classes, deque-block boundaries and raw pending state. Real engine
map copying, erasure, retirement and source traversal ran with supplied
planning, body, perception, snapshot and allocator endpoints.
[Comparison report](owner-scheduler-pe32-compare.json)

The Griffin replay recorded 1830 scheduler slices, 2999 planning calls, 78
completed resumes, 2550 task-body calls and 1008 retirement passes over
868 World updates. It recorded 260 skipped pending entries, 1280
execution-map refills and 0 original forwards. The game shut down
normally.
[Saved Griffin replay](owner-scheduler-pe32-live.json)
