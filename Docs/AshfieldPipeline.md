# Ashfield asset pipeline contract

Every Ashfield asset is authored in Blender 4.5 with Python, validated by importing into a disposable Unreal Engine 5.7 project, and only then wired into the game. This page is the contract between the asset scripts. Everything here was verified end to end: a Blender pose and the same pose imported into Unreal agree to within 0.000 cm.

## Units, axes and names

* **1 Blender unit = 1 centimetre.** Scenes use metric units with unit scale 0.01 (`HurlerCommon.use_centimetres()`), so Blender's FBX exporter writes centimetres with no scale factors and Unreal imports at true size. Never author in metres.
* Characters face **Blender -Y**, with +Z up and the character's left on +X. FBX export keeps Blender's native axes (forward -Y, up Z). Unreal then maps Blender `(x, y, z)` to mesh space `(x, -y, z)`: the character faces +Y with its left side on +X, exactly like Epic's mannequin, and the in-game mesh component uses a relative yaw of -90 degrees.
* The armature **object** is named `Armature`. Unreal drops that node, so `root` is the skeleton's top bone. The body mesh object is `SK_AshfieldHurler`.
* Exported skeleton = bones with `use_deform = True`. All contract bones are deform bones (including `root` and the socket helpers). IK controls and other authoring-only bones must have `use_deform = False`; they are then left out of every FBX automatically.
* Asset names follow Epic's prefixes: `SK_` skeletal mesh, `SM_` static mesh, `A_` animation, `M_`/`MI_` material, `T_<Name>_BC|N|ORM|M|E` textures (base colour, normal, packed occlusion-roughness-metallic, mask, emissive). Files are lowercase-free PascalCase with no spaces.

## Hurler skeleton (59 bones)

`HurlerCommon.SKELETON_BONES` is the single source of truth and `BuildHurlerRig.py` the only place that creates it.

* Spine and head: `root`, `pelvis`, `spine_01..03`, `neck`, `head`.
* Arms: `clavicle`, `upperarm`, `lowerarm`, `hand`, and `thumb|index|middle|ring|pinky_01..03`, each with a `_l` or `_r` suffix.
* Legs: `thigh`, `calf`, `foot`, `ball` with `_l`/`_r`.
* Helpers (deform bones with no mesh weights unless a rigid part is bound to them): `jaw`, `eye_l`, `eye_r` (children of `head`), `ball_carry_l` (palm socket on `hand_l`, 3.6 cm off the palm along its normal, where the carried sliotar rests), `hurley_grip_r` and its child `hurley_bas_r`.
* `hurley_grip_r` mounts the hurley on the right fist; its Y axis runs along the handle toward the bas. In the rest mount, the butt is at -22 cm, the bas sweet spot at +60 cm, and the tip at +69.8 cm (91.8 cm overall). Full-length strikes key the mount +17 cm along the shaft, so the butt is 5 cm behind the centre of the right fist; the left guide hand closes 10 cm farther along toward the bas. The mesh length and skeleton rest positions do not change. To find the bas face, project the right palm's rest direction perpendicular to the shaft, as in `BuildHurlerRig.hurley_basis`; the face does not necessarily coincide with a local FBX bone axis.
* Joint positions come from the pinned CC0 MakeHuman joint helpers, so the skeleton fits the athlete exactly. Rebuilding the rig changes the resting pose numerically; every animation script must read bone positions from the rig rather than hard-code limb lengths.

## Tools

| Tool | Purpose |
|---|---|
| `Tools/MakeMaleBase.py` | Blends MakeHuman's CC0 macro targets into an adult male athlete (young, Caucasian, lean and muscular). |
| `Tools/BuildHurlerRig.py` | Builds the body, skeleton, helper bones, skin weights and hurley; writes `AshfieldHurlerRig.blend`, `SK_AshfieldHurler.fbx`, `SM_AshfieldHurley.fbx`, optional `A_Proof.fbx`, and `rig_reference.json`. |
| `Tools/HurlerCommon.py` | Units, the skeleton contract and the validated FBX export helpers `export_skeletal_mesh`, `export_static_mesh`, `export_animation`. Always export through these. |
| `Tools/RenderSheet.py` | Headless contact sheets (Workbench, EEVEE or Cycles) for visual checks: rows are frames, columns are views. |
| `Tools/ValidateHurlerRig.py` + `Tools/Invoke-UnrealPython.ps1` | Imports the FBX files into the disposable project `Saved/RigStage`, then checks size, orientation, skeleton root and pose-for-pose animation parity. |

Reproduce the rig:

```powershell
python Tools\MakeMaleBase.py --base <base.obj> --out <base_male.obj>
blender --background --python-exit-code 1 --python Tools\BuildHurlerRig.py -- --base <base_male.obj> --out <staging> --proof-fbx
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Invoke-UnrealPython.ps1 -Script Tools\ValidateHurlerRig.py -Env "ASHFIELD_RIG_OUTPUT=<staging>"
```

`base.obj` is the [pinned MakeHuman base mesh](https://github.com/makehumancommunity/makehuman/blob/a8bc2d54ff0ac92e78ff71431b1023eda42bf482/makehuman/data/3dobjs/base.obj) (CC0; SHA-256 `8e761e6624b8f54536409135d1636da63b32486a90d4897f84e121d144f6fb4c`).

## Textures

* Hero surfaces seen close (hurler kit, face, hurley, sliotar, goal furniture) get 4096 x 4096 maps; surfaces seen at broadcast distance get 2048 or 1024. Never ship a 4K map where one texel is smaller than a screen pixel at the nearest camera.
* Source maps are PNG (lossless) or high-quality JPEG from the CC0 source. Colour maps are sRGB; normal, ORM and mask maps are linear. Normal maps authored in Blender are OpenGL (green up); set `flip_green_channel` on import, because Unreal expects DirectX (green down).
* Pack occlusion in R, roughness in G and metallic in B (`_ORM`) so each surface needs three texture samples at most.
* Prefer real photogrammetry from CC0 libraries (ambientCG, Poly Haven) for generic materials, and procedurally authored detail for anything team- or hurling-specific. Generated textures must be deterministic from the script and seed.

## Sources and licences

Only assets that are CC0 or authored here may enter the repository. Record every external source in `Docs/AshfieldSources.md` with its URL, version or checksum, licence, and how it was transformed. Do not commit raw downloads; commit the scripts that fetch them and the cooked results. Do not use any portrait, likeness, or private asset in shared output.

## Staging and review

* Build and review under `Saved/` (ignored by Git). Final authored sources go in `Art/*.blend` and `Tools/*.py`; cooked Unreal assets go in `Content/Ashfield/`.
* Every deliverable needs a contact-sheet render (`RenderSheet.py`) looked at by eye, and a successful import through `Invoke-UnrealPython.ps1`. Report what was verified and what was not.
