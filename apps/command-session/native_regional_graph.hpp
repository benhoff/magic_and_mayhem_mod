#pragma once
#include "../../reconstruction/creature-ai/regional_graph.hpp"
#include "native_geometry.hpp"
namespace mnm::command_session {
model::RegionalGraphServices
nativeRegionalGraphServices(Continuation &, const NativeCreatureProfile &,
                            NativeCreatureGeometry &);
// Build privately, then publish atomically. Existing routes/searches must be
// idle.
void prepareNativeRegionalGraph(
    Continuation &, const NativeCreatureProfile &,
    const std::array<model::RegionalCreatureShape, 28> &,
    unsigned capacity = 512);
// Exact Chaos.exe 0x0053f710 (RegionalGraph::FinalizeStartupGraph) live adapter:
// adjusts Place-of-Power Z via terrain classification_94 == 0x10 (0x0053f7b3),
// appends/reconnects PoP nodes up to capacity (0x0053f7ee), drains pending
// maintenance (0x0053f961/0x0053f973), and returns/stores bound PoP region IDs
// via 0x0053f8be lookupNavigationRegion ({h=4, w=1, movementKind=1}).
std::vector<int> finalizeNativeRegionalGraph(
    Continuation &, const NativeCreatureProfile &,
    const std::vector<model::Cell> &powerPoints,
    unsigned capacity = 512);
struct NativeTerrainEdit {
  model::Cell position;
  std::uint16_t kind = 0, flagsMask = 0, flagsValue = 0;
};
// Transactional native input policy: kind/terrain flags only; preserve actor
// reservations. Uses recovered before/after signatures and queued repair.
void editNativeTerrain(Continuation &, const NativeCreatureProfile &,
                       const std::vector<NativeTerrainEdit> &);
// Exact Chaos.exe 0x004EB8A0 terrain cell reset wrapper on top of the regional
// nav-graph maintenance pipeline (0x004F49E0 -> 0x00540430 -> 0x00540140):
// applies classification94==0x10 bit clear, animated-cell 0x0008 guard +
// 0x004EB710 morph-to-0, reset masks (flags &= 0xfe6f, links &= 0x80fc), and
// empty-cell link bit 0x0080 recomputation.
void resetNativeTerrainCells(Continuation &, const NativeCreatureProfile &,
                             const std::vector<model::Cell> &);
std::uint32_t maintainNativeRegionalGraphSteps(Continuation &,
                                               const NativeCreatureProfile &,
                                               bool simPaused,
                                               bool regionalEnabled,
                                               bool pausedCatchup,
                                               bool blocked = false);
void maintainNativeRegionalGraph(Continuation &, const NativeCreatureProfile &,
                                 bool blocked = false);
} // namespace mnm::command_session
