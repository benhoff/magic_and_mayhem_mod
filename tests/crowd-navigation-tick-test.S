.text
.globl crowd_fixture_store
crowd_fixture_store:
    movl %eax,0x6c4830
    ret
.globl crowd_fixture_fxroundtrip
crowd_fixture_fxroundtrip:
    fxsave crowd_fixture_fp
    fxrstor crowd_fixture_fp
    ret
.globl crowd_fixture_roundtrip
crowd_fixture_roundtrip:
    fnsave crowd_fixture_fp
    frstor crowd_fixture_fp
    ret
.bss
.balign 16
crowd_fixture_fp: .space 512
.text
.globl crowd_fixture_invoke
crowd_fixture_invoke:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl 20(%esp),%eax
    movl 24(%esp),%edx
    pushl %edx
    pushl %eax
    fninit
    fld1
    pcmpeqd %xmm0,%xmm0
    pxor %xmm1,%xmm1
    movaps %xmm0,%xmm2
    movaps %xmm1,%xmm3
    movaps %xmm0,%xmm4
    movaps %xmm1,%xmm5
    movaps %xmm0,%xmm6
    movaps %xmm1,%xmm7
    movl $0x11223344,%ecx
    movl $0x55667788,%edx
    movl $0x12345678,%ebx
    movl $0x23456789,%esi
    movl $0x3456789a,%edi
    movl $0x456789ab,%ebp
    movl $15,%eax
    addb $1,%al
    std
    stc
    movl 36(%esp),%eax
    call *(%esp)
    pushfl
    pushal
    movl 40(%esp),%eax
    fxsave 48(%eax)
    movl %esp,%esi
    movl %eax,%edi
    movl $9,%ecx
    cld
    rep movsl
    addl $36,%esp
    addl $8,%esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret
.section .note.GNU-stack,"",@progbits
.text
.globl nav_perf_fixture_original
nav_perf_fixture_original:
    movl %edi,0xfd62(%esi)
    ret
.globl nav_perf_fixture_invoke
nav_perf_fixture_invoke:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl 20(%esp),%eax
    movl 24(%esp),%edx
    pushl %edx
    pushl %eax
    fninit
    fld1
    pcmpeqd %xmm0,%xmm0
    pxor %xmm1,%xmm1
    movaps %xmm0,%xmm2
    movaps %xmm1,%xmm3
    movaps %xmm0,%xmm4
    movaps %xmm1,%xmm5
    movaps %xmm0,%xmm6
    movaps %xmm1,%xmm7
    movl $0x6cbb78,%esi
    movl $0x3456789a,%edi
    movl $0x11223344,%ecx
    movl $0x55667788,%edx
    movl $0x12345678,%ebx
    movl $0x456789ab,%ebp
    movl $15,%eax
    addb $1,%al
    std
    stc
    call *(%esp)
    pushfl
    pushal
    movl 40(%esp),%eax
    fxsave 48(%eax)
    movl %esp,%esi
    movl %eax,%edi
    movl $9,%ecx
    cld
    rep movsl
    addl $36,%esp
    addl $8,%esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret
.text
.globl yield_fixture_original
yield_fixture_original:
    movl 0x34(%ecx),%eax
    testl %eax,%eax
    jmp *yield_fixture_resume
.section .rodata
yield_fixture_resume: .long 0x537bd5
.text
.globl yield_fixture_invoke
yield_fixture_invoke:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl 20(%esp),%eax
    movl 24(%esp),%edx
    pushl %edx
    pushl %eax
    fninit
    fld1
    pcmpeqd %xmm0,%xmm0
    pxor %xmm1,%xmm1
    movaps %xmm0,%xmm2
    movaps %xmm1,%xmm3
    movaps %xmm0,%xmm4
    movaps %xmm1,%xmm5
    movaps %xmm0,%xmm6
    movaps %xmm1,%xmm7
    movl $0x6a2898,%ecx
    movl $0x55667788,%edx
    movl $0x12345678,%ebx
    movl $0x23456789,%esi
    movl $0x3456789a,%edi
    movl $0x456789ab,%ebp
    movl $15,%eax
    addb $1,%al
    cld
    stc
    pushl 36(%esp)
    call *4(%esp)
    pushfl
    pushal
    movl 40(%esp),%eax
    fxsave 48(%eax)
    movl %esp,%esi
    movl %eax,%edi
    movl $9,%ecx
    cld
    rep movsl
    addl $36,%esp
    addl $8,%esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret
.text
.globl nav_stage_fixture_peer
nav_stage_fixture_peer:
    pushfl
    pushl %eax
    movl 8(%esp),%eax
    movl %eax,nav_stage_fixture_pc
    incl nav_stage_fixture_calls
    popl %eax
    popfl
    ret
.bss
.globl nav_stage_fixture_pc,nav_stage_fixture_calls
nav_stage_fixture_pc: .long 0
nav_stage_fixture_calls: .long 0
