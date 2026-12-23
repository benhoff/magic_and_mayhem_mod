#include "spell_catalog_internal.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/combat/melee.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace mnm::encounter::spell_detail {

std::optional<m::Cell> findLegalStandNear(cs::NativeCreatureGeometry &geometry,
                                          const m::AutonomousCreature &probe,
                                          m::Cell center, m::Extent dims,
                                          int maxRadius,
                                          bool wrapEdges) {
  const int maxX = std::max(1, dims.x - int(probe.width));
  const int maxY = std::max(1, dims.y - int(probe.width));
  for (int radius = 0; radius <= maxRadius; ++radius) {
    for (int dy = -radius; dy <= radius; ++dy) {
      for (int dx = -radius; dx <= radius; ++dx) {
        if (std::max(std::abs(dx), std::abs(dy)) != radius)
          continue;
        int nx = center.x + dx;
        int ny = center.y + dy;
        if (wrapEdges) {
          nx = wrapCoord(nx, dims.x);
          ny = wrapCoord(ny, dims.y);
        } else if (nx < 1 || nx > maxX || ny < 1 || ny > maxY) {
          continue;
        }
        for (int dz : {0, 1, -1, 2, -2}) {
          const int nz = center.z + dz;
          if (nz < 1 || nz >= dims.z - 1)
            continue;
          const m::Cell q{nx, ny, nz};
          if (geometry.legal(probe, q) && geometry.ground(probe, q))
            return q;
        }
      }
    }
  }
  return std::nullopt;
}


void applyAreaDamageWithCallback(
    cs::Continuation &c,
    const std::function<void(m::AutonomousCreature &, int, int, unsigned)> &applyDmg,
    cs::NativeWizardState &s, unsigned source, unsigned owner,
    m::Cell center, unsigned radius, int damage,
    bool affectAllies, bool affectWizards, bool applyBurn,
    bool applyPoison, bool applyFear,
    const Profile *profile) {
  std::optional<game::Pe32BlastWaveGrid> blastWave;
  if (profile != nullptr && damage > 0) {
    blastWave = propagateNativeBlastWave(c, *profile, center, damage, 0, false);
  }
  const auto dims = c.world.dimensions;
  for (auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    if (!affectWizards && m::isWizardKind(a.ai.kind))
      continue;
    if (!affectAllies && isAllied(c, int(owner), a.ai.owner))
      continue;
    if (!withinRadius(a.ai.position, center, radius, c.world.dimensions))
      continue;
    const unsigned slot = a.ai.slot;
    if (isTargetMagicImmune(c, slot))
      continue;
    int effDamage = damage;
    if (blastWave.has_value()) {
      const int dx = game::pe32TorusSignedDelta(a.ai.position.x, center.x, dims.x);
      const int dy = game::pe32TorusSignedDelta(a.ai.position.y, center.y, dims.y);
      const int dz = a.ai.position.z - center.z;
      if (std::abs(dx) <= 9 && std::abs(dy) <= 9 && std::abs(dz) <= 9) {
        effDamage = blastWave->atOffset(dx, dy, dz);
        if (effDamage <= 0)
          continue; // Shielded by solid 3D terrain wall (0x0049F6E0 / 0x0049F7E0).
      }
    }
    if (effDamage > 0) {
      if (!(applyBurn && a.protection8c9 > 0)) {
        applyDmg(a, effDamage, int(owner), source);
        increment(s.impacts);
        notifySpellAttackRetaliation(c, a, source);
      }
    }
    if (!living(a))
      continue;
    auto &maint = c.maintenance.at(slot);
    if (applyBurn && a.protection8c9 == 0) {
      // Exact PE32 finite on-fire timer (+0x744/+0x748/+0x74c); never status78c (Lucifer's Farewell).
      maint.status744 = std::max(maint.status744, 30u);
      maint.status748 = 0u;
      maint.status74c = owner;
    }
    if (applyPoison) {
      maint.status8d5 = std::min(100u, maint.status8d5 + 6u);
      maint.status8d9 = c.native.tick + 4u;
      maint.status8dd = owner;
    }
    if (applyFear && !m::isWizardKind(a.ai.kind)) {
      maint.status780 = std::max(maint.status780, 60u);
    }
  }
  // Exact Chaos.exe 0x004A02E0 -> 0x004EB040 / 0x004EB490 / 0x004EB710
  // destructible terrain blast morphing for explosive fire/blast spells
  // (Super Fireball 62/89, Meteor Shower 34, Creature Explode 90, Lucifer's Farewell 79).
  if (profile != nullptr && damage > 0 && applyBurn) {
    const int terrainFalloff = std::max(1, damage / int(std::max(1u, radius)));
    (void)applyNativeBlastTerrainDamage(c, *profile, center, damage,
                                        terrainFalloff, false);
  }
}

void applyAreaDamage(cs::Continuation &c, const cs::NativeConsequences &fx,
                     cs::NativeWizardState &s, unsigned source, unsigned owner,
                     m::Cell center, unsigned radius, int damage,
                     bool affectAllies, bool affectWizards, bool applyBurn,
                     bool applyPoison, bool applyFear,
                     const Profile *profile) {
  applyAreaDamageWithCallback(c, fx.damage, s, source, owner, center, radius,
                              damage, affectAllies, affectWizards, applyBurn,
                              applyPoison, applyFear, profile);
}

void pushFleeMove(cs::Continuation &c, const Profile &profile,
                  m::OwnedCreatureCommands &commands, m::AutonomousCreature &a,
                  m::Cell awayFrom) {
  if (!living(a) || a.ai.motion || a.block7c || a.block723 || a.block71c)
    return;
  cs::NativeCreatureGeometry geometry(c, profile.native);
  const auto dims = c.world.dimensions;
  const int dx = game::pe32TorusSignedDelta(a.ai.position.x, awayFrom.x, dims.x);
  const int dy = game::pe32TorusSignedDelta(a.ai.position.y, awayFrom.y, dims.y);
  const int stepX = dx == 0 ? 1 : (dx > 0 ? 1 : -1);
  const int stepY = dy == 0 ? 0 : (dy > 0 ? 1 : -1);
  const m::Cell goal = profile.navigationSeal.empty()
                           ? m::Cell{wrapCoord(a.ai.position.x + stepX * 4, dims.x),
                                     wrapCoord(a.ai.position.y + stepY * 4, dims.y),
                                     a.ai.position.z}
                           : m::Cell{std::clamp(a.ai.position.x + stepX * 4, 1,
                                                std::max(1, dims.x - 2)),
                                     std::clamp(a.ai.position.y + stepY * 4, 1,
                                                std::max(1, dims.y - 2)),
                                     a.ai.position.z};
  if (auto stand = findLegalStandNear(geometry, a, goal, dims, 4,
                                      profile.navigationSeal.empty()))
    commands.move(a, *stand);
}


} // namespace mnm::encounter::spell_detail

namespace mnm::encounter {
using namespace spell_detail;
namespace {

int parseInt(const std::string &text, int fallback = 0) {
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return fallback;
  const auto last = text.find_last_not_of(" \t\r\n");
  const auto trimmed = text.substr(first, last - first + 1);
  int value = fallback;
  const auto res = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), value);
  return (res.ec == std::errc{} && res.ptr == trimmed.data() + trimmed.size())
             ? value
             : fallback;
}

int cfgInt(const assets::Config &cfg, const std::string &section,
           const char *key, int fallback = 0) {
  const auto *v = cfg.find(section, key);
  return v ? parseInt(*v, fallback) : fallback;
}

double cfgDouble(const assets::Config &cfg, const std::string &section,
                 const char *key, double fallback = 1.0) {
  const auto *v = cfg.find(section, key);
  if (!v)
    return fallback;
  const auto first = v->find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return fallback;
  const auto last = v->find_last_not_of(" \t\r\n");
  const std::string trimmed = v->substr(first, last - first + 1);
  char *endPtr = nullptr;
  const double parsed = std::strtod(trimmed.c_str(), &endPtr);
  if (endPtr == trimmed.c_str() || !std::isfinite(parsed))
    return fallback;
  return parsed;
}

bool cfgBool(const assets::Config &cfg, const std::string &section,
             const char *key, bool fallback = false) {
  const auto *v = cfg.find(section, key);
  if (!v)
    return fallback;
  std::string s = *v;
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char ch) { return char(std::toupper(ch)); });
  return s.find("TRUE") != std::string::npos;
}

unsigned parseLofType(const assets::Config &cfg, const std::string &section) {
  const auto *v = cfg.find(section, "LOFType");
  if (!v)
    return 0u;
  if (v->find("LOF_THROWCAST") != std::string::npos)
    return 6u;
  if (v->find("LOF_STRAIGHTCAST") != std::string::npos)
    return 7u;
  if (v->find("LOF_PARTICLE") != std::string::npos)
    return 30u;
  return 0u;
}


std::array<Pe32SpellDescriptor, 104> buildPe32SpellTable() {
  std::array<Pe32SpellDescriptor, 104> tbl{};
  for (unsigned i = 0; i < 104u; ++i) {
    auto &d = tbl[i];
    d.spellId = i;
    d.pe32EffectHandlerVa = (i < 103u) ? 0x0048ea10u : 0x00000000u;
    d.kind = Pe32SpellHandlerKind::unusedNoop;
    d.category = cs::classifyWizardSpell(i);
  }

  auto reg = [&](unsigned id, std::uint32_t va, Pe32SpellHandlerKind kind) -> Pe32SpellDescriptor & {
    auto &d = tbl[id];
    d.pe32EffectHandlerVa = va;
    d.kind = kind;
    return d;
  };

  // Creature summons (0..26 share 0x0048b4ee; 1..23 are playable summons, 0/24..26 unused).
  for (unsigned i = 0; i <= 26u; ++i) {
    reg(i, 0x0048b4eeu, Pe32SpellHandlerKind::summon);
  }

  // Direct fire / projectile / splash spells
  {
    auto &d = reg(71u, 0x0048b191u, Pe32SpellHandlerKind::fireball);
    d.isFireDamage = true;
    d.defaultDamage = 20;
    d.defaultDuration = 60u;
  }
  {
    auto &d = reg(99u, 0x0048b1f0u, Pe32SpellHandlerKind::fireAttack);
    d.isFireDamage = true;
    d.ignitesTarget = true;
    d.defaultDamage = 20;
    d.defaultDuration = 60u;
  }
  for (unsigned id : {62u, 89u}) {
    auto &d = reg(id, 0x0048b306u, Pe32SpellHandlerKind::superFireball);
    d.isFireDamage = true;
    d.ignitesTarget = true;
    d.isSplashProjectile = true;
    d.defaultDamage = (id == 62u) ? 100 : 75;
    d.defaultDuration = (id == 62u) ? 10u : 25u;
  }
  for (unsigned id : {93u, 94u, 95u, 96u}) {
    auto &d = reg(id, 0x0048b38du, Pe32SpellHandlerKind::creatureMissile);
    d.defaultDuration = 60u;
  }
  {
    auto &d = reg(98u, 0x0048b449u, Pe32SpellHandlerKind::magicArrow);
    d.defaultDamage = 10;
    d.defaultDuration = 60u;
  }
  {
    auto &d = reg(73u, 0x0048ea10u, Pe32SpellHandlerKind::magicSphere);
    d.defaultDamage = 20;
    d.defaultDuration = 100u;
  }
  {
    auto &d = reg(102u, 0x0048b3eeu, Pe32SpellHandlerKind::unusedSpell102);
    d.defaultDamage = 20;
  }

  // Healing, cleansing, necromancy, illusion, relocation, sacrifice
  {
    auto &d = reg(41u, 0x0048b532u, Pe32SpellHandlerKind::cure);
    d.defaultStrength = 100;
  }
  {
    auto &d = reg(42u, 0x0048c3f3u, Pe32SpellHandlerKind::bloodLust);
    d.defaultDuration = 600u;
    d.defaultStrength = 10;
  }
  {
    auto &d = reg(43u, 0x0048b8c6u, Pe32SpellHandlerKind::disenchant);
    d.defaultDamage = 250;
    d.defaultStrength = int(game::kPe32DefaultDisenchantStrength);
    d.defaultDuration = 25u;
    d.minDuration = 2u;
    d.maxDuration = 60u;
    d.pulseInterval = 1u;
    d.warmupTicks = 15u; // Exact Chaos.exe post-THROWCAST Disenchant animation before 0x0048ba74
  }
  {
    auto &d = reg(38u, 0x0048d198u, Pe32SpellHandlerKind::bury);
    d.defaultDamage = 35;
    d.defaultDuration = 3u;
    d.minDuration = 2u;
    d.maxDuration = 60u;
    d.pulseInterval = 1u;
  }
  {
    auto &d = reg(52u, 0x0048c67fu, Pe32SpellHandlerKind::raiseDead);
    d.defaultStrength = 15;
    d.defaultData1 = 75;
  }
  {
    auto &d = reg(86u, 0x0048cba9u, Pe32SpellHandlerKind::illusion);
    d.tracksTargetActor = true;
    d.defaultStrength = 70;
    d.defaultDuration = 300u;
  }
  {
    reg(55u, 0x0048ea10u, Pe32SpellHandlerKind::teleport);
  }
  {
    auto &d = reg(60u, 0x0048c4b1u, Pe32SpellHandlerKind::unsummon);
    d.tracksTargetActor = true;
    d.warmupTicks = 23u; // LOF_PARTICLE travel/effect animation before 0x0051e820
  }
  {
    auto &d = reg(79u, 0x0048e2f3u, Pe32SpellHandlerKind::lucifersFarewell);
    d.defaultDamage = 50;
    d.defaultDuration = 1u;
    d.defaultStrength = 8;
    d.defaultData1 = 2;
  }
  {
    auto &d = reg(90u, 0x0048ea10u, Pe32SpellHandlerKind::creatureExplode);
    d.defaultDamage = 60;
    d.defaultRadius = 3u;
  }

  // Targeted ally buffs & wizard equipment
  {
    auto &d = reg(74u, 0x0048d767u, Pe32SpellHandlerKind::ironSkin);
    d.defaultDuration = game::kPe32DefaultIronSkinDuration;
    d.defaultStrength = 66;
    d.warmupTicks = 18u; // Exact Chaos.exe Iron Skin animation before 0x005180c0 (t+17 -> tick 23)
  }
  {
    auto &d = reg(82u, 0x0048c5eau, Pe32SpellHandlerKind::haste);
    d.defaultDuration = game::kPe32DefaultHasteDuration;
  }
  {
    auto &d = reg(83u, 0x0048e25fu, Pe32SpellHandlerKind::excalibur);
    d.tracksTargetActor = true;
    d.defaultDamage = 15;
    d.defaultDuration = 200u;
  }
  {
    auto &d = reg(78u, 0x0048e3e9u, Pe32SpellHandlerKind::scythianBow);
    d.tracksTargetActor = true;
    d.defaultDamage = 9;
    d.defaultDuration = 200u;
  }
  {
    auto &d = reg(84u, 0x0048e37du, Pe32SpellHandlerKind::ornithopter);
    d.tracksTargetActor = true;
    d.defaultDuration = 900u;
    d.defaultData1 = 400;
  }
  {
    auto &d = reg(85u, 0x0048b697u, Pe32SpellHandlerKind::invisibility);
    d.tracksTargetActor = true;
    d.defaultDuration = game::kPe32DefaultInvisibilityDuration;
    d.warmupTicks = 23u; // Exact Chaos.exe LOF_PARTICLE Invisibility animation before 0x00518080 (t+23)
  }

  // Targeted enemy debuffs & control
  {
    auto &d = reg(44u, 0x0048b722u, Pe32SpellHandlerKind::earthbind);
    d.tracksTargetActor = true;
    d.immuneBlockedDebuff = true;
    d.defaultDamage = 50;
    d.defaultDuration = 12000u;
    d.defaultStrength = 60;
    d.warmupTicks = 4u; // EffectType 0x4a morph animation before 0x00520fe0
  }
  {
    auto &d = reg(46u, 0x0048c49au, Pe32SpellHandlerKind::gorgonStare);
    d.tracksTargetActor = true;
    d.immuneBlockedDebuff = true;
    d.defaultDamage = 80;
    d.defaultDuration = 5000u;
    d.defaultStrength = 50;
    d.defaultData1 = 30;
    d.warmupTicks = 17u; // EffectType 0x43 animation before event-2 Creature::Stun (0x0050d060)
  }
  {
    auto &d = reg(80u, 0x0048bcd6u, Pe32SpellHandlerKind::levitate);
    d.immuneBlockedDebuff = true;
    d.defaultDuration = 700u;
    d.defaultStrength = 60;
    d.defaultData1 = 3;
  }
  {
    auto &d = reg(50u, 0x0048d033u, Pe32SpellHandlerKind::lure);
    d.tracksTargetActor = true;
    d.immuneBlockedDebuff = true;
    d.defaultDuration = 200u;
    d.defaultStrength = 8;
  }
  {
    auto &d = reg(54u, 0x0048be83u, Pe32SpellHandlerKind::subversion);
    d.tracksTargetActor = true;
    d.immuneBlockedDebuff = true;
    d.defaultStrength = 8;
    d.defaultData1 = 10;
    d.warmupTicks = 15u; // EffectType 0x50 animation before 0x0048bfa1 resist roll
  }
  {
    auto &d = reg(97u, 0x0048e5cau, Pe32SpellHandlerKind::hypnoticGaze);
    d.immuneBlockedDebuff = true;
    d.defaultDuration = 30u;
    d.defaultStrength = 20;
  }
  {
    auto &d = reg(101u, 0x0048e5cau, Pe32SpellHandlerKind::hypnoticGaze);
    d.immuneBlockedDebuff = true;
    d.defaultDamage = 20;
    d.defaultDuration = 2400u;
    d.defaultData1 = 60;
  }

  // Lightning & bombardment spells
  {
    auto &d = reg(72u, 0x0048dc89u, Pe32SpellHandlerKind::lightning);
    d.defaultDamage = 90;
    d.defaultDuration = 1u;
    d.defaultStrength = 3;
    d.pulseInterval = 6u;
  }
  {
    auto &d = reg(87u, 0x0048dd6fu, Pe32SpellHandlerKind::chainLightning);
    d.defaultDamage = 70;
    d.defaultDuration = 4u;
    d.defaultStrength = 10;
    d.pulseInterval = 1u;
  }
  {
    auto &d = reg(100u, 0x0048ea10u, Pe32SpellHandlerKind::boltLightning);
    d.defaultDamage = 20;
    d.defaultDuration = 4u;
    d.pulseInterval = 1u;
  }
  {
    auto &d = reg(34u, 0x0048e014u, Pe32SpellHandlerKind::meteorShower);
    d.isFireDamage = true;
    d.defaultDamage = 80;
    d.defaultDuration = 250u;
    d.minDuration = 10u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u;
    d.defaultStrength = 15;
  }
  {
    auto &d = reg(88u, 0x0048dde1u, Pe32SpellHandlerKind::stormLightning);
    d.defaultDamage = 90;
    d.defaultDuration = game::kPe32DefaultStormLightningDuration;
    d.minDuration = 10u;
    d.maxDuration = 600u;
    d.pulseInterval = 1u;
    d.defaultStrength = int(game::kPe32DefaultStormLightningStrength);
  }

  // Area hazards (persistentZone)
  {
    auto &d = reg(33u, 0x0048d92fu, Pe32SpellHandlerKind::gooeyBlob);
    d.isStickyHazard = true;
    d.spreadsTrail = true;
    d.damagesOnFirstPulse = false;
    d.defaultDamage = 4;
    d.defaultDuration = 440u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 18u; // Exact Chaos.exe 0x0048d941 SPELL[33].Data1 = 18 ticks
    d.warmupTicks = 14u;   // Exact 14-tick GOOEY_BLOBSTART warmup -> GOOEY_BLOBNORM at t+14
    d.defaultStrength = 60;
    d.defaultData1 = 18;
  }
  {
    auto &d = reg(35u, 0x0048e49bu, Pe32SpellHandlerKind::tangleVine);
    d.isStickyHazard = true;
    d.spreadsTrail = false;
    d.damagesOnFirstPulse = false;
    d.defaultDamage = 5;
    d.defaultDuration = 1200u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u;
    d.defaultStrength = 5;
    d.defaultData1 = 5;
  }
  {
    auto &d = reg(58u, 0x0048db4cu, Pe32SpellHandlerKind::fireTile);
    d.isFireDamage = true;
    d.ignitesTarget = true;
    d.defaultDamage = 10;
    d.defaultDuration = 120u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u;
    d.defaultStrength = 25;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(65u, 0x0048d85bu, Pe32SpellHandlerKind::pestilence);
    d.defaultDamage = 10;
    d.defaultDuration = 6u;
    d.durationScale = 25u;
    d.minDuration = 40u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u; // Exact 13-tick cadence (t=19, 32, 45) via 0x004908a0
    d.warmupTicks = 11u;   // Exact 11-tick EffectType 0x20 totem rise (t=9 -> t=19)
    d.defaultStrength = 15;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(68u, 0x0048e986u, Pe32SpellHandlerKind::sloth);
    d.tracksTargetActor = true;
    d.immuneBlockedDebuff = true;
    d.defaultDuration = 500u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u;
    d.defaultStrength = 300;
  }
  {
    auto &d = reg(75u, 0x0048e8f3u, Pe32SpellHandlerKind::tornado);
    d.defaultDuration = 200u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 6u;
    d.defaultStrength = 5;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(76u, 0x0048e5ffu, Pe32SpellHandlerKind::terror);
    d.defaultDuration = 12u;
    d.minDuration = 2u;
    d.maxDuration = 40u;
    d.pulseInterval = 1u;
    d.defaultStrength = 25;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(77u, 0x0048d679u, Pe32SpellHandlerKind::magicMist);
    d.defaultDamage = 40;
    d.defaultDuration = 600u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u;
    d.defaultStrength = 3;
    d.defaultData1 = 100;
  }
  {
    auto &d = reg(81u, 0x0048d49eu, Pe32SpellHandlerKind::judgement);
    d.defaultDamage = 75;
    d.defaultDuration = 10u;
    d.minDuration = 6u;
    d.maxDuration = 40u;
    d.pulseInterval = game::kPe32JudgementZapCooldownTicks; // Exact 0x00493b6b (3 ticks)
  }

  // Totems (shared PE32 handler 0x0048d85b)
  {
    auto &d = reg(69u, 0x0048d85bu, Pe32SpellHandlerKind::totemOfLife);
    d.defaultDamage = 12;
    d.defaultDuration = 7u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 15u;
    d.defaultStrength = 50;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(70u, 0x0048d85bu, Pe32SpellHandlerKind::guardian);
    d.defaultDamage = 24;
    d.defaultDuration = 7u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 15u;
    d.defaultStrength = 100;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(91u, 0x0048d85bu, Pe32SpellHandlerKind::totemOfFear);
    d.defaultDuration = 6u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 15u;
    d.defaultStrength = 11;
    d.defaultData1 = 5;
  }
  {
    auto &d = reg(92u, 0x0048d85bu, Pe32SpellHandlerKind::lorelei);
    d.defaultDuration = 6u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 15u;
    d.defaultStrength = 11;
    d.defaultData1 = 5;
  }

  return tbl;
}

} // namespace

const std::array<Pe32SpellDescriptor, 104> &pe32SpellDescriptorTable() {
  static const auto kTable = buildPe32SpellTable();
  return kTable;
}

const Pe32SpellDescriptor &pe32SpellDescriptor(unsigned spellId) {
  static const Pe32SpellDescriptor kInvalid{};
  const auto &tbl = pe32SpellDescriptorTable();
  return spellId < tbl.size() ? tbl[spellId] : kInvalid;
}

void loadProfileSpellCfg(const assets::Config &spellsCfg, Profile &profile) {
  for (unsigned i = 0; i < 104u; ++i) {
    const std::string sec = "SPELL_" + std::to_string(i);
    auto &entry = profile.spellCfg[i];
    entry.loaded = true;
    entry.data1 = cfgInt(spellsCfg, sec, "Data1", pe32SpellDescriptor(i).defaultData1);
    entry.lofType = parseLofType(spellsCfg, sec);
    entry.aiAdjustment = cfgDouble(spellsCfg, sec, "AI_Adjustment", 1.0);
  }
}

void loadSpellCatalogMetadata(const assets::Config &spellsCfg,
                              const assets::Config &chaosCfg,
                              const assets::Config &mitemsCfg,
                              cs::NativeWizardState &state) {
  // Parse chaos.cfg EffectRadius = count, SMALL, MEDIUM, LARGE
  std::array<unsigned, 3> radii{{3u, 5u, 7u}};
  if (const auto *radStr = chaosCfg.find("GLOBAL_OPTIONS", "EffectRadius")) {
    std::istringstream in(*radStr);
    std::string tok;
    std::vector<int> vals;
    while (std::getline(in, tok, ','))
      vals.push_back(parseInt(tok, 3));
    if (vals.size() >= 4) {
      radii[0] = unsigned(std::clamp(vals[1], 1, 16));
      radii[1] = unsigned(std::clamp(vals[2], 1, 16));
      radii[2] = unsigned(std::clamp(vals[3], 1, 16));
    }
  }

  state.spellMeta.assign(104, {});
  for (unsigned i = 0; i < 104; ++i) {
    const std::string sec = "SPELL_" + std::to_string(i);
    auto &meta = state.spellMeta[i];
    meta.damage = std::max(0, cfgInt(spellsCfg, sec, "Damage", 0));
    meta.strength = std::max(0, cfgInt(spellsCfg, sec, "SpellStrength", 0));
    meta.allowedTargets = unsigned(std::max(0, cfgInt(spellsCfg, sec, "AllowedTargets", 0)));
    // Exact Chaos.exe SpellDef::Load clamp (0x57adbd..0x57adfc): BalanceAmount in [0, 100].
    meta.balanceAmount = unsigned(std::clamp(cfgInt(spellsCfg, sec, "BalanceAmount", 0), 0, 100));
    meta.checkMR = cfgBool(spellsCfg, sec, "DoMRCheck", false);
    meta.checkIT = cfgBool(spellsCfg, sec, "DoITCheck", false);
    meta.checkBR = cfgBool(spellsCfg, sec, "DoBRCheck", false);
    if (const auto *rad = spellsCfg.find(sec, "Radius")) {
      if (rad->find("LARGE") != std::string::npos)
        meta.radius = radii[2];
      else if (rad->find("MEDIUM") != std::string::npos)
        meta.radius = radii[1];
      else
        meta.radius = radii[0];
    }
    if (const auto *align = spellsCfg.find(sec, "Alignment")) {
      if (align->find("LAW") != std::string::npos)
        meta.alignment = 0;
      else if (align->find("CHAOS") != std::string::npos)
        meta.alignment = 2;
      else
        meta.alignment = 1;
    }
    if (i < state.admission.spells.size()) {
      state.admission.spells[i].resourceMode = meta.alignment;
      state.admission.spells[i].resourceDelta = meta.balanceAmount;
    }
  }

  // Parse mitems.cfg (Items 0..20)
  state.ingredientRecipes.assign(21, {});
  for (unsigned i = 0; i < 21; ++i) {
    const std::string sec = "Item_" + std::to_string(i);
    auto &r = state.ingredientRecipes[i];
    r.spell[0] = unsigned(std::clamp(cfgInt(mitemsCfg, sec, "LawSpell", 0), 0, 103));
    r.spell[1] = unsigned(std::clamp(cfgInt(mitemsCfg, sec, "NeutralSpell", 0), 0, 103));
    r.spell[2] = unsigned(std::clamp(cfgInt(mitemsCfg, sec, "ChaosSpell", 0), 0, 103));
    r.weight = unsigned(std::max(0, cfgInt(mitemsCfg, sec, "SelectionWeight", 50)));
  }

  // Parse chaos.cfg [MANA_SYSTEM] (0x004e59c0..0x004e5fe5, clamped [1, 100]) & [GLOBAL_OPTIONS] AlignDrift.
  state.economy.originalRules = true;
  state.economy.manaGenerationPercent =
      unsigned(std::clamp(cfgInt(chaosCfg, "MANA_SYSTEM", "ManaGeneration", 20), 1, 100));
  state.economy.manaRecoveryDelay =
      unsigned(std::clamp(cfgInt(chaosCfg, "MANA_SYSTEM", "ManaRecoveryDelay", 30), 1, 100));
  state.economy.manaRecovery =
      unsigned(std::clamp(cfgInt(chaosCfg, "MANA_SYSTEM", "ManaRecovery", 1), 1, 100));
  state.economy.healthReductionPercent = 0u;
  state.economy.alignDrift =
      unsigned(std::clamp(cfgInt(chaosCfg, "GLOBAL_OPTIONS", "AlignDrift", 128), 0, 10000));
}

game::Pe32BlastWaveGrid propagateNativeBlastWave(const cs::Continuation &c,
                                                 const Profile &profile,
                                                 cs::model::Cell center,
                                                 int initialPower,
                                                 int falloffPerTile,
                                                 bool ignoreResistance) {
  const auto dims = c.world.dimensions;
  const std::size_t tCount = profile.native.terrain.size();
  std::vector<game::Pe32BlastTerrainAtten> attenTable(tCount);
  std::vector<game::Pe32BlastTerrainRecord> recTable(tCount);
  for (std::size_t i = 0u; i < tCount; ++i) {
    attenTable[i] =
        game::pe32ComputeBlastTerrainAtten(profile.native.terrain[i].unknown_00.data());
    recTable[i] = game::pe32DecodeBlastTerrainRecord(&profile.native.terrain[i]);
  }
  const auto query = [&](std::int32_t wx, std::int32_t wy,
                         std::int32_t wz) -> game::Pe32BlastCellInfo {
    game::Pe32BlastCellInfo info;
    if (wx < 0 || wx >= dims.x || wy < 0 || wy >= dims.y || wz < 0 || wz >= dims.z)
      return info;
    const std::size_t idx =
        (std::size_t(wz) * std::size_t(dims.y) + std::size_t(wy)) * std::size_t(dims.x) +
        std::size_t(wx);
    if (idx >= c.native.cells.size())
      return info;
    const auto &cell = c.native.cells[idx];
    info.blockedFlag0x40 = (cell.flags & 0x4000u) != 0u;
    if (cell.kind < tCount) {
      info.atten = attenTable[cell.kind];
      info.blastResistance = recTable[cell.kind].blastResistance;
      info.destroyedTileId = recTable[cell.kind].destroyedMorphKind;
    }
    return info;
  };
  return game::pe32PropagateBlastWave(
      {center.x, center.y, center.z}, initialPower, falloffPerTile, ignoreResistance,
      dims.x, dims.y, dims.z, query);
}

std::size_t applyNativeBlastTerrainDamage(cs::Continuation &c,
                                          const Profile &profile,
                                          cs::model::Cell center,
                                          int initialPower,
                                          int falloffPerTile,
                                          bool ignoreResistance) {
  const auto dims = c.world.dimensions;
  if (initialPower <= 0 || dims.x <= 0 || dims.y <= 0 || dims.z <= 0 ||
      c.native.cells.empty() || profile.native.terrain.empty()) {
    return 0u;
  }
  const auto wave = propagateNativeBlastWave(
      c, profile, center, initialPower, falloffPerTile, ignoreResistance);

  const std::size_t tCount = profile.native.terrain.size();
  std::vector<game::Pe32BlastTerrainRecord> terrainRecs(tCount);
  for (std::size_t i = 0u; i < tCount; ++i) {
    terrainRecs[i] = game::pe32DecodeBlastTerrainRecord(&profile.native.terrain[i]);
  }

  cs::NativeCreatureGeometry geometry(c, profile.native);
  const bool repairRegions =
      c.native.present && c.native.regionalMaintenance.has_value() &&
      c.native.route.useRegions && !c.native.regions.empty();

  auto cellIdx = [&](std::int32_t wx, std::int32_t wy, std::int32_t wz) -> std::size_t {
    return (std::size_t(wz) * std::size_t(dims.y) + std::size_t(wy)) *
               std::size_t(dims.x) +
           std::size_t(wx);
  };

  auto getCell = [&](std::int32_t wx, std::int32_t wy,
                     std::int32_t wz) -> game::Pe32BlastMorphCellState {
    game::Pe32BlastMorphCellState st;
    if (wx < 0 || wx >= dims.x || wy < 0 || wy >= dims.y || wz < 0 || wz >= dims.z)
      return st;
    const std::size_t idx = cellIdx(wx, wy, wz);
    if (idx >= c.native.cells.size())
      return st;
    const auto &cell = c.native.cells[idx];
    // Preserve bottom bedrock floor layer z == 0 from turning into bottomless air void.
    if (wz == 0 && cell.kind != 0u && cell.kind < tCount &&
        terrainRecs[cell.kind].destroyedMorphKind == 0u) {
      return st;
    }
    st.kind = cell.kind;
    st.occupant = cell.occupant;
    st.links = cell.links;
    st.flags = cell.flags;
    return st;
  };

  auto setCell = [&](std::int32_t wx, std::int32_t wy, std::int32_t wz,
                     const game::Pe32BlastMorphCellState &updated) {
    const std::size_t idx = cellIdx(wx, wy, wz);
    if (idx >= c.native.cells.size())
      return;
    const m::Cell q{wx, wy, wz};
    std::optional<m::NavigationChangeSignature> beforeSig;
    if (repairRegions) {
      auto services = cs::nativeRegionalGraphServices(c, profile.native, geometry);
      beforeSig = m::navigationChangeSignature(q, services);
    }
    auto &cell = c.native.cells[idx];
    cell.kind = updated.kind;
    cell.flags = updated.flags;
    if (cell.kind != 0u) {
      cell.links &= std::uint16_t(~0x80u);
    } else if (cell.occupant == 0xffffu && !(cell.flags & 0x2000u) &&
               (c.actions.objects.heads.empty() ||
                c.actions.objects.heads.at(idx) == 0xffffu)) {
      cell.links |= 0x80u;
    }
    ++c.native.cellEpoch;
    geometry.syncEditedCell(idx);
    if (repairRegions && beforeSig) {
      auto services = cs::nativeRegionalGraphServices(c, profile.native, geometry);
      const auto afterSig = m::navigationChangeSignature(q, services);
      m::enqueueNavigationRepair(c.native.regions, q,
                                 m::navigationChangeMode(*beforeSig, afterSig),
                                 dims, c.native.regionalMaintenance->state);
    }
  };

  const auto edits = game::pe32ApplyBlastWaveToTerrain(
      wave, dims.x, dims.y, dims.z, terrainRecs, getCell, setCell);
  return edits.size();
}

game::Pe32AiLoadoutCatalog buildPe32AiLoadoutCatalog(
    const Profile &profile, const cs::NativeWizardState &state) {
  game::Pe32AiLoadoutCatalog cat;
  const std::size_t spellCount = std::min<std::size_t>(cat.spells.size(), 104u);
  for (std::size_t i = 0u; i < spellCount; ++i) {
    auto &s = cat.spells[i];
    if (i < state.admission.spells.size())
      s.manaCost = state.admission.spells[i].cost;
    if (i < state.spellMeta.size())
      s.damage = static_cast<std::uint32_t>(std::max(0, state.spellMeta[i].damage));
    if (profile.native.hasSpellAiWeights) {
      // Exact kPe32SpellAiWeightKeys indices: [3]=AI_OffensivePowerUp (+0x295),
      // [4]=AI_DefensivePowerUp (+0x299).
      s.aiOffensivePowerUp = profile.native.spellAiWeights[i][3] != 0;
      s.aiDefensivePowerUp = profile.native.spellAiWeights[i][4] != 0;
    }
  }
  if (profile.spellCfg[46].loaded && profile.spellCfg[46].data1 > 0)
    cat.gorgonShatterDamageThreshold = static_cast<std::uint32_t>(profile.spellCfg[46].data1);

  for (std::size_t sp = 0u; sp < cat.creatures.size(); ++sp) {
    auto &c = cat.creatures[sp];
    const auto &nt = profile.native.types[sp];
    c.canFly = nt.canFly;
    c.hasRanged = nt.rangedSpell != 0u;
    if (const auto it = profile.dynamicSpecies.find(static_cast<unsigned>(sp));
        it != profile.dynamicSpecies.end()) {
      c.canFly = c.canFly || it->second.canFly;
      c.hasRanged = c.hasRanged || it->second.fireRange > 0 || it->second.rangedSpell != 0u;
      c.roleFlags = it->second.aiRoleFlags;
    }
  }

  for (std::size_t item = 0u; item < cat.recipes.size() && item < state.ingredientRecipes.size();
       ++item) {
    for (std::size_t align = 0u; align < 3u; ++align) {
      const unsigned sp = state.ingredientRecipes[item].spell[align];
      cat.recipes[item][align] = static_cast<std::uint8_t>(std::min(sp, 255u));
    }
  }
  return cat;
}

void initializeWizardSpellbook(
    cs::NativeWizardController &controller,
    const assets::WizardDefinition &wzd,
    const std::vector<cs::NativeIngredientRecipe> &recipes,
    const std::vector<unsigned> &innateSpells,
    const std::vector<unsigned> &grantIngredients,
    const std::optional<std::array<unsigned, 3>> &overrideTalismans,
    bool includeWzdStartSpells,
    const Pe32AiLoadoutOptimizeOptions *aiLoadoutOpt) {
  auto &sb = controller.spellbook;
  sb = cs::NativeWizardSpellbook{};
  sb.enabled = true;
  if (overrideTalismans) {
    sb.talismanCounts = *overrideTalismans;
  } else {
    sb.talismanCounts[0] =
        unsigned(std::clamp(wzd.stats.startTalismansLaw.value_or(3), 0, 21));
    sb.talismanCounts[1] =
        unsigned(std::clamp(wzd.stats.startTalismansNeutral.value_or(3), 0, 21));
    sb.talismanCounts[2] =
        unsigned(std::clamp(wzd.stats.startTalismansChaos.value_or(3), 0, 21));
  }
  sb.controlLimit =
      unsigned(std::clamp(wzd.stats.controlLimit.value_or(8), 1, 40));
  sb.magicResistance =
      unsigned(std::clamp(wzd.stats.magicResistance.value_or(50), 0, 1000));
  sb.intelligence =
      unsigned(std::clamp(wzd.stats.intelligence.value_or(25), 0, 1000));
  const auto persDefaults = game::canonicalPe32PersonalityDefaults();
  sb.aggressiveAttack = wzd.stats.aggressiveAttack.value_or(persDefaults.aggressiveAttack);
  sb.cautiousAttack = wzd.stats.cautiousAttack.value_or(persDefaults.cautiousAttack);
  sb.occupyPowerPoint = wzd.stats.occupyPowerPoint.value_or(persDefaults.occupyPowerPoint);
  sb.collectMana = wzd.stats.collectMana.value_or(persDefaults.collectMana);
  sb.evadeDetection = wzd.stats.evadeDetection.value_or(persDefaults.evadeDetection);
  sb.scout = wzd.stats.scout.value_or(persDefaults.scout);
  sb.retreat = wzd.stats.retreat.value_or(persDefaults.retreat);
  sb.collectFood = wzd.stats.collectFood.value_or(persDefaults.collectFood);
  sb.protectWizard = wzd.stats.protectWizard.value_or(persDefaults.protectWizard);

  for (unsigned sp : innateSpells)
    if (sp < 104 && cs::isCatalogSpell(sp))
      sb.innateSpells[sp] = true;
  if (includeWzdStartSpells) {
    for (const auto &[sp, present] : wzd.startSpells)
      if (present && sp < 104 && cs::isCatalogSpell(sp))
        sb.innateSpells[sp] = true;
  }

  for (const auto &[id, present] : wzd.startMagicItems)
    if (present && id < 21)
      sb.ingredients[id] = std::min(99u, sb.ingredients[id] + 1u);
  for (unsigned id : grantIngredients)
    if (id < 21)
      sb.ingredients[id] = std::min(99u, sb.ingredients[id] + 1u);

  std::array<unsigned, 3> nextSlot{};
  std::array<unsigned, 21> remaining = sb.ingredients;
  if (includeWzdStartSpells && !wzd.startSpells.empty()) {
    for (unsigned align = 0; align < 3; ++align) {
      for (unsigned item = 0; item < 21 && nextSlot[align] < sb.talismanCounts[align];
           ++item) {
        if (remaining[item] == 0)
          continue;
        const unsigned sp = item < recipes.size() ? recipes[item].spell[align] : 0u;
        const auto it = wzd.startSpells.find(sp);
        if (sp == 0 || it == wzd.startSpells.end() || !it->second || !cs::isCatalogSpell(sp))
          continue;
        sb.assignments[align * 21u + nextSlot[align]++] = int(item);
        --remaining[item];
      }
    }
  }
  if (aiLoadoutOpt && aiLoadoutOpt->enabled && aiLoadoutOpt->catalog) {
    // Exact Chaos.exe 0x00579D30 / 0x00579F70 AI wizard talisman-ingredient
    // trial scorer over remaining unslotted ingredients and open talisman slots.
    // Uses a local pre-match R250 stream (0x006574C8) so battle R250 is untouched.
    std::vector<std::int32_t> remainingItems;
    for (unsigned item = 0; item < 21u && remainingItems.size() < game::kPe32AiLoadoutMaxOwnedItems;
         ++item) {
      for (unsigned q = 0;
           q < remaining[item] && remainingItems.size() < game::kPe32AiLoadoutMaxOwnedItems; ++q) {
        remainingItems.push_back(static_cast<std::int32_t>(item));
      }
    }
    const std::array<std::uint32_t, 3> openTalismans{{
        sb.talismanCounts[0] > nextSlot[0] ? (sb.talismanCounts[0] - nextSlot[0]) : 0u,
        sb.talismanCounts[1] > nextSlot[1] ? (sb.talismanCounts[1] - nextSlot[1]) : 0u,
        sb.talismanCounts[2] > nextSlot[2] ? (sb.talismanCounts[2] - nextSlot[2]) : 0u,
    }};
    const std::uint32_t totalOpen = openTalismans[0] + openTalismans[1] + openTalismans[2];
    if (!remainingItems.empty() && totalOpen > 0u) {
      auto rng = reconstruction::combat::seedRandom(aiLoadoutOpt->seed);
      const auto best = game::pe32OptimizeAiWizardLoadout(
          remainingItems, openTalismans, aiLoadoutOpt->maxMana, *aiLoadoutOpt->catalog,
          std::max(1u, aiLoadoutOpt->trials),
          [&]() { return reconstruction::combat::nextRandom(rng); });
      for (const auto &[itemId, align] : best.pairings) {
        if (itemId < 0 || itemId >= 21 || align >= 3u)
          continue;
        const unsigned item = static_cast<unsigned>(itemId);
        if (remaining[item] == 0u || nextSlot[align] >= sb.talismanCounts[align])
          continue;
        const unsigned sp = item < recipes.size() ? recipes[item].spell[align] : 0u;
        if (sp == 0u || !cs::isCatalogSpell(sp))
          continue;
        sb.assignments[align * 21u + nextSlot[align]++] = itemId;
        --remaining[item];
      }
    }
  }
  for (unsigned align = 0; align < 3; ++align) {
    for (unsigned item = 0; item < 21 && nextSlot[align] < sb.talismanCounts[align];
         ++item) {
      while (remaining[item] > 0 && nextSlot[align] < sb.talismanCounts[align]) {
        const unsigned sp = item < recipes.size() ? recipes[item].spell[align] : 0u;
        if (sp == 0 || !cs::isCatalogSpell(sp))
          break;
        sb.assignments[align * 21u + nextSlot[align]++] = int(item);
        --remaining[item];
        break;
      }
    }
  }
  cs::recomputeWizardSpellbook(controller, recipes);
}

void applySpellAlignmentBalance(cs::NativeWizardState &state, unsigned actor,
                                unsigned spell) {
  auto it = std::find_if(state.controllers.begin(), state.controllers.end(),
                         [actor](const auto &v) { return v.actor == actor; });
  if (it == state.controllers.end() || !it->spellbook.enabled)
    return;
  const auto &meta = spellMetaFor(state, spell);
  if (meta.alignment == 0)
    it->spellbook.alignmentBalance =
        std::min(1000, it->spellbook.alignmentBalance + int(meta.balanceAmount));
  else if (meta.alignment == 2)
    it->spellbook.alignmentBalance =
        std::max(-1000, it->spellbook.alignmentBalance - int(meta.balanceAmount));
}


void advanceExtendedWizardEffects(cs::Continuation &c, const Profile &profile,
                                  m::OwnedCreatureCommands &commands,
                                  const cs::NativeConsequences &fx) {
  const auto dims = c.world.dimensions;

  // 1. Secondary status timer expirations, Lucifer's Farewell DOT pacing, & alignment drift.
  const unsigned lfDur =
      (c.native.wizards && c.native.wizards->spells.size() > 79u &&
       c.native.wizards->spells[79].duration > 0)
          ? unsigned(c.native.wizards->spells[79].duration)
          : pe32SpellDescriptor(79u).defaultDuration;
  for (auto &a : c.world.creatures) {
    if (!living(a))
      continue;
    const unsigned slot = a.ai.slot;
    auto &maint = c.maintenance.at(slot);
    auto &exec = c.execution.at(slot);
    const unsigned baseCombat =
        m::isWizardKind(a.ai.kind) ? profile.wizardBaseCombatRating(slot) : 0u;
    if (maint.status821 == 0 && exec.valueScale8ed != baseCombat) {
      exec.valueScale8ed = baseCombat;
      exec.dirtyValue = 1;
    }
    if (maint.status8c5 == 0 && !a.ai.ranged && a.rangedDistance != 0) {
      a.rangedDistance = 0;
      exec.dirtyValue = 1;
    }
    if (maint.status8cd != 0) {
      if (a.block723 == 0 || a.block71c == 0) {
        a.block723 = 1;
        a.block71c = 1;
        exec.dirtyValue = 1;
      }
    }
    const bool inStickyHazardZone = [&]() -> bool {
      if (!c.native.wizards || m::isWizardKind(a.ai.kind))
        return false;
      for (const auto &ef : c.native.wizards->effects) {
        if (!ef.active || !ef.extended)
          continue;
        if (ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone ||
            !pe32SpellDescriptor(ef.spell).isStickyHazard)
          continue;
        if (isAllied(c, int(ef.extended->owner), a.ai.owner) ||
            isTargetMagicImmune(c, slot, &profile))
          continue;
        for (const auto &tc : ef.extended->trailCells) {
          if (tc.x == a.ai.position.x && tc.y == a.ai.position.y &&
              std::abs(tc.z - a.ai.position.z) <= 1)
            return true;
        }
      }
      return false;
    }();
    if (maint.status819 == 0 && a.block723 != 0 && maint.status114 == 0 &&
        maint.status8cd == 0 && maint.lifespan == 0 && !inStickyHazardZone) {
      a.block723 = 0;
      exec.dirtyValue = 1;
      if (a.ai.behavior == 6u) {
        commands.transition(a, 1u);
      } else if (!m::isWizardKind(a.ai.kind)) {
        fx.maintenance.health(a, -15, -1, true);
      }
    }
    if (!living(a))
      continue;
    if (maint.status78c > 0u && maint.damageEffect.has_value()) {
      if (c.native.tick > maint.status790) {
        fx.maintenance.health(a, -1, int(a.ai.owner), true);
        if (!living(a))
          continue;
        maint.status790 = c.native.tick + lfDur;
      } else if (maint.status790 > c.native.tick + lfDur) {
        maint.status790 = c.native.tick + lfDur;
      }
    }
    const bool nativeFlyer =
        a.ai.type < profile.native.types.size() && profile.native.types[a.ai.type].canFly;
    if (!nativeFlyer && maint.flight809 == 0 && a.flag104 != 0) {
      a.flag104 = 0;
      exec.dirtyValue = 1;
    }
  }
  {
    auto &sInit = *c.native.wizards;
    if (sInit.economy.alignDrift > 0 && sInit.tick % sInit.economy.alignDrift == 0) {
      for (auto &ctrl : sInit.controllers) {
        if (!ctrl.spellbook.enabled)
          continue;
        if (ctrl.spellbook.alignmentBalance > 0)
          --ctrl.spellbook.alignmentBalance;
        else if (ctrl.spellbook.alignmentBalance < 0)
          ++ctrl.spellbook.alignmentBalance;
      }
    }
  }

  // 2. Build shared collision pool only if any extended projectile is in flight.
  const bool hasProj = std::any_of(
      c.native.wizards->effects.begin(), c.native.wizards->effects.end(),
      [](const auto &e) {
        return e.active && e.extended &&
               e.extended->kind == cs::NativeExtendedEffectKind::areaProjectile;
      });
  std::optional<SparseType3ProjectilePool> pool;
  if (hasProj) {
    const auto &sInit = *c.native.wizards;
    pool.emplace(c, sInit.effectCapacity);
    for (unsigned i = 0; i < sInit.effects.size(); ++i) {
      if (sInit.effects[i].active && sInit.effects[i].extended &&
          sInit.effects[i].extended->kind ==
              cs::NativeExtendedEffectKind::areaProjectile) {
        pool->addSlot(i, sInit.effects[i].placement, c);
      }
    }
  }

  // 3. Tick every active extended effect via data-driven dispatch tables.
  for (unsigned i = 0; i < c.native.wizards->effects.size(); ++i) {
    auto &s = *c.native.wizards;
    auto &e = s.effects[i];
    if (!e.active || !e.extended)
      continue;
    auto &ex = *e.extended;
    const unsigned spell = e.spell;
    const auto &desc = pe32SpellDescriptor(spell);

    switch (ex.kind) {
    case cs::NativeExtendedEffectKind::targetedBuff:
    case cs::NativeExtendedEffectKind::targetedDebuff:
      if (!ex.resolved) {
        if (ex.pulseCounter > 0u) {
          --ex.pulseCounter;
        } else {
          applyTargetedStatus(c, profile, commands, fx, s, spell, ex);
        }
      }
      if (ex.remainingTicks <= 1) {
        if (desc.kind == Pe32SpellHandlerKind::unsummon && ex.resolved &&
            ex.appliedCount > 0u && ex.target < c.world.creatures.size()) {
          auto &victim = c.world.creatures.at(ex.target);
          auto &maint = c.maintenance.at(ex.target);
          if (maint.status8cd == -1)
            maint.status8cd = 0;
          if (living(victim))
            fx.maintenance.health(victim, -int(victim.ai.health), int(ex.owner), true);
        }
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;

    case cs::NativeExtendedEffectKind::lightning: {
      bool morphed = false;
      if (const auto tickFn = lightningTickTable()[kindIdx(desc.kind)])
        morphed = tickFn(c, profile, fx, s, e);
      if (morphed)
        break;
      if (ex.remainingTicks <= 1) {
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;
    }

    case cs::NativeExtendedEffectKind::areaProjectile: {
      const auto result = pool->step(i, e.movement, c, profile);
      e.placement = pool->records()[i];
      const m::Cell curCell{int(e.placement.position[0]),
                            int(e.placement.position[1]),
                            int(e.placement.position[2])};
      if (ex.trailCells.size() < 64 &&
          (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
        ex.trailCells.push_back(curCell);

      const bool hitActor = (result == 0);
      const bool hitTerrain = (result != 0 && result != 3);
      const bool expired = (ex.remainingTicks <= 1);
      if (hitActor || hitTerrain || expired) {
        if (hitActor) {
          const unsigned hitId = e.placement.parameters[7];
          if (hitId < c.world.creatures.size() &&
              living(c.world.creatures.at(hitId)) &&
              !isTargetMagicImmune(c, hitId, &profile)) {
            auto &hitActorRef = c.world.creatures.at(hitId);
            const bool fireBlocked = (desc.isFireDamage && hitActorRef.protection8c9 > 0);
            if (!fireBlocked && ex.damage > 0) {
              fx.damage(hitActorRef, ex.damage, int(ex.owner), ex.source);
              increment(s.impacts);
            }
            notifySpellAttackRetaliation(c, hitActorRef, ex.source);
            if (desc.ignitesTarget && !fireBlocked && ex.damage > 0 && living(hitActorRef)) {
              const unsigned burnTime =
                  hitActorRef.ai.type < profile.native.types.size()
                      ? profile.native.types[hitActorRef.ai.type].burnTime
                      : 0u;
              if (burnTime > 0u) {
                auto &hm = c.maintenance.at(hitId);
                hm.status744 = std::max(hm.status744, burnTime);
                hm.status748 = 0u;
                hm.status74c = ex.owner;
              }
            }
          }
        }
        if (desc.isSplashProjectile) {
          applyAreaDamage(c, fx, s, ex.source, ex.owner, curCell,
                          std::max(3u, ex.radius), std::max(1, ex.damage / 2),
                          false, true, desc.ignitesTarget, false, false, &profile);
        } else if (hitTerrain) {
          increment(s.bounces);
        } else if (expired && !hitActor) {
          increment(s.expirations);
        }
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;
    }

    case cs::NativeExtendedEffectKind::bombardment: {
      bool triggerStrike = false;
      if (const auto trigFn = bombardmentTriggerTable()[kindIdx(desc.kind)]) {
        triggerStrike = trigFn(s, desc, ex);
      } else if (ex.pulseCounter == 0) {
        triggerStrike = true;
        ex.pulseCounter = ex.pulseInterval;
      } else {
        --ex.pulseCounter;
      }
      if (triggerStrike) {
        // Exact Chaos.exe 0x00484150 + 0x004840c0 (0x0048dec7 Storm Lightning,
        // 0x0048e0ed Meteor Shower): sample strike offset inside midpoint-circle span table.
        const int rInt = int(std::max(1u, ex.radius));
        const auto [dx, dy] =
            game::pe32SampleEffectCircleOffset(rInt, m::nextRandom(s.random));
        const m::Cell strike =
            profile.navigationSeal.empty()
                ? m::Cell{wrapCoord(ex.aim.x + dx, dims.x),
                          wrapCoord(ex.aim.y + dy, dims.y), ex.aim.z}
                : m::Cell{std::clamp(ex.aim.x + dx, 1, std::max(1, dims.x - 2)),
                          std::clamp(ex.aim.y + dy, 1, std::max(1, dims.y - 2)),
                          ex.aim.z};
        if (ex.trailCells.size() < 64)
          ex.trailCells.push_back(strike);
        applyAreaDamage(c, fx, s, ex.source, ex.owner, strike, 2u,
                        std::max(1, ex.damage), false, true, desc.isFireDamage,
                        false, false, &profile);
        ++ex.appliedCount;
      }
      if (ex.remainingTicks <= 1) {
        increment(s.expirations);
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;
    }

    case cs::NativeExtendedEffectKind::persistentZone: {
      ZoneTickContext zctx{c, profile, commands, fx, s, desc, ex};
      auto linkGooeyActionObject = [&](m::Cell pos) {
        const auto d = c.world.dimensions;
        if (pos.x < 0 || pos.x >= d.x || pos.y < 0 || pos.y >= d.y ||
            pos.z < 0 || pos.z >= d.z)
          return;
        const std::size_t idx =
            (std::size_t(pos.z) * std::size_t(d.y) + std::size_t(pos.y)) *
                std::size_t(d.x) +
            std::size_t(pos.x);
        if (idx >= c.actions.objects.heads.size())
          return;
        // Reuse existing kind-26 node on this cell if already linked.
        for (std::uint16_t cur = c.actions.objects.heads[idx];
             cur != 0xffff && cur < c.actions.objects.objects.size();
             cur = c.actions.objects.objects[cur].next) {
          if (c.actions.objects.objects[cur].kind == 26u)
            return;
        }
        if (c.actions.objects.objects.size() >= 65534u)
          return;
        const auto newIdx = std::uint16_t(c.actions.objects.objects.size());
        c.actions.objects.objects.push_back(
            {26u, c.actions.objects.heads[idx]});
        c.actions.objects.heads[idx] = newIdx;
      };
      auto unlinkGooeyActionObject = [&](m::Cell pos) {
        const auto d = c.world.dimensions;
        if (pos.x < 0 || pos.x >= d.x || pos.y < 0 || pos.y >= d.y ||
            pos.z < 0 || pos.z >= d.z)
          return;
        const std::size_t idx =
            (std::size_t(pos.z) * std::size_t(d.y) + std::size_t(pos.y)) *
                std::size_t(d.x) +
            std::size_t(pos.x);
        if (idx >= c.actions.objects.heads.size())
          return;
        std::uint16_t prev = 0xffff;
        std::uint16_t cur = c.actions.objects.heads[idx];
        unsigned guard = 0u;
        while (cur != 0xffff && cur < c.actions.objects.objects.size() &&
               guard++ < 128u) {
          auto &node = c.actions.objects.objects[cur];
          if (node.kind == 26u) {
            if (prev == 0xffff)
              c.actions.objects.heads[idx] = node.next;
            else
              c.actions.objects.objects[prev].next = node.next;
            node.next = 0xffff;
            node.kind = 0u;
            return;
          }
          prev = cur;
          cur = node.next;
        }
      };
      if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
        // Exact Chaos.exe GOOEY_BLOBSTART -> GOOEY_BLOBNORM (0x004956b1) -> 0x0048d941:
        // 1. During GOOEY_BLOBSTART warmup (appliedCount==0, pulseCounter>0): no stun, no PRNG.
        // 2. On warmup completion (appliedCount==0, pulseCounter==0): draw 1 PRNG (% 3 idle
        //    variant, 0x004956b1), link kind-26 object in c.actions.objects so action 13 holds,
        //    arm Data1=18 pulse timer, activate GOOEY_BLOBNORM next tick.
        // 3. During GOOEY_BLOBNORM (appliedCount>=1, pulseCounter>0): immobilize (beh=6, no dmg).
        // 4. On pulseCounter==0 (every 18 ticks): deal Damage=4 + 1 PRNG spread (0x0048ac08).
        if (ex.appliedCount == 0u) {
          if (ex.pulseCounter == 0u) {
            (void)(m::nextRandom(c.native.random) % 3u);
            for (const auto &tc : ex.trailCells)
              linkGooeyActionObject(tc);
            ex.appliedCount = 1u;
            ex.pulseCounter = ex.pulseInterval;
          } else {
            --ex.pulseCounter;
          }
        } else if (ex.pulseCounter == 0u) {
          if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
            pulseFn(zctx);
          for (const auto &tc : ex.trailCells)
            linkGooeyActionObject(tc);
          ++ex.appliedCount;
          ex.pulseCounter = ex.pulseInterval;
        } else {
          immobilizeStickyHazardTargets(zctx, false);
          --ex.pulseCounter;
        }
      } else if (desc.kind == Pe32SpellHandlerKind::fireTile) {
        // Exact Chaos.exe 0x00497e89..0x00497ec0 (SPELL_58 Fire tile):
        // draws 1 simulation PRNG (1 + rand() % 99) per tick on active ground flame.
        (void)(1u + (m::nextRandom(c.native.random) % 99u));
        if (ex.pulseCounter == 0u) {
          if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
            pulseFn(zctx);
          ++ex.appliedCount;
          ex.pulseCounter = ex.pulseInterval;
        } else {
          --ex.pulseCounter;
        }
      } else if (desc.kind == Pe32SpellHandlerKind::pestilence) {
        // Exact Chaos.exe 0x0048d85b -> EffectType 0x20 -> 0x00490795 (height=8) -> 0x004908a0:
        // Pestilence totem occupies a solid 8-tile-tall column blocking LOS & movement.
        auto setTotemColumnBlocked = [&](m::Cell base, bool blocked) {
          const auto d = c.world.dimensions;
          if (base.x < 0 || base.x >= d.x || base.y < 0 || base.y >= d.y)
            return;
          cs::NativeCreatureGeometry geom(c, profile.native);
          for (int dz = 0; dz < 8; ++dz) {
            const int z = base.z + dz;
            if (z < 0 || z >= d.z)
              continue;
            const std::size_t idx =
                (std::size_t(z) * std::size_t(d.y) + std::size_t(base.y)) *
                    std::size_t(d.x) +
                std::size_t(base.x);
            if (idx < c.native.cells.size()) {
              if (blocked)
                c.native.cells[idx].flags |= 0x4000u;
              else
                c.native.cells[idx].flags &= std::uint16_t(~0x4000u);
              ++c.native.cellEpoch;
              geom.syncEditedCell(idx);
            }
          }
        };
        if (ex.appliedCount == 0u && ex.pulseCounter == 0u)
          setTotemColumnBlocked(ex.aim, true);
        if (ex.pulseCounter == 0u) {
          if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
            pulseFn(zctx);
          ++ex.appliedCount;
          ex.pulseCounter = ex.pulseInterval;
        } else {
          --ex.pulseCounter;
        }
        if (ex.remainingTicks <= 1u)
          setTotemColumnBlocked(ex.aim, false);
      } else if (ex.pulseCounter == 0) {
        if (const auto pulseFn = persistentZonePulseTable()[kindIdx(desc.kind)])
          pulseFn(zctx);
        ++ex.appliedCount;
        ex.pulseCounter = ex.pulseInterval;
      } else {
        if (desc.isStickyHazard)
          immobilizeStickyHazardTargets(zctx, false);
        --ex.pulseCounter;
      }
      if (ex.remainingTicks <= 1) {
        if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
          for (const auto &tc : ex.trailCells)
            unlinkGooeyActionObject(tc);
        }
        increment(s.expirations);
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;
    }

    case cs::NativeExtendedEffectKind::totem:
      if (ex.pulseCounter == 0) {
        ZoneTickContext zctx{c, profile, commands, fx, s, desc, ex};
        if (const auto pulseFn = totemPulseTable()[kindIdx(desc.kind)])
          pulseFn(zctx);
        ++ex.appliedCount;
        ex.pulseCounter = ex.pulseInterval;
      } else {
        --ex.pulseCounter;
      }
      if (ex.remainingTicks <= 1) {
        increment(s.expirations);
        e.active = false;
        e.extended.reset();
      } else {
        --ex.remainingTicks;
      }
      break;

    case cs::NativeExtendedEffectKind::terrainEdit: {
      if (ex.resolved && ex.radius == 0x17u) {
        // Exact Chaos.exe EffectType 0x17 (0x00496827 -> 0x00488bd0 -> 0x0049a240):
        // falling collapsed terrain tile accelerates 1 fineZ/tick^2 and crushes
        // any creature occupying its cell with (collapseWeight / 2) * ((fallSpeed >> 5) + 1).
        if (ex.appliedCount == 0u) {
          ex.appliedCount = 1u;
          ex.pulseCounter = 0u;
        }
        const unsigned steps = ex.pulseCounter++;
        const auto dims = c.world.dimensions;
        bool terminated = false;
        for (unsigned st = 0u; st < steps && !terminated; ++st) {
          --ex.strength;
          if (ex.strength < 0) {
            terminated = true;
            break;
          }
          const int newCellZ = ex.strength >> 4;
          if (newCellZ != ex.aim.z) {
            ex.aim.z = newCellZ;
            if (ex.aim.x >= 0 && ex.aim.x < dims.x && ex.aim.y >= 0 &&
                ex.aim.y < dims.y && newCellZ >= 0 && newCellZ < dims.z) {
              const std::size_t cellIdx =
                  (std::size_t(newCellZ) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
                      std::size_t(dims.x) +
                  std::size_t(ex.aim.x);
              if (cellIdx < c.native.cells.size() && c.native.cells[cellIdx].kind != 0u) {
                terminated = true;
                break;
              }
            } else {
              terminated = true;
              break;
            }
          }
          for (auto &a : c.world.creatures) {
            if (!living(a))
              continue;
            const int w = int(std::max(1u, a.width));
            const int h = int(std::max(1u, a.height));
            if (ex.aim.x >= a.ai.position.x && ex.aim.x < a.ai.position.x + w &&
                ex.aim.y >= a.ai.position.y && ex.aim.y < a.ai.position.y + w &&
                ex.aim.z >= a.ai.position.z && ex.aim.z < a.ai.position.z + h) {
              const int dmg =
                  (ex.damage / 2) * int((ex.pulseCounter >> 5) + 1u);
              if (dmg > 0)
                fx.damage(a, dmg, -1, UINT32_MAX);
              terminated = true;
              break;
            }
          }
        }
        if (terminated || ex.remainingTicks <= 1u) {
          e.active = false;
          e.extended.reset();
        } else {
          --ex.remainingTicks;
        }
        break;
      }
      if (!ex.resolved) {
        if (ex.pulseCounter > 0u) {
          --ex.pulseCounter;
        } else if (const auto editFn = terrainEditTable()[kindIdx(desc.kind)]) {
          editFn(c, profile, fx, i);
        } else {
          ++ex.appliedCount;
          ex.resolved = true;
        }
      }
      // Re-acquire after potential editNativeTerrain move-assignment of c.
      auto &eAfter = c.native.wizards->effects[i];
      if (eAfter.extended) {
        if (eAfter.extended->remainingTicks <= 1) {
          eAfter.active = false;
          eAfter.extended.reset();
        } else {
          --eAfter.extended->remainingTicks;
        }
      }
      break;
    }

    case cs::NativeExtendedEffectKind::summonThrow:
      // Stepped by WizardFrame::advanceSummonThrows() in wizards.cpp.
      break;

    case cs::NativeExtendedEffectKind::castDelivery: {
      const unsigned total = std::max(1u, ex.pulseInterval);
      const int spanFx = std::max(1, dims.x * 32);
      const int spanFy = std::max(1, dims.y * 32);
      const int maxFz = std::max(0, dims.z * 16 - 1);
      const std::array<int, 3> startFine{
          int(e.placement.parameters[0]), int(e.placement.parameters[1]),
          int(e.placement.parameters[2])};
      std::array<int, 3> endFine{
          int(e.placement.parameters[3]), int(e.placement.parameters[4]),
          int(e.placement.parameters[5])};
      const int arcPeakZ = int(e.placement.parameters[6]);
      if (desc.tracksTargetActor &&
          ex.target < c.world.creatures.size() &&
          living(c.world.creatures.at(ex.target))) {
        const auto &tgt = c.world.creatures.at(ex.target);
        endFine = {wrapCoord(tgt.finePosition.x + 16, spanFx),
                   wrapCoord(tgt.finePosition.y + 16, spanFy),
                   std::clamp(tgt.finePosition.z + 12, 0, maxFz)};
        ex.aim = tgt.ai.position;
      }
      ++ex.pulseCounter;
      const double t =
          double(std::min(ex.pulseCounter, total)) / double(total);
      const int dxFine = game::pe32TorusSignedDelta(endFine[0], startFine[0], spanFx);
      const int dyFine = game::pe32TorusSignedDelta(endFine[1], startFine[1], spanFy);
      const int fxPos = wrapCoord(
          int(std::lround(double(startFine[0]) + double(dxFine) * t)), spanFx);
      const int fyPos = wrapCoord(
          int(std::lround(double(startFine[1]) + double(dyFine) * t)), spanFy);
      const int baseZ = int(std::lround(
          double(startFine[2]) + double(endFine[2] - startFine[2]) * t));
      const int arcZ =
          arcPeakZ > 0 ? int(std::lround(4.0 * t * (1.0 - t) * double(arcPeakZ)))
                       : 0;
      setCastDeliveryPlacement(c, e, fxPos, fyPos, baseZ + arcZ, startFine,
                               endFine, arcPeakZ);
      const m::Cell curCell{int(e.placement.position[0]),
                            int(e.placement.position[1]),
                            int(e.placement.position[2])};
      if (ex.trailCells.size() < 64 &&
          (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
        ex.trailCells.push_back(curCell);
      if (ex.pulseCounter < total) {
        if (ex.remainingTicks > 1u)
          --ex.remainingTicks;
        break;
      }
      // Cast orb arrived at target/destination: activate authentic spell payload!
      if (desc.category == cs::NativeSpellCategory::specialSummon) {
        const unsigned source = ex.source;
        const unsigned target = ex.target;
        const m::Cell aim = ex.aim;
        const unsigned refundFp8 =
            unsigned(std::max(0, ex.damage)) * 256u;
        e.active = false;
        e.extended.reset();
        if (source < c.world.creatures.size() &&
            living(c.world.creatures.at(source))) {
          if (performSpecialSummon(c, profile, commands, source, spell, target,
                                   aim))
            cs::updateNativeWorldPlannerSources(c);
          else if (refundFp8 > 0u)
            refundSpecialSummonMana(c, source, refundFp8);
        }
        break;
      }
      if (!activateExtendedSpellPayload(s, e)) {
        e.active = false;
        e.extended.reset();
        break;
      }
      snapGroundSpellAnchor25(c, profile, e);
      if (ex.kind == cs::NativeExtendedEffectKind::targetedBuff ||
          ex.kind == cs::NativeExtendedEffectKind::targetedDebuff) {
        if (desc.warmupTicks == 0u)
          applyTargetedStatus(c, profile, commands, fx, s, spell, ex);
      } else if (ex.kind == cs::NativeExtendedEffectKind::terrainEdit) {
        if (desc.warmupTicks == 0u) {
          if (const auto editFn = terrainEditTable()[kindIdx(desc.kind)])
            editFn(c, profile, fx, i);
        }
      } else if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
        expandGooeyBlob2x2Footprint(c, profile, ex);
        // Chaos.exe 0x0048d9a7: THROWCAST impact briefly puts target cell creature
        // into behavior 6 / action 13 (without locking block723 yet so GOOEY_BLOBSTART
        // warmup releases it on the following tick before GOOEY_BLOBNORM entangles).
        for (auto &a : c.world.creatures) {
          if (!living(a) || m::isWizardKind(a.ai.kind) ||
              isAllied(c, int(ex.owner), a.ai.owner) ||
              isTargetMagicImmune(c, a.ai.slot, &profile))
            continue;
          if (a.ai.position.x == ex.aim.x && a.ai.position.y == ex.aim.y &&
              std::abs(a.ai.position.z - ex.aim.z) <= 1) {
            if (a.ai.behavior != 6u && a.ai.behavior != 5u) {
              a.ai.target = -1;
              commands.transition(a, 6u);
            }
          }
        }
      }
      break;
    }

    default:
      e.active = false;
      e.extended.reset();
      break;
    }
  }
}

void advancePendingWizardCasts(
    cs::Continuation &c, const Profile &profile,
    const std::function<void(unsigned actor, unsigned spell, unsigned target,
                             m::Cell aim)> &commitCast) {
  (void)profile;
  for (unsigned ci = 0; ci < c.native.wizards->controllers.size(); ++ci) {
    auto &s = *c.native.wizards;
    auto &ctrl = s.controllers[ci];
    if (!ctrl.pendingCast)
      continue;
    auto pc = *ctrl.pendingCast;
    const unsigned actorId = ctrl.actor;
    const auto &caster = c.world.creatures.at(actorId);
    bool interrupted = false;
    if (!living(caster) || caster.ai.behavior == 8 || caster.ai.behavior == 2 ||
        caster.ai.motion || caster.block7c || caster.blockDE3 ||
        caster.block71c || caster.block723 ||
        caster.ai.health < pc.casterHealthAtStart) {
      interrupted = true;
    }
    if (!interrupted && pc.targetIsActor &&
        (pc.target >= c.world.creatures.size() ||
         !living(c.world.creatures.at(pc.target)))) {
      interrupted = true;
    }
    if (interrupted) {
      ctrl.pendingCast.reset();
      increment(s.interruptions);
      continue;
    }
    if (ctrl.pendingCast->remainingTicks > 1) {
      --ctrl.pendingCast->remainingTicks;
      continue;
    }
    ctrl.pendingCast.reset();
    commitCast(actorId, pc.spell, pc.target, pc.aim);
  }
}

bool spellIsHostileActorTarget(unsigned spell) {
  const auto cat = pe32SpellDescriptor(spell).category;
  return cat == cs::NativeSpellCategory::enemyDebuff ||
         cat == cs::NativeSpellCategory::projectile ||
         cat == cs::NativeSpellCategory::lightning;
}

bool spellIsFriendlyActorTarget(unsigned spell) {
  const auto &desc = pe32SpellDescriptor(spell);
  return desc.category == cs::NativeSpellCategory::allyBuff ||
         desc.category == cs::NativeSpellCategory::sacrifice ||
         desc.kind == Pe32SpellHandlerKind::illusion;
}

bool isActorInsideHostileHazard(const cs::Continuation &c, unsigned actor,
                                m::Cell pos) {
  if (!c.native.wizards)
    return false;
  const int owner = c.world.creatures.at(actor).ai.owner;
  for (const auto &e : c.native.wizards->effects) {
    if (!e.active || !e.extended)
      continue;
    const auto &ex = *e.extended;
    if (isAllied(c, owner, int(ex.owner)))
      continue;
    if (ex.kind == cs::NativeExtendedEffectKind::bombardment ||
        ex.kind == cs::NativeExtendedEffectKind::persistentZone) {
      if (withinRadius(pos, ex.aim, ex.radius, c.world.dimensions))
        return true;
    }
  }
  return false;
}

} // namespace mnm::encounter
