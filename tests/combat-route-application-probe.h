/* Private one-shot combat CALL experiment. Included after the combat observers.
 * The generated case names one complete frozen route and its input cells. */
#include "route-trial-case.h"

static unsigned route_trial_witness[32], route_trial_done, route_trial_changed;
static unsigned route_trial_counts[5];
static void route_trial_enter(const unsigned* registers) {
    if (route_trial_done || route_trial_changed || !combat_live_installed ||
        !combat_decision_state.phase || combat_decision_state.depth ||
        combat_decision_state.thread != GetCurrentThreadId() ||
        combat_live_slot != route_trial_actor_slot ||
        !combat_live_sync()) return;
    const unsigned slot = route_trial_actor_slot;
    const unsigned target = route_trial_target_slot;
    const unsigned pool = combat_live_rts[7];
    const unsigned object = registers[6];
    if (object != pool + slot * 0xe4b || !mnm_live_attack(&combat_live_identity, slot) ||
        combat_live_identity.actors[slot].target != target) return;
    ++route_trial_counts[0];
    unsigned *args = (void*)(registers[3] + 8);
    if (!readable(args, 5 * sizeof(unsigned)) ||
        !equal(args, route_trial_original, sizeof(route_trial_original))) return;
    ++route_trial_counts[1];
    unsigned g[8], a[64], t[64], boundary, scalar, slope;
    if (!mnm_combat_globals(combat_trace_read, 0, g) || g[0] != pool ||
        target >= g[1] || !equal(g + 4, route_trial_dims, sizeof(route_trial_dims)) ||
        !mnm_combat_word(combat_trace_read, 0, 0x6c5c80, &boundary) || boundary != route_trial_boundary ||
        !mnm_combat_word(combat_trace_read, 0, 0x6c007d, &scalar) || scalar != route_trial_scalar ||
        !mnm_combat_word(combat_trace_read, 0, 0x5e15f0, &slope) || slope != route_trial_slope ||
        mnm_combat_actor(combat_trace_read, 0, pool, slot, a) != 1 ||
        mnm_combat_actor(combat_trace_read, 0, pool, target, t) != 1 ||
        a[1] != 17 || a[2] != combat_decision_state.owner || a[14] != 3 ||
        a[17] != target || (int)a[4] <= 0 || (int)t[4] <= 0 ||
        a[2] >= 8 || t[2] >= 8 || a[2] == t[2] || t[1] != route_trial_target_type ||
        a[34] || a[35] || a[50] || a[52] > 3 || a[53] || a[54] || a[55] ||
        t[34] || t[35] || t[50] || t[52] > 3 || t[53] || t[54] || t[55] ||
        !equal(a + 6, route_trial_actor_geometry, sizeof(route_trial_actor_geometry)) ||
        !equal(t + 6, route_trial_target_geometry, sizeof(route_trial_target_geometry))) return;
    const unsigned bound = 0x643a80 + a[2] * 340 + 0x18 + t[2];
    if (!readable((void*)bound, 1) || *(const unsigned char*)bound) return;
    ++route_trial_counts[2];
    if (!readable((void*)a[5], 0x198) || combat_live_hash((void*)a[5], 0x198) != route_trial_profile_hash)
        return;
    unsigned terrain;
    if (!mnm_combat_word(combat_trace_read, 0, 0x65660c, &terrain) ||
        !readable((void*)terrain, route_trial_terrain_size) ||
        combat_live_hash((void*)terrain, route_trial_terrain_size) != route_trial_terrain_hash) return;
    ++route_trial_counts[3];
    for (unsigned i = 0; i < sizeof(route_trial_cells) / sizeof(*route_trial_cells); ++i) {
        const unsigned *cell = route_trial_cells[i];
        const void *live = (void*)(g[2] + cell[0] * 12);
        if (!readable(live, 12) || !equal(live, cell + 1, 12)) return;
    }
    ++route_trial_counts[4];
    const MnmLiveActor *intent = combat_live_identity.actors + slot;
    route_trial_witness[0] = 0x31525443; /* CTR1 */
    route_trial_witness[1] = slot;
    route_trial_witness[2] = target;
    route_trial_witness[3] = g[3];
    route_trial_witness[4] = combat_decision_state.world;
    route_trial_witness[5] = combat_live_identity.epoch;
    route_trial_witness[6] = intent->generation;
    route_trial_witness[7] = intent->target_generation;
    route_trial_witness[8] = intent->order;
    for (unsigned i = 0; i < 5; ++i) route_trial_witness[9+i] = args[i];
    for (unsigned i = 0; i < 3; ++i) {
        route_trial_witness[14+i] = route_trial_goal[i];
        args[i] = route_trial_goal[i];
    }
    route_trial_changed = 1;
}
static void route_trial_finish(void) {
    if (route_trial_done) return;
    /* Flush only after World returns. A matching original decision row has the
     * arguments that actually went to the original callee and its real EAX. */
    if (!route_trial_changed && combat_capture_state.frames < MNM_COMBAT_FRAMES) return;
    route_trial_done = 1;
    for (unsigned i = 0; i < 5; ++i) route_trial_witness[17+i] = route_trial_counts[i];
    route_trial_witness[31] = combat_live_hash(route_trial_witness, 31 * 4);
    char path[2048];
    unsigned length = GetEnvironmentVariableA("MNM_COMBAT_DECISIONS", path, sizeof(path));
    const char leaf[] = "combat-route-trial.bin";
    if (!length || length >= sizeof(path)) return;
    while (length && path[length-1] != 92) --length;
    if (!length || length + sizeof(leaf) > sizeof(path)) return;
    copy(path + length, leaf, sizeof(leaf));
    HANDLE file = CreateFileA(path, 0x40000000, 1, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1) return;
    combat_discovery_write(&file, route_trial_witness, 32);
    if (file) CloseHandle(file);
}
