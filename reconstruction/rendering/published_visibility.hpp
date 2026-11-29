#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace mnm::reconstruction {

constexpr std::int8_t signedLightSample(std::uint8_t sample) noexcept {
    return static_cast<std::int8_t>(sample < 128 ? sample : int(sample) - 256);
}

struct MinimapFog {
    bool enabled;
    std::int32_t concealed;

    constexpr bool hidden(std::uint8_t sample) const noexcept {
        return enabled && signedLightSample(sample) == concealed;
    }
};

// A view over an owned, committed World field. Adjacent map layers share a
// light plane. The caller binds the field to its map and World generation.
class PublishedTerrainField {
public:
    PublishedTerrainField(std::uint32_t width, std::uint32_t height, std::uint32_t layers,
                          const std::vector<std::int8_t>& published)
        : width_(width), height_(height), layers_(layers), published_(published) {
        if (!width || width > 256 || !height || height > 256 || !layers || layers > 64 ||
            published.size() != std::size_t(width) * height * ((layers + 1) / 2))
            throw std::invalid_argument("Invalid published terrain field");
    }

    std::int8_t at(std::uint32_t column, std::uint32_t row, std::uint32_t layer) const {
        if (column >= width_ || row >= height_ || layer >= layers_)
            throw std::out_of_range("Published terrain sample outside the map");
        return published_[(std::size_t(layer / 2) * height_ + row) * width_ + column];
    }

private:
    std::uint32_t width_, height_, layers_;
    const std::vector<std::int8_t>& published_;
};

}
