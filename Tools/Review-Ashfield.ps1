[CmdletBinding()]
param(
    # Directory for the review stills. Each view lands in <Out>\<name>.png.
    [string] $Out = '',
    [int] $Width = 1920,
    [int] $Height = 1080,
    # Only render the views whose names match this pattern (for example 'hero|crowd').
    [string] $Only = '.',
    [string] $Stage = ''
)

# Renders the standard Ashfield review set from the staging copy of the game, one headless launch per view, so a change to
# the art or the lighting can be judged from the same angles every time. Fixed cameras are in world centimetres (pitch
# 14,500 x 8,500 centred on the origin, the broadcast camera sits on the +Y side looking toward -Y); the hero views are
# offsets from the player, whose drill starts him at x = 2,510. Run Stage-Ashfield.ps1 -Sync -Build first.
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $Out) { $Out = Join-Path $repo 'Saved\Review' }
New-Item -ItemType Directory -Force $Out | Out-Null
$capture = Join-Path $PSScriptRoot 'Capture-Ashfield.ps1'

# name, scenario, still time, camera ('' keeps the player's broadcast camera)
$views = @(
    @('broadcast', 'run', '6', ''),
    @('strike', 'strike', '3.75', ''),
    @('hero_front', 'stand', '3', '330|260|140|0|0|118|36|1'),
    @('hero_side', 'stand', '3', '0|330|130|0|0|112|34|1'),
    @('hero_back', 'stand', '3', '-340|-120|150|0|0|118|36|1'),
    @('hero_head', 'stand', '3', '110|110|172|0|0|168|20|1'),
    @('hero_boots', 'stand', '3', '150|110|40|0|0|20|30|1'),
    @('farstand', 'stand', '3', '2500|3700|330|2500|-5200|900|58'),
    @('hill_end', 'stand', '3', '5200|-3200|500|8700|0|600|60'),
    @('goalmouth', 'stand', '3', '6300|1300|210|7250|0|260|62'),
    @('aerial', 'stand', '3', '0|9500|4300|0|-600|0|62'),
    @('turf', 'stand', '3', '2300|450|60|2000|-300|0|55')
)
foreach ($view in $views) {
    $name, $scenario, $time, $camera = $view
    if ($name -notmatch $Only) { continue }
    $shots = Join-Path $Out "_$name"
    Remove-Item $shots -Recurse -Force -ErrorAction SilentlyContinue
    $arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $capture, '-Scenario', $scenario, '-Times', $time,
        '-Width', $Width, '-Height', $Height, '-Out', $shots)
    if ($Stage) { $arguments += @('-Stage', $Stage) }
    if ($camera) { $arguments += @('-Camera', $camera) }
    & powershell @arguments | Out-Null
    $still = Get-ChildItem $shots -Filter '*.png' -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($still) {
        Copy-Item $still.FullName (Join-Path $Out "$name.png") -Force
        Remove-Item $shots -Recurse -Force
        Write-Output (Join-Path $Out "$name.png")
    }
    else {
        Write-Warning "No still was captured for $name."
    }
}
