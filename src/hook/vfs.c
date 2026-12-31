/* hlmod_hook.dll: virtual file layer (design.md option D) + registry redirect.
 *
 * Installed as IAT hooks in every game module (modules under the HL dir), so
 * system DLLs are never touched. What the Steam build uses (fase 0, see
 * work\fase0-steam-build.md):
 *   FileSystem_Stdio.dll: fopen, _stat64i32, _mkdir, _unlink, FindFirstFileA
 *   hw.dll:  fopen, fopen_s, _open, _mkdir, rename, _unlink, _chmod
 *   hl.exe:  fopen, _stat64i32, _findfirst64i32, _unlink, _chdir
 *   GameUI/vgui2/client: fopen, _stat64i32, _mkdir, FindFirstFileA
 * Every path is made absolute (GetFullPathNameW, relative to the cwd = HL dir)
 * and mapped by hl_vfs_map (src/core): the HL dir is read-only, every write goes
 * to My Games (saves\, logs\qconsole.log, config\platform\, game\ overlay), and
 * <hl>\hlmod\... is served from <modroot>\hlmod\...
 *
 * Registry: HKCU\Software\Valve\Half-Life\... (video settings, user token)
 * goes to a private hive <mygames>\config\registry.hiv (RegLoadAppKey), so the
 * user's own Half-Life settings are never changed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "hook.h"
#include "vfsarc.h"

static wchar_t g_hldir[MAX_PATH], g_modroot[MAX_PATH], g_menu[MAX_PATH], g_hive[MAX_PATH], g_mygames[MAX_PATH], g_usercfg[MAX_PATH];
static int g_test;
static volatile LONG g_logged;
static int g_vfs_ready;
static int g_arc_expected; /* HLMOD_VFS_EXE was given: the vanilla MUST come from the archive */

static void *(__cdecl *o_fopen)(const char *, const char *);
static int (__cdecl *o_fopen_s)(void **, const char *, const char *);
static int (__cdecl *o_open)(const char *, int, int);
static int (__cdecl *o_stat)(const char *, void *);
static int (__cdecl *o_mkdir)(const char *);
static int (__cdecl *o_unlink)(const char *);
static int (__cdecl *o_rename)(const char *, const char *);
static int (__cdecl *o_chmod)(const char *, int);
static intptr_t (__cdecl *o_findfirst)(const char *, void *);
static LSTATUS (WINAPI *o_RegCreateKeyExA)(HKEY, LPCSTR, DWORD, LPSTR, DWORD, REGSAM, LPSECURITY_ATTRIBUTES, PHKEY, LPDWORD);
static LSTATUS (WINAPI *o_RegOpenKeyExA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
static LSTATUS (WINAPI *o_RegOpenKeyA)(HKEY, LPCSTR, PHKEY);
static LSTATUS (WINAPI *p_RegCreateKeyExA)(HKEY, LPCSTR, DWORD, LPSTR, DWORD, REGSAM, LPSECURITY_ATTRIBUTES, PHKEY, LPDWORD);
static LSTATUS (WINAPI *p_RegOpenKeyExA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
static LSTATUS (WINAPI *p_RegOpenKeyA)(HKEY, LPCSTR, PHKEY);
static LSTATUS (WINAPI *p_RegSetValueExA)(HKEY, LPCSTR, DWORD, DWORD, const BYTE *, DWORD);

/* Log the first rewrites (enough to see what the engine does) in test mode. */
static void trace(const char *what, const char *from, const char *to)
{
    if (!g_test) return;
    if (InterlockedIncrement(&g_logged) <= 300) hl_log("vfs: %s %s -> %s", what, from, to);
}

/* ---- write audit (test mode): logs\writes.log ----
 * Every call that can create/change/delete a file, once per (api, module,
 * final path): where it was asked for and where it really goes. Verdict:
 * MYGAMES, HLDIR (must never happen), NOOP (_mkdir of the existing HL dir) or
 * OTHER (outside both, e.g. %TEMP% or Steam's own logs). */
static HANDLE g_audit = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_audit_cs;
static unsigned g_audit_seen[4096];
static int g_audit_n;
static volatile LONG g_hl_writes; /* writes that still went into the HL dir (all modes) */

static unsigned fnv(unsigned h, const void *p, size_t n)
{
    const unsigned char *b = (const unsigned char *)p;
    while (n--) { h ^= *b++; h *= 16777619u; }
    return h;
}

static void audit_open(const wchar_t *mygames)
{
    wchar_t p[MAX_PATH];
    InitializeCriticalSection(&g_audit_cs);
    if (!g_test || !mygames || !*mygames) return;
    _snwprintf(p, MAX_PATH, L"%ls\\logs\\writes.log", mygames);
    g_audit = CreateFileW(p, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_audit != INVALID_HANDLE_VALUE) {
        static const char hdr[] = "# api\tmodule\tverdict\tactual path\trequested path\r\n";
        DWORD w;
        WriteFile(g_audit, hdr, sizeof hdr - 1, &w, NULL);
    }
}

static const char *module_of(const void *addr)
{
    static char ring[4][MAX_PATH];
    static volatile LONG idx;
    char *b = ring[(unsigned)InterlockedIncrement(&idx) & 3], *s;
    HMODULE m = NULL;
    if (!addr || !GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                     (LPCSTR)addr, &m) || !GetModuleFileNameA(m, b, MAX_PATH))
        return "-";
    s = strrchr(b, '\\');
    return s ? s + 1 : b;
}

/* actual: where the call goes; requested: what the caller asked (may equal actual). */
static int mkdir_of_hldir(const char *what, const wchar_t *full);
static void audit(const char *api, const char *mod, const wchar_t *actual, const wchar_t *requested)
{
    char line[2600];
    const char *verdict;
    unsigned h;
    int i, n;
    DWORD w;
    if (!actual || !*actual) return;
    if (actual[0] == L'\\' && actual[1] == L'\\' && (actual[2] == L'?' || actual[2] == L'.') && !(actual[4] && actual[5] == L':'))
        return; /* devices (HID, pipes), not files */
    if (mkdir_of_hldir(api, actual)) {
        verdict = "NOOP"; /* creating the existing HL dir itself */
    } else if (g_hldir[0] && hl_path_under(actual, g_hldir)) {
        verdict = "HLDIR";
        if (InterlockedIncrement(&g_hl_writes) <= 50)
            hl_log("vfs: WARNING %s (%s) writes into the Half-Life dir: %s", api, mod, hl_u8(actual));
    } else {
        verdict = g_mygames[0] && hl_path_under(actual, g_mygames) ? "MYGAMES" : "OTHER";
    }
    if (g_audit == INVALID_HANDLE_VALUE) return;
    h = fnv(2166136261u, api, strlen(api));
    h = fnv(h, mod, strlen(mod));
    h = fnv(h, actual, wcslen(actual) * sizeof(wchar_t));
    EnterCriticalSection(&g_audit_cs);
    for (i = 0; i < g_audit_n; i++) if (g_audit_seen[i] == h) break;
    if (i == g_audit_n && g_audit_n < 4096) {
        g_audit_seen[g_audit_n++] = h;
        n = snprintf(line, sizeof line, "%s\t%s\t%s\t%s\t%s\r\n", api, mod, verdict, hl_u8(actual),
                     requested && wcscmp(requested, actual) ? hl_u8(requested) : "=");
        if (n > 0) WriteFile(g_audit, line, (DWORD)(n < (int)sizeof line ? n : (int)sizeof line - 1), &w, NULL);
    }
    LeaveCriticalSection(&g_audit_cs);
}

/* _mkdir/CreateDirectory of the HL dir itself (the engine creates every
 * component of "<HL>\hlmod\SAVE\"): it exists, so the call changes nothing. */
static int mkdir_of_hldir(const char *what, const wchar_t *full)
{
    size_t n = wcslen(g_hldir), m = wcslen(full);
    while (m > n && (full[m - 1] == L'\\' || full[m - 1] == L'/')) m--;
    return (strstr(what, "mkdir") || strstr(what, "CreateDirectory")) && m == n && hl_path_under(full, g_hldir);
}

/* A write below the HL dir that hl_vfs_map could not place (path too long) is
 * refused: it is sent to a name that cannot be created ('<' '>' are invalid). */
static void refused_path(wchar_t *out, size_t cap)
{
    _snwprintf(out, cap, L"%ls\\cache\\refused<>", g_mygames[0] ? g_mygames : L"C:");
    out[cap - 1] = 0;
}

/* exists() for hl_vfs_map: for a wildcard pattern (FindFirstFile) check its dir. */
static int path_exists(const wchar_t *p)
{
    wchar_t d[1024];
    const wchar_t *last = wcsrchr(p, L'\\');
    if (last && (wcschr(last, L'*') || wcschr(last, L'?'))) {
        size_t n = (size_t)(last - p);
        if (n >= 1024) return 0;
        wmemcpy(d, p, n);
        d[n] = 0;
        p = d;
    }
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

/* Creates the parent dirs of p, but only below My Games (never elsewhere). */
static void make_parents(const wchar_t *p)
{
    wchar_t d[1024];
    size_t i, base = wcslen(g_mygames);
    if (!base || !hl_path_under(p, g_mygames) || wcslen(p) >= 1024) return;
    wcscpy(d, p);
    for (i = base + 1; d[i]; i++) {
        if (d[i] != L'\\') continue;
        d[i] = 0;
        CreateDirectoryW(d, NULL);
        d[i] = L'\\';
    }
}

/* Maps an ANSI path through hl_vfs_map. Returns `buf` if rewritten, else `p`.
 * write!=0: the call creates/changes/deletes something. */
static const char *map_path(const char *p, char *buf, size_t cap, const char *what, int write)
{
    wchar_t w[1024], full[1024], out[1024];
    hl_vfs_cfg c;
    BOOL lossy = FALSE;
    DWORD n;
    if (!p || !*p || !g_hldir[0]) return p;
    if (!MultiByteToWideChar(CP_ACP, 0, p, -1, w, 1024)) return p;
    n = GetFullPathNameW(w, 1024, full, NULL);
    if (n == 0 || n >= 1024) return p;
    c.hldir = g_hldir;
    c.modroot = g_modroot;
    c.menu = g_menu;
    c.usercfg = g_usercfg;
    c.mygames = g_mygames;
    if (!hl_vfs_map(full, &c, write, path_exists, out, 1024)) {
        if (!write) return p;
        if (!hl_path_under(full, g_hldir)) { audit(what, "game", full, NULL); return p; }
        if (mkdir_of_hldir(what, full)) return p; /* the HL dir exists: creating it changes nothing */
        hl_log("vfs: REFUSED %s into the Half-Life dir (no My Games path for it): %s", what, hl_u8(full));
        refused_path(out, 1024);
    }
    if (write) make_parents(out);
    if (!WideCharToMultiByte(CP_ACP, 0, out, -1, buf, (int)cap, NULL, &lossy) || lossy) {
        /* My Games path not expressible in the ANSI code page (e.g. a user name with
         * such characters): use the 8.3 name of the (existing) parent dir. */
        wchar_t dir[1024], sh[1024], *slash;
        wcscpy(dir, out);
        slash = wcsrchr(dir, L'\\');
        lossy = TRUE;
        if (slash) {
            *slash = 0;
            if (GetShortPathNameW(dir, sh, 1024) && wcslen(sh) + wcslen(slash + 1) + 2 < 1024) {
                wcscat(sh, L"\\");
                wcscat(sh, slash + 1);
                lossy = FALSE;
                if (!WideCharToMultiByte(CP_ACP, 0, sh, -1, buf, (int)cap, NULL, &lossy)) lossy = TRUE;
            }
        }
        if (lossy) {
            hl_log("vfs: cannot express %s in the ANSI code page%s", hl_u8(out), write ? "; write refused" : "");
            if (!write) return p;
            if (cap > 0) { strncpy(buf, "<refused>", cap - 1); buf[cap - 1] = 0; }
        }
    }
    if (write) audit(what, "game", out, full);
    trace(what, p, buf);
    return buf;
}

static int mode_writes(const char *m) { return m && (strchr(m, 'w') || strchr(m, 'a') || strchr(m, '+')); }

static void *__cdecl my_fopen(const char *p, const char *m)
{
    char b[1024];
    return o_fopen(map_path(p, b, sizeof b, "fopen", mode_writes(m)), m);
}
static int __cdecl my_fopen_s(void **f, const char *p, const char *m)
{
    char b[1024];
    return o_fopen_s(f, map_path(p, b, sizeof b, "fopen_s", mode_writes(m)), m);
}
static int __cdecl my_open(const char *p, int fl, int pm)
{
    char b[1024];
    return o_open(map_path(p, b, sizeof b, "_open", (fl & 3) != 0 /* O_WRONLY|O_RDWR */), fl, pm);
}
static int __cdecl my_stat(const char *p, void *st)
{
    char b[1024];
    return o_stat(map_path(p, b, sizeof b, "_stat", 0), st);
}
static int __cdecl my_mkdir(const char *p)
{
    char b[1024];
    return o_mkdir(map_path(p, b, sizeof b, "_mkdir", 1));
}
static int __cdecl my_unlink(const char *p)
{
    char b[1024];
    return o_unlink(map_path(p, b, sizeof b, "_unlink", 1));
}
static int __cdecl my_rename(const char *a, const char *z)
{
    char b1[1024], b2[1024];
    return o_rename(map_path(a, b1, sizeof b1, "rename", 1), map_path(z, b2, sizeof b2, "rename", 1));
}
static int __cdecl my_chmod(const char *p, int m)
{
    char b[1024];
    return o_chmod(map_path(p, b, sizeof b, "_chmod", 1), m);
}
static intptr_t __cdecl my_findfirst(const char *p, void *d)
{
    char b[1024];
    return o_findfirst(map_path(p, b, sizeof b, "_findfirst", 0), d);
}
/* ---- Win32 file API (wide + ANSI): used by libcef/chromehtml/steam_api ---- */

static const wchar_t *map_pathw(const wchar_t *p, wchar_t *buf, size_t cap, const char *what, int write)
{
    wchar_t full[1024];
    hl_vfs_cfg c;
    DWORD n;
    if (!p || !*p || !g_hldir[0]) return p;
    if (p[0] == L'\\' && p[1] == L'\\' && (p[2] == L'?' || p[2] == L'.') && p[3] == L'\\') {
        /* \\?\C:\... is still a file path (map it); other device paths are not. */
        if (p[2] != L'?' || !p[4] || p[5] != L':' || wcslen(p + 4) >= 1024) return p;
        wcscpy(full, p + 4);
    } else {
        n = GetFullPathNameW(p, 1024, full, NULL);
        if (n == 0 || n >= 1024) return p;
    }
    c.hldir = g_hldir;
    c.modroot = g_modroot;
    c.menu = g_menu;
    c.usercfg = g_usercfg;
    c.mygames = g_mygames;
    if (!hl_vfs_map(full, &c, write, path_exists, buf, cap)) {
        if (!write) return p;
        if (!hl_path_under(full, g_hldir)) { audit(what, "game", full, NULL); return p; }
        if (mkdir_of_hldir(what, full)) return p;
        hl_log("vfs: REFUSED %s into the Half-Life dir (no My Games path for it): %s", what, hl_u8(full));
        refused_path(buf, cap);
    }
    if (write) { make_parents(buf); audit(what, "game", buf, full); }
    if (g_test && InterlockedIncrement(&g_logged) <= 300) hl_log("vfs: %s %s -> %s", what, hl_u8(p), hl_u8(buf));
    return buf;
}

static HANDLE (WINAPI *o_CreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static HANDLE (WINAPI *o_CreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static BOOL (WINAPI *o_CreateDirectoryW)(LPCWSTR, LPSECURITY_ATTRIBUTES);
static BOOL (WINAPI *o_CreateDirectoryA)(LPCSTR, LPSECURITY_ATTRIBUTES);
static BOOL (WINAPI *o_DeleteFileW)(LPCWSTR);
static BOOL (WINAPI *o_DeleteFileA)(LPCSTR);
static BOOL (WINAPI *o_RemoveDirectoryW)(LPCWSTR);
static BOOL (WINAPI *o_MoveFileExW)(LPCWSTR, LPCWSTR, DWORD);
static BOOL (WINAPI *o_MoveFileA)(LPCSTR, LPCSTR);
static DWORD (WINAPI *o_GetFileAttributesW)(LPCWSTR);
static DWORD (WINAPI *o_GetFileAttributesA)(LPCSTR);
static BOOL (WINAPI *o_GetFileAttributesExW)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
static HANDLE (WINAPI *o_FindFirstFileW)(LPCWSTR, LPWIN32_FIND_DATAW);
static HANDLE (WINAPI *o_FindFirstFileExW)(LPCWSTR, FINDEX_INFO_LEVELS, LPVOID, FINDEX_SEARCH_OPS, LPVOID, DWORD);
static HANDLE (WINAPI *o_FindFirstFileA)(LPCSTR, LPWIN32_FIND_DATAA);
static BOOL (WINAPI *o_FindNextFileW)(HANDLE, LPWIN32_FIND_DATAW);
static BOOL (WINAPI *o_FindNextFileA)(HANDLE, LPWIN32_FIND_DATAA);
static BOOL (WINAPI *o_FindClose)(HANDLE);
static BOOL (WINAPI *o_ReadFile)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
static DWORD (WINAPI *o_SetFilePointer)(HANDLE, LONG, PLONG, DWORD);
static BOOL (WINAPI *o_SetFilePointerEx)(HANDLE, LARGE_INTEGER, PLARGE_INTEGER, DWORD);
static DWORD (WINAPI *o_GetFileSize)(HANDLE, LPDWORD);
static BOOL (WINAPI *o_GetFileSizeEx)(HANDLE, PLARGE_INTEGER);
static BOOL (WINAPI *o_GetFileInformationByHandle)(HANDLE, LPBY_HANDLE_FILE_INFORMATION);
static BOOL (WINAPI *o_CloseHandle)(HANDLE);
static HANDLE (WINAPI *o_CreateFileMappingW)(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCWSTR);
static LPVOID (WINAPI *o_MapViewOfFile)(HANDLE, DWORD, DWORD, DWORD, SIZE_T);
static LPVOID (WINAPI *o_MapViewOfFileEx)(HANDLE, DWORD, DWORD, DWORD, SIZE_T, LPVOID);
static BOOL (WINAPI *o_UnmapViewOfFile)(LPCVOID);
static BOOL (WINAPI *o_GetFileAttributesExA)(LPCSTR, GET_FILEEX_INFO_LEVELS, LPVOID);

static int create_writes(DWORD access, DWORD disp)
{
    return (access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE)) != 0 ||
           disp == CREATE_ALWAYS || disp == CREATE_NEW || disp == TRUNCATE_EXISTING;
}

/* ---- archive-aware file layer (v3 repack: vanilla read-only in the exe) ----
 * All paths go through map_pathw/map_path first (mod files + My Games writes/
 * state), so the Win32 and CRT routes see the same virtual root. A read below
 * the HL dir that is not physically present (loader temp dir) is then served
 * from the repack archive by hlarc_* (mod before vanilla, writes stay in
 * My Games). */
static int is_archive_candidate(const wchar_t *q)
{
    DWORD a;
    if (!hlarc_active() || !q || !*q || !g_hldir[0]) return 0;
    if (!hl_path_under(q, g_hldir)) return 0;
    a = GetFileAttributesW(q);
    if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    return 1;
}

static HANDLE open_vfs_w(const wchar_t *p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t, const char *what)
{
    wchar_t b[1024];
    int write = create_writes(a, d);
    const wchar_t *q = map_pathw(p, b, 1024, what, write);
    if (!write && is_archive_candidate(q)) {
        HANDLE vh;
        if (hlarc_open(q, &vh)) return vh;
    }
    return o_CreateFileW(q, a, s, sa, d, f, t);
}
static HANDLE WINAPI my_CreateFileW(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t)
{
    return open_vfs_w(p, a, s, sa, d, f, t, "CreateFileW");
}
static HANDLE WINAPI my_CreateFileA(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t)
{
    wchar_t w[1024];
    if (!p || !MultiByteToWideChar(CP_ACP, 0, p, -1, w, 1024)) return o_CreateFileA(p, a, s, sa, d, f, t);
    return open_vfs_w(w, a, s, sa, d, f, t, "CreateFileA");
}
static BOOL WINAPI my_CreateDirectoryW(LPCWSTR p, LPSECURITY_ATTRIBUTES sa) { wchar_t b[1024]; return o_CreateDirectoryW(map_pathw(p, b, 1024, "CreateDirectoryW", 1), sa); }
static BOOL WINAPI my_CreateDirectoryA(LPCSTR p, LPSECURITY_ATTRIBUTES sa) { char b[1024]; return o_CreateDirectoryA(map_path(p, b, sizeof b, "CreateDirectoryA", 1), sa); }
static BOOL WINAPI my_DeleteFileW(LPCWSTR p) { wchar_t b[1024]; return o_DeleteFileW(map_pathw(p, b, 1024, "DeleteFileW", 1)); }
static BOOL WINAPI my_DeleteFileA(LPCSTR p) { char b[1024]; return o_DeleteFileA(map_path(p, b, sizeof b, "DeleteFileA", 1)); }
static BOOL WINAPI my_RemoveDirectoryW(LPCWSTR p) { wchar_t b[1024]; return o_RemoveDirectoryW(map_pathw(p, b, 1024, "RemoveDirectoryW", 1)); }
static BOOL WINAPI my_MoveFileExW(LPCWSTR a, LPCWSTR z, DWORD f)
{
    wchar_t b1[1024], b2[1024];
    return o_MoveFileExW(map_pathw(a, b1, 1024, "MoveFileExW", 1), z ? map_pathw(z, b2, 1024, "MoveFileExW", 1) : z, f);
}
static BOOL WINAPI my_MoveFileA(LPCSTR a, LPCSTR z)
{
    char b1[1024], b2[1024];
    return o_MoveFileA(map_path(a, b1, sizeof b1, "MoveFileA", 1), map_path(z, b2, sizeof b2, "MoveFileA", 1));
}

static DWORD attr_vfs_w(const wchar_t *p, const char *what)
{
    wchar_t b[1024];
    const wchar_t *q = map_pathw(p, b, 1024, what, 0);
    if (is_archive_candidate(q)) {
        DWORD a; uint64_t sz; FILETIME ft;
        if (hlarc_attr(q, &a, &sz, &ft)) return a;
    }
    return o_GetFileAttributesW(q);
}
static DWORD WINAPI my_GetFileAttributesW(LPCWSTR p) { return attr_vfs_w(p, "GetFileAttributesW"); }
static DWORD WINAPI my_GetFileAttributesA(LPCSTR p)
{
    wchar_t w[1024];
    if (!p || !MultiByteToWideChar(CP_ACP, 0, p, -1, w, 1024)) return o_GetFileAttributesA(p);
    return attr_vfs_w(w, "GetFileAttributesA");
}
static BOOL my_ex_w(const wchar_t *p, GET_FILEEX_INFO_LEVELS l, LPVOID i, const char *what)
{
    wchar_t b[1024];
    const wchar_t *q = map_pathw(p, b, 1024, what, 0);
    if (l == GetFileExInfoStandard && is_archive_candidate(q)) {
        DWORD a; uint64_t fsz; FILETIME ft;
        if (hlarc_attr(q, &a, &fsz, &ft)) {
            WIN32_FILE_ATTRIBUTE_DATA *d = (WIN32_FILE_ATTRIBUTE_DATA *)i;
            memset(d, 0, sizeof *d);
            d->dwFileAttributes = a;
            d->ftLastWriteTime = ft;
            d->nFileSizeHigh = (DWORD)(fsz >> 32);
            d->nFileSizeLow = (DWORD)fsz;
            return TRUE;
        }
    }
    return o_GetFileAttributesExW(q, l, i);
}
static BOOL WINAPI my_GetFileAttributesExW(LPCWSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID i)
{
    return my_ex_w(p, l, i, "GetFileAttributesExW");
}
static BOOL WINAPI my_GetFileAttributesExA(LPCSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID i)
{
    wchar_t w[1024];
    if (!p || !MultiByteToWideChar(CP_ACP, 0, p, -1, w, 1024)) return o_GetFileAttributesExA(p, l, i);
    return my_ex_w(w, l, i, "GetFileAttributesExA");
}

static void conv_find(const WIN32_FIND_DATAW *w, WIN32_FIND_DATAA *a)
{
    memset(a, 0, sizeof *a);
    a->dwFileAttributes = w->dwFileAttributes;
    a->ftCreationTime = w->ftCreationTime;
    a->ftLastAccessTime = w->ftLastAccessTime;
    a->ftLastWriteTime = w->ftLastWriteTime;
    a->nFileSizeHigh = w->nFileSizeHigh;
    a->nFileSizeLow = w->nFileSizeLow;
    WideCharToMultiByte(CP_ACP, 0, w->cFileName, -1, a->cFileName, MAX_PATH, NULL, NULL);
    WideCharToMultiByte(CP_ACP, 0, w->cAlternateFileName, -1, a->cAlternateFileName, 14, NULL, NULL);
}
static HANDLE find_first_w(const wchar_t *p, LPWIN32_FIND_DATAW d, const char *what)
{
    wchar_t b[1024];
    const wchar_t *q = map_pathw(p, b, 1024, what, 0);
    HANDLE h = o_FindFirstFileW(q, d);
    if (h == INVALID_HANDLE_VALUE && hlarc_active() && q && *q && hl_path_under(q, g_hldir)) {
        if (hlarc_find_first(q, d, &h)) return h;
    }
    return h;
}
static HANDLE WINAPI my_FindFirstFileW(LPCWSTR p, LPWIN32_FIND_DATAW d)
{
    return find_first_w(p, d, "FindFirstFileW");
}
static HANDLE WINAPI my_FindFirstFileA(LPCSTR p, LPWIN32_FIND_DATAA d)
{
    char b[1024];
    const char *q = map_path(p, b, sizeof b, "FindFirstFileA", 0);
    HANDLE h = o_FindFirstFileA(q, d);
    if (h == INVALID_HANDLE_VALUE && hlarc_active() && q && *q) {
        wchar_t w[1024];
        if (MultiByteToWideChar(CP_ACP, 0, q, -1, w, 1024) && hl_path_under(w, g_hldir)) {
            WIN32_FIND_DATAW wd;
            HANDLE vh;
            if (hlarc_find_first(w, &wd, &vh)) { conv_find(&wd, d); return vh; }
        }
    }
    return h;
}
static HANDLE WINAPI my_FindFirstFileExW(LPCWSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS s, LPVOID f, DWORD fl)
{
    wchar_t b[1024];
    const wchar_t *q = map_pathw(p, b, 1024, "FindFirstFileExW", 0);
    HANDLE h = o_FindFirstFileExW(q, l, d, s, f, fl);
    if (h == INVALID_HANDLE_VALUE && hlarc_active() && q && *q && hl_path_under(q, g_hldir)) {
        WIN32_FIND_DATAW wd;
        if (hlarc_find_first(q, &wd, &h)) {
            if (d && (l == FindExInfoStandard || l == FindExInfoBasic)) memcpy(d, &wd, sizeof wd);
            return h;
        }
    }
    return h;
}
static HANDLE WINAPI my_FindFirstFileExA(LPCSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS s, LPVOID f, DWORD fl)
{
    char b[1024];
    const char *q = map_path(p, b, sizeof b, "FindFirstFileExA", 0);
    HANDLE h = o_FindFirstFileA(q, (LPWIN32_FIND_DATAA)d);
    if (h == INVALID_HANDLE_VALUE && hlarc_active() && q && *q) {
        wchar_t w[1024];
        if (MultiByteToWideChar(CP_ACP, 0, q, -1, w, 1024) && hl_path_under(w, g_hldir)) {
            WIN32_FIND_DATAW wd;
            HANDLE vh;
            if (hlarc_find_first(w, &wd, &vh)) { if (d && l == FindExInfoStandard) conv_find(&wd, (LPWIN32_FIND_DATAA)d); return vh; }
        }
    }
    (void)s; (void)f; (void)fl;
    return h;
}
static BOOL WINAPI my_FindNextFileW(HANDLE h, LPWIN32_FIND_DATAW d)
{
    if (hlarc_is_find(h)) return hlarc_find_next(h, d) ? TRUE : FALSE;
    return o_FindNextFileW(h, d);
}
static BOOL WINAPI my_FindNextFileA(HANDLE h, LPWIN32_FIND_DATAA d)
{
    if (hlarc_is_find(h)) {
        WIN32_FIND_DATAW wd;
        if (!hlarc_find_next(h, &wd)) return FALSE;
        conv_find(&wd, d);
        return TRUE;
    }
    return o_FindNextFileA(h, d);
}
static BOOL WINAPI my_FindClose(HANDLE h)
{
    if (hlarc_find_close(h)) return TRUE;
    return o_FindClose(h);
}
static BOOL WINAPI my_CloseHandle(HANDLE h)
{
    if (hlarc_close(h)) return TRUE;
    return o_CloseHandle(h);
}
static BOOL WINAPI my_ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov)
{
    if (hlarc_is_handle(h)) {
        DWORD g = 0;
        BOOL ok = hlarc_read(h, buf, n, &g) ? TRUE : FALSE;
        if (got) *got = g;
        return ok;
    }
    return o_ReadFile(h, buf, n, got, ov);
}
static DWORD WINAPI my_SetFilePointer(HANDLE h, LONG dist, PLONG high, DWORD method)
{
    if (hlarc_is_handle(h)) {
        int64_t d = (int64_t)dist, np = 0;
        if (high) d |= ((int64_t)*high << 32);
        if (!hlarc_seek(h, d, method, &np)) return INVALID_SET_FILE_POINTER;
        if (high) *high = (LONG)((uint64_t)np >> 32);
        return (DWORD)((uint64_t)np & 0xFFFFFFFFu);
    }
    return o_SetFilePointer(h, dist, high, method);
}
static BOOL WINAPI my_SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER np, DWORD method)
{
    if (hlarc_is_handle(h)) {
        int64_t r = 0;
        if (!hlarc_seek(h, dist.QuadPart, method, &r)) return FALSE;
        if (np) np->QuadPart = r;
        return TRUE;
    }
    return o_SetFilePointerEx(h, dist, np, method);
}
static DWORD WINAPI my_GetFileSize(HANDLE h, LPDWORD high)
{
    if (hlarc_is_handle(h)) {
        uint64_t sz = 0;
        if (!hlarc_size(h, &sz)) return INVALID_FILE_SIZE;
        if (high) *high = (DWORD)(sz >> 32);
        return (DWORD)(sz & 0xFFFFFFFFu);
    }
    return o_GetFileSize(h, high);
}
static BOOL WINAPI my_GetFileSizeEx(HANDLE h, PLARGE_INTEGER sz)
{
    if (hlarc_is_handle(h)) {
        uint64_t s = 0;
        if (!hlarc_size(h, &s)) return FALSE;
        sz->QuadPart = (LONGLONG)s;
        return TRUE;
    }
    return o_GetFileSizeEx(h, sz);
}
static BOOL WINAPI my_GetFileInformationByHandle(HANDLE h, LPBY_HANDLE_FILE_INFORMATION info)
{
    if (hlarc_is_handle(h)) return hlarc_info(h, info) ? TRUE : FALSE;
    return o_GetFileInformationByHandle(h, info);
}

/* hw.dll (fase 0: one call site, 0x101e12b0): OpenFile(path, &ofs, OF_READ),
 * then CreateFileMappingA(PAGE_READONLY) + MapViewOfFile(FILE_MAP_READ) on that
 * handle. Read-only today, but mapped like every other open so the read sees the
 * same file as fopen would, and a write/create/delete style can never reach the
 * HL dir. */
static HFILE (WINAPI *o_OpenFile)(LPCSTR, LPOFSTRUCT, UINT);
static HANDLE (WINAPI *o_CreateFileMappingA)(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCSTR);
static HFILE WINAPI my_OpenFile(LPCSTR p, LPOFSTRUCT ofs, UINT style)
{
    char b[1024];
    int write = (style & (OF_WRITE | OF_READWRITE | OF_CREATE | OF_DELETE)) != 0;
    return o_OpenFile(map_path(p, b, sizeof b, "OpenFile", write), ofs, style);
}
static HANDLE WINAPI my_CreateFileMappingA(HANDLE f, LPSECURITY_ATTRIBUTES sa, DWORD prot, DWORD hi, DWORD lo, LPCSTR name)
{
    DWORD base = prot & 0xff;
    if (hlarc_is_handle(f)) {
        HANDLE m = NULL;
        if (hlarc_create_map(f, &m)) return m;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    if (f && f != INVALID_HANDLE_VALUE &&
        (base == PAGE_READWRITE || base == PAGE_EXECUTE_READWRITE || base == PAGE_WRITECOPY || base == PAGE_EXECUTE_WRITECOPY)) {
        wchar_t p[1024];
        DWORD n = GetFinalPathNameByHandleW(f, p, 1024, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (n && n < 1024) {
            const wchar_t *q = (p[0] == L'\\' && p[1] == L'\\' && p[2] == L'?' && p[3] == L'\\') ? p + 4 : p;
            if (base == PAGE_READWRITE || base == PAGE_EXECUTE_READWRITE) audit("CreateFileMappingA", "game", q, NULL);
            else if (g_test) hl_log("vfs: CreateFileMappingA copy-on-write view of %s (file unchanged)", hl_u8(q));
        }
    }
    return o_CreateFileMappingA(f, sa, prot, hi, lo, name);
}
static HANDLE WINAPI my_CreateFileMappingW(HANDLE f, LPSECURITY_ATTRIBUTES sa, DWORD prot, DWORD hi, DWORD lo, LPCWSTR name)
{
    if (hlarc_is_handle(f)) {
        HANDLE m = NULL;
        if (hlarc_create_map(f, &m)) return m;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    return o_CreateFileMappingW(f, sa, prot, hi, lo, name);
}
static LPVOID WINAPI my_MapViewOfFile(HANDLE hMap, DWORD access, DWORD hi, DWORD lo, SIZE_T n)
{
    if (hlarc_is_map(hMap)) {
        uint64_t off = ((uint64_t)hi << 32) | lo;
        void *p = NULL;
        if (hlarc_map_view(hMap, off, n, &p)) return p;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    return o_MapViewOfFile(hMap, access, hi, lo, n);
}
static LPVOID WINAPI my_MapViewOfFileEx(HANDLE hMap, DWORD access, DWORD hi, DWORD lo, SIZE_T n, LPVOID base)
{
    if (hlarc_is_map(hMap)) {
        uint64_t off = ((uint64_t)hi << 32) | lo;
        void *p = NULL;
        if (hlarc_map_view(hMap, off, n, &p)) return p;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    return o_MapViewOfFileEx(hMap, access, hi, lo, n, base);
}
static BOOL WINAPI my_UnmapViewOfFile(LPCVOID p)
{
    if (hlarc_unmap((void *)p)) return TRUE;
    return o_UnmapViewOfFile(p);
}

#define K32(n) o_##n = (void *)GetProcAddress(k32, #n)
static void init_win32(HMODULE k32)
{
    K32(CreateFileW); K32(CreateFileA); K32(CreateDirectoryW); K32(CreateDirectoryA);
    K32(DeleteFileW); K32(DeleteFileA); K32(RemoveDirectoryW); K32(MoveFileExW); K32(MoveFileA);
    K32(GetFileAttributesW); K32(GetFileAttributesA); K32(GetFileAttributesExW); K32(GetFileAttributesExA);
    K32(FindFirstFileW); K32(FindFirstFileA); K32(FindFirstFileExW); K32(FindNextFileW); K32(FindNextFileA); K32(FindClose);
    K32(ReadFile); K32(SetFilePointer); K32(SetFilePointerEx); K32(GetFileSize); K32(GetFileSizeEx);
    K32(GetFileInformationByHandle); K32(CloseHandle);
    K32(CreateFileMappingW); K32(CreateFileMappingA); K32(MapViewOfFile); K32(MapViewOfFileEx); K32(UnmapViewOfFile);
    K32(OpenFile);
}

static const char *const k_file_dlls[] = {
    "kernel32.dll", "kernelbase.dll",
    "api-ms-win-core-file-l1-1-0.dll", "api-ms-win-core-file-l1-1-1.dll",
    "api-ms-win-core-file-l1-2-0.dll", "api-ms-win-core-file-l1-2-1.dll",
    "api-ms-win-core-file-l2-1-0.dll", "api-ms-win-core-handle-l1-1-0.dll",
    "api-ms-win-core-memory-l1-1-0.dll", "api-ms-win-core-memory-l1-1-1.dll"
};

static const struct { const char *name; void (*repl)(void); } g_proc_tab[] = {
    { "CreateFileW", (void (*)(void))my_CreateFileW }, { "CreateFileA", (void (*)(void))my_CreateFileA },
    { "CreateDirectoryW", (void (*)(void))my_CreateDirectoryW }, { "CreateDirectoryA", (void (*)(void))my_CreateDirectoryA },
    { "DeleteFileW", (void (*)(void))my_DeleteFileW }, { "DeleteFileA", (void (*)(void))my_DeleteFileA },
    { "RemoveDirectoryW", (void (*)(void))my_RemoveDirectoryW }, { "MoveFileExW", (void (*)(void))my_MoveFileExW },
    { "MoveFileA", (void (*)(void))my_MoveFileA },
    { "GetFileAttributesW", (void (*)(void))my_GetFileAttributesW }, { "GetFileAttributesA", (void (*)(void))my_GetFileAttributesA },
    { "GetFileAttributesExW", (void (*)(void))my_GetFileAttributesExW }, { "GetFileAttributesExA", (void (*)(void))my_GetFileAttributesExA },
    { "FindFirstFileW", (void (*)(void))my_FindFirstFileW }, { "FindFirstFileA", (void (*)(void))my_FindFirstFileA },
    { "FindFirstFileExW", (void (*)(void))my_FindFirstFileExW }, { "FindFirstFileExA", (void (*)(void))my_FindFirstFileExA },
    { "FindNextFileW", (void (*)(void))my_FindNextFileW }, { "FindNextFileA", (void (*)(void))my_FindNextFileA },
    { "FindClose", (void (*)(void))my_FindClose },
    { "ReadFile", (void (*)(void))my_ReadFile },
    { "SetFilePointer", (void (*)(void))my_SetFilePointer }, { "SetFilePointerEx", (void (*)(void))my_SetFilePointerEx },
    { "GetFileSize", (void (*)(void))my_GetFileSize }, { "GetFileSizeEx", (void (*)(void))my_GetFileSizeEx },
    { "GetFileInformationByHandle", (void (*)(void))my_GetFileInformationByHandle },
    { "CloseHandle", (void (*)(void))my_CloseHandle },
    { "CreateFileMappingW", (void (*)(void))my_CreateFileMappingW }, { "CreateFileMappingA", (void (*)(void))my_CreateFileMappingA },
    { "MapViewOfFile", (void (*)(void))my_MapViewOfFile }, { "MapViewOfFileEx", (void (*)(void))my_MapViewOfFileEx },
    { "UnmapViewOfFile", (void (*)(void))my_UnmapViewOfFile },
    { "OpenFile", (void (*)(void))my_OpenFile }
};

static int hook_file_api(HMODULE m)
{
    int n_ = 0, i, k;
    if (!g_vfs_ready) return 0;
    for (i = 0; i < (int)(sizeof k_file_dlls / sizeof *k_file_dlls); i++)
        for (k = 0; k < (int)(sizeof g_proc_tab / sizeof *g_proc_tab); k++)
            n_ += hl_iat_hook(m, k_file_dlls[i], g_proc_tab[k].name, (void *)g_proc_tab[k].repl, NULL);
    return n_;
}

/* GetProcAddress override for the engine blob (hw.dll is loaded by hand, so its
 * imports are resolved by hand): file API names from kernel32/kernelbase/api-sets
 * return our wrapper, so direct calls also go through the VFS + My Games redirect. */
void *hl_vfs_override_proc(HMODULE mod, const char *name)
{
    wchar_t fn[MAX_PATH];
    const wchar_t *base;
    int k;
    if (!g_hldir[0] || !mod || !name) return NULL;
    if (!GetModuleFileNameW(mod, fn, MAX_PATH)) return NULL;
    base = wcsrchr(fn, L'\\');
    base = base ? base + 1 : fn;
    if (_wcsicmp(base, L"kernel32.dll") != 0 && _wcsicmp(base, L"kernelbase.dll") != 0 &&
        _wcsnicmp(base, L"api-ms-win-core-file-", 21) != 0 && _wcsnicmp(base, L"api-ms-win-core-handle-", 23) != 0 &&
        _wcsnicmp(base, L"api-ms-win-core-memory-", 23) != 0)
        return NULL;
    for (k = 0; k < (int)(sizeof g_proc_tab / sizeof *g_proc_tab); k++)
        if (strcmp(g_proc_tab[k].name, name) == 0) return (void *)g_proc_tab[k].repl;
    return NULL;
}

/* Modules OUTSIDE the HL dir (ucrtbase, which does the real file work for every
 * fopen/_stat/_findfirst, including calls whose pointer came from GetProcAddress):
 * the same file layer + archive fallback, so both routes see the same virtual root. */
int hl_vfs_guard_module(HMODULE m)
{
    if (!g_vfs_ready || !o_CreateFileW) return 0;
    return hook_file_api(m);
}

/* ---- registry ---- */

static HKEY g_hive_key;
static CRITICAL_SECTION g_reg_cs;

static HKEY hive(void)
{
    LSTATUS r;
    EnterCriticalSection(&g_reg_cs);
    if (!g_hive_key && g_hive[0]) {
        r = RegLoadAppKeyW(g_hive, &g_hive_key, KEY_ALL_ACCESS, 0, 0);
        if (r != ERROR_SUCCESS) {
            hl_log("reg: RegLoadAppKey(%s) failed (%ld); Half-Life registry NOT redirected", hl_u8(g_hive), (long)r);
            g_hive[0] = 0; /* do not retry */
            g_hive_key = NULL;
        } else {
            HKEY hk;
            const char *vk = "5RP2E-EPH3K-BR3LG-KMGTE-FN8PY";
            if (p_RegCreateKeyExA && p_RegSetValueExA &&
                p_RegCreateKeyExA(g_hive_key, "Software\\Valve\\Half-Life\\Settings", 0, NULL, 0,
                                  KEY_ALL_ACCESS, NULL, &hk, NULL) == ERROR_SUCCESS) {
                if (p_RegSetValueExA(hk, "ValveKey", 0, REG_SZ, (const BYTE *)vk, (DWORD)strlen(vk) + 1) == ERROR_SUCCESS)
                    hl_log("reg: ValveKey seeded in the profile hive");
                {
                    wchar_t wb[32];
                    DWORD dw;
                    if (GetEnvironmentVariableW(L"HLMOD_SCR_W", wb, 32) > 0) {
                        dw = (DWORD)_wtoi(wb);
                        p_RegSetValueExA(hk, "ScreenWidth", 0, REG_DWORD, (const BYTE *)&dw, 4);
                    }
                    if (GetEnvironmentVariableW(L"HLMOD_SCR_H", wb, 32) > 0) {
                        dw = (DWORD)_wtoi(wb);
                        p_RegSetValueExA(hk, "ScreenHeight", 0, REG_DWORD, (const BYTE *)&dw, 4);
                    }
                    dw = 32;
                    p_RegSetValueExA(hk, "ScreenBPP", 0, REG_DWORD, (const BYTE *)&dw, 4);
                    if (GetEnvironmentVariableW(L"HLMOD_SCR_WIN", wb, 32) > 0) {
                        dw = (DWORD)_wtoi(wb);
                        p_RegSetValueExA(hk, "ScreenWindowed", 0, REG_DWORD, (const BYTE *)&dw, 4);
                    }
                    hl_log("reg: video settings seeded (ScreenWidth/ScreenHeight/ScreenBPP/ScreenWindowed)");
                }
                RegCloseKey(hk);
            }
            hl_log("reg: HKCU\\Software\\Valve\\Half-Life -> %s", hl_u8(g_hive));
        }
    }
    LeaveCriticalSection(&g_reg_cs);
    return g_hive_key;
}

int hl_vfs_video(hl_video *v)
{
    static const char *const name[4] = { "ScreenWidth", "ScreenHeight", "ScreenWindowed", "CrashInitializingVideoMode" };
    DWORD d[4] = { 0, 0, 0, 0 };
    HKEY k;
    int i, ok = 1;
    if (!g_hive_key || !p_RegOpenKeyExA ||
        p_RegOpenKeyExA(g_hive_key, "Software\\Valve\\Half-Life\\Settings", 0, KEY_READ, &k) != ERROR_SUCCESS) return 0;
    for (i = 0; i < 4; i++) {
        DWORD type = 0, n = sizeof(DWORD);
        if ((RegQueryValueExA(k, name[i], NULL, &type, (BYTE *)&d[i], &n) != ERROR_SUCCESS || type != REG_DWORD) && i < 3) ok = 0;
    }
    RegCloseKey(k);
    v->w = d[0];
    v->h = d[1];
    v->windowed = d[2];
    return !ok || !v->w || !v->h ? 0 : d[3] ? 1 : 2;
}

static HKEY reg_root(HKEY root, LPCSTR sub)
{
    HKEY h;
    if (root != HKEY_CURRENT_USER || !hl_reg_is_halflife(sub)) return root;
    h = hive();
    if (h && g_test && InterlockedIncrement(&g_logged) <= 300) hl_log("reg: redirected HKCU\\%s", sub);
    return h ? h : root;
}

static LSTATUS WINAPI my_RegCreateKeyExA(HKEY k, LPCSTR s, DWORD r, LPSTR c, DWORD o, REGSAM sam,
                                         LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disp)
{
    return p_RegCreateKeyExA(reg_root(k, s), s, r, c, o, sam, sa, out, disp);
}
static LSTATUS WINAPI my_RegOpenKeyExA(HKEY k, LPCSTR s, DWORD o, REGSAM sam, PHKEY out)
{
    return p_RegOpenKeyExA(reg_root(k, s), s, o, sam, out);
}
static LSTATUS WINAPI my_RegOpenKeyA(HKEY k, LPCSTR s, PHKEY out)
{
    return p_RegOpenKeyA(reg_root(k, s), s, out);
}

/* Process-wide inline hooks on the registry open/create APIs: the engine's
 * hw.dll is loaded by hand by hl.exe (blob, no PE module, no IAT), so its
 * registry calls are only reachable at the advapi32 export itself. */
int hl_vfs_inline_reg(void)
{
    HMODULE adv = GetModuleHandleA("advapi32.dll");
    int n = 0;
    if (!adv) adv = LoadLibraryA("advapi32.dll");
    if (!adv || !g_hive[0]) return 0;
    n += hl_inline_hook5((void *)GetProcAddress(adv, "RegOpenKeyA"), (void *)my_RegOpenKeyA, (void **)&p_RegOpenKeyA);
    n += hl_inline_hook5((void *)GetProcAddress(adv, "RegOpenKeyExA"), (void *)my_RegOpenKeyExA, (void **)&p_RegOpenKeyExA);
    n += hl_inline_hook5((void *)GetProcAddress(adv, "RegCreateKeyExA"), (void *)my_RegCreateKeyExA, (void **)&p_RegCreateKeyExA);
    p_RegSetValueExA = (void *)GetProcAddress(adv, "RegSetValueExA");
    hl_log("reg: inline hooks %d (RegOpenKeyA/ExA, RegCreateKeyExA)", n);
    return n;
}

/* ---- install ---- */

#define CRT_STDIO "api-ms-win-crt-stdio-l1-1-0.dll"
#define CRT_FS "api-ms-win-crt-filesystem-l1-1-0.dll"


void hl_vfs_init(const wchar_t *hldir, const wchar_t *modroot, const wchar_t *menu,
                 const wchar_t *mygames, int test)
{
    HMODULE crt = GetModuleHandleW(L"ucrtbase.dll");
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    HMODULE adv = LoadLibraryW(L"advapi32.dll"); /* already loaded by hl.exe; refcount only */
    DWORD n;
    g_test = test;
    InitializeCriticalSection(&g_reg_cs);
    if (hldir && *hldir) {
        wchar_t lb[MAX_PATH];
        n = GetFullPathNameW(hldir, MAX_PATH, g_hldir, NULL);
        if (n == 0 || n >= MAX_PATH) g_hldir[0] = 0;
        else {
            if (n > 3 && g_hldir[n - 1] == L'\\') g_hldir[n - 1] = 0;
            /* Long form: an 8.3 short TEMP (C:\Users\PATATT~1\...) never matches the
             * long paths the engine uses (cwd, GetModuleFileName), so the VFS would
             * silently ignore every file open. */
            n = GetLongPathNameW(g_hldir, lb, MAX_PATH);
            if (n > 0 && n < MAX_PATH) wcscpy(g_hldir, lb);
        }
    }
    if (modroot) {
        wchar_t lb[MAX_PATH];
        wcsncpy(g_modroot, modroot, MAX_PATH - 1);
        n = GetLongPathNameW(g_modroot, lb, MAX_PATH);
        if (n > 0 && n < MAX_PATH) wcscpy(g_modroot, lb);
    }
    if (menu) wcsncpy(g_menu, menu, MAX_PATH - 1);
    if (!GetEnvironmentVariableW(L"HLMOD_USERCFG", g_usercfg, MAX_PATH)) g_usercfg[0] = 0;
    if (mygames) wcsncpy(g_mygames, mygames, MAX_PATH - 1);
    audit_open(g_mygames);
    if (mygames && *mygames) _snwprintf(g_hive, MAX_PATH, L"%ls\\config\\registry.hiv", mygames);
    if (crt) {
        o_fopen = (void *)GetProcAddress(crt, "fopen");
        o_fopen_s = (void *)GetProcAddress(crt, "fopen_s");
        o_open = (void *)GetProcAddress(crt, "_open");
        o_stat = (void *)GetProcAddress(crt, "_stat64i32");
        o_mkdir = (void *)GetProcAddress(crt, "_mkdir");
        o_unlink = (void *)GetProcAddress(crt, "_unlink");
        o_rename = (void *)GetProcAddress(crt, "rename");
        o_chmod = (void *)GetProcAddress(crt, "_chmod");
        o_findfirst = (void *)GetProcAddress(crt, "_findfirst64i32");
    }
    init_win32(k32);
    if (adv) {
        o_RegCreateKeyExA = (void *)GetProcAddress(adv, "RegCreateKeyExA");
        o_RegOpenKeyExA = (void *)GetProcAddress(adv, "RegOpenKeyExA");
        o_RegOpenKeyA = (void *)GetProcAddress(adv, "RegOpenKeyA");
    }
    g_vfs_ready = o_FindFirstFileA != 0;
    if (!g_vfs_ready) hl_log("vfs: ucrtbase/kernel32 exports missing, file layer disabled");
    else if (!g_hldir[0] || !g_modroot[0]) { g_vfs_ready = 0; hl_log("vfs: HLMOD_HL_DIR/HLMOD_MOD_ROOT not set, file layer disabled"); }
    else {
        wchar_t ve[MAX_PATH];
        hl_log("vfs: %s\\hlmod -> %s\\hlmod%s%s", hl_u8(g_hldir), hl_u8(g_modroot),
               g_menu[0] ? ", GameMenu.res -> " : "", g_menu[0] ? hl_u8(g_menu) : "");
        if (GetEnvironmentVariableW(L"HLMOD_VFS_EXE", ve, MAX_PATH) > 0 && ve[0]) {
            g_arc_expected = 1;
            if (hlarc_init(ve, g_hldir)) hl_log("vfs: serving vanilla from repack exe %s (no unpack)", hl_u8(ve));
            else hl_log("vfs: WARNING repack exe %s could not be opened (vanilla must be on disk)", hl_u8(ve));
        } else {
            hl_log("vfs: HLMOD_VFS_EXE not set (vanilla on disk)");
        }
    }
}

/* Is the file layer really serving the game? The stub checks this (via a named
 * event dllmain.c sets) before it lets hl.exe run: without the archive the engine
 * cannot find valve\gfx.wad and only shows "W_LoadWadFile: couldn't load gfx.wad". */
int hl_vfs_serving(void)
{
    if (!g_vfs_ready) return 0;
    if (g_arc_expected) return hlarc_active();
    return 1;
}

int hl_vfs_hook_module(HMODULE m)
{
    int n = 0;
    if (g_vfs_ready) {
        if (o_fopen && o_fopen_s && o_open && o_stat && o_mkdir && o_unlink && o_rename && o_chmod && o_findfirst) {
        n += hl_iat_hook(m, CRT_STDIO, "fopen", (void *)my_fopen, NULL);
        n += hl_iat_hook(m, CRT_STDIO, "fopen_s", (void *)my_fopen_s, NULL);
        n += hl_iat_hook(m, CRT_STDIO, "_open", (void *)my_open, NULL);
        n += hl_iat_hook(m, CRT_FS, "_stat64i32", (void *)my_stat, NULL);
        n += hl_iat_hook(m, CRT_FS, "_mkdir", (void *)my_mkdir, NULL);
        n += hl_iat_hook(m, CRT_FS, "_unlink", (void *)my_unlink, NULL);
        n += hl_iat_hook(m, CRT_FS, "rename", (void *)my_rename, NULL);
        n += hl_iat_hook(m, CRT_FS, "_chmod", (void *)my_chmod, NULL);
        n += hl_iat_hook(m, CRT_FS, "_findfirst64i32", (void *)my_findfirst, NULL);
        }
        n += hook_file_api(m);
    }
    if (0 && o_RegCreateKeyExA && g_hive[0]) {
        n += hl_iat_hook(m, "advapi32.dll", "RegCreateKeyExA", (void *)my_RegCreateKeyExA, NULL);
        n += hl_iat_hook(m, "advapi32.dll", "RegOpenKeyExA", (void *)my_RegOpenKeyExA, NULL);
        n += hl_iat_hook(m, "advapi32.dll", "RegOpenKeyA", (void *)my_RegOpenKeyA, NULL);
    }
    return n;
}
