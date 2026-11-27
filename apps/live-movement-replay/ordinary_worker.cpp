#include "mnm/ordinary_route_v1.h"
#include "route_world.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <signal.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {
namespace r = mnm::reconstruction;
using Word = std::uint32_t;
static_assert(__atomic_always_lock_free(sizeof(Word), nullptr));
static_assert(sizeof(r::RouteSnapshot) == MNM_OR_ROUTE_BYTES);

Word hash(const std::byte* data, std::size_t length) {
    Word h = 2166136261u;
    for (std::size_t i = 0; i < length; ++i)
        h = (h ^ std::to_integer<Word>(data[i])) * 16777619u;
    return h;
}

void plan(Word* channel) {
    const auto length = channel[OR_BYTES];
    const auto budget = channel[OR_BUDGET];
    const auto* payload = reinterpret_cast<const std::byte*>(channel) + MNM_OR_WORLD_OFFSET;
    if (!length || length > MNM_OR_WORLD_CAP || !budget || budget > MNM_OR_MAX_BUDGET ||
        hash(payload, length) != channel[OR_WORLD_HASH]) return;
    auto world = r::decode_route_world(payload, length);
    if (world->budget != static_cast<int>(budget) || world->unknown_argument != 1 ||
        world->dimensions.x != 100 || world->dimensions.y != 100 || world->dimensions.z != 25) return;
    r::RouteContextPrefix context{};
    context.unknown_route_flag = 1;
    r::SearchState state;
    auto remaining = world->budget;
    const auto result = r::replay_route_world(world, context, state, remaining);
    const Word count = context.route.waypoint_count;
    if (result.stop != r::SearchStop::target_bound || context.unknown_route_flag != 1 ||
        remaining <= 0 || result.expansions != budget - static_cast<Word>(remaining) ||
        !result.expansions || !count || count > 16 || result.path.size() != count + 1 ||
        state.best_heuristic != 0) return;
    r::Coordinates last{};
    std::memcpy(&last, context.route.unknown_14.data() + (count - 1) * sizeof(r::Waypoint), 12);
    if (last.x != world->target.x || last.y != world->target.y || last.z != world->target.z)
        return;
    auto* route = reinterpret_cast<std::byte*>(channel + MNM_OR_WORDS);
    std::memcpy(route, &context.route, MNM_OR_ROUTE_BYTES);
    channel[OR_REMAINING] = static_cast<Word>(remaining);
    channel[OR_PRIORITY] = static_cast<Word>(state.records.at(state.best_node).priority);
    channel[OR_ROUTE_HASH] = hash(route, MNM_OR_ROUTE_BYTES);
    channel[OR_RESULT] = OR_COMPLETE;
}
}

int main(int argc, char** argv) try {
    if (argc != 3) throw std::invalid_argument("usage: mnm-ordinary-route-worker CHANNEL OWNER_PID");
    const auto owner = std::stol(argv[2]);
    if (owner <= 1 || prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != owner)
        throw std::invalid_argument("original session owner is absent");
    const int fd = open(argv[1], O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd == -1) throw std::runtime_error("cannot open ordinary route channel");
    struct stat info{};
    const auto valid = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size == MNM_OR_SIZE;
    void* data = valid ? mmap(nullptr, MNM_OR_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    if (data == MAP_FAILED) throw std::runtime_error("invalid ordinary route channel mapping");
    auto* words = static_cast<Word*>(data);
    if (words[OR_MAGIC] != MNM_OR_MAGIC || words[OR_VERSION] != MNM_OR_VERSION ||
        words[OR_SIZE] != MNM_OR_SIZE || words[OR_SLOT] >= 256)
        throw std::invalid_argument("invalid ordinary route header");
    for (int i = OR_READY; i < MNM_OR_WORDS; ++i)
        if (words[i]) throw std::invalid_argument("ordinary route channel was already used");
    __atomic_store_n(words + OR_READY, 1, __ATOMIC_RELEASE);
    Word last = 0;
    while (getppid() == owner) {
        const auto request = __atomic_load_n(words + OR_REQUEST, __ATOMIC_ACQUIRE);
        if (request == last) {
            std::this_thread::sleep_for(std::chrono::microseconds(250));
            continue;
        }
        if (request != last + 1) break;
        words[OR_RESULT] = OR_DECLINED;
        words[OR_REMAINING] = words[OR_PRIORITY] = words[OR_ROUTE_HASH] = 0;
        try {
            plan(words);
        } catch (const std::exception&) {
            words[OR_RESULT] = OR_DECLINED;
        }
        __atomic_store_n(words + OR_REPLY, request, __ATOMIC_RELEASE);
        last = request;
    }
    munmap(data, MNM_OR_SIZE);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
