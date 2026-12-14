/* hlmod.exe - launcher for the Half-Life mod layer.
 *
 * Finds the user's Steam Half-Life, (optionally) self-updates, starts hl.exe
 * suspended with "-game hlmod", injects hlmod_hook.dll and resumes it.
 * Nothing in the Half-Life install dir is ever written (docs/design.md). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "updater.h"
#include "testwin.h"
#include "version.h"

enum { EXIT_BAD_ARGS = 64, EXIT_NO_HL = 2, EXIT_INJECT = 3, EXIT_START = 4 };

typedef struct {
    wchar_t hl_dir[MAX_PATH];
    int test, windowed, fullscreen, borderless, mute, no_input;
    int no_update, updated, dry_run;
    int width, height;
    int quit_after;            /* seconds; 0 = run until the game exits */
    wchar_t capture[MAX_PATH]; /* .bmp of the game window just before quitting */
    wchar_t pass[1024]; /* extra args for hl.exe (after "--") */
} options;

static const wchar_t *HELP =
    L"hlmod - Half-Life mod launcher\n"
    L"  --hl-dir <path>        Half-Life install dir (contains hl.exe); default: find via Steam\n"
    L"  --windowed | --borderless | --fullscreen\n"
    L"  --width <n> --height <n>\n"
    L"  --test                 test mode (implies --windowed --mute --no-input-capture;\n"
    L"                         uses My Games\\Half-Life-test)\n"
    L"  --mute                 no sound (-nosound)\n"
    L"  --no-input-capture     hook blocks cursor clipping/warping, raw input, low-level hooks,\n"
    L"                         focus changes and mouse SystemParametersInfo; window stays behind\n"
    L"  --no-update            do not check GitHub for a newer mod (or env HLMOD_NO_UPDATE=1)\n"
    L"  --dry-run              print the hl.exe command line and exit (starts nothing)\n"
    L"  --quit-after <sec>     close the game window after <sec> seconds (WM_CLOSE, then\n"
    L"                         terminate it after 20 s if it is still running)\n"
    L"  --capture <file.bmp>   with --quit-after: save ONLY the game window (PrintWindow)\n"
    L"  --version              print the mod version\n"
    L"  -- <args...>           passed on to hl.exe\n";

/* ------------------------------------------------------------ utils -- */

static int file_exists(const wchar_t *p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static char *read_all(const wchar_t *path, size_t *len)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER sz;
    char *buf = NULL;
    DWORD got = 0;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart < (16 << 20) && (buf = (char *)malloc((size_t)sz.QuadPart + 1)) != NULL) {
        if (ReadFile(f, buf, (DWORD)sz.QuadPart, &got, NULL)) { buf[got] = 0; if (len) *len = got; }
        else { free(buf); buf = NULL; }
    }
    CloseHandle(f);
    return buf;
}

static void slashes_to_backslashes(wchar_t *s)
{
    for (; *s; s++) if (*s == L'/') *s = L'\\';
}

static void strip_trailing_slash(wchar_t *s)
{
    size_t n = wcslen(s);
    while (n > 3 && (s[n - 1] == L'\\' || s[n - 1] == L'/')) s[--n] = 0;
}

/* ------------------------------------------------- find Half-Life --- */

static int try_hl_dir(const wchar_t *dir, wchar_t out[MAX_PATH])
{
    wchar_t exe[MAX_PATH];
    _snwprintf(exe, MAX_PATH, L"%ls\\hl.exe", dir);
    if (!file_exists(exe)) return 0;
    wcsncpy(out, dir, MAX_PATH - 1);
    out[MAX_PATH - 1] = 0;
    return 1;
}

static int try_library(const wchar_t *lib, wchar_t out[MAX_PATH])
{
    wchar_t d[MAX_PATH];
    _snwprintf(d, MAX_PATH, L"%ls\\steamapps\\common\\Half-Life", lib);
    return try_hl_dir(d, out);
}

static int reg_string(HKEY root, const wchar_t *key, const wchar_t *val, wchar_t out[MAX_PATH])
{
    DWORD sz = MAX_PATH * sizeof(wchar_t);
    out[0] = 0;
    if (RegGetValueW(root, key, val, RRF_RT_REG_SZ, NULL, out, &sz) != ERROR_SUCCESS) return 0;
    slashes_to_backslashes(out);
    strip_trailing_slash(out);
    return out[0] != 0;
}

/* Env/--hl-dir first, then Steam registry + libraryfolders.vdf. */
static int find_half_life(const options *o, wchar_t out[MAX_PATH])
{
    wchar_t steam[MAX_PATH], vdfp[MAX_PATH], env[MAX_PATH];
    static wchar_t libs[32][260];
    int i, n;
    char *vdf;

    if (o->hl_dir[0]) {
        if (try_hl_dir(o->hl_dir, out)) return 1;
        hl_log("--hl-dir %s does not contain hl.exe", hl_u8(o->hl_dir));
        return 0;
    }
    if (GetEnvironmentVariableW(L"HLMOD_HL_DIR", env, MAX_PATH) > 0 && try_hl_dir(env, out)) return 1;

    if (!reg_string(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", steam) &&
        !reg_string(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", steam)) {
        hl_log("Steam install not found in the registry");
        return 0;
    }
    hl_log("Steam at %s", hl_u8(steam));
    if (try_library(steam, out)) return 1;
    _snwprintf(vdfp, MAX_PATH, L"%ls\\steamapps\\libraryfolders.vdf", steam);
    vdf = read_all(vdfp, NULL);
    if (!vdf) { hl_log("cannot read %s", hl_u8(vdfp)); return 0; }
    n = hl_vdf_library_paths(vdf, libs, 32);
    free(vdf);
    for (i = 0; i < n; i++) {
        strip_trailing_slash(libs[i]);
        if (try_library(libs[i], out)) return 1;
    }
    hl_log("Half-Life (AppID 70) not found in %d Steam librar%s", n + 1, n ? "ies" : "y");
    return 0;
}

/* --------------------------------------------------------- inject --- */

static int inject_dll(HANDLE proc, const wchar_t *dll)
{
    SIZE_T bytes = (wcslen(dll) + 1) * sizeof(wchar_t), wr = 0;
    void *remote = VirtualAllocEx(proc, NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    HANDLE th;
    DWORD code = 0;
    LPTHREAD_START_ROUTINE ll;
    int ok = 0;
    if (!remote) return 0;
    /* Same bitness (both x86) => kernel32 sits at the same address in hl.exe. */
    ll = (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    if (ll && WriteProcessMemory(proc, remote, dll, bytes, &wr) && wr == bytes) {
        th = CreateRemoteThread(proc, NULL, 0, ll, remote, 0, NULL);
        if (th) {
            if (WaitForSingleObject(th, 10000) == WAIT_OBJECT_0 && GetExitCodeThread(th, &code) && code != 0) ok = 1;
            CloseHandle(th);
        }
    }
    VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    return ok;
}

/* --------------------------------------------------------- command --- */

static void build_hl_args(const options *o, wchar_t *cmd, size_t cap, const wchar_t *hl_exe)
{
    wchar_t t[128];
    int w = o->width, h = o->height;
    /* -steam: without it hl.exe hands the start over to steam.exe
     * ("-applaunch 70", via HKCU\Software\Valve\Steam\TempAppCmdLine) and exits,
     * so the hook would end up in a process that quits (fase 0, hl.exe 0x402720). */
    _snwprintf(cmd, cap, L"\"%ls\" -steam -game hlmod", hl_exe);
    if (o->test && !w) { w = 1280; h = 720; }
    if (o->windowed) wcscat(cmd, L" -windowed");
    if (o->borderless) wcscat(cmd, L" -noborder");
    if (o->fullscreen && !o->windowed) wcscat(cmd, L" -fullscreen");
    if (w > 0 && h > 0) { _snwprintf(t, 128, L" -width %d -height %d", w, h); wcscat(cmd, t); }
    if (o->mute) wcscat(cmd, L" -nosound");
    if (o->test) wcscat(cmd, L" -nojoy -novid -condebug");
    if (o->no_input || o->test) wcscat(cmd, L" -nomousegrab +m_rawinput 0");
    if (o->pass[0]) { wcscat(cmd, L" "); wcscat(cmd, o->pass); }
}

static int parse_args(int argc, wchar_t **argv, options *o)
{
    int i;
    memset(o, 0, sizeof *o);
    for (i = 1; i < argc; i++) {
        const wchar_t *a = argv[i];
        if (!wcscmp(a, L"--hl-dir") && i + 1 < argc) { wcsncpy(o->hl_dir, argv[++i], MAX_PATH - 1); strip_trailing_slash(o->hl_dir); }
        else if (!wcscmp(a, L"--test")) { o->test = o->windowed = o->mute = o->no_input = 1; }
        else if (!wcscmp(a, L"--windowed")) o->windowed = 1;
        else if (!wcscmp(a, L"--borderless")) o->borderless = 1;
        else if (!wcscmp(a, L"--fullscreen")) o->fullscreen = 1;
        else if (!wcscmp(a, L"--mute")) o->mute = 1;
        else if (!wcscmp(a, L"--no-input-capture")) o->no_input = 1;
        else if (!wcscmp(a, L"--no-update")) o->no_update = 1;
        else if (!wcscmp(a, L"--updated")) o->updated = 1;
        else if (!wcscmp(a, L"--dry-run")) o->dry_run = 1;
        else if (!wcscmp(a, L"--quit-after") && i + 1 < argc) o->quit_after = _wtoi(argv[++i]);
        else if (!wcscmp(a, L"--capture") && i + 1 < argc) wcsncpy(o->capture, argv[++i], MAX_PATH - 1);
        else if (!wcscmp(a, L"--width") && i + 1 < argc) o->width = _wtoi(argv[++i]);
        else if (!wcscmp(a, L"--height") && i + 1 < argc) o->height = _wtoi(argv[++i]);
        else if (!wcscmp(a, L"--version")) { printf("hlmod %s\n", HLMOD_VERSION_FULL); exit(0); }
        else if (!wcscmp(a, L"--help") || !wcscmp(a, L"-h")) { wprintf(L"%ls", HELP); exit(0); }
        else if (!wcscmp(a, L"--")) {
            for (i++; i < argc; i++) {
                if (wcslen(o->pass) + wcslen(argv[i]) + 4 >= 1024) return 0;
                if (o->pass[0]) wcscat(o->pass, L" ");
                if (wcschr(argv[i], L' ')) { wcscat(o->pass, L"\""); wcscat(o->pass, argv[i]); wcscat(o->pass, L"\""); }
                else wcscat(o->pass, argv[i]);
            }
        } else {
            fprintf(stderr, "unknown or incomplete option: %s\n", hl_u8(a));
            return 0;
        }
    }
    if (o->windowed && o->fullscreen) o->fullscreen = 0;
    return 1;
}

/* Our own copy of GameMenu.res = the user's valve\resource\GameMenu.res plus a
 * version item, written to cache\generated\ (hook maps hlmod\resource\GameMenu.res
 * onto it). The Valve original is only read at runtime, never shipped. */
static int generate_menu(const wchar_t *hl_dir, const wchar_t *mygames, wchar_t out[MAX_PATH])
{
    wchar_t src[MAX_PATH], dir[MAX_PATH];
    char *in, *res;
    HANDLE f;
    DWORD w;
    int ok = 0;
    _snwprintf(src, MAX_PATH, L"%ls\\valve\\resource\\GameMenu.res", hl_dir);
    in = read_all(src, NULL);
    if (!in) { hl_log("menu: %s not readable, no version item in the menu", hl_u8(src)); return 0; }
    res = hl_gamemenu_add_version(in, HLMOD_MENU_LABEL);
    free(in);
    if (!res) { hl_log("menu: GameMenu.res has an unexpected layout"); return 0; }
    _snwprintf(dir, MAX_PATH, L"%ls\\cache\\generated", mygames);
    CreateDirectoryW(dir, NULL);
    _snwprintf(out, MAX_PATH, L"%ls\\GameMenu.res", dir);
    f = CreateFileW(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        ok = WriteFile(f, res, (DWORD)strlen(res), &w, NULL) && w == strlen(res);
        CloseHandle(f);
    }
    free(res);
    return ok;
}

static int run_and_wait(wchar_t *cmd, const wchar_t *cwd, DWORD flags, int show, int inject, const wchar_t *dll,
                        int quit_after, const wchar_t *capture, int mute, DWORD *exit_code)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (show >= 0) { si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = (WORD)show; }
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, flags | (inject ? CREATE_SUSPENDED : 0), NULL, cwd, &si, &pi)) {
        hl_log("CreateProcess failed (%lu): %s", GetLastError(), hl_u8(cmd));
        return EXIT_START;
    }
    if (inject) {
        if (!inject_dll(pi.hProcess, dll)) {
            hl_log("injecting %s failed (%lu); killing the suspended process", hl_u8(dll), GetLastError());
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return EXIT_INJECT;
        }
        hl_log("hook injected");
        ResumeThread(pi.hThread);
    }
    if (quit_after > 0 || mute) {
        /* Test mode: poll; mute any audio session of the game, close it on time. */
        DWORD start = GetTickCount(), closed_at = 0;
        int sessions_logged = 0, focus_logged = 0, clip_logged = 0;
        for (;;) {
            DWORD el = GetTickCount() - start;
            if (WaitForSingleObject(pi.hProcess, 250) == WAIT_OBJECT_0) break;
            if (quit_after > 0) { /* test checks: the game never gets focus or clips the cursor */
                HWND fg = GetForegroundWindow();
                DWORD fpid = 0;
                RECT clip;
                if (fg) GetWindowThreadProcessId(fg, &fpid);
                if (fpid == pi.dwProcessId && !focus_logged) { hl_log("test: FAIL the game window became the foreground window"); focus_logged = 1; }
                if (GetClipCursor(&clip) && !clip_logged &&
                    (clip.left > GetSystemMetrics(SM_XVIRTUALSCREEN) || clip.top > GetSystemMetrics(SM_YVIRTUALSCREEN) ||
                     clip.right < GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) ||
                     clip.bottom < GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN))) {
                    hl_log("test: FAIL the cursor is clipped to %ld,%ld-%ld,%ld", clip.left, clip.top, clip.right, clip.bottom);
                    clip_logged = 1;
                }
            }
            if (mute) {
                int s = tw_mute_pid(pi.dwProcessId);
                if (s && !sessions_logged) { hl_log("audio: game has %d audio session(s) (muted)", s); sessions_logged = 1; }
            }
            if (quit_after > 0 && !closed_at && el >= (DWORD)quit_after * 1000) {
                HWND w = tw_find_window(pi.dwProcessId);
                if (capture && capture[0]) {
                    if (w && tw_capture(w, capture)) hl_log("test: captured the game window to %s", hl_u8(capture));
                    else hl_log("test: capture failed (window %p)", (void *)w);
                }
                if (!sessions_logged && mute) hl_log("audio: no audio session for pid %lu during the run", pi.dwProcessId);
                if (!focus_logged) hl_log("test: ok, the game window was never the foreground window");
                if (!clip_logged) hl_log("test: ok, the cursor was never clipped");
                hl_log("test: %d s passed, closing the game window", quit_after);
                tw_close(w);
                closed_at = GetTickCount();
            }
            if (closed_at && GetTickCount() - closed_at > 20000) {
                hl_log("test: game did not exit 20 s after WM_CLOSE; terminating pid %lu", pi.dwProcessId);
                TerminateProcess(pi.hProcess, 99);
                WaitForSingleObject(pi.hProcess, 5000);
                break;
            }
        }
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    options o;
    wchar_t self[MAX_PATH], launcher_dir[MAX_PATH], modroot[MAX_PATH], mygames[MAX_PATH];
    wchar_t hl_dir[MAX_PATH], hl_exe[MAX_PATH], dll[MAX_PATH], menu[MAX_PATH] = L"", cmd[2048];
    wchar_t *p;
    DWORD code = 0;
    int rc;

    SetErrorMode(SEM_FAILCRITICALERRORS);
    if (!parse_args(argc, argv, &o)) { fputws(HELP, stderr); return EXIT_BAD_ARGS; }

    GetModuleFileNameW(NULL, self, MAX_PATH);
    wcscpy(launcher_dir, self);
    if ((p = wcsrchr(launcher_dir, L'\\')) != NULL) *p = 0;
    wcscpy(modroot, launcher_dir);
    if ((p = wcsrchr(modroot, L'\\')) != NULL) *p = 0; /* launcher\ -> mod root */

    if (!hl_mygames_dir(mygames, o.test)) { fprintf(stderr, "cannot determine Documents\\My Games\n"); return EXIT_START; }
    hl_log_open(mygames, L"launcher", 1);
    hl_log("hlmod %s starting%s", HLMOD_VERSION_FULL, o.test ? " (test mode)" : "");

    hl_update_cleanup_old(modroot);

    {
        wchar_t e[8];
        if (GetEnvironmentVariableW(L"HLMOD_NO_UPDATE", e, 8) > 0 && e[0] != L'0') o.no_update = 1;
    }
    if (o.no_update || o.updated || o.dry_run) {
        hl_log("update: skipped (%s)", o.updated ? "just updated" : o.dry_run ? "dry run" : "--no-update / HLMOD_NO_UPDATE");
    } else if (hl_update_run(modroot, mygames) == HLU_APPLIED) {
        wchar_t re[4096];
        _snwprintf(re, 4096, L"%ls --updated", GetCommandLineW());
        hl_log("restarting into the updated launcher");
        rc = run_and_wait(re, NULL, 0, -1, 0, NULL, 0, NULL, 0, &code);
        return rc ? rc : (int)code;
    }

    if (!find_half_life(&o, hl_dir)) {
        hl_log("Half-Life was not found. Install Half-Life (Steam AppID 70) or pass --hl-dir <folder with hl.exe>.");
        hl_log_close();
        return EXIT_NO_HL;
    }
    hl_log("Half-Life dir: %s", hl_u8(hl_dir));
    _snwprintf(hl_exe, MAX_PATH, L"%ls\\hl.exe", hl_dir);
    _snwprintf(dll, MAX_PATH, L"%ls\\hlmod_hook.dll", launcher_dir);

    if (generate_menu(hl_dir, mygames, menu)) hl_log("menu: wrote %s (%s)", hl_u8(menu), HLMOD_MENU_LABEL);
    build_hl_args(&o, cmd, 2048, hl_exe);

    if (o.dry_run) {
        wprintf(L"hl dir : %ls\ncommand: %ls\nhook   : %ls\nmygames: %ls\n", hl_dir, cmd, dll, mygames);
        hl_log("dry run: nothing started");
        hl_log_close();
        return 0;
    }
    if (!file_exists(dll)) { hl_log("hook DLL missing: %s", hl_u8(dll)); return EXIT_INJECT; }

    SetEnvironmentVariableW(L"HLMOD_HL_DIR", hl_dir);
    SetEnvironmentVariableW(L"HLMOD_MOD_ROOT", modroot);
    SetEnvironmentVariableW(L"HLMOD_MYGAMES", mygames);
    SetEnvironmentVariableW(L"HLMOD_MENU_FILE", menu[0] ? menu : NULL);
    SetEnvironmentVariableW(L"HLMOD_TEST", o.test ? L"1" : NULL);
    SetEnvironmentVariableW(L"HLMOD_NO_INPUT_CAPTURE", (o.no_input || o.test) ? L"1" : NULL);
    SetEnvironmentVariableW(L"HLMOD_MUTE", o.mute ? L"1" : NULL);
    /* steam_api.dll (loaded by hw.dll, SteamAPI_Init; no RestartAppIfNecessary) takes
     * the AppID from here. The Steam bounce of hl.exe itself is avoided by -steam. */
    SetEnvironmentVariableW(L"SteamAppId", L"70");
    SetEnvironmentVariableW(L"SteamGameId", L"70");

    hl_log("starting: %s", hl_u8(cmd));
    rc = run_and_wait(cmd, hl_dir, 0, o.test ? SW_SHOWNOACTIVATE : -1, 1, dll, o.quit_after, o.capture, o.mute, &code);
    if (rc) { hl_log_close(); return rc; }
    hl_log("hl.exe exited with code %lu", code);
    hl_log_close();
    return (int)code;
}
