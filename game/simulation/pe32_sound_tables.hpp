#pragma once
#include <array>
#include <cstdint>
#include <optional>

namespace mnm::game {

// Exact static PE32 Chaos.exe sound dispatch tables (verified against No-CD Chaos.exe
// SHA-256 40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168).
// Kept header-only in game/simulation so both audio/sound_catalog and
// apps/native-encounter share a single authoritative source of truth.

struct Pe32MultiSoundIds {
  std::uint8_t count = 0;
  std::array<std::int32_t, 3> ids{0, 0, 0};
};

inline std::uint8_t pe32DefaultWizardVoiceStage(std::uint32_t speciesId,
                                                std::int32_t owner,
                                                std::int32_t localOwner = 0) noexcept {
  if (speciesId == 24u)
    return 1u; // Mwiz (Greek Cornelius)
  if (speciesId == 25u)
    return 2u; // Owiz (Medieval Cornelius)
  if (speciesId == 26u)
    return 4u; // Fwiz (Female wizard)
  return (owner == localOwner) ? 0u : 3u; // Ywiz / Ewiz
}

// Exact Chaos.exe 0x00571180 PlaySpellCastSound switch (spells 1..102).
inline std::optional<std::int32_t> pe32SpellCastSoundId(std::uint32_t spellId) noexcept {
  if (spellId >= 1u && spellId <= 23u)
    return 701;
  switch (spellId) {
  case 97u: return 6;
  case 99u: return 35;
  case 95u: return 71;
  case 96u: return 95;
  case 102u: return 394;
  case 93u: return 415;
  case 94u: return 418;
  case 33u:
  case 35u:
  case 38u:
  case 43u:
  case 44u:
  case 46u:
  case 50u:
  case 52u:
  case 54u:
  case 58u:
  case 65u:
  case 68u:
  case 69u:
  case 70u:
  case 75u:
  case 76u:
  case 82u:
  case 86u:
  case 91u: return 701;
  case 62u:
  case 71u:
  case 89u: return 708;
  case 81u: return 715;
  case 92u: return 717;
  case 55u: return 738;
  case 77u: return 739;
  case 41u:
  case 42u:
  case 74u:
  case 78u:
  case 79u:
  case 80u:
  case 83u:
  case 84u:
  case 85u: return 749;
  case 98u: return 751;
  default: return std::nullopt;
  }
}

// Exact Chaos.exe 0x00570480 SoundManager::PlayCreatureStrikeSound:
//   - Wizards {0, 24, 25, 26}: table 0x005ed960 indexed by creature+0x95e (0..4)
//   - Creatures 1..23: table 0x005ed970 indexed by creature+0xa8 (speciesId)
inline std::optional<std::int32_t> pe32SpeciesMeleeStrikeSoundId(
    std::uint32_t speciesId, std::uint8_t wizardVoice = 0u) noexcept {
  if (speciesId == 0u || speciesId == 24u || speciesId == 25u || speciesId == 26u) {
    static constexpr std::array<std::int32_t, 5> kWizardStrike{{
        450, 465, 480, 1100, 1200,
    }};
    return wizardVoice < kWizardStrike.size()
               ? std::optional<std::int32_t>(kWizardStrike[wizardVoice])
               : std::nullopt;
  }
  static constexpr std::array<std::int32_t, 24> kSpeciesStrike{{
      1200, // 0  (wizard fallback; handled above)
      403,  // 1  Brownie
      71,   // 2  Centaur
      407,  // 3  Elf
      141,  // 4  Griffin
      404,  // 5  Hero
      331,  // 6  Phoenix
      21,   // 7  Unicorn
      1,    // 8  Black Dog
      91,   // 9  Manticore
      51,   // 10 Redcap
      402,  // 11 Skeleton
      312,  // 12 Vampire
      417,  // 13 Wraith
      418,  // 14 Zombie
      171,  // 15 Bat
      291,  // 16 Basilisk
      111,  // 17 Crocodile
      31,   // 18 Dragon
      418,  // 19 Faun
      380,  // 20 Champion of Law
      402,  // 21 Troll
      402,  // 22 Eye
      390,  // 23 Champion of Chaos
  }};
  if (speciesId < kSpeciesStrike.size() && kSpeciesStrike[speciesId] > 0)
    return kSpeciesStrike[speciesId];
  return std::nullopt;
}

// Exact Chaos.exe 0x00570510 SoundManager::PlayMeleeHitSound(attacker, defender):
// Lossless 30x30x3 lookup table from 0x005ed9d4 emitting 0..3 layered 3D impact SFX
// at the defender's tile coordinates on every melee hit (0x0050c0d0).
inline Pe32MultiSoundIds pe32MeleeImpactSoundIds(std::uint32_t attackerSpecies,
                                                 std::uint8_t attackerWizardVoice,
                                                 std::uint32_t defenderSpecies,
                                                 std::uint8_t defenderWizardVoice) noexcept {
  auto matrixIndex = [](std::uint32_t sp, std::uint8_t voice) noexcept -> std::uint8_t {
    if (sp == 0u || sp == 24u || sp == 25u || sp == 26u) {
      if (voice <= 2u)
        return voice; // 0..2: Ywiz, Mwiz, Owiz
      if (voice <= 4u)
        return static_cast<std::uint8_t>(voice + 23u); // 26..27: Ewiz, Fwiz
      return 26u;
    }
    const std::uint32_t idx = sp + 2u;
    return idx < 30u ? static_cast<std::uint8_t>(idx) : 29u;
  };
  static constexpr std::array<std::uint8_t, 30> kAtkRow{{
      0, 1, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13,
      14, 15, 16, 17, 18, 19, 20, 21, 20, 22, 23, 24, 24, 24, 22,
  }};
  static constexpr std::array<std::uint8_t, 30> kDefCol{{
      0, 0, 0, 1, 2, 1, 3, 4, 3, 2, 2, 2, 2, 5, 2,
      6, 7, 8, 2, 2, 8, 9, 10, 2, 11, 0, 0, 0, 12, 12,
  }};
  static constexpr std::array<std::array<std::uint16_t, 3>, 52> kTriples{{
      {418, 410, 0},   {418, 412, 0},   {418, 414, 0},   {418, 0, 0},
      {0, 0, 0},       {0, 411, 0},     {0, 414, 0},     {418, 407, 0},
      {418, 413, 0},   {141, 409, 0},   {141, 414, 0},   {279, 404, 410},
      {279, 404, 409}, {279, 404, 412}, {279, 404, 413}, {279, 404, 0},
      {408, 0, 0},     {0, 407, 0},     {409, 0, 0},     {412, 0, 0},
      {414, 0, 0},     {0, 409, 0},     {51, 409, 0},    {51, 414, 0},
      {51, 0, 0},      {404, 409, 0},   {404, 406, 0},   {404, 406, 412},
      {404, 413, 0},   {404, 21, 0},    {404, 0, 0},     {0, 407, 412},
      {0, 410, 0},     {0, 412, 0},     {172, 409, 0},   {172, 414, 0},
      {172, 0, 0},     {291, 0, 0},     {291, 409, 0},   {291, 414, 0},
      {409, 21, 0},    {31, 407, 409},  {31, 414, 0},    {31, 407, 0},
      {31, 0, 0},      {402, 410, 0},   {402, 410, 412}, {402, 414, 0},
      {442, 0, 0},     {442, 414, 0},   {442, 412, 0},   {0, 418, 0},
  }};
  static constexpr std::array<std::array<std::uint8_t, 13>, 25> kMatrix{{
      {0, 0, 0, 0, 1, 2, 3, 0, 0, 0, 0, 0, 4},
      {0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 4},
      {5, 5, 5, 5, 5, 6, 5, 5, 5, 5, 5, 5, 4},
      {7, 3, 7, 7, 7, 2, 7, 3, 7, 7, 7, 7, 4},
      {3, 3, 3, 3, 3, 8, 3, 3, 3, 3, 3, 3, 4},
      {9, 9, 9, 9, 9, 10, 9, 9, 9, 9, 9, 9, 4},
      {11, 11, 11, 12, 13, 14, 11, 11, 12, 11, 15, 15, 4},
      {16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 4},
      {17, 17, 17, 17, 17, 6, 17, 17, 17, 17, 4, 4, 4},
      {18, 18, 18, 18, 19, 20, 4, 18, 18, 18, 18, 18, 4},
      {21, 21, 21, 21, 21, 6, 21, 21, 21, 21, 21, 21, 4},
      {22, 22, 22, 22, 22, 23, 22, 22, 22, 22, 24, 24, 4},
      {25, 26, 26, 26, 27, 28, 26, 26, 29, 26, 30, 30, 4},
      {21, 21, 21, 21, 4, 6, 4, 21, 21, 21, 21, 21, 4},
      {17, 17, 17, 17, 31, 6, 17, 17, 17, 17, 4, 4, 4},
      {32, 32, 32, 32, 33, 6, 32, 32, 32, 32, 32, 32, 4},
      {34, 34, 34, 34, 34, 35, 34, 34, 34, 34, 36, 36, 4},
      {37, 38, 38, 38, 38, 39, 38, 38, 38, 38, 37, 37, 4},
      {18, 18, 18, 18, 18, 6, 4, 40, 18, 21, 18, 18, 4},
      {41, 41, 41, 41, 41, 42, 41, 41, 41, 41, 43, 44, 4},
      {45, 45, 45, 45, 46, 47, 45, 45, 45, 45, 45, 45, 4},
      {48, 48, 48, 48, 48, 49, 48, 48, 48, 48, 48, 48, 4},
      {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4},
      {48, 48, 48, 48, 50, 48, 48, 48, 48, 48, 48, 48, 4},
      {51, 51, 51, 51, 51, 51, 51, 51, 51, 51, 51, 51, 4},
  }};
  const std::uint8_t atkIdx = matrixIndex(attackerSpecies, attackerWizardVoice);
  const std::uint8_t defIdx = matrixIndex(defenderSpecies, defenderWizardVoice);
  const auto &triple = kTriples[kMatrix[kAtkRow[atkIdx]][kDefCol[defIdx]]];
  Pe32MultiSoundIds out{};
  for (std::uint16_t sid : triple) {
    if (sid != 0u)
      out.ids[out.count++] = static_cast<std::int32_t>(sid);
  }
  return out;
}

// Exact Chaos.exe 0x005708e0 species flinch/hurt sound switch (0x00570a0c / 0x00570a78).
inline std::optional<std::int32_t> pe32SpeciesFlinchSoundId(
    std::uint32_t speciesId, std::uint8_t wizardVoice = 0u) noexcept {
  switch (speciesId) {
  case 0u:
  case 24u:
  case 25u:
  case 26u:
    switch (wizardVoice) {
    case 0u: return 451;
    case 1u: return 466;
    case 2u: return 481;
    case 3u: return 1101;
    case 4u: return 1201;
    default: return std::nullopt;
    }
  case 1u: return 211;
  case 2u: return 72;
  case 3u: return 231;
  case 4u: return 142;
  case 5u: return 271;
  case 6u: return 331;
  case 7u: return 22;
  case 8u: return 2;
  case 9u: return 92;
  case 10u: return 52;
  case 11u: return std::nullopt;
  case 12u: return 311;
  case 13u: return std::nullopt;
  case 14u: return 122;
  case 15u: return 171;
  case 16u: return 292;
  case 17u: return 112;
  case 18u: return 32;
  case 19u: return 251;
  case 20u: return 382;
  case 21u: return 191;
  case 22u: return std::nullopt;
  case 23u: return 392;
  default: return std::nullopt;
  }
}

// Exact Chaos.exe 0x00570bd0 species death sound switch (0x00570d1c / 0x00570d88).
inline std::optional<std::int32_t> pe32SpeciesDeathSoundId(
    std::uint32_t speciesId, std::uint8_t wizardVoice = 0u) noexcept {
  switch (speciesId) {
  case 0u:
  case 24u:
  case 25u:
  case 26u:
    switch (wizardVoice) {
    case 0u: return 495;
    case 1u: return 496;
    case 2u: return 497;
    case 3u: return 1102;
    case 4u: return 1202;
    default: return std::nullopt;
    }
  case 1u: return 214;
  case 2u: return 76;
  case 3u: return 232;
  case 4u: return 142;
  case 5u: return 273;
  case 6u: return 333;
  case 7u: return 22;
  case 8u: return 5;
  case 9u: return 97;
  case 10u: return 55;
  case 11u: return 371;
  case 12u: return 311;
  case 13u: return 351;
  case 14u: return 122;
  case 15u: return 171;
  case 16u: return 294;
  case 17u: return 112;
  case 18u: return 36;
  case 19u: return 253;
  case 20u: return 383;
  case 21u: return 196;
  case 22u: return 125;
  case 23u: return 393;
  default: return std::nullopt;
  }
}

// Exact Chaos.exe 0x00570a90 species taunt/gesture sound switch (0x00570b74).
inline Pe32MultiSoundIds pe32SpeciesTauntSoundIds(std::uint32_t speciesId) noexcept {
  switch (speciesId) {
  case 1u: return {1u, {212, 0, 0}};
  case 2u: return {1u, {74, 0, 0}};
  case 4u: return {1u, {144, 0, 0}};
  case 6u: return {1u, {332, 0, 0}};
  case 7u: return {1u, {24, 0, 0}};
  case 8u: return {1u, {4, 0, 0}};
  case 9u: return {1u, {98, 0, 0}};
  case 10u: return {1u, {53, 0, 0}};
  case 13u: return {1u, {350, 0, 0}};
  case 14u: return {1u, {123, 0, 0}};
  case 18u: return {1u, {33, 0, 0}};
  case 19u: return {1u, {254, 0, 0}};
  case 20u: return {1u, {381, 0, 0}};
  case 21u: return {1u, {194, 0, 0}};
  case 23u: return {2u, {391, 398, 0}};
  default: return {0u, {0, 0, 0}};
  }
}

} // namespace mnm::game
