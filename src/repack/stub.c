/* Half-Life.exe - stub of the repack (fase 6, AGENTS.md 6.1 and 7).
 *
 * Half-Life.exe = this stub + the mod part (the half-life-online release zip)
 * + a trailer; Half-Life.bin next to it = the vanilla part (format: hlrpk.h).
 *
 * At every start:
 *  1. check that Half-Life.bin belongs to this exe (content id, label, size);
 *  2. look for a newer half-life-online release (3 s); if there is one, check
 *     its SHA-256 against checksums.txt and write a new exe in place
 *     (running exe -> .old, new exe in its place, restart). A new stub
 *     (half-life-repack-stub-*.exe in the release) replaces the stub part, the
 *     zip replaces the mod part; the vanilla part never changes. If the exe
 *     folder is read-only the new mod is kept in cache\repack\update\ and
 *     used from there (logged);
 *  3. unpack the vanilla part once to My Games\Half-Life\cache\repack\vanilla\<id>\
 *     (checked per file with SHA-256; later starts only compare sizes and
 *     repair what differs) and the mod part to cache\repack\mod\<sha>\;
 *  4. run the mod launcher from there: hlmod.exe --hl-dir <vanilla> --no-update
 *     --no-migrate <own arguments>, wait for it and return its exit code.
 * Nothing is written next to the exe, except the in-place update itself.
 * Logs: My Games\Half-Life\logs\repack.log (--test: Half-Life-test). */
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
#include "version.h"

enum { EXIT_BAD_BIN = 5, EXIT_UNPACK = 6, EXIT_SELF = 7 };

#define API_TIMEOUT_MS 3000
#define DL_TIMEOUT_MS  30000
#define MAX_ZIP_BYTES  (256u << 20)
#define MAX_STUB_BYTES (16u << 20)

static const char *k_repo_path = "/repos/patatties/half-life-online/releases/latest";
static const char *k_dl_prefix = "https://github.com/patatties/half-life-online/releases/download/";

static int g_test;      /* --test: never show a window or a message box */
static HWND g_progress; /* first-start progress window (not in test mode) */

/* ------------------------------------------------------------ utils --- */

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

/* Command-line quoting per the MSVC rules (CommandLineToArgvW). */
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
        if (!*p) { /* backslashes before the closing quote are doubled */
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

/* ---------------------------------------------------- progress window --- */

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
    if (m == WM_CLOSE) return 0; /* closes when unpacking is done */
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
    wc.lpszClassName = L"HalfLifeRepackProgress";
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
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
    if (g_progress) PostMessageW(g_progress, WM_APP, 0, 0); /* the window belongs to the progress thread */
    g_progress = NULL;
}

/* ------------------------------------------------------ the exe itself --- */

typedef struct {
    wchar_t self[MAX_PATH], bin[MAX_PATH];
    hlrpk_trailer tr;
    uint64_t exe_size;
} selfinfo;

static int read_self(selfinfo *s)
{
    HANDLE f = CreateFileW(s->self, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER sz;
    uint8_t t[HLRPK_TRAILER_SIZE];
    int ok;
    if (f == INVALID_HANDLE_VALUE) return 0;
    ok = GetFileSizeEx(f, &sz) && sz.QuadPart > HLRPK_TRAILER_SIZE &&
         read_at(f, (uint64_t)sz.QuadPart - HLRPK_TRAILER_SIZE, t, sizeof t) &&
         hlrpk_trailer_read(t, (uint64_t)sz.QuadPart, &s->tr);
    s->exe_size = (uint64_t)sz.QuadPart;
    CloseHandle(f);
    return ok;
}

/* Reads [off, off+len) of the running exe. */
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

/* ---------------------------------------------------------- the .bin --- */

typedef struct {
    HANDLE f;
    hlrpk_bin_header h;
    unsigned char *idx;
    hlrpk_entry *e;
    int n;
} binfile;

static int open_bin(const selfinfo *s, binfile *b)
{
    uint8_t hdr[HLRPK_BIN_HDR_SIZE];
    LARGE_INTEGER sz;
    const char *why;
    char id[65], hid[17], tid[17];
    size_t pos = 0;
    int err = 0;
    memset(b, 0, sizeof *b);
    b->f = CreateFileW(s->bin, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, NULL);
    if (b->f == INVALID_HANDLE_VALUE) {
        fail_msg(L"Half-Life", L"Half-Life.bin is missing.\n\nIt must be in the same folder as Half-Life.exe:\n%ls", s->bin);
        return 0;
    }
    if (!GetFileSizeEx(b->f, &sz) || !read_at(b->f, 0, hdr, sizeof hdr) || !hlrpk_bin_header_read(hdr, &b->h)) {
        fail_msg(L"Half-Life", L"%ls is not a Half-Life repack data file (damaged or a different file).\n\n"
                 L"Put the Half-Life.bin that came with this Half-Life.exe next to it.", s->bin);
        return 0;
    }
    hlrpk_short_id(b->h.content_id, hid);
    hlrpk_short_id(s->tr.bin_id, tid);
    if ((why = hlrpk_bin_matches(&s->tr, &b->h, (uint64_t)sz.QuadPart)) != NULL) {
        fail_msg(L"Half-Life", L"Half-Life.bin does not belong to this Half-Life.exe (%hs).\n\n"
                 L"This exe needs:  %hs  %hs  (%llu bytes)\nFound:  %hs  %hs  (%llu bytes)\n\n"
                 L"Put the Half-Life.bin that came with this Half-Life.exe next to it.",
                 why, s->tr.bin_label, tid, (unsigned long long)s->tr.bin_size, b->h.label, hid,
                 (unsigned long long)sz.QuadPart);
        return 0;
    }
    b->idx = (unsigned char *)malloc((size_t)b->h.index_size);
    b->e = (hlrpk_entry *)calloc(b->h.count ? b->h.count : 1, sizeof *b->e);
    if (!b->idx || !b->e || !read_at(b->f, b->h.index_off, b->idx, (DWORD)b->h.index_size) ||
        !hl_sha256_hex(b->idx, (size_t)b->h.index_size, id) || strcmp(id, b->h.content_id) != 0) {
        fail_msg(L"Half-Life", L"Half-Life.bin is damaged (its index does not match its hash).\n\n%ls", s->bin);
        return 0;
    }
    while (b->n < (int)b->h.count && hlrpk_entry_next(b->idx, (size_t)b->h.index_size, &pos, &b->e[b->n], b->h.index_off, &err))
        b->n++;
    if (err || b->n != (int)b->h.count || pos != b->h.index_size) {
        fail_msg(L"Half-Life", L"Half-Life.bin is damaged (bad index entry %d).\n\n%ls", b->n, s->bin);
        return 0;
    }
    hl_log("bin: %ls ok (%hs, %u files, id %hs)", s->bin, b->h.label, b->h.count, hid);
    return 1;
}

/* ------------------------------------------------------ vanilla part --- */

typedef struct {
    binfile *b;
    const wchar_t *dir;
    const int *todo;     /* entry numbers */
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
    /* own handle per thread: positional reads do not contend on one file pointer */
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
        if (c && read_at(f, e->offset, c, (DWORD)e->csize)) {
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
        } else if (!ok) {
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

/* Removes cache dirs <base>\<16 hex>[.ok|.tmp] other than keep (old versions). */
static void remove_other_versions(const wchar_t *base, const char *keep16)
{
    wchar_t pat[MAX_PATH], p[MAX_PATH], keep[17];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    MultiByteToWideChar(CP_UTF8, 0, keep16, -1, keep, 17);
    _snwprintf(pat, MAX_PATH, L"%ls\\*", base);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        size_t n = wcslen(fd.cFileName), k;
        int hex = n >= 16;
        for (k = 0; hex && k < 16; k++) hex = iswxdigit(fd.cFileName[k]) != 0;
        if (!hex || !_wcsnicmp(fd.cFileName, keep, 16)) continue;
        if (n != 16 && _wcsicmp(fd.cFileName + 16, L".ok") && _wcsicmp(fd.cFileName + 16, L".zip") &&
            _wcsicmp(fd.cFileName + 16, L".tmp"))
            continue;
        _snwprintf(p, MAX_PATH, L"%ls\\%ls", base, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) hl_rmtree(p);
        else DeleteFileW(p);
        hl_log("cache: removed old %s", hl_u8(p));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static int marker_ok(const wchar_t *marker, const char *id)
{
    char *t = read_small(marker);
    int ok = t && strncmp(t, id, 64) == 0;
    free(t);
    return ok;
}

/* Unpacks the vanilla part to <mygames>\cache\repack\vanilla\<id16>\ (out). */
static int ensure_vanilla(binfile *b, const wchar_t *mygames, wchar_t out[MAX_PATH])
{
    wchar_t base[MAX_PATH], marker[MAX_PATH];
    char id16[17];
    int *todo, n = 0, i, full;
    DWORD t0 = GetTickCount();
    hlrpk_short_id(b->h.content_id, id16);
    _snwprintf(base, MAX_PATH, L"%ls\\cache\\repack\\vanilla", mygames);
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
        hl_log("vanilla: reusing %s (%d files checked in %lu ms)", hl_u8(out), b->n, GetTickCount() - t0);
        free(todo);
        return 1;
    }
    if (full) {
        DeleteFileW(marker);
        hl_log("vanilla: unpacking %d files to %s", n, hl_u8(out));
        progress_open();
    } else {
        hl_log("vanilla: %d file(s) missing or changed in %s; repairing them", n, hl_u8(out));
    }
    if (!unpack_entries(b, out, todo, n, full)) {
        progress_close();
        fail_msg(L"Half-Life", L"Could not unpack Half-Life to\n%ls\n\nIs the disk full? Details: %ls\\logs\\repack.log", out, mygames);
        free(todo);
        return 0;
    }
    progress_close();
    free(todo);
    write_file(marker, b->h.content_id, 64);
    hl_log("vanilla: %d file(s) unpacked in %lu ms", n, GetTickCount() - t0);
    remove_other_versions(base, id16);
    return 1;
}

/* ---------------------------------------------------------- mod part --- */

/* Unpacks a mod zip (bytes, already SHA-checked by the caller) to
 * <mygames>\cache\repack\mod\<sha16>\ (out). */
static int ensure_mod(const unsigned char *zip, size_t len, const char *sha, const wchar_t *mygames, wchar_t out[MAX_PATH])
{
    wchar_t base[MAX_PATH], marker[MAX_PATH], zpath[MAX_PATH], tmp[MAX_PATH], exe[MAX_PATH];
    char id16[17], got[65];
    hlrpk_short_id(sha, id16);
    _snwprintf(base, MAX_PATH, L"%ls\\cache\\repack\\mod", mygames);
    hl_mkdirs(base);
    _snwprintf(out, MAX_PATH, L"%ls\\%hs", base, id16);
    _snwprintf(marker, MAX_PATH, L"%ls\\%hs.ok", base, id16);
    _snwprintf(exe, MAX_PATH, L"%ls\\launcher\\hlmod.exe", out);
    if (marker_ok(marker, sha) && file_exists(exe)) {
        hl_log("mod: reusing %s", hl_u8(out));
        return 1;
    }
    if (!hl_sha256_hex(zip, len, got) || strcmp(got, sha) != 0) {
        fail_msg(L"Half-Life", L"The mod part of Half-Life.exe is damaged (SHA-256 mismatch).");
        return 0;
    }
    _snwprintf(zpath, MAX_PATH, L"%ls\\%hs.zip", base, id16);
    _snwprintf(tmp, MAX_PATH, L"%ls\\%hs.tmp", base, id16);
    hl_rmtree(tmp);
    hl_rmtree(out);
    hl_mkdirs(tmp);
    if (!write_file(zpath, zip, len) || !hl_extract_zip(zpath, tmp) || !MoveFileExW(tmp, out, 0)) {
        DeleteFileW(zpath);
        hl_rmtree(tmp);
        fail_msg(L"Half-Life", L"Could not unpack the mod part to\n%ls", out);
        return 0;
    }
    DeleteFileW(zpath);
    if (!file_exists(exe)) {
        fail_msg(L"Half-Life", L"The mod part has no launcher\\hlmod.exe.");
        return 0;
    }
    write_file(marker, sha, 64);
    hl_log("mod: unpacked to %s", hl_u8(out));
    remove_other_versions(base, id16);
    return 1;
}

/* ------------------------------------------------------------ update --- */

/* A newer mod kept in cache\repack\update\ because the exe folder was read-only. */
typedef struct {
    char version[48], sha[65], name[128];
    wchar_t path[MAX_PATH];
} pending_mod;

static int load_pending(const wchar_t *mygames, pending_mod *p)
{
    wchar_t f[MAX_PATH];
    char *t, *l, *ctx = NULL;
    memset(p, 0, sizeof *p);
    _snwprintf(f, MAX_PATH, L"%ls\\cache\\repack\\update\\pending.txt", mygames);
    if (!(t = read_small(f))) return 0;
    for (l = strtok_s(t, "\r\n", &ctx); l; l = strtok_s(NULL, "\r\n", &ctx)) {
        if (!strncmp(l, "version=", 8)) snprintf(p->version, sizeof p->version, "%s", l + 8);
        else if (!strncmp(l, "sha256=", 7)) snprintf(p->sha, sizeof p->sha, "%s", l + 7);
        else if (!strncmp(l, "name=", 5)) snprintf(p->name, sizeof p->name, "%s", l + 5);
    }
    free(t);
    if (!p->version[0] || strlen(p->sha) != 64 || !p->name[0] || strpbrk(p->name, "\\/:")) return 0;
    _snwprintf(p->path, MAX_PATH, L"%ls\\cache\\repack\\update\\%hs", mygames, p->name);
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
    unsigned char *stub; /* NULL = keep the current stub */
    size_t stub_len;
} new_release;

/* 1 = newer release downloaded and verified (r filled), 0 = nothing to do / offline / refused. */
static int fetch_update(const char *cur_version, new_release *r)
{
    char api[300], *test_base = NULL, envbuf[256], want[65], got[65];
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
    hl_log("update: newer release %s found (mod part %s)%s", rel.tag, cur_version, rel.stub_url[0] ? ", with a new stub" : "");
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
        char swant[65];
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

/* Writes <self>.new = stub + new zip + trailer, then swaps it in: running exe
 * -> .old, .new -> exe. Returns 1 if done, 0 if the folder is not writable
 * (or something failed; then nothing changed). */
static int replace_self(const selfinfo *s, const new_release *r)
{
    wchar_t nw[MAX_PATH], old[MAX_PATH];
    unsigned char *stub = r->stub;
    size_t stub_len = r->stub_len;
    hlrpk_trailer t = s->tr;
    uint8_t tb[HLRPK_TRAILER_SIZE];
    HANDLE f;
    int ok;
    _snwprintf(nw, MAX_PATH, L"%ls.new", s->self);
    _snwprintf(old, MAX_PATH, L"%ls.old", s->self);
    f = CreateFileW(nw, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        hl_log("update: cannot write next to the exe (%lu)", GetLastError());
        return 0;
    }
    if (!stub) {
        stub = read_self_part(s, 0, s->tr.mod_off);
        stub_len = (size_t)s->tr.mod_off;
    }
    t.mod_off = stub_len;
    t.mod_size = r->zip_len;
    strcpy(t.mod_sha, r->sha);
    snprintf(t.mod_version, sizeof t.mod_version, "%s", r->version);
    snprintf(t.mod_name, sizeof t.mod_name, "%s", r->name);
    hlrpk_trailer_write(tb, &t);
    ok = stub && write_all(f, stub, stub_len) && write_all(f, r->zip, r->zip_len) && write_all(f, tb, sizeof tb);
    CloseHandle(f);
    if (stub != r->stub) free(stub);
    if (!ok) {
        hl_log("update: writing %s failed", hl_u8(nw));
        DeleteFileW(nw);
        return 0;
    }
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
    _snwprintf(dir, MAX_PATH, L"%ls\\cache\\repack\\update", mygames);
    hl_mkdirs(dir);
    memset(p, 0, sizeof *p);
    _snwprintf(p->path, MAX_PATH, L"%ls\\%hs", dir, r->name);
    if (!write_file(p->path, r->zip, r->zip_len)) return 0;
    snprintf(text, sizeof text, "# newer mod part, kept here because the repack folder is read-only\r\n"
             "version=%s\r\nsha256=%s\r\nname=%s\r\n", r->version, r->sha, r->name);
    _snwprintf(f, MAX_PATH, L"%ls\\pending.txt", dir);
    if (!write_file(f, text, strlen(text))) return 0;
    strcpy(p->version, r->version);
    strcpy(p->sha, r->sha);
    strcpy(p->name, r->name);
    hl_log("update: the repack folder is read-only; mod %s kept in %s and used from there "
           "(the exe itself keeps mod %s)", r->version, hl_u8(p->path), exe_version);
    return 1;
}

/* ----------------------------------------------------------- running --- */

static int run_wait(wchar_t *cmd, DWORD flags, DWORD *code)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, flags, NULL, NULL, &si, &pi)) {
        hl_log("CreateProcess failed (%lu): %s", GetLastError(), hl_u8(cmd));
        return 0;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, code);
    CloseHandle(pi.hProcess);
    return 1;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    int argc = 0, i, no_update = 0, updated = 0, dry_run = 0;
    wchar_t profile[32] = L"";
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    static wchar_t cmd[8192], pass[4096];
    wchar_t mygames[MAX_PATH], vdir[MAX_PATH], mdir[MAX_PATH], old[MAX_PATH], env[8], *p;
    selfinfo s;
    binfile b;
    pending_mod pend;
    int have_pending;
    const char *cur_version;
    unsigned char *zip = NULL;
    size_t zip_len = 0;
    char zip_sha[65];
    DWORD code = 0;
    (void)inst; (void)prev; (void)cmdline; (void)show;

    SetErrorMode(SEM_FAILCRITICALERRORS);
    pass[0] = 0;
    for (i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--repack-updated")) { updated = 1; continue; }
        if (!wcscmp(argv[i], L"--test")) g_test = 1;
        if (!wcscmp(argv[i], L"--no-update")) no_update = 1;
        if (!wcscmp(argv[i], L"--dry-run")) dry_run = 1;
        if (!wcscmp(argv[i], L"--profile") && i + 1 < argc) { /* test: own profile, like hlmod.exe */
            const wchar_t *c;
            int ok = wcslen(argv[i + 1]) < 32 && argv[i + 1][0];
            for (c = argv[i + 1]; ok && *c; c++) ok = iswalnum(*c) != 0;
            if (ok) wcscpy(profile, argv[i + 1]);
        }
        if (!wcscmp(argv[i], L"--")) { /* the rest is for hl.exe */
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
    if (g_test && profile[0]) { /* same folder hlmod.exe --profile uses: Half-Life-test-<name> */
        static const wchar_t *sub[] = { L"config", L"saves", L"logs", L"cache" };
        size_t k;
        wcscat(mygames, L"-");
        wcscat(mygames, profile);
        CreateDirectoryW(mygames, NULL);
        for (k = 0; k < 4; k++) { wchar_t d[MAX_PATH]; _snwprintf(d, MAX_PATH, L"%ls\\%ls", mygames, sub[k]); CreateDirectoryW(d, NULL); }
    }
    hl_log_open(mygames, L"repack", 0);
    memset(&s, 0, sizeof s);
    GetModuleFileNameW(NULL, s.self, MAX_PATH);
    hl_log("Half-Life repack stub %s starting: %s%s", HLMOD_VERSION_FULL, hl_u8(s.self), g_test ? " (test mode)" : "");

    /* the in-place update of the previous start leaves <exe>.old behind */
    _snwprintf(old, MAX_PATH, L"%ls.old", s.self);
    if (file_exists(old)) {
        if (DeleteFileW(old)) hl_log("update: removed %s", hl_u8(old));
        else hl_log("update: %s still in use, removed next time", hl_u8(old));
    }

    if (!read_self(&s)) {
        fail_msg(L"Half-Life", L"Half-Life.exe is damaged (no repack data found at its end).\n\n%ls", s.self);
        return EXIT_SELF;
    }
    wcscpy(s.bin, s.self);
    p = wcsrchr(s.bin, L'.');
    if (p && !_wcsicmp(p, L".exe")) wcscpy(p, L".bin");
    else wcscat(s.bin, L".bin");
    hl_log("exe: mod part %s (%s), stub %llu bytes; wants bin %s", s.tr.mod_version, s.tr.mod_name,
           (unsigned long long)s.tr.mod_off, s.tr.bin_label);
    if (!open_bin(&s, &b)) return EXIT_BAD_BIN;

    /* which mod part: the embedded one, or a newer one kept in the cache */
    cur_version = s.tr.mod_version;
    have_pending = load_pending(mygames, &pend);
    if (have_pending) {
        hl_semver a, c;
        if (hl_semver_parse(pend.version, &a) && hl_semver_parse(s.tr.mod_version, &c) && hl_semver_compare(&a, &c) > 0) {
            cur_version = pend.version;
            hl_log("update: using the mod %s kept in %s (repack folder was read-only)", pend.version, hl_u8(pend.path));
        } else {
            have_pending = 0;
        }
    }

    if (no_update || updated || dry_run) {
        hl_log("update: skipped (%s)", updated ? "just updated" : dry_run ? "dry run" : "--no-update / HLMOD_NO_UPDATE");
    } else {
        new_release r;
        if (fetch_update(cur_version, &r)) {
            if (replace_self(&s, &r)) {
                wchar_t re[8192];
                re[0] = 0;
                append_arg(re, 8192, s.self);
                append_arg(re, 8192, L"--repack-updated"); /* before a "--" (the rest goes to hl.exe) */
                if (pass[0]) { wcscat(re, L" "); wcscat(re, pass); }
                hl_log("update: restarting into the updated exe");
                hl_log_close();
                if (!run_wait(re, 0, &code)) return EXIT_SELF;
                return (int)code;
            }
            if (keep_pending(mygames, &r, s.tr.mod_version, &pend)) {
                have_pending = 1;
                cur_version = pend.version;
            } else {
                hl_log("update: could not keep the new mod in the cache either; starting with %s", cur_version);
            }
            free(r.zip);
            free(r.stub);
        }
    }

    if (have_pending) {
        HANDLE f = CreateFileW(pend.path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        DWORD n = f != INVALID_HANDLE_VALUE ? GetFileSize(f, NULL) : 0, got = 0;
        if (n && n < MAX_ZIP_BYTES && (zip = (unsigned char *)malloc(n)) != NULL && ReadFile(f, zip, n, &got, NULL) && got == n) {
            zip_len = n;
            strcpy(zip_sha, pend.sha);
        } else {
            free(zip);
            zip = NULL;
            hl_log("update: cannot read %s; using the mod part of the exe", hl_u8(pend.path));
        }
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    }
    if (!zip) {
        zip = read_self_part(&s, s.tr.mod_off, s.tr.mod_size);
        zip_len = (size_t)s.tr.mod_size;
        strcpy(zip_sha, s.tr.mod_sha);
        if (!zip) { fail_msg(L"Half-Life", L"Cannot read the mod part of %ls", s.self); return EXIT_SELF; }
    }

    if (!ensure_vanilla(&b, mygames, vdir)) return EXIT_UNPACK;
    CloseHandle(b.f);
    if (!ensure_mod(zip, zip_len, zip_sha, mygames, mdir)) return EXIT_UNPACK;
    free(zip);

    cmd[0] = 0;
    {
        wchar_t exe[MAX_PATH];
        _snwprintf(exe, MAX_PATH, L"%ls\\launcher\\hlmod.exe", mdir);
        append_arg(cmd, 8192, exe);
    }
    append_arg(cmd, 8192, L"--hl-dir");
    append_arg(cmd, 8192, vdir);
    append_arg(cmd, 8192, L"--no-update");
    append_arg(cmd, 8192, L"--no-migrate");
    if (pass[0]) { wcscat(cmd, L" "); wcscat(cmd, pass); }
    hl_log("starting the mod launcher: %s", hl_u8(cmd));
    hl_log_close();
    if (!run_wait(cmd, CREATE_NO_WINDOW, &code)) {
        hl_log_open(mygames, L"repack", 0);
        fail_msg(L"Half-Life", L"Could not start the mod launcher:\n%ls", cmd);
        return EXIT_SELF;
    }
    hl_log_open(mygames, L"repack", 0);
    hl_log("mod launcher exited with code %lu", code);
    hl_log_close();
    return (int)code;
}
