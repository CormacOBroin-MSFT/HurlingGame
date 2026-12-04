# Ashfield runtime animation

The hurlers are skeletal meshes animated entirely from C++: there is no animation blueprint. `AHurlingPlayer` (gameplay) feeds a small struct to `UHurlerAnimInstance`, whose proxy samples the imported clips and builds the pose.

## Pieces

| File | Role |
|---|---|
| `Source/HurlingGame/HurlerAnim.h/.cpp` | `EHurlerClip` (the clip list), `FHurlerPoseInput`, `UHurlerAnimInstance` (loads `/Game/Ashfield/Hurler/Animation/A_<Name>`, gait rates) and `FHurlerAnimProxy` (the evaluator, `Evaluate` override, runs on animation threads). |
| `Source/HurlingGame/HurlerMotionTable.h/.cpp/.inl` | Event times, strike contact points and loop speeds authored with the clips. `Tools/GenerateHurlerMotionTable.py --manifest <manifest.json>` regenerates the `.inl`. |
| `Source/HurlingGame/HurlingPlayer.cpp` | Maps gameplay state to clips (`ChooseAction`, `StrikeClipTime`, `UpdateAnimation`) and drives the carried sliotar from the hand socket (`CarryPosition`). |
| `Source/HurlingGame/HurlingCapture.h/.cpp` | Headless scripted scenarios with viewport stills (see below). |

## How a pose is built each frame

1. **Locomotion.** Speed selects two adjacent loops from idle (0), walk (150), jog (320), run (560), sprint (770 cm/s) and blends them with a **shared phase** (frame 0 of every loop is the left heel contact, the right at 0.5). The game advances the phase at `speed / (loop speed x loop duration)` cycles per second, which keeps the feet from sliding for any speed. A `Free` set (left arm swings) and a `Carry` set (sliotar in the left hand) cross-fade, and a defensive `Guard` set (idle plus forward, back, left, right shuffles weighted by the velocity in the character frame) cross-fades over both. Missing clips fall back through `ResolveClip` (carry to free, run strike to standing strike, and so on) so a partial set still animates.
2. **Action overlay.** `ChooseAction` picks at most one action clip by priority: keeper save, contest (poke, shoulder, nudge), strike (charge or swing), solo, scoop, hit reaction. The overlay blends over locomotion with per-bone weights: the upper body (`spine_01` and everything below it in the hierarchy) always follows the action, while the pelvis and legs follow it by `ActionLower`, which is 1 when the player is planted and 0 when running.
3. **Strike timing.** While B is held the charge scrubs the clip from frame 0 to its `windup_peak`. On release, gameplay time (`StrikeAge`, contact at 0.17) is mapped piecewise onto the authored events `contact`, `follow_peak` and `end`, so the sweet spot of the hurley is at the clip's contact point at the moment gameplay launches the sliotar. During the toss the ball travels from the hand to that contact point (`CarryPosition`).
4. **Procedural layer.** A lean (forward from acceleration, sideways from turn rate) spread over `spine_01..03`, and a head look that turns `neck` and `head` toward the sliotar (or ahead) within a 75 degree cone. Both are component-space rotations about each bone's own joint, applied after the blend.

The carried sliotar follows the `ball_carry_l` socket. `USkeletalMeshComponent::RegisterOnBoneTransformsFinalizedDelegate` snaps it to the freshly evaluated hand, so it never lags a frame behind.

## Adding or changing a clip

1. Author it with `Tools/BuildHurlerMotion.py` (see `Docs/AshfieldMotion.md`) and import it with `Tools/ImportHurlerMotion.py`.
2. If it is a new gameplay clip, add an `X(Id, "Name")` entry to `ASHFIELD_HURLER_CLIPS` in `HurlerAnim.h` and use it from `ChooseAction`.
3. Regenerate the motion table from the new manifest and rebuild.

## Headless stills and scenarios

`Tools/Capture-Ashfield.ps1` runs a staging copy of the game with the real renderer but no window and saves viewport stills, so visual checks never depend on the desktop:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Stage-Ashfield.ps1 -Sync -Build -Test
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Capture-Ashfield.ps1 -Scenario point -Times '2.7|3.5|4.1'
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Capture-Ashfield.ps1 -Scenario goal -Times '2.0|2.8|3.4'
```

`Stage-Ashfield.ps1` mirrors Source, Config and Content into `Saved/StageMain`, builds `HurlingGameEditor` there (so the editor open on the real project is never touched; `-NoHotReloadFromIDE` stops its Live Coding session from blocking the build) and runs the `Hurling.Practice` automation tests headless. Capture scenarios inject controller input through `HurlingCapture` and save stills to `Saved/StageMain/Saved/Shots`. Use `point` for a high shot from the 45, `goal` for a low shot from the practice mark, and `touchline` to check clearance above the near terrace. Keep stills at least 0.3 s apart. To compare a different lens without changing project settings, add `-Look 'BroadcastFov=32;BroadcastDistance=3900'` to the capture command.
