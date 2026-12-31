/* serverbrowser.dll asks two old Steam addresses for a server list, in threads of its own that block for about 21
 * seconds when nobody answers. For another video mode the game unloads the DLL and does not wait for them: they come
 * back in code that is gone and the game crashes, seconds after the switch.
 * So those two calls (name lookup, connect) run in a helper thread of ours, which stays loaded. The browser's thread
 * waits for the answer as before, or ends right there when its DLL is about to go. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "hlmod_common.h"
#include "hook.h"

#define MAX_THREADS 64

typedef struct {
    LONG refs;       /* the waiting thread and the helper: the last one frees it */
    HANDLE done;
    int is_connect;
    SOCKET s;
    struct sockaddr_storage to;
    int to_len;
    char name[256];
    int result, error;
    struct hostent he;
    char *aliases[1], *addrs[17];
    char addr[16][4];
} net_call;

static CRITICAL_SECTION g_cs;
static HANDLE g_closing;
static struct { HANDLE h; DWORD id; int net; } g_threads[MAX_THREADS];
static int g_n;
static HANDLE (WINAPI *o_CreateThread)(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE, LPVOID, DWORD, LPDWORD);
static int (WINAPI *o_connect)(SOCKET, const struct sockaddr *, int);
static struct hostent *(WINAPI *o_gethostbyname)(const char *);
static int (WINAPI *o_WSAGetLastError)(void);
static void (WINAPI *o_WSASetLastError)(int);

void hl_browser_init(void)
{
    InitializeCriticalSection(&g_cs);
    g_closing = CreateEventW(NULL, TRUE, FALSE, NULL);
}

static void drop_finished(void)
{
    int i, k = 0;
    for (i = 0; i < g_n; i++) {
        if (WaitForSingleObject(g_threads[i].h, 0) == WAIT_OBJECT_0) CloseHandle(g_threads[i].h);
        else g_threads[k++] = g_threads[i];
    }
    g_n = k;
}

static HANDLE WINAPI my_CreateThread(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, LPTHREAD_START_ROUTINE f, LPVOID p, DWORD fl, LPDWORD id)
{
    DWORD tid = 0;
    HANDLE copy, h = o_CreateThread(sa, stack, f, p, fl | CREATE_SUSPENDED, &tid);
    if (!h) return h;
    EnterCriticalSection(&g_cs);
    drop_finished();
    if (g_n < MAX_THREADS && DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        g_threads[g_n].h = copy;
        g_threads[g_n].net = 0;
        g_threads[g_n++].id = tid;
    }
    LeaveCriticalSection(&g_cs);
    if (id) *id = tid;
    if (!(fl & CREATE_SUSPENDED)) ResumeThread(h);
    return h;
}

/* Is this one of its own threads? It also has one that stays (sockets); the DLL ends that one itself. */
static int is_browser_thread(void)
{
    DWORD id = GetCurrentThreadId();
    int i, r = 0;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_n; i++) if (g_threads[i].id == id) r = g_threads[i].net = 1;
    LeaveCriticalSection(&g_cs);
    return r;
}

static void release_call(net_call *c)
{
    if (InterlockedDecrement(&c->refs)) return;
    CloseHandle(c->done);
    free(c);
}

static DWORD WINAPI helper(LPVOID arg)
{
    net_call *c = (net_call *)arg;
    if (c->is_connect) {
        c->result = o_connect(c->s, (struct sockaddr *)&c->to, c->to_len);
    } else {
        struct hostent *h = o_gethostbyname(c->name); /* belongs to this thread: copy it */
        int i;
        c->result = h && h->h_addrtype == AF_INET && h->h_length == 4;
        for (i = 0; c->result && i < 16 && h->h_addr_list[i]; i++) {
            memcpy(c->addr[i], h->h_addr_list[i], 4);
            c->addrs[i] = c->addr[i];
        }
    }
    c->error = o_WSAGetLastError();
    SetEvent(c->done);
    release_call(c);
    return 0;
}

/* 1 = done. 0 = no helper could be made. Does not come back when the DLL goes. */
static int run_call(net_call *c)
{
    HANDLE w[2], t;
    c->refs = 2;
    c->done = CreateEventW(NULL, TRUE, FALSE, NULL);
    t = c->done ? CreateThread(NULL, 0, helper, c, 0, NULL) : NULL;
    if (!t) {
        if (c->done) CloseHandle(c->done);
        free(c);
        return 0;
    }
    CloseHandle(t);
    w[0] = c->done;
    w[1] = g_closing;
    if (WaitForMultipleObjects(2, w, FALSE, INFINITE) == WAIT_OBJECT_0) return 1;
    release_call(c);
    ExitThread(0);
}

static int WINAPI my_connect(SOCKET s, const struct sockaddr *to, int len)
{
    net_call *c;
    int r;
    if (!to || len <= 0 || len > (int)sizeof c->to || !is_browser_thread() || !(c = (net_call *)calloc(1, sizeof *c)))
        return o_connect(s, to, len);
    c->is_connect = 1;
    c->s = s;
    memcpy(&c->to, to, (size_t)len);
    c->to_len = len;
    if (!run_call(c)) return o_connect(s, to, len);
    r = c->result;
    o_WSASetLastError(c->error);
    release_call(c);
    return r;
}

static struct hostent *WINAPI my_gethostbyname(const char *name)
{
    static __thread net_call *last; /* like the real one: valid until the next call of this thread */
    net_call *c;
    if (!name || strlen(name) >= sizeof c->name || !is_browser_thread() || !(c = (net_call *)calloc(1, sizeof *c)))
        return o_gethostbyname(name);
    strcpy(c->name, name);
    if (!run_call(c)) return o_gethostbyname(name);
    if (last) release_call(last);
    last = c;
    o_WSASetLastError(c->error);
    if (!c->result) return NULL;
    c->he.h_name = c->name;
    c->he.h_aliases = c->aliases;
    c->he.h_addrtype = AF_INET;
    c->he.h_length = 4;
    c->he.h_addr_list = c->addrs;
    return &c->he;
}

static int is_browser(HMODULE m)
{
    wchar_t n[MAX_PATH], *b;
    if (!m || !GetModuleFileNameW(m, n, MAX_PATH)) return 0;
    b = wcsrchr(n, L'\\');
    return _wcsicmp(b ? b + 1 : n, L"serverbrowser.dll") == 0;
}

int hl_browser_hook(HMODULE m)
{
    HMODULE ws;
    int n = 0;
    if (!g_closing || !is_browser(m) || !(ws = GetModuleHandleW(L"ws2_32.dll"))) return 0;
    o_CreateThread = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateThread");
    o_connect = (void *)GetProcAddress(ws, "connect");
    o_gethostbyname = (void *)GetProcAddress(ws, "gethostbyname");
    o_WSAGetLastError = (void *)GetProcAddress(ws, "WSAGetLastError");
    o_WSASetLastError = (void *)GetProcAddress(ws, "WSASetLastError");
    if (!o_CreateThread || !o_connect || !o_gethostbyname || !o_WSAGetLastError || !o_WSASetLastError) return 0;
    n += hl_iat_hook(m, "kernel32.dll", "CreateThread", (void *)my_CreateThread, NULL);
    /* these two are imported by number: 4 = connect, 52 = gethostbyname */
    n += hl_iat_hook(m, "wsock32.dll", MAKEINTRESOURCEA(4), (void *)my_connect, NULL);
    n += hl_iat_hook(m, "wsock32.dll", MAKEINTRESOURCEA(52), (void *)my_gethostbyname, NULL);
    return n;
}

/* How many of its threads that use the internet still run; stop = end them the hard way. */
static int busy_threads(int stop)
{
    int i, n = 0;
    EnterCriticalSection(&g_cs);
    drop_finished();
    for (i = 0; i < g_n; i++) {
        if (!g_threads[i].net) continue;
        n++;
        if (stop) TerminateThread(g_threads[i].h, 0);
    }
    LeaveCriticalSection(&g_cs);
    return n;
}

void hl_browser_unload(HMODULE m)
{
    DWORD t0 = GetTickCount();
    int left, had;
    if (!g_closing || !is_browser(m) || !(had = left = busy_threads(0))) return;
    SetEvent(g_closing);
    while (left && GetTickCount() - t0 < 2000) {
        Sleep(5);
        left = busy_threads(0);
    }
    if (left) busy_threads(1); /* as the DLL does with its own socket thread; anything is better than unloaded code */
    ResetEvent(g_closing);
    hl_log("server browser: %d waiting threads ended before the unload, %d stopped", had - left, left);
}
