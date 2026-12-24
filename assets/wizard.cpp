#include "wizard.hpp"
#include "persistence_internal.hpp"
#include <charconv>

namespace mnm::assets {
namespace {
using namespace persistence_detail;
std::string lower(std::string s) {
    for(auto& c:s) if(c>='A' && c<='Z') c=static_cast<char>(c-'A'+'a');
    return s;
}
std::string trim(std::string s) {
    const auto begin=s.find_first_not_of(" \t\r");
    return begin==std::string::npos ? std::string{} : s.substr(begin,s.find_last_not_of(" \t\r")-begin+1);
}
Bytes uncomment(const Bytes& bytes) {
    Bytes clean=bytes;
    bool quoted=false, comment=false;
    for(std::size_t i=0;i<clean.size();++i) {
        const auto c=bytes[i];
        if(c==0) fail(PersistenceErrorCode::malformedData,i,"NUL in WZD text");
        if(c=='\n' || c=='\r') {
            if(quoted) fail(PersistenceErrorCode::malformedData,i,"unterminated WZD quote");
            comment=false;
        } else if(comment) clean[i]=' ';
        else if(c=='"') quoted=!quoted;
        else if(c==';' && !quoted) {comment=true;clean[i]=' ';}
    }
    if(quoted) fail(PersistenceErrorCode::malformedData,bytes.size(),"unterminated WZD quote");
    return clean;
}
std::int32_t integer(const std::string& s,const std::string& field) {
    std::int32_t value=0;
    const auto parsed=std::from_chars(s.data(),s.data()+s.size(),value);
    if(parsed.ec!=std::errc{} || parsed.ptr!=s.data()+s.size())
        fail(PersistenceErrorCode::malformedData,0,"invalid WZD integer: "+field);
    return value;
}
bool boolean(const std::string& s,const std::string& field) {
    const auto v=lower(s);
    if(v=="true" || v=="1") return true;
    if(v=="false" || v=="0") return false;
    fail(PersistenceErrorCode::malformedData,0,"invalid WZD boolean: "+field);
}
std::uint32_t index(const std::string& s,const WizardLimits& limits) {
    std::uint32_t value=0;
    const auto parsed=std::from_chars(s.data(),s.data()+s.size(),value);
    if(s.empty() || parsed.ec!=std::errc{} || parsed.ptr!=s.data()+s.size())
        fail(PersistenceErrorCode::malformedData,0,"invalid WZD indexed name: "+s);
    cap(value,limits.maximumIndex);
    return value;
}
std::optional<std::int32_t> number(const Config& c,const std::string& section,const char* key) {
    const auto* value=c.find(section,key);
    return value ? std::optional<std::int32_t>(integer(*value,section+"/"+key)) : std::nullopt;
}
std::optional<bool> flag(const Config& c,const std::string& section,const char* key) {
    const auto* value=c.find(section,key);
    return value ? std::optional<bool>(boolean(*value,section+"/"+key)) : std::nullopt;
}
std::optional<std::string> string(const Config& c,const std::string& section,const char* key,const WizardLimits& limits) {
    const auto* found=c.find(section,key);
    if(!found) return std::nullopt;
    auto value=trim(*found);
    if(!value.empty() && value.front()=='"') {
        if(value.size()<2 || value.back()!='"') fail(PersistenceErrorCode::malformedData,0,"invalid quoted WZD string");
        value=value.substr(1,value.size()-2);
    }
    cap(value.size(),limits.stringBytes);
    return value;
}
WizardAction action(const Config& c,const std::string& section,const WizardLimits& limits) {
    WizardAction a;
    a.valid=flag(c,section,"valid");
    a.interrupt=flag(c,section,"interrupt");
    const std::pair<const char*,std::optional<std::int32_t> WizardAction::*> fields[]={
        {"begintime",&WizardAction::beginTime},{"endtime",&WizardAction::endTime},
        {"dependancy",&WizardAction::dependency},{"waitingtime",&WizardAction::waitingTime},
        {"rating",&WizardAction::rating},
        {"health",&WizardAction::health},{"mana",&WizardAction::mana},
        {"sectionid",&WizardAction::sectionId},{"spelltype",&WizardAction::spellType},
        {"spelltargetid",&WizardAction::spellTargetId},{"xposition",&WizardAction::xPosition},
        {"yposition",&WizardAction::yPosition},{"zposition",&WizardAction::zPosition},
        {"xtargetposition",&WizardAction::xTargetPosition},{"ytargetposition",&WizardAction::yTargetPosition},
        {"ztargetposition",&WizardAction::zTargetPosition}};
    for(const auto& f:fields) a.*f.second=number(c,section,f.first);
    // Exact Chaos.exe 0x00591f6b: NumberOfActions accepts "Infinite" -> -1.
    if(const auto* rawCount=c.find(section,"numberofactions")) {
        const auto trimmed=trim(*rawCount);
        if(lower(trimmed)=="infinite") a.numberOfActions=-1;
        else a.numberOfActions=integer(trimmed,section+"/numberofactions");
    }
    a.nodeType=string(c,section,"nodetype",limits);a.targetNodeType=string(c,section,"targetnodetype",limits);
    a.destination=string(c,section,"destination",limits);a.spellTarget=string(c,section,"spelltarget",limits);
    return a;
}
}
WizardResult decodeWizard(const Bytes& bytes,const WizardLimits& limits,bool strictPe32V1000Data) {
    return guarded<WizardDefinition>([&] {
        cap(bytes.size(),limits.inputBytes);
        PersistenceLimits textLimits;textLimits.decodedBytes=limits.inputBytes;textLimits.lines=limits.lines;
        auto result=decodeConfig(uncomment(bytes),textLimits);
        if(const auto* error=std::get_if<PersistenceError>(&result)) throw *error;
        WizardDefinition w;w.config=std::get<Config>(std::move(result));w.source=bytes;
        const auto& c=w.config;
        if(!c.annotations.empty()) fail(PersistenceErrorCode::malformedData,c.annotations.front().first,"unexpected WZD non-property line");
        w.validWizardFile=flag(c,"header","validwizardfile");
        if(w.validWizardFile && !*w.validWizardFile) fail(PersistenceErrorCode::malformedData,0,"ValidWizardFile is false");
        auto name=string(c,"general","name",limits);
        if(!name || name->empty()) fail(PersistenceErrorCode::malformedData,0,"WZD requires a nonempty GENERAL/Name");
        w.stats.name=*name;w.stats.animationFile=string(c,"general","wizardanimfile",limits);
        const std::pair<const char*,std::optional<std::int32_t> WizardStats::*> fields[]={
            {"maxhealth",&WizardStats::maxHealth},{"maxmana",&WizardStats::maxMana},
            {"intelligence",&WizardStats::intelligence},{"magicresistance",&WizardStats::magicResistance},
            {"controllimit",&WizardStats::controlLimit},{"combatmodifier",&WizardStats::combatModifier},
            {"difficultymodifier",&WizardStats::difficultyModifier},{"aggressiveattack",&WizardStats::aggressiveAttack},
            {"cautiousattack",&WizardStats::cautiousAttack},{"occupypowerpoint",&WizardStats::occupyPowerPoint},
            {"collectmana",&WizardStats::collectMana},{"evadedetection",&WizardStats::evadeDetection},
            {"scout",&WizardStats::scout},{"retreat",&WizardStats::retreat},
            {"collectfood",&WizardStats::collectFood},{"protectwizard",&WizardStats::protectWizard},
            {"starttalismans_law",&WizardStats::startTalismansLaw},{"starttalismans_neutral",&WizardStats::startTalismansNeutral},
            {"starttalismans_chaos",&WizardStats::startTalismansChaos}};
        for(const auto& f:fields) w.stats.*f.second=number(c,"general",f.first);
        if(!w.stats.maxMana) fail(PersistenceErrorCode::malformedData,0,"WZD requires GENERAL/MaxMana");
        std::size_t entries=0;
        for(const auto& s:c.sections) {
            if(s.first.rfind("item_",0)==0) {
                cap(++entries,limits.entries);
                const auto id=index(s.first.substr(5),limits);
                if(!w.items.emplace(id,WizardItem{flag(c,s.first,"hasit"),flag(c,s.first,"researched")}).second)
                    fail(PersistenceErrorCode::malformedData,0,"duplicate numeric item index");
            } else if(s.first.rfind("action_",0)==0) {
                cap(++entries,limits.entries);
                const auto id=index(s.first.substr(7),limits);
                if(!w.actions.emplace(id,action(c,s.first,limits)).second)
                    fail(PersistenceErrorCode::malformedData,0,"duplicate numeric action index");
            }
        }
        auto selections=[&](const char* section,const std::string& prefix,std::map<std::uint32_t,bool>& destination) {
            const auto found=c.sections.find(section);if(found==c.sections.end()) return;
            for(const auto& entry:found->second) {
                if(entry.first.rfind(prefix,0)!=0) continue; // Unknown fields stay in Config.
                cap(++entries,limits.entries);
                const auto id=index(entry.first.substr(prefix.size()),limits);
                if(!destination.emplace(id,boolean(entry.second,entry.first)).second)
                    fail(PersistenceErrorCode::malformedData,0,"duplicate numeric selection index");
            }
        };
        selections("start_spells","spell_",w.startSpells);selections("start_objects","object_",w.startObjects);
        selections("start_magic_items","mitem_",w.startMagicItems);
        // INTENTIONAL NATIVE FIX (RBF-09, see docs/retail-bug-fixes.md):
        // Official UK SP1 (v1.100) renames Dinas Emrys's Wizards/Medieval164.wzd
        // from "Lucan" to "UndeadLucan" so the Wizard-difficulty secret ending
        // deploys Lucan even after his earlier death in Carbonek.
        if (!strictPe32V1000Data &&
            w.stats.name == "Lucan" &&
            w.stats.maxHealth == 1000 &&
            w.stats.maxMana == 250 &&
            w.stats.difficultyModifier == 0 &&
            w.stats.occupyPowerPoint == 105 &&
            w.stats.animationFile && *w.stats.animationFile == "Lucan") {
            w.stats.name = "UndeadLucan";
        }
        return w;
    });
}
WizardResult loadWizard(AssetFile& file,const WizardLimits& limits,bool strictPe32V1000Data) {
    PersistenceLimits inputLimits;inputLimits.inputBytes=limits.inputBytes;
    return persistence_detail::load<WizardDefinition>(file,inputLimits,[&](const Bytes& bytes){return decodeWizard(bytes,limits,strictPe32V1000Data);});
}
Pe32LoadedWizard normalizePe32WizardLoad(const WizardDefinition& def, bool demoMode) {
    Pe32LoadedWizard out;
    out.name = def.stats.name;
    out.magicItems.fill(-1);
    // Exact Chaos.exe 0x00590e1a..0x00590f1e (G02): non-zero stat overwrite guard.
    auto overwriteNonZero = [](std::int32_t& dst, const std::optional<std::int32_t>& src) {
        if (src && *src != 0) dst = *src;
    };
    overwriteNonZero(out.maxHealth, def.stats.maxHealth);
    overwriteNonZero(out.maxMana, def.stats.maxMana);
    overwriteNonZero(out.intelligence, def.stats.intelligence);
    overwriteNonZero(out.magicResistance, def.stats.magicResistance);
    overwriteNonZero(out.controlLimit, def.stats.controlLimit);
    overwriteNonZero(out.combatModifier, def.stats.combatModifier);
    overwriteNonZero(out.difficultyModifier, def.stats.difficultyModifier);

    // Exact Chaos.exe 0x00591200..0x00591321 (G03/G04): demo-mode magic item allowlist
    // {1, 2, 3, 4, 17} and 25-slot deduplicating insert.
    auto demoMagicItemAllowed = [](std::uint32_t id) {
        return id == 1u || id == 2u || id == 3u || id == 4u || id == 17u;
    };
    for (const auto& [id, enabled] : def.startMagicItems) {
        if (!enabled) continue;
        if (demoMode && !demoMagicItemAllowed(id)) continue;
        const auto itemId = static_cast<std::int32_t>(id);
        bool duplicate = false;
        std::size_t freeSlot = kPe32WizardMaxKnownMagicItems;
        for (std::size_t i = 0; i < kPe32WizardMaxKnownMagicItems; ++i) {
            if (out.magicItems[i] == itemId) { duplicate = true; break; }
            if (out.magicItems[i] == -1 && freeSlot == kPe32WizardMaxKnownMagicItems)
                freeSlot = i;
        }
        if (!duplicate && freeSlot < kPe32WizardMaxKnownMagicItems)
            out.magicItems[freeSlot] = itemId;
    }

    // Exact Chaos.exe 0x0059156e (G05): START_OBJECTS 42-slot (0x2a) cap.
    for (const auto& [id, enabled] : def.startObjects) {
        if (!enabled) continue;
        if (out.startObjects.size() >= kPe32WizardMaxStartObjects) break;
        out.startObjects.push_back(id);
    }

    // Exact Chaos.exe 0x005916ef..0x005920ee (G06/G07): ACTION_01..10 Valid=TRUE gate,
    // SpellType clamp (<=0 || >=104 -> -1), WaitingTime*17, Infinite->-1, (Rating-50)/50, Interrupt.
    for (const auto& [slotId, act] : def.actions) {
        if (slotId < 1u || slotId > kPe32WizardMaxActions) continue;
        if (!act.valid || !*act.valid) continue;
        Pe32LoadedWizardAction outAct;
        outAct.slot = slotId;
        outAct.valid = true;
        outAct.interrupt = act.interrupt.value_or(false);
        outAct.beginTime = act.beginTime.value_or(0);
        outAct.endTime = act.endTime.value_or(0);
        outAct.dependency = act.dependency.value_or(0);
        outAct.waitingTimeTicks = act.waitingTime.value_or(0) * 17;
        outAct.numberOfActions = act.numberOfActions.value_or(0);
        outAct.rating = act.rating ? ((*act.rating - 50) / 50) : 0;
        const std::int32_t rawSpell = act.spellType.value_or(-1);
        outAct.spellType = (rawSpell > 0 && rawSpell < kPe32WizardSpellIdMaxExclusive)
                               ? rawSpell
                               : -1;
        outAct.health = act.health.value_or(0);
        outAct.mana = act.mana.value_or(0);
        outAct.sectionId = act.sectionId.value_or(0);
        outAct.spellTargetId = act.spellTargetId.value_or(0);
        outAct.xPosition = act.xPosition.value_or(0);
        outAct.yPosition = act.yPosition.value_or(0);
        outAct.zPosition = act.zPosition.value_or(0);
        outAct.xTargetPosition = act.xTargetPosition.value_or(0);
        outAct.yTargetPosition = act.yTargetPosition.value_or(0);
        outAct.zTargetPosition = act.zTargetPosition.value_or(0);
        out.actions.push_back(outAct);
    }
    return out;
}
}
