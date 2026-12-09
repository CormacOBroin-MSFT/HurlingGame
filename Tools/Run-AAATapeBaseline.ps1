[CmdletBinding()]
param(
    # Staging directory containing HurlingGame.uproject (disposable copy so the live editor is untouched).
    [string] $Stage = '',
    # Prefix for output metrics and MP4 artifacts (e.g. baseline, p3_mm, p4_tuning).
    [string] $Prefix = 'baseline',
    # Tapes to run (array or comma-separated string).
    [string[]] $Tapes = @('slice_solo', 'slice_strafe', 'slice_flicks', 'slice_carry'),
    # Run every tape twice and assert end capsule position divergence < MaxDeterminismDivergenceCm (1.0 cm).
    [switch] $CheckDeterminism,
    # Tape name to record 60 fps frames and encode into Saved\AAA_Captures\<Prefix>_<Tape>.mp4. Pass '' or 'none' to skip.
    [string] $RecordVideoTape = 'slice_solo',
    # Unreal map URL (defaults to clean TestPitch in SoloPractice mode with zero AI).
    [string] $Map = '/Game/Ashfield/Maps/TestPitch?SoloPractice',
    # Optional override for hurl.Anim.UseLegacyMM (-1 = leave default, 0 = Motion Matching, 1 = Legacy).
    [int] $UseLegacyMM = -1,
    # Optional override for hurl.Char.UseLegacyMesh (-1 = leave default, 0 = MetaHuman UE5 rig, 1 = Legacy 59-bone).
    [int] $UseLegacyMesh = -1,
    [int] $Width = 1280,
    [int] $Height = 720,
    [int] $TimeoutSeconds = 300,
    [double] $MaxDeterminismDivergenceCm = 1.0,
    [switch] $KeepFrames,
    [string[]] $ExtraArgs = @(),
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.8'
)

# Runs deterministic 60 fps Phase 0 input tapes on TestPitch, checks < 1.0 cm repeatability, encodes a 60 fps MP4
# via Saved\VideoMocap\venv\Scripts\python.exe (cv2.VideoWriter / mp4v), and prints a Markdown metrics table.
$ErrorActionPreference = 'Stop'

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $Stage) { $Stage = Join-Path $repo 'Saved\StageMain' }
if (-not (Test-Path -LiteralPath $Stage)) {
    throw "Stage directory not found: $Stage"
}
$Stage = (Resolve-Path $Stage).Path
$project = Join-Path $Stage 'HurlingGame.uproject'
if (-not (Test-Path -LiteralPath $project)) {
    throw "Staging project not found: $project"
}

$editor = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor.exe'
if (-not (Test-Path -LiteralPath $editor)) {
    throw "UnrealEditor.exe not found: $editor"
}

$tapesDir = Join-Path $repo 'Saved\InputTapes'
$metricsDir = Join-Path $repo 'Saved\AnimMetrics'
$capturesDir = Join-Path $repo 'Saved\AAA_Captures'
$stageMetricsDir = Join-Path $Stage 'Saved\AnimMetrics'
$logsDir = Join-Path $Stage 'Saved\Logs'
$videoPython = Join-Path $repo 'Saved\VideoMocap\venv\Scripts\python.exe'
$stadiumPython = Join-Path $repo 'Saved\Stadium\venv\Scripts\python.exe'

foreach ($dir in @($tapesDir, $metricsDir, $capturesDir, $logsDir)) {
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
}

# Normalize comma-separated or array -Tapes values.
$tapeList = @($Tapes | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
if ($tapeList.Count -eq 0) {
    throw 'At least one tape name must be supplied via -Tapes.'
}

# Auto-generate the 4 standard Phase 0 tapes if any are missing.
$standardTapes = @('slice_solo', 'slice_strafe', 'slice_flicks', 'slice_carry')
$missingStandard = @($tapeList | Where-Object {
    ($standardTapes -contains $_) -and (-not (Test-Path -LiteralPath (Join-Path $tapesDir "$_.json")))
})
if ($missingStandard.Count -gt 0) {
    $genScript = Join-Path $PSScriptRoot 'BuildPhase0Tapes.py'
    if (-not (Test-Path -LiteralPath $stadiumPython)) {
        throw "Missing tapes ($($missingStandard -join ', ')) and Python venv not found: $stadiumPython"
    }
    Write-Output "Generating missing Phase 0 input tapes via $genScript ..."
    & $stadiumPython $genScript --out-dir $tapesDir
    if ($LASTEXITCODE -ne 0) {
        throw "BuildPhase0Tapes.py failed with exit code $LASTEXITCODE"
    }
}

foreach ($tape in $tapeList) {
    $tapePath = Join-Path $tapesDir "$tape.json"
    if (-not (Test-Path -LiteralPath $tapePath)) {
        throw "Input tape not found: $tapePath"
    }
}

function Get-PropValue {
    param(
        [object] $Obj,
        [string[]] $Names
    )
    if ($null -eq $Obj) { return $null }
    foreach ($name in $Names) {
        $prop = $Obj.PSObject.Properties[$name]
        if ($null -ne $prop -and $null -ne $prop.Value) {
            return $prop.Value
        }
    }
    return $null
}

function Format-MetricCell {
    param(
        [object] $Value,
        [string] $Format = 'F2'
    )
    if ($null -eq $Value) { return 'N/A' }
    if ($Value -is [double] -or $Value -is [float] -or $Value -is [decimal] -or $Value -is [int] -or $Value -is [long]) {
        return ([double]$Value).ToString($Format, [System.Globalization.CultureInfo]::InvariantCulture)
    }
    return "$Value"
}

function Convert-ToPoint3D {
    param([object] $Raw)
    if ($null -eq $Raw) { return $null }
    if ($Raw -is [System.Collections.IList] -and $Raw.Count -ge 3) {
        return @([double]$Raw[0], [double]$Raw[1], [double]$Raw[2])
    }
    $x = Get-PropValue -Obj $Raw -Names @('x', 'X')
    $y = Get-PropValue -Obj $Raw -Names @('y', 'Y')
    $z = Get-PropValue -Obj $Raw -Names @('z', 'Z')
    if ($null -ne $x -and $null -ne $y -and $null -ne $z) {
        return @([double]$x, [double]$y, [double]$z)
    }
    return $null
}

function Get-EndCapsulePosition {
    param(
        [object] $Summary,
        [string] $CsvPath
    )
    if ($null -ne $Summary) {
        $rawPos = Get-PropValue -Obj $Summary -Names @(
            'end_capsule_location', 'end_capsule_pos', 'end_location',
            'final_capsule_location', 'final_location', 'end_pos', 'final_pos'
        )
        $pt = Convert-ToPoint3D -Raw $rawPos
        if ($null -ne $pt) { return $pt }

        $ex = Get-PropValue -Obj $Summary -Names @('end_x', 'final_x', 'end_capsule_x')
        $ey = Get-PropValue -Obj $Summary -Names @('end_y', 'final_y', 'end_capsule_y')
        $ez = Get-PropValue -Obj $Summary -Names @('end_z', 'final_z', 'end_capsule_z')
        if ($null -ne $ex -and $null -ne $ey -and $null -ne $ez) {
            return @([double]$ex, [double]$ey, [double]$ez)
        }
    }

    if ($CsvPath -and (Test-Path -LiteralPath $CsvPath)) {
        $rows = @(Import-Csv -LiteralPath $CsvPath)
        if ($rows.Count -gt 0) {
            $last = $rows[$rows.Count - 1]
            $cx = Get-PropValue -Obj $last -Names @('capsule_x', 'pos_x', 'loc_x', 'x')
            $cy = Get-PropValue -Obj $last -Names @('capsule_y', 'pos_y', 'loc_y', 'y')
            $cz = Get-PropValue -Obj $last -Names @('capsule_z', 'pos_z', 'loc_z', 'z')
            if ($null -ne $cx -and $null -ne $cy -and $null -ne $cz) {
                return @([double]$cx, [double]$cy, [double]$cz)
            }
        }
    }
    return $null
}

function Sync-StageMetrics {
    param([string] $RunLabel)
    if (Test-Path -LiteralPath $stageMetricsDir) {
        $stageFiles = @(Get-ChildItem -LiteralPath $stageMetricsDir -Filter "${RunLabel}*" -File -ErrorAction SilentlyContinue)
        foreach ($file in $stageFiles) {
            $dest = Join-Path $metricsDir $file.Name
            if ($file.FullName -ne $dest) {
                Copy-Item -LiteralPath $file.FullName -Destination $dest -Force
            }
        }
    }
}

function Invoke-TapeRun {
    param(
        [string] $TapeName,
        [string] $RunLabel,
        [string] $VideoDir = '',
        [bool] $UseRenderOffScreen = $false
    )

    $tapePath = Join-Path $tapesDir "$TapeName.json"
    $logPath = Join-Path $logsDir "AAATape_${RunLabel}.log"

    $execList = @('hurl.Anim.Metrics 1')
    $cvarIniArgs = @()
    if ($UseLegacyMM -eq 0 -or $UseLegacyMM -eq 1) {
        $execList += "hurl.Anim.UseLegacyMM $UseLegacyMM"
        $cvarIniArgs += "-ini:Engine:[ConsoleVariables]:hurl.Anim.UseLegacyMM=$UseLegacyMM"
    }
    if ($UseLegacyMesh -eq 0 -or $UseLegacyMesh -eq 1) {
        $execList += "hurl.Char.UseLegacyMesh $UseLegacyMesh"
        $cvarIniArgs += "-ini:Engine:[ConsoleVariables]:hurl.Char.UseLegacyMesh=$UseLegacyMesh"
    }
    $execCmds = $execList -join ','

    $arguments = @(
        "`"$project`"",
        "`"$Map`"",
        '-game'
    ) + $cvarIniArgs
    if ($VideoDir -or $UseRenderOffScreen) {
        $arguments += @('-RenderOffScreen', '-Windowed', '-ForceRes', "-ResX=$Width", "-ResY=$Height")
    }
    else {
        $arguments += @('-NullRHI')
    }

    $arguments += @(
        '-Unattended',
        '-NoSplash',
        '-NoSound',
        '-LiveCoding=false',
        '-NoGamepad',
        '-stdout',
        '-FullStdOutLogOutput',
        '-UseFixedTimeStep',
        '-FPS=60',
        "-HurlTapePlay=`"$tapePath`"",
        '-HurlTapeQuit',
        "-HurlMetricsPrefix=`"$RunLabel`"",
        "-HurlMetricsDir=`"$metricsDir`"",
        "-ExecCmds=`"$execCmds`"",
        "-AbsLog=`"$logPath`""
    )
    if ($VideoDir) {
        $arguments += "-HurlTapeVideoDir=`"$VideoDir`""
    }
    if ($ExtraArgs.Count -gt 0) {
        $arguments += $ExtraArgs
    }

    Write-Output "Running tape '$TapeName' ($RunLabel)..."
    $process = Start-Process -FilePath $editor -ArgumentList $arguments -PassThru
    if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
        Stop-Process -Id $process.Id -Force
        throw "Tape run '$RunLabel' timed out after $TimeoutSeconds s. Log: $logPath"
    }
    if ($process.ExitCode -ne 0) {
        throw "Tape run '$RunLabel' exited with code $($process.ExitCode). Log: $logPath"
    }

    Sync-StageMetrics -RunLabel $RunLabel

    $summaryPath = Join-Path $metricsDir "${RunLabel}_summary.json"
    $csvPath = Join-Path $metricsDir "${RunLabel}.csv"
    $summaryObj = $null
    if (Test-Path -LiteralPath $summaryPath) {
        $summaryObj = Get-Content -LiteralPath $summaryPath -Raw | ConvertFrom-Json
    }

    return [PSCustomObject]@{
        RunLabel    = $RunLabel
        SummaryPath = $summaryPath
        CsvPath     = $csvPath
        LogPath     = $logPath
        Summary     = $summaryObj
        EndPos      = Get-EndCapsulePosition -Summary $summaryObj -CsvPath $csvPath
    }
}

function Convert-FramesToMp4 {
    param(
        [string] $FramesDir,
        [string] $OutMp4Path,
        [double] $Fps = 60.0
    )

    if (-not (Test-Path -LiteralPath $videoPython)) {
        throw "VideoMocap Python venv not found: $videoPython"
    }
    if (-not (Test-Path -LiteralPath $FramesDir)) {
        throw "Captured video frames directory not found: $FramesDir"
    }

    $pyScript = @'
import glob
import os
import sys
import cv2

frames_dir = sys.argv[1]
out_mp4 = sys.argv[2]
fps = float(sys.argv[3])

patterns = ("*.png", "*.bmp", "*.jpg", "*.jpeg")
files = []
for pat in patterns:
    found = sorted(glob.glob(os.path.join(frames_dir, pat)))
    if found:
        files = found
        break

if not files:
    raise RuntimeError(f"No video frames found in {frames_dir}")

first = cv2.imread(files[0])
if first is None:
    raise RuntimeError(f"Failed to read first frame: {files[0]}")

height, width = first.shape[:2]
os.makedirs(os.path.dirname(os.path.abspath(out_mp4)), exist_ok=True)
fourcc = cv2.VideoWriter_fourcc(*"mp4v")
writer = cv2.VideoWriter(out_mp4, fourcc, fps, (width, height))
if not writer.isOpened():
    raise RuntimeError(f"cv2.VideoWriter failed to open {out_mp4} ({width}x{height} @ {fps} fps)")

written = 0
for path in files:
    img = cv2.imread(path)
    if img is None:
        raise RuntimeError(f"Failed to read frame: {path}")
    if img.shape[0] != height or img.shape[1] != width:
        img = cv2.resize(img, (width, height), interpolation=cv2.INTER_AREA)
    writer.write(img)
    written += 1
writer.release()

cap = cv2.VideoCapture(out_mp4)
encoded_frames = int(round(cap.get(cv2.CAP_PROP_FRAME_COUNT)))
encoded_fps = float(cap.get(cv2.CAP_PROP_FPS))
cap.release()
size_bytes = os.path.getsize(out_mp4)
if size_bytes <= 0 or encoded_frames != written:
    raise RuntimeError(f"MP4 verification failed: size={size_bytes}, encoded={encoded_frames}, expected={written}")

print(f"Encoded MP4: {out_mp4} ({width}x{height}, {encoded_frames} frames @ {encoded_fps:.1f} fps, {size_bytes} bytes)")
'@

    $pyScript | & $videoPython - $FramesDir $OutMp4Path $Fps
    if ($LASTEXITCODE -ne 0) {
        throw "MP4 encoding failed for $FramesDir -> $OutMp4Path (exit code $LASTEXITCODE)"
    }
}

$results = @()
$determinismFailures = @()
$recordTarget = if ($RecordVideoTape -and $RecordVideoTape.ToLowerInvariant() -ne 'none') { $RecordVideoTape.Trim() } else { '' }

foreach ($tape in $tapeList) {
    $runLabel = "${Prefix}_${tape}"
    $recordThis = ($recordTarget -ne '' -and $tape.Equals($recordTarget, [System.StringComparison]::OrdinalIgnoreCase))
    $videoDir = ''
    $mp4Path = ''

    if ($recordThis) {
        $videoDir = Join-Path $Stage "Saved\AAA_VideoFrames\${runLabel}"
        if (Test-Path -LiteralPath $videoDir) {
            Remove-Item -LiteralPath $videoDir -Recurse -Force
        }
        New-Item -ItemType Directory -Force -Path $videoDir | Out-Null
    }

    $run1 = Invoke-TapeRun -TapeName $tape -RunLabel $runLabel -VideoDir $videoDir -UseRenderOffScreen $recordThis

    if ($recordThis) {
        $mp4Path = Join-Path $capturesDir "${runLabel}.mp4"
        Convert-FramesToMp4 -FramesDir $videoDir -OutMp4Path $mp4Path -Fps 60.0
        if (-not $KeepFrames) {
            Remove-Item -LiteralPath $videoDir -Recurse -Force
        }
    }

    $detDeltaCm = $null
    $detStatus = 'SKIP'
    if ($CheckDeterminism) {
        $detLabel = "${runLabel}_det2"
        # Match pass 1's RHI mode so determinism compares identical execution paths.
        $run2 = Invoke-TapeRun -TapeName $tape -RunLabel $detLabel -VideoDir '' -UseRenderOffScreen $recordThis

        if ($null -eq $run1.EndPos -or $null -eq $run2.EndPos) {
            $detStatus = 'MISSING_POS'
            $determinismFailures += "${tape}: end capsule position missing in summary/CSV"
        }
        else {
            $dx = $run1.EndPos[0] - $run2.EndPos[0]
            $dy = $run1.EndPos[1] - $run2.EndPos[1]
            $dz = $run1.EndPos[2] - $run2.EndPos[2]
            $detDeltaCm = [Math]::Sqrt($dx * $dx + $dy * $dy + $dz * $dz)
            if ($detDeltaCm -lt $MaxDeterminismDivergenceCm) {
                $detStatus = 'PASS'
            }
            else {
                $detStatus = 'FAIL'
                $determinismFailures += ("{0}: divergence {1:F4} cm >= {2:F2} cm" -f $tape, $detDeltaCm, $MaxDeterminismDivergenceCm)
            }
        }
    }

    $results += [PSCustomObject]@{
        Tape        = $tape
        RunLabel    = $runLabel
        SummaryPath = $run1.SummaryPath
        Summary     = $run1.Summary
        EndPos      = $run1.EndPos
        DetDeltaCm  = $detDeltaCm
        DetStatus   = $detStatus
        Mp4Path     = $mp4Path
    }
}

# Build Markdown metrics comparison table from Saved\AnimMetrics\<Prefix>_<Tape>_summary.json.
$mdLines = @(
    ('### AAA Tape Metrics (`' + $Prefix + '`)'),
    '',
    '| Tape | Foot Skate mean / p95 (cm/s) | Pose Pops | Latency mean / jog90 (f) | DB Cost mean / p95 | Anim ms (30p equiv) | End Pos (cm) | Determinism | MP4 |',
    '|---|---:|---:|---:|---:|---:|---|---|---|'
)

foreach ($row in $results) {
    $s = $row.Summary
    $skateMean = Format-MetricCell -Value (Get-PropValue -Obj $s -Names @('foot_skate_mean_cm_s', 'foot_skate_cm_s')) -Format 'F2'
    $skateP95 = Format-MetricCell -Value (Get-PropValue -Obj $s -Names @('foot_skate_p95_cm_s')) -Format 'F2'
    $pops = Format-MetricCell -Value (Get-PropValue -Obj $s -Names @('pose_pops', 'pose_pop_count', 'pose_pops_total')) -Format 'F0'
    $latMean = Format-MetricCell -Value (Get-PropValue -Obj $s -Names @('latency_mean_frames', 'input_latency_mean_frames')) -Format 'F2'
    $latJog90 = Format-MetricCell -Value (Get-PropValue -Obj $s -Names @('jog90_latency_mean_frames')) -Format 'F2'
    $dbMean = Format-MetricCell -Value (Get-PropValue -Obj $s -Names @('db_cost_mean', 'db_hit_cost_mean')) -Format 'F3'
    $dbP95 = Format-MetricCell -Value (Get-PropValue -Obj $s -Names @('db_cost_p95')) -Format 'F3'
    $animMs = Format-MetricCell -Value (Get-PropValue -Obj $s -Names @('anim_ms_mean', 'anim_thread_mean_ms')) -Format 'F3'
    $anim30 = Format-MetricCell -Value (Get-PropValue -Obj $s -Names @('anim_30p_equiv_ms_mean')) -Format 'F2'

    $endPosStr = 'N/A'
    if ($null -ne $row.EndPos) {
        $endPosStr = ('({0:F1}, {1:F1}, {2:F1})' -f $row.EndPos[0], $row.EndPos[1], $row.EndPos[2])
    }

    $detStr = $row.DetStatus
    if ($null -ne $row.DetDeltaCm) {
        $detStr = ('{0} ({1:F3} cm)' -f $row.DetStatus, $row.DetDeltaCm)
    }

    $mp4Str = if ($row.Mp4Path) { Split-Path -Leaf $row.Mp4Path } else { '-' }
    $mdLines += "| $($row.Tape) | $skateMean / $skateP95 | $pops | $latMean / $latJog90 | $dbMean / $dbP95 | $animMs ($anim30) | $endPosStr | $detStr | $mp4Str |"
}

$markdown = $mdLines -join "`n"
Write-Output ''
Write-Output $markdown

$reportPath = Join-Path $metricsDir "${Prefix}_report.md"
Set-Content -LiteralPath $reportPath -Value $markdown -Encoding UTF8
Write-Output ''
Write-Output "Saved Markdown report: $reportPath"

if ($determinismFailures.Count -gt 0) {
    throw ("Determinism check failed (< {0:F2} cm required):`n - {1}" -f $MaxDeterminismDivergenceCm, ($determinismFailures -join "`n - "))
}
