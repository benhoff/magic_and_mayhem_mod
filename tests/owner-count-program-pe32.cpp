#include "../reconstruction/creature-ai/owner_count_schedule.hpp"

extern "C" void fixture_owner_count_program(MnmOwnerCountProgramV1* program,
                                           uint32_t total, uint32_t held) {
  *program = mnm::reconstruction::combat::ownerCountProgram(total, held);
}
