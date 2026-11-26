#pragma once
/* LE DWORD query contract, same engine-thread observation only. Never actor
 * pointers/object layouts. Slot-reset counters do NOT imply activation coverage.
 * 0..3 magic/version/bytes;4 ready;5 session;6 ownerThread;7 pool token;
 * 8 tick;9 capacity;10 activeBound;11..15zero;16..271reset counters. */
#define MNM_RTS_IDENTITY_WORDS 272u
#define MNM_RTS_IDENTITY_BYTES (MNM_RTS_IDENTITY_WORDS*4u)
#define MNM_RTS_IDENTITY_MAGIC0 0x494d4e4du
#define MNM_RTS_IDENTITY_MAGIC1 0x31304452u
