<# End-to-end test of the repack stub (fase 6) against a local fake release API.
   No internet and no game files: the "vanilla part" is a few dummy files, so
   the mod launcher stops with exit 2 (no hl.exe) after the stub did its work.
   Needs a prior build.ps1 run. Uses the test profile My Games\Half-Life-test-e2erepack.
   Cases: first start (unpack + offline), reuse, wrong/missing/damaged .bin,
   good update (in-place, .old, new stub), bad hash, read-only folder. #>
$ErrorActionPreference = 'Continue'
$root  = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$build = [IO.Path]::GetFullPath("$root\..\work\build")
$py    = [IO.Path]::GetFullPath("$root\..\..\_tools\llvm-mingw\python\bin\python.exe")
$tool  = "$build\hlrepack.exe"
$stub  = "$build\stub\Half-Life.exe"
$e2e   = "$build\e2e-repack"
$port  = 18766
$prof  = 'e2erepack'
$mg    = Join-Path ([Environment]::GetFolderPath('MyDocuments')) "My Games\Half-Life-test-$prof"
$fail  = 0
function Check($ok, $what) { if ($ok) { Write-Host "  ok   $what" } else { Write-Host "  FAIL $what"; $script:fail++ } }
function Log { if (Test-Path "$mg\logs\repack.log") { Get-Content "$mg\logs\repack.log" -Raw } else { '' } }
function Snap($d) { Get-ChildItem -LiteralPath $d -Force | Sort-Object Name | ForEach-Object { "$($_.Name) $($_.Length) $((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash)" } }
function Run-Stub([string]$api) {
    if (Test-Path "$mg\logs\repack.log") { Remove-Item "$mg\logs\repack.log" }
    if ($api) { $env:HLMOD_UPDATE_API = $api } else { $env:HLMOD_UPDATE_API = "http://127.0.0.1:$($port + 1)" } # closed port = offline
    $p = Start-Process "$e2e\app\Half-Life.exe" -ArgumentList @('--test', '--profile', $prof) -PassThru -Wait
    Remove-Item Env:\HLMOD_UPDATE_API
    $script:rc = $p.ExitCode
    return Log
}
function Start-Srv($name) {
    $p = Start-Process $py -ArgumentList @('-I', "$root\tests\e2e_server.py", $port, "$e2e\srv", $name) -PassThru -WindowStyle Hidden
    for ($i = 0; $i -lt 50; $i++) {
        try { Invoke-WebRequest "http://127.0.0.1:$port/dl/checksums.txt" -UseBasicParsing -TimeoutSec 2 | Out-Null; break } catch { Start-Sleep -Milliseconds 200 }
    }
    return $p
}
function Tool { $o = & $tool @args 2>$null; return ($o -join "`n") }

# ---- fixture: dummy vanilla, bin, exe -------------------------------------
if (Test-Path $e2e) { Remove-Item -Recurse -Force $e2e }
if (Test-Path $mg) { Remove-Item -Recurse -Force $mg }
New-Item -ItemType Directory -Force "$e2e\vanilla\valve\maps", "$e2e\other", "$e2e\app", "$e2e\srv", "$e2e\rel" | Out-Null
Set-Content "$e2e\vanilla\readme.txt" 'dummy vanilla for the e2e test' -Encoding ascii
Set-Content "$e2e\vanilla\valve\liblist.gam" 'game "dummy"' -Encoding ascii
$rnd = New-Object byte[] (3MB); (New-Object Random 7).NextBytes($rnd); [IO.File]::WriteAllBytes("$e2e\vanilla\valve\maps\big.bin", $rnd)
[IO.File]::WriteAllBytes("$e2e\vanilla\valve\maps\zeros.bin", (New-Object byte[] (2MB)))
'readme.txt', 'valve\liblist.gam', 'valve\maps\big.bin', 'valve\maps\zeros.bin' | Set-Content "$e2e\list.txt" -Encoding ascii
Tool bin "$e2e\vanilla" "$e2e\list.txt" "$e2e\app\Half-Life.bin" test-1 | Out-Null
$zip0 = Get-ChildItem "$build\out" -Filter 'half-life-online-*.zip' | Sort-Object LastWriteTime | Select-Object -Last 1
Tool exe $stub $zip0.FullName 0.0.1 "$e2e\app\Half-Life.bin" "$e2e\app\Half-Life.exe" | Out-Null
# a .bin of another build (same label, other content)
Set-Content "$e2e\other\readme.txt" 'another build' -Encoding ascii
'readme.txt' | Set-Content "$e2e\list2.txt" -Encoding ascii
Tool bin "$e2e\other" "$e2e\list2.txt" "$e2e\other.bin" test-1 | Out-Null
# release 9.9.9: the mod zip plus a marker file, and a stub asset
& "$env:SystemRoot\System32\tar.exe" -x -f $zip0.FullName -C "$e2e\rel"
Set-Content "$e2e\rel\hlmod\e2e-marker.txt" 'updated mod part' -Encoding ascii
$zname = 'half-life-online-9.9.9.zip'
& "$env:SystemRoot\System32\tar.exe" -a -c -f "$e2e\srv\$zname" -C "$e2e\rel" launcher hlmod twofly.json
Copy-Item $stub "$e2e\srv\half-life-repack-stub-9.9.9.exe"
$zsha = (Get-FileHash "$e2e\srv\$zname" -Algorithm SHA256).Hash.ToLower()
$ssha = (Get-FileHash "$e2e\srv\half-life-repack-stub-9.9.9.exe" -Algorithm SHA256).Hash.ToLower()
$goodSums = "$zsha  $zname`n$ssha  half-life-repack-stub-9.9.9.exe`n"

Write-Host '[first start, offline]'
$before = Snap "$e2e\app"
$sw = [Diagnostics.Stopwatch]::StartNew()
$log = Run-Stub ''
Check ($log -match 'no answer from the release API') 'offline noted, start continues'
Check ($sw.Elapsed.TotalSeconds -lt 15) "did not hang ($([int]$sw.Elapsed.TotalMilliseconds) ms)"
Check ($log -match 'vanilla: 4 file\(s\) unpacked') 'vanilla part unpacked'
Check ($log -match 'mod: unpacked to') 'mod part unpacked'
Check ($rc -eq 2) "mod launcher ran (exit 2 = no hl.exe in the dummy vanilla; got $rc)"
$vdir = Get-ChildItem "$mg\cache\repack\vanilla" -Directory | Select-Object -First 1
Check ($vdir -and (Get-FileHash "$($vdir.FullName)\valve\maps\big.bin").Hash -eq (Get-FileHash "$e2e\vanilla\valve\maps\big.bin").Hash) 'unpacked file identical'
Check ($log -match '--no-update --no-migrate --test --profile e2erepack') 'launcher started with --hl-dir <cache> --no-update --no-migrate + own args'
Check (-not (Compare-Object $before (Snap "$e2e\app"))) 'nothing written next to the exe'

Write-Host '[second start: reuse, repair]'
Remove-Item "$($vdir.FullName)\valve\maps\zeros.bin"
$log = Run-Stub ''
Check ($log -match 'vanilla: 1 file\(s\) missing or changed') 'missing file detected'
Check ($log -match 'vanilla: 1 file\(s\) unpacked') 'only that file repaired'
Check (Test-Path "$($vdir.FullName)\valve\maps\zeros.bin") 'file back'
$log = Run-Stub ''
Check ($log -match 'vanilla: reusing' -and $log -match 'mod: reusing') 'third start reuses both parts'

Write-Host '[wrong / missing / damaged .bin]'
Copy-Item "$e2e\app\Half-Life.bin" "$e2e\good.bin"
Copy-Item "$e2e\other.bin" "$e2e\app\Half-Life.bin" -Force
$log = Run-Stub ''
Check ($rc -eq 5 -and $log -match 'does not belong to this Half-Life.exe \(content id differs') "other .bin refused (exit $rc)"
Remove-Item "$e2e\app\Half-Life.bin"
$log = Run-Stub ''
Check ($rc -eq 5 -and $log -match 'Half-Life.bin is missing') "missing .bin reported (exit $rc)"
$b = [IO.File]::ReadAllBytes("$e2e\good.bin"); [IO.File]::WriteAllBytes("$e2e\app\Half-Life.bin", $b[0..($b.Length - 1000)])
$log = Run-Stub ''
Check ($rc -eq 5 -and $log -match 'size differs|not a Half-Life repack data file') "truncated .bin refused (exit $rc)"
$b[300] = $b[300] -bxor 0xff; [IO.File]::WriteAllBytes("$e2e\app\Half-Life.bin", $b)
Remove-Item -Recurse -Force "$mg\cache\repack\vanilla"
$log = Run-Stub ''
Check ($rc -eq 6 -and $log -match 'cannot unpack|SHA-256 mismatch') "corrupted data blob refused at unpack (exit $rc)"
Copy-Item "$e2e\good.bin" "$e2e\app\Half-Life.bin" -Force

Write-Host '[bad hash]'
Set-Content "$e2e\srv\checksums.txt" ("0" * 64 + "  $zname`n") -Encoding ascii -NoNewline
$exeHash = (Get-FileHash "$e2e\app\Half-Life.exe").Hash
$srv = Start-Srv $zname
try { $log = Run-Stub "http://127.0.0.1:$port" } finally { Stop-Process -Id $srv.Id -Force }
Check ($log -match 'SHA-256 mismatch') 'mismatch reported'
Check ((Get-FileHash "$e2e\app\Half-Life.exe").Hash -eq $exeHash) 'exe unchanged'
Check ($rc -eq 2) 'started with the current mod'

Write-Host '[read-only folder]'
Set-Content "$e2e\srv\checksums.txt" $goodSums -Encoding ascii -NoNewline
$me = [Security.Principal.WindowsIdentity]::GetCurrent().Name
icacls "$e2e\app" /deny "${me}:(WD,AD,DC)" | Out-Null   # no new files, no renames in the folder
$srv = Start-Srv $zname
try {
    $before = Snap "$e2e\app"
    $log = Run-Stub "http://127.0.0.1:$port"
    Check ($log -match 'read-only; mod 9.9.9 kept in') 'new mod kept in the cache, logged'
    Check ((Get-Content "$mg\cache\repack\update\pending.txt" -Raw) -match "sha256=$zsha") 'pending.txt names the verified zip'
    $mdir = Get-ChildItem "$mg\cache\repack\mod" -Directory | Select-Object -First 1
    Check ($mdir -and (Test-Path "$($mdir.FullName)\hlmod\e2e-marker.txt")) 'new mod part is the one in use'
    Check (-not (Compare-Object $before (Snap "$e2e\app"))) 'exe folder unchanged'
    $log = Run-Stub "http://127.0.0.1:$port"
    Check ($log -match 'using the mod 9.9.9 kept in' -and $log -match 'up to date \(mod 9.9.9') 'next start uses it, no new download'
} finally {
    Stop-Process -Id $srv.Id -Force
    icacls "$e2e\app" /remove:d $me | Out-Null
}
if (Test-Path "$mg\cache\repack\update") { Remove-Item -Recurse -Force "$mg\cache\repack\update" }

Write-Host '[good update, in place]'
$srv = Start-Srv $zname
try { $log = Run-Stub "http://127.0.0.1:$port" } finally { Stop-Process -Id $srv.Id -Force }
Check ($log -match 'SHA-256 ok for half-life-online-9.9.9.zip') 'zip hash verified'
Check ($log -match 'SHA-256 ok for half-life-repack-stub-9.9.9.exe') 'stub hash verified'
Check ($log -match 'replaced in place \(mod 9.9.9 \+ new stub\)') 'exe replaced in place'
Check (Test-Path "$e2e\app\Half-Life.exe.old") 'running exe renamed to .old'
Check ($log -match 'restarting into the updated exe' -and $log -match 'update: skipped \(just updated\)') 'restarted into the new exe'
Check ((Tool info "$e2e\app\Half-Life.exe") -match 'mod 9.9.9 \(half-life-online-9.9.9.zip') 'new exe carries mod 9.9.9'
Check ((Tool info "$e2e\app\Half-Life.exe") -match 'bin [0-9a-f]{64} \(test-1') 'new exe still names the same .bin'
Check ($rc -eq 2) "restarted exe ran the launcher (exit $rc)"
$log = Run-Stub ''
Check (-not (Test-Path "$e2e\app\Half-Life.exe.old")) '.old removed at the next start'
Check ($log -match 'mod part 9.9.9') 'next start runs mod 9.9.9 from the exe'

if (Test-Path $mg) { Remove-Item -Recurse -Force $mg }
if ($fail) { Write-Host "$fail check(s) FAILED"; exit 1 }
Write-Host 'e2e repack: all ok'
