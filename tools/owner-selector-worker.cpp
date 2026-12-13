#include "../reconstruction/creature-ai/owner_selector.hpp"
#include "summon_worker_transport.hpp"
#include <cfenv>

int main(int argc, char **argv) {
  if (std::fesetenv(FE_DFL_ENV))
    return 2;
  return runSummonWorker<MnmOwnerSelectorV1>(
      argc, argv, MNM_SELECTOR_MAGIC, 1, MNM_SELECTOR_LIMIT,
      [](MnmOwnerSelectorV1 &wire, uint32_t) {
        wire.result = mnm::reconstruction::combat::selector::advance(wire.input);
      });
}
