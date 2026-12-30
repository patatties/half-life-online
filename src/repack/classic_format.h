/* hlcp v3: single-file repack voor de non-Steam Half-Life (2005, 1.1.2.0 /
 * build 3266 / protocol 47, KingSOFT "Half-Life - Non Steam").
 *
 *   Half-Life.dat = [stub PE][mod zip][vanilla raw data][index][trailer 512]
 *   Half-Life.exe = the stub PE alone, signed (up to 0.7.4: that whole file)
 *
 * De vanilla staat RUW (ongcomprimeerd, geen chunks) in de exe; elk bestand
 * ligt volledig in de data-sectie (offset t.o.v. data_off). De VFS in
 * hlmod_hook.dll leest en mapt de bestanden rechtstreeks uit de exe. De stub
 * pakt alleen de loader-subset uit (root-bestanden, gldrv en alle *.dll) naar
 * %TEMP%\Half-Life-online, dat na afloop weer weg is.
 *
 * Trailer (little endian, 512 bytes):
 *   0   magic "HLCPEXE\0" (8)
 *   8   format u32 (3)
 *   12  size u32 (512)
 *   16  mod_off u64        (na de stub)
 *   24  mod_size u64
 *   32  data_off u64       (= mod_off + mod_size)
 *   40  data_size u64      (som van alle vanilla-bestanden)
 *   48  mod_sha[65]        sha256 van de mod-zip
 *   113 mod_version[48]    semver van de mod, bv. "0.7.0"
 *   161 mod_name[128]      zip-bestandsnaam
 *   289 index_off u64      (absolute offset in de exe)
 *   297 index_size u64
 *   305 index_sha[65]      sha256 van de index-bytes
 *   370 label[64]          label van de vanilla (bv. nonsteam-3266)
 *   434 version[48]        versielabel van de exe
 *   482..503 zero
 *   504 end magic "HLCPEND\0" (8)
 *
 * Index (begint met 16-byte header):
 *   0   magic "HLCPIDX\0" (8)
 *   8   format u32 (3)
 *   12  count u32
 *   daarna per bestand: u16 pathlen | path (UTF-8, '\\') | u64 offset (t.o.v.
 *   data_off) | u64 size | u64 mtime (FILETIME) | sha256[32].
 */
#ifndef CLASSIC_FORMAT_H
#define CLASSIC_FORMAT_H
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#define HLCP_FORMAT 3
#define HLCP_TRAILER_SIZE 512
#define HLCP_IDX_HDR_SIZE 16
#define HLCP_MAX_PATH 240

static const char HLCP_MAGIC[8] = { 'H', 'L', 'C', 'P', 'E', 'X', 'E', '\0' };
static const char HLCP_END[8] = { 'H', 'L', 'C', 'P', 'E', 'N', 'D', '\0' };
static const char HLCP_IDX_MAGIC[8] = { 'H', 'L', 'C', 'P', 'I', 'D', 'X', '\0' };

typedef struct {
    uint32_t format;
    uint64_t mod_off, mod_size, data_off, data_size;
    char mod_sha[65];
    char mod_version[48];
    char mod_name[128];
    uint64_t index_off, index_size;
    char index_sha[65];
    char label[64];
    char version[48];
} hlcp_trailer;

typedef struct {
    char path[HLCP_MAX_PATH + 1]; /* rel, '\\', UTF-8 */
    uint64_t off, size, mtime;
    uint8_t sha[32];
} hlcp_entry;

static void hlcp_put32(uint8_t *p, uint32_t v) { int i; for (i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void hlcp_put64(uint8_t *p, uint64_t v) { int i; for (i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t hlcp_get32(const uint8_t *p) { uint32_t v = 0; int i; for (i = 3; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static uint64_t hlcp_get64(const uint8_t *p) { uint64_t v = 0; int i; for (i = 7; i >= 0; i--) v = (v << 8) | p[i]; return v; }

static void hlcp_putstr(uint8_t *p, size_t n, const char *s)
{
    size_t l = strlen(s);
    memset(p, 0, n);
    memcpy(p, s, l < n - 1 ? l : n - 1);
}

static int hlcp_getstr(const uint8_t *p, size_t n, char *out, size_t cap)
{
    size_t l = 0;
    while (l < n && p[l]) l++;
    if (l == n || l >= cap) return 0;
    memcpy(out, p, l);
    out[l] = 0;
    return 1;
}

static int hlcp_hex64(const char *s)
{
    int i;
    for (i = 0; i < 64; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
    return s[64] == 0;
}

static int hlcp_printable(const char *s)
{
    for (; *s; s++) if ((unsigned char)*s < 0x20 || *s == 0x7f) return 0;
    return 1;
}

/* Safe relative path: no drive/UNC/leading slash, no "." or ".." component,
 * no ':' '*' '?' '"' '<' '>' '|' or control chars, no empty component. */
static int hlcp_path_ok(const char *p)
{
    size_t n, comp = 0;
    const char *c;
    if (!p || !*p) return 0;
    n = strlen(p);
    if (n > HLCP_MAX_PATH) return 0;
    if (p[0] == '\\' || p[0] == '/') return 0;
    for (c = p; *c; c++) {
        unsigned char u = (unsigned char)*c;
        if (u < 0x20 || u == 0x7f) return 0;
        if (strchr(":*?\"<>|", *c)) return 0;
        if (*c == '\\' || *c == '/') {
            if (comp == 0) return 0;
            if (comp == 1 && c[-1] == '.') return 0;
            if (comp == 2 && c[-1] == '.' && c[-2] == '.') return 0;
            comp = 0;
        } else {
            comp++;
        }
    }
    if (comp == 0) return 0;
    if (comp == 1 && c[-1] == '.') return 0;
    if (comp == 2 && c[-1] == '.' && c[-2] == '.') return 0;
    return 1;
}

/* ---- trailer ---- */

static void hlcp_trailer_write(uint8_t out[HLCP_TRAILER_SIZE], const hlcp_trailer *t)
{
    memset(out, 0, HLCP_TRAILER_SIZE);
    memcpy(out, HLCP_MAGIC, 8);
    hlcp_put32(out + 8, t->format);
    hlcp_put32(out + 12, HLCP_TRAILER_SIZE);
    hlcp_put64(out + 16, t->mod_off);
    hlcp_put64(out + 24, t->mod_size);
    hlcp_put64(out + 32, t->data_off);
    hlcp_put64(out + 40, t->data_size);
    hlcp_putstr(out + 48, 65, t->mod_sha);
    hlcp_putstr(out + 113, 48, t->mod_version);
    hlcp_putstr(out + 161, 128, t->mod_name);
    hlcp_put64(out + 289, t->index_off);
    hlcp_put64(out + 297, t->index_size);
    hlcp_putstr(out + 305, 65, t->index_sha);
    hlcp_putstr(out + 370, 64, t->label);
    hlcp_putstr(out + 434, 48, t->version);
    memcpy(out + HLCP_TRAILER_SIZE - 8, HLCP_END, 8);
}

static int hlcp_trailer_read(const uint8_t in[HLCP_TRAILER_SIZE], uint64_t exe_size, hlcp_trailer *t)
{
    memset(t, 0, sizeof *t);
    if (memcmp(in, HLCP_MAGIC, 8) != 0 || memcmp(in + HLCP_TRAILER_SIZE - 8, HLCP_END, 8) != 0) return 0;
    t->format = hlcp_get32(in + 8);
    if (t->format != HLCP_FORMAT || hlcp_get32(in + 12) != HLCP_TRAILER_SIZE) return 0;
    t->mod_off = hlcp_get64(in + 16);
    t->mod_size = hlcp_get64(in + 24);
    t->data_off = hlcp_get64(in + 32);
    t->data_size = hlcp_get64(in + 40);
    if (!hlcp_getstr(in + 48, 65, t->mod_sha, sizeof t->mod_sha) || !hlcp_hex64(t->mod_sha)) return 0;
    if (!hlcp_getstr(in + 113, 48, t->mod_version, sizeof t->mod_version) || !t->mod_version[0] || !hlcp_printable(t->mod_version)) return 0;
    if (!hlcp_getstr(in + 161, 128, t->mod_name, sizeof t->mod_name) || !t->mod_name[0] || !hlcp_printable(t->mod_name) ||
        strpbrk(t->mod_name, "\\/:") != NULL) return 0;
    t->index_off = hlcp_get64(in + 289);
    t->index_size = hlcp_get64(in + 297);
    if (!hlcp_getstr(in + 305, 65, t->index_sha, sizeof t->index_sha) || !hlcp_hex64(t->index_sha)) return 0;
    if (!hlcp_getstr(in + 370, 64, t->label, sizeof t->label) || !hlcp_printable(t->label)) return 0;
    if (!hlcp_getstr(in + 434, 48, t->version, sizeof t->version) || !t->version[0] || !hlcp_printable(t->version)) return 0;
    if (t->mod_off == 0 || t->mod_size == 0 || t->data_off != t->mod_off + t->mod_size ||
        t->index_off != t->data_off + t->data_size || t->index_size < HLCP_IDX_HDR_SIZE ||
        t->index_off > exe_size || t->index_size > exe_size - t->index_off ||
        t->index_off + t->index_size + HLCP_TRAILER_SIZE != exe_size)
        return 0;
    return 1;
}

/* ---- index ---- */

static void hlcp_idx_header_write(uint8_t out[HLCP_IDX_HDR_SIZE], uint32_t count)
{
    memset(out, 0, HLCP_IDX_HDR_SIZE);
    memcpy(out, HLCP_IDX_MAGIC, 8);
    hlcp_put32(out + 8, HLCP_FORMAT);
    hlcp_put32(out + 12, count);
}

static int hlcp_idx_header_read(const uint8_t in[HLCP_IDX_HDR_SIZE], uint32_t *count)
{
    if (memcmp(in, HLCP_IDX_MAGIC, 8) != 0 || hlcp_get32(in + 8) != HLCP_FORMAT) return 0;
    *count = hlcp_get32(in + 12);
    return 1;
}

#define HLCP_ENTRY_FIXED (2 + 8 * 3 + 32)

static size_t hlcp_entry_put(uint8_t *out, size_t cap, const hlcp_entry *e)
{
    size_t pl = strlen(e->path), n = HLCP_ENTRY_FIXED + pl;
    uint8_t *p = out;
    if (!hlcp_path_ok(e->path) || n > cap) return 0;
    p[0] = (uint8_t)pl; p[1] = (uint8_t)(pl >> 8); p += 2;
    memcpy(p, e->path, pl); p += pl;
    hlcp_put64(p, e->off); p += 8;
    hlcp_put64(p, e->size); p += 8;
    hlcp_put64(p, e->mtime); p += 8;
    memcpy(p, e->sha, 32);
    return n;
}

static int hlcp_entry_next(const uint8_t *idx, size_t len, size_t *pos, hlcp_entry *e, uint64_t data_size, int *err)
{
    const uint8_t *p;
    size_t pl;
    *err = 0;
    if (*pos == len) return 0;
    if (*pos > len || len - *pos < HLCP_ENTRY_FIXED) { *err = 1; return 0; }
    p = idx + *pos;
    pl = (size_t)p[0] | ((size_t)p[1] << 8);
    if (pl == 0 || pl > HLCP_MAX_PATH || len - *pos < HLCP_ENTRY_FIXED + pl) { *err = 1; return 0; }
    memset(e, 0, sizeof *e);
    memcpy(e->path, p + 2, pl);
    e->path[pl] = 0;
    if (strlen(e->path) != pl || !hlcp_path_ok(e->path)) { *err = 1; return 0; }
    p += 2 + pl;
    e->off = hlcp_get64(p); p += 8;
    e->size = hlcp_get64(p); p += 8;
    e->mtime = hlcp_get64(p); p += 8;
    memcpy(e->sha, p, 32);
    if (e->off > data_size || e->size > data_size - e->off) { *err = 1; return 0; }
    *pos += HLCP_ENTRY_FIXED + pl;
    return 1;
}
#endif
