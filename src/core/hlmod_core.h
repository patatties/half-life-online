/* hlmod_core: pure helpers (no network, no game needed) shared by launcher,
 * hook and tests. Everything here is unit-tested in tests/test_core.c. */
#ifndef HLMOD_CORE_H
#define HLMOD_CORE_H

#include <stddef.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- semver (MAJOR.MINOR.PATCH[-pre][+build], optional leading 'v') ---- */
typedef struct {
    int major, minor, patch;
    char pre[64]; /* pre-release identifiers, empty = release */
} hl_semver;

/* Returns 1 on success, 0 if s is not valid semver. */
int hl_semver_parse(const char *s, hl_semver *out);
/* <0, 0, >0 per semver 2.0.0 precedence (build metadata ignored). */
int hl_semver_compare(const hl_semver *a, const hl_semver *b);

/* ---- checksums.txt ("<64 hex>  <name>" or "<64 hex> *<name>") ---- */
/* Returns 1 and fills hex (lowercase, NUL-terminated) if name is listed. */
int hl_checksums_find(const char *text, const char *name, char hex[65]);

/* ---- SHA-256 via Windows CNG (BCrypt) ---- */
/* hex = lowercase hex digest. Return 1 on success. */
int hl_sha256_hex(const void *data, size_t len, char hex[65]);
int hl_sha256_file_hex(const wchar_t *path, char hex[65]);

/* ---- GitHub "releases/latest" JSON (minimal scan, not a full parser) ---- */
typedef struct {
    char tag[64];          /* tag_name, e.g. "v0.2.0" */
    char zip_name[128];    /* half-life-online-*.zip */
    char zip_url[512];
    char sums_url[512];    /* checksums.txt */
} hl_release;
/* Returns 1 when tag, a mod zip and checksums.txt were all found. */
int hl_release_parse(const char *json, hl_release *out);

/* ---- GameMenu.res: add the (non-clickable) version item ---- */
/* Takes the text of the user's own valve\resource\GameMenu.res (read at
 * runtime) and returns a malloc'd copy with one extra last item. NULL on
 * error. Caller frees. */
char *hl_gamemenu_add_version(const char *menu_text, const char *label);

/* ---- Steam libraryfolders.vdf: collect every "path" value ---- */
/* paths[i] receives unescaped paths; returns the number found (<= max). */
int hl_vdf_library_paths(const char *vdf, wchar_t paths[][260], int max);

/* ---- VFS: map <hldir>\hlmod\... onto the mod's own hlmod dir ---- */
/* path:    path as seen by CreateFile & co (absolute, or relative to hldir)
 * hldir:   Half-Life install dir (no trailing slash)
 * modroot: mod root; its hlmod\ subdir holds the mod files
 * menu_override: if non-empty, hlmod\resource\GameMenu.res maps to this file
 * Returns 1 and fills out if the path was rewritten, else 0. */
int hl_vfs_rewrite(const wchar_t *path, const wchar_t *hldir,
                   const wchar_t *modroot, const wchar_t *menu_override,
                   wchar_t *out, size_t out_cap);

#ifdef __cplusplus
}
#endif
#endif
