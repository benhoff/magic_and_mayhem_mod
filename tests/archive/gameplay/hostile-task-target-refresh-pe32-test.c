#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"

typedef unsigned u32;
typedef unsigned char u8;
typedef void* HANDLE;
#define THIS __attribute__((thiscall))
static int selection_only, world_ready;
static u32 last_error;
static u32 GetLastError(void) { return last_error; }
static void SetLastError(u32 error) { last_error = error; }
static int world(void) { last_error = 17; return world_ready; }
static int same(u32 p, const u8* bytes, u32 size) {
    return !memcmp((const void*)p, bytes, size);
}

static u32 get(const void* value) {
    const u8* p = value;
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void put(void* value, u32 n) {
    u8* p = value;
    p[0] = n;
    p[1] = n >> 8;
    p[2] = n >> 16;
    p[3] = n >> 24;
}

extern u32 GetEnvironmentVariableA(const char*, char*, u32);
extern HANDLE CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
extern int WriteFile(HANDLE, const void*, u32, u32*, void*);
extern int CloseHandle(HANDLE);

/* The runtime headers consume the existing bridge's source and memory ABI. */
enum { GROUP_X = 0xd, GROUP_Y = 0x11, GROUP_Z = 0x15, GROUP_ACTOR = 0x35,
       MEMORY_MARKED = 0x14, MEMORY_OWNERS = 8 };
typedef u32 (THIS *GroupStart)(u8*);
typedef u8* (THIS *GroupNext)(u8*, u32);
#include "../runtime/rts-controls/task_target_refresh.h"

enum { EPISODES = 256, FRAMES = 12, NODES = 5, LEAVES = 6, GROUPS = 4,
       SOURCES = GROUPS + LEAVES, ACTORS = 10, SOURCE_BYTES = 0x8d, NODE_BYTES = 28 };
enum { ALIAS = 0x23000000 };
static const u32 keys[NODES] = {(u32)-70, (u32)-6, 0, 2, 47};
static u8 sources[SOURCES][SOURCE_BYTES], observed[FRAMES][sizeof(sources)], result[FRAMES];
static u32 children[GROUPS][LEAVES];
static u8 rows[MEMORY_OWNERS][48], heads[MEMORY_OWNERS][NODE_BYTES], nil[NODE_BYTES];
static u8 nodes[MEMORY_OWNERS][NODES][NODE_BYTES], actors[ACTORS][REFRESH_ACTOR_SIZE];

static void connect(u8* parent, u32 field, u8* node) {
    put(parent + field, (u32)node);
    put(node + 4, (u32)parent);
}

static void setup_sources(u32 episode) {
    memset(sources, 0, sizeof(sources));
    for (u32 i = 0; i < SOURCES; ++i) {
        u8* source = sources[i];
        put(source + GROUP_X, 987 - 17 * episode);
        put(source + GROUP_Y, 13 * episode - 764);
        put(source + GROUP_Z, episode & 8 ? 0x80000004u : 0x7ffffffau);
        put(source + 0x3d, (episode + i) % 8);
        for (u32 cursor = 0; cursor < 8; ++cursor)
            source[0x41 + cursor] = (cursor + episode + i) % 5 == 1;
        if (i >= GROUPS) {
            put(source + GROUP_ACTOR, ALIAS + 16 * i);
            put(source + REFRESH_KEY, i == 9 && episode % 3 ? 1u - episode :
                keys[(i + episode) % NODES]);
            put(source + REFRESH_ACTIVITY, (i + episode) % 7 - 1);
        }
    }
    const u32 layout[][LEAVES] = {{4, 1, 8, 3, 9}, {5, 2, 6}, {7}, {0}};
    const u32 counts[] = {5, 3, 1, 0};
    for (u32 i = 0; i < GROUPS; ++i) {
        for (u32 j = 0; j < counts[i]; ++j)
            children[i][j] = (u32)sources[layout[i][j]];
        put(sources[i] + 0x29, (u32)children[i]);
        put(sources[i] + 0x2d, (u32)(children[i] + counts[i]));
        put(sources[i] + 0x31, (u32)(children[i] + LEAVES));
    }
    if (episode % 7 == 0)
        put(sources[0] + 0x2d, (u32)children[0]); /* Empty group. */
    if (episode % 7 == 1) {
        put(sources[0] + 0x29, 0);
        put(sources[0] + 0x2d, 0);
        put(sources[0] + 0x31, 0);
        put(sources[0] + GROUP_ACTOR, ALIAS);
        put(sources[0] + REFRESH_KEY, keys[episode % NODES]);
    }
}

static void setup_rows(u32 episode) {
    memset(heads, 0, sizeof(heads));
    memset(nodes, 0, sizeof(nodes));
    put((void*)0x5faf4c, (u32)nil);
    put((void*)0x6def58, (u32)actors);
    put((void*)0x6def5c, ACTORS);
    for (u32 owner = 0; owner < MEMORY_OWNERS; ++owner) {
        u8* head = heads[owner];
        u8 (*tree)[NODE_BYTES] = nodes[owner];
        put(rows[owner] + REFRESH_ROW_HEAD, (u32)head);
        put(head + 4, (u32)nil);
        if ((episode + owner) % 11 != 0) {
            connect(head, 4, tree[2]);
            connect(tree[2], 0, tree[1]);
            connect(tree[2], 8, tree[4]);
            connect(tree[1], 0, tree[0]);
            connect(tree[4], 0, tree[3]);
        }
        for (u32 j = 0; j < NODES; ++j) {
            put(tree[j] + REFRESH_NODE_KEY, keys[j]);
            if (!get(tree[j]))
                put(tree[j], (u32)nil);
            if (!get(tree[j] + 8))
                put(tree[j] + 8, (u32)nil);
        }
        u8* relations = (u8*)0x643a80 + owner * REFRESH_OWNER_SIZE + REFRESH_RELATION;
        for (u32 i = 0; i < MEMORY_OWNERS; ++i)
            relations[i] = i == owner || (episode + i + owner) % 7 == 0;
    }
}

static u32 setup_frame(u32 episode, u32 frame) {
    const u32 tick = (episode & 16 ? 0xfffffffau : 100u) + frame;
    const u32 width = 13 + episode % 62, height = 9 + episode % 45;
    put((void*)0x6c5494, width);
    put((void*)0x6c5498, height);
    put((void*)0x5d854c, frame % 6 - 1);
    world_ready = (episode + frame) % 17 != 0;
    last_error = 96 + frame;
    for (u32 i = 0; i < ACTORS; ++i) {
        put(actors[i] + 8, (i & 1 ? width : 0) + (i + frame) % 3 - 1);
        put(actors[i] + 12, (i & 2 ? height : 0) + (i + frame * 2) % 5 - 2);
        put(actors[i] + 16, (i & 1 ? 0x7ffffffbu : 0x80000004u) + frame);
        put(actors[i] + REFRESH_ACTOR_HEALTH, (episode + frame + i) % 6 == 0 ? 0 : i + 1);
        put(actors[i] + REFRESH_ACTOR_OWNER, (episode + frame + i) % MEMORY_OWNERS);
    }
    for (u32 owner = 0; owner < MEMORY_OWNERS; ++owner) {
        for (u32 i = 0; i < NODES; ++i) {
            const int stale = (frame + i + owner) % 4 == 0;
            put(nodes[owner][i] + MEMORY_MARKED, stale ? tick - 1 : tick);
            put(nodes[owner][i] + REFRESH_NODE_SLOT, stale ? ~0u : (i + frame + owner) % ACTORS);
        }
    }
    return tick;
}

static void patch(int native) {
    u8* site = (u8*)TASK_TARGET_REFRESH_SITE;
    if (native) {
        assert(same(TASK_TARGET_REFRESH_SITE, task_target_refresh_bytes, sizeof(task_target_refresh_bytes)));
        site[0] = 0xe9;
        put(site + 1, (u32)task_target_refresh_entry - TASK_TARGET_REFRESH_SITE - 5);
    } else {
        memcpy(site, task_target_refresh_bytes, sizeof(task_target_refresh_bytes));
    }
}

int main(void) {
    const unsigned map_flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ|PROT_WRITE|PROT_EXEC,
                map_flags, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    assert(mmap((void*)ALIAS, 0x10000, 0, map_flags, -1, 0) == (void*)ALIAS);
    assert(same(TASK_TARGET_REFRESH_SITE, task_target_refresh_bytes, sizeof(task_target_refresh_bytes)));
    typedef u8 (THIS *Refresh)(u8*, const u8*, u32, u32);
    const Refresh refresh = (Refresh)TASK_TARGET_REFRESH_SITE;
    for (u32 episode = 0; episode < EPISODES; ++episode) {
        for (int native = 0; native <= 1; ++native) {
            patch(native);
            setup_sources(episode);
            setup_rows(episode);
            for (u32 frame = 0; frame < FRAMES; ++frame) {
                const u32 tick = setup_frame(episode, frame);
                const u32 owner = (episode + frame) % MEMORY_OWNERS;
                const u8 usable = refresh(sources[0], rows[owner], tick, owner);
                assert(get((const void*)0x5d854c) == frame % 6 - 1);
                assert(last_error == 96 + frame);
                if (native) {
                    assert(usable == result[frame]);
                    assert(!memcmp(sources, observed[frame], sizeof(sources)));
                } else {
                    result[frame] = usable;
                    memcpy(observed[frame], sources, sizeof(sources));
                }
            }
        }
    }
    patch(0);
    assert(target_refresh_counts[REFRESH_CALLS] + target_refresh_counts[REFRESH_FORWARDED] ==
           EPISODES * FRAMES);
    for (u32 i = 0; i < REFRESH_COUNTS; ++i)
        assert(target_refresh_counts[i]);
    printf("{\"episodes\":%u", EPISODES);
    printf(",\"calls\":%u", EPISODES * FRAMES);
    printf(",\"native\":%u", target_refresh_counts[REFRESH_CALLS]);
    printf(",\"forwarded\":%u", target_refresh_counts[REFRESH_FORWARDED]);
    printf(",\"usable\":%u", target_refresh_counts[REFRESH_USABLE]);
    printf(",\"centered\":%u", target_refresh_counts[REFRESH_CENTERED]);
    printf(",\"current\":%u", target_refresh_counts[REFRESH_CURRENT]);
    printf(",\"stale\":%u", target_refresh_counts[REFRESH_STALE]);
    printf(",\"missing\":%u", target_refresh_counts[REFRESH_MISSING]);
    printf(",\"dead\":%u", target_refresh_counts[REFRESH_DEAD]);
    printf(",\"allied\":%u}\n", target_refresh_counts[REFRESH_ALLIED]);
    return 0;
}
