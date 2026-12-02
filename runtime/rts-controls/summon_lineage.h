/* Observe original kind 15 virtual callbacks and forward every call. */
#include "../../protocols/include/mnm/summon_lineage_v3.h"

enum {
    SUMMON_LINEAGE_TASKS = 128,
};

typedef void (THIS *SummonPrepare)(u8*, u8*, u8*, u32);
typedef u8 (THIS *SummonEnumerate)(u8*, float*, u32*, int);
typedef void (THIS *SummonSave)(u8*);
typedef int (THIS *SummonInstall)(u8*);
typedef u8 (THIS *SummonExecute)(u8*, u8*, u32, u8*);

static struct {
    const u8* task;
    u32 generation;
    u32 candidate;
    u32 winner;
    u32 installed;
    u32 item;
} summon_lineage_tasks[SUMMON_LINEAGE_TASKS];
static u32 summon_lineage_rows[MNM_SUMMON_LINEAGE_LIMIT][MNM_SUMMON_LINEAGE_V3_WORDS];
static u32 summon_lineage_count, summon_lineage_overflow, summon_lineage_generation;
static u32 summon_lineage_thread;
static char summon_lineage_path[2048];

static int summon_lineage_owner(void) {
    const u32 thread = GetCurrentThreadId();
    __sync_bool_compare_and_swap(&summon_lineage_thread, 0, thread);
    if (summon_lineage_thread == thread)
        return 1;
    __atomic_store_n(&summon_lineage_overflow, 1, __ATOMIC_RELAXED);
    return 0;
}

static u32 summon_lineage_find(const u8* task) {
    for (u32 i = 0; i < SUMMON_LINEAGE_TASKS; ++i)
        if (!summon_lineage_tasks[i].task || summon_lineage_tasks[i].task == task)
            return i;
    __atomic_store_n(&summon_lineage_overflow, 1, __ATOMIC_RELAXED);
    return SUMMON_LINEAGE_TASKS;
}

static u32 summon_lineage_record(u32 stage, u32 at, u8* task, u32 tick,
                                  u32 spell_offset, u32 related, u32 detail, u32 extra) {
    if (at == SUMMON_LINEAGE_TASKS || summon_lineage_tasks[at].task != task ||
        !readable(task, SUMMON_ISSUED + 1))
        return 0;
    const u8* caster = (const u8*)get(task + SUMMON_CASTER);
    if (!readable(caster, READINESS_OWNER + 4))
        return 0;
    if (summon_lineage_count == MNM_SUMMON_LINEAGE_LIMIT) {
        __atomic_store_n(&summon_lineage_overflow, 1, __ATOMIC_RELAXED);
        return 0;
    }
    u32* row = summon_lineage_rows[summon_lineage_count++];
    row[0] = summon_lineage_count;
    row[1] = stage;
    row[2] = summon_lineage_thread;
    row[3] = GetTickCount();
    row[4] = tick;
    row[5] = summon_lineage_tasks[at].generation;
    row[6] = get(caster + READINESS_OWNER);
    row[7] = get(caster);
    row[8] = get(task + spell_offset);
    row[9] = related;
    row[10] = detail;
    row[11] = extra;
    row[12] = 0;
    row[13] = 0;
    return row[0];
}

static void THIS summon_lineage_prepare(u8* task, u8* source, u8* memory, u32 tick) {
    const u32 previous_error = GetLastError();
    summon_cast_invalidate(task);
    SetLastError(previous_error);
    ((SummonPrepare)0x4420d0)(task, source, memory, tick);
    const u32 error = GetLastError();
    if (summon_lineage_path[0] && summon_lineage_owner()) {
        const u32 at = summon_lineage_find(task);
        if (at < SUMMON_LINEAGE_TASKS) {
            summon_lineage_tasks[at].task = task;
            summon_lineage_tasks[at].generation = ++summon_lineage_generation;
            summon_lineage_tasks[at].candidate = 0;
            summon_lineage_tasks[at].winner = 0;
            summon_lineage_tasks[at].installed = 0;
            summon_lineage_tasks[at].item = 0;
        }
    }
    SetLastError(error);
}

static u8 THIS summon_lineage_candidate(u8* task, float* score, u32* budget, int tick) {
    const u32 before = summon_score_wire ? summon_score_wire->applied : 0;
    const u8 emitted = ((SummonEnumerate)0x4422a0)(task, score, budget, tick);
    const u32 error = GetLastError();
    if (emitted && summon_lineage_owner()) {
        const u32 at = summon_lineage_find(task);
        if (at < SUMMON_LINEAGE_TASKS) {
            const u32 host = summon_score_wire && summon_score_wire->applied == before + 1
                ? summon_score_wire->request : 0;
            summon_lineage_tasks[at].candidate = summon_lineage_record(
                MNM_SUMMON_LINEAGE_CANDIDATE, at, task, (u32)tick, SUMMON_SPECIES,
                0, host, get(score));
        }
    }
    SetLastError(error);
    return emitted;
}

static void THIS summon_lineage_winner(u8* task) {
    ((SummonSave)0x442660)(task);
    const u32 error = GetLastError();
    if (summon_lineage_owner()) {
        const u32 at = summon_lineage_find(task);
        if (at < SUMMON_LINEAGE_TASKS)
            summon_lineage_tasks[at].winner = summon_lineage_record(
                MNM_SUMMON_LINEAGE_WINNER, at, task, 0, SUMMON_SAVED_SPECIES,
                summon_lineage_tasks[at].candidate, 0, 0);
    }
    SetLastError(error);
}

static int THIS summon_lineage_install(u8* task) {
    const int lifetime = ((SummonInstall)0x442680)(task);
    const u32 error = GetLastError();
    summon_cast_install(task);
    if (summon_lineage_path[0] && summon_lineage_owner()) {
        const u32 at = summon_lineage_find(task);
        if (at < SUMMON_LINEAGE_TASKS) {
            summon_lineage_tasks[at].item = 0;
            summon_lineage_tasks[at].installed = summon_lineage_record(
                MNM_SUMMON_LINEAGE_INSTALL, at, task, 0, SUMMON_SAVED_SPECIES,
                summon_lineage_tasks[at].winner, (u32)lifetime, 0);
        }
    }
    SetLastError(error);
    return lifetime;
}

static void summon_lineage_item(u32 at, u8* task, u32 tick) {
    const u8* actor = summon_ready_last_item.actor;
    const u32 slot = summon_ready_last_item.slot;
    if (!summon_lineage_tasks[at].installed || !summon_ready_last_item.count ||
        actor != (const u8*)get(task + SUMMON_CASTER) ||
        summon_ready_last_item.spell != get(task + SUMMON_SAVED_SPECIES) ||
        !readable(actor, READINESS_INVENTORY + READINESS_ITEM_COUNT * READINESS_ITEM_BYTES))
        return;
    const u8* item = actor + READINESS_INVENTORY + slot * READINESS_ITEM_BYTES;
    const u32 mana = get(actor + READINESS_MANA);
    if (mana <= summon_ready_last_item.mana || mana > 0x7fffffffu ||
        get(item + SUMMON_READY_ITEM_COUNT_OFFSET) != summon_ready_last_item.count - 1)
        return;
    const u32 row = summon_lineage_record(MNM_SUMMON_LINEAGE_ITEM, at, task, tick,
        SUMMON_SAVED_SPECIES, summon_lineage_tasks[at].installed, summon_ready_last_item.mana, mana);
    if (row) {
        summon_lineage_rows[row - 1][12] = summon_ready_last_item.request;
        summon_lineage_rows[row - 1][13] = slot;
        summon_lineage_tasks[at].item = row;
    }
}

static u8 THIS summon_lineage_execute(u8* task, u8* rows, u32 tick, u8* budget) {
    const u32 error = GetLastError();
    const int watch = readable(task, SUMMON_ISSUED + 1) && !task[SUMMON_ISSUED];
    const u32 begin = watch ? GetTickCount() : 0;
    const u32 previous_cast = summon_cast_last;
    const u32 previous_readiness = summon_ready_last_execute;
    const u32 previous_item = summon_ready_last_item.request;
    SetLastError(error);
    const u8 continuing = ((SummonExecute)0x4426d0)(task, rows, tick, budget);
    const u32 original_error = GetLastError();
    const int item_used = summon_ready_last_item.request != previous_item;
    if (watch && (task[SUMMON_ISSUED] || item_used) && summon_lineage_owner()) {
        const u32 at = summon_lineage_find(task);
        if (at < SUMMON_LINEAGE_TASKS && !task[SUMMON_ISSUED]) {
            summon_lineage_item(at, task, tick);
        } else if (at < SUMMON_LINEAGE_TASKS) {
            const u32 issue = summon_lineage_record(MNM_SUMMON_LINEAGE_ISSUE, at, task, tick,
                SUMMON_SAVED_SPECIES, summon_lineage_tasks[at].installed, begin,
                summon_cast_last != previous_cast ? summon_cast_last : 0);
            if (issue) {
                if (summon_ready_last_execute != previous_readiness)
                    summon_lineage_rows[issue - 1][12] = summon_ready_last_execute;
                summon_lineage_rows[issue - 1][13] = summon_lineage_tasks[at].item;
            }
        }
    }
    SetLastError(original_error);
    return continuing;
}

static int summon_lineage_open(void) {
    const u32 length = GetEnvironmentVariableA("MNM_SUMMON_LINEAGE_RESULT",
        summon_lineage_path, sizeof(summon_lineage_path));
    if (length >= sizeof(summon_lineage_path))
        return 0;
    const int trace = length != 0;
    const int host = summon_cast_open();
    if (!trace && !host)
        return 1;
    const u32 all_slots[] = {0x5c53f4, 0x5c53fc, 0x5c5400, 0x5c5404, 0x5c5408};
    const u32 originals[] = {0x4420d0, 0x4422a0, 0x442660, 0x442680, 0x4426d0};
    const u32 hooks[] = {(u32)&summon_lineage_prepare, (u32)&summon_lineage_candidate,
        (u32)&summon_lineage_winner, (u32)&summon_lineage_install, (u32)&summon_lineage_execute};
    const int use[] = {1, trace, trace, 1, trace};
    for (u32 i = 0; i < sizeof(all_slots) / sizeof(*all_slots); ++i) {
        const void* slot = (const void*)all_slots[i];
        if (use[i] && (!readable(slot, 4) || get(slot) != originals[i])) {
            summon_cast_close();
            return 0;
        }
    }
    /* The slot table is contiguous on this pinned build. */
    u32 old, restore;
    void* base = (void*)all_slots[0];
    const u32 length_bytes = all_slots[4] - all_slots[0] + 4;
    if (!VirtualProtect(base, length_bytes, 4, &old)) {
        summon_cast_close();
        return 0;
    }
    if (host && !summon_cast_patch())
        summon_cast_close();
    for (u32 i = 0; i < sizeof(all_slots) / sizeof(*all_slots); ++i)
        if (use[i] && (trace || summon_cast_wire))
            put((void*)all_slots[i], hooks[i]);
    /* Keep the forwarding DLL loaded after publishing its addresses. */
    VirtualProtect(base, length_bytes, old, &restore);
    return 1;
}

static void summon_lineage_close(void) {
    if (!summon_lineage_path[0])
        return;
    HANDLE file = CreateFileA(summon_lineage_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u8 header[16] = {'M','N','M','S','S','L','0','3',3,0,0,0,56,0,0,0};
    u8 footer[16] = {'M','N','M','E','N','D','0','1'};
    put(footer + 8, summon_lineage_count);
    put(footer + 12, __atomic_load_n(&summon_lineage_overflow, __ATOMIC_RELAXED));
    u32 written;
    const u32 bytes = summon_lineage_count * sizeof(summon_lineage_rows[0]);
    if (WriteFile(file, header, sizeof(header), &written, 0) && written == sizeof(header) &&
        WriteFile(file, summon_lineage_rows, bytes, &written, 0) && written == bytes)
        WriteFile(file, footer, sizeof(footer), &written, 0);
    CloseHandle(file);
}
