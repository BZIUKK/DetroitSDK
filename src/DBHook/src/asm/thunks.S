/* DBHook x64 hook thunks (GNU as, Intel syntax).
 *
 * These are the "detour" bodies for hooks whose continuation must run with the
 * *original* stack and register state:
 *
 *   - the mid-function task-advance site inside the frame dispatcher,
 *   - the GCP_SCRIPT_EVENT registrar (argument arity is not pinned), and
 *   - the native audio post wrapper (a function-entry hook with a float
 *     argument, so only the register arguments are saved).
 *
 * Each thunk saves the caller's volatile registers, calls a C observer, then
 * restores the registers and *jumps* to the MinHook trampoline. Because it
 * jumps rather than returns, the trampoline is entered with exactly the stack
 * the original code expects and resumes/replays the displaced instructions
 * seamlessly. Flags are not saved: the displaced instructions and the observer
 * call both define flags before anyone reads them.
 *
 * Stack alignment and shadow space (Windows x64: RSP % 16 == 0 immediately
 * before a call; the callee owns 32 bytes of shadow space above its return
 * address for spilling register arguments):
 *   - dbh_task_thunk is entered mid-function with RSP % 16 == 0 -> eight pushes
 *     keep it aligned;
 *   - dbh_audio_thunk and dbh_registrar_thunk are entered at a function entry
 *     (RSP % 16 == 8 after the call) -> four and seven pushes respectively
 *     restore alignment.
 * Each then allocates its observer shadow space (0x20, or 0x28 for audio, which
 * needs 8 bytes of padding after its four pushes) so the observer's shadow
 * space sits *below* the saved registers; otherwise the observer would be free
 * to overwrite them.
 *
 * The RVAs below are retail reference values. The runtime address is always
 * resolved from the version database; the demo build uses different RVAs with
 * byte-identical prologues.
 *
 * Alignment invariant (verified for retail and demo): dbh_task_thunk assumes
 * the dispatcher prologue leaves RSP % 16 == 0 at the `INC` site. A build whose
 * prologue differs (different pushes or `sub rsp` before the `INC`) breaks that
 * assumption and will corrupt the stack. Verify the prologue in the
 * disassembly before adding a build; see docs/contributing-builds.md.
 *
 * Unwind metadata: each thunk declares its frame with .seh_* directives, so an
 * exception propagating through a thunk unwinds to the dispatcher's caller
 * instead of being treated as a leaf frame. The C observers are allocation-free
 * and must not throw. The crash guard does not depend on this metadata: it
 * rewinds through its own rbp frame rather than the SEH unwinder.
 *
 * XMM: only the low 128 bits of xmm0-xmm5 are saved (SSE). No current hook site
 * has live AVX upper state; extend to vmovups ymm if a future site does.
 */

    .text
    .intel_syntax noprefix

/* xmm0-xmm5 are caller-saved, but the C observer is free to clobber them. The
 * task thunk hooks mid-function, where the dispatcher may have live xmm state,
 * and the entry thunks may receive floating-point arguments in them. Save all
 * six around the observer. The 96-byte block is a multiple of 16, so the
 * Windows x64 stack alignment is unchanged. */
.macro DBH_SAVE_XMM
    sub     rsp, 96
    movups  [rsp + 0x00], xmm0
    movups  [rsp + 0x10], xmm1
    movups  [rsp + 0x20], xmm2
    movups  [rsp + 0x30], xmm3
    movups  [rsp + 0x40], xmm4
    movups  [rsp + 0x50], xmm5
.endm

.macro DBH_RESTORE_XMM
    movups  xmm0, [rsp + 0x00]
    movups  xmm1, [rsp + 0x10]
    movups  xmm2, [rsp + 0x20]
    movups  xmm3, [rsp + 0x30]
    movups  xmm4, [rsp + 0x40]
    movups  xmm5, [rsp + 0x50]
    add     rsp, 96
.endm

/* Mid-function hook at RVA 0x5C41AF (the `INC dword ptr [RDI]` that advances
 * the dispatcher's current-task index). RDI holds the scheduler; [RDI] is the
 * task index before it is advanced. */
    .globl dbh_task_thunk
    .p2align 4
    .seh_proc dbh_task_thunk
dbh_task_thunk:
    DBH_SAVE_XMM
    .seh_stackalloc 96
    push    rax
    .seh_pushreg rax
    push    rcx
    .seh_pushreg rcx
    push    rdx
    .seh_pushreg rdx
    push    r8
    .seh_pushreg r8
    push    r9
    .seh_pushreg r9
    push    r10
    .seh_pushreg r10
    push    r11
    .seh_pushreg r11
    push    rsi                    /* eighth push: alignment (rsi is non-volatile) */
    .seh_pushreg rsi
    sub     rsp, 0x20              /* shadow space for the observer */
    .seh_stackalloc 0x20
    .seh_endprologue
    mov     ecx, dword ptr [rdi]   /* arg1: task index (pre-increment) */
    mov     rdx, rdi               /* arg2: scheduler */
    call    dbh_task_advance
    add     rsp, 0x20
    pop     rsi
    pop     r11
    pop     r10
    pop     r9
    pop     r8
    pop     rdx
    pop     rcx
    pop     rax
    DBH_RESTORE_XMM
    jmp     qword ptr [rip + g_task_trampoline]
    .seh_endproc

/* Function-entry hook on the native audio post wrapper (FUN_1406aeca0,
 * RVA 0x6AECA0). The signature has seven arguments:
 *
 *   rcx = engine object, edx = 32-bit ComSoundEvent hash, r8, r9,
 *   [rsp+0x28], [rsp+0x30], [rsp+0x38] (float)
 *
 * The C helper only needs the hash. The four register arguments are saved and
 * restored; the stack arguments are untouched because the original RSP is
 * restored before the jump. Returning 0 before the original is exactly the
 * verified inner +0x50 drop. */
    .globl dbh_audio_thunk
    .p2align 4
    .seh_proc dbh_audio_thunk
dbh_audio_thunk:
    DBH_SAVE_XMM
    .seh_stackalloc 96
    push    rcx
    .seh_pushreg rcx
    push    rdx
    .seh_pushreg rdx
    push    r8
    .seh_pushreg r8
    push    r9
    .seh_pushreg r9
    sub     rsp, 0x28              /* shadow space + alignment */
    .seh_stackalloc 0x28
    .seh_endprologue
    mov     ecx, edx               /* arg1: event hash */
    call    dbh_audio_on_post
    add     rsp, 0x28
    pop     r9
    pop     r8
    pop     rdx
    pop     rcx
    DBH_RESTORE_XMM
    test    al, al                 /* bool return is AL; upper EAX may be garbage */
    jne     .Laudio_drop
    jmp     qword ptr [rip + g_audio_trampoline]
.Laudio_drop:
    xor     eax, eax
    ret
    .seh_endproc

/* Function-entry hook on the GCP_SCRIPT_EVENT registrar (RVA 0x45E8A0). */
    .globl dbh_registrar_thunk
    .p2align 4
    .seh_proc dbh_registrar_thunk
dbh_registrar_thunk:
    DBH_SAVE_XMM
    .seh_stackalloc 96
    push    rax
    .seh_pushreg rax
    push    rcx
    .seh_pushreg rcx
    push    rdx
    .seh_pushreg rdx
    push    r8
    .seh_pushreg r8
    push    r9
    .seh_pushreg r9
    push    r10
    .seh_pushreg r10
    push    r11
    .seh_pushreg r11
    sub     rsp, 0x20              /* shadow space for the observer */
    .seh_stackalloc 0x20
    .seh_endprologue
    call    dbh_script_system_ready
    add     rsp, 0x20
    pop     r11
    pop     r10
    pop     r9
    pop     r8
    pop     rdx
    pop     rcx
    pop     rax
    DBH_RESTORE_XMM
    jmp     qword ptr [rip + g_registrar_trampoline]
    .seh_endproc
