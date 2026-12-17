/* hlarc: read-only virtual filesystem that serves the vanilla Half-Life files
 * straight from the v3 repack exe (raw data + index + trailer, classic_format.h).
 * Virtual handles are real disk handles (opened on the repack exe) so CRT /
 * engine validation sees a genuine file; all operations on them are served
 * from the archive by the hooks in vfs.c. */
#ifndef HLMOD_VFSARC_H
#define HLMOD_VFSARC_H
#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int hlarc_init(const wchar_t *repack_exe, const wchar_t *root_dir);
int hlarc_active(void);

/* path is a full path (inside root_dir): 1 if the file is in the archive */
int hlarc_open(const wchar_t *full_path, HANDLE *out);
int hlarc_attr(const wchar_t *full_path, DWORD *attrs, uint64_t *size, FILETIME *mtime);
int hlarc_find_first(const wchar_t *full_pattern, WIN32_FIND_DATAW *out, HANDLE *out_handle);
int hlarc_is_find(HANDLE h);
int hlarc_find_next(HANDLE h, WIN32_FIND_DATAW *out);
int hlarc_find_close(HANDLE h);
int hlarc_is_handle(HANDLE h);
int hlarc_read(HANDLE h, void *buf, DWORD n, DWORD *got);
int hlarc_seek(HANDLE h, int64_t dist, DWORD method, int64_t *new_pos);
int hlarc_size(HANDLE h, uint64_t *size);
int hlarc_info(HANDLE h, BY_HANDLE_FILE_INFORMATION *info);
int hlarc_close(HANDLE h);
int hlarc_is_map(HANDLE h);
int hlarc_create_map(HANDLE h_file, HANDLE *out_map);
int hlarc_map_view(HANDLE h_map, uint64_t off, uint64_t bytes, void **out_ptr);
int hlarc_unmap(void *ptr);
/* copies an archive file to a real path on disk (for LoadLibrary of a DLL) */
int hlarc_materialize(const wchar_t *full_path, const wchar_t *dest_path);

#ifdef __cplusplus
}
#endif
#endif
