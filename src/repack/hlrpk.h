/* hlrpk: file formats of the repack (fase 6). Pure code (no disk, no
 * network), unit-tested in tests/test_repack.c.
 *
 * Half-Life.exe = [stub PE][mod part: the mod zip][exe trailer, 512 bytes]
 * Half-Life.bin = [bin header, 256 bytes][data: one blob per file][index]
 *
 * The stub is our own launcher/updater (src/repack/stub.c). The mod part is
 * the release zip of half-life-online, byte for byte, so an update can swap it
 * in place. The vanilla part (.bin) never changes through an update; the exe
 * trailer names the .bin it belongs to (content id = SHA-256 of the index,
 * which holds the SHA-256 of every file, plus size and label).
 * All integers are little endian. */
#ifndef HLRPK_H
#define HLRPK_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HLRPK_FORMAT        1
#define HLRPK_BIN_HDR_SIZE  256
#define HLRPK_TRAILER_SIZE  512
#define HLRPK_MAX_PATH      240     /* relative path, UTF-8 bytes */

/* compression of one file blob (Windows Compression API, cabinet.dll) */
enum { HLRPK_STORE = 0, HLRPK_XPRESS_HUFF = 1, HLRPK_LZMS = 2 };

typedef struct {
    uint32_t format;
    uint64_t index_off, index_size, file_size;
    uint32_t count;
    char content_id[65]; /* hex SHA-256 of the index bytes */
    char label[64];      /* e.g. "steam-15961492" */
} hlrpk_bin_header;

typedef struct {
    char path[HLRPK_MAX_PATH + 1]; /* relative, '\' separators, UTF-8 */
    uint8_t method;
    uint64_t offset, csize, usize;
    uint64_t mtime;                /* FILETIME */
    uint8_t sha[32];               /* of the uncompressed file */
} hlrpk_entry;

typedef struct {
    uint32_t format;
    uint64_t mod_off, mod_size;   /* mod zip inside the exe */
    char mod_sha[65];             /* hex SHA-256 of the mod zip (= checksums.txt) */
    char mod_version[48];         /* semver of the mod part, e.g. "0.6.0" */
    char mod_name[128];           /* zip name, e.g. half-life-online-0.6.0.zip */
    char bin_id[65];              /* content_id of the .bin this exe belongs to */
    uint64_t bin_size;
    char bin_label[64];
} hlrpk_trailer;

/* 1 if p is a safe relative path: not empty, no drive/UNC/leading slash, no
 * "." or ".." component, no ':' '*' '?' '"' '<' '>' '|' or control chars,
 * no empty component, at most HLRPK_MAX_PATH bytes. '/' counts as '\'. */
int hlrpk_path_ok(const char *p);

/* .bin header: write fills 256 bytes; read returns 1 if magic, format and
 * the numbers are consistent (index inside the file, after the header). */
void hlrpk_bin_header_write(uint8_t out[HLRPK_BIN_HDR_SIZE], const hlrpk_bin_header *h);
int hlrpk_bin_header_read(const uint8_t in[HLRPK_BIN_HDR_SIZE], hlrpk_bin_header *h);

/* Index: entries back to back. put returns the bytes written (0 if cap too
 * small or the entry is invalid). next parses the entry at *pos, advances
 * *pos and returns 1; 0 at the end or on a malformed/unsafe entry (*err set). */
size_t hlrpk_entry_put(uint8_t *out, size_t cap, const hlrpk_entry *e);
int hlrpk_entry_next(const uint8_t *idx, size_t len, size_t *pos, hlrpk_entry *e,
                     uint64_t data_end, int *err);

/* Exe trailer (last 512 bytes of Half-Life.exe). read returns 1 if magic,
 * format and fields are valid and the mod part lies inside exe_size. */
void hlrpk_trailer_write(uint8_t out[HLRPK_TRAILER_SIZE], const hlrpk_trailer *t);
int hlrpk_trailer_read(const uint8_t in[HLRPK_TRAILER_SIZE], uint64_t exe_size, hlrpk_trailer *t);

/* Does the .bin (header) belong to the exe (trailer)? Returns NULL if yes,
 * else a short English reason (for the message / log). */
const char *hlrpk_bin_matches(const hlrpk_trailer *t, const hlrpk_bin_header *h, uint64_t bin_file_size);

/* <id16>: the first 16 hex chars of an id, used as cache dir name. */
void hlrpk_short_id(const char *id, char out[17]);

#ifdef __cplusplus
}
#endif
#endif
