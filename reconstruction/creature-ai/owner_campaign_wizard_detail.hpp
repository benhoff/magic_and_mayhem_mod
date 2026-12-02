#pragma once

#include "owner_campaign_numeric.hpp"
#include "owner_campaign_wizard.hpp"

namespace mnm::reconstruction::combat::campaign_detail {

inline bool prepareWizard(CampaignWizardScan &scan, const CampaignTaskSource &source,
                          unsigned spell, const CampaignWizardPreparationServices &s) {
  scan.eligible = false;
  if (source.brain != 1 || source.hasParent || source.summonRestricted || !source.actor)
    return false;
  const auto wait = s.availability(source.id, spell);
  if (!wait)
    return false;
  scan.wait = *wait;
  if (scan.wait == std::numeric_limits<int>::max())
    return false;
  scan.caster = *source.actor;
  return true;
}

inline bool beginWizardScan(CampaignWizardScan &scan, const CampaignWizardPreparationServices &s) {
  if (s.count(scan.list) <= 0)
    return false;
  scan.eligible = true;
  scan.cursor = s.begin(scan.list);
  return true;
}

inline void prepareWizardAllies(CampaignWizardScan &scan, const CampaignTaskSource &source,
                                unsigned kind, unsigned spell, int tick,
                                const CampaignWizardPreparationServices &s) {
  if (!prepareWizard(scan, source, spell, s))
    return;
  const auto caster = s.actor(scan.caster);
  scan.list = s.allies(caster.owner, caster.alternateAllyList);
  if (beginWizardScan(scan, s))
    scan.deadline = s.deadline(tick, kind, source.id);
}

inline std::uint32_t wizardHeightDelay(const CampaignWizardActor &actor, int levels, int delay) {
  return (std::uint32_t(actor.height) - std::uint32_t(actor.finePosition.z) +
          std::uint32_t(levels) * 16u) / 12u + std::uint32_t(delay / 2);
}

} // namespace mnm::reconstruction::combat::campaign_detail
