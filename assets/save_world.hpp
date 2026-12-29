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
    std::int32_t commanderId=-1; // +0x08 (struct +0x0c) commander PE32 creature slot or -1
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
    std::array<std::int32_t,8> visible{}; // esi+0x24..0x43 (preOff+28): per-owner visibility timers
    bool hasVisible=false;
    std::int32_t facing=0; // esi+0xe0 orientation/angle
    std::int32_t health=0; // esi+0xe4 current HP (0 = dead/corpse)
    std::array<std::uint32_t,3> corpseState{}; // health==0 12-byte block (+0xf0, +0xf4, +0x690)
    std::int32_t maxHealth=0; // s56[0] wizard max HP (0 for non-wizards; species default applies)
    std::int32_t manaFp8=0; // esi+0xe8 current mana in 24.8 fixed-point
    std::int32_t maxMana=0; // esi+0xec integer max mana
    std::int32_t owner=0; // esi+0x174 (s28[5]) army slot index 0..7
    std::int32_t summonerId=-1; // pre[16] when pre[15] != 0, else -1
    std::uint32_t block7c=0u; // esi+0x7c (preOff+96): Illusion flag
    std::uint32_t powerDeadline80=0u; // esi+0x80 (preOff+100): MR recovery countdown
    std::uint32_t magicResist84=0u; // esi+0x84 (preOff+104): current magic resistance
    std::int32_t intelligence=0; // esi+0x88 (preOff+108): intelligence
    std::uint32_t invisibility8c=0u; // esi+0x8c (preOff+112): Invisibility timer
    std::uint32_t mitigation90=0u; // esi+0x90 (preOff+116): Iron Skin timer
    std::uint32_t bloodLust94=0u; // esi+0x94 (preOff+120): Blood Lust timer
    std::int32_t lifespan98=0; // esi+0x98 (preOff+124): random98 (nonzero draws 1 main PRNG/tick at 0x00509ec4)
    std::int32_t suspension9c=0; // esi+0x9c (preOff+128): stun absorptionTimer (action 14)
    std::uint32_t modeA0=0u; // esi+0xa0 (preOff+132): Petrified(1)/Paralysed(2) mode
    std::uint32_t fallStartZA4=0u; // esi+0xa4 (preOff+136): fall start Z height (landingKind)
    std::uint32_t isUndeadF8=0u; // esi+0xf8 (s48Off+0): IsUndead / raised flag (ai.physical)
    std::uint32_t onPoPFc=0u; // esi+0xfc (s48Off+4): standing on Place of Power
    std::uint32_t popNextTick100=0u; // esi+0x100 (s48Off+8): Place of Power mana pulse deadline tick
    std::uint32_t flag104=0u; // esi+0x104 (s48Off+12): flight/movement capability flag
    std::uint32_t flying108=0u; // esi+0x108 (s48Off+16): airborne flying flag
    std::uint32_t mode10c=0u; // esi+0x10c (s48Off+20): locomotion mode
    std::uint32_t earthbind110=0u; // esi+0x110 (s48Off+24): Earthbind timer
    std::uint32_t pestilence114=0u; // esi+0x114 (s48Off+28): Pestilence flag
    std::uint32_t upkeepDeadline118=0u; // esi+0x118 (s48Off+32): upkeep/spawn tick
    std::uint32_t rank124=0u; // esi+0x124 (s48Off+40): veteran rank (0=normal, 1=LORD, 2=KING)
    std::uint32_t rangedDeadline160=0u; // esi+0x160 (s28Off+0): ranged cooldown deadline tick
    std::uint32_t rangedLatch164=0u; // esi+0x164 (s28Off+4): readiness / ranged-cast lock flag
    std::uint32_t previousMove16c=0u; // esi+0x16c (s28Off+12): previous move flag
    std::uint32_t previousMoveVariant170=0u; // esi+0x170 (s28Off+16): previous move variant
    std::uint32_t behavior=0u; // esi+0x5ec (b469+128): live PE32 behavior ID
    std::uint32_t prevBehavior=0u; // esi+0x5f0 (b469+132): previous behavior ID
    std::uint32_t action=0u; // esi+0x5fc (b469+136): live PE32 action ID
    std::uint32_t direction608=0u; // esi+0x608 (b469+140): 8-way facing direction (0..7)
    std::uint32_t animFacing60c=0u; // esi+0x60c (b469+144): screen-rotated facing (0..7)
    std::uint32_t motion618=0u; // esi+0x618 (b469+156): active mid-segment motion flag (ai.motion)
    std::int32_t targetCreatureId=-1; // esi+0x64c (b469+208): target PE32 creature slot or -1
    std::int32_t chosenDestX650=0; // esi+0x650 (b469+212): last-seen target tile X
    std::int32_t chosenDestY654=0; // esi+0x654 (b469+216): last-seen target tile Y
    std::int32_t chosenDestZ658=0; // esi+0x658 (b469+220): last-seen target tile Z
    std::uint32_t timer660=0u; // esi+0x660 (b469+228): pain/melee cooldown timer
    std::uint32_t engaged664=0u; // esi+0x664 (b469+232): melee engagement flag
    std::uint32_t incoming668=0u; // esi+0x668 (b469+236): incoming melee attacker count
    std::uint32_t cooldown66c=0u; // esi+0x66c (b469+240): action 15 wait/retry cooldown
    std::uint32_t rangedLatch670=0u; // esi+0x670 (b469+244): Style-0 ranged alternation latch
    std::uint32_t targetMovingAttacker680=0u; // esi+0x680 (b469+252): provoker/target history PE32 slot+1 (ai.history)
    std::uint32_t substate684=0u; // esi+0x684 (b469+256): behavior 11 autonomous substate
    std::uint32_t routePhase688=0u; // esi+0x688 (b469+260): pending route phase
    std::int32_t range68c=0; // esi+0x68c (b469+264): autonomous home/pursuit range limit
    std::uint32_t routeMode698=0u; // esi+0x698 (b469+272): route/command mode
    std::uint32_t marker6a0=0u; // esi+0x6a0 (b469+280): ranged/route marker
    std::uint32_t targetMovingAttacker6a4=0u; // esi+0x6a4 (b469+284): moving attacker PE32 slot+1
    std::int32_t alternateTarget6a8=-1; // esi+0x6a8 (b469+288): alternate target PE32 creature ID or -1
    std::uint32_t routeRenewal6ac=0u; // esi+0x6ac (b469+292): disengage/renewal flag (0x0050fc2e)
    std::uint32_t recent6b0=0u; // esi+0x6b0 (b469+296): cached-attacker suppression timer
    std::int32_t displacementOwner6ec=-1; // esi+0x6ec (b469+304): displacing PE32 creatureId (0x0051bbfd)
    std::uint32_t displacementPause6f0=0u; // esi+0x6f0 (b469+308): post-displacement pause flag (0x0051bc03)
    std::uint32_t displacementActive6f4=0u; // esi+0x6f4 (b469+312): displacement rank/active (0x0051bbf0)
    std::int32_t displacementDestX6f8=0; // esi+0x6f8 (b469+316): displacement destination X (0x0051a71b)
    std::int32_t displacementDestY6fc=0; // esi+0x6fc (b469+320): displacement destination Y (0x0051a72c)
    std::int32_t displacementDestZ700=0; // esi+0x700 (b469+324): displacement destination Z (0x0051a739)
    std::uint32_t flag704=0u; // esi+0x704 (b469+328): Guard flag (excludes from Brain squads, 0x004165de)
    std::uint8_t block71c=0u; // esi+0x71c (b469+344)
    std::uint8_t block71d=0u; // esi+0x71d (b469+345)
    std::uint8_t block722=0u; // esi+0x722 (b469+350): reverse-walk flag
    std::uint8_t block723=0u; // esi+0x723 (b469+351)
    std::uint32_t specialRate73c=0u; // esi+0x73c (b469+376): forced push/drift motion speed
    std::uint32_t status744=0u; // esi+0x744 (b469+384): on-fire burn timer
    std::uint32_t status748=0u; // esi+0x748 (b469+388): burn damage per tick
    std::uint32_t status74c=0u; // esi+0x74c (b469+392): burn owner slot
    std::uint32_t marker750=0u; // esi+0x750 (b469+396): Bury/lifespan sink activation marker
    std::uint32_t status778=0u; // esi+0x778 (b469+436): Haste timer
    std::uint32_t status77c=0u; // esi+0x77c (b469+440): Sloth timer
    std::uint32_t status780=0u; // esi+0x780 (b469+444): Lure/Fear timer
    std::uint32_t status784=0u; // esi+0x784 (b469+448): Subverted flag
    std::uint32_t status78c=0u; // esi+0x78c (b469+456): Lucifer's Farewell timer
    std::uint32_t status790=0u; // esi+0x790 (b469+460): Lucifer's Farewell next-pulse tick
    std::uint32_t levitate798=0u; // esi+0x798 (b469+465): Levitate timer
    std::uint32_t flight809=0u; // esi+0x809 (s25Off+1): Ornithopter flight timer
    std::uint32_t recent80d=0u; // esi+0x80d (s25Off+5): recent attacker PE32 slot+1
    std::uint32_t flag815=0u; // esi+0x815 (s25Off+9): Guardian/spell-70 threat flag
    std::uint32_t status819=0u; // esi+0x819 (s25Off+13): form/levitate aux timer
    std::uint32_t status821=0u; // esi+0x821 (s25Off+21): Excalibur timer
    std::uint32_t status8c5=0u; // esi+0x8c5 (s56Off+4): Scythian Bow / Amulet timer
    std::uint32_t protection8c9=0u; // esi+0x8c9 (s56Off+8): Salamander's Skin flag
    std::int32_t stone8cd=-1; // esi+0x8cd (s56Off+12): Stone/Petrify counter (-1 = none)
    std::uint32_t status8d1=0u; // esi+0x8d1 (s56Off+16)
    std::uint32_t poison8d5=0u; // esi+0x8d5 (s56Off+20): Poison stacks/timer
    std::uint32_t poisonTick8d9=0u; // esi+0x8d9 (s56Off+24): Poison pulse counter
    std::uint32_t mrRecoveryDeadline8e1=0u; // esi+0x8e1 (s56Off+28): MR recovery deadline tick (0x00526800, written before +0x8dd)
    std::uint32_t poisonSource8dd=0u; // esi+0x8dd (s56Off+32): Poison owner slot (0x0052682c)
    std::uint32_t strategyGuard8e5=0u; // esi+0x8e5 (s56Off+36): active COMMAND strategy guard (0x00526858)
    std::uint32_t valueScale8ed=0u; // esi+0x8ed (s56Off+44): combat value scale / veteran rank (0x005268b0)
    std::int32_t dangerTotal922=0; // esi+0x922 (s737Off+29): published regional danger total (0x0041a060)
    std::int32_t deductionTotal926=0; // esi+0x926 (s737Off+33): published regional support/deduction total (0x0041d270)
    std::uint32_t dirty932=0u; // esi+0x932 (s737Off+45)
    std::uint32_t canCastOnAllies95a=0u; // esi+0x95a (s737Off+85): CanCastOnAllies flag
    bool hasRouteSnapshot=false;
    std::array<std::uint32_t,131> routeSnapshot{}; // esi+0x96b (s737Off+89, 524 bytes)
    std::uint32_t motionActiveB77=0u; // esi+0xb77 (s737Off+613): active motion step flag
    std::int32_t motionResidualX=0; // esi+0xb7b (s737Off+617)
    std::int32_t motionResidualY=0; // esi+0xb7f (s737Off+621)
    std::int32_t motionInitialResidualX=0; // esi+0xb83 (s737Off+625)
    std::int32_t motionInitialResidualY=0; // esi+0xb87 (s737Off+629)
    std::uint32_t routePresentB8b=0u; // esi+0xb8b (s737Off+633): active route marker
    std::int32_t sampleCursorB8f=-1; // esi+0xb8f (s737Off+637): (samplePtr - type_d8)/4 or -1
    std::int32_t initialSampleCursorB93=-1; // esi+0xb93 (s737Off+641): (initialSamplePtr - type_d8)/4 or -1
    std::int32_t homeX=0,homeY=0,homeZ=0; // esi+0xbc3..0xbcb (s737Off+689..697): AI home/reference tile
    bool hasHome=false;
    // Exact Chaos.exe Creature::Save (0x00527003, 36 bytes at esi+0xbcf..0xbf2 = s737Off+701..736):
    // roaming home, range, kind, inner annulus, interval, cooldown, and fear bias.
    std::int32_t roamHomeX=0,roamHomeY=0,roamHomeZ=0; // esi+0xbcf..0xbd7 (s737Off+701..709)
    std::int32_t roamRangeBdb=0; // esi+0xbdb (s737Off+713)
    std::int32_t roamKindBdf=0; // esi+0xbdf (s737Off+717)
    std::int32_t roamAnnulusBe3=0; // esi+0xbe3 (s737Off+721)
    std::int32_t roamIntervalBe7=0; // esi+0xbe7 (s737Off+725)
    std::int32_t roamCooldownBeb=0; // esi+0xbeb (s737Off+729)
    std::int32_t fearBiasBef=0; // esi+0xbef (s737Off+733)
    bool hasRoamState=false;
    // Exact Chaos.exe CColorEffect::Save (creature-word-lists, esi+0xbf3..0xcff):
    // active PrintFX stack (0..16), ColorLUT stack, step cursor, palette, and sink/lifespan word.
    std::uint32_t printFxStepIndex=0u;    // esi+0xbf3
    std::uint32_t printFxStepTick=0u;     // esi+0xbf7
    std::vector<std::uint32_t> printFxStack; // esi+0xbfb..0xc72 (<=30 active PrintFX IDs, top = back())
    std::vector<std::uint32_t> colorLutStack; // esi+0xc77..0xcee (<=30 active ColorLUT IDs)
    std::uint32_t colorLutPalette=0u;     // esi+0xcfb
    std::int32_t printFxWordCff=0;        // esi+0xcff (Bury/Illusion lifespan countdown, decremented by 5/tick at 0x0050a198)
    std::int32_t regionDestX=0,regionDestY=0,regionDestZ=0; // esi+0xdd3..0xddb (tail129Off+0..8): regional path destination
    std::int32_t suspensionDdf=0; // esi+0xddf (tail129Off+12): negative fire/suspension counter
    std::uint32_t blockDE3=0u; // esi+0xde3 (tail129Off+16)
    std::int32_t regionDe7=-1; // esi+0xde7 (tail129Off+20): navigation region index (-1 = none)
    std::uint32_t block963=0u; // esi+0x963 (tail129Off+124)
    std::uint8_t block962=0u; // esi+0x962 (tail129Off+128)
    SavedWorldAnimRef primaryAnim{};
    SavedWorldAnimRef secondaryAnim{};
    std::uint8_t animation7cc=0u; // esi+0x7cc: Levitate platform animation active flag (0x0050a3af)
    SavedWorldAnimRef levitateAnim79c{}; // esi+0x79c: Levitate platform animation when animation7cc != 0
    std::vector<SavedWorldInventoryItem> inventory; // active entries from 42*24 inventory array (+0x17c)
    std::uint32_t modeKind=0u; // esi+0x7cd (when != 0 && != 2, modeEffectRef + modeAnim follow)
    std::uint32_t modeExtraWord=0u; // 4-byte word immediately following modeKind (esi+0x7d1)
    std::uint32_t modeEffectRef=0xffffffffu; // EffectManager::GetIndex([esi+0x7f1])
    SavedWorldAnimRef modeAnim{}; // esi+0x7d5
    std::optional<SavedWorldAnimRef> b469Anim; // optional Anim::Save after b469 (u8 presence flag)
    std::array<std::optional<SavedWorldAnimRef>,3> extraAnims{}; // 3 optional Anim::Save after s25 (+0x855/+0x889/+0x8bd)
    // Complete PE32 Creature::Save (0x00524df0) round-trip fields:
    std::uint32_t field20=0u; // esi+0x20 (preOff+24)
    std::uint32_t field44=0u; // esi+0x44 (preOff+60)
    std::array<std::int32_t,8> linkedCreatureIds{-1,-1,-1,-1,-1,-1,-1,-1}; // esi+0x48..0x67 (preOff+64..95)
    std::uint32_t field88=0u; // esi+0x88 (preOff+108)
    std::uint32_t field11c=0u; // esi+0x11c (s48Off+36)
    std::uint32_t field128=0u; // esi+0x128 (s48Off+44)
    std::uint32_t field168=0u; // esi+0x168 (s28Off+8)
    std::uint32_t field178=0u; // esi+0x178 (s28Off+24)
    bool hasSpellList=false;
    std::uint32_t spellCount56c=0u; // esi+0x56c (b469+0): creature spell count (0..30)
    std::uint32_t selectedSpell570=0u; // esi+0x570 (b469+4): creature spellList[0] (ranged spell ID)
    std::int32_t currentSpellIdx5e8=-1; // esi+0x5e8 (b469+124): active creature spell index (-1 = none)
    std::uint32_t castSpell61c=0u; // esi+0x61c (b469+160): active cast spell ID
    bool hasHitbox=false;
    std::array<std::uint16_t,16> hitboxRows{}; // esi+0xb97..0xbb6 (s737+645..676): 16x16 quarter-tile hitbox mask
    std::int32_t hitboxHeight=0; // esi+0xbb7 (s737+677): hitbox height in tiles (0x004e1200)
    std::uint32_t hitboxExtra=0u; // esi+0xbbb (s737+681): trailing word of 40-byte hitbox struct
    std::uint32_t field8e9=0u; // esi+0x8e9 (s56Off+40)
    std::uint32_t field8f1=0u; // esi+0x8f1 (s56Off+48)
    std::uint32_t field8f5=0u; // esi+0x8f5 (s56Off+52)
    std::optional<std::array<std::uint8_t,42*24>> rawInventory;
    std::optional<std::array<std::uint8_t,469>> rawB469;
    std::optional<std::array<std::uint8_t,25>> rawS25;
    std::optional<std::array<std::uint8_t,737>> rawS737;
    std::optional<std::array<std::uint8_t,129>> rawTail129;
    std::vector<SavedWorldCreatureCommand> commands; // esi+0x8f9 / 0x902 (36 B each)
    std::int32_t activeCommandIndex=0; // cursor index into commands when !commands.empty()
    std::optional<std::array<std::uint32_t,51>> tailExtension; // esi+0xd03 != 0: 50 DWORDs (+0xd07) + 1 (+0xdcf) = 204 B
    std::vector<std::uint32_t> knownSpells; // esi+0x56c (b469+0 count, b469+4..+120 up to 30 spell IDs)
    // Exact Chaos.exe 0x004e1260 / Creature+0xb97..0xbbf (s737+645..+688) effect-collision footprint:
    std::uint32_t footprintWidth=1u;  // 1 (1x1 tapered 8x8 mask, diam=8) or 2 (2x2 12x12 mask, diam=64)
    std::uint32_t footprintHeight=0u; // non-zero writes exact mask16 + height (+677) + diameter (+685) when !rawS737
};
// Compact per-cell map snapshot extracted from Map::Save (0x00501a60, stride 12).
struct SavedWorldMapCell {
    std::uint16_t tileKind=0;         // +0x00 tile ID (0 = air/opened door)
    std::uint16_t effectHead=0xffffu; // +0x02 EffectManager head slot index (0xffff = empty)
    std::uint16_t creatureId=0xffffu; // +0x04 CreatureManager slot index (0xffff = empty)
    std::uint16_t objectId=0xffffu;   // +0x06 ObjectManager slot index (0xffff = empty)
    std::uint16_t links=0;            // +0x08 cell flags8 / navigation link bits
    std::uint16_t flags=0;            // +0x0a cell flags10 (0x0001=solid/origin-occ, 0x0002=extra-occ, 0x4000=solid, 0x0080/0x0100=door)
};
// Semantic PE32 active effect extracted from EffectManager::Save (0x0049d990 / 0x0049aa90).
// Portal effects carry effectType == 62 (0x3e, standard exit portal) or 65 (0x41, character-capture portal).
struct SavedWorldEffect {
    std::uint32_t effectId=0;       // +0x00 pool slot ID
    bool active=true;               // +0x04 active flag (0 = 8-byte inactive record)
    std::uint32_t effectType=0;     // +0x28 PE32 EffectType (0..88)
    std::int32_t tileX=0,tileY=0,tileZ=0;    // +0x08..+0x10
    std::int32_t worldX=0,worldY=0,worldZ=0; // +0x14..+0x1c
    std::uint32_t field20=0u;       // +0x20 orientation / misc word
    std::int32_t fineX=0,fineY=0,fineZ=0;    // +0x2c..+0x34
    std::int32_t dstFineX=0,dstFineY=0,dstFineZ=0; // +0x38..+0x40 (fcOff+0x0c..+0x14)
    std::int32_t sourceCreatureId=-1; // +0x44 (fcOff+0x18)
    std::int32_t targetCreatureId=-1; // +0x48 (fcOff+0x1c)
    std::int32_t spellId=-1;        // +0x4c (fcOff+0x20)
    std::int32_t owner=-1;          // +0x50 (fcOff+0x24)
    std::int32_t aux58=0;           // +0x58 (fcOff+0x2c: TangleVine wingDir -1 or 0..7)
    std::uint32_t tileKind58=0;     // +0x58 (fcOff+0x2c: ET 23 falling terrain tile ID)
    std::uint32_t flag5c=0;         // +0x5c (fcOff+0x30)
    std::int32_t aux60=0;           // +0x60 (fcOff+0x34: ballistic originX or BlastWave cell power)
    std::int32_t originY64=0;       // +0x64 (fcOff+0x38: ballistic originY)
    std::int32_t originZ68=0;       // +0x68 (fcOff+0x3c: ballistic originZ)
    std::array<std::uint32_t,3> velBits6c{}; // +0x6c..+0x74 (fcOff+0x40..+0x48: float vx/vy/vz)
    std::int32_t frame78=0;         // +0x78 (fcOff+0x4c: ballistic frame counter)
    std::array<std::uint32_t,14> trajectory128{}; // +0x128..+0x15f (fcOff+0xfc..+0x133: 3D Bresenham EffectTrajectory)
    bool hasTrajectory128=false;
    std::uint32_t attached=0u;      // +0x168 nonzero when aniResourceIdx + anim follow
    std::int32_t aniResourceIdx=-1; // +0x17c resource ordinal in EffectManager+0x08 table
    SavedWorldAnimRef anim{};       // +0x160 (when attached != 0)
    std::int32_t effectTableIdx190=-1; // +0x190 (tail9a+0x00)
    std::int32_t mapCellOrdinal194=-1; // +0x194 (tail9a+0x04)
    std::int32_t linkedObjId198=-1;    // +0x198 (tail9a+0x08)
    std::uint16_t field1a0=0xffffu;    // +0x1a0 (tail9a+0x0c)
    std::int32_t aux1a2=0;          // +0x1a2 (tail9a+0x0e)
    std::int32_t accDist1ce=0;      // +0x1ce (tail9a+0x3a: accumulated ray distance)
    std::int32_t remainingTicks=0;  // +0x1d2 (tail9a+0x3e) remaining lifetime ticks
    std::int32_t aux1d6=0;          // +0x1d6 (tail9a+0x42)
    std::int32_t aux1da=0;          // +0x1da (tail9a+0x46)
    std::array<std::int32_t,3> launchOrigin1de{}; // +0x1de..+0x1e6 (tail9a+0x4a..+0x52)
    std::array<std::int32_t,3> lastBlast1f6{};    // +0x1f6..+0x1fe (tail9a+0x62..+0x6a)
    std::array<std::int32_t,3> prevCell202{};     // +0x202..+0x20a (tail9a+0x6e..+0x76)
    std::int32_t armyOwner212=-1;                 // +0x212 (tail9a+0x7e): PE32 army owner index (0..7 or -1)
    std::uint32_t gravityArmed222=0;              // +0x222 (tail9a+0x8e: ET 23 gravity armed)
    std::uint32_t fallSpeed226=0;                 // +0x226 (tail9a+0x92: ET 23 fall speed)
    // Complete PE32 Effect::Save (0x0049aa90) round-trip baseline slices:
    std::optional<std::array<std::uint8_t,308>> rawFc;     // 0xfc + 0x38 bytes
    std::optional<std::array<std::uint8_t,0x9a>> rawTail9a; // 0x9a = 154 bytes
};
// Semantic PE32 active world object extracted from ObjectManager::Save (0x00544ee0 / 0x00544350).
struct SavedWorldObject {
    std::uint32_t objectId=0;       // +0x00 pool slot ID
    bool active=true;               // +0x04 active flag (0 = 8-byte inactive record)
    std::uint32_t objectType=0;     // +0x2a (0..122: food, 19=ManaSprite, 50=Chest, 51/52=Keys, 53..56=Scrolls, 61=PoP, 97..117=Ingredients, 118..122=Relics)
    std::int32_t tileX=0,tileY=0,tileZ=0;    // +0x08..+0x10
    std::int32_t worldX=0,worldY=0,worldZ=0; // +0x14..+0x1c
    std::uint32_t facing=0;         // +0x20
    std::uint16_t field28=0u;       // +0x28 u16 flags/aux
    std::uint32_t field62=0u;       // +0x62 (tailOff+0x00)
    std::int32_t linkedEffect=-1;   // +0x66 (tailOff+0x04)
    std::int32_t dataA=0;           // +0x6a (chest payload / scroll index / pedestal artefact / magnitude)
    std::int32_t dataB=0;           // +0x6e (chest lock key: -1=unlocked, else key objectId)
    std::int32_t dataC=0;           // +0x72
    std::int32_t charges=0;         // +0x76
    std::int32_t dataE=0;           // +0x7a
    SavedWorldAnimRef anim{};       // Object animation ref (when objectType != 0x32 && != 0x3d)
};
// Semantic PE32 3D fractal lightning pool segment extracted from LightningPool::Save
// (Chaos.exe 0x004e0fd0 / 0x004e1050, records-40: count <= 0x400 followed by 40-byte entries).
struct SavedWorldLightningSegment {
    std::int32_t x0=0,y0=0,z0=0;    // +0x00..+0x08 sub-tile start
    std::int32_t x1=0,y1=0,z1=0;    // +0x0c..+0x14 sub-tile end
    std::int32_t remainingTicks=0;  // +0x18 (lifetime + 1)
    std::int32_t style=0;           // +0x1c color/style index
    std::int32_t param20=0;         // +0x20
    std::int32_t param24=0;         // +0x24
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
    std::int32_t artefactTriggerCount=0; // +0x024 artefact picked-up/used trigger counter
};
// Semantic PE32 navigation region node extracted from RegionManager::Save (0x006eaf08, stride 0x294 = 660 B).
struct SavedWorldNavigationConnection {
    std::int32_t cost=0;                    // +0x00 (nonzero = active)
    std::int32_t destination=-1;            // +0x04 target region index
    std::array<std::int8_t,20> clearance{}; // +0x08..+0x1b ground/flying/moveCategory clearance table
};
struct SavedWorldNavigationRegion {
    std::int32_t state=0;                   // +0x000
    std::int32_t x=0,y=0,z=0;               // +0x004..+0x00c
    std::array<SavedWorldNavigationConnection,18> connections{}; // +0x010 (18 * 28 B = 504 B)
    std::uint32_t parameter=0;              // +0x20c
    std::uint32_t traffic=0;                // +0x210
    std::array<std::array<std::uint8_t,7>,8> danger{};         // +0x214..+0x24b
    std::array<std::array<std::uint8_t,7>,8> deductedDanger{}; // +0x24c..+0x283
    std::uint8_t dangerBase=0;              // +0x284
};
// Semantic PE32 named map event area extracted from Map::Save (0x00501dd5 -> 0x0049f3f0, map-list-72, 72 B each):
//   +0x00..+0x17: world-space endpoints (x1, y1, z1, x2, y2, z2), preserving toroidal wrap (x1 > x2 / y1 > y2)
//   +0x18..+0x47: NUL-terminated 48-byte area name (exact 0x0056ba90 layout).
struct SavedWorldEventArea {
    std::int32_t x1=0,y1=0,z1=0;
    std::int32_t x2=0,y2=0,z2=0;
    std::string name;
};
struct SavedWorldNavigationRepairEntry {
    std::int32_t region = -1;
    std::int32_t mode = -1;
    std::int32_t priority = -1;
};
struct SavedWorldNavigationMaintenance {
    bool populated = false;
    SavedWorldNavigationConnection working{};
    SavedWorldNavigationConnection previous{};
    std::vector<SavedWorldNavigationRepairEntry> queue; // 1345 entries
    std::uint32_t read = 0;
    std::uint32_t write = 0;
    std::int32_t active = -1;
    std::int32_t other = 0;
    std::int32_t stage = 0;
    std::int32_t height = 0;
    std::int32_t remaining = 0;
    bool opening = false;
    bool closing = false;
};
struct SavedWorldMagicMistColumn {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::int8_t zMin = 0;
    std::int8_t zMax = 0;
    std::uint16_t life = 0;
};
struct SavedWorld {
    Bytes raw;
    std::string mapPath;
    std::array<std::uint32_t,4> globals{};
    std::uint32_t counter=0;
    bool hasCreatureScheduler=false;
    std::int32_t schedulerRouteBudget=0;
    std::int32_t schedulerRouteDestX=0, schedulerRouteDestY=0, schedulerRouteDestZ=0;
    std::uint32_t schedulerRouteMode=0;
    std::uint32_t schedulerDisplacementContinuation=0;
    std::int32_t schedulerRouteOriginX=0, schedulerRouteOriginY=0, schedulerRouteOriginZ=0;
    std::uint32_t schedulerCursor=0;
    std::uint32_t schedulerPhase20=0;
    std::uint32_t schedulerVisPhase=0;
    std::uint32_t schedulerPhase90=0;
    std::uint32_t mapWidth=0,mapHeight=0,mapDepth=0;
    std::vector<SavedWorldMapCell> mapCells;
    std::vector<std::array<std::int32_t,3>> manaSpriteRespawnCells; // Map+0x6c (map-list-40-b, 40 B each)
    bool hasManaSpriteState=false;
    std::uint32_t activeManaSpriteCount=0u; // Map+0x7f8 live Mana Sprite counter
    std::uint32_t nextManaSpriteRegenTick=0u; // World+0xfdea next Map::TryRegenManaSprite deadline
    bool hasManaSpriteConfig=false;
    std::uint32_t savedMaxManaSprites=0u; // 0x006a2890 MaxManaSprites
    std::uint32_t savedManaSpriteRegenRate=0u; // 0x00657cdc ManaSpriteRegenRate
    bool hasMapObservationIntel=false;
    std::array<std::array<std::int32_t,8>,15> mapPopHolders1b0{}; // Map+0x1b0 [15][8] observed PoP holder owner (-1 if none)
    std::array<std::array<std::uint32_t,8>,15> mapPopTimers390{}; // Map+0x390 [15][8] ticks since PoP last observed
    std::vector<std::int8_t> mapShroudGrid; // Map+0x7dc persistent 3D explored FOW shroud (size ((depth+1)/2)*w*h)
    std::vector<SavedWorldEventArea> mapEventAreas; // Map+0x66b2 (0x0049f3f0, map-list-72, 72 B each)
    std::vector<SavedWorldNavigationRegion> navigationRegions; // RegionManager::Save (0x006eaf08, 660 B each)
    SavedWorldNavigationMaintenance navigationMaintenance; // RegionManager::Save 0x6878 repair queue & cursor
    std::vector<SavedWorldMagicMistColumn> magicMistColumns; // MagicMist::Save (0x005346f0, active columns)
    std::uint32_t magicMistPhase=0;
    std::vector<WorldBlock> blocks;
    std::vector<SavedWorldStateSlot> stateSlots;
    std::vector<SavedWorldCreature> creatures;
    std::vector<SavedWorldEffect> effects;
    std::vector<SavedWorldObject> worldObjects;
    std::vector<SavedWorldEvent> events;
    std::vector<SavedWorldLightningSegment> lightningSegments; // 0x004e0fd0 records-40 (<= 1024 entries)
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

// Exact Chaos.exe Effect::Save (0x0049aa90) / Object::Save (0x00544020) serializers
// and single-record decoders for bidirectional Native <-> PE32 .sav round-trips.
bool encodeSavedWorldEffect(
    const SavedWorldEffect& effect,
    const std::function<bool(const void*, std::size_t)>& writeChecked,
    bool active = true);
PersistenceResult<SavedWorldEffect> decodeSavedWorldEffect(
    const Bytes& bytes, const WorldLimits& limits = {});

bool encodeSavedWorldObject(
    const SavedWorldObject& object,
    const std::function<bool(const void*, std::size_t)>& writeChecked,
    bool active = true);
PersistenceResult<SavedWorldObject> decodeSavedWorldObject(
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
