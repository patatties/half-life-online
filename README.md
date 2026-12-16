# half-life-online

Mod voor de non-Steam Half-Life (KingSOFT "Half-Life - Non Steam", 2006): engine 1.1.2.0,
build 3266, protocol 47. Geen Steam nodig.

**Status: fase 1 (0.1.0).** Eén eigen `Half-Life.exe` met de hele game erin (stub + hlrpk-bin +
trailer, zie `src/repack/`). Bij de eerste start pakt hij uit naar
`Documenten/My Games/Half-Life/cache/game/<id>/` (SHA-256 per bestand) en start daar
`hl.exe -nomaster -insecure`; volgende starts hergebruiken de cache. Er komt niets naast de exe.

## Waarom geen Steam

Deze vanilla-build start los van Steam (`hl.exe -nomaster`, getest op Windows 11): geen
Steam-client, geen account, geen AppID 70. De Steam-mod (v0.8.0, 2024-build, protocol 48) is
vervangen en staat in de lokale archieven onder `_oud/half-life/`; die code is niet bruikbaar
op deze engine.

## Onderdelen

| Map | Wat |
|---|---|
| `src/repack/` | stub `Half-Life.exe` (`stub.c`), formaat (`classic_format.h`, `hlrpk.h/.c`), bouwtool `pack.c` |
| `src/core/` | gedeelde hulpcode (My Games-map, logging, SHA-256, semver, JSON, zip) |
| `src/launcher/` | `updater.c`: http, mappen, zip uitpakken (basis voor de updater) |
| `game/hlmod/` | de gamemap (`liblist.gam`, fallback naar `valve`) |
| `twofly.json` | manifest voor TwoFly |
| `tests/` | twofly.json-validatie |

## Bouwen

Windows, PowerShell, llvm-mingw (i686). Standaard `..\..\_tools\llvm-mingw`, anders `$env:HLMOD_LLVM`.

```powershell
.\build.ps1
```

Uitvoer in `..\work\build\out\`: `half-life-online-<versie>.zip`, `half-life-repack-stub-<versie>.exe`,
`checksums.txt`, `twofly.json`. Geen release, tag of upload.

## Nog te doen

- mod-deel in de exe (launcher + hook) en self-update via GitHub-releases (in-place)
- opslag: config/saves/logs in `My Games/Half-Life/{config,saves,logs}` en het register
  omleiden (nu schrijft de game binnen `cache/game/<id>/valve` en `HKCU/Software/Valve/Half-Life`)
- versielabel in het hoofdmenu, launcher-opties, testmodus (AGENTS.md 8), icoon/versie-info
- LAN, TwoFly-integratie

Details: `docs/design.md`.

## Licentie

MIT (zie `LICENSE`). Bevat geen bestanden van Valve of Half-Life; die zitten in de lokale repack.
