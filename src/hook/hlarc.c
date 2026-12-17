#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <wchar.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "classic_format.h"
#include "vfsarc.h"

#define MAX_FILES 1024
#define MAX_MAPS  256
#define MAX_VIEWS 256
#define MAX_FINDS 128

typedef struct {
    wchar_t *path;   /* original case, relative */
    wchar_t *lower;  /* lowercase relative */
    uint64_t off, size, mtime;
} arc_entry;

typedef struct { HANDLE h; int ent; uint64_t pos; int used; } vfile;
typedef struct { HANDLE h; int ent; int used; } vmap;
typedef struct { void *p; size_t size; int used; } vview;
typedef struct { HANDLE h; WIN32_FIND_DATAW *items; int n, idx; int used; } vfind;

static CRITICAL_SECTION g_cs;
static int g_active;
static wchar_t g_root[1024];
static size_t g_root_len;
static wchar_t g_self_path[1024];
static HANDLE g_arc = INVALID_HANDLE_VALUE;
static uint64_t g_data_off, g_data_size;
static arc_entry *g_entries;
static int g_n;
static int *g_ht;
static size_t g_ht_n;
static vfile g_files[MAX_FILES];
static vmap g_maps[MAX_MAPS];
static vview g_views[MAX_VIEWS];
static vfind g_finds[MAX_FINDS];
static long g_opens, g_misses;

static HANDLE (WINAPI *pCreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static BOOL (WINAPI *pReadFile)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
static BOOL (WINAPI *pWriteFile)(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED);
static BOOL (WINAPI *pSetFilePointerEx)(HANDLE, LARGE_INTEGER, PLARGE_INTEGER, DWORD);
static BOOL (WINAPI *pCloseHandle)(HANDLE);
static DWORD (WINAPI *pGetFileAttributesW)(LPCWSTR);
static BOOL (WINAPI *pCreateDirectoryW)(LPCWSTR, LPSECURITY_ATTRIBUTES);

static void load_real_fns(void)
{
    HMODULE k;
    if (pCreateFileW) return;
    k = GetModuleHandleW(L"kernel32.dll");
    pCreateFileW = (void *)GetProcAddress(k, "CreateFileW");
    pReadFile = (void *)GetProcAddress(k, "ReadFile");
    pWriteFile = (void *)GetProcAddress(k, "WriteFile");
    pSetFilePointerEx = (void *)GetProcAddress(k, "SetFilePointerEx");
    pCloseHandle = (void *)GetProcAddress(k, "CloseHandle");
    pGetFileAttributesW = (void *)GetProcAddress(k, "GetFileAttributesW");
    pCreateDirectoryW = (void *)GetProcAddress(k, "CreateDirectoryW");
}

/* ---- helpers ---- */

static void lower_w(wchar_t *s)
{
    for (; *s; s++) *s = (wchar_t)towlower(*s);
}

static int starts_i(const wchar_t *s, const wchar_t *p, size_t n)
{
    return _wcsnicmp(s, p, n) == 0;
}

static int full_path(const wchar_t *in, wchar_t *out, size_t cap)
{
    DWORD n;
    if (!in || !*in) return 0;
    n = GetFullPathNameW(in, (DWORD)cap, out, NULL);
    if (!n || n >= cap) return 0;
    if (out[0] == L'\\' && out[1] == L'\\' && (out[2] == L'?' || out[2] == L'.') && out[3] == L'\\') {
        size_t l = wcslen(out + 4) + 1;
        if (l <= cap) memmove(out, out + 4, l * sizeof(wchar_t));
    }
    return 1;
}

static void strip_trail(wchar_t *s)
{
    size_t n = wcslen(s);
    while (n > 3 && (s[n - 1] == L'\\' || s[n - 1] == L'/')) s[--n] = 0;
}

/* full path -> lowercase relative path (without the root); 0 if outside root. */
static int rel_of(const wchar_t *full, wchar_t *rel, size_t cap)
{
    size_t i;
    if (!g_root_len || _wcsnicmp(full, g_root, g_root_len) != 0) return 0;
    if (full[g_root_len] != L'\\' && full[g_root_len] != 0) return 0;
    if (full[g_root_len] == 0) { rel[0] = 0; return 1; }
    for (i = 0; full[g_root_len + 1 + i]; i++) {
        if (i + 1 >= cap) return 0;
        rel[i] = (wchar_t)towlower(full[g_root_len + 1 + i] == L'/' ? L'\\' : full[g_root_len + 1 + i]);
    }
    rel[i] = 0;
    return 1;
}

static int rel_of_any(const wchar_t *path, wchar_t *rel, size_t cap)
{
    wchar_t full[1024], lb[1024];
    DWORD m;
    if (!full_path(path, full, 1024)) return 0;
    strip_trail(full);
    if (rel_of(full, rel, cap)) return 1;
    /* short (8.3) path from the engine: map through the long form */
    m = GetLongPathNameW(full, lb, 1024);
    if (m > 0 && m < 1024) {
        strip_trail(lb);
        return rel_of(lb, rel, cap);
    }
    return 0;
}

static unsigned hash_w(const wchar_t *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++) { h ^= (unsigned)(*s & 0xff); h *= 16777619u; }
    return h;
}

static int find_entry(const wchar_t *lower_rel)
{
    size_t mask;
    if (!g_ht) return -1;
    mask = g_ht_n - 1;
    {
        size_t i = hash_w(lower_rel) & mask;
        for (;;) {
            int v = g_ht[i];
            if (!v) return -1;
            if (wcscmp(g_entries[v - 1].lower, lower_rel) == 0) return v - 1;
            i = (i + 1) & mask;
        }
    }
}

static int is_dir_rel(const wchar_t *lower_rel)
{
    size_t plen = wcslen(lower_rel);
    wchar_t prefix[1024];
    int i;
    if (!*lower_rel) return 1;
    if (plen + 2 >= 1024) return 0;
    wcscpy(prefix, lower_rel);
    wcscat(prefix, L"\\");
    plen++;
    for (i = 0; i < g_n; i++)
        if (starts_i(g_entries[i].lower, prefix, plen)) return 1;
    return 0;
}

static int archive_read(const arc_entry *e, uint64_t off, void *buf, size_t n)
{
    unsigned char *p = (unsigned char *)buf;
    size_t done = 0;
    if (!g_arc || g_arc == INVALID_HANDLE_VALUE) return 0;
    if (off > e->size || n > e->size - off) return 0;
    EnterCriticalSection(&g_cs);
    while (done < n) {
        LARGE_INTEGER li;
        DWORD got = 0, k = (DWORD)((n - done) > (1u << 30) ? (1u << 30) : (n - done));
        li.QuadPart = (LONGLONG)(g_data_off + e->off + off + done);
        if (!pSetFilePointerEx(g_arc, li, NULL, FILE_BEGIN) || !pReadFile(g_arc, p + done, k, &got, NULL) || !got) {
            LeaveCriticalSection(&g_cs);
            return 0;
        }
        done += got;
    }
    LeaveCriticalSection(&g_cs);
    return 1;
}

static HANDLE make_fake(void)
{
    HANDLE h = pCreateFileW(g_self_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, 0, NULL);
    return h;
}

static int phys_exists(const wchar_t *p)
{
    DWORD a = pGetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES;
}

static int ensure_dir_chain(const wchar_t *dir)
{
    wchar_t tmp[1024];
    DWORD a;
    wchar_t *s;
    if (!*dir) return 1;
    a = pGetFileAttributesW(dir);
    if (a != INVALID_FILE_ATTRIBUTES) return (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    wcscpy(tmp, dir);
    s = wcsrchr(tmp, L'\\');
    if (s && s > tmp + 2) { *s = 0; ensure_dir_chain(tmp); *s = L'\\'; }
    pCreateDirectoryW(dir, NULL);
    return 1;
}

static int wild_match(const wchar_t *pat, const wchar_t *name)
{
    if (!*pat) return !*name;
    if (*pat == L'*') {
        for (;;) {
            if (wild_match(pat + 1, name)) return 1;
            if (!*name) return 0;
            name++;
        }
    }
    if (!*name) return 0;
    if (*pat == L'?' || towlower(*pat) == towlower(*name)) return wild_match(pat + 1, name + 1);
    return 0;
}

/* ---- init ---- */

int hlarc_active(void) { return g_active; }

int hlarc_init(const wchar_t *repack_exe, const wchar_t *root_dir)
{
    HANDLE f;
    LARGE_INTEGER sz;
    uint8_t tb[HLCP_TRAILER_SIZE];
    hlcp_trailer t;
    unsigned char *idx = NULL;
    char hex[65];
    uint32_t count = 0, i;
    size_t pos = HLCP_IDX_HDR_SIZE, ht;
    DWORD got = 0;
    if (g_active) return 1;
    load_real_fns();
    if (!pCreateFileW || !pReadFile || !pSetFilePointerEx || !pCloseHandle || !repack_exe || !*repack_exe || !root_dir || !*root_dir)
        return 0;
    InitializeCriticalSection(&g_cs);
    if (!full_path(root_dir, g_root, 1024)) return 0;
    strip_trail(g_root);
    lower_w(g_root);
    g_root_len = wcslen(g_root);
    if (!full_path(repack_exe, g_self_path, 1024)) return 0;
    {
        wchar_t lb[1024];
        DWORD m = GetLongPathNameW(g_self_path, lb, 1024);
        if (m > 0 && m < 1024) wcscpy(g_self_path, lb);
    }
    f = pCreateFileW(g_self_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { hl_log("vfs: cannot open repack exe %s", hl_u8(g_self_path)); return 0; }
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < HLCP_TRAILER_SIZE) { pCloseHandle(f); return 0; }
    {
        LARGE_INTEGER li;
        li.QuadPart = sz.QuadPart - HLCP_TRAILER_SIZE;
        if (!pSetFilePointerEx(f, li, NULL, FILE_BEGIN) || !pReadFile(f, tb, sizeof tb, &got, NULL) || got != sizeof tb ||
            !hlcp_trailer_read(tb, (uint64_t)sz.QuadPart, &t)) {
            pCloseHandle(f);
            hl_log("vfs: no compatible v3 repack trailer in %s", hl_u8(g_self_path));
            return 0;
        }
    }
    idx = (unsigned char *)malloc((size_t)t.index_size);
    if (!idx || t.index_size > (64u << 20)) { free(idx); pCloseHandle(f); hl_log("vfs: index too large"); return 0; }
    {
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)t.index_off;
        if (!pSetFilePointerEx(f, li, NULL, FILE_BEGIN) || !pReadFile(f, idx, (DWORD)t.index_size, &got, NULL) ||
            got != t.index_size) {
            free(idx); pCloseHandle(f); hl_log("vfs: cannot read index"); return 0;
        }
    }
    pCloseHandle(f);
    if (!hl_sha256_hex(idx, (size_t)t.index_size, hex) || strcmp(hex, t.index_sha) != 0 ||
        !hlcp_idx_header_read(idx, &count)) {
        free(idx);
        hl_log("vfs: index hash mismatch");
        return 0;
    }
    g_entries = (arc_entry *)calloc(count ? count : 1, sizeof *g_entries);
    if (!g_entries) { free(idx); return 0; }
    for (i = 0; i < count; i++) {
        hlcp_entry e;
        int err = 0;
        wchar_t tmp[HLCP_MAX_PATH + 1];
        int wl;
        if (!hlcp_entry_next(idx, (size_t)t.index_size, &pos, &e, t.data_size, &err) || err) {
            hl_log("vfs: bad index entry %u", i);
            free(idx);
            return 0;
        }
        wl = MultiByteToWideChar(CP_UTF8, 0, e.path, -1, tmp, HLCP_MAX_PATH + 1);
        if (wl <= 1) { free(idx); return 0; }
        g_entries[i].path = (wchar_t *)malloc((size_t)wl * sizeof(wchar_t));
        g_entries[i].lower = (wchar_t *)malloc((size_t)wl * sizeof(wchar_t));
        if (!g_entries[i].path || !g_entries[i].lower) { free(idx); return 0; }
        wcscpy(g_entries[i].path, tmp);
        wcscpy(g_entries[i].lower, tmp);
        lower_w(g_entries[i].lower);
        g_entries[i].off = e.off;
        g_entries[i].size = e.size;
        g_entries[i].mtime = e.mtime;
    }
    if (pos != t.index_size) { free(idx); return 0; }
    free(idx);
    g_n = (int)count;
    ht = 1024;
    while (ht < (size_t)g_n * 4) ht *= 2;
    g_ht_n = ht;
    g_ht = (int *)calloc(g_ht_n, sizeof *g_ht);
    if (!g_ht) return 0;
    for (i = 0; i < (uint32_t)g_n; i++) {
        size_t k = hash_w(g_entries[i].lower) & (g_ht_n - 1);
        while (g_ht[k]) k = (k + 1) & (g_ht_n - 1);
        g_ht[k] = (int)i + 1;
    }
    g_data_off = t.data_off;
    g_data_size = t.data_size;
    g_arc = pCreateFileW(g_self_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, 0, NULL);
    if (g_arc == INVALID_HANDLE_VALUE) { g_arc = INVALID_HANDLE_VALUE; return 0; }
    g_active = 1;
    hl_log("vfs: archive active: %d files, %llu bytes, repack %s", g_n, (unsigned long long)g_data_size,
           hl_u8(g_self_path));
    return 1;
}

/* ---- handles ---- */

static vfile *file_slot(HANDLE h)
{
    int i;
    for (i = 0; i < MAX_FILES; i++) if (g_files[i].used && g_files[i].h == h) return &g_files[i];
    return NULL;
}
static vmap *map_slot(HANDLE h)
{
    int i;
    for (i = 0; i < MAX_MAPS; i++) if (g_maps[i].used && g_maps[i].h == h) return &g_maps[i];
    return NULL;
}
static vfind *find_slot(HANDLE h)
{
    int i;
    for (i = 0; i < MAX_FINDS; i++) if (g_finds[i].used && g_finds[i].h == h) return &g_finds[i];
    return NULL;
}

int hlarc_is_handle(HANDLE h)
{
    int r;
    if (!g_active || !h) return 0;
    EnterCriticalSection(&g_cs);
    r = file_slot(h) != NULL;
    LeaveCriticalSection(&g_cs);
    return r;
}

int hlarc_is_find(HANDLE h)
{
    int r;
    if (!g_active || !h) return 0;
    EnterCriticalSection(&g_cs);
    r = find_slot(h) != NULL;
    LeaveCriticalSection(&g_cs);
    return r;
}

int hlarc_is_map(HANDLE h)
{
    int r;
    if (!g_active || !h) return 0;
    EnterCriticalSection(&g_cs);
    r = map_slot(h) != NULL;
    LeaveCriticalSection(&g_cs);
    return r;
}

int hlarc_open(const wchar_t *full, HANDLE *out)
{
    wchar_t rel[1024];
    int ent, i;
    HANDLE h;
    if (!g_active || !full || !out) return 0;
    if (!rel_of_any(full, rel, 1024) || !*rel) return 0;
    EnterCriticalSection(&g_cs);
    ent = find_entry(rel);
    if (ent < 0) {
        g_misses++;
        LeaveCriticalSection(&g_cs);
        return 0;
    }
    for (i = 0; i < MAX_FILES && g_files[i].used; i++) {}
    if (i == MAX_FILES) { LeaveCriticalSection(&g_cs); return 0; }
    h = make_fake();
    if (h == INVALID_HANDLE_VALUE) { LeaveCriticalSection(&g_cs); return 0; }
    g_files[i].used = 1;
    g_files[i].h = h;
    g_files[i].ent = ent;
    g_files[i].pos = 0;
    g_opens++;
    LeaveCriticalSection(&g_cs);
    if (g_opens <= 60) hl_log("vfs open %s (%llu bytes)", hl_u8(g_entries[ent].path), (unsigned long long)g_entries[ent].size);
    else if (g_opens % 500 == 0) hl_log("vfs: %ld virtual opens", g_opens);
    *out = h;
    return 1;
}

int hlarc_read(HANDLE h, void *buf, DWORD n, DWORD *got)
{
    vfile *f;
    uint64_t avail, pos;
    DWORD k;
    int ent, ok;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = file_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    ent = f->ent;
    pos = f->pos;
    avail = pos < g_entries[ent].size ? g_entries[ent].size - pos : 0;
    k = (DWORD)(n < avail ? n : avail);
    if (k == 0) ok = 1;
    else { LeaveCriticalSection(&g_cs); ok = archive_read(&g_entries[ent], pos, buf, k); EnterCriticalSection(&g_cs); f = file_slot(h); }
    if (f) { if (ok) f->pos = pos + k; }
    LeaveCriticalSection(&g_cs);
    if (!ok) { SetLastError(ERROR_READ_FAULT); if (got) *got = 0; return 0; }
    if (got) *got = k;
    return 1;
}

int hlarc_seek(HANDLE h, int64_t dist, DWORD method, int64_t *new_pos)
{
    vfile *f;
    int64_t base, np;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = file_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    base = method == FILE_BEGIN ? 0 : (method == FILE_CURRENT ? (int64_t)f->pos : (int64_t)g_entries[f->ent].size);
    np = base + dist;
    if (np < 0) { LeaveCriticalSection(&g_cs); SetLastError(ERROR_NEGATIVE_SEEK); return 0; }
    f->pos = (uint64_t)np;
    LeaveCriticalSection(&g_cs);
    if (new_pos) *new_pos = np;
    return 1;
}

int hlarc_size(HANDLE h, uint64_t *size)
{
    vfile *f;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = file_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    *size = g_entries[f->ent].size;
    LeaveCriticalSection(&g_cs);
    return 1;
}

int hlarc_info(HANDLE h, BY_HANDLE_FILE_INFORMATION *info)
{
    vfile *f;
    arc_entry *e;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = file_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    e = &g_entries[f->ent];
    memset(info, 0, sizeof *info);
    info->dwFileAttributes = FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY;
    info->ftLastWriteTime.dwLowDateTime = (DWORD)e->mtime;
    info->ftLastWriteTime.dwHighDateTime = (DWORD)(e->mtime >> 32);
    info->nFileSizeHigh = (DWORD)(e->size >> 32);
    info->nFileSizeLow = (DWORD)e->size;
    info->nNumberOfLinks = 1;
    info->nFileIndexHigh = 0x484c;
    info->nFileIndexLow = (DWORD)f->ent;
    LeaveCriticalSection(&g_cs);
    return 1;
}

int hlarc_close(HANDLE h)
{
    vfile *f;
    vmap *m;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    if ((f = file_slot(h)) != NULL) { f->used = 0; pCloseHandle(h); LeaveCriticalSection(&g_cs); return 1; }
    if ((m = map_slot(h)) != NULL) { m->used = 0; pCloseHandle(h); LeaveCriticalSection(&g_cs); return 1; }
    LeaveCriticalSection(&g_cs);
    return 0;
}

int hlarc_create_map(HANDLE h_file, HANDLE *out_map)
{
    vfile *f;
    vmap *m;
    HANDLE h;
    int i;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = file_slot(h_file);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    for (i = 0; i < MAX_MAPS && g_maps[i].used; i++) {}
    if (i == MAX_MAPS) { LeaveCriticalSection(&g_cs); return 0; }
    h = make_fake();
    if (h == INVALID_HANDLE_VALUE) { LeaveCriticalSection(&g_cs); return 0; }
    m = &g_maps[i];
    m->used = 1;
    m->h = h;
    m->ent = f->ent;
    LeaveCriticalSection(&g_cs);
    *out_map = h;
    return 1;
}

int hlarc_map_view(HANDLE h_map, uint64_t off, uint64_t bytes, void **out_ptr)
{
    vmap *m;
    int ent, i;
    uint64_t avail, n;
    void *p;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    m = map_slot(h_map);
    if (!m) { LeaveCriticalSection(&g_cs); return 0; }
    ent = m->ent;
    if (off > g_entries[ent].size) { LeaveCriticalSection(&g_cs); return 0; }
    avail = g_entries[ent].size - off;
    n = (bytes == 0 || bytes > avail) ? avail : bytes;
    for (i = 0; i < MAX_VIEWS && g_views[i].used; i++) {}
    if (i == MAX_VIEWS) { LeaveCriticalSection(&g_cs); return 0; }
    LeaveCriticalSection(&g_cs);
    p = VirtualAlloc(NULL, (SIZE_T)(n ? n : 1), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) return 0;
    if (n && !archive_read(&g_entries[ent], off, p, (size_t)n)) { VirtualFree(p, 0, MEM_RELEASE); return 0; }
    EnterCriticalSection(&g_cs);
    g_views[i].used = 1;
    g_views[i].p = p;
    g_views[i].size = (size_t)n;
    LeaveCriticalSection(&g_cs);
    *out_ptr = p;
    return 1;
}

int hlarc_unmap(void *ptr)
{
    int i;
    if (!g_active || !ptr) return 0;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < MAX_VIEWS; i++) {
        if (g_views[i].used && g_views[i].p == ptr) {
            void *p = g_views[i].p;
            g_views[i].used = 0;
            g_views[i].p = NULL;
            LeaveCriticalSection(&g_cs);
            VirtualFree(p, 0, MEM_RELEASE);
            return 1;
        }
    }
    LeaveCriticalSection(&g_cs);
    return 0;
}

/* ---- attributes / find ---- */

int hlarc_attr(const wchar_t *full_in, DWORD *attrs, uint64_t *size, FILETIME *mtime)
{
    wchar_t full[1024], rel[1024];
    int ent;
    if (!g_active || !full_in) return 0;
    if (!full_path(full_in, full, 1024)) return 0;
    strip_trail(full);
    {
        size_t l = wcslen(full);
        if (l == g_root_len && _wcsnicmp(full, g_root, g_root_len) == 0) {
            if (attrs) *attrs = FILE_ATTRIBUTE_DIRECTORY;
            if (size) *size = 0;
            if (mtime) memset(mtime, 0, sizeof *mtime);
            return 1;
        }
    }
    if (!rel_of(full, rel, 1024) || !*rel) return 0;
    EnterCriticalSection(&g_cs);
    ent = find_entry(rel);
    if (ent >= 0) {
        arc_entry *e = &g_entries[ent];
        if (attrs) *attrs = FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY;
        if (size) *size = e->size;
        if (mtime) {
            mtime->dwLowDateTime = (DWORD)e->mtime;
            mtime->dwHighDateTime = (DWORD)(e->mtime >> 32);
        }
        LeaveCriticalSection(&g_cs);
        return 1;
    }
    LeaveCriticalSection(&g_cs);
    if (is_dir_rel(rel)) {
        if (attrs) *attrs = FILE_ATTRIBUTE_DIRECTORY;
        if (size) *size = 0;
        if (mtime) memset(mtime, 0, sizeof *mtime);
        return 1;
    }
    return 0;
}

static void add_item(WIN32_FIND_DATAW *items, int *n, int max, const wchar_t *name, int is_dir, uint64_t size, uint64_t mtime)
{
    int i;
    for (i = 0; i < *n; i++) if (_wcsicmp(items[i].cFileName, name) == 0) return;
    if (*n >= max) return;
    memset(&items[*n], 0, sizeof items[*n]);
    items[*n].dwFileAttributes = is_dir ? FILE_ATTRIBUTE_DIRECTORY : (FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY);
    items[*n].nFileSizeHigh = (DWORD)(size >> 32);
    items[*n].nFileSizeLow = (DWORD)size;
    items[*n].ftLastWriteTime.dwLowDateTime = (DWORD)mtime;
    items[*n].ftLastWriteTime.dwHighDateTime = (DWORD)(mtime >> 32);
    wcsncpy(items[*n].cFileName, name, MAX_PATH - 1);
    items[*n].cFileName[MAX_PATH - 1] = 0;
    (*n)++;
}

int hlarc_find_first(const wchar_t *pattern_in, WIN32_FIND_DATAW *out, HANDLE *out_handle)
{
    wchar_t full[1024], dir[1024], pat[260], rel_dir[1024];
    size_t l, sl;
    WIN32_FIND_DATAW *items;
    int n = 0, i, ent;
    HANDLE h;
    if (!g_active || !pattern_in || !out || !out_handle) return 0;
    if (!full_path(pattern_in, full, 1024)) return 0;
    l = wcslen(full);
    sl = l;
    while (sl > 0 && full[sl - 1] != L'\\') sl--;
    if (sl == 0) return 0;
    wcsncpy(dir, full, sl);
    dir[sl] = 0;
    strip_trail(dir);
    if (wcslen(full + sl) >= 260) return 0;
    wcscpy(pat, full + sl);
    lower_w(pat);
    if (!rel_of(dir, rel_dir, 1024)) return 0;
    EnterCriticalSection(&g_cs);
    if (!is_dir_rel(rel_dir) && !(*rel_dir == 0)) { LeaveCriticalSection(&g_cs); return 0; }
    items = (WIN32_FIND_DATAW *)calloc(8192, sizeof *items);
    if (!items) { LeaveCriticalSection(&g_cs); return 0; }
    /* prefix in entries is lower rel_dir + "\" */
    {
        wchar_t prefix[1024];
        size_t pref_len;
        if (*rel_dir) { wcscpy(prefix, rel_dir); wcscat(prefix, L"\\"); }
        else prefix[0] = 0;
        pref_len = wcslen(prefix);
        for (i = 0; i < g_n; i++) {
            arc_entry *e = &g_entries[i];
            const wchar_t *rest;
            if (pref_len && !starts_i(e->lower, prefix, pref_len)) continue;
            rest = e->lower + pref_len;
            if (!*rest) continue;
            {
                const wchar_t *bs = wcschr(rest, L'\\');
                if (bs) {
                    wchar_t dname[260];
                    size_t dl = (size_t)(bs - rest);
                    if (dl >= 260) continue;
                    wmemcpy(dname, rest, dl);
                    dname[dl] = 0;
                    if (wild_match(pat, dname)) add_item(items, &n, 8192, dname, 1, 0, 0);
                } else {
                    if (wild_match(pat, rest)) {
                        const wchar_t *base = wcsrchr(e->path, L'\\');
                        add_item(items, &n, 8192, base ? base + 1 : e->path, 0, e->size, e->mtime);
                    }
                }
            }
        }
    }
    LeaveCriticalSection(&g_cs);
    if (n == 0) { free(items); SetLastError(ERROR_FILE_NOT_FOUND); return 0; }
    for (i = 0; i < MAX_FINDS && g_finds[i].used; i++) {}
    if (i == MAX_FINDS) { free(items); SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    h = make_fake();
    if (h == INVALID_HANDLE_VALUE) { free(items); return 0; }
    *out = items[0];
    EnterCriticalSection(&g_cs);
    g_finds[i].used = 1;
    g_finds[i].h = h;
    g_finds[i].items = items;
    g_finds[i].n = n;
    g_finds[i].idx = 0;
    LeaveCriticalSection(&g_cs);
    *out_handle = h;
    (void)ent;
    return 1;
}

int hlarc_find_next(HANDLE h, WIN32_FIND_DATAW *out)
{
    vfind *f;
    int idx;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = find_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    idx = ++f->idx;
    if (idx >= f->n) { LeaveCriticalSection(&g_cs); SetLastError(ERROR_NO_MORE_FILES); return 0; }
    *out = f->items[idx];
    LeaveCriticalSection(&g_cs);
    return 1;
}

int hlarc_find_close(HANDLE h)
{
    vfind *f;
    if (!g_active) return 0;
    EnterCriticalSection(&g_cs);
    f = find_slot(h);
    if (!f) { LeaveCriticalSection(&g_cs); return 0; }
    pCloseHandle(h);
    free(f->items);
    f->used = 0;
    f->items = NULL;
    LeaveCriticalSection(&g_cs);
    return 1;
}

int hlarc_materialize(const wchar_t *full_in, const wchar_t *dest)
{
    wchar_t full[1024], rel[1024], tmp[1024];
    int ent;
    HANDLE o;
    unsigned char *buf;
    uint64_t off = 0;
    int ok = 1;
    wchar_t *s;
    if (!g_active || !full_in || !dest) return 0;
    if (!full_path(full_in, full, 1024)) return 0;
    strip_trail(full);
    if (!rel_of(full, rel, 1024) || !*rel) return 0;
    EnterCriticalSection(&g_cs);
    ent = find_entry(rel);
    LeaveCriticalSection(&g_cs);
    if (ent < 0) return 0;
    wcsncpy(tmp, dest, 1023);
    tmp[1023] = 0;
    s = wcsrchr(tmp, L'\\');
    if (s) { *s = 0; ensure_dir_chain(tmp); *s = L'\\'; }
    o = pCreateFileW(dest, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (o == INVALID_HANDLE_VALUE) return 0;
    buf = (unsigned char *)malloc(1u << 20);
    if (!buf) { pCloseHandle(o); return 0; }
    while (ok && off < g_entries[ent].size) {
        DWORD k = (DWORD)((g_entries[ent].size - off) > (1u << 20) ? (1u << 20) : (g_entries[ent].size - off)), w = 0;
        ok = archive_read(&g_entries[ent], off, buf, k) && pWriteFile(o, buf, k, &w, NULL) && w == k;
        off += k;
    }
    free(buf);
    pCloseHandle(o);
    if (!ok) DeleteFileW(dest);
    return ok;
}
