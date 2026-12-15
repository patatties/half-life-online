/* LAN discovery for the lobby browser (fase 5), works without Steam.
 *
 * Like the engine's own LAN list: an A2S_INFO query ("Source Engine Query")
 * to the broadcast address and to 127.0.0.1 on UDP 27015-27020; servers
 * answer with name, map, game folder and player counts. A challenge reply
 * ('A') is answered once with the challenge appended. Replies are parsed by
 * hl_a2s_parse (core, unit-tested). Only servers with our game folder
 * ("hlmod") and engine protocol 48 can be joined; others are listed greyed
 * with the reason. The socket is non-blocking and polled once per frame. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_net.h"
#include "mp.h"

static SOCKET g_sock = INVALID_SOCKET;
static int g_wsa;
static DWORD g_sent_at;
static mp_lan_server g_srv[32];
static int g_n;

static void send_query(unsigned ip, unsigned short port, const unsigned char *challenge)
{
    unsigned char q[64];
    struct sockaddr_in a;
    size_t n = hl_a2s_request(q, sizeof q, challenge);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(ip);
    a.sin_port = htons(port);
    sendto(g_sock, (const char *)q, (int)n, 0, (struct sockaddr *)&a, sizeof a);
}

void mp_lan_refresh(void)
{
    BOOL yes = TRUE;
    u_long nb = 1;
    unsigned short p;
    if (!g_wsa) {
        WSADATA w;
        if (WSAStartup(MAKEWORD(2, 2), &w)) { mp_set_status("LAN search: no network (WSAStartup)."); return; }
        g_wsa = 1;
    }
    if (g_sock == INVALID_SOCKET) {
        struct sockaddr_in me;
        g_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (g_sock == INVALID_SOCKET) { mp_set_status("LAN search: no socket."); return; }
        setsockopt(g_sock, SOL_SOCKET, SO_BROADCAST, (const char *)&yes, sizeof yes);
        ioctlsocket(g_sock, FIONBIO, &nb);
        memset(&me, 0, sizeof me);
        me.sin_family = AF_INET; /* any port, any interface: only replies come back here */
        bind(g_sock, (struct sockaddr *)&me, sizeof me);
    }
    g_n = 0;
    for (p = 27015; p <= 27020; p++) {
        send_query(0xFFFFFFFFu, p, NULL);   /* 255.255.255.255 */
        send_query(0x7F000001u, p, NULL);   /* this PC (broadcast does not always loop back) */
    }
    g_sent_at = GetTickCount();
    hl_log("lan: A2S_INFO sent to broadcast + 127.0.0.1, ports 27015-27020");
    mp_set_status("Searching the LAN...");
}

int mp_lan_busy(void) { return g_sent_at && GetTickCount() - g_sent_at < 2000; }
int mp_lan_count(void) { return g_n; }
const mp_lan_server *mp_lan_get(int i) { return i >= 0 && i < g_n ? &g_srv[i] : NULL; }

static void add_reply(const struct sockaddr_in *from, const hl_a2s_info *in)
{
    mp_lan_server *s = NULL;
    char addr[24];
    unsigned ip = ntohl(from->sin_addr.s_addr);
    int i;
    snprintf(addr, sizeof addr, "%u.%u.%u.%u:%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255,
             (unsigned)ntohs(from->sin_port));
    for (i = 0; i < g_n; i++) if (!strcmp(g_srv[i].addr, addr)) s = &g_srv[i];
    if (!s) {
        /* the same server answers on 127.0.0.1 and on its LAN address: keep one */
        for (i = 0; i < g_n; i++)
            if (!strcmp(g_srv[i].name, in->name) && !strcmp(g_srv[i].map, in->map) &&
                !strcmp(strchr(g_srv[i].addr, ':'), strchr(addr, ':'))) return;
        if (g_n >= (int)(sizeof g_srv / sizeof *g_srv)) return;
        s = &g_srv[g_n++];
    }
    memset(s, 0, sizeof *s);
    strcpy(s->addr, addr);
    strcpy(s->name, in->name);
    strcpy(s->map, in->map);
    strcpy(s->folder, in->folder);
    s->players = in->players;
    s->max = in->max;
    s->protocol = in->protocol;
    s->password = in->password;
    s->ping = GetTickCount() - g_sent_at;
    s->compatible = !_stricmp(in->folder, HLMOD_GAMEDIR) && in->protocol == HLMOD_ENGINE_PROTO;
    hl_log("lan: %s '%s' %s folder '%s' %d/%d proto %d (%s)", addr, in->name, in->map, in->folder, in->players, in->max,
           in->protocol, s->compatible ? "joinable" : "other game/protocol");
}

void mp_lan_frame(void)
{
    unsigned char buf[1400];
    int i;
    if (g_sock == INVALID_SOCKET) return;
    for (i = 0; i < 64; i++) {
        struct sockaddr_in from;
        int fl = sizeof from, n;
        hl_a2s_info in;
        n = recvfrom(g_sock, (char *)buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0) break;
        if (!hl_a2s_parse(buf, (size_t)n, &in)) continue;
        if (in.kind == 'A') { send_query(ntohl(from.sin_addr.s_addr), ntohs(from.sin_port), in.challenge); continue; }
        add_reply(&from, &in);
    }
    if (g_sent_at && GetTickCount() - g_sent_at > 2000) {
        g_sent_at = 0;
        mp_set_status("%d LAN server%s found.", g_n, g_n == 1 ? "" : "s");
    }
}

void mp_lan_join(int i)
{
    char c[48], msg[256];
    const mp_lan_server *s = mp_lan_get(i);
    if (!s) return;
    if (!s->compatible) {
        if (s->protocol != HLMOD_ENGINE_PROTO)
            snprintf(msg, sizeof msg, "Cannot join: this server uses network protocol %d; Half-Life on Steam uses %d.",
                     s->protocol, HLMOD_ENGINE_PROTO);
        else
            snprintf(msg, sizeof msg, "Cannot join: this server runs '%s', not the mod. Start Half-Life from Steam to play on it; "
                     "the mod only joins mod servers.", s->folder);
        ui_message(msg);
        return;
    }
    if (!hl_addr_parse(s->addr, NULL, NULL)) return;
    snprintf(c, sizeof c, "connect %s", s->addr);
    mp_set_status("Connecting to %s (%s)...", s->name, s->addr);
    hl_eng_cmd(c);
}
