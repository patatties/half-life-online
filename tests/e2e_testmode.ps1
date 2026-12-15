<# Test mode command lines (AGENTS.md 8): "--test" must mean exactly
   "--test --windowed --mute --no-input-capture" for hlmod.exe. Uses --dry-run with a dummy
   hl.exe, so nothing is started and no game files are touched. Needs a prior build.ps1 run. #>
$ErrorActionPreference = 'Continue'
$root  = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$build = [IO.Path]::GetFullPath("$root\..\work\build")
$exe   = "$build\stage\launcher\hlmod.exe"
$dir   = "$build\e2e-testmode\hl"
$fail  = 0
function Check($ok, $what) { if ($ok) { Write-Host "  ok   $what" } else { Write-Host "  FAIL $what"; $script:fail++ } }
New-Item -ItemType Directory -Force $dir | Out-Null
Set-Content "$dir\hl.exe" 'dummy' -Encoding ascii   # never started: --dry-run

function Dry([string[]]$a) {
    $o = & $exe @a --hl-dir $dir --no-update --dry-run 2>&1 | Out-String
    $c = [regex]::Match($o, '(?m)^command: (.*)$').Groups[1].Value
    $t = [regex]::Match($o, '(?m)^test   : (.*)$').Groups[1].Value
    $m = [regex]::Match($o, '(?m)^mygames: (.*)$').Groups[1].Value
    return @{ cmd = ($c -replace '^"[^"]*" ', ''); test = $t.Trim(); mygames = $m.Trim(); raw = $o }
}

Write-Host '[--test]'
$a = Dry @('--test')
foreach ($f in '-windowed', '-width 1280', '-height 720', '-nosound', '-nojoy', '-nomousegrab', '+m_rawinput 0', '-condebug') {
    Check ($a.cmd -like "*$f*") "command line has $f"
}
Check ($a.cmd -notlike '*-fullscreen*' -and $a.cmd -notlike '*-noborder*') 'no fullscreen/borderless'
Check ($a.test -eq 'on mute=1 no-input-capture=1 quit-after=300') "test line: $($a.test)"
Check ($a.mygames -like '*\My Games\Half-Life-test') 'own profile Half-Life-test'

Write-Host '[--test == --test --windowed --mute --no-input-capture]'
$b = Dry @('--test', '--windowed', '--mute', '--no-input-capture')
Check ($b.cmd -eq $a.cmd) 'same hl.exe command line'
Check ($b.test -eq $a.test -and $b.mygames -eq $a.mygames) 'same test settings and profile'

Write-Host '[quit-after, fullscreen, profile]'
Check ((Dry @('--test', '--quit-after', '7')).test -like '*quit-after=7') '--quit-after 7'
Check ((Dry @('--test', '--quit-after', '0')).test -like '*quit-after=0') '--quit-after 0 = no limit'
$f = Dry @('--test', '--fullscreen')
Check ($f.cmd -like '*-windowed*' -and $f.cmd -notlike '*-fullscreen*') '--test --fullscreen stays windowed'
Check ((Dry @('--test', '--profile', 'client')).mygames -like '*\Half-Life-test-client') '--profile client'

Write-Host '[normal start]'
$n = Dry @()
Check ($n.test -eq 'off mute=0 no-input-capture=0 quit-after=0') "test line: $($n.test)"
Check ($n.cmd -notlike '*-nosound*' -and $n.cmd -notlike '*-nomousegrab*') 'no test options'
Check ($n.mygames -like '*\My Games\Half-Life') 'normal profile'
$mu = Dry @('--mute', '--no-input-capture')
Check ($mu.cmd -like '*-nosound*' -and $mu.cmd -like '*-nomousegrab*' -and $mu.test -like 'off mute=1 no-input-capture=1*') '--mute --no-input-capture without --test'

if ($fail) { Write-Host "$fail check(s) FAILED"; exit 1 }
Write-Host 'e2e testmode: all ok'
