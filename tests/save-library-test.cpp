#include "persistence/save_library.hpp"
#include "persistence/mission_checkpoint_format.hpp"
#include "persistence/battle_replay.hpp"
#include "persistence/campaign.hpp"
#include "persistence/snapshot.hpp"
#include "simulation/doors_gates.hpp"
#include "simulation/scenario_runner.hpp"
#include "simulation/world.hpp"
#include <array>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <utime.h>

namespace {

using namespace mnm::game;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "FAILED: " << msg << "\n";
        std::abort();
    }
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        std::string pattern = (std::filesystem::temp_directory_path() / "mnm-save-lib-test-XXXXXX").string();
        std::vector<char> buf(pattern.begin(), pattern.end());
        buf.push_back('\0');
        char* created = ::mkdtemp(buf.data());
        check(created != nullptr, "mkdtemp failed");
        path = created;
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

template <typename Fn>
bool throwsAny(Fn&& fn) {
    try {
        fn();
        return false;
    } catch (const std::exception&) {
        return true;
    }
}

void setMtime(const std::filesystem::path& p, std::time_t t) {
    struct utimbuf ut{};
    ut.actime = t;
    ut.modtime = t;
    check(::utime(p.c_str(), &ut) == 0, "utime failed");
}

CampaignState sampleCampaignState() {
    CampaignState c;
    c.identity = {"native-campaign", "rev-1"};
    c.difficulty = 2u;
    c.transition = 5u;
    c.player = "Cornelius";
    c.realm = "Greek";
    c.region = "REGION6";
    CampaignWizard w;
    w.id = "Cornelius";
    w.experience = 4500u;
    w.attributes = {120, 420, 14, 3, 2, 1};
    c.wizards.push_back(std::move(w));

    CampaignRealm celtic{"Celtic", {
        {"REGION1", "Cornelius", true},
        {"REGION2", "Cornelius", true},
        {"REGION3", "Cornelius", true},
    }};
    CampaignRealm greek{"Greek", {
        {"REGION1", "Cornelius", true},
        {"REGION2", "Cornelius", true},
        {"REGION6", std::nullopt, false},
    }};
    c.realms.push_back(std::move(celtic));
    c.realms.push_back(std::move(greek));
    CampaignSpellbookState sb;
    sb.talismanCounts = {3u, 2u, 1u};
    sb.lastRegion = 6;
    c.spellbook = std::move(sb);
    return c;
}

State sampleWorldState(std::uint32_t tick, Bytes campaignPayload = {}, std::string mapName = "Celtic/Forest") {
    State state;
    state.tick = tick;
    state.sequence = tick;
    state.map = std::move(mapName);
    state.campaign = std::move(campaignPayload);

    Slot s0;
    s0.generation = 1u;
    Entity e0;
    e0.family = Family::creature;
    e0.type = 10u;
    e0.owner = 0u;
    e0.x = 5; e0.y = 6; e0.z = 0;
    s0.entity = std::move(e0);

    Slot s1;
    s1.generation = 1u;
    Entity e1;
    e1.family = Family::creature;
    e1.type = 11u;
    e1.owner = 1u;
    e1.x = 8; e1.y = 9; e1.z = 0;
    s1.entity = std::move(e1);

    state.slots.push_back(std::move(s0));
    state.slots.push_back(std::move(s1));
    return state;
}

Bytes buildSyntheticMissionCheckpoint(std::uint32_t version = 1u,
                                      const Bytes& doorsBlob = {},
                                      const Bytes& campaignBlob = {}) {
    Bytes out;
    auto pushU8 = [&](std::uint8_t v) { out.push_back(v); };
    auto pushU32 = [&](std::uint32_t v) {
        for (unsigned i = 0; i < 4; ++i)
            pushU8(static_cast<std::uint8_t>((v >> (8u * i)) & 0xffu));
    };
    auto pushI32 = [&](std::int32_t v) { pushU32(static_cast<std::uint32_t>(v)); };
    auto pushU64 = [&](std::uint64_t v) {
        for (unsigned i = 0; i < 8; ++i)
            pushU8(static_cast<std::uint8_t>((v >> (8u * i)) & 0xffu));
    };
    auto pushI64 = [&](std::int64_t v) { pushU64(static_cast<std::uint64_t>(v)); };
    auto pushBlob = [&](const Bytes& b) {
        pushU32(static_cast<std::uint32_t>(b.size()));
        out.insert(out.end(), b.begin(), b.end());
    };
    auto pushStr = [&](std::string_view s) {
        pushU32(static_cast<std::uint32_t>(s.size()));
        for (char ch : s) pushU8(static_cast<std::uint8_t>(ch));
    };

    const std::array<std::uint8_t, 8> magic{{'M', 'N', 'M', 'M', 'I', 'S', '0', '1'}};
    for (auto b : magic) pushU8(b);
    pushU32(version); // version

    // Embedded MNMNWLD0 simulation state
    pushBlob(encodeSnapshot(sampleWorldState(321u, campaignBlob)));

    // Embedded ScenarioRunnerSnapshot
    ScenarioRunnerSnapshot runnerSnap;
    runnerSnap.elapsedTicks = 321u;
    pushBlob(encodeScenarioRunnerSnapshot(runnerSnap));

    // Config
    pushStr("Cornelius");
    pushStr("PlayerArmy");
    pushStr("Achilles");
    pushStr("GreekArmy");
    pushU8(1u); // startEnemyWizardDormant
    pushU8(1u); // pauseSimulationOnDialogue
    pushI32(100); pushI32(100); pushI32(64); pushI32(64);
    pushU32(2u); // completedRegions
    pushI32(1); pushI32(2);

    // 1 Actor
    pushU32(1u);
    pushStr("Cornelius");
    pushStr("PlayerArmy");
    pushU32(0u); // slot
    pushU32(1u); // generation
    pushI32(0);  // owner
    pushI32(1);  // speciesId
    pushU8(1u); pushU8(1u); pushU8(0u); pushU8(0u); pushU8(1u);
    pushU32(0u); // artefacts
    for (int k = 0; k < 6; ++k) pushI32(k);

    // 1 ArmyOwner
    pushU32(1u);
    pushStr("PlayerArmy");
    pushI32(0);

    // 0 Portals, 0 Dialogues, 0 GainedItems, 0 Ingredients
    pushU32(0u);
    pushU32(0u);
    pushU32(0u);
    pushU32(0u);

    pushI64(1250); // totalExperience
    pushU32(1u);   // MissionOutcome::victory
    for (int k = 0; k < 9; ++k) pushU32(static_cast<std::uint32_t>(k));
    if (version >= 2u) {
        pushU32(2u); // doorsTriggered
        pushBlob(doorsBlob);
    }
    if (version >= 3u) {
        pushU32(0u); // pendingInteractions
    }
    if (version >= 4u) {
        pushU8(0u);  // suppressDialogues
        pushU32(1u); // pe32ArmyIndices
        pushStr("playerarmy");
        pushI32(1);
        pushU32(1u); // usedArtefacts
        pushI32(16);
        pushU32(1u); // pickedUpArtefacts
        pushI32(51);
        pushStr(""); // defeatReason
        pushStr("cornelius"); // selectedActorLower
        pushU32(1u); // observedInterfaceCommands
        pushStr("SELECT_WIZARD");
        pushU32(0u); // observedTutorialCommands
        pushU8(0u);  // selectedTutorialSpell
        pushU8(0u);  // selectedCreatureType
    }
    if (version >= 5u) {
        pushU32(0u); // keyUsesRemaining
        pushU8(0u);  // highlightedTutorialSpell
    }
    if (version >= 6u) {
        pushU8(0u); // multiplayer
        pushU8(0u); // strictPe32PortalScatter
        pushU8(0u); // strictPe32BossDeathPortal
        // 0 portals, 0 dialogues
    }
    if (version >= 7u) {
        // 0 pendingInteractions, 1 actor (prevHealth)
        pushU32(100u);
    }
    if (version >= 8u) {
        // mapShroudGrid (3D fog-of-war shroud blob)
        pushBlob(Bytes{0x01u, 0x02u, 0x03u, 0x04u});
    }
    if (version >= 9u) {
        pushU32(42u); // savedWorldCounter
    }
    if (version >= 10u) {
        pushU32(1u);
        pushStr("Camulos"); // deadCampaignCharacters
        pushU32(1u);
        pushI32(7); // initialCampaignFlags
        pushU8(0u); // actor[0].temporary
    }
    if (version >= 11u) {
        pushU32(1u); // eventAreas count
        pushStr("PORTAL_ZONE");
        pushI32(10); pushI32(20); pushI32(0); // minPoint
        pushI32(14); pushI32(24); pushI32(3); // maxPoint
        pushI32(1); // sectionRotation
    }
    if (version >= 12u) {
        out.push_back(1u); // hasOwnerMarkerColors
        for (std::uint32_t i = 0; i < 8u; ++i)
            pushU32(i + 1u);
        pushU32(1u); // pe32ArmyMarkerColors count
        pushStr("Cornelius");
        pushU32(2u);
    }
    if (version >= 13u) {
        pushU32(1u); // savedLightningSegments count
        for (int k = 0; k < 10; ++k)
            pushI32(k + 1);
    }
    if (version >= 14u) {
        pushU32(1u); // savedCreaturePrintFx count
        pushU32(0u); // slot
        pushU32(7u); // programId
        pushU32(0u); // stepIndex
        pushU32(1u); // stepTick
        pushU32(0u); // colorLutPalette
    }
    if (version >= 15u) {
        pushU32(1u); // savedBlastSparkles count
        pushI32(10); pushI32(20); pushI32(1); // cell
        pushI32(336); pushI32(656); pushI32(28); // fine
        pushU32(2u); // delayTicks
        pushU32(0u); // startFrame
    }
    return out;
}

Bytes buildSampleBattleReplay() {
    BattleReplay replay;
    replay.header.scenarioId = "Celtic/Forest/CFsec01";
    replay.header.mode = "skirmish";
    replay.header.seed = 0x12345678u;
    replay.header.playerCount = 2u;
    replay.header.tickRateHz = 20u;
    replay.header.recordedUtc = "2026-12-15T20:00:00Z";
    replay.inputs.push_back({10u, 0u, Bytes{'C', 'M', 'D', '1', 1}});
    replay.inputs.push_back({25u, 1u, Bytes{'C', 'M', 'D', '1', 2}});
    replay.checkpoints.push_back({20u, 0xabcdef0123456789ull, {}});
    replay.footer.finalTick = 120u;
    replay.footer.finalStateHash = 0x1111222233334444ull;
    replay.footer.outcome = ReplayOutcome::victory;
    return encodeBattleReplay(replay);
}

Bytes buildSampleDoorCheckpoint() {
    DoorGateSystem doors;
    DoorInstance d;
    d.doorTypeId = 1u;
    d.name = "North Gate";
    d.locationName = "NORTH_GATE";
    d.minCorner = {10, 10, 0};
    d.maxCorner = {11, 10, 0};
    d.state = DoorState::closed;
    d.lockMode = DoorLockMode::keyObject;
    d.requiredObjectNum = 41;
    doors.addDoor(d);

    DoorInstance d2 = d;
    d2.name = "South Gate";
    d2.locationName = "SOUTH_GATE";
    d2.minCorner = {10, 20, 0};
    d2.maxCorner = {10, 20, 0};
    doors.addDoor(d2);

    doors.step();
    doors.step();
    return encodeDoorSystemState(doors);
}

Bytes buildLegacySavStub(std::uint32_t version = 20u,
                         std::size_t totalBytes = 12u + 0x200u + 64u,
                         std::string_view realmName = "Greek") {
    Bytes b(totalBytes, 0u);
    b[0] = 'S'; b[1] = 'A'; b[2] = 'V'; b[3] = 0;
    for (unsigned i = 0; i < 4; ++i)
        b[4 + i] = static_cast<std::uint8_t>((version >> (8u * i)) & 0xffu);
    const std::string cfg = "realms\\" + std::string(realmName) + "\\" + std::string(realmName) + ".CFG";
    for (std::size_t i = 0; i < cfg.size() && 0x0c + i < totalBytes; ++i)
        b[0x0c + i] = static_cast<std::uint8_t>(cfg[i]);
    for (std::size_t i = 0; i < realmName.size() && 0x10c + i < totalBytes; ++i)
        b[0x10c + i] = static_cast<std::uint8_t>(realmName[i]);
    return b;
}

Bytes packNoCdSavContainer(const Bytes& payload, std::uint32_t seed) {
    auto putU32 = [](Bytes& out, std::size_t off, std::uint32_t v) {
        for (unsigned i = 0; i < 4; ++i)
            out[off + i] = static_cast<std::uint8_t>((v >> (8u * i)) & 0xffu);
    };
    auto checksum = [](const Bytes& data) {
        std::uint32_t acc = 0u;
        for (std::size_t p = 0u; p + 4u <= data.size(); p += 4u) {
            std::uint32_t w = 0u;
            for (unsigned i = 0u; i < 4u; ++i)
                w |= static_cast<std::uint32_t>(data[p + i]) << (8u * i);
            if ((p / 4u) & 1u) acc += w;
            else acc ^= w;
        }
        return acc;
    };
    const std::uint32_t cs = checksum(payload);
    Bytes clear(20u + payload.size(), 0u);
    putU32(clear, 0u, seed);
    putU32(clear, 4u, static_cast<std::uint32_t>(payload.size()));
    putU32(clear, 8u, cs);
    putU32(clear, 12u, cs);
    putU32(clear, 16u, 0u); // Raw mode
    std::copy(payload.begin(), payload.end(), clear.begin() + 20);

    std::array<std::uint32_t, 250> state{};
    std::uint32_t s = seed;
    for (std::size_t i = 250u; i-- > 0u;) {
        const std::uint64_t product = static_cast<std::uint64_t>(s) * 0x41c64e6dull;
        const auto oldSeed = static_cast<std::uint32_t>(product);
        s = oldSeed + 0x3039u;
        const auto high = static_cast<std::uint32_t>((product >> 32u) << 16u) +
                          0xffffu + static_cast<std::uint32_t>(s < oldSeed);
        state[i] = (s >> 16u) | (high & 0xffff0000u);
    }
    std::uint32_t bit = 0x80000000u;
    std::uint32_t keep = 0xffffffffu;
    for (std::size_t i = 3u; i < 224u; i += 7u) {
        state[i] = (state[i] & keep) | bit;
        bit >>= 1u;
        keep >>= 1u;
    }
    std::size_t left = 0u;
    std::size_t right = 103u;
    auto nextRng = [&]() {
        const std::uint32_t v = state[left] ^ state[right];
        state[left] = v;
        left = (left + 1u) % 250u;
        right = (right + 1u) % 250u;
        return v;
    };
    std::size_t p = 4u;
    for (; p + 4u <= clear.size(); p += 4u) {
        std::uint32_t w = 0u;
        for (unsigned i = 0; i < 4; ++i)
            w |= static_cast<std::uint32_t>(clear[p + i]) << (8u * i);
        w ^= nextRng();
        for (unsigned i = 0; i < 4; ++i)
            clear[p + i] = static_cast<std::uint8_t>((w >> (8u * i)) & 0xffu);
    }
    // Exact No-CD Chaos.exe remainder-byte quirk (0x004a1c90..0x004a1caf).
    const std::size_t rem = clear.size() - p;
    for (std::size_t i = 0; i < rem; ++i)
        clear[p] ^= static_cast<std::uint8_t>(nextRng() & 0xffu);
    return clear;
}

void testAllFormatInspection() {
    // 1. Standalone MNMCAMP state (v6)
    const auto campBytes = encodeCampaign(sampleCampaignState());
    check(sniffSaveFormat(campBytes) == SaveFormatKind::campaignState, "sniff campaignState");
    const auto campMeta = inspectSaveBytes(campBytes, "slot1.mnmcamp");
    check(campMeta.valid, "campaignState valid");
    check(campMeta.format == SaveFormatKind::campaignState, "campaignState format");
    check(campMeta.formatVersion == 6u, "campaignState v6");
    check(campMeta.player == "Cornelius", "campaignState player");
    check(campMeta.realm == "Greek", "campaignState realm");
    check(campMeta.region == "REGION6", "campaignState region");
    check(campMeta.completedRegionCount == 5u, "campaignState completedRegionCount");
    check(campMeta.difficulty == 2, "campaignState difficulty");
    check(campMeta.experience == 4500, "campaignState experience");
    check(campMeta.digestFnv1a64 == fnv1a64(campBytes), "campaignState digest");

    // 1b. Standalone MNMCAMP state (v7 with PE32 campaign rating)
    auto v7State = sampleCampaignState();
    v7State.pe32Rating = CampaignPe32Rating{1600, 1200};
    const auto campV7Bytes = encodeCampaign(v7State);
    const auto campV7Meta = inspectSaveBytes(campV7Bytes, "slot1-v7.mnmcamp");
    check(campV7Meta.valid && campV7Meta.format == SaveFormatKind::campaignState &&
              campV7Meta.formatVersion == 7u && campV7Meta.player == "Cornelius" &&
              campV7Meta.completedRegionCount == 5u,
          "campaignState v7 with PE32 rating");

    // 2. CampaignCheckpoint (MNMNWLD\0 + MNMCAMP\0)
    const auto chkBytes = encodeSnapshot(sampleWorldState(77u, campBytes));
    check(sniffSaveFormat(chkBytes) == SaveFormatKind::worldSnapshot, "sniff worldSnapshot");
    const auto chkMeta = inspectSaveBytes(chkBytes, "quick.mnmchk");
    check(chkMeta.valid, "campaignCheckpoint valid");
    check(chkMeta.format == SaveFormatKind::campaignCheckpoint, "campaignCheckpoint format");
    check(chkMeta.tick == 77u, "campaignCheckpoint tick");
    check(chkMeta.actorCount == 2u, "campaignCheckpoint actorCount");
    check(chkMeta.scenarioId == "Celtic/Forest", "campaignCheckpoint map");
    check(chkMeta.player == "Cornelius", "campaignCheckpoint player");
    check(chkMeta.realm == "Greek", "campaignCheckpoint realm");
    check(chkMeta.region == "REGION6", "campaignCheckpoint region");

    // 3. RealmBattleSnapshot / SkirmishSnapshot / WizardEncounterSnapshot / plain WorldSnapshot
    const Bytes batMagic{'M', 'N', 'M', 'B', 'A', 'T', '0', '1', 1, 2, 3};
    const auto batMeta = inspectSaveBytes(encodeSnapshot(sampleWorldState(42u, batMagic)));
    check(batMeta.valid && batMeta.format == SaveFormatKind::realmBattleSnapshot && batMeta.tick == 42u, "realmBattleSnapshot");

    const Bytes mapMagic{'M', 'N', 'M', 'M', 'A', 'P', '0', '1'};
    const auto mapMeta = inspectSaveBytes(encodeSnapshot(sampleWorldState(15u, mapMagic)));
    check(mapMeta.valid && mapMeta.format == SaveFormatKind::skirmishSnapshot, "skirmishSnapshot");

    const Bytes wizMagic{'M', 'N', 'M', 'W', 'I', 'Z', '0', '1'};
    const auto wizMeta = inspectSaveBytes(encodeSnapshot(sampleWorldState(19u, wizMagic)));
    check(wizMeta.valid && wizMeta.format == SaveFormatKind::wizardEncounterSnapshot, "wizardEncounterSnapshot");

    const auto plainMeta = inspectSaveBytes(encodeSnapshot(sampleWorldState(9u)));
    check(plainMeta.valid && plainMeta.format == SaveFormatKind::worldSnapshot && plainMeta.tick == 9u, "plain worldSnapshot");

    // 4. MissionCheckpoint (MNMMIS01)
    const auto misBytes = buildSyntheticMissionCheckpoint();
    check(sniffSaveFormat(misBytes) == SaveFormatKind::missionCheckpoint, "sniff missionCheckpoint");
    const auto misMeta = inspectSaveBytes(misBytes, "mission.mnmmis");
    check(misMeta.valid, "missionCheckpoint valid");
    check(misMeta.format == SaveFormatKind::missionCheckpoint, "missionCheckpoint format");
    check(misMeta.formatVersion == 1u, "missionCheckpoint v1");
    check(misMeta.player == "Cornelius", "missionCheckpoint player");
    check(misMeta.rival == "Achilles", "missionCheckpoint rival");
    check(misMeta.completedRegionCount == 2u, "missionCheckpoint completedRegions");
    check(misMeta.actorCount == 1u, "missionCheckpoint actors");
    check(misMeta.tick == 321u, "missionCheckpoint tick");
    check(misMeta.experience == 1250, "missionCheckpoint experience");
    check(misMeta.outcome == 1u, "missionCheckpoint outcome");

    // Corrupt trailing byte in MNMMIS01 must fail closed.
    auto badMis = misBytes;
    badMis.push_back(0xAAu);
    const auto badMisMeta = inspectSaveBytes(badMis);
    check(!badMisMeta.valid && badMisMeta.format == SaveFormatKind::missionCheckpoint && !badMisMeta.errorDetail.empty(),
          "corrupt missionCheckpoint rejected");

    // 4b. MissionCheckpoint v2 (MNMMIS01 v2 with embedded MNMDR01 doors snapshot)
    DoorGateSystem v2Doors;
    DoorInstance dA;
    dA.name = "OuterGate";
    dA.minCorner = {2, 2, 0};
    dA.maxCorner = {2, 3, 0};
    v2Doors.addDoor(dA);
    DoorInstance dB;
    dB.name = "InnerGate";
    dB.minCorner = {5, 2, 0};
    dB.maxCorner = {5, 2, 0};
    v2Doors.addDoor(dB);
    const auto misV2Bytes = buildSyntheticMissionCheckpoint(2u, encodeDoorSystemState(v2Doors));
    const auto misV2Meta = inspectSaveBytes(misV2Bytes, "mission_v2.mnm");
    check(misV2Meta.valid && misV2Meta.format == SaveFormatKind::missionCheckpoint &&
              misV2Meta.formatVersion == 2u && misV2Meta.doorCount == 2u &&
              misV2Meta.tick == 321u,
          "missionCheckpoint v2 with embedded MNMDR01 valid and reports doorCount");
    const auto badMisV2 = buildSyntheticMissionCheckpoint(2u, Bytes{'B', 'A', 'D', '!'});
    const auto badMisV2Meta = inspectSaveBytes(badMisV2, "bad_v2.mnm");
    check(!badMisV2Meta.valid && badMisV2Meta.format == SaveFormatKind::missionCheckpoint,
          "missionCheckpoint v2 with corrupt embedded MNMDR01 must fail closed");

    // 4b2. MissionCheckpoint v4 (MNMMIS01 v4 with pe32ArmyIndices/artefact/UI trailer)
    const auto misV4Bytes = buildSyntheticMissionCheckpoint(4u, encodeDoorSystemState(v2Doors));
    const auto misV4Meta = inspectSaveBytes(misV4Bytes, "mission_v4.mnm");
    check(misV4Meta.valid && misV4Meta.format == SaveFormatKind::missionCheckpoint &&
              misV4Meta.formatVersion == 4u && misV4Meta.doorCount == 2u &&
              misV4Meta.tick == 321u,
          "missionCheckpoint v4 valid and reports doorCount");
    auto truncV4 = misV4Bytes;
    truncV4.pop_back();
    const auto truncV4Meta = inspectSaveBytes(truncV4, "trunc_v4.mnm");
    check(!truncV4Meta.valid && truncV4Meta.format == SaveFormatKind::missionCheckpoint,
          "truncated missionCheckpoint v4 must fail closed");

    // 4b3. MissionCheckpoint v7 (MNMMIS01 v7 with pendingInteraction.eventId & actor.prevHealth)
    const auto misV7Bytes = buildSyntheticMissionCheckpoint(7u, encodeDoorSystemState(v2Doors));
    const auto misV7Meta = inspectSaveBytes(misV7Bytes, "mission_v7.mnm");
    check(misV7Meta.valid && misV7Meta.format == SaveFormatKind::missionCheckpoint &&
              misV7Meta.formatVersion == 7u && misV7Meta.doorCount == 2u &&
              misV7Meta.actorCount == 1u && misV7Meta.tick == 321u,
          "missionCheckpoint v7 valid and reports doorCount/actorCount");
    auto truncV7 = misV7Bytes;
    truncV7.pop_back();
    const auto truncV7Meta = inspectSaveBytes(truncV7, "trunc_v7.mnm");
    check(!truncV7Meta.valid && truncV7Meta.format == SaveFormatKind::missionCheckpoint,
          "truncated missionCheckpoint v7 must fail closed");

    // 4b4. MissionCheckpoint v8 (MNMMIS01 v8 with mapShroudGrid 3D FOW blob)
    const auto misV8Bytes = buildSyntheticMissionCheckpoint(8u, encodeDoorSystemState(v2Doors));
    const auto misV8Meta = inspectSaveBytes(misV8Bytes, "mission_v8.mnm");
    check(misV8Meta.valid && misV8Meta.format == SaveFormatKind::missionCheckpoint &&
              misV8Meta.formatVersion == 8u && misV8Meta.doorCount == 2u &&
              misV8Meta.actorCount == 1u && misV8Meta.tick == 321u,
          "missionCheckpoint v8 valid and reports doorCount/actorCount");
    auto truncV8 = misV8Bytes;
    truncV8.pop_back();
    const auto truncV8Meta = inspectSaveBytes(truncV8, "trunc_v8.mnm");
    check(!truncV8Meta.valid && truncV8Meta.format == SaveFormatKind::missionCheckpoint,
          "truncated missionCheckpoint v8 must fail closed");

    // 4b5. MissionCheckpoint v11..v13 (kMissionCheckpointCurrentVersion contract)
    const auto misV11Bytes = buildSyntheticMissionCheckpoint(11u, encodeDoorSystemState(v2Doors));
    const auto misV11Meta = inspectSaveBytes(misV11Bytes, "mission_v11.mis");
    check(misV11Meta.valid && misV11Meta.format == SaveFormatKind::missionCheckpoint &&
              misV11Meta.formatVersion == 11u && misV11Meta.doorCount == 2u &&
              misV11Meta.actorCount == 1u && misV11Meta.tick == 321u,
          "missionCheckpoint v11 valid and reports doorCount/actorCount");
    auto truncV11 = misV11Bytes;
    truncV11.pop_back();
    const auto truncV11Meta = inspectSaveBytes(truncV11, "trunc_v11.mis");
    check(!truncV11Meta.valid && truncV11Meta.format == SaveFormatKind::missionCheckpoint,
          "truncated missionCheckpoint v11 must fail closed");

    const auto misV12Bytes = buildSyntheticMissionCheckpoint(12u, encodeDoorSystemState(v2Doors));
    const auto misV12Meta = inspectSaveBytes(misV12Bytes, "mission_v12.mis");
    check(misV12Meta.valid && misV12Meta.format == SaveFormatKind::missionCheckpoint &&
              misV12Meta.formatVersion == 12u,
          "missionCheckpoint v12 valid");

    const auto misCurBytes = buildSyntheticMissionCheckpoint(
        kMissionCheckpointCurrentVersion, encodeDoorSystemState(v2Doors));
    const auto misCurMeta = inspectSaveBytes(misCurBytes, "mission_current.mis");
    check(misCurMeta.valid && misCurMeta.format == SaveFormatKind::missionCheckpoint &&
              misCurMeta.formatVersion == kMissionCheckpointCurrentVersion &&
              misCurMeta.doorCount == 2u && misCurMeta.actorCount == 1u &&
              misCurMeta.tick == 321u,
          "missionCheckpoint current version valid");
    auto truncCur = misCurBytes;
    truncCur.pop_back();
    const auto truncCurMeta = inspectSaveBytes(truncCur, "trunc_current.mis");
    check(!truncCurMeta.valid && truncCurMeta.format == SaveFormatKind::missionCheckpoint,
          "truncated missionCheckpoint current version must fail closed");
    const auto misFutureBytes = buildSyntheticMissionCheckpoint(
        kMissionCheckpointCurrentVersion + 1u, encodeDoorSystemState(v2Doors));
    const auto misFutureMeta = inspectSaveBytes(misFutureBytes, "mission_future.mis");
    check(!misFutureMeta.valid && misFutureMeta.format == SaveFormatKind::missionCheckpoint,
          "unsupported future MNMMIS01 version must fail closed");

    // 4c. MNMBAT01 header label extraction (scenarioId, realm, region) for snapshots & checkpoints
    auto buildRealmBattleBlob = [](std::string_view label) {
        Bytes b{'M', 'N', 'M', 'B', 'A', 'T', '0', '1'};
        auto putU32 = [&](std::uint32_t v) {
            for (unsigned i = 0; i < 4; ++i)
                b.push_back(static_cast<std::uint8_t>((v >> (8u * i)) & 0xffu));
        };
        putU32(0u);
        putU32(10u);
        putU32(150u);
        putU32(static_cast<std::uint32_t>(label.size()));
        for (char c : label) b.push_back(static_cast<std::uint8_t>(c));
        return b;
    };
    const auto greekBattleBlob = buildRealmBattleBlob("Greek/REGION6");
    const auto greekBatMeta = inspectSaveBytes(encodeSnapshot(sampleWorldState(55u, greekBattleBlob)));
    check(greekBatMeta.valid && greekBatMeta.format == SaveFormatKind::realmBattleSnapshot &&
              greekBatMeta.scenarioId == "Greek/REGION6" && greekBatMeta.realm == "Greek" &&
              greekBatMeta.region == "Region 6",
          "realmBattleSnapshot extracts MNMBAT01 scenarioId, realm, and region");
    const auto misRealmMeta = inspectSaveBytes(
        buildSyntheticMissionCheckpoint(2u, encodeDoorSystemState(v2Doors), greekBattleBlob),
        "greek_region6.mnm");
    check(misRealmMeta.valid && misRealmMeta.doorCount == 2u &&
              misRealmMeta.scenarioId == "Greek/REGION6" && misRealmMeta.realm == "Greek" &&
              misRealmMeta.region == "Region 6",
          "missionCheckpoint v2 extracts MNMBAT01 scenarioId, realm, and region");

    // 5. BattleReplay (MNMREP01)
    const auto repBytes = buildSampleBattleReplay();
    check(sniffSaveFormat(repBytes) == SaveFormatKind::battleReplay, "sniff battleReplay");
    const auto repMeta = inspectSaveBytes(repBytes, "forest.mnmrep");
    check(repMeta.valid, "battleReplay valid");
    check(repMeta.format == SaveFormatKind::battleReplay, "battleReplay format");
    check(repMeta.scenarioId == "Celtic/Forest/CFsec01", "battleReplay scenarioId");
    check(repMeta.mode == "skirmish", "battleReplay mode");
    check(repMeta.playerCount == 2u, "battleReplay playerCount");
    check(repMeta.recordedUtc == "2026-12-15T20:00:00Z", "battleReplay recordedUtc");
    check(repMeta.tick == 120u, "battleReplay finalTick");
    check(repMeta.outcome == 1u, "battleReplay outcome");
    check(repMeta.inputCount == 2u, "battleReplay inputCount");
    check(repMeta.checkpointCount == 1u, "battleReplay checkpointCount");

    // Flip 1 bit in CRC-protected replay -> invalid!
    auto badRep = repBytes;
    badRep.back() ^= 0x01u;
    const auto badRepMeta = inspectSaveBytes(badRep);
    check(!badRepMeta.valid && badRepMeta.format == SaveFormatKind::battleReplay && !badRepMeta.errorDetail.empty(),
          "corrupt battleReplay CRC rejected");

    // 6. DoorCheckpoint (MNMDR01\0)
    const auto doorBytes = buildSampleDoorCheckpoint();
    check(sniffSaveFormat(doorBytes) == SaveFormatKind::doorCheckpoint, "sniff doorCheckpoint");
    const auto doorMeta = inspectSaveBytes(doorBytes, "doors.mnmdr");
    check(doorMeta.valid, "doorCheckpoint valid");
    check(doorMeta.format == SaveFormatKind::doorCheckpoint, "doorCheckpoint format");
    check(doorMeta.formatVersion == 1u, "doorCheckpoint v1");
    check(doorMeta.tick == 2u, "doorCheckpoint tick");
    check(doorMeta.doorCount == 2u, "doorCheckpoint doorCount");

    // 7. Legacy 1998 SAV\0 v20 save (both unpacked .vas and encrypted No-CD packed .sav)
    const auto savBytes = buildLegacySavStub(20u, 12u + 0x200u + 67u, "Greek");
    check(sniffSaveFormat(savBytes) == SaveFormatKind::legacyOriginalSave, "sniff unpacked legacyOriginalSave");
    const auto savMeta = inspectSaveBytes(savBytes, "SAVE01.VAS");
    check(savMeta.valid, "unpacked legacyOriginalSave valid");
    check(savMeta.format == SaveFormatKind::legacyOriginalSave, "unpacked legacyOriginalSave format");
    check(savMeta.formatVersion == 20u, "unpacked legacyOriginalSave v20");
    check(savMeta.realm == "Greek", "unpacked legacyOriginalSave realm");
    check(savMeta.mode == "unpacked-vas", "unpacked legacyOriginalSave mode");
    check(savMeta.isLegacyImportCandidate, "unpacked legacyOriginalSave import candidate");

    // Packed/encrypted No-CD .sav with non-multiple-of-4 payload size to exercise the exact remainder-byte quirk.
    const auto packedSavBytes = packNoCdSavContainer(savBytes, 0x2468ace1u);
    check(sniffSaveFormat(packedSavBytes) == SaveFormatKind::legacyOriginalSave, "sniff packed No-CD .sav");
    const auto packedSavMeta = inspectSaveBytes(packedSavBytes, "GREEK01.SAV");
    check(packedSavMeta.valid, "packed No-CD .sav valid");
    check(packedSavMeta.format == SaveFormatKind::legacyOriginalSave, "packed No-CD .sav format");
    check(packedSavMeta.formatVersion == 20u, "packed No-CD .sav v20");
    check(packedSavMeta.realm == "Greek", "packed No-CD .sav realm");
    check(packedSavMeta.mode == "packed-sav", "packed No-CD .sav mode");
    check(packedSavMeta.isLegacyImportCandidate, "packed No-CD .sav import candidate");

    auto corruptPackedSav = packedSavBytes;
    corruptPackedSav[32] ^= 0x55u;
    const auto badPackedMeta = inspectSaveBytes(corruptPackedSav, "CORRUPT.SAV");
    check(!badPackedMeta.valid, "corrupt packed No-CD .sav rejected");

    const auto badSavMeta = inspectSaveBytes(buildLegacySavStub(19u));
    check(!badSavMeta.valid && badSavMeta.format == SaveFormatKind::legacyOriginalSave && badSavMeta.isLegacyImportCandidate,
          "bad legacy SAV version rejected");

    // 8. Unknown & empty payloads
    const auto emptyMeta = inspectSaveBytes({});
    check(!emptyMeta.valid && emptyMeta.format == SaveFormatKind::unknown, "empty rejected");
    const auto junkMeta = inspectSaveBytes({0xDE, 0xAD, 0xBE, 0xEF});
    check(!junkMeta.valid && junkMeta.format == SaveFormatKind::unknown, "junk rejected");

    // 9. Size limit enforcement
    SaveLibraryLimits tiny;
    tiny.maxFileBytes = 16u;
    const auto overMeta = inspectSaveBytes(campBytes, "big.mnmcamp", tiny);
    check(!overMeta.valid && !overMeta.errorDetail.empty(), "oversized payload rejected");

    // 10. Format helpers
    check(saveFormatName(SaveFormatKind::campaignCheckpoint) == "campaign-checkpoint", "formatName");
    check(saveFormatExtension(SaveFormatKind::battleReplay) == ".mnmrep", "formatExtension");
}

void testFilenameValidationAndPosixSafety() {
    check(isValidSaveFilename("slot_01.mnmcamp"), "valid filename 1");
    check(isValidSaveFilename("Cornelius - Greek 6.mnmchk"), "valid filename 2");
    check(!isValidSaveFilename(""), "reject empty");
    check(!isValidSaveFilename("."), "reject dot");
    check(!isValidSaveFilename(".."), "reject dotdot");
    check(!isValidSaveFilename(".hidden"), "reject hidden");
    check(!isValidSaveFilename("../escape.mnmcamp"), "reject parent traversal");
    check(!isValidSaveFilename("sub/file.mnmcamp"), "reject slash");
    check(!isValidSaveFilename("sub\\file.mnmcamp"), "reject backslash");
    check(!isValidSaveFilename(std::string("bad\0name", 8)), "reject NUL");
    check(!isValidSaveFilename("bad\nname"), "reject control char");
    check(!isValidSaveFilename(std::string(256, 'a')), "reject >255 chars");

    TempDir tmp;
    const auto campBytes = encodeCampaign(sampleCampaignState());
    const auto slot1 = tmp.path / "slot1.mnmcamp";
    const auto slot2 = tmp.path / "slot2.mnmcamp";

    // Atomic write new file
    check(atomicWriteSaveBytes(slot1, campBytes, false).durable, "atomicWrite new");
    // Refuses overwrite when overwrite=false
    check(throwsAny([&] { atomicWriteSaveBytes(slot1, campBytes, false); }), "refuse overwrite");
    // Succeeds when overwrite=true
    check(atomicWriteSaveBytes(slot1, campBytes, true).durable, "atomicWrite overwrite");

    // Refuses path traversal in rename/delete
    check(throwsAny([&] { renameSaveEntry(tmp.path, "../slot1.mnmcamp", "slot2.mnmcamp"); }), "rename traversal old");
    check(throwsAny([&] { renameSaveEntry(tmp.path, "slot1.mnmcamp", "../slot2.mnmcamp"); }), "rename traversal new");
    check(throwsAny([&] { deleteSaveEntry(tmp.path, "../slot1.mnmcamp"); }), "delete traversal");

    // Export and overwrite guard
    const auto expPath = tmp.path / "exported.mnmcamp";
    check(exportSaveEntry(slot1, expPath, false).durable, "export new");
    check(throwsAny([&] { exportSaveEntry(slot1, expPath, false); }), "export refuse overwrite");
    check(exportSaveEntry(slot1, expPath, true).durable, "export overwrite");
    check(inspectSaveFile(expPath).digestFnv1a64 == fnv1a64(campBytes), "export digest match");

    // Rename without overwrite vs with overwrite
    check(renameSaveEntry(tmp.path, "slot1.mnmcamp", "slot2.mnmcamp", false).durable, "rename new");
    check(!std::filesystem::exists(slot1) && std::filesystem::exists(slot2), "rename moved");
    check(throwsAny([&] { renameSaveEntry(tmp.path, "exported.mnmcamp", "slot2.mnmcamp", false); }), "rename refuse overwrite");
    check(renameSaveEntry(tmp.path, "exported.mnmcamp", "slot2.mnmcamp", true).durable, "rename overwrite");
    check(!std::filesystem::exists(expPath), "rename overwrite removed src");

    // Symlink refusal across inspect, atomicWrite, rename, delete, export, and scan root
    const auto symFile = tmp.path / "evil_link.mnmcamp";
    std::filesystem::create_symlink(slot2, symFile);
    const auto symMeta = inspectSaveFile(symFile);
    check(!symMeta.valid && symMeta.errorDetail.find("symlink") != std::string::npos, "inspect refuses symlink");
    check(throwsAny([&] { atomicWriteSaveBytes(symFile, campBytes, true); }), "write refuses symlink");
    check(throwsAny([&] { renameSaveEntry(tmp.path, "evil_link.mnmcamp", "other.mnmcamp", true); }), "rename src refuses symlink");
    check(throwsAny([&] { renameSaveEntry(tmp.path, "slot2.mnmcamp", "evil_link.mnmcamp", true); }), "rename dst refuses symlink");
    check(throwsAny([&] { deleteSaveEntry(tmp.path, "evil_link.mnmcamp"); }), "delete refuses symlink");
    check(throwsAny([&] { exportSaveEntry(symFile, tmp.path / "copy.mnmcamp", true); }), "export refuses symlink");

    TempDir symRootParent;
    const auto symDir = symRootParent.path / "link_dir";
    std::filesystem::create_symlink(tmp.path, symDir);
    check(throwsAny([&] { scanSaveDirectory(symDir); }), "scan refuses symlink dir");
    check(throwsAny([&] { atomicWriteSaveBytes(symDir / "slot3.mnmcamp", campBytes, true); }), "write refuses symlink dir");

    // Delete regular entry cleanly
    check(deleteSaveEntry(tmp.path, "slot2.mnmcamp").durable, "delete regular");
    check(!std::filesystem::exists(slot2), "deleted file gone");
}

void testDirectoryScanFilteringAndSorting() {
    TempDir tmp;
    const auto campBytes = encodeCampaign(sampleCampaignState());
    const auto repBytes = buildSampleBattleReplay();
    const auto doorBytes = buildSampleDoorCheckpoint();
    const auto misBytes = buildSyntheticMissionCheckpoint();
    const auto savBytes = buildLegacySavStub();

    const auto pCamp = tmp.path / "b_campaign.mnmcamp";
    const auto pRep = tmp.path / "a_replay.mnmrep";
    const auto pDoor = tmp.path / "c_doors.mnmdr";
    const auto pMis = tmp.path / "d_mission.mnmmis";
    const auto pSav = tmp.path / "e_legacy.sav";
    const auto pCorrupt = tmp.path / "f_corrupt.mnmrep";
    const auto pUnknown = tmp.path / "g_notes.txt";
    const auto pHidden = tmp.path / ".temp.mnmcamp";

    atomicWriteSaveBytes(pCamp, campBytes, false);
    atomicWriteSaveBytes(pRep, repBytes, false);
    atomicWriteSaveBytes(pDoor, doorBytes, false);
    atomicWriteSaveBytes(pMis, misBytes, false);
    atomicWriteSaveBytes(pSav, savBytes, false);

    auto corruptRep = repBytes;
    corruptRep.back() ^= 0xFFu;
    atomicWriteSaveBytes(pCorrupt, corruptRep, false);
    atomicWriteSaveBytes(pUnknown, Bytes{'h', 'e', 'l', 'l', 'o'}, false);

    // Hidden dotfile, symlink, and subdirectory to verify skipping.
    {
        const int fd = ::open(pHidden.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        check(fd >= 0, "create hidden file");
        check(::write(fd, campBytes.data(), campBytes.size()) == static_cast<ssize_t>(campBytes.size()), "write hidden");
        ::close(fd);
    }
    std::filesystem::create_symlink(pCamp, tmp.path / "z_symlink.mnmcamp");
    std::filesystem::create_directory(tmp.path / "nested_subdir");

    setMtime(pCamp, 1700000100);
    setMtime(pRep, 1700000500);
    setMtime(pDoor, 1700000300);
    setMtime(pMis, 1700000400);
    setMtime(pSav, 1700000200);
    setMtime(pCorrupt, 1700000050);
    setMtime(pUnknown, 1700000010);

    // Default scan: all 7 visible regular files, newest first
    const auto fullIndex = scanSaveDirectory(tmp.path);
    check(fullIndex.scannedFileCount == 7u, "scannedFileCount == 7");
    check(fullIndex.skippedSymlinkCount == 1u, "skippedSymlinkCount == 1");
    check(fullIndex.skippedHiddenOrNonRegularCount == 2u, "skippedHiddenOrNonRegularCount == 2");
    check(!fullIndex.truncatedByFileLimit, "not truncated");
    check(fullIndex.entries.size() == 7u, "entries size == 7");
    check(fullIndex.entries[0].filename == "a_replay.mnmrep", "sort 0");
    check(fullIndex.entries[1].filename == "d_mission.mnmmis", "sort 1");
    check(fullIndex.entries[2].filename == "c_doors.mnmdr", "sort 2");
    check(fullIndex.entries[3].filename == "e_legacy.sav", "sort 3");
    check(fullIndex.entries[4].filename == "b_campaign.mnmcamp", "sort 4");
    check(fullIndex.entries[5].filename == "f_corrupt.mnmrep" && !fullIndex.entries[5].valid, "sort 5 corrupt");
    check(fullIndex.entries[6].filename == "g_notes.txt" && !fullIndex.entries[6].valid, "sort 6 unknown");

    // Valid-only + filename ascending
    SaveScanOptions validOpts;
    validOpts.validOnly = true;
    validOpts.sortOrder = SaveSortOrder::filenameAscending;
    const auto validIndex = scanSaveDirectory(tmp.path, validOpts);
    check(validIndex.entries.size() == 5u, "validIndex size == 5");
    check(validIndex.entries[0].filename == "a_replay.mnmrep", "valid sort 0");
    check(validIndex.entries[1].filename == "b_campaign.mnmcamp", "valid sort 1");
    check(validIndex.entries[2].filename == "c_doors.mnmdr", "valid sort 2");
    check(validIndex.entries[3].filename == "d_mission.mnmmis", "valid sort 3");
    check(validIndex.entries[4].filename == "e_legacy.sav", "valid sort 4");

    // Format filter (battleReplay, including corrupt so UI can surface repair/delete)
    SaveScanOptions repOpts;
    repOpts.formatFilter = {SaveFormatKind::battleReplay};
    repOpts.sortOrder = SaveSortOrder::modifiedDescending;
    const auto repIndex = scanSaveDirectory(tmp.path, repOpts);
    check(repIndex.entries.size() == 2u, "repIndex size == 2");
    check(repIndex.entries[0].filename == "a_replay.mnmrep" && repIndex.entries[0].valid, "repIndex 0");
    check(repIndex.entries[1].filename == "f_corrupt.mnmrep" && !repIndex.entries[1].valid, "repIndex 1");

    // maxFilesPerScan truncation
    SaveLibraryLimits smallLimit;
    smallLimit.maxFilesPerScan = 3u;
    const auto truncIndex = scanSaveDirectory(tmp.path, {}, smallLimit);
    check(truncIndex.scannedFileCount == 3u, "truncated scan count == 3");
    check(truncIndex.truncatedByFileLimit, "truncated flag set");
}

} // namespace

int main() {
    testAllFormatInspection();
    testFilenameValidationAndPosixSafety();
    testDirectoryScanFilteringAndSorting();
    std::cout << "save-library-test: all checks passed\n";
    return 0;
}
