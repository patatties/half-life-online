/* Multiplayer layer inside hl.exe (fase 5): Steam lobbies (steam.c), LAN
 * discovery (lan.c), lobby browser (ui.c). Everything runs on the game's main
 * thread: console commands, the per-frame tick from SDL_GL_SwapWindow and the
 * window procedure. Steam callbacks arrive from SteamAPI_RunCallbacks, which
 * the engine calls every frame, also on the main thread. */
#ifndef HLMOD_MP_H
#define HLMOD_MP_H
#include <windows.h>
#include "hlmod_net.h"

/* ---- engine access (engine.c) ---- */
int hl_eng_ready(void);
void hl_eng_cmd(const char *cmd);           /* console command (ClientCmd) */
const char *hl_eng_level(void);             /* "" = no map loaded */
int hl_eng_argc(void);
const char *hl_eng_argv(int i);
void hl_eng_print(const char *fmt, ...);    /* to the game console */
float hl_eng_cvar(const char *name);
const char *hl_eng_cvar_str(const char *name);
int hl_eng_maxclients(void);
int hl_eng_players(void);                   /* players on the server we are on */
int hl_eng_mouse_active(void);              /* 1 = playing (mouse captured by the game) */
HWND hl_eng_hwnd(void);
int hl_eng_test(void);
const wchar_t *hl_eng_hldir(void);

/* ---- Steam lobbies (steam.c) ---- */
typedef struct {
    unsigned long long id;
    hl_lobby_meta meta;
    hl_lobby_status status;
} mp_lobby;

enum { MP_LOBBY_PRIVATE = 0, MP_LOBBY_FRIENDS = 1, MP_LOBBY_PUBLIC = 2, MP_LOBBY_INVISIBLE = 3 };

void mp_steam_init(void);                   /* registers console commands (after client.dll Initialize) */
void mp_steam_frame(void);                  /* once per frame */
int mp_steam_available(void);               /* steam_api bound and logged on */
const char *mp_game_tag(void);              /* "half-life" or, in test mode, "half-life-test" */
void mp_refresh(void);                      /* RequestLobbyList */
int mp_busy(void);                          /* a list/create/join request is pending */
int mp_count(void);
const mp_lobby *mp_get(int i);
void mp_join(unsigned long long id);        /* checks version, then connects */
void mp_host(const char *map, int maxplayers, int type);  /* start a server (if needed) + lobby */
void mp_invite(void);                       /* Steam overlay invite dialog */
unsigned long long mp_current_lobby(void);
int mp_hosting(void);
const char *mp_status_text(void);           /* last status line for the browser */
void mp_set_status(const char *fmt, ...);

/* ---- LAN (lan.c) ---- */
typedef struct {
    char addr[24];                          /* a.b.c.d:port */
    char name[64], map[32], folder[32];
    int players, max, protocol, password;
    int compatible;                         /* folder == hlmod and protocol 48 */
    DWORD ping;
} mp_lan_server;
void mp_lan_refresh(void);
void mp_lan_frame(void);
int mp_lan_busy(void);
int mp_lan_count(void);
const mp_lan_server *mp_lan_get(int i);
void mp_lan_join(int i);

/* ---- lobby browser (ui.c) ---- */
void ui_init(void);                         /* console commands of the panel */
void ui_toggle(int open);                   /* -1 = toggle */
int ui_is_open(void);
void ui_draw(void);                         /* in SDL_GL_SwapWindow, before the label */
/* Window messages; returns 1 if the panel used it (then SDL never sees it). */
int ui_wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp);
void ui_message(const char *text);          /* modal message in the panel (opens it) */

#endif
