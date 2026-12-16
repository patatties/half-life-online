/* hlpack: builds / inspects a single-file Half-Life.exe v2 (classic_format.h).
 *
 *   hlpack pack <stub.exe> <mod.zip> <mod-version> <vanilla.bin> <out.exe>
 *   hlpack info <exe>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlrpk.h"
#include "hlmod_core.h"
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

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    const char *t = strrchr(p, '\\');
    if (t && (!s || t > s)) s = t;
    return s ? s + 1 : p;
}

static int cmd_pack(const char *stub_path, const char *zip_path, const char *version,
                    const char *bin_path, const char *out_path)
{
    size_t slen, zlen, blen;
    unsigned char *stub = slurp(stub_path, &slen), *zip = slurp(zip_path, &zlen), *bin = slurp(bin_path, &blen);
    hlrpk_bin_header h;
    hlcp_trailer t;
    uint8_t tr[HLCP_TRAILER_SIZE];
    char sha[65];
    FILE *o;
    int ok = 0;
    if (!stub || !zip || !bin) { fprintf(stderr, "cannot read input\n"); goto done; }
    if (slen < 1024 || stub[0] != 'M' || stub[1] != 'Z') { fprintf(stderr, "not a PE stub: %s\n", stub_path); goto done; }
    if (zlen == 0) { fprintf(stderr, "empty mod zip\n"); goto done; }
    if (blen < HLRPK_BIN_HDR_SIZE || !hlrpk_bin_header_read(bin, &h)) { fprintf(stderr, "not a hlrpk bin: %s\n", bin_path); goto done; }
    if (h.file_size != blen) { fprintf(stderr, "bin size %llu != header file_size %llu\n", (unsigned long long)blen, (unsigned long long)h.file_size); goto done; }
    if (!hl_sha256_hex(zip, zlen, sha)) { fprintf(stderr, "sha256 failed\n"); goto done; }
    memset(&t, 0, sizeof t);
    t.format = HLCP_FORMAT;
    t.mod_off = slen;
    t.mod_size = zlen;
    t.bin_off = slen + zlen;
    t.bin_size = blen;
    snprintf(t.mod_sha, sizeof t.mod_sha, "%s", sha);
    snprintf(t.mod_version, sizeof t.mod_version, "%s", version);
    snprintf(t.mod_name, sizeof t.mod_name, "%s", base_name(zip_path));
    snprintf(t.content_id, sizeof t.content_id, "%s", h.content_id);
    snprintf(t.label, sizeof t.label, "%s", h.label);
    snprintf(t.version, sizeof t.version, "%s", version);
    hlcp_trailer_write(tr, &t);
    o = fopen(out_path, "wb");
    if (!o) { fprintf(stderr, "cannot write %s\n", out_path); goto done; }
    ok = fwrite(stub, 1, slen, o) == slen && fwrite(zip, 1, zlen, o) == zlen &&
         fwrite(bin, 1, blen, o) == blen && fwrite(tr, 1, sizeof tr, o) == sizeof tr;
    fclose(o);
    if (!ok) { remove(out_path); goto done; }
    printf("{\"stub\":%llu,\"mod\":%llu,\"bin\":%llu,\"mod_version\":\"%s\",\"mod_sha\":\"%s\","
           "\"exe_size\":%llu}\n",
           (unsigned long long)slen, (unsigned long long)zlen, (unsigned long long)blen,
           t.mod_version, t.mod_sha, (unsigned long long)(slen + zlen + blen + sizeof tr));
done:
    free(stub);
    free(zip);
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
    printf("version %s\nmod %s (%s, sha %s)\nvanilla %s, content id %s\nstub %llu bytes, bin %llu bytes, exe %llu\n",
           t.version, t.mod_version, t.mod_name, t.mod_sha, t.label, t.content_id,
           (unsigned long long)t.mod_off, (unsigned long long)t.bin_size, (unsigned long long)len);
    free(d);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 7 && !strcmp(argv[1], "pack"))
        return cmd_pack(argv[2], argv[3], argv[4], argv[5], argv[6]);
    if (argc == 3 && !strcmp(argv[1], "info")) return cmd_info(argv[2]);
    fprintf(stderr, "usage: hlpack pack <stub.exe> <mod.zip> <mod-version> <vanilla.bin> <out.exe>\n"
                    "       hlpack info <exe>\n");
    return 2;
}
