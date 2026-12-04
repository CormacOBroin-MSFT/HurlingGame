[CmdletBinding()]
param(
    # stand, walk, run, sprint, guard, pickup, strike or solo (see HurlingCapture.h).
    [string] $Scenario = 'run',
    # Seconds after the scenario starts at which to save a still, separated by |.
    [string] $Times = '4|5',
    # Optional fixed review camera, "x|y|z|targetX|targetY|targetZ|fov[|1]" in world centimetres, or offsets from the
    # player's feet when it ends in |1 (see HurlingCapture.h).
    [string] $Camera = '',
    [int] $Width = 1600,
    [int] $Height = 900,
    [string] $Out = '',
    [string] $Stage = '',
    [int] $TimeoutSeconds = 300,
    [string[]] $ExtraArgs = @(),
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.7'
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
$arguments = @((Join-Path $Stage 'HurlingGame.uproject'), '-game', '-RenderOffScreen', "-ResX=$Width", "-ResY=$Height",
    '-NoSplash', '-NoSound', '-LiveCoding=false', '-NoGamepad', '-stdout', '-FullStdOutLogOutput', "-AbsLog=$log",
    "-AshfieldCapture=`"$request`"") + $ExtraArgs
$process = Start-Process -FilePath (Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor.exe') -ArgumentList $arguments -PassThru
if (-not $process.WaitForExit($TimeoutSeconds * 1000)) { Stop-Process -Id $process.Id -Force; Write-Warning 'The game was stopped after the timeout.' }
Get-ChildItem $Out -Filter "$Scenario*.png" | Sort-Object LastWriteTime | ForEach-Object { Write-Output $_.FullName }
