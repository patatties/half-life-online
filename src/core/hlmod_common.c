#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <stdarg.h>
#include <stdio.h>
#include "hlmod_common.h"

static HANDLE g_log = INVALID_HANDLE_VALUE;
static int g_echo;
static CRITICAL_SECTION g_cs;
static int g_cs_init;

int hl_mygames_dir(wchar_t out[MAX_PATH], int test_mode)
{
    static const wchar_t *sub[] = { L"config", L"saves", L"logs", L"cache" };
    PWSTR docs = NULL;
    wchar_t p[MAX_PATH];
    size_t i;
    if (SHGetKnownFolderPath(&FOLDERID_Documents, 0, NULL, &docs) != S_OK) return 0;
    _snwprintf(p, MAX_PATH, L"%ls\\My Games", docs);
    CoTaskMemFree(docs);
    CreateDirectoryW(p, NULL);
    _snwprintf(out, MAX_PATH, L"%ls\\%ls", p, test_mode ? L"Half-Life-test" : L"Half-Life");
    CreateDirectoryW(out, NULL);
    for (i = 0; i < sizeof sub / sizeof *sub; i++) {
        _snwprintf(p, MAX_PATH, L"%ls\\%ls", out, sub[i]);
        CreateDirectoryW(p, NULL);
    }
    return 1;
}

void hl_log_open(const wchar_t *mygames, const wchar_t *name, int echo_stderr)
{
    wchar_t p[MAX_PATH];
    LARGE_INTEGER sz;
    if (!g_cs_init) { InitializeCriticalSection(&g_cs); g_cs_init = 1; }
    g_echo = echo_stderr;
    if (g_log != INVALID_HANDLE_VALUE || !mygames) return;
    _snwprintf(p, MAX_PATH, L"%ls\\logs\\%ls.log", mygames, name);
    g_log = CreateFileW(p, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_log != INVALID_HANDLE_VALUE && GetFileSizeEx(g_log, &sz) && sz.QuadPart > (1 << 20)) {
        CloseHandle(g_log);
        g_log = CreateFileW(p, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
}

void hl_log(const char *fmt, ...)
{
    char msg[1024], line[1200];
    SYSTEMTIME t;
    va_list ap;
    int n;
    DWORD w;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    GetLocalTime(&t);
    n = snprintf(line, sizeof line, "%04d-%02d-%02d %02d:%02d:%02d [%lu] %s\r\n", t.wYear, t.wMonth,
                 t.wDay, t.wHour, t.wMinute, t.wSecond, (unsigned long)GetCurrentProcessId(), msg);
    if (n < 0) return;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    if (g_cs_init) EnterCriticalSection(&g_cs);
    if (g_log != INVALID_HANDLE_VALUE) WriteFile(g_log, line, (DWORD)n, &w, NULL);
    if (g_echo) fprintf(stderr, "%s\n", msg);
    if (g_cs_init) LeaveCriticalSection(&g_cs);
}

void hl_log_close(void)
{
    if (g_log != INVALID_HANDLE_VALUE) CloseHandle(g_log);
    g_log = INVALID_HANDLE_VALUE;
}

const char *hl_u8(const wchar_t *w)
{
    static char ring[4][1100];
    static volatile LONG idx;
    char *b = ring[(unsigned)InterlockedIncrement(&idx) & 3];
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, b, 1100, NULL, NULL)) b[0] = 0;
    return b;
}
