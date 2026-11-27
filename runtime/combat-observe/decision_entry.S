/* CALL-site forwarding probes. The original callee sees its original argument
 * stack, ECX and return PC. Immediate post-call probes observe the true return.
 * Every GPR, EFLAGS, x87/SSE state and the callee's stack cleanup is preserved. */
.text
.macro decision_save
    pushfl
    pushal
    movl %esp,%ebx
    subl $655,%esp
    andl $-16,%esp
    fnsave 512(%esp)
    fxsave (%esp)
    cld
.endm
.macro decision_restore
    fxrstor (%esp)
    frstor 512(%esp)
    movl %ebx,%esp
    popal
    popfl
.endm
.macro decision_observe kind
    decision_save
    subl $8,%esp
    pushl %ebx
    pushl $\kind
    call _combat_decision_observe
    addl $16,%esp
    .if \kind == 1
    testl %eax,%eax
    jnz .Lwait_for_space
    .endif
    decision_restore
.endm
.globl _combat_decision_request_entry
_combat_decision_request_entry:
    decision_observe 1
    jmp *_combat_decision_request_target
/* The verified phase-1 epilogue consumes the caller's existing frame.
 * Discard the CALL return PC and the five callee-cleaned arguments first. */
.Lwait_for_space:
    decision_restore
    leal 24(%esp),%esp
    jmp *_combat_decision_reset_continue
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
/* The route dispatcher has already cleared the failed request's phase. */
.globl _combat_decision_failure
_combat_decision_failure:
    je .Ldecision_ready
    decision_save
    subl $12,%esp
    pushl %ebx
    call _combat_decision_recover
    addl $16,%esp
    testl %eax,%eax
    jz .Ldecision_reset
    decision_restore
    jmp *_combat_decision_reset_continue
.Ldecision_reset:
    decision_restore
    jmp *_combat_decision_failure_continue
.Ldecision_ready:
    jmp *_combat_decision_ready_continue
#ifndef _WIN32
.section .note.GNU-stack,"",@progbits
#endif
