#ifndef HLMOD_HOOK_H
#define HLMOD_HOOK_H
#include <windows.h>

/* IAT hook: in module `mod`, replace the import of dll!func by `repl`.
 * func can be an ordinal too: MAKEINTRESOURCEA(n).
 * *orig receives the original target (only set when a patch was made).
 * Returns the number of slots patched (0 = module does not import it). */
int hl_iat_hook(HMODULE mod, const char *dll, const char *func, void *repl, void **orig);

/* Inline hook for hot-patchable functions only (they start with
 * "mov edi,edi" (8B FF) and have 5 bytes of padding before them, as most
 * x86 Windows system DLLs do): writes "jmp rel32" into the padding and
 * "jmp short -7" over the mov. *tramp = target+2 = call the original.
 * Returns 1 on success. Untested against real targets; not used yet (the IAT
 * hooks cover fase 1). x86 only. */
int hl_inline_hook(void *target, void *detour, void **tramp);

int hl_inline_hook5(void *target, void *detour, void **tramp);
int hl_vfs_inline_reg(void);

/* vfs.c: file layer + registry redirect */
void hl_vfs_init(const wchar_t *hldir, const wchar_t *modroot, const wchar_t *menu,
                 const wchar_t *mygames, int test);
/* Installs the file + registry IAT hooks in one module; returns #slots patched. */
int hl_vfs_hook_module(HMODULE m);
/* 1 = the file layer is up and (in repack mode) the archive is open and active. */
int hl_vfs_serving(void);
/* Write guard for a module OUTSIDE the HL dir (Steam DLLs, ucrtbase): only writes
 * below the HL dir are redirected; test mode audits every write (logs\writes.log). */
int hl_vfs_guard_module(HMODULE m);
void *hl_vfs_override_proc(HMODULE mod, const char *name);

/* browser.c: serverbrowser.dll can be unloaded while its threads still wait for an answer from the internet. */
void hl_browser_init(void);
int hl_browser_hook(HMODULE m);   /* returns #slots patched; 0 for any other module */
void hl_browser_unload(HMODULE m); /* before FreeLibrary: ends the threads that still wait */

/* The video settings as the engine keeps them (ScreenWidth, ScreenHeight, ScreenWindowed in the profile hive). */
typedef struct { DWORD w, h, windowed; } hl_video;
/* 0 = not known, 1 = the engine is still busy with this mode (CrashInitializingVideoMode), 2 = the mode is up. */
int hl_vfs_video(hl_video *v);

/* Hooks hw.dll only (returns 0 for any other module). */

#endif
