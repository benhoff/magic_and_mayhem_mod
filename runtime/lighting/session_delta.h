#pragma once
#include "../../protocols/include/mnm/terrain_light_delta_v2.h"

static u8* delta_base;
static u32 delta_extent, delta_generation, delta_sequence;
static u32 delta_fields[MNM_LD_FIELDS];
static u8 delta_shape[28];

static void deltaCounter(u32 index, u32 amount) {
    unsigned long long* stats = (unsigned long long*)((u8*)session + 128 + 2 * MNM_LIGHT_V1_MAX_BYTES);
    stats[index] += amount;
}

static int deltaPrepare(const u8* prefix, u32 caller, const u32 fields[MNM_LD_FIELDS]) {
    u32 count = get(prefix + 44);
    if (!delta_base || count != delta_extent) {
        u8* replacement = HeapAlloc(GetProcessHeap(), 0, count * MNM_LD_FIELDS);
        if (!replacement) return 0;
        if (delta_base) HeapFree(GetProcessHeap(), 0, delta_base);
        delta_base = replacement;
        delta_extent = count;
        delta_sequence = 0;
    }
    if (caller == 0x472201 || !equal(delta_fields, fields, sizeof(delta_fields)) ||
        !equal(delta_shape, prefix + 32, sizeof(delta_shape)))
        delta_sequence = 0;
    if (!delta_sequence) {
        if (delta_generation == 0xffffffffu) return 0;
        ++delta_generation;
        copy(delta_fields, fields, sizeof(delta_fields));
        copy(delta_shape, prefix + 32, sizeof(delta_shape));
    }
    return 1;
}

static u32 deltaPublish(u8* request, u32 prefix, u32 count,
                        const u8* const live[MNM_LD_FIELDS], u32 base) {
    u32 size = prefix + mnm_ld_encode(request + prefix, live, base ? delta_base : 0, count);
    put(request + 16, size);
    put(request + MNM_LD_REQUEST_BASE, base);
    put(request + MNM_LD_REQUEST_GENERATION, delta_generation);
    put(request + 120, mnm_light_checksum(request, size));
    session[MNM_LS_INPUT_LENGTH] = size;
    session[MNM_LS_SEQUENCE] = sequence;
    deltaCounter(0, size);
    if (!base) deltaCounter(4, 1);
    sessionPublish(MNM_LS_REQUEST);
    return size;
}

static u32 deltaWait(u32 start) {
    if (qpc_spin_ticks) {
        u32 q0 = sessionQpcLo(), spin = 0;
        for (;;) {
            u32 phase = sessionPhase();
            if (phase == MNM_LS_REPLY || phase == MNM_LS_RESEED) {
                u32 elapsed = GetTickCount() - start;
                if (elapsed > session[MNM_LS_MAX_WAIT]) session[MNM_LS_MAX_WAIT] = elapsed;
                return phase;
            }
            if (phase == MNM_LS_DECLINED || phase == MNM_LS_CLOSED) goto closed;
            if ((++spin & 63u) == 0u) {
                u32 dq = sessionQpcLo() - q0;
                if (dq >= qpc_yield_ticks) break;
                if (dq >= qpc_spin_ticks) SwitchToThread();
            }
            __asm__ volatile("pause");
        }
    }
    do {
        u32 phase = sessionPhase(), elapsed = GetTickCount() - start;
        if (elapsed >= MNM_LS_WAIT_MS) break;
        if (phase == MNM_LS_REPLY || phase == MNM_LS_RESEED) {
            if (elapsed > session[MNM_LS_MAX_WAIT]) session[MNM_LS_MAX_WAIT] = elapsed;
            return phase;
        }
        if (phase == MNM_LS_DECLINED || phase == MNM_LS_CLOSED) break;
        Sleep(1);
    } while (GetTickCount() - start < MNM_LS_WAIT_MS);
closed:
    u32 elapsed = GetTickCount() - start;
    if (elapsed > session[MNM_LS_MAX_WAIT]) session[MNM_LS_MAX_WAIT] = elapsed;
    sessionDisable();
    return MNM_LS_CLOSED;
}

static int deltaApply(const u8* request, u32 prefix, u32 sent, u32 map,
                      u8* const live[MNM_LD_FIELDS], u32 count) {
    const u8* reply = (const u8*)session + 128 + MNM_LIGHT_V1_MAX_BYTES;
    u32 size = session[MNM_LS_REPLY_LENGTH];
    if (size < MNM_LD_REPLY_PREFIX || size > MNM_LD_REPLY_PREFIX + count * MNM_LD_FIELDS ||
        !sessionReplyIdentity(reply, request, size) ||
        get(reply + MNM_LD_REPLY_GENERATION) != delta_generation ||
        get(reply + MNM_LD_REPLY_CHECKSUM) != mnm_ld_reply_checksum(reply, size) ||
        !mnm_ld_valid(reply + MNM_LD_REPLY_PREFIX, size - MNM_LD_REPLY_PREFIX, count))
        return 0;

    u8* baseline[MNM_LD_FIELDS];
    for (u32 i = 0; i < MNM_LD_FIELDS; ++i) baseline[i] = delta_base + i * count;
    mnm_ld_apply(request + prefix, sent - prefix, baseline, count);
    mnm_ld_apply(reply + MNM_LD_REPLY_PREFIX, size - MNM_LD_REPLY_PREFIX, baseline, count);
    mnm_ld_apply(reply + MNM_LD_REPLY_PREFIX, size - MNM_LD_REPLY_PREFIX, live, count);
    sessionApplyState(reply, map);
    delta_sequence = sequence;
    deltaCounter(1, size);
    deltaCounter(3, 80 + count * MNM_LD_FIELDS);
    return 1;
}

static int sessionDeltaStep(u32 map, u32 caller) {
    u32 fields[MNM_LD_FIELDS], prefix = 0;
    if (sessionPhase() != MNM_LS_IDLE) {
        sessionCount(MNM_LS_REFUSED);
        sessionDisable();
        return 0;
    }
    u8* request = (u8*)session + 128;
    if (!captureInputInto(map, caller, request, MNM_LIGHT_V1_MAX_BYTES, &prefix, fields, 0, 1)) {
        --sequence;
        delta_sequence = 0;
        sessionCount(MNM_LS_REFUSED);
        return 0;
    }
    if (!deltaPrepare(request, caller, fields)) {
        sessionCount(MNM_LS_REFUSED);
        sessionDisable();
        return 0;
    }
    u32 count = get(request + 44);
    u8* live[MNM_LD_FIELDS];
    const u8* source[MNM_LD_FIELDS];
    for (u32 i = 0; i < MNM_LD_FIELDS; ++i) live[i] = (u8*)fields[i], source[i] = live[i];

    deltaCounter(2, prefix + count * MNM_LD_FIELDS);
    u32 sent = deltaPublish(request, prefix, count, source, delta_sequence);
    u32 start = GetTickCount(), phase = deltaWait(start);
    if (phase == MNM_LS_RESEED && delta_sequence) {
        deltaCounter(5, 1);
        sent = deltaPublish(request, prefix, count, source, 0);
        phase = deltaWait(start);
    }
    if (phase != MNM_LS_REPLY || !deltaApply(request, prefix, sent, map, live, count)) {
        sessionDisable();
        return 0;
    }
    sessionPublish(MNM_LS_IDLE);
    return 1;
}
