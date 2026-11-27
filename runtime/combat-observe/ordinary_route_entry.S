/* Called from original 0x5131b3, preserving the return PC on fallback. */
.text
.macro save_route_state
    pushfl
    pushal
    movl %esp,%ebx
    subl $655,%esp
    andl $-16,%esp
    fnsave 512(%esp)
    fxsave (%esp)
    cld
    subl $12,%esp
    pushl %ebx
.endm

.macro restore_route_state
    addl $16,%esp
    fxrstor (%esp)
    frstor 512(%esp)
    movl %ebx,%esp
    popal
    popfl
.endm

.globl _ordinary_route_call
_ordinary_route_call:
    save_route_state
    call _ordinary_route_try
    testl %eax,%eax
    jnz 1f
    restore_route_state
    jmp *_ordinary_route_original
1:  restore_route_state
    ret $24

.globl _ordinary_route_marker
_ordinary_route_marker:
    save_route_state
    call _ordinary_route_caller_return
    restore_route_state
    movl $0,0x69c(%ebp)
    jmp *_ordinary_route_marker_continue
#ifndef _WIN32
.section .note.GNU-stack,"",@progbits
#endif
