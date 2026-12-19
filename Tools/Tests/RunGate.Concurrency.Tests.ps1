# Pester tests for the gate speed-ups (owner decision 19 Dec 2026): Unreal slot locks (-MaxUnreal / HURL_MAX_UNREAL),
# the trimmed Final tier (Variable opt-in, sims once unless -CheckDeterminism or an -ExpectHashes miss) and parallel sims.
# Stub engine and project only; no real Unreal. Windows PowerShell 5.1 / Pester 3.4.0 and PowerShell 7.

Describe 'Tools\Run-Gate.ps1 concurrency and trimmed Final' {
    $repoRoot = (Resolve-Path (Join-Path (Split-Path $PSScriptRoot) '..')).Path
    $runGate = Join-Path $repoRoot 'Tools\Run-Gate.ps1'
    $testRoot = Join-Path (Get-PSDrive TestDrive).Root ('rgcc_' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
    $engine = Join-Path $testRoot 'EngineStub'
    $engineBin = Join-Path $engine 'Engine\Binaries\Win64'
    $engineBatch = Join-Path $engine 'Engine\Build\BatchFiles'
    New-Item -ItemType Directory -Force -Path $engineBin, $engineBatch | Out-Null
    Set-Content -LiteralPath (Join-Path $engine 'Engine\Build\Build.version') -Encoding UTF8 -Value '{"MajorVersion":5,"MinorVersion":8,"PatchVersion":4,"Changelist":58902052}'
    Set-Content -LiteralPath (Join-Path $engineBatch 'Build.bat') -Encoding ASCII -Value '@exit /b 0'

    # Stub UnrealEditor-Cmd.exe: logs its argv, optionally sleeps, answers Automation List / RunTests in the 5.8.4 format.
    $stubExe = Join-Path $engineBin 'UnrealEditor-Cmd.exe'
    Add-Type -OutputType ConsoleApplication -OutputAssembly $stubExe -TypeDefinition @'
using System;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

public static class StubUnrealConcurrency {
    public static int Main(string[] args) {
        string cmdLog = Environment.GetEnvironmentVariable("STUBC_CMDLOG");
        if (!string.IsNullOrEmpty(cmdLog)) {
            for (int i = 0; i < 50; i++) {
                try { File.AppendAllText(cmdLog, string.Join(" || ", args) + Environment.NewLine); break; } catch (IOException) { Thread.Sleep(20); }
            }
        }
        string sleep = Environment.GetEnvironmentVariable("STUBC_SLEEP_MS");
        if (!string.IsNullOrEmpty(sleep)) Thread.Sleep(int.Parse(sleep));
        string absLog = null, exec = null;
        foreach (string a in args) {
            if (a.StartsWith("-AbsLog=", StringComparison.OrdinalIgnoreCase)) absLog = a.Substring(8).Trim('"');
            if (a.StartsWith("-ExecCmds=", StringComparison.OrdinalIgnoreCase)) exec = a.Substring(10).Trim('"');
        }
        var sb = new StringBuilder();
        string p = "[2026.12.19-02.00.00:000][  1]";
        if (exec != null && exec.IndexOf("Automation List", StringComparison.OrdinalIgnoreCase) >= 0) {
            string[] listed = (Environment.GetEnvironmentVariable("STUBC_LIST") ?? "").Split(new[] { ',' }, StringSplitOptions.RemoveEmptyEntries);
            sb.AppendLine(p + "LogAutomationCommandLine: Display: Found " + listed.Length + " automation tests based on ''");
            foreach (string n in listed) sb.AppendLine(p + "LogAutomationCommandLine: Display: \t'" + n + "'");
        }
        if (exec != null) {
            Match m = Regex.Match(exec, @"RunTests\s+([^;]+)", RegexOptions.IgnoreCase);
            if (m.Success) {
                foreach (string tok in m.Groups[1].Value.Trim().Split('+')) {
                    string t = tok.Trim().TrimStart('^').TrimEnd('$');
                    if (t.Length == 0) continue;
                    sb.AppendLine(p + "LogAutomationController: Display: Test Started. Name={" + t + "} Path={" + t + "}");
                    sb.AppendLine(p + "LogAutomationController: Display: Test Completed. Result={Success} Name={" + t + "} Path={" + t + "}");
                    sb.AppendLine(p + "LogAutomationController: Log: BeginEvents: " + t);
                    sb.AppendLine(p + "LogAutomationController: Log: EndEvents: " + t);
                }
            }
        }
        if (!string.IsNullOrEmpty(absLog)) {
            Directory.CreateDirectory(Path.GetDirectoryName(absLog));
            File.WriteAllText(absLog, sb.ToString(), new UTF8Encoding(false));
        }
        return 0;
    }
}
'@

    $testNames = @('HurlingGame.RF.TestA', 'HurlingGame.RF.TestB')

    function New-StubProject([string] $Tag) {
        $proj = Join-Path $testRoot ("proj_" + $Tag + "_" + [Guid]::NewGuid().ToString('N').Substring(0, 6))
        New-Item -ItemType Directory -Force -Path (Join-Path $proj 'Source\HurlingGame'), (Join-Path $proj 'Source\HurlingGameEditor'), (Join-Path $proj 'Binaries\Win64'), (Join-Path $proj 'Tools') | Out-Null
        Set-Content -LiteralPath (Join-Path $proj 'HurlingGame.uproject') -Encoding UTF8 -Value '{"FileVersion":3,"EngineAssociation":"5.8"}'
        Set-Content -LiteralPath (Join-Path $proj 'Source\HurlingGame\SampleTests.cpp') -Encoding UTF8 -Value @'
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTestA, "HurlingGame.RF.TestA", 0)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTestB, "HurlingGame.RF.TestB", 0)
'@
        # Stub sim: records start/end ticks, sleeps STUBC_SIM_SLEEP_MS, writes constant CSVs.
        Set-Content -LiteralPath (Join-Path $proj 'Tools\Run-PlaytestSim.ps1') -Encoding UTF8 -Value @'
param([int]$Matches = 1, [double]$Minutes = 2, [int]$Workers = 1, [string]$Engine = '', [string]$Name = 'sim', [string]$MapOptions = '')
$out = Join-Path (Split-Path -Parent $PSScriptRoot) 'Saved\Sim'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$start = [DateTime]::UtcNow.Ticks
if ($env:STUBC_SIM_SLEEP_MS) { Start-Sleep -Milliseconds ([int]$env:STUBC_SIM_SLEEP_MS) }
Set-Content -LiteralPath (Join-Path $out "$Name.csv") -Encoding UTF8 -NoNewline -Value "match,seed,val`n1,120600,42`n"
Set-Content -LiteralPath (Join-Path $out "${Name}_camera.csv") -Encoding UTF8 -NoNewline -Value "match,seed,frame,view`n1,120600,1,Broadcast`n"
Set-Content -LiteralPath (Join-Path $out "$Name.times") -Value "$start,$([DateTime]::UtcNow.Ticks)"
exit 0
'@
        Start-Sleep -Milliseconds 50
        Set-Content -LiteralPath (Join-Path $proj 'Binaries\Win64\UnrealEditor-HurlingGame.dll') -Value 'dll'
        Set-Content -LiteralPath (Join-Path $proj 'Binaries\Win64\UnrealEditor-HurlingGameEditor.dll') -Value 'dll'
        return $proj
    }

    function Get-GateArgList([string[]] $GateArgs) {
        $psExe = (Get-Process -Id $PID).Path
        $all = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $runGate) + $GateArgs
        return $psExe, (($all | ForEach-Object { if ($_.Length -eq 0 -or $_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }) -join ' ')
    }

    function Start-Gate([string[]] $GateArgs, [hashtable] $EnvVars = @{}) {
        $exe, $argText = Get-GateArgList $GateArgs
        $psi = New-Object System.Diagnostics.ProcessStartInfo($exe, $argText)
        $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true
        $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true
        foreach ($k in @('HURL_MAX_UNREAL', 'HURL_UNREAL_LOCK', 'HURL_TEST_NONDET')) { [void]$psi.EnvironmentVariables.Remove($k) }
        foreach ($k in $EnvVars.Keys) { $psi.EnvironmentVariables[$k] = [string]$EnvVars[$k] }
        $p = [System.Diagnostics.Process]::Start($psi)
        return [pscustomobject]@{ Process = $p; Stdout = $p.StandardOutput.ReadToEndAsync(); Stderr = $p.StandardError.ReadToEndAsync() }
    }

    function Wait-Gate($Gate) {
        $Gate.Process.WaitForExit()
        $out = $Gate.Stdout.Result
        $summary = $null
        if ($out -match 'summary=([^\r\n]+)') {
            $path = $Matches[1].Trim()
            if (Test-Path -LiteralPath $path) { $summary = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json }
        }
        return [pscustomobject]@{ ExitCode = $Gate.Process.ExitCode; Stdout = $out; Summary = $summary; Ended = [DateTime]::UtcNow }
    }

    function Invoke-Gate([string[]] $GateArgs, [hashtable] $EnvVars = @{}) { return Wait-Gate (Start-Gate $GateArgs $EnvVars) }

    function Get-SimTimes([string] $Proj, [string] $Pattern) {
        return @(Get-ChildItem -LiteralPath (Join-Path $Proj 'Saved\Sim') -Filter $Pattern | ForEach-Object {
                $a, $b = (Get-Content -LiteralPath $_.FullName -Raw).Trim() -split ','
                [pscustomobject]@{ Start = [int64]$a; End = [int64]$b }
            })
    }

    Context 'Unreal slot locks' {
        It 'uses a second slot when -MaxUnreal 2 (or HURL_MAX_UNREAL=2) and slot 0 is held; waits for slot 0 with the default of 1' {
            $proj = New-StubProject 'slots'
            $lock = Join-Path $testRoot 'slots.lock'
            $common = @('-Tier', 'Iterate', '-NoBuild', '-Tests', 'HurlingGame.RF.TestA', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock)
            $fs = [IO.File]::Open($lock, [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
            try {
                $r2 = Invoke-Gate ($common + @('-MaxUnreal', '2'))
                $r2.ExitCode | Should Be 0
                $r2.Summary.maxUnreal | Should Be 2
                $r2.Stdout | Should Match ([regex]::Escape('slots.slot1.lock'))

                $rEnv = Invoke-Gate $common @{ HURL_MAX_UNREAL = '2' }
                $rEnv.ExitCode | Should Be 0

                $held = Start-Gate ($common + @('-LockWaitMin', '1'))
                Start-Sleep -Seconds 4
                $held.Process.HasExited | Should Be $false
            }
            finally { $fs.Dispose() }
            $r1 = Wait-Gate $held
            $r1.ExitCode | Should Be 0
            $r1.Summary.maxUnreal | Should Be 1
            (Test-Path -LiteralPath (Join-Path $testRoot 'slots.slot1.lock.owner.json')) | Should Be $false
        }

        It 'rejects a bad slot count with exit 2' {
            $proj = New-StubProject 'badmax'
            $common = @('-Tier', 'Iterate', '-NoBuild', '-Tests', 'HurlingGame.RF.TestA', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', (Join-Path $testRoot 'badmax.lock'))
            (Invoke-Gate ($common + @('-MaxUnreal', '17'))).ExitCode | Should Be 2
            (Invoke-Gate $common @{ HURL_MAX_UNREAL = 'four' }).ExitCode | Should Be 2
        }

        It 'does not count another gate''s Unreal as foreign: two gates run at once with -MaxUnreal 2' {
            $proj = New-StubProject 'pair'
            $lock = Join-Path $testRoot 'pair.lock'
            $common = @('-Tier', 'Iterate', '-NoBuild', '-Tests', 'HurlingGame.RF.TestA', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock, '-MaxUnreal', '2', '-LockWaitMin', '1')
            $a = Start-Gate $common @{ STUBC_SLEEP_MS = '15000' }
            Start-Sleep -Seconds 4
            $b = Invoke-Gate $common
            $b.ExitCode | Should Be 0
            $a.Process.HasExited | Should Be $false
            @($b.Summary.foreignUnrealSeen).Count | Should Be 0
            (Wait-Gate $a).ExitCode | Should Be 0
        }
    }

    Context 'Foreign Unreal handling' {
        # A "foreign" Unreal: a copy of the stub that sleeps, started by this test (not by a Run-Gate).
        function Start-ForeignUnreal([string] $Exe) {
            $saved = $env:STUBC_SLEEP_MS
            $env:STUBC_SLEEP_MS = '120000'
            try { return Start-Process -FilePath $Exe -WindowStyle Hidden -PassThru }
            finally { $env:STUBC_SLEEP_MS = $saved }
        }
        $otherBin = Join-Path $testRoot 'OtherEngine\Engine\Binaries\Win64'
        New-Item -ItemType Directory -Force -Path $otherBin | Out-Null
        $otherExe = Join-Path $otherBin 'UnrealEditor-Cmd.exe'
        Copy-Item -LiteralPath $stubExe -Destination $otherExe -Force

        It 'a sandboxed gate (private -LockPath) ignores an Unreal running from outside its -Engine' {
            $proj = New-StubProject 'sandbox'
            $foreign = Start-ForeignUnreal $otherExe
            try {
                Start-Sleep -Milliseconds 500
                $r = Invoke-Gate @('-Tier', 'Iterate', '-NoBuild', '-Tests', 'HurlingGame.RF.TestA', '-LockWaitMin', '1', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', (Join-Path $testRoot 'sandbox.lock'))
                $r.ExitCode | Should Be 0
                @($r.Summary.foreignUnrealSeen).Count | Should Be 0
            }
            finally { Stop-Process -Id $foreign.Id -Force -ErrorAction SilentlyContinue }
        }

        It 'with -MaxUnreal 2 a foreign Unreal takes one slot: the gate runs on the other and records it; with slot 0 also held it waits' {
            $proj = New-StubProject 'fcount'
            $lock = Join-Path $testRoot 'fcount.lock'
            $common = @('-Tier', 'Iterate', '-NoBuild', '-Tests', 'HurlingGame.RF.TestA', '-LockWaitMin', '1', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', $lock)
            $foreign = Start-ForeignUnreal $stubExe
            try {
                Start-Sleep -Milliseconds 500
                $r = Invoke-Gate ($common + @('-MaxUnreal', '2'))
                $r.ExitCode | Should Be 0
                @($r.Summary.foreignUnrealSeen) -contains $foreign.Id | Should Be $true

                $fs = [IO.File]::Open($lock, [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
                try { (Invoke-Gate ($common + @('-MaxUnreal', '2'))).ExitCode | Should Be 4 }
                finally { $fs.Dispose() }
            }
            finally { Stop-Process -Id $foreign.Id -Force -ErrorAction SilentlyContinue }
        }
    }

    Context 'Trimmed Final and parallel sims' {
        $listEnv = @{ STUBC_LIST = ($testNames -join ',') }

        It 'Final runs no Variable tier and each sim once by default; -SkipVariable is accepted' {
            $proj = New-StubProject 'final'
            $cmdLog = Join-Path $proj 'cmd.log'
            $env1 = $listEnv.Clone(); $env1.STUBC_CMDLOG = $cmdLog
            $r = Invoke-Gate @('-Tier', 'Final', '-NoBuild', '-SkipVariable', '-Sims', 'Team2,Pro2', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', (Join-Path $testRoot 'final.lock')) $env1
            $r.ExitCode | Should Be 0
            @($r.Summary.tiers | Where-Object { $_.tier -eq 'Variable' }).Count | Should Be 0
            @($r.Summary.sims).Count | Should Be 2
            foreach ($s in $r.Summary.sims) { $s.runs | Should Be 1; $s.deterministic | Should BeNullOrEmpty }
            @(Get-ChildItem -LiteralPath (Join-Path $proj 'Saved\Sim') -Filter '*_r.csv').Count | Should Be 0
            # Every Unreal launch keeps the deterministic flags (no variable-dt launch).
            @(Get-Content -LiteralPath $cmdLog | Where-Object { $_ -match 'RunTests' -and $_ -notmatch '-UseFixedTimeStep' }).Count | Should Be 0
        }

        It 'Final -IncludeVariable -CheckDeterminism adds the Variable tier and repeats each sim' {
            $proj = New-StubProject 'finalfull'
            $r = Invoke-Gate @('-Tier', 'Final', '-NoBuild', '-IncludeVariable', '-CheckDeterminism', '-Sims', 'Team2', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', (Join-Path $testRoot 'finalfull.lock')) $listEnv
            $r.ExitCode | Should Be 0
            @($r.Summary.tiers | Where-Object { $_.tier -eq 'Variable' }).Count | Should Be 1
            $r.Summary.sims[0].runs | Should Be 2
            $r.Summary.sims[0].deterministic | Should Be $true
        }

        It 'Final repeats a sim that misses -ExpectHashes and reports exit 8 when the repeat agrees' {
            $proj = New-StubProject 'finalmiss'
            $r = Invoke-Gate @('-Tier', 'Final', '-NoBuild', '-Sims', 'Team2', '-ExpectHashes', 'Team2.Stats=00000000', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', (Join-Path $testRoot 'finalmiss.lock')) $listEnv
            $r.ExitCode | Should Be 8
            $r.Summary.sims[0].runs | Should Be 2
            $r.Summary.sims[0].deterministic | Should Be $true
            $r.Summary.sims[0].match | Should Be $false
        }

        It 'runs sims in parallel up to -MaxUnreal, and one at a time with the default' {
            $proj = New-StubProject 'par'
            $simEnv = @{ STUBC_SIM_SLEEP_MS = '6000' }
            $rPar = Invoke-Gate @('-Tier', 'Sim', '-Sims', 'Team2,Pro2', '-MaxUnreal', '4', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', (Join-Path $testRoot 'par.lock'), '-Name', 'par') $simEnv
            $rPar.ExitCode | Should Be 0
            $par = Get-SimTimes $proj 'gate_*-par-*.times'
            $par.Count | Should Be 4
            $maxStart = ($par | Measure-Object Start -Maximum).Maximum
            $minEnd = ($par | Measure-Object End -Minimum).Minimum
            ($maxStart -lt $minEnd) | Should Be $true

            $rSeq = Invoke-Gate @('-Tier', 'Sim', '-Sims', 'Team2', '-Engine', $engine, '-ProjectRoot', $proj, '-LockPath', (Join-Path $testRoot 'par.lock'), '-Name', 'seq') $simEnv
            $rSeq.ExitCode | Should Be 0
            $seq = @(Get-SimTimes $proj 'gate_*-seq-*.times' | Sort-Object Start)
            $seq.Count | Should Be 2
            ($seq[0].End -le $seq[1].Start) | Should Be $true
        }
    }
}
