/* Generate the merge shortlist and first split in the original 0x423590 stage loop. */
#define FRIENDLY_PROPOSAL_SHORTLIST_SITE 0x423be0
#define FRIENDLY_PROPOSAL_SPLIT_SITE 0x423fcb
#define FRIENDLY_PROPOSAL_COMBINE_SITE 0x4245d6

static const u8 friendly_proposal_shortlist_bytes[] = {0x8b, 0xab, 0xe9, 0x1d, 1, 0};
static const u8 friendly_proposal_split_bytes[] = {0x8b, 0x8c, 0x24, 0xf4, 0, 0, 0};
static const u8 friendly_proposal_combine_bytes[] = {0x8d, 0xb3, 0xa6, 0x1e, 1, 0};

#define PROPOSAL_CONTINUATION(symbol, address) \
    static const u32 symbol __asm__(#symbol) __attribute__((used)) = address
PROPOSAL_CONTINUATION(mnm_proposal_shortlist_original, 0x423be6);
PROPOSAL_CONTINUATION(mnm_proposal_shortlist_chosen, 0x423e11);
PROPOSAL_CONTINUATION(mnm_proposal_split_original, 0x423fd2);
PROPOSAL_CONTINUATION(mnm_proposal_combine_original, 0x4245dc);
PROPOSAL_CONTINUATION(mnm_proposal_combine_ready, 0x424687);
PROPOSAL_CONTINUATION(mnm_proposal_advance, 0x423b36);
PROPOSAL_CONTINUATION(mnm_proposal_finish, 0x4247b3);
#undef PROPOSAL_CONTINUATION

enum {
    PROPOSAL_ROOTS = 0x11de5, PROPOSAL_DISTANCE_MAP = 0x11df5,
    PROPOSAL_NODES = 0x11e05, PROPOSAL_SPEED_MAP = 0x11e15, PROPOSAL_MAP_HEAD = 4,
    PROPOSAL_MAP_SIZE = 12, PROPOSAL_RECORD_VALUE = 16,
    PROPOSAL_PARTITION_INDEX = 0x11fcc, PROPOSAL_SPLIT_COUNT = 0x11ea2,
    PROPOSAL_WORK_ROOT = 0x11ea6, PROPOSAL_SPLIT_ROOT = 0x11f33,
    PROPOSAL_SAVED_BEST = 0x11fc0, PROPOSAL_SPLIT_PHASE = 0x11fc4,
    PROPOSAL_BIAS = 0x11fd0,
    PROPOSAL_FRAME_MEMBERS = 0x34, PROPOSAL_FRAME_SOURCE = 0xf4,
};
enum {
    PROPOSAL_SHORTLISTS, PROPOSAL_MATCHES, PROPOSAL_DRAWS, PROPOSAL_SPLITS,
    PROPOSAL_LEAVES, PROPOSAL_COMBINED, PROPOSAL_FORWARDED, PROPOSAL_OOM, PROPOSAL_COUNTS,
};
enum { PROPOSAL_ORIGINAL, PROPOSAL_NATIVE, PROPOSAL_ABORT };

typedef int (THIS *ProposalDistance)(u8*, u8*, u8*);
typedef int (THIS *ProposalSpeed)(const u8*, u32);
typedef void (THIS *ProposalMapInsert)(u8*, u32*, const u32*);
typedef void (__attribute__((fastcall)) *ProposalMapStep)(u32*);
typedef void (THIS *ProposalEraseRange)(u8*, u32, u32);

static int friendly_proposals_enabled;
static char friendly_proposals_result[2048];
static u32 friendly_proposals_counts[PROPOSAL_COUNTS];

static int proposal_admitted(const u8* brain) {
    const u32 error = GetLastError();
    const int allowed = world() && get(brain) <= 1 &&
        (int)get((const void*)SOURCE_MODE) <= 3 &&
        get((const void*)0x5c5340) == 1 && get((const void*)0x5c5344) == 1;
    SetLastError(error);
    if (!allowed)
        ++friendly_proposals_counts[PROPOSAL_FORWARDED];
    return allowed;
}

static u8* proposal_first_actor(u8* source) {
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    return ((TaskSourceRead)0x4079f0)(source, cursor);
}

static int proposal_build_shortlist(u8* brain, u8* frame)
    __asm__("mnm_proposal_build_shortlist") __attribute__((used));
static int proposal_build_shortlist(u8* brain, u8* frame) {
    if (!proposal_admitted(brain))
        return PROPOSAL_ORIGINAL;
    const u8* roots = brain + PROPOSAL_ROOTS;
    u8* map = brain + PROPOSAL_DISTANCE_MAP;
    u8* source = (u8*)get(frame + PROPOSAL_FRAME_SOURCE);
    for (u32 slot = get(roots + SOURCE_VECTOR_BEGIN); slot != get(roots + SOURCE_VECTOR_END); slot += 4) {
        u8* peer = (u8*)get((const void*)slot);
        frame[FRIENDLY_FRAME_TAG] = formation_active(peer);
        if (!frame[FRIENDLY_FRAME_TAG] || peer == source || get(peer + SOURCE_PARENT))
            continue;
        const u32 owner = get(proposal_first_actor(peer) + 0x174);
        if (owner != get(proposal_first_actor(source) + 0x174))
            continue;
        const u32 key = ((ProposalDistance)0x429270)(brain, source, peer);
        const u32 item[] = {key, (u32)peer};
        u32 inserted[2];
        ((ProposalMapInsert)0x42b820)(map, inserted, item);
        ++friendly_proposals_counts[PROPOSAL_MATCHES];
    }

    /* The map keeps the first value at each distance. Sample one of the
     * first two distinct entries, consuming a draw even for a singleton. */
    u8* shortlist = brain + PROPOSAL_NODES;
    const u32 end = get(map + PROPOSAL_MAP_HEAD);
    u32 entry = get((const void*)end);
    for (u32 i = 0; entry != end && i < 2; ++i) {
        friendly_append(shortlist, (u8*)get((const u8*)entry + PROPOSAL_RECORD_VALUE));
        ((ProposalMapStep)0x42dfe0)(&entry);
    }
    const u32 begin = get(shortlist + SOURCE_VECTOR_BEGIN);
    const u32 finish = get(shortlist + SOURCE_VECTOR_END);
    const u32 count = (finish - begin) / 4;
    if (count) {
        u32* selected = (u32*)(begin + 4 * (task_draw() % count));
        const u32 first = get((const void*)begin);
        put((void*)begin, get(selected));
        put(selected, first);
        ++friendly_proposals_counts[PROPOSAL_DRAWS];
        if (count > 1)
            ((ProposalEraseRange)0x4297b0)(shortlist, begin + 4, finish);
    }
    ++friendly_proposals_counts[PROPOSAL_SHORTLISTS];
    return PROPOSAL_NATIVE;
}

static void proposal_split_partition(u8* brain, u8* source) {
    u8* speeds = brain + PROPOSAL_SPEED_MAP;
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    u32 position = 0;
    for (const u8* actor = next(source, cursor); actor; actor = next(source, cursor)) {
        const u8* definition = (const u8*)get(actor + SOURCE_ACTOR_DEFINITION);
        const u32 speed = ((ProposalSpeed)0x520620)(actor, get(definition + 0x589));
        const u32 item[] = {speed, position++};
        u32 inserted[2];
        ((ProposalMapInsert)0x42b940)(speeds, inserted, item);
    }
    u8* mask = brain + FRIENDLY_PARTITIONS;
    for (u32 i = 0; i < FRIENDLY_PARTITION_BYTES; ++i)
        mask[i] = 0;
    u32 entry = get(speeds + PROPOSAL_MAP_HEAD);
    const u32 selected = (get(speeds + PROPOSAL_MAP_SIZE) + 1) / 2;
    for (u32 i = 0; i < selected; ++i) {
        ((ProposalMapStep)0x42e2c0)(&entry);
        mask[get((const u8*)entry + PROPOSAL_RECORD_VALUE)] = 1;
    }
}

static int proposal_build_split(u8* brain, u8* frame)
    __asm__("mnm_proposal_build_split") __attribute__((used));
static int proposal_build_split(u8* brain, u8* frame) {
    if (!proposal_admitted(brain))
        return PROPOSAL_ORIGINAL;
    const u32 count = get(frame + PROPOSAL_FRAME_MEMBERS);
    if (count < 2 || count > FRIENDLY_PARTITION_BYTES ||
        get(brain + PROPOSAL_SPLIT_COUNT) != 1) {
        ++friendly_proposals_counts[PROPOSAL_FORWARDED];
        return PROPOSAL_ORIGINAL;
    }

    u8* source = (u8*)get(frame + PROPOSAL_FRAME_SOURCE);
    proposal_split_partition(brain, source);
    put(brain + PROPOSAL_PARTITION_INDEX, 0);
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    u32 position = 0;
    for (u8* actor = next(source, cursor); actor; actor = next(source, cursor)) {
        u8* leaf = ((void* (*)(u32))0x597850)(FRIENDLY_NODE_BYTES);
        if (!leaf) {
            while (next(source, cursor)) {}
            ++friendly_proposals_counts[PROPOSAL_OOM];
            return PROPOSAL_ABORT;
        }
        formation_initialize_node(leaf, get(brain), 0, actor, frame[FRIENDLY_FRAME_TAG]);
        formation_append(brain + PROPOSAL_NODES, leaf);
        u8* group = brain + (brain[FRIENDLY_PARTITIONS + position++] ? PROPOSAL_SPLIT_ROOT : PROPOSAL_WORK_ROOT);
        friendly_attach(group, leaf);
        ++friendly_proposals_counts[PROPOSAL_LEAVES];
    }
    put(brain + PROPOSAL_SAVED_BEST, get(brain + TASK_BEST));
    put(brain + TASK_BEST, 0xc0000000);
    put(brain + PROPOSAL_BIAS, 0);
    put(brain + PROPOSAL_SPLIT_PHASE, 0);
    ++friendly_proposals_counts[PROPOSAL_SPLITS];
    return PROPOSAL_NATIVE;
}

static int proposal_combine(u8* brain, u8* frame)
    __asm__("mnm_proposal_combine") __attribute__((used));
static int proposal_combine(u8* brain, u8* frame) {
    if (!proposal_admitted(brain))
        return PROPOSAL_ORIGINAL;
    u8* group = brain + PROPOSAL_WORK_ROOT;
    friendly_attach(group, (u8*)get(frame + PROPOSAL_FRAME_SOURCE));
    friendly_attach(group, (u8*)get(brain + SOURCE_OTHER_CURRENT));
    ++friendly_proposals_counts[PROPOSAL_COMBINED];
    return PROPOSAL_NATIVE;
}

static void __attribute__((naked)) friendly_proposal_shortlist_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %ebx\n"
        "call mnm_proposal_build_shortlist\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n leal 0x11e05(%ebx), %edi\n jmp *mnm_proposal_shortlist_chosen\n"
        "1: popal\n popfl\n movl 0x11de9(%ebx), %ebp\n jmp *mnm_proposal_shortlist_original");
}

static void __attribute__((naked)) friendly_proposal_split_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %ebx\n"
        "call mnm_proposal_build_split\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "cmpl $2, %eax\n je 2f\n popal\n popfl\n jmp *mnm_proposal_advance\n"
        "1: popal\n popfl\n movl 0xf4(%esp), %ecx\n jmp *mnm_proposal_split_original\n"
        "2: popal\n popfl\n jmp *mnm_proposal_finish");
}

static void __attribute__((naked)) friendly_proposal_combine_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n pushl %eax\n pushl %ebx\n"
        "call mnm_proposal_combine\n addl $8, %esp\n testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n leal 0x11ea6(%ebx), %esi\n xorl %ebp, %ebp\n jmp *mnm_proposal_combine_ready\n"
        "1: popal\n popfl\n leal 0x11ea6(%ebx), %esi\n jmp *mnm_proposal_combine_original");
}

static const struct {
    u32 address, size;
    const u8* bytes;
    void (*entry)(void);
} friendly_proposal_sites[] = {
    {FRIENDLY_PROPOSAL_SHORTLIST_SITE, sizeof(friendly_proposal_shortlist_bytes), friendly_proposal_shortlist_bytes, friendly_proposal_shortlist_entry},
    {FRIENDLY_PROPOSAL_SPLIT_SITE, sizeof(friendly_proposal_split_bytes), friendly_proposal_split_bytes, friendly_proposal_split_entry},
    {FRIENDLY_PROPOSAL_COMBINE_SITE, sizeof(friendly_proposal_combine_bytes), friendly_proposal_combine_bytes, friendly_proposal_combine_entry},
};
enum { FRIENDLY_PROPOSAL_SITES = sizeof(friendly_proposal_sites) / sizeof(*friendly_proposal_sites) };

static void friendly_proposals_configure(void) {
    friendly_proposals_enabled = source_queue_configure_site(
        "MNM_FRIENDLY_SOURCE_PROPOSALS_ACTIVE", "MNM_FRIENDLY_SOURCE_PROPOSALS_RESULT",
        friendly_proposals_result, sizeof(friendly_proposals_result),
        FRIENDLY_PROPOSAL_SHORTLIST_SITE, friendly_proposal_shortlist_bytes, sizeof(friendly_proposal_shortlist_bytes));
    for (u32 i = 1; friendly_proposals_enabled && i < FRIENDLY_PROPOSAL_SITES; ++i)
        friendly_proposals_enabled = same(friendly_proposal_sites[i].address, friendly_proposal_sites[i].bytes,
                                          friendly_proposal_sites[i].size);
}

static void friendly_proposals_close(void) {
    if (friendly_proposals_enabled)
        source_queue_write(friendly_proposals_result, "MNMFSP01", friendly_proposals_counts, PROPOSAL_COUNTS);
}
