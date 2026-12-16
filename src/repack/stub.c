/* Half-Life.exe - stub van de single-file repack (non-Steam Half-Life, 2005,
 * engine 1.1.2.0 / build 3266 / protocol 47, KingSOFT "Half-Life - Non Steam").
 *
 *   Half-Life.exe = [stub][mod zip][vanilla bin (hlrpk)][trailer 512]  (classic_format.h)
 *
 * Bij elke start:
 *  1. trailer + vanilla-bin controleren (content id, label, index-hash);
 *  2. kijken of er een nieuwere release van patatties/half-life-online is
 *     (3 s): zip + checksums.txt + eventueel een nieuwe stub downloaden,
 *     SHA-256 controleren en de exe in-place vervangen (draaiende exe -> .old,
 *     nieuwe exe ervoor in de plaats, opnieuw starten). Alleen-lezen map: de
 *     nieuwe mod-zip gaat naar cache\update\ en wordt van daar gebruikt;
 *  3. de vanilla eenmalig uitpakken naar
 *     Documents\My Games\Half-Life\cache\game\<id16>\ (SHA-256 per bestand;
 *     daarna alleen groottecontrole en herstel van wat ontbreekt) en de
 *     mod-zip daarin uitpakken (hlmod-map);
 *  4. hl.exe -game hlmod -nomaster -insecure (+ eigen argumenten) starten
 *     vanuit die map en wachten op het exitcode.
 * Niets naast de exe behalve de update zelf. Log: My Games\Half-Life\logs\stub.log
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <compressapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "updater.h"
#include "hlrpk.h"
#include "classic_format.h"

enum { EXIT_BAD_BIN = 5, EXIT_UNPACK = 6, EXIT_SELF = 7 };

#define API_TIMEOUT_MS 3000
#define DL_TIMEOUT_MS  30000
#define MAX_ZIP_BYTES  (64u << 20)
#define MAX_STUB_BYTES (16u << 20)

static const char *k_repo_path = "/repos/patatties/half-life-online/releases/latest";
static const char *k_dl_prefix = "https://github.com/patatties/half-life-online/releases/download/";

static int g_test;
static HWND g_progress;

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
    int quote = !*a || wcspbrk(a, L" \t\42") != NULL;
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

static wchar_t g_progress_text[128] = L"Preparing Half-Life (first start)...";

static LRESULT CALLBACK progress_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        RECT r;
        HDC dc = BeginPaint(h, &ps);
        GetClientRect(h, &r);
        FillRect(dc, &r, (HBRUSH)(COLOR_BTNFACE + 1));
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        DrawTextW(dc, g_progress_text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_CLOSE) return 0;
    if (m == WM_APP) { DestroyWindow(h); PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

static DWORD WINAPI progress_thread(LPVOID ev)
{
    WNDCLASSW wc;
    MSG msg;
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = progress_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"HalfLifeClassicProgress";
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_WAIT);
    RegisterClassW(&wc);
    g_progress = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Half-Life", WS_POPUP | WS_BORDER | WS_CAPTION,
                                 (sw - 420) / 2, (sh - 110) / 2, 420, 110, NULL, NULL, wc.hInstance, NULL);
    if (g_progress) ShowWindow(g_progress, SW_SHOWNORMAL);
    SetEvent((HANDLE)ev);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}

static void progress_open(void)
{
    HANDLE ev, th;
    if (g_test) return;
    ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    th = CreateThread(NULL, 0, progress_thread, ev, 0, NULL);
    if (th) { WaitForSingleObject(ev, 3000); CloseHandle(th); }
    CloseHandle(ev);
}

static void progress_set(int pct)
{
    if (!g_progress) return;
    _snwprintf(g_progress_text, 128, L"Preparing Half-Life (first start)... %d%%", pct);
    InvalidateRect(g_progress, NULL, FALSE);
}

static void progress_close(void)
{
    if (g_progress) PostMessageW(g_progress, WM_APP, 0, 0);
    g_progress = NULL;
}

/* ------------------------------------------------------ the exe itself --- */

typedef struct {
    wchar_t self[MAX_PATH];
    hlcp_trailer tr;
    uint64_t exe_size;
} selfinfo;

static int read_self(selfinfo *s)
{
    HANDLE f = CreateFileW(s->self, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER sz;
    uint8_t t[HLCP_TRAILER_SIZE];
    int ok;
    if (f == INVALID_HANDLE_VALUE) return 0;
    ok = GetFileSizeEx(f, &sz) && sz.QuadPart > HLCP_TRAILER_SIZE &&
         read_at(f, (uint64_t)sz.QuadPart - HLCP_TRAILER_SIZE, t, sizeof t) &&
         hlcp_trailer_read(t, (uint64_t)sz.QuadPart, &s->tr);
    s->exe_size = (uint64_t)sz.QuadPart;
    CloseHandle(f);
    return ok;
}

/* Leest [off, off+len) van de draaiende exe. */
static unsigned char *read_self_part(const selfinfo *s, uint64_t off, uint64_t len)
{
    HANDLE f = CreateFileW(s->self, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    unsigned char *b;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    b = (unsigned char *)malloc((size_t)len + 1);
    if (b && !read_at(f, off, b, (DWORD)len)) { free(b); b = NULL; }
    CloseHandle(f);
    return b;
}

/* ---------------------------------------------------------- the bin --- */

typedef struct {
    HANDLE f;
    uint64_t base;
    hlrpk_bin_header h;
    unsigned char *idx;
    hlrpk_entry *e;
    int n;
} binfile;

static int open_bin(const selfinfo *s, binfile *b)
{
    uint8_t hdr[HLRPK_BIN_HDR_SIZE];
    char id[65];
    size_t pos = 0;
    int err = 0;
    memset(b, 0, sizeof *b);
    b->base = s->tr.bin_off;
    b->f = CreateFileW(s->self, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, NULL);
    if (b->f == INVALID_HANDLE_VALUE) { fail_msg(L"Half-Life", L"Cannot read %ls", s->self); return 0; }
    if (!read_at(b->f, b->base, hdr, sizeof hdr) || !hlrpk_bin_header_read(hdr, &b->h)) {
        fail_msg(L"Half-Life", L"Half-Life.exe is damaged (no game data inside).\n\n%ls", s->self);
        return 0;
    }
    if (strcmp(b->h.content_id, s->tr.content_id) != 0 || strcmp(b->h.label, s->tr.label) != 0 ||
        b->h.file_size != s->tr.bin_size) {
        fail_msg(L"Half-Life", L"Half-Life.exe is damaged (the game data inside does not match the exe info).\n\n%ls", s->self);
        return 0;
    }
    b->idx = (unsigned char *)malloc((size_t)b->h.index_size);
    b->e = (hlrpk_entry *)calloc(b->h.count ? b->h.count : 1, sizeof *b->e);
    if (!b->idx || !b->e || !read_at(b->f, b->base + b->h.index_off, b->idx, (DWORD)b->h.index_size) ||
        !hl_sha256_hex(b->idx, (size_t)b->h.index_size, id) || strcmp(id, b->h.content_id) != 0) {
        fail_msg(L"Half-Life", L"Half-Life.exe is damaged (its file list does not match its hash).\n\n%ls", s->self);
        return 0;
    }
    while (b->n < (int)b->h.count && hlrpk_entry_next(b->idx, (size_t)b->h.index_size, &pos, &b->e[b->n], b->h.index_off, &err))
        b->n++;
    if (err || b->n != (int)b->h.count || pos != b->h.index_size) {
        fail_msg(L"Half-Life", L"Half-Life.exe is damaged (bad file entry %d).\n\n%ls", b->n, s->self);
        return 0;
    }
    hl_log("bin: ok (%s, %u files, offset %llu)", b->h.label, b->h.count, (unsigned long long)b->base);
    return 1;
}

/* ------------------------------------------------------ unpacking --- */

typedef struct {
    binfile *b;
    const wchar_t *dir;
    const int *todo;
    int ntodo;
    volatile LONG next, done, bad;
} unpack_job;

static void entry_target(const wchar_t *dir, const hlrpk_entry *e, wchar_t *out)
{
    wchar_t rel[HLRPK_MAX_PATH + 1];
    MultiByteToWideChar(CP_UTF8, 0, e->path, -1, rel, HLRPK_MAX_PATH + 1);
    _snwprintf(out, MAX_PATH, L"%ls\\%ls", dir, rel);
    out[MAX_PATH - 1] = 0;
}

static void make_parent(wchar_t *path)
{
    wchar_t *p = wcsrchr(path, L'\\');
    if (!p) return;
    *p = 0;
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) hl_mkdirs(path);
    *p = L'\\';
}

static DWORD WINAPI unpack_worker(LPVOID arg)
{
    unpack_job *j = (unpack_job *)arg;
    DECOMPRESSOR_HANDLE dh[3] = { 0 };
    HANDLE f = ReOpenFile(j->b->f, GENERIC_READ, FILE_SHARE_READ, FILE_FLAG_SEQUENTIAL_SCAN);
    if (f == INVALID_HANDLE_VALUE) f = j->b->f;
    for (;;) {
        LONG k = InterlockedIncrement(&j->next) - 1;
        const hlrpk_entry *e;
        unsigned char *c = NULL, *u = NULL;
        wchar_t dst[MAX_PATH];
        char hex[65];
        int ok = 0;
        if (k >= j->ntodo) break;
        e = &j->b->e[j->todo[k]];
        c = (unsigned char *)malloc((size_t)e->csize + 1);
        if (c && read_at(f, j->b->base + e->offset, c, (DWORD)e->csize)) {
            if (e->method == HLRPK_STORE) {
                u = c;
                c = NULL;
                ok = 1;
            } else {
                SIZE_T got = 0;
                DWORD alg = e->method == HLRPK_LZMS ? COMPRESS_ALGORITHM_LZMS : COMPRESS_ALGORITHM_XPRESS_HUFF;
                u = (unsigned char *)malloc((size_t)e->usize + 1);
                if (u && (dh[e->method] || CreateDecompressor(alg, NULL, &dh[e->method])) &&
                    Decompress(dh[e->method], c, (SIZE_T)e->csize, u, (SIZE_T)e->usize, &got) && got == e->usize)
                    ok = 1;
            }
        }
        if (ok) {
            uint8_t sha[32];
            int i;
            ok = hl_sha256_hex(u, (size_t)e->usize, hex);
            for (i = 0; ok && i < 32; i++) {
                unsigned v;
                sscanf(hex + 2 * i, "%2x", &v);
                sha[i] = (uint8_t)v;
            }
            if (ok && memcmp(sha, e->sha, 32) != 0) { hl_log("unpack: SHA-256 mismatch for %s", e->path); ok = 0; }
        }
        if (ok) {
            HANDLE o;
            entry_target(j->dir, e, dst);
            make_parent(dst);
            SetFileAttributesW(dst, FILE_ATTRIBUTE_NORMAL);
            o = CreateFileW(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (o == INVALID_HANDLE_VALUE) { hl_log("unpack: cannot create %s (%lu)", hl_u8(dst), GetLastError()); ok = 0; }
            else {
                FILETIME ft;
                ft.dwLowDateTime = (DWORD)e->mtime;
                ft.dwHighDateTime = (DWORD)(e->mtime >> 32);
                ok = write_all(o, u, (size_t)e->usize);
                if (e->mtime) SetFileTime(o, NULL, NULL, &ft);
                CloseHandle(o);
                if (!ok) hl_log("unpack: write failed for %s (disk full?)", hl_u8(dst));
            }
        } else {
            hl_log("unpack: cannot unpack %s", e->path);
        }
        free(c);
        free(u);
        if (!ok) InterlockedIncrement(&j->bad);
        InterlockedIncrement(&j->done);
    }
    if (dh[1]) CloseDecompressor(dh[1]);
    if (dh[2]) CloseDecompressor(dh[2]);
    if (f != j->b->f) CloseHandle(f);
    return 0;
}

static int unpack_entries(binfile *b, const wchar_t *dir, const int *todo, int ntodo, int show)
{
    unpack_job j;
    HANDLE th[8];
    SYSTEM_INFO si;
    int i, nt;
    memset(&j, 0, sizeof j);
    j.b = b;
    j.dir = dir;
    j.todo = todo;
    j.ntodo = ntodo;
    GetSystemInfo(&si);
    nt = (int)si.dwNumberOfProcessors;
    if (nt > 8) nt = 8;
    if (nt < 1) nt = 1;
    for (i = 0; i < nt; i++) th[i] = CreateThread(NULL, 0, unpack_worker, &j, 0, NULL);
    while (WaitForMultipleObjects((DWORD)nt, th, TRUE, 200) == WAIT_TIMEOUT)
        if (show) progress_set(ntodo ? (int)(j.done * 100 / ntodo) : 100);
    for (i = 0; i < nt; i++) CloseHandle(th[i]);
    return j.bad == 0;
}

static int marker_ok(const wchar_t *marker, const char *id)
{
    char *t = read_small(marker);
    int ok = t && strncmp(t, id, 64) == 0;
    free(t);
    return ok;
}

/* Pakt de vanilla uit naar <mygames>\cache\game\<id16>\ (out). */
static int ensure_game(binfile *b, const wchar_t *mygames, wchar_t out[MAX_PATH])
{
    wchar_t base[MAX_PATH], marker[MAX_PATH];
    char id16[17];
    int *todo, n = 0, i, full;
    DWORD t0 = GetTickCount();
    hlrpk_short_id(b->h.content_id, id16);
    _snwprintf(base, MAX_PATH, L"%ls\\cache\\game", mygames);
    hl_mkdirs(base);
    _snwprintf(out, MAX_PATH, L"%ls\\%hs", base, id16);
    _snwprintf(marker, MAX_PATH, L"%ls\\%hs.ok", base, id16);
    todo = (int *)malloc(sizeof(int) * (size_t)(b->n ? b->n : 1));
    full = !marker_ok(marker, b->h.content_id);
    for (i = 0; i < b->n; i++) {
        wchar_t dst[MAX_PATH];
        WIN32_FILE_ATTRIBUTE_DATA a;
        entry_target(out, &b->e[i], dst);
        if (wcslen(out) + strlen(b->e[i].path) + 2 >= MAX_PATH) {
            fail_msg(L"Half-Life", L"The path to Documents\\My Games is too long for Half-Life:\n%ls", out);
            return 0;
        }
        if (!full && GetFileAttributesExW(dst, GetFileExInfoStandard, &a) &&
            (((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow) == b->e[i].usize)
            continue;
        todo[n++] = i;
    }
    if (n == 0) {
        hl_log("game: reusing %s (%d files checked in %lu ms)", hl_u8(out), b->n, GetTickCount() - t0);
        free(todo);
        return 1;
    }
    if (full) {
        DeleteFileW(marker);
        hl_log("game: unpacking %d files to %s", n, hl_u8(out));
        progress_open();
    } else {
        hl_log("game: %d file(s) missing or changed in %s; repairing them", n, hl_u8(out));
    }
    if (!unpack_entries(b, out, todo, n, full)) {
        progress_close();
        fail_msg(L"Half-Life", L"Could not unpack Half-Life to\n%ls\n\nIs the disk full? Details: %ls\\logs\\stub.log", out, mygames);
        free(todo);
        return 0;
    }
    progress_close();
    free(todo);
    write_file(marker, b->h.content_id, 64);
    hl_log("game: %d file(s) unpacked in %lu ms", n, GetTickCount() - t0);
    return 1;
}

/* Pakt de mod-zip (bytes, al SHA-gecontroleerd door de aanroeper) in de
 * vanillamap uit (hlmod\liblist.gam enz.) en zet een marker per sha. */
static int ensure_mod(const unsigned char *zip, size_t len, const char *sha, const wchar_t *mygames, const wchar_t *vdir)
{
    wchar_t base[MAX_PATH], marker[MAX_PATH], zpath[MAX_PATH];
    char id16[17], got[65];
    hlrpk_short_id(sha, id16);
    _snwprintf(base, MAX_PATH, L"%ls\\cache\\mod", mygames);
    hl_mkdirs(base);
    _snwprintf(marker, MAX_PATH, L"%ls\\%hs.ok", base, id16);
    if (marker_ok(marker, sha)) {
        hl_log("mod: %hs already applied", id16);
        return 1;
    }
    if (!hl_sha256_hex(zip, len, got) || strcmp(got, sha) != 0) {
        fail_msg(L"Half-Life", L"The mod part of Half-Life.exe is damaged (SHA-256 mismatch).");
        return 0;
    }
    _snwprintf(zpath, MAX_PATH, L"%ls\\%hs.zip", base, id16);
    if (!write_file(zpath, zip, len) || !hl_extract_zip(zpath, vdir)) {
        DeleteFileW(zpath);
        fail_msg(L"Half-Life", L"Could not unpack the mod part to\n%ls", vdir);
        return 0;
    }
    DeleteFileW(zpath);
    write_file(marker, sha, 64);
    hl_log("mod: %s unpacked into %s", id16, hl_u8(vdir));
    return 1;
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
    if (test_base) return strncmp(url, test_base, strlen(test_base)) == 0;
    return strncmp(url, k_dl_prefix, strlen(k_dl_prefix)) == 0;
}

typedef struct {
    char version[48], name[128], sha[65];
    unsigned char *zip;
    size_t zip_len;
    unsigned char *stub; /* NULL = huidige stub houden */
    size_t stub_len;
} new_release;

/* 1 = nieuwere release gedownload en gecontroleerd (r gevuld); 0 = niets te doen. */
static int fetch_update(const char *cur_version, new_release *r)
{
    char api[300], *test_base = NULL, envbuf[256], want[65], got[65], swant[65];
    unsigned char *body = NULL, *sums = NULL;
    size_t blen, slen;
    hl_release rel;
    hl_semver cur, latest;
    int st;
    memset(r, 0, sizeof *r);
    if (GetEnvironmentVariableA("HLMOD_UPDATE_API", envbuf, sizeof envbuf) > 0 && envbuf[0]) {
        if (!strncmp(envbuf, "http://127.0.0.1:", 17) || !strncmp(envbuf, "http://localhost:", 17)) {
            test_base = envbuf;
            hl_log("update: TEST api override %s", envbuf);
        } else {
            hl_log("update: ignoring HLMOD_UPDATE_API (only http://127.0.0.1:/localhost: allowed)");
        }
    }
    snprintf(api, sizeof api, "%s%s", test_base ? test_base : "https://api.github.com", k_repo_path);
    if (!hl_semver_parse(cur_version, &cur)) { hl_log("update: bad current version %s", cur_version); return 0; }
    st = hl_http_get(api, API_TIMEOUT_MS, 1, 1 << 20, &body, &blen);
    if (st != 200) {
        hl_log("update: no answer from the release API (%s) - starting with the current mod %s",
               st ? "HTTP error" : "offline", cur_version);
        return 0;
    }
    if (!hl_release_parse((const char *)body, &rel) || !hl_semver_parse(rel.tag, &latest)) {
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
    if (hl_http_get(rel.sums_url, API_TIMEOUT_MS * 3, 0, 1 << 20, &sums, &slen) != 200 ||
        !hl_checksums_find((const char *)sums, rel.zip_name, want)) {
        hl_log("update: checksums.txt missing or without %s, refusing", rel.zip_name);
        free(sums);
        return 0;
    }
    if (hl_http_get(rel.zip_url, DL_TIMEOUT_MS, 0, MAX_ZIP_BYTES, &r->zip, &r->zip_len) != 200) {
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
        if (!hl_checksums_find((const char *)sums, rel.stub_name, swant) ||
            hl_http_get(rel.stub_url, DL_TIMEOUT_MS, 0, MAX_STUB_BYTES, &r->stub, &r->stub_len) != 200 ||
            !hl_sha256_hex(r->stub, r->stub_len, got) || strcmp(got, swant) != 0 ||
            r->stub_len < 1024 || r->stub[0] != 'M' || r->stub[1] != 'Z') {
            hl_log("update: new stub %s missing from checksums.txt, not downloaded or bad hash - keeping the current stub",
                   rel.stub_name);
            free(r->stub);
            r->stub = NULL;
            r->stub_len = 0;
        } else {
            hl_log("update: SHA-256 ok for %s", rel.stub_name);
        }
    }
    free(sums);
    snprintf(r->version, sizeof r->version, "%s", rel.tag[0] == 'v' ? rel.tag + 1 : rel.tag);
    snprintf(r->name, sizeof r->name, "%s", rel.zip_name);
    strcpy(r->sha, want);
    return 1;
}

/* Schrijft <self>.new = stub (nieuw of huidig) + nieuwe zip + vanilla-bin van de
 * huidige exe + trailer, en wisselt die in: draaiende exe -> .old. */
static int replace_self(const selfinfo *s, const new_release *r)
{
    wchar_t nw[MAX_PATH], old[MAX_PATH];
    unsigned char *stub = r->stub;
    size_t stub_len = r->stub_len;
    hlcp_trailer t = s->tr;
    uint8_t tb[HLCP_TRAILER_SIZE];
    HANDLE f, self;
    int ok = 0;
    _snwprintf(nw, MAX_PATH, L"%ls.new", s->self);
    _snwprintf(old, MAX_PATH, L"%ls.old", s->self);
    f = CreateFileW(nw, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { hl_log("update: cannot write next to the exe (%lu)", GetLastError()); return 0; }
    if (!stub) {
        stub = read_self_part(s, 0, s->tr.mod_off);
        stub_len = (size_t)s->tr.mod_off;
    }
    t.mod_off = stub_len;
    t.mod_size = r->zip_len;
    t.bin_off = stub_len + r->zip_len;
    snprintf(t.mod_version, sizeof t.mod_version, "%s", r->version);
    snprintf(t.mod_name, sizeof t.mod_name, "%s", r->name);
    snprintf(t.mod_sha, sizeof t.mod_sha, "%s", r->sha);
    snprintf(t.version, sizeof t.version, "%s", r->version);
    hlcp_trailer_write(tb, &t);
    ok = stub && write_all(f, stub, stub_len) && write_all(f, r->zip, r->zip_len);
    if (ok) {
        unsigned char *buf = (unsigned char *)malloc(1u << 20);
        uint64_t off = 0;
        self = CreateFileW(s->self, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        ok = buf && self != INVALID_HANDLE_VALUE;
        while (ok && off < s->tr.bin_size) {
            DWORD n = s->tr.bin_size - off > (1u << 20) ? (1u << 20) : (DWORD)(s->tr.bin_size - off);
            ok = read_at(self, s->tr.bin_off + off, buf, n) && write_all(f, buf, n);
            off += n;
        }
        if (self != INVALID_HANDLE_VALUE) CloseHandle(self);
        free(buf);
    }
    if (ok) ok = write_all(f, tb, sizeof tb);
    CloseHandle(f);
    if (stub != r->stub) free(stub);
    if (!ok) { hl_log("update: writing %s failed", hl_u8(nw)); DeleteFileW(nw); return 0; }
    DeleteFileW(old);
    if (!MoveFileExW(s->self, old, MOVEFILE_REPLACE_EXISTING)) {
        hl_log("update: cannot rename the running exe (%lu)", GetLastError());
        DeleteFileW(nw);
        return 0;
    }
    if (!MoveFileExW(nw, s->self, 0)) {
        hl_log("update: cannot put the new exe in place (%lu); restoring", GetLastError());
        MoveFileExW(old, s->self, 0);
        DeleteFileW(nw);
        return 0;
    }
    hl_log("update: %s replaced in place (mod %s%s); old exe is %s", hl_u8(s->self), r->version,
           r->stub ? " + new stub" : "", hl_u8(old));
    return 1;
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

static int run_wait(wchar_t *cmd, const wchar_t *cwd, DWORD flags, const wchar_t *hookdll, DWORD *code, int timeout_ms)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, flags | CREATE_SUSPENDED, NULL, cwd, &si, &pi)) {
        hl_log("CreateProcess failed (%lu): %s", GetLastError(), hl_u8(cmd));
        return 0;
    }
    if (hookdll && *hookdll) {
        if (!inject_dll(pi.hProcess, hookdll))
            hl_log("WARNING: could not inject the hook DLL (%lu); the game runs without the file/registry layer", GetLastError());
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

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    int argc = 0, i, no_update = 0, updated = 0, dry_run = 0, have_pending;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    static wchar_t cmd[8192], pass[4096];
    wchar_t mygames[MAX_PATH], vdir[MAX_PATH], old[MAX_PATH], env[8], hookpath[MAX_PATH], cfgfile[MAX_PATH], menufile[MAX_PATH];
    int win_over = 0, xw = 0, xh = 0, quit_after = -1, mute = 0, nocap = 0;
    int cmode = 1, cw = 1280, ch = 720, fpm = 0;
    char label[64];
    wchar_t profile[32];
    profile[0] = 0;
    selfinfo s;
    binfile b;
    pending_mod pend;
    new_release rel;
    const char *cur_version;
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

    _snwprintf(old, MAX_PATH, L"%ls.old", s.self);
    if (file_exists(old)) {
        if (DeleteFileW(old)) hl_log("update: removed %s", hl_u8(old));
        else hl_log("update: %s still in use, removed next time", hl_u8(old));
    }

    if (!read_self(&s)) {
        fail_msg(L"Half-Life", L"Half-Life.exe is damaged (no game data found at its end).\n\n%ls", s.self);
        return EXIT_SELF;
    }
    hl_log("exe: mod %s (%s), %llu bytes; stub %llu, mod %llu, bin %llu (%s)", s.tr.mod_version, s.tr.mod_name,
           (unsigned long long)s.exe_size, (unsigned long long)s.tr.mod_off, (unsigned long long)s.tr.mod_size,
           (unsigned long long)s.tr.bin_size, s.tr.label);
    if (!open_bin(&s, &b)) return EXIT_BAD_BIN;

    /* welk mod-deel: het ingebakken deel of een nieuwere uit cache\update\ */
    cur_version = s.tr.mod_version;
    have_pending = load_pending(mygames, &pend);
    if (have_pending) {
        hl_semver a, c;
        if (hl_semver_parse(pend.version, &a) && hl_semver_parse(s.tr.mod_version, &c) && hl_semver_compare(&a, &c) > 0) {
            cur_version = pend.version;
            hl_log("update: using the mod %s kept in %s (exe folder was read-only)", pend.version, hl_u8(pend.path));
        } else {
            have_pending = 0;
        }
    }

    if (no_update || updated || dry_run) {
        hl_log("update: skipped (%s)", updated ? "just updated" : dry_run ? "dry run" : "--no-update / HLMOD_NO_UPDATE");
    } else if (fetch_update(cur_version, &rel)) {
        if (replace_self(&s, &rel)) {
            wchar_t re[8192];
            re[0] = 0;
            append_arg(re, 8192, s.self);
            append_arg(re, 8192, L"--updated");
            if (pass[0]) { wcscat(re, L" "); wcscat(re, pass); }
            hl_log("update: restarting into the updated exe");
            hl_log_close();
            if (!run_wait(re, NULL, 0, NULL, &code, 0)) return EXIT_SELF;
            return (int)code;
        }
        if (keep_pending(mygames, &rel, s.tr.mod_version, &pend)) {
            have_pending = 1;
            cur_version = pend.version;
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
        if (!zip) { fail_msg(L"Half-Life", L"Cannot read the mod part of %ls", s.self); return EXIT_SELF; }
    }

    if (!ensure_game(&b, mygames, vdir)) return EXIT_UNPACK;
    CloseHandle(b.f);
    if (!ensure_mod(zip, zip_len, zip_sha, mygames, vdir)) return EXIT_UNPACK;
    free(zip);
    {
        wchar_t s1[MAX_PATH], s2[MAX_PATH], dd[MAX_PATH];
        _snwprintf(s1, MAX_PATH, L"%ls/valve/dlls/hl.dll", vdir);
        _snwprintf(s2, MAX_PATH, L"%ls/hlmod/dlls/hl.dll", vdir);
        if (!file_exists(s2) && file_exists(s1)) {
            _snwprintf(dd, MAX_PATH, L"%ls/hlmod/dlls", vdir);
            hl_mkdirs(dd);
            if (CopyFileW(s1, s2, FALSE)) hl_log("mod: valve game dll linked into hlmod/dlls/hl.dll");
            else hl_log("mod: could not copy hl.dll (%lu)", GetLastError());
        }
    }

    cmd[0] = 0;
    {
        wchar_t exe[MAX_PATH];
        _snwprintf(exe, MAX_PATH, L"%ls\\hl.exe", vdir);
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
    SetEnvironmentVariableW(L"HLMOD_HL_DIR", vdir);
    SetEnvironmentVariableW(L"HLMOD_MOD_ROOT", vdir);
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
    {
        wchar_t src[MAX_PATH], dir[MAX_PATH];
        size_t ml = 0;
        unsigned char *m;
        _snwprintf(src, MAX_PATH, L"%ls/valve/resource/GameMenu.res", vdir);
        m = read_bin_file(src, &ml);
        if (m && ml > 0 && ml < 60000) {
            char *out;
            snprintf(label, 64, "mod v%s", s.tr.mod_version);
            m[ml] = 0;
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
            } else hl_log("menu: no usable GameMenu.res in %s", hl_u8(src));
        } else hl_log("menu: %s not found; no version label", hl_u8(src));
        free(m);
    }
    hookpath[0] = 0;
    _snwprintf(hookpath, MAX_PATH, L"%ls\\hlmod\\hlmod_hook.dll", vdir);
    if (file_exists(hookpath)) hl_log("hook: %s", hl_u8(hookpath));
    else { hl_log("hook: %s not found; no file/registry layer this run", hl_u8(hookpath)); hookpath[0] = 0; }
    hl_log("starting: %s (in %s)", hl_u8(cmd), hl_u8(vdir));
    hl_log_close();
    if (dry_run) return 0;
    if (!run_wait(cmd, vdir, 0, hookpath, &code, g_test ? ((quit_after >= 0 ? quit_after : 300) * 1000) : 0)) {
        hl_log_open(mygames, L"stub", 0);
        fail_msg(L"Half-Life", L"Could not start Half-Life:\n%ls", cmd);
        return EXIT_SELF;
    }
    hl_log_open(mygames, L"stub", 0);
    hl_log("Half-Life exited with code %lu", code);
    hl_log_close();
    return (int)code;
}
