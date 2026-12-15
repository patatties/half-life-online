/* Unit tests for hlmod_core + the IAT hook. No network, no game needed.
 * Build & run: build.ps1 -Test */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlmod_core.h"
#include "hlmod_net.h"
#include "hook.h"

static int g_fail, g_run;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static int cmpv(const char *a, const char *b)
{
    hl_semver x, y;
    if (!hl_semver_parse(a, &x) || !hl_semver_parse(b, &y)) return 99;
    return hl_semver_compare(&x, &y);
}

static void test_semver(void)
{
    hl_semver v;
    CHECK(hl_semver_parse("v1.2.3", &v) && v.major == 1 && v.minor == 2 && v.patch == 3 && !v.pre[0]);
    CHECK(hl_semver_parse("0.1.0-dev+abc1234", &v) && !strcmp(v.pre, "dev"));
    CHECK(hl_semver_parse("1.0.0-rc.1+build.5", &v) && !strcmp(v.pre, "rc.1"));
    CHECK(!hl_semver_parse("1.2", &v));
    CHECK(!hl_semver_parse("1.2.x", &v));
    CHECK(!hl_semver_parse("01.2.3", &v));
    CHECK(!hl_semver_parse("1.2.3-", &v));
    CHECK(!hl_semver_parse("1.2.3 ", &v));
    CHECK(!hl_semver_parse("", &v));
    CHECK(!hl_semver_parse(NULL, &v));
    CHECK(cmpv("0.1.0", "0.2.0") < 0);
    CHECK(cmpv("1.0.0", "0.9.9") > 0);
    CHECK(cmpv("1.2.3", "v1.2.3") == 0);
    CHECK(cmpv("1.2.10", "1.2.9") > 0);          /* numeric, not textual */
    CHECK(cmpv("1.0.0-alpha", "1.0.0") < 0);     /* semver.org chain: */
    CHECK(cmpv("1.0.0-alpha", "1.0.0-alpha.1") < 0);
    CHECK(cmpv("1.0.0-alpha.1", "1.0.0-alpha.beta") < 0);
    CHECK(cmpv("1.0.0-alpha.beta", "1.0.0-beta") < 0);
    CHECK(cmpv("1.0.0-beta", "1.0.0-beta.2") < 0);
    CHECK(cmpv("1.0.0-beta.2", "1.0.0-beta.11") < 0);
    CHECK(cmpv("1.0.0-beta.11", "1.0.0-rc.1") < 0);
    CHECK(cmpv("1.0.0-rc.1", "1.0.0") < 0);
    CHECK(cmpv("1.0.0+a", "1.0.0+b") == 0);      /* build metadata ignored */
    CHECK(cmpv("0.1.0-dev+abc", "0.1.0") < 0);   /* dev build updates to the release */
}

static void test_checksums(void)
{
    char hex[65];
    const char *t =
        "AAAAaaaaBBBBbbbbCCCCccccDDDDddddEEEEeeeeFFFFffff0000111122223333  half-life-online-0.2.0.zip\r\n"
        "0123456789012345678901234567890123456789012345678901234567890123 *other file.zip\n"
        "not a hash line\n"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcde  too-short.zip\n";
    CHECK(hl_checksums_find(t, "half-life-online-0.2.0.zip", hex));
    CHECK(!strcmp(hex, "aaaaaaaabbbbbbbbccccccccddddddddeeeeeeeeffffffff0000111122223333"));
    CHECK(hl_checksums_find(t, "other file.zip", hex));
    CHECK(!strcmp(hex, "0123456789012345678901234567890123456789012345678901234567890123"));
    CHECK(!hl_checksums_find(t, "too-short.zip", hex));
    CHECK(!hl_checksums_find(t, "half-life-online-0.2.", hex));     /* no prefix match */
    CHECK(!hl_checksums_find("", "x", hex));
}

static void test_sha256(void)
{
    char hex[65];
    char *big;
    CHECK(hl_sha256_hex("", 0, hex));
    CHECK(!strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    CHECK(hl_sha256_hex("abc", 3, hex));
    CHECK(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    big = (char *)malloc(1000000);
    memset(big, 'a', 1000000);
    CHECK(hl_sha256_hex(big, 1000000, hex));
    CHECK(!strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
    free(big);
    { /* file variant: write "abc" to a temp file */
        wchar_t tmp[MAX_PATH], f[MAX_PATH];
        DWORD w;
        HANDLE h;
        GetTempPathW(MAX_PATH, tmp);
        _snwprintf(f, MAX_PATH, L"%lshlmod_test_sha.tmp", tmp);
        h = CreateFileW(f, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        WriteFile(h, "abc", 3, &w, NULL);
        CloseHandle(h);
        CHECK(hl_sha256_file_hex(f, hex));
        CHECK(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
        DeleteFileW(f);
        CHECK(!hl_sha256_file_hex(f, hex));
    }
}

static void test_release(void)
{
    hl_release r;
    const char *j =
        "{\"url\":\"https://api.github.com/x\",\"tag_name\":\"v0.2.0\",\"name\":\"0.2.0\","
        "\"author\":{\"login\":\"patatties\"},\"assets\":["
        "{\"name\":\"checksums.txt\",\"uploader\":{\"login\":\"x\"},"
        "\"browser_download_url\":\"https://github.com/patatties/half-life-online/releases/download/v0.2.0/checksums.txt\"},"
        "{\"name\":\"half-life-online-0.2.0.zip\",\"size\":5,"
        "\"browser_download_url\":\"https://github.com/patatties/half-life-online/releases/download/v0.2.0/half-life-online-0.2.0.zip\"}],"
        "\"zipball_url\":\"https://api.github.com/zip\"}";
    CHECK(hl_release_parse(j, &r));
    CHECK(!strcmp(r.tag, "v0.2.0"));
    CHECK(!strcmp(r.zip_name, "half-life-online-0.2.0.zip"));
    CHECK(strstr(r.zip_url, "/download/v0.2.0/half-life-online-0.2.0.zip") != NULL);
    CHECK(strstr(r.sums_url, "/checksums.txt") != NULL);
    CHECK(r.stub_url[0] == 0); /* no repack stub in this release */
    {
        const char *j2 =
            "{\"tag_name\":\"v0.6.0\",\"assets\":["
            "{\"browser_download_url\":\"https://github.com/patatties/half-life-online/releases/download/v0.6.0/half-life-repack-stub-0.6.0.exe\"},"
            "{\"browser_download_url\":\"https://github.com/patatties/half-life-online/releases/download/v0.6.0/checksums.txt\"},"
            "{\"browser_download_url\":\"https://github.com/patatties/half-life-online/releases/download/v0.6.0/half-life-online-0.6.0.zip\"}]}";
        CHECK(hl_release_parse(j2, &r));
        CHECK(!strcmp(r.stub_name, "half-life-repack-stub-0.6.0.exe"));
        CHECK(strstr(r.stub_url, "/v0.6.0/half-life-repack-stub-0.6.0.exe") != NULL);
        CHECK(!strcmp(r.zip_name, "half-life-online-0.6.0.zip"));
    }
    CHECK(!hl_release_parse("{\"tag_name\":\"v1.0.0\",\"assets\":[]}", &r));          /* no assets */
    CHECK(!hl_release_parse("{\"message\":\"Not Found\"}", &r));
    CHECK(!hl_release_parse("{\"tag_name\":\"v1\",\"assets\":[{\"browser_download_url\":\"https://x/y/other.zip\"}]}", &r));
}

static void test_menu(void)
{
    const char *menu = "\"GameMenu\"\n{\n\t\"1\"\n\t{\n\t\t\"label\" \"New Game\"\n\t\t\"command\" \"x\"\n\t}\n}\n";
    char *o = hl_gamemenu_add_version(menu, "mod v0.1.0-dev+abc1234");
    CHECK(o != NULL);
    if (o) {
        CHECK(strstr(o, "\"label\" \"mod v0.1.0-dev+abc1234\"") != NULL);
        CHECK(strstr(o, "\"command\" \"\"") != NULL);
        CHECK(strstr(o, "\"label\" \"New Game\"") != NULL);          /* original kept */
        CHECK(strlen(o) > strlen(menu) && strrchr(o, '}')[1] == '\n');
        CHECK(strstr(o, "mod v0.1.0") < strrchr(o, '}'));              /* inside the outer braces */
        free(o);
    }
    o = hl_gamemenu_add_version(menu, "a\"b\nc");
    CHECK(o && strstr(o, "\"a_b_c\""));
    free(o);
    CHECK(hl_gamemenu_add_version("no braces", "x") == NULL);
}

static void test_vdf(void)
{
    static wchar_t p[8][260];
    const char *v = "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n"
                    "\t\t\"label\"\t\t\"\"\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\SteamLibrary\"\n\t}\n}\n";
    int n = hl_vdf_library_paths(v, p, 8);
    CHECK(n == 2);
    CHECK(n == 2 && !wcscmp(p[0], L"C:\\Program Files (x86)\\Steam"));
    CHECK(n == 2 && !wcscmp(p[1], L"D:\\SteamLibrary"));
    CHECK(hl_vdf_library_paths("", p, 8) == 0);
}

static void test_vfs(void)
{
    wchar_t o[MAX_PATH];
    const wchar_t *hl = L"D:\\Steam\\steamapps\\common\\Half-Life", *mod = L"C:\\Mods\\hl";
    CHECK(hl_vfs_rewrite(L"D:\\Steam\\steamapps\\common\\Half-Life\\hlmod\\liblist.gam", hl, mod, NULL, o, MAX_PATH));
    CHECK(!wcscmp(o, L"C:\\Mods\\hl\\hlmod\\liblist.gam"));
    CHECK(hl_vfs_rewrite(L"d:/steam/steamapps/common/half-life/HLMOD/cl_dlls/client.dll", hl, mod, NULL, o, MAX_PATH));
    CHECK(!wcscmp(o, L"C:\\Mods\\hl\\hlmod\\cl_dlls\\client.dll"));
    CHECK(hl_vfs_rewrite(L"hlmod\\sound\\a.wav", hl, mod, NULL, o, MAX_PATH));      /* relative to hl dir */
    CHECK(hl_vfs_rewrite(L".\\hlmod/maps", hl, mod, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\Mods\\hl\\hlmod\\maps"));
    CHECK(hl_vfs_rewrite(L"hlmod", hl, mod, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\Mods\\hl\\hlmod"));
    CHECK(!hl_vfs_rewrite(L"hlmodx\\a", hl, mod, NULL, o, MAX_PATH));               /* not our dir */
    CHECK(!hl_vfs_rewrite(L"valve\\liblist.gam", hl, mod, NULL, o, MAX_PATH));
    CHECK(!hl_vfs_rewrite(L"D:\\Steam\\steamapps\\common\\Half-Life\\valve\\x", hl, mod, NULL, o, MAX_PATH));
    CHECK(!hl_vfs_rewrite(L"E:\\other\\hlmod\\a", hl, mod, NULL, o, MAX_PATH));
    CHECK(!hl_vfs_rewrite(L"D:\\Steam\\steamapps\\common\\Half-Life2\\hlmod\\a", hl, mod, NULL, o, MAX_PATH));
    CHECK(hl_vfs_rewrite(L"hlmod\\resource\\GameMenu.res", hl, mod, L"C:\\cache\\GameMenu.res", o, MAX_PATH));
    CHECK(!wcscmp(o, L"C:\\cache\\GameMenu.res"));
    CHECK(hl_vfs_rewrite(L"hlmod\\resource\\GameMenu.res", hl, mod, L"", o, MAX_PATH));   /* no override set */
    CHECK(!wcscmp(o, L"C:\\Mods\\hl\\hlmod\\resource\\GameMenu.res"));
    CHECK(!hl_vfs_rewrite(L"hlmod\\a", hl, mod, NULL, o, 8));                        /* buffer too small */
}

static void test_paths(void)
{
    CHECK(hl_path_under(L"C:\\Games\\Half-Life\\valve\\x.cfg", L"C:\\Games\\Half-Life"));
    CHECK(hl_path_under(L"c:/games/half-life", L"C:\\Games\\Half-Life"));
    CHECK(!hl_path_under(L"C:\\Games\\Half-Life2\\x", L"C:\\Games\\Half-Life"));
    CHECK(!hl_path_under(L"C:\\Games", L"C:\\Games\\Half-Life"));
    CHECK(!hl_path_under(L"C:\\x", L""));
    CHECK(hl_reg_is_halflife("Software\\Valve\\Half-Life\\Settings"));
    CHECK(hl_reg_is_halflife("software\\valve\\half-life"));
    CHECK(hl_reg_is_halflife("\\Software\\Valve\\Half-Life\\Settings\\User Token 2"));
    CHECK(!hl_reg_is_halflife("Software\\Valve\\Steam"));
    CHECK(!hl_reg_is_halflife("Software\\Valve\\Half-Life2"));
    CHECK(!hl_reg_is_halflife(NULL));
}

static int fake_exists(const wchar_t *p)
{
    return wcsstr(p, L"\\config\\config.cfg") != NULL || wcsstr(p, L"\\saves\\demos\\d1.dem") != NULL ||
           wcsstr(p, L"\\cache\\downloads\\hlmod_downloads\\maps\\x.bsp") != NULL ||
           wcsstr(p, L"\\cache\\overlay\\valve\\written.txt") != NULL;
}

static void test_vfs_map(void)
{
    wchar_t o[MAX_PATH];
    hl_vfs_cfg c = { L"D:\\HL", L"C:\\Mod", L"C:\\MG\\cache\\generated\\GameMenu.res", L"C:\\MG", NULL };
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\liblist.gam", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\Mod\\hlmod\\liblist.gam"));
    CHECK(hl_vfs_map(L"d:/hl/hlmod", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\Mod\\hlmod"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\resource\\gamemenu.res", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, c.menu));
    c.usercfg = L"C:\\MG\\cache\\generated\\userconfig.cfg";
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\UserConfig.cfg", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, c.usercfg));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\userconfig.cfg", &c, 1, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\config\\userconfig.cfg"));
    CHECK(hl_vfs_map(L"D:\\HL\\valve\\userconfig.cfg", &c, 0, fake_exists, o, MAX_PATH) == 0);
    c.usercfg = NULL;
    /* saves, logs, platform config: always My Games */
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\SAVE\\quick.sav", &c, 1, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\saves\\quick.sav"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\SAVE", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\saves"));
    CHECK(hl_vfs_map(L"D:\\HL\\qconsole.log", &c, 1, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\logs\\qconsole.log"));
    CHECK(hl_vfs_map(L"D:\\HL\\debug.log", &c, 1, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\logs\\debug.log"));
    CHECK(hl_vfs_map(L"D:\\HL\\platform\\config\\ServerBrowser.vdf", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\config\\platform\\ServerBrowser.vdf"));
    CHECK(hl_vfs_map(L"D:\\HL\\platform\\config", &c, 1, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\config\\platform"));
    CHECK(hl_vfs_map(L"D:\\HL\\htmlcache\\Cache\\index", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\cache\\htmlcache\\Cache\\index"));
    CHECK(hl_vfs_map(L"D:\\HL\\htmlcache", &c, 0, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\cache\\htmlcache"));
    /* gamedir files by kind */
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\config.cfg", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\config\\config.cfg"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\config.cfg", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\config\\config.cfg"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\config.cfg", &c, 0, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\Mod\\hlmod\\config.cfg"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\voice_ban.dt", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\config\\voice_ban.dt"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\tempdecal.wad", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\config\\tempdecal.wad"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\custom.hpk", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\cache\\custom.hpk"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\custom.hp2", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\cache\\custom.hp2"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\d1.dem", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\saves\\demos\\d1.dem"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\new.DEM", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\saves\\demos\\new.DEM"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\c1a00000.bmp", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\saves\\screenshots\\c1a00000.bmp"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\HalfLife__.tga", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\saves\\screenshots\\HalfLife__.tga"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\game.tga", &c, 0, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\Mod\\hlmod\\game.tga")); /* read: not ours */
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\maps\\x.cfg", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\cache\\overlay\\hlmod\\maps\\x.cfg"));
    /* downloads */
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod_downloads\\maps\\y.bsp", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\cache\\downloads\\hlmod_downloads\\maps\\y.bsp"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod_downloads\\maps\\x.bsp", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\cache\\downloads\\hlmod_downloads\\maps\\x.bsp"));
    CHECK(!hl_vfs_map(L"D:\\HL\\valve_downloads\\maps\\z.bsp", &c, 0, fake_exists, o, MAX_PATH));
    /* everything else: generic overlay; the HL dir is never written */
    CHECK(hl_vfs_map(L"D:\\HL\\mssv29.asi", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\cache\\overlay\\mssv29.asi"));
    CHECK(hl_vfs_map(L"D:\\HL\\valve\\SAVE\\x.sav", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\cache\\overlay\\valve\\SAVE\\x.sav"));
    CHECK(hl_vfs_map(L"D:\\HL\\valve\\written.txt", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\cache\\overlay\\valve\\written.txt"));
    CHECK(!hl_vfs_map(L"D:\\HL\\valve\\gfx.wad", &c, 0, fake_exists, o, MAX_PATH));
    CHECK(!hl_vfs_map(L"D:\\HL\\hlmodx\\a", &c, 0, fake_exists, o, MAX_PATH));
    CHECK(!hl_vfs_map(L"D:\\HL2\\hlmod\\a", &c, 1, fake_exists, o, MAX_PATH));
    CHECK(!hl_vfs_map(L"D:\\HL", &c, 1, fake_exists, o, MAX_PATH));
    CHECK(!hl_vfs_map(L"D:\\HL\\hlmod\\a", &c, 1, NULL, o, 8));                  /* buffer too small: refused */
    CHECK(!hl_vfs_map(L"D:\\HL\\hlmod\\config.cfg", &c, 1, NULL, o, 8));
}

static void test_migrate(void)
{
    wchar_t o[MAX_PATH];
    CHECK(hl_migrate_target(L"valve\\SAVE\\quick.sav", o, MAX_PATH) && !wcscmp(o, L"saves\\quick.sav"));
    CHECK(hl_migrate_target(L"valve/save/c4a3.HL1", o, MAX_PATH) && !wcscmp(o, L"saves\\c4a3.HL1"));
    CHECK(!hl_migrate_target(L"valve\\SAVE\\steam_autocloud.vdf", o, MAX_PATH));
    CHECK(!hl_migrate_target(L"valve\\SAVE\\sub\\x.sav", o, MAX_PATH));
    CHECK(!hl_migrate_target(L"valve\\SAVE", o, MAX_PATH));
    CHECK(hl_migrate_target(L"valve\\config.cfg", o, MAX_PATH) && !wcscmp(o, L"config\\config.cfg"));
    CHECK(hl_migrate_target(L"valve\\userconfig.cfg", o, MAX_PATH) && !wcscmp(o, L"config\\userconfig.cfg"));
    CHECK(!hl_migrate_target(L"valve\\autoexec.cfg", o, MAX_PATH));
    CHECK(!hl_migrate_target(L"valve\\liblist.gam", o, MAX_PATH));
    CHECK(!hl_migrate_target(L"valve\\SAVE\\quick.sav", o, 4));
    CHECK(hl_legacy_target(L"game\\hlmod\\config.cfg", o, MAX_PATH) && !wcscmp(o, L"config\\config.cfg"));
    CHECK(hl_legacy_target(L"game\\hlmod\\voice_ban.dt", o, MAX_PATH) && !wcscmp(o, L"config\\voice_ban.dt"));
    CHECK(hl_legacy_target(L"game\\hlmod\\custom.hpk", o, MAX_PATH) && !wcscmp(o, L"cache\\custom.hpk"));
    CHECK(hl_legacy_target(L"game\\hlmod\\a.dem", o, MAX_PATH) && !wcscmp(o, L"saves\\demos\\a.dem"));
    CHECK(hl_legacy_target(L"game\\debug.log", o, MAX_PATH) && !wcscmp(o, L"logs\\debug.log"));
    CHECK(hl_legacy_target(L"game\\htmlcache\\x", o, MAX_PATH) && !wcscmp(o, L"cache\\htmlcache\\x"));
    CHECK(hl_legacy_target(L"game\\mssv29.asi", o, MAX_PATH) && !wcscmp(o, L"cache\\overlay\\mssv29.asi"));
    CHECK(hl_legacy_target(L"game\\hlmod\\maps\\a.txt", o, MAX_PATH) && !wcscmp(o, L"cache\\overlay\\hlmod\\maps\\a.txt"));
    CHECK(!hl_legacy_target(L"game", o, MAX_PATH));
    CHECK(!hl_legacy_target(L"config\\config.cfg", o, MAX_PATH));
}

static DWORD (WINAPI *real_tick)(void);
static DWORD WINAPI fake_tick(void) { return 1234; }
static void test_iat(void)
{
    HMODULE self = GetModuleHandleW(NULL);
    int n;
    n = hl_iat_hook(self, "kernel32.dll", "GetTickCount", (void *)fake_tick, (void **)&real_tick);
    CHECK(n >= 1);
    CHECK(GetTickCount() == 1234);
    CHECK(real_tick != NULL && real_tick != fake_tick);
    CHECK(hl_iat_hook(self, "kernel32.dll", "GetTickCount", (void *)fake_tick, NULL) == 0); /* idempotent */
    CHECK(hl_iat_hook(self, "kernel32.dll", "NoSuchFunction", (void *)fake_tick, NULL) == 0);
    CHECK(hl_iat_hook(self, "nosuch.dll", "GetTickCount", (void *)fake_tick, NULL) == 0);
    n = hl_iat_hook(self, "kernel32.dll", "GetTickCount", (void *)real_tick, NULL);
    CHECK(n >= 1 && GetTickCount() != 1234);
}

static void test_settings(void)
{
    hl_settings s;
    wchar_t a[512];
    char buf[512];
    double t;
    int lvl;
    char cmd[64];
    hl_settings_default(&s);
    CHECK(!strcmp(s.mode, "borderless") && s.width == 0 && s.vsync == -1 && s.hud_scale == 0);
    CHECK(hl_settings_parse("{ \"mode\": \"windowed\", \"width\": 2560, \"height\": 1080, \"fps_max\": 144, \"hud_scale\": 2, \"vsync\": 0 }", &s) == 6);
    CHECK(!strcmp(s.mode, "windowed") && s.width == 2560 && s.height == 1080 && s.fps_max == 144 && s.hud_scale == 2 && s.vsync == 0);
    CHECK(hl_settings_parse("{\"mode\":\"kiosk\",\"fps_max\":5000,\"hud_scale\":-3}", &s) == 0); /* invalid: ignored */
    CHECK(!strcmp(s.mode, "windowed") && s.fps_max == 144 && s.hud_scale == 2);
    hl_settings_default(&s);
    CHECK(hl_settings_parse("{\"width\":1920}", &s) == 1 && s.width == 0 && s.height == 0); /* only one of the two */
    CHECK(hl_settings_parse(NULL, &s) == 0);
    hl_settings_default(&s);
    s.width = 3440; s.height = 1440; s.fps_max = 240;
    CHECK(hl_settings_format(&s, buf, sizeof buf));
    { hl_settings r; hl_settings_default(&r); strcpy(r.mode, "fullscreen");
      CHECK(hl_settings_parse(buf, &r) == 6 && !memcmp(&r, &s, sizeof r)); }
    CHECK(!hl_settings_format(&s, buf, 10));

    CHECK(hl_hud_scale_auto(1280, 720) == 1 && hl_hud_scale_auto(1920, 1080) == 1 && hl_hud_scale_auto(2560, 1440) == 1 &&
          hl_hud_scale_auto(3440, 1440) == 1 && hl_hud_scale_auto(5120, 1440) == 1 && hl_hud_scale_auto(3840, 2160) == 1);
    CHECK(hl_hud_scale_auto(7680, 4320) == 2 && hl_hud_scale_auto(1280, 1440) == 1 && hl_hud_scale_auto(800, 1080) == 2);
    CHECK(hl_hud_scale_auto(640, 300) == 1 && hl_hud_scale_auto(100000, 100000) == 8);

    hl_settings_default(&s);
    CHECK(hl_video_args(&s, 0, 3440, 1440, a, 512));
    CHECK(!wcscmp(a, L" -windowed -noborder -width 3440 -height 1440 -forceres"));
    strcpy(s.mode, "fullscreen"); s.fps_max = 1000; s.vsync = 0;
    CHECK(hl_video_args(&s, 0, 1920, 1080, a, 512));
    CHECK(!wcscmp(a, L" -fullscreen -width 1920 -height 1080"));
    strcpy(s.mode, "windowed"); s.fps_max = 0; s.vsync = -1;
    CHECK(hl_video_args(&s, 0, 1920, 1080, a, 512) && !wcscmp(a, L" -windowed"));
    strcpy(s.mode, "fullscreen"); s.width = 1280; s.height = 548;
    CHECK(hl_video_args(&s, 1, 1920, 1080, a, 512)); /* test: never fullscreen */
    CHECK(!wcscmp(a, L" -windowed -width 1280 -height 548 -forceres"));
    s.width = s.height = 0;
    CHECK(hl_video_args(&s, 1, 1920, 1080, a, 512) && wcsstr(a, L"-width 1280 -height 720"));
    CHECK(!hl_video_args(&s, 1, 1920, 1080, a, 12));
    CHECK(hl_video_args(&s, 2, 1920, 1080, a, 512) && !wcsncmp(a, L" -windowed -noborder -width 1280 -height 720", 44));
    {
        char c[512];
        hl_settings_default(&s);
        CHECK(hl_settings_cfg(&s, 144, NULL, c, sizeof c) && strstr(c, "\nfps_override 1\nfps_max 144\n") && !strstr(c, "gl_vsync"));
        s.fps_max = 1000; s.vsync = 0;
        CHECK(hl_settings_cfg(&s, 60, "bind f5 snapshot", c, sizeof c) && strstr(c, "fps_max 1000\ngl_vsync 0\n") &&
              strstr(c, "bind f5 snapshot\n"));
        s.fps_max = 0;
        CHECK(hl_settings_cfg(&s, 30, "", c, sizeof c) && strstr(c, "fps_max 60\n"));
        CHECK(!hl_settings_cfg(&s, 60, NULL, c, 40));
    }

    CHECK(hl_script_line("2.5 +jump\r\n", &lvl, &t, cmd, sizeof cmd) && !lvl && t == 2.5 && !strcmp(cmd, "+jump"));
    CHECK(hl_script_line("  L10 map c1a0 ", &lvl, &t, cmd, sizeof cmd) && lvl && t == 10 && !strcmp(cmd, "map c1a0"));
    CHECK(!hl_script_line("# comment", &lvl, &t, cmd, sizeof cmd));
    CHECK(!hl_script_line("", &lvl, &t, cmd, sizeof cmd));
    CHECK(!hl_script_line("x +jump", &lvl, &t, cmd, sizeof cmd));
    CHECK(!hl_script_line("3", &lvl, &t, cmd, sizeof cmd));
    CHECK(!hl_script_line("-1 quit", &lvl, &t, cmd, sizeof cmd));
}

/* ---- fase 5: lobby metadata, versions, addresses, A2S, menu items ---- */
static hl_lobby_meta meta(const char *game, const char *proto, const char *ver, const char *addr, int pl, int mx)
{
    hl_lobby_meta m;
    memset(&m, 0, sizeof m);
    strcpy(m.game, game); strcpy(m.proto, proto); strcpy(m.ver, ver); strcpy(m.addr, addr);
    m.players = pl; m.max = mx;
    return m;
}

static void test_net(void)
{
    int e, p;
    unsigned ip;
    unsigned short port;
    unsigned long long id;
    char b[256];
    hl_lobby_meta m;

    CHECK(hl_proto_parse("48.1", &e, &p) && e == 48 && p == 1);
    CHECK(hl_proto_parse("48.12", &e, &p) && p == 12);
    CHECK(!hl_proto_parse("48", &e, &p));
    CHECK(!hl_proto_parse("48.1.2", &e, &p));
    CHECK(!hl_proto_parse("48.x", &e, &p));
    CHECK(!hl_proto_parse("48.0", &e, &p));
    CHECK(!hl_proto_parse("048.1", &e, &p));
    CHECK(!hl_proto_parse("", &e, &p));
    CHECK(!hl_proto_parse(NULL, &e, &p));
    hl_proto_ours(b, sizeof b);
    CHECK(!strcmp(b, "48.1") || HLMOD_NET_PROTO != 1);

    /* metadata filter: other games never listed; versions listed but blocked */
    m = meta("half-life", "48.1", "0.5.0", "169.254.10.20:27015", 1, 8);
    CHECK(hl_lobby_listed(&m, HLMOD_LOBBY_GAME));
    CHECK(hl_lobby_check(&m, HLMOD_LOBBY_GAME, 48, 1) == HL_LOBBY_OK);
    CHECK(!hl_lobby_listed(&m, HLMOD_LOBBY_GAME_TEST));
    CHECK(hl_lobby_check(&m, HLMOD_LOBBY_GAME_TEST, 48, 1) == HL_LOBBY_OTHER_GAME);
    m = meta("Half-Life", "48.1", "0.5.0", "1.2.3.4:27015", 1, 8);
    CHECK(!hl_lobby_listed(&m, HLMOD_LOBBY_GAME));            /* exact match, case too */
    m = meta("spacewar", "48.1", "0.5.0", "1.2.3.4:27015", 1, 8);
    CHECK(hl_lobby_check(&m, HLMOD_LOBBY_GAME, 48, 1) == HL_LOBBY_OTHER_GAME);
    m = meta("half-life", "48.2", "0.6.0", "1.2.3.4:27015", 1, 8);
    CHECK(hl_lobby_listed(&m, HLMOD_LOBBY_GAME));
    CHECK(hl_lobby_check(&m, HLMOD_LOBBY_GAME, 48, 1) == HL_LOBBY_HOST_NEWER);
    hl_lobby_status_message(HL_LOBBY_HOST_NEWER, &m, "0.5.0", b, sizeof b);
    CHECK(strstr(b, "v0.6.0") && strstr(b, "48.2") && strstr(b, "v0.5.0") && strstr(b, "48.1") && strstr(b, "update"));
    CHECK(hl_lobby_check(&m, HLMOD_LOBBY_GAME, 48, 3) == HL_LOBBY_HOST_OLDER);
    hl_lobby_status_message(HL_LOBBY_HOST_OLDER, &m, "0.9.0", b, sizeof b);
    CHECK(strstr(b, "older") && strstr(b, "v0.9.0"));
    m = meta("half-life", "47.1", "0.5.0", "1.2.3.4:27015", 1, 8);
    CHECK(hl_lobby_check(&m, HLMOD_LOBBY_GAME, 48, 1) == HL_LOBBY_ENGINE_DIFF);
    m = meta("half-life", "", "", "1.2.3.4:27015", 1, 8);
    CHECK(hl_lobby_check(&m, HLMOD_LOBBY_GAME, 48, 1) == HL_LOBBY_BAD_PROTO);
    hl_lobby_status_message(HL_LOBBY_BAD_PROTO, &m, "0.5.0", b, sizeof b);
    CHECK(strstr(b, "Cannot join") && strstr(b, "?"));
    m = meta("half-life", "48.1", "0.5.0", "1.2.3.4:27015", 8, 8);
    CHECK(hl_lobby_check(&m, HLMOD_LOBBY_GAME, 48, 1) == HL_LOBBY_FULL);
    m = meta("half-life", "48.1", "0.5.0", "", 1, 8);
    CHECK(hl_lobby_check(&m, HLMOD_LOBBY_GAME, 48, 1) == HL_LOBBY_NO_ADDR);
    m = meta("half-life", "48.1", "0.5.0", "1.2.3.4:27015;quit", 1, 8);
    CHECK(hl_lobby_check(&m, HLMOD_LOBBY_GAME, 48, 1) == HL_LOBBY_NO_ADDR);
    m = meta("half-life", "48.1", "0.5.\"0;quit", "", 1, 8);
    hl_lobby_status_message(HL_LOBBY_HOST_NEWER, &m, "0.5.0", b, sizeof b);
    CHECK(!strchr(b, '"') && !strstr(b, ";quit"));
    CHECK(!strcmp(hl_lobby_status_short(HL_LOBBY_HOST_NEWER), "update needed"));

    /* addresses: only plain IPv4:port reaches "connect" */
    CHECK(hl_addr_parse("169.254.1.2:27015", &ip, &port) && ip == 0xA9FE0102u && port == 27015);
    CHECK(hl_addr_parse("192.168.0.10:1", NULL, NULL));
    CHECK(!hl_addr_parse("192.168.0.10", NULL, NULL));
    CHECK(!hl_addr_parse("192.168.0.10:0", NULL, NULL));
    CHECK(!hl_addr_parse("192.168.0.10:65536", NULL, NULL));
    CHECK(!hl_addr_parse("256.1.1.1:27015", NULL, NULL));
    CHECK(!hl_addr_parse("0.1.1.1:27015", NULL, NULL));
    CHECK(!hl_addr_parse("1.1.1:27015", NULL, NULL));
    CHECK(!hl_addr_parse("1.1.1.1:27015 ", NULL, NULL));
    CHECK(!hl_addr_parse("1.1.1.1:27015;quit", NULL, NULL));
    CHECK(!hl_addr_parse("1.1.1.01:27015", NULL, NULL));
    CHECK(!hl_addr_parse("evil.example:27015", NULL, NULL));
    CHECK(!hl_addr_parse(NULL, NULL, NULL));
    CHECK(hl_connect_string_addr("+connect 169.254.3.4:27015", b, sizeof b) && !strcmp(b, "169.254.3.4:27015"));
    CHECK(hl_connect_string_addr("connect 10.0.0.2:27016", b, sizeof b) && !strcmp(b, "10.0.0.2:27016"));
    CHECK(!hl_connect_string_addr("+connect 1.2.3.4:5; rcon x", b, sizeof b));
    CHECK(!hl_connect_string_addr("", b, sizeof b));

    CHECK(hl_lobby_id_parse("109775240917155840", &id) && id == 0x0186000000000000ULL);
    CHECK(hl_lobby_id_parse("109775241000000123", &id));
    CHECK(!hl_lobby_id_parse("76561197960287930", &id));     /* a user id, not a lobby */
    CHECK(!hl_lobby_id_parse("10977524100000012x", &id));
    CHECK(!hl_lobby_id_parse("", &id));

    hl_sanitize_text("  He said \"hi\";quit\\ \x01\xff  ", b, sizeof b);
    CHECK(!strcmp(b, "He said _hi__quit_ __"));
    hl_sanitize_text("abcdef", b, 4);
    CHECK(!strcmp(b, "abc"));
    CHECK(hl_valid_map("crossfire") && hl_valid_map("de_dust2.v1") && !hl_valid_map("a b") && !hl_valid_map("x;quit") &&
          !hl_valid_map("") && !hl_valid_map("..\\x") && !hl_valid_map(".hidden"));

    /* A2S_INFO */
    {
        unsigned char q[64], ch[4] = { 1, 2, 3, 4 };
        size_t n = hl_a2s_request(q, sizeof q, NULL);
        hl_a2s_info in;
        static const unsigned char src[] =
            "\xFF\xFF\xFF\xFF" "I" "\x30" "My \"LAN\" game\0" "crossfire\0" "hlmod\0" "Half-Life (mod)\0"
            "\x46\x00" "\x02" "\x08" "\x00" "l" "w" "\x01" "\x00";
        static const unsigned char gs[] =
            "\xFF\xFF\xFF\xFF" "m" "192.168.1.5:27015\0" "Old\0" "stalkyard\0" "valve\0" "Half-Life\0"
            "\x03" "\x10" "\x30" "d" "w" "\x00" "\x01" "http://x\0" "http://y\0" "\x00" "\x01\x00\x00\x00" "\x02\x00\x00\x00"
            "\x00" "\x01" "\x01" "\x00";
        static const unsigned char chal[] = "\xFF\xFF\xFF\xFF" "A" "\x0a\x0b\x0c\x0d";
        CHECK(n == 25 && q[4] == 'T' && !memcmp(q + 5, "Source Engine Query", 20));
        CHECK(hl_a2s_request(q, sizeof q, ch) == 29 && !memcmp(q + 25, ch, 4));
        CHECK(hl_a2s_request(q, 10, NULL) == 0);
        CHECK(hl_a2s_parse(src, sizeof src - 1, &in) && in.kind == 'I' && in.protocol == 48 && !strcmp(in.map, "crossfire") &&
              !strcmp(in.folder, "hlmod") && in.players == 2 && in.max == 8 && in.type == 'l' && in.password == 1 &&
              !strcmp(in.name, "My _LAN_ game"));
        CHECK(!hl_a2s_parse(src, 20, &in));                      /* truncated */
        CHECK(hl_a2s_parse(gs, sizeof gs - 1, &in) && in.kind == 'm' && !strcmp(in.folder, "valve") && in.players == 3 &&
              in.max == 16 && in.protocol == 48 && in.secure == 1 && in.bots == 0);
        CHECK(hl_a2s_parse(chal, sizeof chal - 1, &in) && in.kind == 'A' && in.challenge[3] == 0x0d);
        CHECK(!hl_a2s_parse((const unsigned char *)"\xFE\xFF\xFF\xFFI", 5, &in));
    }

    /* GameMenu.res items before Options */
    {
        const char *menu =
            "\"GameMenu\"\n{\n"
            "\t\"14\"\n\t{\n\t\t\"label\" \"#GameUI_GameMenu_FindServers\"\n\t\t\"command\" \"OpenServerBrowser\"\n\t}\n"
            "//\t\"16\"\n//\t{\n//\t\t\"command\" \"OpenLoadDemoDialog\"\n//\t}\n"
            "\t\"18\"\n\t{\n\t\t\"label\" \"#GameUI_GameMenu_Options\"\n\t\t\"command\" \"OpenOptionsDialog\"\n\t}\n"
            "}\n";
        hl_menu_item it[2] = { { "Steam Lobbies", "engine hlmod_lobbies", 0, 0 }, { "Invite Friends", "engine hlmod_invite", 1, 1 } };
        hl_menu_item bad = { "x\"y", "engine q", 0, 0 };
        char *o = hl_gamemenu_add_items(menu, it, 2, "OpenOptionsDialog");
        const char *a, *bb, *c;
        CHECK(o != NULL);
        if (o) {
            a = strstr(o, "Steam Lobbies");
            bb = strstr(o, "\"engine hlmod_invite\"\n\t\t\"OnlyInGame\" \"1\"\n\t\t\"notsingle\" \"1\"");
            c = strstr(o, "\t\"18\"");
            CHECK(a && bb && c && a < bb && bb < c && strstr(o, "OpenServerBrowser") < a);
            CHECK(strstr(o, "\t\"1401\"\n\t{\n\t\t\"label\" \"Steam Lobbies\"\n\t\t\"command\" \"engine hlmod_lobbies\"\n\t}\n"));
            free(o);
        }
        o = hl_gamemenu_add_items(menu, it, 1, "NoSuchCommand"); /* -> at the end */
        CHECK(o && strstr(o, "Steam Lobbies") > strstr(o, "OpenOptionsDialog"));
        free(o);
        CHECK(hl_gamemenu_add_items(menu, &bad, 1, NULL) == NULL);
        CHECK(hl_gamemenu_add_items("no braces", it, 1, NULL) == NULL);
    }
}

int main(void)
{
    test_semver();
    test_checksums();
    test_sha256();
    test_release();
    test_menu();
    test_vdf();
    test_vfs();
    test_paths();
    test_vfs_map();
    test_migrate();
    test_iat();
    test_settings();
    test_net();
    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail ? 1 : 0;
}
