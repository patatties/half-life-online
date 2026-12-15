/* hlmod_hook.dll: engine-side features (fase 2).
 *
 * Installed only in hw.dll (IAT hooks):
 *  - kernel32!GetProcAddress: when the engine links client.dll ("Initialize",
 *    "HUD_Redraw", "IN_ActivateMouse", "IN_DeactivateMouse", or the "F" table),
 *    we hand out small wrappers. Initialize gives us the engine function table
 *    (cl_enginefunc_t, HLSDK engine/APIProxy.h); client.dll itself is not changed.
 *  - SDL2!SDL_CreateWindow: subclass the game window (WM_CLOSE fix, below) and
 *    log size + DPI awareness.
 *  - SDL2!SDL_GL_SwapWindow: once per frame: the version label, the test
 *    script and the measurement log.
 *  - opengl32!glOrtho: HUD scaling (only while HUD_Redraw runs).
 *
 * HUD scaling: the client gets a virtual screen of (w/s, h/s) from
 * GetScreenInfo and draws in it; during HUD_Redraw the 2D projection is
 * stretched by s and SPR_EnableScissor is scaled back to real pixels. So the
 * 640-sprites are drawn s times larger (integer factor, stays sharp).
 *
 * WM_CLOSE fix: closing the window with a map loaded made the process die in
 * GameOverlayRenderer.dll (abort -> __fastfail, 0xC0000409); the console
 * command "quit" shuts down cleanly. So WM_CLOSE becomes "quit".
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "hook.h"
#include "mp.h"
#include "version.h"

/* ---- engine function table: indices from HLSDK engine/APIProxy.h (cl_enginefunc_t) ---- */
enum {
    EF_SPR_EnableScissor = 8, EF_GetScreenInfo = 12, EF_GetCvarFloat = 15, EF_GetCvarString = 16, EF_AddCommand = 17,
    EF_ClientCmd = 20, EF_GetPlayerInfo = 21, EF_ConsolePrint = 30, EF_GetMaxClients = 36, EF_Cmd_Argc = 38,
    EF_Cmd_Argv = 39, EF_GetLocalPlayer = 51, EF_GetClientTime = 54, EF_GetGameDirectory = 71, EF_GetLevelName = 74,
    EF_COUNT_MIN = 75
};
/* cldll_func_t (the "F" export) */
enum { CF_Initialize = 0, CF_HudRedraw = 3, CF_IN_Activate = 9, CF_IN_Deactivate = 10 };

typedef struct { int iSize, iWidth, iHeight, iFlags, iCharHeight; short charWidths[256]; } SCREENINFO;

/* Mirror of the HLSDK entity_state_t / cl_entity_t head (common/entity_state.h,
 * common/cl_entity.h), only to find curstate.origin/velocity of the local player. */
typedef struct {
    int entityType, number; float msg_time; int messagenum;
    float origin[3], angles[3];
    int modelindex, sequence; float frame; int colormap; short skin, solid; int effects; float scale;
    unsigned char eflags; int rendermode, renderamt; unsigned char rendercolor[3]; int renderfx, movetype;
    float animtime, framerate; int body; unsigned char controller[4], blending[4];
    float velocity[3], mins[3], maxs[3];
    int aiment, owner; float friction, gravity; int team, playerclass, health, spectator, weaponmodel, gaitsequence;
    float basevelocity[3]; int usehull, oldbuttons, onground, iStepLeft; float flFallVelocity, fov; int weaponanim;
    float startpos[3], endpos[3], impacttime, starttime;
    int iuser1, iuser2, iuser3, iuser4; float fuser1, fuser2, fuser3, fuser4;
    float vuser1[3], vuser2[3], vuser3[3], vuser4[3];
} es_mirror;
typedef struct { int index, player; es_mirror baseline, prevstate, curstate; } ent_head_mirror;

static void **g_ef;                         /* engine function table (cl_enginefunc_t) */
static int (*o_Initialize)(void *, int);
static int (*o_HUD_Redraw)(float, int);
static void (*o_IN_Activate)(void);
static void (*o_IN_Deactivate)(void);
static void (*o_F)(void *);
static int (*o_GetScreenInfo)(SCREENINFO *);
static void (*o_SPR_EnableScissor)(int, int, int, int);
static FARPROC (WINAPI *o_GetProcAddress)(HMODULE, LPCSTR);
static void *(__cdecl *o_SDL_CreateWindow)(const char *, int, int, int, int, unsigned);
static void (__cdecl *o_SDL_GL_SwapWindow)(void *);
static void (APIENTRY *o_glOrtho)(GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble);

static int g_test, g_hud_cfg, g_label_mode, g_closefix = 1;
static volatile LONG g_hud_s = 1;           /* active HUD factor */
static int g_in_hud, g_mouse_active, g_quit_sent;
static HMODULE g_client;
static HWND g_hwnd;
static WNDPROC g_old_proc;
static wchar_t g_mygames[MAX_PATH];

static const char *ef_level(void)
{
    const char *(*f)(void) = g_ef ? (const char *(*)(void))g_ef[EF_GetLevelName] : NULL;
    const char *s = f ? f() : NULL;
    return s ? s : "";
}
static void ef_cmd(const char *c)
{
    char b[512];
    int (*f)(char *) = g_ef ? (int (*)(char *))g_ef[EF_ClientCmd] : NULL;
    if (!f) return;
    snprintf(b, sizeof b, "%s\n", c);
    f(b);
}

/* ---- engine access for the lobby layer (mp.h) ---- */
static wchar_t g_hldir_e[MAX_PATH];
int hl_eng_ready(void) { return g_ef != NULL; }
void hl_eng_cmd(const char *c) { ef_cmd(c); }
const char *hl_eng_level(void) { return ef_level(); }
int hl_eng_test(void) { return g_test; }
HWND hl_eng_hwnd(void) { return g_hwnd; }
int hl_eng_mouse_active(void) { return g_mouse_active && ef_level()[0]; }
const wchar_t *hl_eng_hldir(void) { return g_hldir_e; }
int hl_eng_addcmd(const char *name, void (*fn)(void))
{
    int (*f)(char *, void (*)(void)) = g_ef ? (int (*)(char *, void (*)(void)))g_ef[EF_AddCommand] : NULL;
    if (!f) return 0;
    hl_log("engine: console command '%s' added", name);
    return f((char *)name, fn);
}
int hl_eng_argc(void) { int (*f)(void) = g_ef ? (int (*)(void))g_ef[EF_Cmd_Argc] : NULL; return f ? f() : 0; }
const char *hl_eng_argv(int i)
{
    char *(*f)(int) = g_ef ? (char *(*)(int))g_ef[EF_Cmd_Argv] : NULL;
    const char *s = f ? f(i) : NULL;
    return s ? s : "";
}
void hl_eng_print(const char *fmt, ...)
{
    char b[1024];
    va_list a;
    void (*f)(const char *) = g_ef ? (void (*)(const char *))g_ef[EF_ConsolePrint] : NULL;
    if (!f) return;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    f(b);
}
float hl_eng_cvar(const char *n) { float (*f)(char *) = g_ef ? (float (*)(char *))g_ef[EF_GetCvarFloat] : NULL; return f ? f((char *)n) : 0.f; }
const char *hl_eng_cvar_str(const char *n)
{
    char *(*f)(char *) = g_ef ? (char *(*)(char *))g_ef[EF_GetCvarString] : NULL;
    const char *s = f ? f((char *)n) : NULL;
    return s ? s : "";
}
int hl_eng_maxclients(void) { int (*f)(void) = g_ef ? (int (*)(void))g_ef[EF_GetMaxClients] : NULL; return f && ef_level()[0] ? f() : 0; }
/* hud_player_info_t (HLSDK cdll_int.h) starts with the name pointer; the engine
 * fills ~40 bytes, the buffer is bigger. */
int hl_eng_players(void)
{
    void (*f)(int, void *) = g_ef ? (void (*)(int, void *))g_ef[EF_GetPlayerInfo] : NULL;
    int i, n = 0, max = hl_eng_maxclients();
    if (!f || max < 1) return 0;
    for (i = 1; i <= max && i <= 64; i++) {
        union { char *name; unsigned char raw[128]; } info;
        memset(&info, 0, sizeof info);
        f(i, &info);
        if (info.name && info.name[0]) n++;
    }
    return n;
}

/* ---------------------------------------------------------- HUD scale -- */

static int real_size(int *w, int *h)
{
    GLint vp[4] = { 0, 0, 0, 0 };
    glGetIntegerv(GL_VIEWPORT, vp);
    if (vp[2] <= 0 || vp[3] <= 0) return 0;
    *w = vp[2];
    *h = vp[3];
    return 1;
}

static int pick_scale(int real_w, int real_h)
{
    int s = g_hud_cfg > 0 ? g_hud_cfg : hl_hud_scale_auto(real_w, real_h);
    while (s > 1 && real_h / s < 240) s--; /* keep at least 240 virtual lines */
    return s;
}

static int my_GetScreenInfo(SCREENINFO *si)
{
    int r = o_GetScreenInfo(si);
    LONG s;
    if (r && si && si->iWidth > 0 && si->iHeight > 0) {
        s = pick_scale(si->iWidth, si->iHeight);
        if (s != g_hud_s) {
            hl_log("hud: %dx%d, HUD scale %ld (virtual %dx%d)", si->iWidth, si->iHeight, (long)s, si->iWidth / (int)s, si->iHeight / (int)s);
            InterlockedExchange(&g_hud_s, s);
        }
        if (s > 1) { si->iWidth /= s; si->iHeight /= s; }
    }
    return r;
}

static void my_SPR_EnableScissor(int x, int y, int w, int h)
{
    int s = (int)g_hud_s;
    o_SPR_EnableScissor(x * s, y * s, w * s, h * s);
}

static void APIENTRY my_glOrtho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
    int s = (int)g_hud_s;
    if (g_in_hud && s > 1) { r = l + (r - l) / s; b = t + (b - t) / s; }
    o_glOrtho(l, r, b, t, n, f);
}

static int my_HUD_Redraw(float time, int intermission)
{
    int s = (int)g_hud_s, w, h, r;
    if (s <= 1 || !real_size(&w, &h)) return o_HUD_Redraw(time, intermission);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    o_glOrtho(0, w / s, h / s, 0, -99999, 99999); /* what the engine's 2D pass uses, scaled */
    glMatrixMode(GL_MODELVIEW);
    g_in_hud = 1;
    r = o_HUD_Redraw(time, intermission);
    g_in_hud = 0;
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    return r;
}

static void my_IN_Activate(void) { g_mouse_active = 1; o_IN_Activate(); }
static void my_IN_Deactivate(void) { g_mouse_active = 0; o_IN_Deactivate(); }

/* Patches one slot of an engine/client table (may be read-only data). */
static void patch_slot(void **slot, void *v)
{
    DWORD old;
    if (VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) {
        *slot = v;
        VirtualProtect(slot, sizeof *slot, old, &old);
    }
}

static int in_module(void *p, const char *name)
{
    HMODULE m = NULL;
    char f[MAX_PATH];
    const char *b;
    if (!p || !GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)p, &m))
        return 0;
    if (!GetModuleFileNameA(m, f, MAX_PATH)) return 0;
    b = strrchr(f, '\\');
    return _stricmp(b ? b + 1 : f, name) == 0;
}

static int my_Initialize(void *ef, int version)
{
    void **t = (void **)ef;
    int i, ok = 1, r;
    /* sanity: every slot we use must point into hw.dll */
    for (i = 0; i < EF_COUNT_MIN && ok; i++)
        if (i == EF_SPR_EnableScissor || i == EF_GetScreenInfo || i == EF_ClientCmd || i == EF_GetLevelName ||
            i == EF_GetLocalPlayer || i == EF_GetClientTime || i == EF_GetGameDirectory || i == EF_GetCvarFloat ||
            i == EF_GetCvarString || i == EF_AddCommand || i == EF_GetPlayerInfo || i == EF_ConsolePrint ||
            i == EF_GetMaxClients || i == EF_Cmd_Argc || i == EF_Cmd_Argv)
            ok = in_module(t[i], "hw.dll");
    if (!ok) {
        hl_log("engine: cl_enginefunc_t (version %d) has an unexpected layout; engine features off", version);
    } else {
        g_ef = t;
        hl_log("engine: client interface version %d, game dir '%s', fps_max %.0f", version,
               ((const char *(*)(void))t[EF_GetGameDirectory])(), ((float (*)(char *))t[EF_GetCvarFloat])("fps_max"));
        if (g_hud_cfg != 1) {
            o_GetScreenInfo = t[EF_GetScreenInfo];
            o_SPR_EnableScissor = t[EF_SPR_EnableScissor];
            patch_slot(&t[EF_GetScreenInfo], (void *)my_GetScreenInfo);
            patch_slot(&t[EF_SPR_EnableScissor], (void *)my_SPR_EnableScissor);
        }
    }
    r = o_Initialize(ef, version);
    if (g_ef) { /* fase 5: console commands of the lobby layer (before +commands of the command line run) */
        mp_steam_init();
        ui_init();
    }
    return r;
}

static void my_F(void *pv)
{
    void **t = (void **)pv;
    o_F(pv);
    if (!t) return;
    if (t[CF_Initialize] && t[CF_Initialize] != (void *)my_Initialize) { o_Initialize = t[CF_Initialize]; t[CF_Initialize] = (void *)my_Initialize; }
    if (t[CF_HudRedraw] && t[CF_HudRedraw] != (void *)my_HUD_Redraw) { o_HUD_Redraw = t[CF_HudRedraw]; t[CF_HudRedraw] = (void *)my_HUD_Redraw; }
    if (t[CF_IN_Activate] && t[CF_IN_Activate] != (void *)my_IN_Activate) { o_IN_Activate = t[CF_IN_Activate]; t[CF_IN_Activate] = (void *)my_IN_Activate; }
    if (t[CF_IN_Deactivate] && t[CF_IN_Deactivate] != (void *)my_IN_Deactivate) { o_IN_Deactivate = t[CF_IN_Deactivate]; t[CF_IN_Deactivate] = (void *)my_IN_Deactivate; }
    hl_log("engine: client.dll linked via F()");
}

static int is_client(HMODULE h)
{
    char f[MAX_PATH];
    size_t n;
    if (!h) return 0;
    if (h == g_client) return 1;
    if (!GetModuleFileNameA(h, f, MAX_PATH)) return 0;
    n = strlen(f);
    if (n > 19 && !_stricmp(f + n - 19, "\\cl_dlls\\client.dll")) { g_client = h; return 1; }
    return 0;
}

static FARPROC WINAPI my_GetProcAddress(HMODULE h, LPCSTR name)
{
    FARPROC r = o_GetProcAddress(h, name);
    if (!r || ((ULONG_PTR)name >> 16) == 0 || !is_client(h)) return r;
#define WRAP(nm, orig, mine) if (!strcmp(name, nm)) { if ((void *)r != (void *)mine) orig = (void *)r; return (FARPROC)(void *)mine; }
    WRAP("Initialize", o_Initialize, my_Initialize)
    WRAP("HUD_Redraw", o_HUD_Redraw, my_HUD_Redraw)
    WRAP("IN_ActivateMouse", o_IN_Activate, my_IN_Activate)
    WRAP("IN_DeactivateMouse", o_IN_Deactivate, my_IN_Deactivate)
    WRAP("F", o_F, my_F)
#undef WRAP
    return r;
}

/* ---------------------------------------------------- window + close -- */

static LRESULT CALLBACK game_wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    static DWORD sent_at;
    if (ui_wndproc(w, msg, wp, lp)) return 0; /* lobby browser open: it gets mouse + keyboard */
    /* a second close more than 5 s after "quit" (engine stuck) goes to SDL as usual */
    if (msg == WM_CLOSE && g_closefix && g_ef && !(g_quit_sent && GetTickCount() - sent_at > 5000)) {
        if (!g_quit_sent) {
            g_quit_sent = 1;
            sent_at = GetTickCount();
            hl_log("close: WM_CLOSE -> console \"quit\" (map '%s')", ef_level());
            ef_cmd("quit");
        }
        return 0;
    }
    return CallWindowProcW(g_old_proc, w, msg, wp, lp);
}

static BOOL CALLBACK find_sdl(HWND w, LPARAM lp)
{
    wchar_t cls[32];
    if (GetClassNameW(w, cls, 32) && !wcscmp(cls, L"SDL_app")) { *(HWND *)lp = w; return FALSE; }
    return TRUE;
}

static void *__cdecl my_SDL_CreateWindow(const char *title, int x, int y, int w, int h, unsigned flags)
{
    void *win = o_SDL_CreateWindow(title, x, y, w, h, flags);
    HWND hw = NULL;
    RECT rc;
    int aw = -1;
    if (!win) return win;
    EnumThreadWindows(GetCurrentThreadId(), find_sdl, (LPARAM)&hw);
    if (hw && hw != g_hwnd) {
        DPI_AWARENESS_CONTEXT (WINAPI *gwc)(HWND) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetWindowDpiAwarenessContext");
        DPI_AWARENESS (WINAPI *gac)(DPI_AWARENESS_CONTEXT) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetAwarenessFromDpiAwarenessContext");
        UINT (WINAPI *gdw)(HWND) = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
        g_hwnd = hw;
        if (gwc && gac) aw = (int)gac(gwc(hw));
        GetClientRect(hw, &rc);
        hl_log("window: %dx%d requested (flags 0x%x), client %ldx%ld, DPI awareness %d (2 = per monitor), dpi %u",
               w, h, flags, rc.right, rc.bottom, aw, gdw ? gdw(hw) : 0);
        g_old_proc = (WNDPROC)SetWindowLongPtrW(hw, GWLP_WNDPROC, (LONG_PTR)game_wndproc);
        if (!g_old_proc) hl_log("window: subclassing failed (%lu); WM_CLOSE fix and lobby browser input off", GetLastError());
    }
    return win;
}

/* ------------------------------------------------------ version label -- */

typedef void (APIENTRY *PFN_UseProgram)(GLuint);
typedef void (APIENTRY *PFN_BindFramebuffer)(GLenum, GLuint);
static PFN_UseProgram p_UseProgram;
static PFN_BindFramebuffer p_BindFramebuffer;
static HGLRC g_font_ctx;
static GLuint g_font_base;
static int g_font_px, g_label_w;
static const char LABEL[] = HLMOD_MENU_LABEL;

static int label_visible(void)
{
    if (g_label_mode == 2) return 0;      /* off */
    if (g_label_mode == 1) return 1;      /* always */
    if (!g_ef) return 1;
    return !ef_level()[0] || !g_mouse_active; /* main menu, or menu/console over the game */
}

/* 2D drawing on top of the frame in window pixels (origin top left), all GL
 * state saved; used by the label and the lobby browser. 0 = nothing to draw on. */
static GLint g_saved_prog, g_saved_fbo;
int hl_gl_begin2d(int *pw, int *ph)
{
    RECT rc;
    int w, h;
    if (!wglGetCurrentContext() || !g_hwnd || !GetClientRect(g_hwnd, &rc)) return 0;
    w = rc.right;
    h = rc.bottom;
    if (w < 64 || h < 64) return 0;
    if (!p_UseProgram) p_UseProgram = (PFN_UseProgram)(void *)wglGetProcAddress("glUseProgram");
    if (!p_BindFramebuffer) p_BindFramebuffer = (PFN_BindFramebuffer)(void *)wglGetProcAddress("glBindFramebuffer");
    g_saved_prog = g_saved_fbo = 0;
    if (p_UseProgram) { glGetIntegerv(0x8B8D /* GL_CURRENT_PROGRAM */, &g_saved_prog); p_UseProgram(0); }
    if (p_BindFramebuffer) { glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &g_saved_fbo); if (g_saved_fbo) p_BindFramebuffer(0x8CA9, 0); }
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glPushClientAttrib(GL_CLIENT_ALL_ATTRIB_BITS);
    glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity();
    o_glOrtho ? o_glOrtho(0, w, h, 0, -1, 1) : glOrtho(0, w, h, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
    glViewport(0, 0, w, h);
    glDisable(GL_TEXTURE_2D); glDisable(GL_DEPTH_TEST); glDisable(GL_ALPHA_TEST); glDisable(GL_FOG);
    glDisable(GL_LIGHTING); glDisable(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE); glDisable(GL_STENCIL_TEST);
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDrawBuffer(GL_BACK);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    *pw = w;
    *ph = h;
    return 1;
}

void hl_gl_end2d(void)
{
    glMatrixMode(GL_MODELVIEW); glPopMatrix();
    glMatrixMode(GL_PROJECTION); glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopClientAttrib();
    glPopAttrib();
    if (g_saved_fbo && p_BindFramebuffer) p_BindFramebuffer(0x8CA9, (GLuint)g_saved_fbo);
    if (g_saved_prog && p_UseProgram) p_UseProgram((GLuint)g_saved_prog);
}

static void draw_label(void)
{
    HGLRC ctx = wglGetCurrentContext();
    HDC dc = wglGetCurrentDC();
    int w, h, px, x, y;
    if (!ctx || !dc || !hl_gl_begin2d(&w, &h)) return;
    px = h / 60;
    if (px < 11) px = 11;
    if (ctx != g_font_ctx || px != g_font_px) {
        HFONT f = CreateFontW(-px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
        HGDIOBJ old;
        SIZE sz;
        if (!f) { hl_gl_end2d(); return; }
        old = SelectObject(dc, f);
        if (g_font_base && g_font_ctx == ctx) glDeleteLists(g_font_base, 96);
        g_font_base = glGenLists(96);
        if (!g_font_base || !wglUseFontBitmapsA(dc, 32, 96, g_font_base)) {
            hl_log("label: wglUseFontBitmaps failed (%lu)", GetLastError());
            g_font_base = 0;
        }
        g_label_w = GetTextExtentPoint32A(dc, LABEL, (int)strlen(LABEL), &sz) ? sz.cx : (int)strlen(LABEL) * px / 2;
        SelectObject(dc, old);
        DeleteObject(f);
        g_font_ctx = ctx;
        g_font_px = px;
        if (g_font_base) hl_log("label: '%s', %d px Tahoma, %d px wide", LABEL, px, g_label_w);
    }
    if (g_font_base) {
        glListBase(g_font_base - 32);
        x = w - g_label_w - px / 2 - 2;
        y = h - (px / 2 + 2); /* baseline, origin top left */
        glColor4f(0.f, 0.f, 0.f, 0.6f);
        glRasterPos2i(x + 1, y + 1);
        glCallLists((GLsizei)strlen(LABEL), GL_UNSIGNED_BYTE, LABEL);
        glColor4f(0.85f, 0.85f, 0.80f, 0.75f);
        glRasterPos2i(x, y);
        glCallLists((GLsizei)strlen(LABEL), GL_UNSIGNED_BYTE, LABEL);
    }
    hl_gl_end2d();
}

/* ------------------------------------------- test script + measuring -- */

typedef struct { int level; double t; char cmd[200]; int done; } script_cmd;
static script_cmd *g_script;
static int g_script_n;
static LARGE_INTEGER g_qpf, g_t0, g_tlevel;
static int g_have_level;
static unsigned long g_frames;
static FILE *g_measure;

static double secs_since(LARGE_INTEGER a)
{
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return (double)(n.QuadPart - a.QuadPart) / (double)g_qpf.QuadPart;
}

static void load_script(void)
{
    wchar_t p[MAX_PATH];
    FILE *f;
    char line[256];
    if (!GetEnvironmentVariableW(L"HLMOD_TEST_SCRIPT", p, MAX_PATH)) return;
    f = _wfopen(p, L"r");
    if (!f) { hl_log("script: cannot open %s", hl_u8(p)); return; }
    while (fgets(line, sizeof line, f)) {
        script_cmd c;
        memset(&c, 0, sizeof c);
        if (!hl_script_line(line, &c.level, &c.t, c.cmd, sizeof c.cmd)) continue;
        script_cmd *n = realloc(g_script, (g_script_n + 1) * sizeof *g_script);
        if (!n) break;
        g_script = n;
        g_script[g_script_n++] = c;
    }
    fclose(f);
    hl_log("script: %d commands from %s", g_script_n, hl_u8(p));
}

static void measure_sample(double now)
{
    char *ent;
    float ct;
    es_mirror *cs;
    if (!g_measure || !g_ef) return;
    ent = ((char *(*)(void))g_ef[EF_GetLocalPlayer])();
    ct = ((float (*)(void))g_ef[EF_GetClientTime])();
    if (!ent) return;
    cs = (es_mirror *)(ent + offsetof(ent_head_mirror, curstate));
    fprintf(g_measure, "%.5f,%lu,%.5f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.4f\n", now, g_frames, ct,
            cs->origin[0], cs->origin[1], cs->origin[2], cs->velocity[0], cs->velocity[1], cs->velocity[2],
            cs->msg_time);
}

/* Internal script commands: "hlmod_measure <name>" starts logs\measure-<name>.csv,
 * "hlmod_measure off" stops it, "hlmod_log <text>" writes to hook.log. */
static int internal_cmd(const char *c, double now)
{
    if (!strncmp(c, "hlmod_measure ", 14)) {
        const char *n = c + 14;
        if (g_measure) { fclose(g_measure); g_measure = NULL; }
        if (strcmp(n, "off") != 0) {
            wchar_t p[MAX_PATH];
            _snwprintf(p, MAX_PATH, L"%ls\\logs\\measure-%hs.csv", g_mygames, n);
            g_measure = _wfopen(p, L"w");
            if (g_measure) fprintf(g_measure, "wall,frame,clienttime,x,y,z,vx,vy,vz,msgtime\n");
            hl_log("measure: %s -> %s", n, g_measure ? hl_u8(p) : "(cannot open)");
        } else {
            hl_log("measure: off");
        }
        return 1;
    }
    if (!strncmp(c, "hlmod_log ", 10)) { hl_log("script @%.2f s: %s (map '%s', frame %lu)", now, c + 10, ef_level(), g_frames); return 1; }
    return 0;
}

static void run_script(void)
{
    double now = secs_since(g_t0), lv;
    int i;
    if (!g_have_level && g_ef && ef_level()[0]) { g_have_level = 1; QueryPerformanceCounter(&g_tlevel); hl_log("script: map '%s' loaded at %.2f s (fps_max %.0f, fps_override %.0f, gl_vsync %.0f)", ef_level(), now,
                                                                    ((float (*)(char *))g_ef[EF_GetCvarFloat])("fps_max"), ((float (*)(char *))g_ef[EF_GetCvarFloat])("fps_override"),
                                                                    ((float (*)(char *))g_ef[EF_GetCvarFloat])("gl_vsync")); }
    lv = g_have_level ? secs_since(g_tlevel) : -1;
    for (i = 0; i < g_script_n; i++) {
        script_cmd *c = &g_script[i];
        if (c->done) continue;
        if (c->level ? (lv < 0 || lv < c->t) : now < c->t) continue;
        if (!g_ef && strncmp(c->cmd, "hlmod_", 6) != 0) continue; /* wait for the engine interface */
        c->done = 1;
        if (!internal_cmd(c->cmd, now)) ef_cmd(c->cmd);
    }
    if (g_measure) measure_sample(now);
}

static void __cdecl my_SDL_GL_SwapWindow(void *win)
{
    if (!g_frames) { QueryPerformanceFrequency(&g_qpf); QueryPerformanceCounter(&g_t0); }
    g_frames++;
    if (g_test) run_script();
    if (g_ef) { mp_steam_frame(); ui_draw(); }
    if (label_visible()) draw_label();
    o_SDL_GL_SwapWindow(win);
}

/* ------------------------------------------------------------ install -- */

void hl_engine_init(int test, const wchar_t *mygames)
{
    wchar_t v[32];
    g_test = test;
    if (mygames) wcsncpy(g_mygames, mygames, MAX_PATH - 1);
    if (!GetEnvironmentVariableW(L"HLMOD_HL_DIR", g_hldir_e, MAX_PATH)) g_hldir_e[0] = 0;
    if (GetEnvironmentVariableW(L"HLMOD_HUD_SCALE", v, 32)) g_hud_cfg = _wtoi(v);
    if (GetEnvironmentVariableW(L"HLMOD_LABEL", v, 32)) g_label_mode = !wcscmp(v, L"always") ? 1 : !wcscmp(v, L"off") ? 2 : 0;
    if (GetEnvironmentVariableW(L"HLMOD_NO_CLOSEFIX", v, 32) && v[0] == L'1') g_closefix = 0;
    o_GetProcAddress = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetProcAddress");
    if (test) load_script();
    hl_log("engine: hud_scale %d (0 = auto), label %s, close fix %s", g_hud_cfg,
           g_label_mode == 1 ? "always" : g_label_mode == 2 ? "off" : "menu", g_closefix ? "on" : "off");
}

int hl_engine_hook_module(HMODULE m)
{
    wchar_t f[MAX_PATH];
    const wchar_t *b;
    int n = 0;
    HMODULE sdl = GetModuleHandleW(L"SDL2.dll"), gl = GetModuleHandleW(L"opengl32.dll");
    if (!GetModuleFileNameW(m, f, MAX_PATH)) return 0;
    b = wcsrchr(f, L'\\');
    if (_wcsicmp(b ? b + 1 : f, L"hw.dll") != 0) return 0;
    if (sdl) {
        o_SDL_CreateWindow = (void *)GetProcAddress(sdl, "SDL_CreateWindow");
        o_SDL_GL_SwapWindow = (void *)GetProcAddress(sdl, "SDL_GL_SwapWindow");
    }
    if (gl) o_glOrtho = (void *)GetProcAddress(gl, "glOrtho");
    n += hl_iat_hook(m, "kernel32.dll", "GetProcAddress", (void *)my_GetProcAddress, NULL);
    if (o_SDL_CreateWindow) n += hl_iat_hook(m, "SDL2.dll", "SDL_CreateWindow", (void *)my_SDL_CreateWindow, NULL);
    if (o_SDL_GL_SwapWindow) n += hl_iat_hook(m, "SDL2.dll", "SDL_GL_SwapWindow", (void *)my_SDL_GL_SwapWindow, NULL);
    if (o_glOrtho) n += hl_iat_hook(m, "opengl32.dll", "glOrtho", (void *)my_glOrtho, NULL);
    hl_log("engine: hw.dll hooked (%d slots; SDL %s, opengl32 %s)", n, sdl ? "yes" : "no", gl ? "yes" : "no");
    return n;
}
