#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fenv.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#pragma STDC FENV_ACCESS ON
#include "../protocols/include/mnm/ai_energy_v1.h"
#include "../reconstruction/creature-ai/quadratic_energy.h"

static int calculate(MnmAiEnergyV1 *wire) {
    const unsigned count = wire->dimension;
    if (!count || count > MNM_AI_ENERGY_MAX || feclearexcept(FE_ALL_EXCEPT))
        return 0;
    float inputs[MNM_AI_ENERGY_MAX];
    for (unsigned i = 0; i < count; ++i) {
        const unsigned bits = wire->values[i];
        if (!mnm_energy_operand(bits)) return 0;
        inputs[i] = mnm_energy_value(bits);
    }
    float score = 0;
    for (unsigned row = 0; row < count; ++row) {
        const double factor = inputs[row];
        for (unsigned col = 0; col < count; ++col) {
            const unsigned weight = wire->matrix[row * count + col];
            if (!mnm_energy_operand(weight) ||
                !mnm_energy_term(&score, mnm_energy_value(weight), inputs[col], factor))
                return 0;
        }
    }
    if (fetestexcept(FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW | FE_UNDERFLOW)) return 0;
    wire->score = mnm_energy_bits(score);
    wire->inexact = !!fetestexcept(FE_INEXACT);
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    char *end = NULL;
    errno = 0;
    const long parent = strtol(argv[2], &end, 10);
    if (errno || end == argv[2] || *end || parent <= 1 || parent > INT_MAX ||
        prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != parent || fesetround(FE_TONEAREST))
        return 2;
    const int fd = open(argv[1], O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    struct stat stat;
    if (fd < 0) return 2;
    if (fstat(fd, &stat) || !S_ISREG(stat.st_mode) || stat.st_size != MNM_AI_ENERGY_BYTES) {
        close(fd);
        return 2;
    }
    MnmAiEnergyV1 *wire = mmap(NULL, sizeof(*wire), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (wire == MAP_FAILED) return 2;
    if (wire->magic != MNM_AI_ENERGY_MAGIC || wire->version != MNM_AI_ENERGY_VERSION ||
        wire->bytes != sizeof(*wire) || (wire->mode != MNM_AI_ENERGY_SHADOW &&
        wire->mode != MNM_AI_ENERGY_APPLY) || wire->ready || wire->request || wire->reply)
        return 2;
    const struct timespec pause = { .tv_nsec = 20000 };
    unsigned last = 0;
    __atomic_store_n(&wire->ready, 1, __ATOMIC_RELEASE);
    for (;;) {
        const unsigned request = __atomic_load_n(&wire->request, __ATOMIC_ACQUIRE);
        if (request == last) {
            nanosleep(&pause, NULL);
            continue;
        }
        if (request != last + 1 || !request) return 2;
        wire->accepted = calculate(wire);
        __atomic_store_n(&wire->reply, request, __ATOMIC_RELEASE);
        last = request;
    }
}
