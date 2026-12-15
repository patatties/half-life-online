/* Lobby browser (fase 5): one panel in the style of the game's own VGUI2
 * dialogs (server browser, Create Server): the classic Steam colours of
 * platform/resource/TrackerScheme.res, Tahoma, 3D borders, tabs, a list with
 * columns and buttons at the bottom right.
 *
 * Drawn by the hook with OpenGL on top of the frame (SDL_GL_SwapWindow), so
 * client.dll and GameUI.dll stay untouched. While the panel is open it takes
 * the mouse and keyboard messages of the game window (ui_wndproc); it closes
 * when the game takes the mouse back (playing).
 *
 * Opened from the main menu ("Steam Lobbies", GameMenu.res item
 * "engine hlmod_lobbies") or the console. Tabs: Internet (Steam lobbies) and
 * LAN (broadcast, also without Steam). Buttons: Host..., Invite Friends,
 * Refresh, Join, Close. Incompatible lobbies are greyed and joining one shows
 * why (versions of both sides). Test runs drive it with "hlmod_ui ..." commands
 * (never with real input). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_net.h"
#include "mp.h"
#include "version.h"

int hl_eng_addcmd(const char *name, void (*fn)(void));
int hl_gl_begin2d(int *w, int *h);
void hl_gl_end2d(void);
void mp_test_fake(void);

/* TrackerScheme colours */
typedef struct { unsigned char r, g, b, a; } col;
static const col C_TEXT = { 216, 222, 211, 255 }, C_BRIGHT = { 255, 255, 255, 255 }, C_DIM = { 160, 170, 149, 255 },
                 C_DISABLED = { 117, 128, 111, 255 }, C_CTRL = { 76, 88, 68, 255 }, C_CTRL_DARK = { 90, 106, 80, 255 },
                 C_LIST = { 62, 70, 55, 255 }, C_SEL = { 149, 136, 49, 255 }, C_BRD_BRIGHT = { 136, 145, 128, 255 },
                 C_BRD_DARK = { 40, 46, 34, 255 }, C_BLACK = { 0, 0, 0, 255 }, C_GOLD = { 196, 181, 80, 255 },
                 C_SHADE = { 0, 0, 0, 110 };

/* ------------------------------------------------------------ state -- */

static int g_open, g_tab, g_sel = -1, g_scroll, g_show_incompat = 1, g_host_panel;
static char g_msg[400];
static int g_mx = -1, g_my = -1, g_click, g_dbl, g_wheel;
static DWORD g_last_click;
static int g_test;

static char g_maps[64][32];
static int g_nmaps, g_map_i, g_max = 8, g_vis;

/* ----------------------------------------------------------- fonts --- */

static HGLRC g_ctx;
static int g_px;
static GLuint g_base[2];
static int g_cw[2][96], g_asc;
static double k = 1.0; /* scale: 1.0 at 720 lines */

static int S(double v) { int r = (int)(v * k + 0.5); return r < 1 && v > 0 ? 1 : r; }

static void make_fonts(int px)
{
    HDC dc = wglGetCurrentDC();
    int i, f;
    for (f = 0; f < 2; f++) {
        HFONT font = CreateFontW(-px, 0, 0, 0, f ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
        HGDIOBJ old;
        TEXTMETRICW tm;
        if (!font) continue;
        old = SelectObject(dc, font);
        if (g_base[f] && g_ctx == wglGetCurrentContext()) glDeleteLists(g_base[f], 96);
        g_base[f] = glGenLists(96);
        if (g_base[f] && !wglUseFontBitmapsA(dc, 32, 96, g_base[f])) g_base[f] = 0;
        if (!GetCharWidth32A(dc, 32, 127, g_cw[f])) for (i = 0; i < 96; i++) g_cw[f][i] = px / 2;
        if (!f && GetTextMetricsW(dc, &tm)) g_asc = tm.tmAscent;
        SelectObject(dc, old);
        DeleteObject(font);
    }
    g_ctx = wglGetCurrentContext();
    g_px = px;
}

static int text_w(const char *s, int bold)
{
    int w = 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        w += (c >= 32 && c < 128) ? g_cw[bold][c - 32] : g_cw[bold][0];
    }
    return w;
}

static void set_col(col c) { glColor4ub(c.r, c.g, c.b, c.a); }

static void text(int x, int y, const char *s, col c, int bold)
{
    if (!g_base[bold] || !*s) return;
    set_col(c);
    glRasterPos2i(x, y + g_asc);
    glListBase(g_base[bold] - 32);
    glCallLists((GLsizei)strlen(s), GL_UNSIGNED_BYTE, s);
}

/* Text cut to width with "..." */
static void text_clip(int x, int y, int maxw, const char *s, col c, int bold)
{
    char b[160];
    size_t n = strlen(s);
    if (n >= sizeof b) n = sizeof b - 1;
    memcpy(b, s, n);
    b[n] = 0;
    if (text_w(b, bold) <= maxw) { text(x, y, b, c, bold); return; }
    while (n > 0) {
        b[--n] = 0;
        if (n >= 3) { char t[160]; snprintf(t, sizeof t, "%s...", b); if (text_w(t, bold) <= maxw) { text(x, y, t, c, bold); return; } }
    }
}

/* Word-wrapped text; returns the height used. */
static int text_wrap(int x, int y, int maxw, const char *s, col c)
{
    char line[200];
    int lh = S(16), h = 0;
    while (*s) {
        size_t n = 0, last_space = 0;
        while (s[n] && s[n] != '\n' && n + 1 < sizeof line) {
            line[n] = s[n];
            line[n + 1] = 0;
            if (s[n] == ' ') last_space = n;
            if (text_w(line, 0) > maxw && last_space) { n = last_space; break; }
            n++;
        }
        memcpy(line, s, n);
        line[n] = 0;
        text(x, y + h, line, c, 0);
        h += lh;
        s += n;
        while (*s == ' ' || *s == '\n') s++;
    }
    return h;
}

/* ---------------------------------------------------------- drawing --- */

static void rect(int x, int y, int w, int h, col c)
{
    set_col(c);
    glBegin(GL_QUADS);
    glVertex2i(x, y); glVertex2i(x + w, y); glVertex2i(x + w, y + h); glVertex2i(x, y + h);
    glEnd();
}

/* 3D border: raised = bright top/left, dark bottom/right (sunken = swapped). */
static void border(int x, int y, int w, int h, int raised)
{
    int t = S(1);
    col a = raised ? C_BRD_BRIGHT : C_BRD_DARK, b = raised ? C_BRD_DARK : C_BRD_BRIGHT;
    rect(x, y, w, t, a);
    rect(x, y, t, h, a);
    rect(x, y + h - t, w, t, b);
    rect(x + w - t, y, t, h, b);
}

static int inside(int x, int y, int w, int h) { return g_mx >= x && g_mx < x + w && g_my >= y && g_my < y + h; }

static int button(int x, int y, int w, int h, const char *label, int enabled, int is_default)
{
    int hover = enabled && inside(x, y, w, h);
    int tw = text_w(label, 0);
    rect(x, y, w, h, C_CTRL);
    if (is_default) { border(x - S(1), y - S(1), w + S(2), h + S(2), 0); rect(x - S(1), y - S(1), w + S(2), S(1), C_BLACK); }
    border(x, y, w, h, 1);
    text(x + (w - tw) / 2, y + (h - g_px) / 2 - S(1), label, enabled ? (hover ? C_BRIGHT : C_TEXT) : C_DISABLED, 0);
    if (hover && g_click) { g_click = 0; return 1; }
    return 0;
}

static void checkbox(int x, int y, const char *label, int *v)
{
    int b = S(12), hover = inside(x, y, b + S(6) + text_w(label, 0), b);
    rect(x, y, b, b, C_LIST);
    border(x, y, b, b, 0);
    if (*v) text(x + S(2), y - S(2), "x", C_GOLD, 1);
    text(x + b + S(6), y + (b - g_px) / 2 - S(1), label, hover ? C_BRIGHT : C_TEXT, 0);
    if (hover && g_click) { g_click = 0; *v = !*v; }
}

/* ------------------------------------------------------------- maps --- */

static void load_maps(void)
{
    static const char *fallback[] = { "crossfire", "bounce", "datacore", "frenzy", "gasworks", "lambda_bunker", "rapidcore",
                                      "snark_pit", "stalkyard", "subtransit", "undertow", "boot_camp" };
    wchar_t p[MAX_PATH];
    FILE *f;
    char tok[64];
    size_t i;
    if (g_nmaps) return;
    _snwprintf(p, MAX_PATH, L"%ls\\valve\\mapcycle.txt", hl_eng_hldir()); /* read only */
    if ((f = _wfopen(p, L"r")) != NULL) {
        while (g_nmaps < 64 && fscanf(f, "%63s", tok) == 1) {
            int j, dup = 0;
            if (!hl_valid_map(tok)) continue;
            for (j = 0; j < g_nmaps; j++) if (!_stricmp(g_maps[j], tok)) dup = 1;
            if (!dup) snprintf(g_maps[g_nmaps++], 32, "%s", tok);
        }
        fclose(f);
    }
    for (i = 0; i < sizeof fallback / sizeof *fallback && g_nmaps < 64; i++) {
        int j, dup = 0;
        for (j = 0; j < g_nmaps; j++) if (!_stricmp(g_maps[j], fallback[i])) dup = 1;
        if (!dup) snprintf(g_maps[g_nmaps++], 32, "%s", fallback[i]);
    }
    hl_log("ui: %d multiplayer maps for Host", g_nmaps);
}

/* ------------------------------------------------------------- panel -- */

static void refresh(void)
{
    g_sel = -1;
    g_scroll = 0;
    if (g_tab == 0) mp_refresh(); else mp_lan_refresh();
}

void ui_toggle(int open)
{
    int o = open < 0 ? !g_open : open;
    if (o && !g_open) {
        g_host_panel = 0;
        g_msg[0] = 0;
        load_maps();
        if (g_tab == 0 && !mp_steam_available()) g_tab = 1;
        refresh();
        hl_log("ui: lobby browser opened");
    } else if (!o && g_open) {
        hl_log("ui: lobby browser closed");
    }
    g_open = o;
}

int ui_is_open(void) { return g_open; }

void ui_message(const char *t)
{
    snprintf(g_msg, sizeof g_msg, "%s", t);
    if (!g_open) ui_toggle(1);
    hl_log("ui: message: %s", t);
}

/* visible rows -> index into the Steam or LAN list */
static int rows(int *idx, int max)
{
    int n = 0, i;
    if (g_tab == 0) {
        for (i = 0; i < mp_count() && n < max; i++) {
            const mp_lobby *l = mp_get(i);
            int ok = l->status == HL_LOBBY_OK || l->status == HL_LOBBY_FULL || l->status == HL_LOBBY_NO_ADDR;
            if (ok || g_show_incompat) idx[n++] = i;
        }
    } else {
        for (i = 0; i < mp_lan_count() && n < max; i++) {
            if (mp_lan_get(i)->compatible || g_show_incompat) idx[n++] = i;
        }
    }
    return n;
}

static void join_selected(void)
{
    int idx[96], n = rows(idx, 96);
    if (g_sel < 0 || g_sel >= n) { mp_set_status("Select a game first."); return; }
    if (g_tab == 0) mp_join(mp_get(idx[g_sel])->id);
    else mp_lan_join(idx[g_sel]);
}

static void draw_list(int x, int y, int w, int h)
{
    static const char *hs[2][4] = { { "Name", "Players", "Map", "Version" }, { "Name", "Players", "Map", "Game" } };
    int cols[5] = { 0, (int)(w * 0.46), (int)(w * 0.58), (int)(w * 0.76), w };
    int rh = S(18), hh = S(20), idx[96], n, i, vis, pad = S(6);
    rect(x, y, w, h, C_LIST);
    border(x, y, w, h, 0);
    rect(x + S(1), y + S(1), w - S(2), hh, C_CTRL);
    for (i = 0; i < 4; i++) {
        text(x + cols[i] + pad, y + (hh - g_px) / 2, hs[g_tab][i], C_TEXT, 0);
        if (i) rect(x + cols[i], y + S(3), S(1), hh - S(6), C_BRD_DARK);
    }
    rect(x + S(1), y + hh, w - S(2), S(1), C_BRD_DARK);
    n = rows(idx, 96);
    vis = (h - hh - S(4)) / rh;
    if (g_wheel && inside(x, y, w, h)) { g_scroll -= g_wheel; g_wheel = 0; }
    if (g_scroll > n - vis) g_scroll = n - vis;
    if (g_scroll < 0) g_scroll = 0;
    if (g_sel >= n) g_sel = -1;
    if (!n) {
        const char *t = g_tab == 0 ? (!mp_steam_available() ? "Steam is not available. LAN games still work: see the LAN tab."
                                      : mp_busy() ? "Searching..." : "No lobbies found. Host one, or press Refresh.")
                                   : (mp_lan_busy() ? "Searching the LAN..." : "No servers found on the LAN. Press Refresh.");
        text(x + pad, y + hh + S(8), t, C_DIM, 0);
        return;
    }
    for (i = 0; i < vis && g_scroll + i < n; i++) {
        int r = g_scroll + i, ry = y + hh + S(2) + i * rh, ok;
        char c[4][96];
        col tc;
        if (g_tab == 0) {
            const mp_lobby *l = mp_get(idx[r]);
            ok = l->status == HL_LOBBY_OK || l->status == HL_LOBBY_NO_ADDR;
            snprintf(c[0], sizeof c[0], "%s", l->meta.name[0] ? l->meta.name : "(no name)");
            snprintf(c[1], sizeof c[1], "%d / %d", l->meta.players, l->meta.max);
            snprintf(c[2], sizeof c[2], "%s", l->meta.map);
            if (l->status == HL_LOBBY_OK) snprintf(c[3], sizeof c[3], "v%s", l->meta.ver);
            else snprintf(c[3], sizeof c[3], "v%s - %s", l->meta.ver[0] ? l->meta.ver : "?", hl_lobby_status_short(l->status));
        } else {
            const mp_lan_server *s = mp_lan_get(idx[r]);
            ok = s->compatible;
            snprintf(c[0], sizeof c[0], "%s%s", s->name, s->password ? " (password)" : "");
            snprintf(c[1], sizeof c[1], "%d / %d", s->players, s->max);
            snprintf(c[2], sizeof c[2], "%s", s->map);
            snprintf(c[3], sizeof c[3], "%s", s->compatible ? "mod" : s->folder);
        }
        if (inside(x, ry, w, rh) && g_click) {
            g_click = 0;
            if (g_sel == r && g_dbl) { g_dbl = 0; join_selected(); }
            g_sel = r;
        }
        if (r == g_sel) rect(x + S(2), ry, w - S(4), rh, C_SEL);
        tc = r == g_sel ? C_BRIGHT : ok ? C_TEXT : C_DISABLED;
        {
            int j;
            for (j = 0; j < 4; j++) text_clip(x + cols[j] + pad, ry + (rh - g_px) / 2, cols[j + 1] - cols[j] - 2 * pad, c[j], tc, 0);
        }
    }
    if (n > vis) { /* scroll hint */
        char t[32];
        snprintf(t, sizeof t, "%d-%d of %d", g_scroll + 1, g_scroll + vis < n ? g_scroll + vis : n, n);
        text(x + w - text_w(t, 0) - pad, y + h - S(16), t, C_DIM, 0);
    }
}

static void spin(int x, int y, int w, const char *label, const char *value, int *v, int lo, int hi)
{
    int bw = S(22), bh = S(20);
    text(x, y + (bh - g_px) / 2, label, C_TEXT, 0);
    x += (int)(w * 0.40);
    if (button(x, y, bw, bh, "<", 1, 0)) *v = *v <= lo ? hi : *v - 1;
    rect(x + bw + S(4), y, (int)(w * 0.40), bh, C_LIST);
    border(x + bw + S(4), y, (int)(w * 0.40), bh, 0);
    text_clip(x + bw + S(10), y + (bh - g_px) / 2, (int)(w * 0.40) - S(12), value, C_BRIGHT, 0);
    if (button(x + bw + S(8) + (int)(w * 0.40), y, bw, bh, ">", 1, 0)) *v = *v >= hi ? lo : *v + 1;
}

static void draw_host(int x, int y, int w, int h)
{
    static const char *vis[3] = { "Public (in the lobby list)", "Friends only", "Invite only" };
    char b[96];
    int line = S(30), yy = y + S(12), running = hl_eng_level()[0] && hl_eng_maxclients() > 1;
    rect(x, y, w, h, C_CTRL);
    border(x, y, w, h, 0);
    text(x + S(12), yy, "Host a Steam game", C_BRIGHT, 1);
    yy += line;
    if (running) {
        snprintf(b, sizeof b, "A multiplayer game is running (%d players max).", hl_eng_maxclients());
        text(x + S(12), yy, b, C_TEXT, 0);
        yy += line;
    } else {
        if (g_nmaps) spin(x + S(12), yy, w - S(24), "Map", g_maps[g_map_i], &g_map_i, 0, g_nmaps - 1);
        yy += line;
        snprintf(b, sizeof b, "%d", g_max);
        spin(x + S(12), yy, w - S(24), "Max. players", b, &g_max, 2, 32);
        yy += line;
    }
    spin(x + S(12), yy, w - S(24), "Who can join", vis[g_vis], &g_vis, 0, 2);
    yy += line + S(6);
    yy += text_wrap(x + S(12), yy, w - S(24),
                    running ? "Start opens a Steam lobby for this game."
                            : "Start runs a listen server on this map and opens a Steam lobby. Friends join through "
                              "Steam (no port forwarding); they need this mod too.", C_DIM);
    if (g_test) text_wrap(x + S(12), yy + S(4), w - S(24), "Test mode: the lobby is always invite only and stays on the LAN.", C_GOLD);
    if (button(x + w - S(196), y + h - S(34), S(90), S(24), "Start", 1, 1)) {
        int type = g_vis == 0 ? MP_LOBBY_PUBLIC : g_vis == 1 ? MP_LOBBY_FRIENDS : MP_LOBBY_PRIVATE;
        mp_host(g_nmaps ? g_maps[g_map_i] : "crossfire", g_max, type);
        g_host_panel = 0;
        g_tab = 0;
    }
    if (button(x + w - S(100), y + h - S(34), S(90), S(24), "Back", 1, 0)) g_host_panel = 0;
}

static void draw_message(int fx, int fy, int fw, int fh)
{
    int w = S(440), h = S(150), x = fx + (fw - w) / 2, y = fy + (fh - h) / 2;
    rect(fx, fy, fw, fh, C_SHADE);
    rect(x, y, w, h, C_CTRL);
    border(x, y, w, h, 1);
    text(x + S(10), y + S(6), "Steam Lobbies", C_BRIGHT, 1);
    text_wrap(x + S(14), y + S(34), w - S(28), g_msg, C_TEXT);
    if (button(x + w - S(100), y + h - S(34), S(90), S(24), "OK", 1, 1)) g_msg[0] = 0;
}

void ui_draw(void)
{
    int W, H, fw, fh, fx, fy, px, bw, bh, by, bx, lx, ly, lw, lh, msg_click;
    char t[160];
    if (!g_open) { g_click = g_dbl = g_wheel = 0; return; }
    if (hl_eng_mouse_active()) { ui_toggle(0); return; } /* back in the game */
    mp_lan_frame();
    if (!hl_gl_begin2d(&W, &H)) return;
    k = H / 720.0;
    if (k < 0.75) k = 0.75;
    if (k > 4) k = 4;
    px = S(13);
    if (wglGetCurrentContext() != g_ctx || px != g_px) make_fonts(px);
    fw = S(700); fh = S(450);
    if (fw > W - S(20)) fw = W - S(20);
    if (fh > H - S(20)) fh = H - S(20);
    fx = (W - fw) / 2; fy = (H - fh) / 2;

    /* frame + title bar */
    rect(fx, fy, fw, fh, C_CTRL);
    border(fx, fy, fw, fh, 1);
    text(fx + S(10), fy + S(7), "Steam Lobbies", C_BRIGHT, 1);
    snprintf(t, sizeof t, "mod v%s, protocol 48.%d", HLMOD_VERSION, HLMOD_NET_PROTO);
    text(fx + fw - text_w(t, 0) - S(36), fy + S(8), t, C_DIM, 0);
    if (!g_msg[0] && button(fx + fw - S(26), fy + S(6), S(18), S(18), "x", 1, 0)) { ui_toggle(0); hl_gl_end2d(); return; }

    /* tabs */
    {
        static const char *tabs[2] = { "Internet (Steam)", "LAN" };
        int tx = fx + S(10), ty = fy + S(32), th = S(22), i;
        for (i = 0; i < 2; i++) {
            int tw = text_w(tabs[i], 0) + S(24), sel = i == g_tab && !g_host_panel;
            rect(tx, ty + (sel ? 0 : S(2)), tw, th, sel ? C_CTRL : C_CTRL_DARK);
            border(tx, ty + (sel ? 0 : S(2)), tw, th + S(1), 1);
            text(tx + S(12), ty + (th - g_px) / 2, tabs[i], sel ? C_BRIGHT : C_TEXT, 0);
            if (!g_msg[0] && inside(tx, ty, tw, th) && g_click) { g_click = 0; g_host_panel = 0; if (g_tab != i) { g_tab = i; refresh(); } }
            tx += tw + S(2);
        }
    }

    lx = fx + S(10); ly = fy + S(56); lw = fw - S(20); lh = fh - S(56) - S(96);
    msg_click = g_click;
    if (g_msg[0]) g_click = 0; /* the message box is modal */
    if (g_host_panel) draw_host(lx, ly, lw, lh + S(28));
    else draw_list(lx, ly, lw, lh);

    if (!g_host_panel) {
        text_clip(lx, ly + lh + S(8), lw, mp_status_text(), C_DIM, 0);
        checkbox(lx, ly + lh + S(30), "Show incompatible versions", &g_show_incompat);
    }

    /* buttons, bottom right like the server browser */
    bw = S(104); bh = S(24); by = fy + fh - S(34); bx = fx + fw - S(10) - bw;
    if (!g_host_panel) {
        int sel_ok = g_sel >= 0;
        if (button(bx, by, bw, bh, "Close", 1, 0)) ui_toggle(0);
        bx -= bw + S(6);
        if (button(bx, by, bw, bh, "Join", sel_ok, 1) && sel_ok) join_selected();
        bx -= bw + S(6);
        if (button(bx, by, bw, bh, "Refresh", 1, 0)) refresh();
        bx -= bw + S(6);
        if (button(bx, by, bw, bh, "Invite Friends", g_tab == 0, 0)) mp_invite();
        bx -= bw + S(6);
        if (button(bx, by, bw, bh, "Host...", 1, 0)) { g_host_panel = 1; load_maps(); }
    }
    if (g_msg[0]) { g_click = msg_click; draw_message(fx, fy, fw, fh); }
    g_click = g_dbl = g_wheel = 0;
    hl_gl_end2d();
}

/* ---------------------------------------------------------- input ---- */

int ui_wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)w;
    if (!g_open) return 0;
    switch (msg) {
    case WM_MOUSEMOVE:
        g_mx = GET_X_LPARAM(lp); g_my = GET_Y_LPARAM(lp);
        return 1;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        g_mx = GET_X_LPARAM(lp); g_my = GET_Y_LPARAM(lp);
        g_click = 1;
        g_dbl = msg == WM_LBUTTONDBLCLK || GetTickCount() - g_last_click < 400;
        g_last_click = GetTickCount();
        return 1;
    case WM_LBUTTONUP: case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_MBUTTONDOWN: case WM_MBUTTONUP:
    case WM_XBUTTONDOWN: case WM_XBUTTONUP: case WM_CHAR: case WM_KEYUP: case WM_INPUT:
        return 1;
    case WM_MOUSEWHEEL:
        g_wheel += GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
        return 1;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) { if (g_msg[0]) g_msg[0] = 0; else if (g_host_panel) g_host_panel = 0; else ui_toggle(0); }
        else if (wp == VK_RETURN) { if (g_msg[0]) g_msg[0] = 0; else if (!g_host_panel) join_selected(); }
        else if (wp == VK_UP && g_sel > 0) g_sel--;
        else if (wp == VK_DOWN) g_sel++;
        else if (wp == VK_F5) refresh();
        return 1;
    }
    return 0;
}

/* --------------------------------------------- console / test hooks --- */

static void cmd_lobbies(void) { ui_toggle(-1); }

/* hlmod_ui open|close|tab steam|lan|refresh|select <n>|join|host|back|ok|fake|incompat 0|1
 * (also usable by players; "fake" only in test mode) */
static void cmd_ui(void)
{
    const char *a = hl_eng_argc() > 1 ? hl_eng_argv(1) : "";
    const char *b = hl_eng_argc() > 2 ? hl_eng_argv(2) : "";
    if (!strcmp(a, "open")) ui_toggle(1);
    else if (!strcmp(a, "close")) ui_toggle(0);
    else if (!strcmp(a, "tab")) { g_tab = !strcmp(b, "lan"); g_host_panel = 0; if (g_open) refresh(); }
    else if (!strcmp(a, "refresh")) refresh();
    else if (!strcmp(a, "select")) g_sel = atoi(b);
    else if (!strcmp(a, "join")) join_selected();
    else if (!strcmp(a, "host")) { if (!g_open) ui_toggle(1); g_host_panel = 1; load_maps(); }
    else if (!strcmp(a, "back")) g_host_panel = 0;
    else if (!strcmp(a, "ok")) g_msg[0] = 0;
    else if (!strcmp(a, "incompat")) g_show_incompat = atoi(b) != 0;
    else if (!strcmp(a, "fake") && g_test) { g_tab = 0; mp_test_fake(); }
    else { hl_eng_print("usage: hlmod_ui open|close|tab steam|lan|refresh|select <n>|join|host|back|ok|incompat 0|1\n"); return; }
    hl_log("ui: command '%s %s' (open %d, tab %d, sel %d, host panel %d, message '%s')", a, b, g_open, g_tab, g_sel, g_host_panel, g_msg);
}

void ui_init(void)
{
    wchar_t v[8];
    g_test = GetEnvironmentVariableW(L"HLMOD_TEST", v, 8) && v[0] == L'1';
    hl_eng_addcmd("hlmod_lobbies", cmd_lobbies);
    hl_eng_addcmd("hlmod_ui", cmd_ui);
}
