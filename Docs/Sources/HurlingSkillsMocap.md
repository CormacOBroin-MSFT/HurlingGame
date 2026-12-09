# Real-mocap directional hurling skills: sources, licences, solver QA & UE 5.7 parity

All 31 directional hurling skill animations under `Content/Ashfield/Hurler/Skills/A_Skill_*.uasset` and the
contextual chooser manifest `Content/Ashfield/Data/hurling_skills_chooser.json` (`schema_version: 1`) are built by
`Tools/BuildHurlingSkillsMocap.py` (Blender 4.5.17 headless) and imported/verified by
`Tools/ImportHurlingSkillsMocap.py` (Unreal Engine 5.7 headless against isolated stage
`Saved/Fleet/F1B/S/Stage.uproject`).

Real 120 Hz studio optical mocap takes from the **Carnegie Mellon University (CMU) Graphics Lab Motion Capture
Database** drive pelvis translation/rotation, spine coil (`spine_01..03`), hip-shoulder separation, stride plant,
leap/landing absorption, and footwork; Ashfield's **Analytic Two-Hand Hurley Lock-Grip & Bas-Intercept Solver**
drives the locked right/left hand grips, hurley bas trajectory, open-palm catches, hand-passes, lifts, dynamic solo
bounce-taps, and clearance guards.

Raw BVH downloads live in `Saved/Fleet/F1B/bvh` and are never committed.

## Source licence and attribution

* **Original dataset**: Carnegie Mellon University Graphics Lab Motion Capture Database (`http://mocap.cs.cmu.edu`).
  * Usage rights (verbatim): *"Use this data! This data is free for use in research and commercial projects worldwide."*
  * Acknowledgment: *"The data used in this project was obtained from mocap.cs.cmu.edu. The database was created with
    funding from NSF EIA-0196217."*
* **BVH conversion**: 2010 MotionBuilder-friendly BVH release by Bruce Hahne (`www.cgspeed.com`), mirrored at
  [`una-dinosauria/cmu-mocap`](https://github.com/una-dinosauria/cmu-mocap) pinned to commit
  `09a07f54f3bbb58797325f009282d0b2048a2871` (*"CMU places no restrictions on the use of the original dataset, and
  Bruce places no additional restrictions on the use of this particular BVH conversion."*).

## Downloaded CMU sources (pinned commit `09a07f54f3bbb58797325f009282d0b2048a2871`)

<!-- BEGIN LEDGER -->
| CMU Take | Description | Source URL | Bytes | SHA-256 | Licence | Used for |
|---|---|---|---:|---|---|---|
| `02_06` | bend over, scoop up, rise, lift arm | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/002/02_06.bvh | 1,690,955 | `8aa5a8a583aeb20f0e66d4985f04b93becfb9af7eac534b20e62934911bf68bc` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_JabLift_Stand`, `A_Skill_RollLift_Run` |
| `102_18` | FeintLeftMoveRight | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/102/102_18.bvh | 180,133 | `1f91326f68633e14257ea0b88d0570d618964f56b653406f246b9bdc70f6568d` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Solo_SwitchWeave` |
| `102_20` | FakeShotBreakRight | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/102/102_20.bvh | 471,438 | `0e5d11f2802851d75f15b1590d3d33bfaab2808e5ae16706f466b8e8b6ddff1e` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Feint_DummyRight` |
| `102_21` | FakeShotBreakLeft | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/102/102_21.bvh | 402,864 | `e2d03f09172680803241c15ce59a78f0f2e786f2b0b9218fb3bc2d87155625d6` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Feint_DummyLeft` |
| `124_07` | baseball swing | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/124/124_07.bvh | 991,671 | `fe848034a77cac57ff49a77e9a57d2af3d714f549ced078b128e458910666ba4` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Strike_PowerRight`, `A_Skill_Strike_PowerLeft`, `A_Skill_Strike_RunRight`, `A_Skill_Strike_RunLeft`, `A_Skill_Strike_AerialPullRight`, `A_Skill_Strike_AerialPullLeft` |
| `124_12` | underhand toss | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/124/124_12.bvh | 1,121,207 | `889fc3e38cb99236050c974681a8d7844ae98f47c31e8a53a9b1842a4637a1c6` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_HandPass_Right`, `A_Skill_HandPass_Left` |
| `141_05` | jump sideways | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/141/141_05.bvh | 178,753 | `51f65b45180fbc3bbd8a27533e3178cc6efd8c77aa16046af03cfdd17e45c68f` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Keeper_DiveLeft`, `A_Skill_Keeper_DiveRight` |
| `141_10` | toss and catch | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/141/141_10.bvh | 390,087 | `06b0d4f92a19e71ba371acc4319ccda11bb01ac2197ba525fc9ac3a93e25e979` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_HandPass_PopShort` |
| `141_11` | throw and catch | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/141/141_11.bvh | 527,003 | `e085f21cf05671d527d0670de8f775e2986ee5bd2c9f9041bef695cfbd52f075` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Catch_Low` |
| `143_20` | catch and throw | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/143/143_20.bvh | 496,267 | `dcfdb7c556b1d6cc275d90e0137cde99c6a83cc5ba1ac951056bf7ba9d462778` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_HandPass_RunRight`, `A_Skill_HandPass_RunLeft`, `A_Skill_Catch_Chest` |
| `144_07` | left blocks | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/144/144_07.bvh | 1,850,576 | `f5861729e56fa5e98194a3f52e25a2e07f8760a3e8cb5d84ccadc1733f58b890` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Jostle_Left` |
| `144_17` | lunges | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/144/144_17.bvh | 2,134,090 | `3fd710ece753116ba23ee6709cc24dc526de268842da5942a6925a02a15d2dc3` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Strike_OffBalance` |
| `144_22` | reach left | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/144/144_22.bvh | 2,517,225 | `8c766beea73f9db900d0f7ec2494078882edc611036c781e4722565bbf46a85b` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Catch_Left` |
| `144_24` | reach right | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/144/144_24.bvh | 3,538,695 | `843d3b643c4c2e6e362a5719601fb992a753c35ed499cd30bfa8eafb8f247791` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Catch_Right` |
| `144_26` | right blocks | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/144/144_26.bvh | 2,512,737 | `f567566f023914c566b6dd8a39234a61bf9b82f111e98e388ca76ea3adb614f1` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Jostle_Right` |
| `16_03` | high jump | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/016/16_03.bvh | 310,334 | `6cab2d9485e5c449670bbbf7fdd184b6eabf5cc461ef766811b3d4bd89ae3a25` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Catch_HighLeap` |
| `16_45` | run/jog (fast steady run) | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/016/16_45.bvh | 105,946 | `6c179f799f3b2f766ce41cf962caaae08d9342ce73fc32fbc15648bf6589e872` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Strike_RunRight`, `A_Skill_Strike_RunLeft`, `A_Skill_JabLift_Run`, `A_Skill_RollLift_Run`, `A_Skill_Solo_TapLoop` |
| `64_01` | golf swing | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/064/64_01.bvh | 345,680 | `f808d01556c4e8f2cf11422a88579f6b30536adf7ed0d5cbed652e82ad3baf7d` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Strike_GroundRight`, `A_Skill_Strike_GroundLeft` |
| `64_05` | golf swing (steep cut) | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/064/64_05.bvh | 300,314 | `73c3f18df67e6eaf88c3bdd256c15ae89a6235e4be8dfcbf5a95b71298385da9` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_Strike_SidelineCut` |
| `64_26` | picking up ball | https://raw.githubusercontent.com/una-dinosauria/cmu-mocap/09a07f54f3bbb58797325f009282d0b2048a2871/data/064/64_26.bvh | 426,314 | `ccf2a97e55343724ad4b43b39f9012c1bd132f0f0032b315aed0e191a257cf9b` | Unrestricted free research & commercial use (CMU / NSF EIA-0196217; cgspeed BVH) | `A_Skill_JabLift_Run` |
<!-- END LEDGER -->

## Hybrid mocap-body + analytic hurley solver (`Tools/BuildHurlingSkillsMocap.py`)

1. **Coordinate conversion, leg scaling & exact X-mirroring**:
   * BVH kinematics are mapped via `M_BVH_TO_ASH = [[1,0,0],[0,0,-1],[0,1,0]]` and scaled per subject by exact leg-length
     ratio `(l_thigh + l_calf)_ash / (l_thigh + l_calf)_bvh`.
   * Symmetrical left/right directional variants use exact anatomical sagittal mirroring (`S = diag(-1, 1, 1)`):
     swapped L/R joints, reflected world positions `p' = S p`, and SO(3)-conjugated world deltas `D' = S D S`.
   * Running skills (`Strike_RunRight/Left`, `JabLift_Run`, `RollLift_Run`) fuse `16_45` cyclic running lower-body
     stride mechanics with the target skill take's 3D spine-over-pelvis twist/stoop (`D_pel^T D_spine`).
2. **Analytic two-hand hurley lock-grip & clearance**:
   * All 10 strike clips lock the right fist at exactly `5.0 cm` from the handle butt (`hurley_extension = 17.0 cm`,
     squarely inside the `3.5–6.5 cm` preference) and lock the left guide hand `10.0 cm` toward the bas
     (`locked_grip_gap_cm <= 1.41 cm`, within `0.01 cm` of the theoretical `1.40 cm` palm-depth minimum).
   * Continuous DP wrist-roll optimization (`_fit_rolls_on_bodies`) + iterative reach, rib-cage ellipsoid
     (`shaft_torso_gap_ratio >= 1.42`), helmet-cage (`cage_axis_gap_cm >= 12.3 cm`), and ground-bas (`bas_min_z_cm >= 8.0 cm`)
     guards ensure zero self-clipping across every frame of all 31 clips (`reach_err_hands_cm <= 0.08 cm`).
   * Looping clips (`Skill_Solo_TapLoop`, `Skill_Jostle_Left`, `Skill_Jostle_Right`) close frame `0` to frame `N` in
     exact SO(3) tangent space (`loop_pos_cm = 0.0000 cm`, `loop_deg = 0.0000°`).
   * `Skill_Solo_TapLoop` drives an authentic rhythmic `+23.0 cm` peak-to-peak vertical bounce-tap (`basZ = 106–129 cm`)
     on a skyward flat bas synchronized to the `16_45` run stride.

## Verified UE 5.7 clip library (`Tools/ImportHurlingSkillsMocap.py`)

All 31 clips bind cleanly to `/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton` (59 bones rooted at `root`),
`enable_root_motion = False`, `rate_scale = 1.0`, verified with worst Blender↔UE bone pose parity **`0.0017 cm`**
(`< 0.10 cm` tolerance) and worst contact-point parity **`0.0578 cm`** (`< 0.10 cm`):

| Asset (`/Game/Ashfield/Hurler/Skills/`) | Category | CMU Source | Frames / Dur | Loop | `contact_s` | `contact_point_mesh` (UE cm) | Sole Min Z (cm) | Torso Ratio / Cage (cm) | Grip / Bas QA | UE Pose Parity (cm) | UE Min `ball_z` / `foot_z` (cm) |
|---|---|---|---:|---|---:|---|---:|---|---|---:|---:|
| `A_Skill_Strike_PowerRight` | Strike | 124_07 | 52f / 0.850s | No | 0.367s | [-62.0, 58.0, 102.0] | 0.08 | 2.47 / 39.3 | butt=5.0 cm, gap=1.41 cm | 0.0011 | 6.46 / 17.24 |
| `A_Skill_Strike_PowerLeft` | Strike | 124_07 (mir) | 52f / 0.850s | No | 0.367s | [58.0, 58.0, 101.0] | 0.08 | 2.32 / 25.3 | butt=5.0 cm, gap=1.40 cm | 0.0011 | 6.46 / 17.24 |
| `A_Skill_Strike_RunRight` | Strike | 124_07 + 16_45 | 49f / 0.800s | No | 0.333s | [-62.0, 60.0, 100.0] | 0.05 | 2.39 / 29.9 | butt=5.0 cm, gap=1.40 cm | 0.0012 | 1.06 / 9.82 |
| `A_Skill_Strike_RunLeft` | Strike | 124_07 (mir) + 16_45 | 49f / 0.800s | No | 0.333s | [58.0, 58.0, 99.0] | 0.08 | 2.56 / 28.1 | butt=5.0 cm, gap=1.40 cm | 0.0015 | 1.05 / 10.04 |
| `A_Skill_Strike_GroundRight` | Strike | 64_01 | 55f / 0.900s | No | 0.433s | [-40.0, 52.0, 10.0] | 0.08 | 2.00 / 56.7 | butt=5.0 cm, gap=1.40 cm | 0.0010 | 5.58 / 14.67 |
| `A_Skill_Strike_GroundLeft` | Strike | 64_01 (mir) | 55f / 0.900s | No | 0.433s | [39.19, 50.68, 14.74] | 0.08 | 2.00 / 53.3 | butt=5.0 cm, gap=1.41 cm | 0.0010 | 5.58 / 14.69 |
| `A_Skill_Strike_SidelineCut` | Strike | 64_05 | 59f / 0.967s | No | 0.483s | [-36.0, 52.0, 9.0] | 0.08 | 2.00 / 52.0 | butt=5.0 cm, gap=1.40 cm | 0.0010 | 6.18 / 16.19 |
| `A_Skill_Strike_AerialPullRight` | Strike | 124_07 | 52f / 0.850s | No | 0.367s | [-57.87, 54.31, 155.42] | 0.08 | 2.00 / 34.2 | butt=5.0 cm, gap=1.40 cm | 0.0011 | 6.12 / 16.96 |
| `A_Skill_Strike_AerialPullLeft` | Strike | 124_07 (mir) | 52f / 0.850s | No | 0.367s | [55.56, 52.4, 157.82] | 0.08 | 2.00 / 19.1 | butt=5.0 cm, gap=1.40 cm | 0.0011 | 6.12 / 16.96 |
| `A_Skill_Strike_OffBalance` | Strike | 144_17 | 55f / 0.900s | No | 0.400s | [-60.0, 60.0, 84.0] | 0.06 | 1.66 / 38.1 | butt=5.0 cm, gap=1.41 cm | 0.0013 | 2.91 / 10.18 |
| `A_Skill_HandPass_Right` | HandPass | 124_12 | 46f / 0.750s | No | 0.367s | [-9.45, 54.33, 108.05] | 0.17 | 2.13 / 81.4 | basZ=[78.9, 104.7] cm | 0.0006 | 1.55 / 9.23 |
| `A_Skill_HandPass_Left` | HandPass | 124_12 (mir) | 46f / 0.750s | No | 0.367s | [38.04, 49.94, 99.94] | 0.16 | 2.13 / 79.3 | basZ=[91.2, 124.6] cm | 0.0006 | 1.59 / 9.24 |
| `A_Skill_HandPass_RunRight` | HandPass | 143_20 | 43f / 0.700s | No | 0.350s | [-11.38, 45.69, 132.27] | 0.11 | 2.13 / 79.0 | basZ=[104.9, 139.0] cm | 0.0006 | 3.75 / 9.02 |
| `A_Skill_HandPass_RunLeft` | HandPass | 143_20 (mir) | 43f / 0.700s | No | 0.350s | [40.88, 42.83, 137.29] | 0.15 | 2.13 / 79.8 | basZ=[102.8, 137.9] cm | 0.0006 | 3.88 / 9.08 |
| `A_Skill_HandPass_PopShort` | HandPass | 141_10 | 37f / 0.600s | No | 0.283s | [17.65, 58.27, 140.0] | 0.08 | 2.13 / 79.1 | basZ=[100.2, 137.7] cm | 0.0010 | 4.41 / 8.65 |
| `A_Skill_Catch_Chest` | Catch | 143_20 | 43f / 0.700s | No | 0.283s | [28.04, 47.25, 139.92] | 0.06 | 2.30 / 80.9 | basZ=[99.1, 129.1] cm | 0.0006 | 2.06 / 7.94 |
| `A_Skill_Catch_Left` | Catch | 144_22 | 47f / 0.767s | No | 0.350s | [40.07, 63.03, 143.03] | 0.23 | 2.30 / 77.1 | basZ=[126.7, 131.1] cm | 0.0005 | 1.24 / 8.26 |
| `A_Skill_Catch_Right` | Catch | 144_24 | 47f / 0.767s | No | 0.350s | [-16.78, 58.4, 134.52] | 0.18 | 1.89 / 76.9 | basZ=[116.3, 128.6] cm | 0.0005 | 1.23 / 7.92 |
| `A_Skill_Catch_HighLeap` | Catch | 16_03 | 61f / 1.000s | No | 0.567s | [8.43, 46.44, 247.0] | 0.10 | 2.35 / 81.7 | basZ=[41.3, 157.4] cm | 0.0007 | 1.31 / 9.05 |
| `A_Skill_Catch_Low` | Catch | 141_11 | 43f / 0.700s | No | 0.317s | [19.61, 43.62, 66.71] | 0.10 | 2.30 / 81.8 | basZ=[49.4, 142.5] cm | 0.0017 | 1.60 / 7.86 |
| `A_Skill_JabLift_Stand` | Lift | 02_06 | 55f / 0.900s | No | 0.417s | [-22.0, 68.0, 8.5] | 0.11 | 1.76 / 26.2 | basZ=[8.5, 102.0] cm | 0.0015 | 0.97 / 9.04 |
| `A_Skill_JabLift_Run` | Lift | 64_26 + 16_45 | 46f / 0.750s | No | 0.350s | [-22.0, 68.0, 8.5] | 0.10 | 1.53 / 12.3 | basZ=[8.5, 102.5] cm | 0.0016 | 1.49 / 10.01 |
| `A_Skill_RollLift_Run` | Lift | 02_06 + 16_45 | 43f / 0.700s | No | 0.317s | [-22.0, 68.0, 8.5] | 0.10 | 1.80 / 24.8 | basZ=[8.0, 102.7] cm | 0.0017 | 1.49 / 10.02 |
| `A_Skill_Solo_TapLoop` | Solo | 16_45 | 43f / 0.700s | Yes | 0.333s | [-15.06, 78.89, 126.5] | 0.08 | 1.42 / 63.0 | basZ=[106.0, 129.0] cm | 0.0013 | 1.19 / 9.98 |
| `A_Skill_Solo_SwitchWeave` | Solo | 102_18 | 55f / 0.900s | No | 0.433s | [5.17, 72.16, 111.02] | 0.10 | 1.53 / 43.0 | basZ=[97.9, 114.9] cm | 0.0013 | 0.92 / 8.15 |
| `A_Skill_Feint_DummyLeft` | Feint | 102_21 | 55f / 0.900s | No | 0.267s | [-85.01, -1.84, 144.06] | 0.10 | 2.60 / 55.6 | basZ=[48.4, 145.0] cm | 0.0009 | 1.72 / 7.26 |
| `A_Skill_Feint_DummyRight` | Feint | 102_20 | 55f / 0.900s | No | 0.267s | [77.66, 25.41, 136.27] | 0.10 | 2.66 / 55.4 | basZ=[54.4, 137.7] cm | 0.0012 | 0.96 / 8.55 |
| `A_Skill_Jostle_Left` | Jostle | 144_07 | 49f / 0.800s | Yes | 0.400s | [-2.19, 7.2, 137.58] | 0.82 | 3.58 / 65.5 | basZ=[135.3, 154.1] cm | 0.0007 | 2.46 / 9.23 |
| `A_Skill_Jostle_Right` | Jostle | 144_26 | 49f / 0.800s | Yes | 0.400s | [-6.71, 9.32, 134.7] | 0.06 | 3.74 / 59.4 | basZ=[143.6, 156.1] cm | 0.0007 | 1.99 / 8.06 |
| `A_Skill_Keeper_DiveLeft` | Keeper | 141_05 (mir) | 46f / 0.750s | No | 0.350s | [62.44, 80.6, 159.45] | 0.10 | 2.86 / 51.1 | basZ=[137.6, 181.9] cm | 0.0012 | 1.67 / 7.53 |
| `A_Skill_Keeper_DiveRight` | Keeper | 141_05 | 46f / 0.750s | No | 0.350s | [-97.71, 84.74, 152.49] | 0.10 | 3.33 / 55.1 | basZ=[152.5, 188.4] cm | 0.0011 | 1.67 / 7.53 |

## Wave 2 integration notes (`Content/Ashfield/Data/hurling_skills_chooser.json`)

* `contact_point_mesh` is measured directly in Unreal Skeletal Mesh Space (`[X_left, Y_fwd, Z_up]` cm) at `contact_s`
  for `hurley_bas_r` (Strikes, Lifts, Solo, Feints, Keeper dives), `ball_carry_l` (HandPass, Catch), and `spine_03`
  (Jostle), and verified `< 0.06 cm` against Unreal's live bone evaluation.
* All sync markers (`windup_start`, `toss_start`, `lock_grip`, `windup_peak`, `contact`, `follow_peak`, `unlock_grip`,
  `catch`, `scoop`, `tap`, `dummy_peak`, `burst`, `brace_peak`, `parry`, `recover`, `takeoff`, `land`, `end`) are
  authored on the `Events` notify track.
* Ground strikes (`GroundRight`, `GroundLeft`, `SidelineCut`), aerial pulls (`AerialPullRight/Left`), catches, lifts,
  solos, feints, jostles, and keeper dives set `toss_s: 0.0` (no hand-toss phase); hand-tossed strikes and hand passes
  report exact positive `toss_s` before `contact_s`.
