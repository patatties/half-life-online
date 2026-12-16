<# Validates twofly.json of the mod and (optionally) the repack (AGENTS.md section 1, 4b).
   Non-Steam Half-Life line (2005 build, no Steam). Used by build.ps1 and repack\build.ps1.

   .\tests\check_twofly.ps1 [-Mod <twofly.json>] [-Repack <twofly.json>] #>
param(
    [string]$Mod,
    [string]$Repack
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Mod -and -not $Repack) { $Mod = Join-Path $root 'twofly.json' }
$BS = [char]92
$saveDir = '%DOCUMENTS%' + $BS + 'My Games' + $BS + 'Half-Life'
$script:errs = New-Object System.Collections.Generic.List[string]
function Bad($m) { $script:errs.Add($m) }
function Has($o, $name) { return ($null -ne $o) -and ($o -isnot [string]) -and ($o.PSObject.Properties.Name -contains $name) }
function Req($o, $path, $kind) {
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
$ver = (Get-Content (Join-Path $root 'VERSION') -Raw).Trim()
if ($ver -notmatch '^[0-9]+[.][0-9]+[.][0-9]+$') { throw "VERSION is not MAJOR.MINOR.PATCH: $ver" }

function Check-Common($t, $type, $label) {
    $n = $script:errs.Count
    if ((Req $t 'id' 'string') -and $t.id -ne 'half-life') { Bad "id must be half-life" }
    if ((Req $t 'title' 'string') -and $t.title -ne 'Half-Life') { Bad "title must be Half-Life" }
    if ((Req $t 'type' 'string') -and $t.type -ne $type) { Bad "type must be $type" }
    if (Req $t 'version' 'string') {
        if ($t.version -notmatch '^[0-9]+[.][0-9]+[.][0-9]+$') { Bad "version '$($t.version)' is not MAJOR.MINOR.PATCH" }
        elseif ($t.version -ne $ver) { Bad "version ($($t.version)) != VERSION ($ver)" }
    }
    if ((Req $t 'entry' 'string') -and $type -eq 'repack' -and $t.entry -ne 'Half-Life.exe') { Bad "repack entry must be Half-Life.exe" }
    if ((Req $t 'update.provider' 'string') -and $t.update.provider -ne 'github-releases') { Bad "update.provider must be github-releases" }
    if ((Req $t 'update.repo' 'string') -and $t.update.repo -ne 'patatties/half-life-online') { Bad "update.repo must be patatties/half-life-online" }
    if ((Req $t 'save_dir' 'string') -and $t.save_dir -ne $saveDir) { Bad "save_dir must be %DOCUMENTS%<BS>My Games<BS>Half-Life" }
    [void](Req $t 'multiplayer.lan' 'bool')
    if (Req $t 'multiplayer.steam' 'bool') { if ($t.multiplayer.steam -ne $false) { Bad "multiplayer.steam must be false (no Steam in this line)" } }
    [void](Req $t 'extensions' 'object')
    if ((Req $t 'extensions.schema' 'int') -and $t.extensions.schema -ne 1) { Bad "extensions.schema must be 1" }
    [void](Req $t 'extensions.launch.args' 'strarray')
    $at = Req $t 'extensions.launch.args_test' 'array'
    if ($at) { foreach ($a in '--test', '--windowed', '--mute', '--no-input-capture') { if ($at -notcontains $a) { Bad "extensions.launch.args_test lacks $a" } } }
    if ((Req $t 'extensions.requires.steam_running' 'bool') -and $t.extensions.requires.steam_running -ne $false) { Bad "extensions.requires.steam_running must be false" }
    [void](Req $t 'extensions.vanilla.label' 'string')
    [void](Req $t 'extensions.vanilla.build' 'int')
    [void](Req $t 'extensions.vanilla.protocol' 'int')
    if ((Req $t 'extensions.multiplayer.gamedir' 'string') -and $t.extensions.multiplayer.gamedir -ne 'hlmod') { Bad "extensions.multiplayer.gamedir must be hlmod" }
    foreach ($b in 'vac', 'joins_vanilla_servers', 'dedicated_server') { [void](Req $t "extensions.multiplayer.$b" 'bool') }
    foreach ($b in 'writes_next_to_exe', 'touches_vanilla', 'touches_registry') {
        if ((Req $t "extensions.state.$b" 'bool') -and $t.extensions.state.$b -ne $false) { Bad "extensions.state.$b must be false (stateless, AGENTS.md 5.4)" }
    }
    [void](Req $t 'extensions.state.dirs' 'object'); [void](Req $t 'extensions.state.test_dir' 'string')
    [void](Req $t 'extensions.update.self_updating' 'bool'); [void](Req $t 'extensions.update.release_assets' 'array')
    if (Has $t 'extensions') {
        $raw = $t.extensions | ConvertTo-Json -Depth 8
        if ($raw -match '[A-Za-z]:' + $BS + $BS + '(DEV|Users)') { Bad "extensions contain a local path" }
    }
    if ($script:errs.Count -eq $n) { Write-Host "  ok   $label" } else { Write-Host "  FAIL $label" }
}

$m = $null; $r = $null
if ($Mod) {
    $m = Load $Mod
    if ($m) {
        Check-Common $m 'mod' "mod twofly.json (version $ver)"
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
        if ($m.type -eq 'mod' -and $m.entry -ne 'hlmod/hlmod_hook.dll') { Bad "mod entry must be hlmod/hlmod_hook.dll (no separate launcher)" }
    }
}
if ($Repack) {
    $r = Load $Repack
    if ($r) {
        Check-Common $r 'repack' "repack twofly.json (version $ver)"
        if (Has $r 'requires_vanilla') { Bad "repack must not have requires_vanilla" }
        $files = Req $r 'extensions.repack.files' 'array'
        if ($files -and ($files -notcontains 'Half-Life.exe')) { Bad "extensions.repack.files must list Half-Life.exe" }
        [void](Req $r 'extensions.repack.cache_dir' 'string')
        [void](Req $r 'extensions.repack.bin_label' 'string')
        if ((Req $r 'extensions.repack.bin_content_id' 'string') -and $r.extensions.repack.bin_content_id -notmatch '^[0-9a-f]{64}$') { Bad "bin_content_id must be a lowercase SHA-256" }
        if ((Req $r 'location' 'string') -and $r.location -notmatch '^%ONEDRIVE%') { Bad "location must start with %ONEDRIVE%" }
    }
}
if ($Mod -and $Repack -and $m -and $r) {
    if ($m.version -ne $r.version) { Bad "mod and repack version differ ($($m.version) vs $($r.version))" }
}
if ($script:errs.Count -gt 0) {
    foreach ($e in $script:errs) { Write-Host "  twofly.json: $e" }
    throw "twofly.json validation failed ($($script:errs.Count) error(s))"
}
Write-Host 'twofly.json ok'
