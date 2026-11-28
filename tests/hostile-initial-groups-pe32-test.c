#define _start grouping_fixture_start
#define main grouping_fixture_main
#include "hostile-grouping-pe32-test.c"
#undef main
#undef _start

static int readable(const void* pointer, u32 size) { return pointer && size; }
static void copy(void* destination, const void* source, u32 size) {
    memcpy(destination, source, size);
}
#include "../runtime/rts-controls/hostile_initial_groups.h"

static void initialise_case(u32 n) {
    initialise(n);
    const u32 count = n == 960 || n == 1023 ? MAX_OBSERVATIONS : n % 19;
    const u32 bank = (n >> 1) & 1;
    if (n & 0x40) {
        put((void*)0x6c5494, 37);
        put((void*)0x6c5498, 24);
        for (u32 i = 0; i < count; ++i) {
            put(state.observations[i] + 32, 0u - (n + i * 17));
            put(state.observations[i] + 36, (i & 1 ? 1u : ~0u) * (n + i * 19));
        }
    }
    if (n % 13 == 0 && count) {
        /* The original table access reaches this authored slot. The guarded
         * implementation forwards the entire miss before allocating anything. */
        u8* alliance = (u8*)(0x643a80 + get(state.task + PREPARATION_OWNER) * 340 + 0x18);
        alliance[9] = 0;
        put(state.observations[0] + INITIAL_HEALTH, 1);
        put(state.observations[0] + INITIAL_OWNER, 9);
    }
    if (n % 9 == 0) {
        u8* vector = state.cache + 16 * (bank + 1);
        const u32 storage = (u32)allocate(32);
        put(vector + 4, storage);
        put(vector + 8, storage);
        put(vector + 12, storage + 32);
    }
}

static void install_patch(u32 address, u32 size, const void* destination) {
    replace_service(address, destination);
    memset((void*)(address + 5), 0x90, size - 5);
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    attach_exception_segment();
    assert(same(HOSTILE_INITIAL_GROUPS_SITE, hostile_initial_groups_bytes,
                sizeof(hostile_initial_groups_bytes)));
    assert(same(HOSTILE_GROUPING_SITE, hostile_grouping_bytes, sizeof(hostile_grouping_bytes)));
    replace_service(0x597850, &allocate);
    replace_service(0x597870, &release);
    replace_service(0x542810, &regional);
    replace_service(0x4f4ba0, &line);

    u32 composed = 0, standalone = 0, current_only = 0, remembered = 0;
    for (u32 n = 0; n < 1024; ++n) {
        initialise_case(n);
        run(n);
        memcpy(&expected, &state, sizeof(state));
        for (u32 i = 0; i < state.allocated; ++i)
            memcpy(expected_arena[i], arena[i], state.sizes[i]);

        initialise_case(n);
        const u32 builds = initial_groups_builds, forwards = initial_groups_forwarded;
        install_patch(HOSTILE_INITIAL_GROUPS_SITE, sizeof(hostile_initial_groups_bytes),
                      &hostile_initial_groups_entry);
        if (n & 8)
            install_patch(HOSTILE_GROUPING_SITE, sizeof(hostile_grouping_bytes), &hostile_grouping_entry);
        run(n);
        assert(initial_groups_builds - builds + initial_groups_forwarded - forwards == 1);
        if (initial_groups_builds != builds) {
            if (n & 8)
                ++composed;
            else
                ++standalone;
            if (n & 2)
                ++remembered;
            else
                ++current_only;
        }
        if (memcmp(&state, &expected, sizeof(state))) {
            printf("packed mismatch in case %u\n", n);
            assert(0);
        }
        for (u32 i = 0; i < state.allocated; ++i) {
            if (memcmp(arena[i], expected_arena[i], state.sizes[i])) {
                printf("allocation mismatch in case %u\n", n);
                printf("allocation %u\n", i);
                assert(0);
            }
        }
        memcpy((void*)HOSTILE_INITIAL_GROUPS_SITE, hostile_initial_groups_bytes, sizeof(hostile_initial_groups_bytes));
        memcpy((void*)HOSTILE_GROUPING_SITE, hostile_grouping_bytes, sizeof(hostile_grouping_bytes));
    }
    assert(current_only && remembered && composed && standalone && hostile_grouping_merges);
    assert(initial_groups_forwarded && initial_groups_wrappers && initial_groups_filtered);
    printf("{\"cases\":1024,\"cache_hits\":1024,\"current_only\":%u,", current_only);
    printf("\"remembered\":%u,", remembered);
    printf("\"standalone\":%u,", standalone);
    printf("\"composed\":%u,", composed);
    printf("\"forwarded\":%u,", initial_groups_forwarded);
    printf("\"wrappers\":%u,", initial_groups_wrappers);
    printf("\"filtered\":%u,", initial_groups_filtered);
    printf("\"native_merges\":%u}\n", hostile_grouping_merges);
    return 0;
}

void _start(void) { finish((unsigned)main()); }
