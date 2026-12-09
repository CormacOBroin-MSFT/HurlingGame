"""Calibrate Ashfield's bright Irish match-day overcast HDRI sky and rebuild /Game/Ashfield/Maps/AshfieldPark.

Two execution modes:
1. Standalone HDR calibration (uses Saved/Stadium/venv/Scripts/python.exe with numpy + Pillow):
       Saved\\Stadium\\venv\\Scripts\\python.exe Tools\\UpgradeAshfieldDaylight.py --calibrate-hdr
   Reads the pinned CC0 Poly Haven overcast sky (kloofendal_overcast_puresky_2k.hdr, SHA-256 verified),
   calibrates it into a luminous silver-white Irish match-day overcast HDR dome (~2.75x brighter upper
   hemisphere with a subtle warm sun-break aligned to Ashfield's sun at azimuth 68 deg, elevation 36 deg,
   and grounded stadium lower-hemisphere bounce), validates zero NaN/Inf, and writes a Radiance RGBE .hdr.

2. Unreal Editor Python import & level rebuild (via Tools\\Invoke-UnrealPython.ps1):
       powershell -NoProfile -ExecutionPolicy Bypass -File Tools\\Invoke-UnrealPython.ps1 `
           -Script Tools\\UpgradeAshfieldDaylight.py -Project Saved\\Fleet\\R1D\\S\\Stage.uproject
   Ensures the calibrated HDR exists (running mode 1 via the Stadium venv if needed), disables Interchange
   HDR import so TextureFactory produces a clean UTextureCube at /Game/Ashfield/Stadium/Lighting/T_AshfieldOvercast,
   and rebuilds /Game/Ashfield/Maps/AshfieldPark with the physical Irish daylight rig and ACES Filmic
   PostProcessVolume baseline.
"""

from __future__ import annotations

import argparse
import hashlib
import math
import os
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
RAW_HDR_SOURCE = REPO_ROOT / "Saved" / "Stadium" / "downloads" / "hdri" / "kloofendal_overcast_puresky_2k.hdr"
RAW_HDR_SHA256 = "312b1b04b7f10057a4f1418abc59d1166c8933cc93fc72051502edaf8d6b2fcd"
STADIUM_VENV_PYTHON = REPO_ROOT / "Saved" / "Stadium" / "venv" / "Scripts" / "python.exe"
DEFAULT_CALIBRATED_HDR = REPO_ROOT / "Saved" / "Fleet" / "R1D" / "S" / "T_AshfieldOvercast_BrightIrish.hdr"
DEFAULT_PREVIEW_PNG = REPO_ROOT / "Saved" / "Fleet" / "R1D" / "S" / "T_AshfieldOvercast_Compare.png"

LEVEL_PATH = "/Game/Ashfield/Maps/AshfieldPark"
SKY_DEST_PATH = "/Game/Ashfield/Stadium/Lighting"
SKY_ASSET_NAME = "T_AshfieldOvercast"
CLOUD_MAT_OBJECT_PATH = "/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst.m_SimpleVolumetricCloud_Inst"

# Sun geometry matching Config/DefaultGame.ini and HurlingCameraOptics.
SUN_ELEVATION_DEG = 36.0
SUN_AZIMUTH_DEG = 68.0


def _read_rgbe_hdr(path: Path):
    """Decode a Radiance 32-bit RGBE (.hdr) image into a float32 (H, W, 3) linear radiance array."""
    import numpy as np

    with path.open("rb") as fh:
        while True:
            line = fh.readline()
            if line in (b"\n", b"\r\n", b""):
                break
        res_line = fh.readline().decode("ascii").strip()
        parts = res_line.split()
        if len(parts) != 4 or parts[0] != "-Y" or parts[2] != "+X":
            raise RuntimeError(f"Unsupported Radiance HDR resolution line: {res_line!r}")
        height, width = int(parts[1]), int(parts[3])
        raw = fh.read()

    data = np.empty((height, width, 4), dtype=np.uint8)
    idx = 0
    for y in range(height):
        if raw[idx] == 2 and raw[idx + 1] == 2 and ((raw[idx + 2] << 8) | raw[idx + 3]) == width:
            idx += 4
            for ch in range(4):
                x = 0
                while x < width:
                    code = raw[idx]
                    idx += 1
                    if code > 128:
                        count = code - 128
                        val = raw[idx]
                        idx += 1
                        data[y, x : x + count, ch] = val
                        x += count
                    else:
                        count = code
                        data[y, x : x + count, ch] = np.frombuffer(raw, dtype=np.uint8, count=count, offset=idx)
                        idx += count
                        x += count
        else:
            data[y] = np.frombuffer(raw, dtype=np.uint8, count=width * 4, offset=idx).reshape(width, 4)
            idx += width * 4

    rgb = data[:, :, :3].astype(np.float32)
    exp = data[:, :, 3].astype(np.int32)
    mask = exp > 0
    out = np.zeros((height, width, 3), dtype=np.float32)
    scale = np.ldexp(1.0, exp[mask] - (128 + 8)).astype(np.float32)
    out[mask] = (rgb[mask] + 0.5) * scale[:, None]
    return out


def _encode_rle_channel(scanline_bytes: bytes) -> bytes:
    """Encode a single scanline channel using standard Radiance adaptive RLE."""
    n = len(scanline_bytes)
    out = bytearray()
    i = 0
    while i < n:
        # Check for a run of identical bytes (minimum length 4 to be worthwhile).
        run_len = 1
        while i + run_len < n and run_len < 127 and scanline_bytes[i + run_len] == scanline_bytes[i]:
            run_len += 1
        if run_len >= 4:
            out.append(128 + run_len)
            out.append(scanline_bytes[i])
            i += run_len
        else:
            start = i
            i += 1
            while i < n and (i - start) < 128:
                if i + 3 < n and scanline_bytes[i] == scanline_bytes[i + 1] == scanline_bytes[i + 2] == scanline_bytes[i + 3]:
                    break
                i += 1
            chunk_len = i - start
            out.append(chunk_len)
            out.extend(scanline_bytes[start:i])
    return bytes(out)


def _write_rgbe_hdr(path: Path, img, comment: str) -> None:
    """Encode a float32 (H, W, 3) linear radiance image into Radiance 32-bit RLE RGBE (.hdr)."""
    import numpy as np

    height, width, channels = img.shape
    if channels != 3:
        raise ValueError(f"Expected 3-channel RGB image, got shape {img.shape}")

    img = np.clip(np.asarray(img, dtype=np.float32), 0.0, 1e6)
    max_rgb = np.max(img, axis=2)
    rgbe = np.zeros((height, width, 4), dtype=np.uint8)
    mask = max_rgb > 1e-32
    mantissa, exp = np.frexp(max_rgb[mask])
    scale = (mantissa * 256.0) / max_rgb[mask]
    scaled = np.clip(np.floor(img[mask] * scale[:, None]), 0.0, 255.0).astype(np.uint8)
    rgbe[mask, :3] = scaled
    rgbe[mask, 3] = np.clip(exp + 128, 1, 255).astype(np.uint8)

    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as fh:
        fh.write(b"#?RADIANCE\n")
        fh.write(f"# {comment}\n".encode("ascii"))
        fh.write(b"FORMAT=32-bit_rle_rgbe\n\n")
        fh.write(f"-Y {height} +X {width}\n".encode("ascii"))
        row_header = bytes([2, 2, (width >> 8) & 0xFF, width & 0xFF])
        for y in range(height):
            fh.write(row_header)
            row = rgbe[y]
            for ch in range(4):
                fh.write(_encode_rle_channel(row[:, ch].tobytes()))


def _save_preview_comparison(old_img, new_img, preview_path: Path) -> None:
    """Write a 3-panel ACES tone-mapped QA strip: Original / Calibrated (same EV) / Calibrated (-1.5 EV detail)."""
    import numpy as np
    from PIL import Image

    def tonemap(hdr, exposure=0.55):
        x = np.maximum(hdr * exposure, 0.0)
        a, b, c, d, e = 2.51, 0.03, 2.43, 0.59, 0.14
        mapped = np.clip((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0)
        srgb = np.where(mapped <= 0.0031308, mapped * 12.92, 1.055 * np.power(mapped, 1.0 / 2.4) - 0.055)
        return np.clip(np.round(srgb * 255.0), 0, 255).astype(np.uint8)

    # Downsample 2x so the 3-panel strip is compact (1024x1536).
    p_old = Image.fromarray(tonemap(old_img[::2, ::2], exposure=0.55))
    p_same = Image.fromarray(tonemap(new_img[::2, ::2], exposure=0.55))
    p_detail = Image.fromarray(tonemap(new_img[::2, ::2], exposure=0.55 / 2.8))
    canvas = Image.new("RGB", (p_old.width, p_old.height * 3))
    canvas.paste(p_old, (0, 0))
    canvas.paste(p_same, (0, p_old.height))
    canvas.paste(p_detail, (0, p_old.height * 2))
    preview_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(preview_path)


def calibrate_hdr(source_path: Path, out_path: Path, preview_path: Path | None = None) -> dict:
    """Calibrate the pinned CC0 Poly Haven overcast sky into a radiant bright Irish match-day HDRI."""
    import numpy as np

    source_path = source_path.resolve()
    digest = hashlib.sha256(source_path.read_bytes()).hexdigest()
    if digest != RAW_HDR_SHA256:
        raise RuntimeError(f"Unexpected SHA-256 for {source_path}: {digest} (expected {RAW_HDR_SHA256})")

    src = _read_rgbe_hdr(source_path)
    height, width, _ = src.shape
    luma_w = np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
    old_lum = np.tensordot(src, luma_w, axes=([2], [0]))
    old_upper_mean = float(old_lum[: height // 2].mean())

    # Exact UE 5.7 LongLat-to-World mapping (verified against TextureCompressorModule.cpp FImageViewLongLat):
    #   u = (1 + atan2(wx, -wy) / pi) / 2  =>  phi = (2*u - 1) * pi
    #   v = acos(wz) / pi                  =>  theta = v * pi
    #   (wx, wy, wz) = (sin(theta)*sin(phi), -sin(theta)*cos(phi), cos(theta))
    elev_rad = math.radians(SUN_ELEVATION_DEG)
    az_rad = math.radians(SUN_AZIMUTH_DEG)
    # AshfieldSun rotates by FRotator(-SunElevation, SunAzimuth, 0); light shines along forward vector F,
    # so the sky direction TOWARD the sun is S = -F.
    sun_dir = np.array(
        [
            -math.cos(elev_rad) * math.cos(az_rad),
            -math.cos(elev_rad) * math.sin(az_rad),
            math.sin(elev_rad),
        ],
        dtype=np.float32,
    )
    sun_dir /= float(np.linalg.norm(sun_dir))
    u_sun = (1.0 + math.atan2(float(sun_dir[0]), float(-sun_dir[1])) / math.pi) * 0.5

    # Align the source HDR's existing brightest cloud break horizontally to Ashfield's sun azimuth.
    _, max_x = np.unravel_index(int(np.argmax(old_lum[: height // 2])), (height // 2, width))
    u_src_bright = (max_x + 0.5) / width
    roll_px = int(round((u_sun - u_src_bright) * width))
    rolled = np.roll(src, shift=roll_px, axis=1).astype(np.float32)
    rolled_lum = np.tensordot(rolled, luma_w, axes=([2], [0]))

    # Pixel spherical directions in UE world space.
    u = (np.arange(width, dtype=np.float32) + 0.5) / float(width)
    v = (np.arange(height, dtype=np.float32) + 0.5) / float(height)
    phi = (2.0 * u - 1.0) * np.float32(math.pi)
    theta = v * np.float32(math.pi)
    sin_t = np.sin(theta)[:, None]
    cos_t = np.cos(theta)[:, None]
    wx = sin_t * np.sin(phi)[None, :]
    wy = -sin_t * np.cos(phi)[None, :]
    wz = np.broadcast_to(cos_t, (height, width))

    # --- Upper hemisphere: radiant bright silver-white Irish afternoon overcast sky ---
    # 1. Preserve the rich photographic Poly Haven cloud-vs-sky colour separation while gently warming the
    #    overly slate-cold cast into luminous silver-white Irish match-day daylight.
    chroma = rolled / np.maximum(rolled_lum[:, :, None], 1e-4)
    silver_target = np.array([0.985, 1.000, 1.055], dtype=np.float32)[None, None, :]
    balanced_chroma = 0.76 * chroma + 0.24 * silver_target

    # 2. Softly roll off the source HDR's original lower-elevation (23 deg) bright patch so we do not create
    #    a phantom second sun below Ashfield's 36 deg directional light, while keeping full billowing cloud
    #    contrast and directional modeling for crisp Lumen GI & helmet reflections.
    soft_lum = np.where(
        rolled_lum <= 2.25,
        rolled_lum,
        2.25 + 0.50 * np.tanh((rolled_lum - 2.25) / 1.5),
    ).astype(np.float32)
    lifted_lum = 0.16 + 1.05 * np.power(np.maximum(soft_lum, 1e-4), 0.90)

    # 3. Physically shaped overcast elevation profile: strong luminous top-fill toward zenith + clean airy
    #    horizon mist so stands and perimeter woodland silhouette crisply against a bright sky.
    sin_elev = np.clip(wz, 0.0, 1.0)
    zenith_fill = 1.0 + 0.22 * np.power(sin_elev, 0.75)
    horizon_glow = 0.14 * np.exp(-np.square(sin_elev / 0.20))
    sky_radiance = balanced_chroma * (lifted_lum * zenith_fill + horizon_glow)[:, :, None]

    # Slightly warmer luminous cloud mist near the horizon, crisp cool silver-blue sky openings overhead.
    elev_tint = (
        np.array([1.020, 1.006, 0.978], dtype=np.float32)[None, None, :] * (1.0 - sin_elev[:, :, None])
        + np.array([0.972, 0.996, 1.050], dtype=np.float32)[None, None, :] * sin_elev[:, :, None]
    )
    sky_radiance *= elev_tint

    # Normalize the overcast cloud dome to ~2.60x baseline first, then layer the calibrated warm sun-break
    # so the overall upper-hemisphere mean lands cleanly around 2.80x (~3.38 linear).
    upper_mask = wz >= 0.0
    dome_lum = float(np.tensordot(sky_radiance, luma_w, axes=([2], [0]))[upper_mask].mean())
    sky_radiance *= np.float32((old_upper_mean * 2.58) / max(dome_lum, 1e-5))

    # 4. Subtle warm sun-break glow aligned precisely to (azimuth=68 deg, elevation=36 deg).
    #    Modulated by underlying cloud structure so sunlight visibly breaks through real drifting clouds.
    cos_sun = np.clip(wx * sun_dir[0] + wy * sun_dir[1] + wz * sun_dir[2], -1.0, 1.0)
    ang_sun = np.arccos(cos_sun)
    cloud_transmission = np.clip(0.82 + 0.18 * (soft_lum / (old_upper_mean + 1e-4)), 0.72, 1.18)
    broad_halo = np.exp(-0.5 * np.square(ang_sun / math.radians(24.0))) * cloud_transmission
    sun_core = np.exp(-0.5 * np.square(ang_sun / math.radians(9.5))) * cloud_transmission
    sky_radiance += (1.15 * broad_halo)[:, :, None] * np.array([1.08, 1.02, 0.91], dtype=np.float32)[None, None, :]
    sky_radiance += (3.85 * sun_core)[:, :, None] * np.array([1.15, 1.04, 0.86], dtype=np.float32)[None, None, :]

    # Final exact upper-hemisphere mean luminance lock to 2.80x original (~3.38 linear).
    raw_upper_lum = float(np.tensordot(sky_radiance, luma_w, axes=([2], [0]))[upper_mask].mean())
    target_ratio = 2.80
    target_upper_lum = old_upper_mean * target_ratio
    sky_radiance *= np.float32(target_upper_lum / max(raw_upper_lum, 1e-5))

    # --- Lower hemisphere: grounded Irish pitch turf + concrete stadium bounce ---
    # Prevents downward-facing surfaces (Main Stand roof soffits, helmet undersides, chins) from crushing black.
    nadir_factor = np.clip(-wz, 0.0, 1.0)
    ground_base = (0.28 + 0.85 * np.power(np.maximum(rolled_lum, 1e-4), 0.85)) * (1.15 - 0.38 * nadir_factor)
    turf_bounce_tint = (
        np.array([0.96, 1.00, 0.96], dtype=np.float32)[None, None, :] * (1.0 - nadir_factor[:, :, None])
        + np.array([0.80, 0.98, 0.72], dtype=np.float32)[None, None, :] * nadir_factor[:, :, None]
    )
    ground_radiance = ground_base[:, :, None] * turf_bounce_tint * np.float32(1.05)

    # Smooth +/-4 deg horizon transition across wz = 0 so there is no equator seam.
    blend_sky = np.clip((wz + 0.07) / 0.14, 0.0, 1.0)
    blend_sky = blend_sky * blend_sky * (3.0 - 2.0 * blend_sky)
    calibrated = ground_radiance * (1.0 - blend_sky[:, :, None]) + sky_radiance * blend_sky[:, :, None]

    # Hygiene: finite non-negative radiance with firefly-safe ceiling.
    calibrated = np.clip(calibrated, 0.0, 18.0).astype(np.float32)
    if np.isnan(calibrated).any() or np.isinf(calibrated).any():
        raise RuntimeError("Calibrated HDR contains NaN or Inf values")

    _write_rgbe_hdr(
        out_path,
        calibrated,
        comment=f"Ashfield bright Irish overcast sky calibrated from CC0 Poly Haven kloofendal_overcast_puresky_2k.hdr ({RAW_HDR_SHA256[:12]})",
    )

    # Round-trip verification from disk.
    verify = _read_rgbe_hdr(out_path)
    if verify.shape != src.shape:
        raise RuntimeError(f"HDR round-trip shape mismatch: {verify.shape} vs {src.shape}")
    if np.isnan(verify).any() or np.isinf(verify).any():
        raise RuntimeError("Round-trip HDR contains NaN or Inf values")

    new_lum = np.tensordot(verify, luma_w, axes=([2], [0]))
    new_upper_mean = float(new_lum[: height // 2].mean())
    new_lower_mean = float(new_lum[height // 2 :].mean())
    new_upper_max = float(new_lum[: height // 2].max())
    ratio = new_upper_mean / old_upper_mean
    if not (2.4 <= ratio <= 3.2):
        raise RuntimeError(f"Upper-hemisphere brightness ratio {ratio:.3f}x outside target [2.4, 3.2]")

    # Verify brightest pixel direction matches target sun azimuth 68 deg, elevation 36 deg.
    peak_y, peak_x = np.unravel_index(int(np.argmax(new_lum[: height // 2])), (height // 2, width))
    peak_dir = np.array([wx[peak_y, peak_x], wy[peak_y, peak_x], wz[peak_y, peak_x]], dtype=np.float32)
    peak_err_deg = math.degrees(math.acos(float(np.clip(np.dot(peak_dir, sun_dir), -1.0, 1.0))))
    if peak_err_deg > 5.0:
        raise RuntimeError(f"Sun-break peak deviates {peak_err_deg:.2f} deg from target (az={SUN_AZIMUTH_DEG}, el={SUN_ELEVATION_DEG})")

    if preview_path is not None:
        _save_preview_comparison(src, verify, preview_path)

    stats = {
        "source": str(source_path),
        "output": str(out_path),
        "old_upper_mean_lum": old_upper_mean,
        "new_upper_mean_lum": new_upper_mean,
        "brightness_ratio": ratio,
        "new_upper_max_lum": new_upper_max,
        "new_lower_mean_lum": new_lower_mean,
        "peak_error_deg": peak_err_deg,
        "upper_rgb_mean": [float(verify[: height // 2, :, c].mean()) for c in range(3)],
    }
    print(
        f"Calibrated HDR ready: {out_path}\n"
        f"  Upper hemi mean lum: {old_upper_mean:.4f} -> {new_upper_mean:.4f} ({ratio:.2f}x), max={new_upper_max:.3f}\n"
        f"  Upper hemi RGB mean: ({stats['upper_rgb_mean'][0]:.3f}, {stats['upper_rgb_mean'][1]:.3f}, {stats['upper_rgb_mean'][2]:.3f})\n"
        f"  Lower hemi mean lum: {new_lower_mean:.4f}\n"
        f"  Sun-break peak alignment error: {peak_err_deg:.2f} deg (target az={SUN_AZIMUTH_DEG} deg, el={SUN_ELEVATION_DEG} deg)\n"
        f"  NaN/Inf pixels: 0"
    )
    return stats


def _spawn(actor_class, label: str, location=(0.0, 0.0, 0.0), pitch=0.0, yaw=0.0, roll=0.0):
    import unreal

    sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    # Always pass keyword arguments to unreal.Rotator: positional order in UE Python is (roll, pitch, yaw)!
    actor = sub.spawn_actor_from_class(
        actor_class,
        unreal.Vector(*location),
        unreal.Rotator(pitch=pitch, yaw=yaw, roll=roll),
    )
    if not actor:
        raise RuntimeError(f"Failed to spawn {label}")
    actor.set_actor_label(label)
    return actor


def _set_prop_safe(obj, prop_name: str, value) -> None:
    import unreal

    try:
        obj.set_editor_property(prop_name, value)
    except Exception as exc:
        unreal.log_warning(f"Property {obj.get_name()}.{prop_name} skipped: {exc}")


def run_in_unreal() -> None:
    """Import calibrated T_AshfieldOvercast cubemap and rebuild /Game/Ashfield/Maps/AshfieldPark."""
    import unreal

    hdr_path = Path(os.environ.get("ASHFIELD_CALIBRATED_HDR", str(DEFAULT_CALIBRATED_HDR))).resolve()
    if not hdr_path.exists():
        if not STADIUM_VENV_PYTHON.exists():
            raise RuntimeError(f"Calibrated HDR missing ({hdr_path}) and venv Python missing ({STADIUM_VENV_PYTHON})")
        unreal.log(f"Generating calibrated HDR via Stadium venv -> {hdr_path}")
        proc = subprocess.run(
            [str(STADIUM_VENV_PYTHON), str(Path(__file__).resolve()), "--calibrate-hdr", "--out", str(hdr_path)],
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.stdout:
            for line in proc.stdout.strip().splitlines():
                unreal.log(f"[HDR] {line}")
        if proc.returncode != 0:
            raise RuntimeError(f"HDR calibration failed ({proc.returncode}): {proc.stderr}")

    # Disable Interchange HDR importer so TextureFactory imports a proper HDR UTextureCube without Slate popups.
    unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.HDR 0")

    task = unreal.AssetImportTask()
    task.filename = str(hdr_path)
    task.destination_path = SKY_DEST_PATH
    task.destination_name = SKY_ASSET_NAME
    task.automated = True
    task.replace_existing = True
    task.factory = unreal.TextureFactory()
    task.save = True
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])

    sky_asset_path = f"{SKY_DEST_PATH}/{SKY_ASSET_NAME}"
    cube = unreal.EditorAssetLibrary.load_asset(sky_asset_path)
    if not isinstance(cube, unreal.TextureCube):
        raise RuntimeError(f"Expected UTextureCube at {sky_asset_path}, got {type(cube)}")
    cube.set_editor_property("srgb", False)
    unreal.EditorAssetLibrary.save_loaded_asset(cube, only_if_is_dirty=False)
    unreal.log(f"Imported luminous overcast sky cubemap: {cube.get_path_name()} (class={cube.get_class().get_name()})")

    # Rebuild /Game/Ashfield/Maps/AshfieldPark from a clean level.
    level_sub = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    if unreal.EditorAssetLibrary.does_asset_exist(LEVEL_PATH):
        unreal.EditorAssetLibrary.delete_asset(LEVEL_PATH)
    if not level_sub.new_level(LEVEL_PATH):
        raise RuntimeError(f"Could not create level at {LEVEL_PATH}")

    # 1. Directional Sun: crisp warm-white Irish afternoon sun cutting through thin bright overcast.
    sun = _spawn(
        unreal.DirectionalLight,
        "AshfieldSun",
        location=(0.0, 0.0, 1200.0),
        pitch=-SUN_ELEVATION_DEG,
        yaw=SUN_AZIMUTH_DEG,
        roll=0.0,
    )
    sun_comp = sun.get_component_by_class(unreal.DirectionalLightComponent)
    sun_comp.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
    sun_comp.set_editor_property("intensity", 3.8)
    sun_comp.set_editor_property("light_color", unreal.Color(255, 250, 240, 255))
    sun_comp.set_editor_property("light_source_angle", 3.2)
    sun_comp.set_editor_property("atmosphere_sun_light", True)
    sun_comp.set_editor_property("forward_shading_priority", 1)
    sun_comp.set_editor_property("dynamic_shadow_distance_movable_light", 20000.0)
    sun_comp.set_editor_property("contact_shadow_length", 0.16)
    sun_comp.set_editor_property("contact_shadow_length_in_ws", False)
    _set_prop_safe(sun_comp, "cast_shadows_on_clouds", True)
    _set_prop_safe(sun_comp, "cast_shadows_on_atmosphere", True)
    _set_prop_safe(sun_comp, "cast_cloud_shadows", True)
    _set_prop_safe(sun_comp, "cloud_shadow_strength", 0.25)

    # 2. Sky Atmosphere: bright radiant silver-blue Irish maritime sky dome.
    atmo = _spawn(unreal.SkyAtmosphere, "AshfieldSkyAtmosphere", location=(0.0, 0.0, 0.0))
    atmo_comp = atmo.get_component_by_class(unreal.SkyAtmosphereComponent)
    _set_prop_safe(atmo_comp, "multi_scattering_factor", 1.35)
    _set_prop_safe(atmo_comp, "rayleigh_scattering_scale", 0.030)
    _set_prop_safe(atmo_comp, "mie_scattering_scale", 0.0075)
    _set_prop_safe(atmo_comp, "mie_anisotropy", 0.76)
    _set_prop_safe(atmo_comp, "sky_luminance_factor", unreal.LinearColor(1.22, 1.24, 1.28, 1.0))
    _set_prop_safe(atmo_comp, "height_fog_contribution", 1.0)
    _set_prop_safe(atmo_comp, "aerial_pespective_view_distance_scale", 0.85)

    # 3. Volumetric Clouds: luminous pale-white overcast stratocumulus deck (never dark storm grey).
    clouds = _spawn(unreal.VolumetricCloud, "AshfieldClouds", location=(0.0, 0.0, 0.0))
    cloud_comp = clouds.get_component_by_class(unreal.VolumetricCloudComponent)
    cloud_mat = unreal.load_object(None, CLOUD_MAT_OBJECT_PATH)
    if cloud_mat:
        cloud_comp.set_editor_property("material", cloud_mat)
    else:
        unreal.log_warning(f"Could not load cloud material {CLOUD_MAT_OBJECT_PATH}")
    _set_prop_safe(cloud_comp, "layer_bottom_altitude", 2.8)
    _set_prop_safe(cloud_comp, "layer_height", 5.5)
    _set_prop_safe(cloud_comp, "ground_albedo", unreal.Color(156, 178, 142, 255))
    _set_prop_safe(cloud_comp, "sky_light_cloud_bottom_occlusion", 0.15)

    # 4. Overcast SkyLight: luminous bright silver-white top-fill with natural turf bounce below.
    sky = _spawn(unreal.SkyLight, "AshfieldSkyLight", location=(0.0, 0.0, 1000.0))
    sky_comp = sky.get_component_by_class(unreal.SkyLightComponent)
    sky_comp.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
    sky_comp.set_editor_property("intensity", 1.65)
    sky_comp.set_editor_property("light_color", unreal.Color(248, 252, 255, 255))
    sky_comp.set_editor_property("real_time_capture", False)
    sky_comp.set_editor_property("source_type", unreal.SkyLightSourceType.SLS_SPECIFIED_CUBEMAP)
    sky_comp.set_editor_property("cubemap", cube)
    _set_prop_safe(sky_comp, "source_cubemap_angle", 0.0)
    _set_prop_safe(sky_comp, "lower_hemisphere_is_black", False)
    _set_prop_safe(sky_comp, "lower_hemisphere_color", unreal.LinearColor(0.18, 0.22, 0.16, 1.0))
    _set_prop_safe(sky_comp, "cloud_ambient_occlusion", False)

    # 5. Exponential Height Fog: clean distant cool-silver aerial depth starting well past foreground play.
    fog = _spawn(unreal.ExponentialHeightFog, "AshfieldFog", location=(0.0, 0.0, 0.0))
    fog_comp = fog.get_component_by_class(unreal.ExponentialHeightFogComponent)
    fog_comp.set_editor_property("fog_density", 0.00055)
    fog_comp.set_editor_property("fog_height_falloff", 0.24)
    fog_comp.set_fog_inscattering_color(unreal.LinearColor(0.84, 0.89, 0.94, 1.0))
    fog_comp.set_editor_property("start_distance", 4500.0)
    fog_comp.set_editor_property("fog_max_opacity", 0.38)
    fog_comp.set_directional_inscattering_color(unreal.LinearColor(1.0, 0.98, 0.93, 1.0))
    fog_comp.set_editor_property("directional_inscattering_exponent", 12.0)
    _set_prop_safe(fog_comp, "directional_inscattering_start_distance", 5000.0)

    # 6. Unbound Post Process Volume: ACES Filmic Broadcast + RTX Lumen quality baseline.
    pp_actor = _spawn(unreal.PostProcessVolume, "AshfieldPostProcess", location=(0.0, 0.0, 0.0))
    pp_actor.set_editor_property("unbound", True)
    pp = pp_actor.get_editor_property("settings")

    # ACES Filmic Tone Mapping (prevents crushed stand blacks, crisp athletic highlights).
    pp.set_editor_property("override_film_slope", True)
    pp.set_editor_property("film_slope", 0.86)
    pp.set_editor_property("override_film_toe", True)
    pp.set_editor_property("film_toe", 0.52)
    pp.set_editor_property("override_film_shoulder", True)
    pp.set_editor_property("film_shoulder", 0.24)
    pp.set_editor_property("override_film_black_clip", True)
    pp.set_editor_property("film_black_clip", 0.0)
    pp.set_editor_property("override_film_white_clip", True)
    pp.set_editor_property("film_white_clip", 0.04)

    # Broadcast color balance & exposure baseline.
    pp.set_editor_property("override_auto_exposure_bias", True)
    pp.set_editor_property("auto_exposure_bias", -0.15)
    pp.set_editor_property("override_white_temp", True)
    pp.set_editor_property("white_temp", 6450.0)
    pp.set_editor_property("override_color_saturation", True)
    pp.set_editor_property("color_saturation", unreal.Vector4(1.05, 1.05, 1.05, 1.0))
    pp.set_editor_property("override_color_contrast", True)
    pp.set_editor_property("color_contrast", unreal.Vector4(1.04, 1.04, 1.04, 1.0))
    pp.set_editor_property("override_color_gain", True)
    pp.set_editor_property("color_gain", unreal.Vector4(1.015, 1.01, 1.0, 1.0))
    pp.set_editor_property("override_color_gain_shadows", True)
    pp.set_editor_property("color_gain_shadows", unreal.Vector4(1.01, 1.02, 1.045, 1.0))
    pp.set_editor_property("override_color_gamma_shadows", True)
    pp.set_editor_property("color_gamma_shadows", unreal.Vector4(1.03, 1.03, 1.04, 1.0))

    # Clean low bloom with high threshold, subtle lens vignette, zero fake grain/fringing.
    pp.set_editor_property("override_bloom_intensity", True)
    pp.set_editor_property("bloom_intensity", 0.14)
    pp.set_editor_property("override_bloom_threshold", True)
    pp.set_editor_property("bloom_threshold", 1.2)
    pp.set_editor_property("override_vignette_intensity", True)
    pp.set_editor_property("vignette_intensity", 0.10)
    pp.set_editor_property("override_film_grain_intensity", True)
    pp.set_editor_property("film_grain_intensity", 0.0)
    pp.set_editor_property("override_scene_fringe_intensity", True)
    pp.set_editor_property("scene_fringe_intensity", 0.0)

    # Lumen Hardware Ray-Traced quality overrides.
    pp.set_editor_property("override_lumen_final_gather_quality", True)
    pp.set_editor_property("lumen_final_gather_quality", 1.5)
    pp.set_editor_property("override_lumen_reflection_quality", True)
    pp.set_editor_property("lumen_reflection_quality", 1.5)
    pp.set_editor_property("override_lumen_scene_lighting_quality", True)
    pp.set_editor_property("lumen_scene_lighting_quality", 1.25)
    pp.set_editor_property("override_lumen_diffuse_color_boost", True)
    pp.set_editor_property("lumen_diffuse_color_boost", 1.08)
    _set_prop_safe(pp, "override_lumen_skylight_leaking", True)
    _set_prop_safe(pp, "lumen_skylight_leaking", 0.015)
    _set_prop_safe(pp, "override_lumen_skylight_leaking_tint", True)
    _set_prop_safe(pp, "lumen_skylight_leaking_tint", unreal.LinearColor(0.90, 0.94, 1.0, 1.0))
    pp_actor.set_editor_property("settings", pp)

    # 7. Player Start at the standard practice mark.
    _spawn(unreal.PlayerStart, "AshfieldPlayerStart", location=(4850.0, 0.0, 93.0))

    if not level_sub.save_current_level():
        raise RuntimeError(f"Failed to save {LEVEL_PATH}")

    # Verification read-back of saved sun rotation and skylight cubemap binding.
    rot = sun.get_actor_rotation()
    unreal.log(
        f"AshfieldPark saved: {LEVEL_PATH} | "
        f"Sun rot=(pitch={rot.pitch:.1f}, yaw={rot.yaw:.1f}, roll={rot.roll:.1f}) intensity={sun_comp.get_editor_property('intensity')} "
        f"angle={sun_comp.get_editor_property('light_source_angle')} contact={sun_comp.get_editor_property('contact_shadow_length')} | "
        f"SkyLight intensity={sky_comp.get_editor_property('intensity')} cubemap={sky_comp.get_editor_property('cubemap').get_name()}"
    )


def main() -> None:
    try:
        import unreal  # noqa: F401
        in_unreal = True
    except ImportError:
        in_unreal = False

    if in_unreal:
        run_in_unreal()
        return

    parser = argparse.ArgumentParser(description="Calibrate Ashfield's bright Irish match-day overcast HDRI sky.")
    parser.add_argument("--calibrate-hdr", action="store_true", help="Generate the calibrated luminous overcast HDR.")
    parser.add_argument("--source", type=Path, default=RAW_HDR_SOURCE, help="Path to pinned Poly Haven source HDR.")
    parser.add_argument("--out", type=Path, default=DEFAULT_CALIBRATED_HDR, help="Output calibrated Radiance .hdr path.")
    parser.add_argument("--preview", type=Path, default=None, help="Optional tone-mapped Before/After PNG preview.")
    args = parser.parse_args()

    if not args.calibrate_hdr:
        parser.print_help()
        sys.exit(2)

    calibrate_hdr(args.source, args.out, args.preview)


if __name__ == "__main__":
    main()
