/* hlrepack.exe - build tool for the v3 repack (raw vanilla inside the exe).
 * Our own code; it never contains game files itself, it only packs a folder the
 * user points it at.
 *
 *   hlrepack exe <stub.exe> <mod.zip> <mod-version> <srcdir> <listfile> <label> <out.exe>
 *       packs stub + mod zip + raw vanilla files + index + trailer (classic_format.h)
 *   hlrepack info <file.exe>
 *   hlrepack verify <file.exe>     check index hash and every file's SHA-256
 *
 * Format: src/repack/classic_format.h. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "classic_format.h"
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

static int read_at(HANDLE f, uint64_t off, void *buf, DWORD n)
{
    LARGE_INTEGER li;
    DWORD got = 0;
    li.QuadPart = (LONGLONG)off;
    if (!SetFilePointerEx(f, li, NULL, FILE_BEGIN)) return 0;
    return ReadFile(f, buf, n, &got, NULL) && got == n;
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

static unsigned char *read_file(const wchar_t *p, uint64_t *len, FILETIME *mt)
{
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER sz;
    unsigned char *b = NULL;
    DWORD got;
    if (f == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart >= 0 && sz.QuadPart < (1ll << 31) &&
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

typedef struct {
    unsigned char *buf;
    size_t len, cap;
} membuf;

static int mb_reserve(membuf *m, size_t add)
{
    if (m->len + add <= m->cap) return 1;
    {
        size_t nc = m->cap ? m->cap : (1u << 20);
        unsigned char *nb;
        while (nc < m->len + add) nc *= 2;
        nb = (unsigned char *)realloc(m->buf, nc);
        if (!nb) return 0;
        m->buf = nb;
        m->cap = nc;
    }
    return 1;
}

/* --------------------------------------------------------------- exe --- */

static int cmd_exe(const char *stubp, const char *zipp, const char *ver, const char *srcdir,
                   const char *listp, const char *label, const char *outp)
{
    uint64_t slen, zlen, llen, pos, data_size = 0, tot = 0;
    unsigned char *stub = read_file(wide(stubp), &slen, NULL);
    unsigned char *zip = read_file(wide(zipp), &zlen, NULL);
    unsigned char *text = read_file(wide(listp), &llen, NULL);
    char *line, *ctx = NULL;
    hlcp_trailer t;
    uint8_t tr[HLCP_TRAILER_SIZE];
    uint8_t ih[HLCP_IDX_HDR_SIZE];
    membuf idx = { 0 };
    uint32_t n = 0;
    HANDLE out;
    char sha[65];
    DWORD t0 = GetTickCount();
    hl_semver sv;
    const char *zn = strrchr(zipp, '\\');
    if (!stub || !zip || !text) return die("cannot read stub, zip or list file");
    if (slen < 1024 || stub[0] != 'M' || stub[1] != 'Z') return die("not a PE stub");
    if (zlen == 0) return die("empty mod zip");
    if (!hl_semver_parse(ver, &sv)) return die("mod version is not semver");
    if (strlen(label) >= 64) return die("label too long");
    if (strlen(zipp) > 1000) return die("zip path too long");
    (void)zn;
    text[llen] = 0;
    if (!mb_reserve(&idx, 1u << 20)) return die("out of memory");
    idx.len = HLCP_IDX_HDR_SIZE;

    out = CreateFileW(wide(outp), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) return die("cannot create output");
    if (!write_all(out, stub, slen) || !write_all(out, zip, zlen)) return die("write failed");
    pos = slen + zlen;

    for (line = strtok_s(text, "\r\n", &ctx); line; line = strtok_s(NULL, "\r\n", &ctx)) {
        char rel[HLCP_MAX_PATH + 1], full[2048];
        wchar_t *wsrc;
        unsigned char *raw;
        uint64_t fsz;
        FILETIME mt;
        hlcp_entry e;
        size_t w;
        char *s;
        if (!*line || *line == '#') continue;
        if (strlen(line) > HLCP_MAX_PATH) return die("path too long in list");
        strcpy(rel, line);
        for (s = rel; *s; s++) if (*s == '/') *s = '\\';
        if (!hlcp_path_ok(rel)) { fprintf(stderr, "unsafe path in list: %s\n", rel); return 1; }
        snprintf(full, sizeof full, "%s\\%s", srcdir, rel);
        wsrc = wide(full);
        raw = read_file(wsrc, &fsz, &mt);
        free(wsrc);
        if (!raw) { fprintf(stderr, "cannot read %s\n", full); return 1; }
        if (!hl_sha256_hex(raw, (size_t)fsz, sha)) return die("sha failed");
        memset(&e, 0, sizeof e);
        strcpy(e.path, rel);
        e.off = data_size;
        e.size = fsz;
        e.mtime = ((uint64_t)mt.dwHighDateTime << 32) | mt.dwLowDateTime;
        if (!hex2bin(sha, e.sha)) return die("sha failed");
        if (!mb_reserve(&idx, sizeof e + HLCP_MAX_PATH + 4)) return die("out of memory");
        w = hlcp_entry_put(idx.buf + idx.len, idx.cap - idx.len, &e);
        if (!w) return die("index full or bad entry");
        idx.len += w;
        if (!write_all(out, raw, fsz)) return die("write failed");
        free(raw);
        pos += fsz;
        data_size += fsz;
        tot += fsz;
        n++;
    }
    if (n == 0) return die("empty file list");
    hlcp_idx_header_write(idx.buf, n);
    if (!write_all(out, idx.buf, idx.len)) return die("write failed");
    if (!hl_sha256_hex(idx.buf, idx.len, sha)) return die("sha failed");
    memset(&t, 0, sizeof t);
    t.format = HLCP_FORMAT;
    t.mod_off = slen;
    t.mod_size = zlen;
    t.data_off = slen + zlen;
    t.data_size = data_size;
    t.index_off = pos;
    t.index_size = idx.len;
    snprintf(t.mod_sha, sizeof t.mod_sha, "%s", sha); /* replaced below */
    if (!hl_sha256_hex(zip, (size_t)zlen, sha)) return die("sha failed");
    snprintf(t.mod_sha, sizeof t.mod_sha, "%s", sha);
    snprintf(t.mod_version, sizeof t.mod_version, "%s", ver[0] == 'v' ? ver + 1 : ver);
    {
        const char *b = strrchr(zipp, '\\');
        snprintf(t.mod_name, sizeof t.mod_name, "%s", b ? b + 1 : zipp);
    }
    if (!hl_sha256_hex(idx.buf, idx.len, sha)) return die("sha failed");
    snprintf(t.index_sha, sizeof t.index_sha, "%s", sha);
    snprintf(t.label, sizeof t.label, "%s", label);
    snprintf(t.version, sizeof t.version, "%s", t.mod_version);
    hlcp_trailer_write(tr, &t);
    if (!write_all(out, tr, sizeof tr)) return die("write failed");
    {
        LARGE_INTEGER sz;
        if (!GetFileSizeEx(out, &sz)) return die("cannot get output size");
        CloseHandle(out);
        if (sz.QuadPart != (LONGLONG)(t.mod_off + t.mod_size + t.data_size + t.index_size + HLCP_TRAILER_SIZE))
            return die("size mismatch");
    }
    {
        hlcp_trailer chk;
        if (!hlcp_trailer_read(tr, t.mod_off + t.mod_size + t.data_size + t.index_size + HLCP_TRAILER_SIZE, &chk))
            return die("trailer self-check failed");
    }
    printf("{\"files\": %u, \"bytes\": %llu, \"stub\": %llu, \"mod\": %llu, \"data_off\": %llu, \"index\": %llu, "
           "\"exe_size\": %llu, \"mod_sha\": \"%s\", \"index_sha\": \"%s\", \"mod_version\": \"%s\", \"label\": \"%s\", \"ms\": %lu}\n",
           n, (unsigned long long)tot, (unsigned long long)slen, (unsigned long long)zlen,
           (unsigned long long)t.data_off, (unsigned long long)t.index_size,
           (unsigned long long)(t.mod_off + t.mod_size + t.data_size + t.index_size + HLCP_TRAILER_SIZE),
           t.mod_sha, t.index_sha, t.mod_version, t.label, (unsigned long)(GetTickCount() - t0));
    free(idx.buf);
    free(stub);
    free(zip);
    free(text);
    return 0;
}

/* ------------------------------------------------------ info/verify --- */

static int cmd_verify(const char *exep, int verify)
{
    HANDLE f = CreateFileW(wide(exep), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER sz;
    uint64_t exe_size, dsize = 0;
    uint8_t tb[HLCP_TRAILER_SIZE];
    hlcp_trailer t;
    unsigned char *idx = NULL;
    char sh[65], want[65];
    uint32_t count = 0, n = 0;
    size_t pos = HLCP_IDX_HDR_SIZE, i;
    hlcp_entry e;
    int err = 0, bad = 0;
    if (f == INVALID_HANDLE_VALUE) return die("cannot open file");
    if (!GetFileSizeEx(f, &sz)) return die("cannot get size");
    exe_size = (uint64_t)sz.QuadPart;
    if (exe_size < HLCP_TRAILER_SIZE || !read_at(f, exe_size - HLCP_TRAILER_SIZE, tb, sizeof tb) ||
        !hlcp_trailer_read(tb, exe_size, &t)) {
        CloseHandle(f);
        return die("not a v3 repack exe");
    }
    if (!verify) {
        printf("exe: mod %s (%s, %llu bytes, sha %s), stub %llu, data %llu bytes, index %llu bytes, label %s\n",
               t.mod_version, t.mod_name, (unsigned long long)t.mod_size, t.mod_sha,
               (unsigned long long)t.mod_off, (unsigned long long)t.data_size,
               (unsigned long long)t.index_size, t.label);
        CloseHandle(f);
        return 0;
    }
    idx = (unsigned char *)malloc((size_t)t.index_size);
    if (!idx || !read_at(f, t.index_off, idx, (DWORD)t.index_size)) { free(idx); CloseHandle(f); return die("cannot read index"); }
    if (!hl_sha256_hex(idx, (size_t)t.index_size, sh) || strcmp(sh, t.index_sha) != 0) {
        printf("index hash MISMATCH: %s != %s\n", sh, t.index_sha);
        bad++;
    }
    if (!hlcp_idx_header_read(idx, &count)) { free(idx); CloseHandle(f); return die("bad index header"); }
    snprintf(want, sizeof want, "%s", t.index_sha);
    printf("exe: %u files in index, data %llu bytes, label %s, index %s (%s)\n", count,
           (unsigned long long)t.data_size, t.label, t.index_sha, bad ? "INDEX HASH MISMATCH" : "index ok");
    while (hlcp_entry_next(idx, (size_t)t.index_size, &pos, &e, t.data_size, &err)) {
        unsigned char *raw;
        char hex[65];
        uint8_t sha[32];
        n++;
        raw = (unsigned char *)malloc((size_t)e.size + 1);
        if (!raw || !read_at(f, t.data_off + e.off, raw, (DWORD)e.size)) {
            printf("BAD (read) %s\n", e.path);
            bad++;
            free(raw);
            continue;
        }
        hl_sha256_hex(raw, (size_t)e.size, hex);
        hex2bin(hex, sha);
        if (memcmp(sha, e.sha, 32) != 0) {
            printf("BAD (sha) %s\n", e.path);
            bad++;
        }
        free(raw);
        dsize += e.size;
    }
    if (err) { printf("index malformed after %u entries\n", n); bad++; }
    if (n != count) { printf("entry count %u != header %u\n", n, count); bad++; }
    if (pos != t.index_size) { printf("index size mismatch (%zu != %llu)\n", pos, (unsigned long long)t.index_size); bad++; }
    printf("%u entries verified (%llu bytes), %d bad\n", n, (unsigned long long)dsize, bad);
    (void)i; (void)e;
    free(idx);
    CloseHandle(f);
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc == 9 && !strcmp(argv[1], "exe"))
        return cmd_exe(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7], argv[8]);
    if (argc == 3 && !strcmp(argv[1], "info")) return cmd_verify(argv[2], 0);
    if (argc == 3 && !strcmp(argv[1], "verify")) return cmd_verify(argv[2], 1);
    fprintf(stderr, "usage: hlrepack exe <stub.exe> <mod.zip> <mod-version> <srcdir> <list> <label> <out.exe>\n"
                    "       hlrepack info|verify <file.exe>\n");
    return 64;
}
