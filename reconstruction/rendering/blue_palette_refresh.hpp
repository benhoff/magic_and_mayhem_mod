#pragma once
#include "palette_power.hpp"
#include "palette_shading.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace mnm::reconstruction {

inline int bluePaletteInteger(long double value) {
    if (!std::isfinite(value) || value < -2147483648.L || value >= 2147483648.L)
        return -2147483647 - 1;
    return int(value);
}

// Recovered 584430/589280 World-entry tint, independent of PE32 node storage.
template<class ReadColour, class WriteWord>
void writeRefreshedBluePalette(unsigned half, double intensityPower, double intensity,
                               double saturation, const std::array<double,3>& tint,
                               bool wide, bool rgb555, bool roundBlueToBinary64,
                               ReadColour readColour, WriteWord writeWord) {
    using U = unsigned;
    const U tables = wide ? half + 1 : half * 2 + 1;
    for (U table = 0; table < tables; ++table) {
      const long double factor =
          table < half ? paletteDarkPower((127 * half - 127 * table) / half, intensityPower) : 0.L;
      const long double intensityScale =
          table < half
              ? (static_cast<long double>(intensity) /
                 (static_cast<long double>(intensity) + factor))
              : 0.L;
      const long double satScale =
          table < half
              ? (factor / (static_cast<long double>(saturation) + factor))
              : 0.L;
      for (U color = 0; color < 256; ++color) {
        std::array<int, 3> v;
        for (U c = 0; c < 3; ++c)
          v[c] = readColour(color, c);
        if (table < half) {
          if (v[0] || v[1] || v[2]) {
            const double luminance =
                wide ? (double(v[2]) * double(.11) + double(v[1]) * double(.59)) +
                           double(v[0]) * double(.3)
                     : (double(v[0]) * double(.3) + double(v[2]) * double(.11)) +
                           double(v[1]) * double(.59);
            const long double lumL = static_cast<long double>(luminance);
            for (auto &ch : v)
              ch = ch ? bluePaletteInteger(
                            intensityScale *
                            ((lumL - ch) * satScale + ch))
                      : 0;
          }
        } else if (table > half)
          for (auto &ch : v)
            ch += ((255 - ch) * (table - half)) / half;
        if (v[0] || v[1] || v[2]) {
          const auto before = v;
          const long double sum = v[0] + v[1] + v[2], green = sum * tint[1];
          const double blue = double(sum * tint[2]);
          if (before[0]) {
            const auto tintedRed = (sum * tint[0]) *
                               (static_cast<long double>(before[0]) / sum) +
                           before[0];
            v[0] = bluePaletteInteger(roundBlueToBinary64 ? double(tintedRed) : tintedRed);
          }
          if (before[1]) {
            const auto tintedGreen = (static_cast<long double>(before[1]) / sum) * green +
                           before[1];
            v[1] = bluePaletteInteger(roundBlueToBinary64 ? double(tintedGreen) : tintedGreen);
          }
          if (before[0] || before[1]) {
            const auto tintedBlue=(static_cast<long double>(before[2]) / sum)*blue+before[2];
            // The live binary64 result is rounded before the original integer
            // conversion. The isolated PE32 provider uses its own FP context.
            v[2]=bluePaletteInteger(roundBlueToBinary64?double(tintedBlue):tintedBlue);
          }
          for (auto &ch : v)
            ch = std::clamp(ch, 0, 255);
        }
        const U value =
            rgb555 ? ((v[0] & 248) << 7) | ((v[1] & 248) << 2) | (v[2] >> 3)
                   : ((v[0] & 248) << 8) | ((v[1] & 252) << 3) | (v[2] >> 3);
        writeWord(table, color, std::uint16_t(value));
      }
    }
}
struct BlueTerrainPaletteConfig {
    int intensityLevel, saturationLevel;
    double saturationPower;
    std::array<double,3> tint;
};

inline ShadedPalette buildRefreshedBlueTerrainPalette(
    const PaletteRgb& rgb, PaletteShadingConfig terrain, const BlueTerrainPaletteConfig& blue,
    bool wide = true) {
    if (terrain.count<2 || terrain.count>256 || (terrain.count&(terrain.count-1)) ||
        !std::isfinite(terrain.intensityPower) || terrain.intensityPower<0 || terrain.intensityPower>1000 ||
        !std::isfinite(blue.saturationPower) || blue.saturationPower<0 || blue.saturationPower>1000 ||
        blue.intensityLevel<1 || blue.intensityLevel>1000 || blue.saturationLevel<1 || blue.saturationLevel>1000 ||
        !std::all_of(blue.tint.begin(),blue.tint.end(),[](double value) {
            return std::isfinite(value) && std::abs(value)<=1000.;
        }))
        throw std::invalid_argument("Unsupported refreshed terrain palette configuration");
    // World entry uses the normal intensity exponent and the underwater
    // intensity level, saturation level and saturation exponent.
    const auto intensity=double(paletteDarkPower(blue.intensityLevel,terrain.intensityPower));
    const auto saturation=double(paletteDarkPower(blue.saturationLevel,blue.saturationPower));
    if (!std::isfinite(intensity) || intensity<=0 || !std::isfinite(saturation) || saturation<=0)
        throw std::invalid_argument("Invalid refreshed terrain palette powers");
    ShadedPalette result;
    result.neutral=(terrain.count-1)/2;
    for (auto count=terrain.count;count<256;count*=2) ++result.shift;
    result.tables.resize(wide ? result.neutral+1 : result.neutral*2+1);
    writeRefreshedBluePalette(unsigned(result.neutral),terrain.intensityPower,intensity,saturation,
        blue.tint,wide,false,true,
        [&](unsigned colour,unsigned channel){return rgb[colour][channel];},
        [&](unsigned table,unsigned colour,std::uint16_t value){result.tables[table][colour]=value;});
    return result;
}

}
