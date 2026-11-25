/* CALL-site forwarding probes. The original callee sees its original argument
 * stack, ECX and return PC. Immediate post-call probes observe the true return.
 * Every GPR, EFLAGS, x87/SSE state and the callee's stack cleanup is preserved. */
.text
.macro decision_observe kind
    pushfl
    pushal
    movl %esp,%ebx
    subl $655,%esp
    andl $-16,%esp
    fnsave 512(%esp)
    fxsave (%esp)
    cld
    subl $8,%esp
    pushl %ebx
    pushl $\kind
    call _combat_decision_observe
    addl $16,%esp
    fxrstor (%esp)
    frstor 512(%esp)
    movl %ebx,%esp
    popal
    popfl
.endm
.globl _combat_decision_request_entry
_combat_decision_request_entry:
    decision_observe 1
    jmp *_combat_decision_request_target
.globl _combat_decision_request_leave
_combat_decision_request_leave:
    decision_observe 2
    xorl %ecx,%ecx
    cmpl $2,%eax
    jmp *_combat_decision_request_continue
.globl _combat_decision_reset_entry
_combat_decision_reset_entry:
    decision_observe 3
    jmp *_combat_decision_reset_target
.globl _combat_decision_reset_leave
_combat_decision_reset_leave:
    decision_observe 4
    jmp *_combat_decision_reset_continue
#ifndef _WIN32
.section .note.GNU-stack,"",@progbits
#endif
