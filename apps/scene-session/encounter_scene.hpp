#pragma once
#include "native_source.hpp"
#include "encounter_vfx_fow.hpp"
#include "session.hpp"
#include "../native-encounter/campaign_mission.hpp"
#include "../native-encounter/pe32_fow_driver.hpp"
#include "../native-encounter/commander.hpp"
#include "../../game/persistence/snapshot.hpp"
#include "../../game/simulation/creature_rules_session.hpp"
#include "../../game/simulation/difficulty_artifacts.hpp"
#include "../../renderer/scenes/pe32_iso_projection.hpp"
#include <QImage>
#include <QPointF>
#include <map>
#include <set>
#include <variant>
#include <vector>

namespace mnm::assets {
struct EffectAnimationCatalog;
}

namespace mnm::encounter {
struct Profile;
}

namespace mnm::scene {
using EncounterOrderTarget = std::variant<game::Point, SceneIdentity>;
struct EncounterOrders {
  std::optional<EncounterOrderTarget> active;
  std::vector<EncounterOrderTarget> queued;
  bool pending = false, patrol = false;
  std::optional<SceneIdentity> guard;
};
enum class BattleResult { playing, victory, defeat };
struct BattlePower {
  game::Point stand;
  int player, enemy; // Occupying slots, or -1 when absent.
  unsigned rate, period, nextPulse;
  int controllingOwner = -1; // 0..7 when uncontested, -1 when neutral/contested.
  bool contested = false;
};
struct BattleWizardSummary {
  unsigned slot = 0;
  unsigned team = 0;
  bool human = false;
  bool alive = false;
  unsigned health = 0;
  unsigned maxHealth = 1;
  unsigned mana = 0;
  unsigned remainingLives = 0;
  std::string name;
};
struct BattleSummonSpell {
  unsigned spellId = 0;
  unsigned cost = 0;
  std::string name;
};
struct BattleSpellEntry {
  unsigned spellId = 0;
  unsigned cost = 0;
  unsigned alignment = 1; // 0=Law, 1=Neutral, 2=Chaos
  unsigned category = 0;  // command_session::NativeSpellCategory
  unsigned castWindup = 0;
  bool targetsActor = false;
  bool targetsGround = false;
  bool hostile = false;
  std::string name;
};
struct BattlePendingCast {
  unsigned spellId = 0;
  unsigned remainingTicks = 0;
  unsigned totalTicks = 0;
  std::string name;
};
const char *spellName(unsigned spellId);
const char *ingredientName(unsigned ingredientId);
struct BattleStatus {
  BattleResult result;
  SceneIdentity wizard;
  unsigned health, enemyHealth, mana, maximumMana;
  unsigned summonCost, cureCost, sphereCost;
  std::optional<BattlePower> power{};
  bool roster = false;
  unsigned faunCost = 0, bloodLustCost = 0;
  unsigned enemyWizardSlot = 3;
  std::string realmLabel{};
  std::vector<BattleSummonSpell> summonSpells{};
  std::vector<BattlePower> realmPowerSites{};
  // Stage S6 full spellbook, talismans, alignment balance, windup & telemetry.
  bool spellbookEnabled = false;
  int alignmentBalance = 0;
  unsigned controlLimit = 0;
  std::array<unsigned, 3> talismanCounts{};
  std::array<unsigned, 21> ingredients{};
  std::array<int, 63> talismanAssignments{};
  std::vector<BattleSpellEntry> learnedSpells{};
  std::optional<BattlePendingCast> pendingCast{};
  unsigned interruptions = 0;
  unsigned terrainEdits = 0;
  unsigned subversions = 0;
  unsigned teleports = 0;
  unsigned dispels = 0;
  unsigned itemsCollected = 0;
  // Multi-wizard (2..8) roster & team outcome summary.
  std::vector<BattleWizardSummary> wizards{};
  unsigned livingWizards = 0;
  unsigned survivingFactions = 0;
  int winningOwner = -1;
  unsigned quickBattleLives = 1u;
  int localOwner = 0;
};
struct EncounterStepTiming {
  double simulationMs = 0.0;
  double prepareMs = 0.0;
  double renderMs = 0.0;
  double totalMs = 0.0;
  std::uint32_t tick = 0;
};
// Read-only S7b scripted campaign mission snapshot exposed to HUD and battle shell.
struct EncounterMissionStatus {
  std::string realm;
  std::int32_t regionId = 0;
  std::string regionName;
  std::int32_t difficulty = 1;
  bool pausedForDialogue = false;
  std::optional<encounter::MissionDialogueRecord> pendingDialogue;
  std::optional<std::int32_t> highlightedTutorialSpell;
  std::vector<encounter::MissionPortal> portals;
  std::vector<game::DoorInstance> doors;
  std::vector<game::DoorEvent> doorEventHistory;
  std::int64_t totalExperience = 0;
  std::int64_t maxRegionExperience = 0;
  std::set<std::uint32_t> awardedIngredients;
  std::set<std::int32_t> gainedItems;
  std::vector<encounter::MissionRewardNotice> rewardHistory;
  std::optional<encounter::MissionRewardNotice> latestReward;
  bool exitedViaPortal = false;
  std::string playerName;
  std::string rivalName;
  bool rivalActivated = false;
  bool rivalAlive = false;
  encounter::MissionOutcome outcome = encounter::MissionOutcome::inProgress;
  encounter::MissionExecutionStats stats{};
  std::uint64_t scenarioTick = 0;
};
enum class EncounterWorldObjectSource : std::uint8_t {
  worldObject = 0,
  mapItem = 1,
};
struct PickedWorldObject {
  EncounterWorldObjectSource source = EncounterWorldObjectSource::worldObject;
  unsigned id = 0;
  command_session::NativeWorldObjectKind category =
      command_session::NativeWorldObjectKind::food;
  command_session::NativeMapItemKind mapItemKind =
      command_session::NativeMapItemKind::manaShard;
  unsigned itemId = 0;
  game::Point position{};
  unsigned health = 0;
  unsigned maximumHealth = 0;
  bool destructible = false;
  std::string label;
};
// Read-only presentation atlas decoded from installed Sprites/*.spr and portraits.
struct EncounterArtAtlas {
  struct EffectAniFrameSpec {
    std::uint32_t assetIndex = 0;
    std::uint32_t printer = 31;
    std::vector<std::uint32_t> frames;
  };
  std::filesystem::path installRoot;
  std::vector<QImage> spellIcons;
  std::vector<QImage> creaturePortraits;
  QImage wizardPortrait;
  std::vector<QImage> quickBattlePortraits;
  struct ManaOrbSlice {
    QImage image;
    int originX = 0;
    int originY = 0;
  };
  std::vector<QImage> manaShardFrames;
  std::vector<ManaOrbSlice> manaBlackSlices;
  std::vector<ManaOrbSlice> manaDullSlices;
  std::vector<ManaOrbSlice> manaYellowSlices;
  std::vector<QImage> magicItemFrames;
  std::vector<QImage> markerFrames;
  std::vector<QImage> cureFrames;
  std::vector<QImage> subvertFrames;
  std::vector<QImage> projectileFrames;
  std::vector<QImage> hazardFrames;
  std::vector<QImage> totemFrames;
  std::vector<QImage> lightningFrames;
  std::map<unsigned, EffectAniFrameSpec> worldObjectAnimSpecs;
  std::map<unsigned, EffectAniFrameSpec> spellEffectAnimSpecs;
  mutable std::map<std::uint32_t, std::vector<QImage>> effectFileFramesCache;
  mutable std::map<std::string, QImage> dialoguePortraitCache;
  mutable bool manaOrbCacheValid = false;
  mutable unsigned manaOrbCacheMana = 0;
  mutable unsigned manaOrbCacheMax = 0;
  mutable unsigned manaOrbCacheCost = 0;
  mutable QImage manaOrbCacheImage;

  QImage spellIcon(unsigned spellId) const;
  QImage artifactIcon(unsigned objectId) const;
  QImage unitPortrait(unsigned type) const;
  QImage quickBattleWizardPortrait(int portraitIndex) const;
  QImage mapItemSprite(unsigned kind, unsigned itemId, unsigned tick) const;
  QImage markerFrame(unsigned index) const;
  QImage manaOrbIcon(unsigned mana, unsigned maxMana, unsigned cost = 0) const;
  QImage worldObjectSprite(unsigned objectType, unsigned tick) const;
  QImage effectSprite(unsigned extendedKind, unsigned spellId, unsigned tick) const;
  QImage dialoguePortrait(const std::string &portraitName) const;
  bool hasWorldObjectSprite(unsigned objectType) const;
  bool hasSpellEffectSprite(unsigned spellId) const;
};
// Installed Celtic Plains checkpoint and its view-zero scene.
// The native session owns the tick and continuation. The scene owns the camera.
class EncounterScene {
  SceneManifest manifest_;
  std::uint64_t epoch_ = 1u;
  std::uint64_t revision_ = 0;
  NativeSceneSourceBindings bindings_;
  std::shared_ptr<const encounter::Profile> encounterProfile_;
  std::shared_ptr<const command_session::NativeCreatureProfile> profile_;
  game::CreatureRuleSession simulation_;
  std::unique_ptr<encounter::LoadedCampaignMission> loadedMission_;
  std::unique_ptr<encounter::CampaignMissionSession> mission_;
  std::optional<encounter::MissionStepReport> lastMissionStepReport_;
  // Read-only view shared by rendering, input and HUD until the next commit.
  mutable std::shared_ptr<const command_session::Continuation> current_;
  render::GlBlitter gl_;
  std::unique_ptr<SceneSession> scene_;
  std::optional<render::GpuFrame> pendingGpuFrame_;
  SceneFramePlan frame_;
  std::uint32_t tick_ = 0, preparedTick_ = 0;
  std::uint64_t preparedEpoch_ = 0u;
  EncounterStepTiming lastStepTiming_{};
  std::vector<std::uint8_t> exploredVisibility_;
  std::vector<std::uint8_t> currentVisibility_;
  std::vector<std::uint8_t> scratchVisibility_;
  std::uint64_t visibilityRevision_ = 0;
  struct FowCacheKey {
    int dimsX = 0, dimsY = 0, dimsZ = 0;
    std::uint32_t view = 0, span = 0, diagonal = 0, cutLevel = 0, mode = 0;
    std::int32_t column = 0, row = 0;
    std::int32_t f11 = 0, f15 = 0, f41 = 0, f45 = 0, f49 = 0, f4d = 0, f51 = 0, f55 = 0;
    std::int32_t wrapColumnPriority = 0, wrapRowPriority = 0;
    std::uint32_t specialLayer = 0;
    int vpLeft = 0, vpTop = 0, vpRight = 0, vpBottom = 0;
    std::uint64_t visibilityRevision = 0;
    bool operator==(const FowCacheKey &o) const {
      return dimsX == o.dimsX && dimsY == o.dimsY && dimsZ == o.dimsZ &&
             view == o.view && span == o.span && diagonal == o.diagonal &&
             cutLevel == o.cutLevel && mode == o.mode &&
             column == o.column && row == o.row &&
             f11 == o.f11 && f15 == o.f15 && f41 == o.f41 && f45 == o.f45 &&
             f49 == o.f49 && f4d == o.f4d && f51 == o.f51 && f55 == o.f55 &&
             wrapColumnPriority == o.wrapColumnPriority &&
             wrapRowPriority == o.wrapRowPriority &&
             specialLayer == o.specialLayer &&
             vpLeft == o.vpLeft && vpTop == o.vpTop &&
             vpRight == o.vpRight && vpBottom == o.vpBottom &&
             visibilityRevision == o.visibilityRevision;
    }
  };
  bool cachedFowValid_ = false;
  FowCacheKey cachedFowKey_{};
  std::vector<render::SceneDraw> cachedFowDraws_;
  struct WaterCacheKey {
    std::uint64_t epoch = 0;
    std::uint64_t cellEpoch = 0;
    std::uint32_t tickHalf = 0;
    int dimsX = 0, dimsY = 0, dimsZ = 0;
    std::uint32_t view = 0, span = 0, diagonal = 0, cutLevel = 0, mode = 0;
    std::int32_t column = 0, row = 0;
    std::int32_t f11 = 0, f15 = 0, f41 = 0, f45 = 0, f49 = 0, f4d = 0, f51 = 0, f55 = 0;
    std::int32_t wrapColumnPriority = 0, wrapRowPriority = 0;
    std::uint32_t specialLayer = 0;
    int vpLeft = 0, vpTop = 0, vpRight = 0, vpBottom = 0;
    unsigned waterLevel = 0;
    bool fogOfWar = false;
    std::uint64_t fowRev = 0;
    std::size_t maxWaterTiles = 0;
    bool operator==(const WaterCacheKey &o) const {
      return epoch == o.epoch && cellEpoch == o.cellEpoch && tickHalf == o.tickHalf &&
             dimsX == o.dimsX && dimsY == o.dimsY && dimsZ == o.dimsZ &&
             view == o.view && span == o.span && diagonal == o.diagonal &&
             cutLevel == o.cutLevel && mode == o.mode &&
             column == o.column && row == o.row &&
             f11 == o.f11 && f15 == o.f15 && f41 == o.f41 && f45 == o.f45 &&
             f49 == o.f49 && f4d == o.f4d && f51 == o.f51 && f55 == o.f55 &&
             wrapColumnPriority == o.wrapColumnPriority &&
             wrapRowPriority == o.wrapRowPriority &&
             specialLayer == o.specialLayer &&
             vpLeft == o.vpLeft && vpTop == o.vpTop &&
             vpRight == o.vpRight && vpBottom == o.vpBottom &&
             waterLevel == o.waterLevel && fogOfWar == o.fogOfWar &&
             fowRev == o.fowRev && maxWaterTiles == o.maxWaterTiles;
    }
  };
  bool cachedWaterValid_ = false;
  WaterCacheKey cachedWaterKey_{};
  std::vector<render::SceneDraw> cachedWaterDraws_;
  std::size_t cachedWaterTileCount_ = 0u;
  std::uint64_t waterDrawCacheHits_ = 0u;
  struct PostDrawCacheKey {
    std::uint64_t epoch = 0;
    std::uint64_t stateRevision = 0;
    std::uint32_t tick = 0;
    std::uint32_t deathFinaleTicks = 0;
    std::uint64_t cellEpoch = 0;
    int dimsX = 0, dimsY = 0, dimsZ = 0;
    std::uint32_t view = 0, span = 0, diagonal = 0, cutLevel = 0, mode = 0;
    std::int32_t column = 0, row = 0;
    std::int32_t f11 = 0, f15 = 0, f41 = 0, f45 = 0, f49 = 0, f4d = 0, f51 = 0, f55 = 0;
    std::int32_t wrapColumnPriority = 0, wrapRowPriority = 0;
    std::uint32_t specialLayer = 0;
    int vpLeft = 0, vpTop = 0, vpRight = 0, vpBottom = 0;
    std::size_t maxExtra = 0;
    bool spellVfx = false;
    bool fogOfWar = false;
    bool usePe32Light = false;
    bool ambientEnv = false;
    bool statusPrintFx = false;
    std::uint64_t fowRev = 0;
    std::uint64_t minimapVisRev = 0;
    bool enableWaterVfx = false;
    bool enableWeatherVfx = false;
    unsigned waterLevel = 0;
    render::WeatherKind weatherKind = render::WeatherKind::none;
    float weatherIntensity = 0.0f;
    std::uint64_t weatherOverrideRev = 0;
    std::size_t bloodSplatterCount = 0;
    std::size_t transientEffectCount = 0;
    std::uint32_t nextTransientSlot = 0;
    std::size_t wizardDeathCount = 0;
    std::uint32_t nextWizardDeathSlot = 0;
    std::size_t fireworkCount = 0;
    std::size_t pe32ParticleCount = 0;
    std::uint64_t pe32ParticlesSpawned = 0;
    std::size_t pe32LightningCount = 0;
    std::uint64_t pe32LightningSpawned = 0;
    bool pe32MagicMistActive = false;
    bool subtickDynamic = false;
    double visualTickOffset = 0.0;
    bool operator==(const PostDrawCacheKey &o) const {
      return epoch == o.epoch && stateRevision == o.stateRevision &&
             tick == o.tick && deathFinaleTicks == o.deathFinaleTicks &&
             cellEpoch == o.cellEpoch &&
             dimsX == o.dimsX && dimsY == o.dimsY && dimsZ == o.dimsZ &&
             view == o.view && span == o.span && diagonal == o.diagonal &&
             cutLevel == o.cutLevel && mode == o.mode &&
             column == o.column && row == o.row &&
             f11 == o.f11 && f15 == o.f15 && f41 == o.f41 && f45 == o.f45 &&
             f49 == o.f49 && f4d == o.f4d && f51 == o.f51 && f55 == o.f55 &&
             wrapColumnPriority == o.wrapColumnPriority &&
             wrapRowPriority == o.wrapRowPriority &&
             specialLayer == o.specialLayer &&
             vpLeft == o.vpLeft && vpTop == o.vpTop &&
             vpRight == o.vpRight && vpBottom == o.vpBottom &&
             maxExtra == o.maxExtra && spellVfx == o.spellVfx &&
             fogOfWar == o.fogOfWar && usePe32Light == o.usePe32Light &&
             ambientEnv == o.ambientEnv && statusPrintFx == o.statusPrintFx &&
             fowRev == o.fowRev && minimapVisRev == o.minimapVisRev &&
             enableWaterVfx == o.enableWaterVfx && enableWeatherVfx == o.enableWeatherVfx &&
             waterLevel == o.waterLevel && weatherKind == o.weatherKind &&
             weatherIntensity == o.weatherIntensity &&
             weatherOverrideRev == o.weatherOverrideRev &&
             bloodSplatterCount == o.bloodSplatterCount &&
             transientEffectCount == o.transientEffectCount &&
             nextTransientSlot == o.nextTransientSlot &&
             wizardDeathCount == o.wizardDeathCount &&
             nextWizardDeathSlot == o.nextWizardDeathSlot &&
             fireworkCount == o.fireworkCount &&
             pe32ParticleCount == o.pe32ParticleCount &&
             pe32ParticlesSpawned == o.pe32ParticlesSpawned &&
             pe32LightningCount == o.pe32LightningCount &&
             pe32LightningSpawned == o.pe32LightningSpawned &&
             pe32MagicMistActive == o.pe32MagicMistActive &&
             subtickDynamic == o.subtickDynamic &&
             visualTickOffset == o.visualTickOffset;
    }
  };
  bool cachedPostDrawsValid_ = false;
  PostDrawCacheKey cachedPostDrawsKey_{};
  std::vector<render::SceneDraw> cachedPostDraws_;
  EncounterVfxFowStats cachedPostDrawStats_{};
  std::uint64_t postDrawCacheHits_ = 0u;
  std::uint64_t weatherOverrideRevision_ = 0u;
  mutable bool cachedPowerSitesValid_ = false;
  mutable std::uint64_t cachedPowerSitesEpoch_ = 0u;
  mutable std::uint64_t cachedPowerSitesRevision_ = 0u;
  mutable std::uint32_t cachedPowerSitesTick_ = 0u;
  mutable std::vector<encounter::RealmPowerSite> cachedPowerSites_;
  EncounterArtAtlas art_;
  bool inWorldSpellVfx_ = true;
  bool inWorldFogOfWar_ = true;
  std::optional<int> observerOwner_;
  bool inWorldAmbientEnvironment_ = false;
  render::WeatherConfig ambientWeather_{};
  std::optional<render::WeatherConfig> weatherOverride_;
  std::size_t sceneDrawLimit_ = 24576;
  EncounterVfxFowStats lastVfxStats_{};
  assets::PrintFxCatalog printFxCatalog_{};
  render::ColorLutConfig colorLutConfig_{};
  assets::EffectTypeCatalog effectTypeCatalog_{};
  assets::ObjectCatalog objectCatalog_{};
  game::ArtifactCatalog artifactCatalog_ = game::canonicalInstalledArtifactCatalog();
  struct LoadedEffectAniRecipe {
    assets::ResourceId resource{};
    std::uint32_t assetIndex = 0;
    std::uint32_t sequence = 0;
    std::uint32_t printer = 31;
    bool registeredInSession = false;
    std::vector<assets::AnimationRecord> records;
    std::vector<reconstruction::AnimationControllerState> cycleStates;
    std::vector<std::uint32_t> spriteFrames;
  };
  struct ActiveTransientEffect {
    std::uint32_t slotId = 0;
    std::uint32_t generation = 1;
    std::uint32_t effectType = 0; // 13=EXPLODE, 41=SUMMON_CREATURE, 45=LARGE_EXPLOSION, 82=DIGIT
    std::uint32_t aniOrdinal = 0;
    std::optional<std::uint32_t> overrideDigitSequence; // EFFECTS5 seq 12..61 for EffectType 0x52
    game::Point fine{};
    game::Point cell{};
    std::uint32_t ageTicks = 0;
    std::uint32_t maxTicks = 24;
    std::uint32_t delayTicks = 0;
    std::uint32_t sourceSlot = UINT32_MAX;
    bool emitLight = false;
    render::Rgb8 lightColor{255, 196, 104};
    std::optional<reconstruction::NoCdAnimationController> controller;
  };
  struct TrackedExtendedEffectVisual {
    unsigned spell = 0;
    command_session::NativeExtendedEffectKind kind =
        command_session::NativeExtendedEffectKind::none;
    game::Point fine{};
    game::Point cell{};
    unsigned appliedCount = 0;
    std::size_t trailCount = 0;
    bool resolved = false;
    bool explosionSpawned = false;
  };
  struct TrackedCreatureProjectileVisual {
    unsigned spell = 0;
    game::Point fine{};
    game::Point cell{};
  };
  std::vector<LoadedEffectAniRecipe> effectAniRecipes_;
  std::map<unsigned, unsigned> objectAnimOrdinal_;
  // Authentic Chaos.exe Effect 39/88 floating pickup animations (effectani.cfg Data1 seqs),
  // Effect 38 EAT_FOOD bite animations (ANI_61 + foodId), Effect 55 ARTIFACT_TELEPORT (ANI_10),
  // and Effect 82 (0x52 DIGIT) floating number sequences (ANI_82..86 + digit 0..9 in EFFECTS5).
  std::map<unsigned, LoadedEffectAniRecipe> objectPickupRecipes_;
  std::map<unsigned, LoadedEffectAniRecipe> foodEatRecipes_;
  std::optional<LoadedEffectAniRecipe> artifactTeleportRecipe_;
  std::map<std::uint32_t, LoadedEffectAniRecipe> floatingDigitRecipes_;
  struct ActiveArtifactPickupVisual {
    std::uint32_t slotId = 0;
    std::uint32_t generation = 1;
    encounter::ArtifactPickupKind kind = encounter::ArtifactPickupKind::wizardPickup;
    encounter::ArtifactPickupPhase phase = encounter::ArtifactPickupPhase::risingOnCarrier;
    unsigned objectType = 0;
    unsigned followedSlot = UINT32_MAX;
    game::Point fine{};
    game::Point prevFine{};
    bool resumedDescending = false;
    std::optional<reconstruction::NoCdAnimationController> controller;
    std::optional<reconstruction::NoCdAnimationController> teleportController;
  };
  std::map<std::uint64_t, ActiveArtifactPickupVisual> activePickupVisuals_;
  std::map<unsigned, game::Point> trackedManaSprites_;
  bool manaSpritesSeeded_ = false;
  std::uint32_t nextPickupVisualSlot_ = 30000u;
  std::set<unsigned> authenticSpellIds_;
  std::vector<ActiveTransientEffect> transientEffects_;
  std::uint32_t nextTransientEffectSlot_ = 1u;
  std::map<std::pair<unsigned, unsigned>, TrackedExtendedEffectVisual> trackedExtendedEffects_;
  std::uint64_t lastSeenEffectImpactSeq_ = 0u;
  std::uint64_t lastSeenCharmCueSeq_ = 0u;
  std::uint64_t lastSeenBlastSparkleCueSeq_ = 0u;
  std::optional<game::Point> lastExplosionFine_;
  std::map<std::pair<unsigned, unsigned>, TrackedCreatureProjectileVisual> trackedCreatureProjectiles_;
  std::uint64_t totalSummonBurstVisualsSpawned_ = 0u;
  std::uint64_t totalCreateSpellVisualsSpawned_ = 0u;
  std::uint64_t totalExplosionVisualsSpawned_ = 0u;
  std::uint64_t totalSmokeTrailVisualsSpawned_ = 0u;
  std::uint64_t totalBuryBurstVisualsSpawned_ = 0u;
  std::uint64_t totalFloatingNumberDigitsSpawned_ = 0u;
  std::uint64_t totalGroundOrderBeaconsSpawned_ = 0u;
  std::optional<game::Point> lastGroundOrderBeaconCell_;
  render::Pe32VfxConfig pe32VfxConfig_{};
  int pe32SelectTolerance_ = render::kPe32RetailSelectTolerance;
  std::optional<render::Pe32ParticleManager> pe32Particles_;
  std::uint64_t totalPe32ParticlesSpawned_ = 0u;
  std::optional<render::Pe32LightningPool> pe32Lightning_;
  std::uint64_t totalPe32LightningBoltsSpawned_ = 0u;
  std::uint32_t lastObservedWizardCasts_ = 0u;
  std::uint32_t pe32ParticleRng_ = 0x13572468u;
  render::Pe32LightConfig pe32LightConfig_{};
  std::optional<render::Pe32LightFowGrid> pe32LightFow_;
  encounter::Pe32FowDriver pe32FowDriver_;
  std::optional<render::Pe32MagicMistGrid> pe32MagicMist_;
  render::Pe32AnimatedTileScheduler pe32AnimatedTiles_{};
  render::Pe32PowerPointTimers pe32PowerPointTimers_{};
  render::Pe32ManaSpriteSpawner pe32ManaSpriteSpawner_{};
  std::vector<std::uint8_t> pe32LightVisibility_;
  std::size_t pe32LightShadedTiles_ = 0u;
  std::uint64_t lightVisibilityRevision_ = 0u;
  std::uint32_t lastPe32LightTick_ = 0u;
  bool pe32LightSeeded_ = false;
  bool pe32SavedShroudApplied_ = false;
  std::size_t consumedIlluminationStamps_ = 0u;
  std::optional<std::array<double, 3>> terrainTintOverride_;
  struct TrackedActorVisual {
    bool active = false;
    unsigned health = 0;
    int owner = -1;
    game::Point position{};
  };
  struct ActiveWizardDeathEffect {
    std::uint32_t slotId = 0;
    std::uint32_t generation = 1;
    game::Point fine{};
    game::Point cell{};
    std::uint32_t ageTicks = 0;
    std::optional<reconstruction::NoCdAnimationController> controller;
  };
  struct ActiveWizardFirework {
    std::uint32_t slotId = 0;
    std::uint32_t generation = 1;
    std::uint8_t colorIndex = 0; // 0=blue(seq 7), 1=green(seq 8), 2=red(seq 6)
    game::Point fine{};
    game::Point prevFine{};
    game::Point targetFine{};
    std::uint32_t ageTicks = 0;
    std::optional<reconstruction::NoCdAnimationController> controller;
  };
  assets::ResourceId wizardDieResource_{};
  std::uint32_t wizardDieSequence_ = 0;
  std::vector<assets::AnimationRecord> wizardDieRecords_;
  assets::ResourceId fireworkResource_{};
  std::array<std::uint32_t, 3> fireworkSequences_{{7u, 8u, 6u}};
  std::array<std::vector<assets::AnimationRecord>, 3> fireworkRecords_;
  std::vector<ActiveWizardDeathEffect> wizardDeathEffects_;
  std::vector<ActiveWizardFirework> wizardDeathFireworks_;
  std::uint32_t nextWizardDeathSlot_ = 1u;
  std::uint32_t deathFinaleTicks_ = 0u;
  struct PowerPointTerrainAnim {
    std::vector<std::uint16_t> frames;
    unsigned ticksPerFrame = 1u;
    // Exact per-tick frame timeline unrolled via NoCdAnimationPlayer (honoring
    // per-frame opcode 1 delay switches and opcode 4 loop carry-over, e.g.
    // Celtic Swamp terrain.ani bubble sequences 32..34).
    std::vector<std::uint16_t> timeline;
    std::size_t loopStart = 0u;

    bool empty() const { return timeline.empty() && frames.empty(); }

    std::uint16_t frameAt(std::uint32_t tick) const {
      if (!timeline.empty()) {
        if (tick < timeline.size())
          return timeline[tick];
        const std::size_t loopLen =
            loopStart < timeline.size() ? (timeline.size() - loopStart) : 0u;
        if (loopLen == 0u)
          return timeline.back();
        return timeline[loopStart + ((tick - loopStart) % loopLen)];
      }
      if (frames.empty())
        return 0u;
      const unsigned tpf = std::max(1u, ticksPerFrame);
      return frames[static_cast<std::size_t>(tick / tpf) % frames.size()];
    }
  };
  struct PowerPointChargeVisual {
    struct FrameStep {
      std::uint32_t frame = 0u;
      int dx = 0;
      int dy = 0;
    };
    assets::ResourceId resource{};
    unsigned printerKind = 2u;
    std::vector<FrameStep> windup;
    std::vector<FrameStep> sustain;
    std::vector<FrameStep> winddown;
  };
  struct HermesAnimData {
    struct DirAnim {
      std::vector<std::uint32_t> flyFrames;
      std::uint32_t perchedFrame = 0u;
      bool hasPerchedFrame = false;
      int dx = -49;
      int dy = -33;
    };
    assets::ResourceId resource{};
    std::array<DirAnim, 8> dirs{};
  };
  struct HermesVisualState {
    enum class Phase { inactive, descending, perched, departing };
    Phase phase = Phase::inactive;
    game::Point targetCell{};
    int targetFineX = 0;
    int targetFineY = 0;
    int groundFineZ = 0;
    int fineX = 0;
    int fineY = 0;
    int fineZ = 0;
    int prevFineX = 0;
    int prevFineY = 0;
    int prevFineZ = 0;
    unsigned worldFacing = 5u; // Matches Chaos.exe 0x56781b (push $0x5)
    unsigned animTicks = 0u;
    unsigned departTicks = 0u;
    bool waitAfterDismiss = false;
  };
  struct LordKingVisual {
    assets::ResourceId resource{};
    std::vector<std::uint32_t> lordFrames;
    std::size_t lordLoopStart = 0u;
    std::vector<std::uint32_t> kingFrames;
    std::size_t kingLoopStart = 0u;
  };
  struct BodyPartResource {
    assets::ResourceId resource{};
    unsigned partCount = 0u; // frameCount / 9
  };
  struct ActiveBodyPartGib {
    std::uint32_t slotId = 0u;
    assets::ResourceId resource{};
    unsigned partIndex = 0u;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
    float groundZ = 0.0f;
    std::uint32_t ageTicks = 0u;
    std::uint8_t bounces = 0u;
    bool settled = false;
  };
  struct GroundOrderBeacon {
    bool active = false;
    game::Point cell{};
    std::uint32_t ageTicks = 0u;
    std::uint32_t maxTicks = 18u;
  };
  struct BloodSplatter {
    game::Point cell{};
    game::Point fine{};
    std::uint32_t seed = 0;
  };
  std::vector<BloodSplatter> bloodSplatters_;
  std::optional<LordKingVisual> lordKingVisual_;
  std::optional<assets::ResourceId> flysResource_;
  std::optional<assets::ResourceId> selcurResource_;
  std::map<unsigned, BodyPartResource> bodyPartResources_;
  std::vector<ActiveBodyPartGib> bodyPartGibs_;
  std::uint32_t nextBodyPartGibSlot_ = 1u;
  GroundOrderBeacon groundOrderBeacon_{};
  std::optional<game::Point> hoveredGroundTarget_;
  bool manualRoofRemoval_ = false;
  bool autoRoofCutActive_ = false;
  bool lockRoofCutLevel_ = false;
  std::uint64_t totalPowerSiteAmbientPulses_ = 0u;
  std::optional<game::Point> lastPowerSiteAmbientCell_;
  std::uint64_t totalPowerSiteChargeActivations_ = 0u;
  std::optional<game::Point> lastPowerSiteChargeCell_;
  void syncRoofCutLevel(const command_session::Continuation &state);

  struct PowerSiteEffectState {
    enum class Phase { idle, windup, sustain, winddown };
    Phase phase = Phase::idle;
    std::size_t index = 0u;
    std::uint32_t ambientPulseTicks = 0u;
  };
  struct PortalRingVisual {
    assets::ResourceId resource{};
    unsigned printerKind = 2u;
    // Sequences 1..4 of Sprites/Effects8.ani (ANI_68, 61 frames each).
    std::array<std::vector<PowerPointChargeVisual::FrameStep>, 4> quadrants{};
  };
  struct PortalVisualState {
    enum class Phase { idle, windup, sustain, winddown };
    std::uint32_t eventId = 0u;
    game::Point cell{};
    Phase phase = Phase::idle;
    std::size_t index = 0u;
    bool sawEntryStarted = false;
  };
  struct ActivePortalRingEffect {
    std::uint32_t slotBase = 0u;
    std::uint32_t eventId = 0u;
    game::Point cell{};
    std::size_t frameIndex = 0u;
  };
  PowerPointTerrainAnim powerPointTerrainAnim_{};
  std::vector<PowerPointTerrainAnim> terrainAnimSequences_;
  std::optional<PowerPointChargeVisual> powerPointChargeVisual_;
  std::optional<PowerPointChargeVisual> portalVisual_;
  std::optional<PortalRingVisual> portalRingVisual_;
  std::optional<HermesAnimData> hermesAnimData_;
  HermesVisualState hermesVisual_{};
  std::vector<PowerSiteEffectState> powerSiteEffects_;
  std::vector<PortalVisualState> portalVisualStates_;
  std::vector<ActivePortalRingEffect> activePortalRings_;
  std::uint32_t nextPortalRingSlot_ = 62000u;
  std::map<unsigned, TrackedActorVisual> trackedActors_;
  std::map<SceneIdentity, render::PrintFxPlaybackState> activePrintFx_;
  std::uint32_t lastPrintFxTick_ = 0;
  std::size_t lastColorLutActors_ = 0;
  std::size_t lastPrintFxActors_ = 0;
  std::map<SceneIdentity, std::array<int, 3>> previousFinePositions_;
  double lastInterpolationAlpha_ = 1.0;
  std::uint64_t renderedFrameCount_ = 0u;
  std::optional<reconstruction::TerrainCamera> pendingCamera_;
  bool baseCrocodileViewZero_ = false;
  std::uint32_t lastSyncedPublishTick_ = UINT32_MAX;
  std::uint64_t lastSyncedPublishEpoch_ = 0u;
  std::uint64_t lastSyncedPublishRevision_ = UINT64_MAX;
  std::uint64_t lastBoundVisibilityRevision_ = UINT64_MAX;
  bool lastBoundFowEnabled_ = false;
  struct BaseTerrainKey {
    std::uint64_t auxSessionId = 0;
    std::uint64_t cellEpoch = 0;
    int dx = 0, dy = 0, dz = 0;
    std::size_t cellsSize = 0;
    std::uint64_t portalSignature = 0u;
    bool operator==(const BaseTerrainKey &o) const {
      return auxSessionId == o.auxSessionId && cellEpoch == o.cellEpoch &&
             dx == o.dx && dy == o.dy && dz == o.dz &&
             cellsSize == o.cellsSize && portalSignature == o.portalSignature;
    }
  };
  struct AnimatedTerrainCell {
    std::size_t index = 0;
    std::uint16_t seqId = 0;
  };
  BaseTerrainKey cachedBaseTerrainKey_{};
  std::array<std::shared_ptr<assets::MapAsset>, 2> cachedTerrainBuffers_{};
  int cachedTerrainLastSlot_ = -1;
  std::uint32_t cachedTerrainAppliedPpFrame_ = 0xFFFFu;
  std::uint32_t cachedTerrainAppliedAnimTick_ = UINT32_MAX;
  std::uint64_t cachedTerrainContentRevision_ = 0u;
  std::uint64_t cachedTerrainGeometryRevision_ = 0u;
  std::vector<AnimatedTerrainCell> cachedAnimatedFlagCells_;
  std::vector<AnimatedTerrainCell> cachedLinkedAnimCells_;
  std::vector<std::size_t> cachedPowerPointCells_;
  struct CachedLightKey {
    bool fowEnabled = false;
    bool hasPe32Grid = false;
    bool hasWaterLayer = false;
    std::uint64_t lightRev = 0;
    unsigned shadingCount = 0;
    int dx = 0, dy = 0, dz = 0;
    bool operator==(const CachedLightKey &o) const {
      return fowEnabled == o.fowEnabled && hasPe32Grid == o.hasPe32Grid &&
             hasWaterLayer == o.hasWaterLayer && lightRev == o.lightRev &&
             shadingCount == o.shadingCount &&
             dx == o.dx && dy == o.dy && dz == o.dz;
    }
  };
  mutable CachedLightKey cachedLightKey_{};
  mutable std::shared_ptr<const ScenePublishedLight> cachedPublishedLight_;
  std::shared_ptr<const assets::MapAsset> prepareSharedTerrain(
      const command_session::Continuation &state);
  struct PendingDestructibleTarget {
    unsigned objectId = 0;
    unsigned cooldown = 0;
  };
  std::map<unsigned, PendingDestructibleTarget> pendingDestructibleTargets_;
  std::map<unsigned, std::uint32_t> pendingDoorTargets_;

  struct MissionTag {};
  EncounterScene(MissionTag, const std::filesystem::path &install,
                 encounter::LoadedCampaignMission loaded,
                 encounter::CampaignMissionSession mission,
                 QOpenGLContext *shareContext = nullptr,
                 QOffscreenSurface *externalSurface = nullptr,
                 std::optional<reconstruction::TerrainViewport> viewportOverride = std::nullopt);

  void publish(SceneSourceSnapshot, const command_session::Continuation *stateOverride = nullptr,
               double visualTickOffset = 0.0);
  void attachPublishedLight(SceneSourceSnapshot &, const command_session::Continuation &) const;
  void applyEntityVisibilityPolicy(SceneSourceSnapshot &, const command_session::Continuation &) const;
  void applyPowerPointTerrainAnimation(SceneSourceSnapshot &, const command_session::Continuation &) const;
  void applyPowerPointChargeEffects(SceneSourceSnapshot &, const command_session::Continuation &) const;
  void applyPortalVisualEffects(SceneSourceSnapshot &, const command_session::Continuation &) const;
  void advancePortalEffects(std::uint32_t dt);
  void applyHermesVisual(SceneSourceSnapshot &, const command_session::Continuation &) const;
  void applyBattlefieldSprites(SceneSourceSnapshot &, const command_session::Continuation &) const;
  void stepHermesVisual(const command_session::model::Extent &dims);
  void spawnBodyPartGibs(const command_session::model::AutonomousCreature &creature,
                         const command_session::model::Extent &dims, bool explosive);
  void advanceBodyPartGibs(const command_session::model::Extent &dims, std::uint32_t dt);
  void triggerGroundOrderBeacon(game::Point cell);
  void publishState(const command_session::Continuation &, double interpolationAlpha = 1.0,
                    bool forceTickSync = true);
  void syncPreparedTickIfBehind(const command_session::Continuation &);
  void capturePreviousFinePositions(const command_session::Continuation &);
  void loadEncryptedBundleAndChaosConfig(const assets::AssetStore &store);
  void bindCreatureProjectileVisuals(
      const assets::EffectAnimationCatalog &effectCatalog,
      const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims);
  void decodeAllEffectAniRecipes(
      const assets::EffectAnimationCatalog &effectCatalog,
      const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims);
  void bindWorldObjectAndPickupVisuals(
      const assets::EffectAnimationCatalog &effectCatalog,
      const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims);
  void bindFoodTeleportAndDigitRecipes(
      const assets::EffectAnimationCatalog &effectCatalog,
      const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims);
  void bindLevitatePlatformVisuals(
      const assets::AssetStore &store,
      const assets::EffectAnimationCatalog &effectCatalog,
      const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims);
  void bindFireFlameVisuals(
      const assets::EffectAnimationCatalog &effectCatalog,
      const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims);
  void bindExtendedSpellAndDeathVisuals();
  void bindPowerPointAndPortalVisuals(
      const std::vector<std::shared_ptr<const assets::Animation>> &sharedAnims);
  void loadEffectAniCatalogAndBindings(const assets::AssetStore &store);
  void loadPowerPointTerrainAnim(const assets::AssetStore &store);
  void loadHermesAnimation(const assets::AssetStore &store);
  void loadBattlefieldSpriteResources(const assets::AssetStore &store);
  void loadVisualFxCatalogs(const std::filesystem::path &install);
  void prewarmEncounterResources();
  void populateArtAtlasEffectSpecs();
  void seedPrintFxTracker(const command_session::Continuation &);
  void syncActivePrintFxBindings();
  void syncPe32MagicMistFromState(const command_session::Continuation &state);
  void spawnWizardDeathExplosion(const command_session::model::AutonomousCreature &wizard,
                                 const command_session::model::Extent &dims);
  void spawnWizardDeathFirework(const ActiveWizardDeathEffect &parent,
                                const command_session::model::Extent &dims);
  void advanceWizardDeathEffects(const command_session::model::Extent &dims, std::uint32_t dt);
  void populateWizardDeathBindings(NativeSceneSourceBindings &activeBindings) const;
  void spawnSummonBurstEffect(const command_session::model::AutonomousCreature &creature,
                              const command_session::Continuation &state);
  void spawnExplosionEffect(game::Point fine, game::Point cell,
                            const command_session::model::Extent &dims,
                            bool largeExplosion);
  void spawnSmokeTrailEffect(game::Point fine, game::Point cell,
                             const command_session::model::Extent &dims,
                             unsigned spellId);
  void spawnBurySparkleCurtain(game::Point aimCell, unsigned spellId,
                               const command_session::Continuation &state,
                               std::uint32_t sourceSlot = UINT32_MAX);
  void spawnFireBlastWaveCloud(game::Point aimCell, unsigned spellId,
                               const command_session::Continuation &state,
                               std::uint32_t sourceSlot = UINT32_MAX);
  void spawnMagicMistCloudWave(game::Point aimCell,
                               const command_session::Continuation &state,
                               std::uint32_t sourceSlot = UINT32_MAX);
  void spawnFloatingNumberEffect(game::Point cell, int value,
                                 const command_session::Continuation &state);
  void advanceTransientEffects(std::uint32_t dt);
  void populateTransientEffectBindings(NativeSceneSourceBindings &activeBindings,
                                       const command_session::Continuation &state) const;
  void updatePrintFxTracker(const command_session::Continuation &);
  std::uint32_t nextPe32ParticleRand();
  int nextPe32ParticleRandSigned(int span);
  void spawnPe32BloodBurst(const command_session::model::AutonomousCreature &creature,
                           int baseCount);
  void spawnPe32CastBurst(const command_session::model::AutonomousCreature &caster,
                          int count, std::uint32_t colorTag);
  void advanceActivePrintFx(const command_session::Continuation &state, std::uint32_t dt);
  void syncArtifactPickupVisuals(const command_session::Continuation &state, std::uint32_t dt);
  void trackActorPrintFxAndDeaths(const command_session::Continuation &state, std::uint32_t dt,
                                  std::set<std::tuple<int, int, int>> &explodedCellsThisTick);
  void trackExtendedEffectAndProjectileVisuals(
      const command_session::Continuation &state, std::uint32_t dt,
      std::set<std::tuple<int, int, int>> &explodedCellsThisTick);
  void advanceWizardParticles(const command_session::Continuation &state, std::uint32_t dt);
  void advancePe32EnvironmentEffects(const command_session::Continuation &state, std::uint32_t dt);
  void updateMinimapVisibility(const command_session::Continuation &);
  std::uint64_t currentStateRevision() const;
  const std::vector<encounter::RealmPowerSite> &cachedPowerSites(
      const command_session::Continuation &state) const;
  void invalidatePostDrawCaches();
  void redraw(SceneFramePlan, const command_session::Continuation *stateOverride = nullptr,
              double visualTickOffset = 0.0);
  std::optional<game::Point> pickedStand(int x, int y) const;
  std::optional<game::Point> resolveInteractionStand(const command_session::Continuation &state,
                                                     unsigned actorSlot,
                                                     game::Point targetCell,
                                                     bool preferAdjacent) const;
  void clearDestructibleTargets(const std::vector<SceneIdentity> &members);
  bool advancePendingDestructibleTargets();
  bool advancePendingDoorTargets();
  bool orderAttack(SceneIdentity attacker, SceneIdentity target, bool queued);

public:
  EncounterScene(const std::filesystem::path &install, game::State,
                 QOpenGLContext *shareContext = nullptr,
                 QOffscreenSurface *externalSurface = nullptr);
  static EncounterScene open(const std::filesystem::path &install,
                             const std::filesystem::path &checkpoint);
  static EncounterScene createMission(const std::filesystem::path &install,
                                      const encounter::InstalledMissionLoadOptions &options,
                                      QOpenGLContext *shareContext = nullptr,
                                      QOffscreenSurface *externalSurface = nullptr);
  static EncounterScene openMission(const std::filesystem::path &install,
                                    const encounter::InstalledMissionLoadOptions &options,
                                    const std::filesystem::path &checkpointPath,
                                    QOpenGLContext *shareContext = nullptr,
                                    QOffscreenSurface *externalSurface = nullptr);
  static std::unique_ptr<EncounterScene> createMissionUnique(
      const std::filesystem::path &install,
      const encounter::InstalledMissionLoadOptions &options,
      QOpenGLContext *shareContext = nullptr,
      QOffscreenSurface *externalSurface = nullptr,
      std::optional<reconstruction::TerrainViewport> viewportOverride = std::nullopt);
  static std::unique_ptr<EncounterScene> openMissionUnique(
      const std::filesystem::path &install,
      const encounter::InstalledMissionLoadOptions &options,
      const std::filesystem::path &checkpointPath,
      QOpenGLContext *shareContext = nullptr,
      QOffscreenSurface *externalSurface = nullptr);
  static std::unique_ptr<EncounterScene> openMissionFromBytes(
      const std::filesystem::path &install,
      const encounter::InstalledMissionLoadOptions &options,
      const game::Bytes &checkpointBytes,
      QOpenGLContext *shareContext = nullptr,
      QOffscreenSurface *externalSurface = nullptr,
      std::optional<reconstruction::TerrainViewport> viewportOverride = std::nullopt);

  const command_session::Continuation &committed() const;
  std::optional<BattleStatus> battle() const;
  bool isCampaignMission() const { return bool(mission_); }
  std::optional<EncounterMissionStatus> missionStatus() const;
  bool acknowledgeMissionDialogue(std::uint32_t eventId);
  std::optional<game::ScenarioDialogueChainResult>
  acknowledgeMissionDialogueAndChain(std::uint32_t eventId, bool skipDialogueChain = false);
  encounter::CampaignMissionSession *missionSession() { return mission_.get(); }
  const encounter::CampaignMissionSession *missionSession() const { return mission_.get(); }
  game::CommitResult saveMissionCheckpoint(const std::filesystem::path &path) const;
  // A rejected request leaves both the displayed frame and the World unchanged.
  void cast(SceneIdentity wizard, unsigned spell, std::optional<SceneIdentity> target = {});
  void castForWizard(SceneIdentity wizard, unsigned spell, std::optional<SceneIdentity> target = {});
  void castAtCell(SceneIdentity wizard, unsigned spell, game::Point cell);
  void castAtCellForWizard(SceneIdentity wizard, unsigned spell, game::Point cell);
  void castAtGround(SceneIdentity wizard, unsigned spell, int x, int y);
  std::optional<game::Point> resolveStandAtColumn(int column, int row) const;
  int localOwner() const;
  bool setLocalOwner(int owner);
  bool setWizardAiControlled(unsigned ownerIdx, bool aiControlled);
  bool applyWizardTalismanAssignments(unsigned ownerIdx,
                                      const std::array<int, 63> &assignments);
  std::optional<int> observerOwner() const { return observerOwner_; }
  bool setObserverOwner(std::optional<int> owner, bool centerCamera = true);
  int viewOwner(const command_session::Continuation &state) const;
  bool activateInventoryArtifact(SceneIdentity wizard, unsigned invIndex);
  bool activateInventoryArtifactForWizard(SceneIdentity wizard, unsigned invIndex);
  void step();
  // Decoupled fixed-timestep API: advance simulation by one 20 Hz tick without
  // rendering, then render 1..N interpolated display frames at alpha in [0, 1].
  bool stepSimulationOnly();
  // True while a wizard death mini-explosion (PE32 Effect 22 WIZARD_DIE + Effect 71 FIREWORKS)
  // is still playing out visually.
  bool hasActiveDeathEffects() const;
  // True while a 61-tick 4-quadrant PORTAL_RING (PE32 Effect 0x3f) exit animation is playing.
  bool hasActivePortalExitEffects() const;
  // Advances visual-only wizard death explosions, fireworks, portal rings, and particles by
  // one 20 Hz tick after battle outcome without mutating simulation state.
  void stepDeathEffectsOnly();
  void renderInterpolated(double alpha);
  void pan(int horizontal, int vertical, bool redrawNow = true);
  void centerCameraOnCell(game::Point cell, bool redrawNow = true);
  void rotateCamera(bool clockwise, bool redrawNow = true);
  void setCamera(const reconstruction::TerrainCamera &camera);
  game::Bytes encodeReplaySnapshot() const;
  bool restoreReplaySnapshotInPlace(const game::Bytes &snapshotBytes);
  bool mutateSandboxState(const std::function<void(command_session::Continuation &)> &mutator,
                          bool resetVisualTrackers = true);
  game::CommitResult save(const std::filesystem::path &) const;
  bool selectable(SceneIdentity) const;
  bool actorVisibleToLocal(const command_session::Continuation &state, unsigned slot) const;
  bool actorVisibleToLocal(unsigned slot) const;
  std::optional<EncounterOrders> ordersFor(SceneIdentity) const;
  // Install a native Move request from the displayed ground pixel. The
  // scheduler processes the route on a subsequent tick.
  std::optional<game::Point> requestMove(SceneIdentity, int x, int y);
  bool requestAttack(SceneIdentity attacker, SceneIdentity target);
  // Append one Attack behind the active Move and any waiting Move.
  std::optional<SceneIdentity> queueAttack(SceneIdentity attacker, int x, int y);
  // Append a picked order behind an active Move when queued is true.
  std::optional<EncounterOrderTarget> requestOrder(SceneIdentity, int x, int y,
                                                    bool queued = false);
  std::optional<EncounterOrderTarget> requestGroup(const std::vector<SceneIdentity> &,
      int x, int y, encounter::Formation, encounter::Directive, bool queued = false);
  std::optional<game::Point> requestGroupAtCell(const std::vector<SceneIdentity> &,
      game::Point cell, encounter::Formation, encounter::Directive, bool queued = false,
      bool exactCell = false);
  std::optional<game::Point> requestGroupInteractDoor(const std::vector<SceneIdentity> &,
      std::uint32_t doorId, encounter::Formation, bool queued = false);
  std::optional<game::Point> requestGroupAttackWorldObject(const std::vector<SceneIdentity> &,
      unsigned objectId, encounter::Formation, bool queued = false);
  bool requestGroupTarget(const std::vector<SceneIdentity> &, SceneIdentity target,
                          bool queued = false, bool guard = false);
  bool stopGroup(const std::vector<SceneIdentity> &);
  bool stopGroupForOwner(const std::vector<SceneIdentity> &, int owner);
  std::optional<SceneIdentity> pickActor(int x, int y) const;
  std::optional<SceneIdentity> pickActorPe32(int x, int y) const;
  std::vector<SceneIdentity> visibleSameTypeFriendlyActors(SceneIdentity clicked) const;
  std::optional<game::Point> pickGround(int x, int y) const;
  std::optional<game::Point> pickGroundPe32(int x, int y,
                                            std::optional<int> planeZ = std::nullopt) const;
  std::optional<QPointF> projectCellToScreen(game::Point cell) const;
  std::optional<game::Point> interpolatedActorFineCenter(SceneIdentity identity) const;
  render::Pe32IsoCamera pe32IsoCamera() const;
  int pe32SelectTolerance() const { return pe32SelectTolerance_; }
  void setPe32SelectTolerance(int tolerancePx) {
    pe32SelectTolerance_ = std::max(0, tolerancePx);
  }
  std::optional<PickedWorldObject> pickWorldObject(int x, int y) const;
  std::optional<encounter::MissionPortal> pickPortal(int x, int y) const;
  bool prefersWorldObjectOverPortal(int x, int y, const PickedWorldObject &obj,
                                    const encounter::MissionPortal &portal) const;
  std::optional<game::DoorInstance> pickDoor(int x, int y) const;
  unsigned spawnWorldObject(command_session::NativeWorldObject object);
  std::uint32_t spawnDoor(game::DoorInstance spec);
  std::optional<game::DoorInteractionResult> interactDoor(std::uint32_t doorId,
                                                          SceneIdentity actor);

  const game::World &world() const { return simulation_.world(); }
  const std::shared_ptr<const command_session::NativeCreatureProfile> &profile() const {
    return profile_;
  }
  const std::shared_ptr<const encounter::Profile> &encounterProfile() const {
    return encounterProfile_;
  }
  const NativeSceneSourceBindings &bindings() const { return bindings_; }
  const encounter::LoadedCampaignMission *loadedMission() const { return loadedMission_.get(); }
  const std::optional<encounter::MissionStepReport> &lastMissionStepReport() const {
    return lastMissionStepReport_;
  }
  const reconstruction::TerrainViewport &viewport() const { return manifest_.viewport; }
  std::uint32_t tick() const { return tick_; }
  const SceneFramePlan &frame() const { return frame_; }
  const SceneSession &scene() const { return *scene_; }
  const assets::MapAsset *currentTerrainMap() const {
    return (cachedTerrainLastSlot_ >= 0 &&
            cachedTerrainLastSlot_ < int(cachedTerrainBuffers_.size()))
               ? cachedTerrainBuffers_[std::size_t(cachedTerrainLastSlot_)].get()
               : nullptr;
  }
  const std::array<std::uint32_t, 8> &boundOwnerMarkerColors() const {
    return bindings_.ownerMarkerColors;
  }
  QImage present() const { return scene_->present(); }
  render::GpuFrame presentGpu() {
    if (pendingGpuFrame_) {
      auto frame = std::move(*pendingGpuFrame_);
      pendingGpuFrame_.reset();
      return frame;
    }
    return scene_->presentGpu();
  }
  render::Image read() { return scene_->read(); }
  render::Driver driver() const { return gl_.driver(); }
  render::RenderStats renderStats() const { return gl_.stats(); }
  const EncounterStepTiming &lastStepTiming() const { return lastStepTiming_; }
  const std::vector<std::uint8_t> &minimapVisibility() const { return currentVisibility_; }
  const EncounterArtAtlas &artAtlas() const { return art_; }
  void setInWorldSpellVfx(bool enabled);
  bool inWorldSpellVfx() const { return inWorldSpellVfx_; }
  void setInWorldFogOfWar(bool enabled);
  bool inWorldFogOfWar() const { return inWorldFogOfWar_; }
  void setInWorldAmbientEnvironment(bool enabled);
  bool inWorldAmbientEnvironment() const { return inWorldAmbientEnvironment_; }
  void setWeatherOverride(std::optional<render::WeatherConfig> weather);
  const render::WeatherConfig &activeWeather() const {
    return weatherOverride_ ? *weatherOverride_ : ambientWeather_;
  }
  const EncounterVfxFowStats &lastVfxStats() const { return lastVfxStats_; }
  std::size_t activePrintFxCount() const { return activePrintFx_.size(); }
  std::size_t lastColorLutActorCount() const { return lastColorLutActors_; }
  std::size_t lastPrintFxActorCount() const { return lastPrintFxActors_; }
  const assets::PrintFxCatalog &printFxCatalog() const { return printFxCatalog_; }
  const assets::EffectTypeCatalog &effectTypeCatalog() const { return effectTypeCatalog_; }
  const render::Pe32VfxConfig &pe32VfxConfig() const { return pe32VfxConfig_; }
  const render::Pe32ParticleManager *pe32Particles() const {
    return pe32Particles_ ? &*pe32Particles_ : nullptr;
  }
  std::size_t activePe32ParticleCount() const {
    return pe32Particles_ ? pe32Particles_->activeCount() : 0u;
  }
  std::uint64_t totalPe32ParticlesSpawned() const { return totalPe32ParticlesSpawned_; }
  const render::Pe32LightningPool *pe32Lightning() const {
    return pe32Lightning_ ? &*pe32Lightning_ : nullptr;
  }
  std::size_t activePe32LightningSegmentCount() const {
    return pe32Lightning_ ? pe32Lightning_->activeCount() : 0u;
  }
  std::uint64_t totalPe32LightningBoltsSpawned() const {
    return totalPe32LightningBoltsSpawned_;
  }
  const render::Pe32LightConfig &pe32LightConfig() const { return pe32LightConfig_; }
  const render::Pe32LightFowGrid *pe32LightFow() const {
    return pe32LightFow_ ? &*pe32LightFow_ : nullptr;
  }
  const render::Pe32MagicMistGrid *pe32MagicMist() const {
    return pe32MagicMist_ ? &*pe32MagicMist_ : nullptr;
  }
  const render::Pe32AnimatedTileScheduler &pe32AnimatedTiles() const { return pe32AnimatedTiles_; }
  const render::Pe32PowerPointTimers &pe32PowerPointTimers() const { return pe32PowerPointTimers_; }
  const render::Pe32ManaSpriteSpawner &pe32ManaSpriteSpawner() const {
    return pe32ManaSpriteSpawner_;
  }
  const std::vector<std::uint8_t> &pe32LightVisibility() const { return pe32LightVisibility_; }
  // Opt-in RBF-18 parity override for Chaos.exe's .sav cold-load stale underwater RGB tint
  // ({-0.3, 0.1, 0.7} from .data 0x005e15d8..e8 instead of <Realm>.cfg {-0.1, 0.1, 0.6}).
  void setTerrainTintOverride(std::optional<std::array<double, 3>> tint) {
    terrainTintOverride_ = tint;
  }
  const std::optional<std::array<double, 3>> &terrainTintOverride() const {
    return terrainTintOverride_;
  }
  bool hasExcaliburOverlayVisuals() const {
    return bindings_.excaliburOverlayVisuals[0].has_value() &&
           !bindings_.excaliburOverlayVisuals[0]->cycleStates.empty();
  }
  std::optional<std::pair<assets::ResourceId, std::uint32_t>> boundOrnithopterSpecial() const {
    if (!bindings_.special[0] ||
        bindings_.special[0]->catalogIndex >= bindings_.specialCatalog.size())
      return std::nullopt;
    return std::make_pair(bindings_.specialCatalog[bindings_.special[0]->catalogIndex],
                          bindings_.special[0]->sequenceBase);
  }
  double lastInterpolationAlpha() const { return lastInterpolationAlpha_; }
  std::uint64_t renderedFrameCount() const { return renderedFrameCount_; }
  std::uint64_t postDrawCacheHits() const { return postDrawCacheHits_; }
  std::uint64_t waterDrawCacheHits() const { return waterDrawCacheHits_; }
  std::uint64_t totalSummonBurstVisualsSpawned() const { return totalSummonBurstVisualsSpawned_; }
  std::uint64_t totalCreateSpellVisualsSpawned() const { return totalCreateSpellVisualsSpawned_; }
  std::uint64_t totalExplosionVisualsSpawned() const { return totalExplosionVisualsSpawned_; }
  std::optional<game::Point> lastExplosionFine() const { return lastExplosionFine_; }
  std::uint64_t totalSmokeTrailVisualsSpawned() const { return totalSmokeTrailVisualsSpawned_; }
  std::uint64_t totalBuryBurstVisualsSpawned() const { return totalBuryBurstVisualsSpawned_; }
  std::uint64_t totalGroundOrderBeaconsSpawned() const { return totalGroundOrderBeaconsSpawned_; }
  std::optional<game::Point> lastGroundOrderBeaconCell() const { return lastGroundOrderBeaconCell_; }
  struct DialogueFocusState {
    bool active = false;
    std::uint32_t eventId = 0;
    bool hasSavedCamera = false;
    reconstruction::TerrainCamera savedCamera{};
    game::Point speakerCell{};
    bool illuminate = false;
    bool dontScrollBack = false;
    bool isHermes = false;
    bool hermesWait = false;
    std::string speakerName;
  };

private:
  DialogueFocusState dialogueFocus_{};

public:
  std::uint32_t ambientNonWaterCount() const {
    return frame_.pickSnapshot ? frame_.pickSnapshot->nonWaterCount : 0u;
  }
  void setManualRoofRemoval(bool active);
  bool manualRoofRemoval() const { return manualRoofRemoval_; }
  bool isRoofCutActive() const { return manualRoofRemoval_ || autoRoofCutActive_; }
  void setLockRoofCutLevel(bool locked) { lockRoofCutLevel_ = locked; }
  bool lockRoofCutLevel() const { return lockRoofCutLevel_; }
  void setTerrainDetailLevel(std::uint32_t level) {
    const std::uint32_t clamped = std::clamp(level, 1u, 3u);
    if (manifest_.admission.player != clamped || bindings_.terrainDetailLevel != clamped) {
      manifest_.admission.player = clamped;
      bindings_.terrainDetailLevel = clamped;
      lastSyncedPublishTick_ = UINT32_MAX;
    }
    if (scene_)
      scene_->setTerrainDetailLevel(manifest_.admission.player);
  }
  std::uint32_t terrainDetailLevel() const { return manifest_.admission.player; }
  void applyDialogueFocus(const encounter::MissionDialogueRecord &dlg);
  void showOpeningHermesDialogue();
  void clearDialogueFocus(bool allowRestoreCamera = true);
  const DialogueFocusState &dialogueFocus() const { return dialogueFocus_; }
  bool hasAuthenticHermesSprite() const { return hermesAnimData_.has_value(); }
  bool hasActiveHermesVisual() const {
    return hermesAnimData_.has_value() && hermesVisual_.phase != HermesVisualState::Phase::inactive;
  }
  bool isHermesInFlight() const {
    return hermesAnimData_.has_value() &&
           (hermesVisual_.phase == HermesVisualState::Phase::descending ||
            hermesVisual_.phase == HermesVisualState::Phase::departing);
  }
  bool isHermesPerched() const {
    return hermesVisual_.phase == HermesVisualState::Phase::perched;
  }
  bool isHermesDeparting() const {
    return hermesVisual_.phase == HermesVisualState::Phase::departing;
  }
  bool hasAuthenticLordKingSprite() const { return lordKingVisual_.has_value(); }
  bool hasAuthenticFlysSprite() const { return flysResource_.has_value(); }
  bool hasAuthenticSelcurSprite() const { return selcurResource_.has_value(); }
  std::size_t loadedBodyPartSpeciesCount() const { return bodyPartResources_.size(); }
  std::size_t activeBodyPartGibCount() const { return bodyPartGibs_.size(); }
  bool hasActiveGroundOrderBeacon() const { return groundOrderBeacon_.active; }
  void setHoveredGroundTarget(std::optional<game::Point> cell);
  std::optional<game::Point> hoveredGroundTarget() const { return hoveredGroundTarget_; }
  unsigned hermesAnimTicks() const { return hermesVisual_.animTicks; }
  int hermesFineZ() const { return hermesVisual_.fineZ; }
  int hermesGroundFineZ() const { return hermesVisual_.groundFineZ; }
  game::Point hermesFinePosition() const {
    return {hermesVisual_.fineX, hermesVisual_.fineY, hermesVisual_.fineZ};
  }
  void stepDialogueVisualsOnly();
  std::uint64_t totalPowerSiteAmbientPulses() const { return totalPowerSiteAmbientPulses_; }
  std::optional<game::Point> lastPowerSiteAmbientCell() const { return lastPowerSiteAmbientCell_; }
  std::uint64_t totalPowerSiteChargeActivations() const { return totalPowerSiteChargeActivations_; }
  std::optional<game::Point> lastPowerSiteChargeCell() const { return lastPowerSiteChargeCell_; }
  std::size_t bloodSplatterCount() const { return bloodSplatters_.size(); }
  std::size_t activeTransientEffectVisualCount() const { return transientEffects_.size(); }
  std::size_t emittedTransientEffectVisualCount() const {
    return bindings_.transientEffectVisuals.size();
  }
  std::uint64_t totalFloatingNumberDigitsSpawned() const { return totalFloatingNumberDigitsSpawned_; }
  void spawnFloatingNumber(game::Point cell, int value) {
    spawnFloatingNumberEffect(cell, value, committed());
  }
  std::size_t loadedEffectAniRecipeCount() const { return effectAniRecipes_.size(); }
  bool hasAuthenticObjectSprite(unsigned objectType) const;
  bool hasDepthSortedObjectSprite(unsigned objectType) const;
  bool hasAuthenticSpellEffectSprite(unsigned spellId) const;
  bool hasDepthSortedSpellEffectSprite(unsigned spellId) const;
  bool hasAuthenticBurningFlameSprite() const {
    return bindings_.burningFlameVisuals[0].has_value() &&
           !bindings_.burningFlameVisuals[0]->steps.empty();
  }
  std::string worldObjectDisplayName(unsigned objectType) const;
};
} // namespace mnm::scene
