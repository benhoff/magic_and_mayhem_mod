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

inline int bluePaletteIntegerDouble(double value) {
    if (!std::isfinite(value) || value < -2147483648.0 || value >= 2147483648.0)
        return -2147483647 - 1;
    return int(value);
}

inline bool bluePaletteNearInteger(double x) {
    if (!std::isfinite(x))
        return true;
    return std::abs(x - std::nearbyint(x)) < 1e-10;
}

inline bool bluePaletteNearQuantBoundary(double x, int stepMask) {
    if (!std::isfinite(x))
        return true;
    const double r = std::nearbyint(x);
    if (std::abs(x - r) >= 1e-10)
        return false;
    if (r < 0.0 || r > 255.0)
        return false;
    return (int(r) & stepMask) == 0;
}

// Recovered 584430/589280 World-entry tint, independent of PE32 node storage.
template<class ReadColour, class WriteWord>
void writeRefreshedBluePalette(unsigned half, double intensityPower, double intensity,
                               double saturation, const std::array<double,3>& tint,
                               bool wide, bool rgb555, bool roundBlueToBinary64,
                               ReadColour readColour, WriteWord writeWord) {
    using U = unsigned;
    const U tables = wide ? half + 1 : half * 2 + 1;
    const double tint0 = tint[0], tint1 = tint[1], tint2 = tint[2];
    const int gMask = rgb555 ? 7 : 3;

    // Tiny direct-mapped cache for rare exact long-double tint boundary fallbacks
    // (avoids repeating software binary128 divisions across 128 tables on aarch64).
    struct TintFallbackSlot {
        std::uint32_t key = 0xFFFFFFFFu;
        int val = 0;
    };
    constexpr std::size_t kTintCacheSize = 2048u;
    std::array<TintFallbackSlot, kTintCacheSize> tintCache{};
    auto lookupTintExact = [&](unsigned ch, int beforeCh, int sumI) -> int {
        const bool cacheable =
            beforeCh >= 0 && beforeCh <= 255 && sumI >= 1 && sumI <= 765;
        std::uint32_t key = 0xFFFFFFFFu;
        std::size_t idx = 0u;
        if (cacheable) {
            key = (ch << 20) | (std::uint32_t(beforeCh) << 11) | std::uint32_t(sumI);
            idx = ((key * 2654435761u) >> 21) & (kTintCacheSize - 1u);
            if (tintCache[idx].key == key)
                return tintCache[idx].val;
        }
        const long double sumL = sumI;
        int res = 0;
        if (ch == 0u) {
            const auto tintedRed =
                (sumL * tint0) * (static_cast<long double>(beforeCh) / sumL) + beforeCh;
            res = bluePaletteInteger(roundBlueToBinary64 ? double(tintedRed) : tintedRed);
        } else if (ch == 1u) {
            const auto tintedGreen =
                (static_cast<long double>(beforeCh) / sumL) * (sumL * tint1) + beforeCh;
            res = bluePaletteInteger(roundBlueToBinary64 ? double(tintedGreen) : tintedGreen);
        } else {
            const double blue = double(sumL * tint2);
            const auto tintedBlue =
                (static_cast<long double>(beforeCh) / sumL) * blue + beforeCh;
            // The live binary64 result is rounded before the original integer
            // conversion. The isolated PE32 provider uses its own FP context.
            res = bluePaletteInteger(roundBlueToBinary64 ? double(tintedBlue) : tintedBlue);
        }
        if (cacheable)
            tintCache[idx] = {key, res};
        return res;
    };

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
      const double intensityScaleD = double(intensityScale);
      const double satScaleD = double(satScale);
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
            for (auto &ch : v) {
              if (!ch) continue;
              const double valD = intensityScaleD * ((luminance - double(ch)) * satScaleD + double(ch));
              if (!bluePaletteNearInteger(valD)) {
                ch = bluePaletteIntegerDouble(valD);
              } else {
                const long double lumL = static_cast<long double>(luminance);
                ch = bluePaletteInteger(intensityScale * ((lumL - ch) * satScale + ch));
              }
            }
          }
        } else if (table > half)
          for (auto &ch : v)
            ch += ((255 - ch) * int(table - half)) / int(half);
        if (v[0] || v[1] || v[2]) {
          const auto before = v;
          const int sumI = v[0] + v[1] + v[2];
          const double sumD = double(sumI);
          const double invSumD = 1.0 / sumD;
          if (before[0] && tint0 != 0.0) {
            const double valD = (sumD * tint0) * (double(before[0]) * invSumD) + double(before[0]);
            v[0] = !bluePaletteNearQuantBoundary(valD, 7)
                       ? bluePaletteIntegerDouble(valD)
                       : lookupTintExact(0u, before[0], sumI);
          }
          if (before[1] && tint1 != 0.0) {
            const double valD = (double(before[1]) * invSumD) * (sumD * tint1) + double(before[1]);
            v[1] = !bluePaletteNearQuantBoundary(valD, gMask)
                       ? bluePaletteIntegerDouble(valD)
                       : lookupTintExact(1u, before[1], sumI);
          }
          if (before[2] && (before[0] || before[1]) && tint2 != 0.0) {
            const double valD = (double(before[2]) * invSumD) * (sumD * tint2) + double(before[2]);
            v[2] = !bluePaletteNearQuantBoundary(valD, 7)
                       ? bluePaletteIntegerDouble(valD)
                       : lookupTintExact(2u, before[2], sumI);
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
