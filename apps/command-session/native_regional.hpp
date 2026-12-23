#pragma once
#include "native_geometry.hpp"
namespace mnm::command_session {
bool nativeRegionalLegal(NativeCreatureGeometry &,const model::AutonomousCreature &,model::Cell,int boundary);
void nativeRegionalAdjust(Continuation &,NativeCreatureGeometry &,const model::AutonomousCreature &,model::Cell &,int boundary);
void nativeRegionalCandidate(Continuation &,const NativeCreatureProfile &,NativeCreatureGeometry &,const model::AutonomousCreature &,model::Cell &,unsigned,model::Cell);
model::RegionalServices nativeRegionalServices(Continuation &,const NativeCreatureProfile &,NativeCreatureGeometry &,const model::AutonomousCreature &);
model::RegionalPortalSnapResult nativeSnapPortalToReachableRegion(
    Continuation &, const NativeCreatureProfile &, NativeCreatureGeometry &,
    const model::AutonomousCreature &referenceActor, model::Cell targetPos,
    const std::function<std::optional<model::Cell>(model::Cell)> &snapLegal,
    int budget = 500);
model::SegmentCompletionEnvironment nativeRegionalEnvironment(const Continuation &);
model::RegionalQuery nativeRegionalQuery(const NativeCreatureGeometry &,const model::AutonomousCreature &,const model::ActorRegionQuery &);
} // namespace mnm::command_session
