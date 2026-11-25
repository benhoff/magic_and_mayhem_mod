.intel_syntax noprefix
.text
.global original_gate
original_gate:
    sub esp, 0x2c
    push ebx
    push ebp
    push esi
    push edi
    mov ecx, [esp+0x40]
    mov ebx, [esp+0x48]
    /* Generated solely from the admitted original executable. Relative branches
       stay within this exact 64-byte slice and its declared success boundary. */
    .include "visibility-gate.inc"
    mov eax, 1
    pop edi
    pop esi
    pop ebp
    pop ebx
    add esp, 0x2c
    ret 0x1c

.global _start
_start:
    call fixture
    mov ebx, eax
    mov eax, 1
    int 0x80
.section .note.GNU-stack,"",@progbits
