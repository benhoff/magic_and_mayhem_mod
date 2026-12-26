#pragma once
#include "source_snapshot.hpp"
#include <memory>
#include <set>
namespace mnm::assets {
struct Animation;
} // namespace mnm::assets
namespace mnm::command_session {
struct Continuation;
struct NativeCreatureProfile;
} // namespace mnm::command_session
namespace mnm::scene {
struct NativeSceneSourceBindings {
  struct CreatureProjectileVisual {
    assets::ResourceId resource;
    std::uint32_t sequence = 0;
    std::uint32_t effectType = 5u;
    bool directional16 = false;
    bool pitch5 = false;
    bool lit = true;
    std::shared_ptr<const assets::Animation> animation;
  };
  struct WizardDeathSpriteVisual {
    std::uint32_t slotId = 0;
    std::uint32_t generation = 1;
    std::uint32_t effectType = 22; // 22 = WIZARD_DIE, 71 = FIREWORKS
    game::Point fine{};
    assets::ResourceId resource;
    std::uint32_t sequence = 0;
    std::optional<reconstruction::AnimationControllerState> continuation;
  };
  struct EffectAniVisual {
    assets::ResourceId resource;
    std::uint32_t sequence = 0;
    std::uint32_t printer = 31; // 31=NORMAL, 2=TRANSPARENT, 3=25%, 4=50%, 5=75%
    bool lit = true;
    int liftZ = 16; // Fine Z offset aligning anchor with tile diamond center
    std::vector<reconstruction::AnimationControllerState> cycleStates;
  };
  // Exact Chaos.exe 0x00522880 + 0x00520540 + 0x004fb4ef..0x004fb602:
  // effectani.cfg [ANI_90] (EFFECTS11 seq 2 for 1x1, seq 3 for 2x2, NORMAL printer).
  struct LevitatePlatformVisual {
    struct FrameStep {
      std::uint32_t frame = 0;
      int dx = 0;
      int dy = 0;
      int halfHeight = 16; // spriteFrame.height >> 1 (0x0052059c)
    };
    assets::ResourceId resource;
    std::uint32_t sequence = 0;
    std::uint32_t printer = 31;
    std::vector<FrameStep> windup;
    std::vector<FrameStep> sustain;
    std::vector<FrameStep> winddown;
  };
  // Exact Chaos.exe 0x004fb43d..0x004fb4ef + 0x0052b2e8..0x0052b350:
  // effectani.cfg [ANI_6] (EFFECTS3, TRANSPARENT printer = 2):
  //   index 0 -> seq 2 (normal creatures including wizards),
  //   index 1 -> seq 3 (small creatures: species 1 and 15).
  struct BurningFlameVisual {
    struct FrameStep {
      std::uint32_t frame = 0;
      int dx = 0;
      int dy = 0;
    };
    assets::ResourceId resource;
    std::uint32_t sequence = 0;
    std::uint32_t printer = 2;
    std::vector<FrameStep> steps;
  };
  struct TransientEffectSpriteVisual {
    std::uint32_t slotId = 0;
    std::uint32_t generation = 1;
    std::uint32_t effectType = 0; // 13=EXPLODE, 41=SUMMON_CREATURE, 45=LARGE_EXPLOSION, 17=POP, 62=PORTAL
    game::Point fine{};
    assets::ResourceId resource;
    std::uint32_t sequence = 0;
    std::uint32_t printer = 2;
    bool lit = false;
    std::optional<reconstruction::AnimationControllerState> continuation;
  };
  std::array<std::uint32_t, 2> profileStamp{};
  std::vector<assets::ResourceId> animations;
  std::map<unsigned, CreatureProjectileVisual> creatureProjectileVisuals;
  std::vector<WizardDeathSpriteVisual> wizardDeathVisuals;
  // Authentic effectani.cfg sprites keyed by objects.cfg objectType (0..122).
  std::map<unsigned, EffectAniVisual> worldObjectVisuals;
  // Authentic effectani.cfg sprites keyed by spellId | (phase << 16)
  // (phase 0 = primary/normal, 1 = start/falling/spinup, 2 = end/impact/ground).
  std::map<unsigned, EffectAniVisual> extendedSpellVisuals;
  // Active one-shot and environmental effect sprites (summon bursts, explosions, portals, PoPs).
  std::vector<TransientEffectSpriteVisual> transientEffectVisuals;
  // Optional 2D FOW visibility grid (width * height: 0=unexplored, 1=explored, 2=live).
  std::vector<std::uint8_t> visibilityMask;
  std::vector<std::size_t> navigationSeal;
  bool crocodileViewZero = false;
  bool visualElevationAndShadows = false;
  bool enableStatusPrintFx = false;
  bool suppressHermesCreatureEntity = false;
  render::ColorLutConfig colorLutConfig = render::canonicalInstalledColorLutConfig();
  std::map<SceneIdentity, assets::PrintFxStep> activePrintFxSteps;
  std::map<SceneIdentity, std::array<int, 3>> previousFinePositions;
  double interpolationAlpha = 1.0;
  std::array<unsigned, 28> bodyAssets{}, fallbackBases{};
  std::array<std::optional<assets::ResourceId>, 8> wizardOwnerResources{};
  std::array<unsigned, 28> flyingHeights{};
  std::array<bool, 28> naturalFlyers{};
  std::array<std::optional<LevitatePlatformVisual>, 2> levitatePlatformVisuals{};
  // Exact Chaos.exe Effect::Init(0x0e) (0x004952be..0x0049534a):
  // [ANI_6] (EFFECTS3, TRANSPARENT) seq 0..3 indexed by tile flammability tier.
  std::array<std::optional<EffectAniVisual>, 4> fireFlameVisuals{};
  std::array<std::optional<BurningFlameVisual>, 2> burningFlameVisuals{};
  // Exact Chaos.exe 0x0052008a..0x005200d2 (Creature::EquipWizardMode mode 1 Excalibur):
  // [ANI_36] (EFFECTS2 seq 40..47, NORMAL) indexed by animationFacing (0..7).
  std::array<std::optional<EffectAniVisual>, 8> excaliburOverlayVisuals{};
  // Exact Chaos.exe 0x004f8960:1391-1409 (Sprites/markers.spr frames 26..33):
  // world-space owner faction marker pin drawn at AttachmentPoint::first (priority +11,
  // kind 31, shade +32) on non-local, living, non-selected creatures when cell shade >= minShade.
  std::optional<assets::ResourceId> ownerMarkerResource{};
  std::uint32_t ownerMarkerFrameCount = 0u;
  int ownerMarkerMinShade = -68;
  std::array<std::uint32_t, 8> ownerMarkerColors{{1u, 2u, 3u, 4u, 5u, 6u, 7u, 0u}};
  std::set<unsigned> selectedCreatureSlots;
  // Exact Chaos.exe 0x00492b40 -> ET 0x14 (ANI_64, EFFECTS4 seqs 2..17, TRANSPARENT50):
  // 4 width tiers x 4 quadrant sequences stacked vertically across 9 funnel layers.
  std::array<std::optional<EffectAniVisual>, 16> tornadoFunnelVisuals{};
  std::vector<std::int16_t> terrainHeights;
  std::vector<std::uint16_t> terrainFlammability;
  // Exact Chaos.exe 0x004952ef -> 0x004e1110 fire flame tier (0..3) derived from
  // max Z-slice voxel-mask popcount (>=48 -> 0, >=20 -> 1, >=5 -> 2, <5 -> 3).
  std::vector<std::uint8_t> terrainFireTier;
  std::array<reconstruction::AttachmentPoint, 28> overlayPoints{};
  std::array<std::optional<unsigned>, 28> secondaryAuxiliary{};
  std::array<std::optional<reconstruction::CreatureSpecialView>, 28> special{};
  std::vector<assets::ResourceId> specialCatalog;
  // Branch-specific camera fields require an identified producer. Identity
  // keys bind supplied metadata to the current pool generation.
  std::map<SceneIdentity, SceneEffectView> effectCamera;
  std::map<SceneIdentity, std::optional<SceneActorReference>> linkedEffects;
  reconstruction::TerrainLightRelations relations;
  reconstruction::EffectViewInputs effectViews;
  // Original action-object storage has no retained generation field. Its owner
  // must provide these identities before that storage can become scene
  // entities.
  std::vector<std::uint32_t> objectGenerations;
  std::vector<SceneTypeProfile> objectProfiles;
};
NativeSceneSourceBindings
nativeSceneBindings(const command_session::NativeCreatureProfile &,
                    std::vector<assets::ResourceId>,
                    std::array<std::uint32_t, 2> profileStamp);
SceneSourceSnapshot nativeSceneSnapshot(const command_session::Continuation &,
                                        const NativeSceneSourceBindings &,
                                        std::uint64_t epoch,
                                        std::uint64_t revision,
                                        unsigned sourceView = 0,
                                        const std::shared_ptr<const assets::MapAsset> *sharedTerrain = nullptr);
} // namespace mnm::scene
