# Ontwerp — Half-Life non-Steam mod (half-life-online)

## Basis

- Vanilla: KingSOFT "Half-Life - Non Steam" (2006), engine 1.1.2.0, build 3266, protocol 47.
  C:/DEV/vanilla/half-life (6199 files, 584 MiB). Draait zonder Steam: `hl.exe -nomaster -insecure`.
- Geen Steam: geen Steam-client, geen AppID, geen Steam-lobby's. Multiplayer alleen LAN.
- Mod-repo is publiek (MIT, alleen eigen code); de repack (vanilla + mod) is lokaal.

## Fase 1 — bestandsformaat en stub (nu)

`Half-Life.exe` = `[stub PE][hlrpk-bin met de hele game][trailer 512]` (src/repack/classic_format.h).

- bin: bestaand hlrpk-formaat (header 256, XPRESS-blobs, index met SHA-256 per bestand).
- trailer: format, bin_off, bin_size, content_id, label, versie.
- stub: controleert bin-header + index-hash, pakt uit naar
  `Documents/My Games/Half-Life[-test]/cache/game/<id16>/` (per bestand SHA-256; daarna
  alleen groottecontrole en herstel van wat ontbreekt), start `hl.exe -nomaster -insecure`
  met cwd die map en wacht. Niets naast de exe. Log: `logs/classic.log`.
- `--test` gebruikt `My Games/Half-Life-test`; `--dry-run` logt alleen het commando.

## Volgende fasen

2. Mod-deel in de exe (launcher + hook, eigen zip als apart asset) en self-update via
   GitHub-releases: nieuwere mod-zip + eventueel nieuwe stub in-place in de exe, byte-controle
   tegen checksums.txt; bij alleen-lezen map de nieuwe mod in cache/update en van daar gebruiken.
3. Opslag: game-writes (config.cfg, SAVE, screenshots, logs, custom.hpk) naar
   `My Games/Half-Life/{config,saves,logs}`; register HKCU/Software/Valve/Half-Life omleiden
   of vermijden.
4. Versielabel in het hoofdmenu, launcher-opties (venster/resolutie, -nomaster), testmodus
   volgens AGENTS.md 8 (windowed, mute, no-input-capture).
5. Multiplayer: LAN altijd (ook zonder Steam); internet via Steam Spacewar (AppID 480, lobby-metadata game=half-life + proto=47.x, filter in de lobby-browser). Steam is nooit nodig om te starten of te spelen. Verder icoon/versie-info, TwoFly-integratie (twofly.json, issue for:twofly).

## Licensing

MIT. Geen Valve-bestanden in de repo: `game/hlmod/liblist.gam` is eigen tekst, de rest van de
game zit in de lokale repack.
