#pragma once
#include "../command-session/native_providers.hpp"
#include "../command-session/runtime.hpp"
#include <memory>

namespace mnm::encounter {
enum class Formation { line, column, spiral };
enum class Directive { automatic, guard, patrol };

// Exact Chaos.exe 0x00517A50 17-slot spiral group-move destination spreader
// with 3-level Z probe (z, z-1 when legal lacks ground and z > 1, z+1 when
// z is not legal) verified against legal (0x414940), ground (0x414890), and
// line reachability (0x517db0).
command_session::model::Cell spreadGroupDestination(
    command_session::Continuation &,
    const command_session::NativeCreatureProfile &,
    unsigned actorSlot, command_session::model::Cell anchor,
    int &spiralCursor, bool resetSpiral);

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
