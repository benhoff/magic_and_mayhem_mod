/* Kind 15 call sites for readiness from current mana and available items. */
#include "../../protocols/include/mnm/summon_readiness_v2.h"
#include "summon_worker_guest.h"

#define SUMMON_READY_PREPARE_SITE 0x44215c
#define SUMMON_READY_EXECUTE_SITE 0x44270e
static const u8 summon_ready_prepare_bytes[] = {0xe8,0xcf,0xc3,0x0d,0};
static const u8 summon_ready_execute_bytes[] = {0xe8,0x1d,0xbe,0x0d,0};
static const u8 summon_ready_original_prefix[] = {
    0x8b,0x44,0x24,0x04,0x53,0x56,0x57,0x8b,0xf9,0x8d,0x0c,0x80,0x8d,0x0c,0xc9,0xc1,
    0xe1,0x04,0x8b,0x84,0x01,0x70,0x12,0x6b,0x00,0x8b,0x8f,0xec,0x00,0x00,0x00,0x3b,
    0xc1,0x0f,0x87,0x5e,0x01,0x00,0x00,0xc1,0xe0,0x08,0x0f,0xaf,0x44,0x24,0x14,0x8b,
    0x97,0xe8,0x00,0x00,0x00,0x3b,0xd0,0x7d,0x25,0x8d,0x8f,0x7c,0x01,0x00,0x00,0xbe,
    0x2a,0x00,0x00,0x00,0x8b,0x59,0x14,0x85,0xdb,0x74,0x0d,0x83,0x39,0x13,0x75,0x08,
    0x8b,0x59,0x04,0xc1,0xe3,0x08,0x03,0xd3,0x83,0xc1,0x18,0x4e,0x75,0xe6,0x8b,0xd8,
    0x2b,0xda,0x85,0xdb,0x7e,0x02,0x75,0x08,0x5f,0x5e,0x33,0xc0,0x5b,0xc2,0x08,0x00,
};

typedef int (THIS *SummonReadyOriginal)(const u8*, u32, u32);
static MnmSummonReadinessV2* summon_ready_wire;
static HANDLE summon_ready_wake;
static u32 summon_ready_deadline, summon_ready_thread, summon_ready_mode;
static u32 summon_ready_last_execute;
static u32 summon_ready_inventory_enabled;
static struct {
    const u8* actor;
    u32 request, slot, mana, count, spell;
} summon_ready_last_item;
enum { SUMMON_READY_ITEM_COUNT_OFFSET = 0x10 };
static int summon_ready_disabled;

static void summon_ready_close(void) {
    if (summon_ready_wire)
        UnmapViewOfFile(summon_ready_wire);
    if (summon_ready_wake)
        CloseHandle(summon_ready_wake);
    summon_ready_wire = 0;
    summon_ready_wake = 0;
}

static int summon_ready_step(const u8* actor, u32 spell, u32 count, u32 caller) {
    const SummonReadyOriginal original = (SummonReadyOriginal)SPELL_READINESS_SITE;
    MnmSummonReadinessV2* wire = summon_ready_wire;
    const u32 error = GetLastError();
    if (!wire || summon_ready_disabled || count != 1 || (spell - 1 >= 21 && spell != 23) ||
        (!world() && !summon_quick_world()) || get((const void*)0x6e1f64) ||
        get((const void*)0x6e1f0c) > 1 || !readable(actor, READINESS_OWNER + 4))
        goto forward;
    const u32 thread = GetCurrentThreadId();
    __sync_bool_compare_and_swap(&summon_ready_thread, 0, thread);
    if (__atomic_load_n(&summon_ready_thread, __ATOMIC_RELAXED) != thread)
        goto forward;
    const u32 caster = get(actor), owner = get(actor + READINESS_OWNER);
    const u32 pool = get((const void*)READINESS_POOL), cap = get((const void*)(READINESS_POOL + 4));
    if (owner >= 8 || caster >= cap || caster >= 256 || !pool ||
        (u32)actor != pool + caster * READINESS_ACTOR_BYTES || !get(actor + READINESS_HEALTH))
        goto forward;
    const u32 cost = get((const void*)(READINESS_COST_TABLE + spell * READINESS_SPELL_BYTES));
    const u32 maximum = get(actor + READINESS_MAX_MANA), mana = get(actor + READINESS_MANA);
    if (cost > maximum || cost > (0x7fffffffu >> 8) || mana > 0x7fffffffu)
        goto forward;
    const int inventory = mana < (cost << 8);
    u32 magnitudes[MNM_SUMMON_READY_ITEMS], first_item = MNM_SUMMON_READY_ITEMS;
    if (inventory) {
        if (!summon_ready_inventory_enabled || !readable(actor,
                READINESS_INVENTORY + READINESS_ITEM_COUNT * READINESS_ITEM_BYTES))
            goto forward;
        int has_credit = 0;
        for (u32 slot = 0; slot < MNM_SUMMON_READY_ITEMS; ++slot) {
            const u8* item = actor + READINESS_INVENTORY + slot * READINESS_ITEM_BYTES;
            const int available = get(item + READINESS_ITEM_AVAILABLE) && get(item) == READINESS_MANA_ITEM;
            magnitudes[slot] = available ? get(item + READINESS_ITEM_MAGNITUDE) : 0;
            if (available && first_item == MNM_SUMMON_READY_ITEMS)
                first_item = slot;
            has_credit |= magnitudes[slot] != 0;
        }
        if (!has_credit)
            goto forward;
    }

    const int prepare = caller == MNM_SUMMON_READY_PREPARE;
    u32* matched = prepare ? &wire->prepare_matches : &wire->execute_matches;
    u32* applied = prepare ? &wire->prepare_applied : &wire->execute_applied;
    u32* forwarded = prepare ? &wire->item_prepare_forwarded : &wire->item_execute_forwarded;
    if (inventory) {
        matched = prepare ? &wire->item_prepare_matches : &wire->item_execute_matches;
        applied = prepare ? &wire->item_prepare_applied : &wire->item_execute_applied;
    }
    const u32 limit = prepare ? MNM_SUMMON_READY_PREPARE_LIMIT : MNM_SUMMON_READY_EXECUTE_LIMIT;
    const u32 next = wire->request + 1;
    u32 begin[2];
    if (*matched + *applied + (inventory ? *forwarded : 0) >= limit ||
        next > MNM_SUMMON_READY_V2_LIMIT || !QueryPerformanceCounter(begin))
        goto forward;
    wire->caller = caller;
    wire->caster = caster;
    wire->owner = owner;
    wire->spell = spell;
    wire->count = count;
    wire->cost = cost;
    wire->maximum = maximum;
    wire->mana = mana;
    for (u32 slot = 0; slot < MNM_SUMMON_READY_ITEMS; ++slot)
        wire->magnitudes[slot] = inventory ? magnitudes[slot] : 0;
    const int exchange = summon_worker_exchange(summon_ready_wake, summon_ready_deadline,
        &wire->request, &wire->reply, next, begin[0]);
    if (exchange == SUMMON_WORKER_TIMEOUT) {
        ++wire->timed_out;
        summon_ready_disabled = 1;
        goto forward;
    }
    if (exchange != SUMMON_WORKER_REPLIED || wire->request != next ||
        wire->mode != summon_ready_mode || wire->caller != caller || wire->caster != caster ||
        wire->owner != owner || wire->spell != spell || wire->count != count ||
        wire->cost != cost || wire->maximum != maximum || wire->mana != mana ||
        wire->inventory_enabled != summon_ready_inventory_enabled)
        goto refuse;
    for (u32 slot = 0; slot < MNM_SUMMON_READY_ITEMS; ++slot)
        if (wire->magnitudes[slot] != (inventory ? magnitudes[slot] : 0))
            goto refuse;
    if (inventory && wire->accepted == MNM_SUMMON_READY_FORWARD && wire->wait == READINESS_NEVER) {
        ++*forwarded;
        goto forward;
    }
    if (wire->accepted != MNM_SUMMON_READY_HANDLED || wire->wait != 0)
        goto refuse;
    SetLastError(error);
    if (summon_ready_mode == MNM_SUMMON_READY_SHADOW) {
        const int reference = original(actor, spell, count);
        if ((u32)reference == wire->wait) {
            ++*matched;
        } else {
            ++wire->disagreed;
            summon_ready_disabled = 1;
        }
        return reference;
    }
    ++*applied;
    if (!prepare) {
        summon_ready_last_execute = next;
        if (inventory) {
            summon_ready_last_item.actor = actor;
            summon_ready_last_item.request = next;
            summon_ready_last_item.slot = first_item;
            summon_ready_last_item.mana = mana;
            summon_ready_last_item.count = get(actor + READINESS_INVENTORY +
                first_item * READINESS_ITEM_BYTES + SUMMON_READY_ITEM_COUNT_OFFSET);
            summon_ready_last_item.spell = spell;
        }
    }
    return (int)wire->wait;

refuse:
    ++wire->refused;
    summon_ready_disabled = 1;
forward:
    SetLastError(error);
    return original(actor, spell, count);
}

static int THIS summon_ready_prepare(const u8* actor, u32 spell, u32 count) {
    return summon_ready_step(actor, spell, count, MNM_SUMMON_READY_PREPARE);
}

static int THIS summon_ready_execute(const u8* actor, u32 spell, u32 count) {
    return summon_ready_step(actor, spell, count, MNM_SUMMON_READY_EXECUTE);
}

static void summon_ready_install(void) {
    if (selection_only || !same(SPELL_READINESS_SITE, summon_ready_original_prefix,
                               sizeof(summon_ready_original_prefix)) ||
        !same(SUMMON_READY_PREPARE_SITE, summon_ready_prepare_bytes, sizeof(summon_ready_prepare_bytes)) ||
        !same(SUMMON_READY_EXECUTE_SITE, summon_ready_execute_bytes, sizeof(summon_ready_execute_bytes)))
        return;
    summon_ready_wire = summon_worker_open(MNM_SUMMON_READY_CHANNEL, MNM_SUMMON_READY_MAGIC,
        MNM_SUMMON_READY_V2_VERSION, sizeof(*summon_ready_wire), &summon_ready_wake, &summon_ready_deadline);
    if (!summon_ready_wire)
        return;
    summon_ready_mode = summon_ready_wire->mode;
    summon_ready_inventory_enabled = summon_ready_wire->inventory_enabled;
    if (summon_ready_inventory_enabled > 1 ||
        (summon_ready_mode != MNM_SUMMON_READY_SHADOW && summon_ready_mode != MNM_SUMMON_READY_APPLY)) {
        summon_ready_close();
        return;
    }
    u8* start = (u8*)SUMMON_READY_PREPARE_SITE;
    const u32 bytes = SUMMON_READY_EXECUTE_SITE + 5 - SUMMON_READY_PREPARE_SITE;
    u32 old, restore;
    if (!VirtualProtect(start, bytes, 0x40, &old)) {
        summon_ready_close();
        return;
    }
    put(start + 1, (u32)&summon_ready_prepare - SUMMON_READY_PREPARE_SITE - 5);
    put((u8*)SUMMON_READY_EXECUTE_SITE + 1, (u32)&summon_ready_execute - SUMMON_READY_EXECUTE_SITE - 5);
    if (!FlushInstructionCache(GetCurrentProcess(), start, bytes)) {
        copy(start, summon_ready_prepare_bytes, sizeof(summon_ready_prepare_bytes));
        copy((void*)SUMMON_READY_EXECUTE_SITE, summon_ready_execute_bytes, sizeof(summon_ready_execute_bytes));
        FlushInstructionCache(GetCurrentProcess(), start, bytes);
        summon_ready_close();
    }
    VirtualProtect(start, bytes, old, &restore);
}
