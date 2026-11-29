.section .text$z,"xr"
.globl _draw_tooltip
_draw_tooltip:
    pushfl
    pushal
    subl $0x50, %esp
    movl 0x78(%esp), %edi
    movl %edi, 0x10(%esp)
    movl 0x7c(%esp), %eax
    movl %eax, 0x2c(%esp)
    movl 0x80(%esp), %eax
    movl %eax, 0x30(%esp)
    movl 0x84(%esp), %esi
    movl %esi, 0x20(%esp)
    movl $0, 0x48(%esp)
    jmp *original_panel

.globl _tooltip_test_return
_tooltip_test_return:
    addl $0x50, %esp
    popal
    popfl
    ret

.section .rdata,"dr"
original_panel: .long 0x4dbbd6
