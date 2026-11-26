#include "../../compat/legacy/combat_approach.hpp"
#include "../../protocols/include/mnm/combat_route_v1.h"

#include <charconv>
#include <chrono>
#include <csignal>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <thread>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace legacy = mnm::legacy::combat_approach;
namespace cp = mnm::game::combat_positioning;
namespace ca = mnm::game::combat_approach;

namespace {
static_assert(sizeof(unsigned) == 4);
static_assert(__atomic_always_lock_free(4, nullptr));

template<class T> T load(const void* source, unsigned offset) {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(source) + offset, sizeof(value));
    return value;
}

void plan(unsigned* words, unsigned sequence) {
    words[MNM_CR_RESULT] = MNM_CR_DECLINED;
    words[MNM_CR_GOAL_X] = words[MNM_CR_GOAL_Y] = words[MNM_CR_GOAL_Z] = 0;
    words[MNM_CR_WORK] = words[MNM_CR_PATH_NODES] = 0;
    if (words[MNM_CR_PAYLOAD] > MNM_CR_CAPACITY || !words[MNM_CR_EPOCH] ||
        !words[MNM_CR_ORDER] || !words[MNM_CR_ACTOR_GENERATION] ||
        words[MNM_CR_TARGET] >= 256 || words[MNM_CR_TARGET] == words[MNM_CR_ACTOR] ||
        !words[MNM_CR_TARGET_GENERATION] || words[MNM_CR_X] > 255 ||
        words[MNM_CR_Y] > 255 || words[MNM_CR_Z] > 31 ||
        words[MNM_CR_WIDTH] < 1 || words[MNM_CR_WIDTH] > 2 ||
        words[MNM_CR_HEIGHT] < 1 || words[MNM_CR_HEIGHT] > 5 ||
        words[MNM_CR_FINE] > 527) return;

    const auto* bytes = reinterpret_cast<const std::byte*>(words + MNM_CR_HEADER_WORDS);
    auto snapshot = mnm::reconstruction::decode_route_world(bytes, words[MNM_CR_PAYLOAD]);
    const auto* object = &snapshot->object;
    const auto* profile = snapshot->scalar_type.data();
    if (load<unsigned>(object, 0) != words[MNM_CR_ACTOR]) return;
    const cp::Attacker actor{{words[MNM_CR_ACTOR], words[MNM_CR_ACTOR_GENERATION]},
        words[MNM_CR_ORDER], {load<int>(object, 8), load<int>(object, 12), load<int>(object, 16)},
        {load<unsigned>(profile, 8), load<unsigned>(profile, 12)}};
    const legacy::TargetSample target{
        {{words[MNM_CR_TARGET], words[MNM_CR_TARGET_GENERATION]},
         {int(words[MNM_CR_X]), int(words[MNM_CR_Y]), int(words[MNM_CR_Z])},
         {words[MNM_CR_WIDTH], words[MNM_CR_HEIGHT]}}, int(words[MNM_CR_FINE])};
    legacy::Provider provider(std::move(*snapshot), actor, target, true);
    ca::Controller controller;
    const auto result = controller.update(
        provider.request(words[MNM_CR_EPOCH], sequence, MNM_CR_BUDGET), provider.services());
    const auto& intent = result.intents.at(0);
    words[MNM_CR_WORK] = result.routeWork;
    if (intent.phase == ca::Phase::holding) {
        words[MNM_CR_RESULT] = MNM_CR_HOLD;
        return;
    }
    if (intent.phase != ca::Phase::approaching || !intent.destination) return;
    const auto goal = *intent.destination;
    const auto path = provider.path(goal);
    if (path.size() < 2 || path.front() != actor.position || path.back() != goal) return;
    words[MNM_CR_GOAL_X] = unsigned(goal.x);
    words[MNM_CR_GOAL_Y] = unsigned(goal.y);
    words[MNM_CR_GOAL_Z] = unsigned(goal.z);
    words[MNM_CR_PATH_NODES] = unsigned(path.size());
    words[MNM_CR_RESULT] = MNM_CR_APPROACH;
}
}

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::invalid_argument("Usage: combat-approach-session CHANNEL PARENT_PID");
        pid_t parent = 0;
        const char* end = argv[2] + std::strlen(argv[2]);
        const auto parsed = std::from_chars(argv[2], end, parent);
        if (parsed.ec != std::errc{} || parsed.ptr != end || parent <= 1 || getppid() != parent ||
            prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != parent)
            throw std::runtime_error("cannot bind planner lifetime to launcher");
        static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);
        const int fd = open(argv[1], O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) throw std::runtime_error("cannot open combat route channel");
        struct stat info{};
        const bool valid = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size == MNM_CR_BYTES;
        auto* words = valid ? static_cast<unsigned*>(mmap(nullptr, MNM_CR_BYTES,
            PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) : static_cast<unsigned*>(MAP_FAILED);
        close(fd);
        if (words == MAP_FAILED || words[MNM_CR_SIGNATURE] != MNM_CR_MAGIC ||
            words[MNM_CR_SCHEMA] != MNM_CR_VERSION || words[MNM_CR_LENGTH] != MNM_CR_BYTES ||
            words[MNM_CR_ACTOR] >= 256 || words[MNM_CR_READY] || words[MNM_CR_REQUEST] ||
            words[MNM_CR_REPLY]) throw std::runtime_error("invalid combat route channel");
        __atomic_store_n(words + MNM_CR_READY, 1u, __ATOMIC_RELEASE);
        unsigned previous = 0;
        for (;;) {
            const unsigned sequence = __atomic_load_n(words + MNM_CR_REQUEST, __ATOMIC_ACQUIRE);
            if (sequence == previous) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if (sequence != previous + 1) throw std::runtime_error("invalid combat route sequence");
            try {
                plan(words, sequence);
            } catch (const std::exception&) {
                words[MNM_CR_RESULT] = MNM_CR_DECLINED;
            }
            previous = sequence;
            __atomic_store_n(words + MNM_CR_REPLY, sequence, __ATOMIC_RELEASE);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
