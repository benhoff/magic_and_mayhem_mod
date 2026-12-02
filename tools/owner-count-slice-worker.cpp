#include "../reconstruction/creature-ai/owner_count_schedule.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

using mnm::reconstruction::combat::ownerCountProgram;

static int writeCache(const char *path) {
  constexpr MnmOwnerCountCacheV1 cache{
      MNM_OWNER_COUNT_CACHE_MAGIC, MNM_OWNER_COUNT_SLICE_VERSION,
      MNM_OWNER_COUNT_CACHE_BYTES,
      mnm::reconstruction::combat::ownerCountRuleTable};
  const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0)
    return 2;
  const auto written = write(fd, &cache, sizeof(cache));
  const int closed = close(fd);
  return written == sizeof(cache) && !closed ? 0 : 2;
}

int main(int argc, char **argv) {
  if (argc == 3 && !std::strcmp(argv[1], "--cache"))
    return writeCache(argv[2]);
  if (argc != 2)
    return 2;
  const int fd = open(argv[1], O_RDWR | O_NOFOLLOW | O_CLOEXEC);
  struct stat info {};
  if (fd < 0 || fstat(fd, &info) || !S_ISREG(info.st_mode) ||
      info.st_size != sizeof(MnmOwnerCountSliceV1))
    return 2;
  auto *wire = static_cast<MnmOwnerCountSliceV1 *>(
      mmap(nullptr, sizeof(MnmOwnerCountSliceV1), PROT_READ | PROT_WRITE,
           MAP_SHARED, fd, 0));
  close(fd);
  if (wire == MAP_FAILED || wire->magic != MNM_OWNER_COUNT_SLICE_MAGIC ||
      wire->version != MNM_OWNER_COUNT_SLICE_VERSION ||
      wire->bytes != MNM_OWNER_COUNT_SLICE_BYTES || wire->ready ||
      wire->request || wire->reply)
    return 2;

  const int notify = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
  if (notify < 0 || inotify_add_watch(notify, argv[1], IN_MODIFY) < 0)
    return 2;
  __atomic_store_n(&wire->ready, 1, __ATOMIC_RELEASE);
  pollfd event{notify, POLLIN, 0};
  while (!__atomic_load_n(&wire->request, __ATOMIC_ACQUIRE)) {
    const int result = poll(&event, 1, 250);
    if (result < 0 && errno != EINTR)
      return 2;
    if (result > 0) {
      char events[512];
      const ssize_t received = read(notify, events, sizeof(events));
      if (received < 0 && errno != EAGAIN && errno != EINTR)
        return 2;
    }
  }
  if (wire->request != 1 || !wire->world_tick || !wire->owner_clock ||
      !wire->total || wire->total > MNM_OWNER_COUNT_SLICE_LIMIT ||
      wire->held >= MNM_OWNER_QUEUE_PHASES)
    return 2;
  wire->program = ownerCountProgram(wire->total, wire->held);
  wire->accepted = 1;
  __atomic_store_n(&wire->reply, 1, __ATOMIC_RELEASE);
  close(notify);
  munmap(wire, sizeof(*wire));
  return 0;
}
