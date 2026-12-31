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
    char stub_name[128];   /* optional: half-life-repack-stub-*.exe (repack stub, fase 6) */
    char stub_url[512];
} hl_release;
/* Returns 1 when tag, a mod zip and checksums.txt were all found (the stub is optional). */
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

/* ---- VFS, full layer (fase 1 + 3): vanilla read-only, all writes to My Games ----
 * full: absolute, canonical path (GetFullPathNameW) as the game uses it.
 * Rules, first match wins (rest = path below hldir; "overlay" = used when
 * writing, or when reading and the target already exists):
 *   hlmod\resource\GameMenu.res      -> menu (if set)
 *   hlmod\userconfig.cfg (read)      -> usercfg (if set)
 *   hlmod\SAVE[\...]                 -> <mygames>\saves[\...]
 *   hlmod\*.cfg, voice_ban.dt, tempdecal.wad -> overlay <mygames>\config\<name>
 *   hlmod\custom.hpk (+ temp .hp2)    -> overlay <mygames>\cache\<name>
 *   hlmod\*.dem                      -> overlay <mygames>\saves\demos\<name>
 *   hlmod\*.bmp, *.tga               -> overlay <mygames>\saves\screenshots\<name>
 *   qconsole.log, debug.log          -> <mygames>\logs\<name>
 *   platform\config[\...]            -> <mygames>\config\platform[\...]
 *   htmlcache[\...]                  -> <mygames>\cache\htmlcache[\...]
 *   <x>_downloads[\...]              -> overlay <mygames>\cache\downloads\<rest>
 *   anything else below hldir        -> overlay <mygames>\cache\overlay\<rest>
 *   otherwise reads of hlmod\... go to <modroot>\hlmod\..., the rest stays as is.
 * write: the call creates/changes/deletes (fopen "w/a/+", _mkdir, _unlink, ...).
 *   A write below hldir is never left unmapped unless the path is too long;
 *   then 0 is returned and the caller must refuse it.
 * exists(p): does p exist (file or dir)? (callback, so tests need no disk)
 * Returns 1 and fills out if the path changed, else 0 (use the original). */
typedef struct {
    const wchar_t *hldir, *modroot, *menu, *mygames;
    const wchar_t *usercfg; /* if set: reads of hlmod\userconfig.cfg go here (launcher settings) */
} hl_vfs_cfg;
int hl_vfs_map(const wchar_t *full, const hl_vfs_cfg *cfg, int write,
               int (*exists)(const wchar_t *path), wchar_t *out, size_t out_cap);

/* ---- one-time migration into My Games (fase 3) ----
 * hl_migrate_target: rel = path below the HL install dir of a file the vanilla
 * game wrote. Returns 1 and the path relative to <mygames> it is COPIED to:
 *   valve\SAVE\<file>     -> saves\<file>   (not steam_autocloud.vdf, no subdirs)
 *   valve\config.cfg      -> config\config.cfg
 *   valve\userconfig.cfg  -> config\userconfig.cfg
 * hl_legacy_target: rel = path below <mygames> in the v0.1/v0.2 layout
 * (game\<path below the HL dir>). Returns 1 and the fase-3 location (relative to
 * <mygames>) it is MOVED to, e.g. game\hlmod\config.cfg -> config\config.cfg,
 * game\mssv29.asi -> cache\overlay\mssv29.asi. */
int hl_migrate_target(const wchar_t *rel, wchar_t *out, size_t cap);
int hl_legacy_target(const wchar_t *rel, wchar_t *out, size_t cap);

/* 1 if `path` is `dir` itself or lies below it (case-insensitive, '/' == '\').
 * Both should be absolute; dir without trailing slash. */
int hl_path_under(const wchar_t *path, const wchar_t *dir);

/* 1 if a registry subkey (relative to HKEY_CURRENT_USER) is
 * Software\Valve\Half-Life or below it. Those keys are redirected to the
 * mod's own hive in My Games, so the user's real HL settings are not touched. */
int hl_reg_is_halflife(const char *subkey);

/* ---- launcher settings: My Games\Half-Life\config\launcher.json ----
 * mode:      "windowed" | "borderless" | "fullscreen" (default borderless)
 * width/height: 0 = desktop resolution (windowed: the engine's own setting)
 * fps_max:   0 = monitor refresh rate, 1..1000 (1000 = effectively uncapped)
 * hud_scale: 0 = auto (hl_hud_scale_auto), 1 = off, n = integer factor
 * vsync:     -1 = leave the engine setting, 0 = off, 1 = on */
typedef struct {
    char mode[16];
    int width, height, fps_max, hud_scale, vsync;
} hl_settings;
void hl_settings_default(hl_settings *s);
/* Overrides fields found in json (invalid values are ignored); returns #fields taken. */
int hl_settings_parse(const char *json, hl_settings *s);
/* Writes the settings as JSON; returns 1 if it fit. */
int hl_settings_format(const hl_settings *s, char *out, size_t cap);
/* Extra HUD factor on top of the sprite set the Steam client.dll picks itself
 * (640/1280/2560 sets): aims at about h/540 times the 640-set size. 1 up to 4K,
 * 2 at 8K. */
int hl_hud_scale_auto(int width, int height);
/* Engine options for the settings: mode (-windowed [-noborder] | -fullscreen) and
 * -width/-height (0 -> desktop size, except windowed; plus -forceres when windowed,
 * else the engine snaps the size to a display mode). test 1: always windowed,
 * 1280x720 unless set; test 2: the same without border (borderless check).
 * Writes a string starting with a space; 1 if it fit. */
int hl_video_args(const hl_settings *s, int test, int desk_w, int desk_h, wchar_t *out, size_t cap);
/* Text of the generated userconfig.cfg (the engine execs it after config.cfg, so
 * cvars from the command line would be overwritten but these are not):
 * fps_override 1, fps_max (0 -> refresh, at least 60), gl_vsync if set, then the
 * user's own lines (may be NULL). 1 if it fit. */
int hl_settings_cfg(const hl_settings *s, int refresh, const char *user, char *out, size_t cap);

/* Test script line (HLMOD_TEST_SCRIPT): "[L]<seconds> <console command>".
 * Without L the time counts from the first frame, with L from the first frame
 * with a map loaded. '#' = comment. Returns 1 for a command line. */
int hl_script_line(const char *line, int *from_level, double *t, char *cmd, size_t cap);

/* Text of launcher.ini with the value of one key ("width=") replaced, or the key added at the end. Everything else
 * stays as it is. malloc'ed, NULL = no memory. */
char *hl_ini_set(const char *text, const char *key, const char *value);

#ifdef __cplusplus
}
#endif
#endif
