#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
#include "hlmod_core.h"

/* ------------------------------------------------------------ semver -- */

static int parse_num(const char **p, int *out)
{
    const char *s = *p;
    long v = 0;
    if (*s < '0' || *s > '9') return 0;
    if (*s == '0' && s[1] >= '0' && s[1] <= '9') return 0; /* no leading zeros */
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        if (v > 1000000000L) return 0;
        s++;
    }
    *out = (int)v;
    *p = s;
    return 1;
}

int hl_semver_parse(const char *s, hl_semver *out)
{
    hl_semver v;
    memset(&v, 0, sizeof v);
    if (!s) return 0;
    if (*s == 'v' || *s == 'V') s++;
    if (!parse_num(&s, &v.major) || *s++ != '.') return 0;
    if (!parse_num(&s, &v.minor) || *s++ != '.') return 0;
    if (!parse_num(&s, &v.patch)) return 0;
    if (*s == '-') {
        size_t n = 0;
        s++;
        while (*s && *s != '+') {
            if (n + 1 >= sizeof v.pre) return 0;
            v.pre[n++] = *s++;
        }
        if (n == 0) return 0;
    }
    if (*s == '+') {
        s++;
        if (!*s) return 0;
    } else if (*s) {
        return 0;
    }
    *out = v;
    return 1;
}

static int all_digits(const char *s, size_t n)
{
    size_t i;
    if (n == 0) return 0;
    for (i = 0; i < n; i++)
        if (s[i] < '0' || s[i] > '9') return 0;
    return 1;
}

static int cmp_pre(const char *a, const char *b)
{
    if (!*a && !*b) return 0;
    if (!*a) return 1;  /* release > pre-release */
    if (!*b) return -1;
    for (;;) {
        const char *ea = strchr(a, '.'), *eb = strchr(b, '.');
        size_t la = ea ? (size_t)(ea - a) : strlen(a);
        size_t lb = eb ? (size_t)(eb - b) : strlen(b);
        int na = all_digits(a, la), nb = all_digits(b, lb), c;
        if (na && nb) {
            /* compare numerically without overflow: by length, then text */
            c = (la > lb) - (la < lb);
            if (!c) c = strncmp(a, b, la);
        } else if (na != nb) {
            c = na ? -1 : 1; /* numeric < alphanumeric */
        } else {
            size_t m = la < lb ? la : lb;
            c = strncmp(a, b, m);
            if (!c) c = (la > lb) - (la < lb);
        }
        if (c) return c < 0 ? -1 : 1;
        if (!ea && !eb) return 0;
        if (!ea) return -1;
        if (!eb) return 1;
        a = ea + 1;
        b = eb + 1;
    }
}

int hl_semver_compare(const hl_semver *a, const hl_semver *b)
{
    if (a->major != b->major) return a->major < b->major ? -1 : 1;
    if (a->minor != b->minor) return a->minor < b->minor ? -1 : 1;
    if (a->patch != b->patch) return a->patch < b->patch ? -1 : 1;
    return cmp_pre(a->pre, b->pre);
}

/* --------------------------------------------------------- checksums -- */

static int is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int hl_checksums_find(const char *text, const char *name, char hex[65])
{
    size_t nlen = strlen(name);
    const char *p = text;
    while (*p) {
        const char *eol = p;
        const char *q;
        int i, ok = 1;
        while (*eol && *eol != '\n') eol++;
        for (i = 0; i < 64; i++)
            if (!is_hex(p[i]) || p + i >= eol) { ok = 0; break; }
        if (ok) {
            q = p + 64;
            if (*q == ' ' || *q == '\t') {
                while (*q == ' ' || *q == '\t') q++;
                if (*q == '*') q++;
                {
                    const char *e = eol;
                    while (e > q && (e[-1] == '\r' || e[-1] == ' ')) e--;
                    if ((size_t)(e - q) == nlen && memcmp(q, name, nlen) == 0) {
                        for (i = 0; i < 64; i++)
                            hex[i] = (char)((p[i] >= 'A' && p[i] <= 'F') ? p[i] + 32 : p[i]);
                        hex[64] = 0;
                        return 1;
                    }
                }
            }
        }
        p = *eol ? eol + 1 : eol;
    }
    return 0;
}

/* ------------------------------------------------------------ sha256 -- */

static void to_hex(const unsigned char *d, char hex[65])
{
    static const char t[] = "0123456789abcdef";
    int i;
    for (i = 0; i < 32; i++) {
        hex[i * 2] = t[d[i] >> 4];
        hex[i * 2 + 1] = t[d[i] & 15];
    }
    hex[64] = 0;
}

typedef struct { BCRYPT_ALG_HANDLE alg; BCRYPT_HASH_HANDLE h; } sha_ctx;

static int sha_begin(sha_ctx *c)
{
    memset(c, 0, sizeof *c);
    if (BCryptOpenAlgorithmProvider(&c->alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) return 0;
    if (BCryptCreateHash(c->alg, &c->h, NULL, 0, NULL, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(c->alg, 0);
        return 0;
    }
    return 1;
}

static int sha_end(sha_ctx *c, char hex[65], int ok)
{
    unsigned char d[32];
    if (ok && BCryptFinishHash(c->h, d, sizeof d, 0) >= 0) to_hex(d, hex); else ok = 0;
    BCryptDestroyHash(c->h);
    BCryptCloseAlgorithmProvider(c->alg, 0);
    return ok;
}

int hl_sha256_hex(const void *data, size_t len, char hex[65])
{
    sha_ctx c;
    int ok;
    if (!sha_begin(&c)) return 0;
    ok = len == 0 || BCryptHashData(c.h, (PUCHAR)data, (ULONG)len, 0) >= 0;
    return sha_end(&c, hex, ok);
}

int hl_sha256_file_hex(const wchar_t *path, char hex[65])
{
    sha_ctx c;
    static unsigned char buf[1 << 16];
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    int ok = 1;
    DWORD got;
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (!sha_begin(&c)) { CloseHandle(f); return 0; }
    while (ok) {
        if (!ReadFile(f, buf, sizeof buf, &got, NULL)) { ok = 0; break; }
        if (got == 0) break;
        if (BCryptHashData(c.h, buf, got, 0) < 0) ok = 0;
    }
    CloseHandle(f);
    return sha_end(&c, hex, ok);
}

/* ------------------------------------------------------ release JSON -- */

/* Copies the JSON string starting at the opening quote p[0]=='"'. */
static const char *copy_json_string(const char *p, char *out, size_t cap)
{
    size_t n = 0;
    if (*p != '"') return NULL;
    p++;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\') {
            c = *p++;
            if (!c) return NULL;
            if (c == 'u') return NULL; /* not expected in tags/urls */
            if (c == 'n' || c == 't' || c == 'r') return NULL;
        }
        if (n + 1 >= cap) return NULL;
        out[n++] = c;
    }
    if (*p != '"') return NULL;
    out[n] = 0;
    return p + 1;
}

static const char *string_after_key(const char *from, const char *key, char *out, size_t cap)
{
    const char *p = strstr(from, key);
    if (!p) return NULL;
    p += strlen(key);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return NULL;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return copy_json_string(p, out, cap);
}

int hl_release_parse(const char *json, hl_release *out)
{
    const char *p;
    char url[512];
    memset(out, 0, sizeof *out);
    if (!json || !string_after_key(json, "\"tag_name\"", out->tag, sizeof out->tag)) return 0;
    p = strstr(json, "\"assets\"");
    if (!p) return 0;
    /* The asset name is the last URL path segment; this avoids having to
     * track JSON nesting (the uploader object has no "name" key anyway). */
    while ((p = string_after_key(p, "\"browser_download_url\"", url, sizeof url)) != NULL) {
        const char *name = strrchr(url, '/');
        name = name ? name + 1 : url;
        if (strcmp(name, "checksums.txt") == 0) {
            strcpy(out->sums_url, url);
        } else if (strncmp(name, "half-life-online-", 17) == 0) {
            size_t l = strlen(name);
            if (l > 4 && strcmp(name + l - 4, ".zip") == 0 && !out->zip_url[0] &&
                l < sizeof out->zip_name) {
                strcpy(out->zip_name, name);
                strcpy(out->zip_url, url);
            }
        } else if (strncmp(name, "half-life-repack-stub-", 22) == 0) {
            size_t l = strlen(name);
            if (l > 4 && _stricmp(name + l - 4, ".exe") == 0 && !out->stub_url[0] && l < sizeof out->stub_name) {
                strcpy(out->stub_name, name);
                strcpy(out->stub_url, url);
            }
        }
    }
    return out->zip_url[0] && out->sums_url[0];
}

/* ---------------------------------------------------------- GameMenu -- */

char *hl_gamemenu_add_version(const char *menu_text, const char *label)
{
    char clean[160];
    char item[320];
    const char *last;
    size_t head, i, n;
    char *res;
    if (!menu_text || !label) return NULL;
    last = strrchr(menu_text, '}');
    if (!last) return NULL;
    for (i = 0; label[i] && i + 1 < sizeof clean; i++)
        clean[i] = (label[i] == '"' || label[i] == '\n' || label[i] == '\r') ? '_' : label[i];
    clean[i] = 0;
    n = (size_t)snprintf(item, sizeof item,
                         "\t\"9999\"\n\t{\n\t\t\"label\" \"%s\"\n\t\t\"command\" \"\"\n\t}\n", clean);
    head = (size_t)(last - menu_text);
    res = (char *)malloc(strlen(menu_text) + n + 1);
    if (!res) return NULL;
    memcpy(res, menu_text, head);
    memcpy(res + head, item, n);
    strcpy(res + head + n, last);
    return res;
}

/* --------------------------------------------------------------- VDF -- */

int hl_vdf_library_paths(const char *vdf, wchar_t paths[][260], int max)
{
    int count = 0;
    const char *p = vdf;
    while (count < max && (p = strstr(p, "\"path\"")) != NULL) {
        char raw[520], un[520];
        size_t i, n = 0;
        const char *v;
        p += 6;
        while (*p == ' ' || *p == '\t') p++;
        v = copy_json_string(p, raw, sizeof raw); /* VDF quoting is close enough */
        if (!v) continue;
        for (i = 0; raw[i]; i++) un[n++] = raw[i]; /* "\\" already collapsed by copy */
        un[n] = 0;
        if (MultiByteToWideChar(CP_UTF8, 0, un, -1, paths[count], 260) > 0) count++;
        p = v;
    }
    return count;
}

/* --------------------------------------------------------------- VFS -- */

int hl_vfs_rewrite(const wchar_t *path, const wchar_t *hldir, const wchar_t *modroot,
                   const wchar_t *menu_override, wchar_t *out, size_t out_cap)
{
    wchar_t norm[1024];
    const wchar_t *rest;
    size_t i, hl;
    if (!path || !hldir || !modroot || !*hldir || !*modroot) return 0;
    for (i = 0; path[i] && i + 1 < 1024; i++) norm[i] = path[i] == L'/' ? L'\\' : path[i];
    if (path[i]) return 0;
    norm[i] = 0;
    rest = norm;
    if ((norm[0] && norm[1] == L':') || (norm[0] == L'\\' && norm[1] == L'\\')) {
        hl = wcslen(hldir);
        if (_wcsnicmp(norm, hldir, hl) != 0 || norm[hl] != L'\\') return 0;
        rest = norm + hl + 1;
    } else {
        while (rest[0] == L'.' && rest[1] == L'\\') rest += 2;
    }
    if (_wcsnicmp(rest, L"hlmod", 5) != 0 || (rest[5] != 0 && rest[5] != L'\\')) return 0;
    rest += rest[5] ? 6 : 5;
    if (menu_override && *menu_override && _wcsicmp(rest, L"resource\\GameMenu.res") == 0) {
        if (wcslen(menu_override) + 1 > out_cap) return 0;
        wcscpy(out, menu_override);
        return 1;
    }
    if (wcslen(modroot) + 7 + wcslen(rest) + 2 > out_cap) return 0;
    wcscpy(out, modroot);
    wcscat(out, L"\\hlmod");
    if (*rest) { wcscat(out, L"\\"); wcscat(out, rest); }
    return 1;
}

/* ------------------------------------------------------------- paths -- */

int hl_path_under(const wchar_t *path, const wchar_t *dir)
{
    size_t i, n;
    if (!path || !dir || !*dir) return 0;
    n = wcslen(dir);
    for (i = 0; i < n; i++) {
        wchar_t a = path[i], b = dir[i];
        if (!a) return 0;
        if (a == L'/') a = L'\\';
        if (b == L'/') b = L'\\';
        if (towlower(a) != towlower(b)) return 0;
    }
    return path[n] == 0 || path[n] == L'\\' || path[n] == L'/';
}

int hl_reg_is_halflife(const char *subkey)
{
    static const char k[] = "Software\\Valve\\Half-Life";
    size_t n = sizeof k - 1;
    if (!subkey) return 0;
    while (*subkey == '\\') subkey++;
    if (_strnicmp(subkey, k, n) != 0) return 0;
    return subkey[n] == 0 || subkey[n] == '\\';
}

/* ---------------------------------------------------------- VFS map -- */

/* rest starts with prefix as a whole path component (case-insensitive)?
 * Returns the remainder after prefix ("" or "\..."), or NULL. */
static const wchar_t *component_prefix(const wchar_t *rest, const wchar_t *prefix)
{
    size_t n = wcslen(prefix);
    if (_wcsnicmp(rest, prefix, n) != 0) return NULL;
    if (rest[n] != 0 && rest[n] != L'\\') return NULL;
    return rest + n;
}

static int join(wchar_t *out, size_t cap, const wchar_t *a, const wchar_t *b, const wchar_t *c)
{
    size_t need = wcslen(a) + wcslen(b) + wcslen(c) + 1;
    if (need > cap) return 0;
    wcscpy(out, a);
    wcscat(out, b);
    wcscat(out, c);
    return 1;
}

/* File name (no dir) ends with ext (".cfg"), case-insensitive. */
static int has_ext(const wchar_t *name, const wchar_t *ext)
{
    size_t n = wcslen(name), e = wcslen(ext);
    return n > e && _wcsicmp(name + n - e, ext) == 0;
}

/* Fase 3: the My Games subdir of a file directly in the gamedir (hlmod\<name>),
 * or NULL for the generic overlay. */
static const wchar_t *gamedir_file_dir(const wchar_t *name)
{
    if (!*name || wcschr(name, L'\\')) return NULL;
    if (has_ext(name, L".cfg") || _wcsicmp(name, L"voice_ban.dt") == 0 || _wcsicmp(name, L"tempdecal.wad") == 0)
        return L"\\config\\";
    if (_wcsnicmp(name, L"custom.hp", 9) == 0 && wcslen(name) == 10) return L"\\cache\\"; /* custom.hpk + its temp custom.hp2 */
    if (has_ext(name, L".dem")) return L"\\saves\\demos\\";
    if (has_ext(name, L".bmp") || has_ext(name, L".tga")) return L"\\saves\\screenshots\\";
    return NULL;
}

/* "<x>_downloads" as the first path component (hw.dll: "%s/%s_downloads"). */
static int is_downloads(const wchar_t *rest)
{
    const wchar_t *sl = wcschr(rest, L'\\');
    size_t n = sl ? (size_t)(sl - rest) : wcslen(rest);
    return n > 10 && _wcsnicmp(rest + n - 10, L"_downloads", 10) == 0;
}

/* a+b+c, but only when writing, or when reading and that file already exists. */
static int overlay(wchar_t *out, size_t cap, const wchar_t *a, const wchar_t *b, const wchar_t *c,
                   int write, int (*exists)(const wchar_t *))
{
    wchar_t t[1024];
    if (!join(t, 1024, a, b, c)) return 0;
    if (!write && !(exists && exists(t))) return 0;
    if (wcslen(t) + 1 > cap) return 0;
    wcscpy(out, t);
    return 1;
}

int hl_vfs_map(const wchar_t *full, const hl_vfs_cfg *cfg, int write,
               int (*exists)(const wchar_t *path), wchar_t *out, size_t out_cap)
{
    wchar_t norm[1024];
    const wchar_t *rest, *r, *mg;
    size_t i, hl;
    if (!full || !cfg || !cfg->hldir || !*cfg->hldir) return 0;
    for (i = 0; full[i] && i + 1 < 1024; i++) norm[i] = full[i] == L'/' ? L'\\' : full[i];
    if (full[i]) return 0;
    norm[i] = 0;
    if (!hl_path_under(norm, cfg->hldir)) {
        /* a short (8.3) path from the engine: try the long form once */
        wchar_t lb[1024];
        DWORD m = GetLongPathNameW(norm, lb, 1024);
        if (m == 0 || m >= 1024 || !hl_path_under(lb, cfg->hldir)) return 0;
        wcscpy(norm, lb);
    }
    hl = wcslen(cfg->hldir);
    rest = norm + hl;
    if (*rest == L'\\') rest++;
    if (!*rest) return 0; /* the HL dir itself */
    mg = cfg->mygames && *cfg->mygames ? cfg->mygames : NULL;

    if ((r = component_prefix(rest, L"hlmod")) != NULL) {
        const wchar_t *sub = *r ? r + 1 : r, *dir;
        if (cfg->menu && *cfg->menu && _wcsicmp(sub, L"resource\\GameMenu.res") == 0) {
            if (wcslen(cfg->menu) + 1 > out_cap) return 0;
            wcscpy(out, cfg->menu);
            return 1;
        }
        if (!write && cfg->usercfg && *cfg->usercfg && _wcsicmp(sub, L"userconfig.cfg") == 0) {
            if (wcslen(cfg->usercfg) + 1 > out_cap) return 0;
            wcscpy(out, cfg->usercfg);
            return 1;
        }
        if (mg && (r = component_prefix(sub, L"SAVE")) != NULL)
            return join(out, out_cap, mg, L"\\saves", r);
        if (mg && (dir = gamedir_file_dir(sub)) != NULL)
            return overlay(out, out_cap, mg, dir, sub, write, exists) ||
                   (!write && cfg->modroot && *cfg->modroot && join(out, out_cap, cfg->modroot, L"\\hlmod\\", sub));
    }
    if (mg) {
        if (_wcsicmp(rest, L"qconsole.log") == 0 || _wcsicmp(rest, L"debug.log") == 0)
            return join(out, out_cap, mg, L"\\logs\\", rest);
        if ((r = component_prefix(rest, L"platform\\config")) != NULL)
            return join(out, out_cap, mg, L"\\config\\platform", r);
        if (component_prefix(rest, L"htmlcache") != NULL)
            return join(out, out_cap, mg, L"\\cache\\", rest);
        if (is_downloads(rest)) {
            if (overlay(out, out_cap, mg, L"\\cache\\downloads\\", rest, write, exists)) return 1;
        } else if (overlay(out, out_cap, mg, L"\\cache\\overlay\\", rest, write, exists)) {
            return 1;
        }
    }
    if (write) return 0; /* caller: a write below the HL dir that could not be mapped is refused */
    /* vanilla search dirs the mod doesn't ship (maps, sound): point at valve/, also for
     * directory scans (FindFirstFile("hlmod\maps\*.bsp")) so the Create Server game list
     * and map list show the real maps. */
    if (cfg->hldir && (r = component_prefix(rest, L"hlmod")) != NULL && *r &&
        (component_prefix(r, L"maps") != NULL || component_prefix(r, L"sound") != NULL)) {
        if (join(out, out_cap, cfg->hldir, L"\valve\\", r)) return 1;
    }
    if ((r = component_prefix(rest, L"hlmod")) != NULL && cfg->modroot && *cfg->modroot)
        return join(out, out_cap, cfg->modroot, L"\\hlmod", r);
    return 0;
}

int hl_migrate_target(const wchar_t *rel, wchar_t *out, size_t cap)
{
    wchar_t norm[512];
    const wchar_t *r;
    size_t i;
    if (!rel) return 0;
    for (i = 0; rel[i] && i + 1 < 512; i++) norm[i] = rel[i] == L'/' ? L'\\' : rel[i];
    if (rel[i]) return 0;
    norm[i] = 0;
    if ((r = component_prefix(norm, L"valve\\SAVE")) != NULL && *r) {
        r++;
        if (!*r || wcschr(r, L'\\') || _wcsicmp(r, L"steam_autocloud.vdf") == 0) return 0;
        return join(out, cap, L"saves\\", r, L"");
    }
    if (_wcsicmp(norm, L"valve\\config.cfg") == 0) return join(out, cap, L"config\\config.cfg", L"", L"");
    if (_wcsicmp(norm, L"valve\\userconfig.cfg") == 0) return join(out, cap, L"config\\userconfig.cfg", L"", L"");
    return 0;
}

int hl_legacy_target(const wchar_t *rel, wchar_t *out, size_t cap)
{
    wchar_t norm[512];
    const wchar_t *r, *dir;
    size_t i;
    if (!rel) return 0;
    for (i = 0; rel[i] && i + 1 < 512; i++) norm[i] = rel[i] == L'/' ? L'\\' : rel[i];
    if (rel[i]) return 0;
    norm[i] = 0;
    if ((r = component_prefix(norm, L"game")) == NULL || !*r) return 0;
    r++;
    if (!*r) return 0;
    {
        const wchar_t *g = component_prefix(r, L"hlmod");
        if (g && *g && (dir = gamedir_file_dir(g + 1)) != NULL) return join(out, cap, dir + 1, g + 1, L"");
    }
    if (_wcsicmp(r, L"debug.log") == 0) return join(out, cap, L"logs\\debug.log", L"", L"");
    if (component_prefix(r, L"htmlcache")) return join(out, cap, L"cache\\", r, L"");
    if (is_downloads(r)) return join(out, cap, L"cache\\downloads\\", r, L"");
    return join(out, cap, L"cache\\overlay\\", r, L"");
}

/* --------------------------------------------- launcher.json settings -- */

void hl_settings_default(hl_settings *s)
{
    memset(s, 0, sizeof *s);
    strcpy(s->mode, "borderless");
    s->vsync = -1;
}

static int valid_mode(const char *m)
{
    return !strcmp(m, "windowed") || !strcmp(m, "borderless") || !strcmp(m, "fullscreen");
}

/* Finds "key": <int> at any depth (flat file, keys are unique). */
static int int_after_key(const char *json, const char *key, int *out)
{
    const char *p = strstr(json, key);
    long v;
    char *end;
    if (!p) return 0;
    p += strlen(key);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    v = strtol(p, &end, 10);
    if (end == p || v < -1000000 || v > 1000000) return 0;
    *out = (int)v;
    return 1;
}

int hl_settings_parse(const char *json, hl_settings *s)
{
    char mode[32];
    int v, n = 0;
    if (!json) return 0;
    if (string_after_key(json, "\"mode\"", mode, sizeof mode) && valid_mode(mode)) { strcpy(s->mode, mode); n++; }
    if (int_after_key(json, "\"width\"", &v) && v >= 0 && v <= 16384) { s->width = v; n++; }
    if (int_after_key(json, "\"height\"", &v) && v >= 0 && v <= 16384) { s->height = v; n++; }
    if (int_after_key(json, "\"fps_max\"", &v) && v >= 0 && v <= 1000) { s->fps_max = v; n++; }
    if (int_after_key(json, "\"hud_scale\"", &v) && v >= 0 && v <= 8) { s->hud_scale = v; n++; }
    if (int_after_key(json, "\"vsync\"", &v) && v >= -1 && v <= 1) { s->vsync = v; n++; }
    if ((s->width == 0) != (s->height == 0)) s->width = s->height = 0; /* both or neither */
    return n;
}

int hl_settings_format(const hl_settings *s, char *out, size_t cap)
{
    int n = snprintf(out, cap,
                     "{\n  \"mode\": \"%s\",\n  \"width\": %d,\n  \"height\": %d,\n  \"fps_max\": %d,\n"
                     "  \"hud_scale\": %d,\n  \"vsync\": %d\n}\n",
                     s->mode, s->width, s->height, s->fps_max, s->hud_scale, s->vsync);
    return n > 0 && (size_t)n < cap;
}

int hl_hud_scale_auto(int width, int height)
{
    int want = height / 540, native, s;
    /* Steam client.dll (2023) already picks a sprite set by size (SDK cl_dll/hud.cpp):
     * 2560-set (4x) above 2560x1600, 1280-set (2x) from 1280 wide and above 720 high. */
    if (width > 2560 && height > 1600) native = 4;
    else if (width >= 1280 && height > 720) native = 2;
    else native = 1;
    s = want / native;
    return s < 1 ? 1 : s > 8 ? 8 : s;
}

int hl_video_args(const hl_settings *s, int test, int desk_w, int desk_h, wchar_t *out, size_t cap)
{
    int w = s->width, h = s->height, n;
    const wchar_t *mode;
    if (test) {                       /* AGENTS 8: tests are never fullscreen */
        mode = test == 2 ? L" -windowed -noborder" : L" -windowed";
        if (!w) { w = 1280; h = 720; }
    } else if (!strcmp(s->mode, "windowed")) {
        mode = L" -windowed";
    } else if (!strcmp(s->mode, "fullscreen")) {
        mode = L" -fullscreen";
        if (!w) { w = desk_w; h = desk_h; }
    } else {                          /* borderless = window without border at desktop size */
        mode = L" -windowed -noborder";
        if (!w) { w = desk_w; h = desk_h; }
    }
    {
        wchar_t b[256], t[64];
        wcscpy(b, mode);
        if (w > 0 && h > 0) {
            /* -forceres: otherwise the engine snaps a window size to the nearest display
             * mode (1280x548 became 1280x1024 in a test) */
            _snwprintf(t, 64, L" -width %d -height %d%ls", w, h, wcsstr(mode, L"-windowed") ? L" -forceres" : L"");
            wcscat(b, t);
        }
        n = (int)wcslen(b);
        if ((size_t)n >= cap) return 0;
        wcscpy(out, b);
    }
    return 1;
}

int hl_script_line(const char *line, int *from_level, double *t, char *cmd, size_t cap)
{
    char *end;
    size_t n;
    while (*line == ' ' || *line == '\t') line++;
    if (!*line || *line == '#' || *line == '\r' || *line == '\n') return 0;
    *from_level = 0;
    if (*line == 'L' || *line == 'l') { *from_level = 1; line++; }
    *t = strtod(line, &end);
    if (end == line || *t < 0 || (*end != ' ' && *end != '\t')) return 0;
    line = end;
    while (*line == ' ' || *line == '\t') line++;
    n = strcspn(line, "\r\n");
    while (n && (line[n - 1] == ' ' || line[n - 1] == '\t')) n--;
    if (!n || n + 1 >= cap) return 0;
    memcpy(cmd, line, n);
    cmd[n] = 0;
    return 1;
}

int hl_settings_cfg(const hl_settings *s, int refresh, const char *user, char *out, size_t cap)
{
    int fps = s->fps_max, n;
    if (!fps) fps = refresh >= 60 ? refresh : 60;
    if (fps > 1000) fps = 1000;
    n = snprintf(out, cap,
                 "// generated by hlmod.exe from config\\launcher.json at every start - do not edit\n"
                 "// (the engine runs this file after config.cfg, so these values win)\n"
                 "fps_override 1\nfps_max %d\n", fps);
    if (n < 0 || (size_t)n >= cap) return 0;
    if (s->vsync >= 0) {
        int m = snprintf(out + n, cap - n, "gl_vsync %d\n", s->vsync);
        if (m < 0 || (size_t)(n + m) >= cap) return 0;
        n += m;
    }
    if (user && *user) {
        int m = snprintf(out + n, cap - n, "// your own lines (config\\userconfig.cfg):\n%s\n", user);
        if (m < 0 || (size_t)(n + m) >= cap) return 0;
    }
    return 1;
}

char *hl_ini_set(const char *text, const char *key, const char *value)
{
    const char *p = strstr(text, key), *rest; /* the same search as the stub does */
    size_t n = strlen(text), cap = n + strlen(key) + strlen(value) + 2;
    char *out = (char *)malloc(cap);
    if (!out) return NULL;
    if (!p) {
        snprintf(out, cap, "%s%s%s%s", text, n && !strchr(" \t\r\n", text[n - 1]) ? " " : "", key, value);
        return out;
    }
    p += strlen(key);
    rest = p + strspn(p, " ");
    rest += strcspn(rest, " \t\r\n;");
    snprintf(out, cap, "%.*s%s%s", (int)(p - text), text, value, rest);
    return out;
}
