/* hlcp v2: single-file repack voor de non-Steam Half-Life (2005, 1.1.2.0 /
 * build 3266 / protocol 47, KingSOFT "Half-Life - Non Steam").
 *
 *   Half-Life.exe = [stub PE][mod zip][vanilla bin (hlrpk)][trailer 512]
 *
 * De trailer beschrijft het mod-deel (een release-zip van half-life-online)
 * en het vanilla-deel (hlrpk-bin, formaat in hlrpk.h). Een update vervangt
 * alleen stub en mod-deel; het vanilla-deel blijft.
 *
 * Trailer (little endian):
 *   0   magic "HLCPEXE\0" (8)
 *   8   format u32 (2)
 *   12  size u32 (512)
 *   16  mod_off u64       (na de stub)
 *   24  mod_size u64
 *   32  bin_off u64       (= mod_off + mod_size)
 *   40  bin_size u64
 *   48  mod_sha[65]       sha256 van de mod-zip
 *   113 mod_version[48]   semver van de mod, bv. "0.1.0"
 *   161 mod_name[128]     zip-bestandsnaam
 *   289 content_id[65]    id van de vanilla-bin
 *   354 label[64]         label van de vanilla-bin (bv. nonsteam-3266)
 *   418 version[48]       versielabel van de exe
 *   466..503 zero
 *   504 end magic "HLCPEND\0" (8)
 */
#ifndef CLASSIC_FORMAT_H
#define CLASSIC_FORMAT_H
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#define HLCP_FORMAT 2
#define HLCP_TRAILER_SIZE 512

static const char HLCP_MAGIC[8] = { 'H', 'L', 'C', 'P', 'E', 'X', 'E', '\0' };
static const char HLCP_END[8] = { 'H', 'L', 'C', 'P', 'E', 'N', 'D', '\0' };

typedef struct {
    uint32_t format;
    uint64_t mod_off, mod_size, bin_off, bin_size;
    char mod_sha[65];
    char mod_version[48];
    char mod_name[128];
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

static int hlcp_hex64(const char *s)
{
    int i;
    for (i = 0; i < 64; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
    return s[64] == 0;
}

static void hlcp_trailer_write(uint8_t out[HLCP_TRAILER_SIZE], const hlcp_trailer *t)
{
    memset(out, 0, HLCP_TRAILER_SIZE);
    memcpy(out, HLCP_MAGIC, 8);
    hlcp_put32(out + 8, t->format);
    hlcp_put32(out + 12, HLCP_TRAILER_SIZE);
    hlcp_put64(out + 16, t->mod_off);
    hlcp_put64(out + 24, t->mod_size);
    hlcp_put64(out + 32, t->bin_off);
    hlcp_put64(out + 40, t->bin_size);
    hlcp_putstr(out + 48, 65, t->mod_sha);
    hlcp_putstr(out + 113, 48, t->mod_version);
    hlcp_putstr(out + 161, 128, t->mod_name);
    hlcp_putstr(out + 289, 65, t->content_id);
    hlcp_putstr(out + 354, 64, t->label);
    hlcp_putstr(out + 418, 48, t->version);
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
    t->bin_off = hlcp_get64(in + 32);
    t->bin_size = hlcp_get64(in + 40);
    if (!hlcp_getstr(in + 48, 65, t->mod_sha, sizeof t->mod_sha) || !hlcp_hex64(t->mod_sha)) return 0;
    if (!hlcp_getstr(in + 113, 48, t->mod_version, sizeof t->mod_version) || !t->mod_version[0]) return 0;
    if (!hlcp_getstr(in + 161, 128, t->mod_name, sizeof t->mod_name) ||
        !t->mod_name[0] || strpbrk(t->mod_name, "\\/:") != NULL) return 0;
    if (!hlcp_getstr(in + 289, 65, t->content_id, sizeof t->content_id) || !hlcp_hex64(t->content_id)) return 0;
    if (!hlcp_getstr(in + 354, 64, t->label, sizeof t->label) || !t->label[0]) return 0;
    if (!hlcp_getstr(in + 418, 48, t->version, sizeof t->version) || !t->version[0]) return 0;
    if (t->mod_size == 0 || t->mod_off == 0 || t->bin_size == 0 ||
        t->bin_off != t->mod_off + t->mod_size ||
        t->bin_off + t->bin_size != exe_size - HLCP_TRAILER_SIZE)
        return 0;
    return 1;
}
#endif
