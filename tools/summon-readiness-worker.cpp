#include "../protocols/include/mnm/summon_readiness_v2.h"
#include "../reconstruction/creature-ai/wizard_spell_control.hpp"
#include "summon_worker_transport.hpp"

namespace {
std::uint32_t evaluate(MnmSummonReadinessV2 &wire) {
  constexpr std::uint32_t signedLimit = 0x7fffffff;
  if ((wire.mode != MNM_SUMMON_READY_SHADOW && wire.mode != MNM_SUMMON_READY_APPLY) ||
      (wire.caller != MNM_SUMMON_READY_PREPARE && wire.caller != MNM_SUMMON_READY_EXECUTE) ||
      wire.caster >= 256 || wire.owner >= 8 || (wire.spell - 1 >= 21 && wire.spell != 23) ||
      wire.count != 1 || wire.cost > wire.maximum || wire.cost > (signedLimit >> 8) ||
      wire.mana > signedLimit || wire.inventory_enabled > 1)
    return 0;

  mnm::reconstruction::combat::WizardMana input;
  input.owner = wire.owner;
  input.value = wire.mana;
  input.maximum = wire.maximum;
  if (wire.mana < (wire.cost << 8)) {
    if (!wire.inventory_enabled)
      return 0;
    std::uint64_t available = wire.mana;
    static_assert(input.inventory.size() == MNM_SUMMON_READY_ITEMS);
    for (std::size_t slot = 0; slot < input.inventory.size(); ++slot) {
      const auto magnitude = wire.magnitudes[slot];
      available += std::uint64_t(magnitude) << 8;
      auto &item = input.inventory[slot];
      item.kind = 19;
      item.available = magnitude != 0;
      item.magnitude = magnitude;
    }
    if (available > signedLimit)
      return MNM_SUMMON_READY_FORWARD;
  }
  wire.wait = mnm::reconstruction::combat::wizardSpellWait(input, wire.cost, wire.count, {}, 0, 0);
  return wire.wait == 0 ? MNM_SUMMON_READY_HANDLED : MNM_SUMMON_READY_FORWARD;
}
} // namespace

int main(int argc, char **argv) {
  return runSummonWorker<MnmSummonReadinessV2>(argc, argv, MNM_SUMMON_READY_MAGIC,
      MNM_SUMMON_READY_V2_VERSION, MNM_SUMMON_READY_V2_LIMIT, [](MnmSummonReadinessV2 &wire, std::uint32_t) {
        wire.wait = UINT32_C(0x7fffffff);
        wire.accepted = evaluate(wire);
      });
}
