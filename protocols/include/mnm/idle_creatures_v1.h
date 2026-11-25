#ifndef MNM_IDLE_CREATURES_V1_H
#define MNM_IDLE_CREATURES_V1_H
/* 128-byte LE <menu-channel>.idle; numeric identities, never pointers.
 * Header words0..3: magic[2], version, bytes.
 * Host words4..11: seqlock, alive, heartbeat, request, session, owner, reserved[2].
 * Words12..15 reserved zero.
 * Engine words16..31: seqlock, ready, session, owner, idle count, ack, outcome,
 * found slot+1, found type, reserved[7]. Only the engine writes this section.
 * Request: select AND focus next idle summon; never issue a creature order.
 * Outcomes:0 none,1 found,2 empty,3 stale/unavailable,4 selection refused.
 * Host and engine require continuing publications; lease1000ms, UI expiry500ms.
 */
#define MNM_IDLE_CREATURES_BYTES 128u
#define MNM_IDLE_CREATURES_MAGIC0 0x494d4e4du
#define MNM_IDLE_CREATURES_MAGIC1 0x31454c44u
#define MNM_IDLE_CREATURES_LEASE_MS 1000u
enum { MNM_IDLE_NONE, MNM_IDLE_FOUND, MNM_IDLE_EMPTY, MNM_IDLE_UNAVAILABLE, MNM_IDLE_REFUSED };
static inline int mnm_idle_creatures_header(const unsigned int* p){
    return p[0]==MNM_IDLE_CREATURES_MAGIC0&&p[1]==MNM_IDLE_CREATURES_MAGIC1&&
        p[2]==1&&p[3]==MNM_IDLE_CREATURES_BYTES;
}
#endif
