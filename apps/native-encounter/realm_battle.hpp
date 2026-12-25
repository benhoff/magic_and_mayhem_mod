#pragma once
#include "encounter_combat_api.hpp"
#include "encounter_profile.hpp"

namespace mnm::encounter {

Profile decodeRealmBattleInputs(game::Bytes bytes);

} // namespace mnm::encounter
