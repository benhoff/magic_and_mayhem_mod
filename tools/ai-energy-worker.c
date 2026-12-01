#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fenv.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../protocols/include/mnm/ai_energy_v1.h"
#include "../reconstruction/creature-ai/quadratic_layer.h"
#include "ai_energy_poll.h"

_Static_assert(MNM_AI_ENERGY_MAX == MNM_AI_LAYER_MAX, "wire and scorer dimension");

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    char *end = NULL;
    errno = 0;
    const long parent = strtol(argv[2], &end, 10);
    if (errno || end == argv[2] || *end || parent <= 1 || parent > INT_MAX ||
        prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != parent || fesetenv(FE_DFL_ENV))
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
    int64_t poll_until = 0;
    unsigned last = 0;
    __atomic_store_n(&wire->ready, 1, __ATOMIC_RELEASE);
    for (;;) {
        const unsigned request = __atomic_load_n(&wire->request, __ATOMIC_ACQUIRE);
        if (request == last) {
            mnm_ai_energy_wait(poll_until);
            continue;
        }
        if (request != last + 1 || !request) return 2;
        wire->accepted = mnm_ai_energy_layer(wire->dimension, wire->values, wire->matrix,
                                              &wire->score, &wire->inexact);
        __atomic_store_n(&wire->reply, request, __ATOMIC_RELEASE);
        last = request;
        poll_until = mnm_ai_energy_poll_until();
    }
}
