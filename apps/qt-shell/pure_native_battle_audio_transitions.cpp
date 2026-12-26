#include "pure_native_battle_audio.hpp"
#include "pure_native_battle_audio_internal.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::shell {
namespace {

using namespace battle_audio_detail;

bool isAnchorVisibleToPlayer(const BattleAudioSnapshot::ActiveEventAnchor &a) {
  if (!a.valid || a.inDarkness)
    return false;
  if (a.fowVisibility.has_value() && *a.fowVisibility < 0)
    return false;
  return true;
}

} // namespace

void PureNativeBattleAudio::observeTransition(const BattleAudioSnapshot &before,
                                              const BattleAudioSnapshot &after) {
  if (!player_ || !running())
    return;
  player_->reapCompleted();
  syncLoops(after.activeLoopEmitters);

  if (muted_)
    return;

  // Exact Chaos.exe 0x00571310 PlaySound3D: pass 0 extra base attenuation on standard 3D
  // cues so distance attenuation runs cleanly from 0 mB (at camera center) to -5000 mB
  // at MaxSoundDistance (60 tiles) without prematurely truncating distant sounds.
  auto makeEmitter = [](const BattleAudioSnapshot::ActiveEventAnchor &a,
                        std::int32_t baseAtten) -> mnm::audio::SpatialEmitter2D {
    return {a.x, a.y, a.inDarkness, baseAtten, a.fowVisibility};
  };

  // Outcome transition takes priority: stop loops and play ONLY the authentic death voice
  // of whichever wizard/creature actually died on this tick (no spurious Ewiz die 1102 on
  // portal-exit victory and no non-retail Campaniform Bell 745 or double-495 on defeat).
  if (before.result == mnm::scene::BattleResult::playing &&
      after.result != mnm::scene::BattleResult::playing) {
    clearLoops();
    const bool enemyWizDied = before.enemyWizardAlive && !after.enemyWizardAlive;
    const bool playerWizDied = before.playerWizardAlive && !after.playerWizardAlive;
    if (enemyWizDied) {
      const auto deathId = mnm::audio::pe32SpeciesDeathSoundId(
          before.enemyWizardSpecies,
          static_cast<mnm::audio::WizardVoiceStage>(before.enemyWizardVoice));
      bool played = false;
      if (before.enemyWizardPos.valid) {
        played = deathId
                     ? playSoundIdAt(*deathId, makeEmitter(before.enemyWizardPos, 0),
                                     mnm::audio::AudioChannel::creatures, 50u)
                     : playSpeciesAt(0u, mnm::audio::SpeciesSoundAction::death,
                                     makeEmitter(before.enemyWizardPos, 0), true);
      }
      if (!played) {
        if (deathId)
          playPe32SoundId(*deathId, 0, 50u, mnm::audio::AudioChannel::creatures);
        else
          playSystem(mnm::audio::SystemSoundCue::enemyWizardDeath, 0);
      }
    } else if (playerWizDied) {
      const auto deathId = mnm::audio::pe32SpeciesDeathSoundId(
          before.playerWizardSpecies,
          static_cast<mnm::audio::WizardVoiceStage>(before.playerWizardVoice));
      bool played = false;
      if (before.playerWizardPos.valid) {
        played = deathId
                     ? playSoundIdAt(*deathId, makeEmitter(before.playerWizardPos, 0),
                                     mnm::audio::AudioChannel::creatures, 50u)
                     : playSpeciesAt(0u, mnm::audio::SpeciesSoundAction::death,
                                     makeEmitter(before.playerWizardPos, 0), false);
      }
      if (!played) {
        if (deathId)
          playPe32SoundId(*deathId, 0, 50u, mnm::audio::AudioChannel::creatures);
        else
          playSystem(mnm::audio::SystemSoundCue::friendlyWizardDeath, 0);
      }
    } else if (after.result == mnm::scene::BattleResult::defeat && after.deaths > before.deaths) {
      // KeyCharacter ally death defeat: play the fallen ally's authentic species death sound.
      for (std::uint32_t sp = 1; sp < before.aliveBySpecies.size(); ++sp) {
        if (before.aliveBySpecies[sp] > after.aliveBySpecies[sp]) {
          const auto &pos = before.lastSpeciesPos[sp];
          if (pos.valid)
            playSpeciesAt(sp, mnm::audio::SpeciesSoundAction::death, makeEmitter(pos, 0), false);
          else
            playSpecies(sp, mnm::audio::SpeciesSoundAction::death, false, 0);
          break;
        }
      }
    }
    return;
  }

  auto hasEffectSpell = [](const BattleAudioSnapshot &snap, std::uint32_t spellId) -> bool {
    return std::any_of(snap.activeExtendedEffects.begin(), snap.activeExtendedEffects.end(),
                       [&](const auto &e) { return e.spellId == spellId; });
  };

  // Species-specific summon acknowledgment when new creature(s) enter play.
  // Do not fall back to an unattenuated global summon cue when a positional
  // summon was already evaluated and culled by FOW or distance.
  if (after.summons > before.summons) {
    bool playedSpeciesAck = false;
    bool handledSpatially = false;
    for (std::uint32_t sp = 1; sp < after.aliveBySpecies.size(); ++sp) {
      if (after.aliveBySpecies[sp] > before.aliveBySpecies[sp]) {
        const auto &pos = after.lastSpeciesPos[sp];
        if (pos.valid) {
          handledSpatially = true;
          if (playSpeciesAt(sp, mnm::audio::SpeciesSoundAction::summonAck,
                            makeEmitter(pos, 0), false)) {
            playedSpeciesAck = true;
            break;
          }
        } else if (playSpecies(sp, mnm::audio::SpeciesSoundAction::summonAck, false, -500)) {
          playedSpeciesAck = true;
          break;
        }
      }
    }
    if (!playedSpeciesAck && !handledSpatially)
      play(BattleAudioCue::summon, -450);
  }
  if (after.interruptions > before.interruptions)
    play(BattleAudioCue::castInterrupt, -400);

  // Per-spell authentic audio for every newly spawned extended or classic wizard effect.
  bool handledExtendedLightning = false;
  bool handledExtendedBombardment = false;
  bool handledExtendedHazard = false;
  bool handledExtendedTotem = false;
  bool handledExtendedProjectileSpawn = false;
  bool handledExtendedProjectileImpact = false;
  std::vector<std::uint32_t> castSpellsPlayed;
  auto markCastPlayed = [&](std::uint32_t spellId) {
    if (spellId > 0u &&
        std::find(castSpellsPlayed.begin(), castSpellsPlayed.end(), spellId) ==
            castSpellsPlayed.end()) {
      castSpellsPlayed.push_back(spellId);
    }
  };
  auto wasCastPlayed = [&](std::uint32_t spellId) {
    return std::find(castSpellsPlayed.begin(), castSpellsPlayed.end(), spellId) !=
           castSpellsPlayed.end();
  };
  for (const auto &eff : after.activeExtendedEffects) {
    const auto prevIt = std::find_if(
        before.activeExtendedEffects.begin(), before.activeExtendedEffects.end(),
        [&](const auto &prev) {
          return prev.slot == eff.slot && prev.generation == eff.generation;
        });
    if (prevIt != before.activeExtendedEffects.end()) {
      // Exact Chaos.exe 0x004ff5f2: when a Gooey Blob (33) castDelivery orb lands
      // and activates as persistentZone (GOOEY_BLOBNORM), play 702 ('Gooey blob')
      // alongside the continuous 752 ('Generic blob') ambient loop.
      if (prevIt->kind == mnm::command_session::NativeExtendedEffectKind::castDelivery &&
          eff.kind == mnm::command_session::NativeExtendedEffectKind::persistentZone &&
          eff.spellId == 33u) {
        handledExtendedHazard = true;
        if (eff.emitter.valid) {
          playSpellAt(eff.spellId, mnm::audio::SpellSoundPhase::cast,
                      makeEmitter(eff.emitter, 0));
        } else {
          playSpell(eff.spellId, mnm::audio::SpellSoundPhase::cast, -550);
        }
        markCastPlayed(eff.spellId);
      }
      continue;
    }
    std::int32_t baseAtten = 0;
    switch (eff.kind) {
    case mnm::command_session::NativeExtendedEffectKind::castDelivery:
      // Exact Chaos.exe 0x00495e5e (ET 0x2a Totem of Life bolt -> PlaySound3D 0x2f2 = 754)
      // & 0x00495e09 (ET 0x2e Guardian Totem bolt -> PlaySound3D 0x38e = 910).
      if (eff.placementType == 0x2au || eff.placementType == 0x2eu) {
        const std::int32_t boltSfxId = (eff.placementType == 0x2au) ? 754 : 910;
        if (eff.emitter.valid) {
          playSoundIdAt(boltSfxId, makeEmitter(eff.emitter, 0),
                        mnm::audio::AudioChannel::spells, 80u);
        } else if (player_->playSoundId(boltSfxId, nowMs(), -450, 0, 80u,
                                        mnm::audio::AudioChannel::spells)) {
          recordPlayedEvent(boltSfxId, eff.spellId, -1, -1);
        }
        continue;
      }
      // Exact Chaos.exe 0x00571180 PlaySpellCastSound: THROWCAST / STRAIGHTCAST / AGENT3
      // spell launches emit the PE32 cast sound (e.g. 701 'Generic spell cast') rather
      // than the UI SpellBoxSound (731 Bury, 737 Subversion, 754 Totem, etc.).
      baseAtten = 0;
      if (eff.spellId > 0u && mnm::audio::pe32SpellCastSoundId(eff.spellId).has_value()) {
        if (eff.emitter.valid) {
          playPe32SpellCast(eff.spellId, makeEmitter(eff.emitter, baseAtten), false, 80u);
        } else {
          playPe32SpellCast(eff.spellId, std::nullopt, true, 80u);
        }
        markCastPlayed(eff.spellId);
        continue;
      }
      break;
    case mnm::command_session::NativeExtendedEffectKind::terrainEdit:
      // ET 0x0b (Holy Water) & ET 0x28 (Tangle Seed burst) already emit their
      // authentic artifact sound via SimulationCueKind::artifactAudio on use.
      if (eff.placementType == 0x0bu || eff.placementType == 0x28u)
        continue;
      baseAtten = 0;
      break;
    case mnm::command_session::NativeExtendedEffectKind::lightning:
      handledExtendedLightning = true;
      baseAtten = 0;
      break;
    case mnm::command_session::NativeExtendedEffectKind::bombardment:
      handledExtendedBombardment = true;
      baseAtten = 0;
      break;
    case mnm::command_session::NativeExtendedEffectKind::persistentZone:
      handledExtendedHazard = true;
      baseAtten = 0;
      break;
    case mnm::command_session::NativeExtendedEffectKind::totem:
      handledExtendedTotem = true;
      baseAtten = 0;
      break;
    case mnm::command_session::NativeExtendedEffectKind::areaProjectile:
      handledExtendedProjectileSpawn = true;
      baseAtten = 0;
      break;
    case mnm::command_session::NativeExtendedEffectKind::summonThrow:
      baseAtten = 0;
      if (eff.emitter.valid) {
        playSoundIdAt(701, makeEmitter(eff.emitter, baseAtten), mnm::audio::AudioChannel::spells,
                      80u);
      } else if (player_->playSoundId(701, nowMs(), -450, 0, 80u,
                                      mnm::audio::AudioChannel::spells)) {
        recordPlayedEvent(701, eff.spellId, -1, -1);
      }
      markCastPlayed(eff.spellId);
      continue;
    default:
      baseAtten = 0;
      break;
    }
    if (eff.spellId > 0u) {
      if (mnm::audio::pe32SpellCastSoundId(eff.spellId).has_value()) {
        // Exact Chaos.exe 0x00571180 PlaySpellCastSound: emit authentic 701/749 cast sound
        // rather than UI SpellBoxSound (e.g. 714 Iron Skin, 718 Haste, 748 Excalibur).
        if (eff.emitter.valid) {
          playPe32SpellCast(eff.spellId, makeEmitter(eff.emitter, baseAtten), false, 80u);
        } else {
          playPe32SpellCast(eff.spellId, std::nullopt, true, 80u);
        }
      } else if (eff.emitter.valid) {
        playSpellAt(eff.spellId, mnm::audio::SpellSoundPhase::cast,
                    makeEmitter(eff.emitter, baseAtten));
      } else {
        playSpell(eff.spellId, mnm::audio::SpellSoundPhase::cast, baseAtten);
      }
      markCastPlayed(eff.spellId);
    }
  }

  // Direct simulation-emitted cues from admitCast / applyCureEffect / updateProjectile.
  bool handledCureCue = false;
  bool handledProjectileImpactCue = false;
  bool handledDeathCue = false;
  bool handledExplosionCue = false;
  for (const auto &cue : after.simulationCues) {
    if (cue.seq <= before.simulationCueCursor)
      continue;
    switch (cue.kind) {
    case mnm::encounter::SimulationCueKind::cast: {
      if (cue.spellOrCueId == 0u || wasCastPlayed(cue.spellOrCueId))
        break;
      if (mnm::audio::pe32SpellCastSoundId(cue.spellOrCueId).has_value()) {
        // Exact Chaos.exe 0x00571180 PlaySpellCastSound: covers Cure (41 -> 749),
        // targeted buffs/debuffs (74/83 -> 749, 82/86 -> 701), and summons (1..23 -> 701).
        if (cue.emitter.valid) {
          playPe32SpellCast(cue.spellOrCueId, makeEmitter(cue.emitter, 0), false, 80u);
        } else {
          playPe32SpellCast(cue.spellOrCueId, std::nullopt, true, 80u);
        }
      } else if (cue.emitter.valid) {
        playSpellAt(cue.spellOrCueId, mnm::audio::SpellSoundPhase::cast,
                    makeEmitter(cue.emitter, 0));
      } else {
        playSpell(cue.spellOrCueId, mnm::audio::SpellSoundPhase::cast, -450);
      }
      markCastPlayed(cue.spellOrCueId);
      if (cue.spellOrCueId == kSpellCureId)
        handledCureCue = true;
      break;
    }
    case mnm::encounter::SimulationCueKind::effectCue: {
      if (cue.spellOrCueId == 0x3f3u) {
        if (!cue.emitter.valid || isAnchorVisibleToPlayer(cue.emitter))
          play(BattleAudioCue::castFail, -450);
      } else if (cue.spellOrCueId == 0x2dcu && !handledCureCue &&
                 !wasCastPlayed(kSpellCureId)) {
        if (cue.emitter.valid) {
          playSpellAt(kSpellCureId, mnm::audio::SpellSoundPhase::cast,
                      makeEmitter(cue.emitter, 0));
        } else {
          play(BattleAudioCue::cure, -450);
        }
        handledCureCue = true;
      } else if (cue.spellOrCueId > 0u && cue.spellOrCueId != 754u &&
                 cue.spellOrCueId != 910u) {
        // Direct Stage-2 PE32 spell delivery / impact / summon / lightning / script 3D SFX.
        const auto sfxId = static_cast<std::int32_t>(cue.spellOrCueId);
        if (sfxId == 1013 || sfxId == 1014 || sfxId == 1026)
          handledExplosionCue = true;
        if (cue.emitter.valid) {
          playSoundIdAt(sfxId, makeEmitter(cue.emitter, 0),
                        mnm::audio::AudioChannel::spells, 80u);
        } else if (player_->playSoundId(sfxId, nowMs(), 0, 0, 80u,
                                        mnm::audio::AudioChannel::spells)) {
          recordPlayedEvent(sfxId, cue.auxArg, -1, -1);
        }
      }
      break;
    }
    case mnm::encounter::SimulationCueKind::cureFeedback: {
      if (!handledCureCue && !wasCastPlayed(kSpellCureId)) {
        if (cue.emitter.valid) {
          playSpellAt(kSpellCureId, mnm::audio::SpellSoundPhase::cast,
                      makeEmitter(cue.emitter, 0));
        } else {
          play(BattleAudioCue::cure, -450);
        }
        handledCureCue = true;
      }
      break;
    }
    case mnm::encounter::SimulationCueKind::visibleDamage: {
      if (!handledExtendedProjectileImpact) {
        const std::uint32_t spellId =
            cue.spellOrCueId > 0u ? cue.spellOrCueId : kSpellMagicSphereId;
        if (cue.emitter.valid) {
          playSpellAt(spellId, mnm::audio::SpellSoundPhase::impact,
                      makeEmitter(cue.emitter, 0));
        } else {
          playSpell(spellId, mnm::audio::SpellSoundPhase::impact, -450);
        }
        handledProjectileImpactCue = true;
      }
      break;
    }
    case mnm::encounter::SimulationCueKind::artifactAudio: {
      if (cue.auxArg == 1u) {
        // Activated inventory artifact: play authentic object activation SFX.
        if (cue.emitter.valid) {
          playObjectAt(cue.spellOrCueId, mnm::audio::ObjectSoundAction::activate,
                       makeEmitter(cue.emitter, 0), 60u);
        } else {
          playObject(cue.spellOrCueId, mnm::audio::ObjectSoundAction::activate, -450, 60u);
        }
      } else if (cue.spellOrCueId == 1011u || cue.auxArg == 7u || cue.auxArg == 8u) {
        if (cue.spellOrCueId > 0u &&
            (!cue.emitter.valid || isAnchorVisibleToPlayer(cue.emitter))) {
          playPe32SoundId(static_cast<std::int32_t>(cue.spellOrCueId), -450, 60u);
        }
      } else if (cue.spellOrCueId > 0u) {
        if (cue.emitter.valid) {
          playSoundIdAt(static_cast<std::int32_t>(cue.spellOrCueId),
                        makeEmitter(cue.emitter, 0),
                        mnm::audio::AudioChannel::spells, 50u);
        } else {
          playPe32SoundId(static_cast<std::int32_t>(cue.spellOrCueId), -450, 50u);
        }
      }
      break;
    }
    case mnm::encounter::SimulationCueKind::actionAudio: {
      if (cue.auxArg == 1u) {
        // Exact Chaos.exe 0x00570a90 species taunt/gesture switch (incl. Wraith 350 and
        // dual Champion of Chaos 391 + 398).
        const auto taunts = mnm::audio::pe32SpeciesTauntSoundIds(cue.spellOrCueId);
        for (std::uint8_t i = 0u; i < taunts.count; ++i) {
          if (cue.emitter.valid) {
            playSoundIdAt(taunts.ids[i], makeEmitter(cue.emitter, 0),
                          mnm::audio::AudioChannel::creatures, 40u);
          } else {
            playPe32SoundId(taunts.ids[i], -450, 40u);
          }
        }
      } else if (cue.auxArg == 2u) {
        // Exact Chaos.exe 0x0050e90a / 0x005170e0 -> 0x00570480 melee strike vocalization.
        const auto wizVoice = static_cast<mnm::audio::WizardVoiceStage>(
            cue.actorSlot == 0u
                ? (after.playerWizardAlive ? after.playerWizardVoice : before.playerWizardVoice)
                : (after.enemyWizardAlive ? after.enemyWizardVoice : before.enemyWizardVoice));
        if (const auto strikeId =
                mnm::audio::pe32SpeciesMeleeStrikeSoundId(cue.spellOrCueId, wizVoice)) {
          if (cue.emitter.valid) {
            playSoundIdAt(*strikeId, makeEmitter(cue.emitter, 0),
                          mnm::audio::AudioChannel::creatures, 40u);
          } else {
            playPe32SoundId(*strikeId, -450, 40u);
          }
        }
      } else if (cue.auxArg == 3u) {
        // Exact Chaos.exe 0x0050f71c stun/pain flinch vocalization.
        const auto wizVoice = static_cast<mnm::audio::WizardVoiceStage>(
            cue.actorSlot == 0u
                ? (after.playerWizardAlive ? after.playerWizardVoice : before.playerWizardVoice)
                : (after.enemyWizardAlive ? after.enemyWizardVoice : before.enemyWizardVoice));
        if (const auto flinchId =
                mnm::audio::pe32SpeciesFlinchSoundId(cue.spellOrCueId, wizVoice)) {
          if (cue.emitter.valid) {
            playSoundIdAt(*flinchId, makeEmitter(cue.emitter, 0),
                          mnm::audio::AudioChannel::creatures, 40u);
          } else {
            playPe32SoundId(*flinchId, -450, 40u);
          }
        }
      } else if (cue.auxArg == 4u) {
        // Exact Chaos.exe 0x005705e0 is dead-code/silent in retail; emit nothing.
      } else if (cue.auxArg == 5u) {
        // Exact Chaos.exe 0x00514ab3 / 0x0050cdee / 0x0050f2f7 -> 0x00570bd0 species death sound.
        const auto wizVoice = static_cast<mnm::audio::WizardVoiceStage>(
            cue.actorSlot == 0u
                ? (after.playerWizardAlive ? after.playerWizardVoice : before.playerWizardVoice)
                : (after.enemyWizardAlive ? after.enemyWizardVoice : before.enemyWizardVoice));
        if (const auto deathId =
                mnm::audio::pe32SpeciesDeathSoundId(cue.spellOrCueId, wizVoice)) {
          handledDeathCue = true;
          if (cue.emitter.valid) {
            playSoundIdAt(*deathId, makeEmitter(cue.emitter, 0),
                          mnm::audio::AudioChannel::creatures, 40u);
          } else {
            playPe32SoundId(*deathId, -450, 40u);
          }
        }
      } else if (cue.auxArg == 0u && cue.spellOrCueId > 0u) {
        // Exact Chaos.exe 0x0050e7a0 / 0x005170e0 event-4 melee SFX (419, 279, 1, 125, 252, 198),
        // 0x0050f090 event-3/6 SFX (54, 192, 515), and portal SFX (1040, 1041, 1042).
        if (cue.emitter.valid) {
          playSoundIdAt(static_cast<std::int32_t>(cue.spellOrCueId),
                        makeEmitter(cue.emitter, 0),
                        mnm::audio::AudioChannel::creatures, 50u);
        } else {
          playPe32SoundId(static_cast<std::int32_t>(cue.spellOrCueId), -450, 50u);
        }
      }
      break;
    }
    case mnm::encounter::SimulationCueKind::projectileFollow:
    case mnm::encounter::SimulationCueKind::visibilityNotice:
      break;
    }
  }
  // Exploding extended projectiles (Fireball 71, Super Fireball 62/89): play 1026 Explode on vanish
  // only when the simulation did not already emit an authentic PE32 explosion cue (1013/1014/1026)
  // on this tick, preventing double-explosion playback.
  for (const auto &prev : before.activeExtendedEffects) {
    const bool stillActive = std::any_of(
        after.activeExtendedEffects.begin(), after.activeExtendedEffects.end(),
        [&](const auto &cur) {
          return cur.slot == prev.slot && cur.generation == prev.generation;
        });
    if (stillActive)
      continue;
    const bool isExplodingProjectile =
        prev.kind == mnm::command_session::NativeExtendedEffectKind::areaProjectile ||
        prev.spellId == 71u || prev.spellId == 62u || prev.spellId == 89u;
    if (!isExplodingProjectile)
      continue;
    handledExtendedProjectileImpact = true;
    if (handledExplosionCue)
      continue;
    const std::uint32_t impactSpell = (prev.spellId > 0u) ? prev.spellId : kSpellFireballId;
    if (prev.emitter.valid) {
      playSpellAt(impactSpell, mnm::audio::SpellSoundPhase::impact,
                  makeEmitter(prev.emitter, 0));
    } else {
      playSpell(impactSpell, mnm::audio::SpellSoundPhase::impact, -450);
    }
  }

  // Legacy counter-based fallbacks when callers did not populate activeExtendedEffects.
  if (after.terrainEdits > before.terrainEdits &&
      !wasCastPlayed(kSpellBuryId) &&
      !hasEffectSpell(before, kSpellBuryId) && !hasEffectSpell(after, kSpellBuryId)) {
    play(BattleAudioCue::bury, -400);
  }
  if (after.dispels > before.dispels &&
      !wasCastPlayed(kSpellDisenchantId) &&
      !hasEffectSpell(before, kSpellDisenchantId) && !hasEffectSpell(after, kSpellDisenchantId)) {
    play(BattleAudioCue::disenchant, -450);
  }
  if (after.teleports > before.teleports && !wasCastPlayed(kSpellTeleportId))
    play(BattleAudioCue::teleport, -450);
  if (after.subversions > before.subversions &&
      !wasCastPlayed(kSpellSubversionId) &&
      !hasEffectSpell(before, kSpellSubversionId) && !hasEffectSpell(after, kSpellSubversionId)) {
    play(BattleAudioCue::subversion, -450);
  }
  if (!handledExtendedLightning && after.activeExtendedEffects.empty() &&
      after.extendedLightningActive > before.extendedLightningActive) {
    if (after.lastLightningEmitter.valid)
      playSpellAt(kSpellLightningId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastLightningEmitter, -450));
    else
      play(BattleAudioCue::lightning, -450);
  }
  if (!handledExtendedBombardment && after.activeExtendedEffects.empty() &&
      after.extendedBombardmentActive > before.extendedBombardmentActive) {
    if (after.lastBombardmentEmitter.valid)
      playSpellAt(kSpellMeteorId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastBombardmentEmitter, -450));
    else
      play(BattleAudioCue::meteor, -450);
  }
  if (!handledExtendedHazard && after.activeExtendedEffects.empty() &&
      after.extendedHazardActive > before.extendedHazardActive) {
    if (after.lastHazardEmitter.valid)
      playSpellAt(kSpellAreaHazardId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastHazardEmitter, -550));
    else
      play(BattleAudioCue::areaHazard, -550);
  }
  if (!handledExtendedTotem && after.activeExtendedEffects.empty() &&
      after.extendedTotemActive > before.extendedTotemActive) {
    if (after.lastTotemEmitter.valid)
      playSpellAt(kSpellTotemId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastTotemEmitter, -500));
    else
      play(BattleAudioCue::totem, -500);
  }
  if (!handledExtendedProjectileSpawn && after.activeExtendedEffects.empty() &&
      after.extendedProjectileActive > before.extendedProjectileActive) {
    if (after.lastFireballEmitter.valid)
      playSpellAt(kSpellFireballId, mnm::audio::SpellSoundPhase::cast,
                  makeEmitter(after.lastFireballEmitter, -500));
    else
      play(BattleAudioCue::fireball, -500);
  } else if (!handledExtendedProjectileImpact && before.activeExtendedEffects.empty() &&
             after.extendedProjectileActive < before.extendedProjectileActive &&
             before.lastFireballEmitter.valid) {
    // Fireball / Super Fireball detonation sound (1026 Explode group).
    playSpellAt(kSpellFireballId, mnm::audio::SpellSoundPhase::impact,
                makeEmitter(before.lastFireballEmitter, -450));
  }

  // Per-object authentic audio for all 123 world objects (OBJECT_0..122), plus creature eat cues.
  unsigned consumedWorldObjects = 0u;
  auto findAdjacentCreature = [&](const BattleAudioSnapshot::ActiveEventAnchor &objPos)
      -> const BattleAudioSnapshot::ActiveCreatureHealth * {
    const BattleAudioSnapshot::ActiveCreatureHealth *best = nullptr;
    float bestDist = 1.75f;
    auto scan = [&](const std::vector<BattleAudioSnapshot::ActiveCreatureHealth> &list) {
      for (const auto &c : list) {
        if (!c.emitter.valid)
          continue;
        const float d = std::hypot(c.emitter.x - objPos.x, c.emitter.y - objPos.y);
        if (d <= bestDist) {
          bestDist = d;
          best = &c;
        }
      }
    };
    scan(after.activeCreatureHealth);
    if (!best)
      scan(before.activeCreatureHealth);
    return best;
  };
  for (const auto &prev : before.activeWorldObjects) {
    const bool stillActive = std::any_of(
        after.activeWorldObjects.begin(), after.activeWorldObjects.end(),
        [&](const auto &cur) { return cur.id == prev.id; });
    if (stillActive)
      continue;
    ++consumedWorldObjects;
    const bool isFood = (prev.objectType <= 6u && prev.objectType != 5u);
    bool handledFoodEat = false;
    if (isFood && prev.emitter.valid) {
      if (const auto *eater = findAdjacentCreature(prev.emitter)) {
        const bool eaterIsEnemyWiz = (eater->speciesId == 0u && eater->owner != after.localOwner);
        const auto eatSid = player_->catalog().speciesSoundId(
            eater->speciesId, mnm::audio::SpeciesSoundAction::eat, eaterIsEnemyWiz);
        // Preserve Wine (object 4) -> Drink (1028) when consumed by creatures without a dedicated eat/drink voice.
        const bool preserveDrink = (prev.objectType == 4u && eatSid == 1027);
        if (eatSid.has_value() && !preserveDrink) {
          playSpeciesAt(eater->speciesId, mnm::audio::SpeciesSoundAction::eat,
                        makeEmitter(prev.emitter, 0), eaterIsEnemyWiz);
          handledFoodEat = true;
        }
      }
    }
    if (!handledFoodEat) {
      if (prev.emitter.valid) {
        playObjectAt(prev.objectType, mnm::audio::ObjectSoundAction::activate,
                     makeEmitter(prev.emitter, 0), 60u);
      } else {
        playObject(prev.objectType, mnm::audio::ObjectSoundAction::activate, -450, 60u);
      }
    }
  }
  const unsigned deltaItems =
      (after.itemsCollected > before.itemsCollected) ? (after.itemsCollected - before.itemsCollected) : 0u;
  const bool legacyWorldObjectDropped =
      before.activeWorldObjects.empty() && after.worldObjectsActive < before.worldObjectsActive;
  if (deltaItems > consumedWorldObjects || legacyWorldObjectDropped)
    play(BattleAudioCue::itemPickup, -500);

  // Creature ranged projectiles + shooter rangedAttack vocalization (including Faun 97 -> 266).
  if (!after.activeCreatureProjectiles.empty()) {
    for (const auto &proj : after.activeCreatureProjectiles) {
      const bool alreadyActive = std::any_of(
          before.activeCreatureProjectiles.begin(), before.activeCreatureProjectiles.end(),
          [&](const auto &prev) {
            return prev.slot == proj.slot && prev.generation == proj.generation;
          });
      if (alreadyActive)
        continue;
      const std::uint32_t spellId =
          (proj.spellId >= 93u && proj.spellId <= 102u) ? proj.spellId : kSpellRangedShotId;
      if (spellId == 97u) {
        // Faun Hypnotic Gaze: play Faun rangedAttack (266 Faun pipes) instead of silent/dog gaze.
        const std::uint32_t sp = proj.hasAttacker ? proj.attackerSpeciesId : 19u;
        const bool isEnemyWiz = (sp == 0u && proj.attackerOwner != 0);
        if (proj.emitter.valid) {
          playSpeciesAt(sp, mnm::audio::SpeciesSoundAction::rangedAttack,
                        makeEmitter(proj.emitter, 0), isEnemyWiz);
        } else {
          playSpecies(sp, mnm::audio::SpeciesSoundAction::rangedAttack, isEnemyWiz, -550);
        }
        continue;
      }
      if (proj.hasAttacker && proj.attackerSpeciesId != 27u) {
        const bool isEnemyWiz = (proj.attackerSpeciesId == 0u && proj.attackerOwner != 0);
        const auto spSid = player_->catalog().speciesSoundId(
            proj.attackerSpeciesId, mnm::audio::SpeciesSoundAction::rangedAttack, isEnemyWiz);
        const auto meleeSid = player_->catalog().speciesSoundId(
            proj.attackerSpeciesId, mnm::audio::SpeciesSoundAction::meleeAttack, isEnemyWiz);
        const auto projSid =
            player_->catalog().spellSoundId(spellId, mnm::audio::SpellSoundPhase::cast);
        // Skip melee-only fallback IDs (e.g. Redcap 51 'Redcap slash', Brownie 211) on ranged throws;
        // Chaos.exe PlaySpellCastSound plays only the projectile cast SFX (e.g. 418 'Generic whoosh').
        if (spSid.has_value() && spSid != projSid && spSid != meleeSid) {
          if (proj.emitter.valid) {
            playSpeciesAt(proj.attackerSpeciesId, mnm::audio::SpeciesSoundAction::rangedAttack,
                          makeEmitter(proj.emitter, 0), isEnemyWiz);
          } else {
            playSpecies(proj.attackerSpeciesId, mnm::audio::SpeciesSoundAction::rangedAttack,
                        isEnemyWiz, -600);
          }
        }
      }
      if (proj.emitter.valid)
        playSpellAt(spellId, mnm::audio::SpellSoundPhase::cast, makeEmitter(proj.emitter, 0));
      else
        playSpell(spellId, mnm::audio::SpellSoundPhase::cast, -600);
    }
  } else if (after.creatureProjectilesActive > before.creatureProjectilesActive) {
    play(BattleAudioCue::rangedShot, -650);
  }
  if (!before.activeCreatureProjectiles.empty()) {
    for (const auto &prev : before.activeCreatureProjectiles) {
      const bool stillActive = std::any_of(
          after.activeCreatureProjectiles.begin(), after.activeCreatureProjectiles.end(),
          [&](const auto &cur) {
            return cur.slot == prev.slot && cur.generation == prev.generation;
          });
      if (stillActive)
        continue;
      const std::uint32_t spellId =
          (prev.spellId >= 93u && prev.spellId <= 102u) ? prev.spellId : kSpellRangedShotId;
      // Live Wine Chaos.exe parity: Stone projectile (94) plays only 418 'Generic whoosh'
      // on throw (never 1002 'Rock hit grass', which is reserved for scripted boulder traps).
      if (spellId == 94u)
        continue;
      const std::int32_t impactAtten = (spellId == 99u) ? 0 : -200;
      if (prev.emitter.valid) {
        playSpellAt(spellId, mnm::audio::SpellSoundPhase::impact,
                    makeEmitter(prev.emitter, impactAtten));
      } else if (spellId == 99u) {
        playSpell(spellId, mnm::audio::SpellSoundPhase::impact, -450);
      }
    }
  }
  if (!handledCureCue && after.heals > before.heals &&
      !hasEffectSpell(before, kSpellCureId) && !hasEffectSpell(after, kSpellCureId)) {
    play(BattleAudioCue::cure, -450);
  }
  if (!handledExtendedProjectileImpact && !handledProjectileImpactCue &&
      after.impacts > before.impacts)
    playSpell(kSpellMagicSphereId, mnm::audio::SpellSoundPhase::impact, -450);

  // Species-specific death sounds when creatures die (spatially localized when known).
  // Hellhound (species 8) and Phoenix (species 6) also emit authentic 1026 explosion SFX.
  // Do not fall back to a global cue when a positional death was culled by FOW/distance.
  const bool enemyWizDied = before.enemyWizardAlive && !after.enemyWizardAlive;
  const bool playerWizDied = before.playerWizardAlive && !after.playerWizardAlive;
  if (!handledDeathCue && (after.deaths > before.deaths || enemyWizDied || playerWizDied)) {
    bool playedSpeciesDeath = false;
    bool handledSpatially = false;
    if (enemyWizDied) {
      // Exact Chaos.exe 0x00570bd0 sub-switch 0x00570d88 (creature+0x95e voice stage).
      const auto deathId = mnm::audio::pe32SpeciesDeathSoundId(
          before.enemyWizardSpecies,
          static_cast<mnm::audio::WizardVoiceStage>(before.enemyWizardVoice));
      if (before.enemyWizardPos.valid) {
        handledSpatially = true;
        if (deathId) {
          playedSpeciesDeath = playSoundIdAt(*deathId, makeEmitter(before.enemyWizardPos, 0),
                                             mnm::audio::AudioChannel::creatures, 50u);
        } else {
          playedSpeciesDeath = playSpeciesAt(0u, mnm::audio::SpeciesSoundAction::death,
                                             makeEmitter(before.enemyWizardPos, 0), true);
        }
      }
      if (!playedSpeciesDeath) {
        playedSpeciesDeath = deathId ? playPe32SoundId(*deathId, -400, 50u)
                                     : playSystem(mnm::audio::SystemSoundCue::enemyWizardDeath, -400);
      }
    } else if (playerWizDied) {
      const auto deathId = mnm::audio::pe32SpeciesDeathSoundId(
          before.playerWizardSpecies,
          static_cast<mnm::audio::WizardVoiceStage>(before.playerWizardVoice));
      if (before.playerWizardPos.valid) {
        handledSpatially = true;
        if (deathId) {
          playedSpeciesDeath = playSoundIdAt(*deathId, makeEmitter(before.playerWizardPos, 0),
                                             mnm::audio::AudioChannel::creatures, 50u);
        } else {
          playedSpeciesDeath = playSpeciesAt(0u, mnm::audio::SpeciesSoundAction::death,
                                             makeEmitter(before.playerWizardPos, 0), false);
        }
      }
      if (!playedSpeciesDeath) {
        playedSpeciesDeath = deathId ? playPe32SoundId(*deathId, -400, 50u)
                                     : playSystem(mnm::audio::SystemSoundCue::friendlyWizardDeath, -400);
      }
    } else {
      auto findDeadSpeciesAnchor = [&](std::uint32_t sp) -> BattleAudioSnapshot::ActiveEventAnchor {
        for (const auto &prev : before.activeCreatureHealth) {
          if (prev.speciesId != sp)
            continue;
          const bool stillAlive = std::any_of(
              after.activeCreatureHealth.begin(), after.activeCreatureHealth.end(),
              [&](const auto &cur) { return cur.slot == prev.slot; });
          if (!stillAlive && prev.emitter.valid)
            return prev.emitter;
        }
        return before.lastSpeciesPos[sp];
      };
      for (std::uint32_t sp = 1; sp < before.aliveBySpecies.size(); ++sp) {
        if (before.aliveBySpecies[sp] > after.aliveBySpecies[sp]) {
          const auto pos = findDeadSpeciesAnchor(sp);
          if (pos.valid) {
            handledSpatially = true;
            if (playSpeciesAt(sp, mnm::audio::SpeciesSoundAction::death,
                              makeEmitter(pos, 0), false)) {
              playedSpeciesDeath = true;
            }
            if (sp == 8u || sp == 6u) {
              playSoundIdAt(kSoundExplodeGroupId, makeEmitter(pos, 0),
                            mnm::audio::AudioChannel::spells, 80u);
            }
          } else {
            if (playSpecies(sp, mnm::audio::SpeciesSoundAction::death, false, -450))
              playedSpeciesDeath = true;
            if (sp == 8u || sp == 6u)
              playPe32SoundId(kSoundExplodeGroupId, -400, 80u);
          }
          if (playedSpeciesDeath)
            break;
        }
      }
    }
    if (!playedSpeciesDeath && !handledSpatially)
      play(BattleAudioCue::creatureDeath, -450);
  }
  if (after.hits > before.hits) {
    if (!before.activeCreatureHealth.empty()) {
      bool foundDamaged = false;
      for (const auto &prev : before.activeCreatureHealth) {
        std::uint32_t nowHealth = 0;
        const BattleAudioSnapshot::ActiveEventAnchor *anchor = &prev.emitter;
        for (const auto &cur : after.activeCreatureHealth) {
          if (cur.slot == prev.slot) {
            nowHealth = cur.health;
            anchor = &cur.emitter;
            break;
          }
        }
        if (nowHealth < prev.health && anchor->valid) {
          foundDamaged = true;
          // Play nearest hostile melee attacker's swing vocalization alongside victim flinch.
          const BattleAudioSnapshot::ActiveCreatureHealth *bestAttacker = nullptr;
          bool bestTargeted = false;
          float bestDist = 3.5f;
          auto scanAttacker = [&](const std::vector<BattleAudioSnapshot::ActiveCreatureHealth> &list) {
            for (const auto &cand : list) {
              if (cand.slot == prev.slot || cand.owner == prev.owner || cand.speciesId == 27u ||
                  !cand.emitter.valid) {
                continue;
              }
              const float d = std::hypot(cand.emitter.x - anchor->x, cand.emitter.y - anchor->y);
              const bool targetingVictim = (cand.targetSlot == std::int32_t(prev.slot));
              const float maxReach = targetingVictim ? 3.5f : 2.5f;
              if (d > maxReach)
                continue;
              if (!bestAttacker || (targetingVictim && !bestTargeted) ||
                  (targetingVictim == bestTargeted && d < bestDist)) {
                bestAttacker = &cand;
                bestTargeted = targetingVictim;
                bestDist = d;
              }
            }
          };
          scanAttacker(after.activeCreatureHealth);
          if (!bestAttacker)
            scanAttacker(before.activeCreatureHealth);
          if (bestAttacker) {
            const bool atkEnemyWiz =
                (bestAttacker->speciesId == 0u && bestAttacker->owner != after.localOwner);
            playSpeciesAt(bestAttacker->speciesId, mnm::audio::SpeciesSoundAction::meleeAttack,
                          makeEmitter(bestAttacker->emitter, 0), atkEnemyWiz);
          }

          const bool isWizardVictim =
              prev.speciesId == 0u || (prev.speciesId >= 24u && prev.speciesId <= 26u);
          bool playedHit = false;
          if (isWizardVictim) {
            const std::uint8_t stageRaw = prev.wizardVoice.value_or(
                prev.speciesId == 24u ? 1u
                                      : (prev.speciesId == 25u ? 2u
                                                               : (prev.speciesId == 26u ? 4u
                                                                                        : (prev.owner == after.localOwner ? 0u : 3u))));
            const auto flinchId = mnm::audio::pe32SpeciesFlinchSoundId(
                prev.speciesId, static_cast<mnm::audio::WizardVoiceStage>(stageRaw));
            if (flinchId) {
              playedHit = playSoundIdAt(*flinchId, makeEmitter(*anchor, 0),
                                        mnm::audio::AudioChannel::creatures, 80u);
            }
          } else if (prev.speciesId > 0u) {
            playedHit = playSpeciesAt(prev.speciesId, mnm::audio::SpeciesSoundAction::flinch,
                                      makeEmitter(*anchor, 0), false);
          }
          if (!playedHit) {
            const std::int32_t id =
                player_->catalog().systemCueSoundId(mnm::audio::SystemSoundCue::genericMeleeHit);
            if (id > 0 &&
                playSoundIdAt(id, makeEmitter(*anchor, 0),
                              mnm::audio::AudioChannel::creatures, 80u)) {
              playedHit = true;
            }
          }
          if (playedHit) {
            lastCue_ = BattleAudioCue::meleeHit;
            break;
          }
        }
      }
      if (!foundDamaged)
        play(BattleAudioCue::meleeHit, -650);
    } else {
      play(BattleAudioCue::meleeHit, -650);
    }
  }

  // Movement footfalls & flyer wingbeats (throttled cadence, visible living creatures only).
  // When simulationTick is present (live engine), gate cadence on simulation ticks so slow
  // software-GL/headless renders never spam footfalls or trigger premature idle barks; fall
  // back to wall-clock nowMs() only for synthetic unit-test snapshots without simulationTick.
  const std::uint64_t now = nowMs();
  const bool useSimTick = after.simulationTick.has_value();
  const std::uint64_t simTick = after.simulationTick.value_or(0u);
  if (useSimTick) {
    if ((hasLastFootfallTick_ && simTick < lastFootfallTick_) ||
        (hasLastIdleBarkTick_ && simTick < lastIdleBarkTick_)) {
      hasLastFootfallTick_ = false;
      lastFootfallTick_ = 0;
      lastSpeciesFootfallTick_.clear();
      hasLastIdleBarkTick_ = false;
      lastIdleBarkTick_ = 0;
    }
    if (!hasLastIdleBarkTick_) {
      lastIdleBarkTick_ = before.simulationTick.value_or(simTick);
      hasLastIdleBarkTick_ = true;
    }
  }
  const bool footfallReady = useSimTick
      ? (!hasLastFootfallTick_ ||
         (simTick >= lastFootfallTick_ &&
          (simTick - lastFootfallTick_) >= kFootfallGlobalCadenceTicks))
      : (!hasLastFootfall_ ||
         (now >= lastFootfallMs_ && (now - lastFootfallMs_) >= kFootfallGlobalCadenceMs));
  const bool teleportOccurred = (after.teleports > before.teleports);
  if (!after.activeCreatureHealth.empty() && footfallReady) {
    const BattleAudioSnapshot::ActiveCreatureHealth *bestMover = nullptr;
    float bestMoverDist = float(player_->catalog().tuning().maxSoundDistance);
    for (const auto &cur : after.activeCreatureHealth) {
      if (cur.speciesId == 27u || !isAnchorVisibleToPlayer(cur.emitter))
        continue;
      bool moved = cur.motion || cur.flying;
      if (!moved && !teleportOccurred) {
        for (const auto &prev : before.activeCreatureHealth) {
          if (prev.slot == cur.slot) {
            const float dx = std::abs(cur.emitter.x - prev.emitter.x);
            const float dy = std::abs(cur.emitter.y - prev.emitter.y);
            // Ignore long-distance relocations (teleport/respawn) that are not footsteps.
            if ((dx > 0.01f || dy > 0.01f) && dx <= 2.5f && dy <= 2.5f) {
              moved = true;
            }
            break;
          }
        }
      }
      if (!moved)
        continue;
      if (useSimTick) {
        const auto spIt = lastSpeciesFootfallTick_.find(cur.speciesId);
        if (spIt != lastSpeciesFootfallTick_.end() && simTick >= spIt->second &&
            (simTick - spIt->second) < kFootfallSpeciesCadenceTicks) {
          continue;
        }
      } else {
        const auto spIt = lastSpeciesFootfallMs_.find(cur.speciesId);
        if (spIt != lastSpeciesFootfallMs_.end() && now >= spIt->second &&
            (now - spIt->second) < kFootfallSpeciesCadenceMs) {
          continue;
        }
      }
      const float dist = std::hypot(cur.emitter.x - listener_.x, cur.emitter.y - listener_.y);
      if (dist < bestMoverDist) {
        bestMoverDist = dist;
        bestMover = &cur;
      }
    }
    if (bestMover &&
        playFootfallAt(bestMover->speciesId, bestMover->surface,
                       makeEmitter(bestMover->emitter, -350), useSimTick ? 0u : 250u)) {
      if (useSimTick) {
        hasLastFootfallTick_ = true;
        lastFootfallTick_ = simTick;
        lastSpeciesFootfallTick_[bestMover->speciesId] = simTick;
      } else {
        hasLastFootfall_ = true;
        lastFootfallMs_ = now;
        lastSpeciesFootfallMs_[bestMover->speciesId] = now;
      }
    }
  }

  // Periodic ambient idle barks (~7.5s / 150 sim ticks cadence, visible living creatures only).
  const bool idleBarkReady = useSimTick
      ? (hasLastIdleBarkTick_ && simTick >= lastIdleBarkTick_ &&
         (simTick - lastIdleBarkTick_) >= kIdleBarkIntervalTicks)
      : (now >= lastIdleBarkMs_ && (now - lastIdleBarkMs_) >= kIdleBarkIntervalMs);
  if (!after.activeCreatureHealth.empty() && idleBarkReady) {
    std::vector<const BattleAudioSnapshot::ActiveCreatureHealth *> idleCandidates;
    std::vector<const BattleAudioSnapshot::ActiveCreatureHealth *> fallbackCandidates;
    for (const auto &cur : after.activeCreatureHealth) {
      if (cur.speciesId == 27u || !isAnchorVisibleToPlayer(cur.emitter))
        continue;
      if (!cur.motion)
        idleCandidates.push_back(&cur);
      fallbackCandidates.push_back(&cur);
    }
    const auto &pool = !idleCandidates.empty() ? idleCandidates : fallbackCandidates;
    if (!pool.empty()) {
      const auto *cand = pool[idleBarkCursor_++ % pool.size()];
      const bool isEnemyWiz = (cand->speciesId == 0u && cand->owner != after.localOwner);
      if (playSpeciesAt(cand->speciesId, mnm::audio::SpeciesSoundAction::idle,
                        makeEmitter(cand->emitter, -500), isEnemyWiz)) {
        if (useSimTick)
          lastIdleBarkTick_ = simTick;
        else
          lastIdleBarkMs_ = now;
      }
    }
  }

  if (after.playerPowerSites > before.playerPowerSites) {
    // Immediate audible Place-of-Power charging chime when player occupies a site.
    play(BattleAudioCue::manaPulse, -550);
  } else {
    const bool enemyOnlyManaRegen =
        before.playerWizardMana.has_value() && after.playerWizardMana.has_value() &&
        *after.playerWizardMana <= *before.playerWizardMana;
    if (after.regeneration > before.regeneration &&
        (after.playerPowerSites > 0u || !enemyOnlyManaRegen)) {
      play(BattleAudioCue::manaPulse, after.playerPowerSites > 0u ? -900 : -1400);
    }
  }
}

} // namespace mnm::shell
