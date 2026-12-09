# Photoreal Rendering Architecture (RTX Hardware Ray Tracing, Daylight & Broadcast Optics)

This document specifies Ashfield Park's DX12 Shader Model 6 photoreal rendering stack: Hardware Ray-Traced Lumen with Hit-Lighting on skinned hurlers, Virtual Shadow Maps, native 1440p TSR presentation, the calibrated bright Irish match-day overcast sky (`T_AshfieldOvercast`), the physical daylight rig in `/Game/Ashfield/Maps/AshfieldPark`, and the `HurlingCameraOptics` broadcast camera & lens optics C++ module.

## 1. RTX Hardware Ray Tracing, Hit-Lighting Lumen & Native 1440p (`Config/`)

Ashfield targets **>= 60 fps at native 1440p** (`r.ScreenPercentage=100`, `r.TSR.History.ScreenPercentage=150`) on RTX 4070 Ti SUPER-class GPUs under DX12 SM6 (`PCD3D_SM6`), configured in `Config\DefaultEngine.ini` and `Config\DefaultDeviceProfiles.ini`:

| Setting | Value | Purpose |
|---|---|---|
| `r.DynamicGlobalIlluminationMethod` | `1` (Lumen) | Multi-bounce sky, turf, and concrete GI across stands and roof soffits |
| `r.ReflectionMethod` | `1` (Lumen) | Physically based reflections on helmets, cages, painted steel, and wet skin |
| `r.RayTracing` / `r.Lumen.HardwareRayTracing` | `True` / `1` | Hardware BVH ray tracing for crisp indirect shadowing and stand-roof bounce |
| `r.Lumen.HardwareRayTracing.LightingMode` | `2` (Hit Lighting) | Full material + direct lighting evaluation at ray hits for GI and reflections |
| `r.Lumen.HardwareRayTracing.HitLighting.SkinnedMesh` | `1` | Accurate hit-lit GI & reflections across all 30 animated skeletal hurlers |
| `r.SkinCache.CompileShaders` | `True` | GPU skin cache required for real-time TLAS updates on skinned meshes |
| `r.Shadow.Virtual.Enable` | `1` | Virtual Shadow Maps (`4096` physical pages, SMRT `4` rays x `2` samples) |
| `r.Nanite.ProjectEnabled` / `r.Nanite.AllowTessellation` | `True` / `1` | High-detail stadium architecture and tessellated venue surfaces |
| `r.AntiAliasingMethod` | `4` (TSR) | Native 100% input resolution with 150% temporal history |
| `r.DefaultFeature.AutoExposure` / `MotionBlur` | `False` / `False` | Locked broadcast exposure (no halftime or camera-cut exposure pumps) |
| `sg.GlobalIlluminationQuality` / `Reflection` / `Shadow` / `PostProcess` / `Effects` | `3` (Epic) | Windows DeviceProfile baseline quality tier |

Camera and unbound post-process Lumen quality overrides (`HurlingCameraOptics::ApplyBroadcastPostProcess` & `AshfieldPostProcess`):

| `FPostProcessSettings` Field | Value | Role |
|---|---|---|
| `LumenFinalGatherQuality` | `1.5` | Tightens screen-probe gather stability on grass, faces, and white kits |
| `LumenReflectionQuality` | `1.5` | Clean glossy helmet clear-coat and painted fascia reflections |
| `LumenSceneLightingQuality` | `1.25` | Higher-fidelity surface cache for secondary bounces |
| `LumenDiffuseColorBoost` | `1.08` | Subtle indirect turf/concrete bounce lift into stand overhangs |
| `LumenSkylightLeaking` / `Tint` | `0.015` / `(0.90, 0.94, 1.0)` | Prevents deep roof pockets from crushing to pure black while keeping AO depth |

## 2. Luminous Bright Irish Match-Day Overcast HDRI Sky (`T_AshfieldOvercast`)

### Provenance & Calibration
- **Base CC0 Asset:** [kloofendal_overcast_puresky](https://polyhaven.com/a/kloofendal_overcast_puresky) (`2k hdr`, 4,335,717 bytes, SHA-256 `312b1b04b7f10057a4f1418abc59d1166c8933cc93fc72051502edaf8d6b2fcd`, Licence: CC0 1.0, stored locally at `Saved\Stadium\downloads\hdri\kloofendal_overcast_puresky_2k.hdr`).
- **Calibration Tool:** `Tools\UpgradeAshfieldDaylight.py` verifies the pinned SHA-256 of the source HDR before generating the calibrated Radiance 32-bit RLE RGBE HDR and importing it into `/Game/Ashfield/Stadium/Lighting/T_AshfieldOvercast` as a linear `UTextureCube` (with `Interchange.FeatureFlags.Import.HDR 0` so `TextureFactory` writes a clean cubemap without Slate UI).
- **Physical Calibration Goals:**
  - Replaces the dim, slate-heavy original sky (mean upper-hemisphere linear luminance `1.2065`) with a radiant silver-white Irish afternoon overcast dome (**`3.3697` mean upper-hemisphere luminance, `2.79x` brighter**, RGB mean `(3.149, 3.379, 3.928)`, zero NaN/Inf, firefly-safe ceiling).
  - Preserves Poly Haven's photographic cloud billows and subtle silver-blue sky openings so helmet clear-coat reflections and Lumen directional sky GI retain three-dimensional variation.
  - Horizontally aligns the cloud deck and layers a physically smooth warm sun-break glow centered at **azimuth `68°`, elevation `36°`** (verified `< 1.0°` peak alignment against UE 5.7's `FImageViewLongLat` cubemap mapping) to match `AshfieldSun` at `FRotator(-36, 68, 0)`.
  - Calibrates the lower hemisphere (`mean lum ~0.71`) with subtle sunlit Irish turf-green and concrete stadium bounce so downward-facing surfaces (Main Stand roof soffits, helmet brims, chins) reflect natural ground bounce rather than a black void.

## 3. Physical Daylight Rig (`/Game/Ashfield/Maps/AshfieldPark`)

Rebuilt cleanly by `Tools\UpgradeAshfieldDaylight.py` and mirrored at runtime by `HurlingCameraOptics::ConfigureDaylightRig`:

| Actor / Component | Key Calibrated Parameters | Broadcast Daylight Role |
|---|---|---|
| `AshfieldSun` (`UDirectionalLightComponent`) | `Pitch=-36°`, `Yaw=68°`, `Intensity=3.8`, `Color=(255,250,240)`, `LightSourceAngle=3.2°`, `ContactShadowLength=0.16`, `DynamicShadowDistance=20000 cm`, `CloudShadowStrength=0.25` | Crisp warm-white sun cutting through thin overcast; grounded boot/turf contact shadows with natural soft penumbra (replaces smeared `6.5°` blobs) |
| `AshfieldSkyLight` (`USkyLightComponent`) | `Intensity=1.65`, `Color=(248,252,255)`, `SourceType=SLS_SpecifiedCubemap` (`T_AshfieldOvercast`), `bLowerHemisphereIsBlack=false`, `LowerHemisphereColor=(0.18,0.22,0.16)`, `bCloudAmbientOcclusion=false` | Bright silver-white overcast top-fill keeping stands, crowd rows, and shaded kits readable without crushing to black |
| `AshfieldSkyAtmosphere` (`USkyAtmosphereComponent`) | `MultiScatteringFactor=1.35`, `RayleighScatteringScale=0.030`, `MieScatteringScale=0.0075`, `MieAnisotropy=0.76`, `SkyLuminanceFactor=(1.22,1.24,1.28)`, `AerialPerspectiveViewDistanceScale=0.85` | Radiant maritime Irish afternoon sky dome with bright horizon luminance |
| `AshfieldClouds` (`UVolumetricCloudComponent`) | `LayerBottomAltitude=2.8 km`, `LayerHeight=5.5 km`, `GroundAlbedo=(156,178,142)`, `SkyLightCloudBottomOcclusion=0.15`, `StormClouds=0.0`, pale-white `Cloud_AlbedoColor`, boosted `Multiscatter_Controls=(0.82,0.34,0.14,1.0)` | Luminous pale-white Irish stratocumulus deck that never darkens into storm grey |
| `AshfieldFog` (`UExponentialHeightFogComponent`) | `FogDensity=0.00055`, `FogHeightFalloff=0.24`, `StartDistance=4500 cm`, `FogMaxOpacity=0.38`, `Inscattering=(0.84,0.89,0.94)`, `DirectionalInscattering=(1.0,0.98,0.93)` | Clean cool-silver aerial depth behind stands & perimeter trees while keeping the full foreground pitch crystal clear |
| `AshfieldPostProcess` (`APostProcessVolume`) | `Unbound=true`, ACES Filmic tone curve, broadcast color balance, bloom/vignette, RTX Lumen overrides | Matches `HurlingCameraOptics` baseline immediately in editor viewports and PIE |

## 4. Broadcast Camera & Lens Optics (`Source\HurlingGame\HurlingCameraOptics.h/.cpp`)

`HurlingCameraOptics` provides three stateless/helper entry points for `AHurlingPlayer`, `AHurlingPitch`, and `UHurlingReplaySubsystem`:

1. **`ApplyBroadcastPostProcess(FPostProcessSettings& PP, const UHurlingLookSettings& Look, bool bCloseUpOrReplay, float FocusDistanceCm)`**:
   - **ACES Filmic Tone Mapping:** `FilmSlope = 0.86`, `FilmToe = 0.52`, `FilmShoulder = 0.24`, `FilmBlackClip = 0.0`, `FilmWhiteClip = 0.04` — lifts dark stand shadows cleanly off black while holding crisp athletic highlights on white shorts, helmets, sliotar, and sunlit grass.
   - **Broadcast Color Balance:** `WhiteTemp = 6450 K`, `ColorGain = (1.015, 1.010, 1.000, 1.0)`, `ColorGainShadows = (1.010, 1.020, 1.045, 1.0)`, `ColorGammaShadows = (1.030, 1.030, 1.040, 1.0)`, restrained `Look.Saturation` & `Look.Contrast` (with `+0.02` contrast punch in close-ups/replays).
   - **Clean Lens Response:** Low bloom (`0.14` target) gated by `BloomThreshold = 1.20` so diffuse sky and white jerseys never glow plastically; subtle lens vignette (`0.10` wide, `+0.05` close-up/replay); `FilmGrainIntensity = 0` and `SceneFringeIntensity = 0`.
   - **Telephoto Broadcast Depth of Field:** Super35 `24.576 mm` sensor, 7-blade diaphragm (`MinFstop = 1.4`, `DepthBlurRadius = 0`). Completely bypassed (`f/11`, `FocalDistance = 0`) during wide Broadcast/Tactical play so all 30 players remain razor-sharp with zero DOF GPU cost; engages `f/2.8` focused at `FocusDistanceCm` during close-ups, goal celebrations, and slow-motion Instant Replays.
   - **Lumen Quality Overrides:** Sets `LumenFinalGatherQuality = 1.5`, `LumenReflectionQuality = 1.5`, `LumenSceneLightingQuality = 1.25`, `LumenDiffuseColorBoost = 1.08`, and subtle `LumenSkylightLeaking = 0.015`.
2. **`UpdateBroadcastDepthOfField(PP, bCloseUpOrReplay, TargetFocusDistanceCm, DeltaSeconds, InOutDofBlend, InOutSmoothedFocusCm)`**:
   - Frame-rate-independent aperture ramp (`1/f` interpolation from `f/11` to `f/2.8`) and focus rack smoothing for seamless transitions into/out of close-ups and replays.
3. **`ConfigureDaylightRig(Sun, SkyFill, Haze, Clouds, Look, Atmosphere = nullptr)`**:
   - Runtime authoritative synchronizer for the stadium's directional sun, cubemap skylight, distant aerial fog, luminous volumetric clouds, and optional sky atmosphere.

## 5. Rebuild & Verification Commands

```powershell
# 1. Calibrate luminous Irish overcast HDR (verifies CC0 SHA-256, luminance boost, sun alignment, zero NaN/Inf)
Saved\Stadium\venv\Scripts\python.exe Tools\UpgradeAshfieldDaylight.py --calibrate-hdr

# 2. Import T_AshfieldOvercast (UTextureCube) and rebuild /Game/Ashfield/Maps/AshfieldPark in an isolated stage
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Invoke-UnrealPython.ps1 `
    -Script Tools\UpgradeAshfieldDaylight.py -Project Saved\Fleet\R1D\S\Stage.uproject

# 3. Compile HurlingCameraOptics C++ module in an isolated build stage
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\Stage-Ashfield.ps1 `
    -Stage Saved\Fleet\R1D\C -Sync -Build
```
