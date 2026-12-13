#pragma once

/* Shared file-backed transport for the summon intent and readiness workers. */
enum { SUMMON_WORKER_REFUSED, SUMMON_WORKER_TIMEOUT, SUMMON_WORKER_REPLIED };

static void* summon_worker_open(const char* name, u32 magic, u32 version, u32 size,
                                HANDLE* notification, u32* deadline) {
    char path[2048];
    const u32 length = GetEnvironmentVariableA(name, path, sizeof(path));
    const char suffix[] = ".wake";
    u32 frequency[2];
    if (!length || length > sizeof(path) - sizeof(suffix) ||
        !QueryPerformanceFrequency(frequency) || frequency[1] || frequency[0] < 1000)
        return 0;
    HANDLE file = CreateFileA(path, 0xc0000000u, 3, 0, 3, 0x80, 0);
    if (file == (HANDLE)-1)
        return 0;
    HANDLE mapping = CreateFileMappingA(file, 0, 4, 0, 0, 0);
    CloseHandle(file);
    u32* wire = mapping ? MapViewOfFile(mapping, 2, 0, 0, size) : 0;
    if (mapping)
        CloseHandle(mapping);
    if (!wire)
        return 0;
    if (wire[0] != magic || wire[1] != version || wire[2] != size ||
        __atomic_load_n(wire + 3, __ATOMIC_ACQUIRE) != 1 || wire[4] || wire[5]) {
        UnmapViewOfFile(wire);
        return 0;
    }
    copy(path + length, suffix, sizeof(suffix));
    HANDLE wake = CreateFileA(path, 0x40000000u, 3, 0, 3, 0x80, 0);
    if (wake == (HANDLE)-1) {
        UnmapViewOfFile(wire);
        return 0;
    }
    *notification = wake;
    *deadline = frequency[0] / 125;
    return wire;
}

static int summon_worker_exchange(HANDLE wake, u32 deadline, u32* request, u32* reply,
                                  u32 next, u32 begin) {
    u32 written, now[2];
    __atomic_store_n(request, next, __ATOMIC_RELEASE);
    if (SetFilePointer(wake, 0, 0, 0) != 0 ||
        !WriteFile(wake, &next, sizeof(next), &written, 0) || written != sizeof(next))
        return SUMMON_WORKER_REFUSED;
    for (;;) {
        if (!QueryPerformanceCounter(now) || now[0] - begin >= deadline)
            return SUMMON_WORKER_TIMEOUT;
        if (__atomic_load_n(reply, __ATOMIC_ACQUIRE) == next)
            return SUMMON_WORKER_REPLIED;
#if defined(__aarch64__)
        __asm__ volatile("yield");
#else
        __asm__ volatile("pause");
#endif
    }
}
