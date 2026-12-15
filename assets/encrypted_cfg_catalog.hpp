#pragma once
#include "persistence.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::assets {

// ---------------------------------------------------------------------------
// 1. CFG/Encrypted/objects.cfg — 123 world objects, consumables & artifacts
// ---------------------------------------------------------------------------
enum class ObjectUser {
    creature,
    wizard,
    none,
};

const char* objectUserName(ObjectUser user);

struct ObjectSpec {
    std::uint32_t id = 0; // 0..122 ([OBJECT_0]..[OBJECT_122])
    std::array<double, 4> data{}; // Data1..Data4 (supports negative ints & floats like OBJECT_62)
    std::int32_t occurrence = 0;  // Occurance
    ObjectUser usedBy = ObjectUser::none;
    std::int32_t animNum = 0;
    std::int32_t weighting = 0;
};

struct ObjectCatalog {
    std::uint32_t declaredCount = 0;
    std::vector<ObjectSpec> objects; // Sorted by id

    const ObjectSpec* find(std::uint32_t objectId) const;
};

PersistenceResult<ObjectCatalog> decodeObjectCatalog(const Config& objectsCfg);
PersistenceResult<ObjectCatalog> loadObjectCatalog(const AssetStore& store);

// ---------------------------------------------------------------------------
// 2. CFG/Encrypted/ai.cfg — [EMPIRICAL_DECISION_DATA] threshold/scale pairs
// ---------------------------------------------------------------------------
struct AiDecisionParameter {
    std::string key; // Uppercase canonical key (e.g. "OG_NCREATURES")
    std::optional<std::int32_t> threshold;
    std::optional<std::int32_t> scale;
};

struct AiDecisionCatalog {
    std::map<std::string, AiDecisionParameter> parameters; // Keyed by lowercase name

    const AiDecisionParameter* find(std::string_view key) const;
    // Normalized signed score (value - threshold) / scale clamped to [-1.0, 1.0],
    // returning nullopt if key is missing, blank, or scale == 0.
    std::optional<double> normalizedScore(std::string_view key, double value) const;
};

PersistenceResult<AiDecisionCatalog> decodeAiDecisionCatalog(const Config& aiCfg);
PersistenceResult<AiDecisionCatalog> loadAiDecisionCatalog(const AssetStore& store);

// ---------------------------------------------------------------------------
// 3. CFG/Encrypted/tables.cfg — palette colour-table effect parameters
// ---------------------------------------------------------------------------
struct StoneEffectTable {
    double reducer = 0.0;
    std::int32_t speckleValue = 0; // SpecalValue in shipped CFG
    std::int32_t darkest = 0;
};

struct MetalEffectTable {
    double reducer = 0.0;
    std::int32_t speckleValue = 0;
    std::int32_t darkest = 0;
    std::int32_t blueTint = 0;
    std::int32_t contrast = 0;
};

struct RedTintEffectTable {
    double reducer = 0.0;
};

struct ColorTableCatalog {
    StoneEffectTable stone{};
    MetalEffectTable metal{};
    RedTintEffectTable redTint{};
    bool hasPaleSection = false;
};

PersistenceResult<ColorTableCatalog> decodeColorTableCatalog(const Config& tablesCfg);
PersistenceResult<ColorTableCatalog> loadColorTableCatalog(const AssetStore& store);

// ---------------------------------------------------------------------------
// 4. CFG/Encrypted/effects.cfg — 89 [FXA_*] effect lighting/height rules
// ---------------------------------------------------------------------------
struct EffectTypeSpec {
    std::uint32_t id = 0;
    std::int32_t lightSourceDiameter = 0;
    bool lightSourceAffected = false;
    bool clippedToHeight = false;
};

struct EffectTypeCatalog {
    std::vector<EffectTypeSpec> effects; // Sorted by id

    const EffectTypeSpec* find(std::uint32_t effectId) const;
};

PersistenceResult<EffectTypeCatalog> decodeEffectTypeCatalog(const Config& effectsCfg);
PersistenceResult<EffectTypeCatalog> loadEffectTypeCatalog(const AssetStore& store);

// ---------------------------------------------------------------------------
// 5. CFG/Encrypted/printfx.cfg — 17 [PRINTFX_*] multi-step sprite FX programs
// ---------------------------------------------------------------------------
enum class SpritePrintType {
    none,
    normal,
    trans25,
    trans50,
    trans75,
    water,
    outlineBlue,
    outlineGold,
    outlinePink,
    shimmer2,
    shimmer3,
    shimmer6,
    shimmer8,
    inc,
    shadow,
};

enum class PrintFxEndCondition {
    end,
    loop,
    callback,
};

enum class PrintFxColorMode {
    normal,
    blue,
};

const char* spritePrintTypeName(SpritePrintType type);
const char* printFxEndConditionName(PrintFxEndCondition cond);
const char* printFxColorModeName(PrintFxColorMode mode);

struct PrintFxStep {
    SpritePrintType pass1 = SpritePrintType::none;
    SpritePrintType pass2 = SpritePrintType::none;
    SpritePrintType pass3 = SpritePrintType::none;
    SpritePrintType shadow = SpritePrintType::none;
    std::int32_t frameSteps = 0;
    std::int32_t lightAdjuster = 0;
    PrintFxColorMode colorFx = PrintFxColorMode::normal;
};

struct PrintFxProgram {
    std::uint32_t id = 0;
    PrintFxEndCondition endCondition = PrintFxEndCondition::loop;
    std::vector<PrintFxStep> steps; // 1..10 expanded steps
};

struct PrintFxCatalog {
    std::uint32_t declaredCount = 0;
    std::vector<PrintFxProgram> programs; // Sorted by id

    const PrintFxProgram* find(std::uint32_t fxId) const;
};

PersistenceResult<PrintFxCatalog> decodePrintFxCatalog(const Config& printFxCfg);
PersistenceResult<PrintFxCatalog> loadPrintFxCatalog(const AssetStore& store);

// ---------------------------------------------------------------------------
// Combined loader for all 5 remaining CFG/Encrypted/*.cfg files
// ---------------------------------------------------------------------------
struct EncryptedGameDataBundle {
    ObjectCatalog objects;
    AiDecisionCatalog ai;
    ColorTableCatalog colorTables;
    EffectTypeCatalog effects;
    PrintFxCatalog printFx;
};

PersistenceResult<EncryptedGameDataBundle> loadEncryptedGameDataBundle(const AssetStore& store);

} // namespace mnm::assets
