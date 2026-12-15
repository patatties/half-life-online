/* Unit tests for the repack formats (src/repack/hlrpk.c). No disk, no game. */
#include <stdio.h>
#include <string.h>
#include "hlrpk.h"

static int g_fail, g_run;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static const char *ID_A = "2cda559e4b55652133d25404137ce77bc5af18615aed099e7c4e5c4ea5190757";
static const char *ID_B = "e6dfc9b35b0bf519626677a1cd7942136c250079e7a34cbaf4267ecc82ed7317";

static void test_paths(void)
{
    CHECK(hlrpk_path_ok("hl.exe"));
    CHECK(hlrpk_path_ok("valve\\maps\\c1a0.bsp"));
    CHECK(hlrpk_path_ok("valve/maps/c1a0.bsp"));
    CHECK(hlrpk_path_ok("a\\...\\b"));
    CHECK(hlrpk_path_ok(".hidden"));
    CHECK(!hlrpk_path_ok(""));
    CHECK(!hlrpk_path_ok(NULL));
    CHECK(!hlrpk_path_ok("..\\x"));
    CHECK(!hlrpk_path_ok("a\\..\\..\\x"));
    CHECK(!hlrpk_path_ok("a\\.."));
    CHECK(!hlrpk_path_ok(".."));
    CHECK(!hlrpk_path_ok("."));
    CHECK(!hlrpk_path_ok("a\\.\\b"));
    CHECK(!hlrpk_path_ok("\\abs"));
    CHECK(!hlrpk_path_ok("/abs"));
    CHECK(!hlrpk_path_ok("C:\\x"));
    CHECK(!hlrpk_path_ok("c:x"));
    CHECK(!hlrpk_path_ok("a\\\\b"));
    CHECK(!hlrpk_path_ok("a\\"));
    CHECK(!hlrpk_path_ok("a\\b?"));
    CHECK(!hlrpk_path_ok("a\tb"));
    CHECK(!hlrpk_path_ok("file.txt:stream"));
    {
        char longp[HLRPK_MAX_PATH + 2];
        memset(longp, 'a', sizeof longp);
        longp[HLRPK_MAX_PATH] = 0;
        CHECK(hlrpk_path_ok(longp));
        longp[HLRPK_MAX_PATH] = 'a';
        longp[HLRPK_MAX_PATH + 1] = 0;
        CHECK(!hlrpk_path_ok(longp));
    }
}

static void test_header(void)
{
    hlrpk_bin_header h, r;
    uint8_t b[HLRPK_BIN_HDR_SIZE];
    memset(&h, 0, sizeof h);
    h.format = HLRPK_FORMAT;
    h.index_off = 1000;
    h.index_size = 200;
    h.file_size = 1200;
    h.count = 3;
    strcpy(h.content_id, ID_A);
    strcpy(h.label, "steam-15961492");
    hlrpk_bin_header_write(b, &h);
    CHECK(hlrpk_bin_header_read(b, &r));
    CHECK(r.index_off == 1000 && r.index_size == 200 && r.file_size == 1200 && r.count == 3);
    CHECK(!strcmp(r.content_id, ID_A) && !strcmp(r.label, "steam-15961492"));
    b[0] = 'X';
    CHECK(!hlrpk_bin_header_read(b, &r));                 /* magic */
    h.format = 2; hlrpk_bin_header_write(b, &h);
    CHECK(!hlrpk_bin_header_read(b, &r));                 /* format */
    h.format = HLRPK_FORMAT; h.index_off = 1100; hlrpk_bin_header_write(b, &h);
    CHECK(!hlrpk_bin_header_read(b, &r));                 /* index past the end */
    h.index_off = 100; hlrpk_bin_header_write(b, &h);
    CHECK(!hlrpk_bin_header_read(b, &r));                 /* index inside the header */
    h.index_off = 1000; strcpy(h.content_id, "NOTHEX"); hlrpk_bin_header_write(b, &h);
    CHECK(!hlrpk_bin_header_read(b, &r));                 /* bad id */
}

static void test_index(void)
{
    uint8_t idx[4096];
    size_t n = 0, pos = 0, w;
    hlrpk_entry e, r;
    int err, cnt = 0;
    memset(&e, 0, sizeof e);
    strcpy(e.path, "hl.exe");
    e.method = HLRPK_XPRESS_HUFF;
    e.offset = 256; e.csize = 100; e.usize = 300; e.mtime = 0x01d0000012345678ull;
    memset(e.sha, 0xab, 32);
    n += w = hlrpk_entry_put(idx + n, sizeof idx - n, &e);
    CHECK(w > 0);
    strcpy(e.path, "valve\\liblist.gam");
    e.method = HLRPK_STORE; e.offset = 356; e.csize = e.usize = 50;
    n += w = hlrpk_entry_put(idx + n, sizeof idx - n, &e);
    CHECK(w > 0);
    strcpy(e.path, "..\\evil");
    CHECK(hlrpk_entry_put(idx + n, sizeof idx - n, &e) == 0); /* never written */
    strcpy(e.path, "x");
    CHECK(hlrpk_entry_put(idx + n, 10, &e) == 0);              /* too small */

    while (hlrpk_entry_next(idx, n, &pos, &r, 406, &err)) {
        cnt++;
        if (cnt == 1) CHECK(!strcmp(r.path, "hl.exe") && r.method == HLRPK_XPRESS_HUFF && r.usize == 300 &&
                            r.mtime == 0x01d0000012345678ull && r.sha[31] == 0xab);
        if (cnt == 2) CHECK(!strcmp(r.path, "valve\\liblist.gam") && r.offset == 356);
    }
    CHECK(cnt == 2 && err == 0 && pos == n);

    /* data_end too small: second blob would run past the index */
    pos = 0; cnt = 0;
    while (hlrpk_entry_next(idx, n, &pos, &r, 400, &err)) cnt++;
    CHECK(cnt == 1 && err == 1);
    /* truncated index */
    pos = 0; cnt = 0;
    while (hlrpk_entry_next(idx, n - 5, &pos, &r, 406, &err)) cnt++;
    CHECK(cnt == 1 && err == 1);
    /* a traversal path smuggled into the bytes is refused on read */
    {
        uint8_t bad[256];
        size_t bl;
        strcpy(e.path, "ab\\cd");
        e.offset = 256; e.method = HLRPK_STORE;
        bl = hlrpk_entry_put(bad, sizeof bad, &e);
        memcpy(bad + 2, "..\\cd", 5);
        pos = 0;
        CHECK(!hlrpk_entry_next(bad, bl, &pos, &r, 1000, &err) && err == 1);
        /* store with csize != usize */
        strcpy(e.path, "ok"); e.csize = 10; e.usize = 11;
        bl = hlrpk_entry_put(bad, sizeof bad, &e);
        pos = 0;
        CHECK(!hlrpk_entry_next(bad, bl, &pos, &r, 1000, &err) && err == 1);
        /* unknown method */
        e.csize = e.usize = 10; e.method = HLRPK_STORE;
        bl = hlrpk_entry_put(bad, sizeof bad, &e);
        bad[2 + 2] = 7;
        pos = 0;
        CHECK(!hlrpk_entry_next(bad, bl, &pos, &r, 1000, &err) && err == 1);
    }
}

static void test_trailer(void)
{
    hlrpk_trailer t, r;
    hlrpk_bin_header h;
    uint8_t b[HLRPK_TRAILER_SIZE];
    memset(&t, 0, sizeof t);
    t.format = HLRPK_FORMAT;
    t.mod_off = 300000;
    t.mod_size = 900000;
    strcpy(t.mod_sha, ID_B);
    strcpy(t.mod_version, "0.6.0+abc1234");
    strcpy(t.mod_name, "half-life-online-0.6.0.zip");
    strcpy(t.bin_id, ID_A);
    t.bin_size = 325659714;
    strcpy(t.bin_label, "steam-15961492");
    hlrpk_trailer_write(b, &t);
    CHECK(hlrpk_trailer_read(b, 300000 + 900000 + HLRPK_TRAILER_SIZE, &r));
    CHECK(r.mod_off == 300000 && r.mod_size == 900000 && r.bin_size == 325659714);
    CHECK(!strcmp(r.mod_version, "0.6.0+abc1234") && !strcmp(r.mod_name, "half-life-online-0.6.0.zip"));
    CHECK(!strcmp(r.bin_id, ID_A) && !strcmp(r.mod_sha, ID_B));
    CHECK(!hlrpk_trailer_read(b, 300000 + 900000 + HLRPK_TRAILER_SIZE + 1, &r)); /* something appended */
    CHECK(!hlrpk_trailer_read(b, 100, &r));
    b[HLRPK_TRAILER_SIZE - 1] ^= 1;
    CHECK(!hlrpk_trailer_read(b, 300000 + 900000 + HLRPK_TRAILER_SIZE, &r));     /* end magic */
    strcpy(t.mod_name, "..\\x.zip");
    hlrpk_trailer_write(b, &t);
    CHECK(!hlrpk_trailer_read(b, 300000 + 900000 + HLRPK_TRAILER_SIZE, &r));     /* name with a path */

    /* does the .bin belong to the exe? */
    memset(&h, 0, sizeof h);
    strcpy(h.content_id, ID_A);
    strcpy(h.label, "steam-15961492");
    h.file_size = 325659714;
    CHECK(hlrpk_bin_matches(&t, &h, 325659714) == NULL);
    CHECK(hlrpk_bin_matches(&t, &h, 325659713) != NULL);   /* truncated file */
    strcpy(h.label, "steam-1");
    CHECK(hlrpk_bin_matches(&t, &h, 325659714) != NULL);
    strcpy(h.label, "steam-15961492");
    strcpy(h.content_id, ID_B);
    CHECK(strstr(hlrpk_bin_matches(&t, &h, 325659714), "content id") != NULL);
    {
        char s[17];
        hlrpk_short_id(ID_A, s);
        CHECK(!strcmp(s, "2cda559e4b556521"));
    }
}

int main(void)
{
    test_paths();
    test_header();
    test_index();
    test_trailer();
    printf("repack: %d checks, %d failed\n", g_run, g_fail);
    return g_fail ? 1 : 0;
}
