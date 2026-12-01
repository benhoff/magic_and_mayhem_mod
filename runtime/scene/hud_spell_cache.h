#ifndef MNM_HUD_SPELL_CACHE_H
#define MNM_HUD_SPELL_CACHE_H

#include <stdint.h>
#include "../../protocols/include/mnm/hud_composition_v8.h"

enum {
    MNM_SPELL_CACHE_SLOTS = 4,
    MNM_SPELL_CACHE_RECORDS = MNM_COMBAT_MAX_FRAMES + MNM_COMBAT_BADGE_MAX,
    MNM_SPELL_CACHE_KEY_BYTES = MNM_COMBAT_MAX_FRAMES * MNM_COMBAT_FRAME_RECORD +
                               MNM_COMBAT_BADGE_MAX * MNM_COMBAT_EXTRA_FRAME_RECORD
};

struct MnmSpellPaint {
    uint32_t rect[4];
    uint32_t layers;
    uint32_t badges;
    const uint8_t* artwork;
    const uint8_t* digits;
};

struct MnmSpellPaintKey {
    uint32_t rect[4];
    uint32_t layers;
    uint32_t badges;
    uint32_t bytes;
    uint32_t sizes[MNM_SPELL_CACHE_RECORDS];
    const uint8_t* records[MNM_SPELL_CACHE_RECORDS];
};

struct MnmSpellPatchEntry {
    uint32_t rect[4];
    uint32_t layers;
    uint32_t badges;
    uint32_t bytes;
    uint8_t key[MNM_SPELL_CACHE_KEY_BYTES];
    uint32_t patch[(MNM_COMBAT_PATCH_BYTES + 3) / 4];
};

struct MnmSpellPatchCache {
    struct MnmSpellPatchEntry entries[MNM_SPELL_CACHE_SLOTS];
    unsigned next;
};

static inline int mnm_spell_cache_equal(const void* a, const void* b, uint32_t bytes) {
    const uint8_t* left = a;
    const uint8_t* right = b;
    for (uint32_t i = 0; i < bytes; ++i)
        if (left[i] != right[i])
            return 0;
    return 1;
}

static inline int mnm_spell_paint_key(const struct MnmSpellPaint* paint, struct MnmSpellPaintKey* key) {
    if (paint->rect[0] >= paint->rect[2] || paint->rect[1] >= paint->rect[3] ||
        paint->rect[2] - paint->rect[0] > MNM_COMBAT_EDGE_MAX ||
        paint->rect[3] - paint->rect[1] > MNM_COMBAT_EDGE_MAX ||
        !paint->layers || paint->layers > MNM_COMBAT_MAX_FRAMES ||
        paint->badges > MNM_COMBAT_BADGE_MAX)
        return 0;
    for (unsigned i = 0; i < 4; ++i)
        key->rect[i] = paint->rect[i];
    key->layers = paint->layers;
    key->badges = paint->badges;
    key->bytes = 0;
    /* Include every logical byte in wire order. Tail padding can contain earlier
     * draws and never contributes to the worker's spell result. */
    for (uint32_t i = 0; i < paint->layers + paint->badges; ++i) {
        const int main = i < paint->layers;
        const uint8_t* record = main
            ? paint->artwork + i * MNM_COMBAT_FRAME_RECORD
            : paint->digits + (i - paint->layers) * MNM_COMBAT_EXTRA_FRAME_RECORD;
        const uint32_t length = (uint32_t)record[0] | (uint32_t)record[1] << 8 |
                                (uint32_t)record[2] << 16 | (uint32_t)record[3] << 24;
        if (length < 48 || length > (main ? MNM_COMBAT_FRAME_BYTES : MNM_COMBAT_EXTRA_FRAME_BYTES))
            return 0;
        key->records[i] = record;
        key->sizes[i] = 16 + length;
        key->bytes += key->sizes[i];
    }
    return 1;
}

static inline const void* mnm_spell_cache_find(const struct MnmSpellPatchCache* cache,
                                              const struct MnmSpellPaintKey* key) {
    for (unsigned i = 0; i < MNM_SPELL_CACHE_SLOTS; ++i) {
        const struct MnmSpellPatchEntry* entry = cache->entries + i;
        if (!entry->bytes || entry->bytes != key->bytes || entry->layers != key->layers ||
            entry->badges != key->badges || !mnm_spell_cache_equal(entry->rect, key->rect, sizeof key->rect))
            continue;
        uint32_t offset = 0;
        for (uint32_t j = 0; j < key->layers + key->badges; ++j) {
            if (!mnm_spell_cache_equal(entry->key + offset, key->records[j], key->sizes[j]))
                break;
            offset += key->sizes[j];
        }
        if (offset == key->bytes)
            return entry->patch;
    }
    return 0;
}

/* Called only after the current draw lease has accepted the completed reply.
 * The entry owns its pixels and request. No pointer to shared memory survives. */
static inline void mnm_spell_cache_store(struct MnmSpellPatchCache* cache,
                                        const struct MnmSpellPaintKey* key, const void* patch,
                                        void (*copy)(void*, const void*, uint32_t)) {
    struct MnmSpellPatchEntry* entry = cache->entries + cache->next;
    cache->next = (cache->next + 1) % MNM_SPELL_CACHE_SLOTS;
    entry->layers = key->layers;
    entry->badges = key->badges;
    copy(entry->rect, key->rect, sizeof key->rect);
    uint32_t offset = 0;
    for (uint32_t i = 0; i < key->layers + key->badges; ++i) {
        copy(entry->key + offset, key->records[i], key->sizes[i]);
        offset += key->sizes[i];
    }
    const uint32_t words = (key->rect[2] - key->rect[0]) * (key->rect[3] - key->rect[1]);
    const uint8_t* pixels = patch;
    copy(entry->patch, pixels, 4 + words);
    copy((uint8_t*)entry->patch + 4 + MNM_COMBAT_WORDS, pixels + 4 + MNM_COMBAT_WORDS, 2 * words);
    entry->bytes = key->bytes;
}

#endif
