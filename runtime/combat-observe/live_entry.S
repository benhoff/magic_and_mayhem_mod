.text
.macro live_observe kind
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
    call _combat_live_observe
    addl $16,%esp
    fxrstor (%esp)
    frstor 512(%esp)
    movl %ebx,%esp
    popal
    popfl
.endm

.globl _combat_live_birth
_combat_live_birth:
 live_observe 2
 movl 0x6df180,%ecx
 jmp *_combat_live_birth_continue

.globl _combat_live_target
_combat_live_target:
 live_observe 4
 jmp *_combat_live_target_continue

.globl _combat_live_duplicate
_combat_live_duplicate:
 live_observe 4
 popl %edi
 popl %esi
 movl $1,%eax
 jmp *_combat_live_duplicate_continue

.globl _combat_live_move_active
_combat_live_move_active:
 live_observe 5
 movl $1,0xb6f(%esi)
 jmp *_combat_live_move_active_continue

.globl _combat_live_move_still
_combat_live_move_still:
 movl %ebp,0x96f(%esi)
 live_observe 5
 jmp *_combat_live_move_still_continue

.globl _combat_live_coordinate
_combat_live_coordinate:
 live_observe 6
 movl 0x6cb942(,%edx,4),%eax
 jmp *_combat_live_coordinate_continue

.globl _combat_live_submit
_combat_live_submit:
 movl 0x34(%ecx),%eax
 testl %eax,%eax
 live_observe 3
 jmp *_combat_live_submit_continue

.globl _combat_live_death
_combat_live_death:
 live_observe 8
 pushl %ebx
 pushl %esi
 movl %ecx,%esi
 xorl %ebx,%ebx
 jmp *_combat_live_death_continue

#ifndef _WIN32
.section .note.GNU-stack,"",@progbits
#endif
