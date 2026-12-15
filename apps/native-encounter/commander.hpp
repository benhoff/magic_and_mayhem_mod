#pragma once
#include "../command-session/native_providers.hpp"
#include "../command-session/runtime.hpp"
#include <memory>

namespace mnm::encounter {
enum class Formation { line, column };
enum class Directive { automatic, guard, patrol };

// Commands use the current World handles and an already resolved stand.
// Returning false leaves the caller's command session unchanged.
bool moveGroup(game::CreatureRuleSession &, const command_session::NativeCreatureProfile &,
               std::vector<game::Handle>, game::Point, Formation, bool queued, bool patrol);
bool targetGroup(game::CreatureRuleSession &, const std::vector<game::Handle> &,
                 game::Handle target, bool queued, bool guard);

// LiveSession overloads used by S7b scripted campaign missions (where a rival
// wizard may start dormant until deployed by a scenario event).
bool moveGroup(command_session::LiveSession &, std::shared_ptr<const command_session::Runtime>,
               const command_session::NativeCreatureProfile &, std::vector<game::Handle>,
               game::Point, Formation, bool queued, bool patrol, bool allowDormantRival = true);
bool targetGroup(command_session::LiveSession &, std::shared_ptr<const command_session::Runtime>,
                 const std::vector<game::Handle> &, game::Handle target, bool queued, bool guard,
                 bool allowDormantRival = true);
} // namespace mnm::encounter
