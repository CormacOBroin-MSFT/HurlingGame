[CmdletBinding()]
param(
    # Staging copy of the project. Everything here is disposable, so the editor open on the real project is never touched.
    [string] $Stage = '',
    [switch] $Sync,
    [switch] $Build,
    # Run the Hurling.Practice automation tests (or -Filter) headless and report the counts.
    [switch] $Test,
    [string] $Filter = 'Hurling.Practice',
    [int] $TestFps = 30,
    # Optional shorter halves for the match lifecycle test.
    [int] $MatchHalfSeconds = 0,
    # Content folders (for example Saved\StagePitch\Content) merged on top of the staged Content after -Sync, so work in
    # progress from another stage project can be tried in the game without touching the real project's Content.
    [string[]] $Overlay = @(),
    [switch] $PublicContentOnly,
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.9'
)

# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Stage-Ashfield.ps1 -Sync -Build -Test
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $Stage) { $Stage = Join-Path $repo 'Saved\StageMain' }
New-Item -ItemType Directory -Force $Stage | Out-Null
$Stage = (Resolve-Path $Stage).Path

if ($Sync) {
    foreach ($folder in 'Source', 'Config', 'Content') {
        $options = @('/MIR', '/NFL', '/NDL', '/NJH', '/NJS', '/NP', '/R:1', '/W:1')
        if ($PublicContentOnly -and $folder -eq 'Content') {
            $options += @('/XD', 'LocalLikeness')
        }
        robocopy (Join-Path $repo $folder) (Join-Path $Stage $folder) @options | Out-Null
        if ($LASTEXITCODE -ge 8) { throw "robocopy failed for $folder ($LASTEXITCODE)" }
    }
    if ($PublicContentOnly -and (Test-Path -LiteralPath (Join-Path $Stage 'Content\Ashfield\LocalLikeness'))) {
        throw 'Public staging must not contain local likenesses. Use a fresh release stage.'
    }
    Copy-Item (Join-Path $repo 'HurlingGame.uproject') $Stage -Force
    foreach ($content in ($Overlay | ForEach-Object { $_ -split ',' } | Where-Object { $_ })) {
        $from = if ([IO.Path]::IsPathRooted($content)) { $content } else { Join-Path $repo $content }
        robocopy $from (Join-Path $Stage 'Content') /E /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
        if ($LASTEXITCODE -ge 8) { throw "robocopy failed for overlay $from ($LASTEXITCODE)" }
    }
    $global:LASTEXITCODE = 0
    Write-Output "Synced $repo -> $Stage"
}

if ($Build) {
    $project = Join-Path $Stage 'HurlingGame.uproject'
    # -NoHotReloadFromIDE: another editor holding the Live Coding mutex (it is per engine executable, not per project)
    # must not block, or be touched by, a build of this staging copy.
    & (Join-Path $Engine 'Engine\Build\BatchFiles\Build.bat') HurlingGameEditor Win64 Development "-Project=$project" -WaitMutex -NoHotReloadFromIDE -NoUBA 2>&1 |
        Where-Object { $_ -match 'error|warning C|Total execution time|Result:|fatal' } | ForEach-Object { Write-Output $_ }
    if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
}

if ($Test) {
    $project = Join-Path $Stage 'HurlingGame.uproject'
    $log = Join-Path $Stage 'Saved\Logs\StageTests.log'
    New-Item -ItemType Directory -Force (Split-Path $log) | Out-Null
    $map = @(if ($MatchHalfSeconds -gt 0) { "/Game/Ashfield/Maps/AshfieldPark?HalfSeconds=$MatchHalfSeconds" })
    & (Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor.exe') $project @map -game -NullRHI -Unattended -NoSound -NoSplash -NoGamepad `
        -stdout -FullStdOutLogOutput "-ExecCmds=t.MaxFPS $TestFps,Automation RunTests $Filter" `
        '-TestExit=Automation Test Queue Empty' "-AbsLog=$log" | Out-Null
    $results = Select-String -Path $log -Pattern 'Test Completed\. Result=\{(\w+)\} Name=\{(\w+)\}'
    $passed = 0
    foreach ($hit in $results) {
        $outcome, $name = $hit.Matches[0].Groups[1].Value, $hit.Matches[0].Groups[2].Value
        if ($outcome -eq 'Success') { $passed++ }
        Write-Output ("{0,-9} {1}" -f $outcome, $name)
    }
    Write-Output "Automation: $passed of $($results.Count) passed. Log: $log"
    if ($passed -ne $results.Count -or $results.Count -eq 0) { exit 1 }
}
