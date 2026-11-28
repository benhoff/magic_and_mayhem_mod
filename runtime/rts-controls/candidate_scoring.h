#ifndef MNM_CANDIDATE_SCORING_H
#define MNM_CANDIDATE_SCORING_H

typedef const u8* (THIS *HostileOwnerActor)(void*, u32);

static long double candidate_score(u32 kind, const float* probability) {
    const void* weights = (const void*)(0x6c48fc + kind * 12);
    long double score;
    /* Keep the capped result in ST(0). The original caller chooses whether
     * and when to spill it to binary32. Unordered products keep the computed value. */
    __asm__ volatile(
        "flds 8(%[weights])\n fmuls 8(%[probability])\n"
        "flds (%[weights])\n fmuls (%[probability])\n fsubrp %%st, %%st(1)\n"
        "fcoml 0x5c53b8\n fnstsw %%ax\n testb $1, %%ah\n jnz 1f\n"
        "fstp %%st(0)\n fldl 0x5c53b8\n 1:"
        : "=t"(score) : [weights] "r"(weights), [probability] "r"(probability)
        : "eax", "cc", "memory");
    return score;
}

static void candidate_weight(u32 kind, float* score, u32 owner) {
    const u8* actor = ((HostileOwnerActor)0x466870)((void*)0x643a80, owner);
    if (!actor)
        return;
    /* The default jump-table branch retains the original owner argument. */
    const u32 slot = kind - 6;
    const int percent = (int)(slot < 9 ? get(actor + 0x936 + 4 * slot) : owner);
    if (percent == 100)
        return;

    /* The upper test compares the extended result and the lower test reloads
     * the binary32 store. Preserve the x87 unordered branches in both tests. */
    __asm__ volatile(
        "flds (%[score])\n faddl 0x5c5390\n fimull %[percent]\n"
        "fmuls 0x5c53b4\n fsubl 0x5c5390\n fsts (%[score])\n"
        "fcompl 0x5c5390\n fnstsw %%ax\n testb $1, %%ah\n jnz 1f\n"
        "movl $0x3f7fbe77, (%[score])\n"
        "1: flds (%[score])\n fcompl 0x5c53a0\n fnstsw %%ax\n"
        "testb $1, %%ah\n jz 2f\n movl $0xbf800000, (%[score])\n 2:"
        : : [percent] "m"(percent), [score] "r"(score) : "eax", "cc", "memory");
}

#endif
