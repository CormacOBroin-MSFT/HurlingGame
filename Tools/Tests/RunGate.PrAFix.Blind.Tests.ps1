# Blind Pester tests for PR A adversarial review fixes (R1, R2, R3, R5).
# Compatible with Windows PowerShell 5.1 / Pester 3.4.0 and PowerShell 7.

Describe 'Tools\Run-Gate.ps1 blind tests for review fixes (R1-R3, R5)' {
    $repoRoot = (Resolve-Path (Join-Path (Split-Path $PSScriptRoot) '..')).Path
    $runGate = Join-Path $repoRoot 'Tools\Run-Gate.ps1'

    $testRoot = Join-Path (Get-PSDrive TestDrive).Root ('rgfix_' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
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

    # Stub UnrealEditor-Cmd.exe that records argv and emits UE 5.8.4 Automation logs.
    $stubExe = Join-Path $engineBin 'UnrealEditor-Cmd.exe'
    Add-Type -OutputType ConsoleApplication -OutputAssembly $stubExe -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;

public static class StubUnrealEditorCmdFix {
    static string Prefix(int sec, int frame) {
        return string.Format("[2026.12.19-01.00.{0:D2}:000][{1:D3}]", sec % 60, frame % 1000);
    }

    public static int Main(string[] args) {
        string cmdLog = Environment.GetEnvironmentVariable("GATEFIX_CMDLOG");
        if (!string.IsNullOrEmpty(cmdLog)) {
            File.AppendAllText(cmdLog, string.Join(" || ", args) + Environment.NewLine, new UTF8Encoding(false));
        }

        string absLog = null;
        string execCmds = null;
        foreach (string a in args) {
            if (a.StartsWith("-AbsLog=", StringComparison.OrdinalIgnoreCase)) absLog = a.Substring(8).Trim('"');
            if (a.StartsWith("-ExecCmds=", StringComparison.OrdinalIgnoreCase)) execCmds = a.Substring(10).Trim('"');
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

        string failSet = Environment.GetEnvironmentVariable("GATEFIX_FAIL") ?? "";
        string failMsg = Environment.GetEnvironmentVariable("GATEFIX_FAIL_MSG") ?? "known baseline fail";
        var sb = new StringBuilder();
        int frame = 0;
        int sec = 1;
        foreach (string t in tests) {
            sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Display: Test Started. Name={" + t + "} Path={" + t + "}");
            bool isFail = failSet.IndexOf(t, StringComparison.OrdinalIgnoreCase) >= 0;
            string res = isFail ? "Fail" : "Success";
            string verb = isFail ? "Error" : "Display";
            sb.AppendLine(Prefix(sec + 1, frame++) + "LogAutomationController: " + verb + ": Test Completed. Result={" + res + "} Name={" + t + "} Path={" + t + "}");
            sb.AppendLine(Prefix(sec + 1, frame++) + "LogAutomationController: Log: BeginEvents: " + t);
            if (isFail) {
                sb.AppendLine(Prefix(sec + 1, frame++) + "LogAutomationController: Error: " + failMsg);
            }
            sb.AppendLine(Prefix(sec + 1, frame++) + "LogAutomationController: Log: EndEvents: " + t);
            sec += 2;
        }
        if (!string.IsNullOrEmpty(absLog)) {
            Directory.CreateDirectory(Path.GetDirectoryName(absLog));
            File.WriteAllText(absLog, sb.ToString(), new UTF8Encoding(false));
        }
        return 0;
    }
}
'@

    # Small sleeper executable spawned by stub Build.bat / build actions to verify Job Object cleanup on kill (R3).
    $sleeperExe = Join-Path $testRoot 'BuildWorkerStub.exe'
    Add-Type -OutputType ConsoleApplication -OutputAssembly $sleeperExe -TypeDefinition @'
using System;
using System.Diagnostics;
using System.IO;
using System.Threading;

public static class BuildWorkerStub {
    public static int Main(string[] args) {
        string pidFile = args.Length > 0 ? args[0] : Environment.GetEnvironmentVariable("GATEFIX_WORKER_PIDFILE");
        if (!string.IsNullOrEmpty(pidFile)) {
            File.WriteAllText(pidFile, Process.GetCurrentProcess().Id.ToString());
        }
        Thread.Sleep(60000);
        return 0;
    }
}
'@

    # Stub Build.bat that supports:
    #   GATEFIX_BUILD_MODE=sleep_export  -> spawns BuildWorkerStub.exe and waits (for R3 Job Object test)
    #   GATEFIX_BUILD_MODE=fwd_warning   -> writes actions.json whose single action prints a forward-slash project warning (for R5)
    #   default                          -> writes empty actions.json
    $stubBuildBat = Join-Path $engineBatch 'Build.bat'
    Set-Content -LiteralPath $stubBuildBat -Encoding ASCII -Value @"
@echo off
setlocal enabledelayedexpansion
set ACTIONS_OUT=
for %%A in (%*) do (
    set "ARG=%%~A"
    if /I "!ARG:~0,21!"=="-WriteOutdatedActions" (
        set "ACTIONS_OUT=!ARG:~22!"
    )
)
if /I "%GATEFIX_BUILD_MODE%"=="sleep_export" (
    "$sleeperExe" "%GATEFIX_WORKER_PIDFILE%"
    exit /b 0
)
if /I "%GATEFIX_BUILD_MODE%"=="fwd_warning" (
    if not "!ACTIONS_OUT!"=="" (
        powershell -NoProfile -Command "`$j = @{ Environment = @{}; Actions = @(@{ Id = '1'; StatusDescription = 'Compile'; CommandPath = '$env:ComSpec'; CommandArguments = '/c echo ' + `$env:GATEFIX_FWD_WARNING; WorkingDirectory = `$env:GATEFIX_PROJ_ROOT; PrerequisiteActions = @() }) } | ConvertTo-Json -Depth 5; [IO.File]::WriteAllText('!ACTIONS_OUT!', `$j)"
    )
    exit /b 0
)
if not "!ACTIONS_OUT!"=="" (
    echo {"Environment":{},"Actions":[]} > "!ACTIONS_OUT!"
)
exit /b 0
"@

    function New-StubProject {
        param([string] $Tag)
        $proj = Join-Path $testRoot ("proj_" + $Tag + "_" + [Guid]::NewGuid().ToString('N').Substring(0, 6))
        New-Item -ItemType Directory -Force -Path (Join-Path $proj 'Source\HurlingGame'), (Join-Path $proj 'Source\HurlingGameEditor'), (Join-Path $proj 'Binaries\Win64'), (Join-Path $proj 'Tools'), (Join-Path $proj 'Saved\Sim') | Out-Null
        Set-Content -LiteralPath (Join-Path $proj 'HurlingGame.uproject') -Encoding UTF8 -Value '{"FileVersion":3,"EngineAssociation":"5.8"}'
        Set-Content -LiteralPath (Join-Path $proj 'Source\HurlingGame\HurlingGame.Build.cs') -Encoding UTF8 -Value '// stub'
        Set-Content -LiteralPath (Join-Path $proj 'Source\HurlingGame\SampleTests.cpp') -Encoding UTF8 -Value @'
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTestA, "HurlingGame.RF.TestA", 0)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTestB, "HurlingGame.RF.TestB", 0)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQuarantine, "Hurling.Match.Lifecycle", 0)
'@
        # Fresh DLLs newer than Source\
        Start-Sleep -Milliseconds 50
        Set-Content -LiteralPath (Join-Path $proj 'Binaries\Win64\UnrealEditor-HurlingGame.dll') -Encoding ASCII -Value 'dll'
        Set-Content -LiteralPath (Join-Path $proj 'Binaries\Win64\UnrealEditor-HurlingGameEditor.dll') -Encoding ASCII -Value 'dll'
        return $proj
    }

    function Invoke-Gate {
        param([string[]] $GateArgs, [hashtable] $EnvVars = @{})
        $saved = @{}
        foreach ($k in $EnvVars.Keys) {
            $saved[$k] = [Environment]::GetEnvironmentVariable($k)
            [Environment]::SetEnvironmentVariable($k, $EnvVars[$k])
        }
        try {
            $psExe = (Get-Process -Id $PID).Path
            $allArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $runGate) + $GateArgs
            $psi = New-Object System.Diagnostics.ProcessStartInfo($psExe, (($allArgs | ForEach-Object {
                if ($_.Length -eq 0 -or $_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
            }) -join ' '))
            $psi.UseShellExecute = $false
            $psi.RedirectStandardOutput = $true
            $psi.RedirectStandardError = $true
            $psi.CreateNoWindow = $true
            $p = [System.Diagnostics.Process]::Start($psi)
            $out = $p.StandardOutput.ReadToEnd()
            $err = $p.StandardError.ReadToEnd()
            $p.WaitForExit()
            return [pscustomobject]@{ ExitCode = $p.ExitCode; Stdout = $out; Stderr = $err }
        }
        finally {
            foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
        }
    }

    function Get-SummaryFromOutput([string] $Stdout) {
        if ($Stdout -match 'summary=([^\r\n]+)') {
            $p = $Matches[1].Trim()
            if (Test-Path -LiteralPath $p) { return (Get-Content -LiteralPath $p -Raw | ConvertFrom-Json) }
        }
        return $null
    }

    # -----------------------------------------------------------------------------------------------------------------
    # R1: Run-Gate summary.json records the active camera for each sim from _camera.csv
    # -----------------------------------------------------------------------------------------------------------------
    Context 'R1: Sim summary.json records active camera' {
        It 'records the active frame-1 camera view on each sim entry in summary.json' {
            $proj = New-StubProject 'r1cam'
            $lock = Join-Path $proj 'unreal.lock'
            $stubSim = Join-Path $proj 'Tools\Run-PlaytestSim.ps1'
            Set-Content -LiteralPath $stubSim -Encoding UTF8 -Value @'
param([int]$Matches=1,[double]$Minutes=2,[int]$Workers=1,[string]$Engine='',[string]$Name='sim',[string]$MapOptions='')
$out = Join-Path (Split-Path -Parent $PSScriptRoot) 'Saved\Sim'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$cam = if ($MapOptions -like '*BeAPro*') { 'Pro' } else { 'Broadcast' }
Set-Content -LiteralPath (Join-Path $out "$Name.csv") -Encoding UTF8 -Value "match,seed,minutes`n1,120600,2.000000"
Set-Content -LiteralPath (Join-Path $out "${Name}_camera.csv") -Encoding UTF8 -Value "match,seed,frame,seconds,dt,in_play,replay,view,cut`n1,120600,1,0.016667,0.01666667,0,0,$cam,1"
exit 0
'@
            $r = Invoke-Gate -GateArgs @('-Tier', 'Sim', '-Sims', 'Team2,Pro2', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock)
            $r.ExitCode | Should Be 0
            $sum = Get-SummaryFromOutput $r.Stdout
            $sum | Should Not BeNullOrEmpty
            @($sum.sims).Count | Should Be 2

            $team2 = $sum.sims | Where-Object { $_.sim -eq 'Team2' } | Select-Object -First 1
            $pro2 = $sum.sims | Where-Object { $_.sim -eq 'Pro2' } | Select-Object -First 1

            # Check that a dedicated camera-view property (excluding SHA256 hash fields) records 'Broadcast' / 'Pro'.
            $team2CamProps = @($team2.PSObject.Properties | Where-Object { $_.Name -match 'camera|view' -and $_.Name -notmatch 'sha256|hash' -and $_.Value -eq 'Broadcast' })
            $pro2CamProps = @($pro2.PSObject.Properties | Where-Object { $_.Name -match 'camera|view' -and $_.Name -notmatch 'sha256|hash' -and $_.Value -eq 'Pro' })
            $team2CamProps.Count | Should BeGreaterThan 0
            $pro2CamProps.Count | Should BeGreaterThan 0
        }
    }

    # -----------------------------------------------------------------------------------------------------------------
    # R2: Read-Baseline on Final summary.json uses full.results.csv (not variable.results.csv) and rejects malformed data
    # -----------------------------------------------------------------------------------------------------------------
    Context 'R2: Read-Baseline handling of Final summary.json and malformed baselines' {
        It 'uses full.results.csv (not variable.results.csv) when -Baseline points to a Final summary.json' {
            $proj = New-StubProject 'r2final'
            $lock = Join-Path $proj 'unreal.lock'
            $baseDir = Join-Path $proj 'FakeFinalBaseline'
            New-Item -ItemType Directory -Force -Path $baseDir | Out-Null

            Set-Content -LiteralPath (Join-Path $baseDir 'summary.json') -Encoding UTF8 -Value '{"runId":"fake","tier":"Final","status":"green","exitCode":0}'
            # Full baseline: TestA=Success, TestB=Fail ("known baseline fail")
            Set-Content -LiteralPath (Join-Path $baseDir 'full.results.csv') -Encoding UTF8 -Value @"
"name","result","wallSec","messages"
"HurlingGame.RF.TestA","Success","0.1",""
"HurlingGame.RF.TestB","Fail","0.1","known baseline fail"
"@
            # Variable baseline flips both results (sorts after full.results.csv alphabetically!)
            Set-Content -LiteralPath (Join-Path $baseDir 'variable.results.csv') -Encoding UTF8 -Value @"
"name","result","wallSec","messages"
"HurlingGame.RF.TestA","Fail","0.1","variable flake"
"HurlingGame.RF.TestB","Success","0.1",""
"@

            # Current run matches full.results.csv exactly: TestA=Success, TestB=Fail ("known baseline fail").
            $r = Invoke-Gate -GateArgs @('-Tier', 'Iterate', '-NoBuild', '-Tests', 'HurlingGame.RF.TestA,HurlingGame.RF.TestB',
                '-Baseline', (Join-Path $baseDir 'summary.json'), '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock) `
                -EnvVars @{ GATEFIX_FAIL = 'HurlingGame.RF.TestB'; GATEFIX_FAIL_MSG = 'known baseline fail' }
            $r.ExitCode | Should Be 0
        }

        It 'rejects malformed JSON passed to -Baseline with exit 2' {
            $proj = New-StubProject 'r2badjson'
            $lock = Join-Path $proj 'unreal.lock'
            $badJson = Join-Path $proj 'bad-summary.json'
            Set-Content -LiteralPath $badJson -Encoding UTF8 -Value '{ not valid json'
            $r = Invoke-Gate -GateArgs @('-Tier', 'Iterate', '-NoBuild', '-Tests', 'HurlingGame.RF.TestA',
                '-Baseline', $badJson, '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock)
            $r.ExitCode | Should Be 2
        }

        It 'rejects malformed CSV (missing required columns) passed to -Baseline with exit 2' {
            $proj = New-StubProject 'r2badcsv'
            $lock = Join-Path $proj 'unreal.lock'
            $badCsv = Join-Path $proj 'bad-baseline.csv'
            Set-Content -LiteralPath $badCsv -Encoding UTF8 -Value "foo,bar`n1,2"
            $r = Invoke-Gate -GateArgs @('-Tier', 'Iterate', '-NoBuild', '-Tests', 'HurlingGame.RF.TestA',
                '-Baseline', $badCsv, '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock)
            $r.ExitCode | Should Be 2
        }
    }

    # -----------------------------------------------------------------------------------------------------------------
    # R3: Build child processes are in a kill-on-close Job Object and die when Run-Gate is killed
    # -----------------------------------------------------------------------------------------------------------------
    Context 'R3: Build children are killed when Run-Gate dies' {
        It 'terminates Build.bat child worker within 5s when Run-Gate is killed mid-build' {
            $proj = New-StubProject 'r3job'
            $lock = Join-Path $proj 'unreal.lock'
            $pidFile = Join-Path $proj 'worker.pid'
            $psExe = (Get-Process -Id $PID).Path
            $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $runGate,
                '-Tier', 'Build', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock)

            $psi = New-Object System.Diagnostics.ProcessStartInfo($psExe, (($argList | ForEach-Object {
                if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
            }) -join ' '))
            $psi.UseShellExecute = $false
            $psi.CreateNoWindow = $true
            $psi.EnvironmentVariables['GATEFIX_BUILD_MODE'] = 'sleep_export'
            $psi.EnvironmentVariables['GATEFIX_WORKER_PIDFILE'] = $pidFile

            $rg = [System.Diagnostics.Process]::Start($psi)
            $workerPid = $null
            try {
                $sw = [Diagnostics.Stopwatch]::StartNew()
                while ($sw.Elapsed.TotalSeconds -lt 15 -and -not (Test-Path -LiteralPath $pidFile)) {
                    Start-Sleep -Milliseconds 100
                }
                (Test-Path -LiteralPath $pidFile) | Should Be $true
                $workerPid = [int](Get-Content -LiteralPath $pidFile -Raw).Trim()
                (Get-Process -Id $workerPid -ErrorAction SilentlyContinue) | Should Not BeNullOrEmpty

                # Kill Run-Gate mid-build; Job Object must kill BuildWorkerStub.exe within 5s.
                Stop-Process -Id $rg.Id -Force -ErrorAction SilentlyContinue
                $rg.WaitForExit(5000) | Out-Null

                $dead = $false
                $sw2 = [Diagnostics.Stopwatch]::StartNew()
                while ($sw2.Elapsed.TotalSeconds -lt 5) {
                    if (-not (Get-Process -Id $workerPid -ErrorAction SilentlyContinue)) { $dead = $true; break }
                    Start-Sleep -Milliseconds 100
                }
                $dead | Should Be $true
            }
            finally {
                if ($rg -and -not $rg.HasExited) { Stop-Process -Id $rg.Id -Force -ErrorAction SilentlyContinue }
                if ($workerPid) { Stop-Process -Id $workerPid -Force -ErrorAction SilentlyContinue }
            }
        }
    }

    # -----------------------------------------------------------------------------------------------------------------
    # R5: Minor edge cases
    # -----------------------------------------------------------------------------------------------------------------
    Context 'R5: Edge-case fixes' {
        It '-Tier Known -NonDeterministic omits the 4 deterministic flags' {
            $proj = New-StubProject 'r5known'
            $lock = Join-Path $proj 'unreal.lock'
            $cmdLog = Join-Path $proj 'cmd.log'
            $r = Invoke-Gate -GateArgs @('-Tier', 'Known', '-NonDeterministic', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock) `
                -EnvVars @{ GATEFIX_CMDLOG = $cmdLog }
            $r.ExitCode | Should Be 0
            $cmd = Get-Content -LiteralPath $cmdLog -Raw
            $cmd | Should Not Match '-UseFixedTimeStep'
            $cmd | Should Not Match '-FPS=60'
            $cmd | Should Not Match '-Deterministic'
            $cmd | Should Not Match '-dpcvars='
        }

        It '-Tier Sim -Sims "" exits 2 instead of silently passing' {
            $proj = New-StubProject 'r5sims'
            $lock = Join-Path $proj 'unreal.lock'
            $r = Invoke-Gate -GateArgs @('-Tier', 'Sim', '-Sims', '', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock)
            $r.ExitCode | Should Be 2
        }

        It '-Tier Final -SkipVariable -DryRun does not list a Variable launch' {
            $proj = New-StubProject 'r5dry'
            $lock = Join-Path $proj 'unreal.lock'
            $r = Invoke-Gate -GateArgs @('-Tier', 'Final', '-SkipVariable', '-DryRun', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock)
            $r.ExitCode | Should Be 0
            $r.Stdout | Should Not Match '\[gate\] Variable:'
        }

        It 'detects project warnings whose path uses forward slashes and exits 5' {
            $proj = New-StubProject 'r5warn'
            $lock = Join-Path $proj 'unreal.lock'
            $fwdPath = ($proj -replace '\\', '/') + '/Source/HurlingGame/Foo.cpp(12): warning C4100: unreferenced parameter'
            $r = Invoke-Gate -GateArgs @('-Tier', 'Build', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock) `
                -EnvVars @{ GATEFIX_BUILD_MODE = 'fwd_warning'; GATEFIX_FWD_WARNING = $fwdPath; GATEFIX_PROJ_ROOT = $proj }
            $r.ExitCode | Should Be 5
        }
    }
}
