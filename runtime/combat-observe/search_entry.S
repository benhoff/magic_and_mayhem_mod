/* Guarded original sites; original return PCs and displaced flags/stack effects preserved. */
.text
.macro search_observe kind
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
    call _combat_search_observe
    addl $16,%esp
    fxrstor (%esp)
    frstor 512(%esp)
    movl %ebx,%esp
    popal
    popfl
.endm

.globl _combat_search_search_entry
_combat_search_search_entry:
    search_observe 3
    subl $212,%esp
    jmp *_combat_search_enter_continue

.globl _combat_search_search_leave
_combat_search_search_leave:
    search_observe 4
    addl $212,%esp
    jmp *_combat_search_leave_continue

.globl _combat_search_coarse_entry
_combat_search_coarse_entry:
    search_observe 5
    jmp *_combat_search_coarse_target

.globl _combat_search_coarse_leave
_combat_search_coarse_leave:
    search_observe 6
    testl %eax,%eax
    jz 1f
    jmp *_combat_search_coarse_success
1:  jmp *_combat_search_coarse_failure

.globl _combat_search_legal
_combat_search_legal:
    search_observe 7
    testl %eax,%eax
    jz 1f
    pushl $0
    jmp *_combat_search_legal_success
1:  jmp *_combat_search_legal_failure

.globl _combat_search_adjust
_combat_search_adjust:
    search_observe 8
    pushl $0
    pushl $0
    subl $84,%esp
    jmp *_combat_search_adjust_continue

.globl _combat_search_regions
_combat_search_regions:
    search_observe 9
    cmpl %edi,%ebx
    je 1f
    jmp *_combat_search_regions_continue
1:  jmp *_combat_search_region_failure

.globl _combat_search_region_route
_combat_search_region_route:
    search_observe 10
    testl %eax,%eax
    jz 1f
    jmp *_combat_search_region_route_continue
1:  jmp *_combat_search_region_failure

.globl _combat_search_stop
_combat_search_stop:
    search_observe 11
    movl 0x259(%ebp),%edx
    jmp *_combat_search_stop_continue
#ifndef _WIN32
.section .note.GNU-stack,"",@progbits
#endif
