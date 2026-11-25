# Delayed creature type title

The native Qt player shows a compact, 12-logical-pixel type title beside the
cursor after one second over the same living creature belonging to another
owner. This includes enemies and other non-player owners; it does not classify
diplomacy. The text is the creature type, such as Zombie or Redcap. Wizard
variants share the title Wizard. The label accepts no input and stays inside the
viewport. Leaving, clicking, scrolling, changing creature/camera, opening a menu,
losing window activation or missing current hit publication cancels the dwell.

This is intentional host presentation policy. The existing guarded NoCD World
wrapper at 0046afc0 publishes a read-only hit snapshot after its original call.
Existing hit class 006a5134 must be 2 and pointer 00656600 must identify an exact
live slot in the pool at 006def58/5c (stride e4b). Slot identity, active +4,
type +a8, health +e4 and owner +174 are checked. Local owner is 00644520.
Camera 00689930 supplies current input +91/+95, viewport +11..1d and camera
orientation/position +31/+39/+3d/+41. Modes above 1 and modal/transition state
are excluded. These reuse the bounded fields in the existing RTS-selection,
actor-latch and HUD observations; this adds no recovered whole-function claim.

The optional 64-byte, version-1 `<menu-channel>.hover` sidecar contains numeric
fields and a seqlock. It carries no pointers or C++ layouts. The session owns the
mapping and provides semantic data to the widget. The widget additionally checks
the actual cursor against the scaled image coordinate and requires publications
within 250 ms. A pool epoch describes changes of numeric pool base, not actor
allocation generations. Each stopped/restarted session closes/recreates its own
mapping. Original simulation, orders and selection receive no writes.

Type indices follow the installed packed `CFG/Encrypted/creature.cfg` title
annotations (0..26); display spelling is authored presentation policy. Type 27
has no supported title. No hidden actor search or screen-distance picking is
introduced. Original hit visibility and same-slot reuse retain their existing
boundaries; a live campaign, Quick Battle, allied/neutral cases and hardware
appearance have not been validated by synthetic controls.

`tools/test-creature-hover.py --build BUILD --output NEW_WORKING_PATH --report
research/runtime/creature-hover-title-20261125/validation-NN.json` records tests
through the SQLite evidence writer. The private i386 address-space fixture
checks accepted/refused hits and verifies zero writes to the synthetic game
address space. Qt controls at normal/fractional DPI exercise delay, same-type
target changes, stale/resumed data, cursor mismatch, no-hit, click dismissal,
small size and transparent input, alongside existing viewport regressions.
PE32 compilation checks the real observer integration. These checks establish
synthetic host behavior only; live game and original pixel equivalence remain
pending. Existing behavior/evidence identities keep their historical limits.
