#include "../compat/legacy/hud_tooltip_panel.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
std::vector<std::uint8_t> read(const char* path) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Unable to open tooltip test input");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

unsigned word(const std::vector<std::uint8_t>& data, std::size_t offset, unsigned bytes) {
    unsigned value = 0;
    for (unsigned i = 0; i < bytes; ++i)
        value |= unsigned(data.at(offset + i)) << (i * 8);
    return value;
}

void requiresRefusal(const std::vector<std::uint8_t>& atlas, unsigned width, unsigned height) {
    try {
        mnm::legacy::composeHudTooltipPanel(atlas, width, height);
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Malformed tooltip panel admitted");
}
}

int main(int argc, char** argv) {
    if (argc != 3)
        return 2;
    const auto atlas = read(argv[1]);
    const auto reference = read(argv[2]);
    unsigned rows = 0, words = 0, guards = 0;
    for (std::size_t offset = 0; offset < reference.size();) {
        const auto backend = word(reference, offset, 4);
        const auto width = word(reference, offset + 4, 4);
        const auto height = word(reference, offset + 8, 4);
        const auto stride = word(reference, offset + 12, 4);
        offset += 16;
        if (backend != rows / 12 || stride != width + 2)
            throw std::runtime_error("Invalid tooltip reference row");
        const auto panel = mnm::legacy::composeHudTooltipPanel(atlas, width, height);
        for (unsigned y = 0; y < height + 2; ++y)
            for (unsigned x = 0; x < stride; ++x) {
                const auto raw = word(reference, offset + 2 * (y * stride + x), 2);
                if (y && y <= height && x && x <= width) {
                    if (raw != panel.pixels.at((y - 1) * width + x - 1))
                        throw std::runtime_error("Tooltip pixel differs at " +
                            std::to_string(x - 1) + "," + std::to_string(y - 1) +
                            " for " + std::to_string(width) + "x" + std::to_string(height));
                    ++words;
                } else {
                    if (raw != std::uint16_t((y * stride + x) * 7919 + 0x471c))
                        throw std::runtime_error("Original tooltip touched a guard word");
                    ++guards;
                }
            }
        offset += 2 * stride * (height + 2);
        ++rows;
    }
    if (rows != 24)
        throw std::runtime_error("Incomplete tooltip reference");
    requiresRefusal(atlas, 8, 30);
    requiresRefusal(atlas, 70, 193);
    auto mutated = atlas;
    mutated.at(12) = 10;
    requiresRefusal(mutated, 70, 30);
    mutated = atlas;
    mutated.at(72) = 1;
    requiresRefusal(mutated, 70, 30);
    std::cout << rows << " original panel cases, " << words << " pixels and "
              << guards << " guard words matched. Four malformed inputs refused.\n";
}
