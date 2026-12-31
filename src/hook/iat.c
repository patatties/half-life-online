#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include "hook.h"

int hl_iat_hook(HMODULE mod, const char *dll, const char *func, void *repl, void **orig)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dd;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    int patched = 0;

    if (!mod || dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return 0;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dd->VirtualAddress); imp->Name; imp++) {
        IMAGE_THUNK_DATA *oft, *ft;
        if (_stricmp((const char *)(base + imp->Name), dll) != 0) continue;
        if (!imp->OriginalFirstThunk) continue; /* bound-only import: names unavailable */
        oft = (IMAGE_THUNK_DATA *)(base + imp->OriginalFirstThunk);
        ft = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (; oft->u1.AddressOfData; oft++, ft++) {
            IMAGE_IMPORT_BY_NAME *ibn;
            DWORD old;
            if (IMAGE_SNAP_BY_ORDINAL(oft->u1.Ordinal)) {
                if (!IS_INTRESOURCE(func) || IMAGE_ORDINAL(oft->u1.Ordinal) != (ULONG_PTR)func) continue;
            } else {
                if (IS_INTRESOURCE(func)) continue;
                ibn = (IMAGE_IMPORT_BY_NAME *)(base + oft->u1.AddressOfData);
                if (strcmp((const char *)ibn->Name, func) != 0) continue;
            }
            if (!VirtualProtect(&ft->u1.Function, sizeof(void *), PAGE_READWRITE, &old)) continue;
            if ((void *)ft->u1.Function != repl) {
                if (orig && !*orig) *orig = (void *)ft->u1.Function;
                ft->u1.Function = (ULONG_PTR)repl;
                patched++;
            }
            VirtualProtect(&ft->u1.Function, sizeof(void *), old, &old);
        }
    }
    return patched;
}

int hl_inline_hook(void *target, void *detour, void **tramp)
{
#ifdef _M_IX86
    BYTE *t = (BYTE *)target;
    BYTE *pad = t - 5;
    DWORD old;
    static const BYTE padding_int3[5] = { 0xCC, 0xCC, 0xCC, 0xCC, 0xCC };
    static const BYTE padding_nop[5] = { 0x90, 0x90, 0x90, 0x90, 0x90 };
    if (t[0] != 0x8B || t[1] != 0xFF) return 0;
    if (memcmp(pad, padding_int3, 5) != 0 && memcmp(pad, padding_nop, 5) != 0) return 0;
    if (!VirtualProtect(pad, 7, PAGE_EXECUTE_READWRITE, &old)) return 0;
    pad[0] = 0xE9;
    *(LONG *)(pad + 1) = (LONG)((BYTE *)detour - (pad + 5));
    t[0] = 0xEB; /* jmp short -7 -> the jmp rel32 in the padding */
    t[1] = 0xF9;
    VirtualProtect(pad, 7, old, &old);
    FlushInstructionCache(GetCurrentProcess(), pad, 7);
    if (tramp) *tramp = t + 2;
    return 1;
#else
    (void)target; (void)detour; (void)tramp;
    return 0;
#endif
}

/* 5-byte inline hook for Windows API thunks that start with
 * 8B FF 55 8B EC (mov edi,edi; push ebp; mov ebp,esp). The rest of the thunk
 * (pop ebp; jmp [iat]) keeps working: the trampoline runs those 5 bytes and
 * jumps back. Used for the registry APIs so the engine's hw.dll blob (loaded
 * by hand by hl.exe, so there is no IAT to patch) is covered too. */
int hl_inline_hook5(void *target, void *detour, void **tramp)
{
#ifdef _M_IX86
    static const unsigned char pat[5] = { 0x8B, 0xFF, 0x55, 0x8B, 0xEC };
    unsigned char *t = (unsigned char *)target, *tr;
    DWORD old;
    if (!t || memcmp(t, pat, 5) != 0) return 0;
    tr = (unsigned char *)VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tr) return 0;
    memcpy(tr, t, 5);
    tr[5] = 0xE9;
    *(LONG *)(tr + 6) = (LONG)((t + 5) - (tr + 10));
    if (!VirtualProtect(t, 5, PAGE_EXECUTE_READWRITE, &old)) { VirtualFree(tr, 0, MEM_RELEASE); return 0; }
    t[0] = 0xE9;
    *(LONG *)(t + 1) = (LONG)((unsigned char *)detour - (t + 5));
    VirtualProtect(t, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), t, 5);
    *tramp = tr;
    return 1;
#else
    (void)target; (void)detour; (void)tramp;
    return 0;
#endif
}
