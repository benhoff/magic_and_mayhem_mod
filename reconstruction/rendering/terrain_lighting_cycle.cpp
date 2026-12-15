#include "terrain_lighting_cycle.hpp"
#include <cstring>
#include <limits>
#include <stdexcept>
namespace mnm::reconstruction {
void TerrainLightingCycle::restoreStates(TerrainCreatureLightState creatures,TerrainStaticLightState objects){
 if(creatures.phase>7 || creatures.cursor>65536)throw std::invalid_argument("Creature light cycle snapshot bounds");
 if(objects.phase>1 || objects.cursor>65536)throw std::invalid_argument("Static light cycle snapshot bounds");
 creatures_.restore(creatures);
 objects_.restore(objects);
}
void TerrainLightingCycle::restore(const std::array<std::vector<std::int8_t>,5>& buffers,TerrainCreatureLightState creatures,TerrainStaticLightState objects){
 for(const auto& b:buffers)if(b.size()!=field_.buffers_[0].size())throw std::invalid_argument("Terrain light capture buffer extent");
 restoreStates(creatures,objects);
 for(std::size_t i=0;i<5;++i)if(!buffers[i].empty())std::memcpy(field_.buffers_[i].data(),buffers[i].data(),buffers[i].size());
}
void TerrainLightingCycle::step(const TerrainLightingSnapshot& input){
 if(ticks_==std::numeric_limits<unsigned>::max())throw std::overflow_error("Terrain lighting tick counter exhausted");
 // Validate static-light inputs before creatures_.step mutates field_/state.
 // creatures_.step validates its own inputs before mutating anything.
 TerrainStaticLightCycle::validate(field_,input.objects,input.objectScan,input.view,input.objectsEnabled);
 const auto& controls=objects_.state();
 creatures_.step(field_,input.creatures,input.creatureScan,input.player,input.relations,
                 {input.creaturesEnabled,controls.active,controls.requested,input.changed,input.spectator});
 objects_.step(field_,input.objects,input.objectScan,input.view,
               creatures_.state().published,input.changed,input.objectsEnabled);
 ++ticks_;
}
}
