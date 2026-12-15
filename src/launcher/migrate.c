/* One-time migration into My Games (fase 3, AGENTS.md 5.4).
 *
 * 1. Legacy layout (v0.1/v0.2): <mygames>\game\... (the old overlay) is MOVED
 *    to the fase-3 layout (config\ saves\ logs\ cache\), see hl_legacy_target.
 *    This only touches the mod's own My Games folder.
 * 2. Vanilla: saves and config of an existing Half-Life install
 *    (<HL>\valve\SAVE\*, valve\config.cfg, valve\userconfig.cfg) are COPIED once
 *    into My Games, see hl_migrate_target. The HL dir is only read: files are
 *    opened for reading (CopyFileW), nothing there is changed or removed.
 *    An existing file in My Games is never overwritten. When every copy worked,
 *    config\migration.txt records that it was done, so it never runs again. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "hlmod_common.h"
#include "hlmod_core.h"
#include "migrate.h"

static int exists(const wchar_t *p) { return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }

/* Creates the parent dirs of p below `base` (p must lie below base). */
static void make_parents(const wchar_t *base, const wchar_t *p)
{
    wchar_t d[1024];
    size_t i, b = wcslen(base);
    if (wcslen(p) >= 1024 || !hl_path_under(p, base)) return;
    wcscpy(d, p);
    for (i = b + 1; d[i]; i++) {
        if (d[i] != L'\\') continue;
        d[i] = 0;
        CreateDirectoryW(d, NULL);
        d[i] = L'\\';
    }
}

/* ------------------------------------------------ 1. legacy layout -- */

typedef struct { int moved, kept, failed; } legacy_stats;

static void legacy_walk(const wchar_t *mygames, const wchar_t *rel, legacy_stats *st)
{
    wchar_t pat[1024], src[1024], sub[1024], to_rel[1024], dst[1024];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    _snwprintf(pat, 1024, L"%ls\\%ls\\*", mygames, rel);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        _snwprintf(sub, 1024, L"%ls\\%ls", rel, fd.cFileName);
        _snwprintf(src, 1024, L"%ls\\%ls", mygames, sub);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue; /* never follow links */
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            legacy_walk(mygames, sub, st);
            RemoveDirectoryW(src); /* only succeeds when it is empty now */
            continue;
        }
        if (!hl_legacy_target(sub, to_rel, 1024)) continue;
        _snwprintf(dst, 1024, L"%ls\\%ls", mygames, to_rel);
        if (exists(dst)) { /* the newer layout already has it: keep both, old one aside */
            _snwprintf(dst, 1024, L"%ls\\cache\\legacy\\%ls", mygames, sub);
            st->kept++;
        }
        make_parents(mygames, dst);
        if (MoveFileExW(src, dst, MOVEFILE_COPY_ALLOWED)) st->moved++;
        else { st->failed++; hl_log("migrate: cannot move %s (%lu)", hl_u8(src), GetLastError()); }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static void migrate_legacy(const wchar_t *mygames)
{
    wchar_t g[MAX_PATH];
    legacy_stats st = { 0, 0, 0 };
    _snwprintf(g, MAX_PATH, L"%ls\\game", mygames);
    if (!(GetFileAttributesW(g) != INVALID_FILE_ATTRIBUTES && (GetFileAttributesW(g) & FILE_ATTRIBUTE_DIRECTORY))) return;
    legacy_walk(mygames, L"game", &st);
    RemoveDirectoryW(g);
    hl_log("migrate: old layout game\\ -> config/saves/logs/cache: %d moved (%d set aside in cache\\legacy), %d failed%s",
           st.moved, st.kept, st.failed, exists(g) ? "; game\\ is not empty yet" : "");
}

/* --------------------------------------------- 2. vanilla saves/config -- */

typedef struct { int copied, skipped, failed; } copy_stats;

static void copy_one(const wchar_t *hl_dir, const wchar_t *mygames, const wchar_t *rel, copy_stats *st)
{
    wchar_t src[1024], to_rel[512], dst[1024];
    if (!hl_migrate_target(rel, to_rel, 512)) return;
    _snwprintf(src, 1024, L"%ls\\%ls", hl_dir, rel);
    _snwprintf(dst, 1024, L"%ls\\%ls", mygames, to_rel);
    if (exists(dst)) { st->skipped++; return; } /* never overwrite what the mod already has */
    make_parents(mygames, dst);
    /* CopyFileW opens the source read-only (share read); fail if dst appeared meanwhile. */
    if (CopyFileW(src, dst, TRUE)) st->copied++;
    else { st->failed++; hl_log("migrate: cannot copy %s (%lu)", hl_u8(src), GetLastError()); }
}

int hl_migrate(const wchar_t *hl_dir, const wchar_t *mygames, int dry_run)
{
    wchar_t marker[MAX_PATH], pat[MAX_PATH], rel[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    copy_stats st = { 0, 0, 0 };

    if (dry_run) { hl_log("migrate: skipped (dry run)"); return 0; }
    migrate_legacy(mygames);

    _snwprintf(marker, MAX_PATH, L"%ls\\config\\migration.txt", mygames);
    if (exists(marker)) return 0;

    _snwprintf(pat, MAX_PATH, L"%ls\\valve\\SAVE\\*", hl_dir);
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            _snwprintf(rel, MAX_PATH, L"valve\\SAVE\\%ls", fd.cFileName);
            copy_one(hl_dir, mygames, rel, &st);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    copy_one(hl_dir, mygames, L"valve\\config.cfg", &st);
    copy_one(hl_dir, mygames, L"valve\\userconfig.cfg", &st);
    hl_log("migrate: from %s: %d copied, %d already present (kept), %d failed", hl_u8(hl_dir), st.copied, st.skipped, st.failed);

    if (st.failed == 0) {
        HANDLE f = CreateFileW(marker, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            char text[1600];
            SYSTEMTIME t;
            DWORD w;
            int n;
            GetLocalTime(&t);
            n = snprintf(text, sizeof text,
                         "# hlmod: one-time copy of saves/config from an existing Half-Life install.\r\n"
                         "# Delete this file to run it again (existing files in My Games are never overwritten).\r\n"
                         "date=%04d-%02d-%02d %02d:%02d:%02d\r\nsource=%s\r\ncopied=%d\r\nkept=%d\r\n",
                         t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, hl_u8(hl_dir), st.copied, st.skipped);
            if (n > 0) WriteFile(f, text, (DWORD)n, &w, NULL);
            CloseHandle(f);
        }
    } else {
        hl_log("migrate: not marked as done; it is tried again at the next start");
    }
    return st.copied;
}
