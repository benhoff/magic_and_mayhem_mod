/* The kind-6 preparation/next vtable slots of the pinned No-CD build. */
#include "../../protocols/include/mnm/owner_kind6_v2.h"
#include "owner_kind6_inputs.h"
#include "owner_kind6_reply.h"

#define KIND6_PRIMARY 0x690600u
#define KIND6_TRACE_LIMIT 4096u
#define KIND6_RNG 0x6a29d8u

enum {
    KIND6_ORIGINAL, KIND6_INELIGIBLE, KIND6_FALLBACK, KIND6_TIMED_OUT,
    KIND6_SHADOW_MATCH, KIND6_SHADOW_DIFF, KIND6_APPLIED,
    KIND6_RESUME_FALLBACK, KIND6_RESUME_TIMEOUT,
    KIND6_RESUME_SHADOW_MATCH, KIND6_RESUME_SHADOW_DIFF, KIND6_RESUME_APPLIED,
    KIND6_INITIAL_FALLBACK, KIND6_INITIAL_TIMEOUT,
    KIND6_INITIAL_SHADOW_MATCH, KIND6_INITIAL_SHADOW_DIFF, KIND6_INITIAL_APPLIED,
};

typedef struct {
    u32 world, tick, method, type, before, after, result, route;
    u32 capture, exchange, original, total, decode_ns, evaluate_ns;
    u32 score, proposal, rng, search, completion;
} Kind6Timing;

static Kind6Timing kind6_timings[KIND6_TRACE_LIMIT];
static u32 kind6_timing_count, kind6_timing_dropped, kind6_frequency, kind6_mode, kind6_deadline;
static u32 kind6_thread, kind6_journey_dropped;
static int kind6_installed, kind6_worker_disabled, kind6_journey_active;
static int selector_kind6_search_installed, selector_kind6_next_active;
static u8* selector_kind6_next_task;
static u32 selector_kind6_next_count, selector_kind6_next_slot;
static Kind6Timing* kind6_original_timing;
static u32 kind6_search_start, kind6_completion_start;
static int kind6_search_active, kind6_completion_active;
static MnmKind6ChannelV2* kind6_wire;
static HANDLE kind6_wake;
enum { KIND6_COMPARE_RESUME = 1, KIND6_COMPARE_INITIAL = 2 };
static int kind6_shadow_search, kind6_fresh_search;

static u32 kind6_clock(void) {
    u32 clock[2];
    return QueryPerformanceCounter(clock) ? clock[0] : 0;
}

#define KIND6_SEARCH_ENTRY 0x431f69u
#define KIND6_SEARCH_INITIALIZED 0x4320abu
#define KIND6_SEARCH_EXIT 0x43233fu
#define KIND6_MATERIALIZE 0x432294u
static const u8 kind6_materialize_bytes[] = {0x8b,0x85,0x39,0x01,0x00,0x00};
static const u32 kind6_materialize __asm__("mnm_kind6_profile_materialize")
    __attribute__((used)) = KIND6_MATERIALIZE;
static int kind6_try_resume(u8*, u8*, u32) __asm__("mnm_kind6_try_resume") __attribute__((used));
static void kind6_compare_resume(const u8*, const u8*) __asm__("mnm_kind6_compare_resume") __attribute__((used));
static int kind6_try_initial(u8*, u8*) __asm__("mnm_kind6_try_initial") __attribute__((used));
static const u8 kind6_search_initialized_bytes[] = {0x8b,0x85,0x0d,0x01,0x00,0x00};
static const u32 kind6_search_initialized_resume __asm__("mnm_kind6_profile_initialized_resume")
    __attribute__((used)) = KIND6_SEARCH_INITIALIZED + sizeof(kind6_search_initialized_bytes);
static const u8 kind6_search_entry_bytes[] = {0x8b,0x15,0x0c,0xaf,0x6e,0};
static const u32 kind6_search_entry_resume __asm__("mnm_kind6_profile_search_in_resume")
    __attribute__((used)) = KIND6_SEARCH_ENTRY + sizeof(kind6_search_entry_bytes);
static const u32 kind6_search_exit_resume __asm__("mnm_kind6_profile_search_out_resume")
    __attribute__((used)) = KIND6_SEARCH_EXIT + sizeof(hostile_probes_exit_bytes);
static const u32 kind6_complete_resume __asm__("mnm_kind6_profile_complete_resume")
    __attribute__((used)) = HOSTILE_CANDIDATE_SITE + sizeof(hostile_candidate_bytes);

static void kind6_mark_search_begin(void) __asm__("mnm_kind6_profile_search_begin") __attribute__((used));
static void kind6_mark_search_begin(void) {
    if (kind6_original_timing) {
        const u32 error = GetLastError();
        kind6_search_start = kind6_clock();
        kind6_search_active = 1;
        SetLastError(error);
    }
}

static void kind6_mark_search_end(void) __asm__("mnm_kind6_profile_search_end") __attribute__((used));
static void kind6_mark_search_end(void) {
    if (kind6_original_timing && kind6_search_active) {
        const u32 error = GetLastError();
        kind6_original_timing->search += kind6_clock() - kind6_search_start;
        kind6_search_active = 0;
        SetLastError(error);
    }
}

static void kind6_mark_complete(void) __asm__("mnm_kind6_profile_complete") __attribute__((used));
static void kind6_mark_complete(void) {
    if (kind6_original_timing) {
        const u32 error = GetLastError();
        kind6_completion_start = kind6_clock();
        kind6_completion_active = 1;
        SetLastError(error);
    }
}

static void __attribute__((naked)) kind6_search_enter(void) {
    __asm__ volatile("pushfl\n pushal\n call mnm_kind6_profile_search_begin\n"
                     "movl 28(%esp), %eax\n leal 36(%esp), %edx\n"
                     "pushl %eax\n pushl %edx\n pushl %ebp\n call mnm_kind6_try_resume\n"
                     "addl $12, %esp\n testl %eax, %eax\n jnz 1f\n popal\n popfl\n"
                     "movl 0x6eaf0c, %edx\n jmp *mnm_kind6_profile_search_in_resume\n"
                     "1: popal\n popfl\n jmp *mnm_kind6_profile_materialize");
}

static void __attribute__((naked)) kind6_search_initialized(void) {
    __asm__ volatile("pushfl\n pushal\n leal 36(%esp), %edx\n"
                     "pushl %edx\n pushl %ebp\n call mnm_kind6_try_initial\n"
                     "addl $8, %esp\n testl %eax, %eax\n jnz 1f\n popal\n popfl\n"
                     "movl 0x10d(%ebp), %eax\n jmp *mnm_kind6_profile_initialized_resume\n"
                     "1: popal\n popfl\n jmp *mnm_kind6_profile_materialize");
}

static void __attribute__((naked)) kind6_search_leave(void) {
    __asm__ volatile("pushfl\n pushal\n call mnm_kind6_profile_search_end\n"
                     "leal 36(%esp), %edx\n pushl %edx\n pushl %ebp\n"
                     "call mnm_kind6_compare_resume\n addl $8, %esp\n popal\n popfl\n"
                     "movl 0x28(%esp), %eax\n cmpl %eax, %ecx\n jmp *mnm_kind6_profile_search_out_resume");
}

static void __attribute__((naked)) kind6_complete(void) {
    __asm__ volatile("pushfl\n pushal\n call mnm_kind6_profile_complete\n popal\n popfl\n"
                     "pushl $0x42c80000\n jmp *mnm_kind6_profile_complete_resume");
}

static u32 kind6_hash(const void* data, u32 bytes) {
    const u8* input = data;
    u32 hash = 2166136261u;
    for (u32 i = 0; i < bytes; ++i)
        hash = (hash ^ input[i]) * 16777619u;
    return hash;
}

static int kind6_journey_quick(void) {
    return kind6_journey_active && summon_quick_world() && !get((const void*)0x6e1f64);
}

static int kind6_claim_thread(void) {
    const u32 thread = GetCurrentThreadId();
    __sync_bool_compare_and_swap(&kind6_thread, 0, thread);
    return __atomic_load_n(&kind6_thread,__ATOMIC_RELAXED) == thread;
}

static int kind6_primary_task(const u8* task) {
    if (!world() || get((const void*)0x6e1f64) || !readable(task, 0x1b4))
        return 0;
    const u8* brain = (const u8*)KIND6_PRIMARY;
    const u32 begin = get(brain + TASK_EVALUATORS_BEGIN), end = get(brain + TASK_EVALUATORS_END);
    if (end <= begin || end - begin > 64 * 4 || ((begin | end) & 3) ||
        !readable((const void*)begin, end - begin))
        return 0;
    for (u32 slot = begin; slot < end; slot += 4)
        if (get((const void*)slot) == (u32)task)
            return kind6_claim_thread();
    return 0;
}

static const u8* kind6_journey_actor(const u8* source);

static Kind6Timing* kind6_timing(const u8* task, const u8* source, int tick, u32 method) {
    if (!kind6_primary_task(task) &&
        !(kind6_journey_quick() && hostile_install_kind(task) == 6 &&
          kind6_journey_actor(source) && kind6_claim_thread()))
        return 0;
    if (kind6_timing_count == KIND6_TRACE_LIMIT) {
        ++kind6_timing_dropped;
        if (kind6_journey_active)
            ++kind6_journey_dropped;
        return 0;
    }
    Kind6Timing* row = kind6_timings + kind6_timing_count++;
    row->world = get((const void*)0x6c4830);
    row->tick = (u32)tick;
    row->method = method;
    row->type = -1u;
    const u8* actor = readable(source, 0x8d) ? (const u8*)get(source + 0x35) : 0;
    if (readable(actor, 0xac))
        row->type = get(actor + FEATURE_TYPE);
    return row;
}

enum { KIND6_OFFER = 1, KIND6_INSTALL = 2, KIND6_EXECUTE = 3, KIND6_PREPARE = 4, KIND6_SLICE = 5 };
static void kind6_journey_step(u32 stage, const Kind6Timing*, const u8* source);

static void THIS kind6_prepare(u8* task, u8* source, u8* memories, u32 tick) {
    const u32 error = GetLastError();
    Kind6Timing* row = kind6_timing(task, source, (int)tick, 1);
    SetLastError(error);
    const u32 start = row ? kind6_clock() : 0;
    ((HostilePrepare)HOSTILE_PREPARATION_ORIGINAL)(task, source, memories, tick);
    if (row) {
        const u32 original_error = GetLastError();
        row->original = row->total = kind6_clock() - start;
        row->result = task[PREPARATION_ELIGIBLE];
        kind6_journey_step(KIND6_PREPARE, row, source);
        SetLastError(original_error);
    }
}

struct Kind6Pending {
    u8* source;
    u8* target;
    u8* cursor;
    u8* vector;
};

/* Admit only a fresh, ordinary live target and an already provisioned
 * candidate buffer. The original route handles allocations and partial search. */
static int kind6_peek(struct Kind6Pending* pending, u8* task, u8* source, int tick, int budget) {
    if (budget <= 0 || tick < 0 || tick > (int)get(task + PREPARATION_DEADLINE) ||
        !task[PREPARATION_ELIGIBLE] || !task[HOSTILE_EMITTED] || task[PREPARATION_WIZARD] ||
        !hostile_probes_admitted(task, source))
        return 0;
    const u8* actor = (const u8*)get(source + FEATURE_ACTOR);
    const u8* profile = readable(actor, FEATURE_ACTOR_SIZE) ? (const u8*)get(actor + FEATURE_PROFILE) : 0;
    if (!readable(profile, 0x58d) || hostile_feature_can_cast(profile))
        return 0;
    u8* root = (u8*)get(task + PREPARATION_GROUPS);
    u8* cursor = root + 0x49 + 4 * get(task + PREPARATION_CURSOR);
    const u32 position = get(cursor);
    if (position == get(root + 0x2d) || !readable((const void*)position, 4))
        return 0;
    u8* target = (u8*)get((const void*)position);
    if (!readable(target, 0x8d) || (get(target + FEATURE_ACTOR) &&
        (int)get(target + FEATURE_ACTIVITY) < (int)get((const void*)0x5d854c)))
        return 0;
    const u8* vector = task + HOSTILE_FEATURES;
    const u32 begin = get(vector + 4), capacity = get(vector + 12);
    if (!hostile_candidate_vector_valid(vector) || !begin || capacity - begin < MNM_KIND6_FEATURES * 4 ||
        !crowd_writable(begin, MNM_KIND6_FEATURES * 4))
        return 0;
    *pending = (struct Kind6Pending){source, target, cursor, (u8*)begin};
    return 1;
}

static int kind6_equal(const void* a, const void* b, u32 bytes) {
    const u8* first = a;
    const u8* second = b;
    for (u32 i = 0; i < bytes; ++i)
        if (first[i] != second[i])
            return 0;
    return 1;
}

#include "owner_kind6_continuation.h"

static struct Kind6Regions kind6_shadow_graph;
static MnmKind6SearchState kind6_shadow_result;

static int kind6_try_search(u8* task, u8* frame, u32 expansions, int initial) {
    Kind6Timing* row = kind6_original_timing;
    if (!row || !kind6_wire || kind6_worker_disabled || !expansions || expansions >= 100 ||
        !world() || task[PROBE_RESET_SEARCH] ||
        (row->route != KIND6_ORIGINAL && row->route != KIND6_INELIGIBLE &&
         !(initial && row->route == KIND6_FALLBACK)))
        return 0;

    const u32 error = GetLastError();
    const u32 capture = kind6_clock();
    const u32 ordinal = kind6_wire->request + 1;
    struct Kind6Regions graph;
    const int captured = ordinal <= MNM_KIND6_REQUEST_LIMIT &&
        kind6_resume_inputs(&kind6_wire->input,task,&graph,initial) &&
        kind6_read_search(task,&graph,&kind6_wire->search) &&
        (!initial || kind6_initial_checkpoint(&kind6_wire->search,&graph));
    const u32 exchange = kind6_clock();
    row->capture += exchange - capture;
    row->route = initial ? KIND6_INITIAL_FALLBACK : KIND6_RESUME_FALLBACK;
    int apply = 0;
    if (captured) {
        kind6_wire->operation = MNM_KIND6_RESUME_SEARCH;
        kind6_wire->expansions = expansions;
        kind6_wire->danger_penalty = task[PREPARATION_WIZARD];
        const int exchanged = summon_worker_exchange(kind6_wake,kind6_deadline,
            &kind6_wire->request,&kind6_wire->reply,ordinal,exchange);
        row->exchange += kind6_clock() - exchange;
        if (exchanged != SUMMON_WORKER_REPLIED) {
            kind6_worker_disabled = 1;
            row->route = initial ? KIND6_INITIAL_TIMEOUT : KIND6_RESUME_TIMEOUT;
        } else if (kind6_wire->output.ordinal == ordinal) {
            const MnmKind6SearchReply* reply = &kind6_wire->resumed;
            if (kind6_search_reply_valid(reply,&kind6_wire->search,&graph,expansions) &&
                (!initial || (!reply->expansions && !reply->state.reset))) {
                row->decode_ns = reply->decode_ns;
                row->evaluate_ns = reply->evaluate_ns;
                if (kind6_mode == MNM_KIND6_APPLY) {
                    kind6_commit_search(task,&graph,&kind6_wire->search,&reply->state);
                    put(frame + KIND6_FRAME_SOURCE,kind6_region_pointer(&graph,graph.source));
                    put(frame + KIND6_FRAME_TARGET,kind6_region_pointer(&graph,graph.target));
                    put(frame + KIND6_FRAME_EXPANSIONS,reply->expansions);
                    row->route = initial ? KIND6_INITIAL_APPLIED : KIND6_RESUME_APPLIED;
                    apply = 1;
                } else {
                    kind6_shadow_graph = graph;
                    kind6_shadow_search = initial ? KIND6_COMPARE_INITIAL : KIND6_COMPARE_RESUME;
                }
            }
        }
    }
    SetLastError(error);
    return apply;
}

struct SelectorSearchCheck {
    const MnmKind6SearchState* before;
    const struct Kind6Regions* graph;
    u32 expansions;
    int initial;
};

static int selector_search_reply_check(const MnmKind6SearchReply* reply, const void* context) {
    const struct SelectorSearchCheck* check = context;
    return kind6_search_reply_valid(reply, check->before, check->graph, check->expansions) &&
           (!check->initial || (!reply->expansions && !reply->state.reset));
}

static int selector_kind6_search(u8* task, u8* frame, u32 expansions, int initial) {
    if (!selector_kind6_next_active || task != selector_kind6_next_task ||
        !selector_owns_sweep() || selector_mode != SELECTOR_SWEEP_KIND6 || selector_stopped ||
        !expansions || expansions >= 100 || !world() || task[PROBE_RESET_SEARCH])
        return 0;
    const u32 error = GetLastError();
    MnmOwnerSelectorV8* channel = (MnmOwnerSelectorV8*)selector_wire;
    struct Kind6Regions graph;
    int apply = 0;
    if (kind6_resume_inputs(&channel->v7.snapshot, task, &graph, initial) &&
        kind6_read_search(task, &graph, &channel->search) &&
        (!initial || kind6_initial_checkpoint(&channel->search, &graph))) {
        const struct SelectorSearchCheck check = {&channel->search, &graph, expansions, initial};
        if (selector_dispatch_search(channel, selector_kind6_next_count, selector_kind6_next_slot,
                                     expansions, task[PREPARATION_WIZARD], initial,
                                     selector_search_reply_check, &check)) {
            const MnmKind6SearchReply* reply = &channel->resumed;
            kind6_commit_search(task, &graph, &channel->search, &reply->state);
            put(frame + KIND6_FRAME_SOURCE, kind6_region_pointer(&graph, graph.source));
            put(frame + KIND6_FRAME_TARGET, kind6_region_pointer(&graph, graph.target));
            put(frame + KIND6_FRAME_EXPANSIONS, reply->expansions);
            apply = 1;
        }
    }
    SetLastError(error);
    return apply;
}

static int kind6_try_resume(u8* task, u8* frame, u32 expansions) {
    if (!kind6_original_timing && !selector_kind6_next_active)
        return 0;
    kind6_fresh_search = task[PROBE_RESET_SEARCH] != 0;
    if (kind6_original_timing)
        return kind6_try_search(task, frame, expansions, 0);
    return selector_kind6_search(task, frame, expansions, 0);
}

static int kind6_try_initial(u8* task, u8* frame) {
    if ((!kind6_original_timing && !selector_kind6_next_active) || !kind6_fresh_search)
        return 0;
    kind6_fresh_search = 0;
    /* Short first grants often yield. Only commit a yielded checkpoint and
     * let PE32 handle first grants that finish or discard the target. */
    const u32 expansions = get(frame + KIND6_FRAME_EXPANSIONS);
    if (expansions > 32)
        return 0;
    if (kind6_original_timing)
        return kind6_try_search(task, frame, expansions, 1);
    return selector_kind6_search(task, frame, expansions, 1);
}

static void kind6_compare_resume(const u8* task, const u8* frame) {
    if (!kind6_shadow_search)
        return;
    const int initial = kind6_shadow_search == KIND6_COMPARE_INITIAL;
    kind6_shadow_search = 0;
    const u32 error = GetLastError();
    const MnmKind6SearchReply* reply = &kind6_wire->resumed;
    const int matches = get(frame + KIND6_FRAME_EXPANSIONS) == reply->expansions &&
        kind6_read_search(task,&kind6_shadow_graph,&kind6_shadow_result) &&
        kind6_same_search(&kind6_shadow_result,&reply->state);
    if (initial)
        kind6_original_timing->route = matches ? KIND6_INITIAL_SHADOW_MATCH : KIND6_INITIAL_SHADOW_DIFF;
    else
        kind6_original_timing->route = matches ? KIND6_RESUME_SHADOW_MATCH : KIND6_RESUME_SHADOW_DIFF;
    if (!matches)
        kind6_worker_disabled = 1;
    SetLastError(error);
}

static int kind6_matches(const MnmKind6Reply* reply, const struct Kind6Pending* pending,
                         const u8* task, const float* score, const u8* budget, u32 result) {
    const u8* vector = task + HOSTILE_FEATURES;
    return (result & 255) && get(budget + 8) == reply->budget && get(score) == reply->score &&
        get(task + PROBE_TARGET_AUX) == (u32)pending->target && get(task + PROBE_MAX_RISK) == reply->risk &&
        get(task + HOSTILE_LIFETIME) == reply->lifetime && get(vector + 4) == (u32)pending->vector &&
        get(vector + 8) == (u32)pending->vector + sizeof(reply->features) &&
        kind6_equal(pending->vector, reply->features, sizeof(reply->features)) &&
        kind6_equal((const void*)KIND6_RNG, &reply->random, sizeof(reply->random));
}

static void kind6_commit(const MnmKind6Reply* reply, const struct Kind6Pending* pending,
                         u8* task, float* score, u8* budget) {
    put(pending->cursor, get(pending->cursor) + 4);
    put(task + HOSTILE_TARGET, (u32)pending->target);
    hostile_probes_start_target(task, pending->source, pending->target);
    /* Retain the source iterator's terminal state and the logical candidate
     * that the PE32 selector and winner-save method consume. */
    hostile_probes_next_member(task, pending->source);
    put(task + PROBE_PHASE, 0);
    put(task + PROBE_REMAINING, reply->remaining);
    put(task + PROBE_CLOSEST, hostile_probes_region(get(pending->target + GROUP_REGION)));
    put(task + PROBE_PATH_CURSOR, get(task + PROBE_PATH_BEGIN));
    task[PROBE_RESET_SEARCH] = 1;
    put(task + PROBE_MAX_RISK, reply->risk);
    put(task + HOSTILE_LIFETIME, reply->lifetime);
    put(task + HOSTILE_TRAVEL, reply->features[68]);
    put(task + HOSTILE_DANGER, reply->features[69]);
    put(task + HOSTILE_RISK, reply->features[70]);
    copy(pending->vector, reply->features, sizeof(reply->features));
    put(task + HOSTILE_FEATURES + 8, (u32)pending->vector + sizeof(reply->features));
    copy((void*)KIND6_RNG, &reply->random, sizeof(reply->random));
    put(budget + 8, reply->budget);
    put(score, reply->score);
    task[HOSTILE_EMITTED] = 1;
}

/* The selector already owns this thread and the prepared primary bank.
 * Pass typed previous-task filter inputs so the worker can evaluate,
 * filter, and rank an eligible kind-6 proposal in one exchange. */
static int task_kind6(u8* brain, u8* task, u8* source, u8* budget, const u8* previous,
                      float* score, MnmSelectorInput offer, MnmSelectorResult* decision, int* weighted) {
    if ((u32)brain != KIND6_PRIMARY || get(task) + 8 != HOSTILE_PROBES_SLOT ||
        get((void*)HOSTILE_PROBES_SLOT) != HOSTILE_PROBES_ORIGINAL)
        return 0;
    const u32 error = GetLastError();
    const int tick = (int)get(brain + TASK_TICK);
    MnmOwnerSelectorV8* channel = (MnmOwnerSelectorV8*)selector_wire;
    struct Kind6Pending pending;
    int applied = 0;
    offer.score = 0;
    offer.budget = get(budget + 8);
    if (kind6_primary_task(task) && get(task + HOSTILE_SOURCE) == (u32)source &&
        kind6_peek(&pending, task, source, tick, (int)offer.budget) &&
        kind6_capture_input(&channel->v7.snapshot, task, source, pending.target, (int)offer.budget, tick) &&
        channel->v7.snapshot.owner == selector_mirror.owner) {
        MnmPreviousFilter filter = {0};
        if (previous && !previous[0x15]) {
            filter.active = 1;
            filter.weighted = previous[0x1a] != 0;
            filter.value = get(previous + 0x1b);
            filter.improvement = get((const void*)0x5d8654);
            if (replacement_compare(previous + 0x1b, (void*)0x5c5390) & REPLACEMENT_X87_LESS) {
                const u32 start = get(previous + 0xc);
                const int elapsed = tick - (int)start;
                const int lifetime = (int)(get(previous + 0x10) - start);
                if (lifetime > 0 && elapsed >= 0) {
                    filter.progress_known = 1;
                    filter.allow_positive = replacement_progress_below_limit(previous, elapsed, lifetime) != 0;
                }
            }
        }
        channel->previous = filter;
        SelectorRankContext rank = {0};
        if (selector_dispatch(&offer, decision, &rank, channel)) {
            kind6_commit(&channel->v7.candidate, &pending, task, score, budget);
            *weighted = rank.weighted;
            applied = 1;
        }
    }
    SetLastError(error);
    return applied;
}

static void task_kind6_search_begin(u8* brain, u8* task, u32 count, u32 slot) {
    selector_kind6_next_active = 0;
    selector_kind6_next_task = 0;
    kind6_fresh_search = 0;
    if (selector_kind6_search_installed && (u32)brain == KIND6_PRIMARY &&
        get(task) + 8 == HOSTILE_PROBES_SLOT &&
        get((void*)HOSTILE_PROBES_SLOT) == HOSTILE_PROBES_ORIGINAL &&
        kind6_primary_task(task)) {
        selector_kind6_next_active = 1;
        selector_kind6_next_task = task;
        selector_kind6_next_count = count;
        selector_kind6_next_slot = slot;
    }
}

static void task_kind6_search_end(void) {
    selector_kind6_next_active = 0;
    selector_kind6_next_task = 0;
    kind6_fresh_search = 0;
}

static int kind6_set_slot(u32 at, u32 value);
#include "owner_kind6_journey.h"

static u32 THIS kind6_next(u8* task, float* score, u8* budget, int tick) {
    const u32 error = GetLastError();
    const u32 start = kind6_clock();
    u8* source = (u8*)get(task + HOSTILE_SOURCE);
    Kind6Timing* row = kind6_timing(task, source, tick, 2);
    if (!row) {
        SetLastError(error);
        return ((HostileNext)HOSTILE_PROBES_ORIGINAL)(task,score,budget,tick);
    }
    row->before = get(budget + 8);
    struct Kind6Pending pending;
    const MnmKind6Reply* reply = 0;
    u32 result;
    if (kind6_wire && !kind6_worker_disabled && world()) {
        const u32 ordinal = kind6_wire->request + 1;
        const u32 capture = kind6_clock();
        const int captured = ordinal <= MNM_KIND6_REQUEST_LIMIT &&
            kind6_peek(&pending, task, source, tick, (int)row->before) &&
            kind6_capture_input(&kind6_wire->input,task,source,pending.target,(int)row->before,tick);
        const u32 exchange = kind6_clock();
        row->capture = exchange - capture;
        row->route = KIND6_INELIGIBLE;
        if (captured) {
            kind6_wire->operation = MNM_KIND6_PROPOSE;
            const int exchanged = summon_worker_exchange(kind6_wake,kind6_deadline,
                &kind6_wire->request,&kind6_wire->reply,ordinal,exchange);
            row->exchange = kind6_clock() - exchange;
            row->route = KIND6_TIMED_OUT;
            if (exchanged == SUMMON_WORKER_REPLIED) {
                const MnmKind6Reply* output = &kind6_wire->output;
                row->route = KIND6_FALLBACK;
                row->decode_ns = output->decode_ns;
                row->evaluate_ns = output->evaluate_ns;
                if (kind6_reply_valid(output, ordinal, row->before))
                    reply = output;
            } else {
                /* A late response owns its outstanding request. Never reuse
                 * the shared buffer after losing that transaction. */
                kind6_worker_disabled = 1;
            }
        }
    }
    SetLastError(error);
    if (reply && kind6_mode == MNM_KIND6_APPLY) {
        kind6_commit(reply,&pending,task,score,budget);
        row->route = KIND6_APPLIED;
        result = 1;
    } else {
        kind6_search_active = kind6_completion_active = 0;
        kind6_original_timing = row;
        const u32 original = kind6_clock();
        result = ((HostileNext)HOSTILE_PROBES_ORIGINAL)(task,score,budget,tick);
        const u32 original_error = GetLastError();
        const u32 end = kind6_clock();
        kind6_original_timing = 0;
        row->original = end - original;
        if (kind6_completion_active)
            row->completion = end - kind6_completion_start;
        if (reply) {
            row->route = kind6_matches(reply,&pending,task,score,budget,result) ?
                         KIND6_SHADOW_MATCH : KIND6_SHADOW_DIFF;
            if (row->route == KIND6_SHADOW_DIFF)
                kind6_worker_disabled = 1;
        }
        SetLastError(original_error);
    }
    const u32 end_error = GetLastError();
    row->result = result & 255;
    row->after = get(budget + 8);
    if (row->result) {
        row->score = get(score);
        const u8* data;
        if (kind6_fixed_vector(task + HOSTILE_FEATURES, MNM_KIND6_FEATURES, 4, &data)) {
            row->proposal = kind6_hash(data, MNM_KIND6_FEATURES * 4);
            kind6_journey_offer(row, task, source, data);
        }
        row->rng = kind6_hash((const void*)KIND6_RNG, sizeof(MnmKind6Random));
    } else {
        kind6_journey_step(KIND6_SLICE, row, source);
    }
    row->total = kind6_clock() - start;
    SetLastError(end_error);
    return result;
}

static int kind6_set_slot(u32 at, u32 value) {
    u32 protect, ignored;
    if (!VirtualProtect((void*)at,4,4,&protect))
        return 0;
    put((void*)at,value);
    VirtualProtect((void*)at,4,protect,&ignored);
    return 1;
}

static const struct {
    u32 address, size;
    const u8* expected;
    const void* hook;
} kind6_timing_sites[] = {
    {KIND6_SEARCH_ENTRY, sizeof(kind6_search_entry_bytes), kind6_search_entry_bytes, kind6_search_enter},
    {KIND6_SEARCH_INITIALIZED, sizeof(kind6_search_initialized_bytes), kind6_search_initialized_bytes, kind6_search_initialized},
    {KIND6_SEARCH_EXIT, sizeof(hostile_probes_exit_bytes), hostile_probes_exit_bytes, kind6_search_leave},
    {HOSTILE_CANDIDATE_SITE, sizeof(hostile_candidate_bytes), hostile_candidate_bytes, kind6_complete},
};
enum { KIND6_TIMING_SITES = sizeof(kind6_timing_sites) / sizeof(kind6_timing_sites[0]) };

static int kind6_write_timing_site(u32 index, int install) {
    const u32 address = kind6_timing_sites[index].address;
    const u32 size = kind6_timing_sites[index].size;
    u32 protection, ignored;
    if (!VirtualProtect((void*)address, size, 0x40, &protection))
        return 0;
    if (install) {
        *(u8*)address = 0xe9;
        put((void*)(address + 1), (u32)kind6_timing_sites[index].hook - address - 5);
        if (size == 6)
            *(u8*)(address + 5) = 0x90;
    } else {
        copy((void*)address, kind6_timing_sites[index].expected, size);
    }
    FlushInstructionCache(GetCurrentProcess(), (void*)address, size);
    VirtualProtect((void*)address, size, protection, &ignored);
    return 1;
}

static void kind6_install(void) {
    char setting[2];
    u32 frequency[2];
    if (GetEnvironmentVariableA("MNM_OWNER_KIND6_PROFILE_ACTIVE", setting, 2) != 1 || setting[0] != '1' ||
        hostile_preparation_enabled || hostile_probes_enabled || hostile_candidate_enabled ||
        !same(KIND6_MATERIALIZE,kind6_materialize_bytes,sizeof(kind6_materialize_bytes)) ||
        !same(HOSTILE_PREPARATION_SLOT,hostile_preparation_slot_bytes,4) ||
        !same(HOSTILE_PROBES_SLOT,hostile_probes_slot_bytes,4) ||
        !QueryPerformanceFrequency(frequency) || frequency[1] || !frequency[0]) {
        if (!kind6_installed && selector_wire && selector_mode == SELECTOR_SWEEP_KIND6 &&
            !hostile_preparation_enabled && !hostile_probes_enabled && !hostile_candidate_enabled &&
            same(KIND6_MATERIALIZE, kind6_materialize_bytes, sizeof(kind6_materialize_bytes)) &&
            same(HOSTILE_PROBES_SLOT, hostile_probes_slot_bytes, 4)) {
            u32 patched = 0;
            for (; patched < 2; ++patched)
                if (!same(kind6_timing_sites[patched].address, kind6_timing_sites[patched].expected,
                          kind6_timing_sites[patched].size) || !kind6_write_timing_site(patched, 1))
                    break;
            if (patched == 2)
                selector_kind6_search_installed = 1;
            else
                while (patched)
                    kind6_write_timing_site(--patched, 0);
        }
        return;
    }
    if (!kind6_set_slot(HOSTILE_PREPARATION_SLOT,(u32)&kind6_prepare))
        return;
    if (!kind6_set_slot(HOSTILE_PROBES_SLOT,(u32)&kind6_next)) {
        kind6_set_slot(HOSTILE_PREPARATION_SLOT,HOSTILE_PREPARATION_ORIGINAL);
        return;
    }
    u32 installed = 0;
    for (; installed < KIND6_TIMING_SITES; ++installed)
        if (!same(kind6_timing_sites[installed].address, kind6_timing_sites[installed].expected,
                  kind6_timing_sites[installed].size) || !kind6_write_timing_site(installed, 1))
            break;
    if (installed != KIND6_TIMING_SITES) {
        while (installed)
            kind6_write_timing_site(--installed, 0);
        kind6_set_slot(HOSTILE_PREPARATION_SLOT,HOSTILE_PREPARATION_ORIGINAL);
        kind6_set_slot(HOSTILE_PROBES_SLOT,HOSTILE_PROBES_ORIGINAL);
        return;
    }
    kind6_installed = 1;
    kind6_frequency = frequency[0];
    kind6_wire = summon_worker_open("MNM_OWNER_KIND6_CHANNEL", MNM_KIND6_MAGIC, MNM_KIND6_V2_VERSION,
                                   MNM_KIND6_V2_BYTES, &kind6_wake, &kind6_deadline);
    if (kind6_wire) {
        kind6_mode = kind6_wire->mode;
        /* This opt-in probe decodes a graph and model before evaluating the
         * proposal, so give it a dedicated 24 ms experimental deadline. */
        kind6_deadline = kind6_frequency / 125 * 3;
    }
    if (kind6_mode != MNM_KIND6_SHADOW && kind6_mode != MNM_KIND6_APPLY)
        kind6_worker_disabled = 1;
    kind6_journey_begin();
}

static void kind6_close(void) {
    if (kind6_wire)
        UnmapViewOfFile(kind6_wire);
    if (kind6_wake)
        CloseHandle(kind6_wake);
    if (selector_kind6_search_installed) {
        selector_kind6_search_installed = 0;
        for (u32 i = 0; i < 2; ++i)
            kind6_write_timing_site(i, 0);
    }
    if (!kind6_installed)
        return;
    kind6_journey_end();
    kind6_set_slot(HOSTILE_PREPARATION_SLOT,HOSTILE_PREPARATION_ORIGINAL);
    kind6_set_slot(HOSTILE_PROBES_SLOT,HOSTILE_PROBES_ORIGINAL);
    for (u32 i = 0; i < KIND6_TIMING_SITES; ++i)
        kind6_write_timing_site(i, 0);
    HANDLE file = CreateFileA("owner-kind6-timing-v1.bin",0x40000000,1,0,1,0x80,0);
    if (file != (HANDLE)-1) {
        const u32 header[] = {0x3154364b,1,sizeof(Kind6Timing),kind6_frequency,kind6_mode,
                             kind6_timing_count,kind6_timing_dropped};
        u32 written;
        if (WriteFile(file,header,sizeof(header),&written,0) && written == sizeof(header))
            WriteFile(file,kind6_timings,kind6_timing_count*sizeof(kind6_timings[0]),&written,0);
        CloseHandle(file);
    }
}
