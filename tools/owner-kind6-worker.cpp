#include "owner_kind6_evaluation.hpp"
#include "summon_worker_transport.hpp"

int main(int argc, char **argv) {
  return runSummonWorker<MnmKind6ChannelV2>(argc, argv, MNM_KIND6_MAGIC, MNM_KIND6_V2_VERSION,
      MNM_KIND6_REQUEST_LIMIT, [](MnmKind6ChannelV2 &wire, std::uint32_t ordinal) {
        wire.output = {};
        wire.output.ordinal = ordinal;
        wire.resumed.accepted = 0;
        try {
          if (wire.operation == MNM_KIND6_RESUME_SEARCH)
            kind6::resumeSearch(wire.input, wire.expansions, wire.danger_penalty, wire.search, wire.resumed);
          else if (wire.operation == MNM_KIND6_PROPOSE)
            wire.output = kind6::evaluate(wire.input, ordinal);
        } catch (const std::exception &) {
          // The PE32 caller still owns the previously committed state.
        }
      });
}
