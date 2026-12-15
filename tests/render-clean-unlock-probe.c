#include "../runtime/shadow/win32_min.h"

API void* WIN LoadLibraryA(const char*);
API void* WIN GetProcAddress(void*, const char*);
API int WIN QueryPerformanceCounter(unsigned long long*);
API int WIN QueryPerformanceFrequency(unsigned long long*);

typedef i32 (WIN *CreateFn)(void*, void**, void*);
typedef i32 (WIN *CoopFn)(void*, void*, u32);
typedef i32 (WIN *CreateSurfaceFn)(void*, const u32*, void**, void*);
typedef i32 (WIN *LockFn)(void*, void*, u32*, u32, HANDLE);
typedef i32 (WIN *UnlockFn)(void*, void*);
typedef u32 (WIN *ReleaseFn)(void*);
typedef i32 (WIN *HistoryFn)(const void*, u32, u32, u32, u32, u32);
typedef i32 (WIN *MaskFn)(void*, const u32*, u8*, u32, u32);
typedef i32 (WIN *GuardWorldV2Fn)(const void*, u32);
typedef i32 (WIN *DirectStoreFn)(void*, u32, u32);

typedef void (WIN *RenderInstallFn)(void*, u32);
typedef int (WIN *RenderResidentWorldFn)(u32, u32, u32, u32, u32, u32, u32, u32);
typedef u32 (WIN *RenderShutdownFn)(u32);

static void require(int ok, u32 code) {
    if (!ok) ExitProcess(code);
}

static void** vtbl(void* obj) { return *(void***)obj; }

static void write_result(const char* name, const void* data, u32 size) {
    u32 written = 0;
    HANDLE f = CreateFileA(name, 0x40000000, 1, 0, 2, 0x80, 0);
    require(f != (HANDLE)-1 && WriteFile(f, data, size, &written, 0) && written == size, 99);
    CloseHandle(f);
}

void start(void) {
    void* draw_mod = LoadLibraryA("MnmDraw.dll");
    require(draw_mod != 0, 10);
    CreateFn dd_create = (CreateFn)GetProcAddress(draw_mod, "NativeDrawCreate");
    HistoryFn cpu_history = (HistoryFn)GetProcAddress(draw_mod, "NativeDrawCpuHistoryV1");
    MaskFn lease_mask = (MaskFn)GetProcAddress(draw_mod, "NativeDrawCpuLeaseMaskV1");
    GuardWorldV2Fn guard_v2 = (GuardWorldV2Fn)GetProcAddress(draw_mod, "NativeDrawCpuGuardWorldV2");
    DirectStoreFn direct_store = (DirectStoreFn)GetProcAddress(draw_mod, "NativeDrawCpuStoreV1");
    require(dd_create && cpu_history && lease_mask && guard_v2 && direct_store, 11);

    void* render_mod = LoadLibraryA("MnmRender.dll");
    require(render_mod != 0, 12);
    RenderInstallFn render_install = (RenderInstallFn)GetProcAddress(render_mod, "RenderInstallForTest");
    RenderResidentWorldFn bind_world = (RenderResidentWorldFn)GetProcAddress(render_mod, "RenderResidentWorldV1");
    RenderShutdownFn render_shutdown = (RenderShutdownFn)GetProcAddress(render_mod, "RenderShutdown");
    require(render_install && bind_world && render_shutdown, 13);

    void* dd = 0;
    require(dd_create(0, &dd, 0) == 0 && dd != 0, 14);
    require(((CoopFn)vtbl(dd)[20])(dd, 0, 8) == 0, 52);

    u32 pdesc[27] = {0};
    pdesc[0] = 108; pdesc[1] = 1; pdesc[26] = 0x200;
    void* primary = 0;
    require(((CreateSurfaceFn)vtbl(dd)[6])(dd, pdesc, &primary, 0) == 0 && primary != 0, 53);
    render_install(primary, 12);
    u32 pd[27] = {0}; pd[0] = 108;
    require(((LockFn)vtbl(primary)[25])(primary, 0, pd, 1, 0) == 0, 54);
    require(((UnlockFn)vtbl(primary)[32])(primary, (void*)pd[9]) == 0, 55);

    u32 desc[27] = {0};
    desc[0] = 108; desc[1] = 7; desc[2] = 600; desc[3] = 800; desc[26] = 0x840;
    void* surf = 0;
    require(((CreateSurfaceFn)vtbl(dd)[6])(dd, desc, &surf, 0) == 0 && surf != 0, 15);
    render_install(surf, 12);

    /* Initial Lock -> write sentinel -> Unlock (creates SessionSurface). */
    u32 d[27] = {0};
    d[0] = 108;
    require(((LockFn)vtbl(surf)[25])(surf, 0, d, 1, 0) == 0, 16);
    u16* px = (u16*)d[9];
    u32 layout[4] = { (u32)px, d[3], d[2], d[4] };
    require(d[3] == 800 && d[2] == 600 && d[4] == 1600, 17);
    /* Pre-stale surface must report 0 (not clean-resident); invalid args must fail closed. */
    require(lease_mask(surf, layout, 0, 0, 3) == 0, 18);
    u8 dummy = 0;
    require(lease_mask(surf, layout, &dummy, 1, 3) < 0, 19);
    require(lease_mask(surf, layout, 0, 0, 4) < 0, 20);
    px[0] = 0x1111;
    px[800 * 599 + 799] = 0x2222;
    require(((UnlockFn)vtbl(surf)[32])(surf, (void*)d[9]) == 0, 21);

    unsigned long long freq = 0, t0 = 0, t1 = 0, clean_ticks = 0, dirty_ticks = 0;
    QueryPerformanceFrequency(&freq);

    /* Clean resident unlock + guard_v2 busy exclusion + LastError preservation. */
    d[0] = 108;
    require(((LockFn)vtbl(surf)[25])(surf, 0, d, 1, 0) == 0, 22);
    px = (u16*)d[9];
    layout[0] = (u32)px;
    require(bind_world((u32)px, 800, 600, 800, 1, 0, 17, 34) == 1, 23);
    require(lease_mask(surf, layout, 0, 0, 3) == 1, 24);
    require(guard_v2((void*)px, 1) == 1, 25);
    require(lease_mask(surf, layout, 0, 0, 3) == (i32)0x887601aeu, 26);
    require(guard_v2((void*)px, 0) == 0, 27);
    require(cpu_history((void*)px, 1, 2, 0, 17, 34) == 0, 28);
    require(lease_mask(surf, layout, 0, 0, 3) == 1, 29);

    SetLastError(0x77);
    require(((UnlockFn)vtbl(surf)[32])(surf, (void*)d[9]) == 0, 30);
    require(GetLastError() == 0x77, 31);
    require(cpu_history((void*)px, 2, 0, 0, 0, 0) == (i32)0x887601aeu, 32);

    /* 10 consecutive clean resident unlocks. */
    for (u32 gen = 3; gen <= 12; ++gen) {
        d[0] = 108;
        require(((LockFn)vtbl(surf)[25])(surf, 0, d, 1, 0) == 0, 33);
        px = (u16*)d[9];
        layout[0] = (u32)px;
        require(bind_world((u32)px, 800, 600, 800, gen, 0, 17, 34) == 1, 34);
        require(lease_mask(surf, layout, 0, 0, 3) == 1, 35);
        QueryPerformanceCounter(&t0);
        require(((UnlockFn)vtbl(surf)[32])(surf, (void*)d[9]) == 0, 36);
        QueryPerformanceCounter(&t1);
        clean_ticks += (t1 - t0);
        require(cpu_history((void*)px, 2, 0, 0, 0, 0) == (i32)0x887601aeu, 37);
    }

    /* Dirty resident unlock (VEH store + DirectStore must fall back to MASKED_UPDATE). */
    d[0] = 108;
    require(((LockFn)vtbl(surf)[25])(surf, 0, d, 1, 0) == 0, 38);
    px = (u16*)d[9];
    layout[0] = (u32)px;
    require(bind_world((u32)px, 800, 600, 800, 13, 0, 17, 34) == 1, 39);
    require(lease_mask(surf, layout, 0, 0, 3) == 1, 40);
    ((volatile u16*)px)[10] = 0xf800;
    require(direct_store((void*)(px + 11), 0x07e0, 2) == 0, 41);
    require(lease_mask(surf, layout, 0, 0, 3) == 0, 42);
    require(lease_mask(surf, layout, 0, 0, 2) == 1, 43);
    QueryPerformanceCounter(&t0);
    require(((UnlockFn)vtbl(surf)[32])(surf, (void*)d[9]) == 0, 44);
    QueryPerformanceCounter(&t1);
    dirty_ticks = t1 - t0;

    /* Clean resident unlock immediately after dirty unlock (verifies dirty-bit clearing). */
    d[0] = 108;
    require(((LockFn)vtbl(surf)[25])(surf, 0, d, 1, 0) == 0, 45);
    px = (u16*)d[9];
    layout[0] = (u32)px;
    require(bind_world((u32)px, 800, 600, 800, 14, 0, 17, 34) == 1, 46);
    require(lease_mask(surf, layout, 0, 0, 3) == 1, 47);
    require(((UnlockFn)vtbl(surf)[32])(surf, (void*)d[9]) == 0, 48);

    require(((ReleaseFn)vtbl(surf)[2])(surf) == 0, 49);
    require(((ReleaseFn)vtbl(primary)[2])(primary) == 0, 56);
    require(((ReleaseFn)vtbl(dd)[2])(dd) == 0, 50);
    require(render_shutdown(3000) == 1, 51);

    u32 out[8] = {
        0x554e4c4bu, 1,
        (u32)clean_ticks, (u32)(clean_ticks >> 32),
        (u32)dirty_ticks, (u32)(dirty_ticks >> 32),
        (u32)freq, (u32)(freq >> 32)
    };
    write_result("probe-result.bin", out, sizeof(out));
    ExitProcess(0);
}
