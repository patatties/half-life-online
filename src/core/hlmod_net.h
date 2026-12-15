/* hlmod_net: pure multiplayer helpers (fase 5), unit-tested in tests/test_core.c.
 * No sockets and no Steam here: lobby metadata + compatibility, address
 * validation, the A2S_INFO (LAN query) format and the GameMenu.res items. */
#ifndef HLMOD_NET_H
#define HLMOD_NET_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Network protocol of the mod, on top of engine protocol 48. Raise
 * HLMOD_NET_PROTO when a change makes old and new mod versions unable to play
 * together (e.g. own client.dll/hl.dll messages). Lobby metadata proto =
 * "48.<HLMOD_NET_PROTO>". */
#define HLMOD_ENGINE_PROTO 48
#define HLMOD_NET_PROTO 1
#define HLMOD_LOBBY_GAME "half-life"
#define HLMOD_LOBBY_GAME_TEST "half-life-test" /* test runs: never matches a real browser */
#define HLMOD_GAMEDIR "hlmod"

/* Lobby metadata keys (ISteamMatchmaking::SetLobbyData). */
typedef struct {
    char game[32];   /* "half-life" */
    char proto[16];  /* "48.1" */
    char ver[32];    /* mod version, e.g. "0.5.0" */
    char name[64];   /* shown in the browser (sanitised) */
    char map[32];
    char addr[48];   /* where to connect: "a.b.c.d:port" (Steam FakeIP or LAN) */
    int players, max;
} hl_lobby_meta;

/* "48.1" -> engine 48, mod 1. Returns 1 if valid (both 1..9999). */
int hl_proto_parse(const char *s, int *engine, int *mod);
/* Writes "48.<HLMOD_NET_PROTO>". */
void hl_proto_ours(char *out, size_t cap);

typedef enum {
    HL_LOBBY_OK = 0,
    HL_LOBBY_OTHER_GAME,     /* game key is not ours: never shown */
    HL_LOBBY_BAD_PROTO,      /* proto missing or garbage */
    HL_LOBBY_ENGINE_DIFF,    /* other engine protocol (not 48) */
    HL_LOBBY_HOST_NEWER,     /* host has a newer mod protocol: update yourself */
    HL_LOBBY_HOST_OLDER,     /* host has an older mod protocol: host must update */
    HL_LOBBY_FULL,
    HL_LOBBY_NO_ADDR         /* host has not published a valid address yet */
} hl_lobby_status;

/* Compatibility of a lobby with this build. game_tag = expected game key
 * (HLMOD_LOBBY_GAME, or HLMOD_LOBBY_GAME_TEST in test runs). Order of checks:
 * game, proto, full, address. */
hl_lobby_status hl_lobby_check(const hl_lobby_meta *m, const char *game_tag, int our_engine, int our_mod);
/* 1 if the lobby belongs in the browser at all (same game tag). Incompatible
 * versions are listed (greyed) so the player sees why, other games are not. */
int hl_lobby_listed(const hl_lobby_meta *m, const char *game_tag);
/* Short column text ("ok", "update needed", ...). */
const char *hl_lobby_status_short(hl_lobby_status s);
/* Full sentence for the player, with both versions. */
void hl_lobby_status_message(hl_lobby_status s, const hl_lobby_meta *m, const char *our_ver,
                             char *out, size_t cap);

/* Value from a lobby (untrusted, from anyone on Steam) made safe to show:
 * printable ASCII only, no quotes/semicolons/backslashes, trimmed, max cap-1. */
void hl_sanitize_text(const char *in, char *out, size_t cap);
/* Map name: [A-Za-z0-9_-.] only, 1..31 chars. Returns 1 if valid. */
int hl_valid_map(const char *s);

/* Strict "a.b.c.d:port" (dotted IPv4, port 1..65535). This text goes into a
 * console command ("connect <addr>"), so nothing else may pass. Fills
 * ip (host order) and port when not NULL. Returns 1 if valid. */
int hl_addr_parse(const char *s, unsigned *ip, unsigned short *port);
/* Strips an optional "+connect " / "connect " prefix (rich presence value) and
 * validates the rest; writes the plain address. */
int hl_connect_string_addr(const char *s, char *out, size_t cap);
/* Decimal 64-bit Steam lobby id (17 digits, starts with 1). Returns 1 if valid. */
int hl_lobby_id_parse(const char *s, unsigned long long *id);

/* ---- A2S_INFO (LAN discovery, UDP 27015-27020 broadcast) ----
 * Request: FF FF FF FF 'T' "Source Engine Query\0" [+ 4-byte challenge]. */
size_t hl_a2s_request(unsigned char *out, size_t cap, const unsigned char *challenge4);
typedef struct {
    int kind;            /* 'I' (Source format), 'm' (old GoldSrc format), 'A' (challenge) */
    unsigned char challenge[4];
    char name[64], map[32], folder[32], game[64];
    int players, max, bots, protocol;
    char type, os;       /* 'l' listen / 'd' dedicated, 'w' / 'l' */
    int password, secure;
} hl_a2s_info;
/* Parses a reply. Returns 1 for a complete info reply or a challenge. */
int hl_a2s_parse(const unsigned char *buf, size_t len, hl_a2s_info *out);

/* ---- GameMenu.res: extra items (fase 5) ----
 * Inserts each item ("label", "command", flags) just before the item whose
 * command is `before_cmd` (e.g. "OpenOptionsDialog"); if that is not found, at
 * the end. Labels and commands with quotes or newlines are rejected (NULL).
 * Returns a malloc'd copy, caller frees. */
typedef struct {
    const char *label, *command;
    int only_in_game;    /* "OnlyInGame" "1" */
    int not_single;      /* "notsingle" "1" */
} hl_menu_item;
char *hl_gamemenu_add_items(const char *menu_text, const hl_menu_item *items, int n, const char *before_cmd);

#ifdef __cplusplus
}
#endif
#endif
