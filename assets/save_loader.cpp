#include "persistence_internal.hpp"

namespace mnm::assets {
namespace {
using namespace persistence_detail;
RealmState realmState(const Bytes& bytes) {
    if(bytes.size()!=0x13dc) fail(PersistenceErrorCode::malformedData,0,"realm block must be 0x13dc bytes");
    RealmState r;r.raw=bytes;r.name=fixedString(bytes,0,256);r.nextRealm=fixedString(bytes,0x10c,256);
    r.playerWizard=signedWord(bytes,0x100);r.wizardCount=signedWord(bytes,0x104);r.lastRegion=signedWord(bytes,0x108);
    // Parse all storage slots. Do not apply config defaults or discard dormant slots.
    for(std::size_t i=0;i<80;++i) {
        r.wizardNames[i]=fixedString(bytes,0x84c+i*16,16);
        r.icons[i]=signedWord(bytes,0xe8c+i*4);r.eligibility[i]=signedWord(bytes,0xd4c+i*4);
        r.locations[i]=signedWord(bytes,0xfcc+i*4);r.requestedLocations[i]=signedWord(bytes,0x110c+i*4);r.flags[i]=signedWord(bytes,0x124c+i*4);
    }
    for(std::size_t i=0;i<20;++i) r.regionOwners[i]=signedWord(bytes,0x138c+i*4);
    return r;
}
}
PersistenceResult<RealmState> decodeRealmState(const Bytes& bytes,const PersistenceLimits& limits) {
    return guarded<RealmState>([&]{cap(bytes.size(),limits.decodedBytes);return realmState(bytes);});
}
PersistenceResult<RealmState> loadRealmState(AssetFile& f,const PersistenceLimits& l) {return persistence_detail::load<RealmState>(f,l,[&](const Bytes& b){return decodeRealmState(b,l);});}
PersistenceResult<SavedGame> decodeSavedGame(const Bytes& bytes,const PersistenceLimits& limits) {
    return guarded<SavedGame>([&] {
        cap(bytes.size(),limits.decodedBytes);Cursor c{bytes};SavedGame save;
        if(c.u32()!=0x00564153) fail(PersistenceErrorCode::malformedData,0,"expected SAV signature");
        save.version=c.u32();if(save.version!=20) fail(PersistenceErrorCode::unsupportedVersion,4,"only version-20 saves supported");
        save.accountingValue=c.u32();save.paths=c.take(0x200);
        for(auto& w:save.wizards) {
            w.prefix=c.take(0x14a);
            auto count=c.u32();cap(count,42,c.p-4);c.require(std::size_t(count)*20);
            w.entries.resize(count);for(auto& e:w.entries) for(auto& v:e) v=c.u32();
            w.records=c.take(1000);for(auto& v:w.listHeader) v=c.u32();
            count=c.u32();cap(count,limits.listWords,c.p-4);c.require(std::size_t(count)*4);
            w.list.resize(count);for(auto& v:w.list) v=c.u32();
            auto flag=c.u8();if(flag>1) fail(PersistenceErrorCode::malformedData,c.p-1,"invalid extension presence flag");
            if(flag) w.extension=c.take(0x57c);
        }
        save.realm=realmState(c.take(0x13dc));save.controller=c.take(0x16c);save.globals=c.take(0x18);save.scriptState=c.take(0x3268);
        for(auto& v:save.counters) v=c.u32();
        save.worldMarker=c.u32();
        if(save.worldMarker==0x17) {save.worldGlobals=c.take(0x18);save.worldTail=c.take(bytes.size()-c.p);}
        else if(save.worldMarker!=0) fail(PersistenceErrorCode::malformedData,c.p-4,"unknown world marker");
        if(c.p!=bytes.size()) fail(PersistenceErrorCode::malformedData,c.p,"unexpected trailing campaign bytes");
        return save;
    });
}
PersistenceResult<SavedGame> loadSavedGame(AssetFile& file,bool packed,const PersistenceLimits& limits) {
    return persistence_detail::load<SavedGame>(file,limits,[&](const Bytes& b)->PersistenceResult<SavedGame> {
        if(!packed) return decodeSavedGame(b,limits);
        auto result=decodePackedContainer(b,limits,ContainerTransform::noCdSave);if(auto* e=std::get_if<PersistenceError>(&result)) return *e;
        return decodeSavedGame(std::get<PackedContainer>(result).decoded,limits);
    });
}
PersistenceResult<Bytes> encodeSavedGame(const SavedGame& save) {
    return guarded<Bytes>([&] {
        if(save.version!=20u) fail(PersistenceErrorCode::unsupportedVersion,4,"only version-20 saves supported");
        if(save.paths.size()!=0x200u) fail(PersistenceErrorCode::malformedData,0,"paths block must be 0x200 bytes");
        if(save.realm.raw.size()!=0x13dcu) fail(PersistenceErrorCode::malformedData,0,"realm raw block must be 0x13dc bytes");
        if(save.controller.size()!=0x16cu) fail(PersistenceErrorCode::malformedData,0,"controller block must be 0x16c bytes");
        if(save.globals.size()!=0x18u) fail(PersistenceErrorCode::malformedData,0,"globals block must be 0x18 bytes");
        if(save.scriptState.size()!=0x3268u) fail(PersistenceErrorCode::malformedData,0,"scriptState block must be 0x3268 bytes");
        if(save.worldMarker!=0u && save.worldMarker!=0x17u) fail(PersistenceErrorCode::malformedData,0,"unknown world marker");
        if(save.worldMarker==0x17u && (!save.worldGlobals || save.worldGlobals->size()!=0x18u))
            fail(PersistenceErrorCode::malformedData,0,"worldGlobals must be 0x18 bytes when worldMarker is 0x17");
        Bytes out;
        out.reserve(0x40000u + save.worldTail.size());
        auto pushU8=[&](std::uint8_t v) { out.push_back(v); };
        auto pushU32=[&](std::uint32_t v) {
            out.push_back(static_cast<std::uint8_t>(v&0xffu));
            out.push_back(static_cast<std::uint8_t>((v>>8u)&0xffu));
            out.push_back(static_cast<std::uint8_t>((v>>16u)&0xffu));
            out.push_back(static_cast<std::uint8_t>((v>>24u)&0xffu));
        };
        auto pushBytes=[&](const Bytes& b) { out.insert(out.end(),b.begin(),b.end()); };
        pushU32(0x00564153u); // "SAV\0"
        pushU32(save.version);
        pushU32(save.accountingValue);
        pushBytes(save.paths);
        for(const auto& w:save.wizards) {
            if(w.prefix.size()!=0x14au) fail(PersistenceErrorCode::malformedData,out.size(),"wizard prefix must be 0x14a bytes");
            if(w.entries.size()>42u) fail(PersistenceErrorCode::limitExceeded,out.size(),"wizard entries exceed 42");
            if(w.records.size()!=1000u) fail(PersistenceErrorCode::malformedData,out.size(),"wizard records must be 1000 bytes");
            pushBytes(w.prefix);
            pushU32(static_cast<std::uint32_t>(w.entries.size()));
            for(const auto& e:w.entries) for(const auto v:e) pushU32(v);
            pushBytes(w.records);
            for(const auto v:w.listHeader) pushU32(v);
            pushU32(static_cast<std::uint32_t>(w.list.size()));
            for(const auto v:w.list) pushU32(v);
            if(w.extension) {
                if(w.extension->size()!=0x57cu) fail(PersistenceErrorCode::malformedData,out.size(),"wizard extension must be 0x57c bytes");
                pushU8(1u);
                pushBytes(*w.extension);
            } else {
                pushU8(0u);
            }
        }
        pushBytes(save.realm.raw);
        pushBytes(save.controller);
        pushBytes(save.globals);
        pushBytes(save.scriptState);
        for(const auto v:save.counters) pushU32(v);
        pushU32(save.worldMarker);
        if(save.worldMarker==0x17u) {
            pushBytes(*save.worldGlobals);
            pushBytes(save.worldTail);
        }
        return out;
    });
}
}
