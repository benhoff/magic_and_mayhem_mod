#ifdef _WIN32
#define C(n) _##n
#else
#define C(n) n
#endif
.text
.globl C(mnm_pixel_probe)
C(mnm_pixel_probe):
    pushfl
    pushal
    movl %esp,C(pixel_saved_sp)
    fxsave C(pixel_host_fx)
    fnsave C(pixel_host_x87)
    fxrstor C(pixel_seed_fx)
    frstor C(pixel_seed_x87)
    cmpl $0,C(pixel_pending)
    je 6f
    fldcw C(pixel_unmasked_cw)
6:
    cmpl $0,C(pixel_seed_stack)
    je 4f
    movl $-128,%ecx
5:  movl $0,-16(%esp,%ecx)
    addl $4,%ecx
    jne 5b
4:
    movl $0xa1a2a3a4,%eax
    movl $0xb1b2b3b4,%ebx
    movl $0xd1d2d3d4,%edx
    movl $0xe1e2e3e4,%ebp
    movl $0x51525354,%esi
    movl $0x71727374,%edi
    movl C(pixel_object),%ecx
    cmpl $4,C(pixel_argc)
    jb 0f
    pushl C(pixel_args)+12
0:
    cmpl $3,C(pixel_argc)
    jb 1f
    pushl C(pixel_args)+8
1:  cmpl $2,C(pixel_argc)
    jb 2f
    pushl C(pixel_args)+4
2:  cmpl $1,C(pixel_argc)
    jb 3f
    pushl C(pixel_args)
3:  pushl C(pixel_seed_flags)
    popfl
    call *C(pixel_function)
    movl %eax,C(pixel_gpr)
    movl %ecx,C(pixel_gpr)+4
    movl %edx,C(pixel_gpr)+8
    movl %ebx,C(pixel_gpr)+12
    movl %esp,C(pixel_gpr)+16
    movl %ebp,C(pixel_gpr)+20
    movl %esi,C(pixel_gpr)+24
    movl %edi,C(pixel_gpr)+28
    pushfl
    popl C(pixel_after_flags)
    fxsave C(pixel_after_fx)
    cld
    fxrstor C(pixel_host_fx)
    frstor C(pixel_host_x87)
    movl C(pixel_saved_sp),%esp
    popal
    popfl
    ret
