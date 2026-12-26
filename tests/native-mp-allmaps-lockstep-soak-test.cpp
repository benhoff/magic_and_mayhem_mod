// End-to-end Multiplayer All-45-Maps Skirmish & Real-LiveSession 4-Peer TCP Lockstep Soak:
//   Sub-arm 1: Sweeps ALL 45 installed Realms/Multiplayer/Multiplayer.cfg maps (REGION1..45)
//              across 2..8 wizards, FFA/Team/1vAll, handicaps, Quick Battle rules
//              (Health, ControlLimit, Lives, GameTime, PoPs, ManaSprites, Artefacts,
//              MagicItems, SP1 toggle), verifying valid spawns, AI stepping, and snapshot
//              determinism, plus decoding all 24 shipped MultiplayerScript*.CFG files.
//   Sub-arm 2: Runs 4 independent real mnm::command_session::LiveSession instances
//              over real loopback TCP sockets (QtLockstepHostServer + 4x QtLockstepPeerClient)
//              for:
//                2A. 4-peer clean battle (moves, casts, summons, pause/resume, chat) ->
//                    100% byte-identical encodeSnapshot(live.exportState()) across all 4 peers.
//                2B. 4-peer mid-battle ABRUPT CRASH chaos (Peer 3 drops TCP socket at frame 16
//                    while 6 frames are in flight) -> Host synthesizes PlayerDrop(3) & flushes
//                    pending frames -> surviving Peers 1, 2, 4 finish 50 ticks byte-identical
//                    with zero deadlock.
//                2C. 4-peer 1-bit PRNG corruption negative control -> exact PE32 desync
//                    diagnostic across all 4 real LiveSession peers.

#include "lockstep_transport.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../assets/scenario_script.hpp"
#include "../game/persistence/snapshot.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHostAddress>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace game = mnm::game;
namespace enc = mnm::encounter;
namespace cs = mnm::command_session;
namespace net = mnm::net;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

bool waitUntil(const std::function<bool()>& pred, int timeoutMs = 10000) {
    QElapsedTimer timer;
    timer.start();
    while (!pred()) {
        if (timer.elapsed() > timeoutMs) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    return true;
}

std::uint32_t fnv1aBytes(const game::Bytes& bytes) {
    std::uint32_t h = 2166136261u;
    for (std::uint8_t b : bytes) {
        h ^= b;
        h *= 16777619u;
    }
    return h;
}

std::vector<std::uint8_t> readFileBytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    require(bool(in), "failed to open file: " + p.string());
    in.seekg(0, std::ios::end);
    const auto sz = in.tellg();
    require(sz >= 0, "failed to size file: " + p.string());
    in.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(sz));
    if (sz > 0) {
        in.read(reinterpret_cast<char*>(out.data()), sz);
        require(bool(in), "failed to read file: " + p.string());
    }
    return out;
}

std::vector<std::string> installedQuickBattleWizardPaths(const fs::path& install) {
    static const std::array<const char*, 8> kCandidates = {
        "Wizards/_start.wzd",
        "Wizards/Greek41.wzd",
        "Wizards/Celtic11.wzd",
        "Wizards/Celtic21.wzd",
        "Wizards/Greek31.wzd",
        "Wizards/Greek32.wzd",
        "Wizards/Medieval11.wzd",
        "Wizards/Medieval21.wzd",
    };
    std::vector<std::string> out;
    for (const char* rel : kCandidates) {
        if (fs::exists(install / rel)) {
            out.emplace_back(rel);
        }
    }
    require(out.size() >= 8u, "expected at least 8 installed wizard .wzd files");
    return out;
}

// ============================================================================
// Sub-arm 1: All 45 Installed Multiplayer.cfg Maps + 24 MultiplayerScript*.CFG
// ============================================================================
void subArm1All45MultiplayerMapsSweep(const fs::path& install, std::uint64_t seed) {
    const auto t0 = std::chrono::steady_clock::now();

    // 1A. Decode all shipped Realms/Multiplayer/MultiplayerScript*.CFG files.
    const fs::path mpDir = install / "Realms" / "Multiplayer";
    require(fs::is_directory(mpDir), "missing Realms/Multiplayer directory");
    std::size_t decodedMpScripts = 0;
    for (const auto& entry : fs::directory_iterator(mpDir)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::string fname = entry.path().filename().string();
        if (fname.rfind("MultiplayerScript", 0) == 0 &&
            fname.size() > 4 &&
            (fname.substr(fname.size() - 4) == ".CFG" ||
             fname.substr(fname.size() - 4) == ".cfg")) {
            const auto bytes = readFileBytes(entry.path());
            const auto res = mnm::assets::decodeScenarioScript(bytes);
            require(std::holds_alternative<mnm::assets::ScenarioScript>(res),
                    "failed to decode " + fname);
            ++decodedMpScripts;
        }
    }
    require(decodedMpScripts >= 20u,
            "expected >= 20 shipped MultiplayerScript*.CFG files, found " +
                std::to_string(decodedMpScripts));

    // 1B. Sweep all 45 installed Multiplayer.cfg maps across 2..8 wizards & QB rules!
    const auto regions = enc::listMultiplayerRegions(install);
    require(regions.size() == 45u,
            "expected all 45 installed Multiplayer.cfg regions, found " +
                std::to_string(regions.size()));

    const auto wizPaths = installedQuickBattleWizardPaths(install);
    static constexpr std::array<unsigned, 5> kWizardCounts{2u, 3u, 4u, 6u, 8u};
    // Small 2x2 and marquee 5x5 maps that must specifically survive 8-wizard stress!
    static const std::set<unsigned> kForce8WizardMaps{12u, 38u, 39u, 41u, 42u, 44u, 45u};

    std::size_t totalWizardsSpawned = 0;
    std::size_t totalTicksStepped = 0;
    std::size_t snapshotChecks = 0;

    for (std::size_t idx = 0; idx < regions.size(); ++idx) {
        const auto& reg = regions[idx];
        require(reg.id >= 1u && reg.id <= 45u && !reg.name.empty(),
                "invalid MultiplayerRegionInfo entry at index " + std::to_string(idx));
        const std::string tag = "MP REGION" + std::to_string(reg.id) + " (" + reg.name + ")";

        const unsigned wizCount =
            kForce8WizardMaps.count(reg.id)
                ? 8u
                : kWizardCounts[idx % kWizardCounts.size()];

        enc::RealmBattleRequest req;
        req.realm = "Multiplayer";
        req.regionId = reg.id;
        req.regionSeed = static_cast<std::uint32_t>(seed + reg.id * 13u);
        req.summonRoster = enc::allCreatureSpecies();
        req.poolCapacity = 96u;
        req.startingMana = 150u + static_cast<unsigned>((idx % 5u) * 50u);
        req.powerPointsOnly = true;
        req.enableFullSpellbook = true;
        req.enableStrategicAI = true;
        req.quickBattleNoInitialGuards = true;
        req.quickBattleHealth = 250u + static_cast<unsigned>((idx % 4u) * 100u);
        req.quickBattleControlLimit = 10u + static_cast<unsigned>((idx % 4u) * 4u);
        req.quickBattleLives = 1u + static_cast<unsigned>(idx % 4u);
        req.quickBattleGameTime = 15u + static_cast<unsigned>((idx % 3u) * 15u);
        req.quickBattlePlacesOfPower = 2u + static_cast<unsigned>(idx % 5u);
        req.quickBattleManaSprites = 4u + static_cast<unsigned>(idx % 8u);
        req.quickBattleArtefacts = 3u + static_cast<unsigned>(idx % 6u);
        req.quickBattleMagicItems = 5u + static_cast<unsigned>(idx % 10u);
        req.sp1Balance = (idx % 2u == 1u);

        std::array<unsigned, 8> handicaps{};
        for (unsigned w = 0; w < wizCount; ++w) {
            handicaps[w] = (w % 2u == 1u) ? 20u : 0u;
            unsigned team = w; // FFA by default
            if (idx % 3u == 1u) {
                team = w % 2u; // 2 Teams
            } else if (idx % 3u == 2u) {
                team = (w == 0u) ? 0u : 1u; // 1 vs All
            }
            req.wizards.push_back({wizPaths[w % wizPaths.size()], team, w == 0u, true});
            req.wizardDisplayNames.push_back("MPWiz_" + std::to_string(w + 1u));
        }
        req.quickBattleHandicaps = handicaps;

        const auto batBytes = enc::loadRealmBattleInputs(install, req);
        const auto profile = enc::decodeInputs(batBytes);
        require(profile.allWizardNames.size() == wizCount,
                tag + ": wizard profile count mismatch");

        auto rt = enc::runtime(profile);
        cs::LiveSession live(rt, static_cast<unsigned>(seed + reg.id));

        const auto& c0 = live.continuation();
        const auto dims = c0.world.dimensions;
        require(dims.x > 0 && dims.y > 0 && dims.z > 0, tag + ": invalid world dimensions");
        require(c0.native.wizards.has_value() &&
                    c0.native.wizards->controllers.size() == wizCount,
                tag + ": missing wizard controllers");

        // Verify all W wizards spawned alive, in-bounds, with exact handicap-scaled stats!
        for (unsigned w = 0; w < wizCount; ++w) {
            const auto& ctrl = c0.native.wizards->controllers[w];
            require(ctrl.actor < c0.world.creatures.size(), tag + ": wizard slot OOB");
            const auto& actor = c0.world.creatures[ctrl.actor];
            require(actor.ai.active && actor.ai.health > 0u,
                    tag + ": wizard " + std::to_string(w) + " did not spawn alive");
            require(actor.ai.position.x >= 0 && actor.ai.position.x < dims.x &&
                        actor.ai.position.y >= 0 && actor.ai.position.y < dims.y &&
                        actor.ai.position.z >= 0 && actor.ai.position.z < dims.z,
                    tag + ": wizard " + std::to_string(w) + " spawned out of bounds");

            const unsigned h = handicaps[w];
            const unsigned expHp = std::max(1u, *req.quickBattleHealth - (*req.quickBattleHealth * h) / 100u);
            const unsigned expMana = req.startingMana - (req.startingMana * h) / 100u;
            const unsigned expCtrl =
                *req.quickBattleControlLimit - (*req.quickBattleControlLimit * h) / 100u;
            require(actor.ai.maximumHealth == expHp,
                    tag + ": wizard " + std::to_string(w) + " handicap HP mismatch");
            require(ctrl.maximumMana == expMana,
                    tag + ": wizard " + std::to_string(w) + " handicap Mana mismatch");
            require(ctrl.spellbook.controlLimit == expCtrl,
                    tag + ": wizard " + std::to_string(w) + " handicap ControlLimit mismatch");
            ++totalWizardsSpawned;
        }

        // Step live Strategic AI ticks and verify invariants throughout.
        const unsigned stepTicks = 20u;
        for (unsigned t = 0; t < stepTicks; ++t) {
            (void)live.step();
            ++totalTicksStepped;
        }

        const auto& cEnd = live.continuation();
        for (const auto& cr : cEnd.world.creatures) {
            if (!cr.ai.active) {
                continue;
            }
            require(cr.ai.position.x >= 0 && cr.ai.position.x < dims.x &&
                        cr.ai.position.y >= 0 && cr.ai.position.y < dims.y &&
                        cr.ai.position.z >= 0 && cr.ai.position.z < dims.z,
                    tag + ": creature moved out of bounds during stepping");
        }

        // Periodic cold snapshot export/restore determinism check across varied maps.
        if (idx % 5u == 0u || kForce8WizardMaps.count(reg.id) > 0u) {
            const auto snapA = live.exportState();
            const auto encodedA = game::encodeSnapshot(snapA);
            auto liveCopy = cs::LiveSession::fromState(game::decodeSnapshot(encodedA), rt);
            for (unsigned t = 0; t < 10u; ++t) {
                (void)live.step();
                (void)liveCopy.step();
            }
            require(game::encodeSnapshot(live.exportState()) ==
                        game::encodeSnapshot(liveCopy.exportState()),
                    tag + ": cold snapshot reload diverged after 10 ticks");
            ++snapshotChecks;
        }
    }

    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
    std::cout << "[Sub-arm 1] All 45 Multiplayer.cfg maps + " << decodedMpScripts
              << " MP scripts PASSED (wizardsSpawned=" << totalWizardsSpawned
              << ", ticks=" << totalTicksStepped << ", snapChecks=" << snapshotChecks
              << ", ms=" << ms << ")\n";
}

// ============================================================================
// Sub-arm 2: Real LiveSession (MNMBAT01) 4-Peer Real-TCP Lockstep Chaos
// ============================================================================
struct RealSimPeer {
    std::uint8_t slot = 1;
    std::unique_ptr<net::QtLockstepPeerClient> netClient;
    cs::LiveSession live;
    std::uint32_t currentFrame = 0;
    std::uint32_t spellsSubmitted = 0;
    std::uint32_t movesSubmitted = 0;
    bool crashed = false;

    RealSimPeer(std::uint8_t s,
                std::shared_ptr<const cs::Runtime> rt,
                unsigned simSeed,
                const game::Pe32NetworkConfig& cfg)
        : slot(s),
          netClient(std::make_unique<net::QtLockstepPeerClient>(
              s, net::LockstepNetMode::Tcp, game::Pe32LockstepTransport::TcpIp, cfg)),
          live(std::move(rt), simSeed) {}

    std::uint32_t sampleLivePrngWord() const {
        const auto& c = live.continuation();
        const std::uint32_t rngA = c.native.random.words[c.native.random.left % 250u];
        const std::uint32_t rngB = c.native.random.words[c.native.random.right % 250u];
        const std::uint32_t stateMix = fnv1aBytes(game::encodeSnapshot(live.exportState()));
        return game::pe32PrngValidationWord(rngA ^ stateMix, rngB);
    }

    void applyLockstepEvent(const game::Pe32LockstepEvent& ev) {
        const auto op = static_cast<game::Pe32LockstepOpcode>(ev.opcode);
        if (ev.peerSlot < 1u || ev.peerSlot > 4u) {
            return;
        }
        const unsigned wizIdx = static_cast<unsigned>(ev.peerSlot - 1u);
        const auto& c = live.continuation();
        if (!c.native.wizards || wizIdx >= c.native.wizards->controllers.size()) {
            return;
        }
        const unsigned actorSlot = c.native.wizards->controllers[wizIdx].actor;
        if (actorSlot >= c.world.creatures.size() || !c.world.creatures[actorSlot].ai.active ||
            c.world.creatures[actorSlot].ai.health == 0u) {
            return;
        }
        const game::Handle h{actorSlot, c.generations[actorSlot]};
        const auto dims = c.world.dimensions;
        auto clampCell = [&](int x, int y, int z) -> game::Point {
            return {std::clamp(x, 1, std::max(1, dims.x - 2)),
                    std::clamp(y, 1, std::max(1, dims.y - 2)),
                    std::clamp(z, 0, std::max(0, dims.z - 1))};
        };

        if (op == game::Pe32LockstepOpcode::BattleOrderMove) {
            game::CreatureIntent intent;
            intent.actor = h;
            intent.kind = game::CreatureOrderKind::move;
            intent.position = clampCell(ev.arg1, ev.arg2, ev.arg3);
            live.command(intent);
            ++movesSubmitted;
        } else if (op == game::Pe32LockstepOpcode::SpellCast) {
            game::CreatureIntent intent;
            intent.actor = h;
            intent.kind = game::CreatureOrderKind::cast;
            intent.spell = ev.arg0;
            intent.position = clampCell(ev.arg1, ev.arg2, ev.arg3);
            live.command(intent);
            ++spellsSubmitted;
        }
    }
};

std::uint32_t pickCastableLearnedSpell(const cs::Continuation& c,
                                       unsigned wizIdx,
                                       bool preferProjectile) {
    const auto& ws = *c.native.wizards;
    const auto& ctrl = ws.controllers[wizIdx];
    const unsigned actorSlot = ctrl.actor;
    const unsigned manaFp8 = ws.admission.resource.at(actorSlot);
    auto affordable = [&](unsigned sp) {
        return sp < ctrl.learned.size() && ctrl.learned[sp] && cs::isWizardSpell(sp) &&
               sp < ws.admission.spells.size() &&
               ws.admission.spells[sp].cost * 256u <= manaFp8;
    };
    auto isGroundOrFallback = [](unsigned sp) {
        return cs::spellTargetsGround(sp) || sp == 71u || sp == 62u || sp == 89u;
    };
    if (preferProjectile) {
        for (unsigned sp : {71u, 62u, 89u}) {
            if (affordable(sp)) {
                return sp;
            }
        }
        for (unsigned sp = 24u; sp < 104u; ++sp) {
            if (affordable(sp) && isGroundOrFallback(sp)) {
                return sp;
            }
        }
    }
    for (unsigned sp = 1u; sp <= 23u; ++sp) {
        if (affordable(sp) && cs::isSummonSpell(sp)) {
            return sp;
        }
    }
    for (unsigned sp = 24u; sp < 104u; ++sp) {
        if (affordable(sp) && isGroundOrFallback(sp)) {
            return sp;
        }
    }
    return 0u;
}

enum class RealTcpChaosMode {
    CleanFourPeer,
    AbruptCrashPeer3,
    CorruptPrngPeer4,
};

void runRealLiveSessionFourPeerTcp(const fs::path& install,
                                   std::uint64_t seed,
                                   RealTcpChaosMode mode) {
    const auto wizPaths = installedQuickBattleWizardPaths(install);
    enc::RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 44u; // The Arena (compact 2x2 action-packed 4-wizard arena!)
    req.regionSeed = static_cast<std::uint32_t>(seed + 44u);
    req.summonRoster = enc::allCreatureSpecies();
    req.poolCapacity = 96u;
    req.startingMana = 300u;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = false; // Pure deterministic human-peer lockstep control!
    req.quickBattleNoInitialGuards = true;
    req.quickBattleHealth = 400u;
    req.quickBattleControlLimit = 20u;
    req.quickBattleLives = 3u;
    req.quickBattleGameTime = 15u;
    req.quickBattlePlacesOfPower = 4u;
    req.quickBattleManaSprites = 8u;
    req.quickBattleArtefacts = 4u;
    req.talismans = {2u, 2u, 2u};
    if (mode == RealTcpChaosMode::CleanFourPeer) {
        // Test authentic shared Quick Battle magic-item sampling & auto-slotting for all 4 humans!
        req.quickBattleMagicItems = 6u;
    } else {
        // Test full multi-human spellbook with explicit summon + projectile spells!
        req.grantIngredients = {1u, 3u, 4u, 7u};
        req.extraSpells = {1u, 3u, 71u, 72u};
    }
    for (unsigned w = 0; w < 4u; ++w) {
        req.wizards.push_back({wizPaths[w], w, /*human=*/true, /*useAuthenticSpellbook=*/false});
        req.wizardDisplayNames.push_back("TcpPeer" + std::to_string(w + 1u));
    }

    const auto batBytes = enc::loadRealmBattleInputs(install, req);
    const auto profile = enc::decodeInputs(batBytes);
    auto rt = enc::runtime(profile);

    net::QtLockstepHostServer host(net::LockstepNetMode::Tcp);
    for (std::uint8_t s = 1u; s <= 4u; ++s) {
        require(host.expectPeerSlot(s, "TcpPeer" + std::to_string(s)), "host register slot");
    }
    std::string err;
    require(host.startListening(QHostAddress::LocalHost, 0, &err), "host tcp listen: " + err);

    std::vector<std::uint8_t> hostDisconnected;
    QObject::connect(&host, &net::QtLockstepHostServer::peerDisconnected,
                     [&](quint8 s) { hostDisconnected.push_back(static_cast<std::uint8_t>(s)); });

    game::Pe32NetworkConfig cfg;
    cfg.messageResendDelayMs = 100;
    const unsigned simSeed = static_cast<unsigned>(seed + 9001u);

    std::vector<std::unique_ptr<RealSimPeer>> peers;
    for (std::uint8_t s = 1u; s <= 4u; ++s) {
        peers.push_back(std::make_unique<RealSimPeer>(s, rt, simSeed, cfg));
        require(peers.back()->netClient->connectToHost(QHostAddress::LocalHost, host.listenPort()),
                "peer connect failed");
    }
    require(waitUntil([&]() {
                for (const auto& p : peers) {
                    if (!p->netClient->isConnected()) {
                        return false;
                    }
                }
                return true;
            }),
            "all 4 real-sim TCP peers connected");

    for (auto& p : peers) {
        p->netClient->primeInitialLookahead();
        require(p->netClient->sendSessionSetup("TcpPeer" + std::to_string(p->slot)), "peer setup");
        require(p->netClient->sendLobbyReady(), "peer ready");
    }
    require(waitUntil([&]() {
                if (!host.host().sessionStarted()) {
                    return false;
                }
                for (const auto& p : peers) {
                    if (!p->netClient->client().sessionStarted()) {
                        return false;
                    }
                }
                return true;
            }),
            "4-peer real-sim TCP session started");

    require(peers[0]->netClient->sendChatMessage("Real LiveSession 4-peer TCP match!"), "chat tx");

    // Verify all 4 human wizards initialized learned spells cleanly on peer 0.
    {
        const auto& c0 = peers[0]->live.continuation();
        require(c0.native.wizards && c0.native.wizards->controllers.size() == 4u,
                "expected 4 wizard controllers");
        for (unsigned w = 0; w < 4u; ++w) {
            unsigned learnedCount = 0;
            for (bool l : c0.native.wizards->controllers[w].learned) {
                if (l) {
                    ++learnedCount;
                }
            }
            require(learnedCount >= 3u,
                    "human wizard " + std::to_string(w) +
                        " has too few learned spells: " + std::to_string(learnedCount));
        }
    }

    const std::uint32_t kTotalFrames = 50u;
    std::uint32_t summonSpellsQueued = 0u;
    QElapsedTimer guard;
    guard.start();

    auto allDone = [&]() {
        for (const auto& p : peers) {
            if (p->crashed || p->netClient->client().desynced()) {
                continue;
            }
            if (p->currentFrame < kTotalFrames) {
                return false;
            }
        }
        return true;
    };

    while (!allDone()) {
        require(guard.elapsed() < 20000, "real-sim 4-peer TCP lockstep deadlocked/timed out!");
        for (auto& p : peers) {
            if (p->crashed || p->netClient->client().desynced() || p->currentFrame >= kTotalFrames) {
                continue;
            }
            const std::uint32_t f = p->currentFrame;
            if (mode == RealTcpChaosMode::AbruptCrashPeer3 && p->slot == 3u && f == 16u) {
                // Hard-kill Peer 3 TCP socket mid-battle while 6 frames are in flight!
                p->netClient->disconnectFromHost();
                p->crashed = true;
                continue;
            }
            if (!p->netClient->canAdvanceFrame(f)) {
                continue;
            }

            // Enqueue deterministic real battle orders across all 4 wizards!
            const auto& c = p->live.continuation();
            const unsigned actorSlot = c.native.wizards->controllers[p->slot - 1u].actor;
            const auto pos = c.world.creatures[actorSlot].ai.position;
            if (f == static_cast<std::uint32_t>(2u + p->slot)) {
                game::Pe32LockstepEvent mv;
                mv.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::BattleOrderMove);
                mv.peerSlot = p->slot;
                mv.arg1 = pos.x + ((p->slot % 2u == 0u) ? -2 : 2);
                mv.arg2 = pos.y + ((p->slot <= 2u) ? 2 : -2);
                mv.arg3 = pos.z;
                p->netClient->queueLocalEvent(mv);
            } else if (f == static_cast<std::uint32_t>(8u + p->slot * 2u)) {
                const bool preferProj = (p->slot % 2u == 0u);
                const std::uint32_t spellId =
                    pickCastableLearnedSpell(c, static_cast<unsigned>(p->slot - 1u), preferProj);
                require(spellId != 0u,
                        "no castable learned spell found for human peer " +
                            std::to_string(p->slot));
                if (cs::isSummonSpell(spellId)) {
                    ++summonSpellsQueued;
                }
                game::Pe32LockstepEvent sp;
                sp.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::SpellCast);
                sp.peerSlot = p->slot;
                sp.arg0 = spellId;
                sp.arg1 = cs::isSummonSpell(spellId) ? pos.x : (pos.x + 2);
                sp.arg2 = pos.y;
                sp.arg3 = pos.z;
                p->netClient->queueLocalEvent(sp);
            } else if (mode == RealTcpChaosMode::CleanFourPeer && p->slot == 1u && f == 24u) {
                game::Pe32LockstepEvent pauseEv;
                pauseEv.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepPause);
                pauseEv.peerSlot = 1u;
                p->netClient->queueLocalEvent(pauseEv);
            } else if (mode == RealTcpChaosMode::CleanFourPeer && p->slot == 1u && f == 27u) {
                game::Pe32LockstepEvent resEv;
                resEv.opcode = static_cast<std::uint8_t>(game::Pe32LockstepOpcode::LockstepResume);
                resEv.peerSlot = 1u;
                p->netClient->queueLocalEvent(resEv);
            }

            std::uint32_t prng = p->sampleLivePrngWord();
            if (mode == RealTcpChaosMode::CorruptPrngPeer4 && p->slot == 4u && f == 14u) {
                prng ^= 1u;
            }
            require(p->netClient->sendFramePacket(f, prng), "peer sendFramePacket failed");

            const auto rep = p->netClient->executeFrame(
                f, [&](const game::Pe32LockstepEvent& ev) { p->applyLockstepEvent(ev); });
            if (mode == RealTcpChaosMode::CorruptPrngPeer4 &&
                rep.status == game::Pe32FrameExecuteStatus::PrngDesync) {
                require(rep.diagnostic == game::kPe32LockstepPrngDesyncMessage,
                        "unexpected desync diagnostic on real LiveSession");
                continue;
            }
            require(rep.status == game::Pe32FrameExecuteStatus::Executed,
                    "real-sim executeFrame failed on slot " + std::to_string(p->slot));
            if (!p->netClient->client().paused()) {
                (void)p->live.step();
            }
            ++p->currentFrame;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }

    if (mode == RealTcpChaosMode::CorruptPrngPeer4) {
        for (const auto& p : peers) {
            require(p->netClient->client().desynced(),
                    "real-sim TCP PRNG corruption missed on slot " + std::to_string(p->slot));
            require(p->netClient->client().lastDiagnostic() == game::kPe32LockstepPrngDesyncMessage,
                    "wrong desync diagnostic on slot " + std::to_string(p->slot));
        }
        return;
    }

    std::optional<game::Bytes> refSnap;
    std::size_t activeCreaturesEnd = 0;
    for (const auto& p : peers) {
        if (mode == RealTcpChaosMode::AbruptCrashPeer3 && p->slot == 3u) {
            require(p->crashed && p->currentFrame == 16u, "Peer 3 expected to crash at frame 16");
            continue;
        }
        require(p->currentFrame == kTotalFrames,
                "surviving peer " + std::to_string(p->slot) + " did not reach frame 50");
        require(!p->netClient->client().desynced(),
                "surviving peer " + std::to_string(p->slot) + " unexpectedly desynced");
        require(!p->netClient->client().chatLog().empty() &&
                    p->netClient->client().chatLog().front() ==
                        "[TcpPeer1]: Real LiveSession 4-peer TCP match!",
                "real-sim TCP chat sync mismatch");
        if (mode == RealTcpChaosMode::AbruptCrashPeer3) {
            require(p->netClient->client().droppedPeers().count(3u) == 1u,
                    "surviving peer " + std::to_string(p->slot) + " missed PlayerDrop(3)");
        }
        const auto snap = game::encodeSnapshot(p->live.exportState());
        if (!refSnap) {
            refSnap = snap;
            for (const auto& cr : p->live.continuation().world.creatures) {
                if (cr.ai.active) {
                    ++activeCreaturesEnd;
                }
            }
        } else {
            require(snap == *refSnap,
                    "real LiveSession snapshot diverged between surviving TCP peers!");
        }
        require(p->movesSubmitted >= 3u && p->spellsSubmitted >= 3u,
                "expected real moves and spells executed on peer " + std::to_string(p->slot));
    }
    if (summonSpellsQueued > 0u) {
        require(activeCreaturesEnd >= 5u,
                "expected real summoned creatures alongside 4 wizards (got " +
                    std::to_string(activeCreaturesEnd) + ")");
    }
    if (mode == RealTcpChaosMode::AbruptCrashPeer3) {
        require(std::find(hostDisconnected.begin(), hostDisconnected.end(), 3u) !=
                    hostDisconnected.end(),
                "host did not emit peerDisconnected(3) on abrupt TCP crash");
    }
}

void subArm2RealLiveSessionTcpLockstepChaos(const fs::path& install, std::uint64_t seed) {
    const auto t0 = std::chrono::steady_clock::now();
    runRealLiveSessionFourPeerTcp(install, seed, RealTcpChaosMode::CleanFourPeer);
    runRealLiveSessionFourPeerTcp(install, seed, RealTcpChaosMode::AbruptCrashPeer3);
    runRealLiveSessionFourPeerTcp(install, seed, RealTcpChaosMode::CorruptPrngPeer4);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
    std::cout << "[Sub-arm 2] Real LiveSession 4-peer TCP lockstep (clean + abrupt Peer3 crash "
                 "recovery + 1-bit PRNG desync negative control) PASSED (ms="
              << ms << ")\n";
}

} // namespace

int main(int argc, char** argv) try {
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    QCoreApplication app(argc, argv);

    if (argc < 2) {
        std::cerr << "Usage: native-mp-allmaps-lockstep-soak-test INSTALL_ROOT [--seed N]\n";
        return 2;
    }
    const fs::path install(argv[1]);
    std::uint64_t seed = 20261226ull;
    int onlySubArm = 0;
    for (int i = 2; i < argc; ++i) {
        if (std::string(argv[i]) == "--seed" && i + 1 < argc) {
            seed = std::stoull(argv[++i]);
        } else if (std::string(argv[i]) == "--subarm" && i + 1 < argc) {
            onlySubArm = std::stoi(argv[++i]);
        }
    }

    const auto tStart = std::chrono::steady_clock::now();
    if (onlySubArm == 0 || onlySubArm == 1) {
        subArm1All45MultiplayerMapsSweep(install, seed);
    }
    if (onlySubArm == 0 || onlySubArm == 2) {
        subArm2RealLiveSessionTcpLockstepChaos(install, seed);
    }

    const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - tStart)
                             .count();
    std::cout << "native-mp-allmaps-lockstep-soak-test: ALL SUB-ARMS PASSED (seed=" << seed
              << ", total_ms=" << totalMs << ")\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "native-mp-allmaps-lockstep-soak-test FAILED: " << e.what() << "\n";
    return 1;
}
