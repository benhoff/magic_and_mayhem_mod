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
        // Exact Chaos.exe 0x004f5503..0x004f56ee: probe dz in 0..3 (incl z=0) and
        // apply downward gravity-drop settle onto ground when above open air.
        for (int dz : {0, 1, -1, 2, -2, 3, -3}) {
          int nz = center.z + dz;
          if (nz < 0 || nz >= dims.z)
            continue;
          if (!geometry.legal(probe, {nx, ny, nz}))
            continue;
          while (nz > 0 && !geometry.ground(probe, {nx, ny, nz})) {
            const m::Cell below{nx, ny, nz - 1};
            if (!geometry.legal(probe, below))
              break;
            --nz;
          }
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
    auto &d = reg(55u, 0x0048ea10u, Pe32SpellHandlerKind::teleport);
    d.warmupTicks = 9u; // Exact Chaos.exe 9-tick Teleport vanish/materialize animation (t+9)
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
    d.warmupTicks = 19u; // Exact Chaos.exe EffectType 0x49 animation before 0x00520690 (t+18)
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
    d.warmupTicks = 35u; // Exact Chaos.exe EffectType 0x48 animation before 0x0051fb10 (t+34)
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
    d.warmupTicks = 29u; // Exact Chaos.exe EffectType 0x1e -> 0x34 equip warmup (t=5 -> t=34)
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
    d.warmupTicks = 4u; // Exact Chaos.exe EffectType 0x4a morph animation before 0x00520fe0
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
    d.warmupTicks = 14u; // Exact Chaos.exe 0x00522880 -> 0x0050a3af (+0x7cc) 13-tick platform anim before 0x00520c70 at t=19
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
    d.spreadsTrail = true; // Exact 0x00492360 / 0x00492890 perpendicular wall spread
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
    d.warmupTicks = 23u; // Exact Chaos.exe EffectType 0x4b/0x54 animation before 0x0051fb30 (t+23)
    d.defaultStrength = 300;
  }
  {
    auto &d = reg(75u, 0x0048e8f3u, Pe32SpellHandlerKind::tornado);
    d.defaultDuration = 200u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 1u;
    d.defaultStrength = 5;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(76u, 0x0048e5ffu, Pe32SpellHandlerKind::terror);
    d.defaultDuration = 12u;
    d.minDuration = 2u;
    d.maxDuration = 40u;
    d.pulseInterval = 1u;
    d.warmupTicks = 15u; // Exact Chaos.exe EffectType 0x42 Terror animation before 0x0048e6c4 (t+15 -> tick 25)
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
    d.warmupTicks = 21u; // Exact Chaos.exe EffectType 0x45 Judgement rise before 0x0048d52e (t=31)
  }

  // Totems (shared PE32 handler 0x0048d85b)
  {
    auto &d = reg(69u, 0x0048d85bu, Pe32SpellHandlerKind::totemOfLife);
    d.defaultDamage = 12;
    d.defaultDuration = 7u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 50u; // Exact SPELL[69].SpellStrength cooldown between heals (0x004912d0)
    d.warmupTicks = 8u;    // Exact EffectType 0x20 rise + 0x2a heal beam after 6-tick ballistic throw (t=11 -> t=19)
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
    d.pulseInterval = 100u; // Exact SPELL[70].SpellStrength cooldown between bolts (0x00490ed0)
    d.warmupTicks = 12u;    // Exact EffectType 0x20 rise + 1-tick bolt flight (t=9 -> t=20)
    d.defaultStrength = 100;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(91u, 0x0048d85bu, Pe32SpellHandlerKind::totemOfFear);
    d.defaultDuration = 6u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 25u;
    d.warmupTicks = 10u; // Exact EffectType 0x20 rise before 0x00490b1e fear pulse (t=9 -> t=18)
    d.defaultStrength = 11;
    d.defaultData1 = 5;
  }
  {
    auto &d = reg(92u, 0x0048d85bu, Pe32SpellHandlerKind::lorelei);
    d.defaultDuration = 6u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 24u; // Exact 25-tick cadence (t=19, t=44; 24 decrements + 1 pulse) via 0x00490a2c
    d.warmupTicks = 11u;   // Exact 11-tick EffectType 0x20 totem rise (t=9 -> t=19)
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

unsigned pe32DecodeAllowedTargetsMask(int rawAllowedTargets) noexcept {
  // Exact Chaos.exe 0x0057a9f3..0x0057aac7 (jump table 0x0057b608):
  // clamp raw to [1, 44] (0x2c), then map 1..14 -> SpellDef+0x154 bitmask.
  const int clamped = std::clamp(rawAllowedTargets, 1, 44);
  static constexpr std::array<unsigned, 14> kTable{{
      0x01u, // 1
      0x02u, // 2
      0x04u, // 3
      0x08u, // 4
      0x0cu, // 5
      0x0eu, // 6
      0x0du, // 7
      0x0au, // 8
      0x05u, // 9
      0x09u, // 10
      0x0bu, // 11
      0x0fu, // 12
      0x20u, // 13
      0x2cu, // 14
  }};
  const unsigned idx = static_cast<unsigned>(clamped - 1);
  return idx < kTable.size() ? kTable[idx] : 0u;
}

void loadProfileSpellCfg(const assets::Config &spellsCfg, Profile &profile) {
  for (unsigned i = 0; i < 104u; ++i) {
    const std::string sec = "SPELL_" + std::to_string(i);
    auto &entry = profile.spellCfg[i];
    entry.loaded = true;
    // Exact Chaos.exe SpellTable::Load clamps:
    //   Data1 in [0, 9999] (0x57afc8..0x57b009), AI_Adjustment >= 0.0 (0x57af6c..0x57af91).
    entry.data1 = std::clamp(
        cfgInt(spellsCfg, sec, "Data1", pe32SpellDescriptor(i).defaultData1), 0, 9999);
    entry.data2 = std::clamp(cfgInt(spellsCfg, sec, "Data2", 0), 0, 9999);
    entry.data3 = std::clamp(cfgInt(spellsCfg, sec, "Data3", 0), 0, 9999);
    entry.lofType = parseLofType(spellsCfg, sec);
    entry.aiAdjustment = std::max(0.0, cfgDouble(spellsCfg, sec, "AI_Adjustment", 1.0));
  }
  // Exact Chaos.exe 0x006c007d (default_scalar in 0x0050585e / 0x00511991) is
  // SPELL_84 (Ornithopter) Data1 (400 in spells.cfg), governing non-flyer airborne speed.
  if (profile.spellCfg[84].data1 > 0) {
    profile.native.defaultScalar = unsigned(profile.spellCfg[84].data1);
    for (auto &t : profile.native.types)
      t.scalar.default_scalar = profile.native.defaultScalar;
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
    // Exact Chaos.exe SpellTable::Load (0x0057a550) clamps & AllowedTargets switch:
    //   Damage in [0, 255] (0x57ac4d..0x57ac8e), SpellStrength in [0, 500] (0x57a7bb..0x57a7fc),
    //   AllowedTargets 14-entry bitmask switch (0x57a9e1..0x57aac7 / 0x57b608),
    //   BalanceAmount in [0, 100] (0x57adbd..0x57adfc).
    meta.damage = std::clamp(cfgInt(spellsCfg, sec, "Damage", 0), 0, 255);
    meta.strength = std::clamp(cfgInt(spellsCfg, sec, "SpellStrength", 0), 0, 500);
    if (spellsCfg.find(sec, "AllowedTargets") != nullptr) {
      meta.allowedTargets = pe32DecodeAllowedTargetsMask(
          cfgInt(spellsCfg, sec, "AllowedTargets", 0));
    } else {
      meta.allowedTargets = 0u;
    }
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
      if (const auto *lof = spellsCfg.find(sec, "LOFType")) {
        if (lof->find("STRAIGHTCAST") != std::string::npos)
          state.admission.spells[i].travelKind = 1;
        else if (lof->find("THROWCAST") != std::string::npos)
          state.admission.spells[i].travelKind = 2;
        else if (lof->find("PARTICLE") != std::string::npos)
          state.admission.spells[i].travelKind = 3;
        else
          state.admission.spells[i].travelKind = 0;
      }
    }
  }

  // Parse mitems.cfg across PE32's full 25-slot [Item_0..Item_24] table (0x00574c70):
  //   - G03 (0x00574dbe): missing or empty LawSpell/NeutralSpell/ChaosSpell preserves slot
  //     (initialized to NO_SPELL sentinel 92 rather than 0).
  //   - G04..G06 (0x00574dd5): parsed values <= -1 or >= 92 map to 92 (NO_SPELL).
  //   - SelectionWeight (0x00575007) clamped to [0, 100] (1,490 clamped total weight).
  constexpr unsigned kPe32MitemSlots = 25u;
  constexpr unsigned kPe32NoSpell = 92u;
  std::array<std::array<unsigned, 3>, kPe32MitemSlots> mitemSpellTable{};
  for (auto &row : mitemSpellTable)
    row.fill(kPe32NoSpell);
  static constexpr std::array<const char *, 3> kMitemSpellKeys = {
      "LawSpell", "NeutralSpell", "ChaosSpell"};
  for (unsigned i = 0; i < kPe32MitemSlots; ++i) {
    const std::string sec = "Item_" + std::to_string(i);
    for (unsigned a = 0; a < 3u; ++a) {
      const auto *raw = mitemsCfg.find(sec, kMitemSpellKeys[a]);
      if (!raw)
        continue;
      std::size_t first = raw->find_first_not_of(" \t\r\n");
      if (first == std::string::npos)
        continue;
      try {
        const int v = std::stoi(raw->substr(first));
        mitemSpellTable[i][a] =
            (v <= -1 || v >= static_cast<int>(kPe32NoSpell))
                ? kPe32NoSpell
                : static_cast<unsigned>(v);
      } catch (...) {
        mitemSpellTable[i][a] = 0u;
      }
    }
  }
  state.ingredientRecipes.assign(21, {});
  for (unsigned i = 0; i < 21; ++i) {
    const std::string sec = "Item_" + std::to_string(i);
    auto &r = state.ingredientRecipes[i];
    r.spell[0] = mitemSpellTable[i][0];
    r.spell[1] = mitemSpellTable[i][1];
    r.spell[2] = mitemSpellTable[i][2];
    r.weight = unsigned(std::clamp(cfgInt(mitemsCfg, sec, "SelectionWeight", 50), 0, 100));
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

  // Exact Chaos.exe 0x004EB1B9 & 0x004EB3F6 (GAP-1K-09):
  // - Blasting a totem-pillar tile [0x14d..0x16e] collapses any active totem in
  //   the column above (0x490260).
  // - Blasting a tile tears down attached totems (0x21) and destroys attached
  //   Fire (0x0e = spell 58) when the tile becomes air.
  game::Pe32BlastEffectCallbacks effectCallbacks;
  auto collapseTotemsAtColumn = [&](std::int32_t wx, std::int32_t wy,
                                    std::int32_t wz, bool includeBaseOnly) -> bool {
    if (!c.native.wizards)
      return false;
    bool collapsed = false;
    for (auto &ef : c.native.wizards->effects) {
      if (!ef.active || !ef.extended)
        continue;
      const bool isTotemSpell =
          ef.extended->kind == cs::NativeExtendedEffectKind::totem ||
          ef.spell == 65u || ef.spell == 69u || ef.spell == 70u ||
          ef.spell == 91u || ef.spell == 92u;
      if (!isTotemSpell)
        continue;
      const auto &ta = ef.extended->aim;
      if (ta.x != wx || ta.y != wy)
        continue;
      const bool matchZ = includeBaseOnly
                              ? (ta.z == wz || ta.z == wz + 1)
                              : (ta.z <= wz && wz <= ta.z + 8);
      if (!matchZ)
        continue;
      setTotemColumnBlocked(c, profile, ta, false, ef.spell);
      ef.active = false;
      ef.extended.reset();
      collapsed = true;
    }
    return collapsed;
  };
  effectCallbacks.collapseTotemColumn = [&](std::int32_t wx, std::int32_t wy,
                                            std::int32_t wz) -> bool {
    return collapseTotemsAtColumn(wx, wy, wz, /*includeBaseOnly=*/false);
  };
  effectCallbacks.onTileDestroyed = [&](std::int32_t wx, std::int32_t wy,
                                        std::int32_t wz, bool becameAir) {
    collapseTotemsAtColumn(wx, wy, wz, /*includeBaseOnly=*/true);
    if (!becameAir || !c.native.wizards)
      return;
    for (auto &ef : c.native.wizards->effects) {
      if (!ef.active || !ef.extended || ef.spell != 58u)
        continue;
      if (ef.extended->aim.x == wx && ef.extended->aim.y == wy &&
          (ef.extended->aim.z == wz || ef.extended->aim.z == wz + 1)) {
        ef.active = false;
        ef.extended.reset();
      }
    }
  };

  const auto edits = game::pe32ApplyBlastWaveToTerrain(
      wave, dims.x, dims.y, dims.z, terrainRecs, getCell, setCell,
      &effectCallbacks);
  // Exact Chaos.exe 0x004eb040 -> 0x0046f3c0 / 0x004ec8b0: enqueue every cell
  // cleared to air by blast damage onto the persistent CollapseManager deque so
  // non-trap terrain destruction cascades floating collapses and drops/falls.
  std::vector<std::pair<m::Cell, std::uint16_t>> blastCleared;
  for (const auto &ed : edits) {
    if (ed.newKind == 0u && ed.oldKind != 0u) {
      const m::Cell cc{ed.cell.x, ed.cell.y, ed.cell.z};
      enqueueCellCollapse(c, cc);
      blastCleared.emplace_back(cc, ed.oldKind);
    }
  }
  if (!blastCleared.empty())
    triggerUnsupportedDropsAndFalls(c, profile, nullptr, blastCleared);
  return edits.size();
}

unsigned teardownOwnerTotemEffects(cs::Continuation &c, const Profile &profile,
                                   unsigned owner) {
  // Exact Chaos.exe 0x0049e170 -> 0x00490260 (EffectManager::TeardownOwnerTotems):
  // Collapse all active totem pillars (65/69/70/91/92) owned by `owner`, clearing
  // their terrain tiles and deactivating the effects.
  if (!c.native.wizards)
    return 0u;
  unsigned collapsed = 0u;
  for (auto &ef : c.native.wizards->effects) {
    if (!ef.active || !ef.extended)
      continue;
    if (ef.extended->owner != owner)
      continue;
    const bool isTotemSpell =
        ef.extended->kind == cs::NativeExtendedEffectKind::totem ||
        ef.spell == 65u || ef.spell == 69u || ef.spell == 70u ||
        ef.spell == 91u || ef.spell == 92u;
    if (!isTotemSpell)
      continue;
    setTotemColumnBlocked(c, profile, ef.extended->aim, false, ef.spell);
    ef.active = false;
    ef.extended.reset();
    ++collapsed;
  }
  return collapsed;
}

bool enqueueCellCollapse(cs::Continuation &c, cs::model::Cell cell) {
  // Exact Chaos.exe 0x0046f4e4..0x0046f5b9 (CollapseManager::TriggerCellCollapse):
  // Deduplicated persistent deque append (returns false if cell already queued).
  if (!c.native.collapseDeque.empty()) {
    for (const auto &existing : c.native.collapseDeque) {
      if (existing == cell)
        return false;
    }
  }
  c.native.collapseDeque.push_back(cell);
  return true;
}

void triggerUnsupportedDropsAndFalls(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands *commands,
    const std::vector<std::pair<cs::model::Cell, std::uint16_t>> &clearedWithOldKind) {
  // Exact Chaos.exe 0x004ec8b0 (MapCell::TriggerUnsupportedDropsAndFalls):
  // - G01 (0x004ec8e7): inspect z+1 iff oldTile.classification_94 == 0x10 && z+1 < mapZ, else z.
  // - G02 (0x004ec918): record 2x2 overlapping occupant check (cell.flags & 0x2000 or width == 2).
  // - G03 (0x004ec94e): convert static WorldObjects on target cell to EffectType 0x3d.
  // - G04..G06 (0x004ec98c..0x004eca53): check creature support (geom.ground) -> StartFall (beh 16).
  // - G07..G08 (0x004eca69..0x004eca9c): arm gravity (+0x222) on attached effects {14,15,25,26,85}.
  if (clearedWithOldKind.empty())
    return;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool wrapToroidal = profile.navigationSeal.empty();

  struct TargetLayerCell {
    m::Cell cell;
    bool scan2x2 = false;
  };
  std::vector<TargetLayerCell> targets;
  targets.reserve(clearedWithOldKind.size());
  for (const auto &[cc, oldKind] : clearedWithOldKind) {
    const bool isFullSolid10 =
        oldKind != 0u && oldKind < profile.native.terrain.size() &&
        profile.native.terrain[oldKind].classification_94 == 0x10;
    const int targetZ = (isFullSolid10 && cc.z + 1 < dims.z) ? (cc.z + 1) : cc.z;
    if (targetZ < 0 || targetZ >= dims.z)
      continue;
    bool has2x2Flag = false;
    const std::size_t tIdx =
        (std::size_t(targetZ) * std::size_t(dims.y) + std::size_t(cc.y)) *
            std::size_t(dims.x) +
        std::size_t(cc.x);
    if (tIdx < c.native.cells.size())
      has2x2Flag = (c.native.cells[tIdx].flags & 0x2000u) != 0u;
    targets.push_back({{cc.x, cc.y, targetZ}, has2x2Flag});
  }

  // G03 (0x004ec94e): convert unsupported static WorldObjects on target cells to EffectType 0x3d.
  if (!c.native.worldObjects.empty() && c.native.wizards) {
    auto &ws = *c.native.wizards;
    auto cellSolidAt = [&](int x, int y, int z) -> bool {
      if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
        return false;
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
          std::size_t(x);
      return idx < c.native.cells.size() && c.native.cells[idx].kind != 0u;
    };
    for (auto &obj : c.native.worldObjects) {
      if (!obj.active)
        continue;
      const bool onTarget = std::any_of(
          targets.begin(), targets.end(),
          [&](const TargetLayerCell &t) { return obj.position == t.cell; });
      if (!onTarget)
        continue;
      if (obj.position.z <= 0 ||
          cellSolidAt(obj.position.x, obj.position.y, obj.position.z) ||
          cellSolidAt(obj.position.x, obj.position.y, obj.position.z - 1)) {
        continue;
      }
      // Reuse existing inactive slot without reallocating ws.effects during active ticks.
      std::size_t chosen = ws.effects.size();
      for (std::size_t slot = 0u; slot < ws.effects.size(); ++slot) {
        if (!ws.effects[slot].active) {
          chosen = slot;
          break;
        }
      }
      const bool hasSlot = chosen < ws.effects.size();
      game::Pe32WorldObjectFallSource src{};
      src.cell = {obj.position.x, obj.position.y, obj.position.z};
      src.objectTypeId = static_cast<std::int32_t>(obj.objectType);
      src.payload6a = static_cast<std::int32_t>(obj.id);
      src.payload6e = static_cast<std::int32_t>(obj.category);
      src.payload72 = static_cast<std::int32_t>(obj.magnitude);
      src.payload76 = static_cast<std::int32_t>(obj.spellGrant);
      const auto params = game::pe32ConvertWorldObjectToFallingEffect3D(src, hasSlot);
      if (!params.spawned)
        break;
      auto &e = ws.effects[chosen];
      const unsigned prevGen = e.generation;
      e = {};
      e.generation = prevGen + 1u;
      if (e.generation == 0u)
        e.generation = 1u;
      e.active = true;
      e.spell = 38u;
      e.movement.candidate = reconstruction::NoCreature;
      e.placement.active = true;
      e.placement.units = {
          static_cast<std::uint32_t>(std::max(0, params.startSubcell.x)),
          static_cast<std::uint32_t>(std::max(0, params.startSubcell.y)),
          static_cast<std::uint32_t>(std::max(0, params.startSubcell.z)),
      };
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.resolved = true;
      ex.source = UINT32_MAX;
      ex.target = UINT32_MAX;
      ex.owner = 0u;
      ex.origin = obj.position;
      ex.aim = obj.position;
      ex.radius = 1u;
      ex.hopsRemaining = params.effectType;
      ex.damage = params.payload6a;
      ex.strength = params.startSubcell.z;
      ex.appliedCount = 0u;
      ex.pulseCounter = 0u;
      ex.pulseInterval = 1u;
      ex.remainingTicks = 256u;
      e.extended = std::move(ex);
      if (params.destroySourceObject)
        obj.active = false;
    }
  }

  // G02 / G04..G06 (0x004ec918..0x004eca5c): single-cell and 2x2 overlapping actor fall check.
  if (commands != nullptr) {
    cs::NativeCreatureGeometry geom(c, profile.native);
    for (auto &a : c.world.creatures) {
      if (!living(a) || a.ai.flying || a.ai.motion || a.ai.behavior == 16u ||
          a.ai.type == 27u)
        continue;
      const int span = std::max(1, int(a.width));
      bool affected = false;
      for (const auto &t : targets) {
        if (a.ai.position.z != t.cell.z)
          continue;
        if (a.ai.position.x == t.cell.x && a.ai.position.y == t.cell.y) {
          affected = true;
          break;
        }
        // 2x2 overlapping-footprint pass (G02: 0x004ec918 -> 0x004ecac4).
        if (span > 1 || t.scan2x2) {
          for (int dy = 0; dy < span && !affected; ++dy) {
            for (int dx = 0; dx < span && !affected; ++dx) {
              const int fx = wrapToroidal
                                 ? wrapCoord(a.ai.position.x + dx, dims.x)
                                 : std::clamp(a.ai.position.x + dx, 0, dims.x - 1);
              const int fy = wrapToroidal
                                 ? wrapCoord(a.ai.position.y + dy, dims.y)
                                 : std::clamp(a.ai.position.y + dy, 0, dims.y - 1);
              if (fx == t.cell.x && fy == t.cell.y)
                affected = true;
            }
          }
          if (affected)
            break;
        }
      }
      if (!affected || geom.ground(a, a.ai.position))
        continue;
      if (a.ai.slot < c.movement.size())
        c.movement[a.ai.slot].landingKind = unsigned(std::max(0, a.ai.position.z));
      a.ai.marker = 0u;
      a.blockDE3 = 0u;
      if (a.ai.slot < c.execution.size()) {
        c.execution[a.ai.slot].block962 = 0u;
        c.execution[a.ai.slot].block963 = 0u;
      }
      a.ai.readiness = 0u;
      if (a.ai.engaged && a.ai.action == 10u && a.ai.target >= 0 &&
          unsigned(a.ai.target) < c.world.creatures.size()) {
        auto &opp = c.world.creatures[unsigned(a.ai.target)];
        a.ai.engaged = 0u;
        if (opp.ai.incoming > 0u)
          --opp.ai.incoming;
      }
      commands->transition(a, 16u);
    }
  }

  // G07 / G08 (0x004eca69..0x004ecab6): arm gravity (+0x222) on attached effects of types
  // {14 (Fire/58), 15, 25, 26 (Gooey Blob/33), 85} via pe32SetEffectGravityArmed222.
  if (c.native.wizards) {
    for (auto &ef : c.native.wizards->effects) {
      if (!ef.active || !ef.extended)
        continue;
      auto &ex = *ef.extended;
      std::uint32_t pe32Type = ef.placement.type;
      if (pe32Type == 0u) {
        if (ef.spell == 58u)
          pe32Type = 14u; // 0x0e Fire
        else if (ef.spell == 33u)
          pe32Type = 26u; // 0x1a Gooey Blob
      }
      const bool gravityEligible =
          (pe32Type == 14u || pe32Type == 15u || pe32Type == 25u ||
           pe32Type == 26u || pe32Type == 85u);
      if (!gravityEligible)
        continue;
      const bool onTarget = std::any_of(
          targets.begin(), targets.end(),
          [&](const TargetLayerCell &t) { return ex.aim == t.cell; });
      if (!onTarget)
        continue;
      game::Pe32EffectPoolSlotMeta meta{};
      meta.active = true;
      meta.effectType = pe32Type;
      meta.gravityArmed222 = static_cast<std::int32_t>(ef.placement.parameters[26]);
      meta.fallSpeed226 = static_cast<std::int32_t>(ef.placement.parameters[27]);
      game::pe32SetEffectGravityArmed222(meta, 1);
      ef.placement.parameters[26] = static_cast<std::uint32_t>(meta.gravityArmed222);
      ef.placement.parameters[27] = static_cast<std::uint32_t>(meta.fallSpeed226);
    }
  }
}

std::size_t drainPendingTerrainCollapses(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands *commands) {
  if (c.native.collapseDeque.empty())
    return 0u;
  const auto dims = c.world.dimensions;
  std::vector<game::Pe32IntVec3> removedVec;
  removedVec.reserve(c.native.collapseDeque.size());
  for (const auto &rc : c.native.collapseDeque)
    removedVec.push_back({rc.x, rc.y, rc.z});
  c.native.collapseDeque.clear();

  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty())
    return 0u;
  auto cellKindAt = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> std::uint16_t {
    const std::size_t idx =
        (static_cast<std::size_t>(z) * static_cast<std::size_t>(dims.y) +
         static_cast<std::size_t>(y)) *
            static_cast<std::size_t>(dims.x) +
        static_cast<std::size_t>(x);
    return idx < c.native.cells.size() ? c.native.cells[idx].kind : 0u;
  };
  auto blockMaskAt = [&](std::uint16_t kind) -> const game::Pe32VoxelMask32 * {
    if (kind == 0u || kind >= profile.native.terrain.size())
      return nullptr;
    return reinterpret_cast<const game::Pe32VoxelMask32 *>(
        profile.native.terrain[kind].unknown_00.data());
  };
  auto isAnchored = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> bool {
    if (z == 0)
      return true;
    const std::size_t idx =
        (static_cast<std::size_t>(z) * static_cast<std::size_t>(dims.y) +
         static_cast<std::size_t>(y)) *
            static_cast<std::size_t>(dims.x) +
        static_cast<std::size_t>(x);
    if (idx >= c.native.cells.size())
      return true;
    const auto &cell = c.native.cells[idx];
    if ((cell.flags & 0x4000u) != 0u)
      return true;
    if (cell.kind < profile.native.terrain.size()) {
      std::uint32_t prop9c = 0u;
      std::memcpy(&prop9c,
                  profile.native.terrain[cell.kind].unknown_98.data() + 4,
                  sizeof(prop9c));
      if (prop9c == 0xffu)
        return true;
    }
    return false;
  };
  const auto floatingCells = game::pe32FindFloatingTerrainCollapse(
      removedVec, dims.x, dims.y, dims.z, cellKindAt, blockMaskAt, isAnchored);
  if (floatingCells.empty())
    return 0u;

  const std::uint16_t flagMask =
      static_cast<std::uint16_t>(0x4000u | game::kPe32DoorTileFlagUnlocked |
                                 game::kPe32DoorTileFlagLocked |
                                 game::kPe32MapCellFlagAnimated);
  std::vector<cs::NativeTerrainEdit> floatingEdits;
  std::vector<std::pair<m::Cell, std::uint16_t>> collapsedTiles;
  floatingEdits.reserve(floatingCells.size());
  collapsedTiles.reserve(floatingCells.size());
  for (const auto &fc : floatingCells) {
    const m::Cell tc{fc.x, fc.y, fc.z};
    const std::uint16_t oldKind = cellKindAt(fc.x, fc.y, fc.z);
    if (oldKind == 0u)
      continue;
    floatingEdits.push_back({tc, 0u, flagMask, 0u});
    collapsedTiles.emplace_back(tc, oldKind);
  }
  if (floatingEdits.empty())
    return 0u;
  if (c.native.regionalMaintenance && c.native.route.useRegions) {
    // Exact Chaos.exe 0x004eb8a0 (TerrainCell::ResetToEmpty): route cleared
    // collapse tiles through resetNativeTerrainCells (animated unlink, flag/link masks,
    // mist/effect/object emptiness check for links bit 0x0080, and regional repair enqueue).
    std::vector<m::Cell> resetPositions;
    resetPositions.reserve(floatingEdits.size());
    for (const auto &ed : floatingEdits)
      resetPositions.push_back(ed.position);
    cs::resetNativeTerrainCells(c, profile.native, resetPositions);
  } else {
    cs::NativeCreatureGeometry geom(c, profile.native);
    for (const auto &ed : floatingEdits) {
      const std::size_t idx =
          (std::size_t(ed.position.z) * std::size_t(dims.y) + std::size_t(ed.position.y)) *
              std::size_t(dims.x) +
          std::size_t(ed.position.x);
      if (idx < c.native.cells.size()) {
        c.native.cells[idx].kind = 0u;
        c.native.cells[idx].flags &= static_cast<std::uint16_t>(~ed.flagsMask);
        ++c.native.cellEpoch;
        geom.syncEditedCell(idx);
      }
    }
  }

  // Spawn EffectType 0x17 falling collapsed block effects for each collapsed tile.
  if (c.native.wizards) {
    auto &ws = *c.native.wizards;
    const std::size_t maxSlots = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
    for (const auto &[tc, oldKind] : collapsedTiles) {
      unsigned collapseWeight = 0u;
      if (oldKind < profile.native.terrain.size()) {
        const auto *raw = reinterpret_cast<const std::uint8_t *>(
            &profile.native.terrain[oldKind]);
        std::uint32_t h = 0u;
        std::memcpy(&h, raw + 0x80, 4);
        const unsigned layers = std::min<unsigned>(h << 2, 16u);
        for (unsigned bi = 0u; bi < layers * 8u; ++bi) {
          unsigned byteVal = raw[bi];
          while (byteVal != 0u) {
            collapseWeight += byteVal & 1u;
            byteVal >>= 1u;
          }
        }
      }
      std::size_t chosen = ws.effects.size();
      for (std::size_t slot = 0u; slot < ws.effects.size(); ++slot) {
        if (!ws.effects[slot].active) {
          chosen = slot;
          break;
        }
      }
      if (chosen == ws.effects.size() && ws.effects.size() < maxSlots)
        ws.effects.emplace_back();
      if (chosen >= ws.effects.size())
        break;
      auto &ef = ws.effects[chosen];
      const unsigned prevGen = ef.generation;
      ef = {};
      ef.generation = prevGen + 1u;
      if (ef.generation == 0u)
        ef.generation = 1u;
      ef.active = true;
      ef.spell = 38u;
      ef.movement.candidate = reconstruction::NoCreature;
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.resolved = true;
      ex.source = UINT32_MAX;
      ex.target = UINT32_MAX;
      ex.owner = 0u;
      ex.origin = tc;
      ex.aim = tc;
      ex.radius = 0x17u;
      ex.damage = static_cast<int>(collapseWeight);
      ex.strength = tc.z * 16;
      ex.appliedCount = 0u;
      ex.pulseCounter = 0u;
      ex.pulseInterval = 1u;
      ex.remainingTicks = 256u;
      ef.extended = std::move(ex);
    }
  }

  triggerUnsupportedDropsAndFalls(c, profile, commands, collapsedTiles);
  return collapsedTiles.size();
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


void advanceExtendedTargetedBuffs(cs::Continuation &c, const Profile &profile,
                                  m::OwnedCreatureCommands &commands,
                                  const cs::NativeConsequences &fx) {
  if (!c.native.wizards)
    return;
  for (unsigned i = 0; i < c.native.wizards->effects.size(); ++i) {
    auto &s = *c.native.wizards;
    auto &e = s.effects[i];
    if (!e.active || !e.extended)
      continue;
    const auto &desc = pe32SpellDescriptor(e.spell);
    if (e.extended->kind == cs::NativeExtendedEffectKind::targetedBuff) {
      tickTargetedExtendedEffect(c, profile, commands, fx, s, desc, e);
    } else if (e.extended->kind == cs::NativeExtendedEffectKind::castDelivery &&
               desc.category == cs::NativeSpellCategory::specialSummon) {
      tickCastDeliveryEffect(c, profile, commands, fx, s, desc, i, e);
    }
  }
}

namespace {

std::optional<SparseType3ProjectilePool> buildAreaProjectilePool(cs::Continuation &c) {
  const bool hasProj = std::any_of(
      c.native.wizards->effects.begin(), c.native.wizards->effects.end(),
      [](const auto &e) {
        return e.active && e.extended &&
               e.extended->kind == cs::NativeExtendedEffectKind::areaProjectile;
      });
  std::optional<SparseType3ProjectilePool> pool;
  if (!hasProj)
    return pool;

  const auto &sInit = *c.native.wizards;
  pool.emplace(c, sInit.effectCapacity);
  for (unsigned i = 0; i < sInit.effects.size(); ++i) {
    if (sInit.effects[i].active && sInit.effects[i].extended &&
        sInit.effects[i].extended->kind == cs::NativeExtendedEffectKind::areaProjectile) {
      pool->addSlot(i, sInit.effects[i].placement, c);
    }
  }
  return pool;
}

void tickLightningEffect(cs::Continuation &c, const Profile &profile,
                         const cs::NativeConsequences &fx, cs::NativeWizardState &s,
                         const Pe32SpellDescriptor &desc, cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  bool morphed = false;
  if (const auto tickFn = lightningTickTable()[kindIdx(desc.kind)])
    morphed = tickFn(c, profile, fx, s, e);
  if (morphed)
    return;
  if (ex.remainingTicks <= 1) {
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

bool hasOverlappingFireOrBlobAt(const cs::NativeWizardState &s,
                                const cs::NativeWizardEffect &self, m::Cell aim, int sliceZ) {
  for (const auto &other : s.effects) {
    if (&other == &self || !other.active || !other.extended)
      continue;
    if (other.spell == 58u && other.extended->hopsRemaining == 64u) {
      for (const auto &tc : other.extended->trailCells) {
        if (tc.x == aim.x && tc.y == aim.y && tc.z == sliceZ)
          return true;
      }
    } else if ((other.spell == 58u || other.spell == 33u) &&
               other.extended->aim.x == aim.x && other.extended->aim.y == aim.y &&
               other.extended->aim.z == sliceZ) {
      return true;
    }
  }
  return false;
}

void cancelOverlappingFireAndBlobAt(cs::Continuation &c, cs::NativeWizardState &s,
                                    const cs::NativeWizardEffect &self, m::Cell aim, int sliceZ) {
  const auto dims = c.world.dimensions;
  for (auto &other : s.effects) {
    if (&other == &self || !other.active || !other.extended)
      continue;
    if (other.spell == 58u && other.extended->hopsRemaining == 64u) {
      auto &oex = *other.extended;
      std::size_t writeIdx = 0u;
      for (std::size_t k = 0u; k < oex.trailCells.size(); ++k) {
        const auto &tc = oex.trailCells[k];
        if (tc.x == aim.x && tc.y == aim.y && tc.z == sliceZ) {
          for (int dz = 0; dz <= 1; ++dz) {
            const int tz = tc.z + dz;
            if (tc.x >= 0 && tc.x < dims.x && tc.y >= 0 && tc.y < dims.y && tz >= 0 &&
                tz < dims.z) {
              const std::size_t idx =
                  (std::size_t(tz) * std::size_t(dims.y) + std::size_t(tc.y)) *
                      std::size_t(dims.x) +
                  std::size_t(tc.x);
              if (idx < c.native.cells.size())
                c.native.cells[idx].flags &= ~0x10u;
            }
          }
          continue;
        }
        if (writeIdx != k) {
          oex.trailCells[writeIdx] = tc;
          if (writeIdx < other.placement.parameters.size() &&
              k < other.placement.parameters.size()) {
            other.placement.parameters[writeIdx] = other.placement.parameters[k];
          }
        }
        ++writeIdx;
      }
      oex.trailCells.resize(writeIdx);
    } else if ((other.spell == 58u || other.spell == 33u) &&
               other.extended->aim.x == aim.x && other.extended->aim.y == aim.y &&
               other.extended->aim.z == sliceZ) {
      other.active = false;
      other.extended.reset();
    }
  }
}

void applyTotemWarmupTileWrite(cs::Continuation &c, const Profile &profile, m::Cell aim,
                               int sliceZ, std::uint16_t writtenTileId) {
  const auto dims = c.world.dimensions;
  if (sliceZ < 0 || sliceZ >= dims.z || aim.x < 0 || aim.x >= dims.x || aim.y < 0 ||
      aim.y >= dims.y || c.native.cells.empty()) {
    return;
  }
  const std::size_t sIdx =
      (std::size_t(sliceZ) * std::size_t(dims.y) + std::size_t(aim.y)) * std::size_t(dims.x) +
      std::size_t(aim.x);
  if (sIdx >= c.native.cells.size())
    return;
  c.native.cells[sIdx].flags |= 0x4000u;
  c.native.cells[sIdx].links =
      static_cast<std::uint16_t>((c.native.cells[sIdx].links & 0xfffcu) | 0x0200u);
  if (writtenTileId < profile.native.terrain.size())
    c.native.cells[sIdx].kind = writtenTileId;
  ++c.native.cellEpoch;
  cs::NativeCreatureGeometry geom(c, profile.native);
  geom.syncEditedCell(sIdx);
}

// Exact Chaos.exe 0x0048fdd0 Effect::TickTotemWarmup (GAP-1K-11):
// Step rising totem slices via pe32StepTotemWarmupSlice during warmup;
// abort if a rising slice is obstructed by a creature or world object,
// cancel overlapping Fire/Blob, and emit kPe32SoundTotemRise on slice 1.
// Returns true if the totem was aborted and deactivated.
bool stepTotemWarmup(cs::Continuation &c, const Profile &profile, cs::NativeWizardState &s,
                     const Pe32SpellDescriptor &desc, cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (ex.appliedCount != 0u || ex.pulseCounter == 0u || !s.economy.originalRules)
    return false;
  const auto spec = game::pe32TotemPillarSpec(e.spell);
  if (!spec.valid)
    return false;
  const int sliceIdx =
      int(desc.warmupTicks > ex.pulseCounter ? (desc.warmupTicks - ex.pulseCounter) : 0u);
  if (sliceIdx < 0 || sliceIdx >= spec.pillarHeight)
    return false;

  const int sliceZ = ex.aim.z + sliceIdx;
  bool hasCreature = false;
  for (const auto &a : c.world.creatures) {
    if (living(a) && a.ai.position.x == ex.aim.x && a.ai.position.y == ex.aim.y &&
        a.ai.position.z == sliceZ) {
      hasCreature = true;
      break;
    }
  }
  bool hasItem = false;
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active && obj.position.x == ex.aim.x && obj.position.y == ex.aim.y &&
        obj.position.z == sliceZ) {
      hasItem = true;
      break;
    }
  }
  const bool hasFireOrBlob = hasOverlappingFireOrBlobAt(s, e, ex.aim, sliceZ);
  const auto res =
      game::pe32StepTotemWarmupSlice(e.spell, sliceIdx, hasItem, hasCreature, hasFireOrBlob);
  if (res.aborted) {
    // Exact Chaos.exe 0x0048d87b -> 0x0049a4a0 (G07): refund mana and
    // destroy the disrupted totem warmup effect.
    const int refundCost = spellManaCost(s, e.spell);
    if (refundCost > 0)
      addWizardMana(s, ex.source, unsigned(refundCost) * 256u);
    setTotemColumnBlocked(c, profile, ex.aim, false, e.spell);
    e.active = false;
    e.extended.reset();
    return true;
  }
  if (res.cancelFireAndBlob)
    cancelOverlappingFireAndBlobAt(c, s, e, ex.aim, sliceZ);
  if (res.playRiseSound) {
    SimulationAudioCue cue;
    cue.tick = c.native.tick;
    cue.kind = SimulationCueKind::artifactAudio;
    cue.spellOrCueId = res.soundId;
    cue.actorSlot = ex.source;
    cue.position = ex.aim;
    recordSimulationCue(c, cue);
  }
  applyTotemWarmupTileWrite(c, profile, ex.aim, sliceZ, res.writtenTileId);
  return false;
}

void tickTotemEffect(cs::Continuation &c, const Profile &profile,
                     m::OwnedCreatureCommands &commands, const cs::NativeConsequences &fx,
                     cs::NativeWizardState &s, const Pe32SpellDescriptor &desc,
                     cs::NativeWizardEffect &e) {
  if (stepTotemWarmup(c, profile, s, desc, e))
    return;
  auto &ex = *e.extended;
  if (ex.appliedCount == 0u && ex.pulseCounter == 0u)
    setTotemColumnBlocked(c, profile, ex.aim, true, e.spell);
  if (ex.pulseCounter == 0) {
    const unsigned beforeApplied = ex.appliedCount;
    ZoneTickContext zctx{c, profile, commands, fx, s, desc, ex};
    if (const auto pulseFn = totemPulseTable()[kindIdx(desc.kind)])
      pulseFn(zctx);
    // Exact Chaos.exe 0x00491100 (Guardian) & 0x00491481 (Totem of Life):
    // only reload cooldown when a target was found; Fear/Lorelei always reload.
    const bool targetGatedCooldown = (desc.kind == Pe32SpellHandlerKind::guardian ||
                                      desc.kind == Pe32SpellHandlerKind::totemOfLife);
    if (!targetGatedCooldown) {
      ++ex.appliedCount;
      // Exact Chaos.exe 0x004908a0 (1-2KB #21 G01): Totem of Fear (91) and
      // Lorelei (92) step rolling creature batches every tick under originalRules.
      ex.pulseCounter = s.economy.originalRules ? 0u : ex.pulseInterval;
    } else if (ex.appliedCount > beforeApplied) {
      ex.pulseCounter = ex.pulseInterval;
    }
  } else {
    --ex.pulseCounter;
  }
  if (ex.remainingTicks <= 1) {
    setTotemColumnBlocked(c, profile, ex.aim, false, e.spell);
    increment(s.expirations);
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

void tickTerrainEditEffect(cs::Continuation &c, const Profile &profile,
                           const cs::NativeConsequences &fx, const Pe32SpellDescriptor &desc,
                           unsigned slotIdx) {
  auto &e = c.native.wizards->effects[slotIdx];
  auto &ex = *e.extended;
  if (ex.resolved && ex.radius == 0x17u) {
    stepFallingTerrainCollapse(c, profile, fx, e);
    return;
  }
  if (ex.resolved && ex.hopsRemaining == game::kPe32EffectTypeFallingWorldObject) {
    stepFallingWorldObject(c, profile, e);
    return;
  }
  if (!ex.resolved) {
    if (ex.pulseCounter > 0u) {
      --ex.pulseCounter;
    } else if (const auto editFn = terrainEditTable()[kindIdx(desc.kind)]) {
      editFn(c, profile, fx, slotIdx);
    } else {
      ++ex.appliedCount;
      ex.resolved = true;
    }
  }
  // Re-acquire after potential editNativeTerrain move-assignment of c.
  auto &eAfter = c.native.wizards->effects[slotIdx];
  if (eAfter.extended) {
    if (eAfter.extended->remainingTicks <= 1) {
      eAfter.active = false;
      eAfter.extended.reset();
    } else {
      --eAfter.extended->remainingTicks;
    }
  }
}

} // namespace

void advanceExtendedWizardEffects(cs::Continuation &c, const Profile &profile,
                                  m::OwnedCreatureCommands &commands,
                                  const cs::NativeConsequences &fx) {
  // 1. Secondary status timer expirations, Lucifer's Farewell DOT pacing, & alignment drift.
  advanceSecondaryStatusesAndAlignment(c, profile, commands, fx);

  // 2. Build shared collision pool only if any extended projectile is in flight.
  auto pool = buildAreaProjectilePool(c);

  // 3. Tick every active extended effect via data-driven dispatch tables.
  for (unsigned i = 0; i < c.native.wizards->effects.size(); ++i) {
    auto &s = *c.native.wizards;
    auto &e = s.effects[i];
    if (!e.active || !e.extended)
      continue;
    const auto &desc = pe32SpellDescriptor(e.spell);

    switch (e.extended->kind) {
    case cs::NativeExtendedEffectKind::targetedBuff:
      // Ticked after creature projectiles in advanceExtendedTargetedBuffs() so
      // recycled lower-slot creature projectiles resolve before newly allocated
      // ET 0x42 targeted buffs on the same tick.
      break;
    case cs::NativeExtendedEffectKind::targetedDebuff:
      tickTargetedExtendedEffect(c, profile, commands, fx, s, desc, e);
      break;
    case cs::NativeExtendedEffectKind::lightning:
      tickLightningEffect(c, profile, fx, s, desc, e);
      break;
    case cs::NativeExtendedEffectKind::areaProjectile:
      tickAreaProjectileEffect(c, profile, fx, s, desc, i, e, *pool);
      break;
    case cs::NativeExtendedEffectKind::bombardment:
      tickBombardmentEffect(c, profile, fx, s, desc, i, e);
      break;
    case cs::NativeExtendedEffectKind::persistentZone:
      tickPersistentZoneEffect(c, profile, commands, fx, s, desc, i, e);
      break;
    case cs::NativeExtendedEffectKind::totem:
      tickTotemEffect(c, profile, commands, fx, s, desc, e);
      break;
    case cs::NativeExtendedEffectKind::terrainEdit:
      tickTerrainEditEffect(c, profile, fx, desc, i);
      break;
    case cs::NativeExtendedEffectKind::summonThrow:
      // Stepped by WizardFrame::advanceSummonThrows() in wizards.cpp.
      break;
    case cs::NativeExtendedEffectKind::castDelivery:
      if (desc.category == cs::NativeSpellCategory::specialSummon) {
        // Stepped in advanceExtendedTargetedBuffs() after creature projectiles
        // so earlier-slot creature projectiles resolve before newly cast Clone/RaiseDead.
        break;
      }
      tickCastDeliveryEffect(c, profile, commands, fx, s, desc, i, e);
      break;
    default:
      e.active = false;
      e.extended.reset();
      break;
    }
  }
  // Exact Chaos.exe 0x0046f800: drain any pending CollapseManager deque cells across ticks.
  if (!c.native.collapseDeque.empty())
    (void)drainPendingTerrainCollapses(c, profile, &commands);
}

void advancePreCreatureWizardEffects(cs::Continuation &c, const Profile &profile,
                                     m::OwnedCreatureCommands &commands,
                                     const cs::NativeConsequences &fx) {
  if (!c.native.wizards || !c.native.wizards->economy.originalRules)
    return;
  auto &s = *c.native.wizards;
  for (auto &e : s.effects) {
    if (!e.active || !e.extended)
      continue;
    const auto &desc = pe32SpellDescriptor(e.spell);
    if (desc.kind != Pe32SpellHandlerKind::levitate)
      continue;
    auto &ex = *e.extended;
    if (!ex.resolved) {
      // Exact Chaos.exe 0x0048bcd6 -> 0x00522880 -> 0x0050ab30: immediate Creature::Reset
      // on the cast tick (t=6) before counting down the 13-tick platform warmup (+0x7cc).
      if (ex.appliedCount == 0u && ex.pulseCounter > 0u) {
        ex.appliedCount = 1u;
        if (ex.target < c.world.creatures.size() && ex.target < c.maintenance.size()) {
          auto &tgt = c.world.creatures.at(ex.target);
          const auto &mt = c.maintenance.at(ex.target);
          if (living(tgt) && !m::isWizardKind(tgt.ai.kind) && !tgt.block7c &&
              mt.status819 == 0u && tgt.ai.flying == 0u && tgt.flag104 == 0u &&
              tgt.block723 == 0u && mt.status114 == 0u && mt.status8cd == 0 &&
              !isTargetMagicImmune(c, ex.target)) {
            commands.reset(tgt);
            // Exact Chaos.exe 0x005228db (StartLevitate): 2x2 creatures use
            // platform animation sequence base+1 (13 frames vs 14 frames for 1x1).
            if (tgt.width == 2u && ex.pulseCounter > 0u)
              --ex.pulseCounter;
          }
        }
      }
      if (ex.pulseCounter > 0u) {
        --ex.pulseCounter;
      } else {
        applyTargetedStatus(c, profile, commands, fx, s, e.spell, ex);
      }
    }
    if (ex.remainingTicks <= 1u) {
      e.active = false;
      e.extended.reset();
    } else {
      --ex.remainingTicks;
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
    const bool stoppingToCast =
        caster.ai.motion && caster.ai.pending == 1u;
    bool interrupted = false;
    if (!living(caster) || caster.ai.behavior == 8 ||
        (caster.ai.behavior == 2 && !stoppingToCast) ||
        (caster.ai.motion && !stoppingToCast) ||
        caster.block7c || caster.blockDE3 ||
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
    if (stoppingToCast) {
      // Wait for the wizard's already-cancelling micro-step to settle before releasing.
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
