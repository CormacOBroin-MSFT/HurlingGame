# Ashfield Video-to-Hurling-Mocap Pipeline Guide

Convert any local 60/120 fps smartphone recording, club tactical match clip (Veo/Hudl), or licensed hurling coaching video (`.mp4`, `.mov`, `.webm`, `.mkv`, `.avi`) — or external `.bvh` mocap export — into a verified, foot-locked, hurley-gripped Unreal Engine 5.7 `.uasset` animation on `SK_AshfieldHurler_Skeleton` in **one command**.

> **Local-File Scope & Commercial Safety:** This pipeline operates **strictly on user-supplied local video files** (such as your own smartphone recordings, club Veo/Hudl tactical footage, or licensed coaching clips) and **does not bundle or perform any YouTube or web scraping/downloading**. Every runtime component uses permissive commercial-safe licenses: **Apache-2.0** MediaPipe Pose Landmarker Heavy & EfficientDet-Lite2, **Apache-2.0** OpenCV, and **BSD** SciPy/NumPy.

---

## 1. Quick Start (One Command)

Everything runs inside an isolated Python virtual environment at `Saved\VideoMocap\venv` (bootstrapped automatically on first run — never touches system Python or Git). Models auto-download once to `Saved\VideoMocap\models\`.

### Single-player smartphone / coaching clip
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Convert-VideoToHurlingAnim.ps1 `
    -Video path\to\my_strike.mp4 `
    -Name Skill_MyStrike `
    -Skill strike
```

### Install verified `.uasset` directly into `Content\Ashfield\Hurler\VideoExtracted\`
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Convert-VideoToHurlingAnim.ps1 `
    -Video path\to\my_strike.mp4 `
    -Name Skill_MyStrike `
    -Skill strike `
    -InstallToContent
```
*(Imports & verifies `< 0.10 cm` UE 5.7 bone parity in an isolated staging project first, then copies the verified `A_Skill_MyStrike.uasset` to `Content\Ashfield\Hurler\VideoExtracted\`, so it is safe even while the Unreal Editor is open.)*

### Multi-player match / long tactical video (auto-cut & isolate single player!)
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Convert-VideoToHurlingAnim.ps1 `
    -Video path\to\club_match_veo.mp4 `
    -Name Match_Strike `
    -Skill strike `
    -AutoIsolate `
    -MaxClips 3 `
    -QASheet Saved\VideoMocap\Output\Match_Strike_qa.png
```

### Batch-convert a folder of clips
Drop clips into `Saved\VideoMocap\Inbox\` (prefix filenames like `strike_sideline.mp4`, `high_catch_drill.mp4`, `jab_lift_01.mp4` to auto-select `-Skill`):
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Convert-VideoToHurlingAnim.ps1 `
    -InboxDir Saved\VideoMocap\Inbox `
    -InstallToContent
```

---

## 2. How to Film Great Smartphone Clips (Best Quality Tips)

Monocular 3D pose estimation works best when the camera gives MediaPipe Pose Landmarker Heavy clear sightlines of the hips, knees, boots, shoulders, and elbows:

| Setting | Recommended | Why |
|---|---|---|
| **Frame rate** | **60 fps** (or **120 fps** slo-mo) | Eliminates motion blur during fast hurling strikes & wrist snaps. |
| **Camera distance** | **4 to 7 metres** | Keeps full athlete from helmet crown to boot studs inside frame with 15–20% margin for jumps & follow-through. |
| **Camera angle** | **3/4 front-side angle** (30°–55° off front) | Gives clean 3D depth separation for both arms, knee bend, hip coil, and strike swing plane. Avoid dead-on 90° profile where the far limb hides behind the near limb. |
| **Camera stability** | Tripod or steady chest-height handheld | Smooth panning is fine (kinematic odometry recovers running speed); avoid rapid zoom changes. |
| **Lighting & shutter** | Bright outdoor daylight / pitch floodlights | Fast auto-shutter keeps limbs crisp. Avoid shooting directly into low sunset glare. |
| **Clothing contrast** | Fitted jersey/shorts contrasting with grass & backdrop | High contrast between boots, socks, shorts, jersey, and pitch helps ankle/knee/hip landmark precision. |
| **Trimming** | Use `-Start` / `-End` (seconds) | Isolates the clean 1.0–3.0 s skill window if the clip has idle walk-up before or after. |

---

## 3. Pipeline Architecture (4 Stages)

### Stage 0 (Optional `-AutoIsolate`): `Tools\AutoClipSinglePlayer.py`
For long or multi-player match clips (Veo/Hudl tactical angles, training drills with teammates crossing frame, or multi-angle compilations):
1. **Shot-boundary / camera-cut detection:** Computes consecutive HSV histogram Bhattacharyya distance + mean luma delta (`--cut-hist-thresh`, `--cut-luma-thresh`). Hard-resets all tracker IDs at every camera cut so tracklets never cross a broadcast cut.
2. **Multi-person detection & tracking:** Runs **Apache-2.0 MediaPipe ObjectDetector (EfficientDet-Lite2, COCO `person`)** + optimal Hungarian IoU/velocity tracking across every shot.
3. **Occlusion & framing rejection:** Rejects frames/tracklets where:
   - bounding box overlaps another player (`IoU > 0.22`),
   - subject is too distant/tiny (`height < 12%` of frame height), or
   - head/boots are clipped by the frame border.
4. **Action-window auto-clipping & gimbal crop stabilization:** Computes box-centered internal kinesthetic motion energy (invariant to camera pan) to pick the active striking/catching athlete over idle bystanders, then exports a jitter-free zero-phase EMA stabilized square/4:5 crop (`margin = 1.45×` box height) as `clip_001_trackXX.mp4` + `clips_manifest.json`.

### Stage 1: `Tools\ExtractVideoPose3D.py`
- Runs **Apache-2.0 MediaPipe Pose Landmarker Heavy** (`Saved\VideoMocap\models\pose_landmarker_heavy.task`) in `VIDEO` mode with automatic `IMAGE`-mode recovery on fast motion frames.
- Recovers **3D world landmarks** (`pose_world_landmarks`) + **2D camera-plane metric root displacement** (preserving jump height during aerial catches) + **stance-foot kinematic odometry** (recovering running speed even during camera pans).
- Applies a **zero-phase One-Euro adaptive temporal filter** (`--smooth-cutoff`, default `1.8 Hz`; `--smooth-beta`, default `0.08`) followed by **Savitzky-Golay cubic smoothing** (`--savgol-window 7`) — wiping out monocular jitter on planted feet while preserving peak strike velocity without phase lag.
- Estimates ground-plane tilt, aligns the athlete into canonical Ashfield Blender space (`+X` left, `-Y` forward, `+Z` up, centimetres), detects per-foot stance intervals, locks stance floor contact, resamples to exact **60.0 Hz**, and emits `pose3d.json` + visual verification strip `pose_overlay.png`.

### Stage 2: `Tools\RetargetVideoPoseToHurler.py` (Blender 4.5.17)
- Loads `Art\AshfieldHurlerRig.blend` (`SK_AshfieldHurler_Skeleton`, 59 contract deform bones).
- Scales source kinematics anatomically by leg length (`thigh + calf`), drives pelvis/spine/neck/head orientations and two-bone analytic leg IK directly from the video, and runs an iterative **boot-sole zero-floor-penetration guard** guaranteeing `sole_min_z_cm >= 0.0` on every frame.
- Applies Ashfield's **Hybrid Body-Video + Analytic-Hurley-IK Solver** (`--skill`):

| `--skill` | What the Video Drives | What Ashfield Analytic IK Refines |
|---|---|---|
| `strike` / `strike_left` | Real footwork, step-in, hip/shoulder coil & peak angular velocity swing timing | Slides right fist cleanly to butt (`3.5–6.5 cm` overhang, target `5.0 cm`), locks left guide hand `~10 cm` toward bas through the detected swing window, optimizes continuous ergonomic wrist roll, prevents torso/helmet clipping. |
| `hand_pass` | Full stride, torso turn, and real left-hand peak velocity arc | Stabilizes right-hand hurley carry clear of turf/legs; snaps open flat left palm perpendicular to hand-pass strike velocity at peak frame. |
| `catch` / `high_catch` | Real takeoff, vertical jump height, leg tuck, and overhead reach | Keeps hurley low and safe in right hand; snaps left hand open toward apex and cushions into cupped carry on descent. |
| `jab_lift` | Deep torso crouch, knee bend, and rise timing | Guides hurley bas smoothly down near turf (`9–12 cm`, never below floor) to scoop, then flicks upward toward waiting cupped left hand. |
| `solo` | Real lower-body running stride & hip cadence | Holds hurley flat out front (`bas` facing `+Z`) with rhythmic tap-bounce synchronized to stride. |
| `free_run` / `tackle` / `hook` | Full-body locomotion, lean, and upper-body drive | Stabilized athletic hurley carry (`hook`/`tackle` track full video right-arm thrust & reach with ground/torso clearance). |

- Verifies Blender pose fidelity (`< 0.05 cm`), exports `A_<ClipName>.fbx`, `video_manifest.json`, and `video_reference.json` (16-bone UE parity checkpoints).

### Stage 3: Unreal Engine 5.7 Headless Import & Parity Gate
- Runs `Tools\Invoke-UnrealPython.ps1` -> `Tools\ImportHurlerMotion.py` against an isolated UE 5.7 staging project.
- Imports `A_<ClipName>.uasset` bound to `/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton` with sync markers on the `Events` track, root motion off, and exact 60 fps duration.
- Verifies **Blender-to-Unreal bone parity `< 0.10 cm`** across all 16 reference bones and checkpoints before succeeding.

---

## 4. Plugging In External Pro Mocap (Rokoko Vision, Move.ai, GVHMR `.bvh`)

If you already have multi-camera or AI-refined `.bvh` captures from **Rokoko Vision**, **Move.ai**, **GVHMR**, **Mixamo**, or **CMU Mocap**, feed the `.bvh` directly into the exact same command (backend auto-detects `.bvh`, or force `-Backend bvh`):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Convert-VideoToHurlingAnim.ps1 `
    -Video path\to\rokoko_strike.bvh `
    -Name Pro_Strike `
    -Skill strike `
    -InstallToContent
```

`ExtractVideoPose3D.py` automatically maps standard BVH joint names (`Hips`, `LeftUpLeg`/`LeftHip`, `Spine1`/`Chest`, etc.), detects `+Y` vs `+Z` up axes, normalizes scale to Ashfield leg length, and hands the exact same 60 Hz `pose3d.json` to `RetargetVideoPoseToHurler.py` so your BVH still gets Ashfield's hurley grip locking, boot floor clearance, and UE 5.7 parity verification.

---

## 5. Useful Flags & Tuning

- `-Start 1.2 -End 2.8`: Trim to a specific action window (seconds).
- `-Mirror`: Mirror left/right kinematics (great for turning a left-sided strike video into a right-sided strike, or vice versa).
- `-Loop`: Apply smooth cyclic loop closure (for steady runs / solos).
- `-SmoothCutoff 1.2`: Lower value (`1.0–1.4 Hz`) = extra smoothing for noisy handheld footage; higher value (`2.2–3.0 Hz`) = extra crispness for 120 fps tripod footage.
- `-Stage Saved\MyStage`: Use a custom isolated UE staging project directory.
- `-QASheet path\to\qa.png`: Generates a side-by-side contact sheet comparing multi-player crop -> isolated clip -> MediaPipe 3D skeleton overlay -> retargeted Ashfield hurler.
- `-SkipUEImport`: Fast iteration mode (produces `pose3d.json`, `pose_overlay.png`, and `A_<Name>.fbx` without launching UnrealEditor-Cmd).

---

## 6. Verification & Troubleshooting

Check `<OutDir>\<ClipName>\video_manifest.json` after any conversion:
- **`pose_diagnostics.detection_rate`**: Target `>= 0.90` (90%+ of video frames detected). If lower, ensure full body is visible and unobstructed or run with `-AutoIsolate`.
- **`pose_diagnostics.mean_visibility`**: Target `>= 0.70`. Low scores usually mean extreme backlighting or heavy motion blur; shoot at 60/120 fps outdoors.
- **`qa.sole_min_z_cm`**: Always `>= 0.0 cm` (zero turf penetration).
- **`qa.butt_to_right_fist_cm`** (for `strike`/`strike_left`): Locked inside `[3.5, 6.5] cm` (`5.0 cm` target) during the swing window.
- **`qa.locked_grip_handle_err_cm`** (for `strike`/`strike_left`): Distance from left guide fist to handle target (`10 cm` toward bas from right fist); verify `< 1.0 cm`.
- **UE 5.7 Bone Parity**: Logged during Step 3 (`max pose error < 0.10 cm`).
