#include "save_roundtrip.hpp"
#include "save_world.hpp"
#include "save_roundtrip.hpp"
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace mnm::assets;
static void check(bool value) { if(!value) throw std::runtime_error("world loader assertion"); }
static void word(Bytes& b, std::uint32_t n=0) {for(unsigned i=0;i<4;++i) b.push_back((n>>(i*8))&255);}
static void iword(Bytes& b, std::int32_t n) {word(b,static_cast<std::uint32_t>(n));}
static void zero(Bytes& b,std::size_t n) {b.resize(b.size()+n);}
static void replaceWord(Bytes& b,std::size_t at,std::uint32_t n) {
    for(unsigned i=0;i<4;++i) b.at(at+i)=(n>>(i*8))&255;
}
static void putStr(Bytes& b, std::size_t at, std::size_t cap, const char* s) {
    const auto n = std::min(cap, std::strlen(s));
    std::memcpy(b.data() + at, s, n);
}
static Bytes emptyWorld() {
    Bytes b(256); b[0]='M'; b[1]='P';
    for(unsigned i=0;i<4;++i) word(b,i+1);
    word(b); word(b,123);
    zero(b,76);word(b);zero(b,20);zero(b,20);zero(b,1864);word(b);word(b);zero(b,20);zero(b,20);
    zero(b,8);word(b);word(b);zero(b,36);
    zero(b,16+112);word(b);zero(b,64+12);
    zero(b,8+12+16);zero(b,12);zero(b,104*256);word(b);word(b);zero(b,100*4);
    zero(b,8+412+20);word(b);zero(b,8); return b;
}
static Bytes populatedWorld() {
    Bytes b(256); putStr(b, 0, 256, "Realms\\Celtic\\Forest");
    for(unsigned i=0;i<4;++i) word(b,i+1);
    word(b); word(b,78);
    zero(b,76);word(b);zero(b,20);zero(b,20);zero(b,1864);word(b);word(b);zero(b,20);zero(b,20);
    zero(b,8);word(b);word(b);
    // eight-state-slots: slot 0 Cornelius (human), slot 2 Wandering (AI, wizardIndex 3)
    for(unsigned s=0;s<8;++s) {
        if(s==0 || s==2) {
            word(b,1);
            const auto off=b.size(); zero(b,0x150);
            replaceWord(b,off+0,s==0?1u:0u);
            b[off+0x14u+0]=1u; // friendly[0]
            b[off+0x14u+2]=(s==0)?0u:1u; // Cornelius hostile to Wandering; Wandering friendly to self
            b[off+0x1cu+2]=(s==0)?1u:0u; // Cornelius canView slot 2
            b[off+0x24u+2]=(s==0)?1u:0u; // Cornelius allianceLocked with slot 2
            putStr(b,off+0x4c,32,s==0?"Cornelius":"Wandering");
            replaceWord(b,off+0x14c,s==0?0u:3u);
        } else {
            word(b,0);
        }
    }
    word(b,0);
    // creatures: header(8) + creature-header-records(0) + count(3)
    zero(b,8); word(b,0); word(b,3);
    auto appendCreature=[&](std::uint32_t cid,std::uint32_t type,const char* animName,
                            std::int32_t tx,std::int32_t ty,std::int32_t tz,
                            std::int32_t facing,std::int32_t hp,std::int32_t maxHp,
                            std::int32_t manaFp8,std::int32_t maxMana,std::int32_t owner,bool ai) {
        word(b,cid); word(b,1);
        const auto pre=b.size(); zero(b,140);
        replaceWord(b,pre+0,static_cast<std::uint32_t>(tx));
        replaceWord(b,pre+4,static_cast<std::uint32_t>(ty));
        replaceWord(b,pre+8,static_cast<std::uint32_t>(tz));
        replaceWord(b,pre+12,static_cast<std::uint32_t>(tx*32));
        replaceWord(b,pre+16,static_cast<std::uint32_t>(ty*32));
        replaceWord(b,pre+20,static_cast<std::uint32_t>(tz*16+1));
        word(b,type);
        if(type==0||type==24||type==25||type==26) {
            const auto n=static_cast<std::uint32_t>(std::strlen(animName)+1);
            word(b,n);
            for(std::uint32_t i=0;i<n;++i) b.push_back(static_cast<std::uint8_t>(animName[i]));
        }
        word(b,0xffffffffu); // anim1 null
        iword(b,facing); iword(b,hp); iword(b,manaFp8); iword(b,maxMana);
        if(hp==0) zero(b,12);
        zero(b,48); word(b,0xffffffffu); // anim2 null
        const auto s28=b.size(); zero(b,28);
        replaceWord(b,s28+0,ai?1u:0u);
        replaceWord(b,s28+20,static_cast<std::uint32_t>(owner));
        const auto inv=b.size(); zero(b,42*24);
        if(cid==0) {
            // slot 0: key (51), charges=1, available=1
            replaceWord(b,inv+0u,51u); replaceWord(b,inv+16u,1u); replaceWord(b,inv+20u,1u);
            // slot 2: Mana Sprite (19), magnitude=30, charges=1, available=1
            replaceWord(b,inv+2u*24u+0u,19u); replaceWord(b,inv+2u*24u+4u,30u);
            replaceWord(b,inv+2u*24u+16u,1u); replaceWord(b,inv+2u*24u+20u,1u);
        }
        zero(b,469); b.push_back(0);
        word(b,0); word(b,0); // kind=0
        zero(b,25); word(b,0); word(b,0); word(b,0);
        const auto s56=b.size(); zero(b,56);
        replaceWord(b,s56+0,static_cast<std::uint32_t>(maxHp));
        word(b,0); // commands=0
        zero(b,737);
        zero(b,8); word(b,0); word(b,0); word(b,0);
        word(b,0); word(b,0); zero(b,129);
    };
    appendCreature(0,0,"creatures\\wizard1.ani",10,71,4,144,151,200,12800,50,0,false);
    appendCreature(1,10,"",7,67,4,72,33,0,0,0,2,true);
    appendCreature(4,11,"",8,68,4,296,0,0,0,0,2,true);
    zero(b,28*4); word(b,0); zero(b,16*4);
    zero(b,12);
    zero(b,8+12+16);zero(b,12);zero(b,104*256);word(b);word(b);zero(b,100*4);
    zero(b,8+412+20);word(b);zero(b,8);
    return b;
}
int main(int argc, char** argv) try {
    auto bytes=emptyWorld(); const auto source=bytes;
    auto decoded=decodeWorldState(bytes);check(std::holds_alternative<SavedWorld>(decoded));
    auto world=std::get<SavedWorld>(std::move(decoded));bytes.clear();
    check(world.raw==source && world.mapPath=="MP" && world.counter==123 && world.globals[3]==4);
    check(world.blocks[0].offset==0 && world.blocks[0].size==source.size());
    for(const auto& block:world.blocks) {
        check(block.offset<=source.size() && block.size<=source.size()-block.offset);
        if(block.parent) {const auto& p=world.blocks.at(*block.parent);check(block.offset>=p.offset && block.offset+block.size<=p.offset+p.size);}
        if(block.offset) {auto cut=source;cut.resize(block.offset-1);check(std::holds_alternative<PersistenceError>(decodeWorldState(cut)));}
    }
    auto bad=source;bad.push_back(0);check(std::holds_alternative<PersistenceError>(decodeWorldState(bad)));
    WorldLimits limits;limits.inputBytes=source.size()-1;check(std::holds_alternative<PersistenceError>(decodeWorldState(source,limits)));
    limits={};limits.decodedBytes=source.size();check(std::holds_alternative<PersistenceError>(decodeWorldState(source,limits)));
    limits={};limits.blocks=1;check(std::holds_alternative<PersistenceError>(decodeWorldState(source,limits)));
    bad=source;bad[272]=255;bad[273]=255;bad[274]=255;bad[275]=127;
    check(std::holds_alternative<PersistenceError>(decodeWorldState(bad)));
    for(const auto& block:world.blocks) {
        if(block.name=="map" || block.name=="three-resource-slots") {
            bad=source;replaceWord(bad,block.offset+(block.name=="map"?20:0),0xffffffffU);
            const auto failed=decodeWorldState(bad);
            check(std::holds_alternative<PersistenceError>(failed));
            check(std::get<PersistenceError>(failed).code==PersistenceErrorCode::limitExceeded);
        }
    }
    limits={};limits.records=0;bad=source;replaceWord(bad,272,1);
    const auto limited=decodeWorldState(bad,limits);
    check(std::holds_alternative<PersistenceError>(limited));
    check(std::get<PersistenceError>(limited).code==PersistenceErrorCode::limitExceeded);
    SavedGame save;save.worldMarker=0x17;save.worldTail=source;
    check(std::holds_alternative<SavedWorld>(decodeSavedWorld(save)));save.worldMarker=0;
    check(std::holds_alternative<PersistenceError>(decodeSavedWorld(save)));

    // Semantic stateSlots & creatures extraction check.
    {
        const auto popBytes = populatedWorld();
        const auto popRes = decodeWorldState(popBytes);
        check(std::holds_alternative<SavedWorld>(popRes));
        const auto& pw = std::get<SavedWorld>(popRes);
        check(pw.mapPath == "Realms\\Celtic\\Forest");
        check(pw.stateSlots.size() == 2);
        check(pw.stateSlots[0].slot == 0 && pw.stateSlots[0].isHuman &&
              pw.stateSlots[0].hasDiplomacy && pw.stateSlots[0].friendly[0] == 1u &&
              pw.stateSlots[0].friendly[2] == 0u && pw.stateSlots[0].canView[2] == 1u &&
              pw.stateSlots[0].allianceLocked[2] == 1u &&
              pw.stateSlots[0].name == "Cornelius" && pw.stateSlots[0].wizardIndex == 0);
        check(pw.stateSlots[1].slot == 2 && !pw.stateSlots[1].isHuman &&
              pw.stateSlots[1].hasDiplomacy && pw.stateSlots[1].friendly[0] == 1u &&
              pw.stateSlots[1].friendly[2] == 1u &&
              pw.stateSlots[1].name == "Wandering" && pw.stateSlots[1].wizardIndex == 3);
        check(pw.creatures.size() == 3);
        check(pw.creatures[0].inventory.size() == 2u &&
              pw.creatures[0].inventory[0].slotIndex == 0u &&
              pw.creatures[0].inventory[0].objectType == 51u &&
              pw.creatures[0].inventory[0].charges == 1u &&
              pw.creatures[0].inventory[1].slotIndex == 2u &&
              pw.creatures[0].inventory[1].objectType == 19u &&
              pw.creatures[0].inventory[1].magnitude == 30u);
        check(pw.creatures[0].creatureId == 0 && pw.creatures[0].speciesId == 0 &&
              pw.creatures[0].animationFile == "creatures\\wizard1.ani" &&
              pw.creatures[0].tileX == 10 && pw.creatures[0].tileY == 71 && pw.creatures[0].tileZ == 4 &&
              pw.creatures[0].facing == 144 && pw.creatures[0].health == 151 &&
              pw.creatures[0].maxHealth == 200 && pw.creatures[0].manaFp8 == 12800 &&
              pw.creatures[0].maxMana == 50 && pw.creatures[0].owner == 0 && pw.creatures[0].rangedDeadline160 == 0u);
        check(pw.creatures[1].creatureId == 1 && pw.creatures[1].speciesId == 10 &&
              pw.creatures[1].tileX == 7 && pw.creatures[1].tileY == 67 &&
              pw.creatures[1].health == 33 && pw.creatures[1].owner == 2 && pw.creatures[1].rangedDeadline160 == 1u);
        check(pw.creatures[2].creatureId == 4 && pw.creatures[2].speciesId == 11 &&
              pw.creatures[2].health == 0 && pw.creatures[2].owner == 2);
    }

    // Optional real Chaos.exe .sav verification when passed on CLI.
    for (int i = 1; i < argc; ++i) {
        std::ifstream in(argv[i], std::ios::binary);
        check(bool(in));
        Bytes raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto packed = decodePackedContainer(raw, {}, ContainerTransform::noCdSave);
        check(std::holds_alternative<PackedContainer>(packed));
        const auto sg = decodeSavedGame(std::get<PackedContainer>(packed).decoded);
        check(std::holds_alternative<SavedGame>(sg));
        const auto sw = decodeSavedWorld(std::get<SavedGame>(sg));
        check(std::holds_alternative<SavedWorld>(sw));
        const auto& w = std::get<SavedWorld>(sw);
        check(!w.stateSlots.empty() && !w.creatures.empty());
        bool foundHuman = false;
        std::size_t totalInvItems = 0;
        for (const auto& s : w.stateSlots) {
            check(s.hasDiplomacy);
            if (s.isHuman || s.name == "Cornelius") foundHuman = true;
        }
        for (const auto& cr : w.creatures) totalInvItems += cr.inventory.size();
        check(foundHuman && w.creatures[0].speciesId == 0 &&
              w.creatures[0].health > 0 && w.creatures[0].maxHealth >= w.creatures[0].health);
        if (w.mapWidth > 0u && w.mapHeight > 0u && w.mapDepth > 0u) {
            const std::size_t expectedShroud =
                std::size_t(w.mapWidth) * std::size_t(w.mapHeight) * std::size_t((w.mapDepth + 1u) / 2u);
            check(w.mapShroudGrid.size() == expectedShroud);
        }
        std::cout << "Verified real SavedWorld: " << argv[i] << " map=" << w.mapPath
                  << " slots=" << w.stateSlots.size() << " creatures=" << w.creatures.size()
                  << " invItems=" << totalInvItems
                  << " objs=" << w.worldObjects.size() << " effects=" << w.effects.size()
                  << " events=" << w.events.size() << " cells=" << w.mapCells.size()
                  << " shroud=" << w.mapShroudGrid.size()
                  << " navRegions=" << w.navigationRegions.size()
                  << " playerHP=" << w.creatures[0].health << "/" << w.creatures[0].maxHealth
                  << " manaFp8=" << w.creatures[0].manaFp8 << "\n";
    }
    // Exact Chaos.exe Creature::Load (0x00527310 G01/G04) & Creature::Save (0x00524df0 G01) guards:
    {
        // G01 (0x00527321): primarySelected (+0x68) cleanup + selectedCount decrement + HUD refresh.
        Pe32CreatureLoadSlotState slot{};
        slot.primarySelected = true;
        slot.secondarySelected = false;
        slot.selectedCount = 3u;
        int hudCalls = 0;
        check(pe32PrepareCreatureLoadSelection(slot, [&] { ++hudCalls; }));
        check(!slot.primarySelected && slot.selectedCount == 2u && slot.hudRefreshed && hudCalls == 1);

        // G01 taken arm: primarySelected == 0 skips primary deselect, checks secondary (+0x70).
        Pe32CreatureLoadSlotState slotSec{};
        slotSec.primarySelected = false;
        slotSec.secondarySelected = true;
        slotSec.selectedCount = 2u;
        int hudCalls2 = 0;
        check(!pe32PrepareCreatureLoadSelection(slotSec, [&] { ++hudCalls2; }));
        check(!slotSec.secondarySelected && slotSec.selectedCount == 2u && slotSec.hudRefreshed && hudCalls2 == 1);

        // G04 (0x00527898): species ANI bank cached vs uncached load success/failure.
        std::uint32_t aniMask = (1u << 10u);
        int loads = 0;
        check(pe32EnsureCreatureSpeciesAniLoaded(10u, aniMask, [&](std::uint32_t) { ++loads; return true; }));
        check(loads == 0);
        check(pe32EnsureCreatureSpeciesAniLoaded(11u, aniMask, [&](std::uint32_t sp) { ++loads; return sp == 11u; }));
        check(loads == 1 && (aniMask & (1u << 11u)) != 0u);
        check(!pe32EnsureCreatureSpeciesAniLoaded(12u, aniMask, [&](std::uint32_t) { ++loads; return false; }));
        check(loads == 2 && (aniMask & (1u << 12u)) == 0u);

        // Creature::Save G01..G07 & Creature::Load G07..G08 full wire round-trip:
        // (a) G02 inactive record -> exact 8 bytes, decodes back as active=false with creatureId.
        {
            SavedWorldCreature inactive{};
            inactive.creatureId = 42u;
            inactive.active = false;
            Bytes inactiveBytes;
            check(encodeSavedWorldCreature(inactive, [&](const void* data, std::size_t n) {
                const auto* p = static_cast<const std::uint8_t*>(data);
                inactiveBytes.insert(inactiveBytes.end(), p, p + n);
                return true;
            }, /*active=*/false));
            check(inactiveBytes.size() == 8u);
            const auto rtInactive = decodeSavedWorldCreature(inactiveBytes);
            check(std::holds_alternative<SavedWorldCreature>(rtInactive));
            const auto& decIn = std::get<SavedWorldCreature>(rtInactive);
            check(decIn.creatureId == 42u && !decIn.active);
        }

        // (b) G01 short write fails immediately; G03 wizard non-empty name + G05 non-null modeAnim +
        //     G06 multi-command queue + cursor + G07 204-byte tailExtension round-trip.
        SavedWorldCreature orig{};
        orig.creatureId = 7u;
        orig.active = true;
        orig.speciesId = 0u;
        orig.animationFile = "creatures\\wizard1.ani";
        orig.tileX = 12; orig.tileY = 34; orig.tileZ = 4;
        orig.worldX = 384; orig.worldY = 1088; orig.worldZ = 65;
        orig.facing = 144; orig.health = 180; orig.maxHealth = 200;
        orig.manaFp8 = 10240; orig.maxMana = 50; orig.owner = 0;
        orig.summonerId = -1;
        orig.primaryAnim = {3u, 11u, 22u, 5u};
        orig.secondaryAnim = {7u, 33u, 44u, 2u};
        orig.hasVisible = true;
        orig.visible = {30, 0, 18, 0, 12, 0, 0, 5};
        orig.block7c = 1u;
        orig.powerDeadline80 = 15u;
        orig.magicResist84 = 65u;
        orig.invisibility8c = 140u;
        orig.mitigation90 = 240u;
        orig.bloodLust94 = 320u;
        orig.lifespan98 = 500;
        orig.suspension9c = 17;
        orig.modeA0 = 1u;
        orig.fallStartZA4 = 6u;
        orig.isUndeadF8 = 1u;
        orig.onPoPFc = 1u;
        orig.popNextTick100 = 1018u;
        orig.flag104 = 1u;
        orig.flying108 = 1u;
        orig.mode10c = 2u;
        orig.earthbind110 = 75u;
        orig.pestilence114 = 1u;
        orig.upkeepDeadline118 = 90u;
        orig.rangedDeadline160 = 55u;
        orig.rangedLatch164 = 1u;
        orig.previousMove16c = 1u;
        orig.previousMoveVariant170 = 3u;
        orig.behavior = 11u;
        orig.prevBehavior = 2u;
        orig.action = 2u;
        orig.direction608 = 5u;
        orig.animFacing60c = 3u;
        orig.motion618 = 1u;
        orig.targetCreatureId = 4;
        orig.chosenDestX650 = 12;
        orig.chosenDestY654 = 34;
        orig.chosenDestZ658 = 6;
        orig.timer660 = 8u;
        orig.engaged664 = 1u;
        orig.incoming668 = 2u;
        orig.cooldown66c = 7u;
        orig.rangedLatch670 = 1u;
        orig.targetMovingAttacker680 = 5u;
        orig.substate684 = 5u;
        orig.routePhase688 = 1u;
        orig.range68c = 14;
        orig.routeMode698 = 2u;
        orig.marker6a0 = 1u;
        orig.targetMovingAttacker6a4 = 3u;
        orig.alternateTarget6a8 = 6;
        orig.routeRenewal6ac = 1u;
        orig.recent6b0 = 42u;
        orig.displacementOwner6ec = 19;
        orig.displacementPause6f0 = 1u;
        orig.displacementActive6f4 = 2u;
        orig.displacementDestX6f8 = 43;
        orig.displacementDestY6fc = 11;
        orig.displacementDestZ700 = 7;
        orig.block71c = 1u;
        orig.block71d = 2u;
        orig.block722 = 1u;
        orig.block723 = 1u;
        orig.status744 = 45u;
        orig.status748 = 10u;
        orig.status74c = 2u;
        orig.status778 = 120u;
        orig.status77c = 80u;
        orig.status780 = 60u;
        orig.status784 = 1u;
        orig.status78c = 90u;
        orig.status790 = 512u;
        orig.levitate798 = 110u;
        orig.flight809 = 85u;
        orig.recent80d = 4u;
        orig.flag815 = 1u;
        orig.status819 = 110u;
        orig.status821 = 95u;
        orig.status8c5 = 65u;
        orig.protection8c9 = 1u;
        orig.stone8cd = 40;
        orig.status8d1 = 3u;
        orig.poison8d5 = 25u;
        orig.poisonTick8d9 = 12u;
        orig.mrRecoveryDeadline8e1 = 47u;
        orig.poisonSource8dd = 3u;
        orig.strategyGuard8e5 = 1u;
        orig.valueScale8ed = 120u;
        orig.dirty932 = 1u;
        orig.hasRouteSnapshot = true;
        orig.routeSnapshot[0] = 14u;
        orig.routeSnapshot[1] = 36u;
        orig.routeSnapshot[2] = 4u;
        orig.routeSnapshot[3] = 0u;
        orig.routeSnapshot[4] = 2u;
        orig.routeSnapshot[117] = 64u;
        orig.routeSnapshot[126] = 185u;
        orig.routeSnapshot[127] = 234u;
        orig.routeSnapshot[128] = 120u;
        orig.motionActiveB77 = 3u;
        orig.motionResidualX = -4;
        orig.motionResidualY = 6;
        orig.motionInitialResidualX = -2;
        orig.motionInitialResidualY = 3;
        orig.routePresentB8b = 1u;
        orig.sampleCursorB8f = 15;
        orig.initialSampleCursorB93 = 12;
        orig.hasHome = true;
        orig.homeX = 10; orig.homeY = 30; orig.homeZ = 4;
        orig.hasRoamState = true;
        orig.roamHomeX = 12; orig.roamHomeY = 28; orig.roamHomeZ = 5;
        orig.roamRangeBdb = 8;
        orig.roamKindBdf = 2;
        orig.roamAnnulusBe3 = 3;
        orig.roamIntervalBe7 = 40;
        orig.roamCooldownBeb = 17;
        orig.fearBiasBef = 5;
        orig.printFxStepIndex = 2u;
        orig.printFxStepTick = 1u;
        orig.printFxStack = {0u, 5u};
        orig.colorLutStack = {0u, 3u, 6u};
        orig.colorLutPalette = 6u;
        orig.printFxWordCff = 12;
        orig.regionDestX = 8; orig.regionDestY = 48; orig.regionDestZ = 7;
        orig.suspensionDdf = -5;
        orig.blockDE3 = 1u;
        orig.regionDe7 = 47;
        orig.block963 = 2u;
        orig.block962 = 1u;
        orig.inventory = {
            SavedWorldInventoryItem{0u, 51u, 0u, 0u, 0u, 1u, 1u},
            SavedWorldInventoryItem{3u, 19u, 30u, 0u, 0u, 1u, 1u},
        };
        orig.modeKind = 3u; // != 0 && != 2 -> writes modeEffectRef + modeAnim
        orig.modeEffectRef = 9u;
        orig.modeAnim = {12u, 55u, 66u, 8u};
        orig.commands = {
            SavedWorldCreatureCommand{1, 15, 36, 4, -1, 10, 20, 30, -1},
            SavedWorldCreatureCommand{2, 20, 40, 4, 14, 11, 21, 31, 5},
        };
        orig.activeCommandIndex = 1;
        std::array<std::uint32_t, 51> ext{};
        for (std::size_t i = 0; i < ext.size(); ++i)
            ext[i] = static_cast<std::uint32_t>(0x1000u + i);
        orig.tailExtension = ext;

        int writeCalls = 0;
        check(!encodeSavedWorldCreature(orig, [&](const void*, std::size_t) { ++writeCalls; return false; }));
        check(writeCalls == 1);

        Bytes encoded;
        check(encodeSavedWorldCreature(orig, [&](const void* data, std::size_t n) {
            const auto* p = static_cast<const std::uint8_t*>(data);
            encoded.insert(encoded.end(), p, p + n);
            return true;
        }));
        const auto rt = decodeSavedWorldCreature(encoded);
        check(std::holds_alternative<SavedWorldCreature>(rt));
        const auto& dec = std::get<SavedWorldCreature>(rt);
        check(dec.active && dec.creatureId == orig.creatureId && dec.speciesId == orig.speciesId &&
              dec.animationFile == orig.animationFile && dec.tileX == orig.tileX &&
              dec.tileY == orig.tileY && dec.tileZ == orig.tileZ &&
              dec.health == orig.health && dec.maxHealth == orig.maxHealth &&
              dec.manaFp8 == orig.manaFp8 && dec.maxMana == orig.maxMana &&
              dec.owner == orig.owner &&
              dec.primaryAnim == orig.primaryAnim && dec.secondaryAnim == orig.secondaryAnim &&
              dec.hasVisible && dec.visible == orig.visible &&
              dec.block7c == orig.block7c && dec.powerDeadline80 == orig.powerDeadline80 &&
              dec.magicResist84 == orig.magicResist84 && dec.invisibility8c == orig.invisibility8c &&
              dec.mitigation90 == orig.mitigation90 && dec.bloodLust94 == orig.bloodLust94 &&
              dec.lifespan98 == orig.lifespan98 && dec.suspension9c == orig.suspension9c &&
              dec.modeA0 == orig.modeA0 && dec.fallStartZA4 == orig.fallStartZA4 &&
              dec.isUndeadF8 == orig.isUndeadF8 &&
              dec.onPoPFc == orig.onPoPFc && dec.popNextTick100 == orig.popNextTick100 &&
              dec.flag104 == orig.flag104 &&
              dec.flying108 == orig.flying108 && dec.mode10c == orig.mode10c &&
              dec.earthbind110 == orig.earthbind110 && dec.pestilence114 == orig.pestilence114 &&
              dec.upkeepDeadline118 == orig.upkeepDeadline118 &&
              dec.rangedDeadline160 == orig.rangedDeadline160 &&
              dec.rangedLatch164 == orig.rangedLatch164 &&
              dec.previousMove16c == orig.previousMove16c &&
              dec.previousMoveVariant170 == orig.previousMoveVariant170 &&
              dec.behavior == orig.behavior && dec.prevBehavior == orig.prevBehavior &&
              dec.action == orig.action && dec.direction608 == orig.direction608 &&
              dec.animFacing60c == orig.animFacing60c && dec.motion618 == orig.motion618 &&
              dec.targetCreatureId == orig.targetCreatureId &&
              dec.chosenDestX650 == orig.chosenDestX650 &&
              dec.chosenDestY654 == orig.chosenDestY654 &&
              dec.chosenDestZ658 == orig.chosenDestZ658 &&
              dec.timer660 == orig.timer660 &&
              dec.engaged664 == orig.engaged664 && dec.incoming668 == orig.incoming668 &&
              dec.cooldown66c == orig.cooldown66c && dec.rangedLatch670 == orig.rangedLatch670 &&
              dec.targetMovingAttacker680 == orig.targetMovingAttacker680 &&
              dec.substate684 == orig.substate684 && dec.routePhase688 == orig.routePhase688 &&
              dec.range68c == orig.range68c &&
              dec.routeMode698 == orig.routeMode698 && dec.marker6a0 == orig.marker6a0 &&
              dec.targetMovingAttacker6a4 == orig.targetMovingAttacker6a4 &&
              dec.alternateTarget6a8 == orig.alternateTarget6a8 &&
              dec.routeRenewal6ac == orig.routeRenewal6ac &&
              dec.recent6b0 == orig.recent6b0 &&
              dec.displacementOwner6ec == orig.displacementOwner6ec &&
              dec.displacementPause6f0 == orig.displacementPause6f0 &&
              dec.displacementActive6f4 == orig.displacementActive6f4 &&
              dec.displacementDestX6f8 == orig.displacementDestX6f8 &&
              dec.displacementDestY6fc == orig.displacementDestY6fc &&
              dec.displacementDestZ700 == orig.displacementDestZ700 &&
              dec.block71c == orig.block71c && dec.block71d == orig.block71d &&
              dec.block722 == orig.block722 && dec.block723 == orig.block723 &&
              dec.status744 == orig.status744 && dec.status748 == orig.status748 &&
              dec.status74c == orig.status74c && dec.status778 == orig.status778 &&
              dec.status77c == orig.status77c && dec.status780 == orig.status780 &&
              dec.status784 == orig.status784 && dec.status78c == orig.status78c &&
              dec.status790 == orig.status790 && dec.levitate798 == orig.levitate798 &&
              dec.flight809 == orig.flight809 && dec.recent80d == orig.recent80d &&
              dec.flag815 == orig.flag815 && dec.status819 == orig.status819 &&
              dec.status821 == orig.status821 && dec.status8c5 == orig.status8c5 &&
              dec.protection8c9 == orig.protection8c9 && dec.stone8cd == orig.stone8cd &&
              dec.status8d1 == orig.status8d1 && dec.poison8d5 == orig.poison8d5 &&
              dec.poisonTick8d9 == orig.poisonTick8d9 &&
              dec.mrRecoveryDeadline8e1 == orig.mrRecoveryDeadline8e1 &&
              dec.poisonSource8dd == orig.poisonSource8dd &&
              dec.strategyGuard8e5 == orig.strategyGuard8e5 &&
              dec.valueScale8ed == orig.valueScale8ed &&
              dec.dirty932 == orig.dirty932 && dec.hasRouteSnapshot &&
              dec.routeSnapshot == orig.routeSnapshot &&
              dec.motionActiveB77 == orig.motionActiveB77 &&
              dec.motionResidualX == orig.motionResidualX &&
              dec.motionResidualY == orig.motionResidualY &&
              dec.motionInitialResidualX == orig.motionInitialResidualX &&
              dec.motionInitialResidualY == orig.motionInitialResidualY &&
              dec.routePresentB8b == orig.routePresentB8b &&
              dec.sampleCursorB8f == orig.sampleCursorB8f &&
              dec.initialSampleCursorB93 == orig.initialSampleCursorB93 &&
              dec.hasHome && dec.homeX == orig.homeX && dec.homeY == orig.homeY &&
              dec.homeZ == orig.homeZ &&
              dec.hasRoamState && dec.roamHomeX == orig.roamHomeX &&
              dec.roamHomeY == orig.roamHomeY && dec.roamHomeZ == orig.roamHomeZ &&
              dec.roamRangeBdb == orig.roamRangeBdb &&
              dec.roamKindBdf == orig.roamKindBdf &&
              dec.roamAnnulusBe3 == orig.roamAnnulusBe3 &&
              dec.roamIntervalBe7 == orig.roamIntervalBe7 &&
              dec.roamCooldownBeb == orig.roamCooldownBeb &&
              dec.fearBiasBef == orig.fearBiasBef &&
              dec.printFxStepIndex == orig.printFxStepIndex &&
              dec.printFxStepTick == orig.printFxStepTick &&
              dec.printFxStack == orig.printFxStack &&
              dec.colorLutStack == orig.colorLutStack &&
              dec.colorLutPalette == orig.colorLutPalette &&
              dec.printFxWordCff == orig.printFxWordCff &&
              dec.regionDestX == orig.regionDestX && dec.regionDestY == orig.regionDestY &&
              dec.regionDestZ == orig.regionDestZ &&
              dec.suspensionDdf == orig.suspensionDdf &&
              dec.blockDE3 == orig.blockDE3 && dec.regionDe7 == orig.regionDe7 &&
              dec.block963 == orig.block963 &&
              dec.block962 == orig.block962 &&
              dec.inventory == orig.inventory &&
              dec.modeKind == orig.modeKind && dec.modeEffectRef == orig.modeEffectRef &&
              dec.modeAnim == orig.modeAnim && dec.commands == orig.commands &&
              dec.activeCommandIndex == orig.activeCommandIndex &&
              dec.tailExtension.has_value() && *dec.tailExtension == *orig.tailExtension);

        // (c) G03 non-wizard omits name + G04 dead health==0 writes 12-byte corpse block +
        //     G05 modeKind==2 omits mode anim + G06 empty commands + G07 absent tail extension.
        SavedWorldCreature corpse{};
        corpse.creatureId = 19u;
        corpse.speciesId = 10u; // non-wizard
        corpse.health = 0;
        corpse.corpseState = {0x111u, 0x222u, 0x333u};
        corpse.modeKind = 2u;
        corpse.owner = 2;
        corpse.rangedDeadline160 = 0u;
        Bytes corpseBytes;
        check(encodeSavedWorldCreature(corpse, [&](const void* data, std::size_t n) {
            const auto* p = static_cast<const std::uint8_t*>(data);
            corpseBytes.insert(corpseBytes.end(), p, p + n);
            return true;
        }));
        const auto rtCorpse = decodeSavedWorldCreature(corpseBytes);
        check(std::holds_alternative<SavedWorldCreature>(rtCorpse));
        const auto& decCorpse = std::get<SavedWorldCreature>(rtCorpse);
        check(decCorpse.creatureId == 19u && decCorpse.speciesId == 10u &&
              decCorpse.animationFile.empty() && decCorpse.health == 0 &&
              decCorpse.corpseState == corpse.corpseState && decCorpse.modeKind == 2u &&
              decCorpse.rangedDeadline160 == 0u &&
              decCorpse.commands.empty() && !decCorpse.tailExtension.has_value());
    }

    // Semantic extraction of map cells, active portal effects (ET 62), active world objects,
    // and per-region EVT records (records-1148) from a synthetic SavedWorld stream.
    {
        Bytes b;
        b.insert(b.end(), {'R','e','a','l','m','s','\\','M'});
        zero(b, 256 - 8);
        word(b, 1); word(b, 2); word(b, 3); word(b, 4);
        word(b, 0); // resource-registry
        word(b, 249); // counter = g_gameTick
        // map descriptor (0x4c): width=2, height=2, depth=1, cells=4
        word(b, 6); word(b, 2); word(b, 2); word(b, 1); word(b, 4); word(b, 4);
        zero(b, 0x4c - 24);
        // 4 cells (stride 12): cell 0 solid door (kind=50, flags=0x4100), cell 1 opened (kind=0, flags=0),
        // cell 2 unlocked door (kind=50, flags=0x4080), cell 3 air.
        auto pushCell = [&](std::uint16_t kind, std::uint16_t links, std::uint16_t flags) {
            b.push_back(std::uint8_t(kind & 0xffu)); b.push_back(std::uint8_t(kind >> 8));
            zero(b, 6);
            b.push_back(std::uint8_t(links & 0xffu)); b.push_back(std::uint8_t(links >> 8));
            b.push_back(std::uint8_t(flags & 0xffu)); b.push_back(std::uint8_t(flags >> 8));
        };
        pushCell(50, 0x8005, 0x4100);
        pushCell(0, 0x0080, 0x0000);
        pushCell(50, 0x8005, 0x4080);
        pushCell(0, 0x0080, 0x0000);
        word(b, 0);
        zero(b, 16); word(b, 0); // map-list-40-a
        zero(b, 16); word(b, 0); // map-list-40-b
        zero(b, (75+120+120+28+123)*4); word(b, 0); word(b, 0);
        zero(b, 20); zero(b, 16); word(b, 2); // map-list-72: 2 live EventAreas (72 B each)
        auto pushEventArea = [&](std::int32_t x1, std::int32_t y1, std::int32_t z1,
                                 std::int32_t x2, std::int32_t y2, std::int32_t z2,
                                 const char* name) {
            word(b, static_cast<std::uint32_t>(x1));
            word(b, static_cast<std::uint32_t>(y1));
            word(b, static_cast<std::uint32_t>(z1));
            word(b, static_cast<std::uint32_t>(x2));
            word(b, static_cast<std::uint32_t>(y2));
            word(b, static_cast<std::uint32_t>(z2));
            const std::size_t nlen = std::char_traits<char>::length(name);
            for (std::size_t k = 0; k < 48u; ++k)
                b.push_back(k < nlen ? static_cast<std::uint8_t>(name[k]) : 0u);
        };
        pushEventArea(44, 48, 18, 44, 48, 18, "MM00 Hermes Start Talk");
        pushEventArea(98, 97, 2, 3, 4, 5, "Wrapped Seam Box");
        zero(b, 8); word(b, 0); word(b, 0);
        zero(b, 8*4 + 4); // eight-state-slots
        zero(b, 8); word(b, 0); word(b, 0); zero(b, 28*4); word(b, 0);
        // CreatureManager::Save trailing 16 DWORDs: routeBudget(+12), dispCont(+32), cursor(+48), phase20(+52), visPhase(+56), phase90(+60).
        zero(b, 3*4);
        word(b, 51); // routeBudget (+12)
        zero(b, 4*4);
        word(b, 1);  // displacementContinuation (+32)
        zero(b, 3*4);
        word(b, 3);  // cursor (+48)
        word(b, 9);  // phase20 (+52)
        word(b, 14); // visPhase (+56)
        word(b, 69); // phase90 (+60)
        zero(b, 12);
        // missiles (EffectManager): 2 active effects:
        //   0: portal effect (id=126, ET=62 at (81,79,2))
        //   1: ballistic/sphere effect (id=127, ET=3, spell=73, attached anim + extended fields)
        word(b, 2); word(b, 0);
        word(b, 126); word(b, 1);
        word(b, 81); word(b, 79); word(b, 2);
        word(b, 2608); word(b, 2544); word(b, 32);
        word(b, 0); word(b, 62); // effectType = 62 (0x3e portal)
        word(b, 2608); word(b, 2544); word(b, 32);
        zero(b, 0xfc - 12);
        zero(b, 0x38);
        word(b, 0); // attached = 0
        zero(b, 0x9a);
        // effect 1: ET=3 with extended ballistic + attached anim + launch/blast/prevCell
        word(b, 127); word(b, 1);
        word(b, 12); word(b, 14); word(b, 4);
        word(b, 400); word(b, 464); word(b, 64);
        word(b, 0); word(b, 3); // effectType = 3 (Magic Sphere)
        {
            const std::size_t fcBase = b.size();
            zero(b, 0xfc + 0x38);
            auto put32 = [&](std::size_t off, std::uint32_t v) {
                b[off + 0] = std::uint8_t(v & 0xffu);
                b[off + 1] = std::uint8_t((v >> 8) & 0xffu);
                b[off + 2] = std::uint8_t((v >> 16) & 0xffu);
                b[off + 3] = std::uint8_t((v >> 24) & 0xffu);
            };
            put32(fcBase + 0x00, 400); put32(fcBase + 0x04, 464); put32(fcBase + 0x08, 64);
            put32(fcBase + 0x0c, 608); put32(fcBase + 0x10, 512); put32(fcBase + 0x14, 80);
            put32(fcBase + 0x18, 0);   put32(fcBase + 0x1c, 2);   put32(fcBase + 0x20, 73);
            put32(fcBase + 0x24, 1);   put32(fcBase + 0x30, 1);
            put32(fcBase + 0x34, 320); put32(fcBase + 0x38, 416); put32(fcBase + 0x3c, 64);
            put32(fcBase + 0x40, 0x3f800000u); put32(fcBase + 0x44, 0x40000000u); put32(fcBase + 0x48, 0xbf000000u);
            put32(fcBase + 0x4c, 7);
        }
        word(b, 1); // attached = 1
        word(b, 0); // skip(4)
        word(b, 5); word(b, 1); word(b, 0); word(b, 11); // effAnim: id=5, f20=1, f24=0, frameIndex=11
        {
            const std::size_t tBase = b.size();
            zero(b, 0x9a);
            auto put32 = [&](std::size_t off, std::uint32_t v) {
                b[off + 0] = std::uint8_t(v & 0xffu);
                b[off + 1] = std::uint8_t((v >> 8) & 0xffu);
                b[off + 2] = std::uint8_t((v >> 16) & 0xffu);
                b[off + 3] = std::uint8_t((v >> 24) & 0xffu);
            };
            put32(tBase + 0x0e, 4);
            put32(tBase + 0x3a, 180);
            put32(tBase + 0x3e, 25);
            put32(tBase + 0x42, 3);
            put32(tBase + 0x46, 9);
            put32(tBase + 0x4a, 300); put32(tBase + 0x4e, 400); put32(tBase + 0x52, 60);
            put32(tBase + 0x62, 11);  put32(tBase + 0x66, 13);  put32(tBase + 0x6a, 4);
            put32(tBase + 0x6e, 10);  put32(tBase + 0x72, 12);  put32(tBase + 0x76, 4);
        }
        zero(b, 12); zero(b, 16); // missile-lists
        // effects (ObjectManager): 2 active world objects (Mana Sprite 19 + unlocked Chest 50 with payload 99)
        word(b, 2);
        // obj 0: Mana Sprite 19 at (5, 43, 2)
        word(b, 0); word(b, 1);
        word(b, 5); word(b, 43); word(b, 2);
        word(b, 176); word(b, 1392); word(b, 32);
        word(b, 0);
        zero(b, 2);
        word(b, 19);
        word(b, 0xffffffffu); // null anim
        word(b, 0); word(b, 0xffffffffu); word(b, 30); word(b, 0); word(b, 0); word(b, 1); word(b, 0);
        // obj 1: Chest 50 (no anim!) at (8, 8, 3), payload=99, lock=-1
        word(b, 1); word(b, 1);
        word(b, 8); word(b, 8); word(b, 3);
        word(b, 272); word(b, 272); word(b, 48);
        word(b, 0);
        zero(b, 2);
        word(b, 50);
        word(b, 0); word(b, 0xffffffffu); word(b, 99); word(b, 0xffffffffu); word(b, 0); word(b, 1); word(b, 0);
        zero(b, 8);
        zero(b, 104*256);
        // optional-records-660 (RegionManager): 1 region + 0x6878 maintenance tail
        word(b, 1); word(b, 1);
        {
            const std::size_t rBase = b.size();
            zero(b, 660u);
            auto put32 = [&](std::size_t off, std::uint32_t v) {
                b[off + 0] = std::uint8_t(v & 0xffu);
                b[off + 1] = std::uint8_t((v >> 8) & 0xffu);
                b[off + 2] = std::uint8_t((v >> 16) & 0xffu);
                b[off + 3] = std::uint8_t((v >> 24) & 0xffu);
            };
            put32(rBase + 0x004, 1); put32(rBase + 0x008, 1); put32(rBase + 0x00c, 0);
            put32(rBase + 0x20c, 2);
            const std::size_t mBase = b.size();
            zero(b, 0x6878u);
            put32(mBase + 0x001c + 1u * 12u + 0u, 0u); // queue[1].region = 0
            put32(mBase + 0x001c + 1u * 12u + 4u, 1u); // queue[1].mode = 1
            put32(mBase + 0x001c + 1u * 12u + 8u, 5u); // queue[1].priority = 5
            put32(mBase + 0x6838u, 1u); // read
            put32(mBase + 0x683cu, 2u); // write
            put32(mBase + 0x6840u, 0u); // active = 0
            put32(mBase + 0x6870u, 1u); // opening = true
            put32(mBase + 0x6874u, 0u); // closing = false
        }
        // optional-records-6 (MagicMist): 4 columns (2x2 map), column (1,0) active life=37 z=[0,2], phase=13
        word(b, 1); word(b, 4);
        zero(b, 6); // (0,0) inactive
        b.push_back(37); b.push_back(0); b.push_back(2); b.push_back(0); b.push_back(0); b.push_back(0); // (1,0)
        zero(b, 12); // (0,1), (1,1)
        word(b, 13); zero(b, 12);
        zero(b, 100*4);
        // records-1148 (EventManager): 3 events:
        //   E1 completed (state=2)
        //   E2 active prePause (state=1, +0x10 live prePause=5)
        //   E3 active postPause (state=1, rem=-1, +0x10=0, +0x14 prePauseConfig=17, +0x18 live postPause=2200, +0x1c=2250)
        word(b, 0); word(b, 3);
        word(b, 1); word(b, 4); word(b, 2); word(b, 0); word(b, 0); word(b, 0); word(b, 0); word(b, 0); zero(b, 0x47c - 32);
        word(b, 1); word(b, 1); word(b, 1); word(b, 1); word(b, 5); word(b, 5); word(b, 0); word(b, 0); zero(b, 0x47c - 32);
        word(b, 1); word(b, 3); word(b, 1); word(b, 0xffffffffu); word(b, 0); word(b, 17); word(b, 2200); word(b, 2250); zero(b, 0x47c - 32);
        zero(b, 0x19c);
        zero(b, 20); word(b, 0); zero(b, 8);

        const auto res = decodeWorldState(b);
        check(std::holds_alternative<SavedWorld>(res));
        const auto& w = std::get<SavedWorld>(res);
        check(w.counter == 249 && w.mapWidth == 2 && w.mapHeight == 2 && w.mapDepth == 1);
        check(w.hasCreatureScheduler && w.schedulerRouteBudget == 51 &&
              w.schedulerDisplacementContinuation == 1u && w.schedulerCursor == 3u &&
              w.schedulerPhase20 == 9u && w.schedulerVisPhase == 14u &&
              w.schedulerPhase90 == 69u);
        check(w.mapCells.size() == 4 && w.mapCells[0].tileKind == 50 &&
              w.mapCells[0].links == 0x8005 && w.mapCells[0].flags == 0x4100 &&
              w.mapCells[1].tileKind == 0 && w.mapCells[1].links == 0x0080 &&
              w.mapCells[2].flags == 0x4080);
        check(w.mapEventAreas.size() == 2 &&
              w.mapEventAreas[0].name == "MM00 Hermes Start Talk" &&
              w.mapEventAreas[0].x1 == 44 && w.mapEventAreas[0].y1 == 48 && w.mapEventAreas[0].z1 == 18 &&
              w.mapEventAreas[0].x2 == 44 && w.mapEventAreas[0].y2 == 48 && w.mapEventAreas[0].z2 == 18 &&
              w.mapEventAreas[1].name == "Wrapped Seam Box" &&
              w.mapEventAreas[1].x1 == 98 && w.mapEventAreas[1].x2 == 3 &&
              w.mapEventAreas[1].y1 == 97 && w.mapEventAreas[1].y2 == 4);
        check(w.effects.size() == 2 && w.effects[0].effectId == 126 && w.effects[0].effectType == 62 &&
              w.effects[0].tileX == 81 && w.effects[0].tileY == 79 && w.effects[0].tileZ == 2);
        check(w.effects[1].effectId == 127 && w.effects[1].effectType == 3 &&
              w.effects[1].spellId == 73 && w.effects[1].owner == 1 &&
              w.effects[1].dstFineX == 608 && w.effects[1].dstFineY == 512 && w.effects[1].dstFineZ == 80 &&
              w.effects[1].flag5c == 1u && w.effects[1].aux60 == 320 &&
              w.effects[1].originY64 == 416 && w.effects[1].originZ68 == 64 &&
              w.effects[1].velBits6c == std::array<std::uint32_t, 3>{0x3f800000u, 0x40000000u, 0xbf000000u} &&
              w.effects[1].frame78 == 7 &&
              w.effects[1].anim.animId == 5u && w.effects[1].anim.frameIndex == 11u &&
              w.effects[1].accDist1ce == 180 && w.effects[1].remainingTicks == 25 &&
              w.effects[1].aux1da == 9 &&
              w.effects[1].launchOrigin1de == std::array<std::int32_t, 3>{300, 400, 60} &&
              w.effects[1].lastBlast1f6 == std::array<std::int32_t, 3>{11, 13, 4} &&
              w.effects[1].prevCell202 == std::array<std::int32_t, 3>{10, 12, 4});
        check(w.navigationRegions.size() == 1 && w.navigationMaintenance.populated &&
              w.navigationMaintenance.read == 1u && w.navigationMaintenance.write == 2u &&
              w.navigationMaintenance.active == 0 && w.navigationMaintenance.opening &&
              !w.navigationMaintenance.closing && w.navigationMaintenance.queue.size() == 1345u &&
              w.navigationMaintenance.queue[1].region == 0 &&
              w.navigationMaintenance.queue[1].mode == 1 &&
              w.navigationMaintenance.queue[1].priority == 5);
        check(w.magicMistPhase == 13u && w.magicMistColumns.size() == 1 &&
              w.magicMistColumns[0].x == 1u && w.magicMistColumns[0].y == 0u &&
              w.magicMistColumns[0].zMin == 0 && w.magicMistColumns[0].zMax == 2 &&
              w.magicMistColumns[0].life == 37u);
        check(w.worldObjects.size() == 2 &&
              w.worldObjects[0].objectType == 19 && w.worldObjects[0].dataA == 30 &&
              w.worldObjects[1].objectType == 50 && w.worldObjects[1].dataA == 99 &&
              w.worldObjects[1].dataB == -1);
        check(w.events.size() == 3 &&
              w.events[0].eventId == 1 && w.events[0].valid && w.events[0].state == 2 &&
              w.events[1].eventId == 2 && w.events[1].state == 1 &&
              w.events[1].prePause == 5 && w.events[1].postPause == 0 &&
              w.events[2].eventId == 3 && w.events[2].state == 1 &&
              w.events[2].remainingActions == -1 && w.events[2].prePause == 0 &&
              w.events[2].postPause == 2200);

        // Multi-section applySavedWorldLivePatch (worldTick + scheduler + shroud + events + effects + worldObjects).
        auto modEffects = w.effects;
        modEffects[1].remainingTicks = 77;
        auto modObjects = w.worldObjects;
        modObjects[0].active = false;
        auto modShroud = w.mapShroudGrid;
        if (!modShroud.empty()) {
            modShroud[0] = -64;
            if (modShroud.size() > 1u)
                modShroud[1] = 0;
        }
        auto modEvents = w.events;
        modEvents[1].state = 2u;
        modEvents[1].remainingActions = 0;
        modEvents[1].prePause = 0;
        modEvents[1].postPause = 0;
        modEvents[1].artefactTriggerCount = 3;
        modEvents[2].postPause = 123;
        auto modStateSlots = w.stateSlots;
        if (!modStateSlots.empty()) {
            modStateSlots[0].friendly[1] = 1u;
            modStateSlots[0].canView[1] = 1u;
            modStateSlots[0].allianceLocked[1] = 1u;
        }
        std::vector<SavedWorldMagicMistColumn> modMist{
            SavedWorldMagicMistColumn{0u, 1u, 1, 3, 222u},
        };
        SavedWorldLivePatch livePatch{};
        livePatch.worldTick = 1234u;
        if (!modShroud.empty())
            livePatch.mapShroudGrid = &modShroud;
        if (!modStateSlots.empty())
            livePatch.stateSlots = &modStateSlots;
        livePatch.magicMistColumns = &modMist;
        livePatch.magicMistPhase = 29u;
        livePatch.events = &modEvents;
        livePatch.effects = &modEffects;
        livePatch.worldObjects = &modObjects;
        livePatch.creatureScheduler = SavedWorldCreatureSchedulerPatch{2u, 7u, 11u, 19u, true};
        const auto patchedRes = applySavedWorldLivePatch(w, livePatch);
        check(std::holds_alternative<WorldReencodeResult>(patchedRes));
        const auto& pr = std::get<WorldReencodeResult>(patchedRes);
        const auto reparsed = decodeWorldState(pr.worldTail);
        check(std::holds_alternative<SavedWorld>(reparsed));
        const auto& rw = std::get<SavedWorld>(reparsed);
        check(rw.counter == 1234u);
        check(rw.schedulerCursor == 2u && rw.schedulerPhase20 == 7u &&
              rw.schedulerVisPhase == 11u && rw.schedulerPhase90 == 19u);
        check(rw.mapShroudGrid == modShroud);
        if (!modStateSlots.empty()) {
            check(!rw.stateSlots.empty() && rw.stateSlots[0].friendly[1] == 1u &&
                  rw.stateSlots[0].canView[1] == 1u && rw.stateSlots[0].allianceLocked[1] == 1u);
        }
        check(rw.magicMistPhase == 29u && rw.magicMistColumns.size() == 1u &&
              rw.magicMistColumns[0].x == 0u && rw.magicMistColumns[0].y == 1u &&
              rw.magicMistColumns[0].zMin == 1 && rw.magicMistColumns[0].zMax == 3 &&
              rw.magicMistColumns[0].life == 222u);
        check(rw.events.size() == 3u &&
              rw.events[1].state == 2u && rw.events[1].remainingActions == 0 &&
              rw.events[1].prePause == 0 && rw.events[1].artefactTriggerCount == 3 &&
              rw.events[2].state == 1u && rw.events[2].postPause == 123);
        check(rw.effects.size() == 2u && rw.effects[1].remainingTicks == 77);
        check(rw.worldObjects.size() == 1u && rw.worldObjects[0].objectType == 50u);
    }

    // Bidirectional .sav round-trip encoders: encodePackedContainer (all 4 length mod-4
    // remainder cases for both cfgBytes and noCdSave), wizard animationFile NUL terminator
    // (Chaos.exe 0x0052525d), linkedCreatureIds -1 sentinels, and s737 stat weight defaults.
    {
        for (std::size_t rem = 0u; rem < 4u; ++rem) {
            Bytes payload(32u + rem);
            for (std::size_t i = 0u; i < payload.size(); ++i)
                payload[i] = static_cast<std::uint8_t>((i * 37u + 11u) & 0xffu);
            for (auto xform : {ContainerTransform::cfgBytes, ContainerTransform::noCdSave}) {
                const Bytes packed = encodePackedContainer(payload, 0x13579bdfu + std::uint32_t(rem), xform);
                const auto dec = decodePackedContainer(packed, {}, xform);
                check(std::holds_alternative<PackedContainer>(dec));
                check(std::get<PackedContainer>(dec).decoded == payload);
            }
        }
        SavedWorldCreature wiz{};
        wiz.creatureId = 0u;
        wiz.speciesId = 0u;
        wiz.animationFile = "creatures\\wizard1.ani";
        wiz.health = 200;
        Bytes wizBytes;
        check(encodeSavedWorldCreature(wiz, [&](const void* data, std::size_t n) {
            const auto* p = static_cast<const std::uint8_t*>(data);
            wizBytes.insert(wizBytes.end(), p, p + n);
            return true;
        }));
        const std::uint32_t encodedNameLen =
            std::uint32_t(wizBytes[152]) | (std::uint32_t(wizBytes[153]) << 8u) |
            (std::uint32_t(wizBytes[154]) << 16u) | (std::uint32_t(wizBytes[155]) << 24u);
        check(encodedNameLen == wiz.animationFile.size() + 1u);
        check(wizBytes[156u + wiz.animationFile.size()] == 0u);
        const auto rtWiz = decodeSavedWorldCreature(wizBytes);
        check(std::holds_alternative<SavedWorldCreature>(rtWiz));
        const auto& decWiz = std::get<SavedWorldCreature>(rtWiz);
        check(decWiz.animationFile == wiz.animationFile);
        for (std::int32_t lid : decWiz.linkedCreatureIds)
            check(lid == -1);
        check(decWiz.rawS737.has_value());
        for (std::size_t wi = 0u; wi < 9u; ++wi) {
            const std::size_t off = 49u + wi * 4u;
            const std::uint32_t v =
                std::uint32_t((*decWiz.rawS737)[off]) |
                (std::uint32_t((*decWiz.rawS737)[off + 1u]) << 8u) |
                (std::uint32_t((*decWiz.rawS737)[off + 2u]) << 16u) |
                (std::uint32_t((*decWiz.rawS737)[off + 3u]) << 24u);
            check(v == 100u);
        }

        // SavedWorldEffect & SavedWorldObject round-trip encoding (active + inactive + attached anim).
        SavedWorldEffect eff{};
        eff.effectId = 126u;
        eff.active = true;
        eff.effectType = 33u;
        eff.tileX = 14; eff.tileY = 22; eff.tileZ = 4;
        eff.worldX = 448; eff.worldY = 704; eff.worldZ = 64;
        eff.fineX = 464; eff.fineY = 720; eff.fineZ = 64;
        eff.sourceCreatureId = 0; eff.targetCreatureId = -1;
        eff.spellId = 65; eff.owner = 0; eff.armyOwner212 = 0;
        eff.attached = 1u; eff.aniResourceIdx = 7;
        eff.anim = {4u, 0u, 0u, 9u};
        eff.remainingTicks = 240;
        eff.aux1d6 = 12;
        Bytes effBytes;
        check(encodeSavedWorldEffect(eff, [&](const void* data, std::size_t n) {
            const auto* p = static_cast<const std::uint8_t*>(data);
            effBytes.insert(effBytes.end(), p, p + n);
            return true;
        }));
        const auto rtEff = decodeSavedWorldEffect(effBytes);
        check(std::holds_alternative<SavedWorldEffect>(rtEff));
        const auto& decEff = std::get<SavedWorldEffect>(rtEff);
        check(decEff.effectId == 126u && decEff.active && decEff.effectType == 33u &&
              decEff.spellId == 65 && decEff.remainingTicks == 240 &&
              decEff.attached == 1u && decEff.aniResourceIdx == 7 &&
              decEff.anim == eff.anim && decEff.armyOwner212 == 0);

        SavedWorldObject obj{};
        obj.objectId = 5u;
        obj.active = true;
        obj.objectType = 19u;
        obj.tileX = 11; obj.tileY = 18; obj.tileZ = 4;
        obj.worldX = 368; obj.worldY = 592; obj.worldZ = 64;
        obj.anim = {2u, 0u, 0u, 3u};
        obj.dataA = 30; obj.charges = 1;
        Bytes objBytes;
        check(encodeSavedWorldObject(obj, [&](const void* data, std::size_t n) {
            const auto* p = static_cast<const std::uint8_t*>(data);
            objBytes.insert(objBytes.end(), p, p + n);
            return true;
        }));
        const auto rtObj = decodeSavedWorldObject(objBytes);
        check(std::holds_alternative<SavedWorldObject>(rtObj));
        const auto& decObj = std::get<SavedWorldObject>(rtObj);
        check(decObj.objectId == 5u && decObj.active && decObj.objectType == 19u &&
              decObj.dataA == 30 && decObj.charges == 1 && decObj.anim == obj.anim);
    }

    // Native->Wine .sav stress regression:
    //  (a) SavedWorldCreature round-trips marker750 (+0x750), creature spell list
    //      (+0x56c/+0x570/+0x5e8/+0x61c), and 40-byte CreatureHitbox (+0xb97).
    //  (b) applySavedWorldLivePatch writes all 6 u16 MapCell fields (+0x00 tileKind,
    //      +0x02 effectHead, +0x04 creatureId, +0x06 objectId, +0x08 links, +0x0a flags).
    {
        SavedWorldCreature sc{};
        sc.creatureId = 7u;
        sc.active = true;
        sc.speciesId = 23u; // Champion of Chaos
        sc.health = 355;
        sc.maxHealth = 355;
        sc.owner = 0;
        sc.marker750 = 1u;
        sc.printFxWordCff = 45; // Bury/Illusion lifespan (+0xcff)
        sc.lifespan98 = 0;      // random98 (+0x98) must remain independent of lifespan
        sc.hasSpellList = true;
        sc.spellCount56c = 1u;
        sc.selectedSpell570 = 102u;
        sc.currentSpellIdx5e8 = -1;
        sc.castSpell61c = 102u;
        sc.hasHitbox = true;
        sc.hitboxRows = {0x1800u, 0x3C00u, 0x7E00u, 0xFF00u,
                         0xFF00u, 0x7E00u, 0x3C00u, 0x1800u,
                         0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
        sc.hitboxHeight = 3;
        sc.hitboxExtra = 0x12345678u;
        Bytes buf;
        check(encodeSavedWorldCreature(sc, [&](const void* data, std::size_t n) {
            const auto* p = static_cast<const std::uint8_t*>(data);
            buf.insert(buf.end(), p, p + n);
            return true;
        }));
        const auto rt = decodeSavedWorldCreature(buf);
        check(std::holds_alternative<SavedWorldCreature>(rt));
        const auto& dec = std::get<SavedWorldCreature>(rt);
        check(dec.marker750 == 1u && dec.printFxWordCff == 45 && dec.lifespan98 == 0 &&
              dec.hasSpellList && dec.spellCount56c == 1u &&
              dec.selectedSpell570 == 102u && dec.currentSpellIdx5e8 == -1 &&
              dec.castSpell61c == 102u && dec.hasHitbox &&
              dec.hitboxRows == sc.hitboxRows && dec.hitboxHeight == 3 &&
              dec.hitboxExtra == 0x12345678u);

        // MapCell spatial links (+0x02/+0x04/+0x06) + flags10 (+0x0a) live patch round-trip.
        Bytes b = emptyWorld();
        const std::size_t mapHdr = 256u + 16u + 4u + 4u;
        replaceWord(b, mapHdr + 0x04u, 2u); // width
        replaceWord(b, mapHdr + 0x08u, 1u); // height
        replaceWord(b, mapHdr + 0x0cu, 1u); // depth
        replaceWord(b, mapHdr + 0x14u, 2u); // cells
        b.insert(b.begin() + static_cast<std::ptrdiff_t>(mapHdr + 0x4cu), 24u, 0u);
        const auto decW = decodeWorldState(b);
        check(std::holds_alternative<SavedWorld>(decW));
        const auto& sw = std::get<SavedWorld>(decW);
        check(sw.mapCells.size() == 2u);
        std::vector<SavedWorldMapCell> patchedCells = sw.mapCells;
        patchedCells[0].tileKind = 12u;
        patchedCells[0].effectHead = 125u;
        patchedCells[0].creatureId = 3u;
        patchedCells[0].objectId = 7u;
        patchedCells[0].links = 0x0080u;
        patchedCells[0].flags = 0x4001u;
        patchedCells[1].tileKind = 0u;
        patchedCells[1].effectHead = 0xffffu;
        patchedCells[1].creatureId = 0xffffu;
        patchedCells[1].objectId = 0xffffu;
        patchedCells[1].links = 0u;
        patchedCells[1].flags = 0x0002u;
        SavedWorldLivePatch patch{};
        patch.mapCells = &patchedCells;
        const auto reenc = applySavedWorldLivePatch(sw, patch);
        check(std::holds_alternative<WorldReencodeResult>(reenc));
        const auto decAfter = decodeWorldState(std::get<WorldReencodeResult>(reenc).worldTail);
        check(std::holds_alternative<SavedWorld>(decAfter));
        const auto& sw2 = std::get<SavedWorld>(decAfter);
        check(sw2.mapCells.size() == 2u &&
              sw2.mapCells[0].tileKind == 12u && sw2.mapCells[0].effectHead == 125u &&
              sw2.mapCells[0].creatureId == 3u && sw2.mapCells[0].objectId == 7u &&
              sw2.mapCells[0].links == 0x0080u && sw2.mapCells[0].flags == 0x4001u &&
              sw2.mapCells[1].tileKind == 0u && sw2.mapCells[1].effectHead == 0xffffu &&
              sw2.mapCells[1].creatureId == 0xffffu && sw2.mapCells[1].objectId == 0xffffu &&
              sw2.mapCells[1].flags == 0x0002u);
    }

    // Template-free retail .sav synthesis (synthesizeSavedGame + synthesizeSavedWorld):
    // verifies full Version-20 SavedGame -> encodeSavedGame -> noCdSave container ->
    // decodeSavedGame -> decodeSavedCampaign -> decodeSavedWorld round-trip with zero template,
    // including 0x004e1260 1x1/2x2 collision footprints, knownSpells, MapCell references,
    // RegionManager -1 maintenance sentinels, Magic Mist, and EventManager dummy valid=0 record.
    {
        SavedGameSynthesisInput synth{};
        synth.realmName = "Medieval";
        synth.difficulty = 2u;
        synth.battleRegionId = 12u;
        synth.battlePrngSeed = 42106u;
        synth.playerName = "Cornelius";
        synth.playerMaxMana = 325;
        synth.playerMaxHealth = 205;
        synth.playerControlLimit = 25;
        synth.playerMagicResistance = 50;
        synth.playerIntelligence = 45;
        synth.playerTalismans = {3u, 2u, 2u};
        synth.playerIngredients = {0u, 1u, 3u};
        synth.playerUnlockedSpells = {41u, 71u, 74u, 82u};
        synth.scriptCharacters.push_back(SavedScriptCharacter{0u, "Cornelius", 1, 0});
        synth.activeFlags = {3u, 17u};

        auto& sw = synth.world;
        sw.mapPath = "Realms\\Medieval\\Swamp";
        sw.worldTick = 80u;
        sw.mapWidth = 4u;
        sw.mapHeight = 4u;
        sw.mapDepth = 4u;
        sw.waterLevel = 2u;
        sw.mapCells.resize(4u * 4u * 4u);
        sw.mapCells[0].tileKind = 0x228u;
        sw.mapCells[0].effectHead = 0xffffu;
        sw.mapCells[0].creatureId = 0u;
        sw.mapCells[0].objectId = 0xffffu;
        sw.mapCells[0].links = 0x8005u;
        sw.mapCells[0].flags = 0x0001u;
        sw.placesOfPower.push_back({1, 2, 1, 0, 120});
        sw.hasMapObservationIntel = true;
        for (auto& row : sw.mapPopHolders1b0) row.fill(-1);
        for (auto& row : sw.mapPopTimers390) row.fill(sw.worldTick);
        sw.mapPopHolders1b0[0][0] = 1;
        sw.mapPopTimers390[0][0] = 14u;
        sw.mapPopHolders1b0[0][1] = 0;
        sw.mapPopTimers390[0][1] = 3u;
        sw.mapShroudGrid.assign(4u * 4u * 2u, std::int8_t(-127));
        sw.mapShroudGrid[0] = 0;
        sw.mapShroudGrid[5] = -64;
        sw.mapEventAreas.push_back(SavedWorldEventArea{0, 0, 0, 2, 2, 2, "TF Box"});

        SavedWorldStateSlot s0{};
        s0.slot = 0u; s0.isHuman = false; s0.name = "Wandering"; s0.wizardIndex = 1;
        s0.hasDiplomacy = true;
        s0.friendly = {1, 0, 0, 0, 0, 0, 0, 0};
        s0.canView = {1, 0, 0, 0, 0, 0, 0, 0};
        sw.stateSlots.push_back(s0);

        SavedWorldStateSlot s1{};
        s1.slot = 1u; s1.isHuman = true; s1.name = "Cornelius"; s1.wizardIndex = 0;
        s1.hasDiplomacy = true;
        s1.friendly = {0, 1, 0, 0, 0, 0, 0, 0};
        s1.canView = {0, 1, 0, 0, 0, 0, 0, 0};
        sw.stateSlots.push_back(s1);

        SavedWorldCreature wiz{};
        wiz.creatureId = 0u; wiz.active = true; wiz.speciesId = 0u;
        wiz.animationFile = "creatures\\wizard1.ani";
        wiz.tileX = 0; wiz.tileY = 0; wiz.tileZ = 0;
        wiz.worldX = 0; wiz.worldY = 0; wiz.worldZ = 0;
        wiz.health = 205; wiz.maxHealth = 205; wiz.manaFp8 = 51200; wiz.maxMana = 325;
        wiz.owner = 0; wiz.field8e9 = 0xffffffffu; wiz.field8f1 = 25u;
        wiz.knownSpells = {41u, 71u, 74u, 82u};
        wiz.footprintWidth = 1u; wiz.footprintHeight = 4u;
        wiz.primaryAnim = {3u, 0u, 0u, 0u};
        sw.creatures.push_back(wiz);

        SavedWorldCreature gorgon{};
        gorgon.creatureId = 1u; gorgon.active = true; gorgon.speciesId = 18u;
        gorgon.tileX = 2; gorgon.tileY = 2; gorgon.tileZ = 0;
        gorgon.health = 200; gorgon.maxHealth = 200; gorgon.owner = 1;
        gorgon.field8e9 = 0xffffffffu;
        gorgon.knownSpells = {99u};
        gorgon.footprintWidth = 2u; gorgon.footprintHeight = 4u;
        gorgon.primaryAnim = {1u, 0u, 0u, 0u};
        sw.creatures.push_back(gorgon);

        SavedWorldEffect mistTotem{};
        mistTotem.effectId = 0u; mistTotem.active = true; mistTotem.effectType = 33u;
        mistTotem.spellId = 69; mistTotem.tileX = 1; mistTotem.tileY = 1; mistTotem.tileZ = 2;
        mistTotem.remainingTicks = 210; mistTotem.armyOwner212 = 0;
        sw.effects.push_back(mistTotem);

        SavedWorldObject food{};
        food.objectId = 0u; food.active = true; food.objectType = 0u;
        food.tileX = 3; food.tileY = 1; food.tileZ = 0; food.dataA = 40; food.charges = 1;
        sw.worldObjects.push_back(food);

        SavedWorldNavigationRegion nr{};
        nr.state = 1; nr.x = 1; nr.y = 1; nr.z = 0; nr.parameter = 1u;
        sw.navigationRegions.push_back(nr);
        SavedWorldMapSection ms{};
        ms.x0 = 0; ms.y0 = 0; ms.x1 = 4; ms.y1 = 4;
        ms.rotation = 2;
        ms.name = "Realms\\Medieval\\Swamp\\MSsec01.nod";
        ms.sectionId = 1;
        ms.collapseBudget = 512;
        ms.field11c = -1;
        ms.field120 = -1;
        sw.mapSections.push_back(ms);

        sw.magicMistColumns.push_back(SavedWorldMagicMistColumn{2u, 1u, 0, 2, 180u});
        sw.magicMistPhase = 7u;
        sw.creatureScheduler = SavedWorldCreatureSchedulerPatch{1u, 4u, 9u, 15u, true};

        const auto synthRes = synthesizeSavedGame(synth);
        check(std::holds_alternative<SavedGame>(synthRes));
        const auto encSave = encodeSavedGame(std::get<SavedGame>(synthRes));
        check(std::holds_alternative<Bytes>(encSave));
        const Bytes packed = encodePackedContainer(
            std::get<Bytes>(encSave), 0x2468ace0u, ContainerTransform::noCdSave);
        const auto decCont = decodePackedContainer(packed, {}, ContainerTransform::noCdSave);
        check(std::holds_alternative<PackedContainer>(decCont));
        const auto decSave = decodeSavedGame(std::get<PackedContainer>(decCont).decoded);
        check(std::holds_alternative<SavedGame>(decSave));
        const auto& sg = std::get<SavedGame>(decSave);
        SavedCampaignOptions campOpts{};
        campOpts.requireSpellboxConsistency = false;
        const auto decCamp = decodeSavedCampaign(sg, campOpts);
        check(std::holds_alternative<SavedCampaignProgress>(decCamp));
        const auto& cp = std::get<SavedCampaignProgress>(decCamp);
        check(cp.realmName == "Medieval" && cp.difficulty == 2u &&
              cp.activeBattleRegionId == std::optional<std::uint32_t>(12u) &&
              cp.activeBattlePrngSeed == std::optional<std::uint32_t>(42106u) &&
              cp.playerWizard.name == "Cornelius" && cp.playerWizard.maxMana == 325 &&
              cp.scriptState.activeFlags == std::vector<std::uint32_t>({3u, 17u}));

        const auto decWorld = decodeSavedWorld(sg);
        check(std::holds_alternative<SavedWorld>(decWorld));
        const auto& dw = std::get<SavedWorld>(decWorld);
        check(dw.mapPath == "Realms\\Medieval\\Swamp" && dw.counter == 80u &&
              dw.mapWidth == 4u && dw.mapHeight == 4u && dw.mapDepth == 4u);
        check(dw.mapCells.size() == 64u && dw.mapCells[0].tileKind == 0x228u &&
              dw.mapCells[0].creatureId == 0u && dw.mapCells[0].flags == 0x0001u);
        check(dw.mapShroudGrid.size() == 32u && dw.mapShroudGrid[0] == 0 &&
              dw.mapShroudGrid[5] == -64 && dw.mapShroudGrid[1] == -127);
        check(dw.hasMapObservationIntel &&
              dw.mapPopHolders1b0[0][0] == 1 && dw.mapPopTimers390[0][0] == 14u &&
              dw.mapPopHolders1b0[0][1] == 0 && dw.mapPopTimers390[0][1] == 3u &&
              dw.mapPopHolders1b0[1][0] == -1 && dw.mapPopTimers390[1][0] == 80u);
        check(dw.mapEventAreas.size() == 1u && dw.mapEventAreas[0].name == "TF Box");
        check(dw.stateSlots.size() == 2u && !dw.stateSlots[0].isHuman &&
              dw.stateSlots[0].slot == 0u && dw.stateSlots[0].wizardIndex == 1 &&
              dw.stateSlots[1].isHuman && dw.stateSlots[1].slot == 1u &&
              dw.stateSlots[1].name == "Cornelius" && dw.stateSlots[1].wizardIndex == 0);
        // Verify trailing localHumanArmySlot u32 at end of eight-state-slots equals 1.
        bool verifiedHumanTail = false;
        for (const auto& blk : dw.blocks) {
            if (blk.name == "eight-state-slots") {
                const std::size_t toff = blk.offset + blk.size - 4u;
                const std::uint32_t tailSlot =
                    std::uint32_t(dw.raw[toff]) | (std::uint32_t(dw.raw[toff + 1u]) << 8u) |
                    (std::uint32_t(dw.raw[toff + 2u]) << 16u) | (std::uint32_t(dw.raw[toff + 3u]) << 24u);
                check(tailSlot == 1u);
                verifiedHumanTail = true;
            }
        }
        check(verifiedHumanTail);
        check(dw.creatures.size() == 2u);
        check(dw.creatures[0].knownSpells == std::vector<std::uint32_t>({41u, 71u, 74u, 82u}));
        check(dw.creatures[1].knownSpells == std::vector<std::uint32_t>({99u}));
        // Verify 0x004e1260 1x1 and 2x2 collision footprints in s737+645..+688.
        check(dw.creatures[0].rawS737.has_value() && dw.creatures[1].rawS737.has_value());
        const auto& s0_737 = *dw.creatures[0].rawS737;
        const auto& s1_737 = *dw.creatures[1].rawS737;
        const auto u16At = [](const std::array<std::uint8_t, 737>& a, std::size_t off) {
            return std::uint16_t(a[off]) | (std::uint16_t(a[off + 1u]) << 8u);
        };
        const auto u32At = [](const std::array<std::uint8_t, 737>& a, std::size_t off) {
            return std::uint32_t(a[off]) | (std::uint32_t(a[off + 1u]) << 8u) |
                   (std::uint32_t(a[off + 2u]) << 16u) | (std::uint32_t(a[off + 3u]) << 24u);
        };
        check(u16At(s0_737, 645u) == 0x1800u && u16At(s0_737, 645u + 6u) == 0xff00u &&
              u32At(s0_737, 677u) == 4u && u32At(s0_737, 685u) == 8u);
        check(u16At(s1_737, 645u) == 0u && u16At(s1_737, 645u + 4u) == 0x3ffcu &&
              u32At(s1_737, 677u) == 4u && u32At(s1_737, 685u) == 64u);
        check(dw.effects.size() == 1u && dw.effects[0].spellId == 69 && dw.effects[0].remainingTicks == 210);
        check(dw.worldObjects.size() == 1u && dw.worldObjects[0].dataA == 40);
        check(dw.navigationRegions.size() == 1u && dw.navigationMaintenance.populated &&
              dw.navigationMaintenance.active == -1 && dw.navigationMaintenance.queue[0].region == -1);
        // Verify RegionManager stitched section entry at maint + 0x3f28 (CollapseManager 0x0046f880).
        bool verifiedSection = false;
        for (const auto& blk : dw.blocks) {
            if (blk.name == "optional-records-660") {
                const std::size_t secOff = blk.offset + 8u + dw.navigationRegions.size() * 660u + 0x3f28u;
                const auto i32AtRaw = [&](std::size_t off) {
                    return static_cast<std::int32_t>(
                        std::uint32_t(dw.raw[off]) | (std::uint32_t(dw.raw[off + 1u]) << 8u) |
                        (std::uint32_t(dw.raw[off + 2u]) << 16u) | (std::uint32_t(dw.raw[off + 3u]) << 24u));
                };
                check(i32AtRaw(secOff + 0x000u) == 0 && i32AtRaw(secOff + 0x004u) == 0 &&
                      i32AtRaw(secOff + 0x008u) == 4 && i32AtRaw(secOff + 0x00cu) == 4 &&
                      i32AtRaw(secOff + 0x010u) == 2 && i32AtRaw(secOff + 0x114u) == 1 &&
                      i32AtRaw(secOff + 0x118u) == 512 && i32AtRaw(secOff + 0x11cu) == -1 &&
                      i32AtRaw(secOff + 0x120u) == -1);
                verifiedSection = true;
            }
        }
        check(verifiedSection);
        check(dw.magicMistPhase == 7u && dw.magicMistColumns.size() == 1u &&
              dw.magicMistColumns[0].life == 180u);
        // Empty rawEvents emits 1 dummy valid=0 record so Chaos.exe EventManager::Load
        // (0x0056ce57: 0 <= curIdx < eventCount) succeeds cleanly.
        check(dw.events.size() == 1u && !dw.events[0].valid);
        check(dw.schedulerCursor == 1u && dw.schedulerPhase20 == 4u &&
              dw.schedulerVisPhase == 9u && dw.schedulerPhase90 == 15u);
    }

    std::cout<<"world ownership, ranges, truncation, budgets and envelope checks passed\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
