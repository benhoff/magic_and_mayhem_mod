#include "../../protocols/include/mnm/world_reply_wake_v1.h"

API HANDLE WIN FindFirstChangeNotificationA(const char *, int, u32);
API int WIN FindNextChangeNotification(HANDLE);
API int WIN FindCloseChangeNotification(HANDLE);
API u32 WIN WaitForSingleObject(HANDLE, u32);

static HANDLE reply_wake_event;
static const u32 *reply_wake_mode;

static int reply_wake_available(void) {
  return reply_wake_event != 0;
}

static void reply_wake_close(void) {
  if (reply_wake_event)
    FindCloseChangeNotification(reply_wake_event);
  if (reply_wake_mode)
    UnmapViewOfFile((u8 *)reply_wake_mode - MNM_REPLY_WAKE_MODE);
  reply_wake_event = 0;
  reply_wake_mode = 0;
}

static void reply_wake_open(const char *channel) {
  if (!continuous_resident)
    return;
  char mode[2];
  const u32 count = GetEnvironmentVariableA("MNM_WORLD_REPLY_WAKE", mode, sizeof(mode));
  if (count && (count != 1 || mode[0] != '1'))
    return;

  char path[260];
  u32 n = 0;
  while (channel[n])
    ++n;
  if (n + sizeof(MNM_REPLY_WAKE_SUFFIX "\\" MNM_REPLY_WAKE_FILE) > sizeof(path))
    return;
  copy(path, channel, n);
  copy(path + n, MNM_REPLY_WAKE_SUFFIX "\\" MNM_REPLY_WAKE_FILE,
       sizeof(MNM_REPLY_WAKE_SUFFIX "\\" MNM_REPLY_WAKE_FILE));
  HANDLE file = CreateFileA(path, 0x80000000, 3, 0, 3, 0x80, 0);
  if (file == (HANDLE)-1)
    return;
  u32 high = 0;
  HANDLE mapping = 0;
  if (GetFileSize(file, &high) == MNM_REPLY_WAKE_BYTES && !high)
    mapping = CreateFileMappingA(file, 0, 2, 0, 0, 0);
  CloseHandle(file);
  if (!mapping)
    return;
  const u8 *view = MapViewOfFile(mapping, 4, 0, 0, MNM_REPLY_WAKE_BYTES);
  CloseHandle(mapping);
  if (!view)
    return;
  reply_wake_mode = (const u32 *)(view + MNM_REPLY_WAKE_MODE);
  if (!bypass_equal(view, MNM_REPLY_WAKE_MAGIC, 8) ||
      __atomic_load_n(reply_wake_mode, __ATOMIC_ACQUIRE) > MNM_REPLY_WAKE_BLOCK) {
    reply_wake_close();
    return;
  }
  path[n + sizeof(MNM_REPLY_WAKE_SUFFIX) - 1] = 0;
  HANDLE event = FindFirstChangeNotificationA(path, 0, 0x10); /* LAST_WRITE */
  if (event == (HANDLE)-1) {
    reply_wake_close();
    return;
  }
  reply_wake_event = event;
}

static int continuous_reply_wait(u8 *slot) {
  if (!reply_wake_event)
    return continuous_wait(slot, 0, MNM_CONT_REPLY);
  if (__atomic_load_n(reply_wake_mode, __ATOMIC_ACQUIRE) != MNM_REPLY_WAKE_BLOCK)
    return continuous_wait(slot, 0, MNM_CONT_REPLY);

  if (queue_probe_wake && queue_probe_turn)
    queue_probe_turn->flags |= 1;
  const u32 start = GetTickCount();
  while (continuous_load(slot, 0) != MNM_CONT_REPLY) {
    const u32 elapsed = GetTickCount() - start;
    if (continuous_load(continuous_map, 10) || elapsed >= MNM_WORLD_BYPASS_TIMEOUT) {
      continuous_failure(3, start);
      return 0;
    }
    if (__atomic_load_n(reply_wake_mode, __ATOMIC_ACQUIRE) != MNM_REPLY_WAKE_BLOCK)
      return continuous_wait_since(slot, 0, MNM_CONT_REPLY, start);
    const u32 remaining = MNM_WORLD_BYPASS_TIMEOUT - elapsed;
    if (queue_probe_wake && queue_probe_turn)
      queue_probe_turn->flags |= 2;
    const u32 result = WaitForSingleObject(reply_wake_event, remaining < 20 ? remaining : 20);
    if (result == 258) /* WAIT_TIMEOUT */
      continue;
    if (result != 0 || !FindNextChangeNotification(reply_wake_event)) {
      reply_wake_close();
      return continuous_wait_since(slot, 0, MNM_CONT_REPLY, start);
    }
    if (queue_probe_wake && queue_probe_turn)
      queue_probe_turn->flags |= 4;
    /* Rearm before rechecking the authoritative slot. A notification that
     * arrived before rearm is covered by the publisher's release store. */
  }
  return !continuous_load(continuous_map, 10);
}
