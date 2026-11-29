#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace mnm::reconstruction { struct RouteWorldSnapshot; }

namespace mnm::movement {
enum class RouteTerrainInput { request, catalog, projection };
// Binds a route request to a committed terrain projection from this session.
class RouteTerrainCache {
public:
    explicit RouteTerrainCache(const char* channel);
    ~RouteTerrainCache();
    RouteTerrainCache(const RouteTerrainCache&)=delete;
    RouteTerrainCache& operator=(const RouteTerrainCache&)=delete;

    RouteTerrainInput use(reconstruction::RouteWorldSnapshot& world, std::uint32_t required_sequence);
    std::uint32_t generation() const;
    std::uint32_t revision() const;

private:
    std::uint32_t committed() const;
    void bind(std::uint32_t sequence);

    std::filesystem::path path_;
    const std::uint8_t* ring_ = nullptr;
    const std::uint8_t* snapshot_ = nullptr;
    std::size_t size_ = 0;
    std::uint32_t sequence_ = 0;
};
}
