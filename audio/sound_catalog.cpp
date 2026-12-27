#include "sound_catalog.hpp"
#include "../assets/persistence.hpp"
#include "../game/simulation/pe32_sound_tables.hpp"
#include "wave_loader.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string_view>

namespace mnm::audio {
namespace {

constexpr std::int64_t kMaxSoundsIniBytes = 2 * 1024 * 1024;
constexpr std::int32_t kMissingSoundSentinel = 9999;
constexpr std::int32_t kBlankSoundId = 1000;

std::string trim(std::string_view sv) {
    std::size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])))
        ++start;
    std::size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1])))
        --end;
    return std::string(sv.substr(start, end - start));
}

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (std::size_t i = 0; i < sv.size(); ++i)
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i])));
    return out;
}

std::optional<std::int32_t> parseInt32(std::string_view sv) {
    const std::string s = trim(sv);
    if (s.empty())
        return std::nullopt;
    std::size_t pos = 0;
    bool neg = false;
    if (s[pos] == '-') {
        neg = true;
        ++pos;
    } else if (s[pos] == '+') {
        ++pos;
    }
    if (pos >= s.size())
        return std::nullopt;
    std::int64_t acc = 0;
    for (; pos < s.size(); ++pos) {
        if (!std::isdigit(static_cast<unsigned char>(s[pos])))
            return std::nullopt;
        acc = acc * 10 + (s[pos] - '0');
        if (acc > 2147483648LL)
            return std::nullopt;
    }
    const std::int64_t val = neg ? -acc : acc;
    if (val < -2147483648LL || val > 2147483647LL)
        return std::nullopt;
    return static_cast<std::int32_t>(val);
}

std::string stripComment(std::string_view line) {
    const std::size_t semi = line.find(';');
    if (semi == std::string_view::npos)
        return std::string(line);
    return std::string(line.substr(0, semi));
}

std::string stripSingleQuotes(std::string_view value) {
    std::string s = trim(value);
    if (s.size() >= 2 && s.front() == '\'' && s.back() == '\'')
        s = s.substr(1, s.size() - 2);
    return s;
}

std::optional<std::string> resolveInstalledWave(const mnm::assets::AssetStore& store,
                                                const std::string& rawName) {
    if (rawName.empty())
        return std::nullopt;
    // Literal-first probe, followed by dequoted leaf probe for commented names
    // (such as 'Death', 'Ranged combat', 'Picview1', 'Picview2' in Sounds.ini).
    const std::string literalPath = "Sounds/" + rawName + ".wav";
    if (auto opened = store.open(literalPath);
        std::holds_alternative<std::unique_ptr<mnm::assets::AssetFile>>(opened)) {
        return literalPath;
    }
    const std::string dequoted = stripSingleQuotes(rawName);
    if (dequoted != rawName && !dequoted.empty()) {
        const std::string altPath = "Sounds/" + dequoted + ".wav";
        if (auto opened = store.open(altPath);
            std::holds_alternative<std::unique_ptr<mnm::assets::AssetFile>>(opened)) {
            return altPath;
        }
    }
    return std::nullopt;
}

// Complete data-driven species table mapping all 23 creature species + wizards
// directly to Sounds/Sounds.ini IDs (including [Randomised] groups).
// Flinch (0x005708e0) and death (0x00570bd0) IDs match Chaos.exe switch tables
// 0x00570a0c/0x00570a78 and 0x00570d1c/0x00570d88 (species 11/13/22 are silent
// on flinch = 0).
const std::vector<SpeciesSoundProfile>& builtinSpeciesProfiles() {
    static const std::vector<SpeciesSoundProfile> kTable = {
        // speciesId, name, meleeAttack, rangedAttack, death, flinch, summonAck, idle, movement, eat
        {0, "Player Wizard", 450, 701, 495, 451, 726, 452, 501, 1027},
        {1, "Brownie", 403, 211, 214, 211, 212, 212, 501, 1027},
        {2, "Centaur", 71, 71, 76, 72, 75, 74, 509, 73},
        {3, "Elf", 407, 415, 232, 231, 231, 231, 501, 1027},
        {4, "Griffin", 141, 143, 142, 142, 144, 143, 515, 1027},
        {5, "Hero", 404, 279, 273, 271, 284, 286, 502, 1027},
        {6, "Phoenix", 331, 332, 333, 331, 331, 331, 525, 1027},
        {7, "Unicorn", 21, 21, 22, 22, 24, 24, 509, 1027},
        {8, "Black Dog", 1, 6, 5, 2, 9, 4, 505, 1027},
        {9, "Manticore", 91, 95, 97, 92, 103, 98, 505, 93},
        {10, "Redcap", 51, 51, 55, 52, 53, 54, 501, 1027},
        {11, "Skeleton", 402, 404, 371, 0, 371, 522, 522, 1027},
        {12, "Vampire", 312, 311, 311, 311, 311, 311, 501, 1027},
        {13, "Wraith", 417, 417, 351, 0, 351, 416, 416, 1027},
        {14, "Zombie", 418, 121, 122, 122, 123, 123, 503, 124},
        {15, "Bat", 171, 173, 171, 171, 172, 173, 526, 1027},
        {16, "Basilisk", 291, 291, 294, 292, 291, 292, 505, 1027},
        {17, "Crocodile", 111, 111, 112, 112, 112, 112, 529, 1027},
        {18, "Dragon", 31, 35, 36, 32, 34, 33, 519, 37},
        {19, "Faun", 418, 266, 253, 251, 254, 255, 501, 256},
        {20, "Champion of Law", 380, 384, 383, 382, 385, 381, 502, 1027},
        {21, "Troll", 402, 402, 196, 191, 194, 197, 502, 192},
        {22, "Eye", 402, 1018, 125, 0, 728, 749, 749, 1027},
        {23, "Champion of Chaos", 390, 394, 393, 392, 395, 391, 502, 1027},
    };
    return kTable;
}

SpeciesSoundProfile enemyWizardProfile(std::uint32_t speciesId) {
    return {speciesId, "Enemy Wizard", 1100, 701, 1102, 1101, 726, 482, 501, 1027};
}

std::int32_t resolveSpeciesActionField(const SpeciesSoundProfile& profile,
                                       SpeciesSoundAction action) {
    switch (action) {
    case SpeciesSoundAction::meleeAttack: return profile.meleeAttack;
    case SpeciesSoundAction::rangedAttack: return profile.rangedAttack;
    case SpeciesSoundAction::death: return profile.death;
    case SpeciesSoundAction::flinch: return profile.flinch;
    case SpeciesSoundAction::summonAck: return profile.summonAck;
    case SpeciesSoundAction::idle: return profile.idle;
    case SpeciesSoundAction::movement: return profile.movement;
    case SpeciesSoundAction::eat: return profile.eat;
    }
    return 0;
}

std::int32_t surfaceFootfallSoundId(std::uint32_t speciesId, FootfallSurface surface) {
    // Dedicated locomotion species (flyers, undead bone/scythe, Eye).
    switch (speciesId) {
    case 4:  return 515; // Griffin wing beats
    case 6:  return 525; // Phoenix flight
    case 11: return 522; // Skeleton walk
    case 13: return 416; // Wraith scythe sharpen / hover
    case 15: return 526; // Bat fly
    case 18: return 519; // Dragon fly
    case 22: return 749; // Eye particle float
    default: break;
    }

    // Crocodile: water splash in wet/marshy, quadruped otherwise.
    if (speciesId == 17) {
        if (surface == FootfallSurface::wet || surface == FootfallSurface::marshy)
            return 529; // Water splash
        if (surface == FootfallSurface::wood)
            return 528;
        if (surface == FootfallSurface::grass)
            return 506;
        if (surface == FootfallSurface::undergrowth)
            return 516;
        return 505;
    }

    // Hooved species (Centaur 2, Unicorn 7).
    if (speciesId == 2 || speciesId == 7) {
        switch (surface) {
        case FootfallSurface::hard:        return 509; // Unicorn-Centaur footfalls (Hard)
        case FootfallSurface::grass:       return 506; // Quadruped (Grass)
        case FootfallSurface::wood:        return 528; // Quadruped (Wood)
        case FootfallSurface::marshy:      return 507; // Quadruped (Marshy)
        case FootfallSurface::wet:         return 508; // Quadruped (Wet)
        case FootfallSurface::undergrowth: return 516; // Undergrowth movement
        }
    }

    // Quadruped species (Black Dog 8, Manticore 9, Basilisk 16).
    if (speciesId == 8 || speciesId == 9 || speciesId == 16) {
        switch (surface) {
        case FootfallSurface::grass:       return 506;
        case FootfallSurface::hard:        return 505;
        case FootfallSurface::wood:        return 528;
        case FootfallSurface::marshy:      return 507;
        case FootfallSurface::wet:         return 508;
        case FootfallSurface::undergrowth: return 516;
        }
    }

    // Bipeds & wizards (0, 1, 3, 5, 10, 12, 14, 19, 20, 21, 23, 24..27).
    switch (surface) {
    case FootfallSurface::wood:        return 500; // Wood bi ff
    case FootfallSurface::grass:       return 501; // Grass bi ff
    case FootfallSurface::hard:        return 502; // Hard ground bi ff
    case FootfallSurface::marshy:      return 503; // Marshy bi ff
    case FootfallSurface::wet:         return 504; // Wet biped ff
    case FootfallSurface::undergrowth: return 516; // Undergrowth movement
    }
    return 501;
}

std::int32_t rawObjectSoundId(std::uint32_t objectId, ObjectSoundAction action) {
    if (objectId >= kWorldObjectCount)
        return 0;
    if (action == ObjectSoundAction::pickup) {
        if (objectId == 19u)
            return 1025; // Mana sprite
        return 1022;     // Pick up
    }
    // ObjectSoundAction::activate (aligned with CFG/Encrypted/objects.cfg, CFG/battletooltip.cfg,
    // and game/simulation/difficulty_artifacts.cpp: 0=Meat, 1=Bread, 2=Fruit, 3=Fish, 4=Wine, 6=Pie)
    if (objectId == 4u)
        return 1028; // Wine -> Drink
    if (objectId <= 6u && objectId != 5u)
        return 1027; // Meat, Bread, Fruit, Fish, Pie -> Eat food
    switch (objectId) {
    case 7u:  return 747;  // Gauntlet of Might
    case 8u:  return 712;  // Cloak of Invisibility
    case 9u:  return 731;  // Shifting Sands
    case 10u: return 903;  // Thor's Hammer (Thunder group 910..913)
    case 11u: return 745;  // Campaniform Bell
    case 12u: return 726;  // Dragon's Teeth
    case 13u: return 746;  // Drum of Convocation
    case 14u: return 1011; // Skull of Baaal (error buzzer)
    case 15u: return 749;  // Glasses of Vision (Particle group)
    case 16u: return 1046; // Hand of Glory (unlock)
    case 17u: return 714;  // Hex Pendant (magic immunity ward)
    case 18u: return 732;  // Holy Water
    case 19u: return 1025; // Mana Sprite
    case 20u: return 1011; // Golden Wishbone (error buzzer)
    case 21u: return 714;  // Amulet of Protection
    case 22u: return 705;  // Talisman of Spite
    case 24u: return 721;  // Salamander's Skin
    case 26u: return 718;  // Seven League Boots
    case 27u: return 744;  // Syrinx Pipes
    case 50u: return 1046; // Treasure Chest open
    case 51u: return 1046; // Door Key unlock
    case 52u: return 1046; // Chest Key unlock
    case 58u: return 726;  // Summon Champion of Chaos statue
    case 60u: return 704;  // Tangle Seed (Tanglevine)
    case 120u:
    case 121u:
    case 122u:
        return 745; // Quest Relics (The Grail, Golden Fleece, Emerald Tablet)
    default:
        break;
    }
    if (objectId >= 28u && objectId <= 49u)
        return 726; // Summoning Statues
    if (objectId >= 53u && objectId <= 56u)
        return 808; // Spell Scrolls (Page turn group 830..833)
    if (objectId >= 62u && objectId <= 119u)
        return 701; // Effigies & magic items
    return 1022;    // Generic pickup/object activation fallback
}

SpellSoundFamily classifySpellSoundFamily(std::uint32_t spellId) {
    if (spellId >= 1 && spellId <= 23)
        return SpellSoundFamily::summon;
    switch (spellId) {
    case 41:
    case 42:
    case 74:
    case 78:
    case 82:
    case 83:
    case 84:
    case 85:
    case 86:
        return SpellSoundFamily::targetedBuff;
    case 44:
    case 46:
    case 50:
    case 54:
    case 68:
    case 80:
    case 97:
    case 101:
        return SpellSoundFamily::targetedDebuff;
    case 62:
    case 71:
    case 73:
    case 89:
    case 93:
    case 94:
    case 95:
    case 96:
    case 98:
    case 99:
    case 102:
        return SpellSoundFamily::projectile;
    case 72:
    case 87:
    case 88:
    case 100:
        return SpellSoundFamily::lightning;
    case 33:
    case 34:
    case 35:
    case 58:
    case 65:
    case 75:
    case 76:
    case 77:
    case 81:
        return SpellSoundFamily::hazard;
    case 69:
    case 70:
    case 91:
    case 92:
        return SpellSoundFamily::totem;
    case 55:
        return SpellSoundFamily::teleport;
    case 36:
    case 52:
    case 60:
    case 79:
    case 90:
        return SpellSoundFamily::sacrifice;
    case 38:
        return SpellSoundFamily::terrainEdit;
    case 43:
        return SpellSoundFamily::dispel;
    default:
        return SpellSoundFamily::unknown;
    }
}

SpellSoundProfile buildSpellSoundProfile(std::uint32_t spellId, std::int32_t cfgSpellBoxSound) {
    SpellSoundProfile p;
    p.spellId = spellId;
    p.family = classifySpellSoundFamily(spellId);
    p.spellBoxSound = cfgSpellBoxSound;
    p.pe32Cast = pe32SpellCastSoundId(spellId).value_or(0);
    p.interrupt = 1011; // Spell fail 1

    const bool validBox =
        cfgSpellBoxSound > 0 && cfgSpellBoxSound != kMissingSoundSentinel &&
        cfgSpellBoxSound != kBlankSoundId;

    // Default cast cue comes directly from CFG/Encrypted/spells.cfg SpellBoxSound when valid.
    p.cast = validBox ? cfgSpellBoxSound : (p.pe32Cast > 0 ? p.pe32Cast : 701);

    switch (p.family) {
    case SpellSoundFamily::summon:
        p.cast = 726; // Summon creature
        p.impact = validBox ? cfgSpellBoxSound : 726;
        p.expire = 728; // Unsummon
        break;
    case SpellSoundFamily::targetedBuff:
        if (!validBox) {
            switch (spellId) {
            case 41: p.cast = 732; break; // Cure
            case 42: p.cast = 705; break; // Bloodlust
            case 74: p.cast = 714; break; // Iron skin
            case 78: p.cast = 1031; break; // Magic bow shoot
            case 82: p.cast = 718; break; // Haste
            case 83: p.cast = 748; break; // Magic sword
            case 84: p.cast = 750; break; // Magic wings
            case 85: p.cast = 712; break; // Invisibility
            case 86: p.cast = 726; break; // Illusion (Summon creature)
            default: p.cast = 701; break;
            }
        }
        p.impact = (spellId == 78) ? 751 : (spellId == 84 ? 753 : p.cast);
        p.expire = (spellId == 86) ? 733 : 0; // Disbelieve on illusion expiry
        break;
    case SpellSoundFamily::targetedDebuff:
        if (!validBox) {
            switch (spellId) {
            case 44: p.cast = 734; break; // Earthbind
            case 46: p.cast = 735; break; // Gorgon stare
            case 50: p.cast = 730; break; // Lure
            case 54: p.cast = 737; break; // Subversion
            case 68: p.cast = 729; break; // Winds of justice / Sloth
            case 80: p.cast = 716; break; // Levitate
            case 97: p.cast = 6; break;   // Hypnotic Gaze (PE32 PlaySpellCastSound: Dog gaze)
            case 101: p.cast = 384; break; // Paralysis Ray (Sounds.ini 384='COL ranged combat')
            default: p.cast = 701; break;
            }
        }
        p.impact = (spellId == 97 || spellId == 101) ? 713 : p.cast;
        break;
    case SpellSoundFamily::projectile: {
        // Creature ranged projectiles (93..99, 102) always use Chaos.exe's exact
        // PlaySpellCastSound (0x00571180) table rather than spells.cfg SpellBoxSound
        // (which maps Arrow/Magic Arrow to Magic bow shoot 1031 and Fire Attack to 721).
        const bool isCreatureProjectile =
            (spellId >= 93u && spellId <= 99u) || spellId == 102u;
        if (!validBox || isCreatureProjectile) {
            switch (spellId) {
            case 62: p.cast = 708; break;  // Super Fireball (PE32 PlaySpellCastSound: Fireball)
            case 71: p.cast = 708; break;  // Fireball
            case 73: p.cast = 710; break;  // Magic Sphere
            case 89: p.cast = 708; break;  // Fireball variant (PE32 PlaySpellCastSound: Fireball)
            case 93: p.cast = 415; break;  // Arrow (PE32 PlaySpellCastSound: Elf bow group 440,441)
            case 94: p.cast = 418; break;  // Stone projectile (PE32: Generic whoosh)
            case 95: p.cast = 71; break;   // Spear projectile (PE32: Centaur spear swipe)
            case 96: p.cast = 95; break;   // Quill projectile (PE32: Manticore quill)
            case 98: p.cast = 751; break;  // Magic Arrow (PE32: Magic bow)
            case 99: p.cast = 35; break;   // Fire Attack (PE32: Dragon breath fire)
            case 102: p.cast = 394; break; // COC ranged combat (PE32: 394)
            default: p.cast = 749; break;  // Particle
            }
        }
        p.impact = (spellId == 62 || spellId == 71 || spellId == 89 || spellId == 99)
                       ? 1026 // Explode group (1013, 1014)
                       : (spellId == 94 ? 1002 : (spellId == 73 ? 749 : 410));
        p.loop = (spellId == 73) ? 710 : 0;
        break;
    }
    case SpellSoundFamily::lightning:
        if (!validBox)
            p.cast = 903; // Thunder group (910..913)
        p.impact = (spellId == 87) ? 743 : 903; // Shocker / Thunder
        break;
    case SpellSoundFamily::hazard:
        if (!validBox) {
            switch (spellId) {
            case 33: p.cast = 702; break; // Gooey blob group (760..762)
            case 34: p.cast = 720; break; // Meteor strike
            case 35: p.cast = 704; break; // Tanglevine
            case 58: p.cast = 721; break; // Fire
            case 65: p.cast = 713; break; // Pestilence
            case 75: p.cast = 729; break; // Winds of justice (Tornado)
            case 76: p.cast = 724; break; // Terror
            case 77: p.cast = 739; break; // Magic mist
            case 81: p.cast = 715; break; // Judgement
            default: p.cast = 701; break;
            }
        }
        p.impact = (spellId == 33) ? 703 : (spellId == 34 ? 1026 : p.cast);
        p.loop = (spellId == 33)
                     ? 752 // Exact Chaos.exe 0x004ff60d: GOOEY_BLOBNORM ambient loop ('Generic blob')
                     : ((spellId == 58 || spellId == 65 || spellId == 75 || spellId == 77)
                            ? p.cast
                            : 0);
        p.expire = (spellId == 33) ? 752 : 0; // Generic blob on gooey blob expiry
        break;
    case SpellSoundFamily::totem:
        if (!validBox) {
            switch (spellId) {
            case 69: p.cast = 754; break; // Totem of life
            case 70: p.cast = 743; break; // Guardian / Shocker
            case 91: p.cast = 727; break; // Totem of fear
            case 92: p.cast = 717; break; // Lorelei
            default: p.cast = 727; break;
            }
        }
        p.impact = (spellId == 70) ? 743 : p.cast;
        p.loop = p.cast;
        p.expire = 728; // Unsummon
        break;
    case SpellSoundFamily::teleport:
        p.cast = validBox ? cfgSpellBoxSound : 738; // Teleport
        p.impact = 738;
        break;
    case SpellSoundFamily::sacrifice:
        if (spellId == 52) { // Raise Dead
            p.cast = validBox ? cfgSpellBoxSound : 736;
            p.impact = 736;
        } else if (spellId == 79) { // Lucifer's Farewell
            p.cast = 719; // Lucifers farewell
            p.impact = 1026;
        } else if (spellId == 90) { // Creature Explode
            p.cast = 1023; // Creature explode
            p.impact = 1026;
        } else { // 36 Unsummon, 60 Sacrifice
            p.cast = validBox ? cfgSpellBoxSound : 728;
            p.impact = 728;
        }
        break;
    case SpellSoundFamily::terrainEdit:
        p.cast = validBox ? cfgSpellBoxSound : 731; // Bury
        p.impact = 1002;                            // Rock hit grass
        break;
    case SpellSoundFamily::dispel:
        p.cast = validBox ? cfgSpellBoxSound : 733; // Disbelieve / Disenchant
        p.impact = 733;
        break;
    case SpellSoundFamily::unknown:
        p.impact = p.cast;
        break;
    }
    return p;
}

} // namespace

std::optional<std::int32_t> pe32SpellCastSoundId(std::uint32_t spellId) {
    // Exact 66-spell -> 15-sound-ID table from Chaos.exe PlaySpellCastSound (0x00571180).
    if (spellId >= 1u && spellId <= 23u)
        return 701; // Generic spell cast (all 23 creature summons)
    switch (spellId) {
    case 97u: return 6;   // Dog gaze (Hypnotic Gaze)
    case 99u: return 35;  // Dragon breath fire (Fire Attack)
    case 95u: return 71;  // Centaur spear swipe (Spear projectile)
    case 96u: return 95;  // Manticore quill (Quill projectile)
    case 102u: return 394;// COC ranged combat
    case 93u: return 415; // [Randomised] -> 440, 441 (Elf bow / Arrow)
    case 94u: return 418; // Generic whoosh (Heavy projectile)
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
    case 91u:
        return 701; // Generic spell cast
    case 62u:
    case 71u:
    case 89u:
        return 708; // Fireball & Super Fireball
    case 81u: return 715; // Judgement
    case 92u: return 717; // Lorelei
    case 55u: return 738; // Teleport
    case 77u: return 739; // Magic mist
    case 41u:
    case 42u:
    case 74u:
    case 78u:
    case 79u:
    case 80u:
    case 83u:
    case 84u:
    case 85u:
        return 749; // [Randomised] -> 740, 741, 742 (Particle)
    case 98u: return 751; // Magic bow (Magic Arrow)
    default:
        return std::nullopt;
    }
}

std::optional<std::int32_t> pe32SpecialOrderSoundId(std::uint32_t speciesId,
                                                    std::int32_t creatureOwner,
                                                    std::int32_t localPlayerOwner) noexcept {
    // Exact Chaos.exe 0x00570e10..0x00570e76 (called by 0x004fe2b2):
    // Checks creature->owner == g_localPlayerOwner ([0x644520]), then dispatches
    // species 5 (Hero) -> 0x11c (284, 'Hero ok') and species 19 (Faun) -> 0x107 (263, 'Faun OK').
    if (creatureOwner != localPlayerOwner)
        return std::nullopt;
    if (speciesId == 5u)
        return 284;
    if (speciesId == 19u)
        return 263;
    return std::nullopt;
}

std::optional<std::int32_t> pe32SpeciesMeleeStrikeSoundId(
    std::uint32_t speciesId, WizardVoiceStage wizardVoice) {
    return mnm::game::pe32SpeciesMeleeStrikeSoundId(
        speciesId, static_cast<std::uint8_t>(wizardVoice));
}

Pe32MeleeImpactSounds pe32MeleeImpactSoundIds(
    std::uint32_t attackerSpecies, WizardVoiceStage attackerVoice,
    std::uint32_t defenderSpecies, WizardVoiceStage defenderVoice) {
    const auto res = mnm::game::pe32MeleeImpactSoundIds(
        attackerSpecies, static_cast<std::uint8_t>(attackerVoice),
        defenderSpecies, static_cast<std::uint8_t>(defenderVoice));
    return {res.count, res.ids};
}

std::optional<std::int32_t> pe32SpeciesFlinchSoundId(std::uint32_t speciesId,
                                                     WizardVoiceStage wizardVoice) {
    // Exact 27-entry species switch (0x005708e0, table 0x00570a0c) + 5-entry
    // creature+0x95e wizard sub-switch (table 0x00570a78).
    switch (speciesId) {
    case 0u:
    case 24u:
    case 25u:
    case 26u:
        switch (static_cast<std::uint8_t>(wizardVoice)) {
        case 0u: return 451;  // 0x1c3 Ywiz flinch
        case 1u: return 466;  // 0x1d2 Mwiz flinch
        case 2u: return 481;  // 0x1e1 Owiz flinch
        case 3u: return 1101; // 0x44d Ewiz flinch
        case 4u: return 1201; // 0x4b1 Fwiz flinch
        default: return std::nullopt;
        }
    case 1u: return 211;  // 0xd3  Brownie
    case 2u: return 72;   // 0x48  Centaur
    case 3u: return 231;  // 0xe7  Elf
    case 4u: return 142;  // 0x8e  Griffin
    case 5u: return 271;  // 0x10f Hero
    case 6u: return 331;  // 0x14b Phoenix
    case 7u: return 22;   // 0x16  Unicorn
    case 8u: return 2;    // 0x02  Black Dog
    case 9u: return 92;   // 0x5c  Manticore
    case 10u: return 52;  // 0x34  Redcap
    case 11u: return std::nullopt; // Skeleton: silent in 0x005708e0 (jumps to ret 0x570a08)
    case 12u: return 311; // 0x137 Vampire
    case 13u: return std::nullopt; // Wraith: silent in 0x005708e0 (jumps to ret 0x570a08)
    case 14u: return 122; // 0x7a  Zombie
    case 15u: return 171; // 0xab  Bat
    case 16u: return 292; // 0x124 Basilisk
    case 17u: return 112; // 0x70  Crocodile
    case 18u: return 32;  // 0x20  Dragon
    case 19u: return 251; // 0xfb  Faun
    case 20u: return 382; // 0x17e Champion of Law
    case 21u: return 191; // 0xbf  Troll
    case 22u: return std::nullopt; // Eye: silent in 0x005708e0 (jumps to ret 0x570a08)
    case 23u: return 392; // 0x188 Champion of Chaos
    default: return std::nullopt;
    }
}

std::optional<std::int32_t> pe32SpeciesDeathSoundId(std::uint32_t speciesId,
                                                    WizardVoiceStage wizardVoice);

WizardVoiceStage pe32ClassifyWizardVoiceStage(std::string_view animOrPortraitPath,
                                              bool isMode5Player,
                                              std::int32_t mode5PortraitIndex) noexcept {
    // G04 (0x00592bb7): Mode-5 player portrait lookup table (0x5c78c4/0x5c78dc).
    std::string_view source = animOrPortraitPath;
    if (isMode5Player && mode5PortraitIndex >= 0) {
        static constexpr std::array<std::string_view, 7> kMode5Portraits{{
            "wizard1", "wizard2", "wizard3", "wizard4",
            "wizard5", "wizard6", "greek_female"
        }};
        if (static_cast<std::size_t>(mode5PortraitIndex) < kMode5Portraits.size())
            source = kMode5Portraits[static_cast<std::size_t>(mode5PortraitIndex)];
    }

    // Strip directory prefix ('/' or '\\') and extension ('.').
    if (const std::size_t slash = source.find_last_of("/\\"); slash != std::string_view::npos)
        source.remove_prefix(slash + 1u);
    if (const std::size_t dot = source.find_last_of('.'); dot != std::string_view::npos)
        source = source.substr(0u, dot);

    auto eqI = [](std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size())
            return false;
        for (std::size_t i = 0u; i < a.size(); ++i) {
            const char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
            const char cb = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] - 'A' + 'a') : b[i];
            if (ca != cb)
                return false;
        }
        return true;
    };

    // G05 (0x00592c8e..0x00592d46): exact strcmpi chain.
    if (eqI(source, "wizard1") || eqI(source, "wizard2"))
        return WizardVoiceStage::young;
    if (eqI(source, "wizard3") || eqI(source, "wizard4"))
        return WizardVoiceStage::middle;
    if (eqI(source, "wizard5") || eqI(source, "wizard6"))
        return WizardVoiceStage::old;
    if (eqI(source, "greek_female") || eqI(source, "ariadne"))
        return WizardVoiceStage::female;
    return WizardVoiceStage::enemy;
}

std::optional<std::int32_t> pe32SpeciesDeathSoundId(std::uint32_t speciesId,
                                                    WizardVoiceStage wizardVoice) {
    // Exact 27-entry species switch (0x00570bd0, table 0x00570d1c) + 5-entry
    // creature+0x95e wizard sub-switch (table 0x00570d88).
    switch (speciesId) {
    case 0u:
    case 24u:
    case 25u:
    case 26u:
        switch (static_cast<std::uint8_t>(wizardVoice)) {
        case 0u: return 495;  // 0x1ef Ywiz die
        case 1u: return 496;  // 0x1f0 Mwiz die
        case 2u: return 497;  // 0x1f1 Owiz die
        case 3u: return 1102; // 0x44e Ewiz die
        case 4u: return 1202; // 0x4b2 Fwiz die
        default: return std::nullopt;
        }
    case 1u: return 214;  // 0xd6  Brownie
    case 2u: return 76;   // 0x4c  Centaur
    case 3u: return 232;  // 0xe8  Elf
    case 4u: return 142;  // 0x8e  Griffin
    case 5u: return 273;  // 0x111 Hero
    case 6u: return 333;  // 0x14d Phoenix
    case 7u: return 22;   // 0x16  Unicorn
    case 8u: return 5;    // 0x05  Black Dog
    case 9u: return 97;   // 0x61  Manticore
    case 10u: return 55;  // 0x37  Redcap
    case 11u: return 371; // 0x173 Skeleton
    case 12u: return 311; // 0x137 Vampire
    case 13u: return 351; // 0x15f Wraith
    case 14u: return 122; // 0x7a  Zombie
    case 15u: return 171; // 0xab  Bat
    case 16u: return 294; // 0x126 Basilisk
    case 17u: return 112; // 0x70  Crocodile
    case 18u: return 36;  // 0x24  Dragon
    case 19u: return 253; // 0xfd  Faun
    case 20u: return 383; // 0x17f Champion of Law
    case 21u: return 196; // 0xc4  Troll
    case 22u: return 125; // 0x7d  Eye
    case 23u: return 393; // 0x189 Champion of Chaos
    default: return std::nullopt;
    }
}

Pe32SpeciesTauntSounds pe32SpeciesTauntSoundIds(std::uint32_t speciesId) {
    // Exact 23-case species switch (0x00570a90, table 0x00570b74, dec eax; cmp eax, 0x16):
    // Called from 0x0050f090 action 6 event 3. Species {3, 5, 11, 12, 15, 16, 17, 22}
    // and wizards {0, 24, 25, 26} are silent; species 23 emits both 391 and 398.
    switch (speciesId) {
    case 1u:  return {1u, {212, 0}};   // 0xd4  Brownie
    case 2u:  return {1u, {74, 0}};    // 0x4a  Centaur
    case 4u:  return {1u, {144, 0}};   // 0x90  Griffin
    case 6u:  return {1u, {332, 0}};   // 0x14c Phoenix
    case 7u:  return {1u, {24, 0}};    // 0x18  Unicorn
    case 8u:  return {1u, {4, 0}};     // 0x04  Black Dog
    case 9u:  return {1u, {98, 0}};    // 0x62  Manticore
    case 10u: return {1u, {53, 0}};    // 0x35  Redcap
    case 13u: return {1u, {350, 0}};   // 0x15e Wraith
    case 14u: return {1u, {123, 0}};   // 0x7b  Zombie
    case 18u: return {1u, {33, 0}};    // 0x21  Dragon
    case 19u: return {1u, {254, 0}};   // 0xfe  Faun
    case 20u: return {1u, {381, 0}};   // 0x17d Champion of Law
    case 21u: return {1u, {194, 0}};   // 0xc2  Troll
    case 23u: return {2u, {391, 398}}; // 0x187 + 0x18e Champion of Chaos (roar + clicks)
    default:  return {0u, {0, 0}};
    }
}

SoundCatalog SoundCatalog::load(const std::filesystem::path& assetsRoot) {
    auto created = mnm::assets::AssetStore::create(assetsRoot);
    if (const auto* err = std::get_if<mnm::assets::Error>(&created))
        throw std::runtime_error("Invalid audio assets root: " + err->detail);
    const auto store = std::get<mnm::assets::AssetStore>(std::move(created));

    auto iniOpened = store.open("Sounds/Sounds.ini");
    if (const auto* err = std::get_if<mnm::assets::Error>(&iniOpened))
        throw std::runtime_error("Cannot open Sounds/Sounds.ini: " + err->detail);
    auto& iniFile = *std::get<std::unique_ptr<mnm::assets::AssetFile>>(iniOpened);

    auto iniBytesRes = mnm::assets::readWhole(iniFile, kMaxSoundsIniBytes);
    if (const auto* err = std::get_if<mnm::assets::Error>(&iniBytesRes))
        throw std::runtime_error("Cannot read Sounds/Sounds.ini: " + err->detail);
    const auto& iniBytes = std::get<std::vector<std::uint8_t>>(iniBytesRes);

    SoundCatalog catalog;
    catalog.root_ = store.root();

    const std::string text(reinterpret_cast<const char*>(iniBytes.data()), iniBytes.size());
    std::string section;
    std::size_t lineStart = 0;
    while (lineStart <= text.size()) {
        const std::size_t nl = text.find('\n', lineStart);
        const std::size_t lineEnd = (nl == std::string::npos) ? text.size() : nl;
        std::string line = stripComment(std::string_view(text).substr(lineStart, lineEnd - lineStart));
        line = trim(line);
        lineStart = (nl == std::string::npos) ? text.size() + 1 : nl + 1;

        if (line.empty())
            continue;
        if (line.front() == '[' && line.back() == ']') {
            section = toLowerAscii(trim(std::string_view(line).substr(1, line.size() - 2)));
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = trim(std::string_view(line).substr(0, eq));
        const std::string val = trim(std::string_view(line).substr(eq + 1));
        if (key.empty() || val.empty())
            continue;

        if (section == "tuning") {
            const std::string lk = toLowerAscii(key);
            if (auto n = parseInt32(val)) {
                if (lk == "maxsounddistance" && *n > 0)
                    catalog.tuning_.maxSoundDistance = static_cast<std::uint32_t>(*n);
                else if (lk == "maxpandistance" && *n > 0)
                    catalog.tuning_.maxPanDistance = static_cast<std::uint32_t>(*n);
                else if (lk == "soundsindarkness")
                    catalog.tuning_.soundsInDarkness = *n;
                else if (lk == "singlesounddistance" && *n > 0)
                    catalog.tuning_.singleSoundDistance = static_cast<std::uint32_t>(*n);
            }
        } else if (section == "optimisation") {
            if (toLowerAscii(key) == "maxsimultaneoussounds") {
                if (auto n = parseInt32(val); n && *n > 0 && *n <= 128)
                    catalog.tuning_.maxSimultaneousSounds = static_cast<std::uint32_t>(*n);
            }
        } else if (section == "sounds") {
            auto id = parseInt32(key);
            if (!id || *id <= 0)
                continue;
            const std::string cleanedName = stripSingleQuotes(val);
            SoundEntry entry;
            entry.id = *id;
            entry.name = cleanedName;
            if (auto resolved = resolveInstalledWave(store, cleanedName)) {
                entry.relativePath = *resolved;
                entry.playable = true;
            }
            catalog.entries_[entry.id] = std::move(entry);
        } else if (section == "randomised") {
            auto groupId = parseInt32(key);
            if (!groupId || *groupId <= 0)
                continue;
            std::vector<std::int32_t> members;
            std::size_t pos = 0;
            while (pos <= val.size()) {
                const std::size_t comma = val.find(',', pos);
                const std::string_view token =
                    std::string_view(val).substr(pos, comma == std::string::npos ? comma : comma - pos);
                if (auto m = parseInt32(token); m && *m > 0)
                    members.push_back(*m);
                if (comma == std::string::npos)
                    break;
                pos = comma + 1;
            }
            if (members.empty())
                continue;
            auto& entry = catalog.entries_[*groupId];
            entry.id = *groupId;
            entry.isRandomGroup = true;
            entry.members = std::move(members);
        }
    }

    if (catalog.entries_.empty())
        throw std::runtime_error("Sounds/Sounds.ini contains no valid sound entries");

    // Mark randomised groups as playable whenever at least one concrete member is playable.
    for (auto& [id, entry] : catalog.entries_) {
        if (!entry.isRandomGroup)
            continue;
        bool anyMemberPlayable = false;
        for (std::int32_t memberId : entry.members) {
            const auto it = catalog.entries_.find(memberId);
            if (it != catalog.entries_.end() && !it->second.isRandomGroup && it->second.playable) {
                anyMemberPlayable = true;
                break;
            }
        }
        entry.playable = anyMemberPlayable || !entry.relativePath.empty();
    }

    // Parse CFG/Encrypted/spells.cfg when present to ingest authoritative SpellBoxSound IDs.
    std::map<std::uint32_t, std::int32_t> cfgSpellBoxSounds;
    if (auto spOpened = store.open("CFG/Encrypted/spells.cfg");
        std::holds_alternative<std::unique_ptr<mnm::assets::AssetFile>>(spOpened)) {
        auto& spFile = *std::get<std::unique_ptr<mnm::assets::AssetFile>>(spOpened);
        auto cfgRes = mnm::assets::loadConfig(spFile, true);
        if (const auto* cfg = std::get_if<mnm::assets::Config>(&cfgRes)) {
            catalog.hasSpellsCfg_ = true;
            for (const auto& [secName, kv] : cfg->sections) {
                const std::string lower = toLowerAscii(secName);
                if (lower.rfind("spell_", 0) != 0)
                    continue;
                auto spId = parseInt32(std::string_view(lower).substr(6));
                if (!spId || *spId < 0 || *spId > 255)
                    continue;
                const auto it = kv.find("spellboxsound");
                if (it != kv.end()) {
                    if (auto snd = parseInt32(it->second))
                        cfgSpellBoxSounds[static_cast<std::uint32_t>(*spId)] = *snd;
                }
            }
        }
    }

    // Build spell sound profiles for every spell in spells.cfg and every S6 catalog spell.
    for (std::uint32_t spellId = 1; spellId <= 103; ++spellId) {
        const auto cfgIt = cfgSpellBoxSounds.find(spellId);
        const std::int32_t boxSound = (cfgIt != cfgSpellBoxSounds.end()) ? cfgIt->second : 0;
        if (classifySpellSoundFamily(spellId) == SpellSoundFamily::unknown &&
            (boxSound <= 0 || boxSound == kMissingSoundSentinel || boxSound == kBlankSoundId)) {
            continue;
        }
        catalog.spells_[spellId] = buildSpellSoundProfile(spellId, boxSound);
    }

    return catalog;
}

const SoundEntry* SoundCatalog::entry(std::int32_t soundId) const {
    const auto it = entries_.find(soundId);
    return (it != entries_.end()) ? &it->second : nullptr;
}

std::optional<std::int32_t> SoundCatalog::resolveSoundId(std::int32_t soundId,
                                                         std::uint32_t selectionSeed) const {
    const SoundEntry* e = entry(soundId);
    if (!e || !e->playable)
        return std::nullopt;
    if (e->isRandomGroup && !e->members.empty()) {
        std::vector<std::int32_t> playableMembers;
        playableMembers.reserve(e->members.size());
        for (std::int32_t m : e->members) {
            const SoundEntry* me = entry(m);
            if (me && !me->isRandomGroup && me->playable && !me->relativePath.empty())
                playableMembers.push_back(m);
        }
        if (!playableMembers.empty())
            return playableMembers[selectionSeed % playableMembers.size()];
    }
    if (!e->relativePath.empty())
        return e->id;
    return std::nullopt;
}

std::optional<std::int32_t> SoundCatalog::resolveSoundIdWithPe32Fallback(
    std::int32_t soundId,
    std::uint32_t selectionSeed,
    bool strictPe32Fallback) const {
    if (const auto direct = resolveSoundId(soundId, selectionSeed))
        return direct;
    // INTENTIONAL NATIVE FIX (RBF-04 & RBF-13, see docs/retail-bug-fixes.md):
    // - RBF-04: Retail Sounds.ini commented out `;1024='Creature shatter'` while
    //   Chaos.exe still dispatches PlaySound3D(1024) at 0x00513ece; alias to
    //   1023 ('Creature explode') rather than generic impact 410.
    // - RBF-13: Retail Sounds.ini maps 1016='Stream' but Stream.wav was omitted
    //   from the CD; alias to 1021 ('Water') rather than generic impact 410.
    if (!strictPe32Fallback) {
        if (soundId == 1024) {
            if (const auto shatterAlias = resolveSoundId(1023, selectionSeed))
                return shatterAlias;
        } else if (soundId == 1016) {
            if (const auto streamAlias = resolveSoundId(1021, selectionSeed))
                return streamAlias;
        }
    }
    return resolveSoundId(kPe32MissingSoundFallbackId, selectionSeed);
}

std::optional<std::string> SoundCatalog::resolveWavePath(std::int32_t soundId,
                                                         std::uint32_t selectionSeed) const {
    const auto resolved = resolveSoundId(soundId, selectionSeed);
    if (!resolved)
        return std::nullopt;
    const SoundEntry* e = entry(*resolved);
    if (!e || e->relativePath.empty())
        return std::nullopt;
    return e->relativePath;
}

std::optional<SpeciesSoundProfile> SoundCatalog::speciesProfile(std::uint32_t speciesId,
                                                                bool enemyWizard) const {
    if (speciesId == 0 || (speciesId >= 24 && speciesId <= 27)) {
        if (enemyWizard)
            return enemyWizardProfile(speciesId);
        if (speciesId == 24) {
            auto p = wizardProfile(WizardVoiceStage::middle);
            p.speciesId = speciesId;
            return p;
        }
        if (speciesId == 25) {
            auto p = wizardProfile(WizardVoiceStage::old);
            p.speciesId = speciesId;
            return p;
        }
        if (speciesId == 26) {
            auto p = wizardProfile(WizardVoiceStage::female);
            p.speciesId = speciesId;
            return p;
        }
        if (speciesId == 27) {
            auto p = builtinSpeciesProfiles().front();
            p.speciesId = speciesId;
            p.name = "Hermes";
            // Exact Chaos.exe 0x005708e0: out-of-range species 27 has silent flinch.
            p.flinch = 0;
            return p;
        }
        auto p = builtinSpeciesProfiles().front();
        p.speciesId = speciesId;
        return p;
    }
    const auto& table = builtinSpeciesProfiles();
    for (const auto& row : table) {
        if (row.speciesId == speciesId)
            return row;
    }
    return std::nullopt;
}

const std::vector<std::uint32_t>& canonicalPlayerSpellIds() {
    // Exact 63 player-castable spell IDs from CFG/Encrypted/mitems.cfg (21 ingredients x 3 alignments).
    static const std::vector<std::uint32_t> kSpells = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
        33, 34, 35, 38, 41, 42, 43, 44, 46, 50, 52, 54, 55, 58, 60, 62, 65, 68, 69, 70, 71,
        72, 73, 74, 75, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 91, 92,
    };
    return kSpells;
}

std::optional<std::int32_t> SoundCatalog::speciesSoundId(std::uint32_t speciesId,
                                                         SpeciesSoundAction action,
                                                         bool enemyWizard) const {
    const auto profile = speciesProfile(speciesId, enemyWizard);
    if (!profile)
        return std::nullopt;
    const std::int32_t id = resolveSpeciesActionField(*profile, action);
    if (id <= 0)
        return std::nullopt;
    const SoundEntry* e = entry(id);
    if (!e || !e->playable)
        return std::nullopt;
    return id;
}

std::optional<std::int32_t> SoundCatalog::speciesMovementSoundId(std::uint32_t speciesId,
                                                                 FootfallSurface surface) const {
    if (speciesId > 27u)
        return std::nullopt;
    const std::int32_t id = surfaceFootfallSoundId(speciesId, surface);
    if (id <= 0)
        return std::nullopt;
    const SoundEntry* e = entry(id);
    if (!e || !e->playable)
        return std::nullopt;
    return id;
}

std::optional<std::int32_t> SoundCatalog::specialOrderSoundId(std::uint32_t speciesId,
                                                              std::int32_t creatureOwner,
                                                              std::int32_t localPlayerOwner) const {
    const auto id = pe32SpecialOrderSoundId(speciesId, creatureOwner, localPlayerOwner);
    if (!id)
        return std::nullopt;
    const SoundEntry* e = entry(*id);
    if (!e || !e->playable)
        return std::nullopt;
    return id;
}

SpeciesSoundProfile SoundCatalog::wizardProfile(WizardVoiceStage stage) const {
    switch (stage) {
    case WizardVoiceStage::young:
        return {0, "Young Cornelius", 450, 701, 495, 451, 726, 452, 501, 1027};
    case WizardVoiceStage::middle:
        return {0, "Middle Cornelius", 465, 701, 496, 466, 726, 467, 501, 1027};
    case WizardVoiceStage::old:
        return {0, "Old Cornelius", 480, 701, 497, 481, 726, 482, 501, 1027};
    case WizardVoiceStage::female:
        return {0, "Friendly Wizard", 1200, 701, 1202, 1201, 726, 452, 501, 1027};
    case WizardVoiceStage::enemy:
        return {0, "Enemy Wizard", 1100, 701, 1102, 1101, 726, 482, 501, 1027};
    }
    return {0, "Friendly Wizard", 1200, 701, 1202, 1201, 726, 452, 501, 1027};
}

std::optional<std::int32_t> SoundCatalog::wizardSoundId(WizardVoiceStage stage,
                                                        SpeciesSoundAction action) const {
    const auto profile = wizardProfile(stage);
    const std::int32_t id = resolveSpeciesActionField(profile, action);
    if (id <= 0)
        return std::nullopt;
    const SoundEntry* e = entry(id);
    if (!e || !e->playable)
        return std::nullopt;
    return id;
}

std::optional<SpellSoundProfile> SoundCatalog::spellProfile(std::uint32_t spellId) const {
    const auto it = spells_.find(spellId);
    if (it == spells_.end())
        return std::nullopt;
    return it->second;
}

std::optional<std::int32_t> SoundCatalog::spellSoundId(std::uint32_t spellId,
                                                       SpellSoundPhase phase) const {
    const auto profile = spellProfile(spellId);
    if (!profile)
        return std::nullopt;
    std::int32_t id = 0;
    switch (phase) {
    case SpellSoundPhase::cast: id = profile->cast; break;
    case SpellSoundPhase::impact: id = profile->impact; break;
    case SpellSoundPhase::loop: id = profile->loop; break;
    case SpellSoundPhase::expire: id = profile->expire; break;
    case SpellSoundPhase::interrupt: id = profile->interrupt; break;
    case SpellSoundPhase::pe32Cast: id = (profile->pe32Cast > 0) ? profile->pe32Cast : profile->cast; break;
    }
    if (id <= 0)
        return std::nullopt;
    const SoundEntry* e = entry(id);
    if (!e || !e->playable)
        return std::nullopt;
    return id;
}

std::optional<std::int32_t> SoundCatalog::objectSoundId(std::uint32_t objectId,
                                                        ObjectSoundAction action) const {
    const std::int32_t id = rawObjectSoundId(objectId, action);
    if (id <= 0)
        return std::nullopt;
    const SoundEntry* e = entry(id);
    if (!e || !e->playable)
        return std::nullopt;
    return id;
}

std::int32_t SoundCatalog::systemCueSoundId(SystemSoundCue cue,
                                            std::uint32_t selectionSeed) const {
    switch (cue) {
    case SystemSoundCue::orderClick: return 822;          // Default click
    case SystemSoundCue::spellClick: return 820;          // Spell click
    case SystemSoundCue::scannerClick: return 821;        // Scanner click
    case SystemSoundCue::pageTurn: return 808;            // Page turn group (830..833)
    case SystemSoundCue::interfaceEnter: return 804;      // Interface start-enter
    case SystemSoundCue::castGeneric: return 701;         // Generic spell cast
    case SystemSoundCue::castFail: return (selectionSeed % 2u == 0u) ? 1011 : 1012;
    case SystemSoundCue::castInterrupt: return (selectionSeed % 2u == 0u) ? 1012 : 1011;
    case SystemSoundCue::summonCast: return 726;          // Summon creature
    case SystemSoundCue::manaRecharge: return 1029;       // Mana recharge
    case SystemSoundCue::manaSprite: return 1025;         // Mana sprite
    case SystemSoundCue::itemPickup: return 1022;         // Pick up
    case SystemSoundCue::eatFood: return 1027;            // Eat food
    case SystemSoundCue::drink: return 1028;              // Drink
    case SystemSoundCue::portalOpen: return 1044;         // Portal open
    case SystemSoundCue::switchToggle: return 1045;       // Switch
    case SystemSoundCue::doorOpen: return 1046;           // Door open 1
    case SystemSoundCue::doorClose: return 1020;          // Door close 1
    case SystemSoundCue::bridgeCollapse: return 1047;     // Bridge Collapse
    case SystemSoundCue::buildingFall: return 1030;       // Building fall
    case SystemSoundCue::genericMeleeHit: return 410;     // Generic impact
    case SystemSoundCue::creatureExplode: return 1023;    // Creature explode
    case SystemSoundCue::friendlyWizardDeath: return 495; // Ywiz die (live Chaos.exe parity)
    case SystemSoundCue::enemyWizardDeath: return 1102;   // Ewiz die
    case SystemSoundCue::victorySting: return 745;        // Campaniform bell
    case SystemSoundCue::defeatSting: return 495;         // Ywiz die (live Chaos.exe parity)
    case SystemSoundCue::keyClick: return 801 + static_cast<std::int32_t>(selectionSeed % 3u);
    case SystemSoundCue::grimoireImageOpen: return 812;   // Picview1
    case SystemSoundCue::grimoireImageClose: return 813;  // Picview2
    case SystemSoundCue::spellResearchComplete: return 745; // Campaniform bell
    case SystemSoundCue::talismanEquip: return 820;       // Spell click
    case SystemSoundCue::gateOpen: return 1019;           // Gate 1
    case SystemSoundCue::portalAmbient:
        return 1040 + static_cast<std::int32_t>(selectionSeed % 3u); // Portal 1..3
    case SystemSoundCue::countdownTick: return 1048;      // Timer
    case SystemSoundCue::ambientCrickets: return 1015;    // Crickets
    case SystemSoundCue::ambientWater: return 1021;       // Water
    }
    return 701;
}

SoundCatalogAuditReport SoundCatalog::auditCoverage() const {
    SoundCatalogAuditReport rep;
    rep.totalIniEntries = entryCount();
    rep.playableIniEntries = playableEntryCount();
    rep.groupCount = groupCount();
    rep.missingIniIds = missingSoundIds();

    std::set<std::int32_t> reachableWaves;
    auto recordId = [&](std::int32_t id) {
        const SoundEntry* e = entry(id);
        if (!e || !e->playable)
            return;
        if (e->isRandomGroup) {
            for (std::int32_t m : e->members) {
                const SoundEntry* me = entry(m);
                if (me && !me->isRandomGroup && me->playable && !me->relativePath.empty())
                    reachableWaves.insert(m);
            }
        } else if (!e->relativePath.empty()) {
            reachableWaves.insert(e->id);
        }
    };

    // 1. All 63 player spells + all supported spells.
    for (std::uint32_t spId : canonicalPlayerSpellIds()) {
        const auto cast = spellSoundId(spId, SpellSoundPhase::cast);
        const auto impact = spellSoundId(spId, SpellSoundPhase::impact);
        const auto interrupt = spellSoundId(spId, SpellSoundPhase::interrupt);
        if (cast && impact && interrupt &&
            resolveWavePath(*cast).has_value() &&
            resolveWavePath(*impact).has_value() &&
            resolveWavePath(*interrupt).has_value()) {
            ++rep.playerSpellsCovered;
        } else {
            rep.missingPlayerSpells.push_back(spId);
        }
    }
    for (const auto& [spId, prof] : spells_) {
        const auto cast = spellSoundId(spId, SpellSoundPhase::cast);
        const auto impact = spellSoundId(spId, SpellSoundPhase::impact);
        const auto interrupt = spellSoundId(spId, SpellSoundPhase::interrupt);
        if (cast && impact && interrupt)
            ++rep.totalSpellsCovered;
        for (auto phase : {SpellSoundPhase::cast, SpellSoundPhase::impact, SpellSoundPhase::loop,
                           SpellSoundPhase::expire, SpellSoundPhase::interrupt}) {
            if (const auto id = spellSoundId(spId, phase))
                recordId(*id);
        }
    }

    // 2. All 23 creature species across all 8 actions + 6 footfall surfaces.
    constexpr std::array<SpeciesSoundAction, 8> kActions = {
        SpeciesSoundAction::meleeAttack, SpeciesSoundAction::rangedAttack,
        SpeciesSoundAction::death,       SpeciesSoundAction::flinch,
        SpeciesSoundAction::summonAck,   SpeciesSoundAction::idle,
        SpeciesSoundAction::movement,    SpeciesSoundAction::eat,
    };
    constexpr std::array<FootfallSurface, 6> kSurfaces = {
        FootfallSurface::grass,  FootfallSurface::hard, FootfallSurface::wood,
        FootfallSurface::marshy, FootfallSurface::wet,  FootfallSurface::undergrowth,
    };
    for (std::uint32_t sp : supportedSpeciesIds()) {
        bool ok = true;
        for (auto act : kActions) {
            const auto id = speciesSoundId(sp, act);
            if (act == SpeciesSoundAction::flinch && !pe32SpeciesFlinchSoundId(sp).has_value()) {
                // Exact PE32 0x005708e0 silent-flinch contract (species 11 Skeleton, 13 Wraith, 22 Eye).
                if (id.has_value())
                    ok = false;
                continue;
            }
            if (!id || !resolveWavePath(*id).has_value()) {
                ok = false;
            } else {
                recordId(*id);
            }
        }
        for (auto surf : kSurfaces) {
            const auto id = speciesMovementSoundId(sp, surf);
            if (!id || !resolveWavePath(*id).has_value()) {
                ok = false;
            } else {
                recordId(*id);
            }
        }
        if (ok)
            ++rep.speciesCovered;
        else
            rep.missingSpeciesIds.push_back(sp);
    }

    // 2b. PE32 player-owned special order ack sounds (0x00570e10: Hero 284, Faun 263).
    for (std::uint32_t sp : {5u, 19u}) {
        if (const auto id = specialOrderSoundId(sp, 0, 0)) {
            if (resolveWavePath(*id).has_value())
                recordId(*id);
        }
    }

    // 3. All 5 wizard voice stages across all 8 actions (PE32 creature+0x95e order 0..4).
    constexpr std::array<WizardVoiceStage, 5> kStages = {
        WizardVoiceStage::young,  WizardVoiceStage::middle, WizardVoiceStage::old,
        WizardVoiceStage::enemy,  WizardVoiceStage::female,
    };
    for (auto st : kStages) {
        bool ok = true;
        for (auto act : kActions) {
            const auto id = wizardSoundId(st, act);
            if (!id || !resolveWavePath(*id).has_value()) {
                ok = false;
            } else {
                recordId(*id);
            }
        }
        if (ok)
            ++rep.wizardStagesCovered;
    }

    // 4. All 123 world objects (0..122) across pickup & activate.
    for (std::uint32_t objId = 0; objId < kWorldObjectCount; ++objId) {
        const auto pId = objectSoundId(objId, ObjectSoundAction::pickup);
        const auto aId = objectSoundId(objId, ObjectSoundAction::activate);
        if (pId && aId && resolveWavePath(*pId).has_value() && resolveWavePath(*aId).has_value()) {
            ++rep.objectsCovered;
            recordId(*pId);
            recordId(*aId);
        } else {
            rep.missingObjectIds.push_back(objId);
        }
    }

    // 5. All 36 system/UI/Grimoire/Door/Ambient cues (probing seeds 0..3 for cycling cues).
    constexpr std::array<SystemSoundCue, kSystemSoundCueCount> kAllSystemCues = {
        SystemSoundCue::orderClick,          SystemSoundCue::spellClick,
        SystemSoundCue::scannerClick,        SystemSoundCue::pageTurn,
        SystemSoundCue::interfaceEnter,      SystemSoundCue::castGeneric,
        SystemSoundCue::castFail,            SystemSoundCue::castInterrupt,
        SystemSoundCue::summonCast,          SystemSoundCue::manaRecharge,
        SystemSoundCue::manaSprite,          SystemSoundCue::itemPickup,
        SystemSoundCue::eatFood,             SystemSoundCue::drink,
        SystemSoundCue::portalOpen,          SystemSoundCue::switchToggle,
        SystemSoundCue::doorOpen,            SystemSoundCue::doorClose,
        SystemSoundCue::bridgeCollapse,      SystemSoundCue::buildingFall,
        SystemSoundCue::genericMeleeHit,     SystemSoundCue::creatureExplode,
        SystemSoundCue::friendlyWizardDeath, SystemSoundCue::enemyWizardDeath,
        SystemSoundCue::victorySting,        SystemSoundCue::defeatSting,
        SystemSoundCue::keyClick,            SystemSoundCue::grimoireImageOpen,
        SystemSoundCue::grimoireImageClose,  SystemSoundCue::spellResearchComplete,
        SystemSoundCue::talismanEquip,       SystemSoundCue::gateOpen,
        SystemSoundCue::portalAmbient,       SystemSoundCue::countdownTick,
        SystemSoundCue::ambientCrickets,     SystemSoundCue::ambientWater,
    };
    for (auto cue : kAllSystemCues) {
        bool ok = true;
        for (std::uint32_t seed = 0; seed < 3u; ++seed) {
            const std::int32_t id = systemCueSoundId(cue, seed);
            if (!resolveWavePath(id, seed).has_value()) {
                ok = false;
            } else {
                recordId(id);
            }
        }
        if (ok)
            ++rep.systemCuesCovered;
        else
            rep.missingSystemCues.push_back(cue);
    }

    rep.reachableConcreteWaveCount = reachableWaves.size();
    return rep;
}

std::size_t SoundCatalog::playableEntryCount() const {
    std::size_t n = 0;
    for (const auto& [id, e] : entries_) {
        if (e.playable)
            ++n;
    }
    return n;
}

std::size_t SoundCatalog::groupCount() const {
    std::size_t n = 0;
    for (const auto& [id, e] : entries_) {
        if (e.isRandomGroup)
            ++n;
    }
    return n;
}

std::vector<std::int32_t> SoundCatalog::missingSoundIds() const {
    std::vector<std::int32_t> out;
    for (const auto& [id, e] : entries_) {
        if (!e.playable)
            out.push_back(id);
    }
    return out;
}

std::vector<std::uint32_t> SoundCatalog::supportedSpeciesIds() const {
    std::vector<std::uint32_t> out;
    out.reserve(23);
    for (const auto& row : builtinSpeciesProfiles()) {
        if (row.speciesId >= 1 && row.speciesId <= 23)
            out.push_back(row.speciesId);
    }
    return out;
}

std::vector<std::uint32_t> SoundCatalog::supportedSpellIds() const {
    std::vector<std::uint32_t> out;
    out.reserve(spells_.size());
    for (const auto& [id, prof] : spells_)
        out.push_back(id);
    return out;
}

SoundCatalogPlayer::SoundCatalogPlayer(SoundCatalog catalog,
                                       mnm::assets::AssetStore store,
                                       std::uint32_t outputRate,
                                       std::uint32_t memoryBudgetBytes)
    : catalog_(std::move(catalog)),
      store_(std::move(store)),
      device_(memoryBudgetBytes, 1024, outputRate) {
    if (device_.createPrimary(0x81u, primary_) != Error::ok)
        throw std::runtime_error("Cannot initialize native audio primary buffer");
    device_.setPrimaryVolume(masterVolume_);
    device_.playPrimary(1u);
}

std::optional<BufferId> SoundCatalogPlayer::ensureBufferLoaded(std::int32_t concreteSoundId) {
    const auto it = bufferCache_.find(concreteSoundId);
    if (it != bufferCache_.end())
        return it->second;

    const SoundEntry* e = catalog_.entry(concreteSoundId);
    if (!e || !e->playable || e->relativePath.empty())
        return std::nullopt;

    auto opened = store_.open(e->relativePath);
    auto* filePtr = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened);
    if (!filePtr || !*filePtr)
        return std::nullopt;

    Wave wave;
    try {
        wave = loadWave(**filePtr);
    } catch (const std::exception&) {
        return std::nullopt;
    }
    if (wave.samples.empty())
        return std::nullopt;

    BufferId id = 0;
    if (device_.createStatic(0xeau, wave.format, wave.samples.size(), id) != Error::ok)
        return std::nullopt;
    WriteLock lock;
    if (device_.lock(id, 0, wave.samples.size(), 0, lock) != Error::ok) {
        device_.release(id);
        return std::nullopt;
    }
    std::memcpy(lock.first.data, wave.samples.data(), wave.samples.size());
    if (device_.unlock(lock, wave.samples.size(), 0) != Error::ok) {
        device_.release(id);
        return std::nullopt;
    }
    bufferCache_[concreteSoundId] = id;
    return id;
}

bool SoundCatalogPlayer::preloadSoundId(std::int32_t soundId) {
    const SoundEntry* e = catalog_.entry(soundId);
    if (!e || !e->playable)
        return false;
    if (e->isRandomGroup) {
        bool anyLoaded = false;
        for (std::int32_t m : e->members) {
            if (ensureBufferLoaded(m).has_value())
                anyLoaded = true;
        }
        return anyLoaded;
    }
    return ensureBufferLoaded(e->id).has_value();
}

SpatialMixResult computePe32SpatialMix(const SoundTuning& tuning,
                                       const SpatialListener2D& listener,
                                       const SpatialEmitter2D& emitter) {
    SpatialMixResult out;
    constexpr float kMaxReasonableCoord = 1e7f;
    if (!std::isfinite(listener.x) || !std::isfinite(listener.y) ||
        !std::isfinite(emitter.x) || !std::isfinite(emitter.y) ||
        std::abs(listener.x) > kMaxReasonableCoord ||
        std::abs(listener.y) > kMaxReasonableCoord ||
        std::abs(emitter.x) > kMaxReasonableCoord ||
        std::abs(emitter.y) > kMaxReasonableCoord) {
        return out;
    }
    if (tuning.maxSoundDistance == 0) {
        return out;
    }

    auto wrapToroidalDelta = [](float delta, float span) -> float {
        if (!(span > 0.0f) || !std::isfinite(span))
            return delta;
        delta = std::fmod(delta, span);
        if (delta > span * 0.5f)
            delta -= span;
        else if (delta < -span * 0.5f)
            delta += span;
        return delta;
    };
    const float dx = wrapToroidalDelta(emitter.x - listener.x, listener.mapWidth);
    const float dy = wrapToroidalDelta(emitter.y - listener.y, listener.mapHeight);
    const float dist = std::hypot(dx, dy);
    out.distance = dist;
    if (!std::isfinite(dist)) {
        return out;
    }

    const std::int32_t maxRange = static_cast<std::int32_t>(
        std::min<std::uint32_t>(tuning.maxSoundDistance, 1000000u));
    if (dist > static_cast<float>(maxRange)) {
        out.volumeAttenuation = kPe32SilenceCutoffMb;
        return out;
    }

    const std::int32_t distTiles = static_cast<std::int32_t>(std::trunc(dist));
    std::int32_t volMb = pe32DistanceVolumeMb(distTiles, maxRange);
    if (volMb <= kPe32SilenceCutoffMb) {
        out.volumeAttenuation = kPe32SilenceCutoffMb;
        return out;
    }

    // Apply exact PE32 FOW sound muffling (0x005717ae..0x00571826).
    std::optional<std::int8_t> fowVal = emitter.fowVisibility;
    if (!fowVal.has_value() && emitter.inDarkness) {
        // Fallback when only binary inDarkness is supplied: explored shroud (-96) if
        // SoundsInDarkness permits partial audibility, or full dark (-127) if <= -100.
        fowVal = (tuning.soundsInDarkness <= -100) ? std::int8_t(-127) : std::int8_t(-96);
    }
    if (fowVal.has_value()) {
        volMb = pe32ApplyFowMufflingMb(volMb, *fowVal, tuning.soundsInDarkness);
        if (volMb <= kPe32SilenceCutoffMb) {
            out.volumeAttenuation = kPe32SilenceCutoffMb;
            return out;
        }
    }

    const std::int32_t combined =
        std::clamp(volMb + std::clamp(emitter.baseAttenuation, -10000, 0), -10000, 0);
    if (combined <= kPe32SilenceCutoffMb) {
        out.volumeAttenuation = kPe32SilenceCutoffMb;
        return out;
    }

    const std::int32_t idx = static_cast<std::int32_t>(std::lround(dx));
    const std::int32_t idy = static_cast<std::int32_t>(std::lround(dy));
    const std::int32_t screenDx =
        listener.isometric ? pe32IsometricScreenDx(idx, idy, listener.orientation) : idx;
    const std::int32_t panMb =
        pe32StereoPanMb(screenDx, static_cast<std::int32_t>(tuning.maxPanDistance));

    out.audible = true;
    out.volumeAttenuation = combined;
    out.pan = std::clamp(panMb, -kPe32MaxPanMb, kPe32MaxPanMb);
    return out;
}

SpatialMixResult computeSpatialMix(const SoundTuning& tuning,
                                   const SpatialListener2D& listener,
                                   const SpatialEmitter2D& emitter) {
    if (listener.pe32SpatialModel)
        return computePe32SpatialMix(tuning, listener, emitter);
    SpatialMixResult out;
    constexpr float kMaxReasonableCoord = 1e7f;
    if (!std::isfinite(listener.x) || !std::isfinite(listener.y) ||
        !std::isfinite(emitter.x) || !std::isfinite(emitter.y) ||
        std::abs(listener.x) > kMaxReasonableCoord ||
        std::abs(listener.y) > kMaxReasonableCoord ||
        std::abs(emitter.x) > kMaxReasonableCoord ||
        std::abs(emitter.y) > kMaxReasonableCoord) {
        return out;
    }
    if (tuning.maxSoundDistance == 0) {
        return out;
    }

    auto wrapToroidalDelta = [](float delta, float span) -> float {
        if (!(span > 0.0f) || !std::isfinite(span))
            return delta;
        delta = std::fmod(delta, span);
        if (delta > span * 0.5f)
            delta -= span;
        else if (delta < -span * 0.5f)
            delta += span;
        return delta;
    };
    const float dx = wrapToroidalDelta(emitter.x - listener.x, listener.mapWidth);
    const float dy = wrapToroidalDelta(emitter.y - listener.y, listener.mapHeight);
    const float dist = std::hypot(dx, dy);
    out.distance = dist;
    if (!std::isfinite(dist) || dist >= static_cast<float>(tuning.maxSoundDistance)) {
        return out;
    }

    const float maxDist = static_cast<float>(tuning.maxSoundDistance);
    const float singleDist = std::min<float>(static_cast<float>(tuning.singleSoundDistance), maxDist);
    std::int32_t distAtten = 0;
    if (dist > singleDist && maxDist > singleDist) {
        const float ratio = (dist - singleDist) / (maxDist - singleDist);
        distAtten = -static_cast<std::int32_t>(std::lround(ratio * 5000.0f));
    }

    std::int32_t totalAtten = std::clamp(emitter.baseAttenuation, -10000, 0) + distAtten;
    if (emitter.inDarkness) {
        if (tuning.soundsInDarkness <= -100) {
            return out;
        }
        if (tuning.soundsInDarkness < 0) {
            const float darkFraction = static_cast<float>(-tuning.soundsInDarkness) / 100.0f;
            const std::int32_t darkPenalty =
                -static_cast<std::int32_t>(std::lround(darkFraction * 3000.0f));
            totalAtten += darkPenalty;
        }
    }

    if (totalAtten <= -5000) {
        return out;
    }

    float lateral = dx;
    if (listener.isometric) {
        switch (listener.orientation & 3u) {
        case 0: lateral = (dx - dy) * 0.5f; break;
        case 1: lateral = (dx + dy) * 0.5f; break;
        case 2: lateral = -(dx - dy) * 0.5f; break;
        case 3: lateral = -(dx + dy) * 0.5f; break;
        }
    }

    std::int32_t pan = 0;
    if (tuning.maxPanDistance > 0) {
        const float norm =
            std::clamp(lateral / static_cast<float>(tuning.maxPanDistance), -1.0f, 1.0f);
        pan = static_cast<std::int32_t>(std::lround(norm * 10000.0f));
    }

    out.audible = true;
    out.volumeAttenuation = std::clamp(totalAtten, -10000, 0);
    out.pan = std::clamp(pan, -10000, 10000);
    return out;
}

void SoundCatalogPlayer::setMuted(bool muted) {
    muted_ = muted;
    device_.setPrimaryVolume(muted_ ? -10000 : masterVolume_);
}

void SoundCatalogPlayer::setMasterVolume(std::int32_t attenuation) {
    masterVolume_ = std::clamp(attenuation, -10000, 0);
    if (!muted_)
        device_.setPrimaryVolume(masterVolume_);
}

std::size_t SoundCatalogPlayer::channelIndex(AudioChannel channel) {
    const auto idx = static_cast<std::size_t>(channel);
    return idx < 4 ? idx : 1;
}

std::int32_t SoundCatalogPlayer::effectiveChannelVolume(AudioChannel channel,
                                                        std::int32_t baseVolume) const {
    const std::size_t idx = channelIndex(channel);
    if (channelMuted_[idx])
        return -10000;
    const std::int64_t combined =
        std::int64_t(std::clamp(baseVolume, -10000, 0)) + std::int64_t(channelVolumes_[idx]);
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(combined, -10000, 0));
}

void SoundCatalogPlayer::setChannelVolume(AudioChannel channel, std::int32_t attenuation) {
    channelVolumes_[channelIndex(channel)] = std::clamp(attenuation, -10000, 0);
    refreshChannelVolumes(channel);
}

std::int32_t SoundCatalogPlayer::channelVolume(AudioChannel channel) const {
    return channelVolumes_[channelIndex(channel)];
}

void SoundCatalogPlayer::setChannelMuted(AudioChannel channel, bool muted) {
    channelMuted_[channelIndex(channel)] = muted;
    refreshChannelVolumes(channel);
}

bool SoundCatalogPlayer::channelMuted(AudioChannel channel) const {
    return channelMuted_[channelIndex(channel)];
}

void SoundCatalogPlayer::refreshChannelVolumes(AudioChannel channel) {
    bool freedLoopSlot = false;
    for (const auto& v : activeVoices_) {
        if (v.channel == channel) {
            device_.setVolume(v.id, effectiveChannelVolume(channel, v.baseVolume));
        }
    }
    for (auto& loop : activeLoops_) {
        if (loop.channel == channel) {
            const bool hadVoice = (loop.voiceId != 0);
            applyLoopState(loop);
            if (hadVoice && loop.voiceId == 0)
                freedLoopSlot = true;
        }
    }
    if (freedLoopSlot)
        wakeSuspendedLoops();
}

std::size_t SoundCatalogPlayer::maxAudibleLoops() const {
    const std::size_t voiceCap =
        std::max<std::size_t>(1, catalog_.tuning().maxSimultaneousSounds);
    if (voiceCap <= 1)
        return 1;
    // Always reserve headroom for one-shot gameplay SFX so heavy fire/blob/ambient
    // loop storms can never permanently silence spell casts, hits, deaths, or UI clicks.
    const std::size_t reservedOneShots = std::min<std::size_t>(4, std::max<std::size_t>(1, voiceCap / 3));
    return std::max<std::size_t>(1, voiceCap - reservedOneShots);
}

std::size_t SoundCatalogPlayer::audibleLoopCount() const {
    std::size_t count = 0;
    for (const auto& loop : activeLoops_) {
        if (loop.voiceId != 0)
            ++count;
    }
    return count;
}

std::size_t SoundCatalogPlayer::activeVoiceCount() const {
    return activeVoices_.size() + audibleLoopCount();
}

bool SoundCatalogPlayer::makeRoomForVoice(bool allowEvictingLoop) {
    reapCompleted();
    const std::size_t voiceCap =
        std::max<std::size_t>(1, catalog_.tuning().maxSimultaneousSounds);
    while (activeVoiceCount() >= voiceCap) {
        if (!activeVoices_.empty()) {
            device_.stop(activeVoices_.front().id);
            device_.release(activeVoices_.front().id);
            activeVoices_.erase(activeVoices_.begin());
            continue;
        }
        if (!allowEvictingLoop)
            return false;
        bool evicted = false;
        for (auto& loop : activeLoops_) {
            if (loop.voiceId != 0) {
                device_.stop(loop.voiceId);
                device_.release(loop.voiceId);
                loop.voiceId = 0;
                loop.audible = false;
                evicted = true;
                break;
            }
        }
        if (!evicted)
            return false;
    }
    return true;
}

void SoundCatalogPlayer::applyLoopState(ActiveLoop& loop) {
    bool shouldBeAudible = !channelMuted(loop.channel);
    std::int32_t targetVol = loop.baseVolume;
    std::int32_t targetPan = loop.pan;

    if (shouldBeAudible && loop.emitter.has_value()) {
        const auto mix = computeSpatialMix(catalog_.tuning(), listener_, *loop.emitter);
        if (!mix.audible) {
            shouldBeAudible = false;
        } else {
            targetVol = mix.volumeAttenuation;
            targetPan = mix.pan;
        }
    }

    const std::int32_t finalVol = effectiveChannelVolume(loop.channel, targetVol);
    if (!shouldBeAudible || finalVol <= -10000) {
        if (loop.voiceId != 0) {
            device_.stop(loop.voiceId);
            device_.release(loop.voiceId);
            loop.voiceId = 0;
        }
        loop.audible = false;
        return;
    }

    if (loop.voiceId == 0) {
        if (audibleLoopCount() >= maxAudibleLoops() || !makeRoomForVoice(false)) {
            loop.audible = false;
            return;
        }
        BufferId voiceId = 0;
        if (device_.duplicate(loop.templateBuffer, voiceId) != Error::ok) {
            loop.audible = false;
            return;
        }
        device_.setVolume(voiceId, finalVol);
        device_.setPan(voiceId, std::clamp(targetPan, -10000, 10000));
        if (device_.play(voiceId, 1) != Error::ok) {
            device_.release(voiceId);
            loop.audible = false;
            return;
        }
        loop.voiceId = voiceId;
        loop.audible = true;
    } else {
        device_.setVolume(loop.voiceId, finalVol);
        device_.setPan(loop.voiceId, std::clamp(targetPan, -10000, 10000));
        loop.audible = true;
    }
}

void SoundCatalogPlayer::wakeSuspendedLoops() {
    if (audibleLoopCount() >= maxAudibleLoops())
        return;
    // Prioritize non-positional ambient beds and nearest spatial emitters when
    // waking loops that were previously suspended by loop-slot saturation.
    std::vector<std::pair<float, std::size_t>> candidates;
    candidates.reserve(activeLoops_.size());
    for (std::size_t i = 0; i < activeLoops_.size(); ++i) {
        const auto& loop = activeLoops_[i];
        if (loop.voiceId != 0 || channelMuted(loop.channel))
            continue;
        float dist = 0.0f;
        if (loop.emitter.has_value()) {
            const auto mix = computeSpatialMix(catalog_.tuning(), listener_, *loop.emitter);
            if (!mix.audible)
                continue;
            dist = mix.distance;
        } else if (effectiveChannelVolume(loop.channel, loop.baseVolume) <= -10000) {
            continue;
        }
        candidates.emplace_back(dist, i);
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const auto& a, const auto& b) {
                  return a.first != b.first ? (a.first < b.first) : (a.second < b.second);
              });
    for (const auto& [dist, idx] : candidates) {
        (void)dist;
        if (audibleLoopCount() >= maxAudibleLoops())
            break;
        applyLoopState(activeLoops_[idx]);
    }
}

void SoundCatalogPlayer::setListener(const SpatialListener2D& listener) {
    listener_ = listener;
    bool freedLoopSlot = false;
    for (auto& loop : activeLoops_) {
        if (loop.emitter.has_value()) {
            const bool hadVoice = (loop.voiceId != 0);
            applyLoopState(loop);
            if (hadVoice && loop.voiceId == 0)
                freedLoopSlot = true;
        }
    }
    if (freedLoopSlot)
        wakeSuspendedLoops();
}

void SoundCatalogPlayer::reapCompleted() {
    auto it = activeVoices_.begin();
    while (it != activeVoices_.end()) {
        const auto voice = device_.voice(it->id);
        if (!voice || voice->playback != Playback::playing) {
            device_.release(it->id);
            it = activeVoices_.erase(it);
        } else {
            ++it;
        }
    }
}

void SoundCatalogPlayer::stopAllLoops() {
    for (auto& loop : activeLoops_) {
        if (loop.voiceId != 0) {
            device_.stop(loop.voiceId);
            device_.release(loop.voiceId);
            loop.voiceId = 0;
        }
    }
    activeLoops_.clear();
}

void SoundCatalogPlayer::stopAll() {
    for (const auto& v : activeVoices_) {
        device_.stop(v.id);
        device_.release(v.id);
    }
    activeVoices_.clear();
    stopAllLoops();
}

Error SoundCatalogPlayer::mixStereo(std::size_t frames, std::vector<std::int16_t>& output) {
    const Error err = device_.mixStereo(frames, output);
    reapCompleted();
    return err;
}

bool SoundCatalogPlayer::playSoundId(std::int32_t soundId,
                                     std::uint64_t nowMs,
                                     std::int32_t volumeAttenuation,
                                     std::int32_t pan,
                                     std::uint64_t cooldownMs,
                                     AudioChannel channel) {
    return playSoundIdImpl(soundId, nowMs, volumeAttenuation, pan, cooldownMs, channel, false);
}

bool SoundCatalogPlayer::playSoundIdImpl(std::int32_t soundId,
                                         std::uint64_t nowMs,
                                         std::int32_t volumeAttenuation,
                                         std::int32_t pan,
                                         std::uint64_t cooldownMs,
                                         AudioChannel channel,
                                         bool is3D,
                                         bool pe32Fallback) {
    if (channelMuted(channel))
        return false;

    const auto lastIt = lastPlayedMs_.find(soundId);
    if (cooldownMs > 0 && lastIt != lastPlayedMs_.end() &&
        nowMs >= lastIt->second && (nowMs - lastIt->second) < cooldownMs) {
        return false;
    }

    const auto concreteId = pe32Fallback
                                ? catalog_.resolveSoundIdWithPe32Fallback(soundId, selectionCounter_++)
                                : catalog_.resolveSoundId(soundId, selectionCounter_++);
    if (!concreteId)
        return false;

    const auto templateBuf = ensureBufferLoaded(*concreteId);
    if (!templateBuf)
        return false;

    if (!makeRoomForVoice(false) && !makeRoomForVoice(true))
        return false;

    BufferId voiceId = 0;
    if (device_.duplicate(*templateBuf, voiceId) != Error::ok)
        return false;
    const std::int32_t clampedBase = std::clamp(volumeAttenuation, -10000, 0);
    const std::int32_t effectiveVol = effectiveChannelVolume(channel, clampedBase);
    const std::int32_t clampedPan = std::clamp(pan, -10000, 10000);
    device_.setVolume(voiceId, effectiveVol);
    device_.setPan(voiceId, clampedPan);
    if (device_.play(voiceId, 0) != Error::ok) {
        device_.release(voiceId);
        return false;
    }
    activeVoices_.push_back(ActiveVoice{voiceId, channel, clampedBase});
    lastPlayedMs_[soundId] = nowMs;
    lastSoundId_ = *concreteId;
    ++playedCount_;
    if (playTraceCallback_) {
        playTraceCallback_(PlayTraceRecord{
            soundId, *concreteId, is3D, false, effectiveVol, clampedPan, channel});
    }
    return true;
}

bool SoundCatalogPlayer::playSpecies(std::uint32_t speciesId,
                                     SpeciesSoundAction action,
                                     std::uint64_t nowMs,
                                     std::int32_t volumeAttenuation,
                                     std::int32_t pan,
                                     bool enemyWizard,
                                     std::uint64_t cooldownMs) {
    const auto id = catalog_.speciesSoundId(speciesId, action, enemyWizard);
    if (!id)
        return false;
    return playSoundId(*id, nowMs, volumeAttenuation, pan, cooldownMs, AudioChannel::creatures);
}

bool SoundCatalogPlayer::playSpell(std::uint32_t spellId,
                                   SpellSoundPhase phase,
                                   std::uint64_t nowMs,
                                   std::int32_t volumeAttenuation,
                                   std::int32_t pan,
                                   std::uint64_t cooldownMs) {
    const auto id = catalog_.spellSoundId(spellId, phase);
    if (!id)
        return false;
    return playSoundId(*id, nowMs, volumeAttenuation, pan, cooldownMs, AudioChannel::spells);
}

bool SoundCatalogPlayer::playSystem(SystemSoundCue cue,
                                    std::uint64_t nowMs,
                                    std::int32_t volumeAttenuation,
                                    std::int32_t pan,
                                    std::uint64_t cooldownMs) {
    const std::int32_t id = catalog_.systemCueSoundId(cue, selectionCounter_);
    return playSoundId(id, nowMs, volumeAttenuation, pan, cooldownMs, AudioChannel::ui);
}

bool SoundCatalogPlayer::playWizard(WizardVoiceStage stage,
                                    SpeciesSoundAction action,
                                    std::uint64_t nowMs,
                                    std::int32_t volumeAttenuation,
                                    std::int32_t pan,
                                    std::uint64_t cooldownMs) {
    const auto id = catalog_.wizardSoundId(stage, action);
    if (!id)
        return false;
    return playSoundId(*id, nowMs, volumeAttenuation, pan, cooldownMs, AudioChannel::creatures);
}

bool SoundCatalogPlayer::playSpeciesMovement(std::uint32_t speciesId,
                                             FootfallSurface surface,
                                             std::uint64_t nowMs,
                                             std::int32_t volumeAttenuation,
                                             std::int32_t pan,
                                             std::uint64_t cooldownMs) {
    const auto id = catalog_.speciesMovementSoundId(speciesId, surface);
    if (!id)
        return false;
    return playSoundId(*id, nowMs, volumeAttenuation, pan, cooldownMs, AudioChannel::creatures);
}

bool SoundCatalogPlayer::playSpeciesMovementAt(std::uint32_t speciesId,
                                               FootfallSurface surface,
                                               const SpatialEmitter2D& emitter,
                                               std::uint64_t nowMs,
                                               std::uint64_t cooldownMs) {
    const auto id = catalog_.speciesMovementSoundId(speciesId, surface);
    if (!id)
        return false;
    return playSoundIdAt(*id, emitter, nowMs, AudioChannel::creatures, cooldownMs);
}

bool SoundCatalogPlayer::playObject(std::uint32_t objectId,
                                    ObjectSoundAction action,
                                    std::uint64_t nowMs,
                                    std::int32_t volumeAttenuation,
                                    std::int32_t pan,
                                    std::uint64_t cooldownMs) {
    const auto id = catalog_.objectSoundId(objectId, action);
    if (!id)
        return false;
    return playSoundId(*id, nowMs, volumeAttenuation, pan, cooldownMs, AudioChannel::spells);
}

bool SoundCatalogPlayer::playObjectAt(std::uint32_t objectId,
                                      ObjectSoundAction action,
                                      const SpatialEmitter2D& emitter,
                                      std::uint64_t nowMs,
                                      std::uint64_t cooldownMs) {
    const auto id = catalog_.objectSoundId(objectId, action);
    if (!id)
        return false;
    return playSoundIdAt(*id, emitter, nowMs, AudioChannel::spells, cooldownMs);
}

bool SoundCatalogPlayer::playSoundIdAt(std::int32_t soundId,
                                       const SpatialEmitter2D& emitter,
                                       std::uint64_t nowMs,
                                       AudioChannel channel,
                                       std::uint64_t cooldownMs) {
    const auto mix = computeSpatialMix(catalog_.tuning(), listener_, emitter);
    if (!mix.audible) {
        ++culledDistanceCount_;
        if (playTraceCallback_) {
            playTraceCallback_(PlayTraceRecord{
                soundId, soundId, /*is3D=*/true, /*isLoop=*/false,
                mix.volumeAttenuation, mix.pan, channel, /*culled=*/true});
        }
        return false;
    }
    return playSoundIdImpl(soundId, nowMs, mix.volumeAttenuation, mix.pan, cooldownMs, channel, true);
}

bool SoundCatalogPlayer::playSpeciesAt(std::uint32_t speciesId,
                                       SpeciesSoundAction action,
                                       const SpatialEmitter2D& emitter,
                                       std::uint64_t nowMs,
                                       bool enemyWizard,
                                       std::uint64_t cooldownMs) {
    const auto id = catalog_.speciesSoundId(speciesId, action, enemyWizard);
    if (!id)
        return false;
    return playSoundIdAt(*id, emitter, nowMs, AudioChannel::creatures, cooldownMs);
}

bool SoundCatalogPlayer::playSpellAt(std::uint32_t spellId,
                                     SpellSoundPhase phase,
                                     const SpatialEmitter2D& emitter,
                                     std::uint64_t nowMs,
                                     std::uint64_t cooldownMs) {
    const auto id = catalog_.spellSoundId(spellId, phase);
    if (!id)
        return false;
    return playSoundIdAt(*id, emitter, nowMs, AudioChannel::spells, cooldownMs);
}

bool SoundCatalogPlayer::playPe32SoundId(std::int32_t soundId,
                                         std::uint64_t nowMs,
                                         std::int32_t volumeAttenuation,
                                         std::int32_t pan,
                                         std::uint64_t cooldownMs,
                                         AudioChannel channel) {
    return playSoundIdImpl(soundId, nowMs, volumeAttenuation, pan, cooldownMs, channel,
                           /*is3D=*/false, /*pe32Fallback=*/true);
}

bool SoundCatalogPlayer::playPe32SoundIdAt(std::int32_t soundId,
                                           const SpatialEmitter2D& emitter,
                                           std::uint64_t nowMs,
                                           AudioChannel channel,
                                           std::uint64_t cooldownMs) {
    const auto mix = computePe32SpatialMix(catalog_.tuning(), listener_, emitter);
    if (!mix.audible) {
        ++culledDistanceCount_;
        if (playTraceCallback_) {
            playTraceCallback_(PlayTraceRecord{
                soundId, soundId, /*is3D=*/true, /*isLoop=*/false,
                mix.volumeAttenuation, mix.pan, channel, /*culled=*/true});
        }
        return false;
    }
    return playSoundIdImpl(soundId, nowMs, mix.volumeAttenuation, mix.pan, cooldownMs, channel,
                           /*is3D=*/true, /*pe32Fallback=*/true);
}

bool SoundCatalogPlayer::playPe32SpellCast(std::uint32_t spellId,
                                           const std::optional<SpatialEmitter2D>& emitter,
                                           bool isGlobal,
                                           std::uint64_t nowMs,
                                           std::uint64_t cooldownMs) {
    const auto castId = pe32SpellCastSoundId(spellId);
    if (!castId)
        return false;
    if (isGlobal || !emitter.has_value()) {
        return playPe32SoundId(*castId, nowMs, 0, 0, cooldownMs, AudioChannel::spells);
    }
    return playPe32SoundIdAt(*castId, *emitter, nowMs, AudioChannel::spells, cooldownMs);
}

bool SoundCatalogPlayer::playSpecialOrder(std::uint32_t speciesId,
                                          std::int32_t creatureOwner,
                                          std::int32_t localPlayerOwner,
                                          std::uint64_t nowMs,
                                          std::int32_t volumeAttenuation,
                                          std::int32_t pan,
                                          std::uint64_t cooldownMs) {
    const auto id = catalog_.specialOrderSoundId(speciesId, creatureOwner, localPlayerOwner);
    if (!id)
        return false;
    return playSoundId(*id, nowMs, volumeAttenuation, pan, cooldownMs, AudioChannel::creatures);
}

bool SoundCatalogPlayer::playSpecialOrderAt(std::uint32_t speciesId,
                                            std::int32_t creatureOwner,
                                            std::int32_t localPlayerOwner,
                                            const SpatialEmitter2D& emitter,
                                            std::uint64_t nowMs,
                                            std::uint64_t cooldownMs) {
    const auto id = catalog_.specialOrderSoundId(speciesId, creatureOwner, localPlayerOwner);
    if (!id)
        return false;
    return playSoundIdAt(*id, emitter, nowMs, AudioChannel::creatures, cooldownMs);
}

SoundCatalogPlayer::LoopHandle SoundCatalogPlayer::startLoopSoundId(
    std::int32_t soundId,
    std::optional<SpatialEmitter2D> emitter,
    AudioChannel channel,
    std::int32_t volumeAttenuation,
    std::int32_t pan) {
    const auto concreteId = catalog_.resolveSoundId(soundId, selectionCounter_++);
    if (!concreteId)
        return 0;
    const auto templateBuf = ensureBufferLoaded(*concreteId);
    if (!templateBuf)
        return 0;

    ActiveLoop loop;
    loop.handle = nextLoopHandle_++;
    loop.concreteSoundId = *concreteId;
    loop.templateBuffer = *templateBuf;
    loop.channel = channel;
    loop.baseVolume = std::clamp(volumeAttenuation, -10000, 0);
    loop.pan = std::clamp(pan, -10000, 10000);
    loop.emitter = emitter;

    activeLoops_.push_back(loop);
    applyLoopState(activeLoops_.back());
    lastSoundId_ = *concreteId;
    ++playedCount_;
    if (playTraceCallback_) {
        const auto& active = activeLoops_.back();
        const auto vinfo = active.voiceId != 0 ? device_.voice(active.voiceId) : std::nullopt;
        playTraceCallback_(PlayTraceRecord{
            soundId,
            *concreteId,
            emitter.has_value(),
            true,
            vinfo ? vinfo->volume : effectiveChannelVolume(channel, active.baseVolume),
            vinfo ? vinfo->pan : active.pan,
            channel});
    }
    return loop.handle;
}

SoundCatalogPlayer::LoopHandle SoundCatalogPlayer::startSpellLoop(
    std::uint32_t spellId,
    std::optional<SpatialEmitter2D> emitter) {
    const auto id = catalog_.spellSoundId(spellId, SpellSoundPhase::loop);
    if (!id)
        return 0;
    return startLoopSoundId(*id, emitter, AudioChannel::spells,
                            emitter ? emitter->baseAttenuation : -400, 0);
}

bool SoundCatalogPlayer::updateLoop(LoopHandle handle, const SpatialEmitter2D& emitter) {
    for (auto& loop : activeLoops_) {
        if (loop.handle == handle) {
            const bool hadVoice = (loop.voiceId != 0);
            loop.emitter = emitter;
            applyLoopState(loop);
            if (hadVoice && loop.voiceId == 0)
                wakeSuspendedLoops();
            return true;
        }
    }
    return false;
}

bool SoundCatalogPlayer::setLoopVolume(LoopHandle handle,
                                       std::int32_t volumeAttenuation,
                                       std::int32_t pan) {
    for (auto& loop : activeLoops_) {
        if (loop.handle == handle) {
            const bool hadVoice = (loop.voiceId != 0);
            loop.baseVolume = std::clamp(volumeAttenuation, -10000, 0);
            loop.pan = std::clamp(pan, -10000, 10000);
            if (loop.emitter.has_value())
                loop.emitter->baseAttenuation = loop.baseVolume;
            applyLoopState(loop);
            if (hadVoice && loop.voiceId == 0)
                wakeSuspendedLoops();
            return true;
        }
    }
    return false;
}

bool SoundCatalogPlayer::stopLoop(LoopHandle handle) {
    for (auto it = activeLoops_.begin(); it != activeLoops_.end(); ++it) {
        if (it->handle == handle) {
            const bool freedVoice = (it->voiceId != 0);
            if (it->voiceId != 0) {
                device_.stop(it->voiceId);
                device_.release(it->voiceId);
                it->voiceId = 0;
            }
            activeLoops_.erase(it);
            if (freedVoice)
                wakeSuspendedLoops();
            return true;
        }
    }
    return false;
}

bool SoundCatalogPlayer::isLoopActive(LoopHandle handle) const {
    for (const auto& loop : activeLoops_) {
        if (loop.handle == handle)
            return true;
    }
    return false;
}

std::optional<VoiceInfo> SoundCatalogPlayer::loopVoiceInfo(LoopHandle handle) const {
    for (const auto& loop : activeLoops_) {
        if (loop.handle == handle) {
            if (loop.voiceId == 0)
                return std::nullopt;
            return device_.voice(loop.voiceId);
        }
    }
    return std::nullopt;
}

} // namespace mnm::audio
