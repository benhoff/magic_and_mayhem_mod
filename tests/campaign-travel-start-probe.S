/* Model the original internal frames and jump into each installed read gate.
 * Continuation stubs return here without treating a naked gate as a C ABI. */
.text
.globl _travel_start_probe
_travel_start_probe:
    pushfl
    pushal
    subl $0x40, %esp
    movl %esp, _start_probe_stack
    movl _start_probe_region, %eax
    decl %eax
    movl %eax, 0x18(%esp)
    movl _start_probe_region, %edi
    movl $0x10203040, %eax
    movl $0x20304050, %ecx
    movl $0x30405060, %edx
    movl $0x40506070, %ebx
    movl $0x50607080, %ebp
    movl $0x60708090, %esi
    pushl _start_probe_flags
    popfl
    jmp *_start_probe_entry
.globl _travel_start_probe_return
_travel_start_probe_return:
    movl %eax, _start_probe_observed
    movl %ecx, _start_probe_observed+4
    movl %edx, _start_probe_observed+8
    movl %ebx, _start_probe_observed+12
    movl %ebp, _start_probe_observed+16
    movl %esi, _start_probe_observed+20
    movl %edi, _start_probe_observed+24
    movl %esp, _start_probe_observed+28
    pushfl
    popl _start_probe_observed+32
    movl _start_probe_stack, %esp
    addl $0x40, %esp
    popal
    popfl
    ret
