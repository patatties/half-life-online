# half-life-online

Half-Life modernisering (mod-laag bovenop vanilla) voor TwoFly. Basis is de Steam-build (AppID 70, protocol 48), alleen Half-Life (`valve`).

**Status: fase 1, skelet (v0.1.0).** Er is nog geen echte functionaliteit in de game zelf; dit is de launcher, de hook-DLL, de updater en de bouwstraat. Ontwerp en open punten: [docs/design.md](docs/design.md).

**Deze repo bevat geen bestanden van Valve of Half-Life** (geen `.wad`, `.mdl`, `.res`, `.dll` van de game). Het versie-item in het hoofdmenu wordt tijdens het starten gemaakt uit het eigen `GameMenu.res` van de speler.

## Onderdelen

| Map | Wat |
|---|---|
| `src/launcher/` | `hlmod.exe`: zoekt Half-Life, werkt zichzelf bij, start `hl.exe -game hlmod` en injecteert de hook |
| `src/hook/` | `hlmod_hook.dll`: logging, IAT-hooks (testmodus), plaatshouders voor latere hooks |
| `src/core/` | pure hulpcode (semver, checksums, SHA-256, JSON, VDF, GameMenu, pad-mapping) + logging |
| `game/hlmod/` | de gamemap (`liblist.gam`, `fallback_dir "valve"`) |
| `tests/` | unit-tests, hook-smoketest, e2e-test van de updater (lokale nep-API) |
| `twofly.json` | manifest voor TwoFly (hashes van de vanilla zijn nog TODO) |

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
```

- Zonder `--hl-dir` zoekt hij Half-Life via Steam (register + `libraryfolders.vdf`).
- `--test` (impliceert `--windowed --mute --no-input-capture`): `-windowed -width 1280 -height 720 -nosound -nojoy -condebug +m_rawinput 0`, venster niet-activerend, eigen map `My Games\Half-Life-test\`, en de hook maakt `ClipCursor`, `SetCursorPos` en `SetForegroundWindow` een no-op.
- `--no-update` of `HLMOD_NO_UPDATE=1`: geen update-controle. `--dry-run` toont alleen de opdrachtregel en start niets.
- Logs, config, saves en cache staan in `Documenten\My Games\Half-Life\` (pad via `SHGetKnownFolderPath`); niets naast de exe.
