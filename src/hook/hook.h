#ifndef HLMOD_HOOK_H
#define HLMOD_HOOK_H
#include <windows.h>

/* IAT hook: in module `mod`, replace the import of dll!func by `repl`.
 * *orig receives the original target (only set when a patch was made).
 * Returns the number of slots patched (0 = module does not import it). */
int hl_iat_hook(HMODULE mod, const char *dll, const char *func, void *repl, void **orig);

/* Inline hook for hot-patchable functions only (they start with
 * "mov edi,edi" (8B FF) and have 5 bytes of padding before them, as most
 * x86 Windows system DLLs do): writes "jmp rel32" into the padding and
 * "jmp short -7" over the mov. *tramp = target+2 = call the original.
 * Returns 1 on success. UNTESTED against real targets until a Steam-vanilla
 * is available (see TODO in dllmain.c). x86 only. */
int hl_inline_hook(void *target, void *detour, void **tramp);

#endif
