#include "live_terrain_world.hpp"
#include "terrain_raster_sources.hpp"
#include "mnm/world_terrain_snapshot_v1.h"
#include "mnm/world_terrain_plan_v1.h"
#include "mnm/world_terrain_draws_v1.h"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace mnm;
std::uint32_t word(const std::uint8_t* p) {
    return p[0] | std::uint32_t(p[1])<<8 | std::uint32_t(p[2])<<16 |
           std::uint32_t(p[3])<<24;
}

assets::VisualResource loadTerrain(const char* path, const std::string& name, assets::Bytes* encoded=nullptr) {
    using File = std::unique_ptr<assets::AssetFile>;
    auto root = assets::AssetStore::create(path);
    auto* store = std::get_if<assets::AssetStore>(&root);
    if (!store)
        throw std::runtime_error("Cannot open terrain asset root");
    auto art = store->open(name+"/Terrain.spr");
    auto definitions = store->open(name+"/Terrain.ttd");
    if (!std::holds_alternative<File>(art) || !std::holds_alternative<File>(definitions))
        throw std::runtime_error("Cannot open terrain SPR/TTD pair");
    auto bytes = assets::readWhole(*std::get<File>(art), 32*1024*1024);
    auto* source = std::get_if<assets::Bytes>(&bytes);
    if (!source) throw std::runtime_error("Cannot read terrain SPR");
    auto sprite = assets::decodeSprite(*source);
    auto catalog = assets::loadTerrainCatalog(*std::get<File>(definitions));
    if (!std::holds_alternative<assets::Sprite>(sprite) ||
        !std::holds_alternative<assets::TerrainCatalog>(catalog))
        throw std::runtime_error("Cannot decode terrain SPR/TTD pair");
    assets::VisualResource resource;
    resource.revision = 1;
    resource.image = std::move(std::get<assets::Sprite>(sprite));
    resource.terrainCatalog = std::move(std::get<assets::TerrainCatalog>(catalog));
    if (encoded) *encoded = std::move(*source);
    return resource;
}

volatile std::sig_atomic_t stopWorker = 0;
void stop(int) { stopWorker = 1; }

class PlanChannel {
public:
    explicit PlanChannel(const char* name, std::uint32_t length=MNM_WP_BYTES) :length(length) {
        const int fd = open(name, O_RDWR|O_NOFOLLOW|O_CLOEXEC);
        if (fd<0)
            throw std::runtime_error("Cannot open World terrain plan channel");
        struct stat info{};
        void* map = MAP_FAILED;
        if (fstat(fd, &info)==0 && S_ISREG(info.st_mode) && info.st_size==length)
            map = mmap(nullptr, length, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (map==MAP_FAILED)
            throw std::runtime_error("Invalid World terrain plan mapping");
        bytes = static_cast<std::uint8_t*>(map);
    }
    ~PlanChannel() { munmap(bytes, length); }
    PlanChannel(const PlanChannel&) = delete;
    PlanChannel& operator=(const PlanChannel&) = delete;

    std::uint32_t* atomic(unsigned offset) const {
        return reinterpret_cast<std::uint32_t*>(bytes+offset);
    }
    void put(unsigned offset, std::uint32_t value) {
        for (unsigned i=0; i<4; ++i)
            bytes[offset+i] = static_cast<std::uint8_t>(value>>(8*i));
    }
    std::uint8_t* bytes;
private:
    std::uint32_t length;
};

void serve(const char* path, const char* root, const char* sources) {
    std::signal(SIGTERM, stop);
    std::signal(SIGINT, stop);
    PlanChannel channel(path);
    if (std::memcmp(channel.bytes, MNM_WP_MAGIC, 8)!=0 ||
        word(channel.bytes+8)!=MNM_WP_BYTES || word(channel.bytes+MNM_WP_TURN))
        throw std::runtime_error("Invalid World terrain plan channel header");
    std::unique_ptr<PlanChannel> catalog;
    std::uint8_t* draws=nullptr;
    if (sources) {
        const auto extent=std::filesystem::file_size(sources);
        if (extent!=MNM_TS_BYTES && extent!=MNM_TD_BYTES)
            throw std::runtime_error("Invalid World terrain source mapping extent");
        catalog = std::make_unique<PlanChannel>(sources,static_cast<std::uint32_t>(extent));
        if (extent==MNM_TD_BYTES) {
            draws=catalog->bytes+MNM_TD_OFFSET;
            if (std::memcmp(draws,MNM_TD_MAGIC,8))
                throw std::runtime_error("Invalid World terrain draw mapping");
        }
        if (std::memcmp(catalog->bytes,MNM_TS_MAGIC,8) ||
            word(catalog->bytes+8)!=extent ||
            word(catalog->bytes+MNM_TS_USED)!=MNM_TS_DATA)
            throw std::runtime_error("Invalid World terrain source catalog header");
    }
    __atomic_store_n(channel.atomic(MNM_WP_READY), 1, __ATOMIC_RELEASE);
    assets::ResourceId id{assets::ResourceKind::terrain, {}};
    assets::VisualResource resource;
    std::unique_ptr<scene::TerrainRasterSources> rasterSources;
    std::vector<scene::LiveTerrainBodyRow> pendingSources;
    std::size_t nextSource = 0;
    std::uint32_t last = 0;
    while (!stopWorker) {
        auto state = __atomic_load_n(channel.atomic(MNM_WP_STATE), __ATOMIC_ACQUIRE);
        if (state==MNM_WP_RETIRED)
            break;
        if (state!=MNM_WP_REQUEST) {
            if (nextSource<pendingSources.size())
                rasterSources->prepare(pendingSources[nextSource++]);
            else
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            continue;
        }
        pendingSources.clear();
        nextSource = 0;
        const auto turn = word(channel.bytes+MNM_WP_TURN);
        const auto size = word(channel.bytes+MNM_WP_REQUEST_BYTES);
        auto* payload = channel.bytes+MNM_WP_HEADER;
        std::uint32_t count = 0;
        if (turn!=last+1 || size<MNM_WT_HEADER || size>MNM_WP_BYTES-MNM_WP_HEADER ||
            word(payload+MNM_WT_SIZE)!=size ||
            std::uint64_t(word(payload+MNM_WT_MAP_BYTES))+word(payload+MNM_WT_LIGHT_BYTES)+MNM_WT_HEADER!=size)
            throw std::runtime_error("Invalid World terrain planning request extent or sequence");
        last = turn;
        try {
            const auto input = scene::decodeLiveTerrainWorldInput(assets::Bytes(payload,payload+size));
            if (id.name!=input.map.mapLabel) {
                assets::Bytes encoded;
                auto loaded = loadTerrain(root, input.map.mapLabel,catalog?&encoded:nullptr);
                rasterSources.reset();
                id.name = input.map.mapLabel;
                resource = std::move(loaded);
                if (catalog) rasterSources = std::make_unique<scene::TerrainRasterSources>(
                    catalog->bytes,std::move(encoded),std::get<assets::Sprite>(resource.image));
            }
            const bool transfer = rasterSources && word(catalog->bytes+MNM_TS_REQUEST)==turn;
            if (transfer) rasterSources->settings(catalog->bytes+MNM_TS_SETTINGS);
            auto plan = scene::planLiveTerrainWorld(input, id, resource);
            if (plan.bodies.size()>MNM_WT_MAX_QUEUE)
                throw std::invalid_argument("World terrain plan has too many bodies");
            count = static_cast<std::uint32_t>(plan.bodies.size());
            for (std::uint32_t i=0; i<count; ++i) {
                const auto& body = plan.bodies[i];
                const auto& draw = body.draw;
                const auto at = MNM_WP_HEADER+i*MNM_WP_ROW;
                channel.put(at, body.cell);
                channel.put(at+4, draw.frame);
                channel.put(at+8, draw.key);
                channel.put(at+12, draw.anchorX);
                channel.put(at+16, draw.anchorY);
                channel.put(at+20, (std::uint32_t(body.palette)<<16) | std::uint16_t(draw.shade));
                channel.put(at+24, draw.depth.x);
                channel.put(at+28, draw.depth.y);
                channel.put(at+32, draw.depth.height);
                channel.put(at+36, draw.depth.priority);
                if (transfer) {
                    const auto handle=rasterSources->known(body);
                    catalog->put(MNM_TS_ROWS+i*4,handle);
                    if (draws) {
                        const auto placement=MNM_TD_OFFSET+MNM_TD_ROWS+i*MNM_TD_ROW_BYTES;
                        catalog->put(placement,handle);
                        catalog->put(placement+4,draw.anchorX);
                        catalog->put(placement+8,draw.anchorY);
                    }
                }
            }
            if (transfer) {
                if (draws) {
                    catalog->put(MNM_TD_OFFSET+MNM_TD_COUNT,count);
                    __atomic_store_n(catalog->atomic(MNM_TD_OFFSET+MNM_TD_TURN),turn,__ATOMIC_RELEASE);
                }
                catalog->put(MNM_TS_REPLY,turn);
                pendingSources=std::move(plan.bodies);
            }
        } catch (const std::invalid_argument&) {
            // Validly framed but outside the native planner's domain.
        } catch (const std::runtime_error&) {
            // Missing or incompatible local assets leave the original route available.
        }
        channel.put(MNM_WP_COUNT, count);
        channel.put(MNM_WP_COMMIT, turn);
        if (count)
            __atomic_add_fetch(channel.atomic(MNM_WP_BUILT), 1, __ATOMIC_RELAXED);
        __atomic_compare_exchange_n(channel.atomic(MNM_WP_STATE), &state, MNM_WP_REPLY,
                                    false, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
    }
    __atomic_store_n(channel.atomic(MNM_WP_READY), 0, __ATOMIC_RELEASE);
}

void verify(const char* path, const assets::ResourceId& id, const assets::VisualResource& resource) {
    std::ifstream input(path,std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot open World terrain journal");
    std::size_t count=0, bodies=0;
    std::uint32_t generation=0, revision=0;
    for (;;) {
        assets::Bytes record(MNM_WT_HEADER);
        input.read(reinterpret_cast<char*>(record.data()), record.size());
        if (input.eof() && !input.gcount())
            break;
        if (!input || ++count>MNM_WT_MAX_FRAMES)
            throw std::runtime_error("Truncated or over-limit World terrain journal");
        const auto size=word(record.data()+MNM_WT_SIZE);
        if (size<MNM_WT_HEADER+MNM_WT_TRAILER || size>MNM_WT_MAX_RECORD)
            throw std::runtime_error("World terrain journal record extent");
        record.resize(size);
        if (!input.read(reinterpret_cast<char*>(record.data()+MNM_WT_HEADER), size-MNM_WT_HEADER))
            throw std::runtime_error("Truncated World terrain journal payload");
        const auto result = scene::verifyLiveTerrainWorld(record, id, resource);
        if (result.world!=count || result.mapGeneration<generation ||
            (result.mapGeneration==generation && result.mapRevision<=revision))
            throw std::runtime_error("World terrain journal sequence or map revision");
        generation=result.mapGeneration;
        revision=result.mapRevision;
        bodies+=result.bodies.size();
        const auto reordered=std::count_if(result.bodies.begin(),result.bodies.end(),
            [](const auto& row){return row.submissionSlot!=row.sortedSlot;});
        std::cout << "World " << result.world << " map " << generation << " revision " << revision
                  << " tick " << result.tick << " bodies " << result.bodies.size() << " of "
                  << result.queueSize << " moved " << reordered << " absent-layer writes "
                  << result.flagWrites.size() << " original ground candidate "
                  << result.picking.column << ',' << result.picking.row << ',' << result.picking.layer << '\n';
    }
    if (!input.eof() || !bodies)
        throw std::runtime_error("No verified indexed terrain bodies");
}
}

int main(int argc, char** argv) try {
    if ((argc==4 || argc==5) && std::string_view(argv[1])=="--serve") {
        serve(argv[2], argv[3], argc==5?argv[4]:nullptr);
        return 0;
    }
    if (argc!=4)
        throw std::invalid_argument("Usage: mnm-verify-live-terrain-world JOURNAL ASSET_ROOT TERRAIN_DIRECTORY or --serve CHANNEL ASSET_ROOT [SOURCE_CATALOG]");
    const mnm::assets::ResourceId id{mnm::assets::ResourceKind::terrain, argv[3]};
    verify(argv[1], id, loadTerrain(argv[2], id.name));
    return 0;
} catch (const std::exception& failure) {
    std::cerr << failure.what() << '\n';
    return 1;
}
