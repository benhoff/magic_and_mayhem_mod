/* The fixed kind 6 request for the first 67 model inputs at 0x40b420. */
#define HOSTILE_PREFIX_ENTRY 0x40b420
#define HOSTILE_FEATURE_IDS \
    28, 29, 30, 31, 8, 13, 27, 3, 32, 33, 26, 34, 35, 36, \
    37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, \
    51, 52, 53, 54, 55, 57, 58, 86, 87, 88, 89, 66, 71, 85, \
    61, 90, 91, 84, 92, 93, 94, 95, 96, 97, 98, 99, 100, 101, \
    102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112

enum {
    FEATURE_CHILDREN = 0x29, FEATURE_CHILDREN_END = 0x2d, FEATURE_CHILDREN_CAPACITY = 0x31,
    FEATURE_ACTOR = 0x35, FEATURE_PARENT = 0x39, FEATURE_ACTIVITY = 0x89,
    FEATURE_TYPE = 0xa8, FEATURE_PROFILE = 0xac, FEATURE_OWNER = 0x174,
    FEATURE_BLOCK = 0x7c, FEATURE_NODE_SIZE = 0x8d, FEATURE_ACTOR_SIZE = 0xe4b,
    FEATURE_NODE_LIMIT = 40, FEATURE_TARGET_LIMIT = 16,
};

typedef u32 (THIS *FeatureStart)(u8*);
typedef u8* (THIS *FeatureNext)(u8*, u32);
typedef void (THIS *FeatureErase)(u8*, void*, void*);
typedef void (THIS *FeatureInsert)(u8*, void*, const int*);
typedef int (THIS *FeatureActorQuery)(const u8*);
typedef int (THIS *FeatureDanger)(const u8*, int);
typedef int (__attribute__((fastcall)) *FeatureIncome)(u8*, const u8*);
typedef u8 (__attribute__((fastcall)) *FeatureSpellWait)(u8*, const u8*, u32, int*);

static const FeatureStart feature_start = (FeatureStart)0x407920;
static const FeatureNext feature_next_actor = (FeatureNext)0x4079f0;
static const FeatureNext feature_next_leaf = (FeatureNext)0x407a80;
static int hostile_features_enabled;
static u32 hostile_features_applied;
enum { FEATURE_MAP, FEATURE_SOURCE, FEATURE_TARGET, FEATURE_ADMITTED };
static u32 hostile_features_refused[FEATURE_ADMITTED];
static char hostile_features_result_path[2048];

struct FeatureMap {
    u32 width, height, depth;
    int minimum_activity;
};

static int hostile_feature_tree(const u8* node, const u8* parent, const struct FeatureMap* map,
                                u32* remaining_nodes, u32* actors) {
    if (!*remaining_nodes || !readable(node, FEATURE_NODE_SIZE) ||
        (parent && get(node + FEATURE_PARENT) != (u32)parent))
        return 0;
    --*remaining_nodes;
    const u32 begin = get(node + FEATURE_CHILDREN), end = get(node + FEATURE_CHILDREN_END);
    const u32 capacity = get(node + FEATURE_CHILDREN_CAPACITY);
    if (end < begin || capacity < end || (begin | end | capacity) & 3 ||
        end - begin > 4 * *remaining_nodes || (!begin && capacity))
        return 0;

    const u8* actor = (const u8*)get(node + FEATURE_ACTOR);
    if (actor) {
        if (begin != end)
            return 0;
        if ((int)get(node + FEATURE_ACTIVITY) < map->minimum_activity)
            return 1;
        if (!readable(actor, FEATURE_ACTOR_SIZE) || get(actor + FEATURE_TYPE) > 27 ||
            get(actor + FEATURE_OWNER) >= 8 || get(actor + 8) >= map->width ||
            get(actor + 12) >= map->height || get(actor + 16) >= map->depth)
            return 0;
        const u8* profile = (const u8*)get(actor + FEATURE_PROFILE);
        if (!readable(profile, 0x58d))
            return 0;
        ++*actors;
        return 1;
    }
    if (begin != end && !readable((const void*)begin, end - begin))
        return 0;
    for (u32 slot = begin; slot != end; slot += 4)
        if (!hostile_feature_tree((const u8*)get((const void*)slot), node, map,
                                  remaining_nodes, actors))
            return 0;
    return 1;
}

static u32 hostile_feature_guard(const u8* source, const u8* target, const struct FeatureMap* map) {
    if (source == target || !map->width || map->width > 1024 || !map->height ||
        map->height > 1024 || !map->depth || map->depth > 1024 ||
        map->minimum_activity < 0 || map->minimum_activity > 3)
        return FEATURE_MAP;
    u32 nodes = 1, actors = 0;
    if (!hostile_feature_tree(source, 0, map, &nodes, &actors) || actors != 1)
        return FEATURE_SOURCE;
    nodes = FEATURE_NODE_LIMIT;
    actors = 0;
    return hostile_feature_tree(target, 0, map, &nodes, &actors) &&
           actors && actors <= FEATURE_TARGET_LIMIT ? FEATURE_ADMITTED : FEATURE_TARGET;
}

static int hostile_feature_delta(int a, int b, int extent) {
    int distance = a - b;
    if (distance < 0)
        distance = -distance;
    return distance > extent / 2 ? extent - distance : distance;
}

static int hostile_feature_spread(u8* source, const struct FeatureMap* map) {
    int farthest = 0;
    const u32 outer = feature_start(source);
    for (u8* a = feature_next_actor(source, outer); a; a = feature_next_actor(source, outer)) {
        const u32 inner = feature_start(source);
        for (u8* b = feature_next_actor(source, inner); b; b = feature_next_actor(source, inner)) {
            const int x = hostile_feature_delta((int)get(a + 8), (int)get(b + 8), (int)map->width);
            const int y = hostile_feature_delta((int)get(a + 12), (int)get(b + 12), (int)map->height);
            const int z = (int)get(a + 16) - (int)get(b + 16);
            const int squared = x * x + y * y + z * z / 4;
            if (squared > farthest)
                farthest = squared;
        }
    }
    return farthest;
}

static int hostile_feature_resources(u8* source, const u8* leaf, const u8* actor, int lifetime) {
    const u32 owner = get(actor + FEATURE_OWNER);
    int available = 0;
    const u32 cursor = feature_start(source);
    for (u8* peer = feature_next_actor(source, cursor); peer; peer = feature_next_actor(source, cursor)) {
        const u32 peer_owner = get(peer + FEATURE_OWNER);
        const int mana = owner == peer_owner ? ((FeatureActorQuery)0x51e500)(actor) :
                                             (int)get(actor + 0xe2b + 4 * peer_owner);
        if (mana > available)
            available = mana;
    }
    const u32 income = (u32)((FeatureIncome)0x40e680)(source, leaf);
    return available / 256 + (int)(income * (u32)lifetime) / 1000;
}

static int hostile_feature_can_cast(const u8* profile) {
    const u32 kind = get(profile);
    return kind == 0 || kind - 24u < 3;
}

static int hostile_feature_wizard_health(u8* source) {
    u32 health = 0, capacity = 0;
    int caster = 0;
    const u32 cursor = feature_start(source);
    for (u8* actor = feature_next_actor(source, cursor); actor;
         actor = feature_next_actor(source, cursor)) {
        if (!hostile_feature_can_cast((const u8*)get(actor + FEATURE_PROFILE)) ||
            get(actor + FEATURE_BLOCK))
            continue;
        caster = 1;
        health += 100u * get(actor + 0xe4);
        capacity += (u32)((FeatureActorQuery)0x5075f0)(actor);
    }
    if (!caster)
        return 100;
    return (int)capacity > 0 ? (int)health / (int)capacity : (int)health;
}

static int hostile_feature_spells(u32 id, u8* source, const u8* leaf, int lifetime) {
    u32 sum = 0;
    const u32 weights = 0x6b14f1 + 4 * (id - 37);
    for (u32 spell = 0; spell < 104; ++spell) {
        const int weight = (int)get((const void*)(weights + spell * 0x2d1));
        int wait;
        if (weight > 0 && ((FeatureSpellWait)0x40a950)(source, leaf, spell, &wait) && wait <= lifetime)
            sum += (u32)weight;
    }
    return (int)sum;
}

static int hostile_feature_value(u32 id, int enemy, u8* source, const u8* leaf, int lifetime) {
    const u8* actor = (const u8*)get(leaf + FEATURE_ACTOR);
    const u8* profile = (const u8*)get(actor + FEATURE_PROFILE);
    const u8* config = (const u8*)(0x6a5f80 + get(actor + FEATURE_TYPE) * 0x5c9);
    switch (id) {
    case 3: {
        u32 speed = get(profile + 0x589);
        if ((int)get(actor + 0x778) > 0)
            speed *= 2;
        return (int)get(actor + 0x77c) > 0 ? (int)speed / 2 : (int)speed;
    }
    case 8: return (int)get(actor + 0x84);
    case 13: return (int)get(actor + 0x88);
    case 27: return (int)get(config + 0x5c5);
    case 28:
    case 29:
    case 30: {
        const u32 offset = id == 29 ? 0x912 : 0x90a;
        const int left = (int)get(actor + offset), right = (int)get(actor + offset + 4);
        const int value = id != 30 && left > right ? left : right;
        return !enemy && get(actor + FEATURE_BLOCK) ? value / 2 : value;
    }
    case 31: return (int)get(actor + 0x91a);
    case 32: return get(actor + 0x104) ? 100 : 0;
    case 33: return get(actor + 0xf8) ? 100 : 0;
    case 34: return (int)(get(config + 0x5a9) * get(config + 0x5ad));
    case 35: return hostile_feature_resources(source, leaf, actor, lifetime);
    case 36: return hostile_feature_can_cast(profile) && (enemy || !get(actor + FEATURE_BLOCK));
    case 55: return ((FeatureDanger)0x523240)(actor, 0);
    case 57: return get(actor + FEATURE_BLOCK) ? 100 : 0;
    default:
        return hostile_feature_can_cast(profile) ? hostile_feature_spells(id, source, leaf, lifetime) : 0;
    }
}

static int hostile_feature_reduce(u32 id, u8* source, u8* target, int lifetime,
                                  const struct FeatureMap* map) {
    const int enemy = id >= 59;
    u8* group = enemy ? target : source;
    if (enemy)
        id -= 58;
    if (id == 26)
        return hostile_feature_spread(group, map);
    if (id == 58)
        return hostile_feature_wizard_health(source);

    u32 sum = 0;
    int count = 0;
    const u32 cursor = feature_start(group);
    for (u8* leaf = feature_next_leaf(group, cursor); leaf; leaf = feature_next_leaf(group, cursor)) {
        const u32 value = (u32)hostile_feature_value(id, enemy, source, leaf, lifetime);
        if (id == 36)
            sum |= value;
        else
            sum += value;
        ++count;
    }
    const int average = id == 3 || id == 8 || id == 13 || id == 27 ||
                        id == 32 || id == 33 || id == 34 || id == 55 || id == 57;
    return average && count ? (int)sum / count : (int)sum;
}

static int hostile_features_try(u8* source, u8* target, int lifetime, u8* vector) {
    if (!hostile_features_enabled)
        return 0;
    const u32 error = GetLastError();
    const struct FeatureMap map = {
        get((void*)0x6c5494), get((void*)0x6c5498), get((void*)0x6c549c),
        (int)get((void*)0x5d854c)
    };
    const u32 admission = hostile_feature_guard(source, target, &map);
    SetLastError(error);
    if (admission != FEATURE_ADMITTED) {
        ++hostile_features_refused[admission];
        return 0;
    }

    static const u8 ids[] = {HOSTILE_FEATURE_IDS};
    _Static_assert(sizeof(ids) == HOSTILE_PREFIX_COUNT, "Hostile model prefix width");
    if (get(vector + 4) != get(vector + 8))
        ((FeatureErase)0x42fda0)(vector, (void*)get(vector + 4), (void*)get(vector + 8));
    for (u32 i = 0; i < sizeof(ids); ++i) {
        const int zero = 0;
        ((FeatureInsert)0x429fa0)(vector, (void*)get(vector + 8), &zero);
        const int value = hostile_feature_reduce(ids[i], source, target, lifetime, &map);
        put((u8*)get(vector + 4) + 4 * i, (u32)value);
    }
    ++hostile_features_applied;
    return 1;
}
