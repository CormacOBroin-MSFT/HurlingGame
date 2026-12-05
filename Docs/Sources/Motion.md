# Motion capture locomotion: sources, licences and retargeting

All human locomotion clips under `Content/Ashfield/Hurler/Locomotion/A_Mocap_*` are retargeted from verified public
optical motion-capture recordings in the **Carnegie Mellon University (CMU) Graphics Lab Motion Capture Database**,
fetched deterministically by `Tools/FetchAndRetargetMocap.py` from the MotionBuilder-friendly BVH conversion mirror
[`una-dinosauria/cmu-mocap`](https://github.com/una-dinosauria/cmu-mocap) pinned to commit
`09a07f54f3bbb58797325f009282d0b2048a2871`. Raw BVH downloads live in `Saved/Fleet/W1A_Mocap/bvh` and are never
committed.

Epic's Game Animation Sample was checked in the local Epic Vault (`C:\ProgramData\Epic\EpicGamesLauncher\VaultCache`)
and was not present locally; no ripped, proprietary, or login-walled motion data is used.

## Source licence and attribution

* **Original dataset**: Carnegie Mellon University Graphics Lab Motion Capture Database (`http://mocap.cs.cmu.edu`).
  * Usage rights (verbatim from `mocap.cs.cmu.edu` and `READMEFIRST.txt`): *"Use this data! This data is free for use
    in research and commercial projects worldwide."*
  * Acknowledgment: *"The data used in this project was obtained from mocap.cs.cmu.edu. The database was created with
    funding from NSF EIA-0196217."*
* **BVH conversion**: 2010 MotionBuilder-friendly BVH release by Bruce Hahne (`www.cgspeed.com`), mirrored at
  `https://github.com/una-dinosauria/cmu-mocap` (`READMEFIRST.txt` v1.1, June 26, 2010).
  * Usage rights (verbatim from `READMEFIRST.txt`): *"CMU places no restrictions on the use of the original dataset,
    and I (Bruce) place no additional restrictions on the use of this particular BVH conversion."*

## Downloaded sources (pinned commit `09a07f54f3bbb58797325f009282d0b2048a2871`)

<!-- BEGIN LEDGER -->
| CMU Take | Description | Source URL | Bytes | SHA-256 | Licence | Used for |
|---|---|---|---:|---|---|---|
| `82_08` | Stand still; casual walk forward (standing segment, frames 120–360 @ 120 Hz) | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/082/82_08.bvh | 1,276,110 | `5f3e7cbbd18456914f94f1e87d2da8515361e325467f86e06b0011ba201045de` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Mocap_Idle` |
| `07_01` | Walk (L-to-L stride, frames 54–185 @ 120 Hz) | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/007/07_01.bvh | 241,649 | `f8d82ea6ed1aab0cb7d9ee680f476b65471e2322e1da84add8a8527a2cb0b9a2` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Mocap_Walk` |
| `35_18` | Run/jog (L-to-L stride, frames 23–115 @ 120 Hz) | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/035/35_18.bvh | 135,908 | `e0a8b366b4cf33b6b97668541f5c8c6bbcaa9a99e14472e195c0939611737989` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Mocap_Jog` |
| `16_45` | Fast steady run (R-to-R frames 7–91 @ 120 Hz, phase-shifted to L-contact @ frame 49) | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/016/16_45.bvh | 105,946 | `6c179f799f3b2f766ce41cf962caaae08d9342ce73fc32fbc15648bf6589e872` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Mocap_Run` |
| `127_08` | High-speed sprint (3.17 m stride, frames 39–115 @ 120 Hz, phase-shifted to L-contact @ frame 76) | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/127/127_08.bvh | 110,711 | `d8ccef37dc249cb59375a00fa0fa1d148bb980a9f51209d56d053b85d06f62d0` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Mocap_Sprint` |
| `16_51` | Run, 90-degree left turn (frames 12–162 @ 120 Hz, +80.6° cut) | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/016/16_51.bvh | 138,640 | `e4148e953e377708efa28fc1df59c0693e9a6e7f1f298eb17eb571ec16fe25be` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Mocap_TurnLeft` |
| `16_43` | Run/jog, 90-degree right turn (frames 24–186 @ 120 Hz, -82.2° cut) | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/016/16_43.bvh | 163,312 | `dd4efb8fe3df03f5a8b76a4d7b78e1f6ddc017dabe63c18d879032450b171fae` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Mocap_TurnRight` |
| `16_57` | Run/jog, sudden stop (frames 10–230 @ 120 Hz, 326 → 16 cm/s over 285.5 cm) | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/016/16_57.bvh | 205,120 | `b400e99a6acc63ccf04434a678c82673ad58f93f87bdaac87303c2dc2f775afc` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Mocap_Stop` |
<!-- END LEDGER -->

## Retargeting transformation (`Tools/FetchAndRetargetMocap.py`)

Executed headless in Blender 4.5.17 against `Art/AshfieldHurlerRig.blend` (59-bone `SK_AshfieldHurler_Skeleton`,
centimetres, Blender `-Y` forward / `+Z` up):

1. **Coordinate conversion & leg-length scaling**: BVH world kinematics (`+X` left, `+Y` up, `+Z` forward) are rotated
   into Ashfield space via proper rotation `M = [[1,0,0],[0,0,-1],[0,1,0]]` and scaled per subject by exact leg-length
   ratio `(l_thigh_ash + l_calf_ash) / (l_thigh_bvh + l_calf_bvh)` (`90.81 cm` on Ashfield's 182 cm skeleton).
2. **Heading alignment & treadmill conversion**:
   * Straight cyclic gaits (`Walk`, `Jog`, `Run`, `Sprint`) align net travel displacement to `-Y`, remove only the
     constant belt velocity (preserving authentic within-stride hip surge and lateral sway), circularly shift phase so
     frame `0` is exact left heel contact and ~50% is right heel contact, and resample from 120 Hz to 60 Hz.
   * Turning clips (`TurnLeft`, `TurnRight`) transform each frame into the Gaussian-smoothed instantaneous travel
     heading frame so they run cleanly in place (`enable_root_motion = False`) with zero yaw snap on entry/exit while
     preserving full inward banking, hip twist, and cut footwork.
   * `Stop` aligns approach heading to `-Y` and subtracts the smoothed decelerating hip trajectory.
3. **Full-body kinematics & hurley carry stabilization**:
   * Pelvis translation/orientation, spine counter-rotation (`spine_01..03`), neck/head stabilization, and left arm
     swing are driven directly from the BVH world kinematics (with torso-clearance guard on the left wrist).
   * Legs use real BVH scaled ankle targets (with hip-width compensation) + real BVH knee pole vectors solved via
     Ashfield's analytic `two_bone()` IK + real BVH foot/toe orientations, followed by a two-pass zero foot-floor
     penetration guard against Ashfield's actual boot-sole vertices (`sole_min_z_cm >= +0.02 cm`).
   * The right arm follows the damped real mocap right-arm swing rhythm in chest space while maintaining a firm
     hammer grip (`FINGER_GRIP`) and stabilized `hurley_grip_r` / `hurley_bas_r` carry clear of the legs, torso, and
     turf (`bas_min_z_cm >= 117.5 cm`, `hurley_body_min_gap_cm >= 39.5 cm`, `wrist_bend_r <= 48.7°`).
   * Cyclic loops close frame `0` to frame `N` in exact SO(3) tangent space (`loop_pos_cm <= 0.0008 cm`,
     `loop_deg <= 0.0016°`).

## Imported Unreal Engine 5.7 clip library (`Tools/ImportMocapLocomotion.py`)

All assets bind cleanly to `/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton` (59 bones, rooted at `root`), verified
against Blender's evaluated bone positions (`mocap_reference.json`) with max error `0.0012 cm` (< `0.10 cm` tolerance):

| Asset (`/Game/Ashfield/Hurler/Locomotion/`) | Frames (60 fps) | Duration (s) | Loop | Measured Speed (cm/s) | Events (`Events` track) | UE Pose Parity (cm) | Min `ball_z` / `foot_z` (cm) |
|---|---:|---:|---|---:|---|---:|---:|
| `A_Mocap_Idle` | 121 | 2.000 | Yes | 0.0 | — | 0.0005 | 2.07 / 9.12 |
| `A_Mocap_Walk` | 67 | 1.100 | Yes | 152.2 | `left_contact` 0.000, `right_contact` 0.554 | 0.0006 | 2.95 / 13.21 |
| `A_Mocap_Jog` | 47 | 0.767 | Yes | 328.8 | `left_contact` 0.000, `right_contact` 0.383 | 0.0011 | 1.74 / 11.20 |
| `A_Mocap_Run` | 43 | 0.700 | Yes | 438.0 | `left_contact` 0.000, `right_contact` 0.350 | 0.0012 | 1.22 / 10.60 |
| `A_Mocap_Sprint` | 39 | 0.633 | Yes | 501.3 | `left_contact` 0.000, `right_contact` 0.325 | 0.0012 | 1.07 / 9.92 |
| `A_Mocap_TurnLeft` | 76 | 1.250 | No | 283.1 (367→240→280) | `cut_apex` 0.842 | 0.0008 | 2.64 / 10.64 |
| `A_Mocap_TurnRight` | 82 | 1.350 | No | 242.5 (278→217→275) | `cut_apex` 0.742 | 0.0007 | 3.66 / 11.47 |
| `A_Mocap_Stop` | 111 | 1.833 | No | 326.2 (326→16) | `brake_plant` 0.633 | 0.0010 | 1.05 / 9.37 |

## UE 5.7 IK Rig & Retargeter (`/Game/Ashfield/Hurler/Rig/`)

* **`IK_AshfieldHurler`** (`IKRigDefinition` bound to `SK_AshfieldHurler`):
  * Retarget root: `pelvis`
  * Solver: `IKRigFullBodyIKSolver` (start bone `pelvis`) with spine stiffness (`spine_01..03`) and preferred hinge angles
    (`calf_l/r`, `lowerarm_l/r`).
  * Goals (5): `LeftFoot_Goal` (`foot_l`), `RightFoot_Goal` (`foot_r`), `LeftHand_Goal` (`hand_l`), `RightHand_Goal`
    (`hand_r`), `Head_Goal` (`head`).
  * Retarget chains (9): `Spine` (`spine_01..spine_03`), `Neck` (`neck..head`), `LeftClavicle`, `LeftArm`
    (`upperarm_l..hand_l`), `RightClavicle`, `RightArm` (`upperarm_r..hand_r`), `LeftLeg` (`thigh_l..ball_l`),
    `RightLeg` (`thigh_r..ball_r`), `Hurley` (`hurley_grip_r..hurley_bas_r`).
* **`RTG_AshfieldHurler`** (`IKRetargeter`): configured with 11 default retargeting ops and exact chain mapping on
  `IK_AshfieldHurler`, ready for live or batch retargeting from external UE5 skeletons.
