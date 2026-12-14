/* Unit tests for hlmod_core + the IAT hook. No network, no game needed.
 * Build & run: build.ps1 -Test */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hlmod_core.h"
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

static int fake_exists(const wchar_t *p) { return wcsstr(p, L"\\game\\hlmod\\config.cfg") != NULL; }

static void test_vfs_map(void)
{
    wchar_t o[MAX_PATH];
    hl_vfs_cfg c = { L"D:\\HL", L"C:\\Mod", L"C:\\MG\\cache\\generated\\GameMenu.res", L"C:\\MG" };
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\liblist.gam", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\Mod\\hlmod\\liblist.gam"));
    CHECK(hl_vfs_map(L"d:/hl/hlmod", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\Mod\\hlmod"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\resource\\gamemenu.res", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, c.menu));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\SAVE\\quick.sav", &c, 1, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\saves\\quick.sav"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\SAVE", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\saves"));
    CHECK(hl_vfs_map(L"D:\\HL\\qconsole.log", &c, 1, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\logs\\qconsole.log"));
    CHECK(hl_vfs_map(L"D:\\HL\\platform\\config\\ServerBrowser.vdf", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\config\\platform\\ServerBrowser.vdf"));
    CHECK(hl_vfs_map(L"D:\\HL\\platform\\config", &c, 1, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\config\\platform"));
    /* writes never reach the HL dir: overlay */
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\config.cfg", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\game\\hlmod\\config.cfg"));
    CHECK(hl_vfs_map(L"D:\\HL\\mssv29.asi", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\game\\mssv29.asi"));
    CHECK(hl_vfs_map(L"D:\\HL\\valve\\SAVE\\x.sav", &c, 1, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\game\\valve\\SAVE\\x.sav"));
    /* reads: overlay first if it exists, then mod, then vanilla (unchanged) */
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\config.cfg", &c, 0, fake_exists, o, MAX_PATH) && !wcscmp(o, L"C:\\MG\\game\\hlmod\\config.cfg"));
    CHECK(hl_vfs_map(L"D:\\HL\\hlmod\\config.cfg", &c, 0, NULL, o, MAX_PATH) && !wcscmp(o, L"C:\\Mod\\hlmod\\config.cfg"));
    CHECK(!hl_vfs_map(L"D:\\HL\\valve\\gfx.wad", &c, 0, fake_exists, o, MAX_PATH));
    CHECK(!hl_vfs_map(L"D:\\HL\\hlmodx\\a", &c, 0, fake_exists, o, MAX_PATH));
    CHECK(!hl_vfs_map(L"D:\\HL2\\hlmod\\a", &c, 1, fake_exists, o, MAX_PATH));
    CHECK(!hl_vfs_map(L"D:\\HL", &c, 1, fake_exists, o, MAX_PATH));
    CHECK(!hl_vfs_map(L"D:\\HL\\hlmod\\a", &c, 1, NULL, o, 8));                  /* buffer too small */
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
    test_iat();
    printf("%d checks, %d failed\n", g_run, g_fail);
    return g_fail ? 1 : 0;
}
