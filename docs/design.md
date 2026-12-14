# Ontwerp fase 1 (skelet)

Bron: `half-life\work\plan.md`, AGENTS.md. De Steam-build (AppID 70, buildid 15961492, protocol 48, engine-build 10210) is onderzocht in `half-life\work\fase0-steam-build.md` en in fase 1 echt getest (testmodus, kopie in `work\test-install\`).

## Toolchain

llvm-mingw (clang 23, `i686-w64-mingw32`, statisch gelinkt, UCRT). Gekozen boven zig cc omdat `windres` (versie-info + PerMonitorV2-manifest) en de Windows-headers (WinHTTP, BCrypt) meekomen. MSVC en cmake zijn er niet. Launcher en hook-DLL zijn x86, want `hl.exe` is 32-bit. De Steamworks SDK wordt in fase 1 niet gebruikt (komt bij fase 5).

## Waar komt de gamemap `hlmod` te staan?

`hl.exe -game hlmod` zoekt `<basedir>\hlmod`; basedir is de map van `hl.exe`. De vanilla-map mag niet gewijzigd worden.

| Optie | Voor | Tegen |
|---|---|---|
| A. Junction/symlink `<HL>\hlmod` naar de mod | simpel | wijzigt de vanilla-map (verboden) |
| B. Schaduwmap in My Games met junctions + hardlinks naar `hl.exe`, `valve\`, ... | engine ziet gewoon een gamemap | bestanden kunnen niet via junction (hardlink alleen op dezelfde schijf, symlink vraagt rechten); `hl.exe` draait niet meer op zijn plek (steam_api, DRM) |
| C. `-basedir` naar een andere map | geen hook nodig | verplaatst alles, niet alleen de gamemap |
| **D. Virtuele bestandslaag in de hook** | vanilla onaangetast, `hl.exe` draait op zijn plek, past bij fase 3 (state naar My Games) | hook op bestands-API's nodig |

**Keuze: D, gebouwd en getest in fase 1.** De launcher zet `HLMOD_HL_DIR`, `HLMOD_MOD_ROOT`, `HLMOD_MYGAMES` en `HLMOD_MENU_FILE`. De hook (`src/hook/vfs.c`) zet IAT-hooks op de bestands-API's van elke game-module (alles onder de HL-map: `hl.exe`, `FileSystem_Stdio.dll`, `hw.dll`, `GameUI.dll`, `client.dll`, `libcef.dll`, ...; welke API's: `work\fase0-steam-build.md`). Elk pad wordt absoluut gemaakt (`GetFullPathNameW`) en gaat door `hl_vfs_map` (`src/core`, unit-getest):

| Pad onder `<HL>\` | Wordt |
|---|---|
| `hlmod\resource\GameMenu.res` | `My Games\...\cache\generated\GameMenu.res` |
| `hlmod\SAVE\...` | `My Games\...\saves\...` |
| `qconsole.log` | `My Games\...\logs\qconsole.log` |
| `platform\config\...` | `My Games\...\config\platform\...` |
| al het andere, bij schrijven (of lezen als het daar al bestaat) | overlay `My Games\...\game\<pad>` (bv. `game\hlmod\config.cfg`) |
| `hlmod\...` bij lezen | `<modroot>\hlmod\...`; bestaat het daar niet, dan valt de engine zelf terug op `valve` (`fallback_dir`) |

De HL-map wordt dus nooit beschreven: ook verwijderen (`hl.exe` ruimt bij de start oude `.asi`/`opengl32.dll` op) en CEF-cache gaan naar de overlay. In de testmodus staat elke herschrijving in `logs\hook.log` (eerste 300), en een schrijfactie die toch in de HL-map belandt wordt altijd gelogd als `WARNING`.
Register: `HKCU\Software\Valve\Half-Life\...` gaat naar een eigen hive `My Games\...\config\registry.hiv` (`RegLoadAppKey`), via hooks op `RegCreateKeyExA`/`RegOpenKeyExA`/`RegOpenKeyA`. Peters eigen HL-instellingen blijven onaangeraakt.
Getest: menu en map `c1a0` laden met `-game hlmod` (assets en `hl.dll`/`client.dll` uit `valve`), vensternaam "Half-Life (mod)", test-install na de runs gelijk aan de vanilla, `HKCU\Software\Valve\Half-Life` bestaat nog steeds niet.
Nog open (fase 3): migratie uit bestaande `valve\SAVE`, screenshots/demo's in eigen submappen, Steam Cloud van AppID 70, `OpenFile`/`CreateFileMappingA` in `hw.dll` (niet gehaakt, niet gezien in tests).
Terugvaloptie als D tegenvalt: B zonder hardlinks, of A met uitdrukkelijk akkoord van Peter.

## Versie in het hoofdmenu

Geen Valve-origineel in de repo. De launcher leest bij elke start `<HL>\valve\resource\GameMenu.res` (alleen lezen), voegt een item zonder commando met `HLMOD_MENU_LABEL` toe (`mod v0.1.0-dev+hash` of `mod v0.1.0 (hash)`, gemaakt door `build.ps1` uit `VERSION` + git-hash) en schrijft het resultaat naar `My Games\Half-Life\cache\generated\GameMenu.res`. De VFS-hook geeft dat bestand terug voor `hlmod\resource\GameMenu.res`. Getest (screenshot van alleen het spelvenster): het item staat onderaan het hoofdmenu, even groot en in dezelfde kleur als de andere items; de nettere variant (klein VGUI2-label) volgt in fase 5.

## Updater (AGENTS.md sectie 6)

`GET api.github.com/repos/patatties/half-life-online/releases/latest` (WinHTTP, 3 s) -> semver-vergelijking met `VERSION` -> `checksums.txt` ophalen -> zip (`half-life-online-*.zip`) naar het geheugen, SHA-256 (BCrypt) vergelijken -> pas dan naar `My Games\Half-Life\cache\update\`, uitpakken met `tar.exe` van Windows naar een staging-map -> bestanden installeren in de mod-root (bestaand bestand wordt `*.old`, rollback bij een fout) -> launcher start zichzelf opnieuw met `--updated` -> `.old`-bestanden worden bij de volgende start opgeruimd. Offline of fout = gewoon starten. Downloads alleen van `https://github.com/patatties/half-life-online/releases/download/`. De `checksums.txt` komt uit dezelfde release, dus dit beschermt tegen kapotte of aangepaste downloads, niet tegen een gekaapte release.
Voor tests: `HLMOD_UPDATE_API=http://127.0.0.1:<poort>` (alleen localhost wordt geaccepteerd). Statusregels staan in `logs\launcher.log` met voorvoegsel `update:` (het plan noemde `update.log`; een apart bestand kan later).

## Start en injectie

- De launcher start `hl.exe -steam -game hlmod ...`. Zonder `-steam` geeft `hl.exe` de start door aan Steam (`-applaunch 70`, via `HKCU\Software\Valve\Steam\TempAppCmdLine`) en stopt hij; dan zou Steam de echte installatie starten. `SteamAPI_RestartAppIfNecessary` wordt niet gebruikt. `SteamAppId`/`SteamGameId`=70 staan in de omgeving; Steam moet draaien.
- `CreateProcess(CREATE_SUSPENDED)` + `LoadLibraryW` via `CreateRemoteThread`, daarna hervatten: **werkt** op deze build (Windows 11). De remote thread doet zelf de loader-initialisatie, dus de IAT van `hl.exe` is al gevuld als `DllMain` draait.
- `DllMain` haakt alleen `LoadLibrary*` in de IAT van `hl.exe`. Na elke `LoadLibrary` worden nieuwe game-modules meteen gehaakt (en hun `LoadLibrary*` ook), dus vóór de engine ze gebruikt: `filesystem_stdio.dll`, `hw.dll` + SDL2/vgui/steam_api, later `client.dll`, `GameUI.dll`, `hl.dll`. Een thread (500 ms) vangt modules die anders binnenkomen.
- Beperking van IAT-hooks: `GetProcAddress`-pointers worden gemist, en een compiler kan de import-lading buiten een lus hijsen (zie `tests/hook_smoke.c`).

## Testmodus (AGENTS.md sectie 8)

`hlmod.exe --test [--quit-after <s>] [--capture <bmp>] [-- <hl-opties>]`:
- opdrachtregel `-steam -game hlmod -windowed -width 1280 -height 720 -nosound -nojoy -novid -condebug -nomousegrab +m_rawinput 0`; eigen map `My Games\Half-Life-test\` (ook eigen register-hive);
- hook: `ClipCursor`, `SetCursorPos` (virtuele cursor: `GetCursorPos` geeft de laatst "gezette" positie, dus geen view-drift en de echte cursor beweegt niet), `SetCapture`, `RegisterRawInputDevices`, low-level `SetWindowsHookEx`, `SetForegroundWindow`/`SetActiveWindow`/`SetFocus`, `SystemParametersInfoA(SPI_SETMOUSE...)`, `SDL_SetRelativeMouseMode`/`SDL_SetWindowGrab`/`SDL_WarpMouseInWindow`/`SDL_GetRelativeMouseState` worden geneutraliseerd; `ShowWindow` toont zonder activeren en zet het venster onderaan de z-volgorde; `SetWindowPos` krijgt `SWP_NOACTIVATE`; `waveOutOpen`/`waveInOpen` falen;
- launcher: dempt elke audiosessie van het proces (Windows onthoudt dat per exe-pad), controleert elke 250 ms dat het spel nooit het voorgrondvenster wordt en de cursor niet geklemd is, maakt met `--capture` een `PrintWindow` van **alleen** het spelvenster, stuurt na `--quit-after` seconden `WM_CLOSE` en beëindigt het proces (eigen PID) als het na 20 s nog draait.
- Bekend: `WM_CLOSE` terwijl er een map geladen is, laat het proces bij het afsluiten crashen in `GameOverlayRenderer.dll` (Steam-overlay, `__fastfail`, exit `0xC0000409`). Eerst `disconnect` (bv. met een cfg met `wait`-aliassen) en dan sluiten geeft exit 0. Niet nagegaan of vanilla dit ook doet.

## Status van de `TODO(steam-vanilla)`-lijst (fase 1)

1. `twofly.json`: echte SHA-256's ingevuld (`hl.exe`, `hw.dll`, `FileSystem_Stdio.dll`, `valve/liblist.gam`) + `steam_buildid`. **Klaar.**
2. `liblist.gam`: sleutels van `valve\liblist.gam` overgenomen; `-game hlmod` + `fallback_dir "valve"` werkt (menu, map, `hl.dll`/`client.dll` uit `valve`). **Klaar.**
3. VFS-hook (optie D): gebouwd en getest, zie boven. **Klaar** (fase-3-punten open).
4. Steam-bounce: wel, maar in `hl.exe` zelf; opgelost met `-steam`. **Klaar.**
5. Injectie in een gesuspendeerd proces: werkt. **Klaar.**
6. `GameMenu.res`-item zichtbaar (screenshot); opties bestaan en werken (`-windowed`, `-width/-height`, `-nosound`, `-nojoy`, `+m_rawinput`; `-noborder` bestaat, niet getest). **Klaar**, behalve: het item oogt klikbaar (klikken niet getest, er is geen invoer in de testmodus).
7. Testmodus: geen focus, geen capture, auto-sluiten, alleen-venster-screenshot. **Klaar**, met het bekende crashpunt hierboven.
8. Icoon: **open** (repack).

## Niet in dit skelet

DPI, Hor+-FOV, HUD-schaling, volledige fase 3 (migratie, Steam Cloud), Steam-lobbies, `client.dll`/`hl.dll` uit de SDK, repack, licentiebestand (keuze van Peter; zie plan sectie A), TwoFly-issue (pas bij de eerste speelbare release).
