/* hlrepack.exe - build tool for the repack (fase 6). Our own code; it never
 * contains game files itself, it only packs a folder the user points it at.
 *
 *   hlrepack bin <srcdir> <listfile> <out.bin> <label> [store|xpress]
 *       packs the files named in listfile (UTF-8, one relative path per line)
 *   hlrepack exe <stub.exe> <mod.zip> <mod-version> <file.bin> <out.exe>
 *       Half-Life.exe = stub + mod zip + trailer naming the .bin
 *   hlrepack info <file.exe|file.bin>
 *   hlrepack verify <file.bin>      decompress every blob and check its SHA-256
 *
 * Format: src/repack/hlrpk.h. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <compressapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlrpk.h"
#include "hlmod_core.h"

static int die(const char *msg)
{
    fprintf(stderr, "hlrepack: %s\n", msg);
    return 1;
}

static wchar_t *wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static unsigned char *read_file(const wchar_t *p, uint64_t *len, FILETIME *mt)
{
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER sz;
    unsigned char *b = NULL;
    DWORD got;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart < (1ll << 31) &&
        (b = (unsigned char *)malloc((size_t)sz.QuadPart + 1)) != NULL) {
        if (!ReadFile(f, b, (DWORD)sz.QuadPart, &got, NULL) || got != (DWORD)sz.QuadPart) { free(b); b = NULL; }
        else { *len = (uint64_t)sz.QuadPart; if (mt) GetFileTime(f, NULL, NULL, mt); }
    }
    CloseHandle(f);
    return b;
}

static int hex2bin(const char *hex, uint8_t out[32])
{
    int i;
    for (i = 0; i < 32; i++) {
        unsigned v;
        if (sscanf(hex + 2 * i, "%2x", &v) != 1) return 0;
        out[i] = (uint8_t)v;
    }
    return 1;
}

static DWORD algo_of(int m) { return m == HLRPK_LZMS ? COMPRESS_ALGORITHM_LZMS : COMPRESS_ALGORITHM_XPRESS_HUFF; }

/* ------------------------------------------------------------- bin --- */

typedef struct {
    char rel[HLRPK_MAX_PATH + 1];
    wchar_t *src;
    int method;           /* wanted */
    /* results */
    unsigned char *blob;  /* compressed or raw */
    uint64_t csize, usize;
    uint8_t m;
    FILETIME mt;
    uint8_t sha[32];
    int ok;
} job;

static job *g_jobs;
static volatile LONG g_next;
static LONG g_end;

static DWORD WINAPI worker(LPVOID arg)
{
    COMPRESSOR_HANDLE ch[3] = { 0 };
    (void)arg;
    for (;;) {
        LONG i = InterlockedIncrement(&g_next) - 1;
        job *j;
        unsigned char *raw;
        char hex[65];
        if (i >= g_end) break;
        j = &g_jobs[i];
        raw = read_file(j->src, &j->usize, &j->mt);
        if (!raw) { fprintf(stderr, "cannot read %s\n", j->rel); continue; }
        if (!hl_sha256_hex(raw, (size_t)j->usize, hex) || !hex2bin(hex, j->sha)) { free(raw); continue; }
        j->m = HLRPK_STORE;
        if (j->method != HLRPK_STORE && j->usize > 64) {
            SIZE_T need = 0, got = 0;
            unsigned char *c;
            if (!ch[j->method] && !CreateCompressor(algo_of(j->method), NULL, &ch[j->method])) {
                fprintf(stderr, "CreateCompressor failed (%lu)\n", GetLastError());
                free(raw);
                continue;
            }
            Compress(ch[j->method], raw, (SIZE_T)j->usize, NULL, 0, &need);
            if (need && (c = (unsigned char *)malloc(need)) != NULL) {
                if (Compress(ch[j->method], raw, (SIZE_T)j->usize, c, need, &got) && got < j->usize) {
                    free(raw);
                    raw = c;
                    j->csize = got;
                    j->m = (uint8_t)j->method;
                } else {
                    free(c);
                }
            }
        }
        if (j->m == HLRPK_STORE) j->csize = j->usize;
        j->blob = raw;
        j->ok = 1;
    }
    if (ch[1]) CloseCompressor(ch[1]);
    if (ch[2]) CloseCompressor(ch[2]);
    return 0;
}

static int write_all(HANDLE f, const void *p, uint64_t n)
{
    const unsigned char *b = (const unsigned char *)p;
    while (n) {
        DWORD w, c = n > (1u << 30) ? (1u << 30) : (DWORD)n;
        if (!WriteFile(f, b, c, &w, NULL) || w != c) return 0;
        b += c; n -= c;
    }
    return 1;
}

static int cmd_bin(const char *srcdir, const char *list, const char *outp, const char *label, int method)
{
    uint64_t llen, pos = HLRPK_BIN_HDR_SIZE, tot_u = 0, tot_c = 0;
    char *text = (char *)read_file(wide(list), &llen, NULL), *line, *ctx = NULL;
    int n = 0, cap = 8192, i, nthreads;
    HANDLE out, th[16];
    SYSTEM_INFO si;
    uint8_t *idx;
    size_t ilen = 0, icap = 8u << 20;
    hlrpk_bin_header h;
    uint8_t hdr[HLRPK_BIN_HDR_SIZE];
    char id[65];
    DWORD t0 = GetTickCount();

    if (!text) return die("cannot read list file");
    text[llen] = 0;
    if (strlen(label) >= 64) return die("label too long");
    g_jobs = (job *)calloc((size_t)cap, sizeof *g_jobs);
    for (line = strtok_s(text, "\r\n", &ctx); line; line = strtok_s(NULL, "\r\n", &ctx)) {
        char *s = line, full[2048];
        if (!*s || *s == '#') continue;
        for (; *s; s++) if (*s == '/') *s = '\\';
        if (!hlrpk_path_ok(line)) { fprintf(stderr, "unsafe path in list: %s\n", line); return 1; }
        if (n >= cap) return die("too many files");
        strcpy(g_jobs[n].rel, line);
        snprintf(full, sizeof full, "%s\\%s", srcdir, line);
        g_jobs[n].src = wide(full);
        g_jobs[n].method = method;
        n++;
    }
    out = CreateFileW(wide(outp), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) return die("cannot create output");
    memset(hdr, 0, sizeof hdr);
    write_all(out, hdr, sizeof hdr);
    idx = (uint8_t *)malloc(icap);

    GetSystemInfo(&si);
    nthreads = (int)si.dwNumberOfProcessors;
    if (nthreads > 16) nthreads = 16;
    if (nthreads < 1) nthreads = 1;
    /* batches keep memory bounded (32-bit tool) */
    for (i = 0; i < n; i += 128) {
        int e = i + 128 < n ? i + 128 : n, k, t;
        g_next = i;
        g_end = e;
        for (t = 0; t < nthreads; t++) th[t] = CreateThread(NULL, 0, worker, NULL, 0, NULL);
        WaitForMultipleObjects((DWORD)nthreads, th, TRUE, INFINITE);
        for (t = 0; t < nthreads; t++) CloseHandle(th[t]);
        for (k = i; k < e; k++) {
            job *j = &g_jobs[k];
            hlrpk_entry en;
            size_t w;
            if (!j->ok) { fprintf(stderr, "failed: %s\n", j->rel); return 1; }
            memset(&en, 0, sizeof en);
            strcpy(en.path, j->rel);
            en.method = j->m;
            en.offset = pos;
            en.csize = j->csize;
            en.usize = j->usize;
            en.mtime = ((uint64_t)j->mt.dwHighDateTime << 32) | j->mt.dwLowDateTime;
            memcpy(en.sha, j->sha, 32);
            if (!write_all(out, j->blob, j->csize)) return die("write failed");
            pos += j->csize;
            tot_u += j->usize;
            tot_c += j->csize;
            free(j->blob);
            j->blob = NULL;
            w = hlrpk_entry_put(idx + ilen, icap - ilen, &en);
            if (!w) return die("index full or bad entry");
            ilen += w;
        }
        fprintf(stderr, "\r%d/%d files", e, n);
    }
    fprintf(stderr, "\n");
    if (!write_all(out, idx, ilen)) return die("write failed");
    if (!hl_sha256_hex(idx, ilen, id)) return die("sha failed");
    memset(&h, 0, sizeof h);
    h.format = HLRPK_FORMAT;
    h.index_off = pos;
    h.index_size = ilen;
    h.file_size = pos + ilen;
    h.count = (uint32_t)n;
    strcpy(h.content_id, id);
    strcpy(h.label, label);
    hlrpk_bin_header_write(hdr, &h);
    SetFilePointer(out, 0, NULL, FILE_BEGIN);
    write_all(out, hdr, sizeof hdr);
    CloseHandle(out);
    printf("{\"files\": %d, \"bytes\": %llu, \"packed\": %llu, \"bin_size\": %llu, \"content_id\": \"%s\", \"label\": \"%s\", \"ms\": %lu}\n",
           n, (unsigned long long)tot_u, (unsigned long long)tot_c, (unsigned long long)h.file_size, id, label,
           (unsigned long)(GetTickCount() - t0));
    return 0;
}

/* ------------------------------------------------------------- exe --- */

static int read_bin_header(const char *path, hlrpk_bin_header *h, uint64_t *fsize)
{
    HANDLE f = CreateFileW(wide(path), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    uint8_t b[HLRPK_BIN_HDR_SIZE];
    DWORD got = 0;
    LARGE_INTEGER sz;
    int ok;
    if (f == INVALID_HANDLE_VALUE) return 0;
    ok = ReadFile(f, b, sizeof b, &got, NULL) && got == sizeof b && GetFileSizeEx(f, &sz);
    CloseHandle(f);
    if (!ok) return 0;
    *fsize = (uint64_t)sz.QuadPart;
    return hlrpk_bin_header_read(b, h);
}

static int cmd_exe(const char *stub, const char *zip, const char *ver, const char *bin, const char *outp)
{
    uint64_t slen, zlen, bsize;
    unsigned char *s = read_file(wide(stub), &slen, NULL), *z = read_file(wide(zip), &zlen, NULL);
    hlrpk_bin_header h;
    hlrpk_trailer t;
    uint8_t tr[HLRPK_TRAILER_SIZE];
    const char *zn = strrchr(zip, '\\');
    HANDLE out;
    hl_semver sv;
    if (!s || !z) return die("cannot read stub or zip");
    if (!hl_semver_parse(ver, &sv)) return die("mod version is not semver");
    if (!read_bin_header(bin, &h, &bsize)) return die("not a valid .bin");
    memset(&t, 0, sizeof t);
    t.format = HLRPK_FORMAT;
    t.mod_off = slen;
    t.mod_size = zlen;
    if (!hl_sha256_hex(z, (size_t)zlen, t.mod_sha)) return die("sha failed");
    snprintf(t.mod_version, sizeof t.mod_version, "%s", ver[0] == 'v' ? ver + 1 : ver);
    snprintf(t.mod_name, sizeof t.mod_name, "%s", zn ? zn + 1 : zip);
    strcpy(t.bin_id, h.content_id);
    t.bin_size = h.file_size;
    strcpy(t.bin_label, h.label);
    hlrpk_trailer_write(tr, &t);
    out = CreateFileW(wide(outp), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) return die("cannot create output");
    if (!write_all(out, s, slen) || !write_all(out, z, zlen) || !write_all(out, tr, sizeof tr)) return die("write failed");
    CloseHandle(out);
    {
        hlrpk_trailer chk;
        if (!hlrpk_trailer_read(tr, slen + zlen + sizeof tr, &chk)) return die("trailer self-check failed");
    }
    printf("{\"exe_size\": %llu, \"stub\": %llu, \"mod\": %llu, \"mod_sha\": \"%s\", \"mod_version\": \"%s\", \"bin_id\": \"%s\"}\n",
           (unsigned long long)(slen + zlen + sizeof tr), (unsigned long long)slen, (unsigned long long)zlen,
           t.mod_sha, t.mod_version, t.bin_id);
    return 0;
}

/* ------------------------------------------------------ info/verify --- */

static unsigned char *read_index(const char *path, hlrpk_bin_header *h, uint64_t *fsize, HANDLE *fh)
{
    HANDLE f;
    unsigned char *idx;
    LARGE_INTEGER o;
    DWORD got;
    if (!read_bin_header(path, h, fsize)) return NULL;
    f = CreateFileW(wide(path), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    idx = (unsigned char *)malloc((size_t)h->index_size);
    o.QuadPart = (LONGLONG)h->index_off;
    SetFilePointerEx(f, o, NULL, FILE_BEGIN);
    if (!ReadFile(f, idx, (DWORD)h->index_size, &got, NULL) || got != h->index_size) { CloseHandle(f); return NULL; }
    *fh = f;
    return idx;
}

static int cmd_verify(const char *path, int verify)
{
    hlrpk_bin_header h;
    uint64_t fs;
    HANDLE f;
    unsigned char *idx = read_index(path, &h, &fs, &f);
    size_t pos = 0;
    hlrpk_entry e;
    int err = 0, n = 0, bad = 0;
    char id[65];
    DECOMPRESSOR_HANDLE dh[3] = { 0 };
    if (!idx) {
        /* maybe an exe */
        uint64_t len;
        unsigned char *x = read_file(wide(path), &len, NULL);
        hlrpk_trailer t;
        if (x && len >= HLRPK_TRAILER_SIZE && hlrpk_trailer_read(x + len - HLRPK_TRAILER_SIZE, len, &t)) {
            printf("exe: stub %llu bytes, mod %s (%s, %llu bytes, sha %s), bin %s (%s, %llu bytes)\n",
                   (unsigned long long)t.mod_off, t.mod_version, t.mod_name, (unsigned long long)t.mod_size, t.mod_sha,
                   t.bin_id, t.bin_label, (unsigned long long)t.bin_size);
            return 0;
        }
        return die("not a .bin or repack .exe");
    }
    hl_sha256_hex(idx, (size_t)h.index_size, id);
    printf("bin: %u files, %llu bytes, label %s, content id %s (%s)\n", h.count, (unsigned long long)h.file_size,
           h.label, h.content_id, strcmp(id, h.content_id) ? "INDEX HASH MISMATCH" : "index ok");
    if (fs != h.file_size) printf("file size %llu != header %llu\n", (unsigned long long)fs, (unsigned long long)h.file_size);
    while (hlrpk_entry_next(idx, (size_t)h.index_size, &pos, &e, h.index_off, &err)) {
        n++;
        if (verify) {
            unsigned char *c = (unsigned char *)malloc((size_t)e.csize + 1), *u = c;
            LARGE_INTEGER o;
            DWORD got;
            char hex[65];
            uint8_t sha[32];
            o.QuadPart = (LONGLONG)e.offset;
            SetFilePointerEx(f, o, NULL, FILE_BEGIN);
            ReadFile(f, c, (DWORD)e.csize, &got, NULL);
            if (e.method != HLRPK_STORE) {
                SIZE_T out = 0;
                u = (unsigned char *)malloc((size_t)e.usize + 1);
                if (!dh[e.method]) CreateDecompressor(algo_of(e.method), NULL, &dh[e.method]);
                if (!Decompress(dh[e.method], c, (SIZE_T)e.csize, u, (SIZE_T)e.usize, &out) || out != e.usize) out = (SIZE_T)-1;
                free(c);
                if (out == (SIZE_T)-1) { printf("BAD (decompress) %s\n", e.path); bad++; free(u); continue; }
            }
            hl_sha256_hex(u, (size_t)e.usize, hex);
            hex2bin(hex, sha);
            if (memcmp(sha, e.sha, 32)) { printf("BAD (sha) %s\n", e.path); bad++; }
            free(u);
        }
    }
    if (err) { printf("index malformed after %d entries\n", n); bad++; }
    printf("%d entries%s, %d bad\n", n, verify ? " verified" : "", bad);
    CloseHandle(f);
    return bad || n != (int)h.count || strcmp(id, h.content_id) ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc >= 6 && !strcmp(argv[1], "bin")) {
        /* XPRESS_HUFF: measured on the Steam build (580 MB): 325 MB, packs in ~1 s and
         * unpacks + hashes in ~2 s on one core. LZMS gave 280 MB but packed in 40 s and
         * its blobs did not round-trip through Decompress here, so it is not offered. */
        int m = HLRPK_XPRESS_HUFF;
        if (argc >= 7) {
            if (!strcmp(argv[6], "store")) m = HLRPK_STORE;
            else if (strcmp(argv[6], "xpress")) return die("method must be store or xpress");
        }
        return cmd_bin(argv[2], argv[3], argv[4], argv[5], m);
    }
    if (argc == 7 && !strcmp(argv[1], "exe")) return cmd_exe(argv[2], argv[3], argv[4], argv[5], argv[6]);
    if (argc == 3 && !strcmp(argv[1], "info")) return cmd_verify(argv[2], 0);
    if (argc == 3 && !strcmp(argv[1], "verify")) return cmd_verify(argv[2], 1);
    fprintf(stderr, "usage: hlrepack bin <srcdir> <list> <out.bin> <label> [store|xpress]\n"
                    "       hlrepack exe <stub.exe> <mod.zip> <mod-version> <file.bin> <out.exe>\n"
                    "       hlrepack info|verify <file>\n");
    return 64;
}
