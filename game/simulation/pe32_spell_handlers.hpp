#pragma once

// Umbrella compatibility header for PE32 spell handler rules, hazards,
// mechanics, world effects, and parity helpers.
// Prefer including the narrow sub-header(s) directly in production TUs to
// minimize compile fan-out.

#include "pe32_spell_types.hpp"
#include "pe32_spell_cast_rules.hpp"
#include "pe32_spell_hazards.hpp"
#include "pe32_spell_mechanics.hpp"
#include "pe32_spell_effects.hpp"
#include "pe32_spell_parity.hpp"
