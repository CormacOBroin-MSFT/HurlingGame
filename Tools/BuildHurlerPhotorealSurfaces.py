"""Bake UE 5.7 photoreal 2K character surface textures for Ashfield's 30 hurlers.

Hybrid Blender 4.5.17 + NumPy/Pillow pipeline:
  1. Loads the actual SK_HurlerArchetype_01.fbx mesh in Blender 4.5.17, computes 64-ray Fibonacci
     hemisphere raytraced 3D Ambient Occlusion + geometric concavity on the MakeHuman head, and
     raycasts exact 3D head surface fields (XYZ, smooth normal, raytraced AO, concavity) onto a
     seamless 360-degree cylindrical rest-space projection matching UE5 PreSkinnedPosition.
  2. Synthesizes anatomical 2K face/head maps (T_HurlerHeadAnat_BC / _ARM), micro-pore skin maps
     (T_HurlerSkin_BC / _N / _R), wet-cornea photoreal eyes (T_HurlerEye_BC / _N / _R), and
     anisotropic strand-flow hair/beard maps (T_HurlerHair_BC / _N / _R).
  3. Processes real CC0 2K photogrammetry PBR scans (BC + NormalGL + Roughness/AO) for
     Fabric030 (jersey/shorts/socks), Leather026 (boots/sole/grip/trim), Wood049 (ash hurley),
     Plastic011 (polycarbonate helmet micro-scuffs), Metal049A (brushed stainless cage & band),
     and crisp Inter.ttf jersey numerals (T_HurlerNumbers_M).
  4. Saves a visual QA contact sheet (photoreal_surfaces_qa.png) for immediate visual inspection.

Usage:
    Saved\\Stadium\\venv\\Scripts\\python.exe Tools\\BuildHurlerPhotorealSurfaces.py `
        --out Saved\\Fleet\\R1A\\Textures `
        --blender "<path-to-blender.exe>"
"""

import argparse
import math
import subprocess
import sys
from pathlib import Path

import numpy as np

REPO = Path(__file__).resolve().parents[1]
SIZE = 2048
BAKE_W = 1024
BAKE_H = 1024

# Exact head cylindrical projection constants (shared 1:1 with M_HurlerSkin UE5 PreSkinnedPosition HLSL)
# UE PreSkinnedPosition: X = Blender X, Y = -Blender Y, Z = Blender Z.
# Head cylinder center: UE (0.0, +5.3, z) == Blender (0.0, -5.3, z).
HEAD_CY_UE = 5.3
HEAD_Z_MIN = 151.5
HEAD_Z_MAX = 182.5

DEFAULT_FBX = REPO / "Saved" / "Fleet" / "W2_Fix" / "W1C" / "FBX" / "SK_HurlerArchetype_01.fbx"
FALLBACK_FBX = REPO / "Saved" / "Fleet" / "W1C" / "FBX" / "SK_HurlerArchetype_01.fbx"
DEFAULT_BLENDER = Path(
    r"C:\Users\corma\.copilot\session-state\4fa988a8-4206-4425-b887-631f9d5220bd"
    r"\files\ashfield-blender\blender-4.5.17-windows-x64\blender.exe"
)
FONT_TTF = REPO / "Saved" / "Stadium" / "downloads" / "Inter.ttf"
DL_HURLER = REPO / "Saved" / "HurlerKit" / "downloads"
DL_STADIUM = REPO / "Saved" / "Stadium" / "downloads" / "maps"


# ====================================================================================================================
# PART 1: BLENDER 4.5.17 3D HEAD GEOMETRY & RAYTRACED HEMISPHERE AO BAKER (--blender-bake)
# ====================================================================================================================


def run_blender_head_bake(fbx_path: Path, cache_npz: Path):
    """Run inside Blender 4.5.17 headless: compute 64-ray 3D AO + concavity on SkinHead and raycast cylinder."""
    import bpy
    from mathutils import Vector
    from mathutils.bvhtree import BVHTree

    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=str(fbx_path))
    mesh_objs = [o for o in bpy.data.objects if o.type == "MESH"]
    if not mesh_objs:
        raise RuntimeError(f"No mesh object found in {fbx_path}")
    obj = mesh_objs[0]
    me = obj.data
    me.calc_loop_triangles()

    mat_names = [m.name for m in me.materials]
    head_mi = mat_names.index("SkinHead")
    # Exclude Brows from hard AO raycast so varying archetype brow arches never show a dark stencil shadow
    occluder_mis = {mat_names.index(n) for n in ("SkinHead", "Eyes", "Lashes") if n in mat_names}

    verts_co = np.array([v.co[:] for v in me.vertices], dtype=np.float64)
    verts_no = np.array([v.normal[:] for v in me.vertices], dtype=np.float64)

    head_tris = []
    head_vert_set = set()
    occ_tris = []
    for tri in me.loop_triangles:
        mi = tri.material_index
        vs = tuple(tri.vertices)
        if mi == head_mi:
            head_tris.append(vs)
            head_vert_set.update(vs)
        if mi in occluder_mis:
            occ_tris.append(vs)

    head_verts_idx = sorted(head_vert_set)
    remap = {v: i for i, v in enumerate(head_verts_idx)}
    h_co = verts_co[head_verts_idx]
    h_no = verts_no[head_verts_idx]
    h_tris_local = [(remap[a], remap[b], remap[c]) for (a, b, c) in head_tris]

    # Build BVHs: one for SkinHead projection, one including eyes/lids/brows/lashes for real 3D AO
    head_bvh = BVHTree.FromPolygons([tuple(p) for p in h_co], h_tris_local, all_triangles=True)
    occ_bvh = BVHTree.FromPolygons([tuple(p) for p in verts_co], occ_tris, all_triangles=True)

    # Geometric concavity per head vertex (Laplacian average minus vertex along normal)
    nbr_sum = np.zeros_like(h_co)
    nbr_cnt = np.zeros(len(h_co), dtype=np.float64)
    for a, b, c in h_tris_local:
        for u, v in ((a, b), (b, c), (c, a)):
            nbr_sum[u] += h_co[v]
            nbr_sum[v] += h_co[u]
            nbr_cnt[u] += 1.0
            nbr_cnt[v] += 1.0
    lap = nbr_sum / np.maximum(nbr_cnt[:, None], 1.0)
    h_concav = np.einsum("ij,ij->i", lap - h_co, h_no).astype(np.float32)

    # 64-ray cosine-weighted Fibonacci hemisphere raytraced 3D AO per head vertex
    n_rays = 64
    golden = (1.0 + math.sqrt(5.0)) * 0.5
    hemi_dirs = []
    for k in range(n_rays):
        u = (k + 0.5) / n_rays
        r = math.sqrt(u)
        phi = 2.0 * math.pi * k / golden
        x = r * math.cos(phi)
        y = r * math.sin(phi)
        z = math.sqrt(max(0.0, 1.0 - u))
        hemi_dirs.append((x, y, z))

    h_ao = np.ones(len(h_co), dtype=np.float32)
    max_dist = 12.0  # 12 cm anatomical occlusion radius (eye sockets, nostrils, ear concha, under-chin)
    eps = 0.04
    for vi in range(len(h_co)):
        p = h_co[vi]
        n = h_no[vi]
        n_len = math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2])
        if n_len < 1e-6:
            continue
        nx, ny, nz = n[0] / n_len, n[1] / n_len, n[2] / n_len
        # Orthonormal tangent frame (t1, t2, n)
        if abs(nz) < 0.9:
            ax, ay, az = 0.0, 0.0, 1.0
        else:
            ax, ay, az = 1.0, 0.0, 0.0
        t1x = ay * nz - az * ny
        t1y = az * nx - ax * nz
        t1z = ax * ny - ay * nx
        t1l = math.sqrt(t1x * t1x + t1y * t1y + t1z * t1z)
        t1x, t1y, t1z = t1x / t1l, t1y / t1l, t1z / t1l
        t2x = ny * t1z - nz * t1y
        t2y = nz * t1x - nx * t1z
        t2z = nx * t1y - ny * t1x

        origin = Vector((p[0] + nx * eps, p[1] + ny * eps, p[2] + nz * eps))
        occ_sum = 0.0
        for hx, hy, hz in hemi_dirs:
            dx = t1x * hx + t2x * hy + nx * hz
            dy = t1y * hx + t2y * hy + ny * hz
            dz = t1z * hx + t2z * hy + nz * hz
            hit_loc, _, _, hit_dist = occ_bvh.ray_cast(origin, Vector((dx, dy, dz)), max_dist)
            if hit_loc is not None:
                # Smooth distance falloff: close creases occlude strongly, distant grazing hits gently
                w = 1.0 - (hit_dist / max_dist)
                occ_sum += w * w
        h_ao[vi] = max(0.0, 1.0 - (occ_sum / n_rays) * 1.65)

    # Raycast cylindrical grid (BAKE_H x BAKE_W) matching exact UE PreSkinnedPosition formula:
    # u in [0,1] -> theta = (u - 0.5) * 2*pi, v in [0,1] -> z = HEAD_Z_MAX - v*(HEAD_Z_MAX - HEAD_Z_MIN)
    # In Blender: cy_b = -HEAD_CY_UE = -5.3; ray starts at radius 26 cm outward toward axis (0, cy_b, z).
    cy_b = -HEAD_CY_UE
    out_xyz_ue = np.zeros((BAKE_H, BAKE_W, 3), dtype=np.float32)
    out_nrm_ue = np.zeros((BAKE_H, BAKE_W, 3), dtype=np.float32)
    out_ao = np.ones((BAKE_H, BAKE_W), dtype=np.float32)
    out_concav = np.zeros((BAKE_H, BAKE_W), dtype=np.float32)
    out_hit = np.zeros((BAKE_H, BAKE_W), dtype=np.float32)

    tri_arr = np.array(h_tris_local, dtype=np.int32)
    r_start = 26.0
    us = (np.arange(BAKE_W, dtype=np.float64) + 0.5) / BAKE_W
    thetas = (us - 0.5) * (2.0 * math.pi)
    sin_t = np.sin(thetas)
    cos_t = np.cos(thetas)

    def interp_on_tri(fi, pt_b):
        ia, ib, ic = tri_arr[fi]
        pa, pb, pc = h_co[ia], h_co[ib], h_co[ic]
        v0 = pb - pa
        v1 = pc - pa
        v2 = pt_b - pa
        d00 = float(np.dot(v0, v0))
        d01 = float(np.dot(v0, v1))
        d11 = float(np.dot(v1, v1))
        d20 = float(np.dot(v2, v0))
        d21 = float(np.dot(v2, v1))
        denom = d00 * d11 - d01 * d01
        if abs(denom) < 1e-12:
            wa, wb, wc = 1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0
        else:
            wb = (d11 * d20 - d01 * d21) / denom
            wc = (d00 * d21 - d01 * d20) / denom
            wa = 1.0 - wb - wc
            wa = max(0.0, min(1.0, wa))
            wb = max(0.0, min(1.0, wb))
            wc = max(0.0, min(1.0, wc))
            s = wa + wb + wc
            if s > 1e-6:
                wa /= s
                wb /= s
                wc /= s
        nrm_b = wa * h_no[ia] + wb * h_no[ib] + wc * h_no[ic]
        nl = float(np.linalg.norm(nrm_b))
        if nl > 1e-6:
            nrm_b = nrm_b / nl
        ao_v = wa * h_ao[ia] + wb * h_ao[ib] + wc * h_ao[ic]
        cv_v = wa * h_concav[ia] + wb * h_concav[ib] + wc * h_concav[ic]
        return nrm_b, ao_v, cv_v

    for row in range(BAKE_H):
        v = (row + 0.5) / BAKE_H
        z = HEAD_Z_MAX - v * (HEAD_Z_MAX - HEAD_Z_MIN)
        for col in range(BAKE_W):
            st = float(sin_t[col])
            ct = float(cos_t[col])
            ox = r_start * st
            oy = cy_b - r_start * ct
            # Direction inward toward axis (0, cy_b, z)
            origin = Vector((ox, oy, z))
            direction = Vector((-st, ct, 0.0))
            loc, _, fi, _ = head_bvh.ray_cast(origin, direction, r_start + 1.0)
            if loc is not None:
                pt_b = np.array((loc.x, loc.y, loc.z), dtype=np.float64)
                nrm_b, ao_v, cv_v = interp_on_tri(fi, pt_b)
                out_hit[row, col] = 1.0
            else:
                # Fallback to nearest surface on SkinHead (handles eye aperture & crown cap smoothly)
                probe = Vector((11.0 * st, cy_b - 11.0 * ct, z))
                loc2, _, fi2, _ = head_bvh.find_nearest(probe)
                pt_b = np.array((loc2.x, loc2.y, loc2.z), dtype=np.float64)
                nrm_b, ao_v, cv_v = interp_on_tri(fi2, pt_b)
                out_hit[row, col] = 0.0

            # Convert Blender -> UE PreSkinnedPosition (negate Y)
            out_xyz_ue[row, col] = (pt_b[0], -pt_b[1], pt_b[2])
            out_nrm_ue[row, col] = (nrm_b[0], -nrm_b[1], nrm_b[2])
            out_ao[row, col] = ao_v
            out_concav[row, col] = cv_v

    cache_npz.parent.mkdir(parents=True, exist_ok=True)
    np.savez_compressed(
        cache_npz,
        xyz_ue=out_xyz_ue,
        nrm_ue=out_nrm_ue,
        ao=out_ao,
        concav=out_concav,
        hit=out_hit,
    )
    print(
        f"[BlenderBake] Baked {BAKE_W}x{BAKE_H} 3D head geometry + 64-ray AO "
        f"(hit={out_hit.mean()*100:.1f}%, AO range={out_ao.min():.3f}..{out_ao.max():.3f}) -> {cache_npz}",
        flush=True,
    )


# ====================================================================================================================
# PART 2: NUMPY + PILLOW 2K PHOTOREAL TEXTURE SYNTHESIS & CC0 PBR MAP PROCESSING
# ====================================================================================================================


def smoothstep(e0, e1, x):
    d = float(e1 - e0)
    if abs(d) < 1e-8:
        d = 1e-8 if d >= 0.0 else -1e-8
    t = np.clip((x - e0) / d, 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def smoothstep_vec(e0, e1, x):
    d = e1 - e0
    safe_d = np.where(np.abs(d) > 1e-8, d, np.where(d >= 0.0, 1e-8, -1e-8))
    t = np.clip((x - e0) / safe_d, 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def gaussian2(x, y, cx, cy, rx, ry):
    return np.exp(-0.5 * (((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2))


def tileable_noise(rng, cols, rows, size=SIZE):
    """Seamless periodic bicubic value noise at (size x size) in [0, 1]."""
    from PIL import Image

    lat = rng.random((rows, cols), dtype=np.float32)
    pad = np.pad(lat, ((0, 1), (0, 1)), mode="wrap")
    img = Image.fromarray(pad).resize((size + size // cols, size + size // rows), Image.Resampling.BICUBIC)
    ox, oy = size // (2 * cols), size // (2 * rows)
    return np.clip(np.asarray(img.crop((ox, oy, ox + size, oy + size)), dtype=np.float32), 0.0, 1.0)


def tileable_fbm(seed, base_freq, octaves=4, size=SIZE, stretch_x=1.0, stretch_y=1.0):
    rng = np.random.default_rng(seed)
    acc = np.zeros((size, size), dtype=np.float32)
    amp = 1.0
    norm = 0.0
    for o in range(octaves):
        f = 2 ** o
        cx = max(2, min(size // 2, int(round(base_freq * f * stretch_x))))
        cy = max(2, min(size // 2, int(round(base_freq * f * stretch_y))))
        acc += amp * tileable_noise(rng, cx, cy, size)
        norm += amp
        amp *= 0.5
    return acc / max(norm, 1e-6)


def height_to_normal_gl(height: np.ndarray, strength: float, wrap_x: bool = True, wrap_y: bool = True) -> np.ndarray:
    """Convert 2D height field into OpenGL tangent-space normal map (+Y up, uint8 RGB).

    UE5 imports with flip_green_channel=True to convert OpenGL -> DirectX (-Y up).
    """
    h = height.astype(np.float32)
    if wrap_x:
        hx_p = np.roll(h, -1, axis=1)
        hx_m = np.roll(h, 1, axis=1)
    else:
        hx_p = np.pad(h[:, 1:], ((0, 0), (0, 1)), mode="edge")
        hx_m = np.pad(h[:, :-1], ((0, 0), (1, 0)), mode="edge")
    if wrap_y:
        hy_p = np.roll(h, -1, axis=0)
        hy_m = np.roll(h, 1, axis=0)
    else:
        hy_p = np.pad(h[1:, :], ((0, 1), (0, 0)), mode="edge")
        hy_m = np.pad(h[:-1, :], ((1, 0), (0, 0)), mode="edge")

    # Image row increases downward -> rising height toward top of image => +dH/dy_row is +Y in OpenGL!
    dx = -(hx_p - hx_m) * (0.5 * strength)
    dy = +(hy_p - hy_m) * (0.5 * strength)
    dz = np.ones_like(dx)
    inv_len = 1.0 / np.sqrt(dx * dx + dy * dy + dz * dz + 1e-8)
    n = np.empty((*h.shape, 3), dtype=np.uint8)
    n[..., 0] = np.clip((dx * inv_len * 0.5 + 0.5) * 255.0, 0, 255).astype(np.uint8)
    n[..., 1] = np.clip((dy * inv_len * 0.5 + 0.5) * 255.0, 0, 255).astype(np.uint8)
    n[..., 2] = np.clip((dz * inv_len * 0.5 + 0.5) * 255.0, 0, 255).astype(np.uint8)
    return n


def upscale_field(arr: np.ndarray, size: int = SIZE) -> np.ndarray:
    from PIL import Image

    if arr.ndim == 2:
        im = Image.fromarray(arr.astype(np.float32), mode="F").resize((size, size), Image.Resampling.BICUBIC)
        return np.asarray(im, dtype=np.float32)
    chans = [upscale_field(arr[..., c], size) for c in range(arr.shape[2])]
    return np.stack(chans, axis=-1)


def bake_head_anatomical_maps(cache_npz: Path, out: Path):
    """Build 2K cylindrical rest-space T_HurlerHeadAnat_BC.png & T_HurlerHeadAnat_ARM.png from Blender 3D bake."""
    from PIL import Image

    data = np.load(cache_npz)
    xyz = upscale_field(data["xyz_ue"], SIZE)      # UE PreSkinnedPosition (X, +Y=front, Z=up)
    nrm = upscale_field(data["nrm_ue"], SIZE)
    nlen = np.sqrt(np.maximum(np.sum(nrm * nrm, axis=-1, keepdims=True), 1e-6))
    nrm /= nlen
    geo_ao = np.clip(upscale_field(data["ao"], SIZE), 0.15, 1.0)
    concav = upscale_field(data["concav"], SIZE)

    x = xyz[..., 0]
    y = xyz[..., 1]
    z = xyz[..., 2]
    ax = np.abs(x)
    nz = nrm[..., 2]
    ny = nrm[..., 1]

    front = smoothstep(8.0, 14.5, y)
    face_front = smoothstep(10.5, 15.2, y)

    # Multi-scale organic skin complexion noise (tileable in u so seam at back of head is invisible)
    mottle_broad = tileable_fbm(401, 14, octaves=4, size=SIZE) - 0.5
    mottle_med = tileable_fbm(402, 48, octaves=3, size=SIZE) - 0.5
    pores_fine = tileable_fbm(403, 256, octaves=2, size=SIZE) - 0.5
    follicle_noise = tileable_fbm(404, 180, octaves=2, size=SIZE)

    # =================================================================================
    # 1. ALBEDO MULTIPLIER MAP (neutral ~1.0 so UHurlAppearanceComponent::TintPlayer works across all 6 skin tones!)
    # =================================================================================
    # Start near slightly warm neutral white (0.97, 0.96, 0.95) so skin has headroom for highlights
    bc = np.ones((SIZE, SIZE, 3), dtype=np.float32)

    # Organic subsurface blood/melanin mottle (subtle chromatic life, eliminates mannequin uniformity!)
    bc[..., 0] *= 1.0 + 0.055 * mottle_broad + 0.024 * mottle_med
    bc[..., 1] *= 1.0 + 0.032 * mottle_broad - 0.018 * mottle_med
    bc[..., 2] *= 1.0 + 0.020 * mottle_broad - 0.026 * mottle_med

    # Three-zone facial color theory:
    # Zone A: Upper face / forehead / nose bridge (warm golden athletic sun-kissed tone)
    forehead = smoothstep(172.5, 175.8, z) * smoothstep(181.2, 178.0, z) * front
    bc[..., 0] *= 1.0 + 0.045 * forehead
    bc[..., 1] *= 1.0 + 0.022 * forehead
    bc[..., 2] *= 1.0 - 0.055 * forehead

    # Zone B: Mid-face vascular blush (cheek apples, nose tip/wings, ears) -> subtle rosy athletic flush
    cheek_blush = gaussian2(ax, z, 4.35, 168.1, 2.35, 1.85) * face_front
    nose_tip_blush = gaussian2(ax, z, 0.0, 166.7, 1.35, 1.15) * smoothstep(15.5, 17.6, y)
    ear_zone = smoothstep(6.8, 8.2, ax) * gaussian2(y, z, 4.2, 169.8, 2.6, 3.2)
    blush = np.clip(0.70 * cheek_blush + 0.72 * nose_tip_blush + 0.65 * ear_zone, 0.0, 1.0)
    blush *= np.clip(0.82 + 0.36 * (mottle_med + 0.5), 0.5, 1.2)
    bc[..., 0] *= 1.0 + 0.085 * blush
    bc[..., 1] *= 1.0 - 0.095 * blush
    bc[..., 2] *= 1.0 - 0.115 * blush

    # Subtle sun-kissed bridge/cheek complexion speckle (natural outdoor athlete texture across all skin tones)
    freck_field = tileable_fbm(409, 220, octaves=2, size=SIZE)
    freck_mask = smoothstep(0.69, 0.82, freck_field) * (
        gaussian2(ax, z, 3.0, 168.8, 3.2, 1.6) * face_front
    )
    bc[..., 0] *= 1.0 - 0.040 * freck_mask
    bc[..., 1] *= 1.0 - 0.078 * freck_mask
    bc[..., 2] *= 1.0 - 0.105 * freck_mask

    # Zone C: Lower face / jaw / chin / upper lip -> cool athletic beard-follicle / subtle stubble undertone
    jaw_stubble = (
        smoothstep(157.8, 160.2, z)
        * smoothstep(166.4, 162.8, z)
        * smoothstep(7.8, 5.2, ax)
        * smoothstep(9.5, 14.5, y)
    )
    # Exclude lips from stubble!
    lip_excl = gaussian2(ax, z, 0.0, 163.45, 2.75, 1.15)
    jaw_stubble = np.clip(jaw_stubble * (1.0 - 0.92 * lip_excl), 0.0, 1.0)
    stubble_grain = 0.55 + 0.45 * smoothstep(0.32, 0.68, follicle_noise)
    st = jaw_stubble * stubble_grain
    bc[..., 0] *= 1.0 - 0.105 * st
    bc[..., 1] *= 1.0 - 0.075 * st
    bc[..., 2] *= 1.0 - 0.040 * st  # slight cool bluish-olive undertone of male lower face

    # =================================================================================
    # LIPS (exact verified MakeHuman coordinates: mouth slit z=163.35, upper z=163.4..164.4, lower z=162.4..163.3)
    # =================================================================================
    # Mouth width tapers smoothly at corners (|x| <= 2.65 cm), slight Cupid's bow curve on upper lip!
    t_mouth = np.clip(ax / 2.65, 0.0, 1.4)
    cupid_bow = 0.16 * np.exp(-((ax - 0.52) / 0.42) ** 2) - 0.09 * np.exp(-(ax / 0.30) ** 2)
    corner_droop = -0.18 * (t_mouth ** 2)
    mouth_z = 163.38 + corner_droop

    upper_h = np.maximum(0.08, 0.88 * np.sqrt(np.maximum(0.0, 1.0 - (t_mouth * 0.96) ** 2)) + cupid_bow)
    lower_h = np.maximum(0.08, 0.96 * np.sqrt(np.maximum(0.0, 1.0 - (t_mouth * 1.02) ** 2)))

    in_upper = smoothstep_vec(mouth_z - 0.10, mouth_z + 0.14, z) * (
        1.0 - smoothstep_vec(mouth_z + upper_h - 0.34, mouth_z + upper_h + 0.16, z)
    )
    in_lower = smoothstep_vec(mouth_z - lower_h - 0.16, mouth_z - lower_h + 0.34, z) * (
        1.0 - smoothstep_vec(mouth_z - 0.10, mouth_z + 0.14, z)
    )
    lip_mask = np.clip((in_upper + in_lower) * smoothstep(2.90, 2.15, ax) * smoothstep(14.0, 15.6, y), 0.0, 1.0)

    # Natural male athletic lip vermilion (subtle dusty rose-terracotta multiplier; realistic across all skin tones!)
    lip_vermilion = np.array([1.03, 0.77, 0.74], dtype=np.float32)
    # Slight vertical lip wrinkle modulation
    lip_lines = 0.5 + 0.5 * np.sin(x * 16.0 + mottle_med * 5.0)
    lip_tint = lip_vermilion[None, None, :] * (0.94 + 0.08 * lip_lines[..., None])
    bc = bc * (1.0 - lip_mask[..., None]) + (bc * lip_tint) * lip_mask[..., None]

    # Mouth parting shadow line + mouth corners
    mouth_line = np.exp(-0.5 * ((z - mouth_z) / 0.12) ** 2) * smoothstep(2.75, 2.15, ax) * smoothstep(14.2, 15.5, y)
    mouth_corners = gaussian2(ax, z, 2.48, 163.22, 0.42, 0.30) * face_front
    bc *= (1.0 - 0.52 * mouth_line - 0.24 * mouth_corners)[..., None]

    # =================================================================================
    # EYE SOCKETS, EYELIDS, LASHLINE & BROW GROUNDING (left/right eye centers: |x|=3.09, z=170.75)
    # =================================================================================
    # Soft orbital socket depression shading + subtle cool under-eye tone
    orbital = gaussian2(ax, z, 3.05, 170.45, 2.15, 1.45) * face_front
    under_eye = gaussian2(ax, z, 3.05, 169.35, 1.75, 0.62) * face_front
    inner_corner = gaussian2(ax, z, 1.62, 170.48, 0.52, 0.48) * face_front
    upper_lid_crease = (
        np.exp(-0.5 * ((z - (171.48 - 0.12 * ((ax - 3.2) ** 2))) / 0.20) ** 2)
        * smoothstep(5.1, 4.3, ax)
        * smoothstep(1.3, 1.9, ax)
        * face_front
    )
    lash_rim = (
        np.exp(-0.5 * ((z - 170.55) / 0.55) ** 2)
        * smoothstep(5.15, 4.5, ax)
        * smoothstep(1.55, 2.0, ax)
        * smoothstep(13.8, 15.0, y)
    )

    bc *= (1.0 - 0.15 * orbital - 0.22 * upper_lid_crease - 0.20 * lash_rim)[..., None]
    # Subtle cool-violet tint under eyes (blood vessels beneath thin orbital skin)
    bc[..., 0] *= 1.0 - 0.07 * under_eye
    bc[..., 1] *= 1.0 - 0.08 * under_eye
    bc[..., 2] *= 1.0 - 0.02 * under_eye
    # Subtle warm pink caruncle / medial corner
    bc[..., 0] *= 1.0 + 0.08 * inner_corner
    bc[..., 1] *= 1.0 - 0.14 * inner_corner
    bc[..., 2] *= 1.0 - 0.14 * inner_corner

    # Brow-ridge natural hairline root grounding (so sculpted Brows blend into skin seamlessly)
    brow_arch_z = 173.35 + 0.55 * np.exp(-0.5 * ((ax - 3.45) / 1.35) ** 2) - 0.18 * np.maximum(0.0, ax - 4.4)
    brow_ground = (
        np.exp(-0.5 * ((z - brow_arch_z) / 0.42) ** 2)
        * smoothstep(1.0, 1.6, ax)
        * smoothstep(5.85, 4.9, ax)
        * front
    )
    bc *= (1.0 - 0.16 * brow_ground)[..., None]

    # =================================================================================
    # NOSTRILS, ALAR CREASE & NASOLABIAL FOLDS
    # =================================================================================
    # Geometry-driven nostrils: under-nose normal pointing downward (nz < -0.32) at |x| in 0.4..1.45, z in 165.3..166.2
    nostril_cav = (
        smoothstep(-0.22, -0.58, nz)
        * gaussian2(ax, z, 0.86, 165.80, 0.55, 0.42)
        * smoothstep(15.6, 16.8, y)
    )
    alar_crease = gaussian2(ax, z, 1.72, 166.35, 0.48, 0.65) * face_front * smoothstep(0.02, 0.12, concav)
    nasolabial = (
        np.exp(-0.5 * ((ax - (1.85 + 0.42 * (166.2 - z))) / 0.55) ** 2)
        * smoothstep(162.8, 164.0, z)
        * smoothstep(166.8, 165.6, z)
        * face_front
    )
    bc *= (1.0 - 0.72 * nostril_cav - 0.22 * alar_crease - 0.08 * nasolabial)[..., None]

    # =================================================================================
    # REAL 3D RAYTRACED AO + CAVITY SHADING & NECK SHADOW
    # =================================================================================
    # Combine real 64-ray Blender hemisphere AO with local geometric concavity and explicit cavities
    geo_ao_clean = np.where(z < 153.4, np.maximum(geo_ao, 0.88), geo_ao)
    concav_ao = np.clip(1.0 - np.maximum(concav, 0.0) * 1.65, 0.45, 1.0)
    under_chin_ao = 1.0 - 0.30 * smoothstep(-0.20, -0.68, nz) * smoothstep(162.0, 158.0, z) * smoothstep(6.5, 14.0, y)
    neck_shadow = 1.0 - 0.18 * smoothstep(159.5, 153.0, z) * (0.45 + 0.55 * front)

    final_ao = np.clip(
        geo_ao_clean * concav_ao * under_chin_ao * neck_shadow
        * (1.0 - 0.55 * nostril_cav)
        * (1.0 - 0.42 * mouth_line)
        * (1.0 - 0.22 * upper_lid_crease),
        0.22,
        1.0,
    )

    # Bake subtle cavity darkening (35% of AO) into albedo so crevices keep depth even under diffuse fill light,
    # while full final_ao goes into MP_AMBIENT_OCCLUSION!
    bc *= (0.65 + 0.35 * final_ao)[..., None]
    bc = np.clip(bc, 0.05, 1.0)

    # =================================================================================
    # 2. ANATOMICAL PER-ZONE ROUGHNESS MAP (T-zone oily 0.34, lips 0.30, cheeks 0.46, jaw/neck 0.55)
    # =================================================================================
    rough = np.full((SIZE, SIZE), 0.54, dtype=np.float32)  # base scalp/neck/ears

    # Cheeks / mid-face: velvety 0.46
    midface = smoothstep(159.0, 165.0, z) * smoothstep(178.0, 174.0, z) * front
    rough = rough * (1.0 - midface) + 0.46 * midface

    # Oily T-zone: forehead center, glabella, nose bridge & tip, chin center -> 0.34!
    tzone_forehead = gaussian2(ax, z, 0.0, 175.8, 3.9, 2.3) * front
    tzone_nose = gaussian2(ax, z, 0.0, 168.3, 1.35, 2.65) * smoothstep(14.5, 16.8, y)
    tzone_chin = gaussian2(ax, z, 0.0, 160.7, 1.85, 1.25) * face_front
    tzone = np.clip(np.maximum.reduce([tzone_forehead, tzone_nose, tzone_chin]), 0.0, 1.0)
    rough = rough * (1.0 - tzone) + 0.34 * tzone

    # Cheekbones slight highlight sheen (0.41)
    cheekbone = gaussian2(ax, z, 4.4, 169.0, 1.8, 0.95) * face_front
    rough = rough * (1.0 - 0.55 * cheekbone) + 0.40 * (0.55 * cheekbone)

    # Moist lips (0.30)
    rough = rough * (1.0 - lip_mask) + 0.30 * lip_mask

    # Slightly drier/rougher jaw stubble & ears (0.56)
    rough = np.clip(rough + 0.055 * st + 0.03 * ear_zone, 0.24, 0.72)

    # Fine pore micro-roughness breakup (breaks up specular into organic pores instead of smooth plastic!)
    rough = np.clip(rough + 0.065 * pores_fine + 0.035 * mottle_med, 0.22, 0.78)

    # =================================================================================
    # 3. FACIAL MICRO-RELIEF HEIGHT (forehead expression lines, lip vertical grooves, lid folds, neck rings)
    # =================================================================================
    h_relief = np.full((SIZE, SIZE), 0.50, dtype=np.float32)
    # Subtle horizontal forehead expression micro-lines
    fh_lines = np.sin((z - 174.5) * 4.6 + mottle_broad * 1.4) * gaussian2(ax, z, 0.0, 176.0, 4.2, 1.6) * front
    h_relief += 0.08 * fh_lines
    # Fine vertical lip vermilion creases
    h_relief += 0.14 * (lip_lines - 0.5) * lip_mask - 0.28 * mouth_line
    # Upper eyelid fold & subtle crow's feet at outer eye corners
    h_relief -= 0.16 * upper_lid_crease
    crows_angle = np.arctan2(z - 170.5, np.maximum(ax - 4.75, 0.05))
    crows = np.sin(crows_angle * 9.0) * gaussian2(ax, z, 5.25, 170.45, 0.75, 0.70) * front
    h_relief += 0.06 * crows
    # Subtle neck horizontal skin lines
    neck_lines = np.sin((z - 154.0) * 3.8 + mottle_broad * 1.2) * smoothstep(158.8, 154.5, z) * front
    h_relief += 0.06 * neck_lines
    # Micro pore dimples (stronger on nose/inner cheeks)
    pore_amp = 0.08 + 0.10 * np.clip(tzone_nose + cheek_blush * 0.6, 0.0, 1.0)
    h_relief += pore_amp * pores_fine
    h_relief = np.clip(h_relief, 0.0, 1.0)

    # Save 2K BC (sRGB) & 2K ARM (Linear: R=AO, G=Roughness, B=MicroRelief Height)
    Image.fromarray(np.clip(bc * 255.0, 0, 255).astype(np.uint8), mode="RGB").save(
        out / "T_HurlerHeadAnat_BC.png", compress_level=3
    )
    arm = np.stack([final_ao, rough, h_relief], axis=-1)
    Image.fromarray(np.clip(arm * 255.0, 0, 255).astype(np.uint8), mode="RGB").save(
        out / "T_HurlerHeadAnat_ARM.png", compress_level=3
    )
    print(
        f"HeadAnat: {SIZE}x{SIZE} 3D-baked BC + ARM "
        f"(AO={final_ao.min():.2f}..{final_ao.max():.2f}, Rough={rough.min():.2f}..{rough.max():.2f})"
    )


def bake_skin_micro(out: Path):
    """Seamless 2K tileable micro-skin pores + Langer cross-hatch micro-wrinkles (BC, N, R)."""
    from PIL import Image

    rng = np.random.default_rng(241)
    # Multi-scale pore field: crisp pinpoint pores + softer secondary skin grain + broad melanin mottle
    p1 = tileable_noise(rng, 420, 420, SIZE)
    p2 = tileable_noise(rng, 210, 210, SIZE)
    fine = tileable_fbm(242, 96, octaves=3, size=SIZE)
    broad = tileable_fbm(243, 18, octaves=3, size=SIZE)

    # Diamond Langer skin micro-wrinkle lattice (diagonal micro-creases characteristic of real epidermis!)
    yy, xx = np.mgrid[0:SIZE, 0:SIZE].astype(np.float32) * (2.0 * math.pi / SIZE)
    warp1 = (fine - 0.5) * 2.2
    warp2 = (broad - 0.5) * 3.0
    d1 = np.abs(np.sin(26.0 * (xx + yy) + warp1 + warp2))
    d2 = np.abs(np.sin(24.0 * (xx - yy) - warp1 + warp2 * 0.8))
    langer = 1.0 - np.minimum(smoothstep(0.0, 0.22, d1), smoothstep(0.0, 0.22, d2))

    # Pores are sharp tiny indentations
    pore_pits = np.maximum(0.40 - p1, 0.0) ** 1.35 * 1.45 + np.maximum(0.36 - p2, 0.0) ** 1.5 * 0.75
    height = 0.55 - 0.42 * pore_pits - 0.10 * langer + 0.09 * (fine - 0.5) + 0.06 * (broad - 0.5)

    # Albedo modulation around ~0.94 with subtle warm/cool micro-capillary life
    lum = np.clip(0.95 + 0.16 * (height - 0.5) + 0.05 * (broad - 0.5), 0.72, 1.0)
    chrom = (broad - 0.5) * 0.08 + (fine - 0.5) * 0.03
    bc = np.clip(np.stack([lum + chrom * 0.65, lum - chrom * 0.35, lum - chrom * 0.55], axis=-1), 0.65, 1.0)
    Image.fromarray((bc * 255.0).astype(np.uint8), mode="RGB").save(out / "T_HurlerSkin_BC.png", compress_level=3)

    # Crisp pore & skin-grain OpenGL normal map
    nrm = height_to_normal_gl(height, strength=4.2, wrap_x=True, wrap_y=True)
    Image.fromarray(nrm, mode="RGB").save(out / "T_HurlerSkin_N.png", compress_level=3)

    # Packed R: R = micro-roughness (centered ~0.5, oily ridges lower, pore cavities higher),
    #           G = micro-pore AO, B = sweat micro-bead specular mask
    r_mod = np.clip(0.48 + 0.34 * pore_pits + 0.12 * langer - 0.10 * (fine - 0.5), 0.20, 0.88)
    pore_ao = np.clip(1.0 - 0.55 * pore_pits - 0.18 * langer, 0.48, 1.0)
    beads = smoothstep(0.68, 0.86, tileable_noise(np.random.default_rng(244), 160, 160, SIZE))
    rmap = np.stack([r_mod, pore_ao, beads], axis=-1)
    Image.fromarray((rmap * 255.0).astype(np.uint8), mode="RGB").save(out / "T_HurlerSkin_R.png", compress_level=3)
    print(f"SkinMicro: {SIZE}x{SIZE} seamless pores + Langer lines BC + N + R")


def bake_eyes(out: Path):
    """Photoreal 2K eyeball textures (T_HurlerEye_BC / _N / _R) mapped to exact PreSkinnedPosition eye front."""
    from PIL import Image

    # Coordinate space matches M_HurlerEyes:
    # rel = (Rest - eyeCenter) / 1.46; eyeUV = (0.5 + rel.x * 0.48, 0.5 - rel.z * 0.48)
    # Measured eyelid aperture: height 1.45 cm -> half-height 0.725 cm -> 0.725/1.46*0.48 = 0.238 UV!
    # Realistic human iris radius 0.58 cm -> 0.58/1.46*0.48 = 0.191 UV (fills ~80% of lid height!).
    # Realistic stadium-daylight pupil radius 0.21 cm -> 0.21/1.46*0.48 = 0.069 UV!
    coords = (np.arange(SIZE, dtype=np.float32) + 0.5) / SIZE
    uu, vv = np.meshgrid(coords, coords)
    dx = uu - 0.5
    dy = vv - 0.5  # +dy = downward in image (lower eyelid), -dy = upward (upper eyelid)
    r = np.sqrt(dx * dx + dy * dy)
    ang = np.arctan2(dy, dx)

    iris_r = 0.192
    pupil_r = 0.068

    n_rad = tileable_fbm(501, 24, octaves=4, size=SIZE)
    n_fine = tileable_fbm(502, 96, octaves=3, size=SIZE)
    n_vein1 = tileable_fbm(503, 12, octaves=4, size=SIZE)
    n_vein2 = tileable_fbm(504, 28, octaves=3, size=SIZE)

    # --- Sclera (clean healthy ivory-offwhite, gentle outer corner warmth, delicate subtle micro-capillaries) ---
    sclera_base = np.array([0.92, 0.89, 0.85], dtype=np.float32)
    outer_pink = smoothstep(0.28, 0.48, r)
    sclera = np.empty((SIZE, SIZE, 3), dtype=np.float32)
    sclera[..., 0] = sclera_base[0] * (1.0 - 0.05 * outer_pink + 0.02 * (n_rad - 0.5))
    sclera[..., 1] = sclera_base[1] * (1.0 - 0.18 * outer_pink + 0.015 * (n_rad - 0.5))
    sclera[..., 2] = sclera_base[2] * (1.0 - 0.22 * outer_pink + 0.015 * (n_rad - 0.5))

    # Fine organic branching scleral veins (ridgelines of dual FBM fields, subtle & healthy, fading out before limbus)
    v_ridge1 = 1.0 - smoothstep(0.0, 0.020, np.abs(n_vein1 - 0.50))
    v_ridge2 = 1.0 - smoothstep(0.0, 0.015, np.abs(n_vein2 - 0.50))
    veins = np.clip((0.60 * v_ridge1 + 0.40 * v_ridge2) * smoothstep(0.24, 0.37, r) * smoothstep(0.50, 0.39, r), 0.0, 1.0)
    vein_col = np.array([0.56, 0.20, 0.18], dtype=np.float32)
    sclera = sclera * (1.0 - 0.24 * veins[..., None]) + vein_col[None, None, :] * (0.24 * veins[..., None])

    # --- Iris (rich athletic hazel-slate-blue-amber multi-layered stroma fibers, crypts, collarette, limbal ring) ---
    rn = np.clip(r / iris_r, 0.0, 1.5)  # 0 at center, 1.0 at limbus
    # Warp angle slightly with organic noise so iris fibers curve naturally like real collagen stroma
    ang_w = ang + 0.14 * (n_rad - 0.5) + 0.05 * (n_fine - 0.5)
    fibers_major = 0.5 + 0.5 * np.sin(ang_w * 42.0 + rn * 5.0)
    fibers_mid = 0.5 + 0.5 * np.sin(ang_w * 96.0 - rn * 8.0 + 1.7)
    fibers_fine = 0.5 + 0.5 * np.sin(ang_w * 190.0 + rn * 11.0)
    stroma = np.clip(0.45 * fibers_major + 0.35 * fibers_mid + 0.20 * fibers_fine, 0.0, 1.0)

    # Dark Fuchs crypts (organic radial pits in mid-iris)
    crypts = smoothstep(0.56, 0.72, n_rad) * smoothstep(0.32, 0.52, rn) * smoothstep(0.90, 0.72, rn)

    # Collarette ring (bright wavy zig-zag ring around rn ~ 0.52 separating inner amber & outer slate-hazel)
    coll_r = 0.50 + 0.055 * np.sin(ang * 13.0 + 0.8) + 0.03 * np.cos(ang * 23.0)
    collarette = np.exp(-0.5 * ((rn - coll_r) / 0.055) ** 2)
    inner_zone = 1.0 - smoothstep_vec(coll_r - 0.06, coll_r + 0.09, rn)

    # Realistic athletic Irish hazel-blue-green-amber iris palette (reads vivid & human at portrait AND match range!)
    outer_col = np.array([0.16, 0.26, 0.29], dtype=np.float32)   # deep slate-blue-green outer stroma
    mid_col = np.array([0.24, 0.36, 0.28], dtype=np.float32)     # rich green-hazel mid fibers
    inner_col = np.array([0.46, 0.30, 0.13], dtype=np.float32)   # warm golden-amber peripupillary ring
    coll_col = np.array([0.56, 0.44, 0.24], dtype=np.float32)    # sunlit collarette ridge
    limbal_col = np.array([0.055, 0.085, 0.105], dtype=np.float32)

    iris = outer_col[None, None, :] * (1.0 - stroma[..., None]) + mid_col[None, None, :] * stroma[..., None]
    iris = iris * (1.0 - inner_zone[..., None]) + (inner_col[None, None, :] * (0.72 + 0.55 * stroma[..., None])) * inner_zone[..., None]
    iris = iris * (1.0 - 0.48 * collarette[..., None]) + coll_col[None, None, :] * (0.48 * collarette[..., None])
    iris *= (1.0 - 0.45 * crypts)[..., None]

    # Subtle lower-iris caustic glow & upper-iris lid shadow (makes eyes look ALIVE!)
    caustic = smoothstep(-0.04, 0.14, dy) * (1.0 - 0.4 * np.abs(dx / iris_r))
    upper_iris_shadow = smoothstep(0.02, -0.17, dy)
    iris *= (1.0 + 0.26 * caustic - 0.34 * upper_iris_shadow)[..., None]

    # Soft feathered dark limbal ring at outer edge of iris (rn in 0.82 .. 1.02)
    limbal_ring = smoothstep(0.76, 0.94, rn) * smoothstep(1.06, 0.96, rn)
    iris = iris * (1.0 - 0.82 * limbal_ring[..., None]) + limbal_col[None, None, :] * (0.82 * limbal_ring[..., None])

    # Soft limbus blend into sclera
    iris_mask = smoothstep(iris_r + 0.011, iris_r - 0.008, r)
    bc = sclera * (1.0 - iris_mask[..., None]) + iris * iris_mask[..., None]

    # Deep velvety black pupil with crisp natural margin
    pupil_mask = smoothstep(pupil_r + 0.004, pupil_r - 0.003, r)
    bc = bc * (1.0 - pupil_mask[..., None]) + 0.008 * pupil_mask[..., None]

    # --- Upper-eyelid & orbital ambient occlusion (goes into T_HurlerEye_R.G and subtly into BC) ---
    # Upper lid casts a soft curved shadow across top of eyeball (dy < -0.09)
    lid_curve = -0.135 + 0.25 * (dx * dx)
    upper_lid_ao = 1.0 - 0.48 * smoothstep_vec(lid_curve + 0.075, lid_curve - 0.045, dy)
    corner_ao = 1.0 - 0.26 * smoothstep(0.28, 0.47, r)
    eye_ao = np.clip(upper_lid_ao * corner_ao, 0.38, 1.0)
    bc *= (0.72 + 0.28 * eye_ao)[..., None]
    bc = np.clip(bc, 0.0, 1.0)

    # --- Concave iris bowl + radial stroma fiber normal map (OpenGL +Y up) ---
    # Concave iris dish bends incoming light onto the opposite side of the iris (caustic scattering!)
    bowl_h = -0.65 * np.clip(1.0 - rn * rn, 0.0, 1.0) * iris_mask
    fiber_h = (0.18 * stroma + 0.12 * collarette - 0.16 * crypts) * iris_mask * (1.0 - pupil_mask)
    eye_h = 0.5 + bowl_h + fiber_h
    eye_n = height_to_normal_gl(eye_h, strength=8.5, wrap_x=False, wrap_y=False)

    # --- Packed Eye R: R = wet roughness (0.04 cornea, 0.09 sclera), G = EyeAO, B = IrisMask ---
    eye_rough = np.where(r < iris_r + 0.015, 0.04, 0.09).astype(np.float32)
    eye_rough = 0.09 * (1.0 - iris_mask) + 0.04 * iris_mask
    eye_r = np.stack([eye_rough, eye_ao, iris_mask * (1.0 - pupil_mask)], axis=-1)

    Image.fromarray((bc * 255.0).astype(np.uint8), mode="RGB").save(out / "T_HurlerEye_BC.png", compress_level=3)
    Image.fromarray(eye_n, mode="RGB").save(out / "T_HurlerEye_N.png", compress_level=3)
    Image.fromarray((np.clip(eye_r, 0.0, 1.0) * 255.0).astype(np.uint8), mode="RGB").save(
        out / "T_HurlerEye_R.png", compress_level=3
    )
    print(f"Eyes: {SIZE}x{SIZE} photoreal iris + limbal ring + scleral veins + concave bowl BC + N + R")


def bake_hair_strands(out: Path):
    """2K seamless directional strand-flow hair & beard maps (T_HurlerHair_BC / _N / _R).

    V axis runs along strand growth direction (root -> tip), U axis runs across individual strands & clumps.
    """
    from PIL import Image

    # Multi-scale anisotropic strand noise (high frequency in U across strands, smooth elongated flow in V!)
    clumps = tileable_fbm(601, 22, octaves=3, size=SIZE, stretch_x=2.2, stretch_y=0.18)
    locks = tileable_fbm(602, 64, octaves=3, size=SIZE, stretch_x=3.0, stretch_y=0.22)
    strands = tileable_fbm(603, 180, octaves=2, size=SIZE, stretch_x=3.5, stretch_y=0.24)
    micro = tileable_fbm(604, 340, octaves=1, size=SIZE, stretch_x=2.5, stretch_y=0.25)

    # Subtle organic hair wave warp along V
    yy, xx = np.mgrid[0:SIZE, 0:SIZE].astype(np.float32) * (2.0 * math.pi / SIZE)
    wave_shift = (0.35 * np.sin(yy * 3.0 + clumps * 4.0) + 0.20 * np.cos(yy * 6.0 - locks * 3.0))
    # Crisp sinusoidal hair-fiber bundles warped by wave_shift
    f_clump = 0.5 + 0.5 * np.sin(xx * 44.0 + wave_shift * 3.2 + clumps * 5.0)
    f_lock = 0.5 + 0.5 * np.sin(xx * 136.0 + wave_shift * 5.5 + locks * 4.5)
    f_fiber = 0.5 + 0.5 * np.sin(xx * 340.0 + wave_shift * 8.0 + strands * 3.5)
    f_micro = 0.5 + 0.5 * np.sin(xx * 680.0 + wave_shift * 11.0 + micro * 3.0)

    # Rounded strand cross-section profile (sqrt makes individual cylindrical hair strands pop!)
    h_clump = np.sqrt(np.clip(f_clump, 0.02, 1.0))
    h_lock = np.sqrt(np.clip(f_lock, 0.02, 1.0))
    h_fiber = np.sqrt(np.clip(f_fiber, 0.02, 1.0))
    h_micro = np.sqrt(np.clip(f_micro, 0.02, 1.0))

    height = 0.36 * h_clump + 0.30 * h_lock + 0.22 * h_fiber + 0.12 * h_micro

    # Strand-to-strand melanin & tonal variation (centered around neutral ~0.88 so Color tint works for black/brown/blonde/ginger!)
    # Inter-clump valleys are darker (deep self-shadowing), outer ridges catch slightly warmer sheen!
    tone = np.clip(0.46 + 0.62 * height + 0.14 * (strands - 0.5) + 0.10 * (locks - 0.5), 0.28, 1.0)
    # Subtle warm/cool per-strand pigment shimmer (real hair has slight hue variance across individual fibers)
    melanin_var = (locks - 0.5) * 0.16 + (strands - 0.5) * 0.10
    bc = np.clip(
        np.stack([tone * (1.0 + 0.14 * melanin_var), tone * (1.0 + 0.03 * melanin_var), tone * (1.0 - 0.12 * melanin_var)], axis=-1),
        0.22,
        1.0,
    )

    # High-definition cylindrical strand normal map (strong X curvature across fibers, gentle Y along wave!)
    nrm = height_to_normal_gl(height, strength=5.4, wrap_x=True, wrap_y=True)

    # Packed Hair R:
    #   R = strand roughness (0.34 silky ridge highlights .. 0.62 deep valleys)
    #   G = strand ambient occlusion (0.38 deep inter-lock valleys .. 1.0 outer crown locks)
    #   B = anisotropic highlight shift jitter (breaks Marschner specular band into realistic hair sheen!)
    rough = np.clip(0.60 - 0.26 * height + 0.08 * (micro - 0.5), 0.32, 0.68)
    strand_ao = np.clip(0.38 + 0.62 * np.clip(0.55 * h_clump + 0.45 * h_lock, 0.0, 1.0), 0.35, 1.0)
    shift = np.clip(0.5 + 0.35 * (locks - 0.5) + 0.25 * (strands - 0.5) + 0.15 * np.sin(yy * 4.0 + clumps * 5.0), 0.05, 0.95)
    rmap = np.stack([rough, strand_ao, shift], axis=-1)

    Image.fromarray((bc * 255.0).astype(np.uint8), mode="RGB").save(out / "T_HurlerHair_BC.png", compress_level=3)
    Image.fromarray(nrm, mode="RGB").save(out / "T_HurlerHair_N.png", compress_level=3)
    Image.fromarray((rmap * 255.0).astype(np.uint8), mode="RGB").save(out / "T_HurlerHair_R.png", compress_level=3)
    print(f"Hair: {SIZE}x{SIZE} directional strand-flow BC + N + R")


def normalize_bc(path: Path, gain=0.45, target=228.0):
    from PIL import Image

    im = Image.open(path).convert("RGB").resize((SIZE, SIZE), Image.Resampling.LANCZOS)
    arr = np.asarray(im, dtype=np.float32)
    lum = arr[..., 0] * 0.299 + arr[..., 1] * 0.587 + arr[..., 2] * 0.114
    mean = max(float(lum.mean()), 1.0)
    mod = np.clip(target + (lum - mean) * gain, 145.0, 255.0).astype(np.uint8)
    return Image.fromarray(np.stack([mod, mod, mod], axis=-1), mode="RGB")


def copy_normal(path: Path, strength=1.0):
    from PIL import Image

    im = Image.open(path).convert("RGB").resize((SIZE, SIZE), Image.Resampling.LANCZOS)
    if abs(strength - 1.0) < 1e-3:
        return im
    arr = np.asarray(im, dtype=np.float32) / 127.5 - 1.0
    arr[..., 0] *= strength
    arr[..., 1] *= strength
    length = np.sqrt(np.maximum(arr[..., 0] ** 2 + arr[..., 1] ** 2 + arr[..., 2] ** 2, 1e-6))
    arr /= length[..., None]
    return Image.fromarray(np.clip((arr + 1.0) * 127.5, 0, 255).astype(np.uint8), mode="RGB")


def load_gray_2k(path: Path) -> np.ndarray:
    from PIL import Image

    im = Image.open(path).convert("L").resize((SIZE, SIZE), Image.Resampling.LANCZOS)
    return np.asarray(im, dtype=np.float32) / 255.0


def bake_cc0_gear_and_cloth(out: Path):
    """Process real CC0 2K photogrammetry scans: Fabric030, Leather026, Wood049, Plastic011, Metal049A."""
    from PIL import Image

    # 1. Cloth (Fabric030: Color + NormalGL + Roughness + AmbientOcclusion + organic wear breakup in B)
    fab_dir = DL_HURLER / "Fabric030"
    normalize_bc(fab_dir / "Fabric030_2K-JPG_Color.jpg", gain=0.40, target=232.0).save(
        out / "T_HurlerCloth_BC.png", compress_level=3
    )
    copy_normal(fab_dir / "Fabric030_2K-JPG_NormalGL.jpg", strength=0.78).save(
        out / "T_HurlerCloth_N.png", compress_level=3
    )
    fab_r = load_gray_2k(fab_dir / "Fabric030_2K-JPG_Roughness.jpg")
    fab_ao = load_gray_2k(fab_dir / "Fabric030_2K-JPG_AmbientOcclusion.jpg")
    # Remap roughness slightly tighter around neutral 0.5 for shader modulation, preserve full micro-contrast
    fab_r_norm = np.clip(0.5 + (fab_r - fab_r.mean()) * 1.45, 0.08, 0.95)
    fab_ao_clean = np.clip(0.35 + 0.65 * fab_ao, 0.35, 1.0)
    splat_noise = tileable_fbm(701, 18, octaves=4, size=SIZE)
    cloth_ra = np.stack([fab_r_norm, fab_ao_clean, splat_noise], axis=-1)
    Image.fromarray((cloth_ra * 255.0).astype(np.uint8), mode="RGB").save(out / "T_HurlerCloth_RA.png", compress_level=3)
    print("Cloth: 2048x2048 CC0 Fabric030 BC + N + RA(Rough/AO/WearNoise)")

    # 2. Leather (Leather026: boots, boot sole, hurley grip, rubber helmet trim)
    lea_dir = DL_HURLER / "Leather026"
    normalize_bc(lea_dir / "Leather026_2K-JPG_Color.jpg", gain=0.44, target=228.0).save(
        out / "T_HurlerLeather_BC.png", compress_level=3
    )
    copy_normal(lea_dir / "Leather026_2K-JPG_NormalGL.jpg", strength=0.92).save(
        out / "T_HurlerLeather_N.png", compress_level=3
    )
    lea_r = load_gray_2k(lea_dir / "Leather026_2K-JPG_Roughness.jpg")
    lea_r_norm = np.clip(0.5 + (lea_r - lea_r.mean()) * 1.6, 0.08, 0.95)
    lea_ao = np.clip(1.0 - 0.35 * (lea_r - lea_r.min()) / max(lea_r.max() - lea_r.min(), 1e-4), 0.65, 1.0)
    Image.fromarray((np.stack([lea_r_norm, lea_ao, splat_noise], axis=-1) * 255.0).astype(np.uint8), mode="RGB").save(
        out / "T_HurlerLeather_R.png", compress_level=3
    )
    print("Leather: 2048x2048 CC0 Leather026 BC + N + R")

    # 3. Irish Ash Wood (Wood049: polished hurley shaft & bas)
    ash_dir = DL_STADIUM / "Wood049"
    normalize_bc(ash_dir / "Wood049_2K-JPG_Color.jpg", gain=0.68, target=226.0).save(
        out / "T_HurlerAsh_BC.png", compress_level=3
    )
    copy_normal(ash_dir / "Wood049_2K-JPG_NormalGL.jpg", strength=0.82).save(
        out / "T_HurlerAsh_N.png", compress_level=3
    )
    ash_r = load_gray_2k(ash_dir / "Wood049_2K-JPG_Roughness.jpg")
    ash_r_norm = np.clip(0.5 + (ash_r - ash_r.mean()) * 1.55, 0.08, 0.95)
    ash_ao = np.clip(1.0 - 0.25 * (ash_r - ash_r.min()) / max(ash_r.max() - ash_r.min(), 1e-4), 0.72, 1.0)
    Image.fromarray((np.stack([ash_r_norm, ash_ao, splat_noise], axis=-1) * 255.0).astype(np.uint8), mode="RGB").save(
        out / "T_HurlerAsh_R.png", compress_level=3
    )
    print("Ash: 2048x2048 CC0 Wood049 BC + N + R")

    # 4. Brushed Stainless Steel (Metal049A + fine brushed grain for helmet faceguard cage & hurley steel hoop)
    met_dir = DL_STADIUM / "Metal049A"
    normalize_bc(met_dir / "Metal049A_4K-JPG_Color.jpg", gain=0.55, target=234.0).save(
        out / "T_HurlerMetal_BC.png", compress_level=3
    )
    brush_h = tileable_fbm(720, 48, octaves=3, size=SIZE, stretch_x=0.25, stretch_y=4.5)
    brush_n = height_to_normal_gl(brush_h, strength=1.45, wrap_x=True, wrap_y=True)
    met_n_scan = np.asarray(copy_normal(met_dir / "Metal049A_4K-JPG_NormalGL.jpg", strength=0.85), dtype=np.float32)
    met_n_blend = np.clip(0.55 * met_n_scan + 0.45 * brush_n.astype(np.float32), 0, 255).astype(np.uint8)
    Image.fromarray(met_n_blend, mode="RGB").save(out / "T_HurlerMetal_N.png", compress_level=3)
    met_r = load_gray_2k(met_dir / "Metal049A_4K-JPG_Roughness.jpg")
    met_r_norm = np.clip(0.5 + (met_r - met_r.mean()) * 1.45 + (brush_h - 0.5) * 0.38, 0.10, 0.92)
    met_ao = np.clip(1.0 - 0.22 * (met_r - met_r.min()) / max(met_r.max() - met_r.min(), 1e-4), 0.75, 1.0)
    Image.fromarray((np.stack([met_r_norm, met_ao, splat_noise], axis=-1) * 255.0).astype(np.uint8), mode="RGB").save(
        out / "T_HurlerMetal_R.png", compress_level=3
    )
    print("Metal: 2048x2048 CC0 Metal049A + brushed steel grain BC + N + R")

    # 5. Polycarbonate Mycro/Cooper Helmet (Plastic011 + ultra-fine razor-thin hurley-clash micro-scratches)
    pla_dir = DL_STADIUM / "Plastic011"
    pla_r = load_gray_2k(pla_dir / "Plastic011_2K-JPG_Roughness.jpg")
    # Thin directional micro-scratches (ridge lines of high-freq anisotropic noise)
    sc_a = tileable_fbm(710, 20, octaves=3, size=SIZE, stretch_x=0.22, stretch_y=3.5)
    sc_b = tileable_fbm(711, 24, octaves=3, size=SIZE, stretch_x=3.2, stretch_y=0.25)
    sc_mask = smoothstep(0.55, 0.78, tileable_fbm(712, 12, octaves=2, size=SIZE))
    thin_a = (1.0 - smoothstep(0.0, 0.014, np.abs(sc_a - 0.52))) * sc_mask
    thin_b = (1.0 - smoothstep(0.0, 0.012, np.abs(sc_b - 0.48))) * (1.0 - sc_mask * 0.6)
    scuffs = np.clip(np.maximum(thin_a, thin_b * 0.85), 0.0, 1.0)
    # ClearCoat roughness channel (G): mostly glossy 0.06..0.10, slightly scuffed up to 0.22 on fine micro-scratches
    cc_rough = np.clip(0.075 + (pla_r - pla_r.mean()) * 0.14 + 0.14 * scuffs, 0.045, 0.26)
    base_rough = np.clip(0.22 + (pla_r - pla_r.mean()) * 0.22 + 0.10 * scuffs, 0.12, 0.40)
    helm_r = np.stack([base_rough, cc_rough, scuffs], axis=-1)
    Image.fromarray((helm_r * 255.0).astype(np.uint8), mode="RGB").save(out / "T_HurlerHelmet_R.png", compress_level=3)
    pla_n_scan = np.asarray(copy_normal(pla_dir / "Plastic011_2K-JPG_NormalGL.jpg", strength=0.28), dtype=np.float32)
    sc_n = height_to_normal_gl(-0.35 * scuffs, strength=1.2, wrap_x=True, wrap_y=True).astype(np.float32)
    helm_n = np.clip(0.75 * pla_n_scan + 0.25 * sc_n, 0, 255).astype(np.uint8)
    Image.fromarray(helm_n, mode="RGB").save(out / "T_HurlerHelmet_N.png", compress_level=3)
    print("Helmet: 2048x2048 CC0 Plastic011 + fine micro-scratches N + R")


def bake_numbers_atlas(out: Path):
    from PIL import Image, ImageDraw, ImageFilter, ImageFont

    cell_w, cell_h = 204, 256
    img = Image.new("L", (cell_w * 10, cell_h), 0)
    draw = ImageDraw.Draw(img)
    font = ImageFont.truetype(str(FONT_TTF), 210)
    try:
        font.set_variation_by_axes([32, 850])
    except Exception:
        pass
    for digit in range(10):
        ch = str(digit)
        bbox = font.getbbox(ch)
        w = bbox[2] - bbox[0]
        h = bbox[3] - bbox[1]
        x = digit * cell_w + (cell_w - w) * 0.5 - bbox[0]
        y = (cell_h - h) * 0.5 - bbox[1]
        draw.text((x, y), ch, fill=255, font=font)
    img = img.resize((2048, 256), Image.Resampling.LANCZOS).filter(ImageFilter.GaussianBlur(radius=0.8))
    img.save(out / "T_HurlerNumbers_M.png", compress_level=3)
    print("Numbers: 2048x256 Inter.ttf athletic numeral atlas")


def render_qa_sheet(out: Path):
    """Compose a visual inspection contact sheet of the newly baked photoreal character maps."""
    from PIL import Image, ImageDraw

    tile = 384
    pad = 16
    cols, rows = 4, 3
    sheet = Image.new("RGB", (cols * tile + (cols + 1) * pad, rows * tile + (rows + 1) * pad + 26 * rows), (18, 22, 26))
    draw = ImageDraw.Draw(sheet)

    # Preview HeadAnat BC tinted with a realistic Irish skin tone so we see exact facial readability!
    head_bc = np.asarray(Image.open(out / "T_HurlerHeadAnat_BC.png").convert("RGB"), dtype=np.float32) / 255.0
    skin_lin = np.array([0.78, 0.56, 0.46], dtype=np.float32)
    head_preview = Image.fromarray(np.clip(head_bc * skin_lin[None, None, :] * 255.0, 0, 255).astype(np.uint8))

    head_arm = np.asarray(Image.open(out / "T_HurlerHeadAnat_ARM.png").convert("RGB"), dtype=np.uint8)
    head_ao = Image.fromarray(np.repeat(head_arm[..., 0:1], 3, axis=-1))
    head_rough = Image.fromarray(np.repeat(head_arm[..., 1:2], 3, axis=-1))

    # Zoomed front-face crop of HeadAnat preview (center 50% width = front +/- 90 deg!)
    w = head_preview.width
    front_face = head_preview.crop((w // 4, 0, 3 * w // 4, head_preview.height))

    items = [
        ("HeadAnat Front Face (Tinted)", front_face),
        ("HeadAnat 360 AO (64-ray 3D)", head_ao),
        ("HeadAnat 360 Roughness (T-zone)", head_rough),
        ("Eye Photoreal BC (Iris/Veins)", Image.open(out / "T_HurlerEye_BC.png")),
        ("Eye Concave Bowl Normal", Image.open(out / "T_HurlerEye_N.png")),
        ("Skin Micro-Pores Normal (Crop)", Image.open(out / "T_HurlerSkin_N.png").crop((0, 0, 512, 512))),
        ("Hair Strand Flow BC (Crop)", Image.open(out / "T_HurlerHair_BC.png").crop((0, 0, 768, 768))),
        ("Hair Strand Flow Normal (Crop)", Image.open(out / "T_HurlerHair_N.png").crop((0, 0, 768, 768))),
        ("Cloth CC0 Fabric030 Normal", Image.open(out / "T_HurlerCloth_N.png").crop((0, 0, 768, 768))),
        ("Helmet Polycarb Scuffs R/CC", Image.open(out / "T_HurlerHelmet_R.png").crop((0, 0, 768, 768))),
        ("Ash Wood CC0 Wood049 BC", Image.open(out / "T_HurlerAsh_BC.png").crop((0, 0, 768, 768))),
        ("Brushed Steel Metal049A N", Image.open(out / "T_HurlerMetal_N.png").crop((0, 0, 768, 768))),
    ]
    for idx, (label, im) in enumerate(items):
        r = idx // cols
        c = idx % cols
        x0 = pad + c * (tile + pad)
        y0 = pad + r * (tile + pad + 26)
        thumb = im.convert("RGB").resize((tile, tile), Image.Resampling.LANCZOS)
        sheet.paste(thumb, (x0, y0 + 22))
        draw.text((x0 + 4, y0 + 3), label, fill=(235, 240, 244))

    qa_path = out.parent / "photoreal_surfaces_qa.png"
    sheet.save(qa_path, compress_level=3)
    print(f"QA Sheet: {qa_path}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--fbx", type=Path, default=DEFAULT_FBX if DEFAULT_FBX.exists() else FALLBACK_FBX)
    parser.add_argument("--blender", type=Path, default=DEFAULT_BLENDER)
    parser.add_argument("--blender-bake", type=Path, default=None, help="Internal mode run inside Blender")
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    args, _ = parser.parse_known_args(argv)

    if args.blender_bake is not None:
        run_blender_head_bake(args.fbx.resolve(), args.blender_bake.resolve())
        return

    args.out.mkdir(parents=True, exist_ok=True)
    cache_npz = args.out.parent / "head_geometry_bake.npz"

    if not args.fbx.exists():
        raise RuntimeError(f"Missing archetype FBX for 3D head bake: {args.fbx}")
    if not args.blender.exists():
        raise RuntimeError(f"Missing Blender 4.5.17 executable: {args.blender}")

    print(f"[PhotorealSurfaces] Invoking Blender 4.5.17 3D head AO & landmark baker on {args.fbx.name}...")
    cmd = [
        str(args.blender),
        "--background",
        "--python-exit-code",
        "1",
        "--python",
        str(Path(__file__).resolve()),
        "--",
        "--out",
        str(args.out),
        "--fbx",
        str(args.fbx),
        "--blender-bake",
        str(cache_npz),
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    for line in res.stdout.splitlines():
        if "[BlenderBake]" in line or "Error" in line:
            print(line)
    if res.returncode != 0:
        print(res.stderr[-2000:])
        raise RuntimeError(f"Blender head bake failed with exit code {res.returncode}")

    bake_head_anatomical_maps(cache_npz, args.out)
    bake_skin_micro(args.out)
    bake_eyes(args.out)
    bake_hair_strands(args.out)
    bake_cc0_gear_and_cloth(args.out)
    bake_numbers_atlas(args.out)
    render_qa_sheet(args.out)
    print(f"[PhotorealSurfaces] Done! Generated all 2K textures in {args.out}")


if __name__ == "__main__":
    main()
