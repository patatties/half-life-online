# half-life-online

Half-Life modernisering (mod-laag bovenop vanilla) voor TwoFly. Basis is de Steam-build (AppID 70, protocol 48), alleen Half-Life (`valve`).

**Status: fase 1 (v0.1.0).** De launcher start de Steam-`hl.exe` met de eigen gamemap `hlmod`, de hook legt een bestandslaag over de HL-map (alles wat de game schrijft gaat naar My Games) en het versienummer staat in het hoofdmenu. Getest op de Steam-build 15961492 (protocol 48). Ontwerp en open punten: [docs/design.md](docs/design.md).

**Deze repo bevat geen bestanden van Valve of Half-Life** (geen `.wad`, `.mdl`, `.res`, `.dll` van de game). Het versie-item in het hoofdmenu wordt tijdens het starten gemaakt uit het eigen `GameMenu.res` van de speler.

## Onderdelen

| Map | Wat |
|---|---|
| `src/launcher/` | `hlmod.exe`: zoekt Half-Life, werkt zichzelf bij, start `hl.exe -game hlmod` en injecteert de hook |
| `src/hook/` | `hlmod_hook.dll`: bestandslaag + register naar My Games, testmodus-bewaking (geen focus, geen muis/toetsenbord, geen geluid) |
| `src/core/` | pure hulpcode (semver, checksums, SHA-256, JSON, VDF, GameMenu, pad-mapping) + logging |
| `game/hlmod/` | de gamemap (`liblist.gam`, `fallback_dir "valve"`) |
| `tests/` | unit-tests, hook-smoketest, e2e-test van de updater (lokale nep-API) |
| `twofly.json` | manifest voor TwoFly (met de vanilla-hashes van de Steam-build) |

## Bouwen

Windows, PowerShell, llvm-mingw (clang, target `i686-w64-mingw32`; hl.exe is 32-bit). Standaard `..\..\_tools\llvm-mingw`, anders `$env:HLMOD_LLVM`.

```powershell
.\build.ps1            # dev-build, draait de tests
.\build.ps1 -Release   # menulabel "mod v0.1.0 (hash)" i.p.v. "mod v0.1.0-dev+hash"
.\tests\e2e_update.ps1 # updater tegen een lokale nep-GitHub (na build.ps1)
```

Uitvoer in `..\work\build\` (`stage\` = de mod-structuur, `out\half-life-online-<versie>.zip` + `checksums.txt`). Het script maakt **geen** release, tag of upload. De versie staat in `VERSION` (semver); `twofly.json` moet dezelfde versie hebben.

## Starten en testmodus

```
hlmod.exe [--hl-dir <map met hl.exe>] [--windowed|--borderless|--fullscreen] [--width N --height N]
          [--no-update] [--dry-run] [-- <extra hl.exe-opties>]
hlmod.exe --test --windowed --mute --no-input-capture   # testmodus
hlmod.exe --test --quit-after 25 --capture menu.bmp     # testrun: na 25 s sluiten, alleen het spelvenster vastleggen
```

- Zonder `--hl-dir` zoekt hij Half-Life via Steam (register + `libraryfolders.vdf`).
- Steam moet draaien (AppID 70 in bezit). De launcher geeft altijd `-steam` mee, anders geeft `hl.exe` de start door aan Steam.
- `--test` (impliceert `--windowed --mute --no-input-capture`): `-windowed -width 1280 -height 720 -nosound -nojoy -novid -condebug -nomousegrab +m_rawinput 0`, eigen map `My Games\Half-Life-test\`; het venster krijgt nooit focus en blijft achter andere vensters, muis/toetsenbord worden niet gepakt, audio wordt gedempt. Details: [docs/design.md](docs/design.md#testmodus-agentsmd-sectie-8).
- `--no-update` of `HLMOD_NO_UPDATE=1`: geen update-controle. `--dry-run` toont alleen de opdrachtregel en start niets.
- Logs, config, saves, cache en het register (`config\registry.hiv`) staan in `Documenten\My Games\Half-Life\` (pad via `SHGetKnownFolderPath`); niets naast de exe en niets in de Half-Life-map.

## Licentie

De code in deze repo valt onder de MIT-licentie (zie `LICENSE`). Half-Life zelf en alle bestanden van Valve vallen daar niet onder en zitten niet in deze repo; je hebt je eigen Steam-kopie van Half-Life nodig.
