# Ontwerp fase 1 (skelet)

Bron: `half-life\work\plan.md`, AGENTS.md. Alles over de Steam-build hieronder is nog niet geverifieerd: de Steam-vanilla (`C:\DEV\vanilla\half-life\steam\`) is er nog niet. Wat daarop wacht staat als `TODO(steam-vanilla)` in de code en onderaan.

## Toolchain

llvm-mingw (clang 23, `i686-w64-mingw32`, statisch gelinkt, UCRT). Gekozen boven zig cc omdat `windres` (versie-info + PerMonitorV2-manifest) en de Windows-headers (WinHTTP, BCrypt) meekomen. MSVC en cmake zijn er niet. Launcher en hook-DLL zijn x86, want `hl.exe` is 32-bit. De Steamworks SDK wordt in fase 1 niet gebruikt (komt bij fase 5).

## Waar komt de gamemap `hlmod` te staan?

`hl.exe -game hlmod` zoekt `<basedir>\hlmod`; basedir is de map van `hl.exe`. De vanilla-map mag niet gewijzigd worden.

| Optie | Voor | Tegen |
|---|---|---|
| A. Junction/symlink `<HL>\hlmod` naar de mod | simpel | wijzigt de vanilla-map (verboden) |
| B. Schaduwmap in My Games met junctions + hardlinks naar `hl.exe`, `valve\`, ... | engine ziet gewoon een gamemap | bestanden kunnen niet via junction (hardlink alleen op dezelfde schijf, symlink vraagt rechten); `hl.exe` draait niet meer op zijn plek (steam_api, DRM) |
| C. `-basedir` naar een andere map | geen hook nodig | verplaatst alles, niet alleen de gamemap |
| **D. Virtuele bestandslaag in de hook** | vanilla onaangetast, `hl.exe` draait op zijn plek, past bij fase 3 (state naar My Games) | hook op bestands-API's nodig, kan pas getest worden met de vanilla |

**Keuze: D.** De launcher zet `HLMOD_HL_DIR`, `HLMOD_MOD_ROOT` en `HLMOD_MENU_FILE`; de hook herschrijft paden onder `<HL>\hlmod\` naar `<modroot>\hlmod\`, met uitzondering van `hlmod\resource\GameMenu.res` (zie hieronder). De mapping staat al klaar en is getest (`hl_vfs_rewrite`, in `src/core`), maar is **nog niet geïnstalleerd** als hook.
Terugvaloptie als D tegenvalt: B zonder hardlinks, of A met uitdrukkelijk akkoord van Peter.

## Versie in het hoofdmenu

Geen Valve-origineel in de repo. De launcher leest bij elke start `<HL>\valve\resource\GameMenu.res` (alleen lezen), voegt een niet-klikbaar item met `HLMOD_MENU_LABEL` toe (`mod v0.1.0-dev+hash` of `mod v0.1.0 (hash)`, gemaakt door `build.ps1` uit `VERSION` + git-hash) en schrijft het resultaat naar `My Games\Half-Life\cache\generated\GameMenu.res`. De VFS-hook geeft dat bestand terug voor `hlmod\resource\GameMenu.res`. Het item is even groot als de andere menu-items; de nettere variant (klein VGUI2-label) volgt in fase 5.

## Updater (AGENTS.md sectie 6)

`GET api.github.com/repos/patatties/half-life-online/releases/latest` (WinHTTP, 3 s) -> semver-vergelijking met `VERSION` -> `checksums.txt` ophalen -> zip (`half-life-online-*.zip`) naar het geheugen, SHA-256 (BCrypt) vergelijken -> pas dan naar `My Games\Half-Life\cache\update\`, uitpakken met `tar.exe` van Windows naar een staging-map -> bestanden installeren in de mod-root (bestaand bestand wordt `*.old`, rollback bij een fout) -> launcher start zichzelf opnieuw met `--updated` -> `.old`-bestanden worden bij de volgende start opgeruimd. Offline of fout = gewoon starten. Downloads alleen van `https://github.com/patatties/half-life-online/releases/download/`. De `checksums.txt` komt uit dezelfde release, dus dit beschermt tegen kapotte of aangepaste downloads, niet tegen een gekaapte release.
Voor tests: `HLMOD_UPDATE_API=http://127.0.0.1:<poort>` (alleen localhost wordt geaccepteerd). Statusregels staan in `logs\launcher.log` met voorvoegsel `update:` (het plan noemde `update.log`; een apart bestand kan later).

## Injectie

`CreateProcess(CREATE_SUSPENDED)` + `LoadLibraryW` via `CreateRemoteThread` in het gesuspendeerde proces, daarna hervatten. Eenvoudig, maar de loader van het doelproces is dan nog niet geïnitialiseerd: als dat op `hl.exe` niet werkt, wordt het "start tot entry point, injecteer, ga door" of een importtabel-patch zoals Detours. De hook doet in `DllMain` niets zwaars; het IAT-scannen draait op een eigen thread (elke 500 ms, nieuwe modules zoals SDL2/hw.dll worden ook gehaakt).
Beperking van IAT-hooks: een compiler kan de import-lading buiten een lus hijsen (zie `tests/hook_smoke.c`) en `GetProcAddress`-pointers worden gemist.

## Te doen zodra de Steam-vanilla er is (`TODO(steam-vanilla)`)

1. `twofly.json`: echte SHA-256's van `hl.exe`, `hw.dll`, `valve/liblist.gam` invullen (nu placeholders).
2. `liblist.gam`: sleutels vergelijken met `valve\liblist.gam`; gedrag van `-game hlmod` + `fallback_dir` controleren.
3. VFS-hook (optie D) bouwen en testen: welke API's `filesystem_stdio.dll` gebruikt; pad-normalisatie.
4. Start rechtstreeks via `hl.exe` testen: bouncet het via Steam (`SteamAPI_RestartAppIfNecessary`)? Zo ja: `steam://rungameid/70//...` + injecteren na starten. Daarvoor zet de launcher nu al `SteamAppId`/`SteamGameId`=70.
5. Injectie in een gesuspendeerd proces verifiëren (zie boven).
6. Controleren dat `GameMenu.res` een item met leeg `command` als niet-klikbaar toont, en dat `-windowed`, `-noborder`, `-width/-height`, `-nosound`, `-nojoy`, `+m_rawinput` bestaan op de Steam-build.
7. Testmodus: venster-start zonder activeren (`SW_SHOWNOACTIVATE` wordt door SDL mogelijk genegeerd), SDL-relatieve muismodus, auto-`quit` na N seconden.
8. Icoon (`.ico`) voor `hlmod.exe`: pas bij de repack, uit het eigen HL-logo/`valve\game.ico`.

## Niet in dit skelet

Echte hooks (state naar My Games, DPI, Hor+-FOV), Steam-lobbies, `client.dll`/`hl.dll` uit de SDK, repack, licentiebestand (keuze van Peter; zie plan sectie A), TwoFly-issue (pas bij de eerste speelbare release).
