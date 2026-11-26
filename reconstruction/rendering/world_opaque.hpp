#pragma once
#include <array>
#include <cstdint>
#include <stdexcept>

namespace mnm::reconstruction {
enum class WorldOpaqueEntry {
  word,
  indexed,
  black,
  fallback,
  blend75,
  blend50,
  blend25
};
struct WorldOpaqueSource {
  unsigned token{};
  bool words{};
};
template <class Backend>
std::uint16_t drawWorldOpaque(const std::array<WorldOpaqueSource, 4> &sources,
                              bool blend, std::int32_t x, std::int32_t y,
                              std::int32_t shade, unsigned palette,
                              Backend &&backend) {
  auto copy = [&](const WorldOpaqueSource &source) {
    if (source.words)
      return std::uint16_t(
          backend(WorldOpaqueEntry::word, source.token, x, y, shade, palette));
    const bool black = shade == -127;
    auto result = std::uint16_t(
        backend(black ? WorldOpaqueEntry::black : WorldOpaqueEntry::indexed,
                source.token, x, y, shade, palette));
    if (black)
      result = result == 1;
    if (result == 1)
      result = std::uint16_t(backend(WorldOpaqueEntry::fallback, source.token,
                                     x, y, shade, palette));
    return result;
  };
  auto result = copy(sources[0]);
  if (!blend)
    return result | copy(sources[1]);
  const WorldOpaqueEntry entries[]{WorldOpaqueEntry::blend75,
                                   WorldOpaqueEntry::blend50,
                                   WorldOpaqueEntry::blend25};
  for (unsigned i = 0; i < 3; ++i) {
    if (sources[i + 1].words)
      throw std::invalid_argument(
          "Original packed blends require indexed frames");
    result |= std::uint16_t(
        backend(entries[i], sources[i + 1].token, x, y, shade, palette));
  }
  return result;
}
} // namespace mnm::reconstruction
