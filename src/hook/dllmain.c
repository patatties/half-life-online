/* hlmod_hook.dll - injected into hl.exe by hlmod.exe.
 *
 * Phase 1 skeleton: logging, IAT hooks that neutralise input capture in test
 * mode (generic, no knowledge of hl.exe needed) and placeholders for the
 * hooks that need the Steam-vanilla to verify. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "hook.h"
#include "version.h"

static int g_test, g_no_input;
static wchar_t g_hldir[MAX_PATH], g_modroot[MAX_PATH], g_menu[MAX_PATH];
static volatile LONG g_neutralised;

/* ---- test mode: no capture of the real mouse / focus (AGENTS 8) ---- */
static BOOL WINAPI my_ClipCursor(const RECT *r) { (void)r; InterlockedIncrement(&g_neutralised); return TRUE; }
static BOOL WINAPI my_SetCursorPos(int x, int y) { (void)x; (void)y; InterlockedIncrement(&g_neutralised); return TRUE; }
static BOOL WINAPI my_SetForegroundWindow(HWND w) { (void)w; InterlockedIncrement(&g_neutralised); return TRUE; }

static void hook_module(HMODULE m)
{
    int n = 0;
    n += hl_iat_hook(m, "user32.dll", "ClipCursor", (void *)my_ClipCursor, NULL);
    n += hl_iat_hook(m, "user32.dll", "SetCursorPos", (void *)my_SetCursorPos, NULL);
    n += hl_iat_hook(m, "user32.dll", "SetForegroundWindow", (void *)my_SetForegroundWindow, NULL);
    if (n) {
        char name[MAX_PATH] = "?";
        GetModuleFileNameA(m, name, MAX_PATH);
        hl_log("hook: neutralised %d user32 import(s) in %s", n, name);
    }
    /* TODO(sdl2): SDL2.dll calls ClipCursor/SetCursorPos via user32 on Windows,
     * so this should cover relative-mouse mode too; verify on the Steam build
     * (plan fase 8 risk: SDL_SetRelativeMouseMode / SDL_SetWindowGrab). */
}

#define MAX_SEEN 512
static HMODULE g_seen[MAX_SEEN];
static int g_seen_n;

static DWORD WINAPI scan_thread(LPVOID arg)
{
    HMODULE self = (HMODULE)arg;
    for (;;) { /* until the process ends; modules (SDL2, hw.dll...) load late */
        HMODULE mods[MAX_SEEN];
        DWORD need = 0;
        unsigned i, j, n;
        if (EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) {
            n = need / sizeof(HMODULE);
            if (n > MAX_SEEN) n = MAX_SEEN;
            for (i = 0; i < n; i++) {
                int seen = 0;
                for (j = 0; j < (unsigned)g_seen_n; j++) if (g_seen[j] == mods[i]) { seen = 1; break; }
                if (seen || mods[i] == self) continue;
                if (g_seen_n < MAX_SEEN) g_seen[g_seen_n++] = mods[i];
                hook_module(mods[i]);
            }
        }
        Sleep(500);
    }
}

/* ---- placeholders: need the Steam-vanilla to verify (see docs/design.md) ----
 * TODO(steam-vanilla) VFS: hook CreateFileW/A, GetFileAttributes*, FindFirstFile*
 *   with hl_inline_hook (or IAT of filesystem_stdio.dll) and map
 *   <hldir>\hlmod\* via hl_vfs_rewrite(). Check first which API the Steam
 *   filesystem uses to open gamedir files, and that the engine does not
 *   canonicalise the path before our hook sees it.
 * TODO(fase 2) DPI: SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2) before
 *   SDL creates the window (only needed if hl.exe has no manifest for it).
 * TODO(fase 3) state redirect to My Games (saves\config\screenshots).
 * TODO(fase 5) Steam lobbies through the steam_api.dll that hl.exe loaded. */
static void install_placeholders(void)
{
    wchar_t probe[MAX_PATH];
    if (hl_vfs_rewrite(L"hlmod\\liblist.gam", g_hldir, g_modroot, g_menu, probe, MAX_PATH))
        hl_log("vfs: mapping ready (%s -> %s) but NOT installed yet", "<hl>\\hlmod", hl_u8(probe));
    hl_log("hook: file/registry/lobby hooks not installed in the skeleton");
}

static void get_env(const wchar_t *name, wchar_t *out, DWORD cap)
{
    if (GetEnvironmentVariableW(name, out, cap) == 0) out[0] = 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        wchar_t mygames[MAX_PATH], flag[8];
        DisableThreadLibraryCalls(inst);
        get_env(L"HLMOD_TEST", flag, 8);
        g_test = flag[0] == L'1';
        get_env(L"HLMOD_NO_INPUT_CAPTURE", flag, 8);
        g_no_input = flag[0] == L'1';
        get_env(L"HLMOD_HL_DIR", g_hldir, MAX_PATH);
        get_env(L"HLMOD_MOD_ROOT", g_modroot, MAX_PATH);
        get_env(L"HLMOD_MENU_FILE", g_menu, MAX_PATH);
        get_env(L"HLMOD_MYGAMES", mygames, MAX_PATH);
        if (!mygames[0]) hl_mygames_dir(mygames, g_test);
        hl_log_open(mygames, L"hook", 0);
        hl_log("hlmod_hook %s attached (test=%d no_input=%d)", HLMOD_VERSION_FULL, g_test, g_no_input);
        install_placeholders();
        if (g_test || g_no_input) {
            /* Scan on a thread: hooking from DllMain would run under the loader lock. */
            HANDLE t = CreateThread(NULL, 0, scan_thread, inst, 0, NULL);
            if (t) CloseHandle(t);
        }
    }
    return TRUE;
}
