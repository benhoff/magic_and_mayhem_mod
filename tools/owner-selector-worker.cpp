#include "owner_selector_worker.hpp"

int main(int argc, char **argv) {
  if (std::fesetenv(FE_DFL_ENV))
    return 2;
  return runSummonWorker<MnmOwnerSelectorV6>(
      argc, argv, MNM_SELECTOR_MAGIC, 6, MNM_SELECTOR_LIMIT, Worker{}, published);
}
