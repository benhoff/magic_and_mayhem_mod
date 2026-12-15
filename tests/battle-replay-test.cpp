#include "persistence/battle_replay.hpp"
#include "persistence/snapshot.hpp"
#include "simulation/world.hpp"
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error("FAILED: " + message);
}

template <typename Fn>
void requireThrows(Fn&& fn, const std::string& message) {
    bool threw = false;
    try {
        fn();
    } catch (const std::exception&) {
        threw = true;
    }
    if (!threw)
        throw std::runtime_error("FAILED (expected throw): " + message);
}

mnm::game::Bytes makeBytes(std::initializer_list<std::uint8_t> list) {
    return mnm::game::Bytes(list.begin(), list.end());
}

void testDigestAndCrc32() {
    const auto a = makeBytes({'C', 'M', 'D', '1', 0x01, 0x02, 0x03});
    const auto b = makeBytes({'C', 'M', 'D', '1', 0x01, 0x02, 0x04});
    require(mnm::game::computeReplayDigest(a) == mnm::game::computeReplayDigest(a),
            "FNV-1a digest deterministic");
    require(mnm::game::computeReplayDigest(a) != mnm::game::computeReplayDigest(b),
            "FNV-1a digest sensitive to single bit change");

    // Standard IEEE 802.3 CRC32 check vector for ASCII "123456789" == 0xCBF43926.
    const std::string vector = "123456789";
    const std::uint32_t crc = mnm::game::computeReplayCrc32(
        reinterpret_cast<const std::uint8_t*>(vector.data()), vector.size());
    require(crc == 0xcbf43926u, "IEEE 802.3 CRC32 check vector mismatch");
}

void testRecordPlaybackSeekAndFileRoundTrip() {
    using namespace mnm::game;

    // Build a real native World snapshot at tick 0, tick 20 (keyframe), and tick 40 (final).
    World world;
    const Bytes snap0 = encodeSnapshot(world.state());
    const std::uint64_t hash0 = computeReplayDigest(snap0);

    ReplayHeader hdr;
    hdr.scenarioId = "Multiplayer/MP01";
    hdr.mode = "multiplayer";
    hdr.seed = 20261215u;
    hdr.playerCount = 4;
    hdr.tickRateHz = 20;
    hdr.recordedUtc = "2026-12-15T22:45:00Z";
    hdr.initialSnapshot = snap0;
    hdr.metadata = {
        {"realm", "Celtic/Forest"},
        {"teams", "0,1,0,1"},
        {"format", "CMD1"},
    };

    BattleReplayRecorder rec;
    rec.begin(hdr);
    require(rec.recording(), "Recorder active after begin()");

    // Record multi-player simultaneous commands on tick 5, single on tick 12,
    // hash-only checkpoint on tick 10, keyframe snapshot checkpoint on tick 20,
    // and post-keyframe command on tick 25.
    rec.recordInput(5, 0, makeBytes({'C', 'M', 'D', '1', 0x10, 0x01}));
    rec.recordInput(5, 2, makeBytes({'C', 'M', 'D', '1', 0x10, 0x02}));
    rec.recordInput(12, 1, makeBytes({'C', 'M', 'D', '1', 0x20, 0x05}));

    for (int t = 0; t < 10; ++t)
        world.step();
    const std::uint64_t hash10 = computeReplayDigest(encodeSnapshot(world.state()));
    rec.recordCheckpoint(10, hash10); // Hash-only checkpoint (no snapshot).

    for (int t = 0; t < 10; ++t)
        world.step();
    const Bytes snap20 = encodeSnapshot(world.state());
    const std::uint64_t hash20 = computeReplayDigest(snap20);
    rec.recordCheckpoint(20, hash20, snap20); // Keyframe snapshot checkpoint!

    rec.recordInput(25, 3, makeBytes({'C', 'M', 'D', '1', 0x33, 0x09}));
    for (int t = 0; t < 20; ++t)
        world.step();
    const std::uint64_t hash40 = computeReplayDigest(encodeSnapshot(world.state()));

    const BattleReplay finished = rec.finish(40, hash40, ReplayOutcome::victory);
    require(!rec.recording(), "Recorder inactive after finish()");
    require(finished.inputs.size() == 4 && finished.checkpoints.size() == 2,
            "Recorded input and checkpoint counts");

    // Atomic POSIX file save + load round-trip.
    const auto tmpDir = std::filesystem::temp_directory_path() /
                        ("mnm-battle-replay-test-" + std::to_string(::getpid()));
    std::filesystem::remove_all(tmpDir);
    const auto mnrPath = tmpDir / "skirmish.mnr";
    const auto commit = saveBattleReplay(mnrPath, finished, false);
    require(commit.durable, "saveBattleReplay durable commit");
    requireThrows([&] { saveBattleReplay(mnrPath, finished, false); },
                  "saveBattleReplay refuses overwrite when overwrite=false");
    saveBattleReplay(mnrPath, finished, true);

    const BattleReplay loaded = loadBattleReplay(mnrPath);
    require(loaded.header.scenarioId == "Multiplayer/MP01" &&
                loaded.header.playerCount == 4 &&
                loaded.header.seed == 20261215u &&
                loaded.header.metadata.at("teams") == "0,1,0,1" &&
                loaded.header.initialSnapshot == snap0 &&
                loaded.footer.finalTick == 40 &&
                loaded.footer.finalStateHash == hash40 &&
                loaded.footer.outcome == ReplayOutcome::victory,
            "Loaded .mnr replay preserves all fields bit-for-bit");

    BattleReplayPlayer player(loaded);
    const auto tick5 = player.inputsForTick(5);
    require(tick5.size() == 2 && tick5[0].playerSlot == 0 && tick5[1].playerSlot == 2,
            "inputsForTick(5) returns both simultaneous player commands in order");
    require(player.inputsForTick(6).empty(), "inputsForTick(6) empty");
    require(player.inputsForTick(25).size() == 1 && player.inputsForTick(25)[0].playerSlot == 3,
            "inputsForTick(25) returns slot 3 command");

    // Verify deterministic hash checking and desync reporting.
    require(!player.verifyStateHash(10, hash10).has_value(), "Matching tick 10 checkpoint");
    require(!player.verifyStateHash(20, hash20).has_value(), "Matching tick 20 keyframe");
    require(!player.verifyStateHash(40, hash40).has_value(), "Matching final tick 40 hash");

    const auto ckDesync = player.verifyStateHash(20, hash20 ^ 1ull);
    require(ckDesync.has_value() && ckDesync->tick == 20 && !ckDesync->isFinalHash &&
                ckDesync->expectedHash == hash20,
            "Checkpoint desync detected cleanly");
    const auto finalDesync = player.verifyStateHash(40, hash40 ^ 0xffull);
    require(finalDesync.has_value() && finalDesync->tick == 40 && finalDesync->isFinalHash,
            "Final hash desync detected cleanly");

    // Verify keyframe seek planning:
    // Seeking to tick 15 cannot use hash-only checkpoint at tick 10 -> starts from tick 0 (inputs 0..3).
    const auto seek15 = player.planSeek(15);
    require(!seek15.useKeyframeCheckpoint && seek15.startTick == 0 && seek15.targetTick == 15 &&
                seek15.inputBeginIndex == 0 && seek15.inputEndIndex == 3,
            "Seek before keyframe starts at tick 0 with inputs up to tick 15");

    // Seeking to tick 30 jumps directly to tick 20 keyframe (index 1) and replays only tick 25 input (index 3..4)!
    const auto seek30 = player.planSeek(30);
    require(seek30.useKeyframeCheckpoint && seek30.checkpointIndex == 1 &&
                seek30.startTick == 20 && seek30.targetTick == 30 &&
                seek30.inputBeginIndex == 3 && seek30.inputEndIndex == 4,
            "Seek after keyframe jumps directly to tick 20 snapshot");

    // Replay from tick 20 keyframe snapshot to tick 40 and confirm identical final state hash!
    World scrubbed;
    scrubbed.restore(decodeSnapshot(player.replay().checkpoints[seek30.checkpointIndex].worldSnapshot));
    require(computeReplayDigest(encodeSnapshot(scrubbed.state())) == hash20,
            "Keyframe snapshot restores tick 20 state identically");
    for (int t = 0; t < 20; ++t)
        scrubbed.step();
    require(!player.verifyStateHash(40, computeReplayDigest(encodeSnapshot(scrubbed.state()))).has_value(),
            "Scrubbed World fast-forward matches final tick 40 state hash");
    (void)hash0;

    // Symlink negative controls on load & save.
    const auto symPath = tmpDir / "link.mnr";
    std::filesystem::create_symlink(mnrPath, symPath);
    requireThrows([&] { loadBattleReplay(symPath); }, "loadBattleReplay refuses symlink");
    requireThrows([&] { saveBattleReplay(symPath, finished, true); },
                  "saveBattleReplay refuses symlink destination");
    std::filesystem::remove_all(tmpDir);
}

void testNegativeControlsAndValidation() {
    using namespace mnm::game;

    ReplayHeader hdr;
    hdr.scenarioId = "Celtic/Forest/CFsec01";
    hdr.mode = "realm";
    hdr.playerCount = 2;
    hdr.tickRateHz = 20;

    BattleReplayRecorder rec;
    rec.begin(hdr);
    rec.recordInput(5, 0, makeBytes({1, 2, 3}));
    requireThrows([&] { rec.recordInput(4, 0, makeBytes({1})); },
                  "Recorder rejects backward input tick");
    requireThrows([&] { rec.recordInput(5, 2, makeBytes({1})); },
                  "Recorder rejects playerSlot >= playerCount");
    requireThrows([&] { rec.recordInput(6, 0, Bytes{}); },
                  "Recorder rejects empty commandBytes");
    rec.recordCheckpoint(10, 0x1234ull);
    requireThrows([&] { rec.recordCheckpoint(10, 0x5678ull); },
                  "Recorder rejects duplicate checkpoint tick");
    requireThrows([&] { rec.finish(9, 0x9999ull, ReplayOutcome::draw); },
                  "Recorder rejects finalTick < lastCheckpointTick");

    const BattleReplay good = rec.finish(12, 0xabcdull, ReplayOutcome::draw);
    const Bytes encoded = encodeBattleReplay(good);

    // Flip 1 bit in payload -> CRC32 fails closed.
    Bytes flipped = encoded;
    flipped[encoded.size() / 2] ^= 0x01u;
    requireThrows([&] { decodeBattleReplay(flipped); }, "Bit flip rejected by CRC32");

    // Truncated stream fails closed.
    Bytes truncated(encoded.begin(), encoded.end() - 1);
    requireThrows([&] { decodeBattleReplay(truncated); }, "Truncated replay rejected");

    // Trailing garbage byte fails closed (CRC mismatch and length check).
    Bytes trailing = encoded;
    trailing.push_back(0x00u);
    requireThrows([&] { decodeBattleReplay(trailing); }, "Trailing garbage rejected");

    // Bad magic fails closed.
    Bytes badMagic = encoded;
    badMagic[0] = 'X';
    requireThrows([&] { decodeBattleReplay(badMagic); }, "Bad magic rejected");

    // Tight ReplayLimits enforcement fails closed.
    ReplayLimits tight;
    tight.maxTotalBytes = encoded.size() - 1;
    requireThrows([&] { decodeBattleReplay(encoded, tight); }, "Oversized replay rejected by limits");

    // Control characters in scenarioId fail closed.
    BattleReplay badCtrl = good;
    badCtrl.header.scenarioId = "bad\nname";
    requireThrows([&] { encodeBattleReplay(badCtrl); }, "Control byte in scenarioId rejected");
}

} // namespace

int main() {
    try {
        testDigestAndCrc32();
        testRecordPlaybackSeekAndFileRoundTrip();
        testNegativeControlsAndValidation();
        std::cout << "battle-replay-test: all checks passed\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
