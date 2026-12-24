#include "sp1_balance.hpp"
#include "wizard.hpp"
#include <string_view>

namespace mnm::assets {
namespace {

void setIfSectionPresent(Config& cfg, std::string_view section, std::string_view key,
                         std::string_view value) {
    auto secIt = cfg.sections.find(std::string(section));
    if (secIt == cfg.sections.end())
        return;
    secIt->second[std::string(key)] = std::string(value);
}

struct ConfigPatch {
    const char* section;
    const char* key;
    const char* value;
};

} // namespace

void applySp1CreatureBalance(Config& creatureCfg) {
    static constexpr ConfigPatch kCreaturePatches[] = {
        // CREATURE_3 (Elf): Health 70->75, Lord/King XP thresholds
        {"creature_3", "health", "75"},
        {"creature_3", "lordexperiencelevel", "176.5"},
        {"creature_3", "kingexperiencelevel", "441.25"},
        // CREATURE_12 (Vampire): Health 130->120, Lord/King XP thresholds
        {"creature_12", "health", "120"},
        {"creature_12", "lordexperiencelevel", "400"},
        {"creature_12", "kingexperiencelevel", "1000"},
        // CREATURE_22 (Eye): Health 125->170
        {"creature_22", "health", "170"},
    };
    for (const auto& patch : kCreaturePatches)
        setIfSectionPresent(creatureCfg, patch.section, patch.key, patch.value);
}

void applySp1SpellBalance(Config& spellsCfg) {
    static constexpr ConfigPatch kSpellPatches[] = {
        {"spell_0", "manacost", "39"},
        {"spell_1", "manacost", "6"},     // Brownie
        {"spell_2", "manacost", "40"},    // Centaur
        {"spell_4", "manacost", "112"},   // Griffin
        {"spell_5", "manacost", "55"},    // Hero
        {"spell_6", "manacost", "24"},    // Phoenix
        {"spell_8", "manacost", "30"},    // Hell hound
        {"spell_9", "manacost", "75"},    // Manticore
        {"spell_10", "manacost", "13"},   // Redcap
        {"spell_12", "manacost", "89"},   // Vampire
        {"spell_13", "manacost", "34"},   // Wraith
        {"spell_14", "manacost", "16"},   // Zombie
        {"spell_15", "manacost", "10"},   // Bat
        {"spell_15", "ai_adjustment", "0.9"},
        {"spell_17", "manacost", "50"},   // Crocodile
        {"spell_18", "manacost", "186"},  // Dragon
        {"spell_19", "manacost", "14"},   // Faun
        {"spell_20", "manacost", "197"},  // Champion of Law
        {"spell_23", "manacost", "194"},  // Champion of Chaos
        {"spell_34", "duration", "220"},  // Meteor Shower
        {"spell_35", "duration", "2000"}, // Tangle Vine
        {"spell_38", "manacost", "27"},   // Bury
        {"spell_43", "manacost", "10"},   // Disenchant
        {"spell_50", "duration", "150"},  // Lure
        {"spell_55", "manacost", "45"},   // Teleport
        {"spell_62", "manacost", "55"},   // Super Fireball
        {"spell_65", "manacost", "25"},   // Pestilence
        {"spell_65", "ai_adjustment", "1.2"},
        {"spell_69", "manacost", "45"},   // Totem of Life
        {"spell_69", "damage", "10"},
        {"spell_69", "ai_adjustment", "1.2"},
        {"spell_70", "manacost", "65"},   // Guardian
        {"spell_70", "damage", "20"},
        {"spell_70", "ai_adjustment", "1.2"},
        {"spell_71", "manacost", "7"},    // Fireball
        {"spell_72", "manacost", "35"},   // Lightning
        {"spell_74", "duration", "1000"}, // Iron Skin
        {"spell_75", "manacost", "40"},   // Tornado
        {"spell_77", "duration", "800"},  // Magic Mist
        {"spell_78", "manacost", "30"},   // Scythian Bow
        {"spell_80", "manacost", "15"},   // Levitate
        {"spell_82", "manacost", "20"},   // Haste
        {"spell_82", "duration", "550"},
        {"spell_83", "manacost", "30"},   // Excalibur
        {"spell_84", "manacost", "25"},   // Ornithopter
        {"spell_85", "manacost", "50"},   // Invisibility
        {"spell_85", "duration", "500"},
        {"spell_91", "manacost", "50"},   // Totem of Fear
        {"spell_91", "spellstrength", "10"},
        {"spell_91", "duration", "7"},
        {"spell_91", "ai_adjustment", "1.2"},
        {"spell_92", "manacost", "40"},   // Lorelei
        {"spell_92", "spellstrength", "10"},
        {"spell_92", "duration", "7"},
        {"spell_99", "range", "12"},      // Fire Attack
        {"spell_101", "range", "12"},
        {"spell_102", "range", "12"},
    };
    for (const auto& patch : kSpellPatches)
        setIfSectionPresent(spellsCfg, patch.section, patch.key, patch.value);
}

void applySp1WizardBalance(WizardDefinition& wizard) {
    auto& st = wizard.stats;
    if (st.name == "Dionysus" && st.maxHealth == 650 && st.maxMana == 140 &&
        st.controlLimit == 12) {
        // Greek31.wzd (The Elysian Fields)
        st.maxMana = 120;
        st.controlLimit = 8;
        setIfSectionPresent(wizard.config, "general", "maxmana", "120");
        setIfSectionPresent(wizard.config, "general", "controllimit", "8");
    } else if (st.name == "Ariadne" && st.maxHealth == 650 && st.maxMana == 250 &&
               st.controlLimit == 5) {
        // Greek32.wzd (The Elysian Fields)
        st.maxMana = 200;
        setIfSectionPresent(wizard.config, "general", "maxmana", "200");
    } else if (st.name == "Philoctetes" && st.maxHealth == 750 && st.maxMana == 120 &&
               st.controlLimit == 15) {
        // Greek51.wzd (Parnassus)
        st.maxMana = 100;
        st.controlLimit = 12;
        setIfSectionPresent(wizard.config, "general", "maxmana", "100");
        setIfSectionPresent(wizard.config, "general", "controllimit", "12");
    } else if (st.name == "Mobus" && st.maxHealth == 750 && st.maxMana == 120 &&
               st.controlLimit == 14) {
        // Greek52.wzd (Parnassus)
        st.maxMana = 100;
        st.controlLimit = 12;
        setIfSectionPresent(wizard.config, "general", "maxmana", "100");
        setIfSectionPresent(wizard.config, "general", "controllimit", "12");
    }
}

} // namespace mnm::assets
