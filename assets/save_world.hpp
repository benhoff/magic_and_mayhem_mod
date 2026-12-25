#pragma once
#include "persistence.hpp"
#include <functional>
namespace mnm::assets {
// Byte ranges into owned raw input, never legacy host pointers. Groups may overlap
// their children; record extents are explicit and field semantics remain raw.
struct WorldBlock {
    std::string name;
    std::size_t offset=0,size=0;
    std::optional<std::uint32_t> parent;
};
// Semantic PE32 battle state-slot (army/player) extracted from eight-state-slots (0x00465870).
struct SavedWorldStateSlot {
    std::uint32_t slot=0; // 0..7 army slot index
    bool isHuman=false; // +0x00 (struct +0x04) nonzero for human player army
    std::string name; // +0x4c (struct +0x50, 32+ bytes, e.g. "Cornelius", "Camulos", "Wandering")
    std::int32_t wizardIndex=-1; // +0x14c (struct +0x150) index into SavedGame::wizards
    bool hasDiplomacy=false; // true when decoded from 0x150 eight-state-slots record
    std::array<std::uint8_t,8> friendly{}; // +0x14 (struct +0x18) per-army F/E relation bytes
    std::array<std::uint8_t,8> canView{}; // +0x1c (struct +0x20) per-army shared-vision bytes
    std::array<std::uint8_t,8> allianceLocked{}; // +0x24 (struct +0x28) per-army alliance-lock bytes
};
// Semantic PE32 animation reference serialized by Anim::Save (0x00465180):
//   animId == 0xffffffff -> 4-byte null marker
//   otherwise            -> 16-byte block (animId, field20, field24, frameIndex)
struct SavedWorldAnimRef {
    std::uint32_t animId=0xffffffffu;
    std::uint32_t field20=0u;
    std::uint32_t field24=0u;
    std::uint32_t frameIndex=0u;
    bool present() const { return animId != 0xffffffffu; }
    bool operator==(const SavedWorldAnimRef& o) const {
        return animId == o.animId && field20 == o.field20 &&
               field24 == o.field24 && frameIndex == o.frameIndex;
    }
};
// Semantic PE32 creature command serialized by Command::Save (0x0052c9d0, 36 bytes = 9 DWORDs):
//   base 0x0052c620 (type, x, y, z, targetCreatureId or -1) + tail (arg14, arg18, arg1c, effectIndex or -1).
struct SavedWorldCreatureCommand {
    std::int32_t type=0;
    std::int32_t x=0;
    std::int32_t y=0;
    std::int32_t z=0;
    std::int32_t targetCreatureId=-1;
    std::int32_t arg14=0;
    std::int32_t arg18=0;
    std::int32_t arg1c=0;
    std::int32_t effectIndex=-1;
    bool operator==(const SavedWorldCreatureCommand& o) const {
        return type == o.type && x == o.x && y == o.y && z == o.z &&
               targetCreatureId == o.targetCreatureId && arg14 == o.arg14 &&
               arg18 == o.arg18 && arg1c == o.arg1c && effectIndex == o.effectIndex;
    }
};
// Semantic PE32 carried inventory slot from Creature::Save (0x00525788, 42 * 24 bytes at +0x17c).
struct SavedWorldInventoryItem {
    std::uint32_t slotIndex=0u; // 0..41
    std::uint32_t objectType=0u; // +0x00 item kind (0..122: food, 19=ManaSprite, 51/16=Keys, 97..117=Ingredients, 118..122=Relics)
    std::uint32_t magnitude=0u; // +0x04 restore/value magnitude
    std::uint32_t field08=0u; // +0x08 aux word
    std::uint32_t field0c=0u; // +0x0c aux word
    std::uint32_t charges=0u; // +0x10 uses remaining / count
    std::uint32_t available=0u; // +0x14 nonzero when slot is active
    bool operator==(const SavedWorldInventoryItem& o) const {
        return slotIndex == o.slotIndex && objectType == o.objectType &&
               magnitude == o.magnitude && field08 == o.field08 &&
               field0c == o.field0c && charges == o.charges &&
               available == o.available;
    }
};
// Semantic PE32 battle creature extracted from creatures (0x00524df0 / 0x00527310).
struct SavedWorldCreature {
    std::uint32_t creatureId=0; // esi+0x00 pool ID (matches ScriptState::characters.creatureId)
    bool active=true; // esi+0x04 active flag (0 = 8-byte inactive record)
    std::uint32_t speciesId=0; // 0/24/25/26 = wizard, 1..23 = creature species
    std::string animationFile; // populated for wizard species (0/24/25/26)
    std::int32_t tileX=0,tileY=0,tileZ=0; // esi+0x08..0x10 tile coordinates
    std::int32_t worldX=0,worldY=0,worldZ=0; // esi+0x14..0x1c fine world coordinates
    std::int32_t facing=0; // esi+0xe0 orientation/angle
    std::int32_t health=0; // esi+0xe4 current HP (0 = dead/corpse)
    std::array<std::uint32_t,3> corpseState{}; // health==0 12-byte block (+0xf0, +0xf4, +0x690)
    std::int32_t maxHealth=0; // s56[0] wizard max HP (0 for non-wizards; species default applies)
    std::int32_t manaFp8=0; // esi+0xe8 current mana in 24.8 fixed-point
    std::int32_t maxMana=0; // esi+0xec integer max mana
    std::int32_t owner=0; // esi+0x174 (s28[5]) army slot index 0..7
    bool aiControlled=false; // s28[0] != 0
    std::int32_t summonerId=-1; // pre[16] when pre[15] != 0, else -1
    std::uint32_t mitigation90=0u; // esi+0x90 (preOff+116): Iron Skin timer
    std::uint32_t status744=0u; // esi+0x744 (b469+381): on-fire burn timer
    std::uint32_t status748=0u; // esi+0x748 (b469+385): burn damage per tick
    std::uint32_t status74c=0u; // esi+0x74c (b469+389): burn owner slot
    std::uint32_t status778=0u; // esi+0x778 (b469+433): Haste timer
    std::uint32_t status77c=0u; // esi+0x77c (b469+437): Sloth timer
    std::uint32_t status780=0u; // esi+0x780 (b469+441): Lure/Gold-outline timer
    std::uint32_t status78c=0u; // esi+0x78c (b469+453): Lucifer's Farewell timer
    std::uint32_t status790=0u; // esi+0x790 (b469+457): Lucifer's Farewell next-pulse tick
    SavedWorldAnimRef primaryAnim{};
    SavedWorldAnimRef secondaryAnim{};
    std::vector<SavedWorldInventoryItem> inventory; // active entries from 42*24 inventory array (+0x17c)
    std::uint32_t modeKind=0u; // esi+0x7cd (when != 0 && != 2, modeEffectRef + modeAnim follow)
    std::uint32_t modeEffectRef=0xffffffffu; // EffectManager::GetIndex([esi+0x7f1])
    SavedWorldAnimRef modeAnim{}; // esi+0x7d5
    std::vector<SavedWorldCreatureCommand> commands; // esi+0x8f9 / 0x902 (36 B each)
    std::int32_t activeCommandIndex=0; // cursor index into commands when !commands.empty()
    std::optional<std::array<std::uint32_t,51>> tailExtension; // esi+0xd03 != 0: 50 DWORDs (+0xd07) + 1 (+0xdcf) = 204 B
};
// Compact per-cell map snapshot extracted from Map::Save (0x00501a60, stride 12).
struct SavedWorldMapCell {
    std::uint16_t tileKind=0; // +0x00 tile ID (0 = air/opened door)
    std::uint16_t flags=0;    // +0x0a cell flags (0x4000=solid, 0x0080=unlocked door, 0x0100=locked door)
};
// Semantic PE32 active effect extracted from EffectManager::Save (0x0049d990 / 0x0049aa90).
// Portal effects carry effectType == 62 (0x3e, standard exit portal) or 65 (0x41, character-capture portal).
struct SavedWorldEffect {
    std::uint32_t effectId=0;       // +0x00 pool slot ID
    std::uint32_t effectType=0;     // +0x28 PE32 EffectType (0..88)
    std::int32_t tileX=0,tileY=0,tileZ=0;    // +0x08..+0x10
    std::int32_t worldX=0,worldY=0,worldZ=0; // +0x14..+0x1c
    std::int32_t fineX=0,fineY=0,fineZ=0;    // +0x2c..+0x34
    std::int32_t spellId=-1;        // +0x4c
};
// Semantic PE32 active world object extracted from ObjectManager::Save (0x00544ee0 / 0x00544350).
struct SavedWorldObject {
    std::uint32_t objectId=0;       // +0x00 pool slot ID
    std::uint32_t objectType=0;     // +0x2a (0..122: food, 19=ManaSprite, 50=Chest, 51/52=Keys, 53..56=Scrolls, 61=PoP, 97..117=Ingredients, 118..122=Relics)
    std::int32_t tileX=0,tileY=0,tileZ=0;    // +0x08..+0x10
    std::int32_t worldX=0,worldY=0,worldZ=0; // +0x14..+0x1c
    std::uint32_t facing=0;         // +0x20
    std::int32_t linkedEffect=-1;   // +0x66
    std::int32_t dataA=0;           // +0x6a (chest payload / scroll index / pedestal artefact / magnitude)
    std::int32_t dataB=0;           // +0x6e (chest lock key: -1=unlocked, else key objectId)
    std::int32_t dataC=0;           // +0x72
    std::int32_t charges=0;         // +0x76
    std::int32_t dataE=0;           // +0x7a
};
// Semantic PE32 per-region EVT event state extracted from EventManager::Save (0x0056cbe0, stride 0x47c).
struct SavedWorldEvent {
    std::uint32_t eventId=0;        // 1-based [EVENT_N] (index + 1)
    bool valid=false;               // +0x000
    std::uint32_t eventType=0;      // +0x004
    std::uint32_t state=0;          // +0x008 (0=idle, 1=active prePause or postPause, 2=completed)
    std::int32_t remainingActions=0;// +0x00c (-1=repeating, 0=exhausted, >0=remaining)
    std::int32_t prePause=0;        // +0x010 live prePauseRemaining (+0x014 is config prePause)
    std::int32_t postPause=0;       // +0x018 live postPauseRemaining (+0x01c is config postPause)
};
struct SavedWorld {
    Bytes raw;
    std::string mapPath;
    std::array<std::uint32_t,4> globals{};
    std::uint32_t counter=0;
    std::uint32_t mapWidth=0,mapHeight=0,mapDepth=0;
    std::vector<SavedWorldMapCell> mapCells;
    std::vector<WorldBlock> blocks;
    std::vector<SavedWorldStateSlot> stateSlots;
    std::vector<SavedWorldCreature> creatures;
    std::vector<SavedWorldEffect> effects;
    std::vector<SavedWorldObject> worldObjects;
    std::vector<SavedWorldEvent> events;
};
struct WorldLimits {
    std::uint64_t inputBytes=64*1024*1024,decodedBytes=96*1024*1024;
    std::uint32_t records=524288,blocks=200000;
};
PersistenceResult<SavedWorld> decodeWorldState(const Bytes&,const WorldLimits& = {});
PersistenceResult<SavedWorld> loadWorldState(AssetFile&,const WorldLimits& = {});
// Explicit structural decoding, independent of the permissive envelope reader.
PersistenceResult<SavedWorld> decodeSavedWorld(const SavedGame&,const WorldLimits& = {});

// Exact Chaos.exe Creature::Load (0x00527310) G01 pre-load selection cleanup (0x00527321):
// When primarySelected (+0x68) != 0, deselect creature, decrement selectedCount (0x6e984c),
// and invoke HUD refresh; when == 0, proceed to secondary selection (+0x70) check.
struct Pe32CreatureLoadSlotState {
    bool primarySelected = false;   // creature+0x68
    bool secondarySelected = false; // creature+0x70
    std::uint32_t selectedCount = 0u; // 0x006e984c
    bool hudRefreshed = false;
};
bool pe32PrepareCreatureLoadSelection(
    Pe32CreatureLoadSlotState& slot,
    const std::function<void()>& onHudRefresh = {});

// Exact Chaos.exe Creature::Load (0x00527310) G04 species ANI bank loaded guard (0x00527898):
// Tests cached bit for speciesId; if already cached binds directly, otherwise invokes
// loadAniBank(speciesId) and returns false (-1 error) if loading fails.
bool pe32EnsureCreatureSpeciesAniLoaded(
    std::uint32_t speciesId,
    std::uint32_t& loadedAniMask,
    const std::function<bool(std::uint32_t)>& loadAniBank);

// Exact Chaos.exe Creature::Save (0x00524df0) G01 checked binary serializer (0x00524e16):
// Writes entry ID (+0x00), active (+0x04), and full PE32 creature record layout compatible
// with Reader::creature; aborts immediately returning false (-1) on any short/failed write.
bool encodeSavedWorldCreature(
    const SavedWorldCreature& creature,
    const std::function<bool(const void*, std::size_t)>& writeChecked,
    bool active = true);
PersistenceResult<SavedWorldCreature> decodeSavedWorldCreature(
    const Bytes& bytes, const WorldLimits& limits = {});

// Semantic original No-CD campaign save reader (version-20 envelope blocks).
// Decodes statically verified wizard, spellbox controller, realm, and difficulty
// fields into owned values with strict bounds and consistency checks. Active PE32
// world streams are not restored into live simulation state.
struct SavedWizardProfile {
    std::uint32_t slot=0;
    bool active=false;
    std::uint32_t kind=0;
    bool secondary=false;
    std::string name;
    std::string animationFile;
    std::int32_t maxMana=0;
    std::int32_t maxHealth=0;
    std::int32_t controlLimit=0;
    std::int32_t magicResistance=0;
    std::int32_t intelligence=0;
    std::int32_t combatModifier=0;
    std::int32_t difficultyModifier=0;
    std::uint32_t experience=0;
    std::array<std::int32_t,9> aiWeights{};
    std::array<std::uint32_t,3> talismanCounts{}; // Law, Neutral, Chaos (0..7).
    std::uint32_t realmRank=0;
    std::uint32_t realmStep=0;
    std::vector<std::uint32_t> ingredients; // Unique spell ingredient IDs (0..20).
    std::vector<std::uint32_t> otherInventory; // Non-ingredient inventory IDs (>=21).
    std::vector<std::array<std::uint32_t,5>> startObjects; // Up to 42 entries.
    std::vector<std::uint32_t> unlockedSpells; // Unique spell IDs (0..103).
    bool hasGrimoire=false;
    std::vector<std::uint8_t> grimoireKnowledge; // 1240 bytes (10*124, values 0..4) when present.
};
struct SavedTalismanAssignment {
    std::uint32_t alignment=0; // 0=Law, 1=Neutral, 2=Chaos.
    std::uint32_t slot=0; // 0..6, strictly < talismanCounts[alignment].
    std::uint32_t ingredientId=0; // 0..20.
};
struct SavedSpellboxController {
    bool populated=false;
    std::array<std::uint32_t,3> talismanCounts{};
    std::vector<SavedTalismanAssignment> assignments;
    std::vector<std::uint32_t> shelfIngredients;
};
struct SavedRealmWizard {
    std::uint32_t slot=0;
    std::string realmName;
    std::int32_t icon=0;
    std::int32_t eligible=0;
    std::int32_t location=0;
    std::int32_t requestedLocation=0;
    std::int32_t flag=0;
};
// Decoded Campaign ScriptState block (0x006f37f8, 0x3268 = 12,904 bytes):
//   - 200 * 0x40 campaign character roster slots (status 1..5, live creatureId)
//   - 60 boolean campaign EVT flags (0..59)
//   - 44 boolean region-completion flags (0..43; Celtic +0, Greek +8, Medieval +20)
struct SavedScriptCharacter {
    std::uint32_t slot=0;
    std::string name;
    std::int32_t campaignStatus=0; // 1=ALIVE_IN_BATTLE..5=DEAD_IN_CAMPAIGN
    std::int32_t creatureId=-1;
};
struct SavedScriptState {
    bool populated=false;
    std::vector<SavedScriptCharacter> characters;
    std::vector<std::uint32_t> activeFlags; // 0..59
    std::vector<std::uint32_t> completedRegionFlags; // 0..43
};
// Exact 0x0056d160 MarkRegionComplete realm offset into regions44:
//   "greek" -> +8, "medieval" -> +20, otherwise ("Celtic") -> +0.
std::uint32_t pe32RealmRegionFlagOffset(std::string_view realmName);
struct SavedCampaignProgress {
    std::string realmName;
    std::string nextRealmPath;
    std::string realmConfigPath;
    std::string realmShortName;
    std::uint32_t difficulty=0; // 0..3 from saved globals[5] (0x689924).
    std::uint32_t gameMode=0; // saved globals[4] (0x689920): 5=single-player campaign.
    std::array<std::uint32_t,6> globals{}; // 0x00689910..0x00689924.
    std::uint32_t playerWizardIndex=0;
    std::uint32_t wizardCount=0;
    std::int32_t lastRegion=-1;
    std::uint32_t regionCount=0; // 1..20 playable regions in this realm.
    std::vector<SavedRealmWizard> realmWizards;
    std::vector<std::int32_t> regionOwners; // 1-based regions 1..regionCount; -1 or 0..wizardCount-1.
    SavedWizardProfile playerWizard;
    std::vector<SavedWizardProfile> activeWizards;
    SavedSpellboxController spellbox;
    SavedScriptState scriptState;
    bool hasActiveBattle=false;
    std::optional<std::string> activeBattleMapPath;
    std::optional<std::uint32_t> activeBattleRegionId; // worldGlobals[0] (0x00656620).
    std::optional<std::uint32_t> activeBattlePrngSeed; // worldGlobals[1] (0x00656624).
    std::array<std::uint32_t,2> counters{};
    std::uint32_t ratingMax=0; // counters[0] (0x006e2034): g_campaignMaxPossibleXP_x4.
    std::uint32_t ratingEarned=0; // counters[1] (0x006e2038): g_campaignWeightedEarnedXP.
    std::uint32_t accountingValue=0;
};
struct SavedCampaignOptions {
    bool requireKnownRealm=true;
    std::optional<std::uint32_t> regionCountOverride;
    bool requireSpellboxConsistency=true;
    std::optional<std::array<std::array<std::uint32_t,3>,21>> ingredientRecipes;
};
PersistenceResult<SavedCampaignProgress> decodeSavedCampaign(const SavedGame&,const SavedCampaignOptions& = {});
PersistenceResult<SavedCampaignProgress> loadSavedCampaign(AssetFile&,bool packed=true,
    const PersistenceLimits& = {},const SavedCampaignOptions& = {});
}
