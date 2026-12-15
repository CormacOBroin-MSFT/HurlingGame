# Hurling Game: AAA Locomotion & Feel Implementation Plan

> **Status:** Phases 0–8 implemented and landed on `cormacobroin-msft-hurling-vertical-slice` (`a7ca324`) and merged into `main`. Camera & replay items 8.0.2, 8.0.3, 8.1, and 8.4 are superseded by [`Docs/PlaytestFixesPlan.md`](PlaytestFixesPlan.md) (Phase 1, completed in PR #2).

**Audience:** coding agent (GitHub Copilot) working in the `HurlingGame` UE5 repo.
**Goal:** Replace the hand-rolled motion matcher and 12 s CMU dataset with Unreal's production Motion Matching stack (Pose Search + Chooser + GASP data), fix the movement model, then layer hurling-specific capture and presentation on top. Everything is measured against one fixed **vertical slice** (defined in Phase 0).

---

## 0. Rules for the agent (read first, apply to every phase)

1. **One phase = one branch = one PR.** Branch names: `aaa/p0-baseline`, `aaa/p1-plugins`, etc. Don't start a phase until the previous phase's acceptance criteria pass.
2. **Never delete working code until its replacement reaches parity.** Put the old path behind a console variable and keep it for at least one phase:
   - `hurl.Anim.UseLegacyMM` (0 = Pose Search path, 1 = legacy `FHurlingMotionMatcher`). Default 0 once Phase 3 passes.
3. **Verify, don't assume.** Before you change anything that a previous report described (line numbers, speeds, turn rates), re-read the actual code and print the real values in the PR description. Earlier reports quoted figures like `560/770 cm/s`, `660–750°/s` and `1,477 frames`: confirm each one.
4. **Engine API names change between versions.** Target the engine version the project is on (check `HurlingGame.uproject` → `EngineAssociation`). If a class or node named here doesn't exist, find the equivalent in the matching GASP version and say what you substituted. **Don't use UAF (Unreal Animation Framework).** It's experimental. Stay on Anim Blueprints + Pose Search.
5. **Build and run after every sub-step.** Any compile error or new `Warning`/`Error` in the output log blocks the PR.
6. **Every PR must include:**
   - before/after numbers from the metrics in Phase 0
   - a 10 s capture of the vertical slice, as `.mp4` in `Saved/AAA_Captures/`, not committed
   - a list of files changed
7. **Units:** centimetres, cm/s, degrees, seconds. No imperial.

---

## Phase 0 — Baseline, test harness, metrics (do this before anything else)

Without a repeatable test, "feels better" can't be judged. Build that first.

### 0.1 Deterministic input replay
- Create `UHurlInputRecorder` (ActorComponent on the player controller):
  - Record: per-frame left-stick X/Y, right-stick X/Y, all button states, and `DeltaTime`, to `Saved/InputTapes/<name>.json`.
  - Playback: inject the recorded values into Enhanced Input in place of hardware input. Fix the frame rate at 60 fps during playback (`t.MaxFPS 60` plus fixed `DeltaTime`) so runs are comparable.
  - Console commands: `hurl.Tape.Record <name>`, `hurl.Tape.Stop`, `hurl.Tape.Play <name>`.
- Record these tapes in an empty training pitch (`/Game/Ashfield/Maps/TestPitch`, create it if missing: flat 145 m × 85 m pitch, no AI):
  1. `slice_solo`: from standing, accelerate to sprint, 45° cut left, 90° cut right, slow to jog, 180° turn, sprint, hard stop.
  2. `slice_strafe`: defensive shuffle left/right/back for 8 s with the hurley out front.
  3. `slice_flicks`: rapid stick flicks at 90° and 180° at jog and at sprint, 0.4 s apart.
  4. `slice_carry`: same as `slice_solo` but carrying the sliotar.

### 0.2 Metrics (print to screen with `hurl.Anim.Metrics 1`, and write a CSV per tape run to `Saved/AnimMetrics/`)
| Metric | How to compute | Target by end of Phase 4 |
|---|---|---|
| **Foot skate** | For `foot_l`/`foot_r`: when the foot is in contact (height above ground < 4 cm **and** world vertical speed < 10 cm/s), take the mean horizontal world speed of the foot bone | < 4 cm/s mean, < 15 cm/s p95 |
| **Pose pops** | Count frames where any of pelvis, hands or feet move > 8 cm between consecutive frames beyond what root motion explains | 0 per tape |
| **Input-to-motion latency** | Frames from a stick-direction change > 45° until capsule velocity direction has turned 50% of the delta | ≤ 6 frames at 60 fps (100 ms) for 90° cuts at jog |
| **Database hit quality** | Pose Search best cost per frame (Phase 3+); log mean and p95 | p95 trending down as data is added |
| **Anim thread cost** | `stat anim`: Pose Search + anim graph for 30 players | < 2.0 ms game thread equivalent at 30 players on target PC |

### 0.3 Record the baseline
- Run all four tapes on the current build. Save the CSVs and videos as `baseline_*`. Every later PR compares against these.

**Acceptance:** tapes replay identically twice in a row (capsule position diverges < 1 cm at the end of each tape), and baseline metrics are recorded.

---

## Phase 1 — Engine plugins and GASP import

### 1.1 Enable plugins in `HurlingGame.uproject`
- `PoseSearch` (Motion Matching)
- `Chooser`
- `AnimationWarping` (Orientation / Stride / Slope warping nodes)
- `MotionWarping`
- `ControlRig`, `IKRig`, `FullBodyIK`
- `AnimationLocomotionLibrary` (distance matching helpers)
- **Don't enable `Mover`** yet. Stay on `UCharacterMovementComponent` (Mover is experimental, and the CMC is fine for this game).
- Add the matching modules to `HurlingGame.Build.cs` `PublicDependencyModuleNames`: `"PoseSearch", "Chooser", "AnimGraphRuntime", "AnimationWarpingRuntime", "MotionWarping", "ControlRig", "IKRig"`.

### 1.2 Import GASP
- Migrate locomotion `AnimSequence`s, Pose Search Schema/Database assets, Chooser tables, Anim Blueprint, and trajectory-generation logic from GASP into `HurlingGame/Content/ThirdParty/GASP/`.
- Add `Content/ThirdParty/GASP/README.md` with version, download date, and Fab licence note.

**Acceptance:** project compiles, and GASP's sample mannequin runs correctly *inside HurlingGame* on `TestPitch` (`hurl.Debug.SpawnGASPRef`).

---

## Phase 2 — Skeleton & retargeting

- Diff `SK_AshfieldHurler_Skeleton` against the GASP mannequin skeleton; use compatible skeletons or IK retarget (`IKRig_GASPMannequin`, `IKRig_AshfieldHurler`, `RTG_GASP_to_Hurler`) into `Content/Ashfield/Anim/MM/GASP/` (`A_MM_GASP_*`), preserving root motion and foot-contact curves.
- Hurley sockets: `hurley_grip_r` on `hand_r`, `hurley_grip_l_target` at 35–45 % of shaft length from the bas.

---

## Phase 3 — Replace `FHurlingMotionMatcher` with Pose Search

- **Schema `PSS_Hurler_Locomotion`:** 30 Hz, trajectory past −0.4/−0.2 s and future +0.2/+0.4/+0.6/+0.8/+1.0 s, pose channel (`foot_l`, `foot_r`, `pelvis`, `hand_r` weight 0.3), heading at +0.4 s.
- **Databases:** `PSD_Idle`, `PSD_Starts`, `PSD_Loops`, `PSD_Pivots`, `PSD_Stops`, `PSD_DefensiveShuffle`, plus `PSD_Hurling_*` (`_Solo`, `_ReadyRun`, `_SideStep`, `_Hook`, `_Shoulder`).
- **Chooser `CHT_Locomotion`:** selects databases from `MovementState`, `Context`, `Speed`, `StickDeltaAngle`.
- **Anim Blueprint `ABP_Hurler_MM`:** Motion Matching (`Play Rate` 0.85–1.25) → Inertialization → Steering → Orientation Warping → Stride Warping → Upper-body hurley layer (Phase 5) → Foot Placement.
- **Trajectory:** predict from input direction × max speed using CMC accel/braking (leads cuts before capsule turns).

---

## Phase 4 — Movement model (responsiveness vs. realism)

- Capsule leads, animation follows (`UHurlMovementTuning` DataAsset): `560 cm/s` run, `770 cm/s` sprint (1.2 s ramp), speed-keyed `MaxAcceleration` (`2400→1600 cm/s²`), `BrakingDecelerationWalking` (`1800 cm/s²`), speed-keyed `RotationRate.Yaw` (`720°/s → 360°/s → 220°/s`), plant-and-push cuts (`> 60°` at `> 350 cm/s`, `0.12–0.20 s` commit, `0.15 s` stick-flick buffer), additive acceleration spine lean (`±10°`), and removal of baked retarget-time clamps.

---

## Phase 5 — Upper body: hurley carry system

- `Layered Blend Per Bone` from `spine_01` (mesh-space additive) with `EHurleyCarry` states: `OneHandRun`, `SprintPump`, `TwoHandReady`, `BallCarry`, `Solo`, `DefendHook`, inertialized (0.2 s), left-hand two-bone IK to `hurley_grip_l_target`, right-hand FK on `hurley_grip_r`, and thigh collision push-out.

---

## Phase 6 — Hurling-specific capture

- Multi-camera markerless or inertial suit (`≥ 60 fps`, real hurley) across 12 shot categories (solo run, two-handed ready run, off-ball sprint, side-step, dummy/feint, hard stop, 180° turn, defensive jockey, hook from behind, shoulder-to-shoulder, jab/roll lift, idle/scan; plus strike-off-the-solo per Playtest Fixes Phase 3).
- Ingest pipeline (`Tools/IngestCapture.py`) extracting root motion, generating foot-contact curves, validating clips, and populating `PSD_Hurling_*`.

---

## Phase 7 — Archetype movement signatures

- `UHurlArchetypeAnimProfile` DataAsset for subtle per-archetype stride, spine lean, shoulder sway, arm swing, and pelvis crouch offsets, plus optional per-archetype Chooser columns.

---

## Phase 8 — Presentation

- **8.1 Broadcast camera & 8.4 Replays:** superseded by [`Docs/PlaytestFixesPlan.md`](PlaytestFixesPlan.md) Phase 1 (`UHurlCameraTuning`, `AHurlPlayerCameraManager`, 60 Hz interpolated `UHurlingReplaySubsystem`).
- **8.2 Lighting & pitch:** Lumen GI + VSM, summer afternoon & floodlit evening presets, fixed manual exposure, mowing stripes, wear around goalmouth/20 m, 4K Megascans turf & 3D grass detail.
- **8.3 Audio:** dynamic crowd bed + score swells, ash-on-ash clash, layered hand-pass / ground / air strikes, speed-varied boot impacts, sprint breathing.

---

## Definition of done for the vertical slice

One continuous 10 s sequence (`slice_carry`):
> A player rises the sliotar at a jog, soloes into a sprint, side-steps a defender with a visible plant and push-off, and strikes over the bar. Broadcast camera, floodlit preset, full audio.

All metric targets met, zero visible foot sliding / hurley clipping / upper-body freeze.
