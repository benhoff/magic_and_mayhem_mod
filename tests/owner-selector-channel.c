/* Run the production guest exchange against a real worker with Linux file
 * operations in place of Win32 and deterministic timeout/corruption controls. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

typedef unsigned char u8;
typedef uint32_t u32;
typedef void* HANDLE;
static u32 error = 19, thread = 1;
static int wake_fd, fault;
static int fail_start, fail_wait, fail_seek, short_write, change_input, clock_calls;
static u32 fixed_deadline;
static int delay_poll;
static u32 GetLastError(void) { return error; }
static void SetLastError(u32 n) { error = n; }
static u32 GetCurrentThreadId(void) { return thread; }
static int QueryPerformanceCounter(u32* now) {
    if (fail_start || (fail_wait && clock_calls++))
        return 0;
    if (fixed_deadline) {
        now[0] = clock_calls++ ? fixed_deadline - 1 : UINT32_MAX; /* include counter wrap */
        now[1] = 0;
        return 1;
    }
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    uint64_t ticks = (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
    now[0] = (u32)ticks;
    now[1] = (u32)(ticks >> 32);
    return 1;
}
static u32 SetFilePointer(HANDLE h, u32 a, u32 b, u32 c) {
    assert(h && !a && !b && !c);
    error = 47;
    return fail_seek ? UINT32_MAX : 0;
}
static int WriteFile(HANDLE, const void*, u32, u32*, void*);
extern u32 GetEnvironmentVariableA(const char*, char*, u32);
extern int QueryPerformanceFrequency(u32*);
extern HANDLE CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
extern HANDLE CreateFileMappingA(HANDLE, void*, u32, u32, u32, void*);
extern int CloseHandle(HANDLE);
extern void* MapViewOfFile(HANDLE, u32, u32, u32, u32);
extern int UnmapViewOfFile(void*);
#define copy memcpy
#include "../runtime/rts-controls/owner_selector_guest.h"
#include "../runtime/rts-controls/owner_selector_step.h"

static u32 draws, draw_word, fail_after_draw;
static u32 task_draw(void) {
    ++draws;
    if (fail_after_draw)
        fault = 5;
    return draw_word;
}
static float task_read_score(const u32* p) {
    float value;
    memcpy(&value, p, sizeof value);
    return value;
}
static void task_write_score(u32* p, float value) { memcpy(p, &value, sizeof value); }
enum { REPLACEMENT_X87_EQUAL = 0x4000 };
static unsigned replacement_compare(const float* score, const void* one) {
    assert((uintptr_t)one == 0x5c5390);
    return *score == 1 || *score != *score ? REPLACEMENT_X87_EQUAL : 0;
}
#include "../runtime/rts-controls/owner_selector_rank.h"

static int WriteFile(HANDLE h, const void* p, u32 size, u32* written, void* async) {
    assert(h && !async && size == 4);
    if (short_write) {
        *written = size - 1;
        return 1;
    }
    if (change_input)
        ++selector_wire->input.count;
    if (fault) {
        *written = size;
        if (fault == 5)
            return 0; // fail the write after entropy was sampled
        if (fault == 6) {
            // Structurally valid skip even though PE32 would draw.
            selector_wire->result = (MnmSelectorResult){.action = SELECTOR_RANK,
                .score = selector_wire->input.score, .best = selector_wire->input.best};
            selector_wire->reply = selector_wire->request;
        } else if (fault == 3) {
            selector_wire->result.action = SELECTOR_VISIT;
            selector_wire->result.slot = 257;
            selector_wire->reply = selector_wire->request;
        } else if (fault == 4) {
            selector_wire->reply = selector_wire->request;
        } else if (fault == 2) {
            selector_wire->result.action = SELECTOR_FINISH;
            selector_wire->reply = selector_wire->request;
        }
        return 1;
    }
    *written = pwrite(wake_fd, p, size, 0);
    if (delay_poll) {
        const struct timespec pause = {0, 25000000};
        assert(!nanosleep(&pause, NULL));
    }
    return *written == size;
}

#include "owner-selector-kind6.h"

int main(int argc, char** argv) {
    assert(argc == 3 || argc == 4 || argc == 5);
    const int fd = open(argv[1], O_RDWR);
    wake_fd = open(argv[2], O_WRONLY);
    assert(fd >= 0 && wake_fd >= 0);
    const off_t size = lseek(fd, 0, SEEK_END);
    assert(size == MNM_SELECTOR_V6_BYTES || size == MNM_SELECTOR_V8_BYTES);
    selector_wire = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(selector_wire != MAP_FAILED);
    selector_mode = selector_wire->mode;
    selector_wake = &wake_fd;
    selector_wire->frequency = 1000000;
    selector_wire->deadline = selector_deadline = 500000;
    if (size == MNM_SELECTOR_V8_BYTES)
        ((MnmOwnerSelectorV8*)selector_wire)->kind6_deadline = selector_deadline * 3;
    if (argc == 5) {
        assert(size == MNM_SELECTOR_V8_BYTES && selector_mode == SELECTOR_SWEEP_KIND6);
        combined_test(argv[3], argv[4]);
        return 0;
    }
    if (argc == 4 && selector_mode == SELECTOR_SWEEP && strcmp(argv[3], "--stream")) {
        MnmSelectorInput in = {.event = SELECTOR_BEGIN, .count = 2, .reset = 1, .budget = 2};
        selector_mirror = (MnmSweepState){2, 0xc0000000u, 0, 0, 256, 0};
        assert(task_transition_step(&in).prepare);
        if (!strcmp(argv[3], "--wrong-owner")) {
            selector_mirror.owner = 4;
            in.event = SELECTOR_EXHAUSTED;
            in.reset = in.budget = 0;
            assert(task_transition_step(&in).action == SELECTOR_YIELD);
            assert(selector_stopped && selector_wire->stop.reason == SELECTOR_BATCH_CONTEXT);
            return 0;
        }
        const int fail = !strcmp(argv[3], "--sweep-draw");
        fail_after_draw = fail;
        float score = 2;
        int weighted = 0;
        MnmSelectorInput offer = {.event = SELECTOR_OFFER, .count = 2, .score = 0x40000000,
                                  .best = selector_mirror.best, .save = 1};
        const MnmSelectorResult rank = task_rank_step(offer, &score, 0, &weighted);
        assert(rank.save && rank.best == offer.score && draws == 1 && !weighted);
        if (fail) {
            assert(selector_stopped && selector_wire->stop.drawn && !selector_wire->ranked);
            return 0;
        }
        assert(!strcmp(argv[3], "--owners") && !selector_stopped);
        selector_mirror = (MnmSweepState){2, rank.best, rank.ties, rank.weight, 0, 1};
        in.event = SELECTOR_EXHAUSTED;
        in.reset = 0;
        assert(task_transition_step(&in).slot == 1);
        assert(selector_wire->batched == 1);
        in.slot = 1;
        in.budget = 0;
        assert(task_transition_step(&in).action == SELECTOR_YIELD);
        assert(selector_wire->checkpoint.saved && selector_wire->checkpoint.winner == 0);
        selector_mirror.saved = 0;
        MnmSweepState owner2 = selector_mirror;
        selector_mirror = (MnmSweepState){5, 0, 0, 0, 256, 0};
        in = (MnmSelectorInput){.event = SELECTOR_BEGIN, .count = 2, .root = 1, .reset = 1, .budget = 1};
        assert(task_transition_step(&in).action == SELECTOR_YIELD);
        selector_mirror = owner2;
        in.slot = 1;
        in.reset = 0;
        const MnmSelectorResult resume = task_transition_step(&in);
        assert(resume.action == SELECTOR_VISIT && !resume.prepare && resume.slot == 1);
        assert(selector_wire->resumed == 1 && selector_wire->checkpoint.winner == 0);
        in.event = SELECTOR_EXHAUSTED;
        assert(task_transition_step(&in).action == SELECTOR_FINISH);
        selector_mirror = (MnmSweepState){5, 0x3f000000, 0, 0, 256, 0};
        in.event = SELECTOR_BEGIN;
        in.slot = 0;
        assert(task_transition_step(&in).action == SELECTOR_VISIT);
        assert(selector_wire->imported == 1 && selector_wire->checkpoint.best == 0x3f000000);
        in.event = SELECTOR_EXHAUSTED;
        in.budget = 0;
        assert(task_transition_step(&in).action == SELECTOR_YIELD);
        assert(!selector_stopped && error == 19);
        return 0;
    }
    if (argc == 4 && (!strcmp(argv[3], "--delay-poll") || !strcmp(argv[3], "--delay-worker"))) {
        MnmSelectorInput in = {.event = SELECTOR_BEGIN, .count = 54, .slot = 3, .budget = 1};
        selector_wire->deadline = selector_deadline = 8000;
        for (unsigned i = 0; i < 24; ++i) {
            assert(task_transition_step(&in).action == SELECTOR_VISIT);
            assert(!selector_stopped);
        }
        /* Let the supervisor hold the real worker before the final request.
         * A separate control holds the guest after notification instead. */
        puts("ready");
        fflush(stdout);
        assert(getchar() == 'x');
        delay_poll = !strcmp(argv[3], "--delay-poll");
        assert(task_transition_step(&in).action == SELECTOR_VISIT);
        assert(selector_stopped && selector_wire->stop.reason == SELECTOR_DEADLINE);
        assert(task_transition_step(&in).action == SELECTOR_VISIT);
        assert(selector_wire->local_after_stop == 1 && error == 19);
        return 0;
    }
    if (argc == 4 && !strncmp(argv[3], "--diagnose-", 11)) {
        const char* test = argv[3] + 11;
        selector_wire->deadline = selector_deadline = 8000;
        fail_start = !strcmp(test, "start_clock");
        fail_wait = !strcmp(test, "wait_clock");
        fail_seek = !strcmp(test, "wake_seek");
        short_write = !strcmp(test, "wake_short");
        change_input = !strcmp(test, "changed_input");
        fixed_deadline = (!strcmp(test, "deadline") || !strcmp(test, "late")) ? selector_deadline : 0;
        fault = change_input || !strcmp(test, "deadline") ? 2 : 1;
        MnmSelectorInput in = {.event = SELECTOR_BEGIN, .count = 54, .slot = 3, .budget = 1};
        MnmSelectorResult out = task_transition_step(&in);
        assert(out.action == SELECTOR_VISIT && out.slot == 3 && selector_stopped);
        const MnmSelectorStop first = selector_wire->stop;
        if (!strcmp(test, "late")) {
            assert(!first.reply);
            selector_wire->reply = 1; /* publication after guest has fallen back */
        }
        in.event = SELECTOR_EXHAUSTED;
        out = task_transition_step(&in);
        assert(out.action == SELECTOR_VISIT && out.slot == 4);
        assert(!memcmp(&first, &selector_wire->stop, sizeof first));
        assert(selector_wire->local_after_stop == 1 && error == 19);
        /* Other guests retain the original three transport results. */
        u32 request = 0, reply = 1;
        if (!change_input && !fail_start) {
            const int result = summon_worker_exchange(selector_wake, 8000, &request, &reply, 1, UINT32_MAX);
            assert(result == (fail_seek || short_write ? SUMMON_WORKER_REFUSED : SUMMON_WORKER_TIMEOUT));
            assert(request == 1);
        }
        return 0;
    }
    if (argc == 4 && selector_mode == SELECTOR_RANKING && strcmp(argv[3], "--stream")) {
        MnmSelectorInput in = {.event = SELECTOR_OFFER, .count = 1, .score = 0x40000000, .save = 1};
        float score = 2;
        int weighted = -1;
        if (!strcmp(argv[3], "--pending")) {
            MnmSelectorResult reply;
            MnmSelectorStop detail = {0};
            assert(selector_request(&in, &reply, &detail, 0) == SELECTOR_OK && reply.action == SELECTOR_NEED_DRAW);
            in.event = SELECTOR_RESOLVE;
            ++in.ties;
            assert(selector_request(&in, &reply, &detail, 0) == SELECTOR_OK && !reply.action);
            --in.ties;
            assert(selector_request(&in, &reply, &detail, 0) == SELECTOR_OK && !reply.action);
            return 0;
        }
        if (!strcmp(argv[3], "--authority")) {
            fault = 6;
            MnmSelectorResult out = task_rank_step(in, &score, 0, &weighted);
            assert(!out.save && !out.consume && !draws && !weighted && selector_wire->ranked == 1);
        } else if (!strcmp(argv[3], "--weighted")) {
            in.weighted = 1;
            in.weight = 0x3f800000;
            draw_word = 0x40000000;
            MnmSelectorResult out = task_rank_step(in, &score, 0, &weighted);
            assert(weighted && draws == 1 && !out.save && out.weight == 0x40000000);
            --draw_word;
            out = task_rank_step(in, &score, 0, &weighted);
            assert(weighted && draws == 2 && out.save && out.best == in.score);
            // A value just below one rounds up on spill. It is still weighted.
            score = 1;
            in.score = 0x3f800000;
            in.bias = 0xb2800000;
            out = task_rank_step(in, &score, task_read_score(&in.bias), &weighted);
            assert(weighted && draws == 3 && out.score == in.score);
            in.reject_one = 1;
            out = task_rank_step(in, &score, task_read_score(&in.bias), &weighted);
            assert(!weighted && draws == 3 && !out.consume && !out.save);
            assert(selector_wire->ranked == 4 && selector_wire->draw_requests == 3);
        } else if (!strcmp(argv[3], "--reuse")) {
            in.best = in.score;
            in.ties = 1;
            draw_word = 1;
            fail_after_draw = 1;
            MnmSelectorResult out = task_rank_step(in, &score, 0, &weighted);
            assert(!weighted && out.consume && !out.save && out.ties == 2 && draws == 1);
            assert(selector_stopped && selector_wire->failed == 1 && !selector_wire->ranked);
        } else if (!strcmp(argv[3], "--refusal")) {
            in.best = 0xff800000; // outside the worker domain
            MnmSelectorResult out = task_rank_step(in, &score, 0, &weighted);
            assert(!weighted && out.save && draws == 1 && selector_wire->refused == 1);
            assert(!selector_stopped && selector_wire->request == 1 && !selector_wire->ranked);
        } else {
            int after = !strcmp(argv[3], "--after-draw");
            assert(after || !strcmp(argv[3], "--bad-rank"));
            if (after)
                fail_after_draw = 1;
            else
                fault = 3;
            MnmSelectorResult out = task_rank_step(in, &score, 0, &weighted);
            assert(!weighted && out.save && out.consume && out.best == in.score && draws == 1);
            assert(selector_stopped && selector_wire->failed == 1 && !selector_wire->ranked);
            assert(selector_wire->request == (after ? 2u : 1u));
            out = task_rank_step(in, &score, 0, &weighted);
            assert(out.save && draws == 2 && selector_wire->offers == 1);
        }
        assert(error == 19);
        return 0;
    }
    if (argc == 4 && selector_mode == SELECTOR_TRANSITIONS && strcmp(argv[3], "--stream")) {
        MnmSelectorInput in = {.event = SELECTOR_BEGIN, .count = 2, .root = 1, .reset = 1, .budget = 3};
        if (!strcmp(argv[3], "--timeout") || !strcmp(argv[3], "--invalid") || !strcmp(argv[3], "--refusal")) {
            fault = !strcmp(argv[3], "--timeout") ? 1 : !strcmp(argv[3], "--invalid") ? 3 : 4;
            fixed_deadline = fault == 1 ? selector_deadline : 0;
            const MnmSelectorResult local = task_transition_step(&in);
            assert(local.action == SELECTOR_VISIT && !local.slot && local.prepare && local.debit);
            assert(selector_wire->request == 1 && !selector_wire->applied && error == 19);
            assert(selector_wire->refused == (fault == 4));
            assert(selector_stopped == (fault != 4) && selector_wire->failed == selector_stopped);
            return 0;
        }
        const MnmSelectorResult start = task_transition_step(&in);
        assert(start.action == SELECTOR_VISIT && start.prepare && start.debit && !start.slot);
        assert(selector_wire->applied == 1 && selector_batch == 1);
        in.event = SELECTOR_EXHAUSTED;
        in.reset = 0;
        if (!strcmp(argv[3], "--stale")) {
            --selector_wire->batch_request;
        } else {
            assert(!strcmp(argv[3], "--batch"));
            // A legal early yield differs from the PE32 positive-budget
            // decision. Prove that this mode actually delegates the choice.
            selector_wire->exhausted[0][1] = (MnmSelectorTransition){0, SELECTOR_YIELD, 0};
            const MnmSelectorResult chosen = task_transition_step(&in);
            assert(chosen.action == SELECTOR_YIELD && !chosen.slot && !chosen.prepare);
            assert(!selector_stopped && !selector_batch && selector_wire->applied == 2);
            in.event = SELECTOR_BEGIN;
            assert(task_transition_step(&in).action == SELECTOR_VISIT);
            in.event = SELECTOR_EXHAUSTED;
            selector_wire->exhausted[0][1].slot = 0; // no forward progress
        }
        const u32 requests = selector_wire->request;
        const MnmSelectorResult fallback = task_transition_step(&in);
        assert(selector_stopped && selector_wire->failed == 1 && !selector_wire->mismatched);
        assert(fallback.action == SELECTOR_VISIT && fallback.slot == 1 && fallback.prepare);
        in.slot = 1;
        assert(task_transition_step(&in).action == SELECTOR_FINISH);
        assert(selector_wire->request == requests && error == 19);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[3], "--batch")) {
        // A resumed slice with just two slots left. Preserve slot 256 on
        // finish, and use the grant after the evaluator callback.
        MnmSelectorInput in = {.event = SELECTOR_BEGIN, .count = 256, .slot = 254};
        MnmSelectorResult visit = {.action = SELECTOR_VISIT, .slot = 254};
        selector_exchange(&in, &visit);
        assert(selector_wire->request == 1 && selector_batch == 1 && !selector_stopped);
        in.event = SELECTOR_EXHAUSTED;
        in.budget = 0x7fffffff;
        MnmSelectorResult next = {.action = SELECTOR_VISIT, .slot = 255, .prepare = 1};
        selector_exchange(&in, &next);
        assert(selector_wire->batched == 1 && selector_wire->request == 1 && !selector_stopped);
        MnmSelectorInput offer = {.event = SELECTOR_OFFER, .count = 256, .slot = 255,
                                  .score = 0x3f800000, .reject_one = 1};
        MnmSelectorResult rank = {.action = SELECTOR_RANK, .slot = 255, .score = offer.score};
        selector_exchange(&offer, &rank);
        assert(!selector_stopped && selector_wire->request == 2 && selector_wire->offers == 1);
        in.slot = 255;
        MnmSelectorResult finish = {.action = SELECTOR_FINISH, .slot = 256};
        selector_exchange(&in, &finish);
        assert(!selector_stopped && !selector_batch && selector_wire->batched == 2);
        in.event = SELECTOR_BEGIN;
        visit.slot = 255;
        selector_exchange(&in, &visit);
        in.event = SELECTOR_EXHAUSTED;
        in.budget = 0x80000000;
        MnmSelectorResult yield = {.action = SELECTOR_YIELD, .slot = 255};
        selector_exchange(&in, &yield);
        assert(!selector_stopped && !selector_batch && selector_wire->batched == 3);
        in.event = SELECTOR_BEGIN;
        selector_exchange(&in, &visit);
        assert(!selector_stopped && selector_batch == 4);
        in.event = SELECTOR_EXHAUSTED;
        in.budget = 0;
        if (selector_mode == 1)
            --selector_wire->batch_request;
        else
            selector_wire->exhausted[255][0].slot = 254;
        selector_exchange(&in, &yield);
        assert(selector_stopped && yield.action == SELECTOR_YIELD && yield.slot == 255 && error == 19);
        assert(selector_wire->failed == (selector_mode == 1));
        assert(selector_wire->mismatched == (selector_mode == 2));
        assert(selector_wire->matched == (selector_mode == 1 ? 7u : 0u));
        assert(selector_wire->applied == (selector_mode == 2 ? 7u : 0u));
        selector_exchange(&offer, &rank);
        assert(selector_wire->request == 4);
        return 0;
    }
    if (argc == 4) {
        /* The replay stream contains complete i386 requests and reference
         * replies. Run the normal guest compare and commit path per step. */
        assert(!strcmp(argv[3], "--stream"));
        MnmSelectorInput step;
        MnmSelectorResult reference;
        while (fread(&step, sizeof step, 1, stdin)) {
            assert(fread(&reference, sizeof reference, 1, stdin) == 1);
            MnmSelectorResult decision = reference;
            const u32 before = selector_wire->request;
            const u32 previous = draws;
            const int sweep = selector_mode >= SELECTOR_SWEEP;
            if (sweep && step.event == SELECTOR_BEGIN) {
                /* The trace packs the pre-reset World snapshot into unused
                 * BEGIN fields. Offer results rebuild the guest's mirror. */
                selector_mirror = (MnmSweepState){step.bias, step.best, step.ties,
                                                  step.weight, step.score, 0};
                step.score = step.bias = step.best = step.ties = step.weight = 0;
            }
            if (step.event == SELECTOR_OFFER && selector_mode >= SELECTOR_RANKING) {
                draw_word = step.draw;
                step.draw = 0;
                SelectorRankContext rank = {task_draw, 0, 0, 0};
                memset(&decision, 0, sizeof decision);
                if (selector_step(&step, &decision, &rank)) {
                    assert(draws == previous + reference.consume);
                    const float raw = task_read_score(&step.score);
                    const double value = (double)raw + task_read_score(&step.bias);
                    assert(rank.weighted == (step.weighted && !(step.reject_one && raw == 1) &&
                           value != 1 && task_read_score(&step.best) != 1));
                } else {
                    assert(!selector_stopped && draws == previous);
                    assert((step.score & 0x7f800000u) == 0x7f800000u ||
                           (step.best & 0x7f800000u) == 0x7f800000u);
                    decision = reference; // retained PE32 result for refused inputs
                }
            } else if (step.event == SELECTOR_OFFER)
                task_checked_step(&step, &decision);
            else
                decision = task_transition_step(&step);
            if (sweep && step.reset)
                selector_mirror.weight = 0;
            if (sweep && step.event == SELECTOR_OFFER) {
                selector_mirror.best = decision.best;
                selector_mirror.ties = decision.ties;
                selector_mirror.weight = decision.weight;
                if (decision.save) {
                    selector_mirror.winner = step.slot;
                    selector_mirror.saved = 1;
                }
            }
            const int sent = step.event != SELECTOR_EXHAUSTED || (sweep && reference.action != SELECTOR_VISIT);
            assert(selector_wire->request == before + sent + (draws - previous));
            assert(!selector_stopped && error == 19 && !memcmp(&decision, &reference, sizeof decision));
        }
        assert(feof(stdin));
        return 0;
    }
    MnmSelectorInput input = {.event = SELECTOR_BEGIN, .count = 54, .reset = 1, .root = 1, .budget = 1};
    MnmSelectorResult expected = {.action = SELECTOR_YIELD, .prepare = 1, .debit = 1};
    selector_exchange(&input, &expected);
    assert(error == 19 && !selector_stopped && selector_wire->reply == 1);
    thread = 2;
    selector_exchange(&input, &expected);
    assert(selector_wire->request == 1);
    thread = 1;
    input = (MnmSelectorInput){.event = SELECTOR_OFFER, .count = 54, .slot = 7, .best = 0x3f800000,
                               .score = 0x3f800000, .bias = 0xb2800000, .save = 1};
    expected = (MnmSelectorResult){.action = SELECTOR_RANK, .slot = 7, .score = input.score, .best = input.best};
    selector_exchange(&input, &expected); /* Rounded one is still below the incumbent. */
    input.bias = 0;
    input.ties = 2;
    input.draw = 3;
    expected.ties = 3;
    expected.save = expected.consume = 1;
    selector_exchange(&input, &expected);
    input.count = 257;
    selector_exchange(&input, &expected);
    assert(selector_wire->refused == 1 && !selector_stopped);
    assert(selector_wire->matched == (selector_mode == 1 ? 3u : 0u));
    assert(selector_wire->applied == (selector_mode != SELECTOR_SHADOW ? 3u : 0u));
    input.count = 54;
    fault = selector_mode == SELECTOR_SHADOW ? 1 : 2;
    fixed_deadline = fault == 1 ? selector_deadline : 0;
    selector_exchange(&input, &expected);
    assert(expected.action == SELECTOR_RANK && expected.save && selector_stopped);
    assert(selector_wire->failed == (selector_mode == 1));
    assert(selector_wire->mismatched == (selector_mode != SELECTOR_SHADOW));
    selector_exchange(&input, &expected);
    assert(selector_wire->request == 5 && error == 19);
    return 0;
}
