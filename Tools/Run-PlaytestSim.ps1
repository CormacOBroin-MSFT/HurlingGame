[CmdletBinding()]
param(
    [ValidateRange(1, 2147483647)][int] $Matches = 20,
    [ValidateRange(0.001, 70.0)][double] $Minutes = 10,
    [ValidateRange(0, 2147483647)][int] $Seed = 120600,
    [ValidatePattern('^[a-zA-Z0-9_-]+$')][string] $Name = 'baseline_sim_senior',
    [switch] $CheckDeterminism,
    [ValidateRange(1, 86400)][int] $TimeoutSeconds = 14400,
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.8'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$project = Join-Path $root 'HurlingGame.uproject'
$editor = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
$out = Join-Path $root 'Saved\Sim'
if (-not (Test-Path -LiteralPath $editor -PathType Leaf)) {
    throw "UnrealEditor-Cmd.exe not found: $editor"
}
New-Item -ItemType Directory -Path $out -Force | Out-Null

function Invoke-Sim([string] $RunName) {
    $stats = Join-Path $out "$RunName.csv"
    $camera = Join-Path $out "${RunName}_camera.csv"
    $log = Join-Path $out "$RunName.log"
    foreach ($file in @($stats, $camera, $log)) {
        if (Test-Path -LiteralPath $file) {
            throw "Output already exists: $file. Use a different -Name."
        }
    }
    $duration = $Minutes.ToString([Globalization.CultureInfo]::InvariantCulture)
    $csvDuration = $Minutes.ToString('F6', [Globalization.CultureInfo]::InvariantCulture)
    $arguments = @(
        "`"$project`"",
        '/Game/Ashfield/Maps/TestPitch?QuickMatch',
        '-game', '-NullRHI', '-Unattended', '-NoSound', '-NoSplash', '-NoGamepad',
        '-Deterministic', '-UseFixedTimeStep', '-FPS=60',
        # Carry and release use evaluated sockets, so worker completion order can change gameplay.
        '-dpcvars=p.Chaos.Solver.Deterministic=1,a.ParallelAnimEvaluation=0,a.ParallelAnimUpdate=0,a.ParallelAnimInterpolation=0,tick.AllowAsyncComponentTicks=0',
        '-HurlSimQuit', "-HurlSimName=$RunName",
        "-ExecCmds=`"hurl.Sim.Run $Matches $duration $Seed`"",
        "-AbsLog=`"$log`""
    )
    $process = Start-Process -FilePath $editor -ArgumentList $arguments -WorkingDirectory $root -PassThru
    if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
        Stop-Process -Id $process.Id
        throw "Sim timed out after $TimeoutSeconds s. Log: $log"
    }
    if ($process.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $stats) -or -not (Test-Path -LiteralPath $camera)) {
        throw "Sim did not finish successfully (exit code $($process.ExitCode)). Log: $log"
    }
    $rows = @(Import-Csv -LiteralPath $stats)
    if ($rows.Count -ne $Matches) {
        throw "Expected $Matches completed matches, got $($rows.Count): $stats"
    }
    for ($i = 0; $i -lt $Matches; $i++) {
        if ($rows[$i].match -ne ($i + 1) -or $rows[$i].seed -ne ($Seed + $i) -or $rows[$i].minutes -ne $csvDuration) {
            throw "Unexpected match index, seed, or duration on row $($i + 1): $stats"
        }
    }
    $lastFrame = Get-Content -LiteralPath $camera -Tail 1 | ConvertFrom-Csv -Header 'match','seed','frame'
    if ($lastFrame.match -ne $Matches -or [int]$lastFrame.frame -lt 1) {
        throw "Camera telemetry is missing the last match: $camera"
    }
    Write-Host "Completed $RunName ($Matches matches): $stats"
    return (Get-FileHash -LiteralPath $stats -Algorithm SHA256).Hash
}

$first = Invoke-Sim $Name
if ($CheckDeterminism) {
    $second = Invoke-Sim "${Name}_repeat"
    if ($first -ne $second) {
        throw "Per-match stats differ across identical runs ($first vs $second). See $out."
    }
    Write-Output "Deterministic match stats (SHA-256 $first)."
}
