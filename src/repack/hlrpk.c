/* hlrpk: repack file formats, see hlrpk.h. */
#include <string.h>
#include <stdio.h>
#include "hlrpk.h"

static const char BIN_MAGIC[8] = { 'H', 'L', 'R', 'P', 'K', 'B', 'I', 'N' };
static const char EXE_MAGIC[8] = { 'H', 'L', 'R', 'P', 'K', 'E', 'X', 'E' };
static const char END_MAGIC[8] = { 'H', 'L', 'R', 'P', 'K', 'E', 'N', 'D' };

static void put32(uint8_t *p, uint32_t v) { int i; for (i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { int i; for (i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t *p) { uint32_t v = 0; int i; for (i = 3; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static uint64_t get64(const uint8_t *p) { uint64_t v = 0; int i; for (i = 7; i >= 0; i--) v = (v << 8) | p[i]; return v; }

/* fixed-size string field: copy, always NUL-terminated on read */
static void put_str(uint8_t *p, size_t n, const char *s)
{
    size_t l = strlen(s);
    memset(p, 0, n);
    memcpy(p, s, l < n - 1 ? l : n - 1);
}
static int get_str(const uint8_t *p, size_t n, char *out, size_t cap)
{
    size_t l = 0;
    while (l < n && p[l]) l++;
    if (l == n || l >= cap) return 0; /* not terminated / too long */
    memcpy(out, p, l);
    out[l] = 0;
    return 1;
}

static int is_hex64(const char *s)
{
    int i;
    for (i = 0; i < 64; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
    return s[64] == 0;
}

static int printable(const char *s)
{
    for (; *s; s++) if ((unsigned char)*s < 0x20 || *s == 0x7f) return 0;
    return 1;
}

int hlrpk_path_ok(const char *p)
{
    size_t n, comp = 0;
    const char *c;
    if (!p || !*p) return 0;
    n = strlen(p);
    if (n > HLRPK_MAX_PATH) return 0;
    if (p[0] == '\\' || p[0] == '/') return 0;
    for (c = p; *c; c++) {
        unsigned char u = (unsigned char)*c;
        if (u < 0x20 || u == 0x7f) return 0;
        if (strchr(":*?\"<>|", *c)) return 0;
        if (*c == '\\' || *c == '/') {
            if (comp == 0) return 0;                     /* empty component */
            if (comp == 1 && c[-1] == '.') return 0;     /* "." */
            if (comp == 2 && c[-1] == '.' && c[-2] == '.') return 0; /* ".." */
            comp = 0;
        } else {
            comp++;
        }
    }
    if (comp == 0) return 0;                             /* trailing slash */
    if (comp == 1 && c[-1] == '.') return 0;
    if (comp == 2 && c[-1] == '.' && c[-2] == '.') return 0;
    return 1;
}

/* ------------------------------------------------------------- .bin -- */
/* layout: 0 magic[8] | 8 format u32 | 12 header size u32 | 16 index_off u64 |
 * 24 index_size u64 | 32 file_size u64 | 40 count u32 | 44 reserved u32 |
 * 48 content_id[65] | 113 label[64] | 177..255 zero */

void hlrpk_bin_header_write(uint8_t out[HLRPK_BIN_HDR_SIZE], const hlrpk_bin_header *h)
{
    memset(out, 0, HLRPK_BIN_HDR_SIZE);
    memcpy(out, BIN_MAGIC, 8);
    put32(out + 8, h->format);
    put32(out + 12, HLRPK_BIN_HDR_SIZE);
    put64(out + 16, h->index_off);
    put64(out + 24, h->index_size);
    put64(out + 32, h->file_size);
    put32(out + 40, h->count);
    put_str(out + 48, 65, h->content_id);
    put_str(out + 113, 64, h->label);
}

int hlrpk_bin_header_read(const uint8_t in[HLRPK_BIN_HDR_SIZE], hlrpk_bin_header *h)
{
    memset(h, 0, sizeof *h);
    if (memcmp(in, BIN_MAGIC, 8) != 0) return 0;
    h->format = get32(in + 8);
    if (h->format != HLRPK_FORMAT || get32(in + 12) != HLRPK_BIN_HDR_SIZE) return 0;
    h->index_off = get64(in + 16);
    h->index_size = get64(in + 24);
    h->file_size = get64(in + 32);
    h->count = get32(in + 40);
    if (!get_str(in + 48, 65, h->content_id, sizeof h->content_id) || !is_hex64(h->content_id)) return 0;
    if (!get_str(in + 113, 64, h->label, sizeof h->label) || !printable(h->label)) return 0;
    if (h->index_off < HLRPK_BIN_HDR_SIZE || h->index_size > h->file_size ||
        h->index_off > h->file_size - h->index_size || h->index_size > (64u << 20))
        return 0;
    return 1;
}

/* ------------------------------------------------------------ index -- */
/* entry: u16 pathlen | path | u8 method | u8 pad[3] | u64 offset | u64 csize |
 * u64 usize | u64 mtime | sha[32] */
#define ENTRY_FIXED (2 + 4 + 8 * 4 + 32)

size_t hlrpk_entry_put(uint8_t *out, size_t cap, const hlrpk_entry *e)
{
    size_t pl = strlen(e->path), n = ENTRY_FIXED + pl;
    uint8_t *p = out;
    if (!hlrpk_path_ok(e->path) || e->method > HLRPK_LZMS || n > cap) return 0;
    p[0] = (uint8_t)pl; p[1] = (uint8_t)(pl >> 8); p += 2;
    memcpy(p, e->path, pl); p += pl;
    p[0] = e->method; p[1] = p[2] = p[3] = 0; p += 4;
    put64(p, e->offset); p += 8;
    put64(p, e->csize); p += 8;
    put64(p, e->usize); p += 8;
    put64(p, e->mtime); p += 8;
    memcpy(p, e->sha, 32);
    return n;
}

int hlrpk_entry_next(const uint8_t *idx, size_t len, size_t *pos, hlrpk_entry *e,
                     uint64_t data_end, int *err)
{
    const uint8_t *p;
    size_t pl;
    *err = 0;
    if (*pos == len) return 0;
    if (*pos > len || len - *pos < ENTRY_FIXED) { *err = 1; return 0; }
    p = idx + *pos;
    pl = (size_t)p[0] | ((size_t)p[1] << 8);
    if (pl == 0 || pl > HLRPK_MAX_PATH || len - *pos < ENTRY_FIXED + pl) { *err = 1; return 0; }
    memset(e, 0, sizeof *e);
    memcpy(e->path, p + 2, pl);
    e->path[pl] = 0;
    if (strlen(e->path) != pl || !hlrpk_path_ok(e->path)) { *err = 1; return 0; }
    p += 2 + pl;
    e->method = p[0];
    p += 4;
    e->offset = get64(p); p += 8;
    e->csize = get64(p); p += 8;
    e->usize = get64(p); p += 8;
    e->mtime = get64(p); p += 8;
    memcpy(e->sha, p, 32);
    if (e->method > HLRPK_LZMS) { *err = 1; return 0; }
    if (e->offset < HLRPK_BIN_HDR_SIZE || e->csize > data_end || e->offset > data_end - e->csize) { *err = 1; return 0; }
    if (e->usize > (1ull << 31)) { *err = 1; return 0; }          /* < 2 GiB per file */
    if (e->method == HLRPK_STORE && e->csize != e->usize) { *err = 1; return 0; }
    *pos += ENTRY_FIXED + pl;
    return 1;
}

/* ---------------------------------------------------------- trailer -- */
/* layout: 0 magic[8] | 8 format u32 | 12 size u32 | 16 mod_off u64 |
 * 24 mod_size u64 | 32 bin_size u64 | 40 mod_sha[65] | 105 mod_version[48] |
 * 153 mod_name[128] | 281 bin_id[65] | 346 bin_label[64] | 410..503 zero |
 * 504 end magic[8] */

void hlrpk_trailer_write(uint8_t out[HLRPK_TRAILER_SIZE], const hlrpk_trailer *t)
{
    memset(out, 0, HLRPK_TRAILER_SIZE);
    memcpy(out, EXE_MAGIC, 8);
    put32(out + 8, t->format);
    put32(out + 12, HLRPK_TRAILER_SIZE);
    put64(out + 16, t->mod_off);
    put64(out + 24, t->mod_size);
    put64(out + 32, t->bin_size);
    put_str(out + 40, 65, t->mod_sha);
    put_str(out + 105, 48, t->mod_version);
    put_str(out + 153, 128, t->mod_name);
    put_str(out + 281, 65, t->bin_id);
    put_str(out + 346, 64, t->bin_label);
    memcpy(out + HLRPK_TRAILER_SIZE - 8, END_MAGIC, 8);
}

int hlrpk_trailer_read(const uint8_t in[HLRPK_TRAILER_SIZE], uint64_t exe_size, hlrpk_trailer *t)
{
    memset(t, 0, sizeof *t);
    if (memcmp(in, EXE_MAGIC, 8) != 0 || memcmp(in + HLRPK_TRAILER_SIZE - 8, END_MAGIC, 8) != 0) return 0;
    t->format = get32(in + 8);
    if (t->format != HLRPK_FORMAT || get32(in + 12) != HLRPK_TRAILER_SIZE) return 0;
    t->mod_off = get64(in + 16);
    t->mod_size = get64(in + 24);
    t->bin_size = get64(in + 32);
    if (!get_str(in + 40, 65, t->mod_sha, sizeof t->mod_sha) || !is_hex64(t->mod_sha)) return 0;
    if (!get_str(in + 105, 48, t->mod_version, sizeof t->mod_version) || !t->mod_version[0] || !printable(t->mod_version)) return 0;
    if (!get_str(in + 153, 128, t->mod_name, sizeof t->mod_name) || !t->mod_name[0] || !printable(t->mod_name) ||
        strpbrk(t->mod_name, "\\/:")) return 0;
    if (!get_str(in + 281, 65, t->bin_id, sizeof t->bin_id) || !is_hex64(t->bin_id)) return 0;
    if (!get_str(in + 346, 64, t->bin_label, sizeof t->bin_label) || !printable(t->bin_label)) return 0;
    if (exe_size < HLRPK_TRAILER_SIZE || t->mod_size == 0 || t->mod_off == 0 ||
        t->mod_off + t->mod_size != exe_size - HLRPK_TRAILER_SIZE)
        return 0;
    return 1;
}

const char *hlrpk_bin_matches(const hlrpk_trailer *t, const hlrpk_bin_header *h, uint64_t bin_file_size)
{
    if (strcmp(t->bin_id, h->content_id) != 0) return "content id differs (other vanilla build or other repack)";
    if (strcmp(t->bin_label, h->label) != 0) return "version label differs";
    if (t->bin_size != h->file_size || bin_file_size != h->file_size) return "size differs (incomplete or damaged file)";
    return NULL;
}

void hlrpk_short_id(const char *id, char out[17])
{
    size_t i;
    for (i = 0; i < 16 && id[i]; i++) out[i] = id[i];
    out[i] = 0;
}
