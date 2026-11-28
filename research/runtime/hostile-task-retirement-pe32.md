# PE32 active task retirement

Set `MNM_HOSTILE_TASK_RETIREMENT=1` in a resident native-rendered No-CD
campaign with full RTS controls. Set `MNM_HOSTILE_TASK_RETIREMENT_OBSERVE=1`
to record retained, progress, expiry, completion, forced and forwarded
decisions in `hostile-task-retirement.bin` at shutdown.

The detour starts at `0x428b64` inside `0x428b40`. It reads the common
installed-task fields while the engine walks the active task map. It
admits count-mode World calls under the game's supported x87 control
word. Other contexts use the original instructions.

- For an enabled source with a task value below one, compare the original
  age-adjusted progress with the retirement threshold. The original
  progress getter and power helper retain the packed x87 arithmetic.
- Honor forced retirement when the brain's flag is set and the global
  inhibit is clear.
- Compare the signed owner clock with the deadline. Only this branch calls
  the task's original expiry virtual.
- Check the execution-result byte at `task+0x14` for completion. The
  replacement flag at `task+0x15` has its own lifecycle.

The engine advances the iterator, applies training feedback, erases the
active and pending map entries, unbinds the source, requeues eligible
sources, and destroys and releases the retired task.
[Original scheduler contract](owner-task-scheduler.md)

The isolated i386 comparison matched 1,024 sweeps with 4,096 decisions.
It used real engine map insertion, iteration and erasure. The fixture
recorded the expiry, feedback, requeue, teardown and release calls in
order and compared the packed task, map and source cursor state. It
covered grouped and singleton sources, clock boundaries, all retirement
reasons, retained tasks and 512 original forwards.
[Comparison report](hostile-task-retirement-pe32-compare.json)

The Griffin replay recorded 1617 retained tasks, 0 progress retirements,
69 expiries, 3 completions, 0 forced retirements and 0 original forwards
over 726 World updates. The game shut down normally.
[Saved Griffin replay](hostile-task-retirement-pe32-live.json)
