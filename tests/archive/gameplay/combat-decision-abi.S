.text
.globl _start
_start:
iteration_start:
    movl %esp,initial_stack
    fninit
    fld1
    fldpi
    ldmxcsr mxcsr
    movdqa xmm_seed,%xmm0
    movdqa xmm_seed,%xmm1
    movdqa xmm_seed,%xmm2
    movdqa xmm_seed,%xmm3
    movdqa xmm_seed,%xmm4
    movdqa xmm_seed,%xmm5
    movdqa xmm_seed,%xmm6
    movdqa xmm_seed,%xmm7
    fxsave before_fp
    pushl $1
    pushl $1
    pushl $7
    pushl $6
    pushl $5
    movl $0x11223344,%ecx
    movl $0x22334455,%ebx
    movl $0x33445566,%esi
    movl $0x44556677,%edi
    movl $0x55667788,%ebp
    pushl $0x447
    popfl
    call _combat_decision_request_entry
request_after_call:
    jmp _combat_decision_request_leave
request_continuation:
    pushfl
    popl output_flags
    movl %eax,output_eax
    movl %ecx,output_ecx
    movl %edx,output_edx
    movl %esp,output_stack
    fxsave output_fp
    cld
    movl iteration,%eax
    cmpl %eax,output_eax
    jne failed
    cmpl $0,output_ecx
    jne failed
    cmpl $0x12345678,output_edx
    jne failed
    cmpl $0x22334455,%ebx
    jne failed
    cmpl $0x33445566,%esi
    jne failed
    cmpl $0x44556677,%edi
    jne failed
    cmpl $0x55667788,%ebp
    jne failed
    movl output_stack,%eax
    cmpl initial_stack,%eax
    jne failed
    movl output_flags,%eax
    andl $0xcd5,%eax
    movl iteration,%edx
    cmpl expected_flags(,%edx,4),%eax
    jne failed
    call verify_request_fp
    movl $1,%ebx
    movl $4,%eax
    movl $success_text,%ecx
    movl $success_size,%edx
    int $0x80
    # Exercise the no-argument reset forwarding on the same ABI.
    movl $0x11223344,%ecx
    call _combat_decision_reset_entry
reset_after_call:
    jmp _combat_decision_reset_leave
reset_continuation:
    movl %esp,%eax
    cmpl initial_stack,%eax
    jne failed
    movl iteration,%eax
    incl %eax
    shll $2,%eax
    cmpl %eax,callback_count
    jne failed
    movl iteration,%eax
    incl %eax
    cmpl request_calls,%eax
    jne failed
    cmpl reset_calls,%eax
    jne failed
    # x87/MXCSR state must match the original callee's returned environment.
    fxsave output_fp
    movl $before_fp,%esi
    movl $output_fp,%edi
    movl $8,%ecx
compare_header:
    movb (%esi),%al
    cmpb (%edi),%al
    jne failed
    incl %esi
    incl %edi
    loop compare_header
    movl before_fp+24,%eax
    cmpl output_fp+24,%eax
    jne failed
    movl $before_fp+32,%esi
    movl $output_fp+32,%edi
    movl $128,%ecx
    repe cmpsb
    jne failed
    movl $before_fp+160,%esi
    movl $output_fp+160,%edi
    movl $128,%ecx
    repe cmpsb
    jne failed
    incl iteration
    cmpl $3,iteration
    jb iteration_start
    movl $take_recovery,_combat_decision_reset_continue
recovery_iteration:
    movl $0,%eax
    movl $0x11223344,%ecx
    movl $0x12345678,%edx
    cmpl $2,recovery_case
    jne invoke_recovery
    movl $1,%eax
invoke_recovery:
    cmpl $1,%eax
    pushfl
    popl expected_recovery_flags
    jmp _combat_decision_failure
decline_recovery:
    movl $0,recovery_path
    jmp verify_recovery
take_recovery:
    movl $1,recovery_path
    jmp verify_recovery
ready_without_recovery:
    movl $2,recovery_path
verify_recovery:
    pushfl
    popl output_flags
    movl %eax,output_eax
    movl %ecx,output_ecx
    movl %edx,output_edx
    movl %esp,output_stack
    movl recovery_case,%eax
    cmpl %eax,recovery_path
    jne failed
    movl expected_recovery_flags,%eax
    cmpl %eax,output_flags
    jne failed
    cmpl $0x11223344,output_ecx
    jne failed
    cmpl $0x12345678,output_edx
    jne failed
    movl initial_stack,%eax
    cmpl %eax,output_stack
    jne failed
    call verify_request_fp
    incl recovery_case
    cmpl $3,recovery_case
    jb recovery_iteration
    cmpl $2,recovery_calls
    jne failed
    movl $space_wait_epilogue,_combat_decision_reset_continue
    movl $1,wait_case
    pushl $1
    pushl $1
    pushl $7
    pushl $6
    pushl $5
    movl $0x11223344,%ecx
    movl $0x12345678,%edx
    movl $0x44332211,%eax
    pushl $0x447
    popfl
    pushfl
    popl expected_recovery_flags
    call _combat_decision_request_entry
    jmp failed
space_wait_epilogue:
    pushfl
    popl output_flags
    cmpl $0x44332211,%eax
    jne failed
    movl output_flags,%eax
    cmpl expected_recovery_flags,%eax
    jne failed
    cmpl $0x11223344,%ecx
    jne failed
    cmpl $0x12345678,%edx
    jne failed
    cmpl $0x55667788,%ebp
    jne failed
    cmpl initial_stack,%esp
    jne failed
    cmpl $3,request_calls
    jne failed
    cmpl $3,reset_calls
    jne failed
    cmpl $13,callback_count
    jne failed
    call verify_request_fp
    movl $1,%eax
    xorl %ebx,%ebx
    int $0x80
verify_request_fp:
    pushfl
    pushal
    cld
    fxsave output_fp
    movl $before_fp,%esi
    movl $output_fp,%edi
    movl $8,%ecx
request_compare_header:
    movb (%esi),%al
    cmpb (%edi),%al
    jne failed
    incl %esi
    incl %edi
    loop request_compare_header
    movl before_fp+24,%eax
    cmpl output_fp+24,%eax
    jne failed
    movl $before_fp+32,%esi
    movl $output_fp+32,%edi
    movl $128,%ecx
    repe cmpsb
    jne failed
    movl $before_fp+160,%esi
    movl $output_fp+160,%edi
    movl $128,%ecx
    repe cmpsb
    jne failed
    popal
    popfl
    ret
failed:
    movl $1,%eax
    movl $1,%ebx
    int $0x80
fake_request:
    incl request_calls
    cmpl $0x11223344,%ecx
    jne failed
    cmpl $5,4(%esp)
    jne failed
    cmpl $6,8(%esp)
    jne failed
    cmpl $7,12(%esp)
    jne failed
    cmpl $1,16(%esp)
    jne failed
    cmpl $1,20(%esp)
    jne failed
    # Returned volatile registers/flags must survive the leave callback.
    movl iteration,%eax
    movl $0x87654321,%ecx
    movl $0x12345678,%edx
    pushl $0x447
    popfl
    ret $20
fake_reset:
    incl reset_calls
    ret
.globl _combat_decision_recover
_combat_decision_recover:
    movl 4(%esp),%eax
    cmpl $0,28(%eax)
    jne failed
    cmpl $0x55667788,8(%eax)
    jne failed
    incl recovery_calls
    fninit
    fldz
    pxor %xmm0,%xmm0
    movl $0,%ecx
    movl $0,%edx
    movl recovery_case,%eax
    ret
.data
.globl _combat_decision_request_target,_combat_decision_request_continue
.globl _combat_decision_reset_target,_combat_decision_reset_continue
_combat_decision_request_target:.long fake_request
_combat_decision_request_continue:.long request_continuation
_combat_decision_reset_target:.long fake_reset
_combat_decision_reset_continue:.long reset_continuation
.globl _combat_decision_failure_continue,_combat_decision_ready_continue
_combat_decision_failure_continue:.long decline_recovery
_combat_decision_ready_continue:.long ready_without_recovery
recovery_case:.long 0
recovery_path:.long 0
recovery_calls:.long 0
expected_recovery_flags:.long 0
.align 16
xmm_seed:.long 0x12345678,0x87654321,0x11223344,0xaabbccdd
mxcsr:.long 0x3f80
request_calls:.long 0
reset_calls:.long 0
iteration:.long 0
expected_flags:.long 0x491,0x495,0x444
initial_stack:.long 0
output_stack:.long 0
output_flags:.long 0
output_eax:.long 0
output_ecx:.long 0
output_edx:.long 0
success_text:.ascii "combat decision ABI request passed\n"
.set success_size,.-success_text
.bss
.align 16
before_fp:.skip 512
output_fp:.skip 512
.globl callback_count
callback_count:.skip 4
.globl wait_case
wait_case:.skip 4
.section .note.GNU-stack,"",@progbits
