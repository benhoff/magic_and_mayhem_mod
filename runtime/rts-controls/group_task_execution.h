/* Installed kind 12 and kind 13 execution slots in the pinned No-CD image. */
#define KIND12_EXECUTION_SLOT 0x5c5a28
#define KIND13_EXECUTION_SLOT 0x5c5a44
#define KIND12_EXECUTION_ORIGINAL 0x43b290
#define KIND13_EXECUTION_ORIGINAL 0x43c3c0
static const u8 kind12_execution_bytes[] = {0x90, 0xb2, 0x43, 0};
static const u8 kind13_execution_bytes[] = {0xc0, 0xc3, 0x43, 0};

enum {
    KIND12_DESTINATION = 0x177, KIND12_RISK = 0x183,
    KIND13_EXECUTION_LEADER = 0x173, KIND13_EXECUTION_EFFECT = 0x177, KIND13_EXECUTION_RISK = 0x17b,
    GROUP_EXECUTION_EFFECT_ACTIVE = 4, GROUP_EXECUTION_EFFECT_POSITION = 8,
    GROUP_EXECUTION_ACTOR_POSITION = 8, GROUP_EXECUTION_ACTOR_GOAL = 0x96b,
    GROUP_EXECUTION_MOVE_BLOCKED = 0x932,
};
enum {
    KIND12_EXECUTION_CALLS, KIND13_EXECUTION_CALLS, GROUP_EXECUTION_FORWARDED,
    KIND12_EXECUTION_MOVES, KIND12_EXECUTION_STOPS, KIND13_EXECUTION_TARGET_MOVES,
    KIND13_EXECUTION_FOLLOW_MOVES, KIND13_EXECUTION_STOPS, GROUP_EXECUTION_COUNTS,
};

typedef u8 (THIS *GroupExecutionBody)(u8*, u8*, u32, u8*);
typedef u8 (THIS *GroupExecutionSourceQuery)(const u8*);
typedef u8 (THIS *GroupExecutionNear)(u32, u32, u32, u32, u32, u32, u32);
typedef const u8* (THIS *GroupExecutionOwnerActor)(const void*, u32);

static int group_execution_enabled;
static char group_execution_result[2048];
static u32 group_execution_counts[GROUP_EXECUTION_COUNTS];

static u8* group_execution_source(const u8* task, u32 offset) {
    return (u8*)get(task + offset);
}

static int group_execution_admitted(const u8* task, const u8* budget, u32 kind) {
    const u32 error = GetLastError();
    const u32 extent = (kind == 12 ? KIND12_RISK : KIND13_EXECUTION_RISK) + 4;
    const int admitted = world() && !get((const void*)0x6e1f64) &&
        readable(task, extent) && get(task + HOSTILE_KIND) == kind && get(task + HOSTILE_OWNER) < 8 &&
        readable(group_execution_source(task, HOSTILE_SOURCE), TASK_SOURCE_BYTES) && readable(budget, 12) &&
        (kind == 12 ||
         (readable(group_execution_source(task, KIND13_EXECUTION_LEADER), TASK_SOURCE_BYTES) &&
          readable((const void*)get(task + KIND13_EXECUTION_EFFECT), GROUP_EXECUTION_EFFECT_POSITION + 12) &&
          (int)get((const void*)0x6c5494) > 0 && (int)get((const void*)0x6c5498) > 0));
    SetLastError(error);
    return admitted;
}

static int group_execution_owner_retreat(const u8* owner_actor) {
    return owner_actor && ((ExecutionQuery)0x52a3a0)(owner_actor);
}

static const u8* group_execution_owner_actor(const u8* task) {
    return ((GroupExecutionOwnerActor)0x466870)((const void*)0x643a80, get(task + HOSTILE_OWNER));
}

static int group_execution_can_move(const u8* actor) {
    const u8* active = ((ExecutionTask)0x522770)(actor, 1);
    return !active || get(active + HOSTILE_KIND) == 0x3b;
}

static void group_execution_stop(u8* actor, u32 counter) {
    ++group_execution_counts[counter];
    ((ExecutionStop)0x50fef0)(actor, execution_force(actor));
}

static u8 kind12_execution_run(u8* task) {
    const u32 risk_cursor = execution_begin(group_execution_source(task, HOSTILE_SOURCE));
    int retreat_refused = 0;
    for (u8* actor = execution_actor(group_execution_source(task, HOSTILE_SOURCE), risk_cursor); actor;
         actor = execution_actor(group_execution_source(task, HOSTILE_SOURCE), risk_cursor)) {
        if (!retreat_refused)
            retreat_refused = execution_risk_rejected(actor, get(task + KIND12_RISK));
    }
    if (retreat_refused) {
        const u32 cursor = execution_begin(group_execution_source(task, HOSTILE_SOURCE));
        for (u8* actor = execution_actor(group_execution_source(task, HOSTILE_SOURCE), cursor); actor;
             actor = execution_actor(group_execution_source(task, HOSTILE_SOURCE), cursor))
            group_execution_stop(actor, KIND12_EXECUTION_STOPS);
        return 0;
    }

    const u8* owner_actor = group_execution_owner_actor(task);
    if (!((GroupExecutionSourceQuery)0x40ab60)(group_execution_source(task, HOSTILE_SOURCE)) &&
        group_execution_owner_retreat(owner_actor))
        return 0;

    const u32 cursor = execution_begin(group_execution_source(task, HOSTILE_SOURCE));
    for (u8* actor = execution_actor(group_execution_source(task, HOSTILE_SOURCE), cursor); actor;
         actor = execution_actor(group_execution_source(task, HOSTILE_SOURCE), cursor)) {
        if (!group_execution_can_move(actor) || get(actor + GROUP_EXECUTION_MOVE_BLOCKED))
            continue;
        const u8* point = task + KIND12_DESTINATION;
        ++group_execution_counts[KIND12_EXECUTION_MOVES];
        ((ExecutionMove)0x50fd50)(actor, get(point), get(point + 4), get(point + 8), 0, 1, 0);
    }
    return 1;
}

static u32 group_execution_x(const u8* point) {
    return target_refresh_wrap(get(point), (int)get((const void*)0x6c5494));
}

static u32 group_execution_y(const u8* point) {
    return target_refresh_wrap(get(point + 4), (int)get((const void*)0x6c5498));
}

static int kind13_follower_near(const u8* actor, const u8* leader) {
    const u8* point = leader + GROUP_EXECUTION_ACTOR_POSITION;
    const u8* goal = actor + GROUP_EXECUTION_ACTOR_GOAL;
    return ((GroupExecutionNear)0x419920)(5, group_execution_x(point), group_execution_y(point),
        get(point + 8), group_execution_x(goal), group_execution_y(goal), get(goal + 8));
}

static u8 kind13_execution_run(u8* task) {
    /* This iterator supplies one actor. The stock callback leaves its cursor occupied. */
    const u32 leader_cursor = execution_begin(group_execution_source(task, KIND13_EXECUTION_LEADER));
    u8* leader = execution_actor(group_execution_source(task, KIND13_EXECUTION_LEADER), leader_cursor);
    if (!leader)
        return 0;
    int stop = execution_risk_rejected(leader, get(task + KIND13_EXECUTION_RISK));
    if (!stop) {
        if (group_execution_owner_retreat(group_execution_owner_actor(task)))
            return 0;
        stop = !get((const u8*)get(task + KIND13_EXECUTION_EFFECT) + GROUP_EXECUTION_EFFECT_ACTIVE);
    }
    if (stop) {
        group_execution_stop(leader, KIND13_EXECUTION_STOPS);
        return 0;
    }

    const u32 cursor = execution_begin(group_execution_source(task, HOSTILE_SOURCE));
    for (u8* actor = execution_actor(group_execution_source(task, HOSTILE_SOURCE), cursor); actor;
         actor = execution_actor(group_execution_source(task, HOSTILE_SOURCE), cursor)) {
        const int first = actor == leader;
        if ((first && !group_execution_can_move(actor)) ||
            (!execution_wizard(actor) && execution_busy(actor)) ||
            get(actor + GROUP_EXECUTION_MOVE_BLOCKED) ||
            (!first && kind13_follower_near(actor, leader)))
            continue;
        const u32 adjust = ((GroupExecutionSourceQuery)0x40ac70)(group_execution_source(task, HOSTILE_SOURCE));
        const u8* point = first ?
            (const u8*)get(task + KIND13_EXECUTION_EFFECT) + GROUP_EXECUTION_EFFECT_POSITION :
            leader + GROUP_EXECUTION_ACTOR_POSITION;
        ++group_execution_counts[first ? KIND13_EXECUTION_TARGET_MOVES : KIND13_EXECUTION_FOLLOW_MOVES];
        ((ExecutionMove)0x50fd50)(actor, group_execution_x(point), group_execution_y(point),
                                 get(point + 8), 0, adjust, 0);
    }
    return 1;
}

#define DEFINE_GROUP_EXECUTION_ENTRY(number, original, count) \
    static u8 THIS kind##number##_execution_entry(u8* task, u8* rows, u32 tick, u8* budget) { \
        if (!group_execution_admitted(task, budget, number)) { \
            ++group_execution_counts[GROUP_EXECUTION_FORWARDED]; \
            return ((GroupExecutionBody)original)(task, rows, tick, budget); \
        } \
        ++group_execution_counts[count]; \
        put(budget + 8, get(budget + 8) - 8); \
        return kind##number##_execution_run(task); \
    }
DEFINE_GROUP_EXECUTION_ENTRY(12, KIND12_EXECUTION_ORIGINAL, KIND12_EXECUTION_CALLS)
DEFINE_GROUP_EXECUTION_ENTRY(13, KIND13_EXECUTION_ORIGINAL, KIND13_EXECUTION_CALLS)
#undef DEFINE_GROUP_EXECUTION_ENTRY

static void group_execution_configure(void) {
    group_execution_enabled = source_queue_configure_site(
        "MNM_GROUP_TASK_EXECUTION_ACTIVE", "MNM_GROUP_TASK_EXECUTION_RESULT",
        group_execution_result, sizeof(group_execution_result), KIND12_EXECUTION_SLOT,
        kind12_execution_bytes, sizeof(kind12_execution_bytes)) &&
        same(KIND13_EXECUTION_SLOT, kind13_execution_bytes, sizeof(kind13_execution_bytes));
}

static void group_execution_close(void) {
    if (group_execution_enabled)
        source_queue_write(group_execution_result, "MNMGTE01", group_execution_counts, GROUP_EXECUTION_COUNTS);
}
