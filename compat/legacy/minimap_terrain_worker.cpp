#include "../../protocols/include/mnm/minimap_visibility_v4.h"
#include "../../protocols/include/mnm/published_light_reader.hpp"
#include "../../protocols/include/mnm/world_reply_wake_v1.h"
#include "../../renderer/minimap/overlays.hpp"
#include "../../reconstruction/rendering/minimap_ping.h"
#include "../../reconstruction/rendering/published_visibility.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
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

class ReplyWake {
public:
    explicit ReplyWake(const char* channel) {
        if (!channel) return;
        const auto path = std::string(channel) + MNM_REPLY_WAKE_SUFFIX "/" MNM_REPLY_WAKE_FILE;
        fd_ = open(path.c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        if (fd_ < 0) return;
        struct stat info{};
        if (fstat(fd_, &info) || !S_ISREG(info.st_mode) || info.st_size != MNM_REPLY_WAKE_BYTES) return;
        void* view = mmap(nullptr, MNM_REPLY_WAKE_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        if (view == MAP_FAILED) return;
        view_ = static_cast<std::uint8_t*>(view);
        if (std::memcmp(view_, MNM_REPLY_WAKE_MAGIC, 8)) return;
        mode_ = reinterpret_cast<std::uint32_t*>(view_ + MNM_REPLY_WAKE_MODE);
        if (__atomic_load_n(mode_, __ATOMIC_ACQUIRE) != MNM_REPLY_WAKE_POLL) {
            mode_ = nullptr;
            return;
        }
        __atomic_store_n(mode_, MNM_REPLY_WAKE_BLOCK, __ATOMIC_RELEASE);
    }

    ~ReplyWake() {
        if (view_) munmap(view_, MNM_REPLY_WAKE_BYTES);
        if (fd_ >= 0) close(fd_);
    }
    ReplyWake(const ReplyWake&) = delete;
    ReplyWake& operator=(const ReplyWake&) = delete;

    void signal(std::uint32_t sequence) {
        if (!mode_) return;
        const auto notification = static_cast<std::uint8_t>(sequence);
        ssize_t written;
        do {
            written = pwrite(fd_, &notification, 1, MNM_REPLY_WAKE_BYTE);
        } while (written < 0 && errno == EINTR);
        if (written != 1) {
            __atomic_store_n(mode_, MNM_REPLY_WAKE_POLL, __ATOMIC_RELEASE);
            mode_ = nullptr;
        }
    }

private:
    int fd_ = -1;
    std::uint8_t* view_ = nullptr;
    std::uint32_t* mode_ = nullptr;
};

class TerrainWorker {
public:
    TerrainWorker() {
        auto parsePositive = [](const char* value, int maxValue) -> std::optional<int> {
            if (!value || !*value) return std::nullopt;
            char* end = nullptr;
            const long n = std::strtol(value, &end, 10);
            if (!end || *end != '\0' || n <= 0 || n > maxValue) return std::nullopt;
            return static_cast<int>(n);
        };
        if (const auto w = parsePositive(std::getenv("MNM_MINIMAP_VIEWPORT_WIDTH"), 8192),
            h = parsePositive(std::getenv("MNM_MINIMAP_VIEWPORT_HEIGHT"), 8192);
            w && h) {
            viewportOverride_ = {*w, *h};
        } else if (const char* target = std::getenv("MNM_LIVE_SCENE_TARGET_VIEWPORT");
                   target && *target) {
            const std::string text(target);
            const auto sep = text.find_first_of("xX");
            if (sep != std::string::npos) {
                const auto w = parsePositive(text.substr(0, sep).c_str(), 8192);
                const auto h = parsePositive(text.substr(sep + 1).c_str(), 8192);
                if (w && h) viewportOverride_ = {*w, *h};
            }
        }
    }
    void render(std::uint32_t* header, bool composition, bool sampleVisibility,
                const mnm::protocol::PublishedLightReader* published) {
        const auto fogEnabled = sampleVisibility ? header[MNM_MAP_FOG_ENABLED] : 0;
        const auto concealed = sampleVisibility ? header[MNM_MAP_CONCEALED_SAMPLE] : 0;
        if (fogEnabled > 1) throw std::invalid_argument("Invalid minimap fog control");
        std::int32_t signedConcealed;
        std::memcpy(&signedConcealed, &concealed, sizeof signedConcealed);
        const mnm::reconstruction::MinimapFog fog{fogEnabled != 0, signedConcealed};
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

        const auto serial = published ? header[MNM_MAP_LIGHT_SERIAL] : 0;
        const auto layers = serial ? header[MNM_MAP_LIGHT_LAYERS] : 0;
        const auto planes = (layers + 1) / 2;
        const std::uint8_t* light = nullptr;
        if (serial) {
            if (!fogEnabled) throw std::invalid_argument("Invalid minimap light reference");
            light = published->bind(serial, header[MNM_MAP_LIGHT_GENERATION],
                                    header[MNM_MAP_LIGHT_TICK], width, height, layers);
        }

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
        std::uint32_t hiddenCells = 0, visibilityHash = 2166136261u;
        const auto* packedPlanes = cell + 2 * count;
        for (std::uint32_t i = 0; i < count; ++i, cell += light ? 2 : 3) {
            terrain.colours[i] = static_cast<std::uint16_t>(cell[0] | (cell[1] << 8));
            std::uint8_t sample;
            if (light) {
                const unsigned plane = (packedPlanes[i / 2] >> ((i & 1) * 4)) & 15;
                if (plane >= planes) throw std::invalid_argument("Invalid minimap terrain light plane");
                sample = light[plane * count + i];
            } else sample = cell[2];
            terrain.hidden[i] = sampleVisibility ? fog.hidden(sample) : sample;
            if (sampleVisibility) {
                hiddenCells += terrain.hidden[i];
                visibilityHash = (visibilityHash ^ terrain.hidden[i]) * 16777619u;
            }
        }

        destination_.width = destination_.stride = static_cast<int>(stride);
        destination_.height = static_cast<int>(rows);
        destination_.words.resize(stride * rows);
        writes_.clear();
        destination_.writeCandidates = &writes_;
        const auto start = Clock::now();
        mnm::render::drawMinimapTerrain(destination_, terrain, history);
        const auto visibleCreatures = composition ? drawOverlays(header, fog, light, planes) : 0;
        if (light && !published->current(serial))
            throw std::invalid_argument("Published light changed during minimap composition");
        if (writes_.size() > MNM_MAP_MAX_CELLS)
            throw std::invalid_argument("Minimap composition exceeds reply capacity");
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);

        auto* reply = header + MNM_MAP_REPLY / 4;
        for (const auto index : writes_) {
            *reply++ = static_cast<std::uint32_t>(index * 2);
            *reply++ = destination_.words[index];
        }
        header[MNM_MAP_RASTER_NS] = static_cast<std::uint32_t>(
            std::min<std::int64_t>(ns.count(), std::numeric_limits<std::uint32_t>::max()));
        if (sampleVisibility) {
            header[MNM_MAP_HIDDEN_CELLS] = hiddenCells;
            header[MNM_MAP_VISIBILITY_HASH] = visibilityHash;
            header[MNM_MAP_VISIBLE_CREATURES] = visibleCreatures;
        }
        header[MNM_MAP_REPLY_COUNT] = static_cast<std::uint32_t>(writes_.size());
    }

private:
    unsigned drawOverlays(const std::uint32_t* header, mnm::reconstruction::MinimapFog fog,
                          const std::uint8_t* light, unsigned planes) {
        using namespace mnm::render;
        const auto* packet = header + MNM_MAP_COMPOSITION_OFFSET / 4;
        const auto counts = packet[MNM_MAP_MARKER_COUNTS];
        const auto markers = counts & 0xffffu, creatures = counts >> 16;
        const auto rw = packet[MNM_MAP_ROTATION_WIDTH], rh = packet[MNM_MAP_ROTATION_HEIGHT];
        const auto vw = packet[MNM_MAP_VIEWPORT_WIDTH], vh = packet[MNM_MAP_VIEWPORT_HEIGHT];
        const auto outlineView = packet[MNM_MAP_OUTLINE_VIEW];
        const auto ox = packet[MNM_MAP_ORIGIN_X], oy = packet[MNM_MAP_ORIGIN_Y];
        if (markers > MNM_MAP_COMPOSITION_MAX_MARKERS || creatures > MNM_MAP_COMPOSITION_MAX_CREATURES ||
            rw > 256 || rh > 256 || vw > 8192 || vh > 8192 || outlineView > 3 ||
            ox >= unsigned(destination_.stride) || oy >= unsigned(destination_.height))
            throw std::invalid_argument("Invalid minimap overlay geometry");
        MinimapOverlayView view{terrain_.width, terrain_.height, terrain_.centerX, terrain_.centerY,
            int(rw), int(rh), int(ox), int(oy), outlineView, header[MNM_MAP_FORMAT] != 0};
        const auto border = packet[MNM_MAP_COMPOSITION_BORDER];
        if (border > 1) throw std::invalid_argument("Invalid minimap border flag");
        MinimapCameraOutline outline{int(vw), int(vh), {}, !border};
        for (unsigned i = 0; i < 4; ++i) {
            const auto dx = packet[MNM_MAP_OUTLINE_DIRECTIONS + i * 2];
            const auto dy = packet[MNM_MAP_OUTLINE_DIRECTIONS + i * 2 + 1];
            if ((dx != 1 && dx != UINT32_MAX) || (dy != 1 && dy != UINT32_MAX))
                throw std::invalid_argument("Invalid minimap outline direction");
            outline.corners[i] = {dx == 1 ? 1 : -1, dy == 1 ? 1 : -1};
        }
        if (viewportOverride_) {
            outline.viewportWidth = viewportOverride_->first;
            outline.viewportHeight = viewportOverride_->second;
            outline = clampMinimapCameraOutline(destination_, view, outline);
        }
        const auto origin = drawMinimapCameraOutline(destination_, view, outline);
        view.originX = origin.originX;
        view.originY = origin.originY;
        view.orientation = terrain_.orientation;
        std::array<std::uint16_t, 9> palette{};
        for (unsigned i = 0; i < palette.size(); ++i) {
            const auto value = packet[MNM_MAP_COMPOSITION_HEADER_WORDS + i];
            if (value > 65535) throw std::invalid_argument("Invalid minimap marker colour");
            palette[i] = static_cast<std::uint16_t>(value);
        }
        for (unsigned i = 0; i < markers; ++i) {
            const auto* marker = packet + MNM_MAP_COMPOSITION_MARKERS + i * 4;
            if (marker[0] >= unsigned(terrain_.width) || marker[1] >= unsigned(terrain_.height) ||
                marker[3] > 1)
                throw std::invalid_argument("Invalid minimap cell marker");
            drawMinimapCellMarker(destination_, view,
                {int(marker[0]), int(marker[1]), marker[2], marker[3] != 0}, palette, true);
        }
        creatures_.clear();
        for (unsigned i = 0; i < creatures; ++i) {
            const auto* marker = packet + MNM_MAP_COMPOSITION_CREATURES + i * 3;
            if (marker[0] >= unsigned(terrain_.width) || marker[1] >= unsigned(terrain_.height) ||
                marker[2] > (MNM_MAP_CREATURE_ROW_BOUND | 0xffu))
                throw std::invalid_argument("Invalid minimap creature marker");
            auto sample = static_cast<std::uint8_t>(marker[2]);
            if (light) {
                if (sample >= planes) throw std::invalid_argument("Invalid minimap creature light plane");
                sample = light[(sample * terrain_.height + marker[1]) * terrain_.width + marker[0]];
            }
            const auto hidden = fog.hidden(sample);
            if (!hidden && !(marker[2] & MNM_MAP_CREATURE_ROW_BOUND))
                throw std::invalid_argument("Visible minimap creature lacks a checked row");
            creatures_.push_back({int(marker[0]), int(marker[1]), hidden});
        }
        const auto visible = drawMinimapCreatureMarkers(destination_, view, creatures_, true).drawn;

        const auto pings = packet[MNM_MAP_COMPOSITION_PING_COUNT];
        const auto phase = packet[MNM_MAP_COMPOSITION_PING_PHASE];
        const auto radius = packet[MNM_MAP_COMPOSITION_PING_RADIUS];
        if (pings > MNM_MAP_COMPOSITION_MAX_PINGS ||
            (pings ? (phase > 15 || radius > 256) : (phase || radius)))
            throw std::invalid_argument("Invalid minimap ping list");
        struct PingTarget {
            MinimapPlane& plane;
            int originX, originY;
            std::uint16_t colour;
        } target{destination_, origin.originX, origin.originY,
                 std::uint16_t(view.rgb555 ? 0x03ff : 0x07ff)};
        const auto point = [](void* context, std::int32_t x, std::int32_t y) {
            auto& t = *static_cast<PingTarget*>(context);
            x += t.originX;
            y += t.originY;
            if (x < 0 || x >= t.plane.width || y < 0 || y >= t.plane.height) return 0;
            const auto offset = std::size_t(y) * t.plane.stride + x;
            t.plane.writeCandidates->push_back(offset);
            t.plane.words[offset] = t.colour;
            return 1;
        };
        for (unsigned i = 0; i < pings; ++i) {
            const auto* ping = packet + MNM_MAP_COMPOSITION_PINGS + i * 2;
            if (!mnm_minimap_ping(static_cast<std::int32_t>(ping[0]), static_cast<std::int32_t>(ping[1]),
                                  phase, radius, point, &target))
                throw std::invalid_argument("Invalid minimap ping footprint");
        }
        return visible;
    }

    std::uint32_t backgroundId_ = 0;
    std::optional<std::pair<int, int>> viewportOverride_;
    MinimapPlane background_{}, destination_{};
    MinimapTerrain terrain_{};
    std::vector<std::size_t> writes_;
    std::vector<mnm::render::MinimapCreatureMarker> creatures_;
};
}

int main(int argc, char** argv) try {
    static_assert(__atomic_always_lock_free(sizeof(std::uint32_t), nullptr));
    const bool replyWake = argc > 1 && std::strcmp(argv[1], "--reply-wake") == 0;
    if (replyWake) {
        --argc;
        ++argv;
    }
    // Also retire the worker if the launcher is killed before its cleanup.
    const auto parent = getppid();
    if ((argc != 2 && argc != 3) || parent == 1 || prctl(PR_SET_PDEATHSIG, SIGTERM) ||
        getppid() != parent) return 1;
    const int fd = open(argv[1], O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return 1;
    struct stat info{};
    if (fstat(fd, &info) || !S_ISREG(info.st_mode) ||
        (info.st_size != MNM_MAP_WIRE_BYTES && info.st_size != MNM_MAP_VISIBILITY_BYTES &&
         info.st_size != MNM_MAP_LIGHT_BYTES)) {
        close(fd);
        return 1;
    }
    const bool sharedLight = info.st_size == MNM_MAP_LIGHT_BYTES;
    const bool composition = sharedLight || info.st_size == MNM_MAP_VISIBILITY_BYTES;
    if (sharedLight != (argc == 3)) {
        close(fd);
        return 1;
    }
    std::unique_ptr<mnm::protocol::PublishedLightReader> published;
    if (sharedLight) published = std::make_unique<mnm::protocol::PublishedLightReader>(argv[2]);
    auto* header = static_cast<std::uint32_t*>(
        mmap(nullptr, info.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
    close(fd);
    if (header == MAP_FAILED) return 1;
    if (std::memcmp(header, sharedLight ? MNM_MAP_LIGHT_MAGIC : composition ? MNM_MAP_VISIBILITY_MAGIC : MNM_MAP_WIRE_MAGIC, 8) ||
        header[MNM_MAP_VERSION] != (sharedLight ? MNM_MAP_LIGHT_VERSION :
            composition ? MNM_MAP_VISIBILITY_VERSION : MNM_MAP_WIRE_VERSION) ||
        header[MNM_MAP_SIZE] != info.st_size ||
        header[MNM_MAP_READY] || header[MNM_MAP_REQUEST] || header[MNM_MAP_RESPONSE])
        return 1;

    TerrainWorker worker;
    ReplyWake wake(replyWake ? argv[1] : nullptr);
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
            const auto requested = composition ? header[MNM_MAP_COMPOSITION] : 0;
            if (requested > 1) throw std::invalid_argument("Invalid minimap mode");
            worker.render(header, requested != 0, composition, published.get());
            header[MNM_MAP_RESULT] = MNM_MAP_REPLY_OK;
        } catch (const std::exception&) {
            header[MNM_MAP_RESULT] = MNM_MAP_REPLY_REFUSED;
        }
        completed = request;
        __atomic_store_n(header + MNM_MAP_RESPONSE, completed, __ATOMIC_RELEASE);
        wake.signal(completed);
    }
} catch (const std::exception&) {
    return 1;
}
