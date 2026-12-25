#pragma once

// Umbrella compatibility header for PE32 Brain1 spellbook AI scoring,
// offense, spatial stand-search/observation, and task micro-rules.
// Prefer including the narrow sub-header(s) directly in production TUs
// to minimize compile fan-out.

#include "pe32_doors_traps_ai.hpp"
#include "pe32_spell_ai_support.hpp"
#include "pe32_spell_ai_offense.hpp"
#include "pe32_spell_ai_spatial.hpp"
#include "pe32_spell_ai_tasks.hpp"
