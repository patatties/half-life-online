#ifndef HLMOD_UPDATER_H
#define HLMOD_UPDATER_H
#include <windows.h>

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

#endif
