# Photoreal Hurler Character Surfaces (UE 5.7 RTX Lumen)

All character materials and textures in `/Game/Ashfield/Hurler/Surfaces/` have been upgraded to physically based UE 5.7
photoreal shaders built for DX12 `PCD3D_SM6`, SkinCache, and Hardware Ray Tracing Lumen HitLighting. Every asset
strictly preserves the 20-slot material contract (`UHurlAppearanceComponent::TintPlayer()`, `AHurlingPortraitRig::ApplyKitMaterials()`,
and `HurlingPracticeTests.cpp`) across all 6 hurler archetypes (`SK_HurlerArchetype_01..06`) and `SK_AshfieldHurler`.

## Shaders & Shading Models

| Master Material / Profile | Shading Model | Assigned Instances (`MI_Hurler_*`) | Key Physically Based Features |
|---|---|---|---|
| `SP_HurlerSkin` | `USubsurfaceProfile` | Referenced by `M_HurlerSkin` | Burley AFIS normalized diffusion (`MeanFreePathDistance = 1.45 cm`, warm hemoglobin `MeanFreePathColor = (1.0, 0.14, 0.08)`), dual-lobe skin specular (`Roughness0 = 0.72`, `Roughness1 = 1.32`, `LobeMix = 0.82`, `IOR = 1.42`). |
| `M_HurlerSkin` | `MSM_SubsurfaceProfile` | `SkinHead`, `SkinBody` | Seamless 360-degree `PreSkinnedPosition` cylindrical projection (`T_HurlerHeadAnat_BC`, `T_HurlerHeadAnat_ARM`) baked directly from `SK_HurlerArchetype_01` 3D geometry so facial landmarks align identically across all 6 archetypes regardless of UV0 packing rotation. Includes three-zone facial chromaticity (warm forehead, subtle rosy cheeks/nose/ears, natural male athletic lips, cool-olive jaw follicle undertone, darkened nostrils/eyelid creases), per-zone roughness (T-zone `0.34`, lips `0.30`, cheeks `0.46`, jaw/neck `0.55`, body `0.56`), 2K micro-pore & Langer-line normal map (`T_HurlerSkin_N`), 64-ray 3D hemisphere AO × `VertexColor.B` wired to `MP_AMBIENT_OCCLUSION`, `SubsurfaceOpacity` (`0.92` head / `0.85` body) wired to `Opacity`, plus dynamic `MudAmount`/`GrassStainAmount`/`SweatAmount`. |
| `M_HurlerJersey` | `MSM_Cloth` | `Jersey` | Microfiber grazing fuzz sheen (`SubsurfaceColor` + `CustomData0` Cloth Amount `0.76`), real CC0 2K `Fabric030` weave BC/Normal/Roughness/AO (`T_HurlerCloth_BC/N/RA`), breathable athletic side panels, contoured stitched seams, original embroidered Ashfield shield crest with crossed ash hurleys, `VertexColor.B` fold/crease AO wired into `MP_AMBIENT_OCCLUSION`, chest/back sweat absorption darkening, and dynamic `MudAmount`/`GrassStainAmount`/`SweatAmount`. |
| `M_HurlerCloth` | `MSM_Cloth` | `Shorts`, `Socks`, `JerseyTrim` | Shared `MSM_Cloth` microfiber fuzz & CC0 2K `Fabric030` weave pipeline (`Roughness 0.80..0.90`, `ClothFuzz 0.68..0.92`), authentic GAA twin-hooped accent cuff bands on `MI_Hurler_Socks` (`HoopAmount = 1.0`, driven by `SecondaryColor`), `VertexColor.B` crease AO, and live `MudAmount`/`GrassStainAmount`/`SweatAmount`. |
| `M_HurlerHelmet` | `MSM_ClearCoat` | `Helmet` | Injection-moulded polycarbonate Mycro/Cooper shell (`ClearCoat = 0.88`, `ClearCoatRoughness = 0.08`) with real CC0 2K `Plastic011` micro-orange-peel & fine hurley-clash micro-scuff variation (`T_HurlerHelmet_N/R`), `VertexColor.B` vent & crown-rib AO, and dynamic dirt dulling. |
| `M_HurlerHair` | `MSM_DefaultLit` (Anisotropic) | `Hair`, `Brows`, `Lashes` | Rest-space crown-to-tip & downward-beard strand flow UV (UV0 curve-aligned on `Brows`/`Lashes`), crisp 2K directional strand-flow `T_HurlerHair_BC/N/R`, real GGX `Anisotropy` (`0.64` hair / `0.45` brows / `0.35` lashes) with highlight-shift breakup, root-to-tip tonal variation, and `VertexColor.B` × strand-depth root AO. |
| `M_HurlerEyes` | `MSM_ClearCoat` | `Eyes` | Wet cornea (`ClearCoat = 1.0`, `ClearCoatRoughness = 0.035`, `Roughness = 0.04` cornea / `0.09` sclera) with exact `PreSkinnedPosition` eye-center projection `(±3.09, +13.58, 170.68)` (0.00 cm alignment across all 6 archetypes & `SK_AshfieldHurler`), photoreal 2K sclera + fine micro-veins + charcoal limbal ring + detailed hazel/slate/amber radial iris stroma + deep pupil (`T_HurlerEye_BC`), concave iris caustic-bowl normal (`T_HurlerEye_N`), and upper-eyelid orbital shadow AO (`T_HurlerEye_R`). |
| `M_HurlerSurface` | `MSM_DefaultLit` | `Boots`, `BootSole`, `Hurley`, `HurleyGrip`, `Cage`, `HurleyBand`, `HelmetTrim`, `Teeth` | Real CC0 2K `Leather026`, `Wood049`, and brushed stainless `Metal049A` BC/Normal/Roughness maps (`RoughnessContrast` micro-variation), brushed steel `Metallic = 0.90` on `Cage` and `0.88` on `HurleyBand`, polished Irish ash wood grain on `Hurley`, `VertexColor.B` cavity AO wired into `MP_AMBIENT_OCCLUSION`, and `MudAmount`/`GrassStainAmount` gated by per-slot `WearMaskScale`. |
| `M_HurlerNumbers` | `BLEND_MASKED` | `Numbers` (`M_HurlerNumbers` + `MI_Hurler_Numbers`) | Crisp `Inter.ttf` 2048×256 numeral atlas (`DigitA`, `DigitB`, `Color`), flush `0.08 cm` `VertexNormalWS` WPO lift, subtle `Fabric030` cloth weave normal relief (`0.38`), `VertexColor.B` fold AO, and dynamic `MudAmount`/`GrassStainAmount`/`SweatAmount`. |

All 8 master materials use native `MaterialExpressionTextureSample` nodes with zero raw HLSL `.Sample()` or `ddx`/`ddy`/`fwidth` calls inside `Custom` nodes, guaranteeing clean DX12 `PCD3D_SM6` + Hardware Ray Tracing Lumen HitLighting compilation.

## Texture Sources & Licences

* **3D Head Geometry & Raytraced AO Bake:** Derived from `SK_HurlerArchetype_01.fbx` (CC0 1.0 MakeHuman `base.obj` anatomy) via 64-ray Fibonacci hemisphere BVH raycasting in Blender 4.5.17 (`T_HurlerHeadAnat_BC`, `T_HurlerHeadAnat_ARM`).
* **Procedural 2K Photoreal Maps (authored in `Tools/BuildHurlerPhotorealSurfaces.py`):** `T_HurlerSkin_BC/N/R`, `T_HurlerEye_BC/N/R`, `T_HurlerHair_BC/N/R`.
* **CC0 1.0 Photogrammetry Scans (ambientCG, 2048×2048):**
  * `Fabric030` (`Color`, `NormalGL`, `Roughness`, `AmbientOcclusion`) -> `T_HurlerCloth_BC`, `T_HurlerCloth_N`, `T_HurlerCloth_RA`
  * `Leather026` (`Color`, `NormalGL`, `Roughness`) -> `T_HurlerLeather_BC`, `T_HurlerLeather_N`, `T_HurlerLeather_R`
  * `Wood049` (`Color`, `NormalGL`, `Roughness`) -> `T_HurlerAsh_BC`, `T_HurlerAsh_N`, `T_HurlerAsh_R`
  * `Plastic011` (`NormalGL`, `Roughness`) + fine clash micro-scuffs -> `T_HurlerHelmet_N`, `T_HurlerHelmet_R`
  * `Metal049A` (`Color`, `NormalGL`, `Roughness`) + brushed stainless grain -> `T_HurlerMetal_BC`, `T_HurlerMetal_N`, `T_HurlerMetal_R`
* **Typography (SIL OFL 1.1):** `Inter.ttf` -> `T_HurlerNumbers_M` (2048×256).

## Wave 2 Dynamic Parameter Wiring Contract

All wear/sweat parameters default to `0.0` so players start clean at throw-in and accumulate match dirt/sweat dynamically via `UMaterialInstanceDynamic::SetScalarParameterValue(...)` on each slot MID in `AHurlingPlayer`:

* **`MudAmount` (`0.0 .. 1.0`, default `0.0`)** — Driven by `VertexColor.R` (`mud_splatter_mask` on boots, socks, knees, shorts, jersey hem, elbows, hurley). Darkens albedo to wet Irish peat mud, raises roughness, dampens `MSM_Cloth` fuzz, `MSM_ClearCoat` gloss, `Metallic`, and `MSM_SubsurfaceProfile` scatter radius.
* **`GrassStainAmount` (`0.0 .. 1.0`, default `0.0`)** — Driven by `VertexColor.G` (`grass_stain_mask` on sliding/diving knees, thighs, hips, elbows, outer shoulders, hurley bas). Blends chlorophyll turf smears without overriding heavy mud.
* **`SweatAmount` (`0.0 .. 1.0`, default `0.0`)** — Lowers skin roughness up to `-0.24` (strongest on forehead/nose/cheeks/forearms) and boosts skin specular (`0.42 -> 0.56`); creates realistic sweat-darkened damp absorption patches on the upper chest & center back of `M_HurlerJersey` and slicks damp `M_HurlerHair`.

## Reproduction & Verification

```powershell
# 1. Bake all 26 photoreal 2K textures + Blender 4.5.17 3D head AO + visual QA contact sheet
& "Saved\Stadium\venv\Scripts\python.exe" Tools\BuildHurlerPhotorealSurfaces.py `
    --out Saved\Fleet\R1A\Textures

# 2. Import textures, create SP_HurlerSkin + 8 photoreal masters, reparent & tune all 20 MI_Hurler_* in stage
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Invoke-UnrealPython.ps1 `
    -Script Tools\UpgradeHurlerPhotorealMaterials.py `
    -Project Saved\Fleet\R1A\S\Stage.uproject `
    -Env "ASHFIELD_HURLER_SURFACES=Saved\Fleet\R1A\Textures"

# 3. Verify real DX12 PCD3D_SM6 + Hardware Ray Tracing CookAll (0 errors, 0 warnings)
& "C:\Program Files\Epic Games\UE_5.7\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" `
    Saved\Fleet\R1A\S\Stage.uproject -run=Cook -TargetPlatform=Windows -CookAll -unattended -nop4
```

* **CookAll Verification (`Saved/Fleet/R1A/cook_sm6.log`):** Exit code `0`, `Success - 0 error(s), 0 warning(s)`, 55/55 packages in `/Game/Ashfield/Hurler/Surfaces/` cooked cleanly (`394` DX12 `PCD3D_SM6` + HWRT + Anisotropy shaders compiled, 0 `Failed to compile Material` messages).
* **Visual QA Sheet:** `Saved/Fleet/R1A/photoreal_surfaces_qa.png`.
