# Ontwerp (fase 1 skelet + fase 2 beeld)

Bron: het projectplan en de projectregels van de eigenaar (niet in deze repo). De Steam-build (AppID 70, buildid 15961492, protocol 48, engine-build 10210) is statisch onderzocht (fase 0) en in fase 1 en 2 echt getest in de testmodus, op een kopie van de Steam-installatie.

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

**Keuze: D, gebouwd en getest in fase 1.** De launcher zet `HLMOD_HL_DIR`, `HLMOD_MOD_ROOT`, `HLMOD_MYGAMES` en `HLMOD_MENU_FILE`. De hook (`src/hook/vfs.c`) zet IAT-hooks op de bestands-API's van elke game-module (alles onder de HL-map: `hl.exe`, `FileSystem_Stdio.dll`, `hw.dll`, `GameUI.dll`, `client.dll`, `libcef.dll`, ...; welke API's: zie de kop van `src/hook/vfs.c`). Elk pad wordt absoluut gemaakt (`GetFullPathNameW`) en gaat door `hl_vfs_map` (`src/core`, unit-getest):

| Pad onder `<HL>\` | Wordt |
|---|---|
| `hlmod\resource\GameMenu.res` | `HLMOD_MENU_FILE` als die gezet is (sinds fase 2 niet meer: het versielabel is een overlay) |
| `hlmod\userconfig.cfg` (lezen) | `My Games\...\cache\generated\userconfig.cfg` (`HLMOD_USERCFG`, zie fase 2) |
| `hlmod\SAVE\...` | `My Games\...\saves\...` |
| `qconsole.log` | `My Games\...\logs\qconsole.log` |
| `platform\config\...` | `My Games\...\config\platform\...` |
| al het andere, bij schrijven (of lezen als het daar al bestaat) | overlay `My Games\...\game\<pad>` (bv. `game\hlmod\config.cfg`) |
| `hlmod\...` bij lezen | `<modroot>\hlmod\...`; bestaat het daar niet, dan valt de engine zelf terug op `valve` (`fallback_dir`) |

De HL-map wordt dus nooit beschreven: ook verwijderen (`hl.exe` ruimt bij de start oude `.asi`/`opengl32.dll` op) en CEF-cache gaan naar de overlay. In de testmodus staat elke herschrijving in `logs\hook.log` (eerste 300), en een schrijfactie die toch in de HL-map belandt wordt altijd gelogd als `WARNING`.
Register: `HKCU\Software\Valve\Half-Life\...` gaat naar een eigen hive `My Games\...\config\registry.hiv` (`RegLoadAppKey`), via hooks op `RegCreateKeyExA`/`RegOpenKeyExA`/`RegOpenKeyA`. De eigen HL-instellingen van de speler blijven onaangeraakt.
Getest: menu en map `c1a0` laden met `-game hlmod` (assets en `hl.dll`/`client.dll` uit `valve`), vensternaam "Half-Life (mod)", test-install na de runs gelijk aan de vanilla, `HKCU\Software\Valve\Half-Life` bestaat nog steeds niet.
Nog open (fase 3): migratie uit bestaande `valve\SAVE`, screenshots/demo's in eigen submappen, Steam Cloud van AppID 70, `OpenFile`/`CreateFileMappingA` in `hw.dll` (niet gehaakt, niet gezien in tests).
Terugvaloptie als D tegenvalt: B zonder hardlinks, of A met uitdrukkelijk akkoord van de eigenaar.

## Versie in het hoofdmenu (AGENTS.md 5.3)

Fase 1 voegde een item toe aan een gegenereerde `GameMenu.res`; dat was even groot als de andere menu-items en oogde klikbaar. **Sinds fase 2** tekent de hook het label zelf, klein en niet-klikbaar, rechtsonder in het venster (`src/hook/engine.c`, `draw_label`):
- hook op `SDL_GL_SwapWindow` in `hw.dll`: vlak voor elke swap tekent hij `HLMOD_MENU_LABEL` (`mod v0.2.0-dev+hash` of `mod v0.2.0 (hash)`, uit `build.ps1`) met `wglUseFontBitmaps` (Tahoma, hoogte/60 px, min. 11 px), lichtgrijs met schaduw;
- alle GL-state wordt bewaard en hersteld (`glPushAttrib`/`glPushClientAttrib`, matrices, `glUseProgram(0)`, standaard-framebuffer), en de fontlijsten worden opnieuw gemaakt als de GL-context of de vensterhoogte verandert;
- zichtbaar in het hoofdmenu (geen map geladen) en als het menu/de console over het spel staat (client.dll heeft `IN_DeactivateMouse` geroepen); tijdens het spelen niet. `HLMOD_LABEL=always|off` overschrijft dat;
- getest met een screenshot van alleen het spelvenster: label rechtsonder, het menu zelf is ongewijzigd (geen extra item).

`hl_gamemenu_add_version` (core) en de `GameMenu.res`-regel in de bestandslaag blijven bestaan voor latere menu-items (fase 5: lobby-browser), maar de launcher gebruikt ze nu niet.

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
- opdrachtregel `-steam -game hlmod -windowed -width 1280 -height 720 -forceres -nosound -nojoy -novid -condebug -nomousegrab +m_rawinput 0` (andere grootte met `--width/--height`; `--borderless` geeft `-noborder`, fullscreen nooit); eigen map `My Games\Half-Life-test\` (ook eigen register-hive);
- hook: `ClipCursor`, `SetCursorPos` (virtuele cursor: `GetCursorPos` geeft de laatst "gezette" positie, dus geen view-drift en de echte cursor beweegt niet), `SetCapture`, `RegisterRawInputDevices`, low-level `SetWindowsHookEx`, `SetForegroundWindow`/`SetActiveWindow`/`SetFocus`, `SystemParametersInfoA(SPI_SETMOUSE...)`, `SDL_SetRelativeMouseMode`/`SDL_SetWindowGrab`/`SDL_WarpMouseInWindow`/`SDL_GetRelativeMouseState` worden geneutraliseerd; `ShowWindow` toont zonder activeren en zet het venster onderaan de z-volgorde; `SetWindowPos` krijgt `SWP_NOACTIVATE`; `waveOutOpen`/`waveInOpen` falen;
- launcher: dempt elke audiosessie van het proces (Windows onthoudt dat per exe-pad), controleert elke 250 ms dat het spel nooit het voorgrondvenster wordt en de cursor niet geklemd is, maakt met `--capture` een `PrintWindow` van **alleen** het spelvenster, stuurt na `--quit-after` seconden `WM_CLOSE` en beëindigt het proces (eigen PID) als het na 20 s nog draait.
- `--script <bestand>` (alleen in de testmodus): regels `[L]<seconden> <console-commando>`, vanaf het eerste frame of (met `L`) vanaf het eerste frame met een geladen map. De hook voert ze uit via de engine (`ClientCmd`), nooit via toetsenbord- of muisinvoer. Eigen commando's: `hlmod_measure <naam>|off` (per frame: wandtijd, frame, client-tijd, positie van de speler naar `logs\measure-<naam>.csv`) en `hlmod_log <tekst>`.
- Afsluiten: zie "Afsluitcrash" hieronder; `WM_CLOSE` wordt nu `quit`.

## Fase 2: beeld (AGENTS.md 5.1)

### Engine-koppeling (`src/hook/engine.c`)

Alleen in `hw.dll` worden vier imports gehaakt: `GetProcAddress`, `SDL_CreateWindow`, `SDL_GL_SwapWindow` en `glOrtho`. Als de engine `client.dll` koppelt (de export `F`, of losse namen), geeft de hook wrappers terug voor `Initialize`, `HUD_Redraw` en `IN_Activate/DeactivateMouse`. `Initialize` levert de functietabel van de engine (`cl_enginefunc_t`; indexen uit de HLSDK, `engine/APIProxy.h`). Elke gebruikte slot moet naar `hw.dll` wijzen, anders blijven de engine-functies uit. `client.dll` zelf wordt niet gewijzigd en er zit geen SDK-code in de repo.

### Afsluitcrash (WM_CLOSE met een geladen map)

- **Symptoom (fase 1):** venster sluiten terwijl een map geladen is, eindigt in `GameOverlayRenderer.dll` (Steam-overlay) met `0xC0000409`. In de debugger: eerst `Assertion Failed: Illegal termination of worker thread 'CFileWriterThread'` (tier0), daarna op de hoofdthread `int 0x29` met `STATUS_FATAL_APP_EXIT` (0x40000015) ernaast. Dat is het `abort()`-pad van de CRT in de overlay-DLL.
- **Metingen:**

  | Run | Uitkomst |
  |---|---|
  | map geladen, console-`quit` (cfg) | exit 0 |
  | map geladen, `WM_CLOSE`, fix uit (`HLMOD_NO_CLOSEFIX=1`) | `0xC0000409` (gereproduceerd) |
  | map geladen, `disconnect`, daarna `WM_CLOSE` | exit 0 |
  | hoofdmenu, `WM_CLOSE` | exit 0 |
  | map geladen, `WM_CLOSE` met fix | exit 0 (meerdere keren) |

- **Oorzaak:** in alle runs zijn dezelfde hooks actief, en de crash hangt alleen af van het afsluitpad. Het `WM_CLOSE`-pad van de engine stopt het proces terwijl de worker-thread van de (listen-)server nog draait. De thread wordt daarbij hard beëindigd, en de overlay roept bij het opruimen `abort()`. Ligt dit aan onze hooks? Waarschijnlijk niet: met dezelfde hooks gaat `quit` wel goed. Een run zonder hooks is niet gedaan: dan schrijft de game in de HL-map en het echte register. Ook de invoer-guards zijn niet uitgezet, want de testregels (geen focus, geen muis) verbieden dat. Dat dit gedrag ook in vanilla zit, is dus niet bewezen.
- **Fix/workaround:** de hook subclasst het SDL-venster. Een `WM_CLOSE` (ook Alt+F4 en het kruisje) wordt `ClientCmd("quit")`, hetzelfde als Quit in het menu. Komt er meer dan 5 s na die `quit` nog een `WM_CLOSE` (de engine hangt), dan gaat die gewoon door naar SDL. Zonder engine-koppeling blijft alles zoals het was.

### Resolutie, ultrawide, venster-modus

- De launcher-instellingen staan in `My Games\Half-Life\config\launcher.json`: `mode` (`windowed`/`borderless`/`fullscreen`, standaard `borderless`), `width`/`height` (0 = bureaubladresolutie; bij `windowed` de eigen instelling van de engine), `fps_max`, `hud_scale` en `vsync`. Opties op de opdrachtregel (`--windowed --borderless --fullscreen --width --height --fps-max --hud-scale --vsync`) worden daar onthouden (in de testmodus in het testprofiel; nooit met `--dry-run`).
- Naar de engine: `-windowed`, `-windowed -noborder` (borderless) of `-fullscreen`, plus `-width/-height`. Bij windowed en borderless komt er ook `-forceres` bij. Zonder `-forceres` maakt de engine een venster van 1280x548 1280x1024 (hij kiest de dichtstbijzijnde displaymodus); met `-forceres` krijg je precies 1280x548. De testmodus is altijd windowed (≤ 1280x720, of de opgegeven maat), nooit fullscreen.
- **FOV:** de Steam-build heeft `gl_widescreen_yfov 1` (Hor+). Getest op 1280x720, 1280x548 (21:9) en 1280x360 (32:9) in c1a0: het verticale beeld blijft gelijk en de zijkanten worden breder. Een object in het midden schaalt met de vensterhoogte (75 px bij 360, 150 px bij 720). Een eigen FOV-correctie is daarom niet nodig. Bij 21:9 is het viewmodel (koevoet) onderaan wat afgesneden; dat is het eigen viewmodel-FOV van de engine.
- **Getest:** windowed 1280x720/1280x548/1280x360 en borderless 1280x720 (screenshot zonder rand). Fullscreen en echte 1440p/4K zijn niet getest; dat mag niet in de testmodus en er is geen tweede scherm.

### HUD-schaling

- `hud_scale` bestaat niet, maar de `client.dll` van de Steam-build kiest zelf een spriteset op basis van de schermmaat (HLSDK `cl_dll/hud.cpp`):
  - 640-set tot 720 hoog;
  - 1280-set (2x) vanaf 1280 breed en boven 720 hoog;
  - 2560-set (4x) boven 2560x1600.

  `valve\sprites\hud.txt` heeft die drie sets. Tot en met 4K is de HUD dus al leesbaar.
- Daarbovenop zit een **eigen schaling** in de hook (`hud_scale` in `launcher.json`):
  - de client krijgt via `GetScreenInfo` een virtueel scherm van (b/s, h/s);
  - tijdens `HUD_Redraw` wordt de 2D-projectie (`glOrtho`) s keer vergroot;
  - `SPR_EnableScissor` wordt terug naar echte pixels gerekend.
- `hud_scale 0` (auto) mikt op ongeveer h/540 keer de 640-set, min wat de client al doet. Dat geeft 1 (uit) tot en met 4K en 2 bij 8K. Met 2..8 kies je de factor zelf; 1 zet de schaling uit.
- Getest met `--hud-scale 2` op 1280x720: gezondheid, armor (gedeeltelijk gevuld via scissor), ammo en zaklamp staan 2x zo groot op de juiste plek.
- Niet getest: HUD-teksten (berichten, chat), de pickup-geschiedenis en VGUI1-panelen (scoreboard in multiplayer). Die rekenen ook met het virtuele scherm. Als de engine ze met een eigen projectie tekent, komen ze op de verkeerde plek. Zet dan `hud_scale 1`.

### Hoge framerate en spelsnelheid

- Zet je `+fps_max` op de opdrachtregel, dan overschrijft `config.cfg` het daarna weer (gemeten: steeds 100 fps).
- Daarom maakt de launcher bij elke start `cache\generated\userconfig.cfg`, en de bestandslaag geeft dat bestand terug voor `hlmod\userconfig.cfg`. De engine voert het **na** `config.cfg` uit. Erin staan:
  - `fps_override 1`;
  - `fps_max` (0 = verversingsfrequentie van het scherm, min. 60; 1000 = praktisch ongecapt);
  - eventueel `gl_vsync`;
  - daarna de eigen regels van de speler uit `config\userconfig.cfg`.
- **Meting** (testmap c1a0, `sv_cheats 1`, `impulse 101`, zelfde script met wandtijden, `--vsync 0`, venster op de achtergrond):

  | fps_max | gemeten fps | client-tijd / wandtijd | sprong (hoogte / luchttijd) | achteruit lopen |
  |---|---|---|---|---|
  | 60 | 60.5 | 1.0000 | 45.0 u / 0.634-0.645 s | 320.0 u/s |
  | 144 | 143.8 | 1.0000 | 45.0 u / 0.651-0.652 s | 319.8 u/s |
  | 240 | 239.8 | 1.0000 | 45.0 u / 0.657-0.658 s | 319.7 u/s |
  | 1000 | 871 | 1.0000 | 45.0 u / 0.660-0.661 s | 320.1 u/s |

- **Uitkomst:** spelklok, spronghoogte en loopsnelheid (`sv_maxspeed` 320) zijn gelijk bij 60 tot ~870 fps. De luchttijd wijkt minder dan 30 ms af, binnen één frame bij 60 fps (16.7 ms) plus de meetkorrel. Vooruit lopen botste na ~140 units tegen iets; de afstand was wel bij elke fps gelijk (139.5-140.0 u).
- **Beperkingen:**
  - posities komen uit `curstate` (wat de lokale listen-server stuurt);
  - alleen singleplayer; niet gemeten op een server met een andere tickrate;
  - geen wrijving/glijden en geen ladders gemeten.
- De vaste sub-step die het plan voorstelde, is daarom nu niet nodig.

### DPI

- `hl.exe` heeft geen DPI-instelling in zijn manifest. De hook roept in `DllMain` (vóór het eerste venster) `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)` aan.
- In alle runs stond het proces al op per-monitor (`awareness before: 2`) en gaf de aanroep `ERROR_ACCESS_DENIED`. De bron daarvan is niet gevonden: geen manifest en geen compat-laag in het register.
- Het gamevenster meldt in elke run `DPI awareness 2`. De launcher heeft zelf een PerMonitorV2-manifest.
- Dit scherm draait op 96 dpi (100%), dus het verschil in scherpte bij schaling is hier niet te zien.

## Status van de `TODO(steam-vanilla)`-lijst (fase 1)

1. `twofly.json`: echte SHA-256's ingevuld (`hl.exe`, `hw.dll`, `FileSystem_Stdio.dll`, `valve/liblist.gam`) + `steam_buildid`. **Klaar.**
2. `liblist.gam`: sleutels van `valve\liblist.gam` overgenomen; `-game hlmod` + `fallback_dir "valve"` werkt (menu, map, `hl.dll`/`client.dll` uit `valve`). **Klaar.**
3. VFS-hook (optie D): gebouwd en getest, zie boven. **Klaar** (fase-3-punten open).
4. Steam-bounce: wel, maar in `hl.exe` zelf; opgelost met `-steam`. **Klaar.**
5. Injectie in een gesuspendeerd proces: werkt. **Klaar.**
6. Versie in het menu: in fase 2 vervangen door het kleine label (zie boven); `-noborder` is in fase 2 getest. **Klaar.**
7. Testmodus: geen focus, geen capture, auto-sluiten, alleen-venster-screenshot. **Klaar**; het crashpunt bij sluiten is in fase 2 opgelost (zie "Afsluitcrash").
8. Icoon: **open** (repack).

## Nog niet gedaan

Volledige fase 3 (migratie, Steam Cloud), Steam-lobbies, `client.dll`/`hl.dll` uit de SDK, repack, TwoFly-issue (pas bij de eerste speelbare release).
