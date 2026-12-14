#pragma once
#include "../../protocols/include/mnm/owner_selector_v8.h"
#include "owner_kind6_reply.h"
#include "summon_worker_guest.h"

#define MNM_SELECTOR_GUEST 1
#define MNM_SELECTOR_NATIVE_TRANSITIONS 1
static MnmOwnerSelectorV6* selector_wire;
static HANDLE selector_wake;
static u32 selector_deadline, selector_thread, selector_mode, selector_stopped;
static u32 selector_sequence, selector_batch, selector_count, selector_slot;

static MnmSweepState selector_mirror;

static int selector_owns_sweep(void) {
    if (!selector_wire || selector_mode < SELECTOR_SWEEP)
        return 0;
    const u32 thread = GetCurrentThreadId();
    __sync_bool_compare_and_swap(&selector_thread, 0, thread);
    return __atomic_load_n(&selector_thread, __ATOMIC_RELAXED) == thread;
}

static void selector_close(void) {
    if (selector_wire)
        UnmapViewOfFile(selector_wire);
    if (selector_wake)
        CloseHandle(selector_wake);
    selector_wire = 0;
    selector_wake = 0;
    selector_thread = selector_stopped = selector_sequence = selector_batch = 0;
}

static void selector_open(void) {
    u32 frequency;
    char flag[2];
    const int combined = GetEnvironmentVariableA("MNM_OWNER_SELECTOR_KIND6_CHANNEL", flag, 2) != 0;
    selector_wire = summon_worker_open_timed(
        combined ? "MNM_OWNER_SELECTOR_KIND6_CHANNEL" : "MNM_OWNER_SELECTOR_CHANNEL",
        MNM_SELECTOR_MAGIC, combined ? 8 : 6, combined ? MNM_SELECTOR_V8_BYTES : MNM_SELECTOR_V6_BYTES,
        &selector_wake, &selector_deadline, &frequency);
    if (!selector_wire)
        return;
    selector_wire->frequency = frequency;
    selector_wire->deadline = selector_deadline;
    selector_mode = selector_wire->mode;
    if (combined)
        ((MnmOwnerSelectorV8*)selector_wire)->kind6_deadline = selector_deadline * 3;
    if (combined ? selector_mode != SELECTOR_SWEEP_KIND6 :
        (selector_mode < SELECTOR_SHADOW || selector_mode > SELECTOR_SWEEP))
        selector_close();
}

static int selector_equal(const void* a, const void* b, u32 size) {
    const u8* x = a;
    const u8* y = b;
    for (u32 i = 0; i < size; ++i)
        if (x[i] != y[i])
            return 0;
    return 1;
}

static int selector_valid(const MnmOwnerSelectorV6* wire, u32 sequence) {
    const int combined = selector_mode == SELECTOR_SWEEP_KIND6;
    return wire->magic == MNM_SELECTOR_MAGIC && wire->version == (combined ? 8u : 6u) &&
           wire->bytes == (combined ? MNM_SELECTOR_V8_BYTES : MNM_SELECTOR_V6_BYTES) && wire->mode == selector_mode &&
           wire->ready == 1 && wire->request == sequence && wire->reply == sequence;
}

/* Validate the shape of the chosen transition before using it as an
 * evaluator index. Only the worker decides whether the grant permits
 * progress. No local budget calculation or reference result is required. */
static int selector_safe_transition(const MnmSelectorInput* in, const MnmSelectorResult* out) {
    if (in->count > MNM_SELECTOR_SLOTS || in->slot > in->count ||
        in->reset > 1 || in->root > 1 || out->slot > in->count ||
        out->score || out->best || out->ties || out->weight || out->consume || out->save)
        return 0;
    if (out->action != SELECTOR_VISIT && out->action != SELECTOR_YIELD &&
        out->action != SELECTOR_FINISH)
        return 0;
    if ((out->action == SELECTOR_VISIT && out->slot == in->count) ||
        (out->action == SELECTOR_FINISH && out->slot != in->count))
        return 0;
    if (in->event == SELECTOR_BEGIN)
        return out->slot == (in->reset ? 0 : in->slot) &&
               out->debit == (in->reset && in->root) &&
               out->prepare == (in->reset && in->count) &&
               (out->action != SELECTOR_YIELD || out->debit);
    return in->event == SELECTOR_EXHAUSTED && !in->reset && in->slot < in->count &&
           !out->debit && out->slot == in->slot + (out->action != SELECTOR_YIELD) &&
           out->prepare == (out->action == SELECTOR_VISIT);
}

static u32 selector_request(const MnmSelectorInput* input, MnmSelectorResult* reply,
                            MnmSelectorStop* detail, int kind6_kind) {
    MnmOwnerSelectorV6* wire = selector_wire;
    MnmOwnerSelectorV8* v8 = (MnmOwnerSelectorV8*)wire;
    u32 clock[2];
    if (selector_sequence >= MNM_SELECTOR_LIMIT)
        return SELECTOR_LIMIT_REACHED;
    if (!QueryPerformanceCounter(clock))
        return SELECTOR_START_CLOCK;
    MnmSelectorInput request = *input;
    if (selector_mode >= SELECTOR_SWEEP) {
        /* Ranking consumes the planner's incumbent, never an offer-supplied
         * incumbent. The mirror is checked independently on both sides. */
        if (input->event == SELECTOR_OFFER || input->event == SELECTOR_RESOLVE) {
            if (input->best != selector_mirror.best || input->ties != selector_mirror.ties ||
                input->weight != selector_mirror.weight)
                return SELECTOR_RANK_CONTEXT;
            request.best = request.ties = request.weight = 0;
        }
    }
    MnmPreviousFilter saved_previous = {0};
    u32 saved_expansions = 0, saved_penalty = 0;
    if (kind6_kind == 1)
        copy(&saved_previous, &v8->previous, sizeof(saved_previous));
    else if (kind6_kind == 2) {
        saved_expansions = v8->search_expansions;
        saved_penalty = v8->search_flags;
    }
    const u32 history_event = kind6_kind == 1 ? SELECTOR_KIND6_PROPOSAL :
                              kind6_kind == 2 ? SELECTOR_KIND6_SEARCH : input->event;
    const u32 active_deadline = kind6_kind ? v8->kind6_deadline : selector_deadline;
    const u32 next = ++selector_sequence;
    detail->event = history_event;
    detail->phase = SELECTOR_SENT;
    copy(&wire->input, &request, sizeof(request));
    if (selector_mode >= SELECTOR_SWEEP)
        copy(&wire->mirror, &selector_mirror, sizeof(selector_mirror));
    wire->result.action = 0;
    wire->weighted = 0;
    if (input->event == SELECTOR_OFFER && !kind6_kind)
        ++wire->offers;
    if (input->event == SELECTOR_RESOLVE)
        ++wire->draw_requests;
    MnmSelectorExchange* entry = &wire->history[(next - 1) % MNM_SELECTOR_HISTORY];
    entry->sequence = next;
    entry->event = history_event;
    entry->start[0] = clock[0];
    entry->start[1] = clock[1];
    SummonWorkerPolls polls = {0};
    const int status = summon_worker_wait(selector_wake, active_deadline,
        &wire->request, &wire->reply, next, clock[0], &detail->elapsed, &polls);
    /* The last poll clock precedes the acquire. Only a new sample after
     * the acquire can bound the worker publication from above. */
    u32 ack[2];
    entry->acknowledged = status == SUMMON_WAIT_REPLY && QueryPerformanceCounter(ack)
                            ? ack[0] - clock[0] + 1 : 0;
    entry->polls = polls.samples;
    entry->first = polls.first;
    entry->previous = polls.previous;
    entry->last = polls.last;
    switch (status) {
    case SUMMON_WAKE_SEEK:
    case SUMMON_WAKE_WRITE:
        detail->win32_error = GetLastError();
        return status == SUMMON_WAKE_SEEK ? SELECTOR_WAKE_SEEK : SELECTOR_WAKE_WRITE;
    case SUMMON_WAKE_SHORT: return SELECTOR_WAKE_SHORT;
    case SUMMON_WAIT_CLOCK: return SELECTOR_WAIT_CLOCK;
    case SUMMON_WAIT_DEADLINE: return SELECTOR_DEADLINE;
    }
    MnmSelectorTiming* timing = 0;
    if (kind6_kind == 1)
        timing = &v8->kind6_timing[0];
    else if (kind6_kind == 2)
        timing = &v8->kind6_timing[1];
    else if (input->event >= SELECTOR_BEGIN && input->event <= SELECTOR_RESOLVE)
        timing = &wire->timing[input->event - 1];
    if (timing) {
        ++timing->samples;
        if (detail->elapsed > timing->peak)
            timing->peak = detail->elapsed;
        timing->total_low += detail->elapsed;
        timing->total_high += timing->total_low < detail->elapsed;
    }
    if (!selector_valid(wire, next))
        return SELECTOR_REPLY_HEADER;
    if (!selector_equal(&request, &wire->input, sizeof(request)))
        return SELECTOR_CHANGED_INPUT;
    if (kind6_kind == 1 && !selector_equal(&saved_previous, &v8->previous, sizeof(saved_previous)))
        return SELECTOR_CHANGED_INPUT;
    if (kind6_kind == 2 && (v8->search_expansions != saved_expansions ||
                            v8->search_flags != saved_penalty))
        return SELECTOR_CHANGED_INPUT;
    if (selector_mode >= SELECTOR_SWEEP) {
        if (!selector_equal(&wire->mirror, &selector_mirror, sizeof(selector_mirror)))
            return SELECTOR_CHANGED_INPUT;
        MnmSweepState expected = selector_mirror;
        const u32 disposition = wire->disposition;
        if (input->event == SELECTOR_BEGIN) {
            if (input->reset ? disposition != SWEEP_STARTED :
                (disposition != SWEEP_RESUMED && disposition != SWEEP_IMPORTED))
                return SELECTOR_BATCH_CONTEXT;
            if (input->reset)
                expected.weight = 0;
        } else if (disposition == SWEEP_LOCAL) {
            if ((input->event != SELECTOR_OFFER && kind6_kind != 2) || wire->result.action)
                return SELECTOR_RANK_CONTEXT;
        } else if (disposition != SWEEP_CONTINUED || !wire->result.action) {
            return SELECTOR_BATCH_CONTEXT;
        }
        if (wire->result.action == SELECTOR_RANK) {
            expected.best = wire->result.best;
            expected.ties = wire->result.ties;
            expected.weight = wire->result.weight;
            if (wire->result.save) {
                expected.winner = input->slot;
                expected.saved = 1;
            }
        }
        if (!selector_equal(&wire->checkpoint, &expected, sizeof(expected)))
            return SELECTOR_BATCH_CONTEXT;
    }
    copy(reply, &wire->result, sizeof(*reply));
    return SELECTOR_OK;
}

typedef struct {
    u32 (*draw)(void);
    u32 word;
    int drawn, weighted;
} SelectorRankContext;

static int selector_safe_rank(const MnmSelectorInput* in, const MnmSelectorResult* out,
                              u32 weighted, int drawn) {
    if (out->action != SELECTOR_RANK || out->slot != in->slot || out->prepare || out->debit ||
        out->consume != (u32)drawn || out->save > in->save || weighted > in->weighted ||
        (out->score & 0x7f800000u) == 0x7f800000u || (out->best & 0x7f800000u) == 0x7f800000u ||
        (out->weight >= 0x7f800000u && out->weight != 0x80000000u))
        return 0;
    if (weighted)
        return out->ties == in->ties && drawn == ((out->weight & 0x7fffffffu) != 0);
    if (out->weight != in->weight)
        return 0;
    return drawn ? (out->ties == 1 || out->ties == in->ties + 1)
                 : (out->ties == in->ties && !out->save);
}

/* Return true only after committing a worker decision. The caller can then
 * skip local computation. Never repeat a callback or draw. */
static int selector_dispatch(const MnmSelectorInput* input, MnmSelectorResult* decision,
                             SelectorRankContext* rank, MnmOwnerSelectorV8* proposal) {
    MnmOwnerSelectorV6* wire = selector_wire;
    if (!wire)
        return 0;
    int applied = 0;
    const int native = selector_mode >= SELECTOR_TRANSITIONS && input->event != SELECTOR_OFFER;
    const u32 error = GetLastError();
    const u32 thread = GetCurrentThreadId();
    __sync_bool_compare_and_swap(&selector_thread, 0, thread);
    if (__atomic_load_n(&selector_thread, __ATOMIC_RELAXED) != thread)
        goto done;
    if (selector_stopped) {
        ++wire->local_after_stop;
        goto done;
    }

    MnmSelectorResult reply = {0};
    MnmSelectorStop detail = {.event = proposal ? SELECTOR_KIND6_PROPOSAL : input->event,
                              .count = input->count, .slot = input->slot};
    u32 reason = SELECTOR_STALE_HEADER;
    if (!selector_valid(wire, selector_sequence))
        goto failed;
    if (input->event == SELECTOR_BEGIN)
        selector_batch = 0;
    /* Empty intermediate slots use the published program. Return the
     * terminal exhaustion to the owner so it can persist yield or finish. */
    int cached = 0;
    if (input->event == SELECTOR_EXHAUSTED && selector_batch) {
        reason = SELECTOR_BATCH_CONTEXT;
        if (wire->batch_request != selector_batch || input->count != selector_count ||
            input->slot != selector_slot || input->slot >= MNM_SELECTOR_SLOTS ||
            input->reset || input->root > 1)
            goto failed;
        const u32 positive = input->budget != 0 && input->budget <= 0x7fffffffu;
        const MnmSelectorTransition next = wire->exhausted[input->slot][positive];
        if (selector_mode < SELECTOR_SWEEP || next.action == SELECTOR_VISIT) {
            reply.action = next.action;
            reply.slot = next.slot;
            reply.prepare = next.prepare;
            detail.phase = SELECTOR_FROM_BATCH;
            ++wire->batched;
            cached = 1;
        }
    }
    if (!cached) {
        if (selector_mode == SELECTOR_SWEEP_KIND6) {
            MnmOwnerSelectorV8* v8 = (MnmOwnerSelectorV8*)wire;
            v8->v7.proposal_request = proposal ? selector_sequence + 1 : 0;
            v8->search_request = 0;
        }
        reason = selector_request(input, &reply, &detail, proposal ? 1 : 0);
        if (reason)
            goto failed;
        if (proposal) {
            reason = SELECTOR_RANK_SHAPE;
            const MnmKind6Reply* candidate = &proposal->v7.candidate;
            if (proposal->v7.proposal_request != selector_sequence || candidate->ordinal != selector_sequence)
                goto failed;
            if (reply.action == SELECTOR_FILTERED) {
                if (!proposal->previous.active || reply.slot != input->slot ||
                    reply.prepare || reply.debit || reply.consume || reply.save || wire->weighted ||
                    reply.score != candidate->score || reply.best != selector_mirror.best ||
                    reply.ties != selector_mirror.ties || reply.weight != selector_mirror.weight ||
                    !kind6_reply_valid(candidate, selector_sequence, input->budget) ||
                    (candidate->random.right + MNM_KIND6_RANDOM - candidate->random.left) %
                        MNM_KIND6_RANDOM != 103)
                    goto failed;
                ++proposal->filtered;
                copy(decision, &reply, sizeof(reply));
                ++wire->applied;
                applied = 1;
                goto done;
            }
            if (reply.action) {
                if (reply.action != SELECTOR_RANK || reply.consume > 1 ||
                    !kind6_reply_valid(candidate, selector_sequence, input->budget) ||
                    (candidate->random.right + MNM_KIND6_RANDOM - candidate->random.left) %
                        MNM_KIND6_RANDOM != 103)
                    goto failed;
                rank->drawn = reply.consume;
            } else {
                if (candidate->accepted)
                    goto failed;
                ++proposal->v7.declined;
            }
        }
        if (!reply.action) {
            ++wire->refused;
            goto done;
        }
    }
    if (rank) {
        reason = SELECTOR_RANK_CONTEXT;
        if (selector_mode < SELECTOR_RANKING || input->event != SELECTOR_OFFER ||
            input->slot >= input->count || input->count > MNM_SELECTOR_SLOTS)
            goto failed;
        if (reply.action == SELECTOR_NEED_DRAW) {
            const MnmSelectorResult request = {SELECTOR_NEED_DRAW, input->slot, 0, 0, 0, 0, 0, 0, 0, 0};
            reason = SELECTOR_DRAW_SHAPE;
            if (!selector_equal(&reply, &request, sizeof(reply)) || wire->weighted)
                goto failed;
            detail.event = SELECTOR_RESOLVE;
            detail.phase = SELECTOR_BEFORE_SEND;
            detail.elapsed = 0;
            reason = SELECTOR_LIMIT_REACHED;
            if (selector_sequence >= MNM_SELECTOR_LIMIT)
                goto failed;
            MnmSelectorInput resolve = *input;
            resolve.event = SELECTOR_RESOLVE;
            SetLastError(error);
            resolve.draw = rank->word = rank->draw();
            rank->drawn = 1;
            detail.drawn = 1;
            reason = SELECTOR_DRAW_HEADER;
            if (!selector_valid(wire, selector_sequence))
                goto failed;
            reason = selector_request(&resolve, &reply, &detail, 0);
            if (reason)
                goto failed;
        }
        const u32 weighted = wire->weighted;
        reason = SELECTOR_RANK_SHAPE;
        if (!selector_safe_rank(input, &reply, weighted, rank->drawn))
            goto failed;
        rank->weighted = weighted;
        ++wire->ranked;
        if (proposal) {
            ++wire->offers;
            ++proposal->v7.completed;
            proposal->v7.draws += reply.consume;
        }
    } else if (native) {
        reason = SELECTOR_TRANSITION_SHAPE;
        if (!selector_safe_transition(input, &reply))
            goto failed;
    } else if (!selector_equal(&reply, decision, sizeof(reply))) {
        reason = SELECTOR_DISAGREEMENT;
        goto failed;
    }
    if (input->event != SELECTOR_OFFER) {
        if (reply.action != SELECTOR_VISIT) {
            selector_batch = 0;
        } else {
            if (input->event == SELECTOR_BEGIN) {
                reason = SELECTOR_BATCH_MISSING;
                if (wire->batch_request != selector_sequence || input->count > MNM_SELECTOR_SLOTS)
                    goto failed;
                selector_batch = selector_sequence;
                selector_count = input->count;
            }
            selector_slot = reply.slot;
        }
    }
    if (selector_mode >= SELECTOR_SWEEP) {
        if (input->event == SELECTOR_BEGIN) {
            if (wire->disposition == SWEEP_STARTED)
                ++wire->started;
            else if (wire->disposition == SWEEP_RESUMED)
                ++wire->resumed;
            else
                ++wire->imported;
        }
        if (reply.action == SELECTOR_YIELD)
            ++wire->yielded;
        if (reply.action == SELECTOR_FINISH)
            ++wire->finished;
    }
    if (selector_mode != SELECTOR_SHADOW) {
        copy(decision, &reply, sizeof(reply));
        ++wire->applied;
        applied = 1;
    } else {
        ++wire->matched;
    }
    goto done;
failed:
    selector_stopped = 1;
    detail.reason = reason;
    detail.sequence = selector_sequence;
    detail.reply = __atomic_load_n(&wire->reply, __ATOMIC_ACQUIRE);
    copy(&wire->stop, &detail, sizeof(detail));
    if (reason == SELECTOR_DISAGREEMENT)
        ++wire->mismatched;
    else
        ++wire->failed;
done:
    SetLastError(error);
    return applied;
}

static int selector_step(const MnmSelectorInput* input, MnmSelectorResult* decision,
                         SelectorRankContext* rank) {
    return selector_dispatch(input, decision, rank, 0);
}

static int selector_exchange(const MnmSelectorInput* input, MnmSelectorResult* decision) {
    return selector_step(input, decision, 0);
}

static int selector_dispatch_search(MnmOwnerSelectorV8* channel, u32 count, u32 slot,
                                    u32 expansions, u32 danger_penalty, int initial,
                                    int (*validate)(const MnmKind6SearchReply*, const void*),
                                    const void* context) {
    MnmOwnerSelectorV6* wire = selector_wire;
    if (!wire || selector_mode != SELECTOR_SWEEP_KIND6 || (MnmOwnerSelectorV8*)wire != channel)
        return 0;
    int applied = 0;
    const u32 error = GetLastError();
    const u32 thread = GetCurrentThreadId();
    __sync_bool_compare_and_swap(&selector_thread, 0, thread);
    if (__atomic_load_n(&selector_thread, __ATOMIC_RELAXED) != thread)
        goto done;
    if (selector_stopped) {
        ++wire->local_after_stop;
        goto done;
    }

    MnmSelectorInput input = {.event = SELECTOR_KIND6_SEARCH, .count = count, .slot = slot};
    MnmSelectorResult reply = {0};
    MnmSelectorStop detail = {.event = SELECTOR_KIND6_SEARCH, .count = count, .slot = slot};
    u32 reason = SELECTOR_STALE_HEADER;
    if (!selector_valid(wire, selector_sequence))
        goto failed;
    channel->v7.proposal_request = 0;
    channel->search_request = selector_sequence + 1;
    channel->search_expansions = expansions;
    channel->search_flags = (danger_penalty ? MNM_KIND6_SEARCH_DANGER : 0) |
                            (initial ? MNM_KIND6_SEARCH_YIELD_ONLY : 0);
    reason = selector_request(&input, &reply, &detail, 2);
    if (reason)
        goto failed;
    reason = SELECTOR_CHANGED_INPUT;
    if (channel->search_request != selector_sequence)
        goto failed;
    if (!reply.action) {
        reason = SELECTOR_TRANSITION_SHAPE;
        if (channel->resumed.accepted)
            goto failed;
        ++channel->search_declined;
        ++wire->refused;
        goto done;
    }
    reason = SELECTOR_TRANSITION_SHAPE;
    if (reply.action != SELECTOR_SEARCH || reply.slot != slot || reply.prepare || reply.debit ||
        reply.score || reply.best || reply.ties || reply.weight || reply.consume || reply.save ||
        wire->weighted || channel->resumed.accepted != 1 ||
        (validate && !validate(&channel->resumed, context)))
        goto failed;
    if (initial)
        ++channel->initial_applied;
    else
        ++channel->resumed_applied;
    ++wire->applied;
    applied = 1;
    goto done;
failed:
    selector_stopped = 1;
    detail.reason = reason;
    detail.sequence = selector_sequence;
    detail.reply = __atomic_load_n(&wire->reply, __ATOMIC_ACQUIRE);
    copy(&wire->stop, &detail, sizeof(detail));
    ++wire->failed;
done:
    SetLastError(error);
    return applied;
}
