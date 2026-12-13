#pragma once

#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// Flat channels carry their own header. A versioned extension can select
// its nested prefix while mapping and validating the whole channel.
struct WorkerHeader {
  template<class Wire> Wire &operator()(Wire &wire) const { return wire; }
};

template<class Wire, class Respond, class Header = WorkerHeader>
int runSummonWorker(int argc, char **argv, std::uint32_t magic, std::uint32_t version,
                    std::uint32_t limit, Respond respond,
                    void (*published)(Wire &, std::uint32_t) = nullptr, Header header = {}) {
  if (argc != 3)
    return 2;
  const int fd = open(argv[1], O_RDWR | O_NOFOLLOW | O_CLOEXEC);
  struct stat info {};
  if (fd < 0 || fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size != static_cast<off_t>(sizeof(Wire)))
    return 2;
  auto *wire = static_cast<Wire *>(mmap(nullptr, sizeof(Wire), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
  close(fd);
  if (wire == MAP_FAILED)
    return 2;
  auto &control = header(*wire);
  if (control.magic != magic || control.version != version ||
      control.bytes != sizeof(Wire) || control.ready || control.request || control.reply)
    return 2;
  const int notify = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
  if (notify < 0 || inotify_add_watch(notify, argv[2], IN_MODIFY | IN_DONT_FOLLOW) < 0)
    return 2;
  __atomic_store_n(&control.ready, 1, __ATOMIC_RELEASE);
  pollfd event{notify, POLLIN, 0};
  for (std::uint32_t next = 1; next <= limit; ++next) {
    while (__atomic_load_n(&control.request, __ATOMIC_ACQUIRE) != next) {
      const int result = poll(&event, 1, 250);
      if (result < 0 && errno != EINTR)
        return 2;
      if (result > 0) {
        char events[1024];
        const auto count = read(notify, events, sizeof(events));
        if (count < 0 && errno != EAGAIN && errno != EINTR)
          return 2;
      }
    }
    respond(*wire, next);
    __atomic_store_n(&control.reply, next, __ATOMIC_RELEASE);
    if (published)
      published(*wire, next);
  }
  close(notify);
  munmap(wire, sizeof(Wire));
  return 0;
}
