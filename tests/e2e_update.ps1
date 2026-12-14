<# End-to-end test of the updater against a local fake release API (no internet,
   no Half-Life). Needs a prior build.ps1 run. Runs the launcher in --test mode
   against an EMPTY Half-Life dir, so hl.exe is never started.
   Cases: good update, bad hash (refused), offline (starts anyway), .old cleanup. #>
$ErrorActionPreference = 'Continue'  # launcher logs to stderr
$root  = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$build = [IO.Path]::GetFullPath("$root\..\work\build")
$py    = [IO.Path]::GetFullPath("$root\..\..\_tools\llvm-mingw\python\bin\python.exe")
$e2e   = "$build\e2e"
$port  = 18765
$fail  = 0
function Check($ok, $what) { if ($ok) { Write-Host "  ok   $what" } else { Write-Host "  FAIL $what"; $script:fail++ } }

function New-Tree {
    if (Test-Path $e2e) { Remove-Item -Recurse -Force $e2e }
    New-Item -ItemType Directory -Force "$e2e\mod", "$e2e\empty-hl", "$e2e\rel\launcher", "$e2e\rel\hlmod", "$e2e\srv" | Out-Null
    Copy-Item "$build\stage\*" "$e2e\mod" -Recurse
    Copy-Item "$build\stage\launcher\hlmod.exe" "$e2e\rel\launcher\hlmod.exe"
    Set-Content "$e2e\rel\hlmod\liblist.gam" 'game "UPDATED"' -Encoding ascii
    Set-Content "$e2e\rel\hlmod\new.txt" 'new' -Encoding ascii
    $name = 'half-life-online-9.9.9.zip'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f "$e2e\srv\$name" -C "$e2e\rel" launcher hlmod
    $sha = (Get-FileHash "$e2e\srv\$name" -Algorithm SHA256).Hash.ToLower()
    return @{ name = $name; sha = $sha }
}
function Start-Srv($name) {
    $p = Start-Process $py -ArgumentList @('-I', "$root\tests\e2e_server.py", $port, "$e2e\srv", $name) -PassThru -WindowStyle Hidden
    for ($i = 0; $i -lt 50; $i++) {
        try { Invoke-WebRequest "http://127.0.0.1:$port/dl/checksums.txt" -UseBasicParsing -TimeoutSec 2 | Out-Null; break } catch { Start-Sleep -Milliseconds 200 }
    }
    return $p
}
function Run-Launcher {
    $env:HLMOD_UPDATE_API = "http://127.0.0.1:$port"
    $o = & "$e2e\mod\launcher\hlmod.exe" --test --hl-dir "$e2e\empty-hl" 2>&1 | Out-String
    $script:rc = $LASTEXITCODE
    Remove-Item Env:\HLMOD_UPDATE_API
    return $o
}

Write-Host '[good update]'
$r = New-Tree
Set-Content "$e2e\srv\checksums.txt" "$($r.sha)  $($r.name)`n" -Encoding ascii -NoNewline
$srv = Start-Srv $r.name
try { $out = Run-Launcher } finally { Stop-Process -Id $srv.Id -Force }
Check ($out -match 'SHA-256 ok') 'hash verified'
Check ((Get-Content "$e2e\mod\hlmod\liblist.gam" -Raw) -match 'UPDATED') 'liblist.gam replaced'
Check (Test-Path "$e2e\mod\hlmod\new.txt") 'new file added'
Check (Test-Path "$e2e\mod\launcher\hlmod.exe.old") 'running exe renamed to .old'
Check ($out -match 'restarting into the updated launcher') 'restarted'
Check ($rc -eq 2) 'restarted launcher ran (exit 2 = Half-Life not found, expected)'
$out2 = & "$e2e\mod\launcher\hlmod.exe" --test --no-update --hl-dir "$e2e\empty-hl" 2>&1 | Out-String
Check (-not (Test-Path "$e2e\mod\hlmod\liblist.gam.old")) '.old removed on next start'
Check (-not (Test-Path "$e2e\mod\launcher\hlmod.exe.old")) 'exe .old removed on next start'

Write-Host '[bad hash]'
$r = New-Tree
Set-Content "$e2e\srv\checksums.txt" ("0" * 64 + "  $($r.name)`n") -Encoding ascii -NoNewline
$srv = Start-Srv $r.name
try { $out = Run-Launcher } finally { Stop-Process -Id $srv.Id -Force }
Check ($out -match 'SHA-256 mismatch') 'mismatch reported'
Check (-not (Test-Path "$e2e\mod\hlmod\new.txt")) 'nothing installed'
Check ($rc -eq 2) 'launcher still continued to start (exit 2 = no Half-Life)'

Write-Host '[offline]'
$r = New-Tree
$sw = [Diagnostics.Stopwatch]::StartNew()
$out = Run-Launcher
$sw.Stop()
Check ($out -match 'no answer from release API') 'offline noted'
Check ($rc -eq 2) 'launcher continued'
Check ($sw.Elapsed.TotalSeconds -lt 10) "did not hang ($([int]$sw.Elapsed.TotalMilliseconds) ms)"

if ($fail) { Write-Host "$fail check(s) FAILED"; exit 1 }
Write-Host 'e2e update: all ok'
