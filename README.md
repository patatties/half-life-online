# half-life-online

Mod voor de non-Steam Half-Life (KingSOFT "Half-Life - Non Steam", 2006): engine 1.1.2.0,
build 3266, protocol 47. Geen Steam nodig.

**Status: fase 7 (0.7.8) — VFS-repack, geen uitpakken meer.** Wat er werkt:

- LAN vanuit TwoFly: `Half-Life.exe -- +sv_lan 1 +maxplayers 8 +map bounce +wait +wait +wait +mp_teamplay 1 +mp_timelimit 15 +mp_fraglimit 25 +changelevel bounce`.
  Build 3266 kent de spelregels pas na het laden van de kaart. Voor teamspel laadt `changelevel` daarna de teamregels.
  Vanaf starter 0.7.8 komt de opdrachtregel niet meer in het startlog, ook niet bij een startfout:
  `+sv_password` en `+password` kunnen een wachtwoord bevatten.
- bij start: self-update, eerst via de ondertekende updatelijst en anders via de GitHub-releases van deze repo (zip + stub, SHA-256 tegen
  `checksums.txt`, in-place vervangen; alleen-lezen map -> `cache/update/`);
- de stub pakt alleen de **loader-subset** uit (root-bestanden, `gldrv`, alle `*.dll`; ± 25 MB)
  plus de mod-zip naar `%TEMP%\Half-Life-online` (± 0,14 s) en ruimt die na afloop (ook na een
  crash: volgende start) weer op. Geen `cache\game` meer in `My Games`;
- de vanilla wordt **niet uitgepakt**: `hlmod_hook.dll` serveert alle bestands-I/O rechtstreeks
  (`src/hook/hlarc.c`, VFS): `CreateFileA/W`, `ReadFile`, `SetFilePointer(Ex)`,
  `GetFileSize(Ex)`, `GetFileInformationByHandle`, `CloseHandle`, `CreateFileMappingA/W`,
  `MapViewOfFile(Ex)`, `UnmapViewOfFile`, `GetFileAttributesA/W/ExA/ExW`, `FindFirstFileA/W/ExW`,
  `FindNextFileA/W`, `FindClose`, `CreateDirectoryA/W`, plus de CRT-route via `ucrtbase` en de
  bestaande CRT-hooks; mod vóór vanilla, writes/state/registry in `My Games\Half-Life`;
  DLL's die niet in de loader-subset zitten worden vlak voor `LoadLibrary` gematerialiseerd;
- opslaglaag: alle writes onder de game-map gaan naar `My Games\Half-Life/{config,saves,logs,cache}`
  (o.a. `config.cfg`, `SAVE\*`, logs, `platform\config`, qconsole), het register
  `HKCU\Software\Valve\Half-Life` gaat naar `config\registry.hiv` (met de ValveKey);
- versielabel klein in het hoofdmenu (`mod v0.7.8`, ook de effectieve versie als de mod uit de
  alleen-lezen-cache draait), via een aangepaste `GameMenu.res`;
- venster: `config/launcher.ini` (`mode=windowed|fullscreen|borderless`, `width=`, `height=`,
  `fps_max=`; ook 21:9/ultrawide zoals 3440x1440), of `--windowed/--fullscreen/--width N/--height N`.
  Een andere resolutie of full screen in de video-opties van de game zelf werkt ook en komt in
  `launcher.ini`, dus de keuze blijft staan. Een venster zo groot als het scherm is `borderless`;
- testmodus: `--test` = windowed 1280x720, geluid uit, geen input-capture, geen venster/melding,
  automatisch sluiten na 300 s (`--quit-after <s>`), eigen profiel `My Games/Half-Life-test`;
  `--dry-run` logt alleen het commando, `--no-update` slaat de update-check over,
  `--verify` controleert de SHA-256 van alle vanilla-bestanden, `--extract-only` test alleen de
  loader-subset;
- versie-info van de stub (`0.7.1 (<commit>)`) en de hook-DLL; de build pakt de echte `git.exe` ook
  als een shell-shim in PATH stuk is (anders werd het label `nogit`).

Bekend/open: deze non-Steam-lijn (2005-engine) is **LAN-only** — internet via Steam Spacewar
(AppID 480) is niet gebouwd; de engine-serverbrowser (Find Servers / Create Server) doet LAN.
TwoFly-integratie is getest op 0.7.1 (kaart, versie, PLAY, HOST met `+hostname`, `+maxplayers`,
`+map`; Check-only — de exe werkt zichzelf bij bij het starten).

## Onderdelen

| Map | Wat |
|---|---|
| `src/repack/` | stub `Half-Life.exe` (`stub.c`), formaat v3 (`classic_format.h`), pack/verify-tool `hlrepack.c` |
| `src/hook/` | `hlmod_hook.dll`: VFS-laag + registry-redirect (`vfs.c`), archief-lezer (`hlarc.c`), IAT-hooks (`iat.c`), injectie/DPI/testguards (`dllmain.c`) |
| `src/core/` | gedeelde hulpcode (My Games-map, logging, SHA-256, semver, JSON, zip) |
| `src/launcher/` | `updater.c`: http, mappen, zip uitpakken; `updates.cpp` + `updatelist.h`: eerst de ondertekende lijst, dan GitHub |
| `src/res/` | icoon, manifest, versie-info |
| `game/hlmod/` | de gamemap (`liblist.gam`, `autoexec.cfg`) |
| `twofly.json` | manifest voor TwoFly |

## Bouwen

Windows, PowerShell, llvm-mingw (i686). Standaard `..\..\_tools\llvm-mingw`, anders `$env:HLMOD_LLVM`.

```powershell
.\build.ps1            # dev-build
.\build.ps1 -Release   # release-labels
```

Uitvoer in `..\work\build\out\`: `half-life-online-<versie>.zip`, `half-life-repack-stub-<versie>.exe`,
`checksums.txt`, `twofly.json`. Geen release, tag of upload.

## Releases en test-hooks

- **Verhoog bij elke release altijd `VERSION` (mod én repack) en `twofly.json`.** De
  update-controle is strikt semver-`>`: een release met dezelfde tag/versie wordt nooit
  opgehaald, ook niet als alleen de stub opnieuw is geüpload. Een stub-only wijziging krijgt
  dus ook een nieuwe patch-versie.
- `HLMOD_UPDATE_API` (lokale http-testserver in plaats van de GitHub API) wordt alleen in een
  **dev-build** meegecompileerd (`.\build.ps1` zonder `-Release`, define `HLMOD_DEV_HOOKS`).
  Een `-Release`-stub/hook negeert de variabele. Hetzelfde geldt voor `HLMOD_TEST_UPDATES`, `HLMOD_TEST_UPDATES_KEY`,
  `HLMOD_TEST_UPDATES_GITHUB` en `HLMOD_TEST_UNREACHABLE` (zie `updatelist.h`).
- `python tests/test_updates.py` (na een dev-build): de lijst, GitHub, geen van beide, verkeerde handtekening of bestand,
  een lager nummer, een half bestand en servers die niets zeggen, tegen een server op deze pc.
- Na elke GitHub-release: de release ook op de updatelijst zetten. Tot dan zien spelers hem hooguit een dag later.
- De stub accepteert een nieuwe stub alleen als het echt een PE-image is (MZ + `PE\0\0`,
  geldige COFF/optional header en section-tabel); anders wordt de hele update geweigerd.
- **0.7.5: signed.** `build.ps1 -Release` signs the stub and `hlmod_hook.dll` before packing. The installed
  `Half-Life.exe` is the stub of the release, byte for byte; the game data is in `Half-Life.dat` next to it. An
  updater up to 0.7.4 still writes the stub and the data as one exe; the first start of the new stub splits them by
  a rename (`move_data_out` in `src/repack/stub.c`), without a copy or a download. Where that is not possible
  (read-only folder, a disk without hard links) the game keeps starting from the one big exe.

- **0.7.6: video options.** For another video mode `hl.exe` unloads the file system DLL and the engine and loads them
  again in the same process. `dllmain.c` therefore forgets unloaded modules and hooks the new copies, also when they
  come back at the same address, and follows the new window. `browser.c` ends the server browser's waiting threads
  before that DLL is unloaded.

## Licentie

MIT (zie `LICENSE`). Bevat geen bestanden van Valve of Half-Life.
