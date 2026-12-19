# Ashfield runtime animation

The hurlers are skeletal meshes animated entirely from C++: there is no animation blueprint. `AHurlingPlayer` (gameplay) feeds a small struct to `UHurlerAnimInstance`, whose proxy samples the imported clips and builds the pose.

## Pieces

| File | Role |
|---|---|
| `Source/HurlingGame/HurlerAnim.h/.cpp` | `EHurlerClip` (the clip list), `FHurlerPoseInput`, `UHurlerAnimInstance` (loads `/Game/Ashfield/Hurler/Animation/A_<Name>`, gait rates) and `FHurlerAnimProxy` (the evaluator, `Evaluate` override, runs on animation threads). |
| `Source/HurlingGame/HurlerMotionTable.h/.cpp/.inl` | Event times, strike toss and contact points, forward travel and loop speeds authored with the clips. `Tools/GenerateHurlerMotionTable.py --manifest <manifest.json>` regenerates the `.inl`. |
| `Source/HurlingGame/HurlAnimDriverComponent.cpp` | Maps gameplay state to clips (`ChooseAction`, `UpdateAnimation`) on the game thread and hands the pose input to the anim instance. |
| `Source/HurlingGame/HurlBallCarryComponent.cpp` | Drives the carried sliotar from the hand socket (`CarryPosition`) and the cosmetic snap (`SnapBallToHand`). |
| `Source/HurlingGame/HurlStrikeComponent.cpp` | Strike clip time (`StrikeClipTime`). |
| `Source/HurlingGame/HurlingCapture.h/.cpp` | Headless scripted scenarios with viewport stills (see below). |

## How a pose is built each frame

1. **Locomotion.** Speed selects two adjacent loops from idle (0), walk (150), jog (320), run (560), sprint (770 cm/s) and blends them with a **shared phase** (frame 0 of every loop is the left heel contact, the right at 0.5). The game advances the phase at `speed / (loop speed x loop duration)` cycles per second, which keeps the feet from sliding for any speed. A `Free` set (left arm swings) and a `Carry` set (sliotar in the left hand) cross-fade, and a defensive `Guard` set (idle plus forward, back, left, right shuffles weighted by the velocity in the character frame) cross-fades over both. Missing clips fall back through `ResolveClip` (carry to free, run strike to standing strike, and so on) so a partial set still animates.
2. **Action overlay.** `ChooseAction` picks at most one action clip by priority: keeper save, contest (poke, shoulder, nudge), strike (charge or swing), solo, scoop, hit reaction. The upper body (`spine_01` and its descendants) follows the action. `ActionLower` controls how much of the pelvis and legs it takes over. A charging hurler keeps their normal stride; a committed hurley strike takes over the whole body through the plant.
3. **Strike timing and travel.** Holding B shows only the start of the wind-up. Releasing it commits to the load step, toss and per-clip `contact`. The assets are in-place; CharacterMovement sweeps the capsule along the same authored forward curve that was subtracted from the boots in Blender. This lets the hips travel over a fixed support foot. After release from the palm, the toss follows a gravity arc to the contact point, accounting for the distance the hurler travels under it. At impact the pose is sampled at `contact`; the bone-finalized callback launches the sliotar from the evaluated bas socket, not the previous frame. Normal movement resumes at the exit step.

4. **Procedural layer.** A lean (forward from acceleration, sideways from turn rate) spread over `spine_01..03`, and a head look that turns `neck` and `head` toward the sliotar (or ahead) within a 75 degree cone. Both are component-space rotations about each bone's own joint, applied after the blend.

## How a hurler strikes from the hand

The [GAA striking card](https://learning.gaa.ie/sites/default/files/2024-10/7.%20Hurling_Striking%20from%20the%20Hand.pdf) starts with a short toss from the cupped hand, with eyes on the sliotar. In [the lock grip](https://learning.gaa.ie/sites/default/files/Coach/Files/Grip%20and%20swing-skillcard_final.pdf), a right-handed player seats the right hand at the butt end of the handle; the left hand closes beside it, toward the bas. Ashfield keeps that full-length grip through the strike and follow-through. The scoop, solo, and hand pass retain their own grips.

The supplied stills show the loaded pose: both hands are beside the striking shoulder, the elbows remain bent, the bas is up and outside, and the head turns toward the ball independently of the chest. They do not all show contact. In Ashfield, the lead boot takes the load, the hips start to open, then the shoulders and hands bring the bas around and down into the ball **outside the front of the hip**, rather than straight down from in front of the face. The hands continue across and the rear leg steps through. The lower goal drive changes the height and lean, not the basic swing direction.

**What looks like a skip on the run is a change of cadence.** In our right-dominant clips the right boot checks the last stride under the runner, then the left boot reaches into the plant. The hips lower and move across the plant; the right boot then steps out into running rhythm. There is no added jump or repeated skip. From standing, the rear foot is already set. The GAA teaches striking off both sides; the current rig uses one side.

| In-game action | Footwork and swing |
| --- | --- |
| **Point attempt** | A longer lead step and fuller turn. The hurler comes through taller, with the blade face giving the ball lift. |
| **Goal attempt** | A shorter, wider brace with more knee and hip bend. The bas meets the ball lower; the chest stays over the strike for the drive. |
| **Long hurley pass** | A quick, shallow check and short swing. Less coil and a quicker step out let the hurler pass and keep moving. |
| **Clearance** | A longer loading step, bigger turn and full follow-through. It takes more of the approach stride than a pass. |
| **Short hand pass** | A distinct [one-handed release and strike](https://learning.gaa.ie/sites/default/files/Coach/Files/Hand%20Pass-skillcard_09_aw.pdf). The other hand keeps the hurley; the pass uses the evaluated palm and does not borrow the hurley strike's brace. |

All four from-hand hurley actions have standing and running clips. Placed sideline cuts, frees, 65s and penalties use a separate two-handed ground strike with the player aligned to the mark and the ball stationary until the bas reaches it. First-time aerial strikes and the opposite-side swing are not separate controls.

The solo clip is an upper-body action over the current gait. It stays at its `balance` marker while RB is held, with the sliotar centred above the flat face of the bas. Releasing RB or pressing B resumes the clip to `catch`; the ball stays out of the hand for the match's carry rules from `release` to `catch`. A shot charged or released during the solo yields to the catch pose before its wind-up takes over.

The strict Blender bake checks both hands against the handle (including the butt cap), wrist bend, arm and shaft continuity, the shaft against a helmet envelope, both forearms and the shaft against a torso envelope, and boot drift through the plant. Use side and facing views as well: passing those checks is not a substitute for reviewing the full motion.

The carried sliotar follows the `ball_carry_l` socket. `USkeletalMeshComponent::RegisterOnBoneTransformsFinalizedDelegate` snaps it to the freshly evaluated hand, so it never lags a frame behind. The snap is cosmetic: the strike, pop-up and hand-pass release run at the end of `AHurlingPlayer::Tick`, which launches the ball from the clip's contact point (`UHurlMetaHumanRigComponent::GetStrikeContactLocal` on the MetaHuman rig, `HurlerMotion::ContactPoint` on the legacy mesh, or the mark for a ground set piece), so the launch never depends on skeletal evaluation. The MetaHuman table is measured from the retargeted pose at release at 60 Hz: the hurley clips' `contact` without a skill overlay, and the carry hand for the base hand pass and each hand-pass overlay (which is still in its wind-up when the base clip makes contact). Hurley-strike skill overlays (weak-side, pressured and directional strikes) have their own rows, standing and running: while the strike is pending, the overlay's age follows the strike clip's progress from entry to contact, so the overlay's own `contact` lands on the release frame whatever the toss window or shot power, and its bas is measured there. While the strike is pending the pelvis also takes the overlay's rotation (`UHurlStrikeTuning::StrikeOverlayPelvisRotationWeight`, easing back over `StrikeOverlayPelvisReleaseBlendSec` after the release) and the archetype arm and shoulder sway fades out under any skill overlay, so a running strike's contact pose no longer depends on the gait phase; the legs keep the run. Re-measure the table if a strike clip, a skill overlay, the retarget or the hurley mesh changes; `HurlingGame.RF.StrikeContact.Overlays` logs every case in the table's form.

The match referee (`AHurlingSidelineCast`) runs the same C++ proxy on `SK_AshfieldHurler` with no pawn: the cast feeds its speed, gait and idle phases (`GaitRate`, as the hurlers do) and a ball look target in the body's component space, and sets `FHurlerPoseInput::bDisableOffBallCarry` so the right arm swings free instead of carrying a hurley. The hurley, helmet, cage and number sections are hidden and the kit is tinted black. It runs facing its travel and turns to the ball below walking pace. Replay frames record that locomotion so replayed legs match the recorded frame. If the mesh is missing, it falls back to the static crowd figure from `sideline_cast.json`.

## Adding or changing a clip

1. Open `Art/AshfieldHurlerRig.blend` in Blender and run `Tools/BuildHurlerMotion.py` with `--out <staging-directory> --strict`. Import with `Tools/ImportHurlerMotion.py` against a disposable Unreal project.
2. If it is a new gameplay clip, add an `X(Id, "Name")` entry to `ASHFIELD_HURLER_CLIPS` in `HurlerAnim.h` and use it from `ChooseAction`.
3. Regenerate the motion table from the new manifest and rebuild.

The hero model is generated by `Tools/BuildHurlerKit.py` with the original rig loaded. Bake the cloth, ash, leather and skin maps with `Tools/BuildHurlerSurfaces.py --out <texture-directory>` (NumPy and Pillow). Import with `Tools/ImportHurlerKit.py`; set `ASHFIELD_KIT_DIR` and `ASHFIELD_HURLER_SURFACES` to the generated folders. The runtime binds `Surfaces/MI_Hurler_<Slot>` by the imported slot name, with `M_HurlerNumbers` for the masked digits. `M_HurlerJersey` projects the crest and seams in the skinned mesh's rest space so they move with the cloth.

The match venue uses `Tools/BuildStadiumSources.py`, `Tools/BuildStadiumTextures.py`, `Tools/BuildStadium.py --phase 3`, then `Tools/ImportStadium.py`. It provides the spectator row layout. `Tools/BuildCrowd.py --phase textures` and `--phase spectators` generate the shared atlas and meshes; `Tools/ImportCrowd.py` imports them from `ASHFIELD_CROWD_BUILD`. Unreal reads both authored JSON layouts from `Content/Ashfield/Data`.

## Headless stills and scenarios

`Tools/Capture-Ashfield.ps1` runs a staging copy of the game with the real renderer but no window and saves viewport stills, so visual checks never depend on the desktop:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Stage-Ashfield.ps1 -Sync -Build -Test
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Stage-Ashfield.ps1 -Stage Saved\StageMatch -Sync -Build -Test -Filter Hurling.Match -MatchHalfSeconds 15
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Capture-Ashfield.ps1 -Scenario point -Times '2.7|3.5|4.1'
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Capture-Ashfield.ps1 -Scenario goal -Times '2.0|2.8|3.4'
```

`Stage-Ashfield.ps1` mirrors Source, Config and Content into a staging directory and builds `HurlingGameEditor` there without touching the live editor project. By default it runs `Hurling.Practice`; run `Hurling.Match` with short halves to exercise scoring at both ends, restarts, player switching, passing and halftime. Use `point-run`, `goal-run`, `pass-run` or `clear-run` for an approach and strike at 1.25 s. For frame comparisons use `-ExtraArgs @('-UseFixedTimeStep','-FPS=60')` so a slow render does not jump over the plant or impact. Pass the same `-Stage` to the capture wrapper if using a non-default directory.
