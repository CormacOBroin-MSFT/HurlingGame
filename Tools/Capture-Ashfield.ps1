[CmdletBinding()]
param(
    # stand, run, strike, point, goal, touchline and more (see HurlingCapture.h).
    [string] $Scenario = 'run',
    # Seconds after the scenario starts at which to save a still, separated by |.
    [string] $Times = '4|5',
    # Optional fixed review camera, "x|y|z|targetX|targetY|targetZ|fov[|1]" in world centimetres, or offsets from the
    # player's feet when it ends in |1 (see HurlingCapture.h).
    [string] $Camera = '',
    # Look overrides for this launch only, "Key=Value;Key=Value" (see HurlingLookSettings.h), e.g. "BroadcastFov=36;SunElevation=40".
    [string] $Look = '',
    [int] $Width = 1600,
    [int] $Height = 900,
    [string] $Out = '',
    [string] $Stage = '',
    [int] $TimeoutSeconds = 300,
    [string[]] $ExtraArgs = @(),
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.9'
)

# Plays a scripted controller scenario in the staging copy of the game with the real renderer but no visible window
# (-RenderOffScreen), saving viewport stills. The shots show only the game's own viewport, never the desktop.
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $Stage) { $Stage = Join-Path $repo 'Saved\StageMain' }
$Stage = (Resolve-Path $Stage).Path
if (-not $Out) { $Out = Join-Path $Stage 'Saved\Shots' }
New-Item -ItemType Directory -Force $Out | Out-Null
$log = Join-Path $Stage 'Saved\Logs\Capture.log'
$request = "$Scenario;$Out;$Times"
if ($Camera) { $request += ";$Camera" }
$lookArguments = @($Look -split ';' | Where-Object { $_ } | ForEach-Object { "-ini:Game:[/Script/HurlingGame.HurlingLookSettings]:$_" })
$project = Join-Path $Stage 'HurlingGame.uproject'
$arguments = @("`"$project`"", '-game', '-RenderOffScreen', '-Windowed', '-ForceRes', "-ResX=$Width", "-ResY=$Height",
    '-NoSplash', '-NoSound', '-LiveCoding=false', '-NoGamepad', '-stdout', '-FullStdOutLogOutput', "-AbsLog=`"$log`"",
    "-AshfieldCapture=`"$request`"") + $lookArguments + $ExtraArgs
$startedAt = [DateTime]::UtcNow
$process = Start-Process -FilePath (Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor.exe') -ArgumentList $arguments -PassThru
if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
    Stop-Process -Id $process.Id -Force
    throw "Capture timed out. Log: $log"
}
if ($process.ExitCode -ne 0) { throw "Unreal exited with code $($process.ExitCode). Log: $log" }
$stills = @(Get-ChildItem $Out -Filter "${Scenario}_*.png" | Where-Object { $_.LastWriteTimeUtc -ge $startedAt })
if ($stills.Count -ne ($Times -split '\|').Count) { throw "One or more requested stills were not captured. Log: $log" }
$stills | Sort-Object Name | ForEach-Object { Write-Output $_.FullName }
