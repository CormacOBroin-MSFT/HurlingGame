[CmdletBinding()]
param(
    # Single local video (.mp4/.mov/.webm/.mkv/.avi) or BVH (.bvh) file.
    [string] $Video = '',
    # Batch folder containing multiple local videos / BVH clips (e.g. Saved\VideoMocap\Inbox).
    [string] $InboxDir = '',
    # Output animation clip name without 'A_' prefix (single-video mode). Defaults to sanitized filename.
    [string] $Name = '',
    # Hurling skill IK refinement preset.
    [ValidateSet('strike', 'strike_left', 'hand_pass', 'catch', 'high_catch', 'jab_lift', 'solo', 'free_run', 'tackle', 'hook')]
    [string] $Skill = 'free_run',
    # Automatically detect camera cuts and isolate unoccluded full-body single-player clips before 3D pose extraction.
    [switch] $AutoIsolate,
    # Maximum isolated single-player clips to extract when -AutoIsolate is set.
    [int] $MaxClips = 1,
    # Pose extraction backend (auto detects .bvh vs video).
    [ValidateSet('auto', 'mediapipe', 'bvh')]
    [string] $Backend = 'auto',
    # Optional trim window in seconds.
    [double] $Start = 0.0,
    [double] $End = -1.0,
    # Resampled output animation FPS (Ashfield standard is 60).
    [double] $Fps = 60.0,
    # Mirror left/right body kinematics.
    [switch] $Mirror,
    # Apply cyclic loop closure (for running / solo loops).
    [switch] $Loop,
    # One-Euro temporal filter minimum cutoff frequency in Hz.
    [double] $SmoothCutoff = 1.8,
    # Isolated UE 5.7 staging project folder (never touches the live editor or Content\Ashfield unless -InstallToContent is set).
    [string] $Stage = '',
    # Working directory for pose3d.json, FBX, manifests, and overlay strips.
    [string] $OutDir = '',
    # Copy verified A_<Name>.uasset into Content\Ashfield\Hurler\VideoExtracted after passing UE 5.7 bone parity checks.
    [switch] $InstallToContent,
    # Skip Unreal Engine 5.7 headless import (produce pose3d.json + FBX + manifest only).
    [switch] $SkipUEImport,
    # Optional path to save a multi-row visual QA contact sheet PNG.
    [string] $QASheet = '',
    # Optional explicit paths to Blender 4.5+ and Unreal Engine 5.7.
    [string] $Blender = '',
    [string] $Engine = 'C:\Program Files\Epic Games\UE_5.7'
)

$ErrorActionPreference = 'Stop'
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path

function Resolve-RepoPath([string] $p) {
    if ([string]::IsNullOrWhiteSpace($p)) { return '' }
    if ([System.IO.Path]::IsPathRooted($p)) { return $p }
    return (Join-Path $RepoRoot $p)
}

function Find-BlenderExe([string] $explicit) {
    if ($explicit -and (Test-Path -LiteralPath $explicit)) { return (Resolve-Path -LiteralPath $explicit).Path }
    if ($env:ASHFIELD_BLENDER -and (Test-Path -LiteralPath $env:ASHFIELD_BLENDER)) { return $env:ASHFIELD_BLENDER }
    $candidates = @(
        'C:\Users\corma\.copilot\session-state\4fa988a8-4206-4425-b887-631f9d5220bd\files\ashfield-blender\blender-4.5.17-windows-x64\blender.exe',
        'C:\Program Files\Blender Foundation\Blender 4.5\blender.exe',
        'C:\Program Files\Blender Foundation\Blender 4.4\blender.exe',
        'C:\Program Files\Blender Foundation\Blender 4.3\blender.exe'
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath $c) { return $c }
    }
    $cmd = Get-Command blender.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw "Blender executable not found. Pass -Blender <path\to\blender.exe> or set ASHFIELD_BLENDER."
}

function Ensure-VideoMocapVenv([string] $blenderExe) {
    $venvDir = Join-Path $RepoRoot 'Saved\VideoMocap\venv'
    $venvPy = Join-Path $venvDir 'Scripts\python.exe'
    $needInstall = $false

    if (-not (Test-Path -LiteralPath $venvPy)) {
        Write-Host "[VideoMocap] Bootstrapping isolated Python venv at $venvDir ..."
        New-Item -ItemType Directory -Force (Split-Path $venvDir) | Out-Null
        $basePy = $null
        $sysPy = Get-Command python.exe -ErrorAction SilentlyContinue
        if ($sysPy -and $sysPy.Source -notmatch 'WindowsApps') {
            $basePy = $sysPy.Source
        }
        if (-not $basePy) {
            $bpy = Join-Path (Split-Path $blenderExe) '4.5\python\bin\python.exe'
            if (Test-Path -LiteralPath $bpy) { $basePy = $bpy }
        }
        if (-not $basePy) {
            $basePy = 'python'
        }
        & $basePy -m venv $venvDir
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $venvPy)) {
            throw "Failed to create Python venv at $venvDir using $basePy"
        }
        $needInstall = $true
    }
    else {
        & $venvPy -c "import mediapipe, cv2, scipy, numpy, PIL" 2>$null
        if ($LASTEXITCODE -ne 0) { $needInstall = $true }
    }

    if ($needInstall) {
        Write-Host "[VideoMocap] Installing Apache-2.0 MediaPipe + OpenCV + SciPy + NumPy + Pillow into isolated venv ..."
        & $venvPy -m pip install --upgrade pip --quiet
        & $venvPy -m pip install mediapipe opencv-python scipy numpy pillow --quiet
        if ($LASTEXITCODE -ne 0) {
            throw "Failed to install video mocap dependencies into $venvDir"
        }
    }
    return $venvPy
}

function Ensure-StageProject([string] $stageDir) {
    New-Item -ItemType Directory -Force $stageDir | Out-Null
    $stageDir = (Resolve-Path -LiteralPath $stageDir).Path
    $uproj = Join-Path $stageDir 'Stage.uproject'
    if (-not (Test-Path -LiteralPath $uproj)) {
        $json = @'
{
	"FileVersion": 3,
	"EngineAssociation": "5.7",
	"Category": "Games",
	"Description": "Isolated staging project for Ashfield Video-to-Hurling-Mocap pipeline.",
	"Plugins": [
		{ "Name": "PythonScriptPlugin", "Enabled": true },
		{ "Name": "IKRig", "Enabled": true },
		{ "Name": "FullBodyIK", "Enabled": true },
		{ "Name": "AndroidFileServer", "Enabled": false }
	]
}
'@
        Set-Content -Path $uproj -Value $json -Encoding UTF8
    }

    # Copy live SK_AshfieldHurler skeleton/mesh assets into the isolated staging project if absent
    $dstHurler = Join-Path $stageDir 'Content\Ashfield\Hurler'
    $dstSkel = Join-Path $dstHurler 'SK_AshfieldHurler_Skeleton.uasset'
    if (-not (Test-Path -LiteralPath $dstSkel)) {
        New-Item -ItemType Directory -Force $dstHurler | Out-Null
        $srcHurler = Join-Path $RepoRoot 'Content\Ashfield\Hurler'
        foreach ($fname in @('SK_AshfieldHurler.uasset', 'SK_AshfieldHurler_Skeleton.uasset', 'SK_AshfieldHurler_PhysicsAsset.uasset', 'M_HurlerTint.uasset', 'SM_AshfieldHurley.uasset')) {
            $srcFile = Join-Path $srcHurler $fname
            if (Test-Path -LiteralPath $srcFile) {
                Copy-Item -LiteralPath $srcFile -Destination (Join-Path $dstHurler $fname) -Force
            }
        }
    }
    return $uproj
}

function Sanitize-ClipName([string] $raw) {
    $clean = [System.IO.Path]::GetFileNameWithoutExtension($raw)
    $clean = $clean -replace '^A_', ''
    $clean = $clean -replace '[^A-Za-z0-9_]+', '_'
    $clean = $clean.Trim('_')
    if ([string]::IsNullOrWhiteSpace($clean)) { $clean = 'VideoClip' }
    return $clean
}

function Infer-SkillFromName([string] $filename, [string] $fallback) {
    $low = $filename.ToLowerInvariant()
    if ($low -match 'strike_left|weak_?side') { return 'strike_left' }
    if ($low -match 'strike|swing|clear|shot|puck') { return 'strike' }
    if ($low -match 'hand_?pass') { return 'hand_pass' }
    if ($low -match 'high_?catch|fielding|leap') { return 'high_catch' }
    if ($low -match 'catch|receive') { return 'catch' }
    if ($low -match 'jab_?lift|scoop|pickup|rise') { return 'jab_lift' }
    if ($low -match 'solo') { return 'solo' }
    if ($low -match 'hook') { return 'hook' }
    if ($low -match 'tackle|block|shoulder') { return 'tackle' }
    return $fallback
}

function Build-QAContactSheet([string] $venvPy, [string] $clipWorkDir, [string] $sheetPath, [string] $multiPreviewPath, [string] $clipLabel) {
    $pyCode = @'
import json, sys
from pathlib import Path
import cv2
import numpy as np

work_dir = Path(sys.argv[1])
sheet_path = Path(sys.argv[2])
multi_path = Path(sys.argv[3]) if sys.argv[3] else None
label = sys.argv[4]

in_dir = work_dir / "qa_input_frames"
ov_dir = work_dir / "qa_overlay_frames"
rt_dir = work_dir / "qa_retarget_frames"

in_files = sorted(in_dir.glob("frame_*.png"))
ov_files = sorted(ov_dir.glob("frame_*.png"))
rt_files = sorted(rt_dir.glob("frame_*.png"))
n = min(len(in_files), len(ov_files), len(rt_files))
if n == 0:
    raise RuntimeError(f"Missing QA frame renders in {work_dir}")

tile_w, tile_h = 300, 300

def load_tile(p: Path):
    img = cv2.imread(str(p))
    if img is None:
        return np.zeros((tile_h, tile_w, 3), dtype=np.uint8)
    h, w = img.shape[:2]
    scale = min(tile_w / float(w), tile_h / float(h))
    nw, nh = max(1, int(round(w * scale))), max(1, int(round(h * scale)))
    rs = cv2.resize(img, (nw, nh), interpolation=cv2.INTER_AREA)
    canvas = np.full((tile_h, tile_w, 3), (26, 30, 36), dtype=np.uint8)
    x0 = (tile_w - nw) // 2
    y0 = (tile_h - nh) // 2
    canvas[y0:y0 + nh, x0:x0 + nw] = rs
    return canvas

def row_banner(text: str, width: int, h: int = 34):
    bar = np.full((h, width, 3), (20, 24, 30), dtype=np.uint8)
    cv2.putText(bar, text, (14, 23), cv2.FONT_HERSHEY_SIMPLEX, 0.64, (240, 245, 250), 1, cv2.LINE_AA)
    return bar

rows = []
total_w = n * tile_w

# Optional top banner showing Multi-Player Source -> Isolated Single-Player Crop progression
if multi_path and multi_path.exists():
    m_img = cv2.imread(str(multi_path))
    if m_img is not None:
        mh = 260
        mw = int(round(m_img.shape[1] * (mh / float(m_img.shape[0]))))
        mw = min(mw, total_w - 40)
        m_rs = cv2.resize(m_img, (mw, mh), interpolation=cv2.INTER_AREA)
        m_row = np.full((mh + 16, total_w, 3), (18, 22, 27), dtype=np.uint8)
        x0 = (total_w - mw) // 2
        m_row[8:8 + mh, x0:x0 + mw] = m_rs
        rows.append(row_banner(f"0. MULTI-PLAYER SOURCE -> AUTO-ISOLATED TRACKLET ({label})", total_w))
        rows.append(m_row)

r1 = np.concatenate([load_tile(p) for p in in_files[:n]], axis=1)
r2 = np.concatenate([load_tile(p) for p in ov_files[:n]], axis=1)
r3 = np.concatenate([load_tile(p) for p in rt_files[:n]], axis=1)

manifest_p = work_dir / "video_manifest.json"
summary_txt = label
if manifest_p.exists():
    mf = json.loads(manifest_p.read_text(encoding="utf-8"))
    c = mf["clips"][0]
    d = c.get("pose_diagnostics", {})
    q = c.get("qa", {})
    summary_txt = (
        f"{c['asset_name']} ({c['skill']}) | {c['frames']}f @ {c['fps']}fps | "
        f"det={d.get('detection_rate', 0)*100:.0f}% vis={d.get('mean_visibility', 0):.2f} | "
        f"sole_min={q.get('sole_min_z_cm', 0):.2f}cm"
    )
    if "butt_to_right_fist_cm" in q:
        summary_txt += f" | butt={q['butt_to_right_fist_cm']}cm"
    if "locked_grip_handle_err_cm" in q:
        summary_txt += f" | grip_err={q['locked_grip_handle_err_cm']:.2f}cm"

rows.append(row_banner(f"1. INPUT VIDEO / ISOLATED CROP  --  {summary_txt}", total_w))
rows.append(r1)
rows.append(row_banner("2. MEDIAPIPE HEAVY 3D LANDMARK OVERLAY & STANCE CONTACT DETECTION", total_w))
rows.append(r2)
rows.append(row_banner("3. RETARGETED 59-BONE ASHFIELD HURLER (BLENDER + ANALYTIC HURLEY IK + UE 5.7 VERIFIED)", total_w))
rows.append(r3)

sheet = np.concatenate(rows, axis=0)
sheet_path.parent.mkdir(parents=True, exist_ok=True)
cv2.imwrite(str(sheet_path), sheet)
print(f"[VideoMocap] Wrote visual QA contact sheet: {sheet_path} ({sheet.shape[1]}x{sheet.shape[0]})")
'@
    $pyCode | & $venvPy - $clipWorkDir $sheetPath $multiPreviewPath $clipLabel
    if ($LASTEXITCODE -ne 0) { throw "Failed to build visual QA contact sheet at $sheetPath" }
}

# --------------------------------------------------------------------------------------------------- main
if ([string]::IsNullOrWhiteSpace($Video) -and [string]::IsNullOrWhiteSpace($InboxDir)) {
    throw "Specify either -Video <path\to\clip.mp4> or -InboxDir <path\to\folder>."
}

$blenderExe = Find-BlenderExe $Blender
$venvPy = Ensure-VideoMocapVenv $blenderExe

$stageDir = if ($Stage) { Resolve-RepoPath $Stage } else { Join-Path $RepoRoot 'Saved\VideoMocap\Stage' }
$stageUproj = ''
if (-not $SkipUEImport) {
    $stageUproj = Ensure-StageProject $stageDir
}

# Build job list (single video OR batch folder)
$jobs = @()
if ($InboxDir) {
    $inboxPath = Resolve-RepoPath $InboxDir
    if (-not (Test-Path -LiteralPath $inboxPath)) { throw "Inbox directory not found: $inboxPath" }
    $exts = @('.mp4', '.mov', '.webm', '.mkv', '.avi', '.bvh')
    $files = Get-ChildItem -LiteralPath $inboxPath -File | Where-Object { $exts -contains $_.Extension.ToLowerInvariant() } | Sort-Object Name
    if (-not $files -or $files.Count -eq 0) { throw "No video/BVH files found in $inboxPath" }
    foreach ($f in $files) {
        $clipSkill = if ($PSBoundParameters.ContainsKey('Skill')) { $Skill } else { Infer-SkillFromName $f.Name $Skill }
        $jobs += [pscustomobject]@{
            SourceFile = $f.FullName
            ClipName   = Sanitize-ClipName $f.Name
            Skill      = $clipSkill
        }
    }
}
else {
    $vidPath = Resolve-RepoPath $Video
    if (-not (Test-Path -LiteralPath $vidPath)) { throw "Input file not found: $vidPath" }
    $clipName = if ($Name) { Sanitize-ClipName $Name } else { Sanitize-ClipName $vidPath }
    $jobs += [pscustomobject]@{
        SourceFile = (Resolve-Path -LiteralPath $vidPath).Path
        ClipName   = $clipName
        Skill      = $Skill
    }
}

$baseOutDir = if ($OutDir) { Resolve-RepoPath $OutDir } else { Join-Path $RepoRoot 'Saved\VideoMocap\Output' }
New-Item -ItemType Directory -Force $baseOutDir | Out-Null

$autoClipScript = Join-Path $RepoRoot 'Tools\AutoClipSinglePlayer.py'
$extractScript = Join-Path $RepoRoot 'Tools\ExtractVideoPose3D.py'
$retargetScript = Join-Path $RepoRoot 'Tools\RetargetVideoPoseToHurler.py'
$rigBlend = Join-Path $RepoRoot 'Art\AshfieldHurlerRig.blend'
$invokeUE = Join-Path $RepoRoot 'Tools\Invoke-UnrealPython.ps1'
$importMotionPy = Join-Path $RepoRoot 'Tools\ImportHurlerMotion.py'

$results = @()
$firstSheetDone = $false

foreach ($job in $jobs) {
    $inputsToProcess = @()
    $isBvh = ([System.IO.Path]::GetExtension($job.SourceFile).ToLowerInvariant() -eq '.bvh') -or ($Backend -eq 'bvh')

    # Step 0 (Optional): Automated Shot-Cut Detection & Single-Player Isolation
    if ($AutoIsolate -and (-not $isBvh)) {
        $isoDir = Join-Path $baseOutDir ($job.ClipName + '_Isolated')
        Write-Host "[VideoMocap] Step 0/3 AutoClipSinglePlayer -> $($job.SourceFile)"
        & $venvPy $autoClipScript --video $job.SourceFile --out $isoDir --max-clips $MaxClips
        if ($LASTEXITCODE -ne 0) { throw "AutoClipSinglePlayer failed for $($job.SourceFile)" }

        $isoManifest = Get-Content -LiteralPath (Join-Path $isoDir 'clips_manifest.json') -Raw | ConvertFrom-Json
        $idx = 0
        foreach ($c in $isoManifest.clips) {
            $idx++
            $subName = if ($isoManifest.clips.Count -eq 1) { $job.ClipName } else { "$($job.ClipName)_$($idx.ToString('00'))" }
            $previewFull = if ($c.multiview_preview) { Join-Path $isoDir $c.multiview_preview } else { '' }
            $inputsToProcess += [pscustomobject]@{
                VideoPath    = $c.path
                ClipName     = $subName
                Skill        = $job.Skill
                MultiPreview = $previewFull
            }
        }
    }
    else {
        $inputsToProcess += [pscustomobject]@{
            VideoPath    = $job.SourceFile
            ClipName     = $job.ClipName
            Skill        = $job.Skill
            MultiPreview = ''
        }
    }

    foreach ($item in $inputsToProcess) {
        $workDir = Join-Path $baseOutDir $item.ClipName
        New-Item -ItemType Directory -Force $workDir | Out-Null
        $wantQA = (-not [string]::IsNullOrWhiteSpace($QASheet)) -and (-not $firstSheetDone)

        # Step 1: Extract 60 Hz 3D Pose
        Write-Host "[VideoMocap] Step 1/3 ExtractVideoPose3D -> $($item.ClipName) ($($item.VideoPath))"
        $extArgs = @(
            $extractScript,
            '--video', $item.VideoPath,
            '--out', $workDir,
            '--backend', $Backend,
            '--fps', "$Fps",
            '--smooth-cutoff', "$SmoothCutoff",
            '--overlay'
        )
        if ($Start -gt 0.0 -and (-not $AutoIsolate)) { $extArgs += @('--start', "$Start") }
        if ($End -gt 0.0 -and (-not $AutoIsolate)) { $extArgs += @('--end', "$End") }
        if ($Mirror) { $extArgs += '--mirror' }

        & $venvPy @extArgs
        if ($LASTEXITCODE -ne 0) { throw "ExtractVideoPose3D failed for $($item.ClipName)" }

        $poseJson = Join-Path $workDir 'pose3d.json'
        if (-not (Test-Path -LiteralPath $poseJson)) { throw "Missing pose3d.json at $poseJson" }

        # Step 2: Retarget onto 59-bone SK_AshfieldHurler_Skeleton in Blender 4.5
        Write-Host "[VideoMocap] Step 2/3 RetargetVideoPoseToHurler -> A_$($item.ClipName).fbx (skill=$($item.Skill))"
        $retArgs = @(
            '--background', '--python-exit-code', '1',
            $rigBlend,
            '--python', $retargetScript,
            '--',
            '--pose', $poseJson,
            '--name', $item.ClipName,
            '--skill', $item.Skill,
            '--out', $workDir
        )
        if ($Loop) { $retArgs += '--loop' }
        if ($wantQA) { $retArgs += '--render-qa-frames' }

        & $blenderExe @retArgs
        if ($LASTEXITCODE -ne 0) { throw "RetargetVideoPoseToHurler failed for $($item.ClipName)" }

        $fbxFile = Join-Path $workDir "A_$($item.ClipName).fbx"
        if (-not (Test-Path -LiteralPath $fbxFile)) { throw "Missing exported FBX at $fbxFile" }

        # Step 3: Headless Unreal Engine 5.7 Import & < 0.10 cm Bone Parity Verification
        $uassetStagePath = ''
        $uassetInstalledPath = ''
        if (-not $SkipUEImport) {
            Write-Host "[VideoMocap] Step 3/3 UE 5.7 Headless Import & Parity Verification -> A_$($item.ClipName).uasset"
            $ueDest = '/Game/Ashfield/Hurler/VideoExtracted'
            $envVars = @(
                "ASHFIELD_MOTION_DIR=$workDir",
                "ASHFIELD_MOTION_DEST=$ueDest",
                "ASHFIELD_SKELETON=/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton",
                "ASHFIELD_MOTION_VERIFY=1"
            )
            & $invokeUE -Script $importMotionPy -Project $stageUproj -Env $envVars -Engine $Engine
            if ($LASTEXITCODE -ne 0) { throw "UE 5.7 import/verification failed for A_$($item.ClipName)" }

            $uassetStagePath = Join-Path $stageDir "Content\Ashfield\Hurler\VideoExtracted\A_$($item.ClipName).uasset"
            if (-not (Test-Path -LiteralPath $uassetStagePath)) {
                throw "Expected verified UE asset missing on disk: $uassetStagePath"
            }

            if ($InstallToContent) {
                $contentDestDir = Join-Path $RepoRoot 'Content\Ashfield\Hurler\VideoExtracted'
                New-Item -ItemType Directory -Force $contentDestDir | Out-Null
                $uassetInstalledPath = Join-Path $contentDestDir "A_$($item.ClipName).uasset"
                Copy-Item -LiteralPath $uassetStagePath -Destination $uassetInstalledPath -Force
                Write-Host "[VideoMocap] Installed verified UE asset -> $uassetInstalledPath"
            }
        }

        # Optional Step 4: Composite Visual QA Contact Sheet
        if ($wantQA) {
            $sheetFull = Resolve-RepoPath $QASheet
            Build-QAContactSheet $venvPy $workDir $sheetFull $item.MultiPreview $item.ClipName
            $firstSheetDone = $true
        }

        $results += [pscustomobject]@{
            ClipName      = "A_$($item.ClipName)"
            Skill         = $item.Skill
            WorkDir       = $workDir
            FbxPath       = $fbxFile
            StageUAsset   = $uassetStagePath
            ContentUAsset = $uassetInstalledPath
        }
    }
}

Write-Host ""
Write-Host "[VideoMocap] COMPLETE: Converted $($results.Count) clip(s)."
foreach ($r in $results) {
    $dest = if ($r.ContentUAsset) { $r.ContentUAsset } elseif ($r.StageUAsset) { $r.StageUAsset } else { $r.FbxPath }
    Write-Host "  * $($r.ClipName) [$($r.Skill)] -> $dest"
}
