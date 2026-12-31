/* hlmod_hook.dll - injected into hl.exe by hlmod.exe (suspended process).
 *
 * - DllMain hooks LoadLibrary* in hl.exe's own IAT (hl.exe loads
 *   filesystem_stdio.dll and hw.dll with LoadLibraryA). Every module that gets
 *   loaded from the Half-Life dir is then hooked right after LoadLibrary
 *   returns, before the engine calls into it: file layer + registry (vfs.c),
 *   and in test mode the input/focus/audio guards below. A slow scan thread
 *   catches modules loaded some other way.
 * - Modules under the HL dir (plus the main exe) get the full file layer.
 *   Steam DLLs outside it and ucrtbase only get a write guard (no write may
 *   reach the HL dir; fase 3); the rest of Windows is never touched. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "hook.h"
#include "vfsarc.h"
#include "version.h"

static int g_test, g_no_input, g_mute;
static wchar_t g_hldir[MAX_PATH], g_modroot[MAX_PATH], g_menu[MAX_PATH], g_mygames[MAX_PATH];
static volatile LONG g_blocked;
static HMODULE g_self;

static void blocked(const char *what)
{
    LONG n = InterlockedIncrement(&g_blocked);
    if (n <= 40) hl_log("guard: blocked %s", what);
}

/* ---- test mode: no capture of the real mouse/keyboard, no focus stealing (AGENTS 8) ---- */

static BOOL (WINAPI *o_ShowWindow)(HWND, int);
static BOOL (WINAPI *o_SetWindowPos)(HWND, HWND, int, int, int, int, UINT);

static BOOL WINAPI my_ClipCursor(const RECT *r) { if (r) blocked("ClipCursor"); return TRUE; }
/* Virtual cursor: SetCursorPos only moves our copy and GetCursorPos returns it,
 * so the game sees no mouse movement (no view drift) and never moves the real cursor. */
static volatile LONG g_vcur_set, g_vcur_x, g_vcur_y;
static BOOL WINAPI my_SetCursorPos(int x, int y)
{
    InterlockedExchange(&g_vcur_x, x);
    InterlockedExchange(&g_vcur_y, y);
    InterlockedExchange(&g_vcur_set, 1);
    blocked("SetCursorPos");
    return TRUE;
}
static BOOL WINAPI my_GetCursorPos(LPPOINT p)
{
    if (!p) return FALSE;
    if (!g_vcur_set) return GetCursorPos(p);
    p->x = g_vcur_x;
    p->y = g_vcur_y;
    return TRUE;
}
/* Never change system-wide settings (mouse acceleration etc.) from a test run. */
static BOOL WINAPI my_SystemParametersInfoA(UINT a, UINT u, PVOID pv, UINT w)
{
    if (a == SPI_SETMOUSE || a == SPI_SETMOUSESPEED || a == SPI_SETMOUSESONAR || a == SPI_SETMOUSETRAILS ||
        a == SPI_SETCURSORS || a == SPI_SETMOUSEBUTTONSWAP) {
        blocked("SystemParametersInfoA(SPI_SET mouse)");
        return TRUE;
    }
    return SystemParametersInfoA(a, u, pv, w);
}
static BOOL WINAPI my_SetForegroundWindow(HWND w) { (void)w; blocked("SetForegroundWindow"); return TRUE; }
static HWND WINAPI my_SetActiveWindow(HWND w) { (void)w; blocked("SetActiveWindow"); return GetActiveWindow(); }
static HWND WINAPI my_SetFocus(HWND w) { (void)w; blocked("SetFocus"); return GetFocus(); }
static HWND WINAPI my_SetCapture(HWND w) { (void)w; blocked("SetCapture"); return NULL; }
static BOOL WINAPI my_RegisterRawInputDevices(PCRAWINPUTDEVICE d, UINT n, UINT sz)
{
    (void)d; (void)n; (void)sz;
    blocked("RegisterRawInputDevices");
    return TRUE;
}
static HHOOK WINAPI my_SetWindowsHookExW(int id, HOOKPROC p, HINSTANCE m, DWORD tid)
{
    static HHOOK (WINAPI *o)(int, HOOKPROC, HINSTANCE, DWORD);
    if (id == WH_KEYBOARD_LL || id == WH_MOUSE_LL) {
        blocked("SetWindowsHookEx(low-level input)");
        SetLastError(ERROR_ACCESS_DENIED);
        return NULL;
    }
    if (!o) o = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowsHookExW");
    return o(id, p, m, tid);
}
/* Show without activating and keep the test window behind the user's windows. */
static BOOL WINAPI my_ShowWindow(HWND w, int cmd)
{
    BOOL r;
    int c = cmd;
    if (c == SW_SHOWNORMAL || c == SW_RESTORE || c == SW_SHOWDEFAULT) c = SW_SHOWNOACTIVATE;
    else if (c == SW_SHOW || c == SW_SHOWMAXIMIZED) c = SW_SHOWNA;
    else if (c == SW_MINIMIZE) c = SW_SHOWMINNOACTIVE;
    r = o_ShowWindow(w, c);
    if (c == SW_SHOWNA || c == SW_SHOWNOACTIVATE)
        o_SetWindowPos(w, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    return r;
}
static BOOL WINAPI my_SetWindowPos(HWND w, HWND after, int x, int y, int cx, int cy, UINT f)
{
    f |= SWP_NOACTIVATE;
    if (after == HWND_TOPMOST || after == HWND_TOP) f |= SWP_NOZORDER;
    return o_SetWindowPos(w, after, x, y, cx, cy, f);
}

/* SDL level (hw.dll imports these from SDL2.dll). */
static int __cdecl my_SDL_SetRelativeMouseMode(int on) { if (on) blocked("SDL_SetRelativeMouseMode"); return 0; }
static void __cdecl my_SDL_SetWindowGrab(void *w, int on) { (void)w; if (on) blocked("SDL_SetWindowGrab"); }
static void __cdecl my_SDL_WarpMouseInWindow(void *w, int x, int y) { (void)w; (void)x; (void)y; blocked("SDL_WarpMouseInWindow"); }
static unsigned __cdecl my_SDL_GetRelativeMouseState(int *x, int *y) { if (x) *x = 0; if (y) *y = 0; return 0; }

/* ---- mute: no audio device at all (on top of -nosound) ---- */
static MMRESULT WINAPI my_waveOutOpen(LPHWAVEOUT h, UINT id, LPCWAVEFORMATEX f, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)h; (void)id; (void)f; (void)cb; (void)inst; (void)fl;
    blocked("waveOutOpen");
    return MMSYSERR_NODRIVER;
}
static MMRESULT WINAPI my_waveInOpen(LPHWAVEIN h, UINT id, LPCWAVEFORMATEX f, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)h; (void)id; (void)f; (void)cb; (void)inst; (void)fl;
    blocked("waveInOpen (microphone)");
    return MMSYSERR_NODRIVER;
}

static int hook_input(HMODULE m)
{
    int n = 0;
    n += hl_iat_hook(m, "user32.dll", "ClipCursor", (void *)my_ClipCursor, NULL);
    n += hl_iat_hook(m, "user32.dll", "SetCursorPos", (void *)my_SetCursorPos, NULL);
    n += hl_iat_hook(m, "user32.dll", "GetCursorPos", (void *)my_GetCursorPos, NULL);
    n += hl_iat_hook(m, "user32.dll", "SystemParametersInfoA", (void *)my_SystemParametersInfoA, NULL);
    n += hl_iat_hook(m, "user32.dll", "SetForegroundWindow", (void *)my_SetForegroundWindow, NULL);
    n += hl_iat_hook(m, "user32.dll", "SetActiveWindow", (void *)my_SetActiveWindow, NULL);
    n += hl_iat_hook(m, "user32.dll", "SetFocus", (void *)my_SetFocus, NULL);
    n += hl_iat_hook(m, "user32.dll", "SetCapture", (void *)my_SetCapture, NULL);
    n += hl_iat_hook(m, "user32.dll", "RegisterRawInputDevices", (void *)my_RegisterRawInputDevices, NULL);
    n += hl_iat_hook(m, "user32.dll", "SetWindowsHookExW", (void *)my_SetWindowsHookExW, NULL);
    n += hl_iat_hook(m, "user32.dll", "ShowWindow", (void *)my_ShowWindow, NULL);
    n += hl_iat_hook(m, "user32.dll", "SetWindowPos", (void *)my_SetWindowPos, NULL);
    n += hl_iat_hook(m, "SDL2.dll", "SDL_SetRelativeMouseMode", (void *)my_SDL_SetRelativeMouseMode, NULL);
    n += hl_iat_hook(m, "SDL2.dll", "SDL_SetWindowGrab", (void *)my_SDL_SetWindowGrab, NULL);
    n += hl_iat_hook(m, "SDL2.dll", "SDL_WarpMouseInWindow", (void *)my_SDL_WarpMouseInWindow, NULL);
    n += hl_iat_hook(m, "SDL2.dll", "SDL_GetRelativeMouseState", (void *)my_SDL_GetRelativeMouseState, NULL);
    return n;
}

static int hook_audio(HMODULE m)
{
    int n = 0;
    n += hl_iat_hook(m, "winmm.dll", "waveOutOpen", (void *)my_waveOutOpen, NULL);
    n += hl_iat_hook(m, "winmm.dll", "waveInOpen", (void *)my_waveInOpen, NULL);
    return n;
}

/* ---- test mode: a second game instance (listen server + client on one PC) ----
 * hl.exe allows one instance (mutex "ValveHalfLifeLauncherMutex", else a
 * message box). With HLMOD_TEST_INSTANCE=<name> (test mode only) the mutex gets
 * that suffix, so two test instances can run side by side. */
static wchar_t g_instance[32];
static HANDLE WINAPI my_CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL own, LPCSTR name)
{
    char n[128];
    if (name && g_instance[0] && !strcmp(name, "ValveHalfLifeLauncherMutex")) {
        snprintf(n, sizeof n, "%s-hlmodtest-%ls", name, g_instance);
        hl_log("guard: test instance '%ls': mutex %s", g_instance, n);
        return CreateMutexA(sa, own, n);
    }
    return CreateMutexA(sa, own, name);
}

/* ---- module tracking ---- */

#define MAX_SEEN 512
static HMODULE g_seen[MAX_SEEN];
static int g_seen_n;
static CRITICAL_SECTION g_mod_cs;

static int hook_loader(HMODULE m);

/* Modules outside the HL dir only get the write guard (vfs.c): Steam's DLLs and
 * ucrtbase. The rest of Windows (and ntdll/kernel32/kernelbase, which our own
 * hooks call into) is left alone. */
static void guard_module(HMODULE m, const wchar_t *name)
{
    static wchar_t windir[MAX_PATH];
    const wchar_t *base = wcsrchr(name, L'\\');
    int n;
    base = base ? base + 1 : name;
    if (!windir[0] && !GetWindowsDirectoryW(windir, MAX_PATH)) return;
    if (hl_path_under(name, windir) && _wcsicmp(base, L"ucrtbase.dll") != 0) return;
    n = hl_vfs_guard_module(m);
    if (n) hl_log("hook: %s: write guard %d", hl_u8(name), n);
}

static void hook_module(HMODULE m)
{
    wchar_t name[MAX_PATH];
    int v = 0, i = 0, a = 0, e = 0, l;
    if (!GetModuleFileNameW(m, name, MAX_PATH)) return;
    if (m != GetModuleHandleW(NULL) && !hl_path_under(name, g_hldir)) { guard_module(m, name); return; }
    l = hook_loader(m);
    if (m == GetModuleHandleW(NULL) && g_test && g_instance[0])
        hl_iat_hook(m, "kernel32.dll", "CreateMutexA", (void *)my_CreateMutexA, NULL);
    v = hl_vfs_hook_module(m);
    e = hl_browser_hook(m);
    if (g_test || g_no_input) i = hook_input(m);
    if (g_mute) a = hook_audio(m);
    if (l || v || i || a || e) hl_log("hook: %s: loader %d, file/reg %d, input %d, audio %d, browser %d", hl_u8(name), l, v, i, a, e);
}

static void hook_new_modules(void)
{
    HMODULE mods[MAX_SEEN], pin;
    DWORD need = 0;
    unsigned i, j, k, n;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) return;
    n = need / sizeof(HMODULE);
    if (n > MAX_SEEN) n = MAX_SEEN;
    EnterCriticalSection(&g_mod_cs);
    /* Forget what was unloaded. For another video mode hl.exe unloads the file system and the engine and loads them
     * again, mostly at the same address: such a new copy has no hooks yet. */
    for (j = k = 0; j < (unsigned)g_seen_n; j++) {
        for (i = 0; i < n && mods[i] != g_seen[j]; i++) {}
        if (i < n) g_seen[k++] = g_seen[j];
    }
    g_seen_n = (int)k;
    for (i = 0; i < n; i++) {
        int seen = 0;
        if (mods[i] == g_self) continue;
        for (j = 0; j < (unsigned)g_seen_n; j++) if (g_seen[j] == mods[i]) { seen = 1; break; }
        if (seen) continue;
        /* the game can unload it at this very moment: hold it while its imports are changed */
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)mods[i], &pin)) continue;
        if (g_seen_n < MAX_SEEN) g_seen[g_seen_n++] = mods[i];
        hook_module(mods[i]);
        FreeLibrary(pin);
    }
    LeaveCriticalSection(&g_mod_cs);
}

static HMODULE (WINAPI *o_LoadLibraryA)(LPCSTR);
static HMODULE (WINAPI *o_LoadLibraryW)(LPCWSTR);
static HMODULE (WINAPI *o_LoadLibraryExA)(LPCSTR, HANDLE, DWORD);
static HMODULE (WINAPI *o_LoadLibraryExW)(LPCWSTR, HANDLE, DWORD);
static FARPROC (WINAPI *o_GetProcAddress)(HMODULE, LPCSTR);

static FARPROC WINAPI my_GetProcAddress(HMODULE m, LPCSTR n)
{
    FARPROC p = o_GetProcAddress(m, n);
    void *ov;
    if (p && n && (ov = hl_vfs_override_proc(m, n)) != NULL) return (FARPROC)ov;
    return p;
}

/* A DLL inside the HL dir that is not in the temp loader subset (e.g. an addon
 * DLL) is materialized from the repack archive right before LoadLibrary: the
 * Windows loader cannot read a DLL out of our VFS. */
static void materialize_for_load(const wchar_t *name)
{
    wchar_t full[1024];
    DWORD a;
    if (!hlarc_active() || !name || !*name || !g_hldir[0]) return;
    if (!GetFullPathNameW(name, 1024, full, NULL)) return;
    if (!hl_path_under(full, g_hldir)) return;
    a = GetFileAttributesW(full);
    if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) return;
    if (hlarc_materialize(full, full)) hl_log("vfs: materialized %s for LoadLibrary", hl_u8(full));
}
static HMODULE WINAPI my_LoadLibraryA(LPCSTR n)
{
    wchar_t w[1024];
    if (n && MultiByteToWideChar(CP_ACP, 0, n, -1, w, 1024)) materialize_for_load(w);
    hook_new_modules(); /* first: what is gone may come back at the same address */
    { HMODULE m = o_LoadLibraryA(n); DWORD e = GetLastError(); if (m) hook_new_modules(); SetLastError(e); return m; }
}
static HMODULE WINAPI my_LoadLibraryW(LPCWSTR n)
{
    materialize_for_load(n);
    hook_new_modules();
    { HMODULE m = o_LoadLibraryW(n); DWORD e = GetLastError(); if (m) hook_new_modules(); SetLastError(e); return m; }
}
static HMODULE WINAPI my_LoadLibraryExA(LPCSTR n, HANDLE f, DWORD fl)
{
    wchar_t w[1024];
    if (n && MultiByteToWideChar(CP_ACP, 0, n, -1, w, 1024)) materialize_for_load(w);
    hook_new_modules();
    { HMODULE m = o_LoadLibraryExA(n, f, fl); DWORD e = GetLastError(); if (m) hook_new_modules(); SetLastError(e); return m; }
}
static HMODULE WINAPI my_LoadLibraryExW(LPCWSTR n, HANDLE f, DWORD fl)
{
    materialize_for_load(n);
    hook_new_modules();
    { HMODULE m = o_LoadLibraryExW(n, f, fl); DWORD e = GetLastError(); if (m) hook_new_modules(); SetLastError(e); return m; }
}

static BOOL WINAPI my_FreeLibrary(HMODULE m)
{
    return hl_browser_unload(m) ? FreeLibrary(m) : TRUE;
}

static int hook_loader(HMODULE m)
{
    int n = 0;
    n += hl_iat_hook(m, "kernel32.dll", "FreeLibrary", (void *)my_FreeLibrary, NULL);
    n += hl_iat_hook(m, "kernel32.dll", "LoadLibraryA", (void *)my_LoadLibraryA, NULL);
    n += hl_iat_hook(m, "kernel32.dll", "LoadLibraryW", (void *)my_LoadLibraryW, NULL);
    n += hl_iat_hook(m, "kernel32.dll", "LoadLibraryExA", (void *)my_LoadLibraryExA, NULL);
    n += hl_iat_hook(m, "kernel32.dll", "LoadLibraryExW", (void *)my_LoadLibraryExW, NULL);
    n += hl_iat_hook(m, "kernel32.dll", "GetProcAddress", (void *)my_GetProcAddress, NULL);
    return n;
}

/* ---- the game window ----
 * Borderless (launcher.ini mode=borderless, HLMOD_BORDERLESS=1): drop the frame and use the whole screen. The engine
 * sets style and size itself while it starts, so this looks again until it stays.
 * Another resolution or full screen in the game's own video options: the engine stops and starts again inside this
 * process and makes a new window. Its settings are then the player's choice. That goes into launcher.ini, where the
 * stub finds it at the next start, but only once the new mode is up: a mode that does not work is not kept. */
static BOOL CALLBACK find_game_window(HWND h, LPARAM l)
{
    DWORD pid = 0;
    wchar_t cls[16];
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h) && GetClassNameW(h, cls, 16) && !wcscmp(cls, L"Valve001")) {
        *(HWND *)l = h;
        return FALSE;
    }
    return TRUE;
}

static int env_int(const wchar_t *name)
{
    wchar_t b[32];
    DWORD n = GetEnvironmentVariableW(name, b, 32);
    return n > 0 && n < 32 ? _wtoi(b) : 0;
}

static int whole_screen(const hl_video *v)
{
    return v->windowed && (int)v->w == GetSystemMetrics(SM_CXSCREEN) && (int)v->h == GetSystemMetrics(SM_CYSCREEN);
}

static void save_video(const hl_video *v)
{
    static const char *const key[3] = { "mode=", "width=", "height=" };
    wchar_t path[MAX_PATH], tmp[MAX_PATH];
    char text[4096], val[3][16], *t;
    int i, ok, borderless = whole_screen(v); /* 0x0 = the size of the screen, whatever that is next time */
    DWORD n = 0;
    HANDLE f;
    if (!g_mygames[0]) return;
    snprintf(val[0], 16, "%s", !v->windowed ? "fullscreen" : borderless ? "borderless" : "windowed");
    snprintf(val[1], 16, "%lu", borderless ? 0 : v->w);
    snprintf(val[2], 16, "%lu", borderless ? 0 : v->h);
    _snwprintf(path, MAX_PATH, L"%ls\\config\\launcher.ini", g_mygames);
    _snwprintf(tmp, MAX_PATH, L"%ls\\config\\launcher.ini.new", g_mygames);
    path[MAX_PATH - 1] = tmp[MAX_PATH - 1] = 0;
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        ok = ReadFile(f, text, sizeof text - 1, &n, NULL) && n < sizeof text - 1;
        CloseHandle(f);
        if (!ok) { hl_log("video: cannot read launcher.ini; the choice is not kept"); return; }
    }
    text[n] = 0;
    t = _strdup(text);
    for (i = 0; t && i < 3; i++) {
        char *u = hl_ini_set(t, key[i], val[i]);
        free(t);
        t = u;
    }
    if (!t) return;
    f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok = f != INVALID_HANDLE_VALUE && WriteFile(f, t, (DWORD)strlen(t), &n, NULL) && n == strlen(t);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    for (i = 0; ok && !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING); i++) { /* a sync client can hold it a moment */
        if (i == 9) ok = 0;
        Sleep(100);
    }
    if (ok) hl_log("video: kept for the next start: %s %lux%lu", val[0], v->w, v->h);
    else hl_log("video: cannot write launcher.ini (%lu); the choice is not kept", GetLastError());
    free(t);
}

static DWORD WINAPI window_thread(LPVOID arg)
{
    hl_video last, now;
    HWND cur = NULL, h;
    int borderless = env_int(L"HLMOD_BORDERLESS") == 1, fresh = 0, tries = 0;
    int bw = env_int(L"HLMOD_SCR_W"), bh = env_int(L"HLMOD_SCR_H");
    DWORD since = 0;
    (void)arg;
    last.w = (DWORD)bw;
    last.h = (DWORD)bh;
    last.windowed = (DWORD)env_int(L"HLMOD_SCR_WIN");
    for (;; Sleep(100)) {
        h = NULL;
        if (cur && IsWindow(cur) && IsWindowVisible(cur)) h = cur;
        else EnumWindows(find_game_window, (LPARAM)&h);
        if (!h) continue;
        if (h != cur) {
            if (cur && hl_vfs_video(&now) && memcmp(&now, &last, sizeof now)) {
                borderless = whole_screen(&now);
                bw = GetSystemMetrics(SM_CXSCREEN);
                bh = GetSystemMetrics(SM_CYSCREEN);
            }
            cur = h;
            fresh = 1;
            tries = 0;
            since = GetTickCount();
        }
        /* 480x640 is what hl.exe writes when a mode fails (it mixes the two up): nobody chose that */
        if (fresh && GetTickCount() - since >= 1000 && hl_vfs_video(&now) == 2) {
            fresh = 0;
            if (memcmp(&now, &last, sizeof now) && !(now.w == 480 && now.h == 640)) {
                last = now;
                save_video(&now);
            }
        }
        if (borderless && tries < 20 && !IsIconic(cur)) {
            LONG_PTR st = GetWindowLongPtrW(cur, GWL_STYLE);
            RECT r;
            if (!GetWindowRect(cur, &r) ||
                (!(st & WS_CAPTION) && !r.left && !r.top && r.right == bw && r.bottom == bh)) continue;
            tries++;
            st &= ~(LONG_PTR)(WS_OVERLAPPEDWINDOW | WS_POPUPWINDOW);
            st |= WS_POPUP | WS_VISIBLE;
            SetWindowLongPtrW(cur, GWL_STYLE, st);
            SetWindowPos(cur, HWND_TOP, 0, 0, bw, bh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            hl_log("borderless: window at 0,0 %dx%d", bw, bh);
        }
    }
}

static DWORD WINAPI scan_thread(LPVOID arg)
{
    (void)arg;
    for (;;) { /* until the process ends; fallback for modules loaded some other way */
        hook_new_modules();
        Sleep(500);
    }
}

/* DPI: hl.exe has no manifest. Per-monitor v2 before the engine makes its window,
 * so -width/-height are real pixels and Windows does not blur-scale the game. */
static void set_dpi_awareness(void)
{
    BOOL (WINAPI *f)(DPI_AWARENESS_CONTEXT) =
        (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    DPI_AWARENESS_CONTEXT (WINAPI *gt)(void) =
        (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetThreadDpiAwarenessContext");
    DPI_AWARENESS (WINAPI *ga)(DPI_AWARENESS_CONTEXT) =
        (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetAwarenessFromDpiAwarenessContext");
    if (!f) { hl_log("dpi: SetProcessDpiAwarenessContext not available"); return; }
    if (gt && ga) hl_log("dpi: awareness before: %d (0 unaware, 1 system, 2 per monitor)", (int)ga(gt()));
    if (f(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) hl_log("dpi: process set to per-monitor v2");
    else hl_log("dpi: awareness was already set for this process (%lu); the window log shows which", GetLastError());
}

static void get_env(const wchar_t *name, wchar_t *out, DWORD cap)
{
    if (GetEnvironmentVariableW(name, out, cap) == 0) out[0] = 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        wchar_t flag[8];
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll"), u32;
        HANDLE t;
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_mod_cs);
        hl_browser_init();
        get_env(L"HLMOD_TEST", flag, 8);
        g_test = flag[0] == L'1';
        get_env(L"HLMOD_NO_INPUT_CAPTURE", flag, 8);
        g_no_input = flag[0] == L'1';
        get_env(L"HLMOD_MUTE", flag, 8);
        g_mute = flag[0] == L'1';
        get_env(L"HLMOD_HL_DIR", g_hldir, MAX_PATH);
        get_env(L"HLMOD_TEST_INSTANCE", g_instance, 32);
        get_env(L"HLMOD_MOD_ROOT", g_modroot, MAX_PATH);
        get_env(L"HLMOD_MENU_FILE", g_menu, MAX_PATH);
        get_env(L"HLMOD_MYGAMES", g_mygames, MAX_PATH);
        if (!g_mygames[0]) hl_mygames_dir(g_mygames, g_test);
        hl_log_open(g_mygames, L"hook", 0);
        hl_log("hlmod_hook %s attached to pid %lu (test=%d no_input=%d mute=%d)", HLMOD_VERSION_FULL,
               GetCurrentProcessId(), g_test, g_no_input, g_mute);

        o_LoadLibraryA = (void *)GetProcAddress(k32, "LoadLibraryA");
        o_LoadLibraryW = (void *)GetProcAddress(k32, "LoadLibraryW");
        o_LoadLibraryExA = (void *)GetProcAddress(k32, "LoadLibraryExA");
        o_LoadLibraryExW = (void *)GetProcAddress(k32, "LoadLibraryExW");
        o_GetProcAddress = (void *)GetProcAddress(k32, "GetProcAddress");
        u32 = LoadLibraryW(L"user32.dll"); /* hl.exe imports it, so this only bumps the refcount */
        o_ShowWindow = (void *)GetProcAddress(u32, "ShowWindow");
        o_SetWindowPos = (void *)GetProcAddress(u32, "SetWindowPos");
        set_dpi_awareness();
        hl_vfs_init(g_hldir, g_modroot, g_menu, g_mygames, g_test);
        hl_vfs_inline_reg();
        /* Tell the stub that the file layer is really serving (named event; the
         * handle stays open so the event lives as long as this process). Without
         * it the stub refuses to let the engine run: it would only show
         * "W_LoadWadFile: couldn't load gfx.wad". */
        {
            wchar_t evname[64];
            _snwprintf(evname, 64, L"Local\\hlmod_hook_ready_%lu", (unsigned long)GetCurrentProcessId());
            {
                HANDLE ev = CreateEventW(NULL, TRUE, FALSE, evname);
                if (ev && hl_vfs_serving()) {
                    SetEvent(ev);
                    hl_log("vfs: ready event set (%ls)", evname);
                } else if (ev) {
                    hl_log("vfs: NOT serving; the stub will not start the game");
                }
            }
        }


        /* Only the main exe here: patching an IAT is safe under the loader lock,
         * enumerating/hooking the rest happens from LoadLibrary or the thread. */
        EnterCriticalSection(&g_mod_cs);
        g_seen[g_seen_n++] = GetModuleHandleW(NULL);
        hook_module(GetModuleHandleW(NULL));
        LeaveCriticalSection(&g_mod_cs);

        t = CreateThread(NULL, 0, scan_thread, NULL, 0, NULL);
        if (t) CloseHandle(t);
        t = CreateThread(NULL, 0, window_thread, NULL, 0, NULL);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
