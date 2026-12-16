# half-life-online

Mod voor de non-Steam Half-Life (KingSOFT "Half-Life - Non Steam", 2006): engine 1.1.2.0,
build 3266, protocol 47. Geen Steam nodig.

**Status: fase 4 (0.3.0).** Eén `Half-Life.exe` met de hele game erin (stub + mod-zip +
hlrpk-bin + trailer). Wat er werkt:

- bij start: self-update via de GitHub-releases van deze repo (zip + stub, SHA-256 tegen
  `checksums.txt`, in-place vervangen; alleen-lezen map -> `cache/update/`);
- de vanilla wordt eenmalig uitgepakt naar `Documenten/My Games/Half-Life/cache/game/<id>/`
  en de mod-zip erin (`hlmod\liblist.gam`, `autoexec.cfg`, `hlmod_hook.dll`), daarna start
  `hl.exe -game hlmod -nomaster -insecure` (geen Steam);
- opslaglaag (`hlmod_hook.dll`, in de proces geïnjecteerd): alle writes onder de game-map gaan
  naar `My Games/Half-Life/{config,saves,logs,cache}` (o.a. `config.cfg`, `SAVE\*`, logs,
  `platform\config`), het register `HKCU\Software\Valve\Half-Life` gaat naar
  `config\registry.hiv` (met de ValveKey voor de CD-keycheck);
- versielabel klein in het hoofdmenu (`mod v0.3.0`), via een aangepaste `GameMenu.res`;
- venster: `config/launcher.ini` (`mode=windowed|fullscreen|borderless`, `width=`, `height=`, `fps_max=`; ook 21:9/ultrawide zoals 3440x1440), of
  `--windowed/--fullscreen/--width N/--height N`;
- testmodus: `--test` = windowed 1280x720, geluid uit, geen input-capture, geen venster/melding,
  automatisch sluiten na 300 s (`--quit-after <s>`), eigen profiel `My Games/Half-Life-test`;
  `--dry-run` logt alleen het commando, `--no-update` slaat de update-check over;
- icoon + versie-info in de stub en de hook-DLL.

Nog te doen: LAN + internet via Steam Spacewar (AppID 480), migratie van oude saves/config,
TwoFly-manifest + integratie, release-checklist.

## Onderdelen

| Map | Wat |
|---|---|
| `src/repack/` | stub `Half-Life.exe` (`stub.c`), formaat (`classic_format.h`, `hlrpk.h/.c`), tools `hlpack.c`/`hlrepack.c` |
| `src/hook/` | `hlmod_hook.dll`: file-laag + registry-redirect (`vfs.c`), IAT/inline hooks (`iat.c`), injectie/DPI/testguards (`dllmain.c`) |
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
