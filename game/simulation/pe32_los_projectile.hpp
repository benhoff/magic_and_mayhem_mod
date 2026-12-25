#pragma once

// Umbrella compatibility header for PE32 LOS, ballistic/linear projectiles,
// kinematics/pushback, blast waves, and terrain placement/observation intel.
// Prefer including the narrow sub-header(s) directly in production TUs to
// minimize compile fan-out.

#include "pe32_spatial_types.hpp"
#include "pe32_observation_intel.hpp"
#include "pe32_los_raycast.hpp"
#include "pe32_ballistic_solver.hpp"
#include "pe32_kinematics_pushback.hpp"
#include "pe32_blast_wave.hpp"
#include "pe32_terrain_placement_intel.hpp"
