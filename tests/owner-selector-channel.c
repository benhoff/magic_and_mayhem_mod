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
static u32 GetLastError(void) { return error; }
static void SetLastError(u32 n) { error = n; }
static u32 GetCurrentThreadId(void) { return thread; }
static int QueryPerformanceCounter(u32* now) {
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    now[0] = (u32)(t.tv_sec * 1000000 + t.tv_nsec / 1000);
    now[1] = 0;
    return 1;
}
static u32 SetFilePointer(HANDLE h, u32 a, u32 b, u32 c) {
    assert(h && !a && !b && !c);
    error = 47;
    return 0;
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

static int WriteFile(HANDLE h, const void* p, u32 size, u32* written, void* async) {
    assert(h && !async && size == 4);
    if (fault) {
        *written = size;
        if (fault == 3) {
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
    return *written == size;
}

int main(int argc, char** argv) {
    assert(argc == 3 || argc == 4);
    const int fd = open(argv[1], O_RDWR);
    wake_fd = open(argv[2], O_WRONLY);
    assert(fd >= 0 && wake_fd >= 0);
    selector_wire = mmap(0, MNM_SELECTOR_V2_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(selector_wire != MAP_FAILED);
    selector_mode = selector_wire->mode;
    selector_wake = &wake_fd;
    selector_deadline = 500000;
    if (argc == 4 && selector_mode == SELECTOR_TRANSITIONS && strcmp(argv[3], "--stream")) {
        MnmSelectorInput in = {.event = SELECTOR_BEGIN, .count = 2, .root = 1, .reset = 1, .budget = 3};
        if (!strcmp(argv[3], "--timeout") || !strcmp(argv[3], "--invalid") || !strcmp(argv[3], "--refusal")) {
            fault = !strcmp(argv[3], "--timeout") ? 1 : !strcmp(argv[3], "--invalid") ? 3 : 4;
            selector_deadline = 100;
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
            if (step.event == SELECTOR_OFFER)
                task_checked_step(&step, &decision);
            else
                decision = task_transition_step(&step);
            assert(selector_wire->request == before + (step.event != SELECTOR_EXHAUSTED));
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
    selector_deadline = 100;
    selector_exchange(&input, &expected);
    assert(expected.action == SELECTOR_RANK && expected.save && selector_stopped);
    assert(selector_wire->failed == (selector_mode == 1));
    assert(selector_wire->mismatched == (selector_mode != SELECTOR_SHADOW));
    selector_exchange(&input, &expected);
    assert(selector_wire->request == 5 && error == 19);
    return 0;
}
