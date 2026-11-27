#pragma once
/* LE DWORD query contract, same engine-thread observation only. Never actor
 * pointers/object layouts. Slot-reset counters do NOT imply activation coverage.
 * 0..3 magic/version/bytes;4 ready;5 session;6 ownerThread;7 pool token;
 * 8 tick;9 capacity;10 activeBound;11..15zero;16..271reset counters. */
#define MNM_RTS_IDENTITY_WORDS 272u
#define MNM_RTS_IDENTITY_BYTES (MNM_RTS_IDENTITY_WORDS*4u)
#define MNM_RTS_IDENTITY_MAGIC0 0x494d4e4du
#define MNM_RTS_IDENTITY_MAGIC1 0x31304452u

/* Optional same-thread PE32 command observation between the RTS and Menu
 * adapters. Both command records are borrowed for the duration of the call.
 * A non-null second record is a verified rewrite of an already queued Move. */
#define MNM_COMBAT_CROWD_ENV "MNM_COMBAT_CROWD_HANDOFF"
#define MNM_COMBAT_SUBMIT_OWNER "RtsCombatSubmitOwnerV1"
#define MNM_COMBAT_ORDER_OBSERVER "MenuCombatOrderObserveV1"
/* Borrow one verified original idle-yield Move append, outside click capture. */
#define MNM_COMBAT_YIELD_OBSERVER "MenuCombatYieldMoveV1"
/* Bracket the synchronous original Region handler for one ordinary World
 * right press. The receiver can associate submissions with that one click. */
#define MNM_COMBAT_ATTACK_CLICK "MenuCombatAttackClickV1"
