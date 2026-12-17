# half-life-online

Mod voor de non-Steam Half-Life (KingSOFT "Half-Life - Non Steam", 2006): engine 1.1.2.0,
build 3266, protocol 47. Geen Steam nodig.

**Status: fase 7 (0.7.1) — VFS-repack, geen uitpakken meer.** Eén `Half-Life.exe` met de hele
game erin: stub + mod-zip + **ruwe vanilla-data** + index + trailer. Wat er werkt:

- bij start: self-update via de GitHub-releases van deze repo (zip + stub, SHA-256 tegen
  `checksums.txt`, in-place vervangen; alleen-lezen map -> `cache/update/`); de vanilla-data in
  de exe blijft bij een update staan;
- de stub pakt alleen de **loader-subset** uit (root-bestanden, `gldrv`, alle `*.dll`; ± 25 MB)
  plus de mod-zip naar `%TEMP%\Half-Life-online` (± 0,14 s) en ruimt die na afloop (ook na een
  crash: volgende start) weer op. Geen `cache\game` meer in `My Games`;
- de vanilla wordt **niet uitgepakt**: `hlmod_hook.dll` serveert alle bestands-I/O rechtstreeks
  uit de exe (`src/hook/hlarc.c`, VFS): `CreateFileA/W`, `ReadFile`, `SetFilePointer(Ex)`,
  `GetFileSize(Ex)`, `GetFileInformationByHandle`, `CloseHandle`, `CreateFileMappingA/W`,
  `MapViewOfFile(Ex)`, `UnmapViewOfFile`, `GetFileAttributesA/W/ExA/ExW`, `FindFirstFileA/W/ExW`,
  `FindNextFileA/W`, `FindClose`, `CreateDirectoryA/W`, plus de CRT-route via `ucrtbase` en de
  bestaande CRT-hooks; mod vóór vanilla, writes/state/registry in `My Games\Half-Life`;
  DLL's die niet in de loader-subset zitten worden vlak voor `LoadLibrary` gematerialiseerd;
- opslaglaag: alle writes onder de game-map gaan naar `My Games\Half-Life/{config,saves,logs,cache}`
  (o.a. `config.cfg`, `SAVE\*`, logs, `platform\config`, qconsole), het register
  `HKCU\Software\Valve\Half-Life` gaat naar `config\registry.hiv` (met de ValveKey);
- versielabel klein in het hoofdmenu (`mod v0.7.1`), via een aangepaste `GameMenu.res`;
- venster: `config/launcher.ini` (`mode=windowed|fullscreen|borderless`, `width=`, `height=`,
  `fps_max=`; ook 21:9/ultrawide zoals 3440x1440), of `--windowed/--fullscreen/--width N/--height N`;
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
| `src/launcher/` | `updater.c`: http, mappen, zip uitpakken |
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

## Licentie

MIT (zie `LICENSE`). Bevat geen bestanden van Valve of Half-Life; die zitten in de lokale repack.
