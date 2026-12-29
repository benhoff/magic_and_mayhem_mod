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
                    result.mapCells[i].effectHead=static_cast<std::uint16_t>(c.b[off+2] | (std::uint16_t(c.b[off+3])<<8));
                    result.mapCells[i].creatureId=static_cast<std::uint16_t>(c.b[off+4] | (std::uint16_t(c.b[off+5])<<8));
                    result.mapCells[i].objectId=static_cast<std::uint16_t>(c.b[off+6] | (std::uint16_t(c.b[off+7])<<8));
                    result.mapCells[i].links=static_cast<std::uint16_t>(c.b[off+8] | (std::uint16_t(c.b[off+9])<<8));
                    result.mapCells[i].flags=static_cast<std::uint16_t>(c.b[off+10] | (std::uint16_t(c.b[off+11])<<8));
                }
            }
            skip(4);stateList("map-list-40-a",40);
            block("map-list-40-b",[&]{
                skip(16);
                const auto n=count();
                const auto baseOff=c.p;
                skip(std::uint64_t(n)*40u);
                if(n>0u && n<=4096u) {
                    charge(std::uint64_t(n)*sizeof(std::array<std::int32_t,3>));
                    result.manaSpriteRespawnCells.reserve(n);
                    for(std::uint32_t i=0u;i<n;++i) {
                        const std::size_t off=baseOff+std::size_t(i)*40u;
                        result.manaSpriteRespawnCells.push_back({
                            persistence_detail::signedWord(c.b,off+0u),
                            persistence_detail::signedWord(c.b,off+4u),
                            persistence_detail::signedWord(c.b,off+8u)});
                    }
                }
            });
            const auto mapArraysOff=c.p;
            fixed("map-arrays",(75+120+120+28+123)*4);
            // Exact Chaos.exe Map::Load (0x00501fa0..0x00501fd8):
            // 75 DWORDs PoP records, then 120 int32s Map+0x1b0 (holders[15][8]),
            // then 120 uint32s Map+0x390 (ticksSinceSeen[15][8]).
            result.hasMapObservationIntel=true;
            for(std::size_t p=0u;p<15u;++p) {
                for(std::size_t o=0u;o<8u;++o) {
                    const std::size_t idx=p*8u+o;
                    result.mapPopHolders1b0[p][o]=
                        persistence_detail::signedWord(c.b,mapArraysOff+(75u+idx)*4u);
                    result.mapPopTimers390[p][o]=
                        persistence_detail::word(c.b,mapArraysOff+(75u+120u+idx)*4u);
                }
            }
            block("map-byte-state",[&]{
                const auto n=count();
                const auto off=c.p;
                skip(n);
                if(n>0u) {
                    charge(n);
                    result.mapShroudGrid.resize(n);
                    for(std::uint32_t i=0;i<n;++i)
                        result.mapShroudGrid[i]=static_cast<std::int8_t>(c.b[off+i]);
                }
            });
            const auto n=count();for(std::uint32_t i=0;i<n;++i) block("map-animation",[&]{skip(4);animation();});
            const auto mapTailOff=c.p;
            skip(20);
            result.hasManaSpriteState=true;
            result.activeManaSpriteCount=persistence_detail::word(c.b,mapTailOff+8u);
            block("map-list-72",[&]{
                skip(16);
                const auto areaCount=count();
                const auto areaBase=c.p;
                skip(std::uint64_t(areaCount)*72u);
                if(areaCount>0u) {
                    charge(std::uint64_t(areaCount)*sizeof(SavedWorldEventArea));
                    result.mapEventAreas.reserve(areaCount);
                    for(std::uint32_t i=0;i<areaCount;++i) {
                        const std::size_t off=areaBase+std::size_t(i)*72u;
                        SavedWorldEventArea ea{};
                        ea.x1=persistence_detail::signedWord(c.b,off+0u);
                        ea.y1=persistence_detail::signedWord(c.b,off+4u);
                        ea.z1=persistence_detail::signedWord(c.b,off+8u);
                        ea.x2=persistence_detail::signedWord(c.b,off+12u);
                        ea.y2=persistence_detail::signedWord(c.b,off+16u);
                        ea.z2=persistence_detail::signedWord(c.b,off+20u);
                        ea.name=fixedString(c.b,off+24u,48u);
                        result.mapEventAreas.push_back(std::move(ea));
                    }
                }
            });
        });
    }
    std::uint32_t lastCreatureId=0u;
    bool lastCreatureActive=false;
    std::uint32_t lastEffectId=0u;
    bool lastEffectActive=false;
    std::uint32_t lastObjectId=0u;
    bool lastObjectActive=false;
    void creature();
    void missile() {
        block("missile",[&]{
            const auto eid=word();
            lastEffectId=eid;
            const auto isActive=word();
            lastEffectActive=(isActive!=0u);
            if(!isActive) return;
            const auto headOff=c.p;
            skip(8*4);
            const auto fcOff=c.p;
            skip(0xfc+0x38);
            const auto attached=word();
            std::int32_t aniResourceIdx=-1;
            SavedWorldAnimRef effAnim{};
            if(attached) {aniResourceIdx=static_cast<std::int32_t>(word());effAnim=animation();}
            const auto tail9aOff=c.p;
            skip(0x9a);
            SavedWorldEffect eff{};
            eff.effectId=eid;
            eff.active=true;
            eff.tileX=persistence_detail::signedWord(c.b,headOff+0);
            eff.tileY=persistence_detail::signedWord(c.b,headOff+4);
            eff.tileZ=persistence_detail::signedWord(c.b,headOff+8);
            eff.worldX=persistence_detail::signedWord(c.b,headOff+12);
            eff.worldY=persistence_detail::signedWord(c.b,headOff+16);
            eff.worldZ=persistence_detail::signedWord(c.b,headOff+20);
            eff.field20=persistence_detail::word(c.b,headOff+24);
            eff.effectType=persistence_detail::word(c.b,headOff+28);
            eff.fineX=persistence_detail::signedWord(c.b,fcOff+0);
            eff.fineY=persistence_detail::signedWord(c.b,fcOff+4);
            eff.fineZ=persistence_detail::signedWord(c.b,fcOff+8);
            eff.dstFineX=persistence_detail::signedWord(c.b,fcOff+0x0c);
            eff.dstFineY=persistence_detail::signedWord(c.b,fcOff+0x10);
            eff.dstFineZ=persistence_detail::signedWord(c.b,fcOff+0x14);
            eff.sourceCreatureId=persistence_detail::signedWord(c.b,fcOff+0x18);
            eff.targetCreatureId=persistence_detail::signedWord(c.b,fcOff+0x1c);
            eff.spellId=persistence_detail::signedWord(c.b,fcOff+0x20);
            eff.owner=persistence_detail::signedWord(c.b,fcOff+0x24);
            eff.aux58=persistence_detail::signedWord(c.b,fcOff+0x2c);
            eff.tileKind58=persistence_detail::word(c.b,fcOff+0x2c);
            eff.flag5c=persistence_detail::word(c.b,fcOff+0x30);
            eff.aux60=persistence_detail::signedWord(c.b,fcOff+0x34);
            eff.originY64=persistence_detail::signedWord(c.b,fcOff+0x38);
            eff.originZ68=persistence_detail::signedWord(c.b,fcOff+0x3c);
            eff.velBits6c={
                persistence_detail::word(c.b,fcOff+0x40),
                persistence_detail::word(c.b,fcOff+0x44),
                persistence_detail::word(c.b,fcOff+0x48)};
            eff.frame78=persistence_detail::signedWord(c.b,fcOff+0x4c);
            for(std::size_t ti=0u;ti<14u;++ti) {
                eff.trajectory128[ti]=persistence_detail::word(c.b,fcOff+0xfcu+ti*4u);
                if(eff.trajectory128[ti]!=0u) eff.hasTrajectory128=true;
            }
            eff.attached=attached;
            eff.aniResourceIdx=aniResourceIdx;
            eff.anim=effAnim;
            eff.effectTableIdx190=persistence_detail::signedWord(c.b,tail9aOff+0x00);
            eff.mapCellOrdinal194=persistence_detail::signedWord(c.b,tail9aOff+0x04);
            eff.linkedObjId198=persistence_detail::signedWord(c.b,tail9aOff+0x08);
            eff.field1a0=static_cast<std::uint16_t>(
                std::uint16_t(c.b[tail9aOff+0x0c]) |
                (std::uint16_t(c.b[tail9aOff+0x0d]) << 8u));
            eff.aux1a2=persistence_detail::signedWord(c.b,tail9aOff+0x0e);
            eff.accDist1ce=persistence_detail::signedWord(c.b,tail9aOff+0x3a);
            eff.remainingTicks=persistence_detail::signedWord(c.b,tail9aOff+0x3e);
            eff.aux1d6=persistence_detail::signedWord(c.b,tail9aOff+0x42);
            eff.aux1da=persistence_detail::signedWord(c.b,tail9aOff+0x46);
            eff.launchOrigin1de={
                persistence_detail::signedWord(c.b,tail9aOff+0x4a),
                persistence_detail::signedWord(c.b,tail9aOff+0x4e),
                persistence_detail::signedWord(c.b,tail9aOff+0x52)};
            eff.lastBlast1f6={
                persistence_detail::signedWord(c.b,tail9aOff+0x62),
                persistence_detail::signedWord(c.b,tail9aOff+0x66),
                persistence_detail::signedWord(c.b,tail9aOff+0x6a)};
            eff.prevCell202={
                persistence_detail::signedWord(c.b,tail9aOff+0x6e),
                persistence_detail::signedWord(c.b,tail9aOff+0x72),
                persistence_detail::signedWord(c.b,tail9aOff+0x76)};
            eff.armyOwner212=persistence_detail::signedWord(c.b,tail9aOff+0x7e);
            eff.gravityArmed222=persistence_detail::word(c.b,tail9aOff+0x8e);
            eff.fallSpeed226=persistence_detail::word(c.b,tail9aOff+0x92);
            {
                std::array<std::uint8_t,308> b{};
                std::copy_n(c.b.begin()+static_cast<std::ptrdiff_t>(fcOff),308u,b.begin());
                eff.rawFc=b;
            }
            {
                std::array<std::uint8_t,0x9a> b{};
                std::copy_n(c.b.begin()+static_cast<std::ptrdiff_t>(tail9aOff),0x9au,b.begin());
                eff.rawTail9a=b;
            }
            result.effects.push_back(eff);
        });
    }
    void effect() {
        block("effect",[&]{
            const auto oid=word();
            lastObjectId=oid;
            const auto isActive=word();
            lastObjectActive=(isActive!=0u);
            if(!isActive) return;
            const auto headOff=c.p;
            skip(7*4+2);
            const auto type=word();
            SavedWorldAnimRef objAnim{};
            if(type!=0x32 && type!=0x3d) objAnim=animation();
            const auto tailOff=c.p;
            skip(0x1c);
            SavedWorldObject obj{};
            obj.objectId=oid;
            obj.active=true;
            obj.objectType=type;
            obj.tileX=persistence_detail::signedWord(c.b,headOff+0);
            obj.tileY=persistence_detail::signedWord(c.b,headOff+4);
            obj.tileZ=persistence_detail::signedWord(c.b,headOff+8);
            obj.worldX=persistence_detail::signedWord(c.b,headOff+12);
            obj.worldY=persistence_detail::signedWord(c.b,headOff+16);
            obj.worldZ=persistence_detail::signedWord(c.b,headOff+20);
            obj.facing=persistence_detail::word(c.b,headOff+24);
            obj.field28=static_cast<std::uint16_t>(
                std::uint16_t(c.b[headOff+28]) |
                (std::uint16_t(c.b[headOff+29]) << 8u));
            obj.field62=persistence_detail::word(c.b,tailOff+0);
            obj.linkedEffect=persistence_detail::signedWord(c.b,tailOff+4);
            obj.dataA=persistence_detail::signedWord(c.b,tailOff+8);
            obj.dataB=persistence_detail::signedWord(c.b,tailOff+12);
            obj.dataC=persistence_detail::signedWord(c.b,tailOff+16);
            obj.charges=persistence_detail::signedWord(c.b,tailOff+20);
            obj.dataE=persistence_detail::signedWord(c.b,tailOff+24);
            obj.anim=objAnim;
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
        array("queued-cell-references",4);
        block("records-40",[&]{
            const auto n=count();
            const auto baseOff=c.p;
            skip(std::uint64_t(n)*40u);
            if(n>0u && n<=1024u) {
                charge(std::uint64_t(n)*sizeof(SavedWorldLightningSegment));
                result.lightningSegments.reserve(n);
                for(std::uint32_t i=0u;i<n;++i) {
                    const std::size_t off=baseOff+std::size_t(i)*40u;
                    SavedWorldLightningSegment seg{};
                    seg.x0=persistence_detail::signedWord(c.b,off+0x00u);
                    seg.y0=persistence_detail::signedWord(c.b,off+0x04u);
                    seg.z0=persistence_detail::signedWord(c.b,off+0x08u);
                    seg.x1=persistence_detail::signedWord(c.b,off+0x0cu);
                    seg.y1=persistence_detail::signedWord(c.b,off+0x10u);
                    seg.z1=persistence_detail::signedWord(c.b,off+0x14u);
                    seg.remainingTicks=persistence_detail::signedWord(c.b,off+0x18u);
                    seg.style=persistence_detail::signedWord(c.b,off+0x1cu);
                    seg.param20=persistence_detail::signedWord(c.b,off+0x20u);
                    seg.param24=persistence_detail::signedWord(c.b,off+0x24u);
                    result.lightningSegments.push_back(seg);
                }
            }
        });
        block("eight-state-slots",[&]{
            for(unsigned i=0;i<8;++i) {
                block("state-slot",[&]{
                    if(word()) {
                        const auto slotOff=c.p;
                        skip(0x150);
                        SavedWorldStateSlot s;
                        s.slot=i;
                        s.isHuman=persistence_detail::word(c.b,slotOff)!=0u;
                        s.commanderId=persistence_detail::signedWord(c.b,slotOff+0x08u);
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
            skip(28*4);array("creature-list",4);
            const auto schedOff=c.p;
            skip(16*4);
            result.hasCreatureScheduler=true;
            result.schedulerRouteBudget=persistence_detail::signedWord(c.b,schedOff+12u);
            result.schedulerRouteDestX=persistence_detail::signedWord(c.b,schedOff+16u);
            result.schedulerRouteDestY=persistence_detail::signedWord(c.b,schedOff+20u);
            result.schedulerRouteDestZ=persistence_detail::signedWord(c.b,schedOff+24u);
            result.schedulerRouteMode=persistence_detail::word(c.b,schedOff+28u);
            result.schedulerDisplacementContinuation=persistence_detail::word(c.b,schedOff+32u);
            result.schedulerRouteOriginX=persistence_detail::signedWord(c.b,schedOff+36u);
            result.schedulerRouteOriginY=persistence_detail::signedWord(c.b,schedOff+40u);
            result.schedulerRouteOriginZ=persistence_detail::signedWord(c.b,schedOff+44u);
            result.schedulerCursor=persistence_detail::word(c.b,schedOff+48u);
            result.schedulerPhase20=persistence_detail::word(c.b,schedOff+52u);
            result.schedulerVisPhase=persistence_detail::word(c.b,schedOff+56u);
            result.schedulerPhase90=persistence_detail::word(c.b,schedOff+60u);});
        skip(12);
        block("missiles",[&]{const auto n=count();skip(4);for(std::uint32_t i=0;i<n;++i) missile();skip(12);for(unsigned i=0;i<4;++i) array("missile-list",4);});
        block("effects",[&]{const auto n=count();for(std::uint32_t i=0;i<n;++i) effect();skip(8);});
        fixed("104-path-slots",104*256);
        block("optional-records-660",[&]{if(word()) {
            const auto n=count();
            const auto baseOff=c.p;
            skip(std::uint64_t(n)*660);
            const auto maintOff=c.p;
            skip(0x6878);
            if(n>0u && n<=4096u) {
                charge(std::uint64_t(n)*sizeof(SavedWorldNavigationRegion));
                result.navigationRegions.resize(n);
                for(std::uint32_t i=0u;i<n;++i) {
                    const std::size_t roff=baseOff+std::size_t(i)*660u;
                    auto& reg=result.navigationRegions[i];
                    reg.state=persistence_detail::signedWord(c.b,roff+0x000u);
                    reg.x=persistence_detail::signedWord(c.b,roff+0x004u);
                    reg.y=persistence_detail::signedWord(c.b,roff+0x008u);
                    reg.z=persistence_detail::signedWord(c.b,roff+0x00cu);
                    for(std::size_t j=0u;j<18u;++j) {
                        const std::size_t coff=roff+0x010u+j*0x1cu;
                        auto& conn=reg.connections[j];
                        conn.cost=persistence_detail::signedWord(c.b,coff+0x00u);
                        conn.destination=persistence_detail::signedWord(c.b,coff+0x04u);
                        for(std::size_t k=0u;k<20u;++k)
                            conn.clearance[k]=static_cast<std::int8_t>(c.b[coff+0x08u+k]);
                    }
                    reg.parameter=persistence_detail::word(c.b,roff+0x20cu);
                    reg.traffic=persistence_detail::word(c.b,roff+0x210u);
                    for(std::size_t o=0u;o<8u;++o) {
                        for(std::size_t k=0u;k<7u;++k) {
                            reg.danger[o][k]=c.b[roff+0x214u+o*7u+k];
                            reg.deductedDanger[o][k]=c.b[roff+0x24cu+o*7u+k];
                        }
                    }
                    reg.dangerBase=c.b[roff+0x284u];
                }
                // Exact Chaos.exe RegionManager::Save (0x00542d28..0x00542f54) 0x6878 tail:
                // +0x0000: working (28 B), +0x001c: queue[1345] (1345*12 B), +0x3f28: shapes (36*292 B),
                // +0x6838..+0x6850: read/write/active/other/stage/height/remaining (7*4 B),
                // +0x6854: previous (28 B), +0x6870: opening (4 B), +0x6874: closing (4 B).
                auto readConn=[&](std::size_t off) {
                    SavedWorldNavigationConnection conn{};
                    conn.cost=persistence_detail::signedWord(c.b,off+0x00u);
                    conn.destination=persistence_detail::signedWord(c.b,off+0x04u);
                    for(std::size_t k=0u;k<20u;++k)
                        conn.clearance[k]=static_cast<std::int8_t>(c.b[off+0x08u+k]);
                    return conn;
                };
                auto& nm=result.navigationMaintenance;
                nm.populated=true;
                nm.working=readConn(maintOff+0x0000u);
                nm.queue.resize(1345u);
                for(std::size_t qi=0u;qi<1345u;++qi) {
                    const std::size_t qoff=maintOff+0x001cu+qi*12u;
                    nm.queue[qi]={
                        persistence_detail::signedWord(c.b,qoff+0u),
                        persistence_detail::signedWord(c.b,qoff+4u),
                        persistence_detail::signedWord(c.b,qoff+8u),
                    };
                }
                nm.read=persistence_detail::word(c.b,maintOff+0x6838u);
                nm.write=persistence_detail::word(c.b,maintOff+0x683cu);
                nm.active=persistence_detail::signedWord(c.b,maintOff+0x6840u);
                nm.other=persistence_detail::signedWord(c.b,maintOff+0x6844u);
                nm.stage=persistence_detail::signedWord(c.b,maintOff+0x6848u);
                nm.height=persistence_detail::signedWord(c.b,maintOff+0x684cu);
                nm.remaining=persistence_detail::signedWord(c.b,maintOff+0x6850u);
                nm.previous=readConn(maintOff+0x6854u);
                nm.opening=persistence_detail::word(c.b,maintOff+0x6870u)!=0u;
                nm.closing=persistence_detail::word(c.b,maintOff+0x6874u)!=0u;
            }
        }});
        block("optional-records-6",[&]{if(word()) {
            const auto n=count();
            const auto mistBase=c.p;
            skip(std::uint64_t(n)*6);
            result.magicMistPhase=word();
            skip(12);
            if(result.mapWidth>0u && result.mapHeight>0u && n==result.mapWidth*result.mapHeight) {
                for(std::uint32_t i=0u;i<n;++i) {
                    const std::size_t moff=mistBase+std::size_t(i)*6u;
                    const std::uint16_t life=static_cast<std::uint16_t>(
                        std::uint16_t(c.b[moff+0u]) | (std::uint16_t(c.b[moff+1u]) << 8u));
                    if(life==0u) continue;
                    SavedWorldMagicMistColumn col{};
                    col.x=i%result.mapWidth;
                    col.y=i/result.mapWidth;
                    col.zMax=static_cast<std::int8_t>(c.b[moff+2u]);
                    col.zMin=static_cast<std::int8_t>(c.b[moff+3u]);
                    col.life=life;
                    result.magicMistColumns.push_back(col);
                }
            }
        }});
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
                ev.artefactTriggerCount=persistence_detail::signedWord(c.b,off+0x24);
                result.events.push_back(ev);
            }
            skip(0x19c);
        });
        const auto wcOff=c.p;
        fixed("world-controls",4+8+4+4);
        result.nextManaSpriteRegenTick=persistence_detail::word(c.b,wcOff);
        block("three-resource-slots",[&]{const auto n=count(3);for(std::uint32_t i=0;i<n;++i) block("resource-slot",[&]{const auto length=count();skip(std::uint64_t(length)+1+9);});});
        const auto tail8Off=c.p;
        skip(8);
        result.hasManaSpriteConfig=true;
        result.savedMaxManaSprites=persistence_detail::word(c.b,tail8Off);
        result.savedManaSpriteRegenRate=persistence_detail::word(c.b,tail8Off+4u);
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
        const auto s48Off=c.p;
        skip(48);
        const auto secondaryAnim=animation();
        const auto s28Off=c.p;
        skip(28);
        const auto invOff=c.p;
        fixed("42-creature-entries",42*24);
        const auto b469Off=c.p;
        skip(469);
        std::optional<SavedWorldAnimRef> b469Anim;
        const std::uint8_t flag7cc=c.u8();
        if(flag7cc) b469Anim=animation();
        const auto kind=word();
        const auto modeExtraWord=word();
        std::uint32_t modeEffectRef=0xffffffffu;
        SavedWorldAnimRef modeAnim{};
        if(kind!=0 && kind!=2) {
            modeEffectRef=word();
            modeAnim=animation();
        }
        const auto s25Off=c.p;
        skip(25);
        std::array<std::optional<SavedWorldAnimRef>,3> extraAnims{};
        for(std::size_t ai=0u;ai<3u;++ai) {
            if(word()) extraAnims[ai]=animation();
        }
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
        const auto s737Off=c.p;
        skip(737);
        std::uint32_t printFxStepIndex=0u;
        std::uint32_t printFxStepTick=0u;
        std::vector<std::uint32_t> printFxStack;
        std::vector<std::uint32_t> colorLutStack;
        std::uint32_t colorLutPalette=0u;
        block("creature-word-lists",[&]{
            printFxStepIndex=word();
            printFxStepTick=word();
            auto n=count(30);
            printFxStack.reserve(n);
            for(std::uint32_t wi=0u;wi<n;++wi) printFxStack.push_back(word());
            n=count(30);
            colorLutStack.reserve(n);
            for(std::uint32_t wi=0u;wi<n;++wi) colorLutStack.push_back(word());
            colorLutPalette=word();
        });
        const auto printFxWordCff=static_cast<std::int32_t>(word());
        std::optional<std::array<std::uint32_t,51>> tailExtension;
        if(word()) {
            std::array<std::uint32_t,51> ext{};
            for(auto& w : ext) w=word();
            tailExtension=ext;
        }
        const auto tail129Off=c.p;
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
        rec.hasVisible=true;
        for(std::size_t oi=0;oi<8u;++oi)
            rec.visible[oi]=persistence_detail::signedWord(c.b,preOff+28u+oi*4u);
        rec.facing=facing;
        rec.health=health;
        rec.corpseState=corpseState;
        rec.maxHealth=persistence_detail::signedWord(c.b,s56Off+0);
        rec.manaFp8=manaFp8;
        rec.maxMana=maxMana;
        rec.owner=persistence_detail::signedWord(c.b,s28Off+20);
        const auto linked=persistence_detail::signedWord(c.b,preOff+15*4);
        rec.field20=persistence_detail::word(c.b,preOff+24u);
        rec.field44=persistence_detail::word(c.b,preOff+60u);
        for(std::size_t li=0u;li<8u;++li)
            rec.linkedCreatureIds[li]=persistence_detail::signedWord(c.b,preOff+64u+li*4u);
        rec.field88=persistence_detail::word(c.b,preOff+108u);
        rec.summonerId=linked?rec.linkedCreatureIds[0]:-1;
        // Exact Chaos.exe Creature::Save (0x00524df0) verified offsets:
        rec.block7c=persistence_detail::word(c.b,preOff+96u);
        rec.powerDeadline80=persistence_detail::word(c.b,preOff+100u);
        rec.magicResist84=persistence_detail::word(c.b,preOff+104u);
        rec.intelligence=persistence_detail::signedWord(c.b,preOff+108u);
        rec.invisibility8c=persistence_detail::word(c.b,preOff+112u);
        rec.mitigation90=persistence_detail::word(c.b,preOff+116u);
        rec.bloodLust94=persistence_detail::word(c.b,preOff+120u);
        rec.lifespan98=persistence_detail::signedWord(c.b,preOff+124u);
        rec.suspension9c=persistence_detail::signedWord(c.b,preOff+128u);
        rec.modeA0=persistence_detail::word(c.b,preOff+132u);
        rec.fallStartZA4=persistence_detail::word(c.b,preOff+136u);
        rec.isUndeadF8=persistence_detail::word(c.b,s48Off+0u);
        rec.onPoPFc=persistence_detail::word(c.b,s48Off+4u);
        rec.popNextTick100=persistence_detail::word(c.b,s48Off+8u);
        rec.flag104=persistence_detail::word(c.b,s48Off+12u);
        rec.flying108=persistence_detail::word(c.b,s48Off+16u);
        rec.mode10c=persistence_detail::word(c.b,s48Off+20u);
        rec.earthbind110=persistence_detail::word(c.b,s48Off+24u);
        rec.pestilence114=persistence_detail::word(c.b,s48Off+28u);
        rec.upkeepDeadline118=persistence_detail::word(c.b,s48Off+32u);
        rec.field11c=persistence_detail::word(c.b,s48Off+36u);
        rec.rank124=persistence_detail::word(c.b,s48Off+40u);
        rec.field128=persistence_detail::word(c.b,s48Off+44u);
        rec.rangedDeadline160=persistence_detail::word(c.b,s28Off+0u);
        rec.rangedLatch164=persistence_detail::word(c.b,s28Off+4u);
        rec.field168=persistence_detail::word(c.b,s28Off+8u);
        rec.previousMove16c=persistence_detail::word(c.b,s28Off+12u);
        rec.previousMoveVariant170=persistence_detail::word(c.b,s28Off+16u);
        rec.field178=persistence_detail::word(c.b,s28Off+24u);
        rec.hasSpellList=true;
        rec.spellCount56c=persistence_detail::word(c.b,b469Off+0u);
        rec.selectedSpell570=persistence_detail::word(c.b,b469Off+4u);
        rec.currentSpellIdx5e8=persistence_detail::signedWord(c.b,b469Off+124u);
        rec.castSpell61c=persistence_detail::word(c.b,b469Off+160u);
        rec.behavior=persistence_detail::word(c.b,b469Off+128u);
        rec.prevBehavior=persistence_detail::word(c.b,b469Off+132u);
        rec.action=persistence_detail::word(c.b,b469Off+136u);
        rec.direction608=persistence_detail::word(c.b,b469Off+140u);
        rec.animFacing60c=persistence_detail::word(c.b,b469Off+144u);
        rec.motion618=persistence_detail::word(c.b,b469Off+156u);
        rec.targetCreatureId=persistence_detail::signedWord(c.b,b469Off+208u);
        rec.chosenDestX650=persistence_detail::signedWord(c.b,b469Off+212u);
        rec.chosenDestY654=persistence_detail::signedWord(c.b,b469Off+216u);
        rec.chosenDestZ658=persistence_detail::signedWord(c.b,b469Off+220u);
        rec.timer660=persistence_detail::word(c.b,b469Off+228u);
        rec.engaged664=persistence_detail::word(c.b,b469Off+232u);
        rec.incoming668=persistence_detail::word(c.b,b469Off+236u);
        rec.cooldown66c=persistence_detail::word(c.b,b469Off+240u);
        rec.rangedLatch670=persistence_detail::word(c.b,b469Off+244u);
        {
            const std::uint32_t spellCnt=std::min<std::uint32_t>(persistence_detail::word(c.b,b469Off+0u),30u);
            rec.knownSpells.reserve(spellCnt);
            for(std::uint32_t si=0u;si<spellCnt;++si)
                rec.knownSpells.push_back(persistence_detail::word(c.b,b469Off+4u+si*4u));
        }
        rec.targetMovingAttacker680=persistence_detail::word(c.b,b469Off+252u);
        rec.substate684=persistence_detail::word(c.b,b469Off+256u);
        rec.routePhase688=persistence_detail::word(c.b,b469Off+260u);
        rec.range68c=persistence_detail::signedWord(c.b,b469Off+264u);
        rec.routeMode698=persistence_detail::word(c.b,b469Off+272u);
        rec.marker6a0=persistence_detail::word(c.b,b469Off+280u);
        rec.targetMovingAttacker6a4=persistence_detail::word(c.b,b469Off+284u);
        rec.alternateTarget6a8=persistence_detail::signedWord(c.b,b469Off+288u);
        rec.routeRenewal6ac=persistence_detail::word(c.b,b469Off+292u);
        rec.recent6b0=persistence_detail::word(c.b,b469Off+296u);
        rec.displacementOwner6ec=persistence_detail::signedWord(c.b,b469Off+304u);
        rec.displacementPause6f0=persistence_detail::word(c.b,b469Off+308u);
        rec.displacementActive6f4=persistence_detail::word(c.b,b469Off+312u);
        rec.displacementDestX6f8=persistence_detail::signedWord(c.b,b469Off+316u);
        rec.displacementDestY6fc=persistence_detail::signedWord(c.b,b469Off+320u);
        rec.displacementDestZ700=persistence_detail::signedWord(c.b,b469Off+324u);
        rec.flag704=persistence_detail::word(c.b,b469Off+328u);
        rec.block71c=c.b[b469Off+344u];
        rec.block71d=c.b[b469Off+345u];
        rec.block722=c.b[b469Off+350u];
        rec.block723=c.b[b469Off+351u];
        rec.specialRate73c=persistence_detail::word(c.b,b469Off+376u);
        rec.status744=persistence_detail::word(c.b,b469Off+384u);
        rec.status748=persistence_detail::word(c.b,b469Off+388u);
        rec.status74c=persistence_detail::word(c.b,b469Off+392u);
        rec.marker750=persistence_detail::word(c.b,b469Off+396u);
        rec.status778=persistence_detail::word(c.b,b469Off+436u);
        rec.status77c=persistence_detail::word(c.b,b469Off+440u);
        rec.status780=persistence_detail::word(c.b,b469Off+444u);
        rec.status784=persistence_detail::word(c.b,b469Off+448u);
        rec.status78c=persistence_detail::word(c.b,b469Off+456u);
        rec.status790=persistence_detail::word(c.b,b469Off+460u);
        rec.levitate798=persistence_detail::word(c.b,b469Off+465u);
        rec.flight809=persistence_detail::word(c.b,s25Off+1u);
        rec.recent80d=persistence_detail::word(c.b,s25Off+5u);
        rec.flag815=persistence_detail::word(c.b,s25Off+9u);
        rec.status819=persistence_detail::word(c.b,s25Off+13u);
        rec.status821=persistence_detail::word(c.b,s25Off+21u);
        rec.status8c5=persistence_detail::word(c.b,s56Off+4u);
        rec.protection8c9=persistence_detail::word(c.b,s56Off+8u);
        rec.stone8cd=persistence_detail::signedWord(c.b,s56Off+12u);
        rec.status8d1=persistence_detail::word(c.b,s56Off+16u);
        rec.poison8d5=persistence_detail::word(c.b,s56Off+20u);
        rec.poisonTick8d9=persistence_detail::word(c.b,s56Off+24u);
        // Exact Chaos.exe Creature::Save (0x00526800..0x005268c4): writes +0x8e1 before +0x8dd, then +0x8e5, +0x8e9, +0x8ed.
        rec.mrRecoveryDeadline8e1=persistence_detail::word(c.b,s56Off+28u);
        rec.poisonSource8dd=persistence_detail::word(c.b,s56Off+32u);
        rec.strategyGuard8e5=persistence_detail::word(c.b,s56Off+36u);
        rec.field8e9=persistence_detail::word(c.b,s56Off+40u);
        rec.valueScale8ed=persistence_detail::word(c.b,s56Off+44u);
        rec.field8f1=persistence_detail::word(c.b,s56Off+48u);
        rec.field8f5=persistence_detail::word(c.b,s56Off+52u);
        rec.dangerTotal922=persistence_detail::signedWord(c.b,s737Off+29u);
        rec.deductionTotal926=persistence_detail::signedWord(c.b,s737Off+33u);
        rec.dirty932=persistence_detail::word(c.b,s737Off+45u);
        rec.canCastOnAllies95a=persistence_detail::word(c.b,s737Off+85u);
        rec.hasRouteSnapshot=true;
        for(std::size_t wi=0;wi<131u;++wi)
            rec.routeSnapshot[wi]=persistence_detail::word(c.b,s737Off+89u+wi*4u);
        rec.motionActiveB77=persistence_detail::word(c.b,s737Off+613u);
        rec.motionResidualX=persistence_detail::signedWord(c.b,s737Off+617u);
        rec.motionResidualY=persistence_detail::signedWord(c.b,s737Off+621u);
        rec.motionInitialResidualX=persistence_detail::signedWord(c.b,s737Off+625u);
        rec.motionInitialResidualY=persistence_detail::signedWord(c.b,s737Off+629u);
        rec.routePresentB8b=persistence_detail::word(c.b,s737Off+633u);
        rec.sampleCursorB8f=persistence_detail::signedWord(c.b,s737Off+637u);
        rec.initialSampleCursorB93=persistence_detail::signedWord(c.b,s737Off+641u);
        rec.hasHitbox=true;
        for(std::size_t ri=0u;ri<16u;++ri) {
            const std::size_t roff=s737Off+645u+ri*2u;
            rec.hitboxRows[ri]=static_cast<std::uint16_t>(c.b[roff] | (std::uint16_t(c.b[roff+1u])<<8u));
        }
        rec.hitboxHeight=persistence_detail::signedWord(c.b,s737Off+677u);
        rec.hitboxExtra=persistence_detail::word(c.b,s737Off+681u);
        rec.homeX=persistence_detail::signedWord(c.b,s737Off+689u);
        rec.homeY=persistence_detail::signedWord(c.b,s737Off+693u);
        rec.homeZ=persistence_detail::signedWord(c.b,s737Off+697u);
        rec.hasHome=true;
        rec.roamHomeX=persistence_detail::signedWord(c.b,s737Off+701u);
        rec.roamHomeY=persistence_detail::signedWord(c.b,s737Off+705u);
        rec.roamHomeZ=persistence_detail::signedWord(c.b,s737Off+709u);
        rec.roamRangeBdb=persistence_detail::signedWord(c.b,s737Off+713u);
        rec.roamKindBdf=persistence_detail::signedWord(c.b,s737Off+717u);
        rec.roamAnnulusBe3=persistence_detail::signedWord(c.b,s737Off+721u);
        rec.roamIntervalBe7=persistence_detail::signedWord(c.b,s737Off+725u);
        rec.roamCooldownBeb=persistence_detail::signedWord(c.b,s737Off+729u);
        rec.fearBiasBef=persistence_detail::signedWord(c.b,s737Off+733u);
        rec.hasRoamState=true;
        rec.printFxStepIndex=printFxStepIndex;
        rec.printFxStepTick=printFxStepTick;
        rec.printFxStack=std::move(printFxStack);
        rec.colorLutStack=std::move(colorLutStack);
        rec.colorLutPalette=colorLutPalette;
        rec.printFxWordCff=printFxWordCff;
        rec.regionDestX=persistence_detail::signedWord(c.b,tail129Off+0u);
        rec.regionDestY=persistence_detail::signedWord(c.b,tail129Off+4u);
        rec.regionDestZ=persistence_detail::signedWord(c.b,tail129Off+8u);
        rec.suspensionDdf=persistence_detail::signedWord(c.b,tail129Off+12u);
        rec.blockDE3=persistence_detail::word(c.b,tail129Off+16u);
        rec.regionDe7=persistence_detail::signedWord(c.b,tail129Off+20u);
        rec.block963=persistence_detail::word(c.b,tail129Off+124u);
        rec.block962=c.b[tail129Off+128u];
        rec.primaryAnim=primaryAnim;
        rec.secondaryAnim=secondaryAnim;
        {
            std::array<std::uint8_t,42u*24u> b{};
            std::copy_n(c.b.begin()+static_cast<std::ptrdiff_t>(invOff),42u*24u,b.begin());
            rec.rawInventory=b;
        }
        rec.animation7cc=flag7cc;
        if(b469Anim) rec.levitateAnim79c=*b469Anim;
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
        rec.modeExtraWord=modeExtraWord;
        rec.modeEffectRef=modeEffectRef;
        rec.modeAnim=modeAnim;
        rec.b469Anim=b469Anim;
        rec.extraAnims=extraAnims;
        {
            std::array<std::uint8_t,469> b{};
            std::copy_n(c.b.begin()+static_cast<std::ptrdiff_t>(b469Off),469u,b.begin());
            rec.rawB469=b;
        }
        {
            std::array<std::uint8_t,25> b{};
            std::copy_n(c.b.begin()+static_cast<std::ptrdiff_t>(s25Off),25u,b.begin());
            rec.rawS25=b;
        }
        {
            std::array<std::uint8_t,737> b{};
            std::copy_n(c.b.begin()+static_cast<std::ptrdiff_t>(s737Off),737u,b.begin());
            rec.rawS737=b;
        }
        {
            std::array<std::uint8_t,129> b{};
            std::copy_n(c.b.begin()+static_cast<std::ptrdiff_t>(tail129Off),129u,b.begin());
            rec.rawTail129=b;
        }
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
    putI32(pre, 24u, static_cast<std::int32_t>(creature.field20));
    for (std::size_t oi = 0u; oi < 8u; ++oi)
        putI32(pre, 28u + oi * 4u, creature.visible[oi]);
    auto linkedIds = creature.linkedCreatureIds;
    std::uint32_t field44 = creature.field44;
    if (creature.summonerId >= 0) {
        if (field44 == 0u)
            field44 = 1u;
        linkedIds[0] = creature.summonerId;
    }
    putI32(pre, 60u, static_cast<std::int32_t>(field44));
    for (std::size_t li = 0u; li < 8u; ++li)
        putI32(pre, 64u + li * 4u, linkedIds[li]);
    putI32(pre, 96u, static_cast<std::int32_t>(creature.block7c));
    putI32(pre, 100u, static_cast<std::int32_t>(creature.powerDeadline80));
    putI32(pre, 104u, static_cast<std::int32_t>(creature.magicResist84));
    putI32(pre, 108u,
           creature.intelligence != 0 ? creature.intelligence
                                      : static_cast<std::int32_t>(creature.field88));
    putI32(pre, 112u, static_cast<std::int32_t>(creature.invisibility8c));
    putI32(pre, 116u, static_cast<std::int32_t>(creature.mitigation90));
    putI32(pre, 120u, static_cast<std::int32_t>(creature.bloodLust94));
    putI32(pre, 124u, creature.lifespan98);
    putI32(pre, 128u, creature.suspension9c);
    putI32(pre, 132u, static_cast<std::int32_t>(creature.modeA0));
    putI32(pre, 136u, static_cast<std::int32_t>(creature.fallStartZA4));
    if (!writeChecked(pre.data(), pre.size()))
        return false;

    if (!writeU32(creature.speciesId))
        return false;
    // Exact Chaos.exe 0x00525238..0x00525298 (G03): wizard species {0, 24, 25, 26}
    // write length = strlen(name) + 1 followed by NUL-terminated bytes (or 0 if empty).
    // Creature::Load (0x00527809) reads into an uninitialized stack buffer without adding NUL.
    const bool isWizard = (creature.speciesId == 0u || creature.speciesId == 24u ||
                           creature.speciesId == 25u || creature.speciesId == 26u);
    if (isWizard) {
        if (creature.animationFile.empty()) {
            if (!writeU32(0u))
                return false;
        } else {
            const std::uint32_t lenWithNul =
                static_cast<std::uint32_t>(creature.animationFile.size() + 1u);
            if (!writeU32(lenWithNul) ||
                !writeChecked(creature.animationFile.data(), creature.animationFile.size()))
                return false;
            const std::uint8_t nul = 0u;
            if (!writeChecked(&nul, 1u))
                return false;
        }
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
    std::vector<std::uint8_t> s48(48u, 0u);
    putI32(s48, 0u, static_cast<std::int32_t>(creature.isUndeadF8));
    putI32(s48, 4u, static_cast<std::int32_t>(creature.onPoPFc));
    putI32(s48, 8u, static_cast<std::int32_t>(creature.popNextTick100));
    putI32(s48, 12u, static_cast<std::int32_t>(creature.flag104));
    putI32(s48, 16u, static_cast<std::int32_t>(creature.flying108));
    putI32(s48, 20u, static_cast<std::int32_t>(creature.mode10c));
    putI32(s48, 24u, static_cast<std::int32_t>(creature.earthbind110));
    putI32(s48, 28u, static_cast<std::int32_t>(creature.pestilence114));
    putI32(s48, 32u, static_cast<std::int32_t>(creature.upkeepDeadline118));
    putI32(s48, 36u, static_cast<std::int32_t>(creature.field11c));
    putI32(s48, 40u, static_cast<std::int32_t>(creature.rank124));
    putI32(s48, 44u, static_cast<std::int32_t>(creature.field128));
    if (!writeChecked(s48.data(), s48.size()))
        return false;
    if (!writeAnim(creature.secondaryAnim))
        return false;
    // 28-byte s28 block (rangedDeadline160 at +0, owner at +20).
    std::vector<std::uint8_t> s28(28u, 0u);
    putI32(s28, 0u, static_cast<std::int32_t>(creature.rangedDeadline160));
    putI32(s28, 4u, static_cast<std::int32_t>(creature.rangedLatch164));
    putI32(s28, 8u, static_cast<std::int32_t>(creature.field168));
    putI32(s28, 12u, static_cast<std::int32_t>(creature.previousMove16c));
    putI32(s28, 16u, static_cast<std::int32_t>(creature.previousMoveVariant170));
    putI32(s28, 20u, creature.owner);
    putI32(s28, 24u, static_cast<std::int32_t>(creature.field178));
    if (!writeChecked(s28.data(), s28.size()))
        return false;
    // Exact Chaos.exe 0x00525788: 42 * 24-byte carried inventory array (+0x17c).
    std::vector<std::uint8_t> invBuf(42u * 24u, 0u);
    if (creature.rawInventory)
        std::copy(creature.rawInventory->begin(), creature.rawInventory->end(), invBuf.begin());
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
    // 469 bytes (exact Creature::Save 0x005257cd..0x0052634d offsets) + optional anim + modeKind (+0x7cd) + modeExtraWord.
    std::vector<std::uint8_t> b469(469u, 0u);
    if (creature.rawB469) {
        std::copy(creature.rawB469->begin(), creature.rawB469->end(), b469.begin());
    } else {
        // PE32 Creature constructor defaults for template-free synthesis:
        //   +0x56c (b469+0): known spell count (<= 30) + spell IDs at b469+4..+120
        //   +0x5e8 (b469+124) = -1, +0x6b4 (b469+300) = -1, trail +0x754..+0x774 (b469+400..432) = -1
        const std::size_t nSpells = std::min<std::size_t>(creature.knownSpells.size(), 30u);
        putI32(b469, 0u, static_cast<std::int32_t>(nSpells));
        for (std::size_t si = 0u; si < nSpells; ++si)
            putI32(b469, 4u + si * 4u, static_cast<std::int32_t>(creature.knownSpells[si]));
        putI32(b469, 124u, -1);
        putI32(b469, 300u, -1);
        for (std::size_t ti = 0u; ti < 9u; ++ti)
            putI32(b469, 400u + ti * 4u, -1);
    }
    if (creature.hasSpellList) {
        putI32(b469, 0u, static_cast<std::int32_t>(creature.spellCount56c));
        putI32(b469, 4u, static_cast<std::int32_t>(creature.selectedSpell570));
        putI32(b469, 124u, creature.currentSpellIdx5e8);
        putI32(b469, 160u, static_cast<std::int32_t>(creature.castSpell61c));
    }
    putI32(b469, 128u, static_cast<std::int32_t>(creature.behavior));
    putI32(b469, 132u, static_cast<std::int32_t>(creature.prevBehavior));
    putI32(b469, 136u, static_cast<std::int32_t>(creature.action));
    putI32(b469, 140u, static_cast<std::int32_t>(creature.direction608));
    putI32(b469, 144u, static_cast<std::int32_t>(creature.animFacing60c));
    putI32(b469, 156u, static_cast<std::int32_t>(creature.motion618));
    putI32(b469, 208u, creature.targetCreatureId);
    putI32(b469, 212u, creature.chosenDestX650);
    putI32(b469, 216u, creature.chosenDestY654);
    putI32(b469, 220u, creature.chosenDestZ658);
    putI32(b469, 228u, static_cast<std::int32_t>(creature.timer660));
    putI32(b469, 232u, static_cast<std::int32_t>(creature.engaged664));
    putI32(b469, 236u, static_cast<std::int32_t>(creature.incoming668));
    putI32(b469, 240u, static_cast<std::int32_t>(creature.cooldown66c));
    putI32(b469, 244u, static_cast<std::int32_t>(creature.rangedLatch670));
    putI32(b469, 252u, static_cast<std::int32_t>(creature.targetMovingAttacker680));
    putI32(b469, 256u, static_cast<std::int32_t>(creature.substate684));
    putI32(b469, 260u, static_cast<std::int32_t>(creature.routePhase688));
    putI32(b469, 264u, creature.range68c);
    putI32(b469, 272u, static_cast<std::int32_t>(creature.routeMode698));
    putI32(b469, 280u, static_cast<std::int32_t>(creature.marker6a0));
    putI32(b469, 284u, static_cast<std::int32_t>(creature.targetMovingAttacker6a4));
    putI32(b469, 288u, creature.alternateTarget6a8);
    putI32(b469, 292u, static_cast<std::int32_t>(creature.routeRenewal6ac));
    putI32(b469, 296u, static_cast<std::int32_t>(creature.recent6b0));
    putI32(b469, 304u, creature.displacementOwner6ec);
    putI32(b469, 308u, static_cast<std::int32_t>(creature.displacementPause6f0));
    putI32(b469, 312u, static_cast<std::int32_t>(creature.displacementActive6f4));
    putI32(b469, 316u, creature.displacementDestX6f8);
    putI32(b469, 320u, creature.displacementDestY6fc);
    putI32(b469, 324u, creature.displacementDestZ700);
    putI32(b469, 328u, static_cast<std::int32_t>(creature.flag704));
    b469[344u] = creature.block71c;
    b469[345u] = creature.block71d;
    b469[350u] = creature.block722;
    b469[351u] = creature.block723;
    putI32(b469, 376u, static_cast<std::int32_t>(creature.specialRate73c));
    putI32(b469, 384u, static_cast<std::int32_t>(creature.status744));
    putI32(b469, 388u, static_cast<std::int32_t>(creature.status748));
    putI32(b469, 392u, static_cast<std::int32_t>(creature.status74c));
    putI32(b469, 396u, static_cast<std::int32_t>(creature.marker750));
    putI32(b469, 436u, static_cast<std::int32_t>(creature.status778));
    putI32(b469, 440u, static_cast<std::int32_t>(creature.status77c));
    putI32(b469, 444u, static_cast<std::int32_t>(creature.status780));
    putI32(b469, 448u, static_cast<std::int32_t>(creature.status784));
    putI32(b469, 456u, static_cast<std::int32_t>(creature.status78c));
    putI32(b469, 460u, static_cast<std::int32_t>(creature.status790));
    putI32(b469, 465u, static_cast<std::int32_t>(creature.levitate798));
    if (!writeChecked(b469.data(), b469.size()))
        return false;
    const std::uint8_t hasB469Anim = creature.b469Anim ? 1u : 0u;
    if (!writeChecked(&hasB469Anim, 1u))
        return false;
    if (creature.b469Anim && !writeAnim(*creature.b469Anim))
        return false;
    if (!writeU32(creature.modeKind))
        return false;
    if (!writeU32(creature.modeExtraWord))
        return false;
    // Exact Chaos.exe 0x00526430 (G05): kind != 0 && kind != 2 writes 4-byte effect ref + Anim::Save.
    if (creature.modeKind != 0u && creature.modeKind != 2u) {
        if (!writeU32(creature.modeEffectRef))
            return false;
        if (!writeAnim(creature.modeAnim))
            return false;
    }
    // 25 bytes (s25: flight809, status819, status821) + 3 optional animation slots.
    std::vector<std::uint8_t> s25(25u, 0u);
    if (creature.rawS25)
        std::copy(creature.rawS25->begin(), creature.rawS25->end(), s25.begin());
    putI32(s25, 1u, static_cast<std::int32_t>(creature.flight809));
    putI32(s25, 5u, static_cast<std::int32_t>(creature.recent80d));
    putI32(s25, 9u, static_cast<std::int32_t>(creature.flag815));
    putI32(s25, 13u, static_cast<std::int32_t>(creature.status819));
    putI32(s25, 21u, static_cast<std::int32_t>(creature.status821));
    if (!writeChecked(s25.data(), s25.size()))
        return false;
    for (std::size_t ai = 0u; ai < 3u; ++ai) {
        if (creature.extraAnims[ai]) {
            if (!writeU32(1u) || !writeAnim(*creature.extraAnims[ai]))
                return false;
        } else {
            if (!writeU32(0u))
                return false;
        }
    }
    // 56-byte s56 block (maxHealth at +0, status8c5 at +4, protection8c9 at +8, stone8cd at +12, poison at +20/+24/+32).
    std::vector<std::uint8_t> s56(56u, 0u);
    putI32(s56, 0u, creature.maxHealth);
    putI32(s56, 4u, static_cast<std::int32_t>(creature.status8c5));
    putI32(s56, 8u, static_cast<std::int32_t>(creature.protection8c9));
    putI32(s56, 12u, creature.stone8cd);
    putI32(s56, 16u, static_cast<std::int32_t>(creature.status8d1));
    putI32(s56, 20u, static_cast<std::int32_t>(creature.poison8d5));
    putI32(s56, 24u, static_cast<std::int32_t>(creature.poisonTick8d9));
    putI32(s56, 28u, static_cast<std::int32_t>(creature.mrRecoveryDeadline8e1));
    putI32(s56, 32u, static_cast<std::int32_t>(creature.poisonSource8dd));
    putI32(s56, 36u, static_cast<std::int32_t>(creature.strategyGuard8e5));
    putI32(s56, 40u, static_cast<std::int32_t>(creature.field8e9));
    putI32(s56, 44u, static_cast<std::int32_t>(creature.valueScale8ed));
    putI32(s56, 48u, static_cast<std::int32_t>(creature.field8f1));
    putI32(s56, 52u, static_cast<std::int32_t>(creature.field8f5));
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
    // 737 bytes (including RouteSnapshot at +89, motionActiveB77 at +613, routePresentB8b at +633,
    // and 0x004e1260 collision footprint at +645..+688).
    std::vector<std::uint8_t> s737(737u, 0u);
    if (creature.rawS737) {
        std::copy(creature.rawS737->begin(), creature.rawS737->end(), s737.begin());
    } else {
        // PE32 defaults for newly constructed creatures: esi+0x906 = -1,
        // and the 9 stat/AI percentage weights at esi+0x936..0x956 (s737+49..+81) = 100.
        putI32(s737, 1u, -1);
        for (std::size_t wi = 0u; wi < 9u; ++wi)
            putI32(s737, 49u + wi * 4u, 100);
        // Exact Chaos.exe 0x004e1260 CreatureFootprint::Init at Creature+0xb97..0xbbf (s737+645..688):
        // Required for projectile (Fireball/Arrow/Spear) and Lightning collision detection!
        if (creature.footprintHeight > 0u) {
            static constexpr std::array<std::uint16_t, 16> kMask1x1 = {
                0x1800u, 0x3c00u, 0x7e00u, 0xff00u, 0xff00u, 0x7e00u, 0x3c00u, 0x1800u,
                0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
            };
            static constexpr std::array<std::uint16_t, 16> kMask2x2 = {
                0u, 0u, 0x3ffcu, 0x3ffcu, 0x3ffcu, 0x3ffcu, 0x3ffcu, 0x3ffcu,
                0x3ffcu, 0x3ffcu, 0x3ffcu, 0x3ffcu, 0x3ffcu, 0x3ffcu, 0u, 0u,
            };
            const bool is2x2 = (creature.footprintWidth == 2u);
            const auto& mask = is2x2 ? kMask2x2 : kMask1x1;
            for (std::size_t r = 0u; r < 16u; ++r) {
                s737[645u + r * 2u] = static_cast<std::uint8_t>(mask[r] & 0xffu);
                s737[645u + r * 2u + 1u] = static_cast<std::uint8_t>((mask[r] >> 8u) & 0xffu);
            }
            putI32(s737, 677u, static_cast<std::int32_t>(creature.footprintHeight));
            putI32(s737, 685u, is2x2 ? 64 : 8);
        }
    }
    putI32(s737, 29u, creature.dangerTotal922);
    putI32(s737, 33u, creature.deductionTotal926);
    putI32(s737, 45u, static_cast<std::int32_t>(creature.dirty932));
    putI32(s737, 85u, static_cast<std::int32_t>(creature.canCastOnAllies95a));
    if (creature.hasRouteSnapshot) {
        for (std::size_t wi = 0; wi < 131u; ++wi)
            putI32(s737, 89u + wi * 4u, static_cast<std::int32_t>(creature.routeSnapshot[wi]));
    }
    putI32(s737, 613u, static_cast<std::int32_t>(creature.motionActiveB77));
    putI32(s737, 617u, creature.motionResidualX);
    putI32(s737, 621u, creature.motionResidualY);
    putI32(s737, 625u, creature.motionInitialResidualX);
    putI32(s737, 629u, creature.motionInitialResidualY);
    putI32(s737, 633u, static_cast<std::int32_t>(creature.routePresentB8b));
    putI32(s737, 637u, creature.sampleCursorB8f);
    putI32(s737, 641u, creature.initialSampleCursorB93);
    if (creature.hasHitbox) {
        for (std::size_t ri = 0u; ri < 16u; ++ri) {
            const std::size_t roff = 645u + ri * 2u;
            s737[roff + 0u] = static_cast<std::uint8_t>(creature.hitboxRows[ri] & 0xffu);
            s737[roff + 1u] = static_cast<std::uint8_t>((creature.hitboxRows[ri] >> 8u) & 0xffu);
        }
        putI32(s737, 677u, creature.hitboxHeight);
        putI32(s737, 681u, static_cast<std::int32_t>(creature.hitboxExtra));
    }
    if (creature.hasHome) {
        putI32(s737, 689u, creature.homeX);
        putI32(s737, 693u, creature.homeY);
        putI32(s737, 697u, creature.homeZ);
    }
    if (creature.hasRoamState) {
        putI32(s737, 701u, creature.roamHomeX);
        putI32(s737, 705u, creature.roamHomeY);
        putI32(s737, 709u, creature.roamHomeZ);
        putI32(s737, 713u, creature.roamRangeBdb);
        putI32(s737, 717u, creature.roamKindBdf);
        putI32(s737, 721u, creature.roamAnnulusBe3);
        putI32(s737, 725u, creature.roamIntervalBe7);
        putI32(s737, 729u, creature.roamCooldownBeb);
        putI32(s737, 733u, creature.fearBiasBef);
    }
    if (!writeChecked(s737.data(), s737.size()))
        return false;
    // Exact Chaos.exe CColorEffect::Save (creature-word-lists, esi+0xbf3..0xcfb) + +0xcff word.
    const std::size_t pfxCount = std::min<std::size_t>(creature.printFxStack.size(), 30u);
    const std::size_t lutCount = std::min<std::size_t>(creature.colorLutStack.size(), 30u);
    if (!writeU32(creature.printFxStepIndex) || !writeU32(creature.printFxStepTick) ||
        !writeU32(static_cast<std::uint32_t>(pfxCount)))
        return false;
    for (std::size_t wi = 0u; wi < pfxCount; ++wi) {
        if (!writeU32(creature.printFxStack[wi]))
            return false;
    }
    if (!writeU32(static_cast<std::uint32_t>(lutCount)))
        return false;
    for (std::size_t wi = 0u; wi < lutCount; ++wi) {
        if (!writeU32(creature.colorLutStack[wi]))
            return false;
    }
    if (!writeU32(creature.colorLutPalette) ||
        !writeU32(static_cast<std::uint32_t>(creature.printFxWordCff)))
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
    std::vector<std::uint8_t> tail129(129u, 0u);
    if (creature.rawTail129)
        std::copy(creature.rawTail129->begin(), creature.rawTail129->end(), tail129.begin());
    putI32(tail129, 0u, creature.regionDestX);
    putI32(tail129, 4u, creature.regionDestY);
    putI32(tail129, 8u, creature.regionDestZ);
    putI32(tail129, 12u, creature.suspensionDdf);
    putI32(tail129, 16u, static_cast<std::int32_t>(creature.blockDE3));
    putI32(tail129, 20u, creature.regionDe7);
    putI32(tail129, 124u, static_cast<std::int32_t>(creature.block963));
    tail129[128u] = creature.block962;
    if (!writeChecked(tail129.data(), tail129.size()))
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

bool encodeSavedWorldEffect(
    const SavedWorldEffect& effect,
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
    auto writeAnim = [&](const SavedWorldAnimRef& ref) -> bool {
        if (!ref.present())
            return writeU32(0xffffffffu);
        return writeU32(ref.animId) && writeU32(ref.field20) &&
               writeU32(ref.field24) && writeU32(ref.frameIndex);
    };
    auto putI32 = [](std::vector<std::uint8_t>& buf, std::size_t off, std::int32_t v) {
        const auto u = static_cast<std::uint32_t>(v);
        buf[off + 0] = static_cast<std::uint8_t>(u & 0xffu);
        buf[off + 1] = static_cast<std::uint8_t>((u >> 8) & 0xffu);
        buf[off + 2] = static_cast<std::uint8_t>((u >> 16) & 0xffu);
        buf[off + 3] = static_cast<std::uint8_t>((u >> 24) & 0xffu);
    };
    const bool effectiveActive = active && effect.active;
    if (!writeU32(effect.effectId))
        return false;
    if (!writeU32(effectiveActive ? 1u : 0u))
        return false;
    if (!effectiveActive)
        return true;

    // 8*4 = 32-byte header (+0x08..+0x20, +0x28).
    std::vector<std::uint8_t> head(32u, 0u);
    putI32(head, 0u, effect.tileX);
    putI32(head, 4u, effect.tileY);
    putI32(head, 8u, effect.tileZ);
    putI32(head, 12u, effect.worldX);
    putI32(head, 16u, effect.worldY);
    putI32(head, 20u, effect.worldZ);
    putI32(head, 24u, static_cast<std::int32_t>(effect.field20));
    putI32(head, 28u, static_cast<std::int32_t>(effect.effectType));
    if (!writeChecked(head.data(), head.size()))
        return false;

    // 0xfc + 0x38 = 308-byte parameter + trajectory block (+0x2c..+0x15f).
    std::vector<std::uint8_t> fc(308u, 0u);
    if (effect.rawFc)
        std::copy(effect.rawFc->begin(), effect.rawFc->end(), fc.begin());
    putI32(fc, 0x00u, effect.fineX);
    putI32(fc, 0x04u, effect.fineY);
    putI32(fc, 0x08u, effect.fineZ);
    putI32(fc, 0x0cu, effect.dstFineX);
    putI32(fc, 0x10u, effect.dstFineY);
    putI32(fc, 0x14u, effect.dstFineZ);
    putI32(fc, 0x18u, effect.sourceCreatureId);
    putI32(fc, 0x1cu, effect.targetCreatureId);
    putI32(fc, 0x20u, effect.spellId);
    putI32(fc, 0x24u, effect.owner);
    const std::int32_t word58 =
        (effect.tileKind58 != 0u && effect.aux58 == 0)
            ? static_cast<std::int32_t>(effect.tileKind58)
            : effect.aux58;
    putI32(fc, 0x2cu, word58);
    putI32(fc, 0x30u, static_cast<std::int32_t>(effect.flag5c));
    putI32(fc, 0x34u, effect.aux60);
    putI32(fc, 0x38u, effect.originY64);
    putI32(fc, 0x3cu, effect.originZ68);
    putI32(fc, 0x40u, static_cast<std::int32_t>(effect.velBits6c[0]));
    putI32(fc, 0x44u, static_cast<std::int32_t>(effect.velBits6c[1]));
    putI32(fc, 0x48u, static_cast<std::int32_t>(effect.velBits6c[2]));
    putI32(fc, 0x4cu, effect.frame78);
    for (std::size_t ti = 0u; ti < 14u; ++ti)
        putI32(fc, 0xfcu + ti * 4u, static_cast<std::int32_t>(effect.trajectory128[ti]));
    if (!writeChecked(fc.data(), fc.size()))
        return false;

    // +0x168 attached animation block.
    if (!writeU32(effect.attached))
        return false;
    if (effect.attached != 0u) {
        if (!writeU32(static_cast<std::uint32_t>(effect.aniResourceIdx)))
            return false;
        if (!writeAnim(effect.anim))
            return false;
    }

    // 0x9a = 154-byte tail (+0x190..+0x22d).
    std::vector<std::uint8_t> tail(0x9au, 0u);
    if (effect.rawTail9a) {
        std::copy(effect.rawTail9a->begin(), effect.rawTail9a->end(), tail.begin());
    } else {
        // PE32 Effect constructor default: +0x212 (tail+0x7e) = -1, +0x216 (tail+0x82) = 0xff.
        putI32(tail, 0x82u, 0xff);
    }
    putI32(tail, 0x00u, effect.effectTableIdx190);
    putI32(tail, 0x04u, effect.mapCellOrdinal194);
    putI32(tail, 0x08u, effect.linkedObjId198);
    tail[0x0cu] = static_cast<std::uint8_t>(effect.field1a0 & 0xffu);
    tail[0x0du] = static_cast<std::uint8_t>((effect.field1a0 >> 8u) & 0xffu);
    putI32(tail, 0x0eu, effect.aux1a2);
    putI32(tail, 0x3au, effect.accDist1ce);
    putI32(tail, 0x3eu, effect.remainingTicks);
    putI32(tail, 0x42u, effect.aux1d6);
    putI32(tail, 0x46u, effect.aux1da);
    putI32(tail, 0x4au, effect.launchOrigin1de[0]);
    putI32(tail, 0x4eu, effect.launchOrigin1de[1]);
    putI32(tail, 0x52u, effect.launchOrigin1de[2]);
    putI32(tail, 0x62u, effect.lastBlast1f6[0]);
    putI32(tail, 0x66u, effect.lastBlast1f6[1]);
    putI32(tail, 0x6au, effect.lastBlast1f6[2]);
    putI32(tail, 0x6eu, effect.prevCell202[0]);
    putI32(tail, 0x72u, effect.prevCell202[1]);
    putI32(tail, 0x76u, effect.prevCell202[2]);
    putI32(tail, 0x7eu, effect.armyOwner212);
    putI32(tail, 0x8eu, static_cast<std::int32_t>(effect.gravityArmed222));
    putI32(tail, 0x92u, static_cast<std::int32_t>(effect.fallSpeed226));
    return writeChecked(tail.data(), tail.size());
}

PersistenceResult<SavedWorldEffect> decodeSavedWorldEffect(
    const Bytes& bytes, const WorldLimits& limits) {
    return persistence_detail::guarded<SavedWorldEffect>([&] {
        Reader reader(bytes, limits);
        reader.missile();
        if (reader.c.p != reader.c.b.size())
            fail(PersistenceErrorCode::malformedData, reader.c.p,
                 "Unexpected trailing bytes in effect record");
        if (reader.result.effects.empty()) {
            SavedWorldEffect inactive{};
            inactive.effectId = reader.lastEffectId;
            inactive.active = reader.lastEffectActive;
            return inactive;
        }
        return std::move(reader.result.effects.front());
    });
}

bool encodeSavedWorldObject(
    const SavedWorldObject& object,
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
    auto writeAnim = [&](const SavedWorldAnimRef& ref) -> bool {
        if (!ref.present())
            return writeU32(0xffffffffu);
        return writeU32(ref.animId) && writeU32(ref.field20) &&
               writeU32(ref.field24) && writeU32(ref.frameIndex);
    };
    const bool effectiveActive = active && object.active;
    if (!writeU32(object.objectId))
        return false;
    if (!writeU32(effectiveActive ? 1u : 0u))
        return false;
    if (!effectiveActive)
        return true;

    // 7*4 + 2 = 30-byte header (+0x08..+0x20, +0x28).
    if (!writeU32(static_cast<std::uint32_t>(object.tileX)) ||
        !writeU32(static_cast<std::uint32_t>(object.tileY)) ||
        !writeU32(static_cast<std::uint32_t>(object.tileZ)) ||
        !writeU32(static_cast<std::uint32_t>(object.worldX)) ||
        !writeU32(static_cast<std::uint32_t>(object.worldY)) ||
        !writeU32(static_cast<std::uint32_t>(object.worldZ)) ||
        !writeU32(object.facing))
        return false;
    const std::uint8_t f28[2] = {
        static_cast<std::uint8_t>(object.field28 & 0xffu),
        static_cast<std::uint8_t>((object.field28 >> 8u) & 0xffu),
    };
    if (!writeChecked(f28, 2u))
        return false;
    if (!writeU32(object.objectType))
        return false;
    if (object.objectType != 0x32u && object.objectType != 0x3du) {
        if (!writeAnim(object.anim))
            return false;
    }
    // 0x1c = 28-byte tail (+0x62..+0x7a).
    return writeU32(object.field62) &&
           writeU32(static_cast<std::uint32_t>(object.linkedEffect)) &&
           writeU32(static_cast<std::uint32_t>(object.dataA)) &&
           writeU32(static_cast<std::uint32_t>(object.dataB)) &&
           writeU32(static_cast<std::uint32_t>(object.dataC)) &&
           writeU32(static_cast<std::uint32_t>(object.charges)) &&
           writeU32(static_cast<std::uint32_t>(object.dataE));
}

PersistenceResult<SavedWorldObject> decodeSavedWorldObject(
    const Bytes& bytes, const WorldLimits& limits) {
    return persistence_detail::guarded<SavedWorldObject>([&] {
        Reader reader(bytes, limits);
        reader.effect();
        if (reader.c.p != reader.c.b.size())
            fail(PersistenceErrorCode::malformedData, reader.c.p,
                 "Unexpected trailing bytes in world object record");
        if (reader.result.worldObjects.empty()) {
            SavedWorldObject inactive{};
            inactive.objectId = reader.lastObjectId;
            inactive.active = reader.lastObjectActive;
            return inactive;
        }
        return std::move(reader.result.worldObjects.front());
    });
}
}
