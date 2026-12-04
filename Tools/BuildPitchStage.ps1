[CmdletBinding()]
param(
    # Script to run inside the editor (Python).
    [Parameter(Mandatory)] [string] $Script,
    [string] $Project = '',
    # Environment variables made visible to the script (NAME=VALUE).
    [string[]] $Env = @(),
    # Real D3D12 rendering (needed to compile shaders and capture images); omit for a fast NullRHI import.
    [switch] $Render,
    [string] $Log = '',
    [int] $ResX = 1920,
    [int] $ResY = 1080,
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.7'
)

# Developer runner for the PitchKit stage project: like Invoke-UnrealPython.ps1 but can render (shader compile
# errors and scene captures) and writes the full log to a file. Never point it at the live game project.
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $Project) { $Project = Join-Path $repo 'Saved\StagePitch\StagePitch.uproject' }
if (-not $Log) { $Log = Join-Path $repo 'Saved\PitchKit\build\unreal.log' }
$editor = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
foreach ($pair in ($Env | ForEach-Object { $_ -split ',' } | Where-Object { $_ })) {
    $name, $value = $pair -split '=', 2
    Set-Item -Path "env:$name" -Value $value
}
$arguments = @(
    (Resolve-Path $Project).Path, '-run=pythonscript', "-script=$((Resolve-Path $Script).Path)",
    '-EnablePlugins=PythonScriptPlugin', '-Unattended', '-AllowCommandletAudio', '-NoGamepad', '-stdout',
    '-FullStdOutLogOutput', '-ForceLogFlush', "-ResX=$ResX", "-ResY=$ResY",
    '-ini:Engine:[/Script/Engine.AudioSettings]:DefaultAudioCompressionType=PCM'
)
if ($Render) { $arguments += @('-AllowCommandletRendering', '-RenderOffScreen') } else { $arguments += '-NullRHI' }
New-Item -ItemType Directory -Force (Split-Path $Log) | Out-Null
$watch = [Diagnostics.Stopwatch]::StartNew()
& $editor @arguments > $Log 2>&1
$code = $LASTEXITCODE
$text = Get-Content $Log
$summary = $text | Select-String -Pattern 'PITCHKIT|LogPython: (Error|Warning)|Python script executed|Failed to compile|error: |err0r|Traceback'
$summary | ForEach-Object { $_.Line -replace '^\[[^\]]*\]\[[^\]]*\]', '' } | Select-Object -First 200
"exit code $code after $([math]::Round($watch.Elapsed.TotalSeconds)) s; log: $Log"
if ($code -ne 0 -or ($text | Select-String -Pattern 'LogPython: Error|Python script executed with errors|Failed to compile Material')) { exit 1 }
