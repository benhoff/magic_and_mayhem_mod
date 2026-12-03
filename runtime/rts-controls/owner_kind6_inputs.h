/* Capture the already prepared original group and read only logical inputs. */
/* Group topology is supplied by the original. The visitor reads it directly
 * so that the original feature pass sees the same iterator state. */
static int kind6_collect_leaves(const u8* node, const u8** actors, u32* count, u32* left,
                             int minimum_activity) {
    if (!*left)
        return 0;
    --*left;
    const u8* actor = (const u8*)get(node + FEATURE_ACTOR);
    if (actor) {
        if ((int)get(node + FEATURE_ACTIVITY) >= minimum_activity) {
            if (*count == MNM_KIND6_ACTORS)
                return 0;
            actors[(*count)++] = actor;
        }
        return 1;
    }
    const u32 begin = get(node + FEATURE_CHILDREN), end = get(node + FEATURE_CHILDREN_END);
    for (u32 slot = begin; slot != end; slot += 4) {
        if (!kind6_collect_leaves((const u8*)get((void*)slot), actors, count, left, minimum_activity))
            return 0;
    }
    return 1;
}

static int kind6_capture_resources(MnmKind6Resources* row, u32 peer) {
    const u32 count = get((void*)0x6c5c84), slots = get((void*)READINESS_POOL_SIZE);
    const u8* pool = (const u8*)get((void*)READINESS_POOL);
    if (count > MNM_KIND6_POINTS || slots > 125 || !readable(pool, slots * READINESS_ACTOR_BYTES))
        return 0;
    row->rate = get((void*)READINESS_RATE);
    row->period = get((void*)READINESS_PERIOD);
    row->point_count = count;
    for (u32 i = 0; i < count; ++i) {
        row->points[i][0] = get((void*)(0x6c5640 + 32 * i + 4 * peer));
        row->points[i][1] = (int)get((void*)(0x6c5820 + 32 * i + 4 * peer)) < 0x7fffffff;
    }
    for (u32 i = 0; i < 8; ++i)
        row->producers[i] = 0;
    for (u32 i = 0; i < slots; ++i) {
        const u8* actor = pool + i * READINESS_ACTOR_BYTES;
        if (get(actor + READINESS_ACTIVE) && get(actor + READINESS_HEALTH) &&
            get(actor + READINESS_PRODUCING)) {
            const u32 owner = get(actor + FEATURE_OWNER);
            if (owner >= 8)
                return 0;
            ++row->producers[owner];
        }
    }
    for (u32 spell = 0; spell < MNM_KIND6_SPELLS; ++spell) {
        const u32 stride = spell * READINESS_SPELL_BYTES;
        row->spells[spell][0] = get((void*)(READINESS_COST_TABLE + stride));
        for (u32 i = 0; i < MNM_KIND6_WEIGHTS; ++i)
            row->spells[spell][i + 1] = get((void*)(0x6b14f1 + stride + i * 4));
    }
    return 1;
}

static int kind6_capture_actor(MnmKind6Actor* out, const u8* actor, u32 peer) {
    const u32 region = get(actor + 0xde7);
    const u32 count = get((void*)0x6eaf0c);
    const u8* regions = (const u8*)get((void*)0x6eaf08);
    if (region >= count || count > 4096 || !readable(regions + 660 * region, 660))
        return 0;
    const u8* definition = (const u8*)get(actor + FEATURE_PROFILE);
    const u8* config = (const u8*)(0x6a5f80 + get(actor + FEATURE_TYPE) * 0x5c9);
    out->kind = get(definition);
    out->owner = get(actor + FEATURE_OWNER);
    for (u32 i = 0; i < 3; ++i)
        out->xyz[i] = get(actor + 8 + 4 * i);
    out->speed = get(definition + 0x589);
    if ((int)get(actor + 0x778) > 0)
        out->speed *= 2;
    if ((int)get(actor + 0x77c) > 0)
        out->speed = (u32)((int)out->speed / 2);
    out->power = get(actor + 0x84);
    out->bravery = get(actor + 0x88);
    out->defense = get(config + 0x5c5);
    out->factor_a = get(config + 0x5a9);
    out->factor_b = get(config + 0x5ad);
    out->danger = (u32)((FeatureDanger)0x523240)(actor, 0);
    for (u32 i = 0; i < 5; ++i)
        out->values[i] = get(actor + 0x90a + 4 * i);
    out->obscured = get(actor + 0x104) != 0;
    out->grounded = get(actor + 0xf8) != 0;
    out->blocked = get(actor + FEATURE_BLOCK) != 0;
    out->health = get(actor + READINESS_HEALTH);
    out->max_health = hostile_feature_can_cast(definition) ? (u32)((FeatureActorQuery)0x5075f0)(actor) : 0;
    out->mana = get(actor + READINESS_MANA);
    out->max_mana = get(actor + READINESS_MAX_MANA);
    out->observed_mana = get(actor + WIZARD_OBSERVED_MANA + 4 * peer);
    for (u32 i = 0; i < READINESS_ITEM_COUNT; ++i) {
        const u8* item = actor + READINESS_INVENTORY + i * READINESS_ITEM_BYTES;
        out->items[i] = get(item + READINESS_ITEM_AVAILABLE) && get(item) == READINESS_MANA_ITEM
            ? get(item + READINESS_ITEM_MAGNITUDE) : 0;
    }
    for (u32 i = 0; i < MNM_KIND6_SPELLS; ++i)
        out->observed_spells[i] = get((void*)(WIZARD_OBSERVED_SPELL + i * READINESS_SPELL_BYTES +
            4 * (8 * peer + out->owner))) != 0;
    return 1;
}

static int kind6_fixed_vector(const u8* vector, u32 count, u32 stride, const u8** data) {
    const u32 first = get(vector + 4), end = get(vector + 8), capacity = get(vector + 12);
    if (end < first || capacity < end || end - first != count * stride ||
        !readable((const void*)first, end - first))
        return 0;
    *data = (const u8*)first;
    return 1;
}

/* 0x4766b0 looks up kind 6 in the trained-model map. Copy the selected
 * numeric rows while the engine owns the call, including previous training. */
static int kind6_capture_model(MnmKind6Request* out) {
    const u8* head = (const u8*)get((const void*)0x6c389c);
    if (!readable(head, 12))
        return 0;
    const u8* nil = (const u8*)get((const void*)0x5fce98);
    const u8* node = (const u8*)get(head + 4);
    for (u32 steps = 0; steps < 128 && node != head && node != nil; ++steps) {
        if (!readable(node, 40))
            return 0;
        const int key = (int)get(node + 12);
        if (key != 6) {
            node = (const u8*)get(node + (key > 6 ? 0 : 8));
            continue;
        }
        const u8* layers;
        if (get(node + 16) != MNM_KIND6_FEATURES || !kind6_fixed_vector(node + 24, MNM_KIND6_LAYERS, 40, &layers))
            return 0;
        for (u32 i = 0; i < MNM_KIND6_LAYERS; ++i) {
            const u8* layer = layers + i * 40;
            MnmKind6Layer* target = out->layers + i;
            const u8 *nodes, *rows;
            if (!kind6_fixed_vector(layer + 4, MNM_KIND6_FEATURES, MNM_KIND6_BINS * 4, &nodes) ||
                !kind6_fixed_vector(layer + 24, MNM_KIND6_FEATURES, 16, &rows))
                return 0;
            target->observations = get(layer);
            target->outside = get(layer + 20);
            copy(target->nodes, nodes, sizeof(target->nodes));
            for (u32 j = 0; j < MNM_KIND6_FEATURES; ++j) {
                const u8* weights;
                if (!kind6_fixed_vector(rows + j * 16, MNM_KIND6_FEATURES, 4, &weights))
                    return 0;
                copy(target->matrix[j], weights, sizeof(target->matrix[j]));
            }
        }
        return 1;
    }
    return 0;
}

static void kind6_capture_movement(MnmKind6Request* out, const u8* actor, const u8* profile) {
    out->movement[0] = get(profile + 12);
    out->movement[1] = get(profile + 8);
    out->movement[2] = get(actor + 0x104);
    out->movement[3] = get(profile + 0x44);
    out->movement[4] = 0;
    out->movement[5] = get(actor + FEATURE_TYPE);
    out->movement[6] = actor[0x723] || get(actor + 0x5ec) == 14;
}

static void kind6_capture_regions(MnmKind6Request* out, const u8* actor, const u8* base, u32 count) {
    const ProbeRisk danger = (ProbeRisk)0x523070;
    for (u32 i = 0; i < count; ++i) {
        const u8* old = base + i * 660;
        MnmKind6Region* value = out->regions + i;
        for (u32 axis = 0; axis < 3; ++axis)
            value->xyz[axis] = get(old + 4 + 4 * axis);
        value->parameter = get(old + 524);
        value->danger = (u32)danger(actor, old, 0);
        copy(value->edges, old + 16, sizeof(value->edges));
    }
}

static int kind6_capture_input(MnmKind6Request* out, const u8* task, const u8* source,
                               const u8* target, int budget, int tick) {
    const struct FeatureMap map = {get((const void*)0x6c5494), get((const void*)0x6c5498),
        get((const void*)0x6c549c), (int)get((const void*)0x5d854c)};
    const u32 count = get((const void*)0x6eaf0c);
    const u8* base = (const u8*)get((const void*)0x6eaf08);
    const u32 target_region = get(target + GROUP_REGION);
    if (!count || count > MNM_KIND6_REGIONS || target_region >= count ||
        !readable(base, count * 660) || !get(base + 660 * target_region + 524) ||
        (int)get(target + GROUP_UNCERTAINTY) < 0 || hostile_feature_guard(source,target,&map) != FEATURE_ADMITTED)
        return 0;
    const u8* actors[MNM_KIND6_ACTORS];
    u32 actor_count = 0, nodes = FEATURE_NODE_LIMIT;
    if (!kind6_collect_leaves(source, actors, &actor_count, &nodes, map.minimum_activity) || actor_count != 1 ||
        !kind6_collect_leaves(target, actors, &actor_count, &nodes, map.minimum_activity) || actor_count <= 1)
        return 0;
    const u8* actor = actors[0];
    const u8* profile = (const u8*)get(actor + FEATURE_PROFILE);
    const u32 owner = get(actor + FEATURE_OWNER);
    const u32 region = get(actor + 0xde7);
    if (hostile_feature_can_cast(profile) || task[PREPARATION_WIZARD] || get(profile + 8) > 2 ||
        region >= count || owner != get(task + HOSTILE_OWNER))
        return 0;
    const u8* commander = ((PreparationOwnerActor)0x466870)((void*)0x643a80,owner);
    if (!readable(commander,0x93a) || !kind6_capture_model(out) || !kind6_capture_resources(&out->resources,owner))
        return 0;
    for (u32 i = 0; i < actor_count; ++i)
        if (!kind6_capture_actor(out->actors + i, actors[i], owner))
            return 0;
    out->tick = (u32)tick;
    out->deadline = get(task + PREPARATION_DEADLINE);
    out->budget = (u32)budget;
    out->dimensions[0] = map.width;
    out->dimensions[1] = map.height;
    out->dimensions[2] = map.depth;
    out->region_count = count;
    out->owner = owner;
    out->actor_count = actor_count;
    out->source_region = region;
    out->target_region = target_region;
    out->uncertainty = get(target + GROUP_UNCERTAINTY);
    kind6_capture_movement(out, actor, profile);
    out->score_percent = get(commander + 0x936);
    copy(out->score_weights, (const void*)(0x6c48fc + 6 * 12), sizeof(out->score_weights));
    copy(&out->random, (const void*)0x6a29d8, sizeof(out->random));
    kind6_capture_regions(out, actor, base, count);
    return 1;
}
