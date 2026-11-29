#include "../../protocols/include/mnm/minimap_terrain_v1.h"
#include "../../renderer/minimap/minimap.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <thread>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using Clock = std::chrono::steady_clock;
using mnm::render::MinimapPlane;
using mnm::render::MinimapTerrain;

class TerrainWorker {
public:
    void render(std::uint32_t* header) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(header);
        const auto width = header[MNM_MAP_GRID_WIDTH];
        const auto height = header[MNM_MAP_GRID_HEIGHT];
        const auto stride = header[MNM_MAP_DEST_STRIDE];
        const auto rows = header[MNM_MAP_DEST_HEIGHT];
        if (width < 2 || width > 256 || width % 2 || !height || height > 256 ||
            !stride || stride > 2048 || !rows || rows > 2048 ||
            header[MNM_MAP_CENTER_X] >= width || header[MNM_MAP_CENTER_Y] >= height ||
            header[MNM_MAP_ORIENTATION] > 3 || header[MNM_MAP_FORMAT] > 1 ||
            header[MNM_MAP_ROOT_X] >= stride || header[MNM_MAP_ROOT_Y] >= rows)
            throw std::invalid_argument("Invalid terrain request");

        const auto id = header[MNM_MAP_BACKGROUND_ID];
        const auto pitch = header[MNM_MAP_BACKGROUND_STRIDE];
        const auto historyRows = header[MNM_MAP_BACKGROUND_HEIGHT];
        const auto words = header[MNM_MAP_BACKGROUND_WORDS];
        if (!id || !pitch || pitch > 2048 || !historyRows || historyRows > 2048 ||
            words > MNM_MAP_MAX_HISTORY_WORDS ||
            (words && words != pitch * historyRows))
            throw std::invalid_argument("Invalid minimap background");
        if (id != backgroundId_) {
            backgroundId_ = id;
            background_.words.clear();
        }
        if (words) {
            background_.width = background_.stride = static_cast<int>(pitch);
            background_.height = static_cast<int>(historyRows);
            background_.words.resize(words);
            std::memcpy(background_.words.data(), bytes + MNM_MAP_HISTORY, words * 2);
        }
        const MinimapPlane* history = background_.words.empty() ? nullptr : &background_;
        if (history && (history->stride != static_cast<int>(pitch) ||
                        history->height != static_cast<int>(historyRows)))
            throw std::invalid_argument("Minimap background layout changed");

        auto& terrain = terrain_;
        terrain.width = static_cast<int>(width);
        terrain.height = static_cast<int>(height);
        terrain.centerX = static_cast<int>(header[MNM_MAP_CENTER_X]);
        terrain.centerY = static_cast<int>(header[MNM_MAP_CENTER_Y]);
        terrain.rootX = static_cast<int>(header[MNM_MAP_ROOT_X]);
        terrain.rootY = static_cast<int>(header[MNM_MAP_ROOT_Y]);
        terrain.orientation = header[MNM_MAP_ORIENTATION];
        const auto count = width * height;
        terrain.colours.resize(count);
        terrain.hidden.resize(count);
        const auto* cell = bytes + MNM_MAP_CELLS;
        for (std::uint32_t i = 0; i < count; ++i, cell += 3) {
            terrain.colours[i] = static_cast<std::uint16_t>(cell[0] | (cell[1] << 8));
            terrain.hidden[i] = cell[2];
        }

        destination_.width = destination_.stride = static_cast<int>(stride);
        destination_.height = static_cast<int>(rows);
        destination_.words.resize(stride * rows);
        writes_.clear();
        destination_.writeCandidates = &writes_;
        const auto start = Clock::now();
        mnm::render::drawMinimapTerrain(destination_, terrain, history);
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);

        auto* reply = header + MNM_MAP_REPLY / 4;
        for (const auto index : writes_) {
            *reply++ = static_cast<std::uint32_t>(index * 2);
            *reply++ = destination_.words[index];
        }
        header[MNM_MAP_RASTER_NS] = static_cast<std::uint32_t>(
            std::min<std::int64_t>(ns.count(), std::numeric_limits<std::uint32_t>::max()));
        header[MNM_MAP_REPLY_COUNT] = static_cast<std::uint32_t>(writes_.size());
    }

private:
    std::uint32_t backgroundId_ = 0;
    MinimapPlane background_{}, destination_{};
    MinimapTerrain terrain_{};
    std::vector<std::size_t> writes_;
};
}

int main(int argc, char** argv) {
    static_assert(__atomic_always_lock_free(sizeof(std::uint32_t), nullptr));
    // Also retire the worker if the launcher is killed before its cleanup.
    const auto parent = getppid();
    if (argc != 2 || parent == 1 || prctl(PR_SET_PDEATHSIG, SIGTERM) ||
        getppid() != parent) return 1;
    const int fd = open(argv[1], O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return 1;
    struct stat info{};
    if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size != MNM_MAP_WIRE_BYTES) {
        close(fd);
        return 1;
    }
    auto* header = static_cast<std::uint32_t*>(
        mmap(nullptr, MNM_MAP_WIRE_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
    close(fd);
    if (header == MAP_FAILED) return 1;
    if (std::memcmp(header, MNM_MAP_WIRE_MAGIC, 8) ||
        header[MNM_MAP_VERSION] != MNM_MAP_WIRE_VERSION ||
        header[MNM_MAP_SIZE] != MNM_MAP_WIRE_BYTES ||
        header[MNM_MAP_READY] || header[MNM_MAP_REQUEST] || header[MNM_MAP_RESPONSE])
        return 1;

    TerrainWorker worker;
    std::uint32_t completed = 0;
    __atomic_store_n(header + MNM_MAP_READY, 1, __ATOMIC_RELEASE);
    while (true) {
        const auto request = __atomic_load_n(header + MNM_MAP_REQUEST, __ATOMIC_ACQUIRE);
        if (request == completed) {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
            continue;
        }
        if (request != completed + 1) return 1;
        header[MNM_MAP_REPLY_COUNT] = header[MNM_MAP_RASTER_NS] = 0;
        try {
            worker.render(header);
            header[MNM_MAP_RESULT] = MNM_MAP_REPLY_OK;
        } catch (const std::exception&) {
            header[MNM_MAP_RESULT] = MNM_MAP_REPLY_REFUSED;
        }
        completed = request;
        __atomic_store_n(header + MNM_MAP_RESPONSE, completed, __ATOMIC_RELEASE);
    }
}
