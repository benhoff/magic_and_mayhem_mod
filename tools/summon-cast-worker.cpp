#include "../protocols/include/mnm/summon_cast_v1.h"
#include "../reconstruction/creature-ai/owner_campaign_summon.hpp"
#include "../reconstruction/creature-ai/owner_campaign_numeric.hpp"

#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using namespace mnm::reconstruction::combat;

struct InstalledWinner {
  MnmSummonCastWinnerV1 winner{};
  bool pending = false;
};

bool respond(MnmSummonCastV1 &wire, std::uint32_t sequence,
             std::array<InstalledWinner, MNM_SUMMON_CAST_LIMIT> &installed) {
  const auto &winner = wire.winner;
  if (!winner.world || winner.owner >= 8 || winner.caster >= 256 ||
      (winner.species - 1 >= 21 && winner.species != 23))
    return false;
  if (wire.operation == MNM_SUMMON_CAST_INSTALL && !wire.ticket &&
      !wire.x && !wire.y && !wire.z) {
    installed[sequence - 1] = {winner, true};
    return true;
  }
  if (wire.operation != MNM_SUMMON_CAST_SUBMIT || !wire.ticket || wire.ticket >= sequence)
    return false;

  auto &saved = installed[wire.ticket - 1];
  if (!saved.pending || std::memcmp(&saved.winner, &winner, sizeof(winner)))
    return false;
  using campaign_detail::signedWord;
  const auto cast = campaignSummonCast(saved.winner.caster,
      {saved.winner.species, signedWord(saved.winner.wait)},
      {signedWord(wire.x), signedWord(wire.y), signedWord(wire.z)});
  wire.intent = {cast.caster, cast.spell, cast.count, std::uint32_t(cast.finePosition.x),
                 std::uint32_t(cast.finePosition.y), std::uint32_t(cast.finePosition.z)};
  saved.pending = false;
  return true;
}

int serve(MnmSummonCastV1 &wire, int notify) {
  std::array<InstalledWinner, MNM_SUMMON_CAST_LIMIT> installed{};
  __atomic_store_n(&wire.ready, 1, __ATOMIC_RELEASE);
  pollfd event{notify, POLLIN, 0};
  for (std::uint32_t next = 1; next <= MNM_SUMMON_CAST_LIMIT; ++next) {
    while (__atomic_load_n(&wire.request, __ATOMIC_ACQUIRE) != next) {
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
    wire.intent = {};
    wire.accepted = respond(wire, next, installed);
    __atomic_store_n(&wire.reply, next, __ATOMIC_RELEASE);
  }
  return 0;
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 3)
    return 2;
  const int fd = open(argv[1], O_RDWR | O_NOFOLLOW | O_CLOEXEC);
  struct stat info {};
  if (fd < 0 || fstat(fd, &info) || !S_ISREG(info.st_mode) ||
      info.st_size != MNM_SUMMON_CAST_BYTES)
    return 2;
  auto *wire = static_cast<MnmSummonCastV1 *>(
      mmap(nullptr, sizeof(MnmSummonCastV1), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
  close(fd);
  if (wire == MAP_FAILED || wire->magic != MNM_SUMMON_CAST_MAGIC ||
      wire->version != MNM_SUMMON_CAST_VERSION || wire->bytes != MNM_SUMMON_CAST_BYTES ||
      wire->ready || wire->request || wire->reply)
    return 2;
  const int notify = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
  if (notify < 0 || inotify_add_watch(notify, argv[2], IN_MODIFY | IN_DONT_FOLLOW) < 0)
    return 2;
  const int result = serve(*wire, notify);
  close(notify);
  munmap(wire, sizeof(MnmSummonCastV1));
  return result;
}
