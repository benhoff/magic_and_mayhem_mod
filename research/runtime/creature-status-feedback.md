# Creature retreat and return feedback

Intentional native presentation policy `HOST.creature-status-feedback` adds a small
badge over each on-screen living owned creature in a recognized autonomous state.
It changes no orders, targeting rules, simulation time, health, ownership or balance.
No external image assets are required: QPainter draws the native shapes and text.

## States and original boundary

Pinned No-CD SHA-256 `40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168`,
actor behavior `+5ec` must equal11 and substate `+684` must equal2,6 or7.
These are the existing [autonomous dispatch](creature-autonomy.md) projections:
`51c510` substate2 local retreat (`51c880`),6 local escape (`51d200`),7 home return.
This is observation of current state, not a new recovered cause-history contract.
Pool/owner/health/type/fine-position checks and guarded original projection4f80f0
come from [order-line observation](creature-order-lines.md). Substate joins the
full before/after actor-field comparison, so a mid-projection state change clears
both kinds of metadata. No game pointer leaves the scene owner thread.

| Observed state | Badge | Selected or badge-hover label |
| --- | --- | --- |
| Retreat2 | Amber split shield | Retreating; optionally Retreating from TYPE |
| Escape6 | Amber split shield | Escaping danger |
| Return7 | Neutral blue-gray curved return arrow | Returning to position |

A target type is included only for a distinct living valid target slot, with the
existing foreign-target visibility gate. It describes the current target reference,
not a confirmed fear cause. Unsupported/idle/attack/stun states produce no badge.
There is no Afraid label: substate2 can arise from multiple decision paths.

Badges are independent of selection and ownership colors, with a dark backing
and distinct geometry. Selecting a creature or hovering its badge reveals text.
They are clipped to the World image, excluded for offscreen anchors and positioned
32 source pixels above the projected anchor with edge containment. Actual sprite
head/occlusion bounds remain unvalidated. Badges stay per creature even when the
movement/attack/follow lines are grouped by shared order destination.

One650ms size pulse (maximum15percent expansion) plays when an observed slot/type/
state enters the displayed snapshot. Then it stays steady. The timer stops after
the pulse and does not expire metadata. Camera/frame changes preserve an ongoing
state's pulse time; session changes and cleared states reset it. The bounded map
contains only current statuses (maximum256); no unbounded state history is kept.
This is an observed-state decoration, not allocation-generation or simulation time.
A same-type slot recycled into the same state between observations can miss a pulse.
Mouse events pass through unchanged; selected text supplies a hover alternative.

## V3 wire and image ownership

`protocols/include/mnm/order_lines_v3.h` replaces the current `.orders` producer/
consumer format with version3,232000bytes. Root16 DWORDs and16 slots retain the
same uint64 generation/nonce identity; frame40-word header retains V2 fields0..32,
adds status count33 and reserves34..39.256 six-word order rows start40, followed
by256 eight-word status rows at1576. Rows carry slot+1,status kind,projected X/Y,
selected0/1,type0..26,target-type+1(or0),reserved0. Unused rows/reserved words are
zero; duplicate/status-order slot collisions, invalid fields and V1/V2 refuse.
Old header files and evidence remain historical, with no fallback or relabeling.
The existing numeric `MenuOrderLinesFrameV2` export ABI is unchanged: its name
versions the scene callback signature, independently of the sidecar data format.

The render worker captures validated order and status values together in one
immutable snapshot at completed PRESENT. Existing image leases/GUI pickup deliver
that snapshot before the image presentation callback. Held frames/ring overwrite
retain badges; new missing/empty/unidentified/mismatched frames and inactive menu/
media/session hide or clear them. Paint never queries a live ring or game state.

## Bounded validation

[Retreat feedback result](creature-retreat-feedback-20261125.json) binds the final
sources/claims to synthetic i386 observer execution, actual OpenGL/raster and
normal/fractional-DPI viewport controls, worker two-lease status handoff, existing
idle/startup regressions and native/Menu/Scene builds. The existing producer
`tools/test-order-lines.py --build OWNED_BUILD --output NEW_WORKING_DIRECTORY
--report NEW_RESEARCH_REPORT` retains logs, a selected-badge preview and tested
executables in SQLite. No original game is launched by this suite.

The tests cover all recognized states, selected/unselected rows, hidden target
redaction, dead/foreign actor omission, max256, mid-projection substate change,
wire refusal, badge/text pixels, label semantics, one pulse then steady pixels,
hover pass-through, frame/camera synchronization, ring reuse and missing-frame
clearing. Live sprite alignment, complete visibility/occlusion, naturally occurring
fear causes and original-gameplay behavior remain separate boundaries.

## Combined input-policy review

Main advanced to281c1149 with configured Stop/WASD reservations and a retained
navigation checkpoint. Its input changes are disjoint from badge observation and
presentation. Whole accounting records/ledger tails are reconciled without
rewriting earlier evidence. Combined validation dependencies explicitly include
the incoming input policy, forwarding/state/window sources, input wire headers
and actual Qt input fixture. [Combined result](creature-retreat-feedback-combined-final-20261125.json)
rebuilds/runs the badge suite plus normal/fractional-DPI targeted input regressions.
Very small World rectangles omit badges safely instead of clamping into inverted
icon bounds. No new live keyboard/gameplay, crowd navigation or fear-cause claim.

The initial combined result passed before a final repaint guard. Mouse movement
now requests an overlay repaint only while the current snapshot contains status
rows; it never adds an idle hover repaint loop when none exist. The final combined
result repeats all bounded controls on those bytes. The earlier combined report
keeps its own hashes and the pre-guard overlay source is retained as
`creature-retreat-feedback-combined-before-hover-guard-source.bin`; it supplies
no current-code validation credit after that edit.
