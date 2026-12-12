/* Optional Greenhenge witness. No engine pointers leave this file. */
static char startup_path[1024];
static HANDLE startup_output;
static unsigned startup_next;

static void capture_startup_inner(unsigned phase) {
    enum { node_stride = 660, node_bytes = 12 + 18 * 28, terrain_stride = 356, species_count = 28 };
    if (!startup_path[0] || phase != startup_next)
        return;
    const u32 width = word((void *)0x6c5494), height = word((void *)0x6c5498);
    const u32 layers = word((void *)0x5e1780), plane = word((void *)0x6c54a0);
    const u32 capacity = word((void *)0x6eaf0c), active = word((void *)0x6eaf10);
    const u8 *regions = (const u8 *)word((void *)0x6eaf08);
    const u8 *grid = (const u8 *)word((void *)0x6c54dc);
    const u8 *catalog = (const u8 *)word((void *)0x65660c);
    if (width != 80 || height != 80 || layers != 23 || plane != width * height ||
        !grid || !catalog || !regions || !capacity || capacity > 4096 || active > capacity)
        return;
    for (u32 i = 0; i < height; ++i)
        if (word((void *)(0x6cb942 + i * 4)) != i * width)
            return;
    for (u32 i = 0; i < layers; ++i)
        if (word((void *)(0x6cb8c2 + i * 4)) != i * plane)
            return;

    const u32 grid_size = plane * layers * 12;
    u32 definitions = 1;
    for (u32 i = 0; i < grid_size; i += 12) {
        u32 id = (u32)grid[i] | ((u32)grid[i+1] << 8);
        if (definitions <= id)
            definitions = id + 1;
    }
    if (definitions > 4096)
        return;

    if (!phase) {
        startup_output = CreateFileA(startup_path, 0x40000000, 1, 0, 1, 0x80, 0);
        if (startup_output == (HANDLE)-1) {
            startup_output = 0;
            return;
        }
    }
    if (!startup_output)
        return;
    const u32 header[] = {0x4b4d4e4d, 0x31305335, phase, word((void *)0x6c4830),
        width, height, layers, word((void *)0x6c5c80), word((void *)0x6e1f3c) != 0,
        word(regions) != 0, capacity, active, definitions, word((void *)0x6f1938)};
    int ok = write_bytes(startup_output, header, sizeof(header)) &&
             write_bytes(startup_output, grid, grid_size);
    for (u32 i = 0; i < definitions && ok; ++i) {
        const u8 *row = catalog + i * terrain_stride;
        const u32 fields[] = {word(row + 0x94), row[0xb0]};
        ok = write_bytes(startup_output, fields, sizeof(fields));
    }
    for (u32 i = 0; i < species_count && ok; ++i) {
        const u8 *type = (const u8 *)(0x6a5f80 + i * 0x5c9);
        const u32 shape[] = {word(type + 12), word(type + 8), word(type + 0x44)};
        ok = write_bytes(startup_output, shape, sizeof(shape));
    }
    for (u32 i = 0; i < active && ok; ++i) {
        const u8 *row = regions + i * node_stride;
        ok = write_bytes(startup_output, row + 4, node_bytes) &&
             write_bytes(startup_output, row + 524, sizeof(u32));
    }
    if (!ok || phase == 2) {
        CloseHandle(startup_output);
        startup_output = 0;
    }
    if (ok)
        ++startup_next;
}

static void capture_startup(unsigned phase) __asm__("capture_startup") __attribute__((used));
static void capture_startup(unsigned phase) {
    u32 error = GetLastError();
    capture_startup_inner(phase);
    SetLastError(error);
}

static const u32 graph_pre_resume __asm__("graph_pre_resume") __attribute__((used)) = 0x470bc2;
static const u32 graph_post_resume __asm__("graph_post_resume") __attribute__((used)) = 0x470c12;

static void __attribute__((naked)) graph_pre_hook(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl $0\n call capture_startup\n addl $4, %esp\n popal\n popfl\n"
        "cmpl %ebx, 0x6e1f3c\n jmp *graph_pre_resume");
}

static void __attribute__((naked)) graph_post_hook(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl $1\n call capture_startup\n addl $4, %esp\n popal\n popfl\n"
        "movl $0x6b1248, %ecx\n jmp *graph_post_resume");
}
