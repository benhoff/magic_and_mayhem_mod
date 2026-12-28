#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace mnm::render {

// Static PE32 recovery constants from Chaos.exe (40209ca7):
// see research/runtime/pe32-map-fow-lighting.md.
// Scope: static binary-anchored formulas only (not a live_equivalence claim).
inline constexpr std::int8_t kPe32LightBrightest = 0;
inline constexpr std::int8_t kPe32LightDarkest = -127;
inline constexpr int kPe32FowRadiusIndex = 33; // 0x21 -> radius 17
inline constexpr int kPe32MinKernelIndex = 1;
inline constexpr int kPe32MaxKernelIndex = 33;
inline constexpr int kPe32MinKernelRadius = 1;
inline constexpr int kPe32MaxKernelRadius = 17;
inline constexpr int kPe32FowAmortizedTicks = 8;
inline constexpr int kPe32LightAmortizedTicks = 2;
inline constexpr std::size_t kPe32PowerPointSlots = 15;
inline constexpr std::size_t kPe32WizardSlots = 8;
inline constexpr std::uint16_t kPe32AnimatedTileFlagBit = 0x0008u;
inline constexpr std::uint32_t kPe32ManaSpriteObjectId = 0x13u; // 19
inline constexpr std::uint32_t kPe32DefaultManaSpriteRegenTicks = 4000u; // 0x0fa0 (200s @ 20 Hz)
inline constexpr std::uint32_t kPe32BlockedTerrainProp94 = 0x10u;

// Exact chaos.cfg [GLOBAL_OPTIONS] clamps (0x004e470d..0x004e491b).
std::int8_t clampPe32AmbientLight(int rawConfigValue);
std::int8_t clampPe32LightRamp(int rawConfigValue);
std::int8_t clampPe32NegativeLightLevel(int rawConfigValue);

// Exact 33-entry radius table [map+0x6404 + idx] for idx in 1..33: (idx >> 1) + 1.
int pe32KernelRadiusForIndex(int index);

// Exact 0x004f1af7..0x004f1b8b 3D octant attenuation kernel formula in [-127, 0].
std::int8_t pe32KernelVoxelValue(int dx, int dy, int dz, int radius, int lightRamp);

// Exact 0x004f1e84..0x004f1ea9 saturating additive dynamic light blend in [-127, 0].
std::int8_t pe32BlendDynamicLight(std::int8_t existing, std::int8_t kernelValue);

// Exact 0x004f2468..0x004f248e FOW live-max and persistent shroud-cap update.
void pe32ApplyFowSample(std::int8_t& liveCell,
                        std::int8_t& shroudCell,
                        std::int8_t kernelValue,
                        std::int8_t ambientLight);

// Exact 0x004f28f8 (period=8) and 0x004f2c80 (period=2) amortised batch budget.
int pe32AmortizedBatchSize(int remaining, int subTick, int period, bool forceRefresh = false);

// Maps Chaos.exe signed light/FOW value [-127, 0] to continuous [0, 255] brightness
// for FogOfWarGrid / emitIsometricFogOfWarDraws.
std::uint8_t pe32LightToBrightnessU8(std::int8_t lightValue);

struct Pe32LightConfig {
    std::int8_t ambientLight = -50;         // chaos.cfg AmbientLight=50 -> -50 (.data default -108)
    std::int8_t lightRamp = 7;              // chaos.cfg LightRamp=7 (.data default -16)
    std::int8_t indicatorLightLevel = -68;  // chaos.cfg IndicatorLightLevel=-68 (.data default -64)
    std::int8_t objectLightLevel = -90;     // chaos.cfg ObjectLightLevel=-90 (.data default -50)
    bool fowAndLightsEnabled = true;        // 0x005e1404 (NoLightSources=TRUE clears to false)
    bool fowEnabled = true;                 // [map+0x808]
    bool dynamicLightsEnabled = true;       // [map+0x80c]

    static Pe32LightConfig retailDefaults() { return {}; }
    static Pe32LightConfig binaryDataDefaults() {
        Pe32LightConfig cfg;
        cfg.ambientLight = -108;
        cfg.lightRamp = -16;
        cfg.indicatorLightLevel = -64;
        cfg.objectLightLevel = -50;
        return cfg;
    }
};

// Exact chaos.cfg [GLOBAL_OPTIONS] parser matching 0x004e470d..0x004e491b.
// Missing keys retain retailDefaults() (or binaryDataDefaults() if requested).
Pe32LightConfig parsePe32LightConfigFromChaosCfg(std::string_view iniText,
                                                 Pe32LightConfig base = Pe32LightConfig::retailDefaults());

// Precomputed 3D octant attenuation kernels matching Map::BuildLightKernels (0x004f1890).
class Pe32LightKernelTable {
public:
    explicit Pe32LightKernelTable(int lightRamp = 7);

    void rebuild(int lightRamp);
    int lightRamp() const { return lightRamp_; }

    int radiusForIndex(int index) const;
    std::int8_t sampleByRadius(int radius, int dx, int dy, int dz) const;
    std::int8_t sampleByIndex(int index, int dx, int dy, int dz) const;

private:
    int lightRamp_ = 7;
    std::array<std::vector<std::int8_t>, kPe32MaxKernelRadius + 1> tables_;
};

struct Pe32FowUnitProbe {
    int x = 0;
    int y = 0;
    int z = 0;
    int owner = -1;
    bool active = true;
    bool alive = true;
    int radiusIndex = kPe32FowRadiusIndex;
};

struct Pe32DynamicLightSource {
    int x = 0;
    int y = 0;
    int z = 0;
    int radiusIndex = 0; // 1..33 (0 = emits no dynamic light)
    bool active = true;
    bool inViewport = true;
};

struct Pe32VisionRelations {
    // Returns true iff owner shares FOW sight with localPlayer (0x004f287b..0x004f28b4).
    int localPlayer = 0;
    std::function<bool(int owner, int local)> alliedSharedVision;
    // Spectator fallback position when localPlayer < 0 (0x004f2a9f..0x004f2ac7).
    int spectatorCameraX = 0;
    int spectatorCameraY = 0;
};

struct Pe32LightFowStepReport {
    int fowUnitsEligible = 0;
    int fowUnitsProcessed = 0;
    bool fowCommitted = false;
    int lightsEligible = 0;
    int lightsProcessed = 0;
    bool lightsCommitted = false;
    int fowSubTickAfter = 0;
    int lightSubTickAfter = 0;
};

// 5-buffer 3D toroidal Fog-of-War & Dynamic Lighting compositor matching
// Chaos.exe 0x004f27a0 / 0x004f27d0 / 0x004f2ad0 / 0x004f2140 / 0x004f1c60.
class Pe32LightFowGrid {
public:
    Pe32LightFowGrid(int width, int height, int depth, Pe32LightConfig config = {});

    void reconfigure(const Pe32LightConfig& config);
    void resetAll(std::int8_t fillValue = kPe32LightDarkest);
    void loadShroudGrid(const std::vector<std::int8_t>& shroud);
    void setFowSubTick(int subTick) {
        const int rem = subTick % kPe32FowAmortizedTicks;
        fowSubTick_ = rem < 0 ? rem + kPe32FowAmortizedTicks : rem;
    }
    // Fast-forward fowRemaining_ and fowCursor_ for a mid-cycle .sav cutover
    // (0 < subTick < 8) using the exact 0x004f291b amortised batch recurrence
    // without stamping, so ticks subTick..7 stamp the exact same remaining units
    // as a continuous Chaos.exe run.
    void alignMidCycleCursor(int subTick,
                             const std::vector<Pe32FowUnitProbe>& units,
                             const Pe32VisionRelations& vision);
    void requestForceRefresh() { forceRefresh_ = true; } // 0x004f2dd0
    void clearForceRefresh() { forceRefresh_ = false; }

    int width() const { return width_; }
    int height() const { return height_; }
    int depth() const { return depth_; }
    int halfDepth() const { return halfDepth_; }
    const Pe32LightConfig& config() const { return config_; }
    const Pe32LightKernelTable& kernels() const { return kernels_; }
    bool forceRefreshPending() const { return forceRefresh_; }
    int fowSubTick() const { return fowSubTick_; }
    int lightSubTick() const { return lightSubTick_; }

    // Runs one 20 Hz tick of 0x004f27a0: UpdateFOW -> UpdateDynamicLights -> clear forceRefresh.
    Pe32LightFowStepReport stepTick(const std::vector<Pe32FowUnitProbe>& units,
                                    const Pe32VisionRelations& vision,
                                    const std::vector<Pe32DynamicLightSource>& lights);

    // Direct stamps (matching 0x004f2140 and 0x004f1c60).
    void stampFowAt(int cx, int cy, int cz, int radiusIndex = kPe32FowRadiusIndex);
    // Exact Chaos.exe 0x005670b1..0x005670d4 & 0x00567c7f..0x00567ca2 dialogue
    // Illuminate=True one-shot reveal: stamps FOW + explored shroud and updates
    // displayGrid immediately without introducing a persistent observation point.
    void stampImmediateFowReveal(int cx, int cy, int cz, int radiusIndex = kPe32FowRadiusIndex);
    // Strict PE32 machine-exact 0x005670b1..0x005670d4 / 0x00567c7f..0x00567ca2:
    // stamps into fowScratch_ + shroudGrid_ via stampFowAt() and then copies
    // fowScratch_ -> displayGrid_ verbatim (matching rep movsd 0x6c5c68 -> 0x6c5c5c).
    void stampPe32ImmediateFowReveal(int cx, int cy, int cz, int radiusIndex = kPe32FowRadiusIndex);
    void stampDynamicLightAt(int cx, int cy, int cz, int radiusIndex);

    // Cell queries (toroidal X/Y wrap, half-Z shift z >> 1 clamped to [0, halfDepth-1]).
    std::int8_t displayAt(int x, int y, int z) const;
    std::int8_t shroudAt(int x, int y, int z) const;
    std::int8_t fowSnapshotAt(int x, int y, int z) const;
    const std::vector<std::int8_t>& displayGrid() const { return displayGrid_; }
    const std::vector<std::int8_t>& shroudGrid() const { return shroudGrid_; }
    const std::vector<std::int8_t>& fowSnapshotGrid() const { return fowSnapshot_; }
    bool fowDirectToDisplay() const { return fowDirectToDisplay_; }

    // Exports one Z layer as continuous [0, 255] brightness values for native HUD/FOW draws.
    std::vector<std::uint8_t> exportLayerVisibilityU8(int z) const;

    // Exports max brightness across all half-Z layers per (x, y) column in [0, 255].
    std::vector<std::uint8_t> exportMaxColumnVisibilityU8() const;

    // Exports band-aligned [0, 255] FOW overlay visibility relative to AmbientLight
    // (255 visible/lit, 192 feather rim, 128 explored shroud, 0 unexplored) so
    // emitIsometricFogOfWarDraws collapses uniform regions into large <=64x64 tiles.
    std::vector<std::uint8_t> exportFowOverlayVisibilityU8() const;

private:
    std::size_t indexAt(int x, int y, int zHalf) const;
    int wrapCoord(int coord, int limit) const;
    int clampHalfZ(int z) const;
    bool unitSharesVision(const Pe32FowUnitProbe& unit, const Pe32VisionRelations& vision) const;

    int width_ = 0;
    int height_ = 0;
    int depth_ = 0;
    int halfDepth_ = 1;
    Pe32LightConfig config_;
    Pe32LightKernelTable kernels_;

    // Exact 5-buffer architecture from Map (+0x7cc..+0x7dc).
    std::vector<std::int8_t> displayGrid_;  // +0x7cc live display map
    std::vector<std::int8_t> lightScratch_; // +0x7d0 dynamic lighting scratch
    std::vector<std::int8_t> fowSnapshot_;  // +0x7d4 committed FOW snapshot
    std::vector<std::int8_t> fowScratch_;   // +0x7d8 FOW working scratch
    std::vector<std::int8_t> shroudGrid_;   // +0x7dc persistent explored shroud

    bool forceRefresh_ = true;     // 0x005e41a8 (default 1)
    bool lightPassActive_ = false; // [map+0x642a]
    bool anyDynamicLight_ = false; // [map+0x6426]
    bool fowDirectToDisplay_ = true; // [map+0x642e]

    int fowSubTick_ = 0;     // 0x006e8d90 (0..7)
    int fowRemaining_ = 0;   // 0x006e8d94
    std::size_t fowCursor_ = 0; // 0x006e8d9c

    int lightSubTick_ = 0;     // 0x006e8da0 (0..1)
    int lightRemaining_ = 0;   // 0x006e8da4
    std::size_t lightCursor_ = 0; // 0x006e8dac
};

// Exact 6-byte Magic Mist cell semantics from 0x00534380 / 0x00534490 / 0x005344e0.
struct Pe32MagicMistCell {
    std::uint16_t ttl = 0;
    std::int8_t zMax = 0;
    std::int8_t zMin = 0;
    std::int8_t animFrame = 0;
    std::int8_t animDelay = 0;
};

class Pe32MagicMistGrid {
public:
    Pe32MagicMistGrid(int width, int height, int frameCount = 8, int delayReload = 4);

    void clear();
    void setCell(int x, int y, std::uint16_t ttl, std::int8_t zMin, std::int8_t zMax,
                 std::int8_t animFrame = 0, std::int8_t animDelay = -1);
    void stampDisk(int cx, int cy, int radius, std::uint16_t ttl, std::int8_t zMin, std::int8_t zMax);

    // Exact 0x00534380 2-tick half-grid decay step.
    void stepTick();

    // Exact 0x00534490 and 0x005344e0 vertical range queries.
    bool isInMist(int x, int y, int z) const;
    bool isOnMistBoundary(int x, int y, int z) const;

    const Pe32MagicMistCell& cellAt(int x, int y) const;
    int width() const { return width_; }
    int height() const { return height_; }
    int parityPhase() const { return phase_; }
    bool active() const { return active_; }
    int activeCellCount() const { return activeCount_; }

private:
    int width_ = 0;
    int height_ = 0;
    int frameCount_ = 8;
    int delayReload_ = 4;
    int phase_ = 0;       // [+0x08]
    bool active_ = false; // [+0x0c]
    int activeCount_ = 0; // [+0x10]
    std::vector<Pe32MagicMistCell> cells_;
};

// Exact 0x004f2e20 (Phase 17a) animated map tile list node & scheduler.
struct Pe32AnimatedTileNode {
    int x = 0;
    int y = 0;
    int z = 0;
    std::uint16_t tileFlags = kPe32AnimatedTileFlagBit; // bit 0x0008 cleared on finish
    int currentFrame = 0;
    int finalFrame = 0;
    int ticksRemaining = 0;
    int ticksPerFrame = 1;
    int subTick = 0;
    bool loop = false;
};

struct Pe32AnimatedTileStepReport {
    std::size_t stepped = 0;
    std::size_t completed = 0;
    std::vector<Pe32AnimatedTileNode> finishedNodes;
};

class Pe32AnimatedTileScheduler {
public:
    void clear() { nodes_.clear(); }
    void enqueue(const Pe32AnimatedTileNode& node);
    Pe32AnimatedTileStepReport stepTick();
    std::size_t activeCount() const { return nodes_.size(); }
    const std::vector<Pe32AnimatedTileNode>& nodes() const { return nodes_; }

private:
    std::vector<Pe32AnimatedTileNode> nodes_;
};

// Exact 0x004f3900 (Phase 17b) Places-of-Power 15 x 8 timer matrix (120 DWORDs).
class Pe32PowerPointTimers {
public:
    void resetAll();
    void stepTick();
    void resetTimer(std::size_t powerPointIndex, std::size_t wizardSlot);
    std::uint32_t timer(std::size_t powerPointIndex, std::size_t wizardSlot) const;

private:
    std::array<std::array<std::uint32_t, kPe32WizardSlots>, kPe32PowerPointSlots> timers_{};
};

// Exact 0x004f7540 / 0x0052db54 (Phase 22) periodic Mana Sprite (Object ID 19) spawner.
struct Pe32ManaSpriteAnchor {
    int x = 0;
    int y = 0;
    int z = 0;
    bool objectHeadEmpty = true;       // [tile+0x6] == 0xffff
    std::uint32_t terrainProp94 = 0u;  // TerrainCatalog[tile.kind].prop94 != 0x10
};

struct Pe32ManaSpriteSpawnerConfig {
    std::uint32_t maxRegionOfPower = 15u;
    std::uint32_t maxManaSprites = 8u;
    std::uint32_t manaSpriteRegenRate = kPe32DefaultManaSpriteRegenTicks;
};

struct Pe32ManaSpriteSpawnResult {
    bool timerFired = false;
    bool spawned = false;
    std::size_t anchorIndex = 0u;
    int x = 0;
    int y = 0;
    int z = 0;
    std::uint32_t objectId = kPe32ManaSpriteObjectId;
};

class Pe32ManaSpriteSpawner {
public:
    explicit Pe32ManaSpriteSpawner(Pe32ManaSpriteSpawnerConfig config = {});

    void configure(Pe32ManaSpriteSpawnerConfig config);
    void reset(std::uint32_t initialNextSpawnTick = 0u);

    const Pe32ManaSpriteSpawnerConfig& config() const { return config_; }
    std::uint32_t nextSpawnTick() const { return nextSpawnTick_; }
    std::uint32_t activeManaSprites() const { return activeManaSprites_; }
    void setActiveManaSprites(std::uint32_t count) { activeManaSprites_ = count; }

    // Checks gameTick > nextSpawnTick (0x0046b8ce), reschedules nextSpawnTick = gameTick + regenRate,
    // and executes 0x004f7540 anchor selection and Object ID 19 spawn admission.
    Pe32ManaSpriteSpawnResult stepTick(std::uint32_t gameTick,
                                       const std::vector<Pe32ManaSpriteAnchor>& anchors,
                                       const std::function<std::uint32_t()>& nextPrng);

private:
    Pe32ManaSpriteSpawnerConfig config_{};
    std::uint32_t nextSpawnTick_ = 0u;
    std::uint32_t activeManaSprites_ = 0u;
};

} // namespace mnm::render
