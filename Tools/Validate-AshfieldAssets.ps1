[CmdletBinding()]
param(
    [string] $Stage = 'Saved\StageStrike'
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$errors = @()

# 1. Verify no private LocalLikeness assets are tracked in git or present in StageRelease
$trackedPrivate = @(git -C $repo ls-files -- 'Content/Ashfield/LocalLikeness*')
if ($trackedPrivate.Count -gt 0) {
    $errors += "Private LocalLikeness assets are tracked by git: $($trackedPrivate -join ', ')"
}
$releasePrivate = Join-Path $repo 'Saved\StageRelease\Content\Ashfield\LocalLikeness'
if (Test-Path -LiteralPath $releasePrivate) {
    $errors += "Private LocalLikeness found in Saved\StageRelease!"
}

# 2. Verify zero SM6 material compile errors in latest stage capture log if present
$capLog = Join-Path $repo (Join-Path $Stage 'Saved\Logs\Capture.log')
if (Test-Path -LiteralPath $capLog) {
    $badMats = @(Select-String -LiteralPath $capLog -Pattern 'Failed to compile Material')
    if ($badMats.Count -gt 0) {
        $errors += "SM6 material compile failures in ${capLog}: $($badMats.Count)"
    }
}

# 3. Verify all Content/Ashfield/Data JSON files parse cleanly
Get-ChildItem -LiteralPath (Join-Path $repo 'Content\Ashfield\Data') -Filter '*.json' -File | ForEach-Object {
    try {
        $null = Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json
    } catch {
        $errors += "Invalid JSON in $($_.Name): $_"
    }
}

# 4. Verify declared animation clip coverage
$animHeader = Join-Path $repo 'Source\HurlingGame\HurlerAnim.h'
$animDir = Join-Path $repo 'Content\Ashfield\Hurler\Animation'
$declared = @(Select-String -LiteralPath $animHeader -Pattern 'X\([A-Za-z0-9_]+,\s*"([A-Za-z0-9_]+)"\)' -AllMatches |
    ForEach-Object { $_.Matches } | ForEach-Object { $_.Groups[1].Value } | Where-Object { $_ -ne 'Name' })
$present = @(Get-ChildItem -LiteralPath $animDir -Filter 'A_*.uasset' -File | ForEach-Object { $_.BaseName.Substring(2) })
$missing = @($declared | Where-Object { $_ -notin $present })
Write-Output ("Animations: {0}/{1} present ({2} missing)" -f ($declared.Count - $missing.Count), $declared.Count, $missing.Count)
if ($missing.Count -gt 0) {
    Write-Output ("  Missing: " + ($missing -join ', '))
}

# 5. Verify total Content footprint
$totalBytes = (Get-ChildItem -LiteralPath (Join-Path $repo 'Content\Ashfield') -Recurse -File | Measure-Object Length -Sum).Sum
Write-Output ("Content/Ashfield footprint: {0:N1} MB" -f ($totalBytes / 1MB))

if ($errors.Count -gt 0) {
    $errors | ForEach-Object { Write-Error $_ }
    exit 1
}
Write-Output 'Ashfield asset validation passed.'
exit 0
