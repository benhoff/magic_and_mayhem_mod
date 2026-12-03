/* Observe one ordinary source across the primary evaluator and scheduler.
 * Each record carries stable game IDs and copies of the proposal or order. */
#define KIND6_JOURNEY_LIMIT 2048u
typedef struct {
    u32 stage, world, tick, clock, owner, actor, type, serial, route;
    u32 target, risk, duration, value, budget_before, budget_after, result;
    u32 position[3], order[5], new_order[5], features[MNM_KIND6_FEATURES];
} Kind6Journey;

static Kind6Journey kind6_journey[KIND6_JOURNEY_LIMIT];
static u32 kind6_journey_count, kind6_journey_dropped;
static u32 kind6_journey_install_protect;

static const u8* kind6_journey_actor(const u8* source) {
    if (!readable(source, 0x8d) || get(source + GROUP_BEGIN) != get(source + GROUP_END) ||
        get(source + GROUP_PARENT))
        return 0;
    const u8* actor = (const u8*)get(source + GROUP_ACTOR);
    if (!readable(actor, 0x977) || !get(actor + 4) || !get(actor + 0xe4))
        return 0;
    return execution_leaf_kind(source, get(actor + FEATURE_OWNER)) == EXECUTION_MELEE ? actor : 0;
}

static Kind6Journey* kind6_journey_row(u32 stage, u32 tick, const u8* actor) {
    if (kind6_journey_count == KIND6_JOURNEY_LIMIT) {
        ++kind6_journey_dropped;
        return 0;
    }
    Kind6Journey* row = kind6_journey + kind6_journey_count++;
    row->stage = stage;
    row->world = get((const void*)0x6c4830);
    row->tick = tick;
    row->clock = GetTickCount();
    row->owner = get(actor + FEATURE_OWNER);
    row->actor = get(actor);
    row->type = get(actor + FEATURE_TYPE);
    return row;
}

static void kind6_journey_step(u32 stage, const Kind6Timing* timing, const u8* source) {
    if (!kind6_journey_active)
        return;
    const u8* actor = kind6_journey_actor(source);
    Kind6Journey* row = actor ? kind6_journey_row(stage, timing->tick, actor) : 0;
    if (row) {
        row->route = timing->route;
        row->budget_before = timing->before;
        row->budget_after = timing->after;
        row->result = timing->result;
    }
}

static void kind6_journey_offer(const Kind6Timing* timing, const u8* task,
                                const u8* source, const u8* features) {
    if (!kind6_journey_active)
        return;
    const u8* actor = kind6_journey_actor(source);
    const u8* target = (const u8*)get(task + HOSTILE_TARGET);
    if (!actor || !readable(target, GROUP_REGION + 4))
        return;
    Kind6Journey* row = kind6_journey_row(KIND6_OFFER, timing->tick, actor);
    if (!row)
        return;
    row->route = timing->route;
    row->target = get(target + GROUP_REGION);
    row->risk = get(task + HOSTILE_RISK);
    row->duration = get(task + HOSTILE_LIFETIME);
    row->value = timing->score;
    row->budget_before = timing->before;
    row->budget_after = timing->after;
    copy(row->features, features, sizeof(row->features));
}

static void THIS kind6_journey_installed(u8* brain, u8* source) {
    const u32 before = GetLastError();
    const int capture = GetCurrentThreadId() == kind6_thread &&
        (((u32)brain == KIND6_PRIMARY && world()) || kind6_journey_quick()) &&
        readable(source, 9) && !get(source + 5);
    SetLastError(before);
    ((OriginalTaskInstall)HOSTILE_INSTALL_ORIGINAL)(brain, source);
    const u32 error = GetLastError();
    if (capture) {
        const u8* actor = kind6_journey_actor(source);
        const u8* task = actor ? (const u8*)get(source + 5) : 0;
        const u8* features;
        if (task && hostile_install_kind(task) == 6 && get(task + INSTALL_SOURCE) == (u32)source &&
            kind6_fixed_vector(task + WINNER_SAVED_FEATURES, MNM_KIND6_FEATURES, 4, &features)) {
            const u8* target = (const u8*)get(task + WINNER_SAVED_ROOT);
            Kind6Journey* row = readable(target, GROUP_REGION + 4)
                ? kind6_journey_row(KIND6_INSTALL, get(task + INSTALL_START), actor) : 0;
            if (row) {
                row->serial = get(task + INSTALL_SERIAL);
                row->target = get(target + GROUP_REGION);
                row->risk = get(task + WINNER_SAVED_RISK);
                row->duration = get(task + INSTALL_EXPIRY) - row->tick;
                row->value = get(task + INSTALL_VALUE);
                copy(row->features, features, sizeof(row->features));
            }
        }
    }
    SetLastError(error);
}

/* Normalize the 520790 order representation to type, destination and target
 * actor ID, with UINT32_MAX for an absent target. Discard the raw pointer. */
typedef const u32* (THIS *Kind6Order)(const u8*, u32*);
static void kind6_journey_order(const u8* actor, u32 order[5]) {
    u32 scratch[5];
    const u32* fields = ((Kind6Order)0x520790)(actor, scratch);
    copy(order, fields, 5 * sizeof(u32));
    if (order[0] == 3) {
        const u8* target = (const u8*)order[4];
        order[4] = readable(target, 4) ? get(target) : -1u;
    } else {
        order[4] = 0;
    }
}

static u32 THIS kind6_journey_execute(u8* task, u8* memory, u32 tick, u8* budget) {
    const u32 before = GetLastError();
    const u8* actor = 0;
    Kind6Journey* row = 0;
    if (GetCurrentThreadId() == kind6_thread && (world() || kind6_journey_quick()) &&
        hostile_install_kind(task) == 6) {
        const u8* source = (const u8*)get(task + INSTALL_SOURCE);
        actor = kind6_journey_actor(source);
        if (actor && get(source + 5) == (u32)task)
            row = kind6_journey_row(KIND6_EXECUTE, tick, actor);
        if (row) {
            row->serial = get(task + INSTALL_SERIAL);
            row->budget_before = get(budget + 8);
            copy(row->position, actor + 8, sizeof(row->position));
            kind6_journey_order(actor, row->order);
        }
    }
    SetLastError(before);
    const u32 result = ((ExecutionBody)HOSTILE_EXECUTION_ORIGINAL)(task, memory, tick, budget);
    const u32 after = GetLastError();
    if (row) {
        row->result = result & 255;
        row->budget_after = get(budget + 8);
        if (readable(actor, 0x977) && get(actor) == row->actor)
            kind6_journey_order(actor, row->new_order);
        else
            row->new_order[0] = -1u;
    }
    SetLastError(after);
    return result;
}

static void kind6_journey_begin(void) {
    char setting[2];
    if (GetEnvironmentVariableA("MNM_OWNER_KIND6_JOURNEY", setting, sizeof(setting)) != 1 ||
        setting[0] != '1' || !same(HOSTILE_EXECUTION_SLOT, hostile_execution_slot_bytes, 4) ||
        !same(HOSTILE_INSTALL_CALL, hostile_install_call_bytes, sizeof(hostile_install_call_bytes)))
        return;
    if (!kind6_set_slot(HOSTILE_EXECUTION_SLOT, (u32)&kind6_journey_execute))
        return;
    if (!VirtualProtect((void*)HOSTILE_INSTALL_CALL, sizeof(hostile_install_call_bytes), 0x40,
                        &kind6_journey_install_protect)) {
        kind6_set_slot(HOSTILE_EXECUTION_SLOT, HOSTILE_EXECUTION_ORIGINAL);
        return;
    }
    u32 ignored;
    put((void*)(HOSTILE_INSTALL_CALL + 1), (u32)&kind6_journey_installed - HOSTILE_INSTALL_CALL - 5);
    FlushInstructionCache(GetCurrentProcess(), (void*)HOSTILE_INSTALL_CALL, sizeof(hostile_install_call_bytes));
    VirtualProtect((void*)HOSTILE_INSTALL_CALL, sizeof(hostile_install_call_bytes),
                   kind6_journey_install_protect, &ignored);
    kind6_journey_active = 1;
}

static void kind6_journey_end(void) {
    if (!kind6_journey_active)
        return;
    kind6_set_slot(HOSTILE_EXECUTION_SLOT, HOSTILE_EXECUTION_ORIGINAL);
    u32 protect, ignored;
    if (VirtualProtect((void*)HOSTILE_INSTALL_CALL, sizeof(hostile_install_call_bytes), 0x40, &protect)) {
        copy((void*)HOSTILE_INSTALL_CALL, hostile_install_call_bytes, sizeof(hostile_install_call_bytes));
        FlushInstructionCache(GetCurrentProcess(), (void*)HOSTILE_INSTALL_CALL, sizeof(hostile_install_call_bytes));
        VirtualProtect((void*)HOSTILE_INSTALL_CALL, sizeof(hostile_install_call_bytes), protect, &ignored);
    }
    HANDLE file = CreateFileA("owner-kind6-journey-v1.bin", 0x40000000, 1, 0, 1, 0x80, 0);
    if (file != (HANDLE)-1) {
        const u32 header[] = {0x314a364b, 1, sizeof(Kind6Journey), kind6_mode,
                              kind6_journey_count, kind6_journey_dropped};
        u32 written;
        if (WriteFile(file, header, sizeof(header), &written, 0) && written == sizeof(header))
            WriteFile(file, kind6_journey, kind6_journey_count * sizeof(*kind6_journey), &written, 0);
        CloseHandle(file);
    }
}
