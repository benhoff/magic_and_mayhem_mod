#ifdef _WIN32
#define C(n) _##n
#else
#define C(n) n
#endif
.text
.macro map name,kind
.globl \name
\name:
    pushfl
    pushal
    movl %esp,%ebx
    subl $527,%esp
    andl $-16,%esp
    fxsave (%esp)
    cld
    subl $8,%esp
    pushl $\kind
    pushl %ebx
    call C(mnm_map_route)
    addl $16,%esp
    testl %eax,%eax
    jz 1f
.if \kind >= 3
    cmpl $2,%eax
    je 2f
.endif
    fxrstor (%esp)
    movl %ebx,%esp
    popal
    popfl
.if \kind == 0
    /* The original post-Lock splice precedes these three saved registers.
     * Its unchanged Unlock tail expects the matching stack and locals. */
    pushl %ebx
    pushl %ebp
    pushl %edi
.elseif \kind == 1
    /* Both original cell paths pop these before completing their WORD stores.
     * The native kernel completed every store; retain the original RET16. */
    popl %edi
    popl %esi
    popl %ebp
    popl %ebx
.endif
    jmp *C(mnm_map_resume)+4*\kind
1:  fxrstor (%esp)
    movl %ebx,%esp
    popal
    popfl
    jmp *C(mnm_map_original)+4*\kind
.if \kind >= 3
2:  fxrstor (%esp)
    movl %ebx,%esp
    popal
    popfl
    jmp *C(mnm_map_camera_done)+4*(\kind-3)
.endif
.endm
map C(mnm_map_terrain_enter),0
map C(mnm_map_cell_enter),1
map C(mnm_map_creature_enter),2
map C(mnm_map_camera0_enter),3
map C(mnm_map_camera1_enter),4
map C(mnm_map_camera2_enter),5
map C(mnm_map_camera3_enter),6

#ifndef MNM_MINIMAP_WRITER_SELFTEST
/* Count each resource rebuild, even if the next allocation reuses its base. */
.globl C(mnm_map_background_enter)
C(mnm_map_background_enter):
    lock incl C(mnm_map_background_epoch)
    subl $0x84,%esp
    jmp *C(mnm_map_background_resume)

/* Bind the original outer update without depending on return addresses
 * replaced by the independent producer observer. */
.globl C(mnm_map_composition_enter)
C(mnm_map_composition_enter):
    pushfl
    pushal
    leal -0x21(%esi),%eax
    pushl %eax
    call C(mnm_map_composition_begin)
    addl $4,%esp
    popal
    popfl
    movl 0xa4(%esi),%eax
    jmp *C(mnm_map_composition_start)

/* Compare the selected passes before other original UI can cover them. */
.globl C(mnm_map_composition_compare_end)
C(mnm_map_composition_compare_end):
    pushfl
    pushal
    movl %esp,%ebx
    subl $528,%esp
    andl $-16,%esp
    fxsave (%esp)
    cld
    call C(mnm_map_composition_compared)
    fxrstor (%esp)
    movl %ebx,%esp
    popal
    popfl
    cmpl %ebp,0x61e6(%esi)
    jmp *C(mnm_map_composition_compare_resume)

/* Skip the creature walk after updating its two original grid fields. */
.globl C(mnm_map_composition_creatures)
C(mnm_map_composition_creatures):
    pushfl
    pushal
    pushl %ecx
    call C(mnm_map_creatures_composed)
    addl $4,%esp
    testl %eax,%eax
    jz 1f
    popal
    popfl
    jmp *C(mnm_map_creatures_resume)
1:  popal
    popfl
    pushl C(mnm_map_creatures_resume)
    jmp *C(mnm_map_creatures_original)

/* Skip the entire ping walk and rejoin its original phase advance. */
.globl C(mnm_map_composition_pings)
C(mnm_map_composition_pings):
    pushfl
    pushal
    pushl %ebx
    call C(mnm_map_pings_composed)
    addl $4,%esp
    testl %eax,%eax
    jz 1f
    popal
    popfl
    jmp *C(mnm_map_pings_done)
1:  popal
    popfl
    movl 0x6596(%esi),%edi
    jmp *C(mnm_map_pings_resume)

/* Retire the composed batch before the original owned UI Unlock. */
.globl C(mnm_map_composition_end)
C(mnm_map_composition_end):
    pushfl
    pushal
    call C(mnm_map_composition_clear)
    popal
    popfl
    movl 0x6a49e4,%eax
    movl 0xbe(%esi),%edx
    jmp *C(mnm_map_composition_resume)
#endif

/* Preserve integer, SSE and x87 state, including nonempty x87 stacks. The
 * supplementary legacy x87 image avoids dependency on a provider's TOP state. */
.macro scalar name,index,b0,b1,b2,b3
.globl \name
\name:
 pushfl
 pushal
 movl %esp,%ebx
 subl $639,%esp
 andl $-16,%esp
 fxsave (%esp)
 /* A pending unmasked x87 exception must remain pending. Keep the original
  * WORD instruction without any waiting x87 operation or provider call. */
 movzwl (%esp),%eax
 notl %eax
 andw 2(%esp),%ax
 testl $63,%eax
 jnz 1f
 fnsave 512(%esp)
 cld
 subl $8,%esp
 pushl $\index
 pushl %ebx
 call C(mnm_map_scalar_store)
 addl $16,%esp
 fxrstor (%esp)
 frstor 512(%esp)
 movl %ebx,%esp
 popal
 popfl
 ret
1:
 movl %ebx,%esp
 popal
 popfl
 .byte \b0,\b1,\b2,\b3
 ret
.endm
scalar C(mnm_scalar_0),0,0x66,0x89,0x14,0x68
scalar C(mnm_scalar_1),1,0x66,0x89,0x14,0x68
scalar C(mnm_scalar_2),2,0x66,0x89,0x14,0x58
scalar C(mnm_scalar_3),3,0x66,0x89,0x1c,0x42
scalar C(mnm_scalar_4),4,0x66,0x89,0x04,0x2a
scalar C(mnm_scalar_5),5,0x66,0x89,0x04,0x1a
scalar C(mnm_scalar_6),6,0x66,0x89,0x2c,0x1a
scalar C(mnm_scalar_7),7,0x66,0x89,0x1c,0x02
scalar C(mnm_scalar_8),8,0x66,0x89,0x14,0x28
scalar C(mnm_scalar_9),9,0x66,0x89,0x1c,0x10
scalar C(mnm_scalar_10),10,0x66,0x89,0x2c,0x1a
scalar C(mnm_scalar_11),11,0x66,0x89,0x04,0x1a
#ifndef _WIN32
.section .note.GNU-stack,"",@progbits
#endif
