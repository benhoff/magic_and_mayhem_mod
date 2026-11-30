#pragma once
#include "palette_shading.hpp"
#include "blue_palette_refresh.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <stdexcept>

namespace mnm::reconstruction {
// 584430/589280 mutate caller-owned palette nodes. The three tint coefficients
// are doubles supplied by World; these providers neither allocate nor relink.
template <class M> class ScreenPaletteProviders {
  using U = std::uint32_t;
  M &m;
  U r(U p) { return m.get32(p); }
  void w(U p, U v) { m.set32(p, v); }
  static int signedValue(U v) {
    return v <= 0x7fffffff ? int(v) : -1 - int(~v);
  }
  double real(U p) {
    std::uint64_t bits = r(p) | (std::uint64_t(r(p + 4)) << 32);
    double value;
    std::memcpy(&value, &bits, 8);
    return value;
  }
  void real(U p, double value) {
    std::uint64_t bits;
    std::memcpy(&bits, &value, 8);
    w(p, U(bits));
    w(p + 4, U(bits >> 32));
  }

public:
  explicit ScreenPaletteProviders(M &memory) : m(memory) {}
  std::optional<U> tryRun(U entry, U count, U node,
                          std::initializer_list<U> args) {
    if (entry != 0x584430 && entry != 0x589280)
      return std::nullopt;
    if (count < 2 || count > 256 || (count & (count - 1)) || !node)
      return 0;
    if (args.size() != 7)
      throw std::invalid_argument("Screen palette argument extent");
    U a[7];
    std::copy(args.begin(), args.end(), a);
    std::array<double,3> tint{};
    for (U i = 0; i < 3; ++i) {
      std::uint64_t bits = a[1 + 2 * i] | (std::uint64_t(a[2 + 2 * i]) << 32);
      std::memcpy(&tint[i], &bits, 8);
      if (!std::isfinite(tint[i]) || std::abs(tint[i]) > 1000)
        throw std::invalid_argument("Screen palette finite coefficient policy");
    }
    U shift = 0;
    for (U n = count; n < 256; n *= 2)
      ++shift;
    const U half = (count - 1) / 2;
    w(node + 4, shift);
    w(node + 8, half);
    const double ip = real(0x5f18d8), sp = real(0x5f1908);
    const double intensity = double(paletteDarkPower(signedValue(r(0x5f18f8)), ip)),
                 saturation = double(paletteDarkPower(signedValue(r(0x5f18fc)), sp));
    real(0x5f1910, intensity);
    real(0x5f1918, saturation);
    if (!std::isfinite(intensity) || !std::isfinite(saturation) ||
        intensity <= 0 || saturation <= 0)
      throw std::invalid_argument("Screen palette lighting policy");
    const bool wide = entry == 0x589280, rgb555 = r(0x6e1f88) != 0;
    writeRefreshedBluePalette(half, ip, intensity, saturation, tint, wide, rgb555, false,
        [&](U colour, U channel) { return m.get8(a[0] + colour * 3 + channel); },
        [&](U table, U colour, std::uint16_t value) {
          const U at = node + 12 + (table * 256 + colour) * (wide ? 4 : 2);
          if (wide)
            w(at, value);
          else
            m.set16(at, value);
        });
    return 1;
  }
};
} // namespace mnm::reconstruction
