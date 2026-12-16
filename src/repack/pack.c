/* hlcppack: builds / inspects a single-file Half-Life.exe (classic_format.h).
 *
 *   hlcppack pack <stub.exe> <vanilla.bin> <version> <out.exe>
 *   hlcppack info <exe>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlrpk.h"
#include "classic_format.h"

static unsigned char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    unsigned char *b;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return NULL; }
    b = (unsigned char *)malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    *len = (size_t)n;
    return b;
}

static int cmd_pack(const char *stub_path, const char *bin_path, const char *version, const char *out_path)
{
    size_t slen, blen;
    unsigned char *stub = slurp(stub_path, &slen), *bin = slurp(bin_path, &blen);
    hlrpk_bin_header h;
    hlcp_trailer t;
    uint8_t tr[HLCP_TRAILER_SIZE];
    FILE *o;
    int ok = 0;
    if (!stub || !bin) { fprintf(stderr, "cannot read input\n"); goto done; }
    if (blen < HLRPK_BIN_HDR_SIZE || !hlrpk_bin_header_read(bin, &h)) { fprintf(stderr, "not a hlrpk bin: %s\n", bin_path); goto done; }
    if (h.file_size != blen) { fprintf(stderr, "bin size %llu != header file_size %llu\n", (unsigned long long)blen, (unsigned long long)h.file_size); goto done; }
    memset(&t, 0, sizeof t);
    t.format = HLCP_FORMAT;
    t.bin_off = slen;
    t.bin_size = blen;
    snprintf(t.content_id, sizeof t.content_id, "%s", h.content_id);
    snprintf(t.label, sizeof t.label, "%s", h.label);
    snprintf(t.version, sizeof t.version, "%s", version);
    hlcp_trailer_write(tr, &t);
    o = fopen(out_path, "wb");
    if (!o) { fprintf(stderr, "cannot write %s\n", out_path); goto done; }
    ok = fwrite(stub, 1, slen, o) == slen && fwrite(bin, 1, blen, o) == blen && fwrite(tr, 1, sizeof tr, o) == sizeof tr;
    fclose(o);
    if (ok)
        printf("{\"stub\":%llu,\"bin\":%llu,\"bin_off\":%llu,\"version\":\"%s\",\"label\":\"%s\",\"exe_size\":%llu}\n",
               (unsigned long long)slen, (unsigned long long)blen, (unsigned long long)slen,
               t.version, t.label, (unsigned long long)(slen + blen + sizeof tr));
done:
    free(stub);
    free(bin);
    return ok ? 0 : 1;
}

static int cmd_info(const char *exe_path)
{
    size_t len;
    unsigned char *d = slurp(exe_path, &len);
    hlcp_trailer t;
    if (!d) { fprintf(stderr, "cannot read %s\n", exe_path); return 1; }
    if (len < HLCP_TRAILER_SIZE || !hlcp_trailer_read(d + len - HLCP_TRAILER_SIZE, len, &t)) {
        fprintf(stderr, "no classic trailer\n");
        free(d);
        return 1;
    }
    printf("content id %s\nlabel %s\nversion %s\nbin at %llu, %llu bytes (exe %llu)\n",
           t.content_id, t.label, t.version, (unsigned long long)t.bin_off,
           (unsigned long long)t.bin_size, (unsigned long long)len);
    free(d);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 6 && !strcmp(argv[1], "pack")) return cmd_pack(argv[2], argv[3], argv[4], argv[5]);
    if (argc == 3 && !strcmp(argv[1], "info")) return cmd_info(argv[2]);
    fprintf(stderr, "usage: hlcppack pack <stub.exe> <vanilla.bin> <version> <out.exe>\n"
                    "       hlcppack info <exe>\n");
    return 2;
}
