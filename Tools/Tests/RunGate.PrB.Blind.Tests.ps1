# Blind Pester tests for PR B Run-Gate additions (spec v2, §4.2 BuildId check, §4.3 -Tier Tool, §4.4).
# Written strictly from files\prB-spec.md (v2) without viewing any Run-Gate implementation.
# Compatible with Windows PowerShell 5.1 / Pester 3.4.0 and PowerShell 7.

Describe 'Tools\Run-Gate.ps1 PR B blind specification tests (v2, §4.2-§4.4)' {
    $repoRoot = (Resolve-Path (Join-Path (Split-Path $PSScriptRoot) '..')).Path
    $runGate = Join-Path $repoRoot 'Tools\Run-Gate.ps1'

    $testRoot = Join-Path (Get-PSDrive TestDrive).Root ('rg_prb_' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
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

    $engineModulesPath = Join-Path $engineBin 'UnrealEditor.modules'
    function Set-ModulesFile([string] $Path, [string] $Content) {
        New-Item -ItemType Directory -Force -Path (Split-Path $Path) | Out-Null
        Set-Content -LiteralPath $Path -Encoding UTF8 -Value $Content
    }
    Set-ModulesFile $engineModulesPath '{ "BuildId": "55116800", "Modules": {} }'

    # Compiled stub UnrealEditor-Cmd.exe supporting ok and sleep modes (grandchild Job Object test).
    $stubExe = Join-Path $engineBin 'UnrealEditor-Cmd.exe'
    Add-Type -OutputType ConsoleApplication -OutputAssembly $stubExe -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

public static class StubUnrealEditorCmdPrB {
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
        foreach (string a in args) {
            if (a.StartsWith("-AbsLog=", StringComparison.OrdinalIgnoreCase)) absLog = a.Substring(8).Trim('"');
            if (a.StartsWith("-ExecCmds=", StringComparison.OrdinalIgnoreCase)) execCmds = a.Substring(10).Trim('"');
        }

        var tests = new List<string>();
        if (!string.IsNullOrEmpty(execCmds)) {
            var m = Regex.Match(execCmds, @"RunTests\s+([^;]+)");
            if (m.Success) {
                foreach (string raw in m.Groups[1].Value.Trim().Split('+')) {
                    string name = raw.Trim();
                    if (name.StartsWith("^")) name = name.Substring(1);
                    if (name.EndsWith("$")) name = name.Substring(0, name.Length - 1);
                    if (!string.IsNullOrEmpty(name)) tests.Add(name);
                }
            }
        }

        var sb = new StringBuilder();
        int sec = 1, frame = 2;
        foreach (string t in tests) {
            sb.AppendLine(Prefix(sec++, frame++) + "LogAutomationController: Display: Test Started. Name={" + t + "} Path={" + t + "}");
            sb.AppendLine(Prefix(sec++, frame++) + "LogAutomationController: Display: Test Completed. Result={Success} Name={" + t + "} Path={" + t + "}");
            sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Log: BeginEvents: " + t);
            sb.AppendLine(Prefix(sec, frame++) + "LogAutomationController: Log: EndEvents: " + t);
        }

        if (!string.IsNullOrEmpty(absLog)) {
            Directory.CreateDirectory(Path.GetDirectoryName(absLog));
            File.WriteAllText(absLog, sb.ToString(), new UTF8Encoding(false));
        }
        return 0;
    }
}
'@

    # Stub Build.bat: emits empty actions.json and optionally writes a project UnrealEditor.modules BuildId.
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
if defined GATE_STUB_BUILD_WRITE_MODULES (
  if defined GATE_STUB_BUILD_MODULES_ID (
    > "%GATE_STUB_BUILD_WRITE_MODULES%" echo {"BuildId":"%GATE_STUB_BUILD_MODULES_ID%","Modules":{}}
  )
)
if defined OUTJSON (
  > "!OUTJSON!" echo {"Environment":{},"Actions":[]}
)
exit /b 0
'@

    function New-StubProject([string] $Tag, [switch] $GitInit, [string] $ProjectBuildId = '55116800') {
        $proj = Join-Path $testRoot ("proj_" + $Tag)
        $srcMain = Join-Path $proj 'Source\HurlingGame'
        $srcEd = Join-Path $proj 'Source\HurlingGameEditor'
        $binDir = Join-Path $proj 'Binaries\Win64'
        $toolsDir = Join-Path $proj 'Tools'
        $contentDir = Join-Path $proj 'Content'
        $configDir = Join-Path $proj 'Config'
        New-Item -ItemType Directory -Force -Path $srcMain, $srcEd, $binDir, $toolsDir, $contentDir, $configDir | Out-Null

        Set-Content -LiteralPath (Join-Path $proj 'HurlingGame.uproject') -Encoding UTF8 -Value @'
{ "FileVersion": 3, "EngineAssociation": "5.8", "Modules": [ { "Name": "HurlingGame" }, { "Name": "HurlingGameEditor" } ] }
'@
        Set-Content -LiteralPath (Join-Path $proj 'Source\HurlingGame.Target.cs') -Encoding UTF8 -Value '// Target stub'
        Set-Content -LiteralPath (Join-Path $proj 'Source\HurlingGameEditor.Target.cs') -Encoding UTF8 -Value '// EditorTarget stub'
        Set-Content -LiteralPath (Join-Path $srcMain 'HurlingGame.Build.cs') -Encoding UTF8 -Value '// Build stub'
        Set-Content -LiteralPath (Join-Path $srcEd 'HurlingGameEditor.Build.cs') -Encoding UTF8 -Value '// EdBuild stub'
        Set-Content -LiteralPath (Join-Path $srcEd 'X.cpp') -Encoding UTF8 -Value '// editor cpp'
        Set-Content -LiteralPath (Join-Path $srcMain 'StubTests.cpp') -Encoding UTF8 -Value @'
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FA, "HurlingGame.RF.Alpha", 0)
'@
        Start-Sleep -Milliseconds 30
        Set-Content -LiteralPath (Join-Path $binDir 'UnrealEditor-HurlingGame.dll') -Encoding ASCII -Value 'dll'
        Set-Content -LiteralPath (Join-Path $binDir 'UnrealEditor-HurlingGameEditor.dll') -Encoding ASCII -Value 'dll'
        if ($ProjectBuildId -ne '__NONE__') {
            Set-ModulesFile (Join-Path $binDir 'UnrealEditor.modules') ("{ `"BuildId`": `"$ProjectBuildId`", `"Modules`": {} }")
        }

        if ($GitInit) {
            Set-Content -LiteralPath (Join-Path $proj '.gitignore') -Encoding UTF8 -Value "Saved/`nBinaries/`nIntermediate/`n"
            & git -C $proj init -q
            & git -C $proj config user.email 'test@example.com'
            & git -C $proj config user.name 'NeonTest'
            & git -C $proj add .
            & git -C $proj commit -q -m 'init'
        }
        return $proj
    }

    function Invoke-Gate([hashtable] $GateParams, [hashtable] $EnvVars = @{}) {
        # Invoke Run-Gate.ps1 in a fresh child powershell.exe process using hashtable splatting so string[] parameters
        # (-ToolArgs, -AllowChanges) bind exact arrays (including tokens starting with '-' or containing spaces).
        $paramFile = Join-Path $testRoot ('params_' + [Guid]::NewGuid().ToString('N').Substring(0, 8) + '.clixml')
        Export-Clixml -LiteralPath $paramFile -InputObject $GateParams
        try {
            $cmd = "& { `$p = Import-Clixml -LiteralPath '$($paramFile -replace "'","''")'; & '$($runGate -replace "'","''")' @p; exit `$LASTEXITCODE }"
            $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($cmd))
            $psi = New-Object System.Diagnostics.ProcessStartInfo
            $psi.FileName = 'powershell.exe'
            $psi.Arguments = "-NoProfile -ExecutionPolicy Bypass -EncodedCommand $encoded"
            $psi.UseShellExecute = $false
            $psi.RedirectStandardOutput = $true
            $psi.RedirectStandardError = $true
            $psi.CreateNoWindow = $true
            foreach ($k in $EnvVars.Keys) { $psi.EnvironmentVariables[$k] = [string]$EnvVars[$k] }
            $p = [System.Diagnostics.Process]::Start($psi)
            # Read both pipes concurrently: with -EncodedCommand, powershell.exe writes Write-Host output to stderr as CLIXML too,
            # and a synchronous stdout-then-stderr read deadlocks once stderr passes the pipe buffer.
            $stdoutTask = $p.StandardOutput.ReadToEndAsync()
            $stderrTask = $p.StandardError.ReadToEndAsync()
            $p.WaitForExit()
            $stdout = $stdoutTask.Result
            $stderr = $stderrTask.Result
            $summaryPath = $null
            $summary = $null
            if ($stdout -match 'summary=([^\r\n]+)') {
                $summaryPath = $Matches[1].Trim()
                if (Test-Path -LiteralPath $summaryPath) {
                    $summary = Get-Content -LiteralPath $summaryPath -Raw | ConvertFrom-Json
                }
            }
            return [pscustomobject]@{
                ExitCode    = $p.ExitCode
                StdOut      = $stdout
                StdErr      = $stderr
                Combined    = ($stdout + "`n" + $stderr)
                SummaryPath = $summaryPath
                Summary     = $summary
            }
        } finally {
            if (Test-Path -LiteralPath $paramFile) { Remove-Item -LiteralPath $paramFile -Force -ErrorAction SilentlyContinue }
        }
    }

    It 'Case 1a (§4.2): BuildId mismatch exits 5 with both ids and buildIdCheck=mismatch; equal exits 0 with ok; missing exits 0 with skipped' {
        Set-ModulesFile $engineModulesPath '{ "BuildId": "61469031", "Modules": {} }'
        try {
            $proj = New-StubProject 'b1a' -ProjectBuildId '55116800'
            $lock = Join-Path $testRoot 'b1a.lock'
            $cmdLog = Join-Path $testRoot 'b1a_cmd.log'

            # Mismatch -> exit 5, both ids in message, top-level buildIdCheck=mismatch, no Unreal launch.
            $rMis = Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); NoBuild = $true; Engine = $engine; ProjectRoot = $proj; LockPath = $lock } @{
                GATE_STUB_MODE = 'ok'; GATE_STUB_CMDLOG = $cmdLog
            }
            $rMis.ExitCode | Should Be 5
            $rMis.Combined | Should Match '55116800'
            $rMis.Combined | Should Match '61469031'
            $rMis.Summary | Should Not BeNullOrEmpty
            $rMis.Summary.buildIdCheck | Should Be 'mismatch'
            $rMis.Summary.buildIdEngine | Should Be '61469031'
            $rMis.Summary.buildIdProject | Should Be '55116800'
            (Test-Path -LiteralPath $cmdLog) | Should Be $false

            # Equal ids -> exit 0, buildIdCheck=ok.
            Set-ModulesFile (Join-Path $proj 'Binaries\Win64\UnrealEditor.modules') '{ "BuildId": "61469031", "Modules": {} }'
            $rOk = Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); NoBuild = $true; Engine = $engine; ProjectRoot = $proj; LockPath = $lock } @{
                GATE_STUB_MODE = 'ok'; GATE_STUB_CMDLOG = $cmdLog
            }
            $rOk.ExitCode | Should Be 0
            $rOk.Summary.buildIdCheck | Should Be 'ok'
            $rOk.Summary.buildIdEngine | Should Be '61469031'
            $rOk.Summary.buildIdProject | Should Be '61469031'

            # Missing project .modules -> exit 0, buildIdCheck=skipped.
            Remove-Item -LiteralPath (Join-Path $proj 'Binaries\Win64\UnrealEditor.modules') -Force
            $rSkip = Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); NoBuild = $true; Engine = $engine; ProjectRoot = $proj; LockPath = $lock } @{
                GATE_STUB_MODE = 'ok'
            }
            $rSkip.ExitCode | Should Be 0
            $rSkip.Combined | Should Match 'buildId check skipped'
            $rSkip.Summary.buildIdCheck | Should Be 'skipped'
        } finally {
            Set-ModulesFile $engineModulesPath '{ "BuildId": "55116800", "Modules": {} }'
        }
    }

    It 'Case 1b (§4.2): Malformed JSON, empty BuildId, whitespace BuildId, or missing BuildId key exits 5 with buildIdCheck=invalid and no PowerShell exception' {
        $proj = New-StubProject 'b1b'
        $lock = Join-Path $testRoot 'b1b.lock'
        $projModules = Join-Path $proj 'Binaries\Win64\UnrealEditor.modules'

        foreach ($bad in @('{ not valid json', '{"BuildId":""}', '{"BuildId":"   "}', '{"Modules":{}}')) {
            Set-ModulesFile $projModules $bad
            $r = Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); NoBuild = $true; Engine = $engine; ProjectRoot = $proj; LockPath = $lock } @{
                GATE_STUB_MODE = 'ok'
            }
            $r.ExitCode | Should Be 5
            $r.Summary | Should Not BeNullOrEmpty
            $r.Summary.buildIdCheck | Should Be 'invalid'
            $r.StdErr | Should Not Match 'FullyQualifiedErrorId|At line:|CategoryInfo'
        }
    }

    It 'Case 1c (§4.2): Building tier runs BuildId check AFTER build (mismatch post-build exits 5 with no Unreal launch; matching post-build exits 0)' {
        $proj = New-StubProject 'b1c' -ProjectBuildId '00000000'
        $lock = Join-Path $testRoot 'b1c.lock'
        $projModules = Join-Path $proj 'Binaries\Win64\UnrealEditor.modules'
        $cmdLog = Join-Path $testRoot 'b1c_cmd.log'

        # Build writes mismatching id -> exit 5 after build, no Unreal launch.
        $rBad = Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); Engine = $engine; ProjectRoot = $proj; LockPath = $lock } @{
            GATE_STUB_MODE                = 'ok'
            GATE_STUB_CMDLOG              = $cmdLog
            GATE_STUB_BUILD_WRITE_MODULES = $projModules
            GATE_STUB_BUILD_MODULES_ID    = '99999999'
        }
        $rBad.ExitCode | Should Be 5
        $rBad.Summary.buildIdCheck | Should Be 'mismatch'
        (Test-Path -LiteralPath $cmdLog) | Should Be $false

        # Start with mismatching id on disk, but Build writes matching id -> succeeds with exit 0.
        Set-ModulesFile $projModules '{ "BuildId": "00000000", "Modules": {} }'
        $rGood = Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); Engine = $engine; ProjectRoot = $proj; LockPath = $lock } @{
            GATE_STUB_MODE                = 'ok'
            GATE_STUB_CMDLOG              = $cmdLog
            GATE_STUB_BUILD_WRITE_MODULES = $projModules
            GATE_STUB_BUILD_MODULES_ID    = '55116800'
        }
        $rGood.ExitCode | Should Be 0
        $rGood.Summary.buildIdCheck | Should Be 'ok'
        (Test-Path -LiteralPath $cmdLog) | Should Be $true
    }

    It 'Case 2a (§4.3): -Tier Tool -AllowChanges exact matching, backslash normalization, spaces in path, toolChanges/toolChangesMissing, and invalid entries' {
        $proj = New-StubProject 't2a' -GitInit
        $lock = Join-Path $testRoot 't2a.lock'

        $writer = Join-Path $proj 'Tools\WriteAsset.ps1'
        Set-Content -LiteralPath $writer -Encoding UTF8 -Value @'
param(
    [string] $Engine,
    [string] $RelPath = 'Content\A.uasset'
)
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$target = Join-Path $root $RelPath
New-Item -ItemType Directory -Force -Path (Split-Path $target) | Out-Null
Set-Content -LiteralPath $target -Encoding ASCII -Value ('data-' + [Guid]::NewGuid().ToString('N'))
Write-Output "WROTE $RelPath"
'@
        & git -C $proj add Tools/WriteAsset.ps1
        & git -C $proj commit -q -m 'add writer tool'

        # Allowed with forward slash -> exit 0, toolChanges lists normalized path.
        $rFwd = Invoke-Gate @{ Tier = 'Tool'; ToolScript = 'Tools\WriteAsset.ps1'; AllowChanges = @('Content/A.uasset'); Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
        $rFwd.ExitCode | Should Be 0
        @($rFwd.Summary.toolChanges) -contains 'Content/A.uasset' | Should Be $true
        @($rFwd.Summary.toolChangesMissing).Count | Should Be 0
        $toolLog = Join-Path (Split-Path $rFwd.SummaryPath) 'tool.log'
        (Test-Path -LiteralPath $toolLog) | Should Be $true
        (Get-Content -LiteralPath $toolLog -Raw) | Should Match 'WROTE Content\\A\.uasset'
        Remove-Item -LiteralPath (Join-Path $proj 'Content\A.uasset') -Force

        # Allowed with backslash + an unused AllowChanges entry -> exit 0, normalized toolChanges & toolChangesMissing.
        $rBack = Invoke-Gate @{ Tier = 'Tool'; ToolScript = 'Tools\WriteAsset.ps1'; AllowChanges = @('Content\A.uasset', 'Content/Unused.uasset'); Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
        $rBack.ExitCode | Should Be 0
        @($rBack.Summary.toolChanges) -contains 'Content/A.uasset' | Should Be $true
        @($rBack.Summary.toolChangesMissing) -contains 'Content/Unused.uasset' | Should Be $true
        Remove-Item -LiteralPath (Join-Path $proj 'Content\A.uasset') -Force

        # No -AllowChanges -> exit 6.
        $rNone = Invoke-Gate @{ Tier = 'Tool'; ToolScript = 'Tools\WriteAsset.ps1'; Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
        $rNone.ExitCode | Should Be 6
        Remove-Item -LiteralPath (Join-Path $proj 'Content\A.uasset') -Force

        # Wrong -AllowChanges -> exit 6.
        $rWrong = Invoke-Gate @{ Tier = 'Tool'; ToolScript = 'Tools\WriteAsset.ps1'; AllowChanges = @('Content/B.uasset'); Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
        $rWrong.ExitCode | Should Be 6
        Remove-Item -LiteralPath (Join-Path $proj 'Content\A.uasset') -Force

        # Path with spaces -> exit 0 with exact matching -AllowChanges.
        $rSpace = Invoke-Gate @{ Tier = 'Tool'; ToolScript = 'Tools\WriteAsset.ps1'; ToolArgs = @('-RelPath', 'Content\My Asset.uasset'); AllowChanges = @('Content/My Asset.uasset'); Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
        $rSpace.ExitCode | Should Be 0
        @($rSpace.Summary.toolChanges) -contains 'Content/My Asset.uasset' | Should Be $true
        Remove-Item -LiteralPath (Join-Path $proj 'Content\My Asset.uasset') -Force

        # Invalid -AllowChanges entries (wildcards, .., rooted) -> exit 2.
        foreach ($badAllow in @('Content/*.uasset', 'Content/?.uasset', 'Content/[a].uasset', '..\x', 'C:\x')) {
            $rBad = Invoke-Gate @{ Tier = 'Tool'; ToolScript = 'Tools\WriteAsset.ps1'; AllowChanges = @($badAllow); Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
            $rBad.ExitCode | Should Be 2
        }
    }

    It 'Case 2b (§4.3): Tool non-zero exit -> 6; -ToolScript containment, extension, missing, missing Engine param, and cross-tier params -> 2' {
        $proj = New-StubProject 't2b'
        $lock = Join-Path $testRoot 't2b.lock'

        $exitTool = Join-Path $proj 'Tools\Exit3.ps1'
        Set-Content -LiteralPath $exitTool -Encoding UTF8 -Value @'
param([string] $Engine)
Write-Output 'FAILING_TOOL_LINE'
exit 3
'@
        $rExit3 = Invoke-Gate @{ Tier = 'Tool'; ToolScript = 'Tools\Exit3.ps1'; Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
        $rExit3.ExitCode | Should Be 6

        # Create traversal / sibling / wrong-ext / no-Engine-param targets on disk.
        Set-Content -LiteralPath (Join-Path $proj 'outside.ps1') -Encoding UTF8 -Value 'param([string]$Engine)'
        $evilDir = Join-Path $proj 'ToolsEvil'
        New-Item -ItemType Directory -Force -Path $evilDir | Out-Null
        Set-Content -LiteralPath (Join-Path $evilDir 'x.ps1') -Encoding UTF8 -Value 'param([string]$Engine)'
        Set-Content -LiteralPath (Join-Path $proj 'Tools\x.py') -Encoding UTF8 -Value 'print(1)'
        Set-Content -LiteralPath (Join-Path $proj 'Tools\NoEngine.ps1') -Encoding UTF8 -Value 'param([string]$Other)'

        foreach ($badScript in @('..\outside.ps1', 'Tools\..\outside.ps1', 'ToolsEvil\x.ps1', 'Tools\missing.ps1', 'Tools\x.py', 'Tools\NoEngine.ps1')) {
            $rBad = Invoke-Gate @{ Tier = 'Tool'; ToolScript = $badScript; Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
            $rBad.ExitCode | Should Be 2
        }

        # -Tier Tool without -ToolScript -> 2.
        (Invoke-Gate @{ Tier = 'Tool'; Engine = $engine; ProjectRoot = $proj; LockPath = $lock }).ExitCode | Should Be 2

        # Tool-only params on non-Tool tier -> 2.
        (Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); NoBuild = $true; AllowChanges = @('Content/A.uasset'); Engine = $engine; ProjectRoot = $proj; LockPath = $lock }).ExitCode | Should Be 2
        (Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); NoBuild = $true; ToolScript = 'Tools\Exit3.ps1'; Engine = $engine; ProjectRoot = $proj; LockPath = $lock }).ExitCode | Should Be 2
        (Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); NoBuild = $true; ToolArgs = @('a'); Engine = $engine; ProjectRoot = $proj; LockPath = $lock }).ExitCode | Should Be 2
    }

    It 'Case 2c (§4.3): -Tier Tool forwards -Engine, rejects mismatched -ToolArgs -Engine with exit 2, and does not duplicate matching -Engine with trailing slash' {
        $proj = New-StubProject 't2c'
        $lock = Join-Path $testRoot 't2c.lock'
        $recFile = Join-Path $testRoot 't2c_engine.txt'

        $recTool = Join-Path $proj 'Tools\RecordEngine.ps1'
        Set-Content -LiteralPath $recTool -Encoding UTF8 -Value @'
param(
    [string] $Engine,
    [string] $OutFile
)
Set-Content -LiteralPath $OutFile -Encoding UTF8 -Value $Engine
'@

        # Auto-appended -Engine.
        $rAuto = Invoke-Gate @{ Tier = 'Tool'; ToolScript = 'Tools\RecordEngine.ps1'; ToolArgs = @('-OutFile', $recFile); Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
        $rAuto.ExitCode | Should Be 0
        (Get-Content -LiteralPath $recFile -Raw).Trim().TrimEnd('\') | Should Be ($engine.TrimEnd('\'))

        # Mismatched -Engine in -ToolArgs -> exit 2.
        $otherDir = Join-Path $testRoot 'OtherEngine'
        New-Item -ItemType Directory -Force -Path $otherDir | Out-Null
        $rMis = Invoke-Gate @{ Tier = 'Tool'; ToolScript = 'Tools\RecordEngine.ps1'; ToolArgs = @('-OutFile', $recFile, '-Engine', $otherDir); Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
        $rMis.ExitCode | Should Be 2

        # Matching -Engine with trailing backslash -> exit 0, not duplicated.
        Remove-Item -LiteralPath $recFile -Force
        $engineSlash = $engine.TrimEnd('\') + '\'
        $rSame = Invoke-Gate @{ Tier = 'Tool'; ToolScript = 'Tools\RecordEngine.ps1'; ToolArgs = @('-OutFile', $recFile, '-Engine', $engineSlash); Engine = $engine; ProjectRoot = $proj; LockPath = $lock }
        $rSame.ExitCode | Should Be 0
        (Get-Content -LiteralPath $recFile -Raw).Trim().TrimEnd('\') | Should Be ($engine.TrimEnd('\'))
    }

    It 'Case 2d (§4.3): -Tier Tool holds the single-Unreal lock (second Run-Gate times out with exit 4) and kills Unreal grandchild within 5s when killed' {
        $proj = New-StubProject 't2d'
        $lock = Join-Path $testRoot 't2d.lock'
        $pidFile = Join-Path $testRoot 't2d_grandchild.pid'

        $spawnTool = Join-Path $proj 'Tools\SpawnStubUnreal.ps1'
        Set-Content -LiteralPath $spawnTool -Encoding UTF8 -Value @'
param(
    [string] $Engine,
    [string] $PidFile
)
$env:GATE_STUB_MODE = 'sleep'
$env:GATE_STUB_PIDFILE = $PidFile
$exe = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
$p = Start-Process -FilePath $exe -ArgumentList '-NullRHI' -WindowStyle Hidden -PassThru
$p.WaitForExit()
exit $p.ExitCode
'@

        $outerParamFile = Join-Path $testRoot 't2d_params.clixml'
        Export-Clixml -LiteralPath $outerParamFile -InputObject @{
            Tier        = 'Tool'
            ToolScript  = 'Tools\SpawnStubUnreal.ps1'
            ToolArgs    = @('-PidFile', $pidFile)
            Engine      = $engine
            ProjectRoot = $proj
            LockPath    = $lock
        }
        $outerCmd = "& { `$p = Import-Clixml -LiteralPath '$($outerParamFile -replace "'","''")'; & '$($runGate -replace "'","''")' @p; exit `$LASTEXITCODE }"
        $outerEnc = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($outerCmd))

        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = 'powershell.exe'
        $psi.Arguments = "-NoProfile -ExecutionPolicy Bypass -EncodedCommand $outerEnc"
        $psi.UseShellExecute = $false
        $psi.CreateNoWindow = $true
        $outer = [System.Diagnostics.Process]::Start($psi)

        $grandPid = $null
        try {
            $deadline = [DateTime]::UtcNow.AddSeconds(15)
            while ([DateTime]::UtcNow -lt $deadline -and -not (Test-Path -LiteralPath $pidFile)) {
                Start-Sleep -Milliseconds 100
            }
            (Test-Path -LiteralPath $pidFile) | Should Be $true
            $grandPid = [int](Get-Content -LiteralPath $pidFile -Raw).Trim()

            # While tool holds the lock, a second Run-Gate waits and exits 4.
            $rWait = Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); NoBuild = $true; LockWaitMin = 1; Engine = $engine; ProjectRoot = $proj; LockPath = $lock } @{
                GATE_STUB_MODE = 'ok'
            }
            $rWait.ExitCode | Should Be 4

            # Kill outer Run-Gate -> stub Unreal grandchild must die within 5s (Job Object).
            Stop-Process -Id $outer.Id -Force -ErrorAction SilentlyContinue
            $killDeadline = [DateTime]::UtcNow.AddSeconds(5)
            $stillAlive = $true
            while ([DateTime]::UtcNow -lt $killDeadline) {
                $gp = Get-Process -Id $grandPid -ErrorAction SilentlyContinue
                if (-not $gp) { $stillAlive = $false; break }
                Start-Sleep -Milliseconds 100
            }
            $stillAlive | Should Be $false

            # Lock must be immediately free afterwards.
            $rAfter = Invoke-Gate @{ Tier = 'Iterate'; Tests = @('HurlingGame.RF.Alpha'); NoBuild = $true; LockWaitMin = 1; Engine = $engine; ProjectRoot = $proj; LockPath = $lock } @{
                GATE_STUB_MODE = 'ok'
            }
            $rAfter.ExitCode | Should Be 0
        } finally {
            if ($outer -and -not $outer.HasExited) { Stop-Process -Id $outer.Id -Force -ErrorAction SilentlyContinue }
            if ($grandPid) { Stop-Process -Id $grandPid -Force -ErrorAction SilentlyContinue }
            if (Test-Path -LiteralPath $outerParamFile) { Remove-Item -LiteralPath $outerParamFile -Force -ErrorAction SilentlyContinue }
        }
    }
}
