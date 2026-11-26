.text
.macro seed
 movl $0x11223344,%eax
 movl $0x22334455,%ebx
 movl $context,%esi
 movl $0x44556677,%edi
 movl $0x55667788,%ebp
 movl $manager,%ecx
 xorl %edx,%edx
 pushl $0x447
 popfl
.endm
.macro flags expected
 movl observed_flags,%eax
 andl $0xcd5,%eax
 cmpl $\expected,%eax
 jne failed
.endm
.globl _start
_start:
 movl $90,%eax
 movl $mapping,%ebx
 int $0x80
 cmpl $0x600000,%eax
 jne failed
 movl $1,manager+0x34
 movl $77,0x6df180
 movl $88,0x6cb942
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
 movl %esp,saved_sp
 movl $2,expected_kind
 seed
 jmp _combat_live_birth
birth_done:
 pushfl
 popl observed_flags
 cmpl $77,%ecx
 jne failed
 cmpl $0x11223344,%eax
 jne failed
 cmpl $context,%esi
 jne failed
 flags 0x445
 call verify_fp
 movl $2,stage
 movl $4,expected_kind
 seed
 pushl $3
 call _combat_live_target
target_done:
 cmpl saved_sp,%esp
 jne failed
 call verify_fp
 movl $3,stage
 pushl $9
 pushl $duplicate_done
 pushl $0x23
 pushl $0x34
 pushl $0x45
 seed
 jmp _combat_live_duplicate
duplicate_continue:
 cmpl $1,%eax
 jne failed
 cmpl $0x34,%esi
 jne failed
 cmpl $0x45,%edi
 jne failed
 popl %ebx
 ret $4
duplicate_done:
 cmpl $0x23,%ebx
 jne failed
 cmpl saved_sp,%esp
 jne failed
 call verify_fp
 movl $4,stage
 movl $5,expected_kind
 seed
 jmp _combat_live_move_active
move_active_done:
 pushfl
 popl observed_flags
 cmpl $1,context+0xb6f
 jne failed
 flags 0x445
 call verify_fp
 movl $5,stage
 seed
 jmp _combat_live_move_still
move_still_done:
 pushfl
 popl observed_flags
 cmpl $0x55667788,context+0x96f
 jne failed
 flags 0x445
 call verify_fp
 movl $6,stage
 movl $6,expected_kind
 seed
 jmp _combat_live_coordinate
coordinate_done:
 pushfl
 popl observed_flags
 cmpl $88,%eax
 jne failed
 flags 0x445
 call verify_fp
 movl $7,stage
 movl $3,expected_kind
 seed
 jmp _combat_live_submit
submit_done:
 pushfl
 popl observed_flags
 cmpl $1,%eax
 jne failed
 flags 0x400
 call verify_fp
 movl $8,stage
 movl $8,expected_kind
 seed
 jmp _combat_live_death
death_done:
 pushfl
 popl observed_flags
 cmpl $manager,%esi
 jne failed
 testl %ebx,%ebx
 jne failed
 cmpl $context,(%esp)
 jne failed
 cmpl $0x22334455,4(%esp)
 jne failed
 addl $8,%esp
 movl observed_flags,%eax
 andl $0xcd5,%eax
 cmpl $0x444,%eax
 jne failed
 cmpl saved_sp,%esp
 jne failed
 call verify_fp
 cmpl $8,callback_count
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
mock_target:
 cmpl $target_done,(%esp)
 jne failed
 cmpl $3,4(%esp)
 jne failed
 cmpl $context,%esi
 jne failed
 cmpl $0x44556677,%edi
 jne failed
 call verify_fp
 ret $4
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
.globl _combat_live_birth_continue,_combat_live_target_continue,_combat_live_duplicate_continue
.globl _combat_live_move_active_continue,_combat_live_move_still_continue,_combat_live_coordinate_continue
.globl _combat_live_submit_continue,_combat_live_death_continue
_combat_live_birth_continue:.long birth_done
_combat_live_target_continue:.long mock_target
_combat_live_duplicate_continue:.long duplicate_continue
_combat_live_move_active_continue:.long move_active_done
_combat_live_move_still_continue:.long move_still_done
_combat_live_coordinate_continue:.long coordinate_done
_combat_live_submit_continue:.long submit_done
_combat_live_death_continue:.long death_done
mapping:.long 0x600000,0x100000,3,0x100022,-1,0
.align 16
xmm_seed:.long 0x12345678,0x87654321,0x11223344,0xaabbccdd
mxcsr:.long 0x3f80
stage:.long 1
saved_sp:.long 0
observed_flags:.long 0
.globl callback_count,expected_kind
callback_count:.long 0
expected_kind:.long 0
message:.ascii "combat live ABI: eight probes and callbacks passed\n"
.set message_size,.-message
.bss
.align 16
before_fp:.skip 512
after_fp:.skip 512
context:.skip 0xe4b
manager:.skip 0x38
.section .note.GNU-stack,"",@progbits
