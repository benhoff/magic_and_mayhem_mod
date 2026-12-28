#include "save_roundtrip.hpp"
#include "persistence.hpp"
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace mnm::assets;

bool readFileBytes(const std::string& path, Bytes& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    in.seekg(0, std::ios::end);
    const auto sz = in.tellg();
    if (sz < 0)
        return false;
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(sz));
    if (sz > 0)
        in.read(reinterpret_cast<char*>(out.data()), sz);
    return bool(in);
}

bool writeFileBytes(const std::string& path, const Bytes& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    if (!data.empty())
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
    return bool(out);
}

void writeReportJson(std::ostream& os, const WorldReencodeReport& r,
                     std::size_t packedInBytes, std::size_t packedOutBytes,
                     std::uint32_t seed) {
    os << "{\n"
       << "  \"packedInBytes\": " << packedInBytes << ",\n"
       << "  \"packedOutBytes\": " << packedOutBytes << ",\n"
       << "  \"seed\": " << seed << ",\n"
       << "  \"worldTick\": " << r.worldTick << ",\n"
       << "  \"totalSlots\": " << r.totalSlots << ",\n"
       << "  \"activeSlots\": " << r.activeSlots << ",\n"
       << "  \"exactMatchSlots\": " << r.exactMatchSlots << ",\n"
       << "  \"sizeMismatchSlots\": " << r.sizeMismatchSlots << ",\n"
       << "  \"byteMismatchSlots\": " << r.byteMismatchSlots << ",\n"
       << "  \"effectTotalSlots\": " << r.effectTotalSlots << ",\n"
       << "  \"effectActiveSlots\": " << r.effectActiveSlots << ",\n"
       << "  \"effectExactMatchSlots\": " << r.effectExactMatchSlots << ",\n"
       << "  \"effectSizeMismatchSlots\": " << r.effectSizeMismatchSlots << ",\n"
       << "  \"effectByteMismatchSlots\": " << r.effectByteMismatchSlots << ",\n"
       << "  \"objectTotalSlots\": " << r.objectTotalSlots << ",\n"
       << "  \"objectActiveSlots\": " << r.objectActiveSlots << ",\n"
       << "  \"objectExactMatchSlots\": " << r.objectExactMatchSlots << ",\n"
       << "  \"objectSizeMismatchSlots\": " << r.objectSizeMismatchSlots << ",\n"
       << "  \"objectByteMismatchSlots\": " << r.objectByteMismatchSlots << ",\n"
       << "  \"origWorldBytes\": " << r.origWorldBytes << ",\n"
       << "  \"encodedWorldBytes\": " << r.encodedWorldBytes << ",\n"
       << "  \"diffs\": [\n";
    for (std::size_t i = 0u; i < r.diffs.size(); ++i) {
        const auto& d = r.diffs[i];
        os << "    {\"creatureId\": " << d.creatureId
           << ", \"speciesId\": " << d.speciesId
           << ", \"origActive\": " << (d.origActive ? "true" : "false")
           << ", \"encodedActive\": " << (d.encodedActive ? "true" : "false")
           << ", \"origBytes\": " << d.origBytes
           << ", \"encodedBytes\": " << d.encodedBytes
           << ", \"mismatchBytes\": " << d.mismatchBytes
           << ", \"sampleMismatchOffsets\": [";
        for (std::size_t k = 0u; k < d.sampleMismatchOffsets.size(); ++k) {
            if (k > 0u)
                os << ", ";
            os << d.sampleMismatchOffsets[k];
        }
        os << "]}" << (i + 1u < r.diffs.size() ? "," : "") << "\n";
    }
    os << "  ]\n}\n";
}

} // namespace

int main(int argc, char** argv) {
    std::string inPath;
    std::string outPath;
    std::string reportPath;
    std::optional<std::uint32_t> seedOverride;
    std::optional<std::uint32_t> mutateCid;
    std::optional<std::int32_t> mutateHp;
    std::optional<std::int32_t> mutateManaFp8;
    std::optional<std::uint32_t> mutateMitigation;
    std::optional<std::uint32_t> mutateBloodLust;
    std::optional<std::uint32_t> mutateInvisibility;
    std::optional<std::uint32_t> mutatePoison;
    std::optional<std::array<std::uint32_t, 4>> mutateGiveItem; // slot, objectType, mag, charges
    bool envelopeOnly = false;
    bool creaturesOnly = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--in" && i + 1 < argc) {
            inPath = argv[++i];
        } else if (arg == "--out" && i + 1 < argc) {
            outPath = argv[++i];
        } else if (arg == "--report" && i + 1 < argc) {
            reportPath = argv[++i];
        } else if (arg == "--seed" && i + 1 < argc) {
            seedOverride = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        } else if (arg == "--envelope-only") {
            envelopeOnly = true;
        } else if (arg == "--creatures-only") {
            creaturesOnly = true;
        } else if (arg == "--mutate-creature" && i + 1 < argc) {
            mutateCid = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        } else if (arg == "--mutate-hp" && i + 1 < argc) {
            mutateHp = static_cast<std::int32_t>(std::strtol(argv[++i], nullptr, 0));
        } else if (arg == "--mutate-mana-fp8" && i + 1 < argc) {
            mutateManaFp8 = static_cast<std::int32_t>(std::strtol(argv[++i], nullptr, 0));
        } else if (arg == "--mutate-mitigation" && i + 1 < argc) {
            mutateMitigation = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        } else if (arg == "--mutate-bloodlust" && i + 1 < argc) {
            mutateBloodLust = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        } else if (arg == "--mutate-invisibility" && i + 1 < argc) {
            mutateInvisibility = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        } else if (arg == "--mutate-poison" && i + 1 < argc) {
            mutatePoison = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        } else if (arg == "--mutate-give-item" && i + 4 < argc) {
            mutateGiveItem = {
                static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0)),
                static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0)),
                static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0)),
                static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0)),
            };
        } else {
            std::cerr << "Unknown argument: " << arg << "\n";
            return 2;
        }
    }

    if (inPath.empty() || outPath.empty()) {
        std::cerr << "Usage: mnm-sav-roundtrip --in <in.sav> --out <out.sav> "
                     "[--report <report.json>] [--seed <u32>] [--envelope-only] "
                     "[--mutate-creature <cid> --mutate-hp <hp> --mutate-mana-fp8 <m>]\n";
        return 2;
    }

    Bytes packedIn;
    if (!readFileBytes(inPath, packedIn)) {
        std::cerr << "Failed to read input file: " << inPath << "\n";
        return 1;
    }

    auto unpacked = decodePackedContainer(packedIn, {}, ContainerTransform::noCdSave);
    if (const auto* err = std::get_if<PersistenceError>(&unpacked)) {
        std::cerr << "decodePackedContainer failed at " << err->offset << ": " << err->detail << "\n";
        return 1;
    }
    const auto& container = std::get<PackedContainer>(unpacked);
    auto decodedSave = decodeSavedGame(container.decoded);
    if (const auto* err = std::get_if<PersistenceError>(&decodedSave)) {
        std::cerr << "decodeSavedGame failed at " << err->offset << ": " << err->detail << "\n";
        return 1;
    }
    SavedGame save = std::get<SavedGame>(decodedSave);
    WorldReencodeReport report{};

    if (!envelopeOnly && save.worldMarker == 0x17u) {
        auto decodedWorld = decodeSavedWorld(save);
        if (const auto* err = std::get_if<PersistenceError>(&decodedWorld)) {
            std::cerr << "decodeSavedWorld failed at " << err->offset << ": " << err->detail << "\n";
            return 1;
        }
        auto world = std::get<SavedWorld>(decodedWorld);
        std::vector<SavedWorldCreature> creatures = world.creatures;
        if (mutateCid) {
            bool found = false;
            for (auto& cr : creatures) {
                if (cr.creatureId == *mutateCid) {
                    if (mutateHp)
                        cr.health = *mutateHp;
                    if (mutateManaFp8)
                        cr.manaFp8 = *mutateManaFp8;
                    if (mutateMitigation)
                        cr.mitigation90 = *mutateMitigation;
                    if (mutateBloodLust)
                        cr.bloodLust94 = *mutateBloodLust;
                    if (mutateInvisibility)
                        cr.invisibility8c = *mutateInvisibility;
                    if (mutatePoison) {
                        cr.poison8d5 = *mutatePoison;
                        cr.poisonTick8d9 = 1u;
                    }
                    if (mutateGiveItem) {
                        cr.rawInventory.reset();
                        const auto [invSlot, objType, mag, charges] = *mutateGiveItem;
                        bool replaced = false;
                        for (auto& it : cr.inventory) {
                            if (it.slotIndex == invSlot) {
                                it.objectType = objType;
                                it.magnitude = mag;
                                it.charges = charges;
                                it.available = charges > 0u ? 1u : 0u;
                                replaced = true;
                                break;
                            }
                        }
                        if (!replaced && charges > 0u) {
                            SavedWorldInventoryItem ni{};
                            ni.slotIndex = invSlot;
                            ni.objectType = objType;
                            ni.magnitude = mag;
                            ni.charges = charges;
                            ni.available = 1u;
                            cr.inventory.push_back(ni);
                        }
                    }
                    found = true;
                    break;
                }
            }
            if (!found) {
                std::cerr << "Mutation creatureId " << *mutateCid << " not found\n";
                return 1;
            }
        }
        SavedWorldLivePatch patch{};
        patch.creatures = &creatures;
        if (!creaturesOnly) {
            patch.reencodeAllEffects = true;
            patch.reencodeAllWorldObjects = true;
        }
        auto reenc = applySavedWorldLivePatch(world, patch);
        if (const auto* err = std::get_if<PersistenceError>(&reenc)) {
            std::cerr << "applySavedWorldLivePatch failed at " << err->offset << ": " << err->detail << "\n";
            return 1;
        }
        auto res = std::get<WorldReencodeResult>(std::move(reenc));
        save.worldTail = std::move(res.worldTail);
        report = std::move(res.report);
    }

    auto encodedSave = encodeSavedGame(save);
    if (const auto* err = std::get_if<PersistenceError>(&encodedSave)) {
        std::cerr << "encodeSavedGame failed at " << err->offset << ": " << err->detail << "\n";
        return 1;
    }
    const std::uint32_t outSeed = seedOverride.value_or(container.seed ^ 0x5a5a1234u);
    const Bytes packedOut = encodePackedContainer(
        std::get<Bytes>(encodedSave), outSeed, ContainerTransform::noCdSave);

    // Self-verify Native can immediately decode what Native just wrote.
    auto selfCheckPacked = decodePackedContainer(packedOut, {}, ContainerTransform::noCdSave);
    if (const auto* err = std::get_if<PersistenceError>(&selfCheckPacked)) {
        std::cerr << "Self-check decodePackedContainer failed: " << err->detail << "\n";
        return 1;
    }
    auto selfCheckSave = decodeSavedGame(std::get<PackedContainer>(selfCheckPacked).decoded);
    if (const auto* err = std::get_if<PersistenceError>(&selfCheckSave)) {
        std::cerr << "Self-check decodeSavedGame failed: " << err->detail << "\n";
        return 1;
    }
    if (save.worldMarker == 0x17u) {
        auto selfCheckWorld = decodeSavedWorld(std::get<SavedGame>(selfCheckSave));
        if (const auto* err = std::get_if<PersistenceError>(&selfCheckWorld)) {
            std::cerr << "Self-check decodeSavedWorld failed at " << err->offset << ": " << err->detail << "\n";
            return 1;
        }
    }

    if (!writeFileBytes(outPath, packedOut)) {
        std::cerr << "Failed to write output file: " << outPath << "\n";
        return 1;
    }

    if (!reportPath.empty()) {
        std::ofstream rf(reportPath, std::ios::trunc);
        if (!rf) {
            std::cerr << "Failed to write report: " << reportPath << "\n";
            return 1;
        }
        writeReportJson(rf, report, packedIn.size(), packedOut.size(), outSeed);
    } else {
        writeReportJson(std::cout, report, packedIn.size(), packedOut.size(), outSeed);
    }
    return 0;
}
