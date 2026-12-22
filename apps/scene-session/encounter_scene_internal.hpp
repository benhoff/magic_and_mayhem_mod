#pragma once
#include "encounter_scene.hpp"
#include <filesystem>

namespace mnm::scene {
EncounterArtAtlas loadEncounterArtAtlas(const std::filesystem::path &install);
} // namespace mnm::scene
