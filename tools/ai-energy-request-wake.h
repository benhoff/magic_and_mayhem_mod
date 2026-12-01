#include <poll.h>
#include <stdio.h>
#include <sys/inotify.h>

#include "../protocols/include/mnm/ai_request_wake_v1.h"

typedef struct {
    int fd;
    MnmAiRequestWakeV1 *state;
} RequestWake;

/* Watching the already-open inode keeps the mapping and the wake source
 * bound to the same file. The launcher owns admission of this sidecar. */
static int open_request_wake(RequestWake *wake, const char *path) {
    struct stat info;
    int file = open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    if (file < 0)
        return 0;
    if (fstat(file, &info) || !S_ISREG(info.st_mode) || info.st_size != MNM_AI_WAKE_BYTES) {
        close(file);
        return 0;
    }
    MnmAiRequestWakeV1 *state = mmap(NULL, sizeof(*state), PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    char inode_path[48];
    const int path_size = snprintf(inode_path, sizeof(inode_path), "/proc/self/fd/%d", file);
    const int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    const int valid = state != MAP_FAILED && fd >= 0 && path_size > 0 && (size_t)path_size < sizeof(inode_path)
        && state->magic == MNM_AI_WAKE_MAGIC && state->version == MNM_AI_WAKE_VERSION
        && !state->hint && !state->notifications && !state->missed && !state->disabled
        && inotify_add_watch(fd, inode_path, IN_MODIFY | IN_DELETE_SELF | IN_MOVE_SELF) >= 0;
    close(file);
    if (!valid) {
        if (fd >= 0)
            close(fd);
        if (state != MAP_FAILED)
            munmap(state, sizeof(*state));
        return 0;
    }
    *wake = (RequestWake){fd, state};
    return 1;
}

/* Return zero on a watchdog tick, one to recheck the wire, and minus one
 * on notification failure. The watchdog recovers a lost hint on a 20 ms cadence. */
static int wait_request_wake(RequestWake *wake, int timeout) {
    struct pollfd event = {wake->fd, POLLIN, 0};
    const int ready = poll(&event, 1, timeout);
    if (ready <= 0)
        return ready < 0 && errno == EINTR ? 1 : ready;
    if (event.revents != POLLIN)
        return -1;

    unsigned char batch[512];
    const ssize_t bytes = read(wake->fd, batch, sizeof(batch));
    if (bytes < 0)
        return errno == EINTR || errno == EAGAIN ? 1 : -1;
    if (!bytes)
        return -1;
    for (size_t offset = 0; offset < (size_t)bytes;) {
        struct inotify_event hint;
        if ((size_t)bytes - offset < sizeof(hint))
            return -1;
        memcpy(&hint, batch + offset, sizeof(hint));
        if (hint.len > (size_t)bytes - offset - sizeof(hint))
            return -1;
        if (hint.mask & (IN_Q_OVERFLOW | IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF))
            return -1;
        if (hint.mask & IN_MODIFY)
            ++wake->state->notifications;
        offset += sizeof(hint) + hint.len;
    }
    return 1;
}

static void disable_request_wake(RequestWake *wake, int missed) {
    if (missed)
        ++wake->state->missed;
    wake->state->disabled = 1;
    close(wake->fd);
    munmap(wake->state, sizeof(*wake->state));
    wake->fd = -1;
}
