# Athletic hurler archetypes & GAA equipment: sources, budgets and verification

All six athletic hurler archetypes (`SK_HurlerArchetype_01` .. `SK_HurlerArchetype_06`) are built deterministically by
`Tools/BuildHurlerArchetypes.py` (Blender 4.5.17 LTS) and imported into Unreal Engine 5.7 via
`Tools/ImportHurlerArchetypes.py`. Every mesh binds directly to the existing frozen 59-bone skeleton
(`/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton`) and physics asset
(`/Game/Ashfield/Hurler/SK_AshfieldHurler_PhysicsAsset`) with **zero** bone additions, removals, or rest-pose edits.

There are no portraits, likenesses, real club/county crests, sponsor logos, or third-party proprietary models anywhere in
the character kit. Every surface material uses the existing `/Game/Ashfield/Hurler/Surfaces/` PBR/SSS shaders and the
fictional Ashfield club identity.

## Sources & licences

* **Base anatomy mesh (CC0 1.0):** MakeHuman `base.obj` (commit `a8bc2d54ff0ac92e78ff71431b1023eda42bf482`,
  SHA-256 `8e761e6624b8f54536409135d1636da63b32486a90d4897f84e121d144f6fb4c`, cached in `Saved/HurlerRig/base.obj`).
* **Macro body & cranial targets (CC0 1.0):** Pinned MakeHuman `.target` files in `Saved/MakeHumanTargets/`
  (`caucasian-male-{young,old}`, `african-male-young`, `universal-male-{young,old}-{min,average,max}muscle-{min,average,max}weight`,
  and `male-young-*-idealproportions`), blended with exact bone-joint drift compensation derived from MakeHuman's `joint-*`
  helper groups so all 59 skeleton pivots remain aligned to `0.00 cm`.
* **Sculpted GAA equipment, garments, hair & facial hair (authored here):** Original procedural geometry generated in
  `Tools/BuildHurlerArchetypes.py` (building on `Tools/HurlerKit*.py`):
  * **Mycro/Cooper-style GAA helmet:** Sculpted 3-rib aerodynamic longitudinal crown ridges, front visor peak lip,
    bevelled U-channel rubber brim trim (`HelmetTrim`), thick contoured foam ear-cups around ear vents, Y-split nylon
    chin straps with brushed-steel side D-ring fasteners (`Cage`), ergonomic moulded rubber chin cup & quick-release
    buckle, and refined multi-bar tapered stainless steel faceguard with wide eye-port visibility, forehead J-clips,
    and cheek-flap mounting bolts.
  * **Sculpted athletic jersey, shorts & hooped socks:** Smooth monotonic V-neck collar dip with raised stitched collar
    rib (`JerseyTrim`), diagonal shoulder-to-chest V tension creases, waist-ease & hanging hem drape folds (unique phase
    per archetype), elasticated gathered shorts waistband with drawstring & aglets, side-split curved shorts hem,
    contoured shin-guard relief under hooped socks with ribbed top cuffs & ankle bunching, and freshly ray-conformed
    `Numbers` decal patches (for `M_HurlerNumbers` Inter.ttf).
  * **Laced & studded field boots:** Padded sculpted boot tongue, stitched twin eyestay strips, criss-cross X-pattern
    athletic laces with eyelets & bow, flush heel-counter stabilizer rib, padded collar welt, toe bumper, and 12-stud
    moulded GAA turf outsole grounded cleanly at `z = 0.00 cm`.
  * **Carved ash hurley:** 32-sided carved shaft & bevelled ash bas (`Hurley`), continuous 12-turn sculpted overlapping
    spiral leather grip-tape helix + butt cap collar + finishing tape lip (`HurleyGrip`), and proud flanged steel band
    with 4 domed rivets (`HurleyBand`) preserving the exact `91.8 cm` rest-mount (`butt -22.0 cm`, `tip +69.8 cm`,
    `sweet spot +60.0 cm` on `hurley_grip_r`).

## Archetype roster & budgets

Runtime manifest: `Content/Ashfield/Data/hurler_archetypes.json`.

| Idx | Asset | Role | Build Scale | Head Style | Hair Style | Facial Hair | LOD0 Tris | LOD0–LOD3 Verts (UE 5.7) | Bounds Z (cm) | Hurley (cm) |
|---:|---|---|---:|---|---|---|---:|---|---:|---:|
| 0 | `SK_HurlerArchetype_01` | Classic Athletic Midfielder | `1.00` | `classic_athletic` | `short_textured_crop` | `none` | 164,028 | 101,653 / 33,101 / 17,761 / 9,150 | `0.00 .. 184.48` | `91.80` |
| 1 | `SK_HurlerArchetype_02` | Stocky Powerful Full-Back | `0.97` | `strong_square_jaw` | `buzzcut` | `short_beard` | 169,146 | 105,495 / 34,418 / 18,401 / 9,488 | `0.00 .. 184.48` | `91.80` |
| 2 | `SK_HurlerArchetype_03` | Lean Agile Corner-Forward | `0.99` | `sharp_cheekbones` | `fuller_quiff` | `none` | 166,000 | 102,853 / 33,678 / 18,161 / 9,482 | `0.00 .. 184.65` | `91.80` |
| 3 | `SK_HurlerArchetype_04` | Tall Athletic Half-Back | `1.03` | `defined_brow_athletic` | `wavy_crop` | `goatee_beard` | 166,720 | 104,069 / 33,949 / 18,175 / 9,340 | `0.00 .. 184.50` | `91.80` |
| 4 | `SK_HurlerArchetype_05` | Compact Energetic Wing-Forward | `0.96` | `youthful_rounded` | `side_swept` | `none` | 165,200 | 102,219 / 33,288 / 17,910 / 9,339 | `0.00 .. 184.65` | `91.80` |
| 5 | `SK_HurlerArchetype_06` | Veteran Goalkeeper / Centrefielder | `1.04` | `veteran_pronounced` | `thick_close_crop` | `full_trimmed_beard` | 171,002 | 107,074 / 34,806 / 18,531 / 9,620 | `0.00 .. 184.50` | `91.80` |

## Contract compatibility & dynamic wear support

* **Skeleton & physics asset:** All 6 skeletal meshes bind to `/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton`
  (exact 59 bones including `root`, `pelvis`, `head`, `ball_carry_l`, `hurley_grip_r`, `hurley_bas_r`) and
  `/Game/Ashfield/Hurler/SK_AshfieldHurler_PhysicsAsset`. Max skin influences per vertex = 4; unweighted vertices = 0.
* **20 material slots (exact `UHurlAppearanceComponent::TintPlayer()` order):**
  `SkinBody`, `SkinHead`, `Jersey`, `Shorts`, `Socks`, `Numbers`, `HurleyBand`, `HurleyGrip`, `Hurley`, `Cage`,
  `HelmetTrim`, `Helmet`, `BootSole`, `Boots`, `JerseyTrim`, `Teeth`, `Hair`, `Brows`, `Lashes`, `Eyes`.
  All 20 slots are pre-assigned on import: `M_HurlerNumbers` on `Numbers` and `MI_Hurler_<Slot>` (including `M_HurlerSkin`
  SSS on `SkinBody`/`SkinHead` and `M_HurlerJersey` on `Jersey`) on the other 19 slots.
* **UV channels:** `UVMap` (UV0 packed per-atlas + 0..1 Numbers decals) and `UVTile` (UV1 10 cm world-scale tiling).
* **Baked vertex colors (`Color` attribute, imported via `VertexColorImportOption.REPLACE`):**
  * `R` — `mud_splatter_mask` (boots, socks, knees, lower shorts, elbows, jersey hem with organic splatter modulation)
  * `G` — `grass_stain_mask` (sliding/diving contact zones: knees, outer thighs, hips, elbows, outer shoulders)
  * `B` — `cavity_ao` (geometric crease/groove occlusion for cloth folds, lace channels, vents, and spiral grip valleys)
  * `A` — `cloth_flutter_weight` (0 on fitted torso/waistband, smoothly rising to 1 at loose jersey hem, cuffs & shorts hems for Wave 2 Chaos Cloth or WPO wind flutter)

## Verification metrics & reproduction

* **Visual QA sheets:** `Saved/Fleet/W1C/archetypes_qa.png` (2160x1760, 6 archetypes x 4 views: full front, full 3/4,
  helmeted head 3/4, helmetless face/hair/beard 3/4) and `Saved/Fleet/W1C/equipment_qa.png` (1800x440: boots, hurley grip,
  hurley bas, side Mycro helmet, sculpted torso creases).
* **UE 5.7 import verification (`Saved/Fleet/W1C/ue_import_report.json`):** 6/6 archetypes loaded cleanly after save,
  59/59 bones verified, 20/20 contract slots & `/Game/Ashfield/Hurler/Surfaces/` materials verified, 4/4 skeletal LODs
  verified (`LOD3` ~9.1k–9.6k verts, ~91% reduction), all bounding Z strictly within `184.48 .. 184.65 cm` (target `178–190 cm`).

```powershell
# 1. Build all 6 FBX archetypes, QA sheets, build report & runtime manifest
& "<path-to-blender-4.5.17>\blender.exe" --background --python-exit-code 1 -t 6 `
    Art\AshfieldHurlerRig.blend --python Tools\BuildHurlerArchetypes.py -- `
    --out Saved\Fleet\W1C --write-manifest

# 2. Import into isolated UE 5.7 stage, bind existing skeleton/materials, generate 4 LODs & verify
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Invoke-UnrealPython.ps1 `
    -Script Tools\ImportHurlerArchetypes.py `
    -Project Saved\Fleet\W1C\Stage\Stage.uproject `
    -Env "ASHFIELD_ARCHETYPES_DIR=Saved\Fleet\W1C"
```
