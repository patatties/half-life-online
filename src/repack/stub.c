/* Half-Life.exe - single-file wrapper for the non-Steam Half-Life build
 * (2005, 1.1.2.0 / build 3266 / protocol 47, KingSOFT "Half-Life - Non Steam").
 *
 *   Half-Life.exe = this stub + the whole game as one hlrpk bin + trailer
 *                   (classic_format.h).
 *
 * At start: check the embedded bin, unpack it once to
 *   Documents\My Games\Half-Life\cache\game\<id16>\
 * (checked per file with SHA-256; later starts only compare sizes and repair
 * what differs), then start <that folder>\hl.exe -nomaster -insecure and wait
 * for it. Nothing is written next to the exe. No Steam.
 * Log: Documents\My Games\Half-Life\logs\classic.log
 * Prototype (work\nosteam): no mod part and no updater yet.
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

/* Unpacks the game to <mygames>\cache\game\<id16>\ (out). */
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
        fail_msg(L"Half-Life", L"Could not unpack Half-Life to\n%ls\n\nIs the disk full? Details: %ls\\logs\\classic.log", out, mygames);
        free(todo);
        return 0;
    }
    progress_close();
    free(todo);
    write_file(marker, b->h.content_id, 64);
    hl_log("game: %d file(s) unpacked in %lu ms", n, GetTickCount() - t0);
    return 1;
}

/* ----------------------------------------------------------- running --- */

static int run_wait(wchar_t *cmd, const wchar_t *cwd, DWORD flags, DWORD *code)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, flags, NULL, cwd, &si, &pi)) {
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
    int argc = 0, i, dry_run = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    static wchar_t cmd[8192], pass[4096];
    wchar_t mygames[MAX_PATH], vdir[MAX_PATH];
    selfinfo s;
    binfile b;
    DWORD code = 0;
    (void)inst; (void)prev; (void)cmdline; (void)show;

    SetErrorMode(SEM_FAILCRITICALERRORS);
    pass[0] = 0;
    for (i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--test")) g_test = 1;
        if (!wcscmp(argv[i], L"--dry-run")) dry_run = 1;
        if (!wcscmp(argv[i], L"--")) {
            for (; i < argc; i++) append_arg(pass, 4096, argv[i]);
            break;
        }
        append_arg(pass, 4096, argv[i]);
    }

    if (!hl_mygames_dir(mygames, g_test)) {
        if (!g_test) MessageBoxW(NULL, L"Cannot find the Documents folder.", L"Half-Life", MB_OK | MB_ICONERROR);
        return EXIT_SELF;
    }
    hl_log_open(mygames, L"classic", 0);
    memset(&s, 0, sizeof s);
    GetModuleFileNameW(NULL, s.self, MAX_PATH);
    hl_log("Half-Life classic stub starting: %s%s", hl_u8(s.self), g_test ? " (test mode)" : "");
    if (!read_self(&s)) {
        fail_msg(L"Half-Life", L"Half-Life.exe is damaged (no game data found at its end).\n\n%ls", s.self);
        return EXIT_SELF;
    }
    hl_log("exe: %s (%s), %llu bytes, game data at %llu (%llu bytes)", s.tr.version, s.tr.label,
           (unsigned long long)s.exe_size, (unsigned long long)s.tr.bin_off, (unsigned long long)s.tr.bin_size);
    if (!open_bin(&s, &b)) return EXIT_BAD_BIN;
    if (!ensure_game(&b, mygames, vdir)) return EXIT_UNPACK;
    CloseHandle(b.f);

    cmd[0] = 0;
    {
        wchar_t exe[MAX_PATH];
        _snwprintf(exe, MAX_PATH, L"%ls\\hl.exe", vdir);
        append_arg(cmd, 8192, exe);
    }
    append_arg(cmd, 8192, L"-nomaster");
    append_arg(cmd, 8192, L"-insecure");
    if (pass[0]) { wcscat(cmd, L" "); wcscat(cmd, pass); }
    hl_log("starting: %s (in %s)", hl_u8(cmd), hl_u8(vdir));
    hl_log_close();
    if (dry_run) return 0;
    if (!run_wait(cmd, vdir, 0, &code)) {
        hl_log_open(mygames, L"classic", 0);
        fail_msg(L"Half-Life", L"Could not start Half-Life:\n%ls", cmd);
        return EXIT_SELF;
    }
    hl_log_open(mygames, L"classic", 0);
    hl_log("Half-Life exited with code %lu", code);
    hl_log_close();
    return (int)code;
}
