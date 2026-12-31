/* Self-update from GitHub Releases (AGENTS.md section 6).
 *
 * Trust model: integrity only. checksums.txt comes from the same release as
 * the zip, so it protects against corrupt/partial downloads and a tampered
 * asset CDN, not against a compromised release. Downloads are limited to
 * https://github.com/patatties/half-life-online/releases/download/.
 * The zip is extracted with the Windows built-in tar.exe (bsdtar), into a
 * staging dir; only files found there are installed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "updater.h"
#include "version.h"

#define HL_W2(x) L##x
#define WIDEN(x) HL_W2(x)

#define STEP_TIMEOUT_MS 3000      /* resolve, connect, send, receive: each */
#define API_TIMEOUT_MS 5000       /* a whole answer */
#define DL_TIMEOUT_MS  120000
#define MAX_API_BYTES  (1 << 20)
#define MAX_ZIP_BYTES  (256 << 20)

static const char *k_repo_path = "/repos/patatties/half-life-online/releases/latest";
static const char *k_dl_prefix = "https://github.com/patatties/half-life-online/releases/download/";

/* ------------------------------------------------------------ http --- */

/* Returns HTTP status, or 0 on network failure. *out is malloc'd. */
int hl_http_get(const char *url8, int budget_ms, int accept_json, size_t maxlen,
                    unsigned char **out, size_t *outlen)
{
    wchar_t url[1024], host[256], path[1024];
    URL_COMPONENTS uc;
    HINTERNET s = NULL, c = NULL, r = NULL;
    int status = 0;
    size_t cap = 0, len = 0;
    unsigned char *buf = NULL;
    DWORD sz, got, t0 = GetTickCount();

    *out = NULL;
    *outlen = 0;
    if (!MultiByteToWideChar(CP_UTF8, 0, url8, -1, url, 1024)) return 0;
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;  uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) return 0;

    s = WinHttpOpen(L"hlmod-updater/" WIDEN(HLMOD_VERSION), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) goto done;
    WinHttpSetTimeouts(s, STEP_TIMEOUT_MS, STEP_TIMEOUT_MS, STEP_TIMEOUT_MS, STEP_TIMEOUT_MS);
    c = WinHttpConnect(s, host, uc.nPort, 0);
    if (!c) goto done;
    r = WinHttpOpenRequest(c, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                           uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!r) goto done;
    if (accept_json)
        WinHttpAddRequestHeaders(r, L"Accept: application/vnd.github+json", (DWORD)-1L,
                                 WINHTTP_ADDREQ_FLAG_ADD);
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(r, NULL))
        goto done;
    {
        DWORD st = 0;
        sz = sizeof st;
        if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &st, &sz, WINHTTP_NO_HEADER_INDEX))
            goto done;
        status = (int)st;
    }
    if (status != 200) goto done;
    for (;;) {
        {
            unsigned char tmp[16384];
            DWORD there = 0;
            if (GetTickCount() - t0 > (DWORD)budget_ms) { status = 0; break; }
            /* only what is there: a read of a full buffer waits for all of it, and a server that sends a byte now and
             * then would get past the budget */
            if (!WinHttpQueryDataAvailable(r, &there)) { status = 0; break; }
            got = 0;
            if (there && !WinHttpReadData(r, tmp, there < sizeof tmp ? there : sizeof tmp, &got)) { status = 0; break; }
            if (got == 0) break;
            if (len + got + 1 > maxlen) { status = 0; break; }
            if (len + got + 1 > cap) {
                size_t nc = cap ? cap * 2 : 65536;
                unsigned char *nb;
                while (nc < len + got + 1) nc *= 2;
                nb = (unsigned char *)realloc(buf, nc);
                if (!nb) { status = 0; break; }
                buf = nb; cap = nc;
            }
            memcpy(buf + len, tmp, got);
            len += got;
        }
    }
    if (status == 200 && buf) { buf[len] = 0; *out = buf; *outlen = len; buf = NULL; }
    else if (status == 200) status = 0;
done:
    if (status != 200) hl_log("update: http %s -> status %d, winerror %lu", url8, status, GetLastError());
    free(buf);
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return status;
}

/* ----------------------------------------------------------- files --- */

static int write_file(const wchar_t *path, const void *data, size_t len)
{
    DWORD w;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    int ok;
    if (f == INVALID_HANDLE_VALUE) return 0;
    ok = WriteFile(f, data, (DWORD)len, &w, NULL) && w == len;
    CloseHandle(f);
    return ok;
}

void hl_mkdirs(const wchar_t *dir)
{
    wchar_t t[MAX_PATH];
    wchar_t *p;
    wcsncpy(t, dir, MAX_PATH - 1);
    t[MAX_PATH - 1] = 0;
    for (p = t + 3; *p; p++)
        if (*p == L'\\') { *p = 0; CreateDirectoryW(t, NULL); *p = L'\\'; }
    CreateDirectoryW(t, NULL);
}

/* Recursively deletes a directory we created (staging). */
void hl_rmtree(const wchar_t *dir)
{
    wchar_t pat[MAX_PATH], p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    _snwprintf(pat, MAX_PATH, L"%ls\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue; /* never follow links */
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) hl_rmtree(p);
            else { SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL); DeleteFileW(p); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

void hl_update_cleanup_old(const wchar_t *dir)
{
    wchar_t pat[MAX_PATH], p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    _snwprintf(pat, MAX_PATH, L"%ls\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        size_t n = wcslen(fd.cFileName);
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) hl_update_cleanup_old(p);
        else if (n > 4 && !_wcsicmp(fd.cFileName + n - 4, L".old")) {
            if (DeleteFileW(p)) hl_log("update: removed %s", hl_u8(p));
            else hl_log("update: could not remove %s yet (in use)", hl_u8(p));
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

/* --------------------------------------------------------- install --- */

#define MAX_APPLIED 4096
static wchar_t (*g_applied)[MAX_PATH];
static int g_applied_n;

static int apply_tree(const wchar_t *stage, const wchar_t *rel, const wchar_t *modroot)
{
    wchar_t pat[MAX_PATH], src[MAX_PATH], relp[MAX_PATH], dst[MAX_PATH], old[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int ok = 1;
    _snwprintf(pat, MAX_PATH, L"%ls%ls%ls\\*", stage, rel[0] ? L"\\" : L"", rel);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 1;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (wcsstr(fd.cFileName, L"..") || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            hl_log("update: refusing suspicious entry %s", hl_u8(fd.cFileName));
            ok = 0;
            break;
        }
        _snwprintf(relp, MAX_PATH, L"%ls%ls%ls", rel, rel[0] ? L"\\" : L"", fd.cFileName);
        _snwprintf(src, MAX_PATH, L"%ls\\%ls", stage, relp);
        _snwprintf(dst, MAX_PATH, L"%ls\\%ls", modroot, relp);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            hl_mkdirs(dst);
            if (!apply_tree(stage, relp, modroot)) { ok = 0; break; }
            continue;
        }
        if (g_applied_n >= MAX_APPLIED) { ok = 0; break; }
        _snwprintf(old, MAX_PATH, L"%ls.old", dst);
        if (GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES) {
            DeleteFileW(old);
            if (!MoveFileW(dst, old)) { hl_log("update: cannot rename %s (%lu)", hl_u8(dst), GetLastError()); ok = 0; break; }
        }
        if (!MoveFileExW(src, dst, MOVEFILE_COPY_ALLOWED)) {
            hl_log("update: cannot install %s (%lu)", hl_u8(dst), GetLastError());
            if (GetFileAttributesW(old) != INVALID_FILE_ATTRIBUTES) MoveFileW(old, dst);
            ok = 0;
            break;
        }
        wcscpy(g_applied[g_applied_n++], dst);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

static void rollback(void)
{
    wchar_t old[MAX_PATH];
    int i;
    for (i = g_applied_n - 1; i >= 0; i--) {
        _snwprintf(old, MAX_PATH, L"%ls.old", g_applied[i]);
        DeleteFileW(g_applied[i]);
        if (GetFileAttributesW(old) != INVALID_FILE_ATTRIBUTES) MoveFileW(old, g_applied[i]);
    }
    hl_log("update: rolled back %d file(s)", g_applied_n);
}

int hl_extract_zip(const wchar_t *zip, const wchar_t *dest)
{
    wchar_t sys[MAX_PATH], cmd[2 * MAX_PATH + 64];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    GetSystemDirectoryW(sys, MAX_PATH);
    _snwprintf(cmd, sizeof cmd / sizeof *cmd, L"\"%ls\\tar.exe\" -xf \"%ls\" -C \"%ls\"", sys, zip, dest);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return 0;
    WaitForSingleObject(pi.hProcess, 120000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

/* ------------------------------------------------------------ main --- */

static int url_allowed(const char *url, const char *test_base)
{
    if (test_base) return strncmp(url, test_base, strlen(test_base)) == 0;
    return strncmp(url, k_dl_prefix, strlen(k_dl_prefix)) == 0;
}

hlu_result hl_update_run(const wchar_t *modroot, const wchar_t *mygames)
{
    char api[300], *test_base = NULL, envbuf[256];
    unsigned char *body = NULL, *sums = NULL, *zip = NULL;
    size_t blen, slen, zlen;
    hl_release rel;
    hl_semver cur, latest;
    char want[65], got[65];
    wchar_t dir[MAX_PATH], stage[MAX_PATH], zpath[MAX_PATH];
    wchar_t wname[160];
    hlu_result res = HLU_OFFLINE;
    int st;

    /* Test override: only a local http server is accepted, and only in a dev
     * build (build.ps1 without -Release); release builds always use GitHub. */
#ifdef HLMOD_DEV_HOOKS
    if (GetEnvironmentVariableA("HLMOD_UPDATE_API", envbuf, sizeof envbuf) > 0 && envbuf[0]) {
        if (strncmp(envbuf, "http://127.0.0.1:", 17) == 0 || strncmp(envbuf, "http://localhost:", 17) == 0) {
            test_base = envbuf;
            hl_log("update: TEST api override %s", envbuf);
        } else {
            hl_log("update: ignoring HLMOD_UPDATE_API (only http://127.0.0.1:/localhost: allowed)");
        }
    }
#else
    if (GetEnvironmentVariableA("HLMOD_UPDATE_API", envbuf, sizeof envbuf) > 0 && envbuf[0])
        hl_log("update: ignoring HLMOD_UPDATE_API (test hook is dev-only; release build always uses GitHub)");
#endif
    snprintf(api, sizeof api, "%s%s", test_base ? test_base : "https://api.github.com", k_repo_path);

    if (!hl_semver_parse(HLMOD_VERSION, &cur)) { hl_log("update: bad built-in version"); return HLU_FAILED; }
    st = hl_http_get(api, API_TIMEOUT_MS, 1, MAX_API_BYTES, &body, &blen);
    if (st != 200) {
        hl_log("update: no answer from release API (%s) - starting with the current version",
               st ? "HTTP error" : "offline");
        return HLU_OFFLINE;
    }
    if (!hl_release_parse((const char *)body, &rel) || !hl_semver_parse(rel.tag, &latest)) {
        hl_log("update: latest release has no usable tag/zip/checksums.txt");
        free(body);
        return HLU_OFFLINE;
    }
    free(body);
    if (hl_semver_compare(&latest, &cur) <= 0) {
        hl_log("update: up to date (current %s, latest %s)", HLMOD_VERSION_FULL, rel.tag);
        return HLU_UPTODATE;
    }
    hl_log("update: newer release %s found (current %s)", rel.tag, HLMOD_VERSION_FULL);
    if (!url_allowed(rel.zip_url, test_base) || !url_allowed(rel.sums_url, test_base)) {
        hl_log("update: asset URL outside the allowed prefix, refusing");
        return HLU_FAILED;
    }

    if (hl_http_get(rel.sums_url, API_TIMEOUT_MS * 3, 0, MAX_API_BYTES, &sums, &slen) != 200 ||
        !hl_checksums_find((const char *)sums, rel.zip_name, want)) {
        hl_log("update: checksums.txt missing or has no entry for %s, refusing", rel.zip_name);
        free(sums);
        return HLU_FAILED;
    }
    free(sums);
    if (hl_http_get(rel.zip_url, DL_TIMEOUT_MS, 0, MAX_ZIP_BYTES, &zip, &zlen) != 200) {
        hl_log("update: download of %s failed", rel.zip_name);
        return HLU_OFFLINE;
    }
    if (!hl_sha256_hex(zip, zlen, got) || strcmp(got, want) != 0) {
        hl_log("update: SHA-256 mismatch for %s (expected %s, got %s) - NOT installing", rel.zip_name, want, got);
        free(zip);
        return HLU_FAILED;
    }
    hl_log("update: SHA-256 ok for %s (%s)", rel.zip_name, got);

    _snwprintf(dir, MAX_PATH, L"%ls\\cache\\update", mygames);
    _snwprintf(stage, MAX_PATH, L"%ls\\staging", dir);
    MultiByteToWideChar(CP_UTF8, 0, rel.zip_name, -1, wname, 160);
    _snwprintf(zpath, MAX_PATH, L"%ls\\%ls", dir, wname);
    hl_rmtree(stage);
    hl_mkdirs(stage);
    if (!write_file(zpath, zip, zlen)) { hl_log("update: cannot write %s", hl_u8(zpath)); free(zip); return HLU_FAILED; }
    free(zip);
    if (!hl_extract_zip(zpath, stage)) { hl_log("update: extracting %s failed", rel.zip_name); hl_rmtree(stage); return HLU_FAILED; }

    g_applied = (wchar_t(*)[MAX_PATH])calloc(MAX_APPLIED, sizeof *g_applied);
    if (!g_applied) return HLU_FAILED;
    g_applied_n = 0;
    if (apply_tree(stage, L"", modroot)) {
        hl_log("update: installed %s (%d file(s)); restarting", rel.tag, g_applied_n);
        res = HLU_APPLIED;
    } else {
        rollback();
        res = HLU_FAILED;
    }
    free(g_applied);
    g_applied = NULL;
    hl_rmtree(stage);
    DeleteFileW(zpath);
    return res;
}
