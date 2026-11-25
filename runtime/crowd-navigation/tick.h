/* NoCD40209ca7 46b496: replay the exact world-counter store, then observe.
 * Explicit assembly labels keep the same thunk in PE32 and i386 fixtures. */
static void crowd_tick_observe(void) __asm__("mnm_crowd_tick_observe") __attribute__((used));
static const u32 crowd_tick_resume __asm__("mnm_crowd_tick_resume") __attribute__((used))=0x46b49b;
static void __attribute__((naked)) crowd_tick_entry(void) {
    __asm__ volatile(
        "movl %eax,0x6c4830\n"
        "pushfl\n pushal\n movl %esp,%ebx\n"
        "subl $271,%esp\n andl $-16,%esp\n fnsave (%esp)\n"
        "movups %xmm0,112(%esp)\n movups %xmm1,128(%esp)\n"
        "movups %xmm2,144(%esp)\n movups %xmm3,160(%esp)\n"
        "movups %xmm4,176(%esp)\n movups %xmm5,192(%esp)\n"
        "movups %xmm6,208(%esp)\n movups %xmm7,224(%esp)\n stmxcsr 240(%esp)\n cld\n"
        "call mnm_crowd_tick_observe\n"
        "frstor (%esp)\n ldmxcsr 240(%esp)\n"
        "movups 112(%esp),%xmm0\n movups 128(%esp),%xmm1\n"
        "movups 144(%esp),%xmm2\n movups 160(%esp),%xmm3\n"
        "movups 176(%esp),%xmm4\n movups 192(%esp),%xmm5\n"
        "movups 208(%esp),%xmm6\n movups 224(%esp),%xmm7\n"
        "movl %ebx,%esp\n popal\n popfl\n"
        "jmp *mnm_crowd_tick_resume\n");
}
