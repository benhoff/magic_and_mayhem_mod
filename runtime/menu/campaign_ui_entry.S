/* Guarded substitutions in the pinned Realm draw and frame-period load.
 * Neither entry calls C or changes the caller's flags, stack or FP state. */
.text
.globl _campaign_ui_period_entry
_campaign_ui_period_entry:
    movl 0x6dbe95,%edi
    pushfl
    pushl %eax
    cmpl $50,%edi
    jne 2f
    cmpl $0,_campaign_ui_active
    je 2f
    cmpl $0x659408,0x6f34e0
    jne 2f
    movl %fs:0x24,%eax
    cmpl _campaign_ui_thread,%eax
    jne 2f
    movl $17,%edi
    incl _campaign_ui_phase
    cmpl $3,_campaign_ui_phase
    jb 3f
    movl $0,_campaign_ui_phase
    movl $16,%edi
3:  movl 0x6e8100,%eax
    cmpl $0,_campaign_ui_deadline
    jne 4f
    movl %eax,_campaign_ui_deadline
4:  addl %edi,_campaign_ui_deadline
    movl _campaign_ui_deadline,%edi
    subl %eax,%edi
    cmpl $34,%edi
    jg 5f
    cmpl $-34,%edi
    jl 5f
    testl %edi,%edi
    jns 2f
    movl $0,%edi
    jmp 2f
5:  addl $16,%eax
    movl %eax,_campaign_ui_deadline
    movl $16,%edi
2:  popl %eax
    popfl
    jmpl *_campaign_ui_period_return

.globl _campaign_ui_draw_entry
_campaign_ui_draw_entry:
    pushfl
    pushl %eax
    cmpl $0,_campaign_ui_extra
    je 1f
    movl %fs:0x24,%eax
    cmpl _campaign_ui_thread,%eax
    jne 1f
    popl %eax
    popfl
    jmpl *_campaign_ui_draw_return
1:  popl %eax
    popfl
    movl 0x8a1(%esi),%edx
    jmpl *_campaign_ui_draw_continue
