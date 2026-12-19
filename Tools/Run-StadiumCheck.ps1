[CmdletBinding()]
param(
    # Comma list of view names from BuildStadiumUnrealCheck.py (empty = all).
    [string] $Views = '',
    # Comma list of manual exposures (EV100 bias) to capture each view at.
    [string] $Exposures = '13',
    # Folder with Meshes\, layout.json (default: the published LATEST).
    [string] $Dir = 'Saved\Stadium\LATEST',
    [string] $Project = 'Saved\StageStadium\StageStadium.uproject',
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.9'
)

# Real-RHI visual check of the imported stadium in the DISPOSABLE stage project (never the live editor project).
# Starts UnrealEditor with BuildStadiumUnrealCheck.py, which builds a level in memory and captures PNGs through a
# SceneCapture2D into Saved\Stadium\renders\unreal.  This wrapper tells the script when shader compilation has gone idle
# (until then the editor draws the default grid material) by writing Saved\Stadium\scratch\go.flag.
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $repo
$scratch = Join-Path $repo 'Saved\Stadium\scratch'
New-Item -ItemType Directory -Force -Path $scratch | Out-Null
$flag = Join-Path $scratch 'go.flag'
if (Test-Path $flag) { Remove-Item $flag -Force }
$stdout = Join-Path $scratch 'unreal_shots_stdout.log'
$env:ASHFIELD_CHECK_VIEWS = $Views
$env:ASHFIELD_CHECK_EXPOSURES = $Exposures
$env:ASHFIELD_CHECK_GO = $flag
$env:ASHFIELD_STADIUM_DIR = (Resolve-Path $Dir).Path
$editor = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor.exe'
$script = (Resolve-Path (Join-Path $PSScriptRoot 'BuildStadiumUnrealCheck.py')).Path -replace '\\', '/'
$arguments = @((Resolve-Path $Project).Path, "-ExecutePythonScript=$script", '-windowed', '-ResX=1280', '-ResY=720',
               '-nosplash', '-NoSound', '-stdout', '-FullStdOutLogOutput')
$process = Start-Process -FilePath $editor -ArgumentList $arguments -RedirectStandardOutput $stdout `
    -RedirectStandardError "$stdout.err" -PassThru -WindowStyle Minimized
"editor pid $($process.Id)"
$quiet = 0
$stopwatch = [Diagnostics.Stopwatch]::StartNew()
while (-not $process.HasExited) {
    Start-Sleep -Seconds 3
    if (-not (Test-Path $flag) -and (Select-String -Path $stdout -Pattern 'level built in memory' -Quiet -ErrorAction SilentlyContinue)) {
        if (Get-Process -Name ShaderCompileWorker -ErrorAction SilentlyContinue) { $quiet = 0 } else { $quiet += 3 }
        if ($quiet -ge 24) {
            Set-Content -Path $flag -Value (Get-Date).ToString('o')
            "shader compilation idle after $([int]$stopwatch.Elapsed.TotalSeconds)s; capture released"
        }
    }
    if ($stopwatch.Elapsed.TotalMinutes -gt 25) { $process.Kill(); throw 'timed out' }
}
"exit $($process.ExitCode) after $([int]$stopwatch.Elapsed.TotalSeconds)s"
Select-String -Path $stdout -Pattern 'Stadium check' | ForEach-Object { $_.Line -replace '^\[[^\]]*\]\[[^\]]*\]', '' }
