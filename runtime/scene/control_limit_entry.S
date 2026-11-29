.text
.macro observe callback
    pushfl
    pushal
    movl %esp, %ebx
    subl $527, %esp
    andl $-16, %esp
    fxsave (%esp)
    cld
    subl $12, %esp
    pushl %ebx
    call _\callback
    addl $16, %esp
    fxrstor (%esp)
    movl %ebx, %esp
    popal
    popfl
.endm

.globl _control_limit_layout_entry
_control_limit_layout_entry:
    observe control_limit_layout
    jmp *layout_address

.globl _control_limit_unlock_return
_control_limit_unlock_return:
    observe control_limit_unlocked
    popl %edi
    popl %esi
    popl %ebx
    addl $0x30, %esp
    ret

.globl _control_limit_copy_entry
_control_limit_copy_entry:
    observe control_limit_copy
    jmp *copy_address

/* The shared helper reaches this point after the actual COM Blt/BltFast.
 * Reproduce the original flag-producing operation and both destinations. */
.globl _control_limit_copy_result
_control_limit_copy_result:
    observe control_limit_copied
    movl %eax, %esi
    testl %esi, %esi
    jz 1f
    jmp *copy_error
1:
    jmp *copy_success

.section .rdata,"dr"
layout_address: .long 0x4a5ce0
copy_address: .long 0x58c140
copy_success: .long 0x58c354
copy_error: .long 0x58c283
