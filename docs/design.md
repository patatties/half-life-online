# Ontwerp (fase 1 skelet, fase 2 beeld, fase 3 opslag, fase 5 multiplayer, fase 6 repack, fase 7 TwoFly, fase 8 testmodus)

Bron: het projectplan en de projectregels van de eigenaar (niet in deze repo). De Steam-build (AppID 70, buildid 15961492, protocol 48, engine-build 10210) is statisch onderzocht (fase 0) en in fase 1 en 2 echt getest in de testmodus, op een kopie van de Steam-installatie.

## Toolchain

llvm-mingw (clang 23, `i686-w64-mingw32`, statisch gelinkt, UCRT). Gekozen boven zig cc omdat `windres` (versie-info + PerMonitorV2-manifest) en de Windows-headers (WinHTTP, BCrypt) meekomen. MSVC en cmake zijn er niet. Launcher en hook-DLL zijn x86, want `hl.exe` is 32-bit. Er zit geen Steamworks SDK in de build: fase 5 gebruikt de flat API van de `steam_api.dll` die Half-Life zelf meelevert (`GetProcAddress`, zie "Fase 5").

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
| `hlmod\resource\GameMenu.res` | `HLMOD_MENU_FILE` als die gezet is (sinds fase 5: `cache\generated\GameMenu.res` met de lobby-items) |
| `hlmod\userconfig.cfg` (lezen) | `My Games\...\cache\generated\userconfig.cfg` (`HLMOD_USERCFG`, zie fase 2) |
| `hlmod\SAVE\...` | `My Games\...\saves\...` |
| `hlmod\*.cfg` (o.a. `config.cfg`, `writecfg`), `voice_ban.dt`, `tempdecal.wad` (gekozen spray) | `config\<naam>` |
| `hlmod\custom.hpk` (+ tijdelijke `custom.hp2`) | `cache\<naam>` |
| `hlmod\*.dem` (demo's) | `saves\demos\<naam>` |
| `hlmod\*.bmp`, `hlmod\*.tga` (screenshots) | `saves\screenshots\<naam>` |
| `qconsole.log`, `debug.log` | `logs\<naam>` |
| `platform\config\...` | `config\platform\...` |
| `htmlcache\...` (CEF) | `cache\htmlcache\...` |
| `<x>_downloads\...` | `cache\downloads\<x>_downloads\...` |
| al het andere | `cache\overlay\<pad>` (bv. `hl.exe` ruimt bij de start oude `.asi`/`opengl32.dll` op; `hlmod\maps\graphs\`) |
| `hlmod\...` bij lezen | `<modroot>\hlmod\...`; bestaat het daar niet, dan valt de engine zelf terug op `valve` (`fallback_dir`) |

Alle doelen staan in `My Games\Half-Life\` (testmodus: `Half-Life-test\`), in `config\`, `saves\`, `logs\` of `cache\` (AGENTS.md 5.4). Behalve `SAVE`, de logs, `platform\config` en `htmlcache` werken de regels als overlay: schrijven gaat altijd naar My Games, lezen alleen als het bestand daar al bestaat (anders de mod of vanilla). De HL-map wordt nooit beschreven. Een schrijfactie in de HL-map die geen My Games-pad krijgt (alleen bij een te lang pad), wordt geweigerd en gelogd als `REFUSED`. In de testmodus staan de eerste 300 herschrijvingen in `logs\hook.log`.
Register: `HKCU\Software\Valve\Half-Life\...` gaat naar een eigen hive `My Games\...\config\registry.hiv` (`RegLoadAppKey`), via hooks op `RegCreateKeyExA`/`RegOpenKeyExA`/`RegOpenKeyA`. De eigen HL-instellingen van de speler blijven onaangeraakt.
Getest: menu en map `c1a0` laden met `-game hlmod` (assets en `hl.dll`/`client.dll` uit `valve`), vensternaam "Half-Life (mod)", test-install na de runs gelijk aan de vanilla, `HKCU\Software\Valve\Half-Life` bestaat nog steeds niet. Fase 3: zie "Fase 3: opslag en stateless" hieronder.
Terugvaloptie als D tegenvalt: B zonder hardlinks, of A met uitdrukkelijk akkoord van de eigenaar.

## Versie in het hoofdmenu (AGENTS.md 5.3)

Fase 1 voegde een item toe aan een gegenereerde `GameMenu.res`; dat was even groot als de andere menu-items en oogde klikbaar. **Sinds fase 2** tekent de hook het label zelf, klein en niet-klikbaar, rechtsonder in het venster (`src/hook/engine.c`, `draw_label`):
- hook op `SDL_GL_SwapWindow` in `hw.dll`: vlak voor elke swap tekent hij `HLMOD_MENU_LABEL` (`mod v0.2.0-dev+hash` of `mod v0.2.0 (hash)`, uit `build.ps1`) met `wglUseFontBitmaps` (Tahoma, hoogte/60 px, min. 11 px), lichtgrijs met schaduw;
- alle GL-state wordt bewaard en hersteld (`glPushAttrib`/`glPushClientAttrib`, matrices, `glUseProgram(0)`, standaard-framebuffer), en de fontlijsten worden opnieuw gemaakt als de GL-context of de vensterhoogte verandert;
- zichtbaar in het hoofdmenu (geen map geladen) en als het menu/de console over het spel staat (client.dll heeft `IN_DeactivateMouse` geroepen); tijdens het spelen niet. `HLMOD_LABEL=always|off` overschrijft dat;
- getest met een screenshot van alleen het spelvenster: label rechtsonder, het menu zelf is ongewijzigd (geen extra item).

Sinds fase 5 gebruikt de launcher de `GameMenu.res`-regel van de bestandslaag weer, voor twee menu-items (zie "Fase 5"); `hl_gamemenu_add_version` wordt niet meer gebruikt.

## Updater (AGENTS.md sectie 6)

`GET api.github.com/repos/patatties/half-life-online/releases/latest` (WinHTTP, 3 s) -> semver-vergelijking met `VERSION` -> `checksums.txt` ophalen -> zip (`half-life-online-*.zip`) naar het geheugen, SHA-256 (BCrypt) vergelijken -> pas dan naar `My Games\Half-Life\cache\update\`, uitpakken met `tar.exe` van Windows naar een staging-map -> bestanden installeren in de mod-root (bestaand bestand wordt `*.old`, rollback bij een fout) -> launcher start zichzelf opnieuw met `--updated` -> `.old`-bestanden worden bij de volgende start opgeruimd. Offline of fout = gewoon starten. Downloads alleen van `https://github.com/patatties/half-life-online/releases/download/`. De `checksums.txt` komt uit dezelfde release, dus dit beschermt tegen kapotte of aangepaste downloads, niet tegen een gekaapte release.
Voor tests: `HLMOD_UPDATE_API=http://127.0.0.1:<poort>` (alleen localhost wordt geaccepteerd). Statusregels staan in `logs\launcher.log` met voorvoegsel `update:` (het plan noemde `update.log`; een apart bestand kan later).

## Start en injectie

- De launcher start `hl.exe -steam -game hlmod ...`. Zonder `-steam` geeft `hl.exe` de start door aan Steam (`-applaunch 70`, via `HKCU\Software\Valve\Steam\TempAppCmdLine`) en stopt hij; dan zou Steam de echte installatie starten. `SteamAPI_RestartAppIfNecessary` wordt niet gebruikt. `SteamAppId`/`SteamGameId`=70 staan in de omgeving; Steam moet draaien.
- `CreateProcess(CREATE_SUSPENDED)` + `LoadLibraryW` via `CreateRemoteThread`, daarna hervatten: **werkt** op deze build (Windows 11). De remote thread doet zelf de loader-initialisatie, dus de IAT van `hl.exe` is al gevuld als `DllMain` draait.
- `DllMain` haakt alleen `LoadLibrary*` in de IAT van `hl.exe`. Na elke `LoadLibrary` worden nieuwe game-modules meteen gehaakt (en hun `LoadLibrary*` ook), dus vóór de engine ze gebruikt: `filesystem_stdio.dll`, `hw.dll` + SDL2/vgui/steam_api, later `client.dll`, `GameUI.dll`, `hl.dll`. Een thread (500 ms) vangt modules die anders binnenkomen.
- Beperking van IAT-hooks: `GetProcAddress`-pointers worden gemist, en een compiler kan de import-lading buiten een lus hijsen (zie `tests/hook_smoke.c`).

## Testmodus (AGENTS.md sectie 8)

`hlmod.exe --test [--quit-after <s>] [--capture <bmp>] [-- <hl-opties>]` (fase 8: `--test` is exact `--test --windowed --mute --no-input-capture`; opties per stuk staan in de README; de repack-stub `Half-Life.exe --test ...` geeft ze ongewijzigd door aan `hlmod.exe`):
- opdrachtregel `-steam -game hlmod -windowed -width 1280 -height 720 -forceres -nosound -nojoy -novid -condebug -nomousegrab +m_rawinput 0` (andere grootte met `--width/--height`; `--borderless` geeft `-noborder`, fullscreen nooit); eigen map `My Games\Half-Life-test\` (ook eigen register-hive);
- hook: `ClipCursor`, `SetCursorPos` (virtuele cursor: `GetCursorPos` geeft de laatst "gezette" positie, dus geen view-drift en de echte cursor beweegt niet), `SetCapture`, `RegisterRawInputDevices`, low-level `SetWindowsHookEx`, `SetForegroundWindow`/`SetActiveWindow`/`SetFocus`, `SystemParametersInfoA(SPI_SETMOUSE...)`, `SDL_SetRelativeMouseMode`/`SDL_SetWindowGrab`/`SDL_WarpMouseInWindow`/`SDL_GetRelativeMouseState` worden geneutraliseerd; `ShowWindow` toont zonder activeren en zet het venster onderaan de z-volgorde; `SetWindowPos` krijgt `SWP_NOACTIVATE`; `waveOutOpen`/`waveInOpen` falen;
- launcher: dempt elke audiosessie van het proces (Windows onthoudt dat per exe-pad), controleert elke 250 ms dat het spel nooit het voorgrondvenster wordt en de cursor niet geklemd is, maakt met `--capture` een `PrintWindow` van **alleen** het spelvenster, stuurt na `--quit-after` seconden `WM_CLOSE` en beëindigt het proces (eigen PID) als het na 20 s nog draait.
- Fase 8: `--test` sluit na 300 s vanzelf als `--quit-after` ontbreekt (`--quit-after 0` = geen limiet); `--mute` zet ook `SDL_AUDIODRIVER=dummy` en zoekt de eerste 20 s elke 20 ms (daarna 250 ms) naar audiosessies om ze te dempen; de hook weigert `waveOutOpen`/`waveInOpen` al vanaf het laden, dus er is geen apparaat tussen start en dempen; `--no-input-capture` zet ook de SDL-hints `SDL_GRAB_KEYBOARD=0` en `SDL_VIDEO_MINIMIZE_ON_FOCUS_LOSS=0` (SDL leest hints uit de omgeving). `--dry-run` toont de opdrachtregel plus de teststand (`tests/e2e_testmode.ps1` vergelijkt ze); `tests/hook_smoke.c` controleert nu ook dat `waveOutOpen` met `HLMOD_MUTE` wordt geweigerd (met `WAVE_FORMAT_QUERY`, dus zonder apparaat te openen).
- `--script <bestand>` (alleen in de testmodus): regels `[L]<seconden> <console-commando>`, vanaf het eerste frame of (met `L`) vanaf het eerste frame met een geladen map. De hook voert ze uit via de engine (`ClientCmd`), nooit via toetsenbord- of muisinvoer. Eigen commando's: `hlmod_measure <naam>|off` (per frame: wandtijd, frame, client-tijd, positie van de speler naar `logs\measure-<naam>.csv`) en `hlmod_log <tekst>`.
- Schrijf-audit (fase 3): elke schrijvende bestandsaanroep staat in `logs\writes.log`, met waar hij echt uitkomt (zie "Fase 3").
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

## Fase 3: opslag en stateless (AGENTS.md 5.4)

### Welke schrijfpaden er waren en waar ze nu uitkomen

Gemeten met de schrijf-audit (hieronder) in testruns met spelen, opslaan, laden, een screenshot, een demo opnemen en afspelen, een spray en `writecfg`:

| Wat | Wie | Vanilla zou schrijven in | Nu |
|---|---|---|---|
| saves (`save`, autosave, `*.HL1/2/3`, ook verwijderen) | `hw.dll` | `<gamedir>\SAVE\` | `saves\` |
| `config.cfg`, `writecfg <naam>`, `voice_ban.dt` | `hw.dll` | `<gamedir>\` | `config\` |
| gekozen spray `tempdecal.wad` (lezen) | `hw.dll` | `<gamedir>\` | `config\` |
| spray-cache `custom.hpk` (+ tijdelijk `custom.hp2`) | `hw.dll` | `<gamedir>\` | `cache\` |
| screenshot (`HalfLife00.tga`, `<map>NNNN.bmp`) | `hw.dll` | `<gamedir>\` | `saves\screenshots\` |
| demo (`record`) + tijdelijk `demoheader.dmf` | `hw.dll` | `<gamedir>\` | `saves\demos\`, `cache\overlay\hlmod\` |
| node-graphs (`maps\graphs\`) | `hl.dll` via engine | `<gamedir>\maps\graphs\` | `cache\overlay\hlmod\maps\graphs\` |
| `qconsole.log` (`-condebug`), `debug.log` | `hw.dll`, `hl.exe` | `<HL>\` | `logs\` |
| `ServerBrowser.vdf`, `InGameDialogConfig.vdf` | `GameUI.dll`/`vgui2` | `<HL>\platform\config\` | `config\platform\` |
| CEF-cache | `libcef.dll` | `<HL>\htmlcache\` | `cache\htmlcache\` |
| downloads van servers | `FileSystem_Stdio.dll` | `<HL>\<gamedir>_downloads\` | `cache\downloads\` (alleen unit-getest; geen server in de testmodus) |
| opruimen bij de start (`mssv*.asi`, `mp3dec.asi`, `opengl32.dll`, `steam_appid.txt`) | `hl.exe`, `hw.dll` | `<HL>\` (verwijderen) | `cache\overlay\` (bestaat daar niet: niets gebeurt) |
| `ClientRegistry.blob` verwijderen | `steamclient.dll` (Steam-map, buiten de bestandslaag) | `<HL>\` | `cache\overlay\` via de schrijfbewaking |
| `OpenFile` + `CreateFileMappingA` (één plek, `OF_READ` + `PAGE_READONLY`) | `hw.dll` | alleen lezen | nu ook gehaakt; een schrijvende stijl of een schrijfbare mapping van een bestand in de HL-map wordt gelogd |
| `HKCU\Software\Valve\Half-Life\...` | `hw.dll`, `hl.exe` | register | `config\registry.hiv` |

Buiten de HL-map en My Games (`OTHER` in de audit, verwacht en ongewijzigd t.o.v. vanilla): Steam schrijft zijn eigen logs en `config\config.vdf` in de Steam-map; CEF maakt tijdelijke `scoped_dir*` in `%TEMP%` en ruimt die zelf op; `_mkdir` van al bestaande bovenliggende mappen (geen wijziging); HID-apparaten (SDL) worden geopend, dat zijn geen bestanden.

### Schrijf-audit en schrijfbewaking (`src/hook/vfs.c`)

- **Audit (testmodus):** elke aanroep die een bestand kan maken, wijzigen of verwijderen, komt één keer (per API, module en pad) in `logs\writes.log`: API, module, oordeel (`MYGAMES`, `HLDIR`, `OTHER`, `NOOP`), het echte pad en het gevraagde pad. `HLDIR` mag nooit voorkomen; het wordt ook buiten de testmodus als `WARNING` in `hook.log` gezet. `NOOP` is `_mkdir` van de bestaande HL-map zelf (de engine maakt elk deel van `<HL>\hlmod\SAVE\` aan); dat verandert niets en wordt doorgelaten.
- **Schrijfbewaking voor modules buiten de HL-map:** de bestandslaag zelf haakt alleen game-modules. Steam-DLL's in het proces (`steamclient.dll`, `GameOverlayRenderer.dll`, `tier0_s.dll`, `vstdlib_s.dll`, `crashhandler.dll`) en `ucrtbase.dll` (die doet het echte werk achter elke `fopen`, ook als een game-module een functiepointer via `GetProcAddress` haalde) krijgen een kleine bewaking op `CreateFileW/A`, `DeleteFileW`, `CreateDirectoryW` en `MoveFileExW` (via `kernel32` en de `api-ms-win-core-file-*`-sets). Lezen gaat ongewijzigd door; alleen een schrijfactie in de HL-map wordt omgeleid zoals in de bestandslaag. De rest van Windows wordt niet aangeraakt.
- Een pad naar My Games dat niet in de ANSI-codepagina past (bv. een gebruikersnaam met zulke tekens), krijgt de 8.3-naam van de map; lukt dat niet, dan wordt de schrijfactie geweigerd in plaats van in de HL-map te belanden.

### Migratie (`src/launcher/migrate.c`)

Bij elke start, vóór de game start:
1. **Oude indeling (v0.1/v0.2):** staat er nog `My Games\Half-Life\game\`, dan worden die bestanden verplaatst naar de nieuwe plek (bv. `game\hlmod\config.cfg` naar `config\config.cfg`; de rest naar `cache\overlay\`). Bestaat het doel al, dan gaat het oude bestand naar `cache\legacy\`.
2. **Bestaande Half-Life-installatie, eenmalig:** `valve\SAVE\*` (zonder `steam_autocloud.vdf`), `valve\config.cfg` en `valve\userconfig.cfg` worden **gekopieerd** naar `saves\` en `config\`. De HL-map wordt alleen gelezen. Een bestand dat al in My Games staat, wordt nooit overschreven. Lukt alles, dan komt er `config\migration.txt` (datum, bron, aantallen) en gebeurt het niet meer; verwijder dat bestand om het nog eens te doen. Mislukt er iets, dan probeert de launcher het bij de volgende start opnieuw.
- `valve\userconfig.cfg` komt in `config\userconfig.cfg` en wordt dus achter de gegenereerde `userconfig.cfg` geplakt (fase 2).
- Niet met `--dry-run`. In de testmodus is de bron de opgegeven `--hl-dir` en het doel `Half-Life-test\`.
- **Getest** (op een kopie van de installatie, niet op de echte): twee nep-bestanden toegevoegd (`valve\SAVE\` en `valve\userconfig.cfg`), plus een profiel in de oude indeling. Eerste start: 5 bestanden uit de oude indeling verplaatst, 57 bestanden gekopieerd, 1 overgeslagen (`config.cfg` bestond al door stap 1); de echo uit de nep-`userconfig.cfg` stond in de console. Tweede start met een nieuw nep-bestand: niet gekopieerd (markering). Een gemigreerde save (`load quick`) laadt; de opgenomen demo speelt af. De kopie van de installatie was na het weghalen van de nep-bestanden hash-gelijk aan de vanilla.

### Steam Cloud (AppID 70)

- **Hoe het werkt:** Half-Life gebruikt alleen **Steam Auto-Cloud**, geen `ISteamRemoteStorage`. Geen game-module vraagt die interface op (`hw.dll` en `GameUI.dll` vragen alleen `SteamUser`, `SteamFriends`, `SteamUtils`, `SteamApps`, `SteamHTTP`, `SteamInput`, `SteamNetworkingSockets/Utils` en `SteamGameServer`). Uit de cloud-log van de Steam-client: regel 1 `root="GameInstall" path="valve/SAVE" pattern="*.*"`, regel 2 `path="valve" pattern="*.cfg"` (recursief). De lijst met gesynchroniseerde bestanden staat in `userdata\<account>\70\remotecache.vdf`. Het synchroniseren doet de Steam-client zelf (een ander proces), niet de game.
- **Gezien in de testruns:** draait er een proces met `SteamAppId=70` en sluit dat af, dan doet Steam "AutoCloud on exit" op de **echte** installatiemap van AppID 70 (niet op de map waar `hl.exe` vandaan kwam), met "No launch record found" (gestart buiten Steam: geen detectie van verwijderde bestanden). Hij vond alleen ongewijzigde bestanden, uploadde niets, downloadde niets ("already synced") en schreef zijn eigen `remotecache.vdf` opnieuw weg. Bij een start via de launcher doet Steam geen download vooraf.
- **Wat dat betekent:** saves en config van de mod staan in My Games en gaan **niet** mee in de Steam Cloud. De mod schrijft nooit in `valve\SAVE` of `valve\*.cfg` van de installatie. Daardoor kan hij de cloud-saves van vanilla niet overschrijven en ook geen upload of conflict veroorzaken. Vanilla via Steam blijft precies zo synchroniseren als nu.
- **Keuze:** geen eigen cloud-sync. `ISteamRemoteStorage` zou in dezelfde cloud-ruimte (en quota) van AppID 70 schrijven als vanilla; dat risico nemen we niet. Back-up van de mod-saves: de map Documenten (vaak via OneDrive) of zelf kopiëren.
- **Risico's:**
  - Speel je vanilla en de mod door elkaar, dan lopen de saves uiteen. De migratie gebeurt maar één keer; daarna kopieert de mod niets meer uit `valve\SAVE`. Verwijder `config\migration.txt` om nieuwe vanilla-saves nog eens over te nemen (bestaande worden niet overschreven).
  - Steam schrijft `remotecache.vdf` opnieuw na elke run met AppID 70; dat doet Steam zelf en hij verandert niets aan de cloud-bestanden.
  - Een eigen schrijfactie van Steam in de installatiemap (zoals een cloud-download als je vanilla start) is gedrag van Steam en valt buiten de mod.

### Stateless (repack-situatie)

- De launcher schrijft niets naast zichzelf: settings, logs, de gegenereerde `userconfig.cfg`, de update-cache en de migratiemarkering staan in My Games. De enige uitzondering is de updater (fase 4): die zet `.old`-bestanden in de mod-map bij een update en ruimt ze bij de volgende start op.
- **Getest:** de gebouwde mod gekopieerd naar een andere map, gestart in de testmodus met de update-controle aan (GitHub antwoordde 404: nog geen release) en met een andere werkmap. Een hash-lijst van die map voor en na de run was gelijk; in de werkmap kwam niets bij. De audit van die run heeft geen enkele `HLDIR`.

### Eindcontrole fase 3

Na alle runs zijn de vanilla-kopie, de test-installatie en de echte Steam-installatie hash-gelijk aan de lijst van vóór de runs (4545 bestanden, 95 mappen elk; test-installatie = vanilla). `HKCU\Software\Valve\Half-Life` bestaat nog steeds niet.

## Fase 5: multiplayer (AGENTS.md 5.2)

### Wat de Steam-build van 2024 zelf al kan

Statisch onderzocht in `hw.dll` (strings, disassembly) en daarna in testruns bevestigd waar dat kon:

- **Steam-netwerk zit al in de engine.** Een listen server met `sv_lan 0` vraagt bij Steam een **FakeIP** aan (`sv_use_steam_networking`, standaard `1`; log `FakeIP enabled! Requesting a fake IP.`, `BeginAsyncRequestFakeIP` op de game-server-interface). Adressen in die reeks gaan via Steam Datagram Relay (`SendMessageToFakeIP`, nep-UDP-poorten), dus zonder port forwarding of eigen NAT-traversal. Met `sv_lan 1` gebeurt dat niet.
- **Rich presence:** de engine zet zelf `connect` = `+connect <adres>` (het FakeIP bij een internetserver) en verwerkt `GameRichPresenceJoinRequested` ("Deelnemen aan spel" in de Steam-vriendenlijst) met `+connect`.
- **Lobbies** (`ISteamMatchmaking`) gebruikt de engine niet. De meegeleverde `steam_api.dll` (SDK 1.5x) heeft wel de hele flat API: `SteamMatchMaking009`, `SteamFriends017` met `ActivateGameOverlayInviteDialog`, `SteamNetworkingSockets012`.
- `+connect_lobby <id>` (de startoptie die Steam bij een lobby-uitnodiging meegeeft) kent de engine niet; de mod registreert dat commando zelf.

**Keuze:** geen eigen tunnel. Het plan noemde een UDP-tunnel over Steam Networking naar `127.0.0.1`; dat is niet nodig, want de engine doet NAT-traversal zelf. Een lobby is alleen de ontmoetingsplek: zij bevat het adres en de versie, en joinen is `connect <adres>`. Zo blijven ook ban- en rate-logica op echte (Fake)IP's werken in plaats van alles vanaf `127.0.0.1`.

### Gamedir `hlmod` tegenover `valve`: wie kan bij wie?

Een client met `-game hlmod` meldt zich met een andere gamedir dan een gewone Half-Life-server (`valve`). Getest met twee instanties op één pc (`--gamedir valve` is een testoptie van de launcher):

| Client | Server | Uitkomst (console van de client) |
|---|---|---|
| mod (`hlmod`) | mod (`hlmod`) | verbonden, `STEAM_ID_LAN`, beide spelers in `status` |
| mod (`hlmod`) | gewone HL (`valve`) | `Server is running game valve.  Restart in that game to connect.` |
| gewone HL (`valve`) | mod (`hlmod`) | `Server is running game hlmod.  Restart in that game to connect.` |

**Keuze: zo laten.** De mod speelt alleen met de mod. Redenen:
- de hook is in het spel geïnjecteerd en zet IAT-hooks; daarmee hoort de mod niet op **VAC-beveiligde** servers. De launcher start daarom altijd met `-insecure` (servers van de mod: `VAC secure mode disabled`, `insecure` in `status`) en `hlmod\liblist.gam` heeft `secure "0"`. De gamedir zorgt dat een mod-client nooit per ongeluk op een gewone (VAC-)server komt;
- spelers op de mod hebben dezelfde bestandslaag, het versielabel en straks dezelfde eigen `client.dll`/`hl.dll` (latere fase); het protocolnummer van de mod (`48.<n>`) kan dan meeschuiven;
- de engine geeft zelf al een duidelijke melding. De lobby-browser laat gewone servers op het LAN grijs zien en legt bij "Join" uit waarom het niet kan.

Wie op gewone servers wil spelen, start Half-Life gewoon via Steam. Het andersom maken (de server de gamedir `valve` laten melden) zou in de engine moeten patchen en de VAC-scheiding weghalen; dat doen we niet.

### Lobbies (`src/hook/steam.c`)

- **Binding:** `GetProcAddress` op de `steam_api.dll` die al in het proces zit (`SteamAPI_SteamMatchmaking_v009`, `..._SteamFriends_v017`, `..._SteamUser_v021`, `..._SteamUtils_v010` en de `SteamAPI_ISteam*`-functies). Draait Steam niet, of ontbreekt een functie, dan staan lobbies uit en werkt LAN gewoon.
- **Callbacks:** de engine heeft de standaard-dispatch al gekozen (`SteamAPI_RunCallbacks` elke frame), dus geen `ManualDispatch`. De hook maakt objecten met dezelfde layout als `CCallbackBase` (vtable, `m_nCallbackFlags` op +4, `m_iCallback` op +8; MSVC zet de twee `Run`-overloads in omgekeerde volgorde, dus slot 0 = `Run(void*, bool, SteamAPICall_t)`, `__thiscall`) en registreert die met `SteamAPI_RegisterCallResult` / `SteamAPI_RegisterCallback`. Groottes (pack 8): `LobbyCreated_t` 16, `LobbyMatchList_t` 4, `LobbyEnter_t` 24, `GameLobbyJoinRequested_t` 16. Alles loopt op de hoofdthread van de game.
- **Metadata** (`SetLobbyData`): `game=half-life`, `proto=48.<HLMOD_NET_PROTO>` (nu `48.1`), `ver=<modversie>`, `name`, `map`, `players`, `max`, `addr`. `addr` komt uit de eigen rich presence `connect` (het FakeIP dat de engine publiceert); is die er niet (LAN-server), dan het LAN-adres van de pc + `hostport`. De host werkt `map`/`players`/`addr` elke 3 s bij, alleen als ze veranderd zijn.
- **Zoeken:** `RequestLobbyList` met filter `game=half-life` (wereldwijd, max. 64). Lobbies van andere games komen nooit in de lijst; lobbies met een ander `proto` wel, grijs, met de reden. Alle waarden van anderen gaan door `hl_sanitize_text`; alleen een strikt `a.b.c.d:poort` (`hl_addr_parse`) komt ooit in een consolecommando.
- **Versie-check** (`hl_lobby_check`, unit-getest): andere game → niet tonen; ontbrekend/ongeldig `proto` of andere engine (`48`) → blokkeren; hoger mod-protocol bij de host → "update de mod" (de launcher werkt zichzelf bij bij de start); lager → "de host moet updaten"; vol; nog geen adres ("de host start nog"). De melding noemt beide versies, bv. *Cannot join: the host has a newer mod (v0.6.0, protocol 48.2); you have v0.5.0 (protocol 48.1). Restart the mod launcher to update.* Bij `JoinLobby` wordt het na `LobbyEnter` opnieuw gecontroleerd (de lijst kan oud zijn).
- **Host:** `hlmod_host [map] [max] [public|friends|private]` of de knop "Host...". Draait er nog geen multiplayer-spel: `sv_lan 0`, `sv_use_steam_networking 1`, `maxplayers`, `hostname "<naam>'s game"`, `map`. Daarna `CreateLobby` zodra de map draait en het FakeIP bekend is (max. 15 s wachten). Draait er al een multiplayer-spel (bv. via de eigen "Create server" van de game), dan komt er alleen een lobby bij. Stopt de server, dan verlaat de host de lobby (na 4 s zonder map).
- **Join:** `JoinLobby` → controle → `connect <addr>`. De speler blijft lid van de lobby zolang hij verbonden is. Ook `hlmod_join <id>` en `connect_lobby <id>` (dus `hlmod.exe -- +connect_lobby <id>` op de opdrachtregel).
- **Uitnodigen:** "Invite friends" (menu, alleen in een multiplayer-spel) of de knop in de browser: `ActivateGameOverlayInviteDialog(lobby)`. Zonder lobby maakt hij eerst een friends-only lobby voor het lopende spel. Staat de overlay uit, dan volgt een melding. Een geaccepteerde uitnodiging komt binnen als `GameLobbyJoinRequested` en wordt een join (met versie-check).
- **Lobbytype:** public (in de lijst), friends-only of invite-only (private). Let op: met `sv_lan 0` meldt de listen server zich bij Steam zoals bij de eigen "Create server" van de game; een niet-publieke lobby maakt de server dus niet onzichtbaar in de serverlijst van de mod. Gebruik daarvoor een wachtwoord (`sv_password`).
- **Testmodus** (`HLMOD_TEST=1`) kan geen zichtbare lobby maken: public en friends-only worden private, de game-tag is `half-life-test` (geen echte browser toont die), Host gebruikt `sv_lan 1` (geen FakeIP, niets bij Steam aangemeld) en uitnodigen logt alleen wat het zou doen.
- **Netwerkprotocol van de mod:** `HLMOD_NET_PROTO` in `src/core/hlmod_net.h`. Ophogen als een wijziging oude en nieuwe mod-versies onverenigbaar maakt; `build.ps1` controleert dat `twofly.json` (`multiplayer.lobby_filter.proto`) hetzelfde zegt.

### LAN (`src/hook/lan.c`)

- Listen server zoals in vanilla (UDP 27015, `sv_lan 1` = alleen het lokale netwerk). Werkt zonder Steam-netwerk (`STEAM_ID_LAN`).
- De LAN-tab van de browser stuurt een A2S_INFO-query (`Source Engine Query`, met afhandeling van een challenge-antwoord) naar `255.255.255.255` en `127.0.0.1`, poorten 27015-27020, en leest de antwoorden (`hl_a2s_parse`, unit-getest; Source- en oude GoldSrc-indeling). Joinbaar = gamedir `hlmod` en protocol 48. Een server die op beide adressen antwoordt, staat er één keer in.
- De eigen serverbrowser van de game ("Find servers", LAN-tab) is niet aangepast en niet getest (daarvoor zou de test moeten klikken).

### Lobby-browser (`src/hook/ui.c`)

- Een paneel in de stijl van de VGUI2-dialogen van de game (serverbrowser, Create Server): de kleuren van `platform/resource/TrackerScheme.res` (olijfgroen, crème tekst, goud voor selectie), Tahoma, 3D-randen, tabs, een lijst met kolommen en knoppen rechtsonder. Schaalt met de vensterhoogte.
- Tabs **Internet (Steam)** en **LAN**; kolommen naam, spelers, map, versie (of gamedir op het LAN); vinkje "Show incompatible versions"; knoppen **Host...**, **Invite Friends**, **Refresh**, **Join**, **Close**. Dubbelklik of Enter = join, Esc = sluiten, F5 = verversen, pijltjes = selecteren.
- Host-paneel: map (uit `valve\mapcycle.txt` van de installatie, alleen gelezen, met een vaste lijst als terugval), max. spelers, wie mag joinen.
- Getekend door de hook met OpenGL bovenop het beeld (in de `SDL_GL_SwapWindow`-hook, met dezelfde 2D-helper als het versielabel). Zolang het paneel open is, krijgt het de muis- en toetsenbordberichten van het spelvenster (subclass), daarna weer de game. Het sluit vanzelf als de game de muis terugpakt.
- **Menu:** de launcher maakt `cache\generated\GameMenu.res` van de `valve\resource\GameMenu.res` van de installatie (bij elke start gelezen, nooit in de repo) en zet daar vóór Options twee items in: "Steam lobbies" (`engine hlmod_lobbies`) en "Invite friends" (`engine hlmod_invite`, alleen in een multiplayer-spel). De bestandslaag geeft dat bestand terug voor `hlmod\resource\GameMenu.res`.
- Testcommando's (geen echte invoer): `hlmod_ui open|close|tab steam|lan|refresh|select <n>|join|host|back|ok|incompat 0|1`; in de testmodus ook `hlmod_ui fake` (voorbeeldrijen) en `hlmod_lobby_selftest`.

### Testen (testmodus, één Steam-account, één pc)

Alle runs vanuit een test-kopie van de installatie, windowed 1280x720, zonder geluid, op de achtergrond, zonder focus en zonder muis/toetsenbord (de launcher controleerde elke run: nooit voorgrondvenster, cursor nooit geklemd). Tweede instantie: `--profile <naam>` (eigen profiel `My Games\Half-Life-test-<naam>`, eigen mutexnaam zodat `hl.exe` een tweede keer start) met `-- -port 27025`. Servers alleen `sv_lan 1` met `sv_password`, niets bij een master aangemeld.

| Wat | Hoe | Uitkomst |
|---|---|---|
| Steam-binding, commando's | log van de hook | flat API gebonden, ingelogd; 10 consolecommando's geregistreerd |
| Lobby maken/zoeken/verlaten | `hlmod_lobby_selftest`: onzichtbare lobby met tag `half-life-test` → zoeken met filter `game` + `proto` (na 2 s; meteen na `SetLobbyData` vindt Steam hem nog niet) → metadata teruglezen → versie-check → zoeken op `half-life` (mag hem niet bevatten) → verlaten → private lobby → `JoinLobby` erop (`LobbyEnter`) → verlaten | 11/11 PASS |
| Host-flow | `hlmod_host` in het hoofdmenu | listen server start, private lobby met `map`, `players`, `addr`; tweede Host = "already open"; `disconnect` → lobby verlaten; lobby voor een spel gestart met `maxplayers`/`map` |
| `+connect_lobby` op de opdrachtregel | niet-bestaand lobby-id | `JoinLobby` → "it no longer exists" |
| Uitnodigen | `hlmod_invite` | testmodus: alleen gelogd, niemand uitgenodigd |
| LAN host + join | instantie 1 Host, instantie 2 LAN-tab → select → Join | gevonden (`hlmod`, 1/4), verbonden; `status` toont 2 spelers (`STEAM_ID_LAN`), lobby `players` 1 → 2 → 1 |
| mod ↔ gewone HL | `--gamedir valve` in één instantie | beide richtingen geweigerd door de engine (zie tabel boven); de LAN-tab toont de `valve`-server grijs met uitleg |
| Versiemelding | `hlmod_ui fake` + join op een rij met `48.2` | melding met beide versies (screenshot) |
| Schrijf-audit | `writes.log` van alle runs | geen `HLDIR` |

**Niet getest (kan niet met één account op één pc):** joinen via internet/FakeIP (Steam Datagram Relay), een publieke lobby die een ander ziet, een echte uitnodiging via de overlay en het accepteren ervan (`GameLobbyJoinRequested`), "Deelnemen aan spel" via de vriendenlijst, de eigen serverbrowser van de game, de situatie zonder draaiende Steam. Twee instanties met hetzelfde account kunnen niet als twee verschillende spelers in een Steam-lobby; het LAN-deel kon wel met twee instanties. Wat de eigenaar met een tweede account of pc moet nagaan: zie de README.

## Fase 6: repack (AGENTS.md 6.1 en 7)

De repack zelf (met de bestanden van Half-Life) wordt lokaal gebouwd en nooit gepubliceerd. In deze repo staan alleen de stub, de bestandsformaten en de bouwtool (`src/repack/`), plus de tests.

### Opbouw: stub + mod-deel + vanilla-deel

| Bestand | Inhoud | Grootte (build 15961492, v0.6.0) |
|---|---|---|
| `Half-Life.exe` | stub (`stub.c`, GUI-subsysteem, eigen icoon + versie-info + PerMonitorV2-manifest) + mod-deel (de release-zip `half-life-online-<versie>.zip`, ongewijzigd) + trailer (512 bytes) | ~0,4 MB (stub ~170 KB, mod ~230 KB) |
| `Half-Life.bin` | header (256 bytes) + per bestand een blob + index | ~311 MiB (554 MiB uitgepakt, 4372 bestanden) |

- **Waarom twee bestanden, al blijft alles ruim onder 2 GiB?** Het mod-deel en het vanilla-deel moeten apart vervangbaar zijn. Met het vanilla-deel in de `.bin` hoeft een update alleen de kleine exe opnieuw te schrijven (ms in plaats van een kopie van 300 MB), en een kleine exe geeft minder gedoe met virusscanners. Wordt de `.bin` ooit groter dan 2 GiB, dan moet het formaat een `.bin.001` erbij krijgen; dat is nu niet nodig.
- **Trailer** (`hlrpk_trailer`): plek, grootte, SHA-256 en semver van het mod-deel, de zipnaam, en van de `.bin` die erbij hoort: content-id, label (`steam-<buildid>`) en grootte. De stub leest hem van het einde van zijn eigen bestand.
- **`.bin`** (`hlrpk_bin_header` + `hlrpk_entry`): per bestand pad (relatief, gecontroleerd op `..`, absolute paden, `:` enz.), methode, plek, groottes, tijdstempel en SHA-256. Het content-id is de SHA-256 van de index; omdat de index de hash van elk bestand bevat, dekt het id de hele inhoud.
- **Compressie:** XPRESS-Huffman van de Windows Compression API (`cabinet.dll`, zit in Windows). Gemeten op deze build: 554 MiB naar 311 MiB, inpakken ~1,2 s (multi-threaded), uitpakken + SHA-256 ~2 s op één kern. LZMS gaf 267 MiB, maar inpakken duurde 40 s en de blobs kwamen niet heel terug uit `Decompress`; daarom niet gebruikt (de stub kan LZMS wel lezen).
- **Hoort de `.bin` bij de exe?** Bij elke start: magic/formaat, content-id, label en bestandsgrootte tegen de trailer, en de SHA-256 van de index tegen het content-id. Klopt iets niet, dan een melding (in de testmodus alleen in het log) met wat de exe verwacht en wat er staat, exitcode 5. Bij het uitpakken wordt elk bestand nog eens tegen zijn eigen SHA-256 gecontroleerd (fout = exitcode 6).

### Uitpakken of virtueel?

**Keuze: één keer uitpakken naar `My Games\Half-Life\cache\repack\vanilla\<id16>\`** (map via `SHGetKnownFolderPath(FOLDERID_Documents)`), en daar met de bestaande bestandslaag spelen, net als bij een Steam-installatie.

- Virtueel (alles uit de `.bin` serveren via de VFS-hook) zou betekenen: `hl.exe` en alle DLL's (`hw.dll`, `SDL2.dll`, `steam_api.dll`, `libcef.dll`, ...) moeten toch echte bestanden zijn voor `CreateProcess`/`LoadLibrary`, en voor de assets zou de hook bestandshandles moeten nabootsen (`ReadFile`, `SetFilePointer`, `CreateFileMapping`, `FindFirstFile` over een archief) in elke game-module. Dat is veel nieuwe, breekbare hook-code voor een eenmalige winst van ~3 s en 554 MiB.
- **Gemeten** (NVMe, 8 threads, testmodus):

  | Start | Werk van de stub | Tijd |
  |---|---|---|
  | eerste start (cache leeg) | 4372 bestanden uitpakken + SHA-256 | 2,8 s |
  | volgende starts | marker + groottes van 4372 bestanden | 0,1 s |
  | volgende starts, `--dry-run` tot en met de launcher | stub + `hlmod.exe` | ~1,0 s (de launcher zelf ~1,0 s) |
  | update-controle | GitHub API (timeout 3 s) | één HTTP-verzoek |

- **Schijfruimte:** `Half-Life.bin` 311 MiB + cache 554 MiB (+ <1 MB mod-deel). Oude versies (ander id of andere mod-hash) ruimt de stub op na een geslaagde nieuwe uitpakbeurt.
- **Hergebruik en herstel:** na het uitpakken komt `<id16>.ok` naast de map. Bij een volgende start worden alleen de groottes vergeleken; ontbreekt een bestand of is de grootte anders, dan pakt de stub alleen die bestanden opnieuw uit. De game zelf schrijft nooit in die map (de bestandslaag stuurt alle schrijfacties naar `config\`, `saves\`, `logs\`, `cache\`).
- Bij een volledige uitpakbeurt toont de stub een klein venster ("Preparing Half-Life (first start)... nn%"), niet in de testmodus.

### Starten

De stub start `<cache>\repack\mod\<sha16>\launcher\hlmod.exe --hl-dir <vanilla-cache> --no-update --no-migrate <eigen opties>` (zonder consolevenster) en geeft de exitcode door. De launcher doet de rest zoals bij de mod: `hl.exe -steam -game hlmod ...` uit de cache, met `SteamAppId=70`, hook injecteren. Steam moet draaien en AppID 70 moet in de bibliotheek staan (keuze van de eigenaar). `--no-migrate` (nieuw in de launcher): de HL-map van de repack is de eigen cache, daar valt niets over te nemen, en zo blijft de eenmalige migratie beschikbaar voor de mod via Steam. Profiel en opslag zijn dezelfde als bij de mod (`My Games\Half-Life\`).

### Updaten in place

1. Laatste release van `patatties/half-life-online` (3 s), semver tegen het mod-deel in de trailer (of een eerder bewaard nieuwer mod-deel, zie 4).
2. Nieuwer: `checksums.txt`, de zip en (als die erbij zit) `half-life-repack-stub-<versie>.exe` downloaden en tegen `checksums.txt` controleren. Een stub die niet klopt wordt overgeslagen (de huidige stub blijft); een zip die niet klopt = niets installeren.
3. `Half-Life.exe.new` = (nieuwe of huidige) stub + nieuwe zip + trailer (zelfde `.bin`-gegevens). Draaiende exe hernoemen naar `.old`, `.new` op zijn plek, opnieuw starten met `--repack-updated`. `.old` wordt bij de volgende start opgeruimd.
4. Kan dat niet (map alleen-lezen): de zip gaat naar `cache\repack\update\` met `pending.txt` (versie, sha256, naam) en wordt van daar gebruikt; de exe blijft zoals hij was. Dit staat in `logs\repack.log`.
5. Offline, 404 of een fout: starten met wat er is.

Downloads alleen van `https://github.com/patatties/half-life-online/releases/download/`; voor tests `HLMOD_UPDATE_API=http://127.0.0.1:<poort>`. De `.bin` verandert nooit door een update; een nieuwe Steam-build betekent een nieuwe repack (lokaal bouwen).

### Icoon en versie-info

- `src/res/hlmod.ico`: eigen ontwerp (donker afgerond vierkant, oranje ring, "HL"), 16/24/32/48/64 px als 32-bit DIB met alfa en 256 px als PNG; gemaakt met `tools/make_icon.ps1`. Geen Valve-logo of lambda. Ook `hlmod.exe` heeft het nu.
- Versie-info van `Half-Life.exe`: FileDescription "Half-Life", FileVersion/ProductVersion = de modversie (bv. `0.6.0+<hash>`), OriginalFilename `Half-Life.exe`. Het icoon uit de vanilla `hl.exe` is niet gebruikt: een stub-update vervangt het hele stub-deel, dus dan zou het icoon wisselen.

### Wat er niet in de `.bin` zit

Uit de Steam-kopie (4545 bestanden) blijven 173 bestanden (105 MiB) weg; de lijst staat in de repack-buildscripts:
- `valve_hd\` (het HD-pack, 8,6 MiB): de repack speelt de klassieke look; de engine werkt zonder;
- `valve\SAVE\` (saves van de speler), `valve\config.cfg`, `valve\userconfig.cfg`: persoonlijke state die de game schrijft en Steam Cloud synchroniseert;
- `valve\steam_autocloud.vdf` en `valve\SAVE\steam_autocloud.vdf`: Steam-Cloud-administratie met het account-id;
- voor de zekerheid (niet aanwezig in deze build): `*.hpk`, `qconsole.log`, `debug.log`, `ClientRegistry.blob`, `htmlcache\`, `platform\config\`, `*_downloads\`.

Bewust wel meegenomen: `valve\maps\graphs\*.nod` (node-graphs; de game maakt ze anders zelf opnieuw), de Linux-bestanden (`*.so`) en de dedicated-server-bestanden (`hlds.exe`, `swds.dll`, ...): de `.bin` is een getrouwe kopie van de installatie minus state.

### Testen (testmodus: venster 1280x720, geen geluid, achtergrond, geen focus/muis/toetsenbord)

- `tests/test_repack.c` (unit): paden, header, index (ook afgekapt, buiten de data, onbekende methode, traversal), trailer, `.bin`-bij-exe.
- `tests/e2e_repack.ps1` (zonder game, nep-vanilla, lokale nep-API): eerste start offline, hergebruik + herstel van één bestand, andere/ontbrekende/afgekapte/beschadigde `.bin`, foute hash, alleen-lezen map (ACL), update in place met nieuwe stub en `.old`-opruiming.
- Met de echte repack, gekopieerd naar een andere map en gestart vanaf daar: menu met versielabel, map `c1a0` laden, niets naast de exe geschreven (hashlijst voor/na), uitgepakte cache gelijk aan de vanilla-kopie, offline start, update via de nep-API met de echte game, verkeerde `.bin`; `HKCU\Software\Valve\Half-Life` ontstaat niet; vanilla-kopie, Steam-installatie en test-installatie hash-gelijk voor/na.
## Fase 7: TwoFly-integratie (AGENTS.md 1 en 4b)

`twofly.json` staat in de root van `mod\` (en dus in elk release-zip en als los release-asset) en van `repack\`. `tests/check_twofly.ps1` valideert ze (verplichte velden en types, `version` = `VERSION`, `lobby_filter.proto` = `48.` + `HLMOD_NET_PROTO`, SHA-256's, geen lokale paden, repack consistent met de mod). `build.ps1` draait de controle op elke build; de bouw van de repack draait hem na het schrijven van zijn `twofly.json`.

**Basisvelden** (AGENTS.md sectie 1): `id` = `half-life`, `title`, `type` (`mod` of `repack`), `version`, `requires_vanilla` (alleen de mod; `files` + `sha256` van `hl.exe`, `hw.dll`, `FileSystem_Stdio.dll`, `valve/liblist.gam` uit Steam-build 15961492), `entry` (`launcher/hlmod.exe`, bij de repack `Half-Life.exe`), `update` (github-releases, `patatties/half-life-online`), `save_dir` (`%DOCUMENTS%\My Games\Half-Life`), `multiplayer` (`lan`, `steam`, `steam_app_id` = 70: de mod gebruikt de eigen AppID van Half-Life, niet 480).

**Extra velden** staan allemaal onder `extensions` (schema 1). Dat zijn voorstellen aan TwoFly; wie ze niet kent, kan ze negeren, met één uitzondering: `extensions.requires.steam_running`.

| Sleutel | Betekenis |
|---|---|
| `launch.args` | vaste argumenten die TwoFly altijd meegeeft (nu geen) |
| `launch.args_test` | testmodus: `--test --windowed --mute --no-input-capture --quit-after 25` (windowed, stil, geen focus/muis/toetsenbord, sluit zichzelf) |
| `launch.vanilla_arg` | alleen mod: `--hl-dir <map met hl.exe>` om de vanilla-map te forceren; zonder dit zoekt de launcher Half-Life via Steam |
| `launch.cwd`, `wait_for_exit` | starten met de map van de entry als werkmap; de launcher blijft draaien zolang de game draait en geeft de exitcode van `hl.exe` terug |
| `launch.exit_codes` | 0 ok, 2 Half-Life niet gevonden, 3 injectie mislukt, 4 start mislukt, 64 foute argumenten (repack: 5 `.bin` hoort er niet bij, 6 uitpakken mislukt, 7 eigen exe niet te lezen of te schrijven) |
| `requires` | `steam_running`: Steam moet draaien; `steam_app_id` 70 en `steam_owns_app`: Half-Life moet in de bibliotheek van het ingelogde account staan. Anders start `hl.exe` niet |
| `vanilla` | `steam_buildid` waarop getest is; `path_hint` voor de Steam-bibliotheek; `hash_mismatch: warn`: een andere Steam-build waarschuwt, blokkeert niet |
| `multiplayer` | `lobby_filter` (`game=half-life`, `proto=48.<modproto>`), `gamedir` `hlmod`, `nat_traversal` `steam-fakeip`, `vac` false, `joins_vanilla_servers` false (mod en gewone Half-Life weigeren elkaar), `dedicated_server` false |
| `state` | `dirs` onder `save_dir`: `config`, `saves`, `logs`, `cache`; `test_dir` voor de testmodus (`My Games\Half-Life-test`); `writes_next_to_exe`, `touches_vanilla`, `touches_registry` allemaal false |
| `update` | `self_updating`: de mod werkt zichzelf bij bij het starten; uitstellen met `--no-update` of `HLMOD_NO_UPDATE=1`; `release_assets`; bij de repack `repack_parts` (`mod`, `stub`) |
| `repack` | alleen repack: `files` (`Half-Life.exe` + `Half-Life.bin`), `cache_dir`, `bin_label`, `bin_content_id` (de `.bin` waar deze exe bij hoort) |

### Wat TwoFly moet weten

- **Starten, vanilla + mod:** `launcher/hlmod.exe` uit de mod-map starten (optioneel `--hl-dir <map>`). De launcher zoekt Half-Life zelf, werkt zichzelf bij, neemt eenmalig saves/config over, start `hl.exe -game hlmod` en injecteert de hook. Er is geen vanilla-bestand gewijzigd.
- **Starten, repack:** `Half-Life.exe` starten (de `.bin` moet ernaast staan). De eerste start pakt het vanilla-deel uit naar `My Games\Half-Life\cache\repack\` (enkele seconden). Alle opties van `hlmod.exe` werken ook hier.
- **Steam moet draaien** en Half-Life (AppID 70) moet in de bibliotheek staan, in beide modi. Zonder Steam start de game niet; TwoFly kan dat vooraf afvangen (`extensions.requires`). LAN werkt wel zonder Steam-netwerk, maar de game zelf wil Steam.
- **State:** alles in `Documenten\My Games\Half-Life\` (`config\`, `saves\`, `logs\`, `cache\`); testruns in `Half-Life-test\`. Niets naast de exe, niets in de Half-Life-map, niets in het register.
- **Updates:** mod en repack doen dat zelf bij het starten (GitHub Releases, SHA-256 uit `checksums.txt`). TwoFly hoeft alleen de versie uit de release te lezen, of uit `twofly.json` na een start. De repack-`.bin` verandert nooit door een update.
- **Assets van een release** van `patatties/half-life-online`: `half-life-online-<versie>.zip` (mod: `launcher\`, `hlmod\`, `twofly.json`), `half-life-repack-stub-<versie>.exe` (nieuwe stub voor repacks), `checksums.txt` (SHA-256 van alle drie) en `twofly.json`. Nooit een repack-`.exe`/`.bin` of vanilla-bestanden.
- **Multiplayer:** LAN (UDP 27015-27020) en Steam-lobbies met AppID 70, gefilterd op `game=half-life` en `proto`. Wie een andere modversie heeft met een ander protocol, krijgt een melding bij Join.
- **Titel, icoon, versie:** `title` uit `twofly.json`; `Half-Life.exe` en `hlmod.exe` hebben een eigen icoon (geen Valve-artwork) en versie-info (FileVersion = modversie).
- **Nog geen GitHub-release:** `patatties/half-life-online` heeft nog geen release; de updaters melden dan "up to date" en starten gewoon.

## Status van de `TODO(steam-vanilla)`-lijst (fase 1)

1. `twofly.json`: echte SHA-256's ingevuld (`hl.exe`, `hw.dll`, `FileSystem_Stdio.dll`, `valve/liblist.gam`) + `steam_buildid`. **Klaar.**
2. `liblist.gam`: sleutels van `valve\liblist.gam` overgenomen; `-game hlmod` + `fallback_dir "valve"` werkt (menu, map, `hl.dll`/`client.dll` uit `valve`). **Klaar.**
3. VFS-hook (optie D): gebouwd en getest, zie boven; in fase 3 afgerond (indeling, `OpenFile`/`CreateFileMappingA`, schrijfbewaking, migratie). **Klaar.**
4. Steam-bounce: wel, maar in `hl.exe` zelf; opgelost met `-steam`. **Klaar.**
5. Injectie in een gesuspendeerd proces: werkt. **Klaar.**
6. Versie in het menu: in fase 2 vervangen door het kleine label (zie boven); `-noborder` is in fase 2 getest. **Klaar.**
7. Testmodus: geen focus, geen capture, auto-sluiten, alleen-venster-screenshot. **Klaar**; het crashpunt bij sluiten is in fase 2 opgelost (zie "Afsluitcrash").
8. Icoon: eigen icoon in `src/res/hlmod.ico` (fase 6). **Klaar.**

## Nog niet gedaan

`client.dll`/`hl.dll` uit de SDK, een dedicated server via de launcher (`hlds.exe` zit in de installatie, maar de launcher start hem nog niet), internet-multiplayer met twee accounts testen (zie "Fase 5").
