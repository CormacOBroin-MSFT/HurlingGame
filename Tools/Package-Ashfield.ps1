[CmdletBinding()]
param(
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.8'
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$stage = Join-Path $repo 'Saved\StageRelease'
$out = Join-Path $repo 'Saved\WindowsPlaytest'
& (Join-Path $PSScriptRoot 'Stage-Ashfield.ps1') -Stage $stage -Sync -Build -PublicContentOnly -Engine $Engine
$project = Join-Path $stage 'HurlingGame.uproject'
& (Join-Path $Engine 'Engine\Build\BatchFiles\Build.bat') HurlingGame Win64 Development "-Project=$project" `
    -WaitMutex -NoHotReloadFromIDE -NoUBA
if ($LASTEXITCODE -ne 0) { throw "Windows game build failed ($LASTEXITCODE)." }

& (Join-Path $Engine 'Engine\Build\BatchFiles\RunUAT.bat') BuildCookRun "-project=$project" -platform=Win64 `
    -clientconfig=Development -skipbuild -skipbuildeditor -cook '-map=/Game/Ashfield/Maps/AshfieldPark' -stage -pak -iostore -archive "-archivedirectory=$out" `
    -NoP4 -unattended -utf8output
if ($LASTEXITCODE -ne 0) { throw "Windows packaging failed ($LASTEXITCODE)." }

$exe = Join-Path $out 'HurlingGame.exe'
if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Missing packaged game: $exe" }
Write-Output $exe
