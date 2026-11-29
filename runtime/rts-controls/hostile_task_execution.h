/* The kind 6 active-body slot for the pinned No-CD executable. */
#define HOSTILE_EXECUTION_SLOT 0x5c5980
#define HOSTILE_EXECUTION_ORIGINAL 0x432900
static const u8 hostile_execution_slot_bytes[] = {0x00, 0x29, 0x43, 0x00};

enum {
    EXECUTION_TARGETS = 0x16f, EXECUTION_RISK = 0x173,
    EXECUTION_THREAT = 0x91e, EXECUTION_OWNER_ROW = 48,
    EXECUTION_TARGET_LIMIT = 125,
};

typedef u32 (THIS *ExecutionBody)(u8*, u8*, u32, u8*);
typedef u32 (THIS *ExecutionQuery)(const u8*);
typedef u32 (THIS *ExecutionPower)(const u8*, u32);
typedef const u8* (THIS *ExecutionTask)(const u8*, u32);
typedef const u8* (THIS *ExecutionOpponent)(const u8*);
typedef u32 (THIS *ExecutionRefresh)(u8*, u8*, u32, u32);
typedef void (THIS *ExecutionCoordinate)(u32*, u32);
typedef int (WIN *ExecutionDistance)(u32, u32, u32, u32, u32, u32);
typedef void (THIS *ExecutionAttack)(u8*, const u8*);
typedef void (THIS *ExecutionMove)(u8*, u32, u32, u32, u32, u32, u32);
typedef void (THIS *ExecutionStop)(u8*, u32);

static int hostile_execution_enabled;
static char hostile_execution_result_path[2048];
static u32 execution_applied, execution_grouped, execution_attacks, execution_moves;
static u32 execution_stops, execution_blocked, execution_completed, execution_forwarded;
static u32* const execution_assigned = (u32*)0x5fbd28;
static const TaskSourceBegin execution_begin = (TaskSourceBegin)0x407920;
static const TaskSourceRead execution_actor = (TaskSourceRead)0x4079f0;
static const GroupNext execution_leaf = (GroupNext)0x407a80;

enum ExecutionSourceKind { EXECUTION_UNSUPPORTED, EXECUTION_MELEE, EXECUTION_WIZARD };

static int execution_wizard_class(u32 actor_class) {
    return !actor_class || actor_class - 24 < 3;
}

static int execution_wizard(const u8* actor) {
    return execution_wizard_class(get((const void*)get(actor + 0xac)));
}

static enum ExecutionSourceKind execution_leaf_kind(const u8* leaf, u32 owner) {
    if (!readable(leaf, 0x8d) || get(leaf + GROUP_BEGIN) != get(leaf + GROUP_END))
        return EXECUTION_UNSUPPORTED;
    const u8* actor = owner_task_hostile_actor(leaf);
    if (!actor || get(actor + 0x174) != owner || (get(actor + 0xa8) == 18 && get(actor + 0x108)))
        return EXECUTION_UNSUPPORTED;
    const u8* config = (const u8*)get(actor + 0xac);
    if (!readable(config, 0x38))
        return EXECUTION_UNSUPPORTED;
    const u32 actor_class = get(config);
    if (execution_wizard_class(actor_class))
        return EXECUTION_WIZARD;
    if (actor_class < 24 && !get(config + 0x34))
        return EXECUTION_MELEE;
    return EXECUTION_UNSUPPORTED;
}

static enum ExecutionSourceKind execution_source_kind(const u8* task, const u8* rows,
                                                       const u8* budget, u32* count) {
    if (!world() || get((void*)0x6e1f64) || !owner_task_float_mode() ||
        !readable(task, EXECUTION_RISK + 4) || get(task) != INSTALL_KIND6_VTABLE ||
        get(task + 4) != 6 || get(task + INSTALL_OWNER) >= 8 ||
        !readable(rows, 8 * EXECUTION_OWNER_ROW) || !readable(budget, 12) ||
        !readable((const void*)get(task + EXECUTION_TARGETS), 0x8d))
        return EXECUTION_UNSUPPORTED;

    const u8* source = (const u8*)get(task + INSTALL_SOURCE);
    if (!readable(source, 0x8d) || get(source + 5) != (u32)task || get(source + GROUP_PARENT))
        return EXECUTION_UNSUPPORTED;
    const u32 owner = get(task + INSTALL_OWNER);
    const u32 begin = get(source + GROUP_BEGIN), end = get(source + GROUP_END);
    *count = 1;
    if (begin == end)
        return execution_leaf_kind(source, owner);
    if (get(source + GROUP_ACTOR) || end < begin || (end - begin) % 4 ||
        end - begin > EXECUTION_TARGET_LIMIT * 4 || !readable((const void*)begin, end - begin))
        return EXECUTION_UNSUPPORTED;

    const u8* first = (const u8*)get((const void*)begin);
    const enum ExecutionSourceKind kind = execution_leaf_kind(first, owner);
    if (!kind || get(first + GROUP_PARENT) != (u32)source)
        return EXECUTION_UNSUPPORTED;
    for (u32 slot = begin + 4; slot != end; slot += 4) {
        const u8* leaf = (const u8*)get((const void*)slot);
        if (execution_leaf_kind(leaf, owner) != kind || get(leaf + GROUP_PARENT) != (u32)source)
            return EXECUTION_UNSUPPORTED;
    }
    *count = (end - begin) / 4;
    return kind;
}

static int execution_busy(const u8* actor) {
    return get(actor + 0x664) || get(actor + 0x668) || get(actor + 0x164);
}

static int execution_risk_rejected(const u8* actor, u32 risk) {
    const ExecutionPower power = (ExecutionPower)0x523240;
    const u32 raw = power(actor, 0);
    const u32 net = power(actor, 1);
    const u32 percent = get((const void*)0x5faf1c);
    return (int)(raw - risk) > (int)(percent * (raw - net)) / 100;
}

static u32 execution_force(const u8* actor) {
    return (int)get(actor + 0x90e) > 0 && get(actor + 0xa8) != 18;
}

static void execution_stop(u8* actor) {
    ++execution_stops;
    ((ExecutionStop)0x50fef0)(actor, execution_force(actor));
}

static int execution_squared_distance(const u8* actor, const u8* root, int wizard) {
    u32 x = get(actor + 8), y = get(actor + 12);
    if (wizard) {
        ((ExecutionCoordinate)0x40e290)(&x, x);
        ((ExecutionCoordinate)0x40e8a0)(&y, y);
    }
    return ((ExecutionDistance)0x40a6b0)(x, y, get(actor + 16),
        get(root + GROUP_X), get(root + GROUP_Y), get(root + GROUP_Z));
}

static int execution_distance(int squared) {
    int distance;
    __asm__ volatile("fildl %1\n fsqrt\n movl $0x59bee0, %%eax\n call *%%eax"
                     : "=a"(distance) : "m"(squared) : "ecx", "edx", "cc", "memory", "st");
    return distance;
}

static int execution_spread(int near, int far, int count) {
    const u32 sum = (u32)near + (u32)far;
    return (int)((u32)far - (u32)near) > count + 1 ? (int)(sum * sum) / 4 : 0;
}

static int execution_ranged(const u8* actor) {
    return get((const u8*)get(actor + 0xac) + 0x34) != 0;
}

static int execution_priority(const u8* actor, const u8* target, u32 owner) {
    const u32 health = get(target + 0xe4);
    const u32 threat = get(target + EXECUTION_THREAT) - execution_assigned[get(target)];
    int priority = (int)((threat * 1000u) / (health * health));
    if (!get(actor + 0xf8) && get(target + 0xf8))
        priority /= 2;
    const ExecutionQuery attacks = (ExecutionQuery)0x505cf0;
    if (execution_wizard(target)) {
        priority = (int)((u32)priority * 4);
        if (!execution_busy(actor) && (int)attacks((const u8*)get(actor + 0xac)) > 0)
            priority = (int)((u32)priority * 2);
    }
    const u8* opponent = ((ExecutionOpponent)0x52a310)(target);
    if (opponent && get(opponent + 0x174) == owner) {
        if (execution_wizard(opponent))
            priority = (int)((u32)priority * 4);
        if (execution_busy(opponent) && (int)attacks((const u8*)get(opponent + 0xac)) > 0)
            priority = (int)((u32)priority * 2);
    }
    return priority;
}

static const u8* execution_target(const u8* actor, u8* root, u32 owner) {
    int best = (-2147483647 - 1);
    const u8* target = 0;
    const u32 cursor = execution_begin(root);
    for (u8* leaf = execution_leaf(root, cursor); leaf; leaf = execution_leaf(root, cursor)) {
        const u8* candidate = (const u8*)get(leaf + GROUP_ACTOR);
        const int priority = execution_priority(actor, candidate, owner);
        if (priority > best) {
            best = priority;
            target = candidate;
        }
    }
    return target;
}

static u32 hostile_execution_run(u8* task, u8* rows, u32 tick, u8* budget, int wizard) {
    u8* source = (u8*)get(task + INSTALL_SOURCE);
    put(budget + 8, get(budget + 8) - 8);

    int rejected = 0;
    u32 cursor = execution_begin(source);
    for (const u8* actor = execution_actor(source, cursor); actor; actor = execution_actor(source, cursor)) {
        if (!rejected)
            rejected = execution_risk_rejected(actor, get(task + EXECUTION_RISK));
    }
    if (rejected) {
        cursor = execution_begin(source);
        for (u8* actor = (u8*)execution_actor(source, cursor); actor;
             actor = (u8*)execution_actor(source, cursor))
            execution_stop(actor);
        return 0;
    }

    const u32 owner = get(task + INSTALL_OWNER);
    const u8* owner_actor = ((InstallOwnerActor)0x466870)((void*)0x643a80, owner);
    if (owner_actor && ((ExecutionQuery)0x52a3a0)(owner_actor))
        return 0;
    u8* root = (u8*)get(task + EXECUTION_TARGETS);
    if (!(u8)((ExecutionRefresh)0x407c10)(root, rows + EXECUTION_OWNER_ROW * owner, tick, owner))
        return 0;

    const int count = (int)((ExecutionQuery)0x4078f0)(source);
    int minimum = 2147483647, furthest = 0;
    int close_minimum = 2147483647, close_maximum = 0;
    cursor = execution_begin(source);
    for (const u8* actor = execution_actor(source, cursor); actor; actor = execution_actor(source, cursor)) {
        const int distance = execution_squared_distance(actor, root, wizard);
        if (distance < minimum)
            minimum = distance;
        if (!wizard && distance > furthest)
            furthest = distance;
        if (wizard && !execution_ranged(actor)) {
            if (distance < close_minimum)
                close_minimum = distance;
            if (distance > close_maximum)
                close_maximum = distance;
        }
    }

    /* The farthest non-wizard distance also sets the original wizard
       stand-off threshold. Both are zero in a homogeneous wizard source.
       The non-ranged range applies when attacking. */
    const int near = execution_distance(minimum), far = execution_distance(furthest);
    const int spread = execution_spread(near, far, count);
    int attack_spread = spread;
    if (wizard) {
        const int close_near = execution_distance(close_minimum), close_far = execution_distance(close_maximum);
        attack_spread = execution_spread(close_near, close_far, count);
    }
    if (minimum <= 9 && !((ExecutionQuery)0x4078a0)(root))
        return 0;

    for (u32 i = 0; i < EXECUTION_TARGET_LIMIT; ++i)
        execution_assigned[i] = 0;
    cursor = execution_begin(source);
    for (u8* leaf = execution_leaf(source, cursor); leaf; leaf = execution_leaf(source, cursor)) {
        u8* actor = (u8*)get(leaf + GROUP_ACTOR);
        const u8* other = ((ExecutionTask)0x522770)(actor, 1);
        if ((other && get(other + 4) != 0x3b) || (!wizard && execution_busy(actor)) || get(actor + 0x932)) {
            ++execution_blocked;
            continue;
        }
        const u8* target = execution_target(actor, root, owner);
        const int distance = execution_squared_distance(actor, root, wizard);
        const int stop = target && wizard ? (!execution_ranged(actor) && distance < attack_spread) :
                                           distance < spread;
        if (stop) {
            execution_stop(actor);
        } else if (target) {
            execution_assigned[get(target)] += get(actor + EXECUTION_THREAT);
            ++execution_attacks;
            ((ExecutionAttack)0x50af10)(actor, target);
        } else {
            const u32 adjust = (u8)((ExecutionQuery)0x40ac70)(source);
            ++execution_moves;
            ((ExecutionMove)0x50fd50)(actor, get(root + GROUP_X), get(root + GROUP_Y),
                get(root + GROUP_Z), execution_force(actor), adjust, 0);
        }
    }
    return 1;
}

static u32 THIS hostile_execution_entry(u8* task, u8* rows, u32 tick, u8* budget) {
    const u32 error = GetLastError();
    u32 count;
    const enum ExecutionSourceKind kind = execution_source_kind(task, rows, budget, &count);
    const int wizard = kind == EXECUTION_WIZARD;
    const int admitted = kind && (!wizard || ((int)get((const void*)0x6c5494) > 0 &&
                                             (int)get((const void*)0x6c5498) > 0));
    SetLastError(error);
    if (!admitted) {
        ++execution_forwarded;
        return ((ExecutionBody)HOSTILE_EXECUTION_ORIGINAL)(task, rows, tick, budget);
    }
    ++execution_applied;
    execution_grouped += count > 1;
    const u32 active = hostile_execution_run(task, rows, tick, budget, wizard);
    ((void (*)(void*))0x597870)(0);
    execution_completed += !active;
    return active;
}

static void hostile_execution_configure(void) {
    char active[2];
    hostile_execution_enabled = 0;
    hostile_execution_result_path[0] = 0;
    if (selection_only || GetEnvironmentVariableA("MNM_HOSTILE_TASK_EXECUTION_ACTIVE", active, 2) != 1 ||
        active[0] != '1' || !same(HOSTILE_EXECUTION_SLOT, hostile_execution_slot_bytes,
                                  sizeof(hostile_execution_slot_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_TASK_EXECUTION_RESULT",
        hostile_execution_result_path, sizeof(hostile_execution_result_path));
    if (length >= sizeof(hostile_execution_result_path))
        hostile_execution_result_path[0] = 0;
    hostile_execution_enabled = 1;
}

static void hostile_execution_close(void) {
    if (!hostile_execution_enabled || !hostile_execution_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_execution_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {0x414d4e4d, 0x31304554, /* MNMATE01 */
        execution_applied, execution_grouped, execution_attacks, execution_moves,
        execution_stops, execution_blocked, execution_completed, execution_forwarded};
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
