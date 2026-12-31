#ifndef HLMOD_UPDATER_H
#define HLMOD_UPDATER_H
#include <windows.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HLU_UPTODATE,  /* checked, nothing newer */
    HLU_OFFLINE,   /* GitHub unreachable / no usable answer: just start */
    HLU_APPLIED,   /* new release installed; caller must restart itself */
    HLU_FAILED     /* newer release found but not installed (bad hash, I/O) */
} hlu_result;

/* Checks patatties/half-life-online releases/latest and, if newer than
 * HLMOD_VERSION, downloads, verifies (SHA-256 vs checksums.txt) and installs
 * it into modroot (existing files -> *.old). Never throws; offline = OFFLINE.
 * mygames: Documents\My Games\Half-Life (downloads go to cache\update\). */
hlu_result hl_update_run(const wchar_t *modroot, const wchar_t *mygames);

/* Deletes leftover *.old files under modroot from a previous update. */
void hl_update_cleanup_old(const wchar_t *modroot);

/* Shared with the repack stub (src/repack/stub.c). */
/* GET url (WinHTTP). A server gets 3 s for every step and budget_ms for the whole answer. Returns the HTTP status, 0 on
 * a network failure; on 200 *out is a malloc'd NUL-terminated body of *outlen bytes (at most maxlen). */
int hl_http_get(const char *url8, int budget_ms, int accept_json, size_t maxlen,
                unsigned char **out, size_t *outlen);
void hl_mkdirs(const wchar_t *dir);
/* Deletes a directory tree we created; never follows reparse points. */
void hl_rmtree(const wchar_t *dir);
/* Extracts a zip with the Windows tar.exe (bsdtar). 1 on success. */
int hl_extract_zip(const wchar_t *zip, const wchar_t *dest);

/* updates.cpp: the signed list on our own address first, GitHub second.
 * The newest release as GitHub's API gives it (malloc'd). cache: <mygames>\\cache; api: where GitHub is asked. */
int hl_update_feed(const wchar_t *cache, const char *api, char **json);
/* A file of that release by its address at GitHub, malloc'd and NUL-terminated. */
int hl_update_file(const char *url, int budget_ms, size_t maxlen, unsigned char **out, size_t *outlen);
/* 1 = hl_update_feed made this address from the signed list. */
int hl_update_knows(const char *url);
#ifdef __cplusplus
}
#endif

#endif
