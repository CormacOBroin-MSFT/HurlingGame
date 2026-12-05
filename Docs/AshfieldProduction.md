# Ashfield production reference

## Adult hurler movement and UE5 scale

**Scale: 1 Unreal unit (UU) = 1 cm.** The current pitch is 145 m by 85 m (14,500 by 8,500 UU). Measure travel on the ground plane, from the movement start, not from stick press to animation end.

The measurements below are from **elite senior male hurlers**, not universal limits or role-specific caps. Collins et al. tested 41 adult inter-county players; the split ranges are the lowest and highest **positional means** in Table 2, not individual ranges. Young et al. collected GPS data on 51 hurlers across 18 competitive games, and measured peak speed separately in a 40 m test.

| Human benchmark | Published result or derived quantity | UE5 equivalent |
|---|---:|---:|
| Start to 5 m | 0.99–1.02 s | 500 UU after about 1 s |
| Start to 10 m | 1.75–1.81 s | 1,000 UU |
| Start to 20 m | 3.02–3.04 s | 2,000 UU |
| First 5 m: constant-acceleration equivalent from rest | 9.61–10.20 m/s², derived as twice the distance divided by time squared | 961–1,020 UU/s²; **not** measured peak acceleration or a whole-sprint rate |
| Match sprint threshold in Young et al. | 22 km/h | 611 UU/s |
| Mean peak speed in the 40 m test | 31.5 ± 1.5 km/h | 875 ± 42 UU/s |
| Example span of sprint lengths observed in match play | 7–33 m above the study's sprint threshold | 700–3,300 UU; excludes the run-up |

Sources: [Collins et al., *Anthropometric and Performance Characteristics of Elite Hurling Players*, Table 2](https://researchonline.ljmu.ac.uk/id/eprint/3189/) and [Young et al., *The match-play sprint performance of elite senior hurlers during competitive games*](https://doi.org/10.1371/journal.pone.0215156).

| Ashfield movement from rest | Speed cap | Acceleration at full input | Ground travel at 1 / 2 / 3 s | Time to 5 / 10 / 20 m |
|---|---:|---:|---:|---:|
| Current full-stick run | 560 UU/s (20.2 km/h) | 2,650 down to about 2,176 UU/s² at cap | 499 / 1,059 / 1,619 UU | 1.00 / 1.90 / 3.68 s |
| Current full-stick, full-trigger sprint | 770 UU/s (27.7 km/h) | 2,650 down to 1,950 UU/s² | 650 / 1,420 / 2,190 UU | 0.81 / 1.45 / 2.75 s |
| Proposed sustained, off-ball sprint benchmark, not shipped | Cap near 875 UU/s (31.5 km/h) | Fit a diminishing curve to the timed gates above; do not extend the 5 m equivalent acceleration | Use timed ground gates rather than a single cap as acceptance criteria | About 1.00 / 1.77 / 3.03 s |

The current rows numerically integrate the speed-dependent acceleration in `HurlingPlayer.cpp` for a straight, level sprint or run with immediate full input, no cut, no contact, and no animation delay. They are estimates, not measured UE tick traces. The game accelerates faster than the tested athletes over the first 10 m, despite having a lower maximum speed. **Do not raise the cap alone.** Keep the approved live controls; for the next movement pass, log times at 500, 1,000 and 2,000 UU and compare acceleration, sustained off-ball pace, and carrying separately.

## Asset build table

The shot references set the visual target, not a licence to reuse their players, logos, footage or art. Make or source original, redistributable assets. Judge them in the low broadcast view and in a close shot, with the sliotar and hurleys still readable.

Ashfield is a **hurling** ground. The broadcast treatment borrows from sports games, not their rules or equipment: a small leather sliotar, ash hurleys, helmet cages, and a white H-goal with separate nets for low goals and high ball stops.

| Priority | Assets to craft | Texture and UE5 plan | Current delivery / quality bar |
|---|---|---|---|
| P0 | Pitch: mown surface, worn goalmouths, paint and sidelines | Native 4K turf albedo, normal and roughness, with mown stripes, broad colour breakup, and analytic line paint. | Authored pitch material with the hurling arc and painted distance numbers. Wear is kept soft and local to the goalmouths and centre. |
| P0 | Adult hurler: numbered kit, helmet, cage, boots and hurley | One 59-bone rig with four skeletal LODs. Shared 4K cloth, ash, leather and skin detail; material instances set club colours and numbers. | Original stitched Ashfield crest, contrasting side panels, seam lines and cloth shading. Skin tone and microdetail vary, but anatomical shading, individual head sculpts and facial expression still need work. |
| P0 | Hurling locomotion and ball actions | 36 authored clips on the common rig: locomotion, guards, eight two-handed strikes, a one-handed hand pass, scoop, solo, contact actions and keeper parries. | The ball follows the held, tapped and launched poses. Motion matching and mocap are not shipped. |
| P0 | Hurley, sliotar, helmet and cage | Shared 2K equipment atlas with wood grain, stitched leather, grip tape and roughness; 4K masters only for close-ups where useful. | Replace prototype props with match-scale meshes; keep ball tracking and correct impact points. |
| P0 | Keeper and goal end | White 13 m H-posts, 6.5 m opening, crossbar underside at 2.5 m, a sagging goal net below the bar and a separate 9.05 m ball-stop net behind it. | Authored goals at both ends. Render meshes do not drive collision: a low shot reaches the goal net, a point clears the bar, and a catchable point can reach the backstop. |
| P1 | Modular Irish club stand and perimeter | Nanite for opaque geometry; shared 2K–4K concrete, roof and seat textures, railings and original signage. | Main stand, near terrace, mirrored goal-end terraces, dugouts, boards, scoreboard structure and floodlights. |
| P1 | Crowd and flags | Shared native 4K maps, 33 Nanite spectator variants, palette variation per instance, and shader sway with a short reaction after scoring. | The crowd fills seated and standing rows; roof flags use pinned cloth offsets. No separate match-day staff or animated impostors yet. |
| P1 | Broadcast package and ambience | Original score and radar, numbered player ID, crowd beds and reactions, and sliotar impacts. | The prototype footstep sound is retired; walking and running are silent. The drill HUD retains controller-only prompts. Player portrait cards and a full match scoreboard are later work. |

Use 4K master textures where a close camera can resolve the detail, not as a blanket setting. At full resolution with mipmaps, an approximate three-map 4K set is **43 MiB** of GPU texture data if albedo and packed masks use BC1 and normals use BC5. Actual formats and streaming residency vary. Check the texture pool, GPU frame time, shader compilation, and long-shot visibility in the real DX12 playtest before multiplying the asset count.

## Broadcast look and review

The [GAA Official Guide, Part 2](https://learning.gaa.ie/sites/default/files/2026-04/GAA%20Rule%20Book%20April%202026.pdf) sets a **7 m minimum** for uprights, **6.5 m between the posts** and a **2.5 m crossbar height**. Ashfield takes its upright height from [Goalpost Ireland's 13 m inter-county model](https://www.goalpostireland.com/product/package-level-2-inter-county-6-5mx2-5m-21x8-13mtr-croke-park-goal/), not the rule minimum. At 1 UU per centimetre, that gives **1,300 UU** high, **650 UU** clear width and **250 UU** to the crossbar underside in-game. The scoring plane and nets are unchanged.

The default Broadcast lens sits 30.15 m back with a 49° horizontal field of view and 14.25° downward angle at midfield. It follows play from the side. D-pad left/right also selects Tactical (higher and wider), Upfield (behind play, looking down the pitch), and diagonal Shot Follow. Upfield rotates movement and aim with the attacking end; the other views keep the sideline control layout. Use `match-upfield` to review the angle in a real match or `point`, `point-tactical`, `point-upfield`, and `point-follow` to compare the same 45 m attempt.

`Config/DefaultGame.ini` holds this preset, daylight and turf values. The renderer uses DX12/SM6, Lumen, Virtual Shadow Maps and TSR. Exposure adaptation is disabled. A [CC0 overcast HDRI](Sources/Stadium.md) supplies diffuse and reflection fill; the atmosphere and volumetric clouds supply the visible sky. The TV grade uses the camera's colour controls rather than a baked LUT. See [runtime review commands](AshfieldRuntimeAnimation.md#headless-stills-and-scenarios) for repeatable Unreal viewport stills. Run `git lfs pull` after checkout to fetch the authored Unreal packages.

## What to build versus source

**Use a hybrid workflow.** Start from reusable, licenced human topology and motion. Author the recognisable hurling assets and ball-contact motions ourselves. Blender owns the mesh, UVs, weights, equipment and motion editing. Unreal owns the retargeting, runtime animation and rendering; keep movement driven by the existing controller during the conversion. Do not start a team roster or a motion-matching database until a single new hurler can replace the prototype cleanly.

| Asset or pipeline | Best source or reference | Decision and acceptance check |
|---|---|---|
| Adult body, face and hands | [MakeHuman bundled-asset licence](https://github.com/makehumancommunity/makehuman/blob/master/LICENSE.md), [MPFB](https://extensions.blender.org/add-ons/mpfb/) | Use the already pinned CC0 body as a deformation starting point; adapt proportions and weight-paint locally. Inspect bent elbows, knees and shoulders. No raw photos or likeness assets in the shared repo. No add-on is required for the first rig. |
| Shared skeleton and import | [Blender Rigify](https://docs.blender.org/manual/en/latest/addons/rigging/rigify/), [Unreal Skeletal Mesh FBX pipeline](https://dev.epicgames.com/documentation/en-us/unreal-engine/fbx-skeletal-mesh-pipeline-in-unreal-engine), [UE IK retargeting](https://dev.epicgames.com/documentation/en-us/unreal-engine/ik-rig-animation-retargeting-in-unreal-engine) | One scale and root for everyone; put left/right hand and foot chains and a hurley grip on that rig. A Blender control rig is optional; export the deformation skeleton, not the controls. Verify standing size and deformation before adding clips. |
| Walk, jog, sprint, stop, cut and jockey | [CMU subject 35](https://mocap.cs.cmu.edu/search.php?subjectnumber=35), [Epic Game Animation Sample](https://dev.epicgames.com/documentation/en-us/unreal-engine/game-animation-sample-project-in-unreal-engine), [Adobe Mixamo FAQ](https://helpx.adobe.com/creative-cloud/faq/mixamo-faq.html) | Try CMU 35_01 for a walk and 35_17 for a jog; neither is a hurling sprint or cut. Record terms, including CMU's no-direct-resale restriction. Use Epic's sample as an implementation reference. Mixamo is useful for private comparison, not a source of raw files to commit. Clean foot contacts and retarget a small set before considering motion matching. |
| Hurling actions and keeper | Original capture on turf or original keyframes with coach-reviewed sports reference | Prioritise scoop, catch on the run, solo, handpass, low strike and point strike; then block, shoulder, keeper set and low save. Shoot front and side on the same take; record consent and cage/gear fit. Check planted feet, blade and ball alignment, contact frame, recovery, and left/right suitability. Don't trace copyrighted broadcast footage into shipped animations. |
| Jersey, shorts, boots, helmet and hurley | Original Blender modelling; [GAA official guide](https://learning.gaa.ie/sites/default/files/2026-04/GAA%20Rule%20Book%20April%202026.pdf) and [GAA sliotar specifications](https://www.gaa.ie/my-gaa/getting-involved/sliotar) for dimensions | Craft silhouette and equipment geometry; source CC0 cloth and wood detail. Use original club identity, number decals and reference-sized gear. Adult match sliotar: 69–72 mm diameter and 110–116 g; choose visual and collision sizes separately after testing visibility. |
| Turf, concrete, asphalt, sky | [ambientCG CC0](https://docs.ambientcg.com/license/), [Concrete034](https://ambientcg.com/a/Concrete034), [Poly Haven CC0](https://polyhaven.com/license), [Kloofendal pure sky](https://polyhaven.com/a/kloofendal_48d_partly_cloudy_puresky) | Keep native 4K turf. Test Concrete034 on a single stand bay and the HDRI as a daylight reference; this HDRI is partly cloudy and is not the final overcast lighting. Judge wear and contrast at broadcast distance. |
| Ground, seats, terraces, crowd | Original modular Blender geometry, procedural seating, original team flags | Build one complete stand bay, aisle, railing and roof junction before scaling. Use Nanite for opaque repeated structures; share atlases and instance distant spectators. Use [Fab licence terms](https://www.fab.com/eula) to screen optional purchases; keep raw restricted assets out of the repo. |
| Audio and broadcast graphics | Original recordings and current foley, [Freesound licences](https://freesound.org/help/faq/#licenses) for vetted gaps | A boot plant, hurley crack, short crowd reaction and outdoor bed first. Record attribution and whether modification and commercial redistribution are allowed for each recording. Do not use samples from a televised match. |

**First integration gate:** a generic hurler must import as one skeletal mesh, maintain the approved sprint and turning feel, and visibly plant the feet and meet the sliotar on a catch and strike. Compare from the same camera and rep, not a studio render alone. Every external asset needs its URL, version or checksum, licence, and source/derived usage recorded before it is committed.

### First authored assets

[AshfieldHurlerRig.blend](../Art/AshfieldHurlerRig.blend) contains the original 1.82 m base and its 59-bone deform rig. [AshfieldHurlerKit.blend](../Art/AshfieldHurlerKit.blend) adds the numbered clothing, helmet, face cage, boots and integrated 91.8 cm ash hurley. Scrub the original rig's frames 1–48 to inspect its deformation proof.

The shared body uses the [pinned MakeHuman base mesh](https://github.com/makehumancommunity/makehuman/blob/a8bc2d54ff0ac92e78ff71431b1023eda42bf482/makehuman/data/3dobjs/base.obj) (CC0; SHA-256 `8e761e6624b8f54536409135d1636da63b32486a90d4897f84e121d144f6fb4c`). No portrait, private sculpt or external motion was used. The hurley geometry and proof pose are original.

Rebuild with Blender 4.5 using the pinned male base and commands in [AshfieldPipeline](AshfieldPipeline.md). The build produces the editable `.blend` and separate skeletal and static FBX files. To reproduce the Unreal scale check, set `ASHFIELD_RIG_OUTPUT` to the staging directory and run `Tools\ValidateHurlerRig.py` in a disposable UE 5.7 project without `/Game/RigReview` assets.
