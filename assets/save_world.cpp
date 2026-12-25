#include "save_world.hpp"
#include "persistence_internal.hpp"
#include <limits>
namespace mnm::assets {
namespace {
using namespace persistence_detail;
class Reader {
public:
    Cursor c; const WorldLimits& limits; SavedWorld result;
    std::optional<std::uint32_t> parent;
    std::uint64_t used=0;
    Reader(const Bytes& b,const WorldLimits& l):c{b},limits(l) {
        if(b.size()>l.inputBytes) fail(PersistenceErrorCode::limitExceeded,0,"World input limit exceeded");
        charge(b.size());
    }
    void charge(std::uint64_t n) {if(n>limits.decodedBytes-used) fail(PersistenceErrorCode::limitExceeded,c.p,"World decoded budget exceeded");used+=n;}
    void skip(std::uint64_t n) {if(n>c.b.size()-c.p) fail(PersistenceErrorCode::malformedData,c.p,"Truncated world block");c.p+=static_cast<std::size_t>(n);}
    std::uint32_t word() {return c.u32();}
    std::uint32_t count(std::uint32_t bound=0) {
        const auto n=word(); if(n>(bound?std::min(bound,limits.records):limits.records)) fail(PersistenceErrorCode::limitExceeded,c.p-4,"World count exceeds limit"); return n;
    }
    template<class F> void block(const char* name,F action) {
        if(result.blocks.size()>=limits.blocks) fail(PersistenceErrorCode::limitExceeded,c.p,"World block limit exceeded");
        charge(sizeof(WorldBlock)+std::char_traits<char>::length(name));
        const auto index=static_cast<std::uint32_t>(result.blocks.size());
        result.blocks.push_back({name,c.p,0,parent});auto previous=parent;parent=index;
        action();result.blocks[index].size=c.p-result.blocks[index].offset;parent=previous;
    }
    void fixed(const char* name,std::uint64_t bytes) {block(name,[&]{skip(bytes);});}
    SavedWorldAnimRef animation() {
        SavedWorldAnimRef ref{};
        block("animation",[&]{
            ref.animId=word();
            if(ref.animId!=0xffffffffU) {
                ref.field20=word();
                ref.field24=word();
                ref.frameIndex=word();
            }
        });
        return ref;
    }
    void array(const char* name,std::uint32_t stride) {block(name,[&]{const auto n=count();skip(std::uint64_t(n)*stride);});}
    void stateList(const char* name,std::uint32_t stride) {block(name,[&]{skip(16);const auto n=count();skip(std::uint64_t(n)*stride);});}
    void map() {
        block("map",[&]{const auto header=c.p;fixed("descriptor",0x4c);
            const auto mw=persistence_detail::word(c.b,header+0x04);
            const auto mh=persistence_detail::word(c.b,header+0x08);
            const auto md=persistence_detail::word(c.b,header+0x0c);
            const auto cells=persistence_detail::word(c.b,header+0x14);
            if(cells>limits.records) fail(PersistenceErrorCode::limitExceeded,header+0x14,"World cell count exceeds limit");
            const auto cellsOff=c.p;
            fixed("cells",std::uint64_t(cells)*12);
            result.mapWidth=mw; result.mapHeight=mh; result.mapDepth=md;
            if(cells>0u && mw>0u && mh>0u && md>0u &&
               mw<=cells && mh<=cells && md<=cells &&
               std::uint64_t(mw)*std::uint64_t(mh)<=std::uint64_t(cells) &&
               std::uint64_t(mw)*std::uint64_t(mh)*std::uint64_t(md)==std::uint64_t(cells)) {
                charge(std::uint64_t(cells)*sizeof(SavedWorldMapCell));
                result.mapCells.resize(cells);
                for(std::uint32_t i=0;i<cells;++i) {
                    const std::size_t off=cellsOff+std::size_t(i)*12u;
                    result.mapCells[i].tileKind=static_cast<std::uint16_t>(c.b[off] | (std::uint16_t(c.b[off+1])<<8));
                    result.mapCells[i].flags=static_cast<std::uint16_t>(c.b[off+10] | (std::uint16_t(c.b[off+11])<<8));
                }
            }
            skip(4);stateList("map-list-40-a",40);stateList("map-list-40-b",40);
            fixed("map-arrays",(75+120+120+28+123)*4);array("map-byte-state",1);
            const auto n=count();for(std::uint32_t i=0;i<n;++i) block("map-animation",[&]{skip(4);animation();});
            skip(20);stateList("map-list-72",72);
        });
    }
    std::uint32_t lastCreatureId=0u;
    bool lastCreatureActive=false;
    void creature();
    void missile() {
        block("missile",[&]{
            const auto eid=word();
            if(!word()) return;
            const auto headOff=c.p;
            skip(8*4);
            const auto fcOff=c.p;
            skip(0xfc+0x38);
            const auto attached=word();
            if(attached) {skip(4);animation();}
            skip(0x9a);
            SavedWorldEffect eff{};
            eff.effectId=eid;
            eff.tileX=persistence_detail::signedWord(c.b,headOff+0);
            eff.tileY=persistence_detail::signedWord(c.b,headOff+4);
            eff.tileZ=persistence_detail::signedWord(c.b,headOff+8);
            eff.worldX=persistence_detail::signedWord(c.b,headOff+12);
            eff.worldY=persistence_detail::signedWord(c.b,headOff+16);
            eff.worldZ=persistence_detail::signedWord(c.b,headOff+20);
            eff.effectType=persistence_detail::word(c.b,headOff+28);
            eff.fineX=persistence_detail::signedWord(c.b,fcOff+0);
            eff.fineY=persistence_detail::signedWord(c.b,fcOff+4);
            eff.fineZ=persistence_detail::signedWord(c.b,fcOff+8);
            eff.spellId=persistence_detail::signedWord(c.b,fcOff+0x20);
            result.effects.push_back(eff);
        });
    }
    void effect() {
        block("effect",[&]{
            const auto oid=word();
            if(!word()) return;
            const auto headOff=c.p;
            skip(7*4+2);
            const auto type=word();
            if(type!=0x32 && type!=0x3d) animation();
            const auto tailOff=c.p;
            skip(0x1c);
            SavedWorldObject obj{};
            obj.objectId=oid;
            obj.objectType=type;
            obj.tileX=persistence_detail::signedWord(c.b,headOff+0);
            obj.tileY=persistence_detail::signedWord(c.b,headOff+4);
            obj.tileZ=persistence_detail::signedWord(c.b,headOff+8);
            obj.worldX=persistence_detail::signedWord(c.b,headOff+12);
            obj.worldY=persistence_detail::signedWord(c.b,headOff+16);
            obj.worldZ=persistence_detail::signedWord(c.b,headOff+20);
            obj.facing=persistence_detail::word(c.b,headOff+24);
            obj.linkedEffect=persistence_detail::signedWord(c.b,tailOff+4);
            obj.dataA=persistence_detail::signedWord(c.b,tailOff+8);
            obj.dataB=persistence_detail::signedWord(c.b,tailOff+12);
            obj.dataC=persistence_detail::signedWord(c.b,tailOff+16);
            obj.charges=persistence_detail::signedWord(c.b,tailOff+20);
            obj.dataE=persistence_detail::signedWord(c.b,tailOff+24);
            result.worldObjects.push_back(obj);
        });
    }
    void parse();
};
void Reader::parse() {
    block("world",[&]{
        result.mapPath=fixedString(c.b,c.p,256);charge(result.mapPath.size());fixed("map-path",256);
        for(auto& v:result.globals) v=word();
        array("resource-registry",264);result.counter=word();map();fixed("map-secondary-state",8);
        array("queued-cell-references",4);array("records-40",40);
        block("eight-state-slots",[&]{
            for(unsigned i=0;i<8;++i) {
                block("state-slot",[&]{
                    if(word()) {
                        const auto slotOff=c.p;
                        skip(0x150);
                        SavedWorldStateSlot s;
                        s.slot=i;
                        s.isHuman=persistence_detail::word(c.b,slotOff)!=0u;
                        s.hasDiplomacy=true;
                        for(std::size_t k=0;k<8u;++k) {
                            s.friendly[k]=c.b[slotOff+0x14u+k];
                            s.canView[k]=c.b[slotOff+0x1cu+k];
                            s.allianceLocked[k]=c.b[slotOff+0x24u+k];
                        }
                        s.name=fixedString(c.b,slotOff+0x4c,32);
                        s.wizardIndex=persistence_detail::signedWord(c.b,slotOff+0x14c);
                        result.stateSlots.push_back(std::move(s));
                    }
                });
            }
            skip(4);
        });
        block("creatures",[&]{skip(8);array("creature-header-records",24);const auto n=count();for(std::uint32_t i=0;i<n;++i) creature();
            skip(28*4);array("creature-list",4);skip(16*4);});
        skip(12);
        block("missiles",[&]{const auto n=count();skip(4);for(std::uint32_t i=0;i<n;++i) missile();skip(12);for(unsigned i=0;i<4;++i) array("missile-list",4);});
        block("effects",[&]{const auto n=count();for(std::uint32_t i=0;i<n;++i) effect();skip(8);});
        fixed("104-path-slots",104*256);
        block("optional-records-660",[&]{if(word()) {const auto n=count();skip(std::uint64_t(n)*660);skip(0x6878);}});
        block("optional-records-6",[&]{if(word()) {const auto n=count();skip(std::uint64_t(n)*6);skip(16);}});
        block("100-conditional-slots",[&]{for(unsigned i=0;i<100;++i) block("conditional-slot",[&]{if(word()) skip(12);});});
        block("records-1148",[&]{
            skip(4);
            const auto n=count();
            const auto evBase=c.p;
            skip(std::uint64_t(n)*0x47c);
            result.events.reserve(n);
            for(std::uint32_t i=0;i<n;++i) {
                const std::size_t off=evBase+std::size_t(i)*0x47cu;
                SavedWorldEvent ev{};
                ev.eventId=i+1u;
                ev.valid=persistence_detail::word(c.b,off+0x00)!=0u;
                ev.eventType=persistence_detail::word(c.b,off+0x04);
                ev.state=persistence_detail::word(c.b,off+0x08);
                ev.remainingActions=persistence_detail::signedWord(c.b,off+0x0c);
                ev.prePause=persistence_detail::signedWord(c.b,off+0x10);
                ev.postPause=persistence_detail::signedWord(c.b,off+0x18);
                result.events.push_back(ev);
            }
            skip(0x19c);
        });
        fixed("world-controls",4+8+4+4);
        block("three-resource-slots",[&]{const auto n=count(3);for(std::uint32_t i=0;i<n;++i) block("resource-slot",[&]{const auto length=count();skip(std::uint64_t(length)+1+9);});});
        skip(8);
    });
    if(c.p!=c.b.size()) fail(PersistenceErrorCode::malformedData,c.p,"Unexpected world trailing bytes");
    result.raw=c.b;
}
void Reader::creature() {
    block("creature",[&]{
        const auto cid=word();
        lastCreatureId=cid;
        const auto isActive=word();
        lastCreatureActive=(isActive!=0u);
        if(!isActive) return;
        const auto preOff=c.p;
        skip(140);
        const auto type=word();
        std::string animFile;
        if(type==0 || type==24 || type==25 || type==26) {
            block("creature-name",[&]{
                const auto n=count();
                const auto nameOff=c.p;
                skip(n);
                animFile=fixedString(c.b,nameOff,n);
            });
        }
        const auto primaryAnim=animation();
        const auto facing=static_cast<std::int32_t>(word());
        const auto health=static_cast<std::int32_t>(word());
        const auto manaFp8=static_cast<std::int32_t>(word());
        const auto maxMana=static_cast<std::int32_t>(word());
        std::array<std::uint32_t,3> corpseState{};
        if(!health) {
            corpseState[0]=word();
            corpseState[1]=word();
            corpseState[2]=word();
        }
        skip(48);
        const auto secondaryAnim=animation();
        const auto s28Off=c.p;
        skip(28);
        const auto invOff=c.p;
        fixed("42-creature-entries",42*24);
        const auto b469Off=c.p;
        skip(469);if(c.u8()) (void)animation();
        const auto kind=word();
        skip(4);
        std::uint32_t modeEffectRef=0xffffffffu;
        SavedWorldAnimRef modeAnim{};
        if(kind!=0 && kind!=2) {
            modeEffectRef=word();
            modeAnim=animation();
        }
        skip(25);if(word()) (void)animation();if(word()) (void)animation();if(word()) (void)animation();
        const auto s56Off=c.p;
        skip(56);
        const auto cmdCount=count();
        if(std::uint64_t(cmdCount)*36u>c.b.size()-c.p)
            fail(PersistenceErrorCode::malformedData,c.p,"Truncated creature command list");
        charge(std::uint64_t(cmdCount)*sizeof(SavedWorldCreatureCommand));
        std::vector<SavedWorldCreatureCommand> commands;
        commands.reserve(cmdCount);
        for(std::uint32_t i=0;i<cmdCount;++i) {
            block("creature-command",[&]{
                SavedWorldCreatureCommand cmd{};
                cmd.type=static_cast<std::int32_t>(word());
                cmd.x=static_cast<std::int32_t>(word());
                cmd.y=static_cast<std::int32_t>(word());
                cmd.z=static_cast<std::int32_t>(word());
                cmd.targetCreatureId=static_cast<std::int32_t>(word());
                cmd.arg14=static_cast<std::int32_t>(word());
                cmd.arg18=static_cast<std::int32_t>(word());
                cmd.arg1c=static_cast<std::int32_t>(word());
                cmd.effectIndex=static_cast<std::int32_t>(word());
                commands.push_back(cmd);
            });
        }
        std::int32_t activeCommandIndex=0;
        if(cmdCount) activeCommandIndex=static_cast<std::int32_t>(word());
        skip(737);
        block("creature-word-lists",[&]{skip(8);auto n=count(30);skip(std::uint64_t(n)*4);n=count(30);skip(std::uint64_t(n)*4);skip(4);});
        skip(4);
        std::optional<std::array<std::uint32_t,51>> tailExtension;
        if(word()) {
            std::array<std::uint32_t,51> ext{};
            for(auto& w : ext) w=word();
            tailExtension=ext;
        }
        skip(129);

        SavedWorldCreature rec;
        rec.creatureId=cid;
        rec.active=true;
        rec.speciesId=type;
        rec.animationFile=std::move(animFile);
        rec.tileX=persistence_detail::signedWord(c.b,preOff+0);
        rec.tileY=persistence_detail::signedWord(c.b,preOff+4);
        rec.tileZ=persistence_detail::signedWord(c.b,preOff+8);
        rec.worldX=persistence_detail::signedWord(c.b,preOff+12);
        rec.worldY=persistence_detail::signedWord(c.b,preOff+16);
        rec.worldZ=persistence_detail::signedWord(c.b,preOff+20);
        rec.facing=facing;
        rec.health=health;
        rec.corpseState=corpseState;
        rec.maxHealth=persistence_detail::signedWord(c.b,s56Off+0);
        rec.manaFp8=manaFp8;
        rec.maxMana=maxMana;
        rec.aiControlled=persistence_detail::signedWord(c.b,s28Off+0)!=0;
        rec.owner=persistence_detail::signedWord(c.b,s28Off+20);
        const auto linked=persistence_detail::signedWord(c.b,preOff+15*4);
        rec.summonerId=linked?persistence_detail::signedWord(c.b,preOff+16*4):-1;
        // Exact Chaos.exe Creature::Save (0x00524df0) status timer offsets:
        rec.mitigation90=persistence_detail::word(c.b,preOff+116u);
        rec.status744=persistence_detail::word(c.b,b469Off+381u);
        rec.status748=persistence_detail::word(c.b,b469Off+385u);
        rec.status74c=persistence_detail::word(c.b,b469Off+389u);
        rec.status778=persistence_detail::word(c.b,b469Off+433u);
        rec.status77c=persistence_detail::word(c.b,b469Off+437u);
        rec.status780=persistence_detail::word(c.b,b469Off+441u);
        rec.status78c=persistence_detail::word(c.b,b469Off+453u);
        rec.status790=persistence_detail::word(c.b,b469Off+457u);
        rec.primaryAnim=primaryAnim;
        rec.secondaryAnim=secondaryAnim;
        for(std::uint32_t slotIdx=0u;slotIdx<42u;++slotIdx) {
            const std::size_t off=invOff+std::size_t(slotIdx)*24u;
            const std::uint32_t available=persistence_detail::word(c.b,off+20u);
            if(available==0u) continue;
            SavedWorldInventoryItem item{};
            item.slotIndex=slotIdx;
            item.objectType=persistence_detail::word(c.b,off+0u);
            item.magnitude=persistence_detail::word(c.b,off+4u);
            item.field08=persistence_detail::word(c.b,off+8u);
            item.field0c=persistence_detail::word(c.b,off+12u);
            item.charges=persistence_detail::word(c.b,off+16u);
            item.available=available;
            rec.inventory.push_back(item);
        }
        rec.modeKind=kind;
        rec.modeEffectRef=modeEffectRef;
        rec.modeAnim=modeAnim;
        rec.commands=std::move(commands);
        rec.activeCommandIndex=activeCommandIndex;
        rec.tailExtension=tailExtension;
        result.creatures.push_back(std::move(rec));
    });
}
}
PersistenceResult<SavedWorld> decodeWorldState(const Bytes& b,const WorldLimits& limits) {
    return persistence_detail::guarded<SavedWorld>([&]{Reader reader(b,limits);reader.parse();return std::move(reader.result);});
}
PersistenceResult<SavedWorld> loadWorldState(AssetFile& file,const WorldLimits& limits) {
    if(limits.inputBytes>std::uint64_t(std::numeric_limits<std::int64_t>::max())) return PersistenceError{PersistenceErrorCode::limitExceeded,0,"World input limit exceeds file API range",std::nullopt};
    auto bytes=readWhole(file,static_cast<std::int64_t>(limits.inputBytes));
    if(auto* e=std::get_if<Error>(&bytes)) return PersistenceError{e->code==ErrorCode::limitExceeded?PersistenceErrorCode::limitExceeded:PersistenceErrorCode::assetInput,0,e->detail,*e};
    return decodeWorldState(std::get<Bytes>(bytes),limits);
}
PersistenceResult<SavedWorld> decodeSavedWorld(const SavedGame& save,const WorldLimits& limits) {
    if(save.worldMarker!=0x17) return PersistenceError{PersistenceErrorCode::malformedData,0,"Save has no world section",std::nullopt};
    return decodeWorldState(save.worldTail,limits);
}

bool pe32PrepareCreatureLoadSelection(
    Pe32CreatureLoadSlotState& slot,
    const std::function<void()>& onHudRefresh) {
    // Exact Chaos.exe 0x00527321 (G01): cmp [ebp+0x68], 0; je 0x00527362.
    bool clearedPrimary = false;
    if (slot.primarySelected) {
        slot.primarySelected = false;
        if (slot.selectedCount > 0u)
            --slot.selectedCount;
        slot.hudRefreshed = true;
        if (onHudRefresh)
            onHudRefresh();
        clearedPrimary = true;
    }
    if (slot.secondarySelected) {
        slot.secondarySelected = false;
        slot.hudRefreshed = true;
        if (onHudRefresh && !clearedPrimary)
            onHudRefresh();
    }
    return clearedPrimary;
}

bool pe32EnsureCreatureSpeciesAniLoaded(
    std::uint32_t speciesId,
    std::uint32_t& loadedAniMask,
    const std::function<bool(std::uint32_t)>& loadAniBank) {
    // Exact Chaos.exe 0x00527898 (G04): test [species*stride+0x6dbf00], edx; jne 0x005278df.
    if (speciesId >= 32u)
        return false;
    const std::uint32_t bit = (1u << speciesId);
    if ((loadedAniMask & bit) != 0u)
        return true;
    if (!loadAniBank || !loadAniBank(speciesId))
        return false;
    loadedAniMask |= bit;
    return true;
}

bool encodeSavedWorldCreature(
    const SavedWorldCreature& creature,
    const std::function<bool(const void*, std::size_t)>& writeChecked,
    bool active) {
    if (!writeChecked)
        return false;
    auto writeU32 = [&](std::uint32_t v) -> bool {
        const std::uint8_t le[4] = {
            static_cast<std::uint8_t>(v & 0xffu),
            static_cast<std::uint8_t>((v >> 8) & 0xffu),
            static_cast<std::uint8_t>((v >> 16) & 0xffu),
            static_cast<std::uint8_t>((v >> 24) & 0xffu),
        };
        return writeChecked(le, 4u);
    };
    auto writeZeros = [&](std::size_t count) -> bool {
        if (count == 0u)
            return true;
        std::vector<std::uint8_t> zeros(count, 0u);
        return writeChecked(zeros.data(), zeros.size());
    };
    auto writeAnim = [&](const SavedWorldAnimRef& ref) -> bool {
        if (!ref.present())
            return writeU32(0xffffffffu);
        return writeU32(ref.animId) && writeU32(ref.field20) &&
               writeU32(ref.field24) && writeU32(ref.frameIndex);
    };
    const bool effectiveActive = active && creature.active;
    // Exact Chaos.exe 0x00524e16 (G01) & 0x00524e56 (G02):
    // check fwrite(entryId) == 1, then active (+0x04); inactive record terminates at 8 bytes.
    if (!writeU32(creature.creatureId))
        return false;
    if (!writeU32(effectiveActive ? 1u : 0u))
        return false;
    if (!effectiveActive)
        return true;

    // 140-byte pre-block (tileX/Y/Z, worldX/Y/Z, ..., summoner link at +15*4 / +16*4).
    std::vector<std::uint8_t> pre(140u, 0u);
    auto putI32 = [](std::vector<std::uint8_t>& buf, std::size_t off, std::int32_t v) {
        const auto u = static_cast<std::uint32_t>(v);
        buf[off + 0] = static_cast<std::uint8_t>(u & 0xffu);
        buf[off + 1] = static_cast<std::uint8_t>((u >> 8) & 0xffu);
        buf[off + 2] = static_cast<std::uint8_t>((u >> 16) & 0xffu);
        buf[off + 3] = static_cast<std::uint8_t>((u >> 24) & 0xffu);
    };
    putI32(pre, 0u, creature.tileX);
    putI32(pre, 4u, creature.tileY);
    putI32(pre, 8u, creature.tileZ);
    putI32(pre, 12u, creature.worldX);
    putI32(pre, 16u, creature.worldY);
    putI32(pre, 20u, creature.worldZ);
    if (creature.summonerId >= 0) {
        putI32(pre, 15u * 4u, 1);
        putI32(pre, 16u * 4u, creature.summonerId);
    }
    putI32(pre, 116u, static_cast<std::int32_t>(creature.mitigation90));
    if (!writeChecked(pre.data(), pre.size()))
        return false;

    if (!writeU32(creature.speciesId))
        return false;
    // Exact Chaos.exe 0x00525238 (G03): wizard species {0, 24, 25, 26} write length + name bytes.
    const bool isWizard = (creature.speciesId == 0u || creature.speciesId == 24u ||
                           creature.speciesId == 25u || creature.speciesId == 26u);
    if (isWizard) {
        if (!writeU32(static_cast<std::uint32_t>(creature.animationFile.size())))
            return false;
        if (!creature.animationFile.empty() &&
            !writeChecked(creature.animationFile.data(), creature.animationFile.size()))
            return false;
    }
    if (!writeAnim(creature.primaryAnim))
        return false;
    if (!writeU32(static_cast<std::uint32_t>(creature.facing)))
        return false;
    if (!writeU32(static_cast<std::uint32_t>(creature.health)))
        return false;
    if (!writeU32(static_cast<std::uint32_t>(creature.manaFp8)))
        return false;
    if (!writeU32(static_cast<std::uint32_t>(creature.maxMana)))
        return false;
    // Exact Chaos.exe 0x00525390 (G04): dead creature (health == 0) writes 12-byte corpse block (+0xf0/+0xf4/+0x690).
    if (creature.health == 0) {
        for (std::uint32_t cw : creature.corpseState) {
            if (!writeU32(cw))
                return false;
        }
    }
    if (!writeZeros(48u))
        return false;
    if (!writeAnim(creature.secondaryAnim))
        return false;
    // 28-byte s28 block (aiControlled at +0, owner at +20).
    std::vector<std::uint8_t> s28(28u, 0u);
    putI32(s28, 0u, creature.aiControlled ? 1 : 0);
    putI32(s28, 20u, creature.owner);
    if (!writeChecked(s28.data(), s28.size()))
        return false;
    // Exact Chaos.exe 0x00525788: 42 * 24-byte carried inventory array (+0x17c).
    std::vector<std::uint8_t> invBuf(42u * 24u, 0u);
    for (const auto& item : creature.inventory) {
        if (item.slotIndex >= 42u || item.available == 0u)
            continue;
        const std::size_t off = std::size_t(item.slotIndex) * 24u;
        putI32(invBuf, off + 0u, static_cast<std::int32_t>(item.objectType));
        putI32(invBuf, off + 4u, static_cast<std::int32_t>(item.magnitude));
        putI32(invBuf, off + 8u, static_cast<std::int32_t>(item.field08));
        putI32(invBuf, off + 12u, static_cast<std::int32_t>(item.field0c));
        putI32(invBuf, off + 16u, static_cast<std::int32_t>(item.charges));
        putI32(invBuf, off + 20u, static_cast<std::int32_t>(item.available));
    }
    if (!writeChecked(invBuf.data(), invBuf.size()))
        return false;
    // 469 bytes (including status timers at +381..+460) + u8(0) + modeKind (+0x7cd) + 4 bytes.
    std::vector<std::uint8_t> b469(469u + 1u, 0u);
    putI32(b469, 381u, static_cast<std::int32_t>(creature.status744));
    putI32(b469, 385u, static_cast<std::int32_t>(creature.status748));
    putI32(b469, 389u, static_cast<std::int32_t>(creature.status74c));
    putI32(b469, 433u, static_cast<std::int32_t>(creature.status778));
    putI32(b469, 437u, static_cast<std::int32_t>(creature.status77c));
    putI32(b469, 441u, static_cast<std::int32_t>(creature.status780));
    putI32(b469, 453u, static_cast<std::int32_t>(creature.status78c));
    putI32(b469, 457u, static_cast<std::int32_t>(creature.status790));
    if (!writeChecked(b469.data(), b469.size()))
        return false;
    if (!writeU32(creature.modeKind))
        return false;
    if (!writeZeros(4u))
        return false;
    // Exact Chaos.exe 0x00526430 (G05): kind != 0 && kind != 2 writes 4-byte effect ref + Anim::Save.
    if (creature.modeKind != 0u && creature.modeKind != 2u) {
        if (!writeU32(creature.modeEffectRef))
            return false;
        if (!writeAnim(creature.modeAnim))
            return false;
    }
    // 25 bytes + 3 optional animation flags (0).
    if (!writeZeros(25u + 12u))
        return false;
    // 56-byte s56 block (maxHealth at +0).
    std::vector<std::uint8_t> s56(56u, 0u);
    putI32(s56, 0u, creature.maxHealth);
    if (!writeChecked(s56.data(), s56.size()))
        return false;
    // Exact Chaos.exe 0x0052696f (G06): command count + N*36-byte Command::Save (0x0052c9d0) + active cursor.
    if (!writeU32(static_cast<std::uint32_t>(creature.commands.size())))
        return false;
    if (!creature.commands.empty()) {
        for (const auto& cmd : creature.commands) {
            if (!writeU32(static_cast<std::uint32_t>(cmd.type)) ||
                !writeU32(static_cast<std::uint32_t>(cmd.x)) ||
                !writeU32(static_cast<std::uint32_t>(cmd.y)) ||
                !writeU32(static_cast<std::uint32_t>(cmd.z)) ||
                !writeU32(static_cast<std::uint32_t>(cmd.targetCreatureId)) ||
                !writeU32(static_cast<std::uint32_t>(cmd.arg14)) ||
                !writeU32(static_cast<std::uint32_t>(cmd.arg18)) ||
                !writeU32(static_cast<std::uint32_t>(cmd.arg1c)) ||
                !writeU32(static_cast<std::uint32_t>(cmd.effectIndex))) {
                return false;
            }
        }
        if (!writeU32(static_cast<std::uint32_t>(creature.activeCommandIndex)))
            return false;
    }
    // 737 bytes + word-lists(8 + 0 + 0 + 4) + 4 bytes.
    if (!writeZeros(737u + 8u + 4u + 4u + 4u + 4u))
        return false;
    // Exact Chaos.exe 0x005270ab (G07): optional 204-byte tail extension (50 DWORDs + 1 trailing DWORD).
    if (creature.tailExtension) {
        if (!writeU32(1u))
            return false;
        for (std::uint32_t w : *creature.tailExtension) {
            if (!writeU32(w))
                return false;
        }
    } else {
        if (!writeU32(0u))
            return false;
    }
    if (!writeZeros(129u))
        return false;
    return true;
}

PersistenceResult<SavedWorldCreature> decodeSavedWorldCreature(
    const Bytes& bytes, const WorldLimits& limits) {
    return persistence_detail::guarded<SavedWorldCreature>([&] {
        Reader reader(bytes, limits);
        reader.creature();
        if (reader.c.p != reader.c.b.size())
            fail(PersistenceErrorCode::malformedData, reader.c.p,
                 "Unexpected trailing bytes in creature record");
        if (reader.result.creatures.empty()) {
            SavedWorldCreature inactive{};
            inactive.creatureId = reader.lastCreatureId;
            inactive.active = reader.lastCreatureActive;
            return inactive;
        }
        return std::move(reader.result.creatures.front());
    });
}
}
