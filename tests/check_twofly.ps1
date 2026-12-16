<# Validates twofly.json of the mod and (optionally) of the repack (AGENTS.md section 1,
   extensions: docs/design.md "TwoFly-integratie"). Used by build.ps1 and repack\build.ps1.

   .\tests\check_twofly.ps1 [-Mod <twofly.json>] [-Repack <twofly.json>]
   Checks: required fields and types, version == VERSION, lobby proto == "48." + HLMOD_NET_PROTO,
   hashes are SHA-256, repack consistent with the mod. Throws (exit code 1) on any error. #>
param(
    [string]$Mod,
    [string]$Repack,
    [string]$VersionFile,
    [string]$NetHeader
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Mod -and -not $Repack) { $Mod = Join-Path $root 'twofly.json' }
if (-not $VersionFile) { $VersionFile = Join-Path $root 'VERSION' }
if (-not $NetHeader) { $NetHeader = Join-Path $root 'src\core\hlmod_net.h' }
$script:errs = New-Object System.Collections.Generic.List[string]
function Bad($m) { $script:errs.Add($m) }

function Has($o, $name) { return ($null -ne $o) -and ($o -isnot [string]) -and ($o.PSObject.Properties.Name -contains $name) }
function Req($o, $path, $kind) {
    # walks a dotted path; returns the value or $null (and records an error)
    $cur = $o
    foreach ($p in $path.Split('.')) {
        if (-not (Has $cur $p)) { Bad "missing field: $path"; return $null }
        $cur = $cur.$p
    }
    switch ($kind) {
        'string' { if ($cur -isnot [string] -or -not $cur.Trim()) { Bad "$path must be a non-empty string"; return $null } }
        'bool'   { if ($cur -isnot [bool]) { Bad "$path must be true/false"; return $null } }
        'int'    { if ($cur -isnot [int] -and $cur -isnot [long]) { Bad "$path must be an integer"; return $null } }
        'array'  { if ($null -eq $cur -or $cur -isnot [array] -or $cur.Count -eq 0) { Bad "$path must be a non-empty array"; return $null } }
        'object' { if ($cur -isnot [pscustomobject]) { Bad "$path must be an object"; return $null } }
        'strarray' { if ($cur -isnot [array]) { Bad "$path must be an array"; return $null } }
    }
    return $cur
}
function Load($file) {
    if (-not (Test-Path $file)) { Bad "$file does not exist"; return $null }
    $raw = Get-Content $file -Raw
    if ($raw.Length -gt 0 -and [int][char]$raw[0] -eq 0xFEFF) { Bad "${file}: UTF-8 BOM"; $raw = $raw.Substring(1) }
    try { return ($raw | ConvertFrom-Json) } catch { Bad "$file is not valid JSON: $($_.Exception.Message)"; return $null }
}

$ver = (Get-Content $VersionFile -Raw).Trim()
$net = Get-Content $NetHeader -Raw
if ($net -notmatch '#define HLMOD_NET_PROTO (\d+)') { throw 'HLMOD_NET_PROTO not found in hlmod_net.h' }
$proto = "48.$($Matches[1])"

function Check-Common($t, $type, $label) {
    $n = $script:errs.Count
    if ((Req $t 'id' 'string') -and $t.id -ne 'half-life') { Bad "id must be half-life" }
    if ((Req $t 'title' 'string') -and $t.title -ne 'Half-Life') { Bad "title must be Half-Life" }
    if ((Req $t 'type' 'string') -and $t.type -ne $type) { Bad "type must be $type" }
    if (Req $t 'version' 'string') {
        if ($t.version -notmatch '^\d+\.\d+\.\d+$') { Bad "version '$($t.version)' is not MAJOR.MINOR.PATCH" }
        elseif ($t.version -ne $ver) { Bad "version ($($t.version)) != VERSION ($ver)" }
    }
    if ((Req $t 'entry' 'string') -and $type -eq 'mod' -and $t.entry -ne 'launcher/hlmod.exe') { Bad "mod entry must be launcher/hlmod.exe" }
    if ((Req $t 'entry' 'string') -and $type -eq 'repack' -and $t.entry -ne 'Half-Life.exe') { Bad "repack entry must be Half-Life.exe" }
    if ((Req $t 'update.provider' 'string') -and $t.update.provider -ne 'github-releases') { Bad "update.provider must be github-releases" }
    if ((Req $t 'update.repo' 'string') -and $t.update.repo -ne 'patatties/half-life-online') { Bad "update.repo must be patatties/half-life-online" }
    if ((Req $t 'save_dir' 'string') -and $t.save_dir -ne '%DOCUMENTS%\My Games\Half-Life') { Bad "save_dir must be %DOCUMENTS%\My Games\Half-Life" }
    [void](Req $t 'multiplayer.lan' 'bool'); [void](Req $t 'multiplayer.steam' 'bool')
    if ((Req $t 'multiplayer.steam_app_id' 'int') -and $t.multiplayer.steam_app_id -ne 70) { Bad "multiplayer.steam_app_id must be 70" }

    # extensions (extra fields, documented in docs/design.md)
    [void](Req $t 'extensions' 'object')
    if ((Req $t 'extensions.schema' 'int') -and $t.extensions.schema -ne 1) { Bad "extensions.schema must be 1" }
    [void](Req $t 'extensions.launch.args' 'strarray')
    $at = Req $t 'extensions.launch.args_test' 'array'
    if ($at) { foreach ($a in '--test', '--windowed', '--mute', '--no-input-capture') { if ($at -notcontains $a) { Bad "extensions.launch.args_test lacks $a" } } }
    if ((Req $t 'extensions.requires.steam_running' 'bool') -and $t.extensions.requires.steam_running -ne $true) { Bad "extensions.requires.steam_running must be true" }
    if ((Req $t 'extensions.requires.steam_app_id' 'int') -and $t.extensions.requires.steam_app_id -ne 70) { Bad "extensions.requires.steam_app_id must be 70" }
    [void](Req $t 'extensions.requires.steam_owns_app' 'bool')
    if ((Req $t 'extensions.vanilla.steam_buildid' 'int') -and $t.extensions.vanilla.steam_buildid -le 0) { Bad "extensions.vanilla.steam_buildid must be positive" }
    if ((Req $t 'extensions.multiplayer.lobby_filter.game' 'string') -and $t.extensions.multiplayer.lobby_filter.game -ne 'half-life') { Bad "lobby_filter.game must be half-life" }
    if ((Req $t 'extensions.multiplayer.lobby_filter.proto' 'string') -and $t.extensions.multiplayer.lobby_filter.proto -ne $proto) {
        Bad "extensions.multiplayer.lobby_filter.proto ($($t.extensions.multiplayer.lobby_filter.proto)) != $proto (hlmod_net.h)" }
    [void](Req $t 'extensions.multiplayer.gamedir' 'string')
    foreach ($b in 'vac', 'joins_vanilla_servers', 'dedicated_server') { [void](Req $t "extensions.multiplayer.$b" 'bool') }
    foreach ($b in 'writes_next_to_exe', 'touches_vanilla', 'touches_registry') {
        if ((Req $t "extensions.state.$b" 'bool') -and $t.extensions.state.$b -ne $false) { Bad "extensions.state.$b must be false (stateless, AGENTS.md 5.4)" }
    }
    [void](Req $t 'extensions.state.dirs' 'object'); [void](Req $t 'extensions.state.test_dir' 'string')
    [void](Req $t 'extensions.update.self_updating' 'bool')
    [void](Req $t 'extensions.update.release_assets' 'array')
    if (Has $t 'extensions') {
        $raw = $t.extensions | ConvertTo-Json -Depth 8
        if ($raw -match '[A-Za-z]:\\\\(DEV|Users)') { Bad "extensions contain a local path" }
    }
    if ($script:errs.Count -eq $n) { Write-Host "  ok   $label" } else { Write-Host "  FAIL $label" }
}

$m = $null; $r = $null
if ($Mod) {
    $m = Load $Mod
    if ($m) {
        Check-Common $m 'mod' "mod twofly.json (version $ver, proto $proto)"
        $rv = Req $m 'requires_vanilla' 'object'
        if ($rv) {
            $files = Req $m 'requires_vanilla.files' 'array'
            $sha = Req $m 'requires_vanilla.sha256' 'object'
            if ($files -and $sha) {
                foreach ($f in $files) {
                    if (-not (Has $sha $f)) { Bad "requires_vanilla.sha256 lacks $f" }
                    elseif ($sha.$f -notmatch '^[0-9a-f]{64}$') { Bad "requires_vanilla.sha256.$f is not a lowercase SHA-256" }
                }
                foreach ($k in $sha.PSObject.Properties.Name) { if ($files -notcontains $k) { Bad "requires_vanilla.sha256.$k is not in files" } }
            }
        }
    }
}
if ($Repack) {
    $r = Load $Repack
    if ($r) {
        Check-Common $r 'repack' "repack twofly.json (version $ver, proto $proto)"
        if (Has $r 'requires_vanilla') { Bad "repack must not have requires_vanilla" }
        $files = Req $r 'extensions.repack.files' 'array'
        if ($files -and (($files -join ',') -ne 'Half-Life.exe,Half-Life.bin')) { Bad "extensions.repack.files must be Half-Life.exe, Half-Life.bin" }
        [void](Req $r 'extensions.repack.cache_dir' 'string')
        [void](Req $r 'extensions.repack.bin_label' 'string')
        if ((Req $r 'extensions.repack.bin_content_id' 'string') -and $r.extensions.repack.bin_content_id -notmatch '^[0-9a-f]{64}$') { Bad "extensions.repack.bin_content_id is not a SHA-256" }
        $parts = Req $r 'extensions.update.repack_parts' 'array'
        if ($parts -and ((($parts | Sort-Object) -join ',') -ne 'mod,stub')) { Bad "extensions.update.repack_parts must be mod, stub" }
        if ($m -and (Has $m 'extensions') -and (Has $r 'extensions')) {   # repack and mod must say the same about the game
            foreach ($k in 'requires', 'vanilla', 'multiplayer', 'state') {
                if ((Has $m.extensions $k) -and (Has $r.extensions $k) -and
                    (($m.extensions.$k | ConvertTo-Json -Depth 8 -Compress) -ne ($r.extensions.$k | ConvertTo-Json -Depth 8 -Compress))) { Bad "extensions.$k differs between mod and repack" }
            }
            if (($m.multiplayer | ConvertTo-Json -Compress) -ne ($r.multiplayer | ConvertTo-Json -Compress)) { Bad "multiplayer differs between mod and repack" }
        }
    }
}

if ($script:errs.Count) {
    foreach ($e in $script:errs) { Write-Host "  twofly.json: $e" }
    throw "twofly.json validation failed ($($script:errs.Count) error(s))"
}
