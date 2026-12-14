/* Exercise the published checksum in a PE32 process with the same target
 * flags as the World producer. The portable recurrence is the oracle. */
#include "../runtime/shadow/win32_min.h"
#include "../protocols/include/mnm/world_continuous_checksum.h"

API int WIN QueryPerformanceCounter(unsigned long long *);
API int WIN QueryPerformanceFrequency(unsigned long long *);
API u32 WIN GetFileSize(HANDLE, u32 *);
API int WIN ReadFile(HANDLE, void *, u32, u32 *, void *);

enum { payload_size = 4842819, repeats = 64, groups = 8 };
static unsigned char payload[6 * 1024 * 1024 + 16];
static unsigned long long report[4 + 2 * groups];
static volatile unsigned checksum_sink;

/* Pinned pre-change i386 CRC32L loop. The producer and this fixture dispatch
 * only after the CPU reports SSE4.2. */
static unsigned serial_crc(const unsigned char *p, unsigned n) {
    unsigned crc = ~0u;
    while (n >= 4) {
        const unsigned word = p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 |
                              (unsigned)p[3] << 24;
        __asm__("crc32l %1, %0" : "+r"(crc) : "r"(word));
        p += 4;
        n -= 4;
    }
    while (n--)
        __asm__("crc32b %1, %0" : "+r"(crc) : "r"(*p++));
    return ~crc;
}

static void measure(unsigned index, unsigned parallel, unsigned expected) {
    unsigned long long start, stop;
    if (!QueryPerformanceCounter(&start))
        ExitProcess(10);
    for (unsigned i = 0; i < repeats; ++i) {
        /* Prevent loop invariant motion of the serial comparison. */
        __asm__ __volatile__("" : : "r"(payload) : "memory");
        const unsigned crc = parallel ? mnm_cont_crc32c(payload + 3, payload_size)
                                      : serial_crc(payload + 3, payload_size);
        if (crc != expected)
            ExitProcess(11);
        checksum_sink = crc;
    }
    if (!QueryPerformanceCounter(&stop))
        ExitProcess(12);
    report[index] = stop - start;
}

void start(void) {
    unsigned a = 1, b, c, d;
    __asm__("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (!(c & (1u << 20)))
        ExitProcess(77);
    if (!QueryPerformanceFrequency(report) ||
        mnm_cont_crc32c(0, 0) != 0 ||
        mnm_cont_crc32c((const unsigned char *)"123456789", 9) != 0xe3069283u)
        ExitProcess(1);

    HANDLE file = CreateFileA("source.bin", 0x80000000, 1, 0, 3, 0x80, 0);
    if (file == (HANDLE)-1)
        ExitProcess(2);
    u32 high = 0, read = 0;
    const u32 size = GetFileSize(file, &high);
    if (high || !size || size > sizeof(payload) ||
        !ReadFile(file, payload, size, &read, 0) || read != size)
        ExitProcess(3);
    CloseHandle(file);
    report[1] = size;
    report[2] = mnm_cont_crc32c_portable(payload, size);
    if (mnm_cont_crc32c(payload, size) != report[2] || serial_crc(payload, size) != report[2])
        ExitProcess(4);

    for (unsigned i = 0; i < sizeof(payload); ++i)
        payload[i] = (unsigned char)(i * 37u + (i >> 3) + (i >> 17));
    for (unsigned bit = 0; bit < 32; ++bit) {
        unsigned crc = 1u << bit;
        for (unsigned i = 0; i < MNM_CRC32C_LANE_BYTES * 8; ++i)
            crc = (crc >> 1) ^ (0x82f63b78u & (0u - (crc & 1u)));
        if (crc != mnm_cont_crc32c_advance_lane(1u << bit))
            ExitProcess(5);
    }
    for (unsigned offset = 0; offset < 16; ++offset)
        for (unsigned boundary = 0; boundary <= 2; ++boundary)
            for (unsigned tail = 0; tail < 16; ++tail) {
                const unsigned n = boundary ? boundary * 3 * MNM_CRC32C_LANE_BYTES + tail - 8 : tail;
                if (mnm_cont_crc32c(payload + offset, n) !=
                    mnm_cont_crc32c_portable(payload + offset, n))
                    ExitProcess(6);
            }

    const unsigned expected = mnm_cont_crc32c_portable(payload + 3, payload_size);
    report[3] = expected;
    for (unsigned i = 0; i < groups; ++i) {
        const unsigned first = i % 2;
        measure(4 + 2 * i + first, first, expected);
        measure(4 + 2 * i + (1 - first), 1 - first, expected);
    }
    file = CreateFileA("result.bin", 0x40000000, 0, 0, 2, 0x80, 0);
    if (file == (HANDLE)-1 || !WriteFile(file, report, sizeof(report), &read, 0) ||
        read != sizeof(report))
        ExitProcess(7);
    CloseHandle(file);
    ExitProcess(0);
}
