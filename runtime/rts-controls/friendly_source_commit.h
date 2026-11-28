/* Commit already accepted type-2 merges and type-4 splits in 0x423590. */
#define FRIENDLY_SPLIT_SITE 0x424a8a
#define FRIENDLY_MERGE_SITE 0x424e17
static const u8 friendly_split_bytes[] = {0x8b, 0x75, 0x05, 0x3b, 0xf7};
static const u8 friendly_merge_bytes[] = {0x8b, 0x75, 0x05, 0x85, 0xf6};
static const u32 friendly_split_resume __asm__("mnm_friendly_split_resume")
    __attribute__((used)) = FRIENDLY_SPLIT_SITE + sizeof(friendly_split_bytes);
static const u32 friendly_merge_resume __asm__("mnm_friendly_merge_resume")
    __attribute__((used)) = FRIENDLY_MERGE_SITE + sizeof(friendly_merge_bytes);
static const u32 friendly_commit_finish __asm__("mnm_friendly_commit_finish")
    __attribute__((used)) = 0x425b9f;

enum {
    FRIENDLY_PROPOSAL = 0x11dd8, FRIENDLY_PARTITIONS = 0x11e25,
    FRIENDLY_PARTNER = 0x11fd4, FRIENDLY_PARTITION = 0x11fd8, FRIENDLY_PARTITION_BYTES = 125,
    FRIENDLY_ACTIVE_TASKS = 0xba, FRIENDLY_PENDING_TASKS = 0x11dc3,
    FRIENDLY_TASK_SOURCE = 8, FRIENDLY_TASK_KEY = 0x1f, FRIENDLY_TASK_TRAINING = 0x23,
    FRIENDLY_NODE_BYTES = 0x8d, FRIENDLY_CHILDREN = 0x25, FRIENDLY_ACTOR = 0x35,
    FRIENDLY_CURSOR = 0x3d, FRIENDLY_FREE = 0x41, FRIENDLY_POSITIONS = 0x49,
    FRIENDLY_FRAME_TAG = 0x13, FRIENDLY_FRAME_ALLOC = 0xa0, FRIENDLY_FRAME_MOVED = 0xac,
    FRIENDLY_FRAME_STATE = 0xec, FRIENDLY_MERGE = 2, FRIENDLY_SPLIT = 4,
};
enum {
    FRIENDLY_SPLITS, FRIENDLY_MERGES, FRIENDLY_FORWARDED, FRIENDLY_RETIRED,
    FRIENDLY_MOVED, FRIENDLY_GROUPS, FRIENDLY_OOM, FRIENDLY_COUNTS,
};

typedef void (THIS *FriendlyMapErase)(u8*, const void*);
typedef void (THIS *FriendlyTrainingRelease)(void*, u32);
typedef void (THIS *FriendlyVectorInit)(u8*, const u8*);
typedef void (THIS *FriendlyVectorInsert)(u8*, u32, const u32*);
typedef void (THIS *FriendlyDetach)(u8*, u8*);
typedef void (THIS *FriendlyInstall)(u8*, u8*);

static int friendly_commit_enabled;
static char friendly_commit_result[2048];
static u32 friendly_commit_counts[FRIENDLY_COUNTS];

static void friendly_retire(u8* brain, const u8* node) {
    u8* task = (u8*)get(node + SOURCE_RECIPIENT);
    if (!task)
        return;

    const FriendlyMapErase erase = (FriendlyMapErase)0x42b7c0;
    erase(brain + FRIENDLY_ACTIVE_TASKS, task + FRIENDLY_TASK_KEY);
    erase(brain + FRIENDLY_PENDING_TASKS, task + FRIENDLY_TASK_KEY);
    const u32 training = get(task + FRIENDLY_TASK_TRAINING);
    if ((int)training >= 0)
        ((FriendlyTrainingRelease)0x477020)((void*)0x6c3898, training);
    put((u8*)get(task + FRIENDLY_TASK_SOURCE) + SOURCE_RECIPIENT, 0);
    ((SourceOperation)0x418050)(task);
    ((void (*)(void*))0x597870)(task);
    ++friendly_commit_counts[FRIENDLY_RETIRED];
}

static void friendly_append(u8* vector, u8* node) {
    const u32 item = (u32)node;
    ((FriendlyVectorInsert)0x42a1a0)(vector, get(vector + SOURCE_VECTOR_END), &item);
}

static u8* friendly_create_group(u8* brain, u8* frame, u8 construction_state) {
    u8* node = ((void* (*)(u32))0x597850)(FRIENDLY_NODE_BYTES);
    if (!node) {
        ++friendly_commit_counts[FRIENDLY_OOM];
        return 0;
    }
    put(frame + FRIENDLY_FRAME_ALLOC, (u32)node);
    frame[FRIENDLY_FRAME_STATE] = construction_state;
    const u32 family = get(brain);
    put(node, family);
    node[4] = !family;
    put(node + 0xd, 0);
    put(node + 0x11, 0);
    put(node + 0x15, 0);
    ((FriendlyVectorInit)0x429740)(node + FRIENDLY_CHILDREN, frame + FRIENDLY_FRAME_TAG);
    put(node + FRIENDLY_ACTOR, 0);
    put(node + SOURCE_PARENT, 0);
    put(node + FRIENDLY_CURSOR, 0);
    put(node + SOURCE_RECIPIENT, 0);
    put(node + 0x1d, 0);
    put(node + FRIENDLY_FREE, 0x01010101);
    put(node + FRIENDLY_FREE + 4, 0x01010101);
    frame[FRIENDLY_FRAME_STATE] = 0;
    friendly_append(brain + SOURCE_LIST, node);
    ++friendly_commit_counts[FRIENDLY_GROUPS];
    return node;
}

static int friendly_attach(u8* group, u8* child) {
    if (get(group + FRIENDLY_ACTOR) || get(child + SOURCE_PARENT))
        return 0;
    const u8* vector = group + FRIENDLY_CHILDREN;
    const u32 previous = get(vector + SOURCE_VECTOR_BEGIN);
    friendly_append(group + FRIENDLY_CHILDREN, child);
    const u32 rebase = get(vector + SOURCE_VECTOR_BEGIN) - previous;
    for (u32 cursor = 0; cursor < 8; ++cursor) {
        if (!group[FRIENDLY_FREE + cursor]) {
            u8* position = group + FRIENDLY_POSITIONS + cursor * 4;
            put(position, get(position) + rebase);
        }
    }
    put(child + SOURCE_PARENT, (u32)group);
    return 1;
}

static void friendly_split(u8* brain, u8* source, u8* frame) {
    friendly_retire(brain, source);
    u8* remainder = friendly_create_group(brain, frame, 2);
    if (!remainder)
        return;

    u8* moved = frame + FRIENDLY_FRAME_MOVED;
    const u8* mask = brain + FRIENDLY_PARTITIONS + FRIENDLY_PARTITION_BYTES * get(brain + FRIENDLY_PARTITION);
    put((void*)SOURCE_MODE, 2);
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x407a80;
    for (u8* leaf = next(source, cursor); leaf; leaf = next(source, cursor), ++mask) {
        if (!*mask)
            friendly_append(moved, leaf);
    }
    for (u32 slot = get(moved + SOURCE_VECTOR_BEGIN); slot != get(moved + SOURCE_VECTOR_END); slot += 4) {
        u8* leaf = (u8*)get((const void*)slot);
        ((FriendlyDetach)0x407780)((u8*)get(leaf + SOURCE_PARENT), leaf);
        friendly_commit_counts[FRIENDLY_MOVED] += friendly_attach(remainder, leaf);
    }
    put((void*)SOURCE_MODE, 3);
    ((FriendlyInstall)0x4289e0)(brain, source);
    ((FriendlyInstall)0x416fe0)(brain, remainder);
    ++friendly_commit_counts[FRIENDLY_SPLITS];
}

static void friendly_merge(u8* brain, u8* left, u8* right, u8* frame) {
    friendly_retire(brain, left);
    friendly_retire(brain, right);
    const SourceDequeRemove erase_deque = (SourceDequeRemove)0x42f480;
    erase_deque(brain + SOURCE_GENERAL, right);
    erase_deque(brain + SOURCE_WIZARD, right);
    erase_deque(brain + SOURCE_OTHER, right);
    ((SourceVectorRemove)0x42fa50)(brain + SOURCE_ROOTS_PENDING, right);

    u8* recipient = left;
    if (!get(left + FRIENDLY_ACTOR)) {
        friendly_attach(left, right);
    } else if (!get(right + FRIENDLY_ACTOR)) {
        friendly_attach(right, left);
        recipient = right;
    } else {
        recipient = friendly_create_group(brain, frame, 1);
        if (!recipient)
            return;
        friendly_attach(recipient, left);
        friendly_attach(recipient, right);
    }
    ((FriendlyInstall)0x4289e0)(brain, recipient);
    ++friendly_commit_counts[FRIENDLY_MERGES];
}

static int friendly_commit_try(u8* brain, u8* root, u8* frame, u32 proposal)
    __asm__("mnm_friendly_commit_try") __attribute__((used));
static int friendly_commit_try(u8* brain, u8* root, u8* frame, u32 proposal) {
    const u32 error = GetLastError();
    u8* partner = (u8*)get(brain + FRIENDLY_PARTNER);
    const int admitted = world() && get(brain) <= 1 && get(brain + FRIENDLY_PROPOSAL) == proposal &&
        readable(root, FRIENDLY_NODE_BYTES) && !get(root + SOURCE_PARENT) &&
        (proposal == FRIENDLY_SPLIT ? !get(root + FRIENDLY_ACTOR) :
         partner != root && readable(partner, FRIENDLY_NODE_BYTES) && !get(partner + SOURCE_PARENT));
    SetLastError(error);
    if (!admitted) {
        ++friendly_commit_counts[FRIENDLY_FORWARDED];
        return 0;
    }
    if (proposal == FRIENDLY_SPLIT)
        friendly_split(brain, root, frame);
    else
        friendly_merge(brain, root, partner, frame);
    return 1;
}

static void __attribute__((naked)) friendly_split_entry(void) {
    /* EBX is the brain, EBP is its source and ESP is the original planner frame. */
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n"
        "pushl $4\n pushl %eax\n pushl %ebp\n pushl %ebx\n"
        "call mnm_friendly_commit_try\n addl $16, %esp\n"
        "testl %eax, %eax\n jnz 1f\n"
        "popal\n popfl\n movl 5(%ebp), %esi\n cmpl %edi, %esi\n jmp *mnm_friendly_split_resume\n"
        "1: popal\n popfl\n jmp *mnm_friendly_commit_finish");
}

static void __attribute__((naked)) friendly_merge_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x24(%esp), %eax\n"
        "pushl $2\n pushl %eax\n pushl %ebp\n pushl %ebx\n"
        "call mnm_friendly_commit_try\n addl $16, %esp\n"
        "testl %eax, %eax\n jnz 1f\n"
        "popal\n popfl\n movl 5(%ebp), %esi\n testl %esi, %esi\n jmp *mnm_friendly_merge_resume\n"
        "1: popal\n popfl\n jmp *mnm_friendly_commit_finish");
}

static void friendly_commit_configure(void) {
    friendly_commit_enabled = same(FRIENDLY_MERGE_SITE, friendly_merge_bytes, sizeof(friendly_merge_bytes)) &&
        source_queue_configure_site("MNM_FRIENDLY_SOURCE_COMMIT_ACTIVE", "MNM_FRIENDLY_SOURCE_COMMIT_RESULT",
            friendly_commit_result, sizeof(friendly_commit_result),
            FRIENDLY_SPLIT_SITE, friendly_split_bytes, sizeof(friendly_split_bytes));
}

static void friendly_commit_close(void) {
    if (friendly_commit_enabled)
        source_queue_write(friendly_commit_result, "MNMFSC01", friendly_commit_counts, FRIENDLY_COUNTS);
}
