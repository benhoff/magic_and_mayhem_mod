#include "mnm/terrain_handoff_v1.h"
#include "persistence.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
using mnm::assets::Bytes;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

Bytes read(const char* path) {
    std::ifstream stream(path, std::ios::binary);
    require(bool(stream), "Terrain check input unavailable");
    return Bytes(std::istreambuf_iterator<char>(stream), {});
}

std::uint32_t word(const Bytes& bytes, std::size_t offset) {
    require(offset <= bytes.size() && bytes.size() - offset >= 4, "Truncated terrain check input");
    return bytes[offset] | std::uint32_t(bytes[offset+1]) << 8 |
           std::uint32_t(bytes[offset+2]) << 16 | std::uint32_t(bytes[offset+3]) << 24;
}
}

int main(int argc, char** argv) try {
    using namespace mnm::assets;
    require(argc == 3 || argc == 4, "Usage: live-terrain-save-check SAVE JOURNAL [EDIT-WITNESS]");
    const auto packed = std::get<PackedContainer>(decodePackedContainer(read(argv[1]), {}, ContainerTransform::noCdSave));
    const auto save = std::get<SavedGame>(decodeSavedGame(packed.decoded));
    const auto journal = read(argv[2]);
    require(save.worldMarker == 0x17, "Expected battle save");
    const auto& world = save.worldTail;
    // Saved-world serializer: label and four globals, registry count and records,
    // counter, then the map descriptor and its exact 12-byte cell records.
    const auto registry = word(world, 272);
    require(registry <= (world.size()-276)/264, "Saved world registry extent");
    const auto descriptor = 280 + std::size_t(registry)*264;
    const auto count = word(world, descriptor+20);
    const auto cells = descriptor+76;
    require(cells <= world.size() && count <= (world.size()-cells)/MNM_TH_CELL,
            "Saved world terrain extent");
    std::uint32_t ordinal = 0;
    if (argc == 4) {
        const auto witness = read(argv[3]);
        require(witness.size() == 16, "Invalid original reset witness extent");
        ordinal = word(witness, 0);
        require(ordinal < count && word(witness, 4) != 0 && word(witness, 8) == 0,
                "Invalid original reset witness");
        const auto edited = cells+std::size_t(ordinal)*MNM_TH_CELL;
        require(world[edited] == 0 && world[edited+1] == 0, "Committed edit missing from save");
    }

    unsigned restores = 0;
    for (std::size_t record = 0; record < journal.size();) {
        require(journal.size()-record >= MNM_TH_HEADER+MNM_TH_TRAILER, "Truncated journal header");
        const auto bytes = word(journal, record+MNM_TH_SIZE);
        require(bytes >= MNM_TH_HEADER+MNM_TH_TRAILER && bytes <= journal.size()-record,
                "Journal record extent");
        if (word(journal, record+MNM_TH_KIND) == MNM_TH_RESTORED) {
            const auto height = word(world, descriptor+8);
            const auto layers = word(world, descriptor+12);
            require(word(journal, record+MNM_TH_WIDTH) == word(world, descriptor+4) &&
                    word(journal, record+MNM_TH_HEIGHT) == height &&
                    word(journal, record+MNM_TH_LAYERS) == layers, "Restored dimensions differ from save");
            const auto definitions = word(journal, record+MNM_TH_DEFINITIONS);
            require(height <= MNM_TH_MAX_XY && layers <= MNM_TH_MAX_Z &&
                    definitions <= MNM_TH_MAX_DEFINITIONS, "Restore bounds");
            const auto cellOffset = MNM_TH_HEADER+MNM_TH_LABEL+(height+layers)*4+definitions*MNM_TH_CATALOG;
            require(cellOffset+MNM_TH_TRAILER <= bytes &&
                    (bytes-cellOffset-MNM_TH_TRAILER) == std::size_t(count)*MNM_TH_CELL,
                    "Restored cell count differs from save");
            require(std::equal(world.begin(), world.begin()+256, journal.begin()+record+MNM_TH_HEADER),
                    "Restored map label differs from save");
            require(std::equal(world.begin()+cells, world.begin()+cells+std::size_t(count)*MNM_TH_CELL,
                               journal.begin()+record+cellOffset), "Restored terrain differs from save");
            ++restores;
        }
        record += bytes;
    }
    require(restores != 0, "No restored terrain snapshot");
    std::cout << "{\"success\":true,\"equal_cells\":" << count;
    if (argc == 4) std::cout << ",\"edited_ordinal\":" << ordinal;
    else std::cout << ",\"restores\":" << restores;
    std::cout << "}\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
