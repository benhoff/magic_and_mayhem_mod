#include "../protocols/include/mnm/summon_score_v1.h"
#include "../reconstruction/creature-ai/owner_campaign_summon_score.hpp"

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using namespace mnm::reconstruction::combat::campaign_summon;

bool evaluate(MnmSummonScoreV1 &wire) {
  float score;
  static_assert(sizeof(score) == sizeof(wire.input_bits));
  std::memcpy(&score, &wire.input_bits, sizeof(score));
  if ((wire.species - 1 >= 21 && wire.species != 23) || !wire.choices ||
      wire.choices > 30 || wire.members > 125 || wire.matching > wire.members ||
      wire.seen_enemy > 1 || !std::isfinite(score) || score < -1.f || score > 1.f)
    return false;
  score = groupScore(score, wire.members, wire.matching, wire.choices);
  if (wire.seen_enemy)
    score = enemyPenalty(score);
  std::memcpy(&wire.output_bits, &score, sizeof(score));
  return true;
}

int serve(MnmSummonScoreV1 &wire, int notify) {
  __atomic_store_n(&wire.ready, 1, __ATOMIC_RELEASE);
  pollfd event{notify, POLLIN, 0};
  for (std::uint32_t next = 1; next <= MNM_SUMMON_SCORE_LIMIT; ++next) {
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
    wire.output_bits = 0;
    wire.accepted = evaluate(wire);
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
      info.st_size != MNM_SUMMON_SCORE_BYTES)
    return 2;
  auto *wire = static_cast<MnmSummonScoreV1 *>(
      mmap(nullptr, sizeof(MnmSummonScoreV1), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
  close(fd);
  if (wire == MAP_FAILED || wire->magic != MNM_SUMMON_SCORE_MAGIC ||
      wire->version != MNM_SUMMON_SCORE_VERSION || wire->bytes != MNM_SUMMON_SCORE_BYTES ||
      wire->ready || wire->request || wire->reply)
    return 2;
  const int notify = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
  if (notify < 0 || inotify_add_watch(notify, argv[2], IN_MODIFY) < 0)
    return 2;
  const int result = serve(*wire, notify);
  close(notify);
  munmap(wire, sizeof(MnmSummonScoreV1));
  return result;
}
