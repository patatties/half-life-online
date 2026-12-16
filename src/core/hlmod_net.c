/* hlmod_net: pure multiplayer helpers (see hlmod_net.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlmod_net.h"

static void copy_str(char *out, size_t cap, const char *in)
{
    size_t n;
    if (!cap) return;
    n = in ? strlen(in) : 0;
    if (n >= cap) n = cap - 1;
    if (n) memcpy(out, in, n);
    out[n] = 0;
}

/* Non-negative decimal without sign/leading zeros (except "0"), max `maxdig` digits. */
static int parse_uint(const char *s, size_t len, unsigned long long *v, size_t maxdig)
{
    unsigned long long r = 0;
    size_t i;
    if (!len || len > maxdig) return 0;
    if (len > 1 && s[0] == '0') return 0;
    for (i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        r = r * 10 + (unsigned)(s[i] - '0');
    }
    *v = r;
    return 1;
}

int hl_proto_parse(const char *s, int *engine, int *mod)
{
    const char *dot;
    unsigned long long a, b;
    if (!s) return 0;
    dot = strchr(s, '.');
    if (!dot || strchr(dot + 1, '.')) return 0;
    if (!parse_uint(s, (size_t)(dot - s), &a, 4) || !parse_uint(dot + 1, strlen(dot + 1), &b, 4)) return 0;
    if (a < 1 || b < 1) return 0;
    if (engine) *engine = (int)a;
    if (mod) *mod = (int)b;
    return 1;
}

void hl_proto_ours(char *out, size_t cap)
{
    snprintf(out, cap, "%d.%d", HLMOD_ENGINE_PROTO, HLMOD_NET_PROTO);
}

int hl_lobby_listed(const hl_lobby_meta *m, const char *game_tag)
{
    return m && game_tag && !strcmp(m->game, game_tag);
}

hl_lobby_status hl_lobby_check(const hl_lobby_meta *m, const char *game_tag, int our_engine, int our_mod)
{
    int e, p;
    if (!hl_lobby_listed(m, game_tag)) return HL_LOBBY_OTHER_GAME;
    if (!hl_proto_parse(m->proto, &e, &p)) return HL_LOBBY_BAD_PROTO;
    if (e != our_engine) return HL_LOBBY_ENGINE_DIFF;
    if (p > our_mod) return HL_LOBBY_HOST_NEWER;
    if (p < our_mod) return HL_LOBBY_HOST_OLDER;
    if (m->max > 0 && m->players >= m->max) return HL_LOBBY_FULL;
    if (!hl_addr_parse(m->addr, NULL, NULL)) return HL_LOBBY_NO_ADDR;
    return HL_LOBBY_OK;
}

const char *hl_lobby_status_short(hl_lobby_status s)
{
    switch (s) {
    case HL_LOBBY_OK: return "ok";
    case HL_LOBBY_OTHER_GAME: return "other game";
    case HL_LOBBY_BAD_PROTO: return "unknown version";
    case HL_LOBBY_ENGINE_DIFF: return "other engine";
    case HL_LOBBY_HOST_NEWER: return "update needed";
    case HL_LOBBY_HOST_OLDER: return "host outdated";
    case HL_LOBBY_FULL: return "full";
    case HL_LOBBY_NO_ADDR: return "starting";
    }
    return "?";
}

void hl_lobby_status_message(hl_lobby_status s, const hl_lobby_meta *m, const char *our_ver,
                             char *out, size_t cap)
{
    char tv[32], tp[16], op[16];
    hl_sanitize_text(m ? m->ver : "", tv, sizeof tv);
    hl_sanitize_text(m ? m->proto : "", tp, sizeof tp);
    if (!tv[0]) copy_str(tv, sizeof tv, "?");
    if (!tp[0]) copy_str(tp, sizeof tp, "?");
    hl_proto_ours(op, sizeof op);
    switch (s) {
    case HL_LOBBY_OK:
        snprintf(out, cap, "Compatible (mod v%s, protocol %s).", tv, tp);
        break;
    case HL_LOBBY_OTHER_GAME:
        snprintf(out, cap, "This lobby is not a Half-Life mod lobby.");
        break;
    case HL_LOBBY_BAD_PROTO:
    case HL_LOBBY_ENGINE_DIFF:
        snprintf(out, cap, "Cannot join: this lobby uses network protocol %s (mod v%s); you have %s (mod v%s).",
                 tp, tv, op, our_ver);
        break;
    case HL_LOBBY_HOST_NEWER:
        snprintf(out, cap, "Cannot join: the host has a newer mod (v%s, protocol %s); you have v%s (protocol %s). "
                 "Restart the mod launcher to update.", tv, tp, our_ver, op);
        break;
    case HL_LOBBY_HOST_OLDER:
        snprintf(out, cap, "Cannot join: the host has an older mod (v%s, protocol %s); you have v%s (protocol %s). "
                 "The host has to update.", tv, tp, our_ver, op);
        break;
    case HL_LOBBY_FULL:
        snprintf(out, cap, "Cannot join: the game is full (%d/%d).", m ? m->players : 0, m ? m->max : 0);
        break;
    case HL_LOBBY_NO_ADDR:
        snprintf(out, cap, "The host is still starting the server; try again in a moment.");
        break;
    default:
        copy_str(out, cap, "?");
    }
}

void hl_sanitize_text(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)(in ? in : "");
    if (!cap) return;
    while (*p == ' ') p++;
    for (; *p && n + 1 < cap; p++) {
        unsigned char c = *p;
        if (c < 32 || c > 126 || c == '"' || c == ';' || c == '\\' || c == '%') c = '_';
        out[n++] = (char)c;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
}

int hl_valid_map(const char *s)
{
    size_t i, n;
    if (!s) return 0;
    n = strlen(s);
    if (n < 1 || n > 31) return 0;
    for (i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return 0;
    }
    return s[0] != '.';
}

int hl_addr_parse(const char *s, unsigned *ip, unsigned short *port)
{
    unsigned long long part[5];
    const char *p = s;
    int i;
    if (!s || strlen(s) > 21) return 0;
    for (i = 0; i < 5; i++) {
        const char *q = p;
        char want = i < 3 ? '.' : i == 3 ? ':' : 0;
        while (*q >= '0' && *q <= '9') q++;
        if (*q != want) return 0;
        if (!parse_uint(p, (size_t)(q - p), &part[i], i < 4 ? 3 : 5)) return 0;
        if (i < 4 && part[i] > 255) return 0;
        p = q + (want ? 1 : 0);
    }
    if (part[4] < 1 || part[4] > 65535) return 0;
    if (part[0] == 0) return 0;
    if (ip) *ip = (unsigned)((part[0] << 24) | (part[1] << 16) | (part[2] << 8) | part[3]);
    if (port) *port = (unsigned short)part[4];
    return 1;
}

int hl_connect_string_addr(const char *s, char *out, size_t cap)
{
    if (!s) return 0;
    while (*s == ' ') s++;
    if (!strncmp(s, "+connect ", 9)) s += 9;
    else if (!strncmp(s, "connect ", 8)) s += 8;
    while (*s == ' ') s++;
    if (!hl_addr_parse(s, NULL, NULL)) return 0;
    copy_str(out, cap, s);
    return 1;
}

int hl_lobby_id_parse(const char *s, unsigned long long *id)
{
    unsigned long long v;
    if (!s || !parse_uint(s, strlen(s), &v, 20)) return 0;
    /* CSteamID of a lobby: universe 1 (public), account type 8 (chat), so the
     * top byte is 0x01 and the type nibble 0x8: 0x0186xxxx... or 0x0188... */
    if ((v >> 56) != 1 || ((v >> 52) & 0xF) != 8) return 0;
    if (id) *id = v;
    return 1;
}

/* ----------------------------------------------------------- A2S_INFO -- */

size_t hl_a2s_request(unsigned char *out, size_t cap, const unsigned char *challenge4)
{
    static const char q[] = "Source Engine Query";
    size_t n = 4 + 1 + sizeof q + (challenge4 ? 4 : 0);
    if (cap < n) return 0;
    memset(out, 0xFF, 4);
    out[4] = 'T';
    memcpy(out + 5, q, sizeof q); /* includes the NUL */
    if (challenge4) memcpy(out + 5 + sizeof q, challenge4, 4);
    return n;
}

typedef struct { const unsigned char *p, *end; int bad; } rd;

static void rd_str(rd *r, char *out, size_t cap)
{
    size_t n = 0;
    while (r->p < r->end && *r->p) {
        if (n + 1 < cap) out[n++] = (char)*r->p;
        r->p++;
    }
    if (r->p >= r->end) { r->bad = 1; }
    else r->p++; /* NUL */
    if (cap) out[n] = 0;
}
static int rd_u8(rd *r) { if (r->p >= r->end) { r->bad = 1; return 0; } return *r->p++; }
static void rd_skip(rd *r, size_t n) { if ((size_t)(r->end - r->p) < n) { r->bad = 1; r->p = r->end; } else r->p += n; }

int hl_a2s_parse(const unsigned char *buf, size_t len, hl_a2s_info *o)
{
    rd r;
    char raw[64];
    if (!buf || !o || len < 5) return 0;
    if (buf[0] != 0xFF || buf[1] != 0xFF || buf[2] != 0xFF || buf[3] != 0xFF) return 0; /* split packets: no */
    memset(o, 0, sizeof *o);
    o->kind = buf[4];
    r.p = buf + 5;
    r.end = buf + len;
    r.bad = 0;
    if (o->kind == 'A') {
        if (len < 9) return 0;
        memcpy(o->challenge, buf + 5, 4);
        return 1;
    }
    if (o->kind == 'I') {
        o->protocol = rd_u8(&r);
        rd_str(&r, raw, sizeof raw); hl_sanitize_text(raw, o->name, sizeof o->name);
        rd_str(&r, raw, sizeof raw); hl_sanitize_text(raw, o->map, sizeof o->map);
        rd_str(&r, raw, sizeof raw); hl_sanitize_text(raw, o->folder, sizeof o->folder);
        rd_str(&r, raw, sizeof raw); hl_sanitize_text(raw, o->game, sizeof o->game);
        rd_skip(&r, 2); /* appid (short) */
        o->players = rd_u8(&r);
        o->max = rd_u8(&r);
        o->bots = rd_u8(&r);
        o->type = (char)rd_u8(&r);
        o->os = (char)rd_u8(&r);
        o->password = rd_u8(&r);
        o->secure = rd_u8(&r);
        return !r.bad;
    }
    if (o->kind == 'm') {
        int is_mod;
        rd_str(&r, raw, sizeof raw); /* address */
        rd_str(&r, raw, sizeof raw); hl_sanitize_text(raw, o->name, sizeof o->name);
        rd_str(&r, raw, sizeof raw); hl_sanitize_text(raw, o->map, sizeof o->map);
        rd_str(&r, raw, sizeof raw); hl_sanitize_text(raw, o->folder, sizeof o->folder);
        rd_str(&r, raw, sizeof raw); hl_sanitize_text(raw, o->game, sizeof o->game);
        o->players = rd_u8(&r);
        o->max = rd_u8(&r);
        o->protocol = rd_u8(&r);
        o->type = (char)rd_u8(&r);
        o->os = (char)rd_u8(&r);
        o->password = rd_u8(&r);
        is_mod = rd_u8(&r);
        if (is_mod) {
            rd_str(&r, raw, sizeof raw); /* link */
            rd_str(&r, raw, sizeof raw); /* download link */
            rd_skip(&r, 1 + 4 + 4 + 1 + 1);
        }
        o->secure = rd_u8(&r);
        o->bots = rd_u8(&r);
        return !r.bad;
    }
    return 0;
}

/* --------------------------------------------------------- GameMenu --- */

static int bad_menu_text(const char *s)
{
    return !s || strpbrk(s, "\"\r\n{}") != NULL;
}

/* Start of the line holding the key of the item whose "command" is cmd, or NULL. */
static const char *find_item_start(const char *text, const char *cmd)
{
    const char *p = text;
    char pat[160];
    if (!cmd || strlen(cmd) > 120) return NULL;
    snprintf(pat, sizeof pat, "\"%s\"", cmd);
    while ((p = strstr(p, "\"command\"")) != NULL) {
        const char *v = p + 9;
        while (*v == ' ' || *v == '\t') v++;
        if (!strncmp(v, pat, strlen(pat))) {
            const char *b = p, *q;
            while (b > text && *b != '{') b--;               /* the item's own { */
            if (*b != '{') return NULL;
            q = b;
            while (q > text && *q != '"') q--;               /* closing quote of the key */
            if (q > text) q--;
            while (q > text && *q != '"') q--;               /* opening quote */
            while (q > text && q[-1] != '\n') q--;           /* line start */
            return q;
        }
        p = v;
    }
    return NULL;
}

char *hl_gamemenu_add_items(const char *menu_text, const hl_menu_item *items, int n, const char *before_cmd)
{
    const char *at;
    size_t head, total = 0, len;
    char *res, *w;
    int i;
    if (!menu_text || (!items && n)) return NULL;
    for (i = 0; i < n; i++)
        if (bad_menu_text(items[i].label) || bad_menu_text(items[i].command)) return NULL;
    at = before_cmd ? find_item_start(menu_text, before_cmd) : NULL;
    if (!at) {
        at = strrchr(menu_text, '}');
        if (!at) return NULL;
    }
    for (i = 0; i < n; i++) total += 160 + strlen(items[i].label) + strlen(items[i].command);
    len = strlen(menu_text);
    res = (char *)malloc(len + total + 1);
    if (!res) return NULL;
    head = (size_t)(at - menu_text);
    memcpy(res, menu_text, head);
    w = res + head;
    for (i = 0; i < n; i++) {
        w += sprintf(w, "\t\"%d\"\n\t{\n\t\t\"label\" \"%s\"\n\t\t\"command\" \"%s\"\n", 1401 + i,
                     items[i].label, items[i].command);
        if (items[i].only_in_game) w += sprintf(w, "\t\t\"OnlyInGame\" \"1\"\n");
        if (items[i].not_single) w += sprintf(w, "\t\t\"notsingle\" \"1\"\n");
        w += sprintf(w, "\t}\n");
    }
    strcpy(w, at);
    return res;
}
