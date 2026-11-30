#pragma once
#include "palette_power.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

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
      for (U color = 0; color < 256; ++color) {
        std::array<int, 3> v;
        for (U c = 0; c < 3; ++c)
          v[c] = readColour(color, c);
        if (table < half) {
          const long double red = v[0], green = v[1], blue = v[2];
          const double luminance =
              double(wide ? (blue * double(.11) + green * double(.59)) +
                                red * double(.3)
                          : (red * double(.3) + blue * double(.11)) +
                                green * double(.59));
          for (auto &ch : v)
            ch = ch ? bluePaletteInteger(
                          (intensity /
                           (static_cast<long double>(intensity) + factor)) *
                          ((static_cast<long double>(luminance) - ch) *
                               (factor / (static_cast<long double>(saturation) +
                                          factor)) +
                           ch))
                    : 0;
        } else if (table > half)
          for (auto &ch : v)
            ch += ((255 - ch) * (table - half)) / half;
        const auto before = v;
        const long double sum = v[0] + v[1] + v[2], green = sum * tint[1];
        const double blue = double(sum * tint[2]);
        if (before[0])
          v[0] = bluePaletteInteger((sum * tint[0]) *
                             (static_cast<long double>(before[0]) / sum) +
                         before[0]);
        if (before[1])
          v[1] = bluePaletteInteger((static_cast<long double>(before[1]) / sum) * green +
                         before[1]);
        if (before[0] || before[1]) {
          const auto tintedBlue=(static_cast<long double>(before[2]) / sum)*blue+before[2];
          // The live binary64 result is rounded before the original integer
          // conversion. The isolated PE32 provider uses its own FP context.
          v[2]=bluePaletteInteger(roundBlueToBinary64?double(tintedBlue):tintedBlue);
        }
        for (auto &ch : v)
          ch = std::clamp(ch, 0, 255);
        const U value =
            rgb555 ? ((v[0] & 248) << 7) | ((v[1] & 248) << 2) | (v[2] >> 3)
                   : ((v[0] & 248) << 8) | ((v[1] & 252) << 3) | (v[2] >> 3);
        writeWord(table, color, std::uint16_t(value));
      }
    }
}
}
