#pragma once
#include "../gameplay-hud/hud_snapshot.hpp"
#include "native_viewport_projection.hpp"
#include "../../protocols/include/mnm/minimap_visibility_v4.h"
#include "../../protocols/include/mnm/published_light_reader.hpp"
#include "../../reconstruction/rendering/published_visibility.hpp"
#include <QDir>
#include <QString>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// Read-only consumer of the supervised minimap-terrain.bin (MNMMAP01/04/05) and
// published-light.bin channels. Zero writes, zero locking contention with the
// minimap worker or Chaos.exe; caches decoded terrain until MNM_MAP_RESPONSE advances.
class LiveMinimapReader {
public:
    LiveMinimapReader() = default;
    ~LiveMinimapReader() { close(); }
    LiveMinimapReader(const LiveMinimapReader&) = delete;
    LiveMinimapReader& operator=(const LiveMinimapReader&) = delete;

    void close() {
        if (mapping_) {
            munmap(const_cast<std::uint8_t*>(mapping_), mappingSize_);
            mapping_ = nullptr;
            mappingSize_ = 0;
        }
        light_.reset();
        version_ = 0;
        lastResponse_ = 0;
        lastLightSerial_ = 0;
        cachedLightGen_ = 0;
        cachedLightLayers_ = 0;
        cachedFogEnabled_ = false;
        cachedConcealed_ = 0;
        cachedPackedPlanes_.clear();
        cached_.reset();
        evidenceDir_.clear();
    }

    bool open(const QString& evidenceDir) {
        close();
        evidenceDir_ = evidenceDir;
        return tryAttach();
    }

    std::optional<mnm::hud::HudMinimapSnapshot> read(QSize nativeViewportSize = {},
                                                     std::optional<unsigned> orientationOverride = std::nullopt) {
        if (!mapping_ && !evidenceDir_.isEmpty()) {
            tryAttach();
        }
        if (!mapping_) return std::nullopt;

        const auto* header = reinterpret_cast<const std::uint32_t*>(mapping_);
        const auto response = __atomic_load_n(header + MNM_MAP_RESPONSE, __ATOMIC_ACQUIRE);
        if (!response) return cached_;
        if (response == lastResponse_ && cached_) {
            refreshLiveLight();
            applyDynamicViewportFootprint(*cached_, nativeViewportSize, orientationOverride);
            return cached_;
        }

        // If a new request is actively being written by PE32, keep the prior clean snapshot.
        const auto requestBefore = __atomic_load_n(header + MNM_MAP_REQUEST, __ATOMIC_ACQUIRE);
        if (requestBefore > response) return cached_;

        const auto width = header[MNM_MAP_GRID_WIDTH];
        const auto height = header[MNM_MAP_GRID_HEIGHT];
        const auto centerX = header[MNM_MAP_CENTER_X];
        const auto centerY = header[MNM_MAP_CENTER_Y];
        const auto orientation = header[MNM_MAP_ORIENTATION];
        if (width < 2u || width > 256u || height < 1u || height > 256u ||
            centerX >= width || centerY >= height || orientation > 3u) {
            return cached_;
        }

        const bool sampleVisibility = version_ >= 4u;
        const auto fogEnabled = sampleVisibility ? header[MNM_MAP_FOG_ENABLED] : 0u;
        const auto concealedRaw = sampleVisibility ? header[MNM_MAP_CONCEALED_SAMPLE] : 0u;
        if (fogEnabled > 1u) return cached_;
        std::int32_t concealed = 0;
        std::memcpy(&concealed, &concealedRaw, sizeof concealed);
        const mnm::reconstruction::MinimapFog fog{fogEnabled != 0u, concealed};

        const std::uint8_t* lightPlane = nullptr;
        std::uint32_t lightSerial = 0u;
        std::uint32_t planes = 0u;
        if (version_ >= 5u && light_) {
            lightSerial = header[MNM_MAP_LIGHT_SERIAL];
            if (lightSerial) {
                const auto layers = header[MNM_MAP_LIGHT_LAYERS];
                planes = (layers + 1u) / 2u;
                try {
                    lightPlane = light_->bind(lightSerial, header[MNM_MAP_LIGHT_GENERATION],
                                              header[MNM_MAP_LIGHT_TICK], width, height, layers);
                } catch (...) {
                    return cached_;
                }
            }
        }

        const std::size_t count = std::size_t(width) * std::size_t(height);
        mnm::hud::HudMinimapSnapshot snap;
        snap.mapWidth = int(width);
        snap.mapHeight = int(height);
        snap.orientation = orientation & 3u;
        snap.cameraCenter = mnm::hud::CellCoord{int(centerX), int(centerY), 0};
        snap.terrainRgb565.resize(count);
        if (sampleVisibility) {
            snap.visibility.resize(count);
        }

        const std::uint8_t* cell = mapping_ + MNM_MAP_CELLS;
        const std::uint8_t* packedPlanes = cell + 2u * count;
        for (std::size_t i = 0; i < count; ++i, cell += lightPlane ? 2u : 3u) {
            snap.terrainRgb565[i] = static_cast<std::uint16_t>(cell[0] | (cell[1] << 8));
            if (sampleVisibility) {
                std::uint8_t sample = 0u;
                if (lightPlane) {
                    const unsigned plane = (packedPlanes[i / 2u] >> ((i & 1u) * 4u)) & 15u;
                    if (plane >= planes) return cached_;
                    sample = lightPlane[std::size_t(plane) * count + i];
                } else {
                    sample = cell[2];
                }
                snap.visibility[i] = fog.hidden(sample) ? 0u : 2u;
            }
        }

        QSize effectiveVp = nativeViewportSize;
        if (effectiveVp.width() < 160 || effectiveVp.height() < 120) {
            if (version_ >= 4u && mappingSize_ >= MNM_MAP_COMPOSITION_BYTES) {
                const auto* comp = header + MNM_MAP_COMPOSITION_OFFSET / 4u;
                const auto vw = comp[MNM_MAP_VIEWPORT_WIDTH];
                const auto vh = comp[MNM_MAP_VIEWPORT_HEIGHT];
                if (vw >= 160u && vw <= 8192u && vh >= 120u && vh <= 8192u) {
                    effectiveVp = QSize(int(vw), int(vh));
                }
            }
        }
        if (effectiveVp.width() < 160 || effectiveVp.height() < 120) {
            effectiveVp = QSize(800, 448);
        }
        lastPe32Viewport_ = effectiveVp;
        applyDynamicViewportFootprint(snap, nativeViewportSize, orientationOverride);

        // Verify no torn read against published light or incoming request.
        if (lightPlane && !light_->current(lightSerial)) return cached_;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(header + MNM_MAP_REQUEST, __ATOMIC_ACQUIRE) != requestBefore ||
            __atomic_load_n(header + MNM_MAP_RESPONSE, __ATOMIC_ACQUIRE) != response) {
            return cached_;
        }

        lastResponse_ = response;
        lastLightSerial_ = lightSerial;
        cachedFogEnabled_ = fog.enabled;
        cachedConcealed_ = fog.concealed;
        if (lightPlane && planes > 0u) {
            cachedLightGen_ = header[MNM_MAP_LIGHT_GENERATION];
            cachedLightLayers_ = header[MNM_MAP_LIGHT_LAYERS];
            const std::size_t packedBytes = (count + 1u) / 2u;
            cachedPackedPlanes_.assign(packedPlanes, packedPlanes + packedBytes);
        } else {
            cachedLightGen_ = 0u;
            cachedLightLayers_ = 0u;
            cachedPackedPlanes_.clear();
        }
        cached_ = std::move(snap);
        return cached_;
    }

private:
    bool tryAttach() {
        if (evidenceDir_.isEmpty()) return false;
        const QString mapPath = QDir(evidenceDir_).filePath(QStringLiteral("minimap-terrain.bin"));
        const int fd = ::open(mapPath.toLocal8Bit().constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) return false;
        struct stat info{};
        if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < qint64(MNM_MAP_WIRE_BYTES)) {
            ::close(fd);
            return false;
        }
        const std::size_t size = std::size_t(info.st_size);
        void* view = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
        ::close(fd);
        if (view == MAP_FAILED) return false;

        const auto* bytes = static_cast<const std::uint8_t*>(view);
        const auto* words = reinterpret_cast<const std::uint32_t*>(bytes);
        std::uint32_t ver = 0u;
        if (std::memcmp(bytes, MNM_MAP_LIGHT_MAGIC, 8) == 0 &&
            words[MNM_MAP_VERSION] == MNM_MAP_LIGHT_VERSION &&
            size == MNM_MAP_LIGHT_BYTES) {
            ver = 5u;
        } else if (std::memcmp(bytes, MNM_MAP_VISIBILITY_MAGIC, 8) == 0 &&
                   words[MNM_MAP_VERSION] == MNM_MAP_VISIBILITY_VERSION &&
                   size == MNM_MAP_VISIBILITY_BYTES) {
            ver = 4u;
        } else if (std::memcmp(bytes, MNM_MAP_WIRE_MAGIC, 8) == 0 &&
                   words[MNM_MAP_VERSION] == MNM_MAP_WIRE_VERSION &&
                   size == MNM_MAP_WIRE_BYTES) {
            ver = 1u;
        } else {
            munmap(view, size);
            return false;
        }

        if (ver == 5u) {
            const QString lightPath = QDir(evidenceDir_).filePath(QStringLiteral("published-light.bin"));
            try {
                light_ = std::make_unique<mnm::protocol::PublishedLightReader>(
                    lightPath.toLocal8Bit().constData());
            } catch (...) {
                munmap(view, size);
                return false;
            }
        }
        mapping_ = bytes;
        mappingSize_ = size;
        version_ = ver;
        return true;
    }

    void applyDynamicViewportFootprint(mnm::hud::HudMinimapSnapshot& snap,
                                       QSize nativeViewportSize,
                                       std::optional<unsigned> orientationOverride) const {
        if (orientationOverride) {
            snap.orientation = (*orientationOverride) & 3u;
        }
        const QSize vp = (nativeViewportSize.width() >= 160 && nativeViewportSize.height() >= 120)
            ? nativeViewportSize
            : (lastPe32Viewport_.isValid() ? lastPe32Viewport_ : QSize(800, 448));
        const auto fp = computeMinimapViewportFootprint(
            snap.mapWidth, snap.mapHeight, snap.orientation,
            double(snap.cameraCenter.x) + 0.5, double(snap.cameraCenter.y) + 0.5, vp);
        if (fp.valid) {
            snap.cameraViewportQuad = fp.quad;
            snap.cameraViewportCells = fp.bounds;
        }
    }

    void refreshLiveLight() {
        if (!light_ || !cached_ || cachedPackedPlanes_.empty() || !cachedLightGen_ || !cachedLightLayers_) {
            return;
        }
        const auto cur = light_->latest();
        if (!cur.serial || cur.serial == lastLightSerial_ ||
            cur.generation != cachedLightGen_ ||
            cur.width != std::uint32_t(cached_->mapWidth) ||
            cur.height != std::uint32_t(cached_->mapHeight) ||
            cur.layers != cachedLightLayers_) {
            return;
        }
        const std::size_t count = std::size_t(cached_->mapWidth) * std::size_t(cached_->mapHeight);
        const std::uint32_t planes = (cur.layers + 1u) / 2u;
        if (!planes || cachedPackedPlanes_.size() < (count + 1u) / 2u) return;
        std::vector<std::uint8_t> vis(count);
        const mnm::reconstruction::MinimapFog fog{cachedFogEnabled_, cachedConcealed_};
        for (std::size_t i = 0; i < count; ++i) {
            const unsigned plane = (cachedPackedPlanes_[i / 2u] >> ((i & 1u) * 4u)) & 15u;
            if (plane >= planes) return;
            const std::uint8_t sample = cur.samples[std::size_t(plane) * count + i];
            vis[i] = fog.hidden(sample) ? 0u : 2u;
        }
        if (!light_->current(cur.serial)) return;
        cached_->visibility = std::move(vis);
        lastLightSerial_ = cur.serial;
    }

    QString evidenceDir_;
    const std::uint8_t* mapping_ = nullptr;
    std::size_t mappingSize_ = 0;
    std::uint32_t version_ = 0;
    std::uint32_t lastResponse_ = 0;
    QSize lastPe32Viewport_;
    std::uint32_t lastLightSerial_ = 0;
    std::uint32_t cachedLightGen_ = 0;
    std::uint32_t cachedLightLayers_ = 0;
    bool cachedFogEnabled_ = false;
    std::int32_t cachedConcealed_ = 0;
    std::vector<std::uint8_t> cachedPackedPlanes_;
    std::unique_ptr<mnm::protocol::PublishedLightReader> light_;
    std::optional<mnm::hud::HudMinimapSnapshot> cached_;
};
