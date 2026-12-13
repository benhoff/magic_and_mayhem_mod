#include "../reconstruction/creature-ai/owner_selector.hpp"
#include <cassert>
#include <cstdio>

namespace s = mnm::reconstruction::combat::selector;

int main() {
  MnmSelectorInput input{};
  MnmSelectorResult reference{};
  unsigned matched = 0, refused = 0, offers = 0, yields = 0, saves = 0;
  while (std::fread(&input, sizeof input, 1, stdin)) {
    assert(std::fread(&reference, sizeof reference, 1, stdin) == 1);
    const auto result = s::advance(input);
    if (!result.action) {
      assert(input.event == SELECTOR_OFFER &&
             (!std::isfinite(s::number(input.score)) || !std::isfinite(s::number(input.best))));
      ++refused;
      continue;
    }
    assert(std::memcmp(&reference, &result, sizeof result) == 0);
    ++matched;
    offers += result.action == SELECTOR_RANK;
    yields += result.action == SELECTOR_YIELD;
    saves += result.save;
  }
  assert(std::feof(stdin) && matched && offers && yields && saves);
  std::printf("{\"matched\":%u,\"refused\":%u,\"ranked\":%u,\"yielded\":%u,\"saves\":%u}\n",
              matched, refused, offers, yields, saves);
}
