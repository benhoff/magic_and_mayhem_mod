.text
.globl _start
_start:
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
    std
    movl %esp,saved_sp
    movl $3,expected_kind
    pushl $6
    pushl $5
    pushl $4
    pushl $3
    pushl $2
    pushl $1
    movl $0x11223344,%ecx
    movl $0x22334455,%ebx
    movl $0x33445566,%esi
    movl $0x44556677,%edi
    movl $0x55667788,%ebp
    call _combat_search_search_entry
search_return:
    movl $11,stage
    movl $11,stage
    cmpl saved_sp,%esp
    jne failed
    movl $12,stage
    cmpl $23,%eax
    jne failed
    movl $13,stage
    cmpl $45,%ecx
    jne failed
    movl $14,stage
    cmpl $67,%edx
    jne failed
    movl $15,stage
    cmpl $0x22334455,%ebx
    jne failed
    movl $16,stage
    cmpl $0x33445566,%esi
    jne failed
    movl $17,stage
    cmpl $0x44556677,%edi
    jne failed
    movl $18,stage
    cmpl $0x55667788,%ebp
    jne failed
    call verify_fp
coarse_loop:
    movl $22,stage
    movl %esp,saved_sp
    movl $5,expected_kind
    pushl $4
    pushl $3
    pushl $2
    pushl $1
    call _combat_search_coarse_entry
coarse_return:
    jmp _combat_search_coarse_leave
coarse_success:
    pushfl
    popl flags
    cmpl $1,iteration
    jne failed
    testl $0x40,flags
    jnz failed
    jmp coarse_done
coarse_failure:
    pushfl
    popl flags
    cmpl $0,iteration
    jne failed
    testl $0x40,flags
    jz failed
coarse_done:
    cmpl saved_sp,%esp
    jne failed
    cmpl iteration,%eax
    jne failed
    call verify_fp
    incl iteration
    cmpl $2,iteration
    jb coarse_loop
    movl $0,iteration
legal_loop:
    movl $33,stage
    movl %esp,saved_sp
    movl $7,expected_kind
    movl iteration,%eax
    jmp _combat_search_legal
legal_success:
    cmpl $0,(%esp)
    jne failed
    addl $4,%esp
    cmpl $1,iteration
    jne failed
    jmp legal_done
legal_failure:
    cmpl $0,iteration
    jne failed
legal_done:
    cmpl saved_sp,%esp
    jne failed
    call verify_fp
    incl iteration
    cmpl $2,iteration
    jb legal_loop
    movl %esp,saved_sp
    movl $8,expected_kind
    jmp _combat_search_adjust
adjust_done:
    movl $44,stage
    movl saved_sp,%eax
    subl $92,%eax
    cmpl %eax,%esp
    jne failed
    cmpl $0,84(%esp)
    jne failed
    cmpl $0,88(%esp)
    jne failed
    movl saved_sp,%esp
    call verify_fp
    movl $9,expected_kind
    movl $-1,%edi
    movl $-1,%ebx
    jmp _combat_search_regions
region_failure:
    pushfl
    popl flags
    testl $0x40,flags
    jz failed
    cmpl $9,expected_kind
    jne route_failed
    movl $0,%ebx
    jmp _combat_search_regions
regions_continue:
    movl $55,stage
    pushfl
    popl flags
    testl $0x40,flags
    jnz failed
    call verify_fp
    movl $10,expected_kind
    xorl %eax,%eax
    jmp _combat_search_region_route
route_failed:
    cmpl $10,expected_kind
    jne failed
    movl $1,%eax
    jmp _combat_search_region_route
route_continue:
    movl $66,stage
    pushfl
    popl flags
    testl $0x40,flags
    jnz failed
    call verify_fp
    movl $11,expected_kind
    movl $context,%ebp
    movl $0x12345678,context+0x259
    movl $0xabcdef,%eax
    pushl $0x447
    popfl
    jmp _combat_search_stop
stop_done:
    movl $77,stage
    pushfl
    popl flags
    cmpl $0x12345678,%edx
    jne failed
    cmpl $0xabcdef,%eax
    jne failed
    movl flags,%eax
    andl $0xcd5,%eax
    cmpl $0x445,%eax
    jne failed
    call verify_fp
    cmpl $14,callback_count
    jne failed
    cmpl $1,search_calls
    jne failed
    cmpl $2,coarse_calls
    jne failed
    cld
    movl $4,%eax
    movl $1,%ebx
    movl $message,%ecx
    movl $message_size,%edx
    int $0x80
    movl $1,%eax
    xorl %ebx,%ebx
    int $0x80
mock_search:
    incl search_calls
    cmpl $search_return,212(%esp)
    jne failed
    cmpl $0x11223344,%ecx
    jne failed
    cmpl $1,216(%esp)
    jne failed
    cmpl $6,236(%esp)
    jne failed
    movl $23,%eax
    movl $45,%ecx
    movl $67,%edx
    movl $4,expected_kind
    jmp _combat_search_search_leave
mock_search_ret:
    ret $24
mock_coarse:
    incl coarse_calls
    cmpl $coarse_return,(%esp)
    jne failed
    cmpl $1,4(%esp)
    jne failed
    cmpl $4,16(%esp)
    jne failed
    movl iteration,%eax
    movl $6,expected_kind
    ret $16
verify_fp:
    pushfl
    pushal
    cld
    fxsave after_fp
    movl $before_fp,%esi
    movl $after_fp,%edi
    movl $101,stage
    movl $8,%ecx
    repe cmpsb
    jne failed
    movl $102,stage
    movl before_fp+24,%eax
    cmpl after_fp+24,%eax
    jne failed
    movl $103,stage
    movl $before_fp+32,%esi
    movl $after_fp+32,%edi
    movl $128,%ecx
    repe cmpsb
    jne failed
    movl $104,stage
    movl $before_fp+160,%esi
    movl $after_fp+160,%edi
    movl $128,%ecx
    repe cmpsb
    jne failed
    popal
    popfl
    ret
failed:
    movl $1,%eax
    movl stage,%ebx
    int $0x80
.data
.globl _combat_search_enter_continue,_combat_search_leave_continue,_combat_search_coarse_target
.globl _combat_search_coarse_success,_combat_search_coarse_failure,_combat_search_legal_success,_combat_search_legal_failure
.globl _combat_search_adjust_continue,_combat_search_regions_continue,_combat_search_region_failure,_combat_search_region_route_continue,_combat_search_stop_continue
_combat_search_enter_continue:.long mock_search
_combat_search_leave_continue:.long mock_search_ret
_combat_search_coarse_target:.long mock_coarse
_combat_search_coarse_success:.long coarse_success
_combat_search_coarse_failure:.long coarse_failure
_combat_search_legal_success:.long legal_success
_combat_search_legal_failure:.long legal_failure
_combat_search_adjust_continue:.long adjust_done
_combat_search_regions_continue:.long regions_continue
_combat_search_region_failure:.long region_failure
_combat_search_region_route_continue:.long route_continue
_combat_search_stop_continue:.long stop_done
.align 16
xmm_seed:.long 0x12345678,0x87654321,0x11223344,0xaabbccdd
mxcsr:.long 0x3f80
stage:.long 1
saved_sp:.long 0
flags:.long 0
iteration:.long 0
search_calls:.long 0
coarse_calls:.long 0
.globl callback_count,expected_kind
callback_count:.long 0
expected_kind:.long 0
message:.ascii "combat search ABI: all nine probes and fourteen callbacks passed\n"
.set message_size,.-message
.bss
.align 16
before_fp:.skip 512
after_fp:.skip 512
context:.skip 0x270
.section .note.GNU-stack,"",@progbits
