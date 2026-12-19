# Blind Pester tests for Tools\Run-Gate.ps1 (PR A, spec v3, §1.1-§1.11 + Carbon Choice 3).
# Compatible with Windows PowerShell 5.1 / Pester 3.4.0 and PowerShell 7.

Describe 'Tools\Run-Gate.ps1 blind specification tests (v3)' {
    $repoRoot = (Resolve-Path (Join-Path (Split-Path $PSScriptRoot) '..')).Path
    $runGate = Join-Path $repoRoot 'Tools\Run-Gate.ps1'

    $testRoot = Join-Path (Get-PSDrive TestDrive).Root ('rg_' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
    $engine = Join-Path $testRoot 'EngineStub'
    $engineBin = Join-Path $engine 'Engine\Binaries\Win64'
    $engineBatch = Join-Path $engine 'Engine\Build\BatchFiles'
    $engineBuildDir = Join-Path $engine 'Engine\Build'
    New-Item -ItemType Directory -Force -Path $engineBin, $engineBatch, $engineBuildDir | Out-Null

    Set-Content -LiteralPath (Join-Path $engineBuildDir 'Build.version') -Encoding UTF8 -Value @'
{
  "MajorVersion": 5,
  "MinorVersion": 8,
  "PatchVersion": 4,
  "Changelist": 58902052
}
'@

    # Compiled stub UnrealEditor-Cmd.exe simulating UE 5.8.4 AutomationCommandline + AutomationControllerManager log order.
    $stubExe = Join-Path $engineBin 'UnrealEditor-Cmd.exe'
    Add-Type -OutputType ConsoleApplication -OutputAssembly $stubExe -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

public static class StubUnrealEditorCmd {
    static string Prefix(int sec, int frame) {
        return string.Format("[2026.12.18-12.00.{0:D2}:000][{1:D3}]", sec % 60, frame % 1000);
    }

    public static int Main(string[] args) {
        string cmdLog = Environment.GetEnvironmentVariable("GATE_STUB_CMDLOG");
        if (!string.IsNullOrEmpty(cmdLog)) {
            File.AppendAllText(cmdLog, string.Join(" || ", args) + Environment.NewLine, new UTF8Encoding(false));
        }

        string mode = Environment.GetEnvironmentVariable("GATE_STUB_MODE") ?? "ok";
        if (mode == "sleep") {
            string pidFile = Environment.GetEnvironmentVariable("GATE_STUB_PIDFILE");
            if (!string.IsNullOrEmpty(pidFile)) {
                File.WriteAllText(pidFile, System.Diagnostics.Process.GetCurrentProcess().Id.ToString());
            }
            Thread.Sleep(60000);
            return 0;
        }

        string absLog = null;
        string execCmds = null;
        bool isDdc = false;
        foreach (string a in args) {
            if (a.StartsWith("-AbsLog=", StringComparison.OrdinalIgnoreCase)) absLog = a.Substring(8).Trim('"');
            if (a.StartsWith("-ExecCmds=", StringComparison.OrdinalIgnoreCase)) execCmds = a.Substring(10).Trim('"');
            if (a.Equals("-run=DerivedDataCache", StringComparison.OrdinalIgnoreCase)) isDdc = true;
        }

        if (isDdc) {
            if (!string.IsNullOrEmpty(absLog)) {
                Directory.CreateDirectory(Path.GetDirectoryName(absLog));
                File.WriteAllText(absLog, Prefix(1, 0) + "LogDerivedDataCache: Display: Fill complete.\n", new UTF8Encoding(false));
            }
            return mode == "ddcfail" ? 1 : 0;
        }

        if (mode == "touch_tracked") {
            string p = Environment.GetEnvironmentVariable("GATE_STUB_TOUCH_PATH");
            if (!string.IsNullOrEmpty(p)) File.AppendAllText(p, "\n// touched\n");
        } else if (mode == "create_content") {
            string p = Environment.GetEnvironmentVariable("GATE_STUB_TOUCH_PATH");
            if (!string.IsNullOrEmpty(p)) {
                Directory.CreateDirectory(Path.GetDirectoryName(p));
                File.WriteAllText(p, "uasset");
            }
        } else if (mode == "create_untracked") {
            string p = Environment.GetEnvironmentVariable("GATE_STUB_TOUCH_PATH");
            if (!string.IsNullOrEmpty(p)) File.WriteAllText(p, "scratch");
        }

        var sb = new StringBuilder();
        int frame = 0;

        // Startup AsyncBuildIndex warning before first Test Started (allowed).
        if (mode == "async_before" || mode == "ok") {
            sb.AppendLine(Prefix(0, frame++) + "LogPoseSearch: Warning: AsyncBuildIndex startup warning");
        }

        bool hasList = execCmds != null && execCmds.IndexOf("List", StringComparison.OrdinalIgnoreCase) >= 0;
        if (hasList) {
            string listEnv = Environment.GetEnvironmentVariable("GATE_STUB_LIST");
            if (!string.IsNullOrEmpty(listEnv)) {
                string[] listNames = listEnv.Split(new[] { ';' }, StringSplitOptions.RemoveEmptyEntries);
                sb.AppendLine(Prefix(1, frame++) + "LogAutomationCommandLine: Display: Found " + listNames.Length + " Automation Tests");
                foreach (string n in listNames) {
                    sb.AppendLine(Prefix(1, frame++) + "LogAutomationCommandLine: Display: \t'" + n + "'");
                }
            }
        }

        var tests = new List<string>();
        if (execCmds != null) {
            Match m = Regex.Match(execCmds, @"RunTests\s+([^;]+)", RegexOptions.IgnoreCase);
            if (m.Success) {
                foreach (string tok in m.Groups[1].Value.Trim().Split('+')) {
                    string t = tok.Trim();
                    if (t.StartsWith("^")) t = t.Substring(1);
                    if (t.EndsWith("$")) t = t.Substring(0, t.Length - 1);
                    if (!string.IsNullOrEmpty(t)) tests.Add(t);
                }
            }
        }

        string failSet = Environment.GetEnvironmentVariable("GATE_STUB_FAIL") ?? "";
        string failMsg = Environment.GetEnvironmentVariable("GATE_STUB_FAIL_MSG") ?? "Expected value failed [C:\\Src\\Test.cpp(42)]";
        string repeatCounterFile = Environment.GetEnvironmentVariable("GATE_STUB_COUNTER");
        int launchNum = 1;
        if (!string.IsNullOrEmpty(repeatCounterFile)) {
            if (File.Exists(repeatCounterFile)) {
                launchNum = int.Parse(File.ReadAllText(repeatCounterFile).Trim()) + 1;
            }
            File.WriteAllText(repeatCounterFile, launchNum.ToString());
        }

        int sec = 2;
        for (int i = 0; i < tests.Count; i++) {
            string t = tests[i];
            sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Display: Test Started. Name={" + t + "} Path={" + t + "}");
            if (mode == "async_after" && i == 0) {
                sb.AppendLine(Prefix(sec, frame++) + "LogPoseSearch: Warning: AsyncBuildIndex mid-test warning");
            }
            if (mode == "repeat_diff") {
                sb.AppendLine(Prefix(sec, frame++) + "LogTemp: Display: [RF] StrikeOverlayContact OffBalance stand gap=" + launchNum + ".0");
            } else if (mode == "repeat_same") {
                sb.AppendLine(Prefix(sec, frame++) + "LogTemp: Display: [RF] StrikeOverlayContact OffBalance stand gap=1.0");
            } else if (mode == "repeat_nomatch") {
                sb.AppendLine(Prefix(sec, frame++) + "LogTemp: Display: unrelated output");
            }

            if (mode == "missing_completed" && i == 0) {
                continue;
            }

            bool shouldFail = !string.IsNullOrEmpty(failSet) &&
                Array.IndexOf(failSet.Split(';'), t) >= 0;
            sec++;
            if (shouldFail) {
                sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Error: Test Completed. Result={Fail} Name={" + t + "} Path={" + t + "}");
                sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Log: BeginEvents: " + t);
                sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Log: Info entry ignored");
                sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Warning: Minor warning detail");
                sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Error: " + failMsg);
                if (mode != "unterminated_events") {
                    sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Log: EndEvents: " + t);
                }
            } else {
                sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Display: Test Completed. Result={Success} Name={" + t + "} Path={" + t + "}");
                sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Log: BeginEvents: " + t);
                if (mode != "unterminated_events") {
                    sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Log: EndEvents: " + t);
                }
            }
        }

        if (mode == "extra_test") {
            string extra = "HurlingGame.Unexpected.Extra";
            sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Display: Test Started. Name={" + extra + "} Path={" + extra + "}");
            sb.AppendLine(Prefix(sec + 1, frame++) + "LogAutomationController: Display: Test Completed. Result={Success} Name={" + extra + "} Path={" + extra + "}");
            sb.AppendLine(Prefix(sec + 1, frame++) + "LogAutomationController: Log: BeginEvents: " + extra);
            sb.AppendLine(Prefix(sec + 1, frame++) + "LogAutomationController: Log: EndEvents: " + extra);
        }

        if (!string.IsNullOrEmpty(absLog)) {
            Directory.CreateDirectory(Path.GetDirectoryName(absLog));
            File.WriteAllText(absLog, sb.ToString(), new UTF8Encoding(false));
        }
        return 0;
    }
}
'@

    # Stub Build.bat: writes actions.json controlled by GATE_STUB_ACTIONS_JSON, and optionally snapshots BuildConfiguration.xml.
    $stubBuildBat = Join-Path $engineBatch 'Build.bat'
    Set-Content -LiteralPath $stubBuildBat -Encoding ASCII -Value @'
@echo off
setlocal enabledelayedexpansion
set "OUTJSON="
for %%A in (%*) do (
  set "ARG=%%~A"
  if /i "!ARG:~0,21!"=="-WriteOutdatedActions" (
    set "OUTJSON=!ARG:~22!"
  )
)
if defined GATE_STUB_BUILD_CAPTURE (
  if exist "%GATE_STUB_BUILD_CAPTURE_SRC%" (
    copy /y "%GATE_STUB_BUILD_CAPTURE_SRC%" "%GATE_STUB_BUILD_CAPTURE%" >nul
  )
)
if defined GATE_STUB_BUILD_CMDLOG (
  echo %*>>"%GATE_STUB_BUILD_CMDLOG%"
)
if defined OUTJSON (
  if defined GATE_STUB_ACTIONS_JSON (
    copy /y "%GATE_STUB_ACTIONS_JSON%" "!OUTJSON!" >nul
  ) else (
    > "!OUTJSON!" echo {"Environment":{},"Actions":[]}
  )
)
exit /b 0
'@

    function New-StubProject([string] $Tag, [switch] $GitInit, [int] $ExtraCppCount = 0) {
        $proj = Join-Path $testRoot ("proj_" + $Tag)
        $srcMain = Join-Path $proj 'Source\HurlingGame'
        $srcEd = Join-Path $proj 'Source\HurlingGameEditor'
        $binDir = Join-Path $proj 'Binaries\Win64'
        $toolsDir = Join-Path $proj 'Tools'
        $contentDir = Join-Path $proj 'Content'
        $configDir = Join-Path $proj 'Config'
        $intermDir = Join-Path $proj 'Intermediate\Build\Win64\x64\HurlingGameEditor\Development'
        New-Item -ItemType Directory -Force -Path $srcMain, $srcEd, $binDir, $toolsDir, $contentDir, $configDir, $intermDir | Out-Null

        Set-Content -LiteralPath (Join-Path $proj 'HurlingGame.uproject') -Encoding UTF8 -Value @'
{ "FileVersion": 3, "EngineAssociation": "5.8", "Modules": [ { "Name": "HurlingGame" }, { "Name": "HurlingGameEditor" } ] }
'@
        Set-Content -LiteralPath (Join-Path $proj 'Source\HurlingGame.Target.cs') -Encoding UTF8 -Value '// Target stub'
        Set-Content -LiteralPath (Join-Path $proj 'Source\HurlingGameEditor.Target.cs') -Encoding UTF8 -Value '// EditorTarget stub'
        Set-Content -LiteralPath (Join-Path $srcMain 'HurlingGame.Build.cs') -Encoding UTF8 -Value '// Build stub'
        Set-Content -LiteralPath (Join-Path $srcEd 'HurlingGameEditor.Build.cs') -Encoding UTF8 -Value '// EdBuild stub'
        Set-Content -LiteralPath (Join-Path $srcEd 'X.cpp') -Encoding UTF8 -Value '// editor cpp'
        Set-Content -LiteralPath (Join-Path $intermDir 'Makefile.bin') -Encoding ASCII -Value 'makefile'

        # Representative test set covering Full, Quarantine, Slow, and substring pair (ArrivalRing / ArrivalRingWind).
        Set-Content -LiteralPath (Join-Path $srcMain 'StubTests.cpp') -Encoding UTF8 -Value @'
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FA, "HurlingGame.RF.Alpha", 0)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FB, "HurlingGame.PT.Camera.Pro.ArrivalRing", 0)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FC, "HurlingGame.PT.Camera.Pro.ArrivalRingWind", 0)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQ, "Hurling.Match.Lifecycle", 0)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FS, "HurlingGame.PT.Pass.ThroughBallInStride", 0)
'@
        for ($i = 1; $i -le $ExtraCppCount; $i++) {
            Set-Content -LiteralPath (Join-Path $srcMain "Extra$i.cpp") -Encoding UTF8 -Value "// extra $i"
        }

        # Touch DLLs newer than sources so -NoBuild stale check passes.
        Start-Sleep -Milliseconds 50
        Set-Content -LiteralPath (Join-Path $binDir 'UnrealEditor-HurlingGame.dll') -Encoding ASCII -Value 'dll'
        Set-Content -LiteralPath (Join-Path $binDir 'UnrealEditor-HurlingGameEditor.dll') -Encoding ASCII -Value 'dll'

        # Stub <ProjectRoot>\Tools\Run-PlaytestSim.ps1 for case 15 & 17.
        Set-Content -LiteralPath (Join-Path $toolsDir 'Run-PlaytestSim.ps1') -Encoding UTF8 -Value @'
param(
    [int] $Matches = 1,
    [double] $Minutes = 2,
    [int] $Seed = 120600,
    [string] $Name = 'sim',
    [int] $Workers = 1,
    [switch] $CheckDeterminism,
    [int] $TimeoutSeconds = 14400,
    [string] $Engine = '',
    [string] $MapOptions = '?QuickMatch'
)
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$out = Join-Path $root 'Saved\Sim'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$mode = $env:GATE_STUB_SIM_MODE
if ($env:GATE_STUB_SIM_MARKER) {
    Add-Content -LiteralPath $env:GATE_STUB_SIM_MARKER -Value "$root|$Name"
}
if ($mode -eq 'throw') { throw 'Simulated sim crash' }
$body = if ($mode -eq 'diff' -and $Name.EndsWith('_r')) { "match,seed,val`n1,120600,999`n" } else { "match,seed,val`n1,120600,42`n" }
Set-Content -LiteralPath (Join-Path $out "$Name.csv") -Value $body -NoNewline -Encoding UTF8
Set-Content -LiteralPath (Join-Path $out "${Name}_camera.csv") -Value "match,seed,frame`n1,120600,1`n" -NoNewline -Encoding UTF8
'@

        if ($GitInit) {
            & git -C $proj init -q
            & git -C $proj -c user.name="Test" -c user.email="t@t" add -A
            & git -C $proj -c user.name="Test" -c user.email="t@t" commit -q -m "init"
        }
        return $proj
    }

    function Invoke-Gate([string[]] $GateArgs, [hashtable] $EnvVars = @{}) {
        $saved = @{}
        foreach ($k in $EnvVars.Keys) {
            $saved[$k] = [Environment]::GetEnvironmentVariable($k, 'Process')
            [Environment]::SetEnvironmentVariable($k, $EnvVars[$k], 'Process')
        }
        $prev = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try {
            $out = & powershell -NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File $runGate @GateArgs 2>&1
            $code = $LASTEXITCODE
            return [pscustomobject]@{ ExitCode = $code; Output = ($out -join "`n") }
        }
        finally {
            $ErrorActionPreference = $prev
            foreach ($k in $EnvVars.Keys) {
                [Environment]::SetEnvironmentVariable($k, $saved[$k], 'Process')
            }
        }
    }

    function Get-LatestRunDir([string] $Proj) {
        $gateDir = Join-Path $Proj 'Saved\Gate'
        return (Get-ChildItem -LiteralPath $gateDir -Directory | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1).FullName
    }

    $allStubTests = 'HurlingGame.RF.Alpha;HurlingGame.PT.Camera.Pro.ArrivalRing;HurlingGame.PT.Camera.Pro.ArrivalRingWind;Hurling.Match.Lifecycle;HurlingGame.PT.Pass.ThroughBallInStride'

    It 'Case 1: Tier expansion excludes Quarantine/Slow in Full, rejects Quarantine-only in Iterate, allows exact Slow in Iterate' {
        $proj = New-StubProject 'c1'
        $lock = Join-Path $testRoot 'c1.lock'
        $cmdLog = Join-Path $testRoot 'c1.cmds.txt'

        $rFull = Invoke-Gate @('-Tier','Full','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_LIST = $allStubTests; GATE_STUB_CMDLOG = $cmdLog
        }
        $rFull.ExitCode | Should Be 0
        $fullCmd = Get-Content -LiteralPath $cmdLog -Raw
        $fullCmd | Should Match '\^HurlingGame\.RF\.Alpha\$'
        $fullCmd | Should Not Match 'Hurling\.Match\.Lifecycle'
        $fullCmd | Should Not Match 'ThroughBallInStride'

        $rQ = Invoke-Gate @('-Tier','Iterate','-Tests','Hurling.Match.Lifecycle','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_MODE = 'ok' }
        $rQ.ExitCode | Should Be 2

        Remove-Item -LiteralPath $cmdLog -ErrorAction SilentlyContinue
        $rSlow = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.PT.Pass.ThroughBallInStride','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_CMDLOG = $cmdLog
        }
        $rSlow.ExitCode | Should Be 0
        (Get-Content -LiteralPath $cmdLog -Raw) | Should Match '\^HurlingGame\.PT\.Pass\.ThroughBallInStride\$'
    }

    It 'Case 2 & 3: Deterministic flags order, -NonDeterministic / HURL_TEST_NONDET=1 removal, and -ExtraArgs -dpcvars merge' {
        $proj = New-StubProject 'c2'
        $lock = Join-Path $testRoot 'c2.lock'
        $cmdLog = Join-Path $testRoot 'c2.cmds.txt'

        $rDef = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_CMDLOG = $cmdLog
        }
        $rDef.ExitCode | Should Be 0
        $cDef = Get-Content -LiteralPath $cmdLog -Raw
        $cDef | Should Match '-UseFixedTimeStep \|\| -FPS=60 \|\| -Deterministic \|\| -dpcvars=p\.Chaos\.Solver\.Deterministic=1,a\.ParallelAnimEvaluation=0,a\.ParallelAnimUpdate=0,a\.ParallelAnimInterpolation=0,tick\.AllowAsyncComponentTicks=0'

        Remove-Item -LiteralPath $cmdLog
        $rNd = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-NonDeterministic','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_CMDLOG = $cmdLog
        }
        $rNd.ExitCode | Should Be 0
        $cNd = Get-Content -LiteralPath $cmdLog -Raw
        $cNd | Should Not Match '-UseFixedTimeStep|-FPS=60|-Deterministic|-dpcvars='

        Remove-Item -LiteralPath $cmdLog
        $rEnv = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_CMDLOG = $cmdLog; HURL_TEST_NONDET = '1'
        }
        $rEnv.ExitCode | Should Be 0
        (Get-Content -LiteralPath $cmdLog -Raw) | Should Not Match '-UseFixedTimeStep|-FPS=60|-Deterministic|-dpcvars='

        $rRepNd = Invoke-Gate @('-Tier','Repeat','-Tests','HurlingGame.RF.Alpha','-Count','2','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            HURL_TEST_NONDET = '1'
        }
        $rRepNd.ExitCode | Should Be 2

        Remove-Item -LiteralPath $cmdLog
        $rMerge = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-ExtraArgs','-dpcvars=foo=1','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_CMDLOG = $cmdLog
        }
        $rMerge.ExitCode | Should Be 0
        $cMerge = Get-Content -LiteralPath $cmdLog -Raw
        ([regex]::Matches($cMerge, '-dpcvars=')).Count | Should Be 1
        $cMerge | Should Match 'foo=1'
        $cMerge | Should Match 'p\.Chaos\.Solver\.Deterministic=1'
    }

    It 'Case 4: Lock contention waits and succeeds on release, overwrites stale owner file, and exits 4 on timeout' {
        $proj = New-StubProject 'c4'
        $lock = Join-Path $testRoot 'c4.lock'
        $owner = "$lock.owner.json"

        # Stale owner file with free lock is overwritten.
        Set-Content -LiteralPath $owner -Value '{"pid":999999}' -Encoding UTF8
        $rStale = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_MODE = 'ok' }
        $rStale.ExitCode | Should Be 0

        # Holder releases within wait -> Run-Gate proceeds.
        $holder = Start-Process -FilePath powershell -WindowStyle Hidden -PassThru -ArgumentList @(
            '-NoProfile','-Command',
            "`$fs = [IO.File]::Open('$lock',[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None); Start-Sleep -Seconds 3; `$fs.Dispose()"
        )
        Start-Sleep -Milliseconds 500
        $rRel = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-LockWaitMin','1','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_MODE = 'ok' }
        $holder.WaitForExit()
        $rRel.ExitCode | Should Be 0

        # Holder keeps lock past LockWaitMin -> exit 4.
        $fs = [IO.File]::Open($lock, [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
        try {
            $rTo = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-LockWaitMin','1','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_MODE = 'ok' }
            $rTo.ExitCode | Should Be 4
        }
        finally { $fs.Dispose() }
    }

    It 'Case 5 & 6: Foreign Unreal exits 4; killing Run-Gate mid-launch kills child via Job Object and frees lock' {
        $proj = New-StubProject 'c56'
        $lock = Join-Path $testRoot 'c56.lock'

        # Case 6: kill Run-Gate mid-launch -> child gone within 5 s, lock immediately free.
        $pidFile = Join-Path $testRoot 'c56.child.pid'
        $savedMode = [Environment]::GetEnvironmentVariable('GATE_STUB_MODE', 'Process')
        $savedPid = [Environment]::GetEnvironmentVariable('GATE_STUB_PIDFILE', 'Process')
        [Environment]::SetEnvironmentVariable('GATE_STUB_MODE', 'sleep', 'Process')
        [Environment]::SetEnvironmentVariable('GATE_STUB_PIDFILE', $pidFile, 'Process')
        $rgProc = Start-Process -FilePath powershell -WindowStyle Hidden -PassThru -ArgumentList @(
            '-NoProfile','-ExecutionPolicy','Bypass','-File',$runGate,
            '-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock
        )
        try {
            $sw = [Diagnostics.Stopwatch]::StartNew()
            while (-not (Test-Path -LiteralPath $pidFile) -and $sw.Elapsed.TotalSeconds -lt 15) { Start-Sleep -Milliseconds 200 }
            (Test-Path -LiteralPath $pidFile) | Should Be $true
            $childPid = [int](Get-Content -LiteralPath $pidFile -Raw).Trim()
            Stop-Process -Id $rgProc.Id -Force
            $rgProc.WaitForExit(5000) | Out-Null
            $sw.Restart()
            $childAlive = $true
            while ($sw.Elapsed.TotalSeconds -lt 5) {
                if (-not (Get-Process -Id $childPid -ErrorAction SilentlyContinue)) { $childAlive = $false; break }
                Start-Sleep -Milliseconds 200
            }
            $childAlive | Should Be $false
        }
        finally {
            [Environment]::SetEnvironmentVariable('GATE_STUB_MODE', $savedMode, 'Process')
            [Environment]::SetEnvironmentVariable('GATE_STUB_PIDFILE', $savedPid, 'Process')
            if (-not $rgProc.HasExited) { Stop-Process -Id $rgProc.Id -Force -ErrorAction SilentlyContinue }
        }
        $rAfter = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_MODE = 'ok' }
        $rAfter.ExitCode | Should Be 0

        # Case 5: foreign UnrealEditor-Cmd process -> exit 4.
        [Environment]::SetEnvironmentVariable('GATE_STUB_MODE', 'sleep', 'Process')
        $foreign = Start-Process -FilePath $stubExe -WindowStyle Hidden -PassThru
        [Environment]::SetEnvironmentVariable('GATE_STUB_MODE', $savedMode, 'Process')
        try {
            Start-Sleep -Milliseconds 500
            $rFor = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-LockWaitMin','1','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_MODE = 'ok' }
            $rFor.ExitCode | Should Be 4
        }
        finally {
            if (-not $foreign.HasExited) { Stop-Process -Id $foreign.Id -Force -ErrorAction SilentlyContinue }
        }
    }

    It 'Case 7, 10, 13: Red test, Rerun -FromRun, real 5.8.4 BeginEvents/EndEvents parsing, unterminated BeginEvents, and Baseline' {
        $proj = New-StubProject 'c7'
        $lock = Join-Path $testRoot 'c7.lock'
        $cmdLog = Join-Path $testRoot 'c7.cmds.txt'

        $rRed = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha,HurlingGame.PT.Camera.Pro.ArrivalRing$','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_FAIL = 'HurlingGame.RF.Alpha'; GATE_STUB_FAIL_MSG = 'Mismatch A [C:\Src\T.cpp(10)]'
        }
        $rRed.ExitCode | Should Be 1
        $run1 = Get-LatestRunDir $proj
        $failedTxt = (Get-Content -LiteralPath (Join-Path $run1 'failed.txt') -Raw).Trim()
        $failedTxt | Should Be 'HurlingGame.RF.Alpha'

        # Case 13: messages parsed from BeginEvents..EndEvents after Test Completed; excludes Test Completed and Log: entries.
        $csvRows = @(Import-Csv -LiteralPath (Join-Path $run1 'iterate.results.csv'))
        $alphaRow = $csvRows | Where-Object { $_.name -eq 'HurlingGame.RF.Alpha' }
        $alphaRow.result | Should Be 'Fail'
        $alphaRow.messages | Should Match 'Minor warning detail'
        $alphaRow.messages | Should Match 'Mismatch A'
        $alphaRow.messages | Should Not Match 'Test Completed'
        $alphaRow.messages | Should Not Match 'Info entry ignored'

        # Case 7: Rerun -FromRun launches once with exactly failed names.
        $rRerun = Invoke-Gate @('-Tier','Rerun','-FromRun',$run1,'-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_CMDLOG = $cmdLog
        }
        $rRerun.ExitCode | Should Be 0
        $rerunCmd = Get-Content -LiteralPath $cmdLog -Raw
        $rerunCmd | Should Match '\^HurlingGame\.RF\.Alpha\$'
        $rerunCmd | Should Not Match 'ArrivalRing'

        # Case 10: Baseline comparison: changed message -> 1, newly passing -> 0.
        $baseCsv = Join-Path $run1 'iterate.results.csv'
        $rChanged = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha,HurlingGame.PT.Camera.Pro.ArrivalRing$','-NoBuild','-Baseline',$baseCsv,'-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_FAIL = 'HurlingGame.RF.Alpha'; GATE_STUB_FAIL_MSG = 'Different error B [C:\Src\T.cpp(10)]'
        }
        $rChanged.ExitCode | Should Be 1

        $rFixed = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha,HurlingGame.PT.Camera.Pro.ArrivalRing$','-NoBuild','-Baseline',$baseCsv,'-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'
        }
        $rFixed.ExitCode | Should Be 0

        # Case 13: Unterminated BeginEvents -> exit 6.
        $rUnterm = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'unterminated_events'
        }
        $rUnterm.ExitCode | Should Be 6
    }

    It 'Case 8: Missing Test Completed -> 6; AsyncBuildIndex after Test Started -> 6, before -> 0' {
        $proj = New-StubProject 'c8'
        $lock = Join-Path $testRoot 'c8.lock'

        $rMiss = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'missing_completed'
        }
        $rMiss.ExitCode | Should Be 6

        $rAfter = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'async_after'
        }
        $rAfter.ExitCode | Should Be 6

        $rBefore = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'async_before'
        }
        $rBefore.ExitCode | Should Be 0
    }

    It 'Case 9: Repeat mismatch -> 7 with repeat-diff.txt; zero pattern matches -> 7; -Count 1 -> 2' {
        $proj = New-StubProject 'c9'
        $lock = Join-Path $testRoot 'c9.lock'
        $ctr = Join-Path $testRoot 'c9.ctr'

        $rOne = Invoke-Gate @('-Tier','Repeat','-Tests','HurlingGame.RF.Alpha','-Count','1','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{}
        $rOne.ExitCode | Should Be 2

        $rDiff = Invoke-Gate @('-Tier','Repeat','-Tests','HurlingGame.RF.Alpha','-Count','2','-ComparePattern','^LogTemp: Display: \[RF\] StrikeOverlayContact','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'repeat_diff'; GATE_STUB_COUNTER = $ctr
        }
        $rDiff.ExitCode | Should Be 7
        $runDiff = Get-LatestRunDir $proj
        (Test-Path -LiteralPath (Join-Path $runDiff 'repeat-diff.txt')) | Should Be $true
        (Get-Content -LiteralPath (Join-Path $runDiff 'repeat-diff.txt') -Raw) | Should Match '2'

        $rZero = Invoke-Gate @('-Tier','Repeat','-Tests','HurlingGame.RF.Alpha','-Count','2','-ComparePattern','^LogTemp: Display: NEVER_MATCHES','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'repeat_nomatch'
        }
        $rZero.ExitCode | Should Be 7
    }

    It 'Case 11 & 12: Missing engine -> 3; version mismatch -> 3; -DryRun -> 0 with no lock/launch' {
        $proj = New-StubProject 'c11'
        $lock = Join-Path $testRoot 'c11.lock'

        $rMiss = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',(Join-Path $testRoot 'NoSuchEngine'),'-ProjectRoot',$proj,'-LockPath',$lock) @{}
        $rMiss.ExitCode | Should Be 3

        $badEng = Join-Path $testRoot 'Engine59'
        New-Item -ItemType Directory -Force -Path (Join-Path $badEng 'Engine\Binaries\Win64'), (Join-Path $badEng 'Engine\Build\BatchFiles') | Out-Null
        Copy-Item -LiteralPath $stubExe -Destination (Join-Path $badEng 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe')
        Copy-Item -LiteralPath $stubBuildBat -Destination (Join-Path $badEng 'Engine\Build\BatchFiles\Build.bat')
        Set-Content -LiteralPath (Join-Path $badEng 'Engine\Build\Build.version') -Value '{"MajorVersion":5,"MinorVersion":9,"PatchVersion":0,"Changelist":61469031}' -Encoding UTF8
        $rVer = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$badEng,'-ProjectRoot',$proj,'-LockPath',$lock) @{}
        $rVer.ExitCode | Should Be 3

        $dryLock = Join-Path $testRoot 'c11_dry.lock'
        $rDry = Invoke-Gate @('-Tier','Full','-DryRun','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$dryLock) @{}
        $rDry.ExitCode | Should Be 0
        (Test-Path -LiteralPath $dryLock) | Should Be $false
        $dryRunDir = Get-LatestRunDir $proj
        $dryJson = Get-Content -LiteralPath (Join-Path $dryRunDir 'summary.json') -Raw | ConvertFrom-Json
        $dryJson.dryRun | Should Be $true
    }

    It 'Case 14: Exact ^name$ anchoring, List only in Full, List mismatch -> 2, extra completed test -> 2' {
        $proj = New-StubProject 'c14'
        $lock = Join-Path $testRoot 'c14.lock'
        $cmdLog = Join-Path $testRoot 'c14.cmds.txt'

        $rAnc = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.PT.Camera.Pro.ArrivalRing$','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_CMDLOG = $cmdLog
        }
        $rAnc.ExitCode | Should Be 0
        $cAnc = Get-Content -LiteralPath $cmdLog -Raw
        $cAnc | Should Match '\^HurlingGame\.PT\.Camera\.Pro\.ArrivalRing\$'
        $cAnc | Should Not Match 'ArrivalRingWind'
        $cAnc | Should Not Match 'Automation List;'

        Remove-Item -LiteralPath $cmdLog
        $rFull = Invoke-Gate @('-Tier','Full','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_LIST = $allStubTests; GATE_STUB_CMDLOG = $cmdLog
        }
        $rFull.ExitCode | Should Be 0
        (Get-Content -LiteralPath $cmdLog -Raw) | Should Match 'Automation List;'

        $rBadList = Invoke-Gate @('-Tier','Full','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_LIST = 'HurlingGame.RF.Alpha'
        }
        $rBadList.ExitCode | Should Be 2

        $rExtra = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'extra_test'
        }
        $rExtra.ExitCode | Should Be 2
    }

    It 'Case 15: Sims use <ProjectRoot>\Tools\Run-PlaytestSim.ps1; throw -> 6, diff -> 7, wrong ExpectHashes -> 8, malformed -> 2' {
        $proj = New-StubProject 'c15'
        $lock = Join-Path $testRoot 'c15.lock'
        $marker = Join-Path $testRoot 'c15.sim.marker'

        $rBad = Invoke-Gate @('-Tier','Sim','-Sims','Team2','-ExpectHashes','Team2.Stats=NOTHEX','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{}
        $rBad.ExitCode | Should Be 2

        $rThrow = Invoke-Gate @('-Tier','Sim','-Sims','Team2','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_SIM_MODE = 'throw'; GATE_STUB_SIM_MARKER = $marker
        }
        $rThrow.ExitCode | Should Be 6
        (Get-Content -LiteralPath $marker -Raw) | Should Match ([regex]::Escape($proj))

        $rDiff = Invoke-Gate @('-Tier','Sim','-Sims','Team2','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_SIM_MODE = 'diff'
        }
        $rDiff.ExitCode | Should Be 7

        $rWrong = Invoke-Gate @('-Tier','Sim','-Sims','Team2','-ExpectHashes','Team2.Stats=00000000','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_SIM_MODE = 'ok'
        }
        $rWrong.ExitCode | Should Be 8
    }

    It 'Case 16: Git check skips non-git root, flags tracked/Content changes with 6, ignores untracked outside Content/Config' {
        $projNoGit = New-StubProject 'c16_nogit'
        $lock = Join-Path $testRoot 'c16.lock'
        $rNoGit = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$projNoGit,'-LockPath',$lock) @{ GATE_STUB_MODE = 'ok' }
        $rNoGit.ExitCode | Should Be 0
        $sumNoGit = Get-Content -LiteralPath (Join-Path (Get-LatestRunDir $projNoGit) 'summary.json') -Raw | ConvertFrom-Json
        $sumNoGit.gitCheck | Should Be 'skipped'

        $projGit = New-StubProject 'c16_git' -GitInit
        $rTracked = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$projGit,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'touch_tracked'; GATE_STUB_TOUCH_PATH = (Join-Path $projGit 'Source\HurlingGame\StubTests.cpp')
        }
        $rTracked.ExitCode | Should Be 6
        & git -C $projGit checkout -- .
        # Re-touch stub DLLs after git checkout updates StubTests.cpp mtime (otherwise §1.8 item 5 rightly exits 5).
        Start-Sleep -Milliseconds 50
        Set-Content -LiteralPath (Join-Path $projGit 'Binaries\Win64\UnrealEditor-HurlingGame.dll') -Encoding ASCII -Value 'dll'
        Set-Content -LiteralPath (Join-Path $projGit 'Binaries\Win64\UnrealEditor-HurlingGameEditor.dll') -Encoding ASCII -Value 'dll'

        $rContent = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$projGit,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'create_content'; GATE_STUB_TOUCH_PATH = (Join-Path $projGit 'Content\x.uasset')
        }
        $rContent.ExitCode | Should Be 6
        Remove-Item -LiteralPath (Join-Path $projGit 'Content\x.uasset') -Force

        $rUntracked = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$projGit,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'create_untracked'; GATE_STUB_TOUCH_PATH = (Join-Path $projGit 'scratch_note.txt')
        }
        $rUntracked.ExitCode | Should Be 0
    }

    It 'Case 17: Composite Final precedence: red Full (1) + sim diff (7) -> 7; red Full (1) + sim infra (6) -> 6' {
        $proj = New-StubProject 'c17'
        $lock = Join-Path $testRoot 'c17.lock'

        $r7 = Invoke-Gate @('-Tier','Final','-NoBuild','-SkipVariable','-CheckDeterminism','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_LIST = $allStubTests; GATE_STUB_FAIL = 'HurlingGame.RF.Alpha'; GATE_STUB_SIM_MODE = 'diff'
        }
        $r7.ExitCode | Should Be 7

        $r6 = Invoke-Gate @('-Tier','Final','-NoBuild','-SkipVariable','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_MODE = 'ok'; GATE_STUB_LIST = $allStubTests; GATE_STUB_FAIL = 'HurlingGame.RF.Alpha'; GATE_STUB_SIM_MODE = 'throw'
        }
        $r6.ExitCode | Should Be 6
    }

    It 'Case 18: Build edges: Build -NoBuild -> 2; missing editor DLL -> 3; adaptive-unity scope exempts HurlingGameEditor and catches HurlingGame' {
        $proj = New-StubProject 'c18' -ExtraCppCount 35
        $lock = Join-Path $testRoot 'c18.lock'

        $rBnb = Invoke-Gate @('-Tier','Build','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{}
        $rBnb.ExitCode | Should Be 2

        # Adaptive unity allows direct compile of HurlingGameEditor (<32 cpps).
        $edCpp = (Join-Path $proj 'Source\HurlingGameEditor\X.cpp').Replace('\', '\\')
        $actEd = Join-Path $testRoot 'c18_ed.json'
        Set-Content -LiteralPath $actEd -Encoding UTF8 -Value "{`"Environment`":{},`"Actions`":[{`"Id`":1,`"CommandPath`":`"cmd.exe`",`"CommandArguments`":`"/c rem $edCpp`",`"WorkingDirectory`":`"$($proj.Replace('\','\\'))`",`"PrerequisiteActions`":[]}]}"
        $rEdOk = Invoke-Gate @('-Tier','Build','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_ACTIONS_JSON = $actEd }
        $rEdOk.ExitCode | Should Be 0

        # Direct compile of HurlingGame (>=32 cpps) -> exit 5.
        $mainCpp = (Join-Path $proj 'Source\HurlingGame\Extra1.cpp').Replace('\', '\\')
        $actMain = Join-Path $testRoot 'c18_main.json'
        Set-Content -LiteralPath $actMain -Encoding UTF8 -Value "{`"Environment`":{},`"Actions`":[{`"Id`":1,`"CommandPath`":`"cmd.exe`",`"CommandArguments`":`"/c rem $mainCpp`",`"WorkingDirectory`":`"$($proj.Replace('\','\\'))`",`"PrerequisiteActions`":[]}]}"
        $rMainFail = Invoke-Gate @('-Tier','Build','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_ACTIONS_JSON = $actMain }
        $rMainFail.ExitCode | Should Be 5

        # Missing UnrealEditor-HurlingGameEditor.dll under -NoBuild -> exit 3.
        Remove-Item -LiteralPath (Join-Path $proj 'Binaries\Win64\UnrealEditor-HurlingGameEditor.dll') -Force
        $rMissDll = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NoBuild','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_MODE = 'ok' }
        $rMissDll.ExitCode | Should Be 3
    }

    It 'Case 19: -NonUnity (Carbon Choice 3) uses BuildConfiguration.xml, deletes Makefile.bin, never edits Build.cs, enforces nonunity.built' {
        $proj = New-StubProject 'c19' -ExtraCppCount 35
        $lock = Join-Path $testRoot 'c19.lock'

        $rFinNu = Invoke-Gate @('-Tier','Final','-NonUnity','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{}
        $rFinNu.ExitCode | Should Be 2
        $rItNu = Invoke-Gate @('-Tier','Iterate','-Tests','HurlingGame.RF.Alpha','-NonUnity','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{}
        $rItNu.ExitCode | Should Be 2

        $buildCs = Join-Path $proj 'Source\HurlingGame\HurlingGame.Build.cs'
        $hashBefore = (Get-FileHash -LiteralPath $buildCs -Algorithm SHA256).Hash
        $bcXml = Join-Path $proj 'Saved\UnrealBuildTool\BuildConfiguration.xml'
        $capturedXml = Join-Path $testRoot 'c19_captured_bc.xml'
        $makefile = Join-Path $proj 'Intermediate\Build\Win64\x64\HurlingGameEditor\Development\Makefile.bin'

        # Action containing only Module.HurlingGame.gen.cpp -> allowed (exit 0).
        $actGen = Join-Path $testRoot 'c19_gen.json'
        Set-Content -LiteralPath $actGen -Encoding UTF8 -Value "{`"Environment`":{},`"Actions`":[{`"Id`":1,`"CommandPath`":`"cmd.exe`",`"CommandArguments`":`"/c rem Module.HurlingGame.gen.cpp`",`"WorkingDirectory`":`"$($proj.Replace('\','\\'))`",`"PrerequisiteActions`":[]}]}"
        $rNuOk = Invoke-Gate @('-Tier','Build','-NonUnity','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{
            GATE_STUB_ACTIONS_JSON = $actGen
            GATE_STUB_BUILD_CAPTURE_SRC = $bcXml
            GATE_STUB_BUILD_CAPTURE = $capturedXml
        }
        $rNuOk.ExitCode | Should Be 0
        (Test-Path -LiteralPath $capturedXml) | Should Be $true
        $xmlTxt = Get-Content -LiteralPath $capturedXml -Raw
        $xmlTxt | Should Match '<DisableUnityBuild>'
        $xmlTxt | Should Match '<Item>HurlingGame</Item>'
        $xmlTxt | Should Match '<Item>HurlingGameEditor</Item>'
        (Test-Path -LiteralPath $bcXml) | Should Be $false
        (Test-Path -LiteralPath $makefile) | Should Be $false
        (Get-FileHash -LiteralPath $buildCs -Algorithm SHA256).Hash | Should Be $hashBefore

        # While nonunity.built exists, -Tier Slow -> exit 5.
        $rSlowNu = Invoke-Gate @('-Tier','Slow','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_MODE = 'ok' }
        $rSlowNu.ExitCode | Should Be 5

        # Action containing Module.HurlingGame.1.cpp under -NonUnity -> exit 5.
        $actUnity = Join-Path $testRoot 'c19_unity.json'
        Set-Content -LiteralPath $actUnity -Encoding UTF8 -Value "{`"Environment`":{},`"Actions`":[{`"Id`":1,`"CommandPath`":`"cmd.exe`",`"CommandArguments`":`"/c rem Module.HurlingGame.1.cpp`",`"WorkingDirectory`":`"$($proj.Replace('\','\\'))`",`"PrerequisiteActions`":[]}]}"
        $rNuBad = Invoke-Gate @('-Tier','Build','-NonUnity','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{ GATE_STUB_ACTIONS_JSON = $actUnity }
        $rNuBad.ExitCode | Should Be 5

        # Leftover nonunity.active is cleaned up by the next normal Build.
        Set-Content -LiteralPath (Join-Path $proj 'Saved\Gate\nonunity.active') -Value 'stale' -Encoding ASCII
        $rRecover = Invoke-Gate @('-Tier','Build','-Engine',$engine,'-ProjectRoot',$proj,'-LockPath',$lock) @{}
        $rRecover.ExitCode | Should Be 0
        (Test-Path -LiteralPath (Join-Path $proj 'Saved\Gate\nonunity.active')) | Should Be $false
        (Test-Path -LiteralPath (Join-Path $proj 'Saved\Gate\nonunity.built')) | Should Be $false
    }
}
