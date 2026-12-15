#include "terrain_traversal.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
namespace mnm::reconstruction {
namespace {
std::int32_t narrow(std::int64_t n){
    if(n<std::numeric_limits<std::int32_t>::min() || n>std::numeric_limits<std::int32_t>::max())
        throw std::out_of_range("Terrain traversal arithmetic overflow");
    return std::int32_t(n);
}
std::int64_t wrap(std::int64_t coordinate, std::int64_t period) {
    const auto remainder = coordinate % period;
    return remainder < 0 ? remainder + period : remainder;
}
}
TerrainViewProjection::TerrainViewProjection(std::uint32_t width,
        std::uint32_t height, const TerrainCamera& inputCamera) : view_(inputCamera.view) {
    if (!width || !height || width > 128 || height > 128 || inputCamera.view > 3)
        throw std::invalid_argument("Unsupported terrain projection domain");
    const TerrainCamera c = clampTerrainCameraWindow(width, height, inputCamera);

    periodX_ = std::int32_t(width) * 32;
    periodY_ = std::int32_t(height) * 32;
    const auto diagonal = std::int64_t(c.diagonal);
    const auto offsetX = c.view == 1 || c.view == 2 ? diagonal : -diagonal;
    const auto offsetY = c.view >= 2 ? diagonal : -diagonal;
    start_ = {std::int32_t(wrap(c.column + offsetX, width)),
              std::int32_t(wrap(c.row + offsetY, height))};

    const auto sum = narrow(std::int64_t(c.f45) + c.f49);
    const auto difference = narrow(std::int64_t(c.f45) - c.f49);
    const auto x = narrow(std::int64_t(c.f11) + c.f51 / 2);
    const auto y = narrow(std::int64_t(c.f15) + 16 * (std::int64_t(c.f41) - 2 * diagonal)
                          + c.f55 / 2 + c.f4d);
    const auto halfSum = std::int64_t(std::uint32_t(sum) >> 1);
    switch (view_) {
    case 0:
        origin_ = {narrow(std::int64_t(x) - difference), narrow(y - halfSum)};
        break;
    case 1:
        origin_ = {narrow(std::int64_t(x) - sum),
                   narrow(std::int64_t(y) + difference / 2)};
        break;
    case 2:
        origin_ = {narrow(std::int64_t(x) + difference), narrow(y + halfSum)};
        break;
    case 3:
        origin_ = {narrow(std::int64_t(x) + sum),
                   narrow(std::int64_t(y) - difference / 2)};
        break;
    }
}
std::array<std::int32_t,2> TerrainViewProjection::project(
        std::int32_t x, std::int32_t y, std::int32_t z) const {
    const auto dx = std::int64_t(x) - start_[0] * 32;
    const auto dy = std::int64_t(y) - start_[1] * 32;
    std::int64_t row = 0, column = 0;
    switch (view_) {
    case 0: row = wrap(dy, periodY_);      column = wrap(dx, periodX_); break;
    case 1: row = wrap(32 - dx, periodX_); column = wrap(dy, periodY_); break;
    case 2: row = wrap(32 - dy, periodY_); column = wrap(32 - dx, periodX_); break;
    case 3: row = wrap(dx, periodX_);      column = wrap(32 - dy, periodY_); break;
    }
    return {narrow(origin_[0] + column - row),
            narrow(origin_[1] + (row + column) / 2 - z)};
}
std::vector<TerrainVisit> traverseTerrain(std::uint32_t width,std::uint32_t height,
 std::uint32_t layers,const TerrainCamera& c,TerrainViewport v,
 const std::function<std::array<std::uint16_t,2>(std::uint32_t,std::uint32_t,std::uint32_t)>& flags){
    if(!flags)throw std::invalid_argument("Unsupported terrain camera/grid domain");
    std::vector<TerrainVisit> result;
    traverseTerrainInto(width,height,layers,c,v,flags,result);
    return result;
}
std::vector<TerrainVisit> traverseOwnedTerrain(std::uint32_t width,std::uint32_t height,
 std::uint32_t layers,const TerrainCamera& camera,TerrainViewport viewport,
 const std::vector<std::array<std::uint16_t,2>>& flags){
 if(!width || width>128 || !height || height>128 || !layers || layers>32 ||
    flags.size()!=std::size_t(width)*height*layers)
  throw std::invalid_argument("Owned terrain flag extent");
 std::vector<TerrainVisit> result;
 traverseTerrainInto(width,height,layers,camera,viewport,[&](auto x,auto y,auto z){
  return flags.at((std::size_t(z)*height+y)*width+x);
 },result);
 return result;
}
}
