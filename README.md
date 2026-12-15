# half-life-online

Half-Life modernisering (mod-laag bovenop vanilla) voor TwoFly. Basis is de Steam-build (AppID 70, protocol 48), alleen Half-Life (`valve`).

**Status: fase 8 (v0.8.0).** De launcher start de Steam-`hl.exe` met de eigen gamemap `hlmod`. De hook legt een bestandslaag over de HL-map: alles wat de game schrijft (saves, config, screenshots, demo's, spray-cache, logs, CEF-cache) gaat naar `Documenten\My Games\Half-Life\`; de Half-Life-map blijft ongewijzigd. Saves en config van een bestaande installatie worden bij de eerste start één keer overgenomen. Het versienummer staat klein rechtsonder in het hoofdmenu. Daarnaast:
- vrije resoluties, ook ultrawide (Hor+-FOV);
- windowed, borderless en fullscreen, onthouden in `launcher.json`;
- hoge framerates (gemeten: spelsnelheid gelijk van 60 tot ~870 fps);
- per-monitor-DPI;
- extra HUD-schaling;
- netjes afsluiten met het kruisje, ook met een geladen map;
- multiplayer: LAN en internet via Steam-lobbies, met een lobby-browser in de stijl van de game (zie [Multiplayer](#multiplayer));
- de stub voor een repack (`Half-Life.exe` + `Half-Life.bin`, zie [Repack-stub](#repack-stub)).

Getest op de Steam-build 15961492 (protocol 48). Ontwerp en open punten: [docs/design.md](docs/design.md).

**Deze repo bevat geen bestanden van Valve of Half-Life** (geen `.wad`, `.mdl`, `.res`, `.dll` van de game). Het versielabel tekent de hook zelf over het beeld.

## Onderdelen

| Map | Wat |
|---|---|
| `src/launcher/` | `hlmod.exe`: zoekt Half-Life, werkt zichzelf bij, neemt eenmalig saves/config over, start `hl.exe -game hlmod` en injecteert de hook |
| `src/hook/` | `hlmod_hook.dll`: bestandslaag + register naar My Games, schrijfbewaking voor Steam-DLL's in het proces; engine-koppeling (versielabel, HUD-schaling, afsluiten, testscript); Steam-lobbies (`steam.c`), LAN-zoeken (`lan.c`), lobby-browser (`ui.c`); testmodus-bewaking (geen focus, geen muis/toetsenbord, geen geluid) |
| `src/core/` | pure hulpcode (semver, checksums, SHA-256, JSON, VDF, GameMenu, pad-mapping, launcher-instellingen; lobby-metadata, versie-check, adressen, A2S in `hlmod_net.c`) + logging |
| `game/hlmod/` | de gamemap (`liblist.gam`, `fallback_dir "valve"`) |
| `src/repack/` | repack-stub `Half-Life.exe` (`stub.c`), bestandsformaten (`hlrpk.c`), bouwtool `hlrepack.exe` (`pack.c`) |
| `src/res/` | versie-info, manifest, eigen icoon `hlmod.ico` (gemaakt met `tools/make_icon.ps1`, geen Valve-artwork) |
| `tests/` | unit-tests, hook-smoketest, `check_twofly.ps1` (valideert `twofly.json`), e2e-tests van de updater en de repack-stub (lokale nep-API) |
| `twofly.json` | manifest voor TwoFly: basisvelden uit de afspraken + `extensions` (hoe starten, Steam vereist, state, updates, release-assets); zie [TwoFly-integratie](docs/design.md#fase-7-twofly-integratie-agentsmd-1-en-4b) |

## Bouwen

Windows, PowerShell, llvm-mingw (clang, target `i686-w64-mingw32`; hl.exe is 32-bit). Standaard `..\..\_tools\llvm-mingw`, anders `$env:HLMOD_LLVM`.

```powershell
.\build.ps1            # dev-build, draait de tests
.\build.ps1 -Release   # versielabel "mod v0.8.0 (hash)" i.p.v. "mod v0.8.0-dev+hash"
.\tests\e2e_testmode.ps1 # testmodus: opdrachtregels (--dry-run), --test = --test --windowed --mute --no-input-capture
.\tests\e2e_update.ps1 # updater tegen een lokale nep-GitHub (na build.ps1)
.\tests\e2e_repack.ps1 # repack-stub: uitpakken, .bin-controle, update in place, alleen-lezen map (na build.ps1)
```

Uitvoer in `..\work\build\` (`stage\` = de mod-structuur, `out\half-life-online-<versie>.zip`, `out\half-life-repack-stub-<versie>.exe` + `checksums.txt` met beide; `hlrepack.exe`). Het script maakt **geen** release, tag of upload. De versie staat in `VERSION` (semver); `build.ps1` valideert `twofly.json` met `tests\check_twofly.ps1` (velden, versie = `VERSION`, `lobby_filter.proto` = `HLMOD_NET_PROTO`). Naast het zip en de stub komt ook `twofly.json` als los asset in `out\` (met SHA-256 in `checksums.txt`).

## Starten en testmodus

```
hlmod.exe [--hl-dir <map met hl.exe>] [--windowed|--borderless|--fullscreen] [--width N --height N]
          [--fps-max N] [--hud-scale N] [--vsync -1|0|1] [--no-update] [--no-migrate] [--dry-run] [-- <extra hl.exe-opties>]
hlmod.exe --test --windowed --mute --no-input-capture   # testmodus (--test impliceert de rest)
hlmod.exe --test --quit-after 25 --capture menu.bmp     # testrun: na 25 s sluiten, alleen het spelvenster vastleggen
hlmod.exe --test --width 1280 --height 548 --script s.txt --quit-after 30   # 21:9 in een venster, met testscript
hlmod.exe --test --profile client --quit-after 60 -- -port 27025           # tweede testinstantie (listen server + client)
hlmod.exe -- +connect_lobby <lobby-id>                                       # meteen een Steam-lobby joinen
```

- Zonder `--hl-dir` zoekt hij Half-Life via Steam (register + `libraryfolders.vdf`).
- Steam moet draaien (AppID 70 in bezit). De launcher geeft altijd `-steam` mee, anders geeft `hl.exe` de start door aan Steam.
- **Beeld-instellingen** worden onthouden in `My Games\Half-Life\config\launcher.json`:

  | Sleutel | Waarden | Standaard |
  |---|---|---|
  | `mode` | `windowed`, `borderless`, `fullscreen` | `borderless` |
  | `width`, `height` | pixels; 0 = bureaubladresolutie (bij `windowed`: de eigen instelling van de engine) | 0 |
  | `fps_max` | 0 = verversingsfrequentie van het scherm; 1000 = praktisch ongecapt | 0 |
  | `hud_scale` | 0 = auto; 1 = uit; 2..8 = extra factor bovenop de HUD-sprites die de game zelf al kiest | 0 |
  | `vsync` | -1 = instelling van de game laten staan; 0 = uit; 1 = aan | -1 |

  Opties op de opdrachtregel worden daar ook opgeslagen. `fps_max` en `vsync` gaan via een gegenereerde `userconfig.cfg`. Eigen console-regels zet je in `config\userconfig.cfg`; die worden erachter geplakt.
- **Versie:** klein rechtsonder in het hoofdmenu (en als het menu of de console over het spel staat), bv. `mod v0.5.0-dev+abc1234`. Niet klikbaar.
- **Afsluiten:** het kruisje of Alt+F4 voert `quit` uit in de game, ook met een geladen map. Zie [docs/design.md](docs/design.md#afsluitcrash-wm_close-met-een-geladen-map).
- **Testmodus** (AGENTS.md 8: windowed, stil, op de achtergrond, geen focus, geen muis/toetsenbord). EÃ©n vaste set, voor `hlmod.exe` en voor de repack-stub `Half-Life.exe` (die geeft alle opties door):

  ```
  --test --windowed --mute --no-input-capture [--quit-after <s>]
  ```

  `--test` impliceert de andere drie; ze apart meegeven geeft exact dezelfde opdrachtregel (gecontroleerd door `tests\e2e_testmode.ps1`). Wat elke optie doet:

  | Optie | Effect |
  |---|---|
  | `--test` | eigen map `My Games\Half-Life-test\` (ook eigen register-hive); opdrachtregel `-windowed -width 1280 -height 720 -forceres -nojoy -novid -condebug`; venster nooit fullscreen; sluit na 300 s vanzelf (`--quit-after`); lobby's alleen op het LAN en alleen op uitnodiging; schrijf-audit in `logs\writes.log`; in de repack-stub geen vensters of berichtvakken |
  | `--windowed` | venster i.p.v. borderless/fullscreen (in testmodus altijd; `--borderless` mag, fullscreen nooit) |
  | `--mute` | `-nosound`, SDL-audiodriver `dummy`, de hook weigert `waveOutOpen`/`waveInOpen` (vanaf de eerste aanroep), en de launcher dempt elke audiosessie van het spel (eerst elke 20 ms zoeken) |
  | `--no-input-capture` | `-nomousegrab +m_rawinput 0`, SDL-hints `SDL_GRAB_KEYBOARD=0`; de hook neutraliseert `ClipCursor`, `SetCursorPos` (virtuele cursor), `SetCapture`, raw input, low-level hooks, focuswissels en de SDL-muis-grab; het venster start zonder te activeren en blijft achter andere vensters |
  | `--quit-after <s>` | na `<s>` seconden `WM_CLOSE` (opruimen met `quit` in de game), na 20 s nog draaiend: beÃ«indigen (alleen het eigen proces). Standaard 300 in `--test`; `0` = geen limiet |
  | `--capture <bmp>` | vlak voor het sluiten alleen het spelvenster vastleggen |
  | `--script <bestand>` | getimede console-commando's via de engine (nooit toetsenbord of muis) |
  | `--profile <naam>` | tweede instantie naast de eerste, profiel `Half-Life-test-<naam>` |
  | `--gamedir valve` | gewone gamedir (alleen voor compatibiliteitstests) |

  Tijdens een run controleert de launcher elke 250 ms dat het spel nooit het voorgrondvenster wordt en de cursor niet geklemd is; het resultaat staat in `logs\launcher.log` (`test: ok ...`/`test: FAIL ...`). Automatische tests: `build.ps1` (unit-tests, hook-smoketest, `twofly.json`-controle), `tests\e2e_testmode.ps1` (opdrachtregels), `tests\e2e_update.ps1`, `tests\e2e_repack.ps1`. Details: [docs/design.md](docs/design.md#testmodus-agentsmd-sectie-8).- `--no-update` of `HLMOD_NO_UPDATE=1`: geen update-controle. `--dry-run` toont alleen de opdrachtregel en start niets.
- **Opslag** (AGENTS.md 5.4), alles in `Documenten\My Games\Half-Life\` (pad via `SHGetKnownFolderPath`, dus ook als Documenten naar OneDrive wijst):

  | Map | Inhoud |
  |---|---|
  | `config\` | `launcher.json`, `config.cfg`, eigen `userconfig.cfg`, `writecfg`-bestanden, `voice_ban.dt`, gekozen spray (`tempdecal.wad`), `platform\` (serverbrowser), `registry.hiv` (de HL-registerinstellingen), `migration.txt` |
  | `saves\` | saves, `screenshots\`, `demos\` |
  | `logs\` | `launcher.log`, `hook.log`, `qconsole.log`, `debug.log` (testmodus ook `writes.log`) |
  | `cache\` | `custom.hpk` (sprays), `htmlcache\`, `downloads\`, `generated\`, `update\`, `overlay\` (overige schrijfacties van de engine) |

  Er komt niets naast de exe en niets in de Half-Life-map; ook `HKCU\Software\Valve\Half-Life` blijft ongemoeid.
- **Migratie:** bij de eerste start kopieert de launcher `valve\SAVE\*`, `valve\config.cfg` en `valve\userconfig.cfg` van de bestaande installatie naar `saves\` en `config\`. Hij leest daar alleen en overschrijft niets in My Games. Daarna staat er `config\migration.txt`; verwijder dat om het opnieuw te doen. Een profiel in de oude indeling (`game\`, v0.1/v0.2) wordt naar de nieuwe mappen verplaatst.
- **Steam Cloud:** Half-Life synchroniseert via Steam Auto-Cloud alleen `valve\SAVE` en `valve\*.cfg` in de installatiemap. De saves van de mod staan in My Games en gaan dus **niet** mee in de Steam Cloud. De mod raakt de cloud-saves van vanilla ook niet aan. Zie [docs/design.md](docs/design.md#steam-cloud-appid-70).

## Multiplayer

In het hoofdmenu staan twee extra items: **Steam lobbies** (de lobby-browser) en, tijdens een multiplayer-spel, **Invite friends**. De browser lijkt op de serverbrowser van de game:

- **Internet (Steam):** lobbies van andere spelers van deze mod. **Host...** kiest een map, het aantal spelers en wie mag joinen (iedereen, alleen vrienden, alleen op uitnodiging), start een listen server en opent een Steam-lobby. Vrienden komen binnen via Steam (de engine gebruikt de Steam-relay, dus geen port forwarding). **Invite Friends** opent de uitnodigingslijst van de Steam-overlay. **Join** (of dubbelklik) controleert eerst de versie.
- **LAN:** servers op het lokale netwerk (broadcast op UDP 27015-27020). Werkt ook zonder Steam-netwerk. Een LAN-spel host je met **Create server** van de game zelf (of `sv_lan 1` + `map ...`).
- **Versies:** elke lobby draagt `game=half-life`, `proto=48.<n>` en de modversie. Lobbies van andere games zie je nooit; een ander protocol staat grijs in de lijst, en Join geeft een melding met beide versies (bv. "the host has a newer mod ... Restart the mod launcher to update"). Het vinkje "Show incompatible versions" verbergt ze.
- **Alleen met de mod:** de mod speelt met spelers die de mod ook hebben. Gewone Half-Life-servers en de mod weigeren elkaar ("Server is running game ..."); speel daarvoor Half-Life gewoon via Steam. Servers van de mod draaien zonder VAC (`-insecure`), omdat de mod in het spel is geïnjecteerd.
- **Uitnodiging accepteren:** draait de mod al, dan joint een geaccepteerde Steam-uitnodiging meteen de lobby (met versie-check). Draait hij niet, dan start Steam de gewone Half-Life; start in dat geval eerst de mod en accepteer daarna, of geef het lobby-id mee: `hlmod.exe -- +connect_lobby <id>`.
- **Let op:** een internetserver (Host) meldt zich bij Steam zoals bij **Create server** van de game. "Friends only" en "Invite only" gaan over de lobby; zet `sv_password` als de server zelf afgeschermd moet zijn.
- Console: `hlmod_lobbies`, `hlmod_host [map] [max] [public|friends|private]`, `hlmod_join <id>`, `connect_lobby <id>`, `hlmod_leave`, `hlmod_invite`, `hlmod_mp_status`, `hlmod_lobby_list`.

**Getest** (één Steam-account, één pc, testmodus): lobby maken/zoeken/joinen/verlaten met private en onzichtbare test-lobbies, de host-flow, LAN host + join met twee instanties, de weigering tussen mod en gewone Half-Life, de versiemelding. **Nog te testen met een tweede account en een tweede pc:** joinen via internet (Steam-relay/FakeIP), een publieke lobby in de lijst van een ander, uitnodigen en accepteren via de overlay, "Deelnemen aan spel" via de vriendenlijst, de LAN-tab van de eigen serverbrowser van de game. Details: [docs/design.md](docs/design.md#fase-5-multiplayer-agentsmd-52).

## Repack-stub

Een repack is Half-Life + de mod in twee bestanden, voor eigen gebruik: `Half-Life.exe` (stub + mod-deel) en `Half-Life.bin` (het vanilla-deel uit je eigen Steam-kopie). **De repack zelf wordt niet gepubliceerd**; deze repo bevat alleen de stub (eigen code) en de bouwtool. De stub komt als los asset `half-life-repack-stub-<versie>.exe` in elke release.

- **Opbouw:** `Half-Life.exe` = stub + de release-zip van de mod (byte voor byte) + een trailer van 512 bytes met de versie en SHA-256 van het mod-deel en het id van de `.bin` die erbij hoort. `Half-Life.bin` = header + per bestand een blob (XPRESS-Huffman, Windows Compression API) + een index met pad, grootte en SHA-256 per bestand. Formaat: `src/repack/hlrpk.h`.
- **Starten:** de stub controleert of `Half-Life.bin` bij de exe hoort (id = SHA-256 van de index, label en grootte; anders een melding), pakt het vanilla-deel één keer uit naar `My Games\Half-Life\cache\repack\vanilla\<id>\` (per bestand SHA-256-gecontroleerd; later alleen een groottecontrole + herstel van wat ontbreekt) en het mod-deel naar `cache\repack\mod\<sha>\`, en start `hlmod.exe --hl-dir <cache> --no-update --no-migrate <eigen opties>`. Naast de exe wordt niets geschreven. Steam moet draaien (AppID 70 in bezit), net als bij de mod.
- **Updaten:** bij elke start (3 s) kijkt de stub naar de laatste release van `half-life-online`. Is die nieuwer dan het mod-deel: zip (en de nieuwe stub, als die erbij zit) downloaden, SHA-256 tegen `checksums.txt`, een nieuwe exe schrijven (draaiende exe wordt `Half-Life.exe.old`, opgeruimd bij de volgende start) en opnieuw starten. De `.bin` verandert nooit door een update. Kan de map niet beschreven worden (alleen-lezen), dan komt de nieuwe zip in `cache\repack\update\` en gebruikt de stub hem van daar (staat in `logs\repack.log`). Offline of geen release: gewoon starten.
- **Opties:** alle opties van `hlmod.exe` (zie hierboven), bv. `Half-Life.exe --test --quit-after 25`. `--no-update` slaat de update-controle over.
- **Bouwen** (lokaal): `hlrepack bin <steam-map> <lijst> Half-Life.bin <label>` en `hlrepack exe <stub> <mod.zip> <versie> Half-Life.bin Half-Life.exe`; `hlrepack verify|info <bestand>`.

Details en metingen: [docs/design.md](docs/design.md#fase-6-repack-agentsmd-61-en-7).

## Licentie

De code in deze repo valt onder de MIT-licentie (zie `LICENSE`). Half-Life zelf en alle bestanden van Valve vallen daar niet onder en zitten niet in deze repo; je hebt je eigen Steam-kopie van Half-Life nodig.
