"""Build the GPU VAT animated stadium crowd kit and sideline props in Blender.

    blender --background --python-exit-code 1 --python Tools/BuildCrowdVAT.py -- --out Saved/Fleet/W1F_Crowd/Build

Generates:
  * Textures/T_CrowdVAT_Motion.png      (64x16 linear RGBA motion-curve LUT: 4 clips x 4 rows)
  * Meshes/SM_SpectatorVAT_*_LOD0..2.fbx (8 representative non-Nanite 3-LOD crowd meshes: 4 seated, 4 standing)
  * Meshes/SM_Sideline_FlagPole.fbx      (articulated GAA umpire flag pole)
  * Meshes/SM_Sideline_FlagCloth.fbx     (subdivided cloth flag pinned at UV.x = 0)
  * Meshes/SM_Sideline_Tripod.fbx        (broadcast camera tripod legs)
  * Meshes/SM_Sideline_BroadcastCamera.fbx (broadcast telephoto TV camera head, pivot at gimbal)
  * crowd_vat_palette.json + Content/Ashfield/Data/crowd_vat_palette.json
"""

import argparse
import json
import math
import struct
import sys
import zlib
from pathlib import Path

import bpy
import numpy as np

REPO = Path(__file__).resolve().parent.parent
CROWD_MESH_SRC = REPO / "Saved" / "CrowdKit" / "build" / "spectators" / "Meshes"
CROWD_PALETTE_SRC = REPO / "Content" / "Ashfield" / "Data" / "crowd_palette.json"
VAT_PALETTE_DST = REPO / "Content" / "Ashfield" / "Data" / "crowd_vat_palette.json"

FBX_OPTIONS = dict(
    axis_forward="-Y",
    axis_up="Z",
    apply_scale_options="FBX_SCALE_NONE",
    global_scale=1.0,
    apply_unit_scale=True,
    bake_space_transform=False,
    use_selection=True,
    add_leaf_bones=False,
    mesh_smooth_type="FACE",
    use_mesh_modifiers=False,
    path_mode="AUTO",
    embed_textures=False,
    bake_anim=False,
)

# 8 representative spectators (4 seated, 4 standing) covering demographics, attire, and calm/active silhouettes.
VAT_CATALOGUE = [
    # --- 4 seated ---
    dict(
        name="SM_SpectatorVAT_Seated_ManPuffer",
        source="SM_Spectator_AdultMan_Relaxed_Puffer",
        material_instance="MI_SpectatorVAT_Seated_Fair_Young_C12",
        weight=1.0,
        seated=True,
        kind="seat",
        pose="seated_relaxed",
        body="adult_man",
        skin_range=[0.0, 0.34],
        hair_range=[0.0, 0.62],
        county_share=0.12,
    ),
    dict(
        name="SM_SpectatorVAT_Seated_WomanParka",
        source="SM_Spectator_AdultWoman_Relaxed_Parka",
        material_instance="MI_SpectatorVAT_Seated_Fair_Young_C12",
        weight=1.0,
        seated=True,
        kind="seat",
        pose="seated_relaxed",
        body="adult_woman",
        skin_range=[0.0, 0.34],
        hair_range=[0.0, 0.62],
        county_share=0.12,
    ),
    dict(
        name="SM_SpectatorVAT_Seated_WomanJersey",
        source="SM_Spectator_AdultWoman_Clap_Jersey",
        material_instance="MI_SpectatorVAT_Seated_Tan_Young_C100",
        weight=0.85,
        seated=True,
        kind="seat",
        pose="seated_clap",
        body="adult_woman_b",
        skin_range=[0.04, 0.46],
        hair_range=[0.0, 0.62],
        county_share=1.0,
    ),
    dict(
        name="SM_SpectatorVAT_Seated_OlderCoat",
        source="SM_Spectator_OlderMan_Relaxed_Coat",
        material_instance="MI_SpectatorVAT_Seated_Fair_Older_C05",
        weight=0.80,
        seated=True,
        kind="seat",
        pose="seated_relaxed",
        body="older_man",
        skin_range=[0.0, 0.34],
        hair_range=[0.58, 0.92],
        county_share=0.05,
    ),
    # --- 4 standing ---
    dict(
        name="SM_SpectatorVAT_Stand_OlderCoat",
        source="SM_Spectator_OlderMan_Stand_Coat",
        material_instance="MI_SpectatorVAT_Stand_Fair_Older_C05",
        weight=1.0,
        seated=False,
        kind="standing",
        pose="stand_relaxed",
        body="older_man",
        skin_range=[0.0, 0.34],
        hair_range=[0.58, 0.92],
        county_share=0.05,
    ),
    dict(
        name="SM_SpectatorVAT_Stand_WomanHoodie",
        source="SM_Spectator_AdultWoman_Clap_Hoodie",
        material_instance="MI_SpectatorVAT_Stand_Mixed_Dark_C20",
        weight=0.90,
        seated=False,
        kind="standing",
        pose="stand_clap",
        body="adult_woman_b",
        skin_range=[0.20, 0.70],
        hair_range=[0.0, 0.30],
        county_share=0.20,
    ),
    dict(
        name="SM_SpectatorVAT_Stand_ManClap",
        source="SM_Spectator_AdultMan_Clap_Tee",
        material_instance="MI_SpectatorVAT_Stand_Deep_Dark_C40",
        weight=0.70,
        seated=False,
        kind="standing",
        pose="stand_clap",
        body="adult_man_b",
        skin_range=[0.62, 1.0],
        hair_range=[0.0, 0.30],
        county_share=0.40,
    ),
    dict(
        name="SM_SpectatorVAT_Stand_ManJersey",
        source="SM_Spectator_AdultMan_ArmsUp_Jersey",
        material_instance="MI_SpectatorVAT_Stand_Fair_Young_C100",
        weight=0.25,
        seated=False,
        kind="standing",
        pose="stand_arms_up",
        body="adult_man",
        skin_range=[0.0, 0.34],
        hair_range=[0.0, 0.62],
        county_share=1.0,
    ),
]

LOD_TARGETS = [3600, 1350, 480]
LOD_SCREEN_SIZES = [1.0, 0.22, 0.08]
VAT_FRAMES = 64
VAT_ROWS = 16  # 4 clips x 4 rows (Torso, Arms, Head, BodyWave)


def write_png(path, array):
    array = np.ascontiguousarray(array, dtype=np.uint8)
    h, w = array.shape[:2]
    channels = array.shape[2] if array.ndim == 3 else 1
    colour = {1: 0, 3: 2, 4: 6}[channels]
    raw = b"".join(b"\x00" + array[y].tobytes() for y in range(h))

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, colour, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(raw, 6))
        + chunk(b"IEND", b"")
    )
    Path(path).write_bytes(png)


def smoothstep(edge0, edge1, x):
    t = np.clip((x - edge0) / max(edge1 - edge0, 1e-6), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def build_motion_lut(out_path):
    """Build 64x16 RGBA motion-curve LUT encoding 4 looping clips x 4 channel rows.

    Value encoding: byte = round(128 + clamp(v, -1, 1) * 127) so 0.0 maps to exact 128/255.
    Clip 0 (rows  0..3): Seated idle / lean & follow play
    Clip 1 (rows  4..7): Seated clap / engaged applause
    Clip 2 (rows  8..11): Standing terrace sway & clap
    Clip 3 (rows 12..15): Goal eruption / staggered Mexican wave
    """
    t = np.arange(VAT_FRAMES, dtype=np.float64) / VAT_FRAMES
    th = 2.0 * math.pi * t
    lut = np.zeros((VAT_ROWS, VAT_FRAMES, 4), dtype=np.float64)

    # --- Clip 0: Seated idle / lean & follow ---
    # Row 0: Torso (R=sway X, G=lean Y, B=breath Z, A=twist yaw)
    lut[0, :, 0] = 0.55 * np.sin(th) + 0.30 * np.sin(2 * th + 0.9) + 0.15 * np.cos(3 * th - 0.4)
    lut[0, :, 1] = 0.58 * np.sin(th - 0.5) + 0.27 * np.cos(2 * th + 0.3) + 0.15 * np.sin(3 * th)
    lut[0, :, 2] = 0.45 * np.sin(2 * th) + 0.35 * np.cos(th + 0.7) + 0.20 * np.sin(4 * th)
    lut[0, :, 3] = 0.65 * np.cos(th + 0.4) + 0.35 * np.sin(2 * th - 0.8)
    # Row 1: Arms (R=inward clap, G=forward Y, B=lift Z, A=L/R alternation)
    lut[1, :, 0] = 0.12 * np.sin(2 * th) + 0.08 * np.cos(3 * th)
    lut[1, :, 1] = 0.45 * np.sin(th + 0.6) + 0.25 * np.cos(2 * th)
    lut[1, :, 2] = 0.40 * np.cos(th - 0.3) + 0.25 * np.sin(2 * th + 1.1)
    lut[1, :, 3] = 0.50 * np.sin(th + 1.2) + 0.30 * np.cos(2 * th - 0.5)
    # Row 2: Head (R=yaw look across pitch, G=nod, B=tilt)
    lut[2, :, 0] = 0.65 * np.sin(th + 0.2) + 0.25 * np.sin(2 * th - 1.1) + 0.10 * np.cos(3 * th)
    lut[2, :, 1] = 0.45 * np.cos(2 * th + 0.5) + 0.25 * np.sin(3 * th)
    lut[2, :, 2] = 0.50 * np.sin(th - 0.9) + 0.30 * np.cos(2 * th)
    # Row 3: BodyWave (calm)

    # --- Clip 1: Seated clap / engaged ---
    clap6 = np.power(np.maximum(0.0, np.sin(6 * th)), 2.2)
    lut[4, :, 0] = 0.30 * np.sin(th) + 0.20 * np.cos(2 * th + 0.4)
    lut[4, :, 1] = 0.38 + 0.34 * np.sin(th) + 0.18 * np.cos(2 * th)
    lut[4, :, 2] = 0.35 * np.sin(6 * th) + 0.22 * np.sin(2 * th)
    lut[4, :, 3] = 0.40 * np.sin(th - 0.5) + 0.25 * np.cos(3 * th)
    lut[5, :, 0] = 0.92 * clap6
    lut[5, :, 1] = 0.28 + 0.28 * np.cos(6 * th)
    lut[5, :, 2] = 0.35 + 0.42 * np.sin(6 * th - 0.35)
    lut[5, :, 3] = 0.25 * np.sin(3 * th)
    lut[6, :, 0] = 0.50 * np.sin(th) + 0.30 * np.cos(3 * th)
    lut[6, :, 1] = 0.30 + 0.40 * np.sin(6 * th)
    lut[6, :, 2] = 0.25 * np.cos(2 * th)
    lut[7, :, 2] = 0.22 * clap6

    # --- Clip 2: Standing terrace sway & clap ---
    clap4 = np.power(np.maximum(0.0, np.sin(4 * th)), 2.0) * (0.45 + 0.55 * (0.5 + 0.5 * np.sin(th)))
    lut[8, :, 0] = 0.65 * np.sin(th) + 0.25 * np.cos(2 * th + 0.6)
    lut[8, :, 1] = 0.18 + 0.35 * np.cos(th - 0.3) + 0.15 * np.sin(2 * th)
    lut[8, :, 2] = 0.32 * np.sin(2 * th) + 0.20 * np.cos(4 * th)
    lut[8, :, 3] = 0.45 * np.cos(th + 0.2) + 0.20 * np.sin(2 * th)
    lut[9, :, 0] = 0.65 * clap4
    lut[9, :, 1] = 0.22 * np.sin(2 * th + 0.5) + 0.18 * clap4
    lut[9, :, 2] = 0.38 * np.sin(4 * th) + 0.22 * np.cos(2 * th)
    lut[9, :, 3] = 0.42 * np.sin(2 * th)
    lut[10, :, 0] = 0.62 * np.sin(th - 0.5) + 0.28 * np.cos(2 * th + 1.0)
    lut[10, :, 1] = 0.35 * np.sin(2 * th)
    lut[10, :, 2] = 0.30 * np.cos(th + 0.8)
    lut[11, :, 2] = 0.16 * np.sin(2 * th)

    # --- Clip 3: Goal eruption / staggered Mexican wave ---
    clap_cheer = np.power(np.maximum(0.0, np.sin(6 * th)), 1.8)
    jump_wave = 0.45 + 0.55 * np.power(np.abs(np.sin(2 * th)), 0.72)
    lut[12, :, 0] = 0.55 * np.sin(3 * th) + 0.25 * np.cos(2 * th)
    lut[12, :, 1] = 0.52 + 0.35 * np.sin(4 * th)
    lut[12, :, 2] = 0.48 + 0.42 * np.abs(np.sin(3 * th))
    lut[12, :, 3] = 0.55 * np.sin(2 * th + 0.5)
    lut[13, :, 0] = 0.45 * clap_cheer
    lut[13, :, 1] = 0.42 + 0.32 * np.cos(4 * th)
    lut[13, :, 2] = 0.70 + 0.28 * np.sin(4 * th)
    lut[13, :, 3] = 0.85 * np.sin(3 * th)
    lut[14, :, 0] = 0.45 * np.sin(2 * th)
    lut[14, :, 1] = 0.45 + 0.32 * np.sin(4 * th)
    lut[14, :, 2] = 0.35 * np.cos(3 * th)
    lut[15, :, 0] = 0.42 + 0.32 * np.sin(2 * th)
    lut[15, :, 1] = 0.50 * np.sin(2 * th + 0.4)
    lut[15, :, 2] = jump_wave
    lut[15, :, 3] = 0.75 + 0.25 * np.sin(4 * th)

    encoded = np.round(128.0 + np.clip(lut, -1.0, 1.0) * 127.0).astype(np.uint8)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    write_png(out_path, encoded)
    return encoded


def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.scale_length = 0.01
    return scene


def export_fbx(obj, path):
    path.parent.mkdir(parents=True, exist_ok=True)
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.export_scene.fbx(filepath=str(path), object_types={"MESH"}, **FBX_OPTIONS)


def compute_crown_height(mesh, seated):
    """Find head/hat crown Z cleanly even when arms are raised above the head."""
    verts = np.array([v.co[:] for v in mesh.vertices], dtype=np.float64)
    ca = mesh.color_attributes[0] if mesh.color_attributes else None
    if ca is not None and ca.domain == "CORNER":
        loop_vi = np.empty(len(mesh.loops), dtype=np.int64)
        mesh.loops.foreach_get("vertex_index", loop_vi)
        raw = np.empty(len(mesh.loops) * 4, dtype=np.float32)
        ca.data.foreach_get("color", raw)
        lcol = raw.reshape(-1, 4)
        vcol = np.zeros((len(verts), 4), dtype=np.float64)
        cnt = np.zeros(len(verts), dtype=np.float64)
        np.add.at(vcol, loop_vi, lcol)
        np.add.at(cnt, loop_vi, 1.0)
        vcol /= np.maximum(cnt[:, None], 1.0)
        center_head = (np.abs(verts[:, 0]) < 15.0) & (vcol[:, 1] < 0.18) & (vcol[:, 2] > 0.5)
        if np.any(center_head):
            return float(verts[center_head, 2].max())
    return 94.0 if seated else 176.0


def bake_vat_attributes(mesh, z_crown, seated):
    """Add UV1 ('VAT_Rig') and encode head mask into vertex color alpha on the given Blender mesh."""
    mesh.calc_loop_triangles()
    verts = np.array([v.co[:] for v in mesh.vertices], dtype=np.float64)
    nloops = len(mesh.loops)
    loop_vi = np.empty(nloops, dtype=np.int64)
    mesh.loops.foreach_get("vertex_index", loop_vi)

    # Ensure UV0 exists
    if not mesh.uv_layers:
        mesh.uv_layers.new(name="UVMap")
    # Create/replace UV1 'VAT_Rig'
    if "VAT_Rig" in mesh.uv_layers:
        vat_uv = mesh.uv_layers["VAT_Rig"]
    else:
        vat_uv = mesh.uv_layers.new(name="VAT_Rig")

    # Anchor height: z=0 is seat pan (seated) or feet (standing); crown is ~92..95 (seated) or ~174..186 (standing).
    z_span = max(z_crown, 45.0)
    lp = verts[loop_vi]
    height_norm = np.clip(lp[:, 2] / (1.4 * z_span), 0.0, 1.0)
    # Pre-invert V so Unreal's FBX V-flip yields (RigUV.y - 0.5)*2 == clamp(local.x / 35, -1, 1).
    side_v = 0.5 - 0.5 * np.clip(lp[:, 0] / 35.0, -1.0, 1.0)
    uv1 = np.stack([height_norm, side_v], axis=1).astype(np.float32)
    vat_uv.data.foreach_set("uv", uv1.reshape(-1))

    # Update Col.a = head/neck isolation mask while preserving R=AO, G=arm weight, B=torso/head bob weight.
    if mesh.color_attributes:
        ca = mesh.color_attributes[0]
        raw = np.empty(len(ca.data) * 4, dtype=np.float32)
        ca.data.foreach_get("color", raw)
        col = raw.reshape(-1, 4)
        if ca.domain == "CORNER":
            arm_w = col[:, 1]
            bob_w = col[:, 2]
            head_z = smoothstep(z_crown - 28.0, z_crown - 15.0, lp[:, 2])
            non_arm = 1.0 - smoothstep(0.15, 0.45, arm_w)
            center = 1.0 - smoothstep(13.0, 20.0, np.abs(lp[:, 0]))
            col[:, 3] = np.clip(head_z * non_arm * center * smoothstep(0.35, 0.75, bob_w), 0.0, 1.0)
        else:
            arm_w = col[:, 1]
            bob_w = col[:, 2]
            head_z = smoothstep(z_crown - 28.0, z_crown - 15.0, verts[:, 2])
            non_arm = 1.0 - smoothstep(0.15, 0.45, arm_w)
            center = 1.0 - smoothstep(13.0, 20.0, np.abs(verts[:, 0]))
            col[:, 3] = np.clip(head_z * non_arm * center * smoothstep(0.35, 0.75, bob_w), 0.0, 1.0)
        ca.data.foreach_set("color", col.reshape(-1))


def build_spectator_lods(out_dir):
    """Build 3-LOD VAT FBXs for all 8 representative spectators."""
    records = []
    mesh_out = out_dir / "Meshes"
    mesh_out.mkdir(parents=True, exist_ok=True)

    for entry in VAT_CATALOGUE:
        src_fbx = CROWD_MESH_SRC / f"{entry['source']}.fbx"
        if not src_fbx.exists():
            raise FileNotFoundError(f"Source spectator FBX missing: {src_fbx}")

        reset_scene()
        bpy.ops.import_scene.fbx(filepath=str(src_fbx))
        meshes = [o for o in bpy.data.objects if o.type == "MESH"]
        if not meshes:
            raise RuntimeError(f"No mesh imported from {src_fbx}")
        src_obj = meshes[0]
        src_obj.name = entry["name"]
        src_obj.data.calc_loop_triangles()
        orig_tris = len(src_obj.data.loop_triangles)
        coords = np.array([v.co[:] for v in src_obj.data.vertices], dtype=np.float64)
        size = coords.max(axis=0) - coords.min(axis=0)
        height_cm = float(coords[:, 2].max())
        z_crown = compute_crown_height(src_obj.data, entry["seated"])

        lod_tris = []
        lod_files = []
        for lod_idx, target_tris in enumerate(LOD_TARGETS):
            dup = src_obj.copy()
            dup.data = src_obj.data.copy()
            dup.name = f"{entry['name']}_LOD{lod_idx}"
            bpy.context.scene.collection.objects.link(dup)
            bpy.context.view_layer.objects.active = dup
            dup.select_set(True)

            ratio = min(1.0, max(0.05, float(target_tris) / max(orig_tris, 1)))
            if ratio < 0.995:
                mod = dup.modifiers.new("VAT_Decimate", "DECIMATE")
                mod.decimate_type = "COLLAPSE"
                mod.ratio = ratio
                mod.use_collapse_triangulate = True
                bpy.ops.object.modifier_apply(modifier=mod.name)

            bake_vat_attributes(dup.data, z_crown, entry["seated"])
            dup.data.calc_loop_triangles()
            tris = len(dup.data.loop_triangles)
            lod_tris.append(tris)

            fbx_name = f"{entry['name']}_LOD{lod_idx}.fbx"
            export_fbx(dup, mesh_out / fbx_name)
            lod_files.append(f"Meshes/{fbx_name}")

            mesh_data = dup.data
            bpy.data.objects.remove(dup)
            bpy.data.meshes.remove(mesh_data)

        rec = dict(
            name=entry["name"],
            source=entry["source"],
            body=entry["body"],
            pose=entry["pose"],
            kind=entry["kind"],
            seated=entry["seated"],
            weight=entry["weight"],
            triangles=lod_tris[0],
            lod_triangles=lod_tris,
            lod_screen_sizes=LOD_SCREEN_SIZES,
            lod_files=lod_files,
            height_cm=round(height_cm, 1),
            crown_cm=round(z_crown, 1),
            size_cm=[round(float(x), 1) for x in size],
            skin_range=entry["skin_range"],
            hair_range=entry["hair_range"],
            county_share=entry["county_share"],
            material_instance=entry["material_instance"],
        )
        records.append(rec)
        print(
            f"VAT mesh {entry['name']}: LOD0={lod_tris[0]} LOD1={lod_tris[1]} LOD2={lod_tris[2]} "
            f"(crown={z_crown:.1f} cm)",
            flush=True,
        )
    return records


# --- Sideline prop geometry helpers (centimetres, Blender axes: -Y forward -> UE +Y, +Z up) ---

def _make_mesh_object(name, verts, faces, uvs=None, colors=None, smooth=True):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([tuple(v) for v in verts], [], [tuple(f) for f in faces])
    mesh.update()
    for poly in mesh.polygons:
        poly.use_smooth = smooth
    uv_layer = mesh.uv_layers.new(name="UVMap")
    if uvs is not None:
        uv_layer.data.foreach_set("uv", np.asarray(uvs, dtype=np.float32).reshape(-1))
    if colors is not None:
        ca = mesh.color_attributes.new("Col", "FLOAT_COLOR", "POINT")
        ca.data.foreach_set("color", np.asarray(colors, dtype=np.float32).reshape(-1))
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def _add_cylinder(verts, faces, colors, p0, p1, r0, r1, sides, color):
    p0 = np.asarray(p0, dtype=np.float64)
    p1 = np.asarray(p1, dtype=np.float64)
    axis = p1 - p0
    length = np.linalg.norm(axis)
    if length < 1e-6:
        return
    z_dir = axis / length
    ref = np.array([1.0, 0.0, 0.0]) if abs(z_dir[2]) > 0.9 else np.array([0.0, 0.0, 1.0])
    x_dir = np.cross(z_dir, ref)
    x_dir /= np.linalg.norm(x_dir)
    y_dir = np.cross(z_dir, x_dir)

    base = len(verts)
    for k in range(sides):
        ang = 2.0 * math.pi * k / sides
        c, s = math.cos(ang), math.sin(ang)
        verts.append(p0 + (x_dir * c + y_dir * s) * r0)
        colors.append(color)
    for k in range(sides):
        ang = 2.0 * math.pi * k / sides
        c, s = math.cos(ang), math.sin(ang)
        verts.append(p1 + (x_dir * c + y_dir * s) * r1)
        colors.append(color)
    c0 = len(verts)
    verts.append(p0)
    colors.append(color)
    c1 = len(verts)
    verts.append(p1)
    colors.append(color)

    for k in range(sides):
        nxt = (k + 1) % sides
        faces.append((base + k, base + nxt, base + sides + nxt, base + sides + k))
        faces.append((c0, base + nxt, base + k))
        faces.append((c1, base + sides + k, base + sides + nxt))


def _add_box(verts, faces, colors, center, half_size, color):
    cx, cy, cz = center
    hx, hy, hz = half_size
    base = len(verts)
    corners = [
        (cx - hx, cy - hy, cz - hz),
        (cx + hx, cy - hy, cz - hz),
        (cx + hx, cy + hy, cz - hz),
        (cx - hx, cy + hy, cz - hz),
        (cx - hx, cy - hy, cz + hz),
        (cx + hx, cy - hy, cz + hz),
        (cx + hx, cy + hy, cz + hz),
        (cx - hx, cy + hy, cz + hz),
    ]
    for pt in corners:
        verts.append(np.array(pt, dtype=np.float64))
        colors.append(color)
    quads = [
        (0, 3, 2, 1),
        (4, 5, 6, 7),
        (0, 1, 5, 4),
        (2, 3, 7, 6),
        (1, 2, 6, 5),
        (3, 0, 4, 7),
    ]
    for q in quads:
        faces.append(tuple(base + i for i in q))


def build_sideline_props(out_dir):
    """Build clean sideline prop FBXs: umpire flag pole, cloth flag, broadcast tripod & camera head."""
    mesh_out = out_dir / "Meshes"
    mesh_out.mkdir(parents=True, exist_ok=True)

    # 1. SM_Sideline_FlagPole: 108 cm wooden/white pole pivoted at hand grip (z = 0), extending to z = +96 cm.
    reset_scene()
    verts, faces, colors = [], [], []
    # Black rubber grip (-12..+12 cm)
    _add_cylinder(verts, faces, colors, (0, 0, -12), (0, 0, 12), 1.45, 1.40, 12, (0.10, 0.11, 0.12, 1.0))
    # Turned ash/painted white pole (+12..+94 cm)
    _add_cylinder(verts, faces, colors, (0, 0, 12), (0, 0, 94), 1.25, 0.95, 12, (0.86, 0.84, 0.78, 1.0))
    # Finial ball cap (+94..+98 cm)
    _add_cylinder(verts, faces, colors, (0, 0, 94), (0, 0, 97.5), 1.40, 0.55, 12, (0.85, 0.72, 0.25, 1.0))
    pole = _make_mesh_object("SM_Sideline_FlagPole", verts, faces, colors=colors, smooth=True)
    export_fbx(pole, mesh_out / "SM_Sideline_FlagPole.fbx")

    # 2. SM_Sideline_FlagCloth: 48 x 36 cm cloth grid attached along pole z=[58..94], extending along +X.
    # UV0.x = 0 at pole edge, 1 at trailing edge (drives cloth ripple shader).
    reset_scene()
    nu, nv = 14, 8
    verts, faces, loop_uvs = [], [], []
    for iu in range(nu):
        u = iu / (nu - 1)
        x = 1.1 + u * 48.0
        # Slight natural cloth sag/wave baked into rest silhouette
        y = 1.6 * u * math.sin(u * 4.5)
        for iv in range(nv):
            v = iv / (nv - 1)
            z = 93.5 - v * 35.5 - 2.0 * u * u
            verts.append((x, y, z))
    for iu in range(nu - 1):
        for iv in range(nv - 1):
            a = iu * nv + iv
            b = (iu + 1) * nv + iv
            c = (iu + 1) * nv + (iv + 1)
            d = iu * nv + (iv + 1)
            faces.append((a, b, c, d))
            u0, u1 = iu / (nu - 1), (iu + 1) / (nu - 1)
            v0, v1 = iv / (nv - 1), (iv + 1) / (nv - 1)
            loop_uvs.extend([(u0, 1.0 - v0), (u1, 1.0 - v0), (u1, 1.0 - v1), (u0, 1.0 - v1)])
    cloth = _make_mesh_object("SM_Sideline_FlagCloth", verts, faces, uvs=loop_uvs, smooth=True)
    export_fbx(cloth, mesh_out / "SM_Sideline_FlagCloth.fbx")

    # 3. SM_Sideline_Tripod: grounded 3-leg broadcast tripod (z = 0..136 cm).
    reset_scene()
    verts, faces, colors = [], [], []
    leg_col = (0.14, 0.15, 0.17, 1.0)
    chrome_col = (0.58, 0.60, 0.63, 1.0)
    # 3 splayed twin-tube broadcast legs
    for k in range(3):
        ang = math.radians(k * 120.0 + 30.0)
        fx, fy = 42.0 * math.cos(ang), 42.0 * math.sin(ang)
        tx, ty = 9.0 * math.cos(ang), 9.0 * math.sin(ang)
        sx, sy = 27.0 * math.cos(ang), 27.0 * math.sin(ang)
        perp_x, perp_y = -math.sin(ang) * 2.2, math.cos(ang) * 2.2
        _add_cylinder(verts, faces, colors, (fx + perp_x, fy + perp_y, 0), (tx + perp_x, ty + perp_y, 130), 1.4, 1.4, 8, leg_col)
        _add_cylinder(verts, faces, colors, (fx - perp_x, fy - perp_y, 0), (tx - perp_x, ty - perp_y, 130), 1.4, 1.4, 8, leg_col)
        _add_cylinder(verts, faces, colors, (0, 0, 44), (sx, sy, 46), 1.1, 1.1, 8, leg_col)
    # Center column & fluid-head mounting bowl
    _add_cylinder(verts, faces, colors, (0, 0, 124), (0, 0, 136), 9.5, 8.0, 16, leg_col)
    _add_cylinder(verts, faces, colors, (0, 0, 136), (0, 0, 140), 6.2, 6.2, 16, chrome_col)
    tripod = _make_mesh_object("SM_Sideline_Tripod", verts, faces, colors=colors, smooth=False)
    export_fbx(tripod, mesh_out / "SM_Sideline_Tripod.fbx")

    # 4. SM_Sideline_BroadcastCamera: telephoto broadcast box camera head, pivoted at gimbal (0,0,0), pointing +X.
    reset_scene()
    verts, faces, colors = [], [], []
    body_col = (0.12, 0.13, 0.15, 1.0)
    lens_col = (0.20, 0.22, 0.25, 1.0)
    glass_col = (0.04, 0.08, 0.14, 1.0)
    accent_col = (0.78, 0.16, 0.12, 1.0)
    metal_col = (0.55, 0.57, 0.60, 1.0)
    # Fluid pan/tilt head cradle
    _add_box(verts, faces, colors, (0, 0, 4.5), (10, 8, 4.5), body_col)
    # Main broadcast camera body
    _add_box(verts, faces, colors, (-4, 0, 18), (22, 12, 11), body_col)
    # Long telephoto box lens extending toward +X
    _add_box(verts, faces, colors, (29, 0, 18), (15, 9.5, 9.0), lens_col)
    _add_cylinder(verts, faces, colors, (43, 0, 18), (50, 0, 18), 7.2, 8.2, 16, body_col)
    # Matte box hood + dark front lens glass
    _add_box(verts, faces, colors, (52, 0, 18), (3.5, 11.5, 9.2), body_col)
    _add_box(verts, faces, colors, (49.5, 0, 18), (0.8, 8.2, 6.8), glass_col)
    # Top monitor / viewfinder + red on-air tally lamp
    _add_box(verts, faces, colors, (-14, 0, 34), (10, 9.5, 6.5), body_col)
    _add_box(verts, faces, colors, (4, 0, 31.5), (2.2, 3.0, 2.0), accent_col)
    # Twin operator pan handles extending back toward -X
    _add_cylinder(verts, faces, colors, (-8, 10, 10), (-36, 15, 6), 1.0, 1.3, 8, metal_col)
    _add_cylinder(verts, faces, colors, (-8, -10, 10), (-36, -15, 6), 1.0, 1.3, 8, metal_col)
    cam = _make_mesh_object("SM_Sideline_BroadcastCamera", verts, faces, colors=colors, smooth=False)
    export_fbx(cam, mesh_out / "SM_Sideline_BroadcastCamera.fbx")
    print("Sideline props exported: FlagPole, FlagCloth, Tripod, BroadcastCamera", flush=True)


def write_vat_palette(records, out_dir):
    doc = {
        "version": 1,
        "units": "cm",
        "mesh_forward_axis": "+Y in Unreal mesh space (Blender -Y); to face world yaw Y use instance yaw = Y - 90 degrees",
        "origin": "seated meshes: hips on the seat surface (z = 0); standing meshes: ground contact between the feet",
        "nanite": False,
        "lod_count": 3,
        "lod_screen_sizes": LOD_SCREEN_SIZES,
        "recommended_hism_settings": {
            "cast_shadow_lower_tier": False,
            "cast_shadow_upper_tiers": False,
            "affect_distance_field_lighting": False,
            "affect_dynamic_indirect_lighting": False,
            "wpo_disable_distance_cm": 12000,
            "cull_distance_start_cm": 22000,
            "cull_distance_end_cm": 32000,
        },
        "vat": {
            "motion_texture": "/Game/Ashfield/Crowd/VAT/Textures/T_CrowdVAT_Motion",
            "master_material": "/Game/Ashfield/Crowd/VAT/Materials/M_SpectatorVAT",
            "mesh_folder": "Crowd/VAT/Meshes",
            "frames": VAT_FRAMES,
            "rows": VAT_ROWS,
            "clips": {
                "seated_idle": {"row_start": 0, "rows": 4},
                "seated_clap": {"row_start": 4, "rows": 4},
                "standing_sway": {"row_start": 8, "rows": 4},
                "goal_wave": {"row_start": 12, "rows": 4},
            },
            "vertex_color_channels": {
                "R": "ambient_occlusion",
                "G": "arm_weight",
                "B": "torso_head_weight",
                "A": "head_isolation_mask",
            },
            "uv1_channels": {
                "U": "normalized_height_over_1_4_crown",
                "V": "signed_lateral_side_in_ue_space",
            },
        },
        "palette_texture": "/Game/Ashfield/Crowd/Textures/T_Spectator_Palette",
        "runtime_material_parameters": {
            "Excitement": "0 calm .. 1 score eruption / Mexican wave",
            "WaveOriginX": "World X (cm) of the scoring goal end (+7250 or -7250) to stagger section wave",
            "WaveElapsed": "Seconds since score (< 0 uses automatic rolling wave when Excitement > 0)",
            "MotionScale": "Global VAT displacement scale (default 1.0)",
            "IsStanding": "0.0 for seated meshes, 1.0 for standing terrace meshes (set per MI)",
        },
        "meshes": records,
    }
    text = json.dumps(doc, indent=1)
    (out_dir / "crowd_vat_palette.json").write_text(text, encoding="utf-8")
    VAT_PALETTE_DST.parent.mkdir(parents=True, exist_ok=True)
    VAT_PALETTE_DST.write_text(text, encoding="utf-8")
    print(f"Wrote {VAT_PALETTE_DST}", flush=True)


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", default=str(REPO / "Saved" / "Fleet" / "W1F_Crowd" / "Build"))
    args = parser.parse_args(argv)
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    build_motion_lut(out_dir / "Textures" / "T_CrowdVAT_Motion.png")
    print(f"Generated {out_dir / 'Textures' / 'T_CrowdVAT_Motion.png'} ({VAT_FRAMES}x{VAT_ROWS})", flush=True)
    records = build_spectator_lods(out_dir)
    build_sideline_props(out_dir)
    write_vat_palette(records, out_dir)
    print(f"Crowd VAT build complete: {len(records)} 3-LOD meshes + 4 sideline props -> {out_dir}", flush=True)


if __name__ == "__main__":
    main()
