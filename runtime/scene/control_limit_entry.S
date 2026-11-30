.text
.macro enter callback
    pushfl
    pushal
    movl %esp, %ebx
    subl $527, %esp
    andl $-16, %esp
    fxsave (%esp)
    cld
    movl %esp, %eax
    subl $8, %esp
    pushl %eax
    pushl %ebx
    call _\callback
    addl $16, %esp
.endm

.macro leave
    fxrstor (%esp)
    movl %ebx, %esp
    popal
    popfl
.endm

.globl _control_limit_bitmap_entry
_control_limit_bitmap_entry:
    enter control_limit_bitmap
    testl %eax, %eax
    jz 1f
    movl %eax, 28(%ebx)
    leave
    leal 8(%esp), %esp
    jmp *locked_address
1:
    leave
    jmp *bitmap_address

.globl _control_limit_layout_entry
_control_limit_layout_entry:
    enter control_limit_layout
    testl %eax, %eax
    jz 1f
    leave
    ret $28
1:
    leave
    jmp *layout_address

.globl _control_limit_glyph_entry
_control_limit_glyph_entry:
    pushfl
    cmpl $0, _control_limit_glyph_scope
    jne 2f
    popfl
    jmp *glyph_address
2:
    popfl
    enter control_limit_plan_glyph
    testl %eax, %eax
    jz 1f
    leave
    ret $16
1:
    leave
    jmp *glyph_address

.globl _control_limit_unlock_return
_control_limit_unlock_return:
    enter control_limit_unlocked
    leave
    popl %edi
    popl %esi
    popl %ebx
    addl $0x30, %esp
    ret

.globl _control_limit_copy_entry
_control_limit_copy_entry:
    enter control_limit_copy
    leave
    jmp *copy_address

.globl _control_limit_copy_result
_control_limit_copy_result:
    enter control_limit_copied
    leave
    movl %eax, %esi
    testl %esi, %esi
    jz 1f
    jmp *copy_error
1:
    jmp *copy_success

.globl _hud_tooltip_panel_entry
_hud_tooltip_panel_entry:
    enter hud_tooltip_panel
    testl %eax, %eax
    jz 1f
    cmpl $2, %eax
    je 2f
    leave
    jmp *tooltip_text
1:
    leave
    movl 0x6e2108, %ecx
    jmp *tooltip_legacy
2:
    leave
    jmp *tooltip_unlock

.globl _hud_tooltip_compare_entry
_hud_tooltip_compare_entry:
    enter hud_tooltip_compare
    leave
    movl 0x128(%edi), %eax
    jmp *tooltip_compare_return

.globl _hud_portrait_entry
_hud_portrait_entry:
    enter hud_portrait
    testl %eax, %eax
    jz 1f
    leave
    # Match the flags from the original final caller's argument discard.
    leal -12(%esp), %eax
    addl $12, %eax
    movl $0, %eax
    jmp *portrait_finish
1:
    leave
    movl 0x6593e8, %ecx
    jmp *portrait_legacy

.globl _hud_portrait_compare_entry
_hud_portrait_compare_entry:
    enter hud_portrait_compare
    leave
    jmp *portrait_finish

.globl _hud_spell_slot_entry
_hud_spell_slot_entry:
    enter hud_spell_slot
    testl %eax,%eax
    jz 1f
    cmpl $2,%eax
    je 3f
    leave
    jmp *spell_slot_finish
1:
    leave
    cmpl $2,0x3d(%ebp)
    jne 2f
    jmp *spell_slot_darkened
2:
    jmp *spell_slot_legacy
3:
    leave
    jmp *spell_gray_finish

.globl _hud_spell_slot_compare_entry
_hud_spell_slot_compare_entry:
    enter hud_combat_compare
    leave
    movl 0x31(%ebp),%ebp
    movl 0x18(%esp),%edx
    jmp *spell_slot_continue

.globl _hud_spell_gray_compare_entry
_hud_spell_gray_compare_entry:
    enter hud_combat_compare
    leave
    movl 0x31(%ebp),%ebp
    movl 0x18(%esp),%ecx
    jmp *spell_gray_continue

.globl _hud_health_delta_entry
_hud_health_delta_entry:
    enter hud_health_delta
    testl %eax,%eax
    jz 1f
    leave
    jmp *health_delta_finish
1:
    leave
    movl $80,%edx
    jmp *health_delta_legacy

.globl _hud_health_full_entry
_hud_health_full_entry:
    enter hud_health_full
    testl %eax,%eax
    jz 1f
    leave
    jmp *health_full_finish
1:
    leave
    movl $161,0x10(%esp)
    jmp *health_full_legacy

.globl _hud_health_delta_compare_entry
_hud_health_delta_compare_entry:
    enter hud_combat_compare
    leave
    movl %edi,0xc7(%esi)
    jmp *health_delta_continue

.globl _hud_health_full_compare_entry
_hud_health_full_compare_entry:
    enter hud_combat_compare
    leave
    movl %edi,%ecx
    movl $0,0xdb(%edi)
    jmp *health_full_continue

.globl _hud_mana_entry
_hud_mana_entry:
    enter hud_mana
    testl %eax,%eax
    jz 1f
    leave
    jmp *mana_finish
1:
    leave
    movl 0xdb(%esi),%ebx
    jmp *mana_legacy

.globl _hud_mana_compare_entry
_hud_mana_compare_entry:
    enter hud_combat_compare
    leave
    movl 0x6a4646,%eax
    jmp *mana_continue

.section .rdata,"dr"
spell_slot_legacy: .long 0x4d43fe
spell_slot_darkened: .long 0x4d438e
spell_slot_finish: .long 0x4d468b
spell_slot_continue: .long 0x4d4692
spell_gray_finish: .long 0x4d43e2
spell_gray_continue: .long 0x4d43e9
health_delta_legacy: .long 0x4d3a5b
health_delta_finish: .long 0x4d3af1
health_delta_continue: .long 0x4d3af7
health_full_legacy: .long 0x4d3b85
health_full_finish: .long 0x4d3c20
health_full_continue: .long 0x4d3c2c
mana_legacy: .long 0x4d2f5f
mana_finish: .long 0x4d30a9
mana_continue: .long 0x4d30ae
bitmap_address: .long 0x58d1a0
locked_address: .long 0x4de709
layout_address: .long 0x4a5ce0
glyph_address: .long 0x581ec0
copy_address: .long 0x58c140
copy_success: .long 0x58c354
copy_error: .long 0x58c283
tooltip_text: .long 0x4dc06c
tooltip_legacy: .long 0x4dbbdc
tooltip_unlock: .long 0x4dc087
tooltip_compare_return: .long 0x4dc08d
portrait_finish: .long 0x4d3e98
portrait_legacy: .long 0x4d3d15

.text
.globl _hud_card_pcx_entry
_hud_card_pcx_entry:
    enter hud_card_pcx
    testl %eax, %eax
    jz 1f
    movl %eax, 28(%ebx)
    leave
    leal 8(%esp), %esp
    jmp *card_after_lock
1:
    leave
    jmp *card_pcx_original

.globl _hud_card_fill_entry
_hud_card_fill_entry:
    enter hud_card_fill
    testl %eax, %eax
    jz 1f
    movl %eax, 28(%ebx)
    leave
    leal 8(%esp), %esp
    jmp *card_after_lock
1:
    leave
    jmp *card_fill_original

.globl _hud_card_labels_entry
_hud_card_labels_entry:
    enter hud_card_labels
    testl %eax, %eax
    jz 1f
    leave
    # Rejoin after the captured labels and message. EDI carries the advance.
    movl $20, 0x24(%esp)
    movl $48, 0x28(%esp)
    popl %ebx
    jmp *card_after_labels
1:
    leave
    leal 0xdf(%esi), %edx
    jmp *card_labels_original

.globl _hud_card_wash_entry
_hud_card_wash_entry:
    enter hud_card_wash
    testl %eax, %eax
    jz 1f
    leave
    ret $4
1:
    leave
    jmp *card_wash_original

.globl _hud_card_finish_entry
_hud_card_finish_entry:
    enter hud_card_finish
    leave
    popl %edi
    popl %esi
    popl %ebp
    addl $0x34, %esp
    ret

.p2align 2
card_after_lock: .long 0x4dcb02
card_fill_original: .long 0x58bc10
card_after_labels: .long 0x4dcc92
card_labels_original: .long 0x4dcb64
card_pcx_original: .long 0x54b2d0
card_wash_original: .long 0x58e2c0
