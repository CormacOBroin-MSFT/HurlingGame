"""Build 6 distinct athletic hurler archetypes on the frozen 59-bone Ashfield skeleton (Blender 4.5.17).

Usage:
    blender --background --python-exit-code 1 -t 6 Art/AshfieldHurlerRig.blend --python Tools/BuildHurlerArchetypes.py -- --out Saved/Fleet/W1C

Produces:
    - <out>/FBX/SK_HurlerArchetype_01.fbx .. SK_HurlerArchetype_06.fbx (all bound to the exact 59-bone Armature)
    - <out>/archetypes_report.json (triangle counts, bounds, hurley verification, pose QA, slot checks)
    - <out>/archetypes_qa.png (side-by-side contact sheet: full-body front, 3/4, helmet close-up, helmetless face/hair close-up)
    - Content/Ashfield/Data/hurler_archetypes.json (runtime archetype manifest, when --write-manifest is passed)

Everything is deterministic and strictly preserves:
    - All 59 deform bones and rest-pose transforms (0 additions, 0 removals, 0 joint drift)
    - Exact 20 contract material slots in SK_AshfieldHurler order
    - UVMap (UV0 atlas + 0..1 Numbers decals) + UVTile (UV1 10 cm world-scale tiling)
    - Baked vertex colors (R=mud mask, G=grass stain mask, B=cavity AO, A=cloth flutter/Chaos weight)
    - Exact 91.8 cm hurley rest-mount (butt -22.0 cm, tip +69.8 cm, sweet spot +60.0 cm on hurley_grip_r)
"""

import argparse
import hashlib
import json
import math
import os
import sys
import time
from pathlib import Path

import bmesh
import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

sys.path.insert(0, str(Path(__file__).resolve().parent))
import HurlerCommon as common  # noqa: E402
import HurlerKitBody as body  # noqa: E402
import HurlerKitBoots as boots  # noqa: E402
import HurlerKitCore as K  # noqa: E402
import HurlerKitFace as face  # noqa: E402
import HurlerKitHead as head  # noqa: E402
import HurlerKitHurley as hurley  # noqa: E402
import HurlerKitMaterials as mats  # noqa: E402
import HurlerKitPoses as poses  # noqa: E402
import HurlerKitQA as qa  # noqa: E402
import HurlerKitShapes as S  # noqa: E402
import HurlerKitUV as U  # noqa: E402

REPO = Path(__file__).resolve().parent.parent
BASE_SHA256 = "8e761e6624b8f54536409135d1636da63b32486a90d4897f84e121d144f6fb4c"

# Exact 20-slot order matching Content/Ashfield/Hurler/SK_AshfieldHurler.uasset & UHurlAppearanceComponent::TintPlayer().
CONTRACT_SLOTS = (
    "SkinBody", "SkinHead", "Jersey", "Shorts", "Socks", "Numbers",
    "HurleyBand", "HurleyGrip", "Hurley", "Cage", "HelmetTrim", "Helmet",
    "BootSole", "Boots", "JerseyTrim", "Teeth", "Hair", "Brows", "Lashes", "Eyes",
)

ATLAS_OF_MATERIAL = {
    "SkinBody": "skin", "SkinHead": "skin",
    "Jersey": "kit", "JerseyTrim": "kit", "Shorts": "kit", "Socks": "kit",
    "Numbers": "numbers",
    "Boots": "gear", "BootSole": "gear", "Helmet": "gear", "HelmetTrim": "gear", "Cage": "gear",
    "Hurley": "gear", "HurleyGrip": "gear", "HurleyBand": "gear",
    "Eyes": "eyes", "Lashes": "face", "Brows": "face", "Hair": "hair", "Teeth": "teeth",
}

DENSITY = {
    "SkinHead": 2.0, "SkinBody": 1.0, "Eyes": 1.0, "Teeth": 1.0,
    "Jersey": 1.0, "JerseyTrim": 1.0, "Shorts": 1.0, "Socks": 1.0, "Numbers": 1.0,
    "Hurley": 1.2, "HurleyGrip": 1.2, "HurleyBand": 1.2, "Boots": 1.0, "BootSole": 0.8,
}

# 6 distinct athletic hurler archetypes.
ARCHETYPES = [
    {
        "index": 0,
        "id": "01",
        "asset_name": "SK_HurlerArchetype_01",
        "asset_path": "/Game/Ashfield/Hurler/Archetypes/SK_HurlerArchetype_01",
        "role_label": "Classic Athletic Midfielder",
        "build_tag": "athletic_midfielder",
        "build_scale": 1.00,
        "head_style": "classic_athletic",
        "hair_style": "short_textured_crop",
        "facial_hair": "none",
        "mh_recipe": dict(ethnicity=(1.0, 0.0), old=0.0, muscle=0.76, weight=0.40, ideal=0.75),
        "body_sculpt": dict(
            shoulder_w=1.55, chest_w=0.85, chest_d=0.65, waist_scale=0.97,
            neck_r=0.25, arm_r=0.45, forearm_r=0.42, thigh_r=0.45, calf_r=0.52,
        ),
        "face_sculpt": dict(
            jaw_w=0.25, chin_fwd=0.25, chin_w=0.15, cheek_out=0.25,
            brow_fwd=0.25, nose_w=0.0, nose_fwd=0.10, cheek_full=0.0,
        ),
        "cloth_phase": 0.3,
        "preview_skin": (0.54, 0.32, 0.23),
        "preview_hair": (0.04, 0.025, 0.016),
        "preview_helmet": (0.04, 0.14, 0.42),
        "preview_jersey": (0.025, 0.16, 0.34),
        "preview_trim": (0.86, 0.62, 0.08),
    },
    {
        "index": 1,
        "id": "02",
        "asset_name": "SK_HurlerArchetype_02",
        "asset_path": "/Game/Ashfield/Hurler/Archetypes/SK_HurlerArchetype_02",
        "role_label": "Stocky Powerful Full-Back",
        "build_tag": "stocky_fullback",
        "build_scale": 0.97,
        "head_style": "strong_square_jaw",
        "hair_style": "buzzcut",
        "facial_hair": "short_beard",
        "mh_recipe": dict(ethnicity=(1.0, 0.0), old=0.18, muscle=0.96, weight=0.76, ideal=0.30),
        "body_sculpt": dict(
            shoulder_w=2.45, chest_w=2.05, chest_d=1.65, waist_scale=1.10,
            neck_r=0.95, arm_r=0.95, forearm_r=0.68, thigh_r=1.45, calf_r=0.98,
        ),
        "face_sculpt": dict(
            jaw_w=1.25, chin_fwd=0.50, chin_w=0.90, cheek_out=0.35,
            brow_fwd=0.55, nose_w=0.35, nose_fwd=0.15, cheek_full=0.45,
        ),
        "cloth_phase": 1.4,
        "preview_skin": (0.58, 0.35, 0.26),
        "preview_hair": (0.025, 0.018, 0.014),
        "preview_helmet": (0.72, 0.07, 0.09),
        "preview_jersey": (0.025, 0.16, 0.34),
        "preview_trim": (0.86, 0.62, 0.08),
    },
    {
        "index": 2,
        "id": "03",
        "asset_name": "SK_HurlerArchetype_03",
        "asset_path": "/Game/Ashfield/Hurler/Archetypes/SK_HurlerArchetype_03",
        "role_label": "Lean Agile Corner-Forward",
        "build_tag": "lean_corner_forward",
        "build_scale": 0.99,
        "head_style": "sharp_cheekbones",
        "hair_style": "fuller_quiff",
        "facial_hair": "none",
        "mh_recipe": dict(ethnicity=(1.0, 0.0), old=0.0, muscle=0.58, weight=0.14, ideal=0.80),
        "body_sculpt": dict(
            shoulder_w=-0.75, chest_w=-0.95, chest_d=-0.65, waist_scale=0.89,
            neck_r=-0.28, arm_r=-0.42, forearm_r=-0.12, thigh_r=-0.85, calf_r=0.15,
        ),
        "face_sculpt": dict(
            jaw_w=-0.70, chin_fwd=0.35, chin_w=-0.55, cheek_out=0.62,
            brow_fwd=0.15, nose_w=-0.28, nose_fwd=0.38, cheek_full=-0.45,
        ),
        "cloth_phase": 2.5,
        "preview_skin": (0.60, 0.38, 0.28),
        "preview_hair": (0.18, 0.11, 0.05),
        "preview_helmet": (0.86, 0.87, 0.85),
        "preview_jersey": (0.025, 0.16, 0.34),
        "preview_trim": (0.86, 0.62, 0.08),
    },
    {
        "index": 3,
        "id": "04",
        "asset_name": "SK_HurlerArchetype_04",
        "asset_path": "/Game/Ashfield/Hurler/Archetypes/SK_HurlerArchetype_04",
        "role_label": "Tall Athletic Half-Back",
        "build_tag": "tall_halfback",
        "build_scale": 1.03,
        "head_style": "defined_brow_athletic",
        "hair_style": "wavy_crop",
        "facial_hair": "goatee_beard",
        "mh_recipe": dict(ethnicity=(0.30, 0.70), old=0.0, muscle=0.88, weight=0.30, ideal=0.85),
        "body_sculpt": dict(
            shoulder_w=2.10, chest_w=1.10, chest_d=0.85, waist_scale=0.92,
            neck_r=0.38, arm_r=0.58, forearm_r=0.45, thigh_r=0.65, calf_r=0.38,
        ),
        "face_sculpt": dict(
            jaw_w=0.45, chin_fwd=0.42, chin_w=0.22, cheek_out=0.58,
            brow_fwd=0.62, nose_w=0.32, nose_fwd=0.08, cheek_full=-0.10,
        ),
        "cloth_phase": 3.7,
        "preview_skin": (0.24, 0.13, 0.08),
        "preview_hair": (0.016, 0.012, 0.010),
        "preview_helmet": (0.86, 0.62, 0.06),
        "preview_jersey": (0.025, 0.16, 0.34),
        "preview_trim": (0.86, 0.62, 0.08),
    },
    {
        "index": 4,
        "id": "05",
        "asset_name": "SK_HurlerArchetype_05",
        "asset_path": "/Game/Ashfield/Hurler/Archetypes/SK_HurlerArchetype_05",
        "role_label": "Compact Energetic Wing-Forward",
        "build_tag": "compact_wing_forward",
        "build_scale": 0.96,
        "head_style": "youthful_rounded",
        "hair_style": "side_swept",
        "facial_hair": "none",
        "mh_recipe": dict(ethnicity=(1.0, 0.0), old=0.0, muscle=0.64, weight=0.32, ideal=0.55),
        "body_sculpt": dict(
            shoulder_w=-0.55, chest_w=-0.35, chest_d=-0.20, waist_scale=0.95,
            neck_r=-0.10, arm_r=0.22, forearm_r=0.55, thigh_r=0.25, calf_r=0.68,
        ),
        "face_sculpt": dict(
            jaw_w=-0.15, chin_fwd=-0.18, chin_w=-0.20, cheek_out=0.18,
            brow_fwd=-0.12, nose_w=-0.10, nose_fwd=-0.10, cheek_full=0.42,
        ),
        "cloth_phase": 4.9,
        "preview_skin": (0.56, 0.34, 0.25),
        "preview_hair": (0.28, 0.11, 0.04),
        "preview_helmet": (0.06, 0.36, 0.16),
        "preview_jersey": (0.025, 0.16, 0.34),
        "preview_trim": (0.86, 0.62, 0.08),
    },
    {
        "index": 5,
        "id": "06",
        "asset_name": "SK_HurlerArchetype_06",
        "asset_path": "/Game/Ashfield/Hurler/Archetypes/SK_HurlerArchetype_06",
        "role_label": "Veteran Goalkeeper / Centrefielder",
        "build_tag": "veteran_broad",
        "build_scale": 1.04,
        "head_style": "veteran_pronounced",
        "hair_style": "thick_close_crop",
        "facial_hair": "full_trimmed_beard",
        "mh_recipe": dict(ethnicity=(1.0, 0.0), old=0.45, muscle=0.90, weight=0.62, ideal=0.50),
        "body_sculpt": dict(
            shoulder_w=2.35, chest_w=1.85, chest_d=1.35, waist_scale=1.05,
            neck_r=0.72, arm_r=0.82, forearm_r=0.72, thigh_r=1.10, calf_r=0.80,
        ),
        "face_sculpt": dict(
            jaw_w=0.95, chin_fwd=0.58, chin_w=0.65, cheek_out=0.55,
            brow_fwd=0.72, nose_w=0.22, nose_fwd=0.28, cheek_full=0.15,
        ),
        "cloth_phase": 5.8,
        "preview_skin": (0.50, 0.29, 0.21),
        "preview_hair": (0.10, 0.08, 0.07),
        "preview_helmet": (0.07, 0.08, 0.10),
        "preview_jersey": (0.12, 0.42, 0.34),
        "preview_trim": (0.90, 0.72, 0.14),
    },
]


def log(msg):
    print(f"[archetypes] {msg}", flush=True)


def reset_rig(rig):
    if rig.animation_data:
        rig.animation_data.action = None
    for pb in rig.pose.bones:
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = (1, 0, 0, 0)
        pb.location = (0, 0, 0)
        pb.scale = (1, 1, 1)
    bpy.context.scene.frame_set(1)
    bpy.context.view_layer.update()


# --------------------------------------------------------------------------------------------------------------------
# 1. CC0 MakeHuman Target Loader + Joint-Locked Anatomical Shaping
# --------------------------------------------------------------------------------------------------------------------


def _macro_weights(slider):
    low = max(0.0, 1.0 - 2.0 * slider)
    high = max(0.0, 2.0 * slider - 1.0)
    return {"min": low, "average": 1.0 - low - high, "max": high}


class MakeHumanData:
    """Loads pinned CC0 MakeHuman base.obj + cached targets and computes joint-compensated deltas for body vertices."""

    def __init__(self, base_obj_path: Path, male_obj_path: Path, targets_dir: Path):
        data = base_obj_path.read_bytes()
        sha = hashlib.sha256(data).hexdigest()
        if sha != BASE_SHA256:
            raise RuntimeError(f"base.obj SHA-256 mismatch: {sha} != {BASE_SHA256}")
        self.targets_dir = targets_dir
        self._cache = {}
        self.base_verts, self.body_indices, self.joint_groups = self._parse_obj(base_obj_path)
        self.male_verts, _, _ = self._parse_obj(male_obj_path)
        self.male_cm, self.male_joints_cm = self._to_cm(self.male_verts)
        self.male_body_cm = self.male_cm[self.body_indices]

    @staticmethod
    def _parse_obj(path: Path):
        verts = []
        groups = {}
        cur = None
        with path.open(encoding="utf-8") as fh:
            for line in fh:
                parts = line.split()
                if not parts:
                    continue
                k = parts[0]
                if k == "v":
                    verts.append((float(parts[1]), float(parts[2]), float(parts[3])))
                elif k == "g":
                    cur = groups.setdefault(parts[1], [])
                elif k == "f" and cur is not None:
                    cur.append([int(item.split("/")[0]) - 1 for item in parts[1:]])
        body_used = sorted({vi for face in groups["body"] for vi in face})
        joints = {}
        for gname, faces in groups.items():
            if gname.startswith("joint-"):
                joints[gname[6:]] = sorted({vi for face in faces for vi in face})
        return np.array(verts, dtype=np.float64), np.array(body_used, dtype=np.int64), joints

    def _to_cm(self, raw_verts):
        body = raw_verts[self.body_indices]
        floor = body[:, 1].min()
        scale = common.HEIGHT_CM / (body[:, 1].max() - floor)
        cm = np.column_stack([raw_verts[:, 0] * scale, -raw_verts[:, 2] * scale, (raw_verts[:, 1] - floor) * scale])
        joints_cm = {name: cm[idxs].mean(axis=0) for name, idxs in self.joint_groups.items()}
        return cm, joints_cm

    def _read_target(self, filename):
        if filename not in self._cache:
            path = self.targets_dir / filename
            if not path.exists():
                self._cache[filename] = (np.zeros(0, dtype=np.int64), np.zeros((0, 3), dtype=np.float64))
            else:
                idxs, deltas = [], []
                with path.open(encoding="utf-8") as fh:
                    for line in fh:
                        p = line.split()
                        if len(p) == 4 and not line.startswith("#"):
                            idxs.append(int(p[0]))
                            deltas.append((float(p[1]), float(p[2]), float(p[3])))
                self._cache[filename] = (np.array(idxs, dtype=np.int64), np.array(deltas, dtype=np.float64))
        return self._cache[filename]

    def _plan(self, recipe):
        cauc, afr = recipe["ethnicity"]
        old = float(recipe["old"])
        young = 1.0 - old
        mw = _macro_weights(recipe["muscle"])
        ww = _macro_weights(recipe["weight"])
        ideal = _macro_weights(recipe["ideal"])["max"]
        plan = {}
        for eth, ew in (("caucasian", cauc), ("african", afr)):
            if ew > 1e-6:
                if young > 1e-6:
                    plan[f"{eth}-male-young.target"] = ew * young
                if old > 1e-6:
                    plan[f"{eth}-male-old.target"] = ew * old
        for age, aw in (("young", young), ("old", old)):
            if aw < 1e-6:
                continue
            for mk, mname in (("min", "minmuscle"), ("average", "averagemuscle"), ("max", "maxmuscle")):
                for wk, wname in (("min", "minweight"), ("average", "averageweight"), ("max", "maxweight")):
                    share = aw * mw[mk] * ww[wk]
                    if share > 1e-6:
                        plan[f"universal-male-{age}-{mname}-{wname}.target"] = share
                        if age == "young" and ideal > 1e-6:
                            ip = f"male-young-{mname}-{wname}-idealproportions.target"
                            if (self.targets_dir / ip).exists():
                                plan[ip] = share * ideal
        return plan

    def joint_compensated_delta(self, recipe, src):
        """Return (13380, 3) MakeHuman vertex offset in cm with bone-joint drift subtracted out."""
        verts = self.base_verts.copy()
        for fname, share in self._plan(recipe).items():
            idxs, d = self._read_target(fname)
            if len(idxs):
                verts[idxs] += d * share
        var_cm, var_joints = self._to_cm(verts)
        raw_delta = var_cm[self.body_indices] - self.male_body_cm

        # Map each skeleton bone to its primary MakeHuman joint helper for rigid drift subtraction.
        bone_joint_map = {
            "pelvis": "pelvis", "spine_01": "spine-3", "spine_02": "spine-2",
            "spine_03": "spine-1", "neck": "neck", "head": "head",
        }
        for side in ("l", "r"):
            bone_joint_map[f"clavicle_{side}"] = f"{side}-clavicle"
            bone_joint_map[f"upperarm_{side}"] = f"{side}-shoulder"
            bone_joint_map[f"lowerarm_{side}"] = f"{side}-elbow"
            bone_joint_map[f"hand_{side}"] = f"{side}-hand"
            bone_joint_map[f"thigh_{side}"] = f"{side}-upper-leg"
            bone_joint_map[f"calf_{side}"] = f"{side}-knee"
            bone_joint_map[f"foot_{side}"] = f"{side}-ankle"
            bone_joint_map[f"ball_{side}"] = f"{side}-foot-1"
            for fi, fname in enumerate(common.FINGERS, 1):
                for link in (1, 2, 3):
                    bone_joint_map[f"{fname}_{link:02}_{side}"] = f"{side}-finger-{fi}-{link}"

        bone_shift = np.zeros((K.BONE_COUNT, 3), dtype=np.float64)
        for bname, jname in bone_joint_map.items():
            if bname in K.BONE_INDEX and jname in var_joints and jname in self.male_joints_cm:
                bone_shift[K.BONE_INDEX[bname]] = var_joints[jname] - self.male_joints_cm[jname]

        # Subtract weighted joint drift so every joint pivot stays at 0.00 cm error.
        drift = src.W @ bone_shift
        return raw_delta - drift


def _gaussian(x, mu, sigma):
    return np.exp(-0.5 * ((x - mu) / max(sigma, 1e-6)) ** 2)


def _limb_radial_offset(co, head_pt, tail_pt, amount, mask=None):
    """Push vertices radially outward/inward around a bone segment without shifting the bone axis."""
    seg = tail_pt - head_pt
    seg_len2 = float(np.dot(seg, seg))
    t = np.clip(((co - head_pt) @ seg) / max(seg_len2, 1e-9), 0.0, 1.0)
    axis_pt = head_pt + t[:, None] * seg[None, :]
    rad = co - axis_pt
    rlen = np.linalg.norm(rad, axis=1, keepdims=True)
    rdir = rad / np.maximum(rlen, 1e-6)
    # Taper smoothly to zero at both joint ends (t=0 and t=1) so joint sockets remain untouched
    end_taper = np.sin(np.pi * t) ** 1.15
    w = end_taper if mask is None else end_taper * mask
    return rdir * (w * amount)[:, None]


def shape_athlete_body(base_src, mh_data: MakeHumanData, arch: dict):
    """Apply CC0 MakeHuman target delta + anatomical/facial sculpting while keeping all 59 joint pivots exact."""
    co = base_src.co.copy()
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    ax = np.abs(x)

    # 1) Joint-compensated MakeHuman target delta
    mh_delta = mh_data.joint_compensated_delta(arch["mh_recipe"], base_src)

    # Build strict safety lock mask (0 where geometry must stay locked to skeleton/sockets/eyes/floor)
    safety = np.ones(len(co), dtype=np.float64)
    # Lock feet & sole zone (z < 11 cm) so boot contact stays exact at z = 0.00 cm
    safety *= S.smoothstep(z, 9.5, 16.0)
    # Lock hands, wrists, fingers so ball_carry_l & hurley_grip_r stay exact
    hand_bones = [
        K.BONE_INDEX[b] for b in K.BONES
        if b.startswith(("hand_", "thumb_", "index_", "middle_", "ring_", "pinky_"))
    ]
    hand_w = base_src.W[:, hand_bones].sum(axis=1)
    safety *= 1.0 - S.smoothstep(hand_w, 0.08, 0.55)
    # Lock immediate eyeball sockets & mouth interior so eyeballs/eyelashes/teeth never clip
    for eye_bone in ("eye_l", "eye_r"):
        ec = base_src.head[eye_bone]
        ed = np.linalg.norm(co - ec[None, :], axis=1)
        safety *= S.smoothstep(ed, 2.35, 3.65)
    mouth_dist = np.sqrt((x / 3.0) ** 2 + ((y + 15.2) / 2.2) ** 2 + ((z - 163.5) / 1.45) ** 2)
    safety *= S.smoothstep(mouth_dist, 0.85, 1.45)
    # Keep top of head within clean helmet range (don't shift scalp vertically past +0.6 cm)
    crown_mask = S.smoothstep(z, 178.0, 181.8)
    mh_delta[:, 2] *= (1.0 - 0.75 * crown_mask)

    co = co + mh_delta * safety[:, None] * 0.88

    # 2) Targeted anatomical body sculpting (silhouette & muscle builds)
    bs = arch["body_sculpt"]
    codes = body.region_codes(base_src)
    torso_mask = (codes == 0).astype(np.float64)
    delta = np.zeros_like(co)

    # Shoulders / deltoids / upper lats width & bulk
    sh_w = _gaussian(z, 143.5, 7.5) * S.smoothstep(ax, 10.0, 22.0)
    delta[:, 0] += np.sign(x) * bs["shoulder_w"] * sh_w * 0.75
    delta[:, 2] += 0.35 * max(bs["shoulder_w"], 0.0) * _gaussian(z, 148.0, 5.0) * S.smoothstep(ax, 8.0, 20.0) * torso_mask

    # Chest / ribcage breadth & pectoral depth
    chest_z = _gaussian(z, 132.5, 9.5) * torso_mask * (1.0 - S.smoothstep(ax, 23.0, 29.0))
    delta[:, 0] += np.sign(x) * bs["chest_w"] * chest_z * S.smoothstep(ax, 3.0, 16.0)
    front_chest = S.smoothstep(-y, 5.0, 14.5) * _gaussian(z, 133.0, 8.0) * torso_mask
    back_chest = S.smoothstep(y, 1.0, 8.0) * _gaussian(z, 134.0, 9.0) * torso_mask
    delta[:, 1] -= bs["chest_d"] * front_chest
    delta[:, 1] += bs["chest_d"] * 0.55 * back_chest

    # Waist taper / core thickness
    waist_z = _gaussian(z, 109.0, 10.5) * torso_mask * (1.0 - S.smoothstep(ax, 22.0, 28.0))
    w_factor = bs["waist_scale"] - 1.0
    delta[:, 0] += x * w_factor * waist_z
    delta[:, 1] += (y + 3.0) * w_factor * 0.85 * waist_z

    # Neck thickness (between collar z=153 and jaw base z=163, excluding face front y < -8)
    neck_z = _gaussian(z, 157.5, 4.2) * S.smoothstep(y, -9.5, -5.5) * (1.0 - S.smoothstep(ax, 9.0, 13.0))
    neck_axis = np.array([0.0, -3.2])
    nrad = np.column_stack([x - neck_axis[0], y - neck_axis[1]])
    nlen = np.linalg.norm(nrad, axis=1, keepdims=True)
    ndir = nrad / np.maximum(nlen, 1e-6)
    delta[:, 0] += ndir[:, 0] * bs["neck_r"] * neck_z
    delta[:, 1] += ndir[:, 1] * bs["neck_r"] * neck_z

    # Upper arms, forearms, thighs, calves radial muscularity (preserving exact bone centerlines)
    for side, code in (("l", 1), ("r", 2)):
        arm_m = (codes == code).astype(np.float64)
        delta += _limb_radial_offset(co, base_src.head[f"upperarm_{side}"], base_src.tail[f"upperarm_{side}"],
                                     bs["arm_r"], mask=arm_m)
        delta += _limb_radial_offset(co, base_src.head[f"lowerarm_{side}"], base_src.tail[f"lowerarm_{side}"],
                                     bs["forearm_r"], mask=arm_m)
        leg_side = ((x > 2.0) if side == "l" else (x < -2.0)).astype(np.float64) * torso_mask
        delta += _limb_radial_offset(co, base_src.head[f"thigh_{side}"], base_src.tail[f"thigh_{side}"],
                                     bs["thigh_r"], mask=leg_side * S.smoothstep(z, 54.0, 62.0) * (1.0 - S.smoothstep(z, 93.0, 99.0)))
        delta += _limb_radial_offset(co, base_src.head[f"calf_{side}"], base_src.tail[f"calf_{side}"],
                                     bs["calf_r"], mask=leg_side * S.smoothstep(z, 14.0, 22.0) * (1.0 - S.smoothstep(z, 47.0, 53.0)))

    # 3) Targeted facial & cranial sculpting (makes close-up faces unmistakable!)
    fs = arch["face_sculpt"]
    head_front = S.smoothstep(-y, 7.0, 13.0) * S.smoothstep(z, 156.0, 159.0) * (1.0 - S.smoothstep(z, 177.0, 180.5))

    # Gonial jaw width (sides of lower jaw, z ~ 159..166, |x| ~ 3.5..7.5, y ~ -15..-7)
    jaw_side = _gaussian(z, 162.0, 3.0) * _gaussian(y, -11.5, 3.4) * S.smoothstep(ax, 2.5, 5.5) * (1.0 - S.smoothstep(ax, 7.2, 8.8))
    delta[:, 0] += np.sign(x) * fs["jaw_w"] * jaw_side
    delta[:, 2] -= 0.25 * max(fs["jaw_w"], 0.0) * jaw_side  # stronger/lower jaw angle

    # Chin prominence & squareness (z ~ 157.5..161.5, |x| < 3.8, y < -12)
    chin_m = _gaussian(z, 159.4, 1.9) * _gaussian(x, 0.0, 2.8) * S.smoothstep(-y, 11.5, 14.8)
    delta[:, 1] -= fs["chin_fwd"] * chin_m
    chin_sq = _gaussian(z, 159.5, 1.8) * _gaussian(ax, 2.3, 1.1) * S.smoothstep(-y, 12.0, 15.0)
    delta[:, 0] += np.sign(x) * fs["chin_w"] * 0.55 * chin_sq
    delta[:, 1] -= fs["chin_w"] * 0.30 * chin_sq

    # Zygomatic cheekbones (z ~ 167.5..170.5, |x| ~ 4.2..7.2, y ~ -16..-10)
    cheek_bone = _gaussian(z, 168.8, 1.8) * _gaussian(ax, 5.6, 1.4) * _gaussian(y, -13.2, 2.5)
    delta[:, 0] += np.sign(x) * fs["cheek_out"] * 0.72 * cheek_bone
    delta[:, 1] -= fs["cheek_out"] * 0.55 * cheek_bone

    # Lower cheek fullness / gauntness (buccal region z ~ 163.5..167.2, |x| ~ 3.8..6.8)
    buccal = _gaussian(z, 165.0, 2.1) * _gaussian(ax, 5.0, 1.4) * _gaussian(y, -13.4, 2.3)
    delta[:, 0] += np.sign(x) * fs["cheek_full"] * 0.75 * buccal
    delta[:, 1] -= fs["cheek_full"] * 0.45 * buccal

    # Supraorbital brow ridge (z ~ 173.2..175.0, |x| < 5.5, y < -13)
    brow_m = _gaussian(z, 173.8, 1.25) * (1.0 - S.smoothstep(ax, 3.8, 6.2)) * S.smoothstep(-y, 13.5, 15.8)
    delta[:, 1] -= fs["brow_fwd"] * brow_m

    # Nose bridge & tip (z ~ 166.0..171.2, |x| < 2.2, y < -15)
    nose_m = _gaussian(z, 167.8, 2.1) * _gaussian(x, 0.0, 1.7) * S.smoothstep(-y, 15.0, 17.0)
    delta[:, 0] += np.sign(x) * fs["nose_w"] * nose_m * S.smoothstep(ax, 0.3, 1.4)
    delta[:, 1] -= fs["nose_fwd"] * nose_m

    # Apply sculpted delta under safety mask
    co = co + delta * safety[:, None]

    # Very light volume-preserving Taubin polish on neck/shoulder/cheek seams only (zero loss of sculpted detail)
    edges = K.edges_of(base_src.polys)
    smooth_w = np.clip(0.18 * safety, 0.0, 0.18)
    co = K.taubin_smooth(co, edges, smooth_w, iterations=2, lam=0.35, mu=-0.37)

    # Guarantee exact floor contact z >= 0.0
    co[:, 2] = np.maximum(co[:, 2], 0.0)
    return base_src.with_coordinates(co)


# --------------------------------------------------------------------------------------------------------------------
# 2. Upgraded Sculpted Athletic Garments (Jersey, Shorts, Socks, Conformed Numbers)
# --------------------------------------------------------------------------------------------------------------------


def _compute_part_normals(part):
    tris, _ = K.triangulate(part.polys)
    return K.vertex_normals(part.co, tris)


def safe_thicken(part, thickness):
    """Thicken an open shell inward safely (thickness_clamp prevents Solidify miter spikes on sharp seams)."""
    obj = K.object_from_part(part, "thick_tmp", slot_order=sorted(set(part.material)))
    mod = obj.modifiers.new("Solid", "SOLIDIFY")
    mod.thickness = thickness
    mod.offset = -1.0
    mod.use_even_offset = True
    mod.thickness_clamp = 1.0
    mod.use_rim = True
    mod.nonmanifold_thickness_mode = "FIXED"
    bpy.context.view_layer.update()
    out = K.part_from_object(obj, part.name, world=False)
    K.remove_object(obj)
    # Clamp any residual stray solidify vertex back to the source surface bounding envelope + 1 cm
    lo = part.co.min(axis=0) - 1.0
    hi = part.co.max(axis=0) + 1.0
    out.co = np.clip(out.co, lo, hi)
    original = K.Surface(part.co, part.polys)
    centres = np.array([out.co[list(p)].mean(axis=0) for p in out.polys])
    distance = np.array([original.bvh.find_nearest(Vector(c))[3] for c in centres])
    out.face_layer = [0 if d < 0.4 * thickness else 1 for d in distance]
    return out


def build_sculpted_shorts(src, phase=0.0):
    """Athletic GAA shorts with elasticated gathered waistband, diagonal hip pleats, side-split curved hem & drawstring."""
    bm = body.new_bm(src)
    K.bisect(bm, (0, 0, body.SHORTS_HEM_Z), (0, 0, 1), keep="above")
    K.bisect(bm, (0, 0, body.SHORTS_WAIST_Z), (0, 0, 1), keep="below")
    arms = [f for f in bm.faces if f.material_index != 0]
    bmesh.ops.delete(bm, geom=arms, context="FACES")
    base = body.finish_bm(bm, src, "shorts", "Shorts", keep_component_from=(0, -8, 95))

    def gap(points, normals, info):
        z = info["z"]
        g = body.gap_profile(z, [(106, 1.40), (96, 1.85), (86, 2.25), (78, 2.25), (70, 2.45)])
        return g + 0.55 * body.S_smooth(z, 102.6, 104.4) + 0.25 * body.S_smooth(z, 72.0, 70.0)

    pins = [
        (np.array([0, 0, body.SHORTS_HEM_Z]), np.array([0, 0, 1.0])),
        (np.array([0, 0, body.SHORTS_WAIST_Z]), np.array([0, 0, 1.0])),
    ]
    fitted, _ = body.fit_shell(src, base, gap, iterations=20, alpha=0.5, pin=pins,
                               field=body.smooth_field(src, 90), min_clearance=0.55)
    fitted = body.free_from_legs(fitted)

    centres = np.array([fitted.co[list(p)].mean(axis=0) for p in fitted.polys])
    _, dy = body.nearest_axis_y(src, centres, ["pelvis", "thigh_l", "thigh_r"])
    classes = (centres[:, 0] > 0).astype(int) * 2 + (dy > 0).astype(int)
    unwrapped = U.pelt_unwrap(fitted, classes)
    sub = body.subdivide(unwrapped, 1)

    # Sculpt genuine cloth geometry onto the subdivided outer shorts BEFORE thickening:
    co = sub.co.copy()
    nrm = _compute_part_normals(sub)
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    ax = np.abs(x)
    theta = np.arctan2(x, -(y + 3.0))

    # 1) Elasticated waistband ribbing & vertical gather folds (z = 101.8..106.0)
    wb = body.S_smooth(z, 101.6, 102.8) * (1.0 - body.S_smooth(z, 105.6, 106.2))
    gather = 0.14 * np.sin(theta * 28.0 + phase) + 0.08 * np.cos(theta * 42.0 - phase * 0.7)
    wb_band = 0.16 * np.sin((z - 102.0) * math.pi * 1.4)
    disp = wb * (gather + wb_band + 0.12)

    # 2) Diagonal hip-to-crotch tension pleats + subtle leg ease ripples
    pleat_zone = body.S_smooth(z, 73.0, 80.0) * (1.0 - body.S_smooth(z, 98.0, 102.5))
    diag = (z - 88.0) * 0.58 - ax * 0.42
    pleat = 0.22 * np.sin(diag * 0.95 + phase) * np.exp(-((ax - 9.0) / 8.5) ** 2)
    hem_wave = 0.22 * np.sin(theta * 8.0 + phase * 1.3) * (1.0 - body.S_smooth(z, 72.0, 82.0))
    disp += pleat_zone * pleat + hem_wave

    # 3) Raised outer side-seam piping strip & stitched bottom hem welt
    side_seam = _gaussian(y + 2.5, 0.0, 1.1) * S.smoothstep(ax, 12.0, 16.5) * (1.0 - body.S_smooth(z, 102.0, 104.0))
    hem_welt = _gaussian(z, 71.2, 0.75)
    disp += 0.18 * side_seam + 0.14 * hem_welt

    # Keep all cloth displacements cleanly outside skin (>= 0.45 cm)
    co = co + nrm * disp[:, None]

    # 4) Athletic side-split curved scallop on the outer thigh hem
    outer_side = _gaussian(y + 2.5, 0.0, 3.0) * S.smoothstep(ax, 13.0, 18.0)
    hem_lift = (1.0 - body.S_smooth(z, 70.0, 76.5)) * outer_side * 2.2
    co[:, 2] += hem_lift

    # Re-enforce minimum clearance from real skin so folds never penetrate
    signed, qq = src.signed_gap(co)
    low = signed < 0.52
    if low.any():
        co[low] += qq["normal"][low] * (0.52 - signed[low])[:, None]

    sub.co = co
    shorts_surface = K.Surface(sub.co, sub.polys)
    shell = safe_thicken(sub, 0.13)
    return shell, shorts_surface


def tag_jersey_trim_clean(src, jersey):
    """Tag collar rib and sleeve cuffs as JerseyTrim without bleeding onto widened ribcage/armpit torso faces."""
    point, normal = body.neck_plane(0.0)
    cut_point, _ = body.neck_plane(-body.COLLAR_BAND)
    cut_d = float((cut_point - point) @ normal)
    verts = jersey.co
    vert_d = (verts - point) @ normal
    face_min = np.array([vert_d[list(p)].min() for p in jersey.polys])
    trim = face_min >= cut_d - 1e-3
    face_abs_x = np.array([abs(verts[list(p), 0].mean()) for p in jersey.polys])
    for side in ("l", "r"):
        p0, axis = body.arm_plane(src, side, body.SLEEVE_FRACTION)
        head_p, tail_p = src.head[f"upperarm_{side}"], src.tail[f"upperarm_{side}"]
        seg = tail_p - head_p
        t = np.clip(((verts - head_p) @ seg) / max(float(seg @ seg), 1e-9), 0.0, 1.0)
        radial = np.linalg.norm(verts - (head_p + t[:, None] * seg[None, :]), axis=1)
        da = (verts - p0) @ axis
        face_da = np.array([da[list(p)].min() for p in jersey.polys])
        face_radial = np.array([radial[list(p)].max() for p in jersey.polys])
        # Restrict sleeve cuff band strictly to the sleeve (|x| > 22 cm) so ribcage/armpit stays clean Jersey
        trim |= (face_da >= -body.CUFF_BAND - 1e-3) & (face_radial < 12.0) & (face_abs_x > 22.0)
    jersey.material = ["JerseyTrim" if flag else m for flag, m in zip(trim, jersey.material)]
    return jersey


def build_sculpted_jersey(src, under=(), phase=0.0):
    """Athletic GAA jersey with V-neck stitched collar rib, shoulder-to-chest V creases, waist-ease & hem ripples."""
    base = tag_jersey_trim_clean(src, body.build_jersey_base(src))
    pins = [(np.array([0, 0, body.HEM_CUT_Z]), np.array([0, 0, 1.0])), body.neck_plane(0.0)]
    for side in ("l", "r"):
        point, axis = body.arm_plane(src, side, body.SLEEVE_FRACTION)
        pins.append((point, axis))

    base_gap = body.jersey_gap_fn(src)

    def clean_jersey_gap(points, normals, info):
        g = base_gap(points, normals, info)
        # Gentle hem ease only; do NOT inflate armpit gap on pinned sleeve rings (causes downward ribcage slide)
        z = info["z"]
        hem_ease = 1.0 - S.smoothstep(z, 100.0, 114.0)
        return g + 0.35 * hem_ease

    # Smooth-field fitting without runaway downward pin-slide: fit freely, then clamp any pinned cuff vertex
    # within 3.6 cm of its original arm-cut ring so broad ribcages never trigger an inward cuff feedback loop.
    fitted, _ = body.fit_shell(src, base, clean_jersey_gap, iterations=18, alpha=0.50, pin=pins,
                               boundary_smooth=10, field=body.smooth_field(src, 70), min_clearance=0.60)
    delta = fitted.co - base.co
    dist = np.linalg.norm(delta, axis=1)
    arm_ring = (np.abs(base.co[:, 0]) > 20.0) & (base.co[:, 2] > 128.0) & (dist > 3.6)
    if arm_ring.any():
        fitted.co[arm_ring] = base.co[arm_ring] + delta[arm_ring] * (3.6 / dist[arm_ring])[:, None]
        signed_fix, q_fix = src.signed_gap(fitted.co[arm_ring])
        low_fix = signed_fix < 0.70
        if low_fix.any():
            idx_arm = np.nonzero(arm_ring)[0][low_fix]
            fitted.co[idx_arm] += q_fix["normal"][low_fix] * (0.70 - signed_fix[low_fix])[:, None]
    fitted = body.extend_skirt(src, fitted, body.HEM_CUT_Z, body.HEM_Z, clearance=4.4)
    fitted = body.free_from_legs(fitted)
    if under:
        above_waist = fitted.co[:, 2] > (body.SHORTS_WAIST_Z + 1.5)
        fitted.co = K.separate_layers(fitted.co, fitted.polys, under, 1.9, iterations=18,
                                      smooth_alpha=0.4, fixed=above_waist, reach=3)

    centres = np.array([fitted.co[list(p)].mean(axis=0) for p in fitted.polys])
    _, dy = body.nearest_axis_y(src, centres, ["pelvis", "spine_01", "spine_02", "spine_03", "neck", "upperarm_l", "upperarm_r"])
    trim = np.array([m == "JerseyTrim" for m in fitted.material])
    classes = (dy > 0).astype(int) + 2 * trim.astype(int)
    unwrapped = U.pelt_unwrap(fitted, classes)
    sub = body.subdivide(unwrapped, 1)

    # Sculpt physical jersey cloth creases, V-neck collar rib, sleeve cuff piping & hem drape BEFORE thickening
    co = sub.co.copy()
    nrm = _compute_part_normals(sub)
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    ax = np.abs(x)
    theta = np.arctan2(x, -(y + 3.0))

    # 1) Authentic GAA V-neck front collar shaping (smooth monotonic dip across z=142..156 so zero faces fold!)
    neck_p, neck_n = body.neck_plane(0.0)
    ndist = (co - neck_p) @ neck_n
    collar_falloff = body.S_smooth(ndist, -14.0, -0.5)
    v_shape = np.maximum(0.0, 1.0 - ax / 7.2) ** 1.45
    front_mask = S.smoothstep(-y, 2.0, 11.0)
    co[:, 2] -= 1.55 * v_shape * front_mask * collar_falloff

    # Raised stitched collar rib around the neckline
    ndist2 = (co - neck_p) @ neck_n
    collar_rib = _gaussian(ndist2, -1.1, 0.85) * (1.0 - S.smoothstep(ax, 12.5, 16.5))
    disp = 0.20 * collar_rib

    # 2) Subtle, realistic athletic cloth folds: diagonal shoulder-to-chest V tension creases radiating from armpits
    v_zone = body.S_smooth(z, 122.0, 129.0) * (1.0 - body.S_smooth(z, 143.0, 148.5)) * (1.0 - S.smoothstep(ax, 20.0, 26.0))
    v_coord = (z - 131.0) * 0.65 + ax * 0.58
    v_creases = (0.14 * np.sin(v_coord * 0.88 + phase) + 0.06 * np.sin(v_coord * 1.70 - phase * 0.5))
    armpit_amp = 0.20 + 0.90 * _gaussian(ax, 16.0, 4.5)
    disp += v_zone * v_creases * armpit_amp

    # 3) Natural waist-tuck ease & soft vertical drape ripples near untucked lower hem (z = 96..115 cm)
    hem_zone = (1.0 - body.S_smooth(z, 102.0, 115.0)) * (1.0 - S.smoothstep(ax, 23.0, 28.0))
    drape = (0.15 * np.sin(theta * 7.0 + phase) +
             0.09 * np.cos(theta * 11.0 - phase * 0.8 + (z - 96.0) * 0.10))
    disp += hem_zone * drape

    # 4) Stitched bottom hem welt + sleeve cuff welt
    hem_welt = _gaussian(z, body.HEM_Z + 0.8, 0.55)
    disp += 0.12 * hem_welt
    for side in ("l", "r"):
        p0, axis = body.arm_plane(src, side, body.SLEEVE_FRACTION)
        da = (co - p0) @ axis
        head_p, tail_p = src.head[f"upperarm_{side}"], src.tail[f"upperarm_{side}"]
        seg = tail_p - head_p
        t = np.clip(((co - head_p) @ seg) / max(float(seg @ seg), 1e-9), 0.0, 1.0)
        radial = np.linalg.norm(co - (head_p + t[:, None] * seg[None, :]), axis=1)
        cuff = _gaussian(da, -0.85, 0.55) * (radial < 13.5)
        sleeve_fold = _gaussian(da, -5.2, 2.8) * (radial < 13.5) * 0.10 * np.sin(da * 1.4 + phase)
        disp += 0.14 * cuff + sleeve_fold

    co = co + nrm * (disp + 0.08 * np.abs(disp))[:, None]

    # Re-enforce separation ONLY over the actual shorts z-range (z <= SHORTS_WAIST_Z + 1.0) so belly is NEVER pushed!
    if under:
        above_waist = co[:, 2] > (body.SHORTS_WAIST_Z + 1.0)
        co = K.separate_layers(co, sub.polys, under, 1.95, iterations=12, smooth_alpha=0.30, fixed=above_waist, reach=2)
    signed, qq = src.signed_gap(co)
    low = signed < 0.80
    if low.any():
        co[low] += qq["normal"][low] * (0.80 - signed[low])[:, None]

    sub.co = co
    return safe_thicken(sub, 0.13)


def build_sculpted_socks(src, phase=0.0):
    """Hooped GAA socks with pronounced shin-guard contour, ribbed top cuff welt & ankle creases."""
    bm = body.new_bm(src)
    K.bisect(bm, (0, 0, body.SOCK_BOTTOM_Z), (0, 0, 1), keep="above")
    K.bisect(bm, (0, 0, body.SOCK_TOP_Z), (0, 0, 1), keep="below")
    doomed = [f for f in bm.faces if f.material_index != 0 or abs(f.calc_center_median().x) < 4.0 or f.calc_center_median().z > 100]
    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    base = body.finish_bm(bm, src, "socks", "Socks")

    def gap(points, normals, info):
        z = info["z"]
        g = np.full(len(z), 0.38)
        front = np.clip(-normals[:, 1], 0, 1)
        # Pronounced contoured shin-guard silhouette over anterior tibia
        g += 0.72 * np.exp(-((z - 27.5) / 8.0) ** 2) * (front ** 1.3)
        # Fold-over ribbed top cuff welt
        g += 0.28 * body.S_smooth(z, 41.2, 44.2)
        return g

    pins = [
        (np.array([0, 0, body.SOCK_BOTTOM_Z]), np.array([0, 0, 1.0])),
        (np.array([0, 0, body.SOCK_TOP_Z]), np.array([0, 0, 1.0])),
    ]
    fitted, _ = body.fit_shell(src, base, gap, iterations=8, alpha=0.4, pin=pins)
    centres = np.array([fitted.co[list(p)].mean(axis=0) for p in fitted.polys])
    _, dy = body.nearest_axis_y(src, centres, ["calf_l", "calf_r"])
    classes = (centres[:, 0] > 0).astype(int) * 2 + (dy > 0).astype(int)
    unwrapped = U.pelt_unwrap(fitted, classes)
    sub = body.subdivide(unwrapped, 1)

    co = sub.co.copy()
    nrm = _compute_part_normals(sub)
    z = co[:, 2]
    # Subtle ribbed cuff band + realistic ankle bunching creases right above boot collar (z = 8.5..15)
    cuff_rib = 0.10 * np.sin((z - 41.5) * 4.2) * body.S_smooth(z, 41.0, 42.5)
    ankle_bunch = 0.18 * np.sin((z - 9.0) * 2.8 + phase) * _gaussian(z, 11.5, 2.4)
    co = co + nrm * (cuff_rib + ankle_bunch)[:, None]
    signed, qq = src.signed_gap(co)
    low = signed < 0.25
    if low.any():
        co[low] += qq["normal"][low] * (0.25 - signed[low])[:, None]
    sub.co = co
    return safe_thicken(sub, 0.11)


def build_conformed_numbers(src, jersey, shorts):
    """Digit decal patches (Numbers) conformed cleanly to the finalized sculpted outer jersey & shorts."""
    def bvh_of(part):
        tris, _ = K.triangulate(part.polys)
        return BVHTree.FromPolygons([tuple(v) for v in part.co], [tuple(t) for t in tris], all_triangles=True)

    jersey_bvh, shorts_bvh = bvh_of(jersey), bvh_of(shorts)
    patches = []

    # Dynamically find left-thigh front center X at z = 78 so shorts numbers center cleanly on every build!
    left_thigh_verts = shorts.co[(shorts.co[:, 0] > 4.0) & (np.abs(shorts.co[:, 2] - 78.0) < 3.0) & (shorts.co[:, 1] < -2.0)]
    shorts_cx = float(np.median(left_thigh_verts[:, 0])) if len(left_thigh_verts) else 14.2

    def patch(bvh, cloth, name, centre_x, centre_z, width, height, view_from, offset=0.14, gap=0.9, cell=0.8):
        digit_w = (width - gap) / 2.0
        nx, nz = max(3, round(digit_w / cell)), max(3, round(height / cell))
        sign = 1.0 if view_from < 0 else -1.0
        ray_y, ray_dir = (-95.0, 1.0) if view_from < 0 else (95.0, -1.0)
        for digit in (0, 1):
            x_start = centre_x + sign * (-width / 2.0 + digit * (digit_w + gap))
            grid, normals = [], []
            for j in range(nz + 1):
                row, nrow = [], []
                for i in range(nx + 1):
                    x = x_start + sign * (i / nx) * digit_w
                    z = centre_z - height / 2.0 + (j / nz) * height
                    hit = bvh.ray_cast(Vector((x, ray_y, z)), Vector((0.0, ray_dir, 0.0)))
                    if hit[0] is None:
                        near = bvh.find_nearest(Vector((x, -10.0 if view_from < 0 else 8.0, z)))
                        row.append(np.array(near[0]) + np.array(near[1]) * offset)
                        nrow.append(np.array(near[1]))
                    else:
                        row.append(np.array(hit[0]) + np.array(hit[1]) * offset)
                        nrow.append(np.array(hit[1]))
                grid.append(row)
                normals.append(nrow)
            co = np.array(grid).reshape(-1, 3)
            mean_normal = np.array(normals).reshape(-1, 3).mean(axis=0)
            stride = nx + 1
            polys, loop_uv = [], []
            for j in range(nz):
                for i in range(nx):
                    a, b, c, d = j * stride + i, j * stride + i + 1, (j + 1) * stride + i + 1, (j + 1) * stride + i
                    u0, u1 = i / nx, (i + 1) / nx
                    v0, v1 = j / nz, (j + 1) / nz
                    quad = [(u0 * 0.5 + 0.5 * digit, v0), (u1 * 0.5 + 0.5 * digit, v0),
                            (u1 * 0.5 + 0.5 * digit, v1), (u0 * 0.5 + 0.5 * digit, v1)]
                    f = (a, b, c, d)
                    n = np.cross(co[b] - co[a], co[d] - co[a])
                    if float(n @ mean_normal) < 0:
                        f = (a, d, c, b)
                        quad = [quad[0], quad[3], quad[2], quad[1]]
                    polys.append(f)
                    loop_uv.extend(quad)
            part = K.Part(name, co, polys, "Numbers", np.array(loop_uv), None, True)
            part.weights = K.transfer_weights(co, cloth)
            patches.append(part)

    patch(jersey_bvh, jersey, "number_back", 0.0, 129.0, 24.0, 21.0, +1, cell=0.9)
    patch(jersey_bvh, jersey, "number_front", -9.0, 134.5, 8.4, 7.0, -1, cell=0.75)
    patch(shorts_bvh, shorts, "number_shorts", shorts_cx, 78.0, 8.6, 8.2, -1, cell=0.8)
    return patches


# --------------------------------------------------------------------------------------------------------------------
# 3. Upgraded Laced & Studded Field Boots
# --------------------------------------------------------------------------------------------------------------------


def _build_upgraded_boot_extras(src, upper, upper_bvh):
    """Padded tongue, stitched eyestay strips, criss-cross X-laces, eyelets, bow, collar welt & heel counter."""
    parts = []
    # Find boot instep centre X dynamically from the fitted upper
    instep = upper.co[(upper.co[:, 1] > -15.5) & (upper.co[:, 1] < -5.0) & (upper.co[:, 2] > 3.0)]
    cx = float(np.median(instep[:, 0])) if len(instep) else 21.0

    # 1) Sculpted padded boot tongue curving up along the vamp under the laces
    ty_vals = np.linspace(-15.0, -4.8, 12)
    tx_offs = np.linspace(-2.5, 2.5, 7)
    tgrid = []
    for y in ty_vals:
        row = []
        frac = (y - ty_vals[0]) / max(ty_vals[-1] - ty_vals[0], 1e-6)
        w_scale = 0.72 + 0.35 * math.sin(frac * math.pi * 0.85)
        for ox in tx_offs:
            x = cx + ox * w_scale
            hit = upper_bvh.ray_cast(Vector((x, y, 40.0)), Vector((0, 0, -1)))
            if hit[0] is not None:
                dome = 0.42 * math.cos((ox / 2.6) * math.pi * 0.5)
                lift = 0.25 + dome + 0.55 * (frac ** 2.2)
                row.append(np.array([x, y, hit[0].z + lift]))
            else:
                row.append(np.array([x, y, 7.2 + 2.5 * frac]))
        tgrid.append(row)
    tgrid = np.array(tgrid)
    rows, cols = tgrid.shape[:2]
    tpolys = [(i * cols + j, i * cols + j + 1, (i + 1) * cols + j + 1, (i + 1) * cols + j)
              for i in range(rows - 1) for j in range(cols - 1)]
    tongue = K.Part("boot_tongue", tgrid.reshape(-1, 3), tpolys, "Boots", None, None, True)
    tongue = safe_thicken(tongue, 0.32)
    tongue = U.unwrap_part(tongue, "smart", angle=60.0)
    parts.append(tongue)

    # 2) Twin stitched eyestay lace-loop ridges flanking the tongue
    eye_left, eye_right = [], []
    for s, store in ((-1, eye_left), (1, eye_right)):
        pts = []
        for y in np.linspace(-14.6, -6.0, 14):
            x = cx + s * (2.6 + 0.35 * ((y + 14.6) / 8.6))
            hit = upper_bvh.ray_cast(Vector((x, y, 40.0)), Vector((0, 0, -1)))
            if hit[0] is not None:
                pts.append(np.array([x, y, hit[0].z + 0.32]))
        if len(pts) >= 4:
            pts = np.array(pts)
            parts.append(S.tube(pts, 0.36, 8, ellipse=(0.45, 1.15), up=(0, 0, 1), material="Boots", name="eyestay"))
            store.extend(pts)

    # 3) Criss-cross X-pattern athletic laces + eyelets (6 stations)
    stations = np.linspace(-14.0, -6.8, 6)
    eyelets = []
    for k, y in enumerate(stations):
        pair = []
        for s in (-1, 1):
            x = cx + s * (2.8 + 0.35 * (k / 5.0))
            hit = upper_bvh.ray_cast(Vector((x, y, 40.0)), Vector((0, 0, -1)))
            if hit[0] is not None:
                p = np.array([x, y, hit[0].z + 0.42])
                pair.append(p)
                parts.append(S.torus((p[0], p[1], p[2] - 0.06), (0, 0, 1), 0.34, 0.11, 10, 5, "Boots", "eyelet"))
        if len(pair) == 2:
            eyelets.append(pair)

    def lace_arc(p0, p1, z_extra=0.0):
        pts = []
        for t in np.linspace(0.0, 1.0, 9):
            p = (1.0 - t) * p0 + t * p1
            hit = upper_bvh.ray_cast(Vector((p[0], p[1], 40.0)), Vector((0, 0, -1)))
            z_surf = hit[0].z if hit[0] is not None else p[2] - 0.42
            arch = 0.58 + 0.34 * math.sin(t * math.pi) + z_extra
            pts.append((p[0], p[1], z_surf + arch))
        return S.tube(np.array(pts), 0.24, 6, ellipse=(0.48, 1.0), up=(0, 1, 0), material="Boots", name="lace")

    if eyelets:
        # Bottom straight bar across lowest eyelets
        parts.append(lace_arc(eyelets[0][0], eyelets[0][1], z_extra=0.02))
        for k in range(len(eyelets) - 1):
            parts.append(lace_arc(eyelets[k][0], eyelets[k + 1][1], z_extra=0.00))
            parts.append(lace_arc(eyelets[k][1], eyelets[k + 1][0], z_extra=0.14))

    # Double-loop athletic bow + knot at top eyelet station
    hit = upper_bvh.ray_cast(Vector((cx, -6.5, 40.0)), Vector((0, 0, -1)))
    if hit[0] is not None:
        c = np.array([cx, -6.5, hit[0].z + 0.92])
        for s in (-1, 1):
            loop = np.array([
                c, c + np.array([s * 1.1, -0.35, 0.95]), c + np.array([s * 2.3, 0.25, 0.42]),
                c + np.array([s * 1.4, 0.65, -0.10]), c,
            ])
            parts.append(S.tube(loop, 0.20, 6, ellipse=(0.50, 1.0), up=(0, 1, 0), material="Boots", name="bow"))
        parts.append(S.uv_sphere(c, 0.42, 6, 8, "Boots", "knot"))

    # 4) Raised sculpted heel-counter stabilizer rib hugging the rear heel cleanly
    hpts = []
    for ang_deg in np.linspace(-48.0, 48.0, 13):
        rad = math.radians(ang_deg)
        ray_dir = Vector((-math.sin(rad), -math.cos(rad), 0.0))
        origin = Vector((cx + 25.0 * math.sin(rad), -2.0 + 25.0 * math.cos(rad), 4.6))
        hit = upper_bvh.ray_cast(origin, ray_dir)
        if hit[0] is not None and hit[0].y > -4.0:
            hpts.append(np.array(hit[0]) + np.array(hit[1]) * 0.08)
    if len(hpts) >= 5:
        parts.append(S.tube(np.array(hpts), 0.24, 8, ellipse=(0.50, 1.15), up=(0, 0, 1), material="Boots", name="heel_counter"))

    # 5) Padded ankle collar rim welt
    rim, _ = boots.collar_rim(src, upper)
    parts.append(rim)
    return parts


def build_upgraded_boots(src):
    """Studded field boots with padded tongue, eyestay strips, X-laces, heel counter & 12-stud turf outsole."""
    last = boots.foot_last(src)
    base, proxy = boots.build_upper_base(src, last)
    fitted = boots.fit_upper(proxy, base)
    upper = body.unwrap_subdivide(fitted, 0, angle=66.0)
    upper.name = "boot_upper_l"
    sole, bottom, ring0 = boots.build_sole(src, upper)

    # Add moulded toe bumper ridge + extra forefoot traction studs on BootSole
    xs, ys = ring0[:, 0], ring0[:, 1]
    y_min = ys.min()
    toe_sel = ys < y_min + 4.5
    if toe_sel.sum() >= 5:
        tpts = ring0[toe_sel]
        order = np.argsort(tpts[:, 0])
        bumper = S.tube(tpts[order] + np.array([0.0, -0.25, 0.28]), 0.34, 6, material="BootSole", name="toe_bumper")
        bumper.weights = src.project(bumper.co)["weights"]
        sole = K.merge_parts([sole, bumper], "sole_l")
    # Extra central forefoot stud for authentic 12-stud GAA turf sole silhouette
    sel_mid = np.abs(ys - (y_min + 14.0)) < 1.5
    if sel_mid.any():
        cx_s = 0.5 * (xs[sel_mid].min() + xs[sel_mid].max())
        extra_stud = boots.stud_mesh(np.array([cx_s, y_min + 14.0, boots.SOLE_PLATE_Z]), 0.62)
        extra_stud.weights = src.project(extra_stud.co)["weights"]
        sole = K.merge_parts([sole, extra_stud], "sole_l")

    sole = U.unwrap_part(sole, "smart", angle=60.0)
    tris, _ = K.triangulate(upper.polys)
    bvh = BVHTree.FromPolygons([tuple(v) for v in upper.co], [tuple(t) for t in tris], all_triangles=True)
    extras = _build_upgraded_boot_extras(src, upper, bvh)
    for p in extras:
        S.assign_weights_from_source(p, src)
    left = K.merge_parts([upper, sole] + extras, "boot_l")
    right = S.mirror_part(left, "boot_r")
    return [left, right]


# --------------------------------------------------------------------------------------------------------------------
# 4. Authentic Mycro / Cooper GAA Helmet, Foam Ear-Cups, Y-Strap, Chin Cup & Multi-Bar Tapered Cage
# --------------------------------------------------------------------------------------------------------------------


def build_mycro_helmet(src):
    """Mycro/Cooper GAA helmet: sculpted aerodynamic crown ribs, front visor peak, rolled rubber brim trim & foam ear-cups."""
    fitted = head.fit_helmet(src)
    shell = head.cut_openings(body.subdivide(fitted, 1))

    # Sculpt subtle aerodynamic crown contour + iconic front visor peak lip on the outer shell surface
    co = shell.co.copy()
    nrm = _compute_part_normals(shell)
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    ax = np.abs(x)
    theta_abs = np.abs(head.azimuth(x, y))
    edge_z = head.helmet_edge_z(theta_abs)

    # Subtle moulded front visor peak lip flaring forward/outward above the brow bar
    visor = body.S_smooth(38.0 - theta_abs, 0.0, 22.0) * _gaussian(z - edge_z, 0.9, 1.4)
    # Aerodynamic central & flanking longitudinal crown ribs sculpted seamlessly into the ABS shell
    top_zone = body.S_smooth(z, 175.0, 178.0)
    rib_center = _gaussian(ax, 0.0, 1.15) * top_zone * (1.0 - S.smoothstep(-y, 14.5, 16.5))
    rib_flank = _gaussian(ax, 4.9, 0.95) * body.S_smooth(z, 174.0, 177.2) * (1.0 - S.smoothstep(-y, 13.0, 15.5))
    # Rear occipital flare & cheek-guard bevel contour
    rear_flange = body.S_smooth(theta_abs, 125.0, 155.0) * _gaussian(z - edge_z, 1.2, 1.6)
    shell_disp = 0.52 * rib_center + 0.38 * rib_flank + 0.42 * visor + 0.25 * rear_flange
    co = co + nrm * shell_disp[:, None]
    co[:, 1] -= 0.48 * visor  # push front brow peak cleanly forward over the cage clips
    shell.co = co

    outer, liner = head.solidify_split(shell, head.SHELL_THICKNESS + 0.08)

    # Build crisp raised ABS crown spine & twin flanking aerodynamic ribs (Helmet) via surface ray projection
    outer_bvh = head.surface_bvh(outer)
    rib_parts = []
    # Central crown spine rib running front-to-back along x = 0
    for rx, y0, y1, r_rad, h_scale in (
        (0.0, -14.8, 3.8, 0.62, 0.58),
        (5.1, -12.4, 2.2, 0.44, 0.52),
        (-5.1, -12.4, 2.2, 0.44, 0.52),
    ):
        ys = np.linspace(y0, y1, 24)
        pts, radii = [], []
        for k, yy in enumerate(ys):
            hit = outer_bvh.ray_cast(Vector((rx, yy, 210.0)), Vector((0.0, 0.0, -1.0)))
            if hit[0] is None:
                continue
            # Skip if ray drops through a vent slot (below dome z)
            if hit[0].z < 175.0:
                continue
            t = k / max(len(ys) - 1, 1)
            taper = math.sin(t * math.pi) ** 0.55
            p = np.array(hit[0]) + np.array(hit[1]) * (0.14 * taper)
            pts.append(p)
            radii.append(max(0.16, r_rad * (0.35 + 0.65 * taper)))
        if len(pts) >= 6:
            rib = S.tube(np.array(pts), np.array(radii), 8, ellipse=(h_scale, 1.15), up=(0, 0, 1),
                         material="Helmet", name="helmet_crown_rib")
            rib_parts.append(rib)

    if rib_parts:
        outer = K.merge_parts([outer] + rib_parts, "helmet")

    # Build bevelled rubber brim U-trim + contoured foam ear-cups (HelmetTrim)
    trim_parts = [liner]
    shell_loops = S.ordered_boundary_loops(shell.polys)
    if shell_loops:
        # Largest boundary loop = outer helmet brim perimeter
        brim_loop = max(shell_loops, key=len)
        brim_pts = shell.co[brim_loop].copy()
        # Smooth the perimeter loop gently for a crisp moulded rubber bead
        for _ in range(3):
            brim_pts = 0.5 * brim_pts + 0.25 * (np.roll(brim_pts, 1, axis=0) + np.roll(brim_pts, -1, axis=0))
        trim_parts.append(S.tube(brim_pts, 0.36, 8, closed=True, ellipse=(0.85, 1.15),
                                 material="HelmetTrim", name="helmet_brim_trim"))

        # Ear-hole rubber rim beads & thick contoured foam ear-cups
        ey, ez, hy, hz = head.EAR_HOLE
        for side in (1, -1):
            # Find the boundary loop corresponding to this ear hole
            ear_candidates = [
                lp for lp in shell_loops if lp is not brim_loop
                and (shell.co[lp][:, 0].mean() * side) > 6.5
                and abs(shell.co[lp][:, 2].mean() - ez) < 4.5
                and len(lp) >= 10
            ]
            if ear_candidates:
                eloop = max(ear_candidates, key=len)
                epts = shell.co[eloop].copy()
                for _ in range(4):
                    epts = 0.5 * epts + 0.25 * (np.roll(epts, 1, axis=0) + np.roll(epts, -1, axis=0))
                # Outer bevelled rubber ear-hole trim ring
                trim_parts.append(S.tube(epts, 0.30, 8, closed=True, material="HelmetTrim", name="ear_rim_trim"))
                # Thicker contoured inner foam ear-cup ring recessed slightly inside shell (padded comfort ring)
                centre = epts.mean(axis=0)
                inward = np.array([-side * 0.55, 0.0, 0.0])
                cup_pts = centre + (epts - centre) * 0.86 + inward
                trim_parts.append(S.tube(cup_pts, 0.58, 10, closed=True, ellipse=(0.95, 1.25),
                                         material="HelmetTrim", name="ear_foam_cup"))

    liner_merged = K.merge_parts(trim_parts, "helmet_liner")
    outer = U.unwrap_part(outer, method="smart", angle=66.0, margin=0.002)
    liner_merged = U.unwrap_part(liner_merged, method="smart", angle=66.0, margin=0.002)
    outer.weights = K.rigid_weights(len(outer.co), "head")
    liner_merged.weights = K.rigid_weights(len(liner_merged.co), "head")
    return outer, liner_merged, shell


def _combined_face_bvh(src, extra_parts):
    """BVH combining the sculpted athlete body and any beard/facial-hair geometry so cage & chin-cup always clear."""
    co_list = [src.co]
    tri_list = [src.tris]
    offset = len(src.co)
    for p in extra_parts:
        co_list.append(p.co)
        t, _ = K.triangulate(p.polys)
        tri_list.append(t + offset)
        offset += len(p.co)
    all_co = np.vstack(co_list)
    all_tris = np.vstack(tri_list)
    return BVHTree.FromPolygons([tuple(v) for v in all_co], [tuple(t) for t in all_tris], all_triangles=True)


def build_mycro_cage(src, helmet_bvh, face_bvh):
    """Refined multi-bar tapered stainless Mycro/Cooper GAA faceguard with wide eye port & forehead/cheek mounts."""
    thetas = np.arange(-92.0, 92.1, 2.0)
    zs = np.arange(156.5, 178.1, 0.75)

    def clearance(t, z):
        base = 2.65 - 0.55 * S.smoothstep(abs(t), 20.0, 90.0)
        return base + 0.85 * S.smoothstep(163.5, 157.5, z)

    # Compute cage envelope off the combined face + beard BVH
    raw = np.zeros((len(zs), len(thetas)))
    for i, z in enumerate(zs):
        for j, t in enumerate(thetas):
            r = head.ray_radius(face_bvh, t, z)
            raw[i, j] = r if r is not None else 0.0
    padded = np.pad(raw, ((2, 2), (4, 4)), mode="edge")
    dil = np.zeros_like(raw)
    for i in range(len(zs)):
        for j in range(len(thetas)):
            dil[i, j] = padded[i:i + 5, j:j + 9].max()
    kt = np.exp(-0.5 * (np.arange(-6, 7) / 3.0) ** 2); kt /= kt.sum()
    kz = np.exp(-0.5 * (np.arange(-4, 5) / 1.8) ** 2); kz /= kz.sum()
    sm = np.apply_along_axis(lambda r: np.convolve(np.pad(r, 6, mode="edge"), kt, mode="valid"), 1, dil)
    sm = np.apply_along_axis(lambda c: np.convolve(np.pad(c, 4, mode="edge"), kz, mode="valid"), 0, sm)
    R = np.maximum(sm, raw) + np.array([[clearance(t, z) for t in thetas] for z in zs])

    def radius_at(t, z):
        i = np.clip((z - zs[0]) / (zs[1] - zs[0]), 0, len(zs) - 1.001)
        j = np.clip((t - thetas[0]) / (thetas[1] - thetas[0]), 0, len(thetas) - 1.001)
        i0, j0 = int(i), int(j)
        fi, fj = i - i0, j - j0
        return ((1 - fi) * ((1 - fj) * R[i0, j0] + fj * R[i0, j0 + 1]) +
                fi * ((1 - fj) * R[i0 + 1, j0] + fj * R[i0 + 1, j0 + 1]))

    parts = []
    # 1) Heavier outer perimeter frame bars (top brow bar + curved lower chin guard hoop)
    # Top brow arc (slightly thicker tapered bar)
    ts_top = np.arange(-80.0, 80.1, 2.0)
    top_pts = np.array([head.polar_point(t, 175.4 - 0.55 * S.smoothstep(abs(t), 52.0, 80.0), radius_at(t, 175.4)) for t in ts_top])
    top_rad = np.array([0.29 - 0.04 * (abs(t) / 80.0) for t in ts_top])
    parts.append(S.tube(top_pts, top_rad, 8, material="Cage", name="cage_brow_bar", uv_length_scale=0.1))

    # Wide-visibility GAA horizontal crossbars (upper eye port 172.9, lower eye port/nose 166.9, mouth 163.4)
    for z0, span, r_bar in ((172.9, 80.0, 0.23), (166.9, 80.0, 0.24), (163.4, 78.0, 0.23)):
        ts = np.arange(-span, span + 0.1, 2.0)
        pts = np.array([head.polar_point(t, z0, radius_at(t, z0)) for t in ts])
        parts.append(S.tube(pts, r_bar, 8, material="Cage", name="cage_arc", uv_length_scale=0.1))

    # Chin guard bottom hoop sweeping up gracefully to the cheek-flap mounting plates
    ts_chin = np.arange(-74.0, 74.1, 2.0)
    chin_pts = []
    for t in ts_chin:
        z = 160.1 + 4.4 * S.smoothstep(abs(t), 44.0, 74.0)
        chin_pts.append(head.polar_point(t, z, radius_at(t, z)))
    parts.append(S.tube(np.array(chin_pts), 0.28, 8, material="Cage", name="cage_chin_hoop", uv_length_scale=0.1))

    # 2) Multi-bar tapered vertical & diagonal struts (center nose bridge + twin eye/cheek struts + lower mouth struts)
    for t, r_mid in ((0.0, 0.26), (20.5, 0.23), (-20.5, 0.23)):
        zz = np.arange(160.1, 175.35, 0.75)
        pts = np.array([head.polar_point(t, z, radius_at(t, z)) for z in zz])
        rads = np.array([r_mid * (0.90 + 0.16 * math.sin((z - 160.1) / 15.2 * math.pi)) for z in zz])
        parts.append(S.tube(pts, rads, 8, material="Cage", name="cage_vertical", uv_length_scale=0.1))

    # Outer cheek diagonal reinforcement struts (iconic Mycro/Cooper lateral triangle bars)
    for side in (1, -1):
        diag_t = np.linspace(side * 46.0, side * 66.0, 12)
        diag_z = np.linspace(160.8, 172.9, 12)
        pts = np.array([head.polar_point(t, z, radius_at(t, z)) for t, z in zip(diag_t, diag_z)])
        parts.append(S.tube(pts, 0.22, 8, material="Cage", name="cage_diag", uv_length_scale=0.1))

        # Side perimeter rail & 3 stainless mounting bolts into helmet cheek flap
        rail_z = np.arange(164.2, 175.1, 0.75)
        rpts = np.array([head.polar_point(side * 80.0, z, radius_at(side * 80.0, z)) for z in rail_z])
        parts.append(S.tube(rpts, 0.28, 8, material="Cage", name="cage_rail", uv_length_scale=0.1))

        for z in (174.4, 168.4, 164.8):
            t = side * 83.5
            r_shell = head.ray_radius(helmet_bvh, t, z, start=2.0, far=60.0)
            if r_shell is None:
                continue
            centre = head.polar_point(t, z, r_shell + 0.16)
            axis = np.array([math.sin(math.radians(t)), -math.cos(math.radians(t)), 0.0])
            # Mounting clip washer + domed steel bolt head
            parts.append(S.tube(np.array([centre - axis * 0.08, centre + axis * 0.25]), 0.68, 10, material="HelmetTrim", name="mount_clip"))
            parts.append(S.tube(np.array([centre + axis * 0.20, centre + axis * 0.56]), 0.44, 10, material="Cage", name="bolt"))

    # Forehead moulded J-clips (HelmetTrim clip body + Cage stainless screw)
    for t in (-14.0, 14.0):
        r_sh = head.ray_radius(helmet_bvh, t, 176.0, start=2.0, far=60.0)
        if r_sh is not None:
            a = head.polar_point(t, 175.3, radius_at(t, 175.3))
            b = head.polar_point(t, 176.4, r_sh + 0.18)
            parts.append(S.tube(np.array([a, b]), 0.52, 8, ellipse=(0.9, 1.5), material="HelmetTrim", name="brow_jclip"))
            screw = b + np.array([math.sin(math.radians(t)), -math.cos(math.radians(t)), 0.0]) * 0.35
            parts.append(S.uv_sphere(screw, 0.32, 5, 8, "Cage", "brow_screw"))

    for p in parts:
        p.weights = K.rigid_weights(len(p.co), "head")
    return parts


def build_mycro_strap(src, helmet_bvh, face_bvh):
    """Y-split nylon chin straps, steel side clip fasteners, ergonomic moulded rubber chin cup & quick-release buckle."""
    parts = []

    def push_off(point, clearance):
        loc, nrm, _, _ = face_bvh.find_nearest(Vector(point))
        if loc is None:
            return point
        p_loc, p_nrm = np.array(loc), np.array(nrm)
        dist = float(np.dot(point - p_loc, p_nrm))
        if dist < clearance:
            return p_loc + p_nrm * clearance
        return point

    for side in (1, -1):
        # Main lower strap from cheek fastener to chin cup
        guide = np.array([
            [side * 8.6, -4.0, 163.8], [side * 8.2, -5.8, 160.2], [side * 6.8, -8.8, 157.8],
            [side * 4.5, -12.1, 157.1], [side * 2.3, -14.7, 157.5],
        ])
        t = np.linspace(0, 1, 24)
        dense = np.array([np.interp(t, np.linspace(0, 1, len(guide)), guide[:, k]) for k in range(3)]).T
        dense = np.array([push_off(p, 0.78) for p in dense])
        for _ in range(10):
            dense[1:-1] = 0.5 * dense[1:-1] + 0.25 * (dense[:-2] + dense[2:])
            dense = np.array([push_off(p, 0.72) for p in dense])
        parts.append(S.tube(dense, 0.58, 8, ellipse=(0.28, 1.05), up=(0, 0, 1), material="HelmetTrim", name="strap",
                            uv_length_scale=0.1))

        # Rear Y-branch nylon webbing running up behind the ear to the helmet shell anchor
        y_guide = np.array([
            dense[4], [side * 8.5, -3.2, 162.8], [side * 8.4, -0.8, 164.6],
        ])
        ty = np.linspace(0, 1, 10)
        y_pts = np.array([np.interp(ty, np.linspace(0, 1, len(y_guide)), y_guide[:, k]) for k in range(3)]).T
        y_pts = np.array([push_off(p, 0.65) for p in y_pts])
        parts.append(S.tube(y_pts, 0.46, 6, ellipse=(0.28, 1.0), up=(0, 0, 1), material="HelmetTrim", name="strap_y"))

        # Steel side clip fastener / D-ring at the Y-junction (Cage metallic slot)
        clip_c = dense[4] + np.array([side * 0.25, 0.0, 0.0])
        parts.append(S.torus(clip_c, (side, -0.25, 0.0), 0.68, 0.16, 12, 6, material="Cage", name="strap_clip"))

    # Ergonomic moulded rubber chin cup with contoured lip (clears sculpted chin & beard cleanly!)
    thetas = np.arange(-26.0, 26.1, 4.0)
    zs = np.arange(155.4, 160.8, 0.75)
    grid = []
    for iz, z in enumerate(zs):
        row = []
        edge_z = 1.0 if (iz == 0 or iz == len(zs) - 1) else 0.0
        for it, t_deg in enumerate(thetas):
            r = head.ray_radius(face_bvh, t_deg, z + 1.4, start=2.0)
            r_use = (r if r is not None else 17.0) + 0.68 + 0.35 * math.cos(math.radians(t_deg * 2.8))
            # Subtle raised perimeter lip on chin cup
            edge_t = 1.0 if (it == 0 or it == len(thetas) - 1) else 0.0
            r_use += 0.18 * max(edge_z, edge_t)
            row.append(head.polar_point(t_deg, z, r_use))
        grid.append(row)
    grid = np.array(grid)
    rows, cols = grid.shape[:2]
    polys = [(i * cols + j, i * cols + j + 1, (i + 1) * cols + j + 1, (i + 1) * cols + j)
             for i in range(rows - 1) for j in range(cols - 1)]
    cup = K.Part("chin_cup", grid.reshape(-1, 3), polys, "HelmetTrim", None, None, True)
    cup = safe_thicken(cup, 0.55)
    cup = U.unwrap_part(cup, "smart", angle=60.0)
    parts.append(cup)

    # Quick-release buckle + steel clasp pin on the left strap
    anchor = parts[0].co[len(parts[0].co) // 3]
    parts.append(S.tube(np.array([anchor + np.array([0.35, -0.25, 0.9]), anchor + np.array([0.35, 0.25, -0.9])]),
                        0.75, 4, ellipse=(0.52, 1.65), material="HelmetTrim", name="buckle", twist=math.radians(45)))
    parts.append(S.tube(np.array([anchor + np.array([0.65, -0.2, 0.35]), anchor + np.array([0.65, 0.2, -0.35])]),
                        0.28, 6, material="Cage", name="buckle_pin"))

    for p in parts:
        p.weights = K.rigid_weights(len(p.co), "head")
    return parts


# --------------------------------------------------------------------------------------------------------------------
# 5. Carved Ash Hurley with Overlapping Spiral Leather Grip & Bevelled Bas
# --------------------------------------------------------------------------------------------------------------------


def build_upgraded_hurley(src):
    """High-detail carved ash hurley preserving EXACT 91.8 cm rest-mount (-22.0 .. +69.8 cm on hurley_grip_r)."""
    sides = 32
    zs, data = hurley.interpolate_rings(spacing=0.95)
    a, b, shift, expo = data[:, 0], data[:, 1], data[:, 2], data[:, 3]
    ang = np.linspace(0, 2 * math.pi, sides, endpoint=False)
    co = []
    grip = zs <= hurley.GRIP_END_Z
    tape = np.where(grip, 0.18, 0.0)
    for i, z in enumerate(zs):
        e = expo[i]
        cx = np.sign(np.cos(ang)) * np.abs(np.cos(ang)) ** (2.0 / e)
        sy = np.sign(np.sin(ang)) * np.abs(np.sin(ang)) ** (2.0 / e)
        # Subtle carved bas bevel & slight heel ridge along the playing blade (z = 48..69.5)
        bas_t = float(S.smoothstep(z, 46.0, 56.0)) * (1.0 - float(S.smoothstep(z, 68.0, 69.8)))
        bevel = 1.0 - 0.07 * bas_t * (np.abs(np.cos(ang)) ** 4)
        # Subtle spiral relief built into the grip base itself
        spiral_bump = 0.05 * np.sin((z + 22.0) * (2.0 * math.pi / 2.15) + ang) if grip[i] else 0.0
        for k in range(sides):
            rx = (a[i] + tape[i] + (spiral_bump[k] if grip[i] else 0.0)) * bevel[k]
            ry = (b[i] + tape[i] + (spiral_bump[k] if grip[i] else 0.0)) * (1.0 - 0.05 * bas_t * (np.abs(np.sin(ang[k])) ** 6))
            co.append((shift[i] + rx * cx[k], ry * sy[k], z))
    co = np.array(co)
    n = len(zs)
    rings = co.reshape(n, sides, 3)
    seg = np.linalg.norm(np.roll(rings, -1, axis=1) - rings, axis=2)
    cum = np.concatenate([np.zeros((n, 1)), np.cumsum(seg, axis=1)], axis=1)
    perimeter = cum[:, -1]
    u_cm = cum - 0.5 * perimeter[:, None]

    polys, uv, mat_list = [], [], []
    for r in range(n - 1):
        zmid = 0.5 * (zs[r] + zs[r + 1])
        if zmid < hurley.GRIP_END_Z:
            material = "HurleyGrip"
        elif hurley.BAND[0] <= zmid <= hurley.BAND[1]:
            material = "HurleyBand"
        else:
            material = "Hurley"
        for s in range(sides):
            s2 = (s + 1) % sides
            polys.append((r * sides + s, r * sides + s2, (r + 1) * sides + s2, (r + 1) * sides + s))
            v0, v1 = zs[r] - hurley.BUTT_Z, zs[r + 1] - hurley.BUTT_Z
            uv.extend([(u_cm[r, s], v0), (u_cm[r, s + 1], v0), (u_cm[r + 1, s + 1], v1), (u_cm[r + 1, s], v1)])
            mat_list.append(material)

    # Butt cap and tip cap (preserving exact z = -22.0 and z = +69.8!)
    for end, ring, material in ((0, 0, "HurleyGrip"), (1, n - 1, "Hurley")):
        centre = len(co)
        co = np.vstack([co, [shift[ring], 0.0, zs[ring]]])
        radius = perimeter[ring] / (2.0 * math.pi)
        for s in range(sides):
            s2 = (s + 1) % sides
            tri = (centre, ring * sides + s2, ring * sides + s) if end == 0 else (centre, ring * sides + s, ring * sides + s2)
            polys.append(tri)
            a0, a1 = 2 * math.pi * s / sides, 2 * math.pi * (s + 1) / sides
            uv.extend([(0.0, 0.0), (radius * math.cos(a1), radius * math.sin(a1)), (radius * math.cos(a0), radius * math.sin(a0))])
            mat_list.append(material)

    body_part = K.Part("hurley", co, polys, mat_list, np.array(uv), None, True)
    extras = [body_part]

    # Sculpted overlapping spiral leather grip-tape helix (12 full turns from butt to GRIP_END_Z)
    turns = 12.0
    helix_pts = []
    n_helix = 192
    for i in range(n_helix):
        t = i / (n_helix - 1)
        z = -21.2 + (hurley.GRIP_END_Z - 0.35 - (-21.2)) * t
        idx = int(np.argmin(np.abs(zs - z)))
        th = 2.0 * math.pi * turns * t
        e = expo[idx]
        cx = math.copysign(abs(math.cos(th)) ** (2.0 / e), math.cos(th))
        sy = math.copysign(abs(math.sin(th)) ** (2.0 / e), math.sin(th))
        helix_pts.append((shift[idx] + (a[idx] + 0.24) * cx, (b[idx] + 0.24) * sy, z))
    extras.append(S.tube(np.array(helix_pts), 0.14, 6, ellipse=(0.62, 1.35), material="HurleyGrip", name="grip_spiral"))

    # Moulded rubber butt end-cap collar & finishing grip top tape ring
    for z_ring, r_off, rad in ((-21.6, 0.26, 0.18), (hurley.GRIP_END_Z, 0.30, 0.15)):
        idx = int(np.argmin(np.abs(zs - z_ring)))
        ring = [(shift[idx] + (a[idx] + r_off) * math.cos(t), (b[idx] + r_off) * math.sin(t), z_ring) for t in ang]
        extras.append(S.tube(np.array(ring), rad, 6, closed=True, material="HurleyGrip", name="grip_collar"))

    # Proud steel hurley band edge flanges + 4 domed stainless rivets (2 per playing face)
    for z_b in hurley.BAND:
        idx = int(np.argmin(np.abs(zs - z_b)))
        ring = [(shift[idx] + (a[idx] + 0.16) * math.cos(t), (b[idx] + 0.16) * math.sin(t), z_b) for t in ang]
        extras.append(S.tube(np.array(ring), 0.17, 6, closed=True, material="HurleyBand", name="band_ridge"))
    z_mid_b = 0.5 * (hurley.BAND[0] + hurley.BAND[1])
    idx_b = int(np.argmin(np.abs(zs - z_mid_b)))
    for dx in (-0.56, 0.56):
        for sy in (1, -1):
            c = np.array([shift[idx_b] + dx * a[idx_b], sy * (b[idx_b] + 0.18), z_mid_b])
            extras.append(S.uv_sphere(c, 0.27, 5, 8, "HurleyBand", "nail", scale=(1.0, 1.0, 0.62)))

    merged_h = hurley.merge_hurley(extras)
    # Verify exact local length before mounting!
    h_len = float(merged_h.co[:, 2].max() - merged_h.co[:, 2].min())
    if not (91.4 <= h_len <= 92.2):
        raise RuntimeError(f"Upgraded hurley length drifted to {h_len:.2f} cm (expected 91.8 cm)")
    return hurley.mount(merged_h, hurley.hurley_frame(src)), h_len


# --------------------------------------------------------------------------------------------------------------------
# 6. Diverse Sculpted Hair Styles, Facial Hair (Beards/Stubble) & Brows
# --------------------------------------------------------------------------------------------------------------------


def _clamp_inside_helmet(part, shell_bvh, min_gap=0.25):
    """Ensure NO hair vertex near or above the helmet brim ever pokes out through the helmet shell."""
    co = part.co.copy()
    for i, p in enumerate(co):
        th = abs(float(head.azimuth(p[0], p[1])))
        brim_z = float(head.helmet_edge_z(th))
        if p[2] < brim_z - 1.5:
            continue
        r_shell = head.ray_radius(shell_bvh, float(head.azimuth(p[0], p[1])), max(p[2], brim_z + 0.15), start=2.0, far=40.0)
        if r_shell is None:
            continue
        dx = p[0]
        dy = p[1] - head.HEAD_AXIS[1]
        r_now = math.hypot(dx, dy)
        max_r = r_shell - head.SHELL_THICKNESS - min_gap
        if r_now > max_r and r_now > 1e-6:
            scale = max_r / r_now
            co[i, 0] = dx * scale
            co[i, 1] = head.HEAD_AXIS[1] + dy * scale
    part.co = co
    return part


def _is_head_or_jaw(vert, deform, names):
    weights = vert[deform]
    top = max(weights.items(), key=lambda kv: kv[1])[0] if weights else None
    return names.get(top) in ("head", "neck", "jaw")


def build_archetype_hair(src, style: str, shell_bvh):
    """Build continuous, sculpted volumetric hair shells (zero separated forehead beads!) peeking naturally below helmet."""
    bm = body.new_bm(src)
    deform = bm.verts.layers.deform.active
    names = {g.index: g.name for g in src.obj.vertex_groups}

    # Style-specific hairline boundary (azimuth -> lowest Z) so forehead fringe, sideburns & nape vary organically!
    # Azimuth 0 = front forehead (-Y), 65 = temple/sideburn, 90 = above ear, 180 = back nape (+Y)
    hairlines = {
        "short_textured_crop": ([0, 35, 56, 68, 86, 118, 150, 180], [176.2, 175.4, 171.2, 166.8, 168.5, 163.8, 161.6, 161.0]),
        "buzzcut":             ([0, 35, 58, 70, 88, 120, 150, 180], [177.8, 176.8, 172.8, 168.8, 169.5, 165.4, 163.5, 163.0]),
        "fuller_quiff":        ([0, 35, 54, 66, 86, 116, 148, 180], [174.4, 174.0, 170.0, 166.2, 167.8, 161.8, 159.4, 158.8]),
        "wavy_crop":           ([0, 35, 56, 68, 86, 118, 148, 180], [175.4, 174.8, 170.8, 166.5, 168.2, 162.8, 160.4, 159.8]),
        "side_swept":          ([0, 35, 54, 66, 86, 116, 148, 180], [174.6, 174.2, 170.0, 166.0, 167.8, 162.0, 159.6, 159.0]),
        "thick_close_crop":    ([0, 35, 56, 68, 86, 118, 150, 180], [176.8, 176.4, 171.4, 165.2, 168.4, 163.4, 161.0, 160.5]),
    }
    th_tab, z_tab = hairlines[style]

    doomed = []
    for f in bm.faces:
        c = f.calc_center_median()
        az_signed = float(head.azimuth(c.x, c.y))
        theta = abs(az_signed)
        hz = float(np.interp(theta, th_tab, z_tab))
        # Asymmetric diagonal forehead sweep on side_swept!
        if style == "side_swept" and theta < 52.0:
            hz += -0.95 * (az_signed / 45.0)
        keep = c.z >= hz and c.z > 158.0 and sum(_is_head_or_jaw(v, deform, names) for v in f.verts) >= 2
        if keep and abs(c.x) > 6.3:
            dy, dz = (c.y + head.EAR_CENTRE[0]) / 3.9, (c.z - head.EAR_CENTRE[1]) / 5.0
            if dy * dy + dz * dz < 1.0:
                keep = False
        if not keep:
            doomed.append(f)
    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    base = body.finish_bm(bm, src, f"hair_{style}", "Hair", keep_component_from=(0, -5, 181.5))

    # Subdivide once so hair has high-resolution continuous sculpted volume, directional flow grooves & soft tapered rim!
    sub = body.subdivide(base, 1)
    co = sub.co.copy()
    q = src.project(co)
    nrm = q["normal"]
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    az_deg = head.azimuth(x, y)
    az_abs = np.abs(az_deg)

    # Smooth distance-from-hairline-edge taper so perimeter edges sit seamlessly flush on skin
    boundary = K.boundary_edges(sub.polys)
    is_b = np.zeros(len(co), dtype=bool)
    if len(boundary):
        is_b[boundary.ravel()] = True
    edges = K.edges_of(sub.polys)
    taper = np.where(is_b, 0.0, 1.0)
    for _ in range(5):
        taper = K.smooth_values(taper[:, None], edges, 1, 0.55, fixed=is_b)[:, 0]
    taper = np.clip(taper * 1.9, 0.0, 1.0)

    # Style-specific continuous volumetric sculpting (thickness + sculpted directional lock waves)
    front_zone = body.S_smooth(48.0 - az_abs, 0.0, 26.0) * body.S_smooth(z, 173.5, 176.8)
    nape_zone = body.S_smooth(az_abs, 118.0, 145.0) * (1.0 - body.S_smooth(z, 165.0, 171.0))

    if style == "buzzcut":
        thick = 0.16 + 0.12 * taper
        flow = np.zeros_like(co)
    elif style == "short_textured_crop":
        waves = 0.10 * np.sin(x * 2.2 + y * 1.1) * np.cos(z * 1.5)
        thick = 0.22 + (0.48 + 0.28 * front_zone + 0.16 * nape_zone + waves) * taper
        flow = np.column_stack([np.zeros_like(x), -0.35 * front_zone * taper, -0.30 * nape_zone * taper])
    elif style == "fuller_quiff":
        # Rich sculpted forward quiff crest + sweeping layered strand grooves + fuller nape curls
        grooves = 0.16 * np.sin(x * 1.65 - z * 0.55) + 0.09 * np.sin(x * 3.1 + y * 1.8)
        thick = 0.24 + (0.68 + 0.72 * front_zone + 0.58 * nape_zone + grooves) * taper
        flow = np.column_stack([
            0.35 * front_zone * taper,
            -0.88 * front_zone * taper + 0.55 * nape_zone * taper,
            -0.65 * front_zone * taper - 0.85 * nape_zone * taper,
        ])
    elif style == "wavy_crop":
        # Distinct tight athletic waves/coils across brow, temples & rounded nape
        coils = 0.16 * np.sin(x * 2.8 + y * 2.1) * np.sin(z * 2.4 - x * 0.8) + 0.10 * np.cos(x * 1.8 - y * 1.6)
        thick = 0.24 + (0.62 + 0.42 * front_zone + 0.45 * nape_zone + coils) * taper
        flow = np.column_stack([np.zeros_like(x), -0.45 * front_zone * taper + 0.35 * nape_zone * taper, -0.45 * nape_zone * taper])
    elif style == "side_swept":
        # Sweeping asymmetric diagonal locks flowing from right (-X) to left (+X) across forehead & nape!
        diag = x * 0.95 + z * 0.72
        sweep_grooves = 0.15 * np.sin(diag * 1.85) + 0.08 * np.cos(diag * 3.4 + y * 0.9)
        thick = 0.22 + (0.60 + 0.62 * front_zone + 0.48 * nape_zone + sweep_grooves) * taper
        flow = np.column_stack([
            0.85 * front_zone * taper + 0.45 * nape_zone * taper,
            -0.65 * front_zone * taper + 0.40 * nape_zone * taper,
            -0.50 * front_zone * taper - 0.70 * nape_zone * taper,
        ])
    else:  # thick_close_crop
        waves = 0.10 * np.cos(x * 2.0 - y * 1.6) * np.sin(z * 1.4)
        thick = 0.24 + (0.52 + 0.24 * front_zone + 0.36 * nape_zone + waves) * taper
        flow = np.column_stack([np.zeros_like(x), -0.25 * front_zone * taper + 0.30 * nape_zone * taper, -0.35 * nape_zone * taper])

    co = q["loc"] + nrm * np.maximum(thick, 0.10)[:, None] + flow
    sub.co = co
    sub.weights = K.rigid_weights(len(sub.co), "head")
    # Thicken slightly so the open perimeter at forehead & nape has real sculpted edge depth (zero paper-thin floating flaps!)
    sub = _clamp_inside_helmet(sub, shell_bvh, min_gap=0.45)
    sub = U.unwrap_part(sub, "smart", angle=66.0)
    return [sub]


def build_archetype_facial_hair(src, style: str):
    """Build sleek, anatomically complete sculpted beards (full chin, under-chin, jawline, cheeks & moustache)."""
    if style == "none":
        return []

    bm = body.new_bm(src)
    deform = bm.verts.layers.deform.active
    names = {g.index: g.name for g in src.obj.vertex_groups}
    doomed = []
    for f in bm.faces:
        c = f.calc_center_median()
        if sum(_is_head_or_jaw(v, deform, names) for v in f.verts) < 2:
            doomed.append(f)
            continue
        ax, y, z = abs(c.x), c.y, c.z
        # Clean mouth/lips exclusion (never cover red lips, leave natural philtrum & soul-patch framing!)
        in_lips = (ax < 2.85) and (y < -14.6) and (162.45 < z < 164.45)
        keep = False
        if not in_lips and y < -5.8 and z > 155.4:
            if style == "short_beard":
                # Sleek short boxed beard: full chin, under-chin, crisp jawline, lower cheeks & neat moustache
                chin_jaw = (156.2 <= z <= 162.8 + 0.55 * ax) and (z <= 166.2) and (y < -7.2) and (ax <= 7.8)
                stache = (164.35 <= z <= 165.85) and (ax <= 3.35) and (y < -14.0)
                keep = chin_jaw or stache
            elif style == "goatee_beard":
                # Clean athletic goatee: full chin, under-chin, soul patch, mouth connectors & neat moustache
                chin = (156.2 <= z <= 162.8) and (ax <= 3.6) and (y < -10.5)
                stache = (164.35 <= z <= 165.9) and (ax <= 3.55) and (y < -14.0)
                connectors = (161.4 <= z <= 164.9) and (2.45 <= ax <= 3.8) and (y < -13.2)
                keep = chin or stache or connectors
            elif style == "full_trimmed_beard":
                # Cohesive full trimmed veteran beard: full chin/jaw/under-chin, cheek fade linking to sideburns & full moustache
                chin_jaw = (155.8 <= z <= 163.8 + 0.65 * ax) and (z <= 168.0) and (y < -6.2) and (ax <= 8.2)
                stache = (164.25 <= z <= 166.05) and (ax <= 3.9) and (y < -13.8)
                keep = chin_jaw or stache
        if not keep:
            doomed.append(f)

    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    if len(bm.faces) == 0:
        bm.free()
        return []
    base = body.finish_bm(bm, src, f"beard_{style}", "Hair")
    sub = body.subdivide(base, 1)

    co = sub.co.copy()
    q = src.project(co)
    nrm = q["normal"]
    boundary = K.boundary_edges(sub.polys)
    is_b = np.zeros(len(co), dtype=bool)
    if len(boundary):
        is_b[boundary.ravel()] = True
    edges = K.edges_of(sub.polys)
    taper = np.where(is_b, 0.0, 1.0)
    for _ in range(5):
        taper = K.smooth_values(taper[:, None], edges, 1, 0.55, fixed=is_b)[:, 0]
    taper = np.clip(taper * 2.0, 0.0, 1.0)

    # Keep cheeks sleek (no puffy side-wings!) and concentrate beard fullness naturally on chin & lower jawline
    peak = {"short_beard": 0.24, "goatee_beard": 0.34, "full_trimmed_beard": 0.48}[style]
    chin_mass = 1.0 + 0.55 * _gaussian(co[:, 2], 158.8, 2.5) * _gaussian(co[:, 0], 0.0, 3.8)
    cheek_trim = 1.0 - 0.42 * body.S_smooth(co[:, 2], 163.2, 167.2) * body.S_smooth(np.abs(co[:, 0]), 3.5, 7.2)
    grain = 1.0 + 0.12 * np.sin(co[:, 0] * 5.0 + co[:, 2] * 1.4)
    thickness = 0.04 + peak * taper * chin_mass * cheek_trim * grain

    co = q["loc"] + nrm * thickness[:, None]
    # Natural downward beard drape under the chin on fuller beard styles
    if style == "full_trimmed_beard":
        chin_drape = _gaussian(co[:, 2], 158.0, 2.2) * _gaussian(co[:, 0], 0.0, 4.2) * taper
        co[:, 2] -= 0.72 * chin_drape
        co[:, 1] -= 0.28 * chin_drape
    elif style == "goatee_beard":
        chin_drape = _gaussian(co[:, 2], 158.4, 2.0) * _gaussian(co[:, 0], 0.0, 2.6) * taper
        co[:, 2] -= 0.42 * chin_drape
        co[:, 1] -= 0.16 * chin_drape

    sub.co = co
    sub.weights = q["weights"].copy()
    sub = U.unwrap_part(sub, "smart", angle=66.0)
    return [sub]


def build_archetype_brows(src, arch):
    """Natural, sleekly tapered athletic eyebrows projected flush onto the sculpted brow ridge."""
    style = arch["head_style"]
    thick_mul = {
        "classic_athletic": 0.95, "strong_square_jaw": 1.15, "sharp_cheekbones": 0.85,
        "defined_brow_athletic": 1.08, "youthful_rounded": 0.88, "veteran_pronounced": 1.22,
    }[style]
    arch_z = {
        "classic_athletic": 0.05, "strong_square_jaw": -0.18, "sharp_cheekbones": 0.22,
        "defined_brow_athletic": -0.12, "youthful_rounded": 0.10, "veteran_pronounced": -0.22,
    }[style]
    parts = []
    for sign, side in ((1, "l"), (-1, "r")):
        guide = np.array([
            (1.15, 173.05 + arch_z * 0.4), (2.25, 173.65 + arch_z), (3.45, 174.02 + arch_z * 1.1),
            (4.70, 173.72 + arch_z * 0.6), (5.75, 172.92),
        ])
        t = np.linspace(0, 1, 14)
        xs = np.interp(t, np.linspace(0, 1, len(guide)), guide[:, 0])
        zs = np.interp(t, np.linspace(0, 1, len(guide)), guide[:, 1])
        # Natural anatomical taper: soft medial head, sleek arch body, fine outer tail
        profile = np.sin(np.clip(t * 0.88 + 0.12, 0.0, 1.0) * math.pi) ** 0.75 * (1.0 - 0.55 * t)
        width = (0.34 * profile + 0.06) * thick_mul
        rows = []
        for x, z, w in zip(xs, zs, width):
            row = []
            for dz in (-w, 0.0, w):
                hit = src.bvh.ray_cast(Vector((sign * x, -40.0, z + dz)), Vector((0, 1, 0)))
                p = np.array(hit[0]) if hit[0] is not None else np.array([sign * x, -16.5, z + dz])
                n = np.array(hit[1]) if hit[1] is not None else np.array([0, -1, 0])
                lift = 0.08 if dz == 0.0 else 0.03
                row.append(p + n * lift)
            rows.append(row)
        grid = np.array(rows)
        co = grid.reshape(-1, 3)
        polys, uv = [], []
        for i in range(len(rows) - 1):
            for j in range(2):
                a, b, c, d = i * 3 + j, i * 3 + j + 1, (i + 1) * 3 + j + 1, (i + 1) * 3 + j
                polys.append((a, b, c, d) if sign > 0 else (a, d, c, b))
                uv.extend([(t[i], j / 2), (t[i], (j + 1) / 2), (t[i + 1], (j + 1) / 2), (t[i + 1], j / 2)])
        part = K.Part(f"brow_{side}", co, polys, "Brows", np.array(uv), None, True)
        part.weights = K.rigid_weights(len(co), "head")
        parts.append(part)
    return parts


# --------------------------------------------------------------------------------------------------------------------
# 7. Dynamic Mud / Grass Wear, Cavity AO & Cloth Flutter Vertex Colors
# --------------------------------------------------------------------------------------------------------------------


def compute_wear_vertex_colors(merged, phase=0.0):
    """Per-loop RGBA byte-color masks baked directly into the skeletal mesh for Wave 2 dynamic mud/grass/cloth wear:
        R = mud splatter exposure mask (boots, socks, knees, lower shorts, elbows, jersey hem)
        G = grass stain / turf contact mask (knees, outer thighs, elbows, hip flanks, outer shoulders)
        B = cavity AO / crease shadow mask (1 = open, lower in cloth creases, lace channels, vents, grip grooves)
        A = cloth flutter / Chaos Cloth max-distance weight (0 = anchored, 1 = loose jersey hem, sleeve cuffs, shorts hems)
    """
    co = merged.co
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    ax = np.abs(x)
    # Deterministic organic multi-frequency splatter noise in cm space
    splat = 0.5 + 0.5 * (
        0.55 * np.sin(x * 0.62 + z * 0.47 + phase) * np.cos(y * 0.58 - z * 0.33) +
        0.30 * np.sin(x * 1.45 - y * 1.32 + z * 0.91 + phase * 1.7) +
        0.15 * np.cos(x * 2.8 + z * 2.4)
    )
    splat = np.clip(splat, 0.0, 1.0)

    # R: Mud splatter exposure (strongest near turf on boots/socks/knees, moderate on lower shorts/hem/elbows)
    mud = np.zeros(len(co), dtype=np.float64)
    mud += 0.95 * (1.0 - S.smoothstep(z, 6.0, 16.0))                                  # boots & ankles
    mud += 0.72 * (1.0 - S.smoothstep(z, 18.0, 48.0)) * (0.45 + 0.55 * splat)        # socks & lower shins
    mud += 0.65 * _gaussian(z, 55.0, 9.0) * (0.40 + 0.60 * splat)                    # knees & lower thighs
    mud += 0.48 * _gaussian(z, 76.0, 11.0) * (0.35 + 0.65 * splat)                   # shorts lower legs & seat
    mud += 0.38 * _gaussian(z, 100.0, 7.5) * (0.30 + 0.70 * splat)                   # jersey lower hem
    mud += 0.32 * _gaussian(z, 124.0, 8.0) * S.smoothstep(ax, 28.0, 42.0) * splat    # elbows / forearms
    mud = np.clip(mud, 0.0, 1.0)

    # G: Grass stain / turf contact (diving/sliding zones: knees, outer thighs, elbows, hips, outer shoulders)
    grass = np.zeros(len(co), dtype=np.float64)
    grass += 0.90 * _gaussian(z, 54.0, 8.0) * S.smoothstep(-y, -2.0, 6.0) * (0.5 + 0.5 * splat)
    grass += 0.70 * _gaussian(z, 78.0, 9.0) * S.smoothstep(ax, 12.0, 19.0) * (0.4 + 0.6 * splat)
    grass += 0.55 * _gaussian(z, 104.0, 9.0) * S.smoothstep(ax, 11.0, 18.0) * splat
    grass += 0.50 * _gaussian(z, 142.0, 7.0) * S.smoothstep(ax, 16.0, 26.0) * splat
    grass += 0.45 * _gaussian(z, 124.0, 7.0) * S.smoothstep(ax, 30.0, 44.0) * splat
    grass = np.clip(grass, 0.0, 1.0)

    # B: Geometric cavity / crease AO (compare vertex position to local Laplacian average along outward normal)
    tris, _ = K.triangulate(merged.polys)
    nrm = K.vertex_normals(co, tris)
    edges = K.edges_of(merged.polys)
    avg = K.smooth_values(co, edges, iterations=2, alpha=0.5)
    concavity = np.einsum("ij,ij->i", avg - co, nrm)  # positive inside creases/grooves
    ao = np.clip(1.0 - np.maximum(concavity, 0.0) * 1.45, 0.42, 1.0)

    # A: Cloth flutter / Chaos Cloth max-distance weight (material-aware per-loop below!)
    v_rgba = np.column_stack([mud, grass, ao, np.zeros(len(co), dtype=np.float64)])

    # Expand to per-loop RGBA and populate material-aware masks cleanly
    n_loops = sum(len(p) for p in merged.polys)
    loop_rgba = np.empty((n_loops, 4), dtype=np.float32)
    cursor = 0
    for poly, mat in zip(merged.polys, merged.material):
        m = len(poly)
        idx = list(poly)
        vals = v_rgba[idx].copy()
        # Suppress mud/grass on eyes, teeth, lashes, brows, hair, helmet cage
        if mat in ("Eyes", "Teeth", "Lashes", "Brows", "Hair", "Cage", "SkinHead"):
            vals[:, 0] *= 0.05
            vals[:, 1] *= 0.05
        elif mat in ("Helmet", "HelmetTrim"):
            vals[:, 0] *= 0.15
            vals[:, 1] *= 0.20
        elif mat in ("Hurley", "HurleyGrip", "HurleyBand"):
            vals[:, 0] *= 0.35
            vals[:, 1] *= 0.45
        # Cloth flutter / Chaos weight (Alpha): smooth ramp on jersey hem/cuffs & shorts leg hems
        if mat in ("Jersey", "JerseyTrim"):
            zv = co[idx, 2]
            xv = np.abs(co[idx, 0])
            hem_w = 1.0 - S.smoothstep(zv, 96.5, 113.0)
            cuff_w = S.smoothstep(xv, 22.0, 31.0) * 0.45
            vals[:, 3] = np.clip(np.maximum(hem_w, cuff_w), 0.0, 1.0)
        elif mat == "Shorts":
            zv = co[idx, 2]
            vals[:, 3] = np.clip(1.0 - S.smoothstep(zv, 70.5, 83.0), 0.0, 1.0)
        else:
            vals[:, 3] = 0.0
        loop_rgba[cursor:cursor + m] = vals
        cursor += m
    return loop_rgba


# --------------------------------------------------------------------------------------------------------------------
# 8. Assembly, UV Packing, Skeletal Mesh Creation, QA & Contact Sheet Rendering
# --------------------------------------------------------------------------------------------------------------------


def subpart(part, face_ids):
    face_ids = list(face_ids)
    loop_starts = np.concatenate([[0], np.cumsum([len(p) for p in part.polys])])
    loops = np.concatenate([np.arange(loop_starts[f], loop_starts[f + 1]) for f in face_ids]) if face_ids else np.zeros(0, int)
    used = sorted({v for f in face_ids for v in part.polys[f]})
    remap = {v: i for i, v in enumerate(used)}
    out = K.Part(part.name, part.co[used], [tuple(remap[v] for v in part.polys[f]) for f in face_ids],
                 [part.material[f] for f in face_ids], part.uv[loops],
                 None if part.weights is None else part.weights[used], [part.smooth[f] for f in face_ids])
    return out, loops


def lay_out_uvs(merged):
    atlas = np.array([ATLAS_OF_MATERIAL[m] for m in merged.material])
    uv = merged.uv.copy()
    for name in sorted(set(atlas)):
        if name == "numbers":
            continue
        faces = np.nonzero(atlas == name)[0]
        sub, loops = subpart(merged, faces)
        weights = [DENSITY.get(m, 1.0) for m in sub.material]
        sub, _, _ = U.normalise_density(sub, weights)
        sub = U.pack(sub, margin=0.004 if name in ("skin", "kit", "gear") else 0.008)
        uv[loops] = sub.uv
    merged.uv = uv
    merged.uv2 = U.tiling_uv(merged, 10.0)
    return merged


def finalise_weights(merged, src):
    w = merged.weights.copy()
    empty = w.sum(axis=1) < 1e-6
    if empty.any():
        q = src.project(merged.co[empty])
        w[empty] = q["weights"]
    merged.weights = K.limit_influences(w, 4)
    return merged


def ensure_preview_materials(arch):
    """Create or update Blender preview materials with per-archetype skin/hair/helmet tints for QA renders."""
    mats.ensure_previews()
    overrides = {
        "SkinBody": arch["preview_skin"],
        "SkinHead": arch["preview_skin"],
        "Hair": arch["preview_hair"],
        "Brows": arch["preview_hair"],
        "Helmet": arch["preview_helmet"],
        "HelmetTrim": (0.04, 0.045, 0.055),
        "Jersey": arch["preview_jersey"],
        "JerseyTrim": arch["preview_trim"],
        "Socks": arch["preview_jersey"],
    }
    for slot, col in overrides.items():
        m = bpy.data.materials[slot]
        m.diffuse_color = (*col, 1.0)
        bsdf = m.node_tree.nodes.get("Principled BSDF")
        if bsdf is not None:
            bsdf.inputs["Base Color"].default_value = (*col, 1.0)


def make_skeletal_object(merged, rig, name, loop_rgba):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([tuple(v) for v in merged.co], [], merged.polys)
    mesh.update()
    for poly, smooth in zip(mesh.polygons, merged.smooth):
        poly.use_smooth = smooth
    layer = mesh.uv_layers.new(name="UVMap")
    layer.data.foreach_set("uv", merged.uv.reshape(-1))
    if merged.uv2 is not None:
        layer2 = mesh.uv_layers.new(name="UVTile")
        layer2.data.foreach_set("uv", merged.uv2.reshape(-1))

    # Store dynamic mud / grass / AO / cloth masks directly in FBX-exported vertex colors
    col_attr = mesh.color_attributes.new(name="Color", type="BYTE_COLOR", domain="CORNER")
    col_attr.data.foreach_set("color_srgb", loop_rgba.reshape(-1))

    mats.ensure_previews()
    for slot in CONTRACT_SLOTS:
        mesh.materials.append(bpy.data.materials[slot])
    index = {n: i for i, n in enumerate(CONTRACT_SLOTS)}
    mesh.polygons.foreach_set("material_index", [index[m] for m in merged.material])

    layer_attr = mesh.attributes.new("ash_layer", "INT", "FACE")
    layer_attr.data.foreach_set("value", list(getattr(merged, "face_layer", [0] * len(merged.polys))))

    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    bm = bmesh.new()
    bm.from_mesh(mesh)
    deform = bm.verts.layers.deform.verify()
    groups = {}
    for bone_i in np.nonzero(merged.weights.sum(axis=0) > 0)[0]:
        groups[bone_i] = obj.vertex_groups.new(name=K.BONES[bone_i]).index
    bm.verts.ensure_lookup_table()
    for i, row in enumerate(merged.weights):
        for bone_i in np.nonzero(row > 0)[0]:
            bm.verts[i][deform][groups[bone_i]] = float(row[bone_i])
    bm.to_mesh(mesh)
    bm.free()

    obj.parent = rig
    mod = obj.modifiers.new("Armature", "ARMATURE")
    mod.object = rig
    return obj


def build_archetype(base_src, mh_data, helpers, arch, head_levels=1):
    """Build one complete athletic hurler archetype Part + metadata."""
    t0 = time.time()
    src = shape_athlete_body(base_src, mh_data, arch)
    phase = arch["cloth_phase"]

    parts = []
    parts += body.build_skin(src, head_levels=head_levels)
    # Match lower jersey hem skinning to the underlying shorts so thigh flexion never pierces the untucked hem
    shorts, shorts_surface = build_sculpted_shorts(src, phase=phase)
    jersey = build_sculpted_jersey(src, under=[shorts_surface], phase=phase)
    hem_blend = (1.0 - body.S_smooth(jersey.co[:, 2], 95.5, 108.5))
    if (hem_blend > 1e-4).any():
        sel = hem_blend > 1e-4
        sw = K.transfer_weights(jersey.co[sel], shorts)
        a = (0.72 * hem_blend[sel])[:, None]
        jersey.weights[sel] = (1.0 - a) * jersey.weights[sel] + a * sw
    parts.append(jersey)
    parts.append(shorts)
    parts += body.build_drawstring(src, shorts)
    parts.append(build_sculpted_socks(src, phase=phase))
    parts += build_conformed_numbers(src, jersey, shorts)
    parts += build_upgraded_boots(src)

    # Helmet, beard, hair, cage & strap (beard built before cage/strap so chin-cup & cage always clear facial hair!)
    outer, liner, shell = build_mycro_helmet(src)
    helmet_bvh = head.surface_bvh(outer)
    shell_bvh = head.surface_bvh(shell)
    beard_parts = build_archetype_facial_hair(src, arch["facial_hair"])
    face_bvh = _combined_face_bvh(src, beard_parts)

    parts += [outer, liner]
    parts += build_mycro_cage(src, helmet_bvh, face_bvh)
    parts += build_mycro_strap(src, helmet_bvh, face_bvh)

    hurley_part, hurley_len = build_upgraded_hurley(src)
    parts.append(hurley_part)

    parts += face.build_eyes(src)
    parts += face.build_lashes_teeth(helpers)
    parts += build_archetype_brows(src, arch)
    parts += build_archetype_hair(src, arch["hair_style"], helmet_bvh)
    parts += beard_parts

    merged = K.merge_parts(parts, arch["asset_name"])
    merged = lay_out_uvs(merged)
    merged = finalise_weights(merged, src)
    loop_rgba = compute_wear_vertex_colors(merged, phase=phase)

    # Per-slot stats & contract verification
    counts = {}
    for slot, poly in zip(merged.material, merged.polys):
        counts[slot] = counts.get(slot, 0) + len(poly) - 2
    missing = [s for s in CONTRACT_SLOTS if counts.get(s, 0) == 0]
    if missing:
        raise RuntimeError(f"{arch['asset_name']} missing faces for contract slots: {missing}")

    z = merged.co[:, 2]
    info = {
        "index": arch["index"],
        "id": arch["id"],
        "asset_name": arch["asset_name"],
        "asset_path": arch["asset_path"],
        "role_label": arch["role_label"],
        "build_tag": arch["build_tag"],
        "build_scale": arch["build_scale"],
        "head_style": arch["head_style"],
        "hair_style": arch["hair_style"],
        "facial_hair": arch["facial_hair"],
        "triangles": int(merged.tri_count),
        "vertices": int(len(merged.co)),
        "slots_count": len(CONTRACT_SLOTS),
        "triangles_per_slot": counts,
        "max_influences_per_vertex": int((merged.weights > 0).sum(axis=1).max()),
        "unweighted_vertices": int((merged.weights.sum(axis=1) < 0.999).sum()),
        "bounds_z_cm": [round(float(z.min()), 2), round(float(z.max()), 2)],
        "bounds_x_cm": [round(float(merged.co[:, 0].min()), 2), round(float(merged.co[:, 0].max()), 2)],
        "hurley_length_cm": round(hurley_len, 2),
        "vertex_color_channels": {
            "R": "mud_splatter_mask", "G": "grass_stain_mask",
            "B": "cavity_ao", "A": "cloth_flutter_weight",
        },
        "build_seconds": round(time.time() - t0, 1),
    }
    log(f"{arch['asset_name']} ({arch['role_label']}): {info['triangles']} tris, {info['vertices']} verts, "
        f"z={info['bounds_z_cm']}, hurley={info['hurley_length_cm']} cm ({info['build_seconds']}s)")
    return merged, loop_rgba, info


def run_pose_qa(rig, obj):
    """Run key gameplay pose penetration checks on one archetype skeletal mesh."""
    check_poses = ("rest", "running_stride", "hurley_swing", "deep_lunge", "neck_turn_70")
    out = {}
    worst_all = 0.0
    for pname in check_poses:
        poses.apply_pose(rig, pname)
        bpy.context.view_layer.update()
        rep = qa.measure(*qa.evaluated(obj))
        worst = max((v["worst_cm"] for v in rep.values()), default=0.0)
        worst_all = max(worst_all, worst)
        out[pname] = {"worst_cm": round(worst, 3), "layers": {k: v["worst_cm"] for k, v in rep.items()}}
    poses.apply_pose(rig, "rest")
    bpy.context.view_layer.update()
    return {"worst_cm": round(worst_all, 3), "poses": out}


# --------------------------------------------------------------------------------------------------------------------
# 9. QA Contact Sheet Renderer (6 Archetypes x 4 Views)
# --------------------------------------------------------------------------------------------------------------------


def _setup_qa_scene(tile_w=360, tile_h=440):
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.render.resolution_x = tile_w
    scene.render.resolution_y = tile_h
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = False
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.look = "None"
    shading = scene.display.shading
    shading.light = "STUDIO"
    shading.color_type = "MATERIAL"
    shading.show_cavity = True
    shading.show_shadows = False  # disable Workbench stencil shadows (non-manifold open sheets like Lashes/Numbers cause streaks)
    shading.background_type = "WORLD"
    scene.display.render_aa = "8"

    world = bpy.data.worlds.new("QAWorld")
    scene.world = world
    world.use_nodes = True
    world.color = (0.24, 0.26, 0.29)
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.24, 0.26, 0.29, 1.0)

    cam_data = bpy.data.cameras.new("QACam")
    cam_data.clip_start, cam_data.clip_end = 2.0, 20000.0
    cam_data.sensor_width = 36.0
    cam = bpy.data.objects.new("QACam", cam_data)
    bpy.context.collection.objects.link(cam)
    scene.camera = cam
    return scene, cam


def _place_cam(cam, az_deg, el_deg, dist, lens, target):
    az, el = math.radians(az_deg), math.radians(el_deg)
    t = Vector(target)
    offset = Vector((math.sin(az) * math.cos(el), -math.cos(az) * math.cos(el), math.sin(el))) * dist
    cam.location = t + offset
    cam.rotation_euler = (t - cam.location).to_track_quat("-Z", "Y").to_euler()
    cam.data.lens = lens


def _render_tile(scene, tmp_path):
    scene.render.filepath = str(tmp_path)
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(str(tmp_path))
    pix = np.empty(len(img.pixels), dtype=np.float32)
    img.pixels.foreach_get(pix)
    w, h = img.size
    bpy.data.images.remove(img)
    return pix.reshape(h, w, 4)


def render_archetype_tiles(scene, cam, obj, arch, tmp_dir):
    """Render 4 diagnostic QA tiles for one archetype: Full Front, Full 3/4, Helmet Close-up, Helmetless Face/Hair Close-up."""
    ensure_preview_materials(arch)
    views = [
        ("full_front", 0, 5, 405, 72, (0, -4, 92)),
        ("full_3q", 36, 9, 415, 72, (0, -4, 92)),
        ("head_helmet", 26, 6, 86, 88, (0, -7, 170)),
    ]
    tiles = []
    for tag, az, el, dist, lens, tgt in views:
        _place_cam(cam, az, el, dist, lens, tgt)
        tiles.append(_render_tile(scene, tmp_dir / f"{arch['id']}_{tag}.png"))

    # 4th tile: temporarily hide Helmet / HelmetTrim / Cage faces on a temporary mesh copy to inspect sculpted face, hair & beard!
    helmet_slots = {CONTRACT_SLOTS.index(s) for s in ("Helmet", "HelmetTrim", "Cage")}
    me = obj.data
    bm = bmesh.new()
    bm.from_mesh(me)
    doomed = [f for f in bm.faces if f.material_index in helmet_slots]
    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    bare_mesh = bpy.data.meshes.new("BareHeadPreview")
    bm.to_mesh(bare_mesh)
    bm.free()
    for m in me.materials:
        bare_mesh.materials.append(m)
    bare_obj = bpy.data.objects.new("BareHeadPreview", bare_mesh)
    bpy.context.collection.objects.link(bare_obj)

    obj.hide_render = True
    _place_cam(cam, 24, 5, 76, 92, (0, -8, 169))
    tiles.append(_render_tile(scene, tmp_dir / f"{arch['id']}_bare_face.png"))
    obj.hide_render = False
    K.remove_object(bare_obj)
    return tiles


def save_contact_sheet(all_tiles, out_path):
    """Assemble 4 rows (views) x 6 columns (archetypes) PNG contact sheet."""
    n_rows = len(all_tiles[0])
    rows = []
    for r in range(n_rows):
        rows.append(np.concatenate([col[r] for col in all_tiles], axis=1))
    sheet = np.concatenate(rows[::-1], axis=0)
    img = bpy.data.images.new("archetypes_qa", sheet.shape[1], sheet.shape[0], alpha=True)
    img.pixels.foreach_set(sheet.reshape(-1))
    img.filepath_raw = str(out_path)
    img.file_format = "PNG"
    img.save()
    bpy.data.images.remove(img)
    log(f"Saved QA contact sheet {out_path} ({sheet.shape[1]}x{sheet.shape[0]})")


# --------------------------------------------------------------------------------------------------------------------
# Main Entrypoint
# --------------------------------------------------------------------------------------------------------------------


def write_manifest(manifest_path: Path, reports):
    manifest_path.parent.mkdir(parents=True, exist_ok=True)
    payload = {
        "schema_version": 1,
        "skeleton": "/Game/Ashfield/Hurler/SK_AshfieldHurler_Skeleton",
        "physics_asset": "/Game/Ashfield/Hurler/SK_AshfieldHurler_PhysicsAsset",
        "material_slots": list(CONTRACT_SLOTS),
        "vertex_color_contract": {
            "R": "mud_splatter_mask",
            "G": "grass_stain_mask",
            "B": "cavity_ao",
            "A": "cloth_flutter_weight",
        },
        "recommended_runtime_params": {
            "MudAmount": {"min": 0.0, "max": 1.0, "default": 0.0},
            "GrassStainAmount": {"min": 0.0, "max": 1.0, "default": 0.0},
            "ClothFlutterAmp": {"min": 0.0, "max": 1.0, "default": 0.35},
        },
        "archetypes": [
            {
                "index": r["index"],
                "id": r["id"],
                "asset_name": r["asset_name"],
                "asset_path": r["asset_path"],
                "role_label": r["role_label"],
                "build_tag": r["build_tag"],
                "build_scale": r["build_scale"],
                "head_style": r["head_style"],
                "hair_style": r["hair_style"],
                "facial_hair": r["facial_hair"],
                "lod0_triangles": r["triangles"],
                "lod_count": 4,
                "bounds_z_cm": r["bounds_z_cm"],
            }
            for r in reports
        ],
    }
    manifest_path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    log(f"Wrote manifest {manifest_path}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--head-levels", type=int, default=1)
    parser.add_argument("--only", default="", help="comma-separated archetype ids (e.g. 01,02) for fast iteration")
    parser.add_argument("--skip-qa-render", action="store_true")
    parser.add_argument("--skip-pose-qa", action="store_true")
    parser.add_argument("--write-manifest", action="store_true")
    parser.add_argument("--base-obj", type=Path, default=REPO / "Saved" / "HurlerRig" / "base.obj")
    parser.add_argument("--male-obj", type=Path, default=REPO / "Saved" / "HurlerRig" / "base_male.obj")
    parser.add_argument("--targets-dir", type=Path, default=REPO / "Saved" / "MakeHumanTargets")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])

    t_start = time.time()
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    fbx_dir = args.out / "FBX"
    fbx_dir.mkdir(parents=True, exist_ok=True)
    tmp_dir = args.out / "_qa_tiles"
    tmp_dir.mkdir(parents=True, exist_ok=True)

    common.use_centimetres()
    base_src = K.Source()
    rig = base_src.rig
    reset_rig(rig)
    common.verify_skeleton(rig)

    # Hide reference rig objects from renders & exports
    for obj in list(bpy.data.objects):
        if obj.type == "MESH":
            obj.hide_viewport = True
            obj.hide_render = True

    mh_data = MakeHumanData(args.base_obj, args.male_obj, args.targets_dir)
    helpers = face.load_helpers(args.male_obj)

    selected_ids = {s.strip() for s in args.only.split(",") if s.strip()}
    targets = [a for a in ARCHETYPES if not selected_ids or a["id"] in selected_ids]

    scene, cam = (None, None) if args.skip_qa_render else _setup_qa_scene()
    all_tiles = []
    reports = []

    for arch in targets:
        reset_rig(rig)
        merged, loop_rgba, info = build_archetype(base_src, mh_data, helpers, arch, head_levels=args.head_levels)
        obj = make_skeletal_object(merged, rig, arch["asset_name"], loop_rgba)
        bpy.context.view_layer.update()
        common.verify_skeleton(rig)

        # Export FBX bound strictly to the untouched 59-bone Armature
        fbx_path = fbx_dir / f"{arch['asset_name']}.fbx"
        common.export_skeletal_mesh(fbx_path, rig, [obj])
        info["fbx_bytes"] = fbx_path.stat().st_size

        if not args.skip_pose_qa:
            info["pose_qa"] = run_pose_qa(rig, obj)
            log(f"  pose QA {arch['asset_name']}: worst={info['pose_qa']['worst_cm']} cm")

        if not args.skip_qa_render:
            all_tiles.append(render_archetype_tiles(scene, cam, obj, arch, tmp_dir))
            if arch["id"] == "01":
                eq_views = [
                    ("boots_3q", 35, 16, 115, 75, (14, -10, 9)),
                    ("hurley_grip", 20, 10, 88, 78, (-46, -34, 114)),
                    ("hurley_bas", 32, 14, 95, 78, (-26, -68, 130)),
                    ("helmet_side", 78, 8, 88, 85, (0, -5, 170)),
                    ("torso_folds", 18, 6, 155, 74, (0, -6, 118)),
                ]
                eq_tiles = []
                for tag, az, el, dist, lens, tgt in eq_views:
                    _place_cam(cam, az, el, dist, lens, tgt)
                    eq_tiles.append(_render_tile(scene, tmp_dir / f"eq_{tag}.png"))
                eq_sheet = np.concatenate(eq_tiles, axis=1)
                eimg = bpy.data.images.new("equipment_qa", eq_sheet.shape[1], eq_sheet.shape[0], alpha=True)
                eimg.pixels.foreach_set(eq_sheet.reshape(-1))
                eimg.filepath_raw = str(args.out / "equipment_qa.png")
                eimg.file_format = "PNG"
                eimg.save()
                bpy.data.images.remove(eimg)
                log(f"Saved equipment detail sheet {args.out / 'equipment_qa.png'} ({eq_sheet.shape[1]}x{eq_sheet.shape[0]})")

        reports.append(info)
        K.remove_object(obj)

    if not args.skip_qa_render and all_tiles:
        save_contact_sheet(all_tiles, args.out / "archetypes_qa.png")
        for f in tmp_dir.glob("*.png"):
            f.unlink()

    report_path = args.out / "archetypes_report.json"
    report_path.write_text(json.dumps({
        "generated_by": "Tools/BuildHurlerArchetypes.py",
        "skeleton_bones": len(common.SKELETON_BONES),
        "material_slots": list(CONTRACT_SLOTS),
        "total_seconds": round(time.time() - t_start, 1),
        "archetypes": reports,
    }, indent=2) + "\n", encoding="utf-8")
    log(f"Wrote build report {report_path} in {time.time() - t_start:.1f}s")

    if args.write_manifest and len(reports) == 6:
        write_manifest(REPO / "Content" / "Ashfield" / "Data" / "hurler_archetypes.json", reports)


if __name__ == "__main__":
    main()
