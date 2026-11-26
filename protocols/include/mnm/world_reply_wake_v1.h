#ifndef MNM_WORLD_REPLY_WAKE_V1_H
#define MNM_WORLD_REPLY_WAKE_V1_H
/* Optional sidecar, independent of the World slot envelope. A file change
 * wakes the consumer. Only the shared World slot can grant reply ownership. */
#define MNM_REPLY_WAKE_SUFFIX ".reply-wake-v1"
#define MNM_REPLY_WAKE_FILE "notify"
#define MNM_REPLY_WAKE_MAGIC "MNMACK01"
#define MNM_REPLY_WAKE_BYTES 16u
#define MNM_REPLY_WAKE_MODE 8u
#define MNM_REPLY_WAKE_BYTE 12u
#define MNM_REPLY_WAKE_POLL 0u
#define MNM_REPLY_WAKE_BLOCK 1u
#endif
