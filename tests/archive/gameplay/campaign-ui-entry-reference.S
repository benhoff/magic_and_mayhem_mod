.text
.globl _probe_entries
_probe_entries:
    pushal
    movl %esp,_probe_stack
    movl $0x10203040,%eax
    movl $0x50607080,%ebx
    movl $0x90a0b0c0,%ecx
    movl $0xd0e0f001,%edx
    movl $_probe_object,%esi
    movl $0x12345678,%edi
    movl $0x87654321,%ebp
    cmpl $0,_probe_kind
    jne 1f
    pushl _probe_flags
    popfl
    call _campaign_ui_period_entry
    jmp 2f
1:  pushl _probe_flags
    popfl
    call _campaign_ui_draw_entry
2:  pushfl
    popl _probe_observed+32
    cld
    movl %eax,_probe_observed
    movl %ebx,_probe_observed+4
    movl %ecx,_probe_observed+8
    movl %edx,_probe_observed+12
    movl %esi,_probe_observed+16
    movl %edi,_probe_observed+20
    movl %ebp,_probe_observed+24
    movl %esp,_probe_observed+28
    movl _probe_stack,%esp
    popal
    ret
.globl _probe_period_return
_probe_period_return:
    movl $3,_probe_branch
    ret
.globl _probe_draw_return
_probe_draw_return:
    movl $1,_probe_branch
    ret
.globl _probe_draw_continue
_probe_draw_continue:
    movl $2,_probe_branch
    ret
