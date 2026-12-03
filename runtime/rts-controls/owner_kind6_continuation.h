/* Translate the pinned PE32 search trees at 0x431f69. Tree nodes and heap
 * ownership stay with the game. Only region indices and values cross. */
enum {
    KIND6_OPEN_TREE = 0x101, KIND6_RECORD_TREE = 0x111,
    KIND6_BEST_HEURISTIC = 0xf1, KIND6_FRAME_EXPANSIONS = 0x18,
    KIND6_FRAME_SOURCE = 0x24, KIND6_FRAME_TARGET = 0x28,
};
#define KIND6_OPEN_NIL 0x5faf3cu
#define KIND6_RECORD_NIL 0x5faf44u

struct Kind6Regions {
    u32 base, count, source, target;
};

static u32 kind6_region_index(const struct Kind6Regions* graph, u32 pointer) {
    if (pointer < graph->base)
        return MNM_KIND6_NO_REGION;
    const u32 offset = pointer - graph->base;
    return offset % 660 || offset / 660 >= graph->count ? MNM_KIND6_NO_REGION : offset / 660;
}

static u32 kind6_region_pointer(const struct Kind6Regions* graph, u32 index) {
    return index == MNM_KIND6_NO_REGION ? 0 : graph->base + index * 660;
}

/* The verified byte-sized allocator/comparator fields are separate from
 * these header and count fields. Walk each red-black tree in key order. */
static int kind6_read_search_tree(const u8* tree, u32 nil, const struct Kind6Regions* graph,
                                  MnmKind6SearchState* state, int open) {
    const u32 limit = open ? MNM_KIND6_FRONTIER : graph->count;
    const u32 count = get(tree + 12);
    const u8* header = (const u8*)get(tree + 4);
    if (!nil || count > limit || !readable(header, 12))
        return 0;

    const u8 *pending[32], *node = (const u8*)get(header + 4);
    u32 depth = 0, ordinal = 0;
    while ((u32)node != nil || depth) {
        while ((u32)node != nil) {
            if (depth == sizeof(pending) / sizeof(*pending) || !readable(node, open ? 20 : 52))
                return 0;
            pending[depth++] = node;
            node = (const u8*)get(node);
        }
        node = pending[--depth];
        if (ordinal == count)
            return 0;
        if (open) {
            const u32 region = kind6_region_index(graph, get(node + 16));
            if (region == MNM_KIND6_NO_REGION)
                return 0;
            state->open[ordinal] = (MnmKind6SearchNode){get(node + 12), region};
        } else {
            const u32 region = kind6_region_index(graph, get(node + 12));
            const u32 previous = get(node + 20);
            const u32 predecessor = kind6_region_index(graph, previous);
            if (region == MNM_KIND6_NO_REGION || (previous && predecessor == MNM_KIND6_NO_REGION))
                return 0;
            state->records[ordinal] = (MnmKind6SearchRecord){region, get(node + 16), predecessor,
                get(node + 44), get(node + 48)};
        }
        ++ordinal;
        node = (const u8*)get(node + 8);
    }
    if (count != ordinal)
        return 0;
    if (open)
        state->open_count = count;
    else
        state->record_count = count;
    return 1;
}

static int kind6_read_search(const u8* task, const struct Kind6Regions* graph,
                             MnmKind6SearchState* state) {
    state->reset = task[PROBE_RESET_SEARCH];
    state->best = kind6_region_index(graph, get(task + PROBE_CLOSEST));
    state->heuristic = get(task + KIND6_BEST_HEURISTIC);
    return state->reset <= 1 && state->best < graph->count &&
           kind6_read_search_tree(task + KIND6_OPEN_TREE, get((void*)KIND6_OPEN_NIL), graph, state, 1) &&
           kind6_read_search_tree(task + KIND6_RECORD_TREE, get((void*)KIND6_RECORD_NIL), graph, state, 0);
}

static int kind6_same_search(const MnmKind6SearchState* a, const MnmKind6SearchState* b) {
    return a->reset == b->reset && a->best == b->best && a->heuristic == b->heuristic &&
        a->record_count == b->record_count && a->open_count == b->open_count &&
        kind6_equal(a->records, b->records, a->record_count * sizeof(*a->records)) &&
        kind6_equal(a->open, b->open, a->open_count * sizeof(*a->open));
}

static const MnmKind6SearchRecord* kind6_record_at(const MnmKind6SearchState* state, u32 region) {
    u32 first = 0, end = state->record_count;
    while (first < end) {
        const u32 middle = first + (end - first) / 2;
        if (state->records[middle].region < region)
            first = middle + 1;
        else
            end = middle;
    }
    return first < state->record_count && state->records[first].region == region ?
        state->records + first : 0;
}

static int kind6_search_reply_valid(const MnmKind6SearchReply* reply,
                                    const MnmKind6SearchState* before,
                                    const struct Kind6Regions* graph, u32 expansions) {
    const MnmKind6SearchState* state = &reply->state;
    if (reply->accepted != 1 || reply->expansions > expansions ||
        state->reset > 1 || state->best >= graph->count ||
        state->open_count > MNM_KIND6_FRONTIER || state->record_count > graph->count ||
        state->record_count < before->record_count)
        return 0;
    u32 original = 0;
    for (u32 i = 0; i < state->record_count; ++i) {
        const MnmKind6SearchRecord* row = state->records + i;
        if (row->region >= graph->count || (i && state->records[i - 1].region >= row->region) ||
            (row->predecessor >= graph->count && row->predecessor != MNM_KIND6_NO_REGION))
            return 0;
        if (original < before->record_count && row->region == before->records[original].region)
            ++original;
    }
    if (original != before->record_count || !kind6_record_at(state,graph->source))
        return 0;
    for (u32 i = 0; i < state->record_count; ++i) {
        const u32 previous = state->records[i].predecessor;
        if (previous != MNM_KIND6_NO_REGION && !kind6_record_at(state,previous))
            return 0;
    }
    for (u32 i = 0; i < state->open_count; ++i) {
        const MnmKind6SearchNode* node = state->open + i;
        if (node->region >= graph->count || !kind6_record_at(state,node->region) ||
            (i && (int)state->open[i - 1].priority > (int)node->priority))
            return 0;
    }
    /* The original materializes this chain immediately after the handoff. */
    u32 region = state->best;
    for (u32 n = 0; n < state->record_count; ++n) {
        const MnmKind6SearchRecord* row = kind6_record_at(state,region);
        if (!row)
            break;
        if (region == graph->source)
            return 1;
        region = row->predecessor;
    }
    return 0;
}

typedef u32* (THIS *Kind6EraseRange)(u8*, u32*, u32, u32);
typedef u32* (THIS *Kind6InsertOpen)(u8*, u32*, const u32*);
typedef u8* (THIS *Kind6GetRecord)(u8*, const u32*);

static void kind6_commit_search(u8* task, const struct Kind6Regions* graph,
                                const MnmKind6SearchState* before,
                                const MnmKind6SearchState* state) {
    u32 original = 0;
    for (u32 i = 0; i < state->record_count; ++i) {
        const MnmKind6SearchRecord* row = state->records + i;
        if (original < before->record_count && row->region == before->records[original].region) {
            const MnmKind6SearchRecord* old = before->records + original++;
            if (kind6_equal(old, row, sizeof(*row)))
                continue;
        }
        const u32 key = kind6_region_pointer(graph, row->region);
        u8* value = ((Kind6GetRecord)0x43e0a0)(task + KIND6_RECORD_TREE, &key);
        put(value, row->priority);
        put(value + 4, kind6_region_pointer(graph, row->predecessor));
        put(value + 28, row->cost);
        put(value + 32, row->danger);
    }

    if (before->open_count != state->open_count ||
        !kind6_equal(before->open, state->open, state->open_count * sizeof(*state->open))) {
        u8* tree = task + KIND6_OPEN_TREE;
        const u32 header = get(tree + 4);
        u32 iterator;
        ((Kind6EraseRange)0x429da0)(tree, &iterator, get((const void*)header), header);
        for (u32 i = 0; i < state->open_count; ++i) {
            const u32 entry[] = {state->open[i].priority, kind6_region_pointer(graph, state->open[i].region)};
            ((Kind6InsertOpen)0x43e060)(tree, &iterator, entry);
        }
    }
    task[PROBE_RESET_SEARCH] = (u8)state->reset;
    put(task + PROBE_CLOSEST, kind6_region_pointer(graph, state->best));
    put(task + KIND6_BEST_HEURISTIC, state->heuristic);
}

static int kind6_initial_checkpoint(const MnmKind6SearchState* state, const struct Kind6Regions* graph) {
    const MnmKind6SearchRecord* root = state->records;
    return graph->source != graph->target && state->open_count == 1 && state->record_count == 1 &&
        state->best == graph->source && root->region == graph->source &&
        !root->priority && root->predecessor == MNM_KIND6_NO_REGION && !root->cost && !root->danger &&
        state->open[0].region == graph->source && !state->open[0].priority;
}

static int kind6_resume_inputs(MnmKind6Request* input, const u8* task,
                               struct Kind6Regions* graph, int initial) {
    const u8* target = (const u8*)get(task + HOSTILE_TARGET);
    const u8* actor = (const u8*)get(task + PROBE_ACTOR);
    /* The original call frame has already chosen a member and target.
     * This inner search does not depend on whether the source is grouped. */
    if (task[PROBE_RESET_SEARCH] || get(task + PROBE_MEMBER_PHASE) != (initial ? 0u : 1u) ||
        task[PREPARATION_WIZARD] > 1 || !owner_task_float_mode() ||
        !readable(actor, FEATURE_ACTOR_SIZE) || !readable(target, 0x8d) ||
        get(actor + FEATURE_OWNER) >= 8)
        return 0;
    const u8* profile = (const u8*)get(actor + FEATURE_PROFILE);
    if (!readable(profile, 0x48) || get(profile + 8) > 2)
        return 0;
    *graph = (struct Kind6Regions){get((void*)0x6eaf08), get((void*)0x6eaf0c),
                                  get(actor + 0xde7), get(target + GROUP_REGION)};
    if (!graph->count || graph->count > MNM_KIND6_REGIONS || graph->source >= graph->count ||
        graph->target >= graph->count || !readable((const void*)graph->base, graph->count * 660))
        return 0;
    input->dimensions[0] = get((const void*)0x6c5494);
    input->dimensions[1] = get((const void*)0x6c5498);
    input->dimensions[2] = get((const void*)0x6c549c);
    input->region_count = graph->count;
    input->source_region = graph->source;
    input->target_region = graph->target;
    kind6_capture_movement(input, actor, profile);
    kind6_capture_regions(input, actor, (const u8*)graph->base, graph->count);
    return 1;
}
