#include "../protocols/include/mnm/summon_readiness_v1.h"
#include "../reconstruction/creature-ai/wizard_spell_control.hpp"
#include "summon_worker_transport.hpp"

namespace {
bool evaluate(MnmSummonReadinessV1 &wire) {
  if ((wire.mode != MNM_SUMMON_READY_SHADOW && wire.mode != MNM_SUMMON_READY_APPLY) ||
      (wire.caller != MNM_SUMMON_READY_PREPARE && wire.caller != MNM_SUMMON_READY_EXECUTE) ||
      wire.caster >= 256 || wire.owner >= 8 || (wire.spell - 1 >= 21 && wire.spell != 23) ||
      wire.count != 1 || wire.cost > wire.maximum || wire.cost > (UINT32_C(0x7fffffff) >> 8) ||
      wire.mana > UINT32_C(0x7fffffff) || wire.mana < (wire.cost << 8))
    return false;

  mnm::reconstruction::combat::WizardMana input;
  input.owner = wire.owner;
  input.value = wire.mana;
  input.maximum = wire.maximum;
  wire.wait = mnm::reconstruction::combat::wizardSpellWait(input, wire.cost, wire.count, {}, 0, 0);
  return wire.wait == 0;
}
} // namespace

int main(int argc, char **argv) {
  return runSummonWorker<MnmSummonReadinessV1>(argc, argv, MNM_SUMMON_READY_MAGIC,
      MNM_SUMMON_READY_VERSION, MNM_SUMMON_READY_LIMIT, [](MnmSummonReadinessV1 &wire, std::uint32_t) {
        wire.wait = UINT32_C(0x7fffffff);
        wire.accepted = evaluate(wire);
      });
}
