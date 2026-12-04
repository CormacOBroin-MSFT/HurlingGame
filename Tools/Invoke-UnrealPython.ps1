[CmdletBinding()]
param(
    # Absolute or repo-relative path to the Python script Unreal should run.
    [Parameter(Mandatory)] [string] $Script,
    # Project to open. The default is a disposable code-free project under Saved so the live editor is never touched.
    [string] $Project = '',
    # Only log lines matching this pattern are echoed.
    [string] $Show = 'LogPython|Error:|Fatal',
    # Environment variables made visible to the script, as NAME=VALUE pairs.
    [string[]] $Env = @(),
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.7'
)

# Runs a Python script inside UnrealEditor-Cmd with the flags this project needs, echoes the matching log lines,
# and exits non-zero if the script reported an error. Use a staging project, never the one open in the editor.
$ErrorActionPreference = 'Stop'
if (-not $Project) { $Project = Join-Path $PSScriptRoot '..\Saved\RigStage\RigStage.uproject' }
$editor = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
$projectPath = (Resolve-Path $Project).Path
$scriptPath = (Resolve-Path $Script).Path
foreach ($pair in $Env) {
    $name, $value = $pair -split '=', 2
    Set-Item -Path "env:$name" -Value $value
}
$arguments = @(
    $projectPath, '-run=pythonscript', "-script=$scriptPath", '-EnablePlugins=PythonScriptPlugin',
    '-Unattended', '-NullRHI', '-AllowCommandletAudio', '-NoGamepad', '-stdout', '-FullStdOutLogOutput',
    '-ini:Engine:[/Script/Engine.AudioSettings]:DefaultAudioCompressionType=PCM'
)
$failed = $false
& $editor @arguments 2>&1 | ForEach-Object {
    $line = "$_"
    if ($line -match 'LogPython: Error|Python script executed with errors') { $failed = $true }
    if ($line -match $Show) { Write-Output ($line -replace '^\[[^\]]*\]\[[^\]]*\]', '') }
}
if ($LASTEXITCODE -ne 0 -or $failed) { exit 1 }
