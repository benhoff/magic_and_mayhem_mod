/* Headless i386-linux freestanding parity probe: maps unmodified original
 * Chaos.exe at 0x400000 under FEXInterpreter/muvm and compares
 * 0x40ad00/0x40af00/0x57c730 and 0x40b130/0x40b280/0x42ed60 bit-for-bit
 * against native ARM64 mnm-pathfinding-worker over pathfinding_v1.
 * Zero rendering, zero Wine, zero GUI. */
#include "../protocols/include/mnm/pathfinding_v1.h"
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t i32;

#define THIS __attribute__((thiscall))
#define FAST __attribute__((fastcall))

/* Raw Linux i386 syscalls (freestanding -nostdlib) */
static i32 sys1(u32 nr, u32 a) {
    i32 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(nr), "b"(a) : "memory");
    return r;
}
static i32 sys3(u32 nr, u32 a, u32 b, u32 c) {
    i32 r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(nr), "b"(a), "c"(b), "d"(c) : "memory");
    return r;
}
static i32 sys6(u32 nr, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f) {
    u32 regs[2] = {nr, f};
    i32 r;
    __asm__ volatile(
        "pushl %%ebp\n movl 4(%%eax), %%ebp\n movl 0(%%eax), %%eax\n int $0x80\n popl %%ebp\n"
        : "=a"(r)
        : "a"(regs), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e)
        : "memory");
    return r;
}

static void linux_exit(u32 code) {
    sys1(1u, code);
    for (;;) {}
}
static i32 linux_open(const char* p, u32 flags, u32 mode) { return sys3(5u, (u32)p, flags, mode); }
static i32 linux_close(i32 fd) { return sys1(6u, (u32)fd); }
static i32 linux_read(i32 fd, void* buf, u32 n) { return sys3(3u, (u32)fd, (u32)buf, n); }
static i32 linux_write(i32 fd, const void* buf, u32 n) { return sys3(4u, (u32)fd, (u32)buf, n); }
static void dbg(const char* s) {
    u32 n = 0;
    while (s[n]) ++n;
    linux_write(2, s, n);
}
static i32 linux_lseek(i32 fd, i32 off, u32 whence) { return sys3(19u, (u32)fd, (u32)off, whence); }
static void* linux_mmap2(void* addr, u32 len, u32 prot, u32 flags, i32 fd, u32 pgoff) {
    return (void*)(u32)sys6(192u, (u32)addr, len, prot, flags, (u32)fd, pgoff);
}

static void zmem(void* p, u32 n) {
    u8* b = (u8*)p;
    for (u32 i = 0; i < n; ++i) b[i] = 0;
}
static void cmem(void* d, const void* s, u32 n) {
    u8* a = (u8*)d;
    const u8* b = (const u8*)s;
    for (u32 i = 0; i < n; ++i) a[i] = b[i];
}
static u32 r32(const void* p) {
    u32 v;
    cmem(&v, p, 4);
    return v;
}
static void w32(void* p, u32 v) { cmem(p, &v, 4); }
static void w16(void* p, u16 v) { cmem(p, &v, 2); }
static void w32a(u32 addr, u32 v) { w32((void*)addr, v); }
static u32 r32a(u32 addr) { return r32((const void*)addr); }

/* Private Win32 FS:[0] SEH descriptor via SYS_set_thread_area (243). */
struct LinuxUserDesc {
    u32 entry_number;
    u32 base_addr;
    u32 limit;
    u32 flags;
};
static u32 g_fs_data[8];
static int setup_private_fs(void) {
    for (u32 i = 0; i < 8u; ++i) g_fs_data[i] = 0xa5a5a5a5u;
    g_fs_data[0] = 0xffffffffu;
    struct LinuxUserDesc desc;
    desc.entry_number = 0xffffffffu;
    desc.base_addr = (u32)g_fs_data;
    desc.limit = 31u;
    desc.flags = (1u << 0) | (1u << 6); /* seg_32bit | useable */
    if (sys1(243u, (u32)&desc) != 0) return 0;
    u16 sel = (u16)((desc.entry_number << 3) | 3u);
    __asm__ volatile("movw %0, %%fs" :: "rm"(sel) : "memory");
    return 1;
}

/* Simple 4 MiB bump heap for Chaos.exe 0x597850 (operator new) & 0x597870 (delete). */
static u8 g_heap[4u * 1024u * 1024u] __attribute__((aligned(16)));
static u32 g_heap_pos;
static void* __cdecl shim_new(u32 sz) {
    u32 n = (sz ? sz : 1u);
    n = (n + 15u) & ~15u;
    if (g_heap_pos + n > sizeof(g_heap)) linux_exit(99u);
    void* p = g_heap + g_heap_pos;
    g_heap_pos += n;
    return p;
}
static void __cdecl shim_del(void* p) { (void)p; }

static void patch_jmp(u32 site, u32 target) {
    u8 buf[5] = {0xe9, 0, 0, 0, 0};
    w32(buf + 1, target - site - 5u);
    cmem((void*)site, buf, 5u);
}

static int map_chaos_exe(const char* path) {
    i32 fd = linux_open(path, 0u /* O_RDONLY */, 0u);
    if (fd < 0) return 11;
    i32 fsz = linux_lseek(fd, 0, 2u /* SEEK_END */);
    linux_lseek(fd, 0, 0u /* SEEK_SET */);
    if (fsz <= 0 || fsz > 16 * 1024 * 1024) { linux_close(fd); return 12; }
    u8* raw = (u8*)linux_mmap2(0, (u32)fsz, 3u /* RW */, 0x22u /* PRIV|ANON */, -1, 0u);
    if ((u32)raw >= 0xfffff000u) { linux_close(fd); return 13; }
    i32 off = 0;
    while (off < fsz) {
        i32 n = linux_read(fd, raw + off, (u32)(fsz - off));
        if (n <= 0) { linux_close(fd); return 14; }
        off += n;
    }
    linux_close(fd);

    u32 pe = r32(raw + 0x3cu);
    u32 img_base = r32(raw + pe + 24u + 28u);
    u32 img_size = r32(raw + pe + 24u + 56u);
    if (img_base != 0x400000u) return 15;
    u8* base = (u8*)linux_mmap2((void*)0x400000u, img_size, 7u /* RWX */,
                                0x32u /* PRIV|ANON|FIXED */, -1, 0u);
    if (base != (u8*)0x400000u) return 16;

    u32 nsec = (u32)raw[pe + 6u] | ((u32)raw[pe + 7u] << 8);
    u32 opt_sz = (u32)raw[pe + 20u] | ((u32)raw[pe + 21u] << 8);
    for (u32 i = 0; i < nsec; ++i) {
        u32 so = pe + 24u + opt_sz + i * 40u;
        u32 va = r32(raw + so + 12u);
        u32 rsz = r32(raw + so + 16u);
        u32 ra = r32(raw + so + 20u);
        if (ra + rsz > (u32)fsz || va + rsz > img_size) return 17;
        cmem(base + va, raw + ra, rsz);
    }
    if (*(u8*)0x42ed60u != 0x81u || *(u8*)0x57c730u != 0x6au) return 18;
    patch_jmp(0x597850u, (u32)shim_new);
    patch_jmp(0x597870u, (u32)shim_del);
    return 0;
}

/* Channel client */
static MnmPfChannelV1* g_ch;
static i32 g_wake_fd = -1;
static u32 g_seq;
static u32 g_ext_tgen = 1u;
static u32 g_sgen = 1u;

static int open_channel(const char* chan_path, const char* wake_path) {
    i32 fd = linux_open(chan_path, 2u /* O_RDWR */, 0u);
    if (fd < 0) return 0;
    g_ch = (MnmPfChannelV1*)linux_mmap2(0, MNM_PF_CHANNEL_BYTES, 3u /* RW */,
                                        1u /* MAP_SHARED */, fd, 0u);
    linux_close(fd);
    if ((u32)g_ch >= 0xfffff000u) return 0;
    if (g_ch->header.magic != MNM_PF_MAGIC || g_ch->header.version != MNM_PF_VERSION) return 0;
    if (wake_path && wake_path[0]) {
        g_wake_fd = linux_open(wake_path, 1u /* O_WRONLY */, 0u);
    }
    return 1;
}

static int exchange(void) {
    MnmPfHeaderV1* h = &g_ch->header;
    u32 next = ++g_seq;
    __atomic_store_n(&h->request, next, __ATOMIC_RELEASE);
    if (g_wake_fd >= 0) {
        linux_lseek(g_wake_fd, (i32)MNM_PF_WAKE_HINT_OFFSET, 0u);
        linux_write(g_wake_fd, &next, 4u);
    }
    while (__atomic_load_n(&h->reply, __ATOMIC_ACQUIRE) != next) {
        __asm__ volatile("pause");
    }
    return 1;
}

/* Synthetic world arena */
#define MAP_X 16u
#define MAP_Y 16u
#define MAP_Z 8u
#define MAP_PLANE (MAP_X * MAP_Y)
#define MAP_CELLS (MAP_PLANE * MAP_Z)
#define NUM_TDEFS 16u
#define NUM_CREATURES 8u
#define NUM_EFFECTS 8u
#define NUM_SPELLS 104u
#define NUM_SPECIES 8u

static u8 g_cells[MAP_CELLS * 12u];
static u8 g_tdefs[NUM_TDEFS * 0x164u];
static u8 g_creatures[NUM_CREATURES * 0xe4bu];
static u8 g_profiles[NUM_SPECIES * 0x198u];
static u8 g_effects[NUM_EFFECTS * 0x22eu];
static u8 g_arc_buf[1024u];

static u8* cell_ptr(u32 x, u32 y, u32 z) {
    return g_cells + (z * MAP_PLANE + y * MAP_X + x) * 12u;
}
static u8* tdef_ptr(u32 id) { return g_tdefs + id * 0x164u; }
static u8* creature_ptr(u32 slot) { return g_creatures + slot * 0xe4bu; }
static u8* profile_ptr(u32 sp) { return g_profiles + sp * 0x198u; }
static u8* effect_ptr(u32 id) { return g_effects + id * 0x22eu; }
static u8* gen_ptr(u32 sp) { return (u8*)(0x6a5f80u + sp * 0x5c9u); }
static u8* spell_ptr(u32 id) { return (u8*)(0x6b126cu + id * 721u); }

static void init_rng(u32 seed) {
    u32* rng = (u32*)0x6a29d8u;
    rng[0] = 0u;
    rng[1] = 103u;
    u32 x = seed;
    for (u32 i = 0; i < 250u; ++i) {
        x = x * 1664525u + 1013904223u;
        rng[2u + i] = x;
    }
}

static void init_world(void) {
    zmem(g_cells, sizeof(g_cells));
    zmem(g_tdefs, sizeof(g_tdefs));
    zmem(g_creatures, sizeof(g_creatures));
    zmem(g_profiles, sizeof(g_profiles));
    zmem(g_effects, sizeof(g_effects));
    zmem(g_arc_buf, sizeof(g_arc_buf));

    w32a(0x6c5494u, MAP_X);
    w32a(0x6c5498u, MAP_Y);
    w32a(0x6c549cu, MAP_Z);
    w32a(0x6c54a0u, MAP_PLANE);
    w32a(0x6c54dcu, (u32)g_cells);
    w32a(0x6c5c80u, 0u);
    w32a(0x65660cu, (u32)g_tdefs);
    w32a(0x5e1780u, MAP_Z);
    w32a(0x5e1784u, MAP_Z * 16u);
    w32a(0x6e266cu, (u32)g_arc_buf);
    w32a(0x6e267cu, 0u);
    w32a(0x6e1f64u, 0u);
    w32a(0x6def58u, (u32)g_creatures);
    w32a(0x6def5cu, NUM_CREATURES);
    w32a(0x689498u, (u32)g_effects);
    w32a(0x68949cu, NUM_EFFECTS);

    for (u32 y = 0; y < MAP_Y; ++y) w32a(0x6cb942u + y * 4u, y * MAP_X);
    for (u32 z = 0; z < MAP_Z; ++z) w32a(0x6cb8c2u + z * 4u, z * MAP_PLANE);

    w32(tdef_ptr(0) + 0x94u, 0u);

    for (u32 i = 0; i < 32u; ++i) tdef_ptr(1)[i] = 0xffu;
    w32(tdef_ptr(1) + 0x94u, 16u);
    w32(tdef_ptr(1) + 0xb0u, 0x08u);
    w32(tdef_ptr(1) + 0xb8u, 16u);
    w32(tdef_ptr(1) + 0xbcu, 16u);
    w32(tdef_ptr(1) + 0xc0u, 8u);

    for (u32 i = 0; i < 32u; ++i) tdef_ptr(2)[i] = 0xffu;
    w32(tdef_ptr(2) + 0x94u, 16u);
    w32(tdef_ptr(2) + 0xb0u, 0x00u);
    w32(tdef_ptr(2) + 0xb8u, 16u);
    w32(tdef_ptr(2) + 0xbcu, 16u);
    w32(tdef_ptr(2) + 0xc0u, 8u);

    for (u32 i = 0; i < 32u; ++i) tdef_ptr(3)[i] = 0xffu;
    tdef_ptr(3)[1u * 8u + 3u] = 0xe7u;
    tdef_ptr(3)[1u * 8u + 4u] = 0xe7u;
    tdef_ptr(3)[2u * 8u + 3u] = 0xe7u;
    tdef_ptr(3)[2u * 8u + 4u] = 0xe7u;
    w32(tdef_ptr(3) + 0x94u, 16u);
    w32(tdef_ptr(3) + 0xb0u, 0x00u);

    for (u32 i = 0; i < 32u; ++i) tdef_ptr(4)[i] = 0xffu;
    w32(tdef_ptr(4) + 0x94u, 16u);
    w32(tdef_ptr(4) + 0xb0u, 0x0cu);
    w32(tdef_ptr(4) + 0xb8u, 16u);
    w32(tdef_ptr(4) + 0xbcu, 16u);
    w32(tdef_ptr(4) + 0xc0u, 8u);

    for (u32 i = 0; i < 16u; ++i) tdef_ptr(5)[i] = 0xffu;
    w32(tdef_ptr(5) + 0x94u, 8u);
    w32(tdef_ptr(5) + 0xb0u, 0x00u);

    /* Terrain 6: asymmetric voxel pattern (only lower-left corner bits) */
    zmem(tdef_ptr(6), 0x164u);
    tdef_ptr(6)[0u * 8u + 0u] = 0x0fu;
    tdef_ptr(6)[0u * 8u + 1u] = 0x03u;
    tdef_ptr(6)[1u * 8u + 6u] = 0xc0u;
    tdef_ptr(6)[2u * 8u + 7u] = 0x80u;
    w32(tdef_ptr(6) + 0x94u, 12u);
    w32(tdef_ptr(6) + 0xb0u, 0x00u);
    w32(tdef_ptr(6) + 0xb8u, 12u);
    w32(tdef_ptr(6) + 0xbcu, 20u);
    w32(tdef_ptr(6) + 0xc0u, 6u);

    for (u32 z = 0; z < MAP_Z; ++z) {
        for (u32 y = 0; y < MAP_Y; ++y) {
            for (u32 x = 0; x < MAP_X; ++x) {
                u8* c = cell_ptr(x, y, z);
                w16(c + 0u, (z == 0u) ? 1u : 0u);
                w16(c + 2u, 0xffffu);
                w16(c + 4u, 0xffffu);
                w16(c + 6u, 0xffffu);
                w16(c + 8u, 0u);
                c[10] = 0u;
                c[11] = 0u;
            }
        }
    }

    zmem((void*)0x643a80u, 8u * 0x154u);
    for (u32 o = 0; o < 2u; ++o) {
        u8* op = (u8*)(0x643a80u + o * 0x154u);
        w32(op + 0x00u, 1u);
        w32(op + 0x0cu, o);
        op[0x18u + o] = 1u;
    }

    for (u32 sp = 0; sp < NUM_SPECIES; ++sp) {
        u8* pr = profile_ptr(sp);
        w32(pr + 0x00u, sp);
        w32(pr + 0x08u, 1u);
        w32(pr + 0x0cu, 2u);
        w32(pr + 0x10u, 100u);
        w32(pr + 0x3cu, 100u);
        w32(pr + 0x44u, 0u);
        for (u32 k = 0; k < 32u; ++k) w32(pr + 0xd8u + k * 4u, 100u);

        u8* gn = gen_ptr(sp);
        zmem(gn, 0x5c9u);
        cmem(gn, pr, 0x198u);
        w32(gn + 0x198u, 16u);
        w32(gn + 0x19cu, 12u);
        static const i32 doff[8][3] = {
            { 0, -6, 4}, { 5, -5, 4}, { 6,  0, 4}, { 5,  5, 4},
            { 0,  6, 4}, {-5,  5, 4}, {-6,  0, 4}, {-5, -5, 4},
        };
        for (u32 d = 0; d < 8u; ++d) {
            w32(gn + 0x520u + d * 12u + 0u, (u32)doff[d][0]);
            w32(gn + 0x520u + d * 12u + 4u, (u32)doff[d][1]);
            w32(gn + 0x520u + d * 12u + 8u, (u32)doff[d][2]);
        }
        w32(gn + 0x589u, 0u);
        w32(gn + 0x5adu, 0u);
    }

    zmem((void*)0x6b126cu, NUM_SPELLS * 721u);
    w32a(0x6c007du, 100u);
    w32a(0x6becc6u, 128u);
    struct { u32 id; i32 range; i32 speed; i32 lof; u8 mask; } sps[] = {
        {41u, 256, 20, 0, 0x08u},
        {43u, 384, 24, 2, 0x0fu},
        {52u, 320, 22, 2, 0x01u},
        {60u,  64, 20, 0, 0x08u},
        {69u, 320, 22, 2, 0x20u},
        {71u, 384, 28, 1, 0x0cu},
        {91u, 384, 24, 2, 0x01u},
    };
    for (u32 i = 0; i < sizeof(sps) / sizeof(*sps); ++i) {
        u8* sp = spell_ptr(sps[i].id);
        w32(sp + 0x000u, (u32)sps[i].range);
        sp[0x150u] = sps[i].mask;
        w32(sp + 0x151u, (u32)sps[i].speed);
        w32(sp + 0x155u, (u32)sps[i].lof);
    }

    struct { u32 slot; i32 owner; u32 sp; i32 alive; i32 f04; u32 x; u32 y; u32 z; } crs[] = {
        {0u, 0, 0u, 100, 1, 3u, 3u, 1u},
        {1u, 1, 0u, 100, 1, 9u, 3u, 1u},
        {2u, 0, 1u, 100, 1, 6u, 3u, 1u},
        {3u, 1, 1u, 100, 1, 6u, 6u, 1u},
        {4u, 1, 1u,   0, 1, 6u, 2u, 1u},
    };
    for (u32 i = 0; i < sizeof(crs) / sizeof(*crs); ++i) {
        u8* c = creature_ptr(crs[i].slot);
        w32(c + 0x000u, crs[i].slot);
        w32(c + 0x004u, (u32)crs[i].f04);
        w32(c + 0x008u, crs[i].x);
        w32(c + 0x00cu, crs[i].y);
        w32(c + 0x010u, crs[i].z);
        w32(c + 0x014u, crs[i].x * 32u);
        w32(c + 0x018u, crs[i].y * 32u);
        w32(c + 0x01cu, crs[i].z * 16u);
        w32(c + 0x024u + 0u * 4u, 1u);
        w32(c + 0x024u + 1u * 4u, 1u);
        w32(c + 0x0a8u, crs[i].sp);
        w32(c + 0x0acu, (u32)gen_ptr(crs[i].sp));
        w32(c + 0x0e4u, (u32)crs[i].alive);
        w32(c + 0x174u, (u32)crs[i].owner);
        w32(c + 0xbb7u, 2u);
        for (u32 r = 0; r < 8u; ++r) w16(c + 0xb97u + r * 2u, 0xff00u);
    }

    for (u32 i = 0; i < NUM_EFFECTS; ++i) w16(effect_ptr(i) + 0x1a0u, 0xffffu);
    w32(effect_ptr(0) + 0x28u, 0x0au);
    w16(effect_ptr(0) + 0x1a0u, 0xffffu);
    /* Effect 1: non-mist linking to Effect 0 (mist); Effect 2: mist linking to 0xffff */
    w32(effect_ptr(1) + 0x28u, 0x03u);
    w16(effect_ptr(1) + 0x1a0u, 0u);
    w32(effect_ptr(2) + 0x28u, 0x0au);
    w16(effect_ptr(2) + 0x1a0u, 1u);

    /* Species 2: asymmetric cast_xy/cast_z and dir_offsets */
    {
        u8* gn2 = gen_ptr(2u);
        w32(gn2 + 0x198u, 11u);
        w32(gn2 + 0x19cu, 19u);
        static const i32 doff2[8][3] = {
            {-2, -8, 7}, { 7, -4, 3}, { 9,  1, 5}, { 4,  7, 6},
            {-1,  8, 2}, {-7,  6, 8}, {-9, -2, 4}, {-4, -7, 9},
        };
        for (u32 d = 0; d < 8u; ++d) {
            w32(gn2 + 0x520u + d * 12u + 0u, (u32)doff2[d][0]);
            w32(gn2 + 0x520u + d * 12u + 4u, (u32)doff2[d][1]);
            w32(gn2 + 0x520u + d * 12u + 8u, (u32)doff2[d][2]);
        }
    }

    init_rng(0x12345678u);
}

static void place_creature_on_map(u32 slot, u32 x, u32 y, u32 z) {
    u8* cr = creature_ptr(slot);
    w32(cr + 0x008u, x);
    w32(cr + 0x00cu, y);
    w32(cr + 0x010u, z);
    w32(cr + 0x014u, x * 32u);
    w32(cr + 0x018u, y * 32u);
    w32(cr + 0x01cu, z * 16u);
    for (u32 dz = 0; dz < 2u; ++dz) {
        u8* cell = cell_ptr(x, y, z + dz);
        w16(cell + 4u, (u16)slot);
        cell[10] |= 1u;
    }
}

static void clear_map_creatures_and_obstacles(void) {
    for (u32 z = 0; z < MAP_Z; ++z) {
        for (u32 y = 0; y < MAP_Y; ++y) {
            for (u32 x = 0; x < MAP_X; ++x) {
                u8* c = cell_ptr(x, y, z);
                w16(c + 0u, (z == 0u) ? 1u : 0u);
                w16(c + 2u, 0xffffu);
                w16(c + 4u, 0xffffu);
                c[10] = 0u;
                c[11] = 0u;
            }
        }
    }
}

static void send_stand_op(u32 op, u32 ctx_id, u32 init, i32 budget,
                          u32 stand_ctx_token, u8* caster, u32 spell_id,
                          i32 sx, i32 sy, i32 sz,
                          int is_actor, u8* target, i32 ax, i32 ay, i32 az,
                          u32 win_left, u32 win_top, u32 win_side,
                          int send_static) {
    MnmPfHeaderV1* h = &g_ch->header;
    MnmPfStandReqV1 req;
    zmem(&req, sizeof(req));
    req.flags = (is_actor ? MNM_PF_SF_IS_ACTOR_TARGET : 0u) |
                (send_static ? (MNM_PF_SF_EXT_TERRAIN_INC | MNM_PF_SF_STATIC_INCLUDED) : 0u);
    req.spell_id = spell_id;
    req.stand_ctx_token = stand_ctx_token;
    req.static_generation = g_sgen;
    req.ext_terrain_generation = g_ext_tgen;
    req.spell_count = NUM_SPELLS;
    req.species_count = NUM_SPECIES;
    req.creature_count = NUM_CREATURES;
    req.effect_count = NUM_EFFECTS;
    req.start_x = sx;
    req.start_y = sy;
    req.start_z = sz;
    req.aim_x = is_actor ? (i32)r32(target + 8u) : ax;
    req.aim_y = is_actor ? (i32)r32(target + 12u) : ay;
    req.aim_z = is_actor ? (i32)r32(target + 16u) : az;
    req.max_z_px = (i32)r32a(0x5e1784u);
    req.pad_6e267c = (i32)r32a(0x6e267cu);
    req.fog_atten_6becc6 = (i32)r32a(0x6becc6u);
    req.gravity_bits = r32a(0x5e15f0u);

    if (is_actor && target) {
        u8* tp = (u8*)r32(target + 0xacu);
        req.target_id = (i32)r32(target + 0u);
        req.target_flag_04 = (i32)r32(target + 4u);
        req.target_alive_e4 = (i32)r32(target + 0xe4u);
        req.target_owner_174 = (i32)r32(target + 0x174u);
        req.target_status_7c = (i32)r32(target + 0x7cu);
        req.target_species_00 = (i32)r32(tp + 0u);
        req.target_fine_x = (i32)r32(target + 0x14u);
        req.target_fine_y = (i32)r32(target + 0x18u);
        req.target_fine_z = (i32)r32(target + 0x1cu);
        req.target_prof_198 = (i32)r32(tp + 0x198u);
        req.target_prof_19c = (i32)r32(tp + 0x19cu);
        for (u32 o = 0; o < 8u; ++o) req.target_vis[o] = r32(target + 0x24u + o * 4u);
    }
    for (u32 a = 0; a < 8u; ++a) {
        const u8* op_a = (const u8*)(0x643a80u + a * 0x154u);
        for (u32 b = 0; b < 8u; ++b) req.diplomacy[a][b] = op_a[0x18u + b];
        if (r32(op_a)) {
            u32 slot = r32(op_a + 0x0cu);
            req.owner_commander_id[a] = (slot < NUM_CREATURES) ? (i32)r32(creature_ptr(slot)) : -1;
        } else {
            req.owner_commander_id[a] = -1;
        }
    }
    cmem(req.rng_words, (const void*)0x6a29d8u, sizeof(req.rng_words));

    u8* p = g_ch->payload;
    cmem(p, &req, sizeof(req));
    p += sizeof(req);

    u32 sp_id = r32(caster + 0xa8u);
    cmem(p, caster, MNM_PF_ACTOR_BYTES);
    cmem(p + MNM_PF_ACTOR_PADDED, (const void*)r32(caster + 0xacu), MNM_PF_SCALAR_BYTES);
    cmem(p + MNM_PF_ACTOR_PADDED + MNM_PF_SCALAR_BYTES, gen_ptr(sp_id), MNM_PF_GENERATOR_BYTES);
    p += MNM_PF_ACTOR_BLOCK;

    if (!win_side) {
        cmem(p, g_cells, sizeof(g_cells));
        p += sizeof(g_cells);
    } else {
        u32 first = (win_left + win_side <= MAP_X) ? win_side : (MAP_X - win_left);
        u32 second = win_side - first;
        for (u32 z = 0; z < MAP_Z; ++z) {
            u32 y = win_top;
            for (u32 ly = 0; ly < win_side; ++ly) {
                cmem(p, cell_ptr(win_left, y, z), first * 12u);
                p += first * 12u;
                if (second) {
                    cmem(p, cell_ptr(0, y, z), second * 12u);
                    p += second * 12u;
                }
                if (++y == MAP_Y) y = 0u;
            }
        }
    }

    for (u32 i = 0; i < NUM_CREATURES; ++i) {
        const u8* c = creature_ptr(i);
        const u8* pr = (const u8*)r32(c + 0xacu);
        MnmPfStandCreatureV1 sc;
        zmem(&sc, sizeof(sc));
        sc.id = (i32)r32(c + 0u);
        sc.alive = (i32)r32(c + 0xe4u);
        sc.owner = (i32)r32(c + 0x174u);
        sc.species = (i32)r32(c + 0xa8u);
        sc.fine_x = (i32)r32(c + 0x14u);
        sc.fine_y = (i32)r32(c + 0x18u);
        sc.fine_z = (i32)r32(c + 0x1cu);
        sc.width_08 = pr ? (i32)r32(pr + 0x08u) : 0;
        sc.height_0c = pr ? (i32)r32(pr + 0x0cu) : 0;
        sc.voxel_height_bb7 = (i32)r32(c + 0xbb7u);
        cmem(sc.voxel_mask, c + 0xb97u, 32u);
        cmem(p, &sc, sizeof(sc));
        p += sizeof(sc);
    }

    for (u32 i = 0; i < NUM_EFFECTS; ++i) {
        const u8* e = effect_ptr(i);
        MnmPfStandEffectV1 se;
        zmem(&se, sizeof(se));
        cmem(&se.next, e + 0x1a0u, 2u);
        se.is_cloud = (r32(e + 0x28u) == 0x0au) ? 1u : 0u;
        cmem(p, &se, sizeof(se));
        p += sizeof(se);
    }

    if (send_static) {
        for (u32 i = 0; i < NUM_TDEFS; ++i) {
            const u8* td = tdef_ptr(i);
            MnmPfStandTerrainV1 st;
            zmem(&st, sizeof(st));
            cmem(st.voxels, td, 32u);
            st.classification_94 = (i32)r32(td + 0x94u);
            st.flags_b0 = r32(td + 0xb0u);
            st.aim_ox = (i32)r32(td + 0xb8u);
            st.aim_oy = (i32)r32(td + 0xbcu);
            st.aim_oz = (i32)r32(td + 0xc0u);
            cmem(p, &st, sizeof(st));
            p += sizeof(st);
        }
        for (u32 i = 0; i < NUM_SPELLS; ++i) {
            const u8* sp = spell_ptr(i);
            MnmPfStandSpellV1 ss;
            ss.range = (i32)r32(sp + 0x000u);
            ss.speed = (i32)r32(sp + 0x151u);
            ss.lof_type = (i32)r32(sp + 0x155u);
            ss.target_mask = (u32)sp[0x150u];
            cmem(p, &ss, sizeof(ss));
            p += sizeof(ss);
        }
        for (u32 i = 0; i < NUM_SPECIES; ++i) {
            const u8* gn = gen_ptr(i);
            MnmPfStandSpeciesV1 sp;
            sp.off_198 = (i32)r32(gn + 0x198u);
            sp.off_19c = (i32)r32(gn + 0x19cu);
            cmem(sp.dir_off, gn + 0x520u, sizeof(sp.dir_off));
            cmem(p, &sp, sizeof(sp));
            p += sizeof(sp);
        }
    }

    h->op = op;
    h->context_id = ctx_id;
    h->init = init;
    h->budget = budget;
    h->unknown_arg = 0u;
    h->object_token = (u32)caster;
    h->cell_base = (u32)g_cells;
    h->payload_bytes = (u32)(p - g_ch->payload);
    h->dim_x = (i32)MAP_X;
    h->dim_y = (i32)MAP_Y;
    h->dim_z = (i32)MAP_Z;
    h->plane_stride = (i32)MAP_PLANE;
    h->boundary = 0;
    h->default_scalar = 100u;
    h->slope_bits = r32a(0x5e15f0u);
    h->win_left = win_left;
    h->win_top = win_top;
    h->win_side = win_side;
    h->terrain_count = NUM_TDEFS;
    exchange();
}

/* Original Chaos.exe entry points */
typedef i32 (FAST *Fn40ad00)(u8* caster, u32 spell, i32 x, i32 y, i32 z, u8* target);
typedef i32 (FAST *Fn40af00)(u8* caster, u32 spell, i32 x, i32 y, i32 z, i32 ax, i32 ay, i32 az);
typedef void (THIS *FnStandCtor)(u8* stand_ctx);
typedef u32 (THIS *Fn40b130)(u8* eval_obj, u8* caster, u32 spell, i32 sx, i32 sy, i32 sz,
                             u8* target, i32* limit_obj, i32* budget_ptr);
typedef u32 (THIS *Fn40b280)(u8* eval_obj, u8* caster, u32 spell, i32 sx, i32 sy, i32 sz,
                             i32 ax, i32 ay, i32 az, i32* limit_obj, i32* budget_ptr);

typedef struct {
    u32 magic;
    u32 los_tests;
    u32 los_mismatches;
    u32 stand_tests;
    u32 stand_mismatches;
    u32 first_fail_id;
    i32 first_orig;
    i32 first_nat;
} ProbeReport;

static ProbeReport g_rep;

static void record_los(u32 id, i32 orig_rc, i32 nat_rc) {
    ++g_rep.los_tests;
    if (orig_rc != nat_rc) {
        ++g_rep.los_mismatches;
        if (!g_rep.first_fail_id) {
            g_rep.first_fail_id = id;
            g_rep.first_orig = orig_rc;
            g_rep.first_nat = nat_rc;
        }
    }
}

static void test_los_actor(u32 id, u32 spell, i32 sx, i32 sy, i32 sz, u32 target_slot, int send_static) {
    u8* caster = creature_ptr(0);
    u8* target = creature_ptr(target_slot);
    i32 orig = ((Fn40ad00)0x40ad00u)(caster, spell, sx, sy, sz, target);
    send_stand_op(MNM_PF_OP_STAND_LOS, 0u, 1u, 1, 0u, caster, spell, sx, sy, sz,
                  1, target, 0, 0, 0, 0u, 0u, 0u, send_static);
    i32 nat = -999;
    if (g_ch->header.result == MNM_PF_COMPLETE) {
        MnmPfStandReplyV1 rep;
        cmem(&rep, g_ch->payload, sizeof(rep));
        nat = rep.los_code;
    }
    record_los(id, orig, nat);
}

static void test_los_pos(u32 id, u32 spell, i32 sx, i32 sy, i32 sz, i32 ax, i32 ay, i32 az, int send_static) {
    u8* caster = creature_ptr(0);
    i32 orig = ((Fn40af00)0x40af00u)(caster, spell, sx, sy, sz, ax, ay, az);
    send_stand_op(MNM_PF_OP_STAND_LOS, 0u, 1u, 1, 0u, caster, spell, sx, sy, sz,
                  0, 0, ax, ay, az, 0u, 0u, 0u, send_static);
    i32 nat = -999;
    if (g_ch->header.result == MNM_PF_COMPLETE) {
        MnmPfStandReplyV1 rep;
        cmem(&rep, g_ch->payload, sizeof(rep));
        nat = rep.los_code;
    }
    record_los(id, orig, nat);
}

static void compare_stand_search(u32 id, int is_actor, u32 spell,
                                 i32 sx, i32 sy, i32 sz,
                                 u32 target_slot, i32 ax, i32 ay, i32 az,
                                 i32 step_budget, u32 max_steps,
                                 u32 win_left, u32 win_top, u32 win_side) {
    static u8 eval_obj[0x200];
    zmem(eval_obj, sizeof(eval_obj));
    u8* stand_ctx = eval_obj + 0x8fu;
    ((FnStandCtor)0x41b2f0u)(stand_ctx);
    stand_ctx[0] = 1u;

    u8* caster = creature_ptr(0);
    u8* target = is_actor ? creature_ptr(target_slot) : 0;

    init_rng(0x9e3779b9u + id * 17u);

    for (u32 step = 0; step < max_steps; ++step) {
        ++g_rep.stand_tests;
        u32 init_in = stand_ctx[0];
        u32 rng_before[MNM_PF_RNG_WORDS];
        cmem(rng_before, (const void*)0x6a29d8u, sizeof(rng_before));

        send_stand_op(MNM_PF_OP_STAND_SEARCH, MNM_PF_CTX_STAND_BASE, init_in, step_budget,
                      (u32)stand_ctx, caster, spell, sx, sy, sz,
                      is_actor, target, ax, ay, az, win_left, win_top, win_side, 0);
        if (g_ch->header.result == MNM_PF_NEED_FULL_MAP) {
            send_stand_op(MNM_PF_OP_STAND_SEARCH, MNM_PF_CTX_STAND_BASE, init_in, step_budget,
                          (u32)stand_ctx, caster, spell, sx, sy, sz,
                          is_actor, target, ax, ay, az, 0u, 0u, 0u, 0);
        }

        u32 nat_res = g_ch->header.result;
        i32 nat_rem = g_ch->header.remaining_budget;
        u32 nat_init_out = g_ch->header.init_out;
        MnmPfStandReplyV1 nat_rep;
        zmem(&nat_rep, sizeof(nat_rep));
        static MnmPfStandPathEntryV1 nat_path[MNM_PF_STAND_PATH_MAX];
        if (nat_res == MNM_PF_COMPLETE || nat_res == MNM_PF_PENDING) {
            cmem(&nat_rep, g_ch->payload, sizeof(nat_rep));
            if (nat_rep.path_len > 0u && nat_rep.path_len <= MNM_PF_STAND_PATH_MAX) {
                cmem(nat_path, g_ch->payload + sizeof(nat_rep),
                     nat_rep.path_len * sizeof(MnmPfStandPathEntryV1));
            }
        }

        cmem((void*)0x6a29d8u, rng_before, sizeof(rng_before));
        i32 limit_obj[3] = {step_budget, 0, step_budget};
        i32 budget_var = step_budget;
        u32 orig_found = 0u;
        if (is_actor) {
            orig_found = ((Fn40b130)0x40b130u)(eval_obj, caster, spell, sx, sy, sz,
                                               target, limit_obj, &budget_var);
        } else {
            orig_found = ((Fn40b280)0x40b280u)(eval_obj, caster, spell, sx, sy, sz,
                                               ax, ay, az, limit_obj, &budget_var);
        }

        u32 orig_init_out = stand_ctx[0];
        i32 orig_best_cost = (i32)r32(stand_ctx + 0x0du);
        u32 orig_best_cell = r32(stand_ctx + 0x11u);
        u32 v_beg = r32(stand_ctx + 0x49u);
        u32 v_end = r32(stand_ctx + 0x4du);
        u32 orig_len = (v_beg && v_end >= v_beg) ? ((v_end - v_beg) / 32u) : 0u;

        int ok = (nat_res == MNM_PF_COMPLETE || nat_res == MNM_PF_PENDING) &&
                 (orig_found == nat_rep.found) &&
                 (budget_var == nat_rem) &&
                 (orig_init_out == nat_init_out) &&
                 (orig_best_cost == nat_rep.best_cost) &&
                 (orig_best_cell == nat_rep.best_cell_ptr) &&
                 (orig_len == nat_rep.path_len);

        if (ok && orig_len > 0u) {
            for (u32 e = 0; e < orig_len; ++e) {
                const u8* op = (const u8*)v_beg + e * 32u;
                const u8* np = (const u8*)&nat_path[e];
                u32 ocat = r32(op + 4u);
                for (u32 b = 0; b < 32u; ++b) {
                    /* 0x430d10 leaves MovementPayload+4..+11 uninitialized when category == 5. */
                    if (ocat == 5u && b >= 8u && b < 16u) continue;
                    if (op[b] != np[b]) { ok = 0; break; }
                }
                if (!ok) break;
            }
        }
        if (ok) {
            const u32* orig_rng = (const u32*)0x6a29d8u;
            for (u32 w = 0; w < MNM_PF_RNG_WORDS; ++w) {
                if (orig_rng[w] != nat_rep.rng_words[w]) { ok = 0; break; }
            }
        }

        if (!ok) {
            ++g_rep.stand_mismatches;
            if (!g_rep.first_fail_id) {
                g_rep.first_fail_id = 1000u + id * 10u + step;
                g_rep.first_orig = (i32)((orig_found << 24) | ((orig_init_out & 1u) << 23) |
                                         ((orig_len & 0xffu) << 12) | (u32)(budget_var & 0xfff));
                g_rep.first_nat = (i32)((nat_rep.found << 24) | ((nat_init_out & 1u) << 23) |
                                        ((nat_rep.path_len & 0xffu) << 12) | (u32)(nat_rem & 0xfff));
            }
            break;
        }
        if (orig_init_out == 1u) break;
    }
}

__attribute__((used, noinline)) void run_all(int argc, char** argv) {
    /* argv: [0]=self [1]=chaos_exe [2]=channel [3]=wake [4]=out_report */
    if (argc < 5) linux_exit(10u);
    if (!setup_private_fs()) linux_exit(19u);
    int mrc = map_chaos_exe(argv[1]);
    if (mrc) linux_exit((u32)mrc);
    if (!open_channel(argv[2], argv[3])) linux_exit(20u);

    zmem(&g_rep, sizeof(g_rep));
    g_rep.magic = 0x53544e44u;

    init_world();

    /* === Part 1: Direct 0x40ad00 / 0x40af00 / 0x57c730 LOS & cast admission matrix === */
    test_los_actor(1u, 41u, 3, 3, 1, 2u, 1);
    test_los_actor(2u, 41u, 3, 3, 1, 1u, 0);
    test_los_actor(3u, 41u, 3, 3, 1, 0u, 0);
    test_los_actor(4u, 60u, 3, 3, 1, 2u, 0);
    test_los_pos(5u, 41u, 3, 3, 1, 5, 3, 1, 0);

    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 3u, 3u, 1u);
    place_creature_on_map(1u, 9u, 3u, 1u);
    test_los_actor(10u, 71u, 3, 3, 1, 1u, 0);
    test_los_pos(11u, 71u, 3, 3, 1, 9, 3, 1, 0);
    place_creature_on_map(1u, 15u, 3u, 1u);
    test_los_actor(12u, 71u, 2, 3, 1, 1u, 0);
    place_creature_on_map(1u, 9u, 3u, 1u);
    w16(cell_ptr(6u, 3u, 1u), 2u);
    w16(cell_ptr(6u, 3u, 2u), 2u);
    test_los_actor(13u, 71u, 3, 3, 1, 1u, 0);
    w16(cell_ptr(6u, 3u, 1u), 3u);
    w16(cell_ptr(6u, 3u, 2u), 3u);
    test_los_actor(14u, 71u, 3, 3, 1, 1u, 0);
    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 2u, 3u, 1u);
    place_creature_on_map(1u, 11u, 3u, 1u);
    w16(cell_ptr(5u, 3u, 1u) + 2u, 0u);
    w16(cell_ptr(6u, 3u, 1u) + 2u, 0u);
    w16(cell_ptr(7u, 3u, 1u) + 2u, 0u);
    test_los_actor(15u, 71u, 2, 3, 1, 1u, 0);
    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 3u, 3u, 1u);
    place_creature_on_map(1u, 9u, 3u, 1u);
    place_creature_on_map(2u, 6u, 3u, 1u);
    test_los_actor(16u, 71u, 3, 3, 1, 1u, 0);
    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 3u, 3u, 1u);
    place_creature_on_map(1u, 9u, 3u, 1u);
    place_creature_on_map(3u, 6u, 3u, 1u);
    test_los_actor(17u, 71u, 3, 3, 1, 1u, 0);
    w32(creature_ptr(1u) + 0x24u, 0u);
    test_los_actor(18u, 71u, 3, 3, 1, 1u, 0);
    w32(creature_ptr(1u) + 0x24u, 1u);

    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 3u, 3u, 1u);
    place_creature_on_map(1u, 7u, 5u, 1u);
    test_los_actor(20u, 43u, 3, 3, 1, 1u, 0);
    test_los_pos(21u, 91u, 3, 3, 1, 7, 5, 0, 0);
    w16(cell_ptr(5u, 4u, 1u), 5u);
    test_los_actor(22u, 43u, 3, 3, 1, 1u, 0);
    for (u32 z = 1u; z < MAP_Z; ++z) {
        w16(cell_ptr(5u, 4u, z), 2u);
        w16(cell_ptr(5u, 3u, z), 2u);
        w16(cell_ptr(5u, 5u, z), 2u);
    }
    test_los_actor(23u, 43u, 3, 3, 1, 1u, 0);
    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 2u, 2u, 1u);
    place_creature_on_map(1u, 10u, 6u, 1u);
    test_los_actor(24u, 43u, 2, 2, 1, 1u, 0);
    for (u32 z = 1u; z < MAP_Z; ++z) {
        for (u32 y = 2u; y <= 6u; ++y) w16(cell_ptr(6u, y, z), 2u);
    }
    test_los_actor(25u, 43u, 2, 2, 1, 1u, 0);
    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 5u, 5u, 1u);
    test_los_pos(26u, 91u, 5, 5, 1, 5, 5, 0, 0);
    test_los_pos(27u, 91u, 5, 5, 1, 5, 5, 5, 0);
    w16(cell_ptr(5u, 5u, 3u), 2u);
    test_los_pos(28u, 91u, 5, 5, 1, 5, 5, 5, 0);
    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 3u, 3u, 1u);
    place_creature_on_map(4u, 6u, 3u, 1u);
    test_los_actor(29u, 52u, 3, 3, 1, 4u, 0);
    test_los_pos(30u, 52u, 3, 3, 1, 6, 3, 0, 0);
    test_los_pos(31u, 69u, 3, 3, 1, 6, 3, 0, 0);
    w16(cell_ptr(6u, 3u, 0u), 4u);
    test_los_pos(32u, 69u, 3, 3, 1, 6, 3, 0, 0);
    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 1u, 1u, 1u);
    place_creature_on_map(1u, 14u, 15u, 1u);
    test_los_actor(33u, 43u, 1, 1, 1, 1u, 0);

    /* === Part 2: Full 0x42ed60 stand-search parity via 0x40b130 & 0x40b280 === */
    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 3u, 3u, 1u);
    place_creature_on_map(1u, 8u, 3u, 1u);
    compare_stand_search(1u, 1, 71u, 3, 3, 1, 1u, 0, 0, 0, 50, 4u, 0u, 0u, 0u);

    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 3u, 4u, 1u);
    place_creature_on_map(1u, 8u, 4u, 1u);
    for (u32 z = 1u; z < 4u; ++z) {
        w16(cell_ptr(5u, 3u, z), 2u);
        w16(cell_ptr(5u, 4u, z), 2u);
        w16(cell_ptr(5u, 5u, z), 2u);
    }
    compare_stand_search(2u, 1, 71u, 3, 4, 1, 1u, 0, 0, 0, 50, 4u, 0u, 0u, 0u);
    compare_stand_search(3u, 1, 71u, 3, 4, 1, 1u, 0, 0, 0, 3, 30u, 0u, 0u, 0u);

    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 3u, 4u, 1u);
    for (u32 z = 1u; z < MAP_Z; ++z) {
        for (u32 y = 2u; y <= 6u; ++y) w16(cell_ptr(5u, y, z), 2u);
    }
    compare_stand_search(4u, 0, 91u, 3, 4, 1, 0u, 8, 4, 0, 50, 4u, 0u, 0u, 0u);
    compare_stand_search(5u, 0, 91u, 3, 4, 1, 0u, 8, 4, 0, 4, 25u, 2u, 3u, 5u);

    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 1u, 4u, 1u);
    place_creature_on_map(1u, 13u, 4u, 1u);
    for (u32 z = 1u; z < MAP_Z; ++z) {
        w16(cell_ptr(15u, 3u, z), 2u);
        w16(cell_ptr(15u, 4u, z), 2u);
        w16(cell_ptr(15u, 5u, z), 2u);
    }
    compare_stand_search(6u, 1, 43u, 1, 4, 1, 1u, 0, 0, 0, 50, 4u, 0u, 0u, 0u);

    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 4u, 4u, 1u);
    place_creature_on_map(1u, 12u, 12u, 1u);
    for (u32 z = 1u; z < MAP_Z; ++z) {
        for (u32 dx = 3u; dx <= 5u; ++dx) {
            w16(cell_ptr(dx, 3u, z), 2u);
            w16(cell_ptr(dx, 5u, z), 2u);
        }
        w16(cell_ptr(3u, 4u, z), 2u);
        w16(cell_ptr(5u, 4u, z), 2u);
    }
    compare_stand_search(7u, 1, 43u, 4, 4, 1, 1u, 0, 0, 0, 50, 4u, 0u, 0u, 0u);
    /* Zero-budget entry edge cases (start passes & start blocked) */
    clear_map_creatures_and_obstacles();
    place_creature_on_map(0u, 3u, 3u, 1u);
    place_creature_on_map(1u, 8u, 3u, 1u);
    compare_stand_search(8u, 1, 71u, 3, 3, 1, 1u, 0, 0, 0, 0, 1u, 0u, 0u, 0u);
    for (u32 z = 1u; z < 4u; ++z) w16(cell_ptr(5u, 3u, z), 2u);
    compare_stand_search(9u, 1, 71u, 3, 3, 1, 1u, 0, 0, 0, 0, 1u, 0u, 0u, 0u);

    /* === Part 1B: Edge-case matrix (all 8 octants + (0,0), asymmetric masks, flags, chains) === */
    {
        /* Use species 2 for caster (asymmetric cast offsets) */
        w32(creature_ptr(0u) + 0x0a8u, 2u);
        w32(creature_ptr(0u) + 0x0acu, (u32)gen_ptr(2u));
        static const i32 oct[9][2] = {
            {0, -4}, {3, -3}, {4, 0}, {3, 3}, {0, 4}, {-3, 3}, {-4, 0}, {-3, -3}, {0, 0}
        };
        for (u32 k = 0; k < 9u; ++k) {
            clear_map_creatures_and_obstacles();
            u32 tx = (8u + (u32)oct[k][0]) & 15u;
            u32 ty = (8u + (u32)oct[k][1]) & 15u;
            place_creature_on_map(0u, 8u, 8u, 1u);
            place_creature_on_map(1u, tx, ty, (k == 8u) ? 4u : 1u);
            test_los_actor(100u + k * 2u, 71u, 8, 8, 1, 1u, 0);
            test_los_actor(101u + k * 2u, 43u, 8, 8, 1, 1u, 0);
        }
        /* Restore species 0 */
        w32(creature_ptr(0u) + 0x0a8u, 0u);
        w32(creature_ptr(0u) + 0x0acu, (u32)gen_ptr(0u));

        /* Asymmetric creature voxel masks in Mode 1 */
        static const u16 asym_masks[6] = {0x0001u, 0x8000u, 0x00ffu, 0x0f0fu, 0x1234u, 0xf000u};
        for (u32 m = 0; m < 6u; ++m) {
            clear_map_creatures_and_obstacles();
            place_creature_on_map(0u, 2u, 4u, 1u);
            place_creature_on_map(1u, 10u, 4u, 1u);
            place_creature_on_map(2u, 6u, 4u, 1u);
            for (u32 r = 0; r < 8u; ++r) w16(creature_ptr(2u) + 0xb97u + r * 2u, asym_masks[m]);
            test_los_actor(130u + m, 71u, 2, 4, 1, 1u, 0);
        }
        for (u32 r = 0; r < 8u; ++r) w16(creature_ptr(2u) + 0xb97u + r * 2u, 0xff00u);

        /* Asymmetric terrain 6 + flags_0a 0x80 (transparent) & 0x10/0x20/0x30 in Modes 1 & 2 */
        static const u8 flag_cases[4] = {0x00u, 0x80u, 0x10u, 0x20u};
        for (u32 f = 0; f < 4u; ++f) {
            clear_map_creatures_and_obstacles();
            place_creature_on_map(0u, 3u, 4u, 1u);
            place_creature_on_map(1u, 9u, 4u, 1u);
            for (u32 z = 1u; z < 4u; ++z) {
                w16(cell_ptr(6u, 4u, z), 6u);
                cell_ptr(6u, 4u, z)[10] = flag_cases[f];
            }
            test_los_actor(140u + f * 3u, 71u, 3, 4, 1, 1u, 0);
            test_los_actor(141u + f * 3u, 43u, 3, 4, 1, 1u, 0);
            /* Vertical throw through flags_0a */
            w16(cell_ptr(3u, 4u, 3u), 2u);
            cell_ptr(3u, 4u, 3u)[10] = flag_cases[f];
            test_los_pos(142u + f * 3u, 91u, 3, 4, 1, 3, 4, 5, 0);
        }

        /* Multi-effect linked chain (effect 2 -> effect 1 -> effect 0) */
        clear_map_creatures_and_obstacles();
        place_creature_on_map(0u, 2u, 4u, 1u);
        place_creature_on_map(1u, 11u, 4u, 1u);
        w16(cell_ptr(5u, 4u, 1u) + 2u, 2u);
        w16(cell_ptr(6u, 4u, 1u) + 2u, 1u);
        test_los_actor(160u, 71u, 2, 4, 1, 1u, 0);

        /* Mode 2 creature blockers: fine_check=1 (dist<=6) and fine_check=0 (dist>6) */
        clear_map_creatures_and_obstacles();
        place_creature_on_map(0u, 3u, 4u, 1u);
        place_creature_on_map(1u, 7u, 4u, 1u);
        place_creature_on_map(2u, 5u, 4u, 1u);
        test_los_actor(161u, 43u, 3, 4, 1, 1u, 0);
        clear_map_creatures_and_obstacles();
        place_creature_on_map(0u, 2u, 4u, 1u);
        place_creature_on_map(1u, 11u, 4u, 1u);
        place_creature_on_map(2u, 6u, 4u, 1u);
        test_los_actor(162u, 43u, 2, 4, 1, 1u, 0);
    }

    /* === Part 1C: 300 randomized LOS & cast-admission fuzz tests === */
    {
        u32 fseed = 0x51a7c0deu;
        static const u32 fspells[7] = {41u, 43u, 52u, 60u, 69u, 71u, 91u};
        for (u32 t = 0; t < 300u; ++t) {
            clear_map_creatures_and_obstacles();
            /* Scatter random walls, half-walls, asymmetric voxels, ceilings, and mist */
            for (u32 k = 0; k < 28u; ++k) {
                fseed = fseed * 1664525u + 1013904223u;
                u32 x = (fseed >> 8) & 15u;
                u32 y = (fseed >> 12) & 15u;
                u32 z = 1u + ((fseed >> 16) % (MAP_Z - 1u));
                u32 tid = (fseed >> 20) % 7u;
                w16(cell_ptr(x, y, z), (u16)tid);
                if (((fseed >> 24) & 7u) == 0u) cell_ptr(x, y, z)[10] |= 0x80u;
                if (((fseed >> 27) & 7u) == 1u) w16(cell_ptr(x, y, z) + 2u, (u16)((fseed >> 4) % 3u));
            }
            fseed = fseed * 1664525u + 1013904223u;
            u32 sx = (fseed >> 8) & 15u, sy = (fseed >> 12) & 15u, sz = 1u + ((fseed >> 16) & 1u);
            fseed = fseed * 1664525u + 1013904223u;
            u32 tx = (fseed >> 8) & 15u, ty = (fseed >> 12) & 15u, tz = 1u + ((fseed >> 16) & 1u);
            fseed = fseed * 1664525u + 1013904223u;
            u32 bx = (fseed >> 8) & 15u, by = (fseed >> 12) & 15u;
            u32 sp = fspells[(fseed >> 20) % 7u];
            int is_act = (int)((fseed >> 24) & 1u);
            u32 tslot = 1u + ((fseed >> 25) & 3u); /* slots 1..4 (incl. ally, enemy, corpse) */

            place_creature_on_map(0u, sx, sy, sz);
            place_creature_on_map(tslot, tx, ty, tz);
            if (bx != sx || by != sy) place_creature_on_map((tslot == 2u) ? 3u : 2u, bx, by, 1u);

            if (is_act) {
                test_los_actor(200u + t, sp, (i32)sx, (i32)sy, (i32)sz, tslot, 0);
            } else {
                test_los_pos(200u + t, sp, (i32)sx, (i32)sy, (i32)sz, (i32)tx, (i32)ty, (i32)(tz - 1u), 0);
            }
        }
    }

    /* === Part 2B: 20 randomized multi-tick 0x42ed60 stand-search fuzz scenarios === */
    {
        u32 fseed = 0xdeadbeefu;
        static const u32 sspells[4] = {71u, 43u, 91u, 69u};
        for (u32 s = 0; s < 20u; ++s) {
            clear_map_creatures_and_obstacles();
            for (u32 k = 0; k < 24u; ++k) {
                fseed = fseed * 1664525u + 1013904223u;
                u32 x = (fseed >> 8) & 15u;
                u32 y = (fseed >> 12) & 15u;
                u32 h = 1u + ((fseed >> 16) % (MAP_Z - 1u));
                u32 tid = ((fseed >> 20) & 1u) ? 2u : 5u;
                for (u32 z = 1u; z <= h; ++z) w16(cell_ptr(x, y, z), (u16)tid);
            }
            fseed = fseed * 1664525u + 1013904223u;
            u32 sx = (fseed >> 8) & 15u, sy = (fseed >> 12) & 15u;
            u32 tx = (fseed >> 16) & 15u, ty = (fseed >> 20) & 15u;
            /* Clear start & target columns so start is walkable */
            for (u32 z = 1u; z < MAP_Z; ++z) {
                w16(cell_ptr(sx, sy, z), 0u);
                w16(cell_ptr(tx, ty, z), 0u);
            }
            place_creature_on_map(0u, sx, sy, 1u);
            place_creature_on_map(1u, tx, ty, 1u);

            u32 sp = sspells[s & 3u];
            int is_act = (sp == 71u || sp == 43u) ? 1 : 0;
            i32 bud = 2 + (i32)(s % 5u);
            u32 wside = (s & 1u) ? 5u : 0u;
            u32 wleft = (sx + MAP_X - 2u) & 15u;
            u32 wtop = (sy + MAP_Y - 2u) & 15u;
            compare_stand_search(10u + s, is_act, sp, (i32)sx, (i32)sy, 1,
                                 1u, (i32)tx, (i32)ty, 0, bud, 15u, wleft, wtop, wside);
        }
    }

    i32 ofd = linux_open(argv[4], 0x241u /* O_WRONLY|O_CREAT|O_TRUNC */, 0644u);
    if (ofd >= 0) {
        linux_write(ofd, &g_rep, sizeof(g_rep));
        linux_close(ofd);
    }
    linux_exit((g_rep.los_mismatches || g_rep.stand_mismatches) ? 2u : 0u);
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "movl (%esp), %eax\n"
        "leal 4(%esp), %edx\n"
        "andl $-16, %esp\n"
        "subl $8, %esp\n"
        "pushl %edx\n"
        "pushl %eax\n"
        "call run_all\n"
        "ud2\n");
}
