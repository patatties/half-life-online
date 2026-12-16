/* hlcp: single-file repack format for the non-Steam Half-Life build (2005,
 * engine 1.1.2.0 / build 3266 / protocol 47, KingSOFT "Half-Life - Non Steam").
 *
 *   Half-Life.exe = [stub PE][vanilla bin, hlrpk format (hlrpk.h)][trailer 512]
 *
 * The vanilla bin is the existing hlrpk .bin (header 256, blobs, index with a
 * SHA-256 per file). It sits inside the exe; the trailer says where and which
 * content id / label it is. No mod part yet in this prototype (the stream
 * after the stub is the bin, the trailer is at the very end).
 *
 * Trailer layout (little endian):
 *   0   magic "HLCPEXE\0" (8)
 *   8   format u32 (1)
 *   12  size u32 (512)
 *   16  bin_off u64
 *   24  bin_size u64
 *   32  content_id[65]
 *   97  label[64]
 *   161 version[48]
 *   209 .. 503 zero
 *   504 end magic "HLCPEND\0" (8)
 */
#ifndef CLASSIC_FORMAT_H
#define CLASSIC_FORMAT_H
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#define HLCP_FORMAT 1
#define HLCP_TRAILER_SIZE 512

static const char HLCP_MAGIC[8] = { 'H', 'L', 'C', 'P', 'E', 'X', 'E', '\0' };
static const char HLCP_END[8] = { 'H', 'L', 'C', 'P', 'E', 'N', 'D', '\0' };

typedef struct {
    uint32_t format;
    uint64_t bin_off, bin_size;
    char content_id[65];
    char label[64];
    char version[48];
} hlcp_trailer;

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

static void hlcp_trailer_write(uint8_t out[HLCP_TRAILER_SIZE], const hlcp_trailer *t)
{
    memset(out, 0, HLCP_TRAILER_SIZE);
    memcpy(out, HLCP_MAGIC, 8);
    hlcp_put32(out + 8, t->format);
    hlcp_put32(out + 12, HLCP_TRAILER_SIZE);
    hlcp_put64(out + 16, t->bin_off);
    hlcp_put64(out + 24, t->bin_size);
    hlcp_putstr(out + 32, 65, t->content_id);
    hlcp_putstr(out + 97, 64, t->label);
    hlcp_putstr(out + 161, 48, t->version);
    memcpy(out + HLCP_TRAILER_SIZE - 8, HLCP_END, 8);
}

static int hlcp_trailer_read(const uint8_t in[HLCP_TRAILER_SIZE], uint64_t exe_size, hlcp_trailer *t)
{
    memset(t, 0, sizeof *t);
    if (memcmp(in, HLCP_MAGIC, 8) != 0 || memcmp(in + HLCP_TRAILER_SIZE - 8, HLCP_END, 8) != 0) return 0;
    t->format = hlcp_get32(in + 8);
    if (t->format != HLCP_FORMAT || hlcp_get32(in + 12) != HLCP_TRAILER_SIZE) return 0;
    t->bin_off = hlcp_get64(in + 16);
    t->bin_size = hlcp_get64(in + 24);
    if (!hlcp_getstr(in + 32, 65, t->content_id, sizeof t->content_id)) return 0;
    if (!hlcp_getstr(in + 97, 64, t->label, sizeof t->label)) return 0;
    if (!hlcp_getstr(in + 161, 48, t->version, sizeof t->version) || !t->version[0]) return 0;
    if (t->bin_size == 0 || t->bin_off == 0 ||
        t->bin_off + t->bin_size != exe_size - HLCP_TRAILER_SIZE)
        return 0;
    return 1;
}
#endif
