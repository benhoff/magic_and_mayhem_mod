#include "../runtime/scene/hud_spell_cache.h"

#include <assert.h>
#include <string.h>

static void copy(void* dst, const void* src, uint32_t bytes) {
    memcpy(dst, src, bytes);
}

static const void* lookup(const struct MnmSpellPatchCache* cache,
                          const struct MnmSpellPaint* paint) {
    struct MnmSpellPaintKey key;
    assert(mnm_spell_paint_key(paint, &key));
    return mnm_spell_cache_find(cache, &key);
}

int main(void) {
    static struct MnmSpellPatchCache cache;
    static uint8_t artwork[2 * MNM_COMBAT_FRAME_RECORD];
    static uint8_t digits[MNM_COMBAT_EXTRA_FRAME_RECORD];
    static uint32_t reply[(MNM_COMBAT_PATCH_BYTES + 3) / 4];
    struct MnmSpellPaint paint = {{10, 20, 12, 22}, 2, 1, artwork, digits};
    struct MnmSpellPaintKey key;
    artwork[0] = artwork[MNM_COMBAT_FRAME_RECORD] = digits[0] = 48;
    artwork[16] = 1;
    artwork[MNM_COMBAT_FRAME_RECORD + 16] = 2;
    digits[16] = 3;
    reply[0] = 4;
    memset((uint8_t*)reply + 4, 1, 4);
    memset((uint8_t*)reply + 4 + MNM_COMBAT_WORDS, 0x5a, 8);

    assert(mnm_spell_paint_key(&paint, &key));
    assert(!mnm_spell_cache_find(&cache, &key));
    mnm_spell_cache_store(&cache, &key, reply, copy);
    const uint32_t* hit = lookup(&cache, &paint);
    assert(hit && hit != reply && hit[0] == 4);
    assert(!memcmp((const uint8_t*)hit + 4, (const uint8_t*)reply + 4, 4));
    assert(!memcmp((const uint8_t*)hit + 4 + MNM_COMBAT_WORDS,
                   (const uint8_t*)reply + 4 + MNM_COMBAT_WORDS, 8));
    reply[0] = 0;
    assert(hit[0] == 4);

    artwork[80] = 0xff; /* unconsumed record padding */
    assert(lookup(&cache, &paint) == hit);
    ++artwork[12]; /* grayscale selector */
    assert(!lookup(&cache, &paint));
    --artwork[12];
    ++paint.rect[0];
    assert(!lookup(&cache, &paint));
    --paint.rect[0];
    ++digits[16];
    assert(!lookup(&cache, &paint));
    --digits[16];
    artwork[16] = 2;
    artwork[MNM_COMBAT_FRAME_RECORD + 16] = 1;
    assert(!lookup(&cache, &paint));
    artwork[16] = 1;
    artwork[MNM_COMBAT_FRAME_RECORD + 16] = 2;
    assert(lookup(&cache, &paint) == hit);

    for (unsigned i = 0; i < MNM_SPELL_CACHE_SLOTS; ++i) {
        artwork[20] = (uint8_t)(i + 1);
        assert(mnm_spell_paint_key(&paint, &key));
        mnm_spell_cache_store(&cache, &key, reply, copy);
        assert(lookup(&cache, &paint));
    }
    artwork[20] = 0;
    assert(!lookup(&cache, &paint));
    digits[0] = 47;
    assert(!mnm_spell_paint_key(&paint, &key));
    return 0;
}
