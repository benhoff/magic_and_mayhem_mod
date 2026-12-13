#pragma once
#include "../command-session/native_providers.hpp"

namespace mnm::encounter {
enum class Formation { line, column };
enum class Directive { automatic, guard, patrol };

// Commands use the current World handles and an already resolved stand.
// Returning false leaves the caller's command session unchanged.
bool moveGroup(game::CreatureRuleSession &, const command_session::NativeCreatureProfile &,
               std::vector<game::Handle>, game::Point, Formation, bool queued, bool patrol);
bool targetGroup(game::CreatureRuleSession &, const std::vector<game::Handle> &,
                 game::Handle target, bool queued, bool guard);
} // namespace mnm::encounter
