/* Formation of friendly leaf sources and groups in the pinned No-CD image. */
#define FRIENDLY_FORMATION_SITE 0x416590
static const u8 friendly_formation_bytes[] = {0x83, 0xec, 0x1c, 0x53, 0x55};
static const u32 friendly_formation_resume __asm__("mnm_friendly_formation_resume")
    __attribute__((used)) = FRIENDLY_FORMATION_SITE + sizeof(friendly_formation_bytes);

enum {
    FORMATION_CALLS, FORMATION_FORWARDED, FORMATION_BLOCKED, FORMATION_DRAWS,
    FORMATION_LEAVES, FORMATION_GROUPS, FORMATION_JOINED, FORMATION_TRANSFERS,
    FORMATION_REGISTERED, FORMATION_OOM, FORMATION_COUNTS,
};
typedef void (THIS *FormationAppend)(u8*, u32, u32, u8* const*);
typedef u8* (THIS *FormationRoot)(const u8*, u32);

static int friendly_formation_enabled;
static char friendly_formation_result[2048];
static u32 friendly_formation_counts[FORMATION_COUNTS];

static int formation_active(u8* source) {
    const u32 mode = get((const void*)SOURCE_MODE);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    put((void*)SOURCE_MODE, 3);
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const int active = next(source, cursor) != 0;
    /* The original always performs the second read, even on an empty source. */
    while (next(source, cursor)) {}
    put((void*)SOURCE_MODE, mode);
    return active;
}

static u8* formation_choose_root(u8* brain, const u8* actor, u8* hint, u32 entry_stack,
                                 int width, int height, int absent) {
    const u8* list = brain + SOURCE_LIST;
    const u32 owner = get(actor + 0x174);
    int owned = 0;
    for (u32 slot = get(list + SOURCE_VECTOR_BEGIN); slot != get(list + SOURCE_VECTOR_END); slot += 4) {
        u8* root = (u8*)get((const void*)slot);
        if (get(root + SOURCE_PARENT))
            continue;
        *hint = formation_active(root);
        if (*hint) {
            const u32 cursor = ((TaskSourceBegin)0x407920)(root);
            const u8* member = ((TaskSourceRead)0x4079f0)(root, cursor);
            owned += get(member + 0x174) == owner;
        }
    }
    if (absent)
        return 0;
    if (owned < (int)get((const void*)0x5d865c)) {
        ++friendly_formation_counts[FORMATION_DRAWS];
        if (!(task_draw() & 1))
            return 0;
    }

    int minimum = 0x7fffffff;
    u8* selected = 0;
    const Kind13Distance distance = (Kind13Distance)0x40a6b0;
    const u32 x = target_refresh_wrap(get(actor + 8), width);
    const u32 y = target_refresh_wrap(get(actor + 12), height);
    const u32 z = get(actor + 16);
    for (u32 slot = get(list + SOURCE_VECTOR_BEGIN); slot != get(list + SOURCE_VECTOR_END); slot += 4) {
        u8* leaf = (u8*)get((const void*)slot);
        const u8* peer = (const u8*)get(leaf + TASK_SOURCE_ACTOR);
        if (!peer)
            continue;
        *hint = formation_active(leaf);
        if (!*hint || get(peer + 0x174) != owner)
            continue;
        const int squared = distance(x, y, z, target_refresh_wrap(get(peer + 8), width),
                                     target_refresh_wrap(get(peer + 12), height), get(peer + 16));
        /* Coordinate construction overwrote the original incoming argument
         * slot with the address of the last temporary at entry ESP minus 68. */
        *hint = (u8)(entry_stack - 68);
        u8* root = ((FormationRoot)0x5183f0)(peer, get(brain));
        if (squared < minimum) {
            minimum = squared;
            selected = root;
        }
    }
    return selected;
}

static void formation_append(u8* vector, u8* node) {
    ((FormationAppend)0x42a340)(vector, get(vector + SOURCE_VECTOR_END), 1, &node);
}

static void formation_initialize_node(u8* node, u32 family, int direct, u8* actor, u8 hint) {
    put(node, family);
    node[4] = direct;
    put(node + SOURCE_RECIPIENT, 0);
    put(node + 0xd, 0);
    put(node + 0x11, 0);
    put(node + 0x15, 0);
    put(node + 0x1d, 0);
    node[0x25] = hint;
    put(node + TASK_SOURCE_BEGIN, 0);
    put(node + TASK_SOURCE_END, 0);
    put(node + 0x31, 0);
    put(node + TASK_SOURCE_ACTOR, (u32)actor);
    put(node + SOURCE_PARENT, 0);
    put(node + 0x3d, 0);
    put(node + TASK_SOURCE_FREE, 0x01010101);
    put(node + TASK_SOURCE_FREE + 4, 0x01010101);
    if (actor) {
        put(node + 9, ~0u);
        put(node + TASK_SOURCE_MODE, 3);
    }
}

static u8* formation_create(u8* brain, u8* actor, u8 hint) {
    u8* node = ((void* (*)(u32))0x597850)(TASK_SOURCE_BYTES);
    if (!node) {
        ++friendly_formation_counts[FORMATION_OOM];
        return 0;
    }
    const u32 family = get(brain);
    formation_initialize_node(node, family, !family, actor, hint);
    formation_append(brain + SOURCE_LIST, node);
    return node;
}

static void formation_attach(u8* parent, u8* child) {
    if (get(parent + TASK_SOURCE_ACTOR) || get(child + SOURCE_PARENT))
        return;
    const u32 previous = get(parent + TASK_SOURCE_BEGIN);
    formation_append(parent + 0x25, child);
    const u32 delta = (get(parent + TASK_SOURCE_BEGIN) - previous) & ~3u;
    for (u32 i = 0; i < 8; ++i) {
        if (!parent[TASK_SOURCE_FREE + i]) {
            u8* cursor = parent + 0x49 + i * 4;
            put(cursor, get(cursor) + delta);
        }
    }
    put(child + SOURCE_PARENT, (u32)parent);
}

static u8* formation_bind(u8* brain, u8* root, u8* leaf, u8 hint) {
    if (!root)
        return leaf;
    if (!get(root + TASK_SOURCE_ACTOR)) {
        formation_attach(root, leaf);
        ++friendly_formation_counts[FORMATION_JOINED];
        return root;
    }
    if ((u32)root == get(brain + SOURCE_CURRENT) || (u32)root == get(brain + SOURCE_OTHER_CURRENT))
        return leaf;
    u8* group = formation_create(brain, 0, hint);
    if (!group)
        return leaf;
    formation_attach(group, root);
    formation_attach(group, leaf);
    ++friendly_formation_counts[FORMATION_GROUPS];
    u8* recipient = (u8*)get(root + SOURCE_RECIPIENT);
    put(group + SOURCE_RECIPIENT, (u32)recipient);
    put(root + SOURCE_RECIPIENT, 0);
    if (recipient) {
        put(recipient + 8, (u32)group);
        ++friendly_formation_counts[FORMATION_TRANSFERS];
    }
    return group;
}

static int formation_try(u8* brain, u8* actor, u32 entry_stack)
    __asm__("mnm_friendly_formation_try") __attribute__((used));
static int formation_try(u8* brain, u8* actor, u32 entry_stack) {
    const u32 error = GetLastError();
    const int width = (int)get((const void*)0x6c5494), height = (int)get((const void*)0x6c5498);
    const int supported = world() && get(brain) <= 1 && readable(actor, 0x8e9) &&
        get(actor + 0x174) < 8 && (int)get((const void*)SOURCE_MODE) <= 3 &&
        width > 0 && height > 0;
    SetLastError(error);
    if (!supported) {
        ++friendly_formation_counts[FORMATION_FORWARDED];
        return 0;
    }
    ++friendly_formation_counts[FORMATION_CALLS];
    const u32 owner = get(actor + 0x174);
    const u8* owner_record = (const u8*)(0x643a80 + owner * 340);
    const int absent = get(owner_record + 12) == ~0u;
    if ((absent && !get(actor + 0x8e5)) || get(owner_record + 4) || get(actor + 0x704) ||
        get(actor + 0xa8) == 22 ||
        ((int)get((const void*)0x6e1f0c) > 1 && owner != get((const void*)0x656634))) {
        ++friendly_formation_counts[FORMATION_BLOCKED];
        return 1;
    }

    /* Until a traversal writes its boolean, the original reads the low byte
     * of the actor argument for the vector's opaque initializer byte. */
    u8 hint = (u8)(u32)actor;
    u8* root = formation_choose_root(brain, actor, &hint, entry_stack, width, height, absent);
    u8* leaf = formation_create(brain, actor, hint);
    if (!leaf)
        return 1;
    ((SourceSetRoot)0x514810)(actor, get(brain), leaf);
    put(leaf + TASK_SOURCE_MODE, 1);
    ++friendly_formation_counts[FORMATION_LEAVES];
    u8* chosen = formation_bind(brain, root, leaf, hint);
    if (!get(chosen + SOURCE_RECIPIENT)) {
        ((void (THIS *)(u8*, u8*))SOURCE_ADMISSION_SITE)(brain, chosen);
        ++friendly_formation_counts[FORMATION_REGISTERED];
    }
    return 1;
}

static void __attribute__((naked)) friendly_formation_entry(void) {
    __asm__ volatile(
        "movl %esp, %eax\n pushl %ecx\n pushl %eax\n pushl 12(%esp)\n pushl %ecx\n"
        "call mnm_friendly_formation_try\n addl $12, %esp\n popl %ecx\n testl %eax, %eax\n"
        "jz 1f\n retl $4\n"
        "1: subl $0x1c, %esp\n pushl %ebx\n pushl %ebp\n jmp *mnm_friendly_formation_resume");
}

static void friendly_formation_configure(void) {
    friendly_formation_enabled = source_queue_configure_site(
        "MNM_FRIENDLY_SOURCE_FORMATION_ACTIVE", "MNM_FRIENDLY_SOURCE_FORMATION_RESULT",
        friendly_formation_result, sizeof(friendly_formation_result), FRIENDLY_FORMATION_SITE,
        friendly_formation_bytes, sizeof(friendly_formation_bytes));
}

static void friendly_formation_close(void) {
    if (friendly_formation_enabled)
        source_queue_write(friendly_formation_result, "MNMFSM01", friendly_formation_counts, FORMATION_COUNTS);
}
