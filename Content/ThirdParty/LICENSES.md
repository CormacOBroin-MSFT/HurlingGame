# Third-Party Licenses & Attribution

All external and third-party assets used in HurlingGame ("Ashfield Park") are tracked below per Section C.8 and Section E of the AAA Implementation Plan.

| Asset / Pack | Location | Source | License | Date Added | Usage |
|---|---|---|---|---|---|
| **Game Animation Sample Project (GASP)** | `Content/ThirdParty/GASP/` | Epic Games / Fab (`GameAnimationSample` migrated & upgraded to UE 5.8.4) | Epic Fab Standard License / Unreal Engine EULA (free for use and retargeting in Unreal Engine projects) | 2026-12-09 | Core UE5 Mannequin locomotion animations (Dense CMC subset: idles, turn-in-place, 8-way walk/run/sprint starts/loops/stops/pivots, crouch shuffles, aim offsets, additive leans), Pose Search Schemas & Databases, `CR_Biped_FootPlacement`, and `RTG_UEFN_to_Metahuman_*` IK Retargeters. Traversal, parkour, vaulting, climbing, slides, Mover, and non-locomotion characters excluded. |
| **MetaHuman** | `Content/MetaHumans/` (Phase 2.1 prototype + Phase 2.2+ roster) | Epic Games in-editor MetaHuman Creator / GASP UE 5.8 sample (`Kellan` medium athletic body & face prototype, 224 assets, LiveLink excluded) | Standard Unreal Engine EULA (free under $1M revenue) | 2026-12-09 | Fictional hurlers and match officials (no real-player likenesses). |
| **CMU Graphics Lab Motion Capture Database** | `Content/Ashfield/Hurler/Mocap/` & `Content/Ashfield/Hurler/MotionMatching/` (legacy, retired in Phase 3) | Carnegie Mellon University (`mocap.cs.cmu.edu`) | CMU Free for Research & Commercial Use | 2026-05 | Legacy locomotion fallback (`hurl.Anim.UseLegacyMM 1`) and directional skill clips prior to Phase 3 Pose Search cutover. |
| **AmbientCG / Poly Haven CC0 Materials & HDRIs** | `Content/Ashfield/Stadium/`, `Content/Ashfield/Pitch/` | AmbientCG & Poly Haven | CC0 1.0 Public Domain | 2026-05 | Pitch/stadium PBR textures and woodland foliage materials. |
