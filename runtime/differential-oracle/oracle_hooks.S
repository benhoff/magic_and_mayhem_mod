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
