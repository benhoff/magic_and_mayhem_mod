/* Effect and base-hazard classification for the pinned No-CD region rows. */
enum RegionalClassification {
    REGIONAL_HOSTILE_EFFECTS,
    REGIONAL_FRIENDLY_EFFECTS,
    REGIONAL_BASE_HAZARDS,
};
enum {
    REGIONAL_HOSTILE_FILTER = 0x41f6a0, REGIONAL_FRIENDLY_FILTER = 0x4202e0,
    REGIONAL_BASE_FILTER = 0x420e20, REGIONAL_SPELL_EFFECT_LIST = 0x6898e4,
    REGIONAL_EFFECT_OWNER = 0x212, REGIONAL_EFFECT_KIND = 0x4c,
    REGIONAL_FIRST_EFFECT = 0x41, REGIONAL_LAST_EFFECT = 0x5c,
    REGIONAL_PENDING_DANGER = 645, REGIONAL_PENDING_SUPPORT = 652, REGIONAL_PENDING_BASE = 659,
};

struct RegionalEffectPosition {
    u32 x, y, z;
};

static u32 regional_wrap_coordinate(u32 value, int extent) {
    return value < (u32)extent ? value : target_refresh_wrap(value, extent);
}

static u32 regional_axis_distance(u32 center, u32 position, u32 extent) {
    const u32 delta = center > position ? center - position : position - center;
    return delta > extent / 2 ? extent - delta : delta;
}

static int regional_in_effect_range(struct RegionalEffectPosition center, const u8* effect,
                                    u32 radius, int width, int height) {
    const u32 x = regional_wrap_coordinate(get(effect + 8), width);
    const u32 y = regional_wrap_coordinate(get(effect + 12), height);
    const u32 dx = regional_axis_distance(center.x, x, width) << 5;
    const u32 dy = regional_axis_distance(center.y, y, height) << 5;
    const u32 dz = (center.z - get(effect + 16)) << 4;
    /* The three squares wrap at 32 bits before the unsigned shift. The
     * original then compares against the signed, wrapped radius square. */
    const u32 distance = (dx * dx + dy * dy + dz * dz) >> 10;
    return (int)distance <= (int)(radius * radius);
}

static void regional_add_cell(u8* cell, u32 amount) {
    const u32 sum = *cell + amount;
    *cell = sum > 255 ? 255 : (u8)sum;
}

static void regional_classify_spells(u8* region, struct RegionalEffectPosition center,
                                     u32 owner, int width, int height, int friendly) {
    static const struct { u8 component, danger, support; } rules[REGIONAL_LAST_EFFECT - REGIONAL_FIRST_EFFECT + 1] = {
        [0x41 - REGIONAL_FIRST_EFFECT] = {2, 10, 0},
        [0x45 - REGIONAL_FIRST_EFFECT] = {3, 0, 30},
        [0x46 - REGIONAL_FIRST_EFFECT] = {4, 20, 20},
        [0x5b - REGIONAL_FIRST_EFFECT] = {5, 5, 25},
        [0x5c - REGIONAL_FIRST_EFFECT] = {6, 20, 0},
    };
    const u8* head = (const u8*)get((const void*)REGIONAL_SPELL_EFFECT_LIST);
    u8* row = region + (friendly ? REGIONAL_PENDING_SUPPORT : REGIONAL_PENDING_DANGER);
    const u32 alliance = REGIONAL_OWNER_TABLE + owner * REGIONAL_OWNER_BYTES + 24;
    for (const u8* node = (const u8*)get(head); node != head; node = (const u8*)get(node)) {
        const u8* effect = (const u8*)get(node + 8);
        const u32 kind = get(effect + REGIONAL_EFFECT_KIND);
        const u32 slot = kind - REGIONAL_FIRST_EFFECT;
        if (slot >= sizeof(rules) / sizeof(*rules))
            continue;
        const u32 amount = friendly ? rules[slot].support : rules[slot].danger;
        if (amount && regional_in_effect_range(center, effect,
                get((const void*)(0x6b13c9 + 721 * kind)), width, height) &&
            (kind == REGIONAL_FIRST_EFFECT || !!*(const u8*)(alliance + get(effect + REGIONAL_EFFECT_OWNER)) == friendly))
            regional_add_cell(row + rules[slot].component, amount);
    }
}

static void regional_classify_hazards(u8* cell, struct RegionalEffectPosition center,
                                      int width, int height) {
    static const struct { u32 list, radius, animation, amount; } sources[] = {
        {0x689908, 0x6be5af, 0, 0},
        {0x6898fc, 0, 0x6b73a3, 0x6b7387},
        {0x6898f0, 0, 0x6c0bb9, 0x6c0b9d},
    };
    for (u32 i = 0; i < sizeof(sources) / sizeof(*sources); ++i) {
        const u8* head = (const u8*)get((const void*)sources[i].list);
        const u8* node = (const u8*)get(head);
        if (node == head)
            continue;
        const u32 radius = sources[i].radius
            ? get((const void*)sources[i].radius)
            : get((const void*)(get((const void*)0x6db79a) +
                                 16 * get((const void*)sources[i].animation) + 12));
        const u32 amount = sources[i].amount ? get((const void*)sources[i].amount) / 10 : 10;
        for (; node != head; node = (const u8*)get(node)) {
            const u8* effect = (const u8*)get(node + 8);
            if (regional_in_effect_range(center, effect, radius, width, height))
                regional_add_cell(cell, amount);
        }
    }
}

static void regional_classify(u8* brain, u32 index, u32 owner, enum RegionalClassification classification) {
    const int width = (int)get((const void*)0x6c5494);
    const int height = (int)get((const void*)0x6c5498);
    const int capacity = (int)get((const void*)0x6eaf0c);
    u8* region = capacity > 0 && index < (u32)capacity && get((const void*)REGIONAL_MAP_TABLE)
        ? (u8*)hostile_probes_region(index) : 0;
    if (!region || width <= 0 || height <= 0) {
        if (classification == REGIONAL_BASE_HAZARDS)
            ((void (THIS *)(u8*, u32))REGIONAL_BASE_FILTER)(brain, index);
        else
            ((void (THIS *)(u8*, u32, u32))(classification == REGIONAL_FRIENDLY_EFFECTS
                ? REGIONAL_FRIENDLY_FILTER : REGIONAL_HOSTILE_FILTER))(brain, index, owner);
        return;
    }

    const struct RegionalEffectPosition center = {
        regional_wrap_coordinate(get(region + 4), width),
        regional_wrap_coordinate(get(region + 8), height),
        get(region + 12),
    };
    if (classification == REGIONAL_BASE_HAZARDS)
        regional_classify_hazards(region + REGIONAL_PENDING_BASE, center, width, height);
    else
        regional_classify_spells(region, center, owner, width, height,
                                 classification == REGIONAL_FRIENDLY_EFFECTS);
}
