/* The production splice must preserve the original CALL and JMP boundaries. */
.text
.globl _start
_start:
    fninit
    fldpi
    movdqa vector,%xmm0
    fxsave expected_fp
request:
    movl %esp,initial_sp
    pushl $6
    pushl $5
    pushl $4
    pushl $3
    pushl $2
    pushl $1
    movl $context,%ecx
    movl $actor,%ebp
    movl $41,%eax
    movl $42,%edx
    pushl $0x447
    popfl
    call _ordinary_route_call
original_pc:
    pushfl
    popl %esi
    cmpl initial_sp,%esp
    jne fail
    cmpl $41,%eax
    jne fail
    cmpl $42,%edx
    jne fail
    cmpl $context,%ecx
    jne fail
    cmpl $actor,%ebp
    jne fail
    andl $0x445,%esi
    cmpl $0x445,%esi
    jne fail
    cmpl $1,fallback_count
    jne fail
    call verify_fp
    incl native
    cmpl $2,native
    jb request

    movl %esp,initial_sp
    movl $0xaabbccdd,actor+0x69c
    movl $51,%eax
    movl $52,%edx
    pushl $0x447
    popfl
    jmp _ordinary_route_marker
marker_pc:
    pushfl
    popl %esi
    cmpl initial_sp,%esp
    jne fail
    cmpl $51,%eax
    jne fail
    cmpl $52,%edx
    jne fail
    andl $0x445,%esi
    cmpl $0x445,%esi
    jne fail
    cmpl $0,actor+0x69c
    jne fail
    cmpl $1,marker_count
    jne fail
    call verify_fp
    xorl %ebx,%ebx
    jmp exit
fail:
    movl $1,%ebx
exit:
    movl $1,%eax
    int $0x80

fallback:
    pushfl
    popl %edi
    movl %edi,saved_flags
    cmpl $original_pc,0(%esp)
    jne fail
    cmpl $context,%ecx
    jne fail
    cmpl $actor,%ebp
    jne fail
    xorl %edi,%edi
verify_arguments:
    incl %edi
    cmpl %edi,(%esp,%edi,4)
    jne fail
    cmpl $6,%edi
    jb verify_arguments
    incl fallback_count
    pushl saved_flags
    popfl
    ret $24

.globl _ordinary_route_try
_ordinary_route_try:
    movl 4(%esp),%eax
    cmpl $actor,8(%eax)
    jne fail
    cmpl $context,24(%eax)
    jne fail
    movl 12(%eax),%eax
    cmpl $original_pc,4(%eax)
    jne fail
    call clobber
    movl native,%eax
    ret

.globl _ordinary_route_caller_return
_ordinary_route_caller_return:
    movl 4(%esp),%eax
    cmpl $actor,8(%eax)
    jne fail
    cmpl $0xaabbccdd,actor+0x69c
    jne fail
    incl marker_count
clobber:
    fninit
    pxor %xmm0,%xmm0
    xorl %ecx,%ecx
    xorl %edx,%edx
    ret

verify_fp:
    fxsave current_fp
    cld
    movl $expected_fp,%esi
    movl $current_fp,%edi
    movl $72,%ecx
    repe cmpsl
    jne fail
    ret

.data
.globl _ordinary_route_original
_ordinary_route_original: .long fallback
.globl _ordinary_route_marker_continue
_ordinary_route_marker_continue: .long marker_pc
.balign 16
vector: .long 0x12345678,0xabcdef90,0x11223344,0x55667788
.bss
.balign 16
expected_fp: .space 512
current_fp: .space 512
initial_sp: .space 4
saved_flags: .space 4
native: .space 4
fallback_count: .space 4
marker_count: .space 4
context: .space 4
actor: .space 0x6a0

.section .note.GNU-stack,"",@progbits
