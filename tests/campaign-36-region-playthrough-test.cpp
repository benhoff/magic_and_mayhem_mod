#include "encrypted_cfg_catalog.hpp"
#include "grimoire_catalog.hpp"
#include "persistence.hpp"
#include "region_recipe.hpp"
#include "scenario_script.hpp"
#include "wizard.hpp"
#include "simulation/campaign_playthrough.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mnm::assets;
using namespace mnm::game;

void require(bool cond, const std::string& msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

std::string normalizeSubpath(std::string p) {
    for (char& c : p) {
        if (c == '\\')
            c = '/';
    }
    while (!p.empty() && p.back() == '/')
        p.pop_back();
    return p;
}

struct LoadedRegionAssets {
    RealmScenarioRegion region;
    RegionRecipe recipe;
    ScenarioScript script;
    ScenarioAreaIndex areas;
    std::size_t evtFilesLoaded = 0;
};

LoadedRegionAssets loadInstalledRegion(AssetStore& store,
                                       const std::string& realm,
                                       std::uint32_t localRegionId) {
    LoadedRegionAssets out;
    const std::string cfgPath = "Realms/" + realm + "/" + realm + ".cfg";
    auto realmFile = store.open(cfgPath);
    require(std::holds_alternative<std::unique_ptr<AssetFile>>(realmFile),
            "open realm cfg: " + cfgPath);
    auto realmDecoded = loadRealmScenarioCatalog(*std::get<std::unique_ptr<AssetFile>>(realmFile));
    require(std::holds_alternative<RealmScenarioCatalog>(realmDecoded),
            "decode realm scenario catalog: " + cfgPath);

    bool foundRegion = false;
    for (const auto& r : std::get<RealmScenarioCatalog>(realmDecoded).regions) {
        if (r.id == localRegionId) {
            out.region = r;
            foundRegion = true;
            break;
        }
    }
    require(foundRegion, "region found in realm scenario catalog: " + realm + " " +
                             std::to_string(localRegionId));

    auto recipeFile = store.open(cfgPath);
    require(std::holds_alternative<std::unique_ptr<AssetFile>>(recipeFile),
            "reopen realm cfg for recipes: " + cfgPath);
    auto recipeDecoded = loadRegionRecipes(*std::get<std::unique_ptr<AssetFile>>(recipeFile));
    require(std::holds_alternative<std::vector<RegionRecipe>>(recipeDecoded),
            "decode region recipes: " + cfgPath);
    bool foundRecipe = false;
    for (const auto& rec : std::get<std::vector<RegionRecipe>>(recipeDecoded)) {
        if (rec.id == localRegionId) {
            out.recipe = rec;
            foundRecipe = true;
            break;
        }
    }
    require(foundRecipe, "region recipe found: " + realm + " " + std::to_string(localRegionId));

    const std::string scriptPath =
        "Realms/" + realm + "/" + realm + "Script" + std::to_string(localRegionId) + ".CFG";
    auto scriptFile = store.open(scriptPath);
    require(std::holds_alternative<std::unique_ptr<AssetFile>>(scriptFile),
            "open region script: " + scriptPath);
    auto scriptDecoded = loadScenarioScript(*std::get<std::unique_ptr<AssetFile>>(scriptFile));
    require(std::holds_alternative<ScenarioScript>(scriptDecoded),
            "decode region script: " + scriptPath);
    out.script = std::get<ScenarioScript>(std::move(scriptDecoded));

    const std::string baseDir = normalizeSubpath(out.recipe.path);
    std::set<std::uint32_t> indexedSections;
    for (const auto& sp : out.recipe.specific) {
        char secBuf[16];
        std::snprintf(secBuf, sizeof(secBuf), "%02u", sp.section);
        const std::string evtPath = baseDir + "/" + out.recipe.prefix + secBuf + ".evt";
        auto evtFile = store.open(evtPath);
        if (!std::holds_alternative<std::unique_ptr<AssetFile>>(evtFile))
            continue;
        auto evtDecoded = loadEvt(*std::get<std::unique_ptr<AssetFile>>(evtFile));
        require(std::holds_alternative<EvtAsset>(evtDecoded), "decode section evt: " + evtPath);
        const int col = sp.column >= 0 ? sp.column : 0;
        const int row = sp.row >= 0 ? sp.row : 0;
        const int rot = sp.rotation >= 0 ? sp.rotation : 0;
        out.areas.addEvtAsset(std::get<EvtAsset>(evtDecoded), {col * 20, row * 20, 0}, rot, 20, 20);
        indexedSections.insert(sp.section);
        ++out.evtFilesLoaded;
    }
    for (const auto& rnd : out.recipe.random) {
        if (indexedSections.count(rnd.section))
            continue;
        char secBuf[16];
        std::snprintf(secBuf, sizeof(secBuf), "%02u", rnd.section);
        const std::string evtPath = baseDir + "/" + out.recipe.prefix + secBuf + ".evt";
        auto evtFile = store.open(evtPath);
        if (!std::holds_alternative<std::unique_ptr<AssetFile>>(evtFile))
            continue;
        auto evtDecoded = loadEvt(*std::get<std::unique_ptr<AssetFile>>(evtFile));
        if (std::holds_alternative<EvtAsset>(evtDecoded)) {
            out.areas.addEvtAsset(std::get<EvtAsset>(evtDecoded), {0, 0, 0}, 0, 20, 20);
            indexedSections.insert(rnd.section);
            ++out.evtFilesLoaded;
        }
    }
    return out;
}

PlaythroughMissionStep makeKillStep(std::uint32_t atTick, const std::string& bossName) {
    PlaythroughMissionStep s;
    s.atTick = atTick;
    s.actorName = bossName;
    s.ensureActorPresent = true;
    s.spawnArmy = bossName;
    s.spawnWizard = true;
    s.setStatus = ScenarioCharacterStatus::deadInBattle;
    return s;
}

void configureRegionMissionPlan(std::uint32_t realmIdx,
                                std::uint32_t localId,
                                PlaythroughMissionInput& in) {
    in.totalTicks = 35;
    in.snapshotRoundTripTick = 12;

    // Activate one real artifact from objects.cfg on tick 5 in every region to exercise
    // ArtifactCatalog + ActiveArtifactEffect + Ch 7 Grimoire discovery across the campaign.
    {
        PlaythroughMissionStep art;
        art.atTick = 5;
        const std::array<std::uint32_t, 6> sampleArts = {0u, 7u, 8u, 19u, 21u, 26u};
        const std::uint32_t gid = *globalCampaignRegionId(realmIdx, localId);
        art.activateArtifactId = sampleArts[(gid - 1u) % sampleArts.size()];
        art.activateAsWizard = (*art.activateArtifactId == 19u);
        in.steps.push_back(std::move(art));
    }

    if (realmIdx == 0u) {
        // Celtic 1..8
        switch (localId) {
        case 1: {
            // Forest of Pain: talk to Camulos, kill Camulos (EVENT_16 portal), Camulos exits (EVENT_21 +40 XP).
            in.totalTicks = 45;
            PlaythroughMissionStep spawnCam;
            spawnCam.atTick = 4;
            spawnCam.actorName = "Camulos";
            spawnCam.ensureActorPresent = true;
            spawnCam.moveToArea = "CF54 PoP";
            in.steps.push_back(spawnCam);

            PlaythroughMissionStep approach;
            approach.atTick = 5;
            approach.moveToArea = "CF54 PoP";
            in.steps.push_back(approach);

            in.steps.push_back(makeKillStep(18, "Camulos"));

            PlaythroughMissionStep exitCam;
            exitCam.atTick = 22;
            exitCam.actorName = "Camulos";
            exitCam.setStatus = ScenarioCharacterStatus::exitedFromBattle;
            in.steps.push_back(exitCam);
            break;
        }
        case 2: {
            // Plains of Greenhenge: pick up Tincal (99 -> EVENT_40 ItemGained=2 + 40 XP) & kill Camulos.
            PlaythroughMissionStep tincal;
            tincal.atTick = 6;
            tincal.giveArtefact = 99;
            in.steps.push_back(tincal);
            in.steps.push_back(makeKillStep(18, "Camulos"));
            break;
        }
        case 3:
            in.steps.push_back(makeKillStep(18, "Lutheron"));
            break;
        case 4: {
            // Fiddlers Green: pick up Clover (106 -> EVENT_43 ItemGained=9) & kill Yeorick.
            PlaythroughMissionStep clover;
            clover.atTick = 6;
            clover.giveArtefact = 106;
            in.steps.push_back(clover);
            in.steps.push_back(makeKillStep(18, "Yeorick"));
            break;
        }
        case 5:
            in.steps.push_back(makeKillStep(18, "Lutheron"));
            break;
        case 6: {
            // Misty Marshes (global 6): kill Dagda -> EVENT_47/65/100 (PrePause=15) -> pick up Holy Grail (120) -> EVENT_44 timed portal!
            in.totalTicks = 45;
            in.snapshotRoundTripTick = 16;
            in.steps.push_back(makeKillStep(4, "Dagda"));
            PlaythroughMissionStep grail;
            grail.atTick = 26;
            grail.giveArtefact = 120;
            in.steps.push_back(grail);
            in.extraGainedItems.push_back(120); // Holy Grail
            break;
        }
        case 7: {
            // Woodman's Hall: Percival meets Cornelius (triggers EVENT_6 RegionComplete=6) & kill Elidor.
            PlaythroughMissionStep perc;
            perc.atTick = 4;
            perc.actorName = "Percival";
            perc.ensureActorPresent = true;
            perc.spawnArmy = "Percival";
            perc.spawnWizard = false;
            perc.spawnSpeciesId = 5;
            perc.moveNearActor = "Cornelius";
            in.steps.push_back(perc);
            in.steps.push_back(makeKillStep(18, "Elidor"));
            break;
        }
        case 8:
            // Joyous Garde: kill Overlord -> EVENT_125 portal -> Celtic conquered!
            in.steps.push_back(makeKillStep(18, "Overlord"));
            break;
        default:
            break;
        }
    } else if (realmIdx == 1u) {
        // Greek 1..12
        switch (localId) {
        case 1:
            in.steps.push_back(makeKillStep(18, "Odysseus"));
            break;
        case 2:
            in.steps.push_back(makeKillStep(18, "Aeolus"));
            break;
        case 3:
            in.steps.push_back(makeKillStep(18, "Ariadne"));
            break;
        case 4: {
            // Delphi: drop Redcap jewel (20) at GV09 Redcap Jewel Depot (EVENT_50) & kill Gaea.
            PlaythroughMissionStep jewel;
            jewel.atTick = 6;
            jewel.dropArtefactAtArea = std::make_pair(20, std::string("GV09 Redcap Jewel Depot"));
            in.steps.push_back(jewel);
            in.steps.push_back(makeKillStep(18, "Gaea"));
            break;
        }
        case 5:
            in.totalTicks = 55;
            in.steps.push_back(makeKillStep(18, "Philoctetes"));
            break;
        case 6:
            in.steps.push_back(makeKillStep(18, "Charon"));
            break;
        case 7:
            in.steps.push_back(makeKillStep(18, "Cadmus"));
            break;
        case 8: {
            // Colchis: acquire Golden Fleece (121) & kill Medea.
            PlaythroughMissionStep fleece;
            fleece.atTick = 6;
            fleece.giveArtefact = 121;
            in.steps.push_back(fleece);
            in.steps.push_back(makeKillStep(18, "Medea"));
            in.extraGainedItems.push_back(121); // Golden Fleece
            break;
        }
        case 9: {
            // Thessaly: Cornelius creature presses GM01 Button trigger -> EVENT_112 -> EVENT_94 portal!
            PlaythroughMissionStep btn;
            btn.atTick = 18;
            btn.actorName = "Cornelius_Brownie";
            btn.ensureActorPresent = true;
            btn.spawnArmy = "Cornelius";
            btn.spawnWizard = false;
            btn.spawnSpeciesId = 1;
            btn.moveToArea = "GM01 Button trigger";
            in.steps.push_back(btn);
            break;
        }
        case 10: {
            // Elysium: kill Ixion & Sisyphus -> EVENT_60/61 (PrePause=25) -> dialogue 25..35 -> EVENT_36 portal!
            in.totalTicks = 85;
            in.snapshotRoundTripTick = 35;
            in.steps.push_back(makeKillStep(4, "Ixion"));
            in.steps.push_back(makeKillStep(4, "Sisyphus"));
            break;
        }
        case 11:
            in.steps.push_back(makeKillStep(18, "Medea"));
            break;
        case 12: {
            // Knossos: visit GL11 Law trigger (verifies persisted LAW alignment EVENT_79) & kill Medea.
            PlaythroughMissionStep lawStep;
            lawStep.atTick = 6;
            lawStep.moveToArea = "GL11 Law trigger";
            in.steps.push_back(lawStep);
            in.steps.push_back(makeKillStep(18, "Medea"));
            break;
        }
        default:
            break;
        }
    } else {
        // Medieval 1..16
        switch (localId) {
        case 1: {
            // Carbonek: approach Gurgurant -> EVENT_43 (PrePause=40) -> 44 -> 45 -> EVENT_48 portal!
            in.totalTicks = 65;
            in.snapshotRoundTripTick = 25;
            PlaythroughMissionStep gurg;
            gurg.atTick = 4;
            gurg.actorName = "Gurgurant";
            gurg.ensureActorPresent = true;
            gurg.spawnArmy = "Gurgurant";
            gurg.spawnWizard = true;
            gurg.moveNearActor = "Cornelius";
            in.steps.push_back(gurg);
            break;
        }
        case 2:
            // The Dark Forest: timed portal EVENT_11 opens automatically for difficulty 1.
            break;
        case 3: {
            // Fountain of Youth: move Cornelius to M203 Zap Cornelius -> EVENT_60 portal.
            PlaythroughMissionStep zap;
            zap.atTick = 18;
            zap.moveToArea = "M203 Zap Cornelius";
            in.steps.push_back(zap);
            break;
        }
        case 4:
            in.steps.push_back(makeKillStep(18, "Mordred"));
            break;
        case 5:
            in.steps.push_back(makeKillStep(18, "Evrain"));
            break;
        case 6:
            in.steps.push_back(makeKillStep(18, "Esclados"));
            break;
        case 7:
            in.steps.push_back(makeKillStep(18, "Felerina"));
            break;
        case 8:
            in.totalTicks = 90;
            in.steps.push_back(makeKillStep(18, "Lucan"));
            break;
        case 9:
            // Camelot (global 29): kill Mordred & collect Emerald Tablet (122).
            in.steps.push_back(makeKillStep(18, "Mordred"));
            in.extraGainedItems.push_back(122); // Emerald Tablet
            break;
        case 10:
            in.steps.push_back(makeKillStep(18, "Malduc"));
            break;
        case 11:
            in.steps.push_back(makeKillStep(18, "Brasitas"));
            break;
        case 12:
            in.totalTicks = 55;
            in.steps.push_back(makeKillStep(18, "Morgause"));
            break;
        case 13:
            in.totalTicks = 60;
            in.steps.push_back(makeKillStep(18, "Valerin"));
            break;
        case 14: {
            // Carleon (global 34): cure Ariadne at altar (EVENT_48..59 -> 25x lightning EVENT_60 -> EVENT_61 -> EVENT_73) & kill Mordred -> EVENT_87 portal!
            in.totalTicks = 160;
            in.snapshotRoundTripTick = 60;
            PlaythroughMissionStep ariAltar;
            ariAltar.atTick = 4;
            ariAltar.actorName = "Ariadne";
            ariAltar.ensureActorPresent = true;
            ariAltar.spawnArmy = "Ariadne";
            ariAltar.spawnWizard = true;
            ariAltar.moveToArea = "MV00 Near Altar";
            in.steps.push_back(ariAltar);

            PlaythroughMissionStep cornNearAri;
            cornNearAri.atTick = 5;
            cornNearAri.moveNearActor = "Ariadne";
            in.steps.push_back(cornNearAri);

            PlaythroughMissionStep ariHere;
            ariHere.atTick = 20;
            ariHere.actorName = "Ariadne";
            ariHere.moveToArea = "MV00 Ariadne Here";
            in.steps.push_back(ariHere);

            in.steps.push_back(makeKillStep(140, "Mordred"));
            break;
        }
        case 15:
            // Caer Llewelyn: EVENT_2 portal opens immediately.
            break;
        case 16:
            // Dinas Emrys (global 36): kill LawOverlord -> EVENT_91 portal -> campaign victory!
            in.steps.push_back(makeKillStep(18, "LawOverlord"));
            break;
        default:
            break;
        }
    }
}

void testInstalledFull36RegionPlaythrough(AssetStore& store) {
    // Load real starter wizard, Grimoire.txt, SpellRecipeCatalog (mitems+spells), and ObjectCatalog (objects.cfg).
    auto wizFile = store.open("Wizards/_start.wzd");
    require(std::holds_alternative<std::unique_ptr<AssetFile>>(wizFile), "open Wizards/_start.wzd");
    auto wizDecoded = loadWizard(*std::get<std::unique_ptr<AssetFile>>(wizFile));
    require(std::holds_alternative<WizardDefinition>(wizDecoded), "decode _start.wzd");
    const auto starter = wizardProfileFromDefinition(std::get<WizardDefinition>(wizDecoded));

    auto grimoireRes = loadGrimoireCatalog(store);
    require(std::holds_alternative<GrimoireCatalog>(grimoireRes), "load installed Grimoire.txt");
    const auto& grimoireCatalog = std::get<GrimoireCatalog>(grimoireRes);

    auto recipeRes = loadSpellRecipeCatalog(store);
    require(std::holds_alternative<SpellRecipeCatalog>(recipeRes),
            "load installed mitems.cfg + spells.cfg");
    const auto& recipes = std::get<SpellRecipeCatalog>(recipeRes);

    auto objRes = loadObjectCatalog(store);
    require(std::holds_alternative<ObjectCatalog>(objRes), "load installed objects.cfg");
    const auto artifactCatalog = buildArtifactCatalog(std::get<ObjectCatalog>(objRes));
    require(artifactCatalog.artifacts.size() == 123u, "123 installed artifacts built");

    auto session = CampaignPlaythroughSession::startNew(
        canonicalInstalledCampaignTopology(),
        starter,
        CampaignDifficulty::apprentice,
        recipes,
        artifactCatalog);

    const char* realmNames[3] = {"Celtic", "Greek", "Medieval"};
    const std::array<std::vector<std::uint32_t>, 3> traversalOrders = {
        std::vector<std::uint32_t>{1, 2, 3, 4, 5, 6, 7, 8},
        std::vector<std::uint32_t>{1, 2, 3, 4, 5, 6, 7, 10, 8, 9, 11, 12},
        std::vector<std::uint32_t>{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16},
    };

    std::size_t totalRegionsCleared = 0;
    std::size_t totalEventsCompleted = 0;
    std::size_t totalPortalsOpened = 0;
    std::size_t totalEvtFilesLoaded = 0;
    std::size_t totalSpellsResearched = 0;

    for (std::uint32_t realmIdx = 0; realmIdx < 3u; ++realmIdx) {
        require(session.progression().activeRealmIndex() == realmIdx,
                "active realm matches walkthrough stage");
        for (std::uint32_t localId : traversalOrders[realmIdx]) {
            const auto loaded = loadInstalledRegion(store, realmNames[realmIdx], localId);
            totalEvtFilesLoaded += loaded.evtFilesLoaded;

            PlaythroughMissionInput in;
            in.realmIndex = realmIdx;
            in.localRegionId = localId;
            in.script = loaded.script;
            in.areas = loaded.areas;
            in.diplomacy = ScenarioDiplomacyState::fromRegion(loaded.region);
            in.victory = true;
            in.bonusBaseExperience = 10u; // Ensures steady XP progression alongside real script XP
            in.autoAdvanceRealmOnConquest = true;
            in.autoEquipAndResearch = true;
            in.maxSpellsToResearch = 1;
            in.verifyCampaignRoundTrip = true;
            configureRegionMissionPlan(realmIdx, localId, in);

            const auto rep = session.runMission(in);
            const std::string tag =
                std::string(realmNames[realmIdx]) + " " + std::to_string(localId) +
                " (" + rep.regionName + ")";
            require(rep.settlement.applied && rep.settlement.firstClear,
                    tag + ": first clear settled");
            require(rep.portalsOpened >= 1u, tag + ": at least one real scripted PORTAL opened");
            require(rep.scenarioSnapshotVerified && rep.scenarioSnapshotBytes > 0u,
                    tag + ": cold MNMSCR01 v2 snapshot parity verified");
            require(rep.campaignSnapshotVerified && rep.campaignSnapshotBytes > 0u,
                    tag + ": cold MNMCAMP v6 snapshot parity verified");
            require(rep.artifactsActivated == 1u, tag + ": real objects.cfg artifact activated");

            // Spot-check canonical story/branch assertions during the live walkthrough:
            if (realmIdx == 0u && localId == 1u) {
                require(rep.hasCompletedEvent(16) && rep.hasCompletedEvent(21) &&
                            rep.rawScriptExperience == 50,
                        "Celtic 1 Forest of Pain: Camulos portal + 50 script XP");
                // Upgrade Law talisman after Celtic 1 so Cornelius carries LAW alignment to Knossos!
                require(session.mutableProgression().upgradeAttribute(WizardAttribute::talismanLaw),
                        "upgrade Law talisman after Celtic 1");
                require(session.verifyColdCampaignRoundTrip(),
                        "cold MNMCAMP v6 after Law talisman upgrade");
                require(session.progression().playerAlignmentLabel() == "LAW",
                        "LAW alignment persists across cold MNMCAMP v6 reload");
            }
            if (realmIdx == 0u && localId == 2u) {
                require(rep.hasCompletedEvent(40) &&
                            std::find(rep.settlement.newIngredients.begin(),
                                      rep.settlement.newIngredients.end(), 2u) !=
                                rep.settlement.newIngredients.end(),
                        "Celtic 2: Tincal (2) acquired from real EVENT_40");
            }
            if (realmIdx == 0u && localId == 4u) {
                require(rep.hasCompletedEvent(43) &&
                            std::find(rep.settlement.newIngredients.begin(),
                                      rep.settlement.newIngredients.end(), 9u) !=
                                rep.settlement.newIngredients.end(),
                        "Celtic 4: Clover (9) acquired from real EVENT_43");
            }
            if (realmIdx == 0u && localId == 6u) {
                require(rep.hasCompletedEvent(44) && rep.hasCompletedEvent(65) &&
                            rep.hasCompletedEvent(100),
                        "Celtic 6 Misty Marshes: Dagda + Grail + difficulty-1 timed portal EVENT_44");
            }
            if (realmIdx == 0u && localId == 7u) {
                require(rep.hasCompletedEvent(6),
                        "Celtic 7 Woodman's Hall: RegionComplete=6 fired after conquering Celtic 6");
            }
            if (realmIdx == 0u && localId == 8u) {
                require(rep.settlement.realmConquered && rep.advancedToNextRealm &&
                            session.progression().activeRealmIndex() == 1u,
                        "Celtic 8 Joyous Garde conquered Celtic and advanced to Greek");
            }
            if (realmIdx == 1u && localId == 12u) {
                require(rep.hasCompletedEvent(79) && rep.hasCompletedEvent(188) &&
                            rep.settlement.realmConquered && rep.advancedToNextRealm &&
                            session.progression().activeRealmIndex() == 2u,
                        "Greek 12 Knossos: persisted LAW branch EVENT_79 + Medea portal + advanced to Medieval");
            }
            if (realmIdx == 2u && localId == 12u) {
                require(!rep.hasCompletedEvent(1) && !rep.hasCompletedEvent(3),
                        "Medieval 12 Gaste Forest: RegionIncomplete=29 suppressed after Camelot (29)");
            }
            if (realmIdx == 2u && localId == 13u) {
                require(!rep.hasCompletedEvent(1) && rep.hasCompletedEvent(4),
                        "Medieval 13 Tangled Wood: RegionIncomplete=29 suppressed while RegionIncomplete=34 fired");
            }
            if (realmIdx == 2u && localId == 14u) {
                require(rep.hasCompletedEvent(73) && rep.hasCompletedEvent(87),
                        "Medieval 14 Carleon: cured Ariadne (EVENT_73) + Mordred portal (EVENT_87)");
            }
            if (realmIdx == 2u && localId == 16u) {
                require(rep.hasCompletedEvent(91) && rep.settlement.realmConquered &&
                            rep.settlement.campaignCompleted,
                        "Medieval 16 Dinas Emrys: LawOverlord portal + campaign completed");
            }

            ++totalRegionsCleared;
            totalEventsCompleted += rep.completedEventCount;
            totalPortalsOpened += rep.portalsOpened;
            totalSpellsResearched += rep.researchedSpells.size();
        }
    }

    require(totalRegionsCleared == kTotalCampaignRegions, "cleared all 36 campaign regions");
    require(totalPortalsOpened >= 36u, "opened >= 36 real scripted portals across campaign");
    require(totalEvtFilesLoaded >= 100u, "indexed real EVT files across all 3 realms");
    require(session.progression().completed() &&
                session.progression().completedRegionCount() == 36u,
            "campaign progression reached 36/36 completed");

    const auto artSummary = session.artifactSummary();
    require(artSummary.hasGrail && artSummary.hasGoldenFleece && artSummary.hasEmeraldTablet,
            "Holy Grail (120), Golden Fleece (121), and Emerald Tablet (122) persisted through campaign end");

    // Verify GrimoireKnowledgeBook against real installed Interface/Grimoire/Grimoire.txt!
    const auto book = session.grimoireBook();
    const auto chapterSummaries = book.summarizeAgainstCatalog(grimoireCatalog);
    require(!chapterSummaries.empty(), "Grimoire chapter summaries computed against Grimoire.txt");
    std::size_t celticVisible = 0, greekVisible = 0, medievalVisible = 0;
    std::size_t creaturesVisible = 0, spellsVisible = 0, ingredientsVisible = 0, artifactsVisible = 0;
    for (const auto& cs : chapterSummaries) {
        if (cs.chapter == 1) celticVisible = cs.visibleSections;
        if (cs.chapter == 2) greekVisible = cs.visibleSections;
        if (cs.chapter == 3) medievalVisible = cs.visibleSections;
        if (cs.chapter == 4) creaturesVisible = cs.visibleSections;
        if (cs.chapter == 5) spellsVisible = cs.visibleSections;
        if (cs.chapter == 6) ingredientsVisible = cs.visibleSections;
        if (cs.chapter == 7) artifactsVisible = cs.visibleSections;
    }
    require(celticVisible == 8u && greekVisible == 12u && medievalVisible == 16u,
            "all 36 realm regions discovered in real Grimoire.txt chapters 1..3");
    require(creaturesVisible >= 10u && spellsVisible >= 5u &&
                ingredientsVisible >= 5u && artifactsVisible >= 8u,
            "real Grimoire.txt chapters 4..7 populated from live 36-region playthrough");
    require(totalSpellsResearched >= 2u, "SpellResearch researched spells during campaign");

    std::cout << "  36-region walkthrough: " << totalRegionsCleared << " regions, "
              << totalPortalsOpened << " portals, " << totalEventsCompleted << " script events, "
              << totalEvtFilesLoaded << " EVT sections, " << book.unlockedCount()
              << " Grimoire entries, " << totalSpellsResearched << " researched spells\n";
}

void testCrossRegionBranchMatrix(AssetStore& store) {
    // 1. Celtic 6 (Misty Marshes) -> Celtic 7 (Woodman's Hall) RegionComplete=6 BEFORE vs AFTER.
    {
        auto session = CampaignPlaythroughSession::startNew();
        // Unlock path 1 -> 2 -> 4 -> 5 -> 7 WITHOUT conquering Celtic 6!
        // Check adjacency: Celtic 1->3->5->7 (or 1->2->4->6->7). Let's check:
        // Celtic 1 -> 3 -> 5 -> 7 reaches Woodman's Hall (7) without touching Misty Marshes (6)!
        const std::vector<std::uint32_t> bypassPath = {1, 3, 5};
        std::uint64_t tok = 5000;
        for (std::uint32_t r : bypassPath) {
            require(session.mutableProgression().settleMission(
                        {0, r, 1, true, ++tok, 20, {}, {}, 0}).applied,
                    "bypass path to Celtic 7");
        }
        require(session.verifyColdCampaignRoundTrip(), "cold MNMCAMP v6 before Celtic 7 branch A");
        require(session.progression().canEnterRegion(0, 7) &&
                    !session.progression().isRegionCompleted(0, 6),
                "Celtic 7 reachable while Celtic 6 is incomplete");

        const auto c7 = loadInstalledRegion(store, "Celtic", 7);
        auto makeC7Input = [&](bool victory) {
            PlaythroughMissionInput in;
            in.realmIndex = 0;
            in.localRegionId = 7;
            in.script = c7.script;
            in.areas = c7.areas;
            in.diplomacy = ScenarioDiplomacyState::fromRegion(c7.region);
            in.totalTicks = 30;
            in.snapshotRoundTripTick = 12;
            in.victory = victory;
            PlaythroughMissionStep perc;
            perc.atTick = 4;
            perc.actorName = "Percival";
            perc.ensureActorPresent = true;
            perc.spawnArmy = "Percival";
            perc.spawnWizard = false;
            perc.spawnSpeciesId = 5;
            perc.moveNearActor = "Cornelius";
            in.steps.push_back(perc);
            return in;
        };

        // Branch A: Celtic 6 NOT complete -> EVENT_6 (RegionComplete=6) MUST NOT fire!
        auto c7BeforeIn = makeC7Input(/*victory=*/false);
        c7BeforeIn.attemptToken = ++tok;
        const auto repBefore = session.runMission(c7BeforeIn);
        require(!repBefore.hasCompletedEvent(6),
                "Branch A: Celtic 7 EVENT_6 stayed inactive while Celtic 6 incomplete");

        // Now conquer Celtic 6 (via 1 -> 2 -> 4 -> 6) and cold-reload MNMCAMP v6!
        for (std::uint32_t r : {2u, 4u, 6u}) {
            require(session.mutableProgression().settleMission(
                        {0, r, 1, true, ++tok, 20, {}, {}, 0}).applied,
                    "conquer Celtic 6");
        }
        require(session.verifyColdCampaignRoundTrip(), "cold MNMCAMP v6 after conquering Celtic 6");

        // Branch B: Celtic 6 NOW complete -> EVENT_6 (RegionComplete=6) MUST fire!
        auto c7AfterIn = makeC7Input(/*victory=*/true);
        c7AfterIn.attemptToken = ++tok;
        const auto repAfter = session.runMission(c7AfterIn);
        require(repAfter.hasCompletedEvent(6),
                "Branch B: Celtic 7 EVENT_6 fired after Celtic 6 conquered + cold MNMCAMP v6 reload");
    }

    // 2. Medieval 9 (Camelot = 29) & Medieval 14 (Carleon = 34) -> Medieval 12 & 13 RegionIncomplete matrix.
    {
        auto session = CampaignPlaythroughSession::startNew();
        std::uint64_t tok = 6000;
        // Fast-forward Celtic & Greek to Medieval.
        for (std::uint32_t r = 1; r <= 8; ++r)
            require(session.mutableProgression().settleMission({0, r, 1, true, ++tok, 10, {}, {}, 0}).applied, "c");
        require(session.mutableProgression().advanceToNextRealm(), "to Greek");
        for (std::uint32_t r : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 10u, 8u, 9u, 11u, 12u})
            require(session.mutableProgression().settleMission({1, r, 1, true, ++tok, 10, {}, {}, 0}).applied, "g");
        require(session.mutableProgression().advanceToNextRealm(), "to Medieval");

        // Reach Medieval 12 & 13 WITHOUT conquering Camelot (9 -> global 29) or Carleon (14 -> global 34):
        // Check adjacency: 1 -> 2 -> 4 -> 6 -> 8 -> 10 -> 11 -> 12 -> 13 (let's use 1..8, 10, 11).
        for (std::uint32_t r : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 10u, 11u}) {
            require(session.mutableProgression().settleMission(
                        {2, r, 1, true, ++tok, 10, {}, {}, 0}).applied,
                    "reach Medieval 12/13 without Camelot (9) or Carleon (14)");
        }
        require(session.verifyColdCampaignRoundTrip(), "cold MNMCAMP v6 pre-Camelot/Carleon");
        require(session.progression().canEnterRegion(2, 12), "Medieval 12 reachable before Camelot");

        const auto med12 = loadInstalledRegion(store, "Medieval", 12);
        const auto med13 = loadInstalledRegion(store, "Medieval", 13);

        auto runProbe = [&](std::uint32_t localId, const LoadedRegionAssets& assets, bool victory) {
            PlaythroughMissionInput in;
            in.realmIndex = 2;
            in.localRegionId = localId;
            in.script = assets.script;
            in.areas = assets.areas;
            in.diplomacy = ScenarioDiplomacyState::fromRegion(assets.region);
            in.attemptToken = ++tok;
            in.totalTicks = 60;
            in.snapshotRoundTripTick = 10;
            in.victory = victory;
            return session.runMission(in);
        };

        // Branch A: Neither Camelot (29) nor Carleon (34) complete!
        const auto m12Before = runProbe(12, med12, /*victory=*/true);
        require(m12Before.hasCompletedEvent(1) && m12Before.hasCompletedEvent(3),
                "Branch A: Medieval 12 EVENT_1 & EVENT_3 (RegionIncomplete=29) fired before Camelot");
        require(session.progression().canEnterRegion(2, 13), "Medieval 13 reachable after 12");
        const auto m13Before = runProbe(13, med13, /*victory=*/false);
        require(m13Before.hasCompletedEvent(1) && m13Before.hasCompletedEvent(4),
                "Branch A: Medieval 13 EVENT_1 (RegionIncomplete=29) & EVENT_4 (RegionIncomplete=34) both fired");

        // Branch B: Conquer Camelot (9 -> global 29), cold-reload MNMCAMP v6, Carleon (14 -> global 34) still incomplete!
        require(session.mutableProgression().settleMission({2, 9, 1, true, ++tok, 20, {}, {}, 0}).applied,
                "conquer Camelot (global 29)");
        require(session.verifyColdCampaignRoundTrip(), "cold MNMCAMP v6 post-Camelot");
        const auto m12AfterCam = runProbe(12, med12, /*victory=*/true);
        require(!m12AfterCam.hasCompletedEvent(1) && !m12AfterCam.hasCompletedEvent(3),
                "Branch B: Medieval 12 RegionIncomplete=29 suppressed after Camelot");
        const auto m13AfterCam = runProbe(13, med13, /*victory=*/true);
        require(!m13AfterCam.hasCompletedEvent(1) && m13AfterCam.hasCompletedEvent(4),
                "Branch B: Medieval 13 suppressed EVENT_1 (29) while EVENT_4 (34) still fired");

        // Branch C: Conquer Carleon (14 -> global 34), cold-reload MNMCAMP v6 -> both suppressed!
        require(session.mutableProgression().settleMission({2, 14, 1, true, ++tok, 20, {}, {}, 0}).applied,
                "conquer Carleon (global 34)");
        require(session.verifyColdCampaignRoundTrip(), "cold MNMCAMP v6 post-Carleon");
        const auto m13AfterBoth = runProbe(13, med13, /*victory=*/true);
        require(!m13AfterBoth.hasCompletedEvent(1) && !m13AfterBoth.hasCompletedEvent(4),
                "Branch C: Medieval 13 suppressed both EVENT_1 (29) and EVENT_4 (34)");
    }

    // 3. Greek 12 (Knossos) LAW vs CHAOS alignment branch matrix across cold MNMCAMP v6 reload.
    {
        const auto knossos = loadInstalledRegion(store, "Greek", 12);
        for (bool isLaw : {true, false}) {
            auto session = CampaignPlaythroughSession::startNew();
            std::uint64_t tok = isLaw ? 7000 : 8000;
            for (std::uint32_t r = 1; r <= 8; ++r)
                require(session.mutableProgression().settleMission({0, r, 1, true, ++tok, 20, {}, {}, 0}).applied, "c");
            require(session.mutableProgression().upgradeAttribute(
                        isLaw ? WizardAttribute::talismanLaw : WizardAttribute::talismanChaos),
                    "upgrade Law or Chaos talisman");
            require(session.mutableProgression().advanceToNextRealm(), "to Greek");
            for (std::uint32_t r : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 10u, 8u, 9u, 11u})
                require(session.mutableProgression().settleMission({1, r, 1, true, ++tok, 10, {}, {}, 0}).applied, "g");
            require(session.verifyColdCampaignRoundTrip(), "cold MNMCAMP v6 before Knossos");
            require(session.progression().playerAlignmentLabel() == (isLaw ? "LAW" : "CHAOS"),
                    "Knossos alignment persisted across MNMCAMP v6 reload");

            PlaythroughMissionInput in;
            in.realmIndex = 1;
            in.localRegionId = 12;
            in.script = knossos.script;
            in.areas = knossos.areas;
            in.diplomacy = ScenarioDiplomacyState::fromRegion(knossos.region);
            in.totalTicks = 25;
            in.snapshotRoundTripTick = 10;
            PlaythroughMissionStep step1;
            step1.atTick = 4;
            step1.moveToArea = isLaw ? "GL11 Law trigger" : "GL11 Chaos trigger";
            in.steps.push_back(step1);

            if (!isLaw) {
                PlaythroughMissionStep step2;
                step2.atTick = 8;
                step2.moveToArea = "GL28 Law to lord";
                in.steps.push_back(step2);
            }

            const auto rep = session.runMission(in);
            if (isLaw) {
                require(rep.hasCompletedEvent(79) && !rep.hasCompletedEvent(78),
                        "Knossos LAW alignment fired EVENT_79 and skipped EVENT_78");
            } else {
                require(rep.hasCompletedEvent(78) && rep.hasFiredEvent(154) &&
                            !rep.hasCompletedEvent(79),
                        "Knossos CHAOS alignment fired EVENT_78 & NotAligned=LAW EVENT_154 and skipped EVENT_79");
            }
        }
    }

    // 4. Difficulty 0..3 Matrix across Celtic 6 (EVENT_43/44/45/46 Grail portal) & Medieval 2 (EVENT_10/11/12/13 timed portal).
    {
        const auto c6 = loadInstalledRegion(store, "Celtic", 6);
        const auto m2 = loadInstalledRegion(store, "Medieval", 2);
        const std::array<CampaignDifficulty, 4> diffs = {
            CampaignDifficulty::initiate,
            CampaignDifficulty::apprentice,
            CampaignDifficulty::adept,
            CampaignDifficulty::wizard,
        };
        const std::array<std::uint32_t, 4> expectedC6Portal = {43u, 44u, 45u, 46u};
        const std::array<std::uint32_t, 4> expectedM2Portal = {10u, 11u, 12u, 13u};
        const std::array<std::uint64_t, 4> expectedC6ScaledXp = {80u, 100u, 120u, 160u}; // 80 raw XP (30 Grail + 50 Dagda) * 100/125/150/200%

        for (std::size_t d = 0; d < 4u; ++d) {
            auto session = CampaignPlaythroughSession::startNew(
                canonicalInstalledCampaignTopology(),
                defaultStartingCorneliusProfile(),
                diffs[d]);
            std::uint64_t tok = 9000 + d * 100;
            for (std::uint32_t r : {1u, 2u, 5u}) {
                require(session.mutableProgression().settleMission(
                            {0, r, static_cast<std::uint32_t>(d), true, ++tok, 10, {}, {}, 0}).applied,
                        "unlock Celtic 6");
            }

            PlaythroughMissionInput c6In;
            c6In.realmIndex = 0;
            c6In.localRegionId = 6;
            c6In.script = c6.script;
            c6In.areas = c6.areas;
            c6In.diplomacy = ScenarioDiplomacyState::fromRegion(c6.region);
            c6In.attemptToken = ++tok;
            c6In.totalTicks = 45;
            c6In.snapshotRoundTripTick = 16;
            c6In.steps.push_back(makeKillStep(4, "Dagda"));
            PlaythroughMissionStep grail;
            grail.atTick = 26;
            grail.giveArtefact = 120;
            c6In.steps.push_back(grail);

            const auto c6Rep = session.runMission(c6In);
            require(c6Rep.hasCompletedEvent(expectedC6Portal[d]),
                    "Celtic 6 fired exact difficulty-matched Grail portal event");
            require(c6Rep.hasCompletedEvent(64) && c6Rep.hasCompletedEvent(65) &&
                        c6Rep.rawScriptExperience == 80 &&
                        c6Rep.scaledExperienceAwarded == expectedC6ScaledXp[d],
                    "Celtic 6 scaled 80 raw XP (Grail +30, Dagda +50) by exact DifficultyModifiers tier");
            for (std::size_t other = 0; other < 4u; ++other) {
                if (other != d) {
                    require(!c6Rep.hasCompletedEvent(expectedC6Portal[other]),
                            "Celtic 6 did not fire wrong-difficulty portal event");
                }
            }

            // Advance to Medieval 2 and verify EVENT_10/11/12/13 per difficulty.
            for (std::uint32_t r : {3u, 4u, 7u, 8u})
                require(session.mutableProgression().settleMission({0, r, static_cast<std::uint32_t>(d), true, ++tok, 10, {}, {}, 0}).applied, "c");
            require(session.mutableProgression().advanceToNextRealm(), "to Greek");
            for (std::uint32_t r : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 10u, 8u, 9u, 11u, 12u})
                require(session.mutableProgression().settleMission({1, r, static_cast<std::uint32_t>(d), true, ++tok, 10, {}, {}, 0}).applied, "g");
            require(session.mutableProgression().advanceToNextRealm(), "to Medieval");
            require(session.mutableProgression().settleMission({2, 1, static_cast<std::uint32_t>(d), true, ++tok, 10, {}, {}, 0}).applied, "m1");

            PlaythroughMissionInput m2In;
            m2In.realmIndex = 2;
            m2In.localRegionId = 2;
            m2In.script = m2.script;
            m2In.areas = m2.areas;
            m2In.diplomacy = ScenarioDiplomacyState::fromRegion(m2.region);
            m2In.attemptToken = ++tok;
            m2In.totalTicks = 20;
            m2In.snapshotRoundTripTick = 10;

            const auto m2Rep = session.runMission(m2In);
            require(m2Rep.hasCompletedEvent(expectedM2Portal[d]),
                    "Medieval 2 fired exact difficulty-matched timed portal event");
            for (std::size_t other = 0; other < 4u; ++other) {
                if (other != d) {
                    require(!m2Rep.hasCompletedEvent(expectedM2Portal[other]),
                            "Medieval 2 did not fire wrong-difficulty portal event");
                }
            }
        }
    }
}

void testSyntheticSmokeWithoutMedia() {
    auto session = CampaignPlaythroughSession::startNew();
    PlaythroughMissionInput in;
    in.realmIndex = 0;
    in.localRegionId = 1;
    ScenarioEvent ev;
    ev.id = 1;
    ev.valid = true;
    ev.type = ScenarioEventType::experience;
    ev.experience.experienceCharacter = "Cornelius";
    ev.experience.experiencePoints = 40;
    in.script.events.push_back(std::move(ev));
    in.totalTicks = 15;
    in.snapshotRoundTripTick = 7;
    const auto rep = session.runMission(in);
    require(rep.settlement.applied && rep.scaledExperienceAwarded == 50u &&
                rep.scenarioSnapshotVerified && rep.campaignSnapshotVerified,
            "synthetic smoke playthrough passed");
}

} // namespace

int main(int argc, char** argv) try {
    testSyntheticSmokeWithoutMedia();
    std::string mediaRoot;
    if (argc >= 2) {
        mediaRoot = argv[1];
    } else if (std::filesystem::is_directory("working/game-nocd/Realms")) {
        mediaRoot = "working/game-nocd";
    }
    if (!mediaRoot.empty()) {
        auto configured = AssetStore::create(mediaRoot);
        require(std::holds_alternative<AssetStore>(configured), "AssetStore created for " + mediaRoot);
        auto store = std::get<AssetStore>(std::move(configured));
        testInstalledFull36RegionPlaythrough(store);
        testCrossRegionBranchMatrix(store);
    }
    std::cout << "campaign-36-region-playthrough-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "campaign-36-region-playthrough-test failed: " << error.what() << '\n';
    return 1;
}
