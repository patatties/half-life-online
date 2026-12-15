/* Steam lobbies for the mod (fase 5), inside hl.exe on AppID 70.
 *
 * The engine already initialised Steam (SteamAPI_Init in hw.dll) and pumps
 * SteamAPI_RunCallbacks every frame, so this file only binds the flat API of
 * the game's own steam_api.dll (GetProcAddress; no SDK headers, nothing
 * shipped) and registers CCallbackBase-compatible objects for its results.
 *
 * Networking itself is the engine's: the 2024 Steam build requests a Steam
 * "FakeIP" for a listen server with sv_lan 0 (sv_use_steam_networking 1, the
 * default) and routes 169.254.x.x addresses through Steam Datagram Relay, and
 * it publishes "+connect <address>" as rich presence. A lobby here is only
 * the meeting point: metadata game=half-life, proto=48.<HLMOD_NET_PROTO>,
 * ver, name, map, players, max, addr (= that address). Joining = check the
 * version, then "connect <addr>". No tunnel of our own is needed.
 *
 * Test mode (HLMOD_TEST=1) can never make a visible lobby: types public and
 * friends-only become private, and the game tag is "half-life-test", which no
 * real browser lists. Invites only log what they would do. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_net.h"
#include "mp.h"
#include "version.h"

int hl_eng_addcmd(const char *name, void (*fn)(void));

#define THISCALL __attribute__((thiscall))
typedef uint64_t u64;

/* ---------------------------------------------------- flat API binding -- */

static struct {
    int tried, ok;
    void *mm, *fr, *us, *ut;
    unsigned char (*IsSteamRunning)(void);
    void (*RegisterCallResult)(void *cb, u64 call);
    void (*UnregisterCallResult)(void *cb, u64 call);
    void (*RegisterCallback)(void *cb, int id);
    u64 (*GetSteamID)(void *);
    unsigned char (*BLoggedOn)(void *);
    u64 (*CreateLobby)(void *, int type, int max);
    u64 (*RequestLobbyList)(void *);
    void (*AddStringFilter)(void *, const char *, const char *, int cmp);
    void (*AddDistanceFilter)(void *, int);
    void (*AddCountFilter)(void *, int);
    u64 (*GetLobbyByIndex)(void *, int);
    u64 (*JoinLobby)(void *, u64);
    void (*LeaveLobby)(void *, u64);
    const char *(*GetLobbyData)(void *, u64, const char *);
    unsigned char (*SetLobbyData)(void *, u64, const char *, const char *);
    unsigned char (*SetLobbyJoinable)(void *, u64, unsigned char);
    int (*GetNumLobbyMembers)(void *, u64);
    u64 (*GetLobbyOwner)(void *, u64);
    const char *(*GetPersonaName)(void *);
    const char *(*GetFriendRichPresence)(void *, u64, const char *);
    void (*InviteDialog)(void *, u64);
    unsigned char (*IsOverlayEnabled)(void *);
} S;

static int bind_steam(void)
{
    HMODULE h;
    if (S.tried) return S.ok;
    h = GetModuleHandleW(L"steam_api.dll");
    if (!h) return 0; /* not loaded yet: try again later */
    S.tried = 1;
#define B(field, name) if (!(*(FARPROC *)&S.field = GetProcAddress(h, name))) { hl_log("steam: %s missing; lobbies off", name); return 0; }
    {
        void *(*mm)(void), *(*fr)(void), *(*us)(void), *(*ut)(void);
        B(IsSteamRunning, "SteamAPI_IsSteamRunning")
        B(RegisterCallResult, "SteamAPI_RegisterCallResult")
        B(UnregisterCallResult, "SteamAPI_UnregisterCallResult")
        B(RegisterCallback, "SteamAPI_RegisterCallback")
        B(GetSteamID, "SteamAPI_ISteamUser_GetSteamID")
        B(BLoggedOn, "SteamAPI_ISteamUser_BLoggedOn")
        B(CreateLobby, "SteamAPI_ISteamMatchmaking_CreateLobby")
        B(RequestLobbyList, "SteamAPI_ISteamMatchmaking_RequestLobbyList")
        B(AddStringFilter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter")
        B(AddDistanceFilter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter")
        B(AddCountFilter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter")
        B(GetLobbyByIndex, "SteamAPI_ISteamMatchmaking_GetLobbyByIndex")
        B(JoinLobby, "SteamAPI_ISteamMatchmaking_JoinLobby")
        B(LeaveLobby, "SteamAPI_ISteamMatchmaking_LeaveLobby")
        B(GetLobbyData, "SteamAPI_ISteamMatchmaking_GetLobbyData")
        B(SetLobbyData, "SteamAPI_ISteamMatchmaking_SetLobbyData")
        B(SetLobbyJoinable, "SteamAPI_ISteamMatchmaking_SetLobbyJoinable")
        B(GetNumLobbyMembers, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers")
        B(GetLobbyOwner, "SteamAPI_ISteamMatchmaking_GetLobbyOwner")
        B(GetPersonaName, "SteamAPI_ISteamFriends_GetPersonaName")
        B(GetFriendRichPresence, "SteamAPI_ISteamFriends_GetFriendRichPresence")
        B(InviteDialog, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog")
        B(IsOverlayEnabled, "SteamAPI_ISteamUtils_IsOverlayEnabled")
        *(FARPROC *)&mm = GetProcAddress(h, "SteamAPI_SteamMatchmaking_v009");
        *(FARPROC *)&fr = GetProcAddress(h, "SteamAPI_SteamFriends_v017");
        *(FARPROC *)&us = GetProcAddress(h, "SteamAPI_SteamUser_v021");
        *(FARPROC *)&ut = GetProcAddress(h, "SteamAPI_SteamUtils_v010");
        if (!mm || !fr || !us || !ut) { hl_log("steam: interface accessors missing; lobbies off"); return 0; }
        if (!S.IsSteamRunning()) { hl_log("steam: Steam is not running; lobbies off (LAN still works)"); return 0; }
        S.mm = mm(); S.fr = fr(); S.us = us(); S.ut = ut();
    }
#undef B
    if (!S.mm || !S.fr || !S.us || !S.ut) { hl_log("steam: no interfaces (SteamAPI_Init failed?); lobbies off"); return 0; }
    S.ok = 1;
    hl_log("steam: flat API bound (matchmaking %p, friends %p), logged on %d", S.mm, S.fr, (int)S.BLoggedOn(S.us));
    return 1;
}

int mp_steam_available(void)
{
    return bind_steam() && S.BLoggedOn(S.us);
}

/* ------------------------------------------- CCallbackBase in plain C --
 * steam_api.dll (MSVC) calls through the vtable of CCallbackBase:
 *   virtual void Run(void *pvParam) = 0;
 *   virtual void Run(void *pvParam, bool bIOFailure, SteamAPICall_t) = 0;
 *   virtual int GetCallbackSizeBytes() = 0;
 * MSVC puts overloads in reverse order, so slot 0 is the call-result Run.
 * Layout: vtable, uint8 m_nCallbackFlags (+4), int m_iCallback (+8). */
typedef struct cb_obj cb_obj;
typedef struct {
    void (THISCALL *run_io)(cb_obj *, void *, int, u64);
    void (THISCALL *run)(cb_obj *, void *);
    int (THISCALL *size)(cb_obj *);
} cb_vtbl;
struct cb_obj {
    const cb_vtbl *vt;
    unsigned char flags;
    int icallback;
    /* ours */
    int bytes;
    u64 call;
    void (*fn)(const unsigned char *data, int io_fail);
};

static void THISCALL cb_run_io(cb_obj *o, void *p, int io, u64 call)
{
    (void)call;
    o->call = 0;
    if (o->fn) o->fn((const unsigned char *)p, io & 0xFF);
}
static void THISCALL cb_run(cb_obj *o, void *p) { if (o->fn) o->fn((const unsigned char *)p, 0); }
static int THISCALL cb_size(cb_obj *o) { return o->bytes; }
static const cb_vtbl CB_VT = { cb_run_io, cb_run, cb_size };

/* Callback ids + sizes (steam_api 1.5x, Windows pack 8). */
enum { CB_LobbyEnter = 504, CB_LobbyMatchList = 510, CB_LobbyCreated = 513, CB_GameLobbyJoinRequested = 333 };

static void call_result(cb_obj *o, int id, int bytes, u64 call, void (*fn)(const unsigned char *, int))
{
    if (o->call) S.UnregisterCallResult(o, o->call);
    o->vt = &CB_VT;
    o->icallback = id;
    o->bytes = bytes;
    o->fn = fn;
    o->call = call;
    if (call) S.RegisterCallResult(o, call);
}

static u64 rd64(const unsigned char *p) { u64 v; memcpy(&v, p, 8); return v; }
static uint32_t rd32(const unsigned char *p) { uint32_t v; memcpy(&v, p, 4); return v; }

/* -------------------------------------------------------------- state -- */

static int g_test;
static char g_status[256];

static cb_obj cr_create, cr_list, cr_join, cb_joinreq;

static mp_lobby g_list[64];
static int g_list_n, g_list_pending;
static DWORD g_list_at;

static u64 g_lobby;              /* lobby we are in (0 = none) */
static int g_owner;              /* we created it */
static DWORD g_lobby_t, g_last_update, g_no_level_since;
static int g_seen_level;
static int g_invite_after;       /* open the invite dialog once the lobby exists */

static struct {
    int pending, type, max;
    char map[32];
    DWORD t0, level_t0;
    int creating;
} host;

static u64 g_joining;            /* JoinLobby in flight */
static void selftest_created(u64 id, uint32_t res);
static void selftest_list(uint32_t n, int io);
static void selftest_enter(u64 id, uint32_t resp, int io);

static struct { int step; u64 lobby; int pass, fail, tries; DWORD search_at; } st; /* self-test */

const char *mp_game_tag(void) { return g_test ? HLMOD_LOBBY_GAME_TEST : HLMOD_LOBBY_GAME; }
const char *mp_status_text(void) { return g_status; }
unsigned long long mp_current_lobby(void) { return g_lobby; }
int mp_hosting(void) { return g_lobby && g_owner; }
int mp_busy(void) { return g_list_pending || host.creating || g_joining; }
int mp_count(void) { return g_list_n; }
const mp_lobby *mp_get(int i) { return i >= 0 && i < g_list_n ? &g_list[i] : NULL; }

void mp_set_status(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vsnprintf(g_status, sizeof g_status, fmt, a);
    va_end(a);
    hl_log("mp: %s", g_status);
    hl_eng_print("[hlmod] %s\n", g_status);
}

static int our_mod_proto(void) { return HLMOD_NET_PROTO; }

static void read_meta(u64 id, hl_lobby_meta *m)
{
    char raw[128];
    memset(m, 0, sizeof *m);
#define GET(key, dst) hl_sanitize_text(S.GetLobbyData(S.mm, id, key), dst, sizeof dst)
    GET("game", m->game);
    GET("proto", m->proto);
    GET("ver", m->ver);
    GET("name", m->name);
    GET("map", m->map);
    GET("addr", m->addr);
#undef GET
    hl_sanitize_text(S.GetLobbyData(S.mm, id, "players"), raw, sizeof raw);
    m->players = atoi(raw);
    hl_sanitize_text(S.GetLobbyData(S.mm, id, "max"), raw, sizeof raw);
    m->max = atoi(raw);
    if (!hl_valid_map(m->map)) m->map[0] = 0;
}

/* ---------------------------------------------------- address of ours -- */

/* The engine publishes "+connect <addr>" as our rich presence once the server
 * runs (FakeIP with sv_lan 0). Reading our own rich presence gives it back. */
static int rp_addr(char *out, size_t cap)
{
    static char last[128];
    const char *rp = S.GetFriendRichPresence(S.fr, S.GetSteamID(S.us), "connect");
    if (rp && strncmp(last, rp, sizeof last - 1)) {
        char clean[128];
        snprintf(last, sizeof last, "%s", rp);
        hl_sanitize_text(rp, clean, sizeof clean);
        hl_log("mp: own rich presence 'connect' = '%s'", clean);
    }
    return rp && hl_connect_string_addr(rp, out, cap);
}

/* LAN fallback: primary IPv4 of this PC (UDP "connect" sends nothing) + port. */
static int lan_addr(char *out, size_t cap)
{
    SOCKET s;
    struct sockaddr_in a, me;
    int len = sizeof me, port;
    WSADATA w;
    if (WSAStartup(MAKEWORD(2, 2), &w)) return 0;
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) { WSACleanup(); return 0; }
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(9);
    a.sin_addr.s_addr = htonl(0x0A000001); /* 10.0.0.1: only picks the route */
    if (connect(s, (struct sockaddr *)&a, sizeof a) || getsockname(s, (struct sockaddr *)&me, &len)) {
        closesocket(s);
        WSACleanup();
        return 0;
    }
    closesocket(s);
    WSACleanup();
    port = (int)hl_eng_cvar("hostport");
    if (port <= 0) port = (int)hl_eng_cvar("port");
    if (port <= 0) port = 27015;
    snprintf(out, cap, "%lu.%lu.%lu.%lu:%d", (unsigned long)(ntohl(me.sin_addr.s_addr) >> 24),
             (unsigned long)(ntohl(me.sin_addr.s_addr) >> 16) & 255, (unsigned long)(ntohl(me.sin_addr.s_addr) >> 8) & 255,
             (unsigned long)ntohl(me.sin_addr.s_addr) & 255, port);
    return hl_addr_parse(out, NULL, NULL);
}

/* ------------------------------------------------------- lobby data -- */

static void set_data(u64 id, const char *k, const char *v)
{
    if (!S.SetLobbyData(S.mm, id, k, v)) hl_log("mp: SetLobbyData %s failed", k);
}

/* Only changed values go to Steam (publish runs every 3 s). */
static char g_pub_map[32], g_pub_players[16], g_pub_addr[48];
static void set_changed(const char *k, char *cache, size_t cap, const char *v)
{
    if (!strcmp(cache, v)) return;
    snprintf(cache, cap, "%s", v);
    set_data(g_lobby, k, v);
    hl_log("mp: lobby %s = %s", k, v);
}

static void publish(int full)
{
    char b[96], addr[48];
    const char *lvl = hl_eng_level();
    if (!g_lobby || !g_owner) return;
    if (full) {
        char p[16], nm[64];
        g_pub_map[0] = g_pub_players[0] = g_pub_addr[0] = 0;
        hl_proto_ours(p, sizeof p);
        set_data(g_lobby, "game", mp_game_tag());
        set_data(g_lobby, "proto", p);
        set_data(g_lobby, "ver", HLMOD_VERSION);
        hl_sanitize_text(hl_eng_cvar_str("hostname"), nm, sizeof nm);
        if (!nm[0] || !strcmp(nm, "Half-Life")) {
            char pn[48];
            hl_sanitize_text(S.GetPersonaName(S.fr), pn, sizeof pn);
            snprintf(nm, sizeof nm, "%s's game", pn[0] ? pn : "Half-Life");
        }
        set_data(g_lobby, "name", nm);
        snprintf(b, sizeof b, "%d", hl_eng_maxclients() > 0 ? hl_eng_maxclients() : host.max);
        set_data(g_lobby, "max", b);
    }
    if (lvl[0]) {
        char m[32];
        const char *base = strrchr(lvl, '/') ? strrchr(lvl, '/') + 1 : lvl;
        size_t n = strlen(base);
        if (n > 4 && !_stricmp(base + n - 4, ".bsp")) n -= 4;
        if (n >= sizeof m) n = sizeof m - 1;
        memcpy(m, base, n);
        m[n] = 0;
        if (hl_valid_map(m)) set_changed("map", g_pub_map, sizeof g_pub_map, m);
    }
    snprintf(b, sizeof b, "%d", hl_eng_players());
    set_changed("players", g_pub_players, sizeof g_pub_players, b);
    if (rp_addr(addr, sizeof addr) || lan_addr(addr, sizeof addr)) set_changed("addr", g_pub_addr, sizeof g_pub_addr, addr);
}

static void leave_lobby(const char *why)
{
    if (!g_lobby) return;
    S.LeaveLobby(S.mm, g_lobby);
    hl_log("mp: left lobby %llu (%s)", (unsigned long long)g_lobby, why);
    g_lobby = 0;
    g_owner = 0;
    g_seen_level = 0;
}

/* ------------------------------------------------------- call results -- */

static void on_created(const unsigned char *d, int io)
{
    uint32_t res = io ? 0 : rd32(d);
    u64 id = io ? 0 : rd64(d + 8);
    host.creating = 0;
    if (st.step == 1 || st.step == 4) { /* self-test */
        selftest_created(id, res);
        return;
    }
    if (io || res != 1 || !id) {
        mp_set_status("Could not create the Steam lobby (result %u%s).", res, io ? ", I/O failure" : "");
        return;
    }
    if (g_lobby) leave_lobby("replaced");
    g_lobby = id;
    g_owner = 1;
    g_lobby_t = GetTickCount();
    publish(1);
    S.SetLobbyJoinable(S.mm, id, 1);
    hl_log("mp: lobby %llu created (type %d)", (unsigned long long)id, host.type);
    mp_set_status("Lobby open: %s. %s", host.type == MP_LOBBY_PUBLIC ? "listed in Steam Lobbies" :
                  host.type == MP_LOBBY_FRIENDS ? "friends can join" : "invite only",
                  "Use Invite Friends to invite people.");
    if (g_invite_after) { g_invite_after = 0; mp_invite(); }
}

static void on_list(const unsigned char *d, int io)
{
    uint32_t n = io ? 0 : rd32(d);
    uint32_t i;
    int ours_e = HLMOD_ENGINE_PROTO, ours_m = our_mod_proto();
    g_list_pending = 0;
    if (st.step == 2 || st.step == 3) {
        selftest_list(n, io);
        return;
    }
    g_list_n = 0;
    if (io) { mp_set_status("Lobby search failed (Steam I/O failure)."); return; }
    for (i = 0; i < n && g_list_n < (int)(sizeof g_list / sizeof *g_list); i++) {
        mp_lobby *l = &g_list[g_list_n];
        l->id = S.GetLobbyByIndex(S.mm, (int)i);
        if (!l->id) continue;
        read_meta(l->id, &l->meta);
        if (!hl_lobby_listed(&l->meta, mp_game_tag())) continue; /* never show other games */
        l->status = hl_lobby_check(&l->meta, mp_game_tag(), ours_e, ours_m);
        g_list_n++;
    }
    hl_log("mp: lobby list: %u from Steam, %d listed", n, g_list_n);
    mp_set_status("%d lobb%s found.", g_list_n, g_list_n == 1 ? "y" : "ies");
}

static void connect_to(const hl_lobby_meta *m)
{
    char c[64];
    if (!hl_addr_parse(m->addr, NULL, NULL)) return; /* never put anything else in a command */
    snprintf(c, sizeof c, "connect %s", m->addr);
    mp_set_status("Connecting to %s (%s)...", m->name[0] ? m->name : "lobby", m->addr);
    hl_eng_cmd(c);
}

static void on_enter(const unsigned char *d, int io)
{
    u64 id = io ? 0 : rd64(d);
    uint32_t resp = io ? 0 : rd32(d + 16);
    hl_lobby_meta m;
    hl_lobby_status s;
    char msg[320];
    g_joining = 0;
    if (st.step == 5) { selftest_enter(id, resp, io); return; }
    if (io || resp != 1 || !id) {
        mp_set_status("Could not join the lobby (%s).", io ? "Steam I/O failure" : resp == 2 ? "it no longer exists" :
                      resp == 4 ? "it is full" : resp == 3 ? "not allowed" : "error");
        return;
    }
    if (g_lobby && g_lobby != id) leave_lobby("joined another");
    g_lobby = id;
    g_owner = S.GetLobbyOwner(S.mm, id) == S.GetSteamID(S.us);
    g_lobby_t = GetTickCount();
    g_seen_level = 0;
    read_meta(id, &m);
    s = hl_lobby_check(&m, mp_game_tag(), HLMOD_ENGINE_PROTO, our_mod_proto());
    hl_log("mp: entered lobby %llu: game '%s' proto '%s' ver '%s' map '%s' -> %s", (unsigned long long)id, m.game, m.proto,
           m.ver, m.map, hl_lobby_status_short(s));
    if (g_owner) { mp_set_status("This is your own lobby."); return; }
    if (s != HL_LOBBY_OK && s != HL_LOBBY_FULL) {
        hl_lobby_status_message(s, &m, HLMOD_VERSION, msg, sizeof msg);
        leave_lobby("incompatible");
        ui_message(msg);
        mp_set_status("%s", msg);
        return;
    }
    connect_to(&m);
}

static void on_join_requested(const unsigned char *d, int io)
{
    u64 id = io ? 0 : rd64(d);
    if (!id) return;
    hl_log("mp: Steam asks to join lobby %llu (invite accepted)", (unsigned long long)id);
    mp_join(id);
}

/* --------------------------------------------------------- operations -- */

void mp_refresh(void)
{
    char p[16];
    if (!mp_steam_available()) { mp_set_status("Steam is not available; use the LAN tab."); return; }
    if (g_list_pending && GetTickCount() - g_list_at < 10000) return;
    S.AddStringFilter(S.mm, "game", mp_game_tag(), 0 /* k_ELobbyComparisonEqual */);
    S.AddDistanceFilter(S.mm, 3 /* worldwide */);
    S.AddCountFilter(S.mm, 64);
    (void)p;
    g_list_pending = 1;
    g_list_at = GetTickCount();
    call_result(&cr_list, CB_LobbyMatchList, 4, S.RequestLobbyList(S.mm), on_list);
    mp_set_status("Searching for lobbies...");
}

void mp_join(unsigned long long id)
{
    int i;
    char msg[320];
    if (!mp_steam_available()) { mp_set_status("Steam is not available."); return; }
    for (i = 0; i < g_list_n; i++) {
        if (g_list[i].id == id && g_list[i].status != HL_LOBBY_OK && g_list[i].status != HL_LOBBY_NO_ADDR) {
            hl_lobby_status_message(g_list[i].status, &g_list[i].meta, HLMOD_VERSION, msg, sizeof msg);
            ui_message(msg);
            mp_set_status("%s", msg);
            return;
        }
    }
    if (g_lobby == id && !g_owner) { /* already in it: just connect again */
        hl_lobby_meta m;
        read_meta(id, &m);
        if (hl_lobby_check(&m, mp_game_tag(), HLMOD_ENGINE_PROTO, our_mod_proto()) == HL_LOBBY_OK) connect_to(&m);
        return;
    }
    g_joining = id;
    call_result(&cr_join, CB_LobbyEnter, 24, S.JoinLobby(S.mm, id), on_enter);
    mp_set_status("Joining lobby...");
}

static void create_lobby(void)
{
    int type = host.type, max = host.max;
    if (g_test && (type == MP_LOBBY_PUBLIC || type == MP_LOBBY_FRIENDS)) type = MP_LOBBY_PRIVATE; /* never visible in tests */
    host.type = type;
    if (max < 2) max = 2;
    if (max > 32) max = 32;
    host.creating = 1;
    call_result(&cr_create, CB_LobbyCreated, 16, S.CreateLobby(S.mm, type, max), on_created);
    hl_log("mp: CreateLobby(type %d, max %d)", type, max);
}

void mp_host(const char *map, int maxplayers, int type)
{
    char c[256], nm[64], pn[48];
    if (!mp_steam_available()) { ui_message("Steam is not available, so no Steam lobby can be made. LAN games still work: "
                                            "use Create Server and the LAN tab."); return; }
    if (g_lobby && g_owner) { mp_set_status("Your lobby is already open."); return; }
    if (maxplayers < 2) maxplayers = 8;
    if (maxplayers > 32) maxplayers = 32;
    host.type = type;
    host.max = maxplayers;
    host.t0 = GetTickCount();
    host.level_t0 = 0;
    if (hl_eng_level()[0] && hl_eng_maxclients() > 1) { /* a multiplayer game is running: open a lobby for it */
        host.max = hl_eng_maxclients();
        host.pending = 1;
        mp_set_status("Opening a lobby for the running game...");
        return;
    }
    if (!hl_valid_map(map)) { ui_message("Pick a map first."); return; }
    snprintf(host.map, sizeof host.map, "%s", map);
    hl_sanitize_text(S.GetPersonaName(S.fr), pn, sizeof pn);
    snprintf(nm, sizeof nm, "%s's game", pn[0] ? pn : "Half-Life");
    /* sv_lan 0: the engine requests a Steam FakeIP (sv_use_steam_networking).
     * Tests stay on the LAN (no FakeIP, nothing announced). */
    snprintf(c, sizeof c, "disconnect\nsv_lan %d\nsv_use_steam_networking 1\nmaxplayers %d\nhostname \"%s\"\nmap %s",
             g_test ? 1 : 0, maxplayers, nm, host.map);
    hl_eng_cmd(c);
    host.pending = 1;
    mp_set_status("Starting %s...", host.map);
}

void mp_invite(void)
{
    if (!mp_steam_available()) { ui_message("Steam is not available."); return; }
    if (!g_lobby) {
        if (hl_eng_level()[0] && hl_eng_maxclients() > 1) {
            g_invite_after = 1;
            mp_host(NULL, hl_eng_maxclients(), MP_LOBBY_FRIENDS);
            return;
        }
        ui_message("Host or join a multiplayer game first; then you can invite friends to it.");
        return;
    }
    if (g_test) { mp_set_status("Test mode: would open the Steam invite dialog for lobby %llu (nobody is invited).", (unsigned long long)g_lobby); return; }
    if (!S.IsOverlayEnabled(S.ut)) {
        ui_message("The Steam overlay is off for this game. Turn on \"Enable the Steam Overlay while in-game\" in Steam to invite friends.");
        return;
    }
    S.InviteDialog(S.fr, g_lobby);
    mp_set_status("Steam invite dialog opened.");
}

/* -------------------------------------------------------------- frame -- */

static void selftest_search(void)
{
    char p[16];
    hl_proto_ours(p, sizeof p);
    S.AddStringFilter(S.mm, "game", HLMOD_LOBBY_GAME_TEST, 0);
    S.AddStringFilter(S.mm, "proto", p, 0);
    S.AddDistanceFilter(S.mm, 3);
    call_result(&cr_list, CB_LobbyMatchList, 4, S.RequestLobbyList(S.mm), on_list);
}

void mp_steam_frame(void)
{
    DWORD now = GetTickCount();
    const char *lvl;
    if (!S.ok) return;
    if (st.step == 2 && st.search_at && (int)(now - st.search_at) >= 0) { st.search_at = 0; selftest_search(); }
    lvl = hl_eng_level();
    if (host.pending) {
        if (lvl[0] && !host.level_t0) host.level_t0 = now;
        if (lvl[0] && hl_eng_maxclients() > 1) {
            char a[48];
            /* wait (up to 15 s) for the FakeIP address in rich presence; LAN games use the LAN address */
            if (rp_addr(a, sizeof a) || hl_eng_cvar("sv_lan") > 0 || now - host.level_t0 > 15000) {
                host.pending = 0;
                create_lobby();
            }
        } else if (now - host.t0 > 60000) {
            host.pending = 0;
            mp_set_status("The server did not start; no lobby was made.");
        }
    }
    if (g_lobby) {
        if (lvl[0]) { g_seen_level = 1; g_no_level_since = 0; }
        else if (!g_no_level_since) g_no_level_since = now;
        if (g_owner && now - g_last_update > 3000) { g_last_update = now; publish(0); }
        if (!lvl[0] && g_no_level_since && (g_seen_level ? now - g_no_level_since > 4000 : now - g_lobby_t > 90000))
            leave_lobby(g_owner ? "server stopped" : "disconnected");
    }
}

/* ---------------------------------------------------------- self-test --
 * hlmod_lobby_selftest (test mode only): invisible lobby with game tag
 * "half-life-test" -> list it back -> check metadata + version check ->
 * list with the real tag (must not contain it) -> leave -> private lobby ->
 * leave. Results as "selftest: PASS/FAIL ..." in hook.log. */

static void st_check(int ok, const char *what)
{
    if (ok) st.pass++; else st.fail++;
    hl_log("selftest: %s %s", ok ? "PASS" : "FAIL", what);
    hl_eng_print("[hlmod] selftest: %s %s\n", ok ? "PASS" : "FAIL", what);
}

static void selftest_created(u64 id, uint32_t res)
{
    if (st.step == 1) {
        st_check(res == 1 && id != 0, "invisible test lobby created");
        if (res != 1 || !id) { st.step = 0; return; }
        st.lobby = id;
        {
            char p[16];
            hl_proto_ours(p, sizeof p);
            set_data(id, "game", HLMOD_LOBBY_GAME_TEST);
            set_data(id, "proto", p);
        }
        set_data(id, "ver", HLMOD_VERSION);
        set_data(id, "name", "hlmod selftest");
        set_data(id, "map", "crossfire");
        set_data(id, "players", "1");
        set_data(id, "max", "4");
        set_data(id, "addr", "127.0.0.1:27015");
        st.step = 2; /* search after 2 s: the metadata has to reach the Steam backend first */
        st.search_at = GetTickCount() + 2000;
    } else if (st.step == 4) {
        st_check(res == 1 && id != 0, "private lobby created");
        if (!id) { st.step = 0; return; }
        st.lobby = id;
        st.step = 5; /* JoinLobby on it: checks the LobbyEnter_t call result (layout) */
        call_result(&cr_join, CB_LobbyEnter, 24, S.JoinLobby(S.mm, id), on_enter);
    }
}

static void selftest_enter(u64 id, uint32_t resp, int io)
{
    st_check(!io && id == st.lobby, "LobbyEnter call result for our own private lobby (lobby id matches)");
    hl_log("selftest: LobbyEnter response %u (1 = success)", resp);
    S.LeaveLobby(S.mm, st.lobby);
    st_check(1, "private lobby left");
    st.lobby = 0;
    st.step = 0;
    hl_log("selftest: done, %d passed, %d failed", st.pass, st.fail);
    hl_eng_print("[hlmod] selftest: done, %d passed, %d failed\n", st.pass, st.fail);
}

static void selftest_list(uint32_t n, int io)
{
    uint32_t i;
    int found = 0;
    for (i = 0; i < n; i++) if (S.GetLobbyByIndex(S.mm, (int)i) == st.lobby) found = 1;
    if (st.step == 2) {
        hl_lobby_meta m;
        st.search_at = 0;
        if (!found && ++st.tries < 4) { /* not visible yet: try again */
            hl_log("selftest: search %d returned %u lobbies, ours not (yet) among them; retrying", st.tries, n);
            st.search_at = GetTickCount() + 3000;
            return;
        }
        st_check(!io && found, "test lobby found by the filtered search (game=half-life-test, proto)");
        read_meta(st.lobby, &m);
        st_check(!strcmp(m.game, HLMOD_LOBBY_GAME_TEST) && !strcmp(m.ver, HLMOD_VERSION) && !strcmp(m.map, "crossfire") &&
                 m.max == 4 && !strcmp(m.addr, "127.0.0.1:27015"), "metadata read back");
        st_check(hl_lobby_check(&m, HLMOD_LOBBY_GAME_TEST, HLMOD_ENGINE_PROTO, HLMOD_NET_PROTO) == HL_LOBBY_OK,
                 "version check: same protocol -> ok");
        st_check(hl_lobby_check(&m, HLMOD_LOBBY_GAME_TEST, HLMOD_ENGINE_PROTO, HLMOD_NET_PROTO + 1) == HL_LOBBY_HOST_OLDER,
                 "version check: newer client -> blocked (host outdated)");
        st_check(!hl_lobby_listed(&m, HLMOD_LOBBY_GAME), "not listed under the real game tag");
        S.AddStringFilter(S.mm, "game", HLMOD_LOBBY_GAME, 0);
        S.AddDistanceFilter(S.mm, 3);
        st.step = 3;
        call_result(&cr_list, CB_LobbyMatchList, 4, S.RequestLobbyList(S.mm), on_list);
    } else if (st.step == 3) {
        st_check(!io && !found, "test lobby absent from a search for game=half-life");
        hl_log("selftest: (that search returned %u lobbies; not inspected)", n);
        S.LeaveLobby(S.mm, st.lobby);
        st_check(1, "invisible test lobby left");
        st.lobby = 0;
        st.step = 4;
        call_result(&cr_create, CB_LobbyCreated, 16, S.CreateLobby(S.mm, MP_LOBBY_PRIVATE, 2), on_created);
    }
}

/* ----------------------------------------------------------- commands -- */

static void cmd_list(void) { mp_refresh(); }
static void cmd_leave(void) { leave_lobby("command"); mp_set_status("Left the lobby."); }
static void cmd_invite(void) { mp_invite(); }

static void cmd_join(void)
{
    unsigned long long id;
    if (hl_eng_argc() < 2 || !hl_lobby_id_parse(hl_eng_argv(1), &id)) { hl_eng_print("usage: %s <lobby id>\n", hl_eng_argv(0)); return; }
    mp_join(id);
}

static int parse_type(const char *s)
{
    if (!s || !*s || !strcmp(s, "public")) return MP_LOBBY_PUBLIC;
    if (!strcmp(s, "friends")) return MP_LOBBY_FRIENDS;
    if (!strcmp(s, "invisible")) return MP_LOBBY_INVISIBLE;
    return MP_LOBBY_PRIVATE;
}

static void cmd_host(void)
{
    const char *map = hl_eng_argc() > 1 ? hl_eng_argv(1) : "crossfire";
    int max = hl_eng_argc() > 2 ? atoi(hl_eng_argv(2)) : 8;
    mp_host(map, max, parse_type(hl_eng_argc() > 3 ? hl_eng_argv(3) : "public"));
}

static void cmd_status(void)
{
    int i;
    hl_eng_print("hlmod mp: steam %s, lobby %llu (%s), tag '%s', %d listed\n", mp_steam_available() ? "on" : "off",
                 (unsigned long long)g_lobby, g_owner ? "host" : g_lobby ? "member" : "-", mp_game_tag(), g_list_n);
    for (i = 0; i < g_list_n; i++)
        hl_eng_print("  %d: %llu '%s' %s %d/%d v%s (%s) -> %s\n", i, (unsigned long long)g_list[i].id, g_list[i].meta.name,
                     g_list[i].meta.map, g_list[i].meta.players, g_list[i].meta.max, g_list[i].meta.ver, g_list[i].meta.proto,
                     hl_lobby_status_short(g_list[i].status));
}

static void cmd_selftest(void)
{
    if (!g_test) { hl_eng_print("hlmod_lobby_selftest only runs in test mode\n"); return; }
    if (!mp_steam_available()) { st_check(0, "Steam available"); return; }
    if (st.step) return;
    memset(&st, 0, sizeof st);
    st.step = 1;
    hl_log("selftest: start (steam id type %u)", (unsigned)(S.GetSteamID(S.us) >> 52 & 0xF));
    call_result(&cr_create, CB_LobbyCreated, 16, S.CreateLobby(S.mm, MP_LOBBY_INVISIBLE, 4), on_created);
}

void mp_steam_init(void)
{
    wchar_t v[8];
    static int done;
    if (done) return;
    done = 1;
    g_test = GetEnvironmentVariableW(L"HLMOD_TEST", v, 8) && v[0] == L'1';
    hl_eng_addcmd("hlmod_lobby_list", cmd_list);
    hl_eng_addcmd("hlmod_host", cmd_host);
    hl_eng_addcmd("hlmod_join", cmd_join);
    hl_eng_addcmd("connect_lobby", cmd_join);   /* Steam's "+connect_lobby <id>" launch option */
    hl_eng_addcmd("hlmod_leave", cmd_leave);
    hl_eng_addcmd("hlmod_invite", cmd_invite);
    hl_eng_addcmd("hlmod_mp_status", cmd_status);
    hl_eng_addcmd("hlmod_lobby_selftest", cmd_selftest);
    if (bind_steam()) {
        cb_joinreq.vt = &CB_VT;
        cb_joinreq.bytes = 16;
        cb_joinreq.fn = on_join_requested;
        S.RegisterCallback(&cb_joinreq, CB_GameLobbyJoinRequested);
    }
    hl_log("mp: steam %s, game tag '%s', proto 48.%d", S.ok ? "bound" : "not available", mp_game_tag(), HLMOD_NET_PROTO);
}

/* Test mode only: sample rows for the browser (screenshots of the incompatible
 * cases without anyone else's lobby). */
void mp_test_fake(void)
{
    static const struct { const char *name, *proto, *ver, *map, *addr; int pl, mx; } f[] = {
        { "Compatible game", "48.1", HLMOD_VERSION, "crossfire", "127.0.0.1:27015", 1, 8 },
        { "Newer mod", "48.2", "0.6.0", "stalkyard", "127.0.0.1:27016", 3, 16 },
        { "Older mod", "48.0", "0.4.0", "bounce", "127.0.0.1:27017", 2, 8 },
        { "Full game", "48.1", HLMOD_VERSION, "datacore", "127.0.0.1:27018", 4, 4 },
    };
    int i;
    if (!g_test) return;
    g_list_n = 0;
    for (i = 0; i < 4; i++) {
        mp_lobby *l = &g_list[g_list_n++];
        memset(l, 0, sizeof *l);
        l->id = 0x0186000000000000ULL + 1000 + (unsigned)i;
        snprintf(l->meta.game, sizeof l->meta.game, "%s", HLMOD_LOBBY_GAME_TEST);
        snprintf(l->meta.name, sizeof l->meta.name, "%s", f[i].name);
        snprintf(l->meta.proto, sizeof l->meta.proto, "%s", f[i].proto);
        snprintf(l->meta.ver, sizeof l->meta.ver, "%s", f[i].ver);
        snprintf(l->meta.map, sizeof l->meta.map, "%s", f[i].map);
        snprintf(l->meta.addr, sizeof l->meta.addr, "%s", f[i].addr);
        l->meta.players = f[i].pl;
        l->meta.max = f[i].mx;
        l->status = hl_lobby_check(&l->meta, HLMOD_LOBBY_GAME_TEST, HLMOD_ENGINE_PROTO, HLMOD_NET_PROTO);
    }
    mp_set_status("Test mode: %d sample lobbies (not real).", g_list_n);
}
