#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fenv.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../protocols/include/mnm/ai_energy_trace_v1.h"
#include "../protocols/include/mnm/ai_evaluator_v1.h"
#include "../reconstruction/creature-ai/quadratic_layer.h"
#include "ai_energy_poll.h"
#include "ai-energy-request-wake.h"

_Static_assert(MNM_AI_ENERGY_MAX == MNM_AI_LAYER_MAX, "wire and scorer dimension");

static uint64_t clock_ns(void) {
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time))
        return 0;
    return (uint64_t)time.tv_sec * 1000000000u + time.tv_nsec;
}

static unsigned duration_ns(uint64_t begin, uint64_t end) {
    return begin && end >= begin && end - begin < MNM_AI_TRACE_UNSEEN
        ? (unsigned)(end - begin) : MNM_AI_TRACE_UNSEEN;
}

static unsigned observe_model(MnmAiEnergyTraceV1 *trace, const MnmAiEnergyV1 *wire) {
    const unsigned count = wire->dimension;
    if (count == 0 || count > MNM_AI_ENERGY_MAX)
        return 0;
    const size_t bytes = count * count * sizeof(wire->matrix[0]);
    for (unsigned i = 0; i < trace->models; ++i) {
        const MnmAiEnergyTraceModelV1 *prior = &trace->snapshots[i];
        if (prior->dimension == count && !memcmp(prior->matrix, wire->matrix, bytes))
            return i + 1;
    }
    if (trace->models == MNM_AI_TRACE_MODELS)
        return 0;
    MnmAiEnergyTraceModelV1 *next = &trace->snapshots[trace->models];
    next->dimension = count;
    memcpy(next->matrix, wire->matrix, bytes);
    return ++trace->models;
}

static int score_layer(MnmAiEnergyV1 *wire) {
    return mnm_ai_energy_layer(wire->dimension, wire->values, wire->matrix,
                               &wire->score, &wire->inexact);
}

int main(int argc, char **argv) {
    if (argc != 3 && argc != 4) return 2;
    char *end = NULL;
    errno = 0;
    const long parent = strtol(argv[2], &end, 10);
    if (errno || end == argv[2] || *end || parent <= 1 || parent > INT_MAX ||
        prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != parent || fesetenv(FE_DFL_ENV))
        return 2;
    const int fd = open(argv[1], O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    struct stat stat;
    if (fd < 0) return 2;
    if (fstat(fd, &stat) || !S_ISREG(stat.st_mode) ||
        (stat.st_size != MNM_AI_ENERGY_BYTES && stat.st_size != MNM_AI_ENERGY_BYTES + MNM_AI_TRACE_BYTES &&
         stat.st_size != MNM_AI_ENERGY_BYTES + MNM_AI_EVAL_BYTES)) {
        close(fd);
        return 2;
    }
    MnmAiEnergyV1 *wire = mmap(NULL, stat.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (wire == MAP_FAILED) return 2;
    if (wire->magic != MNM_AI_ENERGY_MAGIC || wire->version != MNM_AI_ENERGY_VERSION ||
        wire->bytes != sizeof(*wire) || (wire->mode != MNM_AI_ENERGY_SHADOW &&
        wire->mode != MNM_AI_ENERGY_APPLY) || wire->ready || wire->request || wire->reply)
        return 2;
    MnmAiEnergyTraceV1 *trace = NULL;
    MnmAiEvaluatorV1 *evaluator = NULL;
    if (stat.st_size == MNM_AI_ENERGY_BYTES + MNM_AI_EVAL_BYTES) {
        evaluator = (void *)(wire + 1);
        if (evaluator->magic != MNM_AI_EVAL_MAGIC || evaluator->version != MNM_AI_EVAL_VERSION ||
            evaluator->bytes != MNM_AI_EVAL_BYTES ||
            (evaluator->mode != MNM_AI_EVAL_SHADOW && evaluator->mode != MNM_AI_EVAL_APPLY))
            return 2;
    } else if (stat.st_size > MNM_AI_ENERGY_BYTES) {
        trace = (void *)((unsigned char *)wire + MNM_AI_ENERGY_BYTES);
        if (trace->magic != MNM_AI_TRACE_MAGIC || trace->version != MNM_AI_TRACE_VERSION ||
            trace->bytes != MNM_AI_TRACE_BYTES || trace->capacity != MNM_AI_TRACE_ROWS ||
            trace->model_capacity != MNM_AI_TRACE_MODELS || trace->host_count || trace->models)
            return 2;
    }
    RequestWake wake = {.fd = -1, .state = NULL};
    if (argc == 4 && (!evaluator || !open_request_wake(&wake, argv[3])))
        return 2;
    int64_t poll_until = 0;
    unsigned last = 0;
    __atomic_store_n(&wire->ready, 1, __ATOMIC_RELEASE);
    for (;;) {
        const unsigned request = __atomic_load_n(&wire->request, __ATOMIC_ACQUIRE);
        if (request == last) {
            if (wake.fd >= 0) {
                int received = wait_request_wake(&wake, 20);
                const int pending = !received && __atomic_load_n(&wire->request, __ATOMIC_ACQUIRE) != last;
                /* Publication precedes the hint. Give an in-flight writer a
                 * chance before switching this session to polling. */
                if (pending)
                    received = wait_request_wake(&wake, 1);
                if (received < 0 || (pending && !received))
                    disable_request_wake(&wake, pending && !received);
            } else {
                mnm_ai_energy_wait(poll_until);
            }
            continue;
        }
        if (request != last + 1 || !request) return 2;
        if (evaluator && wire->dimension == 0) {
            mnm_ai_evaluate(evaluator);
            wire->accepted = evaluator->accepted;
        } else if (trace && request <= MNM_AI_TRACE_ROWS) {
            MnmAiEnergyTraceRowV1 *row = &trace->rows[request - 1];
            __atomic_store_n(&trace->picked_ordinal, request, __ATOMIC_RELEASE);
            const uint64_t begin = clock_ns();
            wire->accepted = score_layer(wire);
            const uint64_t scored = clock_ns();
            row->model = observe_model(trace, wire);
            row->compute_ns = duration_ns(begin, scored);
            row->model_check_ns = duration_ns(scored, clock_ns());
            trace->host_count = request;
        } else {
            wire->accepted = score_layer(wire);
        }
        __atomic_store_n(&wire->reply, request, __ATOMIC_RELEASE);
        last = request;
        if (wake.fd < 0)
            poll_until = mnm_ai_energy_poll_until();
    }
}
