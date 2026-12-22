.intel_syntax noprefix
.text

/* Each passive detour saves EFLAGS + all 8 GPRs (36 bytes total),
 * passes (ecx=this, esp_at_entry=&retaddr) to the C recorder,
 * restores all registers and EFLAGS untouched, and jumps to the
 * trampoline holding the exact verified original prologue bytes.
 */

.macro ORACLE_STUB name, c_handler, tramp_sym
.globl _\name
_\name:
    pushfd
    pushad
    lea eax, [esp + 36]       /* pointer to original ESP (return addr, arg0, arg1...) */
    push eax
    push ecx                  /* original ECX (this pointer for __thiscall) */
    call _\c_handler
    add esp, 8
    popad
    popfd
    jmp dword ptr [_\tramp_sym]
.endm

ORACLE_STUB oracle_stub_world_update,      oracle_on_world_update,      g_tramp_world_update
ORACLE_STUB oracle_stub_effect_set_type,   oracle_on_effect_set_type,   g_tramp_effect_set_type
ORACLE_STUB oracle_stub_play_sound_2d,     oracle_on_play_sound_2d,     g_tramp_play_sound_2d
ORACLE_STUB oracle_stub_play_spell_sound,  oracle_on_play_spell_sound,  g_tramp_play_spell_sound
ORACLE_STUB oracle_stub_play_sound_3d,     oracle_on_play_sound_3d,     g_tramp_play_sound_3d
ORACLE_STUB oracle_stub_anim_start_seq,    oracle_on_anim_start_seq,    g_tramp_anim_start_seq
ORACLE_STUB oracle_stub_prng_seed,         oracle_on_prng_seed,         g_tramp_prng_seed

/* Post-call stub for R250::Next (0x0054e200, __thiscall, 0 stack args, returns EAX).
 * Calls the trampoline first so we capture the exact returned 32-bit PRNG word,
 * then records (this_ptr, caller_va, result) without clobbering registers or EFLAGS.
 */
.globl _oracle_stub_prng_next
_oracle_stub_prng_next:
    push ecx
    call dword ptr [_g_tramp_prng_next]
    pushfd
    pushad
    push eax
    mov edx, [esp + 44]       /* caller return address */
    push edx
    mov edx, [esp + 44]       /* saved ECX (R250* this) */
    push edx
    call _oracle_on_prng_draw
    add esp, 12
    popad
    popfd
    lea esp, [esp + 4]        /* discard saved ECX without touching EFLAGS */
    ret
