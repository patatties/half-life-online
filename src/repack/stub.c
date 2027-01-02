/* Half-Life.exe - stub van de single-file VFS-repack (non-Steam Half-Life,
 * 2005, engine 1.1.2.0 / build 3266 / protocol 47, KingSOFT "Half-Life - Non Steam").
 *
 *   Half-Life.exe = this stub and nothing else, so its code signature stays valid
 *   Half-Life.dat = [stub][mod zip][vanilla raw data][index][trailer 512]  (classic_format.h)
 *
 * Up to 0.7.4 Half-Life.exe was that whole file. An updater of that time still writes it as the
 * exe; the first start of the new stub gives the file the name Half-Life.dat and puts the stub in
 * its place (move_data_out). Where that is not possible the game keeps starting from the big exe.
 *
 * De vanilla staat RUW in dat bestand; de VFS in hlmod_hook.dll leest alles er rechtstreeks
 * uit. Bij elke start:
 *  1. trailer + index controleren (index-hash, grenzen, per bestand SHA-256);
 *  2. kijken of er een nieuwere release van patatties/half-life-online is (3 s):
 *     zip + checksums.txt + eventueel nieuwe stub downloaden, SHA-256 controleren en
 *     de exe in-place vervangen (draaiende exe -> .old, nieuwe exe ervoor, opnieuw
 *     starten). De vanilla-data in de exe blijft daarbij staan. Alleen-lezen map: de
 *     nieuwe mod-zip gaat naar cache\update\ en wordt van daar gebruikt;
 *  3. alleen de loader-subset (root-bestanden, gldrv, alle *.dll) + de mod-zip + de
 *     server-dll naar %TEMP%\Half-Life-online (snel, tientallen MB); de rest van de
 *     vanilla wordt NIET uitgepakt;
 *  4. hl.exe -game hlmod -nomaster -insecure (+ eigen argumenten) starten vanuit die
 *     tijdelijke map, hlmod_hook.dll injecteren (VFS: HLMOD_VFS_EXE = deze exe) en
 *     wachten; de tijdelijke map wordt daarna (ook na een crash: volgende start) weggegooid.
 * Niets naast de exe behalve de update zelf. Log: My Games\Half-Life\logs\stub.log
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "updater.h"
#include "classic_format.h"

enum { EXIT_BAD_BIN = 5, EXIT_UNPACK = 6, EXIT_SELF = 7, EXIT_HOOK = 8 };

#define SUMS_TIMEOUT_MS 9000 /* a whole answer; a server that says nothing gets 3 s */
#define DL_TIMEOUT_MS   120000
#define MAX_ZIP_BYTES  (64u << 20)
#define MAX_STUB_BYTES (16u << 20)
#define MAX_INDEX_BYTES (64u << 20)

static const char *k_repo_path = "/repos/patatties/half-life-online/releases/latest";
static const char *k_dl_prefix = "https://github.com/patatties/half-life-online/releases/download/";

static int g_test;

static void fail_msg(const wchar_t *title, const wchar_t *fmt, ...)
{
    wchar_t msg[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(msg, 2047, fmt, ap);
    va_end(ap);
    msg[2047] = 0;
    hl_log("ERROR: %s", hl_u8(msg));
    if (!g_test) MessageBoxW(NULL, msg, title, MB_OK | MB_ICONERROR);
}

static int file_exists(const wchar_t *p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static int dir_exists(const wchar_t *p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static int read_at(HANDLE f, uint64_t off, void *buf, DWORD n)
{
    OVERLAPPED o;
    DWORD got = 0;
    memset(&o, 0, sizeof o);
    o.Offset = (DWORD)off;
    o.OffsetHigh = (DWORD)(off >> 32);
    return ReadFile(f, buf, n, &got, &o) && got == n;
}

static int write_all(HANDLE f, const void *p, size_t n)
{
    const unsigned char *b = (const unsigned char *)p;
    while (n) {
        DWORD w, c = n > (1u << 30) ? (1u << 30) : (DWORD)n;
        if (!WriteFile(f, b, c, &w, NULL) || w != c) return 0;
        b += c;
        n -= c;
    }
    return 1;
}

static int write_file(const wchar_t *path, const void *p, size_t n)
{
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    int ok;
    if (f == INVALID_HANDLE_VALUE) return 0;
    ok = write_all(f, p, n);
    CloseHandle(f);
    if (!ok) DeleteFileW(path);
    return ok;
}

static char *read_small(const wchar_t *path)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    char *b = NULL;
    DWORD got, sz;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    sz = GetFileSize(f, NULL);
    if (sz < 65536 && (b = (char *)malloc(sz + 1)) != NULL) {
        if (ReadFile(f, b, sz, &got, NULL)) b[got] = 0;
        else { free(b); b = NULL; }
    }
    CloseHandle(f);
    return b;
}

static void append_arg(wchar_t *cmd, size_t cap, const wchar_t *a)
{
    size_t n = wcslen(cmd);
    int quote = !*a || wcspbrk(a, L" \t\"") != NULL;
    const wchar_t *p;
    if (n + 2 >= cap) return;
    if (n) cmd[n++] = L' ';
    if (quote) cmd[n++] = L'"';
    for (p = a; *p && n + 4 < cap; p++) {
        size_t bs = 0;
        while (*p == L'\\') { bs++; p++; }
        if (!*p) {
            size_t k;
            for (k = 0; k < (quote ? bs * 2 : bs) && n + 2 < cap; k++) cmd[n++] = L'\\';
            break;
        }
        if (*p == L'"') {
            size_t k;
            for (k = 0; k < bs * 2 + 1 && n + 2 < cap; k++) cmd[n++] = L'\\';
        } else {
            size_t k;
            for (k = 0; k < bs && n + 2 < cap; k++) cmd[n++] = L'\\';
        }
        cmd[n++] = *p;
    }
    if (quote && n + 1 < cap) cmd[n++] = L'"';
    cmd[n] = 0;
}

static void remove_dir(const wchar_t *dir)
{
    wchar_t pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    _snwprintf(pat, MAX_PATH, L"%ls\\*", dir);
    pat[MAX_PATH - 1] = 0;
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            wchar_t p[MAX_PATH];
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
            p[MAX_PATH - 1] = 0;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_dir(p);
            else { SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL); DeleteFileW(p); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    SetFileAttributesW(dir, FILE_ATTRIBUTE_NORMAL);
    RemoveDirectoryW(dir);
}

static const wchar_t *base_name(const wchar_t *p)
{
    const wchar_t *s = wcsrchr(p, L'\\');
    return s ? s + 1 : p;
}

/* ------------------------------------------------------ the exe itself --- */

typedef struct {
    wchar_t self[MAX_PATH];
    wchar_t dat[MAX_PATH]; /* the .dat next to the exe */
    int in_exe;            /* the game data is still in the exe itself (up to 0.7.4) */
    hlcp_trailer tr;       /* of the file that has the data: data_file() */
    uint64_t exe_size;
    HANDLE f;
    unsigned char *idx;
    size_t idx_size;
    hlcp_entry *e;
    int n;
} selfinfo;

static int read_entry(const selfinfo *s, int i, uint64_t off, void *buf, DWORD n)
{
    if (off + n > s->e[i].size) return 0;
    return read_at(s->f, s->tr.data_off + s->e[i].off + off, buf, n);
}

static int find_entry(const selfinfo *s, const char *rel)
{
    int i;
    for (i = 0; i < s->n; i++)
        if (_stricmp(s->e[i].path, rel) == 0) return i;
    return -1;
}

static const wchar_t *data_file(const selfinfo *s) { return s->in_exe ? s->self : s->dat; }

/* Opens a file that ends in a valid trailer. */
static HANDLE open_data(const wchar_t *file, hlcp_trailer *t, uint64_t *size)
{
    LARGE_INTEGER sz;
    uint8_t tb[HLCP_TRAILER_SIZE];
    HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_RANDOM_ACCESS, NULL);
    if (f == INVALID_HANDLE_VALUE) return f;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart >= HLCP_TRAILER_SIZE &&
        read_at(f, (uint64_t)sz.QuadPart - HLCP_TRAILER_SIZE, tb, sizeof tb) &&
        hlcp_trailer_read(tb, (uint64_t)sz.QuadPart, t)) {
        *size = (uint64_t)sz.QuadPart;
        return f;
    }
    CloseHandle(f);
    return INVALID_HANDLE_VALUE;
}

static int load_self(selfinfo *s, int verify)
{
    wchar_t *dot;
    uint32_t count = 0;
    size_t pos = HLCP_IDX_HDR_SIZE;
    int err = 0, i;
    char hex[65];
    memset(s, 0, sizeof *s);
    s->f = INVALID_HANDLE_VALUE;
    GetModuleFileNameW(NULL, s->self, MAX_PATH);
    if (wcslen(s->self) + 16 >= MAX_PATH) { fail_msg(L"Half-Life", L"The path is too long:\n%ls", s->self); return 0; }
    wcscpy(s->dat, s->self);
    dot = wcsrchr(s->dat, L'.');
    if (!dot || dot < base_name(s->dat)) dot = s->dat + wcslen(s->dat);
    wcscpy(dot, L".dat");
    /* The exe comes first: only an updater up to 0.7.4 (or a copy of such an exe) puts the data there, and then it
     * is newer than a .dat that is still next to it. */
    s->f = open_data(s->self, &s->tr, &s->exe_size);
    s->in_exe = s->f != INVALID_HANDLE_VALUE;
    if (!s->in_exe) {
        if (!file_exists(s->dat)) { /* somebody renamed the exe */
            wchar_t *b = (wchar_t *)base_name(s->dat);
            if ((size_t)(b - s->dat) + 16 < MAX_PATH) wcscpy(b, L"Half-Life.dat");
        }
        if (!file_exists(s->dat)) {
            fail_msg(L"Half-Life", L"The file with the game is missing:\n%ls\n\nHalf-Life.dat belongs next to "
                     L"Half-Life.exe: keep the two together.", s->dat);
            return 0;
        }
        s->f = open_data(s->dat, &s->tr, &s->exe_size);
        if (s->f == INVALID_HANDLE_VALUE) {
            fail_msg(L"Half-Life", L"The file with the game is damaged, incomplete or in use:\n%ls", s->dat);
            return 0;
        }
    }
    if (s->tr.index_size > MAX_INDEX_BYTES) { fail_msg(L"Half-Life", L"The game data is damaged (index too large)."); return 0; }
    s->idx_size = (size_t)s->tr.index_size;
    s->idx = (unsigned char *)malloc(s->idx_size);
    if (!s->idx || !read_at(s->f, s->tr.index_off, s->idx, (DWORD)s->idx_size)) {
        fail_msg(L"Half-Life", L"The game data is damaged (cannot read the file list).");
        return 0;
    }
    if (!hl_sha256_hex(s->idx, s->idx_size, hex) || strcmp(hex, s->tr.index_sha) != 0) {
        fail_msg(L"Half-Life", L"The game data is damaged (its file list does not match its hash).\n\n%ls", s->self);
        return 0;
    }
    if (!hlcp_idx_header_read(s->idx, &count)) { fail_msg(L"Half-Life", L"The game data is damaged (bad index header)."); return 0; }
    s->e = (hlcp_entry *)calloc(count ? count : 1, sizeof *s->e);
    if (!s->e) return 0;
    while (s->n < (int)count && hlcp_entry_next(s->idx, s->idx_size, &pos, &s->e[s->n], s->tr.data_size, &err))
        s->n++;
    if (err || s->n != (int)count || pos != s->idx_size) {
        fail_msg(L"Half-Life", L"The game data is damaged (bad file entry %d).\n\n%ls", s->n, s->self);
        return 0;
    }
    if (verify) {
        uint64_t total = 0;
        for (i = 0; i < s->n; i++) {
            unsigned char *buf = (unsigned char *)malloc((size_t)s->e[i].size + 1);
            if (!buf || !read_entry(s, i, 0, buf, (DWORD)s->e[i].size) ||
                !hl_sha256_hex(buf, (size_t)s->e[i].size, hex)) {
                free(buf);
                fail_msg(L"Half-Life", L"The game data is damaged (cannot read %hs).", s->e[i].path);
                return 0;
            }
            {
                uint8_t sha[32];
                int k;
                for (k = 0; k < 32; k++) {
                    unsigned v;
                    sscanf(hex + 2 * k, "%2x", &v);
                    sha[k] = (uint8_t)v;
                }
                if (memcmp(sha, s->e[i].sha, 32) != 0) {
                    free(buf);
                    fail_msg(L"Half-Life", L"The game data is damaged (SHA-256 mismatch for %hs).", s->e[i].path);
                    return 0;
                }
            }
            total += s->e[i].size;
            free(buf);
        }
        hl_log("verify: %d files, %llu bytes, all SHA-256 ok", s->n, (unsigned long long)total);
    }
    hl_log("%s: mod %s (%s), %llu bytes; stub %llu, mod %llu, data %llu, index %llu (%s, %d files)",
           hl_u8(base_name(data_file(s))), s->tr.mod_version,
           s->tr.mod_name, (unsigned long long)s->exe_size, (unsigned long long)s->tr.mod_off,
           (unsigned long long)s->tr.mod_size, (unsigned long long)s->tr.data_size,
           (unsigned long long)s->tr.index_size, s->tr.label, s->n);
    return 1;
}

static void close_self(selfinfo *s)
{
    if (s->f != INVALID_HANDLE_VALUE) CloseHandle(s->f);
    s->f = INVALID_HANDLE_VALUE;
    free(s->idx);
    free(s->e);
    s->idx = NULL;
    s->e = NULL;
}

static unsigned char *read_self_part(const selfinfo *s, uint64_t off, uint64_t len)
{
    unsigned char *b = (unsigned char *)malloc((size_t)len + 1);
    if (b && !read_at(s->f, off, b, (DWORD)len)) { free(b); b = NULL; }
    return b;
}

static int extract_entry_to_file(const selfinfo *s, int i, const wchar_t *dst)
{
    HANDLE o;
    unsigned char *buf;
    uint64_t off = 0;
    int ok = 1;
    wchar_t dir[MAX_PATH];
    wchar_t *slash;
    wcsncpy(dir, dst, MAX_PATH - 1);
    dir[MAX_PATH - 1] = 0;
    slash = wcsrchr(dir, L'\\');
    if (slash) { *slash = 0; hl_mkdirs(dir); *slash = L'\\'; }
    SetFileAttributesW(dst, FILE_ATTRIBUTE_NORMAL);
    o = CreateFileW(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (o == INVALID_HANDLE_VALUE) return 0;
    buf = (unsigned char *)malloc(1u << 20);
    if (!buf) { CloseHandle(o); return 0; }
    while (ok && off < s->e[i].size) {
        DWORD k = (DWORD)((s->e[i].size - off) > (1u << 20) ? (1u << 20) : (s->e[i].size - off));
        ok = read_entry(s, i, off, buf, k) && write_all(o, buf, k);
        off += k;
    }
    if (ok && s->e[i].mtime) {
        FILETIME ft;
        ft.dwLowDateTime = (DWORD)s->e[i].mtime;
        ft.dwHighDateTime = (DWORD)(s->e[i].mtime >> 32);
        SetFileTime(o, NULL, NULL, &ft);
    }
    free(buf);
    CloseHandle(o);
    if (!ok) DeleteFileW(dst);
    return ok;
}

/* ------------------------------------------------- loader subset unpack --- */

static int has_ext_ci(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n > e && _stricmp(name + n - e, ext) == 0;
}

/* What Windows / the engine needs on real disk before the VFS hooks can serve
 * the rest: root-level files (hl.exe, renderer hw.dll/sw.dll, FileSystem_*.dll,
 * vgui*, Steam/mss32/...), gldrv\ and every *.dll in the tree (client.dll,
 * GameUI.dll, hl.dll, platform DLLs, addons). Everything else stays in the exe. */
static int is_loader_file(const char *rel)
{
    if (!strchr(rel, '\\')) return 1;
    if (_strnicmp(rel, "gldrv\\", 6) == 0) return 1;
    if (has_ext_ci(rel, ".dll")) return 1;
    return 0;
}

static int extract_loader(const selfinfo *s, const wchar_t *dir)
{
    int i, count = 0, bad = 0;
    uint64_t bytes = 0;
    DWORD t0 = GetTickCount();
    for (i = 0; i < s->n; i++) {
        wchar_t rel[HLCP_MAX_PATH + 1], dst[MAX_PATH];
        if (!is_loader_file(s->e[i].path)) continue;
        MultiByteToWideChar(CP_UTF8, 0, s->e[i].path, -1, rel, HLCP_MAX_PATH + 1);
        _snwprintf(dst, MAX_PATH, L"%ls\\%ls", dir, rel);
        dst[MAX_PATH - 1] = 0;
        if (wcslen(dir) + strlen(s->e[i].path) + 2 >= MAX_PATH) {
            fail_msg(L"Half-Life", L"The path to the temp folder is too long for Half-Life:\n%ls", dir);
            return 0;
        }
        if (!extract_entry_to_file(s, i, dst)) {
            hl_log("loader: cannot extract %s", s->e[i].path);
            bad++;
        } else {
            count++;
            bytes += s->e[i].size;
        }
    }
    hl_log("loader: %d files (%d failed), %llu bytes extracted to %s in %lu ms", count, bad,
           (unsigned long long)bytes, hl_u8(dir), (unsigned long)GetTickCount() - t0);
    return bad == 0;
}

/* Mod zip -> loader dir (hlmod\liblist.gam, autoexec.cfg, hlmod_hook.dll). */
static int extract_mod(const unsigned char *zip, size_t len, const char *sha, const wchar_t *dir)
{
    char got[65];
    wchar_t zpath[MAX_PATH];
    if (!hl_sha256_hex(zip, len, got) || strcmp(got, sha) != 0) {
        fail_msg(L"Half-Life", L"The mod part of Half-Life.exe is damaged (SHA-256 mismatch).");
        return 0;
    }
    _snwprintf(zpath, MAX_PATH, L"%ls\\mod.zip", dir);
    if (!write_file(zpath, zip, len) || !hl_extract_zip(zpath, dir)) {
        DeleteFileW(zpath);
        fail_msg(L"Half-Life", L"Could not unpack the mod part to\n%ls", dir);
        return 0;
    }
    DeleteFileW(zpath);
    hl_log("mod: %s unpacked into %s", sha[0] ? sha : "?", hl_u8(dir));
    return 1;
}

/* the engine's gamedll is not found under valve\dlls; old stub copied it into
 * hlmod\dlls\hl.dll. Now from the archive into the temp loader dir. */
static int link_server_dll(const selfinfo *s, const wchar_t *dir)
{
    int idx = find_entry(s, "valve\\dlls\\hl.dll");
    wchar_t dst[MAX_PATH];
    if (idx < 0) return 0;
    _snwprintf(dst, MAX_PATH, L"%ls\\hlmod\\dlls\\hl.dll", dir);
    if (file_exists(dst)) return 1;
    if (!extract_entry_to_file(s, idx, dst)) { hl_log("mod: could not link hlmod/dlls/hl.dll"); return 0; }
    hl_log("mod: valve\\dlls\\hl.dll linked into hlmod/dlls/hl.dll");
    return 1;
}

/* --------------------------------------------------------- own files --- */

/* One start at a time changes the files next to the exe. NULL = another one is busy. */
static HANDLE lock_files(const selfinfo *s, DWORD ms)
{
    wchar_t name[64];
    unsigned h = 2166136261u;
    const wchar_t *c;
    HANDLE m;
    DWORD r;
    for (c = s->self; *c; c++) h = (h ^ (unsigned)towlower(*c)) * 16777619u;
    _snwprintf(name, 64, L"Local\\hlmod_files_%08x", h);
    m = CreateMutexW(NULL, FALSE, name);
    if (!m) return NULL;
    r = WaitForSingleObject(m, ms);
    if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) return m;
    CloseHandle(m);
    return NULL;
}
static void unlock_files(HANDLE m)
{
    ReleaseMutex(m);
    CloseHandle(m);
}

/* A sync client or virus scanner can hold a file that was just written for a moment: try for about 2 seconds. */
static int rename_over(const wchar_t *from, const wchar_t *to)
{
    int i;
    for (i = 0;; i++) {
        DWORD e;
        if (MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING)) return 1;
        e = GetLastError();
        if (i == 9 || (e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION && e != ERROR_LOCK_VIOLATION)) {
            hl_log("files: cannot rename %s", hl_u8(from));
            hl_log("files:   to %s (%lu)", hl_u8(to), e);
            return 0;
        }
        Sleep(50 + 30 * i);
    }
}

/* Is the open file f the file with this name? */
static int same_file(HANDLE f, const wchar_t *path)
{
    BY_HANDLE_FILE_INFORMATION a, b;
    int ok;
    HANDLE g = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (g == INVALID_HANDLE_VALUE) return 0;
    ok = GetFileInformationByHandle(f, &a) && GetFileInformationByHandle(g, &b) &&
         a.dwVolumeSerialNumber == b.dwVolumeSerialNumber && a.nFileIndexHigh == b.nFileIndexHigh &&
         a.nFileIndexLow == b.nFileIndexLow;
    CloseHandle(g);
    return ok;
}

/* Windows gives a name away only when nobody has the file open, so our own hold on the data must go for a moment. */
static void let_go(selfinfo *s)
{
    CloseHandle(s->f);
    s->f = INVALID_HANDLE_VALUE;
}
static int hold_again(selfinfo *s)
{
    hlcp_trailer t;
    int i;
    for (i = 0; i < 10; i++) {
        s->f = open_data(data_file(s), &t, &s->exe_size);
        if (s->f != INVALID_HANDLE_VALUE) return 1;
        Sleep(50 + 30 * i);
    }
    hl_log("files: cannot open %s again (%lu)", hl_u8(data_file(s)), GetLastError());
    return 0;
}

/* Writes a small new file (a stub), on the disk for real, and reads it back. */
static int write_new(const wchar_t *path, const unsigned char *p, size_t n)
{
    unsigned char *back = (unsigned char *)malloc(n + 1);
    HANDLE f = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD e = GetLastError();
    int ok = f != INVALID_HANDLE_VALUE;
    if (ok) {
        ok = back && write_all(f, p, n) && FlushFileBuffers(f) && read_at(f, 0, back, (DWORD)n) && memcmp(back, p, n) == 0;
        if (!ok) e = GetLastError();
        CloseHandle(f);
        if (!ok) DeleteFileW(path);
    }
    free(back);
    if (!ok) hl_log("files: cannot write %s (%lu)", hl_u8(path), e);
    return ok;
}

/* The running exe can get another name but cannot be deleted, and the start before an update still runs while it
 * waits for the new one: so there are a few names for it. */
#define OLD_NAMES 4
static void old_name(const wchar_t *exe, int i, wchar_t out[MAX_PATH])
{
    if (i) _snwprintf(out, MAX_PATH, L"%ls.old%d", exe, i);
    else _snwprintf(out, MAX_PATH, L"%ls.old", exe);
    out[MAX_PATH - 1] = 0;
}

/* Removes what an update left behind. */
static void clean_up(const selfinfo *s)
{
    wchar_t p[MAX_PATH];
    int i;
    HANDLE m = lock_files(s, 0);
    if (!m) return;
    for (i = 0; i < OLD_NAMES; i++) {
        old_name(s->self, i, p);
        if (!file_exists(p)) continue;
        if (DeleteFileW(p)) hl_log("update: removed %s", hl_u8(p));
        else hl_log("update: %s still in use, removed next time", hl_u8(p));
    }
    _snwprintf(p, MAX_PATH, L"%ls.new", s->self);
    DeleteFileW(p);
    _snwprintf(p, MAX_PATH, L"%ls.new", s->dat);
    DeleteFileW(p);
    _snwprintf(p, MAX_PATH, L"%ls.old", s->dat);
    DeleteFileW(p);
    unlock_files(m);
}

/* nw becomes the exe; the running one keeps the name that comes back in old. Windows replaces the name of a running
 * exe in one step as soon as the file has a second name, so there is an exe at every moment. A disk without hard
 * links (exFAT) gets two renames, as before. */
static int swap_exe(const wchar_t *exe, const wchar_t *nw, wchar_t old[MAX_PATH])
{
    int i;
    for (i = 0; i < OLD_NAMES; i++) {
        old_name(exe, i, old);
        if (DeleteFileW(old) || GetLastError() == ERROR_FILE_NOT_FOUND) break;
    }
    if (i == OLD_NAMES) { hl_log("update: all names for the old exe are in use"); return 0; }
    if (CreateHardLinkW(old, exe, NULL)) {
        if (rename_over(nw, exe)) return 1;
        DeleteFileW(old);
        return 0;
    }
    if (!rename_over(exe, old)) return 0;
    if (rename_over(nw, exe)) return 1;
    rename_over(old, exe);
    return 0;
}

/* An updater up to 0.7.4 writes [new stub][game data] as the exe, and data behind a signature makes it worthless.
 * So at its first start the new stub sees data behind itself. Then
 *   1. the stub alone goes to <exe>.new: byte for byte the file of the release;
 *   2. the big file gets <name>.dat as its second name: no copy, no extra space, all offsets stay right;
 *   3. <exe>.new takes the name of the exe, in one step; the big file is only the .dat from then on.
 * Stopped after 1 or 2, the exe is still the big file and the next start does it again. Not possible (read-only
 * folder, a disk without hard links, a .dat of somebody else): the game starts from the big exe, as it always did. */
static void move_data_out(selfinfo *s)
{
    wchar_t nexe[MAX_PATH], ndat[MAX_PATH];
    unsigned char *stub;
    HANDLE m;
    int ok = 1;
    if (!s->in_exe) return;
    m = lock_files(s, 10000);
    if (!m) { hl_log("files: another start is busy; the game data stays in the exe for now"); return; }
    if (!same_file(s->f, s->self)) { /* another start did it while this one was waiting */
        if (same_file(s->f, s->dat)) s->in_exe = 0;
        unlock_files(m);
        return;
    }
    _snwprintf(nexe, MAX_PATH, L"%ls.new", s->self);
    _snwprintf(ndat, MAX_PATH, L"%ls.new", s->dat);
    if (GetFileAttributesW(s->dat) != INVALID_FILE_ATTRIBUTES && !same_file(s->f, s->dat)) {
        hlcp_trailer t;
        uint64_t n;
        HANDLE f = open_data(s->dat, &t, &n);
        if (f == INVALID_HANDLE_VALUE) {
            hl_log("files: %s is not a file of this game and stays as it is", hl_u8(s->dat));
            ok = 0;
        } else CloseHandle(f);
    }
    if (ok) {
        stub = read_self_part(s, 0, s->tr.mod_off);
        ok = stub && write_new(nexe, stub, (size_t)s->tr.mod_off);
        free(stub);
    }
    if (ok && !same_file(s->f, s->dat)) {
        DeleteFileW(ndat);
        if (!CreateHardLinkW(ndat, s->self, NULL)) {
            hl_log("files: no second name for the exe here (%lu)", GetLastError());
            ok = 0;
        } else ok = rename_over(ndat, s->dat);
        if (!ok) DeleteFileW(ndat);
    }
    /* never let go of the big exe before the .dat is that very file */
    if (ok && same_file(s->f, s->dat)) {
        let_go(s);
        ok = rename_over(nexe, s->self);
        s->in_exe = !ok;
        if (hold_again(s) && !ok && same_file(s->f, s->dat)) DeleteFileW(s->dat); /* only its second name */
    } else ok = 0;
    if (ok) {
        hl_log("files: the game data is now %s; the exe is the released starter again (%llu bytes)", hl_u8(s->dat),
               (unsigned long long)s->tr.mod_off);
    } else {
        DeleteFileW(nexe);
        hl_log("files: the game data stays in the exe for now");
    }
    unlock_files(m);
}

/* ------------------------------------------------------------ update --- */

/* Nieuwere mod, bewaard in cache\update\ omdat de exe-map alleen-lezen is. */
typedef struct {
    char version[48], sha[65], name[128];
    wchar_t path[MAX_PATH];
} pending_mod;

static int load_pending(const wchar_t *mygames, pending_mod *p)
{
    wchar_t f[MAX_PATH];
    char *t, *l, *ctx = NULL;
    memset(p, 0, sizeof *p);
    _snwprintf(f, MAX_PATH, L"%ls\\cache\\update\\pending.txt", mygames);
    if (!(t = read_small(f))) return 0;
    for (l = strtok_s(t, "\r\n", &ctx); l; l = strtok_s(NULL, "\r\n", &ctx)) {
        if (!strncmp(l, "version=", 8)) snprintf(p->version, sizeof p->version, "%s", l + 8);
        else if (!strncmp(l, "sha256=", 7)) snprintf(p->sha, sizeof p->sha, "%s", l + 7);
        else if (!strncmp(l, "name=", 5)) snprintf(p->name, sizeof p->name, "%s", l + 5);
    }
    free(t);
    if (!p->version[0] || strlen(p->sha) != 64 || !p->name[0] || strpbrk(p->name, "\\/:") || strstr(p->name, "..")) return 0;
    _snwprintf(p->path, MAX_PATH, L"%ls\\cache\\update\\%hs", mygames, p->name);
    return file_exists(p->path);
}

static int url_allowed(const char *url, const char *test_base)
{
    if (hl_update_knows(url)) return 1; /* from the signed list */
    if (test_base) return strncmp(url, test_base, strlen(test_base)) == 0;
    return strncmp(url, k_dl_prefix, strlen(k_dl_prefix)) == 0;
}

/* A downloaded stub replaces the running exe and is started next, so it must
 * be a real PE image. MZ + a minimum size is not enough: check the DOS header
 * pointer, the PE\0\0 signature, the COFF header and the optional header
 * (magic + section table bounds). Anything else is rejected, and with it the
 * whole update. */
static int valid_stub_pe(const unsigned char *b, size_t n)
{
    uint32_t pe_off, opt_size;
    uint16_t machine, sections, opt_magic;
    if (!b || n < 0x40 || b[0] != 'M' || b[1] != 'Z') return 0;
    pe_off = hlcp_get32(b + 0x3c);
    if (pe_off < 0x40 || pe_off > n || n - pe_off < 24) return 0;
    if (memcmp(b + pe_off, "PE\0\0", 4) != 0) return 0;
    machine = (uint16_t)(b[pe_off + 4] | (b[pe_off + 5] << 8));
    sections = (uint16_t)(b[pe_off + 6] | (b[pe_off + 7] << 8));
    opt_size = (uint16_t)(b[pe_off + 20] | (b[pe_off + 21] << 8));
    if (machine != 0x014c && machine != 0x8664) return 0; /* x86 / x64 */
    if (sections == 0 || sections > 96 || opt_size < 0xE0) return 0;
    if ((size_t)pe_off + 24 + opt_size > n) return 0;
    if ((size_t)pe_off + 24 + opt_size + (size_t)sections * 40 > n) return 0;
    opt_magic = (uint16_t)(b[pe_off + 24] | (b[pe_off + 25] << 8));
    if (opt_magic == 0x010b) {
        if (opt_size < 0xE0) return 0; /* PE32 */
    } else if (opt_magic == 0x020b) {
        if (opt_size < 0xF0) return 0; /* PE32+ */
    } else {
        return 0;
    }
    return 1;
}

typedef struct {
    char version[48], name[128], sha[65];
    unsigned char *zip;
    size_t zip_len;
    unsigned char *stub; /* NULL = huidige stub houden */
    size_t stub_len;
} new_release;

static int fetch_update(const char *cur_version, const wchar_t *mygames, new_release *r)
{
    char api[300], *test_base = NULL, envbuf[256], want[65], got[65], swant[65];
    unsigned char *sums = NULL;
    char *body = NULL;
    wchar_t cache[MAX_PATH];
    size_t slen;
    hl_release rel;
    hl_semver cur, latest;
    memset(r, 0, sizeof *r);
#ifdef HLMOD_DEV_HOOKS
    if (GetEnvironmentVariableA("HLMOD_UPDATE_API", envbuf, sizeof envbuf) > 0 && envbuf[0]) {
        if (!strncmp(envbuf, "http://127.0.0.1:", 17) || !strncmp(envbuf, "http://localhost:", 17)) {
            test_base = envbuf;
            hl_log("update: TEST api override %s", envbuf);
        } else {
            hl_log("update: ignoring HLMOD_UPDATE_API (only http://127.0.0.1:/localhost: allowed)");
        }
    }
#else
    if (GetEnvironmentVariableA("HLMOD_UPDATE_API", envbuf, sizeof envbuf) > 0 && envbuf[0])
        hl_log("update: ignoring HLMOD_UPDATE_API (test hook is dev-only; release build always uses GitHub)");
#endif
    snprintf(api, sizeof api, "%s%s", test_base ? test_base : "https://api.github.com", k_repo_path);
    if (!hl_semver_parse(cur_version, &cur)) { hl_log("update: bad current version %s", cur_version); return 0; }
    _snwprintf(cache, MAX_PATH, L"%ls\\cache", mygames);
    cache[MAX_PATH - 1] = 0;
    if (!hl_update_feed(cache, api, &body)) {
        hl_log("update: no answer from the update list or GitHub - starting with the current mod %s", cur_version);
        return 0;
    }
    if (!hl_release_parse(body, &rel) || !hl_semver_parse(rel.tag, &latest)) {
        hl_log("update: latest release has no usable tag/zip/checksums.txt");
        free(body);
        return 0;
    }
    free(body);
    if (hl_semver_compare(&latest, &cur) <= 0) {
        hl_log("update: up to date (mod %s, latest release %s)", cur_version, rel.tag);
        return 0;
    }
    hl_log("update: newer release %s found (mod %s)%s", rel.tag, cur_version, rel.stub_url[0] ? ", with a new stub" : "");
    if (!url_allowed(rel.zip_url, test_base) || !url_allowed(rel.sums_url, test_base) ||
        (rel.stub_url[0] && !url_allowed(rel.stub_url, test_base))) {
        hl_log("update: asset URL outside the allowed prefix, refusing");
        return 0;
    }
    if (!hl_update_file(rel.sums_url, SUMS_TIMEOUT_MS, 1 << 20, &sums, &slen) ||
        !hl_checksums_find((const char *)sums, rel.zip_name, want)) {
        hl_log("update: checksums.txt missing or without %s, refusing", rel.zip_name);
        free(sums);
        return 0;
    }
    if (!hl_update_file(rel.zip_url, DL_TIMEOUT_MS, MAX_ZIP_BYTES, &r->zip, &r->zip_len)) {
        hl_log("update: download of %s failed", rel.zip_name);
        free(sums);
        return 0;
    }
    if (!hl_sha256_hex(r->zip, r->zip_len, got) || strcmp(got, want) != 0) {
        hl_log("update: SHA-256 mismatch for %s (expected %s, got %s) - NOT installing", rel.zip_name, want, got);
        free(sums);
        free(r->zip);
        r->zip = NULL;
        return 0;
    }
    hl_log("update: SHA-256 ok for %s (%s)", rel.zip_name, got);
    if (rel.stub_url[0]) {
        int bad = 0;
        if (!hl_checksums_find((const char *)sums, rel.stub_name, swant) ||
            !hl_update_file(rel.stub_url, DL_TIMEOUT_MS, MAX_STUB_BYTES, &r->stub, &r->stub_len) ||
            !hl_sha256_hex(r->stub, r->stub_len, got) || strcmp(got, swant) != 0) {
            hl_log("update: new stub %s missing from checksums.txt, not downloaded or bad hash - NOT installing",
                   rel.stub_name);
            bad = 1;
        } else if (!valid_stub_pe(r->stub, r->stub_len)) {
            hl_log("update: new stub %s is not a valid PE file - NOT installing", rel.stub_name);
            bad = 1;
        } else {
            hl_log("update: SHA-256 ok for %s", rel.stub_name);
        }
        if (bad) {
            /* The version is in the game data: with only the mod renewed this stub would never be asked for again. */
            free(r->stub);
            free(r->zip);
            free(sums);
            memset(r, 0, sizeof *r);
            return 0;
        }
    }
    free(sums);
    snprintf(r->version, sizeof r->version, "%s", rel.tag[0] == 'v' ? rel.tag + 1 : rel.tag);
    snprintf(r->name, sizeof r->name, "%s", rel.zip_name);
    strcpy(r->sha, want);
    return 1;
}

/* Writes <file>.new = stub (new or current) + new zip + raw data + index + trailer; the raw data and the index stay
 * byte for byte the same, only their offsets move. */
static int write_new_data(const selfinfo *s, const new_release *r, const wchar_t *nw)
{
    unsigned char *stub = r->stub;
    size_t stub_len = r->stub_len;
    hlcp_trailer t = s->tr, chk;
    uint8_t tb[HLCP_TRAILER_SIZE];
    unsigned char *buf;
    HANDLE f;
    int ok;
    uint64_t off, part = s->tr.data_size + s->tr.index_size; /* one piece: the index follows the data */
    f = CreateFileW(nw, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { hl_log("update: cannot write next to the exe (%lu)", GetLastError()); return 0; }
    if (!stub) {
        stub = read_self_part(s, 0, s->tr.mod_off);
        stub_len = (size_t)s->tr.mod_off;
    }
    t.mod_off = stub_len;
    t.mod_size = r->zip_len;
    t.data_off = stub_len + r->zip_len;
    t.index_off = t.data_off + t.data_size;
    snprintf(t.mod_version, sizeof t.mod_version, "%s", r->version);
    snprintf(t.mod_name, sizeof t.mod_name, "%s", r->name);
    snprintf(t.mod_sha, sizeof t.mod_sha, "%s", r->sha);
    snprintf(t.version, sizeof t.version, "%s", r->version);
    hlcp_trailer_write(tb, &t);
    buf = (unsigned char *)malloc(1u << 20);
    ok = buf && stub && hlcp_trailer_read(tb, t.index_off + t.index_size + HLCP_TRAILER_SIZE, &chk) &&
         write_all(f, stub, stub_len) && write_all(f, r->zip, r->zip_len);
    for (off = 0; ok && off < part; ) {
        DWORD n = part - off > (1u << 20) ? (1u << 20) : (DWORD)(part - off);
        ok = read_at(s->f, s->tr.data_off + off, buf, n) && write_all(f, buf, n);
        off += n;
    }
    ok = ok && write_all(f, tb, sizeof tb) && FlushFileBuffers(f);
    CloseHandle(f);
    free(buf);
    if (stub != r->stub) free(stub);
    if (!ok) { hl_log("update: writing %s failed", hl_u8(nw)); DeleteFileW(nw); }
    return ok;
}

/* Installs a release. The game data in a .dat: a new .dat, and the stub of the release becomes the exe as it is,
 * because it is signed. The exe goes first and the .dat last, for that carries the version: cut off in between, the
 * new exe finds the old .dat and updates once more. The data still in the exe: one new big exe, as before. */
static int replace_self(selfinfo *s, const new_release *r)
{
    wchar_t nexe[MAX_PATH], ndat[MAX_PATH], old[MAX_PATH];
    int ok, swapped = 0;
    HANDLE m = lock_files(s, 10000);
    if (!m) { hl_log("update: another start is busy; not installed"); return 0; }
    old[0] = 0;
    if (!same_file(s->f, data_file(s))) {
        hl_log("update: another start changed the files; not installed");
        unlock_files(m);
        return 0;
    }
    _snwprintf(nexe, MAX_PATH, L"%ls.new", s->self);
    _snwprintf(ndat, MAX_PATH, L"%ls.new", s->dat);
    if (s->in_exe) {
        ok = write_new_data(s, r, nexe);
        if (ok) {
            let_go(s);
            ok = swap_exe(s->self, nexe, old);
            if (!ok) hold_again(s);
        }
    } else {
        ok = write_new_data(s, r, ndat) && (!r->stub || write_new(nexe, r->stub, r->stub_len));
        if (ok && r->stub) ok = swapped = swap_exe(s->self, nexe, old);
        if (ok) {
            wchar_t odat[MAX_PATH];
            _snwprintf(odat, MAX_PATH, L"%ls.old", s->dat);
            let_go(s);
            /* right after move_data_out this very program runs from the .dat: a second name lets go of that one too */
            DeleteFileW(odat);
            CreateHardLinkW(odat, s->dat, NULL);
            ok = rename_over(ndat, s->dat);
            DeleteFileW(odat); /* still running: gone at the next start */
            if (!ok) {
                if (swapped) rename_over(old, s->self);
                hold_again(s);
            }
        }
    }
    if (!ok) {
        DeleteFileW(nexe);
        DeleteFileW(ndat);
        hl_log("update: not installed, the current files stay");
    } else hl_log("update: mod %s installed%s, %s", r->version, r->stub ? " with a new exe" : "", hl_u8(data_file(s)));
    unlock_files(m);
    return ok;
}

static int keep_pending(const wchar_t *mygames, const new_release *r, const char *exe_version, pending_mod *p)
{
    wchar_t dir[MAX_PATH], f[MAX_PATH];
    char text[400];
    _snwprintf(dir, MAX_PATH, L"%ls\\cache\\update", mygames);
    hl_mkdirs(dir);
    memset(p, 0, sizeof *p);
    _snwprintf(p->path, MAX_PATH, L"%ls\\%hs", dir, r->name);
    if (!write_file(p->path, r->zip, r->zip_len)) return 0;
    snprintf(text, sizeof text, "# newer mod, kept here because the exe folder is read-only\r\n"
             "version=%s\r\nsha256=%s\r\nname=%s\r\n", r->version, r->sha, r->name);
    _snwprintf(f, MAX_PATH, L"%ls\\pending.txt", dir);
    if (!write_file(f, text, strlen(text))) return 0;
    strcpy(p->version, r->version);
    strcpy(p->sha, r->sha);
    strcpy(p->name, r->name);
    hl_log("update: the exe folder is read-only; mod %s kept in %s and used from there "
           "(the exe keeps mod %s)", r->version, hl_u8(p->path), exe_version);
    return 1;
}

/* ----------------------------------------------------------- running --- */

static int inject_dll(HANDLE proc, const wchar_t *dll)
{
    SIZE_T n = (wcslen(dll) + 1) * sizeof(wchar_t);
    void *mem = VirtualAllocEx(proc, NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    HMODULE k32;
    FARPROC ll;
    HANDLE th = NULL;
    DWORD code = 0;
    if (!mem) return 0;
    if (!WriteProcessMemory(proc, mem, dll, n, NULL)) { VirtualFreeEx(proc, mem, 0, MEM_RELEASE); return 0; }
    k32 = GetModuleHandleW(L"kernel32.dll");
    ll = GetProcAddress(k32, "LoadLibraryW");
    th = CreateRemoteThread(proc, NULL, 0, (LPTHREAD_START_ROUTINE)ll, mem, 0, NULL);
    if (th) {
        WaitForSingleObject(th, 10000);
        GetExitCodeThread(th, &code);
        CloseHandle(th);
    }
    VirtualFreeEx(proc, mem, 0, MEM_RELEASE);
    return th && code != 0;
}

/* hlmod_hook.dll sets this event at the end of its DllMain, but only when the
 * file layer is really serving (hl_vfs_serving()). Without the file layer the
 * engine cannot find valve\gfx.wad and only shows a cryptic Fatal Error. */
static int hook_serving(HANDLE proc)
{
    wchar_t name[64];
    DWORD pid = GetProcessId(proc);
    int i;
    _snwprintf(name, 64, L"Local\\hlmod_hook_ready_%lu", (unsigned long)pid);
    for (i = 0; i < 30; i++) {
        HANDLE ev = OpenEventW(SYNCHRONIZE, FALSE, name);
        if (ev) {
            DWORD r = WaitForSingleObject(ev, 0);
            CloseHandle(ev);
            if (r == WAIT_OBJECT_0) return 1;
        }
        Sleep(100);
    }
    return 0;
}

static int run_wait(wchar_t *cmd, const wchar_t *cwd, DWORD flags, const wchar_t *hookdll, DWORD *code, int timeout_ms)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, flags | CREATE_SUSPENDED, NULL, cwd, &si, &pi)) {
        hl_log("CreateProcess failed (%lu)", GetLastError());
        return 0;
    }
    if (hookdll && *hookdll) {
        int ok = 0, attempt;
        for (attempt = 1; attempt <= 3 && !ok; attempt++) {
            ok = inject_dll(pi.hProcess, hookdll);
            if (!ok) {
                hl_log("hook: injection attempt %d failed (%lu)", attempt, GetLastError());
                Sleep(150);
            }
        }
        if (!ok || !hook_serving(pi.hProcess)) {
            hl_log("ERROR: %s; the game is not started (it would only show "
                   "\"W_LoadWadFile: couldn't load gfx.wad\")", ok ? "the mod layer did not come up" : "the hook DLL could not be injected");
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 5000);
            GetExitCodeProcess(pi.hProcess, code);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            *code = EXIT_HOOK;
            return 1;
        }
        hl_log("hook: mod layer ready (file layer serving)");
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    if (WaitForSingleObject(pi.hProcess, timeout_ms > 0 ? (DWORD)timeout_ms : INFINITE) == WAIT_TIMEOUT) {
        hl_log("test: auto-quit after %d s", timeout_ms / 1000);
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    GetExitCodeProcess(pi.hProcess, code);
    CloseHandle(pi.hProcess);
    return 1;
}

static int cfg_int(const char *t, const char *key, int def)
{
    const char *p = strstr(t, key);
    if (!p) return def;
    p += strlen(key);
    while (*p == ' ' || *p == '=' || *p == ':') p++;
    return atoi(p);
}

static int cfg_is(const char *t, const char *key, const char *val)
{
    const char *p = strstr(t, key);
    if (!p) return 0;
    p += strlen(key);
    while (*p == ' ' || *p == '=' || *p == ':') p++;
    return _strnicmp(p, val, strlen(val)) == 0;
}

static unsigned char *read_bin_file(const wchar_t *path, size_t *len)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD sz, got = 0;
    unsigned char *b;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    sz = GetFileSize(f, NULL);
    if (sz == INVALID_FILE_SIZE || sz > MAX_ZIP_BYTES) { CloseHandle(f); return NULL; }
    b = (unsigned char *)malloc(sz + 1);
    if (!b || !ReadFile(f, b, sz, &got, NULL) || got != sz) { free(b); b = NULL; }
    CloseHandle(f);
    if (b) *len = sz;
    return b;
}

static int temp_loader_dir(wchar_t out[MAX_PATH])
{
    wchar_t b[MAX_PATH], lb[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, b);
    size_t m;
    if (!n || n >= MAX_PATH) return 0;
    /* Always the LONG form of TEMP: on some PCs TEMP is an 8.3 short path
     * (e.g. C:\Users\PATATT~1\...\Temp). The engine then hands us long paths
     * (GetCurrentDirectory/GetModuleFileName) while the VFS root would be the
     * short path; no path matches and the game finds no gfx.wad. */
    n = GetLongPathNameW(b, lb, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        m = wcslen(lb);
        if (m && lb[m - 1] != L'\\' && m + 1 < MAX_PATH) { lb[m] = L'\\'; lb[m + 1] = 0; }
        wcscpy(b, lb);
    }
    _snwprintf(out, MAX_PATH, L"%lsHalf-Life-online", b);
    out[MAX_PATH - 1] = 0;
    return 1;
}

/* Can the screen show this size? A size that was chosen on another screen would stop the engine in full screen. */
static int screen_has_mode(int w, int h)
{
    DEVMODEW d;
    DWORD i;
    memset(&d, 0, sizeof d);
    d.dmSize = sizeof d;
    for (i = 0; EnumDisplaySettingsW(NULL, i, &d); i++)
        if ((int)d.dmPelsWidth == w && (int)d.dmPelsHeight == h) return 1;
    return i == 0; /* no list at all: leave it to the engine */
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    int argc = 0, i, no_update = 0, updated = 0, dry_run = 0, have_pending, verify = 0, extract_only = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    static wchar_t cmd[8192], pass[4096];
    wchar_t mygames[MAX_PATH], ldir[MAX_PATH], env[8], hookpath[MAX_PATH], cfgfile[MAX_PATH], menufile[MAX_PATH];
    int win_over = 0, xw = 0, xh = 0, quit_after = -1, mute = 0, nocap = 0;
    int cmode = 1, cw = 1280, ch = 720, fpm = 0;
    char label[64];
    wchar_t profile[32];
    profile[0] = 0;
    selfinfo s;
    pending_mod pend;
    new_release rel;
    char cur_version[48];
    unsigned char *zip = NULL;
    size_t zip_len = 0;
    char zip_sha[65];
    DWORD code = 0;
    (void)inst; (void)prev; (void)cmdline; (void)show;

    SetErrorMode(SEM_FAILCRITICALERRORS);
    pass[0] = 0;
    for (i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--repack-updated") || !wcscmp(argv[i], L"--updated")) { updated = 1; continue; }
        if (!wcscmp(argv[i], L"--test")) { g_test = 1; mute = 1; nocap = 1; continue; }
        if (!wcscmp(argv[i], L"--mute")) { mute = 1; continue; }
        if (!wcscmp(argv[i], L"--no-input-capture")) { nocap = 1; continue; }
        if (!wcscmp(argv[i], L"--windowed")) { win_over = 1; continue; }
        if (!wcscmp(argv[i], L"--fullscreen")) { win_over = 2; continue; }
        if (!wcscmp(argv[i], L"--borderless")) { win_over = 3; continue; }
        if (!wcscmp(argv[i], L"--width") && i + 1 < argc) { xw = _wtoi(argv[++i]); continue; }
        if (!wcscmp(argv[i], L"--height") && i + 1 < argc) { xh = _wtoi(argv[++i]); continue; }
        if (!wcscmp(argv[i], L"--quit-after") && i + 1 < argc) { quit_after = _wtoi(argv[++i]); continue; }
        if (!wcscmp(argv[i], L"--profile") && i + 1 < argc) {
            const wchar_t *c;
            int okp = wcslen(argv[i + 1]) < 31;
            for (c = argv[i + 1]; okp && *c; c++) okp = iswalnum(*c) != 0;
            if (okp) wcscpy(profile, argv[i + 1]);
            i++;
            continue;
        }
        if (!wcscmp(argv[i], L"--no-update")) { no_update = 1; continue; }
        if (!wcscmp(argv[i], L"--dry-run")) { dry_run = 1; continue; }
        if (!wcscmp(argv[i], L"--verify")) { verify = 1; continue; }
        if (!wcscmp(argv[i], L"--extract-only")) { extract_only = 1; continue; }
        if (!wcscmp(argv[i], L"--")) {
            for (; i < argc; i++) append_arg(pass, 4096, argv[i]);
            break;
        }
        append_arg(pass, 4096, argv[i]);
    }
    if (GetEnvironmentVariableW(L"HLMOD_NO_UPDATE", env, 8) > 0 && env[0] != L'0') no_update = 1;

    if (!hl_mygames_dir(mygames, g_test)) {
        if (!g_test) MessageBoxW(NULL, L"Cannot find the Documents folder.", L"Half-Life", MB_OK | MB_ICONERROR);
        return EXIT_SELF;
    }
    if (profile[0]) {
        wchar_t d[MAX_PATH];
        static const wchar_t *sub[] = { L"config", L"saves", L"logs", L"cache" };
        size_t k;
        wcscat(mygames, L"-");
        wcscat(mygames, profile);
        CreateDirectoryW(mygames, NULL);
        for (k = 0; k < 4; k++) { _snwprintf(d, MAX_PATH, L"%ls/%ls", mygames, sub[k]); CreateDirectoryW(d, NULL); }
    }
    hl_log_open(mygames, L"stub", 0);
    memset(&s, 0, sizeof s);
    GetModuleFileNameW(NULL, s.self, MAX_PATH);
    hl_log("Half-Life stub starting: %s%s", hl_u8(s.self), g_test ? " (test mode)" : "");

    if (!load_self(&s, verify)) return EXIT_BAD_BIN;
    clean_up(&s);
    move_data_out(&s);

    strcpy(cur_version, s.tr.mod_version);
    have_pending = load_pending(mygames, &pend);
    if (have_pending) {
        hl_semver a, c;
        if (hl_semver_parse(pend.version, &a) && hl_semver_parse(s.tr.mod_version, &c) && hl_semver_compare(&a, &c) > 0) {
            strcpy(cur_version, pend.version);
            hl_log("update: using the mod %s kept in %s (exe folder was read-only)", pend.version, hl_u8(pend.path));
        } else {
            have_pending = 0;
        }
    }

    if (no_update || updated || dry_run) {
        hl_log("update: skipped (%s)", updated ? "just updated" : dry_run ? "dry run" : "--no-update / HLMOD_NO_UPDATE");
    } else if (fetch_update(cur_version, mygames, &rel)) {
        if (replace_self(&s, &rel)) {
            wchar_t re[8192];
            int k;
            re[0] = 0;
            append_arg(re, 8192, s.self);
            append_arg(re, 8192, L"--updated");
            for (k = 1; k < argc; k++) {
                if (!wcscmp(argv[k], L"--updated") || !wcscmp(argv[k], L"--repack-updated")) continue;
                append_arg(re, 8192, argv[k]);
            }
            hl_log("update: restarting into the updated exe");
            hl_log_close();
            close_self(&s);
            if (!run_wait(re, NULL, 0, NULL, &code, 0)) return EXIT_SELF;
            return (int)code;
        }
        if (keep_pending(mygames, &rel, s.tr.mod_version, &pend)) {
            have_pending = 1;
            strcpy(cur_version, pend.version);
        } else {
            hl_log("update: could not keep the new mod in the cache either; starting with %s", cur_version);
        }
        free(rel.zip);
        free(rel.stub);
    }

    if (have_pending) {
        zip = read_bin_file(pend.path, &zip_len);
        if (zip) strcpy(zip_sha, pend.sha);
        else hl_log("update: cannot read %s; using the mod part of the exe", hl_u8(pend.path));
    }
    if (!zip) {
        zip = read_self_part(&s, s.tr.mod_off, s.tr.mod_size);
        zip_len = (size_t)s.tr.mod_size;
        strcpy(zip_sha, s.tr.mod_sha);
        if (!zip) { fail_msg(L"Half-Life", L"Cannot read the mod part of %ls", data_file(&s)); return EXIT_SELF; }
    }

    /* temp loader dir: always start clean (also removes leftovers after a crash) */
    if (!temp_loader_dir(ldir)) { fail_msg(L"Half-Life", L"Cannot find the temp folder."); return EXIT_SELF; }
    if (dir_exists(ldir)) {
        hl_log("loader: removing leftover %s from a previous run", hl_u8(ldir));
        remove_dir(ldir);
    }
    CreateDirectoryW(ldir, NULL);
    hl_mkdirs(ldir);
    if (!extract_loader(&s, ldir)) { remove_dir(ldir); close_self(&s); return EXIT_UNPACK; }
    if (!extract_mod(zip, zip_len, zip_sha, ldir)) { free(zip); remove_dir(ldir); close_self(&s); return EXIT_UNPACK; }
    free(zip);
    zip = NULL;
    link_server_dll(&s, ldir);
    if (extract_only) {
        hl_log("loader: --extract-only, not starting the game");
        remove_dir(ldir);
        close_self(&s);
        return 0;
    }

    /* old persistent vanilla cache (v0.6 and earlier unpacked 6k files here): remove it */
    {
        wchar_t gc[MAX_PATH];
        _snwprintf(gc, MAX_PATH, L"%ls\\cache\\game", mygames);
        if (dir_exists(gc)) {
            DWORD t0 = GetTickCount();
            remove_dir(gc);
            hl_log("cache: removed old unpacked vanilla cache %s in %lu ms", hl_u8(gc), (unsigned long)(GetTickCount() - t0));
        }
        _snwprintf(gc, MAX_PATH, L"%ls\\cache\\mod", mygames);
        if (dir_exists(gc)) remove_dir(gc);
    }

    cmd[0] = 0;
    {
        wchar_t exe[MAX_PATH];
        _snwprintf(exe, MAX_PATH, L"%ls\\hl.exe", ldir);
        append_arg(cmd, 8192, exe);
    }
    append_arg(cmd, 8192, L"-game");
    append_arg(cmd, 8192, L"hlmod");
    append_arg(cmd, 8192, L"-nomaster");
    append_arg(cmd, 8192, L"-insecure");
    {
        wchar_t cdir[MAX_PATH];
        char *ct;
        _snwprintf(cdir, MAX_PATH, L"%ls/config", mygames);
        hl_mkdirs(cdir);
        _snwprintf(cfgfile, MAX_PATH, L"%ls/launcher.ini", cdir);
        ct = read_small(cfgfile);
        if (!ct) {
            static const char def[] = "mode=windowed width=0 height=0 fps_max=0";
            write_file(cfgfile, def, sizeof def - 1);
            ct = read_small(cfgfile);
            hl_log("config: wrote default %s", hl_u8(cfgfile));
        }
        if (ct) {
            cmode = cfg_is(ct, "mode=", "fullscreen") ? 0 : (cfg_is(ct, "mode=", "borderless") ? 2 : 1);
            cw = cfg_int(ct, "width=", 1280);
            ch = cfg_int(ct, "height=", 720);
            fpm = cfg_int(ct, "fps_max=", 0);
            free(ct);
        }
        if (win_over) cmode = win_over == 2 ? 0 : (win_over == 3 ? 2 : 1);
        if (xw > 0) cw = xw;
        if (xh > 0) ch = xh;
        if (g_test) { cmode = 1; cw = 1280; ch = 720; }
        if (cw <= 0) cw = cmode == 2 ? GetSystemMetrics(SM_CXSCREEN) : 1280;
        if (ch <= 0) ch = cmode == 2 ? GetSystemMetrics(SM_CYSCREEN) : 720;
        if (cw < 320) cw = 320;
        if (ch < 200) ch = 200;
        if (cw > 7680) cw = 7680;
        if (ch > 4320) ch = 4320;
        if (cmode == 0 && !screen_has_mode(cw, ch)) {
            hl_log("config: this screen has no full screen %dx%d; using its own size", cw, ch);
            cw = GetSystemMetrics(SM_CXSCREEN);
            ch = GetSystemMetrics(SM_CYSCREEN);
        }
    }
    if (fpm > 0) {
        wchar_t nb[32];
        if (fpm > 100) { append_arg(cmd, 8192, L"+developer"); append_arg(cmd, 8192, L"1"); }
        _snwprintf(nb, 32, L"%d", fpm);
        append_arg(cmd, 8192, L"+fps_max");
        append_arg(cmd, 8192, nb);
    }
    if (cmode) append_arg(cmd, 8192, L"-windowed");
    else append_arg(cmd, 8192, L"-fullscreen");
    {
        wchar_t nb[32];
        _snwprintf(nb, 32, L"%d", cw);
        append_arg(cmd, 8192, L"-width");
        append_arg(cmd, 8192, nb);
        _snwprintf(nb, 32, L"%d", ch);
        append_arg(cmd, 8192, L"-height");
        append_arg(cmd, 8192, nb);
    }
    if (g_test) { append_arg(cmd, 8192, L"-novid"); append_arg(cmd, 8192, L"-nojoy"); append_arg(cmd, 8192, L"-condebug"); }
    if (pass[0]) { wcscat(cmd, L" "); wcscat(cmd, pass); }
    SetEnvironmentVariableW(L"HLMOD_HL_DIR", ldir);
    SetEnvironmentVariableW(L"HLMOD_MOD_ROOT", ldir);
    SetEnvironmentVariableW(L"HLMOD_VFS_EXE", data_file(&s));
    SetEnvironmentVariableW(L"HLMOD_MYGAMES", mygames);
    SetEnvironmentVariableW(L"HLMOD_TEST", g_test ? L"1" : L"0");
    SetEnvironmentVariableW(L"HLMOD_NO_INPUT_CAPTURE", nocap ? L"1" : L"0");
    SetEnvironmentVariableW(L"HLMOD_MUTE", mute ? L"1" : L"0");
    SetEnvironmentVariableW(L"HLMOD_TEST_INSTANCE", profile[0] ? profile : L"");
    {
        wchar_t nb[32];
        _snwprintf(nb, 32, L"%d", cw);
        SetEnvironmentVariableW(L"HLMOD_SCR_W", nb);
        _snwprintf(nb, 32, L"%d", ch);
        SetEnvironmentVariableW(L"HLMOD_SCR_H", nb);
        SetEnvironmentVariableW(L"HLMOD_SCR_WIN", cmode == 0 ? L"0" : L"1");
        SetEnvironmentVariableW(L"HLMOD_BORDERLESS", cmode == 2 ? L"1" : L"0");
    }
    /* version label in the menu: GameMenu.res comes from the archive now */
    {
        int mi = find_entry(&s, "valve\\resource\\GameMenu.res");
        if (mi >= 0 && s.e[mi].size > 0 && s.e[mi].size < 60000) {
            unsigned char *m = (unsigned char *)malloc((size_t)s.e[mi].size + 1);
            if (m && read_entry(&s, mi, 0, m, (DWORD)s.e[mi].size)) {
                char *out;
                wchar_t dir[MAX_PATH];
                snprintf(label, 64, "mod v%s", cur_version);
                m[s.e[mi].size] = 0;
                out = hl_gamemenu_add_version((const char *)m, label);
                if (out) {
                    _snwprintf(dir, MAX_PATH, L"%ls/cache/menu", mygames);
                    hl_mkdirs(dir);
                    _snwprintf(menufile, MAX_PATH, L"%ls/GameMenu.res", dir);
                    if (write_file(menufile, out, strlen(out))) {
                        SetEnvironmentVariableW(L"HLMOD_MENU_FILE", menufile);
                        hl_log("menu: version label %s in %s", label, hl_u8(menufile));
                    } else hl_log("menu: could not write %s", hl_u8(menufile));
                    free(out);
                } else hl_log("menu: no usable GameMenu.res in archive");
            } else hl_log("menu: could not read GameMenu.res from archive");
            free(m);
        } else hl_log("menu: GameMenu.res not found in archive; no version label");
    }
    hookpath[0] = 0;
    _snwprintf(hookpath, MAX_PATH, L"%ls\\hlmod\\hlmod_hook.dll", ldir);
    if (file_exists(hookpath)) hl_log("hook: %s", hl_u8(hookpath));
    else {
        /* Without the hook DLL the engine cannot find the vanilla at all. Stop here with a
         * clear message; do not let it show "W_LoadWadFile: couldn't load gfx.wad". */
        hl_log("ERROR: %s not found; not starting the game without the mod layer", hl_u8(hookpath));
        hl_log_close();
        remove_dir(ldir);
        close_self(&s);
        fail_msg(L"Half-Life", L"Half-Life could not start: the mod layer (hlmod\\hlmod_hook.dll) is missing.\n\n"
                 L"See %ls\\logs\\stub.log", mygames);
        return EXIT_HOOK;
    }
    /* The command line may contain the server or join password. */
    hl_log("starting hl.exe (in %s)", hl_u8(ldir));
    /* keep the log open while the game runs: run_wait logs the hook checks and the
     * clear error when the mod layer fails to come up. */
    close_self(&s);
    if (dry_run) { remove_dir(ldir); return 0; }
    if (!run_wait(cmd, ldir, 0, hookpath, &code, g_test ? ((quit_after >= 0 ? quit_after : 300) * 1000) : 0)) {
        remove_dir(ldir);
        hl_log_open(mygames, L"stub", 0);
        fail_msg(L"Half-Life", L"Could not start Half-Life:\n%ls", cmd);
        return EXIT_SELF;
    }
    remove_dir(ldir);
    hl_log_open(mygames, L"stub", 0);
    if (code == EXIT_HOOK) {
        hl_log("Half-Life not started: the mod layer could not be loaded");
        hl_log_close();
        fail_msg(L"Half-Life", L"Half-Life could not start: the mod layer (file layer/VFS) did not become active.\n"
                 L"The game would only show \"W_LoadWadFile: couldn't load gfx.wad\".\n\n"
                 L"See %ls\\logs\\stub.log and hook.log", mygames);
        return EXIT_HOOK;
    }
    hl_log("Half-Life exited with code %lu; temp loader dir removed", code);
    hl_log_close();
    return (int)code;
}
