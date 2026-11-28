# PE32 installed-task target refresh

Enable `MNM_TASK_TARGET_REFRESH=1` in a resident native-rendered No-CD
campaign with full RTS controls. Set `MNM_TASK_TARGET_REFRESH_OBSERVE=1`
to write refresh counters to `task-target-refresh.bin` on normal shutdown.

The detour at `0x407c10` covers the World with a valid owner row and positive
map extents. The original activity reset and traversal helpers preserve
cursor state and target visitation order. The refresh reads signed memory
keys from the observing owner's row and compares the mark to the current
task tick.

- A missing or stale sighting clears activity and leaves the stored alias
  intact without reading it. The task can continue using its saved center.
- A current sighting binds the leaf to the live pool slot. Dead or allied
  targets clear activity. Living hostile targets set activity to 3.
- The living hostile targets update the root center in traversal order.
  Each step divides the signed raw coordinate difference by the number
  of accepted targets and truncates toward zero. X and Y then wrap to
  their map extents. Z uses the same running average without wrapping.

The original body handles other contexts. The original task and observation
systems keep ownership of the source tree, memory rows and live actors.
The entry is shared by four original task callers at `0x432a18`,
`0x433de8`, `0x435d00` and `0x43d5e2`. The optional PE32 melee task
body also calls this entry. [Original source ownership](borrowed-alias-consumers-20261023.md)


The isolated i386 comparison matched all 3,072 calls. It compared the
usable result and every packed source byte after each refresh. Singleton,
empty and nested groups exercised all eight owner rows, signed keys,
stale/missing aliases, reacquisition, occupied cursor slots, dead/allied
targets and the center arithmetic. A protected page backed expired aliases.
[Original comparison](task-target-refresh-pe32-compare.json)

The saved Griffin replay recorded 423 native target refreshes and 423
center updates, resolving 986 living hostile sightings across 863 World
updates. It also recorded 70 stale and 0 missing sightings. Native owner
scheduling and creature-memory updates ran, and the game shut down
normally.
[Saved Griffin replay](task-target-refresh-pe32-validated-live.json)

Combined candidate. The saved Griffin replay recorded 423 native target
refreshes and 423 center updates, resolving 986 living hostile sightings
across 869 World updates. It also recorded 70 stale and 0 missing
sightings. Native owner scheduling and creature-memory updates ran, and
the game shut down normally.
[Saved Griffin replay](task-target-refresh-pe32-combined-live.json)
