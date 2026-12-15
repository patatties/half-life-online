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
#include <wctype.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "hlmod_net.h"
#include "updater.h"
#include "testwin.h"
#include "migrate.h"
#include "version.h"

enum { EXIT_BAD_ARGS = 64, EXIT_NO_HL = 2, EXIT_INJECT = 3, EXIT_START = 4 };

typedef struct {
    wchar_t hl_dir[MAX_PATH];
    int test, windowed, fullscreen, borderless, mute, no_input;
    int no_update, updated, dry_run, no_migrate;
    int width, height;          /* -1 = not given */
    int fps_max, hud_scale, vsync; /* -1 = not given */
    int mode_given;
    wchar_t script[MAX_PATH];   /* test: HLMOD_TEST_SCRIPT */
    int quit_after;            /* seconds; 0 = run until the game exits; -1 = not given (--test: TEST_DEFAULT_QUIT) */
    wchar_t capture[MAX_PATH]; /* .bmp of the game window just before quitting */
    wchar_t profile[32];        /* test: second instance, My Games\Half-Life-test-<profile> */
    wchar_t gamedir[32];        /* test: other -game (compatibility checks); default hlmod */
    wchar_t pass[1024]; /* extra args for hl.exe (after "--") */
} options;

/* --test without --quit-after still ends by itself (AGENTS.md 8: tests run unattended). */
#define TEST_DEFAULT_QUIT 300

static const wchar_t *HELP =
    L"hlmod - Half-Life mod launcher\n"
    L"  --hl-dir <path>        Half-Life install dir (contains hl.exe); default: find via Steam\n"
    L"  --windowed | --borderless | --fullscreen\n"
    L"  --width <n> --height <n>  (0 = desktop resolution)\n"
    L"  --fps-max <n>          0 = monitor refresh rate, 1000 = uncapped\n"
    L"  --hud-scale <n>        0 = auto (height/540), 1 = off, 2..8 = factor\n"
    L"  --vsync <0|1|-1>       -1 = leave the engine setting\n"
    L"                         mode, size, fps, hud and vsync are remembered in\n"
    L"                         My Games\\Half-Life\\config\\launcher.json (--test: in Half-Life-test)\n"
    L"  --test                 test mode: implies --windowed --mute --no-input-capture, a 1280x720\n"
    L"                         window (never fullscreen), My Games\\Half-Life-test, and closes the\n"
    L"                         game after 300 s unless --quit-after says otherwise (0 = no limit)\n"
    L"  --mute                 no sound (-nosound, SDL dummy audio driver, no waveOut device,\n"
    L"                         every audio session of the game muted)\n"
    L"  --no-input-capture     hook blocks cursor clipping/warping, raw input, low-level hooks,\n"
    L"                         focus changes and mouse SystemParametersInfo; window stays behind\n"
    L"  --no-update            do not check GitHub for a newer mod (or env HLMOD_NO_UPDATE=1)\n"
    L"  --dry-run              print the hl.exe command line and exit (starts nothing)\n"
    L"  --no-migrate           skip the one-time copy of saves/config from the Half-Life dir\n"
    L"                         (the repack passes this: its Half-Life dir is its own cache)\n"
    L"  --quit-after <sec>     close the game window after <sec> seconds (WM_CLOSE, then\n"
    L"                         terminate it after 20 s if it is still running); --test: default 300\n"
    L"  --capture <file.bmp>   with --quit-after: save ONLY the game window (PrintWindow)\n"
    L"  --script <file>        test mode: timed console commands (\"[L]<sec> <command>\")\n"
    L"  --profile <name>       test mode: separate profile My Games\\Half-Life-test-<name> and a\n"
    L"                         second game instance next to the first (listen server + client)\n"
    L"  --gamedir <dir>        test mode: start with -game <dir> instead of hlmod (compat tests)\n"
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

static void build_hl_args(const options *o, const wchar_t *video, wchar_t *cmd, size_t cap, const wchar_t *hl_exe)
{
    /* -steam: without it hl.exe hands the start over to steam.exe
     * ("-applaunch 70", via HKCU\Software\Valve\Steam\TempAppCmdLine) and exits,
     * so the hook would end up in a process that quits (fase 0, hl.exe 0x402720). */
    /* -insecure: no VAC on servers this mod hosts. The hook is injected into the
     * game, so the mod never takes part in VAC-secured play (docs/design.md). */
    _snwprintf(cmd, cap, L"\"%ls\" -steam -game %ls -insecure%ls", hl_exe, o->gamedir[0] ? o->gamedir : L"hlmod", video);
    if (o->mute || o->test) wcscat(cmd, L" -nosound");
    if (o->test) wcscat(cmd, L" -nojoy -novid -condebug");
    if (o->no_input || o->test) wcscat(cmd, L" -nomousegrab +m_rawinput 0");
    if (o->pass[0]) { wcscat(cmd, L" "); wcscat(cmd, o->pass); }
}

/* launcher.json in <mygames>\config: load, apply the command line, save when
 * something was given (not with --dry-run; --test uses the test profile). */
static void resolve_settings(const options *o, const wchar_t *mygames, hl_settings *s)
{
    wchar_t p[MAX_PATH];
    char *json, buf[512];
    int changed = 0;
    hl_settings_default(s);
    _snwprintf(p, MAX_PATH, L"%ls\\config\\launcher.json", mygames);
    if ((json = read_all(p, NULL)) != NULL) {
        hl_settings_parse(json, s);
        free(json);
    }
    if (o->mode_given) {
        strcpy(s->mode, o->fullscreen ? "fullscreen" : o->borderless ? "borderless" : "windowed");
        changed = 1;
    }
    if (o->width >= 0 && o->height >= 0) { s->width = o->width; s->height = o->height; changed = 1; }
    if (o->fps_max >= 0) { s->fps_max = o->fps_max > 1000 ? 1000 : o->fps_max; changed = 1; }
    if (o->hud_scale >= 0) { s->hud_scale = o->hud_scale > 8 ? 8 : o->hud_scale; changed = 1; }
    if (o->vsync >= -1 && o->vsync <= 1 && o->vsync != -2) { s->vsync = o->vsync; changed = 1; }
    if (changed && !o->dry_run && hl_settings_format(s, buf, sizeof buf)) { /* --test: the test profile */
        HANDLE f = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD w;
        if (f != INVALID_HANDLE_VALUE) {
            WriteFile(f, buf, (DWORD)strlen(buf), &w, NULL);
            CloseHandle(f);
            hl_log("settings: saved %s", hl_u8(p));
        }
    }
    hl_log("settings: mode %s, %dx%d, fps_max %d, hud_scale %d, vsync %d%s", s->mode, s->width, s->height,
           s->fps_max, s->hud_scale, s->vsync, o->test ? " (test: windowed unless --borderless)" : "");
}

static int parse_args(int argc, wchar_t **argv, options *o)
{
    int i;
    memset(o, 0, sizeof *o);
    o->width = o->height = o->fps_max = o->hud_scale = -1;
    o->vsync = -2;
    o->quit_after = -1;
    for (i = 1; i < argc; i++) {
        const wchar_t *a = argv[i];
        if (!wcscmp(a, L"--hl-dir") && i + 1 < argc) { wcsncpy(o->hl_dir, argv[++i], MAX_PATH - 1); strip_trailing_slash(o->hl_dir); }
        else if (!wcscmp(a, L"--test")) { o->test = o->mute = o->no_input = 1; }
        else if (!wcscmp(a, L"--windowed")) { o->windowed = 1; o->borderless = o->fullscreen = 0; o->mode_given = 1; }
        else if (!wcscmp(a, L"--borderless")) { o->borderless = 1; o->windowed = o->fullscreen = 0; o->mode_given = 1; }
        else if (!wcscmp(a, L"--fullscreen")) { o->fullscreen = 1; o->windowed = o->borderless = 0; o->mode_given = 1; }
        else if (!wcscmp(a, L"--mute")) o->mute = 1;
        else if (!wcscmp(a, L"--no-input-capture")) o->no_input = 1;
        else if (!wcscmp(a, L"--no-update")) o->no_update = 1;
        else if (!wcscmp(a, L"--updated")) o->updated = 1;
        else if (!wcscmp(a, L"--dry-run")) o->dry_run = 1;
        else if (!wcscmp(a, L"--no-migrate")) o->no_migrate = 1;
        else if (!wcscmp(a, L"--quit-after") && i + 1 < argc) o->quit_after = _wtoi(argv[++i]);
        else if (!wcscmp(a, L"--capture") && i + 1 < argc) wcsncpy(o->capture, argv[++i], MAX_PATH - 1);
        else if (!wcscmp(a, L"--script") && i + 1 < argc) wcsncpy(o->script, argv[++i], MAX_PATH - 1);
        else if (!wcscmp(a, L"--profile") && i + 1 < argc) wcsncpy(o->profile, argv[++i], 31);
        else if (!wcscmp(a, L"--gamedir") && i + 1 < argc) wcsncpy(o->gamedir, argv[++i], 31);
        else if (!wcscmp(a, L"--width") && i + 1 < argc) o->width = _wtoi(argv[++i]);
        else if (!wcscmp(a, L"--height") && i + 1 < argc) o->height = _wtoi(argv[++i]);
        else if (!wcscmp(a, L"--fps-max") && i + 1 < argc) o->fps_max = _wtoi(argv[++i]);
        else if (!wcscmp(a, L"--hud-scale") && i + 1 < argc) o->hud_scale = _wtoi(argv[++i]);
        else if (!wcscmp(a, L"--vsync") && i + 1 < argc) o->vsync = _wtoi(argv[++i]);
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
    if ((o->width < 0) != (o->height < 0) || o->width > 16384 || o->height > 16384) {
        fprintf(stderr, "--width and --height go together\n");
        return 0;
    }
    if (o->quit_after < 0 && o->quit_after != -1) { fprintf(stderr, "--quit-after must be 0 or more\n"); return 0; }
    if (o->quit_after == -1) o->quit_after = o->test ? TEST_DEFAULT_QUIT : 0;
    if (o->vsync != -2 && (o->vsync < -1 || o->vsync > 1)) { fprintf(stderr, "--vsync must be -1, 0 or 1\n"); return 0; }
    if ((o->profile[0] || o->gamedir[0]) && !o->test) { fprintf(stderr, "--profile and --gamedir are test options (need --test)\n"); return 0; }
    {
        const wchar_t *c;
        for (c = o->profile; *c; c++) if (!iswalnum(*c)) { fprintf(stderr, "--profile: letters and digits only\n"); return 0; }
        for (c = o->gamedir; *c; c++) if (!iswalnum(*c) && *c != L'_') { fprintf(stderr, "--gamedir: letters, digits, _\n"); return 0; }
    }
    return 1;
}

/* cache\generated\userconfig.cfg = fps/vsync from launcher.json + the user's own
 * config\userconfig.cfg; the hook serves it for hlmod\userconfig.cfg. */
static int write_usercfg(const hl_settings *s, int refresh, const wchar_t *mygames, wchar_t out[MAX_PATH])
{
    wchar_t p[MAX_PATH];
    char *user, text[16384];
    HANDLE f;
    DWORD w;
    int ok = 0;
    _snwprintf(p, MAX_PATH, L"%ls\\config\\userconfig.cfg", mygames);
    user = read_all(p, NULL);
    if (user && strlen(user) > 12000) user[12000] = 0;
    ok = hl_settings_cfg(s, refresh, user, text, sizeof text);
    free(user);
    if (!ok) return 0;
    _snwprintf(p, MAX_PATH, L"%ls\\cache\\generated", mygames);
    CreateDirectoryW(p, NULL);
    _snwprintf(out, MAX_PATH, L"%ls\\userconfig.cfg", p);
    f = CreateFileW(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    ok = WriteFile(f, text, (DWORD)strlen(text), &w, NULL) && w == strlen(text);
    CloseHandle(f);
    return ok;
}

/* cache\generated\GameMenu.res = the installed valve\resource\GameMenu.res
 * (read at runtime, never copied into the repo) + "Steam lobbies" and
 * "Invite friends" before Options. The hook serves it for
 * hlmod\resource\GameMenu.res. */
static int write_gamemenu(const wchar_t *hl_dir, const wchar_t *mygames, wchar_t out[MAX_PATH])
{
    static const hl_menu_item items[] = {
        { "Steam lobbies", "engine hlmod_lobbies", 0, 0 },
        { "Invite friends", "engine hlmod_invite", 1, 1 },
    };
    wchar_t p[MAX_PATH];
    char *src, *menu;
    HANDLE f;
    DWORD w;
    int ok;
    _snwprintf(p, MAX_PATH, L"%ls\\valve\\resource\\GameMenu.res", hl_dir);
    if (!(src = read_all(p, NULL))) { hl_log("menu: cannot read %s; no lobby items", hl_u8(p)); return 0; }
    menu = hl_gamemenu_add_items(src, items, 2, "OpenOptionsDialog");
    free(src);
    if (!menu) { hl_log("menu: GameMenu.res not understood; no lobby items"); return 0; }
    _snwprintf(p, MAX_PATH, L"%ls\\cache\\generated", mygames);
    CreateDirectoryW(p, NULL);
    _snwprintf(out, MAX_PATH, L"%ls\\GameMenu.res", p);
    f = CreateFileW(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok = f != INVALID_HANDLE_VALUE && WriteFile(f, menu, (DWORD)strlen(menu), &w, NULL) && w == strlen(menu);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    free(menu);
    if (ok) hl_log("menu: GameMenu.res with Steam lobbies / Invite friends -> %s", hl_u8(out));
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
            if (WaitForSingleObject(pi.hProcess, (mute && !sessions_logged && el < 20000) ? 20 : 250) == WAIT_OBJECT_0) break; /* mute: look for an audio session every 20 ms at first */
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
    wchar_t hl_dir[MAX_PATH], hl_exe[MAX_PATH], dll[MAX_PATH], cmd[2048], video[256];
    hl_settings st;
    wchar_t usercfg[MAX_PATH];
    DEVMODEW dm;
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
    if (o.profile[0]) { /* test: own profile for a second instance */
        static const wchar_t *sub[] = { L"config", L"saves", L"logs", L"cache" };
        size_t i;
        wcscat(mygames, L"-");
        wcscat(mygames, o.profile);
        CreateDirectoryW(mygames, NULL);
        for (i = 0; i < 4; i++) { wchar_t d[MAX_PATH]; _snwprintf(d, MAX_PATH, L"%ls\\%ls", mygames, sub[i]); CreateDirectoryW(d, NULL); }
    }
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

    if (o.no_migrate) hl_log("migrate: skipped (--no-migrate)");
    else hl_migrate(hl_dir, mygames, o.dry_run); /* once: saves/config of the existing install (read-only there) */
    resolve_settings(&o, mygames, &st);
    memset(&dm, 0, sizeof dm);
    dm.dmSize = sizeof dm;
    if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm)) { dm.dmPelsWidth = 1920; dm.dmPelsHeight = 1080; dm.dmDisplayFrequency = 60; }
    hl_video_args(&st, o.test ? (o.mode_given && o.borderless ? 2 : 1) : 0, (int)dm.dmPelsWidth, (int)dm.dmPelsHeight, video, 256);
    if (!write_usercfg(&st, (int)dm.dmDisplayFrequency, mygames, usercfg)) usercfg[0] = 0;
    build_hl_args(&o, video, cmd, 2048, hl_exe);

    if (o.dry_run) {
        wprintf(L"hl dir : %ls\ncommand: %ls\nhook   : %ls\nmygames: %ls\ntest   : %ls mute=%d no-input-capture=%d quit-after=%d\n", hl_dir, cmd, dll, mygames,
                o.test ? L"on" : L"off", (o.mute || o.test) ? 1 : 0, (o.no_input || o.test) ? 1 : 0, o.quit_after);
        hl_log("dry run: nothing started");
        hl_log_close();
        return 0;
    }
    if (!file_exists(dll)) { hl_log("hook DLL missing: %s", hl_u8(dll)); return EXIT_INJECT; }

    SetEnvironmentVariableW(L"HLMOD_HL_DIR", hl_dir);
    SetEnvironmentVariableW(L"HLMOD_MOD_ROOT", modroot);
    SetEnvironmentVariableW(L"HLMOD_MYGAMES", mygames);
    SetEnvironmentVariableW(L"HLMOD_USERCFG", usercfg[0] ? usercfg : NULL);
    {
        wchar_t menu[MAX_PATH];
        SetEnvironmentVariableW(L"HLMOD_MENU_FILE", write_gamemenu(hl_dir, mygames, menu) ? menu : NULL);
    }
    SetEnvironmentVariableW(L"HLMOD_TEST_INSTANCE", o.profile[0] ? o.profile : NULL);
    {
        wchar_t hs[16];
        _snwprintf(hs, 16, L"%d", st.hud_scale);
        SetEnvironmentVariableW(L"HLMOD_HUD_SCALE", hs);
    }
    if (o.test && o.script[0]) {
        wchar_t sp[MAX_PATH];
        if (GetFullPathNameW(o.script, MAX_PATH, sp, NULL)) SetEnvironmentVariableW(L"HLMOD_TEST_SCRIPT", sp);
    } else {
        SetEnvironmentVariableW(L"HLMOD_TEST_SCRIPT", NULL);
    }
    SetEnvironmentVariableW(L"HLMOD_TEST", o.test ? L"1" : NULL);
    SetEnvironmentVariableW(L"HLMOD_NO_INPUT_CAPTURE", (o.no_input || o.test) ? L"1" : NULL);
    SetEnvironmentVariableW(L"HLMOD_MUTE", (o.mute || o.test) ? L"1" : NULL);
    /* SDL reads hints from the environment of the same name: no real audio device, no keyboard grab. */
    SetEnvironmentVariableW(L"SDL_AUDIODRIVER", (o.mute || o.test) ? L"dummy" : NULL);
    SetEnvironmentVariableW(L"SDL_GRAB_KEYBOARD", (o.no_input || o.test) ? L"0" : NULL);
    SetEnvironmentVariableW(L"SDL_VIDEO_MINIMIZE_ON_FOCUS_LOSS", (o.no_input || o.test) ? L"0" : NULL);
    /* steam_api.dll (loaded by hw.dll, SteamAPI_Init; no RestartAppIfNecessary) takes
     * the AppID from here. The Steam bounce of hl.exe itself is avoided by -steam. */
    SetEnvironmentVariableW(L"SteamAppId", L"70");
    SetEnvironmentVariableW(L"SteamGameId", L"70");

    hl_log("starting: %s", hl_u8(cmd));
    rc = run_and_wait(cmd, hl_dir, 0, o.test ? SW_SHOWNOACTIVATE : -1, 1, dll, o.quit_after, o.capture, o.mute || o.test, &code);
    if (rc) { hl_log_close(); return rc; }
    hl_log("hl.exe exited with code %lu", code);
    hl_log_close();
    return (int)code;
}
