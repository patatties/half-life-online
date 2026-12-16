/* Shared by launcher and hook: My Games location + file logging. */
#ifndef HLMOD_COMMON_H
#define HLMOD_COMMON_H
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Documents\My Games\Half-Life[-test] via SHGetKnownFolderPath(FOLDERID_Documents)
 * (never hard-coded; Documents is often redirected to OneDrive). Creates the
 * config\ saves\ logs\ cache\ subfolders. Returns 1 on success. */
int hl_mygames_dir(wchar_t out[MAX_PATH], int test_mode);

/* Opens <mygames>\logs\<name>.log for append (truncated when > 1 MiB).
 * echo_stderr also prints lines to stderr. Safe to call once per process. */
void hl_log_open(const wchar_t *mygames, const wchar_t *name, int echo_stderr);
void hl_log(const char *fmt, ...);
void hl_log_close(void);

/* UTF-16 -> UTF-8 into a static ring of buffers (for log formatting). */
const char *hl_u8(const wchar_t *w);

#ifdef __cplusplus
}
#endif
#endif
