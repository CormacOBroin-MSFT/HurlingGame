# Game Animation Sample Project (GASP) — Migrated Locomotion Subset

- **Source:** Epic Games *Game Animation Sample Project* (`GameAnimationSample`, Fab download, relocated & saved cleanly in **Unreal Engine 5.8.4**)
- **Migration Date:** 2026-12-09
- **License:** Epic Games Fab Standard License / Unreal Engine EULA (authorized for use and retargeting within Unreal Engine projects). Logged in `Content/ThirdParty/LICENSES.md`.
- **Migrated Scope (757 `.uasset` files, 914.2 MB, 0 external package leaks):**
  - `Characters/UEFN_Mannequin/{Meshes,Materials,Textures,Rigs}` — `SKM_UEFN_Mannequin`, `SK_UEFN_Mannequin` (88 bones: `root → pelvis → spine_01..05 → neck_01..02 → head`, metacarpals, `ik_foot_root/l/r`, `ik_hand_root/gun/l/r`), `ABP_UEFN_Mannequin_PostProcess`, `IK_UEFN_Mannequin`, `MDT_UEFN_Mannequin`, `PA_UEFN_Mannequin`.
  - `Characters/UEFN_Mannequin/Animations/{Idle,Walk,Run,Sprint,Crouch,AimOffset,Poses}` — 708 Dense CMC locomotion sequences, aim offsets, and additive run lean blendspaces (all legacy sneaker-foley and Mover `AnimNotify` tracks stripped; root motion and motion curves preserved).
  - `Characters/UEFN_Mannequin/Animations/MotionMatchingData/` — 3 Pose Search Schemas (`PSS_Default`, `PSS_Idle`, `PSS_Stop`), 22 Dense CMC locomotion `PoseSearchDatabase`s (`Stand_Idles`, `Stand_TurnInPlace`, `Stand_{Walk,Run,Sprint}_{Starts,Loops,Stops,Pivots,SpinTransition}`, `Crouch_*`), and cleaned `PSN_Dense_All` (20 databases, zero traversal entries).
  - `Blueprints/ControlRigs/CR_Biped_FootPlacement` — GASP Control Rig foot-placement setup.
  - `MetaHumans/Common/Common/Rigs/` — `IK_Metahuman_Retarget`, `RTG_UEFN_to_Metahuman_nrw`, `RTG_UEFN_to_Metahuman_ovw`, plus `metahuman_base_skel` reference rig assets.
- **Explicitly Excluded:** Traversal, parkour, vaulting, climbing, mantling, slides, jumps, `Relaxed`/Mover databases, `Mover` plugin assets, `SmartObjects`, `GameplayCameras`, sneaker foley audio, demo maps, and Echo/Paragon/Locomotor characters.

## How GASP Drives Its MetaHuman Characters (Phase 1.3 Verified Audit)

Inspected directly in UE 5.8.4 from `C:\UE\GASP5_8_4`:

1. **Primary Motion Matching Skeleton (`SK_UEFN_Mannequin`, 88 bones):** GASP runs its Pose Search Motion Matching AnimBP (`SandboxCharacter_CMC_ABP`) on `SKM_UEFN_Mannequin` (which carries `ABP_UEFN_Mannequin_PostProcess`).
2. **Runtime IK Retargeting to MetaHuman (`ABP_GenericRetarget` + `RTG_UEFN_to_Metahuman_*`):** GASP's MetaHuman (`BP_Kellan`, mesh `m_med_nrw_body` on `metahuman_base_skel`) does **not** use Compatible Skeletons directly; instead, the MetaHuman body AnimBP (`ABP_GenericRetarget`) runs a **runtime IK Retargeter** (`RTG_UEFN_to_Metahuman_nrw` for normal/narrow builds, `RTG_UEFN_to_Metahuman_ovw` for heavier builds) reading the leader pose from `IK_UEFN_Mannequin` → `IK_Metahuman_Retarget`.
3. **MetaHuman Post-Process & Face Rig:** The MetaHuman body runs `RTG_metahuman_base_skel_AnimBP` as its post-process corrective/twist-bone AnimBP, while the head runs `Face_AnimBP` (with LOD3–4 dropping hair grooms to card/helmet hair and disabling heavy facial rig evaluation at broadcast distance).
4. **Phase 2 Replication:** HurlingGame copies this exact pipeline — Pose Search evaluates on `SK_UEFN_Mannequin` (zero retargeting needed for GASP clips), and MetaHuman hurler bodies follow via GASP's `RTG_UEFN_to_Metahuman_nrw` / `RTG_UEFN_to_Metahuman_ovw` + MetaHuman post-process AnimBP.
