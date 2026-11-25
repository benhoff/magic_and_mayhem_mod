/* Execute only original 5668e4..566924; callers/other predicates are excluded. */
typedef unsigned int U;
extern U __attribute__((stdcall)) original_gate(const void*, U, const void*, U, U, U, U);
static U event[0x280/4], actor[0x100/4];

int fixture(void) {
    const U timers[] = {0, 1, 100, 0x7fffffff, 0x80000000, 0xffffffff};
    for (U mode=0; mode<3; ++mode) {
        event[0x278/4] = mode;
        for (U i=0; i<6; ++i) {
            actor[0x8c/4] = timers[i];
            U expected = mode==0 || (mode==1 ? timers[i]==0 : timers[i]!=0);
            if (original_gate(event, 0, actor, 0, 0, 0, 0) != expected) return 1;
            if (actor[0x8c/4] != timers[i] || event[0x278/4] != mode) return 2;
        }
    }
    /* The live script must retest visibility, including after a warning/timer. */
    event[0x278/4] = 1;
    actor[0x8c/4] = 100;
    if (original_gate(event, 0, actor, 0, 0, 0, 0)) return 3;
    actor[0x8c/4] = 0;
    if (!original_gate(event, 0, actor, 0, 0, 0, 0)) return 4;
    return 0;
}
